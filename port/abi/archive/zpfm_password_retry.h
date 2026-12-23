#ifndef ZPFM_PASSWORD_RETRY_H
#define ZPFM_PASSWORD_RETRY_H
#include "../zpfm.h"
#include "../zpfm_settings.h"
#ifdef __cplusplus
extern "C" {
#endif
/* What becomes of a password that fails, shared by the frontends and the
   core's own operations. As upstream, one the user enters is asked for once,
   and its failure is reported. One an open archive remembered, when it fails
   for another item, is asked about once, and the operation runs again with the
   answer (DIVERGENCES.md). The core's operations (extraction, Test, hashes,
   copies, updates and nested opens) do this themselves; a frontend runs an
   open through zpf_password_run. */
#define ZPF_PASSWORD_RETRY_ABI_VERSION INT64_C(3)
int64_t zpf_password_retry_abi_version(void);
/* What a frontend's password question (ZpfmReadCallbacks.password) returns
   when the user declines it: its Cancel. ZPFM_ERR_ABORTED instead means the
   operation was cancelled, so nothing was asked (zpf_progress_clock_ask).
   Both stop the engine's attempt. */
#define ZPF_PASSWORD_DECLINED INT64_C(1)
/* The kind of the password question the engine asks on the calling thread,
   for a frontend's question (ZpfmReadCallbacks.password) to read before it
   asks, as upstream's callbacks differ: READ while an archive is opened or
   read (opening, extraction, Test, hashes, a copy out of an archive, opening
   an item: COpenArchiveCallback, CExtractCallbackImp), UPDATE while one is
   changed (Add's open of the archive it adds to, a change made in an archive's
   view, a copy into one: CUpdateCallbackGUI, CUpdateCallback100Imp). A copy
   between two archives asks each with its own kind. READ outside an engine
   question. */
#define ZPF_PASSWORD_QUESTION_READ INT64_C(0)
#define ZPF_PASSWORD_QUESTION_UPDATE INT64_C(1)
int64_t zpf_password_question_kind(void);
/* The question's "Show password" (upstream's PasswordDialog), as upstream
   starts and keeps it: a READ question starts from Extraction/ShowPassword,
   which the Extract dialog shares (Read_ShowPassword; off when absent or
   unreadable), and its OK saves a change there (Save_ShowPassword); an UPDATE
   question starts off and saves nothing (UpdateCallbackGUI2). show_load
   returns 1 or 0, or ZPFM_ERR_NO_MEM; show_save writes shown when the question
   reads and shown differs from was (what show_load gave), and returns ZPFM_OK
   or the store's reason, which upstream ignores. get and set are the store's
   (zpfm_settings_get and zpfm_settings_set, or a frontend's link to them). A
   Cancel saves nothing: call show_save after OK only. */
int64_t zpf_password_show_load(int64_t kind,
                               int64_t (*get)(const char *key, int64_t type, ZpfmSetting *out, char *text,
                                              int64_t capacity));
int64_t zpf_password_show_save(int64_t kind, int64_t was, int64_t shown,
                               int64_t (*set)(const char *key, int64_t type, const ZpfmSetting *value));
/* An open: runs it with callbacks (pass them to the engine) and returns its
   result. One that ran an operation which words its own passwords' failures
   (the core's nested opens, zpf_operation_read_enter) sets *final nonzero: its
   result is given as it is. */
typedef int64_t (*ZpfPasswordAttemptFn)(void *user, const ZpfmReadCallbacks *callbacks, int64_t *final);
/* Runs attempt once. The callbacks given to it pass progress on to
   callbacks->progress and questions on to callbacks->password, counting them.
   Returns its result; ZPFM_ERR_WRONG_PASSWORD when a password was answered and
   the open failed the way a wrong one makes it fail, the failures the
   navigation words as "Cannot open encrypted archive" (ZPFM_ERR_NO_FORMAT,
   ZPFM_ERR_DATA, ZPFM_ERR_CRC, ZPFM_ERR_WRONG_PASSWORD,
   ZPFM_ERR_UNEXPECTED_END, ZPFM_ERR_UNSUPPORTED_METHOD), which does not prove
   that the password was wrong; ZPFM_ERR_ABORTED when the question was declined
   or the operation cancelled; and a question's own failure (memory) as its
   reason. prompts (may be NULL) receives the number of questions asked. Runs
   on the calling thread; callbacks must stay valid until it returns. */
int64_t zpf_password_run(const ZpfmReadCallbacks *callbacks, ZpfPasswordAttemptFn attempt, void *user,
                         int64_t *prompts);
#ifdef __cplusplus
}
#endif
#endif
