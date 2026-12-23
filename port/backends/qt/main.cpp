/* main.cpp — Qt backend entry point for the 7zpfm Linux port.
 *
 * The engine is negotiated over the flat-C seam BEFORE any window or model
 * exists, and every failure is a named, visible refusal — never a window or a
 * table that lies.
 *
 * Product modes (mutually exclusive): the GUI (default; "-- FOLDER" opens a
 * folder), --version, --desktop-action, Dolphin menu install/remove and
 * --reset-settings. A refused engine (a developer build's, loaded by path) prints to
 * stderr and exits 3 with no window.
 *
 * The test-only build (target zpf_fm_qt_probes, never installed) adds its
 * probes through zpfMainHook (main_window.h; the project's tests), which the
 * application leaves empty.
 * Engine path (developer builds): --engine <path> > env ZPF_ENGINE_PATH > compiled default.
 */
#include <QApplication>
#include <climits>
#include <QStatusBar>
#include "os_names.h"
#include "widget_localisation.h"
#include "plain_message.h"
#include <QMainWindow>
#include "menu_bar.h"
#include <QMenuBar>
#include <QMenu>
#include <QTimer>
#include <QEvent>

#include <signal.h>
#include <stdio.h>
#include <cstdlib>
#include <exception>
#include <new>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "engine_link.h"
#include "engine_error.h"
#include "folder_model.h"
#include "start_panels.h"
#include "panel.h"
#include "layout_window.h"
#include "main_window.h"
#include "sevenzip_menu.h"
#include "operations.h"
#include "desktop_integration.h"
#include "../../abi/options/zpfm_options.h"
#include "../../abi/launch/zpfm_cli.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../core/os/fatal_exit.hpp"
#include "../../specs/about_spec.h"

