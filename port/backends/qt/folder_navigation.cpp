// ZpfFolderModel (folder_model.h): where the panel is and how it moves, the
// core's route; an archive's open on a worker with its window; places and
// the folders history.
#include "folder_model.h"
#include "engine_text.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "engine_error.h"
#include "operation_worker.h"
#include "archive/zpfm_open.h"
#include "naming/zpfm_naming.h"
#include "places/zpfm_places.h"
#include "localisation.h"
#include "plain_message.h"
#include "../../abi/progress/zpfm_progress.h"
#include "../../core/os/fatal_exit.hpp"
#include <QApplication>
#include <QProgressDialog>
#include <QCloseEvent>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QLabel>
#include <QTimer>
#include <atomic>
#include <thread>
#include <QByteArray>
#include <QCoreApplication>
#include <QStringList>
#include "../../abi/flat/zpfm_flat.h"
#include "folder_metadata.h"

namespace {
// The "Opening archive" window, as upstream's in wait mode (ProgressDialog2.cpp):
// its Cancel, Escape and close button ask "Are you sure you want to cancel?"
// first. The question is the core's window model's (zpf_progress_cancel_begin
// and _resolve, as an operation's window): one at a time, the open waiting at
// its next check while it is open (zpf_progress_clock_wait), and a Yes a
// cancel even when the open ended meanwhile.
class OpeningWindow : public QProgressDialog {
public:
  zpf_progress *const model;
  explicit OpeningWindow(zpf_progress *progress)
      : QProgressDialog(zpfTr("Opening archive"), zpfTr("Cancel"), 0, 0, QApplication::activeWindow()),
        model(progress) {
    setObjectName("ZpfOpeningProgress");
    // QProgressDialog's Cancel and Escape cancel at once: they ask first.
    disconnect(this, SIGNAL(canceled()), this, SLOT(cancel()));
    connect(this, &QProgressDialog::canceled, this, &OpeningWindow::reject);
  }
  void reject() override {
    if (zpf_progress_cancel_begin(model) != 0)
      return;
    const auto answer =
        zpfQuestion(this, zpfTr("Opening archive"), zpfTr("Are you sure you want to cancel?"),
                    QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, QMessageBox::Yes);
    zpf_progress_cancel_resolve(model, answer == QMessageBox::Yes ? 1 : 0);
  }
  zpf_progress_info info() const {
    zpf_progress_info out{};
    zpf_progress_get(model, &out);
    return out;
  }

protected:
  void closeEvent(QCloseEvent *event) override {
    event->ignore();
    reject();
  }
};

// A Flat View listing on disk, or a folder listed as a tree with the folders
// the panel expanded there (title says which): its window shows once the
// listing has taken half a second, with Cancel alone, as Tree view's changes
// and View's folder totals (DIVERGENCES.md; 7zFM lists with no window). Until
// it shows nothing the user does reaches the panels; then its events every
// 50 ms, as the core asks between entries.
struct ListingWindow {
  QProgressDialog window;
  QElapsedTimer started, ran;
  ListingWindow(const QString &folder, const QString &title)
      : window(QString(), zpfTr("Cancel"), 0, 0, QApplication::activeWindow()) {
    window.setObjectName("ZpfListingProgress");
    // The folder's name: plain text, shortened in its middle.
    auto *label = new QLabel(&window);
    label->setTextFormat(Qt::PlainText);
    label->setText(label->fontMetrics().elidedText(folder, Qt::ElideMiddle, 400));
    window.setLabel(label);
    zpfSetWindowTitle(&window, title);
    window.setWindowModality(Qt::ApplicationModal);
    started.start();
  }
  ~ListingWindow() {
    window.reset();
    window.hide();
  }
  static int64_t cancel(void *opaque) {
    auto &at = *static_cast<ListingWindow *>(opaque);
    if (!at.window.isVisible()) {
      if (at.started.elapsed() < ZpfFolderModel::waitWindowDelay)
        return 0;
      at.window.show();
    }
    if (!at.ran.isValid() || at.ran.elapsed() >= 50) {
      QApplication::processEvents();
      at.ran.start();
    }
    return at.window.wasCanceled() ? 1 : 0;
  }
};

// Runs one archive open on a worker thread with a context of its own, so the UI
// thread keeps using the displayed folder's context while it waits for prompts.
// The new context is returned in *context, also on failure for its message.
// Its password is asked for once, and one that fails is reported as a wrong
// password (zpf_password_run). When the operation sets *settled, the engine
// has asked its own passwords (a nested archive): its result is given as it is
// and its questions are not counted.
int64_t
openArchive(const ZpfEngineLink *link,
            const std::function<int64_t(ZpfmCtx *, const ZpfmReadCallbacks *, ZpfmFolder **)> &operation,
            ZpfmFolder **out, std::shared_ptr<ZpfmCtx> *context, int64_t (*cancel)(void *) = nullptr,
            void *opaque = nullptr, int *prompts = nullptr, const bool *settled = nullptr) {
  ZpfmCtx *ctx = nullptr;
  if (const auto opened = ZPF_CALL(link, open)(nullptr, &ctx); opened != ZPFM_OK || !ctx) {
    if (ctx)
      ZPF_CALL(link, close)(ctx);
    return opened != ZPFM_OK ? opened : ZPFM_ERR_INTERNAL;
  }
  const auto close = ZPF_CALL(link, close);
  *context = std::shared_ptr<ZpfmCtx>(ctx, [close](ZpfmCtx *owned) { close(owned); });
  zpf_progress *progress = nullptr;
  if (zpf_progress_open(ZPF_PROGRESS_ABI_VERSION, &progress) != 0 || !progress)
    return ZPFM_ERR_NO_MEM;
  const std::unique_ptr<zpf_progress, void (*)(zpf_progress *)> owned(progress, zpf_progress_close);
  OpeningWindow dialog(progress);
  dialog.setWindowModality(Qt::ApplicationModal);
  struct State {
    OpeningWindow *dialog;
    zpf_progress_clock *clock;
    std::atomic<bool> cancel{false}, done{false};
    QByteArray password;
    const std::function<int64_t(ZpfmCtx *, const ZpfmReadCallbacks *, ZpfmFolder **)> *operation;
    ZpfmCtx *ctx;
    ZpfmFolder **out;
    const bool *settled;
    // The open; a nested archive's own questions settle it.
    static int64_t attempt(void *p, const ZpfmReadCallbacks *cb, int64_t *final) noexcept {
      auto &s = *static_cast<State *>(p);
      int64_t r;
      try {
        r = (*s.operation)(s.ctx, cb, s.out);
      } catch (...) {
        r = zpfExceptionResult();
      }
      if (s.settled && *s.settled)
        *final = 1;
      return r;
    }
  } state{&dialog, zpf_progress_clock_of(progress), false, false, {}, &operation, ctx, out, settled};
  ZpfmReadCallbacks callbacks{sizeof(callbacks), &state,
                              [](void *p, int64_t, int64_t, int64_t, int64_t) -> int64_t {
                                auto &s = *static_cast<State *>(p);
                                // Held while the cancel question is open.
                                return s.cancel || zpf_progress_clock_wait(s.clock) != ZPFM_OK ? 1 : 0;
                              },
                              [](void *p, const char **out) -> int64_t {
                                auto &s = *static_cast<State *>(p);
                                // A cancelled open asks nothing. With the
                                // open's clock the question waits for a
                                // cancel question begun since this check,
                                // and is not asked after its Yes.
                                if (s.cancel || zpf_progress_clock_wait(s.clock) != ZPFM_OK)
                                  return ZPFM_ERR_ABORTED;
                                const auto r = zpfAskPassword(s.dialog, s.clock, s.password);
                                if (r == ZPFM_OK)
                                  *out = s.password.constData();
                                return r;
                              }};
  int64_t result = ZPFM_ERR_INTERNAL;
  int64_t asked = 0;
  if (ZpfFolderModel::openingWindowMade)
    ZpfFolderModel::openingWindowMade(&dialog);
  std::thread worker;
  const auto started = zpfStartThread(worker, [&] {
    result = zpf_password_run(&callbacks, State::attempt, &state, &asked);
    state.done = true;
  });
  // An open whose worker cannot start fails with its reason.
  if (started != ZPFM_OK)
    return started;
  // The window shows once the open has taken half a second, as upstream's
  // (kCreateDelay); until then only the open's own questions take input.
  QElapsedTimer waited;
  waited.start();
  QEventLoop wait;
  QTimer poll;
  QObject::connect(&poll, &QTimer::timeout, [&] {
    if (cancel && cancel(opaque))
      state.cancel = true;
    if (state.done || waited.elapsed() >= ZpfFolderModel::waitWindowDelay)
      wait.quit();
    if (state.done && dialog.info().state != ZPF_P_CONFIRMING)
      dialog.accept();
  });
  poll.start(10);
  if (!state.done)
    wait.exec(QEventLoop::ExcludeUserInputEvents);
  // Cancellation requests cooperative abort; continue dispatching password callbacks until joined.
  while (!state.done)
    dialog.exec();
  worker.join();
  zpf_progress_finish(progress);
  // A Yes to the cancel question while the open ended is a cancel.
  if (dialog.info().cancelled)
    state.cancel = true;
  if (prompts)
    *prompts = settled && *settled ? 0 : static_cast<int>(asked);
  if (state.cancel && result == ZPFM_OK) {
    ZPF_CALL(link, folder_close)(ctx, *out);
    *out = nullptr;
    return ZPFM_ERR_ABORTED;
  }
  return result;
}
} // namespace

