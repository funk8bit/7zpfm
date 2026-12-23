// Port-owned replacement for upstream CPP/7zip/UI/Common/WorkDir.cpp
// (GetWorkDir and CWorkDirTempFile): configured work-directory output and a
// non-destructive commit on POSIX. The temporary archive is private (0600, and a
// private directory for the system work directory) until the commit applies the
// archive's mode. Compare it with upstream on every upgrade (docs/build.md).
#include "../../../vendor/7zip/CPP/Common/Common.h"
#include "../../../vendor/7zip/CPP/Windows/FileName.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/WorkDir.h"
#include <filesystem>
#include "../ops/io_buffer.hpp"
#include "../os/volumes_zpfm.h"
#include "../os/quarantine.hpp"
#include "../ops/commit_failure.hpp"
#include "../models/text.hpp"
#include "../models/zpfm_kv.hpp"
#include "../os/fatal_exit.hpp"
#include "../os/native_io.hpp"
#include "../os/ustring_text.hpp"
#include <cerrno>
#include <cstdlib>
#include <mutex>
#include <new>
#include <string>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
namespace fs = std::filesystem;
using namespace NWindows::NFile;
using namespace NWindows::NFile::NDir;

namespace {
// The system work directory: one private 0700 directory under TMPDIR per
// process, recreated if it disappears, removed at exit when empty. Upstream's
// POSIX temp path is a fixed, shared /tmp/.
std::mutex g_privateLock;
std::string g_private;
void removePrivate() {
  if (!g_private.empty())
    zpf::os::rmdir(g_private.c_str());
}
bool privateDirectory(const std::string &path) {
  struct stat info{};
  return !zpf::os::lstat(path.c_str(), &info) && S_ISDIR(info.st_mode) && info.st_uid == ::getuid() &&
         (info.st_mode & 0777) == 0700;
}
// Empty, with the failure recorded, when the directory cannot be made. The
// path is kept as text (os_edge.hpp).
FString privateWorkDir() {
  std::lock_guard<std::mutex> lock(g_privateLock);
  if (g_private.empty() || !privateDirectory(g_private)) {
    std::error_code failed;
    auto temp = zpf::os::temp_directory_path(failed);
    if (failed) {
      // Not a fallback: nothing is made below. The failure names the folder
      // TMPDIR gives, which temp_directory_path read and refused, where it
      // gives no folder at all.
      if (std::string named; zpf::os::getenv("TMPDIR", named))
        temp = named;
    } else if (const auto real = zpf::os::canonical(temp, failed); !failed)
      temp = real;
    std::string pattern = (temp / "zpf-update-XXXXXX").string();
    if (failed || zpf::os::mkdtemp(pattern)) {
      zpf::commit_failure() = {
          ZPF_TEXT("cannot open file"), failed ? failed.value() : errno, pattern, {}, false};
      return FString();
    }
    static bool registered = false;
    if (!registered) {
      registered = true;
      std::atexit(removePrivate);
    }
    g_private = pattern;
  }
  return zpf::os::fstring(g_private);
}
// 7zG's update scans its inputs before it makes the temporary archive; the
// agent's update the port runs scans them after. Whether the folder mode
// makes the temporary in lies inside an Add's input
// (commit_failure.hpp), looked at before anything is made there: the
// configured folder, or the system's private folder (the system's temporary
// folder before it is made). A folder that cannot be resolved is not taken
// for one; making the temporary there says why. Out of memory ends the
// operation.
bool insideInputs(NWorkDir::NMode::EEnum mode, const NWorkDir::CInfo &info) {
  const auto *inside = zpf::commit_inputs();
  if (!inside)
    return false;
  fs::path folder;
  std::error_code failed;
  if (mode == NWorkDir::NMode::kSpecified)
    folder = zpf::os::text(info.Path);
  else {
    std::lock_guard<std::mutex> lock(g_privateLock);
    folder = !g_private.empty() && privateDirectory(g_private) ? fs::path(g_private)
                                                               : zpf::os::temp_directory_path(failed);
  }
  if (!failed)
    folder = zpf::os::weakly_canonical(folder, failed);
  zpf::os::ends_on_out_of_memory(failed);
  return !failed && (*inside)(folder);
}
} // namespace

