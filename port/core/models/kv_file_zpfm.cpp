// kv_file_zpfm.cpp — file-backed implementation of the port KV settings store (see zpfm_kv.hpp).
//
// Port-owned, POSIX backend. On Windows the KV backend is the registry; that replacement
// is a source-list omission plus a sibling backend file, never an edit here and never a silent
// no-op — so this file refuses to build there instead of quietly storing nothing.

#ifdef _WIN32
#error "kv_file_zpfm.cpp is the POSIX/file KV backend; Windows needs a separate (registry) backend"
#endif

#include "../os/ustring_text.hpp"
#include "zpfm_kv.hpp"
#include "../os/system_result.hpp"

#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <new>
#include <vector>
#include <string>
#include <unordered_map>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <locale.h>
#include <wctype.h>
#ifdef __APPLE__
#include <xlocale.h> // towupper_l: not declared by every libc++ <wctype.h>
#endif

#include "../../../vendor/7zip/CPP/Common/IntToString.h"
#include "../../../vendor/7zip/CPP/Common/StringToInt.h"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"

#include "../../../vendor/7zip/CPP/Windows/FileDir.h"
#include "../../../vendor/7zip/CPP/Windows/FileIO.h"
#include "../../../vendor/7zip/CPP/Windows/Synchronization.h"

