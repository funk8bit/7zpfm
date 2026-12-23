#ifndef ZPFM_NAMING_H
#define ZPFM_NAMING_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Naming policy shared by both frontends: which names an operation accepts,
   the default archive name for a selection and the extraction folder name for
   an archive. Names are untrusted UTF-8. */
#define ZPF_NAMING_ABI_VERSION INT64_C(2)

/* Rules for zpf_name_check, combined with |. ZPF_NAME_COMPONENT alone checks
   one filesystem name: not empty, not "." or "..", no '/' and no NUL. */
#define ZPF_NAME_COMPONENT INT64_C(0)
#define ZPF_NAME_PATH INT64_C(1)         /* relative path: components joined by single '/' */
#define ZPF_NAME_ABSOLUTE INT64_C(2)     /* absolute path: leading '/', no "." or ".." component */
#define ZPF_NAME_NO_BACKSLASH INT64_C(4) /* names the engine reads: '\' is a Windows separator there */
#define ZPF_NAME_ARCHIVE INT64_C(8)      /* archive member: no '\', ':' or control character; UTF-8 */

/* Reason bits returned by zpf_name_check; 0 means the name is accepted. */
#define ZPF_NAME_EMPTY INT64_C(1)
#define ZPF_NAME_DOT INT64_C(2)         /* "." or ".." component */
#define ZPF_NAME_SEPARATOR INT64_C(4)   /* '/' in one name, or an empty path component */
#define ZPF_NAME_BACKSLASH INT64_C(8)
#define ZPF_NAME_COLON INT64_C(16)
#define ZPF_NAME_CONTROL INT64_C(32)    /* C0 control character or DEL */
#define ZPF_NAME_ENCODING INT64_C(64)   /* not valid UTF-8 */
#define ZPF_NAME_NUL INT64_C(128)
#define ZPF_NAME_RELATIVE INT64_C(256)  /* ZPF_NAME_ABSOLUTE: does not start with '/' */

int64_t zpf_naming_abi_version(void);
/* Checks length bytes at text, which may contain NUL. Returns the reason bits
   (0: accepted), or ZPFM_ERR_INVALID_ARG for a NULL text, a negative length or
   unknown rule bits. */
int64_t zpf_name_check(const char *text, int64_t length, int64_t rules);

/* Default name, without extension, for an archive of paths (absolute paths of
   items in one folder), as upstream CreateArchiveName: one item gives its
   name, without its extension when it is a file with exactly one '.'; several
   items give their folder's name, or "Archive". When an archive of that name
   (.7z .zip .tar .wim, or .sha256 for hash) is among the paths, "_N" is added
   with the smallest free N from 2. hash keeps a single item's extension.
   Returns the length of the result without its NUL and writes it when
   capacity exceeds that length; negative on error. */
int64_t zpf_archive_default_name(const char *const *paths, int64_t count, int64_t hash, char *out,
                                 int64_t capacity);
/* Extraction folder name for one archive file name, as upstream's
   GetSubFolderNameForExtract (ContextMenu.cpp) gives it for Extract and
   Extract to "name/": the name without its last extension and the spaces,
   tabs and line breaks that end it then ("name~" when it has no '.'). A
   ".001" volume also loses a ".7z", ".bz2", ".gz", ".rar" or ".zip" before it,
   and a ".rar" volume a ".part1", ".part01" or ".part001". Made a file name
   as upstream's Get_Correct_FsFile_Name makes it: '/' becomes '_', and a name
   that leaves nothing, ".", or ".." gives "_". Several archives name their
   folders otherwise ('*', zpf_extract_batch). Same return convention as
   zpf_archive_default_name. */
int64_t zpf_extract_folder_name(const char *archive_name, char *out, int64_t capacity);
/* v2: the archive the Add to Archive dialog's name gives, for OK and Browse,
   as upstream's GetFinalPath_Smart and smart archive naming: the name is
   trimmed (spaces, tabs, newlines), taken relative to directory (absolute)
   unless it is absolute itself, and its "." and ".." components resolved; a
   final name without a '.' gets "." extension, and a trailing '.' is dropped
   instead. ZPFM_ERR_INVALID_ARG (upstream's "Incorrect archive path") when
   ".." climbs above the root or no name is left (an empty name, or one that
   ends with '/'): unlike upstream, no ".7z" file is made for an empty name.
   Missing folders on the way are made by the archive operation. Same return
   convention as zpf_archive_default_name. */
int64_t zpf_archive_final_path(const char *directory, const char *name, const char *extension, char *out,
                               int64_t capacity);
/* The names an operation acts on when a folder and items below it are both
   selected (Flat View): each '/'-separated name that is not below another of
   names, the first of equal names. kept[i] receives 1 for a name kept and 0
   for one left out, in the caller's order. O(n log n) in count. Returns how
   many are kept, or ZPFM_ERR_INVALID_ARG for a NULL name. */
int64_t zpf_names_topmost(const char *const *names, int64_t count, int64_t *kept);
/* An archive item's NAME (or a '/'-separated path of them) in the identity
   syntax (zpfm_archive.h: '%' is %25, a '/' inside a name %2F, an empty
   component %00, half of a surrogate pair %ED%xx%xx) and the name as the
   panel shows it, as upstream shows an archive's names. SHOWN undoes the
   syntax (a text not in it is returned as it is; one name as stored, in a
   path of several each but the last with its '/' as '_'; the branch of names
   stored with a leading '/' shows as "/"; half of a surrogate pair as
   U+FFFD); ITEM applies it to a name the user gave; WRITTEN gives the path a
   copy out of the archive writes the item at, as upstream's extraction writes
   it (a '/' inside a name as '_', "." and ".." parts dropped, half of a
   surrogate pair as U+FFFD on macOS and on Linux as the escape characters of
   its three bytes, the text of the name written; a text not in the syntax is
   returned as it is), for a frontend that names a file it exported. Same
   return convention as zpf_archive_default_name. */
#define ZPF_ARCHIVE_NAME_SHOWN INT64_C(0)
#define ZPF_ARCHIVE_NAME_ITEM INT64_C(1)
#define ZPF_ARCHIVE_NAME_WRITTEN INT64_C(2)
int64_t zpf_archive_name(const char *text, int64_t direction, char *out, int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
