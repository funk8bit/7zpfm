#ifndef ZPF_HOVER_SELECT_H
#define ZPF_HOVER_SELECT_H
#include <QAbstractItemView>
#include <QApplication>
#include <QItemSelectionModel>
#include <QMouseEvent>
#include <QTimer>
#include <functional>

// The Single-click option's selection on hover, upstream's
// LVS_EX_TRACKSELECT: the row the pointer rests on is selected, with Ctrl or
// Shift held as a click with it selects. The keyboard focus stays where it is.
// A row is taken once: one pressed, or left by a key since, is not taken again
// until the pointer has rested on another or left the list.
class ZpfHoverSelect : public QObject {
public:
  // row gives the row at a point of the viewport, -1 for none.
  ZpfHoverSelect(QAbstractItemView *view, std::function<int(const QPoint &)> row,
                 std::function<void(int, Qt::KeyboardModifiers)> select)
      : QObject(view), view_(view), row_(std::move(row)), select_(std::move(select)) {
    view->viewport()->setMouseTracking(true);
    view->viewport()->installEventFilter(this);
    timer_.setSingleShot(true);
    timer_.setInterval(400); // Windows' SPI_GETMOUSEHOVERTIME
    connect(&timer_, &QTimer::timeout, this, [this] {
      if (!view_->isActiveWindow() || QApplication::activePopupWidget() ||
          QApplication::mouseButtons() != Qt::NoButton)
        return;
      const int row = row_(point_), last = at_;
      at_ = row;
      if (row >= 0 && row != last)
        select_(row, QApplication::queryKeyboardModifiers()); // those held now, not at the last event
    });
  }

  // For a dialog's list of whole rows; with column, only that column's cells
  // take a row (Full row select off).
  static void rows(QAbstractItemView *view, int column = -1) {
    new ZpfHoverSelect(
        view,
        [view, column](const QPoint &at) {
          const QModelIndex index = view->indexAt(at);
          return column < 0 || index.column() == column ? index.row() : -1;
        },
        [view](int row, Qt::KeyboardModifiers held) {
          QItemSelectionModel *selection = view->selectionModel();
          const QModelIndex index = view->model()->index(row, 0);
          const auto rows = QItemSelectionModel::Rows;
          if (held & Qt::ShiftModifier)
            selection->select(
                QItemSelection(view->model()->index(qMax(0, selection->currentIndex().row()), 0), index),
                QItemSelectionModel::ClearAndSelect | rows);
          else if (held & Qt::ControlModifier)
            selection->setCurrentIndex(index, QItemSelectionModel::Toggle | rows);
          else if (!selection->isRowSelected(row, QModelIndex()))
            selection->setCurrentIndex(index, QItemSelectionModel::ClearAndSelect | rows);
        });
  }

protected:
  bool eventFilter(QObject *watched, QEvent *event) override {
    if (event->type() == QEvent::MouseMove) {
      const QPoint at = static_cast<QMouseEvent *>(event)->pos();
      if (at != point_) // not one sent again as the list changes under it
        timer_.start();
      point_ = at;
    } else if (event->type() == QEvent::MouseButtonPress) {
      timer_.stop();
      at_ = row_(static_cast<QMouseEvent *>(event)->pos());
    } else if (event->type() == QEvent::Leave) {
      timer_.stop();
      at_ = -1;
    }
    return QObject::eventFilter(watched, event);
  }

private:
  QAbstractItemView *view_;
  std::function<int(const QPoint &)> row_;
  std::function<void(int, Qt::KeyboardModifiers)> select_;
  QTimer timer_;
  QPoint point_{-1, -1};
  int at_ = -1;
};
#endif
