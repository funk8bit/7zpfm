#pragma once
#include <cerrno>
#include <exception>
#include <functional>
#include <new>
#include <string>
#include <sys/stat.h>
#include <time.h>
#include "../os/os_edge.hpp"
#include "../../../vendor/7zip/CPP/Common/MyCom.h"
#include "../../../vendor/7zip/CPP/Common/MyString.h"
#include "../../../vendor/7zip/CPP/Common/MyWindows.h"
class CArchiveUpdateCallback;
namespace zpf {
// With links followed: whether the folder a link at path leads to (dev, ino)
// is one it is reached through: base, a folder above it (up to /) or one of
// the folders on its path below base, each taken through links. Such a link
// is left out (ZPFM_ERR_LINK_BACK); upstream enters it again until the
// system refuses the path. A folder that cannot be examined is not one; out
// of memory (ENOMEM, a converted name's included) is thrown instead: it ends
// the operation.
inline bool leads_back(const std::string &base, const std::string &path, dev_t dev, ino_t ino) {
  std::string b = base;
  if (b.empty() || b.back() != '/')
    b += '/';
  if (path.compare(0, b.size(), b) != 0)
    return false;
  const auto is = [&](const std::string &folder) {
    struct stat found{};
    if (os::stat(folder.c_str(), &found)) {
      if (errno == ENOMEM)
        throw std::bad_alloc();
      return false;
    }
    return found.st_dev == dev && found.st_ino == ino;
  };
  for (size_t at = path.find('/', b.size()); at != std::string::npos; at = path.find('/', at + 1))
    if (is(path.substr(0, at)))
      return true;
  // base and the folders above it hold the link too.
  for (std::string up = b.substr(0, b.size() - 1);; up.resize(up.rfind('/'))) {
    if (is(up.empty() ? "/" : up))
      return true;
    if (up.find('/') == std::string::npos)
      return false;
  }
}
} // namespace zpf
// Operation-local Agent enumeration filter. No global policy changes or data
// staging: enumerate without following links, then filter before update
// pairing, following links there when the scan follows them.
// Paths are text (os_edge.hpp).
struct ZpfArchiveScan {
  std::function<bool(const std::string &)> include;
  std::function<void()> noInputs;
  // An input the scan leaves out (a link that leads nowhere or back into its
  // own folder, or out of confined data), with its result.
  std::function<void(const std::string &, int64_t)> unreadable{};
  bool hardLinks = false, preserveATime = false;
  int pathMode = 0;
  // Links followed, as upstream's scan without SymLinks: a link stands for
  // what it leads to and a link to a folder is entered; one that cannot be
  // followed, or leads back into a folder it is reached through
  // (ZPFM_ERR_LINK_BACK), is left out (unreadable). base: the folder the
  // inputs are named from.
  bool follow = false;
  std::string base{};
  // Archive data staged to be copied (hostile): a link is followed only
  // inside base; one that leads out of it is left out (ZPFM_ERR_UNSAFE_LINK).
  bool confined = false;
  // Upstream's -stl (UI/Common/Update.cpp): the newest modification time of
  // the update's items (zpf_agent_scan_pairs) and of the files read (the
  // update callback's LatestMTime, taken by zpf_agent_scan_open_inputs).
  bool latestTime = false, latestDefined = false;
  timespec latest{};
  void later(const timespec &t) {
    if (!latestDefined || t.tv_sec > latest.tv_sec ||
        (t.tv_sec == latest.tv_sec && t.tv_nsec > latest.tv_nsec))
      latest = t;
    latestDefined = true;
  }
  // The scan hook runs these inside upstream's throw() DoOperation, where an
  // exception would end the process: it keeps the first one and returns an
  // HRESULT instead. The operation rethrows it once upstream returns (result).
  std::exception_ptr failure{};
  // Upstream's update callback (zpf_agent_scan_configure), held so the inputs
  // it left open can be named once the update returns
  // (zpf_agent_scan_open_inputs). The scan's end keeps it while an input
  // holds it, whatever ended the update (agent_hooks_zpfm.cpp).
  CArchiveUpdateCallback *update = nullptr;
  CMyComPtr<IUnknown> updateHold{};
  ~ZpfArchiveScan();
  // The result of the upstream call the scan ran in, once it returns.
  HRESULT result(HRESULT h) const {
    if (failure)
      std::rethrow_exception(failure);
    return h;
  }
};
extern thread_local ZpfArchiveScan *zpfArchiveScan;
struct ZpfArchiveScanScope {
  ZpfArchiveScan *previous;
  explicit ZpfArchiveScanScope(ZpfArchiveScan *p) : previous(zpfArchiveScan) { zpfArchiveScan = p; }
  ~ZpfArchiveScanScope() { zpfArchiveScan = previous; }
};
