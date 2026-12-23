/* compress_dialog.h — upstream's Add to Archive dialog (CompressDialog.rc)
 * over the core's model (zpfm_compress.h), as Qt's ZpfCompressDialog, its
 * Options dialog (zpfm_compress_advanced.h), and Add's and Compress and
 * email's command as the core plans it (zpf_command_plan), as Qt's
 * zpfAddItems.
 *
 * The dialog is a modal GtkWindow ("compressDialog") titled "Add to
 * Archive". Its widgets are named as Qt's: the archive's folder
 * ("archive_folder"); its name ("archive"), upstream's editable combo as
 * GTK 4 can have one (G-01): an entry and a menu button ("archiveList"),
 * linked, the archives used before in its popover ("archiveRows"), a pick
 * selecting the format its extension names and then showing its folder and
 * name; "..." ("browse"), GTK's save chooser; the model's fields
 * ("format", "level", "method", "dictionary", "word", "solid", "threads",
 * "memory_limit", "cipher", their labels "<id>_label"), drop-downs of the
 * core's choices; "/ N" ("hardware_threads"); the memory estimates
 * ("compress_memory", "decompress_memory_label", "decompress_memory");
 * the volumes ("volumes", its presets "volumesList", "volumesRows"); the
 * Parameters ("parameters"); Options ("options_button") and its summary
 * ("options_summary"); the update and path modes ("update", "path");
 * the "options_group" frame (Create SFX archive "sfx", Compress shared
 * files "shared", Delete files after compression "delete"); the
 * "encryption" frame (the passwords "password", "reenter" and their labels
 * "<id>_label", Show Password "show_password", Encrypt file names
 * "headers"); 7zpfm's note ("execution_notice"); OK, Cancel and Help ("ok",
 * "cancel", "help"). The Options dialog is "advancedOptions", its controls
 * named as Qt's ("advanced_symlinks" ... "advanced_preserve_atime",
 * "advanced_precision", "advanced_time_info"), OK and Cancel ("ok",
 * "cancel"). Tree view's question "hiddenItems". Escape and
 * the close button are Cancel. The dialog's window holds the dialog as its
 * "zpf-compress" data, which the probes that answer it read. */
#ifndef ZPF_GTK_COMPRESS_DIALOG_H
#define ZPF_GTK_COMPRESS_DIALOG_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_compress_advanced.h"
#include "../../abi/places/zpfm_places.h"
#include "../../abi/scratch/zpfm_scratch.h"

#include <array>
#include <functional>
#include <string>
#include <vector>

class ZpfGtkModal;
class ZpfGtkPanel;
typedef struct ZpfProcess ZpfProcess;

