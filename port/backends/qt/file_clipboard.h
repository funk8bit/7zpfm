#pragma once
#include <QEvent>
#include <QObject>
#include <QPoint>
#include <QMimeData>
#include <QPointer>
#include <QStringList>
#include <functional>
#include <memory>
#include "zpfm.h"
#include "folder_model.h"
class QDrag;
class QDropEvent;
class QWidget;
class ZpfFolderModel;
class ZpfFolderView;
struct ZpfEngineLink;

// Native transport is only URI data, never a shell command or a trusted private path.
struct ZpfFilePayload {
  QStringList paths;
  bool move = false;
};
bool zpfDecodeFiles(const QMimeData *, ZpfFilePayload *, QString *error = nullptr, bool checked = true);
std::unique_ptr<QMimeData> zpfEncodeFiles(const QStringList &, bool move);
// Add to Archive for dropped files (absolute paths, of one folder or
// several), the archive proposed in folder (none: the first file's), as
// upstream's CompressDropFiles: items of several folders are stored under
// their own names. Through ZpfFileClipboard::addItems. deleteAfter, when
// given, asks before "Delete files after compression" runs and may narrow the
// paths (Tree view's question about hidden items); false ends the command.
using ZpfDeleteAfter = std::function<bool(QStringList *)>;
void zpfAddDropped(QWidget *window, const QStringList &paths, const QString &folder,
                   const ZpfDeleteAfter &deleteAfter = {});
class ZpfFileClipboard : public QObject {
public:
  explicit ZpfFileClipboard(ZpfFolderView *, ZpfFolderModel *, const ZpfEngineLink *);
  static ZpfFileClipboard *forView(ZpfFolderView *);
  bool canCopy(bool cut, int64_t *failure = nullptr) const;
  bool canPaste(int64_t *failure = nullptr) const;
  // A copy, cut or paste in progress holds the clipboard.
  bool busy() const { return busy_; }
  // Whether the clipboard holds files we accept.
  bool clipboardFiles() const;
  // Whether the right button's press started a drag; its context menu, asked
  // for at the press and opened at the release, is then not shown.
  bool rightDragged() const { return rightDragged_; }
  bool copy(bool cut);
  bool paste();
  // Snapshot an outgoing drag. KDE archive MIME requires no extraction here.
  std::unique_ptr<QMimeData> prepareDrag();
  // A drop on the panel outside its list (its path box, status bar, toolbar),
  // which upstream takes as a drop on the panel's folder; and a drop on the
  // window outside the panels, for which this panel is the target (the
  // focused one, or during a drag from the other panel this one).
  bool panelDrop(QDropEvent *, QEvent::Type);
  bool windowDrop(QDropEvent *, QEvent::Type);
  // Upstream's menu for a drop made with the right mouse button
  // (Drag_OnContextMenu): the ZPF_DROP_MENU_* items of policy, then Cancel.
  // Returns the item chosen, 0 for Cancel. Tests answer it themselves.
  static std::function<int64_t(QWidget *, int64_t policy, const QPoint &global)> chooseDropMenu;
  // Runs a drag this process starts, as QDrag::exec runs it: the action of
  // its drop, Qt::IgnoreAction for none. Tests run the drop themselves.
  static std::function<Qt::DropAction(QDrag *, Qt::DropActions supported, Qt::DropAction defaultAction)>
      runDrag;
  // How long Ark's request of a deferred archive drag waits to be used, in
  // milliseconds (ZPF_ARK_LIFETIME_MS). Tests shorten it.
  static int64_t arkLifetime;
  // Where a drag comes from, as QDropEvent::source() names it: for this
  // process's own selection, the view its drag started from.
  static QObject *dragSource(const QDropEvent *);
  // Add to Archive for dropped paths, the archive proposed in archiveFolder
  // (zpfAddDrop, with its deleteAfter over the paths), installed by the menu
  // bar: a drop that makes an archive is refused without it.
  static std::function<void(QWidget *, const QStringList &paths, const QString &archiveFolder,
                            const ZpfDeleteAfter &deleteAfter)>
      addItems;
  // Same operation used by clipboard, drop and archive staging; injectable for error tests.
  using Identity = ZpfFolderModel::OperationIdentity;
  std::function<int64_t(const QString &, const QString &, const QStringList &, int64_t, Identity, Identity)>
      transfer;

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  // The folder row under the point (when row), or else the current folder;
  // empty, why in *result, when the row's name or folder cannot be read.
  QString destinationAt(const QPoint &, bool row, int64_t *result) const;
  // A drop as upstream's CDropTarget decides it (zpf_transfer_drop), then as
  // the core plans what follows (ZPF_DROP): over the list (rows: its folder
  // rows count), the panel or the window.
  enum class DropArea {
    List,
    Panel,
    Window
  };
  bool drop(QDropEvent *, QEvent::Type, DropArea);
  // A drag started from this panel's list: with the right button the drop
  // shows upstream's menu.
  void startDrag(bool right);
  // The selection a drag takes, as this process's own data, from a panel
  // whose provider is kind.
  std::unique_ptr<QMimeData> selection(const QString &title, int64_t kind);
  // The panel's archive view when the items go into its current folder.
  Identity destinationIdentity(const QString &) const;
  // Lists the panel again after a paste or drop; a failure is said.
  void relist(const Identity &);
  int64_t sameVolume(const ZpfFilePayload &, const QString &target);
  // The core's gate for a clipboard command here (commands/zpfm_command_gate.h).
  // failure, when given, gets the gate's own failure (out of memory), which
  // is no refusal: a command says it, where a menu item is only disabled.
  bool gate(const char *symbol, int64_t *failure = nullptr) const;
  // The files a drag carries, decoded when it enters and kept while it moves;
  // error, when given, gets why another program's files cannot be decoded.
  // Their check (zpf_transfer_sources_check) is kept in dragRefusal_: a copy
  // or a move takes them only when it is empty.
  bool dragFiles(const QMimeData *, QEvent::Type, ZpfFilePayload *, QString *error);
  QPointer<ZpfFolderView> view_;
  QPointer<ZpfFolderModel> model_;
  const ZpfEngineLink *link_;
  QPoint press_;
  bool armed_ = false, deferred_ = false, busy_ = false, replay_ = false, rightArmed_ = false,
       rightDragged_ = false;
  // While this panel's drag copies its items (an export, an Ark extraction),
  // the rows the copy's window lists, for the drag's messages.
  QStringList *dragRows_ = nullptr;
  quint64 clipboardRevision_ = 0;
  mutable quint64 decodedRevision_ = 0;
  mutable bool decoded_ = false, hasFiles_ = false;
  const QMimeData *dragData_ = nullptr;
  bool dragDecoded_ = false;
  ZpfFilePayload dragPayload_;
  QString dragRefusal_;
  QString volumeTarget_;
  int64_t volumeSame_ = 0;
};
// Files dropped on the window outside the panels (its toolbars, the gap
// between the panels), as upstream's drop on its window: taken by the panel
// target gives for the drag (zpf_transfer_drop_panel's), which makes an
// archive of them (ZpfFileClipboard::windowDrop).
class ZpfWindowDrops : public QObject {
public:
  ZpfWindowDrops(QWidget *window, std::function<ZpfFolderView *(const QDropEvent *)> target);

protected:
  bool eventFilter(QObject *, QEvent *) override;

private:
  std::function<ZpfFolderView *(const QDropEvent *)> target_;
};
