// ZpfFolderModel (folder_model.h): Refresh, and Auto Refresh's watches.
#include "folder_model.h"
#include <algorithm>
#include <climits>
#include "folder_watch.h"
#include "engine_error.h"
#include "localisation.h"
#include <QByteArray>
#include <QSet>

void ZpfFolderModel::scheduleRefresh() {
  if (autoRefresh_ && !refreshTimer_.isActive())
    refreshTimer_.start();
}

// Qt's words for what the Linux layer's watch says.
static ZpfWatchWords watchWords() {
  return {[](const char *source) { return zpfTr(source).toStdString(); },
          [](int error) { return zpfSystemError(error).toStdString(); }};
}

void ZpfFolderModel::rebuildWatches() {
  const bool armed = preArmed_;
  preArmed_ = false;
  // How long the listing these watches follow took: none after another
  // change.
  const qint64 took = listing_.isValid() ? listing_.elapsed() : 0;
  listing_.invalidate();
  refreshNotice_.clear();
  // What cannot be watched is said anew each time, after the listing's own
  // warning: a target no longer asked for, or watched now, says nothing.
  watchWarning_.clear();
  if (!autoRefresh_ || !isOpen()) {
    refreshTimer_.stop();
    watch_->clear();
    emit refreshStateChanged();
    return;
  }
  const QString shown = folderPath();
  // Volumes are not watched and nothing is said, as 7zFM's drives folder
  // (it has no change notification); Refresh lists them again.
  if (providerKind() == ZPFM_PROVIDER_VOLUMES) {
    refreshTimer_.stop();
    watch_->clear();
    emit refreshStateChanged();
    return;
  }
  // 7zFM watches the folder it shows, not each entry; an archive is watched
  // through its file, a location that has gone from the nearest folder above
  // it that exists, and the folder above for the location's own name, so
  // that its removal, renaming or atomic replacement is seen (zpf_route_watch).
  // A test engine's folders are not on the route: watched by their path.
  const QByteArray plainPath = shown.toUtf8();
  const ZpfRouteRequest plain{
      sizeof(plain), ZPF_ROUTE_GO_PATH, plainPath.constData(), "", ZPF_NAVIGATION_NEAREST, 0, 0, 0};
  std::vector<ZpfFolderWatch::Target> targets;
  const int64_t asked = ZpfFolderWatch::targetsOf(route_, nativeIdentities() ? nullptr : &plain, &targets);
  if (targets.empty()) {
    refreshTimer_.stop();
    watch_->clear();
    // Nothing is watched: the reason said, unless nothing is to be.
    if (asked != ZPFM_OK)
      watchWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_WATCH, shown, zpfEngineError(asked));
    emit refreshStateChanged();
    return;
  }
  const QString path = QString::fromStdString(targets.front().path);
  // Flat View is refreshed through its subfolders too, which 7zFM does not
  // do, and Tree view through its expanded folders: the nearest the top first
  // (zpf_watch_subfolders), up to a limit, since watches are a limit the whole
  // system shares. They come from what is already listed.
  int subfolders = 0;
  std::string unlisted;
  if ((flat_ || treeShown_) && path == shown && providerKind() == ZPFM_PROVIDER_FS) {
    ZpfWatchList *list = nullptr;
    const int64_t listed = zpf_watch_subfolders(folder_, &list);
    if (listed == ZPFM_OK) {
      subfolders = int(qMin<int64_t>(zpf_watch_count(list), INT_MAX));
      const std::string base = targets.front().path + "/";
      for (int i = 0; i < qMin(subfolders, kZpfWatchedSubfolders); ++i) {
        const char *below = nullptr;
        if (zpf_watch_entry(list, i, &below) == ZPFM_OK && below)
          targets.push_back({base + below, std::string(), true});
      }
      zpf_watch_free(list);
    } else
      unlisted = zpfEngineError(listed).toStdString();
  }
  std::vector<ZpfFolderWatch::Failure> failures;
  std::vector<int> added;
  // A pending refresh belongs to the watches it came from. Watches set before
  // the listing for another folder (a move that failed, or reached another
  // folder than the one asked for) saw nothing of this one meanwhile: it is
  // listed again once.
  if (watch_->set(targets, &failures, &added)) {
    if (armed)
      scheduleRefresh();
    else
      refreshTimer_.stop();
  }
  // A subfolder watched only from now on may have changed after the listing
  // read it, which the folder's own time need not tell (a file written in
  // place changes only the file's): listed again once, after at least as
  // long as the listing took, as Auto Refresh waits after a slow refresh.
  // ponytail: a second listing of each Flat View opened, and of the tree at
  // each expansion; arming each subfolder before the core reads it would
  // save it, but needs a hook in the core's listing (ZpfmFsFolder::ListBelow).
  if (!refreshTimer_.isActive() &&
      std::any_of(added.begin(), added.end(), [&](int target) { return targets[size_t(target)].inside; })) {
    refreshTimer_.setInterval(int(qMin<qint64>(qMax<qint64>(refreshTimer_.interval(), took), INT_MAX)));
    scheduleRefresh();
  }
  const auto said = ZpfFolderWatch::said(targets, failures, subfolders, treeShown_, unlisted, watchWords());
  if (!said.notice.empty())
    refreshNotice_ = QString::fromStdString(said.notice);
  watchWarning_ = QString::fromStdString(said.warning);
  emit refreshStateChanged();
}