namespace NZpfm {
namespace NKv {

static NWindows::NSynchronization::CCriticalSection g_CS;
#define KV_LOCK NWindows::NSynchronization::CCriticalSectionLock lock(g_CS);

typedef std::pair<AString, AString> TEntry;
// The entries in the order they were read or set, and the place of each by
// its folded key (fold_key), so that finding one does not compare every
// other: a store of many lines is read in linear time.
struct TEntries {
  std::vector<TEntry> list;
  std::unordered_map<std::wstring, size_t> index;
  void swap(TEntries &other) {
    list.swap(other.list);
    index.swap(other.index);
  }
  void clear() {
    list.clear();
    index.clear();
  }
};

static FString g_path;
static bool g_path_resolved = false;
static TEntries g_entries;         // merged view: what the file held + pending Set_* writes
static bool g_pending = false;     // g_entries holds a Set_* value that no write has saved
static bool g_file_loaded = false; // read, or found to be another version's (final)
static int g_state = 0;            // what the last load found: see State()

// g_path is the system's bytes (upstream's CInFile opens it); the variables
// are read as text and made bytes again.
static void resolve_path_locked() {
  if (g_path_resolved)
    return;
  std::string path;
  if (!zpf::os::getenv("ZPF_KV_FILE", path) || path.empty()) {
    std::string xdg;
    if (zpf::os::getenv("XDG_CONFIG_HOME", xdg) && !xdg.empty() && xdg[0] == '/')
      path = xdg;
    else {
      std::string home;
      if (!zpf::os::getenv("HOME", home) || home.empty())
        home = "/";
      path = home + "/.config";
    }
    path += "/7zpfm/7zpfm.conf";
  }
  g_path = zpf::os::fstring(path);
  g_path_resolved = true;
}

// A key as keys are compared: each character in upper case, independent of
// the application's current locale (notably Turkish casing). Two keys are one
// when their folded forms are equal. Bytes that are not UTF-8 are upstream's
// escapes in the conversion (it never fails), so such a key compares by them.
// No memory for the locale throws std::bad_alloc and is not kept: the next key
// asks for it again. A C library without the locale is kept for the process,
// so that a key folds one way throughout.
static std::wstring fold_key(const AString &key) {
  const UString u = zpf::wide_bytes(key);
  static const locale_t locale = [] {
    errno = 0;
    const locale_t made = newlocale(LC_CTYPE_MASK, "C.UTF-8", nullptr);
    if (!made && errno == ENOMEM)
      throw std::bad_alloc();
    return made;
  }();
  std::wstring folded(u.Ptr(), u.Len());
  // ponytail: without the locale ASCII letters alone fold, so there a key's
  // other letters compare as spelled; a case table of 7zpfm's own would fold
  // them too.
  for (auto &c : folded)
    c = locale ? (wchar_t)towupper_l((wint_t)c, locale) : c >= 'a' && c <= 'z' ? (wchar_t)(c - 0x20) : c;
  return folded;
}
static bool equal_key(const AString &a, const AString &b) {
  return fold_key(a) == fold_key(b);
}
static AString *get_entry(TEntries &entries, const char *key) {
  const auto found = entries.index.find(fold_key(AString(key)));
  return found == entries.index.end() ? NULL : &entries.list[found->second].second;
}
static AString *get_entry_locked(const char *key) {
  return get_entry(g_entries, key);
}

// Appends an entry whose key the entries do not hold.
static void add_entry(TEntries &entries, const TEntry &entry) {
  entries.list.push_back(entry);
  try {
    entries.index.emplace(fold_key(entry.first), entries.list.size() - 1);
  } catch (...) {
    entries.list.pop_back();
    throw;
  }
}
static void put_entry(TEntries &entries, const char *key, const AString &value) {
  if (AString *old = get_entry(entries, key)) {
    *old = value;
    return;
  }
  add_entry(entries, TEntry(AString(key), value));
}
// Byte order, as the file stores keys; AString's operator< is declared but
// undefined in vendor MyString.cpp, so the comparison is strcmp on the
// buffers.
static bool before_key(const AString &a, const AString &b) {
  return strcmp(a.Ptr(), b.Ptr()) < 0;
}
static void put_entry_locked(const char *key, const AString &value) {
  put_entry(g_entries, key, value);
  g_pending = true;
}

/* ---------- reading ---------- */

static AString hex_encode(const AString &s) {
  static const char h[] = "0123456789abcdef";
  AString out;
  for (unsigned i = 0; i < s.Len(); ++i) {
    unsigned char c = s[i];
    out += h[c >> 4];
    out += h[c & 15];
  }
  return out;
}
static bool hex_decode(const AString &s, AString &out) {
  if (s.Len() % 2)
    return false;
  AString result;
  for (unsigned i = 0; i < s.Len(); i += 2) {
    unsigned v = 0;
    for (unsigned j = 0; j < 2; ++j) {
      char c = s[i + j];
      if (c >= '0' && c <= '9')
        v = v * 16 + c - '0';
      else if (c >= 'a' && c <= 'f')
        v = v * 16 + c - 'a' + 10;
      else
        return false;
    }
    if (!v)
      return false; // text values are NUL-free; blobs use the typed hex codec
    result += (char)v;
  }
  out = result;
  return true;
}
// Reads what it can, as upstream reads each registry value it can: a line that
// cannot be read is left out and counted, and the rest is kept. False only for
// another version's format, which nothing here can read.
static bool parse_text(const std::string &text, unsigned &skipped, TEntries &entries) {
  const bool encoded = text.compare(0, 11, "# zpf-kv-2\n") == 0;
  if (!encoded && text.compare(0, 9, "# zpf-kv-") == 0)
    return false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string::npos)
      end = text.size();
    const std::string line = text.substr(pos, end - pos);
    pos = end + 1;
    if (line.empty() || line[0] == '#' || line.find_first_not_of(" \t\r") == std::string::npos)
      continue;
    const size_t eq = line.find('=');
    if (eq == std::string::npos || line.find('\0') != std::string::npos) {
      ++skipped;
      continue;
    }
    AString key(line.substr(0, eq).c_str());
    AString value(line.substr(eq + 1).c_str());
    key.Trim();
    // value: inner spaces kept; a CR from a CRLF file dropped; nothing else touched
    if (!value.IsEmpty() && value.Ptr()[value.Len() - 1] == '\r')
      value.DeleteFrom(value.Len() - 1);
    if (encoded) {
      AString decodedKey, decodedValue;
      if (!hex_decode(key, decodedKey) || !hex_decode(value, decodedValue) || decodedKey.IsEmpty() ||
          strlen(decodedKey.Ptr()) != decodedKey.Len()) {
        ++skipped;
        continue;
      }
      key = decodedKey;
      value = decodedValue;
    }
    if (key.IsEmpty()) {
      ++skipped;
      continue;
    }
    put_entry(entries, key.Ptr(), value);
  }
  return true;
}

