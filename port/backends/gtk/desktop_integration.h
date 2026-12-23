/* desktop_integration.h — 7zpfm on the Linux desktop, as Qt's
 * desktop_integration.cpp: the shared Linux layer's registration, MIME
 * defaults and Dolphin's service menus (zpfm_linux_desktop.h) with the
 * running executable and the icons compiled in (7zpfm.gresource.xml); the
 * window's icon; the taskbar's progress as the Unity launcher signal over
 * GDBus (G-13), which KDE Plasma and GNOME's dock extensions read.
 *
 * Each call that writes returns the core's message, empty when it
 * succeeded. Memory that runs out while the icons are gathered for one ends
 * 7zpfm at the fatal exit (core/os/fatal_exit.hpp). */
#ifndef ZPF_GTK_DESKTOP_INTEGRATION_H
#define ZPF_GTK_DESKTOP_INTEGRATION_H

#include <gtk/gtk.h>

#include "../../abi/linux/zpfm_linux_desktop.h"

#include <cstdint>
#include <string>

// The application's icons in the executable, laid out as an icon theme's
// (SIZExSIZE/apps/org.7zpfm.png), and the resource path of one size's PNG.
#define ZPF_GTK_ICONS "/org/7zpfm/icons"
std::string zpfGtkIconPath(int size);
// The icons added to the display's icon theme and named every window's
// icon (ZPF_DESKTOP_ID): under X11 the window shows it; under Wayland the
// shell takes the icon of the desktop entry the program name names
// (g_set_prgname). Needs GTK started.
void zpfUseApplicationIcon();

// 7zpfm registered for this user with the running executable
// (zpf_desktop_register). Out of memory there ends 7zpfm at the fatal exit
// (core/os/fatal_exit.hpp): its entry is small.
std::string zpfDesktopRegister();
// The System page's rows (zpf_desktop_rows) in *rows, which the caller
// frees, or why they cannot be read.
std::string zpfDesktopRows(ZpfDesktopRows **rows);
// Each change's type's default set to its holder or cleared
// (zpf_desktop_set_defaults): every change tried, the first failure said;
// done (when given) holds 1 for each change made.
std::string zpfDesktopSetDefaults(const ZpfDesktopChange *changes, int64_t count, int64_t *done = nullptr);
// Dolphin's service menus installed as the 7-Zip page sets them, or removed.
// Out of memory while they are written, removed or looked for ends 7zpfm at
// the fatal exit (core/os/fatal_exit.hpp): their entries are small.
std::string zpfDesktopMenuInstall(int64_t flags, bool cascaded, bool icons);
std::string zpfDesktopMenuRemove();
// Whether the service menus are installed (zpf_desktop_menu_installed); when
// that cannot be read, false, with why in *error.
bool zpfDesktopMenuInstalled(std::string *error);

// What the core's taskbar leases show (zpf_taskbar_get) sent on the session
// bus, once for each change; false without a session bus.
bool zpfPublishProgress();

#endif
