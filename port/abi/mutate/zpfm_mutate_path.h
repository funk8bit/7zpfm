#ifndef ZPFM_MUTATE_PATH_H
#define ZPFM_MUTATE_PATH_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* Rename, Create Folder, Create File and permanent Delete in a folder on disk,
   as 7zFM's (PanelOperations.cpp, FSFolder.cpp), with zpfm.h's ZPFM_MUTATE_*
   operation values. root is the panel's absolute folder; name is a relative
   path below it (a Flat View item in a subfolder, or a new folder's path).
   Each folder below root is opened one component at a time and the operation
   acts in the last one opened. The folders of an item the panel lists
   (RENAME's and DELETE's name) are never opened through a link; those of a
   name the user types (CREATE's name, RENAME's new_name) are, as 7zFM follows
   them.
   - CREATE_FOLDER makes the missing folders of name ("a/b/c"); a trailing '/'
     is ignored. One that exists gives EXISTS.
   - CREATE_FILE makes name in a folder that exists.
   - RENAME: new_name is relative to the folder holding name and may move the
     item into a folder there. The unchanged name succeeds without a change;
     a change of letter case alone renames on a filesystem that ignores case
     (in two steps through a name of its own, each never replacing).
   - DELETE removes name, recursively, without following links, permanently
     (the Trash is zpfm_trash.h's). Past an item it cannot remove it goes on,
     as upstream's does: everything else is removed, and the folders holding
     that item stay, with its reason as the result.
   Nothing is ever replaced. Names are checked with ZPF_NAME_PATH
   (zpfm_naming.h), and a typed name with ZPF_NAME_NO_BACKSLASH too: an item
   that exists may have a '\' in its name. INVALID_ARG otherwise. On failure
   *error, when given, is the system's errno (0 when the result says all):
   ELOOP or ENOTDIR for a listed item's folder that is a link or not a
   folder. */
int64_t zpf_mutate_path(const char *root, int64_t operation, const char *name, const char *new_name,
    int64_t *error);
/* The folder holding name below root, walked as zpf_mutate_path walks it
   (never through a link), for an operation the system takes by path (the
   Trash, another program): root joined with name's folders. Returns the
   length without its NUL and writes it when capacity exceeds that length;
   negative on error, with *error as zpf_mutate_path gives it. A check at
   that moment, not a hold: the system follows the path later. */
int64_t zpf_mutate_path_folder(const char *root, const char *name, char *out, int64_t capacity,
    int64_t *error);
/* One item on disk moved to another path on its filesystem, never replacing
   what is there, for a frontend's own move of an item it staged (a file
   promise's): from and to are absolute paths, and to's name is made as its
   bytes spell it. As the core's own moves, an exclusive rename; where the
   filesystem has none, a file is linked to its new name and unlinked from
   the old one, and a folder renamed once the new name is found free. EXISTS
   when to is taken, NOT_FOUND when from has gone, INVALID_ARG for a path
   that is not absolute; on failure *error, when given, is the system's
   errno. */
int64_t zpf_mutate_move(const char *from, const char *to, int64_t *error);
/* The item a panel focuses and selects after Rename, Create Folder or Create
   File, as 7zFM's (PanelOperations.cpp): the renamed item (name's folder and
   value), the old name after a failed rename, the first folder of a new
   path; after a failed create, none (length 0). name is the renamed item as
   the panel lists it, value what was typed. Returns the length without its
   NUL and writes it when capacity exceeds that length; INVALID_ARG or NO_MEM
   otherwise. */
int64_t zpf_mutate_focus(int64_t operation, const char *name, const char *value, int64_t succeeded, char *out,
    int64_t capacity);
/* Comments of the items in a folder on disk, kept in the folder's
   descript.ion as 7zFM keeps them (FSFolder.cpp, TextPairs.cpp). root is the
   panel's absolute folder, name an item it lists (a Flat View item by its
   path below root); the file is root's, never reached through a link.
   Both read descript.ion as upstream's LoadComments: none means no comments,
   text up to a NUL, bytes that are not UTF-8 escaped; one that is not a file
   or holds 256 MiB or more gives DATA; another failure its reason, with
   *error the system's errno (0 when the result says all).
   zpf_mutate_comment gives name's comment as the Comment column shows it: up
   to a 0x04 character, empty when it has none. Returns the length without its
   NUL and writes it when capacity exceeds that length.
   zpf_mutate_comment_set sets it as 7zFM's Comment does: name and value
   trimmed, an empty value removing it, and the file written again in 7zFM's
   form (sorted, a name with a space in quotes, CRLF, a UTF-8 BOM unless all
   ASCII). A line break in value becomes a space: a line holds one item's
   comment. The comment as proposed (the text before a 0x04 character) keeps
   what follows that character. Nothing is written when nothing changes. A
   change refuses (NOT_SUPPORTED) a Flat View item in a subfolder, as 7zFM's,
   and a name the file cannot hold: a quote, a tab or a line break, a space at
   either end, not UTF-8, or the name of another item of the folder in other
   letter case (descript.ion compares names without case); NOT_FOUND for an
   item that is not there. It never replaces a descript.ion that holds a NUL
   or is not UTF-8 (DATA), nor one this user cannot write to (ACCESS). The new
   file is made in a stage beside the old one (zpf::DestinationStage) and
   renamed over it, with its permissions (and its owner and group where this
   user may give them). CHANGED when descript.ion changed meanwhile. */
int64_t zpf_mutate_comment(const char *root, const char *name, char *out, int64_t capacity, int64_t *error);
int64_t zpf_mutate_comment_set(const char *root, const char *name, const char *value, int64_t *error);
/* zpf_mutate_failure_text's operation for zpf_mutate_comment_set and
   zpf_mutate_comment (with zpfm.h's ZPFM_MUTATE_* values). */
#define ZPF_MUTATE_COMMENT INT64_C(4)
/* A failed zpf_mutate_path (mutate/zpfm_mutate_path.h) in upstream's words:
   part 0 the title ("Error Renaming File or Folder", "Error Creating Folder",
   "Error Creating File", "Error Deleting File or Folder"; for
   ZPF_MUTATE_COMMENT, a failed zpf_mutate_comment or zpf_mutate_comment_set,
   "Set Comment Error"), part 1 the item (name) and the reason: the system's
   for error (an errno value; ELOOP is a folder on the way that is a link), or
   the result's when error is 0 (a comment's DATA: descript.ion cannot be
   read as comments and is left as it is; its NOT_SUPPORTED: descript.ion
   cannot hold a comment for this name). */
int64_t zpf_mutate_failure_text(int64_t operation, const char *name, int64_t result, int64_t error,
    int64_t part, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
