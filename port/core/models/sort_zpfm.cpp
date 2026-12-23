// port/core/models/sort_zpfm.cpp — the sort half of the flat-C seam.
//
// The comparator lives in the engine; the backend gets a materialised order
// vector (zpfm_folder_get_order) and the sort-state triple (folder props 104-106)
// and drives sorting only through zpfm_folder_resort (seam decision:
// never a comparator callback across the ABI).
//
// Rules ported from vendor UI/FileManager/PanelSort.cpp, kept exactly:
//   - CompareItems: dirs before files BEFORE the direction negation (:186-189,
//     :229), up to 3 passes sort-prop -> kpidName -> kpidPrefix (:200-224), final
//     tie on provider load index (:228). The kParentIndex arm (:179-180) is not
//     ported: the seam has no synthetic parent row; navigation is folder-open.
//   - CompareItems2: raw pass gate before anything (:104-127): no raw provider or
//     failing GetRawProp -> equal; empty raw data first; propType != kRaw -> equal;
//     the NtReparse special case is unreachable here (no NtReparse sort id on this
//     host, see port/abi/zpfm.h) and is not ported. Byte compare then runs inside
//     IFolderCompare::CompareItems(propIsRaw=1) — vendor CAgentFolder::CompareItems
//     with its CompareRawProps memcmp (Agent.cpp:502-529) is used verbatim.
//   - SortItemsWithPropID default-direction rule (:255-278) and SetSortRawStatus
//     (:84-96) are exposed as the ZPFM_SORT_DEFAULT / ZPFM_SORT_RAW_AUTO argument
//     values (header docs the exact mapping).
// The NAME pass uses CompareFileNames_ForFolderList, the verbatim vendor copy in
// port/core/upstream/PanelSort_zpfm.cpp shared with UI/Agent.

#include <new>
#include <string.h>
#include <algorithm>
#include <functional>
#include <vector>

#include "../../../vendor/7zip/CPP/Common/Common.h" // upstream StdAfx.h is just Common/Common.h
#include "../../../vendor/7zip/CPP/Common/Defs.h"   // MyCompare
#include "../../../vendor/7zip/CPP/Common/MyCom.h"
#include "../../../vendor/7zip/CPP/Common/MyString.h"

#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"

#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/CPP/7zip/Archive/IArchive.h" // IArchiveGetRawProps, NPropDataType
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/IFolder.h"

#include "../../abi/zpfm.h"
#include "../ops/zpf_folder.h"
#include "metadata.hpp"
#include "../ops/exception_barrier.hpp"

#define ZPFM_EXPORT_API extern "C" __attribute__((visibility("default")))

using NWindows::NCOM::CPropVariant;

// ---------------------------------------------------------------------------
// sort id <-> vendor PROPID
// ---------------------------------------------------------------------------

static bool zpf_sort_kpid(int64_t sortId, PROPID &kpid) {
  switch (sortId) {
  case ZPFM_SORT_ID_NAME:
    kpid = kpidName;
    return true;
  case ZPFM_SORT_ID_PATH:
    kpid = kpidPath;
    return true;
  case ZPFM_SORT_ID_SIZE:
    kpid = kpidSize;
    return true;
  case ZPFM_SORT_ID_PACKED_SIZE:
    kpid = kpidPackSize;
    return true;
  case ZPFM_SORT_ID_ATTRS:
    kpid = kpidAttrib;
    return true;
  case ZPFM_SORT_ID_IS_FOLDER:
    kpid = kpidIsDir;
    return true;
  case ZPFM_SORT_ID_MTIME:
    kpid = kpidMTime;
    return true;
  case ZPFM_SORT_ID_CTIME:
    kpid = kpidCTime;
    return true;
  case ZPFM_SORT_ID_ATIME:
    kpid = kpidATime;
    return true;
  case ZPFM_SORT_ID_CRC:
    kpid = kpidCRC;
    return true;
  case ZPFM_SORT_ID_EXT:
    kpid = kpidExtension;
    return true;
  case ZPFM_SORT_ID_SHA1:
    kpid = kpidSha1;
    return true;
  case ZPFM_SORT_ID_CHECKSUM:
    kpid = kpidChecksum;
    return true;
  default:
    return false;
  }
}

