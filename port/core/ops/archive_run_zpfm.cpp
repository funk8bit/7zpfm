// Archive creation (zpfm_archive.h), and an archive's comment and what can
// change it.
#include "operation_parts.hpp"
using namespace zpf_parts;

// Archive ABI: shares callback/error handling and input validation with transfer.
extern "C" int64_t zpf_archive_abi_version() {
  return ZPF_ARCHIVE_ABI_VERSION;
}

#include <cstring>
extern "C" int64_t zpf_archive_get_comment(ZpfmFolder *folder, int64_t item, char *buffer, int64_t capacity) {
  ZpfCtxUse use(folder);
  if (!folder || item < 0 || capacity < 0 || (!buffer && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    UInt32 count = 0;
    check(folder->Folder->GetNumberOfItems(&count));
    if (item >= count)
      return ZPFM_ERR_INVALID_ARG;
    NWindows::NCOM::CPropVariant p;
    check(folder->Folder->GetProperty((UInt32)item, kpidComment, &p));
    if (p.vt != VT_EMPTY && p.vt != VT_BSTR)
      return ZPFM_ERR_NOT_SUPPORTED;
    std::string text = p.vt == VT_BSTR ? utf8(p.bstrVal) : std::string();
    if (buffer) {
      if (capacity <= (int64_t)text.size())
        return ZPFM_ERR_INVALID_ARG;
      std::memcpy(buffer, text.c_str(), text.size() + 1);
    }
    return text.size();
  });
}

// The type of an archive view ("7-Zip.<format>"), empty for anything else. A
// view that cannot answer for want of memory throws: what it supports is never
// decided by that.
static UString archiveType(ZpfmFolder *folder) {
  if (!folder ||
      (folder->Provider != ZPFM_PROVIDER_ARCHIVE_ROOT && folder->Provider != ZPFM_PROVIDER_ARCHIVE_INSIDE))
    return UString();
  NWindows::NCOM::CPropVariant p;
  const HRESULT h = folder->Folder->GetFolderProperty(kpidType, &p);
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  return h == S_OK && p.vt == VT_BSTR ? UString(p.bstrVal) : UString();
}
bool zpf_archive_can_comment(ZpfmFolder *folder) {
  return archiveType(folder) == L"7-Zip.zip";
}
bool zpf_archive_is_hash(ZpfmFolder *folder) {
  if (!folder ||
      (folder->Provider != ZPFM_PROVIDER_ARCHIVE_ROOT && folder->Provider != ZPFM_PROVIDER_ARCHIVE_INSIDE))
    return false;
  NWindows::NCOM::CPropVariant p;
  const HRESULT h = folder->Folder->GetFolderProperty(kpidIsHash, &p);
  if (h == E_OUTOFMEMORY)
    throw std::bad_alloc();
  return h == S_OK && p.vt == VT_BOOL && p.boolVal != VARIANT_FALSE;
}

// The handler of an archive view, from its type ("7-Zip.<format>"); null for
// anything else.
const CArcInfoEx *archiveHandler(ZpfmFolder *folder) {
  const UString type = archiveType(folder);
  if (type.IsEmpty())
    return nullptr;
  const UString prefix("7-Zip.");
  if (!type.IsPrefixedBy(prefix))
    return nullptr;
  const int index = g_CodecsObj->FindFormatForArchiveType(UString(type.Ptr(prefix.Len())));
  return index < 0 ? nullptr : &g_CodecsObj->Formats[index];
}
// A handler that writes archives and names its items. A single-stream handler
// (kKeepName) takes its one item's name from the archive's.
bool zpf_archive_can_update(ZpfmFolder *folder) {
  const auto handler = archiveHandler(folder);
  return handler && handler->UpdateEnabled && !handler->Flags_KeepName();
}
// gzip stores its one item's name, and its update writes a new one.
bool zpf_archive_can_rename(ZpfmFolder *folder) {
  const auto handler = archiveHandler(folder);
  return zpf_archive_can_update(folder) ||
         (handler && handler->UpdateEnabled && handler->Name.IsEqualTo_Ascii_NoCase("gzip"));
}

static bool validCommentUtf8(const char *text) {
  auto p = reinterpret_cast<const unsigned char *>(text);
  while (*p) {
    unsigned c = *p++, n = 0, min = 0;
    if (c < 0x80)
      continue;
    if (c >= 0xc2 && c <= 0xdf) {
      c &= 31;
      n = 1;
      min = 0x80;
    } else if (c >= 0xe0 && c <= 0xef) {
      c &= 15;
      n = 2;
      min = 0x800;
    } else if (c >= 0xf0 && c <= 0xf4) {
      c &= 7;
      n = 3;
      min = 0x10000;
    } else
      return false;
    while (n--) {
      if ((*p & 0xc0) != 0x80)
        return false;
      c = (c << 6) | (*p++ & 63);
    }
    if (c < min || c > 0x10ffff || (c >= 0xd800 && c <= 0xdfff))
      return false;
  }
  return true;
}

