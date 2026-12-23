// How an operation ends in its progress window, as upstream's ends
// (ProgressDialog2.cpp): one that stopped at a failure closes with it, an
// error event naming nothing (ZPFM_UPDATE_ERROR, zpfm.h), and the window says
// the failure once more as its last row (zpf_operation_event_text), where
// upstream's ends with a message box giving it. Nothing closes after a
// cancel, nor after an operation that went on past the failures it listed:
// its result is the first of them (went_on), where upstream's is success. A
// copy or move between folders on disk never closes: upstream ends one that
// failed as a cancel (FSFolderCopy.cpp).
#pragma once
#include "../../abi/extract/zpfm_extract_run.h"
#include "../../abi/zpfm.h"
#include <cstdint>

namespace zpf {
// The operation this thread runs: how deep its entries are, and the result
// it went on past (went_on), if any.
struct OperationEndState {
  int depth = 0;
  int64_t wentOn = ZPFM_OK;
};
inline thread_local OperationEndState operationEnd;
// The result of an operation that went on past the failures it listed: the
// first of them, which its rows say already.
inline int64_t went_on(int64_t first) noexcept {
  operationEnd.wentOn = first;
  return first;
}
// From here a failure is one the operation stops at: a step that went on past
// its failures has become a stop, or a batch is at its next archive.
inline void forget_went_on() noexcept {
  operationEnd.wentOn = ZPFM_OK;
}
// The scope of an entry that runs an operation with update callbacks: the
// outermost closes with the result it is given when the operation stopped at
// a failure. Entries an entry calls inside it leave that to it.
class OperationEnd {
public:
  explicit OperationEnd(const ZpfmUpdateCallbacks *callbacks) noexcept : callbacks_(callbacks) {
    if (operationEnd.depth++ == 0)
      operationEnd.wentOn = ZPFM_OK;
  }
  ~OperationEnd() { --operationEnd.depth; }
  OperationEnd(const OperationEnd &) = delete;
  OperationEnd &operator=(const OperationEnd &) = delete;
  int64_t operator()(int64_t result) const noexcept {
    // Callbacks whose sizes are not the ones zpfm.h requires, which every
    // entry refuses, are never called: the refusal closes nothing.
    if (operationEnd.depth == 1 && result < 0 && result != ZPFM_ERR_ABORTED &&
        result != operationEnd.wentOn && callbacks_ && callbacks_->struct_size == sizeof(*callbacks_) &&
        callbacks_->read.struct_size == sizeof(callbacks_->read) && callbacks_->event)
      callbacks_->event(callbacks_->read.user, ZPFM_UPDATE_ERROR, "", result);
    return result;
  }

private:
  const ZpfmUpdateCallbacks *callbacks_;
};
// A refusal an entry makes before the operation it hands over to: closed as
// that operation closes.
inline int64_t close_operation(const ZpfmUpdateCallbacks *callbacks, int64_t result) noexcept {
  return OperationEnd(callbacks)(result);
}
// Whether an entry's result is a failure it went on past (went_on), not a stop.
// A cancel, a full disk and running out of memory end every operation, even
// where a destination they were met at was listed and gone past.
inline bool went_past(int64_t result) noexcept {
  return result < 0 && result != ZPFM_ERR_ABORTED && result != ZPFM_ERR_NO_SPACE &&
         result != ZPF_EXTRACT_ERR_NO_SPACE && result != ZPFM_ERR_NO_MEM && result == operationEnd.wentOn;
}
} // namespace zpf
