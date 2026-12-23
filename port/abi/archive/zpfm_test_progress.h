#ifndef ZPFM_TEST_PROGRESS_H
#define ZPFM_TEST_PROGRESS_H
#include "zpfm_compression_progress.h"
#include "zpfm_operation_read.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static extension; frozen ABI unchanged. Same validation, reports,
 * translation and retained-source guards as the text verification entry points.
 * Test snapshots normalize input=unpacked, output=packed, so the presentation
 * ratio is packed/unpacked just as for Add. Decoder counters exclude headers.
 * Unknown fields are -1; file count counts completed non-directory operations.
 * Each archive in a filesystem selection starts a fresh counter set, matching
 * the existing per-archive byte progress. Password retries start a fresh attempt.
 * Hash methods retain their existing progress; no packed bytes are fabricated.
 * Both take update callbacks, as the text hash entry points do; a
 * retained test reports the failures of its final password attempt only.
 * Observer is synchronous and borrowed; nonzero requests cancellation. */
int64_t zpf_verify_progress_text(const char *source, const char *const *items,
    int64_t count, const char *method, const ZpfmUpdateCallbacks *callbacks,
    void *user, ZpfmReportFn report, ZpfTextLookup lookup, void *text_user,
    void *progress_user, ZpfArchiveProgressFn progress);
int64_t zpf_operation_read_verify_progress_text(const ZpfOperationIdentity *,
    const char *const *items, int64_t count, const char *method,
    const ZpfmUpdateCallbacks *callbacks, void *user, ZpfmReportFn report,
    ZpfTextLookup lookup, void *text_user,
    void *progress_user, ZpfArchiveProgressFn progress);
#ifdef __cplusplus
}
#endif
#endif
