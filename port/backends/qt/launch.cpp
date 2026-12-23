#include "os_names.h"
#include "operation_worker.h"
#include "../../abi/naming/zpfm_naming.h"
#include "engine_error.h"
#include "plain_message.h"
#include "launch.h"
#include "operations.h"
#include "scratch_store.h"
#include "localisation.h"
#include "engine_link.h"
#include "folder_model.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "progress_dialog.h"
#include "program.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../core/os/fatal_exit.hpp"
#include <QTimer>
#include <QElapsedTimer>
#include <QThread>
#include <mutex>
#include <thread>
#include <chrono>
#include <QApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMessageBox>
#include <QMimeDatabase>
#include <QPushButton>
#include <QCheckBox>
#include <QPointer>
#include <QVariant>
#include <cerrno>
#include <functional>
#include <memory>
#include <vector>
#include <QGuiApplication>
#include <QSysInfo>
#include <QtGui/qguiapplication_platform.h>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <functional>
#include <unistd.h>

// Qt's public handles on its Wayland connection came with Qt 6.5.
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#if QT_CONFIG(wayland)
#define ZPF_QT_WAYLAND_HANDLES
#endif
#endif

QByteArray (*zpfStartupTokenSeam)() = nullptr;
const ZpfXcbClient *zpfXcbClientSeam = nullptr;

