// Derived from 26.03 CompressDialog.cpp's format table and memory estimator.
// LGPL-2.1-or-later. No toolkit or engine-private types cross the C seam.
#include "../os/os_edge.hpp"
#include "../../abi/parts/zpfm_file_parts.h"
#include "../../abi/archive/zpfm_compress_advanced.h"
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/naming/zpfm_naming.h"
#include "compress_caps.hpp"
#include "volume_sizes.hpp"
#include "text.hpp"
#include "../ops/exception_barrier.hpp"
#include "../os/system_result.hpp"
extern "C" int64_t zpf_archive_volume_sizes_valid(const char *text) {
  return zpf::entry([&]() -> int64_t {
    std::vector<uint64_t> sizes;
    return zpf::volumeSizes(text, sizes) ? ZPFM_OK : ZPFM_ERR_INVALID_ARG;
  });
}
extern "C" int64_t zpf_archive_volume_size_small(const char *text) {
  return zpf::entry([&]() -> int64_t {
    std::vector<uint64_t> sizes;
    if (!zpf::volumeSizes(text, sizes))
      return ZPFM_ERR_INVALID_ARG;
    return !sizes.empty() && sizes.back() < (uint64_t(100) << 10) ? static_cast<int64_t>(sizes.back()) : 0;
  });
}
// CCompressDialog::OnOK: IsAsciiString for a ZIP password, and at most 99
// characters with an AES method.
static int64_t passwordCheck(const char *format, const char *method, std::string_view password) {
  if (!format || password.empty() || std::string_view(format) != "zip")
    return ZPFM_OK;
  for (const char c : password)
    if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7F)
      return ZPF_ARCHIVE_PASSWORD_ASCII;
  const std::string_view m = method ? method : "";
  const bool aes = m.size() >= 3 && (m[0] | 32) == 'a' && (m[1] | 32) == 'e' && (m[2] | 32) == 's';
  return aes && password.size() > 99 ? ZPF_ARCHIVE_PASSWORD_TOO_LONG : ZPFM_OK;
}
extern "C" int64_t zpf_archive_password_check(const char *format, const char *method, const char *password) {
  return password ? passwordCheck(format, method, password) : ZPFM_OK;
}
// Upstream's password fields cannot hold a NUL (a Win32 edit's text ends at
// one); ours refuse it rather than pass on the text before it.
extern "C" int64_t zpf_archive_password_check_text(const char *format, const char *method,
                                                   const char *password, int64_t length) {
  if (length < 0 || (!password && length))
    return ZPFM_ERR_INVALID_ARG;
  const std::string_view text(password ? password : "", static_cast<size_t>(length));
  if (text.find('\0') != std::string_view::npos)
    return ZPF_ARCHIVE_PASSWORD_NUL;
  return passwordCheck(format, method, text);
}
#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstring>
#include <functional>
#include <array>
#include <map>
#include <new>
#include <string>
#include <string_view>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/sysctl.h>
#else
#include <sched.h>
#endif
using I = int64_t;
static constexpr I MB = I(1) << 20, GB = I(1) << 30;
// A memory limit, as upstream's CMemUse keeps it: -1 automatic, a size in
// bytes (0 or more), or a percentage of the memory, p, as memoryPercent(p)
// (any percentage, 100 and above included).
static constexpr I memoryPercent(I p) {
  return -2 - p;
}
static constexpr bool isPercent(I limit) {
  return limit <= -2;
}
static constexpr I percentOf(I limit) {
  return -2 - limit;
}
// The bytes a limit allows of memory (upstream's Calc_From_Val_Percents,
// which saturates).
static I limitBytes(I limit, I memory) {
  if (!isPercent(limit))
    return limit;
  const I p = percentOf(limit);
  const I q = p / 100, r = p % 100;
  if (q && memory > INT64_MAX / q)
    return INT64_MAX;
  const I whole = memory * q, part = memory / 100 * r + memory % 100 * r / 100;
  return whole > INT64_MAX - part ? INT64_MAX : whole + part;
}
enum {
  Copy,
  Lzma,
  Lzma2,
  Ppmd,
  Bzip,
  Deflate,
  Deflate64,
  PpmdZip,
  Gnu,
  Posix
};
static const char *methods[] = {"Copy",    "LZMA",      "LZMA2", "PPMd", "BZip2",
                                "Deflate", "Deflate64", "PPMd",  "GNU",  "POSIX"};
struct Format {
  const char *name;
  int levels;
  std::vector<int> methods;
  bool solid, mt, encrypt, headers;
};
// The methods each format's dialog lists, the first its default (upstream's
// g_Formats, less Copy, Deflate and Deflate64, which SetMethod2 skips for 7z).
static const Format formats[] = {
    {"7z", 1023, {Lzma2, Lzma, Ppmd, Bzip}, true, true, true, true},
    {"zip", 683, {Deflate, Deflate64, Bzip, Lzma, PpmdZip}, false, true, true, false},
    {"gzip", 674, {Deflate}, false, false, false, false},
    {"bzip2", 682, {Bzip}, false, true, false, false},
    {"xz", 1022, {Lzma2}, true, true, false, false},
    {"tar", 1, {Gnu, Posix}, false, false, false, false},
    {"wim", 1, {}, false, false, false, false}};
