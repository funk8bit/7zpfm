#ifndef ZPFM_COMPRESS_H
#define ZPFM_COMPRESS_H
#include <stdint.h>
#include "../zpfm_settings.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal statically linked presentation seam. UTF-8 strings are borrowed until
   the next successful mutation or close. Invalid calls leave state/output intact. */
enum { ZPF_COMPRESS_ABI_VERSION=1 };
enum { ZPF_C_FORMAT, ZPF_C_LEVEL, ZPF_C_METHOD, ZPF_C_DICT, ZPF_C_WORD,
  ZPF_C_SOLID, ZPF_C_THREADS, ZPF_C_MEM_LIMIT, ZPF_C_CIPHER, ZPF_C_FIELD_COUNT };
/* VOLUMES: Split to volumes can be chosen (every format, as upstream's
   dialog offers it), but not for Compress and email (ZPF_C_FLAG_EMAIL), as
   upstream's Update refuses volumes for a mailed archive: a field not
   offered is emptied and gives no volumes. The path mode can be chosen for
   every format, as upstream's dialog offers it; a format that stores no
   folders (gzip, bzip2, xz) keeps the file's name whatever it is.
   ENCRYPT: the format encrypts; one that does not takes no password, though
   its fields keep what was typed. REENTER: Reenter password is compared with
   the password (ZPF_COMPRESS_CHECK_PASSWORD_MISMATCH): the format encrypts
   and Show Password is off, as upstream's IsShowPasswordChecked. */
enum { ZPF_C_ENCRYPT=1, ZPF_C_HEADERS=2, ZPF_C_SFX=4,
       ZPF_C_MEMORY=16, ZPF_C_VOLUMES=64, ZPF_C_REENTER=128 };
typedef struct zpf_compress zpf_compress;
typedef struct {
  int64_t abi_version, caps;
  int64_t compress_bytes, decompress_bytes; /* -1 = unknown */
  int64_t limit_bytes, ram_bytes, threads, dictionary, word, solid;
  const char *compress_text, *decompress_text;
} zpf_compress_info;
/* cpus 0 takes this machine's CPU count and ram_bytes -1 its memory, as
   upstream's dialog reads them (the CPUs this process may run on). Returns
   0, -1 (ZPFM_ERR_INVALID_ARG) for an invalid call, or ZPFM_ERR_NO_MEM (-2)
   when memory runs out, *out unchanged. */
int zpf_compress_open(int64_t abi_version, int64_t cpus, int64_t ram_bytes,
                      zpf_compress **out);
/* The CPU count the model was opened with. */
int64_t zpf_compress_cpus(const zpf_compress *model);
/* The text beside the thread count, as upstream's: "/ N", the threads this
   process may run on, and " / M", the system's, when they are more. */
const char *zpf_compress_cpus_text(const zpf_compress *model);
void zpf_compress_close(zpf_compress *model);
int zpf_compress_info_get(const zpf_compress *model, zpf_compress_info *out);
int zpf_compress_field(const zpf_compress *model, int field,
                       int64_t *count, int64_t *selected, int64_t *enabled);
const char *zpf_compress_choice(const zpf_compress *model, int field, int64_t index);
/* After zpf_compress_load, choosing another format keeps the choices of the
   one left and restores the new one's, as upstream's dialog does
   (SaveOptionsInMem, then FormatChanged); before it, a format starts from its
   defaults. Choosing the format already selected is no change: the model
   keeps its choices and what it remembers, and a save writes them as they
   were. Returns 0, -1 (ZPFM_ERR_INVALID_ARG) for a choice the field lacks,
   or ZPFM_ERR_NO_MEM (-2), the model as it was. */
int zpf_compress_select(zpf_compress *model, int field, int64_t index);
/* The update modes the selected format offers, bit (1 << mode), as
   zpf_archive_update_modes: all four for every format, as upstream's dialog
   offers them. */
int64_t zpf_compress_update_modes(const zpf_compress *model);
/* The Parameters field, which the model keeps for each format once loaded.
   As zpf_compress_choice, the text belongs to the model: it is valid until the
   model's next set_text, select, set_single_file or load. */
enum { ZPF_C_TEXT_PARAMETERS };
const char *zpf_compress_text(const zpf_compress *model, int field);
int zpf_compress_set_text(zpf_compress *model, int field, const char *value);
/* Show Password and Encrypt file names, as upstream keeps them for every
   format. A format that cannot encrypt names keeps the choice for one that
   can (ZPF_C_HEADERS says whether it applies). EMAIL: the dialog is Compress
   and email's, which offers no volumes (ZPF_C_VOLUMES); it is not saved. */
