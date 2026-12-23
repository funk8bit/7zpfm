#ifndef ZPFM_OPEN_H
#define ZPFM_OPEN_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_OPEN_ABI_VERSION INT64_C(1)
int64_t zpf_open_abi_version(void);
/* Inspection snapshot of a filesystem archive. UTF-8 engine type syntax:
   * = one level, # = parser, or a linked handler name (e.g. zip).
   Nonempty type snapshots are browse-only: path-based operations would reopen
   with automatic detection and must not be used on these snapshots. */
int64_t zpf_open_format(ZpfmCtx *, const char *path, const char *type,
                       const ZpfmReadCallbacks *, ZpfmFolder **);
/* What upstream's file manager shows when a panel opens an archive: the level
   that did not open (such as a member that is not of the type its name says),
   the type it was expected to be and its errors. With a folder, that folder's
   archive; with NULL, the context's last open that failed as an archive. Empty
   (1 byte) when there is nothing to show. */
int64_t zpf_open_errors_text(ZpfmCtx *, ZpfmFolder *, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