int ZpfFolderModel::waitWindowDelay = int(ZPF_WAIT_WINDOW_MS);
std::function<void(QDialog *)> ZpfFolderModel::openingWindowMade;

bool ZpfFolderModel::openFolder(const QString &absPath, QString *error) {
  return openFolder(absPath, error, -1);
}
// A path opened afresh: what the panel showed, and its archive levels, are
// left first. reach -1 opens the path exactly.
bool ZpfFolderModel::openFolder(const QString &absPath, QString *error, int64_t reach) {
  if (!closeFolder()) {
    last_error_ = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, absPath, last_error_);
    if (error)
      *error = last_error_;
    return false;
  }
  const QByteArray text = absPath.toUtf8();
  return go(routeRequest(ZPF_ROUTE_GO_PATH, text, {}, reach < 0 ? ZPF_NAVIGATION_EXACT : reach, false),
            absPath, error);
}

QString ZpfFolderModel::openErrorsText(ZpfmCtx *ctx, ZpfmFolder *folder, int64_t *result) const {
  *result = ZPFM_OK;
  if (!link_ || !ctx || !ZPF_HAS(link_, open_errors_text))
    return {};
  QByteArray scratch;
  return QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t capacity) {
        return ZPF_CALL(link_, open_errors_text)(ctx, folder, zpfTextLookup, &scratch, out, capacity);
      },
      result));
}

std::function<void(const QString &)> ZpfFolderModel::openErrorShower;

// As upstream's panel does once it has opened an archive, say what could not
// be opened inside it, such as a member that is not of the type its name says.
// Errors that cannot be read (out of memory: the archive chooses their length)
// are said by the reason in their place.
void ZpfFolderModel::showOpenErrors() {
  if (!openErrorShower || !folder_)
    return;
  int64_t read = ZPFM_OK;
  const auto text = openErrorsText(ctx_, folder_, &read);
  if (read != ZPFM_OK)
    openErrorShower(zpfEngineError(read));
  else if (!text.isEmpty())
    openErrorShower(text);
}

std::function<int64_t(ZpfRoute *, int64_t)> ZpfFolderModel::levelLeaver;

// Leaving nested archives, as the core plans it (zpf_route_leave_plan):
// innermost first, each changed one asked about, as upstream asks when it
// closes a level; the core releases a level when the panel no longer shows it
// (zpf_route_leave), discarding a modified copy the user did not update. A
// plan that cannot go on (out of memory) leaves the rest as they were.
int64_t ZpfFolderModel::leaveArchiveLevels(int keep) {
  const int64_t leaving = route_ ? zpf_route_depth(route_) - 1 - keep : 0;
  if (leaving <= 0)
    return ZPFM_OK;
  if (levelLeaver)
    return levelLeaver(route_, leaving);
  // Nothing asks: each changed level is left as No leaves it.
  QByteArray scratch;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = zpf_route_leave_plan(route_, 0, leaving, zpfTextLookup, &scratch, &plan, &step);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE)
    r = zpf_command_plan_next(plan, ZPF_PLAN_NO, nullptr, zpfTextLookup, &scratch, &step);
  zpf_command_plan_free(plan);
  return r;
}
QString ZpfFolderModel::routeText(int64_t field) const {
  return QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t capacity) { return zpf_route_text(route_, field, out, capacity); }));
}

