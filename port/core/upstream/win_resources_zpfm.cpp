// POSIX stand-ins for the Win32 module and resource calls made by upstream
// CPP/7zip/UI/Agent/ArchiveFolderOpen.cpp, which compiles unchanged.
//
// The application carries no Win32 resources: the icon-type string (resource
// 100) is empty, so CCodecIcons holds no pairs and no format reports a codec
// icon; frontends supply their own icons. The module-path lookup is reached
// only after an icon match, so it is unreachable; it reports failure.

#include "../../../vendor/7zip/CPP/Common/Common.h"

#include "../../../vendor/7zip/CPP/Windows/DLL.h"
#include "../../../vendor/7zip/CPP/Windows/ResourceString.h"

HINSTANCE g_hInstance = NULL;

namespace NWindows {

void MyLoadString(HINSTANCE, UINT, UString &dest) {
  dest.Empty();
}

namespace NDLL {

bool MyGetModuleFileName(FString &path) {
  path.Empty();
  return false;
}

} // namespace NDLL
} // namespace NWindows
