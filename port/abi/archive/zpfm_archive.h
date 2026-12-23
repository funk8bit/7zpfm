#ifndef ZPFM_ARCHIVE_H
#define ZPFM_ARCHIVE_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Independently versioned, statically linked internal operation seam.
 * Not a new dynamic engine export or an alteration of frozen engine ABI version 2.
 * All UTF-8 inputs and callback data remain caller-owned until return.
 */
#define ZPF_ARCHIVE_ABI_VERSION INT64_C(1)
#define ZPF_ARCHIVE_VOLUME_READY INT64_C(1005)
#define ZPF_ARCHIVE_VOLUME_INCOMPLETE INT64_C(1006)
/* Validate volume sizes as upstream's dialog reads them (ParseVolumeSizes):
 * positive sizes separated by spaces, each optionally followed by B, K, M, G or
 * T (binary units) and text up to the next space ("650M - CD"); '-' ends the
 * text, and text with no size ("-") asks for no volumes. The last size
 * repeats. Overflow and malformed text are rejected (upstream's "Incorrect
 * volume size"). Returns ZPFM_OK, ZPFM_ERR_INVALID_ARG for an incorrect
 * volume size, or ZPFM_ERR_NO_MEM when the sizes cannot be held. */
int64_t zpf_archive_volume_sizes_valid(const char *sizes);
/* The last volume size when it is under 100 KiB, which upstream's dialog
 * confirms before splitting ("Specified volume size: {0} bytes. Are you sure
 * you want to split archive into such volumes?"); 0 when it is not or there
 * is no size; ZPFM_ERR_INVALID_ARG for an incorrect volume size;
 * ZPFM_ERR_NO_MEM when the sizes cannot be held. */
int64_t zpf_archive_volume_size_small(const char *sizes);
/* Whether the dialog's sizes ask for volumes: 1 when they hold a size, 0 when
 * they hold none (NULL, empty or white space, or "-" with no size before
 * it), ZPFM_ERR_INVALID_ARG for an incorrect volume size, ZPFM_ERR_NO_MEM
 * when the sizes cannot be held. */
int64_t zpf_archive_volume_split(const char *sizes);
/* Upstream's checks of the archive password on OK: a ZIP password uses
 * printable ASCII only (0x20 to 0x7F), and with an AES method at most 99
 * characters. Returns ZPFM_OK or one of the reasons below; the dialog shows
 * upstream's message and stays open. A NULL or empty password passes. */
#define ZPF_ARCHIVE_PASSWORD_ASCII INT64_C(1)    /* "Use only English letters, numbers and special characters (!, #, $, ...) for password." */
#define ZPF_ARCHIVE_PASSWORD_TOO_LONG INT64_C(2) /* "Password is too long" */
int64_t zpf_archive_password_check(const char *format, const char *method, const char *password);
/* As zpf_archive_password_check, for a password of length bytes as a field
   holds it: ZPF_ARCHIVE_PASSWORD_NUL when it holds a NUL, which every password
   field refuses (a question, Add, Extract): the engine would take only the
   text before it. NULL format and method check only that, for a password
   asked to open or extract. ZPFM_ERR_INVALID_ARG for a NULL password with a
   length or a negative length. */
#define ZPF_ARCHIVE_PASSWORD_NUL INT64_C(3) /* "The password contains a NUL character." */
int64_t zpf_archive_password_check_text(const char *format, const char *method, const char *password,
                                        int64_t length);
/* Returns UTF-8 byte length excluding NUL; buffer must have length+1 bytes.
 * NULL/zero queries length. No borrowed storage. */
int64_t zpf_archive_get_comment(ZpfmFolder *folder, int64_t item,
    char *buffer, int64_t capacity);
#define ZPF_ARCHIVE_PROP_UINT INT64_C(0)
#define ZPF_ARCHIVE_PROP_BOOL INT64_C(1)
#define ZPF_ARCHIVE_PROP_TEXT INT64_C(2)
/* A TEXT value is typed as upstream's SetProperties.cpp types the Add
 * dialog's: digits are a number; an empty value is no value, or a boolean when
 * the name ends in '+' or '-', which is taken off. Properties reach the
 * handler in their order, after the advanced options' time properties; a
 * later one with the same name takes the place of the earlier, as upstream's
 * handlers take them. */
