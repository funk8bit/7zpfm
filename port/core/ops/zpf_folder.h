// port/core/ops/zpf_folder.h — internal (NOT the seam) shared contract between
// port/core/ops/abi_zpfm.cpp (context lifecycle, caps) and port/core/ops/folder_zpfm.cpp
// (folder ops). Nothing here crosses the flat-C boundary; see port/abi/zpfm.h.
#ifndef ZIP7_INC_PORT_ZPF_FOLDER_H
#define ZIP7_INC_PORT_ZPF_FOLDER_H

#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <thread>
#include <unordered_set>
#include <vector>
struct ZpfOperationIdentity;
struct ZpfDisplayState;
namespace zpf {
struct KeptPassword;
}
class ZpfVolumeFailure;

#include "../../../vendor/7zip/CPP/Common/MyCom.h"
#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/MyWindows.h"
#include "../../../vendor/7zip/CPP/7zip/UI/FileManager/IFolder.h"
#include "../../abi/zpfm.h"
#include "../models/open_errors.hpp"

// The natural-order name comparison ported verbatim from vendor PanelSort.cpp in
// port/core/upstream/PanelSort_zpfm.cpp (the single symbol UI/Agent needs from that file);
// sort_zpfm.cpp reuses the same function for the seam's NAME pass.
extern int CompareFileNames_ForFolderList(const wchar_t *s1, const wchar_t *s2);

// Sort state of one folder. Created at open (the reference FM never
// paints provider order), holding the fresh triple NAME/ascending/display and its
// materialised permutation. Order holds provider-item indices, position -> item.
struct ZpfmSortState {
  int64_t SortId;    // ZPFM_SORT_ID_*
  int64_t Ascending; // ZPFM_TRUE / ZPFM_FALSE
  int64_t Raw;       // ZPFM_TRUE / ZPFM_FALSE
  std::vector<UInt32> Order;
  ZpfmSortState() : SortId(ZPFM_SORT_ID_NAME), Ascending(ZPFM_TRUE), Raw(ZPFM_FALSE) {}
};

// Three-way selection state of one folder, the port of the panel-side
// tri-state in vendor Panel.h/PanelSelect.cpp: focus (vendor GetFocusedItem),
// OS selection (vendor LVIS_SELECTED) and marked set (vendor _selectedStatusVector).
// Sets are per provider item index; Os mirrors Marked after every seam op (the
// upstream detail-view sync), kept separate because the operated rule consults
// them separately. Anchor records the normal-mode range origin. Lives on the folder handle:
// fresh at open, freed with it, clamped on read if the item count shrank.
struct ZpfmSel {
  int64_t Focus;        // item index or -1
  int64_t Anchor;       // the list control's shift-click range anchor or -1
  std::vector<char> Os; // per provider item
  std::vector<char> Marked;
  // Set sizes, recounted once by every operation that changes the sets, so
  // queries never rescan archive-controlled item counts.
  int64_t OsCount = 0;
  int64_t MarkedCount = 0;
  // True while Os equals Marked, as every operation leaves them; moving the
  // focus alone (zpf_display_focus) and alternative Select by Type set them
  // apart. A Ctrl-click then changes one item of each, not every item.
  bool Mirrored = true;
  // Upstream's ".." row (Show ".." item), display row 0 while Dots: it may
  // have the focus (Focus is then -1), be selected (never marked, so never
  // operated) and be a range's anchor (Anchor is then -1).
  bool Dots = false, DotsFocused = false, DotsSelected = false, DotsAnchor = false;
  // A selection band being dragged: the marks and ".." as it began.
  bool Banding = false, BandDots = false;
  std::vector<char> BandStart;
  // Alternative selection mode's Shift+arrow run (upstream's
  // _selectionIsDefined and _selectMark): the mark its rows take, from its
  // first Shift+arrow until Shift goes down again or the folder is listed.
  bool RunDefined = false, RunMark = false;
  // Alternative selection mode's Shift-click start (upstream's
  // _startGroupSelect): the display row, ".." included, of the last press on
  // a row without Shift; 0 after a listing. Keys do not move it.
  int64_t GroupStart = 0;
  void leaveDots(bool deselect) {
    DotsFocused = DotsAnchor = false;
    if (deselect)
      DotsSelected = false;
  }
  // Changed by every operation that changes the sets (recount, a Ctrl-click),
  // so an answer worked out from them (Tree view's operated items) is kept
  // until they change.
  uint64_t Generation = 0;
  ZpfmSel() : Focus(-1), Anchor(-1) {}
  void recount() {
    ++Generation;
    OsCount = 0;
    for (char os : Os)
      if (os)
        OsCount++;
    MarkedCount = 0;
    for (char marked : Marked)
      if (marked)
        MarkedCount++;
  }
};

