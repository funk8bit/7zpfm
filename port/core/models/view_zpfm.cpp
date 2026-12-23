// A panel's view: its columns and sort per folder type, the list modes and
// the toolbars, as upstream's file manager keeps them (port/abi/display/zpfm_view.h).
#include "../../abi/display/zpfm_view.h"
#include "../../abi/metadata/zpfm_metadata.h"
#include "../../abi/zpfm_settings.h"
#include "../ops/exception_barrier.hpp"
#include "metadata.hpp"
#include "viewsettings.hpp"
#include "../ops/zpf_folder.h"
#include "../os/fatal_exit.hpp"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../os/ustring_text.hpp"
#include <algorithm>
#include <memory>
#include <new>
#include <string>
#include <vector>

using NZpfm::NViewSettings::Columns;

struct ZpfView {
  struct Column {
    int64_t id;    // metadata id
    int64_t flags; // ZPF_META_SORTABLE...
    bool visible;
    uint32_t width;
    int order; // the place among the shown columns; -1 when hidden
  };
  bool shown = false;
  std::string type; // the folder type (kpidType)
  bool keyed = false;
  std::vector<Column> columns; // the folder's, in its order
  int64_t sortId = ZPF_META_Name;
  bool ascending = true;
  Columns written; // the type's record as read or last saved
};

namespace {
const int64_t kMetadataSort = INT64_C(1) << 40; // zpf_metadata_resort's sort ids

uint32_t clampWidth(int64_t width) {
  return uint32_t(std::min<int64_t>(std::max<int64_t>(width, 1), 32768));
}

// As upstream's GetColumnVisible, on disk; and the columns upstream's folders
// do not have, which 7zpfm adds, start hidden on disk and in Volumes.
bool shownByDefault(int64_t id, int64_t provider) {
  if (provider != ZPFM_PROVIDER_FS && provider != ZPFM_PROVIDER_VOLUMES)
    return true;
  if (provider == ZPFM_PROVIDER_VOLUMES)
    return id != ZPF_META_Path;
  switch (id) {
  case ZPF_META_ATime:
  case ZPF_META_ChangeTime:
  case ZPF_META_Attrib:
  case ZPF_META_PackSize:
  case ZPF_META_INode:
  case ZPF_META_Links:
  case ZPF_META_RAW_BASE + ZPF_META_NtReparse:
  case ZPF_META_Path:
  case ZPF_META_Extension:
  case ZPF_META_PosixAttrib:
  case ZPF_META_UserId:
  case ZPF_META_GroupId:
  case ZPF_META_SymLink:
  case ZPF_META_DeviceMajor:
  case ZPF_META_DeviceMinor:
    return false;
  default:
    return true;
  }
}

// A type that names a value of the store (the types are the handlers' names
// and the two folder kinds, built in).
bool usableType(const std::string &type) {
  if (type.empty() || type.size() > 64)
    return false;
  for (const char c : type)
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' ||
          c == '-' || c == '_' || c == '+'))
      return false;
  return true;
}

// The folder's type, empty for a folder that has none. One that cannot say
// for want of memory throws: a view is never opened unkeyed for that.
std::string folderType(ZpfmFolder *folder) {
  NWindows::NCOM::CPropVariant p;
  const HRESULT h = folder->Folder->GetFolderProperty(kpidType, &p);
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  if (h != S_OK || p.vt != VT_BSTR || !p.bstrVal)
    return {};
  UString u;
  u.SetFromBstr(p.bstrVal);
  return zpf::utf8(u);
}

int64_t plain(int64_t id) {
  return id >= ZPF_META_RAW_BASE ? id - ZPF_META_RAW_BASE : id;
}

const ZpfView::Column *find(const ZpfView &v, int64_t id) {
  for (const auto &c : v.columns)
    if (c.id == id)
      return &c;
  return nullptr;
}