struct Choice {
  I value;
  std::string text;
};
struct Field {
  std::vector<Choice> choices;
  I selected = 0;
};
// A choice that is set or left to the format (upstream's CBoolPair).
struct Pair {
  bool set = false, value = false;
};
// The Options dialog's choices for one format, as CFormatOptions keeps them:
// the time precision in upstream's numbers (-1 the format's own), each time
// stored or omitted when set, and the archive's time from the newest file.
struct Times {
  I precision = -1;
  Pair mtime, ctime, atime, latest;
};
// One format's remembered choices, as upstream's NCompression::CFormatOptions
// keeps them: -1 (and "") for automatic.
struct Remembered {
  I level = -1, dictionary = -1, order = -1, blockLog = -1, threads = -1;
  std::string method, memUse, encryption, options;
  Times times;
  // In the store, or chosen since: saved (upstream's m_RegistryInfo.Formats).
  bool stored = false;
};
struct zpf_compress {
  bool singleFile = true;
  I cpus, systemCpus, ram;
  std::string cpusText; // "/ N", or "/ N / M" of fewer than the system's M
  std::array<Field, ZPF_C_FIELD_COUNT> fields;
  // memLimit is the memory limit chosen, in the encoding of memoryPercent.
  I format = 0, level = 5, method = -1, dict = -1, word = -1, solid = -1, threads = -1, memLimit = -1,
    cipher = 0;
  // A remembered memory limit the list does not hold, which it lists in
  // order, as upstream's SetMemUseCombo; -1 for none.
  I customMemory = -1;
  zpf_compress_info info{};
  std::string comp, decomp;
  // After zpf_compress_load (a dialog's model): each format's choices, kept
  // while another is chosen (upstream's m_RegistryInfo.Formats).
  bool remembering = false;
  std::map<std::string, Remembered> remembered;
  std::string parameters;
  bool showPassword = false, encryptHeaders = false, email = false;
  // The Options dialog's: the format's times, and for every format the links
  // and the access time (upstream's CBool1 SymLinks, HardLinks, PreserveATime).
  Times times;
  bool symLinks = false, hardLinks = false, preserveATime = false;
};
static std::string sizeText(I n, bool usage = false) {
  if (n < 0)
    return "?";
  // The number with its unit, in the user's words.
  I unit = 1;
  const char *sized = ZPF_TEXT("%1 B");
  if (usage) {
    unit = n <= 16 * GB ? MB : n <= (I(64) << 40) ? GB : I(1) << 40;
    sized = unit == MB ? ZPF_TEXT("%1 MB") : unit == GB ? ZPF_TEXT("%1 GB") : ZPF_TEXT("%1 TB");
  } else if (n && n % GB == 0) {
    unit = GB;
    sized = ZPF_TEXT("%1 GB");
  } else if (n && n % MB == 0) {
    unit = MB;
    sized = ZPF_TEXT("%1 MB");
  } else if (n && n % 1024 == 0) {
    unit = 1024;
    sized = ZPF_TEXT("%1 KB");
  }
  // Rounded up, without overflow near INT64_MAX (a remembered limit can be).
  return zpf::user_text()(sized, std::to_string(n / unit + (n % unit != 0)).c_str());
}
// A size in the unit upstream's list gives it: a dictionary in MB when it is
// whole MiBs, else in KB or B (Combo_AddDict2, never GB); a memory limit in GB
// when it is whole GiBs of at least 2, else in MB (AddMemSize).
static std::string listSize(I n, bool memory) {
  I unit = 1;
  const char *sized = ZPF_TEXT("%1 B");
  if (memory && n >= 2 * GB && n % GB == 0) {
    unit = GB;
    sized = ZPF_TEXT("%1 GB");
  } else if (memory || n % MB == 0) {
    unit = MB;
    sized = ZPF_TEXT("%1 MB");
  } else if (n % 1024 == 0) {
    unit = 1024;
    sized = ZPF_TEXT("%1 KB");
  }
  return zpf::user_text()(sized, std::to_string(n / unit).c_str());
}
// The automatic entry's mark (upstream's k_Auto_Prefix).
static const std::string kAuto = "*  ";
static I chunk(I dict) {
  return (std::max(dict, std::clamp(dict * 4, MB, 256 * MB)) + MB - 1) / MB * MB;
}
static I memory(int f, int level, int method, I dict, I threads, I solid, I &dec) {
  dec = -1;
  if (level == 0) {
    dec = MB;
    return MB;
  }
  I size = (f == 0 && level >= 9) ? 29 * MB : 0;
  I zipThreads = 1;
  if (f == 1) {
    zipThreads = std::max<I>(1, threads / ((method == Lzma && threads > 1 && level >= 5) ? 2 : 1));
    if (zipThreads > 1)
      size += zipThreads * (I(sizeof(size_t)) << 23);
  }
  switch (method) {
  case Lzma:
  case Lzma2: {
    uint32_t d = uint32_t(std::min(dict, I(15) << 28)), h = d - 1;
    h |= h >> 1;
    h |= h >> 2;
    h |= h >> 4;
    h |= h >> 8;
    h >>= 1;
    if (h >= (1 << 24))
      h >>= 1;
    h |= (1 << 16) - 1;
    if (level < 5)
      h |= (256 << 10) - 1;
    ++h;
    I one = I(h) * 4 + I(d) * (level >= 5 ? 8 : 4) + 2 * MB;
    I sub = (threads > 1 && level >= 5) ? 2 : 1;
    if (sub == 2)
      one += 6 * MB;
    I blocks = threads / sub, cs = 0;
    if (method == Lzma2 && blocks != 1) {
      cs = chunk(d);
      if (f == 4 && solid != -1) {
        if (solid == INT64_MAX) {
          blocks = 1;
          cs = 0;
        } else if (solid > 0)
          cs = solid;
      }
    }
    if (!cs) {
      I b = I(d) + (1 << 16) + (sub > 1 ? MB : 0);
      b += b >> (b < GB ? 1 : 2);
      b = std::min(b, (I(1) << 32) - (1 << 16));
      size += blocks * (one + b);
    } else
      size += blocks * (one + cs) + (blocks + blocks / 8 + 1) * cs;
    dec = I(d) + 2 * MB;
    return size;
  }
  case Ppmd:
    dec = dict + 2 * MB;
    return size + dec;
  case PpmdZip:
    dec = dict + 2 * MB;
    return size + dec * threads;
  case Deflate:
  case Deflate64:
    dec = 2 * MB;
    return size + 4 * MB * zipThreads;
  case Bzip:
    dec = 7 * MB;
    return size + 10 * MB * threads;
  default:
    return -1;
  }
}
static void add(Field &f, I v, std::string s, I selected) {
  if (v == selected)
    f.selected = I(f.choices.size());
  f.choices.push_back({v, std::move(s)});
}
static void rebuild(zpf_compress &m) {
  for (auto &f : m.fields) {
    f.choices.clear();
    f.selected = 0;
  }
  const auto &fmt = formats[m.format];
  for (int i : {0, 3, 2, 5, 6, 4, 1})
    if (m.singleFile || i < 2 || i > 4)
      add(m.fields[ZPF_C_FORMAT], i, formats[i].name, m.format);
  static const char *levels[] = {"Store", "Fastest", "", "Fast", "", "Normal", "", "Maximum", "", "Ultra"};
  for (int i = 0; i < 10; i++)
    if (fmt.levels & (1 << i))
      add(m.fields[ZPF_C_LEVEL], i, std::to_string(i) + (levels[i][0] ? std::string(" - ") + levels[i] : ""),
          m.level);
  int method = m.method < 0 ? (fmt.methods.empty() ? Copy : fmt.methods[0]) : int(m.method);
  if (m.level == 0 && m.format != 5)
    method = Copy;
  // The default method only as the automatic entry, which passes none
  // (SetMethod2); none at Store, but for tar.
  auto &mf = m.fields[ZPF_C_METHOD];
  if (m.level || m.format == 5) {
    if (!fmt.methods.empty())
      add(mf, -1, kAuto + methods[fmt.methods[0]], m.method);
    for (size_t i = 1; i < fmt.methods.size(); ++i)
      add(mf, fmt.methods[i], methods[fmt.methods[i]], m.method);
  }
  I dict = 0, word = 0;
  switch (method) {
  case Lzma:
  case Lzma2:
    dict = I(1) << (m.level <= 4 ? m.level * 2 + 16 : std::min<I>(m.level + 20, sizeof(size_t) / 2 + 24));
    word = m.level < 7 ? 32 : 64;
    break;
  case Ppmd:
    dict = I(1) << (m.level + 19);
    word = m.level >= 9 ? 32 : m.level >= 7 ? 16 : m.level >= 5 ? 6 : 4;
    break;
  case PpmdZip:
    dict = I(1) << (m.level + 19);
    word = m.level + 3;
    break;
  case Deflate:
  case Deflate64:
    dict = method == Deflate ? 32768 : 65536;
    word = m.level >= 9 ? 128 : m.level >= 7 ? 64 : 32;
    break;
  case Bzip:
    dict = (m.level >= 5 ? 900 : m.level >= 3 ? 500 : 100) * 1024;
    break;
  }
  // Upstream's lists (SetDictionary2): sizes 2 and 3 times a power of two,
  // from 64 KB for LZMA and 1 MB for PPMd, the largest LZMA one held to 3840
  // MB; powers of two for ZIP's PPMd; 100 KB steps for BZip2; Deflate only its
  // own. A level without a method (Store) lists none.
  if (dict) {
    auto &df = m.fields[ZPF_C_DICT];
    add(df, -1, kAuto + listSize(dict, false), m.dict);
    if (method == Bzip) {
      for (I d = 100 * 1024; d <= 900 * 1024; d += 100 * 1024)
        add(df, d, listSize(d, false), m.dict);
    } else if (method == PpmdZip) {
      for (int log = 20; log <= 28; ++log)
        add(df, I(1) << log, listSize(I(1) << log, false), m.dict);
    } else if (method == Lzma || method == Lzma2 || method == Ppmd) {
      const bool lzma = method != Ppmd;
      const I last = lzma ? I(1) << (20 + sizeof(size_t) / 4 * 6) : I(1) << (29 + sizeof(size_t) / 8);
      for (int i = lzma ? 30 : 38; i <= 62; ++i) {
        if ((i < 38 && i != 30 && i != 34) || i == 39)
          continue;
        const I d = I(2 + (i & 1)) << (i / 2);
        add(df, lzma ? std::min(d, I(15) << 28) : d, listSize(lzma ? std::min(d, I(15) << 28) : d, false),
            m.dict);
        if (d >= last)
          break;
      }
    }
    if (m.dict != -1)
      dict = m.dict;
  }
  if (word) {
    auto &wf = m.fields[ZPF_C_WORD];
    add(wf, -1, kAuto + std::to_string(word), m.word);
    if (method == Ppmd) {
      for (int w : {2, 3, 4, 5, 6, 7, 8, 10, 12, 14, 16, 20, 24, 28, 32})
        add(wf, w, std::to_string(w), m.word);
    } else if (method == PpmdZip) {
      for (int w = 2; w <= 16; w++)
        add(wf, w, std::to_string(w), m.word);
    } else {
      for (int w : {8, 12, 16, 24, 32, 48, 64, 96, 128, 192, 256})
        add(wf, w, std::to_string(w), m.word);
      int last = method == Deflate ? 258 : method == Deflate64 ? 257 : 273;
      add(wf, last, std::to_string(last), m.word);
    }
    if (m.word != -1)
      word = m.word;
  }
  I solid = 0;
  if (fmt.solid && m.level) {
    // SetSolidBlockSize2: 128 dictionaries, a BZip2 one taken in whole
    // 100000-byte blocks.
    const I blocks = method == Bzip ? std::max<I>(dict / 100000, 1) * 100000 : dict;
    solid = m.format == 4     ? chunk(dict)
            : method == Lzma2 ? std::clamp(chunk(dict) * 64, 16 * MB, 16 * GB)
                              : std::clamp(blocks * 128, 16 * MB, 4 * GB);
    auto &sf = m.fields[ZPF_C_SOLID];
    add(sf, -1, kAuto + sizeText(solid), m.solid);
    if (m.format == 0)
      add(sf, 0, "Non-solid", m.solid);
    for (int i = 20; i <= 36; i++)
      add(sf, I(1) << i, sizeText(I(1) << i), m.solid);
    add(sf, INT64_MAX, "Solid", m.solid);
    if (m.solid != -1)
      solid = m.solid;
  }
  const I reduced = std::max(m.ram, 64 * MB);
  I limit = limitBytes(m.memLimit == -1 ? memoryPercent(80) : m.memLimit, reduced), threads = 1;
  if (m.format < 5) {
    // SetMemUseCombo: a remembered limit the list lacks goes in its place,
    // a percentage over 100 after 100%.
    auto &mem = m.fields[ZPF_C_MEM_LIMIT];
    add(mem, -1, kAuto + "80%", m.memLimit);
    const I custom = m.customMemory;
    bool placed = custom == -1;
    for (I pct = 10; pct <= 100; pct += 10) {
      if (!placed && isPercent(custom) && percentOf(custom) < pct) {
        add(mem, custom, std::to_string(percentOf(custom)) + "%", m.memLimit);
        placed = true;
      }
      add(mem, memoryPercent(pct), std::to_string(pct) + "%", m.memLimit);
    }
    if (!placed && isPercent(custom)) {
      add(mem, custom, std::to_string(percentOf(custom)) + "%", m.memLimit);
      placed = true;
    }
    for (int i = 54; i <= int((20 + sizeof(size_t) * 3 - 1) * 2); i++) {
      I bytes = I(2 + (i & 1)) << (i / 2);
      if (!placed && custom < bytes) {
        add(mem, custom, listSize(custom, true), m.memLimit);
        placed = true;
      }
      add(mem, bytes, listSize(bytes, true), m.memLimit);
    }
    if (!placed)
      add(mem, custom, listSize(custom, true), m.memLimit);
  }
  if (fmt.mt) {
    // Store in 7z has no method, and as upstream's a method it does not know.
    I max = m.format == 1     ? (I(8) << (sizeof(size_t) / 2))
            : m.format == 0 && m.level == 0 ? m.systemCpus * 2
            : method == Lzma2 ? 512
            : method == Lzma  ? 2
            : method == Bzip  ? 64
                              : 1;
    threads = std::min(m.cpus, max);
    if (m.ram && (m.format == 1 || method == Lzma2)) {
      I sub = (method == Lzma2 && m.level >= 5 && threads > 1) ? 2 : 1;
      if (sub == 2)
        threads = std::max<I>(2, threads / 2 * 2);
      I dec;
      while (threads > sub &&
             memory(int(m.format), int(m.level), method, dict, threads, m.solid, dec) > limit)
        threads -= sub;
    }
    auto &tf = m.fields[ZPF_C_THREADS];
    add(tf, -1, kAuto + std::to_string(threads), m.threads);
    if (max != 1 || threads != 1)
      for (I t = 1; t <= std::min(max, m.systemCpus * 2); t++)
        add(tf, t, std::to_string(t), m.threads);
    if (m.threads != -1)
      threads = m.threads;
  }
  if (fmt.encrypt) {
    if (m.format == 1)
      add(m.fields[ZPF_C_CIPHER], 0, "ZipCrypto", m.cipher);
    add(m.fields[ZPF_C_CIPHER], m.format == 1 ? 1 : 0, "AES-256", m.cipher);
  }
  I dec, comp = memory(int(m.format), int(m.level), method, dict, threads, m.solid, dec);
  m.comp = sizeText(comp, true);
  m.decomp = sizeText(dec, true);
  if (comp >= 0 && m.ram)
    m.comp += " / " + sizeText(limit, true) + " / " + sizeText(m.ram, true);
  m.info = {1,
            (fmt.encrypt ? ZPF_C_ENCRYPT : 0) | (fmt.headers ? ZPF_C_HEADERS : 0) |
                ((m.format == 0 && (method == Copy || method == Lzma || method == Lzma2 || method == Ppmd))
                     ? ZPF_C_SFX
                     : 0) |
                (m.format < 5 ? ZPF_C_MEMORY : 0) | (zpf::volumes(fmt.name) ? ZPF_C_VOLUMES : 0),
            comp,
            dec,
            limit,
            m.ram,
            threads,
            dict,
            word,
            solid,
            nullptr,
            nullptr};
}
// The memory limit as upstream's registry keeps it (AddMemComboItem): "80%",
// or a size in whole GiB ("4G") or MiB ("1536M").
static std::string memUseSpec(I limit) {
  if (limit == -1)
    return {};
  if (isPercent(limit))
    return std::to_string(percentOf(limit)) + "%";
  if (limit >= (I(1) << 31) && limit % GB == 0)
    return std::to_string(limit / GB) + "G";
  return std::to_string(limit / MB) + "M";
}
// Upstream's ParseMemUse: a percentage ("80%", "p80"), or a size in bytes
// with an optional B, K, M, G or T; false when it cannot be read.
static bool memUseValue(const std::string &text, I &limit) {
  std::string_view s = text;
  bool percent = false;
  if (!s.empty() && (s[0] | 32) == 'p') {
    percent = true;
    s.remove_prefix(1);
  }
  // Read as upstream reads it (UInt64); a size beyond what the model holds
  // allows what INT64_MAX bytes do, a percentage beyond 2^62 what 2^62 does:
  // all there is.
  uint64_t n = 0;
  const auto r = std::from_chars(s.data(), s.data() + s.size(), n);
  if (r.ec != std::errc())
    return false;
  const auto bytes = [](uint64_t value) {
    return I(std::min<uint64_t>(value, uint64_t(INT64_MAX)));
  };
  s.remove_prefix(size_t(r.ptr - s.data()));
  if (percent || s == "%") {
    if (percent && !s.empty())
      return false;
    limit = memoryPercent(I(std::min<uint64_t>(n, uint64_t(1) << 62)));
    return true;
  }
  if (s.empty() || (s.size() == 1 && (s[0] | 32) == 'b')) {
    limit = bytes(n);
    return true;
  }
  int bits = 0;
  switch (s[0] | 32) {
  case 'k':
    bits = 10;
    break;
  case 'm':
    bits = 20;
    break;
  case 'g':
    bits = 30;
    break;
  case 't':
    bits = 40;
    break;
  default:
    return false;
  }
  if (s.size() > 2 || (s.size() == 2 && (s[1] | 32) != 'b') || n >= (uint64_t(1) << (64 - bits)))
    return false;
  limit = bytes(n << bits);
  return true;
}
// The current format's choices, as upstream's SaveOptionsInMem keeps them.
static Remembered current(const zpf_compress &m) {
  Remembered r;
  r.stored = true;
  r.level = m.level;
  r.method = m.method < 0 ? "" : methods[m.method];
  r.dictionary = m.dict < 0 ? -1 : m.dict > I(UINT32_MAX) ? -2 : m.dict;
  r.order = m.word;
  if (m.solid >= 0) {
    if (m.solid == INT64_MAX)
      r.blockLog = 64;
    else if (m.solid == 0)
      r.blockLog = 0;
    else
      for (I log = 0; log < 63; ++log)
        if ((I(1) << log) == m.solid)
          r.blockLog = log;
  }
  r.threads = m.threads;
  r.memUse = memUseSpec(m.memLimit);
  // GetEncryptionMethodSpec: the method's text without '-', unless it is the
  // format's default (ZipCrypto for ZIP, AES-256 for 7z).
  if (m.format == 1 && m.cipher == 1)
    r.encryption = "AES256";
  r.options = m.parameters;
  r.times = m.times;
  return r;
}
// The largest choice of a field not above value (upstream's
// SetNearestSelectComboBox), -1 (automatic) when there is none.
static I nearest(const Field &f, I value) {
  I best = -1;
  for (const auto &c : f.choices)
    if (c.value >= 0 && c.value <= value && c.value > best)
      best = c.value;
  return best;
}
static bool offered(const Field &f, I value) {
  for (const auto &c : f.choices)
    if (c.value == value)
      return true;
  return false;
}
// A format's remembered choices applied to the model, as upstream's
// FormatChanged reads them back: the level nearest below the saved one, the
// method by name, its dictionary, order and block size only with the method
// they were chosen with (IsMethodEqualTo), and the rest when offered.
static void restore(zpf_compress &m, const Remembered &r) {
  const auto &fmt = formats[m.format];
  // SetLevel2: automatic is 5, a value above 9 is 9.
  const I wanted = r.level == -1 ? 5 : r.level < 0 ? 9 : std::min<I>(r.level, 9);
  I level = -1, lowest = -1;
  for (int i = 0; i < 10; ++i)
    if (fmt.levels & (1 << i)) {
      if (lowest < 0)
        lowest = i;
      if (i <= wanted)
        level = i;
    }
  m.level = level >= 0 ? level : std::max<I>(lowest, 0);
  // SetMethod2 and IsMethodEqualTo compare names without case.
  auto sameName = [](std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return (x | 32) == (y | 32); });
  };
  // The format's default method is its automatic entry.
  m.method = -1;
  for (size_t i = 1; i < fmt.methods.size(); ++i)
    if (!r.method.empty() && sameName(r.method, methods[fmt.methods[i]]))
      m.method = fmt.methods[i];
  m.dict = m.word = m.solid = m.threads = m.memLimit = m.customMemory = -1;
  m.cipher = 0;
  rebuild(m);
  // A level that lists no method (Store) keeps none.
  if (m.method >= 0 && !offered(m.fields[ZPF_C_METHOD], m.method)) {
    m.method = -1;
    rebuild(m);
  }
  // IsMethodEqualTo: an automatic choice saved is the automatic entry; a
  // method saved by name is the one the dialog uses, the default included.
  const bool listed = !m.fields[ZPF_C_METHOD].choices.empty();
  const std::string chosen = !listed ? "" : methods[m.method < 0 ? fmt.methods[0] : int(m.method)];
  const bool sameMethod = r.method.empty() ? !listed || m.method < 0 : sameName(chosen, r.method);
  // SetDictionary2 and SetOrder2: the largest value not above the saved one,
  // else the smallest offered.
  auto nearestOrFirst = [](const Field &f, I value) {
    const I best = nearest(f, value);
    if (best >= 0)
      return best;
    for (const auto &c : f.choices)
      if (c.value >= 0)
        return c.value;
    return I(-1);
  };
  if (sameMethod) {
    if (r.dictionary != -1)
      m.dict = nearestOrFirst(m.fields[ZPF_C_DICT], r.dictionary == -2 ? INT64_MAX : r.dictionary);
    if (r.order != -1)
      m.word = nearestOrFirst(m.fields[ZPF_C_WORD], r.order);
    if (r.blockLog >= 0) {
      const I solid = r.blockLog == 64  ? INT64_MAX
                      : r.blockLog == 0 ? 0
                      : r.blockLog < 63 ? I(1) << r.blockLog
                                        : -1;
      if (offered(m.fields[ZPF_C_SOLID], solid))
        m.solid = solid;
    }
  }
  // SetNumThreads2: the thread count only with the method it was chosen with.
  if (sameMethod && r.threads > 0 && offered(m.fields[ZPF_C_THREADS], r.threads))
    m.threads = r.threads;
  // A limit the list does not offer is listed in its place (SetMemUseCombo).
  I limit = -1;
  if (!r.memUse.empty() && m.format < 5 && memUseValue(r.memUse, limit)) {
    // A size listed in its place is the whole MBs its label gives
    // (AddMemSize), which upstream passes and saves.
    if (!isPercent(limit))
      limit = limit / MB * MB;
    if (!offered(m.fields[ZPF_C_MEM_LIMIT], limit))
      m.customMemory = limit;
    m.memLimit = limit;
  }
  // SetEncryptionMethod: AES-256 for ZIP when the saved method starts "aes".
  if (m.format == 1 && r.encryption.size() >= 3 && sameName(r.encryption.substr(0, 3), "aes"))
    m.cipher = 1;
  m.parameters = r.options;
  // The Options dialog's times; a precision the format does not list is left
  // to the format (its handler would refuse it).
  m.times = r.times;
  if (m.times.precision >= 0 &&
      (m.times.precision > 3 || !(zpf::time_precisions(fmt.name) & (I(1) << m.times.precision))))
    m.times.precision = -1;
  rebuild(m);
}
extern "C" int zpf_compress_parameters(const zpf_compress *m, const char *input,
                                       zpf_compress_parameter_fn emit, void *user, char *diagnostic,
                                       I capacity) {
  return zpf_compress_parameters_text(m, input, emit, user, diagnostic, capacity, nullptr, nullptr);
}
// The Parameters text as upstream's dialog hands it on (UpdateGUI.cpp,
// SplitOptionsToStrings): words separated by spaces, a leading "-m" taken off
// a word longer than two characters.
static std::vector<std::string> parameterWords(std::string_view text) {
  std::vector<std::string> out;
  size_t at = 0;
  while (at < text.size()) {
    const size_t space = text.find(' ', at);
    std::string word(text.substr(at, space == std::string_view::npos ? std::string_view::npos : space - at));
    at = space == std::string_view::npos ? text.size() : space + 1;
    if (word.empty())
      continue;
    if (word.size() > 2 && word[0] == '-' && (word[1] | 32) == 'm')
      word.erase(0, 2);
    out.push_back(std::move(word));
  }
  return out;
}
// As upstream's IsThereMethodOverride: for 7z a word whose leading number is
// 0 (or that has none) followed by '='; for the others a word beginning "m=".
// The dialog's method, dictionary and word size are then not passed.
static bool methodOverride(bool seven, std::string_view text) {
  for (const auto &word : parameterWords(text)) {
    if (seven) {
      size_t digits = 0;
      while (digits < word.size() && word[digits] == '0')
        ++digits;
      if (digits < word.size() && word[digits] == '=')
        return true;
    } else if (word.size() >= 2 && word[0] == 'm' && word[1] == '=') {
      return true;
    }
  }
  return false;
}
extern "C" int zpf_compress_parameters_text(const zpf_compress *m, const char *input,
                                            zpf_compress_parameter_fn emit, void *user, char *diagnostic,
                                            I capacity, ZpfTextLookup lookup, void *textUser) {
  return zpf::entry_or(-1, [&]() -> int {
    try {
      const zpf::Text t{lookup, textUser};
      if (capacity < 0 || (capacity > 0 && !diagnostic))
        return -1;
      auto fail = [&](const std::string &message) {
        zpf::copyText(message, diagnostic, capacity);
        return -1;
      };
      if (capacity > 0)
        diagnostic[0] = 0;
      if (!m || !input)
        return fail(t(ZPF_TEXT("Missing compression model or parameter text.")));
      // The text is saved with the settings and read back: it is held to a size
      // (docs/limitations.md). Upstream checks nothing else; the engine refuses
      // what it does not take.
      if (std::strlen(input) > 4096)
        return fail(t(ZPF_TEXT("Parameters exceed 4096 bytes.")));
      // ParseAndAddPropertires: each word split at its first '=' into a name and
      // a value, empty without '='.
      if (emit)
        for (const auto &word : parameterWords(input)) {
          const size_t equal = word.find('=');
          const std::string name = word.substr(0, equal);
          const std::string value = equal == std::string::npos ? std::string() : word.substr(equal + 1);
          if (emit(user, name.c_str(), 0, value.c_str()))
            return -2;
        }
      return 0;
    } catch (const std::bad_alloc &) {
      // Without memory for the message: its translation if the lookup has one,
      // else its source text, copied without allocating.
      static const char source[] = ZPF_TEXT("Cannot allocate compression parameters.");
      const char *message = nullptr;
      try {
        message = lookup ? lookup(textUser, source, nullptr) : nullptr;
      } catch (...) {
        // A lookup that itself runs out of memory: the source text.
      }
      if (!message)
        message = source;
      zpf::copyText(message, std::strlen(message), diagnostic, capacity);
      return -1;
    }
  });
}
// This machine's CPUs (those this process may run on, as upstream's
// NSystem::GetNumberOfProcessors) and memory (GetRamSize); 0 when unknown.
static I hardwareCpus() {
#ifdef __APPLE__
  int n = 0;
  size_t size = sizeof n;
  if (sysctlbyname("hw.activecpu", &n, &size, nullptr, 0) == 0 && n > 0)
    return n;
#else
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof set, &set) == 0 && CPU_COUNT(&set) > 0)
    return CPU_COUNT(&set);
