#ifndef ZPFM_FLAT_H
#define ZPFM_FLAT_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_FLAT_ABI_VERSION INT64_C(1)
int64_t zpf_flat_abi_version(void);
/* Internal static seam. Produces a fresh snapshot; failure/cancellation leaves
   the caller's previous snapshot untouched. Names are relative operation paths.
   Item indices are stable for the lifetime of the returned snapshot, not refresh. */
int64_t zpf_flat_open(ZpfmCtx *, const char *, int64_t enabled,
                     int64_t (*cancel)(void *), void *, ZpfmFolder **);
/* A copy or move of Flat View items between folders on disk; retain relative
   paths and collapse selected descendants. An archive, or a folder in one, at
   either end is ZPFM_ERR_INVALID_ARG (through its identity:
   zpf_operation_mutation_transfer). Deletion failure can leave both copies.
   Batch failure may leave earlier items completed; existing callback protocol applies.
   A move within one filesystem renames each item; another
   copies every item before deleting any source, and deletes none when
   anything was left out (see unreadable inputs in zpfm.h). */
int64_t zpf_flat_transfer(const char *, const char *, const char *const *, int64_t,
                          int64_t, const ZpfmUpdateCallbacks *);
#ifdef __cplusplus
}
#endif
#endif
