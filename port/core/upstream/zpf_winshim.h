/* zpf_winshim.h — build shim, force-included (-include) into the C++ sources of the port
 * engine target only (never a definition site; declarations and one constant, under _WIN32-absent).
 *
 * Upstream UI/Agent sources silently assume a sliver of the Win32 SDK that MSVC gets from
 * windows.h and that the POSIX branch of the vendor tree (correctly, for its own builds) does
 * not replicate. Each item here corresponds to a gap the compiler names:
 *
 *   INVALID_FILE_ATTRIBUTES   Agent.h:260 (inline in a header every Agent TU includes);
 *                             same spelling/value as vendor C/7zWindows.h:69 on Windows.
 *   UINT64                    UpdateCallbackAgent.cpp:39/46 (Win32 rpcndr.h typedef).
 *   HMODULE                   Agent.h:342 (CCodecIcons::LoadIcons parameter); vendor
 *                             Windows/DLL.h defines the same `void *` typedef itself under
 *                             #ifndef _WIN32 — a duplicate identical typedef is legal C++.
 *   HINSTANCE                 ArchiveFolderOpen.cpp:13 (extern g_hInstance) and
 *                             Windows/ResourceString.h:12; the same type as HMODULE on Win32.
 *                             port/core/upstream/win_resources_zpfm.cpp defines the POSIX stand-ins.
 *   class UString             forward declaration for the IsAltStreamPrefixWithColon
 *                             declaration below; MyString.h later supplies the real class.
 *   IsAltStreamPrefixWithColon
 *                             Agent.cpp:1520 / AgentOut.cpp:285 call it; vendor
 *                             CPP/Windows/FileName.h declares it only under _WIN32 and
 *                             CPP/Windows/FileName.cpp implements it only under _WIN32.
 *                             port/core/upstream/altstream_zpfm.cpp provides the POSIX definition.
 *
 * FILE_ATTRIBUTE_* constants need no shim: vendor C/7zTypes.h:145+ defines them unconditionally.
 * Nothing here may become a definition to make the build pass; definitions belong in port/core/.
 */
#ifndef ZPF_PORT_WINSHIM_H
#define ZPF_PORT_WINSHIM_H

#ifndef _WIN32

#include <stdint.h>

#ifndef INVALID_FILE_ATTRIBUTES
#define INVALID_FILE_ATTRIBUTES ((DWORD) - 1)
#endif

#ifndef ZPF_UINT64_DECLARED
typedef uint64_t UINT64;
#define ZPF_UINT64_DECLARED
#endif

#ifndef ZPF_HMODULE_DECLARED
typedef void *HMODULE;
#define ZPF_HMODULE_DECLARED
#endif

#ifndef ZPF_HINSTANCE_DECLARED
typedef void *HINSTANCE;
#define ZPF_HINSTANCE_DECLARED
#endif

class UString;

namespace NWindows {
namespace NFile {
namespace NName {
bool IsAltStreamPrefixWithColon(const UString &s) throw();
}
} // namespace NFile
} // namespace NWindows

#endif // !_WIN32

#endif // ZPF_PORT_WINSHIM_H
