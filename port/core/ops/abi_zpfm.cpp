#include "../../abi/archive/zpfm_memory.h"
#include "../../abi/extract/zpfm_extract_run.h"
#include "../models/text.hpp"
// port/core/ops/abi_zpfm.cpp — the root of the flat C boundary: contexts, messages,
// capabilities, format queries and the HRESULT mapping. The functions declared in
// port/abi/zpfm.h are implemented for real across port/core; none is a placeholder.
//
//   - nothing engine-internal crosses: handles are opaque, text is UTF-8, scalars int64;
//   - the vendor HRESULT -> ZpfmResult mapping is exactly the one table zpf_map_hresult();
//   - a STR in a ZpfmProp is copied into the text buffer the caller supplies and lives as long
//     as the caller keeps it (ZPFM_TEXT_RESULT, zpfm.h); no call overwrites another's result
//     and no allocation ever crosses the boundary, so there is nothing to free on the other side;
//   - zpfm_caps() is derived from the live handler table at call time: the RAR bit reads the
//     registered names, never a literal, so a build without the Rar handler reports no RAR;
//   - exported definitions carry visibility("default") (ZPFM_EXPORT_API): the engine objects
//     compile hidden (port/CMakeLists.txt), and the linker version script generated from
//     port/abi/abi_exports.txt keeps exactly the allowlisted functions of the developer
//     engine library.

#include <errno.h>
#include <memory>
#include <new>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../../vendor/7zip/CPP/Common/Common.h" // upstream StdAfx.h is just Common/Common.h

#include "../../../vendor/7zip/C/7zVersion.h"

#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"

#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"

#include "../../../vendor/7zip/CPP/7zip/PropID.h"

// PropID.h is namespace-borne (IArchive.h includes it inside NArchive::NHandlerPropID);
// include IArchive.h for the names this seam maps to, exactly as the vendor export does.
#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h"

#include "../../abi/zpfm.h"
#include "zpf_folder.h" // ZpfmCtx (folder registry) + shared HRESULT table decls
#include "exception_barrier.hpp"
#include "../os/ustring_text.hpp"
#include "../os/fatal_exit.hpp"

// The two engine entry points this file forwards to: upstream exports from the unchanged
// ArchiveExports.cpp (the smoke consumers declare the same pair). STDAPI on this platform
// is plain extern "C" HRESULT.
extern "C" HRESULT GetNumberOfFormats(UINT32 *numFormats);
extern "C" HRESULT GetHandlerProperty2(UInt32 formatIndex, PROPID propID, PROPVARIANT *value);

#define ZPFM_EXPORT_API extern "C" __attribute__((visibility("default")))

// ---------------------------------------------------------------------------
// context: the struct itself lives in zpf_folder.h (folder ops need its
// registry); Message keeps the last message.
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// the one HRESULT -> ZpfmResult table (declared in zpf_folder.h; folder_zpfm.cpp
// maps through this same table — exactly one mapping table in the core)
// ---------------------------------------------------------------------------

#ifndef E_UNEXPECTED
#define E_UNEXPECTED ((HRESULT)0x8000FFFFL)
#endif

