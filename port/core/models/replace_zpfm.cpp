#include "../../abi/replace/zpfm_replace.h"
#include "../../abi/transfer/zpfm_transfer_ask.h"
#include <cstring>
#include <string>
#include "text.hpp"
#include <vector>
#include <new>
struct zpf_replace {
  bool extras, default_no, pending = false;
  int64_t remembered = ZPF_R_ASK, decision = ZPF_R_ASK;
  std::string files[2];
};
namespace {
// Validate UTF-8 and split only at scalar boundaries for upstream's 72-character
// middle elision. Reject overlong sequences, surrogates and out-of-range scalars.
bool boundaries(const std::string &s, std::vector<size_t> &b) {
  for (size_t i = 0; i < s.size();) {
    b.push_back(i);
    unsigned c = (unsigned char)s[i++], v = c;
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
    } else if (c >= 0x80)
      return false;
    for (int j = 0; j < n; ++j) {
      if (i == s.size())
        return false;
      c = (unsigned char)s[i++];
      if ((c & 0xc0) != 0x80)
        return false;
      v = (v << 6) | (c & 63);
    }
    if ((n == 1 && v < 128) || (n == 2 && v < 2048) || (n == 3 && v < 65536) || v > 0x10ffff ||
        (v >= 0xd800 && v <= 0xdfff))
      return false;
  }
  b.push_back(s.size());
  return true;
}
bool valid(const char *s) {
  std::vector<size_t> b;
  return s && boundaries(s, b);
}
// COverwriteDialog::ReduceString: past 72 characters, the first and last 36.
std::string reduce(std::string s) {
  s = zpf::reduced(s, 72, 36);
  if (!s.empty() && s.back() == ' ')
    s = '"' + s + '"';
  return s;
}
bool format(const zpf_replace_file *f, std::string &out, const zpf::Text &t) {
  if (!f || f->size < -1 || !valid(f->path) || !*f->path || (f->modified && !valid(f->modified)))
    return false;
  std::string path = f->path;
  auto pos = path.find_last_of('/');
  out = reduce(pos == std::string::npos ? "" : path.substr(0, pos + 1)) + "\n" +
        reduce(path.substr(pos == std::string::npos ? 0 : pos + 1)) + "\n";
  if (f->size >= 0) {
    // Each size isolated from right-to-left words (zpf::filled), the larger
    // unit's whole from the bytes' (zpf::isolated).
    const std::string bytes = zpf::filled(t(ZPF_TEXT("%1 bytes")), std::to_string(f->size));
    out += bytes;
    if (f->size >= 1024) {
      int shift = f->size >= (int64_t(10) << 30) ? 30 : f->size >= (10 << 20) ? 20 : 10;
      out += " : " + zpf::isolated(zpf::filled(t(shift == 30   ? ZPF_TEXT("%1 GiB")
                                                 : shift == 20 ? ZPF_TEXT("%1 MiB")
                                                               : ZPF_TEXT("%1 KiB")),
                                               std::to_string(f->size >> shift)),
                                   bytes);
    }
  }
  out += '\n';
  if (f->modified)
    out += zpf::filled(t(ZPF_TEXT("Modified: %1")), f->modified);
  return true;
}
} // namespace
extern "C" {
int zpf_replace_open(int64_t version, int64_t extras, int64_t no, zpf_replace **out) {
  if (!out || version != ZPF_REPLACE_ABI_VERSION || extras < 0 || extras > 1 || no < 0 || no > 1)
    return -1;
  return zpf::entry_or(-2, [&]() -> int {
    auto *m = new zpf_replace;
    m->extras = extras;
    m->default_no = no;
    *out = m;
    return 0;
  });
}
void zpf_replace_close(zpf_replace *m) {
  delete m;
}
int zpf_replace_info_get(const zpf_replace *m, zpf_replace_info *out) {
  if (!m || !out)
    return -1;
  *out = {ZPF_REPLACE_ABI_VERSION, m->extras ? ZPF_R_CAP_ALL : 0, m->default_no ? ZPF_R_NO : ZPF_R_YES};
  return 0;
}
int zpf_replace_begin(zpf_replace *m, const zpf_replace_file *a, const zpf_replace_file *b, int64_t *out) {
  return zpf_replace_begin_text(m, a, b, out, nullptr, nullptr);
}
int zpf_replace_begin_text(zpf_replace *m, const zpf_replace_file *a, const zpf_replace_file *b, int64_t *out,
                           ZpfTextLookup lookup, void *user) {
  const zpf::Text t{lookup, user};
  if (!m || !out || m->pending)
    return -1;
  return zpf::entry_or(-2, [&]() -> int {
    std::string texts[2];
    if (!format(a, texts[0], t) || !format(b, texts[1], t))
      return -1;
    m->files[0].swap(texts[0]);
    m->files[1].swap(texts[1]);
    m->decision = m->remembered;
    m->pending = m->decision == ZPF_R_ASK;
    *out = m->decision;
    return 0;
  });
}
int zpf_replace_choose(zpf_replace *m, int64_t action, int64_t *out) {
  if (!m || !out || !m->pending || action < 0 || action >= ZPF_R_ACTION_COUNT)
    return -1;
  bool all = action == ZPF_R_YES_ALL || action == ZPF_R_NO_ALL || action == ZPF_R_AUTO_RENAME;
  if (all && !m->extras)
    return -1;
  static const int64_t decisions[] = {ZPF_R_REPLACE, ZPF_R_REPLACE, ZPF_R_RENAME,
                                      ZPF_R_SKIP,    ZPF_R_SKIP,    ZPF_R_ABORT};
  m->decision = decisions[action];
  if (all || action == ZPF_R_CANCEL)
    m->remembered = m->decision;
  m->pending = false;
  *out = m->decision;
  return 0;
}
int zpf_replace_decision(const zpf_replace *m, int64_t *out) {
  if (!m || !out)
    return -1;
  *out = m->decision;
  return 0;
}
const char *zpf_replace_file_text(const zpf_replace *m, int64_t incoming) {
  return m && incoming >= 0 && incoming < 2 ? m->files[incoming].c_str() : nullptr;
}
const char *zpf_replace_title(void) {
  return "Confirm File Replace";
}
const char *zpf_replace_label(int64_t i) {
  static const char *s[] = {"Destination folder already contains processed file.",
                            "Would you like to replace the existing file", "with this one?"};
  return i >= 0 && i < 3 ? s[i] : nullptr;
}
const char *zpf_replace_button(int64_t i) {
  static const char *s[] = {"&Yes", "Yes to &All", "A&uto Rename", "&No", "No to A&ll", "&Cancel"};
  return i >= 0 && i < ZPF_R_ACTION_COUNT ? s[i] : nullptr;
}
}

// The question's decision as an operation's answer, for every frontend
// (zpfm_replace.h); its times are worded with the panels' (zpf_replace_time,
// display_text_zpfm.cpp).
extern "C" int64_t zpf_replace_answer(int64_t decision, int64_t extract) {
  if (decision < 0)
    return decision;
  switch (decision) {
  case ZPF_R_REPLACE:
    return extract ? 1 : ZPF_TRANSFER_REPLACE_ITEM;
  case ZPF_R_SKIP:
    return extract ? 2 : ZPF_TRANSFER_SKIP_ITEM;
  case ZPF_R_RENAME:
    return extract ? 3 : ZPF_TRANSFER_RENAME_ITEM;
  default:
    return ZPFM_ERR_ABORTED;
  }
}
