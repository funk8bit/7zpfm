/* What the GTK frontend says in a box, and how it ends after an exception
 * nothing caught. */
#ifndef ZPF_GTK_MESSAGE_H
#define ZPF_GTK_MESSAGE_H

#include <gtk/gtk.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// A message box over parent (NULL for none), titled title, modal, as Qt's
// box in the same place is titled; returns once it is closed. The probe
// build may answer it instead (seams.h).
void zpfBox(GtkWindow *parent, const std::string &title, const std::string &text);

// The item a file chooser gave (chosen), its path as the system's bytes taken
// as text, in *path: true. An item with no local path (a location GVfs
// reaches with no local mount) is said instead, in a box over parent titled
// title, and false leaves the caller's field as it was.
bool zpfChosenPath(GtkWindow *parent, const std::string &title, GFile *chosen, std::string *path);

// The built-in Help of topic (zpf_help_text's ZPF_HELP_*), offline, as Qt's
// zpfShowHelp: a box titled "Help" ("helpPage") over parent, modal, sized to
// its text, the text a selectable label ("text", in "textArea"), and OK
// ("ok"); returns once it is closed.
void zpfShowHelp(GtkWindow *parent, int64_t topic);

// The exception being handled, said as upstream's file manager says one that
// nothing caught (FM.cpp: its WinMain catch): on stderr and, where GTK can
// show one, in a box, its text or "Unknown error"; then exit status 1. An
// allocation that failed, here or before, ends at the fatal exit instead
// (core/os/fatal_exit.hpp): its fixed line on stderr, no box.
[[noreturn]] void zpfFatal() noexcept;

// Every GTK signal handler and GLib source callback of the frontend runs its
// body through here. GLib's C frames cannot be unwound by a C++ exception (it
// would end in std::terminate, without the message), so one that leaves a
// body ends 7zpfm as zpfFatal says, as Qt's application ends after one leaves
// an event handler (ZpfApplication::notify).
template <typename Body> auto zpfBarrier(Body &&body) noexcept -> decltype(body()) {
  try {
    return body();
  } catch (...) {
    zpfFatal();
  }
}

// Whether this is the thread the main loop runs on (the one that started
// 7zpfm): a worker's question goes there with zpfOnMain.
bool zpfOnMainThread();

// fn run on the main loop's thread, from a worker, which waits for it there,
// as Qt's blocking queued call; an exception fn throws ends 7zpfm there, as
// one in a Qt slot does (zpfBarrier). On
// that thread itself fn runs at once. g_main_context_invoke is not used: from
// a worker it runs fn on the worker whenever the main thread is between
// iterations. zpfMainCalls counts the calls posted and not yet run, which a
// window that does not yet iterate the loop (an archive's open) runs.
void zpfOnMain(const std::function<void()> &fn);
int zpfMainCalls();

// The nested-loop helper (G-03), written once, as GTK 3's dialog run: a
// window shown modal and transient for its parent, the main loop nested in
// run until finishWith gives the window's answer. Escape and the window's close
// button give cancel. Timers and other sources keep running meanwhile, as
// under Qt's exec(). The probe build may answer the window once it shows
// (seams.h's asking). The window stays the caller's.
class ZpfGtkModal {
public:
  explicit ZpfGtkModal(int cancel) : cancel_(cancel) {}
  ~ZpfGtkModal();
  ZpfGtkModal(const ZpfGtkModal &) = delete;
  ZpfGtkModal &operator=(const ZpfGtkModal &) = delete;
  // The window's answer: the loop ends once its callback has returned.
  void finishWith(int value);
  // A button of the window that gives value.
  void answers(GtkWidget *pressed, int value);
  // Shows window over parent (NULL for none) and waits for its answer.
  int run(GtkWindow *window, GtkWindow *parent);
  bool answered() const { return given_; }
  // What Escape and the close button do instead of giving cancel (the
  // progress window asks first).
  std::function<void()> instead;
  // The window stays shown once answered (Link's dialog, open across its
  // plan's steps); otherwise it is hidden.
  bool keepShown = false;

private:
  static void clicked(GtkButton *pressed, gpointer modal);
  static gboolean closing(GtkWindow *, gpointer modal);
  GMainLoop *loop_ = nullptr;
  int cancel_, value_ = -1;
  bool given_ = false;
};

// A list with the Single-click option activates on one click (GTK's
// single-click-activate), which in GTK also selects a row at once as the
// pointer enters it, so that crossing the list on the way to a button changes
// the selection. child, a row's cell as its factory binds it: its row no
// longer does; zpfHoverSelect selects the row the pointer rests on.
void zpfNoHoverSelect(GtkWidget *child);

// The Single-click option's selection on hover, upstream's LVS_EX_TRACKSELECT:
// the row the pointer rests on is given to select, with the keys held. row
// gives the row at a point of list, -1 for none. The keyboard focus stays
// where it is. A row is taken once: one pressed, or left by a key since, is
// not taken again until the pointer has rested on another or left the list.
void zpfHoverSelect(GtkWidget *list, std::function<int64_t(double x, double y)> row,
                    std::function<void(int64_t row, GdkModifierType held)> select);
// For a dialog's list view or column view of whole rows, selected as a click
// with the keys held selects. takes, when given, says whether the cell under
// the pointer (its factory's child) takes the row; after is told the first
// cell of the row selected.
void zpfHoverSelectRows(GtkWidget *list, std::function<bool(GtkWidget *cell)> takes = {},
                        std::function<void(GtkWidget *cell)> after = {});

// A window's content box with its margins, upstream's dialog spacing.
GtkWidget *zpfDialogBox(GtkOrientation orientation, int spacing);
// Escape closes window, as a dialog's Escape (its close-request).
void zpfEscapeCloses(GtkWindow *window);

// The small question window (G-04), written once, which zpfBox shows too:
// what GtkAlertDialog cannot show, a title and a check box ("check", none
// for empty checkText, its state in and out through *checked). text is
// plain text; buttons and checkText are labels already translated (zpfTr,
// or the core's words), each with its '&' mnemonic, which zpfAsk converts
// (ZpfGtkMenuBar::mnemonic) and does not look up again; the buttons
// "answer0" on, preferred the default (Enter),
// cancel what Escape and the close button answer; the text ("text", in
// "textArea") scrolls down only in a window the screen holds no taller.
// detail, plain text too,
// shows below the text, wrapped as it is ("detail", in "detailArea", which
// scrolls down past 12 lines: the names a Delete or a move out of an archive
// acts on, why the Trash refused an item, what hiding the external-file
// notice does), none for empty. The window is "question" (name, the
// probe's); the index pressed.
int zpfAsk(GtkWindow *parent, const std::string &title, const std::string &text,
           const std::vector<std::string> &buttons, int preferred, int cancel,
           const std::string &checkText = {}, bool *checked = nullptr, const char *name = "question",
           const std::string &detail = {});

#endif
