// Typed schema access; storage remains interchangeable with a future registry backend.
#define ZPFM_API __attribute__((visibility("default")))
#include "../../abi/zpfm_settings.h"
#include "zpfm_kv.hpp"
#include "../os/system_result.hpp"
#include "text.hpp"
#include "name_rules.hpp"
#include "../../../vendor/7zip/CPP/Common/UTFConvert.h"
#include "../os/ustring_text.hpp"
#include <string>
#include <vector>
#include <limits>
#include <cstring>
#include <new>

namespace {
// ZPFM_TEXT_RESULT: a buffer is absent with zero capacity or present with a
// positive one. The copy happens only when it fits; otherwise the result is the
// capacity required.
bool text_args_ok(const char *text, int64_t capacity) {
  return capacity == 0 || (capacity > 0 && text);
}
int64_t copy_text(const AString &value, char *text, int64_t capacity) {
  if (uint64_t(capacity) <= value.Len())
    return int64_t(value.Len()) + 1;
  memcpy(text, value.Ptr(), value.Len() + 1);
  return ZPFM_OK;
}
AString pack(const std::vector<unsigned char> &bytes) {
  const char *hex = "0123456789abcdef";
  AString s("blob:");
  for (unsigned char c : bytes) {
    s += hex[c >> 4];
    s += hex[c & 15];
  }
  return s;
}
bool unpack(const AString &s, std::vector<unsigned char> &bytes) {
  if (s.Find("blob:") != 0 || (s.Len() - 5) % 2)
    return false;
  for (unsigned i = 5; i < s.Len(); i += 2) {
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
    bytes.push_back((unsigned char)v);
  }
  return true;
}
// Strict UTF-8: upstream's ConvertUTF8ToUnicode escapes what it cannot read
// and never fails.
bool utf8(const char *p) {
  return p && zpf::valid_utf8(reinterpret_cast<const unsigned char *>(p), strlen(p));
}
bool key_ok(const char *p, bool root = false) {
  if (!utf8(p))
    return false;
  size_t n = strlen(p);
  if (!n)
    return root;
  if (n > 4096 || p[0] == '/' || p[n - 1] == '/')
    return false;
  return !strstr(p, "//") && !strchr(p, '\\');
}
bool decimal(const AString &s, bool sign, int64_t &out) {
  if (s.IsEmpty())
    return false;
  unsigned i = 0;
  bool neg = sign && s[0] == '-';
  if (neg && ++i == s.Len())
    return false;
  uint64_t v = 0, limit = sign ? uint64_t(INT64_MAX) + neg : UINT32_MAX;
  for (; i < s.Len(); ++i) {
    unsigned c = (unsigned char)s[i];
    if (c < '0' || c > '9' || v > (limit - (c - '0')) / 10)
      return false;
    v = v * 10 + c - '0';
  }
  out = neg ? (v == uint64_t(INT64_MAX) + 1 ? INT64_MIN : -int64_t(v)) : int64_t(v);
  return true;
}
int64_t read(const char *key, AString &s) {
  int r = NZpfm::NKv::Read_String(key, s);
  return r == 0 ? ZPFM_OK : r == 1 ? ZPFM_ERR_NOT_FOUND : NZpfm::NKv::Result(r);
}
// A write's result: a store that could not be read refuses it with that reason.
int64_t written(int failure) {
  return failure ? NZpfm::NKv::Result(failure) : ZPFM_OK;
}
void unit(std::vector<unsigned char> &s, unsigned u) {
  s.push_back((unsigned char)u);
  s.push_back((unsigned char)(u >> 8));
}
// UTF-16LE codec: retain blank entries; text after the last NUL is no entry,
// as upstream's GetValue_Strings drops it.
bool decode_list(const std::vector<unsigned char> &s, std::vector<AString> &items) {
  if (s.size() % 2)
    return false;
  UString u;
  for (unsigned i = 0; i < s.size(); i += 2) {
    unsigned c = (unsigned char)s[i] | ((unsigned char)s[i + 1] << 8);
    if (!c) {
      const std::string text = zpf::utf8(u);
      items.push_back(AString(text.c_str()));
      u.Empty();
      continue;
    }
    if (c >= 0xd800 && c <= 0xdbff) {
      if (i + 3 >= s.size())
        return false;
      unsigned d = (unsigned char)s[i + 2] | ((unsigned char)s[i + 3] << 8);
      if (d < 0xdc00 || d > 0xdfff)
        return false;
      c = 0x10000 + ((c - 0xd800) << 10) + d - 0xdc00;
      i += 2;
    } else if (c >= 0xdc00 && c <= 0xdfff)
      return false;
    if (sizeof(wchar_t) == 2 && c > 0xffff) {
      c -= 0x10000;
      u += (wchar_t)(0xd800 + (c >> 10));
      u += (wchar_t)(0xdc00 + (c & 1023));
    } else
      u += (wchar_t)c;
  }
  return true;
}
} // namespace
extern "C" {
// Read a committed snapshot for each eligible allocation. Failed/missing reads
// mean ordinary pages (0); out of memory reading it gives -1, and the
// allocation fails (BigAlloc): its operation ends with NO_MEM. No cached
// global flag can race Apply/reset/restart.
int zpf_large_pages_enabled(void) {
  ZpfmSetting v{};
  const int64_t read = zpfm_settings_get("LargePages", ZPFM_SETTING_BOOL, &v, nullptr, 0);
  return read == ZPFM_ERR_NO_MEM ? -1 : read == ZPFM_OK && v.number;
}
int64_t zpfm_settings_scope(const char *key, int64_t *scope) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || !scope)
      return ZPFM_ERR_INVALID_ARG;
    *scope = NZpfm::NKv::Scope(key);
    return ZPFM_OK;
  });
}
int64_t zpfm_settings_reset(int64_t scope) {
  return zpf::entry([&]() -> int64_t {
    if (scope < 1 || scope > 3)
      return ZPFM_ERR_INVALID_ARG;
    return written(NZpfm::NKv::Reset(int(scope)));
  });
}
int64_t zpfm_settings_get(const char *key, int64_t type, ZpfmSetting *out, char *text, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || !out || type < 1 || type > 5 || !text_args_ok(text, capacity))
      return ZPFM_ERR_INVALID_ARG;
    AString s;
    int64_t r = read(key, s);
    if (r)
      return r;
    ZpfmSetting v = {};
    if (type == ZPFM_SETTING_I64 || type == ZPFM_SETTING_U32) {
      if (!decimal(s, type == ZPFM_SETTING_I64, v.number))
        return ZPFM_ERR_DATA;
    } else if (type == ZPFM_SETTING_BOOL) {
      if (s == "true")
        v.number = 1;
      else if (s == "false")
        v.number = 0;
      else {
        if (!decimal(s, false, v.number))
          return ZPFM_ERR_DATA;
        v.number = !!v.number;
      }
    } else if (type == ZPFM_SETTING_STRING) {
      if (strlen(s.Ptr()) != s.Len() || !utf8(s.Ptr()))
        return ZPFM_ERR_DATA;
      if (int64_t need = copy_text(s, text, capacity))
        return need;
      v.text = text;
    } else {
      std::vector<unsigned char> bytes;
      if (!unpack(s, bytes))
        return ZPFM_ERR_DATA;
      if (uint64_t(capacity) < bytes.size())
        return int64_t(bytes.size());
      if (!bytes.empty())
        memcpy(text, bytes.data(), bytes.size());
      v.bytes = reinterpret_cast<const unsigned char *>(text);
      v.size = int64_t(bytes.size());
    }
    *out = v;
    return ZPFM_OK;
  });
}
int64_t zpfm_settings_set(const char *key, int64_t type, const ZpfmSetting *v) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || type < 1 || type > 5)
      return ZPFM_ERR_INVALID_ARG;
    // No value: the value is removed, as upstream deletes one it does not keep.
    if (!v)
      return written(NZpfm::NKv::Delete(key, false));
    AString s;
    if (type <= ZPFM_SETTING_BOOL) {
      if ((type == ZPFM_SETTING_U32 && (v->number < 0 || uint64_t(v->number) > UINT32_MAX)) ||
          (type == ZPFM_SETTING_BOOL && v->number != 0 && v->number != 1))
        return ZPFM_ERR_INVALID_ARG;
      s = std::to_string(v->number).c_str();
    } else if (type == ZPFM_SETTING_STRING) {
      if (!utf8(v->text) || strlen(v->text) > 262144)
        return ZPFM_ERR_INVALID_ARG;
      s = v->text;
    } else {
      if (v->size < 0 || v->size > 262144 || (v->size && !v->bytes))
        return ZPFM_ERR_INVALID_ARG;
      std::vector<unsigned char> bytes;
      if (v->size)
        bytes.assign(v->bytes, v->bytes + v->size);
      s = pack(bytes);
    }
    return written(NZpfm::NKv::Write_String(key, s));
  });
}
int64_t zpfm_settings_delete(const char *key, int64_t recursive) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || (recursive != 0 && recursive != 1))
      return ZPFM_ERR_INVALID_ARG;
    return written(NZpfm::NKv::Delete(key, recursive != 0));
  });
}
int64_t zpfm_settings_name(const char *key, int64_t index, char *text, int64_t capacity) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key, true) || index < 0 || !text_args_ok(text, capacity))
      return ZPFM_ERR_INVALID_ARG;
    std::vector<AString> names;
    if (const int failure = NZpfm::NKv::Names(key, names))
      return NZpfm::NKv::Result(failure);
    if (uint64_t(index) >= names.size())
      return ZPFM_ERR_NOT_FOUND;
    return copy_text(names[size_t(index)], text, capacity);
  });
}
int64_t zpfm_settings_list_set(const char *key, const char *const *items, int64_t count) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || count < 0 || count > 65536 || (count && !items))
      return ZPFM_ERR_INVALID_ARG;
    std::vector<unsigned char> s;
    for (int64_t i = 0; i < count; ++i) {
      if (!items[i] || strlen(items[i]) > 262144 || !utf8(items[i]))
        return ZPFM_ERR_INVALID_ARG;
      const UString u = zpf::wide(items[i]);
      for (unsigned j = 0; j < u.Len(); ++j) {
        unsigned c = u[j];
        if (c > 0xffff) {
          c -= 0x10000;
          unit(s, 0xd800 + (c >> 10));
          unit(s, 0xdc00 + (c & 1023));
        } else
          unit(s, c);
      }
      unit(s, 0);
      if (s.size() > 262144)
        return ZPFM_ERR_INVALID_ARG;
    }
    return written(NZpfm::NKv::Write_String(key, pack(s)));
  });
}
int64_t zpfm_settings_list_get(const char *key, int64_t index, char *text, int64_t capacity, int64_t *count) {
  return zpf::entry([&]() -> int64_t {
    if (!key_ok(key) || index < 0 || !count || !text_args_ok(text, capacity))
      return ZPFM_ERR_INVALID_ARG;
    AString s;
    int64_t r = read(key, s);
    if (r)
      return r;
    std::vector<AString> items;
    std::vector<unsigned char> bytes;
    if (!unpack(s, bytes) || !decode_list(bytes, items))
      return ZPFM_ERR_DATA;
    *count = int64_t(items.size());
    if (uint64_t(index) >= items.size())
      return ZPFM_ERR_NOT_FOUND;
    return copy_text(items[size_t(index)], text, capacity);
  });
}
}
// The store keeps every value it can read, as upstream does; what it could not
// read is said once, at startup, naming the file. A file that could not be
// read is read again at the next access, and used from then on.
extern "C" int64_t zpf_settings_store_warning_text(ZpfTextLookup lookup, void *user, char *out,
                                                   int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    const int state = NZpfm::NKv::State();
    std::string text;
    if (state != 0) {
      FString path;
      NZpfm::NKv::Path(path);
      const std::string shown = zpf::os::text(path);
      const char *file = shown.c_str();
      if (state > 0) {
        const char *left =
            ZPF_TEXT("Settings that could not be read are ignored, and removed when settings are saved.");
        text = t(ZPF_TEXT("The settings file is corrupted: %1"), file) + "\n" + t(left);
      } else if (state == NZpfm::NKv::kOtherVersion) {
        text = t(ZPF_TEXT("The settings file is from another version of 7zpfm: %1"), file) + "\n" +
               t(ZPF_TEXT("Default settings are used, and changes are not saved."));
      } else {
        text = t(ZPF_TEXT("The settings file cannot be read: %1"), file) + "\n" +
               t(zpfm_strerror(zpf::read_result(-state))) + "\n" +
               t(ZPF_TEXT("Until it can be read, default settings are used and changes are not saved."));
      }
    }
    // A store whose folder takes no new file loses every change, the ones
    // saved at close included, which nothing would say (DIVERGENCES.md).
    if (state >= 0)
      if (const int error = NZpfm::NKv::Writable()) {
        FString path;
        NZpfm::NKv::Path(path);
        if (!text.empty())
          text += "\n";
        text += t(ZPF_TEXT("Settings cannot be saved: %1"), zpf::os::text(path).c_str()) + "\n" +
                t(zpfm_strerror(zpf::write_result(error)));
      }
    return zpf::copyText(text, out, capacity);
  });
}

extern "C" int64_t zpf_settings_reset_text(int64_t result, int64_t scope, ZpfTextLookup lookup, void *user,
                                           char *out, int64_t capacity) {
  if (capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string text;
    if (result != ZPFM_OK) {
      text = t(ZPF_TEXT("Cannot reset the settings: %1"), t(zpfm_strerror(result)).c_str());
      if (scope != ZPFM_SETTINGS_ALL && NZpfm::NKv::State() < 0)
        text += "\n" + t(ZPF_TEXT("To replace the settings file, use --reset-settings all."));
    }
    return zpf::copyText(text, out, capacity);
  });
}
