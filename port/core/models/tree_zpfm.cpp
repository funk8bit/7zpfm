// port/core/models/tree_zpfm.cpp — Tree view (abi/tree/zpfm_tree.h).
//
// A folder in Tree view is listed as Flat View lists it (folder->Flat: items
// are named by their paths below the panel's folder), limited to the folders
// that are expanded and to those that hold a selected item. Its provider
// gives the entries (zpf::TreeSource, folder_zpfm.cpp). A change lists anew
// only the folder it expands, reuses the rest of the listing, and moves the
// selection with the items; it is built aside and committed with its sort,
// or the folder stays as it was.
#include "../../abi/tree/zpfm_tree.h"
#include "../../abi/display/zpfm_view.h"
#include "../ops/zpf_folder.h"
#include "../ops/archive_names.hpp"
#include "../ops/exception_barrier.hpp"
#include "text.hpp"

#include <algorithm>
#include <cstring>
#include <list>
#include <map>
#include <memory>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace {

// Folders by name from a top (node 0), as nodes in one vector: nothing
// copies, frees or searches it recursively, however deep a hostile archive's
// folders go. A node erased with what is below it is left unused until the
// vector is compacted.
template <typename Value> struct Trie {
  struct Node {
    int64_t parent = -1;
    std::string name;
    Value value{};
    std::map<std::string, int64_t> children;
  };
  std::vector<Node> nodes = std::vector<Node>(1);
  size_t unused = 0;
  int64_t child(int64_t node, const std::string &name) const {
    const auto at = nodes[size_t(node)].children.find(name);
    return at == nodes[size_t(node)].children.end() ? -1 : at->second;
  }
  int64_t make(int64_t node, const std::string &name, const Value &value) {
    const int64_t found = child(node, name);
    if (found >= 0)
      return found;
    nodes.push_back(Node{node, name, value, {}});
    const int64_t made = int64_t(nodes.size() - 1);
    nodes[size_t(node)].children.emplace(name, made);
    return made;
  }
  // What is below node goes.
  void clearBelow(int64_t node) {
    std::vector<int64_t> stack;
    for (const auto &kid : nodes[size_t(node)].children)
      stack.push_back(kid.second);
    nodes[size_t(node)].children.clear();
    while (!stack.empty()) {
      const int64_t at = stack.back();
      stack.pop_back();
      for (const auto &kid : nodes[size_t(at)].children)
        stack.push_back(kid.second);
      nodes[size_t(at)].children.clear();
      ++unused;
    }
  }
  // node goes, with what is below it.
  void erase(int64_t node) {
    clearBelow(node);
    nodes[size_t(nodes[size_t(node)].parent)].children.erase(nodes[size_t(node)].name);
    ++unused;
  }
  // Once most nodes are unused, the vector holds only the used ones.
  void compact() {
    if (unused < 1024 || unused * 2 < nodes.size())
      return;
    std::vector<Node> kept;
    kept.reserve(nodes.size() - unused);
    kept.push_back(Node{-1, {}, nodes[0].value, {}});
    std::vector<std::pair<int64_t, int64_t>> stack{{0, 0}}; // old, new
    while (!stack.empty()) {
      const auto [old, made] = stack.back();
      stack.pop_back();
      for (const auto &kid : nodes[size_t(old)].children) {
        kept.push_back(Node{made, kid.first, nodes[size_t(kid.second)].value, {}});
        const int64_t now = int64_t(kept.size() - 1);
        kept[size_t(made)].children.emplace(kid.first, now);
        stack.push_back({kid.second, now});
      }
    }
    nodes.swap(kept);
    unused = 0;
  }
};

// A panel's expansions below one folder: a node for each folder whose state
// is not what it inherits. A folder without a node of its own is expanded
// when the folder above has `all` (Expand All), and has `all` too. The top
// stands for the panel's folder, always shown expanded.
struct State {
  bool expanded = false;
  bool all = false;
};
using Memory = Trie<State>;
struct Effective {
  int64_t node; // the folder's own node, or -1
  bool expanded;
  bool all;
};
Effective lookup(const Memory &memory, int64_t parent, bool parentAll, const std::string &name) {
  const int64_t node = parent >= 0 ? memory.child(parent, name) : -1;
  if (node >= 0)
    return {node, memory.nodes[size_t(node)].value.expanded, memory.nodes[size_t(node)].value.all};
  return {-1, parentAll, parentAll};
}

constexpr size_t kLocations = 64;
struct Location {
  std::string path;
  Memory memory;
};

