/* progress_window.h — how every GTK operation runs, as Qt's
 * operation_worker.h and progress_dialog.cpp: a worker thread per operation
 * (zpfRunWorker) under its window's schedule, its engine callbacks waiting
 * through the core's clock while it is paused (zpf_progress_clock_wait);
 * the window, a modal GtkWindow ("progressWindow") over the core's model,
 * polled every 20 ms with g_timeout_add, as Qt's QTimer: its rows
 * ("label<n>", "value<n>" in the "statistics" grid), the status and the
 * item's two lines ("status", "path", shortened in their middle), a
 * GtkProgressBar ("progress"), the message rows ("messages", a GtkColumnView
 * over the rows) and the buttons ("background", "pause", "cancel"), whose
 * words, states and cancel question are the core's (zpf_progress_buttons),
 * its title the core's (zpf_progress_title_text, zpf_operation_title_text).
 * A question the engine asks on the worker (a password, a file to replace,
 * memory) is put on the main loop's thread with zpfOnMain and asked there in
 * a nested loop (ZpfGtkModal), the worker waiting for its answer. The
 * results (a Test's summary, a hash's "Checksum information") and the drag's
 * "7-Zip: Diagnostic messages" are here too.
 *
 * An operation that cannot start, or that runs out of memory on its worker
 * or in its window's work for it (its rows and updates, the poll's copies,
 * the memory question), ends with its reason; the application goes on. Out
 * of memory making the window (its model, scheduling job and taskbar lease)
 * or saving the password question's Show password ends 7zpfm at the fatal
 * exit (core/os/fatal_exit.hpp). */
#ifndef ZPF_GTK_PROGRESS_WINDOW_H
#define ZPF_GTK_PROGRESS_WINDOW_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "localisation.h"
#include "message.h"
#include "worker_thread.h"
#include "../../abi/archive/zpfm_compression_progress.h"
#include "../../abi/archive/zpfm_memory.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../abi/schedule/zpfm_schedule.h"

#include <functional>
#include <mutex>
#include <new>
#include <string>
#include <vector>

class ZpfGtkPanel;

// Where the password question reads and keeps its Show password, and the
// replace question reads View > Time > UTC (replace_dialog.cpp): the
// window's engine link's settings (the window sets it). Without one the box
// starts unchecked and nothing is kept, and the replace question shows local
// time.
struct ZpfPasswordStore {
  int64_t (*get)(const char *key, int64_t type, ZpfmSetting *out, char *text, int64_t capacity) = nullptr;
  int64_t (*set)(const char *key, int64_t type, const ZpfmSetting *value) = nullptr;
};
ZpfPasswordStore &zpfPasswordSettings();

// Upstream's password question (PasswordDialog.rc), "passwordQuestion": its
// field ("password", shown as the check box "showPassword" says), OK and
// Cancel, asked on the main thread from a worker or there itself. With the
// operation's clock it waits while the cancel question is open and is not
// asked once the operation is cancelled (ZPFM_ERR_ABORTED). Show password
// starts and is kept as the core says for the kind of question
// (zpf_password_show_load and _save). A NUL is refused and the question
// shown again. ZPFM_OK with answer, ZPF_PASSWORD_DECLINED for Cancel,
// ZPFM_ERR_NO_MEM when memory has run out; out of memory saving a changed
// Show password ends 7zpfm at the fatal exit, with no answer given. A clock
// only from a worker.
int64_t zpfAskPassword(GtkWindow *owner, zpf_progress_clock *clock, std::string &answer) noexcept;

// What an operation's events and sizes put in its window, kept from any
// thread until the window shows them (display), as Qt's ZpfProgressEvents.
class ZpfProgressEvents {
public:
  void take(int64_t kind, const char *path, int64_t result);
  // A size observer (ZpfArchiveProgressFn) for this; never cancels.
  static int64_t observe(void *self, const ZpfArchiveProgress *snapshot);

private:
  friend class ZpfGtkProgress;
  std::mutex mutex;
  std::string status, item, title;
  bool sized = false;
  ZpfArchiveProgress sizes{-1, -1, -1, -1, -1, -1};
};

