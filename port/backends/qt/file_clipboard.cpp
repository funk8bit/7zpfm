#include "os_names.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "file_clipboard.h"
#include "plain_message.h"
#include "operation_worker.h"
#include "scratch_store.h"
#include "localisation.h"
#include "engine_link.h"
#include "archive/zpfm_operation_mutation.h"
#include <QInputDialog>
#include <QDBusConnection>
#include <QDBusContext>
#include <QDBusMessage>
#include <QDBusError>
#include <QDBusPendingCallWatcher>
#include <QTimer>
#include "folder_view.h"
#include "folder_model.h"
#include "operations.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/linux/zpfm_linux_dnd.h"
#include "engine_error.h"
#include <QApplication>
#include <QClipboard>
#include <QDir>
#include <QDrag>
#include <QDropEvent>
#include <QCursor>
#include <QFileInfo>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QSet>
#include <algorithm>
#include <climits>
#include <new>
#include <sys/stat.h>
#include <vector>

namespace {
const auto arkService = ZPF_ARK_SERVICE_FORMAT;
const auto arkPath = ZPF_ARK_PATH_FORMAT;
// KDE's deferred drag of archive items (Ark's protocol), its rules the
// shared Linux layer's (ZpfArkRequest): this object is the drag's on the
// session bus, used once, for ZPF_ARK_LIFETIME_MS (arkLifetime). Once a
// folder is taken its lifetime no longer ends it: the extraction holds it,
// through any window it shows, and releases it as it returns, as GTK's job
// holds its offer.
class DeferredExtract : public QObject, protected QDBusContext {
  Q_OBJECT
  Q_CLASSINFO("D-Bus Interface", "org.kde.ark.DndExtract")
public:
  ZpfArkRequest request{sizeof(ZpfArkRequest), 0, {}};
  QString path;
  std::function<void(const QString &)> extract;
  std::function<bool()> available;
  QTimer expiry;
  explicit DeferredExtract(QObject *parent) : QObject(parent) {
    if (zpf_ark_request_begin(&request) == ZPFM_OK)
      path = QString::fromLatin1(request.path);
    setObjectName(path);
    expiry.setSingleShot(true);
    connect(&expiry, &QTimer::timeout, this, &QObject::deleteLater);
    expiry.start(int(ZpfFileClipboard::arkLifetime));
  }
  ~DeferredExtract() override {
    if (!path.isEmpty())
      QDBusConnection::sessionBus().unregisterObject(path);
  }
public slots:
  void extractSelectedFilesTo(const QString &destination) {
    const QByteArray given = destination.toUtf8();
    char folder[PATH_MAX + 1] = {};
    const auto r = zpf_ark_request_take(&request, available && !available() ? 1 : 0, given.constData(),
                                        folder, sizeof folder);
    if (r != ZPFM_OK) {
      if (calledFromDBus())
        sendErrorReply(r == ZPF_ARK_FOLDER ? QDBusError::InvalidArgs : QDBusError::Failed,
                       r > 0 ? zpfCoreText(zpf_ark_refusal_text, r) : zpfEngineError(r));
      return;
    }
    expiry.stop();
    const auto target = QString::fromUtf8(folder);
    QTimer::singleShot(0, this, [this, target] {
      extract(target);
      deleteLater();
    });
  }
};
// This process's own Copy, Cut or drag: the panel's folder, the items as it
// lists them (the topmost of a folder and items below it), and an archive
// view's identity. A paste or drop of it in this process runs from the source,
// keeping relative paths and reading an archive's items at that moment; other
// applications read the serialized URLs (archive items as a copy).
class OwnSelection final : public QMimeData {
public:
  struct State {
    ZpfFolderModel::OperationIdentity retained;
    QString folder;
    QStringList names;
    bool cut = false;
    bool consumed = false;
    // A drag made with the right mouse button: its drop shows upstream's menu.
    bool right = false;
    // The view a drag of it started from (none for the clipboard's).
    QPointer<QObject> source;
    // While a drag of it runs, what the drag listed before it went on (its
    // export), then what its drop onto a folder on disk in this process
    // lists, shown again once the drag ends.
    QStringList rows;
    // Whether a drop of it in this process listed nothing: only then are the
    // source's marks cleared (upstream's KillSelection after a drag).
    bool clean = true;
    // Whether it was dropped in this process (on a panel or the window): an
    // archive's items another program asks for (Ark's pair) are not.
    bool droppedHere = false;
    // Tree view: a drag holding selected items hidden in collapsed folders
    // (their count), asked about when it is dropped as a move, and the items
    // shown, which No moves (other programs are offered a copy only).
    int64_t hidden = 0;
    QStringList shown;
    // An archive view with no identity (an engine loaded as a library) is
    // known by its file's status instead.
    QString container;
    struct stat stamp{};
    // Records the archive file of a view with no identity; false when none.
    bool capture() {
      container = folder;
      while (zpfStat(container, stamp) || !S_ISREG(stamp.st_mode)) {
        const auto parent = QFileInfo(container).path();
        if (parent == container)
          return false;
        container = parent;
      }
      return true;
    }
    // A Cut is used once, and an archive's items need the archive as it was;
    // files on disk are taken as they are now, as upstream's drag takes them.
    // ZPFM_OK while it can be taken, ZPFM_ERR_CHANGED once it cannot; an
    // archive's check that fails, out of memory included, gives its failure,
    // never "changed".
    int64_t check() const {
      if (consumed)
        return ZPFM_ERR_CHANGED;
      if (retained)
        return zpf_operation_identity_check(retained.get());
      if (container.isEmpty())
        return ZPFM_OK;
      struct stat now{};
      const bool same =
          !zpfStat(container, now) && now.st_dev == stamp.st_dev && now.st_ino == stamp.st_ino &&
          now.st_size == stamp.st_size && now.st_mtim.tv_sec == stamp.st_mtim.tv_sec &&
          now.st_mtim.tv_nsec == stamp.st_mtim.tv_nsec && now.st_ctim.tv_sec == stamp.st_ctim.tv_sec &&
          now.st_ctim.tv_nsec == stamp.st_ctim.tv_nsec;
      return same ? ZPFM_OK : ZPFM_ERR_CHANGED;
    }
  };
  // Shared with a paste or drop running from it: the clipboard deletes its
  // data when another program takes the clipboard, which can happen in any
  // question or progress window of the run.
  const std::shared_ptr<State> state = std::make_shared<State>();
};
// Whether the archive the panel shows takes items, from the archive it has
// open (zpf_archive_write_state): nothing is opened to decide. A state that
// cannot be read, out of memory included, gives its failure in *unread; an
// archive changed since it was opened, or a view that is none, none.
bool takesItems(const ZpfFolderModel &model, int64_t *unread) {
  int64_t caps = 0, reason = 0;
  const int64_t written = model.writeState(&caps, &reason);
  if (written != ZPFM_ERR_CHANGED && written != ZPFM_ERR_NOT_SUPPORTED)
    *unread = written;
  return written == ZPFM_OK && (caps & ZPF_OPERATION_MUTATION_ADD);
}
// 7zpfm's own drags carry this format, "left" or "right" for the mouse
// button, so that another 7zpfm window takes them as upstream takes a drag
// from 7-Zip in any process (its registered "7-Zip::SetTargetFolder"): copied
// or moved, not made an archive. It chooses only between those two, after
// the user's own drop.
const char *const ownDragFormat = "application/x-7zpfm-drag";
const char *const uriList = zpf_file_list_format(ZPF_FILE_LIST_URIS);
const char *const kdeCut = zpf_file_list_format(ZPF_FILE_LIST_KDE_CUT);
const char *const gnomeFiles = zpf_file_list_format(ZPF_FILE_LIST_GNOME);
// An export that was not handed out is removed; one that cannot be says why.
void discard(QWidget *view, ZpfScratchItem &stage, const QString &title) {
  if (!stage.remove())
    zpfWarning(view, title, zpfFrontendText(ZPF_FRONTEND_TEXT_REMOVE_FOLDER, stage.errorString()));
}
// The core's check of absolute paths (zpf_transfer_sources_check), its
// refusal in the core's words.
bool sourcesChecked(const QStringList &paths, QString *error) {
  std::vector<QByteArray> bytes;
  std::vector<const char *> items;
  for (const auto &path : paths)
    bytes.push_back(path.toUtf8());
  for (const auto &path : bytes)
    items.push_back(path.constData());
  int64_t index = -1, errnum = 0;
  const auto reason = zpf_transfer_sources_check(items.data(), int64_t(items.size()), &index, &errnum);
  if (reason == ZPF_SOURCES_OK)
    return true;
  if (error && reason < 0)
    *error = zpfEngineError(reason);
  else if (error) {
    const QByteArray path = index >= 0 && index < int64_t(bytes.size()) ? bytes[size_t(index)] : QByteArray();
    *error = zpfCoreText(zpf_transfer_sources_text, reason, path.constData(), errnum);
  }
  return false;
}
// The names of the items an operation takes: a folder and items below it
// selected together (Flat View) give the folder alone (zpf_names_topmost).
// False, with the reason, when they cannot be worked out (out of memory).
bool topmost(const QStringList &names, QStringList *out, QString *error) {
  std::vector<QByteArray> owned;
  std::vector<const char *> list;
  for (const auto &name : names)
    owned.push_back(name.toUtf8());
  for (const auto &name : owned)
    list.push_back(name.constData());
  std::vector<int64_t> kept(list.size(), 1);
  if (const int64_t r = zpf_names_topmost(list.data(), int64_t(list.size()), kept.data()); r < 0) {
    *error = zpfEngineError(r);
    return false;
  }
  out->clear();
  for (size_t i = 0; i < kept.size(); ++i)
    if (kept[i])
      out->append(names[int(i)]);
  return true;
}
} // namespace
// The formats file managers read (zpf_file_list_encode): the paths as bytes,
// a cut marked in KDE's and GNOME's own ways.
std::unique_ptr<QMimeData> zpfEncodeFiles(const QStringList &paths, bool move) {
  auto data = std::make_unique<QMimeData>();
  std::vector<QByteArray> owned;
  std::vector<const char *> list;
  for (const auto &path : paths)
    owned.push_back(path.toUtf8());
  for (const auto &path : owned)
    list.push_back(path.constData());
  for (const int64_t format : {ZPF_FILE_LIST_URIS, ZPF_FILE_LIST_KDE_CUT, ZPF_FILE_LIST_GNOME}) {
    const auto size = zpf_file_list_encode(format, list.data(), int64_t(list.size()), move, nullptr, 0);
    if (size == ZPFM_ERR_NO_MEM)
      throw std::bad_alloc();
    // A path that is not absolute (never given here) leaves the format out.
    if (size < 0)
      continue;
    // Bytes without a NUL, not a text (no sized read): at the size the core
    // counts, not narrowed to int.
    QByteArray bytes(qsizetype(size), '\0');
    if (zpf_file_list_encode(format, list.data(), int64_t(list.size()), move, bytes.data(), size) != size)
      throw std::bad_alloc();
    data->setData(zpf_file_list_format(format), bytes);
  }
  return data;
}
// Another program's files (zpf_file_list_decode): local file URLs only, the
// formats agreeing.
bool zpfDecodeFiles(const QMimeData *data, ZpfFilePayload *out, QString *error, bool checked) {
  auto fail = [&](const QString &why) {
    if (error)
      *error = why;
    return false;
  };
  if (!data || !out)
    return fail(zpfTr("No file clipboard data"));
  const auto offered = [&](const char *format) {
    return data->hasFormat(format) ? data->data(format) : QByteArray();
  };
  const QByteArray uris = offered(uriList), gnome = offered(gnomeFiles), cut = offered(kdeCut);
  ZpfFileList *list = nullptr;
  const auto decoded =
      zpf_file_list_decode(data->hasFormat(uriList) ? uris.constData() : nullptr, uris.size(),
                           data->hasFormat(gnomeFiles) ? gnome.constData() : nullptr, gnome.size(),
                           data->hasFormat(kdeCut) ? cut.constData() : nullptr, cut.size(), &list);
  if (decoded != ZPFM_OK)
    return fail(decoded > 0 ? zpfCoreText(zpf_file_list_refusal_text, decoded) : zpfEngineError(decoded));
  QStringList paths;
  for (int64_t i = 0; i < zpf_file_list_count(list); ++i)
    paths.append(QString::fromUtf8(zpf_file_list_path(list, i)));
  const bool move = zpf_file_list_cut(list);
  zpf_file_list_free(list);
  // As the core checks them for every frontend: absolute, none twice, no
  // two with one name, no folder with an item below it; a path that has gone
  // and a special file are kept (the copy lists each).
  QString refusal;
  if (checked && !sourcesChecked(paths, &refusal))
    return fail(refusal);
  *out = {paths, move};
  return true;
}
std::function<void(QWidget *, const QStringList &, const QString &, const ZpfDeleteAfter &)>
    ZpfFileClipboard::addItems;
