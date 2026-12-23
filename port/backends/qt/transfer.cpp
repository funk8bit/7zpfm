// Copy and Move, with the question before a move out of an archive (Swift's
// Transfer.swift).
#include "os_names.h"
#include "engine_text.h"
#include "operation_worker.h"
#include "engine_error.h"
#include "plain_message.h"
#include "literal_combo.h"
#include "operations.h"
#include "localisation.h"
#include "engine_link.h"
#include "folder_model.h"
#include "progress_dialog.h"
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QTimer>
#include <QMessageBox>
#include <QLineEdit>
#include <QDialogButtonBox>
#include <QVBoxLayout>
#include <memory>
#include <thread>
#include <vector>
#include <functional>
#include "replace_dialog.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
#include "../../abi/transfer/zpfm_transfer_run.h"
#include "../../abi/places/zpfm_places.h"
#include "../../core/os/fatal_exit.hpp"
namespace {
// A file that meets an existing file during a copy or move into a folder,
// asked with upstream's replace dialog; its "to all" answers and Auto Rename
// hold for the rest of the operation.
int64_t collisionAnswer(void *p, const ZpfTransferCollision *c) {
  return zpf_replace_answer(static_cast<ZpfReplaceDialog *>(p)->askFromWorker(
                                {c->existing, c->incoming, c->existing_size, c->incoming_size,
                                 c->existing_time, c->incoming_time, c->times_known != 0}),
                            0);
}
} // namespace
// The question before a move out of an archive (operations.h).
bool zpfAskMoveOut(QWidget *parent, const QString &title, const QString &text, const QString &names) {
  QMessageBox confirm(QMessageBox::Question, zpfWindowTitle(title), text, QMessageBox::Yes | QMessageBox::No,
                      parent);
  confirm.setObjectName("ZpfMoveOutConfirm");
  confirm.setTextFormat(Qt::PlainText);
  zpfBoxText(confirm);
  confirm.setDefaultButton(QMessageBox::No);
  confirm.setDetailedText(names);
  return confirm.exec() == QMessageBox::Yes;
}
// Each step of a command's plan to its end (operations.h).
int64_t zpfFollowPlan(QWidget *window, const QString &title,
                      const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *)> &make,
                      const std::function<int64_t(const ZpfPlanStep &, QByteArray *)> &perform,
                      const std::function<void(const ZpfPlanStep &)> &list, bool say) {
  QByteArray scratch;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = make(&plan, &step, &scratch);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE) {
    int64_t result = ZPFM_OK;
    QByteArray given;
    if (step.kind != ZPF_PLAN_LIST)
      result = perform(step, &given);
    else
      list(step);
    r = zpf_command_plan_next(plan, result, given.isNull() ? nullptr : given.constData(), zpfTextLookup,
                              &scratch, &step);
  }
  zpf_command_plan_free(plan);
  if (r != ZPFM_OK && say)
    zpfWarning(window, title, zpfEngineError(r));
  return r;
}
// Copy To, Move To, Copy to Same and Move to Same as the core plans them
// (zpf_command_plan, upstream's OnCopy): the questions it names, the dialog
// over its offer and information, read as upstream reads it, the run, and
// the panels listed again and the marks cleared.
void zpfTransferDialog(const ZpfEngineLink *link, ZpfFolderModel *model, bool move, QWidget *parent,
                       bool copyToSame, ZpfFolderModel *other) {
  const QString source = model->folderPath();
  const auto identity = model->operationIdentity();
  const QString title = move ? zpfTr("Move") : zpfTr("Copy");
  if (model->inspection() && !identity) {
    zpfWarning(parent, title, zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  // The core's words for a destination the transfer cannot take.
  const auto refusal = [&](int64_t kind, const QByteArray &path, int64_t made) {
    return zpfCoreText([&](ZpfTextLookup lookup, void *user, char *out, int64_t capacity) {
      return zpf_transfer_refusal_text(kind, move ? 1 : 0, path.constData(), made, lookup, user, out,
                                       capacity);
    });
  };
  const QByteArray from = source.toUtf8();
  // Captured before the dialog, which can outlive the panel's current folder.
  const int64_t filesystem = model->providerKind() == ZPFM_PROVIDER_FS ? 1 : 0;
  // How the dialog read the destination, kept for the run: an archive
  // view's identity when the other panel shows one.
  int64_t kind = 0;
  ZpfFolderModel::OperationIdentity destinationIdentity;
  // Upstream's Copy dialog (CopyDialog.rc): its caption, the destination box
  // with the destination the plan offers, listing the history, "..." and the
  // items' information; OK gives the destination read.
  const auto dialog = [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
    // The destinations used before (FM/CopyHistory); none when the store is
    // not reachable (an engine loaded as a library).
    ZpfHistory *loaded = nullptr;
    const bool remembers = ZPF_HAS(link, settings_get) && ZPF_HAS(link, settings_set);
    if (remembers &&
        zpf_history_load(ZPF_CALL(link, settings_get), ZPF_HISTORY_COPY, &loaded) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    const std::unique_ptr<ZpfHistory, void (*)(ZpfHistory *)> history(loaded, zpf_history_free);
    QDialog dest(parent);
    dest.setObjectName("ZpfTransferDestination");
    zpfSetWindowTitle(&dest, title);
    dest.setSizeGripEnabled(true);
    auto *layout = new QVBoxLayout(&dest);
    auto *caption = new QLabel(move ? zpfTr("Move to:") : zpfTr("Copy to:"), &dest);
    layout->addWidget(caption);
    auto *row = new QHBoxLayout;
    auto *path = new QComboBox(&dest);
    path->setObjectName("path");
    path->setEditable(true);
    // A box as upstream's CBS_DROPDOWN: no completion, nothing typed listed.
    path->setInsertPolicy(QComboBox::NoInsert);
    path->setCompleter(nullptr);
    path->setLayoutDirection(Qt::LeftToRight);
    path->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    path->setMinimumContentsLength(48);
    for (int64_t i = 0; i < zpf_history_count(history.get()); ++i)
      path->addItem(QString::fromUtf8(zpf_history_entry(history.get(), i)));
    path->setCurrentIndex(-1);
    path->setEditText(QString::fromUtf8(step.path));
    caption->setBuddy(path);
    row->addWidget(path, 1);
    auto *browse = new QPushButton("...", &dest);
    browse->setObjectName("browse");
    row->addWidget(browse);
    layout->addLayout(row);
    // As upstream's OnButtonSetPath: a folder chosen from the text, with its '/'.
    QObject::connect(browse, &QPushButton::clicked, &dest, [&] {
      QString chosen = QFileDialog::getExistingDirectory(&dest, zpfTr("Specify a location for output folder"),
                                                         zpfChooserStart(path->currentText()));
      if (chosen.isEmpty())
        return;
      if (!chosen.endsWith('/'))
        chosen += '/';
      path->setCurrentIndex(-1);
      path->setEditText(chosen);
    });
    // The items' information, in the core's words; names shown as they are.
    auto *info = new ZpfLiteralLabel(QString::fromUtf8(step.text), &dest);
    info->setObjectName("info");
    info->setWordWrap(false);
    info->setAlignment(Qt::AlignLeft | Qt::AlignTop);
    // Clipped as upstream's SS_LEFTNOWORDWRAP: a long name never widens the dialog.
    info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    layout->addWidget(info, 1);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dest);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dest, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dest, &QDialog::reject);
    layout->addWidget(buttons);
    path->setFocus();
    path->lineEdit()->selectAll();
    if (dest.exec() != QDialog::Accepted)
      return ZPF_PLAN_CANCEL;
    // The typed destination, read as upstream reads it, before any progress.
    QByteArray text;
    if (zpfEngineText(path->currentText(), &text)) {
      zpfWarning(parent, title, zpfEngineTextRefusal());
      return ZPF_PLAN_CANCEL;
    }
    const ZpfTransferTarget target{
        sizeof(target), text.constData(), from.constData(), *step.name ? step.name : nullptr,
        step.items,     step.count,       filesystem};
    // As GTK reads it: the parse out of memory throws std::bad_alloc, which
    // outside an operation ends 7zpfm at the fatal exit (ZpfApplication),
    // before anything is made, saved or run.
    const QByteArray targetPath = zpfSizedBytes(
        [&](char *out, int64_t capacity) { return zpf_transfer_target(&target, &kind, out, capacity); });
    // Missing folders are made first; a refusal, or a folder that could not be
    // made, is said in the core's words. A typed archive is opened when the
    // transfer runs (a 7zpfm extension).
    int64_t made = ZPFM_OK;
    if (kind == ZPF_TARGET_FOLDER || kind == ZPF_TARGET_NAME)
      made = zpf_transfer_target_make(kind, targetPath.constData());
    // The core's copies of the path out of memory: the dialog's, outside any
    // operation, at the fatal exit, as Swift's.
    if (made == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    const auto refused = refusal(kind, targetPath, made);
    if (!refused.isEmpty()) {
      zpfWarning(parent, title, refused);
      return ZPF_PLAN_CANCEL;
    }
    // As OnCopy, the destination read goes first in the history, before
    // anything is copied; a history that cannot be saved stops nothing, unless
    // memory ran out: the fatal exit.
    if (history && zpf_history_save_copy(ZPF_CALL(link, settings_set), history.get(), &target, kind,
                                         targetPath.constData()) == ZPFM_ERR_NO_MEM)
      zpf::out_of_memory_exit();
    if (kind == ZPF_TARGET_OTHER_PANEL)
      destinationIdentity = other->operationIdentity();
    *given = targetPath;
    return ZPF_PLAN_OK;
  };
  // As upstream's OnCopy, also after a failure or Cancel, each panel the plan
  // lists again, unless it has since navigated elsewhere.
  QString error;
  const auto relist = [&](ZpfFolderModel *panel, const ZpfFolderModel::OperationIdentity &shownIdentity) {
    if (shownIdentity) {
      if (zpf_operation_identity_check(shownIdentity.get()) == ZPFM_ERR_CHANGED &&
          !panel->refreshAfterMutation(shownIdentity, &error))
        zpfWarning(parent, title, error);
    } else if (panel->isOpen() && !panel->refresh(&error))
      zpfWarning(parent, title, error);
  };
  const char *symbol = copyToSame ? (move ? "ZPF_MOVE_SAME" : "ZPF_COPY_SAME")
                       : move     ? "IDM_MOVE_TO"
                                  : "IDM_COPY_TO";
  zpfFollowPlan(
      parent, title,
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model->commandPlan(symbol, other, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_TRANSFER_PLAN_HIDDEN)) {
          // Tree view: a move asks about selected items in collapsed folders.
          bool shownOnly = false;
          const bool all =
              zpfAskHiddenItems(parent, QString::fromUtf8(step.title), model, "IDM_MOVE_TO", &shownOnly);
          return shownOnly ? ZPF_PLAN_NO : all ? ZPF_PLAN_YES : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_TRANSFER_PLAN_MOVE_OUT))
          return zpfAskMoveOut(parent, QString::fromUtf8(step.title), QString::fromUtf8(step.text),
                               QString::fromUtf8(step.path))
                     ? ZPF_PLAN_YES
                     : ZPF_PLAN_NO;
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(parent, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG)
          return dialog(step, given);
        if (step.kind == ZPF_PLAN_MARKS) {
          if (model->folderPath() == source)
            model->clearMarks();
          return ZPFM_OK;
        }
        // The run's window says how it ended.
        std::vector<QByteArray> names;
        for (int64_t i = 0; i < step.count; ++i)
          names.emplace_back(step.items[i]);
        return zpfRunTransfer(link, source, QString::fromUtf8(step.path), names,
                              step.flags & ZPF_TRANSFER_PLAN_MOVE ? ZPFM_TRANSFER_MOVE : 0, parent, identity,
                              destinationIdentity, kind);
      },
      [&](const ZpfPlanStep &step) {
        if (step.panel && other)
          relist(other, other->operationIdentity());
        else if (!step.panel && model->folderPath() == source)
          relist(model, identity);
      });
}
int64_t zpfRunTransfer(const ZpfEngineLink *link, const QString &source, const QString &destination,
                       const std::vector<QByteArray> &names, int64_t flags, QWidget *parent,
                       ZpfFolderModel::OperationIdentity sourceIdentity,
                       ZpfFolderModel::OperationIdentity destinationIdentity, int64_t kind,
                       QStringList *listed) {
  if (!link || !(link->caps & ZPFM_CAP_TRANSFER) || names.empty())
    return ZPFM_ERR_NOT_SUPPORTED;
  std::vector<const char *> items;
  for (const auto &name : names)
    items.push_back(name.constData());
  const bool move = flags & ZPFM_TRANSFER_MOVE;
  const QByteArray src = source.toUtf8(), dst = destination.toUtf8();
  ZpfWorkerState state;
  ZpfmUpdateCallbacks events{
      sizeof(events),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(move ? ZPF_OPERATION_MOVE : ZPF_OPERATION_COPY, parent);
  dialog.setObjectName("ZpfTransferProgress");
  // A window whose progress model could not be made runs nothing.
  if (!dialog.model()) {
    state.result = ZPFM_ERR_NO_MEM;
    zpfWarning(parent, dialog.title(), zpfEngineError(state.result));
    return state.result;
  }
  state.gui = &dialog;
  state.events = &dialog.events();
  state.clock = zpf_progress_clock_of(dialog.model());
  ZpfReplaceDialog replace(true, false, &dialog);
  replace.setObjectName("ZpfReplaceDialog");
  // The core's run (zpf_transfer_run): a typed archive opened with its
  // password asked for, the entry point chosen, each file that meets a file
  // asked about, items an archive holds replaced unasked; failures listed in
  // the core's words. No folder and no identity: names are absolute paths.
  if (destinationIdentity)
    kind = ZPF_TARGET_OTHER_PANEL;
  else if (flags & (ZPFM_TRANSFER_TO_NAME | ZPFM_TRANSFER_COPY_TO_SAME))
    kind = ZPF_TARGET_NAME;
  const ZpfTransferRun run{sizeof(run),
                           sourceIdentity.get(),
                           sourceIdentity || !src.isEmpty() ? src.constData() : nullptr,
                           items.data(),
                           static_cast<int64_t>(items.size()),
                           destinationIdentity.get(),
                           dst.constData(),
                           kind,
                           flags & (ZPFM_TRANSFER_MOVE | ZPFM_TRANSFER_REPLACE | ZPFM_TRANSFER_OWN_NAMES)};
  std::thread worker;
  const auto started = zpfStartThread(worker, [&] {
    ZpfOperationScheduleScope scheduling(dialog.schedule());
    ZpfMemoryRequestScope memory(&dialog, state);
    zpf_archive_progress_install(ZpfProgressEvents::observe, &dialog.events());
    try {
      state.result = zpf_transfer_run(&run, &events, collisionAnswer, &replace);
    } catch (...) {
      state.result = zpfExceptionResult();
    }
    zpf_archive_progress_install(nullptr, nullptr);
    if (state.failure != ZPFM_OK)
      state.result = state.failure;
    state.done = true;
  });
  // A worker that cannot start ends the transfer at once, with its reason.
  if (started != ZPFM_OK) {
    state.result = started;
    state.done = true;
  }
  // The rows the operation's items listed, before the result's own line.
  int64_t itemRows = 0;
  QTimer timer;
  QObject::connect(&timer, &QTimer::timeout, &dialog, [&] {
    zpf_progress_info info{};
    zpf_progress_get(dialog.model(), &info);
    state.cancelled = info.cancelled != 0;
    // Each part's out of memory ends the copy, not 7zpfm (zpfForOperation).
    zpfForOperation(dialog, state, [&] {
      dialog.display(state.snapshot(zpf_progress_clock_elapsed(state.clock)));
      state.drain(dialog);
    });
    if (state.done) {
      timer.stop();
      if (worker.joinable())
        worker.join();
      // As upstream does, the window stays open with the items left out above,
      // and a failure the copy stopped at, or one nothing listed explains,
      // gets its reason; a drag's messages are the items' rows, not that
      // reason (upstream's message box).
      zpfForOperation(dialog, state, [&] { state.drain(dialog); });
      zpf_progress_info listedInfo{};
      zpf_progress_get(dialog.model(), &listedInfo);
      itemRows = listedInfo.messages;
      zpfForOperation(dialog, state, [&] { state.report(dialog); });
      zpfForOperation(dialog, state, [&] { dialog.finish(); });
    }
  });
  timer.start(20);
  dialog.exec();
  // The progress dialog cannot close until finish acknowledges worker termination.
  if (worker.joinable()) {
    state.cancelled = true;
    dialog.cancelNow();
    worker.join();
    // Closed early: what the operation listed meanwhile is the drag's too;
    // out of memory listing it ends the copy, not 7zpfm (zpfForOperation).
    if (listed) {
      zpfForOperation(dialog, state, [&] { state.drain(dialog); });
      zpf_progress_info drained{};
      zpf_progress_get(dialog.model(), &drained);
      itemRows = drained.messages;
    }
    zpfTakeWindowFailure(dialog, state);
  }
  // A drag's rows, all or none: out of memory copying them ends the copy as
  // out of memory, said, with none of its rows taken.
  if (listed)
    zpfForOperation(dialog, state, [&] {
      QStringList rows;
      for (int64_t row = 0; row < itemRows; ++row)
        rows.append(QString::fromUtf8(zpf_progress_message(dialog.model(), row)));
      *listed += rows;
    });
  return state.result;
}
