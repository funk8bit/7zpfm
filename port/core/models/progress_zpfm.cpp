#include "../../abi/archive/zpfm_compression_progress.h"
#include "../../abi/archive/zpfm_memory.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/zpfm.h"
#include "text.hpp"
#include "../ops/exception_barrier.hpp"
#include <string>
#include <vector>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <mutex>
// The operation's clock and state for its worker (zpf_progress_clock_of): the
// model's UI thread keeps it in step, the worker reads it and waits on it.
struct zpf_progress_clock {
  using Clock = std::chrono::steady_clock;
  std::mutex mutex;
  std::condition_variable changed;
  Clock::time_point since = Clock::now(); // start of the stretch now counting
  int64_t banked = 0;                     // milliseconds counted before it
  bool counting = true;
  bool paused = false, confirming = false, cancelled = false, finished = false;
  static int64_t ms(Clock::duration d) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(d).count();
  }
  // As upstream's window: the time stops while paused or asking whether to
  // cancel, and at the finish.
  void set(bool nowPaused, bool nowConfirming, bool nowCancelled, bool nowFinished) {
    std::lock_guard<std::mutex> lock(mutex);
    const auto now = Clock::now();
    const bool count = !nowPaused && !nowConfirming && !nowFinished;
    if (counting && !count)
      banked += ms(now - since);
    else if (!counting && count)
      since = now;
    counting = count;
    paused = nowPaused;
    confirming = nowConfirming;
    cancelled = nowCancelled;
    finished = nowFinished;
    changed.notify_all();
  }
  int64_t elapsed() {
    std::lock_guard<std::mutex> lock(mutex);
    return banked + (counting ? ms(Clock::now() - since) : 0);
  }
  // Waits until stop() is true; ZPFM_ERR_ABORTED once cancelled.
  template <class Stop> int64_t wait(Stop stop) {
    std::unique_lock<std::mutex> lock(mutex);
    changed.wait(lock, [&] { return cancelled || finished || stop(); });
    return cancelled ? ZPFM_ERR_ABORTED : ZPFM_OK;
  }
};
struct zpf_progress {
  zpf_progress_clock clock;
  bool paused = false, confirming = false, before = false, cancelled = false, finished = false;
  int64_t percent = -1, errorCount = 0;
  // Upstream's ShowCompressionInfo: the compressed size and ratio rows.
  bool compressionInfo = true;
  std::string status, path, titleName, values[ZPF_P_FIELD_COUNT];
  std::vector<std::string> messages;
  // Each row's message number, as upstream numbers its list: a message's
  // first row has its number, its other rows 0.
  std::vector<int64_t> numbers;
};
namespace {
bool valid(const char *s) {
  if (!s)
    return false;
  const auto *p = reinterpret_cast<const unsigned char *>(s);
  while (*p) {
    unsigned c = *p++, v = c;
    int n = 0;
    if (c >= 0xc2 && c <= 0xdf) {
      n = 1;
      v = c & 31;
    } else if (c >= 0xe0 && c <= 0xef) {
      n = 2;
      v = c & 15;
    } else if (c >= 0xf0 && c <= 0xf4) {
      n = 3;
      v = c & 7;
    } else if (c >= 128)
      return false;
    for (int j = 0; j < n; ++j) {
      c = *p;
      if ((c & 192) != 128)
        return false;
      ++p;
      v = (v << 6) | (c & 63);
    }
    if ((n == 1 && v < 128) || (n == 2 && v < 2048) || (n == 3 && v < 65536) || v > 0x10ffff ||
        (v >= 0xd800 && v <= 0xdfff))
      return false;
  }
  return true;
}
std::string number(int64_t n) {
  return n < 0 ? "" : std::to_string(n);
}
// Sizes and speeds with their units, in the user's words.
std::string unitText(const char *sized, int64_t n) {
  return zpf::user_text()(sized, std::to_string(n).c_str());
}
std::string size(int64_t n) {
  return n < 0 ? "" : zpf::unit_size(uint64_t(n), zpf::user_text());
}
std::string speedText(int64_t n) {
  if (n >= (int64_t(10000) << 10))
    return unitText(ZPF_TEXT("%1 MB/s"), n >> 20);
  if (n >= 10000)
    return unitText(ZPF_TEXT("%1 KB/s"), n >> 10);
  return unitText(ZPF_TEXT("%1 B/s"), n);
}
std::string timeText(int64_t ms) {
  if (ms < 0)
    return "";
  auto s = ms / 1000;
  char b[64];
  std::snprintf(b, sizeof(b), "%02lld:%02lld:%02lld", (long long)(s / 3600), (long long)(s / 60 % 60),
                (long long)(s % 60));
  return b;
}
// The GiB a memory request names, in the lookup's words.
std::string gigabytes(int64_t gb, const zpf::Text &t) {
  return t(ZPF_TEXT("%1 GB"), std::to_string(gb).c_str());
}
} // namespace
// Saturating conversion. Where long double is double (arm64), INT64_MAX
// rounds up to 2^63, so clamping with std::min and casting back overflowed.
static int64_t saturate(long double value) {
  if (!(value < static_cast<long double>(INT64_MAX)))
    return INT64_MAX;
  return static_cast<int64_t>(value);
}
// The clock follows each transition. std::mutex::lock throws only when misused
// (a thread locking it twice), a programming error that stops the process.
static void sync(zpf_progress *m) noexcept {
  try {
    m->clock.set(m->paused, m->confirming, m->cancelled, m->finished);
  } catch (...) {
    zpf::abi_stop("zpf_progress_clock");
  }
}
extern "C" {
int zpf_progress_open(int64_t v, zpf_progress **out) {
  if (v != ZPF_PROGRESS_ABI_VERSION || !out)
    return -1;
  return zpf::entry_or(-2, [&]() -> int {
    *out = new zpf_progress;
    return 0;
  });
}
void zpf_progress_close(zpf_progress *m) {
  delete m;
}
int zpf_progress_get(const zpf_progress *m, zpf_progress_info *out) {
  if (!m || !out)
    return -1;
  *out = {ZPF_PROGRESS_ABI_VERSION,
          ZPF_P_CAP_PAUSE | ZPF_P_CAP_CANCEL,
          m->finished     ? ZPF_P_FINISHED
          : m->cancelled  ? ZPF_P_CANCELLING
          : m->confirming ? ZPF_P_CONFIRMING
          : m->paused     ? ZPF_P_PAUSED
                          : ZPF_P_RUNNING,
          m->paused || m->confirming,
          m->cancelled,
          m->finished,
          m->percent,
          (int64_t)m->messages.size()};
  return 0;
}
int zpf_progress_update_set(zpf_progress *m, const zpf_progress_update *u, const char *status,
                            const char *path) {
  if (!m || !u || m->finished || u->total < -1 || u->completed < -1 || u->packed < -1 || u->files < -1 ||
      u->files_total < -1 || u->elapsed_ms < -1 || !valid(status) || !valid(path))
    return -1;
  return zpf::entry_or(-2, [&]() -> int {
    std::string v[ZPF_P_FIELD_COUNT], s = status, p = path;
    // Upstream's two lines (ProgressDialog2.cpp UpdateStatInfo): a folder's
    // whole path on the first, a file's folder and then its name.
    if (!p.empty() && p.back() == '/' && p != "/") {
      p.back() = '\n';
    } else {
      auto slash = p.rfind('/');
      p.insert(slash == std::string::npos ? 0 : slash + 1, "\n");
    }
    v[ZPF_P_ELAPSED] = timeText(u->elapsed_ms);
    v[ZPF_P_FILES] = number(u->files);
    v[ZPF_P_FILES_TOTAL] = u->files_total < 0 ? "" : " / " + number(u->files_total);
    v[ZPF_P_ERRORS] = m->values[ZPF_P_ERRORS];
    v[ZPF_P_TOTAL] = size(u->total);
    v[ZPF_P_PROCESSED] = size(u->completed);
    v[ZPF_P_PACKED] = size(u->packed);
    if (u->completed > 0) {
      const int64_t elapsed_ms = u->elapsed_ms > 0 ? u->elapsed_ms : 1;
      long double speed = (long double)u->completed * 1000 / elapsed_ms;
      v[ZPF_P_SPEED] = speedText(saturate(speed));
    }
    if (u->completed > 0 && u->total >= u->completed && u->elapsed_ms >= 0) {
      long double ms = (long double)(u->total - u->completed) * u->elapsed_ms / u->completed;
      v[ZPF_P_REMAINING] = timeText(saturate(ms));
    }
    if (u->completed > 0 && u->packed >= 0)
      v[ZPF_P_RATIO] = std::to_string(saturate((long double)u->packed * 100 / u->completed)) + "%";
    m->percent = u->total > 0 && u->completed >= 0
                     ? (int64_t)std::min((long double)100, (long double)u->completed * 100 / u->total)
                     : -1;
    for (int i = 0; i < ZPF_P_FIELD_COUNT; ++i)
      m->values[i].swap(v[i]);
    m->status.swap(s);
    m->path.swap(p);
    return 0;
  });
}
int zpf_progress_compression_set(zpf_progress *m, int64_t input, int64_t output) {
  if (!m || m->finished || input < -1 || output < -1)
    return -1;
  if (input < 0 && output < 0)
    return 0;
  return zpf::entry_or(-2, [&]() -> int {
    std::string processed = size(input), packed = size(output), ratio;
    if (input > 0 && output >= 0)
      ratio = std::to_string(saturate((long double)output * 100 / input)) + "%";
    m->values[ZPF_P_PROCESSED].swap(processed);
    m->values[ZPF_P_PACKED].swap(packed);
    m->values[ZPF_P_RATIO].swap(ratio);
    return 0;
  });
}
int zpf_progress_title_name_set(zpf_progress *m, const char *name) {
  if (!m || !valid(name))
    return -1;
  return zpf::entry_or(-2, [&]() -> int {
    m->titleName = name;
    return 0;
  });
}
int zpf_progress_compression_info_set(zpf_progress *m, int64_t shown) {
  if (!m || (shown != 0 && shown != 1))
    return -1;
  m->compressionInfo = shown != 0;
  return 0;
}
int zpf_progress_field_shown(const zpf_progress *m, int64_t field) {
  if (!m || field < 0 || field >= ZPF_P_FIELD_COUNT)
    return -1;
  switch (field) {
  case ZPF_P_FILES_TOTAL:
    return 0;
  case ZPF_P_ERRORS:
    return m->messages.empty() ? 0 : 1;
  case ZPF_P_PACKED:
  case ZPF_P_RATIO:
    return m->compressionInfo ? 1 : 0;
  default:
    return 1;
  }
}
int64_t zpf_progress_messages_text(const zpf_progress *m, const int64_t *rows, int64_t count, char *out,
                                   int64_t capacity) {
  if (!m || count < 0 || (count && !rows) || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  for (int64_t i = 0; i < count; ++i)
    if (rows[i] < 0 || (uint64_t)rows[i] >= m->messages.size())
      return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // As upstream's CopyToClipboard: each row's text and a line break, the
    // number left out.
    std::string text;
    const auto add = [&](size_t row) {
      text += m->messages[row];
      text += '\n';
    };
    if (count)
      for (int64_t i = 0; i < count; ++i)
        add((size_t)rows[i]);
    else
      for (size_t row = 0; row < m->messages.size(); ++row)
        add(row);
    return zpf::copyText(text, out, capacity);
  });
}
int zpf_progress_pause(zpf_progress *m) {
  if (!m || m->finished || m->cancelled || m->confirming)
    return -1;
  m->paused = !m->paused;
  sync(m);
  return 0;
}
int zpf_progress_cancel_begin(zpf_progress *m) {
  if (!m || m->finished || m->cancelled || m->confirming)
    return -1;
  m->before = m->paused;
  m->confirming = true;
  sync(m);
  return 0;
}
int zpf_progress_cancel_resolve(zpf_progress *m, int64_t yes) {
  if (!m || !m->confirming || (yes != 0 && yes != 1))
    return -1;
  m->confirming = false;
  m->paused = m->finished ? false : m->before;
  // A Yes still counts after the work finished: the window then closes, as
  // upstream's does once cancel was pressed (ProgressDialog2.cpp).
  if (yes) {
    m->cancelled = true;
    m->paused = false;
  }
  sync(m);
  return 0;
}
int zpf_progress_finish(zpf_progress *m) {
  if (!m || m->finished)
    return -1;
  m->finished = true;
  m->paused = false;
  sync(m);
  return 0;
}
// Each line becomes a row, appended where the list is: the number of failures
// comes from the archive, so a row never costs a copy of the list. A failure
// leaves the list as it was.
int zpf_progress_message_add(zpf_progress *m, const char *text) {
  return zpf::entry_or(-2, [&]() -> int {
    if (!m || !valid(text))
      return -1;
    const size_t rows = m->messages.size();
    try {
      auto count = std::to_string(m->errorCount + 1);
      const std::string s = text;
      size_t start = 0;
      for (;;) {
        auto end = s.find('\n', start);
        m->messages.push_back(s.substr(start, end == std::string::npos ? end : end - start));
        m->numbers.push_back(start ? 0 : m->errorCount + 1);
        if (end == std::string::npos)
          break;
        start = end + 1;
      }
      m->values[ZPF_P_ERRORS].swap(count);
      ++m->errorCount;
      return 0;
    } catch (...) {
      m->messages.resize(rows);
      m->numbers.resize(rows);
      throw;
    }
  });
}
int zpf_progress_result_needs_message(int64_t result, int64_t first_listed) {
  return result < 0 && result != ZPFM_ERR_ABORTED && result != first_listed ? 1 : 0;
}
int zpf_progress_results_shown(int64_t result) {
  return result == ZPFM_OK || result == ZPFM_COMPLETED_WITH_OMISSIONS ? 1 : 0;
}
int64_t zpf_progress_message_number(const zpf_progress *m, int64_t row) {
  return m && row >= 0 && (uint64_t)row < m->numbers.size() ? m->numbers[row] : -1;
}
static int64_t titleText(const zpf_progress *m, const char *operation, int64_t background, bool main,
                         ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  if (!m || !operation || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string title;
    auto add = [&](const std::string &part) {
      if (!title.empty())
        title += ' ';
      title += part;
    };
    if (m->paused)
      add(t(ZPF_TEXT("Paused")));
    if (m->percent >= 0)
      add(std::to_string(m->percent) + "%");
    if (background)
      add(t(ZPF_TEXT("Background")));
    add(operation);
    // upstream's ReduceString, kTitleFileNameSizeLimit; a path isolated from
    // right-to-left words (zpf::isolated).
    if (main)
      add("7zpfm");
    else if (!m->titleName.empty())
      add(zpf::isolated(zpf::reduced(m->titleName, 36, 18), title));
    return zpf::copyText(title, out, capacity);
  });
}
int64_t zpf_progress_title_text(const zpf_progress *m, const char *operation, int64_t background,
                                ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return titleText(m, operation, background, false, lookup, user, out, capacity);
}
int64_t zpf_progress_main_title_text(const zpf_progress *m, const char *operation, int64_t background,
                                     ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
  return titleText(m, operation, background, true, lookup, user, out, capacity);
}
int zpf_progress_closes(const zpf_progress *m) {
  return m && m->finished && !m->confirming && (m->messages.empty() || m->cancelled) ? 1 : 0;
}
// Upstream's buttons (ProgressDialog2.cpp OnButtonClicked, OnExternalCloseMessage):
// no caps; the cancel question pauses the operation while it asks.
int zpf_progress_buttons(const zpf_progress *m, const zpf_schedule_info *s, zpf_progress_button *out) {
  if (!m || !out)
    return -1;
  return zpf::entry_or(-1, [&]() -> int {
    const bool acting = !m->finished && !m->cancelled && !m->confirming;
    const int64_t state = s ? s->state : 0, caps = s ? s->caps : 0;
    const int64_t change = state == 2 || state < 0 ? ZPF_S_CAP_FOREGROUND : ZPF_S_CAP_BACKGROUND;
    out[ZPF_P_BUTTON_BACKGROUND] = {change == ZPF_S_CAP_FOREGROUND ? ZPF_TEXT("&Foreground")
                                                                   : ZPF_TEXT("&Background"),
                                    nullptr, acting && (caps & change), !m->finished, !m->finished};
    out[ZPF_P_BUTTON_PAUSE] = {m->paused || m->confirming ? ZPF_TEXT("&Continue") : ZPF_TEXT("&Pause"),
                               nullptr, acting, !m->finished, 0};
    out[ZPF_P_BUTTON_CANCEL] = {m->finished ? ZPF_TEXT("&Close") : ZPF_TEXT("Cancel"),
                                m->finished ? nullptr : ZPF_TEXT("Are you sure you want to cancel?"),
                                !m->confirming && (!m->cancelled || m->finished), 1, m->finished};
    return 0;
  });
}
const char *zpf_progress_message(const zpf_progress *m, int64_t i) {
  return m && i >= 0 && (uint64_t)i < m->messages.size() ? m->messages[i].c_str() : nullptr;
}
const char *zpf_progress_value(const zpf_progress *m, int64_t i) {
  return m && i >= 0 && i < ZPF_P_FIELD_COUNT ? m->values[i].c_str() : nullptr;
}
const char *zpf_progress_status(const zpf_progress *m) {
  return m ? m->status.c_str() : nullptr;
}
const char *zpf_progress_path(const zpf_progress *m) {
  return m ? m->path.c_str() : nullptr;
}
const char *zpf_progress_label(int64_t i) {
  static const char *labels[] = {"Elapsed time:",    "Remaining time:",   "Files:", "",
                                 "Errors:",          "Total size:",       "Speed:", "Processed:",
                                 "Compressed size:", "Compression ratio:"};
  return i >= 0 && i < ZPF_P_FIELD_COUNT ? labels[i] : nullptr;
}
// Upstream's "Memory usage request" (MemDialog.cpp), which the progress window
// shows when a decoder asks.
int64_t zpf_memory_request_limits(const ZpfMemoryRequest *request, int64_t *most, int64_t *initial,
                                  int64_t *fits) {
  if (!request || !most || !initial || !fits)
    return ZPFM_ERR_INVALID_ARG;
  *most = request->ram_gb <= 0  ? 64
          : request->ram_gb > 1 ? std::min<int64_t>(request->ram_gb - 1, 1 << 14)
                                : 1;
  // The field shows the required size as it is, above the range or not, as
  // upstream's edit does.
  *initial = request->required_gb;
  *fits = request->ram_gb <= 0 || request->ram_gb > request->required_gb ? 1 : 0;
  return ZPFM_OK;
}
// Upstream's CMemDialog OnInit and OnContinue, and RequestMemoryUse's _remember.
int64_t zpf_memory_request_answer(const ZpfMemoryRequest *request, const ZpfMemoryChoice *choice,
                                  ZpfMemoryDialog *dialog, ZpfMemoryAnswer *kept, ZpfMemoryAnswer *answer) {
  if (!request || !kept || !answer || (choice && choice->struct_size != int64_t(sizeof *choice)) ||
      (dialog && dialog->struct_size != int64_t(sizeof *dialog)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const bool offered = (request->archive && *request->archive) || (request->item && *request->item);
    if (!choice) {
      if (kept->struct_size) {
        *answer = *kept;
        return ZPFM_OK;
      }
      if (dialog) {
        *dialog = {sizeof *dialog, 1, 64, int64_t(1) << 30, 1, 1, offered ? 1 : 0};
        zpf_memory_request_limits(request, &dialog->most, &dialog->initial, &dialog->fits);
      }
      return ZPF_MEMORY_ASK;
    }
    int64_t limit = request->limit_gb;
    if (choice->save) {
      const int64_t parsed = zpf_memory_limit_parse(choice->limit, &limit);
      if (parsed != ZPFM_OK)
        return parsed;
    }
    *answer = {sizeof *answer, choice->skip ? ZPF_MEMORY_SKIP : ZPF_MEMORY_ALLOW, limit,
               choice->save ? 1 : 0};
    if (offered && choice->remember)
      *kept = {sizeof *kept, answer->action, limit, 0};
    return ZPFM_OK;
  });
}
// Upstream's OnContinue: the field's digits, a whole number up to 2^30.
int64_t zpf_memory_limit_parse(const char *text, int64_t *gb) {
  if (!text || !gb || !*text)
    return ZPFM_ERR_INVALID_ARG;
  int64_t value = 0;
  for (const char *c = text; *c; ++c) {
    if (*c < '0' || *c > '9')
      return ZPFM_ERR_INVALID_ARG;
    value = value * 10 + (*c - '0');
    if (value > (int64_t(1) << 30))
      return ZPFM_ERR_INVALID_ARG;
  }
  *gb = value;
  return ZPFM_OK;
}
int64_t zpf_memory_request_text(const ZpfMemoryRequest *request, ZpfTextLookup lookup, void *user, char *out,
                                int64_t capacity) {
  if (!request || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const bool fits = request->ram_gb <= 0 || request->ram_gb > request->required_gb;
    std::string text;
    if (!fits)
      text += t(ZPF_TEXT("The system cannot allocate the required amount of memory")) + "\n";
    text += t(ZPF_TEXT("The operation requires big amount of memory (RAM)."));
    // Each size isolated from right-to-left words (zpf::filled).
    const auto size = [&](int64_t gb, const char *what) {
      text += "\n" + zpf::filled("    %1 : " + t(what), gigabytes(gb, t));
    };
    size(request->required_gb, ZPF_TEXT("required memory usage size"));
    size(request->limit_gb, ZPF_TEXT("allowed memory usage limit"));
    if (!fits)
      size(request->ram_gb, ZPF_TEXT("RAM size"));
    // The item's and the archive's paths isolated as the sizes are.
    if (request->item && *request->item)
      text += "\n" + zpf::filled(t(ZPF_TEXT("File: %1")), request->item);
    if (request->archive && *request->archive) {
      const std::string doing = request->test ? t(ZPF_TEXT("Testing")) : t(ZPF_TEXT("Extracting"));
      text += "\n" + doing + ": " + zpf::isolated(request->archive, doing);
    }
    return zpf::copyText(text, out, capacity);
  });
}
int64_t zpf_memory_request_unit_text(const ZpfMemoryRequest *request, ZpfTextLookup lookup, void *user,
                                     char *out, int64_t capacity) {
  if (!request || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    return zpf::copyText(request->ram_gb > 0
                             ? t(ZPF_TEXT("GB / %1 GB (RAM)"), std::to_string(request->ram_gb).c_str())
                             : t(ZPF_TEXT("GB")),
                         out, capacity);
  });
}
zpf_progress_clock *zpf_progress_clock_of(zpf_progress *m) {
  return m ? &m->clock : nullptr;
}
int64_t zpf_progress_clock_elapsed(zpf_progress_clock *c) {
  if (!c)
    return -1;
  return zpf::entry_or(int64_t(-1), [c]() -> int64_t { return c->elapsed(); });
}
int64_t zpf_progress_clock_wait(zpf_progress_clock *c) {
  if (!c)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return c->wait([c] { return !c->paused && !c->confirming; }); });
}
int64_t zpf_progress_clock_may_ask(zpf_progress_clock *c) {
  if (!c)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::lock_guard<std::mutex> lock(c->mutex);
    if (c->cancelled)
      return ZPFM_ERR_ABORTED;
    return c->confirming && !c->finished ? 1 : ZPFM_OK;
  });
}
int64_t zpf_progress_clock_ask(zpf_progress_clock *c) {
  if (!c)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return c->wait([c] { return !c->confirming; }); });
}
}
