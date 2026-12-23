/* Geometry-only projection of the materialised model order. The same
 * core-owned focus, OS selection and marks serve every layout. No proxy sort or
 * second selection model, and no navigation/selection state is stored here. */
#include "folder_view.h"
#include "engine_error.h"
#include "folder_model.h"
#include "localisation.h"
#include "operations.h"
#include "plain_message.h"
#include "row_delegate.h"
#include <QAction>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPainter>
#include <QScrollBar>
#include <QStyleOptionViewItem>
#include <QWheelEvent>

void ZpfFolderView::setListMode(ListMode mode) {
  if (mode < LargeIcons || mode > Tree || mode == mode_)
    return;
  nameTimer_.stop();
  endNameEdit(false);
  // Into Tree view or out of it the folder is listed again (the model's); a
  // folder that cannot be listed so keeps the mode, and says why.
  if (model_ && (mode == Tree) != (mode_ == Tree)) {
    QString error;
    if (!model_->setTreeView(mode == Tree, &error)) {
      if (!error.isEmpty() && model_->navigationResult() != ZPFM_ERR_ABORTED)
        zpfWarning(this, QStringLiteral("7zpfm"), error);
      for (int i = 0; i < mode_actions_.size(); ++i)
        mode_actions_[i]->setChecked(i == mode_);
      return;
    }
  }
  mode_ = mode;
  if (detailsLayout()) {
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  }
  for (int i = 0; i < mode_actions_.size(); ++i)
    mode_actions_[i]->setChecked(i == mode);
  horizontalHeader()->setVisible(detailsLayout());
  verticalHeader()->setVisible(detailsLayout());
  horizontalScrollBar()->setValue(0);
  verticalScrollBar()->setValue(0);
  updateGeometries();
  syncSelFromCore();
  if (model_)
    scrollTo(model_->index(model_->focusRow(), 0));
  viewport()->update();
}

QSize ZpfFolderView::modeCellSize() const {
  // Logical units, expanded for the platform font rather than Wine pixel styling.
  if (mode_ == LargeIcons)
    return QSize(qMax(75, fontMetrics().averageCharWidth() * 10), qMax(75, 40 + fontMetrics().height() * 2));
  return QSize(mode_label_width_, qMax(17, fontMetrics().height() + 2));
}

int ZpfFolderView::modeStride() const {
  const QSize cell = modeCellSize();
  return mode_ == List ? qMax(1, viewport()->height() / cell.height())
                       : qMax(1, viewport()->width() / cell.width());
}

QRect ZpfFolderView::visualRect(const QModelIndex &index) const {
  if (detailsLayout())
    return QTableView::visualRect(index);
  if (!index.isValid() || index.column() != 0)
    return QRect();
  const int stride = modeStride(), row = index.row();
  const QSize cell = modeCellSize();
  const int x = mode_ == List ? row / stride : row % stride;
  const int y = mode_ == List ? row % stride : row / stride;
  const QRect logical(x * cell.width() - horizontalScrollBar()->value(),
                      y * cell.height() - verticalScrollBar()->value(), cell.width(), cell.height());
  return QStyle::visualRect(layoutDirection(), viewport()->rect(), logical);
}

QModelIndex ZpfFolderView::indexAt(const QPoint &point) const {
  if (detailsLayout())
    return QTableView::indexAt(point);
  if (!model_ || !viewport()->rect().contains(point))
    return QModelIndex();
  const QSize cell = modeCellSize();
  const QPoint logical = QStyle::visualPos(layoutDirection(), viewport()->rect(), point);
  int x = (logical.x() + horizontalScrollBar()->value()) / cell.width();
  int y = (point.y() + verticalScrollBar()->value()) / cell.height();
  const int stride = modeStride();
  if ((mode_ == List ? y : x) >= stride)
    return QModelIndex();
  int row = mode_ == List ? x * stride + y : y * stride + x;
  return row < model_->rowCount() ? model_->index(row, 0) : QModelIndex();
}