// The folders, by name from the top, that hold the names a saved state marks.
// An archive names its items in the identity syntax (a '%' escaped, an empty
// name %00): each part is compared as the archive names it.
using Keep = Trie<char>;
void keepFolders(const std::vector<std::string> &names, bool archive, Keep &keep) {
  std::string raw;
  for (const auto &name : names) {
    int64_t node = 0;
    size_t start = 0;
    for (size_t slash; (slash = name.find('/', start)) != std::string::npos; start = slash + 1) {
      const std::string part = name.substr(start, slash - start);
      if (archive && !zpf::archiveComponentRaw(part, raw))
        break;
      node = keep.make(node, archive ? raw : part, 0);
    }
  }
}

constexpr uint8_t kShown = ZpfmTreeInfo::kShown;
constexpr uint8_t kListed = ZpfmTreeInfo::kListed;
constexpr uint8_t kExpandable = uint8_t(ZPF_TREE_EXPANDABLE);
constexpr uint8_t kExpanded = uint8_t(ZPF_TREE_EXPANDED);
static_assert(ZPF_TREE_SHOWN == ZpfmTreeInfo::kShown); // the public flag is the listing's

enum class Change {
  List,
  Expand,
  Collapse
};

// One pass over the folder as it will be listed: the top's entries, then
// below each folder that is shown expanded, or that holds a selected item,
// what is in it, depth first. A folder's entries come from the listing as it
// is, or are read again: below the folder expanded, and wherever the listing
// has none. cancel is asked before the walk, every kPoll entries in it and
// before its commit: entries taken from the listing as it is, and folders left
// collapsed, read nothing, so the provider never asks for them.
constexpr size_t kPoll = 4096;
class Walk {
public:
  Walk(zpf::TreeSource &source, const ZpfmTreeInfo *old) : source_(source), old_(old) {}
  Change change = Change::List;
  int64_t target = -1;                                                // an item listed now (Expand, Collapse)
  const std::vector<char> *markedBelow = nullptr;                     // per item listed now
  const std::unordered_map<std::string, int64_t> *relisted = nullptr; // what the target holds now, by key
  const Keep *keep = nullptr;                                         // List: the saved state's folders
  const std::unordered_set<int64_t> *heldIndices = nullptr; // List: the saved state's, by archive index
  int64_t (*cancel)(void *) = nullptr;
  void *cancelData = nullptr;
  bool cancelled() const { return cancel && cancel(cancelData); }
  // The result: entries in their new order, with their folder's new index,
  // depth and flags.
  std::vector<int64_t> ids, parent;
  std::vector<uint32_t> depth;
  std::vector<uint8_t> flags;

  // The item listed now that a re-read entry is, or -1.
  int64_t oldOf(int64_t id) const {
    if (id < source_.count())
      return id;
    if (!relisted)
      return -1;
    const auto at = relisted->find(source_.key(id));
    return at == relisted->end() ? -1 : at->second;
  }

