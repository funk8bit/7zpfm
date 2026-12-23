#pragma once
/* Text crossing the C interface in the Qt frontend, both ways
 * (frontend_text_check fails on a crossing elsewhere that is not reviewed).
 * Header-only: the dialog libraries compile it without the engine.
 *
 * To C: C takes a NUL as the end of a text, and a QString can hold one (a
 * paste, an input method), so a text holding one is refused with
 * ZPFM_ERR_TEXT_NUL rather than passed on cut there (docs/abi.md). Text a user
 * can give goes through zpfEngineText.
 *
 * From C: a text is read at the size the engine says it needs (zpfSizedBytes,
 * over the Linux layer's zpfSizedString), or, when an operation writes it once
 * beside its result, into room its contract bounds (zpfWithMessage). */
#include "../../abi/zpfm.h"
#include "../linux/core_text.h"
#include "localisation.h"
#include <QByteArray>
#include <QList>
#include <QString>
#include <climits>
#include <limits>
#include <new>
#include <utility>

/* text as UTF-8 in *out, ZPFM_OK; or ZPFM_ERR_TEXT_NUL with *out empty. */
inline int64_t zpfEngineText(const QString &text, QByteArray *out) {
  if (text.contains(QChar(0))) {
    out->clear();
    return ZPFM_ERR_TEXT_NUL;
  }
  *out = text.toUtf8();
  return ZPFM_OK;
}
/* ZPFM_ERR_TEXT_NUL's words, the core's (zpfm_strerror), for a dialog that
 * links no engine table. */
inline QString zpfEngineTextRefusal() {
  return zpfTr("The text contains a NUL character.");
}

// A text the C interface gives in the buffer convention (zpfm_text.h), read
// at the size it says it needs, as the Linux layer's zpfSizedString reads it
// (backends/linux/core_text.h): empty when there is none or it fails; with
// result, the engine's failure is put there; without it, the engine running
// out of memory throws std::bad_alloc, as a QByteArray that cannot be made
// does. Every text the Qt frontend reads at a size goes through here
// (frontend_text_check).
template <typename Fill> QByteArray zpfSizedBytes(Fill fill, int64_t *result = nullptr) {
  return QByteArray::fromStdString(zpfSizedString(std::move(fill), result));
}

// Words the C interface gives one after another, each ending in NUL, with
// their number (zpf_command_split's convention), read at the size it says they
// need: fill(out, capacity, &count), sized again when the words changed in
// between, as zpfSizedString reads (a setting read from disk can). *result
// gets the engine's failure at either call, ZPFM_OK otherwise; the engine
// running out of memory throws std::bad_alloc, as a size a QByteArray cannot
// hold does.
template <typename Fill> QList<QByteArray> zpfSizedWords(Fill fill, int64_t *result) {
  *result = ZPFM_OK;
  int64_t failed = ZPFM_ERR_INTERNAL; // words that changed at every reading
  for (int attempt = 0; attempt < 4; ++attempt) {
    int64_t count = 0;
    const int64_t size = fill(static_cast<char *>(nullptr), int64_t(0), &count);
    if (size == 0 || (size > 0 && count == 0))
      return {};
    if (size > std::numeric_limits<qsizetype>::max())
      throw std::bad_alloc();
    QByteArray out(qsizetype(size < 0 ? 0 : size), 0);
    const int64_t filled = size < 0 ? size : fill(out.data(), size, &count);
    if (filled < 0) {
      failed = filled;
      break;
    }
    if (filled != size)
      continue;
    QList<QByteArray> words;
    for (qsizetype i = 0, at = 0; i < count && at < out.size(); ++i) {
      words.append(QByteArray(out.constData() + at));
      at += words.last().size() + 1;
    }
    return words;
  }
  if (failed == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  *result = failed;
  return {};
}

// A message an operation writes once beside its result, which cannot be asked
// for again at a larger size: run(message, capacity) gets room for a path and
// its reason (64 KiB, as Swift's engineMessageCapacity). A longer message is
// left empty (zpfm_text.h), for the result's own words; the message is empty
// too when it said none.
struct ZpfMessage {
  int64_t result;
  QString text;
};
constexpr int64_t kZpfMessageCapacity = 65536;
template <typename Run> ZpfMessage zpfWithMessage(Run run) {
  QByteArray message(qsizetype(kZpfMessageCapacity), 0);
  const int64_t result = run(message.data(), kZpfMessageCapacity);
  return {result, QString::fromUtf8(message.constData())};
}