typedef struct ZpfArchiveProperty {
  const char *name;
  int64_t type, number;
  const char *text;
} ZpfArchiveProperty;
/* ZpfArchiveOptions.replace: what is done with an archive that exists at the
 * destination. REPLACE runs as if there were none (the old archive is not
 * opened; the chosen update mode and options apply as to a new archive) and
 * puts the new archive in its place only once it is written, so a run that
 * fails or is cancelled leaves the old one; the other checks of an existing
 * destination (a folder, a link or special file, read-only) apply as to
 * UPDATE. Volumes are never updated: with NONE or UPDATE one that exists
 * fails, and REPLACE is refused. */
#define ZPF_ARCHIVE_EXISTING_NONE INT64_C(0)    /* fail if output exists */
#define ZPF_ARCHIVE_EXISTING_UPDATE INT64_C(1)  /* update the existing archive */
#define ZPF_ARCHIVE_EXISTING_REPLACE INT64_C(2) /* replace the existing archive */
typedef struct ZpfArchiveOptions {
  int64_t abi_version, struct_size;
  const char *format; /* internal handler name, e.g. "7z" or "zip" */
  int64_t replace; /* ZPF_ARCHIVE_EXISTING_NONE, _UPDATE or _REPLACE */
  const char *password; /* NULL: no new encryption; empty string is a password */
  const ZpfArchiveProperty *properties;
  int64_t property_count;
} ZpfArchiveOptions;
/* Additive policy contract; existing options and strict entry point stay v1. */
#define ZPF_ARCHIVE_POLICY_ABI_VERSION INT64_C(1)
#define ZPF_ARCHIVE_POLICY_LINKS_VERSION INT64_C(2)
#define ZPF_ARCHIVE_CREATED_WITH_OMISSIONS INT64_C(1)
#define ZPF_ARCHIVE_LINK_SKIPPED INT64_C(1001)
#define ZPF_ARCHIVE_LINK_REJECTED INT64_C(1002)
/* No longer sent: a special file is left out (INPUT_SKIPPED with
 * ZPFM_ERR_NOT_REGULAR). */
#define ZPF_ARCHIVE_SPECIAL_REJECTED INT64_C(1003)
#define ZPF_ARCHIVE_NO_INPUTS INT64_C(1004)
/* A file changed during the run: it is archived as it was read, and the
 * archive is still made. Delete after compression then deletes no source. */
#define ZPF_ARCHIVE_SOURCE_CHANGED INT64_C(1007)
#define ZPF_ARCHIVE_SOURCE_RETAINED INT64_C(1008)
/* A SOURCE_RETAINED event's result says why the source was kept: an engine
 * result (the system's reason, ZPFM_ERR_CHANGED, ZPFM_ERR_NO_SPACE, ...), or
 * one of these: an input was left out of the archive, the archive's copy of
 * the source differs from it, or it is reached through a symbolic link that
 * was followed (only the link itself is deleted). */
#define ZPF_ARCHIVE_RETAINED_OMISSIONS INT64_C(1)
#define ZPF_ARCHIVE_RETAINED_DIFFERS INT64_C(2)
#define ZPF_ARCHIVE_RETAINED_LINKED INT64_C(3)
#define ZPF_ARCHIVE_SOURCE_DELETED INT64_C(1009)
#define ZPF_ARCHIVE_ATIME_UNAVAILABLE INT64_C(1010)
#define ZPF_ARCHIVE_BIRTH_TIME_UNAVAILABLE INT64_C(1011)
#define ZPF_ARCHIVE_SINGLE_FILE_REQUIRED INT64_C(1012)
/* gzip/bzip2/xz require exactly one selected regular file. This event reports
 * invalid directory/multiple selection before traversal or output creation;
 * result is INVALID_ARG, path is the source selection root or directory. */
#define ZPF_ARCHIVE_INPUT_SKIPPED ZPFM_UPDATE_INPUT_SKIPPED
/* As upstream does, an input that cannot be listed or opened is left out and
 * the archive is still created, with omissions. result is the reason:
 * ZPFM_ERR_ACCESS, ZPFM_ERR_NOT_FOUND or ZPFM_ERR_READ; ZPFM_ERR_NOT_REGULAR
 * for a named pipe, device or socket; with links followed ZPFM_ERR_LINK_BACK
 * for a link back into a folder it is reached through and ZPFM_ERR_LINK_LOOP
 * for a chain the system refuses. A directory that cannot be listed is stored
 * without its contents. A file that opens and then fails to read stops the
 * run: it is named with an ERROR event, and no archive is made or changed. */