#endif
  const long online = sysconf(_SC_NPROCESSORS_ONLN);
  return online > 0 ? I(online) : 1;
}
// The system's threads, of which this process may run on fewer (Linux).
static I systemCpus() {
  const long online = sysconf(_SC_NPROCESSORS_ONLN);
  return online > 0 ? I(online) : 1;
}
int64_t zpf::hardware_ram() {
#ifdef __APPLE__
  uint64_t bytes = 0;
  size_t size = sizeof bytes;
  if (sysctlbyname("hw.memsize", &bytes, &size, nullptr, 0) == 0)
    return I(std::min<uint64_t>(bytes, uint64_t(1) << 60));
  return 0;
#else
  const long pages = sysconf(_SC_PHYS_PAGES), page = sysconf(_SC_PAGESIZE);
  if (pages <= 0 || page <= 0)
    return 0;
  return I(std::min<uint64_t>(uint64_t(pages) * uint64_t(page), uint64_t(1) << 60));
#endif
}
extern "C" int zpf_compress_open(I version, I cpus, I ram, zpf_compress **out) {
  I system = cpus;
  if (cpus == 0) {
    cpus = std::min<I>(hardwareCpus(), 65536);
    system = std::max(cpus, std::min<I>(systemCpus(), 65536));
  }
  if (ram == -1)
    ram = zpf::hardware_ram();
  if (!out || version != 1 || cpus < 1 || cpus > 65536 || ram < 0 || ram > (I(1) << 60))
    return -1;
  return int(zpf::entry([&]() -> int64_t {
    auto *m = new zpf_compress;
    try {
      m->cpus = cpus;
      m->systemCpus = system;
      m->cpusText = "/ " + std::to_string(cpus);
      if (system != cpus)
        m->cpusText += " / " + std::to_string(system);
      m->ram = sizeof(size_t) == 4 ? std::min<I>(ram, I(7) << 28) : ram;
      rebuild(*m);
    } catch (...) {
      delete m;
      throw;
    }
    *out = m;
    return 0;
  }));
}
extern "C" void zpf_compress_close(zpf_compress *m) {
  delete m;
}
extern "C" int zpf_compress_set_single_file(zpf_compress *m, I single) {
  if (!m || (single != 0 && single != 1))
    return -1;
  return int(zpf::entry([&]() -> int64_t {
    auto next = *m;
    next.singleFile = single != 0;
    if (!next.singleFile && next.format >= 2 && next.format <= 4) {
      if (next.remembering)
        next.remembered[formats[next.format].name] = current(*m);
      next.format = 0;
      next.level = 5;
      next.cipher = 0;
      next.method = next.dict = next.word = next.solid = next.threads = next.memLimit = next.customMemory =
          -1;
      next.times = {};
      rebuild(next);
      const auto saved = next.remembered.find(formats[0].name);
      if (next.remembering && saved != next.remembered.end())
        restore(next, saved->second);
    }
    rebuild(next);
    *m = std::move(next);
    return 0;
  }));
}