enum { ZPF_C_FLAG_SHOW_PASSWORD, ZPF_C_FLAG_ENCRYPT_HEADERS, ZPF_C_FLAG_EMAIL };
int64_t zpf_compress_flag(const zpf_compress *model, int flag);
int zpf_compress_set_flag(zpf_compress *model, int flag, int64_t value);
/* The dialog's remembered choices, as upstream's NCompression::CInfo keeps
   them (ZipRegistry.cpp): Compression/Archiver (the format), ShowPassword and
   EncryptHeaders, and for each format Compression/Options/<format>/Level,
   Method, Dictionary, Order, BlockSize, NumThreads, MemUse64, EncryptionMethod
   and Options (the Parameters text), in upstream's values ((UInt32)-1 for
   automatic), and the Options dialog's choices (zpf_compress_options,
   zpfm_compress_advanced.h). The update mode and the path mode are not among
   them (upstream starts at Add). Load reads each value on its
   own: one that is absent, cannot be read or is not offered keeps its default.
   It then selects the saved format when the selection offers it, with its
   choices. Returns ZPFM_OK, or ZPFM_ERR_NO_MEM when a value could not be read
   for want of memory. Save writes the global values and those of the formats
   in the store or chosen since (upstream's m_RegistryInfo.Formats); it returns
   ZPFM_OK or the store's reason, which the frontends ignore as upstream
   ignores CInfo::Save, except ZPFM_ERR_NO_MEM, which ends 7zpfm at the
   fatal exit (core/os/fatal_exit.hpp). get and
   set are the store's (zpfm_settings_get, zpfm_settings_set or a frontend's
   link to them). */
typedef int64_t (*ZpfCompressSettingsGet)(const char *key, int64_t type, ZpfmSetting *out, char *text,
                                          int64_t capacity);
typedef int64_t (*ZpfCompressSettingsSet)(const char *key, int64_t type, const ZpfmSetting *value);
int64_t zpf_compress_load(zpf_compress *model, ZpfCompressSettingsGet get);
int64_t zpf_compress_save(const zpf_compress *model, ZpfCompressSettingsSet set);
/* The archive extension of a format: "gz" for gzip, "bz2" for bzip2, else the
   format's name; NULL for a format the model does not offer. */
const char *zpf_archive_extension(const char *format);
/* The format an archive path picked from the Add dialog's list (or chosen
   with Browse) selects, as upstream's ArcPath_WasChanged: *index is the first
   format the dialog offers (ZPF_C_FORMAT) that registers the path's
   extension (letter case aside), or -1 when the selected format registers
   it, the name has no extension or no format offered does. The frontend
   selects it as the user would, before showing the path's folder and name.
   Returns ZPFM_OK, ZPFM_ERR_INVALID_ARG or ZPFM_ERR_NO_MEM. */
int64_t zpf_compress_format_for_path(const zpf_compress *model, const char *path, int64_t *index);
/* Browse ("..."), as upstream's OnButtonSetArchive. Its save dialog's
   filters: one for each format offered (ZPF_C_FORMAT's order), then one of
   every format's archives, then all files (their words:
   zpf_compress_browse_filter_text, below). *count is how many, *initial
   the one the dialog opens with: the selected format's. Returns ZPFM_OK or
   ZPFM_ERR_INVALID_ARG. */
int64_t zpf_compress_browse_filters(const zpf_compress *model, int64_t *count, int64_t *initial);
/* The path chosen with Browse, with the filter chosen then, as upstream's: a
   format's filter adds that format's extension to a name that has none of its
   extensions (after a '.' unless the name ends with one). *format is the
   format to select (an index of ZPF_C_FORMAT; -1 for none): the filter's when
   it is not the selected one, else the one the path's extension names, as
   zpf_compress_format_for_path. The frontend selects it as the user would,
   then shows the path's folder and name. Returns the path's bytes with the NUL
   (ZPFM_TEXT_RESULT), ZPFM_ERR_INVALID_ARG, ZPFM_ERR_NOT_FOUND past the last
   filter, or ZPFM_ERR_NO_MEM. */
int64_t zpf_compress_browse_path(const zpf_compress *model, const char *path, int64_t filter, int64_t *format,
                                 char *out, int64_t capacity);
/* The fields an archive path picked from the history or chosen with Browse
   shows, once its format is selected (zpf_compress_format_for_path,
   zpf_compress_browse_path), as upstream's SetArcPathFields: part 0 the
   folder, through its last '/' with one '/' after it (the root's "/"), part
   1 the name after it; a path that is not absolute shows no folder ("") and
   the whole path as the name. Returns the part's bytes with the NUL
   (ZPFM_TEXT_RESULT); ZPFM_ERR_INVALID_ARG for a NULL path or another part. */
int64_t zpf_compress_path_parts(const char *path, int64_t part, char *out, int64_t capacity);
/* The archive name the dialog shows for the selected format, as upstream's
   SetArchiveName: name (as typed, or, when the dialog opens, the default name
   without an extension, as 7zFM's CreateArchiveName proposes it) with the
   format's extension. When previous (the format left; NULL when the dialog
   opens) is gzip, bzip2 or xz, or the selection is not one file, a trailing
   "." + previous's extension is taken off first.
   gzip, bzip2 and xz name the archive after original (the one file's name,
   "report.txt.gz"); other formats take one file's name without its last
   extension ("report.7z") and keep several items' name. original may be NULL.
   Returns the bytes needed with the NUL (ZPFM_TEXT_RESULT). */
