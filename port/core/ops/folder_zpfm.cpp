#include "../os/ustring_text.hpp"
#include "../os/native_stat.hpp"
#include "../os/system_result.hpp"
#include "../os/folder_walk.hpp"
#include "../os/native_io.hpp"
#include "exception_barrier.hpp"
#include "../models/text.hpp"
#include "password_retry.hpp"
// port/core/ops/folder_zpfm.cpp — folder operations across the flat-C seam.
//
// What lives here:
//   - the five zpfm_folder_* exports, all implemented for real;
//   - ZpfmFsFolder: the POSIX filesystem provider, a real IFolderFolder so both
//     providers answer the same inner interface (the inner data contract
//     is the real interfaces) — enumeration via vendor NFile::NFind::CEnumerator,
//     attributes via Get_WinAttribPosix_From_PosixMode, times via
//     NWindows::NFile::NTime (the UI/Agent pattern: upstream-provided POSIX-capable
//     equivalents only, no vendor file touched);
//   - the archive provider path: OpenFolderFile (a seam the project's tests prove) + a
//     component-wise descent through IFolderFolder::BindToFolder — vendor code
//     does the archive work, this file only classifies paths and converts props;
//   - zpf_folder_caps_probe(): the live derivation of ZPFM_CAP_FS_FOLDER (enumerate
//     "/") and ZPFM_CAP_FOLDER_OPEN (open a 22-byte empty-ZIP EOCD through the real
//     agent via vendor CBufInStream). No literals: a broken layer clears its bit.
//
// Rules implemented here are those stated in port/abi/zpfm.h: virtual Volumes or absolute paths,
// no "."/".." components, trailing '/' stripped, directory > file-as-archive >
// not-found classification, folders owned by their context.

#include <fcntl.h>
#include <new>
#include <unistd.h>
#include <string.h>
#include <wchar.h>
#include <algorithm>
#include <memory>
#include <utility>
#include <vector>
#include <fstream>
#include <filesystem>
#include "../../../vendor/7zip/CPP/7zip/Common/FileStreams.h"
#include "../os/volumes_zpfm.h"
#include "volume_streams.hpp"
#include "../../../vendor/7zip/CPP/Windows/System.h"

#include "../../../vendor/7zip/CPP/Common/Common.h" // upstream StdAfx.h is just Common/Common.h
#include "../../../vendor/7zip/CPP/Common/Defs.h"   // MyCompare (FS comparator)

#include "../../../vendor/7zip/CPP/Common/MyCom.h"
#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"

#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariantConv.h"
#include "../../../vendor/7zip/CPP/Windows/FileFind.h"
#include "../../../vendor/7zip/CPP/Windows/TimeUtils.h"

#include "../../../vendor/7zip/CPP/7zip/IStream.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/7zip/Common/StreamObjects.h"

#include "../../../vendor/7zip/CPP/7zip/UI/Agent/Agent.h"
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/IFolder.h"

#include "../../../vendor/7zip/CPP/7zip/IPassword.h"
#include "../../abi/zpfm.h"
#include "zpf_folder.h"
#include "archive_identity.hpp"
#include "../models/metadata.hpp"
#ifdef __linux__
#include <sys/sysmacros.h>
#endif
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/TextPairs.h"
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/flat/zpfm_flat.h"

#define ZPFM_EXPORT_API extern "C" __attribute__((visibility("default")))

namespace NFind = NWindows::NFile::NFind;
using NWindows::NCOM::CPropVariant;

// ---------------------------------------------------------------------------
// ZpfmFolder — the opaque handle (struct definition lives in zpf_folder.h
// so sort_zpfm.cpp can reach Folder/Sort)
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// ZpfmFsFolder — filesystem provider, minimal real IFolderFolder
//
// BindToFolder/BindToParentFolder answer E_NOTIMPL on purpose: navigation across
// the seam is path-based (ZPFM_FOLDER_PROP_PARENT + zpfm_folder_open), the flat
// seam has no bind operation, so this in-core E_NOTIMPL can never surface as a
// silent UI stub. Version 2 load order is raw codepoint order (sort_zpfm.cpp owns collation).
// Answers IFolderCompare with a port copy of vendor CFSFolder::CompareItems
// (FSFolder.cpp:694-795): NAME natural, EXT natural from the last dot, numeric
// SIZE/ATTRS, time compares, IS_DIR dir-first; props the vendor switch has no arm
// for — PATH, PACKED_SIZE, CRC, PREFIX — compare equal (their default `return 0`
// arm), letting the comparator chain fall through to NAME and then load order.
// ---------------------------------------------------------------------------

// A folder's columns in upstream's order (FSFolder.cpp kProps, with 7zpfm's
// Link in the place of its raw NtReparse), then the ones 7zpfm adds. Prefix is
// listed in Flat View only, as upstream's GetNumberOfProperties lists it.
static constexpr PROPID kZpfFsProps[] = {
    kpidName,        kpidSize,     kpidMTime,   kpidCTime,       kpidATime,      kpidChangeTime,
    kpidAttrib,      kpidPackSize, kpidINode,   kpidLinks,       kpidComment,    kpidNumSubDirs,
    kpidNumSubFiles, kpidPrefix,   kpidSymLink, kpidPath,        kpidIsDir,      kpidExtension,
    kpidPosixAttrib, kpidUserId,   kpidGroupId, kpidDeviceMajor, kpidDeviceMinor};
static constexpr UInt32 kZpfFsPrefixIndex = 13;
static_assert(kZpfFsProps[kZpfFsPrefixIndex] == kpidPrefix, "kZpfFsPrefixIndex");
// Volumes: upstream's drive list (FSDrives.cpp kProps), then 7zpfm's Path.
static const PROPID kZpfVolumeProps[] = {kpidName,        kpidTotalSize,  kpidFreeSpace,
                                         kpidType,        kpidVolumeName, kpidFileSystem,
                                         kpidClusterSize, kpidPath,       kpidIsDir};

// A listed entry, made once and kept as made: a folder holds each by pointer,
// so neither a listing's growth nor a sort copies one (upstream's strings
// have no move), and Tree view's staging shares them. DetailsKnown is false
// for an entry whose details cannot be read (a folder without search
// permission lists names it cannot stat): it shows its name and the type the
// listing gave, and nothing else. Wide is its name converted once, as fs2us
// converts it: what the sorts by Name, Path Prefix and Type compare.
struct ZpfmFsItem : NFind::CFileInfo {
  bool DetailsKnown;
  UString Wide;
  ZpfmFsItem(const NFind::CFileInfo &fi, bool known = true)
      : NFind::CFileInfo(fi), DetailsKnown(known), Wide(fs2us(fi.Name)) {}
};
using ZpfmFsItems = std::vector<std::shared_ptr<const ZpfmFsItem>>;
Z7_CLASS_IMP_COM_2(ZpfmFsFolder, IFolderFolder, IFolderCompare)
struct Metadata {
  bool loaded = false, counted = false;
  bool held = false; // SweepMetadata's mark: an item listed now has it
  HRESULT result = S_OK;
  struct stat st{};
  std::string link;
  UInt64 files = 0, dirs = 0, size = 0;
};
// The details of the items read (ReadMetadata), in blocks of kMetadataBlock
// made as the reads reach them, so a folder keeps details only for the items
// read. _metadataAt holds each item's place in the blocks, counted from 1, or
// 0 before its first read; it is made at the first read, 4 bytes an item. A
// place never moves, so the details ReadMetadata gives stay where they are
// while their item is listed. The blocks, the index and the free places keep
// their room across listings. Tree view's staging shares places between the
// listing it makes and the one it keeps to put back; its next change frees
// those no item listed then has (SweepMetadata).
// ponytail: a folder's first read makes a whole block, about 50 KB, however
// few its items; if that matters, size a first block by the listing.
static constexpr UInt32 kMetadataBlock = 256;
std::vector<UInt32> _metadataAt;
std::vector<std::unique_ptr<Metadata[]>> _metadataBlocks;
std::vector<UInt32> _metadataFree; // places SweepMetadata freed
UInt32 _metadataUsed = 0;          // places handed out, the free ones among them
Metadata &MetadataAt(UInt32 place) const {
  return _metadataBlocks[(place - 1) / kMetadataBlock][(place - 1) % kMetadataBlock];
}
// Every item listed again: no item has details read.
void ClearMetadata() {
  _metadataAt.clear();
  _metadataFree.clear();
  _metadataUsed = 0;
}
void SweepMetadata();
// ReadMetadata's path, in the system's bytes and in text, kept for its room.
std::string _statNative, _statPath;
CPairsStorage _comments;
bool _commentsLoaded = false;
HRESULT _commentsResult = S_OK;
Metadata &ReadMetadata(UInt32 i);
// An item's metadata once its folder's totals are counted (Scan), else null:
// looked up, never added.
const Metadata *Counted(UInt32 i) const {
  if (i >= _metadataAt.size() || !_metadataAt[i])
    return nullptr;
  const Metadata &m = MetadataAt(_metadataAt[i]);
  return m.counted ? &m : nullptr;
}
HRESULT ReadComments();
// CompareItems' Path Prefix texts, kept for their room (folderOf).
UString _prefix1, _prefix2;
// GetProperty's Comment, kept for its room.
UString _comment;
bool _volumes = false;
FString _pathRaw;   // absolute, no trailing '/', except the root "/"
FString _dirPrefix; // _pathRaw plus trailing '/' for opendir (root is "/")
ZpfmFsItems _items; // by raw name bytes (Tree view: each folder's so, depth first)
std::vector<zpf::VolumeDetails> _volumeDetails; // Volumes: one per item
public:
bool Flat = false;
bool Tree = false; // Tree view: Flat View's names, without its Path Prefix column
int64_t (*Cancel)(void *) = nullptr;
void *CancelData = nullptr;
ZpfmFsFolder() {
}
// Lists the folder prefix names below this one ("" for this one, else ending
// in '/') into out, each named by its path below this one, in raw name order.
// A folder that cannot be listed at all says why; one whose listing fails
// part way keeps the rows read so far, unless memory ran out (E_OUTOFMEMORY).
HRESULT ListFolder(const FString &prefix, ZpfmFsItems &out);
// Flat View: the subfolders below the rows listed, then every row in raw name
// order.
HRESULT ListBelow();
friend class ZpfFsTreeSource;
void SetVolumes() {
  _volumes = true;
  _pathRaw = ZPFM_PATH_VOLUMES;
}
void SetPath(const FString &pathRaw); // stores _pathRaw/_dirPrefix
UInt64 LegacySize(UInt32 item) const {
  return _items[item]->Size;
}
bool DetailsKnown(UInt32 item) const {
  return _items[item]->DetailsKnown;
}
// Name or Path as GetProperty gives it, in text, written over out (a string
// the caller keeps for its room): zpfm_folder_get_item_prop's, without a BSTR.
void NameText(UInt32 item, PROPID propID, std::string &out) const;
int64_t Scan(int64_t item, const ZpfmReadCallbacks *cb);
HRESULT Load() {
  return LoadItems();
} // public window on the private interface method
// Flat View of the folder this one has listed: its rows are the top level's,
// and the subfolders below them are listed now.
HRESULT LoadFlat() {
  Flat = true;
  ClearMetadata();
  return ListBelow();
}
}
;

// An item's own name, and the folders above it below the panel's folder, in
// its converted name (ZpfmFsItem::Wide): its parts are the name's parts
// converted, as upstream's UTF-8 decoding never takes a '/' or a '.' into
// another character, nor makes one. The folders are copied into into, a
// string kept for its room, as upstream's CAgentFolder keeps _temp1 and
// _temp2 for ComparePrefixes.
static const wchar_t *leafOf(const UString &name) {
  return name.Ptr(unsigned(name.ReverseFind_PathSepar() + 1));
}
static const wchar_t *folderOf(const UString &name, UString &into) {
  const int slash = name.ReverseFind_PathSepar();
  into.SetFrom(name, slash < 0 ? 0 : unsigned(slash));
  return into;
}

void ZpfmFsFolder::SetPath(const FString &pathRaw) {
  _pathRaw = pathRaw;
  _dirPrefix = pathRaw;
  if (!_dirPrefix.IsEmpty() && _dirPrefix[_dirPrefix.Len() - 1] != '/')
    _dirPrefix += '/';
}

Z7_COM7F_IMF(ZpfmFsFolder::LoadItems()) try {
  _items.clear();
  ClearMetadata();
  _comments.Clear();
  _commentsLoaded = false;
  _commentsResult = S_OK;
  _volumeDetails.clear();
  if (_volumes) {
    // A mount table that cannot be read says why (EMFILE, EACCES, ...).
    std::vector<zpf::VolumeRecord> volumes;
    errno = 0;
    if (!zpf::mounted_volumes(volumes))
      return HRESULT_FROM_WIN32(errno ? errno : EIO);
#ifdef __APPLE__
    const std::vector<std::pair<std::string, std::string>> labels;
#else
    const auto labels = zpf::volume_labels();
#endif
    _items.reserve(volumes.size());
    _volumeDetails.reserve(volumes.size());
    for (const auto &volume : volumes) {
      NFind::CFileInfo fi;
      const FString path = zpf::os::fstring(volume.path);
      // A network volume is listed as the mount table gives it, unread: a
      // stat would wait on a server that stopped answering. A local one's
      // stat that ran out of memory ends the listing; any other failure
      // leaves the volume out.
      if (zpf::remote_volume(volume)) {
        fi.mode = S_IFDIR;
      } else if (!fi.Find(path)) {
        if (errno == ENOMEM)
          return E_OUTOFMEMORY;
        continue;
      } else if (!fi.IsDir()) {
        continue;
      }
      // In this provider NAME is the mount path; PATH is its absolute reopen identity.
      fi.Name = path;
      // Both lists grow together: their room is had before the first volume.
      auto details = zpf::volume_details(volume, labels);
      _items.push_back(std::make_shared<ZpfmFsItem>(fi));
      _volumeDetails.push_back(std::move(details));
    }
    return S_OK;
  }
  // Each folder is listed as upstream's LoadSubItems lists it.
  const HRESULT h = ListFolder(FString(), _items);
  return h != S_OK || !Flat ? h : ListBelow();
} catch (...) {
  return zpf::com_exception();
}

// Flat View walks the subfolders breadth first and keeps going past one that
// cannot be listed (its own row stays), as upstream's flat mode; a cancel or
// running out of memory ends it. Links are not followed; relative names keep
// duplicate basenames apart.
HRESULT ZpfmFsFolder::ListBelow() {
  std::vector<FString> folders;
  size_t first = 0;
  for (size_t at = 0;; at++) {
    for (size_t i = first; i < _items.size(); ++i)
      if (_items[i]->DetailsKnown && _items[i]->IsDir())
        folders.push_back(_items[i]->Name + "/");
    if (at == folders.size())
      break;
    first = _items.size();
    const HRESULT h = ListFolder(folders[at], _items);
    if (h == E_ABORT || h == E_OUTOFMEMORY)
      return h;
  }
  std::sort(_items.begin(), _items.end(),
            [](const auto &a, const auto &b) { return strcmp(a->Name.Ptr(), b->Name.Ptr()) < 0; });
  return S_OK;
}

// A listing or a metadata read that failed with error: running out of memory
// is E_OUTOFMEMORY, whichever call it was.
static HRESULT zpf_read_failure(int error) {
  return error == ENOMEM ? E_OUTOFMEMORY : HRESULT_FROM_WIN32(error ? error : EIO);
}

// The scenario adapters' seam (zpf_navigation_listing_fault): empty in the
// application. Every listing of that folder fails with that errno.
static struct {
  dev_t dev;
  ino_t ino;
  int error;
} zpfListingFault{};

extern "C" void zpf_navigation_listing_fault(const char *folder, int64_t error) {
  struct stat st{};
  if (!folder || zpf::os::stat(folder, &st)) {
    zpfListingFault = {};
    return;
  }
  zpfListingFault = {st.st_dev, st.st_ino, int(error)};
}

HRESULT ZpfmFsFolder::ListFolder(const FString &prefix, ZpfmFsItems &out) {
  const size_t first = out.size();
  if (zpfListingFault.error) {
    struct stat st{};
    if (!zpf::os::stat(zpf::os::text(_dirPrefix + prefix).c_str(), &st) && st.st_dev == zpfListingFault.dev &&
        st.st_ino == zpfListingFault.ino)
      return zpf_read_failure(zpfListingFault.error);
  }
  NFind::CEnumerator enumerator;
  enumerator.SetDirPrefix(_dirPrefix + prefix);
  NFind::CDirEntry de;
  NFind::CFileInfo fi; // every entry's, its name's room kept from one to the next
  bool listed = false;
  for (;;) {
    if (Cancel && Cancel(CancelData))
      return E_ABORT;
    bool found = false;
    if (!enumerator.Next(de, found)) {
      if (!listed || errno == ENOMEM)
        return zpf_read_failure(errno);
      break;
    }
    if (!found)
      break;
    listed = true;
    if (de.IsDots())
      continue;
    bool known = true;
    if (!enumerator.Fill_FileInfo(de, fi, false /* lstat semantics */)) {
      if (errno == ENOENT)
        continue; // entry vanished mid-list: an honest skip, never a phantom row
      if (errno == ENOMEM)
        return E_OUTOFMEMORY;
      // Listed, but its details cannot be read: shown by name, never hidden.
      fi.ClearBase();
      fi.mode = de.Type == DT_DIR ? S_IFDIR : 0;
      known = false;
    }
    fi.Name = prefix;
    fi.Name += de.Name;
    out.push_back(std::make_shared<ZpfmFsItem>(fi, known));
  }
  std::sort(out.begin() + first, out.end(),
            [](const auto &a, const auto &b) { return strcmp(a->Name.Ptr(), b->Name.Ptr()) < 0; });
  return S_OK;
}

