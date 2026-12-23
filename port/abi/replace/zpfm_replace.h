#ifndef ZPFM_REPLACE_H
#define ZPFM_REPLACE_H
#include <stdint.h>
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal, statically linked presentation ABI. One handle per operation/dialog
   instance, never global settings. No file I/O. Not thread safe on one handle.
   Invalid calls return -1 and leave state/output unchanged. Allocation failure -2.
   All input strings are copied; borrowed text lasts until next begin/close.
   modified is a caller-formatted date/time (zpf_replace_time; NULL = unknown); size -1 = unknown. */
enum { ZPF_REPLACE_ABI_VERSION=1, ZPF_R_CAP_ALL=1 };
enum { ZPF_R_YES, ZPF_R_YES_ALL, ZPF_R_AUTO_RENAME, ZPF_R_NO, ZPF_R_NO_ALL, ZPF_R_CANCEL, ZPF_R_ACTION_COUNT };
enum { ZPF_R_ASK, ZPF_R_REPLACE, ZPF_R_SKIP, ZPF_R_RENAME, ZPF_R_ABORT };
typedef struct zpf_replace zpf_replace;
typedef struct { const char *path; int64_t size; const char *modified; } zpf_replace_file;
typedef struct { int64_t abi_version, caps, default_action; } zpf_replace_info;
int zpf_replace_open(int64_t version, int64_t extra_buttons, int64_t default_no, zpf_replace **out);
void zpf_replace_close(zpf_replace *model);
int zpf_replace_info_get(const zpf_replace *model, zpf_replace_info *out);
/* begin starts the next conflict; returns ASK or a remembered decision through out.
   Cannot replace an unanswered conflict. Cancel is terminal until close. */
int zpf_replace_begin(zpf_replace *model, const zpf_replace_file *existing, const zpf_replace_file *incoming, int64_t *out);
int zpf_replace_choose(zpf_replace *model, int64_t action, int64_t *out);
int zpf_replace_decision(const zpf_replace *model, int64_t *out);
const char *zpf_replace_file_text(const zpf_replace *model, int64_t incoming);
const char *zpf_replace_title(void);
const char *zpf_replace_label(int64_t index);
const char *zpf_replace_button(int64_t action);
/* A replace question's time, as upstream's question shows a file's time
   (OverwriteDialog.cpp): to the second, "YYYY-MM-DD HH:MM:SS" in local time,
   or with utc nonzero (View > Time > UTC, as the panels show times,
   zpf_panel_options) in UTC with 'Z' after it. A time before 1601 or past
   FILETIME's range is ZPFM_ERR_INVALID_ARG. Buffer convention as zpfm_text.h. */
int64_t zpf_replace_time(int64_t seconds, int64_t utc, char *out, int64_t capacity);
/* The replace dialog's decision (ZPF_R_REPLACE, _SKIP, _RENAME; anything else
   stops) as a transfer's answer (ZPF_TRANSFER_*_ITEM in
   transfer/zpfm_transfer_ask.h, or ZPFM_ERR_ABORTED), or with extract nonzero
   as an extraction's collision choice (1 replace, 2 skip, 3 rename incoming,
   zpfm_extract_run.h; ZPFM_ERR_ABORTED). A negative decision is a question
   that could not be asked (zpf_replace_begin_text's failure, out of memory):
   it is returned as it is and ends the operation as that, never as Cancel. */
int64_t zpf_replace_answer(int64_t decision, int64_t extract);
int zpf_replace_begin_text(zpf_replace *, const zpf_replace_file *,
    const zpf_replace_file *, int64_t *, ZpfTextLookup, void *);
#ifdef __cplusplus
}
#endif
#endif
