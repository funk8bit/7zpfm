/* Internal static C extension; frozen public exports and layouts unchanged. */
#ifndef ZPFM_OPERATION_MUTATION_H
#define ZPFM_OPERATION_MUTATION_H
#include "zpfm_operation_identity.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_OPERATION_MUTATION_ABI_VERSION INT64_C(5)
#define ZPF_OPERATION_MUTATION_DELETE INT64_C(1)
#define ZPF_OPERATION_MUTATION_RENAME INT64_C(2)
#define ZPF_OPERATION_MUTATION_WRITEBACK INT64_C(4)
#define ZPF_OPERATION_MUTATION_ADD INT64_C(8)
#define ZPF_OPERATION_MUTATION_COMMENT INT64_C(16)
#define ZPF_OPERATION_MUTATION_CREATE_FOLDER INT64_C(32)
#define ZPF_OPERATION_MUTATION_WRITABLE INT64_C(0)
#define ZPF_OPERATION_MUTATION_PARSER INT64_C(1)
#define ZPF_OPERATION_MUTATION_READ_ONLY INT64_C(2)
#define ZPF_OPERATION_MUTATION_UNADDRESSABLE INT64_C(3)
#define ZPF_OPERATION_MUTATION_LINK_SOURCE INT64_C(4)
#define ZPF_OPERATION_MUTATION_PARENT_READ_ONLY INT64_C(5)
/* v5: a single-stream handler (gzip, bzip2, xz, zstd) holds one item named
   after the archive: it can be written back (and, for gzip, which stores a
   name, renamed), but items cannot be added, deleted or made. Given with
   the capabilities that remain. */
#define ZPF_OPERATION_MUTATION_SINGLE_STREAM INT64_C(6)
/* Upstream's own refusals when it updates (Update.cpp): a volume set, data
   after the end of the archive, and an archive file that cannot be written
   ("The file is read-only"). */
#define ZPF_OPERATION_MUTATION_VOLUMES INT64_C(7)
#define ZPF_OPERATION_MUTATION_TAIL INT64_C(8)
#define ZPF_OPERATION_MUTATION_FILE_READ_ONLY INT64_C(9)
int64_t zpf_operation_mutation_abi_version(void);
/* Probe the exact handler/context and every parent. What can change follows
   the handler, as upstream's CAgent::CanUpdate: one that writes archives with
   named items allows everything; a single-stream one gives its reason with the
   capabilities left. A folder link on the way to the archive is followed and
   the change published to the file it resolves to; an archive that is itself
   a link is LINK_SOURCE. A successful probe with zero capabilities supplies a
   specific reason; stale identities return CHANGED.
   No password or live provider is retained. */
int64_t zpf_operation_mutation_probe(const ZpfOperationIdentity *,
    const ZpfmReadCallbacks *, int64_t *caps, int64_t *reason);
/* The probe's answer for the archive view open in folder, by the same rules,
   without opening anything: the folder's handler, its file as captured, and
   for a nested level the parent's answer recorded when the level was entered
   (zpf_operation_read_enter). CHANGED when the archive changed since the view
   was opened; NOT_SUPPORTED for a folder that is not an archive view. For
   menus and other questions asked on the panel's thread; an operation probes
   again when it runs. */
int64_t zpf_archive_write_state(ZpfmFolder *folder, int64_t *caps, int64_t *reason);
/* Names are exact NAME identities (relative paths in Flat). Rename takes a
   literal UTF-8 leaf. Writeback replaces one regular member from a regular
   absolute host file, keeping its archive name. Writes are staged, then
   replace the outer file or, inside a nested archive, only that level's
   private copy (see zpf_operation_identity_modified). Success invalidates the
   old identity. Capture a newly opened view (for a nested level, from
   zpf_operation_identity_current) before another operation. */
int64_t zpf_operation_mutation_delete(const ZpfOperationIdentity *,
    const char *const *, int64_t count, const ZpfmUpdateCallbacks *);
int64_t zpf_operation_mutation_rename(const ZpfOperationIdentity *,
    const char *name, const char *new_name, const ZpfmUpdateCallbacks *);