namespace {

const char *kWindowTitle = "7zpfm";

typedef struct Options {
  const char *engine_path;
  const char *start_path; /* GUI/window initial folder override */
  int desktop_registration;
  const char *desktop_action;
  QStringList desktop_paths;
  int reset_scope;
  int version;
  int help;
  ZpfCli cli; // the core's reading of the command line (zpf_cli_parse)
} Options;

// A command-line message: a template marked for translation, said once the
// catalogue is loaded; a test probe's own text is said as it is. With no text,
// the core's words for the command line's error (zpf_cli_text) when it has a
// prefix, else the usage text.
struct CliMessage {
  const char *prefix;
  const char *text;
  QString argument = QString();
  bool verbatim = false;
};
using CliMessages = std::vector<CliMessage>;

// This frontend's lines after the core's usage text: the test probes' options
// as they are, and where the engine comes from.
QString usageExtras() {
  QString text = zpfMainHook().usage;
#ifdef ZPF_INTERNAL_ENGINE
  text += "       " + zpfTr("engine: internally linked; external engine overrides are refused") + "\n";
#else
  text += QString::fromUtf8("       engine path: --engine > env ZPF_ENGINE_PATH > compiled default\n");
#endif
  return text;
}
// The usage text in the user's language: the core's product options
// (zpf_cli_usage_text), then this frontend's.
QString usageText() {
  return zpfCoreText(zpf_cli_usage_text) + usageExtras();
}
// This frontend's own options, offered by the core's command line
// (zpf_cli_parse): a developer build's engine path and the probe build's
// options. Returns the arguments taken, 0 for another's, -1 when refused
// (with what to say in err).
struct FrontendOptions {
  Options *opt;
  CliMessages *err;
};
int64_t frontendOption(void *user, int64_t argc, const char *const *argv, int64_t i, int64_t *mode) {
  auto &context = *static_cast<FrontendOptions *>(user);
  Options *opt = context.opt;
  CliMessages *err = context.err;
  const char *a = argv[i];
  const bool valued = i + 1 < argc;
  if (strcmp(a, "--engine") == 0) {
    if (!valued) {
      err->push_back({"zpf_fm_qt: ", QT_TRANSLATE_NOOP("7zpfm", "--engine needs a path")});
      return -1;
    }
    opt->engine_path = argv[i + 1];
    return 2;
  }
  // The probe build's options (zpfMainHook).
  if (const auto &option = zpfMainHook().option) {
    const char *refusal = nullptr;
    const int64_t taken = option(argc, argv, i, mode, &opt->start_path, &refusal);
    if (refusal)
      err->push_back({"zpf_fm_qt: ", refusal, QString(), true});
    return taken;
  }
  return 0;
}
int parse_args(int argc, char **argv, Options *opt, CliMessages *err) {
  opt->engine_path = NULL;
  opt->start_path = NULL;
  opt->desktop_registration = 0;
  opt->desktop_action = nullptr;
  opt->reset_scope = 0;
  opt->version = 0;
  opt->help = 0;
  // The product's command line is the core's, as every frontend reads it.
  FrontendOptions context{opt, err};
  opt->cli = ZpfCli{sizeof(ZpfCli), 0, 0, 0, 0, 0, 0, 0};
  if (const auto parsed = zpf_cli_parse(argc, argv, frontendOption, &context, &opt->cli); parsed != ZPFM_OK) {
    if (parsed == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    err->push_back({"7zpfm: ", QT_TRANSLATE_NOOP("7zpfm", "Unknown error")});
    return -1;
  }
  const ZpfCli &cli = opt->cli;
  if (cli.error == ZPF_CLI_ERR_OPTION)
    return -1;
  if (cli.error != ZPF_CLI_OK) {
    // Said in the user's language once the catalogue is loaded.
    err->push_back({"", nullptr, QString(), true});
    return -1;
  }
  switch (cli.mode) {
  case ZPF_CLI_HELP:
    opt->help = 1;
    return 1;
  case ZPF_CLI_VERSION:
    opt->version = 1;
    break;
  case ZPF_CLI_RESET:
    opt->reset_scope = int(cli.reset_scope);
    break;
  case ZPF_CLI_MENU_INSTALL:
  case ZPF_CLI_MENU_REMOVE:
    opt->desktop_registration = cli.mode == ZPF_CLI_MENU_INSTALL ? 1 : -1;
    break;
  case ZPF_CLI_DESKTOP_ACTION:
    opt->desktop_action = argv[cli.action];
    for (int64_t k = cli.first_path; k < argc; ++k)
      opt->desktop_paths << zpfText(QByteArray(argv[k])); // the system's bytes (os_names.h)
    break;
  default:
    break;
  }
  // A path after "--" opens; a bare one only when the probe build's
  // --start-path did not name one.
  if (cli.start_path >= 0 && (!opt->start_path || strcmp(argv[cli.start_path - 1], "--") == 0))
    opt->start_path = argv[cli.start_path];
  if (const auto &parsed = zpfMainHook().parsed)
    if (const char *refusal = parsed()) {
      err->push_back({"zpf_fm_qt: ", refusal, QString(), true});
      return -1;
    }
#ifdef ZPF_INTERNAL_ENGINE
  if (opt->engine_path || (getenv("ZPF_ENGINE_PATH") && *getenv("ZPF_ENGINE_PATH"))) {
    err->push_back(
        {"7zpfm: ",
         QT_TRANSLATE_NOOP("7zpfm", "external engine overrides are not supported in release builds")});
    return -1;
  }
  opt->engine_path = "internal";
#else
  if (!opt->engine_path || !opt->engine_path[0]) {
    const char *env = getenv("ZPF_ENGINE_PATH");
    opt->engine_path = (env && env[0]) ? env : ZPF_DEFAULT_ENGINE_PATH;
  }
  if (!opt->engine_path[0]) {
    err->push_back({"zpf_fm_qt: ",
                    "no engine path (use --engine, ZPF_ENGINE_PATH, or build with -DZPF_ENGINE_LIB=<path>)",
                    QString(), true});
    return -1;
  }
#endif
  return 0;
}

// As upstream's file manager ends after an exception nothing else caught
// (FM.cpp): a message box with its text or "Unknown error", then exit status
// 1; an allocation that failed ends at the fatal exit instead
// (core/os/fatal_exit.hpp), with no box. Qt cannot let an exception leave an
// event handler, so the application catches it.
class ZpfApplication : public QApplication {
public:
  using QApplication::QApplication;
  bool notify(QObject *receiver, QEvent *event) override {
    try {
      return QApplication::notify(receiver, event);
    } catch (...) {
      fail(nullptr);
    }
    return false;
  }
  // The exception being handled, said as upstream says it, then exit status
  // 1. Outside the event loop once the catalogue is loaded, run says it with
  // the application still there (no argv); before that or after run, the
  // application object has gone: one is made for the message box when a
  // display can show it (argv given). Running out of memory, or text or a box
  // that cannot be made for it, takes the fatal exit; a box that cannot be
  // shown otherwise leaves the message on stderr alone.
  [[noreturn]] static void fail(char **argv) noexcept {
    QString text;
    try {
      try {
        throw;
      } catch (const std::bad_alloc &) {
        zpf::out_of_memory_exit();
      } catch (const std::exception &e) {
        text = QString::fromLocal8Bit(e.what());
      } catch (...) {
        text = zpfTr("Unknown error");
      }
      fprintf(stderr, "7zpfm: %s\n", qPrintable(text));
      fflush(nullptr);
      if (!argv) {
        zpfCritical(nullptr, "7-Zip", text);
      } else if (!QCoreApplication::instance() &&
                 (zpf_desktop_has_display() || !qEnvironmentVariable("QT_QPA_PLATFORM").isEmpty())) {
        int argc = 1;
        ZpfApplication app(argc, argv);
        // The probe build's, for its message box (zpfMainHook).
        if (const auto &started = zpfMainHook().started)
          started(true);
        zpfCritical(nullptr, "7-Zip", text);
      }
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    } catch (...) {
    }
    fflush(nullptr);
    std::_Exit(1);
  }
};

// The Lang setting before the application's engine link is made.
ZpfSavedLanguage savedLanguage(const char *enginePath) {
  ZpfEngineLink link;
  char detail[256];
  ZpfSavedLanguage saved;
  if (zpf_engine_link_open(enginePath, &link, detail, sizeof(detail)) == ZPF_LINK_OK)
    saved = zpfSavedLanguage(&link);
  zpf_engine_link_close(&link);
  return saved;
}

// What the command line has to say, in the user's language. As upstream's 7zG
// shows a command-line error (GUI.cpp): in a message box as well as on stderr,
// which a desktop launcher does not show, the box only with a display to show
// it on. The usage text asked for goes to stdout.
void sayCommandLine(int argc, char **argv, const Options &opt, const CliMessages &messages) {
  // A display the shared Linux layer names (zpf_desktop_has_display), and a
  // Qt platform that shows windows on it.
  const auto platform = qEnvironmentVariable("QT_QPA_PLATFORM");
  const bool display = !messages.empty() && zpf_desktop_has_display() &&
                       (platform.isEmpty() || platform.startsWith("xcb") || platform.startsWith("wayland"));
  std::unique_ptr<QCoreApplication> app;
  if (display)
    app = std::make_unique<QApplication>(argc, argv);
  else
    app = std::make_unique<QCoreApplication>(argc, argv);
  ZpfLocalisation localisation;
  const auto saved = savedLanguage(opt.engine_path);
  localisation.load(saved.result, saved.value);
  QString text;
  for (const auto &message : messages) {
    // The core's words for the command line's error (zpf_cli_text), with
    // this frontend's usage lines after the core's when it says the usage.
    if (!message.text && message.prefix) {
      text += zpfCoreText(zpf_cli_text, static_cast<const ZpfCli *>(&opt.cli),
                          static_cast<const char *const *>(argv));
      if (opt.cli.error == ZPF_CLI_ERR_UNKNOWN || opt.cli.error == ZPF_CLI_ERR_USAGE)
        text += usageExtras();
      continue;
    }
    if (!message.text) {
      text += usageText();
      continue;
    }
    QString said = message.verbatim ? QString::fromUtf8(message.text) : zpfTr(message.text);
    if (!message.argument.isNull())
      said = said.arg(message.argument);
    text += QString::fromUtf8(message.prefix) + said + "\n";
  }
  fputs(text.toUtf8().constData(), stderr);
  if (opt.help)
    fputs(usageText().toUtf8().constData(), stdout);
  if (display)
    zpfCritical(nullptr, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE), text.trimmed());
}

} /* namespace */