namespace {
// The display's token for a program. Qt has no public call that gives one: its
// own is private and serves QDesktopServices alone, which starts only the
// desktop's opener, unwatched.
// ponytail: the display's protocol is spoken here through the client library
// Qt's platform plugin has already loaded, found by its stable ABI and never
// linked, so nothing more is asked of a system. With no such library in the
// process, or the ABI changed past these few messages, there is no token and
// the program starts without one. A linked library and generated tables would
// be the upgrade.
template <class T> bool found(void *library, const char *name, T &symbol) {
  symbol = library ? reinterpret_cast<T>(dlsym(library, name)) : nullptr;
  return symbol != nullptr;
}

#ifdef ZPF_QT_WAYLAND_HANDLES
// xdg-activation-v1 as libwayland-client's tables take it.
struct WlProxy;
struct WlMessage {
  const char *name, *signature;
  const void *const *types;
};
struct WlInterface {
  const char *name;
  int version, requests;
  const WlMessage *request;
  int events;
  const WlMessage *event;
};
extern const WlInterface kActivationToken;
const void *const kNoTypes[2] = {nullptr, nullptr};
const void *const kTokenType[1] = {&kActivationToken};
const WlMessage kActivationRequests[] = {
    {"destroy", "", kNoTypes}, {"get_activation_token", "n", kTokenType}, {"activate", "so", kNoTypes}};
const WlInterface kActivation = {"xdg_activation_v1", 1, 3, kActivationRequests, 0, nullptr};
const WlMessage kTokenRequests[] = {{"set_serial", "uo", kNoTypes},
                                    {"set_app_id", "s", kNoTypes},
                                    {"set_surface", "o", kNoTypes},
                                    {"commit", "", kNoTypes},
                                    {"destroy", "", kNoTypes}};
const WlMessage kTokenEvents[] = {{"done", "s", kNoTypes}};
const WlInterface kActivationToken = {"xdg_activation_token_v1", 1, 5, kTokenRequests, 1, kTokenEvents};

struct WlClient {
  WlProxy *(*create)(WlProxy *, uint32_t, const WlInterface *, ...);
  WlProxy *(*createVersioned)(WlProxy *, uint32_t, const WlInterface *, uint32_t, ...);
  void (*send)(WlProxy *, uint32_t, ...);
  int (*listen)(WlProxy *, void (**)(void), void *);
  void (*destroy)(WlProxy *);
  uint32_t (*version)(WlProxy *);
  void *(*wrap)(void *);
  void (*unwrap)(void *);
  void (*setQueue)(WlProxy *, void *);
  void *(*newQueue)(void *);
  void (*freeQueue)(void *);
  int (*roundtrip)(void *, void *);
  const WlInterface *registry, *keyboard;
  bool ready;
};
const WlClient &wlClient() {
  static const WlClient client = [] {
    WlClient c{};
    void *l = dlopen("libwayland-client.so.0", RTLD_NOW | RTLD_NOLOAD);
    c.ready = found(l, "wl_proxy_marshal_constructor", c.create) &&
              found(l, "wl_proxy_marshal_constructor_versioned", c.createVersioned) &&
              found(l, "wl_proxy_marshal", c.send) && found(l, "wl_proxy_add_listener", c.listen) &&
              found(l, "wl_proxy_destroy", c.destroy) && found(l, "wl_proxy_get_version", c.version) &&
              found(l, "wl_proxy_create_wrapper", c.wrap) && found(l, "wl_proxy_wrapper_destroy", c.unwrap) &&
              found(l, "wl_proxy_set_queue", c.setQueue) && found(l, "wl_display_create_queue", c.newQueue) &&
              found(l, "wl_event_queue_destroy", c.freeQueue) &&
              found(l, "wl_display_roundtrip_queue", c.roundtrip) &&
              found(l, "wl_registry_interface", c.registry) && found(l, "wl_keyboard_interface", c.keyboard);
    return c;
  }();
  return client;
}
struct WlAsked {
  uint32_t activation = 0;
  WlProxy *focus = nullptr;
  bool answered = false;
  char token[256] = {};
};
struct WlRegistryEvents {
  void (*global)(void *, WlProxy *, uint32_t, const char *, uint32_t);
  void (*removed)(void *, WlProxy *, uint32_t);
} wlRegistryEvents = {[](void *asked, WlProxy *, uint32_t name, const char *interface, uint32_t) {
                        if (!std::strcmp(interface, kActivation.name))
                          static_cast<WlAsked *>(asked)->activation = name;
                      },
                      [](void *, WlProxy *, uint32_t) {}};
struct WlKeyboardEvents {
  void (*keymap)(void *, WlProxy *, uint32_t, int, uint32_t);
  void (*enter)(void *, WlProxy *, uint32_t, WlProxy *, void *);
  void (*leave)(void *, WlProxy *, uint32_t, WlProxy *);
  void (*key)(void *, WlProxy *, uint32_t, uint32_t, uint32_t, uint32_t);
  void (*modifiers)(void *, WlProxy *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t);
  void (*repeat)(void *, WlProxy *, int32_t, int32_t);
} wlKeyboardEvents = {[](void *, WlProxy *, uint32_t, int fd, uint32_t) { ::close(fd); },
                      [](void *asked, WlProxy *, uint32_t, WlProxy *surface, void *) {
                        static_cast<WlAsked *>(asked)->focus = surface;
                      },
                      [](void *, WlProxy *, uint32_t, WlProxy *) {},
                      [](void *, WlProxy *, uint32_t, uint32_t, uint32_t, uint32_t) {},
                      [](void *, WlProxy *, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {},
                      [](void *, WlProxy *, int32_t, int32_t) {}};
struct WlTokenEvents {
  void (*done)(void *, WlProxy *, const char *);
} wlTokenEvents = {[](void *asked, WlProxy *, const char *token) {
  auto *a = static_cast<WlAsked *>(asked);
  a->answered = true;
  if (std::strlen(token) < sizeof a->token)
    std::strcpy(a->token, token);
}};
template <class T> void (**wlListener(T &events))(void) {
  return reinterpret_cast<void (**)(void)>(&events);
}

// As the protocol asks: the seat's last input and the surface with the focus,
// which Qt's public handles do not name and a new keyboard's first event does
// (several desktops refuse a token without them). All on a queue of its own, on
// the window's thread, as GDK's.
QByteArray waylandToken() {
  auto *app = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>();
  const WlClient &wl = wlClient();
  auto *seat = app ? reinterpret_cast<WlProxy *>(app->seat()) : nullptr;
  if (!wl.ready || !seat)
    return {};
  void *display = app->display();
  void *queue = wl.newQueue(display);
  if (!queue)
    return {};
  WlAsked asked;
  void *displayWrapper = wl.wrap(display), *seatWrapper = wl.wrap(seat);
  WlProxy *registry = nullptr, *keyboard = nullptr;
  if (displayWrapper && seatWrapper) {
    wl.setQueue(static_cast<WlProxy *>(displayWrapper), queue);
    wl.setQueue(static_cast<WlProxy *>(seatWrapper), queue);
    registry = wl.create(static_cast<WlProxy *>(displayWrapper), 1, wl.registry, nullptr);
  }
  if (registry) {
    wl.listen(registry, wlListener(wlRegistryEvents), &asked);
    // A seat without a keyboard may not be asked for one: no focus to name.
    if (app->keyboard() &&
        (keyboard = wl.create(static_cast<WlProxy *>(seatWrapper), 1, wl.keyboard, nullptr)))
      wl.listen(keyboard, wlListener(wlKeyboardEvents), &asked);
    wl.roundtrip(display, queue);
  }
  if (asked.activation) {
    WlProxy *activation =
        wl.createVersioned(registry, 0, &kActivation, 1, asked.activation, kActivation.name, 1, nullptr);
    WlProxy *token = activation ? wl.create(activation, 1, &kActivationToken, nullptr) : nullptr;
    if (token) {
      wl.listen(token, wlListener(wlTokenEvents), &asked);
      wl.send(token, 0, app->lastInputSerial(), app->lastInputSeat() ? app->lastInputSeat() : app->seat());
      if (asked.focus)
        wl.send(token, 2, asked.focus);
      wl.send(token, 3);
      // ponytail: at most 4 round trips for the answer, where a desktop answers a
      // commit at once; then none, and the program starts without one. A desktop
      // that answers later gives no token, and one that answers nothing at all
      // holds the round trip itself, as it would any of Qt's own. A poll of the
      // display's descriptor with a time limit would be the upgrade.
      for (int trip = 0; trip < 4 && !asked.answered && wl.roundtrip(display, queue) >= 0; ++trip) {
      }
      wl.send(token, 4);
      wl.destroy(token);
    }
    if (activation) {
      wl.send(activation, 0);
      wl.destroy(activation);
    }
  }
  if (keyboard) {
    if (wl.version(keyboard) >= 3)
      wl.send(keyboard, 0);
    wl.destroy(keyboard);
  }
  if (registry)
    wl.destroy(registry);
  if (seatWrapper)
    wl.unwrap(seatWrapper);
  if (displayWrapper)
    wl.unwrap(displayWrapper);
  wl.freeQueue(queue);
  return asked.token;
}
#endif

// X11's startup notification, which no display hands out: the id a launcher
// makes, carrying the server's time, and its messages on the root window, as
// GDK's. A connection of its own, whose events no one else reads. Its calls
// (ZpfXcbClient, launch.h): libxcb's, or a test's.
const ZpfXcbClient &xcbClient() {
  if (zpfXcbClientSeam)
    return *zpfXcbClientSeam;
  static const ZpfXcbClient client = [] {
    ZpfXcbClient c{};
    void *l = dlopen("libxcb.so.1", RTLD_NOW | RTLD_NOLOAD);
    c.ready = found(l, "xcb_connect", c.connect) && found(l, "xcb_connection_has_error", c.hasError) &&
              found(l, "xcb_disconnect", c.disconnect) && found(l, "xcb_get_setup", c.setup) &&
              found(l, "xcb_setup_roots_iterator", c.screens) && found(l, "xcb_screen_next", c.nextScreen) &&
              found(l, "xcb_generate_id", c.newId) && found(l, "xcb_create_window", c.createWindow) &&
              found(l, "xcb_destroy_window", c.destroyWindow) && found(l, "xcb_intern_atom", c.internAtom) &&
              found(l, "xcb_intern_atom_reply", c.internAtomReply) &&
              found(l, "xcb_change_property", c.changeProperty) && found(l, "xcb_send_event", c.sendEvent) &&
              found(l, "xcb_wait_for_event", c.waitForEvent) && found(l, "xcb_flush", c.flush);
    return c;
  }();
  return client;
}
// Sends the startup message made from the screen's number and the server's
// time. False when the display cannot be reached, with nothing sent. The window
// is the messages' source and what the time is read from.
bool x11Startup(const std::function<QByteArray(int screen, uint32_t time)> &message) {
  const ZpfXcbClient &x = xcbClient();
  int number = 0;
  void *c = x.ready ? x.connect(nullptr, &number) : nullptr;
  if (!c)
    return false;
  bool sent = false;
  if (!x.hasError(c)) {
    auto screens = x.screens(x.setup(c));
    for (int i = 0; i < number && screens.left; ++i)
      x.nextScreen(&screens);
    const uint32_t root = screens.left ? *static_cast<const uint32_t *>(screens.screen) : 0;
    const auto atom = [&](const char *name) {
      void *reply = x.internAtomReply(c, x.internAtom(c, 0, uint16_t(std::strlen(name)), name), nullptr);
      const uint32_t value =
          reply ? static_cast<const uint32_t *>(reply)[2] : 0; // past its 8 bytes of header
      std::free(reply);
      return value;
    };
    const uint32_t begin = root ? atom("_NET_STARTUP_INFO_BEGIN") : 0,
                   more = root ? atom("_NET_STARTUP_INFO") : 0;
    if (begin && more) {
      constexpr uint32_t kPropertyChange = 0x400000, kEventMask = 0x800;
      constexpr uint16_t kInputOnly = 2;
      const uint32_t window = x.newId(c);
      x.createWindow(c, 0, window, root, -100, -100, 1, 1, 0, kInputOnly, 0, kEventMask, &kPropertyChange);
      x.changeProperty(c, 2 /* append */, window, more, 31 /* STRING */, 8, 0, "");
      x.flush(c);
      // The change's time, or an error (response type 0) for either request,
      // unchecked (BadAlloc, BadIDChoice): then no change comes, and the
      // program starts without a token. A broken connection gives no event.
      uint32_t time = 0;
      while (void *event = x.waitForEvent(c)) {
        const uint8_t type = *static_cast<const uint8_t *>(event) & 0x7f;
        if (type == 28) // PropertyNotify
          time = static_cast<const uint32_t *>(event)[3];
        std::free(event);
        if (type == 28 || type == 0)
          break;
      }
      if (time) {
        // The specification's: 20 bytes of the text to an event, its NUL last.
        const QByteArray text = message(number, time) + '\0';
        for (qsizetype at = 0; at < text.size(); at += 20) {
          char event[32] = {33 /* ClientMessage */, 8};
          const uint32_t type = at ? more : begin;
          std::memcpy(event + 4, &window, 4);
          std::memcpy(event + 8, &type, 4);
          std::memcpy(event + 12, text.constData() + at, size_t(qMin<qsizetype>(20, text.size() - at)));
          x.sendEvent(c, 0, root, kPropertyChange, event);
        }
        sent = true;
      }
      x.destroyWindow(c, window);
      // A round trip: a server drops what it has not read of a client that left.
      atom("_NET_STARTUP_INFO");
    }
  }
  x.disconnect(c);
  return sent;
}
QByteArray x11Quoted(QByteArray value) {
  return '"' + value.replace('\\', "\\\\").replace('"', "\\\"") + '"';
}

// What lets a program come to the front, asked for as the program starts. One
// asked for when the command began, before a copy's progress window or a
// question, is void on KDE once the user has pressed a key in that window
// (measured on KWin 6.8.2). A display that gives none: the program starts without.
class StartupToken {
public:
  explicit StartupToken(const QString &program) {
    if (zpfStartupTokenSeam) {
      id_ = zpfStartupTokenSeam();
      return;
    }
    const QString platform = QGuiApplication::platformName();
#ifdef ZPF_QT_WAYLAND_HANDLES
    if (platform.startsWith(QLatin1String("wayland")))
      id_ = waylandToken();
#endif
    if (platform == QLatin1String("xcb") || zpfXcbClientSeam) {
      static int sequence = 0;
      const QByteArray leaf = QFileInfo(program).fileName().toUtf8();
      x11_ = x11Startup([&](int screen, uint32_t time) {
        id_ = "7zpfm-" + QByteArray::number(qint64(::getpid())) + "-" + QSysInfo::machineHostName().toUtf8() +
              "-" + leaf + "-" + QByteArray::number(sequence++) + "_TIME" + QByteArray::number(time);
        return "new: ID=" + x11Quoted(id_) + " NAME=" + x11Quoted(leaf) + " BIN=" + x11Quoted(leaf) +
               " SCREEN=" + QByteArray::number(screen);
      });
      if (!x11_)
        id_.clear();
    }
  }
  // A token no program took ends what the desktop shows for it.
  ~StartupToken() {
    if (x11_ && !handed_)
      x11Startup([&](int, uint32_t) { return "remove: ID=" + x11Quoted(id_); });
  }
  StartupToken(const StartupToken &) = delete;
  StartupToken &operator=(const StartupToken &) = delete;
  const QByteArray &id() const { return id_; }
  void handed() { handed_ = true; }

private:
  QByteArray id_;
  bool x11_ = false, handed_ = false;
};

// ZpfProgram::start with the display's token.
ZpfProgram *startProgram(const QString &program, const QStringList &arguments, const QString &folder,
                         bool keepOutput, ZpfProgram::Ended ended, QString *error) {
  StartupToken token(program);
  auto *started =
      ZpfProgram::start(program, arguments, folder, keepOutput, token.id(), std::move(ended), error);
  if (started)
    token.handed();
  return started;
}

bool fail(QWidget *parent, const QString &text, const QString &title = {}) {
  QMessageBox box(QMessageBox::Warning, zpfWindowTitle(title.isEmpty() ? zpfTr("Open failed") : title), text,
                  QMessageBox::Ok, parent);
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.exec();
  return false;
}

// The desktop's opener, xdg-open, as PATH finds it; empty, with the failure
// said, when it finds none.
QString desktopOpener(QWidget *parent) {
  const QByteArray search = zpfEnvironment("PATH").toUtf8();
  const QByteArray found = zpfSizedBytes([&](char *out, int64_t capacity) {
    return zpf_command_program("xdg-open", search.constData(), out, capacity);
  });
  if (found.isEmpty()) {
    fail(parent, zpfTr("Cannot start external program: ") +
                     zpfCoreText(zpf_system_error_text, int64_t(ENOENT)) + " : " +
                     QStringLiteral("xdg-open"));
    return {};
  }
  return QString::fromUtf8(found.constData());
}

QString externalText(int64_t what, const QString &argument = {}) {
  const QByteArray utf8 = argument.toUtf8();
  return zpfCoreText(zpf_external_text, what, utf8.constData());
}

// Executables, shell scripts and desktop launchers, by content and name: the
// shared Linux layer's types (zpf_desktop_launcher_type), told by Qt's MIME
// database.
bool nativeExecutable(const QString &path) {
  // Read by its own bytes (os_names.h). A folder, FIFO, device or socket is
  // none of these types, as Qt's database types it (inode/...); a file that
  // cannot be read is told by its name, as Qt tells it.
  QMimeType type;
  struct stat st{};
  const bool found = !zpfStat(path, st);
  if (found && !S_ISREG(st.st_mode))
    return false;
  const int fd = found ? zpfOpenRead(path, O_NONBLOCK) : -1;
  QFile file;
  if (fd >= 0 && file.open(fd, QIODevice::ReadOnly, QFileDevice::AutoCloseHandle))
    type = QMimeDatabase().mimeTypeForFileNameAndData(QFileInfo(path).fileName(), &file);
  else {
    if (fd >= 0)
      ::close(fd);
    type = QMimeDatabase().mimeTypeForFile(path, QMimeDatabase::MatchExtension);
  }
  for (int64_t i = 0; const char *launcher = zpf_desktop_launcher_type(i); ++i)
    if (type.inherits(QString::fromLatin1(launcher)))
      return true;
  return false;
}

// The shared core open-safety policy, for the item at path (empty: the name
// only). A disguised name is refused; a desktop open of an executable,
// script or launcher asks first, with Cancel as the default. The mode is the
// link's target's, so a link to a document is one.
bool openSafety(QWidget *parent, const QString &name, const QString &path, int64_t purpose) {
  const QByteArray utf8 = name.toUtf8(), file = path.toUtf8();
  const bool native = purpose == ZPF_OPEN_PURPOSE_DESKTOP && !path.isEmpty() && nativeExecutable(path);
  int64_t reasons = 0;
  const auto decision = zpf_open_safety_path(
      utf8.constData(), purpose, path.isEmpty() ? nullptr : file.constData(), native ? 1 : 0, &reasons);
  if (decision < 0)
    return fail(parent, zpfEngineError(decision));
  if (decision == ZPF_OPEN_ALLOW)
    return true;
  const auto text = zpfCoreText(zpf_open_safety_text, utf8.constData(), decision, reasons);
  if (decision == ZPF_OPEN_REFUSE)
    return fail(parent, text);
  QMessageBox box(QMessageBox::Warning, zpfWindowTitle(zpfTr("Open")), text, QMessageBox::NoButton, parent);
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  auto *open = box.addButton(zpfTr("Open"), QMessageBox::AcceptRole);
  auto *cancel = box.addButton(zpfTr("Cancel"), QMessageBox::RejectRole);
  box.setDefaultButton(cancel);
  box.setEscapeButton(cancel);
  box.exec();
  return box.clickedButton() == open;
}

// The external-file notice, titled title, saying text: Keep Recovery, the
// default, keeps the copies; finished is the other button. With check, the
// explanation and "Show this next time", checked. True for finished;
// *cleared when the check box was cleared.
bool noticeBox(QWidget *parent, const QString &title, const QString &text, const QString &finished,
               bool check, bool *cleared) {
  QMessageBox box(QMessageBox::Information, zpfWindowTitle(title), text, QMessageBox::NoButton, parent);
  box.setObjectName("ZpfExternalNotice");
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  auto *keep = box.addButton(externalText(ZPF_EXTERNAL_TEXT_KEEP), QMessageBox::RejectRole);
  auto *done = box.addButton(finished, QMessageBox::AcceptRole);
  box.setDefaultButton(keep);
  box.setEscapeButton(keep);
  QCheckBox *showNextTime = nullptr;
  if (check) {
    box.setInformativeText(externalText(ZPF_EXTERNAL_TEXT_EXPLAIN));
    showNextTime = new QCheckBox(externalText(ZPF_EXTERNAL_TEXT_SHOW_AGAIN), &box);
    showNextTime->setChecked(true);
    box.setCheckBox(showNextTime);
  }
  box.exec();
  *cleared = showNextTime && !showNextTime->isChecked();
  return box.clickedButton() == done;
}
QString mutationReason(int64_t reason) {
  return zpfCoreText(zpf_operation_mutation_reason_text, reason);
}
// Names handed to an external program: a relative path of real components
// (the shared core naming rule). They name items that exist, so a '\\' is a
// name byte, as the system and upstream on POSIX take it.
bool safeName(const QString &name) {
  const QByteArray bytes = name.toUtf8();
  return zpf_name_check(bytes.constData(), bytes.size(), ZPF_NAME_PATH) == 0;
}

// One step of a copy's lifecycle (zpfm_external.h), run on an operation's
// worker with its progress window. The window lists what the step's events
// name, then, when the step failed or was cancelled, the lines failed gives
// for its message (the core's words for a failure of the copy itself; empty
// for the archive's) or else the result's reason.
using Step = std::function<int64_t(const ZpfmUpdateCallbacks *, char *message, int64_t cap)>;
using Failed = std::function<QStringList(const QString &message, int64_t result, int64_t firstListed)>;
int64_t runStep(QWidget *parent, const QString &name, const char *objectName, const Step &step,
                const Failed &failed) {
  ZpfProgressDialog dialog(ZPF_OPERATION_EXTERNAL, parent);
  if (objectName)
    dialog.setObjectName(objectName);
  ZpfWorkerState state;
  state.gui = &dialog;
  ZpfmReadCallbacks callbacks{sizeof(callbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password};
  ZpfmUpdateCallbacks update{sizeof(update), callbacks, ZpfWorkerState::operationEvent};
  // The step writes its message once (zpfWithMessage's room).
  QByteArray message(qsizetype(kZpfMessageCapacity), 0);
  const auto result = zpfRunWorker(
      dialog, state, [&] { return step(&update, message.data(), kZpfMessageCapacity); },
      [&](qint64 active) {
        // The step's bytes, without file counts.
        const auto now = state.snapshot(active);
        dialog.update({now.total, now.completed, -1, -1, -1, active}, dialog.title(), name);
      },
      [&](qint64) {
        std::lock_guard<std::mutex> lock(state.mutex);
        for (const auto &line : state.diagnostics)
          dialog.addMessage(line);
        if (state.result != ZPFM_OK)
          for (const auto &line :
               failed(QString::fromUtf8(message.constData()), state.result, state.firstListed))
            if (!line.isEmpty())
              dialog.addMessage(line);
      });
  return result;
}
// The lines of a step that failed: its message, or the result's reason when
// the step stopped at it or nothing listed says it. A cancel says nothing.
QStringList reasonLines(const QString &message, int64_t result, int64_t firstListed) {
  if (result == ZPFM_ERR_ABORTED)
    return {};
  return message.isEmpty() ? QStringList{zpfOperationResult(firstListed, result)} : message.split('\n');
}

// A configured command (FM/Viewer, FM/Editor or FM/Diff, zpf_command_read)
// with its program resolved. No program for an empty Diff command; error
// says why there is none to start.
struct Command {
  QString program;
  QStringList arguments;
};
bool configuredCommand(int64_t which, Command &out, QString *error) {
  const QByteArray desktop = zpfEnvironment("XDG_CURRENT_DESKTOP").toUtf8(),
                   search = zpfEnvironment("PATH").toUtf8();
  int64_t needed = ZPFM_OK;
  const QList<QByteArray> words = zpfSizedWords(
      [&](char *buffer, int64_t capacity, int64_t *count) {
        return zpf_command_read(which, desktop.isEmpty() ? nullptr : desktop.constData(), search.constData(),
                                buffer, capacity, count);
      },
      &needed);
  const QString cannot = externalText(ZPF_EXTERNAL_TEXT_CANNOT_START);
  if (needed == ZPFM_ERR_NOT_FOUND) {
    *error = cannot + "\n" + externalText(ZPF_EXTERNAL_TEXT_NO_PROGRAM);
    return false;
  }
  if (needed < 0) {
    *error = cannot + "\n" + zpfEngineError(needed);
    return false;
  }
  out = {};
  for (const QByteArray &word : words)
    out.arguments << QString::fromUtf8(word);
  if (out.arguments.isEmpty())
    return true;
  const QByteArray first = out.arguments.takeFirst().toUtf8();
  const QByteArray found = zpfSizedBytes([&](char *program, int64_t capacity) {
    return zpf_command_program(first.constData(), search.constData(), program, capacity);
  });
  // One found that is not an executable regular file is not found
  // (zpf_command_program).
  if (found.isEmpty()) {
    *error = cannot + "\n" + zpfCoreText(zpf_system_error_text, int64_t(ENOENT)) + " : " +
             QString::fromUtf8(first);
    return false;
  }
  out.program = QString::fromUtf8(found);
  return true;
}

// A copy staged in the store, for one item of an archive view; for one not
// staged, the staging's result.
struct Copy {
  std::shared_ptr<ZpfScratchItem> item;
  std::shared_ptr<ZpfExternalFile> file;
  QString path;
  int64_t result = ZPFM_OK;
};
// Stages member name of identity into a new recovery item: an empty copy
// when it was not (said, the item discarded) or was cancelled.
Copy stageCopy(QWidget *parent, const ZpfFolderModel::OperationIdentity &identity, const QString &name,
               int64_t purpose) {
  Copy copy;
  auto item = std::make_shared<ZpfScratchItem>(ZPF_SCRATCH_RECOVERY);
  if (!item->isValid()) {
    fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_TEMP_FOLDER, item->errorString()));
    return copy;
  }
  const QByteArray member = name.toUtf8(), folder = item->path().toUtf8();
  ZpfExternalFile *staged = nullptr;
  const auto result = runStep(
      parent, name, nullptr,
      [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t cap) {
        QByteArray scratch;
        return zpf_external_stage(identity.get(), member.constData(), folder.constData(), purpose, callbacks,
                                  &staged, zpfTextLookup, &scratch, message, cap);
      },
      reasonLines);
  // A copy that never reached a program is not a recovery copy.
  if (result != ZPFM_OK) {
    if (!item->remove())
      fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, item->errorString()));
    copy.result = result;
    return copy;
  }
  copy.item = item;
  copy.file.reset(staged, zpf_external_free);
  copy.path = QString::fromUtf8(zpfSizedBytes(
      [staged](char *path, int64_t capacity) { return zpf_external_path(staged, path, capacity); }));
  return copy;
}
// Discards a copy no program received (it is not kept for recovery), saying
// a failure with its folder.
void discard(QWidget *parent, Copy &copy) {
  if (copy.item && !copy.item->remove())
    fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, copy.item->errorString()));
  copy = {};
}
// Removes a copy the program has finished with (zpf_external_remove): only
// the copy as last read, then its folder when nothing else is in it; its
// result, with the failure's words. Once it is gone the store forgets its
// item: a failure of that (out of memory, a broken session) is the result.
ZpfMessage removedCopy(Copy &copy) {
  QByteArray scratch;
  const auto removed = zpfWithMessage([&](char *message, int64_t capacity) {
    return zpf_external_remove(copy.file.get(), zpfTextLookup, &scratch, message, capacity);
  });
  if (removed.result == ZPFM_OK && !copy.item->remove())
    return {copy.item->result(), copy.item->errorString()};
  return removed;
}
// Reads a copy back on a worker: its state, or the failure (negative) when it
// could not be read, which the window said, then kept, or the read was
// cancelled.
int64_t checkCopy(QWidget *parent, const Copy &copy, const QString &name, const QString &kept) {
  int64_t state = -1;
  const auto result = runStep(
      parent, name, "ZpfExternalCheckProgress",
      [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t cap) {
        QByteArray scratch;
        return zpf_external_check(copy.file.get(), &callbacks->read, &state, zpfTextLookup, &scratch, message,
                                  cap);
      },
      [&](const QString &message, int64_t result, int64_t firstListed) {
        if (result == ZPFM_ERR_ABORTED)
          return QStringList{};
        return reasonLines(message, result, firstListed) << kept;
      });
  return result == ZPFM_OK ? state : result;
}