ZpfmResult zpf_map_hresult(HRESULT h) {
  switch (h) {
  case S_OK:
    return ZPFM_OK;
  case S_FALSE:
    return ZPFM_ERR_DATA; // completed with integrity doubt
  case E_INVALIDARG:
    return ZPFM_ERR_INVALID_ARG;
  case E_OUTOFMEMORY:
    return ZPFM_ERR_NO_MEM;
  case E_ABORT:
    return ZPFM_ERR_ABORTED;
  case E_NOTIMPL:
    return ZPFM_ERR_NOT_SUPPORTED;
  case E_NOINTERFACE:
    return ZPFM_ERR_NOT_SUPPORTED;
  case CLASS_E_CLASSNOTAVAILABLE:
    return ZPFM_ERR_NOT_FOUND;
  case E_FAIL:
    return ZPFM_ERR_DATA;
  case 0x20000002: // the 7z handler's CRC error when repacking (k_My_HRESULT_CRC_ERROR)
    return ZPFM_ERR_CRC;
  case E_UNEXPECTED:
    return ZPFM_ERR_INTERNAL;
  case HRESULT_FROM_WIN32(EACCES):
  case HRESULT_FROM_WIN32(EPERM):
    return ZPFM_ERR_ACCESS;
  // Only a write can run out of space, exceed the file size limit, or meet a
  // read-only filesystem.
  case HRESULT_FROM_WIN32(ENOSPC):
  case HRESULT_FROM_WIN32(EDQUOT):
    return ZPFM_ERR_NO_SPACE;
  case HRESULT_FROM_WIN32(EFBIG):
    return ZPFM_ERR_TOO_LARGE;
  case HRESULT_FROM_WIN32(EROFS):
    return ZPFM_ERR_WRITE;
  case HRESULT_FROM_WIN32(ENAMETOOLONG):
    return ZPFM_ERR_NAME_TOO_LONG;
  // System limits, as the system names them. The engine's EAGAIN is upstream's
  // thread creation (Threads.c, MtCoder, MtDec, LzFindMt): its file streams
  // never block.
  case HRESULT_FROM_WIN32(ENOMEM):
    return ZPFM_ERR_NO_MEM;
  case HRESULT_FROM_WIN32(EMFILE):
  case HRESULT_FROM_WIN32(ENFILE):
    return ZPFM_ERR_TOO_MANY_FILES;
  case HRESULT_FROM_WIN32(EAGAIN):
    return ZPFM_ERR_THREAD;
  case HRESULT_FROM_WIN32(EIO):
    return ZPFM_ERR_IO;
  default:
    break;
  }
  // The rest of the HRESULT_FROM_WIN32(errno) space does not say whether a read
  // or a write failed; anything else (including a CRC-carrying archive result
  // from a folder op) reports as internal rather than lying with a guess.
  // Upstream's SResToHRESULT folds SZ_ERROR_THREAD into E_FAIL above; on POSIX
  // it comes only from mutex and condition calls on objects already made.
  return ZPFM_ERR_INTERNAL;
}

// ---------------------------------------------------------------------------
// exports
// ---------------------------------------------------------------------------

ZPFM_EXPORT_API int64_t zpfm_abi_version(void) {
  return ZPFM_ABI_VERSION;
}

