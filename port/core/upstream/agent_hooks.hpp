// Port hooks called from the patched upstream Agent sources
// (port/patches/CPP/7zip/UI/Agent/Agent.cpp.patch and AgentOut.cpp.patch).
// Each hook is a single call in a patch hunk; agent_hooks_zpfm.cpp holds the
// logic. The archive scan options come from the operation-local side channel
// in archive_scan.hpp and leave upstream behaviour unchanged when unset.
#pragma once

#include <sys/stat.h>

#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/MyVector.h"
#include "../../../vendor/7zip/CPP/Windows/FileFind.h"
#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/IFolderArchive.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/DirItem.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/UpdateCallback.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/UpdateProduce.h"

// POSIX CFileInfo carries st_mode, not a Win32 attribute word with a device bit.
inline bool zpf_agent_is_device(const NWindows::NFile::NFind::CFileInfo &fi) throw() {
  const mode_t mode = fi.GetPosixAttrib();
  return S_ISCHR(mode) || S_ISBLK(mode);
}

// Archive scans enumerate links as links.
void zpf_agent_scan_begin(CDirItems &items);

// The logical path prefix for the scan's path mode (upstream prefix when unset).
UString zpf_agent_scan_prefix(const FString &folderPrefix, const UString &updatePathPrefix);

// Native birth times, the scan's include filter and link targets as entry data.
// Never throws: an exception from the scan's callbacks is kept in the scan
// (ZpfArchiveScan::failure) and the result is an HRESULT.
HRESULT zpf_agent_scan_filter(CDirItems &items);

// Link, access-time and sharing options of the scan for the update callback.
void zpf_agent_scan_configure(CArchiveUpdateCallback *callback);

// The update's items once paired (UpdateProduce), for the archive's time as
// upstream's -stl takes it (UI/Common/Update.cpp), which the Agent's update
// lacks. Does nothing unless the scan asks for that time.
HRESULT zpf_agent_scan_pairs(const CDirItems &dirItems, const CObjectVector<CArcItem> &arcItems,
                             const CRecordVector<CUpdatePair2> &pairs);

// The inputs the update the scan ran in left open, as 7zG's update checks
// them once UpdateItems returns ("There are unclosed input files:",
// UI/Common/Update.cpp); empty when it closed them all. Ends the hold.
struct ZpfArchiveScan;
FStringVector zpf_agent_scan_open_inputs(ZpfArchiveScan &scan);

// POSIX CDirItem times are CFiTime: one wall-clock reading for all three.
void zpf_agent_set_current_times(CDirItem &item);

// LoadGlobalCodecs publishes the codec table before it loads it. Unless the
// load completes (Done), the guard drops the table, so a load that fails part
// way, for want of memory, leaves none and the next call loads it again.
// The drop runs only from the guard, under LoadGlobalCodecs' lock.
void zpf_agent_drop_codecs() throw();
class ZpfCodecsLoad {
public:
  ZpfCodecsLoad() = default;
  ZpfCodecsLoad(const ZpfCodecsLoad &) = delete;
  ZpfCodecsLoad &operator=(const ZpfCodecsLoad &) = delete;
  ~ZpfCodecsLoad() {
    if (!done)
      zpf_agent_drop_codecs();
  }
  void Done() { done = true; }

private:
  bool done = false;
};

// CAgentFolder::CompareItems answers an order, and upstream's answers "equal"
// for two items it cannot compare: when it fails (its catch) or a value is
// not read for want of memory (CompareItems3), where a later compare of the
// same items answers their order, so the panel's sort has none. The failure
// is kept for that sort, which stops with it (zpf::compare_failed).
// zpf_agent_compare_read throws when either read ran out of memory;
// zpf_agent_compare_failed, called in the compare's catch, keeps the failure.
void zpf_agent_compare_read(HRESULT first, HRESULT second);
Int32 zpf_agent_compare_failed() throw();
