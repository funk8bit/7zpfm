// UI-independent Properties snapshot. PanelMenu.cpp's enumeration order;
// filesystem shell-properties maps to the same read-only property presentation.
#define ZPFM_API __attribute__((visibility("default")))
#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/PropIDUtils.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariantConv.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../ops/zpf_folder.h"
#include "../../abi/text/zpfm_text.h"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/display/zpfm_display.h"
// Source marker understood by port/i18n/extract.py; no toolkit dependency.
#include "text.hpp"
#include "display_text.hpp"
#include "open_errors.hpp"
#include "../ops/archive_identity.hpp"
#include "../ops/archive_names.hpp"
#include "../../abi/naming/zpfm_naming.h"
#include "../os/ustring_text.hpp"
#include <algorithm>
#include <cstdio>
#include <climits>
#include <mutex>
#include <memory>
#include <new>
#include <string>
using NWindows::NCOM::CPropVariant;
struct ZpfmProperties {
  struct Row {
    std::string name, value;
  };
  std::vector<Row> rows;
};
namespace {
using zpf::Text;
std::string utf8(const UString &s) {
  return zpf::utf8(s);
}
const char *names[] = {"",
                       "",
                       "",
                       ZPF_TEXT("Path"),
                       ZPF_TEXT("Name"),
                       ZPF_TEXT("Extension"),
                       ZPF_TEXT("Folder"),
                       ZPF_TEXT("Size"),
                       ZPF_TEXT("Packed Size"),
                       ZPF_TEXT("Attributes"),
                       ZPF_TEXT("Created"),
                       ZPF_TEXT("Accessed"),
                       ZPF_TEXT("Modified"),
                       ZPF_TEXT("Solid"),
                       ZPF_TEXT("Commented"),
                       ZPF_TEXT("Encrypted"),
                       ZPF_TEXT("Split Before"),
                       ZPF_TEXT("Split After"),
                       ZPF_TEXT("Dictionary"),
                       ZPF_TEXT("CRC"),
                       ZPF_TEXT("Type"),
                       ZPF_TEXT("Anti"),
                       ZPF_TEXT("Method"),
                       ZPF_TEXT("Host OS"),
                       ZPF_TEXT("File System"),
                       ZPF_TEXT("User"),
                       ZPF_TEXT("Group"),
                       ZPF_TEXT("Block"),
                       ZPF_TEXT("Comment"),
                       ZPF_TEXT("Position"),
                       ZPF_TEXT("Path Prefix"),
                       ZPF_TEXT("Folders"),
                       ZPF_TEXT("Files"),
                       ZPF_TEXT("Version"),
                       ZPF_TEXT("Volume"),
                       ZPF_TEXT("Multivolume"),
                       ZPF_TEXT("Offset"),
                       ZPF_TEXT("Links"),
                       ZPF_TEXT("Blocks"),
                       ZPF_TEXT("Volumes"),
                       "",
                       ZPF_TEXT("64-bit"),
                       ZPF_TEXT("Big-endian"),
                       ZPF_TEXT("CPU"),
                       ZPF_TEXT("Physical Size"),
                       ZPF_TEXT("Headers Size"),
                       ZPF_TEXT("Checksum"),
                       ZPF_TEXT("Characteristics"),
                       ZPF_TEXT("Virtual Address"),
                       ZPF_TEXT("ID"),
                       ZPF_TEXT("Short Name"),
                       ZPF_TEXT("Creator Application"),
                       ZPF_TEXT("Sector Size"),
                       ZPF_TEXT("Mode"),
                       ZPF_TEXT("Symbolic Link"),
                       ZPF_TEXT("Error"),
                       ZPF_TEXT("Total Size"),
                       ZPF_TEXT("Free Space"),
                       ZPF_TEXT("Cluster Size"),
                       ZPF_TEXT("Label"),
                       ZPF_TEXT("Local Name"),
                       ZPF_TEXT("Provider"),
                       ZPF_TEXT("NT Security"),
                       ZPF_TEXT("Alternate Stream"),
                       ZPF_TEXT("Aux"),
                       ZPF_TEXT("Deleted"),
                       ZPF_TEXT("Is Tree"),
                       ZPF_TEXT("SHA-1"),
                       ZPF_TEXT("SHA-256"),
                       ZPF_TEXT("Error Type"),
                       ZPF_TEXT("Errors"),
                       ZPF_TEXT("Errors"),
                       ZPF_TEXT("Warnings"),
                       ZPF_TEXT("Warning"),
                       ZPF_TEXT("Streams"),
                       ZPF_TEXT("Alternate Streams"),
                       ZPF_TEXT("Alternate Streams Size"),
                       ZPF_TEXT("Virtual Size"),
                       ZPF_TEXT("Unpack Size"),
                       ZPF_TEXT("Total Physical Size"),
                       ZPF_TEXT("Volume Index"),
                       ZPF_TEXT("SubType"),
                       ZPF_TEXT("Short Comment"),
                       ZPF_TEXT("Code Page"),
                       ZPF_TEXT("Is not archive type"),
                       ZPF_TEXT("Physical Size can't be detected"),
                       ZPF_TEXT("Zeros Tail Is Allowed"),
                       ZPF_TEXT("Tail Size"),
                       ZPF_TEXT("Embedded Stub Size"),
                       ZPF_TEXT("Link"),
                       ZPF_TEXT("Hard Link"),
                       ZPF_TEXT("iNode"),
                       ZPF_TEXT("Stream ID"),
                       ZPF_TEXT("Read-only"),
                       ZPF_TEXT("Out Name"),
                       ZPF_TEXT("Copy Link"),
                       ZPF_TEXT("ArcFileName"),
                       ZPF_TEXT("IsHash"),
                       ZPF_TEXT("Metadata Changed"),
                       ZPF_TEXT("User ID"),
                       ZPF_TEXT("Group ID"),
                       ZPF_TEXT("Device Major"),
                       ZPF_TEXT("Device Minor"),
                       ZPF_TEXT("Dev Major"),
                       ZPF_TEXT("Dev Minor")};
static_assert(sizeof(names) / sizeof(*names) == kpid_NUM_DEFINED, "property names");
std::string nameOf(const Text &t, PROPID id, const wchar_t *name) {
  if (id < kpid_NUM_DEFINED && *names[id])
    return t(names[id]);
  return name ? utf8(UString(name)) : std::to_string(id);
}
using zpf::grouped;
UInt64 number(const CPropVariant &v) {
  switch (v.vt) {
  case VT_UI8:
    return v.uhVal.QuadPart;
  case VT_UI4:
    return v.ulVal;
  case VT_UI2:
    return v.uiVal;
  case VT_BOOL:
    return v.boolVal != VARIANT_FALSE;
  default:
    return 0;
  }
}
// Upstream's GetOpenArcErrorMessage: one line per flag, then any unknown bits.
std::string flagsText(const Text &t, UInt64 flags) {
  const char *errors[] = {ZPF_TEXT("Is not archive"),
                          ZPF_TEXT("Headers Error"),
                          ZPF_TEXT("Headers Error : Wrong password?"),
                          ZPF_TEXT("Unavailable start of archive"),
                          ZPF_TEXT("Unconfirmed start of archive"),
                          ZPF_TEXT("Unexpected end of data"),
                          ZPF_TEXT("There are some data after the end of the payload data"),
                          ZPF_TEXT("Unsupported compression method"),
                          ZPF_TEXT("Unsupported feature"),
                          ZPF_TEXT("Data error"),
                          ZPF_TEXT("CRC failed")};
  std::string text;
  for (unsigned i = 0; i < 11; i++)
    if (flags & (UInt64(1) << i)) {
      if (!text.empty())
        text += '\n';
      text += t(errors[i]);
    }
  if (flags >> 11) {
    if (!text.empty())
      text += '\n';
    char hex[32];
    std::snprintf(hex, sizeof(hex), "0x%X", (unsigned)(flags & ~UInt64(2047)));
    text += hex;
  }
  return text;
}
// A nested level's private copy: its Properties name where the user sees
// the archive, inside the outer archive, as the pane does, not the copy,
// which goes once the level is left (7zFM names its temporary copy).
// DIVERGENCES.md, "Archives inside archives".
struct NestedPaths {
  std::string stage; // the copy's private folder
  std::string shown; // the folder the level is in, as the pane shows it
  std::string map(const std::string &value) const {
    if (stage.empty() || value.size() <= stage.size() || value.compare(0, stage.size(), stage) ||
        value[stage.size()] != '/')
      return value;
    return shown + value.substr(stage.size());
  }
};
thread_local const NestedPaths *nestedPaths = nullptr;
// A level's path as the address shows it (archiveShownPath).
std::string shownName(const std::string &identity) {
  return zpf::archiveShownPath(identity);
}
// The outer file, then each nested member as the pane shows it.
std::string shownLevel(const ZpfOperationIdentity &id) {
  if (!id.parent)
    return id.source.path;
  const auto &parent = *id.parent;
  return shownLevel(parent) + "/" +
         shownName(parent.directory.empty() ? id.member : parent.directory + "/" + id.member);
}
NestedPaths nestedPathsOf(const ZpfmFolder *f) {
  NestedPaths paths;
  const auto &id = f->OpenIdentity;
  std::vector<std::string> parts;
  if (!id || !id->parent || !zpf::archiveParts(id->member, parts) || (parts.size() == 1 && parts[0].empty()))
    return paths;
  // The copy is <stage>/<the member's path as upstream writes it>.
  const std::string raw = zpf::archiveWrittenPath(parts, true);
  const std::string &copy = id->source.path;
  if (copy.size() <= raw.size() + 1 || copy.compare(copy.size() - raw.size(), raw.size(), raw) ||
      copy[copy.size() - raw.size() - 1] != '/')
    return paths;
  paths.stage = copy.substr(0, copy.size() - raw.size() - 1);
  const auto &parent = *id->parent;
  paths.shown = shownLevel(parent) + (parent.directory.empty() ? "" : "/" + shownName(parent.directory));
  return paths;
}
void add(ZpfmProperties &s, const Text &t, PROPID id, const wchar_t *name, const CPropVariant &v) {
  if (v.vt == VT_EMPTY)
    return;
  std::string text;
  if (id == kpidErrorFlags || id == kpidWarningFlags) {
    UInt64 flags = number(v);
    if (!flags)
      return;
    text = flagsText(t, flags);
  } else if (zpf::size_prop(id) && (v.vt == VT_UI8 || v.vt == VT_UI4 || v.vt == VT_UI2))
    text = grouped(number(v));
  else if (v.vt == VT_FILETIME)
    // In local time at the time itself, as the panels show it.
    text =
        zpf::time_text((uint64_t(v.filetime.dwHighDateTime) << 32) | v.filetime.dwLowDateTime, v.wReserved1,
                       v.wReserved3 == 0 ? v.wReserved2 : 100, kTimestampPrintLevel_NS, false);
  else {
    UString u;
    ConvertPropertyToString2(u, v, id, 9);
    text = utf8(u);
  }
  if (text.empty())
    return;
  if (id == kpidPath && nestedPaths)
    text = nestedPaths->map(text);
  if (id == kpidErrorType)
    s.rows.push_back(
        {t(ZPF_TEXT("Open WARNING:")), t(ZPF_TEXT("Cannot open the file as expected archive type"))});
  // An archive's text crosses at most kArchiveTextMax bytes, Copy's too.
  s.rows.push_back({nameOf(t, id, name), zpf::archive_text(std::move(text))});
}
void sep(ZpfmProperties &s, bool small = false) {
  s.rows.push_back({small ? "----------------" : "------------------------", ""});
}
void addNumber(ZpfmProperties &s, const Text &t, PROPID id, UInt64 n) {
  CPropVariant v = n;
  add(s, t, id, nullptr, v);
}
// A property that cannot be read for want of memory throws: Properties says
// so rather than leaving the row out, as upstream does.
bool readable(HRESULT h) {
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  return h == S_OK;
}
UInt64 itemNumber(IFolderFolder *f, UInt32 i, PROPID id) {
  CPropVariant v;
  if (!readable(f->GetProperty(i, id, &v)))
    return 0;
  return number(v);
}
const PROPID special[] = {kpidPath,    kpidType,         kpidErrorType, kpidError,   kpidErrorFlags,
                          kpidWarning, kpidWarningFlags, kpidOffset,    kpidPhySize, kpidTailSize};
void build(ZpfmFolder *f, ZpfmProperties &s, const Text &t) {
  const NestedPaths nested = nestedPathsOf(f);
  struct Scope {
    const NestedPaths *previous;
    ~Scope() { nestedPaths = previous; }
  } scope{nestedPaths};
  nestedPaths = &nested;
  // The operated items, read once (in Tree view its operated items); a
  // selection that cannot be read gives its own reason, out of memory too.
  int64_t count = 0;
  int64_t r = zpf_display_selection(f, ZPFM_SEL_OPERATED, nullptr, 0, &count);
  if (r != ZPFM_OK)
    throw r;
  std::vector<int64_t> items(static_cast<size_t>(count));
  if ((r = zpf_display_selection(f, ZPFM_SEL_OPERATED, items.data(), count, &count)) != ZPFM_OK)
    throw r;
  if (static_cast<size_t>(count) != items.size())
    throw int64_t(ZPFM_ERR_INTERNAL);
  IFolderFolder *folder = f->Folder;
  if (count == 1) {
    const int64_t index = items[0];
    UInt32 n = 0;
    if (readable(folder->GetNumberOfProperties(&n)))
      for (UInt32 i = 0; i < n; i++) {
        CMyComBSTR name;
        PROPID id;
        VARTYPE type;
        CPropVariant value;
        if (readable(folder->GetPropertyInfo(i, &name, &id, &type)) &&
            readable(folder->GetProperty((UInt32)index, id, &value)))
          add(s, t, id, name, value);
      }
    CMyComPtr<IArchiveGetRawProps> raw;
    folder->QueryInterface(IID_IArchiveGetRawProps, (void **)&raw);
    if (raw && readable(raw->GetNumRawProps(&n)))
      for (UInt32 i = 0; i < n; i++) {
        CMyComBSTR name;
        PROPID id;
        const void *data;
        UInt32 size, type;
        if (!readable(raw->GetRawPropInfo(i, &name, &id)) ||
            !readable(raw->GetRawProp((UInt32)index, id, &data, &size, &type)) || !size)
          continue;
        std::string text;
        if (id == kpidNtSecure) {
          AString a;
          ConvertNtSecureToString((const Byte *)data, size, a);
          text = a.Ptr();
        } else if (size > 256)
          text = t(ZPF_TEXT("data:%1"), std::to_string(size).c_str());
        else {
          const char *hex =
              (size <= 8 && (id == kpidCRC || id == kpidChecksum)) ? "0123456789ABCDEF" : "0123456789abcdef";
          for (UInt32 j = 0; j < size; j++) {
            Byte b = ((const Byte *)data)[j];
            text += hex[b >> 4];
            text += hex[b & 15];
          }
        }
        s.rows.push_back({nameOf(t, id, name), zpf::archive_text(std::move(text))});
      }
    sep(s);
  } else if (count > 1) {
    UInt64 size = 0, pack = 0, files = 0, dirs = 0;
    for (const int64_t index : items) {
      size += itemNumber(folder, index, kpidSize);
      pack += itemNumber(folder, index, kpidPackSize);
      if (itemNumber(folder, index, kpidIsDir)) {
        dirs += 1 + itemNumber(folder, index, kpidNumSubDirs);
        files += itemNumber(folder, index, kpidNumSubFiles);
      } else
        files++;
    }
    s.rows.push_back({"", t(ZPF_TEXT("%1 object(s) selected"), std::to_string(count).c_str())});
    if (dirs)
      addNumber(s, t, kpidNumSubDirs, dirs);
    if (files)
      addNumber(s, t, kpidNumSubFiles, files);
    addNumber(s, t, kpidSize, size);
    if (f->Provider != ZPFM_PROVIDER_FS && f->Provider != ZPFM_PROVIDER_VOLUMES)
      addNumber(s, t, kpidPackSize, pack);
    sep(s);
  }
  // FS has no shell property sheet here: use the canonical parent identity.
  if (f->Provider == ZPFM_PROVIDER_FS || f->Provider == ZPFM_PROVIDER_VOLUMES) {
    s.rows.push_back({t(ZPF_TEXT("Path")), f->Path.Ptr()});
    return;
  }
  CPropVariant path;
  if (readable(folder->GetFolderProperty(kpidPath, &path)))
    add(s, t, kpidName, L"Path", path);
  CMyComPtr<IFolderProperties> fp;
  folder->QueryInterface(IID_IFolderProperties, (void **)&fp);
  UInt32 n = 0;
  if (fp && readable(fp->GetNumberOfFolderProperties(&n)))
    for (UInt32 i = 0; i < n; i++) {
      CMyComBSTR name;
      PROPID id;
      VARTYPE type;
      CPropVariant v;
      if (readable(fp->GetFolderPropertyInfo(i, &name, &id, &type)) &&
          readable(folder->GetFolderProperty(id, &v)))
        add(s, t, id, name, v);
    }
  CMyComPtr<IGetFolderArcProps> get;
  folder->QueryInterface(IID_IGetFolderArcProps, (void **)&get);
  CMyComPtr<IFolderArcProps> arcs;
  if (get)
    get->GetFolderArcProps(&arcs);
  if (!arcs)
    return;
  UInt32 levels = 0;
  arcs->GetArcNumLevels(&levels);
  for (UInt32 l = levels; l > 0; l--) {
    UInt32 level = l - 1;
    if (readable(arcs->GetArcNumProps(level, &n))) {
      sep(s);
      for (PROPID id : special) {
        CPropVariant v;
        if (readable(arcs->GetArcProp(level, id, &v)))
          add(s, t, id, nullptr, v);
      }
      for (UInt32 i = 0; i < n; i++) {
        CMyComBSTR name;
        PROPID id;
        VARTYPE type;
        CPropVariant v;
        if (readable(arcs->GetArcPropInfo(level, i, &name, &id, &type)) &&
            readable(arcs->GetArcProp(level, id, &v)))
          add(s, t, id, name, v);
      }
    }
    if (level > 0 && readable(arcs->GetArcNumProps2(level, &n))) {
      sep(s, true);
      for (UInt32 i = 0; i < n; i++) {
        CMyComBSTR name;
        PROPID id;
        VARTYPE type;
        CPropVariant v;
        if (readable(arcs->GetArcPropInfo2(level, i, &name, &id, &type)) &&
            readable(arcs->GetArcProp2(level, id, &v)))
          add(s, t, id, name, v);
      }
    }
  }
  bool needSep = true;
  for (PROPID id : special) {
    CPropVariant v;
    if (!readable(arcs->GetArcProp(levels, id, &v)))
      continue;
    if (needSep) {
      sep(s);
      sep(s);
      needSep = false;
    }
    add(s, t, id, nullptr, v);
  }
}
// Upstream's ErrorInfo_Print.
void errorInfo(std::string &s, const zpf::ArcLevel &level, const Text &t) {
  if (level.errorFlags)
    s += flagsText(t, level.errorFlags) + '\n';
  if (!level.error.empty())
    s += level.error + '\n';
  if (level.warningFlags) {
    s += nameOf(t, kpidWarningFlags, L"Warnings") + ":\n";
    s += flagsText(t, level.warningFlags) + '\n';
  }
  if (!level.warning.empty())
    s += nameOf(t, kpidWarning, L"Warning") + ": " + level.warning + '\n';
}
// Upstream's MyFormatNew with one argument.
std::string formatted(const Text &t, const char *source, const std::string &argument) {
  std::string text = t(source);
  const auto at = text.find("{0}");
  if (at != std::string::npos)
    text.replace(at, 3, argument);
  return text;
}
std::string braced(const std::string &type) {
  return "[" + type + "]";
}
// A level property that cannot be read for want of memory throws: the
// archive's errors and warnings are never left out for that.
HRESULT levelProp(IFolderArcProps *arcs, UInt32 level, PROPID id, CPropVariant &v) {
  const HRESULT h = arcs->GetArcProp(level, id, &v);
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  return h;
}
std::string levelText(IFolderArcProps *arcs, UInt32 level, PROPID id) {
  CPropVariant v;
  if (levelProp(arcs, level, id, v) != S_OK || v.vt == VT_EMPTY)
    return {};
  return v.vt == VT_BSTR ? utf8(UString(v.bstrVal)) : "?";
}
UInt32 levelFlags(IFolderArcProps *arcs, UInt32 level, PROPID id) {
  CPropVariant v;
  if (levelProp(arcs, level, id, v) != S_OK)
    return 0;
  return (UInt32)number(v);
}
} // namespace
namespace zpf {
std::vector<ArcLevel> arc_levels(IFolderFolder *folder) {
  std::vector<ArcLevel> levels;
  CMyComPtr<IGetFolderArcProps> get;
  if (folder)
    folder->QueryInterface(IID_IGetFolderArcProps, (void **)&get);
  CMyComPtr<IFolderArcProps> arcs;
  if (get)
    get->GetFolderArcProps(&arcs);
  if (!arcs)
    return levels;
  UInt32 count = 0;
  if (arcs->GetArcNumLevels(&count) != S_OK)
    count = 0;
  for (UInt32 level = 0; level <= count; level++) {
    ArcLevel l;
    l.path = levelText(arcs, level, kpidPath);
    l.type = levelText(arcs, level, kpidType);
    l.errorType = levelText(arcs, level, kpidErrorType);
    l.error = levelText(arcs, level, kpidError);
    l.warning = levelText(arcs, level, kpidWarning);
    l.errorFlags = levelFlags(arcs, level, kpidErrorFlags);
    l.warningFlags = levelFlags(arcs, level, kpidWarningFlags);
    levels.push_back(std::move(l));
  }
  return levels;
}
uint64_t arc_physical_size(IFolderFolder *folder) {
  CMyComPtr<IGetFolderArcProps> get;
  if (folder)
    folder->QueryInterface(IID_IGetFolderArcProps, (void **)&get);
  CMyComPtr<IFolderArcProps> arcs;
  if (get)
    get->GetFolderArcProps(&arcs);
  if (!arcs)
    return 0;
  for (const PROPID id : {(PROPID)kpidTotalPhySize, (PROPID)kpidPhySize}) {
    CPropVariant v;
    if (levelProp(arcs, 0, id, v) == S_OK && v.vt != VT_EMPTY)
      return number(v);
  }
  return 0;
}
std::string open_result_text(const std::vector<ArcLevel> &levels, const std::string &name, bool opened,
                             const Text &t, bool encrypted) {
  std::string s;
  const size_t open = levels.empty() ? 0 : levels.size() - 1;
  for (size_t i = 0; i < open; i++) {
    const auto &level = levels[i];
    if (!level.errorFlags && !level.warningFlags && level.error.empty() && level.warning.empty() &&
        level.errorType.empty())
      continue;
    if (s.empty())
      s += name + '\n';
    if (i != 0)
      s += level.path + '\n';
    errorInfo(s, level, t);
    if (!level.errorType.empty()) {
      s += nameOf(t, kpidWarning, L"Warning") + '\n';
      if (level.errorType == level.type)
        s += t(ZPF_TEXT("The archive is open with offset")) + '\n';
      else {
        s += formatted(t, ZPF_TEXT("Cannot open the file as {0} archive"), braced(level.errorType)) + '\n';
        s += formatted(t, ZPF_TEXT("The file is open as {0} archive"), braced(level.type)) + '\n';
      }
    }
  }
  const ArcLevel none;
  const auto &nonOpen = levels.empty() ? none : levels.back();
  if (!nonOpen.errorType.empty() || !opened) {
    s += name + '\n';
    if (open)
      s += nonOpen.path + '\n';
    // As upstream's ExtractCallback: an encrypted archive when a password was
    // asked, whatever type it seemed. The name is on the line above, so the
    // wording goes without it and the quotes around it.
    // ZPF: upstream strips every "''" of the message, a translation's own too;
    // here only the quotes the missing name leaves go, the typographic ones a
    // catalogue puts around it too („{0}“, «{0}», « {0} », 「{0}」, “{0}”),
    // with the space before them.
    const std::string unnamed = "\x01";
    std::string m =
        !opened && encrypted
            ? formatted(t, ZPF_TEXT("Cannot open encrypted archive '{0}'. Wrong password?"), unnamed)
        : nonOpen.errorType.empty()
            ? formatted(t, ZPF_TEXT("Cannot open file '{0}' as archive"), unnamed)
            : formatted(t, ZPF_TEXT("Cannot open the file as {0} archive"), braced(nonOpen.errorType));
    const auto drop = [&m](const std::string &quoted) {
      for (auto at = m.find(quoted); at != std::string::npos; at = m.find(quoted))
        m.erase(at, quoted.size());
    };
    static const char *const quotes[][2] = {{"'", "'"}, {"\"", "\""}, {"„", "“"},  {"“", "”"},
                                            {"‘", "’"}, {"«", "»"},   {"「", "」"}};
    // A space, a no-break space or a narrow one; the empty one last.
    static const char *const spaces[] = {" ", "\u00a0", "\u202f", ""};
    for (const auto &q : quotes)
      for (const char *inside : spaces)
        for (const char *before : spaces)
          drop(before + (q[0] + (inside + unnamed + inside)) + q[1]);
    drop(unnamed);
    s += m + '\n';
    errorInfo(s, nonOpen, t);
  }
  if (!s.empty() && s.back() == '\n')
    s.pop_back();
  return s;
}
int64_t open_result_reason(const std::vector<ArcLevel> &levels, bool opened) {
  if (!opened)
    return ZPFM_ERR_NO_FORMAT;
  for (const auto &level : levels)
    if (level.errorFlags & kpv_ErrorFlags_UnexpectedEnd)
      return ZPFM_ERR_UNEXPECTED_END;
  return ZPFM_ERR_DATA;
}
std::string non_open_text(const std::vector<ArcLevel> &levels, const Text &t) {
  if (levels.empty())
    return {};
  const auto &level = levels.back();
  std::string m;
  if (!level.errorType.empty())
    m = formatted(t, ZPF_TEXT("Cannot open the file as {0} archive"), braced(level.errorType));
  if (!level.error.empty()) {
    if (!m.empty())
      m += '\n';
    m += braced(level.type) + " : " + nameOf(t, kpidError, L"Error") + " : " + level.error;
  }
  if (level.errorFlags) {
    if (!m.empty())
      m += '\n';
    m += nameOf(t, kpidErrorFlags, L"Errors") + ": " + flagsText(t, level.errorFlags);
  }
  return m.empty() ? m : level.path + '\n' + m;
}
} // namespace zpf
std::string zpf_property_name(PROPID id, const wchar_t *custom) {
  return nameOf({}, id, custom);
}
extern "C" {
int64_t zpf_text_abi_version(void) {
  return ZPF_TEXT_ABI_VERSION;
}
int64_t zpf_system_error_text(int64_t error, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || error <= 0 || error > INT_MAX)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry(
      [&]() -> int64_t { return zpf::copyText(zpf::error_text(int(error), {lookup, user}), out, capacity); });
}
int64_t zpf_property_display_text(const char *value, char *out, int64_t capacity) {
  if (!value || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // kOneStringMaxSize, in the UTF-16 units of upstream's UString.
    const size_t limit = 1024;
    const std::string text(value);
    size_t units = 0, end = 0;
    while (end < text.size()) {
      const unsigned char lead = static_cast<unsigned char>(text[end]);
      const size_t length = lead >= 0xf0 ? 4 : lead >= 0xe0 ? 3 : lead >= 0xc0 ? 2 : 1;
      const size_t needs = length == 4 ? 2 : 1;
      if (units + needs > limit)
        break;
      units += needs;
      end = std::min(text.size(), end + length);
    }
    std::string shown = text.substr(0, end);
    if (end < text.size())
      shown += " ...";
    // On one line, as upstream's list draws it: "\r\n", "\n" and a lone
    // "\r" each become one space.
    std::string flat;
    for (size_t i = 0; i < shown.size(); ++i) {
      if (shown[i] == '\r' && i + 1 < shown.size() && shown[i + 1] == '\n')
        ++i;
      flat += shown[i] == '\n' || shown[i] == '\r' ? ' ' : shown[i];
    }
    return zpf::copyText(flat, out, capacity);
  });
}
int64_t zpfm_properties_open(ZpfmFolder *folder, ZpfmProperties **out) {
  ZpfCtxUse use(folder);
  return zpf_properties_open_text(folder, nullptr, nullptr, out);
}
int64_t zpf_properties_open_text(ZpfmFolder *folder, ZpfTextLookup lookup, void *user, ZpfmProperties **out) {
  ZpfCtxUse use(folder);
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  if (!folder || !folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::unique_ptr<ZpfmProperties> s(new ZpfmProperties);
    build(folder, *s, {lookup, user});
    *out = s.release();
    return ZPFM_OK;
  });
}
int64_t zpf_open_errors_text(ZpfmCtx *ctx, ZpfmFolder *folder, ZpfTextLookup lookup, void *user, char *out,
                             int64_t capacity) {
  ZpfCtxUse use(ctx);
  if (!ctx || (folder && folder->Ctx != ctx) || !zpf_text_args_valid(out, capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const Text t{lookup, user};
    const auto text = folder ? zpf::non_open_text(zpf::arc_levels(folder->Folder), t)
                             : zpf::non_open_text(ctx->FailedOpen, t);
    return zpf::copyText(zpf::archive_text(text), out, capacity);
  });
}
void zpfm_properties_close(ZpfmProperties *s) {
  delete s;
}
int64_t zpfm_properties_count(const ZpfmProperties *s) {
  return s ? (int64_t)s->rows.size() : ZPFM_ERR_INVALID_ARG;
}
int64_t zpfm_properties_get(const ZpfmProperties *s, int64_t index, ZpfmPropertyRow *out) {
  if (out)
    *out = {nullptr, nullptr};
  if (!out || !s || index < 0 || (uint64_t)index >= s->rows.size())
    return ZPFM_ERR_INVALID_ARG;
  const auto &r = s->rows[index];
  *out = {r.name.c_str(), r.value.c_str()};
  return ZPFM_OK;
}
}