class ZpfGtkCompress {
public:
  // The dialog proposing archive (the folder and the name, with the
  // extension of 7z, which it renames for the format it restores); single:
  // one file (zpf_compress_set_single_file), original its name, which gzip,
  // bzip2 and xz archives take; email: Compress and email's, with no
  // volumes. With link's settings the remembered choices and the archives
  // used before, as upstream's dialog opens. cpus 0 and ram -1 take this
  // machine's. Out of memory throws.
  ZpfGtkCompress(const std::string &archive, bool single, const std::string &original, bool email,
                 const ZpfEngineLink *link, GtkWindow *parent = nullptr, int64_t cpus = 0, int64_t ram = -1);
  ~ZpfGtkCompress();
  ZpfGtkCompress(const ZpfGtkCompress &) = delete;
  ZpfGtkCompress &operator=(const ZpfGtkCompress &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  const zpf_compress *model() const { return model_; }
  // Shows the window until it closes: whether OK accepted it.
  bool run();
  // OK: its checks and questions in the core's order (zpf_compress_check),
  // a refusal or any answer but Yes keeping the window open; then the
  // choices saved and the archive put first in the history, as upstream's
  // OK saves them (a choice that cannot be saved is ignored, as upstream
  // ignores it; out of memory throws), and the window closes accepted.
  void accept();
  // The Options dialog, as upstream's COptionsDialog: its OK gives the model
  // the choices, which OK here saves.
  void editAdvanced();

  // The archive the typed name gives, as upstream's GetFinalPath_Smart:
  // relative to the folder, the format's extension added to a name without
  // a dot unless withExtension is false (where Browse starts). Empty for an
  // incorrect archive path, failure then the reason when given (ZPFM_ERR_NO_MEM,
  // ZPFM_ERR_TEXT_NUL, or the path's).
  std::string archivePath(int64_t *failure = nullptr, bool withExtension = true) const;
  // The field's choice, as the model names it.
  std::string fieldChoice(int field) const;
  zpf_compress_info info() const;
  // What the run takes from the Options dialog and this one
  // (zpf_compress_advanced); storeLinks: links stored as links.
  ZpfArchiveAdvanced advanced(int64_t *storeLinks) const;
  int64_t updateMode() const;
  // The volume field's and the password's text as typed; false for a NUL.
  bool volumes(std::string &out) const;
  bool password(std::string &out) const;

private:
  void refresh();
  void formatChanged(const std::string &previous);
  void showOptions();
  void showArchivePath(const std::string &path);
  void browse();
  static void browsed(GObject *chooser, GAsyncResult *result, gpointer cancellable);
  void take(GFile *chosen);
  static void fieldChosen(GObject *down, GParamSpec *, gpointer self);
  GtkWidget *window_ = nullptr;
  GtkWindow *parent_ = nullptr;
  const ZpfEngineLink *link_ = nullptr;
  zpf_compress *model_ = nullptr;
  bool email_ = false, refreshing_ = false;
  std::string original_;
  // The archives used before, when the store is reachable.
  ZpfHistory *history_ = nullptr;
  GtkStringList *archives_ = nullptr, *presets_ = nullptr;
  std::array<GtkWidget *, ZPF_C_FIELD_COUNT> fields_{};
  GtkWidget *folder_ = nullptr, *name_ = nullptr, *archiveList_ = nullptr, *volumes_ = nullptr,
            *volumesBox_ = nullptr, *volumesList_ = nullptr, *parameters_ = nullptr, *update_ = nullptr,
            *path_ = nullptr, *delete_ = nullptr, *password_ = nullptr, *reenter_ = nullptr,
            *reenterLabel_ = nullptr, *showPassword_ = nullptr, *headers_ = nullptr, *encryption_ = nullptr,
            *summary_ = nullptr;
  // The memory's widgets, shown where the format has a memory estimate:
  // the limit, its label, and both estimates with the second's label.
  std::array<GtkWidget *, 5> memory_{};
  // The chooser "..." opened, cancelled when the window goes first.
  GCancellable *browsing_ = nullptr;
  ZpfGtkModal *modal_ = nullptr;
};

// The scratch store's folder (zpfm_scratch.h): <cache>/7zpfm/scratch-v1, the
// cache XDG_CACHE_HOME when it is absolute, else the home folder's .cache,
// as Qt's frontend keeps it.
std::string zpfGtkScratchRoot();
// An item folder of the store's category (ZPF_SCRATCH_*) in this process's
// session, kept until removed, as Qt's ZpfScratchItem: path empty, with why
// in error and the failure's result in failed, when it could not be made
// (out of memory opening the session or making it ends 7zpfm at the fatal
// exit, core/os/fatal_exit.hpp); remove() removes it now, false with why in
// error and failed, out of memory as any other failure.
struct ZpfGtkScratchItem {
  std::string path, error;
  int64_t failed = ZPFM_OK;
  ZpfScratch *session = nullptr;
  explicit ZpfGtkScratchItem(int64_t category);
  bool remove();
};

// Add (the menu's and the toolbar's "kMenuCmdID_Toolbar_Add", the 7-Zip
// submenu's "kCompress", "kCompressEmail", "kCompressTo7z",
// "kCompressTo7zEmail", "kCompressToZip" and "kCompressToZipEmail") of
// panel's items as the core's plan takes them: the dialog or upstream's
// defaults, Tree view's question, Compress and email's attachment folder,
// the run on a worker in its progress window, the mail program, the
// attachment removed when it was never handed out, then the panel listed
// again, unless it has since shown another folder. A plan that fails is
// said in a box titled "Add to Archive".
void zpfAdd(const ZpfEngineLink *link, ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent);
// Add of a drop's paths (absolute), as Qt's zpfAddDrop and upstream's
// CompressDropFiles: the archive proposed in folder (the drop's on disk;
// empty for none) as zpf_transfer_drop_folder places it, each path stored
// under its own name; with Delete files after compression, deleteAfter
// first, which may leave fewer paths, and false adds nothing (Tree view's
// question for this process's own drag). Said over parent. symbol: Add's
// command, the desktop action's for its Add of items of several folders.
void zpfAddDropped(const ZpfEngineLink *link, GtkWindow *parent, const std::vector<std::string> &paths,
                   const std::string &folder,
                   const std::function<bool(std::vector<std::string> *)> &deleteAfter,
                   const char *symbol = "kMenuCmdID_Toolbar_Add");
// What a program wrote to its error output, its first 4 KiB
// (zpf_process_output), for the opener's and the mail program's failure
// text; *read gets the read's result: the length, or why it could not be
// read, with nothing given, which the text then says
// (zpf_process_unread_text) where an empty output would be a program that
// wrote nothing.
std::string zpfProgramOutput(const ZpfProcess *process, int64_t *read);

#endif