// An engine context for the window or a desktop action. The probe build can
// refuse it (zpfMainHook), as running out of memory would.
static int64_t openContext(const ZpfEngineLink *link, ZpfmCtx **ctx) {
  if (const auto &refuse = zpfMainHook().refuseContext; refuse && refuse()) {
    *ctx = nullptr;
    return ZPFM_ERR_NO_MEM;
  }
  return ZPF_CALL(link, open)(nullptr, ctx);
}

// Says on stderr, which a desktop launcher does not show, and in a box that
// the application cannot start, and why; out of memory ends at the fatal exit.
static void sayCannotStart(int64_t result) {
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  const auto text = zpfTr("Cannot start 7zpfm: %1").arg(zpfEngineError(result));
  fprintf(stderr, "7zpfm: %s\n", qPrintable(text));
  zpfCritical(nullptr, QStringLiteral("7zpfm"), text);
}

// Dolphin's service menus installed, as the 7-Zip page sets them, or removed.
static int registerDesktop(int &argc, char *argv[], const Options &opt) {
  QCoreApplication app(argc, argv);
  // What it says in the saved or system language, as GTK says it.
  ZpfLocalisation localisation;
  const auto saved = savedLanguage(opt.engine_path);
  localisation.load(saved.result, saved.value);
  // The service menus as the 7-Zip page sets them: its saved values, and
  // upstream's default for one that cannot be read, as the menus take it;
  // what cannot be read is said on stderr.
  ZpfDesktop::MenuPage page;
  if (opt.desktop_registration > 0) {
    ZpfEngineLink link;
    char why[256] = {};
    const ZpfLinkStatus st = zpf_engine_link_open(opt.engine_path, &link, why, sizeof why);
    ZpfContextMenuOptions saved{};
    const char *failed = nullptr;
    const int64_t rc = zpf_context_menu_options(
        st == ZPF_LINK_OK && ZPF_HAS(&link, settings_get) ? ZPF_CALL(&link, settings_get) : nullptr, &saved,
        &failed);
    if (st != ZPF_LINK_OK)
      fprintf(stderr, "7zpfm: %s\n", why[0] ? why : zpf_link_reason_name(st));
    else if (const QString text =
                 rc != ZPFM_OK ? zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, failed, rc)
                               : QString();
             !text.isEmpty())
      fprintf(stderr, "7zpfm: %s\n", text.toUtf8().constData());
    // The settings file as the window says it (zpfStartWarnings): one that
    // cannot be read gives the menus upstream's defaults.
    if (st == ZPF_LINK_OK && ZPF_HAS(&link, settings_store_warning_text)) {
      QByteArray scratch;
      const QByteArray warning = zpfSizedBytes([&](char *out, int64_t capacity) {
        return ZPF_CALL(&link, settings_store_warning_text)(zpfTextLookup, &scratch, out, capacity);
      });
      if (!warning.isEmpty())
        fprintf(stderr, "7zpfm: %s\n", warning.constData());
    }
    if (st == ZPF_LINK_OK)
      zpf_engine_link_close(&link);
    page = {saved.flags, saved.cascaded != 0, saved.icons != 0};
  }
  const auto error =
      opt.desktop_registration > 0 ? ZpfDesktop::installDolphinMenu(page) : ZpfDesktop::removeDolphinMenu();
  if (!error.isEmpty())
    fprintf(stderr, "%s\n", qPrintable(error));
  return error.isEmpty() ? 0 : 3;
}

