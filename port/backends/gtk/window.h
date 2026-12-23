/* window.h — the GTK window: the menu bar and the toolbars over two panels
 * in a GtkPaned, one of them hidden in one-panel mode, as Qt's
 * ZpfLayoutWindow and zpfConnectPanels lay it out (W-01).
 *
 * The layout is read when the window is made (zpfm_layout_load): its size and
 * maximized state are applied before it shows; GTK 4 places no window (G-09),
 * so the position read is kept and saved back unchanged, never applied. The
 * panel the focus is in is the current one, which the commands act on; Tab
 * goes to the other list, Alt+Up and Alt+Left or Right open this panel's
 * folder or its focused folder in the other (W-21), Alt+F1 and Alt+F2 the
 * left or right path box with its list (W-20), Ctrl+L the current one's.
 * At close (Exit, the close button) what upstream keeps is saved (W-05): the
 * layout, each panel's folder, the list modes and each panel's Flat View
 * setting for archives, which the window reads as it is made; then each
 * panel leaves the archives it shows, a changed one inside another asked
 * about (operations.h's zpfLeaveArchiveLevels).
 *
 * The start (W-04) is the core's plan ("ZPF_START", zpfm_command_plan.h): the
 * panels opened before the window shows, what it says once it has. */
#ifndef ZPF_GTK_WINDOW_H
#define ZPF_GTK_WINDOW_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/zpfm_layout.h"

#include <memory>
#include <string>

class ZpfGtkMenuBar;
class ZpfGtkPanel;

class ZpfGtkWindow {
public:
  // The window over window (the application's, or a test's), its panels on
  // ctx (borrowed); the window is destroyed with it, if Exit has not.
  ZpfGtkWindow(GtkWindow *window, const ZpfEngineLink *link, ZpfmCtx *ctx);
  ~ZpfGtkWindow();
  ZpfGtkWindow(const ZpfGtkWindow &) = delete;
  ZpfGtkWindow &operator=(const ZpfGtkWindow &) = delete;

  GtkWindow *window() const { return window_; }
  const ZpfEngineLink *link() const { return link_; }
  ZpfGtkPanel *panel(int i) const { return panels_[i ? 1 : 0].get(); }
  ZpfGtkMenuBar *menus() const { return menus_.get(); }
  // The panels' splitter ("panels").
  GtkPaned *paned() const { return GTK_PANED(paned_); }
  int currentPanel() const { return int(layout_.current); }
  bool twoPanels() const { return layout_.panels == 2; }
  // How the layout's read went, which the start says; the list modes'.
  int64_t layoutRead() const { return layoutRead_; }
  const std::string &modesWarning() const { return modesWarning_; }

  // Panel i current: shown, the commands' panel, its list focused.
  void setCurrentPanel(int i);
  // 2 Panels (F9); the panel hidden keeps nothing in Folders History.
  void togglePanels();
  // The layout as it would be saved now, and saved (zpfm_layout_save).
  ZpfmLayout snapshot() const;
  int64_t saveLayout();
  // What is saved at close: the layout, each panel's folder
  // (ZPF_ROUTE_RESTORE), the list modes, the Flat View settings for
  // archives. As upstream's, what cannot be saved does not stop the window
  // closing, and nothing is said.
  void saveAtExit();

private:
  void applyPanels();
  // Upstream's title: the current panel's folder, or an operation's
  // (progressTitle_) while its window is open.
  void showTitle();
  static void focused(GObject *, GParamSpec *, gpointer window);
  static void moved(GObject *, GParamSpec *, gpointer window);
  static gboolean closing(GtkWindow *, gpointer window);

  GtkWindow *window_;
  const ZpfEngineLink *link_;
  ZpfmLayout layout_{};
  int64_t layoutRead_ = ZPFM_OK;
  std::string modesWarning_;
  std::unique_ptr<ZpfGtkPanel> panels_[2];
  std::unique_ptr<ZpfGtkMenuBar> menus_;
  GtkWidget *paned_ = nullptr;
  bool applying_ = false;
  std::string progressTitle_;
  gulong focus_ = 0;
};

// The start (W-04): the plan's steps until the window is to show, on the
// window's panels: the start path (the system's bytes, NULL for none) in the
// current panel, each other panel's saved folder; what is said before the
// window shows in boxes, the status line's words in the current panel's.
// The plan, to go on once the window shows, or NULL when 7zpfm ends, with
// *said the box that said why (empty after a cancel); a plan that cannot be
// made for want of memory ends 7zpfm at the fatal exit.
ZpfCommandPlan *zpfStartPanels(ZpfGtkWindow &window, const char *startPath, std::string *said);
// Once the window shows: what the start says then (the settings file's box,
// the saved folder that did not open), and the plan freed.
void zpfStartWarnings(ZpfCommandPlan *plan, ZpfGtkWindow &window);
// The same for a window without panels, a desktop action's (Qt's
// zpfStartPanels with no models): the start's plan made for it, what it
// says in boxes over parent. False when the plan failed (said in a box) or
// ended before its window showed: the action does not run. Out of memory
// making it is the fatal exit.
bool zpfStartWarnings(const ZpfEngineLink *link, GtkWindow *parent);

// The language 7zpfm starts in, as Qt's zpfSavedLanguage and
// ZpfLocalisation::load: the Lang setting as link reads it (none without
// link or its settings), the language the core chooses for it and the
// system's languages (localisation.h's zpfLoadLanguage).
void zpfLoadSavedLanguage(const ZpfEngineLink *link);
// Once the window shows, after the start's warnings: upstream's "Error in
// Lang file" for the catalogue the last load could not load, in a box over
// parent; nothing when none failed (Qt's zpfLanguageWarning).
void zpfLanguageWarning(GtkWindow *parent);

#endif
