/* engine_link.h — zpf engine loader for every Linux frontend (the shared
 * Linux layer's frontend side; no toolkit). Qt uses it today.
 *
 * The seam is the flat-C ABI. Release builds call the engine linked into the
 * sole executable directly; standalone developer builds dlopen an injectable
 * engine for ABI conformance/refusal testing, and tests keep the link table as
 * their fault-injection seam. No upstream C++ type crosses this adapter.
 *
 * Negotiation order is fixed and observable (a refusal must be named, never
 * papered over):
 *   1. dlopen(RTLD_NOW | RTLD_LOCAL) of the engine path
 *   2. dlsym of the ZPF_ENGINE_EXPORT_COUNT core entries (ZPF_CORE_ENTRIES
 *      below), a subset of the exports port/abi/abi_exports.txt lists
 *   3. zpfm_abi_version() == ZPFM_ABI_VERSION (this header's value)
 *   4. zpfm_caps() ⊇ ZPF_REQUIRED_CAPS
 *   5. live round trip: zpfm_open -> zpfm_ctx_get_prop(ENGINE_VERSION) -> zpfm_close
 * The first failing stage names the refusal; later stages are not attempted.
 * Direct-call builds skip stages 1 and 2.
 */
#ifndef ZPF_ENGINE_LINK_H
#define ZPF_ENGINE_LINK_H

#include <stddef.h>
#include <stdint.h>

#include "zpfm.h"
#include "zpfm_layout.h"
#include "zpfm_settings.h"
#include "../../abi/text/zpfm_language.h"
#include "../../abi/text/zpfm_text.h"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/checksum/zpfm_checksum.h"
#include "../../abi/metadata/zpfm_metadata.h"
#include "../../abi/display/zpfm_selection_type.h"
#include "../../abi/transfer/zpfm_transfer_ask.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ZPF_ENGINE_EXPORT_COUNT 42

/* The minimum capability set this backend needs to show anything honest:
 * engine liveness, the format table, folder ops, the FS provider, the order
 * vector. A cleared bit is a user-visible refusal, not a silent degrade. */
#define ZPF_REQUIRED_CAPS                                                                                    \
  (ZPFM_CAP_ENGINE | ZPFM_CAP_FORMAT_PROPS | ZPFM_CAP_FOLDER_OPEN | ZPFM_CAP_FS_FOLDER | ZPFM_CAP_RESORT)

typedef enum ZpfLinkStatus {
  ZPF_LINK_OK = 0,
  ZPF_LINK_DLOPEN_FAILED = 1,
  ZPF_LINK_MISSING_EXPORT = 2,
  ZPF_LINK_ABI_MISMATCH = 3,
  ZPF_LINK_CAPS_MISSING = 4,
  ZPF_LINK_CALL_FAILED = 5
} ZpfLinkStatus;

/* Every engine entry a Linux frontend calls: X(link field, engine function,
 * capabilities that make the entry present). One list feeds the loader's slot
 * table, the link fields and the direct calls, so they cannot drift apart.
 *
 * Core entries: the exports every engine must have, resolved in this order
 * (stage 2); ZPF_ENGINE_EXPORT_COUNT counts them. */
