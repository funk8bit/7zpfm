// Checksums and Test (zpfm_checksum.h; zpf_verify_text and its variants,
// text/zpfm_text.h).
#include "operation_parts.hpp"
using namespace zpf_parts;

// Writing a checksum file is upstream's update of a "hash" archive (7zFM's
// "SHA-256 -> name.sha256" runs 7zG a -thash): an existing checksum file keeps
// its lines, each selected file is hashed into it (its line refreshed or
// added), and every line is written in upstream's name order and the file's
// own style. A file that is not a checksum file, or one upstream does not
// update (PGP-signed, cksum), is refused and left as it was.
struct ChecksumInput {
  std::string name;
  fs::path path;
  UInt64 size;
};
Z7_CLASS_IMP_NOQIB_1(ChecksumRead, ISequentialInStream)
public:
int fd = -1;
int failure = 0;
~ChecksumRead() {
  if (fd >= 0)
    ::close(fd);
}
}
;
Z7_COM7F_IMF(ChecksumRead::Read(void *data, UInt32 size, UInt32 *processed)) try {
  if (processed)
    *processed = 0;
  for (;;) {
    const auto n = ::read(fd, data, size);
    if (n >= 0) {
      if (processed)
        *processed = (UInt32)n;
      return S_OK;
    }
    if (errno != EINTR) {
      failure = errno;
      return E_FAIL;
    }
  }
} catch (...) {
  return zpf::com_exception();
}
Z7_CLASS_IMP_NOQIB_1(ChecksumWrite, ISequentialOutStream)
public:
int fd = -1;
int error = 0; // errno of a failed write, reported with the file's name
}
;
Z7_COM7F_IMF(ChecksumWrite::Write(const void *data, UInt32 size, UInt32 *processed)) try {
  if (processed)
    *processed = 0;
  const auto n = ::write(fd, data, size);
  if (n < 0) {
    error = errno;
    return HRESULT_FROM_WIN32(error);
  }
  if (processed)
    *processed = (UInt32)n;
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}
Z7_CLASS_IMP_COM_1(ChecksumUpdate, IArchiveUpdateCallback)
Z7_IFACE_COM7_IMP(IProgress)
public:
State *state = nullptr;
UInt64 total = 0;
// Each line in upstream's order: a kept line (its index in the old file) or a
// selected file (its input).
struct Line {
  int input = -1;
  UInt32 kept = (UInt32)(Int32)-1;
};
std::vector<Line> lines;
std::vector<ChecksumInput> *inputs = nullptr;
CMyComPtr<ISequentialInStream> current;
ChecksumRead *reading = nullptr;
const ChecksumInput *readingInput = nullptr;
}
;
Z7_COM7F_IMF(ChecksumUpdate::SetTotal(UInt64 size)) try {
  total = size;
  return state->poll(total);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(ChecksumUpdate::SetCompleted(const UInt64 *done)) try {
  return done ? state->poll(total, *done) : state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(ChecksumUpdate::GetUpdateItemInfo(UInt32 index, Int32 *newData, Int32 *newProps,
                                               UInt32 *indexInArchive)) try {
  const auto &line = lines.at(index);
  if (newData)
    *newData = line.input >= 0;
  if (newProps)
    *newProps = line.input >= 0;
  if (indexInArchive)
    *indexInArchive = line.kept;
  return S_OK;
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(ChecksumUpdate::GetProperty(UInt32 index, PROPID propID, PROPVARIANT *value)) try {
  NWindows::NCOM::CPropVariant prop;
  const auto &line = lines.at(index);
  if (line.input >= 0) {
    const auto &input = (*inputs)[line.input];
    if (propID == kpidIsDir)
      prop = false;
    else if (propID == kpidPath)
      prop = wide(input.name);
    else if (propID == kpidSize)
      prop = input.size;
  }
  prop.Detach(value);
  return S_OK;
} catch (...) {
  return state->caught();
}
// The walk opened each file once. ZPF: upstream writes the hash of no data
// for a file it cannot open (docs/upstream-fixes.md); one that cannot be
// opened now stops the update instead, as a read failure does.
Z7_COM7F_IMF(ChecksumUpdate::GetStream(UInt32 index, ISequentialInStream **stream)) try {
  *stream = nullptr;
  RINOK(state->poll())
  const auto &input = (*inputs)[lines.at(index).input];
  // Each file read, as upstream's update reports its hash read: an operation
  // it has no word for (kHashRead), so the status is cleared.
  RINOK(state->at(input.name, false, ZPFM_STEP_BLANK))
  auto *spec = new ChecksumRead;
  current = spec;
  reading = spec;
  readingInput = &input;
  spec->fd = zpf::os::open(input.path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
  struct stat st{};
  if (spec->fd < 0 || fstat(spec->fd, &st) || !S_ISREG(st.st_mode)) {
    spec->failure = spec->fd < 0 ? errno : EINVAL;
    return E_FAIL;
  }
  *stream = current;
  (*stream)->AddRef();
  return S_OK;
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(ChecksumUpdate::SetOperationResult(Int32)) try {
  current.Release();
  reading = nullptr;
  return state->poll();
} catch (...) {
  return state->caught();
}
// Writes target from the inputs found by the walk; merge keeps an existing
// checksum file's lines (otherwise an existing target is EXISTS).
static void writeChecksumFile(State &state, const fs::path &target, std::vector<ChecksumInput> &inputs,
                              bool merge) {
  CMyComPtr<IInArchive> archive = new NHash::CHandler;
  ZpfArchiveIdentity existing;
  std::vector<std::pair<UString, UInt32>> kept;
  if (zpf::os::exists(zpf::os::symlink_status(target))) {
    if (!merge)
      throw ZPFM_ERR_EXISTS;
    // A folder of the checksum file's name is named, with the system's reason.
    if (zpf::os::is_directory(zpf::os::symlink_status(target))) {
      state.message(target.string() + "\n" + zpf::user_error(EISDIR), ZPFM_ERR_EXISTS);
      throw ZPFM_ERR_EXISTS;
    }
    CMyComPtr2_Create<IInStream, CInFileStream> in;
    std::error_code unresolved;
    const auto file = zpf::os::canonical(target, unresolved);
    // Out of memory resolving or examining the file ends the operation, never
    // a refusal.
    zpf::os::ends_on_out_of_memory(unresolved);
    const bool captured = !unresolved && existing.capture(file.string());
    if (existing.error == ENOMEM)
      throw std::bad_alloc();
    if (!captured || !in->Open(us2fs(wide(file.string())))) {
      // So does out of memory opening it (ENOMEM).
      if (captured && errno == ENOMEM)
        throw std::bad_alloc();
      state.event(ZPFM_UPDATE_ERROR, target.string(), ZPFM_ERR_NO_FORMAT);
      throw ZPFM_ERR_NO_FORMAT;
    }
    const UInt64 start = 0;
    const auto opened = archive->Open(in, &start, nullptr);
    NWindows::NCOM::CPropVariant readOnly;
    if (opened == S_OK)
      check(archive->GetArchiveProperty(kpidReadOnly, &readOnly));
    if (opened != S_OK || (readOnly.vt == VT_BOOL && readOnly.boolVal)) {
      // "Cannot open the file as [Hash] archive", or one upstream does not update.
      const auto reason = opened == S_OK || opened == S_FALSE ? ZPFM_ERR_NO_FORMAT : zpf_map_hresult(opened);
      state.event(ZPFM_UPDATE_ERROR, target.string(), reason);
      throw reason;
    }
    UInt32 count = 0;
    check(archive->GetNumberOfItems(&count));
    for (UInt32 i = 0; i < count; ++i) {
      NWindows::NCOM::CPropVariant path;
      check(archive->GetProperty(i, kpidPath, &path));
      kept.emplace_back(path.vt == VT_BSTR ? UString(path.bstrVal) : UString(), i);
    }
  }
  // Upstream's update order: names compared as upstream compares file names,
  // a selected file in place of a kept line with its name.
  std::stable_sort(kept.begin(), kept.end(),
                   [](const auto &a, const auto &b) { return CompareFileNames(a.first, b.first) < 0; });
  for (size_t i = 1; i < kept.size(); ++i)
    if (CompareFileNames(kept[i - 1].first, kept[i].first) == 0) {
      state.message(
          zpf::user_text()(ZPF_TEXT("Duplicate filename in archive: %1"), utf8(kept[i].first.Ptr()).c_str()),
          ZPFM_ERR_NOT_SUPPORTED);
      throw ZPFM_ERR_NOT_SUPPORTED;
    }
  std::vector<UString> names;
  for (const auto &input : inputs)
    names.push_back(wide(input.name));
  std::vector<int> order(inputs.size());
  for (size_t i = 0; i < order.size(); ++i)
    order[i] = (int)i;
  std::stable_sort(order.begin(), order.end(),
                   [&](int a, int b) { return CompareFileNames(names[a], names[b]) < 0; });
  CMyComPtr2_Create<IArchiveUpdateCallback, ChecksumUpdate> update;
  update->state = &state;
  update->inputs = &inputs;
  size_t k = 0, n = 0;
  while (k < kept.size() || n < order.size()) {
    const int compare = k == kept.size()    ? -1
                        : n == order.size() ? 1
                                            : CompareFileNames(names[order[n]], kept[k].first);
    ChecksumUpdate::Line line;
    if (compare <= 0)
      line.input = order[n++];
    if (compare >= 0)
      line.kept = kept[k++].second;
    if (compare == 0)
      line.kept = (UInt32)(Int32)-1;
    update->lines.push_back(line);
  }
  CMyComPtr<ISetProperties> properties;
  check(archive.QueryInterface(IID_ISetProperties, &properties));
  const wchar_t *method[] = {L"m"};
  NWindows::NCOM::CPropVariant sha256(L"SHA256");
  check(properties->SetProperties(method, &sha256, 1));
  CMyComPtr<IOutArchive> out;
  check(archive.QueryInterface(IID_IOutArchive, &out));
  // Written in a stage beside the target, then put in place atomically. A
  // folder that cannot hold it is reported by the file's name.
  std::unique_ptr<FolderStage> made;
  try {
    made = std::make_unique<FolderStage>(target.parent_path(), nullptr);
  } catch (int64_t reason) {
    state.event(ZPFM_UPDATE_ERROR, target.string(), reason);
    throw;
  }
  auto &stage = *made;
  const std::string temp = (stage.stage.path / target.filename()).string();
  struct Pending {
    int fd;
    std::string path;
    ~Pending() {
      if (fd >= 0)
        ::close(fd);
      if (!path.empty())
        zpf::os::unlink(path.c_str());
    }
  } pending{zpf::os::open(temp.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600), {}};
  // A file that cannot be written is named with the system's reason (errno is
  // read before the name is made).
  const auto unwritable = [&](int error) {
    return state.unwritable(target.string(), error);
  };
  if (pending.fd < 0)
    throw unwritable(errno);
  pending.path = temp;
  CMyComPtr2_Create<ISequentialOutStream, ChecksumWrite> written;
  written->fd = pending.fd;
  const auto result = out->UpdateItems(written, (UInt32)update->lines.size(), update);
  state.rethrow();
  if (update->reading && update->reading->failure) // as upstream's update, a read error stops it
    throw state.stop(update->readingInput->path.string(), update->reading->failure);
  if (written->error)
    throw unwritable(written->error);
  check(result);
  check(state.error);
  if (fsync(pending.fd))
    throw unwritable(errno);
  const int fd = pending.fd;
  pending.fd = -1;
  if (::close(fd))
    throw unwritable(errno);
  check(state.poll());
  if (!existing.path.empty()) {
    // The file merged must be the file that was read.
    if (const int64_t now = existing.check()) {
      if (now == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      state.event(ZPFM_UPDATE_ERROR, target.string(), ZPFM_ERR_CHANGED);
      throw ZPFM_ERR_CHANGED;
    }
    if (zpf::os::rename(temp.c_str(), target.c_str()))
      throw unwritable(errno);
    pending.path.clear();
  } else {
    if (zpf::rename_exclusive(AT_FDCWD, temp.c_str(), AT_FDCWD, target.c_str()))
      throw unwritable(errno);
    pending.path.clear();
  }
  const auto listed = state.failures.size();
  removeStage(stage.stage, state);
  if (state.failures.size() != listed)
    throw state.failures.back().result;
}

namespace {
// A hash or Test (zpf_parts::verify) in its phases: the folder opened and the
// names chosen in it, then a Test of them or of the archives they hold on
// disk, or a hash. The arguments come first, in verify's order.
struct Verification {
  const char *source;
  const char *const *items;
  int64_t count;
  const char *method;
  const ZpfmReadCallbacks *callbacks;
  void *user;
  void (*report)(void *, const char *);
  const char *output;
  bool merge, checksumTest;
  const zpf::Text &text;
  bool relative;
  const ZpfOperationIdentity *retained;
  void *progressUser;
  ZpfArchiveProgressFn progressObserver;
  const ZpfmUpdateCallbacks *update;
  std::vector<Failure> *failures;
  State state{callbacks, update};
  ZpfmReadCallbacks oc{sizeof(ZpfmReadCallbacks), &state, openProgress,
                       callbacks && callbacks->password ? openPassword : nullptr};
  Context ctx{};
  ZpfmFolder *folder = nullptr;
  bool test = false;
  fs::path target{};
  std::vector<std::string> selected{};
  std::vector<const char *> selectedPtrs{};
  std::vector<UInt32> indices{};
  std::vector<std::string> names{};
  std::set<std::string> requested{};
  bool fsRelative = false;
  std::unique_ptr<FolderNames> folderNames{};
  bool archiveHash = false;
  std::string testedArchive{}; // named in a memory request

  // A checksum file is not made from itself: the input refused, named.
  int64_t ownInput(const std::string &name) {
    state.message(name + "\n" + text(ZPF_TEXT("The checksum file cannot be one of the selected inputs.")),
                  ZPFM_ERR_INVALID_ARG);
    return ZPFM_ERR_INVALID_ARG;
  }
  int64_t run();
  int64_t openFolder();
  int64_t chooseNames();
  std::string shownName(const std::string &name) const;
  void emit(const std::string &s) const;
  void line(const char *label, const std::string &value) const;
  void testFolder(ZpfmFolder *f, const std::vector<UInt32> &ix, const std::string &prefix,
                  bool panel = false);
  int64_t tested(bool onDisk, UInt64 archivesTested, UInt64 packed);
  int64_t testOnDisk();
  UInt64 testArchive(const std::string &name, zpf::PasswordRetry &pw, ArchiveRow &row);
  UInt64 testOpened(const fs::path &path, zpf::PasswordRetry &pw, ArchiveRow &row);
  int64_t hash();
};

int64_t Verification::run() {
  if (progressObserver) {
    state.observer = progressObserver;
    state.observerUser = progressUser;
  }
  if (const int64_t r = openFolder())
    return r;
  if (const int64_t r = chooseNames())
    return r;
  if (!test)
    return hash();
  if (folder->Provider != ZPFM_PROVIDER_FS) {
    testedArchive = source;
    testFolder(folder, indices, "", true);
    return tested(false, 0, 0);
  }
  return testOnDisk();
}

// The folder the items are in, opened, and the checksum file's place checked.
int64_t Verification::openFolder() {
  check(state.poll());
  int64_t r = zpfm_open(nullptr, &ctx.p);
  if (r)
    return r;
  r = retained ? zpf_operation_identity_reopen(retained, ctx.p, &oc, &folder)
               : zpfm_folder_open_with_callbacks(ctx.p, source, &oc, &folder);
  if (r)
    return r;
  test = std::string(method) == "Test";
  if (output) {
    target = fs::path(output);
    if (!target.is_absolute() || target.filename().empty() || target.filename() == "." ||
        target.filename() == "..")
      return ZPFM_ERR_INVALID_ARG;
    std::error_code targetError, sourceError;
    const auto targetParent = zpf::os::canonical(target.parent_path(), targetError);
    zpf::os::ends_on_out_of_memory(targetError);
    const auto sourceFolder = zpf::os::canonical(source, sourceError);
    zpf::os::ends_on_out_of_memory(sourceError);
    if (targetError || sourceError)
      return zpf::system_result(targetError ? targetError : sourceError, ZPFM_ERR_INVALID_ARG);
    if (targetParent != sourceFolder)
      return ZPFM_ERR_INVALID_ARG;
    if (!merge && zpf::os::exists(zpf::os::symlink_status(target)))
      return ZPFM_ERR_EXISTS;
  }
  if (folder->Provider == ZPFM_PROVIDER_VOLUMES || (output && folder->Provider != ZPFM_PROVIDER_FS))
    return ZPFM_ERR_NOT_SUPPORTED;
  if (relative) {
    selected = flatNames(source, items, count, update);
    for (const auto &n : selected)
      selectedPtrs.push_back(n.c_str());
    items = selectedPtrs.data();
    count = selectedPtrs.size();
    if (folder->Provider != ZPFM_PROVIDER_FS) {
      CMyComPtr<IFolderSetFlatMode> flat;
      check(folder->Folder.QueryInterface(IID_IFolderSetFlatMode, &flat));
      if (!flat)
        return ZPFM_ERR_NOT_SUPPORTED;
      check(flat->SetFlatMode(1));
      check(folder->Folder->LoadItems());
      folder->Flat = true;
    }
  }
  return ZPFM_OK;
}

// The names chosen, each checked, and for a hash in an archive the rows it
// reads.
int64_t Verification::chooseNames() {
  fsRelative = relative && folder->Provider == ZPFM_PROVIDER_FS;
  if (!fsRelative)
    folderNames = std::make_unique<FolderNames>(folder);
  // A hash leaves out a selected file that has gone, as upstream does; the
  // walk below reports it. A hash in an archive takes every item with the
  // name, and so does Test (operations name items, not rows: DIVERGENCES.md);
  // Test needs every name to exist.
  archiveHash = !test && folder->Provider != ZPFM_PROVIDER_FS;
  for (int64_t n = 0; n < count; n++) {
    if (!items[n])
      return ZPFM_ERR_INVALID_ARG;
    // A selected item exists: its name may hold a '\\', as the system allows.
    std::string name = items[n];
    // An archive's name held twice is listed (and selected) twice: its
    // rows go together, as a copy takes them.
    if (folderNames && requested.count(name) && folderNames->duplicates.count(name))
      continue;
    if (name.empty() || name == "." || name == ".." || (!relative && name.find('/') != std::string::npos) ||
        !requested.insert(name).second)
      return ZPFM_ERR_INVALID_ARG;
    if (output && name == target.filename())
      return ownInput(name);
    if (fsRelative) {
      // A filesystem Test leaves out what has gone (below).
    } else if (archiveHash) {
      if (!folderNames->index.count(name))
        return ZPFM_ERR_NOT_FOUND;
    } else {
      const auto found = folderNames->findAll(name, indices);
      if (found != ZPFM_OK && (found != ZPFM_ERR_NOT_FOUND || (test && folder->Provider != ZPFM_PROVIDER_FS)))
        return found;
    }
    names.push_back(name);
  }
  // Every item with a chosen name is hashed. A folder chosen in a flat view
  // is hashed with its contents, as it is in the folder view: every item
  // below it, found by index (FlatContents).
  if (archiveHash) {
    const std::set<std::string> chosen(names.begin(), names.end());
    std::set<UInt32> rows;
    for (UInt32 i = 0; i < folderNames->count; ++i)
      if (chosen.count(folderNames->names[i]))
        rows.insert(i);
    if (folder->Flat) {
      const FlatContents contents(folder);
      std::vector<UInt32> below;
      for (const UInt32 row : rows)
        contents.below(row, below);
      rows.insert(below.begin(), below.end());
    }
    indices.assign(rows.begin(), rows.end());
  }
  return ZPFM_OK;
}

// A chosen name as the panel shows it: an archive item's identity decoded
// (zpf_archive_name), so a member named ".." reads "..".
std::string Verification::shownName(const std::string &name) const {
  return folder->Provider == ZPFM_PROVIDER_FS ? name : zpf::archiveShown(name);
}
// A report line names an archive's item: at most kArchiveTextMax bytes.
void Verification::emit(const std::string &s) const {
  report(user, zpf::archive_text(s).c_str());
}
// As upstream does, Test goes on past failing items and archives and
// reports each; its result is then the first failure. A Test that found
// nothing wrong is summed up as upstream sums it: archives on disk as 7zG
// does (ExtractGUI.cpp), items in an archive as the file manager does
// (AddHashBundleRes). Each line of the summary is one report.
void Verification::line(const char *label, const std::string &value) const {
  emit(text(label) + ": " + value);
}

// panel: a Test in an archive view, which upstream's panel runs in stream
// mode (Panel.cpp): each item's path is shown, no status.
void Verification::testFolder(ZpfmFolder *f, const std::vector<UInt32> &ix, const std::string &prefix,
                              bool panel) {
  state.counters = {-1, -1, 0, -1, -1, -1};
  state.progressTotal = state.progressDone = -1;
  check(state.poll());
  if (checksumTest) {
    NWindows::NCOM::CPropVariant p;
    check(f->Folder->GetFolderProperty(kpidIsHash, &p));
    if (p.vt != VT_BOOL || !p.boolVal)
      throw ZPFM_ERR_NOT_SUPPORTED;
  }
  CMyComPtr<IArchiveFolder> archive;
  check(f->Folder.QueryInterface(IID_IArchiveFolder, &archive));
  if (!archive)
    throw ZPFM_ERR_NOT_SUPPORTED;
  // Upstream's Extract refuses a folder its listing names [LONG_PATH]
  // (E_NOTIMPL); said in its words for such a folder.
  if (changedPath(f))
    throw ZPFM_ERR_LONG_PATH;
  CMyComPtr2_Create<IFolderArchiveExtractCallback, Extract> cb;
  cb->state = &state;
  cb->testing = true;
  cb->prefix = prefix;
  cb->panel = panel;
  cb->archive = testedArchive;
  watchVolumes(f);
  // As 7zFM's Test (PanelCopy.cpp): the items' alternate streams too, named
  // below the folder.
  HRESULT result = archive->Extract(ix.data(), ix.size(), 1, 0, NExtract::NPathMode::kCurPaths,
                                    NExtract::NOverwriteMode::kSkip, L"", 1, cb);
  state.rethrow();
  if (state.integrity != ZPFM_OK)
    throw state.integrity;
  if (result != S_OK || state.error != S_OK)
    if (const auto reason = volumeFailure(state, f, result != S_OK ? result : state.error))
      throw reason;
  check(result);
  check(state.error);
}

int64_t Verification::tested(bool onDisk, UInt64 archivesTested, UInt64 packed) {
  if (failures)
    *failures = state.failures;
  if (!state.failures.empty())
    return zpf::went_on(state.failures.front().result);
  if (onDisk) {
    emit(text(ZPF_TEXT("Archives:")) + " " + std::to_string(archivesTested));
    line(ZPF_TEXT("Packed Size"), zpf::size_text(packed, text));
  }
  if (!onDisk && state.testedFiles == 1 && !state.testedFolders && !state.firstTested.empty())
    line(ZPF_TEXT("Name"), state.firstTested);
  else {
    if (!onDisk && names.size() == 1)
      line(ZPF_TEXT("Name"), shownName(names.front()));
    if (state.testedFolders)
      line(ZPF_TEXT("Folders"), std::to_string(state.testedFolders));
    line(ZPF_TEXT("Files"), std::to_string(state.testedFiles));
  }
  line(ZPF_TEXT("Size"), zpf::size_text(state.testedSize, text));
  if (state.testedStreams) {
    // 7zG sets the streams apart with an empty line (ExtractGUI.cpp).
    if (onDisk)
      emit("");
    line(ZPF_TEXT("Alternate Streams"), std::to_string(state.testedStreams));
    line(ZPF_TEXT("Alternate Streams Size"), zpf::size_text(state.testedStreamsSize, text));
  }
  emit("");
  emit(text(ZPF_TEXT("There are no errors")));
  return ZPFM_OK;
}

// As upstream's Test of a filesystem selection (EnumerateDirItemsAndSort):
// a folder is tested as the files inside it, an item that has gone is
// left out, and the files are tested in name order. A link or a special
// file, and a folder that cannot be listed, are reported and the rest
// goes on. Only when nothing at all is left: "Cannot find archive".
int64_t Verification::testOnDisk() {
  std::vector<std::string> archives, pending(names.rbegin(), names.rend());
  while (!pending.empty()) {
    check(state.poll());
    const auto name = std::move(pending.back());
    pending.pop_back();
    const auto path = fs::path(source) / name;
    std::error_code ec;
    const auto st = zpf::os::symlink_status(path, ec);
    if (st.type() == fs::file_type::not_found)
      continue;
    // One that cannot be examined is not taken for gone: reported with its
    // reason, as a folder that cannot be listed; out of memory ends the test.
    if (ec) {
      if (ec == std::errc::not_enough_memory)
        return ZPFM_ERR_NO_MEM;
      state.itemFailure(name, zpf::read_result(ec.value()));
      continue;
    }
    if (zpf::os::is_regular_file(st)) {
      archives.push_back(name);
      continue;
    }
    if (!zpf::os::is_directory(st)) {
      state.itemFailure(name, ZPFM_ERR_NOT_REGULAR);
      continue;
    }
    std::vector<std::string> children;
    if (const int error = zpf::list_names(path.c_str(), children)) {
      state.itemFailure(name, zpf::read_result(error));
      continue;
    }
    for (auto &child : children)
      child = name + "/" + child;
    std::sort(children.rbegin(), children.rend());
    pending.insert(pending.end(), children.begin(), children.end());
  }
  std::sort(archives.begin(), archives.end());
  check(state.poll());
  if (archives.empty() && state.failures.empty())
    state.message(text(ZPF_TEXT("Cannot find archive")), ZPFM_ERR_NOT_FOUND);
  UInt64 packed = 0;
  // As 7zG, one password, asked for once, serves every archive of the run.
  ZpfmUpdateCallbacks asker{sizeof(asker), {sizeof(ZpfmReadCallbacks), nullptr, nullptr, nullptr}, nullptr};
  if (callbacks)
    asker.read = *callbacks;
  if (update)
    asker.event = update->event;
  zpf::PasswordRetry pw{&asker, "", false};
  auto asking = pw.callbacks();
  // No question of the caller's own: an archive that needs one fails as
  // the engine says (NOT_SUPPORTED), as before.
  if (!asker.read.password)
    asking.read.password = nullptr;
  state.cb = &asking.read;
  state.update = &asking;
  SeveralArchives several(archives.size() > 1);
  ArchiveRow row;
  ArchiveRowScope rowScope(row);
  state.archiveRow = &row;
  for (auto &name : archives)
    packed += testArchive(name, pw, row);
  return tested(true, archives.size(), packed);
}

// One archive of a Test on disk; its packed size.
UInt64 Verification::testArchive(const std::string &name, zpf::PasswordRetry &pw, ArchiveRow &row) {
  auto path = fs::path(source) / name;
  testedArchive = path.string();
  // As 7zG's Test (ExtractCallback.cpp BeforeOpen): the title names the
  // archive, and its failing items are listed after its path.
  row.path = testedArchive;
  check(state.event(ZPFM_UPDATE_ARCHIVE, testedArchive, ZPFM_OK));
  State::ArchiveDone done{state};
  const auto volumesNamed = state.volumesNamed;
  UInt64 physical = 0;
  pw.begin();
  pw.available = pw.answered;
  state.hasPassword = false;
  row.listed = false;
  try {
    physical = testOpened(path, pw, row);
  } catch (int64_t failure) {
    // Cancellation, exhaustion and engine faults end the test; an
    // archive that cannot be opened or tested is reported, as upstream
    // does. A question that failed ends it with its reason, not the
    // cancel the engine makes of it.
    if (failure == ZPFM_ERR_ABORTED || failure == ZPFM_ERR_NO_MEM || failure == ZPFM_ERR_INTERNAL)
      throw pw.stopped ? pw.stopped : failure;
    // The failure belongs to this archive; the next one starts clean.
    state.integrity = ZPFM_OK;
    state.error = S_OK;
    state.thrown = nullptr;
    // A volume that failed is this archive's failure, listed once.
    if (state.volumesNamed == volumesNamed)
      state.itemFailure(testedArchive, failure);
  }
  // A question that failed ends the test with its reason.
  if (pw.stopped)
    throw pw.stopped;
  return physical;
}

// Opens and tests an archive on disk; its packed size, 0 for one that does not
// open.
UInt64 Verification::testOpened(const fs::path &path, zpf::PasswordRetry &pw, ArchiveRow &row) {
  ZpfmFolder *arc = nullptr;
  if (checksumTest) {
    // As 7zG's "t -thash": opened as the hash format through the open
    // callback that names the file, so the method comes from its name.
    const int64_t r = zpf_open_format(ctx.p, path.c_str(), "hash", &oc, &arc);
    if (r)
      throw r;
  } else {
    int64_t r = zpfm_folder_open_with_callbacks(ctx.p, path.c_str(), &oc, &arc);
    if (r) {
      r = pw.openResult(r);
      if (r != ZPFM_ERR_NO_FORMAT && r != ZPFM_ERR_WRONG_PASSWORD)
        throw r;
      // As upstream's Test, a file that does not open as an archive is
      // listed in its words (OpenResult_GUI), naming the expected type,
      // or as an encrypted archive when a password was asked.
      state.message(
          zpf::open_result_text(ctx.p->FailedOpen, testedArchive, false, text, r == ZPFM_ERR_WRONG_PASSWORD),
          r);
      row.listed = true;
      return 0;
    }
  }
  // An archive whose test throws is closed too.
  struct Opened {
    ZpfmCtx *ctx;
    ZpfmFolder *&arc;
    bool owned;
    ~Opened() {
      if (owned && arc)
        zpfm_folder_close(ctx, arc);
    }
  } opened{ctx.p, arc, true};
  // The archive's open errors and warnings come first; it is then
  // tested, and it does not count as Ok.
  const auto levels = zpf::arc_levels(arc->Folder);
  const auto openErrors = zpf::open_result_text(levels, testedArchive, true, text);
  // Open errors name the archive: its path is not listed again
  // (upstream's OpenResult).
  if (!openErrors.empty()) {
    state.message(openErrors, zpf::open_result_reason(levels, true));
    row.listed = true;
  }
  UInt32 size;
  check(arc->Folder->GetNumberOfItems(&size));
  std::vector<UInt32> all;
  for (UInt32 i = 0; i < size; i++)
    all.push_back(i);
  testFolder(arc, all, "");
  // As upstream counts its packed size: the file, with everything
  // before or after the archive in it (an SFX stub, trailing data),
  // and every other volume the archive takes (their total physical
  // size, which upstream sums from the volumes' files).
  UInt64 physical = zpf::arc_physical_size(arc->Folder);
  struct stat info{};
  if (!zpf::os::stat(path.c_str(), &info))
    physical = std::max(physical, UInt64(info.st_size));
  return physical;
}

// A hash (Verification::hash): its sums and what it left out, the rows of
// the files it hashed, and the inputs of a checksum file.
struct Hashing {
  Verification &v;
  State &state;
  CHashBundle hashes{};
  // A checksum file is written by upstream's update from these files.
  std::vector<ChecksumInput> inputs{};
  // As upstream does, what cannot be found, listed, opened or read is
  // reported, counted in "Errors: N" and left out of the sums, and the hash
  // goes on; a directory that cannot be listed is hashed as an empty one.
  // Links are followed, as upstream follows them; a link back into the
  // folders being walked, a FIFO or a device is left out.
  UInt64 errors = 0;
  // A row for each file hashed, reported after upstream's rows (below):
  // its path, a tab, and each method's digest.
  std::vector<std::string> fileRows{};
  std::string firstFile{};
  std::set<std::pair<dev_t, ino_t>> walking{}; // folders on the current path
  // The file an existing checksum file is read from, which this run replaces.
  std::optional<std::pair<dev_t, ino_t>> existing{};

  void leaveOut(const fs::path &path, int error) {
    ++errors;
    check(state.skip(path.string(), error));
  }
  void leadsBack(const fs::path &path) {
    ++errors;
    check(state.skipResult(path.string(), ZPFM_ERR_LINK_BACK));
  }
  void unsupported(const fs::path &path) {
    ++errors;
    state.skipped.push_back(path.string());
    check(state.event(ZPFM_UPDATE_INPUT_SKIPPED, path.string(), ZPFM_ERR_NOT_SUPPORTED));
  }
  void row(const std::string &name, bool dir);
  void hashTree(const fs::path &path, const std::string &name);
  int64_t hashItems();
  void hashFiles();
  void reportSums();
};

void Hashing::row(const std::string &name, bool dir) {
  if (dir)
    return;
  if (firstFile.empty())
    firstFile = name;
  for (unsigned i = 0; i < hashes.Hashers.Size(); i++) {
    auto &h = hashes.Hashers[i];
    char digest[256];
    h.WriteToString(k_HashCalc_Index_Current, digest);
    fileRows.push_back(name + "\t" + h.Name.Ptr() + ": " + digest);
  }
}

void Hashing::hashTree(const fs::path &path, const std::string &name) {
  check(state.poll());
  struct stat info{};
  if (zpf::os::stat(path.c_str(), &info))
    return leaveOut(path, errno);
  const bool dir = S_ISDIR(info.st_mode);
  if (!dir && !S_ISREG(info.st_mode))
    return unsupported(path);
  const auto key = std::make_pair(info.st_dev, info.st_ino);
  // A folder it is already walking, or one a link leads back to: the
  // selection's folder or one above it (as Add, zpf::leads_back).
  struct stat own{};
  if (dir && (walking.count(key) || (!zpf::os::lstat(path.c_str(), &own) && S_ISLNK(own.st_mode) &&
                                     zpf::leads_back(v.source, path.string(), info.st_dev, info.st_ino))))
    return leadsBack(path);
  if (v.output && !dir) {
    // The checksum file under another name (a link to it, selected or in a
    // selected folder) is refused as its own name is (chooseNames): its line
    // would hold the file this run replaces.
    if (existing == key)
      throw v.ownInput(name);
    // Left out when it cannot be opened (see ChecksumUpdate::GetStream).
    const int fd = zpf::os::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0)
      return leaveOut(path, errno);
    ::close(fd);
    inputs.push_back({name, path, (UInt64)info.st_size});
    return;
  }
  hashes.InitForNewFile();
  if (!dir) {
    struct File {
      int fd;
      ~File() {
        if (fd >= 0)
          ::close(fd);
      }
    } file{zpf::os::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC)};
    if (file.fd < 0)
      return leaveOut(path, errno);
    struct stat st{};
    if (fstat(file.fd, &st))
      return leaveOut(path, errno);
    if (!S_ISREG(st.st_mode))
      return unsupported(path);
    check(state.at(name, false, ZPFM_STEP_PATH));
    zpf::IoBuffer buffer;
    UInt64 done = 0; // Never reserve file buffers in recursive directory frames.
    for (;;) {
      check(state.poll(st.st_size, done));
      auto n = ::read(file.fd, buffer.data(), buffer.size());
      if (n < 0)
        return leaveOut(path, errno);
      if (!n)
        break;
      hashes.Update(buffer.data(), n);
      done += n;
    }
  }
  hashes.Final(dir, false, wide(name));
  row(name, dir);
  if (dir) {
    std::vector<std::string> children;
    if (const int error = zpf::list_names(path.c_str(), children, true))
      leaveOut(path, error);
    walking.insert(key);
    for (const auto &child : children)
      hashTree(path / child, name + "/" + child);
    walking.erase(key);
  }
}

// As upstream's file manager does, each member is read as a stream and
// hashed; one that fails is reported, counted in "Errors: N" and left out
// of the sums, and the hash goes on.
int64_t Hashing::hashItems() {
  CMyComPtr<IArchiveFolder> archive;
  check(v.folder->Folder.QueryInterface(IID_IArchiveFolder, &archive));
  if (!archive)
    return ZPFM_ERR_NOT_SUPPORTED;
  if (changedPath(v.folder))
    return ZPFM_ERR_LONG_PATH;
  CMyComPtr2_Create<IFolderArchiveExtractCallback, Extract> cb;
  cb->state = &state;
  cb->testing = true;
  cb->hashes = &hashes;
  cb->hashed = [this](const std::string &name, bool dir) {
    row(name, dir);
  };
  watchVolumes(v.folder);
  // As 7zFM's hash of archive items (PanelCopy.cpp): their alternate
  // streams too, named below the folder.
  HRESULT result = archive->Extract(v.indices.data(), v.indices.size(), 1, 0, NExtract::NPathMode::kCurPaths,
                                    NExtract::NOverwriteMode::kSkip, nullptr, 0, cb);
  state.rethrow();
  if (state.integrity != ZPFM_OK)
    throw state.integrity;
  if (result != S_OK || state.error != S_OK)
    if (const auto reason = volumeFailure(state, v.folder, result != S_OK ? result : state.error))
      throw reason;
  check(result);
  check(state.error);
  errors += state.failures.size();
  if (v.failures)
    *v.failures = state.failures;
  return ZPFM_OK;
}

// As upstream's hash of files on disk (PanelCrc.cpp): the folder it
// hashes in is the status and each file the item, cleared at the end
// unless one file was hashed.
void Hashing::hashFiles() {
  std::string base = v.source;
  if (base.empty() || base.back() != '/')
    base += '/';
  // A checksum file is made as 7zG's update makes it: its inputs scanned
  // first (StartScanning).
  check(v.output ? state.event(ZPFM_UPDATE_SCAN, std::string(), ZPFM_OK)
                 : state.at(base, false, ZPFM_STEP_FOLDER));
  if (v.output) {
    // One that cannot be examined is refused where it is read
    // (writeChecksumFile), and nothing replaced.
    struct stat info{};
    const auto there = zpf::os::presence(v.target, true, &info);
    if (there.kind == zpf::os::Presence::There)
      existing = {info.st_dev, info.st_ino};
    else if (there.error == ENOMEM)
      throw ZPFM_ERR_NO_MEM;
  }
  for (auto &name : v.names)
    hashTree(fs::path(v.source) / name, name);
  if (!v.output && hashes.NumFiles != 1)
    check(state.at("", false, ZPFM_STEP_PATH));
}

// Upstream's "Checksum information" rows first (AddHashBundleRes), each a
// name, a tab and its value, then a row for each file. A single file is
// named, with its digests, as upstream shows it, and has no row of its own.
void Hashing::reportSums() {
  const zpf::Text &text = v.text;
  auto pair = [&](const std::string &name, const std::string &value) {
    v.emit(name + "\t" + value);
  };
  // Upstream's "CRC checksum for data:" with the method's name, without colons.
  auto sumName = [&](const char *source, const AString &method) {
    auto name = text(source);
    const auto at = name.find("CRC");
    if (at != std::string::npos)
      name.replace(at, 3, method.Ptr());
    name.erase(std::remove(name.begin(), name.end(), ':'), name.end());
    return name;
  };
  const bool single = hashes.NumFiles == 1 && hashes.NumDirs == 0 && !firstFile.empty();
  if (errors)
    pair(text(ZPF_TEXT("Errors")), std::to_string(errors));
  if (single)
    pair(text(ZPF_TEXT("Name")), firstFile);
  else {
    if (v.names.size() == 1)
      pair(text(ZPF_TEXT("Name")), v.shownName(v.names.front()));
    if (hashes.NumDirs)
      pair(text(ZPF_TEXT("Folders")), std::to_string(hashes.NumDirs));
    pair(text(ZPF_TEXT("Files")), std::to_string(hashes.NumFiles));
  }
  pair(text(ZPF_TEXT("Size")), zpf::size_text(hashes.FilesSize, text));
  if (hashes.NumAltStreams) {
    pair(text(ZPF_TEXT("Alternate Streams")), std::to_string(hashes.NumAltStreams));
    pair(text(ZPF_TEXT("Alternate Streams Size")), zpf::size_text(hashes.AltStreamsSize, text));
  }
  for (unsigned i = 0; i < hashes.Hashers.Size(); i++) {
    auto &h = hashes.Hashers[i];
    char digest[256];
    h.WriteToString(k_HashCalc_Index_DataSum, digest);
    if (single)
      pair(h.Name.Ptr(), digest);
    else {
      pair(sumName(ZPF_TEXT("CRC checksum for data:"), h.Name), digest);
      h.WriteToString(k_HashCalc_Index_NamesSum, digest);
      pair(sumName(ZPF_TEXT("CRC checksum for data and names:"), h.Name), digest);
    }
    if (hashes.NumAltStreams) {
      h.WriteToString(k_HashCalc_Index_StreamsSum, digest);
      pair(sumName(ZPF_TEXT("CRC checksum for streams and names:"), h.Name), digest);
    }
  }
  if (!single)
    for (const auto &fileRow : fileRows)
      v.emit(fileRow);
}

int64_t Verification::hash() {
  Hashing hashing{*this, state};
  UStringVector methods;
  methods.Add(wide(method));
  check(hashing.hashes.SetMethods(methods));
  if (hashing.hashes.Hashers.IsEmpty())
    return ZPFM_ERR_NOT_SUPPORTED;
  if (archiveHash) {
    if (const int64_t r = hashing.hashItems())
      return r;
  } else
    hashing.hashFiles();
  // Generating shows no results, as upstream's update shows none; its title
  // names the checksum file, and it says it is compressing (StartArchive).
  if (output) {
    check(state.event(ZPFM_UPDATE_ARCHIVE, target.string(), ZPFM_OK));
    check(state.event(ZPFM_UPDATE_COMPRESS, std::string(), ZPFM_OK));
    writeChecksumFile(state, target, hashing.inputs, merge);
    return completed(hashing.errors != 0);
  }
  hashing.reportSums();
  return completed(hashing.errors != 0);
}
} // namespace

namespace zpf_parts {
int64_t verify(const char *source, const char *const *items, int64_t count, const char *method,
               const ZpfmReadCallbacks *callbacks, void *user, void (*report)(void *, const char *),
               const char *output, bool merge, bool checksumTest, const zpf::Text &text, bool relative,
               const ZpfOperationIdentity *retained, void *progressUser,
               ZpfArchiveProgressFn progressObserver, const ZpfmUpdateCallbacks *update,
               std::vector<Failure> *failures) {
  if (!source || !items || count <= 0 || count > UINT32_MAX || !method || !report ||
      (callbacks && callbacks->struct_size != sizeof(*callbacks)) ||
      (update && (update->struct_size != sizeof(*update) || &update->read != callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  try {
    Verification verification{source, items,    count,    method,       callbacks,
                              user,   report,   output,   merge,        checksumTest,
                              text,   relative, retained, progressUser, progressObserver,
                              update, failures};
    return verification.run();
  } catch (int64_t r) {
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    return zpf::system_result(e.code(), ZPFM_ERR_DATA);
  } catch (...) {
    return zpf::abi_exception();
  }
}
} // namespace zpf_parts
extern "C" int64_t zpf_checksum_abi_version(void) {
  return ZPF_CHECKSUM_ABI_VERSION;
}
extern "C" int64_t zpf_checksum_test(const char *source, const char *const *items, int64_t count,
                                     const ZpfmReadCallbacks *callbacks, void *user, ZpfmReportFn report) {
  return verify(source, items, count, "Test", callbacks, user, report, nullptr, false, true);
}
extern "C" int64_t zpf_checksum_generate(const char *source, const char *const *items, int64_t count,
                                         const char *output, int64_t merge,
                                         const ZpfmReadCallbacks *callbacks, void *user,
                                         void (*report)(void *, const char *)) {
  if (!output || !*output || (merge != 0 && merge != 1))
    return ZPFM_ERR_INVALID_ARG;
  return verify(source, items, count, "SHA256", callbacks, user, report, output, merge != 0);
}

// Hash and test text entry points: update callbacks also report what is left
// out or fails.
static const ZpfmReadCallbacks *readOf(const ZpfmUpdateCallbacks *cb) {
  return cb ? &cb->read : nullptr;
}
extern "C" int64_t zpf_verify_text(const char *source, const char *const *items, int64_t count,
                                   const char *method, const ZpfmUpdateCallbacks *cb, void *user,
                                   ZpfmReportFn report, ZpfTextLookup lookup, void *textUser) {
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, method, readOf(cb), user, report, nullptr, false, false,
                    {lookup, textUser}, true, nullptr, nullptr, nullptr, cb));
}
extern "C" int64_t zpf_verify_progress_text(const char *source, const char *const *items, int64_t count,
                                            const char *method, const ZpfmUpdateCallbacks *cb, void *user,
                                            ZpfmReportFn report, ZpfTextLookup lookup, void *textUser,
                                            void *progressUser, ZpfArchiveProgressFn progressObserver) {
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, method, readOf(cb), user, report, nullptr, false, false,
                    {lookup, textUser}, true, nullptr, progressUser, progressObserver, cb));
}
extern "C" int64_t zpf_checksum_test_text(const char *source, const char *const *items, int64_t count,
                                          const ZpfmUpdateCallbacks *cb, void *user, ZpfmReportFn report,
                                          ZpfTextLookup lookup, void *textUser) {
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, "Test", readOf(cb), user, report, nullptr, false, true,
                    {lookup, textUser}, true, nullptr, nullptr, nullptr, cb));
}
extern "C" int64_t zpf_checksum_generate_text(const char *source, const char *const *items, int64_t count,
                                              const char *output, int64_t merge,
                                              const ZpfmUpdateCallbacks *cb, void *user, ZpfmReportFn report,
                                              ZpfTextLookup lookup, void *textUser) {
  if (!output || !*output || (merge != 0 && merge != 1))
    return ZPFM_ERR_INVALID_ARG;
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, "SHA256", readOf(cb), user, report, output, merge != 0, false,
                    {lookup, textUser}, true, nullptr, nullptr, nullptr, cb));
}
extern "C" int64_t zpf_checksum_test_direct_text(const char *source, const char *const *items, int64_t count,
                                                 const ZpfmUpdateCallbacks *cb, void *user,
                                                 ZpfmReportFn report, ZpfTextLookup lookup, void *textUser) {
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, "Test", readOf(cb), user, report, nullptr, false, true,
                    {lookup, textUser}, false, nullptr, nullptr, nullptr, cb));
}
extern "C" int64_t zpf_checksum_generate_direct_text(const char *source, const char *const *items,
                                                     int64_t count, const char *output, int64_t merge,
                                                     const ZpfmUpdateCallbacks *cb, void *user,
                                                     ZpfmReportFn report, ZpfTextLookup lookup,
                                                     void *textUser) {
  if (!output || !*output || (merge != 0 && merge != 1))
    return ZPFM_ERR_INVALID_ARG;
  const zpf::OperationEnd end(cb);
  return end(verify(source, items, count, "SHA256", readOf(cb), user, report, output, merge != 0, false,
                    {lookup, textUser}, false, nullptr, nullptr, nullptr, cb));
}
