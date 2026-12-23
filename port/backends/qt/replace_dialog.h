#pragma once
#include <QDialog>
#include "../../abi/replace/zpfm_replace.h"
class QLabel;
class QPushButton;
// One clash, as the engine describes it: paths, sizes (-1 unknown) and
// modification times in seconds since the epoch.
struct ZpfReplaceQuestion {
  const char *existing, *incoming;
  int64_t existingSize, incomingSize, existingTime, incomingTime;
  bool timesKnown;
};
// Owns one operation's policy, reusable for successive conflicts. Call begin;
// show/exec only when it returns ZPF_R_ASK. Never performs filesystem actions.
class ZpfReplaceDialog : public QDialog {
public:
  explicit ZpfReplaceDialog(bool extraButtons = true, bool defaultNo = false, QWidget *parent = nullptr);
  ~ZpfReplaceDialog() override;
  int begin(const zpf_replace_file &existing, const zpf_replace_file &incoming);
  int64_t decision() const;
  // Asks from an operation's worker thread, on this dialog's thread, unless a
  // remembered answer applies; times are shown in local time, or in UTC with
  // View > Time > UTC, as upstream's dialog and the panel show them. Returns
  // ZPF_R_REPLACE, ZPF_R_SKIP, ZPF_R_RENAME or ZPF_R_ABORT, or begin's
  // negative failure (-2, out of memory) for a question that could not be
  // asked, which zpf_replace_answer gives the operation as its result. Never
  // call it on the dialog's own thread.
  int64_t askFromWorker(const ZpfReplaceQuestion &question);
  void reject() override;

private:
  void choose(int action);
  zpf_replace *model = nullptr;
  QLabel *files[2];
  QPushButton *buttons[ZPF_R_ACTION_COUNT];
};
