/* Internal static C extension. Not part of the frozen dynamic ABI. */
#ifndef ZPFM_OPERATION_IDENTITY_H
#define ZPFM_OPERATION_IDENTITY_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_OPERATION_IDENTITY_ABI_VERSION INT64_C(4)
#define ZPF_OPERATION_IDENTITY_PHYSICAL INT64_C(0)
#define ZPF_OPERATION_IDENTITY_DIRECTORY INT64_C(1)
#define ZPF_OPERATION_IDENTITY_FORMAT INT64_C(2)
#define ZPF_OPERATION_IDENTITY_MEMBER INT64_C(3)
typedef struct ZpfOperationIdentity ZpfOperationIdentity;
int64_t zpf_operation_identity_abi_version(void);
/* Copy the identity captured when this archive folder was opened, not a new
   source snapshot. Independent of the folder/context lifetime. No callbacks
   retained. The password the open was given is kept with the level, as
   upstream's CFolderLink keeps it, and every copy of the level's identity
   shares it (both panels, a route's copy): its reopen and every operation on
   it answer with it before asking (zpfm_operation_read.h); opening an item
   that asked for another keeps that one for the items. It stays in process
   memory, as upstream's, and the level clears its copy when the last
   identity is freed. v2 guards regular
   primary sources (including symlink resolution), regular sibling volumes and
   absent/rejected sibling probes.
   v3 also retains Flat mode and nested parent/member identities. Filesystem
   and special primary sources refuse. A secondary volume that is a symbolic
   link is followed, as upstream follows it, and both the link and the file
   it leads to are guarded. */
int64_t zpf_operation_identity_capture(const ZpfmFolder *, ZpfOperationIdentity **);
void zpf_operation_identity_free(ZpfOperationIdentity *);
/* Strings belong to identity until free. Directory uses the existing escaped
   archive-component syntax; physical path and format are always separate.
   Empty format means the original open was automatic. For nested identities,
   PHYSICAL is the outermost source and MEMBER is the selected parent member.
   DIRECTORY/FORMAT describe the current archive. Private cache paths never
   cross this seam. MEMBER is empty for a non-nested identity. */
int64_t zpf_operation_identity_get(const ZpfOperationIdentity *, int64_t field, const char **);
/* CHANGED means stale/replaced/missing source; never silently refresh an identity.
   NO_MEM when memory runs out examining it, never said as CHANGED.
   Metadata validation is not a lock against unsynchronized external writers. */
int64_t zpf_operation_identity_check(const ZpfOperationIdentity *);
/* Reopen exactly the retained view, validating before and after callbacks.
   The returned folder belongs to ctx. */
int64_t zpf_operation_identity_reopen(const ZpfOperationIdentity *, ZpfmCtx *,
    const ZpfmReadCallbacks *, ZpfmFolder **);
/* Open a relative archive-directory view; empty directory preserves the current
   directory. flat is 0/1. No dot/dot-dot, host paths or handler-in-path syntax.
   Capture the returned folder to retain the new directory/Flat view. */
int64_t zpf_operation_identity_view(const ZpfOperationIdentity *, ZpfmCtx *,
    const char *directory, int64_t flat, const ZpfmReadCallbacks *, ZpfmFolder **);
/* v4: a nested archive (zpf_operation_read_enter) is a private copy of its
   member, as upstream's temp file. A panel showing the level HOLDs it while it
   is there. Changes made inside a held level change only that copy, and
   earlier identities of the level become stale; a change to a level nobody
   holds is written up through its parents at once. RELEASE ends a hold when
   the panel leaves; discard=1 (the user declined the update) makes later
   changes to the level fail with CHANGED, once no other panel holds the
   level (zpf_route_copy shares it): the last panel that leaves decides. SAME_LEVEL is ZPFM_TRUE when two
   identities show one nested level's copy. MODIFIED is
   ZPFM_TRUE when this level's copy was changed since it was entered or last
   written into its parent (zpf_operation_mutation_update_parent), else
   ZPFM_FALSE. CURRENT returns the level's identity at its root (no directory,
   not Flat) as the copy now is; the parent must be unchanged. A level that is
   not nested returns CHANGED when stale; out of memory examining either is
   NO_MEM, never CHANGED. KEEP leaves the level's copy on disk
   after the last identity is freed and returns its path, for recovery after a
   failed update (upstream names its temp file); the path belongs to the
   identity. PARENT copies the identity of the level holding a nested level's
   member (NOT_FOUND when the level is not nested). */
int64_t zpf_operation_identity_hold(const ZpfOperationIdentity *);
int64_t zpf_operation_identity_release(const ZpfOperationIdentity *, int64_t discard);
int64_t zpf_operation_identity_same_level(const ZpfOperationIdentity *, const ZpfOperationIdentity *);
int64_t zpf_operation_identity_modified(const ZpfOperationIdentity *);
int64_t zpf_operation_identity_parent(const ZpfOperationIdentity *, ZpfOperationIdentity **);
int64_t zpf_operation_identity_current(const ZpfOperationIdentity *, ZpfOperationIdentity **);
int64_t zpf_operation_identity_keep(const ZpfOperationIdentity *, const char **path);
/* KEEP into folder, a recovery item of the scratch store (zpf_scratch_item,
   ZPF_SCRATCH_RECOVERY), so Delete Temporary Files lists the copy: it moves
   there under its own name (onto another filesystem it is copied with its
   quarantine, after a free-space check, then removed from its private
   folder), and its new path is copied into path (ZPFM_TEXT_RESULT, zpfm.h).
   The copy onto another filesystem reads and writes the whole archive: run
   it on a worker; callbacks (may be NULL) gives its progress and cancel, in
   bytes of one file. On a failure, a cancel (ZPFM_ERR_ABORTED) too, the copy
   stays where it was, nothing is made in folder, and KEEP still leaves it
   there. */
int64_t zpf_operation_identity_keep_in(const ZpfOperationIdentity *, const char *folder, char *path,
    int64_t capacity, const ZpfmReadCallbacks *callbacks);
#ifdef __cplusplus
}
#endif
#endif
