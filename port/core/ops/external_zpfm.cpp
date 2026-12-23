// Another program's use of a file (port/abi/launch/zpfm_external.h): archive
// members staged for Open Outside, View, Edit and Diff, their write-back and
// removal, the external-file notice, configured commands and Diff's pairing.
#include "../os/os_edge.hpp"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/zpfm_settings.h"
#include "../../../vendor/7zip/C/Sha256.h"
#include "../os/folder_walk.hpp"
#include "archive_identity.hpp"
#include "io_buffer.hpp"
#include "operation_end.hpp"
#include "../models/name_rules.hpp"
#include "../os/native_stat.hpp"
#include "../os/quarantine.hpp"
#include "exception_barrier.hpp"
#include "../os/system_result.hpp"
#include "../models/text.hpp"
#include "writeback.hpp"
#include "../models/zpfm_kv.hpp"
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <memory>
#include <new>
#include <string>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr int kFolder = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
constexpr int kFile = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC;

// Why the copy cannot be used: an errno, or one of these.
enum Reason {
  kErrno,
  kNotFile, // staged: a folder, link or special file
  kNoLongerFile,
  kChangedWhileRead,
  kChangedSince,
  kOthers, // other files beside the copy
  kFolderChanged,
};

struct Failure {
  Reason reason = kErrno;
  int error = 0;
  std::string path;
  bool reading = false; // the errno of a read, not a write
};

int64_t result(const Failure &f) {
  switch (f.reason) {
  case kErrno:
    return f.reading ? zpf::read_result(f.error) : zpf::write_result(f.error);
  case kOthers:
    return ZPFM_ERR_EXISTS;
  case kNotFile:
    return ZPFM_ERR_NOT_SUPPORTED;
  default:
    return ZPFM_ERR_CHANGED;
  }
}

std::string reason_text(const Failure &f, const zpf::Text &t) {
  switch (f.reason) {
  case kNotFile:
    return t(ZPF_TEXT(
        "Only a file can be handed to another program; this item is a folder, a link or a special file"));
  case kNoLongerFile:
    return t(ZPF_TEXT("The file is no longer a regular file"));
  case kChangedWhileRead:
    return t(ZPF_TEXT("The file changed while it was read; close it in the other program and try again"));
  case kChangedSince:
    return t(ZPF_TEXT("The file changed after it was checked, so it was kept"));
  case kOthers:
    return t(ZPF_TEXT("Other files are in the folder, so it was kept"));
  case kFolderChanged:
    return t(ZPF_TEXT("The folder changed while it was in use"));
  default:
    return zpf::error_text(f.error, t);
  }
}

// "<reason> : <path>", as upstream gives a reason and its path. Out of memory
// while wording it is out of memory, with no text.
int64_t report(const Failure &f, const zpf::Text &t, char *message, int64_t cap) {
  if (message && cap > 0) {
    try {
      zpf::copyText(reason_text(f, t) + " : " + f.path, message, cap);
    } catch (...) {
      message[0] = 0;
      return zpf::abi_exception();
    }
  }
  return result(f);
}

// An entry point's body (zpf::entry): a failure it throws leaves no message.
template <class F> int64_t guarded(F &&body, char *message, int64_t cap) {
  if (message && cap > 0)
    message[0] = 0;
  return zpf::entry([&]() -> int64_t {
    try {
      return body();
    } catch (...) {
      if (message && cap > 0)
        message[0] = 0;
      throw;
    }
  });
}

struct Fd {
  int n = -1;
  Fd() = default;
  explicit Fd(int v) : n(v) {}
  Fd(const Fd &) = delete;
  Fd &operator=(const Fd &) = delete;
  Fd(Fd &&o) noexcept : n(o.n) { o.n = -1; }
  ~Fd() {
    if (n >= 0)
      ::close(n);
  }
};

bool same_file(const struct stat &a, const struct stat &b) {
  return a.st_dev == b.st_dev && a.st_ino == b.st_ino;
}

bool same_time(const timespec &a, const timespec &b) {
  return a.tv_sec == b.tv_sec && a.tv_nsec == b.tv_nsec;
}

// Unchanged as far as its metadata tells: what upstream compares (size and
// time), and the inode and change time.
bool same_state(const struct stat &a, const struct stat &b) {
  return same_file(a, b) && a.st_size == b.st_size && same_time(zpf::stat_mtime(a), zpf::stat_mtime(b)) &&
         same_time(zpf::stat_ctime(a), zpf::stat_ctime(b));
}

using Digest = std::vector<unsigned char>;

} // namespace

struct ZpfExternalFile {
  std::string folder, leaf;
  struct stat folderInfo{};
  struct stat fileInfo{}; // as last read: staged, checked or written back
  Digest staged;
  mode_t added = 0, removed = 0; // the rwx bits staging gave and took
};

