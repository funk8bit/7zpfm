/* temp_files.h — Delete Temporary Files' list ("IDM_TEMP_DIR"), as Qt's
 * ZpfTempDirDialog (scratch_store.h) and upstream's BrowseDialog2, over the
 * scratch store's list (zpf_scratch_list_*, zpfm_scratch.h), which says
 * every row, every word, the rows a listing selects and focuses
 * (zpf_scratch_list_focus), what Delete asks and does, and Properties.
 *
 * The window ("tempDirDialog", modal over its parent), titled as the core
 * titles it: Delete ("delete") and Refresh ("refresh"); "<--" ("parent",
 * unavailable at the store's own level) and the folder listed ("folder",
 * read-only); the list ("list", a GtkColumnView, several rows selected at
 * once, its columns the core's); the filter's words in a box that cannot
 * change ("filter"); Help ("help", its page over the list) and Close
 * ("close"); no default button, a button giving the
 * focus back to the list. Its keys, as upstream's: Enter opens one row
 * ("..": up; a folder entered, with Shift alone opened outside; a file
 * opened outside; a link refused), Alt+Enter shows Properties, Backspace
 * goes up, Delete deletes, Ctrl+R reads the list again, Ctrl+F3, F5 and F6
 * sort by name, time and size, as a header's click sorts; the menu key and
 * Shift+F10 the context menu of the selection as it is, a right click that
 * of its row ("listMenu"): one row, Delete, then Open Outside, Open
 * Outside : 7-Zip and Properties; none, those three, Properties
 * unavailable; several, Delete alone. A double click opens its row, and
 * with Single-click one click does. Without Full row select only the Name
 * cell takes a row: a click elsewhere is on the list's empty space. Its
 * boxes: refusals and failures (zpfBox), upstream's Delete question
 * ("question": Yes, No the default, Cancel), the second confirmation
 * ("question": Delete, and Cancel the default), Properties
 * ("tempDirProperties": OK). */
#ifndef ZPF_GTK_TEMP_FILES_H
#define ZPF_GTK_TEMP_FILES_H

#include <gtk/gtk.h>

#include "panel.h"
#include "../../abi/options/zpfm_options.h"
#include "../../abi/scratch/zpfm_scratch.h"

#include <functional>
#include <string>
#include <vector>

class ZpfGtkModal;

class ZpfGtkTempFiles {
public:
  // Open Outside: a path handed to the desktop's program, over the list;
  // Open Outside : 7-Zip: the list closed, the path opened in the panel
  // (DIVERGENCES.md: 7zFM starts a new window).
  using OpenOutside = std::function<void(GtkWindow *over, const std::string &path)>;
  using InPanel = std::function<void(const std::string &path)>;
  // The list of the store at root, over parent, with the panels' list
  // settings (Full row select, Show grid lines, Single-click, Show "..",
  // the time in UTC).
  ZpfGtkTempFiles(const std::string &root, const ZpfPanelOptions &options, OpenOutside openOutside,
                  InPanel inPanel, GtkWindow *parent);
  ~ZpfGtkTempFiles();
  ZpfGtkTempFiles(const ZpfGtkTempFiles &) = delete;
  ZpfGtkTempFiles &operator=(const ZpfGtkTempFiles &) = delete;
  // The list a window shows (the probes find it so), or NULL.
  static ZpfGtkTempFiles *of(GtkWindow *window);
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  GtkColumnView *view() const { return GTK_COLUMN_VIEW(view_); }
  GtkSelectionModel *selection() const { return selection_; }
  // Lists relative (the core's bytes), selecting the rows named and
  // focusing focus as the core says; false, with the reason said, when it
  // cannot be listed: the rows stay.
  bool reload(const std::string &relative, const std::vector<std::string> &select = {},
              const std::string &focus = {});
  bool listed() const { return list_ != nullptr; }
  // Shows the list and waits until it closes; then Open Outside : 7-Zip's
  // folder opened in the panel.
  void run();
  // The rows, a row's cell as the core words it, its name; the row
  // focused (-1 for none), and focusing one as a click does.
  guint rows() const;
  std::string cellText(guint row, int64_t column) const;
  std::string rowName(guint row) const { return cellText(row, ZPF_SCRATCH_COL_NAME); }
  int64_t focused() const { return focused_; }
  void focusOn(int64_t row);
  // The context menu as it last opened, and its entries' actions.
  GMenuModel *menu() const { return G_MENU_MODEL(menu_); }
  GActionGroup *menuActions() const { return G_ACTION_GROUP(actions_); }

private:
  std::string words(int64_t what) const;
  std::string failed(int64_t result) const;
  std::string relative() const;
  std::vector<int64_t> selectedRows() const;
  std::vector<int64_t> operated() const;
  GtkWidget *nameCell(int64_t row) const;
  void say(const std::string &message);
  void sort(int64_t column);
  void refresh();
  void goUp();
  void openSelected(GdkModifierType modifiers);
  void deleteSelected();
  void showProperties();
  bool refusedLink(const std::vector<int64_t> &rows);
  std::string chosenPath(const std::vector<int64_t> &rows) const;
  void openOutside();
  void openInPanel();
  void contextMenu(double x, double y, bool keyboard);
  void showSort();
  static gboolean keyPressed(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                             gpointer self);
  static void focusMoved(GObject *, GParamSpec *, gpointer self);

  std::string root_;
  OpenOutside openOutside_;
  InPanel inPanel_;
  GtkWindow *parent_;
  ZpfScratchList *list_ = nullptr;
  int64_t column_ = ZPF_SCRATCH_COL_MODIFIED, flags_ = 0, focused_ = -1;
  bool descending_ = false, fullRow_ = true, singleClick_ = false, sorting_ = false;
  // Single-click: the list's presses, the last a double click's second.
  ZpfGtkClicks clicks_;
  bool secondClick_ = false;
  std::string chosen_; // Open Outside : 7-Zip's path
  bool choosing_ = false;
  GtkWidget *window_, *view_, *folder_, *parentButton_, *closeButton_, *popover_;
  GtkStringList *model_;
  GtkSelectionModel *selection_;
  std::vector<GtkColumnViewColumn *> columns_;
  GMenu *menu_;
  GSimpleActionGroup *actions_;
  ZpfGtkModal *modal_ = nullptr;
};

// Delete Temporary Files over parent, as Qt's zpfCacheDialog: a store that
// cannot be listed is said over parent, and the list does not open
// (DIVERGENCES.md).
void zpfTempFiles(GtkWindow *parent, const ZpfPanelOptions &options, ZpfGtkTempFiles::OpenOutside openOutside,
                  ZpfGtkTempFiles::InPanel inPanel);

#endif
