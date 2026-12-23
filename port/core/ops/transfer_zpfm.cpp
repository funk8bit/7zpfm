// Provider orchestration. Archive updates use the Agent's temp archive
// strategy; archive-to-archive data goes through a private filesystem staging dir.
#define ZPFM_API __attribute__((visibility("default")))
#include "operation_parts.hpp"
#include "../os/fatal_exit.hpp"
using namespace zpf_parts;
namespace zpf_parts {
std::recursive_mutex archiveMutationMutex;
} // namespace zpf_parts
thread_local ZpfArchiveScan *zpfArchiveScan = nullptr;
namespace {
// Set once at engine load, before any operation threads. Upstream's default
// follows the process locale; the portable seam requires UTF-8 paths, including
// on codec worker threads. Never toggle this process-wide flag per operation.
struct Utf8FileNames {
  Utf8FileNames() { g_ForceToUTF8 = true; }
};
const Utf8FileNames utf8FileNames;
} // namespace
namespace zpf_parts {
// Whether an encrypted item failed as a wrong password makes it fail, which
// is asked about when it was remembered (zpf::password_item_failure).
bool encryptedFailure(const std::vector<Failure> &failures) {
  for (const auto &failure : failures)
    if (failure.kind == ZPFM_UPDATE_ENCRYPTED_ERROR && zpf::password_item_failure(failure.result))
      return true;
  return false;
}
thread_local ArchiveRow *currentArchiveRow = nullptr;
// The size observer installed on this thread (zpf_archive_progress_install):
// every operation run on it without an observer of its own reports to it.
thread_local ZpfArchiveProgressFn installedObserver = nullptr;
thread_local void *installedObserverUser = nullptr;
} // namespace zpf_parts
namespace {
// Hashes each member's data as the archive yields it.
Z7_CLASS_IMP_NOQIB_1(HashOut, ISequentialOutStream)
public:
CHashBundle *hashes = nullptr;
};
Z7_COM7F_IMF(HashOut::Write(const void *data, UInt32 size, UInt32 *processed)) try {
  hashes->Update(data, size);
  if (processed)
    *processed = size;
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}
// The memory request function installed on this thread (zpfm_memory.h).
thread_local ZpfMemoryRequestFn memoryRequest = nullptr;
thread_local void *memoryUser = nullptr;
} // namespace
namespace zpf_parts {
// Several archives are processed: a request names the archive, as upstream's
// does in its multi-archive mode (ExtractCallback.cpp).
thread_local bool memorySeveralArchives = false;
// Upstream currently requests this policy only for RAR5/RAR7 dictionaries >1 GiB.
// A missing setting preserves the handler's default (4 GiB). Over the limit,
// the request function the frontend installed on this thread asks, as
// upstream's CMemDialog asks; without one, or on Skip, the archive is left out.
Z7_COM7F_IMF(Extract::RequestMemoryUse(UInt32 flags, UInt32, UInt32, const wchar_t *path, UInt64 required,
                                       UInt64 *allowed, UInt32 *answer)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  RINOK(state->poll());
  if (flags & NRequestMemoryUseFlags::k_IsReport)
    return S_OK;
  // A store that cannot be loaded keeps the handler's default, as an absent
  // value does, without reading it again for the value; but no memory, a
  // settings read, takes the core's fatal exit, and no descriptor free ends
  // the extraction with that reason (as the work folder's read,
  // WorkDir_zpfm.cpp).
  const int store = NZpfm::NKv::State();
  if (store == -ENOMEM)
    zpf::out_of_memory_exit();
  if (store == -EMFILE || store == -ENFILE) {
    *answer = NRequestMemoryAnswerFlags::k_Stop;
    return state->fail(HRESULT_FROM_WIN32(-store));
  }
  UInt32 gb = 0;
  if (store >= 0)
    NZpfm::NKv::Get_UInt32("Extraction/MemLimit", gb);
  if (gb && gb != UINT32_MAX)
    *allowed = UInt64(gb) << 30;
  if (required <= *allowed) {
    *answer = NRequestMemoryAnswerFlags::k_Allow;
    return S_OK;
  }
  if (memoryRequest) {
    const auto inGb = [](UInt64 n) {
      return (int64_t)((n + ((UInt64(1) << 30) - 1)) >> 30);
    };
    size_t ram = sizeof(size_t) << 29;
    const bool ramKnown = NWindows::NSystem::GetRamSize(ram);
    // As upstream's: the file the engine names, and the archive only when
    // several are processed.
    const auto file = path ? utf8(path) : std::string();
    const std::string named = memorySeveralArchives ? archive : std::string();
    ZpfMemoryRequest request{
        sizeof(request), inGb(required),
        inGb(*allowed),  ramKnown ? std::max<int64_t>(1, (int64_t)(((UInt64)ram + (1u << 29)) >> 30)) : 0,
        named.c_str(),   file.c_str(),
        testing ? 1 : 0};
    ZpfMemoryAnswer reply{sizeof(reply), ZPF_MEMORY_SKIP, request.required_gb, 0};
    if (memoryRequest(memoryUser, &request, &reply)) {
      *answer = NRequestMemoryAnswerFlags::k_Stop;
      return state->fail(E_ABORT);
    }
    RINOK(state->poll());
    // The limit changed for later operations is saved whichever action was
    // chosen, as upstream's; 0 takes the handler's own back. It is written at
    // once, and a write that fails is passed over, as upstream's registry
    // write (Save_LimitGB): the limit still holds for this process.
    if (reply.save && reply.limit_gb >= 0 && reply.limit_gb <= (int64_t(1) << 30)) {
      NZpfm::NKv::Set_UInt32("Extraction/MemLimit", (UInt32)reply.limit_gb);
      NZpfm::NKv::Flush();
      *allowed = UInt64(reply.limit_gb) << 30;
    }
    if (reply.action == ZPF_MEMORY_ALLOW) {
      *answer = NRequestMemoryAnswerFlags::k_Allow;
      return S_OK;
    }
  }
  *answer = NRequestMemoryAnswerFlags::k_Limit_Exceeded | NRequestMemoryAnswerFlags::k_SkipArc;
  state->integrity = ZPF_EXTRACT_ERR_MEMORY_LIMIT;
  return state->fail(E_OUTOFMEMORY);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::CryptoGetTextPassword(BSTR *out)) {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  // Reading an archive's items: upstream's extract question.
  zpf::PasswordQuestionScope kind(ZPF_PASSWORD_QUESTION_READ);
  return state->getPassword(out);
}
Z7_COM7F_IMF(Extract::SetTotal(UInt64 n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  total = n;
  return state->poll(total);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::SetCompleted(const UInt64 *n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return n ? state->poll(total, *n) : state->poll(total);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::AskWrite(const wchar_t *, Int32, const FILETIME *, const UInt64 *, const wchar_t *,
                               BSTR *, Int32 *)) try {
  return E_NOTIMPL;
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::ShowMessage(const wchar_t *p)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (testing)
    state->itemFailure(utf8(p), ZPFM_ERR_READ);
  else
    state->message(shown(p), ZPFM_ERR_WRITE);
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::SetCurrentFilePath(const wchar_t *)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::SetNumFiles(UInt64 n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  state->counters.files_total = State::counter(n);
  state->counters.files = 0;
  return state->poll();
} catch (...) {
  return state->caught();
}
// Staging writes into a private, empty directory, so a name that exists there
// belongs to an earlier item that the destination filesystem treats as the
// same name: a case or Unicode normalisation twin. Never overwrite it; the
// later item is staged again in a pass of its own, or reported as skipped.
// The path is the one upstream writes the item at, made from its folders'
// real names; the item's own name may be its handler's placeholder.
Z7_COM7F_IMF(Extract::AskOverwrite(const wchar_t *path, const FILETIME *, const UInt64 *, const wchar_t *,
                                   const FILETIME *, const UInt64 *, Int32 *answer)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  twins.push_back(utf8(path));
  *answer = NOverwriteAnswer::kNo;
  return state->poll();
} catch (...) {
  return state->caught();
}
// The item's step in upstream's words for extraction's ask modes
// (ExtractCallback.cpp PrepareOperation); a Test's extraction is its test.
int64_t Extract::step(Int32 mode) const {
  namespace A = NArchive::NExtract::NAskMode;
  switch (mode) {
  case A::kExtract:
    return testing ? ZPFM_STEP_TESTING : ZPFM_STEP_EXTRACTING;
  case A::kTest:
    return ZPFM_STEP_TESTING;
  case A::kSkip:
    return ZPFM_STEP_SKIPPING;
  case A::kReadExternal:
    return ZPFM_STEP_READING;
  default:
    return ZPFM_STEP_BLANK;
  }
}
Z7_COM7F_IMF(Extract::PrepareOperation(const wchar_t *name, Int32 folder, Int32 mode, const UInt64 *)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  isFolder = folder != 0;
  // Made in the members' own room, kept from item to item.
  item.assign(prefix);
  zpf::append_utf8(item, name);
  if (!isFolder && mode == NArchive::NExtract::NAskMode::kExtract)
    zpf::assign_utf8_name(writing, name);
  else
    writing.clear();
  RINOK(state->at(item, isFolder, step(mode)));
  return state->poll();
} catch (...) {
  return state->caught();
}
} // namespace zpf_parts
namespace {
// Upstream words a write it could not make with the system's reason (its
// POSIX MyFormatMessage: "Cannot open output file : errno=63 : File name too
// long : path"); the write counts with that reason, as the port's own writes
// count theirs, and a message without one as a write that failed. The number
// is taken only where upstream's words put it, right after their fixed text,
// which holds no " : ": a path later in the message (an archive's name) never
// gives the reason.
int64_t writeMessageReason(const std::string &text) {
  const auto at = text.find(" : ");
  if (at == std::string::npos || text.compare(at, 9, " : errno=") != 0)
    return ZPFM_ERR_WRITE;
  int error = 0;
  for (size_t i = at + 9; i < text.size() && text[i] >= '0' && text[i] <= '9' && error < 100000; ++i)
    error = error * 10 + (text[i] - '0');
  return error > 0 ? zpf::write_result(error) : ZPFM_ERR_WRITE;
}
} // namespace
namespace zpf_parts {
// A message names an item that could not be written (or, while testing, an
// input the test could not use, such as a file listed in a checksum file);
// upstream lists it and goes on, leaving that item out.
// Out of memory, as the system gives it there, ends the operation, and a
// full disk (ENOSPC, EDQUOT) stops it, as one met writing a file does
// (ArchiveStaging::stageItems): no later item is extracted.
Z7_COM7F_IMF(Extract::MessageError(const wchar_t *p)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (testing) {
    state->itemFailure(utf8(p), ZPFM_ERR_READ);
    return state->poll();
  }
  const auto reason = writeMessageReason(utf8(p));
  state->message(shown(p), reason);
  if (reason == ZPFM_ERR_NO_SPACE)
    return state->fail(HRESULT_FROM_WIN32(ENOSPC));
  return reason == ZPFM_ERR_NO_MEM ? state->fail(E_OUTOFMEMORY) : state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Extract::SetRatioInfo(const UInt64 *in, const UInt64 *out)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  // Decoder input is packed; normalize to the presentation's unpacked/packed pair.
  if (in)
    state->counters.output = State::counter(*in);
  if (out)
    state->counters.input = State::counter(*out);
  return state->poll();
} catch (...) {
  return state->caught();
}
} // namespace zpf_parts
namespace {
// An item's failure as upstream's file manager words it (ExtractCallback.cpp,
// SetExtractErrorMessage): its own reason, and for an item of an encrypted
// archive, or the handler's claim of a wrong password, the event that lists it
// with " : Wrong password?" (ZPFM_UPDATE_ENCRYPTED_ERROR), whatever the reason.
struct ItemFailure {
  int64_t result;
  int64_t kind;
  bool known = true;
};
static ItemFailure itemResult(Int32 result, Int32 encrypted) {
  namespace R = NArchive::NExtract::NOperationResult;
  const int64_t kind =
      encrypted || result == R::kWrongPassword ? ZPFM_UPDATE_ENCRYPTED_ERROR : ZPFM_UPDATE_ITEM_ERROR;
  switch (result) {
  case R::kUnsupportedMethod:
    return {ZPFM_ERR_UNSUPPORTED_METHOD, kind};
  case R::kCRCError:
    return {ZPFM_ERR_CRC, kind};
  case R::kDataError:
    return {ZPFM_ERR_DATA, kind};
  case R::kUnexpectedEnd:
    return {ZPFM_ERR_UNEXPECTED_END, kind};
  case R::kUnavailable:
    return {ZPFM_ERR_UNAVAILABLE, kind};
  case R::kHeadersError:
    return {ZPFM_ERR_HEADERS, kind};
  case R::kDataAfterEnd:
    return {ZPFM_ERR_DATA_AFTER_END, kind};
  case R::kIsNotArc:
    return {ZPFM_ERR_NO_FORMAT, kind};
  case R::kWrongPassword:
    return {ZPFM_ERR_WRONG_PASSWORD, kind};
  default:
    return {ZPFM_ERR_DATA, ZPFM_UPDATE_MESSAGE, false};
  }
}
// A result upstream has no words for, listed as its SetExtractErrorMessage
// lists it: "Error #<n>", the guess for an encrypted item, then the item.
static std::string unknownItem(const std::string &item, Int32 result, Int32 encrypted) {
  std::string text = zpf::user_text()(ZPF_TEXT("Error #%1"), std::to_string((UInt32)result).c_str());
  if (encrypted)
    text += " : " + zpf::user_text()(ZPF_TEXT("Wrong password?"));
  return text + " : " + item;
}
} // namespace
namespace zpf_parts {
// Each failing item is reported and kept as written; the operation goes on,
// as upstream's does.
Z7_COM7F_IMF(Extract::SetOperationResult(Int32 result, Int32 encrypted)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  writing.clear();
  // ZPF: upstream flushes an unread block as data errors. Its 7z extraction,
  // stopped by running out of memory, passes the rest of its block on as data
  // errors while that exception is being handled (7zExtract.cpp, catch(...)
  // and FlushCorrupted); CHM does so too, and goes on. Those items were never
  // read, so they are neither counted nor listed: the exception is kept and
  // stops the operation, which reports out of memory. A failure reported
  // while another exception is handled is real (CHM reports a damaged block
  // from its own catch) and is listed.
  if (result != NArchive::NExtract::NOperationResult::kOK && zpf::handling_out_of_memory())
    return state->caught();
  if (!isFolder) {
    if (state->counters.files < 0)
      state->counters.files = 0;
    ++state->counters.files;
  }
  RINOK(state->notify());
  if (result != NArchive::NExtract::NOperationResult::kOK) {
    const auto failure = itemResult(result, encrypted);
    state->itemFailure(failure.known ? item : unknownItem(item, result, encrypted), failure.result,
                       failure.kind);
  }
  return state->poll();
} catch (...) {
  return state->caught();
}
// A Test takes the stream path too, which gives each item's size for its
// summary; nothing is written either way.
Z7_COM7F_IMF(Extract::UseExtractToStream(Int32 *use)) try {
  *use = hashes || testing ? 1 : 0;
  return S_OK;
} catch (...) {
  return state->caught();
}
// A link member is hashed as its stored data, as upstream hashes it.
Z7_COM7F_IMF(Extract::GetStream7(const wchar_t *name, Int32 folder, ISequentialOutStream **out, Int32 mode,
                                 IGetProp *getProp)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  *out = nullptr;
  isFolder = folder != 0;
  altStream = false;
  if (getProp) {
    NWindows::NCOM::CPropVariant prop;
    RINOK(getProp->GetProp(kpidIsAltStream, &prop))
    altStream = prop.vt == VT_BOOL && prop.boolVal != VARIANT_FALSE;
  }
  member = utf8(name);
  stored = name;
  item = prefix + member;
  streaming = mode == NArchive::NExtract::NAskMode::kExtract;
  if (streaming) {
    hashes->InitForNewFile();
    if (!isFolder) {
      auto *spec = new HashOut;
      CMyComPtr<ISequentialOutStream> stream = spec;
      spec->hashes = hashes;
      *out = stream.Detach();
    }
  }
  return state->poll();
} catch (...) {
  return state->caught();
}
// A Test or a hash reads each item as a stream: a Test of archives on disk
// names its step, as 7zG's; a hash, and a Test in an archive view, which
// upstream's panel runs in stream mode, the item's path alone
// (PrepareOperation7 sets the path, as a file).
Z7_COM7F_IMF(Extract::PrepareOperation7(Int32 mode)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  RINOK(hashes || panel ? state->at(item, false, ZPFM_STEP_PATH) : state->at(item, isFolder, step(mode)));
  return state->poll();
} catch (...) {
  return state->caught();
}
// A damaged member is reported and left out of the sums.
Z7_COM7F_IMF(Extract::SetOperationResult8(Int32 result, Int32 encrypted, UInt64 size)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (streaming && result == NArchive::NExtract::NOperationResult::kOK) {
    hashes->Final(isFolder, altStream, stored);
    hashed(member, isFolder);
  }
  if (!hashes && result == NArchive::NExtract::NOperationResult::kOK) {
    if (isFolder)
      ++state->testedFolders;
    else if (altStream) {
      ++state->testedStreams;
      state->testedStreamsSize += size;
    } else {
      if (!state->testedFiles)
        state->firstTested = member;
      ++state->testedFiles;
      state->testedSize += size;
    }
  }
  streaming = false;
  return SetOperationResult(result, encrypted);
} catch (...) {
  return state->caught();
}
// A failure found after the items, such as a damaged block at the end of a
// solid 7z archive ("#0"), or one reported for an item by index.
Z7_COM7F_IMF(Extract::ReportExtractResult(Int32 result, Int32 encrypted, const wchar_t *name)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (result != NArchive::NExtract::NOperationResult::kOK) {
    const auto failure = itemResult(result, encrypted);
    const auto failed = prefix + utf8(name);
    state->itemFailure(failure.known ? failed : unknownItem(failed, result, encrypted), failure.result,
                       failure.kind);
  }
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::MoveArc_Start(const wchar_t *, const wchar_t *to, UInt64 size, Int32)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  state->committing = true;
  RINOK(state->event(ZPFM_UPDATE_COMMIT_BEGIN, to));
  return state->poll(size, 0);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::MoveArc_Progress(UInt64 size, UInt64 done)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return state->poll(size, done);
} catch (...) {
  return state->caught();
}
// Past the atomic commit point, do not report cancellation as a failed write.
Z7_COM7F_IMF(Update::MoveArc_Finish()) {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  state->moved();
  state->committed("");
  return S_OK;
}
Z7_COM7F_IMF(Update::Before_ArcReopen()) {
  return S_OK;
}
Z7_COM7F_IMF(Update::CryptoGetTextPassword(BSTR *out)) {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  // Changing an archive: upstream's update question.
  zpf::PasswordQuestionScope kind(ZPF_PASSWORD_QUESTION_UPDATE);
  return state->getPassword(out);
}
Z7_COM7F_IMF(Update::CryptoGetTextPassword2(Int32 *defined, BSTR *out)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  zpf::PasswordQuestionScope kind(ZPF_PASSWORD_QUESTION_UPDATE);
  *defined = state->hasPassword;
  *out = nullptr;
  return *defined ? state->getPassword(out) : S_OK;
} catch (...) {
  return state->caught();
}
// Reopening after a committed update is mandatory, even after cancellation.
Z7_COM7F_IMF(Update::SetTotal(const UInt64 *, const UInt64 *)) try {
  return S_OK;
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::SetCompleted(const UInt64 *, const UInt64 *)) {
  return S_OK;
}
Z7_COM7F_IMF(Update::SetTotal(UInt64 n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  total = n;
  return state->poll(total);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::SetCompleted(const UInt64 *n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return n ? state->poll(total, *n) : state->poll(total);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::CompressOperation(const wchar_t *p)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  RINOK(state->at(utf8(p), false, ZPFM_STEP_ADDING));
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::DeleteOperation(const wchar_t *p)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  RINOK(state->event(ZPFM_UPDATE_DELETE, p));
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::OperationResult(Int32 n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (n)
    return state->fail();
  if (state->counters.files < 0)
    state->counters.files = 0;
  ++state->counters.files;
  return state->poll();
} catch (...) {
  return state->caught();
}
// Upstream's words for the update as a whole (duplicate or colliding names):
// listed as upstream shows them, not as an item with a reason; Add's as 7zG
// shows them, without the agent's "Error: ".
Z7_COM7F_IMF(Update::UpdateErrorMessage(const wchar_t *p)) {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  static const wchar_t prefix[] = L"Error: ";
  if (p && state->addMessages && !wcsncmp(p, prefix, wcslen(prefix)))
    p += wcslen(prefix);
  return state->diagnostic(p, E_FAIL, ZPFM_UPDATE_MESSAGE);
}
Z7_COM7F_IMF(Update::SetNumFiles(UInt64 n)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  state->counters.files_total = State::counter(n);
  state->counters.files = 0;
  // The scan is done: Add says it is compressing, as 7zG's StartArchive does;
  // a copy into an archive only counts (UpdateCallback100.cpp).
  if (state->addMessages)
    RINOK(state->event(ZPFM_UPDATE_COMPRESS));
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::SetRatioInfo(const UInt64 *in, const UInt64 *out)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  if (in)
    state->counters.input = State::counter(*in);
  if (out)
    state->counters.output = State::counter(*out);
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::OpenFileError(const wchar_t *p, HRESULT h)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return state->unreadable(p, h);
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::ReadingFileError(const wchar_t *p, HRESULT h)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return state->readFailure(p, h);
} catch (...) {
  return state->caught();
}
// A member that fails while an archive is repacked is named with its reason,
// as upstream's file manager names it (UpdateCallback100.cpp), and the handler
// decides: a 7z update stops at a damaged block, while data after the end only
// warns, naming the member for the frontend to word, and the update goes on.
Z7_COM7F_IMF(Update::ReportExtractResult(Int32 n, Int32 encrypted, const wchar_t *name)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  namespace R = NArchive::NExtract::NOperationResult;
  const std::string member = name ? utf8(name) : std::string();
  if (n == R::kDataAfterEnd) {
    RINOK(state->event(ZPFM_UPDATE_DATA_AFTER_END, member, ZPFM_OK))
  } else if (n != R::kOK) {
    const auto failure = itemResult(n, encrypted);
    RINOK(state->event(failure.kind, failure.known ? member : unknownItem(member, n, encrypted),
                       failure.result))
  }
  return state->poll();
} catch (...) {
  return state->caught();
}
// Each item's step in upstream's words (UpdateCallbackGUI2.cpp
// SetOperation_Base): an operation it has none for clears the status.
Z7_COM7F_IMF(Update::ReportUpdateOperation(UInt32 op, const wchar_t *p, Int32 folder)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  static const int64_t steps[] = {ZPFM_STEP_ADDING,      ZPFM_STEP_UPDATING,  ZPFM_STEP_ANALYZING,
                                  ZPFM_STEP_REPLICATING, ZPFM_STEP_REPACKING, ZPFM_STEP_SKIPPING,
                                  ZPFM_STEP_DELETING,    ZPFM_STEP_HEADER};
  RINOK(state->at(utf8(p), folder != 0, op < std::size(steps) ? steps[op] : ZPFM_STEP_BLANK));
  return state->poll();
} catch (...) {
  return state->caught();
}
Z7_COM7F_IMF(Update::ScanError(const wchar_t *p, HRESULT h)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  return state->unreadable(p, h);
} catch (...) {
  return state->caught();
}
// Add says it is scanning, with the path, as 7zG does; a copy into an archive
// shows the path only, as a file (UpdateCallback100.cpp drops isDir).
Z7_COM7F_IMF(Update::ScanProgress(UInt64, UInt64, UInt64, const wchar_t *p, Int32 folder)) try {
  const std::lock_guard<std::recursive_mutex> hold(state->calls);
  const auto path = utf8(p);
  if (state->addMessages)
    RINOK(state->event(ZPFM_UPDATE_SCAN, folder && !path.empty() ? path + "/" : path, ZPFM_OK))
  else
    RINOK(state->at(path, false, ZPFM_STEP_PATH));
  return state->poll();
} catch (...) {
  return state->caught();
}
int64_t openProgress(void *p, int64_t tf, int64_t tb, int64_t cf, int64_t cb) {
  auto &s = *static_cast<State *>(p);
  return s.cb && s.cb->progress ? s.cb->progress(s.cb->user, tf, tb, cf, cb) : 0;
}
int64_t openPassword(void *p, const char **out) {
  auto &s = *static_cast<State *>(p);
  if (!s.cb || !s.cb->password)
    return ZPFM_ERR_NOT_SUPPORTED;
  int64_t r = s.cb->password(s.cb->user, out);
  if (!r && *out) {
    s.password = *out;
    s.hasPassword = true;
  }
  return r;
}
void check(HRESULT h) {
  if (h != S_OK)
    throw zpf_map_hresult(h);
}
// Archive reads on a context forget what an earlier read of its volumes left.
void watchVolumes(const ZpfmFolder *folder) {
  if (folder && folder->Ctx && folder->Ctx->VolumeFailure)
    folder->Ctx->VolumeFailure->clear();
}
// A volume of the archive that failed when it was opened again or read
// (volume_streams.hpp) is the read's failure: it is listed with its reason,
// as the open names one it cannot open, and the read stops with that reason.
// ZPFM_OK when none did, or when the read stopped for a cancel.
int64_t volumeFailure(State &state, const ZpfmFolder *folder, HRESULT stopped) {
  if (stopped == E_ABORT || !folder || !folder->Ctx || !folder->Ctx->VolumeFailure)
    return ZPFM_OK;
  std::string volume;
  const auto reason = folder->Ctx->VolumeFailure->take(volume);
  if (reason != ZPFM_OK) {
    state.itemFailure(volume, reason);
    ++state.volumesNamed;
  }
  return reason;
}
// A port result (from a zpfm_ or zpf_ call), thrown as it is: never mapped as
// if it were an HRESULT, which would make every reason an internal error.
void checkResult(int64_t r) {
  if (r != ZPFM_OK)
    throw r;
}
// An update that stopped on an input failure reports that input's reason; one
// that a callback's exception stopped (State::caught) reports that.
void check(HRESULT h, const State &state) {
  state.rethrow();
  if (h != S_OK && state.sourceFailure != ZPFM_OK && h != E_ABORT)
    throw state.sourceFailure;
  check(h);
}
// An archive update whose temporary archive could not be made or put in place
// names it as upstream's update does (UI/Common/Update.cpp): upstream's words,
// the system's reason and the paths, with the reason errno gives; an archive
// that changed under the operation says so. A temporary archive that could not
// be written for want of space or size is named with that reason. Returns
// ZPFM_OK when nothing of the kind happened. An archive edit, whose update
// writes into its private stage, names the user's archive (shown) in place of
// any path in the stage.
int64_t reportCommit(State &state, int64_t thrown, const fs::path &stage, const std::string &shown) {
  auto &failure = zpf::commit_failure();
  auto &temporary = zpf::commit_temporary();
  if (!stage.empty()) {
    const auto inStage = [&](const std::string &path) {
      return path.compare(0, stage.native().size() + 1, stage.native() + "/") == 0;
    };
    if (inStage(failure.path))
      failure.path = shown;
    if (inStage(failure.other))
      failure.other = shown;
    if (failure.other == failure.path)
      failure.other.clear();
    if (inStage(temporary))
      temporary = shown;
  }
  int64_t reason = ZPFM_OK;
  if (failure.changed) {
    reason = ZPFM_ERR_CHANGED;
    state.event(ZPFM_UPDATE_ERROR, failure.path, reason);
  } else if (failure.message) {
    reason = zpf::write_result(failure.error);
    std::string text =
        zpf::user_text()(failure.message) + " : " + zpf::user_error(failure.error) + " : " + failure.path;
    if (!failure.other.empty())
      text += " : " + failure.other;
    state.event(ZPFM_UPDATE_MESSAGE, text, reason);
  } else if (failure.recorded()) {
    reason = zpf::write_result(failure.error);
    state.event(ZPFM_UPDATE_ERROR, failure.path, reason);
  } else if (!temporary.empty() && state.sourceFailure == ZPFM_OK &&
             (thrown == ZPFM_ERR_NO_SPACE || thrown == ZPFM_ERR_TOO_LARGE)) {
    reason = thrown;
    state.event(ZPFM_UPDATE_ERROR, temporary, reason);
  }
  if (reason != ZPFM_OK) {
    failure.clear();
    temporary.clear();
  }
  return reason;
}
void checkCommit(HRESULT h, State &state) {
  state.rethrow();
  if (h == S_OK) {
    zpf::commit_failure().clear();
    return;
  }
  if (const auto reason = reportCommit(state, zpf_map_hresult(h)))
    throw reason;
  check(h, state);
}
// 7zG's update, which 7zFM's Add runs, fails when a handler leaves an input
// open ("There are unclosed input files:" and their names, Update.cpp); the
// agent's update the port runs has no such check, so Add makes it here, from
// upstream's own count, before anything is published. Upstream's result is
// E_FAIL, which 7zG words "Unspecified error"; the core's table reads E_FAIL
// as a data error (zpf_map_hresult), which would blame the inputs, so the Add
// fails with ZPFM_ERR_INTERNAL, the table's word for a failure it cannot name,
// and true here: the fault is the format handler's, inside the engine.
void checkInputsClosed(ZpfArchiveScan &scan, State &state) {
  const auto open = zpf_agent_scan_open_inputs(scan);
  if (open.IsEmpty())
    return;
  state.message(zpf::user_text()(ZPF_TEXT("There are unclosed input files:")), ZPFM_ERR_INTERNAL);
  for (unsigned i = 0; i < open.Size(); ++i)
    state.message(zpf::os::text(open[i]), ZPFM_ERR_INTERNAL);
  throw ZPFM_ERR_INTERNAL;
}
// Where a filesystem copy into root makes the file or link that replaces an
// existing one: in a stage in root, made at the first replacement, when the
// target's folder is on its mount, so a copy that ends early leaves it only
// there; beside the target otherwise, as when the stage cannot be made.
struct ReplaceStage {
  fs::path root;
  std::unique_ptr<FolderStage> stage;
  zpf::MountKey mount{};
  bool usable = true;
  explicit ReplaceStage(fs::path folder) : root(std::move(folder)) {}
  fs::path folderFor(const fs::path &target) {
    const auto parent = target.parent_path();
    if (!stage && usable) {
      try {
        stage = std::make_unique<FolderStage>(root, nullptr);
        usable = zpf::mount_of(stage->stage.fd, mount);
      } catch (int64_t) {
        usable = false;
      }
    }
    if (!usable)
      return parent;
    const int fd = zpf::os::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    zpf::MountKey here{};
    const bool same = fd >= 0 && zpf::mount_of(fd, here) && here == mount;
    if (fd >= 0)
      ::close(fd);
    return same ? stage->stage.path : parent;
  }
  // Removes the stage once the copy is done; one that cannot be is listed.
  void finish(State &state) {
    if (stage)
      removeStage(stage->stage, state);
  }
};
Stages &stages() {
  static Stages *const all = [] {
    auto *made = new Stages;
    std::atexit([] {
      std::lock_guard<std::mutex> hold(stages().lock);
      for (const auto *stage : stages().live)
        if (!stage->keep)
          zpf::remove_tree(stage->path.c_str(), true);
      stages().live.clear();
    });
    return made;
  }();
  return *all;
}
std::shared_ptr<NestedLevel> nestedLevel(const ZpfOperationIdentity &id) {
  return id.parent ? std::static_pointer_cast<NestedLevel>(id.cache) : nullptr;
}
// The path the user sees for an archive level: the outer file, then each
// nested member as the address shows it (archiveShownPath). Private copies
// never cross the seam.
std::string levelPath(const ZpfOperationIdentity &id) {
  if (!id.parent)
    return id.source.path;
  const auto &parent = *id.parent;
  return levelPath(parent) + "/" +
         zpf::archiveShownPath(parent.directory.empty() ? id.member : parent.directory + "/" + id.member);
}
} // namespace zpf_parts
std::string zpf::shown_path(const ZpfOperationIdentity &id) {
  return levelPath(id) + (id.directory.empty() ? "" : "/" + zpf::archiveShownPath(id.directory));
}
bool zpf::private_stage(const std::string &path) {
  // The part of path that exists with its links resolved, as the system takes
  // it. One that cannot be examined is judged as written: making or opening
  // it then says why it fails. Out of memory ends the operation.
  std::error_code failed;
  const auto real = zpf::os::weakly_canonical(path, failed);
  zpf::os::ends_on_out_of_memory(failed);
  std::lock_guard<std::mutex> hold(stages().lock);
  for (const auto *stage : stages().live)
    if (within(path, stage->path) || (!failed && within(real, stage->path)))
      return true;
  return false;
}
namespace {
// A view path split where the system's part ends: the deepest folder or file
// that exists, and the rest (inside an archive). Found from the root forward,
// so no system call sees a path an archive's folders make longer than the
// system takes. A part missing ends the walk; any other failure is thrown.
static std::pair<fs::path, fs::path> splitContainer(const fs::path &p) {
  fs::path prefix, rest;
  bool inside = false;
  for (const auto &part : p) {
    if (inside) {
      rest /= part;
      continue;
    }
    const fs::path next = prefix / part;
    struct stat st{};
    if (zpf::os::stat(next.c_str(), &st)) {
      const int error = errno;
      if (error != ENOENT && error != ENOTDIR)
        throw fs::filesystem_error("stat", next, std::error_code(error, std::generic_category()));
      if (prefix.empty())
        throw ZPFM_ERR_NOT_FOUND;
      inside = true;
      rest /= part;
      continue;
    }
    prefix = next;
    if (!S_ISDIR(st.st_mode))
      inside = true;
  }
  if (prefix.empty())
    throw ZPFM_ERR_NOT_FOUND;
  return {prefix, rest};
}
} // namespace
namespace zpf_parts {
// Do not follow links when recursively transferring or deleting source trees.
fs::path physicalContainer(fs::path p) {
  return zpf::os::canonical(splitContainer(p).first);
}
} // namespace zpf_parts
namespace {
// A view path with its system part made canonical and the rest as written,
// as weakly_canonical gives it, without a system call on the whole path.
// Whether a view path is a folder on disk as a whole (not one inside an
// archive), without a system call on the whole path.
static bool systemFolder(const fs::path &p) {
  const auto split = splitContainer(p);
  return split.second.empty() && zpf::os::is_directory(split.first);
}
static fs::path logicalPath(const fs::path &p) {
  const auto split = splitContainer(p);
  const auto container = zpf::os::canonical(split.first);
  return split.second.empty() ? container : (container / split.second).lexically_normal();
}
// Whether a tree-listed archive holds an item whose path its handler lists
// reduced to a placeholder: deeper than 4,096 levels, or of 32,768 UTF-16
// units or more (WimIn.cpp, CDatabase::GetItemPath). Each folder's depth is
// found once, from its parent's; a parent chain that does not reach the root
// counts as reduced.
// The text of a name or path as upstream's extraction writes it, from its
// UString: as the listing's text (utf8_name), but half of a surrogate pair as
// written (archiveSurrogatesAs), so it names the file on disk.
} // namespace
namespace zpf_parts {
std::string writtenText(const UString &u) {
  return zpf::archiveSurrogatesAs(zpf::utf8_name(u), true);
}
} // namespace zpf_parts
namespace {
// The tree proxy's folder that lists a file: its parent's folder (or the
// parent's streams), or a root folder; -1 when the parent has none.
static int treeContainer(const CProxyArc2 &proxy, const CProxyFile2 &file) {
  if (file.Parent < 0)
    return file.IsAltStream ? (int)k_Proxy2_AltRootDirIndex : (int)k_Proxy2_RootDirIndex;
  const auto &parent = proxy.Files[(unsigned)file.Parent];
  return file.IsAltStream ? parent.AltDirIndex : parent.DirIndex;
}
} // namespace
namespace zpf_parts {
bool reducedTreePath(const CProxyArc2 &proxy) {
  const unsigned levels = 1u << 12, units = 1u << 15;
  const unsigned dirs = proxy.Dirs.Size();
  auto container = [&](const CProxyFile2 &file) {
    return treeContainer(proxy, file);
  };
  std::vector<int> depth(dirs, -1);
  for (unsigned d = 0; d < dirs && d < k_Proxy2_NumRootDirs; ++d)
    depth[d] = 0;
  std::vector<unsigned> chain;
  for (unsigned d = 0; d < dirs; ++d) {
    int at = (int)d;
    chain.clear();
    while (at >= 0 && depth[(unsigned)at] < 0) {
      if (chain.size() >= dirs || proxy.Dirs[(unsigned)at].ArcIndex < 0)
        return true;
      chain.push_back((unsigned)at);
      at = container(proxy.Files[(unsigned)proxy.Dirs[(unsigned)at].ArcIndex]);
    }
    if (at < 0)
      return true;
    for (auto c = chain.rbegin(); c != chain.rend(); ++c) {
      depth[*c] = depth[(unsigned)at] + 1;
      at = (int)*c;
    }
  }
  for (unsigned i = 0; i < proxy.NumFiles; ++i) {
    const auto &file = proxy.Files[i];
    const int c = container(file);
    if (c < 0 || (unsigned)c >= dirs)
      return true;
    if ((unsigned)depth[(unsigned)c] + 1 > levels ||
        proxy.Dirs[(unsigned)c].PrefixLen + file.NameLen >= units)
      return true;
  }
  return false;
}
// ZPF: upstream writes a reduced WIM path back as its placeholder. Its update
// takes an unchanged item's path from kpidPath, which the handler reduces to
// "[LONG_PATH]/[LONG_PATH_ITEM]": folders are lost and the result is success.
// Every change to an archive asks this first: upstream's CanUpdate, and no
// path its tree handler lists reduced.
bool zpf_agent_addressable(CAgent &agent) {
  return agent.CanUpdate() && !(agent._proxy2 && reducedTreePath(*agent._proxy2));
}
// Nested views take the outermost physical archive's value; one that cannot
// be read stops the operation, naming the archive. That archive is the file
// its open resolved, through any links: one opened by a link is still an
// archive, as Extract follows the link (extract_run_zpfm.cpp).
zpf::Quarantine operationQuarantine(const ZpfOperationIdentity &id, State &state) {
  const ZpfOperationIdentity *physical = &id;
  while (physical->parent)
    physical = physical->parent.get();
  const auto &path = physical->source.physical;
  zpf::Quarantine quarantine;
  if (!zpf::quarantine_of_archive(path, zpf::os::is_regular_file(zpf::os::symlink_status(path)), quarantine))
    throw state.unmarked(path, errno);
  return quarantine;
}
bool within(const fs::path &p, const fs::path &root) {
  auto rel = p.lexically_relative(root);
  return p == root || (!rel.empty() && *rel.begin() != "..");
}
} // namespace zpf_parts
namespace {
// A copy or move onto itself, refused before anything is written, with
// upstream's words: "Cannot copy files onto itself" for the source folder, and
// FSFolderCopy's IsDestChild message naming the destination for a selected
// folder. ZPF: upstream swaps the copy and move wording; each says its own.
int64_t ontoItself(const ZpfmUpdateCallbacks *update, bool move, const std::string &destination) {
  if (update && update->event) {
    const auto t = zpf::user_text();
    const std::string text = destination.empty() ? t(ZPF_TEXT("Cannot copy files onto itself"))
                             : move ? t(ZPF_TEXT("Cannot move folder onto itself : %1"), destination.c_str())
                                    : t(ZPF_TEXT("Cannot copy folder onto itself : %1"), destination.c_str());
    update->event(update->read.user, ZPFM_UPDATE_MESSAGE, text.c_str(), ZPFM_ERR_INVALID_ARG);
  }
  return ZPFM_ERR_INVALID_ARG;
}
} // namespace
namespace zpf_parts {
// New files and directories take the quarantine value chosen by policy. As
// upstream's file manager does, a directory that cannot be listed is created
// empty, with default permissions, and left out, and an entry that cannot be
// examined is left out; the copy goes on. A file that cannot be opened stops
// it, unless the copy is staged for an archive (state.skipUnreadable), which
// leaves it out too.
// Times and modes do not stop a copy: a filesystem that keeps neither (FAT,
// some network or FUSE mounts) still receives the data. Upstream's copy
// ignores both; here each is listed with the item (shown) and the reason, and
// counts as a failure, so a move keeps its sources. Only rwx bits are kept,
// and a mode is set only when it differs.
void unsetMetadata(State &state, const char *message, int error, const fs::path &shown) {
  // Out of memory (ENOMEM, a converted name's included) is never a time or
  // mode left unset and listed while the operation goes on: it ends the
  // operation, as State::skipResult ends it.
  if (error == ENOMEM)
    throw std::bad_alloc();
  state.message(zpf::user_text()(message) + " : " + zpf::user_error(error) + " : " + shown.string(),
                zpf::system_result(ZPFM_ERR_WRITE, error));
}
} // namespace zpf_parts
namespace {
// source is the item as it was read, so one gone since keeps its times.
void copyMetadata(const struct stat &source, const fs::path &to, bool mode, State &state,
                  const fs::path &shown) {
  const struct timespec times[2] = {{0, UTIME_OMIT}, zpf::stat_mtime(source)};
  if (zpf::os::utimensat(AT_FDCWD, to.c_str(), times, AT_SYMLINK_NOFOLLOW))
    unsetMetadata(state, ZPF_TEXT("Cannot set file time"), errno, shown);
  struct stat now{};
  const mode_t bits = source.st_mode & 0777;
  // ponytail: a mode that cannot be read, out of memory included, is set
  // anyway; the set is what decides, and says out of memory itself.
  if (mode && (zpf::os::lstat(to.c_str(), &now) || (now.st_mode & 07777) != bits) &&
      zpf::os::fchmodat(AT_FDCWD, to.c_str(), bits, 0))
    unsetMetadata(state, ZPF_TEXT("Cannot set file attribute"), errno, shown);
}
// A folder created by a copy takes the source's mode (unless it could not be
// listed) and times; one that already existed keeps its own.
void folderMetadata(int infoError, const struct stat &info, const fs::path &to, bool mode, State &state) {
  if (infoError)
    unsetMetadata(state, ZPF_TEXT("Cannot set file time"), infoError, to);
  else
    copyMetadata(info, to, mode, state, to);
}
} // namespace
namespace zpf_parts {
thread_local TransferAsk *transferAsk = nullptr;
} // namespace zpf_parts
namespace {
// A file that meets an existing name, decided as upstream's AskWrite decides
// it. Returns true when copyTree has handled the item.
bool renameItem(const fs::path &from, const fs::path &to, State &state, bool replace);
bool askedCollision(const fs::path &from, const fs::path &to, State &state, const zpf::Quarantine &quarantine,
                    bool links, HardLinkCopies *hardLinks) {
  struct stat existing{};
  const auto there = zpf::os::presence(to.c_str(), false, &existing);
  if (there.kind == zpf::os::Presence::Absent)
    return false;
  // A name that cannot be examined is not taken for a free one: the copy
  // stops with its reason, as a create there would (out of memory too).
  if (there.kind == zpf::os::Presence::Failed)
    throw state.unwritable(to.string(), there.error);
  if (S_ISDIR(existing.st_mode)) {
    state.message(zpf::user_text()(ZPF_TEXT("Cannot replace folder with file with same name")) + " : " +
                      to.string(),
                  ZPFM_ERR_EXISTS);
    return true;
  }
  struct stat incoming{};
  const bool known = !zpf::os::lstat(from.c_str(), &incoming);
  const ZpfTransferCollision collision{sizeof(collision),
                                       to.c_str(),
                                       from.c_str(),
                                       static_cast<int64_t>(existing.st_size),
                                       known ? static_cast<int64_t>(incoming.st_size) : -1,
                                       static_cast<int64_t>(zpf::stat_mtime(existing).tv_sec),
                                       known ? static_cast<int64_t>(zpf::stat_mtime(incoming).tv_sec) : 0,
                                       known ? 1 : 0};
  // Nothing is asked once the operation was cancelled.
  check(state.poll());
  const auto answer = transferAsk->fn(transferAsk->user, &collision);
  if (answer < 0)
    throw answer;
  if (answer == ZPF_TRANSFER_SKIP_ITEM) {
    // A copy leaves the file out as upstream does, and so does a move that
    // renames. A move that copies keeps every source when it leaves anything
    // out, so it lists the file to say why.
    if (transferAsk->move && !state.renaming) {
      state.skipped.push_back(from.string());
      check(state.event(ZPFM_UPDATE_INPUT_SKIPPED, from.string(), ZPFM_ERR_EXISTS));
    }
    return true;
  }
  const auto put = [&](const fs::path &target, bool replace) {
    if (state.renaming)
      renameItem(from, target, state, replace);
    else
      copyTree(from, target, state, replace, quarantine, links, hardLinks);
  };
  if (answer == ZPF_TRANSFER_REPLACE_ITEM) {
    put(to, true);
    return true;
  }
  if (answer != ZPF_TRANSFER_RENAME_ITEM)
    throw ZPFM_ERR_INVALID_ARG;
  const auto name = zpf::auto_name(to.filename().string(), [&](const std::string &candidate) {
    // A candidate that cannot be examined is not free: the copy stops with why.
    const auto taken = zpf::os::presence((to.parent_path() / candidate).c_str(), false);
    if (taken.kind == zpf::os::Presence::Failed)
      throw state.unwritable((to.parent_path() / candidate).string(), taken.error);
    return taken.kind == zpf::os::Presence::There;
  });
  if (name.empty()) {
    state.message(zpf::user_text()(ZPF_TEXT("Cannot create name for file")) + " : " + to.string(),
                  ZPFM_ERR_EXISTS);
    throw ZPFM_ERR_EXISTS;
  }
  put(to.parent_path() / name, false);
  return true;
}
// A file or link of copyTree's; status is from's, a link's target's when it
// is followed; value is room for its quarantine value, the walk's. Kept out
// of copyTree, whose frame every folder level holds (1,024 levels at most).
[[gnu::noinline]] void copyFile(const fs::path &from, const fs::path &to, State &state, bool replace,
                                const zpf::Quarantine &quarantine, bool links, HardLinkCopies *hardLinks,
                                fs::file_status status, bool followed, std::string &value) {
  // A named pipe, device or socket, or one a followed link leads to, is never
  // read (a read could wait without end): it is left out with its reason, and
  // the copy goes on, never asking about a file of its name.
  if (!zpf::os::is_regular_file(status) && !zpf::os::is_symlink(status)) {
    check(state.skipResult(from.string(), ZPFM_ERR_NOT_REGULAR));
    return;
  }
  if (transferAsk && !replace && askedCollision(from, to, state, quarantine, links, hardLinks))
    return;
  // The file being copied, as upstream's copy names its source
  // (FSFolderCopy.cpp SetCurrentFilePath).
  check(state.at(from.native(), false, ZPFM_STEP_PATH));
  if (links && zpf::os::is_symlink(status)) {
    // The link as it is: its target's bytes.
    const auto target = zpf::os::read_symlink_bytes(from);
    std::error_code linked;
    if (replace) {
      // Made in the replacement stage or beside the destination, on its
      // filesystem, and renamed over it.
      const auto folder = state.replacing ? state.replacing->folderFor(to) : to.parent_path();
      std::string pattern = (folder / ".zpf-link-XXXXXX").string();
      if (zpf::os::mkdtemp(pattern))
        throw state.unwritable(to.string(), errno);
      const fs::path dir = pattern;
      try {
        zpf::os::create_symlink_bytes(target, dir / "link", linked);
        if (linked)
          throw state.unwritable(to.string(), linked.value());
        check(state.poll());
        zpf::os::rename(dir / "link", to, linked);
        if (linked)
          throw state.unwritable(to.string(), linked.value());
        zpf::os::remove(dir);
      } catch (...) {
        zpf::remove_tree(dir.c_str(), false);
        throw;
      }
    } else {
      zpf::os::create_symlink_bytes(target, to, linked);
      if (linked)
        throw state.unwritable(to.string(), linked.value());
    }
    return;
  }
  if (!zpf::os::is_regular_file(status))
    throw ZPFM_ERR_NOT_SUPPORTED;
  struct File {
    int fd;
    ~File() {
      if (fd >= 0)
        ::close(fd);
    }
  };
  // Never waits on a FIFO swapped in since the check above (refused below).
  File in{zpf::os::open(from.c_str(), O_RDONLY | (followed ? 0 : O_NOFOLLOW) | O_NONBLOCK | O_CLOEXEC)};
  if (in.fd < 0) {
    const int error = errno;
    if (!state.skipUnreadable)
      throw state.stop(from.string(), error);
    check(state.skip(from.string(), error));
    return;
  }
  // One swapped for a FIFO or device since the check above is named.
  struct stat st{};
  const bool examined = !fstat(in.fd, &st);
  if (!examined || !S_ISREG(st.st_mode)) {
    const int error = examined ? ENOTSUP : errno;
    if (!state.skipUnreadable)
      throw state.stop(from.string(), error);
    check(state.skip(from.string(), error));
    return;
  }
  if (hardLinks && !replace && st.st_nlink > 1) {
    auto it = hardLinks->find({st.st_dev, st.st_ino});
    // Out of memory examining the copy made ends the operation: it is never
    // taken for a changed copy, and copied again apart.
    const int64_t copied = it == hardLinks->end() ? ZPFM_ERR_NOT_FOUND : it->second.check();
    if (copied == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (copied == ZPFM_OK) {
      std::error_code linked;
      zpf::os::create_hard_link(it->second.path, to, linked);
      if (linked)
        throw state.unwritable(to.string(), linked.value());
      // Adding a link changes ctime. Capture it for subsequent aliases.
      if (!it->second.capture(it->second.path) && it->second.error == ENOMEM)
        throw std::bad_alloc();
      return;
    }
  }
  // The file written: to itself, or a temporary renamed over it.
  fs::path temporary;
  const fs::path &output = replace ? temporary : to;
  File out{-1};
  if (replace) {
    const auto folder = state.replacing ? state.replacing->folderFor(to) : to.parent_path();
    std::string temp = (folder / ".zpf-copy-XXXXXX").string();
    out.fd = zpf::os::mkostemp(temp, O_CLOEXEC);
    // Recording its name allocates: the temporary goes if that fails.
    if (out.fd >= 0)
      try {
        temporary = temp;
      } catch (...) {
        zpf::os::unlink(temp.c_str());
        throw;
      }
  } else
    out.fd = zpf::os::open(to.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC, 0600);
  if (out.fd < 0) {
    const int error = errno;
    throw state.unwritable(to.string(), error);
  }
  try {
    // Directory recursion must not reserve a file buffer in every stack frame:
    // native worker stacks can be exhausted by only a few nested directories.
    // Borrow only for the regular file currently being copied.
    zpf::IoBuffer buf;
    UInt64 done = 0;
    for (;;) {
      check(state.poll(st.st_size, done));
      ssize_t n = ::read(in.fd, buf.data(), buf.size());
      if (n < 0) {
        const int error = errno;
        throw state.stop(from.string(), error);
      }
      if (!n)
        break;
      ssize_t pos = 0;
      while (pos < n) {
        auto w = ::write(out.fd, buf.data() + pos, n - pos);
        if (w <= 0)
          throw state.unwritable(to.string(), w < 0 ? errno : ENOSPC);
        pos += w;
      }
      done += n;
    }
    // Metadata is part of staging: failure must not replace the live file.
    if (!zpf::quarantine_for_fd(quarantine, in.fd, value))
      throw state.unmarked(from.string(), errno);
    if (!zpf::quarantine_write_fd(out.fd, value))
      throw state.unwritable(to.string(), errno);
    // The copying user owns the result: keep only rwx bits, like extraction.
    copyMetadata(st, output, true, state, to);
    if (!state.published.note(out.fd))
      throw state.unwritable(to.string(), errno);
    // The copy as later names of its file find it: its path is kept only
    // for a file with other names.
    const bool remembered = hardLinks && !replace && st.st_nlink > 1;
    ZpfArchiveIdentity written;
    if (remembered)
      written.path = to.string();
    if (::fstat(out.fd, &written.original))
      throw state.unwritable(to.string(), errno);
    if (::close(out.fd) != 0) {
      out.fd = -1;
      throw state.unwritable(to.string(), errno);
    }
    out.fd = -1;
    check(state.poll(st.st_size, done));
    std::error_code renamed;
    if (replace)
      zpf::os::rename(output, to, renamed); // commit only a complete file; never follow a target link
    if (renamed)
      throw state.unwritable(to.string(), renamed.value());
    if (remembered)
      (*hardLinks)[{st.st_dev, st.st_ino}] = written;
  } catch (...) {
    std::error_code e;
    zpf::os::remove(output, e);
    throw;
  }
}
// copyTree at depth below where it started, each level's names and paths
// kept in walk.
void copyWalk(const fs::path &from, const fs::path &to, State &state, bool replace,
              const zpf::Quarantine &quarantine, bool links, HardLinkCopies *hardLinks, Walk &walk,
              size_t depth) {
  check(state.poll());
  std::error_code unreadable;
  auto status = zpf::os::symlink_status(from, unreadable);
  zpf::os::ends_on_out_of_memory(unreadable);
  if (unreadable) {
    check(state.skip(from.string(), unreadable.value()));
    return;
  }
  // Staged for an archive: a link is copied as what it leads to; one that
  // leads nowhere, or back into a folder it is reached through, is left out.
  bool followed = false;
  if (state.followFrom && zpf::os::is_symlink(status)) {
    struct stat target{};
    if (zpf::os::stat(from.c_str(), &target)) {
      check(state.skip(from.string(), errno));
      return;
    }
    if (S_ISDIR(target.st_mode) &&
        zpf::leads_back(state.followFrom->string(), from.string(), target.st_dev, target.st_ino)) {
      check(state.skipResult(from.string(), ZPFM_ERR_LINK_BACK));
      return;
    }
    status = zpf::os::status(from, unreadable);
    zpf::os::ends_on_out_of_memory(unreadable);
    if (unreadable) {
      check(state.skip(from.string(), unreadable.value()));
      return;
    }
    followed = true;
  }
  if (zpf::os::is_directory(status)) {
    struct stat info{};
    const int infoError =
        (followed ? zpf::os::stat(from.c_str(), &info) : zpf::os::lstat(from.c_str(), &info)) ? errno : 0;
    if (!infoError && state.privateFolder && info.st_dev == state.privateFolder->st_dev &&
        info.st_ino == state.privateFolder->st_ino)
      return;
    bool created = false;
    int unmarked = 0;
    if (zpf::os::exists(zpf::os::symlink_status(to))) {
      // Asked one item at a time, or replacing, folders merge; a folder cannot
      // take the place of a file, and that stops, as upstream stops.
      if (!zpf::os::is_directory(zpf::os::symlink_status(to)) || (!transferAsk && !replace))
        throw state.uncreatable(to.string(), EEXIST);
    } else {
      std::error_code made;
      if (!zpf::os::create_directory(to, made))
        throw state.uncreatable(to.string(), made ? made.value() : EEXIST);
      created = true;
      // A quarantine that cannot be read stops the copy. A folder that cannot
      // be read, or has gone, is made empty and left out with its reason
      // (below), and nothing of it is copied; one that still lists stops the
      // copy (an ACL may refuse only its attributes).
      std::string &value = walk.value;
      if (!zpf::quarantine_for_path(quarantine, from.c_str(), value)) {
        unmarked = errno;
        if (unmarked != EACCES && unmarked != EPERM && unmarked != ENOENT && unmarked != ENOTDIR)
          throw state.unmarked(from.string(), unmarked);
      } else if (!zpf::quarantine_write_path(to.c_str(), value))
        throw state.unwritable(to.string(), errno);
    }
    // Names are read before going in: no folder stays open per level. Each
    // child's paths are made in this depth's room (walk).
    auto &level = walk.at(depth);
    if (const int error = zpf::list_names(from.c_str(), level.names, followed)) {
      check(state.skip(from.string(), error));
      if (created)
        folderMetadata(infoError, info, to, false, state);
      return;
    }
    if (unmarked)
      throw state.unmarked(from.string(), unmarked);
    for (const auto &child : level.names) {
      level.from = from;
      level.from /= child;
      level.to = to;
      level.to /= child;
      copyWalk(level.from, level.to, state, replace, quarantine, links, hardLinks, walk, depth + 1);
    }
    if (created)
      folderMetadata(infoError, info, to, true, state);
    return;
  }
  copyFile(from, to, state, replace, quarantine, links, hardLinks, status, followed, walk.value);
}
} // namespace
namespace zpf_parts {
void copyTree(const fs::path &from, const fs::path &to, State &state, bool replace,
              const zpf::Quarantine &quarantine, bool links, HardLinkCopies *hardLinks) {
  Walk walk;
  copyWalk(from, to, state, replace, quarantine, links, hardLinks, walk, 0);
}
} // namespace zpf_parts
namespace {
// Records the filesystem holding a destination directory, then flushes every
// filesystem the transfer wrote. Runs before any source deletion. A failure
// names the directory with its reason.
int64_t flushDestination(State &state, const fs::path &dir) {
  // Recording the folder allocates: whatever stops it closes the folder.
  struct Folder {
    int fd;
    ~Folder() {
      if (fd >= 0)
        ::close(fd);
    }
  } folder{zpf::os::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC)};
  if (folder.fd < 0 || !state.published.note(folder.fd)) {
    const int error = errno;
    return state.unwritable(dir.string(), error);
  }
  if (state.published.flush())
    return ZPFM_OK;
  const int error = errno;
  return state.unwritable(dir.string(), error);
}
// Publish a tree staged on the destination filesystem by rename, with
// copyTree's collision rules: a new name must not exist; replace overwrites
// files atomically and merges directories. Data is never copied again, except
// into a subdirectory on another filesystem.
void moveTree(const fs::path &from, const fs::path &to, State &state, bool replace,
              const zpf::Quarantine &quarantine) {
  check(state.poll());
  const auto status = zpf::os::symlink_status(from);
  if (zpf::os::is_directory(status)) {
    struct stat info{};
    const int infoError = zpf::os::lstat(from.c_str(), &info) ? errno : 0;
    bool created = false;
    if (zpf::os::exists(zpf::os::symlink_status(to))) {
      if (!replace || !zpf::os::is_directory(zpf::os::symlink_status(to)))
        throw state.uncreatable(to.string(), EEXIST);
    } else {
      std::error_code made;
      if (!zpf::os::create_directory(to, made))
        throw state.uncreatable(to.string(), made ? made.value() : EEXIST);
      created = true;
      std::string value;
      if (!zpf::quarantine_for_path(quarantine, from.c_str(), value))
        throw state.unmarked(to.string(), errno);
      if (!zpf::quarantine_write_path(to.c_str(), value))
        throw state.unwritable(to.string(), errno);
    }
    // The staged folder is private: one that cannot be listed is named by
    // its destination.
    std::vector<std::string> children;
    if (const int error = zpf::list_names(from.c_str(), children))
      throw state.unwritable(to.string(), error);
    for (const auto &child : children)
      moveTree(from / child, to / child, state, replace, quarantine);
    if (created)
      folderMetadata(infoError, info, to, true, state);
    return;
  }
  if (!zpf::os::is_symlink(status)) {
    if (!zpf::os::is_regular_file(status))
      throw ZPFM_ERR_NOT_SUPPORTED;
    struct File {
      int fd;
      ~File() {
        if (fd >= 0)
          ::close(fd);
      }
    } in{zpf::os::open(from.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)};
    struct stat st{};
    if (in.fd < 0 || fstat(in.fd, &st))
      throw state.unwritable(to.string(), errno);
    if (!S_ISREG(st.st_mode))
      throw ZPFM_ERR_WRITE;
    // Metadata precedes publication; at most rwx bits survive. The destination
    // filesystem is flushed when the transfer completes. Upstream's writer set
    // the staged mode and times, ignoring a time it could not set: setting the
    // same times again lists it here.
    std::string value;
    if (!zpf::quarantine_for_fd(quarantine, in.fd, value))
      throw state.unmarked(to.string(), errno);
    if (!zpf::quarantine_write_fd(in.fd, value))
      throw state.unwritable(to.string(), errno);
    if ((st.st_mode & 07777) != (st.st_mode & 0777) && fchmod(in.fd, st.st_mode & 0777))
      unsetMetadata(state, ZPF_TEXT("Cannot set file attribute"), errno, to);
    const struct timespec times[2] = {{0, UTIME_OMIT}, zpf::stat_mtime(st)};
    if (futimens(in.fd, times))
      unsetMetadata(state, ZPF_TEXT("Cannot set file time"), errno, to);
    if (!state.published.note(in.fd))
      throw state.unwritable(to.string(), errno);
  }
  const int published = replace ? zpf::os::rename(from.c_str(), to.c_str())
                                : zpf::rename_exclusive(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str());
  if (!published)
    return;
  if (errno == EXDEV) {
    copyTree(from, to, state, replace, quarantine, true);
    return;
  }
  throw state.unwritable(to.string(), errno);
}
} // namespace
namespace zpf_parts {
// Whether a source's stat call succeeded. Out of memory examining a source
// (ENOMEM, a converted name's included) ends the operation: it is never taken
// for a changed input, or for one to leave out.
bool examined(int failed) {
  if (failed && errno == ENOMEM)
    throw std::bad_alloc();
  return !failed;
}
// Archive creation and moves keep a directory they cannot list without its
// contents, and leave out an entry below it they cannot examine; the operation
// reports them. Returns false when anything was left out. A selected input
// that cannot be examined, and anything for other callers, fails. Out of
// memory examining any entry, or whether a folder is a mount, ends the
// operation (examined): nothing is left out for it. With
// followFrom (the folder the inputs are named from) links are followed as the
// scan follows them: one that leads nowhere, or back into a folder it is
// reached through, is recorded as itself and not entered. With mounts, a
// mount (zpf::mount_root) is neither entered nor recorded, but named there:
// its sources are not deleted, as upstream's removal never enters one.
bool snapshot(const fs::path &p, std::vector<SourceEntry> &entries, bool keepUnlisted, bool listed,
              const fs::path *followFrom, bool throughLink, std::vector<std::string> *mounts) {
  struct stat st{};
  if (!examined(zpf::os::lstat(p.c_str(), &st))) {
    if (!keepUnlisted || !listed)
      throw zpf::read_result();
    return false;
  }
  // A named pipe, device or socket is left out by the operation, which names
  // it: it is not recorded, so no source is deleted.
  if (!S_ISDIR(st.st_mode) && !S_ISREG(st.st_mode) && !S_ISLNK(st.st_mode))
    return false;
  if (mounts && !throughLink && S_ISDIR(st.st_mode)) {
    struct stat up{};
    if (zpf::mount_root(AT_FDCWD, p.c_str(), st,
                        examined(zpf::os::lstat(p.parent_path().c_str(), &up)) ? up.st_dev : st.st_dev)) {
      mounts->push_back(p.string());
      return false;
    }
  }
  // A link that cannot be read is left out by the scan; its stat still guards
  // it. Out of memory reading it ends the operation: it is never recorded as
  // a link with no target.
  std::error_code unread;
  auto link = S_ISLNK(st.st_mode) ? zpf::os::read_symlink_bytes(p, unread) : fs::path{};
  zpf::os::ends_on_out_of_memory(unread);
  SourceEntry entry{p, st, std::move(link)};
  entry.throughLink = throughLink;
  bool complete = true, enter = S_ISDIR(st.st_mode), through = throughLink;
  if (followFrom && S_ISLNK(st.st_mode)) {
    struct stat target{};
    const auto leads = zpf::os::presence(p.c_str(), true, &target);
    if (leads.kind == zpf::os::Presence::Failed && leads.error == ENOMEM)
      throw std::bad_alloc(); // out of memory ends the operation
    if (leads.kind != zpf::os::Presence::There)
      complete = false;
    else if (S_ISDIR(target.st_mode) &&
             zpf::leads_back(followFrom->string(), p.string(), target.st_dev, target.st_ino))
      complete = false; // left out, as the scan leaves it: the link itself is its entry
    else if (!S_ISDIR(target.st_mode) && !S_ISREG(target.st_mode))
      complete = false; // a special file it leads to is left out too
    else {
      entry.followed = true;
      entry.target = target;
      enter = S_ISDIR(target.st_mode);
      through = true;
    }
  }
  if (enter) {
    std::vector<std::string> children;
    const int error = zpf::list_names(p.c_str(), children, entry.followed);
    if (error && !keepUnlisted)
      throw zpf::read_result(error);
    for (const auto &child : children)
      complete = snapshot(p / child, entries, keepUnlisted, true, followFrom, through, mounts) && complete;
    complete = complete && !error;
  }
  entries.push_back(std::move(entry));
  return complete;
}
// The mounts a snapshot left out (snapshot), each named with its reason.
void reportMounts(State &state, const std::vector<std::string> &mounts) {
  for (const auto &path : mounts)
    check(state.event(ZPFM_UPDATE_MESSAGE,
                      zpf::user_text()(ZPF_TEXT("The folder is a mount point")) + " : " + path,
                      ZPFM_ERR_NOT_SUPPORTED));
}
} // namespace zpf_parts
namespace {
bool sameStat(const struct stat &st, const struct stat &old) {
  return st.st_dev == old.st_dev && st.st_ino == old.st_ino && st.st_mode == old.st_mode &&
         st.st_size == old.st_size && zpf::stat_mtime(st).tv_sec == zpf::stat_mtime(old).tv_sec &&
         zpf::stat_mtime(st).tv_nsec == zpf::stat_mtime(old).tv_nsec &&
         zpf::stat_ctime(st).tv_sec == zpf::stat_ctime(old).tv_sec &&
         zpf::stat_ctime(st).tv_nsec == zpf::stat_ctime(old).tv_nsec;
}
} // namespace
namespace zpf_parts {
bool unchangedSource(const SourceEntry &e, bool target) {
  struct stat st{};
  if (!examined(zpf::os::lstat(e.path.c_str(), &st)) || !sameStat(st, e.info))
    return false;
  // A link that could not be read was recorded with no target, and compares
  // so; a followed one is checked as itself and, with target, as what it
  // leads to.
  if (S_ISLNK(st.st_mode)) {
    std::error_code unread;
    const auto link = zpf::os::read_symlink_bytes(e.path, unread);
    zpf::os::ends_on_out_of_memory(unread);
    if (link != e.link)
      return false;
  }
  return !e.followed || !target || (examined(zpf::os::stat(e.path.c_str(), &st)) && sameStat(st, e.target));
}
// Open without following links and compare streams, not just sizes/CRC or an
// archive Test result. fstat plus a later lstat detect ordinary writer races.
// ZPFM_OK when the contents are equal, ZPF_ARCHIVE_RETAINED_DIFFERS when they
// differ, else the reason a file could not be opened or read. follow: a
// followed link, a, is opened through.
int64_t compareContents(const fs::path &a, const fs::path &b, State &state, bool noAtime, bool follow) {
  struct File {
    int fd;
    ~File() {
      if (fd >= 0)
        ::close(fd);
    }
  };
  const int flags = O_RDONLY | (follow ? 0 : O_NOFOLLOW);
  File left{zpf::os::open_preserving_atime(a.c_str(), flags, 0, noAtime)};
  // A file whose access time cannot be kept (EPERM: Linux's O_NOATIME refused
  // to a non-owner; ENOTSUP: macOS) was read without keeping it, as upstream
  // reads it; it is compared so too.
  if (left.fd < 0 && noAtime && (errno == EPERM || errno == ENOTSUP))
    left.fd = zpf::os::open_preserving_atime(a.c_str(), flags, 0, false);
  if (left.fd < 0)
    return errno == ELOOP ? ZPF_ARCHIVE_RETAINED_DIFFERS : zpf::read_result();
  File right{zpf::os::open(b.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC)};
  if (right.fd < 0)
    return errno == ELOOP ? ZPF_ARCHIVE_RETAINED_DIFFERS : zpf::read_result();
  struct stat l{}, r{};
  if (fstat(left.fd, &l) || fstat(right.fd, &r))
    return zpf::read_result();
  if (!S_ISREG(l.st_mode) || !S_ISREG(r.st_mode) || l.st_size != r.st_size)
    return ZPF_ARCHIVE_RETAINED_DIFFERS;
  // A read interrupted by a signal is read again.
  auto readSome = [](int fd, char *to, size_t size) {
    ssize_t n;
    do
      n = ::read(fd, to, size);
    while (n < 0 && errno == EINTR);
    return n;
  };
  zpf::IoBuffer x, y;
  for (;;) {
    check(state.poll());
    auto n = readSome(left.fd, x.data(), x.size());
    if (n < 0)
      return zpf::read_result();
    ssize_t pos = 0;
    while (pos < n) {
      auto m = readSome(right.fd, y.data() + pos, size_t(n - pos));
      if (m < 0)
        return zpf::read_result();
      if (m == 0)
        return ZPF_ARCHIVE_RETAINED_DIFFERS;
      pos += m;
    }
    if (n && memcmp(x.data(), y.data(), size_t(n)))
      return ZPF_ARCHIVE_RETAINED_DIFFERS;
    if (!n) {
      char extra;
      const auto more = readSome(right.fd, &extra, 1);
      return more < 0 ? zpf::read_result() : more == 0 ? ZPFM_OK : ZPF_ARCHIVE_RETAINED_DIFFERS;
    }
  }
}
} // namespace zpf_parts
namespace {
// A filesystem call that failed while copying or moving names its path, as
// upstream names the item with the system's reason.
int64_t filesystemFailure(const fs::filesystem_error &e, const ZpfmUpdateCallbacks *update) {
  const auto reason = zpf::write_result(e.code());
  if (update && update->event && !e.path1().empty())
    update->event(update->read.user, ZPFM_UPDATE_ERROR, e.path1().c_str(), reason);
  return reason;
}
} // namespace
namespace zpf_parts {
// Deletes a move's sources once everything was copied. Every object is checked
// first: one that changed since it was copied is named (ZPFM_ERR_CHANGED) and
// nothing is deleted. A source that cannot be removed is named as upstream
// names it ("Cannot remove folder : <path>" for a folder), and that stops.
void deleteSnapshot(const std::vector<SourceEntry> &entries, State &state) {
  // Validate every object before deleting any. lstat/read_symlink never inspect
  // link referents (which can be missing or cyclic). Preserve replaced objects.
  const auto changed = [&](const fs::path &path) {
    state.event(ZPFM_UPDATE_ERROR, path.string(), ZPFM_ERR_CHANGED);
    return ZPFM_ERR_CHANGED;
  };
  for (const auto &e : entries) {
    // What is reached through a followed link is not a source: it stays.
    if (e.throughLink)
      continue;
    struct stat st{};
    const auto &old = e.info;
    if (!examined(zpf::os::lstat(e.path.c_str(), &st)) || st.st_dev != old.st_dev ||
        st.st_ino != old.st_ino || (st.st_mode & S_IFMT) != (old.st_mode & S_IFMT))
      throw changed(e.path);
    if (!S_ISDIR(st.st_mode) &&
        (st.st_size != old.st_size || zpf::stat_mtime(st).tv_sec != zpf::stat_mtime(old).tv_sec ||
         zpf::stat_mtime(st).tv_nsec != zpf::stat_mtime(old).tv_nsec ||
         zpf::stat_ctime(st).tv_sec != zpf::stat_ctime(old).tv_sec ||
         zpf::stat_ctime(st).tv_nsec != zpf::stat_ctime(old).tv_nsec))
      throw changed(e.path);
    if (S_ISLNK(st.st_mode)) {
      std::error_code target;
      const auto link = zpf::os::read_symlink_bytes(e.path, target);
      zpf::os::ends_on_out_of_memory(target);
      if (target || link != e.link)
        throw changed(e.path);
    }
    // A followed link is removed itself, never what it leads to; that must
    // still be what was copied.
    if (e.followed && (!examined(zpf::os::stat(e.path.c_str(), &st)) || !sameStat(st, e.target)))
      throw changed(e.path);
  }
  // Empty-directory removal preserves children created concurrently with copying.
  for (const auto &e : entries) {
    if (e.throughLink)
      continue;
    std::error_code removed;
    if (zpf::os::remove(e.path, removed))
      continue;
    if (!removed)
      throw changed(e.path); // gone since it was checked
    if (!S_ISDIR(e.info.st_mode))
      throw state.unwritable(e.path.string(), removed.value());
    const auto reason = zpf::write_result(removed.value());
    state.event(ZPFM_UPDATE_MESSAGE,
                zpf::user_text()(ZPF_TEXT("Cannot remove folder")) + " : " + e.path.string(), reason);
    throw reason;
  }
}
// Refuses unsupported inputs before anything is written: a link where links
// cannot be stored. What cannot be listed or examined below a selected input,
// and a named pipe, device or socket anywhere, is left to the operation, which
// leaves it out and names it, as upstream's pre-scan ignores it.
// With followFrom (the folder the inputs are named from) links are followed
// as the scan follows them: what one leads to is checked, and one that leads
// nowhere, or back into a folder it is reached through, is left to the scan.
void validateTree(const fs::path &p, State *state, bool links, bool listed, const fs::path *followFrom) {
  if (state)
    check(state->poll());
  std::error_code error;
  auto s = listed ? zpf::os::symlink_status(p, error) : zpf::os::symlink_status(p);
  zpf::os::ends_on_out_of_memory(error);
  if (error)
    return;
  bool followed = false;
  if (followFrom && zpf::os::is_symlink(s)) {
    struct stat target{};
    if (zpf::os::stat(p.c_str(), &target))
      return;
    if (S_ISDIR(target.st_mode) &&
        zpf::leads_back(followFrom->string(), p.string(), target.st_dev, target.st_ino))
      return;
    s = zpf::os::status(p, error);
    zpf::os::ends_on_out_of_memory(error);
    if (error)
      return;
    followed = true;
  }
  if (zpf::os::is_symlink(s) && !links)
    throw ZPFM_ERR_NOT_SUPPORTED;
  if (zpf::os::is_directory(s)) {
    std::vector<std::string> children;
    zpf::list_names(p.c_str(), children, followed);
    for (const auto &child : children)
      validateTree(p / child, state, links, true, followFrom);
  }
}
// The result once the operation has finished: a move that left anything out,
// or could not record all of its sources, deletes none of them.
int64_t completed(bool omitted, bool move) {
  if (!omitted)
    return ZPFM_OK;
  return move ? ZPFM_COMPLETED_SOURCES_RETAINED : ZPFM_COMPLETED_WITH_OMISSIONS;
}
// A selected item's name below the panel's folder (in Flat View, its path
// from there): relative, without empty, "." or ".." parts, and not reached
// through a link when it is checked: one that is is listed, named, with the
// link's reason (as permanent Delete names it), and nothing is done. A
// selected item exists, so its name may hold a '\\', as the system allows.
void checkItemName(const char *source, const std::string &name, const ZpfmUpdateCallbacks *update) {
  if (name.empty())
    throw ZPFM_ERR_INVALID_ARG;
  fs::path p(name);
  // libc++ preserves repeated separators in generic_string(); validate their
  // spelling directly so both native standard libraries reject empty parts.
  if (p.is_absolute() || name.find("//") != std::string::npos || name.back() == '/' ||
      p.generic_string() != name)
    throw ZPFM_ERR_INVALID_ARG;
  for (const auto &part : p)
    if (part.empty() || part == "." || part == "..")
      throw ZPFM_ERR_INVALID_ARG;
  if (systemFolder(source)) {
    fs::path parent(source);
    for (const auto &part : p.parent_path()) {
      parent /= part;
      if (zpf::os::is_symlink(zpf::os::symlink_status(parent))) {
        if (update && update->event)
          update->event(update->read.user, ZPFM_UPDATE_ERROR, (fs::path(source) / name).c_str(),
                        ZPFM_ERR_FOLDER_LINK);
        throw ZPFM_ERR_FOLDER_LINK;
      }
    }
  }
}
// Validate snapshot-relative identities once, then prune only complete path
// components. Filesystem ancestors must not redirect operations through links.
std::vector<std::string> flatNames(const char *source, const char *const *items, int64_t count,
                                   const ZpfmUpdateCallbacks *update) {
  if (!source || !fs::path(source).is_absolute() || !items || count <= 0 || count > UINT32_MAX)
    throw ZPFM_ERR_INVALID_ARG;
  std::vector<std::string> names, retained;
  for (int64_t i = 0; i < count; ++i) {
    if (!items[i])
      throw ZPFM_ERR_INVALID_ARG;
    const std::string name = items[i];
    checkItemName(source, name, update);
    names.push_back(name);
  }
  // Overlaps go (an item of a folder also given, a name given twice); the
  // rest keep the order given, the panel's item order, in which upstream
  // takes a selection (Get_ItemIndices_Operated).
  const std::unordered_set<std::string> given(names.begin(), names.end());
  std::unordered_set<std::string> taken;
  for (const auto &name : names) {
    bool inside = false;
    for (auto slash = name.find('/'); !inside && slash != std::string::npos;
         slash = name.find('/', slash + 1))
      inside = given.count(name.substr(0, slash)) != 0;
    if (!inside && taken.insert(name).second)
      retained.push_back(name);
  }
  return retained;
}
} // namespace zpf_parts
extern "C" int64_t zpf_memory_abi_version(void) {
  return ZPF_MEMORY_ABI_VERSION;
}
extern "C" void zpf_memory_request_install(ZpfMemoryRequestFn fn, void *user) {
  memoryRequest = fn;
  memoryUser = fn ? user : nullptr;
}
extern "C" void zpf_archive_progress_install(ZpfArchiveProgressFn fn, void *user) {
  installedObserver = fn;
  installedObserverUser = fn ? user : nullptr;
}
namespace zpf_parts {
// An archive folder whose path holds a name changed for display (a
// [LONG_PATH] placeholder): upstream refuses a copy out of it
// (CAgentFolder::Extract, E_NOTIMPL), and so does this, before any path work.
bool changedPath(ZpfmFolder *folder) {
  CMyComPtr<IArchiveFolderInternal> internal;
  if (folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal) != S_OK || !internal)
    return false;
  CAgentFolder *agent = nullptr;
  if (internal->GetAgentFolder(&agent) != S_OK || !agent || !agent->_proxy)
    return false;
  UStringVector parts;
  bool changed = false;
  agent->_proxy->GetDirPathParts_isChanged(agent->_proxyDirIndex, parts, changed);
  return changed;
}
void validateArchiveNames(ZpfmFolder *folder, const std::vector<UInt32> &indices) {
  CMyComPtr<IArchiveFolderInternal> internal;
  check(folder->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
  if (!internal)
    throw ZPFM_ERR_NOT_SUPPORTED;
  CAgentFolder *agent = nullptr;
  check(internal->GetAgentFolder(&agent));
  if (!agent || !agent->_agentSpec)
    throw ZPFM_ERR_NOT_SUPPORTED;
  auto *archive = agent->_agentSpec->GetArchive();
  CUIntVector real;
  agent->GetRealIndices(indices.data(), indices.size(), false, true, real);
  bool root = false;
  for (unsigned i = 0; i < real.Size(); ++i) {
    NWindows::NCOM::CPropVariant p;
    check(archive->GetProperty(real[i], kpidPath, &p));
    if (p.vt != VT_BSTR)
      continue; // unnamed single-stream formats use the Agent's name
    // A name of nothing but slashes, tested in place.
    const wchar_t *raw = p.bstrVal;
    while (raw && *raw == L'/')
      ++raw;
    if (raw && *raw)
      continue;
    NWindows::NCOM::CPropVariant dir;
    check(archive->GetProperty(real[i], kpidIsDir, &dir));
    if (dir.vt != VT_BOOL || !dir.boolVal || root)
      throw ZPFM_ERR_NOT_SUPPORTED;
    root = true; // explicit archive-root directory metadata, not an output filename
  }
}
// A raw archive path upstream's extraction writes changed (Correct_FsPath):
// one with an empty, "." or ".." part, which it drops.
bool droppedPart(const std::string &path) {
  size_t start = 0;
  for (;;) {
    const auto end = path.find('/', start);
    const auto part = path.substr(start, end == std::string::npos ? end : end - start);
    if (part.empty() || part == "." || part == "..")
      return true;
    if (end == std::string::npos)
      return false;
    start = end + 1;
  }
}
} // namespace zpf_parts
// Sum of the declared unpacked sizes; unknown sizes count as zero.
static uint64_t declaredSize(CAgentFolder *agent, const CUIntVector &real) {
  auto *archive = agent->_agentSpec->GetArchive();
  uint64_t total = 0;
  for (unsigned i = 0; i < real.Size(); ++i) {
    NWindows::NCOM::CPropVariant p;
    if (archive->GetProperty(real[i], kpidSize, &p) != S_OK)
      continue;
    UInt64 size = 0;
    if (p.vt == VT_UI8)
      size = p.uhVal.QuadPart;
    else if (p.vt == VT_UI4)
      size = p.ulVal;
    else
      continue;
    total = total > UINT64_MAX - size ? UINT64_MAX : total + size;
  }
  return total;
}
namespace {
// Whether two folders are on one filesystem, where a move renames.
bool sameFilesystem(const fs::path &a, const fs::path &b) {
  struct stat first{}, second{};
  return !zpf::os::stat(a.c_str(), &first) && !zpf::os::stat(b.c_str(), &second) &&
         first.st_dev == second.st_dev;
}
// An item a rename cannot take to its place, which is on another filesystem
// after all (one mounted inside a folder moved, or a mount point itself):
// copied, then deleted once all of it was copied.
bool copyAcross(const fs::path &from, const fs::path &to, State &state, bool replace) {
  std::vector<SourceEntry> original;
  std::vector<std::string> mounts;
  const bool recorded = snapshot(from, original, true, false, nullptr, false, &mounts);
  reportMounts(state, mounts);
  const auto left = state.skipped.size() + state.failures.size();
  state.renaming = false;
  copyTree(from, to, state, replace, zpf::Quarantine{}, true);
  state.renaming = true;
  if (const auto flushed = flushDestination(state, to.parent_path()))
    throw flushed;
  if (!recorded)
    state.skipped.push_back(from.string());
  if (state.skipped.size() + state.failures.size() != left)
    return false;
  check(state.poll());
  deleteSnapshot(original, state);
  return true;
}
// A move on one filesystem, as upstream moves (CopyFolder and CopyFile_Ask,
// FSFolderCopy.cpp): the item is renamed, with all it is and holds. A folder
// already there takes what the moved one holds, one item at a time, and a
// file already there is asked about (askedCollision). False when anything of
// the item stays where it was: that is listed, but a file the user chose to
// skip.
bool renameItem(const fs::path &from, const fs::path &to, State &state, bool replace) {
  check(state.poll());
  struct stat info{};
  if (zpf::os::lstat(from.c_str(), &info)) {
    check(state.skip(from.string(), errno));
    return false;
  }
  check(state.at(from.native(), S_ISDIR(info.st_mode), ZPFM_STEP_PATH));
  if (!zpf::rename_exclusive(AT_FDCWD, from.c_str(), AT_FDCWD, to.c_str()))
    return true;
  const int error = errno;
  if (error == EXDEV || error == EBUSY)
    return copyAcross(from, to, state, replace);
  if (error != EEXIST && error != ENOTEMPTY)
    throw S_ISDIR(info.st_mode) ? state.uncreatable(to.string(), error)
                                : state.unwritable(to.string(), error);
  struct stat there{};
  if (zpf::os::lstat(to.c_str(), &there))
    throw state.unwritable(to.string(), errno);
  if (S_ISDIR(info.st_mode)) {
    if (!S_ISDIR(there.st_mode) || (!transferAsk && !replace))
      throw state.uncreatable(to.string(), EEXIST);
    std::vector<std::string> children;
    if (const int unlisted = zpf::list_names(from.c_str(), children)) {
      check(state.skip(from.string(), unlisted));
      return false;
    }
    bool whole = true;
    for (const auto &child : children)
      whole = renameItem(from / child, to / child, state, replace) && whole;
    if (whole && zpf::os::rmdir(from.c_str())) {
      const auto reason = zpf::write_result(errno);
      state.event(ZPFM_UPDATE_MESSAGE,
                  zpf::user_text()(ZPF_TEXT("Cannot remove folder")) + " : " + from.string(), reason);
      throw reason;
    }
    return whole;
  }
  if (!replace) {
    if (!transferAsk)
      throw state.unwritable(to.string(), EEXIST);
    askedCollision(from, to, state, zpf::Quarantine{}, true, nullptr);
    // Skipped, or a folder is in the way: it is still where it was.
    return zpf::os::lstat(from.c_str(), &info) != 0;
  }
  if (S_ISDIR(there.st_mode))
    throw state.unwritable(to.string(), EISDIR);
  // Two names of one file: the rename would leave both.
  const bool one = there.st_dev == info.st_dev && there.st_ino == info.st_ino;
  if (one ? zpf::os::unlink(from.c_str()) : zpf::os::rename(from.c_str(), to.c_str()))
    throw state.unwritable(to.string(), errno);
  return true;
}
// One filesystem item to a new name: in its own folder (COPY_TO_SAME), or
// anywhere, as upstream copies or moves one item to the path typed for it.
int64_t transferToName(State &state, const char *source, const char *destination, const char *const *items,
                       int64_t count, int64_t flags, bool move, bool replace) {
  const bool same = flags & ZPFM_TRANSFER_COPY_TO_SAME;
  if ((same && (move || (flags & ZPFM_TRANSFER_TO_NAME))) || count != 1 || !items[0])
    return ZPFM_ERR_INVALID_ARG;
  fs::path src(source), dst(destination);
  std::string name = items[0];
  if (name.empty() || name == "." || name == ".." || name.find('/') != std::string::npos ||
      !src.is_absolute() || !dst.is_absolute() || dst.filename().empty() || dst.filename() == "." ||
      dst.filename() == "..")
    return ZPFM_ERR_INVALID_ARG;
  if (!zpf::os::is_directory(src))
    return ZPFM_ERR_NOT_FOUND;
  if (same && (zpf::os::canonical(src) != zpf::os::canonical(dst.parent_path()) || dst.filename() == name))
    return ZPFM_ERR_INVALID_ARG;
  if (!same) {
    // The new name's folder exists; never onto the item or inside it.
    if (!zpf::os::is_directory(dst.parent_path()))
      return ZPFM_ERR_NOT_FOUND;
    const auto from = zpf::os::weakly_canonical(src / name), to = zpf::os::weakly_canonical(dst);
    if (within(to, from))
      return ZPFM_ERR_INVALID_ARG;
  }
  if (zpf::os::exists(zpf::os::symlink_status(dst)) && !replace && !transferAsk)
    return ZPFM_ERR_EXISTS;
  // An item that has gone since it was chosen is listed with its reason.
  if (!zpf::os::exists(zpf::os::symlink_status(src / name))) {
    state.event(ZPFM_UPDATE_ERROR, (src / name).string(), ZPFM_ERR_NOT_FOUND);
    return ZPFM_ERR_NOT_FOUND;
  }
  ReplaceStage replacing(zpf::os::canonical(dst.parent_path()));
  state.replacing = &replacing;
  if (move && sameFilesystem(src, dst.parent_path())) {
    state.renaming = true;
    renameItem(src / name, dst, state, replace);
    replacing.finish(state);
    if (!state.failures.empty())
      return zpf::went_on(state.failures.front().result);
    return completed(!state.skipped.empty(), move);
  }
  std::vector<SourceEntry> original;
  std::vector<std::string> mounts;
  const bool recorded = !move || snapshot(src / name, original, true, false, nullptr, false, &mounts);
  reportMounts(state, mounts);
  copyTree(src / name, dst, state, replace, zpf::Quarantine{}, true);
  if (const auto flushed = flushDestination(state, dst.parent_path()))
    return flushed;
  replacing.finish(state);
  if (!state.failures.empty())
    return zpf::went_on(state.failures.front().result);
  const bool omitted = !state.skipped.empty() || !recorded;
  if (!move || omitted)
    return completed(omitted, move);
  check(state.poll());
  deleteSnapshot(original, state);
  return ZPFM_OK;
}

// A copy or move of a panel's items into a folder on disk (zpf_parts::transfer)
// in its phases: the items chosen and checked, archive data staged, then
// published. The arguments come first, in transfer's order.
struct DiskTransfer {
  const char *source, *destination;
  const char *const *items;
  int64_t count, flags;
  const ZpfmReadCallbacks *callbacks;
  const ZpfmUpdateCallbacks *update;
  bool relative;
  const ZpfOperationIdentity *retained;
  StagedSelection *staged;
  bool *wentOn;
  bool move, replace;
  State &state;
  ZpfmReadCallbacks openCallbacks{sizeof(ZpfmReadCallbacks), &state, openProgress,
                                  callbacks && callbacks->password ? openPassword : nullptr};
  Context ctx{};
  ZpfmFolder *src = nullptr, *dst = nullptr;
  std::vector<UInt32> indices{};
  std::vector<std::string> names{};
  std::vector<UString> unames{};
  CMyComPtr<IFolderOperations> sop{};
  fs::path sourcePhysical{}, targetPhysical{};
  std::vector<SourceEntry> original{};
  bool recorded = true; // every source is in original
  // A move deletes a link itself, never what it leads to.
  std::vector<std::string> mounts{};
  // Archive data is staged once, in the destination folder's filesystem.
  fs::path input{}, stagePath{};
  struct Directory {
    int fd = -1;
    ~Directory() {
      if (fd >= 0)
        ::close(fd);
    }
  } targetRoot{};
  std::unique_ptr<zpf::DestinationStage> destinationStage{};
  uint64_t available = UINT64_MAX;
  // Why staging stopped early (cancel, disk full, a read or write error).
  // What was staged by then is still published, as upstream keeps it, but
  // a partial file (dropPartial) and, when that cannot be found, the rest
  // (withheld).
  int64_t stopped = ZPFM_OK;
  bool withheld = false;
  fs::path inside{}; // the selection's folder inside the archive

  int64_t run();
  int64_t openFolders();
  int64_t chooseItems();
  int64_t checkCollisions();
  void relocate(const fs::path &folder, size_t depth = 0);
  // What relocate's walk keeps for the transfer (Walk).
  Walk relocating{};
  int64_t publish();
};

// A copy out of an archive (DiskTransfer, its data staged): the selection
// extracted into the private stage, and an item whose path an earlier one
// takes extracted again in a pass of its own.
struct ArchiveStaging {
  DiskTransfer &t;
  State &state;
  CMyComPtr2_Create<IFolderOperationsExtractCallback, Extract> cb{};
  CMyComPtr<IArchiveFolder> archive{};
  CMyComPtr<IArchiveFolderInternal> internal{};
  CAgentFolder *agent = nullptr;
  UStringVector parts{};
  UStringVector folderParts{};
  CUIntVector real{};
  // The selection's real indices, sorted and once each, and which of them the
  // flat listing has given: two lists, whatever the selection's size.
  std::vector<UInt32> wanted{};
  std::vector<bool> found{};
  bool below = false;
  CMyComPtr<IFolderFolder> flatFolder{};
  CMyComPtr<IFolderSetFlatMode> flat{};
  CMyComPtr<IArchiveFolderInternal> flatInternal{};
  CAgentFolder *flatAgent = nullptr;
  std::vector<UInt32> flatIndices{};
  // Messages name the place each item is published to.
  fs::path shownRoot{};
  IInArchive *stored = nullptr;

  int64_t run();
  int64_t prepare();
  bool writtenBelow(UInt32 real, UStringVector &path);
  bool dropPartial(const std::vector<UInt32> &selection, const std::string &path, const fs::path &into,
                   int64_t reason);
  int64_t stageItems(const std::vector<UInt32> &selection, const fs::path &into);
  std::vector<std::string> takeTwins();
  static void staging(const fs::path &folder, std::vector<std::string> &list,
                      const std::vector<std::string> &deferred);
  int64_t stagePasses(const std::vector<std::string> &twins);
};

int64_t ArchiveStaging::run() {
  if (const int64_t r = prepare())
    return r;
  t.stopped = stageItems(flatIndices, t.stagePath);
  t.input = below ? t.stagePath : t.stagePath / t.inside;
  auto twins = takeTwins();
  staging(t.input, t.names, twins);
  if (t.stopped)
    twins.clear(); // like everything after the stop, not extracted
  if (!twins.empty() && t.staged) {
    if (const int64_t r = stagePasses(twins))
      return r;
  } else if (!twins.empty()) {
    // No pass of its own here (Add's check): the twin is reported and left
    // out.
    for (const auto &twin : twins) {
      state.skipped.push_back(twin);
      check(state.event(ZPFM_UPDATE_INPUT_SKIPPED, twin, ZPFM_ERR_EXISTS));
    }
  }
  return ZPFM_OK;
}

// The selection's folder and items found in the archive's flat listing, and
// what is staged checked to fit.
int64_t ArchiveStaging::prepare() {
  cb->state = &state;
  cb->archive = t.retained ? levelPath(*t.retained) : std::string(t.source);
  check(t.src->Folder.QueryInterface(IID_IArchiveFolder, &archive));
  check(t.src->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
  if (!archive || !internal)
    return ZPFM_ERR_NOT_SUPPORTED;
  check(internal->GetAgentFolder(&agent));
  if (!agent)
    return ZPFM_ERR_NOT_SUPPORTED;
  bool alt = false;
  agent->GetPathParts(parts, alt);
  if (alt)
    return ZPFM_ERR_NOT_SUPPORTED;
  folderParts = parts;
  // The folder upstream's extraction writes the selection in: its parts
  // as upstream makes them safe (Correct_FsPath), which keeps ':' and
  // '\\' as name bytes off Windows and drops empty, "." and ".." parts.
  Correct_FsPath(false, false, parts, true);
  for (unsigned i = 0; i < parts.Size(); ++i)
    t.inside /= writtenText(parts[i]);
  agent->GetRealIndices(t.indices.data(), t.indices.size(), false, true, real);
  wanted.clear();
  wanted.reserve(real.Size());
  for (unsigned i = 0; i < real.Size(); ++i)
    wanted.push_back(real[i]);
  std::sort(wanted.begin(), wanted.end());
  wanted.erase(std::unique(wanted.begin(), wanted.end()), wanted.end());
  found.assign(wanted.size(), false);
  size_t missing = wanted.size();
  // Stage full stored paths so archive-root hard-link targets are resolved
  // in that same namespace, even when selecting from an inner folder. A
  // selection whose stored paths would not fit a path here (PATH_MAX) is
  // staged below its own folder instead, as 7zFM copies it (current
  // paths): no stage path then holds the folders above it, and only links
  // inside the folder resolve. Either way the items are listed flat, so a
  // later pass can stage any one of them again.
  {
    auto *stored = agent->_agentSpec->GetArchive();
    // A later pass stages beside the first, under a name a few characters
    // longer: the margin keeps its paths within the limit too.
    const size_t used = t.stagePath.native().size() + 64;
    const size_t room = used < PATH_MAX ? PATH_MAX - used : 0;
    // A tree-listed item is measured by its folder's path and its name
    // (UTF-16 units, never more than its bytes): its handler may list a
    // long path reduced to a short placeholder.
    const auto *tree = agent->_agentSpec->_proxy2;
    for (unsigned i = 0; i < real.Size() && !below; ++i) {
      if (tree && real[i] < tree->NumFiles) {
        const auto &file = tree->Files[real[i]];
        const int dir = treeContainer(*tree, file);
        below = dir < 0 || (unsigned)dir >= tree->Dirs.Size() ||
                (size_t)tree->Dirs[(unsigned)dir].PrefixLen + file.NameLen >= room;
        if (below)
          break;
      }
      NWindows::NCOM::CPropVariant path;
      check(stored->GetProperty(real[i], kpidPath, &path));
      below = path.vt == VT_BSTR && zpf::utf8_size(path.bstrVal) >= room;
    }
  }
  if (below)
    check(agent->BindToFolder_Internal(agent->_proxyDirIndex, &flatFolder));
  else
    check(agent->_agent->BindToRootFolder(&flatFolder));
  check(flatFolder.QueryInterface(IID_IFolderSetFlatMode, &flat));
  if (!flat)
    return ZPFM_ERR_NOT_SUPPORTED;
  check(flat->SetFlatMode(1));
  check(flatFolder->LoadItems());
  check(flatFolder.QueryInterface(IID_IArchiveFolderInternal, &flatInternal));
  check(flatInternal->GetAgentFolder(&flatAgent));
  UInt32 flatCount = 0;
  check(flatFolder->GetNumberOfItems(&flatCount));
  for (UInt32 i = 0; i < flatCount; ++i) {
    const int raw = flatAgent->GetRealIndex(i);
    if (raw < 0)
      continue;
    const auto at = std::lower_bound(wanted.begin(), wanted.end(), static_cast<UInt32>(raw));
    if (at == wanted.end() || *at != static_cast<UInt32>(raw) || found[size_t(at - wanted.begin())])
      continue;
    found[size_t(at - wanted.begin())] = true;
    --missing;
    flatIndices.push_back(i);
  }
  if (missing)
    return ZPFM_ERR_NOT_SUPPORTED;
  // Refuse before writing anything when the selection cannot fit.
  if (declaredSize(agent, real) > t.available)
    return ZPF_EXTRACT_ERR_NO_SPACE;
  archive.Release();
  check(flatFolder.QueryInterface(IID_IArchiveFolder, &archive));
  shownRoot = t.staged && !t.staged->shown.empty() ? fs::path(t.staged->shown) : t.stagePath.parent_path();
  stored = agent->_agentSpec->GetArchive();
  return ZPFM_OK;
}

// The parts of the path upstream writes item real at below the
// selection's folder, made safe (Correct_FsPath): a tree-listed item's
// from its folders' names and its own, as upstream takes them (its
// handler's stored path may hold a placeholder for a long path, or
// write a name otherwise, as NTFS's gives a '\\' as '_'); any other's
// from its stored path less the folder's. False when it is not below
// the folder.
bool ArchiveStaging::writtenBelow(UInt32 real, UStringVector &path) {
  return writtenParts(agent, &folderParts, real, false, path);
}
} // namespace
namespace zpf_parts {
bool writtenParts(CAgentFolder *agent, const UStringVector *folder, UInt32 real, bool directory,
                  UStringVector &path) {
  auto *stored = agent->_agentSpec->GetArchive();
  const auto *tree = agent->_agentSpec->_proxy2;
  path.Clear();
  if (tree && real < tree->NumFiles) {
    const auto &file = tree->Files[real];
    const int dir = treeContainer(*tree, file);
    if (dir < 0 || (unsigned)dir >= tree->Dirs.Size())
      return false;
    UString prefix;
    tree->GetDirPath_as_Prefix_from_Base((unsigned)dir, prefix,
                                         folder ? agent->_proxyDirIndex : (unsigned)k_Proxy2_RootDirIndex,
                                         unsigned(zpf::kArchiveTextMax));
    // The item's own name is one part, whatever it holds.
    UString name;
    name.SetFrom(file.Name, file.NameLen);
    SplitPathToParts(prefix, path);
    path.Add(name);
  } else {
    NWindows::NCOM::CPropVariant p;
    check(stored->GetProperty(real, kpidPath, &p));
    if (p.vt != VT_BSTR)
      return false;
    SplitPathToParts(UString(p.bstrVal), path);
    if (folder) {
      bool led = path.Size() > folder->Size();
      for (unsigned i = 0; led && i < folder->Size(); ++i)
        led = CompareFileNames(path[i], (*folder)[i]) == 0;
      if (!led)
        return false;
      path.DeleteFrontal(folder->Size());
    }
  }
  Correct_FsPath(false, false, path, directory);
  return true;
}
} // namespace zpf_parts
namespace {

// The file a failed write left partial: the item of the pass's
// selection with the stored path upstream named it by (PrepareOperation;
// two items of one name are written at one path), named where it would
// have been published, and unlinked from the stage at the path upstream
// wrote it (writtenBelow, under the folder's own parts in the full mode),
// walked without following a link. False when the items of that path
// are written at more than one, or no file is there: the caller then
// publishes nothing.
bool ArchiveStaging::dropPartial(const std::vector<UInt32> &selection, const std::string &path,
                                 const fs::path &into, int64_t reason) {
  UStringVector parts, chosen;
  std::set<std::string> paths;
  for (const auto index : selection) {
    const auto real = (UInt32)flatAgent->GetRealIndex(index);
    NWindows::NCOM::CPropVariant given;
    check(stored->GetProperty(real, kpidPath, &given));
    if (given.vt == VT_BSTR && zpf::utf8_name(given.bstrVal) == path && writtenBelow(real, parts)) {
      paths.insert(writtenText(MakePathFromParts(parts)));
      chosen = parts;
    }
  }
  const bool named = paths.size() == 1 && !chosen.IsEmpty();
  // Already stopping: a cancel asked here changes nothing.
  state.event(ZPFM_UPDATE_ERROR,
              named ? (shownRoot / *paths.begin()).string()
                    : cb->prefix + zpf::archiveSurrogatesAs(path, false),
              reason);
  if (!named)
    return false;
  std::vector<std::string> staged;
  if (!below)
    for (const auto &part : t.inside)
      staged.push_back(part.string());
  for (unsigned i = 0; i < chosen.Size(); ++i) {
    if (chosen[i].IsEmpty() || chosen[i] == L"." || chosen[i] == L".." ||
        chosen[i].Find(WCHAR_PATH_SEPARATOR) >= 0)
      return false;
    staged.push_back(writtenText(chosen[i]));
  }
  const int top = zpf::os::open(into.c_str(), O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC);
  if (top < 0)
    return false;
  zpf::FolderChain chain(top);
  bool found = true;
  for (size_t i = 0; found && i + 1 < staged.size(); ++i)
    found = chain.enter(staged[i].c_str()) == 0;
  const std::string &leaf = staged.back();
  struct stat info{};
  found = found && zpf::os::fstatat(chain.fd(), leaf.c_str(), &info, AT_SYMLINK_NOFOLLOW) == 0 &&
          S_ISREG(info.st_mode) && zpf::os::unlinkat(chain.fd(), leaf.c_str(), 0) == 0;
  ::close(top);
  return found;
}

int64_t ArchiveStaging::stageItems(const std::vector<UInt32> &selection, const fs::path &into) {
  cb->stagePrefix = (below || t.inside.empty() ? into : into / t.inside).string() + "/";
  cb->shownPrefix = (shownRoot / "").string();
  watchVolumes(t.src);
  const auto extracted =
      archive->Extract(selection.data(), selection.size(), 0, 0,
                       below ? NExtract::NPathMode::kCurPaths : NExtract::NPathMode::kFullPaths,
                       NExtract::NOverwriteMode::kAsk, wide(into.string() + "/"), 0, cb.ClsPtr());
  state.rethrow();
  if (state.integrity != ZPFM_OK)
    return state.integrity;
  const HRESULT h = extracted != S_OK ? extracted : state.error;
  if (h == S_OK)
    return ZPFM_OK;
  int64_t reason = ZPF_EXTRACT_ERR_NO_SPACE;
  if (h != HRESULT_FROM_WIN32(ENOSPC) && h != HRESULT_FROM_WIN32(EDQUOT)) {
    if (const auto failed = volumeFailure(state, t.src, h))
      return failed;
    reason = zpf_map_hresult(h);
  }
  // A write that failed for want of space, a file too large for its
  // filesystem or one that takes no writes (EROFS) left the file it was
  // writing partial: it is named with the reason and taken out of the
  // private stage, so it replaces nothing and nothing partial is
  // published (an archive is never updated after a stop). An I/O error
  // may be the archive's read: that item is kept, as upstream keeps it.
  const bool written = reason == ZPF_EXTRACT_ERR_NO_SPACE || reason == ZPFM_ERR_NO_SPACE ||
                       reason == ZPFM_ERR_TOO_LARGE || reason == ZPFM_ERR_WRITE;
  if (written && !cb->writing.empty() && !dropPartial(selection, cb->writing, into, reason))
    t.withheld = true;
  return reason;
}

// The twins the last pass met, by the path upstream writes each at
// below the selection's folder: its path in that pass's stage less the
// stage's prefix.
std::vector<std::string> ArchiveStaging::takeTwins() {
  std::vector<std::string> relative;
  for (const auto &twin : cb->twins) {
    if (twin.size() <= cb->stagePrefix.size() || twin.compare(0, cb->stagePrefix.size(), cb->stagePrefix))
      throw ZPFM_ERR_INTERNAL;
    relative.push_back(twin.substr(cb->stagePrefix.size()));
  }
  cb->twins.clear();
  return relative;
}

// A staged pass publishes the names it holds: never a twin it left for a
// later pass (unless the stage holds that very name, as when the twin
// is the second member of one name), and a folder the filesystem merged
// from names differing in case only once. Files sharing an inode are
// hard links and stay apart.
void ArchiveStaging::staging(const fs::path &folder, std::vector<std::string> &list,
                             const std::vector<std::string> &deferred) {
  const std::set<std::string> later(deferred.begin(), deferred.end());
  // Each folder is listed once, however many twins it holds.
  std::map<fs::path, std::vector<std::string>> listed;
  const auto heldExactly = [&](const std::string &name) {
    const fs::path path = folder / name;
    const auto parent = path.parent_path();
    auto found = listed.find(parent);
    if (found == listed.end()) {
      found = listed.emplace(parent, std::vector<std::string>{}).first;
      zpf::list_names(parent.c_str(), found->second, true);
    }
    return std::binary_search(found->second.begin(), found->second.end(), path.filename().string());
  };
  std::set<std::pair<dev_t, ino_t>> seen;
  list.erase(std::remove_if(list.begin(), list.end(),
                            [&](const std::string &name) {
                              if (later.count(name) && !heldExactly(name))
                                return true;
                              struct stat st{};
                              // Out of memory (ENOMEM, a converted name's
                              // included) ends the operation: it is never
                              // taken for an item that is not a folder.
                              if (zpf::os::lstat((folder / name).c_str(), &st)) {
                                if (errno == ENOMEM)
                                  throw std::bad_alloc();
                                return false;
                              }
                              if (!S_ISDIR(st.st_mode))
                                return false;
                              return !seen.insert({st.st_dev, st.st_ino}).second;
                            }),
             list.end());
}

// The passes after the first, for a caller that publishes them
// (StagedSelection::twins).
int64_t ArchiveStaging::stagePasses(const std::vector<std::string> &twins) {
  if (!t.staged->nextStage)
    return ZPFM_ERR_INTERNAL;
  // Files by the path upstream writes them at below the selection's
  // folder (writtenBelow), in extraction (archive) order. A pass stages
  // the first of several items with one path; the later ones are its
  // twins and go to the next pass.
  std::map<std::string, std::vector<std::pair<UInt32, UInt32>>> byPath; // real, view index
  for (const auto index : flatIndices) {
    const auto real = (UInt32)flatAgent->GetRealIndex(index);
    NWindows::NCOM::CPropVariant directory;
    check(stored->GetProperty(real, kpidIsDir, &directory));
    if (directory.vt == VT_BOOL && directory.boolVal)
      continue; // folders merge; only files are skipped as twins
    UStringVector path;
    if (writtenBelow(real, path))
      byPath[writtenText(MakePathFromParts(path))].emplace_back(real, index);
  }
  for (auto &entry : byPath)
    std::sort(entry.second.begin(), entry.second.end());
  // The items of a path not yet staged are the last ones of its queue.
  // A pass stages one item, the first waiting in archive order, in a
  // folder of its own: a name held K times, or K names the destination
  // takes as one, cost K passes of one item each, never K² items.
  std::map<std::string, size_t> waiting;
  for (const auto &twin : twins)
    ++waiting[twin];
  std::set<std::tuple<UInt32, UInt32, std::string>> heads; // real, view index, path
  const auto head = [&](const std::string &path) {
    const auto found = byPath.find(path);
    const auto count = waiting[path];
    if (found == byPath.end() || found->second.size() < count)
      throw ZPFM_ERR_INTERNAL;
    const auto &item = found->second[found->second.size() - count];
    heads.emplace(item.first, item.second, path);
  };
  for (const auto &entry : waiting)
    head(entry.first);
  while (!heads.empty()) {
    const auto item = *heads.begin();
    const UInt32 view = std::get<1>(item);
    const std::string path = std::get<2>(item);
    heads.erase(heads.begin());
    if (--waiting[path])
      head(path);
    auto &next = t.staged->nextStage();
    const auto into = next.path / std::to_string(t.staged->twins.size() + 1);
    zpf::os::create_directory(into);
    t.stopped = stageItems({view}, into);
    StagedSelection::Pass pass{&next, below ? into : into / t.inside, {fs::path(path).begin()->string()}};
    // One item in an empty folder meets nothing.
    if (!takeTwins().empty())
      return ZPFM_ERR_INTERNAL;
    if (t.stopped)
      heads.clear();
    // As the first pass: a name not staged (a failed item, one after a
    // stop) is not published; one missing for no reason given is listed.
    const bool explained = t.stopped || !state.failures.empty();
    pass.names.erase(
        std::remove_if(pass.names.begin(), pass.names.end(),
                       [&](const std::string &name) {
                         std::error_code missing;
                         if (zpf::os::exists(zpf::os::symlink_status(pass.input / name, missing)))
                           return false;
                         if (missing == std::errc::not_enough_memory)
                           throw ZPFM_ERR_NO_MEM; // not a name left out: the copy ends
                         if (!explained)
                           state.itemFailure((t.inside / name).generic_string(), ZPFM_ERR_WRITE);
                         return true;
                       }),
        pass.names.end());
    t.staged->twins.push_back(std::move(pass));
  }
  return ZPFM_OK;
}

int64_t DiskTransfer::run() {
  if (const int64_t r = openFolders())
    return r;
  if (const int64_t r = chooseItems())
    return r;
  if (names.empty())
    return completed(true, move);
  if (src->Provider != ZPFM_PROVIDER_FS) {
    check(src->Folder.QueryInterface(IID_IFolderOperations, &sop));
    if (!sop)
      return ZPFM_ERR_NOT_SUPPORTED;
  }
  if (sop) {
    validateArchiveNames(src, indices);
    unames.clear();
    for (auto &name : names) {
      std::string raw;
      // A '/' inside a member's name is written '_', as upstream's extraction
      // writes it (archiveJoinedPath): the staged name, and what a collision
      // is decided on.
      if (!zpf::archiveJoinedPath(name, raw) || (!relative && name.find('/') != std::string::npos))
        return ZPFM_ERR_INVALID_ARG;
      name = raw;
      unames.push_back(wide(raw));
    }
  }
  if (const int64_t r = checkCollisions())
    return r;
  sourcePhysical = physicalContainer(src->Path.Ptr());
  targetPhysical = physicalContainer(dst->Path.Ptr());
  if (src->Provider == ZPFM_PROVIDER_FS)
    for (auto &name : names)
      if (!zpf::os::is_symlink(zpf::os::symlink_status(sourcePhysical / name)) &&
          within(targetPhysical, zpf::os::canonical(sourcePhysical / name)))
        return ontoItself(update, move, std::string(dst->Path.Ptr()));
  state.renaming = move && sameFilesystem(sourcePhysical, targetPhysical);
  if (move && !state.renaming)
    for (auto &name : names)
      recorded = snapshot(sourcePhysical / name, original, true, false, nullptr, false, &mounts) && recorded;
  reportMounts(state, mounts);
  input = src->Path.Ptr();
  if (sop) {
    if (staged) {
      stagePath = destination;
      available = staged->available;
    } else {
      const auto target = zpf::os::canonical(dst->Path.Ptr());
      targetRoot.fd = extractRoot(target, update);
      destinationStage = std::make_unique<zpf::DestinationStage>(targetRoot.fd, target, update);
      stagePath = destinationStage->path;
      available = destinationStage->available();
    }
  }
  if (sop) {
    ArchiveStaging stage{*this, state};
    if (const int64_t r = stage.run())
      return r;
  }
  // Upstream relocates archive-root/absolute link targets into its extraction
  // root. Make those references relative before the private stage is removed.
  if (sop)
    relocate(input);
  // A selected name upstream's extraction changes (Correct_FsPath) is not
  // in the stage: the empty archive-root branch publishes its children,
  // never '/' itself, and a name with a "." or ".." part is written without
  // it. The selection's roots then come from the stage, which holds exactly
  // the selected indices.
  if (sop && std::any_of(names.begin(), names.end(), droppedPart)) {
    if (const int error = zpf::list_names(input.c_str(), names, true))
      throw zpf::system_result(ZPFM_ERR_WRITE, error);
    unames.clear();
    for (const auto &name : names)
      unames.push_back(wide(name));
  }
  // An item that failed to stage was reported; one after a stop was never
  // reached. Neither is published. An item missing for no reported reason is
  // reported here: nothing is left out silently.
  if (sop) {
    const bool explained = stopped || !state.failures.empty();
    names.erase(std::remove_if(names.begin(), names.end(),
                               [&](const std::string &name) {
                                 std::error_code missing; // a name too long to create is missing too
                                 if (zpf::os::exists(zpf::os::symlink_status(input / name, missing)))
                                   return false;
                                 if (missing == std::errc::not_enough_memory)
                                   throw ZPFM_ERR_NO_MEM; // not a name left out: the copy ends
                                 if (!explained)
                                   state.itemFailure((inside / name).generic_string(), ZPFM_ERR_WRITE);
                                 return true;
                               }),
                names.end());
  }
  if (staged) {
    staged->stopped = stopped;
    staged->withheld = withheld;
    // Flat names below unselected folders publish through their top folders.
    staged->input = input;
    staged->names.clear();
    std::set<std::string> roots;
    for (const auto &name : names) {
      const auto root = relative ? fs::path(name).begin()->string() : name;
      if (roots.insert(root).second)
        staged->names.push_back(root);
    }
    // The caller publishes what was staged whatever the outcome.
    return stopped ? stopped : state.failures.empty() ? ZPFM_OK : zpf::went_on(state.failures.front().result);
  }
  return publish();
}

// The folders opened: into a folder on disk only, and a move only from one.
int64_t DiskTransfer::openFolders() {
  int64_t r = zpfm_open(nullptr, &ctx.p);
  if (r)
    return r;
  r = retained ? zpf_operation_identity_reopen(retained, ctx.p, &openCallbacks, &src)
               : zpfm_folder_open_with_callbacks(ctx.p, source, &openCallbacks, &src);
  if (r)
    return r;
  r = zpfm_folder_open_with_callbacks(ctx.p, destination, &openCallbacks, &dst);
  if (r)
    return r;
  // Into a folder on disk only, and a move only from one.
  if (src->Provider == ZPFM_PROVIDER_VOLUMES || dst->Provider != ZPFM_PROVIDER_FS ||
      (move && src->Provider != ZPFM_PROVIDER_FS))
    return ZPFM_ERR_NOT_SUPPORTED;
  if (src->Provider != ZPFM_PROVIDER_FS && changedPath(src))
    return ZPFM_ERR_LONG_PATH;
  const auto sourceLogical = logicalPath(src->Path.Ptr());
  const auto targetLogical = logicalPath(dst->Path.Ptr());
  if (sourceLogical == targetLogical)
    return ontoItself(update, move, {});
  // Relative (Flat View) names come only from a view's identity.
  if ((relative && !retained) || (retained && flags))
    return ZPFM_ERR_NOT_SUPPORTED;
  return ZPFM_OK;
}

// The selected items: each name once (an archive's name held twice is one
// choice, its rows together), an alternate stream left out.
int64_t DiskTransfer::chooseItems() {
  UInt32 num;
  check(src->Folder->GetNumberOfItems(&num));
  std::set<std::string> requested;
  const FolderNames sourceNames(src);
  for (int64_t i = 0; i < count; i++) {
    if (!items[i])
      return ZPFM_ERR_INVALID_ARG;
    const std::string name = items[i];
    // A filesystem item that has gone since it was chosen is left out and
    // reported, and the rest goes on, as upstream's copy does ("Cannot find
    // the file"): an INPUT_SKIPPED event with ZPFM_ERR_NOT_FOUND.
    auto gone = [&] {
      if (src->Provider != ZPFM_PROVIDER_FS || name.empty() || name == "." || name == ".." ||
          (!relative && name.find('/') != std::string::npos))
        return false;
      check(state.skip((fs::path(source) / name).string(), ENOENT));
      return true;
    };
    // Each item with the name: an archive can hold one name twice, and a
    // panel then lists (and selects) it twice. Its rows go together.
    if (requested.count(name) && sourceNames.duplicates.count(name))
      continue;
    const auto found = sourceNames.findAll(name, indices);
    if (found == ZPFM_ERR_NOT_FOUND && gone())
      continue;
    if (found != ZPFM_OK)
      return found;
    // A selected item's name may hold '\\', as the system and upstream on
    // POSIX allow.
    if (name.empty() || name == "." || name == ".." || (!relative && name.find('/') != std::string::npos) ||
        !requested.insert(name).second)
      return ZPFM_ERR_INVALID_ARG;
    names.push_back(name);
    unames.push_back(wide(name));
  }
  // A listed alternate stream is not copied (docs/limitations.md): it is left
  // out and named, not supported, as a refused input is.
  if (src->Provider != ZPFM_PROVIDER_FS) {
    CMyComPtr<IArchiveFolderInternal> internal;
    check(src->Folder.QueryInterface(IID_IArchiveFolderInternal, &internal));
    CAgentFolder *agent = nullptr;
    if (internal)
      check(internal->GetAgentFolder(&agent));
    if (agent && agent->_agentSpec) {
      auto *archive = agent->_agentSpec->GetArchive();
      std::vector<std::string> keptNames;
      std::vector<UString> keptUnames;
      std::vector<UInt32> keptIndices;
      for (size_t n = 0; n < names.size(); ++n) {
        std::vector<UInt32> rows;
        const auto found = sourceNames.findAll(names[n], rows);
        if (found != ZPFM_OK)
          return found;
        bool stream = !rows.empty();
        for (const auto row : rows) {
          const int real = agent->GetRealIndex(row);
          bool alt = false;
          if (real < 0 || Archive_IsItem_AltStream(archive, (UInt32)real, alt) != S_OK || !alt)
            stream = false;
        }
        if (stream) {
          check(state.skipResult(names[n], ZPFM_ERR_NOT_SUPPORTED));
          continue;
        }
        keptNames.push_back(names[n]);
        keptUnames.push_back(unames[n]);
        keptIndices.insert(keptIndices.end(), rows.begin(), rows.end());
      }
      names = std::move(keptNames);
      unames = std::move(keptUnames);
      indices = std::move(keptIndices);
    }
  }
  return ZPFM_OK;
}

// Flat inputs merge into existing prefixes; an existing ancestor directory
// alone is not a collision. Resolve all leaf/subtree collisions before writing.
// An existing file cannot be a parent of an incoming path; without replace,
// an incoming name cannot exist or (Flat) contain an existing path.
int64_t DiskTransfer::checkCollisions() {
  const std::set<std::string> incoming(names.begin(), names.end());
  std::set<std::string> incomingParents;
  if (relative)
    for (const auto &name : names)
      for (auto slash = name.find('/'); slash != std::string::npos; slash = name.find('/', slash + 1))
        incomingParents.insert(name.substr(0, slash));
  UInt32 dn;
  check(dst->Folder->GetNumberOfItems(&dn));
  // Asked one item at a time, a filesystem copy decides each name as it is reached.
  if (transferAsk && !sop)
    dn = 0;
  std::string text;
  for (UInt32 i = 0; i < dn; i++) {
    ZpfmProp p{};
    checkResult(zpf_item_prop(dst, i, ZPFM_ITEM_PROP_NAME, &p, text));
    if (p.kind != ZPFM_KIND_STR)
      continue;
    const std::string existing = p.v.str;
    checkResult(zpfm_folder_get_item_prop(dst, i, ZPFM_ITEM_PROP_IS_FOLDER, &p, nullptr, 0));
    const bool dir = p.kind == ZPFM_KIND_BOOL && p.v.i64;
    if (relative && !dir && incomingParents.count(existing))
      return ZPFM_ERR_EXISTS;
    if (replace)
      continue;
    if (incoming.count(existing))
      return ZPFM_ERR_EXISTS;
    if (relative)
      for (auto slash = existing.find('/'); slash != std::string::npos; slash = existing.find('/', slash + 1))
        if (incoming.count(existing.substr(0, slash)))
          return ZPFM_ERR_EXISTS;
  }
  return ZPFM_OK;
}

void DiskTransfer::relocate(const fs::path &folder, size_t depth) {
  // The children's names and each one's path are this depth's of relocating.
  auto &level = relocating.at(depth);
  if (const int error = zpf::list_names(folder.c_str(), level.names)) {
    // A stage that stopped before it made the selection's folder (out of
    // memory) has nothing to relocate; the stop is the result.
    if (error == ENOENT)
      return;
    throw zpf::system_result(ZPFM_ERR_WRITE, error);
  }
  for (const auto &child : level.names) {
    auto &path = level.from;
    path = folder;
    path /= child;
    const auto status = zpf::os::symlink_status(path);
    if (zpf::os::is_directory(status)) {
      relocate(path, depth + 1);
      continue;
    }
    if (!zpf::os::is_symlink(status))
      continue;
    const auto target = zpf::os::read_symlink(path);
    if (target.is_absolute() && within(target, input)) {
      const auto relative = target.lexically_relative(folder);
      zpf::os::remove(path);
      zpf::os::create_symlink(relative, path);
    }
  }
}

// The items, or what was staged of them, put in the destination; a move
// then deletes its sources.
int64_t DiskTransfer::publish() {
  // After a stop, what was staged is published without further cancellation
  // checks: upstream leaves what it had written.
  ZpfmReadCallbacks quietRead{};
  ZpfmUpdateCallbacks quietUpdate{};
  std::optional<State> quiet;
  if (stopped) {
    if (callbacks) {
      quietRead = *callbacks;
      quietRead.progress = nullptr;
    }
    if (update) {
      quietUpdate = *update;
      quietUpdate.read = quietRead;
    }
    quiet.emplace();
    quiet->cb = callbacks ? &quietRead : nullptr;
    quiet->update = update ? &quietUpdate : nullptr;
  }
  State &publishing = quiet ? *quiet : state;
  // A partial file that could not be taken out of the stage: nothing staged
  // is published (dropPartial).
  if (withheld)
    names.clear();
  fs::path target = zpf::os::canonical(dst->Path.Ptr());
  HardLinkCopies hardLinks;
  ReplaceStage replacing(target);
  publishing.replacing = &replacing;
  // Archive contents take the archive's value; filesystem items keep their own.
  zpf::Quarantine quarantine;
  if (sop && retained)
    quarantine = operationQuarantine(*retained, publishing);
  else if (sop && !zpf::quarantine_of_archive(sourcePhysical.string(),
                                              zpf::os::is_regular_file(sourcePhysical), quarantine))
    throw publishing.unmarked(sourcePhysical.string(), errno);
  for (auto &name : names)
    zpf::published_name(name);
  for (auto &name : names) {
    check(publishing.poll());
    if (destinationStage && fs::path(name).begin()->string() == destinationStage->name)
      return ZPFM_ERR_WRITE;
    auto from = zpf::os::canonical(input) / name;
    auto to = target / name;
    auto rel = to.lexically_relative(from);
    if (to == from || (!rel.empty() && *rel.begin() != ".."))
      return ZPFM_ERR_INVALID_ARG;
    if (retained && relative) {
      // Flat selection can name a file below an unselected directory. Only
      // create its validated parents in this private operation stage.
      fs::path parent = target;
      for (const auto &part : fs::path(name).parent_path()) {
        parent /= part;
        if (zpf::os::is_symlink(zpf::os::symlink_status(parent))) {
          publishing.event(ZPFM_UPDATE_ERROR, parent.string(), ZPFM_ERR_FOLDER_LINK);
          return ZPFM_ERR_FOLDER_LINK;
        }
        zpf::os::create_directory(parent);
      }
    }
    if (state.renaming)
      renameItem(from, to, publishing, replace);
    else if (destinationStage)
      moveTree(from, to, publishing, replace, quarantine);
    else
      copyTree(from, to, publishing, replace, quarantine, true, sop ? &hardLinks : nullptr);
  }
  if (!state.renaming)
    if (const auto flushed = flushDestination(publishing, target))
      return flushed;
  replacing.finish(state);
  if (destinationStage)
    removeStage(*destinationStage, state);
  if (quiet)
    state.skipped.insert(state.skipped.end(), quiet->skipped.begin(), quiet->skipped.end());
  // Everything staged is published; the result is why staging stopped, or
  // the first item that failed. A move then deletes none of its sources.
  if (stopped)
    return stopped;
  if (!state.failures.empty()) {
    if (wentOn)
      *wentOn = true;
    return zpf::went_on(state.failures.front().result);
  }
  // Renamed, what stays in the source is what was listed, or a file the user
  // chose to skip, which upstream says nothing of.
  if (state.renaming)
    return completed(!state.skipped.empty(), move);
  const bool omitted = !state.skipped.empty() || !recorded;
  if (omitted)
    return completed(true, move);
  // Destination completion precedes source mutation. A delete failure leaves both copies.
  if (move) {
    check(state.poll());
    deleteSnapshot(original, state);
  }
  return ZPFM_OK;
}
} // namespace

namespace zpf_parts {
// A copy or move into a folder on disk: from a folder on disk, or a copy out
// of an archive by its path (Add's check after "Delete files after
// compression", Extract's stage and a view's extraction). Copies and moves
// into an archive, and moves out of one, go through the archive's identity
// (operation_mutation_zpfm.cpp). wentOn is set when the result is the first of the
// failures listed while everything else was done, rather than the reason the
// operation stopped.
int64_t transfer(const char *source, const char *destination, const char *const *items, int64_t count,
                 int64_t flags, const ZpfmReadCallbacks *callbacks, const ZpfmUpdateCallbacks *update,
                 bool relative, const ZpfOperationIdentity *retained, StagedSelection *staged, bool *wentOn) {
  std::lock_guard<std::recursive_mutex> mutationLock(archiveMutationMutex);
  if (!source || !destination || !items || count <= 0 || count > UINT32_MAX || flags < 0 ||
      (flags & ~INT64_C(15)) || (callbacks && callbacks->struct_size != sizeof(*callbacks)))
    return ZPFM_ERR_INVALID_ARG;
  const bool move = (flags & ZPFM_TRANSFER_MOVE) != 0, replace = (flags & ZPFM_TRANSFER_REPLACE) != 0;
  try {
    State state{callbacks, update};
    check(state.poll());
    if (flags & (ZPFM_TRANSFER_COPY_TO_SAME | ZPFM_TRANSFER_TO_NAME))
      return transferToName(state, source, destination, items, count, flags, move, replace);
    DiskTransfer copy{source,   destination, items,  count,  flags, callbacks, update,
                      relative, retained,    staged, wentOn, move,  replace,   state};
    return copy.run();
  } catch (int64_t r) {
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    return filesystemFailure(e, update);
  } catch (...) {
    return zpf::abi_exception();
  }
}

} // namespace zpf_parts
// A copy or move with update events (zpf_transfer_ask).
static int64_t transferEvents(const char *source, const char *destination, const char *const *items,
                              int64_t count, int64_t flags, const ZpfmUpdateCallbacks *callbacks,
                              bool *wentOn = nullptr) {
  if (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                    callbacks->read.struct_size != sizeof(callbacks->read)))
    return ZPFM_ERR_INVALID_ARG;
  return transfer(source, destination, items, count, flags, callbacks ? &callbacks->read : nullptr, callbacks,
                  false, nullptr, nullptr, wentOn);
}
// Whether a filesystem item has gone since it was chosen: it, or a folder on
// its way, is no longer there.
static bool goneItem(const fs::path &path) {
  struct stat info{};
  return zpf::os::lstat(path.c_str(), &info) != 0 && (errno == ENOENT || errno == ENOTDIR);
}
// Flat selections retain their lexical paths; never reinterpret a basename as
// a sibling of the displayed root. Parent/child overlap is executed once.
static int64_t flatTransfer(const char *source, const char *destination, const char *const *items,
                            int64_t count, int64_t flags, const ZpfmUpdateCallbacks *callbacks) {
  if (!source || !destination || !items || count <= 0 || count > UINT32_MAX || flags < 0 ||
      (flags & ~INT64_C(15)) ||
      (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                     callbacks->read.struct_size != sizeof(callbacks->read))))
    return ZPFM_ERR_INVALID_ARG;
  try {
    if (!fs::path(source).is_absolute() || !fs::path(destination).is_absolute())
      return ZPFM_ERR_INVALID_ARG;
    const auto names = flatNames(source, items, count, callbacks);
    if (flags & (ZPFM_TRANSFER_COPY_TO_SAME | ZPFM_TRANSFER_TO_NAME)) {
      if (count != 1)
        return ZPFM_ERR_INVALID_ARG;
      const fs::path p(names[0]);
      const auto parent = (fs::path(source) / p.parent_path()).string(), leaf = p.filename().string();
      const char *one = leaf.c_str();
      return transferEvents(parent.c_str(), destination, &one, 1, flags, callbacks);
    }
    if (!zpf::os::is_directory(destination))
      return ZPFM_ERR_NOT_FOUND;
    // A move to another filesystem copies every item before deleting any
    // source: nothing leaves the source when a later item is left out or
    // fails. On one filesystem each item is renamed (renameItem).
    const bool renames = (flags & ZPFM_TRANSFER_MOVE) && sameFilesystem(source, destination);
    const bool move = (flags & ZPFM_TRANSFER_MOVE) && !renames;
    std::vector<SourceEntry> original;
    bool recorded = true; // every source is in original
    std::vector<std::string> mounts;
    // An item that has gone is listed by its copy below; every source is kept.
    if (move)
      for (const auto &name : names)
        recorded = !goneItem(fs::path(source) / name) &&
                   snapshot(fs::path(source) / name, original, true, false, nullptr, false, &mounts) &&
                   recorded;
    if (!mounts.empty()) {
      State reporting{callbacks ? &callbacks->read : nullptr, callbacks};
      reportMounts(reporting, mounts);
    }
    bool omitted = !recorded;
    // An item whose failures were listed while the rest of it was done does
    // not stop the others; the result is the first such failure.
    int64_t failed = ZPFM_OK;
    for (const auto &name : names) {
      State state{callbacks ? &callbacks->read : nullptr, callbacks};
      check(state.poll());
      fs::path p(name), target(destination);
      // An item on disk that has gone since it was chosen is listed and left
      // out before anything is made for it, and the rest goes on, as the
      // folder view's copy does.
      if (goneItem(fs::path(source) / name)) {
        check(state.skip((fs::path(source) / name).string(), ENOENT));
        omitted = true;
        continue;
      }
      zpf::published_name(name);
      for (const auto &part : p.parent_path()) {
        target /= part;
        if (zpf::os::is_symlink(zpf::os::symlink_status(target))) {
          state.event(ZPFM_UPDATE_ERROR, target.string(), ZPFM_ERR_FOLDER_LINK);
          return ZPFM_ERR_FOLDER_LINK;
        }
        zpf::os::create_directory(target);
      }
      const auto parent = (fs::path(source) / p.parent_path()).string(), leaf = p.filename().string();
      const char *one = leaf.c_str();
      bool wentOn = false;
      auto rc = transferEvents(parent.c_str(), target.c_str(), &one, 1,
                               renames ? flags : flags & ~ZPFM_TRANSFER_MOVE, callbacks, &wentOn);
      if (rc < 0 && !wentOn)
        return rc;
      if (rc < 0 && failed == ZPFM_OK)
        failed = rc;
      omitted = omitted || rc != ZPFM_OK;
    }
    if (failed != ZPFM_OK)
      return failed;
    if (!move || omitted)
      return completed(omitted, move || renames);
    State state{callbacks ? &callbacks->read : nullptr, callbacks};
    check(state.poll());
    deleteSnapshot(original, state);
    return ZPFM_OK;
  } catch (int64_t r) {
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  } catch (const fs::filesystem_error &e) {
    return filesystemFailure(e, callbacks);
  } catch (...) {
    return zpf::abi_exception();
  }
}
// Whether a view path is an archive, or a folder in one: the longest part of
// it that exists is a file. A path that cannot be examined throws its reason
// (out of memory ends the run); a relative one is refused by the copy.
static bool archiveView(const std::string &path) {
  if (path.empty() || path[0] != '/')
    return false;
  const auto split = splitContainer(path);
  struct stat info{};
  const auto there = zpf::os::presence(split.first.c_str(), true, &info);
  if (there.kind == zpf::os::Presence::Failed) {
    if (there.error == ENOMEM)
      throw std::bad_alloc();
    throw zpf::read_result(there.error);
  }
  return there.kind == zpf::os::Presence::There && !S_ISDIR(info.st_mode);
}
// zpf_transfer_ask and zpf_flat_transfer copy and move between folders on
// disk. An archive at either end is refused: the frontends reach one through
// its identity (zpf_operation_mutation_transfer), and so do the tests.
static bool archiveEndpoint(const char *source, const char *destination, int64_t flags) {
  if (!source || !destination)
    return false;
  const bool named = flags & (ZPFM_TRANSFER_COPY_TO_SAME | ZPFM_TRANSFER_TO_NAME);
  return archiveView(source) ||
         archiveView(named ? fs::path(destination).parent_path().string() : destination);
}
extern "C" int64_t zpf_flat_transfer(const char *source, const char *destination, const char *const *items,
                                     int64_t count, int64_t flags, const ZpfmUpdateCallbacks *callbacks) {
  return zpf::entry([&]() -> int64_t {
    if (archiveEndpoint(source, destination, flags))
      return ZPFM_ERR_INVALID_ARG;
    return flatTransfer(source, destination, items, count, flags, callbacks);
  });
}
extern "C" int64_t zpf_transfer_ask_abi_version(void) {
  return ZPF_TRANSFER_ASK_ABI_VERSION;
}
extern "C" int64_t zpf_transfer_ask(const char *source, const char *destination, const char *const *items,
                                    int64_t count, int64_t flags, int64_t flat,
                                    const ZpfmUpdateCallbacks *callbacks, ZpfTransferAskFn ask, void *user) {
  return zpf::entry([&]() -> int64_t {
    if ((flat != 0 && flat != 1) || archiveEndpoint(source, destination, flags))
      return ZPFM_ERR_INVALID_ARG;
    TransferAsk context{ask, user, (flags & ZPFM_TRANSFER_MOVE) != 0};
    struct Scope {
      TransferAsk *previous;
      ~Scope() { transferAsk = previous; }
    } scope{transferAsk};
    transferAsk = ask ? &context : nullptr;
    return flat ? flatTransfer(source, destination, items, count, flags, callbacks)
                : transferEvents(source, destination, items, count, flags, callbacks);
  });
}
