#pragma once
#include <QDialog>
#include <functional>
#include <QMap>
#include <QSet>
#include <QVariant>
#include "desktop_integration.h"
#include "engine_link.h"
#include "../../abi/options/zpfm_options.h"
#include <vector>
class QTabWidget;
class QDialogButtonBox;
class QLabel;
class QVBoxLayout;
class ZpfOptionsDialog : public QDialog {
public:
  explicit ZpfOptionsDialog(const ZpfEngineLink *, QWidget *parent = nullptr);
  // Successful fields commit individually, as upstream pages do. On a failure,
  // stay open, report the key, and retain the remaining draft for retry.
  bool apply();
  std::function<void()> applied;

private:
  QVariant read(const char *key, int64_t type, int64_t noPath = 0);
  void fail(int64_t failure, const char *key, int64_t result);
  void draft(const QString &key, int64_t type, const QVariant &value);
  // A page's change that is not a value (an association, the shell menu)
  // enables Apply.
  void dirty();
  // The constructor's pages, in their tabs' order.
  // Each with its controls (zpf_options_layout_row).
  void buildSystemPage(QVBoxLayout *system);
  void buildMenuPage(QVBoxLayout *menu, const std::vector<ZpfOptionsRow> &rows);
  void buildFoldersPage(QVBoxLayout *folders, const std::vector<ZpfOptionsRow> &rows);
  void buildEditorPage(QVBoxLayout *editor, const std::vector<ZpfOptionsRow> &rows);
  void buildSettingsPage(QVBoxLayout *settings, const std::vector<ZpfOptionsRow> &rows);
  void buildLanguagePage(QVBoxLayout *langPage, const std::vector<ZpfOptionsRow> &rows, QTabWidget *tabs);
  const ZpfEngineLink *link_;
  // What Apply does after saving the values, in order: each returns its
  // failure's words, empty when it went well (status_ says what it did).
  std::vector<std::function<QString()>> appliers_;
  QString status_;
  // The System page's rows, and as the page opened (was) and as Apply would
  // leave them (cell), with their types' groups.
  std::vector<ZpfDesktop::Row> associationRows_;
  std::vector<ZpfAssociationRow> associations_;
  // Whether a control of the 7-Zip page the service menus follow changed.
  bool menuChanged_ = false;
  QMap<QString, QPair<int64_t, QVariant>> pending_;
  QDialogButtonBox *buttons_;
  QLabel *error_;
  bool readError_ = false;
};