void ZpfFolderModel::armWatches(const ZpfRouteRequest *request) {
  if (!autoRefresh_ || !watch_)
    return;
  // A request whose watches cannot be worked out (text that names no path on
  // disk fails so) sets none: rebuildWatches asks for the folder reached.
  std::vector<ZpfFolderWatch::Target> targets;
  ZpfFolderWatch::targetsOf(route_, request, &targets);
  if (targets.empty())
    return;
  // What cannot be watched is told once the folder reached is watched.
  std::vector<ZpfFolderWatch::Failure> failures;
  std::vector<int> added;
  if (watch_->set(targets, &failures, &added))
    refreshTimer_.stop();
  preArmed_ = true;
}

bool ZpfFolderModel::refreshAfterMutation(const OperationIdentity &committed, QString *error) {
  if (!committed || operationIdentity() != committed)
    return true;
  return refresh(error);
}

// Refresh, as upstream's RefreshListCtrl_SaveFocused: the folder opened again
// from its sources (a folder on disk that can no longer be listed shows
// empty, with the reason), its marks and focus kept by name, or the focus at
// its place. After a change made here, focus (an item's NAME) is focused and
// selected instead, marked unless alternative (upstream's alternative
// selection mode), and created (Create Folder, Create File) drops the marks
// outside that mode (zpf_display_change). A refresh that fails keeps the
// rows, said stale.
bool ZpfFolderModel::refresh(QString *error, const QString &focus, bool created, bool alternative) {
  if (!folder_) {
    if (error) {
      *error = zpfTr("no folder open");
    }
    return false;
  }
  if (refreshing_)
    return false;
  refreshing_ = true;
  const QString path = folderPath();
  ZpfDisplayState *state = nullptr;
  QString why;
  bool ok = true;
  // An injected engine's folder is not the core's: its marks are put back by
  // name through the link; names that cannot be read list nothing, the rows
  // kept, said.
  const bool native = nativeIdentities();
  QSet<QString> marked;
  const int64_t focusItem = native ? -1 : selFocus();
  int64_t named = ZPFM_OK;
  const QString keptFocus = focusItem >= 0 ? itemName(focusItem, &named) : QString();
  if (native) {
    const int64_t saved = zpf_display_save(folder_, &state);
    if (saved != ZPFM_OK) {
      why = zpfEngineError(saved);
      ok = false;
    }
  } else if (named == ZPFM_OK) {
    for (const auto &name : selNames(ZPFM_SEL_MARKED, &named))
      marked.insert(name);
  }
  if (named != ZPFM_OK) {
    why = zpfEngineError(named);
    ok = false;
  }
  const QByteArray focused = focus.toUtf8();
  if (state && (!focus.isEmpty() || created))
    zpf_display_change(state, focus.isEmpty() ? nullptr : focused.constData(),
                       created && !alternative ? 1 : 0, alternative ? 1 : 0);
  const bool listed = ok;
  ok = ok && go(routeRequest(ZPF_ROUTE_GO_REFRESH, {}, {}, 0, false), path, &why, state);
  zpf_display_state_free(state);
  // Cancel in Flat View's listing window: the panel stays as it was, and
  // nothing is said.
  const bool cancelled = listed && !ok && navigation_result_ == ZPFM_ERR_ABORTED;
  int64_t kept = ZPFM_OK;
  if (ok && !native && !focus.isEmpty())
    kept = keepPlainMarks(created && !alternative ? QSet<QString>() : marked, focus, true, alternative);
  else if (ok && !native)
    kept = keepPlainMarks(marked, keptFocus, false, alternative);
  // A listing says why its folder is empty itself (show).
  if (!ok && !cancelled) {
    refreshWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_STALE, why);
    if (error)
      *error = why;
  } else if (const auto shownIdentity = operationIdentity();
             cancelled && shownIdentity &&
             zpf_operation_identity_check(shownIdentity.get()) == ZPFM_ERR_CHANGED) {
    // Cancelled, but the archive shown has changed since it was listed: its
    // rows are stale, said in the status line alone.
    refreshWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_STALE, zpfEngineError(ZPFM_ERR_CHANGED));
  }
  refreshing_ = false;
  rebuildWatches();
  emit refreshStateChanged();
  // A listing whose names cannot be read is left unlisted, and a mark the
  // engine refuses ends the marking (keepPlainMarks), said.
  if (kept != ZPFM_OK) {
    if (error)
      *error = zpfEngineError(kept);
    return false;
  }
  // A cancelled listing is no failure: nothing is said.
  return ok || cancelled;
}

