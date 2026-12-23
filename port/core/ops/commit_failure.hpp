// Why a temporary archive could not be made or put in place
// (WorkDir_zpfm.cpp), kept for the operation's thread to report as upstream's
// update reports it (UI/Common/Update.cpp): its words, the system's reason
// (errno) and the paths. An archive that changed under the operation is
// recorded as such.
#pragma once
#include <filesystem>
#include <functional>
#include <string>

namespace zpf {
struct CommitFailure {
  const char *message = nullptr; // upstream's words; null with only a reason
  int error = 0;                 // errno
  std::string path, other;       // the paths upstream names
  bool changed = false;          // the archive changed under the operation
  bool recorded() const { return message || error || changed; }
  void clear() { *this = CommitFailure{}; }
};
inline CommitFailure &commit_failure() {
  thread_local CommitFailure failure;
  return failure;
}
// The temporary archive the operation is writing, once it exists: a write
// that fails for want of space or size names it.
inline std::string &commit_temporary() {
  thread_local std::string temporary;
  return temporary;
}
// Whether a folder, resolved through links, lies inside one of an Add's
// inputs (archive_run_zpfm.cpp), set while its temporary archive is made: a
// working folder there would hold the temporary where the scan reads it with
// the inputs and the inputs' check finds their folder changed. It is not
// used; the temporary is made beside the archive (WorkDir_zpfm.cpp), where
// neither meets it, as 7zG's update makes its temporary after its scan.
using CommitInputs = std::function<bool(const std::filesystem::path &)>;
inline const CommitInputs *&commit_inputs() {
  thread_local const CommitInputs *inputs = nullptr;
  return inputs;
}
// An archive edit's update (operation_mutation_zpfm.cpp) reads the archive as the
// edit has it (from) and puts its result in the edit's stage (to), never over
// the file it read: the temporary archive is made for to (beside it, in the
// stage, unless a work folder is set) and moved there.
struct CommitRedirect {
  std::string from, to;
};
inline const CommitRedirect *&commit_redirect() {
  thread_local const CommitRedirect *redirect = nullptr;
  return redirect;
}
} // namespace zpf
