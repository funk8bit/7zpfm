/* The GTK frontend's text, as Qt's localisation.h gives Qt's: each string
 * looked up in context "7zpfm" in the catalogue the core loads
 * (zpf_language_load), the catalogues read from the executable's GResource
 * (7zpfm.gresource.xml). A GTK string with the same English source as Qt's
 * is translated with no catalogue change. */
#ifndef ZPF_GTK_LOCALISATION_H
#define ZPF_GTK_LOCALISATION_H

#include <gtk/gtk.h>

#include "../../abi/text/zpfm_language.h"
#include "../linux/core_text.h"
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <new>
#include <string>
#include <vector>

// The catalogue the frontend's strings are looked up in; NULL for English.
inline ZpfCatalogue *&zpfCatalogue() {
  static ZpfCatalogue *catalogue = nullptr;
  return catalogue;
}

// A literal template that zpfTr looks up later, which the catalogue
// extraction reads (context "7zpfm"), as the Linux layer marks its own.
#define ZPF_TEXT(source) source

// What a test makes of each text zpfTr gives, in place, given its message,
// the catalogue's context and source (the scenario adapter's widest and rtl
// variants change it, its screen checkpoint notes it): a seam as seams.h's, empty
// in the application.
using ZpfTranslated = void (*)(const char *context, const char *source, std::string *text);
inline ZpfTranslated &zpfTranslated() {
  static ZpfTranslated seam = nullptr;
  return seam;
}

// Only UI source strings, never file names, user input or property values.
inline std::string zpfTr(const char *source) {
  const char *text = zpf_catalogue_text(zpfCatalogue(), "7zpfm", source);
  std::string out = text ? text : source;
  if (zpfTranslated())
    zpfTranslated()("7zpfm", source, &out);
  return out;
}

// text with %1, %2... filled in one pass, so that no argument is read as a
// placeholder; a placeholder with no argument stays as it is.
inline std::string zpfArg(const std::string &text, std::initializer_list<std::string> arguments) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const size_t n = i + 1 < text.size() ? size_t(text[i + 1] - '0') : 0;
    const bool next = i + 2 < text.size() && text[i + 2] >= '0' && text[i + 2] <= '9';
    if (text[i] == '%' && n >= 1 && n <= arguments.size() && !next) {
      out += *(arguments.begin() + (n - 1));
      ++i;
    } else {
      out += text[i];
    }
  }
  return out;
}

// The core's lookup (zpfm_text.h): the source translated, %1 filled with
// argument. user is the caller's scratch std::string.
inline const char *zpfTextLookup(void *user, const char *source, const char *argument) {
  auto &scratch = *static_cast<std::string *>(user);
  scratch = argument ? zpfArg(zpfTr(source), {argument}) : zpfTr(source);
  return scratch.c_str();
}

// Text the core words in the frontend's catalogue: fn(args..., lookup, user,
// out, capacity), read as the Linux layer reads it (core_text.h).
template <typename Fn, typename... Args> std::string zpfCoreText(Fn fn, Args... args) {
  std::string scratch;
  return zpfCoreString(zpfTextLookup, &scratch, fn, args...);
}

// A result's reason, in the user's language: the core's table.
inline std::string zpfEngineError(int64_t result) {
  return zpfCoreText(zpf_result_text, result);
}

// A sentence both frontends show (zpf_frontend_text): first and second fill
// %1 and %2; NULL for none.
inline std::string zpfFrontendText(int64_t id, const char *first = nullptr, const char *second = nullptr) {
  return zpfCoreText(zpf_frontend_text, id, first, second);
}

// The catalogues a test chooses from instead of those compiled in (its own
// folder's), and the system's languages it gives instead of the system's,
// as Qt's zpfCatalogueDirectoryOverride and zpfSystemLanguagesOverride: a
// seam as seams.h's, empty in the application. With read set, ids are the
// catalogues there are and read gives each one's bytes (user its user).
struct ZpfCatalogueOverride {
  std::vector<std::string> ids;
  ZpfCatalogueRead read = nullptr;
  void *user = nullptr;
  std::vector<std::string> system;
};
inline ZpfCatalogueOverride &zpfCatalogueOverride() {
  static ZpfCatalogueOverride given;
  return given;
}