// What a desktop opener that failed says (zpf_external_opener_text): its
// error output, kept by the shared Linux layer in a file without a name (not
// a pipe, which a program the opener starts would inherit, and be ended once
// 7zpfm stops reading), and how it ended. One a signal ended that wrote
// nothing has its signal named (zpf_process_status_text), where the status
// alone would be minus a number; an error output that could not be read is
// said after how it ended (zpf_process_unread_text), not taken for one that
// wrote nothing.
QString openerFailed(const QString &name, int64_t status, const ZpfProgram *program) {
  int64_t read = 0;
  const QByteArray utf8 = name.toUtf8();
  QByteArray output = program->output(&read);
  if (read < 0 || (status < 0 && output.trimmed().isEmpty()))
    output = QByteArray("xdg-open") + " : " + zpfCoreBytes(zpf_process_status_text, status) +
             (read < 0 ? "\n" + zpfCoreBytes(zpf_process_unread_text, read) : QByteArray());
  return zpfCoreText(zpf_external_opener_text, utf8.constData(), status, output.constData());
}
void handedBack(const QPointer<QWidget> &owner, const QPointer<ZpfFolderModel> &folder, QVector<Copy> copies,
                const ZpfFolderModel::OperationIdentity &identity, const QString &name, const QString &source,
                int64_t elapsed, int64_t flags);
} // namespace

