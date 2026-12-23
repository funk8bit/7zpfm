/* main.cpp — the GTK frontend's entry point (plain GTK 4 through its C API).
 *
 * The command line is read before GTK starts (zpf_cli_parse: --help,
 * --version, --reset-settings, Dolphin's menus, a desktop's action, a
 * path), so GIO's own parser never sees it; the engine is negotiated before
 * any window exists, one that does not link said on stderr alone, and every
 * other failure is a named refusal, never an empty window. The window is one
 * GtkApplication's, with no application id (ZPF_DESKTOP_ID is not a valid
 * one) and non-unique, as 7zFM and Qt start a process each time; the program
 * name ZPF_DESKTOP_ID ties its windows to the desktop entry. A desktop's
 * action other than Open runs without it, in a window of its own
 * (runDesktopAction).
 *
 * The probe build (zpf_fm_gtk_probes) adds its probes through the seams
 * (seams.h), which the application leaves empty.
 */
#include <gtk/gtk.h>

#include "desktop_integration.h"
#include "engine_link.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "seams.h"
#include "window.h"
#include "../../abi/launch/zpfm_cli.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/options/zpfm_options.h"
#include "../../core/os/fatal_exit.hpp"
#include "../../specs/about_spec.h"

#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

namespace {

// A message the command line says once the catalogue is loaded: a template
// marked for translation after its prefix; with none, the core's words for
// the command line's error (zpf_cli_text).
struct CliMessage {
  const char *prefix;
  const char *text;
};

struct Options {
  ZpfCli cli{sizeof(ZpfCli), 0, 0, 0, 0, 0, 0, 0};
  const char *start_path = nullptr;
  std::vector<CliMessage> messages;
};

// This frontend's lines after the core's usage text.
std::string usageExtras() {
  return "       " + zpfTr("engine: internally linked; external engine overrides are refused") + "\n";
}
std::string usageText() {
  return zpfCoreText(zpf_cli_usage_text) + usageExtras();
}

// This frontend's own option, as Qt's release build takes it: an engine
// path, which a build with the engine linked in refuses.
int64_t frontendOption(void *user, int64_t argc, const char *const *argv, int64_t i, int64_t *) {
  auto &opt = *static_cast<Options *>(user);
  if (std::strcmp(argv[i], "--engine") != 0)
    return 0;
  if (i + 1 >= argc) {
    opt.messages.push_back({"7zpfm: ", ZPF_TEXT("--engine needs a path")});
    return -1;
  }
  opt.messages.push_back(
      {"7zpfm: ", ZPF_TEXT("external engine overrides are not supported in release builds")});
  return -1;
}

// 0 to go on, 1 to end with status 0 (--help), -1 to end with status 2.
int parseArgs(int argc, char **argv, Options &opt) {
  const int64_t parsed = zpf_cli_parse(argc, argv, frontendOption, &opt, &opt.cli);
  if (parsed == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (parsed != ZPFM_OK) {
    opt.messages.push_back({"7zpfm: ", ZPF_TEXT("Unknown error")});
    return -1;
  }
  if (opt.cli.error == ZPF_CLI_ERR_OPTION)
    return -1;
  if (opt.cli.error != ZPF_CLI_OK) {
    opt.messages.push_back({"", nullptr});
    return -1;
  }
  if (opt.cli.mode == ZPF_CLI_HELP)
    return 1;
  if (const char *path = std::getenv("ZPF_ENGINE_PATH"); path && *path) {
    opt.messages.push_back(
        {"7zpfm: ", ZPF_TEXT("external engine overrides are not supported in release builds")});
    return -1;
  }
  if (opt.cli.start_path >= 0)
    opt.start_path = argv[opt.cli.start_path];
  return 0;
}

// What the command line has to say, in the user's language: on stderr and,
// with a display to show it on, in a box, as upstream's 7zG shows a
// command-line error (GUI.cpp). The usage text asked for goes to stdout.
void sayCommandLine(int argc, char **argv, const Options &opt) {
  ZpfEngineLink link;
  char detail[256];
  const bool linked = zpf_engine_link_open("internal", &link, detail, sizeof detail) == ZPF_LINK_OK;
  zpfLoadSavedLanguage(linked ? &link : nullptr);
  zpf_engine_link_close(&link);
  std::string text;
  for (const auto &message : opt.messages) {
    if (!message.text) {
      text += zpfCoreText(zpf_cli_text, static_cast<const ZpfCli *>(&opt.cli),
                          static_cast<const char *const *>(argv));
      if (opt.cli.error == ZPF_CLI_ERR_UNKNOWN || opt.cli.error == ZPF_CLI_ERR_USAGE)
        text += usageExtras();
      continue;
    }
    text += std::string(message.prefix) + zpfTr(message.text) + "\n";
  }
  std::fputs(text.c_str(), stderr);
  if (opt.cli.mode == ZPF_CLI_HELP && opt.messages.empty())
    std::fputs(usageText().c_str(), stdout);
  (void)argc;
  if (!opt.messages.empty() && zpf_desktop_has_display() && gtk_init_check()) {
    zpfApplyDirection();
    while (!text.empty() && text.back() == '\n')
      text.pop_back();
    zpfBox(nullptr, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE), text);
  }
}

// --reset-settings: the settings of the scope given reset.
int resetSettings(ZpfEngineLink &link, ZpfLinkStatus st, const char *reason, int64_t scope) {
  const int64_t rc = st == ZPF_LINK_OK && ZPF_HAS(&link, settings_reset)
                         ? ZPF_CALL(&link, settings_reset)(scope)
                         : ZPFM_ERR_NOT_SUPPORTED;
  if (rc == ZPFM_OK) {
    std::printf("settings-reset-ok scope=%d\n", int(scope));
  } else {
    // Why, and for a store that cannot be read that resetting all of it
    // replaces it (zpf_settings_reset_text); then the record scripts read.
    const std::string why = zpfCoreText(zpf_settings_reset_text, rc, scope);
    if (!why.empty())
      std::fprintf(stderr, "7zpfm: %s\n", why.c_str());
    std::fprintf(stderr, "settings-reset-failed code=%lld engine=%s\n", (long long)rc, reason);
  }
  zpf_engine_link_close(&link);
  return rc == ZPFM_OK ? 0 : 3;
}

// --install-dolphin-menu and --remove-dolphin-menu: Dolphin's service menus
// installed as the 7-Zip page sets them, or removed, as Qt's registerDesktop:
// the page's saved values, and upstream's defaults for one that cannot be
// read, as the menus take it; what cannot be read is said on stderr.
int registerDesktop(ZpfEngineLink &link, ZpfLinkStatus st, const char *detail, bool install) {
  std::string error;
  if (install) {
    ZpfContextMenuOptions saved{};
    const char *failed = nullptr;
    const int64_t rc = zpf_context_menu_options(
        st == ZPF_LINK_OK && ZPF_HAS(&link, settings_get) ? ZPF_CALL(&link, settings_get) : nullptr, &saved,
        &failed);
    if (st != ZPF_LINK_OK)
      std::fprintf(stderr, "7zpfm: %s\n", *detail ? detail : zpf_link_reason_name(st));
    else if (rc != ZPFM_OK)
      std::fprintf(stderr, "7zpfm: %s\n",
                   zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, failed, rc).c_str());
    // The settings file as the window says it: one that cannot be read gives
    // the menus upstream's defaults.
    if (st == ZPF_LINK_OK && ZPF_HAS(&link, settings_store_warning_text))
      if (const std::string warning = zpfCoreText(ZPF_CALL(&link, settings_store_warning_text));
          !warning.empty())
        std::fprintf(stderr, "7zpfm: %s\n", warning.c_str());
    error = zpfDesktopMenuInstall(saved.flags, saved.cascaded != 0, saved.icons != 0);
  } else {
    error = zpfDesktopMenuRemove();
  }
  zpf_engine_link_close(&link);
  if (!error.empty())
    std::fprintf(stderr, "%s\n", error.c_str());
  return error.empty() ? 0 : 3;
}

