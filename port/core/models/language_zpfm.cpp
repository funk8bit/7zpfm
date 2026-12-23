// The user interface's language for every frontend (abi/text/zpfm_language.h):
// the TS catalogue reader, and the language upstream's LangUtils.cpp loads
// and its LangPage.cpp lists. Needs only the C++ library, so a frontend's
// own tests can compile it alone.
#include "../os/os_edge.hpp"
#include "../../abi/text/zpfm_language.h"
#include "text.hpp"
#include "../ops/exception_barrier.hpp"
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <new>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

constexpr int64_t kMaxCatalogue = int64_t(16) << 20;
constexpr size_t kMaxDepth = 64;
// Every message holds its context's name: a long one would multiply the
// catalogue's memory by the number of messages.
constexpr size_t kMaxContext = 1024;
// An element's attributes are compared with each other, so they are few.
constexpr size_t kMaxAttributes = 16;

struct Message {
  std::string context, source, translation;
};
bool before(const char *context, const char *source, const char *otherContext, const char *otherSource) {
  const int order = strcmp(context, otherContext);
  return order ? order < 0 : strcmp(source, otherSource) < 0;
}
bool sameKey(const Message &a, const Message &b) {
  return a.context == b.context && a.source == b.source;
}

struct CatalogueData {
  std::string language;
  // Its "zpfm-catalogue" comment (port/i18n/catalogue.py): how it was made.
  std::string provenance;
  // Sorted by context, then source, as strcmp orders them.
  std::vector<Message> messages;
  const char *text(const char *context, const char *source) const {
    const auto at =
        std::lower_bound(messages.begin(), messages.end(), std::make_pair(context, source),
                         [](const Message &m, const std::pair<const char *, const char *> &key) {
                           return before(m.context.c_str(), m.source.c_str(), key.first, key.second);
                         });
    if (at == messages.end() || at->context != context || at->source != source)
      return nullptr;
    return at->translation.c_str();
  }
};

// The placeholders a frontend fills: %1, %2... and upstream's {0}, {1}...,
// sorted, so a translation may reorder them.
std::vector<std::string> placeholders(const std::string &text) {
  std::vector<std::string> found;
  for (size_t i = 0; i < text.size(); ++i) {
    size_t end = i + 1;
    if (text[i] == '%' && end < text.size() && text[end] >= '1' && text[end] <= '9') {
      while (end < text.size() && text[end] >= '0' && text[end] <= '9')
        ++end;
      found.push_back(text.substr(i, end - i));
    } else if (text[i] == '{') {
      while (end < text.size() && text[end] >= '0' && text[end] <= '9')
        ++end;
      if (end > i + 1 && end < text.size() && text[end] == '}')
        found.push_back(text.substr(i, end + 1 - i));
    }
  }
  std::sort(found.begin(), found.end());
  return found;
}

// UTF-8 as XML takes it: no overlong forms, surrogates or values past
// U+10FFFF, and no control characters other than tab, line feed and
// carriage return.
bool validDocument(const unsigned char *s, size_t n) {
  for (size_t i = 0; i < n;) {
    const unsigned c = s[i];
    if (c < 0x80) {
      if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
        return false;
      ++i;
      continue;
    }
    size_t length = 0;
    uint32_t value = 0;
    if (c >= 0xC2 && c <= 0xDF) {
      length = 2;
      value = c & 0x1F;
    } else if (c >= 0xE0 && c <= 0xEF) {
      length = 3;
      value = c & 0x0F;
    } else if (c >= 0xF0 && c <= 0xF4) {
      length = 4;
      value = c & 0x07;
    } else {
      return false;
    }
    if (n - i < length)
      return false;
    for (size_t k = 1; k < length; ++k) {
      const unsigned next = s[i + k];
      if ((next & 0xC0) != 0x80)
        return false;
      value = (value << 6) | (next & 0x3F);
    }
    if ((length == 3 && (value < 0x800 || (value >= 0xD800 && value <= 0xDFFF))) ||
        (length == 4 && (value < 0x10000 || value > 0x10FFFF)))
      return false;
    i += length;
  }
  return true;
}

void appendUtf8(std::string &out, uint32_t value) {
  if (value < 0x80) {
    out += char(value);
  } else if (value < 0x800) {
    out += char(0xC0 | (value >> 6));
    out += char(0x80 | (value & 0x3F));
  } else if (value < 0x10000) {
    out += char(0xE0 | (value >> 12));
    out += char(0x80 | ((value >> 6) & 0x3F));
    out += char(0x80 | (value & 0x3F));
  } else {
    out += char(0xF0 | (value >> 18));
    out += char(0x80 | ((value >> 12) & 0x3F));
    out += char(0x80 | ((value >> 6) & 0x3F));
    out += char(0x80 | (value & 0x3F));
  }
}

bool space(char c) {
  return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}
bool nameStart(char c) {
  const auto u = static_cast<unsigned char>(c);
  return (u >= 'A' && u <= 'Z') || (u >= 'a' && u <= 'z') || u == '_' || u == ':' || u >= 0x80;
}
bool nameChar(char c) {
  return nameStart(c) || (c >= '0' && c <= '9') || c == '.' || c == '-';
}