extern "C" int64_t zpf_compress_single_input(const char *directory, const char *const *names, int64_t count) {
  return zpf::entry([&]() -> int64_t {
    if (!directory || (!names && count) || count < 0)
      return ZPFM_ERR_INVALID_ARG;
    if (count != 1)
      return 0;
    if (!names[0] || !*names[0])
      return ZPFM_ERR_INVALID_ARG;
    std::string path = directory;
    if (path.empty() || path.back() != '/')
      path += '/';
    path += names[0];
    // As upstream's UpdateGUI: the item itself, a link not followed.
    struct stat st{};
    if (zpf::os::lstat(path.c_str(), &st)) {
      const int why = errno;
      return why == ENOENT || why == ENOTDIR ? 0 : zpf::system_result(ZPFM_ERR_INTERNAL, why);
    }
    return S_ISDIR(st.st_mode) ? 0 : 1;
  });
}
extern "C" int zpf_compress_info_get(const zpf_compress *m, zpf_compress_info *out) {
  if (!m || !out)
    return -1;
  *out = m->info;
  // Compress and email offers no volumes; Reenter is compared only while the
  // password is hidden.
  if (m->email)
    out->caps &= ~int64_t(ZPF_C_VOLUMES);
  if ((out->caps & ZPF_C_ENCRYPT) && !m->showPassword)
    out->caps |= ZPF_C_REENTER;
  out->compress_text = m->comp.c_str();
  out->decompress_text = m->decomp.c_str();
  return 0;
}
extern "C" int zpf_compress_field(const zpf_compress *m, int f, I *count, I *selected, I *enabled) {
  if (!m || f < 0 || f >= ZPF_C_FIELD_COUNT || !count || !selected || !enabled)
    return -1;
  const auto &x = m->fields[f];
  *count = I(x.choices.size());
  *selected = x.selected;
  // As upstream's, which disables only what belongs to an encryption the
  // format does not have.
  *enabled = f != ZPF_C_CIPHER || m->info.caps & ZPF_C_ENCRYPT;
  return 0;
}
extern "C" const char *zpf_compress_choice(const zpf_compress *m, int f, I i) {
  if (!m || f < 0 || f >= ZPF_C_FIELD_COUNT || i < 0 || size_t(i) >= m->fields[f].choices.size())
    return nullptr;
  return m->fields[f].choices[size_t(i)].text.c_str();
}
extern "C" int zpf_compress_select(zpf_compress *m, int f, I i) {
  if (!zpf_compress_choice(m, f, i))
    return -1;
  return int(zpf::entry([&]() -> int64_t {
    I v = m->fields[f].choices[size_t(i)].value;
    // The format already selected is no change: its choices stay.
    if (f == ZPF_C_FORMAT && v == m->format)
      return 0;
    auto next = *m;
    I *props[] = {&next.format, &next.level,   &next.method,   &next.dict,  &next.word,
                  &next.solid,  &next.threads, &next.memLimit, &next.cipher};
    *props[f] = v;
    if (f == ZPF_C_FORMAT) {
      next.level = formats[v].levels & (1 << 5) ? 5 : 0;
      next.cipher = 0;
      // The memory limit and the Options dialog's times are each format's own
      // (upstream's MemUse, TimePrec, MTime, ...): a format starts from the
      // automatic ones, or its remembered ones (restore).
      next.memLimit = next.customMemory = -1;
      next.times = {};
    }
    if (f <= ZPF_C_LEVEL)
      next.method = -1;
    if (f <= ZPF_C_METHOD) {
      next.dict = next.word = next.solid = next.threads = -1;
    }
    // A dictionary chosen takes a block size back to automatic, unless it is
    // Non-solid or Solid (upstream's Reset_BlockLogSize).
    if (f == ZPF_C_DICT && next.solid != 0 && next.solid != INT64_MAX)
      next.solid = -1;
    rebuild(next);
    // Once the choices are remembered, the format left keeps its own and the
    // new one gets its own, or its defaults and no parameters.
    if (f == ZPF_C_FORMAT && next.remembering) {
      next.remembered[formats[m->format].name] = current(*m);
      const auto saved = next.remembered.find(formats[v].name);
      if (saved != next.remembered.end())
        restore(next, saved->second);
      else
        next.parameters.clear();
    }
    *m = std::move(next);
    return 0;
  }));
}

extern "C" int64_t zpf_compress_choice_text(const zpf_compress *m, int field, I index, ZpfTextLookup lookup,
                                            void *user, char *out, I capacity) {
  const char *raw = zpf_compress_choice(m, field, index);
  if (!raw || capacity < 0 || (capacity > 0 && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string value = raw;
    const I id = m->fields[field].choices[index].value;
    if (field == ZPF_C_LEVEL) {
      static const char *levels[] = {ZPF_TEXT("%1 - Store"),
                                     ZPF_TEXT("%1 - Fastest"),
                                     nullptr,
                                     ZPF_TEXT("%1 - Fast"),
                                     nullptr,
                                     ZPF_TEXT("%1 - Normal"),
                                     nullptr,
                                     ZPF_TEXT("%1 - Maximum"),
                                     nullptr,
                                     ZPF_TEXT("%1 - Ultra")};
      if (id >= 0 && id < 10 && levels[id])
        value = t(levels[id], std::to_string(id).c_str());
    } else if (field == ZPF_C_SOLID) {
      if (id == 0)
        value = t(ZPF_TEXT("Non-solid"));
      else if (id == INT64_MAX)
        value = t(ZPF_TEXT("Solid"));
    }
    return zpf::copyText(value, out, capacity);
  });
}

// The Add to Archive dialog's archive path (naming policy, zpfm_naming.h),
// here beside the dialog's model so that a frontend's dialog links it alone.
extern "C" int64_t zpf_archive_final_path(const char *directory, const char *name, const char *extension,
                                          char *out, int64_t capacity) {
  if (!name || !extension || capacity < 0)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string text = zpf::trimmed(name);
    if (text.empty() || text.back() == '/')
      return ZPFM_ERR_INVALID_ARG;
    std::string path = text;
    if (text.front() != '/') {
      if (!directory || directory[0] != '/')
        return ZPFM_ERR_INVALID_ARG;
      path = std::string(directory) + "/" + text;
    }
    // GetFullPath: "." and ".." resolved by name; ".." above the root fails.
    std::vector<std::string> parts;
    for (size_t at = 0; at <= path.size();) {
      const auto next = std::min(path.find('/', at), path.size());
      const std::string part = path.substr(at, next - at);
      at = next + 1;
      if (part.empty() || part == ".")
        continue;
      if (part == "..") {
        if (parts.empty())
          return ZPFM_ERR_INVALID_ARG;
        parts.pop_back();
        continue;
      }
      parts.push_back(part);
    }
    if (parts.empty())
      return ZPFM_ERR_INVALID_ARG;
    // CArchivePath::ParseFromPath, smart mode: the format's extension for a
    // name without a dot; a trailing dot means no extension.
    auto &leaf = parts.back();
    if (leaf.find('.') == std::string::npos) {
      if (*extension)
        leaf += std::string(".") + extension;
    } else if (leaf.back() == '.') {
      leaf.pop_back();
      // "..." must not become a dot name.
      if (leaf.empty() || leaf == "." || leaf == "..")
        return ZPFM_ERR_INVALID_ARG;
    }
    std::string result;
    for (const auto &part : parts)
      result += "/" + part;
    const auto length = static_cast<int64_t>(result.size());
    if (out && capacity > length)
      std::memcpy(out, result.c_str(), result.size() + 1);
    return length;
  });
}

// ---------------------------------------------------------- Add to Archive
// The dialog's policy, shared by both frontends: the archive's name, what a
// format offers, the remembered choices, the engine properties and the checks
// of OK, in upstream's order.

