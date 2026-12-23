#pragma once
#include <QString>
#include <QIcon>
#include <QStringList>
#include <QList>
#include <vector>
// Native backend services over the shared Linux layer
// (port/abi/linux/zpfm_linux_desktop.h): no engine types cross this boundary.
// Each returns the core's message, empty when it succeeded.
namespace ZpfDesktop {
QIcon applicationIcon();
// Out of memory while 7zpfm is registered ends it at the fatal exit
// (core/os/fatal_exit.hpp): its entry is small.
QString registerApplication();
// The System page's rows on this desktop (zpf_desktop_rows), or why they
// cannot be read.
struct Row {
  QString extension, type, holder;
  bool usable = false;
};
struct Rows {
  QList<Row> list;
  QString error;
};
Rows rows();
// Each type's default set to holder (a desktop file id), or cleared when
// holder is empty (zpf_desktop_set_defaults): every change tried, the first
// failure said; done (when given) holds 1 for each change made.
struct Change {
  QString type, holder;
};
QString setDefaults(const std::vector<Change> &changes, std::vector<int64_t> *done = nullptr);
// The 7-Zip page's values the service menus follow.
struct MenuPage {
  qlonglong flags = 0xFFFFFFFF;
  bool cascaded = true, icons = false;
};
// Out of memory while the menus are written, removed or looked for ends
// 7zpfm at the fatal exit (core/os/fatal_exit.hpp): their entries are small.
QString installDolphinMenu(const MenuPage &page);
QString removeDolphinMenu();
// Whether the service menus are installed (zpf_desktop_menu_installed); when
// that cannot be read, false, with why in *error.
bool dolphinMenuInstalled(QString *error);
// Publishes what the core's taskbar leases show (zpfm_taskbar.h) on the
// session bus, once for each change; false without a session bus.
bool publishProgress();
} // namespace ZpfDesktop