// The XML a TS file is: elements, attributes, text with the predefined and
// numeric references, CDATA, comments and processing instructions, and no
// DOCTYPE but TS's own. Iterative, so nesting costs no stack.
class TsReader {
public:
  // all: every message, translated or not (the English template).
  TsReader(const char *data, size_t size, bool all = false) : s_(data), n_(size), all_(all) {}
  // False for data that is not a catalogue; throws std::bad_alloc.
  bool read(CatalogueData &out) {
    if (n_ >= 3 && !memcmp(s_, "\xEF\xBB\xBF", 3))
      i_ = 3;
    if (!validDocument(reinterpret_cast<const unsigned char *>(s_) + i_, n_ - i_))
      return false;
    bool rooted = false, closed = false;
    while (i_ < n_) {
      if (s_[i_] != '<') {
        const size_t from = i_;
        while (i_ < n_ && s_[i_] != '<')
          ++i_;
        if (!stack_.empty()) {
          if (!text(from, i_))
            return false;
        } else if (!std::all_of(s_ + from, s_ + i_, space)) {
          return false;
        }
        continue;
      }
      if (starts("<!--")) {
        i_ += 4;
        const size_t from = i_;
        // XML's Comment: "--" only as its end.
        if (!past("--") || i_ >= n_ || s_[i_] != '>')
          return false;
        ++i_;
        // The root's first "zpfm-catalogue" comment says how it was made.
        static const char kProvenance[] = "zpfm-catalogue ";
        const size_t size = i_ - 3 - from, mark = sizeof kProvenance - 1;
        if (stack_.size() == 1 && provenance_.empty() && size >= mark &&
            !memcmp(s_ + from, kProvenance, mark))
          provenance_.assign(s_ + from + mark, size - mark);
      } else if (starts("<?")) {
        if (!past("?>"))
          return false;
      } else if (starts("<![CDATA[")) {
        if (stack_.empty())
          return false;
        i_ += 9;
        const size_t from = i_;
        if (!past("]]>"))
          return false;
        raw(from, i_ - 3);
      } else if (starts("<!DOCTYPE")) {
        if (rooted || !doctype())
          return false;
      } else if (starts("<!")) {
        return false;
      } else if (starts("</")) {
        if (!endTag())
          return false;
        closed = stack_.empty();
      } else {
        if (closed || !startTag(rooted))
          return false;
        rooted = true;
        closed = stack_.empty();
      }
    }
    if (!closed)
      return false;
    out.language = std::move(language_);
    out.provenance = std::move(provenance_);
    out.messages = std::move(messages_);
    return true;
  }

private:
  enum Kind {
    kRoot,
    kContext,
    kName,
    kMessage,
    kSource,
    kTranslation,
    kComment,
    kOther
  };
  struct Open {
    const char *name;
    size_t size;
    Kind kind;
  };
  const char *s_;
  size_t n_, i_ = 0;
  bool all_;
  std::vector<Open> stack_;
  std::string language_, provenance_, context_, source_, translation_, comment_;
  bool finished_ = false, plural_ = false, translated_ = false;
  std::vector<Message> messages_;

