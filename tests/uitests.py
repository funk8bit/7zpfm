#!/usr/bin/env python3
"""The suite's interface checks: uitests.py FOLDER PROGRAM..., run by tests/run uitests.

Each PROGRAM, a built 7zpfm for Linux, is worked with keys and the mouse as a
person does, on a screen of its own (Xvfb) with its own home folder, settings,
Trash and message bus, so nothing reaches the desktop or the user's files. The
controls are found through the accessibility bus; what they did is read from
the files, or from the window's controls, never from a picture. Prints one line
per check, as actions.cpp does, and exits 1 if any failed.
"""
import os
import shutil
import subprocess
import sys
import tempfile
import time

BUS = """<!DOCTYPE busconfig PUBLIC "-//freedesktop//DTD D-Bus Bus Configuration 1.0//EN"
 "http://www.freedesktop.org/standards/dbus/1.0/busconfig.dtd">
<busconfig><type>session</type><listen>unix:tmpdir=/tmp</listen><policy context="default">
<allow send_destination="*" eavesdrop="true"/><allow eavesdrop="true"/><allow own="*"/>
</policy></busconfig>
"""  # no service folders: nothing of the desktop's starts on this bus
TYPES = "text/plain;application/x-7z-compressed;application/octet-stream;x-scheme-handler/mailto;"
OPENER = f"[Desktop Entry]\nType=Application\nName=Nothing\nExec=true %u\nMimeType={TYPES}\n"


def helper(name):
    """One of at-spi2-core's programs, which distributions keep in different places."""
    places = [f"{root}/{sub}" for root in ("/usr/lib", "/usr/libexec") for sub in ("", "at-spi2-core")]
    return shutil.which(name, path=":".join(places))


def missing():
    """What this machine lacks for these checks, or an empty list."""
    lacks = [p for p in ("Xvfb", "dbus-run-session", "7z") if not shutil.which(p)]
    lacks += [p for p in ("at-spi-bus-launcher", "at-spi2-registryd") if not helper(p)]
    try:
        import Xlib.ext.xtest  # noqa: F401
    except ImportError:
        lacks.append("python-xlib")
    try:
        import gi
        gi.require_version("Atspi", "2.0")
    except (ImportError, ValueError):
        lacks.append("Atspi for Python (PyGObject, at-spi2-core)")
    return lacks


def outside(folder, programs):
    """Starts a screen and a bus for each program, all at once; prints their lines in order."""
    runs = []
    for number, program in enumerate(programs):
        base = os.path.join(folder, str(number))
        # The bus's sockets need a short path.
        runtime = tempfile.mkdtemp(prefix="zpf-")
        os.makedirs(base)
        with open(f"{base}/bus.conf", "w", encoding="utf-8") as f:
            f.write(BUS)
        got, give = os.pipe()
        screen = subprocess.Popen(["Xvfb", "-displayfd", str(give), "-screen", "0", "1400x1000x24", "-nolisten", "tcp"],
                                  pass_fds=[give], stderr=subprocess.DEVNULL)
        os.close(give)
        with os.fdopen(got) as f:
            display = f.readline().strip()
        env = {"PATH": os.environ["PATH"], "LANG": "C.UTF-8", "DISPLAY": f":{display}", "HOME": f"{base}/home",
               "XDG_RUNTIME_DIR": runtime, "XDG_CONFIG_HOME": f"{base}/home/config",
               "XDG_DATA_HOME": f"{base}/home/data", "XDG_CACHE_HOME": f"{base}/home/cache",
               "GDK_BACKEND": "x11", "GDK_DEBUG": "no-portals", "GTK_A11Y": "atspi", "QT_QPA_PLATFORM": "xcb",
               "QT_LINUX_ACCESSIBILITY_ALWAYS_ON": "1", "PYTHONDONTWRITEBYTECODE": "1"}
        with open(f"{base}/out", "w", encoding="utf-8") as out, open(f"{base}/log", "w", encoding="utf-8") as log:
            runs.append((program, base, runtime, screen, subprocess.Popen(
                ["dbus-run-session", f"--config-file={base}/bus.conf", "--", sys.executable,
                 os.path.realpath(__file__), "--inside", base, os.path.abspath(program)],
                env=env, stdout=out, stderr=log)))
    good = bool(runs)
    for program, base, runtime, screen, checks in runs:
        code = checks.wait()
        screen.terminate()
        screen.wait()
        shutil.rmtree(runtime, ignore_errors=True)
        print(f"      {program}")
        with open(f"{base}/out", encoding="utf-8") as f:
            print(f.read(), end="", flush=True)
        if code not in (0, 1):
            print(f"FAIL  {'uitests':<22} the checks ended with {code}; see {base}/log", flush=True)
        good = good and code == 0
    return good


