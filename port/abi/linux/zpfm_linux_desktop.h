#ifndef ZPFM_LINUX_DESKTOP_H
#define ZPFM_LINUX_DESKTOP_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component of the Linux build only; the dynamic ABI
   is unchanged. */
/* 7zpfm on the Linux desktop, for every Linux frontend: its identity, the
   types it knows, its registration with the desktop (the freedesktop Desktop
   Entry, hicolor icons and MIME associations), KDE Dolphin's service menus,
   and what a frontend needs to know of the system. Files are written in the
   user's data folder ($XDG_DATA_HOME when absolute, else
   $HOME/.local/share), each written whole to a temporary file beside it and
   renamed over it. With no data folder (no home folder to find it in), or
   no configuration folder for a default, a call that would write there
   fails, as one that cannot make the folder does. A failure says, in message (when non-NULL; buffer
   convention, empty when it does not fit cap), what failed, the path and the system's reason;
   a program that failed, how it ended and what it said. */
#define ZPF_DESKTOP_ABI_VERSION INT64_C(1)
/* The desktop file id, the window's desktop file name and icon name. */
#define ZPF_DESKTOP_ID "org.7zpfm"
/* The application's launcher, for taskbar progress (the Unity LauncherEntry
   protocol that KDE Plasma reads): its URI, and the signal's object path,
   interface and member (Update(app_uri, {progress, progress-visible})). */
#define ZPF_DESKTOP_LAUNCHER_URI "application://org.7zpfm.desktop"
#define ZPF_DESKTOP_LAUNCHER_PATH "/org/7zpfm/LauncherEntry"
#define ZPF_DESKTOP_LAUNCHER_INTERFACE "com.canonical.Unity.LauncherEntry"
#define ZPF_DESKTOP_LAUNCHER_MEMBER "Update"
int64_t zpf_desktop_abi_version(void);
/* The MIME types of executables, scripts and desktop launchers (or a type
   inheriting one): a desktop open of one asks first (zpfm_open_safety.h).
   Static strings; NULL past the end. */
const char *zpf_desktop_launcher_type(int64_t index);
/* The archive types 7zpfm registers for are those of launch/zpfm_cli.h
   (zpf_desktop_archive_type, _extension, _type_for). */
/* An icon of the application, size pixels square: PNG bytes. */
typedef struct ZpfDesktopIcon {
  int64_t size;
  const void *data;
  int64_t bytes;
} ZpfDesktopIcon;
/* Registers 7zpfm for this user: the icons in icons/hicolor/SIZExSIZE/apps
   and applications/org.7zpfm.desktop, whose Exec runs executable (an
   absolute path, quoted and escaped as the Desktop Entry specification says
   when it needs to be, a line end or a tab in it as the string escape \n,
   \r or \t) with "-- %f", for the archive types above. A path that is not
   UTF-8, or holds another control character, cannot be named in a desktop
   file: nothing is written, and message says so, here and for the service
   menus. */
int64_t zpf_desktop_register(const char *executable, const ZpfDesktopIcon *icons, int64_t count,
    ZpfTextLookup lookup, void *user, char *message, int64_t cap);
/* The System page's rows on this desktop, one per archive type of
   launch/zpfm_cli.h, in its order: the extension; type, the MIME type the
   shared MIME database gives files of that extension (the heaviest glob
   "*.EXT", ASCII case ignored unless flagged "cs", in mime/globs2 of the
   user's data folder, then of $XDG_DATA_DIRS, __NOGLOBS__ as the
   specification says; a folder whose globs2 cannot be read left out, as the
   desktop leaves it out; among equal weights the row's own type), else
   7zpfm's own (application/x-7zpfm-EXT, declared when 7zpfm becomes its
   default); usable 0 when the database takes the extension for a type the
   row does not accept (type names it: VHDL source for .vhd, say); holder the
   desktop file id of the user's default application for type (the first of
   its [Default Applications] entry in the configuration folder's
   mimeapps.list, the file xdg-mime writes), "" when there is none. A
   mimeapps.list that cannot be read is named in message, with the reason.
   The rows own their strings until freed. */
