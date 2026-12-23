// Test, the hashes and the checksums' test and file, as Qt's verify.cpp and
// the checksum_test and generate branches of its sevenzip_menu.cpp.
#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/archive/zpfm_test_progress.h"
#include "../../abi/checksum/zpfm_checksum.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "panel.h"
#include "progress_window.h"

namespace {
int64_t testProgress(void *p, const ZpfArchiveProgress *c) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  if (s.events)
    ZpfProgressEvents::observe(s.events, c);
  return s.stopping() ? 1 : 0;
}
void reported(void *p, const char *text) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  try {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.reports.emplace_back(text);
  } catch (...) {
    zpfCallbackFailed(s);
  }
}
} // namespace

int64_t zpfRunOperation(ZpfGtkProgress &window, ZpfWorkerState &state,
                        const std::function<int64_t(const ZpfmUpdateCallbacks *)> &operation,
                        int64_t *itemRows) {
  ZpfmUpdateCallbacks events{
      sizeof(events),
      {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
      ZpfWorkerState::operationEvent};
  state.gui = &window;
  state.events = &window.events();
  bool ended = false;
  const int64_t result = zpfRunWorker(
      window, state, [&] { return state.result = operation(&events); },
      [&](int64_t active) {
        window.displayEvents(state.snapshot(active));
        state.drain(window);
      },
      [&](int64_t active) {
        ended = true;
        window.displayEvents(state.snapshot(active));
        if (itemRows) {
          state.drain(window);
          zpf_progress_info listed{};
          zpf_progress_get(window.model(), &listed);
          *itemRows = listed.messages;
        }
        // What the run listed, then the result's own row when it stopped at
        // it.
        state.report(window);
      });
  // Closed early, the operation having run: what it listed meanwhile is the
  // drag's too, as Qt's; a row the window cannot take (out of memory, said)
  // ends the operation so, not 7zpfm.
  if (itemRows && !ended && !state.told) {
    state.drain(window);
    zpf_progress_info listed{};
    zpf_progress_get(window.model(), &listed);
    *itemRows = listed.messages;
    if (window.failure() != ZPFM_OK)
      return state.result = window.failure();
  }
  return result;
}

void zpfVerify(ZpfGtkPanel *panel, const char *method, GtkWindow *parent, int64_t what,
               const std::vector<std::string> *given, const char *folder) {
  // Names that cannot be read start nothing, said.
  std::vector<std::string> names = given ? *given : std::vector<std::string>();
  if (const int64_t read = given ? ZPFM_OK : panel->selectedNames(what, &names); read != ZPFM_OK) {
    zpfBox(parent,
           zpfCoreText(zpf_operation_title_text, ZPF_OPERATION_TEST, static_cast<const char *>(nullptr),
                       static_cast<int64_t *>(nullptr)),
           zpfEngineError(read));
    return;
  }
  std::vector<const char *> items;
  for (const auto &name : names)
    items.push_back(name.c_str());
  if (items.empty())
    return;
  const std::string source = folder ? folder : panel->path();
  const auto identity = folder ? decltype(panel->identity())() : panel->identity();
  const bool test = std::string(method) == "Test";
  if (!folder && panel->inspection() && !identity) {
    zpfBox(parent,
           zpfCoreText(zpf_operation_title_text, ZPF_OPERATION_TEST, static_cast<const char *>(nullptr),
                       static_cast<int64_t *>(nullptr)),
           zpfFrontendText(ZPF_FRONTEND_TEXT_NO_IDENTITY));
    return;
  }
  ZpfWorkerState state;
  // Upstream's titles and rows (zpf_operation_title_text): a hash inside an
  // archive is titled with its method.
  ZpfGtkProgress window(test       ? ZPF_OPERATION_TEST
                        : identity ? ZPF_OPERATION_HASH_ARCHIVE
                                   : ZPF_OPERATION_HASH,
                        parent, method);
  zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
    std::string scratch;
    if (test)
      return identity ? zpf_operation_read_verify_progress_text(
                            identity.get(), items.data(), int64_t(items.size()), method, events, &state,
                            reported, zpfTextLookup, &scratch, &state, testProgress)
                      : zpf_verify_progress_text(source.c_str(), items.data(), int64_t(items.size()), method,
                                                 events, &state, reported, zpfTextLookup, &scratch, &state,
                                                 testProgress);
    return identity
               ? zpf_operation_read_verify_progress_text(identity.get(), items.data(), int64_t(items.size()),
                                                         method, events, &state, reported, zpfTextLookup,
                                                         &scratch, nullptr, nullptr)
               : zpf_verify_text(source.c_str(), items.data(), int64_t(items.size()), method, events, &state,
                                 reported, zpfTextLookup, &scratch);
  });
  // Like upstream, results with "Errors: N" follow a hash that left inputs
  // out; a Test's summary is titled as the core titles it, on disk or in an
  // archive.
  if (zpf_progress_results_shown(state.result))
    zpfShowResults(parent, !test, zpfRowsText(identity ? ZPF_ROWS_TEST_ARCHIVE_TITLE : ZPF_ROWS_TEST_TITLE),
                   state.reports);
}

