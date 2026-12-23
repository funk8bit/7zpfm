#pragma once
#include <QDialog>
#include "../../abi/extract/zpfm_extract.h"
struct ZpfEngineLink;
struct ZpfHistory;
class ZpfExtractDialog : public QDialog {
  Q_OBJECT
public:
  // title is the window's, as Extract's plan words it (zpf_command_plan).
  ZpfExtractDialog(const QString &title, const QString &directory, const QString &name,
                   QWidget *parent = nullptr);
  ~ZpfExtractDialog() override;
  // batch: several archives on disk, each extracted in turn, said in the
  // notice.
  void enableExecution(const ZpfEngineLink *settings);
  const zpf_extract *state() const { return model; }

private:
  zpf_extract *model = nullptr;
  // The title's text, for the warnings: windowTitle() gives it back with
  // "[*]" doubled (zpfSetWindowTitle).
  QString title_;
  // The folders extracted to before, when the store is reachable.
  ZpfHistory *history_ = nullptr;
};