  int64_t run(const Memory &memory) {
    if (cancelled())
      return ZPFM_ERR_ABORTED;
    const int64_t count = source_.count();
    // What each folder of the listing as it is holds, in its order.
    std::vector<int64_t> start(size_t(count) + 2, 0), children;
    if (old_) {
      for (int64_t i = 0; i < count; ++i)
        ++start[size_t(old_->Parent[size_t(i)] < 0 ? count : old_->Parent[size_t(i)]) + 1];
      for (size_t s = 1; s < start.size(); ++s)
        start[s] += start[s - 1];
      children.resize(size_t(count));
      std::vector<int64_t> fill(start.begin(), start.end() - 1);
      for (int64_t i = 0; i < count; ++i)
        children[size_t(fill[size_t(old_->Parent[size_t(i)] < 0 ? count : old_->Parent[size_t(i)])]++)] = i;
    }
    auto listed = [&](int64_t slot) {
      if (!old_) {
        std::vector<int64_t> all(size_t(slot == count ? count : 0));
        for (int64_t i = 0; i < int64_t(all.size()); ++i)
          all[size_t(i)] = i;
        return all;
      }
      return std::vector<int64_t>(children.begin() + start[size_t(slot)],
                                  children.begin() + start[size_t(slot) + 1]);
    };
    struct Frame {
      std::vector<int64_t> entries;
      size_t next;
      int64_t folder; // its new index; -1 the top
      uint32_t depth; // the entries'
      int64_t node;   // the folder's memory node, or -1
      bool all;       // the folder's Expand All
      bool shown;     // its entries are shown
      bool fresh;     // folders below are read again
      int64_t keep;   // the folder's node of keep, or -1
    };
    std::vector<Frame> stack;
    stack.push_back(Frame{listed(count), 0, -1, 0, 0, memory.nodes[0].value.all, true, false, keep ? 0 : -1});
    while (!stack.empty()) {
      Frame &frame = stack.back();
      if (frame.next == frame.entries.size()) {
        stack.pop_back();
        continue;
      }
      if (ids.size() % kPoll == kPoll - 1 && cancelled())
        return ZPFM_ERR_ABORTED;
      const int64_t id = frame.entries[frame.next++];
      const int64_t at = int64_t(ids.size());
      ids.push_back(id);
      parent.push_back(frame.folder);
      depth.push_back(frame.depth);
      uint8_t f = frame.shown ? kShown : 0;
      if (!source_.expandable(id)) {
        flags.push_back(f);
        continue;
      }
      f |= kExpandable;
      std::string name;
      if (frame.node >= 0 || frame.all || frame.keep >= 0)
        name = source_.name(id);
      const Effective effective = frame.node >= 0 || frame.all ? lookup(memory, frame.node, frame.all, name)
                                                               : Effective{-1, false, false};
      const int64_t keepNode = frame.keep >= 0 ? keep->child(frame.keep, name) : -1;
      bool held = keepNode >= 0;
      if (heldIndices && !held)
        held = heldIndices->count(source_.archiveIndex(id)) != 0;
      if (markedBelow && !held) {
        const int64_t old = oldOf(id);
        held = old >= 0 && (*markedBelow)[size_t(old)];
      }
      const bool open = frame.shown && effective.expanded;
      if (!open && !held) {
        flags.push_back(f);
        continue;
      }
      const bool isTarget = change == Change::Expand && id == target;
      const bool fresh = frame.fresh || isTarget;
      std::vector<int64_t> entries;
      int64_t r = ZPFM_OK;
      if (!fresh && id < count && old_ && (old_->Flags[size_t(id)] & kListed))
        entries = listed(id);
      else
        r = source_.list(id, entries);
      if (r != ZPFM_OK) {
        // A folder below that cannot be read is shown collapsed; the folder
        // expanded must be read, and a cancel or no memory ends the walk.
        if (isTarget || r == ZPFM_ERR_ABORTED || r == ZPFM_ERR_NO_MEM)
          return r;
        flags.push_back(f);
        continue;
      }
      f |= kListed;
      if (open)
        f |= kExpanded;
      flags.push_back(f);
      const uint32_t below = frame.depth + 1;
      stack.push_back(
          Frame{std::move(entries), 0, at, below, effective.node, effective.all, open, fresh, keepNode});
    }
    return ZPFM_OK;
  }

private:
  zpf::TreeSource &source_;
  const ZpfmTreeInfo *old_;
};

// Commits a walk: the provider's new listing, the tree, and the selection,
// focus and anchor moved with their items (to fallback, an item of the new
// listing, when theirs is gone or hidden), then sorts. A cancel asked for by
// then ends it before anything changes. On failure everything is put back.
int64_t commit(ZpfmFolder *folder, zpf::TreeSource &source, Walk &walk, const std::string &location,
               int64_t fallbackOld) {
  const int64_t count = source.count();
  const size_t n = walk.ids.size();
  std::vector<int64_t> newOf(size_t(count), -1);
  for (size_t k = 0; k < n; ++k) {
    const int64_t old = walk.oldOf(walk.ids[k]);
    if (old >= 0)
      newOf[size_t(old)] = int64_t(k);
  }
  auto info = std::make_unique<ZpfmTreeInfo>();
  info->Location = location;
  info->Parent = walk.parent;
  info->Depth = walk.depth;
  info->Flags = walk.flags;
  for (size_t k = 0; k < n; ++k)
    if (walk.parent[k] < 0)
      info->Top.push_back(int64_t(k));
  ZpfmSel *sel = folder->Sel;
  std::vector<char> marked(n, 0), os(n, 0);
  for (int64_t i = 0; i < count; ++i) {
    const int64_t to = newOf[size_t(i)];
    if (to < 0)
      continue;
    if (size_t(i) < sel->Marked.size())
      marked[size_t(to)] = sel->Marked[size_t(i)];
    if (size_t(i) < sel->Os.size())
      os[size_t(to)] = sel->Os[size_t(i)];
  }
  const int64_t fallback = fallbackOld >= 0 && fallbackOld < count ? newOf[size_t(fallbackOld)] : -1;
  auto moved = [&](int64_t item) {
    if (item < 0 || item >= count)
      return int64_t(-1);
    const int64_t to = newOf[size_t(item)];
    return to >= 0 && (walk.flags[size_t(to)] & kShown) ? to : fallback;
  };
  const int64_t focus = moved(sel->Focus);
  const int64_t anchor = sel->Anchor >= 0 ? moved(sel->Anchor) : -1;

  if (walk.cancelled())
    return ZPFM_ERR_ABORTED;
  int64_t r = source.commit(walk.ids);
  if (r != ZPFM_OK)
    return r;
  // Nothing below allocates until the sort, which puts all of it back when
  // it fails.
  std::unique_ptr<ZpfmTreeInfo> oldInfo = std::move(folder->Tree);
  folder->Tree = std::move(info);
  const bool oldFlat = folder->Flat;
  folder->Flat = true;
  sel->Marked.swap(marked);
  sel->Os.swap(os);
  const int64_t oldFocus = sel->Focus, oldAnchor = sel->Anchor;
  sel->Focus = focus;
  sel->Anchor = anchor >= 0 ? anchor : focus;
  const bool oldBanding = sel->Banding;
  sel->Banding = false;
  sel->recount();
  try {
    r = zpf_sort_reapply(folder);
  } catch (...) {
    r = zpf::abi_exception();
  }
  if (r != ZPFM_OK) {
    sel->Marked.swap(marked);
    sel->Os.swap(os);
    sel->Focus = oldFocus;
    sel->Anchor = oldAnchor;
    sel->Banding = oldBanding;
    sel->recount();
    folder->Flat = oldFlat;
    folder->Tree = std::move(oldInfo);
    source.retract();
    return r;
  }
  return ZPFM_OK;
}

