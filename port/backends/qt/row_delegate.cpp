#include "row_delegate.h"
#include "folder_model.h"

#include <QApplication>
#include <QPainter>
#include <QStyleOptionViewItem>

void ZpfRowDelegate::initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const {
  QStyledItemDelegate::initStyleOption(option, index);
  // Keep mixed-script filenames and property values in a stable LTR paragraph
  // inside an RTL cell. Isolates exist only in this paint option: the model,
  // accessible value, selection, clipboard and filesystem identity stay literal.
  if (option->direction == Qt::RightToLeft && !option->text.isEmpty())
    option->text = QChar(0x2066) + option->text + QChar(0x2069);
  if (index.column() != 0 && parent() && !parent()->property("fullRow").toBool()) {
    option->state &= ~(QStyle::State_Selected | QStyle::State_HasFocus);
    return;
  }
  // Do not clear State_Selected or State_HasFocus to manufacture a mark.
  if (option->state & QStyle::State_Selected)
    return;
  if (index.data(ZpfFolderModel::SelMarkedRole).toBool()) {
    option->backgroundBrush = QColor(255, 192, 192);
    // Pink is a fixed upstream semantic colour; ensure readable text in dark themes.
    option->palette.setColor(QPalette::Text, Qt::black);
  }
  if (index.data(ZpfFolderModel::DeletedRole).toBool())
    option->palette.setColor(QPalette::Text, QColor(255, 0, 0));
}

int ZpfRowDelegate::treeIndentation(const QWidget *widget) {
  const QStyle *style = widget ? widget->style() : QApplication::style();
  return style->pixelMetric(QStyle::PM_TreeViewIndentation, nullptr, widget);
}

void ZpfRowDelegate::paint(QPainter *painter, const QStyleOptionViewItem &option,
                           const QModelIndex &index) const {
  const QVariant depth = index.column() == 0 ? index.data(ZpfFolderModel::TreeDepthRole) : QVariant();
  if (!depth.isValid()) {
    QStyledItemDelegate::paint(painter, option, index);
    return;
  }
  QStyleOptionViewItem cell = option;
  initStyleOption(&cell, index);
  const QWidget *widget = option.widget;
  const QStyle *style = widget ? widget->style() : QApplication::style();
  const int indent = treeIndentation(widget);
  const int level = depth.toInt();
  const int flags = index.data(ZpfFolderModel::TreeFlagsRole).toInt();
  // The row's background over the whole cell, the indicator in the last of
  // its depth's indentations, then the icon and name after them, as a
  // QTreeView draws its branches; mirrored right to left.
  style->drawPrimitive(QStyle::PE_PanelItemViewItem, &cell, painter, widget);
  const QRect whole = cell.rect;
  if (flags & int(ZPF_TREE_EXPANDABLE)) {
    QStyleOption branch;
    branch.initFrom(widget);
    branch.direction = cell.direction;
    branch.palette = cell.palette;
    branch.rect = QStyle::visualRect(
        cell.direction, whole, QRect(whole.left() + level * indent, whole.top(), indent, whole.height()));
    branch.state = QStyle::State_Children | (cell.state & (QStyle::State_Enabled | QStyle::State_Selected)) |
                   ((flags & int(ZPF_TREE_EXPANDED)) ? QStyle::State_Open : QStyle::State_None);
    style->drawPrimitive(QStyle::PE_IndicatorBranch, &branch, painter, widget);
  }
  cell.rect = QStyle::visualRect(cell.direction, whole, whole.adjusted((level + 1) * indent, 0, 0, 0));
  style->drawControl(QStyle::CE_ItemViewItem, &cell, painter, widget);
}

QSize ZpfRowDelegate::sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const {
  QSize size = QStyledItemDelegate::sizeHint(option, index);
  const QVariant depth = index.column() == 0 ? index.data(ZpfFolderModel::TreeDepthRole) : QVariant();
  if (depth.isValid())
    size.rwidth() += (depth.toInt() + 1) * treeIndentation(option.widget);
  return size;
}
