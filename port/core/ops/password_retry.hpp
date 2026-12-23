// The password questions of one archive operation (zpfm_password_retry.h),
// asked the same way by the core's own operations (extraction, Test, hashes,
// copies, updates, nested opens) and by zpf_password_run for the frontends'
// opens. As upstream, a password entered is asked for once, and one that fails
// is reported. Only one the open archive remembered, which the user did not
// enter for this operation, is asked about when it fails: once, and the
// operation runs again from the start with the answer.
#ifndef ZPF_PASSWORD_RETRY_HPP
#define ZPF_PASSWORD_RETRY_HPP
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/zpfm.h"
#include "exception_barrier.hpp"
#include <map>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace zpf {
// The kind of the password question asked on this thread
// (zpf_password_question_kind): READ unless a scope says the archive is being
// changed, or read again inside such a change.
inline int64_t &password_question_kind() {
  static thread_local int64_t kind = ZPF_PASSWORD_QUESTION_READ;
  return kind;
}
struct PasswordQuestionScope {
  int64_t previous;
  explicit PasswordQuestionScope(int64_t kind) : previous(password_question_kind()) {
    password_question_kind() = kind;
  }
  ~PasswordQuestionScope() { password_question_kind() = previous; }
  PasswordQuestionScope(const PasswordQuestionScope &) = delete;
  PasswordQuestionScope &operator=(const PasswordQuestionScope &) = delete;
};
// Whether an open failed the way a wrong password makes one fail: the
// failures the navigation words as "Cannot open encrypted archive"
// (zpf_navigation_failure).
inline bool password_open_failure(int64_t r) {
  switch (r) {
  case ZPFM_ERR_NO_FORMAT:
  case ZPFM_ERR_DATA:
  case ZPFM_ERR_CRC:
  case ZPFM_ERR_WRONG_PASSWORD:
  case ZPFM_ERR_UNEXPECTED_END:
  case ZPFM_ERR_UNSUPPORTED_METHOD:
    return true;
  default:
    return false;
  }
}
// Whether an encrypted item's failure is one a wrong password makes, which is
// asked about when it was remembered: its check failed (CRC, data) or the
// handler says so. Upstream adds "Wrong password?" to any failure of an
// encrypted item; a missing volume or an unsupported method is not asked about.
inline bool password_item_failure(int64_t r) {
  return r == ZPFM_ERR_CRC || r == ZPFM_ERR_DATA || r == ZPFM_ERR_WRONG_PASSWORD;
}
// Whether an operation ended because items failed, as it goes on past them,
// rather than stopping (a cancel, memory, a full disk, a write): only then is
// a remembered password asked about.
inline bool item_failure_result(int64_t r) {
  switch (r) {
  case ZPFM_ERR_UNSUPPORTED_METHOD:
  case ZPFM_ERR_CRC:
  case ZPFM_ERR_DATA:
  case ZPFM_ERR_UNEXPECTED_END:
  case ZPFM_ERR_UNAVAILABLE:
  case ZPFM_ERR_HEADERS:
  case ZPFM_ERR_DATA_AFTER_END:
  case ZPFM_ERR_NO_FORMAT:
  case ZPFM_ERR_WRONG_PASSWORD:
    return true;
  default:
    return false;
  }
}
struct PasswordRetry {
  // The caller's callbacks: read.password asks the user (ZPFM_OK with the
  // answer, ZPF_PASSWORD_DECLINED, or ZPFM_ERR_ABORTED after a cancel).
  const ZpfmUpdateCallbacks *original;
  std::string initial;       // an answer the next question gets without asking
  bool available;            // initial waits for the next question
  bool answered = false;     // initial holds an answer (given or asked)
  bool used = false;         // a password was asked for or given since this attempt began
  bool remembered = false;   // initial is what the open archive kept, not entered for this operation
  bool declinedHere = false; // a question the engine asked was declined
  // Why a question was not answered when the user did not decline it: the
  // operation was cancelled (ZPFM_ERR_ABORTED), or the question itself failed;
  // or why a failure could not wait (out of memory). The attempt ends with it.
  int64_t stopped = ZPFM_OK;
  bool encrypted = false; // an encrypted item failed as a wrong password makes it (password_item_failure)
  int64_t prompts = 0;    // questions asked
  // Asks the caller's question; ZPFM_OK with text, else why not.
  int64_t question(const char **text) {
    *text = nullptr;
    if (!original || !original->read.password)
      return ZPFM_ERR_NOT_SUPPORTED;
    ++prompts;
    const auto r = original->read.password(original->read.user, text);
    if (r == ZPF_PASSWORD_DECLINED)
      return r;
    // A caller with no question of its own (a probe) leaves the attempt to
    // fail as a cancel does, which tells it a password is needed.
    if (r != ZPFM_OK) {
      if (stopped == ZPFM_OK && r != ZPFM_ERR_NOT_SUPPORTED)
        stopped = r;
      return r;
    }
    if (*text)
      return ZPFM_OK;
    // An answer with no text is invalid (zpfm.h), and kept as the reason, as
    // a failed question's is: the engine would read it as a cancel.
    if (stopped == ZPFM_OK)
      stopped = ZPFM_ERR_INVALID_ARG;
    return ZPFM_ERR_INVALID_ARG;
  }
  // Asks once after a remembered password failed; true when the user
  // answered. Throws ZPFM_ERR_INVALID_ARG for a question answered with no text.
  bool ask() {
    if (!used || !remembered || !original || !original->read.password)
      return false;
    remembered = false;
    const char *text = nullptr;
    const auto r = question(&text);
    if (r == ZPFM_ERR_INVALID_ARG)
      throw r;
    if (r != ZPFM_OK)
      return false;
    initial = text;
    available = answered = true;
    used = false;
    return true;
  }
  // An archive that does not open with a remembered password.
  bool retryOpen(int64_t r) { return !declinedHere && !stopped && password_open_failure(r) && ask(); }
  // The result of an open that is not run again: a failure after a password
  // was given is a wrong password; a cancel is a cancel.
  int64_t openResult(int64_t r) const {
    if (stopped)
      return stopped;
    return used && !declinedHere && password_open_failure(r) ? ZPFM_ERR_WRONG_PASSWORD : r;
  }
  // Items that failed with a remembered password, when an encrypted one failed
  // as a wrong password makes it: the user is asked. r is the attempt's
  // result: an attempt that stopped is not run again.
  bool retryItems(bool encryptedFailure, int64_t r) {
    return encryptedFailure && item_failure_result(r) && !declinedHere && !stopped && ask();
  }
  // The result of items that are not run again: an encrypted item that failed
  // after a password was given is a wrong password, for an operation that
  // lists no item (an archive entered inside another, whose extraction asks
  // through this one's question).
  int64_t itemsResult(int64_t r) const {
    return used && encrypted && item_failure_result(r) ? ZPFM_ERR_WRONG_PASSWORD : r;
  }
  // A new attempt of the same work: what the last one saw is forgotten.
  void begin() {
    used = declinedHere = encrypted = false;
    held.clear();
    seen.clear();
  }
  // While holding (a copy out of a view), failures wait once a password is in use
  // until the attempt is settled: an attempt run again is not reported.
  // Nothing an earlier attempt reported is reported again, while a failure
  // an attempt meets twice (two items of one name) is, as upstream lists
  // each. reported counts what was sent, seen what this attempt met.
  bool holding = false;
  using Event = std::tuple<int64_t, std::string, int64_t>;
  std::vector<Event> held{};
  std::map<Event, size_t> reported{}, seen{};
  void forward(int64_t k, const std::string &path, int64_t r) {
    const Event event{k, path, r};
    auto &sent = reported[event];
    if (++seen[event] > sent) {
      sent = seen[event];
      if (original && original->event)
        original->event(original->read.user, k, path.c_str(), r);
    }
  }
  // The last attempt is settled: what waited is said, and nothing waits from
  // now on (what publication or cleanup meets is said as it comes).
  void release() {
    holding = false;
    for (const auto &e : held)
      forward(std::get<0>(e), std::get<1>(e), std::get<2>(e));
    held.clear();
  }
  static int64_t progress(void *p, int64_t a, int64_t b, int64_t c, int64_t d) {
    auto &s = *static_cast<PasswordRetry *>(p);
    auto cb = s.original;
    return cb && cb->read.progress ? cb->read.progress(cb->read.user, a, b, c, d) : 0;
  }
  // The engine's question. No exception leaves it: the engine calls it as C.
  static int64_t password(void *p, const char **out) {
    auto &s = *static_cast<PasswordRetry *>(p);
    s.used = true;
    if (s.available) {
      s.available = false;
      *out = s.initial.c_str();
      return ZPFM_OK;
    }
    const char *text = nullptr;
    const auto r = s.question(&text);
    if (r == ZPF_PASSWORD_DECLINED)
      s.declinedHere = true;
    if (r != ZPFM_OK)
      return r;
    try {
      s.initial = text;
    } catch (...) {
      // The engine reads any refusal as a cancel; the operation reports why.
      const int64_t failed = zpf::abi_exception();
      if (s.stopped == ZPFM_OK)
        s.stopped = failed;
      return failed;
    }
    s.answered = true;
    s.remembered = false;
    *out = s.initial.c_str();
    return ZPFM_OK;
  }
  static int64_t event(void *p, int64_t k, const char *path, int64_t r) {
    auto &s = *static_cast<PasswordRetry *>(p);
    const bool failure = k == ZPFM_UPDATE_ERROR || k == ZPFM_UPDATE_ITEM_ERROR ||
                         k == ZPFM_UPDATE_ENCRYPTED_ERROR || k == ZPFM_UPDATE_MESSAGE;
    if (k == ZPFM_UPDATE_ENCRYPTED_ERROR && password_item_failure(r))
      s.encrypted = true;
    if (s.holding && failure) {
      try {
        if (s.used)
          s.held.emplace_back(k, path ? path : "", r);
        else
          s.forward(k, path ? path : "", r);
      } catch (...) {
        // Out of memory: the failure is reported now rather than held, and
        // the attempt ends with it, its password not asked about.
        const int64_t failed = zpf::abi_exception();
        if (s.stopped == ZPFM_OK)
          s.stopped = failed;
        if (s.original && s.original->event)
          s.original->event(s.original->read.user, k, path, r);
      }
      return 0;
    }
    return s.original && s.original->event ? s.original->event(s.original->read.user, k, path, r) : 0;
  }
  ZpfmUpdateCallbacks callbacks() {
    return {sizeof(ZpfmUpdateCallbacks), {sizeof(ZpfmReadCallbacks), this, progress, password}, event};
  }
};
} // namespace zpf
#endif
