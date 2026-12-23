#ifndef ZPFM_COMPRESS_ADVANCED_H
#define ZPFM_COMPRESS_ADVANCED_H
#include "zpfm_compress.h"
#include "zpfm_archive.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Selection-aware format list, like official Add GUI. Pass 1 only for exactly
 * one regular file, 0 otherwise, before restoring saved preferences. Hidden
 * stream choices cannot be selected by index. A now-hidden format resets to
 * 7z defaults. Standalone v1 models initially retain the full list. Returns
 * 0, -1 (ZPFM_ERR_INVALID_ARG) for an invalid call, or ZPFM_ERR_NO_MEM (-2),
 * the model as it was. */
int zpf_compress_set_single_file(zpf_compress *model, int64_t single_file);
/* Whether the items (names in directory) are one file as upstream's UpdateGUI
 * tells it, for zpf_compress_set_single_file: one item that is not a folder,
 * a link taken as itself, at any path length. 1 or 0 (an item that has gone
 * is not one file); an item that cannot be examined gives its reason, as a
 * negative result. ZPFM_ERR_INVALID_ARG for a missing argument. */
int64_t zpf_compress_single_input(const char *directory, const char *const *names, int64_t count);
/* Additive statically linked presentation extension; frozen dynamic ABI version 2
 * stays unchanged.
 * The Parameters text as upstream's dialog passes it (UpdateGUI.cpp): words
 * separated by spaces, a leading "-m" taken off, each split at its first '='
 * into a name and a value (empty without '='), passed whatever they name, in
 * their order; the engine refuses what it does not take. Only text over 4096
 * bytes is refused, before anything is emitted. NULL sink validates only.
 * Names/text are UTF-8 borrowed during sink; text NULL means unsigned number
 * (a word's value is always text, possibly empty: upstream's empty value).
 * Diagnostic is caller-owned, NUL terminated when capacity > 0. Returns 0
 * success, -1 invalid, -2 sink refused. */
typedef int (*zpf_compress_parameter_fn)(void *user, const char *name,
    int64_t number, const char *text);
int zpf_compress_parameters(const zpf_compress *model, const char *parameters,
    zpf_compress_parameter_fn sink_fn, void *user, char *diagnostic, int64_t capacity);
/* The Options dialog's controls that can be chosen for a format, its method
   (tar's "GNU" or "POSIX") and the time precision chosen (0 default, 1..4 as
   ZpfArchiveAdvanced numbers them), as upstream's dialog allows them and as
   zpf_archive_run_advanced accepts them. */
#define ZPF_ADVANCED_SYMLINKS INT64_C(1)        /* Store symbolic links: tar, wim */
#define ZPF_ADVANCED_HARDLINKS INT64_C(2)       /* Store hard links: tar, wim */
#define ZPF_ADVANCED_MTIME INT64_C(4)           /* 7z, zip, tar, wim, gzip */
#define ZPF_ADVANCED_ATIME INT64_C(8)           /* 7z, wim; zip at precision 0 or 1; POSIX tar */
#define ZPF_ADVANCED_CTIME INT64_C(16)          /* 7z, wim; zip at precision 0 or 1 */
#define ZPF_ADVANCED_PRECISION INT64_C(32)      /* 7z, zip, tar, wim, gzip */
#define ZPF_ADVANCED_PRESERVE_ATIME INT64_C(64) /* Linux (O_NOATIME) */
int64_t zpf_archive_advanced_caps(const char *format, const char *method, int64_t precision);
/* The precisions offered, bit (1 << precision); 0 (default) always: 7z and
   wim Windows; zip Windows, Unix and DOS; tar Windows, Unix and Linux; gzip
   Unix (upstream's handler flags). */
int64_t zpf_archive_advanced_precisions(const char *format, const char *method);
/* The Options dialog (upstream's COptionsDialog) on the model. Its choices as
   the model keeps them: the links and the access time for every format
   (upstream's Compression/SymLinks, HardLinks and PreserveATime), and for the
   format chosen its time precision and times (Compression/Options/<format>/
   TimePrec, MTime, CTime, ATime and SetArcMTime), each format's kept while
   another is chosen; zpf_compress_save writes them, a time or link only when
   set or on (no value otherwise), and zpf_compress_load reads them, as
   upstream's CInfo. precision is upstream's number (0 100 ns Windows, 1 1 s
   Unix, 2 2 s DOS, 3 1 ns Linux), -1 the format's own; each time is a set box
   and its value, the format's default unless set (a modification time stored
   for the formats that store one). Every other member is 0 or 1. */
typedef struct ZpfCompressOptions {
  int64_t struct_size;
  int64_t sym_links, hard_links, preserve_atime;
  int64_t precision_set, precision;
  int64_t mtime_set, mtime, ctime_set, ctime, atime_set, atime, latest_set, latest;
} ZpfCompressOptions;
/* The choices the dialog opens with. out->struct_size must be set. 0, or -1. */
int zpf_compress_options(const zpf_compress *model, ZpfCompressOptions *out);
/* OK of the Options dialog: the model keeps the choices, a precision only
   when set and not the format's own (GetPrecSpec), each time as its boxes are,
   shown or not. 0, or -1 (invalid). */
