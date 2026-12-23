// Test and the hashes (Swift's Verify.swift).
#include "operation_worker.h"
#include "engine_error.h"
#include "plain_message.h"
#include "operations.h"
#include "../../abi/archive/zpfm_test_progress.h"
#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/checksum/zpfm_checksum.h"
#include "localisation.h"
#include "folder_model.h"
#include "progress_dialog.h"
#include <mutex>
#include <vector>
namespace {
int64_t testProgress(void *p, const ZpfArchiveProgress *c) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  if (s.events)
    ZpfProgressEvents::observe(s.events, c);
  return s.stopping() ? 1 : 0;
}
} // namespace
void zpfVerifyDialog(ZpfFolderModel *model, const char *method, QWidget *parent, const QStringList *chosen,
                     const QString &folder) {
  std::vector<QByteArray> names;
  std::vector<const char *> items;
  // Names that cannot be read start nothing, said.
  int64_t read = ZPFM_OK;
  const QStringList selected = chosen ? *chosen : model->selNames(ZPFM_SEL_OPERATED_SMART, &read);
  if (read != ZPFM_OK) {
    zpfWarning(parent, zpfOperationTitle(ZPF_OPERATION_TEST), zpfEngineError(read));
    return;
  }
  for (const auto &name : selected)
    names.push_back(name.toUtf8());
  for (auto &name : names)
    items.push_back(name.constData());
  if (items.empty())
    return;
  const auto source = (folder.isEmpty() ? model->folderPath() : folder).toUtf8();
  const auto identity =
      folder.isEmpty() ? model->operationIdentity() : decltype(model->operationIdentity())();
  if (folder.isEmpty() && model->inspection() && !identity) {
    zpfWarning(parent, zpfOperationTitle(ZPF_OPERATION_TEST), zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  ZpfWorkerState state;
  ZpfmUpdateCallbacks events{
      sizeof(events),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  // Upstream's titles and rows (zpf_operation_title_text): a hash inside an
  // archive is titled with its method.
  const bool test = QString::fromUtf8(method) == "Test";
  ZpfProgressDialog dialog(test       ? ZPF_OPERATION_TEST
                           : identity ? ZPF_OPERATION_HASH_ARCHIVE
                                      : ZPF_OPERATION_HASH,
                           parent, method);
  dialog.setObjectName("ZpfVerifyProgress");
  state.gui = &dialog;
  state.events = &dialog.events();
  zpfRunWorker(
      dialog, state,
      [&] {
        QByteArray scratch;
        const auto report = [](void *p, const char *text) {
          auto &s = *static_cast<ZpfWorkerState *>(p);
          try {
            std::lock_guard<std::mutex> lock(s.mutex);
            s.reports.append(QString::fromUtf8(text));
          } catch (...) {
            zpfCallbackFailed(s);
          }
        };
        if (QString::fromUtf8(method) == "Test")
          state.result =
              identity
                  ? zpf_operation_read_verify_progress_text(identity.get(), items.data(), items.size(),
                                                            method, &events, &state, report, zpfTextLookup,
                                                            &scratch, &state, testProgress)
                  : zpf_verify_progress_text(source.constData(), items.data(), items.size(), method, &events,
                                             &state, report, zpfTextLookup, &scratch, &state, testProgress);
        else
          state.result = identity ? zpf_operation_read_verify_progress_text(
                                        identity.get(), items.data(), items.size(), method, &events, &state,
                                        report, zpfTextLookup, &scratch, nullptr, nullptr)
                                  : zpf_verify_text(source.constData(), items.data(), items.size(), method,
                                                    &events, &state, report, zpfTextLookup, &scratch);
        return state.result;
      },
      [&](qint64 active) {
        dialog.display(state.snapshot(active));
        state.drain(dialog);
      },
      [&](qint64 active) {
        dialog.display(state.snapshot(active));
        // A failure the window lists gets a second line only when the run
        // stopped at it.
        state.report(dialog);
      });
  // Like upstream, results with "Errors: N" follow a hash that left inputs out;
  // a Test's summary is titled as the core titles it, on disk or in an archive.
  if (zpf_progress_results_shown(state.result))
    zpfShowResults(parent, !test, zpfRowsText(identity ? ZPF_ROWS_TEST_ARCHIVE_TITLE : ZPF_ROWS_TEST_TITLE),
                   state.reports);
}