void zpfAddDropped(QWidget *window, const QStringList &paths, const QString &folder,
                   const ZpfDeleteAfter &deleteAfter) {
  if (paths.isEmpty() || !ZpfFileClipboard::addItems)
    return;
  // The archive's folder: the drop's, else the first file's, but not the
  // temporary folder (zpf_transfer_drop_folder).
  const QByteArray at = folder.toUtf8(), first = paths.front().toUtf8(),
                   temporary = zpfScratchRoot().toUtf8();
  int64_t placed = ZPFM_OK;
  const QByteArray out = zpfSizedBytes(
      [&](char *buffer, int64_t capacity) {
        return zpf_transfer_drop_folder(folder.isEmpty() ? nullptr : at.constData(), first.constData(),
                                        temporary.isEmpty() ? nullptr : temporary.constData(), buffer,
                                        capacity);
      },
      &placed);
  if (out.isEmpty()) {
    zpfWarning(window, zpfTr("Add to Archive"), zpfEngineError(placed < 0 ? placed : ZPFM_ERR_INTERNAL));
    return;
  }
  // Add's plan stores each item under its own name.
  ZpfFileClipboard::addItems(window, paths, QString::fromUtf8(out.constData()), deleteAfter);
}
std::function<Qt::DropAction(QDrag *, Qt::DropActions, Qt::DropAction)> ZpfFileClipboard::runDrag =
    [](QDrag *drag, Qt::DropActions supported, Qt::DropAction defaultAction) {
      return drag->exec(supported, defaultAction);
    };