typedef struct ZpfDesktopRow {
  const char *extension;
  const char *type;
  int64_t usable;
  const char *holder;
} ZpfDesktopRow;
typedef struct ZpfDesktopRows ZpfDesktopRows;
int64_t zpf_desktop_rows(ZpfDesktopRows **out, ZpfTextLookup lookup, void *user, char *message, int64_t cap);
int64_t zpf_desktop_rows_count(const ZpfDesktopRows *rows);
int64_t zpf_desktop_rows_get(const ZpfDesktopRows *rows, int64_t index, ZpfDesktopRow *out);
void zpf_desktop_rows_free(ZpfDesktopRows *rows);
/* Sets this user's default application for each change's type (a usable
   row's): holder a desktop file id given to xdg-mime default (found on
   search, a PATH value; NULL: this process's), each given 10 seconds, 7zpfm's
   own (ZPF_DESKTOP_ID ".desktop") registered first; or holder NULL to take
   type's entry out of [Default Applications] of the user's mimeapps.list
   (the rest of the file kept, written whole and renamed into place; a
   linked file where it leads, the link kept).
   Afterwards 7zpfm's own types it is the default of are declared in
   mime/packages/org.7zpfm.xml of the data folder, and update-mime-database
   (on search) brings the user's MIME database up to date when that file
   changed; with none left the file is removed. When the update fails the
   file goes back as it was; one that cannot be put back is said with the
   update's failure, and the next call in this process runs the update again
   though the file has not changed. Every change is tried, as
   upstream's System page applies every row: done (NULL, or change_count
   entries) gets 1 for each change made; the first failure is returned and
   said, and a type that failed keeps its default. Running out of memory or
   descriptors ends it there. A failure to declare 7zpfm's types says that
   the associations may have changed. */
typedef struct ZpfDesktopChange {
  const char *type;
  const char *holder;
} ZpfDesktopChange;
int64_t zpf_desktop_set_defaults(const char *executable, const ZpfDesktopIcon *icons, int64_t count,
    const ZpfDesktopChange *changes, int64_t change_count, int64_t *done, const char *search,
    ZpfTextLookup lookup, void *user, char *message, int64_t cap);
/* KDE Dolphin's service menus for this user (kio/servicemenus), as the 7-Zip
   page sets them (options/zpfm_options.h): the actions whose row of the
   page's list is on in flags (ZPF_CONTEXT_MENU_*): Open archive (one file of
   an archive type), Add to archive... and Add to <Archive>.7z and .zip (any
   items), Extract files..., Extract Here, Extract to <Folder> and Test
   archive (files of an archive type), worded as the page's rows in the
   lookup's words, at the top level of Dolphin's menu (X-KDE-Priority), in a
   "7-Zip" submenu when cascaded, with 7zpfm's icon when with_icons; each
   runs executable --desktop-action ACTION -- %F. A file left with no action
   is removed. Registers 7zpfm first. */
int64_t zpf_desktop_menu_install(const char *executable, const ZpfDesktopIcon *icons, int64_t count,
    int64_t flags, int64_t cascaded, int64_t with_icons, ZpfTextLookup lookup, void *user, char *message,
    int64_t cap);
/* Whether the service menus are installed: 1 when one of their files is
   there, 0 when none is (ENOENT or ENOTDIR alone). A file that cannot be
   examined (a folder that cannot be searched, an input/output error) is an
   engine result, named in message with the reason; ZPFM_ERR_NO_MEM when
   memory runs out. */
int64_t zpf_desktop_menu_installed(ZpfTextLookup lookup, void *user, char *message, int64_t cap);
/* Removes the service menus; one that cannot be removed is named, and the
   others are still removed. */
int64_t zpf_desktop_menu_remove(ZpfTextLookup lookup, void *user, char *message, int64_t cap);
/* Whether a window can be shown: an X11 or Wayland display is named
   (DISPLAY, WAYLAND_DISPLAY). A frontend whose toolkit can run without one
   (an offscreen platform) checks that as well. */
int64_t zpf_desktop_has_display(void);
/* The user's login name (the password database's, for the effective user):
   the text-result convention; NOT_FOUND when it has none; a lookup that
   fails otherwise, its read result (ZPFM_ERR_IO, say), ZPFM_ERR_NO_MEM when
   memory runs out. */
int64_t zpf_system_user_name(char *out, int64_t capacity);
/* This machine's memory in bytes, as Add to Archive's memory use counts it;
   0 when it cannot be told. */
int64_t zpf_system_ram(void);
#ifdef __cplusplus
}
#endif
#endif
