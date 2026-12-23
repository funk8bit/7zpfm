#ifndef ZPFM_LARGE_PAGES_H
#define ZPFM_LARGE_PAGES_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Process counters, coherent snapshot. page_size reports kernel hugetlb page
 * size, NOT available capacity or permission. Only successes proves use.
 * THP is never counted. abi_version=1, caps bit 0 = explicit hugetlb attempts
 * with ordinary-page fallback (not usable pool capacity). No provisioning. */
typedef struct ZpfmLargePagesStats {
  int64_t abi_version, caps, page_size, attempts, successes, releases, fallbacks, last_errno;
} ZpfmLargePagesStats;
ZPFM_API int64_t zpfm_large_pages_stats(ZpfmLargePagesStats *out);
#ifdef __cplusplus
}
#endif
#endif