// The record upstream's SaveListViewInfo writes: the shown columns in their
// order, then the hidden ones in the folder's order. Columns of one order keep
// the folder's (their place in it), sorted in place: a stable sort would take
// a buffer, and sort without it when there is no memory for one.
std::vector<const ZpfView::Column *> layout(const ZpfView &v) {
  std::vector<const ZpfView::Column *> out;
  for (const auto &c : v.columns)
    if (c.visible)
      out.push_back(&c);
  std::sort(out.begin(), out.end(), [](const ZpfView::Column *a, const ZpfView::Column *b) {
    return a->order != b->order ? a->order < b->order : a < b;
  });
  for (const auto &c : v.columns)
    if (!c.visible)
      out.push_back(&c);
  return out;
}

Columns record(const ZpfView &v) {
  Columns r;
  r.loaded = true;
  r.sort = uint32_t(plain(v.sortId));
  r.ascending = v.ascending;
  for (const auto *c : layout(v))
    r.items.push_back({uint32_t(plain(c->id)), c->visible, c->width});
  return r;
}

bool same(const Columns &a, const Columns &b) {
  if (a.loaded != b.loaded || a.sort != b.sort || a.ascending != b.ascending ||
      a.items.size() != b.items.size())
    return false;
  for (size_t i = 0; i < a.items.size(); ++i)
    if (a.items[i].id != b.items[i].id || a.items[i].visible != b.items[i].visible ||
        a.items[i].width != b.items[i].width)
      return false;
  return true;
}

// Saved at once when the panel changed it; the save's failure, if any: the
// store's, or no memory for the record, which is the save's too and never
// the change's (the caller's *saved; the change holds).
int64_t save(ZpfView &v) {
  if (!v.keyed)
    return ZPFM_OK;
  return zpf::entry([&]() -> int64_t {
    Columns r = record(v);
    if (same(r, v.written))
      return ZPFM_OK;
    const int64_t result = NZpfm::NViewSettings::SaveColumns(v.type.c_str(), r);
    if (result == ZPFM_OK)
      v.written = std::move(r);
    return result;
  });
}

// The metadata id upstream's stored sort names: the folder's column with that
// property, a plain one before a raw one (SetSortRawStatus), else the
// property itself.
int64_t sortColumn(const ZpfView &v, uint32_t stored) {
  for (const auto &c : v.columns)
    if (c.id == int64_t(stored))
      return c.id;
  for (const auto &c : v.columns)
    if (c.id == ZPF_META_RAW_BASE + int64_t(stored))
      return c.id;
  return int64_t(stored);
}

int64_t applySort(ZpfmFolder *folder, int64_t id, bool ascending) {
  const bool raw = id >= ZPF_META_RAW_BASE;
  return zpf_sort_property(folder, PROPID(plain(id)), kMetadataSort + id,
                           ascending ? ZPFM_SORT_ASC : ZPFM_SORT_DESC,
                           raw ? ZPFM_SORT_RAW : ZPFM_SORT_DISPLAY);
}

} // namespace

extern "C" int64_t zpf_view_abi_version(void) {
  return ZPF_VIEW_ABI_VERSION;
}

extern "C" int64_t zpf_view_new(ZpfView **out) {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = new (std::nothrow) ZpfView;
  return *out ? ZPFM_OK : ZPFM_ERR_NO_MEM;
}

extern "C" void zpf_view_free(ZpfView *view) {
  delete view;
}