namespace {

std::string file_path(const ZpfExternalFile &file) {
  return file.folder + "/" + file.leaf;
}

// The copy's folder, while it is the folder that was made.
Fd open_folder(const ZpfExternalFile &file, Failure &f) {
  Fd fd(zpf::os::open(file.folder.c_str(), kFolder));
  struct stat st{};
  if (fd.n < 0 || ::fstat(fd.n, &st)) {
    f = {kErrno, errno, file.folder};
    return Fd();
  }
  if (!same_file(st, file.folderInfo)) {
    f = {kFolderChanged, 0, file.folder};
    return Fd();
  }
  return fd;
}

// Reads the regular file leaf of folder dir to its end, hashing it, with
// progress and cancel from callbacks. It must stay the same file, unchanged,
// until read. info gets its state.
int64_t read_file(int dir, const std::string &leaf, const std::string &path,
                  const ZpfmReadCallbacks *callbacks, Digest &digest, struct stat &info, Failure &f) {
  Fd fd(zpf::os::openat(dir, leaf.c_str(), kFile));
  if (fd.n < 0) {
    if (errno == ELOOP)
      f = {kNoLongerFile, 0, path};
    else
      f = {kErrno, errno, path, true};
    return -1;
  }
  struct stat before{};
  if (::fstat(fd.n, &before)) {
    f = {kErrno, errno, path, true};
    return -1;
  }
  if (!S_ISREG(before.st_mode)) {
    f = {kNoLongerFile, 0, path};
    return -1;
  }
  zpf::IoBuffer buffer;
  CSha256 hash;
  Sha256_Init(&hash);
  int64_t done = 0;
  for (;;) {
    if (callbacks && callbacks->progress &&
        callbacks->progress(callbacks->user, 1, before.st_size, 0, done) != 0)
      return ZPFM_ERR_ABORTED;
    const ssize_t count = ::read(fd.n, buffer.data(), buffer.size());
    if (count < 0 && errno == EINTR)
      continue;
    if (count < 0) {
      f = {kErrno, errno, path, true};
      return -1;
    }
    if (count == 0)
      break;
    Sha256_Update(&hash, reinterpret_cast<const Byte *>(buffer.data()), static_cast<size_t>(count));
    done += count;
  }
  struct stat after{}, named{};
  if (::fstat(fd.n, &after) || zpf::os::fstatat(dir, leaf.c_str(), &named, AT_SYMLINK_NOFOLLOW) ||
      !same_state(before, after) || !same_file(before, named) || done != before.st_size) {
    f = {kChangedWhileRead, 0, path};
    return -1;
  }
  digest.assign(SHA256_DIGEST_SIZE, 0);
  Sha256_Final(&hash, digest.data());
  info = before;
  return ZPFM_OK;
}

int64_t refuse_existing(void *, const ZpfExtractCollision *, int64_t *) {
  return ZPFM_ERR_EXISTS;
}

} // namespace

extern "C" int64_t zpf_external_abi_version(void) {
  return ZPF_EXTERNAL_ABI_VERSION;
}

