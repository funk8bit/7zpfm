/* replace_dialog.h — upstream's "Confirm File Replace" (OverwriteDialog.rc)
 * over the core's model (zpfm_replace.h), as Qt's ZpfReplaceDialog: its
 * three lines ("prompt0" to "prompt2"), each file's icon ("icon0",
 * "icon1") and its four lines ("existing", "incoming": folder, name, size,
 * modified), and its six answers in two rows of the "actions" grid
 * ("action0" to "action5", ZPF_R_*), the core's default the window's.
 * Escape and the close button are Cancel. One window serves an
 * operation's successive clashes; it never touches a file. */
#ifndef ZPF_GTK_REPLACE_DIALOG_H
#define ZPF_GTK_REPLACE_DIALOG_H

#include <gtk/gtk.h>

#include "../../abi/replace/zpfm_replace.h"
#include "message.h"

// One clash, as the engine describes it: paths, sizes (-1 unknown) and
// modification times in seconds since the epoch.
struct ZpfReplaceQuestion {
  const char *existing, *incoming;
  int64_t existingSize, incomingSize, existingTime, incomingTime;
  bool timesKnown;
};

class ZpfGtkReplace {
public:
  // extraButtons: Yes to All, No to All and Auto Rename; defaultNo: No the
  // default.
  explicit ZpfGtkReplace(bool extraButtons = true, bool defaultNo = false, GtkWindow *parent = nullptr);
  ~ZpfGtkReplace();
  ZpfGtkReplace(const ZpfGtkReplace &) = delete;
  ZpfGtkReplace &operator=(const ZpfGtkReplace &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  // A clash put to the model: ZPF_R_ASK when the window is to ask (show it
  // or run it), else the remembered answer; -1 when the model refuses it,
  // -2 when it is out of memory.
  int begin(const zpf_replace_file &existing, const zpf_replace_file &incoming);
  int64_t decision() const;
  // Shows the window until it is answered: the decision.
  int64_t run();
  // Asks from an operation's worker, on the main thread, unless a remembered
  // answer applies; times in local time, or in UTC with View > Time > UTC,
  // as upstream's window and the panel show them. ZPF_R_REPLACE,
  // ZPF_R_SKIP, ZPF_R_RENAME or ZPF_R_ABORT, or
  // begin's negative failure (-2, out of memory) for a question that could
  // not be asked, which zpf_replace_answer gives the operation as its result.
  int64_t askFromWorker(const ZpfReplaceQuestion &question);
  // An answer's button pressed (ZPF_R_YES and the others).
  void choose(int action);
  // Escape and the close button: Cancel while asking.
  void reject();

private:
  static void pressedAction(GtkButton *pressed, gpointer self);
  zpf_replace *model_ = nullptr;
  GtkWidget *window_ = nullptr;
  GtkWindow *parent_ = nullptr;
  GtkWidget *files_[2] = {};
  GtkWidget *buttons_[ZPF_R_ACTION_COUNT] = {};
  ZpfGtkModal *modal_ = nullptr;
};

#endif
