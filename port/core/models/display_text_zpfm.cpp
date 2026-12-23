// A panel's display text, as upstream's panel words it (PanelListNotify.cpp,
// PropIDUtils.cpp): sizes, times and the status bar's free space; and the
// replace question's times, worded as the panel's.
#include "../../abi/display/zpfm_display.h"
#include "../../abi/replace/zpfm_replace.h"
#include "../../abi/text/zpfm_text.h"
#include "display_text.hpp"
#include "text.hpp"
#include "../../../vendor/7zip/CPP/Common/MyWindows.h"
#include "../../../vendor/7zip/CPP/Windows/PropVariantConv.h"
#include "../../../vendor/7zip/CPP/7zip/PropID.h"
#include "../../../vendor/7zip/C/7zTypes.h"
#include <cstring>
#include <ctime>
#include <string>

bool zpf::size_prop(uint32_t p) {
  switch (p) {
  case kpidSize:
  case kpidPackSize:
  case kpidNumSubDirs:
  case kpidNumSubFiles:
  case kpidOffset:
  case kpidLinks:
  case kpidNumBlocks:
  case kpidNumVolumes:
  case kpidNumErrors:
  case kpidNumStreams:
  case kpidNumAltStreams:
  case kpidPhySize:
  case kpidHeadersSize:
  case kpidTotalSize:
  case kpidFreeSpace:
  case kpidClusterSize:
  case kpidAltStreamsSize:
  case kpidVirtualSize:
  case kpidUnpackSize:
  case kpidTotalPhySize:
  case kpidTailSize:
  case kpidEmbeddedStubSize:
    return true;
  default:
    return false;
  }
}

extern "C" int64_t zpf_display_size(uint64_t value, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t { return zpf::copyText(zpf::grouped(value), out, capacity); });
}

namespace {
// ZPF: upstream applies today's offset to every time. Its POSIX
// FileTimeToLocalFileTime (MyWindows.cpp) takes the bias of time(NULL), so in
// summer a January file shows an hour off; this is the offset at the time
// itself (localtime_r), thread-safe. False when the system cannot place it.
bool localTicks(uint64_t ticks, uint64_t &local) {
  constexpr int64_t kTicks = 10000000, k1601To1970 = INT64_C(11644473600);
  const int64_t seconds = int64_t(ticks / kTicks) - k1601To1970;
  const time_t at = time_t(seconds);
  struct tm parts{};
  if (int64_t(at) != seconds || !localtime_r(&at, &parts))
    return false;
  const int64_t offset = int64_t(parts.tm_gmtoff) * kTicks;
  if ((offset < 0 && uint64_t(-offset) > ticks) || (offset > 0 && ticks > UINT64_MAX - uint64_t(offset)))
    return false;
  local = ticks + uint64_t(offset);
  return true;
}
} // namespace

std::string zpf::time_text(uint64_t ticks, int64_t precision, int64_t tail, int level, bool utc) {
  char text[64];
  return std::string(text, time_text(ticks, precision, tail, level, utc, text));
}

size_t zpf::time_text(uint64_t ticks, int64_t precision, int64_t tail, int level, bool utc,
                      char *text) noexcept {
  // ConvertPropertyToShortString2 (PropIDUtils.cpp): the value's precision
  // caps the digits shown; a tail outside 0 to 99 or no precision is none.
  unsigned ns100 = 0;
  int digits = kTimestampPrintLevel_NTFS;
  if (precision > 0 && precision <= k_PropVar_TimePrec_1ns && tail >= 0 && tail < 100) {
    ns100 = unsigned(tail);
    if (precision == k_PropVar_TimePrec_Unix || precision == k_PropVar_TimePrec_DOS)
      digits = 0;
    else if (precision == k_PropVar_TimePrec_HighPrec)
      digits = 9;
    else {
      digits = int(precision) - int(k_PropVar_TimePrec_Base);
      if (digits < kTimestampPrintLevel_SEC)
        digits = kTimestampPrintLevel_NTFS;
    }
  }
  text[0] = 0;
  if (ticks == 0 && ns100 == 0)
    return 0;
  if (level > digits)
    level = digits;
  uint64_t shown = ticks;
  unsigned flags = utc ? kTimestampPrintFlags_Force_UTC : kTimestampPrintFlags_Force_LOCAL;
  if (!utc && localTicks(ticks, shown))
    flags = kTimestampPrintFlags_Force_UTC | kTimestampPrintFlags_DisableZ;
  FILETIME ft;
  ft.dwLowDateTime = DWORD(shown);
  ft.dwHighDateTime = DWORD(shown >> 32);
  if (!ConvertUtcFileTimeToString2(ft, ns100, text, level, flags))
    text[0] = 0;
  return std::strlen(text);
}

