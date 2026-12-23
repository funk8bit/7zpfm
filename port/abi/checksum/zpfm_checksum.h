#ifndef ZPFM_CHECKSUM_H
#define ZPFM_CHECKSUM_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Statically linked internal flat-C seam; frozen dynamic ABI version 2 is unchanged. */
#define ZPF_CHECKSUM_ABI_VERSION INT64_C(2)
int64_t zpf_checksum_abi_version(void);
/* Immediate child names only, a name given twice refused, and synchronous
 * borrowed read callbacks, as Test's (zpfm.h, ZpfmReportFn). SHA-256 output is
 * an absolute filename directly in the source filesystem directory. The file is
 * written as upstream's "SHA-256 -> name.sha256" writes it, by its update of a
 * "hash" archive: relative UTF-8 names in upstream's name order. merge=1 (v2):
 * an existing checksum file keeps its lines, in its own style, and each
 * selected file's line is refreshed or added; a file that is not a checksum
 * file, or one upstream does not update (PGP-signed, cksum), is refused
 * (NO_FORMAT or NOT_SUPPORTED) and left as it was. merge=0: an existing file is
 * EXISTS (atomic no-clobber). No output may be selected. Failure/cancellation
 * before commit preserves the destination and removes staging. No cancellation
 * after commit. As upstream's update does, links are followed and the file is
 * still written past an input that cannot be found, listed or opened (or a FIFO
 * or device), which is reported; the result is then COMPLETED_WITH_OMISSIONS.
 * Such an input is left out of the file, where upstream writes the digest of
 * empty data for it (docs/upstream-fixes.md). A read failure after a file has
 * been opened stops it, as upstream's does, and nothing is written. Nothing is
 * reported for the results: upstream shows none for this. A selected input that
 * would be the checksum file, and a folder of its name, are named with the
 * reason. */
int64_t zpf_checksum_generate(const char *source, const char *const *items,
    int64_t count, const char *output, int64_t merge,
    const ZpfmReadCallbacks *callbacks, void *user, ZpfmReportFn report);
/* Tests selected checksum files, resolving records relative to each manifest.
 * Non-checksum archives are refused, never reported as checksum successes.
 * Like any Test, it goes on past a mismatched or unreadable listed file and a
 * file that is not a checksum file; the result is the first failure. */
int64_t zpf_checksum_test(const char *source, const char *const *items,
    int64_t count, const ZpfmReadCallbacks *callbacks, void *user,
    ZpfmReportFn report);
/* Report operations accept snapshot-relative nested selections and prune
   parent/child overlap. Hashing archive selections reads members as streams,
   writing nothing; a folder chosen in Flat View is hashed with its contents.
   Manifest generation remains filesystem-only, directly in the source folder.
   Hashing, testing and manifest generation take update callbacks: read
   provides progress/password/pause, and event reports each input left out
   (ZPFM_UPDATE_INPUT_SKIPPED) and each failure (ZPFM_UPDATE_ERROR, or
   ZPFM_UPDATE_ENCRYPTED_ERROR for an item of an encrypted archive) with its
   path; see ZpfmReportFn (zpfm.h) for the results. Testing archives in a
   folder lists an archive's open errors and warnings, and a file that does
   not open as an archive, with ZPFM_UPDATE_MESSAGE in upstream's words; such
   an archive is still tested but is not reported as Ok. */
int64_t zpf_verify_text(const char *, const char *const *, int64_t, const char *,
    const ZpfmUpdateCallbacks *, void *, ZpfmReportFn, ZpfTextLookup, void *);
int64_t zpf_checksum_test_text(const char *, const char *const *, int64_t,
    const ZpfmUpdateCallbacks *, void *, ZpfmReportFn, ZpfTextLookup, void *);
int64_t zpf_checksum_generate_text(const char *, const char *const *, int64_t,
    const char *, int64_t, const ZpfmUpdateCallbacks *, void *, ZpfmReportFn, ZpfTextLookup, void *);
/* Direct-selection variants: immediate child names only, in the order given,
   a name given twice refused; translation must not imply Flat mode. */
int64_t zpf_checksum_test_direct_text(const char *, const char *const *, int64_t,
    const ZpfmUpdateCallbacks *, void *, ZpfmReportFn, ZpfTextLookup, void *);
int64_t zpf_checksum_generate_direct_text(const char *, const char *const *, int64_t,
    const char *, int64_t, const ZpfmUpdateCallbacks *, void *, ZpfmReportFn, ZpfTextLookup, void *);
#ifdef __cplusplus
}
#endif
#endif