// Metadata is cached per loaded item. One non-following stat, never a tree scan.
// A failure keeps the system's reason. Kept only once read: a read that runs
// out of memory is tried again, never cached as an empty answer.
ZpfmFsFolder::Metadata &ZpfmFsFolder::ReadMetadata(UInt32 i) {
  if (i >= _metadataAt.size()) {
    _metadataAt.resize(_items.size());
    _metadataBlocks.reserve((_items.size() + kMetadataBlock - 1) / kMetadataBlock);
  }
  if (!_metadataAt[i]) {
    if (!_metadataFree.empty()) {
      _metadataAt[i] = _metadataFree.back();
      _metadataFree.pop_back();
    } else {
      // A block is made when the places reach it; one kept from an earlier
      // listing is used again.
      if (_metadataUsed / kMetadataBlock == _metadataBlocks.size())
        _metadataBlocks.push_back(std::make_unique<Metadata[]>(kMetadataBlock));
      _metadataAt[i] = ++_metadataUsed;
    }
    MetadataAt(_metadataAt[i]) = Metadata();
  }
  auto &m = MetadataAt(_metadataAt[i]);
  if (m.loaded)
    return m;
  m.result = S_OK;
  const AString &name = _items[i]->Name;
  _statNative.assign(_dirPrefix.Ptr(), _dirPrefix.Len()).append(name.Ptr(), name.Len());
  zpf::os::assign_text(_statNative.data(), _statNative.size(), _statPath);
  const std::string &path = _statPath;
  if (zpf::os::lstat(path.c_str(), &m.st)) {
    m.result = zpf_read_failure(errno);
    m.loaded = m.result != E_OUTOFMEMORY;
    return m;
  }
  if (S_ISLNK(m.st.st_mode)) {
    std::error_code ec;
    m.link = zpf::os::read_symlink(path, ec).string();
    if (ec) {
      m.result = zpf_read_failure(
          ec.category() == std::generic_category() || ec.category() == std::system_category() ? ec.value()
                                                                                              : EIO);
      if (m.result == E_OUTOFMEMORY)
        return m;
    }
  }
  m.loaded = true;
  return m;
}
// Frees the places no item listed now has: those of the items Tree view's
// last change dropped, or read for a change it put back. Only Tree view's
// next change calls it, when no other listing holds a place.
void ZpfmFsFolder::SweepMetadata() {
  _metadataFree.reserve(_metadataUsed);
  _metadataFree.clear();
  for (const UInt32 place : _metadataAt)
    if (place)
      MetadataAt(place).held = true;
  for (UInt32 place = 1; place <= _metadataUsed; ++place) {
    Metadata &m = MetadataAt(place);
    if (m.held)
      m.held = false;
    else
      _metadataFree.push_back(place);
  }
}
// Kept only once read, as ReadMetadata: a load that runs out of memory is
// tried again, never cached as "no comments".
HRESULT ZpfmFsFolder::ReadComments() {
  if (_commentsLoaded)
    return _commentsResult;
  const auto known = [&](HRESULT h) {
    _commentsLoaded = true;
    return _commentsResult = h;
  };
  _comments.Clear();
  const auto path = zpf::os::text(_dirPrefix) + "descript.ion";
  struct stat st{};
  // A comment file that cannot be read means no comments, as upstream's
  // LoadComments treats it, and the folder lists as it is: a link, a file
  // too large, one that cannot be opened. Comment says why it cannot change
  // one (zpf_mutate_comment_set). Running out of descriptors or memory is
  // said, and tried again.
  if (zpf::os::lstat(path.c_str(), &st)) {
    const int error = errno;
    if (error == ENOMEM)
      return E_OUTOFMEMORY;
    if (error == EMFILE || error == ENFILE)
      return HRESULT_FROM_WIN32(error);
    return known(S_OK);
  }
  if (!S_ISREG(st.st_mode) || st.st_size < 0 || st.st_size >= (1 << 28))
    return known(S_OK);
  std::string bytes;
  if (!zpf::read_whole_file(path.c_str(), bytes, 1 << 28, O_NOFOLLOW | O_NONBLOCK)) {
    if (errno == ENOMEM)
      return E_OUTOFMEMORY;
    if (errno == EMFILE || errno == ENFILE)
      return HRESULT_FROM_WIN32(errno);
    return known(S_OK);
  }
  // descript.ion holds the system's bytes for its names, read as upstream reads them.
  if (!_comments.ReadFromString(zpf::wide_bytes(AString(bytes.c_str()))))
    _comments.Clear();
  return known(S_OK);
}
int64_t ZpfmFsFolder::Scan(int64_t item, const ZpfmReadCallbacks *cb) {
  if (_volumes)
    return ZPFM_ERR_NOT_SUPPORTED;
  if ((uint64_t)item >= _items.size())
    return ZPFM_ERR_INVALID_ARG;
  auto &m = ReadMetadata(item);
  if (m.result != S_OK)
    return zpf_listing_result(m.result);
  if (!S_ISDIR(m.st.st_mode))
    return ZPFM_ERR_NOT_SUPPORTED;
  UInt64 size = 0, files = 0, dirs = 0;
  const auto path = zpf::os::text(_dirPrefix + _items[item]->Name);
  struct stat before{}, after{};
  if (zpf::os::lstat(path.c_str(), &before))
    return zpf::read_result();
  if (!S_ISDIR(before.st_mode))
    return ZPFM_ERR_CHANGED;
  // As upstream's CFsFolderStat::Enumerate: links are not followed, a folder
  // that cannot be listed counts with nothing in it, and an item that cannot
  // be examined is left out. Running out of descriptors or memory stops it.
  // Iterative, with a bounded number of descriptors (zpf::FolderChain).
  zpf::WalkFd top{zpf::os::open(path.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
  if (top.fd < 0)
    return zpf::read_result();
  struct Level {
    std::vector<std::string> names;
    size_t next = 0;
  };
  std::vector<Level> levels(1);
  if (const int error = zpf::list_names(top.fd, levels[0].names))
    return zpf::read_result(error);
  zpf::FolderChain chain(top.fd);
  while (!levels.empty()) {
    auto &level = levels.back();
    if (level.next == level.names.size()) {
      levels.pop_back();
      if (!levels.empty())
        if (const int error = chain.leave())
          return error == ESTALE ? ZPFM_ERR_CHANGED : zpf::read_result(error);
      continue;
    }
    const std::string name = level.names[level.next++];
    if (cb && cb->progress && cb->progress(cb->user, files + dirs, -1, size, -1))
      return ZPFM_ERR_ABORTED;
    struct stat st{};
    if (zpf::os::fstatat(chain.fd(), name.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
      if (const auto limit = zpf::limit_result(errno))
        return limit;
      continue;
    }
    if (!S_ISDIR(st.st_mode)) {
      ++files;
      size += st.st_size;
      continue;
    }
    ++dirs;
    int error = chain.enter(name.c_str(), &st);
    Level inside;
    if (!error) {
      error = zpf::list_names(chain.fd(), inside.names);
      levels.push_back(std::move(inside));
    }
    if (const auto limit = zpf::limit_result(error))
      return limit;
  }
  if (cb && cb->progress && cb->progress(cb->user, files + dirs, files + dirs, size, size))
    return ZPFM_ERR_ABORTED;
  if (zpf::os::lstat(path.c_str(), &after) || before.st_dev != after.st_dev ||
      before.st_ino != after.st_ino || zpf::stat_mtime(before).tv_sec != zpf::stat_mtime(after).tv_sec ||
      zpf::stat_mtime(before).tv_nsec != zpf::stat_mtime(after).tv_nsec)
    return ZPFM_ERR_CHANGED;
  m.counted = true;
  m.files = files;
  m.dirs = dirs;
  m.size = size;
  return ZPFM_OK;
}
int64_t zpf_fs_metadata_scan(ZpfmFolder *f, int64_t item, const ZpfmReadCallbacks *cb) {
  auto fs = dynamic_cast<ZpfmFsFolder *>((IFolderFolder *)f->Folder);
  return fs ? fs->Scan(item, cb) : ZPFM_ERR_NOT_SUPPORTED;
}

Z7_COM7F_IMF(ZpfmFsFolder::GetNumberOfItems(UInt32 *numItems)) try {
  if (!numItems)
    return E_INVALIDARG;
  *numItems = (UInt32)_items.size();
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}

namespace {
// Upstream's drive types (FSDrives.cpp kDriveTypes), in the user's language.
std::string volumeKindText(zpf::VolumeKind kind) {
  const zpf::Text t = zpf::user_text();
  switch (kind) {
  case zpf::VolumeKind::Removable:
    return t(ZPF_TEXT("Removable"));
  case zpf::VolumeKind::Fixed:
    return t(ZPF_TEXT("Fixed"));
  case zpf::VolumeKind::Remote:
    return t(ZPF_TEXT("Remote"));
  case zpf::VolumeKind::CdRom:
    return t(ZPF_TEXT("CD-ROM"));
  case zpf::VolumeKind::RamDisk:
    return t(ZPF_TEXT("RAM disk"));
  default:
    return t(ZPF_TEXT("Unknown"));
  }
}
} // namespace

Z7_COM7F_IMF(ZpfmFsFolder::GetProperty(UInt32 itemIndex, PROPID propID, PROPVARIANT *value)) try {
  if (!value)
    return E_INVALIDARG;
  if (itemIndex >= (UInt32)_items.size())
    return E_INVALIDARG;
  const NFind::CFileInfo &fi = *_items[itemIndex];
  const UString &wide = _items[itemIndex]->Wide; // fi.Name converted
  CPropVariant pv;
  if (_volumes) {
    // As upstream's drive list (FSDrives.cpp GetProperty); its type words
    // localised.
    const zpf::VolumeDetails &d = _volumeDetails[itemIndex];
    switch (propID) {
    case kpidName:
    case kpidPath:
      pv = wide;
      break;
    case kpidIsDir:
      pv = true;
      break;
    case kpidTotalSize:
      if (d.sized)
        pv = (UInt64)d.total;
      break;
    case kpidFreeSpace:
      if (d.sized)
        pv = (UInt64)d.free;
      break;
    case kpidClusterSize:
      if (d.sized)
        pv = (UInt64)d.cluster;
      break;
    case kpidType:
      pv = zpf::wide(volumeKindText(d.kind));
      break;
    case kpidVolumeName:
      if (!d.label.empty())
        pv = zpf::wide(d.label);
      break;
    case kpidFileSystem:
      if (!d.file_system.empty())
        pv = zpf::wide(d.file_system);
      break;
    default:
      break;
    }
    return pv.Detach(value); // directory stat size/times are not volume metadata
  }
  if (!_items[itemIndex]->DetailsKnown && propID != kpidName && propID != kpidPath && propID != kpidPrefix &&
      propID != kpidIsDir && propID != kpidExtension && propID != kpidComment)
    return pv.Detach(value); // nothing is known beyond its name and type
  switch (propID) {
  case kpidName:
    if (Flat)
      pv = leafOf(wide);
    else
      pv = wide;
    break;
  case kpidPath:
    pv = wide;
    break;
  case kpidPrefix:
    if (Flat) {
      const unsigned n = unsigned(wide.ReverseFind_PathSepar() + 1);
      wmemcpy(pv.AllocBstr(n), wide, n);
    }
    break;
  case kpidIsDir:
    pv = fi.IsDir();
    break;
  case kpidSize:
    if (!fi.IsDir())
      pv = fi.Size;
    else if (const Metadata *m = Counted(itemIndex))
      pv = m->size;
    break;
  case kpidNumSubDirs:
  case kpidNumSubFiles:
    if (const Metadata *m = fi.IsDir() ? Counted(itemIndex) : nullptr)
      pv = propID == kpidNumSubDirs ? m->dirs : m->files;
    break;
  case kpidComment: {
    const auto r = ReadComments();
    if (r != S_OK)
      return r;
    if (_comments.GetValue(wide, _comment)) {
      const int pos = _comment.Find((wchar_t)4);
      if (pos >= 0)
        _comment.DeleteFrom(pos);
      pv = _comment;
    }
    break;
  }
  case kpidPosixAttrib:
    pv = (UInt32)fi.GetPosixAttrib();
    break;
  case kpidChangeTime:
  case kpidPackSize:
  case kpidINode:
  case kpidLinks:
  case kpidUserId:
  case kpidGroupId:
  case kpidSymLink:
  case kpidDeviceMajor:
  case kpidDeviceMinor: {
    const auto &m = ReadMetadata(itemIndex);
    if (m.result != S_OK)
      return m.result;
    switch (propID) {
    case kpidChangeTime:
      PropVariant_SetFrom_FiTime(pv, zpf::stat_ctime(m.st));
      break;
    case kpidPackSize:
      if (!fi.IsDir())
        pv = (UInt64)m.st.st_blocks * 512;
      break;
    case kpidINode:
      pv = (UInt64)m.st.st_ino;
      break;
    case kpidLinks:
      pv = (UInt32)m.st.st_nlink;
      break;
    case kpidUserId:
      pv = (UInt32)m.st.st_uid;
      break;
    case kpidGroupId:
      pv = (UInt32)m.st.st_gid;
      break;
    case kpidSymLink:
      if (S_ISLNK(m.st.st_mode))
        pv = zpf::wide(m.link);
      break;
    case kpidDeviceMajor:
      if (S_ISCHR(m.st.st_mode) || S_ISBLK(m.st.st_mode))
        pv = (UInt32)major(m.st.st_rdev);
      break;
    case kpidDeviceMinor:
      if (S_ISCHR(m.st.st_mode) || S_ISBLK(m.st.st_mode))
        pv = (UInt32)minor(m.st.st_rdev);
      break;
    }
    break;
  }
  case kpidAttrib:
    pv = fi.GetWinAttrib(); // Get_WinAttribPosix_From_PosixMode inside
    break;
  case kpidCTime:
    if (fi.CTime.tv_sec || fi.CTime.tv_nsec)
      PropVariant_SetFrom_FiTime(pv, fi.CTime);
    break;
  case kpidATime:
    if (fi.ATime.tv_sec || fi.ATime.tv_nsec)
      PropVariant_SetFrom_FiTime(pv, fi.ATime);
    break;
  case kpidMTime:
    if (fi.MTime.tv_sec || fi.MTime.tv_nsec)
      PropVariant_SetFrom_FiTime(pv, fi.MTime);
    break;
  case kpidExtension: {
    const wchar_t *name = leafOf(wide);
    const wchar_t *dot = wcsrchr(name, L'.');
    if (dot && dot[1] && dot != name)
      pv = dot + 1;
    break;
  }
  default:
    break; // VT_EMPTY: honest absence
  }
  return pv.Detach(value);
} catch (...) {
  return zpf::com_exception();
}

void ZpfmFsFolder::NameText(UInt32 item, PROPID propID, std::string &out) const {
  const UString &wide = _items[item]->Wide;
  if (propID == kpidName && Flat && !_volumes) {
    out.clear();
    zpf::append_utf8(out, leafOf(wide));
  } else {
    zpf::assign_utf8(out, wide);
  }
}

Z7_COM7F_IMF(ZpfmFsFolder::BindToFolder(UInt32 /* index */, IFolderFolder **resultFolder)) try {
  if (resultFolder)
    *resultFolder = NULL;
  return E_NOTIMPL; // see file note: FS navigation is path-based across the seam
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfmFsFolder::BindToFolder(const wchar_t * /* name */, IFolderFolder **resultFolder)) try {
  if (resultFolder)
    *resultFolder = NULL;
  return E_NOTIMPL;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfmFsFolder::BindToParentFolder(IFolderFolder **resultFolder)) try {
  if (resultFolder)
    *resultFolder = NULL;
  return E_NOTIMPL;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfmFsFolder::GetNumberOfProperties(UInt32 *numProperties)) try {
  if (!numProperties)
    return E_INVALIDARG;
  *numProperties = _volumes ? (UInt32)Z7_ARRAY_SIZE(kZpfVolumeProps)
                            : (UInt32)Z7_ARRAY_SIZE(kZpfFsProps) - (Flat && !Tree ? 0 : 1);
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfmFsFolder::GetPropertyInfo(UInt32 index, BSTR *name, PROPID *propID, VARTYPE *varType)) try {
  if (!_volumes && !(Flat && !Tree) && index >= kZpfFsPrefixIndex)
    ++index;
  if (index >= (_volumes ? (UInt32)Z7_ARRAY_SIZE(kZpfVolumeProps) : (UInt32)Z7_ARRAY_SIZE(kZpfFsProps)))
    return E_INVALIDARG;
  const PROPID id = _volumes ? kZpfVolumeProps[index] : kZpfFsProps[index];
  if (name)
    *name = NULL;
  if (propID)
    *propID = id;
  if (varType)
    *varType = k7z_PROPID_To_VARTYPE[(unsigned)id];
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfmFsFolder::GetFolderProperty(PROPID propID, PROPVARIANT *value)) try {
  if (!value)
    return E_INVALIDARG;
  CPropVariant pv;
  switch (propID) {
  case kpidType:
    pv = _volumes ? L"FSDrives" : L"FSFolder";
    break;
  case kpidPath:
    pv = fs2us(_pathRaw);
    break;
  case kpidIsDir:
    pv = true;
    break;
  case kpidReadOnly:
    if (_volumes)
      pv = true; // the virtual list itself cannot be modified
    break;
  default:
    break;
  }
  return pv.Detach(value);
} catch (...) {
  return zpf::com_exception();
}

// Port copy of vendor CFSFolder::CompareItems (FSFolder.cpp:694-795). The
// vendor switch has no arm for PATH / PACKED_SIZE / CRC and ends in `return 0`;
// arms kept here compare equal for the same reason (FS items carry no such value:
// vendor comment "PackSize can be undefined here"). Times are kept as struct
// timespec in this provider, so the vendor CompareFileTime becomes an exact
// tv_sec/tv_nsec compare — the same order on the same data.
static int zpf_cmp_ts(const struct timespec &a, const struct timespec &b) {
  if (a.tv_sec != b.tv_sec)
    return (a.tv_sec < b.tv_sec) ? -1 : 1;
  if (a.tv_nsec != b.tv_nsec)
    return (a.tv_nsec < b.tv_nsec) ? -1 : 1;
  return 0;
}

Z7_COM7F_IMF2(Int32, ZpfmFsFolder::CompareItems(UInt32 index1, UInt32 index2, PROPID propID,
                                                Int32 /* propIsRaw */)) try {
  const ZpfmFsItem &fi1 = *_items[index1];
  const ZpfmFsItem &fi2 = *_items[index2];
  if (_volumes && propID != kpidName && propID != kpidPath) {
    // As the panel compares values (CPropVariant::Compare): numbers by value,
    // text as it is; a value that is not there first.
    const zpf::VolumeDetails &a = _volumeDetails[index1], &b = _volumeDetails[index2];
    auto number = [](uint64_t x, uint64_t y) {
      return x < y ? -1 : x > y ? 1 : 0;
    };
    // Text as the panel compares it without case (MyStringCompareNoCase).
    auto text = [](const std::string &x, const std::string &y) {
      const int c = MyStringCompareNoCase(zpf::wide(x), zpf::wide(y));
      return c < 0 ? -1 : c > 0 ? 1 : 0;
    };
    switch (propID) {
    case kpidTotalSize:
      return a.sized != b.sized ? (a.sized ? 1 : -1) : number(a.total, b.total);
    case kpidFreeSpace:
      return a.sized != b.sized ? (a.sized ? 1 : -1) : number(a.free, b.free);
    case kpidClusterSize:
      return a.sized != b.sized ? (a.sized ? 1 : -1) : number(a.cluster, b.cluster);
    case kpidType:
      return text(volumeKindText(a.kind), volumeKindText(b.kind));
    case kpidVolumeName:
      return text(a.label, b.label);
    case kpidFileSystem:
      return text(a.file_system, b.file_system);
    default:
      return 0;
    }
  }
  switch (propID) {
  case kpidName:
    return CompareFileNames_ForFolderList(Flat ? leafOf(fi1.Wide) : fi1.Wide.Ptr(),
                                          Flat ? leafOf(fi2.Wide) : fi2.Wide.Ptr());
  case kpidSize: {
    const Metadata *a = Counted(index1), *b = Counted(index2);
    const auto size1 = fi1.IsDir() && a ? a->size : fi1.Size;
    const auto size2 = fi2.IsDir() && b ? b->size : fi2.Size;
    return MyCompare(size1, size2);
  }
  case kpidAttrib:
    return MyCompare(fi1.GetWinAttrib(), fi2.GetWinAttrib());
  case kpidCTime:
    return zpf_cmp_ts(fi1.CTime, fi2.CTime);
  case kpidATime:
    return zpf_cmp_ts(fi1.ATime, fi2.ATime);
  case kpidMTime:
    return zpf_cmp_ts(fi1.MTime, fi2.MTime);
  case kpidIsDir: {
    const bool d1 = fi1.IsDir();
    const bool d2 = fi2.IsDir();
    if (d1 == d2)
      return 0;
    return d1 ? -1 : 1;
  }
  case kpidPrefix:
    if (Flat)
      return CompareFileNames_ForFolderList(folderOf(fi1.Wide, _prefix1), folderOf(fi2.Wide, _prefix2));
    return 0;
  case kpidExtension: {
    // vendor GetExtensionPtr: substring at the last '.', else end of name
    const wchar_t *d1 = wcsrchr(leafOf(fi1.Wide), L'.');
    const wchar_t *d2 = wcsrchr(leafOf(fi2.Wide), L'.');
    return CompareFileNames_ForFolderList(d1 ? d1 + 1 : L"", d2 ? d2 + 1 : L"");
  }
  case kpidChangeTime:
  case kpidPackSize:
  case kpidINode:
  case kpidLinks:
  case kpidUserId:
  case kpidGroupId:
  case kpidSymLink:
  case kpidPosixAttrib:
  case kpidDeviceMajor:
  case kpidDeviceMinor:
  case kpidNumSubDirs:
  case kpidNumSubFiles:
  case kpidComment: {
    // A value not read for want of memory or descriptors is read again later,
    // as the item's own (comments once descriptors are free): it stops the
    // sort with its reason rather than give the sort two orders. A failure
    // that is kept compares as no value, as upstream's.
    const auto read = [&](UInt32 index, CPropVariant &value) {
      const HRESULT h = GetProperty(index, propID, &value);
      if (h == E_OUTOFMEMORY || h == HRESULT_FROM_WIN32(EMFILE) || h == HRESULT_FROM_WIN32(ENFILE))
        throw int64_t(zpf_map_hresult(h));
    };
    CPropVariant a, b;
    read(index1, a);
    read(index2, b);
    if (a.vt != b.vt)
      return MyCompare(a.vt, b.vt);
    if (a.vt == VT_BSTR)
      return MyStringCompareNoCase(a.bstrVal, b.bstrVal);
    return a.Compare(b);
  }
  default:
    return 0; // vendor default arm
  }
} catch (...) {
  return zpf::compare_failed();
}

// ---------------------------------------------------------------------------
// path helpers (POSIX: FChar == char, so path bytes are UTF-8 directly)
// ---------------------------------------------------------------------------

// Validates and canonicalises. Returns false on INVALID_ARG conditions:
// not absolute, empty component ("//"), "." or ".." component. On success
// canonical holds the path with a trailing '/' stripped (root "/" kept).
// given: a path the user gave, whose empty components the open's walk takes
// (zpf_folder_open_impl).
static bool zpf_path_validate(const char *path, AString &canonical, std::vector<AString> &comps,
                              bool given = false) {
  if (!path || !path[0] || path[0] != '/')
    return false;
  AString p(path);
  if (p.Len() > 1 && p[p.Len() - 1] == '/')
    p.DeleteFrom(p.Len() - 1); // strip one trailing '/' ("/" itself is kept)
  comps.clear();
  if (p == "/") {
    canonical = "/"; // the root: no components; canonical must stay "/" not ""
    return true;
  }
  unsigned start = 1; // skip the leading '/'
  for (;;) {
    const int sep = p.Find('/', start);
    AString comp;
    if (sep < 0)
      comp = p.Ptr() + start;
    else
      comp = p.Mid(start, (unsigned)sep - start);
    if (comp.IsEmpty() && !given)
      return false; // "//" or trailing slash residue: not canonical in version 2
    if (comp == "." || comp == "..")
      return false;
    comps.push_back(comp);
    if (sep < 0)
      break;
    start = (unsigned)sep + 1;
  }
  canonical.Empty();
  for (size_t i = 0; i < comps.size(); i++) {
    canonical += '/';
    canonical += comps[i];
  }
  if (canonical.IsEmpty())
    canonical = "/";
  return true;
}

static AString zpf_prefix(const std::vector<AString> &comps, size_t n) {
  AString s;
  for (size_t i = 0; i < n; i++) {
    s += '/';
    s += comps[i];
  }
  if (s.IsEmpty())
    s = "/";
  return s;
}

// Parent of a filesystem path: "/a/b" -> "/a", "/a" -> "/", "/" -> none.
static bool zpf_fs_parent(const AString &path, AString &parent) {
  if (path == "/")
    return false;
  const int sep = path.ReverseFind('/');
  if (sep <= 0)
    parent = "/";
  else
    parent = path.Left((unsigned)sep);
  return true;
}

static void zpf_ctx_msg_path(ZpfmCtx *ctx, const char *prefix, const AString &path) {
  ctx->MessageSource = prefix;
  ctx->MessageHasArgument = true;
  ctx->MessageArgument = path;
  ctx->Message = zpf::Text{}(prefix, path.Ptr()).c_str();
  // Keep legacy source output and structured argument; never parse path bytes.
}

// ---------------------------------------------------------------------------
// open implementation
// ---------------------------------------------------------------------------

// A listing failure carries its errno: the folder cannot be read, is gone, or
// could not be read to the end; so does a metadata read's (zpf_folder.h).
ZpfmResult zpf_listing_result(HRESULT h) {
  const HRESULT errnoFacility = (HRESULT)(0x80000000u | (MY_FACILITY_WRes << 16));
  if ((h & (HRESULT)0xFFFF0000u) == errnoFacility)
    return zpf::read_result(h & 0xFFFF);
  return zpf_map_hresult(h);
}

// The caller's progress callback, given, is asked before each entry and
// cancels the listing: a Flat View open's (zpf_flat_open, navigation_zpfm.cpp).
static ZpfmResult zpf_folder_open_fs(ZpfmFolder *f /* not yet registered */, const ZpfmReadCallbacks *cb) {
  CMyComPtr2_Create<IFolderFolder, ZpfmFsFolder> fs;
  fs->SetPath(zpf::os::fstring(f->Path.Ptr()));
  if (cb && cb->progress) {
    fs->Cancel = [](void *p) -> int64_t {
      const auto *c = static_cast<const ZpfmReadCallbacks *>(p);
      return c->progress(c->user, -1, -1, -1, -1) ? 1 : 0;
    };
    fs->CancelData = const_cast<ZpfmReadCallbacks *>(cb);
  }
  const HRESULT h = fs->Load();
  fs->Cancel = nullptr;
  fs->CancelData = nullptr;
  if (h != S_OK)
    return zpf_listing_result(h);
  f->Folder = fs.Interface();
  f->Provider = ZPFM_PROVIDER_FS;
  return ZPFM_OK;
}

// Callback objects belong to one synchronous open, never to the context.
Z7_CLASS_IMP_COM_5(ZpfReadCallback, IProgress, IArchiveOpenCallback, ICryptoGetTextPassword,
                   IArchiveOpenVolumeCallback, IArchiveOpenSetSubArchiveName)
public:
std::filesystem::path volumePath;
// While a handler opens an archive held in the outer one (a Split's joined
// data, for example), that level sees only the item's name and no volumes, as
// with upstream's COpenCallbackImp. Reset for each open.
bool subArchiveMode = false;
UString subArchiveName;
ZpfReadSourceIdentity *sources = nullptr; // synchronous open-owned snapshot
// The volumes of the archive being opened; each volume's stream shares them.
std::shared_ptr<ZpfVolumeSet> volumes;
// Where a volume that fails when it is opened again or read is recorded: the
// context's, for whatever reads the archive later.
std::shared_ptr<ZpfVolumeFailure> volumeFailure;
// The names of the volumes the handler opened, as upstream's COpenCallbackImp
// records them (FileNames_WasUsed).
UStringVector openedVolumes;
// A volume that could not be opened, and why.
std::string failedVolume;
int failedErrno = 0;
const ZpfmReadCallbacks *cb = NULL;
int64_t error = ZPFM_OK;
bool asked = false; // a password was asked for
// The level's kept password, given without asking (an identity's reopen).
std::shared_ptr<zpf::KeptPassword> kept;
// The last answer the caller's question gave, for a fresh open to keep.
std::string answer;
bool answered = false;
~ZpfReadCallback() {
  zpf::wipe(answer);
}
int64_t tf = -1, tb = -1, cf = -1, cbytes = -1;
static int64_t value(const UInt64 *p) {
  return !p ? -1 : (*p > INT64_MAX ? INT64_MAX : (int64_t)*p);
}
HRESULT Report() {
  if (const int64_t now = sources ? sources->check() : ZPFM_OK) {
    error = now;
    return E_ABORT;
  }
  if (error != ZPFM_OK)
    return E_ABORT;
  const bool cancelled = cb && cb->progress && cb->progress(cb->user, tf, tb, cf, cbytes);
  if (const int64_t now = sources ? sources->check() : ZPFM_OK) {
    error = now;
    return E_ABORT;
  }
  if (cancelled) {
    error = ZPFM_ERR_ABORTED;
    return E_ABORT;
  }
  return S_OK;
}
// An exception in one of these throw() methods: its reason is the open's, and
// the open stops.
HRESULT Caught() noexcept {
  if (error == ZPFM_OK)
    error = zpf::abi_exception();
  return E_ABORT;
}
}
;
Z7_COM7F_IMF(ZpfReadCallback::SetSubArchiveName(const wchar_t *name)) try {
  subArchiveMode = true;
  subArchiveName = name;
  return S_OK;
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::GetProperty(PROPID id, PROPVARIANT *value)) try {
  CPropVariant prop;
  if (subArchiveMode) {
    if (id == kpidName)
      prop = subArchiveName;
  } else if (id == kpidName)
    prop = zpf::wide(volumePath.filename().string());
  else if (id == kpidSize) {
    std::error_code ec;
    auto size = zpf::os::file_size(volumePath, ec);
    if (!ec)
      prop = (UInt64)size;
  } else if (id == kpidIsDir)
    prop = false;
  return prop.Detach(value);
} catch (...) {
  return Caught();
}
// A volume name upstream's IsSafePath accepts: relative, never above the
// archive's folder, and naming something inside it. '\\' is an ordinary
// character, as it is on POSIX.
static bool zpf_volume_name_safe(const std::string &name) {
  if (name.empty() || name[0] == '/')
    return false;
  int level = 0;
  for (size_t start = 0; start <= name.size();) {
    size_t end = name.find('/', start);
    if (end == std::string::npos)
      end = name.size();
    const auto part = name.substr(start, end - start);
    if (part == "..") {
      if (--level < 0)
        return false;
    } else if (!part.empty() && part != ".")
      level++;
    start = end + 1;
  }
  return level > 0;
}
Z7_COM7F_IMF(ZpfReadCallback::GetStream(const wchar_t *name, IInStream **out)) try {
  *out = nullptr;
  if (subArchiveMode)
    return S_FALSE;
  const std::string raw = zpf::utf8(name);
  if (!zpf_volume_name_safe(raw))
    return S_FALSE;
  const auto path = (volumePath.parent_path() / raw).lexically_normal();
  // Observe before callbacks or I/O, the link and what it leads to; even an
  // absent probe affects the view if a volume appears on a later reopen.
  if (sources && !sources->probe(path.string())) {
    error = ZPFM_ERR_CHANGED;
    return E_ABORT;
  }
  RINOK(Report())
  // What the volume needs is allocated before its descriptor is opened, which
  // the set then owns.
  if (!volumes)
    volumes = std::make_shared<ZpfVolumeSet>(NWindows::NSystem::Get_File_OPEN_MAX_Reduced_for_3_tasks(),
                                             volumeFailure);
  CMyComPtr2_Create<IInStream, ZpfVolumeStream> stream;
  const std::string volume = path.string();
  // A link is followed, as upstream's Find_FollowLink follows it, and what
  // opens must be a regular file; one that is absent ends the set. A volume
  // that cannot be opened, a FIFO or device too (never opened, native_io.hpp),
  // stops the open and says why.
  const int fd = zpf::os::open_preserving_atime(volume.c_str(), O_RDONLY | O_NONBLOCK, 0, false);
  if (fd < 0) {
    const int error = errno;
    if (error == ENOENT || error == ENOTDIR || error == ELOOP)
      return S_FALSE;
    failedVolume = volume;
    failedErrno = error;
    return HRESULT_FROM_WIN32(error);
  }
  struct stat st{};
  if (::fstat(fd, &st) || !S_ISREG(st.st_mode)) {
    ::close(fd);
    return S_FALSE;
  }
  stream->set = volumes;
  stream->index = volumes->add(volume, fd, st);
  openedVolumes.Add(name);
  *out = stream.Interface();
  (*out)->AddRef();
  return S_OK;
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::SetTotal(UInt64 total)) try {
  tb = value(&total);
  return Report();
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::SetCompleted(const UInt64 *done)) try {
  cbytes = value(done);
  return Report();
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::SetTotal(const UInt64 *files, const UInt64 *bytes)) try {
  tf = value(files);
  tb = value(bytes);
  return Report();
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::SetCompleted(const UInt64 *files, const UInt64 *bytes)) try {
  cf = value(files);
  cbytes = value(bytes);
  return Report();
} catch (...) {
  return Caught();
}
Z7_COM7F_IMF(ZpfReadCallback::CryptoGetTextPassword(BSTR *password)) try {
  *password = NULL;
  if (error != ZPFM_OK)
    return E_ABORT;
  // The level's own reopen: the password its open was given, without asking,
  // as upstream's archive stays open with it.
  std::string known;
  if (kept && kept->getOpened(known)) {
    asked = true;
    const UString converted = zpf::wide(known);
    zpf::wipe(known);
    return StringToBstr(converted, password);
  }
  if (!cb || !cb->password) {
    error = ZPFM_ERR_NOT_SUPPORTED;
    return E_ABORT;
  }
  const char *text = NULL;
  asked = true;
  if (cb->password(cb->user, &text) != ZPFM_OK) {
    error = ZPFM_ERR_ABORTED;
    return E_ABORT;
  }
  bool valid = text != NULL;
  const unsigned char *p = (const unsigned char *)text;
  while (valid && *p) {
    unsigned c = *p++, count = 0, minimum = 0;
    if (c < 0x80)
      continue;
    if (c >= 0xc2 && c <= 0xdf) {
      c &= 31;
      count = 1;
      minimum = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      c &= 15;
      count = 2;
      minimum = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      c &= 7;
      count = 3;
      minimum = 0x10000;
    } else {
      valid = false;
      break;
    }
    while (count--) {
      if ((*p & 0xc0) != 0x80) {
        valid = false;
        break;
      }
      c = (c << 6) | (*p++ & 63);
    }
    if (c < minimum || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
      valid = false;
  }
  if (!valid) {
    error = ZPFM_ERR_INVALID_ARG;
    return E_ABORT;
  }
  const UString converted = zpf::wide(text);
  if (zpf::utf8(converted) != text) {
    error = ZPFM_ERR_INVALID_ARG;
    return E_ABORT;
  }
  answer = text;
  answered = true;
  return StringToBstr(converted, password);
} catch (...) {
  return Caught();
}

// Open prefix (a file known to exist) as an archive root folder.
static ZpfmResult zpf_folder_open_archive(ZpfmCtx *ctx, const AString &arcPath,
                                          CMyComPtr<IFolderFolder> &folderOut, ZpfReadCallback *callback,
                                          const UString &format) {
  CMyComPtr2_Create<IFolderManager, CArchiveFolderManager> fm;
  CMyComPtr<IFolderManager> fmIf = fm.Interface();
  CMyComPtr<IFolderFolder> folder;
  const UString upath = zpf::wide(arcPath.Ptr());
  callback->volumePath = arcPath.Ptr();
  callback->subArchiveMode = false;
  callback->volumes.reset();
  callback->openedVolumes.Clear();
  callback->failedVolume.clear();
  callback->failedErrno = 0;
  if (!ctx->VolumeFailure)
    ctx->VolumeFailure = std::make_shared<ZpfVolumeFailure>();
  ctx->VolumeFailure->clear();
  callback->volumeFailure = ctx->VolumeFailure;
  const HRESULT h =
      fmIf->OpenFolderFile(NULL /* inStream: open by path */, upath.Ptr(), format.Ptr(), &folder, callback);
  if (callback->error != ZPFM_OK)
    return callback->error;
  if (h == E_ABORT)
    return ZPFM_ERR_ABORTED;
  if (h != S_OK || !folder) {
    // A volume that could not be opened is named, with its reason.
    if (h != S_FALSE && callback->failedErrno) {
      zpf_ctx_msg_path(ctx, ZPF_TEXT("not an archive or unreadable: %1"),
                       AString(callback->failedVolume.c_str()));
      return zpf::read_result(callback->failedErrno);
    }
    // So is a volume of an open set that failed when it was opened again or
    // read during the open.
    std::string volume;
    if (const auto reason = ctx->VolumeFailure->take(volume)) {
      zpf_ctx_msg_path(ctx, ZPF_TEXT("not an archive or unreadable: %1"), AString(volume.c_str()));
      return reason;
    }
    // A file that cannot be opened at all reports why, and is never a format
    // miss: a FIFO or device is not supported, as upstream's open of it was
    // refused (native_io.hpp). Its reason is the whole message: "Cannot open
    // <path>: permission denied", as the start path says it.
    const int fd = zpf::os::open_preserving_atime(arcPath.Ptr(), O_RDONLY, 0, false);
    if (fd < 0)
      return zpf::read_result();
    ::close(fd);
    zpf_ctx_msg_path(ctx, ZPF_TEXT("not an archive or unreadable: %1"), arcPath);
    // Upstream gives a folder for a file it could not open when it can say
    // why: the type it was expected to be, and that type's errors.
    if (h == S_FALSE && folder)
      ctx->FailedOpen = zpf::arc_levels(folder);
    // Only a format miss permits Open's external fallback; never launch on a
    // hard error. One that says why (memory, a read) keeps its reason, as
    // upstream's HResultToMessage does, and is not a wrong password.
    if (h == S_FALSE)
      return ZPFM_ERR_NO_FORMAT;
    if (h == E_OUTOFMEMORY)
      return ZPFM_ERR_NO_MEM;
    const HRESULT errnoFacility = (HRESULT)(0x80000000u | (MY_FACILITY_WRes << 16));
    if ((h & (HRESULT)0xFFFF0000u) == errnoFacility)
      return zpf::read_result(h & 0xFFFF);
    return ZPFM_ERR_DATA;
  }
  // The archive's volumes, as upstream's CArchiveLink::Open2 lists them: a
  // volume set is not updated (Update.cpp) or changed (CanUpdate's callers).
  if (!callback->openedVolumes.IsEmpty()) {
    CMyComPtr<IArchiveFolderInternal> internal;
    CAgentFolder *agent = nullptr;
    if (folder.QueryInterface(IID_IArchiveFolderInternal, &internal) == S_OK && internal &&
        internal->GetAgentFolder(&agent) == S_OK && agent && agent->_agentSpec) {
      auto &paths = agent->_agentSpec->_archiveLink.VolumePaths;
      paths.Clear();
      paths.Add(upath);
      const auto prefix = zpf::wide(callback->volumePath.parent_path().string()) + L'/';
      FOR_VECTOR(i, callback->openedVolumes)
      paths.Add(prefix + callback->openedVolumes[i]);
    }
  }
  folderOut = folder;
  return ZPFM_OK;
}

// Descend one name into the current archive folder (must be a dir).
#include "archive_names.hpp"
static ZpfmResult zpf_folder_descend(ZpfmCtx *ctx, CMyComPtr<IFolderFolder> &folder, const AString &comp) {
  std::string raw;
  if (!zpf::archiveComponentRaw(comp.Ptr(), raw))
    return ZPFM_ERR_INVALID_ARG;
  const UString uname = zpf::wide_name(raw);
  CMyComPtr<IFolderFolder> child;
  const HRESULT h = folder->BindToFolder(uname.Ptr(), &child);
  // Out of memory ends the open as such, not as a folder that is missing.
  if (h == E_OUTOFMEMORY)
    return ZPFM_ERR_NO_MEM;
  if (h != S_OK || !child) {
    zpf_ctx_msg_path(ctx, ZPF_TEXT("no such dir inside archive: %1"), comp);
    return ZPFM_ERR_NOT_FOUND;
  }
  folder = child;
  return ZPFM_OK;
}

// A folder is never displayed in provider order: the reference FM opens a panel
// already showing its default sort (folders grouped first, NAME ascending — the
// fresh-state triple), so the order vector is materialised here, at open, and the
// seam publishes from the first get_order call exactly what a panel would paint.
// A client therefore needs no zpfm_folder_resort before first display.
// A folder until its context holds it: deleted, with its sort and selection
// state, when the open fails or throws first.
struct ZpfFolderOwner {
  ZpfmFolder *f;
  explicit ZpfFolderOwner(ZpfmFolder *folder) : f(folder) {}
  ZpfFolderOwner(const ZpfFolderOwner &) = delete;
  ZpfFolderOwner &operator=(const ZpfFolderOwner &) = delete;
  ~ZpfFolderOwner() {
    if (!f)
      return;
    delete f->Sort;
    delete f->Sel;
    delete f;
  }
  ZpfmFolder *release() { return std::exchange(f, nullptr); }
};

static ZpfmResult zpf_folder_finish_open(ZpfmCtx *ctx, ZpfmFolder *opened, ZpfmFolder **out_folder) {
  ZpfFolderOwner f(opened);
  *out_folder = NULL;
  const ZpfmResult r = zpf_sort_apply(f.f, ZPFM_SORT_ID_NAME, ZPFM_SORT_ASC, ZPFM_SORT_RAW_AUTO);
  if (r != ZPFM_OK)
    return r;
  // Every folder opens with a fresh three-way selection state (focus -1,
  // empty sets). No open ever inherits another folder's state.
  f.f->Sel = zpf_sel_new();
  if (!f.f->Sel)
    return ZPFM_ERR_NO_MEM;
  ctx->Folders.push_back(f.f);
  *out_folder = f.release();
  return ZPFM_OK;
}

// A folder that cannot be read: denied, gone, failing, or out of descriptors.
static bool zpf_unlistable(int64_t r) {
  return r == ZPFM_ERR_ACCESS || r == ZPFM_ERR_NOT_FOUND || r == ZPFM_ERR_READ ||
         r == ZPFM_ERR_TOO_MANY_FILES;
}
// A filesystem folder refreshed after it can no longer be listed: shown empty,
// as upstream's panel shows it, since its contents are no longer known.
// Unlisted holds why.
static int64_t zpf_folder_open_unlisted(ZpfmCtx *ctx, const AString &canonical, int64_t reason,
                                        ZpfmFolder **out_folder) {
  ZpfFolderOwner owned(new (std::nothrow) ZpfmFolder);
  ZpfmFolder *f = owned.f;
  if (!f)
    return ZPFM_ERR_NO_MEM;
  f->Ctx = ctx;
  f->Path = canonical;
  if (canonical == "/") {
    f->Name = "/";
    f->HasParent = true;
    f->Parent = ZPFM_PATH_VOLUMES;
  } else {
    f->Name = AString(canonical.Ptr() + canonical.ReverseFind('/') + 1);
    f->HasParent = zpf_fs_parent(canonical, f->Parent);
  }
  CMyComPtr2_Create<IFolderFolder, ZpfmFsFolder> fs;
  fs->SetPath(zpf::os::fstring(canonical.Ptr()));
  f->Folder = fs.Interface();
  f->Provider = ZPFM_PROVIDER_FS;
  f->Unlisted = reason;
  return zpf_folder_finish_open(ctx, owned.release(), out_folder);
}

// How a path is opened. STRICT: exactly, or not at all. NEAREST and START:
// as upstream's CPanel::BindToPath binds a panel to a path the user gave (see
// zpf_navigation_open). BELOW: the archive exactly, and its folders as far as
// they exist (BindToPath inside an archive a panel has open).
enum class ZpfReach {
  STRICT,
  NEAREST,
  START,
  REFRESH,
  EXACT,
  BELOW
};
static int64_t zpf_folder_open_impl(ZpfmCtx *, const char *, ZpfmFolder **, ZpfReadCallback *,
                                    const UString &, ZpfReach = ZpfReach::STRICT);

ZPFM_EXPORT_API int64_t zpf_open_abi_version(void) {
  return 1;
}
ZPFM_EXPORT_API int64_t zpf_open_format(ZpfmCtx *ctx, const char *path, const char *type,
                                        const ZpfmReadCallbacks *callbacks, ZpfmFolder **out_folder) {
  ZpfCtxUse use(ctx);
  if (out_folder)
    *out_folder = NULL;
  if (!ctx || !path || !type || !*type || !out_folder ||
      (callbacks && callbacks->struct_size != sizeof(ZpfmReadCallbacks)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const UString format = zpf::wide(type);
    CMyComPtr2_Create<IProgress, ZpfReadCallback> callback;
    callback->cb = callbacks;
    return zpf_folder_open_impl(ctx, path, out_folder, callback.operator->(), format);
  });
}

int64_t zpf_folder_open_level(ZpfmCtx *ctx, const char *path, const char *format,
                              const ZpfmReadCallbacks *callbacks,
                              const std::shared_ptr<zpf::KeptPassword> &kept, ZpfmFolder **out_folder) {
  ZpfCtxUse use(ctx);
  if (out_folder)
    *out_folder = NULL;
  if (!ctx || !path || !format || !out_folder ||
      (callbacks && callbacks->struct_size != sizeof(ZpfmReadCallbacks)))
    return ZPFM_ERR_INVALID_ARG;
  try {
    const UString type = zpf::wide(format);
    for (int pass = 0;; ++pass) {
      CMyComPtr2_Create<IProgress, ZpfReadCallback> callback;
      callback->cb = callbacks;
      const bool offered = pass == 0 && kept && kept->opened();
      if (offered)
        callback->kept = kept;
      const int64_t r = zpf_folder_open_impl(ctx, path, out_folder, callback.operator->(), type);
      if (r == ZPFM_OK) {
        ZpfmFolder *folder = *out_folder;
        if (kept && folder->OpenIdentity) {
          if (callback->answered)
            kept->setOpened(callback->answer);
          auto level = std::make_shared<ZpfOperationIdentity>(*folder->OpenIdentity);
          level->password = kept;
          folder->OpenIdentity = std::move(level);
        }
        return r;
      }
      if (!offered || !callback->asked || !zpf::password_open_failure(r))
        return r;
    }
  } catch (const std::bad_alloc &) {
    if (*out_folder) {
      zpfm_folder_close(ctx, *out_folder);
      *out_folder = NULL;
    }
    return ZPFM_ERR_NO_MEM;
  } catch (...) {
    return zpf::abi_exception();
  }
}

ZPFM_EXPORT_API int64_t zpfm_folder_open_with_callbacks(ZpfmCtx *ctx, const char *path,
                                                        const ZpfmReadCallbacks *callbacks,
                                                        ZpfmFolder **out_folder) {
  ZpfCtxUse use(ctx);
  if (out_folder)
    *out_folder = NULL;
  if (!ctx || !path || !out_folder || (callbacks && callbacks->struct_size != sizeof(ZpfmReadCallbacks)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    CMyComPtr2_Create<IProgress, ZpfReadCallback> callback;
    callback->cb = callbacks;
    return zpf_folder_open_impl(ctx, path, out_folder, callback.operator->(), UString());
  });
}

extern "C" int64_t zpf_navigation_open(ZpfmCtx *ctx, const char *path, int64_t mode,
                                       const ZpfmReadCallbacks *callbacks, ZpfmFolder **out_folder) {
  ZpfCtxUse use(ctx);
  if (out_folder)
    *out_folder = NULL;
  if (!ctx || !path || !out_folder ||
      (mode != ZPF_NAVIGATION_NEAREST && mode != ZPF_NAVIGATION_START && mode != ZPF_NAVIGATION_REFRESH &&
       mode != ZPF_NAVIGATION_EXACT) ||
      (callbacks && callbacks->struct_size != sizeof(ZpfmReadCallbacks)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    CMyComPtr2_Create<IProgress, ZpfReadCallback> callback;
    callback->cb = callbacks;
    return zpf_folder_open_impl(ctx, path, out_folder, callback.operator->(), UString(),
                                mode == ZPF_NAVIGATION_START     ? ZpfReach::START
                                : mode == ZPF_NAVIGATION_REFRESH ? ZpfReach::REFRESH
                                : mode == ZPF_NAVIGATION_EXACT   ? ZpfReach::EXACT
                                                                 : ZpfReach::NEAREST);
  });
}

ZPFM_EXPORT_API int64_t zpfm_folder_open(ZpfmCtx *ctx, const char *path, ZpfmFolder **out_folder) {
  ZpfCtxUse use(ctx);
  return zpfm_folder_open_with_callbacks(ctx, path, NULL, out_folder);
}

// The first n parts of comps name a folder on disk that cannot be listed, which
// does not bind: as upstream's BindToPath, after BindToFolder fails
// (CFSFolder::Init), binds the path a part at a time from the root, the deepest
// folder all of whose parts list opens, without a word. A part that cannot be
// listed for another reason (I/O, descriptors, memory) is said.
static int64_t zpf_folder_open_bound(ZpfmCtx *ctx, const std::vector<AString> &comps, size_t n,
                                     ZpfmFolder **out_folder, ZpfReadCallback *callback,
                                     const UString &format) {
  size_t bound = 0;
  while (bound + 1 < n) {
    const AString part = zpf_prefix(comps, bound + 1);
    const int fd = zpf::os::open(part.Ptr(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) {
      const int error = errno;
      if (error == EACCES || error == EPERM || error == ENOENT || error == ENOTDIR)
        break;
      zpf_ctx_msg_path(ctx, ZPF_TEXT("cannot enumerate directory: %1"), part);
      return zpf::read_result(error);
    }
    ::close(fd);
    bound++;
  }
  return zpf_folder_open_impl(ctx, zpf_prefix(comps, bound).Ptr(), out_folder, callback, format);
}

static int64_t zpf_folder_open_impl(ZpfmCtx *ctx, const char *path, ZpfmFolder **out_folder,
                                    ZpfReadCallback *callback, const UString &format, ZpfReach reach) {
  // Each open says only its own failure.
  if (ctx) {
    ctx->FailedOpen.clear();
    ctx->Message.Empty();
    ctx->MessageSource = nullptr;
    ctx->MessageHasArgument = false;
    ctx->MessageArgument.Empty();
  }
  if (!ctx || !path || !out_folder)
    return ZPFM_ERR_INVALID_ARG;
  *out_folder = NULL;
  const bool nearest = (reach == ZpfReach::NEAREST || reach == ZpfReach::START) && format.IsEmpty();
  const bool refresh = reach == ZpfReach::REFRESH && format.IsEmpty();

  if (strcmp(path, ZPFM_PATH_VOLUMES) == 0) {
    if (callback->Report() != S_OK)
      return callback->error;
    if (!format.IsEmpty())
      return ZPFM_ERR_NOT_SUPPORTED;
    ZpfFolderOwner owned(new (std::nothrow) ZpfmFolder);
    ZpfmFolder *f = owned.f;
    if (!f)
      return ZPFM_ERR_NO_MEM;
    f->Ctx = ctx;
    f->Path = ZPFM_PATH_VOLUMES;
    f->Name = "Volumes";
    f->HasParent = false;
    f->Provider = ZPFM_PROVIDER_VOLUMES;
    f->Sort = NULL;
    f->Sel = NULL;
    CMyComPtr2_Create<IFolderFolder, ZpfmFsFolder> volumes;
    volumes->SetVolumes();
    const HRESULT h = volumes->Load();
    if (h != S_OK) {
      ctx->MessageSource = ZPF_TEXT("cannot enumerate mounted volumes");
      ctx->MessageHasArgument = false;
      ctx->MessageArgument.Empty();
      ctx->Message = ctx->MessageSource;
      return zpf_listing_result(h);
    }
    f->Folder = volumes.Interface();
    return zpf_folder_finish_open(ctx, owned.release(), out_folder);
  }

  AString canonical;
  std::vector<AString> comps;
  // A path the user gave names the archive's members as they are (below).
  const bool given = reach == ZpfReach::NEAREST || reach == ZpfReach::START || reach == ZpfReach::EXACT;
  if (!zpf_path_validate(path, canonical, comps, given)) {
    zpf_ctx_msg_path(ctx, ZPF_TEXT("path must be absolute without . or .. components: %1"), AString(path));
    return ZPFM_ERR_INVALID_ARG;
  }

  // classify: walk components, longest existing prefix decides the shape.
  // (An existing dir before the end simply means the full path does not exist;
  // the post-loop branch classifies with the actual prefix info.)
  if (comps.empty()) {
    if (callback->Report() != S_OK)
      return callback->error;
    if (!format.IsEmpty())
      return ZPFM_ERR_NOT_SUPPORTED;
    // canonical is the filesystem root "/": directory by definition
    ZpfFolderOwner owned(new (std::nothrow) ZpfmFolder);
    ZpfmFolder *f = owned.f;
    if (!f)
      return ZPFM_ERR_NO_MEM;
    f->Ctx = ctx;
    f->Path = canonical;
    f->Name = "/";
    f->HasParent = true;
    f->Parent = ZPFM_PATH_VOLUMES; // virtual parent above the filesystem root
    f->Sort = NULL;                // materialised at open
    f->Sel = NULL;                 // fresh tri-state at open
    const ZpfmResult r = zpf_folder_open_fs(f, callback->cb);
    if (r != ZPFM_OK) {
      if (refresh && zpf_unlistable(r))
        return zpf_folder_open_unlisted(ctx, canonical, r, out_folder);
      zpf_ctx_msg_path(ctx, ZPF_TEXT("cannot enumerate directory: %1"), canonical);
      return r;
    }
    return zpf_folder_finish_open(ctx, owned.release(), out_folder);
  }
  size_t n = 0;
  bool belowFolder = true; // the components so far name a folder ("/" first)
  while (n < comps.size()) {
    // In a path the user gave, a repeated '/' below a folder is one, as the
    // system takes it; right after a file it is the archive's branch of names
    // stored with a leading '/', as upstream's BindToPath binds the empty
    // name there (BindToFolder("")).
    if (comps[n].IsEmpty()) {
      if (!belowFolder)
        break;
      comps.erase(comps.begin() + (std::ptrdiff_t)n);
      continue;
    }
    const AString probe_prefix = zpf_prefix(comps, n + 1);
    NFind::CFileInfo fi0;
    if (!fi0.Find(zpf::os::fstring(probe_prefix.Ptr()))) {
      // A part that cannot be examined is not where an archive's path
      // starts: its reason, not "no such file" (upstream's Find leaves the
      // system's errno). The nearest folder above, and Refresh, take their
      // own way below (as 7zFM opens a saved folder: a folder that cannot be
      // read gives way to the deepest folder above it).
      const int error = errno;
      if (error != ENOENT && error != ENOTDIR && !nearest && !refresh) {
        zpf_ctx_msg_path(ctx, ZPF_TEXT("cannot enumerate directory: %1"), canonical);
        return zpf::read_result(error);
      }
      break;
    }
    if (given) {
      NFind::CFileInfo target;
      belowFolder =
          fi0.IsDir() || (fi0.IsPosixLink() && target.Find_FollowLink(zpf::os::fstring(probe_prefix.Ptr())) &&
                          target.IsDir());
    }
    n++;
  }
  if (given) {
    // A path ending with '/' after the archive's branch names what comes
    // before it ("a.tar/dir//" is "a.tar/dir").
    if (comps.size() > n + 1 && comps.back().IsEmpty())
      comps.pop_back();
    // An empty component anywhere else names nothing: the path ends before
    // it, as upstream's walk stops there; an exact open fails.
    for (size_t i = n + (n < comps.size() && comps[n].IsEmpty() ? 1 : 0); i < comps.size(); i++)
      if (comps[i].IsEmpty()) {
        if (!nearest) {
          zpf_ctx_msg_path(ctx, ZPF_TEXT("no such file or dir: %1"), canonical);
          return ZPFM_ERR_NOT_FOUND;
        }
        comps.resize(i);
        break;
      }
    canonical = zpf_prefix(comps, comps.size());
    if (comps.empty())
      return zpf_folder_open_impl(ctx, "/", out_folder, callback, format);
  }
  // n == number of leading components whose join exists
  if (n == 0) {
    if (nearest)
      return zpf_folder_open_impl(ctx, "/", out_folder, callback, format);
    zpf_ctx_msg_path(ctx, ZPF_TEXT("no such file or dir: %1"), canonical);
    return ZPFM_ERR_NOT_FOUND;
  }

  const AString prefix = zpf_prefix(comps, n);
  NFind::CFileInfo fi;
  const bool exists = fi.Find(zpf::os::fstring(prefix.Ptr()));
  if (!exists) {
    const int error = errno;
    if (error != ENOENT && error != ENOTDIR) {
      zpf_ctx_msg_path(ctx, ZPF_TEXT("cannot enumerate directory: %1"), canonical);
      return zpf::read_result(error);
    }
    zpf_ctx_msg_path(ctx, ZPF_TEXT("no such file or dir: %1"), canonical);
    return ZPFM_ERR_NOT_FOUND;
  }
  // A link to a folder opens as that folder, as a link earlier in the path is
  // followed and as upstream's Find takes a folder's reparse point.
  if (fi.IsPosixLink()) {
    NFind::CFileInfo target;
    if (target.Find_FollowLink(zpf::os::fstring(prefix.Ptr())) && target.IsDir())
      fi = target;
  }

  if (fi.IsDir()) {
    if (callback->Report() != S_OK)
      return callback->error;
    if (!format.IsEmpty())
      return ZPFM_ERR_NOT_SUPPORTED;
    // whole path is a dir (n == comps.size()) -> FS folder; a shorter dir prefix
    // (n < comps.size()) means the tail does not exist.
    if (n != comps.size()) {
      if (nearest) {
        const int64_t r = zpf_folder_open_impl(ctx, prefix.Ptr(), out_folder, callback, format);
        return r == ZPFM_ERR_ACCESS ? zpf_folder_open_bound(ctx, comps, n, out_folder, callback, format) : r;
      }
      if (refresh) {
        struct stat gone{};
        const int error = zpf::os::stat(canonical.Ptr(), &gone) ? errno : ENOENT;
        return zpf_folder_open_unlisted(ctx, canonical, zpf::read_result(error), out_folder);
      }
      zpf_ctx_msg_path(ctx, ZPF_TEXT("no such file or dir: %1"), canonical);
      return ZPFM_ERR_NOT_FOUND;
    }
    ZpfFolderOwner owned(new (std::nothrow) ZpfmFolder);
    ZpfmFolder *f = owned.f;
    if (!f)
      return ZPFM_ERR_NO_MEM;
    f->Ctx = ctx;
    f->Path = canonical;
    f->HasParent = zpf_fs_parent(canonical, f->Parent);
    f->Sort = NULL; // materialised at open
    f->Sel = NULL;  // fresh tri-state at open
    {
      const int sep = canonical.ReverseFind('/');
      f->Name = AString(canonical.Ptr() + sep + 1);
      if (canonical == "/")
        f->Name = "/";
    }
    const ZpfmResult r = zpf_folder_open_fs(f, callback->cb);
    if (r != ZPFM_OK) {
      if (refresh && zpf_unlistable(r))
        return zpf_folder_open_unlisted(ctx, canonical, r, out_folder);
      if (nearest && r == ZPFM_ERR_ACCESS)
        return zpf_folder_open_bound(ctx, comps, n, out_folder, callback, format);
      zpf_ctx_msg_path(ctx, ZPF_TEXT("cannot enumerate directory: %1"), canonical);
      return r;
    }
    return zpf_folder_finish_open(ctx, owned.release(), out_folder);
  }

  // A path the user gave names the archive's members as they are; the identity
  // syntax escapes them. A typed "." or ".." is never a member of that name
  // (the path's validation refuses it before this).
  if (reach == ZpfReach::NEAREST || reach == ZpfReach::START || reach == ZpfReach::EXACT) {
    for (size_t i = n; i < comps.size(); i++)
      if (strcmp(comps[i].Ptr(), ".") != 0 && strcmp(comps[i].Ptr(), "..") != 0)
        comps[i] = AString(zpf::archiveComponent(comps[i].Ptr()).c_str());
    canonical = zpf_prefix(comps, comps.size());
  }

  // Capture before the first user callback, including all symlink resolution.
  auto identity = std::make_shared<ZpfOperationIdentity>();
  if (identity->source.capture(prefix.Ptr())) {
    identity->format = zpf::utf8(format);
    if (n < comps.size())
      identity->directory = canonical.Ptr() + prefix.Len() + 1;
  } else
    identity.reset();
  callback->sources = identity ? &identity->source : nullptr;
  // The callback can outlive this function's locals on an exception path.
  struct ResetSources {
    ZpfReadCallback *cb;
    ~ResetSources() { cb->sources = nullptr; }
  } reset{callback};
  if (callback->Report() != S_OK)
    return callback->error;

  // prefix is a regular file: it must open as an archive. Upstream shows the
  // folder of a file that does not open as one, unless it was given at startup.
  // One that fails after a password was asked fails, so that it is said.
  CMyComPtr<IFolderFolder> folder;
  {
    const ZpfmResult r = zpf_folder_open_archive(ctx, prefix, folder, callback, format);
    if (const int64_t now = identity ? identity->check() : ZPFM_OK)
      return now;
    const bool startFile = reach == ZpfReach::START && n == comps.size();
    if (nearest && !startFile && !callback->asked && (r == ZPFM_ERR_NO_FORMAT || r == ZPFM_ERR_DATA)) {
      AString parent;
      zpf_fs_parent(prefix, parent);
      return zpf_folder_open_impl(ctx, parent.Ptr(), out_folder, callback, format);
    }
    if (r != ZPFM_OK)
      return r; // ZPFM_ERR_NO_FORMAT, context message set
  }

  // descend the remaining components (dir inside archive); upstream stops at the
  // deepest one that exists
  for (size_t i = n; i < comps.size(); i++) {
    const ZpfmResult r = zpf_folder_descend(ctx, folder, comps[i]);
    if (r != ZPFM_OK && (nearest || reach == ZpfReach::BELOW) &&
        (r == ZPFM_ERR_NOT_FOUND || r == ZPFM_ERR_INVALID_ARG)) {
      comps.resize(i);
      canonical = zpf_prefix(comps, comps.size());
      if (identity) {
        if (comps.size() > n)
          identity->directory = canonical.Ptr() + prefix.Len() + 1;
        else
          identity->directory.clear();
      }
      break;
    }
    if (r != ZPFM_OK)
      return r;
  }

  ZpfFolderOwner owned(new (std::nothrow) ZpfmFolder);
  ZpfmFolder *f = owned.f;
  if (!f)
    return ZPFM_ERR_NO_MEM;
  f->Ctx = ctx;
  f->Path = canonical;
  f->Folder = folder;
  f->Inspection = !format.IsEmpty();
  if (const int64_t now = identity ? identity->check() : ZPFM_OK)
    return now;
  // The level keeps the password its open was given, for its later
  // operations (upstream's CFolderLink); a reopen of an identity keeps the
  // identity's own instead (zpf_identity_reopen).
  if (identity) {
    try {
      identity->password = std::make_shared<zpf::KeptPassword>();
      if (callback->answered)
        identity->password->setOpened(callback->answer);
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  }
  f->OpenIdentity = std::move(identity);
  f->Provider = (n == comps.size()) ? ZPFM_PROVIDER_ARCHIVE_ROOT : ZPFM_PROVIDER_ARCHIVE_INSIDE;
  f->Sort = NULL; // materialised at open
  f->Sel = NULL;  // fresh tri-state at open
  {
    const int sep = canonical.ReverseFind('/');
    f->Name = AString(canonical.Ptr() + sep + 1);
  }
  // parent: inside-archive loses its last internal component; one component left
  // means the archive file itself (reopens as the root). Root -> containing dir.
  f->HasParent = true;
  if (f->Provider == ZPFM_PROVIDER_ARCHIVE_ROOT)
    zpf_fs_parent(prefix, f->Parent); // file always has a containing dir (absolute path)
  else
    f->Parent = zpf_prefix(comps, comps.size() - 1);
  return zpf_folder_finish_open(ctx, owned.release(), out_folder);
}

// ---------------------------------------------------------------------------
// folder close / queries
// ---------------------------------------------------------------------------

extern "C" int64_t zpf_operation_identity_abi_version(void) {
  return ZPF_OPERATION_IDENTITY_ABI_VERSION;
}
extern "C" int64_t zpf_operation_identity_capture(const ZpfmFolder *folder, ZpfOperationIdentity **out) {
  ZpfCtxUse use(folder);
  if (out)
    *out = nullptr;
  if (!folder || !out)
    return ZPFM_ERR_INVALID_ARG;
  if (!folder->OpenIdentity)
    return ZPFM_ERR_NOT_SUPPORTED;
  if (const int64_t now = folder->OpenIdentity->check())
    return now;
  return zpf::entry([&]() -> int64_t {
    std::unique_ptr<ZpfOperationIdentity> captured(new ZpfOperationIdentity(*folder->OpenIdentity));
    captured->flat = folder->Flat;
    captured->tree = folder->Tree != nullptr;
    // What the view takes back is asked here, while it is open: the edited
    // copy of a member is asked about after the view may have gone
    // (zpf_external_writable), as upstream keeps IsThereReadOnlyFolder's
    // answer from the open. A state that cannot be told leaves it to the
    // write-back.
    int64_t caps = 0, reason = 0;
    const int64_t state = zpf_archive_write_state(const_cast<ZpfmFolder *>(folder), &caps, &reason);
    if (state == ZPFM_ERR_NO_MEM)
      return state;
    if (state == ZPFM_OK && !(caps & ZPF_OPERATION_MUTATION_WRITEBACK))
      captured->writebackRefusal = reason;
    *out = captured.release();
    return ZPFM_OK;
  });
}
extern "C" void zpf_operation_identity_free(ZpfOperationIdentity *identity) {
  delete identity;
}
extern "C" int64_t zpf_operation_identity_get(const ZpfOperationIdentity *identity, int64_t field,
                                              const char **out) {
  if (out)
    *out = nullptr;
  if (!identity || !out)
    return ZPFM_ERR_INVALID_ARG;
  switch (field) {
  case ZPF_OPERATION_IDENTITY_PHYSICAL: {
    auto physical = identity;
    while (physical->parent)
      physical = physical->parent.get();
    *out = physical->source.path.c_str();
    break;
  }
  case ZPF_OPERATION_IDENTITY_MEMBER:
    *out = identity->member.c_str();
    break;
  case ZPF_OPERATION_IDENTITY_DIRECTORY:
    *out = identity->directory.c_str();
    break;
  case ZPF_OPERATION_IDENTITY_FORMAT:
    *out = identity->format.c_str();
    break;
  default:
    return ZPFM_ERR_INVALID_ARG;
  }
  return ZPFM_OK;
}
extern "C" int64_t zpf_operation_identity_check(const ZpfOperationIdentity *identity) {
  if (!identity)
    return ZPFM_ERR_INVALID_ARG;
  return identity->check();
}
// An open archive folder listed flat in place, without opening it again
// (upstream's SetFlatMode).
int64_t zpf_folder_flat_in_place(ZpfmFolder *folder) {
  CMyComPtr<IFolderSetFlatMode> flat;
  auto h = folder->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat);
  if (h == S_OK && flat)
    h = flat->SetFlatMode(1);
  else
    h = E_NOTIMPL;
  if (h == S_OK)
    h = folder->Folder->LoadItems();
  int64_t r = zpf_map_hresult(h);
  folder->Flat = true;
  if (r == ZPFM_OK)
    r = zpf_sort_apply(folder, ZPFM_SORT_ID_NAME, ZPFM_TRUE, ZPFM_FALSE);
  return r;
}

// zpf_operation_identity_reopen; below: the identity's folders as far as they
// exist, the returned folder's identity naming the folder reached.
static int64_t zpf_identity_reopen(const ZpfOperationIdentity *identity, ZpfmCtx *ctx,
                                   const ZpfmReadCallbacks *callbacks, bool below, ZpfmFolder **out) {
  if (out)
    *out = nullptr;
  if (!identity || !ctx || !out || (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  if (const int64_t now = identity->check())
    return now;
  try {
    const auto path =
        identity->source.path + (identity->directory.empty() ? std::string() : "/" + identity->directory);
    const UString format = zpf::wide(identity->format);
    ZpfmFolder *folder = nullptr;
    CMyComPtr2_Create<IProgress, ZpfReadCallback> callback;
    callback->cb = callbacks;
    callback->kept = identity->password;
    // The folder opened is closed on every way out, an exception's too (Flat
    // View's sort out of memory), until it is given out.
    struct Owned {
      ZpfmCtx *ctx;
      ZpfmFolder *&folder;
      ~Owned() {
        if (folder)
          zpfm_folder_close(ctx, folder);
      }
    } owned{ctx, folder};
    const auto result = zpf_folder_open_impl(ctx, path.c_str(), &folder, callback.operator->(), format,
                                             below ? ZpfReach::BELOW : ZpfReach::STRICT);
    // Even a failed reopen must not hide a source change during a callback.
    if (const int64_t now = identity->check())
      return now;
    if (result != ZPFM_OK)
      return result;
    // Preserve parent/cache ownership and the original observations, never the
    // fresh open's snapshot. A failed mode change must not publish a folder.
    int64_t modeResult = identity->flat ? zpf_folder_flat_in_place(folder) : ZPFM_OK;
    if (const int64_t now = identity->check())
      modeResult = now;
    if (modeResult != ZPFM_OK)
      return modeResult;
    auto kept = std::make_shared<ZpfOperationIdentity>(*identity);
    if (below) {
      // The open captured the source again; the same file names the folder
      // it reached in the same syntax.
      if (!folder->OpenIdentity)
        return ZPFM_ERR_CHANGED;
      kept->directory = folder->OpenIdentity->directory;
    }
    folder->OpenIdentity = std::move(kept);
    if (identity->parent)
      folder->Inspection = true; // private read cache is not a mutation destination
    *out = std::exchange(folder, nullptr);
    return ZPFM_OK;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (...) {
    return zpf::abi_exception();
  }
}

extern "C" int64_t zpf_operation_identity_reopen(const ZpfOperationIdentity *identity, ZpfmCtx *ctx,
                                                 const ZpfmReadCallbacks *callbacks, ZpfmFolder **out) {
  ZpfCtxUse use(ctx);
  return zpf_identity_reopen(identity, ctx, callbacks, false, out);
}

// An archive row's NAME in Flat View of a tree-proxy archive (WIM, disk
// images): the names of its folders from the view's folder down, then its
// own, each as stored and escaped as one component, so a '/' inside a name
// stays inside it and two items never share a NAME. Upstream's prefix
// (kpidPrefix) writes such a '/' as '_' (NormalizeSlashes_in_FileName_for_OsPath),
// and gives a placeholder for a folder path of 4,096 characters or more
// ([LONG_PATH], GetDirPath_as_Prefix_from_Base): those rows, an
// alternate-streams root and a proxy that is not a tree keep upstream's
// prefix (false).
static bool zpf_tree_row_identity(ZpfmFolder *folder, UInt32 index, const std::string &own,
                                  std::string &out) {
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_proxy2 || !agent->_flatMode ||
      index >= agent->_items.Size())
    return false;
  const CProxyArc2 &proxy = *agent->_proxy2;
  const unsigned dirIndex = agent->_items[index].DirIndex;
  std::vector<std::string> names;
  bool alternate = false;
  if (dirIndex != agent->_proxyDirIndex) {
    if (dirIndex == k_Proxy2_AltRootDirIndex)
      return false;
    const CProxyDir2 &dir = proxy.Dirs[dirIndex];
    const CProxyDir2 &base = proxy.Dirs[agent->_proxyDirIndex];
    if (dir.ArcIndex < 0 || dir.PrefixLen - base.PrefixLen >= (1u << 12))
      return false;
    int arcIndex = dir.ArcIndex;
    for (bool first = true; arcIndex != -1 && arcIndex != base.ArcIndex; first = false) {
      const CProxyFile2 &file = proxy.Files[unsigned(arcIndex)];
      if (first && int(dirIndex) == file.AltDirIndex)
        alternate = true; // the item is a stream of that file: "file:stream"
      UString name;
      name.SetFrom(file.Name, file.NameLen);
      names.push_back(zpf::utf8_name(name));
      arcIndex = file.Parent;
    }
    if (arcIndex != base.ArcIndex)
      return false;
  }
  out.clear();
  for (auto name = names.rbegin(); name != names.rend(); ++name) {
    if (alternate && name + 1 == names.rend())
      break;
    out += zpf::archiveComponent(*name) + "/";
  }
  out += zpf::archiveComponent(alternate ? names.front() + ":" + own : own);
  return true;
}

// zpf_operation_identity_view; below as zpf_identity_reopen.
// The folder a row of identity's Flat View (or Tree view) names, below the
// identity's folder, in the identity syntax, and the tree proxy's folder it
// is. A tree-proxy archive names a row whose folder path is 4,096 characters
// or longer by upstream's placeholder ([LONG_PATH_DIR_n]/...,
// CAgentFolder::GetPrefix), which names no folder to descend; its row gives
// the path. NOT_FOUND when no row has the name or it is no folder;
// NOT_SUPPORTED when two rows have it.
static int64_t zpf_flat_row_path(const ZpfOperationIdentity *identity, ZpfmCtx *ctx,
                                 const ZpfmReadCallbacks *callbacks, const std::string &name,
                                 std::string &out, unsigned &folder) {
  ZpfOperationIdentity view(*identity);
  view.flat = true;
  ZpfmFolder *f = nullptr;
  int64_t r = zpf_identity_reopen(&view, ctx, callbacks, false, &f);
  if (r != ZPFM_OK)
    return r;
  struct Close {
    ZpfmCtx *ctx;
    ZpfmFolder *f;
    ~Close() { zpfm_folder_close(ctx, f); }
  } close{ctx, f};
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (f->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_proxy2 || !agent->_flatMode)
    return ZPFM_ERR_NOT_FOUND;
  UInt32 n = 0;
  const HRESULT h = f->Folder->GetNumberOfItems(&n);
  if (h != S_OK)
    return zpf_map_hresult(h);
  std::string text;
  int64_t found = -1;
  for (UInt32 i = 0; i < n; ++i) {
    ZpfmProp p{};
    r = zpf_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &p, text);
    if (r == ZPFM_ERR_NAME_TOO_LONG)
      continue; // a row no panel lists by name
    if (r != ZPFM_OK)
      return r;
    if (p.kind == ZPFM_KIND_STR && p.v.str && name == p.v.str) {
      if (found >= 0)
        return ZPFM_ERR_DUPLICATE_NAME; // operations name items, not rows
      found = i;
    }
  }
  if (found < 0)
    return ZPFM_ERR_NOT_FOUND;
  const CProxyItem &item = agent->_items[unsigned(found)];
  const CProxyFile2 &file = agent->_proxy2->Files[agent->_proxy2->Dirs[item.DirIndex].Items[item.Index]];
  if (!file.IsDir())
    return ZPFM_ERR_NOT_FOUND;
  // The folder's path is its row's NAME, made of the names as stored; a row
  // under upstream's placeholder takes its prefix (below).
  UString own;
  own.SetFrom(file.Name, file.NameLen);
  if (zpf_tree_row_identity(f, UInt32(found), zpf::utf8_name(own), out)) {
    folder = unsigned(file.DirIndex);
    return ZPFM_OK;
  }
  UString prefix;
  agent->_proxy2->GetDirPath_as_Prefix_from_Base(unsigned(file.DirIndex), prefix, agent->_proxyDirIndex,
                                                 unsigned(zpf::kArchiveTextMax));
  std::string raw = zpf::utf8_name(prefix);
  if (!raw.empty() && raw.back() == '/')
    raw.pop_back(); // the prefix's own separator; an empty last name stays
  out = zpf::archivePathIdentity(raw);
  folder = unsigned(file.DirIndex);
  return ZPFM_OK;
}

static int64_t zpf_identity_view(const ZpfOperationIdentity *identity, ZpfmCtx *ctx, const char *directory,
                                 int64_t flat, const ZpfmReadCallbacks *callbacks, bool below,
                                 ZpfmFolder **out) {
  if (out)
    *out = nullptr;
  if (!identity || !ctx || !directory || !out || (flat != 0 && flat != 1))
    return ZPFM_ERR_INVALID_ARG;
  try {
    std::string suffix(directory);
    if (!suffix.empty()) {
      std::vector<std::string> parts;
      if (suffix.front() == '/' || suffix.back() == '/' || !zpf::archiveParts(suffix, parts))
        return ZPFM_ERR_INVALID_ARG;
    }
    ZpfOperationIdentity view(*identity);
    if (!suffix.empty())
      view.directory += (view.directory.empty() ? "" : "/") + suffix;
    view.flat = flat != 0;
    int64_t r = zpf_identity_reopen(&view, ctx, callbacks, below, out);
    // A row of a Flat View or Tree view named by upstream's placeholder: by
    // its row. The folder reached by the row's path must be the row's own
    // (a hostile image's names can lead elsewhere).
    if (r == ZPFM_ERR_NOT_FOUND && !below && suffix.find("[LONG_PATH") != std::string::npos) {
      std::string real;
      unsigned folder = 0;
      const int64_t found = zpf_flat_row_path(identity, ctx, callbacks, suffix, real, folder);
      if (found != ZPFM_OK)
        return found == ZPFM_ERR_NOT_FOUND ? r : found;
      if (real == suffix)
        return r;
      view.directory = identity->directory + (identity->directory.empty() ? "" : "/") + real;
      r = zpf_identity_reopen(&view, ctx, callbacks, below, out);
      if (r == ZPFM_OK) {
        CMyComPtr<IArchiveFolderInternal> internal;
        CAgentFolder *agent = nullptr;
        if ((*out)->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
            internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_proxy2 ||
            agent->_proxyDirIndex != folder) {
          zpfm_folder_close(ctx, *out);
          *out = nullptr;
          return ZPFM_ERR_NOT_SUPPORTED;
        }
      }
    }
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (...) {
    return zpf::abi_exception();
  }
}

extern "C" int64_t zpf_operation_identity_view(const ZpfOperationIdentity *identity, ZpfmCtx *ctx,
                                               const char *directory, int64_t flat,
                                               const ZpfmReadCallbacks *callbacks, ZpfmFolder **out) {
  ZpfCtxUse use(ctx);
  return zpf_identity_view(identity, ctx, directory, flat, callbacks, false, out);
}

int64_t zpf_operation_identity_view_below(const ZpfOperationIdentity *identity, ZpfmCtx *ctx,
                                          const char *directory, int64_t flat,
                                          const ZpfmReadCallbacks *callbacks, ZpfmFolder **out) {
  ZpfCtxUse use(ctx);
  return zpf_identity_view(identity, ctx, directory, flat, callbacks, true, out);
}

extern "C" int64_t zpf_flat_abi_version(void) {
  return ZPF_FLAT_ABI_VERSION;
}
// Lists f, a folder just opened, as Flat View: on disk, the subfolders below
// the rows its open listed, each listing asking cancel; in an archive, the
// handler's flat mode. Then sorted by name, as a panel shows it.
static int64_t zpf_flat_list(ZpfmFolder *f, int64_t (*cancel)(void *), void *opaque) {
  HRESULT h = E_NOTIMPL;
  if (f->Provider == ZPFM_PROVIDER_FS) {
    auto *fs = dynamic_cast<ZpfmFsFolder *>((IFolderFolder *)f->Folder);
    if (!fs)
      return ZPFM_ERR_INTERNAL;
    fs->Cancel = cancel;
    fs->CancelData = opaque;
    h = fs->LoadFlat();
    fs->Cancel = nullptr;
    fs->CancelData = nullptr;
  } else {
    CMyComPtr<IFolderSetFlatMode> flat;
    f->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat);
    if (flat) {
      h = flat->SetFlatMode(1);
      if (h == S_OK)
        h = f->Folder->LoadItems();
    }
  }
  int64_t result = zpf_listing_result(h);
  f->Flat = true;
  if (result == ZPFM_OK)
    result = zpf_sort_apply(f, ZPFM_SORT_ID_NAME, ZPFM_TRUE, ZPFM_FALSE);
  if (result == ZPFM_OK && cancel && cancel(opaque))
    result = ZPFM_ERR_ABORTED;
  return result;
}

// Flat View of a folder on disk navigation has just opened (and listed):
// navigation_zpfm.cpp's, which closes it when this fails.
extern "C" int64_t zpf_flat_reached(ZpfmFolder *f, int64_t (*cancel)(void *), void *opaque) {
  ZpfCtxUse use(f);
  if (!f || f->Provider != ZPFM_PROVIDER_FS)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return zpf_flat_list(f, cancel, opaque); });
}

extern "C" int64_t zpf_flat_open(ZpfmCtx *ctx, const char *path, int64_t enabled, int64_t (*cancel)(void *),
                                 void *opaque, ZpfmFolder **out) {
  ZpfCtxUse use(ctx);
  if (!out || (enabled != 0 && enabled != 1))
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  if (cancel && cancel(opaque))
    return ZPFM_ERR_ABORTED;
  // The open's own listing asks cancel too, and on disk Flat View lists
  // below it rather than list the folder again.
  struct Cancel {
    int64_t (*cancel)(void *);
    void *opaque;
  } asked{cancel, opaque};
  const ZpfmReadCallbacks callbacks{sizeof callbacks, &asked,
                                    [](void *p, int64_t, int64_t, int64_t, int64_t) -> int64_t {
                                      const auto *c = static_cast<Cancel *>(p);
                                      return c->cancel(c->opaque) ? 1 : 0;
                                    },
                                    nullptr};
  ZpfmFolder *f = nullptr;
  auto result = zpfm_folder_open_with_callbacks(ctx, path, cancel ? &callbacks : nullptr, &f);
  if (result != ZPFM_OK)
    return result;
  try {
    if (enabled)
      result = zpf_flat_list(f, cancel, opaque);
    else if (cancel && cancel(opaque))
      result = ZPFM_ERR_ABORTED;
  } catch (const std::bad_alloc &) {
    result = ZPFM_ERR_NO_MEM;
  } catch (...) {
    result = zpf::abi_exception();
  }
  if (result != ZPFM_OK) {
    zpfm_folder_close(ctx, f);
    return result;
  }
  *out = f;
  return ZPFM_OK;
}

ZPFM_EXPORT_API int64_t zpfm_folder_close(ZpfmCtx *ctx, ZpfmFolder *folder) {
  ZpfCtxUse use(ctx);
  if (!ctx || !folder)
    return ZPFM_ERR_INVALID_ARG;
  for (size_t i = 0; i < ctx->Folders.size(); i++) {
    if (ctx->Folders[i] == folder) {
      ctx->Folders.erase(ctx->Folders.begin() + (long)i);
      delete folder->Sort; // sort state is folder-owned
      delete folder->Sel;  // selection state likewise
      delete folder;
      return ZPFM_OK;
    }
  }
  return ZPFM_ERR_INVALID_ARG; // not an open folder of this context (second close)
}

void zpf_ctx_release_folders(ZpfmCtx *ctx) {
  for (size_t i = 0; i < ctx->Folders.size(); i++) {
    delete ctx->Folders[i]->Sort;
    delete ctx->Folders[i]->Sel;
    delete ctx->Folders[i];
  }
  ctx->Folders.clear();
}

ZPFM_EXPORT_API int64_t zpfm_folder_get_num_items(ZpfmFolder *folder, int64_t *out_num) {
  ZpfCtxUse use(folder);
  if (!folder || !out_num || !folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  UInt32 n = 0;
  const HRESULT h = folder->Folder->GetNumberOfItems(&n);
  if (h != S_OK)
    return zpf_map_hresult(h);
  *out_num = (int64_t)(uint64_t)(UInt32)n;
  return ZPFM_OK;
}

ZPFM_EXPORT_API int64_t zpfm_folder_get_prop(ZpfmFolder *folder, int64_t prop_id, ZpfmProp *prop, char *text,
                                             int64_t capacity) {
  ZpfCtxUse use(folder);
  if (!folder || !prop || !zpf_text_args_valid(text, capacity))
    return ZPFM_ERR_INVALID_ARG;
  prop->kind = ZPFM_KIND_NONE;
  prop->flags = 0;
  prop->v.i64 = 0;
  switch (prop_id) {
  case ZPFM_FOLDER_PROP_PATH:
    return zpf_text_result(prop, folder->Path.Ptr(), folder->Path.Len(), text, capacity);
  case ZPFM_FOLDER_PROP_PARENT:
    if (!folder->HasParent)
      return ZPFM_OK; // kind stays NONE: virtual top
    return zpf_text_result(prop, folder->Parent.Ptr(), folder->Parent.Len(), text, capacity);
  case ZPFM_FOLDER_PROP_NAME:
    return zpf_text_result(prop, folder->Name.Ptr(), folder->Name.Len(), text, capacity);
  case ZPFM_FOLDER_PROP_PROVIDER:
    prop->kind = ZPFM_KIND_I64;
    prop->v.i64 = folder->Provider;
    return ZPFM_OK;
  case ZPFM_FOLDER_PROP_SORT_ID: // sort-state triple (sort_zpfm.cpp)
  case ZPFM_FOLDER_PROP_SORT_ASCENDING:
  case ZPFM_FOLDER_PROP_SORT_RAW: {
    int64_t id, asc, raw;
    zpf_sort_state(folder, &id, &asc, &raw);
    prop->kind = (prop_id == ZPFM_FOLDER_PROP_SORT_ID) ? ZPFM_KIND_I64 : ZPFM_KIND_BOOL;
    prop->v.i64 = (prop_id == ZPFM_FOLDER_PROP_SORT_ID)          ? id
                  : (prop_id == ZPFM_FOLDER_PROP_SORT_ASCENDING) ? asc
                                                                 : raw;
    return ZPFM_OK;
  }
  case ZPFM_FOLDER_PROP_READ_ONLY: {
    // Port of CPanel::IsThereReadOnlyFolder (vendor PanelMenu.cpp:858-872):
    // read-only ONLY where the provider answers kpidReadOnly with VT_BOOL true.
    // CAgentFolder answers (vendor Agent.cpp:1247-1253); ZpfmFsFolder does not
    // answer it - matching vendor CFSFolder - so FS folders land honestly FALSE.
    CPropVariant pv;
    prop->kind = ZPFM_KIND_BOOL;
    prop->v.i64 = folder->Inspection ? ZPFM_TRUE : ZPFM_FALSE;
    if (folder->Folder) {
      HRESULT h = folder->Folder->GetFolderProperty(kpidReadOnly, &pv);
      if (h == S_OK && pv.vt == VT_BOOL && pv.boolVal == VARIANT_TRUE)
        prop->v.i64 = ZPFM_TRUE;
    }
    return ZPFM_OK;
  }
  default:
    return ZPFM_ERR_NOT_FOUND;
  }
}

// One vendor PROPVARIANT -> one ZpfmProp. STRs are verbatim (an archive item's NAME
// and PATH cross as identities in zpfm_folder_get_item_prop, before this).
static int64_t zpf_prop_from_variant(ZpfmFolder *f, const CPropVariant &pv, ZpfmProp *prop, char *text,
                                     int64_t capacity) {
  switch (pv.vt) {
  case VT_EMPTY:
    return ZPFM_OK; // kind stays NONE
  case VT_BOOL:
    prop->kind = ZPFM_KIND_BOOL;
    prop->v.i64 = (pv.boolVal == VARIANT_FALSE) ? ZPFM_FALSE : ZPFM_TRUE;
    return ZPFM_OK;
  case VT_UI1:
    prop->kind = ZPFM_KIND_U64;
    prop->v.i64 = (int64_t)(uint64_t)(UInt32)pv.bVal;
    return ZPFM_OK;
  case VT_UI2:
    prop->kind = ZPFM_KIND_U64;
    prop->v.i64 = (int64_t)(uint64_t)(UInt32)pv.uiVal;
    return ZPFM_OK;
  case VT_UI4:
    prop->kind = ZPFM_KIND_U64;
    prop->v.i64 = (int64_t)(uint64_t)pv.ulVal;
    return ZPFM_OK;
  case VT_I4:
    prop->kind = ZPFM_KIND_I64;
    prop->v.i64 = (int64_t)pv.lVal;
    return ZPFM_OK;
  case VT_UI8:
    prop->kind = ZPFM_KIND_U64;
    prop->v.i64 = (int64_t)pv.uhVal.QuadPart;
    return ZPFM_OK;
  case VT_FILETIME:
    prop->kind = ZPFM_KIND_U64; // raw FILETIME wire, documented in the header
    prop->v.i64 =
        (int64_t)(((uint64_t)pv.filetime.dwHighDateTime << 32) | (uint64_t)pv.filetime.dwLowDateTime);
    return ZPFM_OK;
  case VT_BSTR: {
    UString u;
    u.SetFromBstr(pv.bstrVal);
    AString utf8;
    {
      const std::string text8 = zpf::utf8(u);
      utf8.SetFrom_Chars_SizeT(text8.data(), text8.size());
    }
    // An archive's text crosses at most kArchiveTextMax bytes: a longer value
    // is cut (DIVERGENCES.md); a longer item path was refused before this.
    if (f->Provider == ZPFM_PROVIDER_ARCHIVE_ROOT || f->Provider == ZPFM_PROVIDER_ARCHIVE_INSIDE) {
      if (utf8.Len() > zpf::kArchiveTextMax) {
        const auto cut = zpf::archive_text(utf8.Ptr());
        return zpf_text_result(prop, cut.c_str(), cut.size(), text, capacity);
      }
    }
    return zpf_text_result(prop, utf8.Ptr(), utf8.Len(), text, capacity);
  }
  default:
    return ZPFM_ERR_INTERNAL; // a vendor type this seam defines no crossing for
  }
}

static const struct ZpfmItemPropRow {
  int64_t ZpfmId;
  PROPID Kpid;
} g_zpfmItemProps[] = {
    {ZPFM_ITEM_PROP_NAME, kpidName},     {ZPFM_ITEM_PROP_PATH, kpidPath},
    {ZPFM_ITEM_PROP_SIZE, kpidSize},     {ZPFM_ITEM_PROP_PACKED_SIZE, kpidPackSize},
    {ZPFM_ITEM_PROP_ATTRS, kpidAttrib},  {ZPFM_ITEM_PROP_IS_FOLDER, kpidIsDir},
    {ZPFM_ITEM_PROP_MTIME, kpidMTime},   {ZPFM_ITEM_PROP_CTIME, kpidCTime},
    {ZPFM_ITEM_PROP_ATIME, kpidATime},   {ZPFM_ITEM_PROP_CRC, kpidCRC},
    {ZPFM_ITEM_PROP_EXT, kpidExtension}, {ZPFM_ITEM_PROP_IS_DELETED, kpidIsDeleted},
};

ZPFM_EXPORT_API int64_t zpfm_folder_get_item_prop(ZpfmFolder *folder, int64_t item_index, int64_t prop_id,
                                                  ZpfmProp *prop, char *text, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !prop || !folder->Folder || item_index < 0 || !zpf_text_args_valid(text, capacity))
      return ZPFM_ERR_INVALID_ARG;
    PROPID kpid = (PROPID)0xFFFFFFFF;
    for (unsigned i = 0; i < Z7_ARRAY_SIZE(g_zpfmItemProps); i++)
      if (g_zpfmItemProps[i].ZpfmId == prop_id) {
        kpid = g_zpfmItemProps[i].Kpid;
        break;
      }
    if (kpid == (PROPID)0xFFFFFFFF)
      return ZPFM_ERR_INVALID_ARG; // not an item prop this seam defines

    UInt32 numItems = 0;
    {
      const HRESULT h = folder->Folder->GetNumberOfItems(&numItems);
      if (h != S_OK)
        return zpf_map_hresult(h);
    }
    if ((UInt64)item_index >= (UInt64)numItems)
      return ZPFM_ERR_INVALID_ARG;

    prop->kind = ZPFM_KIND_NONE;
    prop->flags = 0;
    prop->v.i64 = 0;
    CPropVariant pv;
    if (folder->Flat && folder->Provider == ZPFM_PROVIDER_FS && kpid == kpidName)
      kpid = kpidPath;
    // On disk Name and Path are the item's stored name (ZpfmFsItem::Wide),
    // converted into the folder's kept text, as GetProperty gives them.
    if ((kpid == kpidName || kpid == kpidPath) &&
        (folder->Provider == ZPFM_PROVIDER_FS || folder->Provider == ZPFM_PROVIDER_VOLUMES))
      if (auto fs = dynamic_cast<ZpfmFsFolder *>((IFolderFolder *)folder->Folder)) {
        fs->NameText((UInt32)item_index, kpid, folder->ItemText);
        return zpf_text_result(prop, folder->ItemText.data(), folder->ItemText.size(), text, capacity);
      }
    const HRESULT h = folder->Folder->GetProperty((UInt32)item_index, kpid, &pv);
    if (h != S_OK)
      return zpf_map_hresult(h);
    // An archive item's NAME: its own name one component (a '/' in it escaped,
    // archiveComponent); in Flat View of a tree-proxy archive its folders' names
    // as stored come first (zpf_tree_row_identity).
    if (prop_id == ZPFM_ITEM_PROP_NAME && pv.vt == VT_BSTR && folder->Provider != ZPFM_PROVIDER_FS &&
        folder->Provider != ZPFM_PROVIDER_VOLUMES) {
      std::string &own = folder->ItemName, &identity = folder->ItemText;
      zpf::assign_utf8_name(own, pv.bstrVal);
      identity.clear();
      if (!folder->Flat)
        zpf::appendArchiveComponent(own, identity);
      if ((!folder->Flat || zpf_tree_row_identity(folder, UInt32(item_index), own, identity))) {
        // Outside Flat View a NAME is one component: a '/' is always escaped.
        if (!folder->Flat && identity.find('/') != std::string::npos)
          return ZPFM_ERR_INTERNAL;
        if (identity.size() > zpf::kArchiveTextMax)
          return ZPFM_ERR_NAME_TOO_LONG;
        return zpf_text_result(prop, identity.c_str(), identity.size(), text, capacity);
      }
    }
    if (folder->Flat && prop_id == ZPFM_ITEM_PROP_NAME && folder->Provider != ZPFM_PROVIDER_FS &&
        pv.vt == VT_BSTR) {
      CPropVariant prefix;
      const auto rc = folder->Folder->GetProperty((UInt32)item_index, kpidPrefix, &prefix);
      if (rc != S_OK)
        return zpf_map_hresult(rc);
      if (prefix.vt == VT_BSTR) {
        UString full(prefix.bstrVal);
        full += pv.bstrVal;
        pv = full;
      }
    }
    if (folder->Provider != ZPFM_PROVIDER_FS && folder->Provider != ZPFM_PROVIDER_VOLUMES &&
        (prop_id == ZPFM_ITEM_PROP_NAME || prop_id == ZPFM_ITEM_PROP_PATH) && pv.vt == VT_BSTR) {
      std::string &identity = folder->ItemText;
      zpf::assign_utf8_name(folder->ItemName, pv.bstrVal);
      zpf::assignArchivePathIdentity(folder->ItemName, identity);
      // Upstream lists no name this long; an item path this long is refused.
      if (identity.size() > zpf::kArchiveTextMax)
        return ZPFM_ERR_NAME_TOO_LONG;
      return zpf_text_result(prop, identity.c_str(), identity.size(), text, capacity);
    }
    // Preserve the root API's original projection. Rich native allocation and lazy
    // directory totals are available through the internal metadata extension.
    if (folder->Provider == ZPFM_PROVIDER_FS) {
      if (kpid == kpidPackSize)
        pv.Clear();
      if (kpid == kpidSize) {
        auto fs = dynamic_cast<ZpfmFsFolder *>((IFolderFolder *)folder->Folder);
        if (fs && fs->DetailsKnown((UInt32)item_index))
          pv = fs->LegacySize((UInt32)item_index);
      }
    }
    return zpf_prop_from_variant(folder, pv, prop, text, capacity);
  });
}

// ---------------------------------------------------------------------------
// caps probe (live derivation; abi_zpfm.cpp adds the returned bits verbatim)
// ---------------------------------------------------------------------------

// Empty ZIP: a 22-byte End-Of-Central-Directory record. The zip handler opens it
// as a 0-item archive (verified against this tree), so
// the probe walks codecs-load + agent + proxy + folder with no fixture on disk.
static const Byte kZpfEmptyZip[22] = {'P', 'K', 0x05, 0x06, 0, 0, 0, 0, 0, 0, 0,
                                      0,   0,   0,    0,    0, 0, 0, 0, 0, 0, 0};

namespace {
int64_t probeFolders() {
  int64_t bits = 0;

  // RESORT: contributed by zpf_sort_caps_probe (sort_zpfm.cpp) on whichever
  // probe folder(s) open below — the real comparator run over the real listing.
  // FS_FOLDER: enumerate "/" — non-empty on any Linux that runs this engine.
  {
    CMyComPtr2_Create<IFolderFolder, ZpfmFsFolder> fs;
    fs->SetPath(FString("/"));
    const HRESULT loaded = fs->Load();
    // A probe without memory says nothing about the engine: nothing is kept.
    if (loaded == E_OUTOFMEMORY)
      throw std::bad_alloc();
    if (loaded == S_OK) {
      CMyComPtr<IFolderFolder> ip = fs.Interface();
      UInt32 n = 0;
      if (ip->GetNumberOfItems(&n) == S_OK && n > 0) {
        bits |= ZPFM_CAP_FS_FOLDER;
        bits |= zpf_sort_caps_probe(ip);
      }
    }
  }

  // FOLDER_OPEN: open the empty zip through the agent, over vendor CBufInStream.
  {
    CMyComPtr2_Create<IInStream, CBufInStream> st;
    st->Init(kZpfEmptyZip, sizeof(kZpfEmptyZip));
    CMyComPtr2_Create<IFolderManager, CArchiveFolderManager> fm;
    CMyComPtr<IFolderManager> fmIf = fm.Interface();
    CMyComPtr<IFolderFolder> folder;
    const HRESULT opened = fmIf->OpenFolderFile(st, L"zpfm_caps_probe.zip", L"", &folder, NULL);
    if (opened == E_OUTOFMEMORY)
      throw std::bad_alloc();
    if (opened == S_OK && folder) {
      UInt32 n = 1;
      if (folder->GetNumberOfItems(&n) == S_OK && n == 0)
        bits |= ZPFM_CAP_FOLDER_OPEN;
    }
  }
  return bits;
}
} // namespace

// Probed once, by the first call; a call made meanwhile, on another thread,
// waits for it (a function's static is made once). A probe that throws
// leaves it to the next call.
int64_t zpf_folder_caps_probe() {
  static const int64_t bits = probeFolders();
  return bits;
}

extern "C" int64_t zpf_navigation_unlisted(const ZpfmFolder *folder) {
  ZpfCtxUse use(folder);
  return folder ? folder->Unlisted : ZPFM_ERR_INVALID_ARG;
}

#include "../../abi/mutate/zpfm_mutate_path.h"
#include "destination_stage.hpp"
#include "../models/name_rules.hpp"
namespace {
constexpr const char *kComments = "descript.ion";
// An item a folder lists: a relative path (zpf_name_check), each folder of
// it a component; parts is how many components it has.
bool listedName(const char *name, size_t &parts) {
  if (!name || !*name || zpf::name_reasons(name, std::strlen(name), ZPF_NAME_PATH))
    return false;
  parts = 1 + (size_t)std::count(name, name + std::strlen(name), '/');
  return true;
}
// A folder's descript.ion as upstream's LoadComments reads it (FSFolder.cpp),
// through no link: none means no comments. whole says it was read whole,
// with no NUL (upstream reads up to one) and no bytes that are not UTF-8
// (upstream reads them escaped): only such a file is written back.
struct Comments {
  bool exists = false, whole = true;
  struct stat st{};
  CPairsStorage pairs;
};
// 0, or the result: DATA for one that is not a file or is 256 MiB or more
// (upstream's limit); otherwise the reason, with failure the system's errno.
int64_t readComments(int folder, Comments &c, int64_t &failure) {
  const auto failed = [&](int e) {
    failure = e;
    return zpf::read_result(e);
  };
  struct stat st{};
  if (zpf::os::fstatat(folder, kComments, &st, AT_SYMLINK_NOFOLLOW))
    return errno == ENOENT ? ZPFM_OK : failed(errno);
  if (!S_ISREG(st.st_mode))
    return ZPFM_ERR_DATA;
  zpf::WalkFd file{zpf::os::openat(folder, kComments, O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
  if (file.fd < 0)
    return errno == ELOOP ? ZPFM_ERR_DATA : failed(errno);
  if (::fstat(file.fd, &c.st))
    return failed(errno);
  if (!S_ISREG(c.st.st_mode) || c.st.st_dev != st.st_dev || c.st.st_ino != st.st_ino)
    return ZPFM_ERR_CHANGED;
  std::string bytes;
  if (c.st.st_size >= (1 << 28) || !zpf::read_whole_fd(file.fd, bytes, (size_t(1) << 28) - 1))
    return c.st.st_size >= (1 << 28) || errno == EFBIG ? ZPFM_ERR_DATA : failed(errno);
  const AString utf(bytes.c_str());
  c.whole = bytes.find('\0') == std::string::npos && CheckUTF8_AString(utf);
  // Its names are the system's bytes, read as upstream reads them.
  c.pairs.ReadFromString(zpf::wide_bytes(utf));
  c.exists = true;
  return ZPFM_OK;
}
// 0 when the descript.ion that was read can be replaced: read whole, still
// the same file, and writable by this user (opened for writing to find out,
// so a file that cannot be written to is never replaced); else the result.
int64_t replaceable(int folder, const Comments &c, int64_t &failure) {
  // ZPF: upstream writes over a comment file it could not read
  if (!c.whole)
    return ZPFM_ERR_DATA;
  if (!c.exists)
    return ZPFM_OK;
  zpf::WalkFd file{zpf::os::openat(folder, kComments, O_RDWR | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
  struct stat st{};
  if (file.fd < 0 || ::fstat(file.fd, &st)) {
    failure = errno;
    return errno == ENOENT || errno == ELOOP ? ZPFM_ERR_CHANGED : zpf::write_result(errno);
  }
  return st.st_dev != c.st.st_dev || st.st_ino != c.st.st_ino ? ZPFM_ERR_CHANGED : ZPFM_OK;
}
// Whether another item of the folder has the same name to descript.ion,
// which compares names trimmed and without letter case, as upstream's
// TextPairs: twins on a file system that keeps case share one comment.
int64_t caseTwin(int folder, const char *name, const UString &id, bool &twin, int64_t &failure) {
  std::vector<std::string> names;
  if (const int e = zpf::list_names(folder, names)) {
    failure = e;
    return zpf::read_result(e);
  }
  twin = false;
  for (const auto &other : names) {
    if (other == name)
      continue;
    UString u = zpf::wide(other);
    u.Trim();
    if (MyStringCompareNoCase(u, id) == 0) {
      twin = true;
      break;
    }
  }
  return ZPFM_OK;
}
} // namespace
extern "C" int64_t zpf_mutate_comment(const char *root, const char *name, char *out, int64_t capacity,
                                      int64_t *system_error) {
  return zpf::entry([&]() -> int64_t {
    int64_t ignored = 0;
    int64_t &failure = system_error ? *system_error : ignored;
    failure = 0;
    size_t parts = 0;
    if (!root || root[0] != '/' || capacity < 0 || (!out && capacity) || !listedName(name, parts))
      return ZPFM_ERR_INVALID_ARG;
    zpf::WalkFd folder{zpf::os::open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (folder.fd < 0) {
      failure = errno;
      return zpf::read_result(errno);
    }
    Comments c;
    if (const int64_t r = readComments(folder.fd, c, failure))
      return r;
    // As the listing shows it: the name as the folder gives it (a Flat View
    // item's path below root), the value up to a 0x04 character.
    UString value;
    c.pairs.GetValue(zpf::wide(name), value);
    const int end = value.Find((wchar_t)4);
    if (end >= 0)
      value.DeleteFrom((unsigned)end);
    const std::string utf = zpf::utf8(value);
    if (capacity > (int64_t)utf.size())
      std::memcpy(out, utf.c_str(), utf.size() + 1);
    return (int64_t)utf.size();
  });
}
extern "C" int64_t zpf_mutate_comment_set(const char *root, const char *name, const char *value,
                                          int64_t *system_error) {
  return zpf::entry([&]() -> int64_t {
    int64_t ignored = 0;
    int64_t &failure = system_error ? *system_error : ignored;
    failure = 0;
    size_t parts = 0;
    if (!root || root[0] != '/' || !value || !listedName(name, parts))
      return ZPFM_ERR_INVALID_ARG;
    // As upstream's SetProperty: an item of Flat View in a subfolder has no
    // comment to set.
    if (parts != 1)
      return ZPFM_ERR_NOT_SUPPORTED;
    // descript.ion trims its names, quotes one with a space, and ends a name at
    // a tab or a quote and a line at its break: a name it cannot hold is not
    // given another item's comment (NOT_SUPPORTED).
    // descript.ion is UTF-8: a name that is not (its text holds an escape
    // character for a byte) is one it cannot hold.
    if (!CheckUTF8_AString(AString(zpf::os::native(name).c_str())))
      return ZPFM_ERR_NOT_SUPPORTED;
    UString id = zpf::wide(name), trimmed;
    trimmed = id;
    trimmed.Trim();
    if (trimmed != id || id.Find(L'"') >= 0 || id.Find(L'\t') >= 0 || id.Find(L'\n') >= 0 ||
        id.Find(L'\r') >= 0)
      return ZPFM_ERR_NOT_SUPPORTED;
    CTextPair pair;
    pair.ID = id;
    if (!CheckUTF8_AString(AString(value)))
      return ZPFM_ERR_INVALID_ARG;
    pair.Value = zpf::wide_bytes(AString(value)); // written as typed, a UTF-8 line
    pair.Value.Replace(L'\r', L' ');
    pair.Value.Replace(L'\n', L' ');
    pair.Value.Trim();
    zpf::WalkFd folder{zpf::os::open(root, O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
    if (folder.fd < 0) {
      failure = errno;
      return zpf::read_result(errno);
    }
    // The item itself, as listed: a name a frontend could not pass back as it
    // is names no item, and takes no comment.
    struct stat item{};
    if (zpf::os::fstatat(folder.fd, name, &item, AT_SYMLINK_NOFOLLOW)) {
      failure = errno;
      return zpf::read_result(errno);
    }
    Comments c;
    if (const int64_t r = readComments(folder.fd, c, failure))
      return r;
    // The comment as it was proposed, the text up to a 0x04 character, keeps
    // what follows it (other programs' data), where upstream drops it.
    UString stored;
    if (c.pairs.GetValue(pair.ID, stored)) {
      const int end = stored.Find((wchar_t)4);
      if (end >= 0)
        stored.DeleteFrom((unsigned)end);
      stored.Trim();
      if (end >= 0 && stored == pair.Value)
        return ZPFM_OK;
    }
    UString before, after;
    c.pairs.SaveToString(before);
    if (pair.Value.IsEmpty())
      c.pairs.DeletePair(pair.ID);
    else
      c.pairs.AddPair(pair);
    c.pairs.SaveToString(after);
    // Upstream writes the file whenever OK is pressed, an empty one in a folder
    // that had none.
    if (after == before)
      return ZPFM_OK;
    if (const int64_t r = replaceable(folder.fd, c, failure))
      return r;
    bool twin = false;
    if (const int64_t r = caseTwin(folder.fd, name, pair.ID, twin, failure))
      return r;
    if (twin)
      return ZPFM_ERR_NOT_SUPPORTED;
    // As upstream's SaveComments.
    AString utf = zpf::utf8_bytes(after);
    if (!utf.IsAscii())
      utf.Insert(0, "\xEF\xBB\xBF\r\n");
    const auto unwritable = [&](int e) {
      failure = e;
      return zpf::write_result(e);
    };
    if (utf.Len() >= (1u << 28))
      return unwritable(EFBIG);
    try {
      zpf::DestinationStage stage(folder.fd, root);
      zpf::WalkFd file{zpf::os::openat(
          stage.fd, kComments, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, c.exists ? 0600 : 0666)};
      if (file.fd < 0)
        return unwritable(errno);
      if (c.exists) {
        // The old file's owner and group where this user may give them (root,
        // or a group of its own; EPERM where not, EINVAL where this system or
        // namespace has no such owner or group, ENOTSUP, EOPNOTSUPP or ENOSYS
        // where the file system keeps none), and its permissions.
        if (::fchown(file.fd, c.st.st_uid, c.st.st_gid) && errno != EPERM && errno != EINVAL &&
            errno != ENOTSUP && errno != EOPNOTSUPP && errno != ENOSYS)
          return unwritable(errno);
        if (::fchmod(file.fd, c.st.st_mode & 0777))
          return unwritable(errno);
      }
      for (size_t at = 0; at < utf.Len();) {
        const ssize_t n = ::write(file.fd, utf.Ptr() + at, utf.Len() - at);
        if (n < 0 && errno == EINTR)
          continue;
        if (n <= 0)
          return unwritable(n < 0 ? errno : EIO);
        at += (size_t)n;
      }
      if (::fsync(file.fd))
        return unwritable(errno);
      const int fd = file.fd;
      file.fd = -1;
      if (::close(fd))
        return unwritable(errno);
      // The file replaced must be the file that was read.
      struct stat now{};
      const bool present = !zpf::os::fstatat(folder.fd, kComments, &now, AT_SYMLINK_NOFOLLOW);
      if (present != c.exists || (present && (now.st_dev != c.st.st_dev || now.st_ino != c.st.st_ino ||
                                              now.st_size != c.st.st_size ||
                                              zpf::stat_mtime(now).tv_sec != zpf::stat_mtime(c.st).tv_sec ||
                                              zpf::stat_mtime(now).tv_nsec != zpf::stat_mtime(c.st).tv_nsec)))
        return ZPFM_ERR_CHANGED;
      if (c.exists ? zpf::os::renameat(stage.fd, kComments, folder.fd, kComments)
                   : zpf::rename_exclusive(stage.fd, kComments, folder.fd, kComments))
        return errno == EEXIST ? ZPFM_ERR_CHANGED : unwritable(errno);
      // The comment is in place: the stage, empty now, goes without listing it
      // (nothing after the rename allocates); one that stays is tried again as
      // the stage closes, and a later operation in the folder removes it.
      if (!zpf::os::unlinkat(folder.fd, stage.name.c_str(), AT_REMOVEDIR))
        stage.removed = true;
    } catch (int64_t result) {
      return result;
    }
    return ZPFM_OK;
  });
}

// ---------------------------------------------------------------------------
// Tree view's sources (zpf_folder.h; tree_zpfm.cpp walks them)
// ---------------------------------------------------------------------------

// On disk: entries are ZpfmFsItem, named by their paths below the panel's
// folder, as Flat View names them; a folder is listed by ListFolder.
class ZpfFsTreeSource final : public zpf::TreeSource {
  ZpfmFsFolder *fs_;
  int64_t count_;
  ZpfmFsItems staged_;
  ZpfmFsItems oldItems_;
  std::vector<UInt32> oldMetadataAt_;
  bool oldFlat_ = false, oldTree_ = false, committed_ = false;
  const std::shared_ptr<const ZpfmFsItem> &entry(int64_t id) const {
    return id < count_ ? fs_->_items[size_t(id)] : staged_[size_t(id - count_)];
  }
  const ZpfmFsItem &item(int64_t id) const { return *entry(id); }

public:
  ZpfFsTreeSource(ZpfmFsFolder *fs, int64_t (*cancel)(void *), void *data)
      : fs_(fs), count_(int64_t(fs->_items.size())) {
    fs_->Cancel = cancel;
    fs_->CancelData = data;
  }
  ~ZpfFsTreeSource() override {
    fs_->Cancel = nullptr;
    fs_->CancelData = nullptr;
  }
  int64_t count() const override { return count_; }
  std::string name(int64_t id) const override {
    const char *path = item(id).Name.Ptr();
    const char *slash = strrchr(path, '/');
    return zpf::os::text(slash ? slash + 1 : path);
  }
  bool expandable(int64_t id) const override {
    const auto &entry = item(id);
    return entry.DetailsKnown && entry.IsDir();
  }
  std::string key(int64_t id) const override { return item(id).Name.Ptr(); }
  int64_t list(int64_t folder, std::vector<int64_t> &out) override {
    // The system's bytes, as the provider lists them.
    const FString prefix = folder < 0 ? FString() : item(folder).Name + "/";
    const size_t first = staged_.size();
    const HRESULT h = fs_->ListFolder(prefix, staged_);
    if (h != S_OK) {
      staged_.erase(staged_.begin() + ptrdiff_t(first), staged_.end());
      return zpf_listing_result(h);
    }
    for (size_t i = first; i < staged_.size(); ++i)
      out.push_back(count_ + int64_t(i));
    return ZPFM_OK;
  }
  int64_t commit(const std::vector<int64_t> &ids) override {
    ZpfmFsItems items;
    items.reserve(ids.size());
    // The places the last change left to no item are free again.
    fs_->SweepMetadata();
    std::vector<UInt32> metadataAt;
    if (!fs_->_metadataAt.empty())
      metadataAt.resize(ids.size());
    for (size_t k = 0; k < ids.size(); ++k) {
      items.push_back(entry(ids[k]));
      // An item's details, a folder's totals counted for View among them,
      // move with it: the listing kept for retract shares their place.
      if (ids[k] < count_ && size_t(ids[k]) < fs_->_metadataAt.size())
        metadataAt[k] = fs_->_metadataAt[size_t(ids[k])];
    }
    oldItems_ = std::move(fs_->_items);
    oldMetadataAt_ = std::move(fs_->_metadataAt);
    fs_->_items = std::move(items);
    fs_->_metadataAt = std::move(metadataAt);
    oldFlat_ = fs_->Flat;
    oldTree_ = fs_->Tree;
    fs_->Flat = fs_->Tree = true;
    committed_ = true;
    return ZPFM_OK;
  }
  void retract() override {
    if (!committed_)
      return;
    fs_->_items = std::move(oldItems_);
    fs_->_metadataAt = std::move(oldMetadataAt_);
    fs_->Flat = oldFlat_;
    fs_->Tree = oldTree_;
    committed_ = false;
  }
};

// In an archive: entries are upstream's proxy items (CAgentFolder's flat
// mode items: a folder of the proxy and a place in it), listed in the
// proxy's order, as its LoadFolder lists one folder; alternate streams are
// left out, as in Flat View.
class ZpfArcTreeSource final : public zpf::TreeSource {
  CAgentFolder *agent_;
  int64_t (*cancel_)(void *);
  void *data_;
  std::vector<CProxyItem> current_;
  std::vector<CProxyItem> staged_;
  CRecordVector<CProxyItem> oldItems_;
  bool oldFlat_ = false, committed_ = false;
  const CProxyItem &item(int64_t id) const {
    return id < int64_t(current_.size()) ? current_[size_t(id)] : staged_[size_t(id - current_.size())];
  }
  // The proxy folder an entry that is a folder stands for.
  unsigned folderOf(const CProxyItem &it) const {
    if (agent_->_proxy2) {
      const auto &dir = agent_->_proxy2->Dirs[it.DirIndex];
      return unsigned(agent_->_proxy2->Files[dir.Items[it.Index]].DirIndex);
    }
    return agent_->_proxy->Dirs[it.DirIndex].SubDirs[it.Index];
  }

public:
  ZpfArcTreeSource(CAgentFolder *agent, int64_t (*cancel)(void *), void *data)
      : agent_(agent), cancel_(cancel), data_(data) {
    if (agent_->_flatMode) {
      for (unsigned i = 0; i < agent_->_items.Size(); ++i)
        current_.push_back(agent_->_items[i]);
    } else {
      const unsigned dir = agent_->_proxyDirIndex;
      for (unsigned i = 0, n = entries(dir); i < n; ++i)
        current_.push_back({dir, i});
    }
  }
  // The entries of a proxy folder, as GetNumberOfItems counts them.
  unsigned entries(unsigned dir) const {
    return agent_->_proxy2
               ? agent_->_proxy2->Dirs[dir].Items.Size()
               : agent_->_proxy->Dirs[dir].SubDirs.Size() + agent_->_proxy->Dirs[dir].SubFiles.Size();
  }
  int64_t count() const override { return int64_t(current_.size()); }
  std::string name(int64_t id) const override {
    const auto &it = item(id);
    const wchar_t *name = nullptr;
    if (agent_->_proxy2) {
      const auto &dir = agent_->_proxy2->Dirs[it.DirIndex];
      name = agent_->_proxy2->Files[dir.Items[it.Index]].Name;
    } else {
      const auto &dir = agent_->_proxy->Dirs[it.DirIndex];
      name = it.Index < dir.SubDirs.Size()
                 ? agent_->_proxy->Dirs[dir.SubDirs[it.Index]].Name
                 : agent_->_proxy->Files[dir.SubFiles[it.Index - dir.SubDirs.Size()]].Name;
    }
    // As the listing names it (utf8_name), which a saved state's names are.
    return zpf::utf8_name(UString(name ? name : L""));
  }
  bool expandable(int64_t id) const override {
    const auto &it = item(id);
    if (agent_->_proxy2) {
      const auto &dir = agent_->_proxy2->Dirs[it.DirIndex];
      return agent_->_proxy2->Files[dir.Items[it.Index]].IsDir();
    }
    return it.Index < agent_->_proxy->Dirs[it.DirIndex].SubDirs.Size();
  }
  std::string key(int64_t id) const override {
    const auto &it = item(id);
    return std::string(reinterpret_cast<const char *>(&it), sizeof it);
  }
  int64_t archiveIndex(int64_t id) const override {
    const auto &it = item(id);
    if (agent_->_proxy2)
      return agent_->_proxy2->Dirs[it.DirIndex].Items[it.Index];
    const auto &dir = agent_->_proxy->Dirs[it.DirIndex];
    if (it.Index < dir.SubDirs.Size())
      return agent_->_proxy->Dirs[dir.SubDirs[it.Index]].ArcIndex;
    return dir.SubFiles[it.Index - dir.SubDirs.Size()];
  }
  void holding(const std::vector<int64_t> &items, std::unordered_set<int64_t> &out) const override {
    // The path proxy names every item by its path; the tree proxy's items
    // name their folders (each folder once: linear in the folders).
    const CProxyArc2 *proxy = agent_->_proxy2;
    if (!proxy)
      return;
    for (const int64_t item : items)
      if (item >= 0 && uint64_t(item) < proxy->NumFiles)
        for (int folder = proxy->Files[item].Parent; folder >= 0 && out.insert(folder).second;
             folder = proxy->Files[folder].Parent) {
        }
  }
  int64_t list(int64_t folder, std::vector<int64_t> &out) override {
    if (cancel_ && cancel_(data_))
      return ZPFM_ERR_ABORTED;
    const unsigned dir = folder < 0 ? agent_->_proxyDirIndex : folderOf(item(folder));
    const unsigned n = entries(dir);
    const size_t first = staged_.size();
    for (unsigned i = 0; i < n; ++i) {
      if ((i & 4095) == 4095 && cancel_ && cancel_(data_)) {
        staged_.resize(first);
        return ZPFM_ERR_ABORTED;
      }
      staged_.push_back({dir, i});
      out.push_back(int64_t(current_.size() + staged_.size() - 1));
    }
    return ZPFM_OK;
  }
  int64_t commit(const std::vector<int64_t> &ids) override {
    CRecordVector<CProxyItem> items;
    items.ClearAndReserve(unsigned(ids.size()));
    for (const auto id : ids)
      items.AddInReserved(item(id));
    // Room for either list first, so that neither assignment allocates (a
    // CRecordVector frees its items before it allocates).
    oldItems_ = agent_->_items;
    agent_->_items.Reserve(std::max(agent_->_items.Size(), items.Size()));
    agent_->_items = items;
    oldFlat_ = agent_->_flatMode;
    agent_->_flatMode = true;
    committed_ = true;
    return ZPFM_OK;
  }
  void retract() override {
    if (!committed_)
      return;
    agent_->_items = oldItems_;
    agent_->_flatMode = oldFlat_;
    committed_ = false;
  }
};

int64_t zpf::archive_item_index(ZpfmFolder *folder, int64_t item) {
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (!folder || !folder->Folder ||
      folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent)
    return -1;
  return agent->GetRealIndex(unsigned(item));
}

int64_t zpf::tree_source(ZpfmFolder *folder, int64_t (*cancel)(void *), void *data,
                         std::unique_ptr<TreeSource> &out) {
  out.reset();
  if (!folder || !folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  if (folder->Provider == ZPFM_PROVIDER_FS) {
    auto fs = dynamic_cast<ZpfmFsFolder *>((IFolderFolder *)folder->Folder);
    if (!fs || (fs->Flat && !fs->Tree))
      return ZPFM_ERR_NOT_SUPPORTED;
    out.reset(new ZpfFsTreeSource(fs, cancel, data));
    return ZPFM_OK;
  }
  if (folder->Provider != ZPFM_PROVIDER_ARCHIVE_ROOT && folder->Provider != ZPFM_PROVIDER_ARCHIVE_INSIDE)
    return ZPFM_ERR_NOT_SUPPORTED;
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent || agent->_isAltStreamFolder ||
      (!agent->_proxy && !agent->_proxy2) || (agent->_flatMode && !folder->Tree))
    return ZPFM_ERR_NOT_SUPPORTED;
  out.reset(new ZpfArcTreeSource(agent, cancel, data));
  return ZPFM_OK;
}
