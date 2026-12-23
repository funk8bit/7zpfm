// Archive mutations (zpfm_operation_mutation.h). A transaction reads
// each archive where it is and has the retained format's update write the
// changed archive once, into a private stage beside it, which the commit
// renames over the archive. Inside a nested archive a panel shows, as in
// upstream's temp file, a change replaces only that level's private copy; the
// copy is written into its parent when the level is left (updateParent),
// through the parent's original view. A change to a level no panel shows is
// written up through its parents at once.
#include "operation_parts.hpp"
#include "../os/ustring_text.hpp"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../os/system_result.hpp"
#include "exception_barrier.hpp"
#include "operation_end.hpp"
#include "writeback.hpp"
#include "../../abi/naming/zpfm_naming.h"
using namespace zpf_parts;
namespace {
constexpr int64_t mutationAll = ZPF_OPERATION_MUTATION_DELETE | ZPF_OPERATION_MUTATION_RENAME |
                                ZPF_OPERATION_MUTATION_WRITEBACK | ZPF_OPERATION_MUTATION_ADD;
bool mutationCallbacks(const ZpfmUpdateCallbacks *cb) {
  return !cb || (cb->struct_size == sizeof(*cb) && cb->read.struct_size == sizeof(cb->read));
}
// A member's path as one string (archiveJoinedPath): what a stage holds, and
// what members are compared by. Two members whose names differ only by a '/'
// and a '_' compare equal, and a change that would make one of them is
// refused, as upstream's extraction writes both at one path.
std::string mutationRaw(const std::string &name) {
  std::string raw;
  if (!zpf::archiveJoinedPath(name, raw) || raw.empty() || zpf::archiveBranch(name))
    throw ZPFM_ERR_INVALID_ARG;
  return raw;
}
CAgent *mutationAgent(ZpfmFolder *f) {
  CMyComPtr<IArchiveFolderInternal> internal;
  check(f->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
  CAgentFolder *agent = nullptr;
  if (internal)
    check(internal->GetAgentFolder(&agent));
  if (!agent || !agent->_agentSpec)
    throw ZPFM_ERR_NOT_SUPPORTED;
  return agent->_agentSpec;
}
// One of two or more items of one name: operations name items, not rows, so
// the change is refused, the item named (mutationRun says it).
struct DuplicateName {
  std::string name;
};
UInt32 mutationIndex(ZpfmFolder *f, const FolderNames &names, const std::string &name, bool regular = false) {
  const auto raw = mutationRaw(name);
  if (!f->Flat && name.find('/') != std::string::npos)
    throw ZPFM_ERR_INVALID_ARG;
  UInt32 index = 0;
  const auto found = names.find(name, index);
  if (found == ZPFM_ERR_DUPLICATE_NAME)
    throw DuplicateName{raw};
  readCheck(found);
  validateArchiveNames(f, {index});
  if (regular) {
    NWindows::NCOM::CPropVariant p;
    for (auto prop : {kpidIsDir, kpidSymLink, kpidHardLink}) {
      check(f->Folder->GetProperty(index, prop, &p));
      if ((p.vt == VT_BOOL && p.boolVal) || (p.vt == VT_BSTR && p.bstrVal && *p.bstrVal))
        throw ZPFM_ERR_NOT_SUPPORTED;
    }
  }
  return index;
}
UInt32 mutationIndex(ZpfmFolder *f, const std::string &name, bool regular = false) {
  return mutationIndex(f, FolderNames(f), name, regular);
}
// This process's own commits of top-level archives: the file each one replaced
// and the file it published. Work begun on an earlier file (an external
// editor's copy) follows them, as upstream finds its member again by path; a
// change by anything else breaks the chain. Guarded by archiveMutationMutex.
struct CommitLink {
  ZpfReadSourceIdentity::Stamp before, after;
};
std::map<std::string, std::vector<CommitLink>> &commitLineage() {
  static std::map<std::string, std::vector<CommitLink>> lineage;
  return lineage;
}
// The identity as it is now, when its archive changed only by this process's
// commits; null when it is unchanged, or changed by anything else. Out of
// memory examining it is thrown, never taken for either. Called with
// archiveMutationMutex held.
std::unique_ptr<ZpfOperationIdentity> lineageCurrent(const ZpfOperationIdentity &id) {
  const auto examined = [](int64_t now) {
    if (now == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    return now;
  };
  if (!examined(id.check()))
    return nullptr;
  if (id.parent) {
    // A nested level's private copy is written by this process alone
    // (zpf_operation_identity_current): the copy as it is now is the level,
    // while its parents are unchanged and it was not discarded.
    const auto level = nestedLevel(id);
    if (!level || level->discarded || examined(id.parent->check()))
      return nullptr;
    auto current = std::make_unique<ZpfOperationIdentity>(id);
    if (!current->source.capture(id.source.path))
      return nullptr;
    return current;
  }
  const auto at = id.source.entries.find(id.source.physical);
  const auto links = commitLineage().find(id.source.physical);
  if (at == id.source.entries.end() || links == commitLineage().end())
    return nullptr;
  auto stamp = at->second;
  bool followed = false;
  for (size_t step = 0; step < links->second.size(); ++step) {
    const auto next = std::find_if(links->second.begin(), links->second.end(),
                                   [&](const CommitLink &link) { return link.before.same(stamp); });
    if (next == links->second.end())
      break;
    stamp = next->after;
    followed = true;
  }
  if (!followed)
    return nullptr;
  auto current = std::make_unique<ZpfOperationIdentity>(id);
  if (!current->source.capture(id.source.path))
    return nullptr;
  const auto now = current->source.entries.find(current->source.physical);
  if (now == current->source.entries.end() || !now->second.same(stamp))
    return nullptr;
  return current;
}
// What the archive open in f can change, by the rules of upstream's
// CAgent::CanUpdate and kpidReadOnly, which ask its handler, and the checks a
// change on disk needs: the archive is not a link and its file can be
// written. A handler that writes archives with named items allows everything;
// a single-stream one gives its reason with what remains. parentWritable says
// whether a nested level's parent takes its copy back. Nothing is opened.
template <class ParentWritable>
int64_t archiveWriteState(ZpfmFolder *f, const ZpfOperationIdentity &id, int64_t &reason,
                          ParentWritable parentWritable) {
  auto agent = mutationAgent(f);
  const auto &arc = agent->GetArc();
  reason = 0;
  if (arc.FormatIndex < 0) {
    reason = ZPF_OPERATION_MUTATION_PARSER;
    return 0;
  }
  if (agent->IsThere_ReadOnlyArc()) {
    reason = ZPF_OPERATION_MUTATION_READ_ONLY;
    return 0;
  }
  // Upstream refuses these when it updates: "Updating for multivolume
  // archives is not implemented", "There is some data block after the end of
  // the archive" (Update.cpp).
  if (agent->_archiveLink.VolumePaths.Size() > 1) {
    reason = ZPF_OPERATION_MUTATION_VOLUMES;
    return 0;
  }
  if (agent->_archiveLink.Arcs.Size() == 1 && agent->_archiveLink.Arcs[0].ErrorInfo.ThereIsTail) {
    reason = ZPF_OPERATION_MUTATION_TAIL;
    return 0;
  }
  if (!agent->CanUpdate()) {
    reason = ZPF_OPERATION_MUTATION_UNADDRESSABLE;
    return 0;
  }
  // A path its handler lists reduced is not written back (zpf_agent_addressable).
  if (agent->_proxy2 && reducedTreePath(*agent->_proxy2)) {
    reason = ZPF_OPERATION_MUTATION_UNADDRESSABLE;
    return 0;
  }
  // A folder link on the way is followed, as upstream follows it: the change
  // is published to the file it resolved to (source.physical), and only while
  // every link and folder is as captured. An archive that is itself a link is
  // not replaced.
  ZpfArchiveIdentity regular;
  errno = 0;
  if (id.source.physical.empty() || !regular.capture(id.source.path)) {
    // Out of memory examining the file (ENOMEM, its converted name's
    // included) ends the request: it is never taken for a link.
    if (errno == ENOMEM)
      throw std::bad_alloc();
    reason = ZPF_OPERATION_MUTATION_LINK_SOURCE;
    return 0;
  }
  if (agent->Is_Attrib_ReadOnly() || !(regular.original.st_mode & 0222)) {
    reason = ZPF_OPERATION_MUTATION_FILE_READ_ONLY;
    return 0;
  }
  CMyComPtr<IOutArchive> out;
  check(agent->GetArchive()->QueryInterface(IID_IOutArchive, (void **)&out));
  if (!out) {
    reason = ZPF_OPERATION_MUTATION_READ_ONLY;
    return 0;
  }
  if (id.parent && !parentWritable()) {
    reason = ZPF_OPERATION_MUTATION_PARENT_READ_ONLY;
    return 0;
  }
  // A single-stream handler's one item can be written back, and renamed where
  // the handler stores its name; items cannot be added, deleted or made.
  const bool items = zpf_archive_can_update(f);
  reason = items ? 0 : ZPF_OPERATION_MUTATION_SINGLE_STREAM;
  return (items ? (mutationAll | ZPF_OPERATION_MUTATION_CREATE_FOLDER)
                : ZPF_OPERATION_MUTATION_WRITEBACK |
                      (zpf_archive_can_rename(f) ? ZPF_OPERATION_MUTATION_RENAME : 0)) |
         (zpf_archive_can_comment(f) ? ZPF_OPERATION_MUTATION_COMMENT : 0);
}
struct MutationSession {
  std::vector<const ZpfOperationIdentity *> identities;
  const ZpfmUpdateCallbacks *original;
  std::vector<ZpfReadSourceIdentity> inputGuards;
  bool published = false;
  int64_t outcome = ZPFM_OK; // result after a successful commit
  // Each archive the session changes, by key: its private stage beside the
  // archive, and there the updated archive (file) once a change is made.
  // Until then the archive itself is read and nothing is copied.
  struct Node {
    std::unique_ptr<FolderStage> storage;
    fs::path file;
    bool changed = false;
  };
  std::map<std::string, Node> nodes;
  // Data on its way into an archive, staged beside that archive.
  std::vector<std::unique_ptr<FolderStage>> inputs;
  std::vector<std::pair<const ZpfOperationIdentity *, fs::path>> roots;
  // A nested level whose copy this session writes into its parent.
  std::shared_ptr<NestedLevel> left;
  ZpfmUpdateCallbacks guard;
  ExtractPassword password;
  ZpfmUpdateCallbacks cb;
  explicit MutationSession(const ZpfmUpdateCallbacks *o)
      : original(o), guard{sizeof(guard), {sizeof(guard.read), this, progress, askPassword}, event},
        password{&guard, "", false}, cb(readPasswordCallbacks(password)) {}
  // Out of memory met by a guarded callback's check, which can only say stop:
  // the session ends with NO_MEM, never a cancel.
  bool outOfMemory = false;
  // OK while every identity and input is as captured; CHANGED when one is
  // not; NO_MEM when memory ran out examining one (ZpfReadSourceIdentity::check).
  // A status, not a throw: the catch handlers ask it too.
  int64_t examine() const noexcept {
    if (outOfMemory)
      return ZPFM_ERR_NO_MEM;
    for (auto id : identities)
      if (const int64_t now = id->check())
        return now;
    for (const auto &input : inputGuards)
      if (const int64_t now = input.check())
        return now;
    return ZPFM_OK;
  }
  void validate() const {
    if (const int64_t now = examine())
      throw now;
  }
  // A guarded callback's check, kept when it is out of memory.
  int64_t guardCheck() noexcept {
    const int64_t now = examine();
    outOfMemory = now == ZPFM_ERR_NO_MEM;
    return now;
  }
  // What a session that stopped at r returns: before the commit, out of
  // memory or a change met meanwhile is said rather than r.
  int64_t result(int64_t r) const noexcept {
    if (published || r == ZPFM_ERR_NO_MEM)
      return r;
    const int64_t now = examine();
    return now ? now : r;
  }
  static int64_t progress(void *p, int64_t a, int64_t b, int64_t c, int64_t d) {
    auto &s = *static_cast<MutationSession *>(p);
    if (s.guardCheck())
      return 1;
    auto r = s.original && s.original->read.progress
                 ? s.original->read.progress(s.original->read.user, a, b, c, d)
                 : 0;
    return s.guardCheck() ? 1 : r;
  }
  static int64_t askPassword(void *p, const char **out) {
    auto &s = *static_cast<MutationSession *>(p);
    if (const int64_t now = s.guardCheck())
      return now;
    auto r = s.original && s.original->read.password ? s.original->read.password(s.original->read.user, out)
                                                     : ZPFM_ERR_NOT_SUPPORTED;
    const int64_t now = s.guardCheck();
    return now ? now : r;
  }
  static int64_t event(void *p, int64_t k, const char *path, int64_t r) {
    auto &s = *static_cast<MutationSession *>(p);
    if (s.guardCheck())
      return 1;
    // Private archive commits are not publication. Only commit() emits these.
    if (k == ZPFM_UPDATE_COMMIT_BEGIN || k == ZPFM_UPDATE_COMMITTED)
      return 0;
    auto value = s.original && s.original->event ? s.original->event(s.original->read.user, k, path, r) : 0;
    return s.guardCheck() ? 1 : value;
  }
  void reopen(const ZpfOperationIdentity &id, Context &ctx, ZpfmFolder *&f) {
    // Password state belongs to this archive open, never to another endpoint.
    password.used = false;
    password.available = false;
    password.answered = false;
    password.declinedHere = false;
    password.initial.clear();
    // The reopen answers with the level's own password (zpf_identity_reopen);
    // a question asked while an archive is changed is upstream's update
    // question.
    zpf::PasswordQuestionScope kind(ZPF_PASSWORD_QUESTION_UPDATE);
    readCheck(zpfm_open(nullptr, &ctx.p));
    const int64_t r = zpf_operation_identity_reopen(&id, ctx.p, &cb.read, &f);
    validate();
    if (r)
      throw password.openResult(r);
    if (password.used)
      password.available = true;
  }
  int64_t probe(const ZpfOperationIdentity &id, int64_t &reason) {
    validate();
    Context ctx;
    ZpfmFolder *f = nullptr;
    reopen(id, ctx, f);
    // A nested level's parent must take the level's copy back, and still hold
    // its member.
    return archiveWriteState(f, id, reason, [&] {
      int64_t parentReason = 0;
      if (!(probe(*id.parent, parentReason) & ZPF_OPERATION_MUTATION_WRITEBACK))
        return false;
      Context parentCtx;
      ZpfmFolder *parent = nullptr;
      reopen(*id.parent, parentCtx, parent);
      mutationIndex(parent, id.member, true);
      return true;
    });
  }
  void require(const ZpfOperationIdentity &id, int64_t bit) {
    int64_t reason = 0;
    if (probe(id, reason) & bit)
      return;
    // Why, listed in upstream's words where it has them.
    std::string text(256, '\0');
    auto n = zpf_operation_mutation_reason_text(reason, zpf::user_lookup_call, nullptr, text.data(),
                                                static_cast<int64_t>(text.size()));
    if (n > static_cast<int64_t>(text.size())) {
      text.resize(static_cast<size_t>(n));
      n = zpf_operation_mutation_reason_text(reason, zpf::user_lookup_call, nullptr, text.data(), n);
    }
    if (n > 0) {
      text.resize(static_cast<size_t>(n - 1));
      State state{&cb.read, &cb};
      state.event(ZPFM_UPDATE_MESSAGE, text, ZPFM_ERR_NOT_SUPPORTED);
    }
    throw ZPFM_ERR_NOT_SUPPORTED;
  }
  std::string key(const ZpfOperationIdentity &id) const {
    if (!id.parent)
      return std::to_string(id.source.physical.size()) + ":" + id.source.physical;
    const auto address =
        mutationRaw(id.parent->directory.empty() ? id.member : id.parent->directory + "/" + id.member);
    return key(*id.parent) + "\n" + std::to_string(address.size()) + ":" + address;
  }
  // The archive as this session has it: the updated archive in its stage
  // once changed, else the archive itself.
  fs::path current(const ZpfOperationIdentity &id) const {
    const auto found = nodes.find(key(id));
    return found != nodes.end() && found->second.changed ? found->second.file : fs::path(id.source.physical);
  }
  // A stage beside the archive id names. One that cannot be made names the
  // archive's folder, or for a nested level, whose copy is private, the level.
  std::unique_ptr<FolderStage> stageBeside(const ZpfOperationIdentity &id) {
    try {
      return std::make_unique<FolderStage>(fs::path(id.source.physical).parent_path(), nullptr);
    } catch (int64_t reason) {
      State state{&cb.read, &cb};
      state.event(ZPFM_UPDATE_ERROR,
                  id.parent ? levelPath(id) : fs::path(id.source.path).parent_path().string(), reason);
      throw;
    }
  }
  Node &node(const ZpfOperationIdentity &id) {
    const auto k = key(id);
    auto found = nodes.find(k);
    if (found != nodes.end())
      return found->second;
    auto storage = stageBeside(id);
    const auto file = storage->stage.path / fs::path(id.source.physical).filename();
    return nodes.emplace(k, Node{std::move(storage), file, false}).first->second;
  }
  // A stage for data on its way into the archive id names, beside it.
  FolderStage &inputStage(const ZpfOperationIdentity &id) {
    inputs.push_back(stageBeside(id));
    return *inputs.back();
  }
  // The archive's size as the session has it; 0 when it cannot be told. Out
  // of memory telling it (ENOMEM, a converted name's included) is thrown:
  // never a size of 0 that skips the check for room.
  uint64_t archiveSize(const ZpfOperationIdentity &id) const {
    struct stat info{};
    if (zpf::os::stat(current(id).c_str(), &info)) {
      if (errno == ENOMEM)
        throw std::bad_alloc();
      return 0;
    }
    return static_cast<uint64_t>(info.st_size);
  }
  // Refused for want of space: the archive is named, nothing more is written.
  [[noreturn]] void noSpace(const ZpfOperationIdentity &id, const std::string &where = {}) {
    State state{&cb.read, &cb};
    state.event(ZPFM_UPDATE_ERROR, where.empty() ? levelPath(id) : where, ZPFM_ERR_NO_SPACE);
    throw ZPFM_ERR_NO_SPACE;
  }
  // Each open owns fresh indices; never reuse indices after an update/reopen.
  // The update reads the archive as the session has it and writes the result
  // once, into the archive's stage on its filesystem (zpf::commit_redirect).
  // A change that keeps every item makes an archive about as large: it is
  // refused before anything is written when that much is not free there, or
  // in the working folder (Options) that receives the temporary archive first.
  void apply(const ZpfOperationIdentity &id, const std::function<void(ZpfmFolder *, Update *)> &operation) {
    apply(id, false, operation);
  }
  void apply(const ZpfOperationIdentity &id, bool keepsEveryItem,
             const std::function<void(ZpfmFolder *, Update *)> &operation) {
    auto &n = node(id);
    const auto reading = current(id);
    if (keepsEveryItem) {
      const auto size = archiveSize(id);
      if (size > n.storage->stage.available())
        noSpace(id);
      NWorkDir::CInfo work;
      work.Load();
      FString name;
      const fs::path folder =
          fs::path(zpf::os::text(GetWorkDir(work, zpf::os::fstring(n.file), name))).parent_path();
      zpf::commit_failure().clear();
      if (!folder.empty() && folder != n.storage->stage.path && size > zpf::available_space(folder))
        noSpace(id, folder.string());
    }
    State state{&cb.read, &cb};
    Context ctx;
    ZpfmFolder *f = nullptr;
    ZpfOperationIdentity local = id;
    local.parent.reset();
    local.cache.reset();
    local.member.clear();
    if (!local.source.capture(reading.string()))
      throw ZPFM_ERR_CHANGED;
    reopen(local, ctx, f);
    // Items added are encrypted with the password the archive was opened with
    // here, or else the one its level keeps, as upstream's update callback
    // gives the folder link's (CryptoGetTextPassword2).
    std::string kept;
    if (password.used) {
      state.password = password.initial;
      state.hasPassword = true;
    } else if (id.password && id.password->get(kept)) {
      state.password.swap(kept);
      state.hasPassword = true;
    }
    CMyComPtr2_Create<IFolderArchiveUpdateCallback, Update> update;
    update->state = &state;
    const zpf::CommitRedirect redirect{reading.string(), n.file.string()};
    struct Redirected {
      const zpf::CommitRedirect *previous = zpf::commit_redirect();
      ~Redirected() { zpf::commit_redirect() = previous; }
    } redirected;
    zpf::commit_redirect() = &redirect;
    zpf::commit_failure().clear();
    zpf::commit_temporary().clear();
    try {
      operation(f, update.ClsPtr());
    } catch (int64_t thrown) {
      // An exception a callback kept (State::caught) is the reason. A
      // temporary archive that could not be made, written or put in place is
      // named: the user's archive, for one in the stage.
      state.rethrow();
      if (const auto reason = reportCommit(state, thrown, n.storage->stage.path, levelPath(id)))
        throw reason;
      throw;
    }
    state.rethrow();
    check(state.error);
    validate();
    n.changed = true;
  }
  void write(const ZpfOperationIdentity &id, const std::string &name, const fs::path &file) {
    apply(id, [&](ZpfmFolder *f, Update *update) {
      const auto index = mutationIndex(f, name, true);
      CMyComPtr<IFolderOperations> op;
      check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
      check(op->CopyFromFile(index, wide(file.string()), update));
    });
  }
  // The changed archive replaces its source at commit: the outer file, or the
  // private copy of a nested level a panel holds. A level nobody holds is
  // written into its parent now, and so on up.
  void propagate(const ZpfOperationIdentity &id) {
    const auto level = nestedLevel(id);
    if (level && level->discarded)
      throw ZPFM_ERR_CHANGED;
    if (level && !level->holders) {
      write(*id.parent, id.member, current(id));
      propagate(*id.parent);
      return;
    }
    for (const auto &root : roots)
      if (root.first->source.physical == id.source.physical)
        return;
    roots.emplace_back(&id, current(id));
  }
  // Upstream's update on leaving a nested level: the copy becomes the member.
  void updateParent(const ZpfOperationIdentity &id) {
    left = nestedLevel(id);
    write(*id.parent, id.member, current(id));
    propagate(*id.parent);
  }
  // The alternate streams that deleting these items would delete too: the
  // tree proxy lists an item's streams apart, and a copy leaves them out
  // (docs/limitations.md).
  std::vector<std::string> streamsOf(const ZpfOperationIdentity &id, const char *const *names,
                                     int64_t count) {
    Context ctx;
    ZpfmFolder *f = nullptr;
    ZpfOperationIdentity local = id;
    local.parent.reset();
    local.cache.reset();
    local.member.clear();
    if (!local.source.capture(current(id).string()))
      throw ZPFM_ERR_CHANGED;
    reopen(local, ctx, f);
    std::vector<std::string> streams;
    CMyComPtr<IArchiveFolderInternal> internal;
    check(f->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
    CAgentFolder *agent = nullptr;
    if (internal)
      check(internal->GetAgentFolder(&agent));
    if (!agent || !agent->_proxy2 || !agent->_agentSpec)
      return streams;
    const FolderNames folderNames(f);
    std::vector<UInt32> indices;
    for (int64_t i = 0; i < count; ++i)
      indices.push_back(mutationIndex(f, folderNames, names[i]));
    CUIntVector all, copied;
    agent->GetRealIndices(indices.data(), indices.size(), true, true, all);
    agent->GetRealIndices(indices.data(), indices.size(), false, true, copied);
    std::set<UInt32> kept;
    for (unsigned i = 0; i < copied.Size(); ++i)
      kept.insert(copied[i]);
    auto *archive = agent->_agentSpec->GetArchive();
    for (unsigned i = 0; i < all.Size(); ++i) {
      if (kept.count(all[i]))
        continue;
      NWindows::NCOM::CPropVariant path;
      check(archive->GetProperty(all[i], kpidPath, &path));
      streams.push_back(path.vt == VT_BSTR ? utf8(path.bstrVal) : std::string());
    }
    return streams;
  }
  // contents: with what is in each folder of a flat listing, whose folder row
  // is otherwise the folder's own entry alone, as upstream deletes it.
  void remove(const ZpfOperationIdentity &id, const char *const *names, int64_t count, bool contents) {
    apply(id, [&](ZpfmFolder *f, Update *update) {
      std::vector<UInt32> indices;
      std::set<std::string> explicitNames;
      const FolderNames folderNames(f);
      std::unique_ptr<FlatContents> flat;
      if (f->Flat && contents)
        flat = std::make_unique<FlatContents>(f);
      for (int64_t i = 0; i < count; ++i) {
        if (!names[i] || !explicitNames.insert(names[i]).second)
          throw ZPFM_ERR_INVALID_ARG;
        const auto index = mutationIndex(f, folderNames, names[i]);
        indices.push_back(index);
        ZpfmProp directory{};
        readCheck(zpfm_folder_get_item_prop(f, index, ZPFM_ITEM_PROP_IS_FOLDER, &directory, nullptr, 0));
        // What is in it, by index (FlatContents). The row's own check above
        // took them all in.
        if (flat && directory.kind == ZPFM_KIND_BOOL && directory.v.i64)
          flat->below(index, indices);
      }
      std::sort(indices.begin(), indices.end());
      indices.erase(std::unique(indices.begin(), indices.end()), indices.end());
      CMyComPtr<IFolderOperations> op;
      check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
      check(op->Delete(indices.data(), indices.size(), update));
    });
    propagate(id);
  }
  void add(const ZpfOperationIdentity &id, const fs::path &input, const std::vector<std::string> &names,
           bool replace) {
    // Each name is joined to the stage and scanned from it: names below it,
    // never a path step (a ".." would name the folder the archive is in).
    for (auto &name : names)
      zpf::published_name(name);
    // Collision checks use a Flat view to see leaf conflicts in merged directories.
    apply(id, !replace, [&](ZpfmFolder *f, Update *update) {
      CMyComPtr<IFolderSetFlatMode> flat;
      check(f->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat));
      check(flat->SetFlatMode(1));
      check(f->Folder->LoadItems());
      f->Flat = true;
      UInt32 n = 0;
      check(f->Folder->GetNumberOfItems(&n));
      // The archive decides how many items it lists: the names are sorted
      // once and each item looked up in them, never compared with every name.
      std::vector<std::string_view> sorted(names.begin(), names.end());
      std::sort(sorted.begin(), sorted.end());
      const auto selected = [&](std::string_view name) {
        return std::binary_search(sorted.begin(), sorted.end(), name);
      };
      State state{&cb.read, &cb};
      std::string text;
      for (UInt32 i = 0; i < n; ++i) {
        // ponytail: a poll checks every identity on disk, so one is made each
        // 4096 items, which take no file access themselves.
        if ((i & 4095) == 4095)
          check(state.poll());
        ZpfmProp p{};
        readCheck(zpf_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &p, text));
        if (p.kind != ZPFM_KIND_STR)
          continue;
        const auto existing = mutationRaw(p.v.str);
        readCheck(zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0));
        bool dir = p.kind == ZPFM_KIND_BOOL && p.v.i64;
        // A selected name below an item that is no folder: the names that
        // start with the item and '/' are together in the order, from here.
        if (!dir) {
          const auto below = existing + "/";
          const auto at = std::lower_bound(sorted.begin(), sorted.end(), std::string_view(below));
          if (at != sorted.end() && at->compare(0, below.size(), below) == 0)
            throw ZPFM_ERR_EXISTS;
        }
        if (replace)
          continue;
        // The item is a selected name, or lies below one.
        if (selected(existing))
          throw ZPFM_ERR_EXISTS;
        for (auto slash = existing.find('/'); slash != std::string::npos;
             slash = existing.find('/', slash + 1))
          if (selected(std::string_view(existing).substr(0, slash)))
            throw ZPFM_ERR_EXISTS;
      }
      check(flat->SetFlatMode(0));
      check(f->Folder->LoadItems());
      f->Flat = false;
      std::set<std::string> roots;
      for (auto &name : names)
        roots.insert(*fs::path(name).begin());
      std::vector<UString> wideNames;
      for (auto &name : roots)
        wideNames.push_back(wide(name));
      std::vector<const wchar_t *> ptrs;
      for (auto &name : wideNames)
        ptrs.push_back(name.Ptr());
      NWindows::NCOM::CPropVariant type;
      check(f->Folder->GetFolderProperty(kpidType, &type));
      const bool links =
          type.vt == VT_BSTR && (utf8(type.bstrVal) == "7-Zip.7z" || utf8(type.bstrVal) == "7-Zip.zip");
      for (auto &name : names)
        validateTree(input / name, &state, links);
      // A staged item that has gone, or cannot be examined, stops the copy
      // with its reason; one that is no file, folder or stored link is not
      // supported.
      ZpfArchiveScan scan{[&](const std::string &path) {
                            check(state.poll());
                            std::error_code unexamined;
                            const auto status = zpf::os::symlink_status(path, unexamined);
                            zpf::os::ends_on_out_of_memory(unexamined);
                            if (unexamined)
                              throw zpf::read_result(unexamined.value());
                            if (!zpf::os::is_regular_file(status) && !zpf::os::is_directory(status) &&
                                !(links && zpf::os::is_symlink(status)))
                              throw ZPFM_ERR_NOT_SUPPORTED;
                            return true;
                          },
                          [] { throw ZPFM_ERR_NOT_SUPPORTED; }};
      ZpfArchiveScanScope scanScope(&scan);
      CMyComPtr<IFolderOperations> op;
      check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
      check(scan.result(op->CopyFrom(0, wide(input.string() + "/"), ptrs.data(), ptrs.size(), update)));
    });
    propagate(id);
  }
  void commit() {
    if (roots.empty())
      return;
    State state{&cb.read, &cb};
    // As upstream's update names an archive it cannot put in place.
    const auto cannotMove = [&](int error, const ZpfOperationIdentity &id) {
      const auto reason = zpf::write_result(error);
      // After an archive of this commit is in place the caller is told
      // directly (afterCommit).
      State direct = afterCommit();
      (published ? direct : state)
          .message(zpf::user_text()(ZPF_TEXT("cannot move the file")) + " : " + zpf::user_error(error) +
                       " : " + levelPath(id),
                   reason);
      return reason;
    };
    // Each updated archive, in its stage beside its target, is made ready
    // before any is put in place: it keeps the original archive's quarantine
    // value and mode, and is on disk.
    for (const auto &root : roots) {
      const auto target = fs::path(root.first->source.physical);
      ZpfArchiveIdentity originalFile;
      if (!originalFile.capture(target.string()))
        throw originalFile.captureFailure();
      const int made = zpf::os::open(root.second.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
      if (made < 0)
        throw cannotMove(errno, *root.first);
      ExtractFd fd(made);
      std::string quarantine;
      if (!zpf::quarantine_read_path(target.c_str(), quarantine)) {
        const int error = errno;
        state.message(zpf::quarantine_failure_text(error, levelPath(*root.first)), zpf::read_result(error));
        throw zpf::read_result(error);
      }
      if (!zpf::quarantine_write_fd(fd.fd, quarantine) ||
          ::fchmod(fd.fd, originalFile.original.st_mode & 0777) || ::fsync(fd.fd))
        throw cannotMove(errno, *root.first);
      if (original && original->event) {
        auto r =
            original->event(original->read.user, ZPFM_UPDATE_COMMIT_BEGIN, levelPath(*root.first).c_str(), 0);
        validate();
        if (r)
          throw ZPFM_ERR_ABORTED;
      }
    }
    check(state.poll());
    validate();
    // What follows each rename is made before the first: the lineage slot,
    // the level and the path the caller is told, so nothing after a rename
    // can throw and every archive put in place is said.
    struct Prepared {
      std::vector<CommitLink> *lineage = nullptr;
      std::shared_ptr<NestedLevel> level;
      std::string shown;
    };
    std::vector<Prepared> prepared(roots.size());
    for (size_t i = 0; i < roots.size(); ++i) {
      const auto &id = *roots[i].first;
      if (!id.parent) {
        auto &links = commitLineage()[id.source.physical];
        // Grown by half again when full, not by one: each commit's prepare
        // does not allocate again.
        if (links.size() == links.capacity())
          links.reserve(links.size() + links.size() / 2 + 1);
        prepared[i].lineage = &links;
      }
      prepared[i].level = nestedLevel(id);
      prepared[i].shown = levelPath(id);
    }
    // The archive is in place: the status and the item are cleared, as
    // upstream's MoveArc_Finish clears them. Past the commit, nothing cancels.
    const auto said = [&](size_t count) noexcept {
      if (!count || !original || !original->event)
        return;
      original->event(original->read.user, ZPFM_UPDATE_ITEM, "", ZPFM_STEP_BLANK);
      for (size_t i = 0; i < count; ++i)
        original->event(original->read.user, ZPFM_UPDATE_COMMITTED, prepared[i].shown.c_str(), 0);
    };
    // No callbacks after the last validation until every prepared commit, but
    // for a rename that fails, which is reported, after the archives already in
    // place, and ends the commit. A destination is ordered before source
    // deletion; failed later renames retain that source archive. Same-root
    // mutations have exactly one rename. Out of memory reading an archive put
    // in place (ENOMEM, a converted name's included) leaves its lineage
    // unrecorded: once every archive is in place and said, the change ends
    // with NO_MEM, so nothing after it (a move's source deletion) goes on.
    bool unread = false;
    for (size_t i = 0; i < roots.size(); ++i) {
      const auto &target = roots[i].first->source.physical;
      const auto before = roots[i].first->source.entries.find(target);
      if (zpf::os::rename(roots[i].second.c_str(), target.c_str())) {
        const int error = errno;
        said(i);
        throw cannotMove(error, *roots[i].first);
      }
      published = true;
      ZpfReadSourceIdentity::Stamp after;
      if (prepared[i].lineage && before != roots[i].first->source.entries.end()) {
        if (!after.read(target))
          unread = unread || errno == ENOMEM;
        else if (!after.absent)
          prepared[i].lineage->push_back({before->second, after});
      }
      if (prepared[i].level)
        prepared[i].level->modified = true;
    }
    if (left)
      left->modified = false;
    said(roots.size());
    if (unread)
      throw ZPFM_ERR_NO_MEM;
  }
  // What reports to the caller directly. Once an archive is in place the
  // session's identities no longer match, so the guarded callbacks pass
  // nothing on: what fails after that is told through this.
  State afterCommit() const { return State{original ? &original->read : nullptr, original}; }
  // Once the session is done its stages are removed. One that cannot be is
  // listed with the reason and fails the change (removeStage); returns the
  // first such reason. Reported to the caller directly, as above.
  int64_t finish() {
    State state = afterCommit();
    for (auto &node : nodes)
      removeStage(node.second.storage->stage, state);
    for (auto &input : inputs)
      removeStage(input->stage, state);
    return state.failures.empty() ? ZPFM_OK : state.failures.front().result;
  }
  // After a failure too: a stage left behind may hold the changed archive.
  void finishAfterFailure() noexcept {
    try {
      finish();
    } catch (...) {
    }
  }
};
// A function-try-block: the session is made before its own try.
template <class F>
int64_t mutationSessionRun(const ZpfOperationIdentity *id, const ZpfmUpdateCallbacks *cb, F action) try {
  if (!id || !mutationCallbacks(cb))
    return ZPFM_ERR_INVALID_ARG;
  std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
  MutationSession session(cb);
  try {
    session.identities.push_back(id);
    session.validate();
    action(session);
    session.commit();
    if (const auto removal = session.finish())
      return removal;
    return session.outcome;
  } catch (int64_t r) {
    session.finishAfterFailure();
    return session.result(r);
  } catch (const DuplicateName &d) {
    session.finishAfterFailure();
    if (const int64_t now = session.result(ZPFM_ERR_DUPLICATE_NAME); now != ZPFM_ERR_DUPLICATE_NAME)
      return now;
    MutationSession::event(&session, ZPFM_UPDATE_ERROR, d.name.c_str(), ZPFM_ERR_DUPLICATE_NAME);
    return ZPFM_ERR_DUPLICATE_NAME;
  } catch (const std::bad_alloc &) {
    session.finishAfterFailure();
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    session.finishAfterFailure();
    return zpf::system_result(e.code(), ZPFM_ERR_WRITE);
  } catch (...) {
    const int64_t r = zpf::abi_exception();
    session.finishAfterFailure();
    return r;
  }
} catch (...) {
  return zpf::abi_exception();
}
// The change as an operation: one that stopped at a failure closes with it
// (operation_end.hpp).
template <class F>
int64_t mutationRun(const ZpfOperationIdentity *id, const ZpfmUpdateCallbacks *cb, F action) {
  const zpf::OperationEnd end(cb);
  return end(mutationSessionRun(id, cb, action));
}
} // namespace
extern "C" int64_t zpf_operation_mutation_abi_version(void) {
  return ZPF_OPERATION_MUTATION_ABI_VERSION;
}
extern "C" int64_t zpf_operation_mutation_probe(const ZpfOperationIdentity *id, const ZpfmReadCallbacks *cb,
                                                int64_t *caps, int64_t *reason) {
  if (caps)
    *caps = 0;
  if (reason)
    *reason = 0;
  if (!id || !caps || !reason || (cb && cb->struct_size != sizeof(*cb)))
    return ZPFM_ERR_INVALID_ARG;
  ZpfmUpdateCallbacks update{
      sizeof(update), cb ? *cb : ZpfmReadCallbacks{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr},
      nullptr};
  return mutationRun(id, &update, [&](MutationSession &s) { *caps = s.probe(*id, *reason); });
}
extern "C" int64_t zpf_archive_write_state(ZpfmFolder *folder, int64_t *caps, int64_t *reason) {
  return zpf::entry([&]() -> int64_t {
    ZpfCtxUse use(folder);
    if (caps)
      *caps = 0;
    if (reason)
      *reason = 0;
    if (!folder || !caps || !reason)
      return ZPFM_ERR_INVALID_ARG;
    if (!folder->OpenIdentity ||
        (folder->Provider != ZPFM_PROVIDER_ARCHIVE_ROOT && folder->Provider != ZPFM_PROVIDER_ARCHIVE_INSIDE))
      return ZPFM_ERR_NOT_SUPPORTED;
    const auto &id = *folder->OpenIdentity;
    if (const int64_t now = id.check())
      return now;
    *caps = archiveWriteState(folder, id, *reason, [&] { return id.parentWritable; });
    return ZPFM_OK;
  });
}
namespace {
// EXISTS when the raw relative path is taken in f's folder at any depth (the
// providers' CreateFolder checks subfolders only, and Rename nothing): an item
// of that name, an item below it, or a file where one of its folders would
// be. The item renamed (raw self) and what is below it move with it, so they
// are not in the way. f's view mode is kept.
void refuseTaken(ZpfmFolder *f, const std::string &path, const std::string &self = std::string()) {
  CMyComPtr<IFolderSetFlatMode> flat;
  check(f->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat));
  if (!flat)
    throw ZPFM_ERR_NOT_SUPPORTED;
  const bool was = f->Flat;
  check(flat->SetFlatMode(1));
  check(f->Folder->LoadItems());
  f->Flat = true;
  UInt32 count = 0;
  check(f->Folder->GetNumberOfItems(&count));
  std::string text;
  for (UInt32 i = 0; i < count; ++i) {
    ZpfmProp p{};
    readCheck(zpf_item_prop(f, i, ZPFM_ITEM_PROP_NAME, &p, text));
    if (p.kind != ZPFM_KIND_STR)
      throw ZPFM_ERR_NOT_SUPPORTED;
    const auto existing = mutationRaw(p.v.str);
    if (!self.empty() && (existing == self || existing.compare(0, self.size() + 1, self + "/") == 0))
      continue;
    readCheck(zpfm_folder_get_item_prop(f, i, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0));
    const bool dir = p.kind == ZPFM_KIND_BOOL && p.v.i64;
    if (existing == path || existing.compare(0, path.size() + 1, path + "/") == 0 ||
        (!dir && path.compare(0, existing.size() + 1, existing + "/") == 0))
      throw ZPFM_ERR_EXISTS;
  }
  check(flat->SetFlatMode(was ? 1 : 0));
  check(f->Folder->LoadItems());
  f->Flat = was;
}
} // namespace
extern "C" int64_t zpf_operation_mutation_delete(const ZpfOperationIdentity *id, const char *const *names,
                                                 int64_t count, const ZpfmUpdateCallbacks *cb) {
  if (!names || count <= 0 || count > UINT32_MAX)
    return ZPFM_ERR_INVALID_ARG;
  return mutationRun(id, cb, [&](MutationSession &s) {
    s.require(*id, ZPF_OPERATION_MUTATION_DELETE);
    // A Tree view folder is deleted with what is in it, as it shows it.
    s.remove(*id, names, count, !id->flat || id->tree);
  });
}
extern "C" int64_t zpf_operation_mutation_create_folder(const ZpfOperationIdentity *id, const char *name,
                                                        const ZpfmUpdateCallbacks *cb) {
  return zpf::entry([&]() -> int64_t {
    // A relative path of member names (zpf_name_check): no empty, "." or ".."
    // component, no '\\', ':' or control character, valid UTF-8.
    if (!name)
      return ZPFM_ERR_INVALID_ARG;
    // A check that failed (out of memory) is its own result, not a bad name.
    if (const auto bad = zpf_name_check(name, (int64_t)std::strlen(name), ZPF_NAME_PATH | ZPF_NAME_ARCHIVE))
      return bad < 0 ? bad : ZPFM_ERR_INVALID_ARG;
    const std::string path = name;
    return mutationRun(id, cb, [&](MutationSession &s) {
      s.require(*id, ZPF_OPERATION_MUTATION_CREATE_FOLDER);
      s.apply(*id, true, [&](ZpfmFolder *f, Update *update) {
        refuseTaken(f, path);
        // The folder is made in the folder the view shows, as an ordinary view.
        CMyComPtr<IFolderSetFlatMode> flat;
        check(f->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat));
        if (!flat)
          throw ZPFM_ERR_NOT_SUPPORTED;
        check(flat->SetFlatMode(0));
        check(f->Folder->LoadItems());
        f->Flat = false;
        CMyComPtr<IFolderOperations> op;
        check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
        if (!op)
          throw ZPFM_ERR_NOT_SUPPORTED;
        check(op->CreateFolder(wide(path), update));
      });
      s.propagate(*id);
    });
  });
}
extern "C" int64_t zpf_operation_comment_get(const ZpfOperationIdentity *id, const char *name, char *buffer,
                                             int64_t capacity, const ZpfmReadCallbacks *cb) {
  if (!name || capacity < 0 || (!buffer && capacity) || (cb && cb->struct_size != sizeof(*cb)))
    return ZPFM_ERR_INVALID_ARG;
  ZpfmUpdateCallbacks update{
      sizeof(update), cb ? *cb : ZpfmReadCallbacks{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr},
      nullptr};
  int64_t length = 0;
  auto r = mutationRun(id, &update, [&](MutationSession &s) {
    Context ctx;
    ZpfmFolder *f = nullptr;
    s.reopen(*id, ctx, f);
    if (!zpf_archive_can_comment(f))
      throw ZPFM_ERR_NOT_SUPPORTED;
    length = zpf_archive_get_comment(f, mutationIndex(f, name), buffer, capacity);
    if (length < 0)
      throw length;
    s.validate();
  });
  return r ? r : length;
}
extern "C" int64_t zpf_operation_mutation_comment(const ZpfOperationIdentity *id, const char *name,
                                                  const char *comment, const ZpfmUpdateCallbacks *cb) {
  if (!name || !comment || zpf_operation_comment_check(comment, int64_t(std::strlen(comment))) != ZPFM_OK)
    return ZPFM_ERR_INVALID_ARG;
  return mutationRun(id, cb, [&](MutationSession &s) {
    s.require(*id, ZPF_OPERATION_MUTATION_COMMENT);
    s.apply(*id, true, [&](ZpfmFolder *f, Update *update) {
      const auto index = mutationIndex(f, name);
      CMyComPtr<IFolderOperations> op;
      check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
      NWindows::NCOM::CPropVariant value;
      value = wide(comment);
      check(op->SetProperty(index, kpidComment, &value, update));
    });
    s.propagate(*id);
  });
}
extern "C" int64_t zpf_operation_mutation_rename(const ZpfOperationIdentity *id, const char *name,
                                                 const char *newName, const ZpfmUpdateCallbacks *cb) {
  return zpf::entry([&]() -> int64_t {
    // A relative path of member names (zpf_name_check), as upstream's
    // CAgent::RenameItem takes the folder's prefix and the new name: a name
    // with folders moves the item into them. No empty, "." or ".." component,
    // no '\\', ':' or control character, valid UTF-8.
    if (!name || !newName)
      return ZPFM_ERR_INVALID_ARG;
    // As Create Folder: a check that failed is its own result.
    if (const auto bad =
            zpf_name_check(newName, (int64_t)std::strlen(newName), ZPF_NAME_PATH | ZPF_NAME_ARCHIVE))
      return bad < 0 ? bad : ZPFM_ERR_INVALID_ARG;
    const std::string leaf = newName;
    // The unchanged name changes nothing, as upstream's rename to itself: as
    // stored, or as shown (both frontends propose the shown name, where half
    // of a surrogate pair is U+FFFD).
    if (id && ((fs::path(name).parent_path() / zpf::archiveComponent(leaf)).string() == name ||
               zpf::archiveShown(fs::path(name).filename().string()) == leaf))
      return zpf_operation_identity_check(id);
    return mutationRun(id, cb, [&](MutationSession &s) {
      const auto value = wide(leaf);
      s.require(*id, ZPF_OPERATION_MUTATION_RENAME);
      s.apply(*id, true, [&](ZpfmFolder *f, Update *update) {
        // Never two items of one name (DIVERGENCES.md), at any depth.
        const auto self = mutationRaw(name);
        const auto folder = fs::path(self).parent_path().string();
        refuseTaken(f, folder.empty() ? leaf : folder + "/" + leaf, self);
        const auto index = mutationIndex(f, name);
        CMyComPtr<IFolderOperations> op;
        check(f->Folder.QueryInterface(IID_IFolderOperations, &op));
        check(op->Rename(index, value, update));
      });
      s.propagate(*id);
    });
  });
}
extern "C" int64_t zpf_operation_mutation_writeback(const ZpfOperationIdentity *id, const char *name,
                                                    const char *file, const ZpfmUpdateCallbacks *cb) {
  return zpf::mutation_writeback(id, name, file, 0, 0, cb);
}
int64_t zpf::mutation_writeback(const ZpfOperationIdentity *id, const char *name, const char *file,
                                mode_t added, mode_t removed, const ZpfmUpdateCallbacks *cb) try {
  if (!name || !file || !fs::path(file).is_absolute() || ((added | removed) & ~mode_t(0777)))
    return ZPFM_ERR_INVALID_ARG;
  // A copy taken before this process updated the archive again (an earlier
  // writeback) is written into the archive as it is now; its member is found
  // again by name, as upstream's OnOpenItemChanged finds it by path.
  // The lock is kept through the update: nothing else changes the archive
  // between finding it as it is now and writing into it.
  std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
  std::unique_ptr<ZpfOperationIdentity> followed;
  if (id) {
    followed = lineageCurrent(*id);
    if (followed)
      id = followed.get();
  }
  return mutationRun(id, cb, [&](MutationSession &s) {
    s.require(*id, ZPF_OPERATION_MUTATION_WRITEBACK);
    ZpfArchiveIdentity input;
    if (!input.capture(file))
      throw input.error == ENOMEM ? ZPFM_ERR_NO_MEM : ZPFM_ERR_NOT_SUPPORTED;
    ZpfReadSourceIdentity inputGuard;
    if (!inputGuard.capture(file))
      throw ZPFM_ERR_CHANGED;
    s.inputGuards.push_back(inputGuard);
    // The edited file is copied once, beside the archive, so the update reads
    // a file the editor no longer writes.
    auto &copy = s.inputStage(*id);
    State state{&s.cb.read, &s.cb};
    if (static_cast<uint64_t>(input.original.st_size) > copy.stage.available()) {
      state.event(ZPFM_UPDATE_ERROR, levelPath(*id), ZPFM_ERR_NO_SPACE);
      throw ZPFM_ERR_NO_SPACE;
    }
    auto saved = copy.stage.path / "edited";
    copyTree(file, saved, state, false, zpf::Quarantine{});
    if (const int64_t now = input.check())
      throw now;
    // The member takes the file's mode, as upstream takes the disk file's
    // attributes, without what staging changed.
    const mode_t bits = ((input.original.st_mode & 0777) & ~added) | removed;
    if ((added | removed) && zpf::os::chmod(saved.c_str(), bits))
      unsetMetadata(state, ZPF_TEXT("Cannot set file attribute"), errno, file);
    s.write(*id, name, saved);
    s.propagate(*id);
    if (const int64_t now = input.check())
      throw now;
  });
} catch (...) {
  return zpf::abi_exception();
}
// Leaving a nested level, as upstream's OpenParentArchiveFolder updates the
// parent: the level's copy becomes the member in its parent (the outer file,
// or the parent level's own copy). The level is then no longer modified.
extern "C" int64_t zpf_operation_mutation_update_parent(const ZpfOperationIdentity *id,
                                                        const ZpfmUpdateCallbacks *cb) {
  const auto level = id ? nestedLevel(*id) : nullptr;
  if (!level)
    return ZPFM_ERR_INVALID_ARG;
  if (level->discarded)
    return ZPFM_ERR_CHANGED;
  const auto r = mutationRun(id, cb, [&](MutationSession &s) {
    s.require(*id->parent, ZPF_OPERATION_MUTATION_WRITEBACK);
    s.updateParent(*id);
  });
  if (r == ZPFM_OK)
    level->modified = false;
  return r;
}
extern "C" int64_t zpf_operation_identity_hold(const ZpfOperationIdentity *id) {
  return zpf::entry([&]() -> int64_t {
    const auto level = id ? nestedLevel(*id) : nullptr;
    if (!level)
      return ZPFM_ERR_INVALID_ARG;
    std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
    ++level->holders;
    return ZPFM_OK;
  });
}
extern "C" int64_t zpf_operation_identity_release(const ZpfOperationIdentity *id, int64_t discard) {
  return zpf::entry([&]() -> int64_t {
    const auto level = id ? nestedLevel(*id) : nullptr;
    if (!level || (discard != 0 && discard != 1))
      return ZPFM_ERR_INVALID_ARG;
    std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
    if (level->holders <= 0)
      return ZPFM_ERR_INVALID_ARG;
    --level->holders;
    // Two panels may share a level (Alt+Left, Alt+Right): the last one that
    // leaves it decides.
    if (discard && level->holders == 0)
      level->discarded = true;
    return ZPFM_OK;
  });
}
extern "C" int64_t zpf_operation_identity_same_level(const ZpfOperationIdentity *a,
                                                     const ZpfOperationIdentity *b) {
  if (!a || !b)
    return ZPFM_ERR_INVALID_ARG;
  const auto level = nestedLevel(*a);
  return level && level == nestedLevel(*b) ? ZPFM_TRUE : ZPFM_FALSE;
}
extern "C" int64_t zpf_operation_identity_modified(const ZpfOperationIdentity *id) {
  if (!id)
    return ZPFM_ERR_INVALID_ARG;
  const auto level = nestedLevel(*id);
  return level && level->modified ? ZPFM_TRUE : ZPFM_FALSE;
}
extern "C" int64_t zpf_operation_identity_current(const ZpfOperationIdentity *id,
                                                  ZpfOperationIdentity **out) {
  if (out)
    *out = nullptr;
  if (!id || !out)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    auto current = std::make_unique<ZpfOperationIdentity>(*id);
    current->directory.clear();
    current->flat = false;
    if (nestedLevel(*id)) {
      // Only this process writes a level's private copy.
      if (const int64_t now = id->parent->check())
        return now;
      if (!current->source.capture(id->source.path))
        return ZPFM_ERR_CHANGED;
    } else if (const int64_t now = id->check())
      return now;
    *out = current.release();
    return ZPFM_OK;
  });
}
extern "C" int64_t zpf_operation_identity_parent(const ZpfOperationIdentity *id, ZpfOperationIdentity **out) {
  return zpf::entry([&]() -> int64_t {
    if (out)
      *out = nullptr;
    if (!id || !out)
      return ZPFM_ERR_INVALID_ARG;
    if (!id->parent)
      return ZPFM_ERR_NOT_FOUND;
    try {
      *out = new ZpfOperationIdentity(*id->parent);
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    }
  });
}
extern "C" int64_t zpf_operation_identity_keep(const ZpfOperationIdentity *id, const char **path) {
  if (path)
    *path = nullptr;
  const auto level = id ? nestedLevel(*id) : nullptr;
  if (!level || !path)
    return ZPFM_ERR_INVALID_ARG;
  level->stage.keep = true;
  *path = id->source.path.c_str();
  return ZPFM_OK;
}
namespace {
// The kept copy onto another filesystem: copied with its quarantine and made
// durable, or removed again, after a cancel too (callbacks' progress).
int64_t copyKept(int fromDir, const std::string &name, int toDir, const ZpfmReadCallbacks *callbacks) {
  struct File {
    int fd;
    ~File() {
      if (fd >= 0)
        ::close(fd);
    }
  } in{zpf::os::openat(fromDir, name.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)};
  struct stat st{};
  if (in.fd < 0 || ::fstat(in.fd, &st))
    return zpf::read_result(errno);
  if (!S_ISREG(st.st_mode))
    return ZPFM_ERR_NOT_SUPPORTED;
  if (static_cast<uint64_t>(st.st_size) > zpf::available_space(toDir))
    return ZPFM_ERR_NO_SPACE;
  std::string quarantine;
  if (!zpf::quarantine_read_fd(in.fd, quarantine))
    return zpf::read_result(errno);
  // Taken before the copy is made, so that nothing is left in folder when
  // there is no memory for it.
  zpf::IoBuffer buffer;
  File out{zpf::os::openat(toDir, name.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600)};
  if (out.fd < 0)
    return zpf::write_result(errno);
  const auto failed = [&](int64_t reason) {
    zpf::os::unlinkat(toDir, name.c_str(), 0);
    return reason;
  };
  for (int64_t copied = 0;;) {
    if (callbacks && callbacks->progress && callbacks->progress(callbacks->user, 1, st.st_size, 0, copied))
      return failed(ZPFM_ERR_ABORTED);
    const ssize_t got = ::read(in.fd, buffer.data(), buffer.size());
    if (got < 0)
      return failed(zpf::read_result(errno));
    if (!got)
      break;
    for (ssize_t done = 0; done < got;) {
      const ssize_t put = ::write(out.fd, buffer.data() + done, got - done);
      if (put <= 0)
        return failed(zpf::write_result(put < 0 ? errno : ENOSPC));
      done += put;
    }
    copied += got;
  }
  if (!zpf::quarantine_write_fd(out.fd, quarantine) || ::fsync(out.fd))
    return failed(zpf::write_result(errno));
  return ZPFM_OK;
}
} // namespace
extern "C" int64_t zpf_operation_identity_keep_in(const ZpfOperationIdentity *id, const char *folder,
                                                  char *path, int64_t capacity,
                                                  const ZpfmReadCallbacks *callbacks) {
  const auto level = id ? nestedLevel(*id) : nullptr;
  if (!level || !folder || !*folder || capacity < 0 || (!path && capacity) ||
      (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const fs::path from = id->source.path;
    const std::string name = from.filename().string();
    const std::string kept = (fs::path(folder) / name).string();
    if (static_cast<uint64_t>(capacity) <= kept.size())
      return static_cast<int64_t>(kept.size() + 1);
    struct Folder {
      int fd;
      ~Folder() {
        if (fd >= 0)
          ::close(fd);
      }
    } stage{zpf::os::open(from.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)},
        into{zpf::os::open(folder, O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC)};
    if (stage.fd < 0)
      return zpf::read_result(errno);
    if (into.fd < 0)
      return zpf::write_result(errno);
    if (zpf::rename_exclusive(stage.fd, name.c_str(), into.fd, name.c_str())) {
      if (errno != EXDEV)
        return zpf::write_result(errno);
      if (const int64_t copied = copyKept(stage.fd, name, into.fd, callbacks))
        return copied;
      // The copy is safe in the store; the private one goes.
      zpf::os::unlinkat(stage.fd, name.c_str(), 0);
    }
    // Its private folder goes with the level, even after KEEP.
    level->stage.keep = false;
    std::memcpy(path, kept.c_str(), kept.size() + 1);
    return ZPFM_OK;
  });
}
// A copy or move out of an archive view into a folder asks about each clash
// with the filesystem copy's question (zpf_operation_transfer_ask), as
// upstream's extraction asks (AskOverwrite). A folder that meets a file is not
// asked: the writer lists it ("Cannot create folder"). Items skipped by answer
// are kept for a move.
struct AskedExtract {
  std::vector<std::string> skipped;
  const ZpfmReadCallbacks *read = nullptr;
};
int64_t askedExtract(void *user, const ZpfExtractCollision *c, int64_t *) {
  auto &asked = *static_cast<AskedExtract *>(user);
  if (c->incoming_directory)
    return 1;
  // Nothing is asked once the operation was cancelled.
  if (asked.read && asked.read->progress && asked.read->progress(asked.read->user, -1, -1, -1, -1))
    return ZPFM_ERR_ABORTED;
  const ZpfTransferCollision question{sizeof(question), c->existing,      c->path,          c->existing_size,
                                      c->incoming_size, c->existing_time, c->incoming_time, 1};
  const auto answer = transferAsk->fn(transferAsk->user, &question);
  if (answer < 0)
    return answer;
  if (answer == ZPF_TRANSFER_SKIP_ITEM)
    asked.skipped.emplace_back(c->path);
  return answer == ZPF_TRANSFER_REPLACE_ITEM  ? 1
         : answer == ZPF_TRANSFER_SKIP_ITEM   ? 2
         : answer == ZPF_TRANSFER_RENAME_ITEM ? 3
                                              : ZPFM_ERR_INVALID_ARG;
}
// Archive data staged for another archive meets nothing but itself there:
// a later file that meets an earlier one holds a name held twice, or a twin
// the stage's filesystem takes as the same name (case or normalisation). No
// question is asked for an archive, so it is left out (and listed), never put
// over the earlier one. A folder that meets a folder merges without reaching
// here; one that meets a file is listed by the writer ("Cannot create
// folder") and stops the copy.
int64_t twinLeftOut(void *user, const ZpfExtractCollision *c, int64_t *) {
  if (c->incoming_directory)
    return 1;
  static_cast<std::vector<std::string> *>(user)->emplace_back(c->path);
  return 2;
}
// absolute: files from another program (zpf_transfer_run) going into an
// archive, items being absolute paths each added under its own name.
int64_t mutationTransfer(const ZpfOperationIdentity *source, const char *sourceDirectory,
                         const ZpfOperationIdentity *destination, const char *destinationDirectory,
                         const char *const *items, int64_t count, int64_t flags,
                         const ZpfmUpdateCallbacks *cb, bool absolute) {
  if ((!source && !sourceDirectory && !(absolute && destination)) ||
      (!destination && !destinationDirectory) || !items || count <= 0 || count > UINT32_MAX || flags < 0 ||
      (flags & ~(ZPFM_TRANSFER_MOVE | ZPFM_TRANSFER_REPLACE | ZPFM_TRANSFER_OWN_NAMES)) ||
      ((flags & ZPFM_TRANSFER_OWN_NAMES) && (!source || destination)) || !mutationCallbacks(cb))
    return ZPFM_ERR_INVALID_ARG;
  if (!source && !destination)
    return zpf_flat_transfer(sourceDirectory, destinationDirectory, items, count, flags, cb);
  const bool move = flags & ZPFM_TRANSFER_MOVE, replace = flags & ZPFM_TRANSFER_REPLACE;
  // One session shares staged parent files for same-archive moves.
  return mutationRun(destination ? destination : source, cb, [&](MutationSession &s) {
    if (source)
      s.identities.push_back(source);
    if (destination)
      s.require(*destination, ZPF_OPERATION_MUTATION_ADD);
    if (source && move)
      s.require(*source, ZPF_OPERATION_MUTATION_DELETE);
    if (source && destination && s.key(*source) == s.key(*destination) &&
        source->directory == destination->directory)
      throw ZPFM_ERR_INVALID_ARG;
    std::vector<std::string> names;
    // Each filesystem input's path, added as names[i].
    std::vector<fs::path> inputPaths;
    std::map<std::string, std::string> named; // a given path by its name
    // A folder's items as a Flat View copy takes them (flatNames, as
    // zpf_flat_transfer): relative paths below the folder spelled without
    // empty, "." or ".." parts, never through a link below it, an item of a
    // folder also given (or one given twice) taken once with that folder.
    std::vector<std::string> folderItems;
    std::vector<const char *> folderPointers;
    if (!source && !absolute) {
      folderItems = flatNames(sourceDirectory, items, count, &s.cb);
      for (const auto &name : folderItems)
        folderPointers.push_back(name.c_str());
    }
    const auto given = folderItems.empty() ? items : folderPointers.data();
    const auto givenCount = folderItems.empty() ? count : static_cast<int64_t>(folderItems.size());
    for (int64_t i = 0; i < givenCount; ++i) {
      if (!given[i])
        throw ZPFM_ERR_INVALID_ARG;
      if (absolute) {
        const fs::path path(given[i]);
        if (!path.is_absolute() || path.filename().empty())
          throw ZPFM_ERR_INVALID_ARG;
        names.push_back(path.filename().string());
        inputPaths.push_back(path);
        // Two of one name (a Flat View's items) add nothing, as upstream's
        // update refuses them (UpdatePair.cpp).
        const auto first = named.emplace(names.back(), path.string());
        if (!first.second) {
          State state{&s.cb.read, &s.cb};
          state.event(ZPFM_UPDATE_MESSAGE,
                      zpf::user_text()(ZPF_TEXT("Duplicate filename on disk:")) + "\n" + first.first->second +
                          "\n" + path.string(),
                      ZPFM_ERR_EXISTS);
          throw ZPFM_ERR_EXISTS;
        }
      } else {
        // A copy out takes the names Extract takes (the leading-'/' branch
        // too); a change in the source names its members.
        names.push_back(source && !destination && !move ? std::string(given[i])
                        : source                        ? mutationRaw(given[i])
                                                        : std::string(given[i]));
        if (!source)
          inputPaths.push_back(fs::path(sourceDirectory) / names.back());
      }
      // Filesystem input is literal, but must obey the same confined
      // components: its name is joined to the stage, so a "." or ".." (a
      // path given as "/a/..") is refused here, before anything is staged.
      if (!source) {
        mutationRaw(zpf::archivePathIdentity(names.back()));
        if (droppedPart(names.back()))
          throw ZPFM_ERR_INVALID_ARG;
      }
    }
    if (source && destination) {
      // A target inside a selected subtree (including entering that member as an
      // archive) would be discarded by source deletion or copy into itself.
      auto under = [](const std::string &path, const std::string &parent) {
        return path == parent || path.compare(0, parent.size() + 1, parent + "/") == 0;
      };
      const auto sourcePrefix =
          source->directory.empty() ? std::string() : mutationRaw(source->directory) + "/";
      for (auto current = destination; current; current = current->parent.get()) {
        if (s.key(*source) == s.key(*current)) {
          const auto dir = current->directory.empty() ? std::string() : mutationRaw(current->directory);
          for (auto &name : names)
            if (under(dir, sourcePrefix + name))
              throw ZPFM_ERR_INVALID_ARG;
        }
        if (current->parent && s.key(*source) == s.key(*current->parent)) {
          const auto member = mutationRaw(current->parent->directory.empty()
                                              ? current->member
                                              : current->parent->directory + "/" + current->member);
          for (auto &name : names)
            if (under(member, sourcePrefix + name))
              throw ZPFM_ERR_INVALID_ARG;
        }
      }
    }
    // A move deletes its sources by name: of two items of one name it could
    // delete either, so it is refused before anything is copied.
    if (move && source) {
      Context ctx;
      ZpfmFolder *f = nullptr;
      s.reopen(*source, ctx, f);
      const FolderNames folderNames(f);
      for (int64_t i = 0; i < count; ++i)
        if (folderNames.duplicates.count(items[i]))
          throw DuplicateName{mutationRaw(items[i])};
    }
    // A nested level changes only its private copy until it is left and the
    // user agrees: a move into it would delete its sources first, and a move
    // out of it would delete only from that copy. Moves stay within a level.
    if (move && ((destination && destination->parent) || (source && source->parent)) &&
        !(source && destination && source->cache == destination->cache))
      throw ZPFM_ERR_NOT_SUPPORTED;
    // Data on its way into an archive is staged once, beside that archive,
    // with room for it and, when nothing is replaced, for the archive too.
    // (A filesystem source and destination went through zpf_flat_transfer.)
    FolderStage *input = nullptr;
    const uint64_t kept = destination && !replace ? s.archiveSize(*destination) : 0;
    std::vector<SourceEntry> originalFiles;
    // Filesystem inputs go into an archive: what cannot be listed or opened is
    // left out, as the archive update leaves it out. A move then keeps every
    // source.
    State inputs{&s.cb.read, &s.cb};
    inputs.skipUnreadable = true;
    bool recorded = true; // every filesystem source is in originalFiles
    // A move that skipped an item by answer keeps every member and lists the item.
    bool keepMembers = false;
    if (source && !destination) {
      // Archive to filesystem stages once, on the destination filesystem.
      ZpfExtractOptions opts{ZPF_EXTRACT_OPTIONS_VERSION,
                             sizeof(opts),
                             0,
                             replace ? 1 : 0,
                             0,
                             nullptr,
                             nullptr,
                             nullptr,
                             nullptr};
      AskedExtract asked;
      asked.read = &s.cb.read;
      if (transferAsk && !replace) {
        opts.user = &asked;
        opts.collision = askedExtract;
      }
      // The folder is taken as Extract takes it: the folders that exist
      // through links, as the kernel takes them. For another program each
      // item comes under its own name with what is inside it: one named by its
      // path below the panel's folder (Flat View, Tree view) is copied out of
      // its own folder. Each folder's items go on past a damaged item as one
      // folder's do (upstream's copy lists it and goes on), and so does the
      // copy, to the next folder: its result is the first failure gone past. A
      // stop (a cancel, a full disk, a write failure) ends it there.
      if (flags & ZPFM_TRANSFER_OWN_NAMES) {
        std::vector<std::pair<std::string, std::vector<const char *>>> folders;
        for (int64_t i = 0; i < count; ++i) {
          const char *slash = std::strrchr(items[i], '/');
          const std::string folder = slash ? std::string(items[i], slash) : std::string();
          auto at =
              std::find_if(folders.begin(), folders.end(), [&](const auto &f) { return f.first == folder; });
          if (at == folders.end())
            at = folders.insert(folders.end(), {folder, {}});
          at->second.push_back(slash ? slash + 1 : items[i]);
        }
        int64_t first = ZPFM_OK;
        for (const auto &[folder, leaves] : folders) {
          ZpfOperationIdentity from = *source;
          if (!folder.empty()) {
            from.directory += (from.directory.empty() ? "" : "/") + folder;
            from.flat = false;
          }
          zpf::forget_went_on();
          const auto r =
              zpf_operation_read_extract_into(&from, leaves.data(), static_cast<int64_t>(leaves.size()),
                                              destinationDirectory, nullptr, &opts, &s.cb);
          if (!zpf::went_past(r))
            readCheck(r);
          else if (!first)
            first = r;
        }
        if (first)
          readCheck(zpf::went_on(first));
      } else
        readCheck(zpf_operation_read_extract_into(source, items, count, destinationDirectory, nullptr, &opts,
                                                  &s.cb));
      if (move && !asked.skipped.empty()) {
        State listed{&s.cb.read, &s.cb};
        for (const auto &path : asked.skipped)
          check(listed.event(ZPFM_UPDATE_INPUT_SKIPPED, path, ZPFM_ERR_EXISTS));
        keepMembers = true;
      }
    } else if (source) {
      // Extraction checks the stage's free space against the declared sizes.
      input = &s.inputStage(*destination);
      if (kept > input->stage.available())
        s.noSpace(*destination);
      std::vector<std::string> twins;
      ZpfExtractOptions opts{
          ZPF_EXTRACT_OPTIONS_VERSION, sizeof(opts), 0, 0, 0, nullptr, &twins, twinLeftOut, nullptr};
      // The source's questions are its own: never answered with the
      // destination's password, which the session holds.
      const auto staged = readExtract(source, items, count, input->stage.path.c_str(), &opts, &s.guard,
                                      levelPath(*destination), false);
      if (staged == ZPF_EXTRACT_ERR_NO_SPACE)
        s.noSpace(*destination);
      // An extraction that went on past a failing item stops this copy, which
      // adds nothing a partial extraction gave: it closes with that failure.
      if (staged < 0)
        zpf::forget_went_on();
      readCheck(staged);
      // A selected name upstream's extraction changes (Correct_FsPath: a "."
      // or ".." part is dropped) is not in the stage under that name. The
      // names added then come from the stage, which holds exactly the
      // selected items, as a copy to a folder takes them (DiskTransfer::run).
      // ponytail: the collision checks then see the staged roots, not each
      // selected item's path; the upgrade is each item's written path.
      if (std::any_of(names.begin(), names.end(), droppedPart)) {
        if (const int error = zpf::list_names(input->stage.path.c_str(), names, true))
          throw zpf::system_result(ZPFM_ERR_WRITE, error);
      }
      // A twin left out is listed, and a move keeps every member.
      if (!twins.empty()) {
        State listed{&s.cb.read, &s.cb};
        for (const auto &path : twins)
          check(listed.event(ZPFM_UPDATE_INPUT_SKIPPED, path, ZPFM_ERR_EXISTS));
        keepMembers = true;
      }
    } else {
      // Each input as the kernel finds it: a folder on its way reached through
      // a link is taken at its real path, and nothing below that is followed.
      // An input that has gone, or whose folder has, is left out and listed
      // ("Cannot find the file"), and the rest goes on.
      std::vector<bool> gone(inputPaths.size(), false);
      State listing{&s.cb.read, &s.cb};
      size_t inputGuard = SIZE_MAX;
      for (size_t i = 0; i < inputPaths.size(); ++i) {
        const fs::path given = inputPaths[i];
        std::string resolved;
        const bool real = !zpf::os::realpath(given.parent_path().c_str(), resolved);
        struct stat st{};
        const bool found = real && !zpf::os::lstat((fs::path(resolved) / given.filename()).c_str(), &st);
        const int error = found ? 0 : errno;
        const fs::path folder = real ? fs::path(resolved) : fs::path();
        if (!found) {
          if (error != ENOENT && error != ENOTDIR) {
            check(listing.event(ZPFM_UPDATE_ERROR, given.string(), zpf::read_result(error)));
            throw zpf::read_result(error);
          }
          check(listing.event(ZPFM_UPDATE_INPUT_SKIPPED, given.string(), ZPFM_ERR_NOT_FOUND));
          gone[i] = true;
          recorded = false;
          continue;
        }
        inputPaths[i] = folder / given.filename();
        const auto &path = inputPaths[i];
        ExtractFd parent(extractRoot(path.parent_path()));
        // Recorded as the staging below copies it: links followed from the
        // input's folder, each followed link its own entry (a move deletes the
        // link, never what it leads to).
        const size_t first = originalFiles.size();
        recorded = snapshot(path, originalFiles, true, false, &folder) && recorded;
        // One guard for every input, made with the first: each recorded entry
        // is stamped once, and a folder the inputs share once, however many
        // inputs there are. Every check of the session reads these again.
        if (inputGuard == SIZE_MAX) {
          inputGuard = s.inputGuards.size();
          s.inputGuards.emplace_back();
          s.inputGuards[inputGuard].path = path.string();
        }
        for (size_t entry = first; entry < originalFiles.size(); ++entry)
          if (!s.inputGuards[inputGuard].observe(originalFiles[entry].path.string(), false, false))
            throw ZPFM_ERR_CHANGED;
      }
      // The stage is made once the sources are recorded, and never copied
      // into itself when they hold the archive's folder.
      input = &s.inputStage(*destination);
      struct stat stage{};
      if (::fstat(input->stage.fd, &stage))
        throw zpf::write_result(errno);
      inputs.privateFolder = &stage;
      uint64_t size = kept;
      for (const auto &entry : originalFiles)
        if (S_ISREG(entry.kind().st_mode))
          size += static_cast<uint64_t>(entry.kind().st_size);
      if (size > input->stage.available())
        s.noSpace(*destination);
      for (size_t i = 0; i < names.size(); ++i) {
        if (gone[i])
          continue;
        // Links are followed, as Add follows them: what a link leads to is
        // staged under its name; one that leads nowhere, or back into a
        // folder it is reached through, is left out and listed.
        const fs::path followBase = inputPaths[i].parent_path();
        inputs.followFrom = &followBase;
        zpf::os::create_directories((input->stage.path / names[i]).parent_path());
        copyTree(inputPaths[i], input->stage.path / names[i], inputs, false, zpf::Quarantine{}, true);
        inputs.followFrom = nullptr;
      }
      // An input left out entirely has nothing to add.
      names.erase(std::remove_if(names.begin(), names.end(),
                                 [&](const std::string &name) {
                                   return !zpf::os::exists(zpf::os::symlink_status(input->stage.path / name));
                                 }),
                  names.end());
    }
    // A move keeps items whose alternate streams the copy left out: deleting
    // them would delete their streams too. Each stream is listed, not
    // supported, and every member is kept.
    if (move && source && !keepMembers) {
      const auto streams = s.streamsOf(*source, items, count);
      if (!streams.empty()) {
        State listed{&s.cb.read, &s.cb};
        for (const auto &stream : streams)
          check(listed.event(ZPFM_UPDATE_INPUT_SKIPPED, stream, ZPFM_ERR_NOT_SUPPORTED));
        keepMembers = true;
      }
    }
    bool omitted = !inputs.skipped.empty() || !recorded || keepMembers;
    if (omitted)
      s.outcome = completed(true, move);
    if (destination && !names.empty())
      s.add(*destination, input->stage.path, names, replace);
    if (move && source && !keepMembers)
      s.remove(*source, items, count, true);
    // Archive publication must precede filesystem source deletion.
    s.commit();
    s.roots.clear();
    if (move && !source && !omitted) {
      // A completed destination copy is retained if cancellation arrives before
      // filesystem source deletion. Its old destination identity is now stale by
      // construction, so poll the caller directly and validate the source snapshot.
      if (cb && cb->read.progress && cb->read.progress(cb->read.user, -1, -1, -1, -1))
        throw ZPFM_ERR_ABORTED;
      // deleteSnapshot checks every source itself before it removes any; a
      // source it cannot remove is named to the caller directly once the
      // archive is in place (afterCommit).
      State guarded{&s.cb.read, &s.cb}, direct = s.afterCommit();
      deleteSnapshot(originalFiles, s.published ? direct : guarded);
    }
  });
}
extern "C" int64_t zpf_operation_mutation_transfer(const ZpfOperationIdentity *source,
                                                   const char *sourceDirectory,
                                                   const ZpfOperationIdentity *destination,
                                                   const char *destinationDirectory, const char *const *items,
                                                   int64_t count, int64_t flags,
                                                   const ZpfmUpdateCallbacks *cb) {
  return mutationTransfer(source, sourceDirectory, destination, destinationDirectory, items, count, flags, cb,
                          false);
}
extern "C" int64_t zpf_operation_transfer_ask(const ZpfOperationIdentity *source, const char *sourceDirectory,
                                              const ZpfOperationIdentity *destination,
                                              const char *destinationDirectory, const char *const *items,
                                              int64_t count, int64_t flags,
                                              const ZpfmUpdateCallbacks *callbacks, ZpfTransferAskFn ask,
                                              void *user) {
  TransferAsk context{ask, user, (flags & ZPFM_TRANSFER_MOVE) != 0};
  struct Scope {
    TransferAsk *previous;
    ~Scope() { transferAsk = previous; }
  } scope{transferAsk};
  transferAsk = ask ? &context : nullptr;
  return zpf_operation_mutation_transfer(source, sourceDirectory, destination, destinationDirectory, items,
                                         count, flags, callbacks);
}

