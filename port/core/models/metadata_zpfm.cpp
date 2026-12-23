#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/PropIDUtils.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariantConv.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../abi/metadata/zpfm_metadata.h"
#include "../../abi/display/zpfm_display.h"
#include "../ops/archive_identity.hpp"
#include "metadata.hpp"
#include "display_text.hpp"
#include "text.hpp"
#include "../os/ustring_text.hpp"
#include <algorithm>
#include <vector>
#include <cstring>
using NWindows::NCOM::CPropVariant;
static_assert(ZPF_META_NoProperty == kpidNoProperty, "metadata ID changed: NoProperty");
static_assert(ZPF_META_MainSubfile == kpidMainSubfile, "metadata ID changed: MainSubfile");
static_assert(ZPF_META_HandlerItemIndex == kpidHandlerItemIndex, "metadata ID changed: HandlerItemIndex");
static_assert(ZPF_META_Path == kpidPath, "metadata ID changed: Path");
static_assert(ZPF_META_Name == kpidName, "metadata ID changed: Name");
static_assert(ZPF_META_Extension == kpidExtension, "metadata ID changed: Extension");
static_assert(ZPF_META_IsDir == kpidIsDir, "metadata ID changed: IsDir");
static_assert(ZPF_META_Size == kpidSize, "metadata ID changed: Size");
static_assert(ZPF_META_PackSize == kpidPackSize, "metadata ID changed: PackSize");
static_assert(ZPF_META_Attrib == kpidAttrib, "metadata ID changed: Attrib");
static_assert(ZPF_META_CTime == kpidCTime, "metadata ID changed: CTime");
static_assert(ZPF_META_ATime == kpidATime, "metadata ID changed: ATime");
static_assert(ZPF_META_MTime == kpidMTime, "metadata ID changed: MTime");
static_assert(ZPF_META_Solid == kpidSolid, "metadata ID changed: Solid");
static_assert(ZPF_META_Commented == kpidCommented, "metadata ID changed: Commented");
static_assert(ZPF_META_Encrypted == kpidEncrypted, "metadata ID changed: Encrypted");
static_assert(ZPF_META_SplitBefore == kpidSplitBefore, "metadata ID changed: SplitBefore");
static_assert(ZPF_META_SplitAfter == kpidSplitAfter, "metadata ID changed: SplitAfter");
static_assert(ZPF_META_DictionarySize == kpidDictionarySize, "metadata ID changed: DictionarySize");
static_assert(ZPF_META_CRC == kpidCRC, "metadata ID changed: CRC");
static_assert(ZPF_META_Type == kpidType, "metadata ID changed: Type");
static_assert(ZPF_META_IsAnti == kpidIsAnti, "metadata ID changed: IsAnti");
static_assert(ZPF_META_Method == kpidMethod, "metadata ID changed: Method");
static_assert(ZPF_META_HostOS == kpidHostOS, "metadata ID changed: HostOS");
static_assert(ZPF_META_FileSystem == kpidFileSystem, "metadata ID changed: FileSystem");
static_assert(ZPF_META_User == kpidUser, "metadata ID changed: User");
static_assert(ZPF_META_Group == kpidGroup, "metadata ID changed: Group");
static_assert(ZPF_META_Block == kpidBlock, "metadata ID changed: Block");
static_assert(ZPF_META_Comment == kpidComment, "metadata ID changed: Comment");
static_assert(ZPF_META_Position == kpidPosition, "metadata ID changed: Position");
static_assert(ZPF_META_Prefix == kpidPrefix, "metadata ID changed: Prefix");
static_assert(ZPF_META_NumSubDirs == kpidNumSubDirs, "metadata ID changed: NumSubDirs");
static_assert(ZPF_META_NumSubFiles == kpidNumSubFiles, "metadata ID changed: NumSubFiles");
static_assert(ZPF_META_UnpackVer == kpidUnpackVer, "metadata ID changed: UnpackVer");
static_assert(ZPF_META_Volume == kpidVolume, "metadata ID changed: Volume");
static_assert(ZPF_META_IsVolume == kpidIsVolume, "metadata ID changed: IsVolume");
static_assert(ZPF_META_Offset == kpidOffset, "metadata ID changed: Offset");
static_assert(ZPF_META_Links == kpidLinks, "metadata ID changed: Links");
static_assert(ZPF_META_NumBlocks == kpidNumBlocks, "metadata ID changed: NumBlocks");
static_assert(ZPF_META_NumVolumes == kpidNumVolumes, "metadata ID changed: NumVolumes");
static_assert(ZPF_META_TimeType == kpidTimeType, "metadata ID changed: TimeType");
static_assert(ZPF_META_Bit64 == kpidBit64, "metadata ID changed: Bit64");
static_assert(ZPF_META_BigEndian == kpidBigEndian, "metadata ID changed: BigEndian");
static_assert(ZPF_META_Cpu == kpidCpu, "metadata ID changed: Cpu");
static_assert(ZPF_META_PhySize == kpidPhySize, "metadata ID changed: PhySize");
static_assert(ZPF_META_HeadersSize == kpidHeadersSize, "metadata ID changed: HeadersSize");
static_assert(ZPF_META_Checksum == kpidChecksum, "metadata ID changed: Checksum");
static_assert(ZPF_META_Characts == kpidCharacts, "metadata ID changed: Characts");
static_assert(ZPF_META_Va == kpidVa, "metadata ID changed: Va");
static_assert(ZPF_META_Id == kpidId, "metadata ID changed: Id");
static_assert(ZPF_META_ShortName == kpidShortName, "metadata ID changed: ShortName");
static_assert(ZPF_META_CreatorApp == kpidCreatorApp, "metadata ID changed: CreatorApp");
static_assert(ZPF_META_SectorSize == kpidSectorSize, "metadata ID changed: SectorSize");
static_assert(ZPF_META_PosixAttrib == kpidPosixAttrib, "metadata ID changed: PosixAttrib");
static_assert(ZPF_META_SymLink == kpidSymLink, "metadata ID changed: SymLink");
static_assert(ZPF_META_Error == kpidError, "metadata ID changed: Error");
static_assert(ZPF_META_TotalSize == kpidTotalSize, "metadata ID changed: TotalSize");
static_assert(ZPF_META_FreeSpace == kpidFreeSpace, "metadata ID changed: FreeSpace");
static_assert(ZPF_META_ClusterSize == kpidClusterSize, "metadata ID changed: ClusterSize");
static_assert(ZPF_META_VolumeName == kpidVolumeName, "metadata ID changed: VolumeName");
static_assert(ZPF_META_LocalName == kpidLocalName, "metadata ID changed: LocalName");
static_assert(ZPF_META_Provider == kpidProvider, "metadata ID changed: Provider");
static_assert(ZPF_META_NtSecure == kpidNtSecure, "metadata ID changed: NtSecure");
static_assert(ZPF_META_IsAltStream == kpidIsAltStream, "metadata ID changed: IsAltStream");
static_assert(ZPF_META_IsAux == kpidIsAux, "metadata ID changed: IsAux");
static_assert(ZPF_META_IsDeleted == kpidIsDeleted, "metadata ID changed: IsDeleted");
static_assert(ZPF_META_IsTree == kpidIsTree, "metadata ID changed: IsTree");
static_assert(ZPF_META_Sha1 == kpidSha1, "metadata ID changed: Sha1");
static_assert(ZPF_META_Sha256 == kpidSha256, "metadata ID changed: Sha256");
static_assert(ZPF_META_ErrorType == kpidErrorType, "metadata ID changed: ErrorType");
static_assert(ZPF_META_NumErrors == kpidNumErrors, "metadata ID changed: NumErrors");
static_assert(ZPF_META_ErrorFlags == kpidErrorFlags, "metadata ID changed: ErrorFlags");
static_assert(ZPF_META_WarningFlags == kpidWarningFlags, "metadata ID changed: WarningFlags");
static_assert(ZPF_META_Warning == kpidWarning, "metadata ID changed: Warning");
static_assert(ZPF_META_NumStreams == kpidNumStreams, "metadata ID changed: NumStreams");
static_assert(ZPF_META_NumAltStreams == kpidNumAltStreams, "metadata ID changed: NumAltStreams");
static_assert(ZPF_META_AltStreamsSize == kpidAltStreamsSize, "metadata ID changed: AltStreamsSize");
static_assert(ZPF_META_VirtualSize == kpidVirtualSize, "metadata ID changed: VirtualSize");
static_assert(ZPF_META_UnpackSize == kpidUnpackSize, "metadata ID changed: UnpackSize");
static_assert(ZPF_META_TotalPhySize == kpidTotalPhySize, "metadata ID changed: TotalPhySize");
static_assert(ZPF_META_VolumeIndex == kpidVolumeIndex, "metadata ID changed: VolumeIndex");
static_assert(ZPF_META_SubType == kpidSubType, "metadata ID changed: SubType");
static_assert(ZPF_META_ShortComment == kpidShortComment, "metadata ID changed: ShortComment");
static_assert(ZPF_META_CodePage == kpidCodePage, "metadata ID changed: CodePage");
static_assert(ZPF_META_IsNotArcType == kpidIsNotArcType, "metadata ID changed: IsNotArcType");
static_assert(ZPF_META_PhySizeCantBeDetected == kpidPhySizeCantBeDetected,
              "metadata ID changed: PhySizeCantBeDetected");
