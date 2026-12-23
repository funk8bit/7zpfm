# Tests

An optional suite for 7zpfm. You do not need it to build, install or contribute
to 7zpfm. It is an alarm for something badly broken, not a proof that everything
works.

## Running it

It needs macOS or Linux, and what
[building 7zpfm](../docs/build.md#prerequisites) already needs. From the source
root:

```sh
tests/run
```

It builds a small test program and runs it. On a recent computer that takes about
half a minute, build included; a run stops itself at 30 minutes. It does not use
the network. If stock 7-Zip is on your `PATH`, as `7zz` or `7z`, it is used too.

A second part works the applications' windows. It runs only when you ask for it,
and takes about a minute and a half once they are built:

```sh
tests/run uitests                       # builds this system's applications and works them
tests/run uitests path/to/bin/7zpfm     # works these programs instead, such as a download
tests/run uitests path/to/7zpfm.app     # the same on macOS
```

On Linux it needs Xvfb, `dbus-run-session`, at-spi2-core, `7z`, and Python's
`Xlib` and `gi`, and is skipped, saying what is missing, without them. Each
application gets a screen of its own that you do not see, with its own home
folder, settings, Trash and message bus, so you can go on using the computer.

On macOS it needs stock 7-Zip, and Accessibility for the program you run it from,
such as Terminal: macOS asks the first time, and the setting is in System Settings,
Privacy & Security. macOS has no private screen, so the application opens on yours
and takes the keys and the mouse: leave the computer alone until it ends. It sends
no key unless 7zpfm is in front, and stops working a window when another
application stays there. Its files, settings and Trash are on a disk image that it
makes and removes, and what the clipboard held is put back.

Everything the suite builds and writes goes in `build-tests/`, beside `tests/`,
which you can delete at any time; one check, of a move to another disk, also uses a
folder in `/dev/shm` on Linux, or a small disk image attached there on macOS, and
removes it. It does not use your 7zpfm settings, change
your own files or put anything in the Trash.

## Reading the output

Each check prints one line: its result, an ID and what was checked.

| Result | Meaning |
|---|---|
| `ok` | It gave the right answer. |
| `FAIL` | It did not; the lines below say what differed. |
| `skip` | It could not run here, and the line says why. A check for the other system, or one that needs stock 7-Zip, is skipped. This is not a failure. |

The IDs are those of [user-actions.md](../docs/user-actions.md), which lists
everything a user can do in 7zpfm. `tests/run` exits with 1 if anything failed,
and then keeps the files that run wrote and says where they are.

## What it checks

Almost all of 7zpfm's behaviour is in a core that the macOS, Qt and GTK
applications share. The checks call that core's functions
([port/abi/](../port/abi)) as the applications do, then compare the files or the
answers that come back. They cover:

- **Archives:** creating, opening, extracting, testing and changing them, with
  passwords, volumes, archives inside archives, and checksum files.
- **Files on disk:** copying, moving, renaming, deleting, linking, splitting and
  combining, and what is kept when one of these is cancelled or fails part way.
- **Safety:** archives that try to write outside their folder, damaged archives,
  unusual names, very long paths, and temporary or open files left behind.
- **Decisions:** what the dialogs, menus, settings, command line and drag and drop
  offer and answer.

Python and stock 7-Zip make some of the archives and read back some that 7zpfm
wrote, so that a mistake 7zpfm made both in writing and in reading would show.

`uitests` gives the applications keys and the mouse as a person does, then looks
at the files, or at what the window's controls say:

- adding, extracting, passwords, and editing a file from an archive in another
  program
- copying, replacing, the clipboard, and dragging between the panels and into an
  archive
- the delete questions, in KDE's style too on Linux, and what the context menu acts on
- Pause and Cancel, the view modes, Options, Arabic, and closing and starting again

Neither checks how the windows look, nor 7-Zip's own engine, which 7-Zip's author
tests.

## Files

| File | Purpose |
|---|---|
| `run` | Builds what a part needs, runs it and reports. `tests/run actions` is the same as `tests/run`, and `tests/run all` runs every part. The `launch` and `speed` parts, meant for starting each application and for time and memory, are not written yet and only print `skip`. |
| `actions.cpp` | The checks. Each is one function, with a comment that names its IDs; `main`, at the end, runs them in order. |
| `uitests.py` | The checks of the windows on Linux. Each group is one method, and `run` lists them in order. |
| `uitests.swift` | The same groups on macOS. |
| `CMakeLists.txt` | Builds `actions.cpp` with the core. The applications' own build never uses it. |
| `sample.rar` | A small RAR archive, since 7zpfm reads RAR but cannot create it. It is `testfile.rar5.cbr` from [rar-test-files](https://github.com/ssokolow/rar-test-files), released under CC0. |

## Checking by hand

Before a release, try these in each application. `uitests` has already worked most
of them, which leaves how they look, and the desktop around them: drag and drop
with other programs, the Trash, Wayland and dark mode.

- drag and drop between the panels, and to and from the desktop
- copying and pasting files, and deleting to the Trash
- opening and editing a file from an archive in another program
- the Add, Extract and Options dialogs
- the replace, password and progress windows, and Cancel during a long operation
- one and two panels, Tree View and the other view modes, and the context menu
- Help (F1), a right-to-left language and dark mode
- closing the window and opening it again