// Whether something below each item listed now is marked.
std::vector<char> markedBelow(const ZpfmFolder *folder, int64_t count) {
  std::vector<char> below(size_t(count), 0);
  const auto &tree = *folder->Tree;
  const auto &marked = folder->Sel->Marked;
  for (int64_t i = count - 1; i >= 0; --i) {
    const int64_t p = tree.Parent[size_t(i)];
    if (p >= 0 && ((size_t(i) < marked.size() && marked[size_t(i)]) || below[size_t(i)]))
      below[size_t(p)] = 1;
  }
  return below;
}

// The names from the top down to item, item's own last.
std::vector<std::string> pathOf(const ZpfmFolder *folder, zpf::TreeSource &source, int64_t item) {
  std::vector<std::string> path;
  for (int64_t at = item; at >= 0; at = folder->Tree->Parent[size_t(at)])
    path.push_back(source.name(at));
  std::reverse(path.begin(), path.end());
  return path;
}

// Changes the memory of the folder path names: the nodes on the way are made
// with what they inherit, and a node left as it would inherit goes.
void remember(Memory &memory, const std::vector<std::string> &path, bool expand, int64_t how) {
  std::vector<std::pair<int64_t, bool>> steps; // a node, and what it inherits
  int64_t node = 0;
  bool all = memory.nodes[0].value.all;
  for (const auto &name : path) {
    node = memory.make(node, name, State{all, all});
    steps.push_back({node, all});
    all = memory.nodes[size_t(node)].value.all;
  }
  State &state = memory.nodes[size_t(node)].value;
  state.expanded = expand;
  if (how == ZPF_TREE_ALL) {
    state.all = expand;
    memory.clearBelow(node);
  }
  for (auto step = steps.rbegin(); step != steps.rend(); ++step) {
    const auto &held = memory.nodes[size_t(step->first)];
    if (!held.children.empty() || held.value.expanded != step->second || held.value.all != step->second)
      break;
    memory.erase(step->first);
  }
  memory.compact();
}

// The row an item is shown at, ".." aside; -1 when it is not shown.
int64_t rowOf(const ZpfmFolder *folder, int64_t item) {
  const auto &order = folder->Sort->Order;
  for (size_t p = 0; p < order.size(); ++p)
    if (int64_t(order[p]) == item)
      return int64_t(p);
  return -1;
}

int64_t itemCount(ZpfmFolder *folder, int64_t &n) {
  UInt32 n32 = 0;
  const HRESULT h = folder->Folder->GetNumberOfItems(&n32);
  if (h != S_OK)
    return zpf_map_hresult(h);
  n = int64_t(n32);
  return ZPFM_OK;
}

// A change to a folder listed as a tree: the memory changed first, put back
// when the walk or its commit fails.
int64_t change(ZpfTree *tree, ZpfmFolder *folder, int64_t item, Change kind, int64_t how,
               int64_t (*cancel)(void *), void *data);

} // namespace