static_assert(ZPF_META_ZerosTailIsAllowed == kpidZerosTailIsAllowed,
              "metadata ID changed: ZerosTailIsAllowed");
static_assert(ZPF_META_TailSize == kpidTailSize, "metadata ID changed: TailSize");
static_assert(ZPF_META_EmbeddedStubSize == kpidEmbeddedStubSize, "metadata ID changed: EmbeddedStubSize");
static_assert(ZPF_META_NtReparse == kpidNtReparse, "metadata ID changed: NtReparse");
static_assert(ZPF_META_HardLink == kpidHardLink, "metadata ID changed: HardLink");
static_assert(ZPF_META_INode == kpidINode, "metadata ID changed: INode");
static_assert(ZPF_META_StreamId == kpidStreamId, "metadata ID changed: StreamId");
static_assert(ZPF_META_ReadOnly == kpidReadOnly, "metadata ID changed: ReadOnly");
static_assert(ZPF_META_OutName == kpidOutName, "metadata ID changed: OutName");
static_assert(ZPF_META_CopyLink == kpidCopyLink, "metadata ID changed: CopyLink");
static_assert(ZPF_META_ArcFileName == kpidArcFileName, "metadata ID changed: ArcFileName");
static_assert(ZPF_META_IsHash == kpidIsHash, "metadata ID changed: IsHash");
static_assert(ZPF_META_ChangeTime == kpidChangeTime, "metadata ID changed: ChangeTime");
static_assert(ZPF_META_UserId == kpidUserId, "metadata ID changed: UserId");
static_assert(ZPF_META_GroupId == kpidGroupId, "metadata ID changed: GroupId");
static_assert(ZPF_META_DeviceMajor == kpidDeviceMajor, "metadata ID changed: DeviceMajor");
static_assert(ZPF_META_DeviceMinor == kpidDeviceMinor, "metadata ID changed: DeviceMinor");
static_assert(ZPF_META_DevMajor == kpidDevMajor, "metadata ID changed: DevMajor");
static_assert(ZPF_META_DevMinor == kpidDevMinor, "metadata ID changed: DevMinor");

