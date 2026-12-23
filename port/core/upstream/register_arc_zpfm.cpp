// One archive-format registration sink for both upstream format tables.
//
// Upstream links CPP/7zip/UI/Common/LoadCodecs.cpp (the file manager's CCodecs
// table) and CPP/7zip/Archive/ArchiveExports.cpp (the 7z.dll export table) into
// different binaries, and each defines RegisterArc(). The engine links both
// unchanged: core_sources.cmake compiles each with RegisterArc renamed, and
// every handler's static registration reaches both tables through this
// function, export table first, as the single-binary 7zz build would.

#include "../../../vendor/7zip/CPP/Common/Common.h"

#include "../../../vendor/7zip/CPP/7zip/Common/RegisterArc.h"

void ZPF_AE_RegisterArc(const CArcInfo *arcInfo) throw();
void ZPF_LC_RegisterArc(const CArcInfo *arcInfo) throw();

void RegisterArc(const CArcInfo *arcInfo) throw() {
  ZPF_AE_RegisterArc(arcInfo);
  ZPF_LC_RegisterArc(arcInfo);
}
