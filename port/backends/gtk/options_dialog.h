/* options_dialog.h — Options ("IDM_OPTIONS"), as Qt's options_dialog.cpp:
 * upstream's six pages in its order, each control bound to its settings key
 * with its label and type as the core lays them out
 * (zpf_options_layout_row), saved on Apply in one commit
 * (zpf_settings_commit), then each page's own work in the table's order.
 *
 * The window ("optionsDialog"), modal, titled "Options": its pages in a
 * notebook ("OptionsTabs"), each control named as the table names it (the
 * names of Qt's and of the project's tests: "ShellOption0",
 * "WorkMode0", "FM/Viewer", "MemLimitEnabled", "Language", ...); the error
 * line ("OptionsError"); OK, Cancel, Apply and Help ("ok", "cancel",
 * "apply", "help"). The System page: "+" and its disabled twin
 * ("AssociateUser", "AssociateAll") and the list ("AssociationTypes", a row
 * an extension, its columns "Type", the user's name and "All users"; the
 * first two columns' cells "associationType" and "associationHolder", each
 * holding its GtkColumnViewCell as "zpf-cell"). The 7-Zip page's items
 * ("ShellItems", a check button a row, its bit the button's "zpf-bit"). The
 * "..." of the Folders page ("WorkDirBrowse") and of the Editor page (the
 * field's name and "Browse"), each a GtkFileDialog (the probe build's
 * choosing seam answers it). The Settings page's limit (a ZpfGtkLimit,
 * "MemLimit", the RAM after it) and its note ("MemoryLimitScope"); the
 * Language page's languages (each one's value in the drop-down's
 * "zpf-values", a GtkStringList) and information ("LanguageInfo").
 * Escape and the close button are Cancel.
 *
 * The System page's associations and Dolphin's service menus are written by
 * the core's Linux layer (zpfm_linux_desktop.h), in the user's data and
 * configuration folders. */
#ifndef ZPF_GTK_OPTIONS_DIALOG_H
#define ZPF_GTK_OPTIONS_DIALOG_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/options/zpfm_options.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class ZpfGtkModal;
struct ZpfGtkLimit;

class ZpfGtkOptions {
public:
  // The pages as they show link's settings, upstream's System page first; a
  // value that cannot be read disables editing, in the core's words, as
  // does an engine without settings. Out of memory throws.
  explicit ZpfGtkOptions(const ZpfEngineLink *link, GtkWindow *parent = nullptr);
  ~ZpfGtkOptions();
  ZpfGtkOptions(const ZpfGtkOptions &) = delete;
  ZpfGtkOptions &operator=(const ZpfGtkOptions &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  // Shows the window until OK has applied, or Cancel, Escape or the close
  // button closes it; what Apply saved stays saved.
  void run();
  // Apply, as upstream's pages apply: each value changed saved in one commit
  // (zpf_settings_commit: in key order, stopping at the first failure, the
  // rest kept for a retry), then the pages' own work in the table's order
  // (the associations, Dolphin's service menus); the first failure is said in
  // the error line and the window stays open. Apply is disabled after it
  // went well. Whether it did.
  bool apply();
  // Runs once a commit has saved a value (the panels read theirs again).
  std::function<void()> applied;
  // What the System page shows for row as this user's: "7zpfm", another
  // program's desktop file id, or nothing.
  std::string holderShown(guint row) const;

private:
  struct Draft {
    int64_t type = 0, number = 0;
    std::string text{};
    // A typed limit the core does not take (zpf_memory_limit_parse).
    bool valid = true;
  };
  struct Value {
    int64_t number = 0;
    std::string text;
  };
  Value read(const char *key, int64_t type);
  void fail(int64_t failure, const char *key, int64_t result);
  void draft(const std::string &key, const Draft &value);
  // A change that is not a value (an association, the shell menu) enables
  // Apply too.
  void dirty();
  void buildSystemPage(GtkWidget *page);
  void buildMenuPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows);
  void buildFoldersPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows);
  void buildEditorPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows);
  void buildSettingsPage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows);
  void buildLanguagePage(GtkWidget *page, const std::vector<ZpfOptionsRow> &rows);
  // The System page's toggle of chosen rows (none: the selection, or every
  // row with none selected), as upstream's ChangeState.
  void toggleRows(std::vector<int64_t> chosen);
  void showCells();
  // A "..."'s chooser over the window: the folder chooser (folder) or a
  // program's, starting at start; the choice is put in field.
  void choose(GtkWidget *field, bool folder, const std::string &start);
  static void chosen(GObject *chooser, GAsyncResult *result, gpointer cancellable);
  void take(GtkWidget *field, bool folder, GFile *file);
  int64_t menuFlags() const;

  const ZpfEngineLink *link_;
  GtkWindow *parent_;
  GtkWidget *window_ = nullptr, *notebook_ = nullptr, *error_ = nullptr, *ok_ = nullptr, *apply_ = nullptr;
  bool readError_ = false;
  // The values changed and not yet saved, by key (bytewise, the commit's
  // order).
  std::map<std::string, Draft> pending_;
  // What Apply does after saving the values, in the table's order: each
  // gives its failure's words, empty when it went well (status_ says what
  // it did).
  std::vector<std::function<std::string()>> appliers_;
  std::string status_;
  // The System page's rows as this desktop types their files, and as the
  // page holds them (zpf_association_choose); its list and the cells bound.
  struct Row {
    std::string extension, type, holder;
    bool usable = false;
  };
  std::vector<Row> rows_;
  std::vector<ZpfAssociationRow> associations_;
  GtkSelectionModel *selection_ = nullptr;
  std::vector<GtkWidget *> bound_[2];
  // The 7-Zip page: the shell menu's control and the list's buttons;
  // whether a control the service menus follow changed.
  GtkWidget *integrate_ = nullptr, *cascaded_ = nullptr, *icons_ = nullptr;
  std::vector<GtkWidget *> items_;
  bool menuChanged_ = false;
  std::unique_ptr<ZpfGtkLimit> limit_;
  // The Language page's catalogue errors, said once the page first shows.
  std::string languageTitle_, languageError_;
  GtkWidget *languagePage_ = nullptr;
  // The chooser a "..." opened, cancelled when the window goes first.
  GCancellable *browsing_ = nullptr;
  ZpfGtkModal *modal_ = nullptr;
};

#endif
