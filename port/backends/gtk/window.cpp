#include "window.h"

#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "os_names.h"
#include "panel.h"
#include "progress_window.h"
#include "../../abi/display/zpfm_view.h"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../../abi/places/zpfm_places.h"
#include "../../core/os/fatal_exit.hpp"

#include <algorithm>
#include <climits>

namespace {
ZpfExtractSettingsGet getter(const ZpfEngineLink *link) {
  return link && ZPF_HAS(link, settings_get) ? ZPF_CALL(link, settings_get) : nullptr;
}
ZpfExtractSettingsSet setter(const ZpfEngineLink *link) {
  return link && ZPF_HAS(link, settings_set) ? ZPF_CALL(link, settings_set) : nullptr;
}
} // namespace

ZpfGtkWindow::ZpfGtkWindow(GtkWindow *window, const ZpfEngineLink *link, ZpfmCtx *ctx)
    : window_(window), link_(link) {
  zpfSetWindowTitle(window_, "7zpfm");
  // The password question keeps its Show password in the link's settings.
  zpfPasswordSettings() = {getter(link_), setter(link_)};
  // The default layout when it cannot be read; the start says why.
  layout_.panels = 1;
  layoutRead_ =
      link_ && ZPF_HAS(link_, layout_load) ? ZPF_CALL(link_, layout_load)(&layout_) : ZPFM_ERR_NOT_SUPPORTED;
  int width = 900, height = 520;
  if (layout_.position_defined) {
    const int64_t w = layout_.right - layout_.left, h = layout_.bottom - layout_.top;
    // A negative or overflowed size keeps the default, as Qt's.
    if (w > 0 && h > 0 && w <= INT_MAX && h <= INT_MAX) {
      width = int(w);
      height = int(h);
    }
    if (layout_.maximized)
      gtk_window_maximize(window_);
  }
  gtk_window_set_default_size(window_, width, height);
  if (!layout_.panels_defined)
    layout_.splitter = (width - 4) / 2;
  panels_[0] = std::make_unique<ZpfGtkPanel>(link, ctx);
  panels_[1] = std::make_unique<ZpfGtkPanel>(link, ctx);
  // Each panel in its list mode; one that cannot be read is Details, said
  // once the panels are open (ZPF_SETTINGS_FAILED_PANEL).
  int64_t modes[2] = {ZPF_LIST_MODE_DETAILS, ZPF_LIST_MODE_DETAILS};
  const int64_t read = getter(link_) ? zpf_list_modes_load(getter(link_), modes) : ZPFM_OK;
  for (int i = 0; i < 2; ++i)
    panels_[i]->setListMode(modes[i]);
  if (read != ZPFM_OK)
    modesWarning_ = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, "FM/ListMode", read);
  // Each panel's Flat View setting for archives, kept from the last run
  // (zpf_flat_view_load); the disk's starts off, as upstream's. One that
  // cannot be read is said as the list modes are, unless they are.
  ZpfFlatView flat[2] = {};
  const char *key = "FM/FlatViewArc0";
  const int64_t flatRead = getter(link_) ? zpf_flat_view_load(getter(link_), flat, &key) : ZPFM_OK;
  for (int i = 0; i < 2; ++i)
    panels_[i]->setFlatArchive(flat[i].archive != 0);
  if (flatRead != ZPFM_OK && modesWarning_.empty())
    modesWarning_ = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, key, flatRead);
  paned_ = gtk_paned_new(GTK_ORIENTATION_HORIZONTAL);
  gtk_widget_set_name(paned_, "panels");
  gtk_widget_set_vexpand(paned_, TRUE);
  gtk_paned_set_start_child(GTK_PANED(paned_), panels_[0]->widget());
  gtk_paned_set_end_child(GTK_PANED(paned_), panels_[1]->widget());
  gtk_paned_set_shrink_start_child(GTK_PANED(paned_), FALSE);
  gtk_paned_set_shrink_end_child(GTK_PANED(paned_), FALSE);
  g_signal_connect(paned_, "notify::position", G_CALLBACK(moved), this);
  // The current panel follows the focus, before the commands ask for it.
  focus_ = g_signal_connect(window_, "notify::focus-widget", G_CALLBACK(focused), this);
  menus_ = std::make_unique<ZpfGtkMenuBar>(window_, link, panel(currentPanel()), panel(1 - currentPanel()));
  GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  gtk_box_append(GTK_BOX(box), menus_->bar());
  gtk_box_append(GTK_BOX(box), menus_->toolbars());
  gtk_box_append(GTK_BOX(box), paned_);
  gtk_window_set_child(window_, box);
  g_signal_connect(window_, "close-request", G_CALLBACK(closing), this);
  // 2 Panels: the panel it hides keeps nothing in Folders History until it
  // is shown again, and one shown the first time keeps its folder.
  menus_->setPanelToggle([this] { togglePanels(); }, [this] { return twoPanels(); });
  // Tab: the other panel's list; with one panel nothing (upstream's OnTab).
  menus_->setHandler("ZPF_SWITCH_PANEL", [this] {
    if (twoPanels())
      setCurrentPanel(1 - currentPanel());
  });
  // Alt+Up: the other panel opens this panel's folder, as a bookmark opens
  // (upstream's OnSetSameFolder); Alt+Left and Alt+Right: the focused folder
  // (OnSetSubFolder). With one panel nothing.
  const auto across = [this](bool sub) {
    if (!twoPanels())
      return;
    ZpfGtkPanel *from = panel(currentPanel()), *to = panel(1 - currentPanel());
    const std::string here = from->path();
    if (!sub && here.empty())
      return;
    std::string error;
    int64_t result = ZPFM_OK;
    const bool opened = sub ? to->openSubFolderOf(*from, &error)
                            : to->openPath(here, ZPF_NAVIGATION_NEAREST, &error, &result);
    if (!opened && !error.empty() && result != ZPFM_ERR_ABORTED)
      zpfBox(window_, "7zpfm", error);
    menus_->refresh();
  };
  menus_->setHandler("ZPF_SAME_FOLDER", [across] { across(false); });
  menus_->setHandler("ZPF_SUB_FOLDER", [across] { across(true); });
  // Alt+F1 and Alt+F2: the left or right panel's path box, its list dropped
  // down; with one panel the panel shown (upstream's SetFocusToPath). Ctrl+L:
  // the current panel's, as the desktops take Alt+F1 and Alt+F2 for
  // themselves (DIVERGENCES.md).
  const auto toPath = [this](int index, bool drop) {
    const int target = index < 0 || !twoPanels() ? currentPanel() : index;
    setCurrentPanel(target);
    panel(target)->focusAddress(drop);
  };
  menus_->setHandler("ZPF_PATH_LEFT", [toPath] { toPath(0, true); });
  menus_->setHandler("ZPF_PATH_RIGHT", [toPath] { toPath(1, true); });
  menus_->setHandler("ZPF_PATH", [toPath] { toPath(-1, false); });
  applyPanels();
  for (const auto &each : panels_)
    each->listed = [this] {
      showTitle();
    };
  ZpfGtkProgress::mainTitle = [this](const std::string &title) {
    progressTitle_ = title;
    showTitle();
  };
  // The current panel's list has the focus as the window shows, not what GTK
  // would focus first.
  gtk_window_set_focus(window_, panel(currentPanel())->list());
}

