// Logic behind the hook calls in the patched upstream Agent sources; see
// agent_hooks.hpp.
#include "../os/ustring_text.hpp"
#include "agent_hooks.hpp"

#include <climits>
#include <filesystem>
#include <map>
#include <mutex>
#include <vector>

#include "../../../vendor/7zip/CPP/Common/StringConvert.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/Windows/TimeUtils.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/Agent.h"
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/IFolder.h"
#include "../ops/archive_scan.hpp"
#include "../ops/exception_barrier.hpp"
#include "../os/folder_walk.hpp"
#include "../os/native_stat.hpp"
#include "../os/system_result.hpp"

void zpf_agent_scan_begin(CDirItems &items) {
  if (zpfArchiveScan)
    items.SymLinks = true;
}

UString zpf_agent_scan_prefix(const FString &folderPrefix, const UString &updatePathPrefix) {
  if (!zpfArchiveScan || !zpfArchiveScan->pathMode)
    return updatePathPrefix;
  auto prefix = std::filesystem::path(zpf::os::text(folderPrefix));
  if (zpfArchiveScan->pathMode == 1)
    prefix = prefix.relative_path();
  auto text = prefix.string();
  if (text.empty() || text.back() != '/')
    text += '/';
  return zpf::wide(text);
}

HRESULT zpf_agent_scan_filter(CDirItems &items) try {
  if (!zpfArchiveScan)
    return S_OK;
  auto &scan = *zpfArchiveScan;
  // Items are followed in order; a folder a link leads to adds its entries
  // after the others, which are taken in turn. Those left out go at the end.
  // Out of memory is never a reason to leave one out: it ends the operation
  // (os::ends_on_out_of_memory), a link's stat that fails for it included.
  std::vector<unsigned> leftOut;
  const auto leave = [&](unsigned i, const std::string &path, int64_t result) {
    if (result == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (scan.unreadable)
      scan.unreadable(path, result);
    leftOut.push_back(i);
  };
  for (unsigned i = 0; i < items.Items.Size(); ++i) {
    // Upstream's path is the system's bytes; the port's checks take text.
    const FString path = items.GetPhyPath(i);
    const std::string text = zpf::os::text(path);
    if (scan.follow && items.Items[i].IsPosixLink()) {
      // As upstream's scan without SymLinks: the link stands for what it
      // leads to, under its own name; one that leads nowhere is left out.
      NWindows::NFile::NFind::CFileInfo target;
      errno = 0;
      if (!target.Find(path, true)) {
        leave(i, text, zpf::read_result(errno ? errno : ENOENT));
        continue;
      }
      if (target.IsDir() && zpf::leads_back(scan.base, text, target.dev, target.ino)) {
        leave(i, text, ZPFM_ERR_LINK_BACK);
        continue;
      }
      if (scan.confined) {
        std::error_code unresolved;
        const auto real = zpf::os::canonical(text, unresolved).string();
        std::string inside = zpf::os::canonical(scan.base, unresolved).string();
        if (inside.empty() || inside.back() != '/')
          inside += '/';
        if (unresolved || real.compare(0, inside.size(), inside) != 0) {
          leave(i, text, ZPFM_ERR_UNSAFE_LINK);
          continue;
        }
      }
      CDirItem &item = items.Items[i];
      if (!target.IsDir())
        items.Stat.FilesSize += target.Size - item.Size;
      else {
        items.Stat.NumFiles--;
        items.Stat.FilesSize -= item.Size;
        items.Stat.NumDirs++;
      }
      item.Copy_From_FileInfoBase(target);
      if (target.IsDir()) {
        // Entered as upstream enters a folder: each entry as it is (a link
        // in it is followed in turn). A folder that cannot be listed is kept
        // without its contents, and listed.
        std::vector<std::string> names;
        if (const int error = zpf::list_names(text.c_str(), names, true))
          leave(UINT_MAX, text, zpf::read_result(error));
        FStringVector entries;
        for (const auto &name : names)
          entries.Add(zpf::os::fstring(name));
        if (!entries.IsEmpty())
          RINOK(items.EnumerateItems2(path + FCHAR_PATH_SEPARATOR, items.GetLogPath(i) + WCHAR_PATH_SEPARATOR,
                                      entries, nullptr))
      }
    }
    // The creation time is the birth time where the system gives one; a file
    // without one keeps upstream's, its inode change time (the scan's include
    // lists it when the creation time is to be stored).
    timespec birth{};
    if (zpf::path_birthtime(text.c_str(), birth, scan.follow))
      items.Items[i].CTime = {birth.tv_sec, birth.tv_nsec};
    std::error_code unread;
    // Out of memory examining the item ends the operation: it is never taken
    // for a file that is no link.
    const auto own = [&] {
      const auto status = zpf::os::symlink_status(text, unread);
      zpf::os::ends_on_out_of_memory(unread);
      return status;
    };
    if (!scan.include(text))
      leftOut.push_back(i);
    else if (!scan.follow && zpf::os::is_symlink(own())) {
      // Match upstream POSIX SetLinkInfo/GetStream: link target bytes are
      // the entry data, with the lstat mode already carried by CDirItem.
      const auto target = zpf::os::read_symlink_bytes(text, unread).native();
      if (unread) {
        // A link that cannot be read is left out with its reason.
        leave(i, text, zpf::read_result(unread.value()));
        continue;
      }
      CDirItem &item = items.Items[i];
      item.ReparseData.CopyFrom((const Byte *)target.data(), target.size());
      item.Size = target.size();
    }
  }
  for (unsigned n = unsigned(leftOut.size()); n > 0; --n)
    if (leftOut[n - 1] != UINT_MAX)
      items.Items.Delete(leftOut[n - 1]);
  if (items.Items.IsEmpty())
    scan.noInputs();
  // Full and absolute paths name each item by its whole path, without or with
  // its leading '/', as upstream's censor does for each path given to it. The
  // scan prefix (zpf_agent_scan_prefix) gives an item of the folder its path;
  // an item of a folder below it (Flat View, "sub/a.txt") is named from its
  // own folder, as are the items inside it.
  if (zpfArchiveScan->pathMode) {
    std::map<std::string, int> prefixes;
    for (unsigned i = 0; i < items.Items.Size(); ++i) {
      auto path = std::filesystem::path(zpf::os::text(items.GetPhyPath(i)));
      if (zpfArchiveScan->pathMode == 1)
        path = path.relative_path();
      if (zpf::wide(path.string()) == items.GetLogPath(i))
        continue;
      auto folder = path.parent_path().string();
      int parent = -1;
      if (!folder.empty()) {
        if (folder.back() != '/')
          folder += '/';
        const auto known = prefixes.find(folder);
        parent = known != prefixes.end() ? known->second
                                         : prefixes[folder] = int(items.AddPrefix(-1, -1, zpf::wide(folder)));
      }
      items.Items[i].LogParent = parent;
    }
  }
  return S_OK;
} catch (...) {
  if (!zpfArchiveScan->failure)
    zpfArchiveScan->failure = std::current_exception();
  return zpf::com_exception();
}

void zpf_agent_scan_configure(CArchiveUpdateCallback *callback) {
  callback->StoreSymLinks = zpfArchiveScan != nullptr;
  if (!zpfArchiveScan)
    return;
  zpfArchiveScan->update = callback;
  zpfArchiveScan->updateHold = static_cast<IArchiveUpdateCallback2 *>(callback);
  callback->StoreHardLinks = zpfArchiveScan->hardLinks;
  callback->PreserveATime = zpfArchiveScan->preserveATime;
  // -stl: the newest modification time of the files read, as upstream's
  // update asks the callback for it (UI/Common/Update.cpp).
  callback->Need_LatestMTime = zpfArchiveScan->latestTime;
  // POSIX: shared readers, stable-input validation before publication.
  callback->ShareForWrite = true;
}

namespace {
// What must outlive every stream that may still call it: kept reachable for
// the life of the process, never destroyed.
void keepForProcess(IUnknown *object) {
  struct Kept {
    std::mutex lock;
    std::vector<IUnknown *> objects;
  };
  static Kept *const kept = new Kept;
  const std::lock_guard<std::mutex> hold(kept->lock);
  kept->objects.push_back(object);
}
} // namespace

HRESULT zpf_agent_scan_pairs(const CDirItems &dirItems, const CObjectVector<CArcItem> &arcItems,
                             const CRecordVector<CUpdatePair2> &pairs) {
  if (!zpfArchiveScan || !zpfArchiveScan->latestTime)
    return S_OK;
  // Upstream's -stl (UI/Common/Update.cpp): an item from disk that is read or
  // unchanged gives its time, else an item kept from the archive its own.
  FOR_VECTOR(i, pairs) {
    const CUpdatePair2 &pair = pairs[i];
    if (pair.DirIndex >= 0 && (pair.NewProps || pair.IsSameTime))
      zpfArchiveScan->later(dirItems.Items[(unsigned)pair.DirIndex].MTime);
    else if (pair.UseArcProps && pair.ArcIndex >= 0 && arcItems[(unsigned)pair.ArcIndex].MTime.Def) {
      CFiTime time;
      arcItems[(unsigned)pair.ArcIndex].MTime.Write_To_FiTime(time);
      zpfArchiveScan->later(time);
    }
  }
  return S_OK;
}

FStringVector zpf_agent_scan_open_inputs(ZpfArchiveScan &scan) {
  CArchiveUpdateCallback *const update = scan.update;
  scan.update = nullptr;
  // The newest modification time of the files the update read (-stl).
  if (update && scan.latestTime && update->LatestMTime_Defined)
    scan.later(update->LatestMTime);
  if (!update || update->AreAllFilesClosed()) {
    scan.updateHold.Release();
    return {};
  }
  // ZPF: upstream frees the update callback under an open input. An input
  // still open calls the callback when it goes (CInFileStream::~CInFileStream):
  // the callback is kept for the life of the process instead, which only a
  // handler that keeps its input reaches. The hold is left before anything
  // is allocated, so the callback stays alive when keeping or listing fails
  // for want of memory.
  IUnknown *const callback = scan.updateHold.Detach();
  keepForProcess(callback);
  return update->_openFiles_Paths;
}

// ZPF: the same correction on every exit of the scan: an update that failed
// or threw before its open inputs were taken, and CopyFrom, which takes none.
// A callback an input still holds is kept, never released under it.
ZpfArchiveScan::~ZpfArchiveScan() {
  if (!update || update->AreAllFilesClosed())
    return;
  IUnknown *const callback = updateHold.Detach();
  // A destructor ends no operation: listing it can fail only for want of
  // memory or with a broken mutex, and then the callback, already detached,
  // is kept all the same; only the leak check's list lacks it.
  try {
    keepForProcess(callback);
  } catch (...) {
  }
}

void zpf_agent_set_current_times(CDirItem &item) {
  NWindows::NTime::GetCurUtc_FiTime(item.CTime);
  item.ATime = item.CTime;
  item.MTime = item.CTime;
}

// The internal-codecs build holds the table in g_CodecsRef (Agent.cpp); an
// external-codecs build would also have to release the loaded libraries.
#ifdef Z7_EXTERNAL_CODECS
#error zpf_agent_drop_codecs covers the internal-codecs build only
#endif
extern CMyComPtr<IUnknown> g_CodecsRef;
void zpf_agent_drop_codecs() throw() {
  g_CodecsRef.Release();
  g_CodecsObj = nullptr;
}

void zpf_agent_compare_read(HRESULT first, HRESULT second) {
  if (first == E_OUTOFMEMORY || second == E_OUTOFMEMORY)
    throw std::bad_alloc();
}

Int32 zpf_agent_compare_failed() throw() {
  // Called only in CompareItems' catch, so the failure is the one handled.
  // GetUInt64Prop (Size, Packed Size, CRC) throws 111233443 when the
  // handler's GetProperty fails, which handlers do only through COM_TRY_END,
  // for want of memory: kept as that, so the sort says out of memory.
  try {
    throw;
  } catch (int thrown) {
    if (thrown != 111233443)
      return zpf::compare_failed();
    try {
      throw std::bad_alloc();
    } catch (...) {
      return zpf::compare_failed();
    }
  } catch (...) {
    return zpf::compare_failed();
  }
}
