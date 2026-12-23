// port/core/upstream/altstream_zpfm.cpp — POSIX definition of the one vendor declaration the Agent sources
// call but the vendor .cpp implements only under _WIN32 (a shim; see docs/architecture.md).
//
// Upstream CPP/Windows/FileName.h declares NWindows::NFile::NName::IsAltStreamPrefixWithColon() only
// under _WIN32, and CPP/Windows/FileName.cpp defines it in its _WIN32 region, so no POSIX build ever
// has the symbol. UI/Agent calls it (Agent.cpp:1520, AgentOut.cpp:285) to keep NTFS alternate-data-
// stream paths out of the real-filesystem operations. The constant/declaration side of that gap is
// covered by port/core/upstream/zpf_winshim.h; this file supplies the matching definition.
//
// Semantics: on a filesystem with no alternate streams, no path is a stream prefix, so the answer is
// always false — the same answer Win32 gives for a path without a trailing colon. Callers then take
// the normal path-creation branch, which is correct here. No silent no-op: the function's real
// meaning is preserved for the platform that has the feature.

#include "../../../vendor/7zip/CPP/Common/MyString.h"

#ifndef _WIN32

namespace NWindows {
namespace NFile {
namespace NName {

bool IsAltStreamPrefixWithColon(const UString &s) throw() {
  (void)s;
  return false;
}

} // namespace NName
} // namespace NFile
} // namespace NWindows

#endif