// The catalogues compiled in (7zpfm.gresource.xml), as the core reads them
// (ZpfLanguageRequest).
#define ZPF_GTK_CATALOGUES "/org/7zpfm/translations/"
class ZpfGtkCatalogues {
  std::vector<std::string> ids_, system_;
  std::vector<const char *> idList_, systemList_;
  std::string setting_;
  GBytes *data_ = nullptr;
  ZpfLanguageRequest request_{};
  static int64_t read(void *user, const char *id, const char **data, int64_t *size) noexcept {
    auto &self = *static_cast<ZpfGtkCatalogues *>(user);
    try {
      const std::string path = std::string(ZPF_GTK_CATALOGUES "7zpfm_") + id + ".ts";
      if (self.data_)
        g_bytes_unref(self.data_);
      self.data_ = g_resources_lookup_data(path.c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
      if (!self.data_)
        return ZPFM_ERR_NOT_FOUND;
      gsize length = 0;
      *data = static_cast<const char *>(g_bytes_get_data(self.data_, &length));
      // A catalogue is at most 16 MiB (zpf_catalogue_open): a larger one is not read.
      if (length > (gsize(16) << 20))
        return ZPFM_ERR_DATA;
      *size = int64_t(length);
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    } catch (...) {
      return ZPFM_ERR_INTERNAL;
    }
  }

public:
  // settingResult and setting as Lang was read; system the system's languages.
  ZpfGtkCatalogues(int64_t settingResult, const std::string &setting, std::vector<std::string> system)
      : system_(std::move(system)), setting_(setting) {
    const auto &given = zpfCatalogueOverride();
    if (given.read)
      ids_ = given.ids;
    else if (char **names =
                 g_resources_enumerate_children(ZPF_GTK_CATALOGUES, G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr)) {
      for (char **name = names; *name; ++name) {
        const std::string file = *name;
        if (file.size() > 9 && file.compare(0, 6, "7zpfm_") == 0 &&
            file.compare(file.size() - 3, 3, ".ts") == 0)
          ids_.push_back(file.substr(6, file.size() - 9));
      }
      g_strfreev(names);
    }
    for (const auto &id : ids_)
      idList_.push_back(id.c_str());
    for (const auto &language : system_)
      systemList_.push_back(language.c_str());
    request_.struct_size = sizeof(request_);
    request_.setting_result = settingResult;
    request_.setting = setting_.c_str();
    request_.system = systemList_.data();
    request_.system_count = int64_t(systemList_.size());
    request_.available = idList_.data();
    request_.available_count = int64_t(idList_.size());
    request_.read = given.read ? given.read : read;
    request_.user = given.read ? given.user : this;
  }
  ~ZpfGtkCatalogues() {
    if (data_)
      g_bytes_unref(data_);
  }
  ZpfGtkCatalogues(const ZpfGtkCatalogues &) = delete;
  ZpfGtkCatalogues &operator=(const ZpfGtkCatalogues &) = delete;
  const ZpfLanguageRequest *request() const { return &request_; }
};

// The system's languages, most preferred first, as the core reads them for
// every Linux frontend (zpf_system_languages: gettext's order), or a test's.
// The names come NUL after NUL, so they are read as zpfSizedTexts reads them,
// not as one text (zpfSizedString ends a text at its first NUL). The core out
// of memory there throws std::bad_alloc, which ends 7zpfm at the fatal exit
// at the start and in Options (core/os/fatal_exit.hpp); when it fails
// otherwise there are none, and *unread says why (ZPFM_OK otherwise).
inline std::vector<std::string> zpfSystemLanguages(int64_t *unread) {
  *unread = ZPFM_OK;
  if (!zpfCatalogueOverride().system.empty())
    return zpfCatalogueOverride().system;
  return zpfSizedTexts(zpf_system_languages, unread);
}

// The last load's record (its catalogue taken): the language that loaded
// ("en" for English) and the catalogue that could not, for upstream's
// "Error in Lang file" (zpf_language_load_error_text).
inline ZpfLanguageLoad &zpfLanguageLoaded() {
  static ZpfLanguageLoad loaded{sizeof(ZpfLanguageLoad), nullptr, "en", "", ZPFM_OK};
  return loaded;
}

// The direction of language's script, as Qt takes it from QLocale: GTK has
// no call for a language's direction (G-18), so Pango's sample text for the
// language is laid out and its direction read. Left to right before GTK
// starts.
inline GtkTextDirection zpfLanguageDirection(const char *language) {
  if (!gtk_is_initialized())
    return GTK_TEXT_DIR_LTR;
  const char *sample = pango_language_get_sample_string(pango_language_from_string(language));
  GtkWidget *probe = GTK_WIDGET(g_object_ref_sink(gtk_label_new(nullptr)));
  PangoLayout *layout = gtk_widget_create_pango_layout(probe, sample);
  const PangoDirection direction = pango_layout_get_direction(layout, 0);
  g_object_unref(layout);
  g_object_unref(probe);
  return direction == PANGO_DIRECTION_RTL ? GTK_TEXT_DIR_RTL : GTK_TEXT_DIR_LTR;
}
// Every window's direction the loaded language's, once GTK has started: GTK
// then mirrors its boxes, grids, menus and lists.
inline void zpfApplyDirection() {
  if (gtk_is_initialized())
    gtk_widget_set_default_direction(zpfLanguageDirection(zpfLanguageLoaded().language));
}
// A label of data (a size, a date, a name): Pango takes a text's direction
// from its first letter, and the widget's for want of one, so right to left
// "4 096" showed as "096 4". An LTR widget keeps that fallback; xalign, the
// value left to right, is mirrored here as GTK mirrors it for an RTL label.
inline void zpfDataLabel(GtkLabel *label, float xalign) {
  const bool rtl = gtk_widget_get_default_direction() == GTK_TEXT_DIR_RTL;
  gtk_widget_set_direction(GTK_WIDGET(label), GTK_TEXT_DIR_LTR);
  gtk_label_set_xalign(label, rtl ? 1.0f - xalign : xalign);
}

// A window's title as it shows: laid out right to left, one whose words are
// right to left but whose first letter is not ("7-Zip: ..." in Arabic) begins
// with a right-to-left mark (U+200F), its leading left-to-right text in a
// left-to-right isolate (U+2066 ... U+2069), as Qt's zpfWindowTitle: the title
// takes a line's direction from its first letter, as Pango takes it, and the
// isolate keeps "7-Zip" from reading "Zip-7". Every window's title is set
// through zpfSetWindowTitle (the project's tests fail on one that is
// not), as Qt's every title passes its zpfWindowTitle; the run's direction
// rule checks every title it draws. ponytail: right-to-left letters by
// Unicode block, as the core's zpf::right_to_left, not Bidi_Class.
inline std::string zpfWindowTitle(const std::string &text) {
  if (gtk_widget_get_default_direction() != GTK_TEXT_DIR_RTL || !g_utf8_validate(text.c_str(), -1, nullptr))
    return text;
  bool left = false;
  size_t end = 0; // after the leading left-to-right text's last letter or digit
  for (const char *at = text.c_str(); *at; at = g_utf8_next_char(at)) {
    const gunichar c = g_utf8_get_char(at);
    if ((c >= 0x590 && c <= 0x8ff) || (c >= 0xfb1d && c <= 0xfdff) || (c >= 0xfe70 && c <= 0xfeff) ||
        (c >= 0x10800 && c <= 0x10fff) || (c >= 0x1e800 && c <= 0x1efff) || c == 0x200f)
      return left ? "\u200f\u2066" + text.substr(0, end) + "\u2069" + text.substr(end) : text;
    left = left || g_unichar_isalpha(c);
    if (g_unichar_isalnum(c))
      end = size_t(g_utf8_next_char(at) - text.c_str());
  }
  return text;
}
inline void zpfSetWindowTitle(GtkWindow *window, const std::string &text) {
  gtk_window_set_title(window, zpfWindowTitle(text).c_str());
}

// Loads the language the core chooses for Lang as it was read (ZPFM_OK with
// its value, ZPFM_ERR_NOT_FOUND, or the failure) and the system's languages,
// and looks the frontend's strings up in it from then on, in its direction
// once GTK has started. The load's record, for upstream's "Error in Lang
// file": unread, why the system's languages could not be read
// (zpfSystemLanguages), is its failure when the load has none of its own, so
// that is said too.
inline ZpfLanguageLoad zpfLoadLanguage(int64_t settingResult, const std::string &setting,
                                       std::vector<std::string> system, int64_t unread = ZPFM_OK) {
  const ZpfGtkCatalogues catalogues(settingResult, setting, std::move(system));
  ZpfLanguageLoad loaded{};
  loaded.struct_size = sizeof(loaded);
  zpf_language_load(catalogues.request(), &loaded);
  if (loaded.failure == ZPFM_OK)
    loaded.failure = unread;
  zpf_catalogue_close(zpfCatalogue());
  zpfCatalogue() = loaded.catalogue;
  loaded.catalogue = nullptr;
  zpfLanguageLoaded() = loaded;
  zpfApplyDirection();
  return loaded;
}
// The same, with the system's languages as the system gives them.
inline ZpfLanguageLoad zpfLoadLanguage(int64_t settingResult, const std::string &setting) {
  int64_t unread = ZPFM_OK;
  std::vector<std::string> system = zpfSystemLanguages(&unread);
  return zpfLoadLanguage(settingResult, setting, std::move(system), unread);
}

#endif