static int64_t zpf_sort_raw_auto(int64_t sortId) {
  // SetSortRawStatus port for the seam's sortable set: the IsRawProp columns upstream
  // are exactly the raw-provider columns (PanelItems.cpp:176-196); of those, the ids
  // this host exposes are SHA1 and CHECKSUM (NtSecurity/NtReparse are Win32-only and
  // carry no seam sort id).
  return (sortId == ZPFM_SORT_ID_SHA1 || sortId == ZPFM_SORT_ID_CHECKSUM) ? ZPFM_TRUE : ZPFM_FALSE;
}

// ---------------------------------------------------------------------------
// the comparator (PanelSort.cpp CompareItems + CompareItems2, one pair at a time)
// ---------------------------------------------------------------------------

namespace {

struct ZpfComparer {
  IFolderFolder *m_Folder;            // inner folder (fallback switch reads props here)
  CMyComPtr<IFolderCompare> Cmp;      // may be NULL (fallback switch)
  CMyComPtr<IArchiveGetRawProps> Raw; // may be NULL (raw pass yields equal)
  PROPID SortKpid;
  int RawState;            // 0/1 as applied
  int Ascending;           // 0/1 as applied
  std::vector<char> IsDir; // cached kpidIsDir per item

  int Pass(UInt32 i1, UInt32 i2, PROPID propID, int isRaw);

  // std::sort calls the comparator in boolean context: an int -1/0/1 result would
  // convert bool(-1)=bool(1)=true and make every unequal pair "less" both ways
  // (partition overrun, ASAN heap-buffer-overflow). The ordering math stays int
  // (Pass/MyCompare/-res negation, vendor shape); only the final answer is bool.
  bool operator()(UInt32 i1, UInt32 i2) {
    // dirs first, before any negation (upstream returns here, outside the chain)
    if (IsDir[i1] != IsDir[i2])
      return IsDir[i1] != 0;
    PROPID propID = SortKpid;
    int res = 0;
    for (unsigned iter = 0; iter < 3; iter++) {
      res = Pass(i1, i2, propID, iter ? 0 : RawState);
      if (res)
        break;
      if (propID == kpidName) {
        propID = kpidPrefix;
        continue;
      }
      if (iter)
        break;
      propID = kpidName;
    }
    if (res == 0)
      res = MyCompare(i1, i2); // provider load order keeps it a total order
    return (Ascending ? res : -res) < 0;
  }
};

// one PROPVARIANT via the inner interface; a failing GetProperty reads as VT_EMPTY,
// exactly how the vendor comparator sees it (its calls ignore the hres too). One
// that runs out of memory throws: the sort stops rather than order by a value
// that is not the item's.
static void zpf_get_prop(IFolderFolder *folder, UInt32 index, PROPID propID, CPropVariant &pv) {
  pv.Clear();
  const HRESULT h = folder->GetProperty(index, propID, &pv);
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  if (h != S_OK)
    pv.Clear();
}

static void zpf_get_name_u(IFolderFolder *folder, UInt32 index, UString &name) {
  CPropVariant pv;
  zpf_get_prop(folder, index, kpidName, pv);
  if (pv.vt == VT_BSTR)
    name.SetFromBstr(pv.bstrVal);
  else
    name.Empty();
}

} // namespace

