#include "os_names.h"
#include "localisation.h"
#include "desktop_integration.h"
#include "engine_error.h"
#include "../../core/os/fatal_exit.hpp"
#include "../../abi/display/zpfm_taskbar.h"
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/launch/zpfm_cli.h"
#include <QCoreApplication>
#include <QFile>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QVariantMap>
#include <vector>
static void initApplicationIcon() {
  Q_INIT_RESOURCE(application_icon);
}
namespace {
constexpr int iconSizes[] = {16, 24, 32, 48, 64, 128, 256, 512, 1024};
// The application's icons, as the core writes them into the icon theme: the
// PNG bytes compiled into the executable.
struct Icons {
  std::vector<QByteArray> bytes;
  std::vector<ZpfDesktopIcon> list;
  QString error;
  Icons() {
    initApplicationIcon();
    for (int size : iconSizes) {
      QFile input(QString(":/application-icon/%1.png").arg(size));
      if (!input.open(QIODevice::ReadOnly)) {
        error = input.errorString();
        return;
      }
      bytes.push_back(input.readAll());
    }
    for (size_t i = 0; i < bytes.size(); ++i)
      list.push_back({iconSizes[i], bytes[i].constData(), bytes[i].size()});
  }
};
// A call of the shared Linux layer: its message, empty when it succeeded; a
// failure without words (out of memory) in its result's words. result, when
// given, gets what the call returned.
template <typename Fn> QString said(Fn call, int64_t *result = nullptr) {
  QByteArray scratch;
  const auto worded =
      zpfWithMessage([&](char *message, int64_t capacity) { return call(&scratch, message, capacity); });
  if (result)
    *result = worded.result;
  if (worded.result >= ZPFM_OK)
    return {};
  return !worded.text.isEmpty() ? worded.text : zpfEngineError(worded.result);
}
QByteArray executable() {
  return zpfExecutable().toUtf8();
}
} // namespace
namespace ZpfDesktop {
QIcon applicationIcon() {
  initApplicationIcon();
  QIcon icon;
  for (int size : iconSizes)
    icon.addFile(QString(":/application-icon/%1.png").arg(size), QSize(size, size));
  return icon;
}
// Small and fixed: the layer allocates the icons' paths, the entry (its fixed
// lines, the type list and this executable's path) and the temporary names,
// none sized by anything it reads, so out of memory there takes the fatal
// exit (core/os/fatal_exit.hpp).
QString registerApplication() {
  const Icons icons;
  if (!icons.error.isEmpty())
    return icons.error;
  const auto path = executable();
  int64_t result = ZPFM_OK;
  const QString error = said(
      [&](QByteArray *scratch, char *message, int64_t cap) {
        return zpf_desktop_register(path.constData(), icons.list.data(), int64_t(icons.list.size()),
                                    zpfTextLookup, scratch, message, cap);
      },
      &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}
// Sized by data: the layer reads each data folder's mime/globs2 and the
// user's mimeapps.list whole, so out of memory there refuses the rows, said
// as out of memory, and 7zpfm goes on.
Rows rows() {
  Rows out;
  ZpfDesktopRows *made = nullptr;
  out.error = said([&](QByteArray *scratch, char *message, int64_t cap) {
    return zpf_desktop_rows(&made, zpfTextLookup, scratch, message, cap);
  });
  std::unique_ptr<ZpfDesktopRows, void (*)(ZpfDesktopRows *)> held(made, zpf_desktop_rows_free);
  for (int64_t i = 0; made && i < zpf_desktop_rows_count(made); ++i) {
    ZpfDesktopRow row{};
    if (zpf_desktop_rows_get(made, i, &row) == ZPFM_OK)
      out.list.push_back({QString::fromUtf8(row.extension), QString::fromUtf8(row.type),
                          QString::fromUtf8(row.holder), row.usable != 0});
  }
  return out;
}
// Sized by data: the layer reads the globs and mimeapps.list whole, as
// rows() does, and rewrites mimeapps.list from what it read, so out of memory
// there ends the changes where they stand (done says which were made), said
// as out of memory, and 7zpfm goes on. ponytail: the result does not say
// which allocation failed, so a small one of the same call (a path, the
// entry registered first) is said the same way; telling them apart needs
// the layer to return the fatal exit's case on its own.
QString setDefaults(const std::vector<Change> &changes, std::vector<int64_t> *done) {
  const Icons icons;
  if (!icons.error.isEmpty())
    return icons.error;
  std::vector<QByteArray> owned;
  for (const auto &change : changes) {
    owned.push_back(change.type.toUtf8());
    owned.push_back(change.holder.toUtf8());
  }
  std::vector<ZpfDesktopChange> list;
  for (size_t i = 0; i < changes.size(); ++i)
    list.push_back(
        {owned[2 * i].constData(), changes[i].holder.isEmpty() ? nullptr : owned[2 * i + 1].constData()});
  const auto path = executable();
  if (done)
    done->assign(changes.size(), 0);
  return said([&](QByteArray *scratch, char *message, int64_t cap) {
    return zpf_desktop_set_defaults(path.constData(), icons.list.data(), int64_t(icons.list.size()),
                                    list.data(), int64_t(list.size()), done ? done->data() : nullptr, nullptr,
                                    zpfTextLookup, scratch, message, cap);
  });
}
QString installDolphinMenu(const MenuPage &page) {
  const Icons icons;
  if (!icons.error.isEmpty())
    return icons.error;
  const auto path = executable();
  int64_t result = ZPFM_OK;
  const QString error = said(
      [&](QByteArray *scratch, char *message, int64_t cap) {
        return zpf_desktop_menu_install(path.constData(), icons.list.data(), int64_t(icons.list.size()),
                                        page.flags, page.cascaded ? 1 : 0, page.icons ? 1 : 0, zpfTextLookup,
                                        scratch, message, cap);
      },
      &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}
// Small and fixed: the layer allocates the three menus' paths in the data
// folder and their message, none sized by anything it reads, so out of memory
// there takes the fatal exit, as the install's does.
QString removeDolphinMenu() {
  int64_t result = ZPFM_OK;
  const QString error =
      said([&](QByteArray *scratch, char *message,
               int64_t cap) { return zpf_desktop_menu_remove(zpfTextLookup, scratch, message, cap); },
           &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}
bool dolphinMenuInstalled(QString *error) {
  int64_t result = ZPFM_OK;
  *error = said([&](QByteArray *scratch, char *message,
                    int64_t cap) { return zpf_desktop_menu_installed(zpfTextLookup, scratch, message, cap); },
                &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return result == 1;
}
bool publishProgress() {
  // What the core's leases show (zpf_taskbar_get): the newest operation's
  // progress, sent once for each change. The launcher protocol has no
  // paused or error state.
  static int64_t sent = -1;
  ZpfTaskbarState state{sizeof(ZpfTaskbarState), 0, 0, 0, 0, 0};
  if (zpf_taskbar_get(&state) != ZPFM_OK)
    return false;
  auto bus = QDBusConnection::sessionBus();
  if (!bus.isConnected())
    return false;
  if (state.revision == sent)
    return true;
  auto msg = QDBusMessage::createSignal(ZPF_DESKTOP_LAUNCHER_PATH, ZPF_DESKTOP_LAUNCHER_INTERFACE,
                                        ZPF_DESKTOP_LAUNCHER_MEMBER);
  QVariantMap properties{{"progress", double(state.percent) / 100.0},
                         {"progress-visible", state.visible != 0}};
  msg << QString(ZPF_DESKTOP_LAUNCHER_URI) << properties;
  if (!bus.send(msg))
    return false;
  sent = state.revision;
  return true;
}
} // namespace ZpfDesktop
