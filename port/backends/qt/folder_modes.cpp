// ZpfFolderModel (folder_model.h): Flat View and Tree view.
#include "folder_model.h"
#include "engine_error.h"
#include "localisation.h"

// The marks and focus a mode change keeps (zpf_display_save) copy every item's
// name: sized by the folder, so out of memory refuses the change with its
// reason and 7zpfm goes on, as Refresh's.

bool ZpfFolderModel::flatSetting() const {
  ZpfFlatView settings = flatSettings_;
  return zpf_flat_view(nativeIdentities() ? route_ : nullptr, &settings, ZPF_FLAT_VIEW_SETTING) == 1;
}

bool ZpfFolderModel::setFlatView(bool enabled, QString *error, int64_t (*cancel)(void *), void *opaque) {
  // Each attempt has its own result, a refusal before the listing too: only
  // this attempt's cancel (ZPFM_ERR_ABORTED) says nothing.
  const auto refuse = [&](int64_t result, const QString &why) {
    navigation_result_ = result;
    if (error && !why.isEmpty())
      *error = why;
    return false;
  };
  navigation_result_ = ZPFM_OK;
  if (inspection() && !operationIdentity())
    return refuse(ZPFM_ERR_NOT_SUPPORTED,
                  zpfTr("Flat view requires a retained archive identity for this context."));
  const auto path = folderPath();
  if (path.isEmpty())
    return refuse(ZPFM_ERR_INVALID_ARG, {});
  // The setting where the panel is: the archive one in an archive, else the
  // disk one (upstream's ChangeFlatMode).
  ZpfFlatView next = flatSettings_;
  if (flatSetting() != enabled)
    zpf_flat_view(nativeIdentities() ? route_ : nullptr, &next, ZPF_FLAT_VIEW_TOGGLE);
  // Volumes lists nothing flat: the setting is kept for the folders on disk.
  if (providerKind() == ZPFM_PROVIDER_VOLUMES) {
    flatSettings_ = next;
    return true;
  }
  if (cancel && cancel(opaque))
    return refuse(ZPFM_ERR_ABORTED, zpfTr("Cancelled"));
  if (refreshing_)
    return refuse(ZPFM_ERR_NOT_SUPPORTED, zpfTr("This panel is already opening a folder."));
  refreshing_ = true;
  const bool previous = flat_;
  const ZpfFlatView previousSettings = flatSettings_;
  flat_ = enabled;
  flatSettings_ = next;
  flatCancel_ = cancel;
  flatCancelData_ = opaque;
  ZpfDisplayState *state = nullptr;
  const int64_t saved = nativeIdentities() ? zpf_display_save(folder_, &state) : ZPFM_OK;
  if (saved != ZPFM_OK)
    refuse(saved, zpfEngineError(saved));
  const bool ok =
      saved == ZPFM_OK && go(routeRequest(ZPF_ROUTE_GO_REFRESH, {}, {}, 0, false), path, error, state);
  zpf_display_state_free(state);
  flatCancel_ = nullptr;
  flatCancelData_ = nullptr;
  if (!ok) {
    flat_ = previous;
    flatSettings_ = previousSettings;
  }
  refreshing_ = false;
  rebuildWatches();
  return ok;
}

// Tree view, as setFlatView: the folder listed again in the mode, its marks
// and focus kept, or the mode as it was with the reason.
bool ZpfFolderModel::setTreeView(bool on, QString *error) {
  // Each attempt has its own result, as setFlatView's.
  navigation_result_ = ZPFM_OK;
  if (on == treeMode_)
    return true;
  // Nothing shown yet (the mode read at start), or an injected engine's
  // folder, which lists no tree: only the mode changes.
  if (!isOpen() || !nativeIdentities()) {
    treeMode_ = on;
    return true;
  }
  if (refreshing_ || navigating_) {
    navigation_result_ = ZPFM_ERR_NOT_SUPPORTED;
    if (error)
      *error = zpfTr("This panel is already opening a folder.");
    return false;
  }
  refreshing_ = true;
  treeMode_ = on;
  ZpfDisplayState *state = nullptr;
  const int64_t saved = zpf_display_save(folder_, &state);
  if (saved != ZPFM_OK) {
    navigation_result_ = saved;
    if (error)
      *error = zpfEngineError(saved);
  }
  const bool ok = saved == ZPFM_OK &&
                  go(routeRequest(ZPF_ROUTE_GO_REFRESH, {}, {}, 0, false), folderPath(), error, state);
  zpf_display_state_free(state);
  if (!ok)
    treeMode_ = !on;
  refreshing_ = false;
  rebuildWatches();
  return ok;
}

int64_t ZpfFolderModel::treeItem(int64_t item, ZpfTreeItem *out) const {
  *out = {};
  out->struct_size = sizeof *out;
  if (!folder_ || !treeShown_)
    return ZPFM_ERR_NOT_SUPPORTED;
  return zpf_tree_item(folder_, item, out);
}

// The folder changed in place: its rows are read again, the selection
// projected, and the expanded folders watched.
void ZpfFolderModel::treeChanged() {
  QVector<int64_t> vec;
  int64_t num = 0;
  QString why;
  // Rows that cannot be read again are not shown as they were: an item's
  // index moves when a folder above it expands. None is shown, and the panel
  // says why until a change or Refresh reads them again.
  displayWarning_.clear();
  if (!readVector(folder_, &vec, &num, &why)) {
    vec.clear();
    num = 0;
    displayWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, why);
  }
  if (vec == order_ && num == num_items_) {
    // A move, or a folder that holds nothing: only the indicators change.
    if (rowCount() > 0 && columnCount() > 0)
      emit dataChanged(index(0, 0), index(rowCount() - 1, columnCount() - 1));
  } else {
    beginResetModel();
    order_ = vec;
    num_items_ = num;
    endResetModel();
  }
  emit selectionChanged();
  rebuildWatches();
  emit refreshStateChanged();
}

int64_t ZpfFolderModel::treeChange(int64_t item, bool expand, bool all, int64_t (*cancel)(void *),
                                   void *opaque) {
  if (!folder_ || !treeShown_ || !tree_ || refreshing_ || navigating_)
    return ZPFM_ERR_NOT_SUPPORTED;
  const int64_t how = all ? ZPF_TREE_ALL : ZPF_TREE_ONE;
  refreshing_ = true;
  const int64_t r = expand ? zpf_tree_expand(tree_, folder_, item, how, cancel, opaque)
                           : zpf_tree_collapse(tree_, folder_, item, how);
  refreshing_ = false;
  if (r == ZPFM_OK)
    treeChanged();
  return r;
}

int64_t ZpfFolderModel::treeKey(int64_t key, int64_t modifiers, const ZpfListGeometry &geometry,
                                int64_t *showRow, int64_t (*cancel)(void *), void *opaque) {
  *showRow = -1;
  if (!folder_ || !treeShown_ || !tree_ || refreshing_ || navigating_)
    return ZPFM_ERR_NOT_SUPPORTED;
  refreshing_ = true;
  const int64_t r = zpf_tree_key(tree_, folder_, key, modifiers, &geometry, showRow, cancel, opaque);
  refreshing_ = false;
  if (r == ZPFM_OK)
    treeChanged();
  return r;
}

int64_t ZpfFolderModel::treeQuestion(const char *symbol, int64_t *result) const {
  int64_t hidden = 0;
  *result = folder_ && treeShown_ ? zpf_tree_question(folder_, symbol, &hidden) : ZPFM_OK;
  return *result == ZPFM_OK ? hidden : 0;
}