struct ZpfTree {
  std::list<Location> locations; // the most recent first
  using Place = std::list<Location>::iterator;
  // The location's place, or the end: nothing changes.
  Place find(const std::string &path) {
    return std::find_if(locations.begin(), locations.end(),
                        [&](const Location &known) { return known.path == path; });
  }
  // A place of from (the tree's own list, or one made aside) is the most
  // recent, the oldest past kLocations forgotten. Nothing here fails.
  Memory &recent(std::list<Location> &from, Place place) noexcept {
    locations.splice(locations.begin(), from, place);
    while (locations.size() > kLocations)
      locations.pop_back();
    return locations.front().memory;
  }
};

struct ZpfWatchList {
  std::vector<std::string> paths;
};

namespace {
int64_t change(ZpfTree *tree, ZpfmFolder *folder, int64_t item, Change kind, int64_t how,
               int64_t (*cancel)(void *), void *data) {
  if (!tree || !folder || !folder->Sel || (how != ZPF_TREE_ONE && how != ZPF_TREE_ALL))
    return ZPFM_ERR_INVALID_ARG;
  if (!folder->Tree || !folder->Sort)
    return ZPFM_ERR_NOT_SUPPORTED;
  int64_t n = 0;
  int64_t r = itemCount(folder, n);
  if (r != ZPFM_OK)
    return r;
  const auto &info = *folder->Tree;
  if (item < 0 || item >= n || size_t(n) != info.Flags.size())
    return ZPFM_ERR_INVALID_ARG;
  const uint8_t flags = info.Flags[size_t(item)];
  if (!(flags & kShown) || !(flags & kExpandable))
    return ZPFM_ERR_NOT_SUPPORTED;
  // Collapsing a folder that is not expanded changes nothing, unless
  // everything below it is to be forgotten too.
  if (kind == Change::Collapse && how == ZPF_TREE_ONE && !(flags & kExpanded))
    return ZPFM_OK;
  std::unique_ptr<zpf::TreeSource> source;
  r = zpf::tree_source(folder, cancel, data, source);
  if (r != ZPFM_OK)
    return r;
  // The location's memory, read where it is; one the tree no longer has (64
  // locations listed since) gets its place made aside, as zpf_tree_list
  // makes it, and is the most recent only once the change is committed: a
  // change that is cancelled or fails leaves the tree as it was.
  std::list<Location> made;
  ZpfTree::Place place = tree->find(info.Location);
  const bool known = place != tree->locations.end();
  if (!known) {
    made.push_back(Location{info.Location, Memory{}});
    place = made.begin();
  }
  Memory &memory = place->memory;
  const auto path = pathOf(folder, *source, item);
  Memory before = memory;
  // The memory changes first; any failure, a thrown one too, puts it back.
  try {
    remember(memory, path, kind == Change::Expand, how);
    const auto below = markedBelow(folder, n);
    // What the folder expanded holds now: depth first, its items follow it,
    // down to the next item no deeper than it.
    std::unordered_map<std::string, int64_t> relisted;
    if (kind == Change::Expand)
      for (int64_t i = item + 1; i < n && info.Depth[size_t(i)] > info.Depth[size_t(item)]; ++i)
        relisted.emplace(source->key(i), i);
    Walk walk(*source, &info);
    walk.cancel = cancel;
    walk.cancelData = data;
    walk.change = kind;
    walk.target = item;
    walk.markedBelow = &below;
    walk.relisted = kind == Change::Expand ? &relisted : nullptr;
    r = walk.run(memory);
    if (r == ZPFM_OK)
      r = commit(folder, *source, walk, info.Location, item);
  } catch (...) {
    memory = std::move(before);
    throw;
  }
  if (r != ZPFM_OK)
    memory = std::move(before);
  else
    tree->recent(known ? tree->locations : made, place);
  return r;
}
} // namespace

extern "C" int64_t zpf_tree_abi_version(void) {
  return ZPF_TREE_ABI_VERSION;
}

extern "C" int64_t zpf_tree_new(ZpfTree **out) {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = new (std::nothrow) ZpfTree;
  return *out ? ZPFM_OK : ZPFM_ERR_NO_MEM;
}

extern "C" void zpf_tree_free(ZpfTree *tree) {
  delete tree;
}

