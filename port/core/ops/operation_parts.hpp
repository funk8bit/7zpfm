// What the core's operation units share: the operation state and its
// callbacks, the stages, the extraction writer, and each function and
// variable one unit defines and another uses, declared here and defined
// once, in namespace zpf_parts. The units: transfer_zpfm.cpp (copies, moves
// and what the others build on), archive_run_zpfm.cpp, checksum_zpfm.cpp,
// extract_run_zpfm.cpp, operation_read_zpfm.cpp and
// operation_mutation_zpfm.cpp.
#pragma once
#include "../os/ustring_text.hpp"
#include "../../abi/archive/zpfm_test_progress.h"
#include "../models/text.hpp"
#include "../models/compress_caps.hpp"
#include "../models/zpfm_kv.hpp"
#include "../../abi/archive/zpfm_memory.h"
#include "zpf_folder.h"
#include "volume_failure.hpp"
#include "auto_name.hpp"
#include "commit_failure.hpp"
#include "operation_end.hpp"
#include "../../abi/transfer/zpfm_transfer_ask.h"
#include "../../abi/flat/zpfm_flat.h"
#include "../os/folder_walk.hpp"
#include "../upstream/agent_hooks.hpp"
#include "archive_scan.hpp"
#include "archive_identity.hpp"
#include "../../abi/archive/zpfm_operation_read.h"
#include "archive_names.hpp"
#include "password_retry.hpp"
#include <cstdlib>
#include <mutex>
#include "io_buffer.hpp"
#include <cwchar>
#include <set>
#include <deque>
#include <charconv>
#include <unordered_set>
#include <map>
#include <string_view>
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_open.h"
#include "../../abi/checksum/zpfm_checksum.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/Agent.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/WorkDir.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/SetProperties.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Agent/IFolderArchive.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../../../vendor/7zip/CPP/Common/StringConvert.h"
#include "../../../vendor/7zip/CPP/7zip/IPassword.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariant.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/HashCalc.h"
#include "../../../vendor/7zip/CPP/7zip/Common/FileStreams.h"
#include "../../../vendor/7zip/CPP/Common/Wildcard.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/ExtractingFilePath.h"
#include "../../../vendor/7zip/CPP/Windows/System.h"
#include <cstring>
#include <functional>
#include <filesystem>
#include <algorithm>
#include <memory>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "../os/native_stat.hpp"
#include "../os/native_io.hpp"
#include "../os/system_result.hpp"
#include "exception_barrier.hpp"
#include <exception>
#include "../os/quarantine.hpp"
#include "destination_stage.hpp"
#include "../../abi/extract/zpfm_extract_run.h"
#include <optional>
#include <tuple>
#include <iterator>
#include "../../../vendor/7zip/CPP/7zip/Common/MultiOutStream.h"

#include "../models/volume_sizes.hpp"