// --reset-settings: the settings of the scope given reset. Why it failed is
// said in the saved or system language, as GTK says it; the records scripts
// read stay English.
static int resetSettings(int &argc, char *argv[], ZpfEngineLink &link, ZpfLinkStatus st, const char *reason,
                         const Options &opt) {
  QCoreApplication app(argc, argv);
  ZpfLocalisation localisation;
  const auto saved = st == ZPF_LINK_OK ? zpfSavedLanguage(&link) : ZpfSavedLanguage{};
  localisation.load(saved.result, saved.value);
  const int64_t rc = st == ZPF_LINK_OK && ZPF_HAS(&link, settings_reset)
                         ? ZPF_CALL(&link, settings_reset)(opt.reset_scope)
                         : ZPFM_ERR_NOT_SUPPORTED;
  if (rc == ZPFM_OK)
    printf("settings-reset-ok scope=%d\n", opt.reset_scope);
  else {
    // Why, and for a store that cannot be read that resetting all of it
    // replaces it (zpf_settings_reset_text); then the record scripts read.
    const QString why = zpfCoreText(zpf_settings_reset_text, rc, int64_t(opt.reset_scope));
    if (!why.isEmpty())
      fprintf(stderr, "7zpfm: %s\n", why.toUtf8().constData());
    fprintf(stderr, "settings-reset-failed code=%lld engine=%s\n", (long long)rc, reason);
  }
  zpf_engine_link_close(&link);
  return rc == ZPFM_OK ? 0 : 3;
}