static bool keepsName(std::string_view format) {
  // Upstream's Flags_KeepName handlers: the archive is named after the file.
  return format == "gzip" || format == "bzip2" || format == "xz";
}
extern "C" const char *zpf_archive_extension(const char *format) {
  if (!format)
    return nullptr;
  const std::string_view f = format;
  if (f == "gzip")
    return "gz";
  if (f == "bzip2")
    return "bz2";
  for (const auto &x : formats)
    if (f == x.name)
      return x.name;
  return nullptr;
}
// The extensions each format registers (its handler's REGISTER_ARC_IO,
// vendor/7zip/CPP/7zip/Archive), which upstream's FindExtension matches.
static const std::vector<const char *> &formatExtensions(const char *format) {
  static const std::map<std::string_view, std::vector<const char *>> table = {
      {"7z", {"7z"}},
      {"zip",
       {"zip", "z01", "zipx", "jar", "xpi", "odt", "ods", "docx", "xlsx", "epub", "ipa", "apk", "appx"}},
      {"gzip", {"gz", "gzip", "tgz", "tpz", "apk"}},
      {"bzip2", {"bz2", "bzip2", "tbz2", "tbz"}},
      {"xz", {"xz", "txz"}},
      {"tar", {"tar", "ova"}},
      {"wim", {"wim", "swm", "esd", "ppkg"}}};
  static const std::vector<const char *> none;
  const auto found = table.find(format);
  return found == table.end() ? none : found->second;
}
// Letter case aside, as FindExtension: the lists are ASCII, which no other
// character folds to there.
static bool hasExtension(const char *format, const std::string &ext) {
  for (const std::string_view one : formatExtensions(format))
    if (one.size() == ext.size() && std::equal(one.begin(), one.end(), ext.begin(), [](char a, char b) {
          return a == (b >= 'A' && b <= 'Z' ? char(b - 'A' + 'a') : b);
        }))
      return true;
  return false;
}
extern "C" int64_t zpf_compress_format_for_path(const zpf_compress *m, const char *path, int64_t *index) {
  if (!m || !path || !index)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    *index = -1;
    // GetExtDotPos: a dot after the name's first character.
    const std::string p = path;
    const size_t dot = p.rfind('.'), slash = p.rfind('/');
    if (dot == std::string::npos || (slash != std::string::npos && dot <= slash + 1) || dot == 0)
      return ZPFM_OK;
    const std::string ext = p.substr(dot + 1);
    if (hasExtension(formats[m->format].name, ext))
      return ZPFM_OK;
    const auto &choices = m->fields[ZPF_C_FORMAT].choices;
    for (size_t i = 0; i < choices.size(); ++i)
      if (hasExtension(formats[choices[i].value].name, ext)) {
        *index = int64_t(i);
        break;
      }
    return ZPFM_OK;
  });
}
// Browse ("..."), as upstream's OnButtonSetArchive: a filter for each format
// the dialog offers, then the archives of them all, then all files.
extern "C" int64_t zpf_compress_browse_filters(const zpf_compress *m, int64_t *count, int64_t *initial) {
  if (!m || !count || !initial)
    return ZPFM_ERR_INVALID_ARG;
  *count = I(m->fields[ZPF_C_FORMAT].choices.size()) + 2;
  *initial = m->fields[ZPF_C_FORMAT].selected;
  return ZPFM_OK;
}
// A format's extensions as its filter lists them: those upstream would not
// save under (k_DontSave_Exts) left out.
static std::vector<std::string> savedExtensions(const char *format) {
  std::vector<std::string> out;
  for (const std::string_view ext : formatExtensions(format))
    if (ext != "xpi" && ext != "odt" && ext != "ods" && ext != "docx" && ext != "xlsx")
      out.emplace_back(ext);
  return out;
}
extern "C" int64_t zpf_compress_browse_filter_text(const zpf_compress *m, int64_t filter, int64_t part,
                                                   ZpfTextLookup lookup, void *user, char *out,
                                                   int64_t capacity) {
  if (!m || filter < 0 || (part != 0 && part != 1) || capacity < 0 || (capacity && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto &choices = m->fields[ZPF_C_FORMAT].choices;
    const I offered = I(choices.size());
    if (filter > offered + 1)
      return ZPFM_ERR_NOT_FOUND;
    std::string label, patterns;
    const auto pattern = [&](const std::string &ext) {
      patterns += (patterns.empty() ? "*." : " *.") + ext;
    };
    if (filter < offered) {
      const char *format = formats[choices[size_t(filter)].value].name;
      std::string exts;
      for (const auto &ext : savedExtensions(format)) {
        exts += (exts.empty() ? "" : " ") + ext;
        pattern(ext);
      }
      label = std::string(format) + " (" + exts + ")";
    } else if (filter == offered) {
      // The dialog's "&Archive:" without its '&', and each format's main
      // extension.
      const zpf::Text t{lookup, user};
      label = t(ZPF_TEXT("&Archive:"));
      label.erase(std::remove(label.begin(), label.end(), '&'), label.end());
      std::string mains;
      for (const auto &c : choices) {
        mains += std::string(mains.empty() ? "" : " ") + zpf_archive_extension(formats[c.value].name);
        for (const auto &ext : savedExtensions(formats[c.value].name))
          pattern(ext);
      }
      label += " (" + mains + ")";
    } else {
      const zpf::Text t{lookup, user};
      label = t(ZPF_TEXT("All Files")) + " (*.*)";
      patterns = "*";
    }
    return zpf::copyText(part == 0 ? label : patterns, out, capacity);
  });
}
extern "C" int64_t zpf_compress_path_parts(const char *path, int64_t part, char *out, int64_t capacity) {
  if (!path || (part != 0 && part != 1) || capacity < 0 || (capacity && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // SetArcPathFields: split after the last '/'; a relative path is all name.
    const std::string p = path;
    const size_t slash = p[0] == '/' ? p.rfind('/') : std::string::npos;
    if (slash == std::string::npos)
      return zpf::copyText(part == 0 ? std::string() : p, out, capacity);
    const size_t end = p.find_last_not_of('/', slash);
    return zpf::copyText(part == 0 ? p.substr(0, end == std::string::npos ? 0 : end + 1) + "/"
                                   : p.substr(slash + 1),
                         out, capacity);
  });
}
extern "C" int64_t zpf_compress_browse_path(const zpf_compress *m, const char *path, int64_t filter,
                                            int64_t *format, char *out, int64_t capacity) {
  if (!m || !path || !format || filter < 0 || capacity < 0 || (capacity && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto &choices = m->fields[ZPF_C_FORMAT].choices;
    // The filters are zpf_compress_browse_filters': past the last is none.
    if (filter > I(choices.size()) + 1)
      return ZPFM_ERR_NOT_FOUND;
    std::string p = path;
    *format = -1;
    if (filter < I(choices.size())) {
      // The format was confirmed: its extension unless the name has one of
      // its own (GetExtDotPos, then FindExtension).
      const char *name = formats[choices[size_t(filter)].value].name;
      const size_t dot = p.rfind('.'), slash = p.rfind('/');
      const bool hasDot =
          dot != std::string::npos && dot != 0 && (slash == std::string::npos || dot > slash + 1);
      if (!hasDot || !hasExtension(name, p.substr(dot + 1))) {
        if (p.empty() || p.back() != '.')
          p += '.';
        p += zpf_archive_extension(name);
      }
      if (filter != m->fields[ZPF_C_FORMAT].selected)
        *format = filter;
    }
    if (*format < 0) {
      // ArcPath_WasChanged: the format the extension names.
      if (const int64_t r = zpf_compress_format_for_path(m, p.c_str(), format))
        return r;
    }
    return zpf::copyText(p, out, capacity);
  });
}
// The Options dialog (upstream's COptionsDialog) on the model.
namespace {
// The method the format uses: the one chosen, else its default (tar's GNU).
const char *methodName(const zpf_compress &m) {
  const auto &fmt = formats[m.format];
  if (m.method >= 0)
    return methods[m.method];
  return fmt.methods.empty() ? "" : methods[fmt.methods[0]];
}
// What SetTimeMAC allows for the format, its method and the precision shown
// (upstream's number), from the one table (compress_caps.hpp).
I allowed(const zpf_compress &m, I precision) {
  return zpf::advanced_caps(formats[m.format].name, methodName(m), precision + 1);
}
// The precision the list shows: the one chosen, else the format's own.
I shownPrecision(const zpf_compress &m, const ZpfCompressOptions &o) {
  return o.precision_set && o.precision >= 0 ? o.precision : zpf::default_precision(formats[m.format].name);
}
// Each time's value when it is not set: the format's default (kMTime_Default
// for the formats that store a modification time; no other time).
bool timeDefault(const zpf_compress &m, int control) {
  return control == ZPF_OPT_MTIME && (zpf::advanced_caps(formats[m.format].name, "", 0) & ZPF_ADVANCED_MTIME);
}
struct TimeControl {
  int set, value;
  int64_t ZpfCompressOptions::*setField, ZpfCompressOptions::*valueField;
  Pair Times::*pair;
};
const TimeControl timeControls[] = {{ZPF_OPT_MTIME_SET, ZPF_OPT_MTIME, &ZpfCompressOptions::mtime_set,
                                     &ZpfCompressOptions::mtime, &Times::mtime},
                                    {ZPF_OPT_CTIME_SET, ZPF_OPT_CTIME, &ZpfCompressOptions::ctime_set,
                                     &ZpfCompressOptions::ctime, &Times::ctime},
                                    {ZPF_OPT_ATIME_SET, ZPF_OPT_ATIME, &ZpfCompressOptions::atime_set,
                                     &ZpfCompressOptions::atime, &Times::atime},
                                    {ZPF_OPT_LATEST_SET, ZPF_OPT_LATEST, &ZpfCompressOptions::latest_set,
                                     &ZpfCompressOptions::latest, &Times::latest}};
bool optionsValid(const ZpfCompressOptions *o) {
  if (!o || o->struct_size != I(sizeof(*o)) || o->precision < -1 || o->precision > 3)
    return false;
  for (const I v : {o->sym_links, o->hard_links, o->preserve_atime, o->precision_set, o->mtime_set, o->mtime,
                    o->ctime_set, o->ctime, o->atime_set, o->atime, o->latest_set, o->latest})
    if (v != 0 && v != 1)
      return false;
  return true;
}
} // namespace
extern "C" int zpf_compress_options(const zpf_compress *m, ZpfCompressOptions *out) {
  if (!m || !out || out->struct_size != I(sizeof(*out)))
    return -1;
  ZpfCompressOptions o{};
  o.struct_size = sizeof(o);
  o.sym_links = m->symLinks;
  o.hard_links = m->hardLinks;
  o.preserve_atime = m->preserveATime;
  o.precision_set = m->times.precision >= 0;
  o.precision = m->times.precision;
  // CheckButton_BoolBox: a time not set shows the format's default.
  for (const auto &t : timeControls) {
    const Pair &p = m->times.*t.pair;
    o.*t.setField = p.set;
    o.*t.valueField = p.set ? p.value : timeDefault(*m, t.value);
  }
  *out = o;
  return 0;
}
extern "C" int zpf_compress_set_options(zpf_compress *m, const ZpfCompressOptions *o) {
  if (!m || !optionsValid(o))
    return -1;
  m->symLinks = o->sym_links;
  m->hardLinks = o->hard_links;
  m->preserveATime = o->preserve_atime;
  // GetPrecSpec: the format's own precision chosen is none.
  const I own = zpf::default_precision(formats[m->format].name);
  m->times.precision = o->precision_set && o->precision >= 0 && o->precision != own &&
                               (zpf::time_precisions(formats[m->format].name) & (I(1) << o->precision))
                           ? o->precision
                           : -1;
  // GetButton_BoolBox, for controls not shown too.
  for (const auto &t : timeControls)
    m->times.*t.pair = {o->*t.setField != 0, o->*t.valueField != 0};
  return 0;
}
extern "C" int zpf_compress_options_edit(const zpf_compress *m, ZpfCompressOptions *o, int control, I value) {
  if (!m || !optionsValid(o) || control < 0 || control >= ZPF_OPT_COUNT)
    return -1;
  if (control == ZPF_OPT_PRECISION) {
    if (value < 0 || value > 3 || !(zpf::time_precisions(formats[m->format].name) & (I(1) << value)))
      return -1;
    o->precision = value;
    return 0;
  }
  if (value != 0 && value != 1)
    return -1;
  switch (control) {
  case ZPF_OPT_SYM_LINKS:
    o->sym_links = value;
    return 0;
  case ZPF_OPT_HARD_LINKS:
    o->hard_links = value;
    return 0;
  case ZPF_OPT_PRESERVE_ATIME:
    o->preserve_atime = value;
    return 0;
  case ZPF_OPT_PRECISION_SET:
    // On_CheckBoxSet_Prec_Clicked: cleared, the list goes back to the
    // format's own.
    o->precision_set = value;
    if (!value)
      o->precision = -1;
    return 0;
  default:
    break;
  }
  for (const auto &t : timeControls) {
    // On_CheckBoxSet_Clicked: cleared, the value goes back to the default.
    if (control == t.set) {
      o->*t.setField = value;
      if (!value)
        o->*t.valueField = timeDefault(*m, t.value);
      return 0;
    }
    if (control == t.value) {
      o->*t.valueField = value;
      return 0;
    }
  }
  return -1;
}
extern "C" int zpf_compress_options_view(const zpf_compress *m, const ZpfCompressOptions *o,
                                         ZpfCompressOptionsView *out) {
  if (!m || !optionsValid(o) || !out || out->struct_size != I(sizeof(*out)))
    return -1;
  ZpfCompressOptionsView v{};
  v.struct_size = sizeof(v);
  const auto bit = [](int control) {
    return I(1) << control;
  };
  const auto show = [&](int control, bool shown, bool enabled, bool checked) {
    if (shown)
      v.shown |= bit(control);
    if (enabled)
      v.enabled |= bit(control);
    if (checked)
      v.checked |= bit(control);
  };
  const char *format = formats[m->format].name;
  // The NTFS group: links where the format stores them; alternate streams and
  // security where upstream offers them (wim), which 7zpfm has not (disabled).
  const bool links = zpf::stores_links(format), wim = std::string_view(format) == "wim";
  show(ZPF_OPT_SYM_LINKS, links, links, o->sym_links);
  show(ZPF_OPT_HARD_LINKS, links, links, o->hard_links);
  show(ZPF_OPT_ALT_STREAMS, wim, false, false);
  show(ZPF_OPT_SECURITY, wim, false, false);
  // SetPrec: the format's precisions, upstream's order; the list is enabled
  // when set and there is a choice, its set box shown when there is one.
  const I listed = zpf::time_precisions(format), shown = shownPrecision(*m, *o);
  for (I p = 0; p <= 3; ++p)
    if (listed & (I(1) << p)) {
      if (p == shown)
        v.precision_selected = v.precision_count;
      v.precisions[v.precision_count++] = p;
    }
  const bool set = o->precision_set, choice = v.precision_count > 1;
  show(ZPF_OPT_PRECISION, v.precision_count > 0, set && choice, false);
  show(ZPF_OPT_PRECISION_SET, set || choice, set || choice, set);
  // SetTimeMAC: each time with its set box where the format, its method and
  // the precision shown allow it; the value enabled only when set. The
  // modification time of a format that is not single-file shows no set box
  // and cannot be changed unless already set. The choices being edited are
  // shown: ZPF: upstream redraws the times from the opening values.
  const I caps = allowed(*m, shown);
  for (const auto &t : timeControls) {
    const bool supported = t.value == ZPF_OPT_MTIME   ? (caps & ZPF_ADVANCED_MTIME) != 0
                           : t.value == ZPF_OPT_CTIME ? (caps & ZPF_ADVANCED_CTIME) != 0
                           : t.value == ZPF_OPT_ATIME ? (caps & ZPF_ADVANCED_ATIME) != 0
                                                      : true;
    const bool set = o->*t.setField != 0;
    const bool fixed = t.value == ZPF_OPT_MTIME && supported && !set && !keepsName(format);
    show(t.set, supported && !fixed, true, set);
    show(t.value, supported, set && !fixed, o->*t.valueField != 0);
  }
  show(ZPF_OPT_PRESERVE_ATIME, true, (caps & ZPF_ADVANCED_PRESERVE_ATIME) != 0, o->preserve_atime);
  *out = v;
  return 0;
}
extern "C" int64_t zpf_compress_options_info_text(const zpf_compress *m, ZpfTextLookup lookup, void *user,
                                                  char *out, I capacity) {
  if (!m || capacity < 0 || (capacity > 0 && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // SetPrec: the property's name, the format's, and tar's method.
    const zpf::Text t{lookup, user};
    std::string s = t(ZPF_TEXT("Type")) + ": " + formats[m->format].name;
    if (std::string_view(formats[m->format].name) == "tar")
      s += std::string(":") + methodName(*m);
    return zpf::copyText(s, out, capacity);
  });
}
extern "C" int64_t zpf_compress_precision_text(I precision, ZpfTextLookup lookup, void *user, char *out,
                                               I capacity) {
  if (precision < 0 || precision > 3 || capacity < 0 || (capacity > 0 && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // AddPrec: the step, its unit (IDS_COMPRESS_NS, IDS_COMPRESS_SEC) and the
    // system it is from.
    const zpf::Text t{lookup, user};
    static const char *const counts[] = {"100", "1", "2", "1"};
    static const char *const systems[] = {"Windows", "Unix", "DOS", "Linux"};
    const std::string unit = precision == 1 || precision == 2 ? t(ZPF_TEXT("sec")) : t(ZPF_TEXT("ns"));
    return zpf::copyText(std::string(counts[precision]) + " " + unit + " : " + systems[precision], out,
                         capacity);
  });
}
extern "C" int64_t zpf_compress_options_text(const zpf_compress *m, char *out, I capacity) {
  if (!m || capacity < 0 || (capacity > 0 && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    // ShowOptionsString: what is set, in upstream's notation.
    std::string s;
    const auto word = [&](const std::string &w) {
      s += (s.empty() ? "" : " ") + w;
    };
    if (m->times.precision >= 0)
      word("tp" + std::to_string(m->times.precision));
    const std::pair<const Pair *, const char *> times[] = {{&m->times.mtime, "tm"},
                                                           {&m->times.ctime, "tc"},
                                                           {&m->times.atime, "ta"},
                                                           {&m->times.latest, "-stl"}};
    for (const auto &[p, name] : times)
      if (p->set)
        word(std::string(name) + (p->value ? "" : "-"));
    const bool links = zpf::stores_links(formats[m->format].name);
    if (links && m->symLinks)
      word("SL");
    if (links && m->hardLinks)
      word("HL");
    return zpf::copyText(s, out, capacity);
  });
}
extern "C" int zpf_compress_advanced(const zpf_compress *m, ZpfArchiveAdvanced *a, I *store_links) {
  if (!m || !a || a->abi_version != 1 || a->struct_size != I(sizeof(*a)) || !store_links)
    return -1;
  // UpdateGUI: the links where the format stores them, the access time, each
  // time only when set and where the format allows it, the precision when
  // chosen, the archive's time when on.
  const Times &t = m->times;
  const I caps =
      allowed(*m, t.precision >= 0 ? t.precision : zpf::default_precision(formats[m->format].name));
  const bool links = zpf::stores_links(formats[m->format].name);
  *store_links = links && m->symLinks;
  a->hard_links = links && m->hardLinks;
  a->preserve_atime = m->preserveATime && (caps & ZPF_ADVANCED_PRESERVE_ATIME);
  a->latest_archive_time = t.latest.set && t.latest.value;
  const auto time = [&](const Pair &p, I cap) -> I {
    return p.set && (caps & cap) ? (p.value ? 1 : 2) : 0;
  };
  a->mtime = time(t.mtime, ZPF_ADVANCED_MTIME);
  a->ctime = time(t.ctime, ZPF_ADVANCED_CTIME);
  a->atime = time(t.atime, ZPF_ADVANCED_ATIME);
  a->time_precision = t.precision >= 0 ? t.precision + 1 : 0;
  return 0;
}
extern "C" int64_t zpf_volume_size_choice(int64_t index, char *out, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    // Upstream's k_Sizes (UI/FileManager/SplitUtils.cpp), as AddVolumeItems lists them
    // for Split and Add (zpfm_file_parts.h); here, so the Add dialog's own build has it.
    static const char *const sizes[] = {"10M",         "100M",           "1000M",
                                        "650M - CD",   "700M - CD",      "4092M - FAT",
                                        "4480M - DVD", "8128M - DVD DL", "23040M - BD"};
    if (capacity < 0 || (!out && capacity) || index < 0)
      return ZPFM_ERR_INVALID_ARG;
    if (index >= int64_t(sizeof(sizes) / sizeof(sizes[0])))
      return ZPFM_ERR_NOT_FOUND;
    return zpf::copyText(sizes[index], out, capacity);
  });
}
extern "C" int64_t zpf_archive_update_modes(const char *format) {
  return format ? zpf::update_modes(format) : 0;
}
extern "C" int64_t zpf_compress_cpus(const zpf_compress *m) {
  return m ? m->cpus : ZPFM_ERR_INVALID_ARG;
}
extern "C" const char *zpf_compress_cpus_text(const zpf_compress *m) {
  return m ? m->cpusText.c_str() : nullptr;
}
extern "C" int64_t zpf_compress_update_modes(const zpf_compress *m) {
  return m ? zpf::update_modes(formats[m->format].name) : 0;
}
extern "C" int64_t zpf_archive_advanced_caps(const char *format, const char *method, int64_t precision) {
  return format ? zpf::advanced_caps(format, method ? method : "", precision) : 0;
}
extern "C" int64_t zpf_archive_advanced_precisions(const char *format, const char *method) {
  return format ? zpf::advanced_precisions(format, method ? method : "") : 1;
}
// As upstream's dialog, the volume sizes are trimmed (zpf::trimmed) before
// they are read.
extern "C" int64_t zpf_archive_volume_split(const char *text) {
  return zpf::entry([&]() -> int64_t {
    const std::string s = zpf::trimmed(text ? text : "");
    if (s.empty())
      return 0;
    std::vector<uint64_t> sizes;
    if (!zpf::volumeSizes(s.c_str(), sizes))
      return ZPFM_ERR_INVALID_ARG;
    return sizes.empty() ? 0 : 1;
  });
}
extern "C" const char *zpf_compress_text(const zpf_compress *m, int field) {
  return m && field == ZPF_C_TEXT_PARAMETERS ? m->parameters.c_str() : nullptr;
}
extern "C" int zpf_compress_set_text(zpf_compress *m, int field, const char *value) {
  if (!m || field != ZPF_C_TEXT_PARAMETERS || !value)
    return int(ZPFM_ERR_INVALID_ARG);
  return int(zpf::entry([&]() -> int64_t {
    m->parameters = value;
    return 0;
  }));
}
extern "C" int64_t zpf_compress_flag(const zpf_compress *m, int flag) {
  if (!m)
    return ZPFM_ERR_INVALID_ARG;
  if (flag == ZPF_C_FLAG_SHOW_PASSWORD)
    return m->showPassword ? 1 : 0;
  if (flag == ZPF_C_FLAG_ENCRYPT_HEADERS)
    return m->encryptHeaders ? 1 : 0;
  if (flag == ZPF_C_FLAG_EMAIL)
    return m->email ? 1 : 0;
  return ZPFM_ERR_INVALID_ARG;
}
extern "C" int zpf_compress_set_flag(zpf_compress *m, int flag, int64_t value) {
  if (!m || (value != 0 && value != 1))
    return int(ZPFM_ERR_INVALID_ARG);
  if (flag == ZPF_C_FLAG_SHOW_PASSWORD)
    m->showPassword = value != 0;
  else if (flag == ZPF_C_FLAG_ENCRYPT_HEADERS)
    m->encryptHeaders = value != 0;
  else if (flag == ZPF_C_FLAG_EMAIL)
    m->email = value != 0;
  else
    return int(ZPFM_ERR_INVALID_ARG);
  return 0;
}

