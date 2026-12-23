// port/core/models/display_zpfm.cpp — the display seam (abi/display/zpfm_display.h):
// three-way selection state across the seam.
//
// One ZpfmSel per open folder (focus / OS selection / marked), the portable-core
// port of the tri-state the vendor panel keeps between ListView focus state,
// LVIS_SELECTED and _selectedStatusVector. Op semantics are the default-mode
// (AlternativeSelection off) behaviours, read off vendor sources:
//
//   CLICK/CTRL_CLICK/MOVE/SHIFT_CLICK/SHIFT_MOVE reproduce normal extended-list
//   selection; OnItemChanged (PanelListNotify.cpp:524) synchronizes marks from
//   LVIS_SELECTED. Normal MOVE starts a range; Shift preserves that anchor and
//   replaces the set with the inclusive display-position range. OnLeftClick and
//   OnArrowWithShift in PanelSelect.cpp belong to _mySelectMode (see the guards
//   at PanelListNotify.cpp:555 and :661), not to this normal-mode event path.
//   The default-mode range rule is made explicit here because the native control
//   used to own it. No sticky alternative-mode mark toggle is applied.
//   TOGGLE       OnInsert: toggle marked at focus; focus advances one display
//                row and SetItemState_FocusedSelected (+ sync) marks it too.
//   SELECT_ALL   SelectAll(true/false) (KillSelection == SelectAll(false)).
//   INVERT       InvertSelection.
//
// After every op os == marked holds (the upstream detail-view equivalence); the
// sets are still stored and exposed separately because the operated rule reads
// them separately, exactly like Get_ItemIndices_Operated:
//   operated = marked, when non-empty;
//            else {focus} when the focus item is OS-selected (upstream this
//            fallback is relevant when marks and OS selection differ; normal
//            mode seam ops synchronize them, so an internal fixture tests it);
//            else empty.
//
// Indices are provider item indices throughout: state survives resort by item
// identity. Shift ranges use the materialised order vector (display positions),
// never item-index arithmetic. All state is clamped to the live item count on
// every call, so a shrinking enumeration cannot leave stale membership.

#include <new>
#include <algorithm>
#include <memory>
#include <string>
#include <vector>

#include "../../abi/zpfm.h"
#include "../os/ustring_text.hpp"
#include "../ops/zpf_folder.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/Common/Wildcard.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../ops/exception_barrier.hpp"

#define ZPFM_EXPORT_API extern "C" __attribute__((visibility("default")))

ZpfmSel *zpf_sel_new() {
  return new (std::nothrow) ZpfmSel;
}

// -------------------------------------------------------------------- helpers

// One pass after a change; queries then read the counts.
static void zpf_sel_recount(ZpfmSel *sel) {
  sel->recount();
}

// Resize the bitmaps to the live item count (grow with false, truncate stale
// true bits) and drop focus/anchor that no longer name an item. Returns the
// live item count, or a negative result when the folder cannot answer.
static ZpfmResult zpf_sel_sync(ZpfmFolder *folder, ZpfmSel *sel, int64_t *out_num) {
  if (!folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  UInt32 n32 = 0;
  const HRESULT h = folder->Folder->GetNumberOfItems(&n32);
  if (h != S_OK)
    return zpf_map_hresult(h);
  const int64_t n = (int64_t)(uint64_t)(UInt32)n32;
  // Reserve both before changing either size: allocation refusal preserves state,
  // and later Os = Marked cannot allocate. C++ allocation failures stay inside ABI.
  const bool resized = sel->Marked.size() != (size_t)n;
  try {
    sel->Os.reserve((size_t)n);
    sel->Marked.reserve((size_t)n);
    sel->Os.resize((size_t)n, 0);
    sel->Marked.resize((size_t)n, 0);
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  }
  if (resized)
    zpf_sel_recount(sel); // truncation can drop set bits
  if (sel->Focus >= n)
    sel->Focus = -1;
  if (sel->Anchor >= n)
    sel->Anchor = -1;
  if (!sel->Dots)
    sel->leaveDots(true);
  *out_num = n;
  return ZPFM_OK;
}

// Display position of an item, -1 when the order vector does not name it.
static int64_t zpf_sel_pos(const ZpfmFolder *folder, int64_t item) {
  if (!folder->Sort)
    return -1;
  const std::vector<UInt32> &order = folder->Sort->Order;
  for (size_t p = 0; p < order.size(); p++)
    if ((int64_t)order[p] == item)
      return (int64_t)p;
  return -1;
}

// Apply `value` to marked for every item shown between display positions lo..hi.
static void zpf_sel_range(ZpfmSel *sel, const ZpfmFolder *folder, int64_t lo, int64_t hi, char value,
                          bool clearOutside) {
  const std::vector<UInt32> &order = folder->Sort->Order;
  for (size_t p = 0; p < order.size(); p++) {
    const bool in = ((int64_t)p >= lo && (int64_t)p <= hi);
    if (in)
      sel->Marked[order[p]] = value;
    else if (clearOutside)
      sel->Marked[order[p]] = 0;
  }
}

static void zpf_sel_os_from_marked(ZpfmSel *sel) {
  sel->Os = sel->Marked; // upstream detail-view sync: native mirrors marked
  sel->Mirrored = true;
}

static int64_t zpf_sel_marked_count(const ZpfmSel *sel) {
  return sel->MarkedCount;
}

// The Get_ItemIndices_Operated rule as a membership answer.
static bool zpf_sel_operated_has(const ZpfmSel *sel, int64_t item) {
  if (item < 0 || item >= (int64_t)sel->Marked.size())
    return false;
  if (zpf_sel_marked_count(sel) > 0)
    return sel->Marked[item] != 0;
  if (sel->Focus >= 0 && sel->Focus == item && sel->Os[item])
    return true; // upstream fallback: empty marked + OS-selected focus row
  return false;
}

// --------------------------------------------------------------------- apply

static int64_t zpf_sel_apply(ZpfmFolder *folder, int64_t op, int64_t arg, bool marksOnly = false);

ZPFM_EXPORT_API int64_t zpfm_folder_sel_apply(ZpfmFolder *folder, int64_t op, int64_t arg) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    const int64_t result = zpf_sel_apply(folder, op, arg);
    // A Ctrl-click keeps the counts itself: a refresh puts marks back one
    // Ctrl-click at a time, which must not rescan the folder each time.
    if (folder && folder->Sel && op != ZPFM_SEL_OP_CTRL_CLICK)
      zpf_sel_recount(folder->Sel);
    return result;
  });
}