// An archive item's comment: a ZIP item comment's field holds 65535 bytes,
// valid UTF-8 without NUL.
extern "C" int64_t zpf_operation_comment_check(const char *comment, int64_t size) {
  return zpf::entry([&]() -> int64_t {
    if (!comment || size < 0 || size > 65535 || std::memchr(comment, 0, size_t(size)))
      return ZPFM_ERR_INVALID_ARG;
    return validCommentUtf8(std::string(comment, size_t(size)).c_str()) ? ZPFM_OK : ZPFM_ERR_INVALID_ARG;
  });
}
// As upstream's update opens an existing archive (Update.cpp: Open_Strict,
// then OpenResult) before changing it: as the chosen format, with the dialog's
// password, or one asked for, and with its volumes. One that does not open, or
// opens with errors, is listed in upstream's words with its path and not
// updated ("Cannot open encrypted archive" once a password was asked); its
// warnings are listed too. A volume set and an archive with data after its end
// are not updated either. opening receives the password that opened it, when
// one was asked for or given: the update uses it, as upstream uses one password.
static int64_t checkUpdateOpen(const fs::path &archive, const char *format, const char *dialogPassword,
                               const ZpfmUpdateCallbacks *callbacks, State &state, std::string &opening,
                               bool &hasOpening) {
  zpf::PasswordRetry pw{callbacks, dialogPassword ? dialogPassword : "", dialogPassword != nullptr};
  pw.answered = dialogPassword != nullptr;
  // The archive is opened to be changed: upstream's update question.
  zpf::PasswordQuestionScope kind(ZPF_PASSWORD_QUESTION_UPDATE);
  auto asking = pw.callbacks();
  // No question of the caller's own: an archive that needs one fails as the
  // engine says.
  if (!callbacks || !callbacks->read.password)
    asking.read.password = dialogPassword ? zpf::PasswordRetry::password : nullptr;
  Context ctx;
  checkResult(zpfm_open(nullptr, &ctx.p));
  ZpfmFolder *folder = nullptr;
  int64_t opened = zpf_open_format(ctx.p, archive.c_str(), format, &asking.read, &folder);
  if (opened)
    opened = pw.openResult(opened);
  if (opened == ZPFM_ERR_ABORTED)
    return opened;
  if (opened) {
    // As upstream's OpenResult_GUI: an encrypted archive once its password was
    // asked (PasswordWasAsked).
    const bool encrypted = pw.used || opened == ZPFM_ERR_WRONG_PASSWORD;
    const auto text =
        zpf::open_result_text(ctx.p->FailedOpen, archive.string(), false, zpf::user_text(), encrypted);
    if (!text.empty())
      state.message(text, opened);
    else
      state.event(ZPFM_UPDATE_ERROR, archive.string(), opened);
    return opened;
  }
  const auto levels = zpf::arc_levels(folder->Folder);
  bool errors = false;
  for (size_t i = 0; i + 1 < levels.size(); ++i)
    errors = errors || levels[i].errorFlags || !levels[i].error.empty() || !levels[i].errorType.empty();
  const auto report = zpf::open_result_text(levels, archive.string(), true, zpf::user_text());
  if (!report.empty())
    state.message(report, errors ? zpf::open_result_reason(levels, true) : ZPFM_OK);
  if (errors)
    return zpf::open_result_reason(levels, true);
  if (pw.used) {
    opening = pw.initial;
    hasOpening = true;
  }
  CMyComPtr<IArchiveFolderInternal> internal;
  CAgentFolder *agentFolder = nullptr;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) == S_OK && internal)
    internal->GetAgentFolder(&agentFolder);
  if (!agentFolder || !agentFolder->_agentSpec)
    return ZPFM_OK;
  const auto &link = agentFolder->_agentSpec->_archiveLink;
  const char *refusal = nullptr;
  if (link.VolumePaths.Size() > 1)
    refusal = ZPF_TEXT("Updating for multivolume archives is not implemented");
  else if (!link.Arcs.IsEmpty() && link.Arcs.Back().ErrorInfo.ThereIsTail)
    refusal = ZPF_TEXT("There is some data block after the end of the archive");
  if (!refusal)
    return ZPFM_OK;
  state.message(zpf::user_text()(refusal) + " : " + archive.string(), ZPFM_ERR_NOT_SUPPORTED);
  return ZPFM_ERR_NOT_SUPPORTED;
}
extern "C" int64_t zpf_archive_run_advanced(const char *source, const char *destination,
                                            const char *const *items, int64_t count,
                                            const ZpfArchiveOptions *options, const ZpfArchivePolicy *policy,
                                            int64_t mode, const char *volumeText,
                                            const ZpfArchiveAdvanced *advanced,
                                            const ZpfmUpdateCallbacks *callbacks) {
  return zpf_archive_run_advanced_progress(source, destination, items, count, options, policy, mode,
                                           volumeText, advanced, callbacks, nullptr, nullptr);
}
namespace {
using AgentPtr = CMyComPtr2_Create<IInFolderArchive, CAgent>;
using UpdatePtr = CMyComPtr2_Create<IFolderArchiveUpdateCallback, Update>;
// An archive's creation or update (zpf_archive_run_advanced_progress) in its
// phases, from the arguments its checks accepted. The arguments come first,
// then what the checks settled.
struct ArchiveCreation {
  const char *source, *destination;
  const char *const *items;
  int64_t count;
  const ZpfArchiveOptions *options;
  const ZpfArchivePolicy *policy;
  int64_t mode;
  const char *volumeText;
  const ZpfArchiveAdvanced *advanced;
  const ZpfmUpdateCallbacks *callbacks;
  void *progressUser;
  ZpfArchiveProgressFn progressObserver;
  bool follow, storeLinks;
  const CRecordVector<UInt64> &volumeSizes;
  State state{callbacks ? &callbacks->read : nullptr};
  std::set<std::string> omitted{};
  // Mounts in the sources, which Delete after compression never empties.
  std::vector<std::string> mounted{};
  // A file stored without what was asked of it (its creation time, or its
  // access time kept), listed once for each; the archive is still made.
  std::set<std::pair<int64_t, std::string>> warned{};
  // With links followed: the folder the inputs are named from, and the
  // folders links lead to (where the archive may not be written).
  fs::path base{};
  std::vector<fs::path> linkedFolders{};
  // The selected items and the folders links lead to, as the kernel resolves
  // them: the archive is not written inside one, nor its temporary.
  std::vector<fs::path> inputFolders{};
  bool singleStream = false;
  fs::path src{}, dst{};
  bool exists = false;
  std::vector<UString> names{};
  std::vector<const wchar_t *> ptrs{};
  std::vector<SourceEntry> original{};
  // The folders the selected items are in: the panel's, or in Flat View
  // ones below it, where the archive's names start; each source's and
  // each selected name's (seen) index among them.
  std::vector<fs::path> folders{};
  std::map<std::string, size_t> folderIndex{};
  std::vector<size_t> bases{}, seenFolders{};
  std::vector<std::string> seen{};
  // -stl, as upstream's update: the newest time of the archive's items
  // and of the files read, which the scan takes (archive_scan.hpp).
  std::optional<timespec> latestTime{};
  std::vector<fs::path> committedOutputs{};
  // The sources Delete after compression removed.
  std::set<std::string> deleted{};

