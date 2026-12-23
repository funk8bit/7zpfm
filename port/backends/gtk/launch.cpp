// Open, Open Inside, Open Outside, View, Edit and Diff, and the external
// file once its program has ended, as Qt's launch.cpp and program.h.
#include "operations.h"

#include "compress_dialog.h"
#include "localisation.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "worker_thread.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../core/os/fatal_exit.hpp"

#include <glib-unix.h>

#include <cerrno>
#include <climits>
#include <fcntl.h>
#include <memory>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {
bool fail(GtkWindow *parent, const std::string &text, const std::string &title = {}) {
  zpfBox(parent, title.empty() ? zpfTr("Open failed") : title, text);
  return false;
}

std::string externalText(int64_t what, const std::string &argument = {}) {
  return zpfCoreText(zpf_external_text, what, argument.c_str());
}

// What lets a program come to the front: the display's token for it (Wayland's
// xdg-activation, X11's startup id), asked for as the program starts. One asked
// for when the command began, before a copy's progress window or a question, is
// void on KDE once the user has pressed a key in that window (measured on KWin
// 6.8.2). The program is given it under both names, as GIO gives one, and reads
// the one of its display. A display that gives none: the program starts without.
class StartupToken {
public:
  StartupToken(GtkWindow *parent, const std::string &program) {
    GdkDisplay *display = parent ? gtk_widget_get_display(GTK_WIDGET(parent)) : gdk_display_get_default();
    if (!display)
      return;
    context_ = G_APP_LAUNCH_CONTEXT(gdk_display_get_app_launch_context(display));
    // Only X11's startup message reads this: the name it shows while starting.
    const std::string leaf = program.substr(program.rfind('/') + 1);
    GAppInfo *info =
        g_app_info_create_from_commandline(leaf.c_str(), leaf.c_str(), G_APP_INFO_CREATE_NONE, nullptr);
    if (info) {
      id_ = g_app_launch_context_get_startup_notify_id(context_, info, nullptr);
      g_object_unref(info);
    }
  }
  // A token no program took ends what the desktop shows for it.
  ~StartupToken() {
    if (id_ && !handed_)
      g_app_launch_context_launch_failed(context_, id_);
    g_free(id_);
    g_clear_object(&context_);
  }
  StartupToken(const StartupToken &) = delete;
  StartupToken &operator=(const StartupToken &) = delete;
  const char *id() const { return id_; }
  void handed() { handed_ = true; }

private:
  GAppLaunchContext *context_ = nullptr;
  char *id_ = nullptr;
  bool handed_ = false;
};