int64_t ZpfFileClipboard::arkLifetime = ZPF_ARK_LIFETIME_MS;
QObject *ZpfFileClipboard::dragSource(const QDropEvent *event) {
  if (const auto *own = dynamic_cast<const OwnSelection *>(event->mimeData()); own && own->state->source)
    return own->state->source;
  return event->source();
}
std::function<int64_t(QWidget *, int64_t, const QPoint &)> ZpfFileClipboard::chooseDropMenu =
    [](QWidget *parent, int64_t policy, const QPoint &global) -> int64_t {
  QMenu menu(parent);
  menu.setObjectName("ZpfDropMenu");
  for (const int64_t item :
       {ZPF_DROP_MENU_COPY, ZPF_DROP_MENU_MOVE, ZPF_DROP_MENU_COPY_TO, ZPF_DROP_MENU_ADD})
    if (policy & item)
      menu.addAction(zpfCoreText(zpf_transfer_drop_menu_text, item))
          ->setData(QVariant::fromValue<qlonglong>(item));
  menu.addSeparator();
  menu.addAction(zpfCoreText(zpf_transfer_drop_menu_text, int64_t(0)))
      ->setData(QVariant::fromValue<qlonglong>(0));
  const auto *chosen = menu.exec(global);
  return chosen ? chosen->data().toLongLong() : 0;
};
ZpfFileClipboard::ZpfFileClipboard(ZpfFolderView *view, ZpfFolderModel *model, const ZpfEngineLink *link)
    : QObject(view), view_(view), model_(model), link_(link) {
  setObjectName("ZpfFileClipboard");
  // Each view's clipboard object connects before the menu bar does (the views
  // are made first), so a menu refresh on the same change sees the new
  // revision. Paste decodes again in any case.
  connect(QApplication::clipboard(), &QClipboard::dataChanged, this, [this] { ++clipboardRevision_; });
  const bool live = link && (link->caps & ZPFM_CAP_TRANSFER);
  view->setAcceptDrops(live);
  view->viewport()->setAcceptDrops(live);
  view->viewport()->installEventFilter(this);
  view->setToolTip(
      live
          ? zpfTr(
                "File clipboard and drag/drop: local files, directories and symbolic links (targets are not followed). Archive drags extract after a KDE drop. For other applications enable compatible archive dragging in Options > Settings. Clipboard exports use temporary files, kept until Delete Temporary Files removes them; archive Cut moves only when pasted inside this process; other applications receive Copy only. Remote URLs and special files are unavailable. Filesystem symbolic links can be pasted into 7z/ZIP archives; other archive formats refuse them. Files from other programs dropped onto a folder on disk, and any drop outside the panels, open Add to Archive. A 7zpfm drag goes onto a folder row, a volume or into the current folder, not into the panel it came from: Ctrl copies, Shift moves, no key moves on the same volume, else copies; dragged with the right mouse button, a menu offers the choices.")
          : zpfTr("File clipboard and drag/drop unavailable: transfer capability missing"));
  transfer = [this](const QString &src, const QString &dst, const QStringList &names, int64_t flags,
                    Identity source, Identity destination) {
    std::vector<QByteArray> bytes;
    for (const auto &n : names)
      bytes.push_back(n.toUtf8());
    // Always a panel's folder, or a folder row in it: one inside an archive
    // with no identity (an engine loaded as a library) is opened by its path.
    // A drag's own copy keeps its rows for the drag's messages.
    return zpfRunTransfer(link_, src, dst, bytes, flags, view_, source, destination, ZPF_TARGET_OTHER_PANEL,
                          dragRows_);
  };
}
ZpfFileClipboard *ZpfFileClipboard::forView(ZpfFolderView *view) {
  for (auto *child : view->children())
    if (auto *p = dynamic_cast<ZpfFileClipboard *>(child))
      return p;
  return nullptr;
}
bool ZpfFileClipboard::gate(const char *symbol, int64_t *failure) const {
  if (!model_ || !model_->isOpen() || !link_ || !(link_->caps & ZPFM_CAP_TRANSFER))
    return false;
  int64_t reason = 2, detail = 0;
  const int64_t flags = ZPFM_CMD_WIRED | (clipboardFiles() ? ZPFM_CMD_CLIPBOARD_FILES : 0);
  const int64_t r = model_->commandGate(symbol, flags, &reason, &detail);
  if (failure)
    *failure = r;
  return r == ZPFM_OK && reason == 0;
}
// What can be cut, copied or pasted here, as the core decides it: a nested
// archive's items are not cut, and an archive that cannot be changed takes
// nothing; nothing is opened to decide.
bool ZpfFileClipboard::canCopy(bool cut, int64_t *failure) const {
  return !busy_ && gate(cut ? "IDM_EDIT_CUT" : "IDM_EDIT_COPY", failure);
}
bool ZpfFileClipboard::canPaste(int64_t *failure) const {
  return !busy_ && gate("IDM_EDIT_PASTE", failure);
}
// Whether the clipboard holds local files: decoded once per clipboard
// change, not at every menu refresh. Paste decodes and checks what it pastes.
bool ZpfFileClipboard::clipboardFiles() const {
  const auto *data = QApplication::clipboard()->mimeData();
  // This process's own selection: whether it can still be pasted, now (a used
  // Cut, or an archive changed since, cannot); a check that fails offers
  // Paste, which says why.
  if (const auto *own = dynamic_cast<const OwnSelection *>(data))
    return own->state->check() != ZPFM_ERR_CHANGED;
  // Local files offer Paste; the paste checks them and says why it cannot
  // take them (zpf_transfer_sources_check).
  if (!decoded_ || decodedRevision_ != clipboardRevision_) {
    ZpfFilePayload payload;
    hasFiles_ = zpfDecodeFiles(data, &payload, nullptr, false);
    decodedRevision_ = clipboardRevision_;
    decoded_ = true;
  }
  return hasFiles_;
}
// The selection a drag takes: the operated items, the topmost of a folder
// and items below it (zpf_names_topmost), with an archive view's identity; a
// special file is kept, as the core keeps it, for the copy to list and leave
// out. kind is the panel's provider, as the drag read it.
std::unique_ptr<QMimeData> ZpfFileClipboard::selection(const QString &title, int64_t kind) {
  auto own = std::make_unique<OwnSelection>();
  own->state->folder = model_->folderPath();
  QString why;
  // Names that cannot be read take nothing, said.
  int64_t read = ZPFM_OK;
  const QStringList names = model_->selNames(ZPFM_SEL_OPERATED, &read);
  if (read != ZPFM_OK)
    why = zpfEngineError(read);
  if (!why.isEmpty() || !topmost(names, &own->state->names, &why)) {
    zpfWarning(view_, title, why);
    return {};
  }
  own->state->retained = model_->operationIdentity();
  if (own->state->names.isEmpty())
    return {};
  if (kind != ZPFM_PROVIDER_FS && !own->state->retained && !own->state->capture()) {
    zpfWarning(view_, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return {};
  }
  // A check that fails is said, not as "changed".
  if (const int64_t checked = own->state->check(); checked != ZPFM_OK) {
    zpfWarning(view_, title,
               checked == ZPFM_ERR_CHANGED ? zpfFrontendText(ZPF_FRONTEND_TEXT_SOURCE_CHANGED)
                                           : zpfEngineError(checked));
    return {};
  }
  if (kind == ZPFM_PROVIDER_FS)
    for (const auto &name : own->state->names) {
      QString error;
      if (!sourcesChecked({QDir(own->state->folder).filePath(name)}, &error)) {
        zpfWarning(view_, title, error);
        return {};
      }
    }
  return own;
}
// Copy and Cut as the core plans them (zpf_command_plan): Tree view's
// question for Cut, an archive's items exported for other programs (this
// process pastes from the archive itself), and the clipboard written unless
// another program replaced it meanwhile.
bool ZpfFileClipboard::copy(bool cut) {
  // A gate that failed (out of memory) refuses the command saying so; one
  // that refuses it does nothing, as the disabled menu item.
  int64_t gateFailure = ZPFM_OK;
  if (!canCopy(cut, &gateFailure)) {
    if (gateFailure != ZPFM_OK)
      zpfWarning(view_, zpfTr("File clipboard"), zpfEngineError(gateFailure));
    return false;
  }
  const auto identity = model_->operationIdentity();
  // What this process's Paste runs from; a view with no identity (an engine
  // loaded as a library) is known by its archive file's status instead.
  auto own = std::make_unique<OwnSelection>();
  own->state->folder = model_->folderPath();
  own->state->retained = identity;
  if (model_->providerKind() != ZPFM_PROVIDER_FS && !identity && !own->state->capture()) {
    zpfWarning(view_, zpfTr("File clipboard"), zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return false;
  }
  QScopedValueRollback<bool> guard(busy_, true);
  const auto revision = clipboardRevision_;
  std::unique_ptr<ZpfScratchItem> stage;
  bool copied = false;
  zpfFollowPlan(
      view_, zpfTr("File clipboard"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model_->commandPlan(cut ? "IDM_EDIT_CUT" : "IDM_EDIT_COPY", nullptr, zpfTextLookup, user, plan,
                                   step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_CLIPBOARD_PLAN_HIDDEN)) {
          bool shownOnly = false;
          const bool all =
              zpfAskHiddenItems(view_, QString::fromUtf8(step.title), model_, "IDM_EDIT_CUT", &shownOnly);
          return shownOnly ? ZPF_PLAN_NO : all ? ZPF_PLAN_YES : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(view_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        QStringList names;
        for (int64_t i = 0; i < step.count; ++i)
          names.append(QString::fromUtf8(step.items[i]));
        if (step.what == ZPF_CLIPBOARD_PLAN_STAGE) {
          stage = std::make_unique<ZpfScratchItem>(ZPF_SCRATCH_EXPORTS);
          *given = (stage->isValid() ? stage->path() : stage->errorString()).toUtf8();
          return stage->isValid() ? ZPFM_OK : ZPFM_ERR_WRITE;
        }
        if (step.what == ZPF_CLIPBOARD_PLAN_EXPORT)
          return transfer(QString::fromUtf8(step.path), QString::fromUtf8(step.name), names, 0, identity, {});
        if (step.what == ZPF_CLIPBOARD_PLAN_DISCARD) {
          if (stage->remove())
            return ZPFM_OK;
          *given = stage->errorString().toUtf8();
          return ZPFM_ERR_WRITE;
        }
        if (revision != clipboardRevision_)
          return ZPF_CLIPBOARD_PLAN_REPLACED;
        own->state->names = names;
        own->state->cut = step.flags & ZPF_CLIPBOARD_PLAN_CUT;
        // Other programs read the files, an archive's where its export wrote
        // them; Copy's names go as text too (DIVERGENCES.md).
        // An archive's item is named as the copy out wrote it (a '/' inside a
        // name as '_'): a written name that cannot be made, out of memory
        // included, ends the export, nothing published, and the plan says why.
        const QDir folder(*step.name ? QString::fromUtf8(step.name) : own->state->folder);
        QStringList paths;
        for (const auto &name : names) {
          int64_t made = ZPFM_OK;
          const QString written =
              *step.name ? ZpfFolderModel::archiveName(name, ZPF_ARCHIVE_NAME_WRITTEN, &made) : name;
          if (made != ZPFM_OK)
            return made;
          paths.append(folder.filePath(written));
        }
        auto encoded = zpfEncodeFiles(paths, step.flags & ZPF_CLIPBOARD_PLAN_MOVE);
        for (const auto &format : encoded->formats())
          own->setData(format, encoded->data(format));
        if (*step.text)
          own->setText(QString::fromUtf8(step.text));
        if (stage)
          stage->setAutoRemove(false);
        QApplication::clipboard()->setMimeData(own.release());
        copied = true;
        return ZPFM_OK;
      },
      [](const ZpfPlanStep &) {});
  return copied;
}
std::unique_ptr<QMimeData> ZpfFileClipboard::prepareDrag() {
  // A gate that cannot be read, out of memory included, makes no drag, said;
  // one that refuses it makes none, unsaid.
  int64_t gateFailure = ZPFM_OK;
  if (!canCopy(false, &gateFailure)) {
    if (gateFailure != ZPFM_OK)
      zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(gateFailure));
    return {};
  }
  // The panel's provider, which decides what the drag takes and what it
  // can do: one that cannot be read makes no drag, said.
  int64_t provider = ZPFM_OK;
  const int64_t kind = model_->providerKind(&provider);
  if (provider != ZPFM_OK) {
    zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(provider));
    return {};
  }
  auto data = selection(zpfTr("Drag files"), kind);
  if (!data)
    return {};
  auto &own = static_cast<OwnSelection &>(*data);
  // The panel it came from, which the drop's plan reads.
  own.state->source = view_;
  // Tree view: whether a move of it asks about hidden items when it is
  // dropped (on disk, where a drag can move); one that cannot be read is no
  // answer that none are hidden: no drag, said.
  QString why;
  int64_t read = ZPFM_OK;
  if (kind == ZPFM_PROVIDER_FS)
    own.state->hidden = model_->treeQuestion("ZPF_DROP_MOVE", &read);
  const QStringList shown =
      own.state->hidden > 0 ? model_->selNames(ZPF_SEL_OPERATED_SHOWN, &read) : QStringList();
  if (read != ZPFM_OK)
    why = zpfEngineError(read);
  if (!why.isEmpty() || (own.state->hidden > 0 && !topmost(shown, &own.state->shown, &why))) {
    zpfWarning(view_, zpfTr("Drag files"), why);
    return {};
  }
  QString folder = own.state->folder;
  std::unique_ptr<ZpfScratchItem> stage;
  if (own.state->retained || !own.state->container.isEmpty()) {
    auto bus = QDBusConnection::sessionBus();
    if (!zpf_archive_drag_compatibility() && bus.isConnected()) {
      auto *request = new DeferredExtract(this);
      request->available = [this] {
        return !busy_;
      };
      const auto state = own.state;
      request->extract = [this, folder, state](const QString &target) {
        // An archive with no identity (an engine loaded as a library), which
        // the copy would open again by its path, is checked by its file's
        // status first, as selection() checked it; the copy checks an
        // identity itself.
        if (!state->retained && state->check() != ZPFM_OK) {
          zpfWarning(view_, zpfTr("Drag files"), zpfFrontendText(ZPF_FRONTEND_TEXT_SOURCE_CHANGED));
          return;
        }
        QScopedValueRollback<bool> guard(busy_, true);
        // Asked for once the drop is made: what this copy lists is shown again
        // when it ends, as upstream's drag shows its copy's messages.
        QStringList rows;
        int64_t result = ZPFM_OK;
        {
          QScopedValueRollback<QStringList *> collecting(dragRows_, &rows);
          result = transfer(folder, target, state->names, ZPFM_TRANSFER_OWN_NAMES, state->retained, {});
        }
        zpfShowDragMessages(view_, rows);
        // The drag's end left the marks to this copy: cleared after one that
        // listed nothing, as upstream's KillSelection after its drag's copy.
        if (result == ZPFM_OK && rows.isEmpty() && model_ && model_->folderPath() == folder)
          model_->clearMarks();
      };
      if (bus.registerObject(request->path, request, QDBusConnection::ExportAllSlots)) {
        own.setData(arkService, bus.baseService().toUtf8());
        own.setData(arkPath, request->path.toUtf8());
        return data;
      }
      delete request;
    }
    QScopedValueRollback<bool> guard(busy_, true);
    stage = std::make_unique<ZpfScratchItem>(ZPF_SCRATCH_EXPORTS);
    // As upstream's drag says it (PanelDrag.cpp), and why.
    if (!stage->isValid()) {
      zpfCritical(view_, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE),
                  zpfTr("Can't create temp folder") + "\n" + stage->errorString());
      return {};
    }
    // As upstream's drop takes what its copy made, an export that failed or
    // left items out goes on with what it made (its window has listed the
    // rest), as a deferred extraction does; one that was cancelled ends, and
    // so does one that ran out of memory, which its window has said: out of
    // memory ends the operation, where upstream's drop takes what was made.
    const auto exported = transfer(folder, stage->path(), own.state->names, 0, own.state->retained, {});
    if (exported == ZPFM_ERR_ABORTED || exported == ZPFM_ERR_NO_MEM) {
      discard(view_, *stage, zpfTr("Drag files"));
      return {};
    }
    folder = stage->path();
  }
  QStringList paths;
  for (const auto &name : own.state->names) {
    // An archive's item where the export wrote it (a '/' inside a name as
    // '_'). A written name that cannot be made, out of memory included, ends
    // the export, said: no other path stands for the item.
    int64_t made = ZPFM_OK;
    const QString written = stage ? ZpfFolderModel::archiveName(name, ZPF_ARCHIVE_NAME_WRITTEN, &made) : name;
    if (made != ZPFM_OK) {
      zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(made));
      discard(view_, *stage, zpfTr("Drag files"));
      return {};
    }
    const auto path = QDir(folder).filePath(written);
    struct stat st{};
    if (!stage || !zpfStat(path, st, false))
      paths.append(path);
  }
  if (paths.isEmpty()) {
    if (stage)
      discard(view_, *stage, zpfTr("Drag files"));
    return {};
  }
  auto encoded = zpfEncodeFiles(paths, false);
  for (const auto &format : encoded->formats())
    own.setData(format, encoded->data(format));
  // As a clipboard export, kept for the drop's receiver.
  if (stage)
    stage->setAutoRemove(false);
  return data;
}
// The panel the items went into is listed again; a refresh that fails is said.
void ZpfFileClipboard::relist(const Identity &shown) {
  if (!model_ || !model_->isOpen())
    return;
  QString error;
  const bool ok = shown ? (zpf_operation_identity_check(shown.get()) != ZPFM_ERR_CHANGED ||
                           model_->refreshAfterMutation(shown, &error))
                        : model_->refresh(&error);
  if (!ok)
    zpfWarning(view_, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
}
// The destination's identity: the panel's archive view when the items go into
// its current folder; a folder row on disk has none (an archive takes a drop
// into its current folder).
ZpfFileClipboard::Identity ZpfFileClipboard::destinationIdentity(const QString &destination) const {
  return destination == model_->folderPath() ? model_->operationIdentity() : Identity();
}
// Paste as the core plans it (zpf_command_plan): what the clipboard holds,
// read here, into the panel's folder, this process's own Copy or Cut from its
// source; after a complete move the clipboard cleared, never a newer one.
bool ZpfFileClipboard::paste() {
  decoded_ = false;
  // As Copy: a gate that failed says why.
  int64_t gateFailure = ZPFM_OK;
  if (!canPaste(&gateFailure) || (model_->inspection() && !model_->operationIdentity())) {
    if (gateFailure != ZPFM_OK)
      zpfWarning(view_, zpfTr("File clipboard"), zpfEngineError(gateFailure));
    return false;
  }
  auto *clipboard = QApplication::clipboard();
  const auto *original = clipboard->mimeData();
  const auto *own = dynamic_cast<const OwnSelection *>(original);
  ZpfFilePayload payload;
  QString error;
  if (!own && !zpfDecodeFiles(original, &payload, &error, false)) {
    zpfWarning(view_, zpfTr("File clipboard"), error);
    return false;
  }
  // Preserve a fingerprint, not a borrowed pointer across a worker/dialog event loop.
  const auto fingerprint = [clipboard] {
    QMap<QString, QByteArray> data;
    if (const auto *now = clipboard->mimeData())
      for (const auto &f : now->formats())
        data[f] = now->data(f);
    return data;
  };
  const auto before = fingerprint();
  const auto revision = clipboardRevision_;
  const auto state = own ? own->state : std::shared_ptr<OwnSelection::State>();
  std::vector<QByteArray> bytes;
  for (const auto &item : state ? state->names : payload.paths)
    bytes.push_back(item.toUtf8());
  std::vector<const char *> items;
  for (const auto &item : bytes)
    items.push_back(item.constData());
  const bool move = state ? state->cut : payload.move;
  const auto target = destinationIdentity(model_->folderPath());
  QScopedValueRollback<bool> guard(busy_, true);
  bool complete = false;
  zpfFollowPlan(
      view_, zpfTr("File clipboard"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model_->commandPlan("IDM_EDIT_PASTE", nullptr, zpfTextLookup, user, plan, step,
                                   (state ? ZPF_PASTE_PLAN_OWN : 0) | (move ? ZPF_PASTE_PLAN_MOVE : 0),
                                   items.data(), int64_t(items.size()));
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_PASTE_PLAN_MOVE_OUT))
          return zpfAskMoveOut(view_, QString::fromUtf8(step.title), QString::fromUtf8(step.text),
                               QString::fromUtf8(step.path))
                     ? ZPF_PLAN_YES
                     : ZPF_PLAN_NO;
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(view_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.what == ZPF_PASTE_PLAN_SOURCE) {
          // The archive a move out of it changes: its identity's, or the file
          // of a view with no identity.
          const char *physical = nullptr;
          if (state->retained)
            zpf_operation_identity_get(state->retained.get(), ZPF_OPERATION_IDENTITY_PHYSICAL, &physical);
          *given = physical ? QByteArray(physical) : state->container.toUtf8();
          return state->check();
        }
        if (step.what == ZPF_PASTE_PLAN_CLEAR) {
          if (revision == clipboardRevision_ && fingerprint() == before)
            clipboard->clear();
          return ZPFM_OK;
        }
        QStringList names;
        for (int64_t i = 0; i < step.count; ++i)
          names.append(QString::fromUtf8(step.items[i]));
        if (state && move)
          state->consumed = true;
        const auto result =
            transfer(state ? state->folder : QString(), QString::fromUtf8(step.path), names,
                     move ? ZPFM_TRANSFER_MOVE : 0, state ? state->retained : Identity(), target);
        complete = result >= ZPFM_OK && result != ZPFM_COMPLETED_SOURCES_RETAINED;
        return result;
      },
      [&](const ZpfPlanStep &) { relist(target); });
  return complete;
}
QString ZpfFileClipboard::destinationAt(const QPoint &pos, bool row, int64_t *result) const {
  *result = ZPFM_OK;
  if (!model_ || (model_->inspection() && !model_->operationIdentity()) ||
      model_->providerKind() == ZPFM_PROVIDER_VOLUMES)
    return {};
  auto idx = view_->indexAt(pos);
  const int64_t item = row && idx.isValid() ? model_->itemIndexAt(idx.row()) : -1;
  if (item >= 0 && model_->itemIsFolder(item, result)) {
    const QString name = model_->itemName(item, result);
    return *result == ZPFM_OK ? QDir(model_->folderPath()).filePath(name) : QString();
  }
  return *result == ZPFM_OK ? model_->folderPath() : QString();
}
// Decoded as the drag enters (and again for its drop), then kept while it
// moves: a pointer move must not decode every path again. A drag of this
// process's own selection needs no decoding. error, when given, gets why
// another program's files just decoded are not taken.
bool ZpfFileClipboard::dragFiles(const QMimeData *data, QEvent::Type type, ZpfFilePayload *out,
                                 QString *error) {
  if (type != QEvent::DragMove || data != dragData_) {
    dragPayload_ = {};
    dragRefusal_.clear();
    if (const auto *own = dynamic_cast<const OwnSelection *>(data)) {
      for (const auto &name : own->state->names)
        dragPayload_.paths.append(QDir(own->state->folder).filePath(name));
      // A check that fails takes the drag: the drop's plan checks it again
      // (ZPF_DROP_PLAN_SOURCE) and says why.
      dragDecoded_ = own->state->check() != ZPFM_ERR_CHANGED;
    } else if ((dragDecoded_ = zpfDecodeFiles(data, &dragPayload_, error, false)))
      sourcesChecked(dragPayload_.paths, &dragRefusal_);
    dragData_ = type == QEvent::Drop ? nullptr : data;
    volumeTarget_.clear();
  }
  *out = dragPayload_;
  return dragDecoded_;
}
// Whether every dragged item is on the target's volume, worked out once per
// drag and target (zpf_transfer_same_volume).
int64_t ZpfFileClipboard::sameVolume(const ZpfFilePayload &payload, const QString &target) {
  if (volumeTarget_ == target && !target.isEmpty())
    return volumeSame_;
  std::vector<QByteArray> bytes;
  std::vector<const char *> items;
  for (const auto &path : payload.paths)
    bytes.push_back(path.toUtf8());
  for (const auto &path : bytes)
    items.push_back(path.constData());
  const auto to = target.toUtf8();
  volumeSame_ =
      items.empty() ? 0 : zpf_transfer_same_volume(items.data(), int64_t(items.size()), to.constData());
  volumeTarget_ = target;
  return volumeSame_;
}
ZpfWindowDrops::ZpfWindowDrops(QWidget *window, std::function<ZpfFolderView *(const QDropEvent *)> target)
    : QObject(window), target_(std::move(target)) {
  window->setAcceptDrops(true);
  window->installEventFilter(this);
}
bool ZpfWindowDrops::eventFilter(QObject *, QEvent *event) {
  if (event->type() != QEvent::DragEnter && event->type() != QEvent::DragMove &&
      event->type() != QEvent::Drop)
    return false;
  auto *drop = static_cast<QDropEvent *>(event);
  auto *view = target_ ? target_(drop) : nullptr;
  auto *clipboard = view ? ZpfFileClipboard::forView(view) : nullptr;
  if (!clipboard || !clipboard->windowDrop(drop, event->type()))
    drop->ignore();
  return true;
}
bool ZpfFileClipboard::panelDrop(QDropEvent *event, QEvent::Type type) {
  return drop(event, type, DropArea::Panel);
}
bool ZpfFileClipboard::windowDrop(QDropEvent *event, QEvent::Type type) {
  return drop(event, type, DropArea::Window);
}
bool ZpfFileClipboard::drop(QDropEvent *event, QEvent::Type type, DropArea area) {
  const auto refuse = [event] {
    event->ignore();
    return true;
  };
  if (!model_ || !model_->isOpen())
    return refuse();
  const QMimeData *data = event->mimeData();
  const auto *own = dynamic_cast<const OwnSelection *>(data);
  // A panel whose provider cannot be read, out of memory included, takes no
  // drop, which would go to it as a folder on disk: quietly while the drag
  // moves, said once it is made.
  int64_t provider = ZPFM_OK;
  const auto kind = model_->providerKind(&provider);
  if (provider != ZPFM_OK) {
    if (type == QEvent::Drop)
      zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(provider));
    return refuse();
  }
  const bool archive = kind == ZPFM_PROVIDER_ARCHIVE_ROOT || kind == ZPFM_PROVIDER_ARCHIVE_INSIDE;
  const bool volumes = kind == ZPFM_PROVIDER_VOLUMES;
  const QPoint pos = event->position().toPoint();
  // Over a folder's row on disk, or a volume's (upstream's highlighted
  // folder or drive); an archive takes a drop into its current folder.
  // The row's folder by its name: one whose name or folder cannot be read
  // takes no drop, which would go to the panel's folder instead; said once
  // it is made.
  const auto idx = area == DropArea::List ? view_->indexAt(pos) : QModelIndex();
  const int64_t item = idx.isValid() ? model_->itemIndexAt(idx.row()) : -1;
  int64_t read = ZPFM_OK;
  const bool folderRow = !archive && item >= 0 && (volumes || model_->itemIsFolder(item, &read));
  QString target;
  if (read == ZPFM_OK && volumes && folderRow)
    target = model_->itemName(item, &read);
  else if (read == ZPFM_OK && !volumes)
    target = destinationAt(pos, folderRow, &read);
  if (read != ZPFM_OK) {
    if (type == QEvent::Drop)
      zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(read));
    return refuse();
  }
  // Another program's archive drag (KDE's Ark protocol, or another 7zpfm
  // window's) extracts there, onto a folder on disk only; this process's own
  // drag is taken from its source.
  if (!own && data->hasFormat(arkService) && data->hasFormat(arkPath)) {
    if (busy_ || target.isEmpty() || archive || area == DropArea::Window ||
        !(event->possibleActions() & Qt::CopyAction))
      return refuse();
    if (type == QEvent::Drop) {
      auto message = QDBusMessage::createMethodCall(QString::fromUtf8(data->data(arkService)),
                                                    QString::fromUtf8(data->data(arkPath)), ZPF_ARK_INTERFACE,
                                                    ZPF_ARK_METHOD);
      message.setArguments({target});
      auto *watcher = new QDBusPendingCallWatcher(QDBusConnection::sessionBus().asyncCall(message), this);
      connect(watcher, &QDBusPendingCallWatcher::finished, this, [this](QDBusPendingCallWatcher *reply) {
        if (reply->isError())
          zpfWarning(view_, QObject::tr("Extract files"), reply->error().message());
        reply->deleteLater();
      });
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    return true;
  }
  // Another program's files that cannot be decoded, out of memory included,
  // take no drop: quietly while the drag moves, said once it is made (decoded
  // again then), as Paste says its own.
  ZpfFilePayload payload;
  QString why;
  if (busy_ || !dragFiles(data, type, &payload, type == QEvent::Drop ? &why : nullptr)) {
    if (!why.isEmpty())
      zpfWarning(view_, zpfTr("Drag files"), why);
    return refuse();
  }
  // Whether the archive shown takes items (an inspection with no identity, or
  // one whose format or state cannot change, does not). A state that cannot
  // be read takes none either: quietly while the drag moves, said once the
  // drop is made.
  int64_t unread = ZPFM_OK;
  const bool takes =
      !archive || (!target.isEmpty() && !(model_->operationIdentity() && !takesItems(*model_, &unread)));
  // As upstream decides a drop (zpf_transfer_drop): another program's files
  // onto a folder on disk, and any drop on the window, make an archive; a
  // 7zpfm drag (another window's too) is copied or moved, Ctrl copying, Shift
  // moving, both or Alt alone refusing (a link); with no key, items on the
  // target's volume move, others are copied; onto an archive always a copy
  // into its current folder, asked first; a drag made with the right button
  // offers upstream's menu; the panel the drag came from takes none, but on
  // the window outside the panels.
  const bool marked = data->hasFormat(ownDragFormat);
  const bool right = own ? own->state->right : marked && data->data(ownDragFormat) == "right";
  // A drag of this process's own holding hidden items is offered as a copy
  // only, which other programs take; this process may still move it, asking
  // first (the drop plan's Tree view question). Qt is told a copy.
  const bool hiddenMove = own && own->state->hidden > 0;
  const auto keys = event->modifiers();
  ZpfDropRequest request{
      sizeof(request),
      archive   ? ZPF_DROP_ON_ARCHIVE
      : volumes ? ZPF_DROP_ON_VOLUMES
                : ZPF_DROP_ON_FOLDER,
      area == DropArea::Window ? 1 : 0,
      folderRow ? 1 : 0,
      own || marked ? 1 : 0,
      right ? 1 : 0,
      zpf_transfer_drop_key(keys & Qt::ControlModifier ? 1 : 0, keys & Qt::ShiftModifier ? 1 : 0,
                            keys & Qt::AltModifier ? 1 : 0),
      (event->possibleActions() & Qt::CopyAction ? ZPF_DROP_ALLOW_COPY : 0) |
          (event->possibleActions() & Qt::MoveAction || hiddenMove ? ZPF_DROP_ALLOW_MOVE : 0),
      0,
      own && dragSource(event) == view_ ? 1 : 0};
  if (!archive && !target.isEmpty() && area != DropArea::Window)
    request.same_volume = sameVolume(payload, target);
  // ZPF: upstream asks to copy into an archive it cannot change and then
  // fails: such an archive takes no copy, refused as the pointer enters; a
  // drop on the window over it still makes an archive.
  const auto refused = [](int64_t policy, bool takes) {
    return policy < 0 || (policy & ZPF_DROP_REFUSE) || ((policy & ZPF_DROP_ADD) && !addItems) ||
           (!takes &&
            ((policy & ZPF_DROP_CONFIRM) || ((policy & ZPF_DROP_MENU) && (policy & ZPF_DROP_MENU_COPY_TO))));
  };
  int64_t policy = zpf_transfer_drop(&request);
  if (refused(policy, takes)) {
    // Refused for the state that could not be read alone: said once made.
    if (type == QEvent::Drop && unread != ZPFM_OK && !refused(policy, true))
      zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(unread));
    return refuse();
  }
  // Another program's files that fail the core's check take no copy or move:
  // quietly while the drag moves, said once it is made. A drop that makes an
  // archive leaves their names to Add's run, as upstream's 7zG; the right
  // button's menu is offered, and its Copy or Move checks them once chosen.
  const auto unchecked = [this](int64_t policy) {
    return !dragRefusal_.isEmpty() && !(policy & (ZPF_DROP_ADD | ZPF_DROP_MENU));
  };
  if (unchecked(policy)) {
    if (type == QEvent::Drop)
      zpfWarning(view_, zpfTr("Drag files"), dragRefusal_);
    return refuse();
  }
  if (type != QEvent::Drop) {
    event->setDropAction(policy & ZPF_DROP_MOVE && !hiddenMove ? Qt::MoveAction : Qt::CopyAction);
    event->accept();
    return true;
  }
  if (policy & ZPF_DROP_MENU) {
    // Where the drop was made: the widget that received it maps it.
    QWidget *at = area == DropArea::List     ? view_->viewport()
                  : area == DropArea::Window ? view_->window()
                                             : view_->parentWidget();
    const int64_t item = chooseDropMenu(view_, policy, at ? at->mapToGlobal(pos) : pos);
    policy = zpf_transfer_drop_choice(&request, item);
    if (item && refused(policy, takes))
      return refuse();
    if (item && unchecked(policy)) {
      zpfWarning(view_, zpfTr("Drag files"), dragRefusal_);
      return refuse();
    }
  }
  // A copy or a move needs the engine's transfer, and an archive's view its
  // identity (an inspection has none).
  if (!(policy & (ZPF_DROP_ADD | ZPF_DROP_REFUSE)) &&
      ((model_->inspection() && !model_->operationIdentity()) || !link_ ||
       !(link_->caps & ZPFM_CAP_TRANSFER)))
    return refuse();
  // What follows the decision is the core's plan (ZPF_DROP): this process's
  // drag from its source (the panel it came from), its archive items
  // exported for Add, the questions, the copy or move, and whether the drop
  // is taken.
  const auto state = own ? own->state : std::shared_ptr<OwnSelection::State>();
  auto *sourceView = state ? dynamic_cast<ZpfFolderView *>(state->source.data()) : nullptr;
  auto *peer = sourceView ? forView(sourceView) : nullptr;
  std::vector<QByteArray> bytes;
  for (const auto &item : state ? state->names : payload.paths)
    bytes.push_back(item.toUtf8());
  std::vector<const char *> items;
  for (const auto &item : bytes)
    items.push_back(item.constData());
  const QByteArray into = target.toUtf8();
  const auto destination = destinationIdentity(target);
  // A drag onto a folder on disk is copied by its source in upstream's, which
  // shows the copy's rows again in "Diagnostic messages" once the drag ends
  // (PanelDrag.cpp, CopyTo with its Messages); into an archive the target
  // copies, without them.
  QStringList *rows = state && state->source && !archive ? &state->rows : nullptr;
  bool taken = false, moved = false, adding = false, ownItems = false;
  QStringList paths;
  QString folder;
  std::shared_ptr<ZpfScratchItem> stage;
  {
    QScopedValueRollback<bool> guard(busy_, true);
    zpfFollowPlan(
        view_, zpfTr("Drag files"),
        [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
          return model_->commandPlan("ZPF_DROP", peer ? peer->model_.data() : nullptr, zpfTextLookup, user,
                                     plan, step, state ? ZPF_DROP_PLAN_OWN : 0, items.data(),
                                     int64_t(items.size()), policy, into.constData());
        },
        [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
          if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DROP_PLAN_HIDDEN)) {
            bool shownOnly = false;
            const bool all = zpfAskHiddenItems(view_, QString::fromUtf8(step.title), nullptr, "ZPF_DROP_MOVE",
                                               &shownOnly, state->hidden);
            return shownOnly ? ZPF_PLAN_NO : all ? ZPF_PLAN_YES : ZPF_PLAN_CANCEL;
          }
          if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_YES_NO_CANCEL) {
            const auto answer =
                zpfQuestion(view_, QString::fromUtf8(step.title), QString::fromUtf8(step.text),
                            QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
            return answer == QMessageBox::Yes  ? ZPF_PLAN_YES
                   : answer == QMessageBox::No ? ZPF_PLAN_NO
                                               : ZPF_PLAN_CANCEL;
          }
          if (step.kind == ZPF_PLAN_QUESTION) {
            zpfWarning(view_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
            return ZPF_PLAN_OK;
          }
          QStringList names;
          for (int64_t i = 0; i < step.count; ++i)
            names.append(QString::fromUtf8(step.items[i]));
          switch (step.what) {
          case ZPF_DROP_PLAN_TAKE:
            // Cancel in the drop menu, Add's files, a copy or move made: the
            // drop is made here, and the drag's end knows it.
            taken = true;
            moved = step.flags & ZPF_DROP_PLAN_MOVED;
            if (state)
              state->droppedHere = true;
            return ZPFM_OK;
          case ZPF_DROP_PLAN_STAGE:
            stage = std::make_shared<ZpfScratchItem>(ZPF_SCRATCH_EXPORTS);
            *given = (stage->isValid() ? stage->path() : stage->errorString()).toUtf8();
            return stage->isValid() ? ZPFM_OK : ZPFM_ERR_WRITE;
          case ZPF_DROP_PLAN_EXPORT:
            return transfer(state->folder, QString::fromUtf8(step.name), names, 0, state->retained, {});
          case ZPF_DROP_PLAN_DISCARD:
            if (stage->remove())
              return ZPFM_OK;
            *given = stage->errorString().toUtf8();
            return ZPFM_ERR_WRITE;
          case ZPF_DROP_PLAN_ADD:
            // The export is kept, as a drag's, until Delete Temporary Files:
            // an archive made inside it is never removed with it.
            adding = true;
            paths = names;
            folder = QString::fromUtf8(step.path);
            ownItems = step.flags & ZPF_DROP_PLAN_OWN;
            if (stage)
              stage->setAutoRemove(false);
            return ZPFM_OK;
          case ZPF_DROP_PLAN_SOURCE:
            return state->check();
          default: {
            // A move is used once, before anything runs; the clipboard then
            // offers no Paste.
            const bool move = step.flags & ZPF_DROP_PLAN_MOVE;
            if (state && move)
              state->consumed = true;
            QScopedValueRollback<QStringList *> collecting(dragRows_, rows ? rows : dragRows_);
            const auto result =
                transfer(state ? state->folder : QString(), QString::fromUtf8(step.path), names,
                         move ? ZPFM_TRANSFER_MOVE : 0, state ? state->retained : Identity(), destination);
            if (state) {
              state->clean = result == ZPFM_OK;
              state->droppedHere = true;
            }
            return result;
          }
          }
        },
        [&](const ZpfPlanStep &) {
          relist(destination);
          // Into an archive's view the keyboard goes to its list, the add
          // made or not, as upstream's CopyFromNoAsk leaves it
          // (SetFocusToList).
          if (archive)
            view_->setFocus(Qt::OtherFocusReason);
        });
  }
  if (!taken)
    return refuse();
  // We perform deletion through the engine: native sources are told a move
  // the target made, never to delete; a drag of hidden items, offered as a
  // copy, is told a copy. Otherwise a copy, or, when the source offers none,
  // a move the target made: it deletes nothing.
  event->setDropAction(moved && !hiddenMove                        ? Qt::TargetMoveAction
                       : event->possibleActions() & Qt::CopyAction ? Qt::CopyAction
                                                                   : Qt::TargetMoveAction);
  event->accept();
  if (!adding)
    return true;
  // Once the drop is done, as upstream's Add runs apart from the drop: the
  // program the files came from is not held while the dialog is open.
  QPointer<ZpfFolderView> view = view_;
  // Tree view: this process's drag holding hidden items asks before Delete
  // files after compression; No adds and deletes the shown ones.
  const auto held = ownItems ? state : std::shared_ptr<OwnSelection::State>();
  QTimer::singleShot(0, this, [this, view, paths, folder, stage, held] {
    if (!view)
      return;
    QScopedValueRollback<bool> guard(busy_, true);
    zpfAddDropped(view->window(), paths, folder, [view, held](QStringList *chosen) {
      if (!held || held->hidden <= 0)
        return true;
      bool shownOnly = false;
      if (!zpfAskHiddenItems(view, zpfTr("Add to Archive"), nullptr, "ZPF_ADD_DELETE_AFTER", &shownOnly,
                             held->hidden) ||
          (shownOnly && held->shown.isEmpty()))
        return false;
      if (shownOnly) {
        chosen->clear();
        for (const auto &name : held->shown)
          chosen->append(QDir(held->folder).filePath(name));
      }
      return true;
    });
    if (model_ && model_->providerKind() == ZPFM_PROVIDER_FS)
      relist({});
  });
  return true;
}
void ZpfFileClipboard::startDrag(bool right) {
  // prepareDrag decides whether a drag is made, and says why not; a
  // provider that cannot be read makes none, said.
  int64_t provider = ZPFM_OK;
  const bool fs = model_ && model_->providerKind(&provider) == ZPFM_PROVIDER_FS;
  if (provider != ZPFM_OK) {
    zpfWarning(view_, zpfTr("Drag files"), zpfEngineError(provider));
    return;
  }
  // As upstream's (PanelDrag.cpp): what the drag's own copy listed (its
  // export, Ark's extraction, a drop onto a folder on disk in this process)
  // is shown again in "Diagnostic messages" once the drag ends.
  QStringList messages;
  std::unique_ptr<QMimeData> data;
  {
    QScopedValueRollback<QStringList *> collecting(dragRows_, &messages);
    data = prepareDrag();
  }
  if (!data) {
    zpfShowDragMessages(view_, messages);
    return;
  }
  rightDragged_ = right;
  const auto callbackPath = QString::fromUtf8(data->data(arkPath));
  const auto folder = model_->folderPath();
  const auto state = static_cast<const OwnSelection &>(*data).state;
  state->right = right;
  data->setData(ownDragFormat, right ? QByteArrayLiteral("right") : QByteArrayLiteral("left"));
  auto *drag = new QDrag(view_);
  drag->setMimeData(data.release());
  // What a drop in this process lists follows what was listed so far: the
  // list is handed to the drag and back, never copied, so the drag's end
  // makes no allocation sized by its rows (the drop's copy takes its own
  // rows, all or none, out of memory ending that copy).
  state->rows.swap(messages);
  // File-manager targets own filesystem moves. Never delete based solely on exec().
  // Hidden items (Tree view) go to other programs as a copy: they would move
  // them without the question.
  const auto action = runDrag(
      drag, fs && state->hidden <= 0 ? Qt::CopyAction | Qt::MoveAction : Qt::CopyAction, Qt::CopyAction);
  messages.swap(state->rows);
  // A request no one asked for goes: a drag that dropped nothing, or one
  // this process took itself.
  if ((action == Qt::IgnoreAction || state->droppedHere) && !callbackPath.isEmpty())
    if (auto *request = findChild<DeferredExtract *>(callbackPath, Qt::FindDirectChildrenOnly)) {
      if (!request->request.used)
        delete request;
    }
  // The drag's end as the core plans it (ZPF_DRAG_END): after a drop that
  // went through and listed nothing, the drag's own copy (its export)
  // included, upstream clears the marks of the panel the drag came from. An
  // archive's items another program asks for once the drag has ended leave
  // them to that copy.
  if (model_) {
    const int64_t ended = (action != Qt::IgnoreAction ? ZPF_DRAG_END_DROPPED : 0) |
                          (!callbackPath.isEmpty() && !state->droppedHere ? ZPF_DRAG_END_PENDING : 0) |
                          (state->clean ? ZPF_DRAG_END_CLEAN : 0) |
                          (messages.isEmpty() ? 0 : ZPF_DRAG_END_LISTED) |
                          (model_->folderPath() == folder ? ZPF_DRAG_END_SAME : 0);
    zpfFollowPlan(
        view_, zpfTr("Drag files"),
        [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
          return model_->commandPlan("ZPF_DRAG_END", nullptr, zpfTextLookup, user, plan, step, ended);
        },
        [&](const ZpfPlanStep &, QByteArray *) -> int64_t {
          model_->clearMarks();
          return ZPFM_OK;
        },
        [](const ZpfPlanStep &) {});
  }
  zpfShowDragMessages(view_, messages);
}
bool ZpfFileClipboard::eventFilter(QObject *, QEvent *event) {
  if (replay_)
    return false;
  if (event->type() == QEvent::DragLeave)
    dragData_ = nullptr;
  if (event->type() == QEvent::DragEnter || event->type() == QEvent::DragMove ||
      event->type() == QEvent::Drop)
    return drop(static_cast<QDropEvent *>(event), event->type(), DropArea::List);
  if (event->type() == QEvent::MouseButtonPress) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    press_ = mouse->pos();
    auto idx = view_->indexAt(press_);
    // A drag from an item's name drags the selection; elsewhere it is the
    // view's selection band. ".." is not dragged, nor a tree's indicator,
    // which the view takes at once.
    armed_ = mouse->button() == Qt::LeftButton && view_->onItemAt(press_) && model_ &&
             !model_->parentRow(idx.row()) && view_->treeIndicatorAt(press_) < 0;
    // Upstream starts a drag with the right button from a folder on disk
    // only ("why we don't allow drag with rightButton from archive?"). A
    // provider that cannot be read starts it, and the drag says why.
    int64_t provider = ZPFM_OK;
    rightArmed_ = mouse->button() == Qt::RightButton && view_->onItemAt(press_) && model_ &&
                  (model_->providerKind(&provider) == ZPFM_PROVIDER_FS || provider != ZPFM_OK);
    rightDragged_ = false;
    deferred_ = false;
    if (armed_ && mouse->modifiers() == Qt::NoModifier &&
        model_->selContains(ZPFM_SEL_OS, model_->itemIndexAt(idx.row())))
      deferred_ = true;
    if (deferred_)
      return true;
  }
  if (event->type() == QEvent::MouseMove && (armed_ || rightArmed_)) {
    auto *mouse = static_cast<QMouseEvent *>(event);
    const bool right = rightArmed_;
    if ((mouse->buttons() & (right ? Qt::RightButton : Qt::LeftButton)) &&
        (mouse->pos() - press_).manhattanLength() >= QApplication::startDragDistance()) {
      armed_ = rightArmed_ = false;
      deferred_ = false;
      startDrag(right);
      return true;
    }
    return true; // do not let Qt mutate the engine-owned selection on mouse motion
  }
  if (event->type() == QEvent::MouseButtonRelease) {
    armed_ = rightArmed_ = false;
    if (deferred_) {
      deferred_ = false;
      // A click (not a drag) must still run the view's original single-click/navigation path.
      QScopedValueRollback<bool> replay(replay_, true);
      QMouseEvent press(QEvent::MouseButtonPress, QPointF(press_),
                        QPointF(view_->viewport()->mapToGlobal(press_)), Qt::LeftButton, Qt::LeftButton,
                        Qt::NoModifier);
      QApplication::sendEvent(view_->viewport(), &press);
      QApplication::sendEvent(view_->viewport(), event);
      return true;
    }
  }
  return false;
}

#include "file_clipboard.moc"
