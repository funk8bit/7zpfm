/* menu_bar.h — the window's commands: its menu bar, keys, toolbars and the
 * panel's context menu, all from the core's tables, as Qt's ZpfMenuBar
 * builds them.
 *
 * Each command is an action of the group "fm" on the window, named by its
 * upstream symbol with '_' written as '-' ("IDM_OPEN" is "fm.IDM-OPEN"),
 * enabled as the core's gate says (zpf_command_gates) whenever the panel's
 * folder, marks or focus or the clipboard change, since GTK's menu bar says
 * nothing before it shows (G-16). A command with no handler installed is
 * present and disabled. A check row's action has a boolean state; a radio
 * row's (the list modes, Sort By, the Time levels, as upstream's
 * CheckRadioItem rows) a string state, the symbol of the row checked, its
 * items' target their own symbol.
 *
 * The bar is a GtkPopoverMenuBar ("menuBar") of the core's layout
 * (zpf_menu_layout_row) with 7zpfm's own rows (zpf_menu_own_row), each
 * label's '&' mnemonic as GTK's '_' (W-50) and its key hint as its "accel".
 * The window's keys are one GtkShortcutController ("zpfWindowKeys", capture
 * phase) of the core's key table (zpf_key_layout_row) in GDK's key values:
 * a key runs its command, says why in a box where the table says so and the
 * gate refuses it (zpf_command_refusal_text), or does nothing, as a disabled
 * item does. The toolbars ("archiveToolbar", "standardToolbar") are buttons
 * bound to the actions (zpf_toolbar_layout_row), with Qt's artwork
 * (toolbar_icons.h). The context menu ("panelContextMenu") is laid out as
 * the core lays it out (zpf_context_layout_row) and opens as the right
 * button is released, keeping the keyboard while it shows. A bar menu that
 * closes gives the keyboard back where it was; closed by Escape, it leaves
 * its title highlighted with the keyboard, as upstream's menu mode, until a
 * second Escape. In every menu the keyboard starts on the first row and a
 * pointer resting on the rows takes it from no key, as upstream's, until
 * the pointer moves. The context menu's 7-Zip entries are the core's
 * (zpf_sevenzip_menu), each an action of the group "ctx" named by its index
 * in the core's menu ("sevenzip-<n>"), its item marked "zpf-command" with
 * Qt's name for its command (sevenZipCommand). With the 7-Zip page's Icons on, as Qt's show
 * 7zpfm's icon on each, every 7-Zip entry and submenu is a row of its own
 * with the icon beside its label, since GTK's own rows show no icon beside a
 * label: its item is a "custom" slot named for its index ("sevenzip-<n>"; a
 * submenu "sevenzip-menu-<n>", the 7-Zip submenu "sevenzip-menu"), the row
 * named as the slot, and a submenu's model is its ZPF_GTK_ROW_SUBMENU link.
 *
 * With two panels the commands act on the active one (setActivePanel), as
 * Qt's. Favorites' rows are the core's (zpf_places_menu_row, W-22): each
 * bookmark's setter in "Add folder to Favorites as" and its opener after the
 * separator, actions of the group "places" ("set-<n>", "open-<n>"), each
 * item marked "zpf-place" with its key as its "accel"; Alt with a digit
 * opens one, with Shift keeps it, and so does the right-hand Ctrl from the
 * list. Folders History's window ("foldersHistoryDialog", places_menu.cpp) is
 * upstream's ListViewDialog as Qt's ZpfMenuBar::showHistory shows it (W-23).
 * What the places cannot do is said in the active panel's status line. */
#ifndef ZPF_GTK_MENU_BAR_H
#define ZPF_GTK_MENU_BAR_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include "../../abi/display/zpfm_view.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class ZpfGtkPanel;

// The link of a custom row's item to its submenu's model (GTK makes its own
// row for an item with a "submenu" link).
#define ZPF_GTK_ROW_SUBMENU "zpf-submenu"