// A folder listed as Tree view lists it (tree_zpfm.cpp, zpfm_tree.h): per
// item, in the provider's item order, in which a folder comes before what is
// in it (depth first). Shown items are those whose folders above are all
// expanded; Sort->Order holds them alone, in tree order.
struct ZpfmTreeInfo {
  std::string Location;                    // the route's PATH, the memory's key
  std::vector<int64_t> Parent;             // the folder item above; -1 at the top
  std::vector<uint32_t> Depth;             // 0 at the top
  std::vector<uint8_t> Flags;              // ZPF_TREE_EXPANDABLE, ZPF_TREE_EXPANDED and the kTree* below
  std::vector<int64_t> Top;                // the items at the top, in item order
  static constexpr uint8_t kShown = 0x10;  // every folder above is expanded
  static constexpr uint8_t kListed = 0x20; // what is in it is listed (expanded, or kept for a selection)
  // Made by each sort: the shown items below each item (and the top's, at
  // index n), in display order, as ranges of Children.
  std::vector<int64_t> ChildStart;
  std::vector<int64_t> Children;
  // The operated items worked out for a selection generation (ZpfmSel).
  uint64_t OperatedGeneration = UINT64_MAX;
  std::vector<int64_t> Operated;
  bool shown(int64_t item) const {
    return item >= 0 && size_t(item) < Flags.size() && (Flags[item] & kShown);
  }
};

// The opaque handle behind ZpfmFolder* (definition shared because
// sort_zpfm.cpp reads Folder/Sort alongside folder_zpfm.cpp).
struct ZpfmFolder {
  ZpfmCtx *Ctx = nullptr; // owning context
  int64_t Provider = 0;   // ZPFM_PROVIDER_*
  AString Path;           // canonical open path (rules already applied)
  AString Name;           // display name (last component)
  AString Parent;         // valid iff HasParent
  bool HasParent = false;
  bool Flat = false;
  bool Inspection = false;
  int64_t Unlisted = 0; // why a refreshed filesystem folder is shown empty (ZPF_NAVIGATION_REFRESH)
  std::shared_ptr<const ZpfOperationIdentity> OpenIdentity;
  CMyComPtr<IFolderFolder> Folder;    // CAgentFolder or ZpfmFsFolder
  ZpfmSortState *Sort = nullptr;      // materialised at open
  ZpfmSel *Sel = nullptr;             // three-way selection state, folder-owned
  std::unique_ptr<ZpfmTreeInfo> Tree; // Tree view's listing (Flat is set too)
  // zpfm_folder_get_item_prop's texts (an item's name, its identity), kept
  // for their room: a read allocates nothing once they fit.
  std::string ItemName, ItemText;
};