// GTK destroys a window once (gtk_window_destroy does nothing after Exit
// closed it); the window goes before its commands, as the application's ends.
ZpfGtkWindow::~ZpfGtkWindow() {
  g_signal_handler_disconnect(window_, focus_);
  ZpfGtkProgress::mainTitle = nullptr;
  gtk_window_destroy(window_);
  menus_.reset();
  panels_[0].reset();
  panels_[1].reset();
}

void ZpfGtkWindow::focused(GObject *, GParamSpec *, gpointer data) {
  zpfBarrier([&] {
    auto &w = *static_cast<ZpfGtkWindow *>(data);
    GtkWidget *focus = gtk_root_get_focus(GTK_ROOT(w.window_));
    for (int i = 0; focus && i < 2; ++i) {
      GtkWidget *shown = w.panels_[i]->widget();
      if (focus != shown && !gtk_widget_is_ancestor(focus, shown))
        continue;
      if (w.layout_.current != i) {
        w.layout_.current = i;
        if (w.menus_)
          w.menus_->setActivePanel(w.panel(i));
        w.showTitle();
      }
      break;
    }
  });
}

// The splitter where the user leaves it, while both panels show.
void ZpfGtkWindow::moved(GObject *, GParamSpec *, gpointer data) {
  zpfBarrier([&] {
    auto &w = *static_cast<ZpfGtkWindow *>(data);
    if (!w.applying_ && w.twoPanels() && gtk_widget_get_width(w.paned_) > 0)
      w.layout_.splitter = gtk_paned_get_position(GTK_PANED(w.paned_));
  });
}