#define ZPF_ARCHIVE_CREATED_SOURCES_RETAINED INT64_C(2)
/* These update-event kinds carry the exact UTF-8 path. Nonzero callback return
 * cancels, like SCAN. Skipped paths are reported once per operation. */
/* Version 1: unchecked rejects links (skip_symbolic_links 1 leaves them out).
 * Version 2 (LINKS), as upstream's Add: links are followed (store_symbolic_links
 * 0): a link stands for what it leads to, under its own name, and a link to a
 * folder is entered; one that cannot be followed is left out with its reason
 * (INPUT_SKIPPED, the archive still made), and so is one that leads back into
 * a folder it is reached through, the selection's folder and those above it
 * included (ZPFM_ERR_LINK_BACK), which upstream enters again until the system
 * refuses the path. A FIFO or device it leads to is left out, as any is. With
 * store_symbolic_links 1 links are stored as links (upstream's metadata and
 * target bytes), never followed (7z, zip, tar, wim; another format refuses).
 * skip_symbolic_links is 0. Version 1 takes store_symbolic_links as 0. */
typedef struct ZpfArchivePolicy {
  int64_t abi_version, struct_size, skip_symbolic_links, store_symbolic_links;
} ZpfArchivePolicy;
/* Returns CREATED_WITH_OMISSIONS only after commit; negative means failure.
 * A NULL policy and version 1 never follow links; version 2 follows them
 * unless store_symbolic_links is 1 (above). All-skipped top-level selections
 * fail without output.
 * Add/update retains pre-existing entries not supplied by the current inputs. */
int64_t zpf_archive_run_with_policy(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfArchivePolicy *policy, const ZpfmUpdateCallbacks *callbacks);
#define ZPF_ARCHIVE_MODE_ADD INT64_C(0)
#define ZPF_ARCHIVE_MODE_UPDATE INT64_C(1)
#define ZPF_ARCHIVE_MODE_FRESHEN INT64_C(2)
#define ZPF_ARCHIVE_MODE_SYNC INT64_C(3)
/* Supported mode bits (1 << mode): all four for each format Add writes (7z,
 * zip, gzip, bzip2, xz, tar, wim), as upstream; unknown formats return zero.
 * gzip and bzip2 write exactly one item and xz at most one: an update that
 * would leave another count fails (INVALID_ARG), as upstream's handlers. */
int64_t zpf_archive_update_modes(const char *format);
/* Sync removes EVERY archive-only entry, including unselected top-level names.
 * An input left out (one that cannot be read, a special file) is not among
 * the inputs, so its entry is removed, as upstream's Sync removes the entry of
 * an input its scan could not take. Skip-links (versions 1 and 2) + Sync is
 * refused: a policy's omission must not become implicit deletion.
 * Legacy entry points always use ADD. */
int64_t zpf_archive_run_mode(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfArchivePolicy *policy, int64_t mode, const ZpfmUpdateCallbacks *callbacks);
/* Create-only volumes of any format Add writes, destination + .001, .002, ... .
 * Uses seekable engine multi-volume output, not ZIP spanned-disk format.
 * No replace: every update mode runs against no archive, as upstream's. As
 * upstream's update, an existing first volume (.001) is refused before any
 * work, and so is an existing destination without a number, a file or a
 * folder (a MESSAGE naming each); a later volume that is needed and already
 * exists is named (ERROR, EXISTS) and nothing is published.
 * READY events name staged volumes; COMMITTED names each published volume.
 * On publication failure VOLUME_INCOMPLETE names every retained output.
 * No crash-atomic multi-file commit is claimed. NULL sizes uses ordinary mode. */
int64_t zpf_archive_run_volumes(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfArchivePolicy *policy, int64_t mode, const char *sizes,
    const ZpfmUpdateCallbacks *callbacks);
/* Advanced v1: explicit deletion is opt-in. A committed archive is reopened
 * and extracted privately, beside it, for byte comparison before any source
 * removal; the sources' size must be free there. On verification failure,
 * omissions or too little space all sources are retained and reported, with
 * the reason (ZPFM_ERR_NO_SPACE for space).
 * Inputs must remain stable from preflight through commit (POSIX sharing is
 * permitted, changing inputs are not; a followed link and what it leads to are
 * both checked). No filesystem snapshot guarantee. With links followed (policy
 * version 2) a followed link itself is deleted once what it leads to is found
 * in the archive; what is reached through a followed link is kept and listed
 * (SOURCE_RETAINED, RETAINED_LINKED).
 * delete_sources is 0 or 1. Other entry points never delete sources.
 * latest_archive_time, as upstream's -stl: the archive's modification time is
 * the newest of its items' (from disk for an item read or unchanged, else the
 * archive's) and of the files read. */