class ZpfGtkProgress {
public:
  // Shows the operation's title on the main window (zpf_progress_main_title_text),
  // empty once its window closes. None in a desktop action's window.
  static std::function<void(const std::string &)> mainTitle;
  // A window titled as given; an operation's (ZPF_OPERATION_*), its title
  // and rows as the core gives them, method naming a hash in an archive.
  ZpfGtkProgress(const std::string &title, GtkWindow *parent);
  ZpfGtkProgress(int64_t operation, GtkWindow *parent, const char *method = nullptr);
  ~ZpfGtkProgress();
  ZpfGtkProgress(const ZpfGtkProgress &) = delete;
  ZpfGtkProgress &operator=(const ZpfGtkProgress &) = delete;
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  GtkWindow *parent() const { return parent_; }
  // Null only when the model's open was refused as an invalid call (out of
  // memory there ends 7zpfm): zpfRunWorker then runs nothing and says so.
  zpf_progress *model() const { return state_; }
  const std::string &title() const { return operation_; }
  zpf_schedule *schedule() const { return scheduling_; }
  // update, displayEvents and addMessage give the model's result; its out of
  // memory (-2) is latched as the window's failure.
  int update(const zpf_progress_update &u, const std::string &status, const std::string &path);
  // What events() holds, with u's counters and time.
  int displayEvents(const zpf_progress_update &u);
  ZpfProgressEvents &events() { return shown_; }
  // Upstream's ShowCompressionInfo (zpf_progress_compression_info_set).
  void showCompressionInfo(bool on);
  // A row the model cannot take is said in a box, once, and the window then
  // does not close by itself, unless cancelled.
  int addMessage(const std::string &text);
  // Out of memory in the window's work for its operation, latched (the
  // first result given; ZPFM_OK while none): zpfRunWorker stops the worker
  // with it and gives it as the operation's result.
  int64_t failure() const { return failure_; }
  void fail(int64_t result);
  void finish();
  // Cancels without asking, when the window goes before its operation ends.
  void cancelNow();
  void refresh();
  // Cancel, Escape and the close button: the core's question while the
  // operation runs, held while it asks ("question", titled as the window);
  // Close at the end.
  void reject();
  // Shows the window and waits until it closes: whether it was cancelled.
  bool run();
  // Whether the window has closed, and closed cancelled.
  bool closed() const { return closed_; }
  bool cancelled() const { return cancelled_; }
  // Ctrl+C and Ctrl+Insert on the rows: the selected rows, or every row.
  void copyMessages();
  // The rows the list shows (each message's lines), its number column's.
  GtkSelectionModel *messageRows() const { return rows_; }
  std::string messageNumber(guint row) const;

private:
  void closeWith(bool cancelled);
  // r, a model write's result, its -2 latched as out of memory.
  int taken(int r);
  GtkWidget *window_ = nullptr;
  GtkWindow *parent_ = nullptr;
  ZpfProgressEvents shown_;
  zpf_progress *state_ = nullptr;
  zpf_schedule *scheduling_ = nullptr;
  int64_t taskbar_ = 0;
  std::string operation_;
  GtkWidget *values_[ZPF_P_FIELD_COUNT] = {}, *labels_[ZPF_P_FIELD_COUNT] = {};
  GtkWidget *status_ = nullptr, *path_ = nullptr, *bar_ = nullptr, *messages_ = nullptr;
  GtkWidget *buttons_[ZPF_P_BUTTON_COUNT] = {};
  GtkStringList *lines_ = nullptr;
  GtkSelectionModel *rows_ = nullptr;
  // The run's wait while the window shows; whether it closed, and how.
  ZpfGtkModal *modal_ = nullptr;
  bool closed_ = false, cancelled_ = false;
  int64_t failure_ = ZPFM_OK;
  bool rowLost_ = false;
};