namespace {
// Upstream's remembered values (ZipRegistry.cpp, NCompression).
const char *const kArchiver = "Compression/Archiver";
const char *const kShowPassword = "Compression/ShowPassword";
const char *const kEncryptHeaders = "Compression/EncryptHeaders";
const char *const kMemUse = sizeof(void *) == 4 ? "MemUse32" : "MemUse64";
const char *const kSymLinks = "Compression/SymLinks";
const char *const kHardLinks = "Compression/HardLinks";
const char *const kPreserveATime = "Compression/PreserveATime";
std::string optionKey(const char *format, const char *name) {
  return std::string("Compression/Options/") + format + "/" + name;
}
// One value of the store, read on its own; false when it is absent or cannot
// be read. Running out of memory is noted in failure.
struct Reader {
  ZpfCompressSettingsGet get;
  int64_t failure = ZPFM_OK;
  // Values read so far.
  int64_t found = 0;
  bool number(const std::string &key, int64_t type, I &value) {
    ZpfmSetting setting{};
    const int64_t r = get(key.c_str(), type, &setting, nullptr, 0);
    if (r == ZPFM_ERR_NO_MEM)
      failure = r;
    if (r != ZPFM_OK)
      return false;
    value = setting.number;
    ++found;
    return true;
  }
  // A U32 value in upstream's terms: (UInt32)-1 automatic, (UInt32)-2 a
  // dictionary above 4 GiB.
  I u32(const std::string &key) {
    I value = 0;
    if (!number(key, ZPFM_SETTING_U32, value))
      return -1;
    if (value == I(UINT32_MAX))
      return -1;
    if (value == I(UINT32_MAX) - 1)
      return -2;
    return value;
  }
  bool text(const std::string &key, std::string &value) {
    std::vector<char> buffer(256);
    for (int attempt = 0; attempt < 2; ++attempt) {
      ZpfmSetting setting{};
      const int64_t r = get(key.c_str(), ZPFM_SETTING_STRING, &setting, buffer.data(), I(buffer.size()));
      if (r == ZPFM_ERR_NO_MEM)
        failure = r;
      if (r > 0 && attempt == 0) {
        buffer.resize(size_t(r));
        continue;
      }
      if (r != ZPFM_OK)
        return false;
      value = buffer.data();
      ++found;
      return true;
    }
    return false;
  }
  // A choice that is set when the store holds it (Key_Get_BoolPair).
  Pair pair(const std::string &key) {
    Pair p;
    I value = 0;
    if (number(key, ZPFM_SETTING_BOOL, value))
      p = {true, value != 0};
    return p;
  }
};
} // namespace