// marksOnly: alternative selection mode's SELECT_ALL and INVERT, where
// upstream's UpdateSelection leaves the list's own selection as it is.
static int64_t zpf_sel_apply(ZpfmFolder *folder, int64_t op, int64_t arg, bool marksOnly) {
  if (!folder || !folder->Sel)
    return ZPFM_ERR_INVALID_ARG;
  ZpfmSel *sel = folder->Sel;
  int64_t n = 0;
  const ZpfmResult rs = zpf_sel_sync(folder, sel, &n);
  if (rs != ZPFM_OK)
    return rs;

  switch (op) {
  case ZPFM_SEL_OP_SELECT_ALL:
    if (arg != ZPFM_TRUE && arg != ZPFM_FALSE)
      return ZPFM_ERR_INVALID_ARG;
    // In Tree view the shown rows; hidden items keep their state.
    if (folder->Tree && folder->Sort)
      for (UInt32 item : folder->Sort->Order)
        sel->Marked[item] = (char)arg;
    else
      std::fill(sel->Marked.begin(), sel->Marked.end(), (char)arg);
    if (marksOnly)
      sel->Mirrored = false;
    else
      zpf_sel_os_from_marked(sel);
    return ZPFM_OK;

  case ZPFM_SEL_OP_INVERT:
    if (folder->Tree && folder->Sort)
      for (UInt32 item : folder->Sort->Order)
        sel->Marked[item] = sel->Marked[item] ? 0 : 1;
    else
      for (size_t i = 0; i < sel->Marked.size(); i++)
        sel->Marked[i] = sel->Marked[i] ? 0 : 1;
    if (marksOnly)
      sel->Mirrored = false;
    else
      zpf_sel_os_from_marked(sel);
    return ZPFM_OK;

  case ZPFM_SEL_OP_TOGGLE:
    if (sel->DotsFocused && folder->Sort && !folder->Sort->Order.empty()) {
      // OnInsert on "..": nothing marked, the next row focused and selected.
      const int64_t next = (int64_t)folder->Sort->Order[0];
      if (next < 0 || next >= n)
        return ZPFM_ERR_INTERNAL;
      sel->leaveDots(false);
      sel->Focus = sel->Anchor = next;
      sel->Marked[(size_t)next] = 1;
      zpf_sel_os_from_marked(sel);
      return ZPFM_OK;
    }
    if (sel->Focus < 0)
      return ZPFM_OK; // vendor OnInsert: no focused row, no-op
    {
      const int64_t pos = zpf_sel_pos(folder, sel->Focus);
      int64_t next = -1;
      if (pos >= 0 && pos + 1 < (int64_t)folder->Sort->Order.size()) {
        next = (int64_t)folder->Sort->Order[(size_t)(pos + 1)];
        if (next < 0 || next >= n)
          return ZPFM_ERR_INTERNAL;
      }
      sel->Marked[(size_t)sel->Focus] ^= 1;
      if (next >= 0) {
        sel->Focus = next;
        sel->Anchor = next;
        sel->Marked[(size_t)next] = 1; // SetItemState_FocusedSelected + sync
      }
    }
    zpf_sel_os_from_marked(sel);
    return ZPFM_OK;

  default:
    break; // item-taking ops below
  }

  // remaining ops take an item index; SHIFT_CLICK tolerates anchor-less state.
  // In Tree view a hidden item has no row to take.
  if (arg < 0 || arg >= n || (folder->Tree && !folder->Tree->shown(arg)))
    return ZPFM_ERR_INVALID_ARG;

  switch (op) {
  case ZPFM_SEL_OP_CLICK:
    sel->leaveDots(true);
    std::fill(sel->Os.begin(), sel->Os.end(), (char)0);
    std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
    sel->Os[(size_t)arg] = 1;
    sel->Marked[(size_t)arg] = 1;
    sel->Mirrored = true;
    sel->Focus = arg;
    sel->Anchor = arg;
    return ZPFM_OK;

  case ZPFM_SEL_OP_CTRL_CLICK: {
    sel->leaveDots(false);
    ++sel->Generation;
    char &mark = sel->Marked[(size_t)arg];
    mark = mark ? 0 : 1;
    if (sel->Mirrored) {
      sel->Os[(size_t)arg] = mark;
      sel->MarkedCount += mark ? 1 : -1;
      sel->OsCount = sel->MarkedCount;
    } else {
      zpf_sel_os_from_marked(sel);
      zpf_sel_recount(sel);
    }
    sel->Focus = arg;
    sel->Anchor = arg;
    return ZPFM_OK;
  }

  case ZPFM_SEL_OP_SHIFT_CLICK:
    if ((sel->Anchor < 0 && !sel->DotsAnchor) || !folder->Sort) {
      // no group anchor yet: the vendor path cannot distinguish this from a
      // plain click (native focus+selection land on the item anyway).
      return zpf_sel_apply(folder, ZPFM_SEL_OP_CLICK, arg);
    }
    {
      // From ".." the range starts at the first item, ".." selected too.
      const int64_t pa = sel->DotsAnchor ? 0 : zpf_sel_pos(folder, sel->Anchor);
      const int64_t pi = zpf_sel_pos(folder, arg);
      if (pa < 0 || pi < 0)
        return ZPFM_ERR_INTERNAL; // anchor names an item the order lost
      for (UInt32 item : folder->Sort->Order)
        if ((int64_t)item >= n)
          return ZPFM_ERR_INTERNAL;
      const int64_t lo = std::min(pa, pi), hi = std::max(pa, pi);
      std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
      zpf_sel_range(sel, folder, lo, hi, 1, false);
    }
    sel->DotsSelected = sel->DotsAnchor;
    sel->DotsFocused = false;
    sel->Focus = arg; // range anchor remains fixed
    zpf_sel_os_from_marked(sel);
    return ZPFM_OK;

  case ZPFM_SEL_OP_MOVE:
    sel->leaveDots(true);
    std::fill(sel->Os.begin(), sel->Os.end(), (char)0);
    std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
    sel->Os[(size_t)arg] = 1;
    sel->Marked[(size_t)arg] = 1;
    sel->Mirrored = true;
    sel->Focus = arg;
    sel->Anchor = arg;
    return ZPFM_OK;

  case ZPFM_SEL_OP_SHIFT_MOVE:
    if (sel->Anchor < 0 && !sel->DotsAnchor) {
      sel->Anchor = sel->Focus;
      sel->DotsAnchor = sel->DotsFocused;
    }
    return zpf_sel_apply(folder, ZPFM_SEL_OP_SHIFT_CLICK, arg);

  default:
    return ZPFM_ERR_INVALID_ARG;
  }
}

#include "../../abi/display/zpfm_display.h"
#include "../../abi/display/zpfm_view.h"
extern "C" int64_t zpf_display_abi_version(void) {
  return ZPF_DISPLAY_ABI_VERSION;
}
extern "C" int64_t zpf_display_marks(ZpfmFolder *folder, int64_t op, int64_t arg, int64_t alternative) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if ((op != ZPFM_SEL_OP_SELECT_ALL && op != ZPFM_SEL_OP_INVERT) || (alternative != 0 && alternative != 1))
      return ZPFM_ERR_INVALID_ARG;
    const int64_t result = zpf_sel_apply(folder, op, arg, alternative != 0);
    if (folder && folder->Sel)
      zpf_sel_recount(folder->Sel);
    return result;
  });
}
extern "C" int64_t zpf_display_focus(ZpfmFolder *folder, int64_t item) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const auto r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    if (item < 0 || item >= n || (folder->Tree && !folder->Tree->shown(item)))
      return ZPFM_ERR_INVALID_ARG;
    auto *sel = folder->Sel;
    std::fill(sel->Os.begin(), sel->Os.end(), (char)0);
    sel->Os[(size_t)item] = 1;
    sel->Mirrored = false;
    sel->leaveDots(true);
    sel->Focus = sel->Anchor = item;
    zpf_sel_recount(sel);
    return ZPFM_OK;
  });
}

// SelectSpec: match provider names with the upstream wildcard helper, including
// folders. Stage changes so a failed property read never partially selects.
// marksOnly: alternative selection mode, where upstream's UpdateSelection
// leaves the list's own selection as it is.
// The caller holds the folder's context (ZpfCtxUse).
static int64_t zpf_sel_mask(ZpfmFolder *folder, const char *mask, int64_t select, bool marksOnly) {
  if (!folder || !folder->Sel || !mask || (select != 0 && select != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const UString pattern = zpf::wide(mask);
    int64_t n = 0;
    const ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    std::vector<char> marked = folder->Sel->Marked;
    for (int64_t i = 0; i < n; ++i) {
      if (folder->Tree && !folder->Tree->shown(i))
        continue; // hidden items keep their state
      NWindows::NCOM::CPropVariant name;
      const HRESULT h = folder->Folder->GetProperty((UInt32)i, kpidName, &name);
      if (h != S_OK)
        return zpf_map_hresult(h);
      if (name.vt != VT_BSTR)
        return ZPFM_ERR_INTERNAL;
      if (DoesWildcardMatchName(pattern, UString(name.bstrVal)))
        marked[(size_t)i] = (char)select;
    }
    folder->Sel->Marked.swap(marked);
    if (marksOnly)
      folder->Sel->Mirrored = false;
    else
      zpf_sel_os_from_marked(folder->Sel);
    zpf_sel_recount(folder->Sel);
    return ZPFM_OK;
  });
}
ZPFM_EXPORT_API int64_t zpfm_folder_sel_mask(ZpfmFolder *folder, const char *mask, int64_t select) {
  ZpfCtxUse use(folder);
  return zpf_sel_mask(folder, mask, select, false);
}
extern "C" int64_t zpf_display_mask(ZpfmFolder *folder, const char *mask, int64_t select,
                                    int64_t alternative) {
  ZpfCtxUse use(folder);
  if (alternative != 0 && alternative != 1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf_sel_mask(folder, mask, select, alternative != 0);
}

// --------------------------------------------------------------------- readers

// Tree view's operated items (zpfm_tree.h): the marked ones less those inside
// a marked folder (zpf::tree_operated); with nothing marked the focus, as
// upstream's rule; with nothing operated and smart, the items at the top.
// *items points at the list, or is null for the focus alone (*count 0 or 1).
static int64_t zpf_tree_operated_list(ZpfmFolder *folder, bool smart, const std::vector<int64_t> **items,
                                      int64_t *count) {
  const ZpfmSel *sel = folder->Sel;
  *items = nullptr;
  if (sel->MarkedCount > 0) {
    const int64_t r = zpf::tree_operated(folder, items);
    if (r != ZPFM_OK)
      return r;
    *count = int64_t((*items)->size());
    return ZPFM_OK;
  }
  *count = sel->Focus >= 0 && sel->Os[(size_t)sel->Focus] ? 1 : 0;
  if (*count == 0 && smart) {
    *items = &folder->Tree->Top;
    *count = int64_t(folder->Tree->Top.size());
  }
  return ZPFM_OK;
}

ZPFM_EXPORT_API int64_t zpfm_folder_sel_focus(ZpfmFolder *folder, int64_t *out_item) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !out_item)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult rs = zpf_sel_sync(folder, folder->Sel, &n);
    if (rs != ZPFM_OK)
      return rs;
    *out_item = folder->Sel->Focus;
    return ZPFM_OK;
  });
}

