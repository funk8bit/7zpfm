#ifndef ZPF_PROPERTIES_DIALOG_H
#define ZPF_PROPERTIES_DIALOG_H
#include <QDialog>
#include <QPair>
#include <QStringList>
#include <QVector>
#include <cstdint>
class QTableWidget;
using ZpfPropertyRows = QVector<QPair<QString, QString>>;
// A value as the list shows it. The core out of memory for it throws
// std::bad_alloc; with result, it is put there instead (result is left as it
// was otherwise).
QString zpfPropertyDisplay(const QString &value, int64_t *result = nullptr);
class ZpfPropertiesDialog : public QDialog {
public:
  // singleClick: the Single-click option (FM/SingleClick), as the panels have it.
  // shown: each row's value as the list shows it, when the caller made them
  // (zpfPropertyDisplay with its result, to say a failure before the
  // window); made here otherwise.
  explicit ZpfPropertiesDialog(const ZpfPropertyRows &rows, QWidget *parent = nullptr,
                               bool singleClick = false, const QStringList *shown = nullptr);
  // What Copy puts on the clipboard, in the core's words (zpf_rows_copy_text);
  // with result, the core's failure is put there instead of thrown.
  QString copyText(int64_t *result = nullptr) const;
  QTableWidget *table() const { return table_; }

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  void showValue();
  ZpfPropertyRows rows_;
  QTableWidget *table_;
};
#endif
