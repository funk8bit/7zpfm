#ifndef ZPFM_EXTRACT_RUN_H
#define ZPFM_EXTRACT_RUN_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Native extraction, ABI 2: Extract of archives on disk (zpf_extract_batch
   below) and of an archive's view (zpf_operation_read_extract,
   archive/zpfm_operation_read.h). Synchronous, operation-local callbacks and
   secrets.
   Relative mode preserves paths below the opened archive folder. No-path mode
   emits only leaf basenames (not empty directories). Absolute mode (upstream's
   kAbsPaths) is relative mode except for the items stored with a leading '/':
   each goes to that path from the system's root, its "." and ".." parts
   dropped; existing folders on the way are taken through links, never through
   a link the archive holds, and no duplicate root folder is eliminated. When
   that puts anything outside the destination, the outside callback is asked
   once per archive, before anything is written or any folder made.
   Extract of archives on disk takes the destination's existing folders
   through links, as the kernel takes them, and makes the missing ones
   without following links (zpf_extract_destination_make); a view's
   extraction opens its destination without following links. All traversal
   below the destination is no-follow, descriptor based.
   Elimination removes one sole directory matching the destination basename.
   Collision choices: ask=0, replace=1, skip=2, rename incoming=3, rename existing=4.
   With ask, the callback gets both files' sizes and times, as upstream's
   AskOverwrite shows them, and returns a choice 1..4 or a negative error; set
   all=1 for this operation. ZpfExtractOptions.abi_version is the options
   layout, ZPF_EXTRACT_OPTIONS_VERSION.
   Directories merge. With replace, a file replaces an empty directory, as
   upstream does, and fails on one with contents; a directory never
   replaces a file.
   Password is used when given, else the engine's question is asked once
   (zpfm_password_retry.h). Nothing is persisted here.
   Items that fail are reported (ZPFM_UPDATE_ERROR, ZPFM_UPDATE_ENCRYPTED_ERROR,
   ZPFM_UPDATE_MESSAGE) and the rest is extracted, as upstream does; the result
   is then the first failure.
   A stop keeps what was extracted before it. Individual file writes are staged.
   Archive data is staged once, in a private directory inside the destination,
   and published from there. When the selection's declared unpacked size
   exceeds the destination's free space, nothing is written and the result is
   ZPF_EXTRACT_ERR_NO_SPACE. Transfers out of an archive return it too. */
#define ZPF_EXTRACT_RUN_ABI_VERSION INT64_C(2)
#define ZPF_EXTRACT_OPTIONS_VERSION INT64_C(2)
#define ZPF_EXTRACT_ERR_NO_SPACE INT64_C(-1002)
int64_t zpf_extract_run_abi_version(void);
/* One existing name met while publishing. Sizes are -1 for folders. Times
   are modification times in seconds since the epoch; the incoming one is the
   item's time as extracted. */
typedef struct ZpfExtractCollision {
  int64_t struct_size;
  const char *path;     /* the item, relative to its output folder, UTF-8 */
  const char *existing; /* the existing item's full path, UTF-8 */
  int64_t incoming_directory, existing_directory;
  int64_t existing_size, incoming_size;
  int64_t existing_time, incoming_time;
} ZpfExtractCollision;
typedef int64_t (*ZpfExtractCollisionFn)(void *user, const ZpfExtractCollision *collision,
                                         int64_t *all);
/* The question of absolute mode, on the operation's thread: text (UTF-8, in
   the installed catalogue's words, zpf_language_install) names the archive,
   how many files go outside the destination and the folders they go to, with
   control and direction characters escaped (zpf_open_safety_escape). Asked
   with Cancel as the default. Returns 1 to extract, 0 to stop
   (ZPFM_ERR_ABORTED), or a negative error. */
