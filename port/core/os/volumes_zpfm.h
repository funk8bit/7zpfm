// Native mount discovery for the virtual Volumes folder. UI/toolkit independent.
#ifndef ZPF_VOLUMES_H
#define ZPF_VOLUMES_H
#include "os_edge.hpp"
#include <algorithm>
#include <istream>
#include <new>
#include <cerrno>
#include <filesystem>
#include <cstring>
#include <sys/stat.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <sys/mount.h>
#include <climits>
#else
#include <dirent.h>
#include <fcntl.h>
#include <sys/statvfs.h>
#include <sys/sysmacros.h>
#include <unistd.h>
#include <climits>
#endif
#include <cstdint>
#include <set>
#include <sstream>
#include <string>
#include <vector>
#include "native_io.hpp"

namespace zpf {
// Linux block-device evidence: -1 unknown, 0 fixed, 1 kernel-removable.
// Partitions inherit the parent block device flag. No guessing from /media,
// USB transport, filesystem type, or a device-mapper slave with mixed backing.
// Out of memory (ENOMEM from a call) throws, here and in removable_path:
// it is never taken for unknown.
inline int removable_device(const std::filesystem::path &device) {
  std::error_code ec;
  auto path = zpf::os::canonical(device, ec);
  zpf::os::ends_on_out_of_memory(ec);
  if (ec)
    return -1;
  for (int level = 0; level < 2; ++level) {
    std::string text;
    const bool read = zpf::read_whole_file((path / "removable").c_str(), text, 64);
    if (!read && errno == ENOMEM)
      throw std::bad_alloc();
    std::istringstream flag(read ? text : "");
    int value = -1;
    if (flag >> value) {
      flag >> std::ws;
      return flag.eof() && (value == 0 || value == 1) ? value : -1;
    }
    // A sysfs entry that cannot be read leaves it unknown, as one that is not there.
    const auto partition = zpf::os::presence(path / "partition", true);
    if (partition.kind == zpf::os::Presence::Failed && partition.error == ENOMEM)
      throw std::bad_alloc();
    if (partition.kind != zpf::os::Presence::There)
      break;
    path = path.parent_path();
  }
  return -1;
}
inline int removable_path(std::filesystem::path path) {
  struct stat st{};
  while (!path.empty() && zpf::os::stat(path.c_str(), &st) != 0) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    if (errno != ENOENT && errno != ENOTDIR)
      return -1;
    auto parent = path.parent_path();
    if (parent == path)
      return -1;
    path = parent;
  }
  if (path.empty())
    return -1;
#ifdef __APPLE__
  const auto native = path.native();
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(kCFAllocatorDefault,
                                                         reinterpret_cast<const UInt8 *>(native.data()),
                                                         native.size(), S_ISDIR(st.st_mode));
  if (!url)
    return -1;
  CFTypeRef value = nullptr;
  const bool ok = CFURLCopyResourcePropertyForKey(url, kCFURLVolumeIsRemovableKey, &value, nullptr);
  CFRelease(url);
  const int result = ok && value && CFGetTypeID(value) == CFBooleanGetTypeID()
                         ? (CFBooleanGetValue(static_cast<CFBooleanRef>(value)) ? 1 : 0)
                         : -1;
  if (value)
    CFRelease(value);
  return result;
#else
  return removable_device(std::filesystem::path("/sys/dev/block") /
                          (std::to_string(major(st.st_dev)) + ":" + std::to_string(minor(st.st_dev))));
#endif
}
// mountinfo escapes whitespace and backslashes as octal. Decode once only.
inline std::string mount_unescape(const std::string &s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '3' && s[i + 2] >= '0' &&
        s[i + 2] <= '7' && s[i + 3] >= '0' && s[i + 3] <= '7') {
      const char c = char((s[i + 1] - '0') * 64 + (s[i + 2] - '0') * 8 + s[i + 3] - '0');
      if (!c)
        return {}; // a filesystem identity cannot contain NUL
      out += c;
      i += 3;
    } else
      out += s[i];
  }
  return out;
}
// A stream catches what a read throws, running out of memory among it, and
// sets badbit: that is out of memory here, never a line to leave out.
inline void stream_intact(const std::istream &stream) {
  if (stream.bad())
    throw std::bad_alloc();
}
// A mounted volume as the mount table gives it: its mount point, its file
// system's type and its source (a device, a share). On macOS also the sizes
// the table keeps (getfsstat without waiting) and its flags.
struct VolumeRecord {
  std::string path, type, source;
  bool sized = false;
  uint64_t total = 0, free = 0, cluster = 0;
  uint64_t flags = 0;
};
// Network file systems: upstream's "Remote" drives.
inline bool remote_type(const std::string &type) {
  static const char *const remote[] = {"nfs",   "nfs4",  "cifs",       "smb3",           "smbfs",
                                       "9p",    "ceph",  "afs",        "davfs",          "webdav",
                                       "afpfs", "ncpfs", "fuse.sshfs", "fuse.curlftpfs", "fuse.rclone"};
  for (const char *name : remote)
    if (type == name)
      return true;
  return false;
}
// Whether a volume is a network one. Nothing at such a volume's path is
// read, a stat included: a server that stopped answering would hold the
// caller. The mount table alone says it is mounted.
inline bool remote_volume(const VolumeRecord &volume) {
#ifdef __APPLE__
  return !(volume.flags & MNT_LOCAL);
#else
  return remote_type(volume.type);
#endif
}
// Of mounts on one point the last, which covers the others; by path. No
// allocation fails quietly here (a sort with a buffer would sort without it).
inline void last_mounts(std::vector<VolumeRecord> &records) {
  std::vector<VolumeRecord> kept;
  std::set<std::string> seen;
  for (auto it = records.rbegin(); it != records.rend(); ++it)
    if (seen.insert(it->path).second)
      kept.push_back(std::move(*it));
  std::sort(kept.begin(), kept.end(),
            [](const VolumeRecord &a, const VolumeRecord &b) { return a.path < b.path; });
  records = std::move(kept);
}
inline std::vector<VolumeRecord> volume_records(std::istream &input) {
  std::vector<VolumeRecord> records = {{"/", "", ""}};
  std::string line;
  while (std::getline(input, line)) {
    std::istringstream row(line);
    std::string id, parent, device, root, mount, options, field, type, source;
    if (!(row >> id >> parent >> device >> root >> mount >> options)) {
      stream_intact(row);
      continue;
    }
    bool separator = false;
    while (row >> field)
      if (field == "-") {
        separator = true;
        break;
      }
    stream_intact(row);
    if (!separator || !(row >> type >> source >> options)) {
      stream_intact(row);
      continue;
    }
    // The table holds the system's bytes: a path is text (os_edge.hpp).
    mount = zpf::os::text(mount_unescape(mount));
    source = zpf::os::text(mount_unescape(source));
    if (mount.empty() || mount[0] != '/')
      continue;
    // Root is listed whatever its file system; a later mount on a point
    // covers an earlier one.
    if (mount == "/") {
      records.front().type = type;
      records.front().source = source;
      continue;
    }
    // Drives map to mounted block storage, network storage and user FUSE storage.
    // Pseudo-filesystems (proc, sysfs, tmpfs, cgroups, overlay, autofs, etc.)
    // are not volumes.
    const bool storage = source.compare(0, 5, "/dev/") == 0 || remote_type(type) || type == "fuse" ||
                         type.compare(0, 5, "fuse.") == 0 || type == "zfs";
    if (!storage || type == "devtmpfs" || type == "autofs" || type == "fuse.portal" || type == "fusectl")
      continue;
    records.push_back({mount, type, source});
  }
  stream_intact(input);
  last_mounts(records);
  return records;
}
inline std::vector<std::string> volume_paths(std::istream &input) {
  std::vector<std::string> paths;
  for (const auto &record : volume_records(input))
    paths.push_back(record.path);
  return paths;
}
// Caller sees failure rather than a fabricated root-only list.
inline bool mounted_volumes(std::vector<VolumeRecord> &volumes) {
#ifdef __APPLE__
  int count = ::getfsstat(nullptr, 0, MNT_NOWAIT);
  if (count < 0)
    return false;
  for (int retry = 0; retry < 4; ++retry) {
    std::vector<struct statfs> mounts(static_cast<size_t>(count) + 8);
    if (mounts.size() > INT_MAX / sizeof(struct statfs))
      return false;
    count = ::getfsstat(mounts.data(), static_cast<int>(mounts.size() * sizeof(struct statfs)), MNT_NOWAIT);
    if (count < 0)
      return false;
    if (static_cast<size_t>(count) == mounts.size())
      continue;
    std::vector<VolumeRecord> records = {{"/", "", ""}};
    for (int i = 0; i < count; ++i) {
      const auto &m = mounts[i];
      if ((m.f_flags & MNT_DONTBROWSE) && std::string(m.f_mntonname) != "/")
        continue;
      // The system's bytes: a path is text (os_edge.hpp).
      VolumeRecord record{zpf::os::text(m.f_mntonname), m.f_fstypename, zpf::os::text(m.f_mntfromname)};
      // The sizes the table keeps, as GetDiskFreeSpaceEx gives them: the
      // total and the free bytes, and the block as the cluster.
      record.sized = m.f_bsize > 0;
      record.total = uint64_t(m.f_blocks) * uint64_t(m.f_bsize);
      record.free = uint64_t(m.f_bfree) * uint64_t(m.f_bsize);
      record.cluster = uint64_t(m.f_bsize);
      record.flags = m.f_flags;
      if (record.path == "/") {
        records.front() = std::move(record);
        continue;
      }
      const std::string &type = record.type;
      const bool storage =
          record.source.rfind("/dev/", 0) == 0 || remote_type(type) || type == "osxfuse" || type == "macfuse";
      if (storage)
        records.push_back(std::move(record));
    }
    last_mounts(records);
    volumes = std::move(records);
    return true;
  }
  return false;
#else
  std::string text;
  if (!zpf::read_whole_file("/proc/self/mountinfo", text, size_t(64) << 20))
    return false;
  std::istringstream mounts(text);
  volumes = volume_records(mounts);
  return true;
#endif
}
inline bool mounted_volume_paths(std::vector<std::string> &paths) {
  std::vector<VolumeRecord> volumes;
  if (!mounted_volumes(volumes))
    return false;
  paths.clear();
  for (const auto &volume : volumes)
    paths.push_back(volume.path);
  return true;
}
// What 7zFM's drive list shows of a volume beyond its name (FSDrives.cpp
// LoadItems): its type, label, file system and sizes. Every volume listed is
// mounted, so removable ones are read too, where upstream leaves removable
// drives and CD-ROMs unread so as not to wait on a drive without media; a
// remote volume is not read beyond its type and file system, so that a
// server that stopped answering does not hold the window.
#ifdef __APPLE__
// A Core Foundation object its scope owns: released when the scope ends,
// an exception's way out included.
struct CfOwned {
  CFTypeRef object;
  explicit CfOwned(CFTypeRef owned = nullptr) : object(owned) {}
  CfOwned(const CfOwned &) = delete;
  CfOwned &operator=(const CfOwned &) = delete;
  ~CfOwned() {
    if (object)
      CFRelease(object);
  }
};
#endif
enum class VolumeKind {
  Unknown,
  Removable,
  Fixed,
  Remote,
  CdRom,
  RamDisk
};
struct VolumeDetails {
  VolumeKind kind = VolumeKind::Unknown;
  std::string label;
  bool sized = false;
  uint64_t total = 0, free = 0, cluster = 0;
  std::string file_system;
};
#ifndef __APPLE__
// udev's escapes in a link name (\x20 for a space).
inline std::string label_unescape(const std::string &s) {
  std::string out;
  auto hex = [](char c) {
    return c >= '0' && c <= '9'   ? c - '0'
           : c >= 'a' && c <= 'f' ? c - 'a' + 10
           : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                  : -1;
  };
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 3 < s.size() && s[i + 1] == 'x' && hex(s[i + 2]) >= 0 && hex(s[i + 3]) >= 0) {
      const char c = char(hex(s[i + 2]) * 16 + hex(s[i + 3]));
      if (!c)
        return {};
      out += c;
      i += 3;
    } else
      out += s[i];
  }
  return out;
}
// path resolved through its links (realpath), or empty when it cannot be;
// out of memory throws.
inline std::string resolved_path(const std::string &path) {
  std::string out;
  if (!zpf::os::realpath(path.c_str(), out))
    return out;
  if (errno == ENOMEM)
    throw std::bad_alloc();
  return {};
}
// The labels udev links in /dev/disk/by-label, by the device each names
// (resolved). None when the folder is not there; out of memory throws.
inline std::vector<std::pair<std::string, std::string>> volume_labels() {
  std::vector<std::pair<std::string, std::string>> labels;
  DIR *folder = zpf::os::opendir("/dev/disk/by-label");
  if (!folder) {
    if (errno == ENOMEM)
      throw std::bad_alloc();
    return labels;
  }
  struct Closer {
    DIR *d;
    ~Closer() { ::closedir(d); }
  } closer{folder};
  std::vector<std::string> names;
  if (zpf::os::read_names(folder, names) == ENOMEM)
    throw std::bad_alloc();
  for (const auto &name : names) {
    const std::string device = resolved_path("/dev/disk/by-label/" + name);
    // A label is the system's bytes, escaped by udev in the link's name.
    const std::string label = zpf::os::text(label_unescape(zpf::os::native(name)));
    if (!device.empty() && !label.empty())
      labels.emplace_back(device, label);
  }
  return labels;
}
// Whether a mounted volume's block device is removable, as the kernel flags it
// (a partition takes its disk's flag): 1, 0, or -1 unknown. The device is the
// mount's source when that is a block device (btrfs and FUSE mounts give the
// mount point an anonymous device), else the mount point's. Out of memory
// throws.
inline int removable_mount(const std::string &mount, const std::string &source) {
  struct stat st{};
  dev_t id = 0;
  // A call's ENOMEM is out of memory, whichever call; any other failure is unknown.
  const auto stats = [](const std::string &path, struct stat &out) {
    const auto there = zpf::os::presence(path.c_str(), true, &out);
    if (there.kind == zpf::os::Presence::Failed && there.error == ENOMEM)
      throw std::bad_alloc();
    return there.kind == zpf::os::Presence::There;
  };
  if (!source.empty() && stats(source, st) && S_ISBLK(st.st_mode))
    id = st.st_rdev;
  else if (stats(mount, st))
    id = st.st_dev;
  else
    return -1;
  std::string device =
      resolved_path("/sys/dev/block/" + std::to_string(major(id)) + ":" + std::to_string(minor(id)));
  for (int level = 0; !device.empty() && level < 2; ++level) {
    char flag[8] = {};
    const int fd = zpf::os::open((device + "/removable").c_str(), O_RDONLY | O_CLOEXEC);
    if (fd >= 0) {
      const ssize_t n = ::read(fd, flag, sizeof flag - 1);
      const int failed = n < 0 ? errno : 0;
      ::close(fd);
      if (failed == ENOMEM)
        throw std::bad_alloc();
      if (n >= 1 && (flag[0] == '0' || flag[0] == '1') && (n == 1 || flag[1] == '\n'))
        return flag[0] - '0';
      return -1;
    }
    if (errno == ENOMEM)
      throw std::bad_alloc();
    struct stat part{};
    if (!stats(device + "/partition", part))
      break;
    device = device.substr(0, device.rfind('/'));
  }
  return -1;
}
#endif
inline VolumeDetails volume_details(const VolumeRecord &volume,
                                    const std::vector<std::pair<std::string, std::string>> &labels) {
  VolumeDetails d;
#ifdef __APPLE__
  (void)labels;
  d.file_system = volume.type;
  const std::string &type = volume.type;
  if (remote_volume(volume)) {
    d.kind = VolumeKind::Remote;
    return d;
  }
  d.sized = volume.sized;
  d.total = volume.total;
  d.free = volume.free;
  d.cluster = volume.cluster;
  if (type == "cd9660" || type == "cddafs" || type == "udf")
    d.kind = VolumeKind::CdRom;
  else if ((volume.flags & MNT_REMOVABLE) || removable_path(volume.path) == 1)
    d.kind = VolumeKind::Removable;
  else
    d.kind = VolumeKind::Fixed;
  const CfOwned url(CFURLCreateFromFileSystemRepresentation(
      kCFAllocatorDefault, reinterpret_cast<const UInt8 *>(volume.path.data()), CFIndex(volume.path.size()),
      true));
  if (url.object) {
    CfOwned value;
    if (CFURLCopyResourcePropertyForKey(static_cast<CFURLRef>(url.object), kCFURLVolumeNameKey, &value.object,
                                        nullptr) &&
        value.object && CFGetTypeID(value.object) == CFStringGetTypeID()) {
      const auto text = static_cast<CFStringRef>(value.object);
      const CFIndex size =
          CFStringGetMaximumSizeForEncoding(CFStringGetLength(text), kCFStringEncodingUTF8) + 1;
      std::string name(size_t(size), '\0');
      if (CFStringGetCString(text, name.data(), size, kCFStringEncodingUTF8)) {
        name.resize(std::strlen(name.c_str()));
        d.label = name;
      }
    }
  }
#else
  d.file_system = volume.type;
  if (remote_volume(volume)) {
    d.kind = VolumeKind::Remote;
    return d;
  }
  struct statvfs st{};
  if (zpf::os::statvfs(volume.path.c_str(), &st) == 0) {
    const uint64_t unit = st.f_frsize ? st.f_frsize : st.f_bsize;
    d.sized = unit > 0;
    d.total = uint64_t(st.f_blocks) * unit;
    d.free = uint64_t(st.f_bfree) * unit;
    d.cluster = unit;
  } else if (errno == ENOMEM)
    throw std::bad_alloc();
  const bool device = volume.source.compare(0, 5, "/dev/") == 0;
  const std::string resolved = device ? resolved_path(volume.source) : std::string();
  const std::string name = resolved.substr(resolved.rfind('/') + 1);
  if (!resolved.empty() && name.compare(0, 2, "sr") == 0)
    d.kind = VolumeKind::CdRom;
  else if (!resolved.empty() && (name.compare(0, 4, "zram") == 0 || name.compare(0, 3, "ram") == 0))
    d.kind = VolumeKind::RamDisk;
  else if (removable_mount(volume.path, resolved) == 1)
    d.kind = VolumeKind::Removable;
  else if (device || volume.type == "zfs" || volume.type == "btrfs")
    d.kind = VolumeKind::Fixed;
  if (!resolved.empty())
    for (const auto &label : labels)
      if (label.first == resolved) {
        d.label = label.second;
        break;
      }
#endif
  return d;
}
} // namespace zpf
#endif