// CompareItems2: NoProperty is exposed only by the internal metadata seam.
int ZpfComparer::Pass(UInt32 i1, UInt32 i2, PROPID propID, int isRaw) {
  if (propID == kpidNoProperty)
    return MyCompare(i1, i2);

  if (isRaw) {
    // panel-level raw gate, upstream order of checks (PanelSort.cpp:104-127)
    if (!Raw)
      return 0; // provider exposes no raw props: every GetRawProp would fail -> equal
    const void *d1, *d2;
    UInt32 s1, s2, t1, t2;
    if (Raw->GetRawProp(i1, propID, &d1, &s1, &t1) != S_OK)
      return 0;
    if (Raw->GetRawProp(i2, propID, &d2, &s2, &t2) != S_OK)
      return 0;
    if (s1 == 0)
      return (s2 == 0) ? 0 : -1;
    if (s2 == 0)
      return 1;
    if (t1 != NPropDataType::kRaw)
      return 0;
    if (t2 != NPropDataType::kRaw)
      return 0;
    // NtReparse short-info special case not ported: no NtReparse sort id (see header).
    if (Cmp) {
      const Int32 order = Cmp->CompareItems(i1, i2, propID, 1); // agent memcmp path (Agent.cpp:502)
      zpf::compare_rethrow();
      return order;
    }
    // fallback provider without IFolderCompare: vendor CompareRawProps byte order inline
    for (UInt32 i = 0; i < s1 && i < s2; i++) {
      const Byte b1 = ((const Byte *)d1)[i];
      const Byte b2 = ((const Byte *)d2)[i];
      if (b1 < b2)
        return -1;
      if (b1 > b2)
        return 1;
    }
    if (s1 < s2)
      return -1;
    if (s1 > s2)
      return 1;
    return 0;
  }

  if (Cmp) {
    const Int32 order = Cmp->CompareItems(i1, i2, propID, 0);
    zpf::compare_rethrow();
    return order;
  }

  // Upstream PanelSort switch for a folder that answers no IFolderCompare:
  // NAME natural, EXT natural from the last dot, else tagged-variant compare.
  IFolderFolder *folder = m_Folder;
  switch (propID) {
  case kpidName: {
    UString n1, n2;
    zpf_get_name_u(folder, i1, n1);
    zpf_get_name_u(folder, i2, n2);
    return CompareFileNames_ForFolderList(n1.Ptr(), n2.Ptr());
  }
  case kpidExtension: {
    UString n1, n2;
    zpf_get_name_u(folder, i1, n1);
    zpf_get_name_u(folder, i2, n2);
    const int d1 = n1.ReverseFind_Dot();
    const int d2 = n2.ReverseFind_Dot();
    return CompareFileNames_ForFolderList(n1.Ptr(d1 < 0 ? n1.Len() : (unsigned)d1),
                                          n2.Ptr(d2 < 0 ? n2.Len() : (unsigned)d2));
  }
  }
  CPropVariant p1, p2;
  zpf_get_prop(folder, i1, propID, p1);
  zpf_get_prop(folder, i2, propID, p2);
  if (p1.vt != p2.vt)
    return MyCompare((int)p1.vt, (int)p2.vt);
  if (p1.vt == VT_BSTR)
    return MyStringCompareNoCase(p1.bstrVal, p2.bstrVal);
  return p1.Compare(p2);
}

// ---------------------------------------------------------------------------
// apply + probe + exports
// ---------------------------------------------------------------------------

// Build the comparer over one inner folder: QI the two optional inner interfaces
// (both answered verbatim by vendor CAgentFolder; IFolderCompare also by the port
// ZpfmFsFolder) and cache the dir bits (upstream IsItem_Folder, panel-level).
static bool zpf_sort_prepare(IFolderFolder *folder, UInt32 numItems, PROPID sortKpid, int rawState,
                             int ascending, ZpfComparer &cmp) {
  cmp.m_Folder = folder;
  cmp.Cmp = NULL;
  cmp.Raw = NULL;
  cmp.SortKpid = sortKpid;
  cmp.RawState = rawState;
  cmp.Ascending = ascending;
  folder->QueryInterface(IID_IFolderCompare, (void **)&cmp.Cmp);
  folder->QueryInterface(IID_IArchiveGetRawProps, (void **)&cmp.Raw);
  cmp.IsDir.assign(numItems, 0);
  for (UInt32 i = 0; i < numItems; i++) {
    CPropVariant pv;
    zpf_get_prop(folder, i, kpidIsDir, pv);
    if (pv.vt == VT_BOOL)
      cmp.IsDir[i] = (pv.boolVal != VARIANT_FALSE) ? 1 : 0;
  }
  return true;
}

static void zpf_sort_release(ZpfComparer &cmp) {
  // zpf_sort_prepare took QI AddRefs; give them back (each apply/probe owns one
  // comparer lifetime).
  if (cmp.Cmp)
    cmp.Cmp.Release();
  if (cmp.Raw)
    cmp.Raw.Release();
  cmp.Cmp = NULL;
  cmp.Raw = NULL;
}