bool ZpfFolderModel::closeFolder(bool left) {
  // A leave that cannot go on (out of memory) closes nothing: the levels
  // stay held and shown, a changed copy with them.
  if (folder_ && !left)
    if (const int64_t r = leaveArchiveLevels(-1); r != ZPFM_OK) {
      navigation_result_ = r;
      last_error_ = zpfEngineError(r);
      return false;
    }
  if (!folder_) {
    metadata_.reset();
    return true;
  }
  beginResetModel();
  ZPF_CALL(link_, folder_close)(ctx_, folder_);
  folder_ = nullptr;
  useContext(baseCtx_);
  shown_.reset();
  inspectionFormat_.clear();
  inspectionRoot_.clear();
  // A route that shows nothing: the levels left end their holds. It is a
  // small allocation that has to work: one that fails takes the fatal exit.
  ZpfRoute *nothing = nullptr;
  if (zpf_route_new(&nothing) != ZPFM_OK)
    zpf::out_of_memory_exit();
  // Every level was left: nothing refuses the route (zpf_route_adopt).
  if (zpf_route_adopt(route_, nothing) != ZPFM_OK)
    zpf_route_free(nothing);
  table_ = nullptr;
  columns_.clear();
  order_.clear();
  num_items_ = 0;
  dots_ = false;
  treeShown_ = false;
  // Nothing is listed: no listing's warning stays.
  refreshWarning_.clear();
  displayWarning_.clear();
  endResetModel();
  // The captions and the catalogue the columns borrowed go once the reset
  // has ended and no view reads them (show() replaces them within its own).
  metadata_.reset();
  emit folderChanged();
  return true;
}

/* ---------------------------------------------------------------- navigation
 * Where the panel is, is the core's route (zpfm_navigation.h): Enter, Up, a
 * path the user gave and Refresh are each one route open, and the panel
 * shows its folder. An injected engine (tests) is navigated by plain paths and
 * the PATH and PARENT folder props. The sort triple is panel-level state
 * upstream and survives the move. */

bool ZpfFolderModel::nativeIdentities() const {
  return link_ && ZPF_CALL(link_, folder_open) == &zpfm_folder_open;
}
// An archive's identity, which every change to it is bound to; none for a
// folder on disk or an injected engine (an engine loaded as a library). For
// an archive view of the linked engine a capture that fails (the archive
// changed since or while it was opened, or out of memory) gives its result
// in *failure: such a view would change the file now at its path.
ZpfFolderModel::OperationIdentity ZpfFolderModel::captureIdentity(ZpfmFolder *folder, int64_t provider,
                                                                  int64_t *failure) const {
  *failure = ZPFM_OK;
  if (!nativeIdentities())
    return {};
  ZpfOperationIdentity *out = nullptr;
  const int64_t captured = zpf_operation_identity_capture(folder, &out);
  if (captured == ZPFM_OK)
    return OperationIdentity(out, zpf_operation_identity_free);
  const bool archive = provider == ZPFM_PROVIDER_ARCHIVE_ROOT || provider == ZPFM_PROVIDER_ARCHIVE_INSIDE;
  if (captured != ZPFM_ERR_NOT_SUPPORTED)
    *failure = captured;
  else if (archive)
    *failure = ZPFM_ERR_CHANGED;
  return {};
}
ZpfRouteRequest ZpfFolderModel::routeRequest(int64_t kind, const QByteArray &text, const QByteArray &format,
                                             int64_t reach, bool folder) const {
  // Flat View does not apply in Tree view (zpf_list_mode_flat).
  const int64_t flat = zpf_list_mode_flat(treeMode_ ? ZPF_LIST_MODE_TREE : ZPF_LIST_MODE_DETAILS);
  return {sizeof(ZpfRouteRequest),
          kind,
          text.constData(),
          format.constData(),
          reach,
          folder ? 1 : 0,
          flat ? flatSettings_.disk : 0,
          flat ? flatSettings_.archive : 0};
}
ZpfFolderModel::OperationIdentity ZpfFolderModel::operationIdentity() const {
  return shown_;
}
bool ZpfFolderModel::inspection() const {
  if (!nativeIdentities())
    return !inspectionFormat_.isEmpty();
  return shown_ &&
         (!identityText(shown_, ZPF_OPERATION_IDENTITY_FORMAT).isEmpty() || zpf_route_depth(route_) > 1);
}
QString ZpfFolderModel::identityText(const OperationIdentity &id, int64_t field) {
  const char *value = nullptr;
  return id && zpf_operation_identity_get(id.get(), field, &value) == ZPFM_OK ? QString::fromUtf8(value)
                                                                              : QString();
}
QString ZpfFolderModel::folderProp(int64_t prop) const {
  if (!folder_ || !link_)
    return QString();
  ZpfmProp p;
  if (zpf_read_text(propText_, &p, ZPF_CALL(link_, folder_get_prop), folder_, prop) != ZPFM_OK ||
      p.kind != ZPFM_KIND_STR || !p.v.str)
    return QString(); /* unanswered, or KIND_NONE at the virtual top */
  return QString::fromUtf8(p.v.str);
}
QString ZpfFolderModel::folderPath() const {
  if (!folder_)
    return QString();
  return nativeIdentities() ? routeText(ZPF_ROUTE_PATH) : folderProp(ZPFM_FOLDER_PROP_PATH);
}

QString ZpfFolderModel::restorePath() const {
  if (!folder_)
    return QString();
  return nativeIdentities() ? routeText(ZPF_ROUTE_RESTORE) : folderProp(ZPFM_FOLDER_PROP_PATH);
}

QString ZpfFolderModel::spacePath() const {
  if (!folder_ || !nativeIdentities())
    return folderPath();
  return QString::fromUtf8(zpfSizedBytes(
      [&](char *out, int64_t capacity) { return zpf_space_path(route_, folder_, out, capacity); }));
}

bool ZpfFolderModel::hasParent() const {
  return !parentPath().isEmpty();
}

QString ZpfFolderModel::parentPath() const {
  if (!folder_)
    return QString();
  return nativeIdentities() ? routeText(ZPF_ROUTE_PARENT) : folderProp(ZPFM_FOLDER_PROP_PARENT);
}

QString ZpfFolderModel::titleText() const {
  const QString title = nativeIdentities() ? routeText(ZPF_ROUTE_TITLE) : addressText();
  return title.isEmpty() ? QStringLiteral("7zpfm") : title;
}

QString ZpfFolderModel::addressText() const {
  if (providerKind() == ZPFM_PROVIDER_VOLUMES)
    return zpfFrontendText(ZPF_FRONTEND_TEXT_VOLUMES);
  if (nativeIdentities())
    return folder_ ? routeText(ZPF_ROUTE_ADDRESS) : QString();
  const QString identity = folderPath();
  if (identity.isEmpty() || identity == QLatin1String("/")) {
    return identity;
  }
  return identity + QLatin1Char('/'); /* upstream 7zFM's address carries a trailing separator */
}

