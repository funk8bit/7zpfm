#ifndef ZPFM_MEMORY_H
#define ZPFM_MEMORY_H
#include <stdint.h>
#include "../text/zpfm_text.h"
/* Additive internal result for extraction/transfer/Test/hash operations.
 * Extraction/MemLimit is an unsigned GiB setting; 0/UINT32_MAX/absent use
 * the handler default. Enforced at RAR5/RAR7 dictionary requests (>1 GiB).
 * Other codecs, archive opening, updates and total process RAM are not capped.
 * No allocation consent is inferred from a cancellation or missing callback. */
#define ZPF_EXTRACT_ERR_MEMORY_LIMIT INT64_C(-1001)
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_MEMORY_ABI_VERSION INT64_C(1)
int64_t zpf_memory_abi_version(void);
/* A decoder that needs more memory than the limit asks, as upstream's file
 * manager asks with its "Memory usage request" dialog. The engine calls the
 * request function installed on the operation's thread with the required size
 * and the limit in GiB (rounded up), the computer's RAM in GiB (0 when
 * unknown), the archive when several are processed and the file the engine
 * names ("" otherwise, as upstream's multi-archive mode and path) and whether
 * this is Test. Answer ALLOW to go on, or SKIP to leave this archive out: it
 * is reported (ZPF_EXTRACT_ERR_MEMORY_LIMIT) and a batch goes on. With either,
 * save=1 stores limit_gb (0 to 2^30; 0 is the handler's own limit) as
 * Extraction/MemLimit for later operations, as upstream saves it. A nonzero
 * return cancels the operation. Without a request function the archive is
 * refused as a SKIP. A refusal no longer stops the archives after it. */
#define ZPF_MEMORY_ALLOW INT64_C(0)
#define ZPF_MEMORY_SKIP INT64_C(1)
typedef struct ZpfMemoryRequest {
  int64_t struct_size;
  int64_t required_gb;
  int64_t limit_gb;
  int64_t ram_gb;
  const char *archive;
  const char *item;
  int64_t test;
} ZpfMemoryRequest;
typedef struct ZpfMemoryAnswer {
  int64_t struct_size;
  int64_t action;
  int64_t limit_gb;
  int64_t save;
} ZpfMemoryAnswer;
typedef int64_t (*ZpfMemoryRequestFn)(void *user, const ZpfMemoryRequest *request, ZpfMemoryAnswer *answer);
/* The limit field of the request's dialog, as upstream's: its arrows step
 * from 1 to most (64 when the RAM is unknown, else the RAM less 1 GiB, at most
 * 16384), and it starts at the required size, whatever the range; fits is 1
 * when allowing is offered first (the RAM is unknown or larger than the
 * required size), else skipping is. */
int64_t zpf_memory_request_limits(const ZpfMemoryRequest *request, int64_t *most, int64_t *initial,
                                  int64_t *fits);
/* The request's dialog and its answer, for every frontend, as upstream's
 * CMemDialog (MemDialog.cpp) and the file manager's request
 * (ExtractCallback.cpp RequestMemoryUse) give them. kept is the operation's,
 * zeroed before its first request: an answer it repeats for the rest of it.
 * Before the dialog, choice NULL: ZPFM_OK when kept holds an answer, *answer
 * then that answer, not saved again, and nothing is asked; otherwise
 * ZPF_MEMORY_ASK, with the dialog's controls in *dialog (may be NULL): the
 * limit field's arrows step from least (1) to most and it starts at initial
 * (zpf_memory_request_limits), a value typed is taken from 0 to typed
 * (2^30, zpf_memory_limit_parse); Allow is chosen first when fits is 1, else
 * Skip; "Repeat selected action for current operation" is shown when remember
 * is 1 (the request names an archive or an item). The field is enabled while
 * "Change allowed limit for next operations" is checked. Once Continue is
 * pressed, with choice: ZPFM_OK with *answer, the action chosen and, with
 * save, the limit typed (else the request's), and *kept that answer, not
 * saved again, when Repeat was shown and checked. A limit
 * zpf_memory_limit_parse refuses is ZPFM_ERR_INVALID_ARG, which the dialog
 * shows in its words (zpf_result_text) and stays open, nothing changed.
 * Cancel answers nothing: the request function returns nonzero. */
#define ZPF_MEMORY_ASK INT64_C(1)
typedef struct ZpfMemoryDialog {
  int64_t struct_size;
  int64_t least, most, typed, initial, fits, remember;
} ZpfMemoryDialog;
typedef struct ZpfMemoryChoice {
  int64_t struct_size;
  int64_t skip, save, remember;
  const char *limit;
} ZpfMemoryChoice;
int64_t zpf_memory_request_answer(const ZpfMemoryRequest *request, const ZpfMemoryChoice *choice,
                                  ZpfMemoryDialog *dialog, ZpfMemoryAnswer *kept, ZpfMemoryAnswer *answer);
/* The limit field's text as upstream's Continue reads it: a whole number of
 * GiB from 0 (the handler's own limit) to 2^30, digits only, into *gb.
 * Anything else is ZPFM_ERR_INVALID_ARG, which the dialog shows in its words
 * (zpf_result_text) and stays open. */
int64_t zpf_memory_limit_parse(const char *text, int64_t *gb);
/* Installs fn for operations run on the calling thread; NULL removes it. */
void zpf_memory_request_install(ZpfMemoryRequestFn fn, void *user);
/* Upstream's "Memory usage request" (MemDialog.cpp): its explanation of a
   request, and the unit beside the limit field ("GB", with the RAM when it
   is known). */
int64_t zpf_memory_request_text(const ZpfMemoryRequest *, ZpfTextLookup, void *, char *, int64_t);
int64_t zpf_memory_request_unit_text(const ZpfMemoryRequest *, ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