void zpfChecksumTest(ZpfGtkPanel *panel, GtkWindow *parent) {
  // Names that cannot be read start nothing, said.
  std::vector<std::string> names;
  if (const int64_t read = panel->selectedNames(ZPFM_SEL_OPERATED, &names); read != ZPFM_OK) {
    zpfBox(parent,
           zpfCoreText(zpf_operation_title_text, ZPF_OPERATION_TEST, static_cast<const char *>(nullptr),
                       static_cast<int64_t *>(nullptr)),
           zpfEngineError(read));
    return;
  }
  std::vector<const char *> items;
  for (const auto &name : names)
    items.push_back(name.c_str());
  if (items.empty())
    return;
  const std::string source = panel->path();
  const bool archived = panel->identity() != nullptr;
  ZpfWorkerState state;
  ZpfGtkProgress window(ZPF_OPERATION_TEST, parent);
  zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
    std::string scratch;
    return zpf_checksum_test_text(source.c_str(), items.data(), int64_t(items.size()), events, &state,
                                  reported, zpfTextLookup, &scratch);
  });
  // A Test's summary is titled as upstream's: "Testing" for archives on
  // disk, "7-Zip" for items inside an archive.
  if (zpf_progress_results_shown(state.result))
    zpfShowResults(parent, false, zpfRowsText(archived ? ZPF_ROWS_TEST_ARCHIVE_TITLE : ZPF_ROWS_TEST_TITLE),
                   state.reports);
}

void zpfChecksumGenerate(ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent) {
  // Names that cannot be read start nothing, said.
  std::vector<std::string> names;
  if (const int64_t read = panel->selectedNames(ZPFM_SEL_OPERATED, &names); read != ZPFM_OK) {
    zpfBox(parent, zpfTr("Checksum"), zpfEngineError(read));
    return;
  }
  std::vector<const char *> items;
  for (const auto &name : names)
    items.push_back(name.c_str());
  if (items.empty())
    return;
  // The folder and the view the panel shows: a path alone cannot tell
  // leaving and returning to the same folder apart.
  const std::string source = panel->path();
  ZpfmFolder *const shown = panel->folder();
  const auto retained = panel->identity();
  std::string scratch;
  const ZpfPlanInput input{
      0, shown, other ? other->folder() : nullptr, 0, source.c_str(), nullptr, ZPFM_OK, nullptr, 0};
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  int64_t r = zpf_command_plan("kHash_Generate_SHA256", &input, zpfTextLookup, &scratch, &plan, &step);
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE) {
    int64_t result = ZPFM_OK;
    if (step.kind != ZPF_PLAN_LIST) {
      // As upstream's "SHA-256 -> name.sha256": written at once where the
      // plan names, an existing checksum file merged without a question, and
      // no results follow.
      ZpfWorkerState state;
      ZpfGtkProgress window(ZPF_OPERATION_GENERATE, parent);
      result = zpfRunOperation(window, state, [&](const ZpfmUpdateCallbacks *events) {
        std::string text;
        return zpf_checksum_generate_text(source.c_str(), items.data(), int64_t(items.size()), step.path,
                                          step.flags & ZPF_GENERATE_PLAN_MERGE, events, &state, reported,
                                          zpfTextLookup, &text);
      });
    } else if (ZpfGtkPanel *listed = step.panel ? other : panel;
               listed && (listed != panel || (panel->folder() == shown && panel->identity() == retained))) {
      std::string error;
      listed->refresh(&error);
    }
    r = zpf_command_plan_next(plan, result, nullptr, zpfTextLookup, &scratch, &step);
  }
  zpf_command_plan_free(plan);
  if (r != ZPFM_OK)
    zpfBox(parent, zpfTr("Checksum"), zpfEngineError(r));
}