// A probe that runs out of memory, however that is thrown, ends the process
// at the fatal exit (core/os/fatal_exit.hpp), and one that throws anything
// else, a programming error, ends it saying why (abi_stop): never a cleared
// mask, which every consumer (the Linux loader, Swift's Engine.capabilities)
// would take for an engine without the features and carry on.
ZPFM_EXPORT_API int64_t zpfm_caps(void) {
  try {
    int64_t caps = 0;
    UINT32 numFormats = 0;
    const auto property = [](UInt32 format, PROPID id, NWindows::NCOM::CPropVariant &prop) {
      const HRESULT h = GetHandlerProperty2(format, id, &prop);
      if (h == E_OUTOFMEMORY)
        throw std::bad_alloc();
      return h;
    };
    if (GetNumberOfFormats(&numFormats) == S_OK && numFormats > 0) {
      caps |= ZPFM_CAP_ENGINE;
      // FORMAT_PROPS: the format table must actually answer a property query.
      NWindows::NCOM::CPropVariant prop;
      if (property(0, NArchive::NHandlerPropID::kName, prop) == S_OK && prop.vt == VT_BSTR &&
          prop.bstrVal != NULL && prop.bstrVal[0] != 0)
        caps |= ZPFM_CAP_FORMAT_PROPS;
    }
    // RAR: derived by scanning the registered handler names for a name starting "Rar".
    // Not a literal: omitting Rar from the source list flips this bit off by itself.
    for (UInt32 i = 0; i < numFormats; i++) {
      NWindows::NCOM::CPropVariant prop;
      if (property(i, NArchive::NHandlerPropID::kName, prop) != S_OK)
        continue;
      if (prop.vt == VT_BSTR && prop.bstrVal != NULL && prop.bstrVal[0] == L'R' && prop.bstrVal[1] == L'a' &&
          prop.bstrVal[2] == L'r') {
        caps |= ZPFM_CAP_RAR;
        break;
      }
    }
    // FOLDER_OPEN / FS_FOLDER / RESORT: contributed by the live folder probe in
    // folder_zpfm.cpp — never an OR'ed literal here, so a broken layer clears its
    // bit by itself. ALT_STREAMS / CODEC_ICONS stay 0: honest absences (see
    // port/abi/zpfm.h).
    caps |= zpf_folder_caps_probe();
    // SELECTION: the tri-state lives on the folder handle and needs no
    // engine call beyond the folder itself, so it is contributed exactly when
    // FOLDER_OPEN is live — a broken folder layer clears both bits together.
    if (caps & ZPFM_CAP_FOLDER_OPEN)
      caps |= ZPFM_CAP_SETTINGS_RESET | ZPFM_CAP_SETTINGS | ZPFM_CAP_LAUNCH | ZPFM_CAP_VERIFY |
              ZPFM_CAP_MUTATE | ZPFM_CAP_TRANSFER | ZPFM_CAP_SELECTION | ZPFM_CAP_COLUMNS | ZPFM_CAP_PLACES |
              ZPFM_CAP_PROPERTIES | ZPFM_CAP_BENCHMARK;
    if (zpfm_command_count() > 0)
      caps |= ZPFM_CAP_COMMANDS;
    return caps;
  } catch (...) {
    if (zpf::handling_out_of_memory())
      zpf::out_of_memory_exit();
    zpf::abi_stop("zpfm_caps");
  }
}

// ---------------------------------------------------------------------------

static const struct ZpfmStrErrorRow {
  int64_t Code;
  const char *Msg;
} g_zpfmStrErrorTable[] = {
    {ZPFM_OK, ZPF_TEXT("operation completed")},
    {ZPFM_ERR_INVALID_ARG, ZPF_TEXT("invalid argument")},
    {ZPF_EXTRACT_ERR_MEMORY_LIMIT,
     ZPF_TEXT(
         "RAR decoder memory limit exceeded. Change the limit in Options > Settings to allow this dictionary.")},
    {ZPF_EXTRACT_ERR_NO_SPACE, ZPF_TEXT("Not enough free space at the destination for the extracted data.")},
    {ZPFM_ERR_NO_MEM, ZPF_TEXT("out of memory")},
    {ZPFM_ERR_NOT_FOUND, ZPF_TEXT("not found")},
    {ZPFM_ERR_ABORTED, ZPF_TEXT("aborted")},
    {ZPFM_ERR_CRC, ZPF_TEXT("data integrity check failed")},
    {ZPFM_ERR_DATA, ZPF_TEXT("data error")},
    {ZPFM_ERR_WRITE, ZPF_TEXT("write failed")},
    {ZPFM_ERR_NO_FORMAT, ZPF_TEXT("no suitable archive format")},
    {ZPFM_ERR_NOT_SUPPORTED, ZPF_TEXT("Operation is not supported.")},
    {ZPFM_ERR_EXISTS, ZPF_TEXT("destination already exists")},
    {ZPFM_ERR_ACCESS, ZPF_TEXT("permission denied")},
    {ZPFM_ERR_READ, ZPF_TEXT("read failed")},
    {ZPFM_ERR_WRONG_PASSWORD, ZPF_TEXT("Wrong password?")},
    {ZPFM_ERR_UNSUPPORTED_METHOD, ZPF_TEXT("Unsupported compression method")},
    {ZPFM_ERR_UNEXPECTED_END, ZPF_TEXT("Unexpected end of data")},
    {ZPFM_ERR_NO_SPACE, ZPF_TEXT("not enough space on the destination")},
    {ZPFM_ERR_TOO_LARGE, ZPF_TEXT("file too large for the destination")},
    {ZPFM_ERR_CHANGED, ZPF_TEXT("changed during the operation")},
    {ZPFM_ERR_NAME_TOO_LONG, ZPF_TEXT("file name too long")},
    {ZPFM_ERR_TOO_MANY_FILES, ZPF_TEXT("Too many open files")},
    {ZPFM_ERR_THREAD, ZPF_TEXT("Can't create thread")},
    {ZPFM_ERR_IO, ZPF_TEXT("Input/output error")},
    {ZPFM_ERR_UNAVAILABLE, ZPF_TEXT("Unavailable data")},
    {ZPFM_ERR_HEADERS, ZPF_TEXT("Headers Error")},
    {ZPFM_ERR_DATA_AFTER_END, ZPF_TEXT("There are some data after the end of the payload data")},
    {ZPFM_ERR_LINK_LOOP, ZPF_TEXT("Too many levels of symbolic links")},
    {ZPFM_ERR_UNSAFE_LINK, ZPF_TEXT("Dangerous link path was ignored")},
    {ZPFM_ERR_LONG_PATH, ZPF_TEXT("The operation cannot be called from a folder that has a long path.")},
    {ZPFM_ERR_FOLDER_LINK, ZPF_TEXT("The folder is a symbolic link")},
    {ZPFM_ERR_NOT_REGULAR, ZPF_TEXT("Not a regular file or folder")},
    {ZPFM_ERR_DUPLICATE_NAME, ZPF_TEXT("Duplicate filename in archive")},
    {ZPFM_ERR_TEXT_NUL, ZPF_TEXT("The text contains a NUL character.")},
    {ZPFM_ERR_LINK_BACK, ZPF_TEXT("The link leads back into a folder that holds it")},
    {ZPFM_ERR_INTERNAL, ZPF_TEXT("internal engine error")},
};

