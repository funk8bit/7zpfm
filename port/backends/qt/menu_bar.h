// Resource layout adapter. State is queried through the C command seam.
#pragma once
#include <QObject>
#include <QHash>
#include <functional>
#include <memory>
#include "engine_link.h"
class QAction;
class QKeyEvent;
class QMainWindow;
class QMenu;
class ZpfFolderModel;
class ZpfFolderView;
class ZpfSevenZipActions;
class ZpfMenuBar : public QObject {
public:
  ZpfMenuBar(QMainWindow *, const ZpfEngineLink *, ZpfFolderModel *, ZpfFolderView *);
  void refresh();
  // A place that could not be read or kept: the status line, and the Folders
  // History item's tip.
  void placesFailure(const QString &message);
  // The other panel, which Copy and Move offer and may use, and whose folder
  // on disk Link, Split and Combine propose; null with one panel.
  void setTransferPeer(std::function<ZpfFolderModel *()> peer) { transferPeer_ = std::move(peer); }
  void setActivePanel(ZpfFolderModel *, ZpfFolderView *);
  void setPanelToggle(std::function<void()> toggle, std::function<bool()> twoPanels);

  QMenu *contextMenu() const { return contextMenu_; }
  QAction *action(const QString &symbol) const { return actions_.value(symbol); }
  // An item on disk is to move to the Trash (Delete's run, on its worker): a
  // result other than ZPFM_OK is the move's instead, as the core's would be
  // (out of memory, say); ZPFM_OK lets the core move it. Tests set it;
  // nothing in the application.
  static std::function<int64_t(const QString &name)> trashing;

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  std::function<bool()> twoPanels_;
  std::function<ZpfFolderModel *()> transferPeer_;
  void deleteSelection(bool permanent);
  // The File menu's other changes, with deleteSelection in mutation.cpp:
  // Comment, and Rename, Create Folder and Create File (op: ZPFM_MUTATE_*).
  void changeComment();
  struct NamePlan;
  void mutateName(int op, const std::shared_ptr<NamePlan> &begun = nullptr);
  // Rename's name edited in the list; clicked, by a click on it.
  void editName(bool clicked);
  // The constructor's parts after the menu bar's layout, in the order it
  // calls them.
  void buildContextMenu(QMainWindow *window);
  void wireProgramCommands(QMainWindow *window, const ZpfEngineLink *link);
  void buildToolbars(QMainWindow *window);
  void buildTimeMenu(QMainWindow *window);
  void wireFileMenu(ZpfFolderView *view, const ZpfEngineLink *link);
  void wireViewMenu();
  void wireEditMenu();
  void buildClipboardActions();
  void setupPlaces();
  void refreshPlaces();
  void showHistory();
  void openPlace(const QString &path);
  QList<QAction *> bookmarkSetters_, bookmarkOpeners_;
  // The right-hand Control key is down (upstream's Right Ctrl with a digit).
  bool rightControl_ = false;
  // A context menu asked for as the right button was pressed, shown when it
  // is released unless a drag started meanwhile.
  bool menuPending_ = false;
  bool listKey(QKeyEvent *key, bool press);
  // A key, Enter or a double-click on a command the core's gate refuses says
  // why in a box, as upstream's keys do, or nothing (zpf_command_refusal_text);
  // false when it can run. The change commands' keys, matched to the disabled
  // action whose shortcut they are.
  bool refusedByKey(const QString &symbol);
  void hookOpenRow(ZpfFolderView *view);
  bool refusedKey(QKeyEvent *key);
  // The gate's answer for each symbol at the last refresh: reason and detail,
  // or the gate's failure (reason -1) with its words.
  struct Refusal {
    int64_t reason = 0, detail = 0;
    QString failure;
  };
  QHash<QString, Refusal> refusals_;
  QMenu *favorites_ = nullptr;
  QMenu *setFavorites_ = nullptr;
  QMenu *contextMenu_ = nullptr;
  // The context menu's separator, Expand All and Collapse All (Tree view).
  QList<QAction *> treeContext_;
  ZpfSevenZipActions *sevenZip_ = nullptr, *fileSevenZip_ = nullptr;
  QMainWindow *window_;
  const ZpfEngineLink *link_;
  ZpfFolderModel *model_;
  ZpfFolderView *view_;
  QHash<QString, QAction *> actions_;
  QHash<QString, std::function<void()>> handlers_;
};