#define ZPF_CORE_ENTRIES(X)                                                                                  \
  X(abi_version, zpfm_abi_version, ZPFM_CAP_ENGINE)                                                          \
  X(caps, zpfm_caps, ZPFM_CAP_ENGINE)                                                                        \
  X(strerror, zpfm_strerror, ZPFM_CAP_ENGINE)                                                                \
  X(open, zpfm_open, ZPFM_CAP_ENGINE)                                                                        \
  X(close, zpfm_close, ZPFM_CAP_ENGINE)                                                                      \
  X(last_message, zpfm_last_message, ZPFM_CAP_ENGINE)                                                        \
  X(ctx_get_prop, zpfm_ctx_get_prop, ZPFM_CAP_ENGINE)                                                        \
  X(format_count, zpfm_format_count, ZPFM_CAP_ENGINE)                                                        \
  X(format_get_prop, zpfm_format_get_prop, ZPFM_CAP_ENGINE)                                                  \
  X(folder_open, zpfm_folder_open, ZPFM_CAP_ENGINE)                                                          \
  X(folder_close, zpfm_folder_close, ZPFM_CAP_ENGINE)                                                        \
  X(folder_get_num_items, zpfm_folder_get_num_items, ZPFM_CAP_ENGINE)                                        \
  X(folder_get_prop, zpfm_folder_get_prop, ZPFM_CAP_ENGINE)                                                  \
  X(folder_get_item_prop, zpfm_folder_get_item_prop, ZPFM_CAP_ENGINE)                                        \
  X(folder_resort, zpfm_folder_resort, ZPFM_CAP_ENGINE)                                                      \
  X(folder_get_order, zpfm_folder_get_order, ZPFM_CAP_ENGINE)                                                \
  X(folder_sel_apply, zpfm_folder_sel_apply, ZPFM_CAP_ENGINE)                                                \
  X(folder_sel_mask, zpfm_folder_sel_mask, ZPFM_CAP_ENGINE)                                                  \
  X(folder_sel_focus, zpfm_folder_sel_focus, ZPFM_CAP_ENGINE)                                                \
  X(folder_sel_count, zpfm_folder_sel_count, ZPFM_CAP_ENGINE)                                                \
  X(folder_sel_contains, zpfm_folder_sel_contains, ZPFM_CAP_ENGINE)                                          \
  X(folder_sel_at, zpfm_folder_sel_at, ZPFM_CAP_ENGINE)                                                      \
  X(folder_columns_load, zpfm_folder_columns_load, ZPFM_CAP_ENGINE)                                          \
  X(folder_columns_save, zpfm_folder_columns_save, ZPFM_CAP_ENGINE)                                          \
  X(command_count, zpfm_command_count, ZPFM_CAP_ENGINE)                                                      \
  X(command_get, zpfm_command_get, ZPFM_CAP_ENGINE)                                                          \
  X(command_state, zpfm_command_state, ZPFM_CAP_ENGINE)                                                      \
  X(places_get, zpfm_places_get, ZPFM_CAP_ENGINE)                                                            \
  X(bookmark_set, zpfm_bookmark_set, ZPFM_CAP_ENGINE)                                                        \
  X(history_visit, zpfm_history_visit, ZPFM_CAP_ENGINE)                                                      \
  X(history_replace, zpfm_history_replace, ZPFM_CAP_ENGINE)                                                  \
  X(benchmark_open, zpfm_benchmark_open, ZPFM_CAP_ENGINE)                                                    \
  X(benchmark_close, zpfm_benchmark_close, ZPFM_CAP_ENGINE)                                                  \
  X(benchmark_info, zpfm_benchmark_info, ZPFM_CAP_ENGINE)                                                    \
  X(benchmark_memory, zpfm_benchmark_memory, ZPFM_CAP_ENGINE)                                                \
  X(benchmark_start, zpfm_benchmark_start, ZPFM_CAP_ENGINE)                                                  \
  X(benchmark_stop, zpfm_benchmark_stop, ZPFM_CAP_ENGINE)                                                    \
  X(benchmark_poll, zpfm_benchmark_poll, ZPFM_CAP_ENGINE)                                                    \
  X(properties_open, zpfm_properties_open, ZPFM_CAP_ENGINE)                                                  \
  X(properties_close, zpfm_properties_close, ZPFM_CAP_ENGINE)                                                \
  X(properties_count, zpfm_properties_count, ZPFM_CAP_ENGINE)                                                \
  X(properties_get, zpfm_properties_get, ZPFM_CAP_ENGINE)

/* Optional exports, resolved when the engine advertises their capability. */
#define ZPF_OPTIONAL_ENTRIES(X)                                                                              \
  X(settings_reset, zpfm_settings_reset, ZPFM_CAP_SETTINGS | ZPFM_CAP_SETTINGS_RESET)                        \
  X(settings_get, zpfm_settings_get, ZPFM_CAP_SETTINGS)                                                      \
  X(settings_set, zpfm_settings_set, ZPFM_CAP_SETTINGS)                                                      \
  X(layout_load, zpfm_layout_load, ZPFM_CAP_SETTINGS)                                                        \
  X(layout_save, zpfm_layout_save, ZPFM_CAP_SETTINGS)                                                        \
  X(launch_command, zpfm_launch_command, ZPFM_CAP_LAUNCH)                                                    \
  X(launch_policy, zpfm_launch_policy, ZPFM_CAP_LAUNCH)

/* Statically linked extensions: present only with the internal engine. */
#define ZPF_INTERNAL_ENTRIES(X)                                                                              \
  X(metadata_scan, zpf_metadata_scan, ZPFM_CAP_ENGINE)                                                       \
  X(metadata_open, zpf_metadata_open, ZPFM_CAP_ENGINE)                                                       \
  X(metadata_close, zpf_metadata_close, ZPFM_CAP_ENGINE)                                                     \
  X(metadata_count, zpf_metadata_count, ZPFM_CAP_ENGINE)                                                     \
  X(metadata_column, zpf_metadata_column, ZPFM_CAP_ENGINE)                                                   \
  X(metadata_get, zpf_metadata_get, ZPFM_CAP_ENGINE)                                                         \
  X(metadata_resort, zpf_metadata_resort, ZPFM_CAP_ENGINE)                                                   \
  X(selection_type, zpf_selection_type_apply, ZPFM_CAP_ENGINE)                                               \
  X(verify_text, zpf_verify_text, ZPFM_CAP_ENGINE)                                                           \
  X(last_message_text, zpf_last_message_text, ZPFM_CAP_ENGINE)                                               \
  X(open_errors_text, zpf_open_errors_text, ZPFM_CAP_ENGINE)                                                 \
  X(transfer_ask, zpf_transfer_ask, ZPFM_CAP_TRANSFER)                                                       \
  X(benchmark_poll_text, zpf_benchmark_poll_text, ZPFM_CAP_ENGINE)                                           \
  X(benchmark_error_text, zpf_benchmark_error_text, ZPFM_CAP_ENGINE)                                         \
  X(settings_store_warning_text, zpf_settings_store_warning_text, ZPFM_CAP_ENGINE)                           \
  X(language_install, zpf_language_install, ZPFM_CAP_ENGINE)                                                 \
  X(system_error_text, zpf_system_error_text, ZPFM_CAP_ENGINE)