// Another program, started and watched as Qt's ZpfProgram: its end through
// the descriptor the Linux layer gives (zpf_process_fd), waited on by a
// thread of the watch's own, which takes the time as the program ends and
// posts the end to the main loop; or a 100 ms timer when the system gives no
// descriptor or no thread. It belongs to no window: closing one never ends
// the program, and the watch goes once the program has ended and its end has
// been handled.
class Program {
public:
  using Ended = std::function<void(Program &program, int64_t status)>;
  // The status of a program whose end could not be read (the system
  // collected it: SIGCHLD ignored, which main() undoes at startup).
  static constexpr int64_t kUnknownEnd = INT64_MIN;
  // Starts program (an absolute path, also its argv[0]) with arguments, in
  // folder, with the token parent's display gives; ended runs with its status
  // once it has ended. False, with why in error, when it could not be started.
  static bool spawn(GtkWindow *parent, const std::string &program, const std::vector<std::string> &arguments,
                    const std::string &folder, bool keepOutput, Ended ended, std::string *error) {
    StartupToken token(parent, program);
    std::vector<const char *> argv{program.c_str()};
    for (const auto &argument : arguments)
      argv.push_back(argument.c_str());
    const std::string id = token.id() ? token.id() : "", wayland = "XDG_ACTIVATION_TOKEN=" + id,
                      x11 = "DESKTOP_STARTUP_ID=" + id;
    const char *environment[] = {wayland.c_str(), x11.c_str(), nullptr};
    ZpfProcess *process = nullptr;
    int64_t errnum = 0;
    const int64_t r = zpf_process_start_with(
        program.c_str(), argv.data(), int64_t(argv.size()), folder.empty() ? nullptr : folder.c_str(),
        id.empty() ? nullptr : environment, keepOutput ? ZPF_PROCESS_KEEP_OUTPUT : 0, &process, &errnum);
    if (r != ZPFM_OK) {
      *error = errnum ? zpfCoreText(zpf_system_error_text, errnum) : zpfEngineError(r);
      return false;
    }
    token.handed();
    new Program(process, std::move(ended));
    return true;
  }
  // What it wrote to its error output (its first 4 KiB), with the read's
  // result (zpfProgramOutput).
  std::string output(int64_t *read) const { return zpfProgramOutput(process_, read); }
  // When it ended (g_get_monotonic_time), taken as it ended, not as the main
  // loop came to its end: a loop held meanwhile adds nothing to the time it
  // ran (7zFM waits for its program on a thread of its own). Watched by the
  // timer, it is the last time it was seen running: never later than its end.
  gint64 endedAt() const { return endedAt_; }

private:
  Program(ZpfProcess *process, Ended ended) : process_(process), ended_(std::move(ended)) {
    const int64_t fd = zpf_process_fd(process_);
    std::thread waiter;
    const int64_t waiting =
        fd >= 0 ? zpfStartThread(waiter, [this, fd] { untilEnded(int(fd)); }) : int64_t(ZPFM_ERR_THREAD);
    if (waiting == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (waiting == ZPFM_OK)
      waiter.detach();
    else
      source_ = g_timeout_add(100, polled, this);
  }
  ~Program() { zpf_process_free(process_); }
  // The waiting thread: the descriptor readable is the program ended. The
  // watch lasts until the main loop has handled what is posted here, and
  // nothing of it is touched after.
  void untilEnded(int fd) noexcept {
    GPollFD watched{fd, G_IO_IN, 0};
    while (g_poll(&watched, 1, -1) < 0 && errno == EINTR) {
    }
    endedAt_ = g_get_monotonic_time();
    g_idle_add_full(G_PRIORITY_DEFAULT, arrived, this, nullptr);
  }
  // An end not yet there to collect (a wait that failed) is looked for by
  // the timer from here on.
  static gboolean arrived(gpointer program) {
    return zpfBarrier([&]() -> gboolean {
      auto *self = static_cast<Program *>(program);
      if (self->look() == G_SOURCE_CONTINUE)
        self->source_ = g_timeout_add(100, polled, self);
      return G_SOURCE_REMOVE;
    });
  }
  static gboolean polled(gpointer program) {
    return zpfBarrier([&] { return static_cast<Program *>(program)->look(); });
  }
  gboolean look() {
    int64_t status = 0;
    const int64_t r = zpf_process_wait(process_, 0, &status);
    if (r == 0) {
      if (source_)
        endedAt_ = g_get_monotonic_time();
      return G_SOURCE_CONTINUE;
    }
    // Nothing looks again once its end is handled, which can show windows:
    // the timer goes first.
    if (source_)
      g_source_remove(source_);
    if (r < 0)
      status = kUnknownEnd;
    const Ended ended = std::move(ended_);
    ended(*this, status);
    delete this;
    return G_SOURCE_REMOVE;
  }
  ZpfProcess *process_;
  Ended ended_;
  guint source_ = 0;
  gint64 endedAt_ = g_get_monotonic_time();
};

// The panel an item was opened from, as long as it lasts (the window's
// thread only): its widget, which the panel holds until it goes. A program
// that ends after it has gone leaves its copy for recovery, as Qt's whose
// owner has gone.
class PanelRef {
public:
  explicit PanelRef(ZpfGtkPanel *panel) : panel_(panel) { g_weak_ref_init(&widget_, panel->widget()); }
  ~PanelRef() { g_weak_ref_clear(&widget_); }
  PanelRef(const PanelRef &) = delete;
  PanelRef &operator=(const PanelRef &) = delete;
  ZpfGtkPanel *get() {
    GObject *widget = static_cast<GObject *>(g_weak_ref_get(&widget_));
    if (!widget)
      return nullptr;
    g_object_unref(widget);
    return panel_;
  }
  // The window the panel is in, the boxes' parent.
  GtkWindow *window() {
    ZpfGtkPanel *panel = get();
    GtkRoot *root = panel ? gtk_widget_get_root(panel->widget()) : nullptr;
    return root && GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr;
  }

private:
  ZpfGtkPanel *panel_;
  GWeakRef widget_;
};

// The desktop's opener, xdg-open, as PATH finds it; empty, with the failure
// said, when it finds none.
std::string desktopOpener(GtkWindow *parent) {
  const std::string search = zpfEnvironmentBytes("PATH");
  const std::string found = zpfSizedString([&](char *out, int64_t capacity) {
    return zpf_command_program("xdg-open", search.c_str(), out, capacity);
  });
  if (found.empty())
    fail(parent, zpfTr("Cannot start external program: ") +
                     zpfCoreText(zpf_system_error_text, int64_t(ENOENT)) + " : " + "xdg-open");
  return found;
}

// Executables, shell scripts and desktop launchers, by content and name: the
// shared Linux layer's types (zpf_desktop_launcher_type), told by GIO's
// content types (the shared MIME database Qt's QMimeDatabase reads), as
// Qt's nativeExecutable. A folder, FIFO, device or socket is none of these;
// a file that cannot be read is told by its name.
bool nativeExecutable(const std::string &path) {
  struct stat st{};
  const bool found = !zpfStat(path.c_str(), st);
  if (found && !S_ISREG(st.st_mode))
    return false;
  guchar data[4096];
  gsize got = 0;
  const int fd = found ? zpfOpenRead(path.c_str(), O_NONBLOCK) : -1;
  if (fd >= 0) {
    ssize_t n;
    do
      n = read(fd, data, sizeof data);
    while (n < 0 && errno == EINTR);
    got = n > 0 ? gsize(n) : 0;
    close(fd);
  }
  const std::string leaf = zpfNative(path.substr(path.rfind('/') + 1).c_str());
  gboolean uncertain = FALSE;
  char *type = g_content_type_guess(leaf.c_str(), fd >= 0 ? data : nullptr, got, &uncertain);
  bool launcher = false;
  for (int64_t i = 0; const char *each = zpf_desktop_launcher_type(i); ++i)
    launcher = launcher || g_content_type_is_a(type, each);
  g_free(type);
  return launcher;
}

// The shared core open-safety policy, for the item at path (empty: the name
// only). A disguised name is refused; a desktop open of an executable,
// script or launcher asks first, with Cancel as the default. The mode is the
// link's target's, so a link to a document is one.
bool openSafety(GtkWindow *parent, const std::string &name, const std::string &path, int64_t purpose) {
  const bool native = purpose == ZPF_OPEN_PURPOSE_DESKTOP && !path.empty() && nativeExecutable(path);
  int64_t reasons = 0;
  const int64_t decision = zpf_open_safety_path(name.c_str(), purpose, path.empty() ? nullptr : path.c_str(),
                                                native ? 1 : 0, &reasons);
  if (decision < 0)
    return fail(parent, zpfEngineError(decision));
  if (decision == ZPF_OPEN_ALLOW)
    return true;
  const std::string text = zpfCoreText(zpf_open_safety_text, name.c_str(), decision, reasons);
  if (decision == ZPF_OPEN_REFUSE)
    return fail(parent, text);
  return zpfAsk(parent, zpfTr("Open"), text, {zpfTr("Open"), zpfTr("&Cancel")}, 1, 1) == 0;
}

// The external-file notice, titled title, saying text (G-04's small window,
// "externalNotice"): finished, then Keep Recovery, the default, which keeps
// the copies. With check, the explanation below and "Show this next time",
// checked. True for finished; *cleared when the check box was cleared.
bool noticeBox(GtkWindow *parent, const std::string &title, const std::string &text,
               const std::string &finished, bool check, bool *cleared) {
  bool shown = true;
  const int said = zpfAsk(parent, title, text, {finished, externalText(ZPF_EXTERNAL_TEXT_KEEP)}, 1, 1,
                          check ? externalText(ZPF_EXTERNAL_TEXT_SHOW_AGAIN) : std::string(), &shown,
                          "externalNotice", check ? externalText(ZPF_EXTERNAL_TEXT_EXPLAIN) : std::string());
  *cleared = check && !shown;
  return said == 0;
}

// Names handed to an external program: a relative path of real components
// (the shared core naming rule). They name items that exist, so a '\\' is a
// name byte, as the system and upstream on POSIX take it.
bool safeName(const std::string &name) {
  return zpf_name_check(name.c_str(), int64_t(name.size()), ZPF_NAME_PATH) == 0;
}

// One step of a copy's lifecycle (zpfm_external.h), run on a worker in its
// progress window, as Qt's runStep. The window lists what the step's events
// name, then, when the step failed or was cancelled, the lines failed gives
// for its message (the core's words for a failure of the copy itself; empty
// for the archive's) or else the result's reason.
using Step = std::function<int64_t(const ZpfmUpdateCallbacks *, char *message, int64_t capacity)>;
using Failed =
    std::function<std::vector<std::string>(const std::string &message, int64_t result, int64_t firstListed)>;
int64_t runStep(GtkWindow *parent, const std::string &name, const Step &step, const Failed &failed) {
  ZpfGtkProgress window(ZPF_OPERATION_EXTERNAL, parent);
  ZpfWorkerState state;
  state.gui = &window;
  state.events = &window.events();
  const ZpfmUpdateCallbacks events{
      sizeof(events),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  // The step writes its message once.
  std::vector<char> message(65536, '\0');
  return zpfRunWorker(
      window, state, [&] { return state.result = step(&events, message.data(), int64_t(message.size())); },
      [&](int64_t active) {
        // The step's bytes, without file counts.
        const zpf_progress_update now = state.snapshot(active);
        window.update({now.total, now.completed, -1, -1, -1, active}, window.title(), name);
        state.drain(window);
      },
      [&](int64_t) {
        state.drain(window);
        if (state.result != ZPFM_OK)
          for (const auto &line : failed(message.data(), state.result, state.firstListed))
            if (!line.empty())
              window.addMessage(line);
      });
}
// The lines of a step that failed: its message, a row a line, or the
// result's reason when the step stopped at it or nothing listed says it. A
// cancel says nothing.
std::vector<std::string> lineList(const std::string &text) {
  std::vector<std::string> lines;
  for (size_t at = 0;;) {
    const size_t end = text.find('\n', at);
    lines.push_back(text.substr(at, end == std::string::npos ? std::string::npos : end - at));
    if (end == std::string::npos)
      return lines;
    at = end + 1;
  }
}
std::vector<std::string> reasonLines(const std::string &message, int64_t result, int64_t firstListed) {
  if (result == ZPFM_ERR_ABORTED)
    return {};
  return message.empty() ? std::vector<std::string>{zpfOperationResult(firstListed, result)}
                         : lineList(message);
}

// A configured command (FM/Viewer, FM/Editor or FM/Diff, zpf_command_read)
// with its program resolved, as Qt's configuredCommand. No program for an
// empty Diff command; error says why there is none to start.
struct Command {
  std::string program;
  std::vector<std::string> arguments;
};
bool configuredCommand(int64_t which, Command &out, std::string *error) {
  const std::string desktop = zpfEnvironmentBytes("XDG_CURRENT_DESKTOP"),
                    search = zpfEnvironmentBytes("PATH");
  const std::string cannot = externalText(ZPF_EXTERNAL_TEXT_CANNOT_START);
  // The words, each ended by its NUL, read at the size the core says they
  // need. Out of memory, a setting's read outside any operation, throws:
  // the fatal exit, as zpfDiffConfigured's.
  int64_t r = ZPFM_OK;
  std::vector<std::string> words = zpfSizedTexts(
      [&](char *buffer, int64_t capacity, int64_t *count) {
        return zpf_command_read(which, desktop.empty() ? nullptr : desktop.c_str(), search.c_str(), buffer,
                                capacity, count);
      },
      &r);
  if (r == ZPFM_ERR_NOT_FOUND) {
    *error = cannot + "\n" + externalText(ZPF_EXTERNAL_TEXT_NO_PROGRAM);
    return false;
  }
  if (r != ZPFM_OK) {
    *error = cannot + "\n" + zpfEngineError(r);
    return false;
  }
  out = {};
  out.arguments = std::move(words);
  if (out.arguments.empty())
    return true;
  const std::string first = out.arguments.front();
  out.arguments.erase(out.arguments.begin());
  out.program = zpfSizedString([&](char *program, int64_t capacity) {
    return zpf_command_program(first.c_str(), search.c_str(), program, capacity);
  });
  // One found that is not an executable regular file is not found
  // (zpf_command_program).
  if (out.program.empty()) {
    *error = cannot + "\n" + zpfCoreText(zpf_system_error_text, int64_t(ENOENT)) + " : " + first;
    return false;
  }
  return true;
}

// A copy staged in the store, for one item of an archive's view; for one
// not staged, the staging's result.
struct Copy {
  std::shared_ptr<ZpfGtkScratchItem> item;
  std::shared_ptr<ZpfExternalFile> file;
  std::string path;
  int64_t result = ZPFM_OK;
};
// Stages member name of identity into a new recovery item: an empty copy
// when it was not (said, the item discarded) or was cancelled.
Copy stageCopy(GtkWindow *parent, const ZpfGtkPanel::Identity &identity, const std::string &name,
               int64_t purpose) {
  Copy copy;
  auto item = std::make_shared<ZpfGtkScratchItem>(ZPF_SCRATCH_RECOVERY);
  if (item->path.empty()) {
    fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_TEMP_FOLDER, item->error.c_str()));
    return copy;
  }
  ZpfExternalFile *staged = nullptr;
  const int64_t result = runStep(
      parent, name,
      [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t capacity) {
        std::string scratch;
        return zpf_external_stage(identity.get(), name.c_str(), item->path.c_str(), purpose, callbacks,
                                  &staged, zpfTextLookup, &scratch, message, capacity);
      },
      reasonLines);
  // A copy that never reached a program is not a recovery copy.
  if (result != ZPFM_OK) {
    zpf_external_free(staged);
    if (!item->remove())
      fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, item->error.c_str()));
    copy.result = result;
    return copy;
  }
  copy.item = item;
  copy.file.reset(staged, zpf_external_free);
  copy.path = zpfSizedString(
      [staged](char *path, int64_t capacity) { return zpf_external_path(staged, path, capacity); });
  return copy;
}
// Discards a copy no program received (it is not kept for recovery), saying
// a failure with its folder.
void discard(GtkWindow *parent, Copy &copy) {
  if (copy.item && !copy.item->remove())
    fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, copy.item->error.c_str()));
  copy = {};
}
// Reads a copy back on a worker: its state, or the failure (negative) when
// it could not be read, which the window said, then kept, or the read was
// cancelled.
int64_t checkCopy(GtkWindow *parent, const Copy &copy, const std::string &name, const std::string &kept) {
  int64_t state = -1;
  const int64_t result = runStep(
      parent, name,
      [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t capacity) {
        std::string scratch;
        return zpf_external_check(copy.file.get(), &callbacks->read, &state, zpfTextLookup, &scratch, message,
                                  capacity);
      },
      [&](const std::string &message, int64_t result, int64_t firstListed) {
        if (result == ZPFM_ERR_ABORTED)
          return std::vector<std::string>{};
        auto lines = reasonLines(message, result, firstListed);
        lines.push_back(kept);
        return lines;
      });
  return result == ZPFM_OK ? state : result;
}