typedef struct ZpfArchiveAdvanced {
  int64_t abi_version, struct_size, delete_sources;
  /* preserve_atime: a file whose access time cannot be kept (Linux refuses
   * O_NOATIME to a non-owner; macOS keeps it only where the filesystem does not
   * update it) is read as upstream reads it, without keeping it, and reported
   * (ATIME_UNAVAILABLE); the archive is made. */
  int64_t hard_links, preserve_atime, latest_archive_time;
  /* 0 the handler's default (nothing passed), 1 store, 2 omit. A creation time
   * is the birth time; storing it, a file without one gets its inode change
   * time, as upstream gives every file, and is reported
   * (BIRTH_TIME_UNAVAILABLE); the archive is made. When an archive that holds
   * creation times is updated with 0, a new file without a birth time gets its
   * inode change time too. */
  int64_t mtime, atime, ctime;
  /* 0 default; 1 Windows (100ns), 2 Unix (1s), 3 DOS (2s), 4 Linux (1ns). */
  int64_t time_precision;
  /* 0 relative to source, 1 full path without leading slash, 2 absolute names.
   * Modes 1/2: 7z/ZIP/TAR/WIM only. Extraction always stays under its destination.
   * Archive NAME/PATH identities encode '%' as %25, an empty component as
   * %00, and a member named "." or ".." as %2E or %2E%2E, so an identity's
   * parts are never path steps; a '/' inside a name is %2F, and half of a
   * UTF-16 surrogate pair in a name (a damaged name from Windows) is
   * %ED%xx%xx, its three bytes of generalised UTF-8, shown as U+FFFD (SHOWN
   * of zpf_archive_name). Reopen archive/%00/... to address its
   * leading-slash branch; pass the encoded NAME to operations. Display
   * decoding never changes selection. */
  int64_t path_mode;
  /* With delete_sources: once the archive is committed and checked, before any
   * source is deleted, before_delete(before_delete_user, archive) is called on
   * the operation's thread, with the archive's path; nonzero keeps every source
   * without listing them (the caller says why) and the result is
   * ZPF_ARCHIVE_CREATED_SOURCES_RETAINED. Compress and email hands the archive
   * to the mail program here, as upstream's Update mails it before it deletes
   * the files. It runs while the operation holds the process's archive lock:
   * it must not wait for another archive operation. NULL deletes them. */
  int64_t (*before_delete)(void *user, const char *archive);
  void *before_delete_user;
} ZpfArchiveAdvanced;
int64_t zpf_archive_run_advanced(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfArchivePolicy *policy, int64_t mode, const char *sizes,
    const ZpfArchiveAdvanced *advanced, const ZpfmUpdateCallbacks *callbacks);
int64_t zpf_archive_abi_version(void);
/* Filesystem source directory + immediate child names; two stored under one
 * name (a name given twice included) fail as upstream's update fails them
 * ("Duplicate filename on disk", ZPFM_ERR_DATA). Recursive,
 * relative archive paths; Add and replace update semantics. Internal codecs
 * choose their defaults when no properties are supplied. No source deletion.
 * Output is an absolute file path outside every selected input tree. Links are
 * refused; unreadable inputs, entries that cannot be examined, selected items
 * that have gone, links that cannot be read and special files (FIFOs,
 * devices, sockets: ZPFM_ERR_NOT_REGULAR) are skipped (INPUT_SKIPPED, as
 * upstream's scan) and the result is then CREATED_WITH_OMISSIONS. An existing
 * output that is updated must match options.format.
 * Transactional: cancellation/failure before commit preserves the old output;
 * a new output is installed without clobbering a concurrently created file.
 * Read/update callbacks run within this call, one at a time, but not all on
 * the calling thread: upstream's coder and decoder threads call some, as in
 * zpfm.h.
 * Refresh listings after return. A COMMITTED callback cannot cancel the commit.
 */
int64_t zpf_archive_run(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfmUpdateCallbacks *callbacks);
#ifdef __cplusplus
}
#endif
#endif
