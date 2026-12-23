// External-program settings stay in the portable KV store, not toolkit settings.
#define ZPFM_API __attribute__((visibility("default")))
#include "../os/os_edge.hpp"
#include "../os/system_result.hpp"
#include "../../abi/zpfm.h"
#include "zpfm_kv.hpp"
#include "name_rules.hpp"
#include "../ops/exception_barrier.hpp"
#include <cstring>
extern "C" int64_t zpfm_launch_policy(const char *name, int64_t mode) {
  if (!name || mode < ZPFM_OPEN_DEFAULT || mode > ZPFM_OPEN_EDIT)
    return ZPFM_ERR_INVALID_ARG;
  if (mode == ZPFM_OPEN_INSIDE)
    return ZPFM_LAUNCH_INTERNAL;
  if (mode != ZPFM_OPEN_DEFAULT)
    return ZPFM_LAUNCH_EXTERNAL;
  // PanelItemOpen.cpp kStartExtensions (non-CE), 26.03. Match ASCII extensions only.
  const char *dot = std::strrchr(name, '.');
  const char extensions[] =
      " exe bat ps1 com lnk chm msi doc dot xls ppt pps wps wpt wks xlr wdb vsd pub docx docm dotx dotm xlsx xlsm xltx xltm xlsb xps xlam pptx pptm potx potm ppam ppsx ppsm vsdx xsn mpp msg dwf flv swf epub odt ods wb3 pdf ps txt xml xsd xsl xslt hxk hxc htm html xhtml xht mht mhtml htw asp aspx css cgi jsp shtml h hpp hxx c cpp cxx m mm go swift awk sed hta js json php php3 php4 php5 phptml pl pm py pyo rb tcl ts vbs asm mak clw csproj vcproj sln dsp dsw ";
  if (dot && dot[1] && std::strlen(dot + 1) < 16) {
    char pattern[20] = {' '};
    size_t i = 1;
    for (++dot; *dot; ++dot)
      pattern[i++] = *dot >= 'A' && *dot <= 'Z' ? *dot + ('a' - 'A') : *dot;
    pattern[i++] = ' ';
    pattern[i] = 0;
    if (std::strstr(extensions, pattern))
      return ZPFM_LAUNCH_EXTERNAL;
  }
  return ZPFM_LAUNCH_INTERNAL | ZPFM_LAUNCH_EXTERNAL;
}
extern "C" int64_t zpfm_launch_command(int64_t editor, char *out, int64_t capacity) {
  if ((editor != 0 && editor != 1) || !out || capacity <= 0)
    return ZPFM_ERR_INVALID_ARG;
  out[0] = 0;
  return zpf::entry([&]() -> int64_t {
    AString value;
    const int result = NZpfm::NKv::Read_String(editor ? "FM/Editor" : "FM/Viewer", value);
    if (result < 0)
      return NZpfm::NKv::DefaultResult(NZpfm::NKv::Result(result));
    if (result == 1)
      return ZPFM_OK; // backend's native text-editor default
    // A damaged store's text, as the settings reader refuses it (settings_zpfm.cpp).
    if (std::strlen(value.Ptr()) != value.Len() ||
        !zpf::valid_utf8(reinterpret_cast<const unsigned char *>(value.Ptr()), value.Len()))
      return ZPFM_ERR_DATA;
    if (value.Len() >= (uint64_t)capacity)
      return ZPFM_ERR_INVALID_ARG;
    std::memcpy(out, value.Ptr(), value.Len() + 1);
    return ZPFM_OK;
  });
}

// Open-safety policy shared by both frontends; see zpfm_open_safety.h.
#include "../../abi/launch/zpfm_open_safety.h"
#include "text.hpp"
#include <cstdio>
#include <string>
#include <sys/stat.h>
#include <cerrno>
#include <vector>

namespace {

constexpr uint32_t kInvalid = UINT32_MAX;

struct Decoded {
  uint32_t code; // kInvalid for an invalid byte
  unsigned char byte;
};

// Strict UTF-8: no overlong forms, surrogates or values above U+10FFFF.
std::vector<Decoded> decode(const char *text) {
  std::vector<Decoded> result;
  auto p = reinterpret_cast<const unsigned char *>(text);
  while (*p) {
    const unsigned char lead = *p;
    uint32_t code = 0;
    unsigned extra = 0;
    uint32_t minimum = 0;
    if (lead < 0x80) {
      code = lead;
    } else if (lead >= 0xC2 && lead <= 0xDF) {
      code = lead & 0x1F;
      extra = 1;
      minimum = 0x80;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
      code = lead & 0x0F;
      extra = 2;
      minimum = 0x800;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
      code = lead & 0x07;
      extra = 3;
      minimum = 0x10000;
    } else {
      result.push_back({kInvalid, lead});
      ++p;
      continue;
    }
    bool valid = true;
    for (unsigned i = 1; i <= extra; ++i) {
      if ((p[i] & 0xC0) != 0x80) {
        valid = false;
        break;
      }
      code = (code << 6) | (p[i] & 0x3F);
    }
    if (valid && (code < minimum || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF)))
      valid = false;
    if (!valid) {
      result.push_back({kInvalid, lead});
      ++p;
      continue;
    }
    result.push_back({code, lead});
    p += extra + 1;
  }
  return result;
}