// What a desktop opener that failed says (zpf_external_opener_text): its
// error output, kept by the shared Linux layer in a file without a name, and
// how it ended. One a signal ended that wrote nothing has its signal named
// (zpf_process_status_text), where the status alone would be minus a number;
// an error output that could not be read is said after how it ended
// (zpf_process_unread_text), not taken for one that wrote nothing.
std::string openerFailed(const std::string &name, int64_t status, const Program &program) {
  int64_t read = 0;
  std::string output = program.output(&read);
  if (read < 0 || (status < 0 && output.find_first_not_of(" \t\r\n") == std::string::npos))
    output = std::string("xdg-open") + " : " + zpfCoreText(zpf_process_status_text, status) +
             (read < 0 ? "\n" + zpfCoreText(zpf_process_unread_text, read) : std::string());
  return zpfCoreText(zpf_external_opener_text, name.c_str(), status, output.c_str());
}

// The external file once its program has ended, as the core plans it
// ("ZPF_EXTERNAL", as Qt's handedBack): the notice, the copy read back with
// a progress window, written into identity's view after upstream's
// question, the panel listed again where it still shows that archive, and
// the copy removed or kept. name is the member, source the folder it was
// opened from; flags the plan's: UNOPENED, the opener could not open the
// copy, or DIFF, Diff's copies, nothing written back.
void handedBack(const std::shared_ptr<PanelRef> &owner, std::vector<Copy> copies,
                const ZpfGtkPanel::Identity &identity, const std::string &name, const std::string &source,
                int64_t elapsed, int64_t flags) {
  GtkWindow *parent = owner->window();
  const bool diff = (flags & ZPF_EXTERNAL_PLAN_DIFF) != 0;
  std::vector<const char *> items;
  if (!diff)
    items.push_back(name.c_str());
  for (const auto &copy : copies)
    items.push_back(copy.path.c_str());
  const ZpfPlanInput input{0,
                           nullptr,
                           nullptr,
                           flags,
                           diff ? nullptr : source.c_str(),
                           nullptr,
                           elapsed,
                           items.data(),
                           int64_t(items.size())};
  zpfFollowPlan(
      parent, externalText(diff ? ZPF_EXTERNAL_TEXT_DIFF_TITLE : ZPF_EXTERNAL_TEXT_TITLE), "ZPF_EXTERNAL",
      input,
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        const std::string title = step.title ? step.title : "", text = step.text ? step.text : "";
        // The copy a run step names.
        Copy *stepped = &copies.front();
        for (auto &each : copies)
          if (step.path && each.path == step.path)
            stepped = &each;
        Copy &copy = *stepped;
        const std::string leaf = copy.path.substr(copy.path.rfind('/') + 1);
        if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_EXTERNAL_PLAN_MODIFIED)
          // Diff's changed copies: Keep Recovery, the default, keeps them.
          return zpfAsk(parent, title, text, {step.name, externalText(ZPF_EXTERNAL_TEXT_KEEP)}, 1, 1) == 0
                     ? ZPF_PLAN_OK
                     : ZPF_PLAN_CANCEL;
        if (step.kind == ZPF_PLAN_DIALOG) {
          bool cleared = false;
          const bool done = noticeBox(parent, title, text, step.name,
                                      (step.flags & ZPF_EXTERNAL_PLAN_SHOW_AGAIN) != 0, &cleared);
          if (cleared) {
            given = "hidden";
            gave = true;
          }
          return done ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_OK) {
          fail(parent, text, title);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          const int said = zpfAsk(parent, title, text, {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 0, 2);
          return said == 0 ? ZPF_PLAN_YES : said == 1 ? ZPF_PLAN_NO : ZPF_PLAN_CANCEL;
        }
        if (step.what == ZPF_EXTERNAL_PLAN_CHECK)
          return checkCopy(parent, copy, leaf, text);
        if (step.what == ZPF_EXTERNAL_PLAN_WRITABLE) {
          int64_t reason = 0;
          const int64_t writable = zpf_external_writable(identity.get(), &reason);
          return writable < 0 ? writable : writable ? ZPF_OPERATION_MUTATION_WRITABLE : reason;
        }
        if (step.what == ZPF_EXTERNAL_PLAN_REMOVE) {
          // Only the copy as last read goes, then its folder when nothing
          // else is in it; the failure's words given. Once it is gone the
          // store forgets its item: a failure of that (out of memory, a
          // broken session) is the step's.
          std::string scratch;
          std::vector<char> message(65536, '\0');
          int64_t removed = zpf_external_remove(copy.file.get(), zpfTextLookup, &scratch, message.data(),
                                                int64_t(message.size()));
          given = message.data();
          if (removed == ZPFM_OK && !copy.item->remove()) {
            removed = copy.item->failed;
            given = copy.item->error;
          }
          gave = !given.empty();
          return removed;
        }
        int64_t reason = 0;
        return runStep(
            parent, name,
            [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t capacity) {
              std::string scratch;
              return zpf_external_writeback(copy.file.get(), identity.get(), name.c_str(), callbacks, &reason,
                                            zpfTextLookup, &scratch, message, capacity);
            },
            [&](const std::string &message, int64_t result, int64_t firstListed) {
              // Any failure, a cancel too, says the copy was not written back.
              std::vector<std::string> lines = lineList(text);
              const auto why =
                  result == ZPFM_ERR_NOT_SUPPORTED && message.empty()
                      ? std::vector<std::string>{zpfCoreText(zpf_operation_mutation_reason_text, reason)}
                      : reasonLines(message, result, firstListed);
              lines.insert(lines.end(), why.begin(), why.end());
              return lines;
            });
      },
      [&](const ZpfPlanStep &) {
        ZpfGtkPanel *panel = owner->get();
        if (!panel || !identity)
          return;
        // The panel shows the archive as this process left it, also after an
        // earlier update replaced the view it was opened from.
        const auto physical = [](const ZpfGtkPanel::Identity &id) {
          const char *value = nullptr;
          return id &&
                         zpf_operation_identity_get(id.get(), ZPF_OPERATION_IDENTITY_PHYSICAL, &value) ==
                             ZPFM_OK &&
                         value
                     ? std::string(value)
                     : std::string();
        };
        const auto shown = panel->identity();
        std::string why;
        if (shown && physical(shown) == physical(identity) && !panel->refresh(&why) && !why.empty())
          fail(owner->window(), zpfArg(zpfTr("Archive updated, but the panel could not refresh: %1"), {why}),
               externalText(ZPF_EXTERNAL_TEXT_TITLE));
      });
}