static bool zpf_sort_perm_valid(const std::vector<UInt32> &order, UInt32 numItems) {
  if (order.size() != (size_t)numItems)
    return false;
  std::vector<char> seen(numItems, 0);
  for (size_t i = 0; i < order.size(); i++) {
    if (order[i] >= numItems || seen[order[i]])
      return false;
    seen[order[i]] = 1;
  }
  return true;
}

int64_t zpf_sort_caps_probe(IFolderFolder *folder) {
  if (!folder)
    return 0;
  UInt32 n = 0;
  if (folder->GetNumberOfItems(&n) != S_OK || n == 0)
    return 0;
  ZpfComparer cmp;
  if (!zpf_sort_prepare(folder, n, kpidName, 0, 1, cmp))
    return 0;
  std::vector<UInt32> order;
  order.resize(n);
  for (UInt32 i = 0; i < n; i++)
    order[i] = i;
  // By reference: libstdc++ copies a by-value comparator at every recursion
  // level, and this one holds a per-item vector (quadratic in the item count).
  std::sort(order.begin(), order.end(), std::ref(cmp));
  zpf_sort_release(cmp);
  const bool ok = zpf_sort_perm_valid(order, n);
  return ok ? ZPFM_CAP_RESORT : 0;
}

void zpf_sort_state(const ZpfmFolder *folder, int64_t *sortId, int64_t *ascending, int64_t *raw) {
  const ZpfmSortState *s = folder ? folder->Sort : NULL;
  *sortId = s ? s->SortId : ZPFM_SORT_ID_NAME; // fresh-folder triple per zpfm.h:
  *ascending = s ? s->Ascending : ZPFM_TRUE;   //   (NAME, ascending, display)
  *raw = s ? s->Raw : ZPFM_FALSE;
}

ZpfmResult zpf_sort_apply(ZpfmFolder *folder, int64_t sortId, int64_t ascending, int64_t raw) {
  if (!folder || !folder->Folder)
    return ZPFM_ERR_INVALID_ARG;
  PROPID kpid;
  if (!zpf_sort_kpid(sortId, kpid))
    return ZPFM_ERR_INVALID_ARG;
  return zpf_sort_property(folder, kpid, sortId, ascending,
                           raw == ZPFM_SORT_RAW_AUTO ? zpf_sort_raw_auto(sortId) : raw);
}