  bool starts(const char *literal) const {
    const size_t size = strlen(literal);
    return n_ - i_ >= size && !memcmp(s_ + i_, literal, size);
  }
  // Moves past the next literal, or fails when there is none.
  bool past(const char *literal) {
    const size_t size = strlen(literal);
    for (size_t at = i_; n_ - at >= size; ++at)
      if (!memcmp(s_ + at, literal, size)) {
        i_ = at + size;
        return true;
      }
    return false;
  }
  void spaces() {
    while (i_ < n_ && space(s_[i_]))
      ++i_;
  }
  bool name(const char *&at, size_t &size) {
    if (i_ >= n_ || !nameStart(s_[i_]))
      return false;
    at = s_ + i_;
    while (i_ < n_ && nameChar(s_[i_]))
      ++i_;
    size = size_t(s_ + i_ - at);
    return true;
  }
  static bool is(const char *at, size_t size, const char *literal) {
    return size == strlen(literal) && !memcmp(at, literal, size);
  }
  // Only TS's own: <!DOCTYPE TS>, with no identifiers or declarations.
  bool doctype() {
    i_ += 9;
    const size_t from = i_;
    spaces();
    const char *at = nullptr;
    size_t size = 0;
    if (i_ == from || !name(at, size) || !is(at, size, "TS"))
      return false;
    spaces();
    if (i_ >= n_ || s_[i_] != '>')
      return false;
    ++i_;
    return true;
  }
  // Text and attribute values: references decoded, line ends as XML gives
  // them (CR LF and CR become LF).
  bool decode(size_t from, size_t to, std::string &out) {
    for (size_t at = from; at < to;) {
      const char c = s_[at];
      if (c == '\r') {
        out += '\n';
        at += at + 1 < to && s_[at + 1] == '\n' ? 2 : 1;
        continue;
      }
      if (c != '&') {
        out += c;
        ++at;
        continue;
      }
      const char *semicolon = static_cast<const char *>(memchr(s_ + at, ';', to - at));
      if (!semicolon)
        return false;
      const std::string reference(s_ + at + 1, semicolon);
      at = size_t(semicolon - s_) + 1;
      if (reference == "lt")
        out += '<';
      else if (reference == "gt")
        out += '>';
      else if (reference == "amp")
        out += '&';
      else if (reference == "quot")
        out += '"';
      else if (reference == "apos")
        out += '\'';
      else if (reference.size() > 1 && reference[0] == '#') {
        const bool hex = reference[1] == 'x';
        const size_t first = hex ? 2 : 1;
        if (first >= reference.size() || reference.size() - first > 8)
          return false;
        uint32_t value = 0;
        for (size_t k = first; k < reference.size(); ++k) {
          const char d = reference[k];
          const int digit = d >= '0' && d <= '9'          ? d - '0'
                            : hex && d >= 'a' && d <= 'f' ? d - 'a' + 10
                            : hex && d >= 'A' && d <= 'F' ? d - 'A' + 10
                                                          : -1;
          if (digit < 0)
            return false;
          value = value * (hex ? 16 : 10) + uint32_t(digit);
        }
        const bool character = value == 0x9 || value == 0xA || value == 0xD ||
                               (value >= 0x20 && value <= 0xD7FF) || (value >= 0xE000 && value <= 0xFFFD) ||
                               (value >= 0x10000 && value <= 0x10FFFF);
        if (!character)
          return false;
        appendUtf8(out, value);
      } else {
        return false;
      }
    }
    return true;
  }
  std::string *target() {
    const size_t depth = stack_.size();
    const Kind kind = stack_.back().kind;
    const Kind parent = depth > 1 ? stack_[depth - 2].kind : kRoot;
    if (kind == kName && parent == kContext)
      return &context_;
    if (kind == kSource && parent == kMessage)
      return &source_;
    if (kind == kTranslation && parent == kMessage)
      return &translation_;
    if (kind == kComment && parent == kMessage)
      return &comment_;
    return nullptr;
  }
  bool text(size_t from, size_t to) {
    // XML's CharData: "]]>" only ends a CDATA section.
    if (std::string_view(s_ + from, to - from).find("]]>") != std::string_view::npos)
      return false;
    std::string decoded;
    if (!decode(from, to, decoded))
      return false;
    if (auto *into = target())
      *into += decoded;
    return true;
  }
  void raw(size_t from, size_t to) {
    if (auto *into = target())
      for (size_t at = from; at < to; ++at) {
        if (s_[at] == '\r') {
          *into += '\n';
          if (at + 1 < to && s_[at + 1] == '\n')
            ++at;
        } else {
          *into += s_[at];
        }
      }
  }
  bool startTag(bool rooted) {
    ++i_;
    Open open{};
    if (!name(open.name, open.size))
      return false;
    const Kind parent = stack_.empty() ? kOther : stack_.back().kind;
    if (stack_.empty()) {
      if (rooted || !is(open.name, open.size, "TS"))
        return false;
      open.kind = kRoot;
    } else if (is(open.name, open.size, "TS")) {
      return false;
    } else if (parent == kRoot && is(open.name, open.size, "context")) {
      open.kind = kContext;
      context_.clear();
    } else if (parent == kContext && is(open.name, open.size, "name")) {
      open.kind = kName;
    } else if (parent == kContext && is(open.name, open.size, "message")) {
      open.kind = kMessage;
      source_.clear();
      translation_.clear();
      comment_.clear();
      finished_ = plural_ = translated_ = false;
    } else if (parent == kMessage && is(open.name, open.size, "source")) {
      open.kind = kSource;
    } else if (parent == kMessage && is(open.name, open.size, "translation")) {
      // A message has one translation (zpfm_language.h).
      if (translated_)
        return false;
      open.kind = kTranslation;
      finished_ = translated_ = true;
    } else if (parent == kMessage && is(open.name, open.size, "comment")) {
      open.kind = kComment;
    } else {
      open.kind = kOther;
    }
    std::vector<std::pair<std::string, std::string>> attributes;
    for (;;) {
      const size_t start = i_;
      spaces();
      if (i_ >= n_)
        return false;
      if (s_[i_] == '>' || s_[i_] == '/')
        break;
      const char *at = nullptr;
      size_t size = 0;
      if (i_ == start || !name(at, size))
        return false;
      spaces();
      if (i_ >= n_ || s_[i_] != '=')
        return false;
      ++i_;
      spaces();
      if (i_ >= n_ || (s_[i_] != '"' && s_[i_] != '\''))
        return false;
      const char quote = s_[i_++];
      const size_t from = i_;
      while (i_ < n_ && s_[i_] != quote && s_[i_] != '<')
        ++i_;
      if (i_ >= n_ || s_[i_] != quote)
        return false;
      std::string key(at, size), value;
      if (!decode(from, i_, value))
        return false;
      ++i_;
      if (attributes.size() >= kMaxAttributes)
        return false;
      for (const auto &existing : attributes)
        if (existing.first == key)
          return false;
      attributes.emplace_back(std::move(key), std::move(value));
    }
    for (const auto &[key, value] : attributes) {
      if (open.kind == kRoot && key == "language")
        language_ = value;
      if (open.kind == kMessage && key == "numerus")
        plural_ = value == "yes";
      if (open.kind == kTranslation && key == "type")
        finished_ = false;
    }
    if (s_[i_] == '/') {
      if (i_ + 1 >= n_ || s_[i_ + 1] != '>')
        return false;
      i_ += 2;
      stack_.push_back(open);
      return close();
    }
    ++i_;
    if (stack_.size() >= kMaxDepth)
      return false;
    stack_.push_back(open);
    return true;
  }
  bool endTag() {
    i_ += 2;
    const char *at = nullptr;
    size_t size = 0;
    if (!name(at, size) || stack_.empty() || size != stack_.back().size ||
        memcmp(at, stack_.back().name, size))
      return false;
    spaces();
    if (i_ >= n_ || s_[i_] != '>')
      return false;
    ++i_;
    return close();
  }
  bool close() {
    const Kind kind = stack_.back().kind;
    stack_.pop_back();
    if (kind == kName && context_.size() > kMaxContext)
      return false;
    // A comment that says something disambiguates its message.
    if (kind == kMessage && !plural_ && comment_.empty() && !source_.empty() &&
        (all_ || (finished_ && !translation_.empty())))
      messages_.push_back({context_, source_, all_ ? std::string() : translation_});
    return true;
  }
};