static const char kZpfmStrErrorUnknown[] = ZPF_TEXT("unknown result code");

ZPFM_EXPORT_API const char *zpfm_strerror(int64_t result) {
  for (unsigned i = 0; i < Z7_ARRAY_SIZE(g_zpfmStrErrorTable); i++)
    if (g_zpfmStrErrorTable[i].Code == result)
      return g_zpfmStrErrorTable[i].Msg;
  return kZpfmStrErrorUnknown; // non-empty and distinct from every table row above
}

// Swift's entry (App.swift) has no C++ to set the seam in, as GTK's and Qt's
// main do.
ZPFM_EXPORT_API void zpfm_out_of_memory_exit_at_terminate(void) {
  zpf::out_of_memory_exit_at_terminate();
}

// ---------------------------------------------------------------------------

static void zpfm_ctx_set_msg_key(ZpfmCtx *ctx, const char *key, size_t keyLen) {
  // Message = the key echoed verbatim (UTF-8 bytes as given), then an ASCII reason.
  // Echoing FIRST is deliberate: a truncating consumer sees the key before anything else.
  ctx->MessageSource = ZPF_TEXT("%1: unknown option key");
  ctx->MessageHasArgument = true;
  ctx->MessageArgument.SetFrom(key, (unsigned)keyLen);
  static const char kSuffix[] = ": unknown option key";
  const size_t suffixLen = sizeof(kSuffix) - 1;
  char *buf = ctx->Message.GetBuf((unsigned)(keyLen + suffixLen));
  memcpy(buf, key, keyLen);
  memcpy(buf + keyLen, kSuffix, suffixLen);
  buf[keyLen + suffixLen] = 0;
  ctx->Message.ReleaseBuf_SetEnd((unsigned)(keyLen + suffixLen));
}