// Hands one item to another program, as Qt's external: a file on disk as it
// is; an archive member from a copy staged in the store, checked once the
// program has finished with it, written back after upstream's question,
// then removed. outOfMemory, when given, is set when the staging ran out of
// memory, which its window said.
bool external(ZpfGtkPanel *panel, int64_t item, std::string name, int64_t mode, GtkWindow *parent,
              bool *outOfMemory = nullptr) {
  const bool text = mode == ZPFM_OPEN_VIEW || mode == ZPFM_OPEN_EDIT;
  const int64_t purpose = text ? ZPF_OPEN_PURPOSE_TEXT : ZPF_OPEN_PURPOSE_DESKTOP;
  // Whether it is a folder, unread, hands nothing over, said.
  int64_t read = ZPFM_OK;
  const bool directory = panel->itemIsFolder(item, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  const int64_t provider = panel->providerKind();
  std::string source = panel->path();
  const auto identity = panel->identity();
  if (!safeName(name))
    return fail(parent, zpfTr("Unsafe external file name."));
  const auto joined = [](const std::string &folder, const std::string &leaf) {
    return (folder.empty() || folder.back() == '/' ? folder : folder + "/") + leaf;
  };
  if ((panel->flatView() || panel->treeShown()) && !identity) {
    const std::string path = joined(source, name);
    source = path.substr(0, path.rfind('/'));
    name = path.substr(path.rfind('/') + 1);
  }
  // Never execute misleading names or path traversal supplied by an archive.
  if (!identity && name.find('/') != std::string::npos)
    return fail(parent, zpfTr("Unsafe external file name."));
  // A member is staged from the view as it was retained (zpfm_external.h).
  if (provider != ZPFM_PROVIDER_FS && !identity)
    return fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
  Command command;
  std::string error;
  if (text) {
    if (!configuredCommand(mode == ZPFM_OPEN_EDIT ? 1 : 0, command, &error))
      return fail(parent, error);
  } else {
    command.program = desktopOpener(parent);
    if (command.program.empty())
      return false;
  }
  Copy copy;
  std::string path = joined(source, name);
  if (provider != ZPFM_PROVIDER_FS) {
    if (directory)
      return fail(parent, zpfTr("Open Outside requires an archive file, not a directory."));
    copy = stageCopy(parent, identity, name, purpose);
    if (!copy.file) {
      if (outOfMemory)
        *outOfMemory = copy.result == ZPFM_ERR_NO_MEM;
      return false;
    }
    path = copy.path;
  }
  const std::string shown = path.substr(path.rfind('/') + 1);
  // A declined copy was never handed out: it goes.
  if (!text && !openSafety(parent, copy.file ? shown : name, path, ZPF_OPEN_PURPOSE_DESKTOP)) {
    discard(parent, copy);
    return false;
  }
  const auto owner = std::make_shared<PanelRef>(panel);
  const gint64 started = g_get_monotonic_time(); // the program starts just after
  command.arguments.push_back(path);
  std::string reason;
  const bool running = Program::spawn(
      parent, command.program, command.arguments, path.substr(0, path.rfind('/')), !text,
      [=](Program &program, int64_t status) {
        if (!owner->get())
          return; // the copy is kept for recovery
        // As upstream: an editor's exit status is not a failure; only a
        // desktop opener that could not open the file is, and then nothing
        // has the copy. A program the opener started may have the copy all
        // the same: only the copy as staged goes, one changed meanwhile is
        // kept and named. An end that could not be read tells nothing: the
        // copy goes on as after any program.
        if (!text && status != 0 && status != Program::kUnknownEnd) {
          fail(owner->window(), openerFailed(shown, status, program));
          if (copy.file && owner->get())
            handedBack(owner, {copy}, identity, name, source, -1, ZPF_EXTERNAL_PLAN_UNOPENED);
          return;
        }
        if (copy.file)
          handedBack(owner, {copy}, identity, name, source, (program.endedAt() - started) / 1000, 0);
      },
      &reason);
  if (!running) {
    discard(parent, copy);
    return fail(parent, (text ? externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n"
                              : zpfTr("Cannot start external program: ")) +
                            reason);
  }
  return true;
}

// Opens one item as the core's open plan says (zpf_open_plan), as Qt's
// openRow; outOfMemory as external's.
bool openItem(ZpfGtkPanel *panel, int64_t item, int64_t mode, int64_t steps, GtkWindow *parent,
              bool *outOfMemory = nullptr) {
  // An item whose name cannot be read opens nothing, said.
  std::string name;
  if (const int64_t named = panel->itemName(item, &name); named != ZPFM_OK)
    return fail(parent, zpfEngineError(named));
  if ((steps & ZPF_OPEN_STEP_CHECK) && !openSafety(parent, name, {}, ZPF_OPEN_PURPOSE_TEXT))
    return false;
  if (steps & ZPF_OPEN_STEP_NAVIGATE) {
    // Whether it is a folder, likewise.
    int64_t result = ZPFM_OK;
    const bool folder = panel->itemIsFolder(item, &result);
    if (result != ZPFM_OK)
      return fail(parent, zpfEngineError(result));
    std::string error;
    if (panel->enter(name, folder, "", &error, &result))
      return true;
    switch (zpf_open_next(steps, mode, result)) {
    case ZPF_OPEN_NEXT_SILENT:
      return false;
    case ZPF_OPEN_NEXT_EXTERNAL:
      break;
    default:
      // The route's open said once, in the core's words: a password
      // that failed is upstream's "Wrong password?", and nothing goes to
      // another program. A refusal before or after it says its own words.
      if (panel->navigationFailed().empty())
        return error.empty() ? false : fail(parent, error);
      return fail(parent, zpfCoreText(zpf_open_failure_text, steps, mode, result,
                                      panel->navigationFailed().c_str(), panel->navigationDetail().c_str()));
    }
  }
  if (!(steps & ZPF_OPEN_STEP_EXTERNAL))
    return true;
  return external(panel, item, name, ZPFM_OPEN_OUTSIDE, parent, outOfMemory);
}

// One item, as Qt's zpfLaunch: View and Edit hand a file to the configured
// program, its name checked first; Open, Open Inside and Open Outside as
// the plan says.
bool launch(const ZpfEngineLink *link, ZpfGtkPanel *panel, int64_t item, int64_t mode, GtkWindow *parent) {
  if (!panel->folder() || item < 0)
    return false;
  if (panel->inspection() && !panel->identity())
    return fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
  if (!link || !(link->caps & ZPFM_CAP_LAUNCH))
    return fail(parent, zpfTr("External launch capability unavailable."));
  // An item whose name, or whether it is a folder, cannot be read opens
  // nothing, said.
  std::string name;
  int64_t read = panel->itemName(item, &name);
  const bool folder = read == ZPFM_OK && panel->itemIsFolder(item, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  if (mode == ZPFM_OPEN_VIEW || mode == ZPFM_OPEN_EDIT) {
    if (folder)
      return fail(parent, zpfTr("Select a file to view or edit."));
    // A disguised name is refused before anything is handed over: an
    // archive's item by the name its copy is written under, and one whose
    // written name cannot be made is not checked by another, said.
    std::string written;
    if (const int64_t made = panel->writtenName(name, &written); made != ZPFM_OK)
      return fail(parent, zpfEngineError(made));
    if (!openSafety(parent, written, {}, ZPF_OPEN_PURPOSE_TEXT))
      return false;
    return external(panel, item, name, mode, parent);
  }
  const int64_t steps = zpf_open_plan(name.c_str(), mode, folder ? 1 : 0, 1);
  if (steps < 0)
    return fail(parent, zpfTr("Invalid launch mode."));
  return openItem(panel, item, mode, steps, parent);
}

// The item the core focuses, -1 for ".." or none; a focus that cannot be
// read is none, with the read's failure in *result.
int64_t focusedItem(ZpfGtkPanel *panel, int64_t *result) {
  const int64_t row = panel->focusRow(result);
  return row >= 0 ? panel->itemAt(guint(row)) : -1;
}
} // namespace

void zpfLaunchSelection(const ZpfEngineLink *link, ZpfGtkPanel *panel, int64_t mode, GtkWindow *parent) {
  ZpfmFolder *folder = panel->folder();
  if (!folder)
    return;
  // "..", focused, goes up as the core's open plan says: Open while it is
  // selected, whatever else is, Open Inside.
  int64_t focused = 0, selected = 0;
  if (panel->dots() && (mode == ZPFM_OPEN_DEFAULT || mode == ZPFM_OPEN_INSIDE) &&
      zpf_display_parent_state(folder, &focused, &selected) == ZPFM_OK && focused &&
      zpf_open_plan("..", mode, selected ? ZPF_OPEN_PARENT_SELECTED : ZPF_OPEN_PARENT, 1) ==
          ZPF_OPEN_STEP_UP) {
    std::string error;
    if (!panel->up(&error) && !error.empty())
      zpfBox(parent, "7zpfm", error);
    return;
  }
  // Open Outside on "..", selected alone: the folder above, with the system's
  // program.
  int64_t items = 0;
  if (panel->dots() && zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &items) == ZPFM_OK && !items &&
      zpf_display_parent_state(folder, &focused, &selected) == ZPFM_OK && focused && selected &&
      zpf_open_plan("..", mode, ZPF_OPEN_PARENT_SELECTED, 1) == ZPF_OPEN_STEP_PARENT) {
    const std::string above = zpfSizedString([&, path = panel->path()](char *out, int64_t capacity) {
      return zpf_open_parent_folder(path.c_str(), out, capacity);
    });
    if (!above.empty())
      zpfOpenOutsidePath(parent, above);
    return;
  }
  // As upstream's EditItem, View counts the totals of the folders among the
  // operated items first, whatever is focused, and opens nothing once it has
  // (the core's open plan, ZPF_OPEN_STEP_TOTALS).
  // A focus, or a focused item's name or whether it is a folder, that cannot
  // be read opens nothing, said.
  int64_t read = ZPFM_OK;
  const int64_t item = focusedItem(panel, &read);
  std::string focusedName;
  if (item >= 0)
    read = panel->itemName(item, &focusedName);
  const bool focusedFolder = item >= 0 && read == ZPFM_OK && panel->itemIsFolder(item, &read);
  if (read != ZPFM_OK) {
    fail(parent, zpfEngineError(read));
    return;
  }
  const int64_t first = zpf_open_plan(focusedName.c_str(), mode, focusedFolder ? 1 : 0, 1);
  if (first > 0 && (first & ZPF_OPEN_STEP_TOTALS)) {
    std::string error;
    const bool counted = panel->countOperatedFolders(&error);
    if (!error.empty())
      zpfBox(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE), error);
    if (counted)
      return;
  }
  if (mode == ZPFM_OPEN_VIEW || mode == ZPFM_OPEN_EDIT || mode == ZPFM_OPEN_INSIDE) {
    launch(link, panel, item, mode, parent);
    return;
  }
  // A selection that cannot be counted is no empty one: nothing opens, said.
  int64_t count = 0;
  if (const int64_t counted = ZPF_CALL(link, folder_sel_count)(folder, ZPFM_SEL_OPERATED, &count);
      counted != ZPFM_OK) {
    fail(parent, zpfEngineError(counted));
    return;
  }
  if (count <= 0)
    return;
  // As upstream: more than 20 items open nothing; otherwise each is opened,
  // and one that fails is reported while the rest are still opened. Out of
  // memory ends the operation, the rest unopened, even where 7zFM goes on
  // (the product rules): a staging that ran out, its window having said it.
  if (!zpf_open_selection_allowed(count)) {
    fail(parent, externalText(ZPF_EXTERNAL_TEXT_TOO_MANY));
    return;
  }
  if (!(link->caps & ZPFM_CAP_LAUNCH)) {
    fail(parent, zpfTr("External launch capability unavailable."));
    return;
  }
  if (panel->inspection() && !panel->identity()) {
    fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  // The operated items in the folder's order, as upstream's loop takes
  // them, each planned before any opens: an Open can list the panel again.
  struct Planned {
    int64_t item, steps;
  };
  std::vector<Planned> plan;
  for (int64_t i = 0; i < count; ++i) {
    // An operated item that cannot be read is no other's: nothing opens,
    // said.
    int64_t each = -1;
    if (const int64_t at = ZPF_CALL(link, folder_sel_at)(folder, ZPFM_SEL_OPERATED, i, &each);
        at != ZPFM_OK) {
      fail(parent, zpfEngineError(at));
      return;
    }
    if (each < 0)
      continue;
    // An item whose name, or whether it is a folder, cannot be read is
    // planned by no other: nothing opens, said.
    std::string name;
    read = panel->itemName(each, &name);
    const bool directory = read == ZPFM_OK && panel->itemIsFolder(each, &read);
    if (read != ZPFM_OK) {
      fail(parent, zpfEngineError(read));
      return;
    }
    const int64_t steps = zpf_open_plan(name.c_str(), mode, directory ? 1 : 0, count);
    if (steps < 0) {
      fail(parent, zpfTr("Invalid launch mode."));
      return;
    }
    plan.push_back({each, steps});
  }
  bool outOfMemory = false;
  for (const auto &planned : plan) {
    // An item of a folder the panel has left (an Open entered another) is
    // no longer there to open.
    if (panel->folder() != folder)
      break;
    openItem(panel, planned.item, mode, planned.steps, parent, &outOfMemory);
    // As upstream's loop: a folder entered from several items is the last.
    if (outOfMemory || (planned.steps & ZPF_OPEN_STEP_LAST))
      break;
  }
}