int zpf_compress_set_options(zpf_compress *model, const ZpfCompressOptions *options);
/* The dialog's controls, bit (1 << control) of a view's masks. */
enum {
  ZPF_OPT_SYM_LINKS, ZPF_OPT_HARD_LINKS, ZPF_OPT_ALT_STREAMS, ZPF_OPT_SECURITY,
  ZPF_OPT_PRECISION_SET, ZPF_OPT_PRECISION,
  ZPF_OPT_MTIME_SET, ZPF_OPT_MTIME, ZPF_OPT_CTIME_SET, ZPF_OPT_CTIME,
  ZPF_OPT_ATIME_SET, ZPF_OPT_ATIME, ZPF_OPT_LATEST_SET, ZPF_OPT_LATEST,
  ZPF_OPT_PRESERVE_ATIME, ZPF_OPT_COUNT
};
/* A click in the dialog on the choices being edited, as upstream's dialog
   takes it: a set box cleared puts its value back to the format's default,
   the precision's set box cleared the precision to the format's own. value is
   0 or 1, for ZPF_OPT_PRECISION a precision the view lists. 0, or -1. */
int zpf_compress_options_edit(const zpf_compress *model, ZpfCompressOptions *edited, int control,
    int64_t value);
/* What the dialog shows for the choices being edited, as upstream's SetPrec
   and SetTimeMAC show them: for each control (1 << control) whether it is
   shown, enabled and checked; the links where the format stores them,
   alternate streams and security where upstream shows them (wim, never
   enabled: not available); the precisions listed in upstream's order and the
   one shown (the chosen one, else the format's own); each time where the
   format, its method and the precision shown allow it, its value enabled only
   when set, a modification time of a format that is not single-file fixed
   unless set. out->struct_size must be set. 0, or -1. */
typedef struct ZpfCompressOptionsView {
  int64_t struct_size;
  int64_t shown, enabled, checked;
  int64_t precision_count, precisions[4], precision_selected;
} ZpfCompressOptionsView;
int zpf_compress_options_view(const zpf_compress *model, const ZpfCompressOptions *edited,
    ZpfCompressOptionsView *out);
/* The summary beside the Add dialog's Options button, as upstream's
   ShowOptionsString: tp<N> for a precision chosen, tm, tc, ta and -stl for a
   time set (with a '-' when not stored), SL and HL where the format stores
   links and they are on. Returns the bytes with the NUL (ZPFM_TEXT_RESULT),
   ZPFM_ERR_INVALID_ARG or ZPFM_ERR_NO_MEM. */
int64_t zpf_compress_options_text(const zpf_compress *model, char *out, int64_t capacity);
/* What Add passes for the model's choices, as upstream's UpdateGUI: fills
   advanced's hard_links (where the format stores links), preserve_atime
   (where the system can), latest_archive_time, mtime, ctime and atime (0 not
   set, 1 stored, 2 omitted; only where the format allows), and time_precision;
   leaves the rest. store_links: whether links are stored as links (tar and
   wim, when on); otherwise they are followed. advanced's abi_version and
   struct_size must be set. 0, or -1. */
int zpf_compress_advanced(const zpf_compress *model, ZpfArchiveAdvanced *advanced, int64_t *store_links);
int zpf_compress_parameters_text(const zpf_compress *, const char *,
    zpf_compress_parameter_fn, void *, char *, int64_t, ZpfTextLookup, void *);
/* The engine properties the Add dialog's choices give, as both frontends sent
   them and as upstream's SetOutProperties: x (the level), the method ("0" for
   7z, "m" otherwise) unless automatic, d or mem and fb or o when chosen, s for
   7z and xz when chosen, mt and memuse ("80%" or a size in bytes, "268435456b")
   when chosen, em for an encrypted ZIP, he ("on" or "off", Encrypt file
   names, with or without encrypt) where it applies (ZPF_C_HEADERS) once the
   model is loaded (zpf_compress_load, the dialog's; the quick commands'
   unloaded defaults send none, as upstream's quick Add sends no
   properties), then the Parameters text's (the model's own). sink
   gets each as zpf_compress_parameters_text gives them. encrypt is whether a
   password is given. Returns as zpf_compress_parameters_text. */
int zpf_compress_properties_text(const zpf_compress *, int64_t encrypt, zpf_compress_parameter_fn, void *,
    char *, int64_t, ZpfTextLookup, void *);
/* The Options dialog's line above the times, as upstream's SetPrec writes
   it: "Type: 7z", with tar's method ("Type: tar:POSIX"), "Type" in the lookup's
   words. Buffer convention as zpfm_text.h. */
int64_t zpf_compress_options_info_text(const zpf_compress *, ZpfTextLookup, void *, char *, int64_t);
/* A time precision's entry in the Options dialog (upstream's number, 0 to 3),
   as upstream's AddPrec writes it: "100 ns : Windows", "1 sec : Unix",
   "2 sec : DOS", "1 ns : Linux", the units in the lookup's words. Buffer
   convention as zpfm_text.h. */
int64_t zpf_compress_precision_text(int64_t precision, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