ZPFM_EXPORT_API int64_t zpfm_folder_sel_count(ZpfmFolder *folder, int64_t what, int64_t *out_count) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !out_count)
      return ZPFM_ERR_INVALID_ARG;
    if (what != ZPFM_SEL_OS && what != ZPFM_SEL_MARKED && what != ZPFM_SEL_OPERATED &&
        what != ZPFM_SEL_OPERATED_SMART)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult rs = zpf_sel_sync(folder, folder->Sel, &n);
    if (rs != ZPFM_OK)
      return rs;
    const ZpfmSel *sel = folder->Sel;
    if (folder->Tree && (what == ZPFM_SEL_OPERATED || what == ZPFM_SEL_OPERATED_SMART)) {
      const std::vector<int64_t> *items = nullptr;
      return zpf_tree_operated_list(folder, what == ZPFM_SEL_OPERATED_SMART, &items, out_count);
    }
    if (what == ZPFM_SEL_OPERATED || what == ZPFM_SEL_OPERATED_SMART) {
      *out_count = zpf_sel_marked_count(sel);
      if (*out_count == 0 && sel->Focus >= 0 && sel->Os[(size_t)sel->Focus])
        *out_count = 1;
      // Nothing operated: every item (upstream Get_ItemIndices_OperSmart).
      if (*out_count == 0 && what == ZPFM_SEL_OPERATED_SMART)
        *out_count = n;
      return ZPFM_OK;
    }
    *out_count = what == ZPFM_SEL_OS ? sel->OsCount : sel->MarkedCount;
    return ZPFM_OK;
  });
}

ZPFM_EXPORT_API int64_t zpfm_folder_sel_contains(ZpfmFolder *folder, int64_t what, int64_t item) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel)
      return ZPFM_ERR_INVALID_ARG;
    if (what != ZPFM_SEL_OS && what != ZPFM_SEL_MARKED && what != ZPFM_SEL_OPERATED &&
        what != ZPFM_SEL_OPERATED_SMART)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult rs = zpf_sel_sync(folder, folder->Sel, &n);
    if (rs != ZPFM_OK)
      return rs;
    if (item < 0 || item >= n)
      return ZPFM_ERR_INVALID_ARG;
    const ZpfmSel *sel = folder->Sel;
    if (folder->Tree && (what == ZPFM_SEL_OPERATED || what == ZPFM_SEL_OPERATED_SMART)) {
      const std::vector<int64_t> *items = nullptr;
      int64_t count = 0;
      const int64_t r = zpf_tree_operated_list(folder, what == ZPFM_SEL_OPERATED_SMART, &items, &count);
      if (r != ZPFM_OK)
        return r;
      if (!items)
        return count && sel->Focus == item ? ZPFM_TRUE : ZPFM_FALSE;
      return std::binary_search(items->begin(), items->end(), item) ? ZPFM_TRUE : ZPFM_FALSE;
    }
    if (what == ZPFM_SEL_OPERATED_SMART) {
      int64_t operated = 0;
      const ZpfmResult rc = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &operated);
      if (rc != ZPFM_OK)
        return rc;
      if (operated == 0)
        return ZPFM_TRUE;
      what = ZPFM_SEL_OPERATED;
    }
    switch (what) {
    case ZPFM_SEL_OS:
      return sel->Os[(size_t)item] ? ZPFM_TRUE : ZPFM_FALSE;
    case ZPFM_SEL_MARKED:
      return sel->Marked[(size_t)item] ? ZPFM_TRUE : ZPFM_FALSE;
    default:
      return zpf_sel_operated_has(sel, item) ? ZPFM_TRUE : ZPFM_FALSE;
    }
  });
}

ZPFM_EXPORT_API int64_t zpfm_folder_sel_at(ZpfmFolder *folder, int64_t what, int64_t pos, int64_t *out_item) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !out_item)
      return ZPFM_ERR_INVALID_ARG;
    int64_t count = 0;
    const ZpfmResult rc = zpfm_folder_sel_count(folder, what, &count);
    if (rc != ZPFM_OK)
      return rc;
    if (pos < 0 || pos >= count)
      return ZPFM_ERR_INVALID_ARG;
    const ZpfmSel *sel = folder->Sel;
    if (folder->Tree && (what == ZPFM_SEL_OPERATED || what == ZPFM_SEL_OPERATED_SMART)) {
      const std::vector<int64_t> *items = nullptr;
      const int64_t r = zpf_tree_operated_list(folder, what == ZPFM_SEL_OPERATED_SMART, &items, &count);
      if (r != ZPFM_OK)
        return r;
      *out_item = items ? (*items)[(size_t)pos] : sel->Focus;
      return ZPFM_OK;
    }
    if (what == ZPFM_SEL_OPERATED_SMART) {
      int64_t operated = 0;
      const ZpfmResult r = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &operated);
      if (r != ZPFM_OK)
        return r;
      if (operated == 0) {
        *out_item = pos;
        return ZPFM_OK;
      }
      what = ZPFM_SEL_OPERATED;
    }
    if (what == ZPFM_SEL_OPERATED) {
      if (zpf_sel_marked_count(sel) == 0) {
        *out_item = sel->Focus;
        return ZPFM_OK;
      }
      what = ZPFM_SEL_MARKED;
    }
    const std::vector<char> &set = what == ZPFM_SEL_OS ? sel->Os : sel->Marked;
    int64_t seen = 0;
    for (size_t i = 0; i < set.size(); i++) {
      if (!set[i])
        continue;
      if (seen == pos) {
        *out_item = (int64_t)i;
        return ZPFM_OK;
      }
      seen++;
    }
    return ZPFM_ERR_INTERNAL; // count/iteration disagree: a bug, said not hidden
  });
}

extern "C" int64_t zpf_display_selection(ZpfmFolder *folder, int64_t what, int64_t *items, int64_t capacity,
                                         int64_t *count) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !count || capacity < 0 || (!items && capacity))
      return ZPFM_ERR_INVALID_ARG;
    if (what == ZPF_SEL_OPERATED_SHOWN && !folder->Tree)
      what = ZPFM_SEL_OPERATED;
    if (folder->Tree &&
        (what == ZPFM_SEL_OPERATED || what == ZPFM_SEL_OPERATED_SMART || what == ZPF_SEL_OPERATED_SHOWN)) {
      int64_t n = 0;
      ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
      if (r != ZPFM_OK)
        return r;
      const std::vector<int64_t> *list = nullptr;
      int64_t all = 0;
      r = zpf_tree_operated_list(folder, what == ZPFM_SEL_OPERATED_SMART, &list, &all);
      if (r != ZPFM_OK)
        return r;
      *count = 0;
      for (int64_t i = 0; i < all; ++i) {
        const int64_t item = list ? (*list)[(size_t)i] : folder->Sel->Focus;
        if (what == ZPF_SEL_OPERATED_SHOWN && !folder->Tree->shown(item))
          continue;
        if (*count < capacity)
          items[*count] = item;
        ++*count;
      }
      return ZPFM_OK;
    }
    const ZpfmResult rc = zpfm_folder_sel_count(folder, what, count);
    if (rc != ZPFM_OK)
      return rc;
    const ZpfmSel *sel = folder->Sel;
    if (what == ZPFM_SEL_OPERATED_SMART) {
      int64_t operated = 0;
      const ZpfmResult r = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &operated);
      if (r != ZPFM_OK)
        return r;
      if (operated == 0) {
        for (int64_t i = 0; i < *count && i < capacity; i++)
          items[i] = i;
        return ZPFM_OK;
      }
      what = ZPFM_SEL_OPERATED;
    }
    if (what == ZPFM_SEL_OPERATED && sel->MarkedCount == 0) {
      if (*count && capacity)
        items[0] = sel->Focus;
      return ZPFM_OK;
    }
    const std::vector<char> &set = what == ZPFM_SEL_OS ? sel->Os : sel->Marked;
    int64_t written = 0;
    for (size_t i = 0; i < set.size() && written < capacity; i++)
      if (set[i])
        items[written++] = (int64_t)i;
    return ZPFM_OK;
  });
}