void zpfOpenInsideAs(ZpfGtkPanel *panel, const char *format, GtkWindow *parent) {
  // On "..", the parent: a folder (OpenFocusedItemAsInternal).
  int64_t focused = 0, selected = 0;
  if (!panel->folder())
    return;
  if (panel->dots() && zpf_display_parent_state(panel->folder(), &focused, &selected) == ZPFM_OK && focused) {
    std::string error;
    if (!panel->up(&error) && !error.empty())
      zpfBox(parent, "7zpfm", error);
    return;
  }
  // A focus that cannot be read opens nothing, said.
  int64_t read = ZPFM_OK;
  const int64_t item = focusedItem(panel, &read);
  if (read != ZPFM_OK) {
    fail(parent, zpfEngineError(read));
    return;
  }
  if (item < 0)
    return;
  std::string error;
  int64_t result = ZPFM_OK;
  // A cancel, and a file that is not an archive, say nothing, as upstream's
  // do; a password declined after one failed is upstream's "Wrong
  // password?" (zpf_open_failure_text).
  std::string name;
  if (const int64_t named = panel->itemName(item, &name); named != ZPFM_OK) {
    fail(parent, zpfEngineError(named));
    return;
  }
  if (panel->enter(name, false, format, &error, &result))
    return;
  // The route's open in the core's words; a refusal before or after it in
  // its own.
  const std::string said =
      panel->navigationFailed().empty()
          ? error
          : zpfCoreText(zpf_open_failure_text, ZPF_OPEN_STEP_NAVIGATE, int64_t(ZPFM_OPEN_INSIDE), result,
                        panel->navigationFailed().c_str(), panel->navigationDetail().c_str());
  if (!said.empty())
    fail(parent, said);
}