// Moves the panel as request says. The levels it leaves are asked about
// first; an open that may read an archive runs on a worker with a progress
// window, which asks for passwords; a failure leaves the panel as it was.
// state (may be null) marks and focuses the new listing.
bool ZpfFolderModel::go(const ZpfRouteRequest &request, const QString &shown, QString *error,
                        const ZpfDisplayState *state, const ZpfRoute *from) {
  navigation_result_ = ZPFM_ERR_INTERNAL;
  navigation_prompts_ = 0;
  navigation_open_errors_.clear();
  navigation_detail_.clear();
  navigation_failed_.clear();
  // Each refusal is this move's, with its result.
  auto refuse = [&](int64_t result, const QString &why) {
    navigation_result_ = result;
    last_error_ = why;
    if (error)
      *error = why;
    return false;
  };
  if (!link_ || !ctx_)
    return refuse(ZPFM_ERR_INVALID_ARG, zpfTr("no engine link/context bound"));
  // Nor while View counts the folder's totals (countOperatedFolders).
  if (navigating_ || counting_)
    return refuse(ZPFM_ERR_NOT_SUPPORTED, zpfTr("This panel is already opening a folder."));
  if (!nativeIdentities())
    return goPlain(request, shown, error, state);
  struct Busy {
    bool &flag;
    explicit Busy(bool &f) : flag(f) { flag = true; }
    ~Busy() { flag = false; }
  } busy(navigating_);
  const int64_t leaving = zpf_route_leaving(route_, &request);
  if (leaving < 0)
    return refuse(leaving, zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, zpfEngineError(leaving)));
  // A leave that cannot go on (out of memory) stops the move before it opens
  // anything: the levels stay held and shown, as after a move that does not
  // open.
  if (leaving > 0)
    if (const int64_t left = leaveArchiveLevels(int(zpf_route_depth(route_) - 1 - leaving));
        left != ZPFM_OK) {
      navigation_failed_ = shown;
      return refuse(left, zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, zpfEngineError(left)));
    }
  // As upstream's CFSFolder::Init sets its notification before LoadItems, the
  // folder is watched before it is listed, so that a change made meanwhile
  // is seen; the watches are set again for the folder reached. A
  // refresh stays where it is, already watched.
  if (request.kind != ZPF_ROUTE_GO_REFRESH)
    armWatches(&request);
  // From here every way out sets the watches (rebuildWatches), which take
  // how long the listing took.
  listing_.start();
  ZpfmFolder *folder = nullptr;
  ZpfRoute *reached = nullptr;
  ContextRef next = ctxRef_;
  int64_t prompts = 0;
  int64_t r;
  const ZpfRoute *source = from ? from : route_;
  if (zpf_route_reads_archive(source, &request) == 1 &&
      qobject_cast<QApplication *>(QCoreApplication::instance())) {
    // The core asks for passwords itself (zpf_route_open).
    const bool settled = true;
    r = openArchive(
        link_,
        [&](ZpfmCtx *ctx, const ZpfmReadCallbacks *cb, ZpfmFolder **out) {
          zpf_route_free(reached);
          reached = nullptr;
          return zpf_route_open(source, ctx, &request, cb, out, &reached, &prompts);
        },
        &folder, &next, flatCancel_, flatCancelData_, nullptr, &settled);
  } else {
    // A Flat View listing on disk shows its window, unless its caller has
    // one.
    std::unique_ptr<ListingWindow> listing;
    if (request.flat && !flatCancel_ && qobject_cast<QApplication *>(QCoreApplication::instance()))
      listing = std::make_unique<ListingWindow>(shown, zpfTr("Flat View"));
    struct Cancel {
      int64_t (*cancel)(void *);
      void *opaque;
    } cancel{listing ? &ListingWindow::cancel : flatCancel_, listing ? listing.get() : flatCancelData_};
    const ZpfmReadCallbacks callbacks{sizeof(callbacks), &cancel,
                                      [](void *p, int64_t, int64_t, int64_t, int64_t) -> int64_t {
                                        const auto *c = static_cast<Cancel *>(p);
                                        return c->cancel && c->cancel(c->opaque) ? 1 : 0;
                                      },
                                      nullptr};
    r = zpf_route_open(source, ctx_, &request, &callbacks, &folder, &reached, &prompts);
  }
  navigation_prompts_ = int(prompts);
  if (r != ZPFM_OK || !folder) {
    // The panel shows what it showed: so are its watches.
    rebuildWatches();
    zpf_route_free(reached);
    const int64_t failed = r != ZPFM_OK ? r : ZPFM_ERR_INTERNAL;
    // What the handlers said, read as the detail below is: errors that cannot
    // be had for memory refuse the open as out of memory; another failure is
    // said in their place.
    if (r == ZPFM_ERR_NO_FORMAT) {
      int64_t read = ZPFM_OK;
      navigation_open_errors_ = openErrorsText(next.get(), nullptr, &read);
      if (read == ZPFM_ERR_NO_MEM)
        return refuse(read, zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, zpfEngineError(read)));
      if (read != ZPFM_OK)
        navigation_open_errors_ = zpfEngineError(read);
    }
    // Said as upstream says it: the reason, and the engine's detail. A detail
    // that cannot be had for memory (it is as long as the engine made it)
    // refuses the open as out of memory; another failure is said in its place.
    QString reason = zpfEngineError(failed);
    int64_t told = ZPFM_OK;
    QString detail = messageText(next.get(), &told);
    if (told == ZPFM_ERR_NO_MEM)
      return refuse(told, zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, zpfEngineError(told)));
    if (told != ZPFM_OK)
      detail = zpfEngineError(told);
    navigation_detail_ = detail;
    navigation_failed_ = shown;
    if (!detail.isEmpty())
      reason += zpfTr(": %1").arg(detail);
    return refuse(failed, zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, reason));
  }
  // The open succeeded: show() says the move's result, ZPFM_OK once the
  // folder is shown, or the reason it refused.
  if (show(folder, next, reached, error, state))
    return true;
  // Refused after the open: the panel shows what it showed, so are its
  // watches.
  rebuildWatches();
  return false;
}