ZPFM_EXPORT_API int64_t zpfm_open(const char *opts, ZpfmCtx **out_ctx) {
  return zpf::entry([&]() -> int64_t {
    if (!out_ctx)
      return ZPFM_ERR_INVALID_ARG;
    *out_ctx = NULL;

    // v0 defines no options: NULL/"" is the only accepted opts. Any other string fails, but
    // the caller still gets a context carrying the first unknown key in its message, so the
    // error is readable across the seam rather than a bare code.
    const bool optsEmpty = (opts == NULL || opts[0] == 0);

    // Owned here until handed over, so nothing leaks if building it throws.
    std::unique_ptr<ZpfmCtx> ctx(new ZpfmCtx);

    if (optsEmpty) {
      ctx->Message.Empty();
      ctx->MessageSource = nullptr;
      ctx->MessageHasArgument = false;
      ctx->MessageArgument.Empty();
    } else {
      size_t keyLen = 0;
      while (opts[keyLen] != 0 && opts[keyLen] != '=' && opts[keyLen] != ';' && opts[keyLen] != ',')
        keyLen++;
      zpfm_ctx_set_msg_key(ctx.get(), opts, keyLen);
      *out_ctx = ctx.release(); // set on failure too: the message lives in the context
      return ZPFM_ERR_INVALID_ARG;
    }

    *out_ctx = ctx.release();
    return ZPFM_OK;
  });
}

ZpfCtxUse::ZpfCtxUse(ZpfmCtx *ctx) {
#ifdef ZPF_CONTEXT_GUARD
  Ctx = ctx;
  if (!Ctx)
    return;
  const std::thread::id self = std::this_thread::get_id();
  std::thread::id current;
  if (Ctx->User.compare_exchange_strong(current, self)) {
    Owner = true;
    return;
  }
  if (current == self)
    return; // nested entry on the owning thread, e.g. from a callback
  fputs("zpfm: one engine context used by two threads at once; "
        "give each worker its own context\n",
        stderr);
  abort();
#else
  (void)ctx;
#endif
}

ZpfCtxUse::ZpfCtxUse(const ZpfmFolder *folder) : ZpfCtxUse(folder ? folder->Ctx : nullptr) {
}

ZpfCtxUse::~ZpfCtxUse() {
#ifdef ZPF_CONTEXT_GUARD
  if (Owner)
    Ctx->User.store(std::thread::id());
#endif
}

ZPFM_EXPORT_API void zpfm_close(ZpfmCtx *ctx) {
  if (!ctx)
    return;
  {
    ZpfCtxUse use(ctx);
    zpf_ctx_release_folders(ctx); // folders are ctx-owned (ABI lifetime rule)
  }
  delete ctx;
}

ZPFM_EXPORT_API int64_t zpfm_last_message(ZpfmCtx *ctx, char *buf, int64_t cap) {
  ZpfCtxUse use(ctx);
  if (!ctx || ctx->Message.IsEmpty())
    return 0;
  return zpf::copyText(ctx->Message.Ptr(), ctx->Message.Len(), buf, cap);
}

// ---------------------------------------------------------------------------

ZPFM_EXPORT_API int64_t zpfm_ctx_get_prop(ZpfmCtx *ctx, int64_t prop_id, ZpfmProp *prop, char *text,
                                          int64_t capacity) {
  ZpfCtxUse use(ctx);
  if (!ctx || !prop || !zpf_text_args_valid(text, capacity))
    return ZPFM_ERR_INVALID_ARG;
  prop->kind = ZPFM_KIND_NONE;
  prop->flags = 0;
  prop->v.i64 = 0;

  switch (prop_id) {
  case ZPFM_INFO_ENGINE_VERSION:
    return zpf_text_result(prop, MY_VERSION_NUMBERS, sizeof(MY_VERSION_NUMBERS) - 1, text, capacity);
  case ZPFM_INFO_FORMAT_COUNT: {
    UINT32 numFormats = 0;
    const HRESULT h = GetNumberOfFormats(&numFormats);
    if (h != S_OK)
      return zpf_map_hresult(h);
    prop->kind = ZPFM_KIND_I64;
    prop->v.i64 = (int64_t)(uint64_t)(UInt32)numFormats;
    return ZPFM_OK;
  }
  default:
    return ZPFM_ERR_NOT_FOUND;
  }
}

// ---------------------------------------------------------------------------