// What a panel keeps when it lists its folder again: upstream's CSelectedState
// (PanelItems.cpp SaveSelectedState and RefreshListCtrl).
struct ZpfDisplayState {
  std::vector<std::string> marked;    // sorted NAME values
  std::vector<int64_t> markedIndices; // in an archive's Tree view: their archive indices
  std::string focus;
  bool focusDefined = false;
  bool focusSelected = true; // the focused item is selected (upstream's SelectFocused)
  bool focusMarked = true;   // and marked too (not in alternative selection mode)
  int64_t focusPosition = -1;
};

namespace {
// The NAME of every item, by item index: what a listing calls its items.
int64_t zpfDisplayNames(ZpfmFolder *folder, int64_t count, std::vector<std::string> &names) {
  names.resize((size_t)count);
  std::string text;
  for (int64_t i = 0; i < count; i++) {
    ZpfmProp prop{};
    const int64_t r = zpf_item_prop(folder, i, ZPFM_ITEM_PROP_NAME, &prop, text);
    if (r != ZPFM_OK)
      return r;
    if (prop.kind != ZPFM_KIND_STR || !prop.v.str)
      return ZPFM_ERR_INTERNAL;
    names[(size_t)i] = prop.v.str;
  }
  return ZPFM_OK;
}
// The display order: every item's, or in Tree view the shown items'.
const std::vector<UInt32> *zpfDisplayOrder(const ZpfmFolder *folder, int64_t count) {
  if (!folder->Sort || (int64_t)folder->Sort->Order.size() != zpf::tree_rows(folder, count))
    return nullptr;
  return &folder->Sort->Order;
}
} // namespace

const std::vector<std::string> &zpf::display_marked(const ZpfDisplayState *state) {
  return state->marked;
}
const std::vector<int64_t> &zpf::display_marked_indices(const ZpfDisplayState *state) {
  return state->markedIndices;
}