namespace fs = std::filesystem;
namespace zpf_parts {
// Defined in transfer_zpfm.cpp.
extern std::recursive_mutex archiveMutationMutex;
using zpf::utf8;
using zpf::wide;
struct ReplaceStage;
// A failure an operation listed and went on past: the event's kind
// (ZPFM_UPDATE_ERROR, ZPFM_UPDATE_ENCRYPTED_ERROR or ZPFM_UPDATE_MESSAGE),
// its path or message, and its result.
struct Failure {
  std::string path;
  int64_t result;
  int64_t kind = ZPFM_UPDATE_ERROR;
};
// Defined in transfer_zpfm.cpp.
bool encryptedFailure(const std::vector<Failure> &failures);
// The archive an Extract or a Test of archives on disk is at: its path is
// listed once, before its first failing item, as upstream's
// Add_ArchiveName_Error lists it (ExtractCallback.cpp). Set on the operation's
// thread for the archive (ArchiveRowScope); every State made meanwhile shares it.
struct ArchiveRow {
  std::string path;
  bool listed = false;
};
// Defined in transfer_zpfm.cpp.
extern thread_local ArchiveRow *currentArchiveRow;
struct ArchiveRowScope {
  ArchiveRow *saved = currentArchiveRow;
  explicit ArchiveRowScope(ArchiveRow &row) { currentArchiveRow = &row; }
  ~ArchiveRowScope() { currentArchiveRow = saved; }
  ArchiveRowScope(const ArchiveRowScope &) = delete;
  ArchiveRowScope &operator=(const ArchiveRowScope &) = delete;
};
// Defined in transfer_zpfm.cpp.
extern thread_local ZpfArchiveProgressFn installedObserver;
extern thread_local void *installedObserverUser;
struct State {
  const ZpfmReadCallbacks *cb;
  const ZpfmUpdateCallbacks *update = nullptr;
  // Where a filesystem copy makes the files that replace others (copyTree).
  ReplaceStage *replacing = nullptr;
  // A move on one filesystem renames its items (renameItem).
  bool renaming = false;
  // A private stage the copy's sources may hold, never copied (copyTree).
  const struct stat *privateFolder = nullptr;
  ZpfArchiveProgressFn observer = installedObserver;
  void *observerUser = installedObserverUser;
  // The observer installed on the operation's thread, which makes the State:
  // upstream's threads that call notify have none installed on theirs.
  ZpfArchiveProgressFn installed = installedObserver;
  ArchiveRow *archiveRow = currentArchiveRow;
  ZpfArchiveProgress counters{-1, -1, -1, -1, -1, -1};
  // What a Test read, for upstream's summary of it: the folders and files,
  // their size, the alternate streams and theirs, and the first file.
  UInt64 testedFolders = 0, testedFiles = 0, testedSize = 0, testedStreams = 0, testedStreamsSize = 0;
  std::string firstTested{};
  bool committing = false;
  // Upstream calls the port's callbacks from its own threads too, while the
  // operation's thread calls others: a multithreaded Zip update's coder
  // threads report progress (CMtProgressMixer2), a 7z repack's decoder thread
  // reports items, a multithreaded coder's or decoder's threads report sizes
  // (MtCoder.c, MtDec.c). Each callback of Update and Extract holds this while
  // it reads or changes the State and calls the frontend, so no two run at
  // once, as upstream's own window takes its lock in each (CProgressSync).
  std::recursive_mutex calls{};
  static int64_t counter(UInt64 n) { return (int64_t)std::min<UInt64>(n, INT64_MAX); }
  HRESULT notify() {
    if (!committing) {
      counters.total = progressTotal;
      counters.completed = progressDone;
    }
    // The installed observer hears only of sizes: a State that has none (one
    // that opens or publishes around the one that extracts) leaves the last
    // ones shown, as upstream's Set_Ratio keeps them.
    if (observer == installed && counters.input < 0 && counters.output < 0)
      return S_OK;
    return observer && observer(observerUser, &counters) ? fail(E_ABORT) : S_OK;
  }
  HRESULT event(int64_t kind, const wchar_t *path = L"", int64_t result = ZPFM_OK) {
    return event(kind, utf8(path), result);
  }
  // What a progress window lists or shows (a failure, a message, data after
  // an archive's end, an input left out, the item it is at) crosses at most
  // kArchiveTextMax bytes
  // (DIVERGENCES.md); a path the frontend acts on is never cut.
  static bool listed(int64_t kind) {
    return kind == ZPFM_UPDATE_ERROR || kind == ZPFM_UPDATE_ITEM_ERROR ||
           kind == ZPFM_UPDATE_ENCRYPTED_ERROR || kind == ZPFM_UPDATE_MESSAGE ||
           kind == ZPFM_UPDATE_DATA_AFTER_END || kind == ZPFM_UPDATE_INPUT_SKIPPED ||
           kind == ZPFM_UPDATE_ITEM;
  }
  HRESULT event(int64_t kind, const std::string &path, int64_t result) {
    if (kind == ZPFM_UPDATE_COMMIT_BEGIN)
      committing = true;
    if (update && update->event) {
      // The text crosses as it is, uncopied, unless a listed one is cut. Its
      // pointer is the receiver's for the call only, as it always was.
      std::string cut;
      if (listed(kind) && path.size() > zpf::kArchiveTextMax)
        cut = zpf::archive_text(path);
      const auto r = update->event(update->read.user, kind, (cut.empty() ? path : cut).c_str(), result);
      if (r && kind != ZPFM_UPDATE_ERROR && kind != ZPFM_UPDATE_ITEM_ERROR &&
          kind != ZPFM_UPDATE_ENCRYPTED_ERROR && kind != ZPFM_UPDATE_COMMITTED)
        return fail(E_ABORT);
    }
    return S_OK;
  }
  HRESULT diagnostic(const wchar_t *path, HRESULT h = E_FAIL, int64_t kind = ZPFM_UPDATE_ERROR) noexcept {
    if (h == S_OK)
      h = E_FAIL;
    try {
      event(kind, path, zpf_map_hresult(h));
    } catch (...) {
      return caught();
    }
    return fail(h);
  }
  // Inputs that cannot be listed or opened are handled as upstream's file
  // manager does. Archive updates (creation, copies into an archive) leave out
  // both (skipUnreadable). A filesystem copy or a hash leaves out a directory it
  // cannot list; a copy stops at a file it cannot open, a hash leaves it out.
  // Either way the reason is the input's error, never a write failure.
  bool skipUnreadable = false;
  // A filesystem copy staged for an archive follows links as the archive's
  // update follows them, from the folder the inputs are named from
  // (zpf::leads_back); without it links are copied as links.
  const fs::path *followFrom = nullptr;
  // Add to Archive: upstream's update messages as 7zG shows them, without the
  // "Error: " the file manager's agent puts before them for a copy into an
  // archive (CAgentFolder::CommonUpdateOperation, AgentOut.cpp hunk 7).
  bool addMessages = false;
  std::vector<std::string> skipped{};
  // Inputs reported as left out: each is reported once, whichever check (the
  // port's or upstream's scan) finds it first.
  std::set<std::string> reportedSkips{};
  // A filesystem input left out, with errno's reason (or the result given);
  // the operation goes on. Out of memory is never a reason to leave one out:
  // it ends the operation (os::ends_on_out_of_memory), whichever caller met it.
  HRESULT skipResult(const std::string &path, int64_t result) {
    if (result == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (!reportedSkips.insert(path).second)
      return S_OK;
    skipped.push_back(path);
    return event(ZPFM_UPDATE_INPUT_SKIPPED, path, result);
  }
  HRESULT skip(const std::string &path, int error) { return skipResult(path, zpf::read_result(error)); }
  // A filesystem input that stops the operation: names it, returns the reason.
  int64_t stop(const std::string &path, int error) {
    const auto reason = zpf::read_result(error);
    if (sourceFailure == ZPFM_OK)
      sourceFailure = reason;
    event(ZPFM_UPDATE_ERROR, path, reason);
    return reason;
  }
  int64_t sourceFailure = ZPFM_OK;
  // A destination that could not be written, named as upstream names it (the
  // path and the system's reason): listed, and it stops the operation.
  int64_t unwritable(const std::string &path, int error) {
    const auto reason = zpf::write_result(error);
    event(ZPFM_UPDATE_ERROR, path, reason);
    return reason;
  }
  // A source whose quarantine cannot be read stops, naming it (quarantine.hpp).
  int64_t unmarked(const std::string &path, int error) {
    const auto reason = zpf::read_result(error);
    event(ZPFM_UPDATE_MESSAGE, zpf::quarantine_failure_text(error, path), reason);
    return reason;
  }
  // A folder that could not be made, in upstream's words; it stops too.
  int64_t uncreatable(const std::string &path, int error) {
    const auto reason = zpf::write_result(error);
    event(ZPFM_UPDATE_MESSAGE, zpf::user_text()(ZPF_TEXT("Cannot create folder")) + " : " + path, reason);
    return reason;
  }
  // Test and extraction go on past a failing item or archive, as upstream's
  // do: each one is reported (an ERROR event with its path) and kept, in order.
  std::vector<Failure> failures{};
  // Volumes listed as failures (volumeFailure): an archive whose volume was
  // listed is not listed again.
  int volumesNamed = 0;
  void itemFailure(const std::string &path, int64_t reason, int64_t kind = ZPFM_UPDATE_ERROR) {
    // An item's failure (its own kind, or a message for a result without
    // words) follows the archive's path; any other names its archive itself.
    if (archiveRow && !archiveRow->listed && kind != ZPFM_UPDATE_ERROR) {
      archiveRow->listed = true;
      event(ZPFM_UPDATE_MESSAGE, archiveRow->path, ZPFM_OK);
    }
    failures.push_back({zpf::archive_text(path), reason, kind});
    event(kind, path, reason);
  }
  // The item the operation is at (ZPFM_UPDATE_ITEM), a folder's ending in '/'
  // (made in folderAt, its room kept from item to item).
  HRESULT at(const std::string &path, bool folder, int64_t step) {
    if (!folder)
      return event(ZPFM_UPDATE_ITEM, path, step);
    folderAt.assign(path).push_back('/');
    return event(ZPFM_UPDATE_ITEM, folderAt, step);
  }
  std::string folderAt{};
  // The archive is in place: the status and the item are cleared, as
  // upstream's MoveArc_Finish clears them. Past the commit, nothing cancels.
  void moved() noexcept {
    if (update && update->event)
      update->event(update->read.user, ZPFM_UPDATE_ITEM, "", ZPFM_STEP_BLANK);
  }
  // The archive at path is in place, said with text made before the commit:
  // nothing here can fail, so a caller learns of every archive changed.
  void committed(const char *path) noexcept {
    if (update && update->event)
      update->event(update->read.user, ZPFM_UPDATE_COMMITTED, path, ZPFM_OK);
  }
  // A volume left in place by a publication that stopped, said as committed
  // says an archive.
  void incomplete(const char *path, int64_t result) noexcept {
    if (update && update->event)
      update->event(update->read.user, ZPF_ARCHIVE_VOLUME_INCOMPLETE, path, result);
  }
  // An archive on disk is done with, whatever its result: the item is
  // cleared, as upstream's ExtractResult clears it (Extract.cpp calls it
  // after each archive); nothing cancels there.
  struct ArchiveDone {
    State &state;
    ~ArchiveDone() {
      if (state.update && state.update->event)
        state.update->event(state.update->read.user, ZPFM_UPDATE_ITEM, "", ZPFM_STEP_PATH);
    }
  };
  // A whole message that names its item, shown as it is; counted the same way.
  void message(const std::string &text, int64_t reason) {
    failures.push_back({zpf::archive_text(text), reason, ZPFM_UPDATE_MESSAGE});
    event(ZPFM_UPDATE_MESSAGE, text, reason);
  }
  static int64_t sourceResult(HRESULT h) {
    const HRESULT errnoFacility = (HRESULT)(0x80000000u | (MY_FACILITY_WRes << 16));
    if ((h & (HRESULT)0xFFFF0000u) == errnoFacility)
      return zpf::read_result(h & 0xFFFF);
    return h == E_ABORT ? ZPFM_ERR_ABORTED : ZPFM_ERR_READ;
  }
  HRESULT unreadable(const wchar_t *path, HRESULT h) {
    const auto reason = sourceResult(h);
    if (!skipUnreadable)
      return readFailure(path, h);
    if (reason == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc(); // as skipResult
    if (!reportedSkips.insert(utf8(path)).second)
      return S_OK;
    skipped.push_back(utf8(path));
    return event(ZPF_ARCHIVE_INPUT_SKIPPED, path, reason);
  }
  HRESULT readFailure(const wchar_t *path, HRESULT h) {
    if (h == S_OK)
      h = E_FAIL;
    if (sourceFailure == ZPFM_OK)
      sourceFailure = sourceResult(h);
    event(ZPFM_UPDATE_ERROR, path, sourceResult(h));
    return fail(h);
  }
  std::string password{};
  bool hasPassword = false;
  HRESULT error = S_OK;
  int64_t integrity = ZPFM_OK;
  HRESULT fail(HRESULT h = E_FAIL) {
    if (error == S_OK)
      error = h;
    return h;
  }
  // The port's COM methods are throw(): upstream calls them, and an exception
  // leaving one ends the process. Each catches its own and returns this: the
  // first exception is kept and upstream stops on the HRESULT. The operation
  // rethrows it once upstream returns, so it reports its own reason.
  std::exception_ptr thrown{};
  HRESULT caught() noexcept {
    // A callback's handler runs after its hold on calls has ended.
    const std::lock_guard<std::recursive_mutex> hold(calls);
    if (!thrown)
      thrown = std::current_exception();
    return fail(zpf::com_exception());
  }
  void rethrow() const {
    if (thrown)
      std::rethrow_exception(thrown);
  }
  HRESULT getPassword(BSTR *out) noexcept {
    try {
      if (!hasPassword) {
        const char *s = nullptr;
        if (!cb || !cb->password)
          return E_NOTIMPL;
        if (cb->password(cb->user, &s) != ZPFM_OK)
          return E_ABORT;
        if (!s)
          return E_INVALIDARG;
        password = s;
        hasPassword = true;
      }
      return StringToBstr(wide(password), out);
    } catch (...) {
      return caught();
    }
  }
  int64_t progressTotal = -1, progressDone = -1;
  // A cancellation check has no new counters. Repeat the last snapshot rather
  // than inventing zero bytes between real IProgress notifications.
  HRESULT poll() {
    if (error != S_OK)
      return error;
    // While the archive is moved into place the bar stays where the update
    // left it, as upstream's shows the move in its status alone
    // (UpdateCallbackGUI2.cpp MoveArc_UpdateStatus).
    const int64_t total = committing ? counters.total : progressTotal;
    const int64_t done = committing ? counters.completed : progressDone;
    if (cb && cb->progress && cb->progress(cb->user, counters.files_total, total, counters.files, done))
      return fail(E_ABORT);
    return notify();
  }
  HRESULT poll(UInt64 total) {
    progressTotal = (int64_t)std::min<UInt64>(total, INT64_MAX);
    return poll();
  }
  HRESULT poll(UInt64 total, UInt64 done) {
    progressDone = (int64_t)std::min<UInt64>(done, INT64_MAX);
    return poll(total);
  }
  // Filesystems holding files published without their own sync.
  zpf::FilesystemSync published{};
};
// Defined in transfer_zpfm.cpp.
extern thread_local bool memorySeveralArchives;
struct SeveralArchives {
  bool previous = memorySeveralArchives;
  explicit SeveralArchives(bool several) { memorySeveralArchives = several; }
  ~SeveralArchives() { memorySeveralArchives = previous; }
  SeveralArchives(const SeveralArchives &) = delete;
  SeveralArchives &operator=(const SeveralArchives &) = delete;
};
Z7_CLASS_IMP_COM_7(Extract, IFolderOperationsExtractCallback, IFolderArchiveExtractCallback,
                   IFolderArchiveExtractCallback2, IFolderExtractToStreamCallback, ICryptoGetTextPassword,
                   IArchiveRequestMemoryUseCallback, ICompressProgressInfo)
Z7_IFACE_COM7_IMP(IProgress)
public:
State *state;
UInt64 total = 0;
bool isFolder = false;
// Failing items are reported as prefix + item path and the operation goes on.
bool testing = false;
std::string prefix, item;
// The archive path of the file being written, from its PrepareOperation to
// its result: the file a write that failed left partial.
std::string writing;
// Set to hash members as streams, as upstream's file manager hashes an
// archive selection: nothing is written, and each member hashed whole is
// passed to hashed with its path.
CHashBundle *hashes = nullptr;
std::function<void(const std::string &, bool)> hashed;
// Its name as text, and as stored, which the sum of names hashes (half of a
// surrogate pair included, as upstream hashes it).
std::string member;
UString stored;
bool streaming = false;
// The item is an alternate stream (kpidIsAltStream), counted apart from files
// as upstream counts it.
bool altStream = false;
// The archive being read, for a memory request.
std::string archive;
// A Test in an archive view (testFolder): items are named without a step.
bool panel = false;
int64_t step(Int32 mode) const;
// Upstream's messages name the output path. While staging, the private stage
// is shown as the place the item is published to.
std::string stagePrefix, shownPrefix;
std::string shown(const wchar_t *p) const {
  auto text = utf8(p);
  if (!stagePrefix.empty())
    for (auto at = text.find(stagePrefix); at != std::string::npos;
         at = text.find(stagePrefix, at + shownPrefix.size()))
      text.replace(at, stagePrefix.size(), shownPrefix);
  return text;
}
// The paths upstream writes items at (in the stage) that it skipped while
// staging because an earlier item already holds their name on the
// destination filesystem.
std::vector<std::string> twins;
};
class Update final : public IFolderArchiveUpdateCallback,
                     public IFolderArchiveUpdateCallback2,
                     public IFolderScanProgress,
                     public ICryptoGetTextPassword,
                     public ICryptoGetTextPassword2,
                     public IArchiveOpenCallback,
                     public IFolderArchiveUpdateCallback_MoveArc,
                     public ICompressProgressInfo,
                     public CMyUnknownImp {
  Z7_COM_UNKNOWN_IMP_8(IFolderArchiveUpdateCallback, IFolderArchiveUpdateCallback2, IFolderScanProgress,
                       ICryptoGetTextPassword, ICryptoGetTextPassword2, IArchiveOpenCallback,
                       IFolderArchiveUpdateCallback_MoveArc, ICompressProgressInfo)
  Z7_IFACE_COM7_IMP(IFolderArchiveUpdateCallback)
  Z7_IFACE_COM7_IMP(IFolderArchiveUpdateCallback2)
  Z7_IFACE_COM7_IMP(IFolderScanProgress)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword)
  Z7_IFACE_COM7_IMP(ICryptoGetTextPassword2)
  Z7_IFACE_COM7_IMP(IArchiveOpenCallback)
  Z7_IFACE_COM7_IMP(IFolderArchiveUpdateCallback_MoveArc)
  Z7_IFACE_COM7_IMP(ICompressProgressInfo)
  Z7_IFACE_COM7_IMP(IProgress)
public:
  State *state;
  UInt64 total = 0;
};
// Defined in transfer_zpfm.cpp.
int64_t openProgress(void *p, int64_t tf, int64_t tb, int64_t cf, int64_t cb);
int64_t openPassword(void *p, const char **out);
void check(HRESULT h);
void watchVolumes(const ZpfmFolder *folder);
int64_t volumeFailure(State &state, const ZpfmFolder *folder, HRESULT stopped);
void checkResult(int64_t r);
void check(HRESULT h, const State &state);
int64_t reportCommit(State &state, int64_t thrown, const fs::path &stage = {}, const std::string &shown = {});
void checkCommit(HRESULT h, State &state);
void checkInputsClosed(ZpfArchiveScan &scan, State &state);
struct Context {
  ZpfmCtx *p = nullptr;
  ~Context() {
    if (p)
      zpfm_close(p);
  }
};
// One pass over a folder's NAME values. Archive contents control the item
// count, so resolving each requested name by rescanning would be quadratic.
// Duplicate names are recorded as the index is built. Ordered containers keep
// lookups logarithmic even for crafted names; an unseeded hash index can be
// driven into collisions that make it quadratic again.
struct FolderNames {
  std::map<std::string, UInt32> index; // first item with each name
  // A name held more than once: the items after the first, read once, so
  // finding every item of each name selected stays linear.
  std::map<std::string, std::vector<UInt32>> duplicates;
  std::vector<std::string> names; // by item
  UInt32 count = 0;
  explicit FolderNames(ZpfmFolder *folder) {
    check(folder->Folder->GetNumberOfItems(&count));
    names.resize(count);
    std::string text;
    for (UInt32 i = 0; i < count; ++i) {
      ZpfmProp p{};
      const auto r = zpf_item_prop(folder, i, ZPFM_ITEM_PROP_NAME, &p, text);
      if (r != ZPFM_OK)
        throw r;
      if (p.kind != ZPFM_KIND_STR)
        continue;
      names[i] = p.v.str;
      if (!index.emplace(p.v.str, i).second)
        duplicates[p.v.str].push_back(i);
    }
  }
  // Every item with the name (an archive can hold one name twice).
  int64_t findAll(const std::string &name, std::vector<UInt32> &items) const {
    const auto found = index.find(name);
    if (found == index.end())
      return ZPFM_ERR_NOT_FOUND;
    items.push_back(found->second);
    const auto more = duplicates.find(name);
    if (more != duplicates.end())
      items.insert(items.end(), more->second.begin(), more->second.end());
    return ZPFM_OK;
  }
  // ZPFM_OK with the item, ZPFM_ERR_NOT_FOUND, or ZPFM_ERR_DUPLICATE_NAME
  // when the name is held twice: operations name items, not rows.
  int64_t find(const std::string &name, UInt32 &item) const {
    const auto found = index.find(name);
    if (found == index.end())
      return ZPFM_ERR_NOT_FOUND;
    if (duplicates.count(name))
      return ZPFM_ERR_DUPLICATE_NAME;
    item = found->second;
    return ZPFM_OK;
  }
};
// What a folder row of a flat archive view holds, found by index (upstream's
// GetRealIndices with the folder's sub-items): an item whose folder path is
// 4,096 characters or longer is named by another placeholder than its
// folder's ([LONG_PATH_DIR_n], CAgentFolder::GetPrefix), so no name prefix
// finds it. The rows by archive index are read once.
struct FlatContents {
  CAgentFolder *agent = nullptr;
  std::vector<int64_t> rowOf; // by archive index; -1 for no row
  explicit FlatContents(ZpfmFolder *folder) {
    CMyComPtr<IArchiveFolderInternal> internal;
    check(folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
    if (internal)
      check(internal->GetAgentFolder(&agent));
    if (!agent || !agent->_agentSpec || !agent->_flatMode)
      throw ZPFM_ERR_NOT_SUPPORTED;
    UInt32 items = 0, rows = 0;
    check(agent->_agentSpec->GetArchive()->GetNumberOfItems(&items));
    check(folder->Folder->GetNumberOfItems(&rows));
    rowOf.assign(items, -1);
    for (UInt32 i = 0; i < rows; ++i) {
      const int real = agent->GetRealIndex(i);
      if (real >= 0 && UInt32(real) < items)
        rowOf[size_t(real)] = i;
    }
  }
  // Appends the rows below row (a folder's; nothing for a file).
  void below(UInt32 row, std::vector<UInt32> &out) const {
    CUIntVector real;
    agent->GetRealIndices(&row, 1, false, true, real);
    const int self = agent->GetRealIndex(row);
    for (unsigned i = 0; i < real.Size(); ++i)
      if (int(real[i]) != self && real[i] < rowOf.size() && rowOf[real[i]] >= 0)
        out.push_back(UInt32(rowOf[real[i]]));
  }
};
// Defined with extraction (extract_run_zpfm.cpp).
int extractRoot(const fs::path &path, const ZpfmUpdateCallbacks *report = nullptr);
void removeStage(zpf::DestinationStage &stage, State &state);
// A private stage in the folder holding a file: an archive to change, an
// archive data is added to, or a file to make. It is on that file's
// filesystem, so a result is put in place by rename, and a process that ends
// early leaves its data only in a stage, which a later operation in the
// folder removes (zpf::DestinationStage). A folder that cannot be used is
// named with the reason.
struct FolderStage {
  struct Folder {
    int fd;
    explicit Folder(int f) : fd(f) {}
    ~Folder() { ::close(fd); }
    Folder(const Folder &) = delete;
  } folder;
  zpf::DestinationStage stage;
  FolderStage(const fs::path &dir, const ZpfmUpdateCallbacks *report)
      : FolderStage(resolved(dir), report, 0) {}

private:
  // The folder the file is in, links on the way resolved, as the file's own
  // path resolves them; the stage is then opened one part at a time. Out of
  // memory resolving them ends the operation: never the folder unresolved.
  static fs::path resolved(const fs::path &dir) {
    std::error_code failed;
    auto real = zpf::os::canonical(dir, failed);
    zpf::os::ends_on_out_of_memory(failed);
    return failed ? dir : real;
  }
  FolderStage(const fs::path &dir, const ZpfmUpdateCallbacks *report, int)
      : folder(extractRoot(dir, report)), stage(folder.fd, dir, report) {}
};
// The private stage of a nested archive's copy (NestedLevel), in the system
// temporary folder as upstream's temp folder is.
struct Stage;
// The stages that exist. Those still held as the process exits (a frontend
// showing a nested archive as it quits frees no identity) are removed then,
// as 7zFM's panels delete their temporary files as they close; one left for
// recovery stays. Never freed: a stage destroyed later still finds it.
struct Stages {
  std::mutex lock;
  std::set<Stage *> live;
};
Stages &stages();
struct Stage {
  fs::path path;                 // Canonical private staging root supports macOS symlinked TMPDIR.
  bool keep = false;             // left in place for recovery, as upstream leaves its temp file
  Stage(const Stage &) = delete; // registered by its address
  Stage &operator=(const Stage &) = delete;
  Stage() {
    std::string s = (zpf::os::canonical(zpf::os::temp_directory_path()) / "zpf-transfer-XXXXXX").string();
    if (zpf::os::mkdtemp(s))
      throw zpf::write_result(errno);
    try {
      path = s;
      std::lock_guard<std::mutex> hold(stages().lock);
      stages().live.insert(this);
    } catch (...) {
      zpf::remove_tree(s.c_str(), true);
      throw;
    }
  }
  // Archive modes can take owner access from staged folders; it is given
  // back first. Best effort here.
  ~Stage() {
    {
      std::lock_guard<std::mutex> hold(stages().lock);
      stages().live.erase(this);
    }
    if (!keep)
      zpf::remove_tree(path.c_str(), true);
  }
};
// A nested archive's private copy, as upstream's temp file. While a panel
// shows the level (holders), changes made inside it change only this copy
// (modified) until the level is left and the copy is written into the parent.
// A change to a level nobody holds is written up through its parents at once;
// one declined on leaving (discarded) makes later changes fail. The copy lives
// as long as an identity of the level does.
struct NestedLevel {
  Stage stage;
  int holders = 0;
  bool modified = false;
  bool discarded = false;
};
// Defined in transfer_zpfm.cpp.
std::shared_ptr<NestedLevel> nestedLevel(const ZpfOperationIdentity &id);
std::string levelPath(const ZpfOperationIdentity &id);
fs::path physicalContainer(fs::path p);
bool reducedTreePath(const CProxyArc2 &proxy);
bool zpf_agent_addressable(CAgent &agent);
zpf::Quarantine operationQuarantine(const ZpfOperationIdentity &id, State &state);
bool within(const fs::path &p, const fs::path &root);
using HardLinkCopies = std::map<std::pair<dev_t, ino_t>, ZpfArchiveIdentity>;
// Defined in transfer_zpfm.cpp.
void unsetMetadata(State &state, const char *message, int error, const fs::path &shown);
// The per-item collision question of this thread's filesystem copy or move
// (zpf_transfer_ask); null without an ask callback.
struct TransferAsk {
  ZpfTransferAskFn fn;
  void *user;
  bool move;
};
// Defined in transfer_zpfm.cpp.
extern thread_local TransferAsk *transferAsk;
// What a walk keeps for its life (copyTree, DiskTransfer::relocate,
// ExtractWriter's place and count), level by level below where it started:
// the level's names, read into the room the last folder there left
// (list_names writes over the strings it holds); the paths of the item it is
// at, made in room kept the same way; and the next name it takes. The levels
// are a deque: one added deeper never moves one in use. Nothing in them is
// handed out past the call it is passed to.
// ponytail: each level keeps the room of its largest folder until the walk
// ends; a walk that meets one huge folder holds its names until then.
struct WalkLevel {
  std::vector<std::string> names;
  fs::path from, to;
  size_t next = 0;
};
struct Walk {
  std::deque<WalkLevel> levels;
  // A quarantine value read for each item made (copyTree, ExtractWriter).
  std::string value;
  WalkLevel &at(size_t depth) {
    if (depth >= levels.size())
      levels.resize(depth + 1);
    return levels[depth];
  }
};
void copyTree(const fs::path &from, const fs::path &to, State &state, bool replace,
              const zpf::Quarantine &quarantine, bool links = false, HardLinkCopies *hardLinks = nullptr);
struct SourceEntry {
  fs::path path;
  struct stat info;
  fs::path link;
  // With links followed: a followed link, with what it leads to as it was
  // (target); and an entry reached through a followed link (throughLink),
  // which a deletion of sources keeps.
  bool followed = false, throughLink = false;
  struct stat target{};
  // The entry's own kind: a followed link's is what it leads to.
  const struct stat &kind() const { return followed ? target : info; }
};
// Defined in transfer_zpfm.cpp.
bool snapshot(const fs::path &p, std::vector<SourceEntry> &entries, bool keepUnlisted = false,
              bool listed = false, const fs::path *followFrom = nullptr, bool throughLink = false,
              std::vector<std::string> *mounts = nullptr);
void reportMounts(State &state, const std::vector<std::string> &mounts);
bool examined(int failed);
bool unchangedSource(const SourceEntry &e, bool target = true);
int64_t compareContents(const fs::path &a, const fs::path &b, State &state, bool noAtime = false,
                        bool follow = false);
void deleteSnapshot(const std::vector<SourceEntry> &entries, State &state);
void validateTree(const fs::path &p, State *state = nullptr, bool links = false, bool listed = false,
                  const fs::path *followFrom = nullptr);
int64_t completed(bool omitted, bool move = false);
// Whether an archive view's folder is one its listing names [LONG_PATH].
bool changedPath(ZpfmFolder *folder);
// Defined in transfer_zpfm.cpp.
void checkItemName(const char *source, const std::string &name, const ZpfmUpdateCallbacks *update);
std::vector<std::string> flatNames(const char *source, const char *const *items, int64_t count,
                                   const ZpfmUpdateCallbacks *update);
bool droppedPart(const std::string &path);
// A text as upstream's extraction writes it, and the parts of the path it
// writes item real at, made safe: below folder, the parts of agent's own
// folder (false when it is not below it), or from the archive's root with
// none.
std::string writtenText(const UString &u);
bool writtenParts(CAgentFolder *agent, const UStringVector *folder, UInt32 real, bool directory,
                  UStringVector &path);
// Defined in checksum_zpfm.cpp.
int64_t verify(const char *source, const char *const *items, int64_t count, const char *method,
               const ZpfmReadCallbacks *callbacks, void *user, void (*report)(void *, const char *),
               const char *output = nullptr, bool merge = false, bool checksumTest = false,
               const zpf::Text &text = {}, bool relative = false,
               const ZpfOperationIdentity *retained = nullptr, void *progressUser = nullptr,
               ZpfArchiveProgressFn progressObserver = nullptr, const ZpfmUpdateCallbacks *update = nullptr,
               std::vector<Failure> *failures = nullptr);
// Archive names are extracted as upstream extracts them on POSIX: ':' and '\\'
// literally, "." and ".." and empty parts dropped per item by the upstream
// staging callback, and two items with one name put through the collision
// choice. Only one explicit root folder entry is accepted. Selection identity
// stays the raw archive index throughout.
void validateArchiveNames(ZpfmFolder *folder, const std::vector<UInt32> &indices);
} // namespace zpf_parts
// Extraction stages archive data once, in a private directory on the
// destination filesystem, and the caller publishes it from there.
struct StagedSelection {
  uint64_t available = UINT64_MAX; // free space at the destination
  std::string shown;               // the destination in messages, when not the stage's folder
  fs::path input;                  // staged directory holding the selection
  std::vector<std::string> names;  // selected entries below input
  // Items whose names the destination filesystem treats as an earlier item's
  // (case or normalisation twins) are staged again, each level of aliasing in
  // a further stage from nextStage. The caller publishes these passes after
  // the first, so each item meets the collision policy with its own data.
  struct Pass {
    zpf::DestinationStage *stage;
    fs::path input;
    std::vector<std::string> names;
  };
  std::function<zpf::DestinationStage &()> nextStage;
  std::vector<Pass> twins;
  // What stopped staging (upstream's Extract failed), apart from the items
  // that failed and were listed; ZPFM_OK when it ran to its end.
  int64_t stopped = ZPFM_OK;
  // A write failed and the file it left partial could not be found to take
  // out: nothing staged is published, so nothing partial is.
  bool withheld = false;
};
namespace zpf_parts {
// Defined in transfer_zpfm.cpp.
int64_t transfer(const char *source, const char *destination, const char *const *items, int64_t count,
                 int64_t flags, const ZpfmReadCallbacks *callbacks, const ZpfmUpdateCallbacks *update,
                 bool relative = false, const ZpfOperationIdentity *retained = nullptr,
                 StagedSelection *staged = nullptr, bool *wentOn = nullptr);
struct ExtractFd {
  int fd = -1;
  explicit ExtractFd(int f) : fd(f) {
    if (fd < 0)
      throw ZPFM_ERR_WRITE;
  }
  ~ExtractFd() { ::close(fd); }
  ExtractFd(const ExtractFd &) = delete;
};
// Defined in extract_run_zpfm.cpp.
int openOutput(const fs::path &path, const ZpfmUpdateCallbacks *report);
void makeStage(std::optional<zpf::DestinationStage> &stage, int root, const fs::path &destination,
               const ZpfmUpdateCallbacks *report);
// The folder an extraction writes into: walk, its path with every link
// resolved, which is opened from here on without following links, and shown,
// the path as it was named, which messages give and root-folder elimination
// compares (as upstream compares its output folder's name).
struct Destination {
  std::string walk, shown;
};
// Defined in extract_run_zpfm.cpp.
Destination makeDestination(const std::string &path, const std::vector<std::string> &leaves,
                            const ZpfmUpdateCallbacks *report);
Destination makeDestination(const std::string &path, const char *leaf, const ZpfmUpdateCallbacks *report);
// The operation's password questions (password_retry.hpp).
using ExtractPassword = zpf::PasswordRetry;
// Publishes a staged selection into the destination. The source is read
// through descriptors on the private stage; the destination is written only
// through descriptors confined beneath its root. A staged file is published by
// linking its inode, so no data is copied again, except into a destination
// subdirectory on another filesystem. Folders are walked with a bounded number
// of descriptors (zpf::FolderChain), however deep they are. Temporaries and
// hard-link anchors are made inside the stage, where one is published from
// (scratch), so a process that ends early leaves them only there: the next
// extraction into the folder removes that stage.
struct ExtractWriter {
  State &state;
  const ZpfExtractOptions &options;
  int64_t policy;
  uint64_t serial = 0;
  bool tracked = false;
  UInt64 processedBytes = 0;
  int anchorRoot = -1, anchorFd = -1;
  int anchorParent = -1; // the folder holding anchorDir: scratch, else anchorRoot
  std::string anchorDir;
  // The stage's folder on the destination root's mount (publish()); -1
  // makes temporaries beside their final names.
  int scratch = -1;
  zpf::MountKey scratchMount{};
  struct Anchor {
    std::string name;
    struct stat saved;
  };
  std::map<std::pair<dev_t, ino_t>, Anchor> anchors;
  // The same anchors by the inode their published names share (saved), so a
  // replacement or rename updates only the group whose name it moves.
  std::map<std::pair<dev_t, ino_t>, Anchor *> anchorsPublished;
  // New files and directories take the source archive's quarantine value.
  zpf::Quarantine quarantine;
  // What place's walk and count's keep for the publication (Walk); count runs
  // inside place's walk (leaveOut, taken), so each has its own.
  Walk placing, counting;
  // The private stages inside the destination root, never publication targets.
  std::set<std::string> stageNames;
  // The destination as messages name it.
  std::string shown;
  // Items stored with a full path, published from the system's root
  // (path_mode 2). A folder on the way that is a link is entered when it was
  // one before anything was published and leads to the same folder still
  // (links: the link, and the folder it led to), so none the archive holds is
  // ever followed. followed counts the links the walk is below.
  bool absolute = false;
  size_t followed = 0;
  std::map<std::pair<dev_t, ino_t>, std::pair<dev_t, ino_t>> links;
  // Extraction goes on past an item it cannot publish, as upstream's does; a
  // filesystem copy stops there, as upstream's does.
  bool goOn = true;
  explicit ExtractWriter(State &s, const ZpfExtractOptions &o, int root)
      : state(s), options(o), policy(o.overwrite_mode), anchorRoot(root) {}
  ~ExtractWriter() {
    if (anchorFd >= 0) {
      for (const auto &a : anchors)
        zpf::os::unlinkat(anchorFd, a.second.name.c_str(), 0);
      close(anchorFd);
      zpf::os::unlinkat(anchorParent, anchorDir.c_str(), AT_REMOVEDIR);
    }
  }
  void openAnchors() {
    if (anchorFd >= 0)
      return;
    anchorParent = scratch >= 0 ? scratch : anchorRoot;
    for (int i = 0; i < 1000; ++i) {
      anchorDir = ".zpf-hardlinks-" + std::to_string(getpid()) + "-" + std::to_string(++serial);
      if (!zpf::os::mkdirat(anchorParent, anchorDir.c_str(), 0700)) {
        anchorFd =
            zpf::os::openat(anchorParent, anchorDir.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
        if (anchorFd < 0) {
          const int error = errno;
          zpf::os::unlinkat(anchorParent, anchorDir.c_str(), AT_REMOVEDIR);
          throw zpf::write_result(error);
        }
        return;
      }
      if (errno != EEXIST)
        throw zpf::write_result(errno);
    }
    throw ZPFM_ERR_WRITE;
  }
  // An anchor's identity, read again after its names changed.
  void note(Anchor &anchor) {
    if (zpf::os::fstatat(anchorFd, anchor.name.c_str(), &anchor.saved, AT_SYMLINK_NOFOLLOW))
      throw ZPFM_ERR_WRITE;
    anchorsPublished[{anchor.saved.st_dev, anchor.saved.st_ino}] = &anchor;
  }
  // The anchor of the group whose published name st is, if any.
  Anchor *publishedAnchor(const struct stat &st) const {
    const auto found = anchorsPublished.find({st.st_dev, st.st_ino});
    return found == anchorsPublished.end() ? nullptr : found->second;
  }
  // Temporaries and anchors go into folder, a private one on the destination
  // root's mount.
  void useScratch(int folder) {
    if (zpf::mount_of(folder, scratchMount))
      scratch = folder;
  }
  // Where a temporary for the folder fd is made: the scratch folder when it
  // is on fd's mount, so it can be renamed into place; otherwise beside its
  // final name.
  int temporaryFolder(int fd) const {
    zpf::MountKey mount{};
    return scratch >= 0 && zpf::mount_of(fd, mount) && mount == scratchMount ? scratch : fd;
  }
  bool exists(int fd, const std::string &name, struct stat &st) {
    if (!zpf::os::fstatat(fd, name.c_str(), &st, AT_SYMLINK_NOFOLLOW))
      return true;
    if (errno != ENOENT)
      throw zpf::write_result(errno);
    return false;
  }
  // Upstream's AutoRenamePath (zpf::auto_name) in the folder fd.
  std::string unused(int fd, const std::string &name) {
    return zpf::auto_name(name, [&](const std::string &candidate) {
      // A candidate that cannot be examined is not free: its reason, as exists().
      const auto taken = zpf::os::presence_at(fd, candidate.c_str(), AT_SYMLINK_NOFOLLOW);
      if (taken.kind == zpf::os::Presence::Failed)
        throw zpf::write_result(taken.error);
      return taken.kind == zpf::os::Presence::There;
    });
  }
  // An item's failure, listed. Out of memory or a full disk ends publication
  // there, its reason the operation's whatever failed before it (went_past).
  void listed(const std::string &text, int error) {
    const auto reason = zpf::write_result(error);
    state.message(text, reason);
    if (reason == ZPFM_ERR_NO_MEM || reason == ZPFM_ERR_NO_SPACE)
      throw reason;
  }
  // The path a message names an item by (the destination as shown, the item's
  // folders below it, its name): made only when a message is.
  std::string shownAt(const fs::path &relative, const std::string &name) const {
    return (fs::path(shown) / relative / name).string();
  }
  // An item that cannot be published is listed as upstream words it
  // ("<message> : <reason> : <path>"), left out, and publication goes on unless listed ends it.
  void leaveOut(const char *message, int error, const fs::path &relative, const std::string &name, int srcDir,
                const std::string &srcName) {
    std::string text = zpf::user_text()(message);
    if (error)
      text += " : " + zpf::user_error(error);
    text += " : " + (fs::path(shown) / relative / name).string();
    listed(text, error);
    if (!goOn)
      throw zpf::write_result(error);
    if (tracked)
      completed(count(srcDir, srcName));
  }
  // Failures that stop publication, as upstream stops for them.
  [[noreturn]] void stop(const char *message, int error, const std::string &first,
                         const std::string &second) {
    std::string text = zpf::user_text()(message);
    if (error)
      text += " : " + zpf::user_error(error);
    text += " : " + first;
    if (!second.empty())
      text += " : " + second;
    state.message(text, zpf::write_result(error));
    throw zpf::write_result(error);
  }
  // The staged source is private: a failure there is the operation's, with
  // the system's reason.
  [[noreturn]] static void sourceFailed(int error) {
    throw error == ESTALE ? ZPFM_ERR_CHANGED : zpf::system_result(ZPFM_ERR_WRITE, error);
  }
  static struct stat sourceInfo(int dir, const std::string &name) {
    struct stat st{};
    if (zpf::os::fstatat(dir, name.c_str(), &st, AT_SYMLINK_NOFOLLOW))
      sourceFailed(errno);
    return st;
  }
  static int openSourceDirectory(int dir, const std::string &name) {
    const int fd = zpf::os::openat(dir, name.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
    if (fd < 0)
      sourceFailed(errno);
    return fd;
  }
  static void enterSource(zpf::FolderChain &chain, const std::string &name) {
    if (const int error = chain.enter(name.c_str()))
      sourceFailed(error);
  }
  static void leave(zpf::FolderChain &chain) {
    if (const int error = chain.leave())
      sourceFailed(error);
  }
  static void sourceNames(int dir, std::vector<std::string> &names) {
    if (const int error = zpf::list_names(dir, names))
      sourceFailed(error);
  }
  static std::vector<std::string> sourceNames(int dir) {
    std::vector<std::string> names;
    sourceNames(dir, names);
    return names;
  }
  struct Counts {
    UInt64 files = 0, bytes = 0;
  };
  static void add(UInt64 &value, UInt64 n) {
    value = std::min<UInt64>(INT64_MAX, value + std::min<UInt64>(INT64_MAX, n));
  }
  Counts count(int dir, const std::string &name) {
    check(state.poll());
    Counts result;
    const auto st = sourceInfo(dir, name);
    if (!S_ISDIR(st.st_mode)) {
      result.files = 1;
      if (S_ISREG(st.st_mode))
        result.bytes = std::min<UInt64>(INT64_MAX, st.st_size);
      return result;
    }
    zpf::FolderChain chain(dir);
    enterSource(chain, name);
    // counting.levels[0..depth] are the folders the count is in.
    size_t depth = 0;
    sourceNames(chain.fd(), counting.at(0).names);
    counting.levels[0].next = 0;
    for (;;) {
      auto &level = counting.levels[depth];
      if (level.next == level.names.size()) {
        leave(chain);
        if (!depth--)
          break;
        continue;
      }
      const std::string &entry = level.names[level.next++];
      check(state.poll());
      const auto info = sourceInfo(chain.fd(), entry);
      if (S_ISDIR(info.st_mode)) {
        enterSource(chain, entry);
        auto &inner = counting.at(depth + 1);
        sourceNames(chain.fd(), inner.names);
        inner.next = 0;
        ++depth;
        continue;
      }
      add(result.files, 1);
      if (S_ISREG(info.st_mode))
        add(result.bytes, static_cast<UInt64>(info.st_size));
    }
    return result;
  }
  void begin(const Counts &total) {
    tracked = true;
    processedBytes = 0;
    state.counters.files = 0;
    state.counters.files_total = State::counter(total.files);
    check(state.poll(total.bytes, 0));
  }
  void completed(const Counts &part) {
    if (!tracked)
      return;
    UInt64 files = state.counters.files;
    add(files, part.files);
    state.counters.files = State::counter(files);
    add(processedBytes, part.bytes);
    state.progressDone = State::counter(processedBytes);
    check(state.poll());
  }
  // Fallback when linking is impossible: copy the staged bytes into temp. A
  // write that fails names the item with the reason (a full disk is
  // NO_SPACE).
  void copyData(int srcDir, const std::string &srcName, int output, const fs::path &relative,
                const std::string &name) {
    const int opened = zpf::os::openat(srcDir, srcName.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (opened < 0)
      sourceFailed(errno);
    ExtractFd input(opened);
    struct stat st{};
    if (fstat(input.fd, &st))
      sourceFailed(errno);
    if (!S_ISREG(st.st_mode))
      throw ZPFM_ERR_WRITE;
    // Keep file I/O storage off recursive directory frames on native workers.
    zpf::IoBuffer buffer;
    UInt64 done = 0;
    for (;;) {
      if (tracked) {
        UInt64 processed = processedBytes;
        add(processed, done);
        state.progressDone = State::counter(processed);
        check(state.poll());
      } else
        check(state.poll(st.st_size, done));
      auto n = ::read(input.fd, buffer.data(), buffer.size());
      if (n < 0)
        sourceFailed(errno);
      if (!n)
        break;
      ssize_t pos = 0;
      while (pos < n) {
        auto w = ::write(output, buffer.data() + pos, n - pos);
        if (w <= 0) {
          const int error = w < 0 ? errno : ENOSPC;
          throw state.unwritable(shownAt(relative, name), error);
        }
        pos += w;
      }
      done += n;
    }
  }
  // Mode and times do not stop publication: a filesystem that keeps neither
  // (FAT, some network or FUSE mounts) still receives the data. Upstream
  // lists a mode it cannot set and ignores times; both are listed here, with
  // the item and the reason, and count as failures. At most rwx bits survive.
  // A mode is set only when it differs, so one upstream's writer already
  // listed for the staged item is not listed again. Times are always set:
  // that lists a failure upstream's writer ignored.
  void metadata(int fd, const struct stat &source, const fs::path &relative, const std::string &name) {
    const mode_t mode = source.st_mode & 0777;
    struct stat now{};
    if ((fstat(fd, &now) || (now.st_mode & 07777) != mode) && fchmod(fd, mode))
      unset(ZPF_TEXT("Cannot set file attribute"), errno, relative, name);
    struct timespec times[2] = {zpf::stat_atime(source), zpf::stat_mtime(source)};
    if (futimens(fd, times))
      unset(ZPF_TEXT("Cannot set file time"), errno, relative, name);
  }
  void unset(const char *message, int error, const fs::path &relative, const std::string &name) {
    listed(zpf::user_text()(message) + " : " + zpf::user_error(error) + " : " + shownAt(relative, name),
           error);
  }
  // Metadata precedes publication. The file's filesystem is flushed when the
  // operation completes.
  void finish(int fd, const char *temp, const struct stat &source, bool linked, const fs::path &relative,
              const std::string &name) {
    int output = zpf::os::openat(fd, temp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    if (output < 0 && errno == EACCES) {
      // An archive mode without owner read; restored below.
      if (zpf::os::fchmodat(fd, temp, 0600, 0))
        throw zpf::write_result(errno);
      output = zpf::os::openat(fd, temp, O_RDONLY | O_NOFOLLOW | O_CLOEXEC);
    }
    if (output < 0)
      throw zpf::write_result(errno);
    ExtractFd file(output);
    struct stat now{};
    if (fstat(file.fd, &now))
      throw zpf::write_result(errno);
    if (!S_ISREG(now.st_mode))
      throw ZPFM_ERR_WRITE;
    if (linked && (now.st_dev != source.st_dev || now.st_ino != source.st_ino))
      throw ZPFM_ERR_WRITE;
    std::string &value = placing.value;
    if (!zpf::quarantine_for_fd(quarantine, file.fd, value)) {
      const int error = errno;
      throw state.unmarked(shownAt(relative, name), error);
    }
    if (!zpf::quarantine_write_fd(file.fd, value))
      throw zpf::write_result(errno);
    metadata(file.fd, source, relative, name);
    if (!state.published.note(file.fd))
      throw zpf::write_result(errno);
  }
  void write(int srcDir, const std::string &srcName, int fd, const std::string &name,
             const fs::path &relative) {
    zpf::FolderChain from(srcDir), to(fd);
    place(from, srcName, to, name, relative);
  }
  // One item, from the deepest staged folder of from into the deepest folder
  // of to, under given (or the name taken gives it). A folder is entered in
  // both chains and its items placed in turn.
  void place(zpf::FolderChain &from, const std::string &srcName, zpf::FolderChain &to,
             const std::string &given, const fs::path &relative) {
    check(state.poll());
    const int srcDir = from.fd(), fd = to.fd();
    if (fd == anchorRoot &&
        ((anchorFd >= 0 && anchorParent == anchorRoot && given == anchorDir) || stageNames.count(given)))
      throw ZPFM_ERR_WRITE;
    const auto source = sourceInfo(srcDir, srcName);
    const bool dir = S_ISDIR(source.st_mode);
    struct stat old{};
    bool present = exists(fd, given, old), replace = false;
    // A name the destination has is copied for taken, which may rename it.
    std::string renamed;
    if (present && !(dir && S_ISDIR(old.st_mode))) {
      if (dir && absolute && S_ISLNK(old.st_mode) && placeThrough(from, srcName, fd, given, relative, old))
        return;
      renamed = given;
      if (taken(srcDir, srcName, fd, renamed, relative, source, old, present, replace))
        return;
    }
    const std::string &name = renamed.empty() ? given : renamed;
    if (dir) {
      if (!present && zpf::os::mkdirat(fd, name.c_str(), 0700))
        return leaveOut(ZPF_TEXT("Cannot create folder"), errno, relative, name, srcDir, srcName);
      if (const int error = to.enter(name.c_str()))
        return leaveOut(ZPF_TEXT("Cannot create folder"), error, relative, name, srcDir, srcName);
      if (!present) {
        std::string &value = placing.value;
        value = quarantine.value;
        if (!quarantine.fromArchive &&
            !zpf::quarantine_read_fd(ExtractFd(openSourceDirectory(srcDir, srcName)).fd, value))
          throw state.unmarked((fs::path(shown) / relative / name).string(), errno);
        if (!zpf::quarantine_write_fd(to.fd(), value))
          throw ZPFM_ERR_WRITE;
      }
      enterSource(from, srcName);
      // From here only the chains' descriptors are used: srcDir and fd may be
      // closed while the walk is deeper, and opened again on the way back.
      // The items' names and their folders' path are this depth's of placing.
      auto &level = placing.at(from.depth());
      sourceNames(from.fd(), level.names);
      level.to = relative;
      level.to /= name;
      for (const auto &entry : level.names)
        place(from, entry, to, entry, level.to);
      // A folder that already existed keeps its own mode and times; a new
      // one gets the archive's.
      if (!present)
        metadata(to.fd(), source, relative, name);
      leave(from);
      // A destination folder moved away meanwhile stops publication.
      if (const int error = to.leave()) {
        const auto reason = error == ESTALE ? ZPFM_ERR_CHANGED : zpf::write_result(error);
        state.event(ZPFM_UPDATE_ERROR, shownAt(relative, name), reason);
        throw reason;
      }
      return;
    }
    placeFile(srcDir, srcName, fd, name, relative, source, old, replace);
  }
  // The links on the way to the staged folders names, at in the system, as
  // they are before anything is published (links).
  void noteLinks(zpf::FolderChain &from, const std::vector<std::string> &names, const fs::path &at) {
    for (const auto &name : names) {
      check(state.poll());
      if (!S_ISDIR(sourceInfo(from.fd(), name).st_mode))
        continue;
      const auto path = at / name;
      struct stat st{}, target{};
      if (zpf::os::lstat(path.c_str(), &st))
        continue; // not there, and nothing below it
      if (S_ISLNK(st.st_mode)) {
        if (zpf::os::stat(path.c_str(), &target) || !S_ISDIR(target.st_mode))
          continue;
        links[{st.st_dev, st.st_ino}] = {target.st_dev, target.st_ino};
      } else if (!S_ISDIR(st.st_mode))
        continue;
      enterSource(from, name);
      noteLinks(from, sourceNames(from.fd()), path);
      leave(from);
    }
  }
  // A folder of an absolute path that is a link in the system (macOS's /tmp,
  // Linux's /bin): its items go into the folder it leads to, walked in a
  // chain of its own. False when the link is not one to follow (links).
  [[gnu::noinline]] bool placeThrough(zpf::FolderChain &from, const std::string &srcName, int fd,
                                      const std::string &name, const fs::path &relative,
                                      const struct stat &link) {
    const auto known = links.find({link.st_dev, link.st_ino});
    if (known == links.end())
      return false;
    const int opened = zpf::open_folder(fd, name.c_str(), 0);
    if (opened < 0)
      return false;
    ExtractFd folder(opened);
    struct stat st{};
    if (fstat(folder.fd, &st) || std::make_pair(st.st_dev, st.st_ino) != known->second)
      return false;
    zpf::FolderChain to(folder.fd);
    ++followed;
    enterSource(from, srcName);
    auto &level = placing.at(from.depth());
    sourceNames(from.fd(), level.names);
    level.to = relative;
    level.to /= name;
    for (const auto &entry : level.names)
      place(from, entry, to, entry, level.to);
    leave(from);
    --followed;
    return true;
  }
  // An item whose name the destination has, decided as upstream's
  // AskOverwrite decides it. True when the item is done with (skipped or left
  // out); otherwise name, present and replace say how it is placed. Kept out
  // of place, whose frame every folder level holds (1,024 levels at most).
  [[gnu::noinline]] bool taken(int srcDir, const std::string &srcName, int fd, std::string &name,
                               const fs::path &relative, const struct stat &source, const struct stat &old,
                               bool &present, bool &replace) {
    const bool dir = S_ISDIR(source.st_mode);
    int64_t choice = policy;
    if (!choice) {
      if (!options.collision)
        throw ZPFM_ERR_EXISTS;
      // Both files' sizes and times, as upstream's AskOverwrite shows them.
      int64_t all = 0;
      const auto path = (relative / name).string(), existing = (fs::path(shown) / path).string();
      const bool folder = S_ISDIR(old.st_mode);
      const ZpfExtractCollision collision{sizeof(collision),
                                          path.c_str(),
                                          existing.c_str(),
                                          dir ? 1 : 0,
                                          folder ? 1 : 0,
                                          folder ? -1 : static_cast<int64_t>(old.st_size),
                                          dir ? -1 : static_cast<int64_t>(source.st_size),
                                          static_cast<int64_t>(zpf::stat_mtime(old).tv_sec),
                                          static_cast<int64_t>(zpf::stat_mtime(source).tv_sec)};
      choice = options.collision(options.user, &collision, &all);
      check(state.poll());
      if (choice < 0)
        throw choice;
      if (choice < 1 || choice > 4 || (all != 0 && all != 1))
        throw ZPFM_ERR_INVALID_ARG;
      if (all)
        policy = choice;
    }
    if (choice == 2) {
      if (tracked)
        completed(count(srcDir, srcName));
      return true;
    }
    const auto shownPath = (fs::path(shown) / relative / name).string();
    if (choice == 3) {
      const auto renamed = unused(fd, name);
      if (renamed.empty())
        stop(ZPF_TEXT("Cannot create file with auto name"), 0, shownPath, {});
      name = renamed;
      present = false;
    } else if (choice == 4) {
      const auto renamed = unused(fd, name);
      if (renamed.empty())
        stop(ZPF_TEXT("Cannot create file with auto name"), 0, shownPath, {});
      // Native no-replace rename includes directories and links, never referents.
      // Renaming a published alias changes its inode ctime, but not its data.
      Anchor *const moved = publishedAnchor(old);
      if (moved) {
        const auto &s = moved->saved;
        struct stat now{};
        if (zpf::os::fstatat(anchorFd, moved->name.c_str(), &now, AT_SYMLINK_NOFOLLOW) ||
            now.st_size != s.st_size || zpf::stat_mtime(now).tv_sec != zpf::stat_mtime(s).tv_sec ||
            zpf::stat_mtime(now).tv_nsec != zpf::stat_mtime(s).tv_nsec ||
            zpf::stat_ctime(now).tv_sec != zpf::stat_ctime(s).tv_sec ||
            zpf::stat_ctime(now).tv_nsec != zpf::stat_ctime(s).tv_nsec)
          throw ZPFM_ERR_WRITE;
      }
      // As upstream, a failed rename of the existing item stops, naming both.
      if (zpf::rename_exclusive(fd, name.c_str(), fd, renamed.c_str()))
        stop(ZPF_TEXT("Cannot rename existing file"), errno, (fs::path(shown) / relative / renamed).string(),
             shownPath);
      if (moved)
        note(*moved);
      present = false;
    } else if (dir) {
      // A folder cannot replace a file; upstream cannot create it either.
      leaveOut(ZPF_TEXT("Cannot create folder"), EEXIST, relative, name, srcDir, srcName);
      return true;
    } else if (S_ISDIR(old.st_mode)) {
      // A file replaces an empty folder; a folder with contents stays.
      if (zpf::os::unlinkat(fd, name.c_str(), AT_REMOVEDIR)) {
        leaveOut(ZPF_TEXT("Cannot delete output folder"), errno, relative, name, srcDir, srcName);
        return true;
      }
      present = false;
    } else
      replace = true;
    return false;
  }
  // A publication's temporary name, ".zpf-extract-<pid>-<serial>", the next
  // serial's, written into out: nothing is allocated per attempt.
  static constexpr size_t kTempName = 64;
  void tempName(char (&out)[kTempName]) {
    static constexpr char prefix[] = ".zpf-extract-";
    char *at = std::copy(prefix, prefix + sizeof prefix - 1, out);
    at = std::to_chars(at, out + kTempName - 1, getpid()).ptr;
    *at++ = '-';
    at = std::to_chars(at, out + kTempName - 1, ++serial).ptr;
    *at = 0;
  }
  // A file or link of place's, published into fd under name.
  [[gnu::noinline]] void placeFile(int srcDir, const std::string &srcName, int fd, const std::string &name,
                                   const fs::path &relative, const struct stat &source,
                                   const struct stat &old, bool replace) {
    // Symlink destinations never become parent descriptors. Reject a link whose
    // lexical target escapes the output root, including after flattening/renaming.
    fs::path link;
    if (S_ISLNK(source.st_mode)) {
      std::string target;
      if (zpf::os::readlinkat_bytes(srcDir, srcName.c_str(), target))
        throw errno == ENOMEM ? int64_t(ZPFM_ERR_NO_MEM) : int64_t(ZPFM_ERR_WRITE);
      link = target;
      auto resolved = (relative / link).lexically_normal();
      if (link.is_absolute() || resolved.empty() || *resolved.begin() == "..")
        return leaveOut(ZPF_TEXT("Dangerous link path was ignored"), 0, relative, name, srcDir, srcName);
      // Below a followed link ".." leads elsewhere than the stored path says.
      if (followed)
        link = "/" / resolved;
    } else if (!S_ISREG(source.st_mode))
      throw ZPFM_ERR_NOT_SUPPORTED;
    const auto key = std::make_pair(source.st_dev, source.st_ino);
    auto found = link.empty() ? anchors.find(key) : anchors.end();
    if (found != anchors.end()) {
      struct stat now{};
      const auto &saved = found->second.saved;
      if (zpf::os::fstatat(anchorFd, found->second.name.c_str(), &now, AT_SYMLINK_NOFOLLOW) ||
          now.st_dev != saved.st_dev || now.st_ino != saved.st_ino || now.st_size != saved.st_size ||
          zpf::stat_mtime(now).tv_sec != zpf::stat_mtime(saved).tv_sec ||
          zpf::stat_mtime(now).tv_nsec != zpf::stat_mtime(saved).tv_nsec ||
          zpf::stat_ctime(now).tv_sec != zpf::stat_ctime(saved).tv_sec ||
          zpf::stat_ctime(now).tv_nsec != zpf::stat_ctime(saved).tv_nsec)
        throw ZPFM_ERR_WRITE;
    }
    char temp[kTempName] = "";
    int raw = -1;
    bool linked = false;
    // Names of one file are linked to each other within one mount. A name
    // published below a mount point inside the destination, where the
    // anchors are not, is a copy of its own there.
    bool otherMount = false;
    const int tempDir = temporaryFolder(fd);
    for (int attempt = 0; attempt < 1000; ++attempt) {
      tempName(temp);
      if (found != anchors.end()) {
        if (!zpf::os::linkat(anchorFd, found->second.name.c_str(), tempDir, temp, 0))
          break;
        if (errno == EXDEV) {
          found = anchors.end();
          otherMount = true;
          continue;
        }
      } else if (!link.empty()) {
        if (!zpf::os::symlinkat_bytes(link.c_str(), tempDir, temp))
          break;
      } else {
        // Publish the staged inode itself; copy only across filesystems.
        if (!zpf::os::linkat(srcDir, srcName.c_str(), tempDir, temp, 0)) {
          linked = true;
          break;
        }
        // No link across filesystems, or none at all (exFAT): copy.
        if (errno == EXDEV || errno == EPERM || errno == EMLINK || errno == ENOTSUP || errno == EOPNOTSUPP) {
          raw = zpf::os::openat(tempDir, temp, O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
          if (raw >= 0)
            break;
        }
      }
      if (errno != EEXIST || attempt == 999)
        return leaveOut(ZPF_TEXT("Cannot open output file"), errno, relative, name, srcDir, srcName);
    }
    try {
      if (link.empty() && found == anchors.end()) {
        if (!linked) {
          ExtractFd output(raw);
          raw = -1;
          copyData(srcDir, srcName, output.fd, relative, name);
        }
        finish(tempDir, temp, source, linked, relative, name);
      }
      if (found == anchors.end())
        check(state.poll());
      if (link.empty() && source.st_nlink > 1 && found == anchors.end() && !otherMount) {
        openAnchors();
        auto inserted = anchors.emplace(key, Anchor{std::to_string(anchors.size()), {}});
        found = inserted.first;
        if (zpf::os::linkat(tempDir, temp, anchorFd, found->second.name.c_str(), 0)) {
          if (errno != EXDEV)
            throw zpf::write_result(errno);
          anchors.erase(found);
          found = anchors.end();
        }
      }
      const bool placed = replace ? !zpf::os::renameat(tempDir, temp, fd, name.c_str())
                                  : !zpf::rename_exclusive(tempDir, temp, fd, name.c_str());
      const int error = errno;
      // POSIX rename is a no-op when both names already share an inode.
      zpf::os::unlinkat(tempDir, temp, 0);
      // The temporary's link changed the anchor, a new one included, placed
      // or not: the group's later names are checked against this.
      if (found != anchors.end())
        note(found->second);
      if (!placed)
        return leaveOut(ZPF_TEXT("Cannot open output file"), error, relative, name, srcDir, srcName);
      // Our own replacement can remove a published alias of another group.
      if (replace)
        if (Anchor *const other = publishedAnchor(old))
          note(*other);
    } catch (...) {
      if (raw >= 0)
        ::close(raw);
      zpf::os::unlinkat(tempDir, temp, 0);
      throw;
    }
    completed({1, link.empty() ? static_cast<UInt64>(source.st_size) : 0});
  }
  void flatten(int srcDir, const std::string &srcName, int fd) {
    zpf::FolderChain from(srcDir);
    flattenAt(from, srcName, fd);
  }
  void flattenAt(zpf::FolderChain &from, const std::string &srcName, int fd) {
    if (!S_ISDIR(sourceInfo(from.fd(), srcName).st_mode))
      return write(from.fd(), srcName, fd, srcName, {});
    enterSource(from, srcName);
    for (const auto &entry : sourceNames(from.fd()))
      flattenAt(from, entry, fd);
    leave(from);
  }
  // An open folder, kept on the heap: it is owned before anything is
  // allocated, so a failing allocation closes it.
  static std::unique_ptr<ExtractFd> held(int fd) {
    ExtractFd folder(fd);
    auto moved = std::make_unique<ExtractFd>(folder.fd);
    folder.fd = -1;
    return moved;
  }
  // The staged folder that holds the selection.
  static int openInside(int stage, const fs::path &inside) {
    const int copy = fcntl(stage, F_DUPFD_CLOEXEC, 0);
    if (copy < 0)
      throw zpf::system_result(ZPFM_ERR_WRITE);
    ExtractFd source(copy);
    for (const auto &part : inside) {
      if (part.empty() || part == ".")
        continue;
      ExtractFd next(openSourceDirectory(source.fd, part.string()));
      std::swap(source.fd, next.fd);
    }
    const int fd = source.fd;
    source.fd = -1;
    return fd;
  }
  // Publish the staged selection, honouring the path mode and the removal of
  // one sole directory that repeats the destination's name. Passes of twins
  // follow in order, so each meets the collision policy after its twin. base
  // is root's path below destination, when it is a folder inside it.
  void publish(int stage, const fs::path &inside, std::vector<std::string> names, int root,
               const char *destination, const std::vector<StagedSelection::Pass> &twins = {},
               const fs::path &base = {}) {
    shown = destination;
    useScratch(stage);
    struct Group {
      int stage;
      fs::path inside;
      std::vector<std::string> names;
    };
    for (const auto &name : names)
      zpf::published_name(name);
    for (const auto &pass : twins)
      for (const auto &name : pass.names)
        zpf::published_name(name);
    std::vector<Group> groups;
    groups.push_back({stage, inside, std::move(names)});
    for (const auto &pass : twins)
      groups.push_back({pass.stage->fd, pass.input.lexically_relative(pass.stage->path), pass.names});
    // Publication order is the sorted staged order, as before.
    for (auto &group : groups)
      std::sort(group.names.begin(), group.names.end());
    // A group's folder is open only while it is used: the passes of twins
    // can be many, and descriptors stay bounded.
    std::string single; // the one folder the duplicate option enters
    const auto groupFolder = [&](const Group &group) {
      auto folder = held(openInside(group.stage, group.inside));
      if (!single.empty())
        folder = held(openSourceDirectory(folder->fd, single));
      return folder;
    };
    const auto &first = groups.front();
    if (options.eliminate_duplicate && first.names.size() == 1 &&
        first.names[0] == fs::path(destination).lexically_normal().filename() &&
        S_ISDIR(sourceInfo(groupFolder(first)->fd, first.names[0]).st_mode)) {
      single = first.names[0];
      for (auto &group : groups) {
        if (group.names.size() != 1 || group.names[0] != single)
          throw ZPFM_ERR_INTERNAL;
        group.names = zpf::directory_entries(groupFolder(group)->fd);
      }
    }
    if (absolute)
      for (const auto &group : groups)
        if (!group.names.empty()) {
          const auto folder = groupFolder(group);
          zpf::FolderChain from(folder->fd);
          noteLinks(from, group.names, "/" / base);
        }
    // A group with no names is not opened: a stage that stopped before it
    // made the selection's folder (out of memory) has none, and nothing in it
    // is published.
    Counts total;
    for (const auto &group : groups) {
      if (group.names.empty())
        continue;
      const auto folder = groupFolder(group);
      for (const auto &name : group.names) {
        const auto part = count(folder->fd, name);
        add(total.files, part.files);
        add(total.bytes, part.bytes);
      }
    }
    begin(total);
    for (const auto &group : groups) {
      if (group.names.empty())
        continue;
      const auto folder = groupFolder(group);
      for (const auto &name : group.names) {
        if (options.path_mode == 1)
          flatten(folder->fd, name, root);
        else
          write(folder->fd, name, root, name, base);
      }
    }
  }
};
// Defined in extract_run_zpfm.cpp: whether options are valid, and, before
// anything is written, the question about the items of folder at indices that
// absolute paths put outside destination (ZpfExtractOptions.outside); a no
// throws ZPFM_ERR_ABORTED.
bool validExtractOptions(const ZpfExtractOptions *options);
void askOutside(ZpfmFolder *folder, const std::vector<UInt32> &indices, const fs::path &destination,
                const std::string &archive, const ZpfExtractOptions &options, State &state);
// Defined in operation_read_zpfm.cpp.
void readCheck(int64_t r);
ZpfmUpdateCallbacks readPasswordCallbacks(ExtractPassword &pw);
int64_t readExtract(const ZpfOperationIdentity *id, const char *const *items, int64_t count,
                    const char *destination, const ZpfExtractOptions *options,
                    const ZpfmUpdateCallbacks *callbacks, const std::string &shown = {}, bool flush = true,
                    bool make = false, const char *leaf = nullptr, bool keep = false, bool single = false);
} // namespace zpf_parts
