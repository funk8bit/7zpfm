// Leaving a nested archive (Swift's ArchiveLevel.swift).
#include "operation_worker.h"
#include "engine_error.h"
#include "plain_message.h"
#include "operations.h"
#include "scratch_store.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "localisation.h"
#include "progress_dialog.h"
#include <QMessageBox>
#include <memory>
// Leaving nested archives, as the core plans upstream's
// OpenParentArchiveFolder (zpf_route_leave_plan): the question about each
// changed level, Yes and No only, as upstream's Cancel also leaves it; the
// update into the level above in its window; a recovery item for a copy whose
// update failed, which a worker keeps there and the plan names, with why no
// item was made and an item that could not be removed. A plan that cannot go
// on is the caller's to say: it stops the move or the close.
int64_t zpfLeaveArchiveLevels(ZpfRoute *route, int64_t leaving, QWidget *parent) {
  std::unique_ptr<ZpfScratchItem> recovery; // the item the plan keeps a copy in
  return zpfFollowPlan(
      parent, zpfCoreText(zpf_external_text, ZPF_EXTERNAL_TEXT_UPDATE_TITLE, ""),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return zpf_route_leave_plan(route, 0, leaving, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        const QString title = QString::fromUtf8(step.title), text = QString::fromUtf8(step.text);
        // A failed update is said with upstream's stop icon, as Swift's.
        if (step.kind == ZPF_PLAN_QUESTION && step.what == ZPF_PLAN_ASK_OK) {
          zpfCritical(parent, title, text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          QMessageBox ask(QMessageBox::Question, zpfWindowTitle(title), text,
                          QMessageBox::Yes | QMessageBox::No, parent);
          ask.setObjectName("ZpfLeaveLevel");
          ask.setTextFormat(Qt::PlainText);
          zpfBoxText(ask);
          ask.setDefaultButton(QMessageBox::Yes);
          return ask.exec() == QMessageBox::Yes ? ZPF_PLAN_YES : ZPF_PLAN_NO;
        }
        if (step.what == ZPF_LEAVE_PLAN_RECOVERY) {
          // Delete Temporary Files lists it; the plan says where the copy
          // went, or why no item was made (out of memory: the item's fatal exit).
          recovery = std::make_unique<ZpfScratchItem>(ZPF_SCRATCH_RECOVERY);
          if (!recovery->isValid()) {
            *given = recovery->errorString().toUtf8();
            return recovery->result();
          }
          recovery->setAutoRemove(false);
          *given = recovery->path().toUtf8();
          return ZPFM_OK;
        }
        if (step.what == ZPF_LEAVE_PLAN_DISCARD) {
          // One that cannot be removed stays in the store: the plan says so.
          if (!recovery || recovery->remove())
            return ZPFM_OK;
          *given = recovery->errorString().toUtf8();
          return recovery->result();
        }
        ZpfOperationIdentity *raw = nullptr, *now = nullptr;
        int64_t result = zpf_route_level(route, step.flags, &raw, nullptr, 0);
        const ZpfFolderModel::OperationIdentity level(raw, zpf_operation_identity_free);
        if (step.what == ZPF_LEAVE_PLAN_KEEP) {
          // The copy kept in the item on a worker, in its window: onto
          // another filesystem the whole archive is copied. One not kept
          // there lists nothing: the plan says where the copy is.
          if (!level)
            return result < 0 ? result : ZPFM_ERR_INTERNAL;
          QByteArray kept;
          ZpfWorkerState state;
          const ZpfmReadCallbacks cb{sizeof(cb), &state, ZpfWorkerState::progress, nullptr};
          ZpfProgressDialog dialog(title, parent);
          dialog.setObjectName("ZpfLeaveLevelKeep");
          zpfRunWorker(
              dialog, state,
              [&] {
                const int64_t size =
                    zpf_operation_identity_keep_in(level.get(), step.path, nullptr, 0, nullptr);
                if (size <= 0)
                  return state.result = size < 0 ? size : ZPFM_ERR_INTERNAL;
                kept.resize(size);
                return state.result =
                           zpf_operation_identity_keep_in(level.get(), step.path, kept.data(), size, &cb);
              },
              [&](qint64 active) { dialog.display(state.snapshot(active)); });
          if (state.result == ZPFM_OK)
            *given = QByteArray(kept.constData());
          return state.result;
        }
        // The level written into the one above as its copy now is; one that
        // cannot start says why.
        if (level)
          result = zpf_operation_identity_current(level.get(), &now);
        const ZpfFolderModel::OperationIdentity current(now, zpf_operation_identity_free);
        if (!current) {
          result = result < 0 ? result : ZPFM_ERR_INTERNAL;
          *given = zpfEngineError(result).toUtf8();
          return result;
        }
        ZpfWorkerState state;
        ZpfmUpdateCallbacks cb{
            sizeof(cb),
            {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
            ZpfWorkerState::operationEvent};
        ZpfProgressDialog dialog(title, parent);
        dialog.setObjectName("ZpfLeaveLevelProgress");
        state.gui = &dialog;
        state.events = &dialog.events();
        zpfRunWorker(
            dialog, state,
            [&] {
              state.result = zpf_operation_mutation_update_parent(current.get(), &cb);
              return state.result;
            },
            [&](qint64 active) { dialog.display(state.snapshot(active)); },
            [&](qint64) { state.report(dialog); });
        return state.result;
      },
      [](const ZpfPlanStep &) {}, false);
}