extern "C" int64_t zpf_external_stage(const ZpfOperationIdentity *identity, const char *name,
                                      const char *folder, int64_t purpose,
                                      const ZpfmUpdateCallbacks *callbacks, ZpfExternalFile **out,
                                      ZpfTextLookup lookup, void *user, char *message, int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (out)
          *out = nullptr;
        // Callbacks of another layout are refused before the operation's end
        // below could call their event.
        if (!identity || !name || !*name || !folder || folder[0] != '/' || !out ||
            (purpose != ZPF_OPEN_PURPOSE_TEXT && purpose != ZPF_OPEN_PURPOSE_DESKTOP) ||
            (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                           callbacks->read.struct_size != sizeof(callbacks->read))))
          return ZPFM_ERR_INVALID_ARG;
        auto file = std::make_unique<ZpfExternalFile>();
        file->folder = folder;
        Failure f;
        Fd dir(zpf::os::open(folder, kFolder));
        if (dir.n < 0 || ::fstat(dir.n, &file->folderInfo))
          return report({kErrno, errno, folder}, t, message, mcap);
        std::vector<std::string> names;
        if (const int error = zpf::list_names(dir.n, names))
          return report({kErrno, error, folder}, t, message, mcap);
        if (!names.empty())
          return ZPFM_ERR_INVALID_ARG;
        // One member, without its path, as upstream's CopyTo in Flat View
        // (kNoPaths); nothing in the folder is replaced.
        ZpfExtractOptions options{ZPF_EXTRACT_OPTIONS_VERSION,
                                  sizeof(options),
                                  1,
                                  0,
                                  0,
                                  nullptr,
                                  nullptr,
                                  refuse_existing,
                                  nullptr};
        // The stage is the operation: it closes what the extraction stops at,
        // and words a folder's refusal itself, as below.
        const zpf::OperationEnd end(callbacks);
        const int64_t extracted =
            zpf_operation_read_extract_scratch(identity, &name, 1, folder, &options, callbacks);
        const char *slash = std::strrchr(name, '/');
        const std::string copy = std::string(folder) + "/" + (slash ? slash + 1 : name);
        // A member that is a folder: refused before anything was extracted.
        if (extracted == ZPFM_ERR_NOT_REGULAR)
          return report({kNotFile, 0, copy}, t, message, mcap);
        if (extracted != ZPFM_OK)
          return end(extracted); // the archive's failure, said by its events or its result
        struct stat now{};
        if (zpf::os::lstat(folder, &now) || !S_ISDIR(now.st_mode) || !same_file(now, file->folderInfo))
          return report({kFolderChanged, 0, folder}, t, message, mcap);
        if (const int error = zpf::list_names(dir.n, names))
          return report({kErrno, error, folder}, t, message, mcap);
        // A folder gives its files, or none, without their paths.
        if (names.size() != 1)
          return report({kNotFile, 0, copy}, t, message, mcap);
        file->leaf = names[0];
        const std::string path = file_path(*file);
        struct stat st{};
        if (zpf::os::fstatat(dir.n, file->leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW))
          return report({kErrno, errno, path}, t, message, mcap);
        if (!S_ISREG(st.st_mode))
          return report({kNotFile, 0, path}, t, message, mcap);
        // Readable by its owner, as a Windows read-only file is still read;
        // a document loses its execute bits. The folder is private, and the
        // name was a regular file just above.
        const mode_t mode =
            ((st.st_mode & 0777) | 0400) & (purpose == ZPF_OPEN_PURPOSE_TEXT ? mode_t(0666) : mode_t(0777));
        if ((st.st_mode & 0777) != mode && zpf::os::fchmodat(dir.n, file->leaf.c_str(), mode, 0))
          return report({kErrno, errno, path}, t, message, mcap);
        file->added = static_cast<mode_t>(mode & ~st.st_mode & 0777);
        file->removed = static_cast<mode_t>(st.st_mode & ~mode & 0777);
        Digest digest;
        const int64_t read = read_file(dir.n, file->leaf, path, callbacks ? &callbacks->read : nullptr,
                                       digest, file->fileInfo, f);
        if (read == ZPFM_ERR_ABORTED)
          return read;
        if (read != ZPFM_OK)
          return report(f, t, message, mcap);
        if (!same_file(st, file->fileInfo))
          return report({kChangedWhileRead, 0, path}, t, message, mcap);
        file->staged = digest;
        *out = file.release();
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_external_path(const ZpfExternalFile *file, char *path, int64_t cap) {
  if (!file || cap < 0 || (!path && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return zpf::copyText(file_path(*file), path, cap); });
}