// Reads the store at the first access. A failure is not final: the next
// access reads it again, so one that passes (no descriptor or memory free at
// that moment) does not disable settings for the session, and values set
// meanwhile (Set_*) are kept over what the file holds. Nothing is changed
// until the file has been read in full. Another version's format is final, as
// nothing here can read it. Returns 0, or the failure: a negative errno, or
// kOtherVersion.
static int load_file_locked() {
  if (g_file_loaded)
    return g_state == kOtherVersion ? kOtherVersion : 0;
  resolve_path_locked();
  try {
    NWindows::NFile::NIO::CInFile file;
    if (!file.Open(g_path.Ptr())) {
      // No such file, or a folder on its path that is a file: nothing is
      // saved there (a save then fails, and the startup warning says so).
      const int error = errno ? errno : EIO;
      if (error != ENOENT && error != ENOTDIR)
        return g_state = -error;
      g_state = 0;
      g_file_loaded = true;
      return 0;
    }

    // Past the size limit, the lines before it are read and the rest counts as
    // damage: the next write drops it.
    const size_t limit = (1 << 20) - 1;
    std::string data;
    bool cut = false;
    for (;;) {
      char buf[4096];
      const ssize_t got = file.read_part(buf, sizeof(buf));
      if (got < 0) {
        if (errno == EINTR)
          continue;
        return g_state = -(errno ? errno : EIO);
      }
      if (got == 0)
        break;
      data.append(buf, (size_t)got);
      if (data.size() > limit) {
        cut = true;
        const size_t last = data.rfind('\n', limit - 1);
        data.resize(last == std::string::npos ? 0 : last + 1);
        break;
      }
    }
    file.Close();

    TEntries loaded;
    unsigned skipped = 0;
    if (!parse_text(data, skipped, loaded)) {
      g_file_loaded = true;
      return g_state = kOtherVersion;
    }
    for (const auto &entry : g_entries.list)
      put_entry(loaded, entry.first.Ptr(), entry.second);
    g_entries.swap(loaded);
    g_state = cut || skipped ? 1 : 0;
    g_file_loaded = true;
    return 0;
  } catch (const std::bad_alloc &) {
    return g_state = -ENOMEM;
  }
}

/* ---------- writing ---------- */

// Writes entries as the store: a temporary file beside it, synced, then
// renamed over it. Returns 0, or the errno that stopped it (EFBIG past the
// size limit); the temporary file is removed then. A change is made in a copy
// of the entries and kept only once it is written, so a failure, or memory
// that runs out, leaves the store as it was.
static int write_file_locked(const TEntries &entries) {
  resolve_path_locked();

  FString dirPrefix;
  if (!NWindows::NFile::NDir::GetOnlyDirPrefix(g_path, dirPrefix))
    return EINVAL;
  if (!NWindows::NFile::NDir::CreateComplexDir(dirPrefix))
    return errno ? errno : EIO;

  // Sorted output keeps the file byte-stable across rewrites, so `diff` on a settings file means
  // something. No two entries have one key.
  std::vector<TEntry> sorted = entries.list;
  std::sort(sorted.begin(), sorted.end(),
            [](const TEntry &a, const TEntry &b) { return before_key(a.first, b.first); });

  AString out;
  out += "# zpf-kv-2\n";
  for (const auto &entry : sorted) {
    out += hex_encode(entry.first);
    out += '=';
    out += hex_encode(entry.second);
    out += '\n';
  }

  if (out.Len() >= (1 << 20))
    return EFBIG;
  const std::string path = zpf::os::text(g_path);
  std::string tmp = path + ".tmp.XXXXXX";
  const int fd = zpf::os::mkostemp(tmp, O_CLOEXEC);
  if (fd < 0)
    return errno ? errno : EIO;
  int error = 0;
  unsigned pos = 0;
  while (!error && pos < out.Len()) {
    const ssize_t n = write(fd, out.Ptr() + pos, out.Len() - pos);
    if (n < 0 && errno == EINTR)
      continue;
    if (n <= 0)
      error = n < 0 && errno ? errno : EIO;
    else
      pos += (unsigned)n;
  }
  if (!error && fsync(fd))
    error = errno;
  if (close(fd) && !error)
    error = errno;
  if (!error && zpf::os::rename(tmp.c_str(), path.c_str()))
    error = errno;
  if (error)
    zpf::os::unlink(tmp.c_str());
  return error;
}
// Writes after as the store and keeps it: every value set (Set_*) is then
// saved. 0, or the failure that left the store and the entries as they were.
static int commit_locked(TEntries &after) {
  if (const int failure = write_file_locked(after))
    return failure;
  g_entries.swap(after);
  g_pending = false;
  return 0;
}

/* ---------- public ---------- */