#define ZPF_ENGINE_ENTRIES(X) ZPF_CORE_ENTRIES(X) ZPF_OPTIONAL_ENTRIES(X) ZPF_INTERNAL_ENTRIES(X)

#if defined(ZPF_DIRECT_ENGINE_CALLS) && !defined(ZPF_INTERNAL_ENGINE)
#error "direct engine calls need the internal engine"
#endif

/* Negotiated seam. engine_version is copied out of the round trip (scratch
 * lifetime rule, zpfm.h). Table builds also hold one pointer per entry:
 * populated by a successful zpf_engine_link_open(), NULL when the entry's
 * capability is absent. Direct-call builds have no table, so a stray table
 * call cannot compile there. */
typedef struct ZpfEngineLink {
  void *handle;
  int64_t abi_version;
  int64_t caps;
  char engine_version[64];
#ifndef ZPF_DIRECT_ENGINE_CALLS
#define ZPF_LINK_FIELD(field, function, required) decltype(&function) field##_fn;
  ZPF_ENGINE_ENTRIES(ZPF_LINK_FIELD)
#undef ZPF_LINK_FIELD
#endif
} ZpfEngineLink;

/* "ok", "dlopen-failed", "missing-export", "abi-mismatch", "caps-missing",
 * "engine-call-failed" — the refusal tokens, stable across runs. */
const char *zpf_link_reason_name(ZpfLinkStatus status);

/* Runs the full negotiation. On ZPF_LINK_OK every present entry is callable and
 * engine_version holds the STR of ZPFM_INFO_ENGINE_VERSION. On failure, detail
 * carries one human-readable UTF-8 line (NUL-terminated, truncated whole)
 * naming what was missing or mismatched, in lookup's words (NULL: English; a
 * link is usually made before any catalogue is loaded). Memory that runs out
 * ends 7zpfm at the fatal exit (core/os/fatal_exit.hpp), never a refusal. */
#ifdef __cplusplus
#define ZPF_LINK_DEFAULT(value) = value
#else
#define ZPF_LINK_DEFAULT(value)
#endif
ZpfLinkStatus zpf_engine_link_open(const char *engine_path, ZpfEngineLink *link, char *detail,
                                   size_t detail_cap, ZpfTextLookup lookup ZPF_LINK_DEFAULT(nullptr),
                                   void *user ZPF_LINK_DEFAULT(nullptr));

/* dlclose if loaded, then zero the struct. Safe on a never-opened link. */
void zpf_engine_link_close(ZpfEngineLink *link);

#ifdef __cplusplus
} /* extern "C" */
#endif

#ifdef __cplusplus
#include <string>

/* Reads a value through the caller text buffer (ZPFM_TEXT_RESULT): the getter
 * (a property or setting read), its leading arguments, then retries once at the
 * reported capacity. Text lives in text until text changes; reuse one string
 * across a loop. */
template <typename Out, typename Fn, typename... Args>
int64_t zpf_read_text(std::string &text, Out *out, Fn fn, Args... args) {
  if (text.size() < 256)
    text.resize(256);
  int64_t r = fn(args..., out, &text[0], (int64_t)text.size());
  if (r > 0) {
    text.resize((size_t)r);
    r = fn(args..., out, &text[0], r);
  }
  return r > 0 ? ZPFM_ERR_INTERNAL : r; /* the value cannot grow between the two reads */
}
#endif

#ifdef ZPF_INTERNAL_ENGINE
/* The linked engine functions and the capabilities that make them present. */
namespace zpf_direct {
#define ZPF_DIRECT_ENTRY(field, function, required)                                                          \
  constexpr auto field = &function;                                                                          \
  constexpr int64_t field##_caps = (required);
ZPF_ENGINE_ENTRIES(ZPF_DIRECT_ENTRY)
#undef ZPF_DIRECT_ENTRY
} // namespace zpf_direct
#endif

/* ZPF_CALL(link, entry)(args...) calls an entry; ZPF_HAS(link, entry) tells
 * whether the negotiated engine provides it. link is a ZpfEngineLink pointer. */
#ifdef ZPF_DIRECT_ENGINE_CALLS
#define ZPF_CALL(link, entry) ((void)(link), zpf_direct::entry)
#define ZPF_HAS(link, entry) (((link)->caps & zpf_direct::entry##_caps) == zpf_direct::entry##_caps)
#else
#define ZPF_CALL(link, entry) ((link)->entry##_fn)
#define ZPF_HAS(link, entry) ((link)->entry##_fn != nullptr)
#endif

#endif /* ZPF_ENGINE_LINK_H */
