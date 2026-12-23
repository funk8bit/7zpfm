// The application's taskbar or Dock progress (port/abi/display/zpfm_taskbar.h).
#include "../../abi/display/zpfm_taskbar.h"
#include "../ops/exception_barrier.hpp"
#include <algorithm>
#include <mutex>
#include <set>
#include <vector>

namespace {
struct Entry {
  int64_t lease;
  int64_t percent;
  int64_t paused;
  int64_t errors;
};
struct Shared {
  std::mutex mutex;
  std::set<int64_t> leases;
  // The leases set so far, in the order each was first set: the last shows.
  std::vector<Entry> entries;
  int64_t next = 1;
  int64_t revision = 0;
};
Shared &shared() {
  static Shared state;
  return state;
}
ZpfTaskbarState showing(const Shared &s) {
  ZpfTaskbarState state{sizeof(ZpfTaskbarState), 0, 0, 0, 0, s.revision};
  if (!s.entries.empty() && s.entries.back().percent >= 0) {
    const auto &top = s.entries.back();
    state.visible = 1;
    state.percent = std::min<int64_t>(top.percent, 100);
    state.paused = top.paused ? 1 : 0;
    state.errors = top.errors ? 1 : 0;
  }
  return state;
}
bool same(const ZpfTaskbarState &a, const ZpfTaskbarState &b) {
  return a.visible == b.visible && a.percent == b.percent && a.paused == b.paused && a.errors == b.errors;
}
} // namespace

extern "C" int64_t zpf_taskbar_abi_version(void) {
  return ZPF_TASKBAR_ABI_VERSION;
}

extern "C" int64_t zpf_taskbar_lease(void) {
  return zpf::entry([&]() -> int64_t {
    auto &s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    s.leases.insert(s.next);
    return s.next++;
  });
}

extern "C" int64_t zpf_taskbar_set(int64_t lease, int64_t percent, int64_t paused, int64_t errors) {
  return zpf::entry([&]() -> int64_t {
    auto &s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    if (!s.leases.count(lease))
      return ZPFM_ERR_INVALID_ARG;
    const auto before = showing(s);
    const Entry entry{lease, percent < 0 ? -1 : percent, paused, errors};
    const auto it =
        std::find_if(s.entries.begin(), s.entries.end(), [&](const Entry &e) { return e.lease == lease; });
    if (it != s.entries.end())
      *it = entry;
    else
      s.entries.push_back(entry);
    if (!same(before, showing(s)))
      ++s.revision;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_taskbar_release(int64_t lease) {
  return zpf::entry([&]() -> int64_t {
    auto &s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    const auto before = showing(s);
    s.leases.erase(lease);
    s.entries.erase(
        std::remove_if(s.entries.begin(), s.entries.end(), [&](const Entry &e) { return e.lease == lease; }),
        s.entries.end());
    if (!same(before, showing(s)))
      ++s.revision;
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_taskbar_get(ZpfTaskbarState *state) {
  return zpf::entry([&]() -> int64_t {
    if (!state || state->struct_size != static_cast<int64_t>(sizeof(ZpfTaskbarState)))
      return ZPFM_ERR_INVALID_ARG;
    auto &s = shared();
    std::lock_guard<std::mutex> lock(s.mutex);
    *state = showing(s);
    return ZPFM_OK;
  });
}