extern "C" int64_t zpf_display_time(uint64_t ticks, int64_t precision, int64_t tail, int64_t level,
                                    int64_t utc, char *out, int64_t capacity) {
  if (level < 0 || level > 4 || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  // The Time menu's levels (MyLoadMenu.cpp): day, minute, second, 100 ns, 1 ns.
  static const int levels[] = {kTimestampPrintLevel_DAY, kTimestampPrintLevel_MIN, kTimestampPrintLevel_SEC,
                               kTimestampPrintLevel_NTFS, kTimestampPrintLevel_NS};
  return zpf::entry([&]() -> int64_t {
    const std::string text = zpf::time_text(ticks, precision, tail, levels[level], utc != 0);
    return zpf::copyText(text, out, capacity);
  });
}

// Upstream's question (OverwriteDialog.cpp) words each time with
// ConvertUtcFileTimeToString: to the second, in UTC or local time as
// g_Timestamp_Show_UTC says, which View > Time > UTC sets for the panels too.
extern "C" int64_t zpf_replace_time(int64_t seconds, int64_t utc, char *out, int64_t capacity) {
  constexpr uint64_t kTicks = 10000000, k1601To1970 = UINT64_C(11644473600);
  // Seconds since 1601: a time before 1970 wraps back into range, one before
  // 1601 wraps far past FILETIME's range, as does one too late for it.
  const uint64_t since1601 = uint64_t(seconds) + k1601To1970;
  if (capacity < 0 || (!out && capacity) || since1601 > UINT64_MAX / kTicks)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string text = zpf::time_text(since1601 * kTicks, 0, 0, kTimestampPrintLevel_SEC, utc != 0);
    // Empty for 1601's first instant and for a time the system cannot place.
    return text.empty() ? ZPFM_ERR_INVALID_ARG : zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_time_menu_text(int64_t level, uint64_t now, int64_t utc, char *out, int64_t capacity) {
  if (!now) {
    timespec clock{};
    if (clock_gettime(CLOCK_REALTIME, &clock) != 0)
      return ZPFM_ERR_IO;
    // A FILETIME: 100 ns since 1601.
    now = (uint64_t(clock.tv_sec) + UINT64_C(11644473600)) * 10000000 + uint64_t(clock.tv_nsec) / 100;
  }
  return zpf_display_time(now, ZPF_DISPLAY_TIME_1NS, 0, level, utc, out, capacity);
}

extern "C" int64_t zpf_display_space_text(uint64_t available, uint64_t total, ZpfTextLookup lookup,
                                          void *user, char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const std::string text = zpf::filled(t(ZPF_TEXT("%1 available / %2 total")), zpf::unit_size(available, t),
                                         zpf::unit_size(total, t));
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_display_status_text(const ZpfDisplayStatus *status, int64_t part, const char *warning,
                                           const char *notice, ZpfTextLookup lookup, void *user, char *out,
                                           int64_t capacity) {
  if ((part != ZPF_DISPLAY_STATUS_COUNT && part != ZPF_DISPLAY_STATUS_SIZE) ||
      (status && status->struct_size != int64_t(sizeof *status)))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&]() -> std::string {
    const zpf::Text t{lookup, user};
    if (part == ZPF_DISPLAY_STATUS_SIZE)
      return !status || status->operated <= 0 ? std::string()
             : status->overflow               ? t(ZPF_TEXT("Unavailable"))
                                              : zpf::grouped(status->operated_size);
    if (warning && *warning)
      return warning;
    const std::string operated = std::to_string(status ? status->operated : 0),
                      total = std::to_string(status ? status->total : 0);
    const std::string words = t(ZPF_TEXT("%1 / %2 object(s) selected"));
    // %1 and %2 filled in one pass.
    std::string text;
    for (size_t i = 0; i < words.size(); ++i)
      if (words[i] == '%' && i + 1 < words.size() && (words[i + 1] == '1' || words[i + 1] == '2'))
        text += words[++i] == '1' ? operated : total;
      else
        text += words[i];
    if (status && status->hidden > 0) {
      std::string hidden = t(ZPF_TEXT("Selected items in collapsed folders: {0}"));
      const std::string count = std::to_string(status->hidden);
      for (size_t at = 0; (at = hidden.find("{0}", at)) != std::string::npos; at += count.size())
        hidden.replace(at, 3, count);
      text += "  " + hidden;
    }
    if (notice && *notice)
      text += std::string("  ") + notice;
    return text;
  });
}