  int64_t perform();
  void skipInput(const fs::path &path, int64_t reason);
  void warn(int64_t kind, const fs::path &path, int64_t reason);
  bool include(const fs::path &path);
  void preflight(const fs::path &path);
  int64_t create();
  int64_t checkDestination();
  int64_t takeInputs();
  void stableInputs();
  void changedInputs();
  void archiveTime(const fs::path &archive);
  void noInputs();
  int64_t openToUpdate(AgentPtr &agent, UpdatePtr &cb, CMyComPtr<IFolderFolder> &root, const UString &format,
                       bool &hasOpening);
  int64_t setProperties(AgentPtr &agent, int index);
  int64_t writeVolumes(AgentPtr &agent, UpdatePtr &cb, int index, const Byte *actions, ZpfArchiveScan &scan);
  int64_t writeArchive(AgentPtr &agent, UpdatePtr &cb, int index, const Byte *actions, ZpfArchiveScan &scan,
                       CWorkDirTempFile &temp);
  int64_t finish(const fs::path &archive);
  int64_t retained(int64_t reason);
  int64_t deleteSources(const fs::path &archive);
  int64_t compareCopy(const fs::path &archive, std::unique_ptr<FolderStage> &verification,
                      std::vector<ZpfArchiveIdentity> &identities);
};

int64_t ArchiveCreation::perform() {
  state.update = callbacks;
  if (progressObserver) {
    state.observer = progressObserver;
    state.observerUser = progressUser;
  }
  state.skipUnreadable = true;
  state.addMessages = true;
  return zpf::entry([&]() -> int64_t {
    try {
      return create();
    } catch (const fs::filesystem_error &e) {
      return e.code() == std::errc::no_such_file_or_directory ? ZPFM_ERR_NOT_FOUND
                                                              : zpf::system_result(e.code(), ZPFM_ERR_WRITE);
    }
  });
}

// An input left out, listed once with its reason; the archive is still made.
void ArchiveCreation::skipInput(const fs::path &path, int64_t reason) {
  if (omitted.insert(path.string()).second && state.reportedSkips.insert(path.string()).second)
    check(state.event(ZPF_ARCHIVE_INPUT_SKIPPED, wide(path.string()), reason));
}
void ArchiveCreation::warn(int64_t kind, const fs::path &path, int64_t reason) {
  if (warned.insert({kind, path.string()}).second)
    check(state.event(kind, wide(path.string()), reason));
}
bool ArchiveCreation::include(const fs::path &path) {
  check(state.poll());
  // As upstream's scan (EnumDirItems, ScanError): an entry that cannot be
  // examined, or has gone since it was listed, is left out with its reason;
  // with links followed, so is a link that leads nowhere.
  std::error_code unexamined;
  auto status = follow ? zpf::os::status(path, unexamined) : zpf::os::symlink_status(path, unexamined);
  zpf::os::ends_on_out_of_memory(unexamined);
  if (unexamined || status.type() == fs::file_type::not_found) {
    skipInput(path, unexamined ? zpf::read_result(unexamined.value()) : ZPFM_ERR_NOT_FOUND);
    return false;
  }
  // A named pipe, device or socket, or one a link leads to, is never read
  // (a read could wait without end): it is left out with its reason, as an
  // input that cannot be read is.
  if (!zpf::os::is_symlink(status) && !zpf::os::is_regular_file(status) && !zpf::os::is_directory(status)) {
    skipInput(path, ZPFM_ERR_NOT_REGULAR);
    return false;
  }
  // A file the system gives no birth time for keeps upstream's creation
  // time, its inode change time (zpf_agent_scan_filter), and is listed.
  if (advanced && advanced->ctime == 1 &&
      !(zpf::os::is_symlink(status) && policy && policy->skip_symbolic_links)) {
    timespec birth{};
    if (!zpf::path_birthtime(path.c_str(), birth, follow))
      warn(ZPF_ARCHIVE_BIRTH_TIME_UNAVAILABLE, path, ZPFM_ERR_NOT_SUPPORTED);
  }
  if (zpf::os::is_symlink(status)) {
    if (policy && policy->skip_symbolic_links) {
      if (omitted.insert(path.string()).second)
        check(state.event(ZPF_ARCHIVE_LINK_SKIPPED, wide(path.string())));
      return false;
    }
    if (storeLinks)
      return true;
    check(state.event(ZPF_ARCHIVE_LINK_REJECTED, wide(path.string()), ZPFM_ERR_NOT_SUPPORTED));
    throw ZPFM_ERR_NOT_SUPPORTED;
  }
  if (advanced && advanced->preserve_atime && zpf::os::is_regular_file(status)) {
    int fd = zpf::os::open_preserving_atime(path.c_str(), O_RDONLY | (follow ? 0 : O_NOFOLLOW), 0, true);
    // Linux refuses O_NOATIME with EPERM to a non-owner, and macOS keeps
    // access times only where its filesystem does not update them
    // (ENOTSUP): the file is readable, but its access time cannot be kept,
    // so it is stored as upstream stores it (opened again without the
    // option) and listed. Running out of memory or of descriptors stops
    // the Add, as upstream's read stops for EMFILE; any other failure
    // (EACCES: unreadable) leaves the file out with its reason.
    if (fd < 0) {
      const int error = errno;
      if (error == ENOMEM)
        throw std::bad_alloc(); // out of memory ends the operation
      if (zpf::limit_result(error))
        throw state.stop(path.string(), error);
      if (error != EPERM && error != ENOTSUP) {
        skipInput(path, zpf::read_result(error));
        return false;
      }
      warn(ZPF_ARCHIVE_ATIME_UNAVAILABLE, path, zpf::read_result(error));
    } else
      ::close(fd);
  }
  return true;
}
void ArchiveCreation::preflight(const fs::path &path) {
  std::error_code error;
  const auto own = zpf::os::symlink_status(path, error);
  zpf::os::ends_on_out_of_memory(error);
  // A link back into a folder it is reached through is left out, as the
  // scan leaves it out (zpf::leads_back). One that leads nowhere is left out
  // by include; out of memory ends the operation.
  struct stat target{};
  bool linked = follow && !error && zpf::os::is_symlink(own);
  if (linked && zpf::os::stat(path.c_str(), &target)) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    linked = false;
  }
  if (linked && S_ISDIR(target.st_mode) &&
      zpf::leads_back(base.string(), path.string(), target.st_dev, target.st_ino)) {
    skipInput(path, ZPFM_ERR_LINK_BACK);
    return;
  }
  if (!include(path))
    return;
  const auto seen = follow ? zpf::os::status(path, error) : zpf::os::symlink_status(path, error);
  zpf::os::ends_on_out_of_memory(error);
  if (!zpf::os::is_directory(seen) || error)
    return;
  if (linked)
    linkedFolders.push_back(zpf::os::canonical(path));
  // A folder that cannot be listed is reported by upstream's scan.
  std::vector<std::string> children;
  zpf::list_names(path.c_str(), children, linked);
  for (const auto &child : children)
    preflight(path / child);
}

int64_t ArchiveCreation::create() {
  // The title names the archive, as 7zG's StartArchive does, and the
  // inputs are scanned first (StartScanning: "Scanning...").
  check(state.event(ZPFM_UPDATE_ARCHIVE, std::string(destination), ZPFM_OK));
  check(state.event(ZPFM_UPDATE_SCAN, std::string(), ZPFM_OK));
  check(state.poll());
  const std::string_view selectedFormat = options->format;
  singleStream = selectedFormat == "gzip" || selectedFormat == "bzip2" || selectedFormat == "xz";
  if (singleStream && count != 1) {
    check(state.event(ZPF_ARCHIVE_SINGLE_FILE_REQUIRED, wide(source), ZPFM_ERR_INVALID_ARG));
    return ZPFM_ERR_INVALID_ARG;
  }
  src = zpf::os::canonical(source);
  dst = fs::path(destination);
  if (!zpf::os::is_directory(src) || !dst.is_absolute() || dst.filename().empty())
    return ZPFM_ERR_INVALID_ARG;
  base = src;
  // Folders on the way that do not exist yet are made once the inputs, the
  // format and its properties are accepted (below), as upstream's update
  // makes them after it sets its properties (CreateComplexDir).
  dst = zpf::os::weakly_canonical(dst.parent_path()) / dst.filename();
  const bool parentExists = zpf::os::is_directory(dst.parent_path());
  if (const int64_t refused = checkDestination())
    return refused;
  if (const int64_t refused = takeInputs())
    return refused;
  if (names.empty())
    noInputs();
  for (auto &name : names)
    ptrs.push_back(name.Ptr());
  check(LoadGlobalCodecs());
  const auto format = wide(options->format);
  const int index = g_CodecsObj->FindFormatForArchiveType(format);
  if (index < 0 || !g_CodecsObj->Formats[index].UpdateEnabled)
    return ZPFM_ERR_NOT_SUPPORTED;
  AgentPtr agent;
  UpdatePtr cb;
  cb->state = &state;
  CMyComPtr<IFolderFolder> root;
  // The password that opened the archive, which the update keeps.
  bool hasOpening = false;
  // Replace runs as if there were no archive: the old one is not opened, and
  // the new one takes its place only at the commit (writeArchive).
  if (exists && options->replace == ZPF_ARCHIVE_EXISTING_UPDATE) {
    if (const int64_t refused = openToUpdate(agent, cb, root, format, hasOpening))
      return refused;
  } else
    check(agent.ClsPtr()->SetFolder(nullptr));
  if (options->password && !hasOpening) {
    state.password = options->password;
    state.hasPassword = true;
  }
  check(agent.ClsPtr()->SetFiles(wide(src.string() + "/"), ptrs.data(), ptrs.size()));
  if (const int64_t refused = setProperties(agent, index))
    return refused;
  if (!parentExists) {
    std::error_code made;
    zpf::os::create_directories(dst.parent_path(), made);
    if (made)
      return state.uncreatable(dst.parent_path().string(), made.value());
    dst = zpf::os::canonical(dst.parent_path()) / dst.filename();
  }
  CWorkDirTempFile temp;
  {
    // A working folder inside an input is not used (commit_failure.hpp).
    const zpf::CommitInputs inside = [this](const fs::path &folder) {
      for (const auto &input : inputFolders)
        if (within(folder, input))
          return true;
      return false;
    };
    struct Inputs {
      ~Inputs() { zpf::commit_inputs() = nullptr; }
    } inputs;
    zpf::commit_inputs() = &inside;
    checkCommit(temp.CreateTempFile(zpf::os::fstring(dst.string())), state);
  }
  Byte actions[NUpdateArchive::NPairState::kNumValues];
  const NUpdateArchive::CActionSet *sets[] = {
      &NUpdateArchive::k_ActionSet_Add, &NUpdateArchive::k_ActionSet_Update,
      &NUpdateArchive::k_ActionSet_Fresh, &NUpdateArchive::k_ActionSet_Sync};
  for (unsigned i = 0; i < NUpdateArchive::NPairState::kNumValues; ++i)
    actions[i] = (Byte)sets[mode]->StateActions[i];
  ZpfArchiveScan scan{[this](const std::string &path) { return include(fs::path(path)); },
                      [this] { noInputs(); }};
  scan.unreadable = [this](const std::string &path, int64_t result) {
    skipInput(fs::path(path), result);
  };
  if (advanced) {
    scan.hardLinks = advanced->hard_links;
    scan.preserveATime = advanced->preserve_atime;
    scan.pathMode = advanced->path_mode;
    scan.latestTime = advanced->latest_archive_time;
  }
  scan.follow = follow;
  scan.base = src.string();
  ZpfArchiveScanScope scanScope(&scan);
  if (volumeText)
    return writeVolumes(agent, cb, index, actions, scan);
  return writeArchive(agent, cb, index, actions, scan, temp);
}