int64_t zpf_operation_mutation_writeback(const ZpfOperationIdentity *,
    const char *name, const char *file, const ZpfmUpdateCallbacks *);
/* Create a native directory relative to the retained view (also in Flat).
   name is a literal confined UTF-8 relative path, never an escaped identity.
   No existing file/directory is replaced. Requires CREATE_FOLDER from probe. */
int64_t zpf_operation_mutation_create_folder(const ZpfOperationIdentity *,
    const char *name, const ZpfmUpdateCallbacks *);
/* ZIP member metadata only. get returns UTF-8 byte length (excluding NUL),
   or an error; NULL/0 queries length. Reads validate the retained source set.
   Edits require COMMENT in the exact view's probe and writable parents.
   Empty clears; a comment zpf_operation_comment_check refuses is refused. */
int64_t zpf_operation_comment_get(const ZpfOperationIdentity *, const char *name,
    char *buffer, int64_t capacity, const ZpfmReadCallbacks *);
int64_t zpf_operation_mutation_comment(const ZpfOperationIdentity *,
    const char *name, const char *comment, const ZpfmUpdateCallbacks *);
/* Whether an archive item can take comment, its size bytes: at most 65535
   (a ZIP item comment's field), valid UTF-8 and no NUL. ZPFM_OK, or
   ZPFM_ERR_INVALID_ARG, which zpf_operation_comment_refusal_text words; both
   frontends refuse such a comment in the Comment box, before anything runs. */
int64_t zpf_operation_comment_check(const char *comment, int64_t size);
/* Each endpoint is either a retained archive identity or an absolute filesystem
   directory (identity NULL). Archive selection names use the source view;
   filesystem selections are relative paths taken as zpf_flat_transfer takes
   them (flat/zpfm_flat.h): no empty, "." or ".." part (INVALID_ARG), never
   through a link below the folder (FOLDER_LINK, named), an item of a folder
   also given, or one given twice, taken once. Into another archive an item
   whose name the stage's filesystem takes as an earlier item's (held twice,
   or a case or normalisation twin) is left out and listed with EXISTS, and a
   move then deletes no member. flags: MOVE and/or REPLACE.
   Destination finishes before source deletion. On failure a completed copy may
   remain, but uncommitted archive originals and changed source files survive.
   Same-archive moves share one staged commit. A move into or out of a nested
   level is NOT_SUPPORTED unless both ends are in that level: the level changes
   only its private copy until it is left.
   A filesystem input's links are followed into an archive, as Add follows
   them; a move deletes a followed link, never what it leads to.
   Unreadable filesystem inputs follow the copy contract (zpfm.h, the
   ZPFM_TRANSFER_* flags): left out of an archive destination, with
   COMPLETED_WITH_OMISSIONS or, for a move that then deletes no source,
   COMPLETED_SOURCES_RETAINED. Into a filesystem
   folder, zpf_operation_transfer_ask (transfer/zpfm_transfer_ask.h) asks about
   each clash instead. */
int64_t zpf_operation_mutation_transfer(const ZpfOperationIdentity *source,
    const char *source_directory, const ZpfOperationIdentity *destination,
    const char *destination_directory, const char *const *items, int64_t count,
    int64_t flags, const ZpfmUpdateCallbacks *);
/* Leaving a modified nested level: write its copy into the parent (the outer
   file, or the parent level's copy, which is then modified). Requires
   WRITEBACK on the parent. On failure the copy is unchanged; see
   zpf_operation_identity_keep. */
int64_t zpf_operation_mutation_update_parent(const ZpfOperationIdentity *,
    const ZpfmUpdateCallbacks *);
/* Why the Comment box refuses a comment zpf_operation_comment_check refuses
   (zpfm_operation_mutation.h). Buffer convention as zpfm_text.h. */
int64_t zpf_operation_comment_refusal_text(ZpfTextLookup, void *, char *, int64_t);
/* Why an archive view cannot be changed: a ZPF_OPERATION_MUTATION_* reason
   (archive/zpfm_operation_mutation.h) in upstream's words where it has them,
   or ZPFM_ERR_CHANGED for an archive changed since it was opened. One wording
   for menus, toolbars and an external edit's write-back. */
int64_t zpf_operation_mutation_reason_text(int64_t reason, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