extern "C" int64_t zpf_compress_load(zpf_compress *m, ZpfCompressSettingsGet get) {
  if (!m || !get)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    Reader read{get};
    auto next = *m;
    next.remembered.clear();
    for (const auto &f : formats) {
      Remembered r;
      const int64_t before = read.found;
      r.level = read.u32(optionKey(f.name, "Level"));
      r.dictionary = read.u32(optionKey(f.name, "Dictionary"));
      r.order = read.u32(optionKey(f.name, "Order"));
      r.blockLog = read.u32(optionKey(f.name, "BlockSize"));
      r.threads = read.u32(optionKey(f.name, "NumThreads"));
      read.text(optionKey(f.name, "Method"), r.method);
      read.text(optionKey(f.name, kMemUse), r.memUse);
      read.text(optionKey(f.name, "EncryptionMethod"), r.encryption);
      read.text(optionKey(f.name, "Options"), r.options);
      r.times.precision = read.u32(optionKey(f.name, "TimePrec"));
      r.times.mtime = read.pair(optionKey(f.name, "MTime"));
      r.times.atime = read.pair(optionKey(f.name, "ATime"));
      r.times.ctime = read.pair(optionKey(f.name, "CTime"));
      r.times.latest = read.pair(optionKey(f.name, "SetArcMTime"));
      r.stored = read.found > before;
      next.remembered[f.name] = std::move(r);
    }
    I flag = 0;
    if (read.number(kShowPassword, ZPFM_SETTING_BOOL, flag))
      next.showPassword = flag != 0;
    if (read.number(kEncryptHeaders, ZPFM_SETTING_BOOL, flag))
      next.encryptHeaders = flag != 0;
    // The Options dialog's choices for every format: on when the store says
    // so (Combine_Two_BoolPairs, with nothing from a command line).
    const auto on = [](const Pair &p) {
      return p.set && p.value;
    };
    next.symLinks = on(read.pair(kSymLinks));
    next.hardLinks = on(read.pair(kHardLinks));
    next.preserveATime = on(read.pair(kPreserveATime));
    // The saved format when the selection offers it (upstream's ArcType),
    // else the first, 7z; then its own choices.
    std::string archiver;
    if (read.text(kArchiver, archiver))
      for (const auto &c : next.fields[ZPF_C_FORMAT].choices)
        if (archiver == formats[c.value].name)
          next.format = c.value;
    next.remembering = true;
    restore(next, next.remembered[formats[next.format].name]);
    *m = std::move(next);
    return read.failure;
  });
}
extern "C" int64_t zpf_compress_save(const zpf_compress *m, ZpfCompressSettingsSet set) {
  if (!m || !set)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    auto saved = m->remembered;
    saved[formats[m->format].name] = current(*m);
    auto number = [&](const std::string &key, int64_t type, I value) {
      ZpfmSetting setting{};
      setting.number = value;
      return set(key.c_str(), type, &setting);
    };
    auto u32 = [&](const std::string &key, I value) {
      return number(key, ZPFM_SETTING_U32,
                    value == -1   ? I(UINT32_MAX)
                    : value == -2 ? I(UINT32_MAX) - 1
                                  : value);
    };
    auto text = [&](const std::string &key, const std::string &value) {
      ZpfmSetting setting{};
      setting.text = value.c_str();
      return set(key.c_str(), ZPFM_SETTING_STRING, &setting);
    };
    // A choice that is set, or no value (Key_Set_BoolPair_Delete_IfNotDef).
    auto pair = [&](const std::string &key, const Pair &p) {
      return p.set ? number(key, ZPFM_SETTING_BOOL, p.value) : set(key.c_str(), ZPFM_SETTING_BOOL, nullptr);
    };
    if (const int64_t r = text(kArchiver, formats[m->format].name))
      return r;
    if (const int64_t r = number(kShowPassword, ZPFM_SETTING_BOOL, m->showPassword))
      return r;
    if (const int64_t r = number(kEncryptHeaders, ZPFM_SETTING_BOOL, m->encryptHeaders))
      return r;
    // The links and the access time, a value only when on (Set_Final_BoolPairs).
    for (const auto &[key, on] : {std::pair<const char *, bool>{kSymLinks, m->symLinks},
                                  {kHardLinks, m->hardLinks},
                                  {kPreserveATime, m->preserveATime}})
      if (const int64_t r = pair(key, {on, on}))
        return r;
    // As upstream's CInfo::Save, the formats in the store or chosen since; the
    // store writes a value only when it changes.
    for (const auto &entry : saved) {
      const Remembered &r = entry.second;
      if (!r.stored)
        continue;
      const char *name = entry.first.c_str();
      const std::function<int64_t()> writes[] = {
          [&] { return u32(optionKey(name, "Level"), r.level); },
          [&] { return u32(optionKey(name, "Dictionary"), r.dictionary); },
          [&] { return u32(optionKey(name, "Order"), r.order); },
          [&] { return u32(optionKey(name, "BlockSize"), r.blockLog); },
          [&] { return u32(optionKey(name, "NumThreads"), r.threads); },
          [&] { return text(optionKey(name, "Method"), r.method); },
          [&] { return text(optionKey(name, kMemUse), r.memUse); },
          [&] { return text(optionKey(name, "EncryptionMethod"), r.encryption); },
          [&] { return text(optionKey(name, "Options"), r.options); },
          [&] { return u32(optionKey(name, "TimePrec"), r.times.precision); },
          [&] { return pair(optionKey(name, "MTime"), r.times.mtime); },
          [&] { return pair(optionKey(name, "ATime"), r.times.atime); },
          [&] { return pair(optionKey(name, "CTime"), r.times.ctime); },
          [&] { return pair(optionKey(name, "SetArcMTime"), r.times.latest); }};
      for (const auto &write : writes)
        if (const int64_t result = write())
          return result;
    }
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_compress_archive_name(const zpf_compress *m, const char *name, const char *previous,
                                             const char *original, char *out, int64_t capacity) {
  if (!m || !name || capacity < 0 || (capacity && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const std::string_view format = formats[m->format].name;
    // Upstream's KeepName: several items, or a folder, keep their name.
    const bool keep = !m->singleFile;
    std::string s = name;
    if (previous && (keepsName(previous) || keep)) {
      if (const char *ext = zpf_archive_extension(previous)) {
        const std::string suffix = std::string(".") + ext;
        if (s.size() >= suffix.size() &&
            std::equal(suffix.begin(), suffix.end(), s.end() - std::ptrdiff_t(suffix.size()),
                       [](char a, char b) { return (a | 32) == (b | 32); }))
          s.erase(s.size() - suffix.size());
      }
    }
    if (keepsName(format)) {
      if (original)
        s = original;
    } else if (!keep) {
      // GetExtDotPos: the last dot, unless it begins the name.
      const auto dot = s.rfind('.');
      const auto slash = s.rfind('/');
      if (dot != std::string::npos && (slash == std::string::npos ? dot > 0 : dot > slash + 1))
        s.erase(dot);
    }
    s += std::string(".") + zpf_archive_extension(formats[m->format].name);
    return zpf::copyText(s, out, capacity);
  });
}

extern "C" int zpf_compress_properties_text(const zpf_compress *m, int64_t encrypt,
                                            zpf_compress_parameter_fn sink, void *user, char *diagnostic,
                                            I capacity, ZpfTextLookup lookup, void *textUser) {
  if (!m || capacity < 0 || (capacity > 0 && !diagnostic))
    return -1;
  // The parameters first, so that a refusal sends nothing.
  if (const int r = zpf_compress_parameters_text(m, m->parameters.c_str(), nullptr, nullptr, diagnostic,
                                                 capacity, lookup, textUser))
    return r;
  if (!sink)
    return 0;
  const int built = zpf::entry_or(-1, [&]() -> int {
    const std::string_view format = formats[m->format].name;
    const bool seven = format == "7z";
    const auto &info = m->info;
    const auto chosen = [&](int field) {
      return m->fields[field].selected > 0;
    };
    const int method = m->method < 0
                           ? (formats[m->format].methods.empty() ? Copy : formats[m->format].methods[0])
                           : int(m->method);
    const bool ppmd = method == Ppmd || method == PpmdZip;
    const std::string prefix = seven ? "0" : "";
    auto number = [&](const std::string &name, I value) {
      return sink(user, name.c_str(), value, nullptr);
    };
    auto text = [&](const std::string &name, const std::string &value) {
      return sink(user, name.c_str(), 0, value.c_str());
    };
    if (number("x", m->level))
      return -2;
    // The method, unless automatic; a level without methods (Store) has none.
    // A method typed in Parameters takes the place of the dialog's method,
    // dictionary and word size, as upstream's (setMethod).
    const bool setMethod = !methodOverride(seven, m->parameters);
    const auto &mf = m->fields[ZPF_C_METHOD];
    if (setMethod && !mf.choices.empty() && mf.choices[size_t(mf.selected)].value >= 0 &&
        text(seven ? "0" : "m", methods[mf.choices[size_t(mf.selected)].value]))
      return -2;
    if (setMethod && info.dictionary > 0 && chosen(ZPF_C_DICT) &&
        text(prefix + (ppmd ? "mem" : "d"), std::to_string(info.dictionary) + "b"))
      return -2;
    if (setMethod && info.word > 0 && chosen(ZPF_C_WORD) && number(prefix + (ppmd ? "o" : "fb"), info.word))
      return -2;
    if ((seven || format == "xz") && chosen(ZPF_C_SOLID) &&
        text("s", info.solid == INT64_MAX ? "on"
                  : info.solid == 0       ? "off"
                                          : std::to_string(info.solid) + "b"))
      return -2;
    // As upstream's SetOutProperties: the thread count and the memory limit
    // only when chosen; with neither, the handler picks the threads under its
    // own limit (80% of the memory), as the automatic entries say.
    if ((seven || format == "zip" || format == "bzip2" || format == "xz") && chosen(ZPF_C_THREADS) &&
        number("mt", info.threads))
      return -2;
    if (m->format < 5 && m->memLimit != -1 &&
        text("memuse", isPercent(m->memLimit) ? std::to_string(percentOf(m->memLimit)) + "%"
                                              : std::to_string(m->memLimit) + "b"))
      return -2;
    if (encrypt && format == "zip" &&
        text("em", zpf_compress_choice(m, ZPF_C_CIPHER, m->fields[ZPF_C_CIPHER].selected)))
      return -2;
    // Encrypt file names both ways, a password given or not, as upstream's
    // dialog sends it wherever the format allows: an update reuses the
    // handler that opened the archive, whose unset he follows the opening
    // password. A loaded model is a dialog's; the quick commands' unloaded
    // defaults send none, as upstream's quick Add sends no properties.
    if (m->remembering && (info.caps & ZPF_C_HEADERS) && text("he", m->encryptHeaders ? "on" : "off"))
      return -2;
    return 0;
  });
  if (built)
    return built;
  return zpf_compress_parameters_text(m, m->parameters.c_str(), sink, user, diagnostic, capacity, lookup,
                                      textUser);
}

// The checks of OK, one at a time (zpf_compress_check).
namespace {
struct Draft {
  const zpf_compress &m;
  const ZpfCompressDraft &d;
  std::string_view format() const { return formats[m.format].name; }
  std::string_view password() const {
    return {d.password ? d.password : "", size_t(d.password ? d.password_length : 0)};
  }
  std::string_view reenter() const {
    return {d.reenter ? d.reenter : "", size_t(d.reenter ? d.reenter_length : 0)};
  }
  bool encrypting() const { return d.command != ZPF_COMPRESS_QUICK && (m.info.caps & ZPF_C_ENCRYPT); }
  bool dialog() const { return d.command == ZPF_COMPRESS_DIALOG; }
  // The volumes asked for: the field is used only where a format offers it.
  std::string volumes() const {
    return dialog() && (m.info.caps & ZPF_C_VOLUMES) ? zpf::trimmed(d.volumes ? d.volumes : "")
                                                     : std::string();
  }
  // The archive the fields name; empty for an incorrect archive path. A quick
  // command's name is the file name it proposes, taken as it is (upstream's
  // quick Add hands CreateArchiveName's name to the update; only the dialog
  // trims a typed name).
  std::string path() const {
    const std::string name = d.name ? d.name : "";
    if (d.command == ZPF_COMPRESS_QUICK) {
      if (!d.folder || d.folder[0] != '/' || name.empty() || name == "." || name == ".." ||
          name.find('/') != std::string::npos)
        return {};
      std::string folder = d.folder;
      if (folder.back() != '/')
        folder += '/';
      return folder + name;
    }
    const char *ext = zpf_archive_extension(formats[m.format].name);
    const int64_t length = zpf_archive_final_path(d.folder, name.c_str(), ext, nullptr, 0);
    if (length == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (length < 0)
      return {};
    std::string out(size_t(length) + 1, '\0');
    if (zpf_archive_final_path(d.folder, name.c_str(), ext, out.data(), length + 1) != length)
      throw std::bad_alloc();
    out.resize(size_t(length));
    return out;
  }
  // An existing archive the run will update (a file, not volumes or mail).
  bool updates() const {
    if (d.command == ZPF_COMPRESS_EMAIL)
      return false;
    const std::string v = volumes();
    const int64_t split = v.empty() ? 0 : zpf_archive_volume_split(v.c_str());
    if (split == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    if (split > 0)
      return false;
    const std::string p = path();
    struct stat st{};
    return !p.empty() && zpf::os::lstat(p.c_str(), &st) == 0 && S_ISREG(st.st_mode);
  }
  int64_t step(int64_t check, ZpfCompressStep &s) const {
    s = {ZPF_COMPRESS_DONE, check, 0, 0};
    const auto refuse = [&] {
      s.kind = ZPF_COMPRESS_REFUSE;
      return true;
    };
    const auto ask = [&](bool yes, bool cancel = false) {
      s.kind = ZPF_COMPRESS_ASK;
      s.yes = yes;
      s.cancel = cancel;
      return true;
    };
    const auto cipher =
        std::string(zpf_compress_choice(&m, ZPF_C_CIPHER, m.fields[ZPF_C_CIPHER].selected)
                        ? zpf_compress_choice(&m, ZPF_C_CIPHER, m.fields[ZPF_C_CIPHER].selected)
                        : "");
    switch (check) {
    case ZPF_COMPRESS_CHECK_PASSWORD_NUL:
      return encrypting() &&
             (password().find('\0') != std::string_view::npos ||
              (!m.showPassword && reenter().find('\0') != std::string_view::npos)) &&
             refuse();
    case ZPF_COMPRESS_CHECK_PASSWORD_ASCII:
      return encrypting() &&
             passwordCheck(formats[m.format].name, cipher.c_str(), password()) ==
                 ZPF_ARCHIVE_PASSWORD_ASCII &&
             refuse();
    case ZPF_COMPRESS_CHECK_PASSWORD_TOO_LONG:
      return encrypting() &&
             passwordCheck(formats[m.format].name, cipher.c_str(), password()) ==
                 ZPF_ARCHIVE_PASSWORD_TOO_LONG &&
             refuse();
    case ZPF_COMPRESS_CHECK_PASSWORD_MISMATCH:
      // As upstream, the re-entered password is not compared while shown.
      return encrypting() && !m.showPassword && password() != reenter() && refuse();
    case ZPF_COMPRESS_CHECK_MEMORY:
      // The dialog's estimate, whatever Parameters holds, refused over the
      // limit as upstream's; a percentage of unknown memory is no budget.
      return d.command != ZPF_COMPRESS_QUICK && (m.info.ram_bytes > 0 || m.memLimit >= 0) &&
             m.info.compress_bytes >= 0 && m.info.compress_bytes > m.info.limit_bytes && refuse();
    case ZPF_COMPRESS_CHECK_PATH:
      return path().empty() && refuse();
    case ZPF_COMPRESS_CHECK_VOLUMES: {
      const auto v = volumes();
      const int64_t split = v.empty() ? 0 : zpf_archive_volume_split(v.c_str());
      if (split == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      return split < 0 && refuse();
    }
    case ZPF_COMPRESS_CHECK_SMALL_VOLUMES: {
      const auto v = volumes();
      const int64_t small = v.empty() ? 0 : zpf_archive_volume_size_small(v.c_str());
      if (small == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      return small > 0 && ask(true, true);
    }
    case ZPF_COMPRESS_CHECK_PARAMETERS:
      return d.command != ZPF_COMPRESS_QUICK &&
             zpf_compress_parameters_text(&m, m.parameters.c_str(), nullptr, nullptr, nullptr, 0, nullptr,
                                          nullptr) != 0 &&
             refuse();
    case ZPF_COMPRESS_CHECK_SYNC:
      return d.update_mode == ZPF_ARCHIVE_MODE_SYNC && updates() && ask(false);
    default:
      return false;
    }
  }
};
bool draftValid(const zpf_compress *m, const ZpfCompressDraft *d) {
  return m && d && d->abi_version == ZPF_COMPRESS_ABI_VERSION && d->struct_size == sizeof(*d) &&
         d->password_length >= 0 && d->reenter_length >= 0 && (d->password || !d->password_length) &&
         (d->reenter || !d->reenter_length) && d->update_mode >= 0 &&
         d->update_mode <= ZPF_ARCHIVE_MODE_SYNC && d->command >= ZPF_COMPRESS_DIALOG &&
         d->command <= ZPF_COMPRESS_QUICK;
}
} // namespace

extern "C" int64_t zpf_compress_check(const zpf_compress *m, const ZpfCompressDraft *d, int64_t from,
                                      ZpfCompressStep *out) {
  if (!draftValid(m, d) || !out || from < 0)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const Draft draft{*m, *d};
    ZpfCompressStep s{};
    for (int64_t check = from; check < ZPF_COMPRESS_CHECK_COUNT; ++check)
      if (draft.step(check, s)) {
        *out = s;
        return ZPFM_OK;
      }
    *out = {ZPF_COMPRESS_DONE, ZPF_COMPRESS_CHECK_COUNT, 0, 0};
    return ZPFM_OK;
  });
}

extern "C" int64_t zpf_compress_check_text(const zpf_compress *m, const ZpfCompressDraft *d, int64_t check,
                                           int64_t part, ZpfTextLookup lookup, void *user, char *out,
                                           int64_t capacity) {
  // A path refused before there is a draft (Browse, a mailed archive's
  // name) is worded without one: its words name neither.
  const bool bare = !m && !d && check == ZPF_COMPRESS_CHECK_PATH;
  if ((!bare && !draftValid(m, d)) || check < 0 || check >= ZPF_COMPRESS_CHECK_COUNT || part < 0 ||
      part > 1 || capacity < 0 || (capacity && !out))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    if (part == 0) {
      switch (check) {
      case ZPF_COMPRESS_CHECK_SYNC:
        text = t(ZPF_TEXT("Synchronize files"));
        break;
      default:
        text = t(ZPF_TEXT("Add to Archive"));
      }
      return zpf::copyText(text, out, capacity);
    }
    switch (check) {
    case ZPF_COMPRESS_CHECK_PASSWORD_NUL:
      text = t(ZPF_TEXT("The password contains a NUL character."));
      break;
    case ZPF_COMPRESS_CHECK_PASSWORD_ASCII:
      text = t(
          ZPF_TEXT("Use only English letters, numbers and special characters (!, #, $, ...) for password."));
      break;
    case ZPF_COMPRESS_CHECK_PASSWORD_TOO_LONG:
      text = t(ZPF_TEXT("Password is too long"));
      break;
    case ZPF_COMPRESS_CHECK_PASSWORD_MISMATCH:
      text = t(ZPF_TEXT("Passwords do not match"));
      break;
    case ZPF_COMPRESS_CHECK_MEMORY: {
      // Upstream's SetErrorMessage_MemUsage: the sizes in whole MB, rounded
      // up; the estimate named by the dialog's label without its colon.
      const auto mb = [&](I n) {
        return t(ZPF_TEXT("%1 MB"), std::to_string((std::max<I>(n, 0) + MB - 1) / MB).c_str()) + " : ";
      };
      // As upstream's: the language's "required memory usage size" where it
      // has one, else the dialog's label without its colon (English).
      static const char required[] = ZPF_TEXT("required memory usage size");
      std::string usage = t(required);
      if (usage == required)
        usage = t(ZPF_TEXT("Memory usage for Compressing:"));
      for (const std::string_view colon : {":", "\xEF\xBC\x9A"})
        for (size_t at; (at = usage.find(colon)) != std::string::npos;)
          usage.erase(at, colon.size());
      // A space the language puts before its colon goes with it.
      for (bool trimmed = true; trimmed;) {
        trimmed = false;
        for (const std::string_view space : {" ", "\xC2\xA0"})
          if (usage.size() >= space.size() &&
              usage.compare(usage.size() - space.size(), space.size(), space) == 0) {
            usage.erase(usage.size() - space.size());
            trimmed = true;
          }
      }
      text = t(ZPF_TEXT("The operation was blocked by 7-Zip.")) + "\n" +
             t(ZPF_TEXT("The operation requires big amount of memory (RAM).")) + "\n\n" +
             mb(m->info.compress_bytes) + usage + "\n" + mb(m->info.ram_bytes) + t(ZPF_TEXT("RAM size")) +
             "\n" + mb(m->info.limit_bytes) + t(ZPF_TEXT("memory usage limit set by 7-Zip")) + "\n\n" +
             t(ZPF_TEXT("The system cannot allocate the required amount of memory"));
      break;
    }
    case ZPF_COMPRESS_CHECK_PATH:
      text = t(ZPF_TEXT("Incorrect archive path"));
      break;
    case ZPF_COMPRESS_CHECK_VOLUMES:
      text = t(ZPF_TEXT("Incorrect volume size"));
      break;
    case ZPF_COMPRESS_CHECK_SMALL_VOLUMES: {
      text = t(ZPF_TEXT(
          "Specified volume size: {0} bytes.\nAre you sure you want to split archive into such volumes?"));
      const int64_t small = zpf_archive_volume_size_small(Draft{*m, *d}.volumes().c_str());
      if (small == ZPFM_ERR_NO_MEM)
        throw std::bad_alloc();
      const auto at = text.find("{0}");
      if (at != std::string::npos)
        text.replace(at, 3, std::to_string(small > 0 ? small : 0));
      break;
    }
    case ZPF_COMPRESS_CHECK_PARAMETERS: {
      std::vector<char> diagnostic(8192);
      zpf_compress_parameters_text(m, m->parameters.c_str(), nullptr, nullptr, diagnostic.data(),
                                   I(diagnostic.size()), lookup, user);
      text = diagnostic.data();
      break;
    }
    case ZPF_COMPRESS_CHECK_SYNC:
      text = t(ZPF_TEXT(
          "Remove ALL archive entries absent from the selected inputs, including unselected names?"));
      break;
    }
    return zpf::copyText(text, out, capacity);
  });
}