// --version: 7zpfm's version and the engine's.
static int printVersion(ZpfEngineLink &link, ZpfLinkStatus st, const char *reason, const char *detail) {
  // Release identity check: an engine linked without its handler
  // registrations reports zero archive formats.
  int64_t formats = 0;
  if (st == ZPF_LINK_OK && ZPF_HAS(&link, format_count) && ZPF_CALL(&link, format_count)(&formats) == ZPFM_OK)
    printf("7zpfm %s: 7-Zip engine %s, %lld archive formats\n", zpf_about::productVersion,
           link.engine_version, (long long)formats);
  else
    fprintf(stderr, "7zpfm: engine unavailable: %s %s\n", reason, detail);
  zpf_engine_link_close(&link);
  return st == ZPF_LINK_OK && formats > 0 ? 0 : 3;
}

// --desktop-action: a 7-Zip command on the file manager's selection, in a
// window of its own.
static int runDesktopAction(ZpfApplication &app, ZpfEngineLink &link,
                            const ZpfWidgetLocalisation &localisation, const Options &opt) {
  // A multi-archive operation can close one progress dialog before opening the
  // next (or Test results). Only completion of the whole dispatch quits.
  app.setQuitOnLastWindowClosed(false);
  ZpfmCtx *ctx = nullptr;
  if (const auto opened = openContext(&link, &ctx); opened != ZPFM_OK || !ctx) {
    if (ctx)
      ZPF_CALL(&link, close)(ctx);
    sayCannotStart(opened != ZPFM_OK ? opened : ZPFM_ERR_INTERNAL);
    zpf_engine_link_close(&link);
    return 3;
  }
  int rc = 0;
  {
    ZpfFolderModel model;
    model.setSource(&link, ctx);
    QMainWindow window;
    zpfSetWindowTitle(&window, "7zpfm");
    auto *panel = new ZpfPanel;
    panel->setFolderModel(&model);
    window.setCentralWidget(panel);
    QMenu menu;
    ZpfSevenZipActions operations(&menu, &link, [&] { return &model; }, &window);
    QTimer::singleShot(0, &window, [&] {
      // What the start says once a window shows, without its panels. A plan
      // that fails or ends before it shows has said why (zpfStartPanels; out
      // of memory, the fatal exit): the action stops, status 3, and nothing
      // runs.
      QString said;
      ZpfCommandPlan *start = zpfStartPanels(&link, nullptr, 0, false, ZPFM_OK, nullptr, nullptr, &said);
      if (!start) {
        rc = 3;
        app.quit();
        return;
      }
      zpfStartWarnings(start, &window);
      zpfLanguageWarning(localisation, &window);
      QString error;
      if (!operations.invokePaths(QString::fromUtf8(opt.desktop_action), opt.desktop_paths, &error)) {
        rc = 3;
        zpfWarning(&window, QStringLiteral("7zpfm"), error);
      }
      app.quit();
    });
    app.exec();
    model.closeFolder();
  }
  ZPF_CALL(&link, close)(ctx);
  zpf_engine_link_close(&link);
  return rc;
}

static int runLoaded(ZpfApplication &app, ZpfEngineLink &link, const ZpfWidgetLocalisation &localisation,
                     Options &opt, int argc, char *argv[]);