// An injected engine: plain paths, its folder props and the bound context. A
// file opened with a type keeps that type for the paths below it.
bool ZpfFolderModel::goPlain(const ZpfRouteRequest &request, const QString &shown, QString *error,
                             const ZpfDisplayState *state) {
  QString target;
  const QString given = QString::fromUtf8(request.format ? request.format : "");
  switch (request.kind) {
  case ZPF_ROUTE_GO_PATH:
    target = QString::fromUtf8(request.text);
    break;
  case ZPF_ROUTE_GO_CHILD: {
    const QString name = QString::fromUtf8(request.text);
    const QString here = folderPath();
    target = providerKind() == ZPFM_PROVIDER_VOLUMES ? name
             : here == QLatin1String("/")            ? "/" + name
                                                     : here + "/" + name;
    break;
  }
  case ZPF_ROUTE_GO_PARENT:
    target = parentPath();
    break;
  default:
    target = folderPath();
    break;
  }
  QString type = given;
  if (type.isEmpty() && !inspectionRoot_.isEmpty() &&
      (target == inspectionRoot_ || target.startsWith(inspectionRoot_ + '/')))
    type = inspectionFormat_;
  const bool flat = request.flat && type.isEmpty() && target != QLatin1String(ZPFM_PATH_VOLUMES);
  ZpfmFolder *folder = nullptr;
  const QByteArray path = target.toUtf8();
  // Watched before it is listed, as go() watches it.
  if (!target.isEmpty() && request.kind != ZPF_ROUTE_GO_REFRESH) {
    const ZpfRouteRequest watched{
        sizeof(watched), ZPF_ROUTE_GO_PATH, path.constData(), "", ZPF_NAVIGATION_NEAREST, 0, 0, 0};
    armWatches(&watched);
  }
  // As go() times its listing.
  listing_.start();
  int64_t r = ZPFM_ERR_NOT_FOUND;
  if (!target.isEmpty() && !type.isEmpty())
    r = zpf_open_format(ctx_, path.constData(), type.toUtf8().constData(), nullptr, &folder);
  else if (!target.isEmpty() && flat)
    r = zpf_flat_open(ctx_, path.constData(), 1, flatCancel_, flatCancelData_, &folder);
  else if (!target.isEmpty())
    r = ZPF_CALL(link_, folder_open)(ctx_, path.constData(), &folder);
  // An open that succeeded: show() says the move's result.
  if (r != ZPFM_OK || !folder) {
    navigation_result_ = r != ZPFM_OK ? r : ZPFM_ERR_INTERNAL;
    rebuildWatches();
    QString reason = zpfEngineError(navigation_result_);
    // The engine's detail as go() says it.
    int64_t told = ZPFM_OK;
    QString detail = messageText(ctx_, &told);
    if (told == ZPFM_ERR_NO_MEM) {
      navigation_result_ = told;
      reason = zpfEngineError(told);
      detail.clear();
    } else if (told != ZPFM_OK) {
      detail = zpfEngineError(told);
    }
    if (!detail.isEmpty())
      reason += zpfTr(": %1").arg(detail);
    const QString why = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown, reason);
    last_error_ = why;
    if (error)
      *error = why;
    return false;
  }
  if (!show(folder, ctxRef_, nullptr, error, state)) {
    rebuildWatches();
    return false;
  }
  flat_ = flat;
  inspectionFormat_ = type;
  if (type.isEmpty())
    inspectionRoot_.clear();
  else if (!given.isEmpty())
    inspectionRoot_ = target;
  return true;
}