void ZpfFolderView::updateGeometries() {
  if (updating_geometry_)
    return;
  if (detailsLayout()) {
    QTableView::updateGeometries();
    return;
  }
  updating_geometry_ = true;
  // The widest item, each name on its one line as the style sizes the item
  // paint draws (its icon, the style's margins, the name), not a name and a
  // fixed margin, which Breeze's item outgrows: measured again only when the
  // rows or their names have changed (setFolderModel) or the font has, so a
  // pass reads no name. Large Icons' cells are fixed: it measures none.
  // ponytail: a style or direction changed alone keeps the widths until the
  // rows change; key the measure on both if a live style change shows it.
  if (mode_ != LargeIcons && (!mode_labels_measured_ || mode_label_font_ != font())) {
    mode_label_width_ = 128;
    if (model_ && model_->rowCount() > 0) {
      // Paint's option, the first row's, with each row's name in turn: the
      // rest is every row's (the icon's size, the font), so a name is the
      // only data read per row.
      const auto *delegate = static_cast<const ZpfRowDelegate *>(itemDelegate());
      QStyleOptionViewItem option = modeStyleOption(model_->index(0, 0));
      option.features |= QStyleOptionViewItem::HasDisplay;
      for (int row = 0; row < model_->rowCount(); ++row) {
        // The delegate's text, isolated right to left as its initStyleOption does.
        option.text = delegate->displayText(model_->index(row, 0).data(), option.locale);
        if (option.direction == Qt::RightToLeft && !option.text.isEmpty())
          option.text = QChar(0x2066) + option.text + QChar(0x2069);
        mode_label_width_ =
            qMax(mode_label_width_,
                 style()->sizeFromContents(QStyle::CT_ItemViewItem, &option, QSize(), this).width());
      }
    }
    mode_labels_measured_ = true;
    mode_label_font_ = font();
  }
  setViewportMargins(0, 0, 0, 0);
  // QTableView::updateGeometries, skipped here, hides its corner button while a
  // header is hidden; left shown, it stays at Details' corner over the first
  // rows. Qt has no accessor for it: it is found by its class (a renamed class
  // fails qt_list_modes' viewportUncovered).
  for (QWidget *child : findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
    if (child->inherits("QTableCornerButton"))
      child->hide();
  const QSize cell = modeCellSize();
  const int count = model_ ? model_->rowCount() : 0;
  // Reserve the scrolling axis before deriving the wrapping stride. This avoids
  // an oscillation when adding a scrollbar would itself change the item count.
  if (mode_ == List) {
    verticalScrollBar()->setRange(0, 0);
    int stride = qMax(1, maximumViewportSize().height() / cell.height());
    bool overflow = ((count + stride - 1) / stride) * cell.width() > maximumViewportSize().width();
    setHorizontalScrollBarPolicy(overflow ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    stride = modeStride();
    horizontalScrollBar()->setPageStep(viewport()->width());
    horizontalScrollBar()->setSingleStep(cell.width());
    horizontalScrollBar()->setRange(
        0, qMax(0, ((count + stride - 1) / stride) * cell.width() - viewport()->width()));
  } else {
    horizontalScrollBar()->setRange(0, 0);
    int stride = qMax(1, maximumViewportSize().width() / cell.width());
    bool overflow = ((count + stride - 1) / stride) * cell.height() > maximumViewportSize().height();
    setVerticalScrollBarPolicy(overflow ? Qt::ScrollBarAlwaysOn : Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    stride = modeStride();
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setSingleStep(cell.height());
    verticalScrollBar()->setRange(
        0, qMax(0, ((count + stride - 1) / stride) * cell.height() - viewport()->height()));
  }
  updating_geometry_ = false;
  viewport()->update();
}

void ZpfFolderView::scrollTo(const QModelIndex &index, ScrollHint hint) {
  if (detailsLayout()) {
    QTableView::scrollTo(index, hint);
    return;
  }
  if (!index.isValid())
    return;
  // Scrollbar values count from the leading edge, even in a mirrored list.
  const QRect r = QStyle::visualRect(layoutDirection(), viewport()->rect(), visualRect(index));
  QScrollBar *bar = mode_ == List ? horizontalScrollBar() : verticalScrollBar();
  const int start = mode_ == List ? r.left() : r.top();
  const int size = mode_ == List ? viewport()->width() : viewport()->height();
  // Of a cell wider than the view (one long name widens List's column) its
  // leading part, with the icon and the name's start, is what is kept shown.
  const int end = qMin(mode_ == List ? r.right() : r.bottom(), start + size - 1);
  if (hint == PositionAtTop || start < 0)
    bar->setValue(bar->value() + start);
  else if (end >= size)
    bar->setValue(bar->value() + end - size + 1);
}

void ZpfFolderView::wheelEvent(QWheelEvent *event) {
  if (mode_ != List) {
    QTableView::wheelEvent(event);
    return;
  }
  const QPoint pixels = event->pixelDelta();
  const QPoint angle = event->angleDelta();
  const int delta = !pixels.isNull()
                        ? (pixels.x() ? pixels.x() : pixels.y())
                        : (angle.x() ? angle.x() : angle.y()) * horizontalScrollBar()->singleStep() / 120;
  horizontalScrollBar()->setValue(horizontalScrollBar()->value() - delta);
  event->accept();
}

void ZpfFolderView::scrollContentsBy(int dx, int dy) {
  if (detailsLayout()) {
    QTableView::scrollContentsBy(dx, dy); // the name edited moves with it
    return;
  }
  if (nameEdit_)
    nameEdit_->move(nameEdit_->pos() + QPoint(dx, dy));
  viewport()->update();
}

namespace {
class NameEdit : public QLineEdit {
public:
  NameEdit(ZpfFolderView *view, const QString &name) : QLineEdit(name, view->viewport()), view(view) {}

protected:
  // Every key but the menus' is the field's, before the window's shortcuts.
  bool event(QEvent *event) override {
    if (event->type() == QEvent::ShortcutOverride &&
        !(static_cast<QKeyEvent *>(event)->modifiers() & Qt::AltModifier)) {
      event->accept();
      return true;
    }
    if (event->type() == QEvent::KeyPress) {
      const int key = static_cast<QKeyEvent *>(event)->key();
      if (key == Qt::Key_Tab || key == Qt::Key_Backtab) {
        event->accept();
        end(true);
        return true;
      }
    }
    return QLineEdit::event(event);
  }
  void keyPressEvent(QKeyEvent *event) override {
    if (event->key() == Qt::Key_Escape)
      end(false);
    else if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
      end(true);
    else
      QLineEdit::keyPressEvent(event);
    event->accept(); // never the list's below it
  }
  void focusOutEvent(QFocusEvent *event) override {
    QLineEdit::focusOutEvent(event);
    if (event->reason() != Qt::PopupFocusReason) // its own menu
      view->endNameEdit(true);
  }

private:
  void end(bool rename) {
    ZpfFolderView *list = view;
    list->endNameEdit(rename);
    list->setFocus(Qt::OtherFocusReason);
  }
  ZpfFolderView *const view;
};
} // namespace

// Where the name of index is shown, in the viewport, as its delegate draws it.
QRect ZpfFolderView::nameRect(const QModelIndex &index) const {
  QStyleOptionViewItem option;
  if (detailsLayout()) {
    initViewItemOption(&option);
    static_cast<ZpfRowDelegate *>(itemDelegate())->initStyleOption(&option, index);
    option.rect = visualRect(index);
    const QVariant depth = index.data(ZpfFolderModel::TreeDepthRole);
    if (depth.isValid())
      option.rect = QStyle::visualRect(
          option.direction, option.rect,
          option.rect.adjusted((depth.toInt() + 1) * ZpfRowDelegate::treeIndentation(this), 0, 0, 0));
  } else {
    option = modeStyleOption(index);
  }
  return style()->subElementRect(QStyle::SE_ItemViewItemText, &option, this);
}

void ZpfFolderView::editName(const QString &name, const std::function<void(const QString &)> &done) {
  endNameEdit(false);
  if (!model_)
    return;
  // Rename's item: the focused one, or with none the one operated (the gate's
  // rule).
  QModelIndex index;
  for (int row = 0; row < model_->rowCount(); ++row) {
    const QModelIndex at = model_->index(row, 0);
    if (at.data(ZpfFolderModel::SelFocusRole).toBool()) {
      index = at;
      break;
    }
    if (!index.isValid() && (at.data(ZpfFolderModel::SelOsRole).toBool() ||
                             at.data(ZpfFolderModel::SelMarkedRole).toBool()))
      index = at;
  }
  if (!index.isValid())
    return;
  scrollTo(index);
  nameEdit_ = new NameEdit(this, name);
  nameEdit_->setObjectName("ZpfNameEdit");
  nameEdit_->setAccessibleName(zpfTr("Name"));
  const bool large = mode_ == LargeIcons;
  const QRect text = nameRect(index), cell = visualRect(index);
  const int frame = style()->pixelMetric(QStyle::PM_DefaultFrameWidth, nullptr, nameEdit_) + 2;
  const int height = qMax(nameEdit_->fontMetrics().height() + 2 * frame, large ? 0 : cell.height());
  nameEdit_->setTextMargins(0, 0, 0, 0);
  if (large)
    nameEdit_->setAlignment(Qt::AlignHCenter);
  nameEdit_->setGeometry(large ? QRect(cell.left(), text.top() - 1, cell.width(), height)
                               : QRect(text.left() - frame, cell.center().y() - height / 2,
                                       qMax(text.width() + 2 * frame, 90), height));
  nameShown_ = nameEdit_->text(); // a line break is not kept in a field
  nameDone_ = done;
  model_->nameEdited = true;
  nameEdit_->selectAll();
  nameEdit_->show();
  nameEdit_->setFocus(Qt::OtherFocusReason);
}

void ZpfFolderView::endNameEdit(bool rename) {
  QLineEdit *edit = nameEdit_;
  if (!edit)
    return;
  nameEdit_ = nullptr;
  if (model_)
    model_->nameEdited = false;
  const auto done = std::move(nameDone_);
  nameDone_ = nullptr;
  const QString name = edit->text();
  edit->hide();
  edit->deleteLater();
  if (rename && name != nameShown_)
    QTimer::singleShot(0, this, [done, name] { done(name); });
}

QStyleOptionViewItem ZpfFolderView::modeStyleOption(const QModelIndex &index) const {
  QStyleOptionViewItem option;
  initViewItemOption(&option);
  if (index.data(ZpfFolderModel::SelOsRole).toBool())
    option.state |= QStyle::State_Selected;
  if (hasFocus() && index.data(ZpfFolderModel::SelFocusRole).toBool())
    option.state |= QStyle::State_HasFocus;
  static_cast<ZpfRowDelegate *>(itemDelegate())->initStyleOption(&option, index);
  option.icon = qvariant_cast<QIcon>(index.data(Qt::DecorationRole));
  option.features |= QStyleOptionViewItem::HasDecoration;
  option.rect = visualRect(index);
  option.decorationSize = mode_ == LargeIcons ? QSize(32, 32) : QSize(16, 16);
  option.decorationPosition = mode_ == LargeIcons ? QStyleOptionViewItem::Top : QStyleOptionViewItem::Left;
  option.displayAlignment = mode_ == LargeIcons ? Qt::AlignHCenter : Qt::AlignLeft | Qt::AlignVCenter;
  option.decorationAlignment = Qt::AlignCenter;
  if (mode_ == LargeIcons) {
    option.features |= QStyleOptionViewItem::WrapText;
    option.textElideMode = Qt::ElideNone;
  } else {
    // One line, as the cell: the table's word wrap (Details') would break a
    // name at a space or a hyphen and show its first line cut ("zeta ...").
    option.features &= ~QStyleOptionViewItem::WrapText;
  }
  return option;
}

void ZpfFolderView::paintEvent(QPaintEvent *event) {
  if (detailsLayout()) {
    QTableView::paintEvent(event);
    return;
  }
  QPainter painter(viewport());
  painter.fillRect(viewport()->rect(), palette().base());
  if (!model_)
    return;
  // The rows of the lines the viewport shows (List: its columns), not every
  // row: a line from the scrolled offset to the viewport's far edge.
  const bool list = mode_ == List;
  const qint64 stride = modeStride(), line = list ? modeCellSize().width() : modeCellSize().height();
  const qint64 offset = list ? horizontalScrollBar()->value() : verticalScrollBar()->value();
  const qint64 extent = list ? viewport()->width() : viewport()->height();
  const int first = int(qMin<qint64>(model_->rowCount(), offset / line * stride));
  const int end = int(qMin<qint64>(model_->rowCount(), ((offset + extent) / line + 1) * stride));
  for (int row = first; row < end; ++row) {
    const QModelIndex index = model_->index(row, 0);
    const QRect rect = visualRect(index);
    if (!rect.intersects(viewport()->rect()))
      continue;
    const QStyleOptionViewItem option = modeStyleOption(index);
    style()->drawControl(QStyle::CE_ItemViewItem, &option, &painter, this);
  }
}
// Tree view's question about hidden selected items (operations.h), as
// Swift's PaneModes.swift asks it.
bool zpfAskHiddenItems(QWidget *parent, const QString &title, ZpfFolderModel *model, const char *symbol,
                       bool *shownOnly, int64_t hidden) {
  *shownOnly = false;
  // An answer that cannot be read is no answer that none are hidden: none
  // acted on, said.
  int64_t asked = ZPFM_OK;
  if (hidden < 0)
    hidden = model ? model->treeQuestion(symbol, &asked) : 0;
  if (asked != ZPFM_OK) {
    zpfWarning(parent, title, zpfEngineError(asked));
    return false;
  }
  if (hidden <= 0)
    return true;
  QMessageBox ask(QMessageBox::Question, zpfWindowTitle(title), zpfCoreText(zpf_tree_question_text, hidden),
                  QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, parent);
  ask.setObjectName("ZpfHiddenItemsQuestion");
  ask.setTextFormat(Qt::PlainText);
  zpfBoxText(ask);
  // Nothing is removed on Enter alone.
  ask.setDefaultButton(QMessageBox::Cancel);
  const int answer = ask.exec();
  if (answer == QMessageBox::Yes)
    return true;
  *shownOnly = answer == QMessageBox::No;
  if (!*shownOnly || !model)
    return *shownOnly;
  // The rows shown that cannot be read act on none, said.
  int64_t read = ZPFM_OK;
  const bool shown = !model->selItems(ZPF_SEL_OPERATED_SHOWN, &read).isEmpty();
  if (read != ZPFM_OK)
    zpfWarning(parent, title, zpfEngineError(read));
  return shown;
}