void Set_Path(const FString &path) {
  KV_LOCK
  g_path = path;
  g_path_resolved = true;
  g_file_loaded = false;
  g_entries.clear();
  g_pending = false;
}

void Path(FString &dest) {
  KV_LOCK
  resolve_path_locked();
  dest = g_path;
}

bool Get_UInt32(const char *key, UInt32 &dest) {
  KV_LOCK
  if (load_file_locked())
    return false;
  const AString *value = get_entry_locked(key);
  if (!value || value->IsEmpty())
    return false;
  const char *end = NULL;
  const UInt32 v2 = ConvertStringToUInt32(value->Ptr(), &end);
  if (!end || *end != 0)
    return false;
  dest = v2;
  return true;
}

static bool parse_bool(const AString &value, bool &dest) {
  if (value == "true") {
    dest = true;
    return true;
  }
  if (value == "false") {
    dest = false;
    return true;
  }
  if (value.IsEmpty())
    return false;
  const char *end = NULL;
  UInt32 n = ConvertStringToUInt32(value.Ptr(), &end);
  if (!end || end == value.Ptr() || *end)
    return false;
  dest = n != 0;
  return true;
}

bool Get_Bool(const char *key, bool &dest) {
  KV_LOCK
  if (load_file_locked())
    return false;
  const AString *value = get_entry_locked(key);
  return value && parse_bool(*value, dest);
}

bool Get_String(const char *key, UString &dest) {
  KV_LOCK
  if (load_file_locked())
    return false;
  const AString *value = get_entry_locked(key);
  if (!value)
    return false;
  dest = zpf::wide(value->Ptr());
  return true;
}

void Set_UInt32(const char *key, UInt32 value) {
  char buf[16];
  ConvertUInt32ToString(value, buf);
  KV_LOCK
  load_file_locked();
  put_entry_locked(key, AString(buf));
  // numeric values are always canonical decimal, so a rewrite cannot drift
}

void Set_Bool(const char *key, bool value) {
  KV_LOCK
  load_file_locked();
  put_entry_locked(key, AString(value ? "true" : "false"));
}

void Set_String(const char *key, const UString &value) {
  const AString utf8(zpf::utf8(value).c_str());
  KV_LOCK
  load_file_locked();
  put_entry_locked(key, utf8);
}

int Read_String(const char *key, AString &value) {
  KV_LOCK
  if (const int failure = load_file_locked())
    return failure;
  const AString *v = get_entry_locked(key);
  if (!v)
    return 1;
  value = *v;
  return 0;
}

int Write_String(const char *key, const AString &value) {
  KV_LOCK
  if (const int failure = load_file_locked())
    return failure;
  // A value the store already holds leaves the file as it is: a dialog that
  // saves all its choices rewrites the file only for those that changed. A
  // value that was only set (Set_*) is not held until a write has saved it.
  if (!g_pending)
    if (const AString *held = get_entry_locked(key))
      if (*held == value)
        return 0;
  TEntries after = g_entries;
  put_entry(after, key, value);
  return commit_locked(after);
}

