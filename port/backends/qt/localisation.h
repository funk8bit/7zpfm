#pragma once
#include "../../abi/text/zpfm_language.h"
#include "../linux/core_text.h"
#include <QCoreApplication>
#include <QGuiApplication>
#include <QDir>
#include <QFile>
#include <QLocale>
#include <QLibraryInfo>
#include <QRegularExpression>
#include <QTranslator>
#include <cstdint>
#include <cstring>
#include <new>
#include <vector>

// Only UI source strings, never filenames, user input or property values.
inline QString zpfTr(const char *source) {
  return QCoreApplication::translate("7zpfm", source);
}

// Adapter for the synchronous internal text seam. Scratch belongs to the caller;
// templates are marked by the producer, and argument is always verbatim data.
// argument fills %1 (zpfm_text.h); a template without %1 comes back as it is,
// with no QString::arg call, which would warn "Argument missing".
inline const char *zpfTextLookup(void *user, const char *source, const char *argument) {
  QString value = zpfTr(source);
  if (argument && value.contains(QRegularExpression(QStringLiteral("%1(?![0-9])"))))
    value = value.arg(QString::fromUtf8(argument));
  auto *scratch = static_cast<QByteArray *>(user);
  *scratch = value.toUtf8();
  return scratch->constData();
}

// The engine's words for a system error (zpf_system_error_text), once main()
// has shared the catalogue with the engine.
using ZpfSystemErrorText = int64_t (*)(int64_t, const char *(*)(void *, const char *, const char *), void *,
                                       char *, int64_t);
inline ZpfSystemErrorText &zpfSystemErrorTextFn() {
  static ZpfSystemErrorText text = nullptr;
  return text;
}
// A system error (an errno value) in the user's language: the engine's words,
// read as the Linux layer reads a text (zpfSizedString), or the system's own
// text before the engine is linked and when the engine has none. The engine
// out of memory wording it throws std::bad_alloc.
inline QString zpfSystemError(int error) {
  if (const auto text = zpfSystemErrorTextFn()) {
    QByteArray scratch;
    const std::string words = zpfSizedString(
        [&](char *out, int64_t capacity) { return text(error, zpfTextLookup, &scratch, out, capacity); });
    if (!words.empty())
      return QString::fromStdString(words);
  }
  return QString::fromLocal8Bit(strerror(error));
}

// Release catalogues are compiled into the executable (see CMakeLists.txt).
// A test may name a folder of its own.
inline QString &zpfCatalogueDirectoryOverride() {
  static QString directory;
  return directory;
}
inline QString zpfCatalogueDirectory() {
  const auto &directory = zpfCatalogueDirectoryOverride();
  return directory.isEmpty() ? QStringLiteral(":/translations") : directory;
}
// The system's languages, most preferred first, as the core reads them for
// every Linux frontend (zpf_system_languages: gettext's order). A test may
// set its own. The core out of memory there throws std::bad_alloc, which ends
// 7zpfm at the fatal exit at the start and in Options
// (core/os/fatal_exit.hpp); when it fails otherwise there are none, and
// *unread says why (ZPFM_OK otherwise).
inline QStringList &zpfSystemLanguagesOverride() {
  static QStringList languages;
  return languages;
}
inline QStringList zpfSystemLanguages(int64_t *unread) {
  *unread = ZPFM_OK;
  const auto &languages = zpfSystemLanguagesOverride();
  if (!languages.isEmpty())
    return languages;
  QStringList out;
  for (const auto &language : zpfSizedTexts(zpf_system_languages, unread))
    out << QString::fromStdString(language);
  return out;
}

// The core's catalogue (zpf_catalogue_open) as Qt's translator: every tr() and
// translate() of the application finds what the core and Swift find in it.
// A catalogue never changes once read, so any thread may translate.
class ZpfCatalogueTranslator : public QTranslator {
  ZpfCatalogue *catalogue_ = nullptr;

public:
  ~ZpfCatalogueTranslator() override { zpf_catalogue_close(catalogue_); }
  // Takes the catalogue (NULL for none).
  void reset(ZpfCatalogue *catalogue) {
    zpf_catalogue_close(catalogue_);
    catalogue_ = catalogue;
  }
  const ZpfCatalogue *catalogue() const { return catalogue_; }
  // A TS file, for tests: true when it is a catalogue that translates something.
  bool load(const QString &path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
      return false;
    const QByteArray data = file.readAll();
    ZpfCatalogue *catalogue = nullptr;
    if (zpf_catalogue_open(data.constData(), data.size(), &catalogue) != ZPFM_OK)
      return false;
    reset(catalogue);
    return !isEmpty();
  }
  bool isEmpty() const override { return zpf_catalogue_count(catalogue_) == 0; }
  // The catalogue has no disambiguated messages: those show their source.
  QString translate(const char *context, const char *source, const char *disambiguation, int) const override {
    if (disambiguation && *disambiguation)
      return QString();
    const char *text = zpf_catalogue_text(catalogue_, context, source);
    return text ? QString::fromUtf8(text) : QString();
  }
};

