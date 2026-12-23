#pragma once
#include <limits>
#include "localisation.h"
#include "engine_text.h"
#include "../../abi/zpfm.h"
#include "../../abi/text/zpfm_text.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/display/zpfm_display.h"
#include <QByteArray>
#include <QString>
#include <QStringList>
#include <new>
#include <vector>

// Text the core words in this process's catalogue, as its bytes: fn(args...,
// lookup, user, out, capacity), read as the Linux layer's zpfCoreString reads.
template <typename Fn, typename... Args> QByteArray zpfCoreBytes(Fn fn, Args... args) {
  QByteArray scratch;
  return QByteArray::fromStdString(zpfCoreString(zpfTextLookup, &scratch, fn, args...));
}

// The same, as text.
template <typename Fn, typename... Args> QString zpfCoreText(Fn fn, Args... args) {
  return QString::fromUtf8(zpfCoreBytes(fn, args...));
}

// A result's reason, in the user's language: the core's table.
inline QString zpfEngineError(int64_t result) {
  return zpfCoreText(zpf_result_text, result);
}

// A sentence both frontends show, in the core's words (zpf_frontend_text):
// first and second fill %1 and %2.
inline QString zpfFrontendText(int64_t id, const QString &first = {}, const QString &second = {}) {
  const QByteArray one = first.toUtf8(), two = second.toUtf8();
  return zpfCoreText(zpf_frontend_text, id, one.constData(), two.constData());
}

// An operation's progress window title in the core's words
// (zpf_operation_title_text): a hash in an archive is its method's name; rows,
// when given, receives the rows its window shows.
inline QString zpfOperationTitle(int64_t operation, const char *method = nullptr, int64_t *rows = nullptr) {
  return zpfCoreText(zpf_operation_title_text, operation, method, rows);
}

// A list of names and values or a Test's summary box, in the core's words
// (zpf_rows_copy_text): rows as part takes them, each a name and then its
// value for ZPF_ROWS_COPY, one report for ZPF_ROWS_NAME and ZPF_ROWS_VALUE.
// With result, the core's failure is put there instead of thrown.
inline QString zpfRowsText(int64_t part, const QStringList &rows = {}, int64_t *result = nullptr) {
  std::vector<QByteArray> bytes;
  std::vector<const char *> text;
  for (const auto &row : rows)
    bytes.push_back(row.toUtf8());
  for (const auto &row : bytes)
    text.push_back(row.constData());
  const int64_t count = part == ZPF_ROWS_COPY ? int64_t(text.size() / 2) : int64_t(text.size());
  QByteArray scratch;
  return QString::fromStdString(zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_rows_copy_text(part, text.data(), count, zpfTextLookup, &scratch, out, capacity);
      },
      result));
}

// The status bar's words around zpf_display_status's numbers, in the core's
// words (zpf_display_status_text): a warning in the count's place, a notice
// beside it.
inline QString zpfDisplayStatusText(const ZpfDisplayStatus *status, int64_t part, const QString &warning = {},
                                    const QString &notice = {}) {
  const QByteArray said = warning.toUtf8(), beside = notice.toUtf8();
  return zpfCoreText(zpf_display_status_text, status, part, said.constData(), beside.constData());
}

// The message a progress window lists for an operation's event, in the core's
// words; firstListed keeps the first listed failure. Empty when it is not
// listed.
inline QString zpfOperationEvent(int64_t *firstListed, int64_t kind, const char *path, int64_t result) {
  return zpfCoreText(zpf_operation_event_text, firstListed, kind, path, result);
}

// The message a progress window lists once its operation returned result: the
// reason, when the operation stopped at it or nothing listed says it. When
// memory has run out even
// for that, the reason is the core's own English.
inline QString zpfOperationResult(int64_t firstListed, int64_t result) {
  try {
    return zpfCoreText(zpf_operation_result_text, firstListed, result);
  } catch (const std::bad_alloc &) {
    return QString::fromUtf8(zpfm_strerror(ZPFM_ERR_NO_MEM));
  }
}