// Upstream's IsVirus_Message set, extended to every Unicode space separator.
bool isSpace(uint32_t c) {
  return c == ' ' || c == '\t' || c == 0x00A0 || c == 0x1680 || (c >= 0x2000 && c <= 0x200B) || c == 0x202F ||
         c == 0x205F || c == 0x3000;
}

bool isBidiControl(uint32_t c) {
  return (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069);
}

bool isControl(uint32_t c) {
  return c < 0x20 || (c >= 0x7F && c <= 0x9F) || c == 0x2028 || c == 0x2029;
}

// Invisible format characters that the escaped display must expose.
bool isFormat(uint32_t c) {
  return c == 0x00AD || c == 0x061C || c == 0x180E || (c >= 0x200B && c <= 0x200F) ||
         (c >= 0x202A && c <= 0x202E) || (c >= 0x2060 && c <= 0x206F) || c == 0xFEFF;
}

// Opening these hands control to an interpreter, launcher or installer.
bool executableExtension(const char *name) {
  const char *dot = std::strrchr(name, '.');
  if (!dot || !dot[1] || std::strlen(dot + 1) >= 16)
    return false;
  static const char extensions[] =
      " app command tool terminal workflow action scpt scptd applescript osascript"
      " pkg mpkg prefpane saver qlgenerator kext"
      " sh bash zsh csh tcsh ksh fish py pyc pyo pyw pl pm rb php lua tcl js mjs"
      " jar desktop run appimage flatpakref snap deb rpm"
      " exe com bat cmd ps1 vbs vbe wsf wsh msi msp scr lnk reg hta cpl ";
  char pattern[20] = {' '};
  size_t i = 1;
  for (const char *c = dot + 1; *c; ++c)
    pattern[i++] = *c >= 'A' && *c <= 'Z' ? *c + ('a' - 'A') : *c;
  pattern[i++] = ' ';
  pattern[i] = 0;
  return std::strstr(extensions, pattern) != nullptr;
}

void append(std::string &out, const char *format, unsigned value) {
  char text[24];
  std::snprintf(text, sizeof(text), format, value);
  out += text;
}

void appendUtf8(std::string &out, uint32_t c) {
  if (c < 0x80) {
    out += static_cast<char>(c);
  } else if (c < 0x800) {
    out += static_cast<char>(0xC0 | (c >> 6));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else if (c < 0x10000) {
    out += static_cast<char>(0xE0 | (c >> 12));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (c >> 18));
    out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (c & 0x3F));
  }
}

std::string escape(const char *name) {
  const auto chars = decode(name);
  std::string out;
  for (size_t i = 0; i < chars.size();) {
    const auto c = chars[i].code;
    if (c == kInvalid || (c >= 0xEF80 && c <= 0xEFFF)) {
      // A byte that is not UTF-8, or its escape character (zpfm_text.h).
      append(out, "\\x{%02X}", c == kInvalid ? chars[i].byte : unsigned(c - 0xEF00));
      ++i;
      continue;
    }
    if (isSpace(c)) {
      size_t run = 1;
      while (i + run < chars.size() && chars[i + run].code == c)
        ++run;
      if (c == ' ' && run == 1) {
        out += ' ';
      } else {
        append(out, "\\u{%04X}", c);
        if (run > 1) {
          out += "\xC3\x97";
          append(out, "%u", static_cast<unsigned>(run));
        }
      }
      i += run;
      continue;
    }
    if (c == '\\')
      out += "\\\\";
    else if (isControl(c) || isFormat(c))
      append(out, "\\u{%04X}", c);
    else
      appendUtf8(out, c);
    ++i;
  }
  return out;
}

} // namespace

extern "C" int64_t zpf_open_safety_abi_version(void) {
  return ZPF_OPEN_SAFETY_ABI_VERSION;
}

