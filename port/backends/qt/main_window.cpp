#include "main_window.h"
#include "commands/zpfm_command_gate.h"
#include "transfer/zpfm_transfer_target.h"
#include "display/zpfm_view.h"
#include "engine_error.h"
#include "engine_link.h"
#include "file_clipboard.h"
#include "folder_model.h"
#include "folder_view.h"
#include "layout_window.h"
#include "localisation.h"
#include "menu_bar.h"
#include "operation_worker.h"
#include "panel.h"
#include "plain_message.h"
#include "progress_dialog.h"
#include "start_panels.h"
#include "operations.h"
#include <QApplication>
#include <QDir>
#include <QDropEvent>
#include <QPointer>
#include <QKeySequence>
#include <QShortcut>

void zpfShareCatalogue(const ZpfEngineLink *link, const ZpfCatalogue *catalogue) {
  if (ZPF_HAS(link, language_install))
    ZPF_CALL(link, language_install)(catalogue);
  if (ZPF_HAS(link, system_error_text))
    zpfSystemErrorTextFn() = ZPF_CALL(link, system_error_text);
}

ZpfSavedLanguage zpfSavedLanguage(const ZpfEngineLink *link) {
  ZpfSavedLanguage saved;
  ZpfmSetting language{};
  std::string text;
  if (!ZPF_HAS(link, settings_get))
    return saved;
  saved.result = zpf_read_text(text, &language, ZPF_CALL(link, settings_get), "Lang", ZPFM_SETTING_STRING);
  if (saved.result == ZPFM_OK)
    saved.value = QByteArray(language.text);
  return saved;
}

void zpfLanguageWarning(const ZpfLocalisation &localisation, QWidget *parent) {
  const auto text = localisation.errorText(1);
  if (!text.isEmpty())
    zpfCritical(parent, localisation.errorText(0), text);
}

void zpfInstallFolderHooks() {
  ZpfFolderModel::levelLeaver = [](ZpfRoute *route, int64_t leaving) {
    return zpfLeaveArchiveLevels(route, leaving, QApplication::activeWindow());
  };
  ZpfFolderModel::openErrorShower = [](const QString &text) {
    zpfShowOpenErrors(QApplication::activeWindow(), text);
  };
}

void zpfUsePasswordSettings(const ZpfEngineLink *link) {
  if (link && ZPF_HAS(link, settings_get) && ZPF_HAS(link, settings_set))
    zpfPasswordSettings() = {ZPF_CALL(link, settings_get), ZPF_CALL(link, settings_set)};
}

