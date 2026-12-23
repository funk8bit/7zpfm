/* The GTK frontend's seams: empty in the application, set only by the probe
 * build (zpf_fm_gtk_probes) and the scenario adapter (zpf_scenario_gtk),
 * both of the project's tests, before main runs, as Qt's
 * zpfMainHook. A seam does nothing until a test sets it. */
#ifndef ZPF_GTK_SEAMS_H
#define ZPF_GTK_SEAMS_H

#include <gtk/gtk.h>

class ZpfGtkProgress;
class ZpfGtkWindow;
struct ZpfmBenchOptions;
struct ZpfCommandPlan;

struct ZpfGtkSeams {
  // Whether the window's engine context is refused, as running out of
  // memory would refuse it.
  bool (*refuseContext)() = nullptr;
  // A message box about to show: true when the probe answered it, which then
  // does not show.
  bool (*box)(const char *text) = nullptr;
  // A window asking (Select... and Deselect...'s mask, Folders History, a
  // question, an operation's question or results, ZpfGtkModal's) has shown
  // and is about to wait: the probe answers it through its widgets.
  void (*asking)(GtkWindow *window) = nullptr;
  // A chooser a "..." opens (operations.h's zpfChooseFolder, the Options
  // pages' folder and program choosers, Extract's folder chooser, Add's
  // Browse) is to show: true when the probe answered it instead, with
  // *chosen the folder or file chosen (a new reference) or NULL for its
  // Cancel; it reads what the chooser shows from the GtkFileDialog.
  bool (*choosing)(GtkFileDialog *chooser, GFile **chosen) = nullptr;
  // An operation's progress window is made, before its worker starts: the
  // probe acts on it through its widgets and its model.
  void (*progress)(ZpfGtkProgress *window) = nullptr;
  // A listing's window (a Flat View listing on disk, a Tree view listing or
  // change, View's folder totals) or an archive's "Opening archive" is to
  // show: with the seam set it shows at once, an archive's before its open
  // starts, and then the probe answers it through its widgets (its Cancel,
  // "cancel").
  void (*waiting)(GtkWindow *window) = nullptr;
  // Before the panel opens, outside the main loop: a probe throws here.
  void (*opening)() = nullptr;
  // The window has shown, with its panels and its commands.
  void (*shown)(ZpfGtkWindow *window) = nullptr;
  // What the start says once the window shows (the plan's warnings, then
  // the language's error: zpfStartWarnings, zpfLanguageWarning) is due:
  // true when the probe takes plan to say it itself later, as the scenario
  // adapter does after a step has loaded its language.
  bool (*starting)(ZpfCommandPlan *plan) = nullptr;
  // A Benchmark run is to start with *options: the probe may change them (a
  // shorter workload) before it starts.
  void (*benchmarking)(ZpfmBenchOptions *options) = nullptr;
  // A drop's menu (a right-button drag's, file_clipboard.cpp) is to show:
  // true when the probe answered it instead, with *chosen the target of the
  // item it chose (a ZPF_DROP_MENU_* bit, 0 for Cancel); it reads the items'
  // words from menu.
  bool (*dropMenu)(GMenuModel *menu, int64_t *chosen) = nullptr;
  // Whether Shift is held as a command is chosen (Delete's) or the File
  // menu opens: the probe's answer instead of the keyboard's, which no
  // input of the probe's sets on the wrapper's display.
  bool (*shiftHeld)() = nullptr;
  // An item is to move to the Trash (Delete's run, on its worker): a result
  // other than ZPFM_OK is the move's instead, as the core's would be (out of
  // memory, say); ZPFM_OK lets the core move it.
  int64_t (*trashing)(const char *name) = nullptr;
  // How long Compress and email waits for the mail program, in milliseconds,
  // in place of ZPF_MAIL_WAIT_MS: a test's shorter wait.
  int64_t (*mailWait)() = nullptr;
};
ZpfGtkSeams &zpfGtkSeams();

#endif