// The panel shows an opened folder: its listing, columns, the sort kept and
// the marks and focus the move leaves are read or applied first, so a
// failure leaves the panel as it was.
bool ZpfFolderModel::show(ZpfmFolder *folder, std::shared_ptr<ZpfmCtx> next, ZpfRoute *reached,
                          QString *error, const ZpfDisplayState *state) {
  // A refusal ends the move with its result; the panel shows what it showed.
  auto refuse = [&](int64_t result, const QString &why) {
    ZPF_CALL(link_, folder_close)(next.get(), folder);
    zpf_route_free(reached);
    navigation_result_ = result;
    last_error_ = why;
    if (error)
      *error = why;
    return false;
  };
  const bool fresh = !folder_;
  const int64_t keepId = fresh ? -1 : sortId();
  const bool keepAsc = !fresh && sortAscending();
  const bool keepRaw = !fresh && sortRaw();
  const int64_t provider = providerKindFor(folder);
  // In Tree view the folder is listed as a tree first, before its columns and
  // sort: with the folders the panel expanded there, and those holding the
  // selected items a refresh keeps (zpf_tree_list). Volumes are listed as
  // Details; any other failure ends the move. The folders it lists again
  // show the listing's window once they take a while, unless its caller has
  // one, as an expansion does (ZpfFolderView::runTree); its Cancel leaves the
  // panel as it was, navigationResult() ZPFM_ERR_ABORTED, which says nothing.
  bool tree = false;
  if (treeMode_ && nativeIdentities()) {
    // Its location, as the route that reached it names it.
    const ZpfRoute *at = reached ? reached : route_;
    int64_t listed = ZPFM_OK;
    const QByteArray location = zpfSizedBytes(
        [&](char *out, int64_t capacity) { return zpf_route_text(at, ZPF_ROUTE_PATH, out, capacity); },
        &listed);
    if (listed == ZPFM_OK && location.isEmpty())
      listed = ZPFM_ERR_INVALID_ARG;
    if (listed == ZPFM_OK) {
      std::unique_ptr<ListingWindow> listing;
      if (!flatCancel_ && qobject_cast<QApplication *>(QCoreApplication::instance()))
        listing = std::make_unique<ListingWindow>(QString::fromUtf8(location), zpfTr("Tree View"));
      listed = zpf_tree_list(tree_, location.constData(), folder, state,
                             listing ? &ListingWindow::cancel : flatCancel_,
                             listing ? listing.get() : flatCancelData_);
    }
    if (listed != ZPFM_OK && listed != ZPFM_ERR_NOT_SUPPORTED)
      return refuse(listed, zpfEngineError(listed));
    tree = listed == ZPFM_OK;
  }
  QString metadataError;
  int64_t metadataRead = ZPFM_OK;
  auto metadata = prepareMetadata(folder, provider, &metadataError, &metadataRead);
  if (ZPF_HAS(link_, metadata_open) && !metadata)
    return refuse(metadataRead, metadataError);
  // The panel's view for the folder (zpf_view_open): its type's columns and
  // sort, the folder sorted by it; taken when the folder is shown.
  std::unique_ptr<ZpfView, void (*)(ZpfView *)> nextView(nullptr, zpf_view_free);
  QString sortError;
  if (metadata) {
    ZpfView *opened = nullptr;
    const int64_t viewed = zpf_view_open(view_, folder, &opened);
    if (viewed != ZPFM_OK)
      return refuse(viewed, zpfEngineError(viewed));
    nextView.reset(opened);
    // The columns shown first: the view's, in its order and widths.
    QVector<ZpfViewColumn> columns;
    if (const int64_t read = viewColumns(opened, &columns); read != ZPFM_OK)
      return refuse(read, zpfEngineError(read));
    metadata->defaults.clear();
    for (const auto &c : columns)
      for (const auto &known : metadata->catalog)
        if (c.visible && known.metadata == c.id) {
          auto shown = known;
          shown.width = int(c.width);
          metadata->defaults.append(shown);
          break;
        }
    // Name first, as upstream's list keeps it (ItemProperty_Compare_NameFirst);
    // the view's order is the header's (ZpfFolderView::applyHeaderOrder).
    for (int i = 1; i < metadata->defaults.size(); ++i)
      if (metadata->defaults[i].flags & ZPF_COL_FLAG_NAME)
        metadata->defaults.move(i, 0);
    metadata->defaultTable.cols = metadata->defaults.constData();
    metadata->defaultTable.count = int(metadata->defaults.size());
  } else if (!fresh && keepId >= 0 && (keepId != ZPFM_SORT_ID_NAME || !keepAsc || keepRaw)) {
    // An injected engine: the sort the panel had rides to the next folder.
    // The sort the panel had, on the folder it moves to.
    int64_t metadataId = 0;
    if (metadata)
      for (const auto &c : metadata->catalog)
        if (c.prop == keepId) {
          metadataId = c.metadata;
          break;
        }
    const bool unsorted = keepId == ZPF_COLUMN_METADATA_SORT_BASE;
    const int64_t sorted =
        unsorted && !ZPF_HAS(link_, metadata_resort) ? ZPFM_ERR_NOT_SUPPORTED
        : unsorted || metadataId
            ? ZPF_CALL(link_, metadata_resort)(folder, metadataId, keepAsc ? ZPFM_SORT_ASC : ZPFM_SORT_DESC)
            : ZPF_CALL(link_, folder_resort)(folder, keepId, keepAsc ? ZPFM_SORT_ASC : ZPFM_SORT_DESC,
                                             keepRaw ? ZPFM_SORT_RAW : ZPFM_SORT_DISPLAY);
    /* The move itself succeeds; say honestly that the state did not ride along. */
    if (sorted != ZPFM_OK)
      sortError = zpfTr("navigation ok, sort state not restored: %1").arg(zpfEngineError(sorted));
  }
  // The marks and focus the move leaves (zpf_display_restore), after the sort;
  // a folder listed afresh focuses its first row, as upstream's empty
  // CSelectedState. A failure ends the move, as running out of memory ends an
  // operation. An injected engine's folder is not the core's.
  // Upstream's ".." item, with the option on in a folder that has a parent;
  // only the core's folders have one.
  int64_t parentRead = ZPFM_OK;
  const bool dots = nativeIdentities() && options_.show_dots != 0 && parentOf(folder, reached, &parentRead);
  if (parentRead != ZPFM_OK)
    return refuse(parentRead, zpfEngineError(parentRead));
  if (nativeIdentities())
    if (const int64_t shown = zpf_display_parent(folder, dots ? 1 : 0); shown != ZPFM_OK)
      return refuse(shown, zpfEngineError(shown));
  if (state || nativeIdentities()) {
    const int64_t restored = zpf_display_restore(folder, state, options_.alternative != 0 ? 1 : 0);
    if (restored != ZPFM_OK)
      return refuse(restored, zpfEngineError(restored));
  }
  QVector<int64_t> vec;
  int64_t num = 0;
  QString vecErr;
  int64_t vecRead = ZPFM_OK;
  if (!readVector(folder, &vec, &num, &vecErr, &vecRead))
    return refuse(vecRead, vecErr);
  const QString archiveBefore = folder_ ? routeText(ZPF_ROUTE_ARCHIVE) : QString();
  ZpfmProp pathProp{};
  QString path;
  if (zpf_read_text(propText_, &pathProp, ZPF_CALL(link_, folder_get_prop), folder, ZPFM_FOLDER_PROP_PATH) ==
          ZPFM_OK &&
      pathProp.kind == ZPFM_KIND_STR && pathProp.v.str)
    path = QString::fromUtf8(pathProp.v.str);
  // An archive view without its identity: the move ends with the reason.
  int64_t captured = ZPFM_OK;
  auto shown = captureIdentity(folder, provider, &captured);
  if (captured != ZPFM_OK)
    return refuse(captured, zpfEngineError(captured));
  const ZpfColumnTable *table =
      metadata ? &metadata->defaultTable : zpf_columns_for_folder(provider, path.toUtf8().constData());
  if (!table)
    return refuse(ZPFM_ERR_INTERNAL, zpfTr("no column table for provider %1").arg(provider));

  // The route takes the folder before the panel changes: one that refuses
  // it (zpf_route_adopt: a changed level left unasked) ends the move.
  if (reached)
    if (const int64_t adopted = zpf_route_adopt(route_, reached); adopted != ZPFM_OK)
      return refuse(adopted, zpfEngineError(adopted));
  beginResetModel();
  if (folder_)
    ZPF_CALL(link_, folder_close)(ctx_, folder_);
  folder_ = folder;
  useContext(next);
  if (reached)
    flat_ = zpf_route_flat(route_) == 1;
  shown_ = std::move(shown);
  metadata_ = std::move(metadata);
  if (nextView) {
    zpf_view_free(view_);
    view_ = nextView.release();
  }
  table_ = table;
  columns_ = QVector<ZpfColumn>(table->cols, table->cols + table->count);
  order_ = vec;
  num_items_ = num;
  dots_ = dots;
  treeShown_ = tree;
  last_error_ = sortError;
  // The move's result once its folder is shown.
  navigation_result_ = ZPFM_OK;
  // Every listing, Refresh's, Flat View's and Tree view's alike, says why
  // its folder is empty when it could not be listed (zpf_navigation_unlisted;
  // an injected engine's folder is listed or not).
  const int64_t unlisted = nativeIdentities() ? zpf_navigation_unlisted(folder_) : ZPFM_OK;
  refreshWarning_ =
      unlisted ? zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, folderPath(), zpfEngineError(unlisted)) : QString();
  displayWarning_.clear();
  endResetModel();

  // Every listing is a visit, as upstream's LoadFullPathAndShow, except Auto
  // Refresh's (RefreshListCtrl with CalledFromTimer) and a hidden panel's.
  visited(visitHistory(timerRefresh_ ? ZPF_ROUTE_VISIT_TIMER : ZPF_ROUTE_VISIT_LISTED));
  emit folderChanged();
  if (state)
    emit selectionChanged();
  // An archive opened now, not one already shown or a level returned to.
  const QString archive = routeText(ZPF_ROUTE_ARCHIVE);
  if (!archive.isEmpty() && archive != archiveBefore && !archiveBefore.startsWith(archive + '/'))
    showOpenErrors();
  return true;
}

bool ZpfFolderModel::navigateTo(const QString &identity, QString *error, const QString &format,
                                int64_t reach) {
  const QByteArray text = identity.toUtf8(), type = format.toUtf8();
  return go(routeRequest(ZPF_ROUTE_GO_PATH, text, type, reach < 0 ? ZPF_NAVIGATION_EXACT : reach, false),
            identity, error);
}