ZpfMenuBar *zpfConnectPanels(ZpfLayoutWindow &window, const ZpfEngineLink *link, ZpfFolderModel &model,
                             ZpfPanel *panel, ZpfFolderModel &secondModel, ZpfPanel *second) {
  ZpfLayoutWindow *layout = &window;
  ZpfFolderModel *first = &model;
  ZpfFolderModel *other = &secondModel;
  zpfUsePasswordSettings(link);
  panel->setFocusProxy(panel->view());
  second->setFocusProxy(second->view());
  // Tab: the other panel's list; with one panel nothing (upstream's OnTab).
  const auto tab = [layout] {
    if (layout->twoPanels())
      layout->setCurrentPanel(1 - layout->currentPanel());
  };
  panel->view()->tabPressed = tab;
  second->view()->tabPressed = tab;
  // Alt+Up: the other panel opens this panel's folder, as a bookmark opens
  // (upstream's OnSetSameFolder: BindToPathAndRefresh); Alt+Left and
  // Alt+Right: the focused folder (OnSetSubFolder). With one panel nothing.
  const auto across = [layout, first, other](bool sub) {
    if (!layout->twoPanels())
      return;
    ZpfFolderModel *from = layout->currentPanel() == 0 ? first : other;
    ZpfFolderModel *to = from == first ? other : first;
    const QString here = from->folderPath();
    if (!sub && here.isEmpty())
      return;
    QString error;
    const bool opened = sub ? to->openSubFolderOf(*from, &error) : to->navigateNearest(here, &error);
    if (!opened && !error.isEmpty() && to->navigationResult() != ZPFM_ERR_ABORTED)
      zpfWarning(layout, QStringLiteral("7zpfm"), error);
  };
  panel->view()->otherPanelPressed = across;
  second->view()->otherPanelPressed = across;
  // Alt+F1 and Alt+F2: the left or right panel's path box, its list dropped
  // down; with one panel the panel shown (upstream's SetFocusToPath), from the
  // list and the box alike. Ctrl+L: the current panel's path box, as the
  // desktops take Alt+F1 and Alt+F2 for themselves (DIVERGENCES.md).
  const auto toPath = [layout, panel, second](int index, bool drop) {
    const int target = index < 0 || !layout->twoPanels() ? layout->currentPanel() : index;
    layout->setCurrentPanel(target);
    (target ? second : panel)->focusAddress(drop);
  };
  // Their keys are the core's table's (zpf_key_layout_row).
  ZpfKeyRow row{};
  for (int64_t i = 0; i < zpf_key_layout_count(); ++i) {
    if (zpf_key_layout_row(i, &row) != ZPFM_OK || !*row.key)
      continue;
    const QString symbol = QString::fromUtf8(row.symbol);
    const int index = symbol == "ZPF_PATH_LEFT" ? 0 : symbol == "ZPF_PATH_RIGHT" ? 1 : -1;
    if (index < 0 && symbol != "ZPF_PATH")
      continue;
    auto *key = new QShortcut(zpfHintKey(QString::fromUtf8(row.key)), layout);
    QObject::connect(key, &QShortcut::activated, layout, [toPath, index] { toPath(index, index >= 0); });
  }
  auto *menus = new ZpfMenuBar(layout, link, first, panel->view());
  for (auto *model : {first, other})
    QObject::connect(model, &ZpfFolderModel::historyFailed, menus, &ZpfMenuBar::placesFailure);
  // A folder the panels could not keep as they opened at start is said now
  // that the window has its menus.
  for (auto *model : {first, other})
    if (!model->historyFailure().isEmpty()) {
      menus->placesFailure(model->historyFailure());
      break;
    }
  window.activeChanged = [layout, menus, first, other, panel, second](int i) {
    menus->setActivePanel(i ? other : first, i ? second->view() : panel->view());
    layout->setFolderTitle((i ? other : first)->titleText());
  };
  for (auto *model : {first, other})
    QObject::connect(model, &ZpfFolderModel::folderChanged, layout, [layout, first, other, model] {
      if (model == (layout->currentPanel() ? other : first))
        layout->setFolderTitle(model->titleText());
    });
  ZpfProgressDialog::mainTitle = [shown = QPointer<ZpfLayoutWindow>(layout)](const QString &title) {
    if (shown)
      shown->setProgressTitle(title);
  };
  menus->setTransferPeer([layout, first, other]() -> ZpfFolderModel * {
    if (!layout->twoPanels())
      return nullptr;
    return layout->currentPanel() == 0 ? other : first;
  });
  window.setPanels(panel, second);
  // A drop outside the panels: the panel the core gives (zpf_transfer_drop_panel:
  // the focused one, or during a drag from one panel the other one, upstream's
  // TargetPanelIndex). A drop over a panel is the panel's: one it refuses,
  // which Qt hands on to the window, is refused (upstream's CDropTarget takes
  // the window only away from them).
  new ZpfWindowDrops(&window, [layout, panel, second](const QDropEvent *event) -> ZpfFolderView * {
    ZpfPanel *const panels[2] = {panel, second};
    const QPoint at = event->position().toPoint();
    for (auto *shown : panels)
      if (shown->isVisible() && QRect(shown->mapTo(layout, QPoint(0, 0)), shown->size()).contains(at))
        return nullptr;
    int64_t source = ZPF_DROP_NO_PANEL;
    for (int i = 0; i < 2; ++i)
      if (ZpfFileClipboard::dragSource(event) == panels[i]->view())
        source = i;
    const int64_t taker =
        zpf_transfer_drop_panel(layout->currentPanel() ? 1 : 0, source, layout->twoPanels() ? 1 : 0);
    return taker == 0 || taker == 1 ? panels[taker]->view() : nullptr;
  });
  panel->view()->loadOptions(link);
  second->view()->loadOptions(link);
  // 2 Panels: the panel it hides keeps nothing in Folders History until it is
  // shown again, and one shown the first time keeps its folder.
  menus->setPanelToggle(
      [layout, first, other] {
        layout->togglePanels();
        for (int i = 0; i < 2; ++i)
          (i ? other : first)->setShown(layout->twoPanels() || layout->currentPanel() == i);
      },
      [layout] { return layout->twoPanels(); });
  return menus;
}

