/* General process-wide settings. UTF-8 keys relative to Software/7-Zip, with
 * '/' separators. Empty value names are rejected. Get never writes defaults.
 * All writes/deletes commit atomically; errors preserve the previous snapshot.
 * No implicit flush at process exit. Concurrent processes: last writer wins.
 * Text and blobs are copied into a buffer the caller supplies (ZPFM_TEXT_RESULT,
 * zpfm.h): text needs its length plus the NUL, a blob exactly its size. On a
 * positive result (the capacity required) out is untouched.
 */
#ifndef ZPFM_SETTINGS_H
#define ZPFM_SETTINGS_H
#include "zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPFM_SETTING_I64 INT64_C(1)
#define ZPFM_SETTING_U32 INT64_C(2)
#define ZPFM_SETTING_BOOL INT64_C(3)
#define ZPFM_SETTING_STRING INT64_C(4)
#define ZPFM_SETTING_BLOB INT64_C(5)
/* All storage is per-user. LOCAL means machine-dependent user state, NOT HKLM.
 * SHARED means portable preferences, NOT automatic sync or sharing with 7-Zip.
 * Unknown keys are LOCAL. ALL includes unknown keys. No system registry access.
 * Reset deletes values atomically; consumers supply defaults on next load.
 * Close other instances first; live models/drafts are not modified by reset.
 * As upstream keeps each registry value it can read, a line of the store that
 * cannot be read is left out and the rest is used; the next write drops it.
 * A store that cannot be read at all, or is of another version, is refused,
 * not overwritten. zpf_settings_store_warning_text (text/zpfm_text.h) says so. */
#define ZPFM_SETTINGS_LOCAL INT64_C(1)
#define ZPFM_SETTINGS_SHARED INT64_C(2)
#define ZPFM_SETTINGS_ALL INT64_C(3)
ZPFM_API int64_t zpfm_settings_scope(const char *key, int64_t *scope);
ZPFM_API int64_t zpfm_settings_reset(int64_t scope);
/* Lists use registry-compatible UTF-16LE blobs; list helpers expose UTF-8. */
typedef struct ZpfmSetting {
  int64_t number;
  const char *text;
  const unsigned char *bytes;
  int64_t size;
} ZpfmSetting;
/* NOT_FOUND = absent (including bool); DATA = malformed, never false/default.
 * A store that cannot be read gives its reason (ACCESS, TOO_MANY_FILES,
 * NO_MEM, READ, ...; DATA for another version's), for writes too; a write that
 * fails gives its own (ACCESS, NO_SPACE, TOO_LARGE, ...). A store that could
 * not be read is read again at the next call.
 * Numeric bool accepts any DWORD nonzero as true. out untouched on error.
 * STRING and BLOB land in text; numeric types ignore it. */
ZPFM_API int64_t zpfm_settings_get(const char *key, int64_t type, ZpfmSetting *out,
    char *text, int64_t capacity);
/* A NULL value removes the value (as zpfm_settings_delete, not recursive); a
 * value that is absent stays absent and nothing is written. */
ZPFM_API int64_t zpfm_settings_set(const char *key, int64_t type, const ZpfmSetting *value);
/* recursive=0 removes a value; recursive=1 removes the entire key subtree.
 * Empty key is allowed only for enumeration, not deletion. */
ZPFM_API int64_t zpfm_settings_delete(const char *key, int64_t recursive);
/* Immediate value names, stored spelling, sorted byte order. NOT_FOUND at end.
 * The name is copied into text (ZPFM_TEXT_RESULT). */
ZPFM_API int64_t zpfm_settings_name(const char *key, int64_t index, char *text, int64_t capacity);
ZPFM_API int64_t zpfm_settings_list_set(const char *key, const char *const *items, int64_t count);
/* The item is copied into text (ZPFM_TEXT_RESULT); count is set even when index is
 * past the end (NOT_FOUND). */
ZPFM_API int64_t zpfm_settings_list_get(const char *key, int64_t index, char *text, int64_t capacity,
    int64_t *count);
#ifdef __cplusplus
}
#endif
#endif