// What is kept is saved, then each panel leaves its archives, a changed one
// asked about over the window, as upstream's ends (Qt's closeFolder).
gboolean ZpfGtkWindow::closing(GtkWindow *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &w = *static_cast<ZpfGtkWindow *>(data);
    w.saveAtExit();
    // A leave that cannot go on (out of memory) is said and keeps the window
    // open, the levels held and shown: ending 7zpfm would delete a changed
    // copy unasked.
    for (const auto &panel : w.panels_)
      if (const int64_t left = panel->leaveArchives(); left != ZPFM_OK) {
        for (const auto &each : w.panels_)
          each->stay();
        zpfBox(w.window_, "7zpfm", zpfEngineError(left));
        return TRUE;
      }
    return FALSE;
  });
}

// One panel shows the current one; two show the splitter where it was, kept
// 120 pixels from each side, as Qt's.
void ZpfGtkWindow::applyPanels() {
  applying_ = true;
  int width = gtk_widget_get_width(paned_);
  if (width <= 0)
    gtk_window_get_default_size(window_, &width, nullptr);
  const int available = std::max(0, width - 4);
  layout_.splitter =
      available < 240 ? available / 2 : std::clamp<int64_t>(layout_.splitter, 120, available - 120);
  for (int i = 0; i < 2; ++i)
    gtk_widget_set_visible(panels_[i]->widget(), twoPanels() || i == currentPanel());
  if (twoPanels())
    gtk_paned_set_position(GTK_PANED(paned_), int(layout_.splitter));
  applying_ = false;
}

// A folder's title is data, already isolated: zpfSetWindowTitle is for words.
void ZpfGtkWindow::showTitle() {
  if (progressTitle_.empty())
    gtk_window_set_title(window_, panel(currentPanel())->titleText().c_str());
  else
    zpfSetWindowTitle(window_, progressTitle_);
}

void ZpfGtkWindow::setCurrentPanel(int i) {
  if (i < 0 || i > 1)
    return;
  layout_.current = i;
  applyPanels();
  menus_->setActivePanel(panel(i));
  showTitle();
  gtk_widget_grab_focus(panel(i)->list());
}

void ZpfGtkWindow::togglePanels() {
  if (twoPanels())
    layout_.splitter = gtk_paned_get_position(GTK_PANED(paned_));
  layout_.panels = twoPanels() ? 1 : 2;
  applyPanels();
  for (int i = 0; i < 2; ++i)
    panels_[i]->setShown(twoPanels() || currentPanel() == i);
  setCurrentPanel(currentPanel());
}

// GTK 4 knows no window's position (G-09): the one read is kept.
ZpfmLayout ZpfGtkWindow::snapshot() const {
  ZpfmLayout v = layout_;
  int width = 0, height = 0;
  // The size the window has when it is not maximized, as GTK keeps it.
  gtk_window_get_default_size(window_, &width, &height);
  if (!layout_.position_defined)
    v.left = v.top = 0;
  v.position_defined = v.panels_defined = 1;
  v.right = v.left + width;
  v.bottom = v.top + height;
  v.maximized = gtk_window_is_maximized(window_) ? 1 : 0;
  if (twoPanels())
    v.splitter = gtk_paned_get_position(GTK_PANED(paned_));
  return v;
}