// ------------------------------------------------------------- transfer run
//
// A Copy or Move once its dialog was read (zpfm_transfer_run.h): the typed
// archive destination opened, the entry point chosen, files from another
// program taken by their paths.
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
namespace {
struct OwnedIdentity {
  ZpfOperationIdentity *p = nullptr;
  OwnedIdentity() = default;
  OwnedIdentity(const OwnedIdentity &) = delete;
  OwnedIdentity &operator=(const OwnedIdentity &) = delete;
  ~OwnedIdentity() { zpf_operation_identity_free(p); }
  void reset(ZpfOperationIdentity *next) {
    zpf_operation_identity_free(p);
    p = next;
  }
};
// A row of the frontend's progress window.
void runList(const ZpfmUpdateCallbacks *cb, const std::string &text, int64_t result) {
  if (cb && cb->event)
    cb->event(cb->read.user, ZPFM_UPDATE_MESSAGE, text.c_str(), result);
}
std::string runReplaced(std::string text, const std::string &value) {
  const auto at = text.find("{0}");
  if (at != std::string::npos)
    text.replace(at, 3, value);
  return text;
}
// A typed archive destination that does not open, said as a start path's
// failure is shown (zpf_navigation_failure): typed is what was typed, at the
// archive or folder reached.
void runOpenFailure(const ZpfmUpdateCallbacks *cb, int64_t result, int64_t prompts, const std::string &typed,
                    const std::string &at) {
  const auto t = zpf::user_text();
  switch (zpf_navigation_failure(result, prompts)) {
  case ZPF_NAVIGATION_FAILURE_SILENT:
    return;
  case ZPF_NAVIGATION_FAILURE_ENCRYPTED:
    runList(cb, runReplaced(t(ZPF_TEXT("Cannot open encrypted archive '{0}'. Wrong password?")), typed),
            result);
    return;
  case ZPF_NAVIGATION_FAILURE_NOT_ARCHIVE:
    runList(cb, runReplaced(t(ZPF_TEXT("Cannot open file '{0}' as archive")), at), result);
    return;
  default:
    runList(cb, at + "\n" + t(zpfm_strerror(result)), result);
  }
}
// Each folder of below inside out's archive view, or an archive inside it,
// entered member by member, out the view reached; reached is the path that
// names out's view, typed the text, for what is said when a part does not
// open. An inner archive asks its own password.
int64_t runEnter(ZpfmCtx *ctx, const ZpfmReadCallbacks *read, const ZpfmUpdateCallbacks *cb,
                 const std::string &typed, std::string reached, const std::vector<std::string> &below,
                 OwnedIdentity &out) {
  for (const auto &part : below) {
    reached += "/" + part;
    if (part.empty() || part == "." || part == "..") {
      runOpenFailure(cb, ZPFM_ERR_INVALID_ARG, 0, typed, reached);
      return ZPFM_ERR_INVALID_ARG;
    }
    // The name as typed, in the identity syntax.
    std::string item(part.size() * 3 + 1, '\0');
    const auto n =
        zpf_archive_name(part.c_str(), ZPF_ARCHIVE_NAME_ITEM, item.data(), static_cast<int64_t>(item.size()));
    if (n < 0 || n >= static_cast<int64_t>(item.size()))
      return n < 0 ? n : ZPFM_ERR_INVALID_ARG;
    item.resize(static_cast<size_t>(n));
    ZpfmFolder *folder = nullptr;
    auto r = zpf_operation_identity_view(out.p, ctx, item.c_str(), 0, read, &folder);
    if (r == ZPFM_OK) {
      ZpfOperationIdentity *next = nullptr;
      r = zpf_operation_identity_capture(folder, &next);
      if (r == ZPFM_OK)
        out.reset(next);
    } else if (r == ZPFM_ERR_NOT_FOUND) {
      ZpfOperationIdentity *nested = nullptr;
      r = zpf_operation_read_enter(out.p, item.c_str(), "", read, &nested);
      if (r == ZPFM_OK)
        out.reset(nested);
    }
    if (r != ZPFM_OK) {
      runOpenFailure(cb, r, 0, typed, reached);
      return r;
    }
  }
  return ZPFM_OK;
}
// The archive a typed path names: the file (the nearest part that exists),
// then each folder below it, or an archive inside it, entered member by
// member. The file's password is asked for once; an inner archive asks itself.
int64_t runOpenArchive(const std::string &typed, const ZpfmUpdateCallbacks *cb, OwnedIdentity &out) {
  // "a.7z/" names the archive itself, as the dialog reads it.
  std::string file = typed;
  while (file.size() > 1 && file.back() == '/')
    file.pop_back();
  std::vector<std::string> below;
  struct stat st{};
  for (;;) {
    const auto there = zpf::os::presence(file.c_str(), true, &st);
    if (there.kind == zpf::os::Presence::There)
      break;
    // A part that cannot be examined is not one the archive holds: its reason,
    // for the path it concerns.
    if (there.kind == zpf::os::Presence::Failed) {
      const auto result = zpf::read_result(there.error);
      runOpenFailure(cb, result, 0, typed, file);
      return result;
    }
    const auto slash = file.find_last_of('/');
    if (file == "/" || slash == std::string::npos) {
      runOpenFailure(cb, ZPFM_ERR_NOT_FOUND, 0, typed, typed);
      return ZPFM_ERR_NOT_FOUND;
    }
    below.insert(below.begin(), file.substr(slash + 1));
    file = slash ? file.substr(0, slash) : "/";
  }
  ZpfmCtx *raw = nullptr;
  if (const auto r = zpfm_open(nullptr, &raw))
    return r;
  const std::unique_ptr<ZpfmCtx, void (*)(ZpfmCtx *)> ctx(raw, zpfm_close);
  struct Open {
    ZpfmCtx *ctx;
    const char *path;
    ZpfmFolder *folder = nullptr;
    static int64_t attempt(void *p, const ZpfmReadCallbacks *callbacks, int64_t *) {
      auto &o = *static_cast<Open *>(p);
      return zpfm_folder_open_with_callbacks(o.ctx, o.path, callbacks, &o.folder);
    }
  } open{ctx.get(), file.c_str()};
  const ZpfmReadCallbacks none{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr};
  const ZpfmReadCallbacks *read = cb ? &cb->read : &none;
  int64_t prompts = 0;
  auto r = zpf_password_run(read, Open::attempt, &open, &prompts);
  if (r != ZPFM_OK) {
    runOpenFailure(cb, r, prompts, typed, file);
    return r;
  }
  ZpfOperationIdentity *captured = nullptr;
  if ((r = zpf_operation_identity_capture(open.folder, &captured)) != ZPFM_OK)
    return r;
  out.reset(captured);
  return runEnter(ctx.get(), read, cb, typed, file, below, out);
}
// The other panel's view with a path below the folder it shows (an
// OTHER_PANEL destination typed below it, zpf_transfer_target): that folder,
// or an archive inside it, entered from the view, which keeps its level, so
// an archive inside an archive the panel holds changes in that level, which
// asks as it is left. out stays empty for the folder itself, and for path
// text that names nothing below it, which a run into the view ignores.
int64_t runOpenBelow(const ZpfOperationIdentity &view, const char *path, const ZpfmUpdateCallbacks *cb,
                     OwnedIdentity &out) {
  if (!path || path[0] != '/')
    return ZPFM_OK;
  const std::string folder = zpf::absolute_path("/", zpf::shown_path(view)),
                    typed = zpf::absolute_path("/", path);
  if (folder == "/" || typed.compare(0, folder.size() + 1, folder + "/") != 0)
    return ZPFM_OK;
  std::vector<std::string> below;
  for (size_t at = folder.size() + 1; at <= typed.size();) {
    const size_t end = std::min(typed.find('/', at), typed.size());
    below.push_back(typed.substr(at, end - at));
    at = end + 1;
  }
  ZpfmCtx *raw = nullptr;
  if (const auto r = zpfm_open(nullptr, &raw))
    return r;
  const std::unique_ptr<ZpfmCtx, void (*)(ZpfmCtx *)> ctx(raw, zpfm_close);
  const ZpfmReadCallbacks none{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr};
  // The walk starts from a copy of the view: the run's identities are its own.
  out.reset(new ZpfOperationIdentity(view));
  return runEnter(ctx.get(), cb ? &cb->read : &none, cb, path, folder, below, out);
}
// A panel's folder inside an archive by its path (the identity syntax, as a
// view gives it), opened whole, its password asked for once.
int64_t runOpenView(const std::string &path, const ZpfmUpdateCallbacks *cb, OwnedIdentity &out) {
  ZpfmCtx *raw = nullptr;
  if (const auto r = zpfm_open(nullptr, &raw))
    return r;
  const std::unique_ptr<ZpfmCtx, void (*)(ZpfmCtx *)> ctx(raw, zpfm_close);
  struct Open {
    ZpfmCtx *ctx;
    const char *path;
    ZpfmFolder *folder = nullptr;
    static int64_t attempt(void *p, const ZpfmReadCallbacks *callbacks, int64_t *) {
      auto &o = *static_cast<Open *>(p);
      return zpfm_folder_open_with_callbacks(o.ctx, o.path, callbacks, &o.folder);
    }
  } open{ctx.get(), path.c_str()};
  const ZpfmReadCallbacks none{sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr};
  int64_t prompts = 0;
  auto r = zpf_password_run(cb ? &cb->read : &none, Open::attempt, &open, &prompts);
  if (r != ZPFM_OK) {
    runOpenFailure(cb, r, prompts, path, path);
    return r;
  }
  ZpfOperationIdentity *captured = nullptr;
  if ((r = zpf_operation_identity_capture(open.folder, &captured)) == ZPFM_OK)
    out.reset(captured);
  return r;
}
bool runFolder(const std::string &path) {
  struct stat st{};
  return !zpf::os::stat(path.c_str(), &st) && S_ISDIR(st.st_mode);
}
// Whether the nearest part of path that exists is a file: a path at or
// inside an archive.
bool runInFile(std::string path) {
  struct stat st{};
  for (;;) {
    const auto there = zpf::os::presence(path.c_str(), true, &st);
    if (there.kind == zpf::os::Presence::There)
      break;
    if (there.kind == zpf::os::Presence::Failed)
      return false; // runMissing says why
    const auto slash = path.find_last_of('/');
    if (path == "/" || slash == std::string::npos)
      return false;
    path = slash ? path.substr(0, slash) : "/";
  }
  return S_ISREG(st.st_mode);
}
// A folder the transfer needs that has gone, or is no folder: listed with
// its reason.
int64_t runMissing(const ZpfmUpdateCallbacks *cb, const std::string &folder) {
  struct stat st{};
  const auto there = zpf::os::presence(folder.c_str(), true, &st);
  // One that cannot be examined is not taken for gone: its true reason.
  const int error = there.kind == zpf::os::Presence::Failed   ? there.error
                    : there.kind == zpf::os::Presence::Absent ? ENOENT
                                                              : ENOTDIR;
  const auto result = there.kind == zpf::os::Presence::Failed   ? zpf::read_result(error)
                      : there.kind == zpf::os::Presence::Absent ? ZPFM_ERR_NOT_FOUND
                                                                : ZPFM_ERR_NOT_SUPPORTED;
  runList(cb, folder + "\n" + zpf::error_text(error, zpf::user_text()), result);
  return result;
}
// Files given by their paths (another program's, or a Flat View's items) into
// a folder, each under its own name: one parent folder at a time, as
// one operation; a move copies the later groups once a group kept its sources.
// The paths of a folder that has gone are listed, as a file that has gone
// ("Cannot find the file"), and the rest goes on.
int64_t runPathsIntoFolder(const ZpfTransferRun &run, const char *const *items, int64_t count,
                           const ZpfmUpdateCallbacks *cb, ZpfTransferAskFn ask, void *user) {
  std::vector<std::string> parents;
  std::vector<std::vector<std::string>> leaves;
  std::map<std::string, size_t> group;
  for (int64_t i = 0; i < count; ++i) {
    const std::string path = items[i];
    const auto slash = path.find_last_of('/');
    if (slash == std::string::npos || slash + 1 == path.size())
      return ZPFM_ERR_INVALID_ARG;
    const std::string parent = slash ? path.substr(0, slash) : "/";
    const auto found = group.emplace(parent, parents.size());
    if (found.second) {
      parents.push_back(parent);
      leaves.emplace_back();
    }
    leaves[found.first->second].push_back(path.substr(slash + 1));
  }
  const bool move = run.flags & ZPFM_TRANSFER_MOVE;
  int64_t outcome = ZPFM_OK;
  bool retained = false;
  const auto keep = [&](int64_t r) {
    if (r == ZPFM_COMPLETED_SOURCES_RETAINED)
      retained = true;
    if (r != ZPFM_OK && outcome != ZPFM_COMPLETED_SOURCES_RETAINED)
      outcome = r;
  };
  for (size_t g = 0; g < parents.size(); ++g) {
    struct stat st{};
    if (zpf::os::stat(parents[g].c_str(), &st) ? errno == ENOENT || errno == ENOTDIR : !S_ISDIR(st.st_mode)) {
      // A nonzero return from one cancels (INPUT_SKIPPED, zpfm.h).
      for (const auto &leaf : leaves[g])
        if (cb && cb->event &&
            cb->event(cb->read.user, ZPFM_UPDATE_INPUT_SKIPPED, (parents[g] + "/" + leaf).c_str(),
                      ZPFM_ERR_NOT_FOUND))
          return ZPFM_ERR_ABORTED;
      keep(move ? ZPFM_COMPLETED_SOURCES_RETAINED : ZPFM_COMPLETED_WITH_OMISSIONS);
      continue;
    }
    std::vector<const char *> names;
    for (const auto &leaf : leaves[g])
      names.push_back(leaf.c_str());
    const int64_t flags = move && !retained ? ZPFM_TRANSFER_MOVE : 0;
    const auto r = zpf_transfer_ask(parents[g].c_str(), run.path, names.data(),
                                    static_cast<int64_t>(names.size()), flags, 0, cb, ask, user);
    if (r < ZPFM_OK)
      return r;
    keep(r);
  }
  return outcome;
}

} // namespace
extern "C" int64_t zpf_transfer_run(const ZpfTransferRun *run, const ZpfmUpdateCallbacks *cb,
                                    ZpfTransferAskFn ask, void *user) {
  if (!run || run->struct_size != sizeof(*run) || !run->items || run->count < 1 || run->count > UINT32_MAX ||
      (run->flags & ~(ZPFM_TRANSFER_MOVE | ZPFM_TRANSFER_REPLACE | ZPFM_TRANSFER_OWN_NAMES)) ||
      !mutationCallbacks(cb) ||
      (run->kind != ZPF_TARGET_FOLDER && run->kind != ZPF_TARGET_NAME && run->kind != ZPF_TARGET_ARCHIVE &&
       run->kind != ZPF_TARGET_OTHER_PANEL) ||
      (!run->destination && (!run->path || run->path[0] != '/')))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < run->count; ++i)
    if (!run->items[i])
      return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const bool move = run->flags & ZPFM_TRANSFER_MOVE;
    OwnedIdentity typed, typedSource;
    const ZpfOperationIdentity *source = run->source;
    // A source folder given by its path inside an archive (a view an engine
    // loaded as a library opened, which has no identity) is opened as one.
    if (!source && run->directory && !runFolder(run->directory) && runInFile(run->directory)) {
      if (const auto r = runOpenView(run->directory, cb, typedSource))
        return zpf::close_operation(cb, r);
      source = typedSource.p;
    }
    const ZpfOperationIdentity *destination = run->destination;
    // Items of a folder on disk named by paths below it (Flat View, Tree view)
    // arrive under their own names, as upstream's: taken as paths. One to a
    // new path keeps to its own way below.
    std::vector<std::string> below;
    std::vector<const char *> belowItems;
    if (!source && run->directory && (destination || run->kind != ZPF_TARGET_NAME) &&
        std::any_of(run->items, run->items + run->count,
                    [](const char *item) { return std::strchr(item, '/') != nullptr; }) &&
        runFolder(run->directory)) {
      try {
        below = flatNames(run->directory, run->items, run->count, cb);
      } catch (int64_t r) {
        return zpf::close_operation(cb, r);
      }
      for (auto &item : below)
        item = (fs::path(run->directory) / item).string();
      for (const auto &item : below)
        belowItems.push_back(item.c_str());
    }
    const bool paths = !source && (!run->directory || !below.empty());
    const auto items = below.empty() ? run->items : belowItems.data();
    const int64_t count = below.empty() ? run->count : int64_t(below.size());
    // A nested archive's private copy changes only through its level: no
    // destination by its path there, said, nothing copied.
    if (!destination && zpf::private_stage(run->path)) {
      runOpenFailure(cb, ZPFM_ERR_NOT_SUPPORTED, 0, run->path, run->path);
      return zpf::close_operation(cb, ZPFM_ERR_NOT_SUPPORTED);
    }
    if (destination && run->kind == ZPF_TARGET_OTHER_PANEL) {
      if (const auto r = runOpenBelow(*destination, run->path, cb, typed))
        return zpf::close_operation(cb, r);
      if (typed.p)
        destination = typed.p;
    } else if (!destination && run->kind == ZPF_TARGET_ARCHIVE) {
      if (const auto r = runOpenArchive(run->path, cb, typed))
        return zpf::close_operation(cb, r);
      destination = typed.p;
    } else if (!destination && run->kind == ZPF_TARGET_OTHER_PANEL && !runFolder(run->path) &&
               runInFile(run->path)) {
      // A panel's folder inside an archive given by its path (no identity);
      // a FOLDER that is a file is refused below.
      if (const auto r = runOpenView(run->path, cb, typed))
        return zpf::close_operation(cb, r);
      destination = typed.p;
    }
    // A folder that has gone since the dialog: said, nothing copied.
    if (!source && run->directory && !runFolder(run->directory))
      return runMissing(cb, run->directory);
    if (!destination) {
      const std::string to = run->path;
      const std::string folder = run->kind == ZPF_TARGET_NAME
                                     ? (to.find_last_of('/') ? to.substr(0, to.find_last_of('/')) : "/")
                                     : to;
      if (!runFolder(folder))
        return runMissing(cb, folder);
    }
    // Into an archive, items of the same names are replaced without a
    // question, as upstream's Add action replaces them.
    const int64_t flags = (move ? ZPFM_TRANSFER_MOVE : 0) |
                          (destination || (run->flags & ZPFM_TRANSFER_REPLACE) ? ZPFM_TRANSFER_REPLACE : 0) |
                          (run->flags & ZPFM_TRANSFER_OWN_NAMES);
    // Items under their own names come out of an archive into a folder only.
    if ((flags & ZPFM_TRANSFER_OWN_NAMES) && (!source || destination))
      return ZPFM_ERR_INVALID_ARG;
    if (paths)
      return destination
                 ? mutationTransfer(nullptr, nullptr, destination, run->path, items, count, flags, cb, true)
                 : runPathsIntoFolder(*run, items, count, cb, ask, user);
    if (destination)
      return zpf_operation_mutation_transfer(source, run->directory, destination, run->path, run->items,
                                             run->count, flags, cb);
    if (source)
      return zpf_operation_transfer_ask(source, run->directory, nullptr, run->path, run->items, run->count,
                                        flags, cb, ask, user);
    // One item to a new path: its own folder is the source (a Flat View item
    // lies in a subfolder).
    if (run->kind == ZPF_TARGET_NAME) {
      if (run->count != 1)
        return ZPFM_ERR_INVALID_ARG;
      const std::string item = run->items[0];
      const auto slash = item.find_last_of('/');
      const std::string folder = slash == std::string::npos
                                     ? run->directory
                                     : std::string(run->directory) + "/" + item.substr(0, slash);
      const std::string leaf = slash == std::string::npos ? item : item.substr(slash + 1);
      const char *name = leaf.c_str();
      return zpf_transfer_ask(folder.c_str(), run->path, &name, 1, flags | ZPFM_TRANSFER_TO_NAME, 0, cb, ask,
                              user);
    }
    return zpf_transfer_ask(run->directory, run->path, run->items, run->count, flags, 0, cb, ask, user);
  });
}