int64_t ArchiveCreation::checkDestination() {
  // As upstream's update, volumes refuse an existing first volume, then
  // an existing archive without a number, a file or a folder: an archive
  // is never updated into volumes (Update.cpp).
  if (volumeText && zpf::os::exists(zpf::os::symlink_status(fs::path(dst.string() + ".001")))) {
    state.message(zpf::user_text()(ZPF_TEXT("Updating for multivolume archives is not implemented")) + " : " +
                      dst.string() + ".001",
                  ZPFM_ERR_NOT_SUPPORTED);
    return ZPFM_ERR_NOT_SUPPORTED;
  }
  const auto outputStatus = zpf::os::symlink_status(dst);
  if (volumeText && zpf::os::exists(outputStatus)) {
    state.message(zpf::user_text()(ZPF_TEXT("The file already exists")) + " : " + zpf::user_error(EEXIST) +
                      " : " + dst.string(),
                  ZPFM_ERR_EXISTS);
    return ZPFM_ERR_EXISTS;
  }
  exists = !volumeText && zpf::os::exists(outputStatus);
  // As upstream's update names a folder in the archive's place.
  if (exists && zpf::os::is_directory(outputStatus)) {
    state.message(zpf::user_text()(ZPF_TEXT("There is a folder with the name of archive")) + " : " +
                      zpf::user_error(EISDIR) + " : " + dst.string(),
                  ZPFM_ERR_EXISTS);
    return ZPFM_ERR_EXISTS;
  }
  // An archive named by a link, or another special file, is not updated
  // (DIVERGENCES.md: 7zFM puts the new archive in the link's place).
  if (exists && !zpf::os::is_regular_file(outputStatus)) {
    state.message(zpf::user_text()(ZPF_TEXT("The archive to update is not a regular file")) + " : " +
                      dst.string(),
                  ZPFM_ERR_NOT_SUPPORTED);
    return ZPFM_ERR_NOT_SUPPORTED;
  }
  if (exists && !options->replace) {
    state.message(zpf::user_text()(ZPF_TEXT("The file already exists")) + " : " + dst.string(),
                  ZPFM_ERR_EXISTS);
    return ZPFM_ERR_EXISTS;
  }
  // As upstream's update, a write-protected archive is not updated (checked
  // again when the update is put in place).
  if (exists && (outputStatus.permissions() & (fs::perms::owner_write | fs::perms::group_write |
                                               fs::perms::others_write)) == fs::perms::none) {
    state.message(zpf::user_text()(ZPF_TEXT("The file is read-only")) + " : " + zpf::user_error(EACCES) +
                      " : " + dst.string(),
                  ZPFM_ERR_ACCESS);
    return ZPFM_ERR_ACCESS;
  }
  return ZPFM_OK;
}

int64_t ArchiveCreation::takeInputs() {
  for (int64_t i = 0; i < count; ++i) {
    if (!items[i])
      return ZPFM_ERR_INVALID_ARG;
    std::string name(items[i]);
    // An item of the folder, or in Flat View of a folder below it, which
    // upstream's scan stores by its own name in relative mode (EnumerateItems2).
    // A name given twice is scanned twice, and the update refuses the two,
    // as upstream's refuses a path given twice ("Duplicate filename on disk").
    checkItemName(src.c_str(), name, state.update);
    check(state.poll());
    seen.push_back(name);
    const fs::path item(name);
    const auto folder = item.has_parent_path() ? src / item.parent_path() : src;
    const auto known = folderIndex.emplace(folder.string(), folders.size());
    if (known.second)
      folders.push_back(folder);
    seenFolders.push_back(known.first->second);
    // A selected item that has gone is left out, as upstream's scan leaves
    // it out; with nothing left, there is no archive (NO_INPUTS).
    std::error_code gone;
    const auto selected = zpf::os::symlink_status(src / name, gone);
    zpf::os::ends_on_out_of_memory(gone);
    if (selected.type() == fs::file_type::not_found || gone) {
      skipInput(src / name, gone ? zpf::read_result(gone.value()) : ZPFM_ERR_NOT_FOUND);
      continue;
    }
    // A folder, or with links followed one a link leads to, is not one
    // file (upstream's handler refuses several items).
    std::error_code unseen;
    const auto single = singleStream ? (follow ? zpf::os::status(src / name, unseen)
                                               : zpf::os::symlink_status(src / name, unseen))
                                     : fs::file_status{};
    zpf::os::ends_on_out_of_memory(unseen);
    if (singleStream && zpf::os::is_directory(single)) {
      check(state.event(ZPF_ARCHIVE_SINGLE_FILE_REQUIRED, wide((src / name).string()), ZPFM_ERR_INVALID_ARG));
      return ZPFM_ERR_INVALID_ARG;
    }
    if (!include(src / name))
      continue;
    preflight(src / name);
    snapshot(src / name, original, true, false, follow ? &base : nullptr, false, &mounted);
    bases.resize(original.size(), seenFolders.back());
    // The archive is not written inside an input (DIVERGENCES.md), nor,
    // with links followed, inside a folder a link leads to.
    const bool entered = follow || !zpf::os::is_symlink(zpf::os::symlink_status(src / name));
    if (entered)
      inputFolders.push_back(zpf::os::canonical(src / name));
    bool overlaps =
        entered && (within(dst, inputFolders.back()) || (exists && zpf::os::equivalent(dst, src / name)));
    for (const auto &folder : linkedFolders)
      overlaps = overlaps || within(dst, folder);
    inputFolders.insert(inputFolders.end(), linkedFolders.begin(), linkedFolders.end());
    linkedFolders.clear();
    if (overlaps) {
      state.message(
          zpf::user_text()(
              ZPF_TEXT(
                  "Archive destination overlaps selected source item %1. Choose a destination outside the selected inputs."),
              (src / name).string().c_str()),
          ZPFM_ERR_INVALID_ARG);
      return ZPFM_ERR_INVALID_ARG;
    }
    names.push_back(wide(name));
  }
  return ZPFM_OK;
}
// Before a source is deleted: one that changed since the scan keeps them all.
void ArchiveCreation::stableInputs() {
  for (const auto &entry : original)
    if (!unchangedSource(entry)) {
      if (warned.insert({ZPF_ARCHIVE_SOURCE_CHANGED, entry.path.string()}).second)
        state.event(ZPF_ARCHIVE_SOURCE_CHANGED, wide(entry.path.string()), ZPFM_ERR_CHANGED);
      throw ZPFM_ERR_CHANGED;
    }
}
// A file that changed during the run is archived as it was read, as upstream's
// is, and listed: what was read may be part old and part new. One left out is
// listed already, and one gone since was read before it went.
void ArchiveCreation::changedInputs() {
  for (const auto &entry : original) {
    struct stat now{};
    if (S_ISREG(entry.kind().st_mode) && !omitted.count(entry.path.string()) && !unchangedSource(entry) &&
        examined(zpf::os::lstat(entry.path.c_str(), &now)))
      warn(ZPF_ARCHIVE_SOURCE_CHANGED, entry.path, ZPFM_ERR_CHANGED);
  }
}
void ArchiveCreation::archiveTime(const fs::path &archive) {
  if (!advanced || !advanced->latest_archive_time || !latestTime)
    return;
  struct timespec times[2] = {{0, UTIME_OMIT}, *latestTime};
  if (zpf::os::utimensat(AT_FDCWD, archive.c_str(), times, AT_SYMLINK_NOFOLLOW))
    throw ZPFM_ERR_WRITE;
}
void ArchiveCreation::noInputs() {
  check(state.event(ZPF_ARCHIVE_NO_INPUTS, wide(src.string()), ZPFM_ERR_NOT_SUPPORTED));
  throw ZPFM_ERR_NOT_SUPPORTED;
}

