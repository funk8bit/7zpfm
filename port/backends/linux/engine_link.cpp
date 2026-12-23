#include "../abi_versions.h"
/* engine_link.cpp — dlopen loader + negotiation for every Linux frontend.
 *
 * Negotiation is C-linkage logic the tests can drive without a toolkit. The
 * only external dependency is libdl (dlopen/dlsym). Direct-call builds (the
 * release executable) negotiate through the same ZPF_CALL entries and keep
 * no symbol table.
 */
// The Linux seams' versions, which abi_versions.h leaves out: every Linux
// frontend compiles this file, and only the Linux frontends use them.
#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/linux/zpfm_linux_dnd.h"
#include "../../abi/linux/zpfm_linux_process.h"
#include "../../abi/linux/zpfm_linux_trash.h"
ZPF_EXPECT_VERSION(ZPF_DESKTOP_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_DND_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_PROCESS_ABI_VERSION, 1);
ZPF_EXPECT_VERSION(ZPF_TRASH_LINUX_ABI_VERSION, 1);
#include "engine_link.h"
#include "../../core/os/fatal_exit.hpp"

#include <dlfcn.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <initializer_list>
#include <string>

// Literal marker extracted with the fixed runtime context "7zpfm".
#define ZPF_TEXT(source) source

#ifndef ZPF_DIRECT_ENGINE_CALLS
#ifdef ZPF_INTERNAL_ENGINE
// Resolve only addresses in this executable. No dynamic engine/codec loading.
static void *internal_symbol(void *, const char *name) {
#define ZPF_INTERNAL_SYMBOL(sym)                                                                             \
  if (strcmp(name, #sym) == 0)                                                                               \
    return reinterpret_cast<void *>(&sym);
#include "internal_symbols.inc"
#undef ZPF_INTERNAL_SYMBOL
  return nullptr;
}
#define dlsym internal_symbol
#endif

static_assert(sizeof(void *) == sizeof(void (*)(void)),
              "this loader stores dlsym results into function-pointer slots");

/* Symbol table of the core entries (ZPF_CORE_ENTRIES, engine_link.h), the
 * exports every engine must have: a subset of port/abi/abi_exports.txt, the
 * single source of truth for the exported engine names. The optional entries
 * are resolved below by capability; the other exports are not called through
 * this link. */
typedef struct ExportSlot {
  const char *name;
  size_t offset;
} ExportSlot;

#define ZPF_SLOT(field, function, required) {#function, offsetof(ZpfEngineLink, field##_fn)},

static const ExportSlot kExports[] = {ZPF_CORE_ENTRIES(ZPF_SLOT)};
#undef ZPF_SLOT
static_assert(sizeof(kExports) / sizeof(kExports[0]) == ZPF_ENGINE_EXPORT_COUNT,
              "ZPF_ENGINE_EXPORT_COUNT counts the core entries");
#endif

typedef struct CapBit {
  int64_t bit;
  const char *name;
} CapBit;

static const CapBit kCaps[] = {
    {ZPFM_CAP_ENGINE, "ENGINE"},
    {ZPFM_CAP_FORMAT_PROPS, "FORMAT_PROPS"},
    {ZPFM_CAP_RAR, "RAR"},
    {ZPFM_CAP_FOLDER_OPEN, "FOLDER_OPEN"},
    {ZPFM_CAP_RESORT, "RESORT"},
    {ZPFM_CAP_FS_FOLDER, "FS_FOLDER"},
    {ZPFM_CAP_ALT_STREAMS, "ALT_STREAMS"},
    {ZPFM_CAP_CODEC_ICONS, "CODEC_ICONS"},
    {ZPFM_CAP_SETTINGS, "SETTINGS"},
    {ZPFM_CAP_SELECTION, "SELECTION"},
};

const char *zpf_link_reason_name(ZpfLinkStatus status) {
  switch (status) {
  case ZPF_LINK_OK:
    return "ok";
  case ZPF_LINK_DLOPEN_FAILED:
    return "dlopen-failed";
  case ZPF_LINK_MISSING_EXPORT:
    return "missing-export";
  case ZPF_LINK_ABI_MISMATCH:
    return "abi-mismatch";
  case ZPF_LINK_CAPS_MISSING:
    return "caps-missing";
  case ZPF_LINK_CALL_FAILED:
    return "engine-call-failed";
  }
  return "unknown"; /* unreachable: every enumerator is handled above */
}

void zpf_engine_link_close(ZpfEngineLink *link) {
  if (!link) {
    return;
  }
#ifndef ZPF_INTERNAL_ENGINE
  if (link->handle) {
    dlclose(link->handle);
  }
#endif
  memset(link, 0, sizeof(*link));
}

// A refusal's words: the lookup's template (English without one), %1, %2…
// replaced in one pass by values, as Qt's arg() replaces them.
struct Words {
  ZpfTextLookup lookup;
  void *user;
  std::string operator()(const char *source, std::initializer_list<std::string> values = {}) const {
    const char *translated = lookup ? lookup(user, source, nullptr) : nullptr;
    const std::string text = translated ? translated : source;
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
      const size_t index = i + 1 < text.size() ? size_t(text[i + 1] - '1') : values.size();
      if (text[i] == '%' && index < values.size()) {
        out += values.begin()[index];
        ++i;
      } else
        out += text[i];
    }
    return out;
  }
};

static void set_detail(char *detail, size_t cap, const std::string &value) {
  if (!detail || cap == 0)
    return;
  size_t n = std::min<size_t>(value.size(), cap - 1);
  while (n < value.size() && n && (static_cast<unsigned char>(value[n]) & 0xc0) == 0x80)
    --n;
  memcpy(detail, value.data(), n);
  detail[n] = 0;
}
static std::string hex(unsigned long long value) {
  char text[32];
  snprintf(text, sizeof text, "%llx", value);
  return text;
}

static ZpfLinkStatus open_link(const char *engine_path, ZpfEngineLink *link, char *detail, size_t detail_cap,
                               ZpfTextLookup lookup, void *user) {
  const Words words{lookup, user};
  memset(link, 0, sizeof(*link));
  if (detail && detail_cap) {
    detail[0] = '\0';
  }

#ifdef ZPF_INTERNAL_ENGINE
  if (engine_path && strcmp(engine_path, "internal") != 0) {
    set_detail(detail, detail_cap, words(ZPF_TEXT("release builds use the internal engine only")));
    return ZPF_LINK_DLOPEN_FAILED;
  }
#ifndef ZPF_DIRECT_ENGINE_CALLS
  void *handle = nullptr;
#endif
#else
  /* 1. dlopen (development/test build only) */
  void *handle = dlopen(engine_path, RTLD_NOW | RTLD_LOCAL);
  if (!handle) {
    const char *err = dlerror();
    set_detail(detail, detail_cap,
               words(ZPF_TEXT("path %1: %2"), {engine_path ? engine_path : "",
                                               err ? std::string(err) : words(ZPF_TEXT("no detail"))}));
    return ZPF_LINK_DLOPEN_FAILED;
  }
  link->handle = handle;
#endif

#ifndef ZPF_DIRECT_ENGINE_CALLS
  /* 2. resolve every allowlisted symbol; first miss names the symbol */
  for (int i = 0; i < ZPF_ENGINE_EXPORT_COUNT; i++) {
    void *sym = dlsym(handle, kExports[i].name);
    if (!sym) {
      const char *loaderError = dlerror();
      set_detail(
          detail, detail_cap,
          words(ZPF_TEXT("%1 (dlerror: %2)"),
                {kExports[i].name, loaderError ? std::string(loaderError) : words(ZPF_TEXT("not found"))}));
      zpf_engine_link_close(link);
      return ZPF_LINK_MISSING_EXPORT;
    }
    memcpy((char *)link + kExports[i].offset, &sym, sizeof(void *));
  }
#endif

  /* 3. ABI version must match the header this backend was built from */
  link->abi_version = ZPF_CALL(link, abi_version)();
  if (link->abi_version != ZPFM_ABI_VERSION) {
    set_detail(detail, detail_cap,
               words(ZPF_TEXT("engine %1, backend %2"),
                     {std::to_string(link->abi_version), std::to_string((long long)ZPFM_ABI_VERSION)}));
    zpf_engine_link_close(link);
    return ZPF_LINK_ABI_MISMATCH;
  }

  /* 4. caps: name every required bit this engine does not answer with */
  link->caps = ZPF_CALL(link, caps)();
#if !defined(ZPF_DIRECT_ENGINE_CALLS) && defined(ZPF_INTERNAL_ENGINE)
  // Statically linked extensions: their versions are checked at compile time
  // (abi_versions.h) and their support does not vary at run time.
#define ZPF_INTERNAL_SLOT(field, function, required) link->field##_fn = function;
  ZPF_INTERNAL_ENTRIES(ZPF_INTERNAL_SLOT)
#undef ZPF_INTERNAL_SLOT
#endif
#ifndef ZPF_DIRECT_ENGINE_CALLS
  if (link->caps & ZPFM_CAP_SETTINGS) {
    if (link->caps & ZPFM_CAP_SETTINGS_RESET) {
      void *reset = dlsym(handle, "zpfm_settings_reset");
      if (!reset || !dlsym(handle, "zpfm_settings_scope")) {
        set_detail(detail, detail_cap,
                   words(ZPF_TEXT("reset exports missing for SETTINGS_RESET capability")));
        zpf_engine_link_close(link);
        return ZPF_LINK_MISSING_EXPORT;
      }
      memcpy(&link->settings_reset_fn, &reset, sizeof(reset));
    }
    void *get = dlsym(handle, "zpfm_settings_get");
    void *set = dlsym(handle, "zpfm_settings_set");
    if (!get || !set) {
      set_detail(detail, detail_cap, words(ZPF_TEXT("settings exports missing for SETTINGS capability")));
      zpf_engine_link_close(link);
      return ZPF_LINK_MISSING_EXPORT;
    }
    memcpy(&link->settings_get_fn, &get, sizeof(get));
    memcpy(&link->settings_set_fn, &set, sizeof(set));
    void *load = dlsym(handle, "zpfm_layout_load");
    void *save = dlsym(handle, "zpfm_layout_save");
    if (!load || !save) {
      set_detail(detail, detail_cap, words(ZPF_TEXT("layout exports missing for SETTINGS capability")));
      zpf_engine_link_close(link);
      return ZPF_LINK_MISSING_EXPORT;
    }
    memcpy(&link->layout_load_fn, &load, sizeof(load));
    memcpy(&link->layout_save_fn, &save, sizeof(save));
  }
  if (link->caps & ZPFM_CAP_LAUNCH) {
    void *sym = dlsym(handle, "zpfm_launch_command");
    if (!sym) {
      set_detail(detail, detail_cap, words(ZPF_TEXT("zpfm_launch_command missing for LAUNCH capability")));
      zpf_engine_link_close(link);
      return ZPF_LINK_MISSING_EXPORT;
    }
    memcpy(&link->launch_command_fn, &sym, sizeof(sym));
    sym = dlsym(handle, "zpfm_launch_policy");
    if (!sym) {
      set_detail(detail, detail_cap, words(ZPF_TEXT("zpfm_launch_policy missing for LAUNCH capability")));
      zpf_engine_link_close(link);
      return ZPF_LINK_MISSING_EXPORT;
    }
    memcpy(&link->launch_policy_fn, &sym, sizeof(sym));
  }
#endif
  int64_t missing = ZPF_REQUIRED_CAPS & ~link->caps;
  if (missing != 0) {
    char names[128];
    names[0] = '\0';
    for (size_t c = 0; c < sizeof(kCaps) / sizeof(kCaps[0]); c++) {
      if ((missing & kCaps[c].bit) != 0) {
        strncat(names, names[0] ? "+" : "", sizeof(names) - strlen(names) - 1);
        strncat(names, kCaps[c].name, sizeof(names) - strlen(names) - 1);
      }
    }
    set_detail(
        detail, detail_cap,
        words(ZPF_TEXT("missing: %1 (engine caps 0x%2, required 0x%3)"),
              {names, hex((unsigned long long)link->caps), hex((unsigned long long)ZPF_REQUIRED_CAPS)}));
    zpf_engine_link_close(link);
    return ZPF_LINK_CAPS_MISSING;
  }

  /* 5. live round trip through the resolved pointers; memory that runs out
   * there, at the start, ends 7zpfm at the fatal exit */
  ZpfmCtx *ctx = NULL;
  int64_t r = ZPF_CALL(link, open)(NULL, &ctx);
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK || !ctx) {
    if (ctx) {
      ZPF_CALL(link, close)(ctx);
    }
    set_detail(detail, detail_cap, words(ZPF_TEXT("zpfm_open returned %1"), {std::to_string(r)}));
    zpf_engine_link_close(link);
    return ZPF_LINK_CALL_FAILED;
  }
  ZpfmProp prop;
  memset(&prop, 0, sizeof(prop));
  r = ZPF_CALL(link, ctx_get_prop)(ctx, ZPFM_INFO_ENGINE_VERSION, &prop, link->engine_version,
                                   sizeof(link->engine_version));
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK || prop.kind != ZPFM_KIND_STR || !prop.v.str) {
    ZPF_CALL(link, close)(ctx);
    set_detail(detail, detail_cap,
               words(ZPF_TEXT("zpfm_ctx_get_prop(ENGINE_VERSION) returned %1 kind %2"),
                     {std::to_string(r), std::to_string(prop.kind)}));
    zpf_engine_link_close(link);
    return ZPF_LINK_CALL_FAILED;
  }
  ZPF_CALL(link, close)(ctx);
  return ZPF_LINK_OK;
}

// No exception leaves this C entry point: the refusal's words are built in
// strings, which throw only when memory runs out, at the start: the fatal
// exit.
ZpfLinkStatus zpf_engine_link_open(const char *engine_path, ZpfEngineLink *link, char *detail,
                                   size_t detail_cap, ZpfTextLookup lookup, void *user) {
  try {
    return open_link(engine_path, link, detail, detail_cap, lookup, user);
  } catch (...) {
    zpf::out_of_memory_exit();
  }
}