static int run(int argc, char *argv[]) {
  // 7zpfm collects the programs it starts (zpf_process_wait): a SIGCHLD left
  // ignored by whatever started it would have the system collect them, and
  // their ends could not be read.
  struct sigaction child{};
  if (!sigaction(SIGCHLD, nullptr, &child) && child.sa_handler == SIG_IGN)
    signal(SIGCHLD, SIG_DFL);
  Options opt;
  CliMessages messages;
  int pr = parse_args(argc, argv, &opt, &messages);
  if (!messages.empty() || opt.help)
    sayCommandLine(argc, argv, opt, messages);
  if (pr != 0) {
    return pr > 0 ? 0 : 2;
  }

  if (opt.desktop_registration)
    return registerDesktop(argc, argv, opt);
  ZpfEngineLink link;
  char detail[256];
  ZpfLinkStatus st = zpf_engine_link_open(opt.engine_path, &link, detail, sizeof(detail));
  const char *reason = zpf_link_reason_name(st);

  if (opt.reset_scope)
    return resetSettings(argc, argv, link, st, reason, opt);

  if (opt.version)
    return printVersion(link, st, reason, detail);

  // The probe build's probes that show no window (zpfMainHook).
  if (int status; zpfMainHook().linked &&
                  zpfMainHook().linked(&link, st == ZPF_LINK_OK, reason, detail, argc, argv, &status)) {
    zpf_engine_link_close(&link);
    return status;
  }

  /* Window path. The central widget is the panel itself: chrome over the
   * seam-backed view. As upstream does, the path given opens in the panel
   * that was active and each other panel shows its saved folder; without
   * either, Volumes. A path given that will not open shows upstream's message
   * and exits 3 (silently, 0, after a cancel), before any window is shown, as
   * does a panel that cannot open at all. */
  // 7zpfm ships only its linked engine, which always links: an engine loaded
  // by path (a developer build's) that does not is said on stderr alone.
  if (st != ZPF_LINK_OK) {
    fprintf(stderr, "qt-probe-refuse reason=%s detail=%s\n", reason, detail);
    zpf_engine_link_close(&link);
    return 3;
  }
  ZpfApplication app(argc, argv);
  // The probe build's (zpfMainHook).
  if (const auto &started = zpfMainHook().started)
    started(false);
  QGuiApplication::setDesktopFileName(ZPF_DESKTOP_ID);
  QApplication::setWindowIcon(ZpfDesktop::applicationIcon());
  ZpfWidgetLocalisation localisation;
  const auto saved = zpfSavedLanguage(&link);
  localisation.load(saved.result, saved.value);
  // An exception from here on is said while the catalogue is loaded, in the
  // user's language, as GTK's static catalogue says it: unwinding past the
  // localisation would remove its translators, and the box would be English.
  try {
    return runLoaded(app, link, localisation, opt, argc, argv);
  } catch (...) {
    ZpfApplication::fail(nullptr);
  }
}