ZpfmResult zpf_sort_property(ZpfmFolder *folder, PROPID kpid, int64_t sortId, int64_t ascending,
                             int64_t raw) {
  if (ascending != ZPFM_SORT_ASC && ascending != ZPFM_SORT_DESC && ascending != ZPFM_SORT_DEFAULT)
    return ZPFM_ERR_INVALID_ARG;
  if (raw != ZPFM_SORT_DISPLAY && raw != ZPFM_SORT_RAW && raw != ZPFM_SORT_RAW_AUTO)
    return ZPFM_ERR_INVALID_ARG;

  // argument rules, upstream order: direction first (SortItemsWithPropID), then raw
  // status recomputed for the effective sort id (SetSortRawStatus runs after _sortID
  // is fixed, PanelSort.cpp:276).
  int64_t curId, curAsc, curRaw;
  zpf_sort_state(folder, &curId, &curAsc, &curRaw);
  // The sort shown names its property by a public id or by the metadata
  // seam's (2^40 + metadata id): the same property and raw state is the same
  // sort, whichever named it.
  const int64_t metadataBase = INT64_C(1) << 40;
  const int64_t newRawState = (raw == ZPFM_SORT_RAW_AUTO) ? zpf_sort_raw_auto(sortId) : raw;
  PROPID curKpid = kpidNoProperty;
  bool curKnown = true;
  if (curId >= metadataBase) {
    const int64_t meta = curId - metadataBase;
    curKpid = PROPID(meta >= (INT64_C(1) << 32) ? meta - (INT64_C(1) << 32) : meta);
  } else
    curKnown = zpf_sort_kpid(curId, curKpid);
  const bool sameSort =
      sortId == curId || (curKnown && curKpid == kpid && (curRaw != 0) == (newRawState != 0));
  int64_t newAsc;
  if (ascending != ZPFM_SORT_DEFAULT)
    newAsc = ascending;
  else if (sameSort)
    newAsc = curAsc ? ZPFM_SORT_DESC : ZPFM_SORT_ASC; // re-click toggles
  else
    switch (kpid) {
    case kpidSize:
    case kpidPackSize:
    case kpidCTime:
    case kpidATime:
    case kpidMTime:
      newAsc = ZPFM_SORT_DESC; // upstream default direction: false
      break;
    default:
      newAsc = ZPFM_SORT_ASC;
      break;
    }
  const int64_t newRaw = newRawState;

  UInt32 n = 0;
  {
    const HRESULT h = folder->Folder->GetNumberOfItems(&n);
    if (h != S_OK)
      return zpf_map_hresult(h);
  }

  ZpfComparer cmp;
  zpf_sort_prepare(folder->Folder, n, kpid, (int)newRaw, (int)newAsc, cmp);

  std::vector<UInt32> order;
  order.resize(n);
  for (UInt32 i = 0; i < n; i++)
    order[i] = i;
  // By reference: libstdc++ copies a by-value comparator at every recursion
  // level, and this one holds a per-item vector (quadratic in the item count).
  std::sort(order.begin(), order.end(), std::ref(cmp));
  zpf_sort_release(cmp);
  if (!zpf_sort_perm_valid(order, n))
    return ZPFM_ERR_INTERNAL; // comparator produced garbage: refuse to publish it
  // Tree view shows its shown items, each folder's rows in this order.
  if (folder->Tree) {
    if (folder->Tree->Flags.size() != n)
      return ZPFM_ERR_INTERNAL;
    try {
      zpf::tree_order(folder, order);
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  }

  if (!folder->Sort)
    folder->Sort = new (std::nothrow) ZpfmSortState;
  else
    folder->Sort->Order.clear();
  if (!folder->Sort)
    return ZPFM_ERR_NO_MEM;
  folder->Sort->SortId = sortId;
  folder->Sort->Ascending = newAsc;
  folder->Sort->Raw = newRaw;
  folder->Sort->Order.swap(order);
  return ZPFM_OK;
}

ZpfmResult zpf_sort_reapply(ZpfmFolder *folder) {
  int64_t id, ascending, raw;
  zpf_sort_state(folder, &id, &ascending, &raw);
  // A sort the metadata seam named (2^40 + its id; a raw property's id past
  // 2^32, zpf_metadata_sort).
  const int64_t metadataBase = INT64_C(1) << 40, rawBase = INT64_C(1) << 32;
  if (id >= metadataBase) {
    const int64_t meta = id - metadataBase;
    return zpf_sort_property(folder, PROPID(meta >= rawBase ? meta - rawBase : meta), id, ascending,
                             meta >= rawBase ? ZPFM_SORT_RAW : ZPFM_SORT_DISPLAY);
  }
  return zpf_sort_apply(folder, id, ascending, raw);
}

ZPFM_EXPORT_API int64_t zpfm_folder_resort(ZpfmFolder *folder, int64_t sort_id, int64_t ascending,
                                           int64_t raw) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    return zpf_sort_apply(folder, sort_id, ascending, raw);
  });
}

ZPFM_EXPORT_API int64_t zpfm_folder_get_order(ZpfmFolder *folder, int64_t pos, int64_t *out_item_index) {
  ZpfCtxUse use(folder);
  if (!folder || !out_item_index || !folder->Folder || pos < 0)
    return ZPFM_ERR_INVALID_ARG;
  UInt32 n = 0;
  {
    const HRESULT h = folder->Folder->GetNumberOfItems(&n);
    if (h != S_OK)
      return zpf_map_hresult(h);
  }
  // In Tree view the rows are the shown items (zpf_display_rows).
  const int64_t rows = zpf::tree_rows(folder, int64_t(n));
  if ((UInt64)pos >= (UInt64)rows)
    return ZPFM_ERR_INVALID_ARG;
  // A sort state recorded against a different item count is stale (folder contents
  // changed under us): fall back to the identity rather than publishing a lie.
  if (folder->Sort && folder->Sort->Order.size() == (size_t)rows)
    *out_item_index = (int64_t)(uint64_t)folder->Sort->Order[(size_t)pos];
  else
    *out_item_index = pos;
  return ZPFM_OK;
}