int64_t ZpfGtkWindow::saveLayout() {
  if (!link_ || !ZPF_HAS(link_, layout_save))
    return ZPFM_OK;
  const ZpfmLayout v = snapshot();
  return ZPF_CALL(link_, layout_save)(&v);
}

void ZpfGtkWindow::saveAtExit() {
  saveLayout();
  const ZpfExtractSettingsSet set = setter(link_);
  if (!set)
    return;
  for (int i = 0; i < 2; ++i)
    if (const std::string path = panels_[i]->restorePath(); !path.empty())
      zpf_panel_path_save(set, i, path.c_str());
  const int64_t modes[2] = {panels_[0]->listMode(), panels_[1]->listMode()};
  zpf_list_modes_save(set, modes);
  const ZpfFlatView flat[2] = {{0, panels_[0]->flatArchive() ? 1 : 0},
                               {0, panels_[1]->flatArchive() ? 1 : 0}};
  zpf_flat_view_save(set, flat);
  // Folders History too, as upstream's CApp::Save; as the others, a history
  // that cannot be saved does not stop 7zpfm closing.
  zpf_places_history_save(panels_[0]->context());
}

// ---------------------------------------------------------------- the start

namespace {

// The plan's steps until the window is to show, or 7zpfm ends: boxes over
// parent (the last one's text in *box), the status line's words in w's
// current panel's (none without w). With panels false the panels are open:
// no step opens one.
int64_t startSteps(ZpfCommandPlan *plan, ZpfPlanStep &step, ZpfGtkWindow *w, bool panels, GtkWindow *parent,
                   std::string *box) {
  int64_t r = ZPFM_OK;
  std::string scratch;
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE &&
         !(step.kind == ZPF_PLAN_RUN && step.what == ZPF_START_SHOW)) {
    int64_t result = ZPFM_OK;
    std::string told;
    if (step.kind == ZPF_PLAN_QUESTION) {
      zpfBox(parent, step.title, step.text);
      if (box)
        *box = step.text;
    } else if (step.what == ZPF_START_OPEN && panels) {
      ZpfGtkPanel &panel = *w->panel(int(step.panel));
      if (step.flags & ZPF_START_HIDDEN)
        panel.setShown(false);
      std::string error, errors;
      int64_t opened = ZPFM_OK, prompts = 0;
      if (!panel.openPath(step.path, step.flags & ZPF_START_REACH, &error, &opened, &prompts, &errors)) {
        told = zpfCoreText(zpf_navigation_failure_text, opened, prompts, step.path,
                           errors.empty() ? static_cast<const char *>(nullptr) : errors.c_str());
        result = opened < 0 ? opened : ZPFM_ERR_INTERNAL;
      }
    } else if (step.what == ZPF_START_SAY && *step.text && w) {
      w->panel(w->currentPanel())->setWarning(step.text);
    }
    r = zpf_command_plan_next(plan, result, told.c_str(), zpfTextLookup, &scratch, &step);
  }
  // A plan that cannot go on (out of memory) says why.
  if (r != ZPFM_OK) {
    zpfBox(parent, "7zpfm", zpfEngineError(r));
    if (box)
      *box = zpfEngineError(r);
  }
  return r;
}

} // namespace