class ZpfGtkMenuBar {
public:
  // The window's commands over panel, and second where the window has two;
  // the window holds the bar's widgets once placed (bar(), toolbars()) and
  // its key table from now on.
  ZpfGtkMenuBar(GtkWindow *window, const ZpfEngineLink *link, ZpfGtkPanel *panel,
                ZpfGtkPanel *second = nullptr);
  ~ZpfGtkMenuBar();
  ZpfGtkMenuBar(const ZpfGtkMenuBar &) = delete;
  ZpfGtkMenuBar &operator=(const ZpfGtkMenuBar &) = delete;

  GtkWidget *bar() const { return bar_; }
  GtkWidget *toolbars() const { return toolbars_; }
  GMenuModel *model() const { return G_MENU_MODEL(menu_); }
  GActionGroup *actions() const { return G_ACTION_GROUP(actions_); }
  GtkEventController *keys() const { return keys_; }
  // The context menu's model and popover, its last opening's.
  GMenuModel *contextModel() const { return G_MENU_MODEL(context_); }
  GtkWidget *contextMenu() const { return popover_; }
  GActionGroup *contextActions() const { return G_ACTION_GROUP(contextActions_); }
  GActionGroup *placesActions() const { return G_ACTION_GROUP(places_); }

  // The panel the commands act on, as the window's focus makes it active.
  void setActivePanel(ZpfGtkPanel *panel);
  ZpfGtkPanel *activePanel() const { return panel_; }
  // 2 Panels (F9): what it does and whether both show, the window's.
  void setPanelToggle(std::function<void()> toggle, std::function<bool()> shown);
  // A key of 7zpfm's own with no menu row (Tab, Alt+Up, the path boxes'):
  // what it does, the window's.
  void setHandler(const std::string &symbol, std::function<void()> handler);
  // Favorites' rows renewed from the store; a bookmark kept (Shift) or opened
  // as its row runs it.
  void refreshPlaces();
  void bookmark(int index, bool keep);
  // Folders History's window, as IDM_FOLDERS_HISTORY shows it.
  void showHistory();
  // What the places say: in the active panel's status line.
  void placesFailure(const std::string &text);

  // An action's name for a symbol: '_' as '-'.
  static std::string actionName(const std::string &symbol);
  // GTK's label for text, already translated (zpfTr, or the core's words
  // through zpfTextLookup), as Qt's controls take it: its '&' mnemonic as
  // '_', a literal '_' doubled, "&&" as '&' (W-50). It looks nothing up, so
  // each text is translated once, where it is chosen.
  static std::string mnemonic(const std::string &text);

