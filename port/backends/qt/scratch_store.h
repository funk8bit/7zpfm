#pragma once
#include "../../abi/scratch/zpfm_scratch.h"
#include "../../abi/options/zpfm_options.h"
#include <QByteArray>
#include <QDialog>
#include <QList>
#include <QPoint>
#include <QString>
#include <functional>
#include <vector>
class QComboBox;
class QLineEdit;
class QPushButton;
class QTableWidget;
class QWidget;
// The managed scratch store (zpfm_scratch.h): the cache location is its base.
QString zpfScratchBase();
inline constexpr const char *zpfScratchLeaf = "scratch-v1";
QString zpfScratchRoot();
// A private item folder of the store, in this process's session: exports,
// mail attachments or recovery copies (ZPF_SCRATCH_*). Like QTemporaryDir,
// it is removed with everything in it when this object goes, unless
// setAutoRemove(false) keeps it for Delete Temporary Files. An invalid one
// says why in errorString(), with the failure's result in result(); out of
// memory opening the session or making the item ends 7zpfm at the fatal
// exit (core/os/fatal_exit.hpp) instead. remove()'s out of memory is a
// failure as any other.
class ZpfScratchItem {
public:
  explicit ZpfScratchItem(int64_t category);
  ~ZpfScratchItem();
  ZpfScratchItem(const ZpfScratchItem &) = delete;
  ZpfScratchItem &operator=(const ZpfScratchItem &) = delete;
  bool isValid() const { return !path_.isEmpty(); }
  QString errorString() const { return error_; }
  int64_t result() const { return result_; }
  QString path() const { return path_; }
  QString filePath(const QString &name) const { return path_ + '/' + name; }
  void setAutoRemove(bool on) { autoRemove_ = on; }
  // Removes it now; false with errorString() and result() when it could not be.
  bool remove();

private:
  QString path_, error_;
  int64_t result_ = ZPFM_OK;      // the last failure's
  ZpfScratch *session_ = nullptr; // the session that made it
  bool autoRemove_ = true;
};
// Delete Temporary Files' list, as upstream's BrowseDialog2, over the store
// (zpf_scratch_list): keys on the list as upstream's: Enter opens one row
// (".." goes up, a folder is entered, with Shift alone opened outside, a
// file opened outside, a link refused), Alt+Enter shows Properties,
// Backspace goes up, Delete deletes, Ctrl+R reads the list again, Ctrl+F3,
// F5 and F6 sort by name, time and size. openOutside hands a path to the
// desktop's program; panel opens it in the panel (Open Outside : 7-Zip,
// DIVERGENCES.md).
using ZpfOpenOutside = std::function<void(QWidget *, const QString &)>;
using ZpfShowInPanel = std::function<void(const QString &)>;
class ZpfTempDirDialog final : public QDialog {
public:
  // The list settings (Full row select, Show grid lines, Single-click, Show
  // "..", the time in UTC) as the panels read them.
  ZpfTempDirDialog(const QString &root, const ZpfPanelOptions &options, ZpfOpenOutside openOutside,
                   ZpfShowInPanel panel, QWidget *parent);
  ~ZpfTempDirDialog() override;
  // Lists relative (the core's bytes), selecting the rows named and
  // focusing focus; false, with the reason said, when it cannot be listed:
  // the rows stay.
  bool reload(const QByteArray &relative, const QList<QByteArray> &select = {}, const QByteArray &focus = {});
  bool listed() const { return list_ != nullptr; }
  QTableWidget *table() const { return table_; }
  QString rowName(int row) const;
  void sort(int64_t column);
  void refresh();
  void goUp();
  void activate(Qt::KeyboardModifiers modifiers);
  void deleteSelected();
  void showProperties();
  void openOutside();
  void openInPanel();

protected:
  bool eventFilter(QObject *watched, QEvent *event) override;

private:
  QString text(int64_t what) const;
  QString failed(int64_t result) const;
  QByteArray relative() const;
  QByteArray rowKey(int row) const;
  std::vector<int64_t> operated() const;
  void say(const QString &message);
  void contextMenu(const QPoint &global);
  QString root_;
  ZpfOpenOutside openOutside_;
  ZpfShowInPanel panel_;
  ZpfScratchList *list_ = nullptr;
  int64_t column_ = ZPF_SCRATCH_COL_MODIFIED, flags_ = 0;
  bool descending_ = false, fullRow_ = true, singleClick_ = false;
  int pressedRow_ = -1; // Single-click: the row a press was on
  QPoint pressedAt_;
  QTableWidget *table_;
  QPushButton *delete_, *refresh_, *parent_, *help_, *close_;
  QLineEdit *folder_;
  QComboBox *filter_;
};
// Shows the list of the store over parent.
void zpfCacheDialog(QWidget *parent, const ZpfPanelOptions &options, ZpfOpenOutside openOutside,
                    ZpfShowInPanel panel);