// One operation on a worker in window: operation on the worker; every 20 ms
// the window's Cancel copied into the flags and update given the
// operation's time; once it returns, the worker joined, done given the same
// time and the window finished. The window shows until it closes; one
// closed early cancels the worker and joins it. Out of memory in update,
// done or the window's own model writes (its failure) stops the worker
// through the flags and is the result. The operation's result.
int64_t zpfRunWorker(ZpfGtkProgress &window, ZpfWorkerFlags &flags, const std::function<int64_t()> &operation,
                     const std::function<void(int64_t activeMs)> &update,
                     const std::function<void(int64_t activeMs)> &done = {});

// One operation's state for its worker: what the engine's callbacks report
// for its window (progress, password and operationEvent are those callbacks,
// ZpfmUpdateCallbacks, with the state as their user), as Qt's.
struct ZpfWorkerState : ZpfWorkerFlags {
  int64_t total = -1, completed = -1, files = -1, filesTotal = -1; // guarded by mutex
  int64_t firstListed = 0;                                         // the first failure listed
  std::mutex mutex;
  zpf_progress_update snapshot(int64_t elapsed);
  ZpfProgressEvents *events = nullptr;
  // What a Test or a hash reports, for its results (zpfShowResults).
  std::vector<std::string> reports;
  // The window the password is asked over, and the password given.
  ZpfGtkProgress *gui = nullptr;
  std::string answer;
  // What the window is to list (guarded by mutex), given it by drain.
  std::vector<std::string> diagnostics;
  void drain(ZpfGtkProgress &window);
  // drain, then the result's own row when the operation stopped at it.
  void report(ZpfGtkProgress &window);
  static int64_t progress(void *p, int64_t filesTotal, int64_t total, int64_t files, int64_t completed);
  static int64_t password(void *p, const char **out);
  static int64_t operationEvent(void *p, int64_t kind, const char *path, int64_t result);
};

// The row a window lists for an operation's event, in the core's words;
// firstListed keeps the first listed failure. Empty when not listed.
inline std::string zpfOperationEvent(int64_t *firstListed, int64_t kind, const char *path, int64_t result) {
  return zpfCoreText(zpf_operation_event_text, firstListed, kind, path, result);
}
// The row a window lists once its operation returned result: the reason,
// when it stopped at it or nothing listed says it; with memory run out even
// for that, the core's own English.
inline std::string zpfOperationResult(int64_t firstListed, int64_t result) {
  try {
    return zpfCoreText(zpf_operation_result_text, firstListed, result);
  } catch (const std::bad_alloc &) {
    return zpfm_strerror(ZPFM_ERR_NO_MEM);
  }
}
// A list of names and values or a Test's summary box, in the core's words
// (zpf_rows_copy_text): rows as part takes them. With result, the core's
// failure is put there instead of thrown.
std::string zpfRowsText(int64_t part, const std::vector<std::string> &rows = {}, int64_t *result = nullptr);

// What a Test or hash shows once its window is done (zpf_progress_results_shown):
// a Test's summary in a box titled title ("testResults", zpfAsk), a hash's
// "Checksum information" list ("checksumInformation": its "results", each
// report a name and a value as the core splits it; Ctrl+C or Ctrl+Insert
// copies the selected rows, Delete removes them; OK and Cancel). Nothing for
// no reports.
void zpfShowResults(GtkWindow *parent, bool hash, const std::string &title,
                    const std::vector<std::string> &reports);
