// The volumes of a multi-volume set, kept as upstream's CMultiStreams keeps
// them (ArchiveOpenCallback.cpp): each volume is read through its own
// descriptor and reopened by path when needed, and at most a bounded number
// are open at once, the least recently used closed first, so a set of many
// volumes does not run out of descriptors. A volume reopened later must be the
// same file. A volume that fails when it is opened again or read is recorded,
// for the operation reading the archive to name.
#pragma once
#include "../os/os_edge.hpp"
#include "../../../vendor/7zip/CPP/Common/MyCom.h"
#include "../../../vendor/7zip/CPP/7zip/IStream.h"
#include "exception_barrier.hpp"
#include "../os/system_result.hpp"
#include "volume_failure.hpp"
#include <cerrno>
#include <fcntl.h>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

class ZpfVolumeSet {
public:
  ZpfVolumeSet(size_t limit, std::shared_ptr<ZpfVolumeFailure> failure)
      : failure_(std::move(failure)), limit_(limit ? limit : 1) {}
  ~ZpfVolumeSet() {
    for (auto &volume : volumes_)
      if (volume.fd >= 0)
        ::close(volume.fd);
  }
  ZpfVolumeSet(const ZpfVolumeSet &) = delete;
  ZpfVolumeSet &operator=(const ZpfVolumeSet &) = delete;
  // Takes an open regular file and returns its index. The descriptor is the
  // set's from the call on: closed here if it cannot be kept.
  size_t add(const std::string &path, int fd, const struct stat &st) {
    try {
      std::lock_guard<std::mutex> lock(mutex_);
      makeRoom();
      recent_.push_front(volumes_.size());
      try {
        volumes_.push_back({path, st.st_dev, st.st_ino, (UInt64)st.st_size, fd, recent_.begin()});
      } catch (...) {
        recent_.pop_front();
        throw;
      }
      return volumes_.size() - 1;
    } catch (...) {
      ::close(fd);
      throw;
    }
  }
  HRESULT read(size_t index, UInt64 position, void *data, UInt32 size, UInt32 &done) {
    std::lock_guard<std::mutex> lock(mutex_);
    done = 0;
    RINOK(use(index))
    for (;;) {
      const ssize_t n = ::pread(volumes_[index].fd, data, size, (off_t)position);
      if (n >= 0) {
        done = (UInt32)n;
        return S_OK;
      }
      if (errno != EINTR) {
        const int error = errno;
        failed(index, zpf::read_result(error));
        return HRESULT_FROM_WIN32(error);
      }
    }
  }
  UInt64 size(size_t index) {
    std::lock_guard<std::mutex> lock(mutex_);
    return volumes_[index].size;
  }

private:
  struct Volume {
    std::string path;
    dev_t dev;
    ino_t ino;
    UInt64 size;
    int fd;
    std::list<size_t>::iterator recent;
  };
  void makeRoom() {
    while (recent_.size() >= limit_) {
      auto &oldest = volumes_[recent_.back()];
      ::close(oldest.fd);
      oldest.fd = -1;
      recent_.pop_back();
    }
  }
  HRESULT use(size_t index) {
    auto &volume = volumes_[index];
    if (volume.fd >= 0) {
      recent_.splice(recent_.begin(), recent_, volume.recent);
      return S_OK;
    }
    makeRoom();
    // On Linux, another process's lease (Samba's kernel oplocks, NFS
    // delegations) refuses this open with EWOULDBLOCK: it is a read failure
    // of this volume, never the engine's thread limit.
    const int fd = zpf::os::open(volume.path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
      const int error = errno;
      failed(index, zpf::read_result(error));
      return HRESULT_FROM_WIN32(error);
    }
    struct stat st{};
    if (::fstat(fd, &st)) {
      const int error = errno;
      ::close(fd);
      failed(index, zpf::read_result(error));
      return HRESULT_FROM_WIN32(error);
    }
    if (!S_ISREG(st.st_mode) || st.st_dev != volume.dev || st.st_ino != volume.ino) {
      ::close(fd);
      failed(index, ZPFM_ERR_CHANGED); // replaced while the set was open
      return E_FAIL;
    }
    // Listed before it is recorded: a volume with a descriptor is always in
    // the list.
    try {
      recent_.push_front(index);
    } catch (...) {
      ::close(fd);
      throw;
    }
    volume.fd = fd;
    volume.recent = recent_.begin();
    return S_OK;
  }
  void failed(size_t index, int64_t reason) {
    if (failure_)
      failure_->record(volumes_[index].path, reason);
  }
  std::shared_ptr<ZpfVolumeFailure> failure_;
  std::mutex mutex_;
  std::vector<Volume> volumes_;
  std::list<size_t> recent_; // open volumes, most recently used first
  size_t limit_;
};

// One volume of a set, as a seekable stream (upstream's CInFileStreamVol).
Z7_class_final(ZpfVolumeStream) : public IInStream, public IStreamGetSize, public CMyUnknownImp {
  Z7_IFACES_IMP_UNK_3(IInStream, ISequentialInStream, IStreamGetSize)
public:
  std::shared_ptr<ZpfVolumeSet> set;
  size_t index = 0;

private:
  UInt64 position_ = 0;
};

Z7_COM7F_IMF(ZpfVolumeStream::Read(void *data, UInt32 size, UInt32 *processed)) try {
  if (processed)
    *processed = 0;
  if (size == 0)
    return S_OK;
  UInt32 done = 0;
  RINOK(set->read(index, position_, data, size, done))
  position_ += done;
  if (processed)
    *processed = done;
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfVolumeStream::Seek(Int64 offset, UInt32 origin, UInt64 *newPosition)) try {
  switch (origin) {
  case STREAM_SEEK_SET:
    break;
  case STREAM_SEEK_CUR:
    offset += (Int64)position_;
    break;
  case STREAM_SEEK_END:
    offset += (Int64)set->size(index);
    break;
  default:
    return STG_E_INVALIDFUNCTION;
  }
  if (offset < 0)
    return HRESULT_WIN32_ERROR_NEGATIVE_SEEK;
  position_ = (UInt64)offset;
  if (newPosition)
    *newPosition = position_;
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}

Z7_COM7F_IMF(ZpfVolumeStream::GetSize(UInt64 *size)) try {
  *size = set->size(index);
  return S_OK;
} catch (...) {
  return zpf::com_exception();
}