void zpfLeaveLevelsAtClose(ZpfLayoutWindow &window, ZpfFolderModel *const models[2], bool *left) {
  window.closing = [&window, first = models[0], second = models[1], left] {
    for (ZpfFolderModel *m : {first, second})
      if (const int64_t r = m->leaveArchiveLevels(-1); r != ZPFM_OK) {
        zpfWarning(&window, QStringLiteral("7zpfm"), zpfEngineError(r));
        return false;
      }
    return *left = true;
  };
}

QString zpfRestoreListModes(const ZpfEngineLink *link, ZpfPanel *const panels[2]) {
  int64_t modes[2] = {ZPF_LIST_MODE_DETAILS, ZPF_LIST_MODE_DETAILS};
  const int64_t r = link && ZPF_HAS(link, settings_get)
                        ? zpf_list_modes_load(ZPF_CALL(link, settings_get), modes)
                        : ZPFM_OK;
  for (int i = 0; i < 2; ++i)
    if (panels[i] && panels[i]->view())
      panels[i]->view()->setListMode(ZpfFolderView::ListMode(modes[i]));
  // A mode that cannot be read is Details, and said (ZPF_SETTINGS_FAILED_PANEL).
  return r == ZPFM_OK ? QString()
                      : zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, "FM/ListMode", r);
}

void zpfSaveListModes(const ZpfEngineLink *link, ZpfPanel *const panels[2]) {
  if (!link || !ZPF_HAS(link, settings_set))
    return;
  int64_t modes[2] = {ZPF_LIST_MODE_DETAILS, ZPF_LIST_MODE_DETAILS};
  for (int i = 0; i < 2; ++i)
    if (panels[i] && panels[i]->view())
      modes[i] = panels[i]->view()->listMode();
  // As upstream's, list modes that cannot be saved do not stop 7zpfm closing.
  zpf_list_modes_save(ZPF_CALL(link, settings_set), modes);
}

QString zpfRestoreFlatView(const ZpfEngineLink *link, ZpfFolderModel *const models[2]) {
  ZpfFlatView settings[2] = {};
  const char *key = "FM/FlatViewArc0";
  const int64_t r = link && ZPF_HAS(link, settings_get)
                        ? zpf_flat_view_load(ZPF_CALL(link, settings_get), settings, &key)
                        : ZPFM_OK;
  for (int i = 0; i < 2; ++i)
    if (models[i])
      models[i]->setFlatArchive(settings[i].archive != 0);
  return r == ZPFM_OK ? QString() : zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, key, r);
}

void zpfSaveAtExit(const ZpfEngineLink *link, ZpfFolderModel *const models[2], ZpfPanel *const panels[2]) {
  zpfSavePanelPaths(link, {models[0]->restorePath(), models[1]->restorePath()});
  zpfSaveListModes(link, panels);
  zpfSaveFlatView(link, models);
  // Folders History too, as upstream's CApp::Save; as the others, a history
  // that cannot be saved does not stop 7zpfm closing.
  models[0]->saveHistory();
}
void zpfSaveFlatView(const ZpfEngineLink *link, ZpfFolderModel *const models[2]) {
  if (!link || !ZPF_HAS(link, settings_set))
    return;
  ZpfFlatView settings[2] = {};
  for (int i = 0; i < 2; ++i)
    if (models[i])
      settings[i].archive = models[i]->flatArchive() ? 1 : 0;
  // As list modes, a setting that cannot be saved does not stop 7zpfm closing.
  zpf_flat_view_save(ZPF_CALL(link, settings_set), settings);
}