extern "C" int64_t zpf_open_safety(const char *name, int64_t purpose, int64_t mode, int64_t native_executable,
                                   int64_t *reasons) {
  if (reasons)
    *reasons = 0;
  if (!name || !reasons)
    return ZPFM_ERR_INVALID_ARG;
  if (purpose != ZPF_OPEN_PURPOSE_DESKTOP && purpose != ZPF_OPEN_PURPOSE_TEXT)
    return ZPFM_ERR_INVALID_ARG;
  if (native_executable != 0 && native_executable != 1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    int64_t found = 0;
    unsigned spaces = 0;
    for (const auto &decoded : decode(name)) {
      const auto c = decoded.code;
      // A byte that is not UTF-8 comes as its escape character (zpfm_text.h).
      if (c == kInvalid || (c >= 0xEF80 && c <= 0xEFFF))
        found |= ZPF_OPEN_REASON_INVALID;
      else if (isBidiControl(c))
        found |= ZPF_OPEN_REASON_BIDI;
      else if (isControl(c))
        found |= ZPF_OPEN_REASON_CONTROL;
      spaces = c != kInvalid && isSpace(c) ? spaces + 1 : 0;
      if (spaces >= 5)
        found |= ZPF_OPEN_REASON_SPACES;
    }
    if (executableExtension(name))
      found |= ZPF_OPEN_REASON_EXTENSION;
    // Execute bits on a directory mean search permission, not a program.
    if (mode >= 0 && (mode & S_IFMT) != S_IFDIR && (mode & 0111))
      found |= ZPF_OPEN_REASON_EXECUTE;
    if (native_executable)
      found |= ZPF_OPEN_REASON_NATIVE;
    *reasons = found;
    const int64_t disguised =
        ZPF_OPEN_REASON_SPACES | ZPF_OPEN_REASON_BIDI | ZPF_OPEN_REASON_CONTROL | ZPF_OPEN_REASON_INVALID;
    if (found & disguised)
      return ZPF_OPEN_REFUSE;
    if (purpose == ZPF_OPEN_PURPOSE_DESKTOP && found)
      return ZPF_OPEN_CONFIRM;
    return ZPF_OPEN_ALLOW;
  });
}

extern "C" int64_t zpf_open_safety_path(const char *name, int64_t purpose, const char *path,
                                        int64_t native_executable, int64_t *reasons) {
  // What the system opens: a link's target, so a link to a document is one.
  // One that cannot be examined gives its reason, never a decision made
  // without its mode (an executable's would be lost).
  struct stat st{};
  int64_t mode = -1;
  if (path) {
    const auto opened = zpf::os::presence(path, true, &st);
    if (opened.kind == zpf::os::Presence::Failed)
      return zpf::read_result(opened.error);
    if (opened.kind == zpf::os::Presence::There)
      mode = static_cast<int64_t>(st.st_mode);
  }
  return zpf_open_safety(name, purpose, mode, native_executable, reasons);
}

extern "C" int64_t zpf_open_safety_text(const char *name, int64_t decision, int64_t reasons,
                                        ZpfTextLookup lookup, void *user, char *text, int64_t cap) {
  if (!name || cap < 0 || (!text && cap) ||
      (decision != ZPF_OPEN_ALLOW && decision != ZPF_OPEN_CONFIRM && decision != ZPF_OPEN_REFUSE))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const zpf::Text t{lookup, user};
    std::string said;
    if (decision == ZPF_OPEN_REFUSE)
      said =
          (reasons & ZPF_OPEN_REASON_SPACES
               ? t(ZPF_TEXT("The file looks like a virus (the file name contains long spaces in name)."))
               : t(ZPF_TEXT(
                     "The file looks like a virus (the file name contains hidden control or direction characters)."))) +
          "\n" + escape(name);
    else if (decision == ZPF_OPEN_CONFIRM)
      said = t(
          ZPF_TEXT("Opening this item can run a program or script on this computer:\n%1\n\nOpen it anyway?"),
          escape(name).c_str());
    return zpf::copyText(said, text, cap);
  });
}

extern "C" int64_t zpf_open_safety_escape(const char *name, char *out, int64_t capacity) {
  if (!name || capacity < 0 || (!out && capacity))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    const auto text = escape(name);
    if (out && capacity > static_cast<int64_t>(text.size()))
      std::memcpy(out, text.c_str(), text.size() + 1);
    return static_cast<int64_t>(text.size());
  });
}

extern "C" int64_t zpf_open_selection_allowed(int64_t count) {
  return count <= ZPF_OPEN_SELECTION_LIMIT ? 1 : 0;
}

extern "C" int64_t zpf_open_failure_silent(int64_t result, int64_t inside) {
  return result == ZPFM_ERR_ABORTED || (inside && result == ZPFM_ERR_NO_FORMAT) ? 1 : 0;
}