int64_t zpf_compress_archive_name(const zpf_compress *model, const char *name, const char *previous,
                                  const char *original, char *out, int64_t capacity);

/* What OK checks, in upstream's order (CCompressDialog::OnOK), then 7zpfm's
   own refusals and questions (DIVERGENCES.md), for the dialog's fields. */
#define ZPF_COMPRESS_DIALOG INT64_C(0) /* Add to Archive */
#define ZPF_COMPRESS_EMAIL INT64_C(1)  /* Compress and email: no volumes, no update */
#define ZPF_COMPRESS_QUICK INT64_C(2)  /* Add to "name.7z" and the like: no dialog */
typedef struct ZpfCompressDraft {
  int64_t abi_version, struct_size;        /* ZPF_COMPRESS_ABI_VERSION, sizeof */
  const char *folder;                      /* the dialog's folder, absolute */
  const char *name;                        /* the archive name as typed; a quick
                                              command's file name, taken as is */
  const char *password, *reenter;          /* the fields' bytes; NULL is empty */
  int64_t password_length, reenter_length; /* may hold NUL, which is refused */
  const char *volumes;                     /* as typed; NULL is none */
  /* delete_sources is not read by the checks: upstream asks nothing. */
  int64_t update_mode, delete_sources;
  int64_t command;                         /* ZPF_COMPRESS_DIALOG, _EMAIL or _QUICK */
} ZpfCompressDraft;
/* The checks, in their order. */
enum {
  ZPF_COMPRESS_CHECK_PASSWORD_NUL,      /* refuse */
  ZPF_COMPRESS_CHECK_PASSWORD_ASCII,    /* refuse: ZIP, printable ASCII only */
  ZPF_COMPRESS_CHECK_PASSWORD_TOO_LONG, /* refuse: ZIP AES, at most 99 */
  ZPF_COMPRESS_CHECK_PASSWORD_MISMATCH, /* refuse, unless Show Password */
  ZPF_COMPRESS_CHECK_MEMORY,            /* refuse: the estimate is over the limit */
  ZPF_COMPRESS_CHECK_PATH,              /* refuse: "Incorrect archive path" */
  ZPF_COMPRESS_CHECK_VOLUMES,           /* refuse: "Incorrect volume size" */
  ZPF_COMPRESS_CHECK_SMALL_VOLUMES,     /* ask Yes, No or Cancel, Yes by default */
  ZPF_COMPRESS_CHECK_PARAMETERS,        /* refuse: Parameters over 4096 bytes */
  ZPF_COMPRESS_CHECK_SYNC,              /* ask, No by default: Synchronize removes entries */
  ZPF_COMPRESS_CHECK_COUNT
};
#define ZPF_COMPRESS_DONE INT64_C(0)
#define ZPF_COMPRESS_REFUSE INT64_C(1)
#define ZPF_COMPRESS_ASK INT64_C(2)
typedef struct ZpfCompressStep {
  int64_t kind;    /* ZPF_COMPRESS_DONE, _REFUSE or _ASK */
  int64_t check;   /* ZPF_COMPRESS_CHECK_*; after a Yes, continue from check + 1 */
  int64_t yes;     /* a question's default answer is Yes */
  int64_t cancel;  /* a question also offers Cancel, which answers as No */
} ZpfCompressStep;
/* The first check from from (0 to start) that refuses or asks. A refusal
   keeps the dialog open; a question answered anything but Yes does too, as
   upstream's small-volume question, and ends a quick command. An existing
   archive is updated unasked, as upstream's, but for Synchronize.
   zpf_compress_check_text gives the words. Returns ZPFM_OK,
   ZPFM_ERR_INVALID_ARG or ZPFM_ERR_NO_MEM. */
int64_t zpf_compress_check(const zpf_compress *model, const ZpfCompressDraft *draft, int64_t from,
                           ZpfCompressStep *step);
/* Buffer convention as zpfm_text.h. */
int64_t zpf_compress_choice_text(const zpf_compress *, int field, int64_t index,
    ZpfTextLookup, void *, char *, int64_t);
/* A filter of Browse's save dialog (zpf_compress_browse_filters): part 0 its
   label as upstream's ("7z (7z)", "Archive: (7z bz2 gz tar wim xz zip)" with
   the dialog's "&Archive:" in the lookup's words, "All Files (*.*)"), part 1 its
   patterns separated by spaces ("*.7z *.gz", "*" for every file). Returns
   ZPFM_ERR_NOT_FOUND past the last filter. Buffer convention as zpfm_text.h. */
int64_t zpf_compress_browse_filter_text(const zpf_compress *, int64_t filter, int64_t part, ZpfTextLookup,
    void *, char *, int64_t);
/* A check's words (zpf_compress_check): part 0 its title, 1 its message (a
   refusal's reason, or the question), for the same draft. Model and draft may
   both be NULL for ZPF_COMPRESS_CHECK_PATH, whose words name neither: a path
   refused before there is a draft (Browse, a mailed archive's name). Buffer
   convention as zpfm_text.h. */
int64_t zpf_compress_check_text(const zpf_compress *, const ZpfCompressDraft *, int64_t check, int64_t part,
    ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