struct ZpfMetadata {
  struct Column {
    int64_t id, kind, flags;
    std::string name;
  };
  CMyComPtr<IFolderFolder> provider;
  CMyComPtr<IArchiveGetRawProps> raw;
  std::shared_ptr<const ZpfOperationIdentity> identity;
  std::vector<Column> columns;
  // A read's string as upstream formats it, and a display text in UTF-8
  // (a string's, a raw value's), kept for their room: a read allocates
  // nothing once they fit.
  // ponytail: a handle keeps room for its longest such text until it closes
  // (a long archive comment's); if that ever matters, free them past a bound.
  UString wide;
  std::string display;
  // OK while the view's archive is as captured; CHANGED, or NO_MEM when
  // memory runs out examining it (ZpfOperationIdentity::check).
  int64_t check() const noexcept { return identity ? identity->check() : ZPFM_OK; }
};
namespace {
int64_t kind(VARTYPE t) {
  switch (t) {
  case VT_EMPTY:
    return ZPFM_KIND_NONE;
  case VT_BOOL:
    return ZPFM_KIND_BOOL;
  case VT_UI1:
  case VT_UI2:
  case VT_UI4:
  case VT_UI8:
    return ZPFM_KIND_U64;
  case VT_I1:
  case VT_I2:
  case VT_I4:
  case VT_I8:
    return ZPFM_KIND_I64;
  case VT_BSTR:
    return ZPFM_KIND_STR;
  case VT_FILETIME:
    return ZPF_META_TIME;
  default:
    return ZPF_META_UNKNOWN;
  }
}
// Every call here reads: a system error is the read's reason.
void check(HRESULT r) {
  if (r != S_OK)
    throw zpf_listing_result(r);
}
const ZpfMetadata::Column *find(const ZpfMetadata &m, int64_t id) {
  for (const auto &c : m.columns)
    if (c.id == id)
      return &c;
  return nullptr;
}
} // namespace
extern "C" int64_t zpf_metadata_abi_version(void) {
  return ZPF_METADATA_ABI_VERSION;
}
extern "C" int64_t zpf_metadata_open(const ZpfmFolder *f, ZpfMetadata **out) {
  ZpfCtxUse use(f);
  if (out)
    *out = nullptr;
  if (!out || !f || !f->Folder)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    auto m = std::make_unique<ZpfMetadata>();
    m->provider = f->Folder;
    m->identity = f->OpenIdentity;
    if (const int64_t now = m->check())
      return now;
    UInt32 n = 0;
    check(m->provider->GetNumberOfProperties(&n));
    for (UInt32 i = 0; i < n; ++i) {
      CMyComBSTR name;
      PROPID id;
      VARTYPE type;
      check(m->provider->GetPropertyInfo(i, &name, &id, &type));
      // Tree view has Details' columns: Flat View's Path Prefix is not one.
      if (find(*m, id) || (f->Tree && id == kpidPrefix))
        continue;
      const auto k = kind(type);
      int64_t flags = k == ZPF_META_UNKNOWN ? 0 : ZPF_META_SORTABLE;
      if (f->Provider == ZPFM_PROVIDER_FS &&
          (id == kpidSize || id == kpidNumSubDirs || id == kpidNumSubFiles))
        flags |= ZPF_META_LAZY;
      if (id > kpidDevMinor)
        flags |= ZPF_META_NAMED;
      m->columns.push_back({id, k, flags, zpf_property_name(id, name)});
    }
    m->provider->QueryInterface(IID_IArchiveGetRawProps, (void **)&m->raw);
    if (m->raw) {
      check(m->raw->GetNumRawProps(&n));
      for (UInt32 i = 0; i < n; ++i) {
        CMyComBSTR name;
        PROPID id;
        check(m->raw->GetRawPropInfo(i, &name, &id));
        // Native NT reparse comparison has a platform-specific decoder; don't
        // claim that comparator for opaque raw NT reparse data on POSIX.
        m->columns.push_back({ZPF_META_RAW_BASE + id, ZPFM_KIND_BYTES,
                              (id == kpidNtReparse ? 0 : ZPF_META_SORTABLE) | ZPF_META_NAMED,
                              zpf_property_name(id, name)});
      }
    }
    if (const int64_t now = m->check())
      return now;
    *out = m.release();
    return ZPFM_OK;
  });
}
extern "C" void zpf_metadata_close(ZpfMetadata *m) {
  delete m;
}
// An open handle answers from the provider it retained, the listing as it
// was read, after another program changes or removes the source (the panel
// keeps its rows: DIVERGENCES.md, "A refresh that fails keeps the list");
// only a new handle, and zpf_metadata_resort, refuse a changed source. Nothing acts on
// it: the gate and each operation check the archive's identity.
extern "C" int64_t zpf_metadata_count(const ZpfMetadata *m) {
  return !m ? ZPFM_ERR_INVALID_ARG : (int64_t)m->columns.size();
}
extern "C" int64_t zpf_metadata_column(const ZpfMetadata *m, int64_t i, ZpfMetadataColumn *out) {
  if (out)
    *out = {};
  if (!m || !out || i < 0 || (uint64_t)i >= m->columns.size())
    return ZPFM_ERR_INVALID_ARG;
  const auto &c = m->columns[i];
  *out = {c.id, c.kind, c.flags, c.name.c_str()};
  return ZPFM_OK;
}
extern "C" int64_t zpf_metadata_get(ZpfMetadata *m, int64_t item, int64_t id, ZpfMetadataValue *out,
                                    char *buffer, int64_t capacity) {
  if (out)
    *out = {};
  if (!m || !out || item < 0 || !(capacity == 0 || (capacity > 0 && buffer)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (!find(*m, id))
      return ZPFM_ERR_NOT_SUPPORTED;
    UInt32 n;
    check(m->provider->GetNumberOfItems(&n));
    if ((uint64_t)item >= n)
      return ZPFM_ERR_INVALID_ARG;
    ZpfMetadataValue v{};
    // The display text: a number's, a size's or a time's in shortText, any
    // other in m->display. A string's text is its display text up to a NUL
    // in it (UTF-8 makes U+0000 a NUL byte and nothing else one).
    char shortText[64] = "";
    const char *display = shortText;
    size_t displaySize = 0, textSize = 0;
    bool hasText = false;
    const void *bytes = nullptr;
    if (id >= ZPF_META_RAW_BASE) {
      const void *data = nullptr;
      UInt32 size = 0, type = 0;
      check(m->raw->GetRawProp(item, id - ZPF_META_RAW_BASE, &data, &size, &type));
      if (size) {
        if (!data || type != NPropDataType::kRaw)
          return ZPFM_ERR_NOT_SUPPORTED;
        bytes = data;
        v.kind = ZPFM_KIND_BYTES;
        v.byte_count = size;
        m->display.resize(size_t(size) * 2);
        for (UInt32 i = 0; i < size; ++i) {
          const unsigned b = static_cast<const unsigned char *>(data)[i];
          m->display[2 * size_t(i)] = "0123456789ABCDEF"[b >> 4];
          m->display[2 * size_t(i) + 1] = "0123456789ABCDEF"[b & 15];
        }
        display = m->display.data();
        displaySize = m->display.size();
      }
    } else {
      CPropVariant p;
      check(m->provider->GetProperty(item, id, &p));
      v.kind = kind(p.vt);
      switch (p.vt) {
      case VT_EMPTY:
        break;
      case VT_BOOL:
        v.number = p.boolVal != VARIANT_FALSE;
        break;
      case VT_UI1:
        v.number = p.bVal;
        break;
      case VT_UI2:
        v.number = p.uiVal;
        break;
      case VT_UI4:
        v.number = p.ulVal;
        break;
      case VT_UI8:
        std::memcpy(&v.number, &p.uhVal.QuadPart, 8);
        break;
      case VT_I1:
        v.number = p.cVal;
        break;
      case VT_I2:
        v.number = p.iVal;
        break;
      case VT_I4:
        v.number = p.lVal;
        break;
      case VT_I8:
        v.number = p.hVal.QuadPart;
        break;
      case VT_BSTR:
        hasText = true;
        break;
      case VT_FILETIME: {
        uint64_t ticks = ((uint64_t)p.filetime.dwHighDateTime << 32) | p.filetime.dwLowDateTime;
        std::memcpy(&v.number, &ticks, 8);
        v.precision = p.wReserved1;
        v.nanosecond_tail =
            (p.wReserved1 == 3 || p.wReserved1 == 24 || p.wReserved1 == 25) ? p.wReserved2 : 0;
        break;
      }
      default:
        return ZPFM_ERR_NOT_SUPPORTED;
      }
      if (p.vt == VT_FILETIME) {
        // In local time at the time itself, as the panels show it.
        displaySize = zpf::time_text((uint64_t(p.filetime.dwHighDateTime) << 32) | p.filetime.dwLowDateTime,
                                     p.wReserved1, p.wReserved3 == 0 ? p.wReserved2 : 100,
                                     kTimestampPrintLevel_NS, false, shortText);
      } else if (zpf::size_prop(UInt32(id)) && (p.vt == VT_UI8 || p.vt == VT_UI4 || p.vt == VT_UI2)) {
        // A size, as upstream's list shows it (PanelListNotify.cpp): grouped.
        displaySize = zpf::grouped(uint64_t(v.number), shortText);
      } else if (p.vt == VT_BSTR) {
        ConvertPropertyToString2(m->wide, p, id, 9);
        zpf::assign_utf8(m->display, m->wide);
        display = m->display.data();
        displaySize = m->display.size();
        textSize = std::strlen(display);
      } else {
        // ConvertPropertyToString2's text of any other value, which is
        // ASCII, without its UString.
        ConvertPropertyToShortString2(shortText, p, id, 9);
        displaySize = std::strlen(shortText);
      }
    }
    // An archive's text crosses at most kArchiveTextMax bytes (DIVERGENCES.md):
    // a longer one is cut, " ..." after it. Text and display with their NULs,
    // then the bytes, all in the caller's buffer.
    const size_t textKept = zpf::archive_cut(display, textSize);
    const size_t displayKept = zpf::archive_cut(display, displaySize);
    const auto room = [](size_t kept, size_t size) {
      return kept + (kept < size ? 4 : 0) + 1;
    };
    const uint64_t need =
        (hasText ? room(textKept, textSize) : 0) + room(displayKept, displaySize) + uint64_t(v.byte_count);
    if ((uint64_t)capacity < need)
      return (int64_t)need;
    char *at = buffer;
    const auto put = [&](size_t kept, size_t size) {
      const char *start = at;
      std::memcpy(at, display, kept);
      at += kept;
      if (kept < size) {
        std::memcpy(at, " ...", 4);
        at += 4;
      }
      *at++ = 0;
      return start;
    };
    if (hasText)
      v.text = put(textKept, textSize);
    v.display = put(displayKept, displaySize);
    if (bytes) {
      std::memcpy(at, bytes, size_t(v.byte_count));
      v.bytes = at;
    }
    *out = v;
    return ZPFM_OK;
  });
}
extern "C" int64_t zpf_metadata_resort(ZpfmFolder *f, int64_t id, int64_t ascending) {
  ZpfCtxUse use(f);
  ZpfMetadata *raw = nullptr;
  auto r = zpf_metadata_open(f, &raw);
  if (r)
    return r;
  std::unique_ptr<ZpfMetadata> m(raw);
  const auto c = find(*m, id);
  if (id != ZPF_META_NoProperty && (!c || !(c->flags & ZPF_META_SORTABLE)))
    return ZPFM_ERR_NOT_SUPPORTED;
  return zpf::entry([&]() -> int64_t {
    // Materialize reads before comparison: failed metadata never becomes an
    // apparently successful empty-value sort. Provider comparators stay in
    // core.
    UInt32 n;
    check(m->provider->GetNumberOfItems(&n));
    std::vector<char> buffer(256);
    for (UInt32 i = 0; id != ZPF_META_NoProperty && i < n; ++i) {
      ZpfMetadataValue v{};
      r = zpf_metadata_get(m.get(), i, id, &v, buffer.data(), (int64_t)buffer.size());
      if (r > 0) {
        buffer.resize((size_t)r);
        r = zpf_metadata_get(m.get(), i, id, &v, buffer.data(), r);
      }
      if (r)
        return r > 0 ? ZPFM_ERR_INTERNAL : r;
    }
    std::unique_ptr<ZpfmSortState> previous(f->Sort ? new ZpfmSortState(*f->Sort) : nullptr);
    r = zpf_sort_property(f, id >= ZPF_META_RAW_BASE ? id - ZPF_META_RAW_BASE : id, (INT64_C(1) << 40) + id,
                          ascending, id >= ZPF_META_RAW_BASE);
    if (const int64_t now = m->check()) {
      delete f->Sort;
      f->Sort = previous.release();
      return now;
    }
    return r;
  });
}
extern "C" int64_t zpf_metadata_scan(ZpfmFolder *f, int64_t item, const ZpfmReadCallbacks *cb) {
  ZpfCtxUse use(f);
  if (!f || !f->Folder || item < 0 || (cb && cb->struct_size != sizeof(*cb)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return zpf_fs_metadata_scan(f, item, cb); });
}
extern "C" int64_t zpf_metadata_scan_operated(ZpfmFolder *f, const ZpfmReadCallbacks *cb, int64_t *counted,
                                              int64_t *failed) {
  ZpfCtxUse use(f);
  if (!f || !f->Folder || !counted || !failed || (cb && cb->struct_size != sizeof(*cb)))
    return ZPFM_ERR_INVALID_ARG;
  *counted = 0;
  *failed = -1;
  return zpf::entry([&]() -> int64_t {
    if (f->Provider != ZPFM_PROVIDER_FS)
      return ZPFM_OK;
    int64_t size = 0;
    int64_t r = zpfm_folder_sel_count(f, ZPFM_SEL_OPERATED, &size);
    if (r != ZPFM_OK)
      return r;
    std::vector<int64_t> items((size_t)size);
    int64_t count = 0;
    if ((r = zpf_display_selection(f, ZPFM_SEL_OPERATED, items.data(), size, &count)) != ZPFM_OK)
      return r;
    items.resize(size_t(std::min(count, size)));
    // As upstream's EditItem, every folder is counted: one that cannot be
    // (upstream counts it as empty, silently) is said once, the first; a
    // cancel, or running out of memory or descriptors, stops it.
    int64_t first = ZPFM_OK;
    for (const int64_t item : items) {
      ZpfmProp folder = {};
      if ((r = zpfm_folder_get_item_prop(f, item, ZPFM_ITEM_PROP_IS_FOLDER, &folder, nullptr, 0)) != ZPFM_OK)
        return r;
      if (folder.kind != ZPFM_KIND_BOOL || !folder.v.i64)
        continue;
      r = zpf_fs_metadata_scan(f, item, cb);
      if (r == ZPFM_ERR_ABORTED || r == ZPFM_ERR_NO_MEM || r == ZPFM_ERR_TOO_MANY_FILES)
        return r;
      if (r == ZPFM_OK) {
        ++*counted;
      } else if (first == ZPFM_OK) {
        first = r;
        *failed = item;
      }
    }
    return first;
  });
}