// Upstream's "7-Zip: Diagnostic messages" after a drag whose copy listed
// messages ("dragMessages", PanelDrag.cpp): a row per line, numbered from 0,
// and Close. Nothing for none.
void zpfShowDragMessages(GtkWindow *parent, const std::vector<std::string> &rows);
// Upstream's limit edit with its up-down control (MemDialog.cpp's, the
// Settings page's dictionary limit), as Qt's ZpfLimitSpin (G-12): an entry
// taking digits alone (name) and two buttons (name "Down" and "Up") that
// step between least and most, enabled while the entry is and while the step
// leads somewhere; a value typed may be anything the caller then takes. Its
// address is its signals' data: it stays where it is made.
struct ZpfGtkLimit {
  GtkWidget *field, *lower, *higher;
  int64_t least, most;
  ZpfGtkLimit(const std::string &name, int64_t least, int64_t most);
  ZpfGtkLimit(const ZpfGtkLimit &) = delete;
  ZpfGtkLimit &operator=(const ZpfGtkLimit &) = delete;
  int64_t value() const;
  // The entry enabled or not, its buttons with it.
  void enable(bool on) const;
  // The buttons' state for the value shown.
  void shown() const;
  void stepBy(int64_t by) const;
};
// Upstream's "Memory usage request" (MemDialog.rc), "memoryRequest": shape's
// controls; fills answer, and kept when it is to be repeated
// (zpf_memory_request_answer); false is Cancel. The limit ("limit") is a
// ZpfGtkLimit ("limitDown", "limitUp"), its steps in the arrows' range while
// a value typed may be anything the core takes (G-12).
bool zpfAskMemory(GtkWindow *parent, const ZpfMemoryRequest &request, const ZpfMemoryDialog &shape,
                  ZpfMemoryAnswer &answer, ZpfMemoryAnswer &kept);
// The worker's memory request function for one operation, asked over its
// window; an answer kept repeats without asking. Out of memory asking it
// refuses, and is the operation's failure in flags.
class ZpfMemoryRequestScope {
  ZpfGtkProgress *progressWindow;
  ZpfWorkerFlags &workerFlags;
  ZpfMemoryAnswer kept{};
  static int64_t ask(void *self, const ZpfMemoryRequest *request, ZpfMemoryAnswer *answer);

public:
  ZpfMemoryRequestScope(ZpfGtkProgress *progress, ZpfWorkerFlags &worker)
      : progressWindow(progress), workerFlags(worker) {
    zpf_memory_request_install(ask, this);
  }
  ~ZpfMemoryRequestScope() { zpf_memory_request_install(nullptr, nullptr); }
  ZpfMemoryRequestScope(const ZpfMemoryRequestScope &) = delete;
};

// verify.cpp: one operation on a worker in window, as Qt's sevenzip_menu.cpp
// run(): operation given the engine's callbacks, state their user (what a
// Test or a hash reports goes to state.reports); every 20 ms the window shows
// its events and rows, and once it returns its result's row. Its result;
// with itemRows, how many rows its items listed before that row (a drag's
// messages), or by the time its window closed early.
int64_t zpfRunOperation(ZpfGtkProgress &window, ZpfWorkerState &state,
                        const std::function<int64_t(const ZpfmUpdateCallbacks *)> &operation,
                        int64_t *itemRows = nullptr);
// Test ("Test") of panel's items of what, as the File menu and the toolbar
// run it (Qt's zpfVerifyDialog): the operated items, every item when none is
// (ZPFM_SEL_OPERATED_SMART), or as the 7-Zip submenu runs it, the operated
// ones alone (ZPFM_SEL_OPERATED); a hash's method names it otherwise. Names
// that cannot be read start nothing, said in a box. names and folder, when
// given, are the items and the folder on disk they are below in place of
// panel's (the desktop action's archives of several folders).
void zpfVerify(ZpfGtkPanel *panel, const char *method, GtkWindow *parent,
               int64_t what = ZPFM_SEL_OPERATED_SMART, const std::vector<std::string> *names = nullptr,
               const char *folder = nullptr);
// The 7-Zip submenu's checksum test of panel's operated items (Qt's
// "checksum_test"): each checksum file's entries checked, a Test's summary
// after it, titled as the core titles it on disk or in an archive.
void zpfChecksumTest(ZpfGtkPanel *panel, GtkWindow *parent);
// The 7-Zip submenu's "SHA-256 -> name.sha256" of panel's operated items
// (Qt's "generate"), as the core plans it ("kHash_Generate_SHA256"): the
// file written at once where the plan names, merged into an existing one as
// the plan says, in its progress window with no results after; then the
// panel the plan names listed again (other, while both panels show), unless
// panel has since shown another folder. A plan that fails is said in a box
// titled "Checksum".
void zpfChecksumGenerate(ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent);

#endif