int64_t zpfDiffConfigured() {
  // The words' size and number; the words themselves are not needed.
  int64_t words = 0;
  const int64_t needed = zpf_command_read(2, nullptr, nullptr, nullptr, 0, &words);
  if (needed == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return needed < 0 ? needed : int64_t(needed > 0 && words > 0);
}

void zpfDiffSelection(const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent) {
  if (!panel->folder() || !link)
    return;
  // A setting that could not be read is not one left empty: Diff says why
  // it does not start.
  const int64_t configured = zpfDiffConfigured();
  if (configured < 0)
    fail(parent, externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + zpfEngineError(configured));
  if (configured <= 0)
    return;
  Command command;
  std::string error;
  if (!configuredCommand(2, command, &error)) {
    fail(parent, error);
    return;
  }
  struct Input {
    std::string source, name;
    int64_t provider;
    bool flat, inspection;
    ZpfGtkPanel::Identity identity;
    bool folder;
  };
  // A name that cannot be read is no other's: it pairs with nothing and
  // tells no folder from a file, so Diff starts nothing, said; so does an
  // IS_FOLDER, or the folder's count of items, that cannot be read.
  int64_t unread = ZPFM_OK;
  const auto snapshot = [link, &unread](ZpfGtkPanel *p, const std::string &name) {
    bool folder = false;
    // Every item the folder lists, not the rows shown: in Tree view a
    // selected item hidden in a collapsed folder has no row.
    int64_t items = 0;
    if (unread == ZPFM_OK)
      unread = ZPF_CALL(link, folder_get_num_items)(p->folder(), &items);
    std::string each;
    for (int64_t item = 0; item < items && unread == ZPFM_OK; ++item)
      if ((unread = p->itemName(item, &each)) == ZPFM_OK && each == name)
        folder = p->itemIsFolder(item, &unread);
    return Input{p->path(),     name,  p->providerKind(), p->flatView() || p->treeShown(), p->inspection(),
                 p->identity(), folder};
  };
  // The pair as upstream's CApp::DiffFiles makes it (zpf_diff_pair): each
  // panel's first two operated items, in the core's order. A selection that
  // cannot be counted, or an operated item that cannot be read, pairs with
  // nothing either.
  const auto names = [link, &unread](ZpfGtkPanel *p, int64_t *count) {
    std::vector<std::string> out;
    *count = 0;
    if (unread == ZPFM_OK)
      unread = ZPF_CALL(link, folder_sel_count)(p->folder(), ZPFM_SEL_OPERATED, count);
    for (int64_t i = 0; i < *count && i < 2 && unread == ZPFM_OK; ++i) {
      int64_t item = -1;
      std::string name;
      if ((unread = ZPF_CALL(link, folder_sel_at)(p->folder(), ZPFM_SEL_OPERATED, i, &item)) == ZPFM_OK &&
          (unread = p->itemName(item, &name)) == ZPFM_OK)
        out.push_back(std::move(name));
    }
    return out;
  };
  int64_t count = 0, otherCount = -1;
  const auto mine = names(panel, &count);
  const bool second = other && other->folder();
  const auto theirs = second ? names(other, &otherCount) : std::vector<std::string>{};
  if (unread != ZPFM_OK) {
    fail(parent, zpfEngineError(unread));
    return;
  }
  std::vector<const char *> mineList, theirList;
  for (const auto &n : mine)
    mineList.push_back(n.c_str());
  for (const auto &n : theirs)
    theirList.push_back(n.c_str());
  int64_t which = 0;
  int64_t paired = ZPFM_OK;
  const std::string secondName = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_diff_pair(count, mineList.data(), panel->flatView() || panel->treeShown() ? 1 : 0,
                             second ? otherCount : -1, theirList.data(),
                             second && (other->flatView() || other->treeShown()) ? 1 : 0, &which, out,
                             capacity);
      },
      &paired);
  // Only NOT_FOUND is no pair: any other failure, out of memory among them,
  // is said in the engine's words.
  if (paired != ZPFM_OK && paired != ZPFM_ERR_NOT_FOUND) {
    fail(parent, zpfEngineError(paired));
    return;
  }
  if (paired != ZPFM_OK || mine.empty()) {
    fail(parent, externalText(ZPF_EXTERNAL_TEXT_NO_PAIR));
    return;
  }
  const std::vector<Input> inputs = {snapshot(panel, mine[0]), snapshot(which ? other : panel, secondName)};
  if (unread != ZPFM_OK) {
    fail(parent, zpfEngineError(unread));
    return;
  }
  // Only a file of an archive is handed over: a folder would give all its
  // files. Nothing is extracted for it.
  for (const auto &input : inputs)
    if (input.folder && input.provider != ZPFM_PROVIDER_FS && input.provider != ZPFM_PROVIDER_VOLUMES) {
      fail(parent, externalText(ZPF_EXTERNAL_TEXT_NOT_FILE) + " : " + input.name);
      return;
    }
  std::vector<Copy> copies;
  std::vector<std::string> paths;
  const auto stop = [&](const std::string &why) {
    for (auto &copy : copies)
      discard(parent, copy);
    if (!why.empty())
      fail(parent, why);
  };
  for (const auto &input : inputs) {
    std::string source = input.source, name = input.name;
    if (!safeName(name))
      return stop(zpfTr("Unsafe Diff input name."));
    if (!openSafety(parent, name, {}, ZPF_OPEN_PURPOSE_TEXT))
      return stop({});
    if ((input.inspection || input.provider != ZPFM_PROVIDER_FS) && input.provider != ZPFM_PROVIDER_VOLUMES &&
        !input.identity)
      return stop(zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    if (input.provider == ZPFM_PROVIDER_VOLUMES)
      return stop(zpfTr("Diff is unavailable for Volumes."));
    const std::string joined = (source.empty() || source.back() == '/' ? source : source + "/") + name;
    if (input.flat && !input.identity) {
      source = joined.substr(0, joined.rfind('/'));
      name = joined.substr(joined.rfind('/') + 1);
    }
    if (input.provider == ZPFM_PROVIDER_FS) {
      // As upstream does, a filesystem item is passed as it is, folder or
      // file, and a path that has gone is left to the tool.
      paths.push_back(joined);
      continue;
    }
    auto copy = stageCopy(parent, input.identity, name, ZPF_OPEN_PURPOSE_TEXT);
    if (!copy.file)
      return stop({});
    copies.push_back(copy);
    paths.push_back(copy.path);
  }
  const auto owner = std::make_shared<PanelRef>(panel);
  const gint64 started = g_get_monotonic_time(); // the program starts just after
  std::vector<std::string> arguments = command.arguments;
  arguments.insert(arguments.end(), paths.begin(), paths.end());
  std::string reason;
  if (!Program::spawn(
          parent, command.program, arguments, paths.front().substr(0, paths.front().rfind('/')), false,
          [=](Program &program, int64_t) {
            // As upstream's, the tool's exit status is not read: a diff tool
            // exits non-zero when the files differ. The copies go on as the
            // core plans Diff's (ZPF_EXTERNAL_PLAN_DIFF).
            if (owner->get() && !copies.empty())
              handedBack(owner, copies, nullptr, {}, {}, (program.endedAt() - started) / 1000,
                         ZPF_EXTERNAL_PLAN_DIFF);
          },
          &reason))
    stop(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + reason);
}

