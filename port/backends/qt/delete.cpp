// Delete on disk, permanent or to the Trash (Swift's Delete.swift).
#include "operation_worker.h"
#include "operations.h"
#include "localisation.h"
#include "progress_dialog.h"
#include <functional>
#include <mutex>
#include <vector>
#include "../../abi/trash/zpfm_trash.h"
int64_t zpfRunDelete(const QString &root, const QStringList &names, QWidget *parent) {
  const auto folder = root.toUtf8();
  std::vector<QByteArray> bytes;
  std::vector<const char *> ptrs;
  for (const auto &name : names)
    bytes.push_back(name.toUtf8());
  for (const auto &b : bytes)
    ptrs.push_back(b.constData());
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{sizeof(cb),
                         {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, nullptr},
                         ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(ZPF_OPERATION_DELETE, parent);
  dialog.setObjectName("ZpfDeleteProgress");
  state.gui = &dialog;
  // As upstream's CFSFolder::Delete: one item at a time, Pause and Cancel
  // between items, the first failure listed with its item and the run
  // stopped (zpf_delete_items).
  zpfRunWorker(
      dialog, state,
      [&] {
        state.result = zpf_delete_items(folder.constData(), ptrs.data(), int64_t(ptrs.size()), &cb);
        return state.result;
      },
      // Upstream's delete names neither a status nor an item (FSFolder.cpp).
      [&](qint64 active) { dialog.update(state.snapshot(active), {}, {}); },
      [&](qint64) { state.report(dialog); });
  return state.result;
}
int64_t
zpfRunTrash(const QString &root, const QStringList &names, QWidget *parent,
            const std::function<int64_t(const QString &name, QString *failure)> &move,
            const std::function<int64_t(const QString &name, const QString &failure, bool *all)> &ask) {
  ZpfWorkerState state;
  ZpfProgressDialog dialog(ZPF_OPERATION_DELETE, parent);
  dialog.setObjectName("ZpfTrashProgress");
  state.gui = &dialog;
  // One item at a time, as the desktop's file operation upstream hands the
  // selection to: an item that cannot be moved is asked about, one left
  // where it was is listed with its reason, out of memory ends the run,
  // reported, and nothing is ever deleted permanently instead (zpfm_trash.h).
  zpfRunWorker(
      dialog, state,
      [&] {
        ZpfTrashRun run{sizeof(run), 0, 0, 0, 0, 0, 0, ZPFM_OK};
        zpf_trash_begin(&run, names.size());
        while (!zpf_trash_done(&run)) {
          {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.files = run.moved;
            state.filesTotal = names.size();
          }
          if (state.check())
            return ZPFM_ERR_ABORTED;
          const auto name = names[int(run.item)];
          QString failure;
          const int64_t moved = move(name, &failure);
          const int64_t next = zpf_trash_result(&run, moved);
          if (next < 0)
            return next;
          if (next == ZPF_TRASH_ASK) {
            bool all = false;
            int64_t answer = ZPF_TRASH_CANCEL;
            QMetaObject::invokeMethod(
                &dialog, [&] { answer = ask(name, failure, &all); }, Qt::BlockingQueuedConnection);
            if (answer == ZPF_TRASH_SKIP) {
              std::lock_guard<std::mutex> lock(state.mutex);
              state.diagnostics << name + "\n" + failure;
            }
            zpf_trash_answer(&run, answer, all);
          } else if (moved != ZPFM_OK) {
            std::lock_guard<std::mutex> lock(state.mutex);
            state.diagnostics << name + "\n" + failure;
          }
        }
        // A Cancel in the question says nothing more, as a cancel.
        return run.cancelled ? ZPFM_ERR_ABORTED : ZPFM_OK;
      },
      [&](qint64 active) {
        // The status is the window's title, as the desktop's file operation says.
        dialog.update(state.snapshot(active), dialog.title(), root);
        state.drain(dialog);
      },
      [&](qint64) { state.report(dialog); });
  return state.result;
}