// --version: 7zpfm's version and the engine's. An engine linked without its
// handlers' registrations reports no archive format.
int printVersion(ZpfEngineLink &link, ZpfLinkStatus st, const char *reason, const char *detail) {
  int64_t formats = 0;
  if (st == ZPF_LINK_OK && ZPF_CALL(&link, format_count)(&formats) == ZPFM_OK)
    std::printf("7zpfm %s: 7-Zip engine %s, %lld archive formats\n", zpf_about::productVersion,
                link.engine_version, (long long)formats);
  else
    std::fprintf(stderr, "7zpfm: engine unavailable: %s %s\n", reason, detail);
  zpf_engine_link_close(&link);
  return st == ZPF_LINK_OK && formats > 0 ? 0 : 3;
}

// Says on stderr, which a desktop launcher does not show, and in a box when
// GTK has a display, that 7zpfm cannot start, and why.
void sayCannotStart(const std::string &reason) {
  const std::string text = zpfArg(zpfTr("Cannot start 7zpfm: %1"), {reason});
  std::fprintf(stderr, "7zpfm: %s\n", text.c_str());
  if (gdk_display_get_default())
    zpfBox(nullptr, "7zpfm", text);
}

// The application's window, made before the start opens its panels: shown
// once the application activates, what the start says then said in it.
struct Shown {
  ZpfGtkWindow *window;
  ZpfCommandPlan *start;
};

