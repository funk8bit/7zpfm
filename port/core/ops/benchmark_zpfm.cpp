#include <vector>
#define ZPFM_API __attribute__((visibility("default")))
#include "../models/text.hpp"
#include "../../abi/zpfm.h"
#include "zpf_folder.h"
#include "../../../vendor/7zip/CPP/7zip/UI/Common/Bench.h"
#include "../../../vendor/7zip/C/7zVersion.h"
#include "../../../vendor/7zip/CPP/Windows/System.h"
#include "../../../vendor/7zip/CPP/Windows/SystemInfo.h"
#include "exception_barrier.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <system_error>
#include <thread>
#include <string>
#include <algorithm>
#include <new>

using Clock = std::chrono::steady_clock;
namespace {
// Upstream's GetMips and GetRating (BenchmarkDialog.cpp): whole MIPS, rounded.
uint64_t mips(uint64_t ips) {
  return (ips + 500000) / 1000000;
}
uint64_t rating(const CTotalBenchRes &r) {
  const uint64_t n = r.NumIterations2 ? r.NumIterations2 : 1000000;
  return std::min<uint64_t>(mips(r.Rating / n), UINT32_MAX);
}
// Upstream's NumberToDot3: "G.mmm".
std::string dot3(uint64_t value) {
  const auto rest = std::to_string(1000 + value % 1000);
  return std::to_string(value / 1000) + "." + rest.substr(1);
}
// Upstream's AddRatingsLine: compression, decompression and their average,
// each "G.mmm", then the average's usage, its digits right-aligned in 5.
std::string ratings_line(const CTotalBenchRes &enc, const CTotalBenchRes &dec) {
  CTotalBenchRes total;
  total.SetSum(enc, dec);
  const uint64_t n = total.NumIterations2 ? total.NumIterations2 : 1000000;
  std::string usage = std::to_string(Benchmark_GetUsage_Percents(total.Usage / n));
  if (usage.size() < 5)
    usage.insert(0, 5 - usage.size(), ' ');
  usage += '%';
  return dot3(rating(enc)) + "  " + dot3(rating(dec)) + "  " + dot3(rating(total)) + " " + usage;
}
// Upstream's console form of the threads on Linux and macOS (Bench.cpp): the
// threads the process may use (its affinity, which macOS has none of), else
// the system's, and the system's, at least as many; GetProcessThreadsInfo
// adds the system's and the mask when the process may use fewer. The
// dialog's numCPUs and numCPUs_Sys.
struct Threads {
  UInt32 process, system;
  std::string text;
};
Threads hardwareThreads() {
  NWindows::NSystem::CProcessAffinity affinity;
  affinity.InitST();
  UInt32 process = 0;
  if (!affinity.Get() || (process = affinity.GetNumProcessThreads()) == 0)
    process = NWindows::NSystem::GetNumberOfProcessors();
  process = std::max<UInt32>(process, 1);
  const auto system = std::max<UInt32>(process, affinity.GetNumSystemThreads());
  return {process, system, "/ " + std::to_string(process) + GetProcessThreadsInfo(affinity).Ptr()};
}
// As upstream's IsMemoryUsageOK, with its RAM size when the system does not
// give one (4 GiB on 64-bit): a run fits when 1 MiB above what it needs stays
// within 15/16 of the RAM.
uint64_t ramSize(int64_t ram) {
  return ram ? uint64_t(ram) : uint64_t(sizeof(size_t)) << 29;
}
bool fits(int64_t required, int64_t ram) {
  return uint64_t(required) + (1 << 20) <= ramSize(ram) / 16 * 15;
}
// What zpf_benchmark_control's status line says (ZpfBenchControl's line).
enum Line : int64_t {
  LineNone,
  LineStopping,
  LineFailed,
  LineRefused,
  LineStart,
  LineRead
};
} // namespace
struct ZpfmBenchmark final : IBenchCallback, IBenchFreqCallback {
  std::mutex mutex;
  std::thread worker;
  std::atomic<bool> stop{false};
  // ZPFM_ERR_NO_MEM once a poll could not make the log while the run went
  // on: the stop it asked for ends the run as out of memory.
  int64_t failed = ZPFM_OK;
  ZpfmBenchSnapshot snapshot{};
  ZpfmBenchOptions options{};
  ZpfmBenchInfo info{};
  std::string cpu, system, version = "7-Zip " MY_VERSION_CPU, borrowed;
  // The frequency test's groups, and what upstream's dialog shows of them:
  // the text as it stood when the last group ended (FreqsFinished).
  struct FrequencyGroup {
    unsigned threads;
    std::string values;
  };
  std::vector<FrequencyGroup> frequencies, frequenciesShown;
  // Each finished pass's last results, as upstream's rating list: at most 20,
  // the one at index 5 dropped past that, where the log shows "...".
  struct PassResult {
    CTotalBenchRes enc, dec;
  };
  std::vector<PassResult> passes;
  int deletedPass = -1;
  bool allPassesFinished = false;
  Clock::time_point started;
  CTotalBenchRes sums[2], last[2];
  int64_t sizes[2]{};
  int64_t elapsed() const {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - started).count();
  }
  static ZpfmBenchRow row(const CTotalBenchRes &v, int64_t size) {
    const auto n = v.NumIterations2;
    ZpfmBenchRow out{};
    if (n)
      out = {int64_t(n),           size,
             int64_t(v.Speed / n), int64_t(Benchmark_GetUsage_Percents(v.Usage / n)),
             int64_t(v.RPU / n),   int64_t(v.Rating / n)};
    return out;
  }
  HRESULT update(const CBenchInfo &i, bool final, unsigned direction) {
    if (stop)
      return E_ABORT;
    CTotalBenchRes r;
    r.Init();
    r.NumIterations2 = 1;
    r.Rating = direction ? i.GetRating_LzmaDec()
                         : i.GetRating_LzmaEnc(final ? options.dictionary
                                                     : std::min<UInt64>(options.dictionary, i.UnpackSize));
    r.Generate_From_BenchInfo(i);
    std::lock_guard<std::mutex> lock(mutex);
    snapshot.current[direction] = row(r, i.Get_UnpackSize_Full());
    last[direction] = r;
    if (final) {
      sums[direction].Update_With_Res(r);
      sizes[direction] += i.Get_UnpackSize_Full();
      snapshot.resulting[direction] = row(sums[direction], sizes[direction]);
    }
    return stop ? E_ABORT : S_OK;
  }
  HRESULT SetEncodeResult(const CBenchInfo &i, bool f) override { return update(i, f, 0); }
  HRESULT SetDecodeResult(const CBenchInfo &i, bool f) override { return update(i, f, 1); }
  // Upstream's CFreqCallback: " " and the frequency in MHz, rounded, with the
  // usage first when more than one thread ran.
  HRESULT AddCpuFreq(unsigned threads, UInt64 freq, UInt64 usage) override {
    std::lock_guard<std::mutex> lock(mutex);
    if (frequencies.empty() || frequencies.back().threads != threads)
      frequencies.push_back({threads, {}});
    auto &values = frequencies.back().values;
    values += ' ';
    if (threads != 1)
      values += std::to_string(Benchmark_GetUsage_Percents(usage)) + "% ";
    values += std::to_string(mips(freq));
    return stop ? E_ABORT : S_OK;
  }
  HRESULT FreqsFinished(unsigned) override {
    std::lock_guard<std::mutex> lock(mutex);
    frequenciesShown = frequencies;
    return stop ? E_ABORT : S_OK;
  }
  // Upstream's log (UpdateGui): the frequency groups, then the column header
  // and a line per pass, then the overall line once every pass has finished.
  // The header is notation, as MIPS is: its columns line up with the digits.
  std::string logText(const zpf::Text &t) const {
    std::string s;
    for (const auto &group : frequenciesShown) {
      if (!s.empty())
        s += '\n';
      s += t(ZPF_TEXT("%1T Frequency (MHz):"), std::to_string(group.threads).c_str());
      s += '\n';
      s += group.values;
    }
    if (!passes.empty()) {
      if (!s.empty())
        s += '\n';
      s += "Compr Decompr Total   CPU\n";
    }
    for (size_t i = 0; i < passes.size(); ++i) {
      if (i)
        s += '\n';
      if (int(i) == deletedPass)
        s += "...\n";
      s += ratings_line(passes[i].enc, passes[i].dec);
    }
    if (allPassesFinished)
      s += "\n-------------\n" + ratings_line(sums[0], sums[1]);
    return s;
  }
  void run() noexcept {
    int64_t result = ZPFM_OK;
    try {
      for (int64_t pass = 0; pass < options.passes && !stop; ++pass) {
        CObjectVector<CProperty> props;
        auto prop = [&](const char *name, int64_t value) {
          CProperty p;
          p.Name = name;
          p.Value.Add_UInt64(value);
          props.Add(p);
        };
        prop("mt", options.threads);
        CProperty dict;
        dict.Name = "d";
        dict.Name.Add_UInt64(options.dictionary >> 10);
        dict.Name.Add_Char('k');
        props.Add(dict);
        prop("tic", options.complexity_log);
        HRESULT hr = Bench(nullptr, this, props, 1, false, pass == 0 && options.frequency ? this : nullptr);
        if (hr != S_OK) {
          // S_FALSE is a decoding error (unstable hardware), as upstream's
          // dialog calls it; other failures keep their own reason.
          result = zpf_map_hresult(hr);
          break;
        }
        std::lock_guard<std::mutex> lock(mutex);
        snapshot.passes++;
        passes.push_back({last[0], last[1]});
        if (passes.size() > 20) {
          deletedPass = 5;
          passes.erase(passes.begin() + deletedPass);
        }
        // As upstream's: the Total Rating and the log's overall line only
        // once every pass has finished, never after Stop.
        if (snapshot.passes == options.passes) {
          allPassesFinished = true;
          CTotalBenchRes total;
          total.SetSum(sums[0], sums[1]);
          snapshot.total = row(total, 0);
        }
      }
    } catch (const std::bad_alloc &) {
      result = ZPFM_ERR_NO_MEM;
    } catch (...) {
      result = zpf::abi_exception();
    }
    std::lock_guard<std::mutex> lock(mutex);
    if (failed && (result == ZPFM_OK || result == ZPFM_ERR_ABORTED))
      result = failed;
    else if (stop && result == ZPFM_OK)
      result = ZPFM_ERR_ABORTED;
    snapshot.result = result;
    snapshot.elapsed_ms = elapsed();
    snapshot.state = result == ZPFM_ERR_ABORTED ? ZPFM_BENCH_STOPPED
                     : result == ZPFM_OK        ? ZPFM_BENCH_FINISHED
                                                : ZPFM_BENCH_FAILED;
  }
};
static bool valid(const ZpfmBenchOptions *o) {
  return o && o->dictionary >= (1 << 18) && o->dictionary <= (INT64_C(1) << 32) && !(o->dictionary % 1024) &&
         o->threads >= 1 && o->threads <= 16384 && o->passes >= 1 && o->passes <= 10000000 &&
         o->complexity_log >= 0 && o->complexity_log <= 40 && (o->frequency == 0 || o->frequency == 1);
}
extern "C" {
int64_t zpfm_benchmark_memory(const ZpfmBenchOptions *o) {
  if (!valid(o))
    return ZPFM_ERR_INVALID_ARG;
  return GetBenchMemoryUsage(o->threads, 5, o->dictionary, false);
}
int64_t zpfm_benchmark_open(ZpfmBenchmark **out) {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  return zpf::entry([&]() -> int64_t {
    auto b = new ZpfmBenchmark;
    try {
      const auto threads = hardwareThreads();
      b->info.hardware_threads = threads.system;
      // 0 when the system does not give its RAM: the dialog then shows the
      // memory a run needs alone, and its default dictionary is not fitted
      // to the RAM, as upstream's (RamSize_Defined).
      size_t ram = 0;
      const bool known = NWindows::NSystem::GetRamSize(ram);
      b->info.ram_bytes = known ? int64_t(ram) : 0;
      b->info.defaults = {
          1 << 25, std::min<int64_t>(std::max<int64_t>(1, threads.process & ~UInt32(1)), 1 << 14), 10, 34, 1};
      // As upstream's IsMemoryUsageOK: 1 MB above the need within 15/16 of the RAM.
      while (known && b->info.defaults.dictionary > (1 << 18) &&
             uint64_t(zpfm_benchmark_memory(&b->info.defaults)) + (1 << 20) > ram / 16 * 15)
        b->info.defaults.dictionary /= 2;
      // Upstream's CPU label, then its CPU_FEATURE line: the system (uname,
      // and on x86 the hypervisor) and the CPU's features. GetSysInfo's lines
      // are Windows-only.
      AString cpu, registers, system;
      GetCpuName_MultiLine(cpu, registers);
      GetOsInfoText(system);
      system += " : ";
      AddCpuFeatures(system);
      b->cpu = cpu.Ptr();
      b->system = system.Ptr();
      b->info.cpu = b->cpu.c_str();
      b->info.system = b->system.c_str();
      b->info.version = b->version.c_str();
    } catch (...) {
      delete b;
      throw;
    }
    *out = b;
    return ZPFM_OK;
  });
}
void zpfm_benchmark_close(ZpfmBenchmark *b) {
  zpf::entry_void("zpfm_benchmark_close", [&] {
    if (!b)
      return;
    b->stop = true;
    if (b->worker.joinable())
      b->worker.join();
    delete b;
  });
}
int64_t zpfm_benchmark_info(ZpfmBenchmark *b, ZpfmBenchInfo *out) {
  if (!b || !out)
    return ZPFM_ERR_INVALID_ARG;
  *out = b->info;
  return ZPFM_OK;
}
int64_t zpfm_benchmark_start(ZpfmBenchmark *b, const ZpfmBenchOptions *o) {
  return zpf::entry([&]() -> int64_t {
    if (!b || !valid(o))
      return ZPFM_ERR_INVALID_ARG;
    {
      std::lock_guard<std::mutex> lock(b->mutex);
      if (b->snapshot.state == ZPFM_BENCH_RUNNING)
        return ZPFM_ERR_INVALID_ARG;
    }
    if (b->worker.joinable())
      b->worker.join();
    b->options = *o;
    b->stop = false;
    b->failed = ZPFM_OK;
    b->snapshot = {};
    b->snapshot.state = ZPFM_BENCH_RUNNING;
    b->frequencies.clear();
    b->frequenciesShown.clear();
    b->passes.clear();
    b->deletedPass = -1;
    b->allPassesFinished = false;
    for (int i = 0; i < 2; ++i) {
      b->sums[i].Init();
      b->last[i].Init();
      b->sizes[i] = 0;
    }
    b->started = Clock::now();
    // A thread that cannot start is reported as upstream's dialog reports it:
    // "Can't create thread" (BenchmarkDialog.cpp), whatever the system said.
    int64_t result = ZPFM_OK;
    try {
      b->worker = std::thread([b] { b->run(); });
      return ZPFM_OK;
    } catch (const std::system_error &) {
      result = ZPFM_ERR_THREAD;
    } catch (...) {
      result = zpf::abi_exception();
    }
    b->snapshot.state = ZPFM_BENCH_FAILED;
    b->snapshot.result = result;
    return result;
  });
}
int64_t zpfm_benchmark_stop(ZpfmBenchmark *b) {
  if (!b)
    return ZPFM_ERR_INVALID_ARG;
  b->stop = true;
  return ZPFM_OK;
}
int64_t zpf_benchmark_error_text(int64_t result, ZpfTextLookup lookup, void *user, char *out,
                                 int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    if (result < 0 && result != ZPFM_ERR_ABORTED) {
      const auto reason = result == ZPFM_ERR_DATA ? t(ZPF_TEXT("Decoding error")) : t(zpfm_strerror(result));
      text = t(ZPF_TEXT("ERROR: %1"), reason.c_str());
    }
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_benchmark_memory_text(int64_t required, int64_t ram, ZpfTextLookup lookup, void *user, char *out,
                                  int64_t capacity) {
  if (capacity < 0 || (!out && capacity) || required < 0 || ram < 0)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As upstream's IsMemoryUsageOK (fits), with its limit of 15/16 of the RAM.
    const uint64_t limit = ramSize(ram) / 16 * 15;
    std::string text;
    if (!fits(required, ram)) {
      const zpf::Text t{lookup, user};
      // Upstream's AddSize_MB: whole MB, rounded up, each on a line of its own.
      const auto mb = [&](uint64_t size, const char *what) {
        text += "\n" + std::to_string((size + (1 << 20) - 1) >> 20) + " MB : " + t(what);
      };
      text = t(ZPF_TEXT("The operation was blocked by 7-Zip.")) + "\n" +
             t(ZPF_TEXT("The operation requires big amount of memory (RAM).")) + "\n";
      // Upstream's usage label: the language's "required memory usage size"
      // when it has one, else the benchmark's "Memory usage" label.
      const char *usage = ZPF_TEXT("required memory usage size");
      if (t(usage) == usage)
        usage = ZPF_TEXT("Memory usage");
      mb(uint64_t(required), usage);
      mb(ramSize(ram), ZPF_TEXT("RAM size"));
      mb(limit, ZPF_TEXT("memory usage limit set by 7-Zip"));
      text += "\n\n" + t(ZPF_TEXT("The system cannot allocate the required amount of memory"));
      text = t(ZPF_TEXT("ERROR: %1"), text.c_str());
    }
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_benchmark_choice(const ZpfmBenchInfo *info, int64_t list, int64_t index) {
  if (index < 0)
    return 0;
  if (list == ZPF_BENCH_LIST_DICTIONARY)
    return index <= 28 ? int64_t(2 + ((index + 34) & 1)) << ((index + 34) / 2) : 0;
  if (list == ZPF_BENCH_LIST_THREADS) {
    if (!info)
      return 0;
    const int64_t most = std::min<int64_t>(16384, std::max<int64_t>(info->hardware_threads, 1) * 2);
    const int64_t n = index < 2 ? index + 1 : 2 * index;
    return n <= most ? n : 0;
  }
  if (list == ZPF_BENCH_LIST_PASSES) {
    static const int64_t passes[] = {1, 2, 5, 10, 100, 1000, 10000, 100000, 1000000, 10000000};
    return index < int64_t(sizeof passes / sizeof *passes) ? passes[index] : 0;
  }
  return 0;
}
int64_t zpf_benchmark_size_text(int64_t size, ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (size < 0 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const auto text = size >= (INT64_C(1) << 31) ? t(ZPF_TEXT("%1 GB"), std::to_string(size >> 30).c_str())
                      : size >= (1 << 21)        ? t(ZPF_TEXT("%1 MB"), std::to_string(size >> 20).c_str())
                                                 : t(ZPF_TEXT("%1 KB"), std::to_string(size >> 10).c_str());
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_benchmark_usage_text(int64_t required, int64_t ram, ZpfTextLookup lookup, void *user, char *out,
                                 int64_t capacity) {
  if (required < 0 || ram < 0 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Upstream's AddSize_MB: whole MB, rounded up.
    const auto mb = [](int64_t size) {
      return std::to_string((uint64_t(size) + (1 << 20) - 1) >> 20) + " MB";
    };
    return zpf::copyText(ram ? mb(required) + " / " + mb(ram) : mb(required), out, capacity);
  });
}
int64_t zpf_benchmark_threads_text(ZpfTextLookup, void *, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return zpf::copyText(hardwareThreads().text, out, capacity); });
}
int64_t zpf_benchmark_elapsed_text(const ZpfmBenchSnapshot *s, ZpfTextLookup lookup, void *user, char *out,
                                   int64_t capacity) {
  if (!s || s->elapsed_ms < 0 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Upstream's PrintTime: whole seconds while the run goes on, and the
    // milliseconds once it has ended, however it ended.
    std::string text;
    if (s->state == ZPFM_BENCH_RUNNING)
      text = std::to_string(s->elapsed_ms / 1000);
    else if (s->state != ZPFM_BENCH_IDLE)
      text = dot3(uint64_t(s->elapsed_ms));
    if (!text.empty())
      text = zpf::Text{lookup, user}(ZPF_TEXT("%1 s"), text.c_str());
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_benchmark_data_size_text(int64_t size, ZpfTextLookup lookup, void *user, char *out,
                                     int64_t capacity) {
  if (size < 0 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Upstream's PrintBenchRes: MB, or GB from 1 TB, truncated.
    const zpf::Text t{lookup, user};
    const auto text = size >= (INT64_C(1) << 40) ? t(ZPF_TEXT("%1 GB"), std::to_string(size >> 30).c_str())
                                                 : t(ZPF_TEXT("%1 MB"), std::to_string(size >> 20).c_str());
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_benchmark_rating_text(int64_t value, ZpfTextLookup, void *, char *out, int64_t capacity) {
  if (value < 0 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // Upstream's PrintRating: whole MIPS, rounded, as "G.mmm GIPS".
    return zpf::copyText(dot3(mips(uint64_t(value))) + " GIPS", out, capacity);
  });
}
int64_t zpf_benchmark_status_text(int64_t status, ZpfTextLookup lookup, void *user, char *out,
                                  int64_t capacity) {
  static const char *const texts[] = {ZPF_TEXT("Stop for restart ..."), ZPF_TEXT("Stop ..."),
                                      ZPF_TEXT("Cancel ...")};
  if (status < ZPF_BENCH_STATUS_RESTART || status > ZPF_BENCH_STATUS_CANCEL || capacity < 0 ||
      (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry(
      [&]() -> int64_t { return zpf::copyText(zpf::Text{lookup, user}(texts[status]), out, capacity); });
}
// Upstream's dialog's state machine (BenchmarkDialog.cpp: RestartBenchmark,
// OnStopButton, OnCancel, StartBenchmark and the thread's end in OnMessage).
int64_t zpf_benchmark_control(ZpfBenchControl *c, int64_t event, int64_t result, const ZpfmBenchSnapshot *run,
                              const ZpfmBenchOptions *options, int64_t ram) {
  if (!c || !options || event < ZPF_BENCH_EVENT_POLL || event > ZPF_BENCH_EVENT_STARTED || ram < 0 ||
      (event != ZPF_BENCH_EVENT_STARTED && result == ZPFM_OK && !run))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    c->stop_run = c->clear = c->show = c->box = c->start_run = c->close = 0;
    const auto say = [&](int64_t line, int64_t value) {
      c->line = line;
      c->value = value;
    };
    // StartBenchmark: the results cleared first, and a restart pending (or
    // held by a failure's box) served, as its NeedRestart cleared; a run
    // that needs more memory than it allows is refused on the dialog and
    // in a box.
    const auto start = [&] {
      const int64_t required = zpfm_benchmark_memory(options);
      c->pending = c->waiting = 0;
      c->clear = 1;
      c->said = 0;
      c->stop = 0;
      c->blocked = required >= 0 && !fits(required, ram);
      say(LineNone, 0);
      if (required < 0) {
        say(LineStart, required);
      } else if (c->blocked) {
        say(LineRefused, required);
        c->ram = ram;
        c->box = 1;
      } else {
        c->start_run = 1;
      }
      return ZPFM_OK;
    };
    if (event == ZPF_BENCH_EVENT_STARTED) {
      if (result != ZPFM_OK)
        say(LineStart, result);
      else
        c->state = ZPFM_BENCH_RUNNING;
      c->stop = result == ZPFM_OK;
      return ZPFM_OK;
    }
    if (result == ZPFM_OK)
      c->state = run->state;
    const bool running = c->state == ZPFM_BENCH_RUNNING;
    // SendExit_Status: what the status line says while the run stops, until
    // it has ended; a run that has ended stops at once and says nothing.
    const auto stopping = [&](int64_t status) {
      c->stop_run = running;
      if (running)
        say(LineStopping, status);
    };
    switch (event) {
    case ZPF_BENCH_EVENT_RESTART:
      if (c->closing)
        break;
      if (!running)
        return start();
      c->pending = 1;
      stopping(ZPF_BENCH_STATUS_RESTART);
      break;
    case ZPF_BENCH_EVENT_STOP:
      // A pending restart still follows.
      if (c->closing)
        break;
      c->stop = 0;
      stopping(ZPF_BENCH_STATUS_STOP);
      break;
    case ZPF_BENCH_EVENT_CLOSE:
      c->closing = 1;
      c->pending = c->waiting = 0;
      stopping(ZPF_BENCH_STATUS_CANCEL);
      break;
    case ZPF_BENCH_EVENT_SHOWN:
      // The restart a failure's box held.
      if (c->waiting) {
        c->waiting = 0;
        return start();
      }
      break;
    }
    if (result != ZPFM_OK) {
      // A read that ran out of memory while the run went on ends that run
      // as out of memory (the poll fails it, zpf_benchmark_poll_text): it
      // stops, and no restart follows.
      if (result == ZPFM_ERR_NO_MEM && running) {
        c->stop_run = 1;
        c->stop = c->pending = 0;
      }
      say(LineRead, result);
      return ZPFM_OK;
    }
    // The run's end: the dialog closes, or a pending restart starts, a
    // failure said first in a box, which the start waits for.
    if (!running) {
      c->stop = 0;
      if (c->line == LineStopping)
        say(LineNone, 0);
      if (c->closing) {
        c->close = 1;
        return ZPFM_OK;
      }
      if (c->pending) {
        c->pending = 0;
        if (c->state != ZPFM_BENCH_FAILED || c->said)
          return start();
        c->waiting = 1;
      }
    }
    // After a refused run the results stay cleared, as upstream's do.
    if (c->blocked)
      return ZPFM_OK;
    c->show = 1;
    if (c->state == ZPFM_BENCH_FAILED) {
      say(LineFailed, run->result);
      c->box = !c->said;
      c->said = 1;
    }
    return ZPFM_OK;
  });
}
int64_t zpf_benchmark_control_text(const ZpfBenchControl *c, ZpfTextLookup lookup, void *user, char *out,
                                   int64_t capacity) {
  if (!c || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  switch (c->line) {
  case LineStopping:
    return zpf_benchmark_status_text(c->value, lookup, user, out, capacity);
  case LineFailed:
    return zpf_benchmark_error_text(c->value, lookup, user, out, capacity);
  case LineRefused:
    return zpf_benchmark_memory_text(c->value, c->ram, lookup, user, out, capacity);
  }
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    if (c->line != LineStart && c->line != LineRead)
      return std::string();
    return zpf::frontend_text(c->line == LineStart ? ZPF_FRONTEND_TEXT_BENCHMARK_START
                                                   : ZPF_FRONTEND_TEXT_BENCHMARK_READ,
                              t(zpfm_strerror(c->value)).c_str(), nullptr, t);
  });
}
int64_t zpfm_benchmark_poll(ZpfmBenchmark *b, ZpfmBenchSnapshot *out) {
  return zpf_benchmark_poll_text(b, out, nullptr, nullptr);
}
int64_t zpf_benchmark_poll_text(ZpfmBenchmark *b, ZpfmBenchSnapshot *out, ZpfTextLookup lookup, void *user) {
  if (!b || !out)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::lock_guard<std::mutex> lock(b->mutex);
    try {
      b->borrowed = b->logText(zpf::Text{lookup, user});
    } catch (const std::bad_alloc &) {
      // The log is the run's own text: one that cannot be made while the
      // run goes on stops the run, which ends as out of memory (run's
      // end); the poll returns it now.
      if (b->snapshot.state == ZPFM_BENCH_RUNNING) {
        b->failed = ZPFM_ERR_NO_MEM;
        b->stop = true;
      }
      throw;
    }
    *out = b->snapshot;
    if (out->state == ZPFM_BENCH_RUNNING)
      out->elapsed_ms = b->elapsed();
    out->log = b->borrowed.c_str();
    return ZPFM_OK;
  });
}
}