extern "C" int64_t zpf_tree_list(ZpfTree *tree, const char *location, ZpfmFolder *folder,
                                 const ZpfDisplayState *state, int64_t (*cancel)(void *),
                                 void *cancel_data) try {
  ZpfCtxUse use(folder);
  if (!tree || !location || !folder || !folder->Sel)
    return ZPFM_ERR_INVALID_ARG;
  if (folder->Tree || folder->Flat || !folder->Sort)
    return ZPFM_ERR_NOT_SUPPORTED;
  std::unique_ptr<zpf::TreeSource> source;
  int64_t r = zpf::tree_source(folder, cancel, cancel_data, source);
  if (r != ZPFM_OK)
    return r;
  // The folders holding the hidden items a refresh keeps selected: by name,
  // and in an archive that names some items by upstream's placeholder, by
  // archive index (the archive unchanged gives the same indices).
  Keep keep;
  std::unordered_set<int64_t> held;
  if (state) {
    keepFolders(zpf::display_marked(state), folder->Provider != ZPFM_PROVIDER_FS, keep);
    source->holding(zpf::display_marked_indices(state), held);
  }
  // The location's memory as it is, read where it is; one the tree has none
  // for gets its place made aside, before the listing. A listing that is
  // cancelled or fails leaves the tree as it was (the location not
  // remembered, none made the most recent, the oldest not forgotten for it),
  // and nothing fails once the folder is listed.
  std::list<Location> made;
  ZpfTree::Place place = tree->find(location);
  const bool known = place != tree->locations.end();
  if (!known) {
    made.push_back(Location{location, Memory{}});
    place = made.begin();
  }
  Walk walk(*source, nullptr);
  walk.cancel = cancel;
  walk.cancelData = cancel_data;
  walk.keep = &keep;
  walk.heldIndices = held.empty() ? nullptr : &held;
  r = walk.run(place->memory);
  if (r != ZPFM_OK)
    return r;
  r = commit(folder, *source, walk, location, -1);
  if (r == ZPFM_OK)
    tree->recent(known ? tree->locations : made, place);
  return r;
} catch (...) {
  return zpf::abi_exception();
}

extern "C" int64_t zpf_tree_expand(ZpfTree *tree, ZpfmFolder *folder, int64_t item, int64_t how,
                                   int64_t (*cancel)(void *), void *cancel_data) try {
  ZpfCtxUse use(folder);
  return change(tree, folder, item, Change::Expand, how, cancel, cancel_data);
} catch (...) {
  return zpf::abi_exception();
}

extern "C" int64_t zpf_tree_collapse(ZpfTree *tree, ZpfmFolder *folder, int64_t item, int64_t how) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    return change(tree, folder, item, Change::Collapse, how, nullptr, nullptr);
  });
}

extern "C" int64_t zpf_tree_item(ZpfmFolder *folder, int64_t item, ZpfTreeItem *out) {
  ZpfCtxUse use(folder);
  if (!folder || !out || out->struct_size != int64_t(sizeof(*out)))
    return ZPFM_ERR_INVALID_ARG;
  if (!folder->Tree)
    return ZPFM_ERR_NOT_SUPPORTED;
  const auto &info = *folder->Tree;
  if (item < 0 || size_t(item) >= info.Flags.size())
    return ZPFM_ERR_INVALID_ARG;
  out->parent = info.Parent[size_t(item)];
  out->depth = info.Depth[size_t(item)];
  out->flags = info.Flags[size_t(item)] & (kExpandable | kExpanded | kShown);
  out->children = info.ChildStart.size() == info.Flags.size() + 2
                      ? info.ChildStart[size_t(item) + 1] - info.ChildStart[size_t(item)]
                      : 0;
  return ZPFM_OK;
}

extern "C" int64_t zpf_tree_child(ZpfmFolder *folder, int64_t item, int64_t index, int64_t *child) {
  ZpfCtxUse use(folder);
  if (!folder || !child || index < 0)
    return ZPFM_ERR_INVALID_ARG;
  if (!folder->Tree)
    return ZPFM_ERR_NOT_SUPPORTED;
  const auto &info = *folder->Tree;
  const size_t n = info.Flags.size();
  if (item < -1 || (item >= 0 && size_t(item) >= n) || info.ChildStart.size() != n + 2)
    return ZPFM_ERR_INVALID_ARG;
  const size_t slot = item < 0 ? n : size_t(item);
  const int64_t first = info.ChildStart[slot], end = info.ChildStart[slot + 1];
  if (index >= end - first)
    return ZPFM_ERR_INVALID_ARG;
  *child = info.Children[size_t(first + index)];
  return ZPFM_OK;
}

