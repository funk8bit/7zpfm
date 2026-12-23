#include "layout_window.h"
#include "plain_message.h"
#include <QApplication>
#include <QSplitter>
#include <QCloseEvent>
#include <algorithm>
#include <climits>

ZpfLayoutWindow::ZpfLayoutWindow(const ZpfEngineLink *link)
    : placeable(!QGuiApplication::platformName().startsWith(QLatin1String("wayland"))), link_(link) {
  layout_.panels = 1;
  resize(900, 520);
  // The default layout when it cannot be read; the start says why (out of
  // memory among the reasons).
  if (link_ && ZPF_HAS(link_, layout_load))
    layoutRead_ = ZPF_CALL(link_, layout_load)(&layout_);
  if (layout_.position_defined) {
    const auto w = layout_.right - layout_.left, h = layout_.bottom - layout_.top;
    // Qt cannot represent a negative/overflowed size. Retain its platform default.
    if (w > 0 && h > 0 && w <= INT_MAX && h <= INT_MAX)
      setGeometry(int(layout_.left), int(layout_.top), int(w), int(h));
    if (layout_.maximized) {
      setWindowState(windowState() | Qt::WindowMaximized);
      seeding_ = layout_.panels_defined;
      seed_ = layout_.splitter;
    }
  }
  previousWidth_ = width();
  if (!layout_.panels_defined)
    layout_.splitter = (width() - 4) / 2;
  connect(qApp, &QApplication::focusChanged, this, [this](QWidget *, QWidget *now) {
    if (!now)
      return;
    for (int i = 0; i < 2; ++i)
      if (panels_[i] && (now == panels_[i] || panels_[i]->isAncestorOf(now))) {
        if (layout_.current != i) {
          layout_.current = i;
          if (activeChanged)
            activeChanged(i);
        }
        break;
      }
  });
}
void ZpfLayoutWindow::setPanels(QWidget *left, QWidget *right) {
  panels_[0] = left;
  panels_[1] = right;
  splitter_ = new QSplitter(Qt::Horizontal, this);
  splitter_->setHandleWidth(4);
  splitter_->setChildrenCollapsible(false);
  splitter_->addWidget(left);
  splitter_->addWidget(right);
  setCentralWidget(splitter_);
  connect(splitter_, &QSplitter::splitterMoved, this, [this](int pos, int) {
    if (!applying_ && twoPanels()) {
      layout_.splitter = pos;
      seeding_ = false;
    }
  });
  applyPanels();
  setCurrentPanel(currentPanel());
}
void ZpfLayoutWindow::applyPanels() {
  if (!splitter_)
    return;
  applying_ = true;
  const int available = std::max(0, width() - 4);
  layout_.splitter =
      available < 240 ? available / 2 : std::clamp<int64_t>(layout_.splitter, 120, available - 120);
  for (int i = 0; i < 2; ++i)
    panels_[i]->setVisible(twoPanels() || i == currentPanel());
  if (twoPanels())
    splitter_->setSizes({int(layout_.splitter), available - int(layout_.splitter)});
  applying_ = false;
}
void ZpfLayoutWindow::setCurrentPanel(int i) {
  if (i < 0 || i > 1)
    return;
  layout_.current = i;
  applyPanels();
  if (activeChanged)
    activeChanged(i);
  if (panels_[i])
    panels_[i]->setFocus();
}
void ZpfLayoutWindow::togglePanels() {
  if (twoPanels())
    layout_.splitter = splitter_->sizes().value(0);
  layout_.panels = twoPanels() ? 1 : 2;
  applyPanels();
  setCurrentPanel(currentPanel());
}
void ZpfLayoutWindow::setFolderTitle(const QString &title) {
  folderTitle_ = title;
  showTitle();
}
void ZpfLayoutWindow::setProgressTitle(const QString &title) {
  progressTitle_ = title;
  showTitle();
}
// A folder's title is data, already isolated: zpfSetWindowTitle is for words.
void ZpfLayoutWindow::showTitle() {
  if (progressTitle_.isEmpty())
    setWindowTitle(folderTitle_);
  else
    zpfSetWindowTitle(this, progressTitle_);
}
void ZpfLayoutWindow::resizeEvent(QResizeEvent *event) {
  QMainWindow::resizeEvent(event);
  // Restored maximized, the divider read is a position at the maximized
  // width: it is kept as read until the window has that width, and only then
  // scaled as the width changes, as 7zFM's first WM_SIZE (FM.cpp).
  if (seeding_) {
    layout_.splitter = seed_;
    seeding_ = isMaximized() && width() == normalGeometry().width();
  } else if (previousWidth_ > 0 && previousWidth_ != width())
    layout_.splitter = (layout_.splitter + 2) * width() / previousWidth_ - 2;
  previousWidth_ = width();
  applyPanels();
}
ZpfmLayout ZpfLayoutWindow::snapshot() const {
  ZpfmLayout v = layout_;
  const QRect rect = isMaximized() || isMinimized() ? normalGeometry() : geometry();
  // Where no program can place its window (Wayland), the position read is
  // saved back unchanged, with the size and state (DIVERGENCES.md), as GTK's.
  if (placeable) {
    v.left = rect.x();
    v.top = rect.y();
  } else if (!layout_.position_defined)
    v.left = v.top = 0;
  v.position_defined = v.panels_defined = 1;
  v.right = v.left + rect.width();
  v.bottom = v.top + rect.height();
  v.maximized = isMaximized();
  if (twoPanels() && splitter_)
    v.splitter = splitter_->sizes().value(0);
  return v;
}
int64_t ZpfLayoutWindow::saveLayout() {
  if (!splitter_ || !link_ || !ZPF_HAS(link_, layout_save))
    return ZPFM_OK;
  auto v = snapshot();
  return ZPF_CALL(link_, layout_save)(&v);
}
// As upstream's, a layout that cannot be saved does not stop the window closing.
void ZpfLayoutWindow::closeEvent(QCloseEvent *event) {
  if (closing && !closing()) {
    event->ignore();
    return;
  }
  saveLayout();
  QMainWindow::closeEvent(event);
}
