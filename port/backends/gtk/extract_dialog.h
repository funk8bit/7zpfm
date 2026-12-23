/* extract_dialog.h — upstream's Extract dialog (ExtractDialog.rc) over the
 * core's model (zpfm_extract.h), as Qt's ZpfExtractDialog, and Extract's
 * command as the core plans it (zpf_command_plan), as the extract branch of
 * Qt's ZpfSevenZipActions::invoke.
 *
 * The dialog is a modal GtkWindow ("extractDialog") titled as the plan
 * words it. Its widgets are named as Qt's: the folder box
 * ("directory_label", "directory"), upstream's editable combo as GTK 4 can
 * have one (G-01): an entry and a menu button ("directoryList"), linked, the
 * folders extracted to before in its popover ("directoryRows"), a pick
 * putting its folder in the entry; "..." ("browse"), a GtkFileDialog choosing
 * a folder; the separate folder ("split", "name"); the path and overwrite
 * modes ("path_mode", "overwrite_mode", their labels "<id>_label"),
 * drop-downs of the core's choices (zpf_extract_choice); Eliminate
 * duplication ("elim_dup"); the "password_group" frame with its field
 * ("password") and Show Password ("show_password"); Restore file security
 * ("security"), disabled as the core's caps say; 7zpfm's note
 * ("execution_notice") and OK, Cancel and Help ("ok", "cancel", "help").
 * Every control writes the model as it changes; a text holding a NUL stays
 * out of it, and OK refuses it. Escape and the close button are Cancel. */
#ifndef ZPF_GTK_EXTRACT_DIALOG_H
#define ZPF_GTK_EXTRACT_DIALOG_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/extract/zpfm_extract.h"
#include "../../abi/places/zpfm_places.h"

#include <string>
#include <vector>

class ZpfGtkModal;
class ZpfGtkPanel;

class ZpfGtkExtract {
public:
  // The dialog titled title, proposing directory and the separate folder's
  // name, as the plan gives them. With link's settings the remembered choices and the folders
  // extracted to before, as upstream's dialog opens; out of memory throws.
  ZpfGtkExtract(const std::string &title, const std::string &directory, const std::string &name,
                const ZpfEngineLink *link, GtkWindow *parent = nullptr);
  ~ZpfGtkExtract();
  ZpfGtkExtract(const ZpfGtkExtract &) = delete;
  ZpfGtkExtract &operator=(const ZpfGtkExtract &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  const zpf_extract *state() const { return model_; }
  // Shows the window until it closes: whether OK accepted it.
  bool run();
  // OK: a NUL in the password, the folder or the name is refused in a box
  // titled as the window, which stays; otherwise the choices are saved and
  // the folder put first in the history, as upstream's OK saves them (a
  // choice that cannot be saved is ignored, as upstream ignores it; out of
  // memory throws), and the window closes accepted.
  void accept();

private:
  static void picked(GtkListView *, guint position, gpointer self);
  static void browsed(GObject *chooser, GAsyncResult *result, gpointer self);
  void browse();
  void take(GFile *chosen);
  GtkWidget *window_ = nullptr;
  GtkWindow *parent_ = nullptr;
  const ZpfEngineLink *link_ = nullptr;
  zpf_extract *model_ = nullptr;
  std::string title_;
  // The folders extracted to before, when the store is reachable, and the
  // entry picked from them last (-1: none).
  ZpfHistory *history_ = nullptr;
  GtkStringList *folders_ = nullptr;
  int64_t pick_ = -1;
  GtkWidget *directory_ = nullptr, *list_ = nullptr, *rows_ = nullptr, *split_ = nullptr, *name_ = nullptr,
            *password_ = nullptr;
  // The chooser "..." opened, cancelled when the window goes first.
  GCancellable *browsing_ = nullptr;
  ZpfGtkModal *modal_ = nullptr;
};

// Extract (the menu's and the toolbar's "kMenuCmdID_Toolbar_Extract", the
// 7-Zip submenu's "kExtract", "kExtractHere" and "kExtractTo") of panel's
// items as the core's plan takes them: its dialog, its run on a worker in its
// progress window, a file met that exists asked about ("Confirm File
// Replace"), then panel listed again, unless it has since shown another
// folder. A plan that fails is said in a box titled "Extract".
// archives: the desktop action's archives of several folders (absolute,
// zpf_cli_desktop_selection's ITEMS) in place of panel's items.
void zpfExtract(const ZpfEngineLink *link, ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent,
                const std::vector<std::string> *archives = nullptr);

#endif