std::shared_ptr<const CatalogueData> readCatalogue(const char *data, size_t size, int64_t &result,
                                                   bool all = false) {
  auto catalogue = std::make_shared<CatalogueData>();
  TsReader reader(data, size, all);
  if (!reader.read(*catalogue)) {
    result = ZPFM_ERR_DATA;
    return nullptr;
  }
  auto &messages = catalogue->messages;
  std::stable_sort(messages.begin(), messages.end(), [](const Message &a, const Message &b) {
    return before(a.context.c_str(), a.source.c_str(), b.context.c_str(), b.source.c_str());
  });
  // A message given twice must say the same: a catalogue that contradicts
  // itself is not one.
  for (size_t k = 1; k < messages.size(); ++k)
    if (sameKey(messages[k - 1], messages[k]) && messages[k - 1].translation != messages[k].translation) {
      result = ZPFM_ERR_DATA;
      return nullptr;
    }
  messages.erase(std::unique(messages.begin(), messages.end(), sameKey), messages.end());
  // The template translates nothing: its messages are kept whole.
  if (!all)
    messages.erase(std::remove_if(messages.begin(), messages.end(),
                                  [](const Message &m) {
                                    return placeholders(m.source) != placeholders(m.translation);
                                  }),
                   messages.end());
  result = ZPFM_OK;
  return catalogue;
}

const char *installedText(const void *catalogue, const char *context, const char *source) {
  return static_cast<const CatalogueData *>(catalogue)->text(context, source);
}

// Each catalogue's language as upstream's language files name themselves
// (IDS_LANG_ENGLISH, IDS_LANG_NATIVE): in English, then in that language.
const struct {
  const char *id, *english, *native;
} kNames[] = {
    {"ar", "Arabic", "العربية"},
    {"de", "German", "Deutsch"},
    {"es", "Spanish", "Español"},
    {"fr", "French", "Français"},
    {"it", "Italian", "Italiano"},
    {"ja", "Japanese", "日本語"},
    {"ko", "Korean", "한국어"},
    {"pt_BR", "Portuguese (Brazil)", "Português (Brasil)"},
    {"pt_PT", "Portuguese (Portugal)", "Português (Portugal)"},
    {"zh_Hans", "Chinese (Simplified)", "简体中文"},
    {"zh_Hant", "Chinese (Traditional)", "繁體中文"},
};

std::string upper(std::string text) {
  for (auto &c : text)
    if (c >= 'a' && c <= 'z')
      c = char(c - 'a' + 'A');
  return text;
}
std::string lower(std::string text) {
  for (auto &c : text)
    if (c >= 'A' && c <= 'Z')
      c = char(c - 'A' + 'a');
  return text;
}