bool zpfOpenOutsidePath(GtkWindow *parent, const std::string &path) {
  const bool root = path == "/";
  const std::string name = root ? path : path.substr(path.rfind('/') + 1);
  if (!root && !safeName(name))
    return fail(parent, zpfTr("Unsafe external file name."));
  const std::string opener = desktopOpener(parent);
  if (opener.empty() || (!root && !openSafety(parent, name, path, ZPF_OPEN_PURPOSE_DESKTOP)))
    return false;
  // A failure after parent has closed is said over the window it was over.
  const std::shared_ptr<GWeakRef> over(new GWeakRef[2], [](GWeakRef *refs) {
    g_weak_ref_clear(&refs[0]);
    g_weak_ref_clear(&refs[1]);
    delete[] refs;
  });
  g_weak_ref_init(&over.get()[0], parent);
  g_weak_ref_init(&over.get()[1], parent ? gtk_window_get_transient_for(parent) : nullptr);
  std::string reason;
  const bool running = Program::spawn(
      parent, opener, {path}, root ? path : path.substr(0, path.rfind('/')), true,
      [over, name](Program &program, int64_t status) {
        if (status == 0 || status == Program::kUnknownEnd)
          return;
        GObject *shown = static_cast<GObject *>(g_weak_ref_get(&over.get()[0]));
        if (!shown)
          shown = static_cast<GObject *>(g_weak_ref_get(&over.get()[1]));
        fail(shown ? GTK_WINDOW(shown) : nullptr, openerFailed(name, status, program));
        if (shown)
          g_object_unref(shown);
      },
      &reason);
  if (!running)
    return fail(parent, externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + reason);
  return true;
}

