#ifndef ZPFM_COMPRESSION_PROGRESS_H
#define ZPFM_COMPRESSION_PROGRESS_H
#include "zpfm_archive.h"
#include "../progress/zpfm_progress.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal, statically linked compression progress. Unknown counters are -1.
 * Input/output are the encoder's ratio counters (excluding container headers),
 * distinct from IProgress completed bytes. Snapshots are borrowed synchronously;
 * callbacks must copy data and return nonzero to request cooperative cancellation.
 * Existing entry points and the frozen public ABI are unchanged. */
typedef struct ZpfArchiveProgress {
  int64_t total, completed, files, files_total, input, output;
} ZpfArchiveProgress;
typedef int64_t (*ZpfArchiveProgressFn)(void *user, const ZpfArchiveProgress *snapshot);
int64_t zpf_archive_run_advanced_progress(const char *source, const char *destination,
    const char *const *items, int64_t count, const ZpfArchiveOptions *options,
    const ZpfArchivePolicy *policy, int64_t mode, const char *sizes,
    const ZpfArchiveAdvanced *advanced, const ZpfmUpdateCallbacks *callbacks,
    void *progress_user, ZpfArchiveProgressFn progress);
/* Installs fn for the operations run on the calling thread that take no
   observer of their own (extraction, copies out of and into an archive,
   delete in one, a nested archive's update), as upstream's window takes their
   sizes (SetRatioInfo): input is the unpacked size, output the packed size,
   so the ratio is packed/unpacked as for Add. NULL removes it. Snapshots are
   borrowed as above. */
void zpf_archive_progress_install(ZpfArchiveProgressFn fn, void *user);
/* Override only displayed encoder sizes/ratio after a regular update. Progress,
 * speed and time estimates continue to use IProgress's completed-byte counter. */
int zpf_progress_compression_set(zpf_progress *model, int64_t input, int64_t output);
#ifdef __cplusplus
}
#endif
#endif