// The existing archive opened as the update opens it, and its root made the
// update's folder.
int64_t ArchiveCreation::openToUpdate(AgentPtr &agent, UpdatePtr &cb, CMyComPtr<IFolderFolder> &root,
                                      const UString &format, bool &hasOpening) {
  std::string opening;
  if (const auto refused =
          checkUpdateOpen(dst, options->format, options->password, callbacks, state, opening, hasOpening))
    return refused;
  // The same password opens it for the update.
  if (hasOpening) {
    state.password = opening;
    state.hasPassword = true;
  } else if (options->password) {
    state.password = options->password;
    state.hasPassword = true;
  }
  const HRESULT opened = agent.Interface()->Open(nullptr, wide(dst.string()), format, nullptr, cb.ClsPtr());
  check(opened);
  // S_FALSE means no archive was opened; it is not a usable Agent root.
  // Treating it like S_OK made corrupt-output updates dereference null state.
  if (opened != S_OK)
    return ZPFM_ERR_DATA;
  if (!agent.ClsPtr()->CanUpdate())
    return ZPFM_ERR_NOT_SUPPORTED;
  check(agent.Interface()->BindToRootFolder(&root));
  check(root->LoadItems());
  if (!zpf_agent_addressable(*agent.ClsPtr()))
    return ZPFM_ERR_NOT_SUPPORTED;
  check(agent.ClsPtr()->SetFolder(root));
  return ZPFM_OK;
}

// The properties as upstream's update hands them to the handler, each
// value typed by upstream's SetProperties.cpp: the advanced options'
// time properties, then the dialog's and the typed ones in their order;
// a later one with the same name wins, as upstream's (UpdateGUI.cpp puts
// the time properties after the dialog's others, which they do not
// touch, and before the typed ones).
int64_t ArchiveCreation::setProperties(AgentPtr &agent, int index) {
  CObjectVector<CProperty> properties;
  auto property = [&](const std::string &name, const std::string &value) {
    CProperty &added = properties.AddNew();
    added.Name = wide(name);
    added.Value = wide(value);
  };
  // A boolean as SetProperties.cpp reads one: the name with '+' or '-'
  // and no value.
  auto flag = [&](const std::string &name, bool on) {
    property(name + (on ? "+" : "-"), std::string());
  };
  if (advanced) {
    if (advanced->mtime)
      flag("tm", advanced->mtime == 1);
    if (advanced->atime)
      flag("ta", advanced->atime == 1);
    if (advanced->ctime)
      flag("tc", advanced->ctime == 1);
    if (advanced->time_precision)
      property("tp", std::to_string(advanced->time_precision - 1));
  }
  for (int64_t i = 0; i < options->property_count; ++i) {
    const auto &p = options->properties[i];
    if (!p.name || !*p.name)
      return ZPFM_ERR_INVALID_ARG;
    if (p.type == ZPF_ARCHIVE_PROP_UINT) {
      if (p.number < 0)
        return ZPFM_ERR_INVALID_ARG;
      property(p.name, std::to_string(p.number));
    } else if (p.type == ZPF_ARCHIVE_PROP_BOOL) {
      if (p.number != 0 && p.number != 1)
        return ZPFM_ERR_INVALID_ARG;
      flag(p.name, p.number != 0);
    } else if (p.type == ZPF_ARCHIVE_PROP_TEXT) {
      if (!p.text)
        return ZPFM_ERR_INVALID_ARG;
      property(p.name, p.text);
    } else
      return ZPFM_ERR_INVALID_ARG;
  }
  check(SetProperties(agent.Interface(), properties));
  // The agent hands them to the format's handler only as the update runs,
  // after the folders and the temporary archive are made: a handler of the
  // format takes them first, so one it refuses is refused before anything is
  // made, as upstream's update sets them before it makes the folders
  // (Update.cpp).
  CMyComPtr<IOutArchive> handler;
  check(g_CodecsObj->CreateOutArchive(unsigned(index), handler));
  check(SetProperties(handler, properties));
  return ZPFM_OK;
}

// The volumes are made in a stage beside them and published from it.
// A folder they cannot be made in is named with the reason.
int64_t ArchiveCreation::writeVolumes(AgentPtr &agent, UpdatePtr &cb, int index, const Byte *actions,
                                      ZpfArchiveScan &scan) {
  FolderStage stage(dst.parent_path(), callbacks);
  CMyComPtr2_Create<IOutStream, CMultiOutStream> stream;
  stream.ClsPtr()->Prefix = zpf::os::fstring((stage.stage.path / (dst.filename().string() + ".")).string());
  stream.ClsPtr()->Init(volumeSizes);
  auto checkVolumeWrite = [&](HRESULT h) {
    if (h == HRESULT_FROM_WIN32(ENOSPC) || h == HRESULT_FROM_WIN32(EDQUOT) || h == HRESULT_FROM_WIN32(EFBIG))
      throw zpf::write_result(h & 0xFFFF);
    check(h, state);
  };
  checkVolumeWrite(scan.result(agent.ClsPtr()->DoOperation(nullptr, nullptr, g_CodecsObj, index,
                                                           stream.Interface(), actions, nullptr, cb)));
  checkInputsClosed(scan, state);
  if (scan.latestDefined)
    latestTime = scan.latest;
  unsigned numVolumes = 0;
  checkVolumeWrite(stream.ClsPtr()->FinalFlush_and_CloseFiles(numVolumes));
  check(state.error, state);
  omitted.insert(state.skipped.begin(), state.skipped.end());
  check(state.poll());
  std::vector<fs::path> staged, finals;
  for (unsigned i = 1; i <= numVolumes; ++i) {
    std::string number = std::to_string(i);
    while (number.size() < 3)
      number = "0" + number;
    staged.push_back(stage.stage.path / (dst.filename().string() + "." + number));
    archiveTime(staged.back());
    finals.push_back(dst.parent_path() / staged.back().filename());
    check(state.event(ZPF_ARCHIVE_VOLUME_READY, wide(staged.back().string())));
  }
  // Every format the update takes writes a byte (its headers): one that
  // wrote none has nothing to put in place.
  if (finals.empty())
    return ZPFM_ERR_INTERNAL;
  // A volume that is needed and already there conflicts, as upstream's
  // CMultiOutStream refuses to create it; here nothing is published then.
  for (const auto &final : finals)
    if (zpf::os::exists(zpf::os::symlink_status(final))) {
      state.event(ZPFM_UPDATE_ERROR, final.string(), ZPFM_ERR_EXISTS);
      return ZPFM_ERR_EXISTS;
    }
  changedInputs();
  check(state.event(ZPFM_UPDATE_COMMIT_BEGIN, wide(dst.string())));
  // Made before the commit: the volumes in place are always said.
  committedOutputs = finals;
  int64_t result = ZPFM_OK;
  int error = 0;
  size_t published = 0;
  for (size_t i = 0; i < staged.size(); ++i) {
    if (state.poll() != S_OK) {
      result = ZPFM_ERR_ABORTED;
      break;
    }
    if (zpf::rename_exclusive(AT_FDCWD, staged[i].c_str(), AT_FDCWD, finals[i].c_str()) != 0) {
      error = errno;
      result = zpf::write_result(error);
      break;
    }
    ++published;
  }
  if (result != ZPFM_OK) {
    // Report retained outputs rather than unlinking a possible concurrent
    // replacement, before anything that can fail; then the volume
    // that could not be put in place. Multi-file publication is not
    // crash-atomic.
    for (size_t i = 0; i < published; ++i)
      state.incomplete(finals[i].c_str(), result);
    if (error)
      state.unwritable(finals[published].string(), error);
    return result;
  }
  state.moved();
  for (const auto &path : finals)
    state.committed(path.c_str());
  const auto listed = state.failures.size();
  removeStage(stage.stage, state);
  // A stage that cannot be removed fails the operation: no source is
  // deleted, and with Delete after compression each is listed so.
  if (state.failures.size() != listed) {
    const int64_t failed = state.failures.back().result;
    if (advanced && advanced->delete_sources)
      retained(failed);
    return failed;
  }
  return finish(finals.front());
}