ZpfCommandPlan *zpfStartPanels(ZpfGtkWindow &window, const char *startPath, std::string *said) {
  // The command line is the system's bytes (os_names.h); a path that cannot
  // be made absolute is the plan's to say.
  std::string path;
  if (startPath && *startPath) {
    const std::string given = zpfTextBytes(startPath), base = zpfWorkingFolderBytes();
    const std::string absolute = zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_navigation_absolute(base.c_str(), given.c_str(), out, capacity);
    });
    path = absolute.empty() ? given : absolute;
  }
  const ZpfPlanInput input{window.currentPanel(),
                           nullptr,
                           nullptr,
                           window.twoPanels() ? ZPF_START_TWO_PANELS : 0,
                           path.empty() ? nullptr : path.c_str(),
                           getter(window.link()),
                           window.layoutRead(),
                           nullptr,
                           0};
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  std::string scratch;
  int64_t r = zpf_command_plan("ZPF_START", &input, zpfTextLookup, &scratch, &plan, &step);
  said->clear();
  // A plan that cannot be made for want of memory is a failed allocation
  // outside an operation: the fatal exit (core/os/fatal_exit.hpp), as Qt's.
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK) {
    *said = zpfEngineError(r);
    zpfBox(nullptr, "7zpfm", *said);
    return nullptr;
  }
  r = startSteps(plan, step, &window, true, nullptr, said);
  if (r == ZPFM_OK && step.kind == ZPF_PLAN_RUN)
    return plan;
  zpf_command_plan_free(plan);
  return nullptr;
}

namespace {
// Once the window shows: the plan's steps after it, boxes over parent, the
// status line's words in w's current panel's (none without w); the plan
// freed.
void startShown(ZpfCommandPlan *plan, ZpfGtkWindow *w, GtkWindow *parent) {
  ZpfPlanStep step{};
  std::string scratch;
  if (const int64_t r = plan ? zpf_command_plan_next(plan, ZPFM_OK, nullptr, zpfTextLookup, &scratch, &step)
                             : ZPFM_ERR_INVALID_ARG;
      r == ZPFM_OK)
    startSteps(plan, step, w, false, parent, nullptr);
  else if (plan)
    zpfBox(parent, "7zpfm", zpfEngineError(r));
  zpf_command_plan_free(plan);
}
} // namespace

void zpfStartWarnings(ZpfCommandPlan *plan, ZpfGtkWindow &window) {
  startShown(plan, &window, window.window());
}

bool zpfStartWarnings(const ZpfEngineLink *link, GtkWindow *parent) {
  // A window without panels (ZPF_START_NO_PANELS): the plan shows it at
  // once, then says what it says once it has. One that cannot be made for
  // want of memory is the fatal exit, as zpfStartPanels'.
  const ZpfPlanInput input{0,       nullptr, nullptr, ZPF_START_NO_PANELS, nullptr, getter(link),
                           ZPFM_OK, nullptr, 0};
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  std::string scratch;
  if (const int64_t r = zpf_command_plan("ZPF_START", &input, zpfTextLookup, &scratch, &plan, &step);
      r != ZPFM_OK) {
    if (r == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    zpfBox(parent, "7zpfm", zpfEngineError(r));
    return false;
  }
  if (startSteps(plan, step, nullptr, false, parent, nullptr) == ZPFM_OK && step.kind == ZPF_PLAN_RUN) {
    startShown(plan, nullptr, parent);
    return true;
  }
  zpf_command_plan_free(plan);
  return false;
}

void zpfLoadSavedLanguage(const ZpfEngineLink *link) {
  int64_t result = ZPFM_ERR_NOT_FOUND;
  std::string value;
  if (link && ZPF_HAS(link, settings_get)) {
    ZpfmSetting language{};
    std::string text;
    result = zpf_read_text(text, &language, ZPF_CALL(link, settings_get), "Lang", ZPFM_SETTING_STRING);
    if (result == ZPFM_OK)
      value = language.text;
  }
  zpfLoadLanguage(result, value);
}

void zpfLanguageWarning(GtkWindow *parent) {
  const auto part = [](int64_t which) {
    return zpfCoreText(zpf_language_load_error_text,
                       static_cast<const ZpfLanguageLoad *>(&zpfLanguageLoaded()), which);
  };
  const std::string text = part(1);
  if (!text.empty())
    zpfBox(parent, part(0), text);
}