int64_t zpfLeaveArchiveLevels(ZpfRoute *route, int64_t leaving, GtkWindow *parent) {
  std::unique_ptr<ZpfGtkScratchItem> recovery; // the item the plan keeps a copy in
  return zpfFollowPlan(
      parent, externalText(ZPF_EXTERNAL_TEXT_UPDATE_TITLE),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return zpf_route_leave_plan(route, 0, leaving, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, std::string &given, bool &gave) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_OK) {
          zpfBox(parent, step.title, step.text);
          return ZPF_PLAN_OK;
        }
        // Yes and No only, Yes the default: upstream's Cancel also leaves it.
        if (step.kind == ZPF_PLAN_QUESTION)
          return zpfAsk(parent, step.title, step.text, {zpfTr("&Yes"), zpfTr("&No")}, 0, 1, {}, nullptr,
                        "leaveLevel") == 0
                     ? ZPF_PLAN_YES
                     : ZPF_PLAN_NO;
        if (step.what == ZPF_LEAVE_PLAN_RECOVERY) {
          // Delete Temporary Files lists it; the plan says where the copy
          // went, or why no item was made (out of memory: the item's fatal exit).
          recovery = std::make_unique<ZpfGtkScratchItem>(ZPF_SCRATCH_RECOVERY);
          given = recovery->path.empty() ? recovery->error : recovery->path;
          gave = true;
          return recovery->path.empty() ? recovery->failed : ZPFM_OK;
        }
        if (step.what == ZPF_LEAVE_PLAN_DISCARD) {
          // One that cannot be removed stays in the store: the plan says so.
          if (!recovery || recovery->remove())
            return ZPFM_OK;
          given = recovery->error;
          gave = true;
          return recovery->failed;
        }
        ZpfOperationIdentity *raw = nullptr, *now = nullptr;
        int64_t result = zpf_route_level(route, step.flags, &raw, nullptr, 0);
        const ZpfGtkPanel::Identity level(raw, zpf_operation_identity_free);
        if (step.what == ZPF_LEAVE_PLAN_KEEP) {
          // The copy kept in the item on a worker, in its window: onto
          // another filesystem the whole archive is copied. One not kept
          // there lists nothing: the plan says where the copy is.
          if (!level)
            return result < 0 ? result : ZPFM_ERR_INTERNAL;
          std::string kept;
          result = ZPFM_ERR_INTERNAL;
          ZpfWorkerState state;
          ZpfGtkProgress window(step.title, parent);
          zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
            const int64_t size = zpf_operation_identity_keep_in(level.get(), step.path, nullptr, 0, nullptr);
            if (size > 0) {
              kept.assign(size_t(size), '\0');
              result = zpf_operation_identity_keep_in(level.get(), step.path, &kept[0], size, &events->read);
            } else {
              result = size < 0 ? size : ZPFM_ERR_INTERNAL;
            }
            return int64_t(ZPFM_OK);
          });
          if (result != ZPFM_OK)
            return result;
          given = kept.c_str();
          gave = true;
          return ZPFM_OK;
        }
        // The level written into the one above as its copy now is; one that
        // cannot start says why.
        if (level)
          result = zpf_operation_identity_current(level.get(), &now);
        const ZpfGtkPanel::Identity current(now, zpf_operation_identity_free);
        if (!current) {
          result = result < 0 ? result : ZPFM_ERR_INTERNAL;
          given = zpfEngineError(result);
          gave = true;
          return result;
        }
        ZpfWorkerState state;
        ZpfGtkProgress window(step.title, parent);
        return zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
          return zpf_operation_mutation_update_parent(current.get(), events);
        });
      },
      [](const ZpfPlanStep &) {}, false);
}