void activate(GtkApplication *app, gpointer data) {
  zpfBarrier([&] {
    auto &shown = *static_cast<Shown *>(data);
    GtkWindow *window = shown.window->window();
    // The panel that was current keeps the focus, whatever GTK focuses first.
    const int current = shown.window->currentPanel();
    gtk_window_set_application(window, app);
    gtk_window_present(window);
    shown.window->setCurrentPanel(current);
    // What the start says once the window shows, as Qt's zpfStartWarnings
    // and zpfLanguageWarning: before anything the user does reaches it (at
    // input's priority, added first).
    g_idle_add_full(
        G_PRIORITY_DEFAULT,
        [](gpointer data) -> gboolean {
          return zpfBarrier([&]() -> gboolean {
            auto &shown = *static_cast<Shown *>(data);
            if (!zpfGtkSeams().starting || !zpfGtkSeams().starting(shown.start)) {
              zpfStartWarnings(shown.start, *shown.window);
              zpfLanguageWarning(shown.window->window());
            }
            shown.start = nullptr;
            return G_SOURCE_REMOVE;
          });
        },
        &shown, nullptr);
    if (zpfGtkSeams().shown)
      zpfGtkSeams().shown(shown.window);
  });
}

// --desktop-action: a 7-Zip command on the file manager's selection (paths,
// as text), as Qt's runDesktopAction: in a window of its own, never shown,
// with one panel and the 7-Zip submenu's commands over it, after what the
// start and the language say. Each command waits for the windows it shows,
// so 7zpfm ends once the whole command has, however many it opened and
// closed; a selection refused is said in a box, status 3, as is a start
// plan that does not reach the window.
int runDesktopAction(ZpfEngineLink &link, ZpfmCtx *ctx, const char *action,
                     const std::vector<std::string> &paths) {
  // The password question keeps its Show password in the link's settings,
  // as the application's window has it keep it.
  zpfPasswordSettings() = {ZPF_HAS(&link, settings_get) ? ZPF_CALL(&link, settings_get) : nullptr,
                           ZPF_HAS(&link, settings_set) ? ZPF_CALL(&link, settings_set) : nullptr};
  ZpfGtkPanel panel(&link, ctx);
  GtkWindow *window = GTK_WINDOW(gtk_window_new());
  zpfSetWindowTitle(window, "7zpfm");
  auto menus = std::make_unique<ZpfGtkMenuBar>(window, &link, &panel);
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append(GTK_BOX(box), menus->bar());
  gtk_box_append(GTK_BOX(box), panel.widget());
  gtk_window_set_child(window, box);
  // A start plan that fails or ends before its window shows has said why
  // (out of memory, the fatal exit): the action stops, status 3, and nothing
  // runs, as Qt's.
  if (!zpfStartWarnings(&link, window)) {
    gtk_window_destroy(window);
    return 3;
  }
  zpfLanguageWarning(window);
  int status = 0;
  std::string error;
  // A cancel says nothing, as a cancelled start does.
  if (!menus->invokePaths(action, paths, &error) && !error.empty()) {
    status = 3;
    zpfBox(window, "7zpfm", error);
  }
  gtk_window_destroy(window);
  menus.reset();
  return status;
}

} // namespace