extern "C" int64_t zpf_tree_key(ZpfTree *tree, ZpfmFolder *folder, int64_t key, int64_t modifiers,
                                const ZpfListGeometry *g, int64_t *show_row, int64_t (*cancel)(void *),
                                void *cancel_data) try {
  ZpfCtxUse use(folder);
  if (!tree || !folder || !folder->Sel || !g || g->struct_size != int64_t(sizeof(*g)) || !show_row)
    return ZPFM_ERR_INVALID_ARG;
  if ((key != ZPF_KEY_LEFT && key != ZPF_KEY_RIGHT) || !folder->Tree)
    return zpf_display_key(folder, key, modifiers, g, show_row);
  *show_row = -1;
  const ZpfmSel *sel = folder->Sel;
  const int64_t dots = sel->Dots ? 1 : 0;
  const int64_t item = sel->Focus;
  const auto &info = *folder->Tree;
  if (sel->DotsFocused || item < 0 || size_t(item) >= info.Flags.size() || !folder->Sort)
    return ZPFM_OK;
  const bool right = (key == ZPF_KEY_RIGHT) != (g->rtl != 0);
  const uint8_t flags = info.Flags[size_t(item)];
  int64_t target = -1;
  if (right) {
    if ((flags & kExpandable) && !(flags & kExpanded)) {
      const int64_t r = zpf_tree_expand(tree, folder, item, ZPF_TREE_ONE, cancel, cancel_data);
      if (r == ZPFM_OK)
        *show_row = rowOf(folder, folder->Sel->Focus) + dots;
      return r;
    }
    if ((flags & kExpanded) && info.ChildStart.size() == info.Flags.size() + 2 &&
        info.ChildStart[size_t(item) + 1] > info.ChildStart[size_t(item)])
      target = info.Children[size_t(info.ChildStart[size_t(item)])];
  } else {
    if (flags & kExpanded) {
      const int64_t r = zpf_tree_collapse(tree, folder, item, ZPF_TREE_ONE);
      if (r == ZPFM_OK)
        *show_row = rowOf(folder, folder->Sel->Focus) + dots;
      return r;
    }
    target = info.Parent[size_t(item)];
  }
  if (target < 0)
    return ZPFM_OK;
  const int64_t r = zpf::display_move(folder, target, modifiers, g->alternative);
  if (r == ZPFM_OK)
    *show_row = rowOf(folder, target) + dots;
  return r;
} catch (...) {
  return zpf::abi_exception();
}

