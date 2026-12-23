#ifndef ZPFM_LINK_H
#define ZPFM_LINK_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; dynamic ABI version 2 is unchanged. */
#define ZPF_LINK_ABI_VERSION INT64_C(1)
#define ZPF_LINK_CAP_SYMBOLIC INT64_C(1)
#define ZPF_LINK_CAP_HARD INT64_C(2)
#define ZPF_LINK_SYMBOLIC INT64_C(0)
#define ZPF_LINK_HARD INT64_C(1)
#define ZPF_LINK_ERR_CROSS_DEVICE INT64_C(-1001)
#define ZPF_LINK_ERR_PERMISSION INT64_C(-1002)
int64_t zpf_link_abi_version(void);
int64_t zpf_link_caps(void);
/* Synchronous, filesystem only. directory is absolute and existing; name is one
 * nonempty POSIX leaf (not . or ..). target is nonempty, borrowed NUL-terminated
 * UTF-8; symbolic target text is stored verbatim, even relative/dangling/cyclic.
 * Relative hard targets resolve from directory. Hard targets must be regular
 * files, never directories or symlinks; the opened source inode is pinned.
 * Atomic no-replace for BOTH kinds, including dangling destination links.
 * No implicit unlink, replacement, parent creation or target normalization.
 * Returns ZPFM errors or the two specific errors above. Reopen affected folders. */
int64_t zpf_link_create(const char *directory, const char *name,
                       const char *target, int64_t kind);
/* Points the symbolic link name in directory at target, as upstream's Link
 * sets an existing link's data: a new link under a temporary name beside it
 * is renamed over it, so the name is never missing. An empty target removes
 * the link. Only a symbolic link is changed: anything else there is
 * ZPFM_ERR_EXISTS, nothing there ZPFM_ERR_NOT_FOUND. The name is checked to
 * be a link just before the rename or the removal: another process that puts
 * an item there in between has it replaced or removed (in a sticky folder,
 * only the link's owner can). directory and name as for zpf_link_create. */
int64_t zpf_link_retarget(const char *directory, const char *name, const char *target);
/* The Link dialog's fields, as upstream's CLinkDialog takes them: from is the
 * link's path as typed, absolute or relative to base (the panel's folder).
 * Its last part, as typed, is the link's name (empty, "." or ".." is
 * ZPFM_ERR_INVALID_ARG); its folder is taken with "." and ".." by name
 * (zpf_navigation_absolute), as Windows takes a path.
 * - SYMBOLIC: a symbolic link already there takes target
 *   (zpf_link_retarget; an empty target removes it), as upstream's
 *   SetReparseData; any other item there is ZPFM_ERR_EXISTS: a file or folder
 *   is never turned into a link. With nothing there, an empty target is
 *   ZPFM_ERR_NOT_FOUND; otherwise the missing folders are made
 *   (zpf_transfer_target_make; a file in their way is ZPFM_ERR_NOT_FOUND),
 *   then as zpf_link_create, and the folders made are removed again when the
 *   link is not made.
 * - HARD: as zpf_link_create (no folder is made, as upstream's CreateHardLink). */
int64_t zpf_link_create_path(const char *base, const char *from, const char *target, int64_t kind);
/* What the Link dialog proposes for item, the selected item's absolute path,
 * as upstream's CApp::Link and CLinkDialog::OnInit. For a symbolic link: FROM
 * is the link itself, TO its target as stored, CURRENT that target, or
 * "ERROR:  : <reason>" in the lookup's words when it cannot be read. For any
 * other item: FROM is other (the other panel's folder on disk; NULL or empty
 * with one panel, or another not on disk) or else the item's folder, ending
 * in '/'; TO is item; CURRENT is empty. An item gone since it was listed,
 * or that cannot be examined, proposes nothing (each field empty). The type is zpf_link_default_kind's.
 * Buffer convention of zpfm_text.h. */
#define ZPF_LINK_FROM INT64_C(0)
#define ZPF_LINK_TO INT64_C(1)
#define ZPF_LINK_CURRENT INT64_C(2)
int64_t zpf_link_proposal(const char *item, const char *other, int64_t field, ZpfTextLookup lookup, void *user,
                          char *out, int64_t capacity);
/* The type the Link dialog proposes for the selected item path, as upstream's
 * OnInit: SYMBOLIC for nothing there, a folder or a link; HARD for any other
 * item where hard links can be made (ZPF_LINK_CAP_HARD); else SYMBOLIC. */
int64_t zpf_link_default_kind(const char *path);
/* Why a link was not made or changed, in the lookup's words, for a result of
 * zpf_link_create, zpf_link_retarget or zpf_link_create_path. Buffer
 * convention of zpfm_text.h. */
int64_t zpf_link_failure_text(int64_t result, ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