bool zpfOpenOutsidePath(QWidget *parent, const QString &path) {
  const QFileInfo item(path);
  const bool root = path == QLatin1String("/");
  const QString name = root ? path : item.fileName();
  if (!root && !safeName(name))
    return fail(parent, zpfTr("Unsafe external file name."));
  const QString opener = desktopOpener(parent);
  if (opener.isEmpty() || (!root && !openSafety(parent, name, path, ZPF_OPEN_PURPOSE_DESKTOP)))
    return false;
  // A failure after parent closed is said over the window it was over.
  QPointer<QWidget> owner(parent), window(parent ? parent->parentWidget() : nullptr);
  QString reason;
  auto *process = startProgram(
      opener, {path}, item.absolutePath(), true,
      [=](ZpfProgram *program, int64_t status) {
        QWidget *over = owner ? owner.data() : window.data();
        if (over && status != 0 && status != ZpfProgram::kUnknownEnd)
          fail(over, openerFailed(name, status, program));
      },
      &reason);
  if (!process)
    return fail(parent, externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + reason);
  return true;
}

int64_t zpfDiffConfigured(const ZpfEngineLink *link) {
  if (!link)
    return 0;
  // The words' size and number; the words themselves are not needed.
  int64_t count = 0;
  const auto needed = zpf_command_read(2, nullptr, nullptr, nullptr, 0, &count);
  if (needed == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return needed < 0 ? needed : int64_t(needed > 0 && count > 0);
}
bool zpfDiffSelection(const ZpfEngineLink *link, ZpfFolderModel *model, ZpfFolderModel *other,
                      QWidget *parent) {
  if (!model)
    return false;
  // A setting that could not be read is not one left empty: Diff says why
  // it does not start.
  const int64_t configured = zpfDiffConfigured(link);
  if (configured < 0)
    return fail(parent, externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + zpfEngineError(configured));
  if (!configured)
    return false;
  Command command;
  QString error;
  if (!configuredCommand(2, command, &error))
    return fail(parent, error);
  struct Input {
    QString source, name;
    int64_t provider;
    bool flat, inspection;
    ZpfFolderModel::OperationIdentity identity;
    bool folder;
  };
  // A name or folder, or the folder's count of items, that cannot be read
  // starts nothing, said.
  int64_t read = ZPFM_OK;
  auto snapshot = [&read](ZpfFolderModel *m, const QString &name) {
    bool folder = false;
    // Every item the folder lists, not the rows shown: in Tree view a
    // selected item hidden in a collapsed folder has no row.
    int64_t counted = ZPFM_OK;
    const int64_t items = m->itemCount(&counted);
    if (read == ZPFM_OK)
      read = counted;
    for (int64_t item = 0; item < items && read == ZPFM_OK; ++item)
      if (m->itemName(item, &read) == name && read == ZPFM_OK)
        folder = m->itemIsFolder(item, &read);
    return Input{m->folderPath(),        name,  m->providerKind(), m->pathNames(), m->inspection(),
                 m->operationIdentity(), folder};
  };
  // The pair as upstream's CApp::DiffFiles makes it (zpf_diff_pair). A
  // selection that cannot be counted, or an operated item that cannot be
  // read, pairs with nothing either.
  auto names = [&read](ZpfFolderModel *m, int64_t *count) {
    std::vector<QByteArray> out;
    int64_t counted = ZPFM_OK;
    *count = m->selCount(ZPFM_SEL_OPERATED, &counted);
    if (read == ZPFM_OK)
      read = counted;
    for (int64_t i = 0; i < *count && i < 2 && read == ZPFM_OK; ++i) {
      const int64_t item = m->selItemAt(ZPFM_SEL_OPERATED, i, &read);
      if (read == ZPFM_OK)
        out.push_back(m->itemName(item, &read).toUtf8());
    }
    return out;
  };
  int64_t count = -1, otherCount = -1;
  const auto mine = names(model, &count);
  const bool second = other && other->isOpen();
  const auto theirs = second ? names(other, &otherCount) : std::vector<QByteArray>{};
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  std::vector<const char *> mineList, theirList;
  for (const auto &n : mine)
    mineList.push_back(n.constData());
  for (const auto &n : theirs)
    theirList.push_back(n.constData());
  // The second name at any length, read at the size it needs (zpfSizedBytes).
  int64_t panel = 0, paired = ZPFM_OK;
  const QByteArray secondName = zpfSizedBytes(
      [&](char *out, int64_t capacity) {
        return zpf_diff_pair(count, mineList.data(), model->pathNames(), second ? otherCount : -1,
                             theirList.data(), second && other->pathNames(), &panel, out, capacity);
      },
      &paired);
  // Only NOT_FOUND is no pair: any other failure, out of memory among them,
  // is said in the engine's words.
  if (paired == ZPFM_ERR_NOT_FOUND)
    return fail(parent, externalText(ZPF_EXTERNAL_TEXT_NO_PAIR));
  if (paired != ZPFM_OK)
    return fail(parent, zpfEngineError(paired));
  const QVector<Input> inputs = {snapshot(model, QString::fromUtf8(mine[0])),
                                 snapshot(panel ? other : model, QString::fromUtf8(secondName))};
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  // Only a file of an archive is handed over: a folder would give all its
  // files. Nothing is extracted for it.
  for (const auto &input : inputs)
    if (input.folder && input.provider != ZPFM_PROVIDER_FS && input.provider != ZPFM_PROVIDER_VOLUMES)
      return fail(parent, externalText(ZPF_EXTERNAL_TEXT_NOT_FILE) + " : " + input.name);
  QVector<Copy> copies;
  QStringList paths;
  auto stop = [&](const QString &why) {
    for (auto &copy : copies)
      discard(parent, copy);
    return why.isEmpty() ? false : fail(parent, why);
  };
  for (const auto &input : inputs) {
    QString source = input.source, name = input.name;
    if (!safeName(name))
      return stop(zpfTr("Unsafe Diff input name."));
    if (!openSafety(parent, name, QString(), ZPF_OPEN_PURPOSE_TEXT))
      return stop({});
    if ((input.inspection || input.provider != ZPFM_PROVIDER_FS) && input.provider != ZPFM_PROVIDER_VOLUMES &&
        !input.identity)
      return stop(zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    if (input.provider == ZPFM_PROVIDER_VOLUMES)
      return stop(zpfTr("Diff is unavailable for Volumes."));
    if (input.flat && !input.identity) {
      const QFileInfo p(QDir(source).filePath(name));
      source = p.path();
      name = p.fileName();
    }
    if (input.provider == ZPFM_PROVIDER_FS) {
      // As upstream does, a filesystem item is passed as it is, folder or
      // file, and a path that has gone is left to the tool.
      paths.append(QFileInfo(QDir(source).filePath(name)).absoluteFilePath());
      continue;
    }
    auto copy = stageCopy(parent, input.identity, name, ZPF_OPEN_PURPOSE_TEXT);
    if (!copy.file)
      return stop({});
    copies.append(copy);
    paths.append(copy.path);
  }
  QPointer<QWidget> owner(parent);
  QElapsedTimer clock;
  clock.start(); // the program starts just after
  QString reason;
  auto *process = startProgram(
      command.program, command.arguments + paths, QFileInfo(paths.first()).absolutePath(), false,
      [=](ZpfProgram *program, int64_t) {
        // As upstream's, the tool's exit status is not read: a diff tool
        // exits non-zero when the files differ. The copies go on as the
        // core plans Diff's (ZPF_EXTERNAL_PLAN_DIFF).
        if (owner && !copies.isEmpty())
          handedBack(owner, nullptr, copies, nullptr, {}, {}, clock.msecsTo(program->endedAt()),
                     ZPF_EXTERNAL_PLAN_DIFF);
      },
      &reason);
  if (!process)
    return stop(externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n" + reason);
  for (auto &copy : copies)
    copy.item->setAutoRemove(false);
  return true;
}

namespace {
// The external file once its program has ended, as the core plans it
// (ZPF_EXTERNAL): the notice, the copy read back with a progress window off
// the window's own thread, written into identity's view after upstream's
// question, folder listed again where it still shows that archive, and the
// copy removed or kept. name is the member, source the folder it was opened
// from; flags the plan's: UNOPENED, the opener could not open the copy, or
// DIFF, Diff's copies, nothing written back.
void handedBack(const QPointer<QWidget> &owner, const QPointer<ZpfFolderModel> &folder, QVector<Copy> copies,
                const ZpfFolderModel::OperationIdentity &identity, const QString &name, const QString &source,
                int64_t elapsed, int64_t flags) {
  const bool diff = (flags & ZPF_EXTERNAL_PLAN_DIFF) != 0;
  const QByteArray member = name.toUtf8(), shown = source.toUtf8();
  QList<QByteArray> named;
  if (!diff)
    named << member;
  for (const auto &copy : copies)
    named << copy.path.toUtf8();
  std::vector<const char *> items;
  for (const auto &item : named)
    items.push_back(item.constData());
  const ZpfPlanInput input{0,
                           nullptr,
                           nullptr,
                           flags,
                           diff ? nullptr : shown.constData(),
                           nullptr,
                           elapsed,
                           items.data(),
                           int64_t(items.size())};
  zpfFollowPlan(
      owner, externalText(diff ? ZPF_EXTERNAL_TEXT_DIFF_TITLE : ZPF_EXTERNAL_TEXT_TITLE),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return zpf_command_plan("ZPF_EXTERNAL", &input, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        const QString title = QString::fromUtf8(step.title), text = QString::fromUtf8(step.text);
        // The copy a run step names.
        Copy *stepped = &copies.first();
        for (auto &each : copies)
          if (each.path == QString::fromUtf8(step.path))
            stepped = &each;
        Copy &copy = *stepped;
        const QString leaf = QFileInfo(copy.path).fileName();
        if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_EXTERNAL_PLAN_MODIFIED) {
          // Diff's changed copies: Keep Recovery, the default, keeps them.
          QMessageBox box(QMessageBox::Warning, zpfWindowTitle(title), text, QMessageBox::NoButton, owner);
          box.setTextFormat(Qt::PlainText);
          zpfBoxText(box);
          auto *keep = box.addButton(externalText(ZPF_EXTERNAL_TEXT_KEEP), QMessageBox::RejectRole);
          auto *discard = box.addButton(QString::fromUtf8(step.name), QMessageBox::AcceptRole);
          box.setDefaultButton(keep);
          box.setEscapeButton(keep);
          box.exec();
          return box.clickedButton() == discard ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          bool cleared = false;
          const bool done = noticeBox(owner, title, text, QString::fromUtf8(step.name),
                                      (step.flags & ZPF_EXTERNAL_PLAN_SHOW_AGAIN) != 0, &cleared);
          if (cleared)
            *given = "hidden";
          return done ? ZPF_PLAN_OK : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_OK) {
          fail(owner, text, title);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          const auto answer = zpfQuestion(
              owner, title, text, QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
          return answer == QMessageBox::Yes  ? ZPF_PLAN_YES
                 : answer == QMessageBox::No ? ZPF_PLAN_NO
                                             : ZPF_PLAN_CANCEL;
        }
        if (step.what == ZPF_EXTERNAL_PLAN_CHECK)
          return checkCopy(owner, copy, leaf, text);
        if (step.what == ZPF_EXTERNAL_PLAN_WRITABLE) {
          int64_t reason = 0;
          const auto writable = zpf_external_writable(identity.get(), &reason);
          return writable < 0 ? writable : writable ? ZPF_OPERATION_MUTATION_WRITABLE : reason;
        }
        if (step.what == ZPF_EXTERNAL_PLAN_REMOVE) {
          const auto removed = removedCopy(copy);
          *given = removed.text.toUtf8();
          return removed.result;
        }
        int64_t reason = 0;
        return runStep(
            owner, name, nullptr,
            [&](const ZpfmUpdateCallbacks *callbacks, char *message, int64_t cap) {
              QByteArray scratch;
              return zpf_external_writeback(copy.file.get(), identity.get(), member.constData(), callbacks,
                                            &reason, zpfTextLookup, &scratch, message, cap);
            },
            [&](const QString &message, int64_t result, int64_t firstListed) {
              // Any failure, a cancel too, says the copy was not written back.
              QStringList lines = text.split('\n');
              lines << (result == ZPFM_ERR_NOT_SUPPORTED && message.isEmpty()
                            ? QStringList{mutationReason(reason)}
                            : reasonLines(message, result, firstListed));
              return lines;
            });
      },
      [&](const ZpfPlanStep &) {
        if (!folder)
          return;
        // The panel shows the archive as this process left it, also after an
        // earlier update replaced the view it was opened from.
        const auto shownView = folder->operationIdentity();
        const auto physical = [](const ZpfFolderModel::OperationIdentity &id) {
          const char *value = nullptr;
          return id && zpf_operation_identity_get(id.get(), ZPF_OPERATION_IDENTITY_PHYSICAL, &value) ==
                             ZPFM_OK
                     ? QString::fromUtf8(value)
                     : QString();
        };
        QString why;
        if (identity && shownView && physical(shownView) == physical(identity) &&
            !folder->refreshAfterMutation(shownView, &why) && owner)
          fail(owner, zpfTr("Archive updated, but the panel could not refresh: %1").arg(why),
               externalText(ZPF_EXTERNAL_TEXT_TITLE));
      });
}

// Hands one item to another program: a file on disk as it is; an archive
// member from a copy staged in the store, checked once the program has
// finished with it, written back after upstream's question, then removed.
// outOfMemory, when given, is set when the staging ran out of memory, which
// its window said.
bool external(ZpfFolderModel *model, int row, QString name, ZpfOpenMode mode, QWidget *parent,
              bool *outOfMemory = nullptr) {
  const bool text = mode == ZpfOpenMode::View || mode == ZpfOpenMode::Edit;
  const int64_t purpose = text ? ZPF_OPEN_PURPOSE_TEXT : ZPF_OPEN_PURPOSE_DESKTOP;
  int64_t read = ZPFM_OK;
  const bool directory = model->itemIsFolder(model->itemIndexAt(row), &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  QString source = model->folderPath();
  const auto identity = model->operationIdentity();
  if (!safeName(name))
    return fail(parent, zpfTr("Unsafe external file name."));
  if (model->pathNames() && !identity) {
    const QFileInfo item(QDir(source).filePath(name));
    source = item.path();
    name = item.fileName();
  }
  // Never execute misleading names or path traversal supplied by an archive.
  if (!identity && name.contains('/'))
    return fail(parent, zpfTr("Unsafe external file name."));
  // A member is staged from the view as it was retained (zpfm_external.h).
  if (model->providerKind() != ZPFM_PROVIDER_FS && !identity)
    return fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
  Command command;
  QString error;
  if (text) {
    if (!configuredCommand(mode == ZpfOpenMode::Edit ? 1 : 0, command, &error))
      return fail(parent, error);
  } else {
    command.program = desktopOpener(parent);
    if (command.program.isEmpty())
      return false;
  }
  Copy copy;
  QString path = QDir(source).filePath(name);
  if (model->providerKind() != ZPFM_PROVIDER_FS) {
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
  const QString shown = QFileInfo(path).fileName();
  // A declined copy was never handed out: it goes.
  if (!text && !openSafety(parent, copy.file ? shown : name, path, ZPF_OPEN_PURPOSE_DESKTOP)) {
    discard(parent, copy);
    return false;
  }
  QPointer<QWidget> owner(parent);
  QPointer<ZpfFolderModel> folder(model);
  QElapsedTimer clock;
  clock.start(); // the program starts just after
  // Keep the copy on application shutdown or crash while another program has it.
  if (copy.item)
    copy.item->setAutoRemove(false);
  QString reason;
  auto *process = startProgram(
      command.program, command.arguments << path, QFileInfo(path).absolutePath(), !text,
      [=](ZpfProgram *program, int64_t status) mutable {
        if (!owner)
          return; // the copy is kept for recovery
        // As upstream: an editor's exit status is not a failure; only a
        // desktop opener that could not open the file is, and then nothing
        // has the copy.
        // A program the opener started may have the copy all the same: only
        // the copy as staged goes, one changed meanwhile is kept and named.
        // An end that could not be read tells nothing: the copy goes on as
        // after any program.
        if (!text && status != 0 && status != ZpfProgram::kUnknownEnd) {
          fail(owner, openerFailed(shown, status, program));
          if (owner && copy.file)
            handedBack(owner, folder, {copy}, identity, name, source, -1, ZPF_EXTERNAL_PLAN_UNOPENED);
          return;
        }
        if (copy.file)
          handedBack(owner, folder, {copy}, identity, name, source, clock.msecsTo(program->endedAt()), 0);
      },
      &reason);
  if (!process) {
    discard(parent, copy);
    return fail(parent, (text ? externalText(ZPF_EXTERNAL_TEXT_CANNOT_START) + "\n"
                              : zpfTr("Cannot start external program: ")) +
                            reason);
  }
  return true;
}

// Opens one item as the core's open plan says (zpf_open_plan); outOfMemory
// as external's.
bool openRow(ZpfFolderModel *model, int row, ZpfOpenMode mode, int64_t steps, QWidget *parent,
             bool *outOfMemory = nullptr) {
  int64_t read = ZPFM_OK;
  const auto name = model->itemName(model->itemIndexAt(row), &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  if ((steps & ZPF_OPEN_STEP_CHECK) && !openSafety(parent, name, QString(), ZPF_OPEN_PURPOSE_TEXT))
    return false;
  if (steps & ZPF_OPEN_STEP_NAVIGATE) {
    QString error;
    if (model->enterRow(row, &error))
      return true;
    const int64_t result = model->navigationResult();
    switch (zpf_open_next(steps, static_cast<int64_t>(mode), result)) {
    case ZPF_OPEN_NEXT_SILENT:
      return false;
    case ZPF_OPEN_NEXT_EXTERNAL:
      break;
    default:
      // The route's open said once, in the core's words: a password declined
      // after one failed is upstream's "Wrong password?", and nothing goes to
      // another program. A refusal before or after it says its own words.
      if (model->navigationFailed().isEmpty())
        return fail(parent, error);
      return fail(parent, zpfCoreText(zpf_open_failure_text, steps, static_cast<int64_t>(mode), result,
                                      model->navigationFailed().toUtf8().constData(),
                                      model->navigationDetail().toUtf8().constData()));
    }
  }
  if (!(steps & ZPF_OPEN_STEP_EXTERNAL))
    return true;
  return external(model, row, name, ZpfOpenMode::Outside, parent, outOfMemory);
}
} // namespace

bool zpfLaunchSelection(const ZpfEngineLink *link, ZpfFolderModel *model, ZpfOpenMode mode, QWidget *parent) {
  // As upstream's EditItem, View counts the totals of the folders among the
  // operated items first, whatever is focused, and opens nothing once it has
  // (the core's open plan, ZPF_OPEN_STEP_TOTALS).
  // A focus, name or folder that cannot be read opens nothing, said.
  int64_t read = ZPFM_OK;
  const int64_t focus = model->selFocus(&read);
  const int focused = model->rowOfItem(focus);
  const QString focusName = focus >= 0 ? model->itemName(focus, &read) : QString();
  const bool folder = focused >= 0 && read == ZPFM_OK && model->itemIsFolder(focus, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  const int64_t first =
      zpf_open_plan(focusName.toUtf8().constData(), static_cast<int64_t>(mode), folder ? 1 : 0, 1);
  if (first > 0 && (first & ZPF_OPEN_STEP_TOTALS) && model->countOperatedFolders(parent))
    return true;
  if (mode == ZpfOpenMode::View || mode == ZpfOpenMode::Edit || mode == ZpfOpenMode::Inside)
    return zpfLaunch(link, model, focused, mode, parent);
  // A selection that cannot be counted is no empty one: nothing opens, said.
  const auto count = model->selCount(ZPFM_SEL_OPERATED, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  if (count <= 0)
    return false;
  // As upstream: more than 20 items open nothing; otherwise each is opened,
  // and one that fails is reported while the rest are still opened. Out of
  // memory ends the operation, the rest unopened, even where 7zFM goes on
  // (the product rules): a staging that ran out, its window having said it.
  if (!zpf_open_selection_allowed(count))
    return fail(parent, externalText(ZPF_EXTERNAL_TEXT_TOO_MANY));
  if (!link || !(link->caps & ZPFM_CAP_LAUNCH))
    return fail(parent, zpfTr("External launch capability unavailable."));
  if (model->inspection() && !model->operationIdentity())
    return fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
  // A selection that cannot be read opens nothing, said.
  const auto operated = model->selItems(ZPFM_SEL_OPERATED, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  const auto rows = model->rowsOfItems(operated);
  struct Planned {
    int row;
    int64_t steps;
  };
  std::vector<Planned> plan;
  for (int row : rows) {
    const int64_t item = model->itemIndexAt(row);
    const QString name = model->itemName(item, &read);
    const bool folder = read == ZPFM_OK && model->itemIsFolder(item, &read);
    if (read != ZPFM_OK)
      return fail(parent, zpfEngineError(read));
    const auto steps =
        zpf_open_plan(name.toUtf8().constData(), static_cast<int64_t>(mode), folder ? 1 : 0, count);
    if (steps < 0)
      return fail(parent, zpfTr("Invalid launch mode."));
    plan.push_back({row, steps});
  }
  bool all = true, outOfMemory = false;
  for (const auto &item : plan) {
    all = openRow(model, item.row, mode, item.steps, parent, &outOfMemory) && all;
    // As upstream's loop: a folder entered from several items is the last.
    if (outOfMemory || (item.steps & ZPF_OPEN_STEP_LAST))
      break;
  }
  return all;
}
bool zpfLaunch(const ZpfEngineLink *link, ZpfFolderModel *model, int row, ZpfOpenMode mode, QWidget *parent) {
  if (!model || row < 0 || row >= model->rowCount())
    return false;
  if (model->inspection() && !model->operationIdentity())
    return fail(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
  if (!link || !(link->caps & ZPFM_CAP_LAUNCH))
    return fail(parent, zpfTr("External launch capability unavailable."));
  // A name or folder that cannot be read opens nothing, said.
  const int64_t item = model->itemIndexAt(row);
  int64_t read = ZPFM_OK;
  const auto name = model->itemName(item, &read);
  const bool folder = read == ZPFM_OK && model->itemIsFolder(item, &read);
  if (read != ZPFM_OK)
    return fail(parent, zpfEngineError(read));
  if (mode == ZpfOpenMode::View || mode == ZpfOpenMode::Edit) {
    if (folder)
      return fail(parent, zpfTr("Select a file to view or edit."));
    // A disguised name is refused before anything is handed over: an
    // archive's item by the name its copy is written under, the file handed
    // over.
    // One whose written name cannot be made is not checked by another, said.
    int64_t made = ZPFM_OK;
    const QString written = model->writtenName(name, &made);
    if (made != ZPFM_OK)
      return fail(parent, zpfEngineError(made));
    if (!openSafety(parent, written, QString(), ZPF_OPEN_PURPOSE_TEXT))
      return false;
    return external(model, row, name, mode, parent);
  }
  const auto steps = zpf_open_plan(name.toUtf8().constData(), static_cast<int64_t>(mode), folder ? 1 : 0, 1);
  if (steps < 0)
    return fail(parent, zpfTr("Invalid launch mode."));
  return openRow(model, row, mode, steps, parent);
}