  // Each action enabled as the core's gate and this frontend's state say.
  void refresh();
  int refreshes() const { return refreshes_; }
  // A command as its menu item runs it: enabled, its handler; disabled since
  // it was shown, why, as its key says it. Whether it ran.
  bool run(const std::string &symbol);
  // A key of the table's row (symbol, flags) pressed, Shift held or not:
  // false lets the key go on, as the path box keeps the keys it does not
  // pass (W-20) and the list takes the right-hand Ctrl with a digit (a
  // bookmark's, W-22).
  bool key(const std::string &symbol, int64_t flags, bool ctrlDigit, bool shift = false);
  // The context menu at x, y in the panel's list (keyboard: at the focused
  // row), with the 7-Zip entries Shift asks for (ZPF_SEVENZIP_EXTENDED).
  void openContextMenu(double x, double y, bool keyboard, bool shift);
  // The File menu as it opens (its popover's "map"): its first section the
  // same 7-Zip entries, composed for the operated items with the entries
  // Shift asks for, as upstream's CreateFileMenu; their actions the context
  // menu's ("ctx").
  void fileMenuShowing(bool shift);
  // The 7-Zip submenu's commands, by Qt's names ("open",
  // "open_type_<type>", "extract", "here", "extract_to", "test",
  // "hash_<method>", "generate", "checksum_test", "add", "email",
  // "quick_7z", "quick_zip", "email_7z", "email_zip"), as its entries run
  // them (Qt's ZpfSevenZipActions::invoke), each only where the submenu offers
  // it for the operated items, Shift held (extended) or not; with toolbar,
  // the menu's and the toolbar's Extract and Add
  // ("kMenuCmdID_Toolbar_Extract", "kMenuCmdID_Toolbar_Add", given as
  // "extract" and "add"), which their gate allowed. On the active panel's
  // operated items, in a folder on disk or an archive's view with its
  // identity; each panel listed again as the command says, then the
  // commands enabled again. 1 once it ran; 0 where nothing runs it (not
  // offered, Volumes, an archive's view without its identity); the
  // composition's failure when the submenu could not be asked (out of
  // memory included), which the caller says.
  int64_t sevenZipCommand(const std::string &command, bool toolbar = false, bool extended = false);
  // A 7-Zip entry of the context menu chosen (its index in the core's menu):
  // refused in the core's words when the panel moved or its selection
  // changed since the menu opened (zpf_context_source_check), that result;
  // a source that could not be kept as the menu opened, or a submenu that
  // cannot be asked now, said with its own reason, that result; otherwise
  // its command run as the menu offered it (Shift held or not), ZPFM_OK.
  // ZPFM_ERR_INVALID_ARG for an index with no command.
  int64_t contextEntry(int64_t index);
  // A desktop's action (--desktop-action) on the paths its file manager
  // gave, as Qt's ZpfSevenZipActions::invokePaths: the selection taken as
  // zpfDesktopSelection takes it, its folder opened in the active panel,
  // the items it names selected there, then command run as the 7-Zip
  // submenu runs it, once the submenu offers it for them. False, with what
  // to say in *error, when it does not run (a submenu that could not be
  // composed: its reason): nothing after a cancel (the folder's listing
  // stopped in its window).
  bool invokePaths(const std::string &command, const std::vector<std::string> &paths, std::string *error);
  // The Time submenu's labels renewed, as each minute renews them.
  void renewTime();

private:
  struct Binding;
  void build();
  void placeOwn(GMenu *section, const std::string &after);
  GMenuItem *item(const std::string &symbol, const std::string &label, const char *hint);
  void addAction(const std::string &symbol, int kind);
  void buildKeys();
  void buildToolbars();
  void applyToolbars();
  void buildPlaces(GMenu *setters, GMenu *openers);
  void openPlace(const std::string &path);
  void wire();
  void wirePanel(ZpfGtkPanel *panel);
  bool refusedByKey(const std::string &symbol);
  void setChecked(const std::string &symbol, bool on);
  void setRadio(const std::string &symbol, bool on);
  bool enabled(const std::string &symbol) const;
  // Whether the 7-Zip submenu offers command for the operated items now, as
  // the core composes it with the 7-Zip page's choices (Qt's canInvoke): 1
  // or 0, or the composition's failure, which is neither.
  int64_t offers(const std::string &command, bool extended) const;
  bool focusInList() const;
  // A box over the window, titled as Qt's box for the same command.
  void say(const std::string &title, const std::string &text) const;
  static void activated(GSimpleAction *action, GVariant *, gpointer bar);
  static void contextChosen(GSimpleAction *action, GVariant *, gpointer bar);
  static void fileMenuShown(GtkWidget *, gpointer bar);
  static void fileMenuClosed(GtkPopover *, gpointer bar);
  static void barMenuClosed(GtkPopover *menu, gpointer bar);
  static void titleState(GtkWidget *title, GtkStateFlags, gpointer bar);
  static void menuMapped(GtkWidget *menu, gpointer bar);
  static gboolean menuKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer bar);
  static gboolean keyedDone(gpointer bar);
  void watchMenu(GtkWidget *widget);
  static gboolean barKey(GtkEventControllerKey *, guint key, guint, GdkModifierType, gpointer bar);
  void focusMoved();
  void giveBack();
  void sevenZipOpening(bool shift);
  void sevenZipEntry(GMenu *into, const std::string &label, int64_t index, const std::string &command,
                     bool icons);
  void addSevenZip(GMenu *&section, const std::function<void()> &newSection);
  static gboolean keyPressed(GtkWidget *, GVariant *, gpointer binding);
  static gboolean minute(gpointer bar);

  GtkWindow *window_;
  const ZpfEngineLink *link_;
  ZpfGtkPanel *panel_;
  ZpfGtkPanel *panels_[2];
  std::function<bool()> panelsShown_;
  // Favorites: the setters' and openers' sections, their actions ("places"),
  // and the openers' labels shown.
  GMenu *setters_ = nullptr, *openers_ = nullptr;
  GSimpleActionGroup *places_ = nullptr;
  std::vector<std::string> openerLabels_;
  // Why the bookmarks could not be read at the last refresh (refreshPlaces),
  // ZPFM_OK when they were or there are none to read.
  int64_t placesUnread_ = 0;
  GMenu *menu_ = nullptr;
  GtkWidget *bar_ = nullptr;
  GSimpleActionGroup *actions_ = nullptr;
  GtkEventController *keys_ = nullptr;
  GtkWidget *toolbars_ = nullptr, *archive_ = nullptr, *standard_ = nullptr;
  // The Time submenu, and where the View menu shows its title.
  GMenu *time_ = nullptr, *timeSection_ = nullptr;
  int timePlace_ = -1;
  // Diff's item, shown only while a diff program is configured, as
  // upstream's File menu shows it (MyLoadMenu.cpp), and where it goes.
  GMenuItem *diff_ = nullptr;
  GMenu *diffSection_ = nullptr;
  int diffPlace_ = -1;
  bool diffShown_ = false;
  guint minute_ = 0;
  // The context menu, the File menu's 7-Zip section, their actions ("ctx"),
  // the context menu's popover, and what the last opening was for: the folder and items, Shift held, and each 7-Zip
  // entry's command by its index in the core's menu ("" for none).
  GMenu *context_ = nullptr, *fileSevenZip_ = nullptr;
  GSimpleActionGroup *contextActions_ = nullptr;
  GtkWidget *popover_ = nullptr;
  std::shared_ptr<ZpfContextSource> source_;
  // Why the last opening's source could not be kept (zpf_context_source),
  // ZPFM_OK when it was or there is no folder.
  int64_t sourceFailed_ = 0;
  bool extended_ = false;
  std::vector<std::string> sevenZip_;
  // The File menu's popover (a weak pointer), and its 7-Zip rows to empty
  // once it has closed (fileMenuClosed).
  GtkWidget *fileMenu_ = nullptr;
  guint fileEmptying_ = 0;
  // FM/Toolbars, as read at start and changed since.
  ZpfToolbars bars_{1, 1, 0, 1};
  int refreshes_ = 0;
  // The handlers installed, by symbol; the radio and check rows.
  std::map<std::string, std::function<void()>> handlers_;
  std::map<std::string, int> kinds_;
  // The gate's answer at the last refresh: reason and detail, or the gate's
  // failure (reason -1) with its words.
  struct Refusal {
    int64_t reason = 0, detail = 0;
    std::string failure;
  };
  std::map<std::string, Refusal> refusals_;
  GdkClipboard *clipboard_ = nullptr;
  gulong clipboardChanged_ = 0, focusChanged_ = 0;
  // The keyboard's place before the bar or the context menu took it, and in
  // the menus the row it is on (weak pointers); the title menu mode
  // highlights; an Escape closing a bar menu; a key being handled in a menu,
  // until the main loop goes on.
  GtkWidget *before_ = nullptr, *keyRow_ = nullptr, *menuItem_ = nullptr;
  bool escaping_ = false, keyed_ = false;
  guint keyedDone_ = 0;
};

// A desktop's selection for action (open, add, quick_7z, quick_zip,
// extract, here, extract_to or test), its paths as text, taken as the core
// takes it for every frontend (zpf_cli_desktop_selection): Extract and Test
// leave out what has gone, as upstream's; the rest absolute paths, none twice
// but Add's. True with *folder the folder they are in and *names each item's
// name there; for items of several folders or Add's one named twice (ITEMS,
// several given), *several set, *folder the first's (Test's, the one above
// them all) and *names each item's path as the core cleans it
// (zpf_cli_desktop_item); false with the core's words for the refusal in
// *error.
bool zpfDesktopSelection(const std::string &action, const std::vector<std::string> &paths,
                         std::string *folder, std::vector<std::string> *names, std::string *error,
                         bool *several = nullptr);

#endif
