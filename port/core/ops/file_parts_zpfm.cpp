// Portable PanelSplitFile.cpp semantics. No toolkit or archive dependencies.
#include "../os/os_edge.hpp"
#include "../../abi/zpfm.h"
#include "../../abi/parts/zpfm_file_parts.h"
#include "io_buffer.hpp"
#include "operation_end.hpp"
#include "../os/quarantine.hpp"
#include "../os/system_result.hpp"
#include "../os/ustring_text.hpp"
#include "../../../vendor/7zip/CPP/7zip/Archive/Common/MultiStream.h"
#include "../models/text.hpp"
#include "../models/volume_sizes.hpp"
#include <filesystem>
#include <vector>
#include <string>
#include <limits>
#include <algorithm>
#include <fcntl.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>
#include <cerrno>
namespace {
namespace fs = std::filesystem;
// Inputs are read only as regular files, as Test reads them: a symbolic link
// is not followed, and it or a special file is refused as not a regular file;
// a loop of links on the way to it says so. The descriptor, or -1 with the
// reason in *reason.
int openInput(const fs::path &path, int64_t *reason) {
  const int fd =
      zpf::os::open(path.c_str(), O_RDONLY | O_NOFOLLOW | O_NONBLOCK | O_CLOEXEC); // a FIFO never blocks
  struct stat st{};
  if (fd < 0) {
    const int error = errno;
    *reason = error == ELOOP && !zpf::os::lstat(path.c_str(), &st) && S_ISLNK(st.st_mode)
                  ? ZPFM_ERR_NOT_REGULAR
                  : zpf::read_result(error);
    return -1;
  }
  if (fstat(fd, &st) || !S_ISREG(st.st_mode)) {
    *reason = st.st_mode ? ZPFM_ERR_NOT_REGULAR : zpf::read_result();
    close(fd);
    return -1;
  }
  return fd;
}
struct FD {
  int n;
  explicit FD(int v) : n(v) {}
  ~FD() {
    if (n >= 0)
      close(n);
  }
  bool finish() {
    int fd = n;
    n = -1;
    return close(fd) == 0;
  }
};
std::string next(std::string s) {
  for (size_t i = s.size(); i;) {
    --i;
    if (s[i] != '9') {
      ++s[i];
      return s;
    }
    s[i] = '0';
  }
  return "1" + s;
}
// Upstream's CSplitVolName::ParseName (Archive/Common/MultiStream.h), as
// 7zFM's Combine takes the file: 7-Zip's name.001 (digits after a dot, the
// last 0 or 1 after any zeros: name.000, name.00, name.01 too) or Linux
// split's xaa and name.aa; seq then makes each part's name.
bool firstPart(const std::string &name, CSplitVolName &seq) {
  seq.Name = zpf::wide(name);
  // ZPF: upstream reads IsComplicated before it is set: false, as a first
  // part that is not there has no longer suffix to look for.
  seq.IsComplicated = false;
  return seq.ParseName();
}
// The combined file's name (Generate_SubName): the parts' unchanged part less
// one dot at its end, "file" when nothing is left.
std::string combinedName(const CSplitVolName &seq) {
  UString name;
  seq.Generate_SubName(name);
  return zpf::utf8(name);
}
// The combined file's name for a first part's name, or false.
bool combinedName(const std::string &name, std::string &out) {
  CSplitVolName seq;
  if (!firstPart(name, seq))
    return false;
  out = combinedName(seq);
  return true;
}
// What one Split or Combine does.
struct Plan {
  std::vector<uint64_t> sizes;  // Split: the volume sizes
  std::vector<fs::path> inputs; // Combine: the parts, in order
  std::string outName;          // the volumes' base name, or the combined file's name
  uint64_t length = 0, count = 0;
  fs::path failed; // the file a negative result concerns, which the run names
};
// The checks upstream makes before its progress window, in its order.
// Returns ZPFM_OK, a ZPF_PARTS_* reason or a negative result. A file that
// cannot be examined is not taken for one that is not there, as upstream's
// Find takes it: the check stops with its reason, the file in p.failed
// (DIVERGENCES.md, "more detail").
int64_t plan(const char *source, const char *text, Plan &p) {
  const fs::path src = fs::u8path(source);
  struct stat st{};
  if (text) {
    if (!zpf::volumeSizes(text, p.sizes) || p.sizes.empty())
      return ZPF_PARTS_SIZE_INCORRECT;
    const auto source_is = zpf::os::presence(src, true, &st);
    if (source_is.kind == zpf::os::Presence::Failed) {
      p.failed = src;
      return zpf::read_result(source_is.error);
    }
    if (source_is.kind == zpf::os::Presence::Absent || !S_ISREG(st.st_mode))
      return ZPF_PARTS_NOT_FOUND;
    p.length = uint64_t(st.st_size);
    if (p.length <= p.sizes.front())
      return ZPF_PARTS_NOT_SMALLER;
    uint64_t remaining = p.length;
    for (auto v : p.sizes) {
      ++p.count;
      if (remaining <= v) {
        remaining = 0;
        break;
      }
      remaining -= v;
    }
    if (remaining)
      p.count += (remaining - 1) / p.sizes.back() + 1;
    p.outName = src.filename().string();
  } else {
    // 7zFM's Combine: each part's name as CSplitVolName makes it; where
    // Linux split's longer suffix may follow (after xyz, or 89), a name not
    // there is looked for again with it, as upstream looks.
    CSplitVolName seq;
    if (!firstPart(src.filename().string(), seq))
      return ZPF_PARTS_NOT_SPLIT;
    int64_t failure = ZPFM_OK;
    // The entry itself, as upstream's Find examines it: nothing there or a
    // folder is no part; a link (one leading nowhere too) or a special file
    // is a part, which the run refuses and names before writing. 1 for a
    // part, 0 for none, -1 when it cannot be examined (failure set).
    const auto examine = [&](fs::path &path) {
      seq.GenerateName();
      path = src.parent_path() / fs::u8path(zpf::utf8(seq.Name));
      const auto part = zpf::os::presence(path, false, &st);
      if (part.kind == zpf::os::Presence::Failed) {
        p.failed = path; // not the end of the parts: why it cannot be read
        failure = zpf::read_result(part.error);
        return -1;
      }
      return part.kind == zpf::os::Presence::Absent || S_ISDIR(st.st_mode) ? 0 : 1;
    };
    for (;;) {
      fs::path path;
      int found = examine(path);
      if (!found && seq.IsComplicated) {
        seq.AddPostfix_2Chars();
        found = examine(path);
      }
      if (found < 0)
        return failure;
      if (!found)
        break;
      const auto size = uint64_t(st.st_size);
      if (size > uint64_t(INT64_MAX) - p.length)
        return ZPFM_ERR_INVALID_ARG;
      p.length += size;
      p.inputs.push_back(path);
      if (!seq.GetNextName())
        break;
    }
    p.count = p.inputs.size();
    // As upstream: one part found, then no data (no part found at all too).
    if (p.count == 1)
      return ZPF_PARTS_ONE_PART;
    if (!p.length)
      return ZPF_PARTS_NO_DATA;
    p.outName = combinedName(seq);
  }
  if (p.length > INT64_MAX || p.count > INT64_MAX)
    return ZPFM_ERR_INVALID_ARG;
  return ZPFM_OK;
}
struct Run {
  const ZpfmReadCallbacks *read;
  int64_t (*event)(void *, int64_t, const char *, int64_t);
  int64_t total = 0, done = 0;
  // The volumes or parts in all, and those done, as upstream's window counts
  // them (Set_NumFilesTotal, Set_NumFilesCur).
  int64_t filesTotal = 0, files = 0;
  bool cancelled() {
    return read && read->progress && read->progress(read->user, filesTotal, total, files, done) != 0;
  }
  // Names the file a failure concerns, as upstream's AddErrorPath does, and
  // gives the failure's reason.
  int64_t fail(const fs::path &path, int64_t result) {
    if (event)
      event(read ? read->user : nullptr, ZPFM_UPDATE_ERROR, path.c_str(), result);
    return result;
  }
  // The volume or part the run is at, as upstream's progress window names it
  // (PanelSplitFile.cpp Set_FilePath); false to stop.
  bool at(const fs::path &path) {
    return !event || event(read ? read->user : nullptr, ZPFM_UPDATE_ITEM, path.c_str(), ZPFM_STEP_PATH) == 0;
  }
  // A source whose quarantine cannot be read stops the run (quarantine.hpp).
  int64_t unmarked(const fs::path &path, int error) {
    const auto result = zpf::read_result(error);
    if (event)
      event(read ? read->user : nullptr, ZPFM_UPDATE_MESSAGE,
            zpf::quarantine_failure_text(error, path.string()).c_str(), result);
    return result;
  }
};
// The file a run is writing. When the run stops on a failure or a cancel it
// is incomplete and is removed: a volume no set can use, or a combined file
// that is not the original. Only the file this run made is removed, never
// one that took its name meanwhile; completed files stay. Its name is held as
// the system's bytes, made before the file is: nothing between making the
// file and tracking it, nor its removal, allocates.
struct Incomplete {
  fs::path path;      // the text a report names
  std::string native; // the system's bytes, which make and remove the file
  struct stat made{};
  bool armed = false;
  // Before the file is made. Throws std::bad_alloc.
  void prepare(const fs::path &file) {
    path = file;
    native = zpf::os::native(file.string());
  }
  // The file just made on fd; false, errno set, when its identity cannot be
  // read: it cannot be told from another file and is not removed.
  bool track(int fd) {
    armed = !fstat(fd, &made);
    return armed;
  }
  void complete() { armed = false; }
  // Removes the file, if made and not completed: 0, or errno when it may
  // still be there.
  int remove() noexcept {
    if (!armed)
      return 0;
    armed = false;
    struct stat now{};
    if (zpf::os::lstat_native(native.c_str(), &now))
      return errno == ENOENT ? 0 : errno;
    if (now.st_dev != made.st_dev || now.st_ino != made.st_ino)
      return 0;
    return zpf::os::unlink_native(native.c_str()) && errno != ENOENT ? errno : 0;
  }
  // A fallback for an exception, which the run's result reports.
  ~Incomplete() { remove(); }
};
// Whether length bytes can be written in dir; true when it cannot be told.
bool fits(const fs::path &dir, uint64_t length) {
  struct statvfs info{};
  if (zpf::os::statvfs(dir.c_str(), &info))
    return true;
  const uint64_t unit = info.f_frsize ? info.f_frsize : info.f_bsize;
  const uint64_t blocks = info.f_bavail;
  return !unit || blocks >= (length + unit - 1) / unit;
}
// Upstream's CThreadSplit and CThreadCombine: each input is read to its end,
// and a volume is made once it has data. Output that cannot fit in the
// destination is refused first, naming the folder, before anything is written.
// The file being written is tracked in incomplete, which the caller removes.
int64_t execute(const Plan &p, const fs::path &src, const fs::path &dst, Run &r, Incomplete &incomplete) {
  if (!fits(dst, p.length))
    return r.fail(dst, ZPFM_ERR_NO_SPACE);
  zpf::IoBuffer buffer;
  auto readSome = [&](int in, uint64_t limit) {
    for (;;) {
      auto got = read(in, buffer.data(), std::min<uint64_t>(zpf::IoBuffer::size(), limit));
      if (got >= 0 || errno != EINTR)
        return got;
    }
  };
  auto writeAll = [&](int out, ssize_t size) {
    ssize_t pos = 0;
    while (pos < size) {
      auto put = write(out, buffer.data() + pos, size - pos);
      if (put < 0 && errno == EINTR)
        continue;
      if (put <= 0) {
        if (!put)
          errno = EIO;
        return false;
      }
      pos += put;
    }
    return true;
  };
  if (!p.sizes.empty()) {
    int64_t reason = ZPFM_OK;
    FD in(openInput(src, &reason));
    if (in.n < 0)
      return r.fail(src, reason);
    // Every part keeps the source file's quarantine value.
    std::string quarantine;
    if (!zpf::quarantine_read_fd(in.n, quarantine))
      return r.unmarked(src, errno);
    std::string digits(std::max<size_t>(3, std::to_string(p.count).size()), '0');
    FD out(-1);
    fs::path path;
    uint64_t written = 0;
    size_t volume = 0;
    for (;;) {
      if (r.cancelled())
        return ZPFM_ERR_ABORTED;
      const auto size = p.sizes[std::min(volume, p.sizes.size() - 1)];
      const auto got = readSome(in.n, size - written);
      if (got < 0)
        return r.fail(src, zpf::read_result());
      if (!got)
        break;
      if (out.n < 0) {
        digits = next(digits);
        path = dst / fs::u8path(p.outName + "." + digits);
        if (!r.at(path))
          return ZPFM_ERR_ABORTED;
        incomplete.prepare(path);
        out.n =
            zpf::os::open_native(incomplete.native.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666);
        if (out.n < 0)
          return r.fail(path, zpf::write_result());
        if (!incomplete.track(out.n))
          return r.fail(path, zpf::read_result());
        if (!zpf::quarantine_write_fd(out.n, quarantine))
          return r.fail(path, zpf::write_result());
      }
      if (!writeAll(out.n, got))
        return r.fail(path, zpf::write_result());
      written += got;
      r.done += got;
      // A volume counts once it has its size, as upstream counts it: a
      // last volume shorter than its size is never counted.
      if (written == size) {
        if (!out.finish())
          return r.fail(path, zpf::write_result());
        incomplete.complete();
        written = 0;
        ++volume;
        ++r.files;
      }
    }
    if (out.n >= 0 && !out.finish())
      return r.fail(path, zpf::write_result());
    incomplete.complete();
  } else {
    // A part that is not a regular file stops Combine before anything is written.
    for (auto &part : p.inputs) {
      struct stat st{};
      if (zpf::os::lstat(part.c_str(), &st))
        return r.fail(part, zpf::read_result());
      if (!S_ISREG(st.st_mode))
        return r.fail(part, ZPFM_ERR_NOT_REGULAR);
    }
    const auto path = dst / fs::u8path(p.outName);
    incomplete.prepare(path);
    FD out(zpf::os::open_native(incomplete.native.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0666));
    if (out.n < 0)
      return r.fail(path, zpf::write_result());
    if (!incomplete.track(out.n))
      return r.fail(path, zpf::read_result());
    // A combined file keeps the first quarantined part's value.
    bool marked = false;
    for (size_t i = 0; i < p.inputs.size(); ++i) {
      const auto &part = p.inputs[i];
      // Each part counted and named before it is opened, as upstream's
      // CThreadCombine: the count is of the parts before it.
      r.files = int64_t(i);
      if (!r.at(part))
        return ZPFM_ERR_ABORTED;
      int64_t reason = ZPFM_OK;
      FD in(openInput(part, &reason));
      if (in.n < 0)
        return r.fail(part, reason);
      std::string quarantine;
      if (!marked && !zpf::quarantine_read_fd(in.n, quarantine))
        return r.unmarked(part, errno);
      if (!quarantine.empty()) {
        if (!zpf::quarantine_write_fd(out.n, quarantine))
          return r.fail(path, zpf::write_result());
        marked = true;
      }
      for (;;) {
        if (r.cancelled())
          return ZPFM_ERR_ABORTED;
        const auto got = readSome(in.n, zpf::IoBuffer::size());
        if (got < 0)
          return r.fail(part, zpf::read_result());
        if (!got)
          break;
        if (!writeAll(out.n, got))
          return r.fail(path, zpf::write_result());
        r.done += got;
      }
    }
    if (!out.finish())
      return r.fail(path, zpf::write_result());
    incomplete.complete();
  }
  return r.cancelled() ? ZPFM_ERR_ABORTED : ZPFM_OK;
}
} // namespace
extern "C" int64_t zpf_file_parts_abi_version(void) {
  return ZPF_FILE_PARTS_ABI_VERSION;
}
extern "C" int64_t zpf_file_parts_check(const char *source, const char *sizes, const char *destination,
                                        int64_t *count, int64_t *total) {
  if (!source || !*source || !count || !total || (destination && !*destination))
    return ZPFM_ERR_INVALID_ARG;
  *count = 0;
  *total = 0;
  return zpf::entry([&]() -> int64_t {
    Plan p;
    const auto checked = plan(source, sizes, p);
    if (checked)
      return checked;
    *count = int64_t(p.count);
    *total = int64_t(p.length);
    if (!sizes && destination) {
      const auto output = zpf::os::presence(fs::u8path(destination) / fs::u8path(p.outName), false);
      if (output.kind == zpf::os::Presence::There)
        return ZPF_PARTS_OUTPUT_EXISTS;
      if (output.kind == zpf::os::Presence::Failed)
        return zpf::read_result(output.error);
    }
    return ZPFM_OK;
  });
}
extern "C" int64_t zpf_file_parts_output(const char *source, const char *destination, char *out,
                                         int64_t capacity) {
  if (!source || !destination || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string name;
    if (!combinedName(fs::u8path(source).filename().string(), name))
      return ZPF_PARTS_NOT_SPLIT;
    return zpf::copyText((fs::u8path(destination) / fs::u8path(name)).string(), out, capacity);
  });
}
extern "C" int64_t zpf_file_parts_text(int64_t what, const char *source, const char *destination,
                                       int64_t value, ZpfTextLookup lookup, void *user, char *out,
                                       int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || what == ZPFM_OK)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const auto with = [&](const char *source, const std::string &value) {
      std::string text = t(source);
      const auto at = text.find("{0}");
      if (at != std::string::npos)
        text.replace(at, 3, value);
      return text;
    };
    std::string text;
    switch (what) {
    case ZPF_PARTS_SIZE_INCORRECT:
      text = t(ZPF_TEXT("Incorrect volume size"));
      break;
    case ZPF_PARTS_NOT_FOUND:
      text = t(ZPF_TEXT("Cannot find file"));
      break;
    case ZPF_PARTS_NOT_SMALLER:
      text = t(ZPF_TEXT("Volume size must be smaller than size of original file"));
      break;
    case ZPF_PARTS_NOT_SPLIT:
      text = t(ZPF_TEXT("Cannot detect file as split file"));
      break;
    case ZPF_PARTS_ONE_PART:
      text = t(ZPF_TEXT("Cannot find more than one part of split file"));
      break;
    case ZPF_PARTS_NO_DATA:
      text = t(ZPF_TEXT("No data"));
      break;
    case ZPF_PARTS_OUTPUT_EXISTS: {
      if (!source || !destination)
        return ZPFM_ERR_INVALID_ARG;
      std::string name;
      if (!combinedName(fs::u8path(source).filename().string(), name))
        return ZPF_PARTS_NOT_SPLIT;
      text =
          with(ZPF_TEXT("File {0} is already exist"), (fs::u8path(destination) / fs::u8path(name)).string());
      break;
    }
    case ZPF_PARTS_TEXT_INFO: {
      // As upstream's: the combined file's name, then AddValuePair2 and
      // AddInfoFileName.
      if (!source)
        return ZPFM_ERR_INVALID_ARG;
      Plan p;
      if (const auto checked = plan(source, nullptr, p))
        return checked > 0 ? ZPFM_ERR_INVALID_ARG : checked;
      text = p.outName + "\n\n" + t(ZPF_TEXT("Files")) + ": " + zpf::grouped(p.count) + "    ( " +
             with(ZPF_TEXT("{0} bytes"), zpf::grouped(p.length)) + " )\n\n";
      std::string folder = fs::u8path(source).parent_path().string();
      if (folder.empty() || folder.back() != '/')
        folder += '/';
      text += folder;
      size_t i = 0;
      for (; i < p.inputs.size() && i < 2; ++i)
        text += "\n  " + p.inputs[i].filename().string();
      if (i != p.inputs.size()) {
        if (i + 1 != p.inputs.size())
          text += "\n  ...";
        text += "\n  " + p.inputs.back().filename().string();
      }
      break;
    }
    case ZPF_PARTS_TEXT_CONFIRM:
      text = with(ZPF_TEXT("Are you sure you want to split file into {0} volumes?"), std::to_string(value));
      break;
    case ZPF_PARTS_TEXT_FOLDER: {
      if (!destination || value >= 0)
        return ZPFM_ERR_INVALID_ARG;
      // Named with its '/', as upstream names it after NormalizeDirPathPrefix.
      std::string folder = destination;
      if (folder.empty() || folder.back() != '/')
        folder += '/';
      text = with(ZPF_TEXT("Cannot create folder '{0}'"), folder) + "\n" + t(zpfm_strerror(value));
      break;
    }
    case ZPF_PARTS_TEXT_SPLIT_TITLE:
    case ZPF_PARTS_TEXT_COMBINE_TITLE:
      if (!source)
        return ZPFM_ERR_INVALID_ARG;
      text = (what == ZPF_PARTS_TEXT_SPLIT_TITLE ? t(ZPF_TEXT("Split File")) : t(ZPF_TEXT("Combine Files"))) +
             " " + source;
      break;
    default:
      if (what >= 0)
        return ZPFM_ERR_INVALID_ARG;
      text = t(zpfm_strerror(what));
    }
    return zpf::copyText(text, out, capacity);
  });
}
extern "C" int64_t zpf_file_parts_run(const char *source, const char *sizes, const char *destination,
                                      const ZpfmUpdateCallbacks *cb, int64_t *count, int64_t *total) {
  if (!source || !*source || !destination || !*destination || !count || !total ||
      (cb && (cb->struct_size != int64_t(sizeof(ZpfmUpdateCallbacks)) ||
              cb->read.struct_size != int64_t(sizeof(ZpfmReadCallbacks)))))
    return ZPFM_ERR_INVALID_ARG;
  *count = 0;
  *total = 0;
  const zpf::OperationEnd end(cb);
  return end(zpf::entry([&]() -> int64_t {
    try {
      Plan p;
      const auto checked = plan(source, sizes, p);
      if (checked < 0 && !p.failed.empty())
        return Run{cb ? &cb->read : nullptr, cb ? cb->event : nullptr}.fail(p.failed, checked);
      if (checked)
        return checked > 0 ? ZPFM_ERR_INVALID_ARG : checked;
      // As upstream's CApp::Split, once its question has been answered (the
      // plan's): 2^29 volumes or more are refused.
      if (sizes && p.count >= zpf::kTooManyVolumes)
        return ZPFM_ERR_INVALID_ARG;
      *count = int64_t(p.count);
      *total = int64_t(p.length);
      Run r{cb ? &cb->read : nullptr, cb ? cb->event : nullptr, *total};
      r.filesTotal = *count;
      if (r.cancelled())
        return ZPFM_ERR_ABORTED;
      const fs::path dst = fs::u8path(destination);
      std::error_code ec;
      zpf::os::create_directories(dst, ec);
      if (ec)
        return r.fail(dst, zpf::write_result(ec));
      Incomplete incomplete;
      const auto result = execute(p, fs::u8path(source), dst, r, incomplete);
      // After a failure or a cancel the file being written is removed; one
      // that stays is named with the reason, the run's result kept.
      if (const int error = incomplete.remove())
        r.fail(incomplete.path, zpf::write_result(error));
      return result;
    } catch (const fs::filesystem_error &e) {
      return zpf::system_result(e.code(), ZPFM_ERR_WRITE);
    }
  }));
}