// The catalogues to try for one language, most particular first: the
// language as given, then its more general forms (fr_CA, fr). Chinese takes
// its script's catalogue (the script given, else Traditional for Taiwan,
// Hong Kong and Macao and Simplified otherwise) and Portuguese the
// Brazilian one (the European one for other countries) before the bare
// language. A locale name's codeset and modifier ("de_DE.UTF-8@euro") are
// not part of the language; C and POSIX are English. Nothing for an
// identifier with other characters: an id is never a path.
std::vector<std::string> candidates(const char *identifier) {
  std::string id(identifier ? identifier : "");
  auto plain = [](const std::string &text, const char *more) {
    return std::all_of(text.begin(), text.end(), [&](char c) {
      return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || strchr(more, c);
    });
  };
  const size_t suffix = id.find_first_of(".@");
  if (suffix != std::string::npos) {
    if (!plain(id.substr(suffix), ".@-"))
      return {};
    id.resize(suffix);
  }
  if (id == "C" || id == "POSIX")
    return {"en"};
  if (id.empty() || !plain(id, "_-"))
    return {};
  std::vector<std::string> parts;
  std::string part;
  for (const char c : id + "_") {
    if (c == '_' || c == '-') {
      if (!part.empty())
        parts.push_back(part);
      part.clear();
    } else {
      part += c;
    }
  }
  if (parts.empty())
    return {};
  parts[0] = lower(parts[0]);
  for (size_t k = 1; k < parts.size(); ++k)
    parts[k] =
        parts[k].size() == 4 ? upper(parts[k].substr(0, 1)) + lower(parts[k].substr(1)) : upper(parts[k]);
  const std::string language = parts[0];
  std::string script, region;
  for (size_t k = 1; k < parts.size(); ++k) {
    if (script.empty() && parts[k].size() == 4)
      script = parts[k];
    if (region.empty() && (parts[k].size() == 2 || parts[k].size() == 3))
      region = parts[k];
  }
  auto joined = [&] {
    std::string whole;
    for (const auto &p : parts)
      whole += (whole.empty() ? "" : "_") + p;
    return whole;
  };
  std::vector<std::string> result{joined()};
  // A script-qualified regional preference must still find a regional catalogue.
  if (!script.empty() && !region.empty())
    result.push_back(language + "_" + region);
  while (parts.size() > 1) {
    parts.pop_back();
    result.push_back(joined());
  }
  std::string family;
  if (language == "zh")
    family = "zh_" + (!script.empty()                                      ? script
                      : region == "TW" || region == "HK" || region == "MO" ? std::string("Hant")
                                                                           : std::string("Hans"));
  else if (language == "pt")
    family = region.empty() || region == "BR" ? "pt_BR" : "pt_PT";
  if (!family.empty())
    result.insert(std::find(result.begin(), result.end(), language), family);
  if (std::find(result.begin(), result.end(), language) == result.end())
    result.push_back(language);
  std::vector<std::string> unique;
  for (auto &candidate : result)
    if (std::find(unique.begin(), unique.end(), candidate) == unique.end())
      unique.push_back(std::move(candidate));
  return unique;
}
std::string languageOf(const std::string &id) {
  return id.substr(0, id.find('_'));
}
// An id as the frontend has it: its own most particular form, not English.
bool catalogueId(const char *id) {
  if (!id || !*id || strlen(id) >= ZPF_LANGUAGE_ID_SIZE)
    return false;
  const auto forms = candidates(id);
  return !forms.empty() && forms.front() == id && forms.front() != "en";
}

bool validRequest(const ZpfLanguageRequest *request) {
  return request && request->struct_size == int64_t(sizeof(*request)) && request->system_count >= 0 &&
         request->available_count >= 0 && (request->system || !request->system_count) &&
         (request->available || !request->available_count) && (request->read || !request->available_count);
}
std::vector<std::string> availableIds(const ZpfLanguageRequest *request) {
  std::vector<std::string> ids;
  for (int64_t k = 0; k < request->available_count; ++k) {
    const char *id = request->available[k];
    if (catalogueId(id) && std::find(ids.begin(), ids.end(), id) == ids.end())
      ids.emplace_back(id);
  }
  return ids;
}
// A saved value that is not UTF-8 cannot be read either.
bool saved(const ZpfLanguageRequest *request) {
  if (request->setting_result != ZPFM_OK || !request->setting)
    return false;
  const auto *text = reinterpret_cast<const unsigned char *>(request->setting);
  const size_t size = strlen(request->setting);
  return validDocument(text, size) &&
         std::none_of(text, text + size, [](unsigned char c) { return c < 0x20; });
}

// Reads one of the frontend's catalogues: ZPFM_OK with one that translates
// something, ZPFM_ERR_DATA for one that is not a catalogue or translates
// nothing, or the read's reason.
int64_t load(const ZpfLanguageRequest *request, const std::string &id,
             std::shared_ptr<const CatalogueData> &out) {
  const char *data = nullptr;
  int64_t size = 0;
  int64_t result = request->read(request->user, id.c_str(), &data, &size);
  if (result != ZPFM_OK)
    return result > 0 ? ZPFM_ERR_INTERNAL : result;
  if (size < 0 || (!data && size))
    return ZPFM_ERR_INTERNAL;
  if (size > kMaxCatalogue)
    return ZPFM_ERR_DATA;
  out = readCatalogue(data, size_t(size), result);
  if (result == ZPFM_OK && out->messages.empty()) {
    out.reset();
    result = ZPFM_ERR_DATA;
  }
  return result;
}

