// Extraction (zpfm_extract_run.h): reuses validated archive staging, not transfer policy.
#include "operation_parts.hpp"
#include "../os/ustring_text.hpp"
#include "../../abi/extract/zpfm_extract_run.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "../../abi/text/zpfm_text.h"
#include "../models/open_errors.hpp"
#include "password_retry.hpp"
#include "auto_name.hpp"
#include "../os/native_stat.hpp"
#include "../os/native_io.hpp"
#include "../os/quarantine.hpp"
#include "../os/system_result.hpp"
#include "exception_barrier.hpp"
#include "operation_end.hpp"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/ExtractingFilePath.h"
#include <cstring>
#include <optional>
#include <utility>
using namespace zpf_parts;
namespace zpf_parts {
// The destination folder, one part at a time, never through a link; a
// write-only folder on the way is opened for search (zpf::open_folder). One
// that cannot be opened is a destination that cannot be written: with
// report, an error event names it with the reason, as upstream names a
// folder it cannot make or use.
int extractRoot(const fs::path &path, const ZpfmUpdateCallbacks *report) {
  if (!path.is_absolute())
    throw ZPFM_ERR_INVALID_ARG;
  const auto failed = [&](int error) {
    const auto reason = error == ENOENT ? ZPFM_ERR_NOT_FOUND : zpf::write_result(error);
    if (report && report->event)
      report->event(report->read.user, ZPFM_UPDATE_ERROR, path.c_str(), reason);
    return reason;
  };
  // Walking the path allocates: whatever stops the walk closes the folder.
  struct Held {
    int fd;
    ~Held() {
      if (fd >= 0)
        ::close(fd);
    }
  } held{zpf::os::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (held.fd < 0)
    throw failed(errno);
  for (const auto &part : path.relative_path()) {
    if (part == "." || part.empty())
      continue;
    if (part == "..")
      throw ZPFM_ERR_INVALID_ARG;
    const int next = zpf::open_folder(held.fd, part.c_str(), O_NOFOLLOW);
    const int error = errno;
    if (next < 0)
      throw failed(error);
    ::close(held.fd);
    held.fd = next;
  }
  const int fd = held.fd;
  held.fd = -1;
  return fd;
}
// The folder an extraction writes into, once made. One that cannot be opened
// names itself once; upstream makes each file there itself, lists each it
// cannot and goes on (ExtractCallback.cpp), so its window ends without a box.
int openOutput(const fs::path &path, const ZpfmUpdateCallbacks *report) {
  try {
    return extractRoot(path, report);
  } catch (int64_t r) {
    throw zpf::went_on(r);
  }
}
// The private stage an extraction writes into, in the destination. One that
// cannot be made names the destination once; upstream makes each file there
// itself, lists each it cannot and goes on (ExtractCallback.cpp), so its
// window ends without a box.
void makeStage(std::optional<zpf::DestinationStage> &stage, int root, const fs::path &destination,
               const ZpfmUpdateCallbacks *report) {
  try {
    stage.emplace(root, destination, report);
  } catch (int64_t r) {
    throw zpf::went_on(r);
  }
}
// Made as upstream's CreateComplexDir makes its output folder: the folders of
// path that exist are taken through links, as the kernel
// takes them, so the system's own checks on links apply (Linux's
// protected_symlinks); the missing ones are made one at a time beneath them,
// never through a link. leaves, folder names the operation derived rather than
// ones the user typed (Extract to "name/", a batch's folders, the folders an
// archive's name fills in for '*'), are made the same way below it, one inside
// the other: a link standing in their place is refused, as everything below
// the destination is. A folder that cannot be made is reported in upstream's
// words (Extract.cpp) and its reason thrown.
Destination makeDestination(const std::string &path, const std::vector<std::string> &leaves,
                            const ZpfmUpdateCallbacks *report) {
  if (path.empty() || path[0] != '/')
    throw ZPFM_ERR_INVALID_ARG;
  for (const auto &leaf : leaves)
    if (leaf.empty() || leaf.find('/') != std::string::npos || leaf == "." || leaf == "..")
      throw ZPFM_ERR_INVALID_ARG;
  std::string typed = fs::path(path).lexically_normal().string();
  while (typed.size() > 1 && typed.back() == '/')
    typed.pop_back();
  Destination made;
  made.shown = typed;
  for (const auto &leaf : leaves)
    made.shown += (made.shown == "/" ? "" : "/") + leaf;
  const auto say = [&](int64_t reason, const std::string &why) {
    if (report && report->event) {
      const auto text =
          zpf::user_text()(ZPF_TEXT("Cannot create output directory")) + " : " + why + " : " + made.shown;
      report->event(report->read.user, ZPFM_UPDATE_MESSAGE, text.c_str(), reason);
    }
    return reason;
  };
  const auto failed = [&](int error) {
    if (error == ENOMEM)
      throw std::bad_alloc();
    return say(zpf::write_result(error), zpf::user_error(error));
  };
  std::string existing = typed;
  std::vector<std::string> missing;
  while (zpf::os::realpath(existing.c_str(), made.walk)) {
    if (errno != ENOENT || existing == "/")
      throw failed(errno);
    const auto slash = existing.find_last_of('/');
    missing.push_back(existing.substr(slash + 1));
    existing = slash == 0 ? "/" : existing.substr(0, slash);
  }
  struct Held {
    int fd;
    ~Held() {
      if (fd >= 0)
        ::close(fd);
    }
  };
  // The folder that exists as the kernel reaches it, through its own checks
  // on links, and as the walk below reaches it: they must be one folder.
  Held kernel{zpf::open_folder(AT_FDCWD, existing.c_str(), 0)};
  if (kernel.fd < 0)
    throw failed(errno);
  Held held{zpf::os::open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (held.fd < 0)
    throw failed(errno);
  for (const auto &part : fs::path(made.walk).relative_path()) {
    const int next = zpf::open_folder(held.fd, part.c_str(), O_NOFOLLOW);
    if (next < 0)
      throw failed(errno);
    ::close(held.fd);
    held.fd = next;
  }
  struct stat reached{}, walked{};
  if (::fstat(kernel.fd, &reached) || ::fstat(held.fd, &walked))
    throw failed(errno);
  if (reached.st_dev != walked.st_dev || reached.st_ino != walked.st_ino)
    throw say(ZPFM_ERR_CHANGED, zpf::user_text()(zpfm_strerror(ZPFM_ERR_CHANGED)));
  missing.insert(missing.begin(), leaves.rbegin(), leaves.rend());
  for (auto name = missing.rbegin(); name != missing.rend(); ++name) {
    if (zpf::os::mkdirat(held.fd, name->c_str(), 0777) && errno != EEXIST)
      throw failed(errno);
    const int next = zpf::open_folder(held.fd, name->c_str(), O_NOFOLLOW);
    if (next < 0)
      throw failed(errno);
    ::close(held.fd);
    held.fd = next;
    made.walk += (made.walk == "/" ? "" : "/") + *name;
  }
  return made;
}
Destination makeDestination(const std::string &path, const char *leaf, const ZpfmUpdateCallbacks *report) {
  std::vector<std::string> leaves;
  if (leaf)
    leaves.emplace_back(leaf);
  return makeDestination(path, leaves, report);
}
} // namespace zpf_parts
namespace {
// The name an archive's own folder takes for '*' in the folder it is extracted
// to, as upstream's DecompressArchive gives it (Extract.cpp): the default name
// of the innermost level opened (CArc::DefaultName, after the handler's
// extensions: "a.tgz" gives "a.tar"), or of the outer level when that is a PE
// file holding others, made a file name (Get_Correct_FsFile_Name: "." and ".."
// become "_", and so does '/').
std::string archiveDefaultName(ZpfmFolder *folder) {
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_agentSpec ||
      agent->_agentSpec->_archiveLink.Arcs.IsEmpty())
    throw ZPFM_ERR_INTERNAL;
  const auto &arcs = agent->_agentSpec->_archiveLink.Arcs;
  UString name = arcs.Back().DefaultName;
  if (arcs.Size() > 1 && arcs[0].FormatIndex >= 0 &&
      StringsAreEqualNoCase_Ascii(g_CodecsObj->Formats[(unsigned)arcs[0].FormatIndex].Name, "pe"))
    name = arcs[0].DefaultName;
  return zpf::utf8(Get_Correct_FsFile_Name(name));
}
// The folder of path for one archive, as upstream's Replace("*", name) makes
// it: each '*' becomes the archive's name (once: a '*' in the name stays),
// asked of name only when there is one. The folders before the first that held
// a '*' are the path; that one and those below it are leaves, made without
// following links, as the folder Extract to "name/" makes.
std::pair<std::string, std::vector<std::string>> filledDestination(const std::string &path,
                                                                   const std::function<std::string()> &name) {
  std::string prefix, filledName;
  bool named = false;
  std::vector<std::string> leaves;
  size_t at = 0;
  while (at <= path.size()) {
    size_t end = path.find('/', at);
    if (end == std::string::npos)
      end = path.size();
    std::string part = path.substr(at, end - at);
    at = end + 1;
    if (part.empty())
      continue;
    if (leaves.empty() && part.find('*') == std::string::npos) {
      prefix += "/" + part;
      continue;
    }
    if (!named) {
      filledName = name();
      named = true;
    }
    std::string filled;
    for (const char c : part)
      if (c == '*')
        filled += filledName;
      else
        filled += c;
    leaves.push_back(std::move(filled));
  }
  return {prefix.empty() ? "/" : prefix, std::move(leaves)};
}
} // namespace
namespace zpf_parts {
// The private stage is removed once its data is published. One that cannot
// be is named with the reason, in upstream's words for a folder it cannot
// remove (FSFolderCopy), and the operation fails: it may hold extracted, even
// decrypted, data.
void removeStage(zpf::DestinationStage &stage, State &state) {
  if (const int error = stage.remove())
    state.message(zpf::user_text()(ZPF_TEXT("Cannot remove folder")) + " : " + zpf::user_error(error) +
                      " : " + stage.path.string(),
                  zpf::write_result(error));
}
bool validExtractOptions(const ZpfExtractOptions *options) {
  return options && options->abi_version == ZPF_EXTRACT_OPTIONS_VERSION &&
         options->struct_size == sizeof(*options) && options->path_mode >= 0 && options->path_mode <= 2 &&
         (options->path_mode != 2 || options->outside) && options->overwrite_mode >= 0 &&
         options->overwrite_mode <= 4 && options->eliminate_duplicate >= 0 &&
         options->eliminate_duplicate <= 1;
}
void askOutside(ZpfmFolder *folder, const std::vector<UInt32> &indices, const fs::path &destination,
                const std::string &archive, const ZpfExtractOptions &options, State &state) {
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agent = nullptr;
  if (indices.empty())
    return;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal ||
      internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_agentSpec)
    throw ZPFM_ERR_INTERNAL;
  const auto resolved = [](const fs::path &path) {
    std::error_code error;
    const auto found = zpf::os::weakly_canonical(path, error);
    if (error == std::errc::not_enough_memory)
      throw std::bad_alloc();
    return error ? path : found; // as stored: taken for outside, unless it is plainly inside
  };
  const auto inside = resolved(destination.lexically_normal());
  // Whether what is written into a folder goes outside the destination. The
  // place named for it is where it really is, links followed, down to the
  // first folder that is not there yet: one name for all that is made there.
  std::set<std::string> places;
  std::map<std::string, bool> seen;
  const auto outside = [&](const fs::path &into) {
    const auto known = seen.find(into.string());
    if (known != seen.end())
      return known->second;
    const auto full = resolved(into);
    const bool out = !within(full, inside);
    if (out) {
      fs::path place = "/";
      for (const auto &part : full.relative_path()) {
        place /= part;
        if (!zpf::os::is_directory(place))
          break;
      }
      places.insert(place.string());
    }
    seen.emplace(into.string(), out);
    return out;
  };
  auto *stored = agent->_agentSpec->GetArchive();
  CUIntVector real;
  agent->GetRealIndices(indices.data(), (UInt32)indices.size(), false, true, real);
  UInt64 files = 0;
  UStringVector parts;
  for (unsigned i = 0; i < real.Size(); ++i) {
    check(state.poll());
    NWindows::NCOM::CPropVariant kind;
    check(stored->GetProperty(real[i], kpidIsDir, &kind));
    const bool directory = kind.vt == VT_BOOL && kind.boolVal != VARIANT_FALSE;
    if (!writtenParts(agent, nullptr, real[i], directory, parts))
      throw ZPFM_ERR_DATA;
    fs::path path = "/";
    for (unsigned k = 0; k < parts.Size(); ++k)
      if (!parts[k].IsEmpty())
        path /= writtenText(parts[k]);
    // A folder that is there already is left as it is.
    if (directory) {
      if (!zpf::os::is_directory(path))
        outside(path);
    } else if (outside(path.parent_path()))
      ++files;
  }
  if (places.empty())
    return;
  // Names an archive chose: shown so that none can hide or reorder the text.
  const auto shown = [](const std::string &name) {
    std::string out(size_t(zpf_open_safety_escape(name.c_str(), nullptr, 0)) + 1, '\0');
    zpf_open_safety_escape(name.c_str(), out.data(), (int64_t)out.size());
    out.pop_back();
    return out;
  };
  const auto t = zpf::user_text();
  std::string text =
      shown(archive) + "\n\n" +
      t(ZPF_TEXT(
          "This archive stores original locations for its files. Extracting it with Absolute pathnames writes outside the folder you chose.")) +
      "\n\n" + t(ZPF_TEXT("Files written outside that folder: %1"), std::to_string(files).c_str()) + "\n\n" +
      t(ZPF_TEXT("Where they go:"));
  constexpr size_t kPlaces = 10;
  size_t listed = 0;
  for (const auto &place : places) {
    if (listed == kPlaces)
      break;
    text += "\n" + shown(place);
    ++listed;
  }
  if (places.size() > listed)
    text += "\n" + t(ZPF_TEXT("Other folders: %1"), std::to_string(places.size() - listed).c_str());
  const auto answer = options.outside(options.user, text.c_str());
  check(state.poll());
  if (answer < 0)
    throw answer;
  if (answer != 1)
    throw ZPFM_ERR_ABORTED;
}
} // namespace zpf_parts
extern "C" int64_t zpf_extract_run_abi_version(void) {
  return ZPF_EXTRACT_RUN_ABI_VERSION;
}
namespace {
bool validExtract(const ZpfExtractOptions *options, const ZpfmUpdateCallbacks *callbacks) {
  return validExtractOptions(options) &&
         (!callbacks || (callbacks->struct_size == sizeof(*callbacks) &&
                         callbacks->read.struct_size == sizeof(callbacks->read)));
}
// One archive: open it (asking for a password as needed), then destination()
// gives the folder to extract into and the folders beneath it the operation
// derived, made only now that the archive has opened (and, with absolute
// paths, the question about what goes outside it is answered), then stage and
// publish. "To all" answers stay in options and the accepted
// password in pw, for a next archive. opened tells whether the archive opened,
// unwritable whether its run stopped at its destination: a folder that could
// not be made or opened, a write into it that failed (no space, a file too
// large, another write error), or data that could not be published there.
// As upstream's Extract does, the archive's open errors and warnings are
// listed first and count as a failure, and a file that does not open as an
// archive is listed in upstream's words (OpenResult_GUI).
int64_t extractOne(const char *archive,
                   const std::function<std::pair<std::string, std::vector<std::string>>(
                       const std::function<std::string()> &)> &destination,
                   ZpfExtractOptions &options, ExtractPassword &pw, bool &opened, bool &unwritable,
                   const zpf::Text &words) {
  opened = false;
  unwritable = false;
  ZpfmUpdateCallbacks cb{sizeof(cb),
                         {sizeof(cb.read), &pw, ExtractPassword::progress, ExtractPassword::password},
                         ExtractPassword::event};
  // As 7zG's Extract (ExtractCallback.cpp BeforeOpen): the title names the
  // archive, and its failing items are listed after its path.
  ArchiveRow row{archive};
  ArchiveRowScope rowScope(row);
  State state{&cb.read, &cb};
  check(state.poll());
  check(state.event(ZPFM_UPDATE_ARCHIVE, archive, ZPFM_OK));
  State::ArchiveDone done{state};
  Context ctx;
  checkResult(zpfm_open(nullptr, &ctx.p));
  ZpfmFolder *folder = nullptr;
  int64_t r = zpfm_folder_open_with_callbacks(ctx.p, archive, &cb.read, &folder);
  if (r) {
    r = pw.openResult(r);
    // As upstream lists an archive that does not open, an encrypted one when
    // a password was asked (ExtractCallback.cpp).
    // A cancel by then, its return included, stops the batch, as upstream's
    // next check of its stop does (the next archive's BeforeOpen, or the
    // SetCompleted after the last, Extract.cpp); this State ends here.
    if (r == ZPFM_ERR_NO_FORMAT || r == ZPFM_ERR_WRONG_PASSWORD) {
      state.message(
          zpf::open_result_text(ctx.p->FailedOpen, archive, false, words, r == ZPFM_ERR_WRONG_PASSWORD), r);
      check(state.poll());
    }
    return r;
  }
  if (folder->Provider != ZPFM_PROVIDER_ARCHIVE_ROOT && folder->Provider != ZPFM_PROVIDER_ARCHIVE_INSIDE)
    return ZPFM_ERR_NOT_SUPPORTED;
  opened = true;
  const auto levels = zpf::arc_levels(folder->Folder);
  const auto openErrors = zpf::open_result_text(levels, archive, true, words);
  if (!openErrors.empty()) {
    state.message(openErrors, zpf::open_result_reason(levels, true));
    row.listed = true; // open errors name the archive (upstream's OpenResult)
  }
  UInt32 n = 0;
  check(folder->Folder->GetNumberOfItems(&n));
  std::vector<std::string> names;
  std::vector<const char *> ptrs, absolutes;
  std::vector<UInt32> branch; // the items stored with a leading '/', written there
  std::string text;
  for (UInt32 i = 0; i < n; ++i) {
    // Alternate streams are not restored (docs/limitations.md): an archive's
    // listed streams are left out of its items without a word.
    NWindows::NCOM::CPropVariant stream;
    check(folder->Folder->GetProperty(i, kpidIsAltStream, &stream));
    if (stream.vt == VT_BOOL && stream.boolVal != VARIANT_FALSE)
      continue;
    ZpfmProp p{};
    checkResult(zpf_item_prop(folder, i, ZPFM_ITEM_PROP_NAME, &p, text));
    if (p.kind != ZPFM_KIND_STR)
      return ZPFM_ERR_DATA;
    names.push_back(p.v.str);
    if (options.path_mode == 2 && zpf::archiveBranch(names.back()))
      branch.push_back(i);
  }
  for (auto &name : names)
    (options.path_mode == 2 && zpf::archiveBranch(name) ? absolutes : ptrs).push_back(name.c_str());
  const auto [chosen, leaves] = destination([&] { return archiveDefaultName(folder); });
  fs::path target = chosen;
  for (const auto &leaf : leaves)
    target /= leaf;
  askOutside(folder, branch, target, archive, options, state);
  unwritable = true; // until the destination is made
  const auto made = makeDestination(chosen, leaves, pw.original);
  const auto &out = made.walk;
  // A destination made that cannot be opened, or take the private stage, ends
  // this archive only, as a file upstream cannot write there does
  // (ExtractCallback.cpp ExtractResult lists it and goes on); a full disk met
  // making the stage ends the batch by its result (zpf_extract_batch).
  unwritable = false;
  ExtractFd root(openOutput(out, &cb));
  if (ptrs.empty() && absolutes.empty())
    return state.failures.empty() ? ZPFM_OK : state.failures.front().result;
  // The items that go into the destination, then those that go to the paths
  // they are stored with, each staged in the destination. ended: what stopped
  // the first stops the archive.
  bool ended = false;
  const auto run = [&](const std::vector<const char *> &ptrs, bool absolute) -> int64_t {
    // Reuse a successful header password.
    if (pw.used)
      pw.available = true;
    std::optional<zpf::DestinationStage> made_stage;
    makeStage(made_stage, root.fd, out, &cb);
    auto &stage = *made_stage;
    StagedSelection staged;
    staged.available = stage.available();
    staged.shown = absolute ? "/" : made.shown;
    // One more stage holds every pass of twins, each in a folder of its own.
    std::vector<std::unique_ptr<zpf::DestinationStage>> passes;
    staged.nextStage = [&]() -> zpf::DestinationStage & {
      if (passes.empty())
        passes.push_back(std::make_unique<zpf::DestinationStage>(root.fd, out, &cb));
      return *passes.back();
    };
    int64_t r = transfer(archive, stage.path.c_str(), ptrs.data(), ptrs.size(), 0, &cb.read, &cb, false,
                         nullptr, &staged);
    if (pw.stopped)
      r = pw.stopped;
    // What stopped staging, not an item that failed and was listed (upstream
    // lists those and goes on): a write that ran out of space stops the batch,
    // as upstream's ExtractResult stops at a full disk; one that made a file too
    // large or met a read-only filesystem (zpf_map_hresult) ends this archive,
    // listed, as upstream lists a file it cannot write and goes on to the next.
    const int64_t stop = staged.input.empty() ? r : staged.stopped;
    unwritable = stop == ZPF_EXTRACT_ERR_NO_SPACE || stop == ZPFM_ERR_NO_SPACE;
    ended = stop != ZPFM_OK || r == ZPFM_ERR_ABORTED || staged.withheld;
    // Nothing was staged when the selection could not be read at all.
    if (staged.input.empty())
      return r;
    // A partial file that could not be taken out of the stage: nothing staged
    // is published (transfer_zpfm.cpp, dropPartial).
    if (staged.withheld) {
      removeStage(stage, state);
      for (const auto &pass : passes)
        removeStage(*pass, state);
      return r;
    }
    // Everything staged is published, as upstream keeps what it extracted.
    // After a cancel nothing more is asked and nothing existing is replaced.
    ZpfExtractOptions publishOptions = options;
    if (options.path_mode == 2)
      publishOptions.eliminate_duplicate = 0; // as upstream (Extract.cpp)
    ZpfmUpdateCallbacks quiet = cb;
    State quietState{&quiet.read, &quiet};
    if (r == ZPFM_ERR_ABORTED) {
      publishOptions.overwrite_mode = 2;
      quiet.read.progress = nullptr;
    }
    ExtractWriter writer{r == ZPFM_ERR_ABORTED ? quietState : state, publishOptions, root.fd};
    writer.stageNames.insert(stage.name);
    for (const auto &pass : passes)
      writer.stageNames.insert(pass->name);
    const auto container = physicalContainer(archive);
    if (!zpf::quarantine_of_archive(container.string(), zpf::os::is_regular_file(container),
                                    writer.quarantine))
      throw writer.state.unmarked(container.string(), errno);
    try {
      std::optional<ExtractFd> system;
      if (absolute)
        system.emplace(openOutput("/", &cb));
      writer.absolute = absolute;
      writer.publish(stage.fd, staged.input.lexically_relative(stage.path), staged.names,
                     absolute ? system->fd : root.fd, absolute ? "/" : made.shown.c_str(), staged.twins);
    } catch (...) {
      unwritable = true;
      throw;
    }
    if (r != ZPFM_ERR_ABORTED)
      options.overwrite_mode = writer.policy; // a "to all" answer holds for the next archive
    // Success means the published data is on disk. The stage is on the
    // destination's filesystem, and readable where the destination may not be.
    if (!writer.state.published.note(stage.fd) || !writer.state.published.flush()) {
      const int error = errno;
      unwritable = true;
      return writer.state.unwritable(made.shown, error);
    }
    removeStage(stage, writer.state);
    for (const auto &pass : passes)
      removeStage(*pass, writer.state);
    if (!r && !writer.state.failures.empty())
      return writer.state.failures.front().result;
    return r;
  };
  r = ptrs.empty() ? ZPFM_OK : run(ptrs, false);
  if (absolutes.empty() || ended)
    return r;
  const int64_t second = run(absolutes, true);
  return ended || !r ? second : r;
}
int64_t extractResult(const std::function<int64_t()> &run) {
  try {
    return run();
  } catch (int64_t r) {
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    return zpf::system_result(e.code(), ZPFM_ERR_WRITE);
  } catch (...) {
    return zpf::abi_exception();
  }
}
} // namespace
extern "C" int64_t zpf_extract_destination_make(const char *path, const char *leaf,
                                                const ZpfmUpdateCallbacks *callbacks, char *out,
                                                int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!path || path[0] != '/' || capacity < 0 || (!out && capacity) ||
        (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                       callbacks->read.struct_size != sizeof(callbacks->read))))
      return ZPFM_ERR_INVALID_ARG;
    return extractResult(
        [&] { return zpf::copyText(makeDestination(path, leaf, callbacks).walk, out, capacity); });
  });
}
// Several archives in one operation, as upstream's Extract runs them: every
// archive must exist before any is extracted; one that does not open is
// reported and the next is extracted; each folder is made once its archive has
// opened; a cancel, running out of memory, a full disk or a folder that cannot
// be made stops the batch, as upstream's Extract stops at them; a file that
// cannot be written otherwise, or a destination that cannot be opened, ends
// its archive, listed, and the next is extracted, as upstream's ExtractResult
// goes on.
extern "C" int64_t zpf_extract_batch(const char *const *archives, int64_t count, const char *destination,
                                     const char *const *folders, const ZpfExtractOptions *options,
                                     const ZpfmUpdateCallbacks *callbacks) {
  return zpf_extract_batch_text(archives, count, destination, folders, options, callbacks, nullptr, nullptr);
}
extern "C" int64_t zpf_extract_batch_text(const char *const *archives, int64_t count, const char *destination,
                                          const char *const *folders, const ZpfExtractOptions *options,
                                          const ZpfmUpdateCallbacks *callbacks, ZpfTextLookup lookup,
                                          void *textUser) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    if (!archives || count <= 0 || !destination || destination[0] != '/' || !validExtract(options, callbacks))
      return ZPFM_ERR_INVALID_ARG;
    for (int64_t i = 0; i < count; ++i) {
      if (!archives[i] || !*archives[i])
        return ZPFM_ERR_INVALID_ARG;
      if (folders) {
        const std::string leaf = folders[i] ? folders[i] : "";
        if (leaf.empty() || leaf == "." || leaf == ".." || leaf.find('/') != std::string::npos)
          return ZPFM_ERR_INVALID_ARG;
      }
    }
    const auto report = [&](int64_t kind, const std::string &path, int64_t result) {
      if (callbacks && callbacks->event)
        callbacks->event(callbacks->read.user, kind, path.c_str(), result);
    };
    std::lock_guard<std::recursive_mutex> lock(archiveMutationMutex);
    // Upstream finds every archive before extracting any ("Cannot find archive file").
    for (int64_t i = 0; i < count; ++i) {
      struct stat st{};
      if (zpf::os::stat(archives[i], &st) || S_ISDIR(st.st_mode)) {
        const auto reason = S_ISDIR(st.st_mode) ? ZPFM_ERR_NOT_FOUND : zpf::read_result();
        report(ZPFM_UPDATE_ERROR, archives[i], reason);
        return reason;
      }
    }
    ExtractPassword pw{callbacks, options->password ? options->password : "", options->password != nullptr};
    bool known = options->password != nullptr; // a password to try first
    SeveralArchives several(count > 1);
    ZpfExtractOptions shared = *options;
    int64_t first = ZPFM_OK;
    for (int64_t i = 0; i < count; ++i) {
      // What an earlier archive went on past is no stop of this one.
      zpf::forget_went_on();
      pw.begin();
      pw.stopped = ZPFM_OK;
      pw.available = known;
      bool opened = false, unwritable = false;
      const auto r = extractResult([&] {
        return extractOne(archives[i],
                          [&](const std::function<std::string()> &name) {
                            // As upstream makes the output folder (CreateComplexDir)
                            // once the archive has opened, its name filled in for '*'.
                            auto [path, leaves] = filledDestination(destination, name);
                            if (folders)
                              leaves.emplace_back(folders[i]);
                            return std::make_pair(path, leaves);
                          },
                          shared, pw, opened, unwritable, {lookup, textUser});
      });
      known = known || pw.answered;
      // An archive that does not open is reported with its path, and the next one
      // is extracted, as upstream does. One that is not an archive is already
      // listed in upstream's words.
      if (!opened && r != ZPFM_OK && r != ZPFM_ERR_ABORTED && r != ZPFM_ERR_NO_FORMAT &&
          r != ZPFM_ERR_WRONG_PASSWORD)
        report(ZPFM_UPDATE_ERROR, archives[i], r);
      // A full disk, a folder that cannot be made or files that cannot be put
      // in place end the batch, as upstream's Extract ends at the first two
      // (RINOK(DecompressArchive(...))); running out of memory too, where
      // upstream goes on. A full disk is either code: making the private
      // stage gives the second.
      if (r == ZPFM_ERR_ABORTED || r == ZPF_EXTRACT_ERR_NO_SPACE || r == ZPFM_ERR_NO_SPACE ||
          r == ZPFM_ERR_NO_MEM || (r && unwritable))
        return r;
      if (r && !first)
        first = r;
    }
    return first ? zpf::went_on(first) : first;
  }));
}