// An item of the folder shown, by its NAME: a folder is entered, a file opened
// as an archive with format ("" automatic, "*" one level, "#" the parser).
bool ZpfFolderModel::enterItem(const QString &name, bool folder, const QString &format, QString *error) {
  const QByteArray text = name.toUtf8(), type = format.toUtf8();
  const QString here = folderPath();
  // The path the open and its failure say: a name that cannot be shown
  // enters nothing, said.
  int64_t named = ZPFM_OK;
  const QString shown = (here == QLatin1String("/") ? QString() : here) + "/" + shownName(name, &named);
  if (named != ZPFM_OK) {
    // The refusal is this request's, not the last navigation's.
    navigation_result_ = named;
    navigation_prompts_ = 0;
    navigation_open_errors_.clear();
    navigation_detail_.clear();
    navigation_failed_.clear();
    last_error_ = zpfEngineError(named);
    if (error)
      *error = last_error_;
    return false;
  }
  return go(routeRequest(ZPF_ROUTE_GO_CHILD, text, type, 0, folder && format.isEmpty()), shown, error);
}

bool ZpfFolderModel::enterRow(int row, QString *error) {
  navigation_result_ = ZPFM_ERR_INVALID_ARG;
  navigation_failed_.clear();
  const int64_t item = itemIndexAt(row);
  if (!folder_ || item < 0) {
    const QString why = zpfTr("no item at row %1").arg(row);
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  if (providerKind() == ZPFM_PROVIDER_VOLUMES) {
    ZpfmProp path;
    if (zpf_read_text(propText_, &path, ZPF_CALL(link_, folder_get_item_prop), folder_, item,
                      ZPFM_ITEM_PROP_PATH) != ZPFM_OK ||
        path.kind != ZPFM_KIND_STR || !path.v.str || path.v.str[0] != '/') {
      last_error_ = zpfTr("volume has no filesystem path");
      if (error)
        *error = last_error_;
      return false;
    }
    /* Copy before the next context call: a prop payload is context scratch (zpfm.h). */
    const QString volume = QString::fromUtf8(path.v.str);
    const QByteArray text = volume.toUtf8();
    return go(routeRequest(ZPF_ROUTE_GO_CHILD, text, {}, 0, true), volume, error);
  }
  // A name that cannot be read stops Enter with why, out of memory too (a
  // name is as long as the archive's), and 7zpfm goes on.
  int64_t read = ZPFM_OK;
  const QString name = itemName(item, &read);
  if (read != ZPFM_OK || name.isEmpty()) {
    if (read != ZPFM_OK)
      navigation_result_ = read;
    const QString why =
        read != ZPFM_OK ? zpfEngineError(read) : zpfTr("no NAME answered for row %1").arg(row);
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  // Whether it is a folder, likewise: one that cannot be read is not taken
  // as a file.
  const bool folder = itemIsFolder(item, &read);
  if (read != ZPFM_OK) {
    navigation_result_ = read;
    last_error_ = zpfEngineError(read);
    if (error)
      *error = last_error_;
    return false;
  }
  return enterItem(name, folder, {}, error);
}

// Upstream's CPanel::BindToPath: within an archive this panel has open, its
// deepest folder that opens; elsewhere the nearest folder. A cancel or a
// password asked for still fails.
bool ZpfFolderModel::navigateNearest(const QString &path, QString *error) {
  QByteArray bytes;
  if (const int64_t converted = zpfEngineText(path, &bytes); converted != ZPFM_OK) {
    // The refusal is this request's, not the last navigation's.
    navigation_result_ = converted;
    last_error_ = zpfEngineTextRefusal();
    if (error)
      *error = last_error_;
    return false;
  }
  return navigateNearest(bytes, error);
}
bool ZpfFolderModel::navigateNearest(const QByteArray &path, QString *error) {
  return go(routeRequest(ZPF_ROUTE_GO_PATH, path, {}, ZPF_NAVIGATION_NEAREST, false), QString::fromUtf8(path),
            error);
}

int64_t ZpfFolderModel::addressList(QVector<AddressEntry> *out, int64_t *volumes) const {
  out->clear();
  *volumes = ZPFM_OK;
  if (!route_ || !nativeIdentities())
    return ZPFM_OK;
  ZpfAddressList *list = nullptr;
  const int64_t r = zpf_route_address_list(route_, &list);
  if (r != ZPFM_OK)
    return r;
  for (int64_t i = 0; i < zpf_address_list_count(list); ++i) {
    ZpfAddressEntry entry{};
    if (zpf_address_list_entry(list, i, &entry) != ZPFM_OK)
      continue;
    out->append({entry.kind, int(entry.indent), QString::fromUtf8(entry.label), QByteArray(entry.path)});
  }
  *volumes = zpf_address_list_volumes(list);
  zpf_address_list_free(list);
  return ZPFM_OK;
}

bool ZpfFolderModel::openSubFolderOf(const ZpfFolderModel &peer, QString *error) {
  if (error)
    error->clear();
  // An injected engine's folders and paths are not the core's route.
  if (!peer.folder_ || !peer.route_ || !peer.nativeIdentities() || !nativeIdentities())
    return false;
  const auto refuse = [&](int64_t r) {
    navigation_result_ = r;
    last_error_ = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, peer.itemName(peer.selFocus()), zpfEngineError(r));
    if (error)
      *error = last_error_;
    return false;
  };
  // The focused item when it is a folder (a volume in Volumes), as the core
  // takes it; none: nothing happens, as upstream.
  int64_t size = ZPFM_OK;
  const QByteArray path = zpfSizedBytes(
      [&](char *out, int64_t capacity) {
        return zpf_route_focused_folder(peer.route_, peer.folder_, out, capacity);
      },
      &size);
  if (size < 0)
    return refuse(size);
  if (path.isEmpty())
    return false;
  ZpfRoute *copy = nullptr;
  const int64_t copied = zpf_route_copy(peer.route_, &copy);
  if (copied != ZPFM_OK)
    return refuse(copied);
  const bool opened = go(routeRequest(ZPF_ROUTE_GO_PATH, path, {}, ZPF_NAVIGATION_EXACT, false),
                         QString::fromUtf8(path), error, nullptr, copy);
  zpf_route_free(copy);
  return opened;
}

// Up, as upstream's OpenParentFolder: the item it leaves is focused.
bool ZpfFolderModel::goUp(QString *error) {
  if (!folder_) {
    const QString why = zpfTr("no folder open");
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  if (!hasParent()) {
    /* virtual top: nowhere above; staying put is the truth, stated. */
    const QString why = zpfTr("no-parent: folder prop 101 unanswered (nowhere above)");
    last_error_ = why;
    if (error) {
      *error = why;
    }
    return false;
  }
  const QString parent = parentPath();
  const bool alternative = options_.alternative != 0;
  // An injected engine's folder is not the core's: the item left is the last
  // part of its plain path, focused and selected through the link.
  const bool native = nativeIdentities();
  const QString focus = native ? routeText(ZPF_ROUTE_UP_FOCUS) : folderPath().section('/', -1);
  ZpfDisplayState *state = nullptr;
  if (native && !focus.isEmpty()) {
    const int64_t named = zpf_display_named(focus.toUtf8().constData(), alternative ? 1 : 0, &state);
    if (named != ZPFM_OK) {
      // The refusal is this Up's, not the last navigation's.
      navigation_result_ = named;
      const QString why = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, parent, zpfEngineError(named));
      last_error_ = why;
      if (error)
        *error = why;
      return false;
    }
  }
  const bool ok = go(routeRequest(ZPF_ROUTE_GO_PARENT, {}, {}, 0, false), parent, error, state);
  zpf_display_state_free(state);
  // The item left focused by its name: a listing whose names cannot be read
  // is left unlisted, said.
  if (const int64_t kept =
          ok && !native && !focus.isEmpty() ? keepPlainMarks({}, focus, true, alternative) : ZPFM_OK;
      kept != ZPFM_OK) {
    navigation_result_ = kept;
    last_error_ = zpfEngineError(kept);
    if (error)
      *error = last_error_;
    return false;
  }
  return ok;
}

// zpf_archive_name gives the length without its NUL (as
// zpf_archive_default_name), where the sized read takes the size with it.
// The name is as long as the archive's: one that cannot be held is out of
// memory, as the core's.
QString ZpfFolderModel::archiveName(const QString &name, int64_t direction, int64_t *result) {
  try {
    const QByteArray text = name.toUtf8();
    const QByteArray out = zpfSizedBytes(
        [&](char *room, int64_t capacity) {
          const int64_t length = zpf_archive_name(text.constData(), direction, room, capacity);
          return length < 0 ? length : length + 1;
        },
        result);
    return *result == ZPFM_OK ? QString::fromUtf8(out) : QString();
  } catch (const std::bad_alloc &) {
    *result = ZPFM_ERR_NO_MEM;
    return {};
  }
}
QString ZpfFolderModel::shownName(const QString &name, int64_t *result) const {
  int64_t made = ZPFM_OK;
  const bool archive = folder_ && (providerKind() == ZPFM_PROVIDER_ARCHIVE_ROOT ||
                                   providerKind() == ZPFM_PROVIDER_ARCHIVE_INSIDE);
  const QString shown = archive ? archiveName(name, ZPF_ARCHIVE_NAME_SHOWN, &made) : name;
  if (result)
    *result = made;
  else if (made != ZPFM_OK)
    unlistView(made);
  return shown;
}
void ZpfFolderModel::unlistView(int64_t why) const {
  if (unlistWhy_ != ZPFM_OK)
    return;
  // Qt is reading a cell: the rows go once that has returned, unless the
  // folder is listed again first (the model's reset, in the constructor).
  unlistWhy_ = why;
  auto *model = const_cast<ZpfFolderModel *>(this);
  QMetaObject::invokeMethod(
      model,
      [model] {
        if (model->unlistWhy_ == ZPFM_OK)
          return;
        model->displayWarning_ =
            zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(model->unlistWhy_));
        model->beginResetModel();
        model->order_.clear();
        model->num_items_ = 0;
        model->endResetModel();
        emit model->selectionChanged();
        emit model->refreshStateChanged();
      },
      Qt::QueuedConnection);
}
QString ZpfFolderModel::writtenName(const QString &name, int64_t *result) const {
  *result = ZPFM_OK;
  if (!folder_ ||
      (providerKind() != ZPFM_PROVIDER_ARCHIVE_ROOT && providerKind() != ZPFM_PROVIDER_ARCHIVE_INSIDE))
    return name;
  return archiveName(name, ZPF_ARCHIVE_NAME_WRITTEN, result);
}