extern "C" int64_t zpf_open_plan(const char *name, int64_t mode, int64_t folder, int64_t count) {
  if (!name || count < 1 || folder < 0 || folder > ZPF_OPEN_PARENT_SELECTED || mode < ZPFM_OPEN_DEFAULT ||
      mode > ZPFM_OPEN_EDIT)
    return ZPFM_ERR_INVALID_ARG;
  // EditItem: View counts the totals of the folders among the operated items
  // first, whatever is focused; then only a file goes to another program.
  if (mode == ZPFM_OPEN_VIEW || mode == ZPFM_OPEN_EDIT)
    return (mode == ZPFM_OPEN_VIEW ? ZPF_OPEN_STEP_TOTALS : 0) |
           (folder ? 0 : ZPF_OPEN_STEP_CHECK | ZPF_OPEN_STEP_EXTERNAL);
  // "..": OpenSelectedItems goes up when it is focused and selected, and
  // OpenFocusedItemAsInternal when it is focused; nothing else opens it.
  // Open Outside opens the folder above it, selected, with the system's
  // program (OpenFolderExternal).
  if (folder == ZPF_OPEN_PARENT_SELECTED && mode == ZPFM_OPEN_OUTSIDE)
    return ZPF_OPEN_STEP_PARENT;
  if (folder >= ZPF_OPEN_PARENT)
    return mode == ZPFM_OPEN_INSIDE || (mode == ZPFM_OPEN_DEFAULT && folder == ZPF_OPEN_PARENT_SELECTED)
               ? ZPF_OPEN_STEP_UP
               : 0;
  // OpenFocusedItemAsInternal: a folder entered, a file opened as an archive,
  // and nothing to another program, so no name check.
  if (mode == ZPFM_OPEN_INSIDE)
    return ZPF_OPEN_STEP_NAVIGATE;
  // OpenSelectedItems(false): every item to another program. ZPF: the name of
  // a folder is checked too (upstream's OpenFolderExternal checks none): an
  // application bundle is a folder.
  if (mode == ZPFM_OPEN_OUTSIDE)
    return ZPF_OPEN_STEP_CHECK | ZPF_OPEN_STEP_EXTERNAL;
  // OpenSelectedItems(true): the first folder is entered and the loop stops;
  // with several items each file goes to another program.
  if (folder)
    return count > 1 ? ZPF_OPEN_STEP_NAVIGATE | ZPF_OPEN_STEP_LAST : ZPF_OPEN_STEP_NAVIGATE;
  if (count > 1)
    return ZPF_OPEN_STEP_CHECK | ZPF_OPEN_STEP_EXTERNAL;
  // OpenItem(index, true, true): the name checked, then as an archive unless
  // its type always goes to another program (kStartExtensions).
  if (zpfm_launch_policy(name, ZPFM_OPEN_DEFAULT) == ZPFM_LAUNCH_EXTERNAL)
    return ZPF_OPEN_STEP_CHECK | ZPF_OPEN_STEP_EXTERNAL;
  return ZPF_OPEN_STEP_CHECK | ZPF_OPEN_STEP_NAVIGATE | ZPF_OPEN_STEP_EXTERNAL;
}

extern "C" int64_t zpf_open_parent_folder(const char *path, char *out, int64_t capacity) {
  if (!path || path[0] != '/')
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::string p = path;
    while (p.size() > 1 && p.back() == '/')
      p.pop_back();
    struct stat st{};
    p = p.size() > 1 ? p.substr(0, std::max<size_t>(p.rfind('/'), 1)) : "";
    if (!p.empty() && (stat(p.c_str(), &st) || !S_ISDIR(st.st_mode)))
      p.clear();
    return zpf::copyText(p, out, capacity);
  });
}

extern "C" int64_t zpf_open_next(int64_t steps, int64_t mode, int64_t result) {
  if (zpf_open_failure_silent(result, mode == ZPFM_OPEN_INSIDE))
    return ZPF_OPEN_NEXT_SILENT;
  if (result == ZPFM_ERR_WRONG_PASSWORD)
    return ZPF_OPEN_NEXT_WRONG_PASSWORD;
  if ((steps & ZPF_OPEN_STEP_EXTERNAL) && mode == ZPFM_OPEN_DEFAULT && result == ZPFM_ERR_NO_FORMAT)
    return ZPF_OPEN_NEXT_EXTERNAL;
  return ZPF_OPEN_NEXT_REPORT;
}

extern "C" int64_t zpf_desktop_selection_keeps(const char *action, const char *path) {
  if (!action || !path)
    return ZPFM_ERR_INVALID_ARG;
  const bool reads = !strcmp(action, "extract") || !strcmp(action, "here") || !strcmp(action, "extract_to") ||
                     !strcmp(action, "test");
  // Only what does not exist is left out; the action reports any other failure.
  // A path that is not absolute is kept, not looked up in the working folder:
  // the selection refuses it as not local (zpf_cli_desktop_selection).
  if (!reads || path[0] != '/')
    return 1;
  struct stat st{};
  return !zpf::os::lstat(path, &st) || (errno != ENOENT && errno != ENOTDIR) ? 1 : 0;
}
