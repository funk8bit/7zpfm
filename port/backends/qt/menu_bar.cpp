#include "engine_error.h"
#include "plain_message.h"
#include "menu_bar.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "toolbar_icons.h"
#include "scratch_store.h"
#include "link/zpfm_link.h"
#include "sevenzip_menu.h"
#include "folder_model.h"
#include "folder_view.h"
#include "properties_dialog.h"
#include "benchmark_dialog.h"
#include "about_dialog.h"
#include "options_dialog.h"
#include "operations.h"
#include "file_clipboard.h"
#include "commands/zpfm_command_gate.h"
#include "display/zpfm_view.h"
#include "display/zpfm_display.h"
#include "column_spec.h"
#include <cerrno>
#include <cstring>
#include <memory>
#include <vector>
#include "localisation.h"
#include <QApplication>
#include <QMouseEvent>
#include <QClipboard>
#include "launch.h"
#include <QMainWindow>
#include <QToolBar>
#include <QMenuBar>
#include <QMenu>
#include <QAction>
#include <QActionGroup>
#include <QStatusBar>
#include "native_display.h"
#include <QKeyEvent>
#include <QInputDialog>
#include <QProgressDialog>
#include <QContextMenuEvent>

namespace {
// The Sort By rows and the columns they sort by (zpf_menu_own_row), in the
// model's ids.
const QHash<QString, int64_t> &sortCommands() {
  static const QHash<QString, int64_t> commands = [] {
    QHash<QString, int64_t> made;
    ZpfMenuOwnRow row{};
    for (int64_t i = 0; i < zpf_menu_own_count(); ++i)
      if (zpf_menu_own_row(i, &row) == ZPFM_OK && !std::strcmp(row.kind, "sort"))
        made.insert(QString::fromUtf8(row.symbol), zpf_column_public_property(row.id));
    return made;
  }();
  return commands;
}
// The keys of the core's table for symbol that the menu's hint does not
// name, of the rows with every flag of with, each also held with every
// combination of the modifiers its row allows (Ctrl+W with Shift, Alt or
// both).
QList<QKeySequence> tableKeys(const QString &symbol, int64_t with) {
  QList<QKeySequence> keys;
  ZpfKeyRow row{};
  for (int64_t i = 0; i < zpf_key_layout_count(); ++i) {
    if (zpf_key_layout_row(i, &row) != ZPFM_OK || !*row.key || symbol != row.symbol ||
        (row.flags & (ZPF_KEY_ROW_MENU | with)) != with)
      continue;
    const QKeyCombination key = zpfHintKey(QString::fromUtf8(row.key))[0];
    const auto also = zpfKeyModifiers(row.also);
    QList<Qt::KeyboardModifiers> held{Qt::NoModifier};
    for (const auto modifier : {Qt::ShiftModifier, Qt::ControlModifier, Qt::AltModifier})
      if (also & modifier)
        for (const auto &some : QList<Qt::KeyboardModifiers>(held))
          held.append(some | modifier);
    for (const auto &some : held)
      keys.append(QKeySequence(QKeyCombination(key.keyboardModifiers() | some, key.key())));
  }
  return keys;
}
// The engine capability a command's handler calls (zpfm_caps): one the
// engine link lacks leaves the command unwired.
int64_t requiredCapability(const QString &symbol) {
  static const QHash<QString, int64_t> table = {
      {"IDM_OPEN", ZPFM_CAP_LAUNCH},
      {"IDM_OPEN_OUTSIDE", ZPFM_CAP_LAUNCH},
      {"IDM_FILE_VIEW", ZPFM_CAP_LAUNCH},
      {"IDM_FILE_EDIT", ZPFM_CAP_LAUNCH},
      {"IDM_DIFF", ZPFM_CAP_LAUNCH},
      {"IDM_COPY_TO", ZPFM_CAP_TRANSFER},
      {"IDM_MOVE_TO", ZPFM_CAP_TRANSFER},
      {"IDM_EDIT_CUT", ZPFM_CAP_TRANSFER},
      {"IDM_EDIT_COPY", ZPFM_CAP_TRANSFER},
      {"IDM_EDIT_PASTE", ZPFM_CAP_TRANSFER},
      {"IDM_RENAME", ZPFM_CAP_MUTATE},
      {"IDM_DELETE", ZPFM_CAP_MUTATE},
      {"IDM_CREATE_FOLDER", ZPFM_CAP_MUTATE},
      {"IDM_CREATE_FILE", ZPFM_CAP_MUTATE},
      {"IDM_PROPERTIES", ZPFM_CAP_PROPERTIES},
      {"kMenuCmdID_Toolbar_Test", ZPFM_CAP_VERIFY},
      {"kMenuCmdID_Toolbar_Extract", ZPFM_CAP_VERIFY | ZPFM_CAP_TRANSFER},
      {"kMenuCmdID_Toolbar_Add", ZPFM_CAP_TRANSFER}};
  if (symbol.startsWith("IDM_CRC") || symbol.startsWith("IDM_SHA") || symbol == "IDM_HASH_ALL" ||
      symbol == "IDM_MD5" || symbol == "IDM_XXH64" || symbol == "IDM_BLAKE2SP")
    return ZPFM_CAP_VERIFY;
  return table.value(symbol, 0);
}
} // namespace
ZpfMenuBar::ZpfMenuBar(QMainWindow *window, const ZpfEngineLink *link, ZpfFolderModel *model,
                       ZpfFolderView *view)
    : QObject(window), window_(window), link_(link), model_(model), view_(view) {
  window->menuBar()->setNativeMenuBar(false);
  const QStringList modes = {"IDM_VIEW_LARGE_ICONS", "IDM_VIEW_SMALL_ICONS", "IDM_VIEW_LIST",
                             "IDM_VIEW_DETAILS"};
  QList<QMenu *> stack;
  // 7zpfm's own items after the row they follow (zpf_menu_own_row): Tree
  // view's after Details, with a view; the file clipboard's at the end of
  // Edit. Tree View is the view's mode action.
  std::function<void(QMenu *, const QString &)> placeOwn = [&](QMenu *menu, const QString &after) {
    ZpfMenuOwnRow own{};
    for (int64_t i = 0; i < zpf_menu_own_count(); ++i) {
      if (zpf_menu_own_row(i, &own) != ZPFM_OK || std::strcmp(own.kind, "item") || after != own.place)
        continue;
      const QString name = QString::fromUtf8(own.symbol);
      if (name.startsWith("ZPF_") && !view)
        continue;
      QAction *a = name == "ZPF_VIEW_TREE" ? view->modeActions()[ZpfFolderView::Tree] : new QAction(window);
      a->setText(zpfTr(own.label));
      if (*own.hint)
        a->setShortcuts(QList<QKeySequence>{zpfHintKey(QString::fromUtf8(own.hint))} + tableKeys(name, 0));
      a->setShortcutContext(Qt::WindowShortcut);
      a->setMenuRole(QAction::NoRole);
      a->setObjectName(name);
      menu->addAction(a);
      window->addAction(a);
      actions_[name] = a;
      placeOwn(menu, name);
    }
  };
  // Upstream's menu bar, as the core lays it out for every frontend.
  for (int64_t row = 0; row < zpf_menu_layout_count(); ++row) {
    ZpfMenuRow e{};
    zpf_menu_layout_row(row, &e);
    QString kind = e.kind, symbol = e.symbol;
    if (kind == "end") {
      stack.removeLast();
      continue;
    }
    if (kind == "popup") {
      auto *menu = new QMenu(zpfTr(e.label), window);
      menu->setObjectName(symbol);
      if (stack.isEmpty())
        window->menuBar()->addMenu(menu);
      else
        stack.last()->addMenu(menu);
      stack.append(menu);
      connect(menu, &QMenu::aboutToShow, this, &ZpfMenuBar::refresh);
      if (symbol == "IDM_VIEW_TIME_POPUP")
        menu->setToolTip(zpfTr("Time format"));
      if (symbol == "IDM_ADD_TO_FAVORITES")
        setFavorites_ = menu;
      if (symbol == "IDM_FAVORITES")
        favorites_ = menu;
      continue;
    }
    QAction *a;
    if (kind == "separator" || kind == "break") {
      a = stack.last()->addSeparator();
      a->setProperty("resourceBreak", kind == "break"); // Qt has no MENUBARBREAK; retain grouping.
      continue;
    }
    int mode = modes.indexOf(symbol);
    if (mode >= 0 && view) {
      a = view->modeActions()[mode]; // one shortcut owner, not a competing QAction
      a->setText(zpfTr(e.label));
      a->setShortcutContext(Qt::WindowShortcut);
      stack.last()->addAction(a);
      handlers_[symbol] = [this, mode] {
        view_->setListMode(ZpfFolderView::ListMode(mode));
      };
    } else {
      a = stack.last()->addAction(zpfTr(e.label));
      // The hint's key, and the window's keys it does not name (Exit's Ctrl+W
      // and Ctrl+Shift+W: upstream's PanelKey.cpp and CMyComboBoxEdit).
      a->setShortcuts(QList<QKeySequence>{zpfHintKey(QString::fromUtf8(e.hint))} +
                      tableKeys(symbol, ZPF_KEY_ROW_PATH_BOX));
      a->setShortcutContext(Qt::WindowShortcut);
      if (e.checked) {
        a->setCheckable(true);
        a->setChecked(true);
      }
      connect(a, &QAction::triggered, this, [this, symbol] {
        refresh(); // revalidate even for programmatic invocation
        if (actions_[symbol]->isEnabled() && handlers_.contains(symbol))
          handlers_[symbol]();
        else if (!actions_[symbol]->isEnabled())
          // Enabled as its key or the menu was taken, disabled now (another
          // program changed the archive): said as its key says it.
          refusedByKey(symbol);
        refresh();
      });
    }
    a->setMenuRole(QAction::NoRole);
    a->setObjectName(symbol);
    a->setProperty("resourceHint", QString::fromUtf8(e.hint));
    actions_[symbol] = a;
    window->addAction(a); // window-wide shortcuts, including when menus are closed
    placeOwn(stack.last(), symbol);
  }
  // Tree view, 7zpfm's own list mode (Ctrl+5), and its Expand All and
  // Collapse All for the focused folder, with no key (DIVERGENCES.md).
  if (view) {
    handlers_["ZPF_VIEW_TREE"] = [this] {
      view_->setListMode(ZpfFolderView::Tree);
    };
    for (const QString &name :
         {QStringLiteral("ZPF_TREE_EXPAND_ALL"), QStringLiteral("ZPF_TREE_COLLAPSE_ALL")}) {
      connect(actions_[name], &QAction::triggered, this, [this, name] {
        refresh();
        if (actions_[name]->isEnabled())
          handlers_[name]();
        refresh();
      });
      handlers_[name] = [this, expand = name == "ZPF_TREE_EXPAND_ALL"] {
        view_->changeTree(model_->focusRow(), expand, true);
      };
    }
  }
  buildContextMenu(window);
  wireProgramCommands(window, link);
  buildToolbars(window);
  buildTimeMenu(window);
  if (view && model) {
    wireFileMenu(view, link);
    wireViewMenu();
    wireEditMenu();
    connect(model, &ZpfFolderModel::folderChanged, this, &ZpfMenuBar::refresh);
    connect(model, &ZpfFolderModel::sortChanged, this, &ZpfMenuBar::refresh);
    // The view announces each selection change once, the model's included.
    connect(view, &ZpfFolderView::selectionSynced, this, &ZpfMenuBar::refresh);
  }
  // The two real IDR_ACCELERATOR1 entries also occur as hints in IDM_MENU.
  Q_ASSERT(action("IDM_HELP_CONTENTS")->shortcut() == QKeySequence("F1"));
  Q_ASSERT(action("IDM_FOLDERS_HISTORY")->shortcut() == QKeySequence("Alt+F12"));
  action("IDM_DIFF")->setVisible(zpfDiffConfigured(link_) > 0);
  buildClipboardActions();
  connect(QApplication::clipboard(), &QClipboard::dataChanged, this, &ZpfMenuBar::refresh);
  setupPlaces();
  refresh();
}
// The panel's context menu, and the 7-Zip entries of it and of the File menu.
void ZpfMenuBar::buildContextMenu(QMainWindow *window) {
  // As the core lays it out for every frontend (zpf_context_layout_row): the
  // 7-Zip entries, which sevenZip_ puts before the first command, the File
  // menu's commands without Exit, and in Tree view (refresh shows them only
  // there) the View menu's Expand All and Collapse All. Share QAction
  // instances: state, shortcuts and dispatch have exactly one owner.
  contextMenu_ = new QMenu(window);
  contextMenu_->setObjectName("ZpfPanelContextMenu");
  auto *fileMenu = window->findChild<QMenu *>("IDM_FILE");
  Q_ASSERT(fileMenu);
  for (int64_t i = 0; i < zpf_context_layout_count(); ++i) {
    ZpfContextRow row{};
    if (zpf_context_layout_row(i, &row) != ZPFM_OK)
      continue;
    const QString kind = QString::fromUtf8(row.kind), symbol = QString::fromUtf8(row.symbol);
    if (row.tree && !actions_.contains("ZPF_TREE_EXPAND_ALL"))
      continue;
    if (kind == "separator") {
      QAction *separator = contextMenu_->addSeparator();
      if (row.tree)
        treeContext_.append(separator);
    } else if (kind == "popup") {
      for (auto *a : fileMenu->actions())
        if (a->menu() && a->menu()->objectName() == symbol)
          contextMenu_->addAction(a);
    } else if (row.tree) {
      QAction *change = contextMenu_->addAction(actions_[symbol]->text());
      change->setObjectName(symbol + "_CONTEXT");
      connect(change, &QAction::triggered, actions_[symbol], &QAction::trigger);
      treeContext_.append(change);
    } else if (kind == "item" && actions_.contains(symbol))
      contextMenu_->addAction(actions_[symbol]);
  }
  connect(contextMenu_, &QMenu::aboutToShow, this, &ZpfMenuBar::refresh);
  sevenZip_ = new ZpfSevenZipActions(contextMenu_, link_, [this] { return model_; }, window_);
  // A drop that makes an archive opens Add to Archive, as the 7-Zip menu's Add.
  ZpfFileClipboard::addItems = [link = link_](QWidget *window, const QStringList &paths,
                                              const QString &archiveFolder,
                                              const ZpfDeleteAfter &deleteAfter) {
    zpfAddDrop(link, window, paths, archiveFolder, deleteAfter);
  };
  // 7zFM's File menu starts with the same 7-Zip entries (CreateFileMenu).
  fileSevenZip_ = new ZpfSevenZipActions(fileMenu, link_, [this] { return model_; }, window_);
}
// Exit, and the Tools and Help menus' commands, which need no panel.
void ZpfMenuBar::wireProgramCommands(QMainWindow *window, const ZpfEngineLink *link) {
  handlers_["IDCLOSE"] = [window] {
    window->close();
  };
  handlers_["IDM_ABOUT"] = [window] {
    ZpfAboutDialog dialog(window);
    dialog.exec();
  };
  handlers_["IDM_TEMP_DIR"] = [this, window] {
    // Open Outside : 7-Zip opens the item in the panel (DIVERGENCES.md),
    // which words its failure.
    zpfCacheDialog(
        window, model_ ? model_->panelOptions() : ZpfPanelOptions{},
        [](QWidget *parent, const QString &path) { zpfOpenOutsidePath(parent, path); },
        [this](const QString &path) {
          QString error;
          if (model_ && !model_->navigateNearest(path, &error) &&
              model_->navigationResult() != ZPFM_ERR_ABORTED)
            zpfWarning(window_, zpfTr("Delete Temporary Files"), error);
        });
  };
  handlers_["IDM_HELP_CONTENTS"] = [window] {
    zpfShowHelp(window);
  };
  if (link && ZPF_HAS(link, settings_get) && ZPF_HAS(link, settings_set)) {
    for (auto *panel : window->findChildren<ZpfFolderView *>())
      panel->loadOptions(link);
    handlers_["IDM_OPTIONS"] = [this] {
      ZpfOptionsDialog dialog(link_, window_);
      dialog.applied = [this] {
        for (auto *panel : window_->findChildren<ZpfFolderView *>())
          panel->loadOptions(link_);
      };
      dialog.exec();
      // Apply survives Cancel; refresh every panel even after rejected closure.
      for (auto *panel : window_->findChildren<ZpfFolderView *>())
        panel->loadOptions(link_);
    };
  }
  if (link && (link->caps & ZPFM_CAP_BENCHMARK))
    handlers_["IDM_BENCHMARK"] = [this] {
      ZpfBenchmarkDialog dialog(link_, window_);
      dialog.exec();
    };
}
// The Archive and Standard toolbars and the View menu's choices for them.
void ZpfMenuBar::buildToolbars(QMainWindow *window) {
  auto *testToolbar = new QToolBar(zpfTr("Archive"), window);
  testToolbar->setObjectName("ZpfArchiveToolbar");
  window->addToolBar(testToolbar);
  auto *standardToolbar = new QToolBar(zpfTr("Standard"), window);
  standardToolbar->setObjectName("ZpfStandardToolbar");
  window->addToolBar(standardToolbar);
  // The buttons and their words as the core lays them out for every
  // frontend: the Standard toolbar's are the File menu's commands.
  for (int64_t i = 0; i < zpf_toolbar_layout_count(); ++i) {
    ZpfToolbarRow row{};
    if (zpf_toolbar_layout_row(i, &row) != ZPFM_OK)
      continue;
    const QString symbol = QString::fromUtf8(row.symbol), words = zpfTr(row.words);
    if (row.toolbar == 1) {
      if (actions_.contains(symbol)) {
        standardToolbar->addAction(actions_[symbol]);
        actions_[symbol]->setIconText(words);
      }
      continue;
    }
    auto *a = testToolbar->addAction(words);
    a->setObjectName(symbol);
    actions_[symbol] = a;
    // The core's gate decides (refresh); Add and Extract act as upstream's
    // toolbar, on every item when none is selected.
    connect(a, &QAction::triggered, this, [this, a, symbol] {
      refresh();
      if (!a->isEnabled())
        return;
      // Test as the 7-Zip menu's Test runs it, with nothing refreshed after.
      if (symbol == "kMenuCmdID_Toolbar_Test") {
        zpfVerifyDialog(model_, "Test", window_);
        return;
      }
      // In an archive's view Extract is Copy To, as upstream's
      // CPanel::ExtractArchives.
      const int64_t kind = model_->providerKind();
      if (symbol == "kMenuCmdID_Toolbar_Extract" &&
          (kind == ZPFM_PROVIDER_ARCHIVE_ROOT || kind == ZPFM_PROVIDER_ARCHIVE_INSIDE))
        zpfTransferDialog(link_, model_, false, window_, false, transferPeer_ ? transferPeer_() : nullptr);
      else
        sevenZip_->invoke(symbol == "kMenuCmdID_Toolbar_Add" ? "add" : "extract", true);
      refresh();
    });
  }
  using ToolbarAction = zpfToolbar::Action;
  const ToolbarAction icons[] = {ToolbarAction::Add,  ToolbarAction::Extract, ToolbarAction::Test,
                                 ToolbarAction::Copy, ToolbarAction::Move,    ToolbarAction::Delete,
                                 ToolbarAction::Info};
  int iconIndex = 0;
  for (auto *bar : {testToolbar, standardToolbar})
    for (auto *a : bar->actions())
      a->setIcon(zpfToolbar::icon(icons[iconIndex++]));
  // FM/Toolbars in upstream's bits (zpf_toolbars_load): with nothing saved,
  // both toolbars with button text and small buttons; upstream's image sizes.
  // Read once, as upstream's ReadToolbar at start; a value that cannot be read
  // is the default, and said (nothing while the settings file cannot be read:
  // the startup warning says it).
  auto shown = std::make_shared<ZpfToolbars>(ZpfToolbars{1, 1, 0, 1});
  if (link_ && ZPF_HAS(link_, settings_get))
    if (const auto r = zpf_toolbars_load(ZPF_CALL(link_, settings_get), shown.get()); r != ZPFM_OK)
      if (const QString text =
              zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, "FM/Toolbars", r);
          !text.isEmpty())
        window_->statusBar()->showMessage(text);
  auto applyToolbars = [this, testToolbar, standardToolbar, shown] {
    const ZpfToolbars &bars = *shown;
    testToolbar->setVisible(bars.archive);
    standardToolbar->setVisible(bars.standard);
    for (auto *bar : {testToolbar, standardToolbar}) {
      bar->setMovable(false);
      bar->setFloatable(false);
      bar->setContextMenuPolicy(Qt::PreventContextMenu);
      bar->setIconSize(bars.large ? QSize(48, 48) : QSize(24, 24));
      bar->setToolButtonStyle(bars.text ? Qt::ToolButtonTextUnderIcon : Qt::ToolButtonIconOnly);
    }
    const char *ids[] = {"IDM_VIEW_ARCHIVE_TOOLBAR", "IDM_VIEW_STANDARD_TOOLBAR",
                         "IDM_VIEW_TOOLBARS_LARGE_BUTTONS", "IDM_VIEW_TOOLBARS_SHOW_BUTTONS_TEXT"};
    const int64_t on[] = {bars.archive, bars.standard, bars.large, bars.text};
    for (int i = 0; i < 4; ++i)
      if (actions_.contains(ids[i])) {
        actions_[ids[i]]->setCheckable(true);
        actions_[ids[i]]->setChecked(on[i] != 0);
      }
  };
  const char *toolbarIds[] = {"IDM_VIEW_ARCHIVE_TOOLBAR", "IDM_VIEW_STANDARD_TOOLBAR",
                              "IDM_VIEW_TOOLBARS_LARGE_BUTTONS", "IDM_VIEW_TOOLBARS_SHOW_BUTTONS_TEXT"};
  // Each change is made in memory and saved at once, as upstream's
  // SaveToolbarChanges: one that cannot be saved is kept until 7zpfm closes,
  // and said.
  if (link_ && ZPF_HAS(link_, settings_set))
    for (int i = 0; i < 4; ++i)
      handlers_[toolbarIds[i]] = [this, i, applyToolbars, shown] {
        int64_t *field[] = {&shown->archive, &shown->standard, &shown->large, &shown->text};
        *field[i] = !*field[i];
        if (const auto r = zpf_toolbars_save(ZPF_CALL(link_, settings_set), shown.get()); r != ZPFM_OK)
          window_->statusBar()->showMessage(
              zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "FM/Toolbars", r));
        applyToolbars();
      };
  applyToolbars();
}
// The View menu's Time submenu.
void ZpfMenuBar::buildTimeMenu(QMainWindow *window) {
  if (auto *time = window->findChild<QMenu *>("IDM_VIEW_TIME_POPUP")) {
    if (actions_.contains("IDM_VIEW_TIME"))
      actions_["IDM_VIEW_TIME"]->setVisible(false);
    auto *group = new QActionGroup(time);
    // As upstream's (MyLoadMenu.cpp): each level shows the current time, and
    // the submenu is titled with today's date (zpf_time_menu_text).
    const auto sample = [this](int64_t level) {
      const int64_t utc = model_ && model_->panelOptions().time_utc != 0 ? 1 : 0;
      return QString::fromUtf8(zpfSizedBytes(
          [&](char *out, int64_t capacity) { return zpf_time_menu_text(level, 0, utc, out, capacity); }));
    };
    time->setTitle(sample(0));
    // The core's rows: the levels in order, then UTC (zpf_menu_own_row).
    QAction *utc = nullptr;
    ZpfMenuOwnRow own{};
    for (int64_t row = 0; row < zpf_menu_own_count(); ++row) {
      if (zpf_menu_own_row(row, &own) != ZPFM_OK || time->objectName() != own.place)
        continue;
      if (!std::strcmp(own.kind, "utc")) {
        utc = time->addAction(QString::fromUtf8(own.label));
        continue;
      }
      const int i = int(own.id);
      auto *a = time->addAction(sample(i));
      group->addAction(a);
      a->setObjectName(QString("TimePrecision%1").arg(i));
      a->setCheckable(true);
      a->setChecked(model_ && i == model_->panelOptions().time_precision);
      a->setEnabled(link_ && ZPF_HAS(link_, settings_set));
      // The choice applies until 7zpfm closes, saved or not, as upstream keeps
      // it (zpf_time_format_choose); one that cannot be saved is said.
      connect(a, &QAction::triggered, this, [this, i, group] {
        if (const auto r = zpf_time_format_choose(ZPF_CALL(link_, settings_set), "FM/TimePrecision", i);
            r != ZPFM_OK)
          window_->statusBar()->showMessage(
              zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "FM/TimePrecision", r));
        for (auto *v : window_->findChildren<ZpfFolderView *>())
          v->loadOptions(link_);
        const int stored = model_ ? int(model_->panelOptions().time_precision) : -1;
        for (int j = 0; j < group->actions().size(); ++j)
          group->actions()[j]->setChecked(j == stored);
      });
    }
    if (!utc)
      return;
    utc->setObjectName("TimeUTC");
    utc->setCheckable(true);
    utc->setChecked(model_ && model_->panelOptions().time_utc != 0);
    utc->setEnabled(link_ && ZPF_HAS(link_, settings_set));
    // As upstream, the submenu is titled with today's date whenever the View
    // menu opens, not only when the submenu does.
    if (auto *viewMenu = window->findChild<QMenu *>("IDM_VIEW"))
      connect(viewMenu, &QMenu::aboutToShow, this, [time, sample] { time->setTitle(sample(0)); });
    connect(time, &QMenu::aboutToShow, this, [this, time, group, utc, sample] {
      time->setTitle(sample(0));
      utc->setChecked(model_ && model_->panelOptions().time_utc != 0);
      const int selected = model_ ? int(model_->panelOptions().time_precision) : -1;
      for (int i = 0; i < group->actions().size(); ++i) {
        group->actions()[i]->setText(sample(i));
        group->actions()[i]->setChecked(i == selected);
      }
    });
    connect(utc, &QAction::triggered, this, [this, utc] {
      if (const auto r =
              zpf_time_format_choose(ZPF_CALL(link_, settings_set), "FM/TimeUTC", utc->isChecked());
          r != ZPFM_OK)
        window_->statusBar()->showMessage(
            zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_DISPLAY, "FM/TimeUTC", r));
      for (auto *v : window_->findChildren<ZpfFolderView *>())
        v->loadOptions(link_);
      utc->setChecked(model_ && model_->panelOptions().time_utc != 0);
    });
  }
}
// The File menu's commands on the panel's items, and the list's keys
// (eventFilter), which run them too.
void ZpfMenuBar::wireFileMenu(ZpfFolderView *view, const ZpfEngineLink *link) {
  if (link && (link->caps & ZPFM_CAP_LAUNCH) && ZPF_HAS(link, launch_command)) {
    for (const auto &symbol : {QString("IDM_OPEN_INSIDE_ONE"), QString("IDM_OPEN_INSIDE_PARSER")})
      handlers_[symbol] = [this, symbol] {
        // On "..", the parent: a folder (OpenFocusedItemAsInternal).
        if (model_->parentFocused()) {
          if (view_)
            view_->navigateUp();
          return;
        }
        // A focused folder is entered, as Open Inside enters it; a focus,
        // name or folder that cannot be read opens nothing, said. With no
        // item focused nothing opens.
        int64_t read = ZPFM_OK;
        const int64_t focus = model_->selFocus(&read);
        if (read != ZPFM_OK) {
          zpfWarning(window_, zpfTr("Open failed"), zpfEngineError(read));
          return;
        }
        if (focus < 0)
          return;
        const bool folder = model_->itemIsFolder(focus, &read);
        const auto name = read == ZPFM_OK && !folder ? model_->itemName(focus, &read) : QString();
        if (read != ZPFM_OK) {
          zpfWarning(window_, zpfTr("Open failed"), zpfEngineError(read));
          return;
        }
        if (folder) {
          zpfLaunchSelection(link_, model_, ZpfOpenMode::Inside, window_);
          return;
        }
        QString error;
        // A cancel, and a file that is not an archive, say nothing, as
        // upstream's do; a password declined after one failed is
        // upstream's "Wrong password?" (zpf_open_failure_text).
        if (!model_->enterItem(name, false, symbol == "IDM_OPEN_INSIDE_ONE" ? "*" : "#", &error)) {
          // The route's open in the core's words; a refusal before or after
          // it in its own.
          const QString said =
              model_->navigationFailed().isEmpty()
                  ? error
                  : zpfCoreText(zpf_open_failure_text, ZPF_OPEN_STEP_NAVIGATE, int64_t(ZPFM_OPEN_INSIDE),
                                model_->navigationResult(), model_->navigationFailed().toUtf8().constData(),
                                model_->navigationDetail().toUtf8().constData());
          if (!said.isEmpty())
            zpfWarning(window_, zpfTr("Open failed"), said);
        }
      };
    handlers_["IDM_DIFF"] = [this] {
      ZpfFolderModel *other = nullptr;
      for (auto *panel : window_->findChildren<ZpfFolderView *>())
        if (panel != view_ && panel->isVisible())
          other = qobject_cast<ZpfFolderModel *>(panel->model());
      zpfDiffSelection(link_, model_, other, window_);
    };
    const QMap<QString, ZpfOpenMode> modes = {{"IDM_OPEN", ZpfOpenMode::Open},
                                              {"IDM_OPEN_INSIDE", ZpfOpenMode::Inside},
                                              {"IDM_OPEN_OUTSIDE", ZpfOpenMode::Outside},
                                              {"IDM_FILE_VIEW", ZpfOpenMode::View},
                                              {"IDM_FILE_EDIT", ZpfOpenMode::Edit}};
    for (auto it = modes.cbegin(); it != modes.cend(); ++it)
      handlers_[it.key()] = [this, mode = it.value()] {
        // "..", focused, goes up as the core's open plan says (zpf_open_plan:
        // Open while it is selected, whatever else is, Open Inside).
        if (view_ && model_->parentFocused() && (mode == ZpfOpenMode::Open || mode == ZpfOpenMode::Inside) &&
            zpf_open_plan("..", static_cast<int64_t>(mode),
                          model_->parentSelected() ? ZPF_OPEN_PARENT_SELECTED : ZPF_OPEN_PARENT,
                          1) == ZPF_OPEN_STEP_UP) {
          view_->navigateUp();
          return;
        }
        // Open Outside on "..", selected alone: the folder above, with the
        // system's program.
        if (view_ && model_->parentFocused() && model_->parentSelected() &&
            model_->selCount(ZPFM_SEL_OPERATED) == 0 &&
            zpf_open_plan("..", static_cast<int64_t>(mode), ZPF_OPEN_PARENT_SELECTED, 1) ==
                ZPF_OPEN_STEP_PARENT) {
          const QByteArray path = model_->folderPath().toUtf8();
          const QString above = QString::fromStdString(zpfSizedString([&](char *out, int64_t capacity) {
            return zpf_open_parent_folder(path.constData(), out, capacity);
          }));
          if (!above.isEmpty())
            zpfOpenOutsidePath(window_, above);
          return;
        }
        zpfLaunchSelection(link_, model_, mode, window_);
      };
    hookOpenRow(view);
  }
  if (link && (link->caps & ZPFM_CAP_VERIFY)) {
    // The CRC menu's items, by the label upstream gives each (resource.rc),
    // and their methods, from the core's one table.
    QMap<QString, QString> methods;
    for (int64_t row = 0; row < zpf_menu_layout_count(); ++row) {
      ZpfMenuRow e{};
      zpf_menu_layout_row(row, &e);
      const char *method = nullptr, *label = nullptr;
      for (int64_t i = 0; zpf_hash_method(i, &method, &label) == ZPFM_OK; ++i)
        if (!std::strcmp(e.kind, "item") && !std::strcmp(e.label, label))
          methods.insert(QString::fromUtf8(e.symbol), QString::fromUtf8(method));
    }
    for (auto it = methods.cbegin(); it != methods.cend(); ++it)
      handlers_[it.key()] = [this, method = it.value()] {
        auto utf8 = method.toUtf8();
        zpfVerifyDialog(model_, utf8.constData(), window_);
      };
  }
  if (link) {
    handlers_["IDM_SPLIT"] = [this] {
      zpfFilePartsDialog(link_, model_, true, window_, transferPeer_ ? transferPeer_() : nullptr);
    };
    handlers_["IDM_COMBINE"] = [this] {
      zpfFilePartsDialog(link_, model_, false, window_, transferPeer_ ? transferPeer_() : nullptr);
    };
  }
  if (link && (link->caps & ZPFM_CAP_TRANSFER)) {
    handlers_["IDM_COPY_TO"] = [this] {
      zpfTransferDialog(link_, model_, false, window_, false, transferPeer_ ? transferPeer_() : nullptr);
    };
    handlers_["IDM_MOVE_TO"] = [this] {
      zpfTransferDialog(link_, model_, true, window_, false, transferPeer_ ? transferPeer_() : nullptr);
    };
  }
  handlers_["IDM_COMMENT"] = [this] {
    changeComment();
  };
  if (link && (link->caps & ZPFM_CAP_MUTATE)) {
    const QStringList symbols = {"IDM_RENAME", "IDM_DELETE", "IDM_CREATE_FOLDER", "IDM_CREATE_FILE"};
    for (int op = 0; op < symbols.size(); ++op)
      handlers_[symbols[op]] = [this, op] {
        // As upstream's IDM_DELETE: Shift held as it is chosen (menu,
        // context menu or toolbar) deletes permanently.
        if (op == ZPFM_MUTATE_DELETE) {
          deleteSelection(QGuiApplication::keyboardModifiers().testFlag(Qt::ShiftModifier));
          return;
        }
        if (op == ZPFM_MUTATE_RENAME)
          editName(false);
        else
          mutateName(op);
      };
  }
  if (zpf_link_caps())
    handlers_["IDM_LINK"] = [this] {
      zpfLinkDialog(link_, model_, transferPeer_ ? transferPeer_() : nullptr, window_);
    };
  view->installEventFilter(this);
  view->viewport()->installEventFilter(this);
  if (link && (link->caps & ZPFM_CAP_PROPERTIES))
    handlers_["IDM_PROPERTIES"] = [this] {
      ZpfmProperties *snapshot = nullptr;
      int64_t result = model_->propertiesSnapshot(&snapshot);
      ZpfPropertyRows rows;
      if (result == ZPFM_OK) {
        int64_t count = ZPF_CALL(link_, properties_count)(snapshot);
        if (count < 0)
          result = count;
        for (int64_t i = 0; result == ZPFM_OK && i < count; ++i) {
          ZpfmPropertyRow row = {};
          result = ZPF_CALL(link_, properties_get)(snapshot, i, &row);
          if (result == ZPFM_OK)
            rows.append({QString::fromUtf8(row.name), QString::fromUtf8(row.value)});
        }
      }
      ZPF_CALL(link_, properties_close)(snapshot);
      // Each value as the window shows it, made before the window: the core
      // out of memory for one is said as a row that cannot be read is.
      QStringList shown;
      for (int i = 0; result == ZPFM_OK && i < rows.size(); ++i)
        shown << zpfPropertyDisplay(rows[i].second, &result);
      if (result != ZPFM_OK) {
        zpfWarning(window_, zpfTr("Properties"),
                   zpfTr("Cannot read properties: %1").arg(zpfEngineError(result)));
        return;
      }
      ZpfPropertiesDialog dialog(rows, window_, model_->panelOptions().single_click != 0, &shown);
      dialog.exec();
    };
}
// The View menu's commands on the panel.
void ZpfMenuBar::wireViewMenu() {
  handlers_["IDM_VIEW_REFRESH"] = [this] {
    QString error;
    if (!model_->refresh(&error))
      zpfWarning(window_, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
    view_->syncSelFromCore();
  };
  // Taken whether or not it can be saved; one that cannot is said in the
  // status line, as the other View menu choices.
  handlers_["IDM_VIEW_AUTO_REFRESH"] = [this] {
    QString error;
    if (!model_->setAutoRefresh(!model_->autoRefresh(), &error))
      window_->statusBar()->showMessage(error);
  };
  // The listing's window, once it has taken half a second, is the model's
  // (ListingWindow); its Cancel leaves the panel as it was, saying nothing.
  handlers_["IDM_VIEW_FLAT_VIEW"] = [this] {
    QString error;
    if (!model_->setFlatView(!model_->flatSetting(), &error) &&
        model_->navigationResult() != ZPFM_ERR_ABORTED && !error.isEmpty())
      zpfWarning(window_, zpfTr("Flat View"), error);
    view_->syncSelFromCore();
    refresh();
  };
  handlers_["IDM_OPEN_PARENT_FOLDER"] = [this] {
    view_->navigateUp();
  };
  // Upstream's root is its drives folder (OpenDrivesFolder); here Volumes.
  handlers_["IDM_OPEN_ROOT_FOLDER"] = [this] {
    QString error;
    if (!model_->navigateNearest(QString::fromUtf8(ZPFM_PATH_VOLUMES), &error) &&
        model_->navigationResult() != ZPFM_ERR_ABORTED)
      zpfWarning(window_, QStringLiteral("7zpfm"), error);
  };
  for (auto it = sortCommands().cbegin(); it != sortCommands().cend(); ++it) {
    handlers_[it.key()] = [this, id = it.value()] {
      QString error;
      if (!model_->resortTo(id, ZPFM_SORT_DEFAULT, ZPFM_SORT_RAW_AUTO, &error))
        zpfWarning(window_, zpfTr("Sort"), error);
      view_->syncSortIndicator();
      view_->scrollTo(view_->currentIndex());
    };
  }
}
// The Edit menu's selection commands.
void ZpfMenuBar::wireEditMenu() {
  for (const QString &symbol : {QString("IDM_SELECT_BY_TYPE"), QString("IDM_DESELECT_BY_TYPE")}) {
    handlers_[symbol] = [this, symbol] {
      QString error;
      if (!model_->selType(symbol == "IDM_SELECT_BY_TYPE", model_->panelOptions().alternative != 0, &error))
        zpfWarning(window_, zpfTr("Selection"), error);
      view_->syncSelFromCore();
    };
  }
  handlers_["IDM_SELECT_ALL"] = [this] {
    view_->selectAll();
  };
  handlers_["IDM_DESELECT_ALL"] = [this] {
    view_->clearSelection();
  };
  for (const QString &symbol : {QString("IDM_SELECT"), QString("IDM_DESELECT")}) {
    handlers_[symbol] = [this, symbol] {
      const bool select = symbol == "IDM_SELECT";
      QInputDialog dialog(window_);
      dialog.setObjectName("ZpfSelectMask");
      zpfSetWindowTitle(&dialog, select ? zpfTr("Select") : zpfTr("Deselect"));
      dialog.setLabelText(zpfTr("Mask:"));
      dialog.setComboBoxItems({"*"});
      dialog.setComboBoxEditable(true);
      dialog.setTextValue("*");
      if (dialog.exec() != QDialog::Accepted)
        return;
      const QString mask = dialog.textValue();
      QString error;
      if (!model_->selMask(mask, select, &error))
        zpfWarning(window_, zpfTr("Selection"), error);
      view_->syncSelFromCore();
    };
  }
  handlers_["IDM_INVERT_SELECTION"] = [this] {
    QString error;
    if (!model_->selApply(ZPFM_SEL_OP_INVERT, 0, &error))
      zpfWarning(window_, zpfTr("Selection"), error);
    view_->syncSelFromCore();
  };
}
void ZpfMenuBar::buildClipboardActions() {
  // The upstream retired Edit ids are intentionally not redefined as ABI commands.
  // Native file clipboard mapping has backend-owned actions and capability checks;
  // the items are the core's own rows, with upstream's Ctrl+Insert and
  // Shift+Insert from its key table.
  for (const QString &symbol :
       {QStringLiteral("IDM_EDIT_CUT"), QStringLiteral("IDM_EDIT_COPY"), QStringLiteral("IDM_EDIT_PASTE")})
    connect(actions_[symbol], &QAction::triggered, this, [this, symbol] {
      auto *files = ZpfFileClipboard::forView(view_);
      if (files) {
        if (symbol.endsWith("PASTE"))
          files->paste();
        else
          files->copy(symbol.endsWith("CUT"));
      }
      refresh();
    });
}
// Enter and a double-click on the list: Open, or why it cannot run, as its
// key says it.
void ZpfMenuBar::hookOpenRow(ZpfFolderView *view) {
  view->nameClicked = [this] { editName(true); };
  view->openRow = [this](int) {
    return !refusedByKey("IDM_OPEN") && zpfLaunchSelection(link_, model_, ZpfOpenMode::Open, window_);
  };
}
bool ZpfMenuBar::refusedByKey(const QString &symbol) {
  refresh();
  QAction *a = action(symbol);
  if (!a || a->isEnabled())
    return false;
  const Refusal refusal = refusals_.value(symbol);
  const QString said = refusal.reason < 0 ? refusal.failure
                                          : zpfCoreText(zpf_command_refusal_text, symbol.toUtf8().constData(),
                                                        refusal.reason, refusal.detail);
  if (!said.isEmpty())
    zpfWarning(window_, QStringLiteral("7zpfm"), said);
  return true;
}
// The menu's keys that upstream's keys refuse in a box (CheckBeforeUpdate;
// ZPF_KEY_ROW_REFUSAL), pressed on the list while their commands are
// disabled: a disabled action takes no key, which then reaches the list.
bool ZpfMenuBar::refusedKey(QKeyEvent *key) {
  ZpfKeyRow row{};
  if (!zpfKeyRow(key, &row) ||
      (row.flags & (ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_REFUSAL)) != (ZPF_KEY_ROW_MENU | ZPF_KEY_ROW_REFUSAL))
    return false;
  QAction *a = action(row.symbol);
  if (!a || a->isEnabled())
    return false;
  // Enabled since the last refresh: the key runs it.
  if (!refusedByKey(row.symbol))
    a->trigger();
  return true;
}

// Upstream's list keys that no shortcut takes (PanelKey.cpp OnKeyDown,
// Panel.cpp CMyListView), as the core's table names them: Create File,
// Open Root Folder by the character typed, Copy and Move to the same folder,
// Delete for good and the context menu; and Right Ctrl with a digit a
// bookmark (with Shift, set it), as Alt does. Qt's modifiers do not say which
// Control is down, so the right one is followed by its own key (the X keysym
// Control_R, or its key code). True when key is one of them.
bool ZpfMenuBar::listKey(QKeyEvent *key, bool press) {
  const auto mods = key->modifiers() & ~Qt::KeypadModifier;
  // A keypad digit with Alt or Ctrl is no bookmark's key and no view mode's:
  // upstream's are the top row's virtual keys '0' to '9'. Qt's shortcuts
  // would take it as one.
  if ((key->modifiers() & Qt::KeypadModifier) && key->key() >= Qt::Key_0 && key->key() <= Qt::Key_9 &&
      (mods & (Qt::AltModifier | Qt::ControlModifier)))
    return true;
  ZpfKeyRow row{};
  const int match = zpfKeyRow(key, &row);
  const QString symbol = match ? QString::fromUtf8(row.symbol) : QString();
  if (symbol == "IDM_CREATE_FILE" || symbol == "IDM_OPEN_ROOT_FOLDER") {
    if (press && !refusedByKey(symbol))
      action(symbol)->trigger();
    return true;
  }
  // As upstream's OnCopy(move, copyToSame): the Copy or Move dialog with the
  // focused item's name.
  if (symbol == "ZPF_COPY_SAME" || symbol == "ZPF_MOVE_SAME") {
    const bool move = symbol == "ZPF_MOVE_SAME";
    if (press && !refusedByKey(move ? "IDM_MOVE_TO" : "IDM_COPY_TO"))
      zpfTransferDialog(link_, model_, move, window_, true, transferPeer_ ? transferPeer_() : nullptr);
    return true;
  }
  if (symbol == "ZPF_PERMANENT_DELETE") {
    if (press)
      deleteSelection(true);
    return true;
  }
  if (symbol == "ZPF_CONTEXT_MENU") {
    if (press) {
      QContextMenuEvent context(QContextMenuEvent::Keyboard, QPoint(), QPoint(), key->modifiers());
      eventFilter(view_, &context);
    }
    return true;
  }
  if (rightControl_ && (mods & Qt::ControlModifier) && !(mods & Qt::AltModifier) &&
      !(key->modifiers() & Qt::KeypadModifier)) {
    // The top row's digits by key code (X key codes 10 to 19), whatever the
    // layout and Shift give, as upstream's virtual keys '0' to '9'.
    int digit = -1;
    const quint32 code = key->nativeScanCode();
    if (code >= 10 && code <= 19)
      digit = code == 19 ? 0 : int(code) - 9;
    else if (code == 0 && key->key() >= Qt::Key_0 && key->key() <= Qt::Key_9)
      digit = key->key() - Qt::Key_0;
    const auto &actions = (mods & Qt::ShiftModifier) ? bookmarkSetters_ : bookmarkOpeners_;
    if (digit >= 0 && digit < actions.size()) {
      if (press && actions[digit]->isEnabled())
        actions[digit]->trigger();
      return true;
    }
  }
  // A command's key held with modifiers its row allows (Ctrl+Alt+Delete, as
  // upstream's list ignores them), which no shortcut takes: its command, as
  // the key runs it. Enter, Up One Level and Select All are the list's own
  // (ZpfFolderView), and the Grey keys below.
  if (match == 2 && !QString(row.key).contains("Grey") &&
      !QStringList{"IDM_OPEN", "IDM_OPEN_PARENT_FOLDER", "IDM_SELECT_ALL"}.contains(symbol) &&
      action(symbol)) {
    if (press && !refusedByKey(symbol))
      action(symbol)->trigger();
    return true;
  }
  return false;
}

bool ZpfMenuBar::eventFilter(QObject *object, QEvent *event) {
  const bool list = view_ && (object == view_ || object == view_->viewport());
  // As upstream's list (Windows'), the context menu opens when the right
  // button is released, which leaves the button free to start a drag; Qt on
  // Linux asks for it as the button is pressed.
  if (list && event->type() == QEvent::MouseButtonPress)
    menuPending_ = false;
  if (list && event->type() == QEvent::ContextMenu &&
      static_cast<QContextMenuEvent *>(event)->reason() == QContextMenuEvent::Mouse &&
      (QGuiApplication::mouseButtons() & Qt::RightButton)) {
    menuPending_ = true;
    event->accept();
    return true;
  }
  if (list && event->type() == QEvent::MouseButtonRelease && menuPending_ &&
      static_cast<QMouseEvent *>(event)->button() == Qt::RightButton) {
    menuPending_ = false;
    // A right-button drag ends at its drop, with no menu here, though the
    // release can still reach the list once the drop is done (X11).
    auto *files = ZpfFileClipboard::forView(view_);
    if (files && files->rightDragged())
      return false;
    auto *mouse = static_cast<QMouseEvent *>(event);
    QContextMenuEvent context(QContextMenuEvent::Mouse, mouse->position().toPoint(),
                              mouse->globalPosition().toPoint(), mouse->modifiers());
    QApplication::sendEvent(object, &context);
    return false;
  }
  if (list && event->type() == QEvent::ContextMenu) {
    auto *context = static_cast<QContextMenuEvent *>(event);
    QPoint position = context->globalPos();
    if (context->reason() == QContextMenuEvent::Keyboard) {
      const auto rect = view_->visualRect(view_->currentIndex());
      position = view_->viewport()->mapToGlobal(rect.isValid() ? rect.center() : QPoint(0, 0));
    }
    refresh();
    // Shift held as the menu is asked for: upstream's extended verbs.
    sevenZip_->setExtended(context->modifiers() & Qt::ShiftModifier);
    contextMenu_->popup(position);
    event->accept();
    return true;
  }
  if (object == view_ && (event->type() == QEvent::KeyPress || event->type() == QEvent::KeyRelease) &&
      static_cast<QKeyEvent *>(event)->key() == Qt::Key_Control) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (key->nativeVirtualKey() == 0xffe4 /* XK_Control_R */ || key->nativeScanCode() == 105)
      rightControl_ = event->type() == QEvent::KeyPress;
  }
  if (object == view_ && event->type() == QEvent::FocusOut)
    rightControl_ = false;
  if (object == view_ && (event->type() == QEvent::KeyPress || event->type() == QEvent::ShortcutOverride)) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (event->type() == QEvent::KeyPress && refusedKey(key)) {
      event->accept();
      return true;
    }
    if (listKey(key, event->type() == QEvent::KeyPress)) {
      event->accept();
      return true;
    }
  }
  // Qt's shortcut map normalises keypad modifiers; preserve the upstream Grey-key
  // distinction explicitly instead of stealing ordinary + / - typing.
  if (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) {
    auto *key = static_cast<QKeyEvent *>(event);
    if (!(key->modifiers() & Qt::KeypadModifier) && event->type() == QEvent::ShortcutOverride &&
        (key->key() == Qt::Key_Plus || key->key() == Qt::Key_Minus || key->key() == Qt::Key_Asterisk)) {
      event->accept();
      return true; // ordinary typing must not activate Grey-key commands
    }
    // The Grey keys (the core's table): the numpad's.
    ZpfKeyRow row{};
    if ((key->modifiers() & Qt::KeypadModifier) && zpfKeyRow(key, &row) &&
        QString(row.key).contains("Grey")) {
      if (event->type() == QEvent::KeyPress) {
        refresh();
        if (action(row.symbol)->isEnabled())
          action(row.symbol)->trigger();
      }
      event->accept();
      return true;
    }
  }
  return QObject::eventFilter(object, event);
}
void ZpfMenuBar::setPanelToggle(std::function<void()> toggle, std::function<bool()> two) {
  handlers_["IDM_VIEW_TWO_PANELS"] = std::move(toggle);
  twoPanels_ = std::move(two);
  refresh();
}
void ZpfMenuBar::setActivePanel(ZpfFolderModel *model, ZpfFolderView *view) {
  if (view_ == view)
    return;
  // Only the connections made for the active panel: the window's own to the
  // menus (each panel's historyFailed, zpfConnectPanels) outlive a switch.
  disconnect(model_, &ZpfFolderModel::folderChanged, this, &ZpfMenuBar::refresh);
  disconnect(model_, &ZpfFolderModel::sortChanged, this, &ZpfMenuBar::refresh);
  disconnect(view_, &ZpfFolderView::selectionSynced, this, &ZpfMenuBar::refresh);
  view_->removeEventFilter(this);
  view_->viewport()->removeEventFilter(this);
  const QStringList modes = {"IDM_VIEW_LARGE_ICONS", "IDM_VIEW_SMALL_ICONS", "IDM_VIEW_LIST",
                             "IDM_VIEW_DETAILS", "ZPF_VIEW_TREE"};
  for (int i = 0; i < modes.size(); ++i) {
    auto *old = actions_.value(modes[i]), *next = view->modeActions().value(i);
    if (!old || !next)
      continue;
    next->setText(old->text());
    next->setObjectName(old->objectName());
    next->setProperty("resourceHint", old->property("resourceHint"));
    next->setShortcutContext(Qt::WindowShortcut);
    for (auto *menu : window_->findChildren<QMenu *>())
      if (menu->actions().contains(old)) {
        menu->insertAction(old, next);
        menu->removeAction(old);
      }
    old->setShortcutContext(Qt::WidgetWithChildrenShortcut);
    window_->removeAction(old);
    window_->addAction(next);
    actions_[modes[i]] = next;
  }
  model_ = model;
  view_ = view;
  view->installEventFilter(this);
  view->viewport()->installEventFilter(this);
  if (link_ && (link_->caps & ZPFM_CAP_LAUNCH))
    hookOpenRow(view);
  connect(model, &ZpfFolderModel::folderChanged, this, &ZpfMenuBar::refresh);
  connect(model, &ZpfFolderModel::sortChanged, this, &ZpfMenuBar::refresh);
  connect(view, &ZpfFolderView::selectionSynced, this, &ZpfMenuBar::refresh);
  refresh();
}
void ZpfMenuBar::refresh() {
  auto *files = view_ ? ZpfFileClipboard::forView(view_) : nullptr;
  // Whether each command can run here, and why not, as the core decides it
  // for every frontend, asked for the whole menu bar at once so the folder
  // and the archive's state are read once; only whether a handler is
  // installed, Diff is configured and the clipboard holds files are this
  // frontend's to say.
  QHash<QString, int> asked;
  std::vector<QByteArray> names;
  std::vector<int64_t> flags;
  // Diff's setting that could not be read says neither: the item and the
  // gates stay as the last read left them, and Diff says why when it runs.
  const int64_t configured = zpfDiffConfigured(link_);
  const bool diff = configured < 0 ? action("IDM_DIFF")->isVisible() : configured > 0;
  if (model_ && link_ && (link_->caps & ZPFM_CAP_COMMANDS)) {
    const bool archive = model_->providerKind() == ZPFM_PROVIDER_ARCHIVE_ROOT ||
                         model_->providerKind() == ZPFM_PROVIDER_ARCHIVE_INSIDE;
    const int64_t common = (diff ? ZPFM_CMD_DIFF_CONFIGURED : 0) |
                           (files && files->clipboardFiles() ? ZPFM_CMD_CLIPBOARD_FILES : 0);
    for (auto it = actions_.cbegin(); it != actions_.cend(); ++it) {
      const QString &symbol = it.key();
      // Exit, and Tree view's commands, which are this frontend's to say.
      if (symbol == "IDCLOSE" || symbol.startsWith("ZPF_"))
        continue;
      const bool clipboard =
          symbol == "IDM_EDIT_CUT" || symbol == "IDM_EDIT_COPY" || symbol == "IDM_EDIT_PASTE";
      // A handler is wired only while the engine it calls has the capability;
      // an archive's Create Folder and Comment run on its retained view.
      const bool wired =
          (handlers_.contains(symbol) || (clipboard && files) || symbol.startsWith("kMenuCmdID_Toolbar_")) &&
          (link_->caps & requiredCapability(symbol)) == requiredCapability(symbol) &&
          !(archive && !model_->operationIdentity() &&
            (symbol == "IDM_CREATE_FOLDER" || symbol == "IDM_COMMENT"));
      asked.insert(symbol, int(names.size()));
      names.push_back(symbol.toUtf8());
      flags.push_back(common | (wired ? ZPFM_CMD_WIRED : 0));
    }
  }
  std::vector<const char *> symbols;
  for (const auto &name : names)
    symbols.push_back(name.constData());
  std::vector<int64_t> results(names.size(), ZPFM_ERR_INVALID_ARG), reasons(names.size(), 2),
      details(names.size(), 0);
  const int64_t all = names.empty()
                          ? ZPFM_OK
                          : model_->commandGates(int64_t(names.size()), symbols.data(), flags.data(),
                                                 results.data(), reasons.data(), details.data());
  for (auto it = actions_.cbegin(); it != actions_.cend(); ++it) {
    const QString symbol = it.key();
    QAction *a = it.value();
    bool enabled = symbol == "IDCLOSE";
    const QString unsupported = zpfTr("Operation is not supported.");
    QString why = unsupported;
    const bool clipboard =
        symbol == "IDM_EDIT_CUT" || symbol == "IDM_EDIT_COPY" || symbol == "IDM_EDIT_PASTE";
    if (const auto slot = asked.constFind(symbol); slot != asked.cend()) {
      const auto i = size_t(*slot);
      const int64_t r = all != ZPFM_OK ? all : results[i];
      enabled = r == ZPFM_OK && reasons[i] == 0;
      why = r == ZPFM_OK ? zpfCoreText(zpf_command_gate_text, reasons[i], details[i]) : zpfEngineError(r);
      refusals_[symbol] = r == ZPFM_OK ? Refusal{reasons[i], details[i], {}} : Refusal{-1, 0, why};
    }
    // A clipboard operation in progress holds the clipboard.
    if (clipboard && files && files->busy())
      enabled = false;
    if (symbol == "IDM_DIFF")
      a->setVisible(diff);
    if (symbol == "IDM_VIEW_REFRESH")
      enabled = model_ && model_->isOpen();
    if (symbol == "IDM_VIEW_AUTO_REFRESH") {
      enabled = model_ && link_ && ZPF_HAS(link_, settings_set);
      a->setCheckable(true);
      a->setChecked(model_ && model_->autoRefresh());
    }
    if (symbol == "IDM_VIEW_FLAT_VIEW") {
      // In Volumes too, where it sets the disk setting, as upstream's drives
      // folder keeps the mode; not in Tree view, where it does not apply (its
      // setting kept). In an archive whatever its identity says, as
      // upstream's and GTK's: one changed since it was listed is listed again
      // as it now is, as Refresh lists it.
      enabled = model_ && model_->isOpen() && !model_->treeView();
      a->setCheckable(true);
      a->setChecked(model_ && model_->flatSetting());
    }
    if (symbol == "IDM_OPEN_PARENT_FOLDER" && model_ && !model_->hasParent())
      enabled = false;
    // Tree view, a fifth list mode, while a folder shows, as the core gates
    // the four.
    if (symbol == "ZPF_VIEW_TREE")
      enabled = view_ && model_ && model_->isOpen();
    // Expand All and Collapse All: the focused folder, one that expands.
    if (symbol == "ZPF_TREE_EXPAND_ALL" || symbol == "ZPF_TREE_COLLAPSE_ALL") {
      const int focus = model_ && model_->treeShown() ? model_->focusRow() : -1;
      enabled = focus >= 0 && (model_->data(model_->index(focus, 0), ZpfFolderModel::TreeFlagsRole).toInt() &
                               int(ZPF_TREE_EXPANDABLE));
    }
    if (sortCommands().contains(symbol)) {
      enabled = enabled && model_ && model_->canSort(sortCommands().value(symbol));
      a->setCheckable(true);
      a->setChecked(model_ && model_->sortId() == sortCommands().value(symbol));
      why = unsupported;
    }
    if (symbol == "IDM_SELECT_BY_TYPE" || symbol == "IDM_DESELECT_BY_TYPE") {
      enabled = enabled && model_ && model_->selTypeAvailable();
      why = unsupported;
    }
    if ((symbol == "IDM_SELECT" || symbol == "IDM_DESELECT" || symbol == "IDM_SELECT_ALL" ||
         symbol == "IDM_DESELECT_ALL" || symbol == "IDM_INVERT_SELECTION") &&
        model_ && !model_->selAvailable())
      enabled = false;
    if (symbol == "IDM_PROPERTIES" && (!model_ || !model_->propertiesAvailable())) {
      enabled = false;
      why = unsupported;
    }
    if (symbol == "IDM_FOLDERS_HISTORY" && (!model_ || !model_->placesAvailable())) {
      enabled = false;
      why = unsupported;
    }
    if (symbol == "IDM_VIEW_TWO_PANELS" && twoPanels_) {
      enabled = true;
      a->setCheckable(true);
      a->setChecked(twoPanels_());
    }
    if (symbol == "IDM_ABOUT")
      enabled = true; // local, available even without an open folder/engine
    a->setEnabled(enabled);
    a->setToolTip(enabled ? QString() : why);
    a->setStatusTip(a->toolTip());
  }
  // The context menu's Tree view entries: shown in Tree view only, as the
  // View menu's say.
  for (int i = 0; i < treeContext_.size(); ++i) {
    treeContext_[i]->setVisible(model_ && model_->treeShown());
    if (i > 0)
      treeContext_[i]->setEnabled(
          actions_[i == 1 ? "ZPF_TREE_EXPAND_ALL" : "ZPF_TREE_COLLAPSE_ALL"]->isEnabled());
  }
  refreshPlaces();
}