extern "C" int64_t zpf_display_save(ZpfmFolder *folder, ZpfDisplayState **out) {
  ZpfCtxUse use(folder);
  if (out)
    *out = nullptr;
  if (!folder || !folder->Sel || !out)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t n = 0;
    const ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    std::vector<std::string> names;
    const int64_t read = zpfDisplayNames(folder, n, names);
    if (read != ZPFM_OK)
      return read;
    std::unique_ptr<ZpfDisplayState> state(new ZpfDisplayState);
    const ZpfmSel *sel = folder->Sel;
    // In an archive's Tree view a hidden item is kept by its archive index
    // too: past upstream's 4,096-character cap its name names no folder.
    const bool indexed = folder->Tree && folder->Provider != ZPFM_PROVIDER_FS;
    for (int64_t i = 0; i < n; i++)
      if (sel->Marked[(size_t)i]) {
        state->marked.push_back(names[(size_t)i]);
        if (indexed)
          state->markedIndices.push_back(zpf::archive_item_index(folder, i));
      }
    std::sort(state->marked.begin(), state->marked.end());
    // Positions are display rows, ".." first while shown; a focused ".." has
    // no name, so its place is kept (SaveSelectedState).
    const int64_t dots = sel->Dots ? 1 : 0;
    if (sel->DotsFocused && dots)
      state->focusPosition = 0;
    if (sel->Focus >= 0 && sel->Focus < n) {
      state->focus = names[(size_t)sel->Focus];
      state->focusDefined = true;
      state->focusSelected = sel->Os[(size_t)sel->Focus] != 0;
      state->focusMarked = sel->Marked[(size_t)sel->Focus] != 0;
      const auto *order = zpfDisplayOrder(folder, n);
      state->focusPosition = sel->Focus + dots;
      if (order)
        for (size_t p = 0; p < order->size(); p++)
          if ((int64_t)(*order)[p] == sel->Focus)
            state->focusPosition = (int64_t)p + dots;
    }
    *out = state.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_display_named(const char *focus, int64_t alternative, ZpfDisplayState **out) {
  if (out)
    *out = nullptr;
  if (!focus || !out || (alternative != 0 && alternative != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::unique_ptr<ZpfDisplayState> state(new ZpfDisplayState);
    state->focus = focus;
    state->focusDefined = true;
    state->focusSelected = true;
    state->focusMarked = !alternative;
    *out = state.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_display_change(ZpfDisplayState *state, const char *focus, int64_t clear,
                                      int64_t alternative) {
  if (!state || (clear != 0 && clear != 1) || (alternative != 0 && alternative != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    if (clear)
      state->marked.clear();
    if (focus) {
      state->focus = focus;
      state->focusDefined = true;
      state->focusSelected = true;
      state->focusMarked = !alternative;
    }
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_display_restore(ZpfmFolder *folder, const ZpfDisplayState *state,
                                       int64_t alternative) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Sel || (alternative != 0 && alternative != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t n = 0;
    const ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    ZpfmSel *sel = folder->Sel;
    // A listing selects nothing of ".."; it has the focus when its row is
    // the one focused.
    sel->leaveDots(true);
    sel->RunDefined = false; // upstream's RefreshListCtrl
    sel->GroupStart = 0;
    if (!state) {
      // Upstream's empty CSelectedState: the first row focused, not selected.
      std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
      zpf_sel_os_from_marked(sel);
      const auto *order = zpfDisplayOrder(folder, n);
      sel->Focus = sel->Anchor = n > 0 && !sel->Dots ? (order ? (int64_t)(*order)[0] : 0) : -1;
      // ".." first is focused and selected ("we select item only in showDots
      // mode", RefreshListCtrl).
      sel->DotsFocused = sel->DotsAnchor = sel->DotsSelected = sel->Dots;
      zpf_sel_recount(sel);
      return ZPFM_OK;
    }
    std::vector<std::string> names;
    const int64_t read = zpfDisplayNames(folder, n, names);
    if (read != ZPFM_OK)
      return read;
    std::vector<char> marked((size_t)n, 0);
    int64_t focus = -1;
    for (int64_t i = 0; i < n; i++) {
      const auto &name = names[(size_t)i];
      if (std::binary_search(state->marked.begin(), state->marked.end(), name))
        marked[(size_t)i] = 1;
      if (focus < 0 && state->focusDefined && name == state->focus)
        focus = i;
    }
    // A focused name hidden in a collapsed folder (Tree view) is no row.
    if (focus >= 0 && folder->Tree && !folder->Tree->shown(focus))
      focus = -1;
    bool select = focus >= 0 && state->focusSelected;
    const int64_t dots = sel->Dots ? 1 : 0;
    const int64_t rows = zpf::tree_rows(folder, n);
    if (focus < 0 && rows + dots > 0) {
      // No item has the focused name: the row at its place, not selected.
      const int64_t position = std::min(std::max<int64_t>(state->focusPosition, 0), rows + dots - 1);
      if (position < dots) {
        sel->DotsFocused = sel->DotsAnchor = sel->DotsSelected = true;
      } else {
        const auto *order = zpfDisplayOrder(folder, n);
        focus = order ? (int64_t)(*order)[(size_t)(position - dots)] : position - dots;
      }
      select = false;
    }
    // A selected focus is marked too, except in alternative selection mode,
    // where upstream selects it without marking it (SetFocusedSelectedItem).
    if (select && state->focusMarked)
      marked[(size_t)focus] = 1;
    sel->Marked.swap(marked);
    if (alternative) {
      // Upstream lists the items unselected in alternative selection mode:
      // only the focused row is selected, never the marked ones.
      std::fill(sel->Os.begin(), sel->Os.end(), (char)0);
      sel->Mirrored = false;
    } else {
      zpf_sel_os_from_marked(sel);
    }
    if (select && !sel->Os[(size_t)focus]) {
      sel->Os[(size_t)focus] = 1;
      sel->Mirrored = false;
    }
    sel->Focus = sel->Anchor = focus;
    zpf_sel_recount(sel);
    return ZPFM_OK;
  });
}

extern "C" void zpf_display_state_free(ZpfDisplayState *state) {
  delete state;
}

namespace {
// The item a display row shows, and the row an item is shown at, counting
// rows from the first item (".." before it is the caller's).
int64_t zpfItemAt(const ZpfmFolder *folder, int64_t row, int64_t n) {
  const auto *order = zpfDisplayOrder(folder, n);
  return order ? (int64_t)(*order)[(size_t)row] : row;
}
int64_t zpfRowOf(const ZpfmFolder *folder, int64_t item, int64_t n) {
  if (item < 0)
    return -1;
  return zpfDisplayOrder(folder, n) ? zpf_sel_pos(folder, item) : item;
}

// A click, Ctrl-click or Shift-click landing on "..", or the focus moved
// there, as the list view takes it: ".." is selected, never marked
// (OnItemChanged and UpdateSelection pass kParentIndex by).
enum DotsHow {
  kDotsClick,
  kDotsCtrl,
  kDotsShift,
  kDotsFocus,       // the focus alone (Ctrl with a move key)
  kDotsFocusSelect, // alternative selection mode: selected, the marks kept
};
int64_t zpfDotsApply(ZpfmFolder *folder, DotsHow how) {
  ZpfmSel *sel = folder->Sel;
  if (how == kDotsShift && ((sel->Anchor < 0 && !sel->DotsAnchor) || !folder->Sort))
    how = kDotsClick;
  switch (how) {
  case kDotsClick:
    std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
    zpf_sel_os_from_marked(sel);
    sel->DotsSelected = sel->DotsAnchor = true;
    sel->Anchor = -1;
    break;
  case kDotsCtrl:
    sel->DotsSelected = !sel->DotsSelected;
    sel->DotsAnchor = true;
    sel->Anchor = -1;
    break;
  case kDotsShift: {
    // The range from its anchor up to "..", the anchor kept.
    std::fill(sel->Marked.begin(), sel->Marked.end(), (char)0);
    if (!sel->DotsAnchor) {
      const int64_t pa = zpf_sel_pos(folder, sel->Anchor);
      if (pa < 0)
        return ZPFM_ERR_INTERNAL;
      zpf_sel_range(sel, folder, 0, pa, 1, false);
    }
    zpf_sel_os_from_marked(sel);
    sel->DotsSelected = true;
    break;
  }
  case kDotsFocus:
    break;
  case kDotsFocusSelect:
    std::fill(sel->Os.begin(), sel->Os.end(), (char)0);
    sel->Mirrored = false;
    sel->DotsSelected = sel->DotsAnchor = true;
    sel->Anchor = -1;
    break;
  }
  sel->Focus = -1;
  sel->DotsFocused = true;
  zpf_sel_recount(sel);
  return ZPFM_OK;
}

// Alternative selection mode's Shift+arrow, as upstream's OnArrowWithShift
// and OnShiftSelectMessage (PanelSelect.cpp): the first one of a run takes
// the mark opposite to the focused row's (a mark from ".."), and each gives
// the run's mark to the rows from the focused one to the one the list moves
// to, ".." aside. Every other mark stays, and nothing is selected here: the
// list, a single-selection one, selects the row it moves to. from and to are
// display rows, ".." included; the caller recounts.
int64_t zpfRunMark(ZpfmFolder *folder, int64_t n, int64_t from, int64_t to) {
  ZpfmSel *sel = folder->Sel;
  const int64_t dots = sel->Dots ? 1 : 0;
  const int64_t lo = std::max(std::min(from, to), dots), hi = std::max(from, to);
  if (from < 0 || to < 0 || hi >= zpf::tree_rows(folder, n) + dots)
    return ZPFM_ERR_INTERNAL;
  for (int64_t row = lo; row <= hi; ++row)
    if (zpfItemAt(folder, row - dots, n) >= n)
      return ZPFM_ERR_INTERNAL; // the order names an item the folder lost
  if (!sel->RunDefined) {
    sel->RunDefined = true;
    sel->RunMark = from < dots || !sel->Marked[(size_t)zpfItemAt(folder, from - dots, n)];
  }
  for (int64_t row = lo; row <= hi; ++row)
    sel->Marked[(size_t)zpfItemAt(folder, row - dots, n)] = sel->RunMark;
  sel->Mirrored = false;
  return ZPFM_OK;
}

// Alternative selection mode's press on a display row (".." included), as
// upstream's OnLeftClick (PanelSelect.cpp) beside its single-selection list:
// with Shift the shown items from GroupStart's row to this one are marked
// and every other shown item unmarked; otherwise GroupStart becomes this
// row, and with Ctrl its mark toggles. The list then selects this row alone
// and focuses it.
int64_t zpfGroupPress(ZpfmFolder *folder, int64_t n, int64_t row, bool shift, bool ctrl) {
  ZpfmSel *sel = folder->Sel;
  const int64_t dots = sel->Dots ? 1 : 0, shown = zpf::tree_rows(folder, n);
  for (int64_t r = 0; r < shown; ++r)
    if (zpfItemAt(folder, r, n) >= n)
      return ZPFM_ERR_INTERNAL; // the order names an item the folder lost
  if (shift) {
    const int64_t lo = std::min(sel->GroupStart, row), hi = std::max(sel->GroupStart, row);
    for (int64_t r = dots; r < shown + dots; ++r)
      sel->Marked[(size_t)zpfItemAt(folder, r - dots, n)] = (char)(r >= lo && r <= hi);
  } else {
    sel->GroupStart = row;
    if (ctrl && row >= dots)
      sel->Marked[(size_t)zpfItemAt(folder, row - dots, n)] ^= 1;
  }
  return row < dots ? zpfDotsApply(folder, kDotsFocusSelect)
                    : zpf_display_focus(folder, zpfItemAt(folder, row - dots, n));
}
} // namespace

extern "C" int64_t zpf_display_parent(ZpfmFolder *folder, int64_t shown) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Sel || (shown != 0 && shown != 1))
    return ZPFM_ERR_INVALID_ARG;
  folder->Sel->Dots = shown != 0;
  if (!shown)
    folder->Sel->leaveDots(true);
  return ZPFM_OK;
}

extern "C" int64_t zpf_display_parent_state(ZpfmFolder *folder, int64_t *focused, int64_t *selected) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Sel || !focused || !selected)
    return ZPFM_ERR_INVALID_ARG;
  *focused = folder->Sel->Dots && folder->Sel->DotsFocused;
  *selected = folder->Sel->Dots && folder->Sel->DotsSelected;
  return ZPFM_OK;
}

extern "C" int64_t zpf_display_key(ZpfmFolder *folder, int64_t key, int64_t modifiers,
                                   const ZpfListGeometry *g, int64_t *show_row) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !g || g->struct_size != int64_t(sizeof(*g)) || !show_row)
      return ZPFM_ERR_INVALID_ARG;
    *show_row = -1;
    if (key < ZPF_KEY_UP || key > ZPF_KEY_SHIFT_PRESSED)
      return ZPFM_ERR_NOT_SUPPORTED;
    if (key == ZPF_KEY_SHIFT_PRESSED) {
      folder->Sel->RunDefined = false; // upstream's VK_SHIFT (PanelKey.cpp)
      return ZPFM_OK;
    }
    const bool shift = (modifiers & ZPF_KEY_SHIFT) != 0, ctrl = (modifiers & ZPF_KEY_CTRL) != 0;
    // Ctrl and Shift: Copy and Paste, the Edit menu's; Alt: nothing, as
    // upstream's OnKeyDown (`if (!alt)`).
    if (key == ZPF_KEY_INSERT && (shift || ctrl || (modifiers & ZPF_KEY_ALT) != 0))
      return ZPFM_ERR_NOT_SUPPORTED;
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, folder->Sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    // Display rows: ".." first while it is shown, then the items (in Tree
    // view the shown ones).
    const int64_t dots = folder->Sel->Dots ? 1 : 0, rows = zpf::tree_rows(folder, n) + dots;
    if (rows == 0)
      return ZPFM_OK;
    const int64_t focus = folder->Sel->Focus;
    const int64_t at = folder->Sel->DotsFocused ? 0 : focus < 0 ? -1 : zpfRowOf(folder, focus, n) + dots;
    const bool onDots = dots && at == 0;
    // Tree view is a report view, as Details.
    const bool details = g->mode == ZPF_LIST_MODE_DETAILS || g->mode == ZPF_LIST_MODE_TREE,
               list = g->mode == ZPF_LIST_MODE_LIST;
    const int64_t stride = std::max<int64_t>(g->stride, 1);
    const int64_t step = !details && !list ? stride : 1;
    // Alternative selection mode's Shift: with an arrow the mark or unmark
    // run (zpfRunMark); with Home, End or a page nothing, the focus moves as
    // without it (upstream's OnKeyDown calls OnArrowWithShift for the arrows
    // alone, and the single-selection list knows no range).
    const bool run = g->alternative && shift && key <= ZPF_KEY_RIGHT;
    const int64_t moveModifiers = g->alternative && !run ? modifiers & ~ZPF_KEY_SHIFT : modifiers;
    if (key == ZPF_KEY_SPACE || key == ZPF_KEY_INSERT) {
      if (at < 0)
        return ZPFM_OK;
      if (key == ZPF_KEY_SPACE) {
        // comctl32's Space: the focused item alone, Ctrl toggles it, Shift the
        // range; in alternative selection mode (a single-selection list) only
        // the focus is selected, which it already is.
        if (g->alternative)
          return ZPFM_OK;
        if (onDots)
          return zpfDotsApply(folder, ctrl ? kDotsCtrl : shift ? kDotsShift : kDotsClick);
        return zpfm_folder_sel_apply(folder,
                                     ctrl    ? ZPFM_SEL_OP_CTRL_CLICK
                                     : shift ? ZPFM_SEL_OP_SHIFT_CLICK
                                             : ZPFM_SEL_OP_CLICK,
                                     focus);
      }
      // Upstream's OnInsert, in alternative selection mode only (PanelKey.cpp);
      // on ".." it marks nothing and moves on.
      if (!g->alternative)
        return ZPFM_OK;
      const int64_t next = std::min(at + 1, rows - 1);
      int64_t r = onDots ? ZPFM_OK : zpfm_folder_sel_apply(folder, ZPFM_SEL_OP_CTRL_CLICK, focus);
      if (r == ZPFM_OK && next >= dots)
        r = zpf_display_focus(folder, zpfItemAt(folder, next - dots, n));
      if (r == ZPFM_OK)
        *show_row = next;
      return r;
    }
    int64_t target = -1;
    switch (key) {
    case ZPF_KEY_DOWN:
      target = at < 0 ? 0 : std::min(at + step, rows - 1);
      break;
    case ZPF_KEY_UP:
      target = at < 0 ? 0 : std::max<int64_t>(at - step, 0);
      break;
    case ZPF_KEY_HOME:
      target = 0;
      break;
    case ZPF_KEY_END:
      target = rows - 1;
      break;
    case ZPF_KEY_LEFT:
    case ZPF_KEY_RIGHT:
      if (details) {
        // The report view moves nowhere; upstream's run still takes the
        // focused row.
        const int64_t r = run && at >= 0 ? zpfRunMark(folder, n, at, at) : ZPFM_OK;
        zpf_sel_recount(folder->Sel);
        return r;
      }
      target = at < 0 ? 0
                      : std::clamp<int64_t>(at + ((key == ZPF_KEY_RIGHT) != (g->rtl != 0) ? 1 : -1) *
                                                     (list ? stride : 1),
                                            0, rows - 1);
      break;
    default: {
      const bool down = key == ZPF_KEY_PAGE_DOWN;
      if (details) {
        // The report view goes to the visible page's edge first, then a page
        // less one (comctl32; Wine's trace: 1 -> 8 -> 0).
        const int64_t first = std::clamp<int64_t>(g->first, 0, rows - 1);
        const int64_t last = std::clamp<int64_t>(g->last < 0 ? rows - 1 : g->last, first, rows - 1);
        const int64_t page = std::max<int64_t>(last - first, 1);
        target = down ? (at < last ? last : std::min(at + page, rows - 1))
                      : (at > first ? first : std::max<int64_t>(at - page, 0));
      } else {
        const int64_t page = std::max<int64_t>(g->page, 1);
        target = down ? (at < 0 ? std::min(page, rows - 1) : std::min(at + page, rows - 1))
                      : (at < 0 ? 0 : std::max<int64_t>(at - page, 0));
      }
    }
    }
    int64_t r = ZPFM_OK;
    if (target < dots) {
      if (run && at >= 0)
        r = zpfRunMark(folder, n, at, target);
      if (r == ZPFM_OK)
        r = zpfDotsApply(folder, ctrl && !shift && !g->alternative ? kDotsFocus
                                 : g->alternative                  ? kDotsFocusSelect
                                 : shift                           ? kDotsShift
                                                                   : kDotsClick);
    } else {
      r = zpf::display_move(folder, zpfItemAt(folder, target - dots, n), moveModifiers, g->alternative);
    }
    if (r == ZPFM_OK)
      *show_row = target;
    return r;
  });
}