extern "C" int64_t zpf_tree_question(ZpfmFolder *folder, const char *symbol, int64_t *hidden) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (hidden)
      *hidden = 0;
    if (!folder || !folder->Sel || !symbol || !hidden)
      return ZPFM_ERR_INVALID_ARG;
    static const char *const removing[] = {"IDM_DELETE", "IDM_MOVE_TO", "IDM_EDIT_CUT", "ZPF_DROP_MOVE",
                                           "ZPF_ADD_DELETE_AFTER"};
    bool known = false;
    for (const char *one : removing)
      known = known || !std::strcmp(one, symbol);
    if (!known)
      return ZPFM_ERR_INVALID_ARG;
    if (!folder->Tree || folder->Sel->MarkedCount == 0)
      return ZPFM_OK;
    const std::vector<int64_t> *operated = nullptr;
    const int64_t r = zpf::tree_operated(folder, &operated);
    if (r != ZPFM_OK)
      return r;
    for (const int64_t item : *operated)
      if (!folder->Tree->shown(item))
        ++*hidden;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_tree_question_text(int64_t hidden, ZpfTextLookup lookup, void *user, char *out,
                                          int64_t capacity) {
  if (hidden < 1 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text = t(ZPF_TEXT("Selected items in collapsed folders: {0}"));
    const auto at = text.find("{0}");
    if (at != std::string::npos)
      text.replace(at, 3, std::to_string(hidden));
    text += "\n";
    text += t(ZPF_TEXT("Include them?"));
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_watch_subfolders(ZpfmFolder *folder, ZpfWatchList **out) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (out)
      *out = nullptr;
    if (!folder || !out || !folder->Folder)
      return ZPFM_ERR_INVALID_ARG;
    auto list = std::make_unique<ZpfWatchList>();
    if (folder->Provider == ZPFM_PROVIDER_FS && folder->Flat) {
      int64_t n = 0;
      int64_t r = itemCount(folder, n);
      if (r != ZPFM_OK)
        return r;
      std::vector<std::pair<size_t, std::string>> folders;
      std::string text;
      for (int64_t i = 0; i < n; ++i) {
        if (folder->Tree) {
          const uint8_t flags = folder->Tree->Flags[size_t(i)];
          if (!(flags & kShown) || !(flags & kExpanded))
            continue;
        } else {
          ZpfmProp prop{};
          r = zpf_item_prop(folder, i, ZPFM_ITEM_PROP_IS_FOLDER, &prop, text);
          if (r != ZPFM_OK)
            return r;
          if (prop.kind != ZPFM_KIND_BOOL || prop.v.i64 != ZPFM_TRUE)
            continue;
        }
        ZpfmProp name{};
        r = zpf_item_prop(folder, i, ZPFM_ITEM_PROP_NAME, &name, text);
        if (r != ZPFM_OK)
          return r;
        if (name.kind != ZPFM_KIND_STR || !name.v.str)
          return ZPFM_ERR_INTERNAL;
        const std::string path = name.v.str;
        folders.emplace_back(size_t(std::count(path.begin(), path.end(), '/')), path);
      }
      // By depth, then name by name, each by its bytes: a '/' ends a name, so
      // it sorts before any byte of one ("a/b", in a, before "a b/c").
      const auto key = [](char c) {
        return c == '/' ? 0 : int(static_cast<unsigned char>(c)) + 1;
      };
      std::sort(folders.begin(), folders.end(), [&](const auto &a, const auto &b) {
        if (a.first != b.first)
          return a.first < b.first;
        return std::lexicographical_compare(a.second.begin(), a.second.end(), b.second.begin(),
                                            b.second.end(), [&](char x, char y) { return key(x) < key(y); });
      });
      list->paths.reserve(folders.size());
      for (auto &one : folders)
        list->paths.push_back(std::move(one.second));
    }
    *out = list.release();
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_watch_count(const ZpfWatchList *list) {
  return list ? int64_t(list->paths.size()) : ZPFM_ERR_INVALID_ARG;
}

extern "C" int64_t zpf_watch_entry(const ZpfWatchList *list, int64_t index, const char **path) {
  if (path)
    *path = nullptr;
  if (!list || !path || index < 0 || size_t(index) >= list->paths.size())
    return ZPFM_ERR_INVALID_ARG;
  *path = list->paths[size_t(index)].c_str();
  return ZPFM_OK;
}

extern "C" void zpf_watch_free(ZpfWatchList *list) {
  delete list;
}

// ---------------------------------------------------------------------------
// For the selection and the sort (zpf_folder.h)
// ---------------------------------------------------------------------------

void zpf::tree_order(ZpfmFolder *folder, std::vector<UInt32> &order) {
  auto &info = *folder->Tree;
  const size_t n = info.Flags.size();
  // The shown items below each folder (the top's at n), in the sorted order.
  std::vector<int64_t> start(n + 2, 0), children;
  auto slot = [&](UInt32 item) {
    const int64_t p = info.Parent[item];
    return p < 0 ? n : size_t(p);
  };
  size_t shown = 0;
  for (const UInt32 item : order)
    if (info.Flags[item] & kShown) {
      ++start[slot(item) + 1];
      ++shown;
    }
  for (size_t s = 1; s < start.size(); ++s)
    start[s] += start[s - 1];
  children.resize(shown);
  std::vector<int64_t> fill(start.begin(), start.end() - 1);
  for (const UInt32 item : order)
    if (info.Flags[item] & kShown)
      children[size_t(fill[slot(item)]++)] = item;
  // Depth first from the top: each row, then the rows below it.
  std::vector<UInt32> rows;
  rows.reserve(shown);
  std::vector<std::pair<size_t, int64_t>> stack{{n, start[n]}};
  while (!stack.empty()) {
    auto &[folderSlot, next] = stack.back();
    if (next == start[folderSlot + 1]) {
      stack.pop_back();
      continue;
    }
    const int64_t item = children[size_t(next++)];
    rows.push_back(UInt32(item));
    if (start[size_t(item) + 1] > start[size_t(item)])
      stack.push_back({size_t(item), start[size_t(item)]});
  }
  info.ChildStart.swap(start);
  info.Children.swap(children);
  order.swap(rows);
}

int64_t zpf::tree_rows(const ZpfmFolder *folder, int64_t items) {
  return folder->Tree && folder->Sort ? int64_t(folder->Sort->Order.size()) : items;
}

int64_t zpf::tree_operated(ZpfmFolder *folder, const std::vector<int64_t> **out) {
  auto &info = *folder->Tree;
  const ZpfmSel *sel = folder->Sel;
  if (info.OperatedGeneration != sel->Generation) {
    try {
      const size_t n = std::min(info.Flags.size(), sel->Marked.size());
      std::vector<char> covered(n, 0);
      std::vector<int64_t> operated;
      // Depth first: a folder comes before what is in it.
      for (size_t i = 0; i < n; ++i) {
        const int64_t p = info.Parent[i];
        covered[i] = p >= 0 && size_t(p) < n && (sel->Marked[size_t(p)] || covered[size_t(p)]);
        if (sel->Marked[i] && !covered[i])
          operated.push_back(int64_t(i));
      }
      info.Operated.swap(operated);
      info.OperatedGeneration = sel->Generation;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  }
  *out = &info.Operated;
  return ZPFM_OK;
}