FString GetWorkDir(const NWorkDir::CInfo &info, const FString &path, FString &name) {
  const unsigned pos = path.ReverseFind_PathSepar() + 1;
  name = path.Ptr(pos);
  FString dir;
  // Only a positive kernel removable flag opts into the configured scratch
  // directory. Fixed/unknown (network, overlay, device mapper) stay beside output.
  auto mode = info.ForRemovableOnly && zpf::removable_path(fs::path(zpf::os::text(path)).parent_path()) != 1
                  ? NWorkDir::NMode::kCurrent
                  : info.Mode;
  if (mode != NWorkDir::NMode::kCurrent && insideInputs(mode, info))
    mode = NWorkDir::NMode::kCurrent;
  switch (mode) {
  case NWorkDir::NMode::kCurrent:
    dir = path.Left(pos);
    break;
  case NWorkDir::NMode::kSpecified:
    dir = info.Path;
    break;
  default:
    dir = privateWorkDir();
    break;
  }
  NName::NormalizeDirPathPrefix(dir);
  return dir;
}
HRESULT CWorkDirTempFile::CreateTempFile(const FString &opened) {
  zpf::commit_failure().clear();
  zpf::commit_temporary().clear();
  // An archive edit's result goes into its stage (commit_failure.hpp), and
  // never over a file the edit did not read.
  FString originalPath = opened;
  if (const auto *redirect = zpf::commit_redirect()) {
    struct stat read{}, given{};
    const std::string openedText = zpf::os::text(opened);
    if (redirect->from != openedText &&
        (zpf::os::stat(redirect->from.c_str(), &read) || zpf::os::stat(openedText.c_str(), &given) ||
         read.st_dev != given.st_dev || read.st_ino != given.st_ino))
      return E_FAIL;
    originalPath = zpf::os::fstring(redirect->to);
  }
  // The work folder's settings. A store that cannot be read gives the
  // defaults, as upstream's registry reads do, and is not read again for each
  // value; but no descriptor free stops the update with that reason, and no
  // memory, a settings read, ends the process (zpfm_kv.hpp: those two keep
  // their own reason, as they end what is being done).
  NWorkDir::CInfo info;
  info.SetDefault();
  const int store = NZpfm::NKv::State();
  if (store == -ENOMEM)
    zpf::out_of_memory_exit();
  if (store == -EMFILE || store == -ENFILE)
    return HRESULT_FROM_WIN32(-store);
  if (store >= 0)
    info.Load();
  FString name;
  FString path = GetWorkDir(info, originalPath, name);
  if (zpf::commit_failure().recorded())
    return HRESULT_FROM_WIN32(zpf::commit_failure().error);
  CreateComplexDir(path);
  path += name;
  _outStreamSpec = new COutFileStream;
  OutStream = _outStreamSpec;
  // Private while incomplete; the commit restores the archive's mode.
  _outStreamSpec->File.mode_for_Create = 0600;
  if (!_tempFile.Create(path, &_outStreamSpec->File)) {
    const int failed = errno ? errno : EIO;
    // As upstream's update names the archive it cannot open.
    zpf::commit_failure() = {ZPF_TEXT("cannot open file"), failed, zpf::os::text(path), {}, false};
    return HRESULT_FROM_WIN32(failed);
  }
  // The file upstream made: the prefix followed by .tmp, or by a number and
  // .tmp when that name was taken.
  zpf::commit_temporary() = zpf::os::text(_tempFile.GetPath());
  _originalPath = originalPath;
  return S_OK;
}
namespace {
struct File {
  int fd = -1;
  ~File() {
    if (fd >= 0)
      ::close(fd);
  }
  bool close() {
    int f = fd;
    fd = -1;
    return ::close(f) == 0;
  }
};
struct Scratch {
  std::string path;
  ~Scratch() {
    if (!path.empty())
      zpf::os::unlink(path.c_str());
  }
};
bool poll(ICopyFileProgress *p, UInt64 size, UInt64 done) {
  return !p || p->CopyFileProgress(size, done) == PROGRESS_CONTINUE;
}
} // namespace
HRESULT CWorkDirTempFile::MoveToOriginal(bool replace, ICopyFileProgress *progress) {
  // Explicit close catches buffered output failures before any destination change.
  HRESULT h = _outStreamSpec->Close();
  OutStream.Release();
  // Upstream's paths are the system's bytes; from here on they are text.
  const fs::path original(zpf::os::text(_originalPath)), source(zpf::os::text(_tempFile.GetPath()));
  if (h != S_OK) {
    // The temporary archive could not be finished: named with its reason.
    if (h == HRESULT_FROM_WIN32(h & 0xFFFF))
      zpf::commit_failure() = {nullptr, int(h & 0xFFFF), source.string(), {}, false};
    return h;
  }
  // As upstream's update names a temporary archive it cannot put in place.
  const auto cannotMove = [&]() {
    const int failed = errno ? errno : EIO;
    zpf::commit_failure() = {ZPF_TEXT("cannot move the file"), failed, source.string(), original.string(),
                             false};
    return HRESULT_FROM_WIN32(failed);
  };
  try {
    struct stat old{};
    bool exists = zpf::os::lstat(original.c_str(), &old) == 0;
    if (!exists && errno != ENOENT)
      return cannotMove();
    if (exists && (!replace || !S_ISREG(old.st_mode))) {
      errno = EEXIST;
      return cannotMove();
    }
    // As upstream's update, a write-protected archive is not replaced.
    if (exists && !(old.st_mode & 0222)) {
      zpf::commit_failure() = {ZPF_TEXT("The file is read-only"), EACCES, original.string(), {}, false};
      return HRESULT_FROM_WIN32(EACCES);
    }
    // The temporary archive is 0600; a new archive takes the mode an ordinary
    // creation would give it, from upstream's startup umask capture.
    const mode_t newMode = 0666 & g_umask.mask; // mask holds the allowed bits
    // An updated archive keeps the original's quarantine value; one that
    // cannot be read stops the update, naming the archive.
    std::string quarantine;
    if (exists && !zpf::quarantine_read_path(original.c_str(), quarantine)) {
      const int error = errno;
      zpf::commit_failure() = {zpf::kQuarantineUnreadable, error, original.string(), {}, false};
      return HRESULT_FROM_WIN32(error);
    }
    File in{zpf::os::open(source.c_str(), O_RDONLY | O_NOFOLLOW | O_CLOEXEC)};
    if (in.fd < 0)
      return cannotMove();
    struct stat st{};
    if (::fstat(in.fd, &st) != 0)
      return cannotMove();
    if (!S_ISREG(st.st_mode))
      return E_FAIL;
    if (!poll(progress, st.st_size, 0))
      return E_ABORT;

    Scratch scratch;
    fs::path ready = source;
    auto parent = [](const fs::path &p) {
      return zpf::os::weakly_canonical(p.parent_path().empty() ? fs::path(".") : p.parent_path());
    };
    if (parent(source) != parent(original)) {
      // A configured/system work dir may be on another device. Copy to a private
      // sibling, never copy onto (or unlink) the live archive. RAII removes it
      // on read/write/flush/callback/rename failure.
      std::string pattern = (original.parent_path() / ".zpf-update-XXXXXX").string();
      File out{zpf::os::mkostemp(pattern, O_CLOEXEC)};
      if (out.fd < 0)
        return cannotMove();
      scratch.path = pattern;
      ready = pattern;
      zpf::IoBuffer buf;
      UInt64 done = 0;
      for (;;) {
        ssize_t n = ::read(in.fd, buf.data(), buf.size());
        if (n < 0) {
          if (errno == EINTR)
            continue;
          return cannotMove();
        }
        if (!n)
          break;
        for (ssize_t pos = 0; pos < n;) {
          ssize_t w = ::write(out.fd, buf.data() + pos, n - pos);
          if (w < 0 && errno == EINTR)
            continue;
          if (w <= 0)
            return cannotMove();
          pos += w;
        }
        done += n;
        if (!poll(progress, st.st_size, done))
          return E_ABORT;
      }
      if (!zpf::quarantine_write_fd(out.fd, quarantine))
        return cannotMove();
      if (::fchmod(out.fd, exists ? old.st_mode & 0777 : newMode) || ::fsync(out.fd))
        return cannotMove();
      if (!out.close())
        return cannotMove();
    } else {
      if (!zpf::quarantine_write_fd(in.fd, quarantine))
        return cannotMove();
      if (::fchmod(in.fd, exists ? old.st_mode & 0777 : newMode) || ::fsync(in.fd))
        return cannotMove();
    }
    if (!in.close())
      return cannotMove();
    if (!poll(progress, st.st_size, st.st_size))
      return E_ABORT;
    // What follows the commit point is made before it, so nothing after the
    // rename can throw.
    const bool inPlace = ready == source;
    // Commit point. No cancellable/fallible work after publishing the new file.
    // When replacement was not allowed, the rename never replaces (native_io.hpp).
    if (replace) {
      if (zpf::os::rename(ready.c_str(), original.c_str()))
        return cannotMove();
    } else {
      if (zpf::rename_exclusive(AT_FDCWD, ready.c_str(), AT_FDCWD, original.c_str()))
        return cannotMove();
    }
    // The file renamed is the archive now, and its name is free: nothing
    // made there later is removed (another update names its temporary
    // <archive>.tmp too). Upstream's temporary file forgets a file only in
    // MoveTo, which renames its name onto itself here, a rename that changes
    // nothing whether or not the name exists.
    if (inPlace)
      _tempFile.MoveTo(_tempFile.GetPath(), false, nullptr);
    else
      scratch.path.clear();
    return S_OK;
  } catch (const std::bad_alloc &) {
    return E_OUTOFMEMORY;
  } catch (const fs::filesystem_error &e) {
    // A folder of either path that cannot be resolved: the file cannot be put
    // in place, and why.
    errno = e.code().value();
    return cannotMove();
  } catch (...) {
    return zpf::com_exception();
  }
}