bool ZpfFolderModel::placesAvailable() const {
  return ctx_ && link_ && (link_->caps & ZPFM_CAP_PLACES);
}
int64_t ZpfFolderModel::places(int64_t kind, QStringList *out) const {
  if (!out)
    return ZPFM_ERR_INVALID_ARG;
  out->clear();
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  ZpfmProp p{};
  auto r = ZPF_CALL(link_, places_get)(ctx_, kind, -1, &p, nullptr, 0);
  if (r)
    return r;
  if (p.kind != ZPFM_KIND_I64 || p.v.i64 < 0 || p.v.i64 > ZPFM_HISTORY_LIMIT)
    return ZPFM_ERR_DATA;
  const auto count = p.v.i64;
  QStringList next;
  for (int64_t i = 0; i < count; ++i) {
    r = zpf_read_text(propText_, &p, ZPF_CALL(link_, places_get), ctx_, kind, i);
    if (r)
      return r;
    if (p.kind != ZPFM_KIND_STR || !p.v.str)
      return ZPFM_ERR_DATA;
    next.append(QString::fromUtf8(p.v.str));
  }
  *out = next;
  return ZPFM_OK;
}
// Bookmarks and history keep the path the panel shows, as upstream's
// _currentFolderPrefix: a plain path, also inside an archive.
int64_t ZpfFolderModel::setBookmark(int slot) {
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  if (!nativeIdentities())
    return ZPF_CALL(link_, bookmark_set)(ctx_, slot, folder_);
  return folder_ ? zpf_places_save(ctx_, ZPFM_PLACES_BOOKMARKS, slot, folderPath().toUtf8().constData())
                 : ZPFM_ERR_INVALID_ARG;
}
int64_t ZpfFolderModel::visitHistory(int64_t event) {
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  if (!nativeIdentities())
    return event == ZPF_ROUTE_VISIT_LISTED && folder_ ? ZPF_CALL(link_, history_visit)(folder_) : ZPFM_OK;
  return route_ ? zpf_route_visit(route_, ctx_, event) : ZPFM_ERR_INVALID_ARG;
}
void ZpfFolderModel::setShown(bool shown) {
  visited(visitHistory(shown ? ZPF_ROUTE_VISIT_SHOWN : ZPF_ROUTE_VISIT_HIDDEN));
}
void ZpfFolderModel::visited(int64_t result) {
  if (result == ZPFM_ERR_NOT_SUPPORTED)
    return;
  historyFailure_ = result == ZPFM_OK
                        ? QString()
                        : zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_FOLDER_HISTORY, zpfEngineError(result));
  if (!historyFailure_.isEmpty())
    emit historyFailed(historyFailure_);
}
int64_t ZpfFolderModel::replaceHistory(const QStringList &paths) {
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  QVector<QByteArray> utf8;
  for (const auto &path : paths)
    utf8.append(path.toUtf8());
  QVector<ZpfmProp> values;
  for (const auto &path : utf8) {
    ZpfmProp p{};
    p.kind = ZPFM_KIND_STR;
    p.v.str = path.constData();
    values.append(p);
  }
  return ZPF_CALL(link_, history_replace)(ctx_, values.constData(), values.size());
}
int64_t ZpfFolderModel::saveHistory() {
  return placesAvailable() ? zpf_places_history_save(ctx_) : ZPFM_ERR_NOT_SUPPORTED;
}