// An injected engine's marks and focus put back by name through the link, one
// selection change, not one per mark. select: the focus is selected too,
// marked unless alternative (upstream's SelectFocused).
int64_t ZpfFolderModel::keepPlainMarks(const QSet<QString> &marked, const QString &focus, bool select,
                                       bool alternative) {
  if (!selAvailable())
    return ZPFM_OK;
  // A mark the engine refuses ends the marking: its refusal is the result.
  int64_t refused = ZPFM_OK;
  auto mark = [this, &refused](int64_t op, int64_t arg) {
    if (refused == ZPFM_OK)
      refused = ZPF_CALL(link_, folder_sel_apply)(folder_, op, arg);
  };
  // Every name first: one that cannot be read marks nothing.
  QStringList names;
  for (int row = 0; row < rowCount(); ++row) {
    int64_t read = ZPFM_OK;
    const auto item = itemIndexAt(row);
    names.append(item >= 0 ? itemName(item, &read) : QString());
    if (read != ZPFM_OK) {
      unlistView(read);
      return read;
    }
  }
  mark(ZPFM_SEL_OP_SELECT_ALL, 0);
  int64_t focusItem = -1;
  for (int row = 0; row < rowCount(); ++row) {
    const auto item = itemIndexAt(row);
    if (item < 0)
      continue;
    const auto &name = names.at(row);
    if (name == focus) {
      focusItem = item;
      continue;
    }
    if (marked.contains(name))
      mark(ZPFM_SEL_OP_CTRL_CLICK, item);
  }
  // Ctrl-click twice preserves an unmarked focus without adding a mark.
  if (focusItem >= 0) {
    mark(ZPFM_SEL_OP_CTRL_CLICK, focusItem);
    if (!marked.contains(focus) && !(select && !alternative))
      mark(ZPFM_SEL_OP_CTRL_CLICK, focusItem);
  }
  if (rowCount() > 0 && columnCount() > 0)
    emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1),
                     {SelMarkedRole, SelOsRole, SelFocusRole});
  emit selectionChanged();
  return refused;
}