// The English template (7zpfm_en.ts, every message the product has), as the
// Language page counts a catalogue against it; none when the frontend has
// none or it cannot be read (upstream counts against 443 lines then).
int64_t loadTemplate(const ZpfLanguageRequest *request, std::shared_ptr<const CatalogueData> &out) {
  const char *data = nullptr;
  int64_t size = 0;
  if (!request->read)
    return ZPFM_ERR_NOT_FOUND;
  int64_t result = request->read(request->user, "en", &data, &size);
  if (result != ZPFM_OK)
    return result > 0 ? ZPFM_ERR_INTERNAL : result;
  if (size < 0 || (!data && size))
    return ZPFM_ERR_INTERNAL;
  if (size > kMaxCatalogue)
    return ZPFM_ERR_DATA;
  out = readCatalogue(data, size_t(size), result, true);
  return result;
}

void copyId(char (&into)[ZPF_LANGUAGE_ID_SIZE], const std::string &id) {
  const size_t size = std::min(id.size(), sizeof(into) - 1);
  memcpy(into, id.data(), size);
  into[size] = 0;
}

} // namespace

struct ZpfCatalogue {
  std::shared_ptr<const CatalogueData> data;
};

struct ZpfLanguageList {
  enum Kind {
    kAutomatic,
    kLanguage
  };
  struct Entry {
    Kind kind;
    std::string value, name, mark;
    std::shared_ptr<const CatalogueData> data;
  };
  std::vector<Entry> entries;
  std::vector<std::string> failed;
  int64_t selected = 0;
  // The entry the automatic one takes, and the English template.
  int64_t automatic = 1;
  std::shared_ptr<const CatalogueData> english;
};