// The start once the application's language is loaded: the window, or a
// desktop action's.
static int runLoaded(ZpfApplication &app, ZpfEngineLink &link, const ZpfWidgetLocalisation &localisation,
                     Options &opt, int argc, char *argv[]) {
  zpfShareCatalogue(&link, localisation.catalogue());
  zpfUsePasswordSettings(&link);
  const bool desktopOpen = opt.desktop_action && !strcmp(opt.desktop_action, "open");
  if (desktopOpen) {
    // The file manager's selection, as the core takes it for every frontend
    // (zpf_cli_desktop_selection): one local item that exists and is not a
    // folder or a special file.
    std::vector<QByteArray> owned;
    std::vector<const char *> list;
    for (const auto &path : opt.desktop_paths)
      owned.push_back(path.toUtf8());
    for (const auto &path : owned)
      list.push_back(path.constData());
    std::vector<int64_t> keep(list.size(), 0);
    int64_t index = -1;
    char folder[PATH_MAX + 1] = {};
    const auto checked = zpf_cli_desktop_selection("open", list.data(), int64_t(list.size()), keep.data(),
                                                   &index, folder, sizeof folder);
    if (checked != ZPF_CLI_SELECTION_OK) {
      zpfWarning(nullptr, QStringLiteral("7zpfm"),
                 checked < 0 ? zpfEngineError(checked)
                             : zpfCoreText(zpf_cli_selection_text, checked,
                                           index >= 0 ? list[size_t(index)] : nullptr));
      zpf_engine_link_close(&link);
      return 3;
    }
    // Preserve the complete normal file-manager window for Open, not an operation-only panel.
    opt.start_path = argv[argc - 1];
    opt.desktop_action = nullptr;
  }
  if (opt.desktop_action)
    return runDesktopAction(app, link, localisation, opt);
  // The probe build's dialogs and start-up exception (zpfMainHook).
  if (int status; zpfMainHook().opening && zpfMainHook().opening(&status)) {
    zpf_engine_link_close(&link);
    return status;
  }
  zpfInstallFolderHooks();
  ZpfFolderModel model, secondModel; /* models outlive their views */
  ZpfmCtx *gui_ctx = NULL;
  ZpfLayoutWindow window(&link);
  zpfSetWindowTitle(&window, QString::fromUtf8(kWindowTitle));
  // Without an engine context there are no panels: say why and exit, as a
  // start path that will not open does, before any window is shown.
  const auto opened = openContext(&link, &gui_ctx);
  if (opened != ZPFM_OK || !gui_ctx) {
    if (gui_ctx)
      ZPF_CALL(&link, close)(gui_ctx);
    fprintf(stderr, "qt-panel-refuse stage=open-ctx detail=zpfm_open failed\n");
    sayCannotStart(opened != ZPFM_OK ? opened : ZPFM_ERR_INTERNAL);
    zpf_engine_link_close(&link);
    return 3;
  }
  bool panelsShown = false;
  ZpfPanel *panels[2] = {nullptr, nullptr};
  ZpfCommandPlan *start = nullptr; // the start's plan, until the window shows
  {
    model.setSource(&link, gui_ctx);
    secondModel.setSource(&link, gui_ctx);
    panels[0] = new ZpfPanel;
    panels[0]->setFolderModel(&model);
    panels[1] = new ZpfPanel;
    panels[1]->setFolderModel(&secondModel);
    QString modesWarning = zpfRestoreListModes(&link, panels);
    ZpfFolderModel *const models[2] = {&model, &secondModel};
    const QString flatWarning = zpfRestoreFlatView(&link, models);
    if (modesWarning.isEmpty())
      modesWarning = flatWarning;
    QString err;
    start = zpfStartPanels(&link, models, window.currentPanel(), window.twoPanels(), window.layoutRead(),
                           opt.start_path, window.statusBar(), &err);
    if (start) {
      panelsShown = true;
      zpfConnectPanels(window, &link, model, panels[0], secondModel, panels[1]);
      if (!modesWarning.isEmpty())
        window.statusBar()->showMessage(modesWarning);
    }
    if (!panelsShown) {
      // Upstream's file manager says why and exits; after a cancel it exits
      // without a word. No window is shown.
      fprintf(stderr, "qt-panel-refuse stage=start-open detail=%s\n", err.toUtf8().constData());
      delete panels[0];
      delete panels[1];
      model.closeFolder();
      secondModel.closeFolder();
      ZPF_CALL(&link, close)(gui_ctx);
      zpf_engine_link_close(&link);
      return err.isEmpty() ? 0 : 3;
    }
  }
  window.show();
  QTimer::singleShot(0, &window, [&] {
    const QString said = zpfStartWarnings(start, &window);
    start = nullptr;
    if (!said.isEmpty())
      window.statusBar()->showMessage(said);
    zpfLanguageWarning(localisation, &window);
  });

  // The probe build's window probe runs the window itself (zpfMainHook).
  if (zpfMainHook().shown && zpfMainHook().shown(&window, kWindowTitle)) {
    zpf_command_plan_free(start);
    window.activeChanged = {};
    model.closeFolder();
    secondModel.closeFolder();
    if (gui_ctx) {
      ZPF_CALL(&link, close)(gui_ctx);
    }
    zpf_engine_link_close(&link);
    return 0;
  }
  // Each panel leaves its archive levels as the window closes, a changed one
  // asked about; a leave that cannot go on keeps the window open.
  bool left = false;
  {
    ZpfFolderModel *const models[2] = {&model, &secondModel};
    zpfLeaveLevelsAtClose(window, models, &left);
  }
  app.exec();
  zpf_command_plan_free(start);
  window.activeChanged = {};
  window.closing = {};
  // As upstream does, each panel reopens at its folder next time, in its list
  // mode.
  if (panelsShown) {
    ZpfFolderModel *const models[2] = {&model, &secondModel};
    zpfSaveAtExit(&link, models, panels);
  }
  model.closeFolder(left);
  secondModel.closeFolder(left);
  if (gui_ctx) {
    ZPF_CALL(&link, close)(gui_ctx);
  }
  zpf_engine_link_close(&link);
  return 0;
}
ZpfMainHook &zpfMainHook() {
  static ZpfMainHook hook;
  return hook;
}
// As upstream's WinMain (FM.cpp) catches what its start and end throw: an
// exception outside the event loop ends 7zpfm the same way (once the
// catalogue is loaded, run catches it first). An allocation failure that
// reaches std::terminate (a destructor's) ends at the fatal exit too.
int main(int argc, char *argv[]) {
  zpf::out_of_memory_exit_at_terminate();
  try {
    return run(argc, argv);
  } catch (...) {
    ZpfApplication::fail(argv);
  }
}