extern "C" int64_t zpf_view_open(const ZpfView *current, ZpfmFolder *folder, ZpfView **out) {
  if (out)
    *out = nullptr;
  if (!out || !folder || !folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  ZpfCtxUse use(folder);
  // The view, the folder's type and columns and the type's record are small
  // and have to be had, read outside any operation: out of memory there ends
  // the process (core/os/fatal_exit.hpp), once. The folder's sort, sized by
  // its items, is the open's own failure.
  std::unique_ptr<ZpfView> v;
  const int64_t made = zpf::entry([&]() -> int64_t {
    v = std::make_unique<ZpfView>();
    v->type = folderType(folder);
    v->keyed = usableType(v->type);
    const int64_t provider = folder->Provider;
    // The folder's columns, as upstream's InitColumns lists them.
    {
      ZpfMetadata *raw = nullptr;
      const int64_t opened = zpf_metadata_open(folder, &raw);
      if (opened != ZPFM_OK)
        return opened;
      std::unique_ptr<ZpfMetadata, void (*)(ZpfMetadata *)> m(raw, zpf_metadata_close);
      const int64_t count = zpf_metadata_count(m.get());
      if (count < 0)
        return count;
      for (int64_t i = 0; i < count; ++i) {
        ZpfMetadataColumn c{};
        const int64_t r = zpf_metadata_column(m.get(), i, &c);
        if (r != ZPFM_OK)
          return r;
        if (c.id == ZPF_META_IsDir)
          continue;
        v->columns.push_back(
            {c.id, c.flags, shownByDefault(c.id, provider), uint32_t(c.id == ZPF_META_Name ? 160 : 100), -1});
      }
    }
    // The record: the type's from the store for a new type, else the panel's
    // own state, which upstream saves before it lists the next folder.
    Columns stored;
    const bool sameType = current && current->shown && current->type == v->type;
    if (sameType) {
      stored = record(*current);
      v->written = current->written;
    } else if (v->keyed) {
      const int64_t r = NZpfm::NViewSettings::LoadColumns(v->type.c_str(), stored);
      if (r == ZPFM_ERR_NO_MEM)
        return r;
      if (r != ZPFM_OK)
        stored = Columns{};
      v->written = stored;
    }
    int order = 0;
    for (const auto &item : stored.items)
      for (auto &c : v->columns) {
        if (c.id != int64_t(item.id) && c.id != ZPF_META_RAW_BASE + int64_t(item.id))
          continue;
        if (c.order < 0) {
          // Name is shown, whatever the record says.
          c.visible = item.visible || c.id == ZPF_META_Name;
          c.width = clampWidth(item.width);
          if (c.visible)
            c.order = order++;
        }
        break;
      }
    for (auto &c : v->columns)
      if (c.visible && c.order < 0)
        c.order = order++;
    if (sameType) {
      v->sortId = current->sortId;
      v->ascending = current->ascending;
    } else if (stored.loaded) {
      v->sortId = sortColumn(*v, stored.sort);
      v->ascending = stored.ascending;
    } else {
      v->sortId = provider == ZPFM_PROVIDER_VOLUMES ? ZPF_META_NoProperty : ZPF_META_Name;
      v->ascending = true;
    }
    return ZPFM_OK;
  });
  if (made == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (made != ZPFM_OK)
    return made;
  return zpf::entry([&]() -> int64_t {
    // The folder opened sorted by Name ascending: that order is kept as it is.
    int64_t sortedBy = 0, sortedAscending = 0, sortedRaw = 0;
    zpf_sort_state(folder, &sortedBy, &sortedAscending, &sortedRaw);
    if (folder->Sort && v->sortId == ZPF_META_Name && v->ascending && sortedBy == ZPFM_SORT_ID_NAME &&
        sortedAscending == ZPFM_TRUE && sortedRaw == ZPFM_FALSE)
      folder->Sort->SortId = kMetadataSort + ZPF_META_Name;
    else if (const int64_t r = applySort(folder, v->sortId, v->ascending))
      return r;
    v->shown = true;
    *out = v.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_view_columns(const ZpfView *view, ZpfViewColumn *columns, int64_t capacity,
                                    int64_t *count) {
  if (count)
    *count = 0;
  if (!view || !count || capacity < 0 || (!columns && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto shown = layout(*view);
    *count = int64_t(shown.size());
    for (size_t i = 0; i < shown.size() && int64_t(i) < capacity; ++i)
      columns[i] = {shown[i]->id, shown[i]->visible ? 1 : 0, int64_t(shown[i]->width)};
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_view_toggle(ZpfView *view, ZpfmFolder *folder, int64_t id, int64_t *saved) {
  if (saved)
    *saved = ZPFM_OK;
  if (!view || !folder || !folder->Folder || id == ZPF_META_Name)
    return ZPFM_ERR_INVALID_ARG;
  ZpfCtxUse use(folder);
  return zpf::entry([&]() -> int64_t {
    auto at = std::find_if(view->columns.begin(), view->columns.end(),
                           [id](const ZpfView::Column &c) { return c.id == id; });
    if (at == view->columns.end())
      return ZPFM_ERR_INVALID_ARG;
    if (at->visible) {
      // Hiding the column sorted by makes Name, ascending, the sort, as
      // upstream's ShowColumnsContextMenu: the rows keep their order until the
      // folder is listed again (zpf_view_open).
      if (view->sortId == id) {
        view->sortId = ZPF_META_Name;
        view->ascending = true;
      }
      const int gone = at->order;
      at->visible = false;
      at->order = -1;
      for (auto &c : view->columns)
        if (c.order > gone)
          --c.order;
    } else {
      int last = -1;
      for (const auto &c : view->columns)
        last = std::max(last, c.order);
      at->visible = true;
      at->order = last + 1;
    }
    const int64_t r = save(*view);
    if (saved)
      *saved = r;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_view_arrange(ZpfView *view, const ZpfViewColumn *shown, int64_t count,
                                    int64_t *saved) {
  if (saved)
    *saved = ZPFM_OK;
  if (!view || count < 0 || (!shown && count))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t visible = 0;
    for (const auto &c : view->columns)
      visible += c.visible ? 1 : 0;
    if (count != visible)
      return ZPFM_ERR_INVALID_ARG;
    std::vector<ZpfView::Column> next = view->columns;
    std::vector<char> named(next.size(), 0);
    for (int64_t i = 0; i < count; ++i) {
      size_t k = 0;
      while (k < next.size() && (next[k].id != shown[i].id || !next[k].visible))
        ++k;
      if (k == next.size() || named[k])
        return ZPFM_ERR_INVALID_ARG;
      named[k] = 1;
      next[k].order = int(i);
      next[k].width = clampWidth(shown[i].width);
    }
    view->columns.swap(next);
    const int64_t r = save(*view);
    if (saved)
      *saved = r;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_view_sort(ZpfView *view, ZpfmFolder *folder, int64_t id, int64_t ascending,
                                 int64_t *saved) {
  if (saved)
    *saved = ZPFM_OK;
  if (!view || !folder || !folder->Folder ||
      (ascending != ZPFM_SORT_ASC && ascending != ZPFM_SORT_DESC && ascending != ZPFM_SORT_DEFAULT))
    return ZPFM_ERR_INVALID_ARG;
  ZpfCtxUse use(folder);
  return zpf::entry([&]() -> int64_t {
    const auto *c = find(*view, id);
    if (id != ZPF_META_NoProperty && id != ZPF_META_Name && id != ZPF_META_Extension &&
        (!c || !(c->flags & ZPF_META_SORTABLE)))
      return ZPFM_ERR_NOT_SUPPORTED;
    bool next = ascending == ZPFM_SORT_ASC;
    if (ascending == ZPFM_SORT_DEFAULT) {
      if (id == view->sortId)
        next = !view->ascending;
      else
        switch (id) {
        case ZPF_META_Size:
        case ZPF_META_PackSize:
        case ZPF_META_CTime:
        case ZPF_META_ATime:
        case ZPF_META_MTime:
          next = false;
          break;
        default:
          next = true;
        }
    }
    if (const int64_t r = applySort(folder, id, next))
      return r;
    view->sortId = id;
    view->ascending = next;
    const int64_t r = save(*view);
    if (saved)
      *saved = r;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_view_sort_state(const ZpfView *view, int64_t *id, int64_t *ascending) {
  if (!view || !id || !ascending)
    return ZPFM_ERR_INVALID_ARG;
  *id = view->sortId;
  *ascending = view->ascending ? ZPFM_SORT_ASC : ZPFM_SORT_DESC;
  return ZPFM_OK;
}

// ---------------------------------------------------------- list modes, toolbars

namespace {
// A U32 value of the store: ZPFM_OK, NOT_FOUND for one absent, or the
// failure of one that cannot be read (its default is used, and said).
int64_t readNumber(ZpfExtractSettingsGet get, const char *key, uint32_t &value) {
  ZpfmSetting s{};
  const int64_t r = get(key, ZPFM_SETTING_U32, &s, nullptr, 0);
  if (r == ZPFM_OK)
    value = uint32_t(s.number);
  return r;
}
int64_t writeNumber(ZpfExtractSettingsSet set, const char *key, uint32_t value) {
  ZpfmSetting s{};
  s.number = value;
  return set(key, ZPFM_SETTING_U32, &s);
}
} // namespace

extern "C" int64_t zpf_list_modes_load(ZpfExtractSettingsGet get, int64_t modes[2]) {
  if (!get || !modes)
    return ZPFM_ERR_INVALID_ARG;
  uint32_t value = 0;
  const int64_t r = readNumber(get, "FM/ListMode", value);
  const auto mode = NZpfm::NViewSettings::DecodeListMode(r == ZPFM_OK ? value : 0x0303);
  for (int i = 0; i < 2; ++i)
    modes[i] = mode.panel[i] <= ZPF_LIST_MODE_TREE ? mode.panel[i] : ZPF_LIST_MODE_DETAILS;
  return r == ZPFM_ERR_NOT_FOUND ? ZPFM_OK : r;
}

extern "C" int64_t zpf_list_modes_save(ZpfExtractSettingsSet set, const int64_t modes[2]) {
  if (!set || !modes)
    return ZPFM_ERR_INVALID_ARG;
  NZpfm::NViewSettings::ListMode mode;
  for (int i = 0; i < 2; ++i) {
    if (modes[i] < ZPF_LIST_MODE_LARGE_ICONS || modes[i] > ZPF_LIST_MODE_TREE)
      return ZPFM_ERR_INVALID_ARG;
    mode.panel[i] = uint32_t(modes[i]);
  }
  return writeNumber(set, "FM/ListMode", NZpfm::NViewSettings::Encode(mode));
}

extern "C" int64_t zpf_list_mode_flat(int64_t mode) {
  if (mode < ZPF_LIST_MODE_LARGE_ICONS || mode > ZPF_LIST_MODE_TREE)
    return ZPFM_ERR_INVALID_ARG;
  return mode == ZPF_LIST_MODE_TREE ? 0 : 1;
}

extern "C" int64_t zpf_toolbars_load(ZpfExtractSettingsGet get, ZpfToolbars *out) {
  if (!get || !out)
    return ZPFM_ERR_INVALID_ARG;
  uint32_t mask = 0;
  const int64_t r = readNumber(get, "FM/Toolbars", mask);
  // Upstream's ReadToolbar: bit 31 (the default) is both toolbars, with text,
  // small buttons.
  if (r != ZPFM_OK || (mask & (UINT32_C(1) << 31)))
    *out = {1, 1, 0, 1};
  else
    *out = {(mask & 8) ? 1 : 0, (mask & 4) ? 1 : 0, (mask & 2) ? 1 : 0, (mask & 1) ? 1 : 0};
  return r == ZPFM_ERR_NOT_FOUND ? ZPFM_OK : r;
}

extern "C" int64_t zpf_toolbars_save(ZpfExtractSettingsSet set, const ZpfToolbars *toolbars) {
  if (!set || !toolbars)
    return ZPFM_ERR_INVALID_ARG;
  // Upstream's SaveToolbar.
  uint32_t mask = 0;
  if (toolbars->text)
    mask |= 1;
  if (toolbars->large)
    mask |= 2;
  if (toolbars->standard)
    mask |= 4;
  if (toolbars->archive)
    mask |= 8;
  return writeNumber(set, "FM/Toolbars", mask);
}