extern "C" {
int64_t zpf_language_abi_version(void) {
  return ZPF_LANGUAGE_ABI_VERSION;
}

int64_t zpf_catalogue_open(const char *data, int64_t size, ZpfCatalogue **out) {
  if (!out || size < 0 || (!data && size))
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  if (size > kMaxCatalogue)
    return ZPFM_ERR_DATA;
  return zpf::entry([&]() -> int64_t {
    int64_t result = ZPFM_OK;
    auto catalogue = readCatalogue(data, size_t(size), result);
    if (result != ZPFM_OK)
      return result;
    *out = new ZpfCatalogue{std::move(catalogue)};
    return ZPFM_OK;
  });
}

void zpf_catalogue_close(ZpfCatalogue *catalogue) {
  delete catalogue;
}

const char *zpf_catalogue_language(const ZpfCatalogue *catalogue) {
  return catalogue ? catalogue->data->language.c_str() : "";
}

int64_t zpf_catalogue_count(const ZpfCatalogue *catalogue) {
  return catalogue ? int64_t(catalogue->data->messages.size()) : 0;
}

const char *zpf_catalogue_text(const ZpfCatalogue *catalogue, const char *context, const char *source) {
  if (!catalogue || !context || !source)
    return nullptr;
  return catalogue->data->text(context, source);
}

void zpf_language_install(const ZpfCatalogue *catalogue) {
  zpf::entry_void("zpf_language_install", [&] {
    std::shared_ptr<const void> held;
    if (catalogue)
      held = catalogue->data;
    auto &shared = zpf::user_catalogue();
    std::lock_guard<std::mutex> lock(shared.mutex);
    shared.catalogue.swap(held);
    shared.text = catalogue ? installedText : nullptr;
  });
}

int64_t zpf_language_load(const ZpfLanguageRequest *request, ZpfLanguageLoad *out) {
  return zpf::entry([&]() -> int64_t {
    if (!validRequest(request) || !out || out->struct_size != int64_t(sizeof(*out)))
      return ZPFM_ERR_INVALID_ARG;
    out->catalogue = nullptr;
    copyId(out->language, "en");
    out->failed[0] = 0;
    out->failure = ZPFM_OK;
    std::string trying;
    try {
      const auto available = availableIds(request);
      // Upstream reads no Lang when it cannot (ReadRegLang) and so takes the
      // system's language, as for none saved.
      std::vector<const char *> languages;
      if (saved(request) && *request->setting)
        languages.push_back(request->setting);
      else
        languages.assign(request->system, request->system + request->system_count);
      for (const char *language : languages) {
        for (const auto &id : candidates(language)) {
          if (id == "en")
            return ZPFM_OK;
          if (std::find(available.begin(), available.end(), id) == available.end())
            continue;
          trying = id;
          std::shared_ptr<const CatalogueData> catalogue;
          const int64_t result = load(request, id, catalogue);
          if (result == ZPFM_ERR_NO_MEM)
            throw std::bad_alloc();
          if (result == ZPFM_ERR_NOT_FOUND)
            continue;
          if (result != ZPFM_OK) {
            if (!out->failed[0]) {
              copyId(out->failed, id);
              out->failure = result;
            }
            continue;
          }
          const auto &named = catalogue->language;
          out->catalogue = new ZpfCatalogue{std::move(catalogue)};
          copyId(out->language, catalogueId(named.c_str()) || named == "en" ? named : id);
          return ZPFM_OK;
        }
        // An explicit choice is that language or English, as upstream's.
        if (saved(request) && *request->setting)
          break;
      }
      return ZPFM_OK;
    } catch (...) {
      // Out of memory ends the load in English and is said as such.
      const int64_t failed = zpf::abi_exception();
      zpf_catalogue_close(out->catalogue);
      out->catalogue = nullptr;
      copyId(out->language, "en");
      copyId(out->failed, trying);
      out->failure = failed;
      return failed;
    }
  });
}

int64_t zpf_language_list_open(const ZpfLanguageRequest *request, ZpfLanguageList **out) {
  if (!validRequest(request) || !out)
    return ZPFM_ERR_INVALID_ARG;
  *out = nullptr;
  return zpf::entry([&]() -> int64_t {
    auto list = std::make_unique<ZpfLanguageList>();
    list->entries.push_back({ZpfLanguageList::kAutomatic, "", "", "", nullptr});
    list->entries.push_back({ZpfLanguageList::kLanguage, "en", "English : English", "---", nullptr});
    if (loadTemplate(request, list->english) == ZPFM_ERR_NO_MEM)
      return ZPFM_ERR_NO_MEM;
    std::vector<ZpfLanguageList::Entry> catalogues;
    for (const auto &id : availableIds(request)) {
      std::shared_ptr<const CatalogueData> catalogue;
      const int64_t result = load(request, id, catalogue);
      if (result == ZPFM_ERR_NO_MEM)
        return ZPFM_ERR_NO_MEM;
      if (result == ZPFM_ERR_NOT_FOUND)
        continue;
      if (result != ZPFM_OK) {
        list->failed.push_back("7zpfm_" + id + ".ts");
        continue;
      }
      std::string name = id;
      for (const auto &known : kNames)
        if (id == known.id)
          name = std::string(known.english) + " : " + known.native;
      catalogues.push_back({ZpfLanguageList::kLanguage, id, name, "", catalogue});
    }
    // Upstream marks the system language's file "***" and its other forms
    // "+++" (Lang_GetShortNames_for_DefaultLang): here the catalogue the
    // automatic choice takes, walking the system's languages as
    // zpf_language_load does.
    std::string taken;
    for (int64_t k = 0; k < request->system_count && taken.empty(); ++k) {
      bool english = false;
      for (const auto &id : candidates(request->system[k])) {
        english = id == "en";
        const bool listed =
            std::any_of(catalogues.begin(), catalogues.end(),
                        [&](const ZpfLanguageList::Entry &entry) { return entry.value == id; });
        if (english || listed) {
          taken = english ? std::string() : id;
          break;
        }
      }
      if (english)
        break;
    }
    for (auto &entry : catalogues)
      entry.mark = taken.empty()                                  ? ""
                   : entry.value == taken                         ? "***"
                   : languageOf(entry.value) == languageOf(taken) ? "+++"
                                                                  : "";
    std::stable_sort(catalogues.begin(), catalogues.end(),
                     [](const ZpfLanguageList::Entry &a, const ZpfLanguageList::Entry &b) {
                       return lower(a.name) < lower(b.name);
                     });
    list->entries.insert(list->entries.end(), catalogues.begin(), catalogues.end());
    for (size_t k = 2; k < list->entries.size() && !taken.empty(); ++k)
      if (list->entries[k].value == taken)
        list->automatic = int64_t(k);
    // A saved language with no entry selects English, as upstream's page.
    const std::string value = saved(request) ? request->setting : "";
    const auto found =
        std::find_if(list->entries.begin(), list->entries.end(),
                     [&](const ZpfLanguageList::Entry &entry) { return entry.value == value; });
    list->selected = found == list->entries.end() ? 1 : int64_t(found - list->entries.begin());
    *out = list.release();
    return ZPFM_OK;
  });
}

void zpf_language_list_close(ZpfLanguageList *list) {
  delete list;
}

int64_t zpf_language_list_count(const ZpfLanguageList *list) {
  return list ? int64_t(list->entries.size()) : 0;
}

int64_t zpf_language_list_selected(const ZpfLanguageList *list) {
  return list ? list->selected : 0;
}

int64_t zpf_language_list_value(const ZpfLanguageList *list, int64_t index, char *out, int64_t capacity) {
  if (!list || index < 0 || index >= int64_t(list->entries.size()))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] { return list->entries[size_t(index)].value; });
}

int64_t zpf_language_list_label(const ZpfLanguageList *list, int64_t index, ZpfTextLookup lookup, void *user,
                                char *out, int64_t capacity) {
  if (!list || index < 0 || index >= int64_t(list->entries.size()))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] {
    const auto &entry = list->entries[size_t(index)];
    if (entry.kind == ZpfLanguageList::kAutomatic)
      return zpf::Text{lookup, user}(ZPF_TEXT("Automatic (system locale)"));
    // A language's names are its own, in every language, as upstream's.
    return entry.mark.empty() ? entry.name : entry.name + "  " + entry.mark;
  });
}