int64_t zpf::display_move(ZpfmFolder *folder, int64_t item, int64_t modifiers, int64_t alternative) {
  const bool shift = (modifiers & ZPF_KEY_SHIFT) != 0, ctrl = (modifiers & ZPF_KEY_CTRL) != 0;
  if (ctrl && !shift && !alternative) {
    // comctl32: Ctrl moves the focus alone, the selection and its anchor
    // kept, so Ctrl+Space can add rows apart; Shift wins.
    if (item < 0)
      return ZPFM_ERR_INVALID_ARG;
    folder->Sel->Focus = item;
    folder->Sel->DotsFocused = false;
    return ZPFM_OK;
  }
  if (alternative && shift) {
    // The run from the focused row to item (zpfRunMark), then the move.
    ZpfmSel *sel = folder->Sel;
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    if (item < 0 || item >= n || (folder->Tree && !folder->Tree->shown(item)))
      return ZPFM_ERR_INVALID_ARG;
    // Without a focused row upstream's OnArrowWithShift does nothing.
    if (sel->DotsFocused || sel->Focus >= 0) {
      const int64_t dots = sel->Dots ? 1 : 0, to = zpfRowOf(folder, item, n);
      const int64_t from = sel->DotsFocused ? -1 : zpfRowOf(folder, sel->Focus, n);
      if (to < 0 || (!sel->DotsFocused && from < 0))
        return ZPFM_ERR_INTERNAL; // the order lost an item
      if (const int64_t r = zpfRunMark(folder, n, from + dots, to + dots))
        return r;
    }
  }
  return alternative ? zpf_display_focus(folder, item)
                     : zpfm_folder_sel_apply(folder, shift ? ZPFM_SEL_OP_SHIFT_MOVE : ZPFM_SEL_OP_MOVE, item);
}

extern "C" int64_t zpf_display_clear(ZpfmFolder *folder, int64_t alternative) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || (alternative != 0 && alternative != 1))
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    std::fill(folder->Sel->Marked.begin(), folder->Sel->Marked.end(), (char)0);
    // KillSelection is SelectAll(false), whose UpdateSelection leaves the
    // list's own selection in alternative selection mode.
    if (alternative)
      folder->Sel->Mirrored = false;
    else
      zpf_sel_os_from_marked(folder->Sel);
    zpf_sel_recount(folder->Sel);
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_display_rows(ZpfmFolder *folder, int64_t *rows) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || !rows)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult r = zpf_sel_sync(folder, folder->Sel, &n);
    if (r != ZPFM_OK)
      return r;
    *rows = zpf::tree_rows(folder, n);
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_display_press(ZpfmFolder *folder, int64_t row, int64_t modifiers,
                                     int64_t alternative) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel)
      return ZPFM_ERR_INVALID_ARG;
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, folder->Sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    const int64_t dots = folder->Sel->Dots ? 1 : 0;
    if (row >= zpf::tree_rows(folder, n) + dots)
      return ZPFM_ERR_INVALID_ARG;
    const bool shift = (modifiers & ZPF_KEY_SHIFT) != 0, ctrl = (modifiers & ZPF_KEY_CTRL) != 0;
    if (row < 0) {
      // Blank space: comctl32 deselects all, ".." too; upstream's alternative
      // mode keeps its marks (OnLeftClick returns on no item).
      if (alternative || shift || ctrl)
        return ZPFM_OK;
      folder->Sel->DotsSelected = false;
      return zpfm_folder_sel_apply(folder, ZPFM_SEL_OP_SELECT_ALL, ZPFM_FALSE);
    }
    if (alternative)
      return zpfGroupPress(folder, n, row, shift, ctrl);
    if (row < dots)
      return zpfDotsApply(folder, shift ? kDotsShift : ctrl ? kDotsCtrl : kDotsClick);
    const int64_t item = zpfItemAt(folder, row - dots, n);
    return zpfm_folder_sel_apply(folder,
                                 shift  ? ZPFM_SEL_OP_SHIFT_CLICK
                                 : ctrl ? ZPFM_SEL_OP_CTRL_CLICK
                                        : ZPFM_SEL_OP_CLICK,
                                 item);
  });
}

