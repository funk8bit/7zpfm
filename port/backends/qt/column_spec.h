/* column_spec.h — declarative 7zFM-compatible default columns.
 *
 * Legacy reference profiles and persistent column identities live here. Production
 * tables are enumerated by folder_model through the internal metadata interface.
 */
#ifndef ZPF_COLUMN_SPEC_H
#define ZPF_COLUMN_SPEC_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ZPF_COL_FLAG_ABSENT 0x01  /* reference column has no v0 seam property */
#define ZPF_COL_FLAG_LITERAL 0x04 /* provider-specific caption, never translated */
#define ZPF_COL_FLAG_UNSORTABLE 0x08
#define ZPF_COLUMN_METADATA_SORT_BASE INT64_C(1099511627776)
#define ZPF_COL_FLAG_NAME 0x02 /* Name gets the upstream 160 logical-pixel default */

typedef struct ZpfColumn {
  const char *title;    /* exact UTF-8 header caption */
  const char *key;      /* projection key; empty when absent */
  int64_t prop;         /* ZPFM_ITEM_PROP_*, or -1 when absent */
  const char *gap;      /* stable non-empty identity when absent; NULL when live */
  int width;            /* first-run logical width */
  int flags;            /* ZPF_COL_FLAG_* */
  int64_t metadata = 0; /* internal property ID; zero for injected public ABI */
  int64_t state_id = 0; /* persisted identity, independent of sort/property ID */
} ZpfColumn;

typedef struct ZpfColumnTable {
  const char *profile; /* fs, 7z-root, 7z-inside, tar-root, or archive-generic */
  const ZpfColumn *cols;
  int count;
  const char *gaps; /* | separated <gap>:not-in-abi entries; empty when none */
} ZpfColumnTable;

/* Historical injectable-public-ABI profiles only. Production uses retained metadata
 * enumeration, not this suffix selector. The profiles preserve existing ABI goldens. */
const ZpfColumnTable *zpf_columns_for_folder(int64_t provider, const char *canonical_path);

/* Provider-only compatibility helper: FS is exact; archive providers deliberately
 * return the honest generic profile because provider alone cannot identify a handler. */
const ZpfColumnTable *zpf_columns_for_provider(int64_t provider);

const ZpfColumnTable *zpf_column_catalog(const ZpfColumnTable *defaults);
int64_t zpf_column_public_property(int64_t metadata);
int64_t zpf_column_metadata_state(int64_t metadata, int filesystem);
int64_t zpf_column_id(const ZpfColumn *column);
int zpf_column_width(const ZpfColumn *col);
const char *zpf_column_gap_reason(int reason);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* ZPF_COLUMN_SPEC_H */
