// Port-owned replacement for upstream CPP/7zip/UI/Common/ZipRegistry.cpp, which
// stores settings in the Windows registry (CPP/Windows/Registry.h). It defines
// only the declarations the engine references, with upstream's semantics, and
// stores the values in the port settings file. Any other reference fails to
// link instead of silently doing nothing.
//
// Semantics copied from vendor ZipRegistry.cpp (kOptionsInfoKeyName = "Options"):
//   NWorkDir::CInfo::Save  -> WorkDirType (u32), WorkDirPath (utf-16->utf8), TempRemovableOnly (bool)
//   NWorkDir::CInfo::Load  -> SetDefault(); missing WorkDirType keeps defaults; out-of-range
//                             WorkDirType keeps kSystem; kSpecified with no WorkDirPath falls back
//                             to kSystem; TempRemovableOnly read only if present.
// Value names mirror the `Options` row of the project's tests' settings schema.

#include "../../../vendor/7zip/CPP/Common/Common.h"

#include "../../../vendor/7zip/CPP/7zip/UI/Common/ZipRegistry.h"

#include "../models/zpfm_kv.hpp"

namespace NWorkDir {

static const char *const kWorkDirType = "Options/WorkDirType";
static const char *const kWorkDirPath = "Options/WorkDirPath";
static const char *const kTempRemovableOnly = "Options/TempRemovableOnly";

void CInfo::Save() const {
  NZpfm::NKv::Set_UInt32(kWorkDirType, (UInt32)Mode);
  NZpfm::NKv::Set_String(kWorkDirPath, fs2us(Path));
  NZpfm::NKv::Set_Bool(kTempRemovableOnly, ForRemovableOnly);
  // One atomic store write for the three values, instead of three registry writes.
  NZpfm::NKv::Flush();
}

void CInfo::Load() {
  SetDefault();

  UInt32 dirType;
  if (!NZpfm::NKv::Get_UInt32(kWorkDirType, dirType))
    return;
  switch (dirType) {
  case NMode::kSystem:
  case NMode::kCurrent:
  case NMode::kSpecified:
    Mode = (NMode::EEnum)dirType;
    break;
    // an out-of-range value keeps the default, exactly as upstream's switch does
  }

  UString pathU;
  if (NZpfm::NKv::Get_String(kWorkDirPath, pathU))
    Path = us2fs(pathU);
  else {
    Path.Empty();
    if (Mode == NMode::kSpecified)
      Mode = NMode::kSystem;
  }

  NZpfm::NKv::Get_Bool(kTempRemovableOnly, ForRemovableOnly);
}

} // namespace NWorkDir

/*
NOT implemented here, deliberately (declared by vendor ZipRegistry.h, referenced by nothing in the
current core list; -Wl,--no-undefined proves that every build):

  NExtract::CInfo::{Load,Save}, NExtract::Save_ShowPassword/Read_ShowPassword,
  NExtract::Save_LimitGB/Read_LimitGB              -> KV backend, Options sheet,
                                                      Extract dialog (reads/writes these)
  NCompression::CInfo::{Load,Save}, CMemUse::Parse -> KV backend, Add-to-Archive dialog
  CContextMenuInfo::{Load,Save}                    -> the 7-Zip page's values, read by
                                                      zpf_context_menu_options (options_zpfm.cpp)
                                                      and saved by the Options pages

The corresponding UI must show an absent/disabled capability, never a no-op that reports success;
that is the job of the component named above, not of this file.
*/