def inside(base, program):
    """The checks of one program, on its own screen and bus."""
    bus = subprocess.Popen([helper("at-spi-bus-launcher"), "--launch-immediately"])
    time.sleep(0.5)
    registry = subprocess.Popen([helper("at-spi2-registryd")], stdout=subprocess.DEVNULL)
    time.sleep(0.5)
    try:
        return Checks(base, program).run()
    finally:
        registry.terminate()
        bus.terminate()


class Checks:
    def __init__(self, base, program):
        import gi
        gi.require_version("Atspi", "2.0")
        from gi.repository import Atspi
        from Xlib import X, XK, display
        from Xlib.ext import xtest
        self.ax, self.X, self.XK, self.xtest = Atspi, X, XK, xtest
        self.display = display.Display()
        self.root = self.display.screen().root
        self.base, self.program = base, program
        self.disk, self.out = f"{base}/disk", f"{base}/out-folder"
        self.app, self.client, self.failed = None, "", False
        os.makedirs(self.disk)
        os.makedirs(self.out)
        # What a check opens by mistake opens in nothing, not in the user's programs.
        for path, text in ((f"{os.environ['XDG_DATA_HOME']}/applications/nothing.desktop", OPENER),
                           (f"{os.environ['XDG_CONFIG_HOME']}/mimeapps.list", "[Default Applications]\n" + "".join(
                               f"{kind}=nothing.desktop\n" for kind in TYPES.split(";") if kind))):
            os.makedirs(os.path.dirname(path), exist_ok=True)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)

    # The program and its windows.

    def start(self, *args, **env):
        self.app = subprocess.Popen([self.program, *args], env={**os.environ, **env}, cwd=self.base)
        self.need(lambda: self.frames(), "a window")
        self.client = "GTK" if "gtk" in (self.accessible().get_toolkit_name() or "").lower() else "Qt"
        time.sleep(0.7)

    def close(self):
        """Closes the window as a person does; returns the exit code."""
        self.escape()
        self.key("alt+F4")
        try:
            return self.app.wait(8)
        except subprocess.TimeoutExpired:
            self.app.kill()
            self.app.wait()
            return "still running after 8 seconds"

    def accessible(self):
        desktop = self.ax.get_desktop(0)
        for i in range(desktop.get_child_count()):
            child = desktop.get_child_at_index(i)
            if child and child.get_process_id() == self.app.pid:
                return child
        return None

    def windows(self):
        """The X windows shown, lowest first, without menus and tooltips."""
        found = []
        for w in self.root.query_tree().children:
            a = w.get_attributes()
            if a.map_state == self.X.IsViewable and not a.override_redirect and w.get_geometry().width > 20:
                found.append(w)
        return found

    def title(self, w):
        name = w.get_full_text_property(self.display.intern_atom("_NET_WM_NAME"))
        return name or w.get_wm_name() or ""

    def titles(self):
        return [self.title(w) for w in self.windows()]

    def showing(self, node):
        return node.get_state_set().contains(self.ax.StateType.SHOWING)

    def frames(self):
        app = self.accessible()
        children = [app.get_child_at_index(i) for i in range(app.get_child_count())] if app else []
        return [c for c in children if c and self.showing(c)]

    def walk(self, node):
        yield node
        for i in range(min(node.get_child_count(), 300)):
            child = node.get_child_at_index(i)
            if child:
                yield from self.walk(child)

    def find(self, roles, name=None):
        """The control shown with that name, the newest window's first, with its window."""
        for frame in reversed(self.frames()):
            for node in self.walk(frame):
                if node.get_role_name() in roles and self.showing(node):
                    said = (node.get_name() or "").replace("_", "").replace("&", "").replace("…", "...").strip()
                    if name is None or said == name:
                        return node, frame
        return None

    def text(self):
        """Everything the newest window says."""
        return " ".join(n.get_name() or "" for n in self.walk(self.frames()[-1]) if self.showing(n))

    def wait(self, what, seconds=6):
        end = time.monotonic() + seconds
        while time.monotonic() < end:
            try:
                got = what()
                if got:
                    return got
            except Exception:  # a window or control that went as it was read: read again
                pass
            time.sleep(0.05)
        return None

    def need(self, what, name, seconds=6):
        got = self.wait(what, seconds)
        if not got:
            raise RuntimeError(f"no {name}; windows: {self.titles()}")
        return got

    # Keys and the mouse. There is no window manager: the newest window gets the keys.

    def key(self, keys, after=0.15):
        windows = self.windows()
        if windows and self.display.get_input_focus().focus != windows[-1]:
            windows[-1].set_input_focus(self.X.RevertToParent, self.X.CurrentTime)
        *held, last = keys.split("+")
        sym = ord(last) if len(last) == 1 else self.XK.string_to_keysym(last)
        code = self.display.keysym_to_keycode(sym)
        if self.display.keycode_to_keysym(code, 0) != sym and "shift" not in held:
            held.append("shift")
        names = {"ctrl": "Control_L", "shift": "Shift_L", "alt": "Alt_L"}
        held = [self.display.keysym_to_keycode(self.XK.string_to_keysym(names[h])) for h in held]
        for c in [*held, code]:
            self.xtest.fake_input(self.display, self.X.KeyPress, c)
        for c in [code, *reversed(held)]:
            self.xtest.fake_input(self.display, self.X.KeyRelease, c)
        self.display.sync()
        time.sleep(after)

    def fill(self, text):
        """Replaces the text of the field that has the keys."""
        self.key("ctrl+a")
        for ch in text:
            self.key(ch, 0.01)
        time.sleep(0.1)

    def move(self, x, y):
        self.xtest.fake_input(self.display, self.X.MotionNotify, x=int(x), y=int(y))
        self.display.sync()
        time.sleep(0.03)

    def button(self, down, number=1):
        self.xtest.fake_input(self.display, self.X.ButtonPress if down else self.X.ButtonRelease, number)
        self.display.sync()
        time.sleep(0.05)

    def click(self, at, number=1):
        self.move(*at)
        self.button(True, number)
        self.button(False, number)
        time.sleep(0.25)

    def drag(self, start, end):
        self.move(*start)
        self.button(True)
        for i in range(1, 16):
            self.move(*(a + (b - a) * i / 15 for a, b in zip(start, end)))
        time.sleep(0.3)
        self.move(end[0] + 2, end[1] + 1)
        time.sleep(0.2)
        self.button(False)
        time.sleep(0.5)

    def place(self, found, x=None):
        """Where to press a control: its middle, or x from its left edge."""
        node, frame = found
        window = next((w for w in reversed(self.windows()) if self.title(w) == frame.get_name()), self.windows()[-1])
        at, box = window.get_geometry(), node.get_extents(self.ax.CoordType.WINDOW)
        return at.x + box.x + (box.width // 2 if x is None else x), at.y + box.y + box.height // 2

    def row(self, name):
        """The place of an item's name in the list."""
        return self.place(self.need(lambda: self.find(("table cell", "list item"), name), f"item {name}"), 45)

    def press(self, name, roles=("button", "push button", "check box", "page tab", "menu item", "menu")):
        self.click(self.place(self.need(lambda: self.find(roles, name), f"control {name}")))

    def dialog(self, title):
        self.need(lambda: any(title in t for t in self.titles()), f"window {title}")
        time.sleep(0.4)

    def escape(self):
        for _ in range(6):
            shown = [w for w in self.root.query_tree().children if w.get_attributes().map_state == self.X.IsViewable]
            if len(shown) <= 1:
                return
            self.key("Escape", 0.3)

    def go(self, folder):
        self.key("ctrl+l")
        self.fill(folder)
        self.key("Return", 0.5)

    def other_panel(self):
        """A place low in the right-hand panel."""
        at = self.windows()[0].get_geometry()
        return at.x + at.width * 3 // 4, at.y + at.height - 120

    # The checks' own tools.

    def write(self, name, data):
        os.makedirs(os.path.dirname(f"{self.disk}/{name}"), exist_ok=True)
        with open(f"{self.disk}/{name}", "wb") as f:
            f.write(data)

    def read(self, path):
        try:
            with open(path, "rb") as f:
                return f.read()
        except OSError:
            return None

    def stock(self, *args):
        return subprocess.run(["7z", *args], capture_output=True, text=True, check=False).stdout

    def set(self, **values):
        """Writes settings: name=value, with / for __ (core/models/kv_file_zpfm.cpp)."""
        path = f"{os.environ['XDG_CONFIG_HOME']}/7zpfm/7zpfm.conf"
        os.makedirs(os.path.dirname(path), exist_ok=True)
        lines = (self.read(path) or b"# zpf-kv-2\n").decode().splitlines()
        for name, value in values.items():
            name = name.replace("__", "/").encode().hex()
            lines = [s for s in lines if not s.startswith(name + "=")] + [f"{name}={value.encode().hex()}"]
        with open(path, "w", encoding="utf-8") as f:
            f.write("\n".join([lines[0], *sorted(lines[1:])]) + "\n")

    def say(self, status, name, text):
        print(f"{status:<4}  {name:<22} {self.client or os.path.basename(self.program)}: {text}", flush=True)

    def check(self, name, text, good, got=""):
        self.say("ok" if good else "FAIL", name, text)
        if not good:
            self.failed = True
            print(f"      got {got!r}; windows {self.titles()}"[:300], flush=True)

    def run(self):
        for part in (self.archives, self.files, self.questions, self.menus, self.drags, self.editing, self.cancelling,
                     self.views):
            try:
                part()
            except Exception as e:  # one part that cannot go on does not stop the rest
                self.check("uitests", f"{part.__name__} went to its end", False, str(e))
            if self.app and self.app.poll() is None:
                code = self.close()
                self.check("FM.FILE.EXIT", f"closes after {part.__name__}", code == 0, code)
        return 1 if self.failed else 0

    # The checks. Each part starts the program itself.

    def archives(self):
        data = os.urandom(200000)
        self.write("source/first.txt", b"first")
        self.write("source/deep/data.bin", data)
        self.write("source/closed.txt", b"closed")
        self.write("secret.txt", b"secret")
        os.chmod(f"{self.disk}/source/closed.txt", 0)
        self.stock("a", f"{self.disk}/locked.7z", "-ppass", "-mhe=on", f"{self.disk}/secret.txt")
        archive = f"{self.out}/made.7z"
        self.start(self.disk)
        self.check("FM.START.PATH", "opens the folder it is given", self.wait(lambda: self.find(("table cell",), "source")))
        self.click(self.row("source"))
        self.press("Add")
        self.dialog("Add to Archive")
        self.fill(archive)
        self.press("OK")
        self.wait(lambda: os.path.exists(archive), 15)
        time.sleep(0.8)
        said, listing = self.text(), self.stock("l", "-ba", archive)
        self.check("FM.ADD.RUN", "Add makes an archive", "data.bin" in listing and "first.txt" in listing, listing)
        if os.geteuid():  # root reads every file
            self.check("FM.DLG.MESSAGES", "Add names a file it cannot read, and leaves it out",
                       "closed.txt" in said and "closed.txt" not in listing, (said, listing))
        self.escape()
        self.go(self.out)
        self.click(self.row("made.7z"))
        self.press("Extract")
        self.dialog("Extract")
        self.fill(f"{self.out}/extracted")
        self.press("OK")
        self.check("FM.EXTRACT.RUN", "Extract gives the same bytes",
                   self.wait(lambda: self.read(f"{self.out}/extracted/made/source/deep/data.bin") == data, 15))
        self.escape()
        self.go(f"{self.disk}/locked.7z")
        self.dialog("password")
        self.fill("pass")
        self.key("Return", 0.5)
        self.check("FM.DLG.PASSWORD", "a password opens an archive with encrypted names",
                   self.wait(lambda: self.find(("table cell",), "secret.txt") and not self.find(("table cell",), "source")))

    def files(self):
        self.write("letter.txt", b"new")
        os.makedirs(f"{self.out}/files")
        with open(f"{self.out}/files/letter.txt", "wb") as f:
            f.write(b"old")
        self.start(self.disk)
        for answer, want in (("No", b"old"), ("Yes", b"new")):
            self.click(self.row("letter.txt"))
            self.key("F5")
            self.dialog("Copy")
            self.fill(f"{self.out}/files/")
            self.key("Return", 0.6)
            self.press(answer)
            time.sleep(0.6)
            got = self.read(f"{self.out}/files/letter.txt")
            self.check("FM.DLG.REPLACE", f"Copy To asks before it replaces: {answer}", got == want, got)
            self.escape()
        self.click(self.row("letter.txt"))
        self.key("ctrl+c", 0.4)
        self.go(self.out)
        self.key("ctrl+v")
        self.check("FM.EDIT.CLIPBOARD", "copies a file and pastes it in another folder",
                   self.wait(lambda: self.read(f"{self.out}/letter.txt") == b"new"))

    def questions(self):
        # A name short enough for the question to be one line, which was once cut off.
        looks = [("", {})]
        if self.client == "Qt":  # KDE's own style and dialogs, where they are installed
            looks.append((" in KDE", {"XDG_CURRENT_DESKTOP": "KDE", "KDE_SESSION_VERSION": "6", "KDE_FULL_SESSION": "true"}))
        for look, env in looks:
            self.start(self.disk, **env)
            for name, keys, how in (("FM.FILE.DELETE", "Delete", "Delete"),
                                    ("FM.FILE.DELETE_PERMANENT", "shift+Delete", "Shift+Del")):
                self.write("a.txt", b"x")
                self.click(self.row("a.txt"))
                self.key(keys)
                self.dialog("Delete")
                if how == "Delete":
                    bars = [n for n in self.walk(self.frames()[-1]) if n.get_role_name() == "scroll bar" and self.showing(n)]
                    self.check(name, "the question shows its text whole" + look, not bars)
                # Yes is the default for the Trash, which gives files back, and No for what cannot be undone.
                kept = f"{os.environ['XDG_DATA_HOME']}/Trash/files/a.txt"
                self.key("Return", 0.8)
                self.check(name, f"{how}, then Enter, {'moves it to the Trash' if how == 'Delete' else 'keeps the file'}" + look,
                           os.path.exists(f"{self.disk}/a.txt") != (how == "Delete") and os.path.exists(kept) == (how == "Delete"))
                shutil.rmtree(os.path.dirname(os.path.dirname(kept)), ignore_errors=True)
                self.escape()
                self.write("a.txt", b"x")
                self.click(self.row("a.txt"))
                self.key(keys)
                self.dialog("Delete")
                self.press("Yes")
                self.wait(lambda: not os.path.exists(f"{self.disk}/a.txt"))
                self.check(name, f"{how}, then Yes, {'moves it to the Trash' if how == 'Delete' else 'deletes it'}" + look,
                           not os.path.exists(f"{self.disk}/a.txt") and os.path.exists(kept) == (how == "Delete"))
                shutil.rmtree(os.path.dirname(os.path.dirname(kept)), ignore_errors=True)
                self.escape()
            if look != looks[-1][0]:
                self.close()

    def menus(self):
        self.write("other.txt", b"o")
        self.write("inner.txt", b"inner")
        self.stock("a", f"{self.disk}/packed.7z", f"{self.disk}/inner.txt")
        os.remove(f"{self.disk}/inner.txt")
        self.start(self.disk)
        self.click(self.row("other.txt"))
        self.click(self.row("packed.7z"), 3)
        self.escape()
        self.key("Delete", 0.6)
        said = self.text()
        right = "'packed.7z'" in said
        self.check("FM.CTX.FILE_MENU", "a right-click selects the item it is on, not the one selected before", right, said)
        self.escape()
        if not right:
            return  # the menu's keys below would run another command
        self.click(self.row("packed.7z"), 3)
        time.sleep(0.4)
        # The menu's first item, 7-Zip, opens to Open archive, Open archive as, Extract files, Extract Here.
        if self.client == "Qt":
            self.key("Down")
        self.key("Right", 0.5)
        for _ in range(3):
            self.key("Down")
        self.key("Return")
        self.check("FM.CTX.EXTRACT_HERE", "7-Zip > Extract Here extracts beside the archive",
                   self.wait(lambda: self.read(f"{self.disk}/inner.txt") == b"inner"), sorted(os.listdir(self.disk)))

    def drags(self):
        self.write("moved.txt", b"moved")
        self.write("added.txt", b"added")
        self.stock("a", f"{self.out}/box.7z", f"{self.disk}/other.txt")
        os.makedirs(f"{self.out}/drop")
        self.start(self.disk)
        self.key("F9", 0.6)
        self.key("Tab")
        self.go(f"{self.out}/drop")
        self.drag(self.row("moved.txt"), self.other_panel())
        self.check("FM.PANEL.DND", "drags a file to the other panel",
                   self.wait(lambda: self.read(f"{self.out}/drop/moved.txt") == b"moved"))
        self.escape()
        self.click(self.other_panel())
        self.go(f"{self.out}/box.7z")
        self.drag(self.row("added.txt"), self.other_panel())
        self.dialog("Confirm")
        before = self.stock("l", "-ba", f"{self.out}/box.7z")
        self.press("Yes")
        self.check("FM.ADD.INTO_ARCHIVE", "drags a file into an open archive, after asking",
                   "added.txt" not in before
                   and self.wait(lambda: "added.txt" in self.stock("l", "-ba", f"{self.out}/box.7z")))
        self.escape()
        self.key("F9", 0.5)

    def editing(self):
        editor = f"{self.base}/editor"
        with open(editor, "w", encoding="utf-8") as f:
            f.write('#!/bin/sh\necho edited >> "$1"\nsleep 2.5\n')
        os.chmod(editor, 0o755)
        self.set(FM__Editor=editor)
        self.stock("a", f"{self.out}/edit.7z", f"{self.disk}/other.txt")
        self.start(f"{self.out}/edit.7z")
        self.click(self.row("other.txt"))
        self.key("F4")
        self.wait(lambda: b"edited" in subprocess.run(["grep", "-rh", "edited", os.environ["XDG_CACHE_HOME"]],
                                                      capture_output=True, check=False).stdout)
        time.sleep(3)  # the editor ends
        if any("External file" in t for t in self.titles()):
            self.press("Finished Using File")
        self.dialog("Update")
        self.press("Yes")
        self.check("FM.FILE.EDIT", "a file edited in another program is updated in its archive",
                   self.wait(lambda: "edited" in self.stock("e", "-so", f"{self.out}/edit.7z", "other.txt")))

    def cancelling(self):
        self.write("large.bin", os.urandom(96 << 20))
        self.set(Compression__Options__7z__NumThreads="1")  # slow enough to be cancelled
        os.makedirs(f"{self.out}/cancel")
        self.start(self.disk)
        self.click(self.row("large.bin"))
        self.press("Add")
        self.dialog("Add to Archive")
        self.fill(f"{self.out}/cancel/large.7z")
        self.press("OK")
        self.press("Pause")
        self.check("FM.DLG.PROGRESS", "Pause pauses", self.wait(lambda: self.find(("button", "push button"), "Continue")))
        self.press("Continue")
        self.press("Cancel")
        self.press("Yes")
        self.wait(lambda: not self.find(("button", "push button"), "Pause"))
        time.sleep(0.8)
        self.check("FM.DLG.PROGRESS", "Cancel leaves no archive and no part of one",
                   not os.listdir(f"{self.out}/cancel"), os.listdir(f"{self.out}/cancel"))
        self.escape()
        os.remove(f"{self.disk}/large.bin")

    def views(self):
        self.start(self.disk)
        lists = [mode for mode in range(1, 6) if self.key(f"ctrl+{mode}", 0.5)
                 or self.wait(lambda: self.find(("table cell", "list item", "tree item"), "other.txt"), 3)]
        self.check("FM.VIEW.MODES", "the four view modes and Tree View list the files", len(lists) == 5, lists)
        self.key("ctrl+4", 0.4)
        self.press("Tools")
        self.press("Options...")
        self.dialog("Options")
        self.press("Settings")
        self.press('Show ".." item')
        self.press("OK")
        self.check("FM.OPT.DISPLAY", "a setting made in Options takes effect",
                   self.wait(lambda: self.find(("table cell",), "..")))
        self.key("F9", 0.5)
        self.go(f"{self.disk}/source")
        self.close()
        self.start()
        panels = [n for n in self.walk(self.frames()[0]) if n.get_name() == "Up One Level" and self.showing(n)]
        self.check("FM.START.RESTORE", "a new start restores the panels, the folder and the setting",
                   len(panels) == 2 and self.find(("table cell",), "first.txt") and self.find(("table cell",), ".."),
                   self.titles())
        self.close()
        self.set(Lang="ar")
        self.start(self.disk)
        said = self.text()
        self.check("ZPF.LANG.START", "starts in Arabic", "ملف" in said and "Favorites" not in said, said[:200])


if __name__ == "__main__":
    if sys.argv[1:2] == ["--inside"]:
        sys.exit(inside(*sys.argv[2:4]))
    if len(sys.argv) < 3:
        sys.exit("usage: tests/run uitests [PROGRAM...]")
    sys.exit(0 if outside(sys.argv[1], sys.argv[2:]) else 1)
