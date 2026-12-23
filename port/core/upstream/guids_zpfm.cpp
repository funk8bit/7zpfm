// port/core/upstream/guids_zpfm.cpp — the single TU that initializes the folder-side COM GUIDs referenced by
// the UI/Agent closure, so libzpf_engine.so is link-complete with -Wl,--no-undefined.
//
// Why a port TU exists (a shim; see docs/architecture.md): vendor's own builds that need
// these IIDs get GUID storage from an INITGUID TU (Common/MyInitGuid.h is the vendor's designated
// mechanism; that is also what the project's ABI smoke tests do executable-side), but no vendor POSIX
// build ever linked UI/Agent, so no such TU covers the folder interfaces. The engine core set
// (IID_IProgress, IID_IInStream, ICoder/IPassword/IArchive/IStream* family, IID_IUnknown) is already
// defined by vendor Archive/DllExports2.cpp; including those headers again under INITGUID would emit
// duplicate strong definitions, which this file avoids in two steps using only vendor mechanisms:
//
//   1. The shared headers are processed WITHOUT INITGUID first, so every DEFINE_GUID / Z7_DEFINE_GUID
//      in them stays an extern declaration (the extern branch of MyGuidDef.h / MyWindows.h).
//   2. INITGUID is then defined and MyWindows.h re-included. Both switch blocks live OUTSIDE the
//      header guards (MyWindows.h:1-15 self-#undefs Z7_DEFINE_GUID; MyGuidDef.h:53-66 self-#undefs
//      DEFINE_GUID), so re-inclusion re-arms the macros in their defining branch without touching any
//      interface body twice. This is exactly the MyInitGuid.h contract, just scoped to the headers
//      DllExports2.cpp does not already cover.

#include "../../../vendor/7zip/CPP/Common/Common.h"

// step 1 — extern declarations for the GUIDs DllExports2.cpp already defines:
#include "../../../vendor/7zip/CPP/7zip/IProgress.h"
#include "../../../vendor/7zip/CPP/7zip/IStream.h"
#include "../../../vendor/7zip/CPP/7zip/IPassword.h"
#include "../../../vendor/7zip/CPP/7zip/ICoder.h"
#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h"

// step 2 — switch the GUID macros to their defining branch (vendor switch blocks, see header note):
#define INITGUID
#include "../../../vendor/7zip/CPP/Common/MyWindows.h"

// the folder-side GUIDs this library references but nothing else defines:
#include "../../../vendor/7zip/CPP/7zip/UI/Common/IFileExtractCallback.h"
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/IFolder.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/IFolderArchive.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/Agent.h" // IArchiveFolderInternal lives here