namespace {

int run(int argc, char **argv) {
  // 7zpfm collects the programs it starts: a SIGCHLD left ignored by
  // whatever started it would have the system collect them.
  struct sigaction child{};
  if (!sigaction(SIGCHLD, nullptr, &child) && child.sa_handler == SIG_IGN)
    std::signal(SIGCHLD, SIG_DFL);
  Options opt;
  const int parsed = parseArgs(argc, argv, opt);
  if (!opt.messages.empty() || parsed > 0)
    sayCommandLine(argc, argv, opt);
  if (parsed != 0)
    return parsed > 0 ? 0 : 2;
  ZpfEngineLink link;
  char detail[256] = {};
  const ZpfLinkStatus st = zpf_engine_link_open("internal", &link, detail, sizeof detail);
  const char *reason = zpf_link_reason_name(st);
  zpfLoadSavedLanguage(st == ZPF_LINK_OK ? &link : nullptr);
  if (opt.cli.mode == ZPF_CLI_RESET)
    return resetSettings(link, st, reason, opt.cli.reset_scope);
  if (opt.cli.mode == ZPF_CLI_VERSION)
    return printVersion(link, st, reason, detail);
  if (opt.cli.mode == ZPF_CLI_MENU_INSTALL || opt.cli.mode == ZPF_CLI_MENU_REMOVE)
    return registerDesktop(link, st, detail, opt.cli.mode == ZPF_CLI_MENU_INSTALL);
  // The window's tie to the desktop entry, before GTK starts.
  g_set_prgname(ZPF_DESKTOP_ID);
  g_set_application_name("7zpfm");
  if (!gtk_init_check()) {
    // GTK's own words for it (gtk_init: "cannot open display"), in the
    // user's language as the sentence around them is.
    sayCannotStart(zpfTr("cannot open display"));
    zpf_engine_link_close(&link);
    return 3;
  }
  // The loaded language's direction for every window, and the
  // application's icon.
  zpfApplyDirection();
  zpfUseApplicationIcon();
  // The internal engine that does not link (its context or its version
  // unread, other than for memory): said on stderr alone, as Qt says a
  // refused engine, in the words Dolphin's menus use for it.
  if (st != ZPF_LINK_OK) {
    std::fprintf(stderr, "7zpfm: %s\n", *detail ? detail : reason);
    zpf_engine_link_close(&link);
    return 3;
  }
  // The core's own text in the frontend's language.
  ZPF_CALL(&link, language_install)(zpfCatalogue());
  // A desktop's action (Dolphin's service menus): its paths, the system's
  // bytes, as text. Open is the application's window at its one item, as
  // Qt's, once the selection is taken as the core takes it; every other
  // action runs in a window of its own.
  const char *action = nullptr;
  std::vector<std::string> paths;
  if (opt.cli.mode == ZPF_CLI_DESKTOP_ACTION) {
    action = argv[opt.cli.action];
    for (int64_t k = opt.cli.first_path; k < argc; ++k)
      paths.push_back(zpfTextBytes(argv[k]));
    if (!std::strcmp(action, "open")) {
      std::string folder, refused;
      std::vector<std::string> names;
      if (!zpfDesktopSelection(action, paths, &folder, &names, &refused)) {
        zpfBox(nullptr, "7zpfm", refused);
        zpf_engine_link_close(&link);
        return 3;
      }
      opt.start_path = argv[argc - 1];
      action = nullptr;
    }
  }
  if (!action && zpfGtkSeams().opening)
    zpfGtkSeams().opening();
  // Without an engine context there is no panel: say why and end, before
  // any window shows.
  ZpfmCtx *ctx = nullptr;
  const int64_t opened = zpfGtkSeams().refuseContext && zpfGtkSeams().refuseContext()
                             ? ZPFM_ERR_NO_MEM
                             : ZPF_CALL(&link, open)(nullptr, &ctx);
  if (opened == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (opened != ZPFM_OK || !ctx) {
    if (ctx)
      ZPF_CALL(&link, close)(ctx);
    sayCannotStart(zpfEngineError(opened != ZPFM_OK ? opened : ZPFM_ERR_INTERNAL));
    zpf_engine_link_close(&link);
    return 3;
  }
  if (action) {
    const int status = runDesktopAction(link, ctx, action, paths);
    ZPF_CALL(&link, close)(ctx);
    zpf_engine_link_close(&link);
    return status;
  }
  int status = 0;
  {
    // The window's panels open as the core's start plan says, before it
    // shows; a start path that does not open says why and ends 7zpfm
    // (silently after a cancel), with no window shown.
    ZpfGtkWindow window(GTK_WINDOW(g_object_new(GTK_TYPE_APPLICATION_WINDOW, nullptr)), &link, ctx);
    std::string said;
    Shown shown{&window, zpfStartPanels(window, opt.start_path, &said)};
    if (!shown.start) {
      status = said.empty() ? 0 : 3;
    } else {
      if (!window.modesWarning().empty())
        window.panel(window.currentPanel())->setWarning(window.modesWarning());
      GtkApplication *app = gtk_application_new(nullptr, G_APPLICATION_NON_UNIQUE);
      g_signal_connect(app, "activate", G_CALLBACK(activate), &shown);
      // The program's name alone: its arguments are 7zpfm's, read above.
      status = g_application_run(G_APPLICATION(app), 1, argv);
      zpf_command_plan_free(shown.start);
      g_object_unref(app);
    }
  }
  ZPF_CALL(&link, close)(ctx);
  zpf_engine_link_close(&link);
  return status;
}

} // namespace

// As upstream's WinMain (FM.cpp) catches what its start and end throw: an
// exception outside the main loop ends 7zpfm as one inside it does. An
// allocation failure that reaches std::terminate (a destructor's) ends at the
// fatal exit too.
int main(int argc, char **argv) {
  zpf::out_of_memory_exit_at_terminate();
  try {
    return run(argc, argv);
  } catch (...) {
    zpfFatal();
  }
}
