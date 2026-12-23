#ifndef ZPFM_LINUX_TRASH_H
#define ZPFM_LINUX_TRASH_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component of the Linux build only; the dynamic ABI
   is unchanged. */
/* Moves an item on disk to the freedesktop Trash (the Trash specification
   1.0), for Delete's Trash run (zpfm_trash.h). root is the panel's absolute
   folder, name the item below it (a Flat View item in a subfolder). Its
   folders are walked as zpf_mutate_path walks a listed item's, never through
   a link, and the item is moved from the last one opened, itself never
   followed.
   - The Trash: on the device of the data folder ($XDG_DATA_HOME when it is
     absolute, else $HOME/.local/share, reached through links as the scratch
     store's base is) the home Trash in it; on another device, in the mount
     point above the item's folder, .Trash/$uid when .Trash is a sticky
     folder and not a link, else .Trash-$uid. The Trash and everything in it
     is opened without following links, must be owned by the user and not
     writable by group or others, and is made (0700) where missing. An item
     that is, holds or is in the Trash it would go to, whole names compared,
     or that is a mount point's .Trash, is refused.
   - Its record, info/NAME.trashinfo (the original path, percent-encoded, and
     the deletion time), is made exclusively and written to disk before the
     item moves to files/NAME, never replacing anything: a name taken in
     files or info makes another. A filesystem without an exclusive rename
     moves it as zpf::rename_exclusive does (a file linked then unlinked; a
     folder renamed once its name is found free). A move that fails removes
     its record again.
   Returns ZPFM_OK, or an engine result and, in message (when non-NULL), what
   failed in the lookup's words: "<what> : <reason>", each step named on its
   own; a record that could not be removed after a failed move says both
   reasons. Buffer convention for message (zpfm_text.h), empty when it does not
   fit cap. */
#define ZPF_TRASH_LINUX_ABI_VERSION INT64_C(1)
int64_t zpf_trash_linux_abi_version(void);
int64_t zpf_trash_move(const char *root, const char *name, ZpfTextLookup lookup, void *user, char *message,
    int64_t cap);
#ifdef __cplusplus
}
#endif
#endif