// The archive written beside the destination, then put in place.
int64_t ArchiveCreation::writeArchive(AgentPtr &agent, UpdatePtr &cb, int index, const Byte *actions,
                                      ZpfArchiveScan &scan, CWorkDirTempFile &temp) {
  checkCommit(scan.result(agent.ClsPtr()->DoOperation(nullptr, nullptr, g_CodecsObj, index, temp.OutStream,
                                                      actions, nullptr, cb)),
              state);
  checkInputsClosed(scan, state);
  if (scan.latestDefined)
    latestTime = scan.latest;
  check(state.error, state);
  omitted.insert(state.skipped.begin(), state.skipped.end());
  check(state.poll());
  changedInputs();
  check(state.event(ZPFM_UPDATE_COMMIT_BEGIN, wide(dst.string())));
  struct CommitProgress : NWindows::NFile::NDir::ICopyFileProgress {
    State *state;
    DWORD CopyFileProgress(UInt64 total, UInt64 done) override {
      return state->poll(total, done) == S_OK ? PROGRESS_CONTINUE : PROGRESS_CANCEL;
    }
  } progress;
  progress.state = &state;
  // Made before the commit: the archive in place is always said.
  committedOutputs = {dst};
  checkCommit(temp.MoveToOriginal(exists, &progress), state);
  state.moved();
  state.committed(dst.c_str());
  archiveTime(dst);
  return finish(dst);
}

// Without Delete after compression, the archive is made; with it, the
// sources are deleted once the archive is found to hold them.
int64_t ArchiveCreation::finish(const fs::path &archive) {
  if (!advanced || !advanced->delete_sources)
    return omitted.empty() ? ZPFM_OK : ZPF_ARCHIVE_CREATED_WITH_OMISSIONS;
  // A mount in a source is never emptied (snapshot): every source is kept.
  reportMounts(state, mounted);
  omitted.insert(mounted.begin(), mounted.end());
  // Partial selection success must never turn into source loss. Preserve the
  // entire selection on any verification failure, including omitted links.
  if (!omitted.empty())
    return retained(ZPF_ARCHIVE_RETAINED_OMISSIONS);
  try {
    return deleteSources(archive);
  } catch (int64_t reason) {
    // A source that changed (listed), a cancel, or a reason thrown.
    return retained(reason);
  } catch (const std::bad_alloc &) {
    return retained(ZPFM_ERR_NO_MEM);
  } catch (const fs::filesystem_error &e) {
    return retained(zpf::system_result(e.code(), ZPFM_ERR_WRITE));
  } catch (...) {
    return retained(zpf::abi_exception());
  }
}
// Every source not deleted is listed with the reason: an engine result,
// or ZPF_ARCHIVE_RETAINED_OMISSIONS or _DIFFERS.
int64_t ArchiveCreation::retained(int64_t reason) {
  std::set<std::string> reported;
  for (const auto &entry : original)
    if (!deleted.count(entry.path.string()) && reported.insert(entry.path.string()).second)
      state.event(ZPF_ARCHIVE_SOURCE_RETAINED, wide(entry.path.string()), reason);
  for (const auto &path : omitted)
    if (reported.insert(path).second)
      state.event(ZPF_ARCHIVE_SOURCE_RETAINED, wide(path), reason);
  return ZPF_ARCHIVE_CREATED_SOURCES_RETAINED;
}

int64_t ArchiveCreation::deleteSources(const fs::path &archive) {
  stableInputs();
  check(state.poll());
  std::unique_ptr<FolderStage> verification;
  std::vector<ZpfArchiveIdentity> identities;
  if (const int64_t kept = compareCopy(archive, verification, identities))
    return kept;
  // Compress and email: the archive goes to the mail program before
  // any source is deleted, as upstream's Update mails it first; one
  // that does not reach it keeps every source (the caller says why).
  // A cancel or a change made meanwhile is taken before it.
  stableInputs();
  check(state.poll());
  if (advanced->before_delete && advanced->before_delete(advanced->before_delete_user, archive.c_str()))
    return ZPF_ARCHIVE_CREATED_SOURCES_RETAINED;
  stableInputs();
  check(state.poll());
  for (const auto &id : identities)
    if (const int64_t now = id.check())
      return retained(now);
  // No callbacks between each final identity check and unlink. rmdir never
  // removes a newly created child. Concurrent hostile renames are not a
  // supported filesystem snapshot; all observed changes preserve sources.
  // What is reached through a followed link is kept, and listed; the
  // link itself is deleted.
  std::vector<const SourceEntry *> linked;
  std::set<std::pair<dev_t, ino_t>> removedIds;
  for (const auto &entry : original) {
    // In Flat View a folder and an item inside it can both be
    // selected: the item is deleted once.
    if (deleted.count(entry.path.string()))
      continue;
    if (entry.throughLink) {
      linked.push_back(&entry);
      continue;
    }
    check(state.poll());
    for (const auto &id : identities)
      if (const int64_t now = id.check())
        return retained(now);
    struct stat now{};
    if (zpf::os::lstat(entry.path.c_str(), &now))
      return retained(zpf::read_result());
    // A followed link's target was checked with the others (it may be
    // a source this deletion has removed): the link is checked here.
    if (now.st_dev != entry.info.st_dev || now.st_ino != entry.info.st_ino ||
        (!S_ISDIR(entry.info.st_mode) && !unchangedSource(entry, false)))
      return retained(ZPFM_ERR_CHANGED);
    std::error_code removed;
    if (!zpf::os::remove(entry.path, removed))
      return retained(removed ? zpf::system_result(removed, ZPFM_ERR_WRITE) : ZPFM_ERR_CHANGED);
    deleted.insert(entry.path.string());
    removedIds.insert({entry.info.st_dev, entry.info.st_ino});
    // unlink changes every surviving hard-link alias's ctime. Account for
    // our one link removal before callbacks resume, never for a changed
    // inode, mode, size, mtime or unexpected link count.
    if (S_ISREG(entry.info.st_mode) && entry.info.st_nlink > 1)
      for (auto &other : original) {
        auto &saved = other.info;
        if (deleted.count(other.path.string()) || saved.st_dev != entry.info.st_dev ||
            saved.st_ino != entry.info.st_ino)
          continue;
        struct stat current{};
        const bool unread = zpf::os::lstat(other.path.c_str(), &current);
        // Out of memory examining the alias keeps every source for that.
        if (unread && errno == ENOMEM)
          return retained(ZPFM_ERR_NO_MEM);
        if (unread || current.st_dev != saved.st_dev || current.st_ino != saved.st_ino ||
            current.st_mode != saved.st_mode || current.st_size != saved.st_size ||
            current.st_nlink + 1 != saved.st_nlink ||
            zpf::stat_mtime(current).tv_sec != zpf::stat_mtime(saved).tv_sec ||
            zpf::stat_mtime(current).tv_nsec != zpf::stat_mtime(saved).tv_nsec)
          return retained(ZPFM_ERR_CHANGED);
        zpf::stat_ctime(saved) = zpf::stat_ctime(current);
        saved.st_nlink = current.st_nlink;
      }
    state.event(ZPF_ARCHIVE_SOURCE_DELETED, wide(entry.path.string()));
  }
  // One also selected by its own path (or in a selected folder) was
  // deleted there: it is gone, not kept. Out of memory examining it keeps
  // every source not yet deleted for that (examined): never taken for gone.
  bool kept = false;
  for (const auto *entry : linked) {
    struct stat now{};
    if (removedIds.count({entry->info.st_dev, entry->info.st_ino}) &&
        !examined(zpf::os::lstat(entry->path.c_str(), &now)))
      continue;
    state.event(ZPF_ARCHIVE_SOURCE_RETAINED, wide(entry->path.string()), ZPF_ARCHIVE_RETAINED_LINKED);
    kept = true;
  }
  return kept ? ZPF_ARCHIVE_CREATED_SOURCES_RETAINED : ZPFM_OK;
}