ZPFM_EXPORT_API int64_t zpfm_format_count(int64_t *out_count) {
  if (!out_count)
    return ZPFM_ERR_INVALID_ARG;
  UINT32 numFormats = 0;
  const HRESULT h = GetNumberOfFormats(&numFormats);
  if (h != S_OK)
    return zpf_map_hresult(h);
  *out_count = (int64_t)(uint64_t)(UInt32)numFormats;
  return ZPFM_OK;
}

ZPFM_EXPORT_API int64_t zpfm_format_get_prop(int64_t format_index, int64_t prop_id, ZpfmProp *prop,
                                             char *text, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!prop || !zpf_text_args_valid(text, capacity))
      return ZPFM_ERR_INVALID_ARG;
    prop->kind = ZPFM_KIND_NONE;
    prop->flags = 0;
    prop->v.i64 = 0;

    PROPID vendorId;
    switch (prop_id) {
    case ZPFM_FMT_PROP_NAME:
      vendorId = NArchive::NHandlerPropID::kName;
      break;
    case ZPFM_FMT_PROP_EXT:
      vendorId = NArchive::NHandlerPropID::kExtension;
      break;
    case ZPFM_FMT_PROP_UPDATE:
      vendorId = NArchive::NHandlerPropID::kUpdate;
      break;
    case ZPFM_FMT_PROP_FLAGS:
      vendorId = NArchive::NHandlerPropID::kFlags;
      break;
    default:
      return ZPFM_ERR_NOT_SUPPORTED;
    }

    int64_t count = 0;
    RINOK(zpfm_format_count(&count)); // propagates a real engine failure
    if (format_index < 0 || format_index >= count)
      return ZPFM_ERR_NOT_FOUND; // spec: bad index is NOT_FOUND, not the vendor's INVALID_ARG

    NWindows::NCOM::CPropVariant p;
    const HRESULT h = GetHandlerProperty2((UInt32)format_index, vendorId, &p);
    if (h != S_OK)
      return zpf_map_hresult(h);

    switch (p.vt) {
    case VT_EMPTY:
      return ZPFM_OK; // prop->kind stays NONE: honest absence (e.g. EXT on a handler without one)
    case VT_BSTR: {
      UString u;
      u.SetFromBstr(p.bstrVal);
      const std::string utf8 = zpf::utf8(u);
      return zpf_text_result(prop, utf8.data(), utf8.size(), text, capacity);
    }
    case VT_BOOL:
      prop->kind = ZPFM_KIND_BOOL;
      prop->v.i64 = (p.boolVal == VARIANT_FALSE) ? ZPFM_FALSE : ZPFM_TRUE;
      return ZPFM_OK;
    case VT_UI4:
      prop->kind = ZPFM_KIND_U64;
      prop->v.i64 = (int64_t)(uint64_t)p.ulVal;
      return ZPFM_OK;
    default:
      return ZPFM_ERR_INTERNAL; // a vendor type this seam does not define a crossing for
    }
  });
}

extern "C" int64_t zpf_last_message_text(ZpfmCtx *ctx, ZpfTextLookup lookup, void *user, char *buf,
                                         int64_t cap) {
  ZpfCtxUse use(ctx);
  if (!ctx || ctx->Message.IsEmpty())
    return 0;
  return zpf::entry([&]() -> int64_t {
    if (!ctx->MessageSource)
      return zpfm_last_message(ctx, buf, cap);
    std::string text = zpf::Text{lookup, user}(
        ctx->MessageSource, ctx->MessageHasArgument ? ctx->MessageArgument.Ptr() : nullptr);
    // Upstream's own sentences have "{0}" where the others have "%1".
    if (ctx->MessageHasArgument && strstr(ctx->MessageSource, "{0}"))
      if (const size_t at = text.find("{0}"); at != std::string::npos)
        text.replace(at, 3, ctx->MessageArgument.Ptr());
    // Its argument may name an archive's item: at most kArchiveTextMax bytes.
    return zpf::copyText(zpf::archive_text(text), buf, cap);
  });
}
