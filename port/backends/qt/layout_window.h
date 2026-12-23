#pragma once
#include <QMainWindow>
#include <functional>
#include "engine_link.h"
class QSplitter;
class ZpfLayoutWindow : public QMainWindow {
public:
  explicit ZpfLayoutWindow(const ZpfEngineLink *);
  void setPanels(QWidget *left, QWidget *right);
  void setCurrentPanel(int);
  void togglePanels();
  // Upstream's title: the current panel's folder (ZPF_ROUTE_TITLE), and over
  // it an operation's while its window is open; empty when that closes.
  void setFolderTitle(const QString &);
  void setProgressTitle(const QString &);
  int currentPanel() const { return int(layout_.current); }
  bool twoPanels() const { return layout_.panels == 2; }
  // How the layout's read went (zpfm_layout_load), which the start says.
  int64_t layoutRead() const { return layoutRead_; }
  QSplitter *splitter() const { return splitter_; }
  ZpfmLayout snapshot() const;
  int64_t saveLayout();
  std::function<void(int)> activeChanged;
  // Whether the platform places the window where it is asked to, which
  // Wayland lets no program: where it cannot, the snapshot keeps the position
  // read. Set when the window is made; a test sets it.
  bool placeable;
  // Asked before the window closes (Exit, the close button), while it still
  // shows: false keeps it open. The panels' archive levels are left here
  // (zpfLeaveLevelsAtClose), a changed one asked about; a leave that cannot go on keeps
  // the window, the levels and a changed copy.
  std::function<bool()> closing;

protected:
  void closeEvent(QCloseEvent *) override;
  void resizeEvent(QResizeEvent *) override;

private:
  void applyPanels();
  void showTitle();
  const ZpfEngineLink *link_;
  ZpfmLayout layout_{};
  int64_t layoutRead_ = ZPFM_OK;
  QSplitter *splitter_ = nullptr;
  QWidget *panels_[2]{};
  int previousWidth_ = 0;
  // Restored maximized: the divider read (seed_) is kept until the window has
  // its maximized width (resizeEvent).
  bool seeding_ = false;
  int64_t seed_ = 0;
  bool applying_ = false;
  QString folderTitle_, progressTitle_;
};