extern "C" int64_t zpf_external_folder(const ZpfExternalFile *file, char *path, int64_t cap) {
  if (!file || cap < 0 || (!path && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::copyText(file->folder, path, cap);
}

extern "C" void zpf_external_free(ZpfExternalFile *file) {
  delete file;
}

extern "C" int64_t zpf_external_check(ZpfExternalFile *file, const ZpfmReadCallbacks *callbacks,
                                      int64_t *state, ZpfTextLookup lookup, void *user, char *message,
                                      int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!file || !state || (callbacks && callbacks->struct_size != sizeof(*callbacks)))
          return ZPFM_ERR_INVALID_ARG;
        *state = ZPF_EXTERNAL_UNCHANGED;
        Failure f;
        Fd dir = open_folder(*file, f);
        if (dir.n < 0)
          return report(f, t, message, mcap);
        const std::string path = file_path(*file);
        struct stat st{};
        if (zpf::os::fstatat(dir.n, file->leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
          if (errno != ENOENT)
            return report({kErrno, errno, path}, t, message, mcap);
          *state = ZPF_EXTERNAL_GONE;
          return ZPFM_OK;
        }
        if (!S_ISREG(st.st_mode))
          return report({kNoLongerFile, 0, path}, t, message, mcap);
        Digest digest;
        struct stat info{};
        // ZPF: upstream drops an edited member it cannot read. A copy that
        // cannot be read is a failure here, so it is neither asked about nor
        // written back.
        const int64_t read = read_file(dir.n, file->leaf, path, callbacks, digest, info, f);
        if (read == ZPFM_ERR_ABORTED)
          return read;
        if (read != ZPFM_OK)
          return report(f, t, message, mcap);
        file->fileInfo = info;
        *state = digest == file->staged ? ZPF_EXTERNAL_UNCHANGED : ZPF_EXTERNAL_CHANGED;
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_external_writable(const ZpfOperationIdentity *identity, int64_t *reason) {
  if (reason)
    *reason = ZPF_OPERATION_MUTATION_WRITABLE;
  if (!identity || !reason)
    return ZPFM_ERR_INVALID_ARG;
  // Nothing is opened: this is asked on the frontend's own thread. The answer
  // is the view's when the identity was captured from it; the write-back
  // probes the archive again, on its worker.
  if (identity->writebackRefusal == ZPF_OPERATION_MUTATION_WRITABLE)
    return 1;
  // Out of memory examining the view is said, never taken for a change.
  if (const int64_t now = identity->check())
    return now == ZPFM_ERR_NO_MEM ? now : 1;
  *reason = identity->writebackRefusal;
  return 0;
}

extern "C" int64_t zpf_external_writeback(ZpfExternalFile *file, const ZpfOperationIdentity *identity,
                                          const char *name, const ZpfmUpdateCallbacks *callbacks,
                                          int64_t *reason, ZpfTextLookup lookup, void *user, char *message,
                                          int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (reason)
          *reason = ZPF_OPERATION_MUTATION_WRITABLE;
        // Callbacks of another layout are refused before the probe runs with
        // the read callbacks inside them.
        if (!file || !identity || !name || !*name || !reason ||
            (callbacks && (callbacks->struct_size != sizeof(*callbacks) ||
                           callbacks->read.struct_size != sizeof(callbacks->read))))
          return ZPFM_ERR_INVALID_ARG;
        int64_t caps = 0;
        int64_t probed =
            zpf_operation_mutation_probe(identity, callbacks ? &callbacks->read : nullptr, &caps, reason);
        // A view this process has updated since (an earlier write-back) is
        // checked by the write-back, which follows only this process's updates.
        if (probed == ZPFM_ERR_CHANGED) {
          probed = ZPFM_OK;
          caps = ZPF_OPERATION_MUTATION_WRITEBACK;
        }
        if (probed != ZPFM_OK)
          return probed;
        if (!(caps & ZPF_OPERATION_MUTATION_WRITEBACK))
          return ZPFM_ERR_NOT_SUPPORTED;
        *reason = ZPF_OPERATION_MUTATION_WRITABLE;
        Failure f;
        Fd dir = open_folder(*file, f);
        if (dir.n < 0)
          return report(f, t, message, mcap);
        // The engine copies the file once, beside the archive, with its free
        // space checked, and refuses it when it changes while copied. The
        // member takes the copy's time and mode, less what staging changed.
        const std::string path = file_path(*file);
        struct stat before{}, after{};
        if (zpf::os::fstatat(dir.n, file->leaf.c_str(), &before, AT_SYMLINK_NOFOLLOW))
          return report({kErrno, errno, path, true}, t, message, mcap);
        if (!S_ISREG(before.st_mode))
          return report({kNoLongerFile, 0, path}, t, message, mcap);
        const int64_t written =
            zpf::mutation_writeback(identity, name, path.c_str(), file->added, file->removed, callbacks);
        // A copy saved again meanwhile is not the copy as written: its removal
        // keeps it.
        const bool same = !zpf::os::fstatat(dir.n, file->leaf.c_str(), &after, AT_SYMLINK_NOFOLLOW) &&
                          S_ISREG(after.st_mode) && same_state(before, after);
        if (written == ZPFM_ERR_CHANGED && !same)
          return report({kChangedWhileRead, 0, path}, t, message, mcap);
        if (written != ZPFM_OK)
          return written;
        file->fileInfo = before;
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_external_remove(ZpfExternalFile *file, ZpfTextLookup lookup, void *user, char *message,
                                       int64_t mcap) {
  const zpf::Text t{lookup, user};
  return guarded(
      [&]() -> int64_t {
        if (!file)
          return ZPFM_ERR_INVALID_ARG;
        Failure f;
        Fd dir = open_folder(*file, f);
        if (dir.n < 0 && f.reason == kErrno && f.error == ENOENT)
          return ZPFM_OK; // gone with its folder
        if (dir.n < 0)
          return report(f, t, message, mcap);
        const std::string path = file_path(*file);
        struct stat st{};
        if (!zpf::os::fstatat(dir.n, file->leaf.c_str(), &st, AT_SYMLINK_NOFOLLOW)) {
          // Only the copy as last read; a later save is kept.
          if (!S_ISREG(st.st_mode) || !same_state(st, file->fileInfo))
            return report({kChangedSince, 0, path}, t, message, mcap);
          if (zpf::os::unlinkat(dir.n, file->leaf.c_str(), 0) && errno != ENOENT)
            return report({kErrno, errno, path}, t, message, mcap);
        } else if (errno != ENOENT) {
          return report({kErrno, errno, path}, t, message, mcap);
        }
        // Its folder, when nothing else is there; the folder's own name is
        // checked again just before.
        struct stat now{};
        if (zpf::os::lstat(file->folder.c_str(), &now) || !S_ISDIR(now.st_mode) ||
            !same_file(now, file->folderInfo))
          return report({kFolderChanged, 0, file->folder}, t, message, mcap);
        if (zpf::os::rmdir(file->folder.c_str())) {
          if (errno == ENOTEMPTY || errno == EEXIST)
            return report({kOthers, 0, file->folder}, t, message, mcap);
          if (errno != ENOENT)
            return report({kErrno, errno, file->folder}, t, message, mcap);
        }
        return ZPFM_OK;
      },
      message, mcap);
}

extern "C" int64_t zpf_external_notice(int64_t elapsed_ms) {
  ZpfmSetting preference{};
  const bool hidden =
      zpfm_settings_get("FM/ShowExternalFileNotice", ZPFM_SETTING_BOOL, &preference, nullptr, 0) == ZPFM_OK &&
      !preference.number;
  if (!hidden)
    return ZPF_EXTERNAL_NOTICE_SHOW;
  return elapsed_ms >= 0 && elapsed_ms >= ZPF_EXTERNAL_LAUNCHER_MS ? ZPF_EXTERNAL_NOTICE_NONE
                                                                   : ZPF_EXTERNAL_NOTICE_LAUNCHER;
}

extern "C" int64_t zpf_external_notice_hide(void) {
  ZpfmSetting preference{};
  preference.number = 0;
  return zpfm_settings_set("FM/ShowExternalFileNotice", ZPFM_SETTING_BOOL, &preference);
}

namespace {

const char *external_source(int64_t what) {
  switch (what) {
  case ZPF_EXTERNAL_TEXT_TITLE:
    return ZPF_TEXT("External file");
  case ZPF_EXTERNAL_TEXT_NOTICE:
    return ZPF_TEXT(
        "Close the file in the external application before continuing. Keep Recovery leaves the copy on disk and does not update the archive.\n\n%1");
  case ZPF_EXTERNAL_TEXT_LAUNCHER:
    return ZPF_TEXT("The program closed at once, so 7zpfm cannot tell when you have finished with the file.");
  case ZPF_EXTERNAL_TEXT_EXPLAIN:
    return ZPF_TEXT(
        "If this notice is hidden, the file is checked when the program closes, as 7-Zip does. A program that closes at once still shows it.");
  case ZPF_EXTERNAL_TEXT_SHOW_AGAIN:
    return ZPF_TEXT("Show this next time");
  case ZPF_EXTERNAL_TEXT_FINISHED:
    return ZPF_TEXT("Finished Using File");
  case ZPF_EXTERNAL_TEXT_KEEP:
    return ZPF_TEXT("Keep Recovery");
  case ZPF_EXTERNAL_TEXT_DIFF_TITLE:
    return ZPF_TEXT("External Diff files");
  case ZPF_EXTERNAL_TEXT_DIFF_NOTICE:
    return ZPF_TEXT(
        "Close both files in the external application before continuing. Finished Using Files removes unchanged extracted copies. Changes are never written back to archives. Keep Recovery leaves all copies on disk. Filesystem originals are never removed.\n\n%1");
  case ZPF_EXTERNAL_TEXT_DIFF_FINISHED:
    return ZPF_TEXT("Finished Using Files");
  case ZPF_EXTERNAL_TEXT_MODIFIED_TITLE:
    return ZPF_TEXT("Modified Diff files");
  case ZPF_EXTERNAL_TEXT_MODIFIED:
    return ZPF_TEXT(
        "The external application modified an extracted file. Diff does not write changes back to archives. Keep Recovery preserves your changes. Discard Changes removes the extracted copies.\n\n%1");
  case ZPF_EXTERNAL_TEXT_DISCARD:
    return ZPF_TEXT("Discard Changes");
  case ZPF_EXTERNAL_TEXT_KEPT:
    return ZPF_TEXT("The copy was kept: %1");
  case ZPF_EXTERNAL_TEXT_SAVE_FAILED:
    return ZPF_TEXT("Cannot save the external-file notice preference. The notice will be shown next time.");
  case ZPF_EXTERNAL_TEXT_CANNOT_START:
    return ZPF_TEXT("Cannot start editor.");
  case ZPF_EXTERNAL_TEXT_NO_PROGRAM:
    return ZPF_TEXT("Choose the programs on the Editor page of Options.");
  case ZPF_EXTERNAL_TEXT_NO_PAIR:
    return ZPF_TEXT("Diff requires two selected items, or one item and a second panel.");
  case ZPF_EXTERNAL_TEXT_NOT_FILE:
    return ZPF_TEXT(
        "Only a file can be handed to another program; this item is a folder, a link or a special file");
  case ZPF_EXTERNAL_TEXT_UPDATE_TITLE:
    return ZPF_TEXT("Update archive");
  case ZPF_EXTERNAL_TEXT_UPDATE_QUESTION:
    return ZPF_TEXT("File '{0}' was modified.\nDo you want to update it in the archive?");
  case ZPF_EXTERNAL_TEXT_CANNOT_UPDATE:
    return ZPF_TEXT("Cannot update file\n'{0}'");
  case ZPF_EXTERNAL_TEXT_TOO_MANY:
    return ZPF_TEXT("Too many items");
  default:
    return nullptr;
  }
}

// At most limit bytes of text, cut at a whole UTF-8 sequence, invalid bytes
// shown as U+FFFD, and without the line ends that follow it.
std::string program_output(const char *text, size_t limit) {
  std::string out;
  if (!text)
    return out;
  const auto *p = reinterpret_cast<const unsigned char *>(text);
  const size_t size = std::strlen(text);
  for (size_t i = 0; i < size && out.size() < limit;) {
    const unsigned char c = p[i];
    size_t extra = c < 0x80                 ? 0
                   : c >= 0xC2 && c <= 0xDF ? 1
                   : c >= 0xE0 && c <= 0xEF ? 2
                   : c >= 0xF0 && c <= 0xF4 ? 3
                                            : 4;
    bool valid = extra < 4 && i + extra < size;
    for (size_t k = 1; valid && k <= extra; ++k)
      valid = i + k < size && (p[i + k] & 0xC0) == 0x80;
    if (valid && extra == 2) {
      const unsigned code = ((c & 0x0F) << 12) | ((p[i + 1] & 0x3F) << 6);
      valid = code >= 0x800 && (code < 0xD800 || code > 0xDFFF);
    } else if (valid && extra == 3) {
      const unsigned code = ((c & 0x07) << 18) | ((p[i + 1] & 0x3F) << 12);
      valid = code >= 0x10000 && code <= 0x10FFFF;
    }
    if (!valid) {
      if (out.size() + 3 > limit)
        break;
      out += "\xEF\xBF\xBD";
      ++i;
      continue;
    }
    if (out.size() + extra + 1 > limit)
      break;
    out.append(text + i, extra + 1);
    i += extra + 1;
  }
  while (!out.empty() &&
         (out.back() == '\n' || out.back() == '\r' || out.back() == ' ' || out.back() == '\t'))
    out.pop_back();
  return out;
}

} // namespace

extern "C" int64_t zpf_external_text(int64_t what, const char *argument, ZpfTextLookup lookup, void *user,
                                     char *text, int64_t cap) {
  const char *source = external_source(what);
  if (!source || cap < 0 || (!text && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    if (!std::strstr(source, "{0}"))
      return zpf::copyText(t(source, argument ? argument : ""), text, cap);
    // Upstream's own messages name their argument {0} (MyFormatNew): each is
    // replaced, the argument's own text left as it is.
    std::string said = t(source);
    const std::string fill = argument ? argument : "";
    for (size_t at = 0; (at = said.find("{0}", at)) != std::string::npos; at += fill.size())
      said.replace(at, 3, fill);
    return zpf::copyText(said, text, cap);
  });
}

extern "C" int64_t zpf_external_opener_text(const char *name, int64_t status, const char *output,
                                            ZpfTextLookup lookup, void *user, char *text, int64_t cap) {
  if (!name || cap < 0 || (!text && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string said = t(ZPF_TEXT("The program that opens files could not open %1"), name);
    const std::string written = program_output(output, 4096);
    said += "\n";
    said +=
        written.empty() ? t(ZPF_TEXT("It ended with status %1."), std::to_string(status).c_str()) : written;
    return zpf::copyText(said, text, cap);
  });
}

namespace {

// The arguments after a quoted program: words separated by spaces and tabs,
// as the Windows argument parser separates them (a line break is part of its
// word), double quotes grouping, \" and \\ standing for " and \.
void split_words(const char *command, std::vector<std::string> &words) {
  std::string word;
  bool quoted = false, started = false;
  for (const char *c = command; *c; ++c) {
    if (*c == '\\' && (c[1] == '"' || c[1] == '\\')) {
      word += *++c;
      started = true;
    } else if (*c == '"') {
      quoted = !quoted;
      started = true;
    } else if (!quoted && (*c == ' ' || *c == '\t')) {
      if (started)
        words.push_back(word);
      word.clear();
      started = false;
    } else {
      word += *c;
      started = true;
    }
  }
  // An unmatched quote runs to the end, as the Windows argument parser reads it.
  if (started)
    words.push_back(word);
}

// Upstream's SplitCmdLineSmart (PanelItemOpen.cpp): the text trimmed of
// spaces, tabs and line feeds; a leading double-quoted string, closed by a
// quote that ends the text or is followed by a space, is the program and the
// rest its arguments; otherwise the whole text is the program, spaces and
// quotes included. Windows hands the arguments to the program to parse; here
// they are split into its argv.
std::vector<std::string> split(const char *command) {
  std::vector<std::string> words;
  const auto blank = [](char c) {
    return c == ' ' || c == '\t' || c == '\n';
  };
  const char *begin = command, *end = command + std::strlen(command);
  while (begin < end && blank(*begin))
    ++begin;
  while (end > begin && blank(end[-1]))
    --end;
  if (begin == end)
    return words;
  const std::string program(begin, end);
  const size_t close = program.size() >= 2 && program[0] == '"' ? program.find('"', 1) : std::string::npos;
  if (close == std::string::npos || (close + 1 != program.size() && program[close + 1] != ' ')) {
    words.push_back(program);
    return words;
  }
  words.push_back(program.substr(1, close - 1));
  split_words(program.c_str() + close + 1, words);
  return words;
}

int64_t give_words(const std::vector<std::string> &words, char *out, int64_t cap, int64_t *count) {
  size_t needed = 0;
  for (const auto &word : words)
    needed += word.size() + 1;
  *count = static_cast<int64_t>(words.size());
  if (out && cap >= static_cast<int64_t>(needed)) {
    char *at = out;
    for (const auto &word : words) {
      std::memcpy(at, word.c_str(), word.size() + 1);
      at += word.size() + 1;
    }
  }
  return static_cast<int64_t>(needed);
}

bool executable_file(const std::string &path) {
  struct stat st{};
  return !zpf::os::stat(path.c_str(), &st) && S_ISREG(st.st_mode) && !zpf::os::access(path.c_str(), X_OK);
}

std::string find_program(const std::string &word, const char *search) {
  if (word.empty())
    return {};
  if (word[0] == '/')
    return word;
  if (word.find('/') != std::string::npos)
    return {};
  const std::string folders = search ? search : "";
  size_t start = 0;
  for (;;) {
    const size_t end = folders.find(':', start);
    const std::string folder =
        folders.substr(start, end == std::string::npos ? std::string::npos : end - start);
    // A relative folder of PATH would depend on the working folder.
    if (!folder.empty() && folder[0] == '/') {
      const std::string candidate = folder + (folder.back() == '/' ? "" : "/") + word;
      if (executable_file(candidate))
        return candidate;
    }
    if (end == std::string::npos)
      return {};
    start = end + 1;
  }
}

#ifndef __APPLE__
// Each desktop's own text editor first, then the others' (XDG_CURRENT_DESKTOP
// names; upstream's default is Notepad, which every Windows has).
std::string default_editor(const char *desktop, const char *search) {
  static const struct {
    const char *desktop;
    const char *editors[3];
  } table[] = {
      {"KDE", {"kwrite", "kate", nullptr}},      {"GNOME", {"gnome-text-editor", "gedit", nullptr}},
      {"XFCE", {"mousepad", nullptr, nullptr}},  {"MATE", {"pluma", nullptr, nullptr}},
      {"X-Cinnamon", {"xed", nullptr, nullptr}}, {"LXQt", {"featherpad", nullptr, nullptr}},
  };
  std::vector<std::string> order;
  const std::string current = desktop ? desktop : "";
  size_t start = 0;
  while (start <= current.size()) {
    const size_t end = current.find(':', start);
    const std::string part =
        current.substr(start, end == std::string::npos ? std::string::npos : end - start);
    for (const auto &row : table)
      if (!strcasecmp(part.c_str(), row.desktop) ||
          (!strcasecmp(part.c_str(), "Cinnamon") && !std::strcmp(row.desktop, "X-Cinnamon")))
        for (const char *editor : row.editors)
          if (editor)
            order.push_back(editor);
    if (end == std::string::npos)
      break;
    start = end + 1;
  }
  for (const auto &row : table)
    for (const char *editor : row.editors)
      if (editor)
        order.push_back(editor);
  for (const auto &editor : order) {
    const std::string found = find_program(editor, search);
    if (!found.empty())
      return found;
  }
  return {};
}
#endif

} // namespace

extern "C" int64_t zpf_command_split(const char *command, char *out, int64_t cap, int64_t *count) {
  if (count)
    *count = 0;
  if (!command || !count || cap < 0 || (!out && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return give_words(split(command), out, cap, count); });
}

extern "C" int64_t zpf_command_program(const char *word, const char *search, char *out, int64_t cap) {
  if (!word || cap < 0 || (!out && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // One found that is not an executable regular file, through links (any
    // failure to tell), cannot start: it is as one not found.
    const std::string found = find_program(word, search);
    if (found.empty() || !executable_file(found))
      return ZPFM_ERR_NOT_FOUND;
    return zpf::copyText(found, out, cap);
  });
}

extern "C" int64_t zpf_command_browse_start(const char *command, const char *search, char *out, int64_t cap) {
  if (!command || cap < 0 || (!out && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As upstream hands its dialog the program's text: the word itself when
    // it names none found.
    const auto words = split(command);
    const std::string found = words.empty() ? std::string() : find_program(words[0], search);
    return zpf::copyText(found.empty() && !words.empty() ? words[0] : found, out, cap);
  });
}

extern "C" int64_t zpf_command_browse_chosen(const char *path, char *out, int64_t cap) {
  if (!path || cap < 0 || (!out && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string text = path;
    const size_t from = text.find_first_not_of(" \t\n");
    const size_t to = text.find_last_not_of(" \t\n");
    return zpf::copyText(from == std::string::npos ? std::string() : text.substr(from, to - from + 1), out,
                         cap);
  });
}

extern "C" int64_t zpf_command_read(int64_t which, const char *desktop, const char *search, char *out,
                                    int64_t cap, int64_t *count) {
  if (count)
    *count = 0;
  if (which < 0 || which > 2 || !count || cap < 0 || (!out && cap))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::vector<std::string> words;
    AString value;
    const char *key = which == 0 ? "FM/Viewer" : which == 1 ? "FM/Editor" : "FM/Diff";
    const int read = NZpfm::NKv::Read_String(key, value);
    if (read < 0) {
      // A store that cannot be read gives the default, as upstream's registry
      // reads do; no memory or descriptor free keeps its reason.
      const int64_t kept = NZpfm::NKv::DefaultResult(NZpfm::NKv::Result(read));
      if (kept != ZPFM_ERR_DATA)
        return kept;
    } else if (read == 0 &&
               zpf::valid_utf8(reinterpret_cast<const unsigned char *>(value.Ptr()), value.Len())) {
      // A value that is not text cannot be read either: the default.
      words = split(value.Ptr());
    }
    if (words.empty() && which != 2) {
#ifdef __APPLE__
      (void)desktop;
      (void)search;
      words = {"/usr/bin/open", "-a", "TextEdit"};
#else
      const std::string editor = default_editor(desktop, search);
      if (editor.empty())
        return ZPFM_ERR_NOT_FOUND;
      words = {editor};
#endif
    }
    return give_words(words, out, cap, count);
  });
}

extern "C" int64_t zpf_diff_pair(int64_t count, const char *const *names, int64_t flat, int64_t other_count,
                                 const char *const *other_names, int64_t other_flat, int64_t *second_panel,
                                 char *second, int64_t cap) {
  if (!second_panel || cap < 0 || (!second && cap) || count < 0 || (count && !names) ||
      (other_count > 0 && !other_names))
    return ZPFM_ERR_INVALID_ARG;
  *second_panel = 0;
  for (int64_t i = 0; i < count && i < 2; ++i)
    if (!names[i])
      return ZPFM_ERR_INVALID_ARG;
  if (count == 2)
    return zpf::copyText(names[1], std::strlen(names[1]), second, cap);
  if (count != 1 || other_count < 0)
    return ZPFM_ERR_NOT_FOUND;
  *second_panel = 1;
  if (other_count == 1) {
    if (!other_names[0])
      return ZPFM_ERR_INVALID_ARG;
    return zpf::copyText(other_names[0], std::strlen(other_names[0]), second, cap);
  }
  // The same relative name in the other panel's folder; only its last
  // component when this panel alone is in Flat View.
  const char *name = names[0];
  if (flat && !other_flat)
    if (const char *slash = std::strrchr(name, '/'))
      name = slash + 1;
  return zpf::copyText(name, std::strlen(name), second, cap);
}

extern "C" int64_t zpf_attachment_quarantine(const char *directory, const char *const *names, int64_t count,
                                             char *value, int64_t capacity, char *failed,
                                             int64_t failed_capacity, int64_t *error,
                                             int64_t (*cancel)(void *), void *cancel_data) {
  return zpf::entry([&]() -> int64_t {
    if (!directory || (!names && count) || count < 0 || capacity < 0 || (!value && capacity) ||
        failed_capacity < 0 || (!failed && failed_capacity) || !error)
      return ZPFM_ERR_INVALID_ARG;
    *error = 0;
    if (failed && failed_capacity)
      failed[0] = 0;
#ifdef __APPLE__
    std::string base = directory;
    if (base.empty() || base.back() != '/')
      base += '/';
    for (int64_t i = 0; i < count; ++i) {
      if (!names[i] || !*names[i])
        return ZPFM_ERR_INVALID_ARG;
      // Depth first, in each folder's order, without recursion: a tree may be
      // deeper than a stack frame per level allows.
      std::vector<std::string> pending{base + names[i]};
      while (!pending.empty()) {
        // A large tree or a slow mount is read under the operation's
        // window: its Cancel ends the walk between entries.
        if (cancel && cancel(cancel_data))
          return ZPFM_ERR_ABORTED;
        const std::string here = std::move(pending.back());
        pending.pop_back();
        auto fail = [&](int why) {
          zpf::copyText(here, failed, failed_capacity);
          *error = why;
          return zpf::read_result(why);
        };
        std::string found;
        if (!zpf::quarantine_read_path(here.c_str(), found)) {
          if (errno == ENOENT) // an input that has gone carries none
            continue;
          return fail(errno);
        }
        if (!found.empty())
          return zpf::copyText(zpf::quarantine_for_contents(found), value, capacity);
        struct stat st{};
        if (zpf::os::lstat(here.c_str(), &st)) {
          if (errno == ENOENT)
            continue;
          return fail(errno);
        }
        if (!S_ISDIR(st.st_mode))
          continue;
        std::vector<std::string> inside;
        if (const int why = zpf::list_names(here.c_str(), inside))
          return fail(why);
        for (auto name = inside.rbegin(); name != inside.rend(); ++name)
          pending.push_back(here + "/" + *name);
      }
    }
#else
    (void)cancel;
    (void)cancel_data;
#endif
    return zpf::copyText("", 0, value, capacity);
  });
}

extern "C" int64_t zpf_attachment_quarantine_mark(const char *path, const char *value, int64_t *error) {
  return zpf::entry([&]() -> int64_t {
    if (!path || !value || !error)
      return ZPFM_ERR_INVALID_ARG;
    *error = 0;
    if (!*value || zpf::quarantine_write_path(path, value))
      return ZPFM_OK;
    if (errno == ENOTSUP)
      return ZPFM_OK;
    *error = errno;
    return zpf::write_result(errno);
  });
}
