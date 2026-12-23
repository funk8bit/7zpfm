#ifndef ZPF_ROW_DELEGATE_H
#define ZPF_ROW_DELEGATE_H

#include <QStyledItemDelegate>

/* Presentation only. Selection/current indexes stay owned by the core.
 * Native OS highlighting wins over custom colours, as in normal-mode 7zFM.
 * Independent marks use upstream pink; deleted archive items use red text.
 * In Tree view the Name cell is indented by its row's depth, with the style's
 * own branch indicator (a QTreeView's) on a folder that expands. */
class ZpfRowDelegate : public QStyledItemDelegate {
public:
  explicit ZpfRowDelegate(QObject *parent = nullptr) : QStyledItemDelegate(parent) {}
  // Shared semantic palette initialization for custom list-mode geometry too.
  void initStyleOption(QStyleOptionViewItem *option, const QModelIndex &index) const override;
  void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override;
  QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override;
  // One level's indentation in Tree view, the style's tree indentation.
  static int treeIndentation(const QWidget *widget);
};

#endif