static int below(const AString &name, const AString &prefix) {
  unsigned segments = 1;
  for (unsigned i = 0; i < prefix.Len(); ++i)
    if (prefix[i] == '/')
      ++segments;
  for (unsigned i = 0; i < name.Len(); ++i)
    if (name[i] == '/' && !--segments)
      return equal_key(name.Left(i), prefix) ? (int)i + 1 : 0;
  return 0;
}
int Scope(const char *key) {
  const AString k(key);
  // Opt-in portability: paths, commands, hardware limits, geometry and unknown
  // extension keys must never accidentally become roaming preferences.
  const char *shared[] = {"Lang",
                          "FM/Toolbars",
                          "FM/TimePrecision",
                          "FM/TimeUTC",
                          "FM/ListMode",
                          "FM/FlatViewArc0",
                          "FM/FlatViewArc1",
                          "FM/ShowDots",
                          "FM/ShowRealFileIcons",
                          "FM/FullRow",
                          "FM/ShowGrid",
                          "FM/SingleClick",
                          "FM/AlternativeSelection",
                          "FM/ShowSystemMenu",
                          "FM/AutoRefresh",
                          "Extraction/ExtractMode",
                          "Extraction/OverwriteMode",
                          "Extraction/ShowPassword",
                          "Extraction/SplitDest",
                          "Extraction/ElimDup",
                          "Extraction/Security",
                          "Compression/Level",
                          "Compression/Archiver",
                          "Compression/ShowPassword",
                          "Compression/EncryptHeaders",
                          "Compression/Security",
                          "Compression/AltStreams",
                          "Compression/HardLinks",
                          "Compression/SymLinks",
                          "Compression/PreserveATime",
                          "Compression/TimePrec",
                          "Compression/MTime",
                          "Compression/ATime",
                          "Compression/CTime",
                          "Compression/SetArcMTime"};
  for (const char *name : shared)
    if (equal_key(k, AString(name)))
      return 2;
  // Per-format tuning can encode machine memory/thread limits and arbitrary
  // user options; keep the entire subtree local rather than guessing.
  return 1;
}
int Reset(int scope) {
  KV_LOCK
  if (const int failure = load_file_locked()) {
    // Resetting everything needs nothing the store holds: a store that
    // cannot be read, or another version's, is replaced by an empty one.
    if (scope != 3)
      return failure;
    TEntries none;
    if (const int written = commit_locked(none))
      return written;
    g_state = 0;
    g_file_loaded = true;
    return 0;
  }
  TEntries after;
  for (const auto &entry : g_entries.list)
    if (!(Scope(entry.first.Ptr()) & scope))
      add_entry(after, entry);
  if (after.list.size() == g_entries.list.size())
    return 0; // absent stays absent, no file creation
  return commit_locked(after);
}
int Delete(const char *key, bool recursive) {
  KV_LOCK
  if (const int failure = load_file_locked())
    return failure;
  TEntries after;
  const AString k(key);
  for (const auto &entry : g_entries.list)
    if (!(recursive ? below(entry.first, k) : equal_key(entry.first, k)))
      add_entry(after, entry);
  if (after.list.size() == g_entries.list.size())
    return 0; // absent stays absent: nothing to write
  return commit_locked(after);
}
int Names(const char *key, std::vector<AString> &names) {
  KV_LOCK
  if (const int failure = load_file_locked())
    return failure;
  std::vector<AString> result;
  const AString k(key);
  for (const auto &entry : g_entries.list) {
    const AString &full = entry.first;
    const unsigned start = k.IsEmpty() ? 0 : (unsigned)below(full, k);
    if (!k.IsEmpty() && !start)
      continue;
    AString name = full.Mid(start, full.Len() - start);
    if (name.Find('/') < 0)
      result.push_back(name);
  }
  std::sort(result.begin(), result.end(), before_key);
  names.swap(result);
  return 0;
}

bool Flush() {
  KV_LOCK
  if (load_file_locked() || write_file_locked(g_entries))
    return false;
  g_pending = false;
  return true;
}

int State() {
  KV_LOCK
  load_file_locked();
  return g_state;
}

int Writable() {
  KV_LOCK
  resolve_path_locked();
  FString folder;
  if (!NWindows::NFile::NDir::GetOnlyDirPrefix(g_path, folder))
    return EINVAL;
  // The folder the store is written in, or the nearest one above it that
  // exists, where the missing ones would be made.
  std::string dir = zpf::os::text(folder);
  for (;;) {
    while (dir.size() > 1 && dir.back() == '/')
      dir.pop_back();
    if (dir.empty())
      dir = ".";
    struct stat st;
    if (!zpf::os::stat(dir.c_str(), &st)) {
      if (!S_ISDIR(st.st_mode))
        return ENOTDIR;
      return zpf::os::access(dir.c_str(), W_OK | X_OK) ? (errno ? errno : EACCES) : 0;
    }
    if (errno != ENOENT || dir == "/" || dir == ".")
      return errno ? errno : EIO;
    const size_t slash = dir.rfind('/');
    if (slash == std::string::npos)
      dir = ".";
    else
      dir.erase(slash ? slash : 1);
  }
}

int64_t Result(int failure) {
  if (failure == kOtherVersion)
    return ZPFM_ERR_DATA;
  return failure < 0 ? zpf::read_result(-failure) : zpf::write_result(failure);
}

int64_t DefaultResult(int64_t result) {
  return result == ZPFM_ERR_ACCESS || result == ZPFM_ERR_READ || result == ZPFM_ERR_NAME_TOO_LONG
             ? ZPFM_ERR_DATA
             : result;
}

} // namespace NKv
} // namespace NZpfm