// Whether the archive holds the sources: ZPFM_OK, with the identities of the
// files it was written to, or why every source is kept (retained).
int64_t ArchiveCreation::compareCopy(const fs::path &archive, std::unique_ptr<FolderStage> &verification,
                                     std::vector<ZpfArchiveIdentity> &identities) {
  // The archive is extracted once, beside it, to be compared with
  // the sources; their size must be free there.
  try {
    verification = std::make_unique<FolderStage>(archive.parent_path(), nullptr);
  } catch (int64_t reason) {
    return retained(reason);
  }
  // A source counts once: in Flat View a folder and an item inside it
  // can both be selected, and both hold the item.
  uint64_t size = 0;
  std::set<std::string> counted;
  for (const auto &entry : original)
    if (S_ISREG(entry.kind().st_mode) && counted.insert(entry.path.string()).second)
      size += static_cast<uint64_t>(entry.kind().st_size);
  if (size > verification->stage.available())
    return retained(ZPFM_ERR_NO_SPACE);
  for (const auto &path : committedOutputs) {
    ZpfArchiveIdentity id;
    if (!id.capture(path.string()))
      return retained(id.captureFailure());
    identities.push_back(id);
    int fd = zpf::os::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      return retained(zpf::read_result());
    const int synced = ::fsync(fd);
    const int syncError = errno;
    ::close(fd);
    if (synced)
      return retained(zpf::write_result(syncError));
  }
  int parent = zpf::os::open(archive.parent_path().c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (parent < 0)
    return retained(zpf::read_result());
  const int published = ::fsync(parent);
  const int publishError = errno;
  ::close(parent);
  if (published)
    return retained(zpf::write_result(publishError));
  ZpfmReadCallbacks reads{sizeof(reads), &state, openProgress, +[](void *p, const char **out) -> int64_t {
                            auto &s = *static_cast<State *>(p);
                            if (s.hasPassword) {
                              *out = s.password.c_str();
                              return 0;
                            }
                            return openPassword(p, out);
                          }};
  // A gzip, bzip2 or xz archive holds its one file under a name of its
  // own (bzip2 and xz: the archive's, without its extension): that one
  // item is the source's copy, whatever the archive is called.
  std::string streamName;
  if (singleStream) {
    try {
      Context names;
      checkResult(zpfm_open(nullptr, &names.p));
      ZpfmFolder *listed = nullptr;
      checkResult(zpfm_folder_open_with_callbacks(names.p, archive.c_str(), &reads, &listed));
      const FolderNames items(listed);
      if (items.count != 1 || items.names[0].empty() || items.names[0].find('/') != std::string::npos)
        return retained(ZPF_ARCHIVE_RETAINED_DIFFERS);
      streamName = items.names[0];
    } catch (int64_t reason) {
      return retained(reason);
    }
  }
  // Relative paths (and a single stream) name every item from the
  // archive's root: one extraction serves every folder the items are
  // in (two names that one folder cannot hold apart, on a volume that
  // ignores case, fail it and keep every source). Full and absolute
  // paths name each folder's items from that folder's path: one
  // extraction for each folder the selection spans in Flat View.
  const bool rooted = singleStream || !advanced->path_mode;
  std::vector<std::vector<std::string>> selectedIdentities(rooted ? 1 : folders.size());
  if (singleStream)
    selectedIdentities[0].push_back(zpf::archiveComponent(streamName));
  else
    for (size_t i = 0; i < seen.size(); ++i)
      selectedIdentities[rooted ? 0 : seenFolders[i]].push_back(
          zpf::archiveComponent(fs::path(seen[i]).filename().string()));
  for (size_t group = 0; group < selectedIdentities.size(); ++group) {
    std::vector<const char *> selected;
    for (const auto &name : selectedIdentities[group])
      selected.push_back(name.c_str());
    auto archiveFolder = archive;
    const auto relative = rooted ? fs::path() : folders[group].relative_path();
    if (!rooted && advanced->path_mode == 2)
      archiveFolder /= zpf::archiveComponent("");
    if (!rooted && !relative.empty())
      archiveFolder /= zpf::archivePathIdentity(relative.string());
    const auto into = verification->stage.path / std::to_string(group);
    if (zpf::os::mkdir(into.c_str(), 0700) != 0)
      return retained(zpf::write_result(errno));
    const auto r =
        transfer(archiveFolder.c_str(), into.c_str(), selected.data(), selected.size(), 0, &reads, nullptr);
    if (r)
      return retained(r == ZPF_EXTRACT_ERR_NO_SPACE ? ZPFM_ERR_NO_SPACE : r < 0 ? r : ZPFM_ERR_WRITE);
  }
  for (size_t i = 0; i < original.size(); ++i) {
    const auto &entry = original[i];
    const auto into = verification->stage.path / std::to_string(rooted ? 0 : bases[i]);
    const auto copy =
        singleStream ? into / streamName : into / entry.path.lexically_relative(folders[bases[i]]);
    const auto type = zpf::os::symlink_status(copy);
    // A followed link's copy is what it leads to.
    if (S_ISREG(entry.kind().st_mode)) {
      if (const int64_t compared =
              compareContents(entry.path, copy, state, advanced->preserve_atime, entry.followed))
        return retained(compared);
    } else if (S_ISDIR(entry.kind().st_mode)) {
      if (!zpf::os::is_directory(type))
        return retained(ZPF_ARCHIVE_RETAINED_DIFFERS);
    } else if (!zpf::os::is_symlink(type) || zpf::os::read_symlink_bytes(copy) != entry.link)
      return retained(ZPF_ARCHIVE_RETAINED_DIFFERS);
  }
  // The extracted copy goes before any source does; one that cannot
  // be removed is listed (removeStage) and every source is kept.
  if (const int error = verification->stage.remove()) {
    const auto reason = zpf::write_result(error);
    state.event(ZPFM_UPDATE_MESSAGE,
                zpf::user_text()(ZPF_TEXT("Cannot remove folder")) + " : " + zpf::user_error(error) + " : " +
                    verification->stage.path.string(),
                reason);
    return retained(reason);
  }
  return ZPFM_OK;
}
} // namespace
extern "C" int64_t
zpf_archive_run_advanced_progress(const char *source, const char *destination, const char *const *items,
                                  int64_t count, const ZpfArchiveOptions *options,
                                  const ZpfArchivePolicy *policy, int64_t mode, const char *volumeText,
                                  const ZpfArchiveAdvanced *advanced, const ZpfmUpdateCallbacks *callbacks,
                                  void *progressUser, ZpfArchiveProgressFn progressObserver) {
  const zpf::OperationEnd end(callbacks);
  return end(zpf::entry([&]() -> int64_t {
    std::lock_guard<std::recursive_mutex> mutationLock(archiveMutationMutex);
    if (advanced &&
        (advanced->abi_version != 1 || advanced->struct_size != sizeof(*advanced) ||
         advanced->delete_sources < 0 || advanced->delete_sources > 1 || advanced->hard_links < 0 ||
         advanced->hard_links > 1 || advanced->preserve_atime < 0 || advanced->preserve_atime > 1 ||
         advanced->latest_archive_time < 0 || advanced->latest_archive_time > 1 || advanced->mtime < 0 ||
         advanced->mtime > 2 || advanced->atime < 0 || advanced->atime > 2 || advanced->ctime < 0 ||
         advanced->ctime > 2 || advanced->time_precision < 0 || advanced->time_precision > 4 ||
         advanced->path_mode < 0 || advanced->path_mode > 2))
      return ZPFM_ERR_INVALID_ARG;
    if (policy && ((policy->abi_version != ZPF_ARCHIVE_POLICY_ABI_VERSION &&
                    policy->abi_version != ZPF_ARCHIVE_POLICY_LINKS_VERSION) ||
                   policy->struct_size != sizeof(*policy) || policy->skip_symbolic_links < 0 ||
                   policy->skip_symbolic_links > 1 ||
                   (policy->abi_version == ZPF_ARCHIVE_POLICY_LINKS_VERSION &&
                    (policy->skip_symbolic_links || policy->store_symbolic_links < 0 ||
                     policy->store_symbolic_links > 1))))
      return ZPFM_ERR_INVALID_ARG;
    if (!source || !destination || !items || count <= 0 || count > UINT32_MAX || !options ||
        options->abi_version != ZPF_ARCHIVE_ABI_VERSION || options->struct_size != sizeof(*options) ||
        !options->format || !*options->format || options->replace < ZPF_ARCHIVE_EXISTING_NONE ||
        options->replace > ZPF_ARCHIVE_EXISTING_REPLACE || options->property_count < 0 ||
        options->property_count > UINT32_MAX || (options->property_count && !options->properties) ||
        (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                       callbacks->read.struct_size != sizeof(callbacks->read))))
      return ZPFM_ERR_INVALID_ARG;
    // What the format offers, from the table the dialogs read (compress_caps.hpp).
    ZpfArchiveAdvanced storedPaths{};
    if (advanced) {
      const std::string_view f = options->format;
      std::string_view method;
      for (int64_t i = 0; i < options->property_count; ++i) {
        const auto &p = options->properties[i];
        // The last method, as the handler takes it (its names in any case).
        if (p.name && p.text && p.type == ZPF_ARCHIVE_PROP_TEXT && (p.name[0] | 32) == 'm' && !p.name[1])
          method = p.text;
      }
      const int64_t caps = zpf::advanced_caps(f, method, advanced->time_precision);
      if (advanced->hard_links && !(caps & ZPF_ADVANCED_HARDLINKS))
        return ZPFM_ERR_NOT_SUPPORTED;
      if ((advanced->mtime || advanced->atime || advanced->ctime || advanced->time_precision) &&
          !(caps & ZPF_ADVANCED_MTIME))
        return ZPFM_ERR_NOT_SUPPORTED;
      if ((advanced->atime == 1 && !(caps & ZPF_ADVANCED_ATIME)) ||
          (advanced->ctime == 1 && !(caps & ZPF_ADVANCED_CTIME)))
        return ZPFM_ERR_NOT_SUPPORTED;
      if (!(zpf::advanced_precisions(f, method) & (INT64_C(1) << advanced->time_precision)))
        return ZPFM_ERR_NOT_SUPPORTED;
      // As upstream's dialog offers the path mode for every format: one that
      // stores no folders keeps the file's name whatever it is.
      if (advanced->path_mode && !zpf::path_modes(f)) {
        storedPaths = *advanced;
        storedPaths.path_mode = 0;
        advanced = &storedPaths;
      }
    }
    if (mode < 0 || mode > ZPF_ARCHIVE_MODE_SYNC)
      return ZPFM_ERR_INVALID_ARG;
    // Links followed (version 2, as upstream's Add), or stored as links when
    // asked for a format that can.
    const std::string_view linkFormat = options->format;
    const bool linkFormats =
        linkFormat == "7z" || linkFormat == "zip" || linkFormat == "tar" || linkFormat == "wim";
    const bool following = policy && policy->abi_version == ZPF_ARCHIVE_POLICY_LINKS_VERSION;
    const bool follow = following && !policy->store_symbolic_links;
    const bool storeLinks = following && policy->store_symbolic_links;
    if (following && storeLinks && !linkFormats)
      return ZPFM_ERR_NOT_SUPPORTED;
    // As upstream's update ("Not implemented" before any scan): deleting the
    // sources is done only with Add.
    if (advanced && advanced->delete_sources && mode != ZPF_ARCHIVE_MODE_ADD)
      return ZPFM_ERR_NOT_SUPPORTED;
    if (!(zpf_archive_update_modes(options->format) & (INT64_C(1) << mode)) ||
        (mode == ZPF_ARCHIVE_MODE_SYNC && policy && policy->skip_symbolic_links))
      return ZPFM_ERR_NOT_SUPPORTED;
    CRecordVector<UInt64> volumeSizes;
    if (volumeText) {
      std::vector<uint64_t> sizes;
      if (!zpf::volumeSizes(volumeText, sizes))
        return ZPFM_ERR_INVALID_ARG;
      for (auto size : sizes)
        volumeSizes.Add(size);
      // As upstream's dialog, text without a size ("-") asks for no volumes,
      // and so none of their checks.
      if (sizes.empty())
        volumeText = nullptr;
      // As upstream's update: volumes are new, whatever the mode (an existing
      // archive is refused below), for every format Add writes.
      else if (options->replace == ZPF_ARCHIVE_EXISTING_REPLACE || !zpf::volumes(options->format))
        return ZPFM_ERR_NOT_SUPPORTED;
    }
    ArchiveCreation creation{source, destination, items,      count,     options,      policy,
                             mode,   volumeText,  advanced,   callbacks, progressUser, progressObserver,
                             follow, storeLinks,  volumeSizes};
    return creation.perform();
  }));
}