// The context is defined here so folder ops reach its registry. Message is the
// last message, UTF-8 NUL-terminated. Property text goes to caller buffers
// (zpf_text_result). Folders opened on a context are owned by it: zpfm_close()
// releases every folder still open.
struct ZpfmCtx {
  const char *MessageSource = nullptr;
  bool MessageHasArgument = false;
  AString MessageArgument;
  AString Message;                     // last message, UTF-8, NUL-terminated
  std::vector<ZpfmFolder *> Folders;   // open folders, owned
  std::atomic<std::thread::id> User{}; // thread inside an entry point (ZPF_CONTEXT_GUARD)
  // The levels of the last open that found an archive it could not open, as
  // upstream keeps them for its message; empty after any other open.
  std::vector<zpf::ArcLevel> FailedOpen;
  // A volume of an archive opened on this context that failed when it was
  // opened again or read (volume_streams.hpp), for the open or the operation
  // to name. Made at the first open.
  std::shared_ptr<ZpfVolumeFailure> VolumeFailure;
};

// ZPFM_TEXT_RESULT (zpfm.h): the caller's text buffer must be absent with zero
// capacity or present with a positive one.
inline bool zpf_text_args_valid(const char *text, int64_t capacity) {
  return capacity == 0 || (capacity > 0 && text);
}

// Copies a STR value into the caller's buffer, or reports the capacity it needs.
inline int64_t zpf_text_result(ZpfmProp *prop, const char *value, size_t length, char *text,
                               int64_t capacity) {
  prop->kind = ZPFM_KIND_STR;
  prop->v.str = nullptr;
  if ((uint64_t)capacity <= length)
    return (int64_t)length + 1;
  memcpy(text, value, length);
  text[length] = 0;
  prop->v.str = text;
  return ZPFM_OK;
}

// Reads an item property for engine-internal use. STR text is held in storage,
// which prop->v.str points into until storage changes; reuse one storage
// string across a loop.
inline int64_t zpf_item_prop(ZpfmFolder *folder, int64_t item, int64_t prop_id, ZpfmProp *prop,
                             std::string &storage) {
  if (storage.size() < 256)
    storage.resize(256);
  int64_t r = zpfm_folder_get_item_prop(folder, item, prop_id, prop, &storage[0], (int64_t)storage.size());
  if (r > 0) {
    storage.resize((size_t)r);
    r = zpfm_folder_get_item_prop(folder, item, prop_id, prop, &storage[0], r);
  }
  return r > 0 ? ZPFM_ERR_INTERNAL : r; // the value cannot grow between the two reads
}

// One thread at a time uses a context and its folders. With ZPF_CONTEXT_GUARD
// (Debug builds by default) every C entry point taking a context or folder
// marks the context in use and stops the process when another thread is
// already inside one; nested entries on the same thread are allowed. Without
// it the guard does nothing.
class ZpfCtxUse {
public:
  explicit ZpfCtxUse(ZpfmCtx *ctx);
  explicit ZpfCtxUse(const ZpfmFolder *folder);
  ~ZpfCtxUse();
  ZpfCtxUse(const ZpfCtxUse &) = delete;
  ZpfCtxUse &operator=(const ZpfCtxUse &) = delete;

private:
  // The layout is the same with or without ZPF_CONTEXT_GUARD: code built
  // without the guard may share these objects with code built with it.
  [[maybe_unused]] ZpfmCtx *Ctx = nullptr;
  [[maybe_unused]] bool Owner = false;
};

// Capability contribution for zpf_caps(): probes the live engine and returns
// ZPFM_CAP_FOLDER_OPEN and/or ZPFM_CAP_FS_FOLDER and ZPFM_CAP_RESORT
// (0 when a probe fails). Computed once, cached inside folder_zpfm.cpp.
int64_t zpf_folder_caps_probe();

// The live RESORT probe (sort_zpfm.cpp): run the real comparator over the given
// folder with (NAME, ascending, display) and require a valid permutation of the
// folder's own item count. Returns ZPFM_CAP_RESORT or 0.
int64_t zpf_sort_caps_probe(IFolderFolder *folder);

