// Thin mapping of ListViewDialog: two blank headers, row selection, OK/Cancel.
#include "engine_error.h"
#include "hover_select.h"
#include "literal_combo.h"
#include "plain_message.h"
#include "properties_dialog.h"
#include "../../abi/text/zpfm_text.h"
#include <QApplication>
#include <QClipboard>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QHeaderView>
#include <QKeyEvent>
#include <QTableWidget>
#include <QTextEdit>
#include <QVBoxLayout>
#include <algorithm>
#include <new>
// A value as upstream's ListViewDialog shows it (zpf_property_display_text);
// one the core cannot make shows as it is, but for want of memory.
QString zpfPropertyDisplay(const QString &value, int64_t *result) {
  const QByteArray utf8 = value.toUtf8();
  int64_t made = ZPFM_OK;
  const QByteArray shown = zpfSizedBytes(
      [&](char *out, int64_t capacity) { return zpf_property_display_text(utf8.constData(), out, capacity); },
      &made);
  if (made == ZPFM_ERR_NO_MEM) {
    if (!result)
      throw std::bad_alloc();
    *result = made;
  }
  return made == ZPFM_OK ? QString::fromUtf8(shown) : value;
}
ZpfPropertiesDialog::ZpfPropertiesDialog(const ZpfPropertyRows &rows, QWidget *parent, bool singleClick,
                                         const QStringList *shown)
    : QDialog(parent), rows_(rows), table_(new QTableWidget(rows.size(), 2, this)) {
  zpfSetWindowTitle(this, QDialog::tr("Properties"));
  setObjectName("propertiesDialog");
  resize(740, 520);
  auto *layout = new QVBoxLayout(this);
  table_->setObjectName("propertiesList");
  table_->setHorizontalHeaderLabels({QString(), QString()});
  table_->horizontalHeader()->setSectionsClickable(false);
  table_->verticalHeader()->hide();
  table_->setShowGrid(false);
  table_->setSelectionBehavior(QAbstractItemView::SelectRows);
  table_->setSelectionMode(QAbstractItemView::ExtendedSelection);
  table_->setEditTriggers(QAbstractItemView::NoEditTriggers);
  table_->setWordWrap(false);
  for (int i = 0; i < rows.size(); ++i) {
    table_->setItem(i, 0, new QTableWidgetItem(rows[i].first));
    table_->setItem(i, 1, new QTableWidgetItem(shown ? shown->value(i) : zpfPropertyDisplay(rows[i].second)));
  }
  // Values are data: an LTR paragraph right to left, as the panels' cells.
  table_->setItemDelegateForColumn(1, new ZpfLiteralDelegate(table_));
  table_->resizeColumnsToContents();
  table_->resizeRowsToContents();
  table_->installEventFilter(this);
  connect(table_, &QTableWidget::cellDoubleClicked, this, [this] { showValue(); });
  // With the Single-click option one click activates, as upstream's
  // LVS_EX_ONECLICKACTIVATE: a plain click (or one with Alt, upstream's
  // OnEnter) shows the value, as a panel opens its item.
  if (singleClick) {
    ZpfHoverSelect::rows(table_);
    connect(table_, &QTableWidget::cellClicked, this, [this] {
      const auto modifiers = QGuiApplication::keyboardModifiers();
      if (modifiers == Qt::NoModifier || modifiers == Qt::AltModifier)
        showValue();
    });
  }
  layout->addWidget(table_, 1);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
  connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
  connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
  layout->addWidget(buttons);
  // The upstream default is SelectFirst=false; focus must not implicitly select.
  table_->setCurrentIndex(QModelIndex());
  table_->clearSelection();
  table_->setFocus();
}
QString ZpfPropertiesDialog::copyText(int64_t *result) const {
  auto indexes = table_->selectionModel()->selectedRows();
  std::sort(indexes.begin(), indexes.end(),
            [](const QModelIndex &a, const QModelIndex &b) { return a.row() < b.row(); });
  QStringList rows;
  for (const auto &index : indexes)
    rows << rows_[index.row()].first << rows_[index.row()].second;
  return zpfRowsText(ZPF_ROWS_COPY, rows, result);
}
bool ZpfPropertiesDialog::eventFilter(QObject *object, QEvent *event) {
  if (object == table_ && event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->matches(QKeySequence::Copy) ||
        (key->key() == Qt::Key_Insert && key->modifiers() == Qt::ControlModifier)) {
      // Text that cannot be made (out of memory) is said, not left uncopied in silence.
      int64_t result = ZPFM_OK;
      const QString text = copyText(&result);
      if (result != ZPFM_OK)
        zpfWarning(this, QDialog::tr("Properties"), zpfEngineError(result));
      else
        QApplication::clipboard()->setText(text);
      return true;
    }
    if (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) {
      showValue();
      return true;
    }
    if (key->key() == Qt::Key_Delete)
      return true;
  }
  return QDialog::eventFilter(object, event);
}
void ZpfPropertiesDialog::showValue() {
  const auto selected = table_->selectionModel()->selectedRows();
  if (selected.size() != 1)
    return;
  const auto &r = rows_[selected[0].row()];
  QDialog detail(this);
  zpfSetWindowTitle(&detail, r.first);
  detail.setObjectName("propertyValueDialog");
  detail.resize(640, 400);
  auto *layout = new QVBoxLayout(&detail);
  // As upstream's EditDialog: the whole value, read-only, unwrapped with
  // scroll bars, and only a Close button.
  auto *text = new QTextEdit(&detail);
  text->setObjectName("propertyValue");
  text->setAcceptRichText(false);
  text->setReadOnly(true);
  text->setLineWrapMode(QTextEdit::NoWrap);
  text->setPlainText(r.second);
  layout->addWidget(text);
  auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &detail);
  layout->addWidget(buttons);
  connect(buttons, &QDialogButtonBox::rejected, &detail, &QDialog::reject);
  detail.exec();
}