extern "C" int64_t zpf_display_right_press(ZpfmFolder *folder, int64_t row, int64_t alternative) {
  if (row < 0)
    return zpf_display_press(folder, row, 0, alternative);
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel)
      return ZPFM_ERR_INVALID_ARG;
    ZpfmSel *sel = folder->Sel;
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    const int64_t dots = sel->Dots ? 1 : 0;
    if (row >= zpf::tree_rows(folder, n) + dots)
      return ZPFM_ERR_INVALID_ARG;
    if (row < dots)
      return zpfDotsApply(folder, alternative         ? kDotsFocusSelect
                                  : sel->DotsSelected ? kDotsFocus
                                                      : kDotsClick);
    const int64_t item = zpfItemAt(folder, row - dots, n);
    if (item < 0 || item >= n)
      return ZPFM_ERR_INTERNAL; // the order names an item the folder lost
    // On a selected item the focus alone, as Ctrl with a move key.
    return zpf::display_move(folder, item, !alternative && sel->Os[(size_t)item] ? ZPF_KEY_CTRL : 0,
                             alternative);
  });
}

extern "C" int64_t zpf_display_band(ZpfmFolder *folder, int64_t phase, const int64_t *rows, int64_t count,
                                    int64_t modifiers) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || phase < ZPF_BAND_BEGIN || phase > ZPF_BAND_END || count < 0 ||
        (count && !rows))
      return ZPFM_ERR_INVALID_ARG;
    ZpfmSel *sel = folder->Sel;
    if (phase == ZPF_BAND_END) {
      sel->Banding = false;
      sel->BandStart.clear();
      return ZPFM_OK;
    }
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    try {
      if (phase == ZPF_BAND_BEGIN) {
        sel->BandStart = sel->Marked;
        sel->BandDots = sel->DotsSelected;
        sel->Banding = true;
        return ZPFM_OK;
      }
      const int64_t dots = sel->Dots ? 1 : 0;
      if (!sel->Banding || sel->BandStart.size() != sel->Marked.size())
        return ZPFM_ERR_INVALID_ARG;
      std::vector<char> covered((size_t)n, 0);
      bool coversDots = false;
      for (int64_t k = 0; k < count; ++k) {
        if (rows[k] < 0 || rows[k] >= zpf::tree_rows(folder, n) + dots)
          return ZPFM_ERR_INVALID_ARG;
        if (rows[k] < dots)
          coversDots = true;
        else
          covered[(size_t)zpfItemAt(folder, rows[k] - dots, n)] = 1;
      }
      const bool ctrl = (modifiers & ZPF_KEY_CTRL) != 0, shift = (modifiers & ZPF_KEY_SHIFT) != 0;
      for (size_t i = 0; i < covered.size(); ++i)
        sel->Marked[i] = ctrl    ? char(sel->BandStart[i] != covered[i])
                         : shift ? char(sel->BandStart[i] || covered[i])
                                 : covered[i];
      sel->DotsSelected = ctrl    ? sel->BandDots != coversDots
                          : shift ? sel->BandDots || coversDots
                                  : coversDots;
      zpf_sel_os_from_marked(sel);
      zpf_sel_recount(sel);
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  });
}

extern "C" int64_t zpf_display_native(ZpfmFolder *folder, const int64_t *rows, int64_t count,
                                      int64_t alternative) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (!folder || !folder->Sel || count < 0 || (count && !rows) || (alternative != 0 && alternative != 1))
      return ZPFM_ERR_INVALID_ARG;
    ZpfmSel *sel = folder->Sel;
    int64_t n = 0;
    const ZpfmResult synced = zpf_sel_sync(folder, sel, &n);
    if (synced != ZPFM_OK)
      return synced;
    try {
      const int64_t dots = sel->Dots ? 1 : 0, shown = zpf::tree_rows(folder, n);
      for (int64_t row = 0; row < shown; ++row)
        if (zpfItemAt(folder, row, n) >= n)
          return ZPFM_ERR_INTERNAL; // the order names an item the folder lost
      std::vector<char> chosen((size_t)n, 0);
      bool chosenDots = false;
      for (int64_t k = 0; k < count; ++k) {
        if (rows[k] < 0 || rows[k] >= shown + dots)
          return ZPFM_ERR_INVALID_ARG;
        if (rows[k] < dots)
          chosenDots = true;
        else
          chosen[(size_t)zpfItemAt(folder, rows[k] - dots, n)] = 1;
      }
      // Upstream's OnItemChanged sets the marks outside its _mySelectMode; in
      // it the list's own selection changes alone. Only the shown rows.
      std::vector<char> &set = alternative ? sel->Os : sel->Marked;
      for (int64_t row = 0; row < shown; ++row) {
        const int64_t item = zpfItemAt(folder, row, n);
        set[(size_t)item] = chosen[(size_t)item];
      }
      sel->DotsSelected = chosenDots;
      if (alternative)
        sel->Mirrored = false;
      else
        zpf_sel_os_from_marked(sel);
      zpf_sel_recount(sel);
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  });
}

namespace {
// Upstream's CPanel::GetItemSize: a folder on disk counts 0 (FSFolder.cpp),
// an item without a size 0; otherwise its size.
int64_t zpfItemSize(ZpfmFolder *folder, int64_t item, std::string &text, uint64_t *size) {
  *size = 0;
  ZpfmProp prop{};
  if (folder->Provider == ZPFM_PROVIDER_FS) {
    const int64_t r = zpf_item_prop(folder, item, ZPFM_ITEM_PROP_IS_FOLDER, &prop, text);
    if (r != ZPFM_OK)
      return r;
    if (prop.kind == ZPFM_KIND_BOOL && prop.v.i64 == ZPFM_TRUE)
      return ZPFM_OK;
  }
  const int64_t r = zpf_item_prop(folder, item, ZPFM_ITEM_PROP_SIZE, &prop, text);
  if (r == ZPFM_OK && prop.kind == ZPFM_KIND_U64)
    *size = uint64_t(prop.v.i64);
  return r;
}
} // namespace

extern "C" int64_t zpf_display_status(ZpfmFolder *folder, ZpfDisplayStatus *out) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Sel || !out || out->struct_size != int64_t(sizeof(*out)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    ZpfDisplayStatus status{};
    status.struct_size = sizeof status;
    int64_t r = zpf_sel_sync(folder, folder->Sel, &status.total);
    const int64_t listed = status.total;
    status.total = zpf::tree_rows(folder, listed);
    if (r == ZPFM_OK)
      r = zpfm_folder_sel_count(folder, ZPFM_SEL_OPERATED, &status.operated);
    std::vector<int64_t> items(size_t(std::max<int64_t>(status.operated, 0)));
    int64_t count = 0;
    if (r == ZPFM_OK)
      r = zpf_display_selection(folder, ZPFM_SEL_OPERATED, items.data(), int64_t(items.size()), &count);
    std::string text;
    for (size_t i = 0; r == ZPFM_OK && i < items.size(); ++i) {
      uint64_t size = 0;
      r = zpfItemSize(folder, items[i], text, &size);
      // ZPF: upstream wraps the selected size past 2^64; the frontends say
      // "Unavailable" for a flagged sum.
      if (status.operated_size > UINT64_MAX - size)
        status.overflow = 1;
      status.operated_size += size;
    }
    // Parts 2 and 3 only while anything is selected (GetSelectedCount() > 0).
    int64_t selected = 0;
    if (r == ZPFM_OK)
      r = zpfm_folder_sel_count(folder, ZPFM_SEL_OS, &selected);
    if (folder->Tree)
      for (size_t i = 0; i < items.size(); ++i)
        if (!folder->Tree->shown(items[i]))
          ++status.hidden;
    const int64_t focus = folder->Sel->Focus;
    if (r == ZPFM_OK && focus >= 0 && focus < listed && selected > 0) {
      status.focused = 1;
      r = zpfItemSize(folder, focus, text, &status.focused_size);
      ZpfmProp time{};
      if (r == ZPFM_OK)
        r = zpf_item_prop(folder, focus, ZPFM_ITEM_PROP_MTIME, &time, text);
      if (r == ZPFM_OK && time.kind == ZPFM_KIND_U64)
        status.focused_time = uint64_t(time.v.i64);
    }
    if (r != ZPFM_OK)
      return r;
    *out = status;
    return ZPFM_OK;
  });
}