// Comparator core (sort_zpfm.cpp): apply sort state to one folder handle's inner
// IFolderFolder. Validates args at the seam level; used by zpfm_folder_resort.
ZpfmResult zpf_sort_apply(ZpfmFolder *folder, int64_t sortId, int64_t ascending, int64_t raw);
// An open archive folder listed flat in place, without opening it again.
int64_t zpf_folder_flat_in_place(ZpfmFolder *folder);
/* The outer archive of a level opened again from its file (a refresh), as
   zpfm_folder_open_with_callbacks and zpf_open_format open it (format "" for
   automatic): its password question is answered first with the level's kept
   password (kept, may be null), which the new view's identity keeps too; when
   that no longer opens it (the file changed), it is opened once more, asking,
   and the answer that opens it is kept. */
int64_t zpf_folder_open_level(ZpfmCtx *ctx, const char *path, const char *format,
                              const ZpfmReadCallbacks *callbacks,
                              const std::shared_ptr<zpf::KeptPassword> &kept, ZpfmFolder **out_folder);
/* zpf_operation_identity_view, entering directory's folders as far as they
   exist (upstream's BindToPath inside an archive a panel has open): one open
   of the archive. The returned folder's identity names the folder reached. */
int64_t zpf_operation_identity_view_below(const ZpfOperationIdentity *, ZpfmCtx *, const char *directory,
                                          int64_t flat, const ZpfmReadCallbacks *, ZpfmFolder **);
/* zpf_operation_read_enter, whose open of the member is the level's view at
   directory (identity syntax; "" its root), Flat View when flat, made in into:
   *shown belongs to into and keeps the level's identity. The member is opened,
   and its password asked, once. */
int64_t zpf_operation_read_enter_view(const ZpfOperationIdentity *, const char *member, const char *format,
                                      const ZpfmReadCallbacks *, ZpfmCtx *into, const char *directory,
                                      int64_t flat, ZpfmFolder **shown, ZpfOperationIdentity **out);
namespace zpf {
// The path a panel shows for an archive view's folder (zpf_route_text's
// PATH): the outer archive's file, the archives opened inside it and the
// folders, by their shown names; never a nested level's private copy
// (transfer_zpfm.cpp).
std::string shown_path(const ZpfOperationIdentity &identity);
// Whether an absolute path lies in a private stage this process holds (a
// nested level's copy, or one read without a panel: operation_parts.hpp's
// Stage), as written or through links: such a copy changes only through its
// level, so no Copy or Move takes a destination there (transfer_zpfm.cpp).
bool private_stage(const std::string &path);
} // namespace zpf

// What an archive view's handler can change, as upstream's CAgent::CanUpdate
// asks its format: items (add, delete, make, rename) in a handler with named
// items; a rename also in gzip, which stores its one item's name.
bool zpf_archive_can_update(ZpfmFolder *folder);
bool zpf_archive_can_rename(ZpfmFolder *folder);
bool zpf_archive_can_comment(ZpfmFolder *folder);
// Whether an archive view shows a checksum file (upstream's kpidIsHash): the
// commands that would treat its lines as items are refused, as upstream's
// File menu greys them out.
bool zpf_archive_is_hash(ZpfmFolder *folder);

// Read the effective state triple of a folder (fresh default when unsorted).
void zpf_sort_state(const ZpfmFolder *folder, int64_t *sortId, int64_t *ascending, int64_t *raw);
// Sorts the folder again as it is sorted now (Tree view after a change).
ZpfmResult zpf_sort_reapply(ZpfmFolder *folder);

