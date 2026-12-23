// Edits of an archive's items, as upstream's panel makes each: Rename, Create
// Folder, Comment and Delete (Swift's ArchiveEdit.swift).
#include "operation_worker.h"
#include "operations.h"
#include "../../abi/archive/zpfm_operation_mutation.h"
#include "localisation.h"
#include "progress_dialog.h"
#include <vector>
int64_t zpfRunArchiveRename(const ZpfEngineLink *, const QString &name, const QString &newName,
                            QWidget *parent, ZpfFolderModel::OperationIdentity identity) {
  const auto old = name.toUtf8(), next = newName.toUtf8();
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{
      sizeof(cb),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(ZPF_OPERATION_RENAME, parent);
  dialog.setObjectName("ZpfRenameProgress");
  state.gui = &dialog;
  zpfRunWorker(
      dialog, state,
      [&] {
        state.result = zpf_operation_mutation_rename(identity.get(), old, next, &cb);
        return state.result;
      },
      [&](qint64 active) { dialog.update(state.snapshot(active), dialog.title(), name); },
      [&](qint64) { state.report(dialog); });
  return state.result;
}
int64_t zpfRunArchiveCreateFolder(const QString &name, QWidget *parent,
                                  ZpfFolderModel::OperationIdentity identity) {
  const auto next = name.toUtf8();
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{
      sizeof(cb),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(zpfTr("Create Folder"), parent);
  dialog.setObjectName("ZpfCreateFolderProgress");
  state.gui = &dialog;
  zpfRunWorker(
      dialog, state,
      [&] {
        state.result = zpf_operation_mutation_create_folder(identity.get(), next, &cb);
        return state.result;
      },
      [&](qint64 active) { dialog.update(state.snapshot(active), zpfTr("Create Folder"), name); },
      [&](qint64) { state.report(dialog); });
  return state.result;
}
// Reads a member's comment on a worker, as Swift does: a password is asked
// for when the archive needs one, and the window can be cancelled; a failure
// is listed there.
int64_t zpfReadArchiveComment(const QString &name, QWidget *parent,
                              ZpfFolderModel::OperationIdentity identity, QString *text) {
  const auto member = name.toUtf8();
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{
      sizeof(cb),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(ZPF_OPERATION_COMMENT, parent);
  dialog.setObjectName("ZpfCommentReadProgress");
  state.gui = &dialog;
  QByteArray value;
  zpfRunWorker(
      dialog, state,
      [&] {
        // The length convention (zpfLengthString), read again when the
        // comment changed in between, as GTK reads it.
        value = QByteArray::fromStdString(zpfLengthString(
            [&](char *out, int64_t capacity) {
              return zpf_operation_comment_get(identity.get(), member, out, capacity, &cb.read);
            },
            &state.result));
        return state.result;
      },
      [&](qint64 active) { dialog.update(state.snapshot(active), dialog.title(), name); },
      [&](qint64) { state.report(dialog); });
  if (state.result == ZPFM_OK)
    *text = QString::fromUtf8(value);
  return state.result;
}
int64_t zpfRunArchiveComment(const ZpfEngineLink *, const QString &name, const QString &newName,
                             QWidget *parent, ZpfFolderModel::OperationIdentity identity) {
  const auto old = name.toUtf8(), next = newName.toUtf8();
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{
      sizeof(cb),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(ZPF_OPERATION_COMMENT, parent);
  dialog.setObjectName("ZpfCommentProgress");
  state.gui = &dialog;
  zpfRunWorker(
      dialog, state,
      [&] {
        state.result = zpf_operation_mutation_comment(identity.get(), old, next, &cb);
        return state.result;
      },
      [&](qint64 active) { dialog.update(state.snapshot(active), dialog.title(), name); },
      [&](qint64) { state.report(dialog); });
  return state.result;
}
int64_t zpfRunArchiveDelete(const ZpfEngineLink *, const QStringList &names, QWidget *parent,
                            ZpfFolderModel::OperationIdentity identity) {
  std::vector<QByteArray> bytes;
  std::vector<const char *> ptrs;
  for (const auto &name : names)
    bytes.push_back(name.toUtf8());
  for (const auto &b : bytes)
    ptrs.push_back(b.constData());
  ZpfWorkerState state;
  ZpfmUpdateCallbacks cb{
      sizeof(cb),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  ZpfProgressDialog dialog(ZPF_OPERATION_DELETE, parent);
  dialog.setObjectName("ZpfDeleteProgress");
  state.gui = &dialog;
  state.events = &dialog.events();
  zpfRunWorker(
      dialog, state,
      [&] {
        state.result = zpf_operation_mutation_delete(identity.get(), ptrs.data(), ptrs.size(), &cb);
        return state.result;
      },
      [&](qint64 active) { dialog.display(state.snapshot(active)); }, [&](qint64) { state.report(dialog); });
  return state.result;
}