int64_t zpf_language_list_info(const ZpfLanguageList *list, int64_t index, ZpfTextLookup lookup, void *user,
                               char *out, int64_t capacity) {
  if (!list || index < 0 || index >= int64_t(list->entries.size()))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] {
    const zpf::Text t{lookup, user};
    const auto &entry = list->entries[size_t(
        list->entries[size_t(index)].kind == ZpfLanguageList::kAutomatic ? list->automatic : index)];
    const auto *english = list->english.get();
    const size_t total = english ? english->messages.size() : 0;
    // Each matched against the template, as upstream's ids against en.ttt:
    // the template's messages it does not translate, and its own the
    // template does not have.
    std::vector<const Message *> missing, extra;
    size_t matched = 0;
    if (entry.data && english) {
      const auto &mine = entry.data->messages, &all = english->messages;
      for (size_t a = 0, b = 0; a < all.size() || b < mine.size();) {
        if (b == mine.size() || (a < all.size() && before(all[a].context.c_str(), all[a].source.c_str(),
                                                          mine[b].context.c_str(), mine[b].source.c_str())))
          missing.push_back(&all[a++]);
        else if (a == all.size() || !sameKey(all[a], mine[b]))
          extra.push_back(&mine[b++]);
        else
          ++a, ++b, ++matched;
      }
    }
    const size_t lines = !entry.data ? total : english ? matched + extra.size() : entry.data->messages.size();
    std::string text = entry.value;
    if (entry.data || english)
      text += " : " + std::to_string(lines);
    if (total)
      text += " / " + std::to_string(total) + " = " + std::to_string(lines * 100 / total) + "%";
    text += '\n';
    // Upstream's comment lines: here how the catalogue was made.
    const auto field = [&](const char *name) {
      const std::string &json = entry.data ? entry.data->provenance : std::string();
      const std::string key = std::string("\"") + name + "\":";
      const size_t at = json.find(key);
      if (at == std::string::npos)
        return std::string();
      size_t from = at + key.size();
      if (from < json.size() && json[from] != '"')
        return json.substr(from, json.find_first_of(",}", from) - from);
      const size_t end = json.find('"', ++from);
      return end == std::string::npos ? std::string() : json.substr(from, end - from);
    };
    std::string made = field("method");
    if (!made.empty()) {
      if (const std::string date = field("date"); !date.empty())
        made += ", " + date;
      text +=
          (field("human_reviewed") == "false" ? t(ZPF_TEXT("%1, not reviewed"), made.c_str()) : made) + '\n';
    }
    const auto section = [&](const std::string &name, const std::vector<const Message *> &messages) {
      if (messages.empty())
        return;
      text += "\n------ " + name + ": " + std::to_string(messages.size()) + " :\n";
      for (size_t k = 0; k < messages.size() && k < 50; ++k) {
        const std::string line = messages[k]->context + " : " + messages[k]->source;
        if (line.size() <= 1500)
          text += line + '\n';
      }
    };
    section(t(ZPF_TEXT("Missing lines")), missing);
    section(t(ZPF_TEXT("Extra lines")), extra);
    return text;
  });
}

int64_t zpf_language_list_error_text(const ZpfLanguageList *list, int64_t part, ZpfTextLookup lookup,
                                     void *user, char *out, int64_t capacity) {
  if (!list || part < 0 || part > 1)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::text_entry(out, capacity, [&] {
    std::string text;
    if (list->failed.empty())
      return text;
    if (part == 0)
      return zpf::Text{lookup, user}(ZPF_TEXT("Error in Lang file"));
    for (const auto &file : list->failed)
      text += (text.empty() ? "" : " ") + file;
    return text;
  });
}
}

extern "C" int64_t zpf_system_languages(char *out, int64_t capacity, int64_t *count) {
  if (capacity < 0 || (!out && capacity) || !count)
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    std::vector<std::string> languages;
    std::string locale;
    for (const char *name : {"LC_ALL", "LC_MESSAGES", "LANG"})
      if (std::string value; zpf::os::getenv(name, value) && !value.empty()) {
        locale = value;
        break;
      }
    // As gettext's guess_category_value: LANGUAGE's list alone, unless the
    // locale is C or POSIX (or none is set); else the locale.
    std::string languageList;
    zpf::os::getenv("LANGUAGE", languageList);
    const char *list = languageList.c_str();
    if (*list && !locale.empty() && locale != "C" && locale != "POSIX") {
      std::string part;
      for (const char *p = list;; ++p) {
        if (*p && *p != ':') {
          part += *p;
          continue;
        }
        if (!part.empty())
          languages.push_back(part);
        part.clear();
        if (!*p)
          break;
      }
    }
    if (languages.empty() && !locale.empty())
      languages.push_back(locale);
    std::string text;
    for (const auto &l : languages)
      text += l + '\0';
    *count = int64_t(languages.size());
    const int64_t needed = int64_t(text.size()) + 1;
    if (capacity >= needed) {
      std::memcpy(out, text.data(), text.size());
      out[text.size()] = 0;
    }
    return needed;
  });
}