// A folder of catalogues (7zpfm_<id>.ts) and the Lang setting, as the core
// takes them (ZpfLanguageRequest): the catalogues compiled in, or a test's.
class ZpfCatalogueFolder {
  QString directory_;
  QByteArray setting_;
  std::vector<QByteArray> ids_, system_;
  std::vector<const char *> idList_, systemList_;
  QByteArray data_;
  ZpfLanguageRequest request_{};
  static int64_t read(void *user, const char *id, const char **data, int64_t *size) noexcept {
    auto &folder = *static_cast<ZpfCatalogueFolder *>(user);
    try {
      QFile file(folder.directory_ + QStringLiteral("/7zpfm_") + QString::fromUtf8(id) +
                 QStringLiteral(".ts"));
      if (!file.exists())
        return ZPFM_ERR_NOT_FOUND;
      if (!file.open(QIODevice::ReadOnly))
        return file.error() == QFileDevice::PermissionsError ? ZPFM_ERR_ACCESS : ZPFM_ERR_READ;
      // A catalogue is at most 16 MiB (zpf_catalogue_open): a larger file is not read.
      if (file.size() > (qint64(16) << 20))
        return ZPFM_ERR_DATA;
      folder.data_ = file.readAll();
      if (file.error() != QFileDevice::NoError)
        return ZPFM_ERR_READ;
      *data = folder.data_.constData();
      *size = folder.data_.size();
      return ZPFM_OK;
    } catch (const std::bad_alloc &) {
      return ZPFM_ERR_NO_MEM;
    } catch (...) {
      return ZPFM_ERR_INTERNAL;
    }
  }

public:
  // settingResult and setting as Lang was read; system the system's languages.
  ZpfCatalogueFolder(const QString &directory, int64_t settingResult, const QByteArray &setting,
                     const QStringList &system)
      : directory_(directory.isEmpty() ? zpfCatalogueDirectory() : directory), setting_(setting) {
    const auto files = QDir(directory_).entryList({QStringLiteral("7zpfm_*.ts")}, QDir::Files, QDir::Name);
    for (const auto &file : files)
      ids_.push_back(file.mid(6, file.size() - 9).toUtf8());
    for (const auto &language : system)
      system_.push_back(language.toUtf8());
    for (const auto &id : ids_)
      idList_.push_back(id.constData());
    for (const auto &language : system_)
      systemList_.push_back(language.constData());
    request_.struct_size = sizeof(request_);
    request_.setting_result = settingResult;
    request_.setting = setting_.constData();
    request_.system = systemList_.data();
    request_.system_count = int64_t(systemList_.size());
    request_.available = idList_.data();
    request_.available_count = int64_t(idList_.size());
    request_.read = read;
    request_.user = this;
  }
  ZpfCatalogueFolder(const ZpfCatalogueFolder &) = delete;
  ZpfCatalogueFolder &operator=(const ZpfCatalogueFolder &) = delete;
  const ZpfLanguageRequest *request() const { return &request_; }
};

// Own for the application's lifetime; call before constructing widgets.
// An explicit directory is for tests.
class ZpfLocalisation {
  ZpfCatalogueTranslator translator;
  QTranslator framework;
  QString language_ = QStringLiteral("en");
  ZpfLanguageLoad loaded_{};
  void applyDirection() const {
    if (qobject_cast<QGuiApplication *>(QCoreApplication::instance()))
      QGuiApplication::setLayoutDirection(QLocale(language_).textDirection());
  }

public:
  QString loadedLanguage() const { return language_; }
  const ZpfCatalogue *catalogue() const { return translator.catalogue(); }
  ~ZpfLocalisation() {
    QCoreApplication::removeTranslator(&translator);
    QCoreApplication::removeTranslator(&framework);
    language_ = QStringLiteral("en");
    applyDirection();
  }
  // The language the core chooses (zpf_language_load) for Lang as it was
  // read (ZPFM_OK with its bytes, ZPFM_ERR_NOT_FOUND, or the failure) and
  // the system's languages (zpfSystemLanguages): why they could not be read
  // is the load's failure when it has none of its own, so errorText says
  // that too. True when a catalogue loaded.
  bool load(int64_t settingResult, const QByteArray &setting, const QString &directory = QString(),
            const QString &frameworkDirectory = QString()) {
    int64_t unread = ZPFM_OK;
    const QStringList system = zpfSystemLanguages(&unread);
    QCoreApplication::removeTranslator(&translator);
    QCoreApplication::removeTranslator(&framework);
    translator.reset(nullptr);
    language_ = QStringLiteral("en");
    applyDirection();
    const ZpfCatalogueFolder folder(directory, settingResult, setting, system);
    loaded_ = ZpfLanguageLoad{};
    loaded_.struct_size = sizeof(loaded_);
    zpf_language_load(folder.request(), &loaded_);
    if (loaded_.failure == ZPFM_OK)
      loaded_.failure = unread;
    translator.reset(loaded_.catalogue);
    loaded_.catalogue = nullptr;
    if (!translator.catalogue())
      return false;
    language_ = QString::fromUtf8(loaded_.language);
    const QString qtPath = frameworkDirectory.isEmpty() ? QLibraryInfo::path(QLibraryInfo::TranslationsPath)
                                                        : frameworkDirectory;
    if (framework.load(QLocale(language_), "qtbase", "_", qtPath))
      QCoreApplication::installTranslator(&framework);
    const bool installed = QCoreApplication::installTranslator(&translator);
    if (!installed)
      language_ = QStringLiteral("en");
    applyDirection();
    return installed;
  }
  // A language chosen by name ("" for the system's), as a saved Lang.
  bool load(const QString &language, const QString &directory = QString(),
            const QString &frameworkDirectory = QString()) {
    return load(ZPFM_OK, language.toUtf8(), directory, frameworkDirectory);
  }
  // Upstream's "Error in Lang file" when the catalogue was there but could
  // not be loaded: part 0 its title, 1 the catalogue and why; empty when
  // nothing failed. Read as the Linux layer reads a text (zpfSizedString):
  // the core out of memory wording it throws std::bad_alloc.
  QString errorText(int part) const {
    QByteArray scratch;
    return QString::fromStdString(zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_language_load_error_text(&loaded_, part, zpfTextLookup, &scratch, out, capacity);
    }));
  }
};