#include "../../abi/display/zpfm_selection_type.h"
extern bool g_CaseSensitive;
// Upstream EnhancedMaskTest semantics ('*' any run, '?' one character, case per
// g_CaseSensitive), matched greedily. Archive names can contain '*'; upstream's
// recursive matcher then backtracks exponentially over long names.
static bool zpf_mask_matches(const UString &maskText, const UString &nameText) {
  const wchar_t *mask = maskText.Ptr(), *name = nameText.Ptr();
  const wchar_t *star = nullptr, *resume = nullptr;
  while (*name) {
    if (*mask == '*') {
      star = mask++;
      resume = name;
      continue;
    }
    if (*mask &&
        (*mask == '?' || *mask == *name || (!g_CaseSensitive && MyCharUpper(*mask) == MyCharUpper(*name)))) {
      ++mask;
      ++name;
      continue;
    }
    if (!star)
      return false;
    mask = star + 1;
    name = ++resume;
  }
  while (*mask == '*')
    ++mask;
  return *mask == 0;
}
extern "C" int64_t zpf_selection_type_abi_version(void) {
  return ZPF_SELECTION_TYPE_ABI_VERSION;
}
// Exact 26.03 CPanel::SelectByType, with transactional property reads.
extern "C" int64_t zpf_selection_type_apply(ZpfmFolder *folder, int64_t select, int64_t alternative) {
  ZpfCtxUse use(folder);
  if (!folder || !folder->Sel || (select != 0 && select != 1) || (alternative != 0 && alternative != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t n = 0;
    auto result = zpf_sel_sync(folder, folder->Sel, &n);
    if (result != ZPFM_OK)
      return result;
    const auto focus = folder->Sel->Focus;
    // ".." focused is a folder, as upstream's IsItem_Folder(kParentIndex):
    // every folder is selected or deselected.
    const bool dots = folder->Sel->Dots && folder->Sel->DotsFocused;
    if (focus < 0 && !dots)
      return ZPFM_OK;
    auto read = [&](int64_t i, UString &name, bool &directory) -> int64_t {
      NWindows::NCOM::CPropVariant v;
      auto h = folder->Folder->GetProperty((UInt32)i, kpidName, &v);
      if (h != S_OK)
        return zpf_map_hresult(h);
      if (v.vt != VT_BSTR)
        return ZPFM_ERR_INTERNAL;
      name = v.bstrVal;
      h = folder->Folder->GetProperty((UInt32)i, kpidIsDir, &v);
      if (h != S_OK)
        return zpf_map_hresult(h);
      if (v.vt != VT_BOOL)
        return ZPFM_ERR_INTERNAL;
      directory = v.boolVal != VARIANT_FALSE;
      return ZPFM_OK;
    };
    UString focused;
    bool directory = dots;
    if (!dots && (result = read(focus, focused, directory)) != ZPFM_OK)
      return result;
    const int dot = focused.ReverseFind_Dot();
    UString mask(L"*");
    if (dot >= 0)
      mask += focused.Ptr((unsigned)dot);
    auto marked = folder->Sel->Marked;
    for (int64_t i = 0; i < n; ++i) {
      if (folder->Tree && !folder->Tree->shown(i))
        continue; // hidden items keep their state
      UString name;
      bool isDirectory = false;
      result = read(i, name, isDirectory);
      if (result != ZPFM_OK)
        return result;
      if (isDirectory == directory &&
          (directory || (dot < 0 ? name.ReverseFind_Dot() < 0 : zpf_mask_matches(mask, name))))
        marked[(size_t)i] = (char)select;
    }
    folder->Sel->Marked.swap(marked);
    if (!alternative)
      zpf_sel_os_from_marked(folder->Sel);
    else
      folder->Sel->Mirrored = false;
    zpf_sel_recount(folder->Sel);
    return ZPFM_OK;
  });
}

#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/naming/zpfm_naming.h"
#include "text.hpp"
// The Copy dialog's information, as upstream's CPanel::GetItemsInfoString
// (App.cpp) words it for the items it acts on.
extern "C" int64_t zpf_transfer_info_text(ZpfmFolder *folder, const int64_t *items, int64_t count,
                                          const char *shown, ZpfTextLookup lookup, void *user, char *out,
                                          int64_t capacity) {
  ZpfCtxUse use(folder);
  if (!folder || count < 1 || !items || !shown || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t total = 0;
    if (const int64_t r = zpfm_folder_get_num_items(folder, &total))
      return r;
    const zpf::Text t{lookup, user};
    const auto bytes = [&](uint64_t size) {
      std::string text = t(ZPF_TEXT("{0} bytes"));
      const auto at = text.find("{0}");
      if (at != std::string::npos)
        text.replace(at, 3, zpf::grouped(size));
      return text;
    };
    // A sum is unknown (UINT64_MAX, upstream's (UInt64)(Int64)-1) once an
    // item's size is; upstream's wraps past 2^64.
    constexpr uint64_t unknown = UINT64_MAX;
    uint64_t folders = 0, files = 0, folderSize = 0, fileSize = 0;
    std::vector<std::pair<std::string, bool>> names;
    std::string storage;
    for (int64_t i = 0; i < count; ++i) {
      if (items[i] < 0 || items[i] >= total)
        return ZPFM_ERR_INVALID_ARG;
      ZpfmProp prop{};
      int64_t r = zpf_item_prop(folder, items[i], ZPFM_ITEM_PROP_IS_FOLDER, &prop, storage);
      if (r != ZPFM_OK)
        return r;
      const bool isFolder = prop.kind == ZPFM_KIND_BOOL && prop.v.i64 == ZPFM_TRUE;
      // AddPropValueToSum reads the folder's own kpidSize: a folder on disk
      // has one only once its totals are counted (the C interface's item
      // property gives 0 for it).
      NWindows::NCOM::CPropVariant size;
      const HRESULT h = folder->Folder->GetProperty(UInt32(items[i]), kpidSize, &size);
      if (h != S_OK)
        return zpf_map_hresult(h);
      uint64_t &sum = isFolder ? folderSize : fileSize;
      if (sum != unknown)
        sum = size.vt == VT_UI8   ? sum + size.uhVal.QuadPart
              : size.vt == VT_UI4 ? sum + size.ulVal
              : size.vt == VT_UI2 ? sum + size.uiVal
              : size.vt == VT_UI1 ? sum + size.bVal
                                  : unknown;
      ++(isFolder ? folders : files);
      // GetItemRelPath: a Flat View item's name holds its path. An archive's
      // is shown as the panel shows it, not in the identity syntax.
      if (names.size() < 5) {
        r = zpf_item_prop(folder, items[i], ZPFM_ITEM_PROP_NAME, &prop, storage);
        if (r != ZPFM_OK)
          return r;
        std::string name = prop.kind == ZPFM_KIND_STR && prop.v.str ? prop.v.str : "";
        if (folder->Provider != ZPFM_PROVIDER_FS && folder->Provider != ZPFM_PROVIDER_VOLUMES) {
          std::string shown(name.size() + 2, '\0');
          int64_t n =
              zpf_archive_name(name.c_str(), ZPF_ARCHIVE_NAME_SHOWN, shown.data(), int64_t(shown.size()));
          if (n >= int64_t(shown.size())) {
            shown.resize(size_t(n) + 1);
            n = zpf_archive_name(name.c_str(), ZPF_ARCHIVE_NAME_SHOWN, shown.data(), int64_t(shown.size()));
          }
          if (n < 0)
            return n;
          shown.resize(size_t(n));
          name = shown;
        }
        names.emplace_back(name, isFolder);
      }
    }
    // AddValuePair2: a count with its size when that is known.
    std::string text;
    const auto pair = [&](const char *caption, uint64_t number, uint64_t size) {
      if (!number)
        return;
      text += t(caption) + ": " + zpf::grouped(number);
      if (size != unknown)
        text += "    ( " + bytes(size) + " )";
      text += "\n";
    };
    pair(ZPF_TEXT("Folders"), folders, folderSize);
    pair(ZPF_TEXT("Files"), files, fileSize);
    if (folderSize != unknown && folderSize && fileSize != unknown && fileSize)
      text += t(ZPF_TEXT("Size")) + ": " + bytes(folderSize + fileSize) + "\n";
    text += "\n";
    // The panel's folder prefix, as the panel shows it.
    text += shown;
    if (*shown && text.back() != '/')
      text += '/';
    // kCopyDialog_NumInfoLines - 6 names, then "  ..." for the rest.
    for (const auto &[name, isFolder] : names)
      text += "\n  " + name + (isFolder ? "/" : "");
    if (int64_t(names.size()) != count)
      text += "\n  ...";
    return zpf::copyText(text, out, capacity);
  });
}
