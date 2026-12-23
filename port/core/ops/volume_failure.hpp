// Why a volume of an open multi-volume set could not be read later.
#pragma once
#include "../../abi/zpfm.h"
#include <mutex>
#include <string>

// A volume of an open set that failed when it was opened again or read, and
// the reason: the operation reading the archive names it, as the open names a
// volume it cannot open (folder_zpfm.cpp). The first failure is kept until it
// is taken. Upstream's decoder threads can read a set, so it is locked.
class ZpfVolumeFailure {
public:
  void record(const std::string &path, int64_t reason) {
    std::lock_guard<std::mutex> lock(mutex_);
    if (reason_ != ZPFM_OK)
      return;
    path_ = path;
    reason_ = reason;
  }
  // The failure recorded since the last take or clear; ZPFM_OK when none.
  int64_t take(std::string &path) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto reason = reason_;
    path.swap(path_);
    path_.clear();
    reason_ = ZPFM_OK;
    return reason;
  }
  void clear() {
    std::lock_guard<std::mutex> lock(mutex_);
    path_.clear();
    reason_ = ZPFM_OK;
  }

private:
  std::mutex mutex_;
  std::string path_;
  int64_t reason_ = ZPFM_OK;
};