extern "C" int64_t zpf_archive_run_volumes(const char *source, const char *destination,
                                           const char *const *items, int64_t count,
                                           const ZpfArchiveOptions *options, const ZpfArchivePolicy *policy,
                                           int64_t mode, const char *sizes,
                                           const ZpfmUpdateCallbacks *callbacks) {
  return zpf_archive_run_advanced(source, destination, items, count, options, policy, mode, sizes, nullptr,
                                  callbacks);
}

extern "C" int64_t zpf_archive_run_mode(const char *source, const char *destination, const char *const *items,
                                        int64_t count, const ZpfArchiveOptions *options,
                                        const ZpfArchivePolicy *policy, int64_t mode,
                                        const ZpfmUpdateCallbacks *callbacks) {
  return zpf_archive_run_volumes(source, destination, items, count, options, policy, mode, nullptr,
                                 callbacks);
}

extern "C" int64_t zpf_archive_run_with_policy(const char *source, const char *destination,
                                               const char *const *items, int64_t count,
                                               const ZpfArchiveOptions *options,
                                               const ZpfArchivePolicy *policy,
                                               const ZpfmUpdateCallbacks *callbacks) {
  return zpf_archive_run_mode(source, destination, items, count, options, policy, ZPF_ARCHIVE_MODE_ADD,
                              callbacks);
}
extern "C" int64_t zpf_archive_run(const char *source, const char *destination, const char *const *items,
                                   int64_t count, const ZpfArchiveOptions *options,
                                   const ZpfmUpdateCallbacks *callbacks) {
  return zpf_archive_run_with_policy(source, destination, items, count, options, nullptr, callbacks);
}