typedef int64_t (*ZpfExtractOutsideFn)(void *user, const char *text);
typedef struct {
 int64_t abi_version, struct_size;
 int64_t path_mode; /* 0 relative tree, 1 no paths, 2 absolute (needs outside) */
 int64_t overwrite_mode, eliminate_duplicate;
 const char *password; /* NULL means prompt when needed; UTF-8 borrowed for call */
 void *user;
 ZpfExtractCollisionFn collision;
 ZpfExtractOutsideFn outside; /* may be NULL except with path_mode 2 */
} ZpfExtractOptions;
/* Several archives in one operation, as upstream's Extract runs them. Every
   archive must exist before any is extracted (else ZPFM_UPDATE_ERROR with its
   path and the reason, nothing written). Each archive is opened first: one
   that does not open is reported, a file that is not an archive with
   ZPFM_UPDATE_MESSAGE in upstream's words, any other with ZPFM_UPDATE_ERROR
   (its path and reason), and the next is extracted. An archive's open errors
   and warnings are reported first with ZPFM_UPDATE_MESSAGE and count as a
   failure; the _text variants (zpfm_text.h) translate these reports. Its output folder, destination/folders[i] (or
   destination itself when folders is NULL), is made only once it has opened,
   as zpf_extract_destination_make makes it (each folder as its leaf), and
   messages name it as it was named; destination is absolute. Each '*' in
   destination is that archive's name, as upstream's Extract replaces it: the
   default name of the innermost level opened ("a.tgz" gives "a.tar"; of the
   outer level when it is a PE file), made a file name ('/', "." and ".."
   become '_'); the folders from the first that held a '*' down are made as
   leaves, never through a link. A
   cancel, running out of memory, a full disk or a folder that cannot be made
   stops the batch, as upstream's Extract stops at them; an archive that does
   not open, failing items, and a file the destination cannot take otherwise
   (one too large, a read-only filesystem) or a destination that cannot be
   opened, which end that archive's extraction, do not: as upstream's
   ExtractResult lists a file it cannot write and goes on. A password that
   worked, and "to all" collision answers, carry over to the later archives.
   Returns the stop's reason or the first failure. */
int64_t zpf_extract_batch(const char *const *archives, int64_t count, const char *destination,
                          const char *const *folders, const ZpfExtractOptions *options,
                          const ZpfmUpdateCallbacks *callbacks);
/* Makes the folder an extraction writes into, as upstream's CreateComplexDir
   makes its output folder (Extract.cpp): the folders of path (absolute) that
   exist are taken through links, as the kernel takes them (its own checks on
   links apply, such as Linux's protected_symlinks), the missing ones are made
   one at a time beneath them, never through a link, and so is leaf when not
   NULL: a folder name the operation derived (Extract to "name/", a batch's
   folders), which a link never stands in for. Nothing is opened through a
   link from there. Writes the resolved path into out (ZPFM_TEXT_RESULT: the
   bytes needed with the NUL; making it again is harmless). A folder that
   cannot be made is reported with ZPFM_UPDATE_MESSAGE in upstream's words,
   "Cannot create output directory : <reason> : <path>", and its reason
   returned (ZPFM_ERR_ACCESS, ZPFM_ERR_NO_SPACE, ZPFM_ERR_WRITE,
   ZPFM_ERR_CHANGED when the folder changed while it was opened,
   ZPFM_ERR_NO_MEM, ...). */
int64_t zpf_extract_destination_make(const char *path, const char *leaf, const ZpfmUpdateCallbacks *callbacks,
                                     char *out, int64_t capacity);
/* zpf_extract_batch, with its reports translated. An
   archive's open errors and warnings, and a file that does not open as an
   archive, are listed with ZPFM_UPDATE_MESSAGE in upstream's words; an archive
   with open errors or warnings then counts as failed (ZPFM_ERR_DATA, or
   ZPFM_ERR_UNEXPECTED_END), as upstream counts it, and is still extracted. */
int64_t zpf_extract_batch_text(const char *const *, int64_t, const char *, const char *const *,
    const ZpfExtractOptions *, const ZpfmUpdateCallbacks *, ZpfTextLookup, void *);
#ifdef __cplusplus
}
#endif
#endif