namespace zpf {
// What Tree view (tree_zpfm.cpp) asks of a folder's provider (folder_zpfm.cpp):
// the entries of one of its folders, as listed now or listed again, and a new
// item list made of them. An entry is an id: the items listed now are 0 to
// count() - 1, and each entry list() reads gets the next id after them.
class TreeSource {
public:
  virtual ~TreeSource() = default;
  virtual int64_t count() const = 0;
  // An entry's own name (the memory's key), whether it is a folder that
  // expands (on disk a folder, not a link to one; in an archive a folder), and
  // what it is in another listing of the same folder (on disk its path below
  // the top; in an archive its place in the archive).
  virtual std::string name(int64_t id) const = 0;
  virtual bool expandable(int64_t id) const = 0;
  virtual std::string key(int64_t id) const = 0;
  // An entry's index in the archive (its handler's), or -1 (on disk, or a
  // folder an archive does not store).
  virtual int64_t archiveIndex(int64_t) const { return -1; }
  // The archive indices of the folders that hold the items given by theirs,
  // where an archive names deep items by upstream's placeholder (the tree
  // proxy, CAgentFolder::GetPrefix), so that their names find no folder;
  // nothing elsewhere.
  virtual void holding(const std::vector<int64_t> &, std::unordered_set<int64_t> &) const {}
  // Reads the entries of folder (an entry, or -1 for the top) into out, in the
  // provider's order. A folder that cannot be listed says why.
  virtual int64_t list(int64_t folder, std::vector<int64_t> &out) = 0;
  // The provider lists ids, in that order, as a tree (its own cached details
  // of an item listed now move with it); retract() puts the listing as it
  // was. Nothing changes when commit fails.
  virtual int64_t commit(const std::vector<int64_t> &ids) = 0;
  virtual void retract() = 0;
};
// The folder's source, or ZPFM_ERR_NOT_SUPPORTED (Volumes, a Flat View, a
// folder another engine lists). cancel is asked between entries.
int64_t tree_source(ZpfmFolder *folder, int64_t (*cancel)(void *), void *data,
                    std::unique_ptr<TreeSource> &out);
// Tree view's order of the shown items (tree_zpfm.cpp), from the folder's
// whole sorted order: each folder's rows among themselves, in that order.
void tree_order(ZpfmFolder *folder, std::vector<UInt32> &order);
// The rows the display shows: the shown items in Tree view, else every item.
int64_t tree_rows(const ZpfmFolder *folder, int64_t items);
// Tree view's marked items less those inside a marked folder, in item order,
// worked out once per selection generation (ZpfmSel): ZPFM_OK with *out, or
// ZPFM_ERR_NO_MEM.
int64_t tree_operated(ZpfmFolder *folder, const std::vector<int64_t> **out);
// The names a saved display state marks (display_zpfm.cpp), sorted; in an
// archive's Tree view also their archive indices (archive_item_index).
const std::vector<std::string> &display_marked(const ZpfDisplayState *state);
const std::vector<int64_t> &display_marked_indices(const ZpfDisplayState *state);
// An archive view's item's index in the archive (its handler's), or -1.
int64_t archive_item_index(ZpfmFolder *folder, int64_t item);
// The focus moved to item as zpf_display_key moves it, with its modifiers
// (ZPF_KEY_SHIFT, ZPF_KEY_CTRL) and alternative selection mode.
int64_t display_move(ZpfmFolder *folder, int64_t item, int64_t modifiers, int64_t alternative);
} // namespace zpf

// Release and unregister every folder still open on ctx (called by zpfm_close).
void zpf_ctx_release_folders(ZpfmCtx *ctx);

// The one vendor-HRESULT -> ZpfmResult table (defined in abi_zpfm.cpp; declared
// here so folder ops share it — exactly one mapping table in the core).
ZpfmResult zpf_map_hresult(HRESULT h);
// A failed listing or metadata read: an errno is the system's reason as a
// read gives it (zpf::read_result); anything else goes through the table.
ZpfmResult zpf_listing_result(HRESULT h);

// Selection state allocation, owned by the folder handle like Sort.
// folder_zpfm.cpp calls zpf_sel_new on the success path of every open (fresh
// state per folder is the rule, no inheritance) and deletes Sel wherever Sort
// is deleted. Returns NULL on allocation failure.
ZpfmSel *zpf_sel_new();

#endif // ZIP7_INC_PORT_ZPF_FOLDER_H
