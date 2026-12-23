// The command plans' mechanism (commands/zpfm_command_plan.h): a plan made
// by its command's symbol, and its steps one at a time, each after the
// result of the one before.
#include "command_plan.hpp"
#include "../ops/exception_barrier.hpp"
#include "../ops/zpf_folder.h"
#include "../../abi/commands/zpfm_command_gate.h"
#include <array>
#include <cstring>
#include <utility>

struct ZpfCommandPlan {
  std::unique_ptr<zpf::Planner> planner;
  zpf::PlanStep step;              // the step last given, which *step's strings are
  std::vector<const char *> items; // its items, as *step gives them
  bool over = false;               // it gave ZPF_PLAN_DONE, or failed
};
namespace {
// Each command's plan by its symbol: a row for each as its plan moves onto
// the mechanism.
struct Entry {
  const char *symbol;
  std::unique_ptr<zpf::Planner> (*make)(const ZpfPlanInput &input, const zpf::Text &t);
};
template <int64_t which> std::unique_ptr<zpf::Planner> extract(const ZpfPlanInput &input, const zpf::Text &) {
  return zpf::extract_plan(input, which);
}
// Add's, as upstream's context menu's commands take their format and email.
template <bool email> std::unique_ptr<zpf::Planner> add(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::add_plan(input, "", email, t);
}
template <bool zip, bool email>
std::unique_ptr<zpf::Planner> addTo(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::add_plan(input, zip ? "zip" : "7z", email, t);
}
template <bool move, bool same>
std::unique_ptr<zpf::Planner> transfer(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::transfer_plan(input, move, same, t);
}
template <bool permanent>
std::unique_ptr<zpf::Planner> deletes(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::delete_plan(input, permanent, t);
}
template <int64_t operation>
std::unique_ptr<zpf::Planner> names(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::name_plan(input, operation, t);
}
template <bool split> std::unique_ptr<zpf::Planner> parts(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::parts_plan(input, split, t);
}
template <bool cut> std::unique_ptr<zpf::Planner> clipboard(const ZpfPlanInput &input, const zpf::Text &t) {
  return zpf::clipboard_plan(input, cut, t);
}
const std::array<Entry, 32> plans{{{"ZPF_START", zpf::start_plan},
                                   {"kMenuCmdID_Toolbar_Extract", extract<0>},
                                   {"kExtract", extract<ZPF_SEVENZIP_EXTRACT>},
                                   {"kExtractHere", extract<ZPF_SEVENZIP_EXTRACT_HERE>},
                                   {"kExtractTo", extract<ZPF_SEVENZIP_EXTRACT_TO>},
                                   {"kHash_Generate_SHA256", zpf::generate_plan},
                                   {"kMenuCmdID_Toolbar_Add", add<false>},
                                   {"kCompress", add<false>},
                                   {"kCompressEmail", add<true>},
                                   {"kCompressTo7z", addTo<false, false>},
                                   {"kCompressTo7zEmail", addTo<false, true>},
                                   {"kCompressToZip", addTo<true, false>},
                                   {"kCompressToZipEmail", addTo<true, true>},
                                   {"IDM_COPY_TO", transfer<false, false>},
                                   {"IDM_MOVE_TO", transfer<true, false>},
                                   {"ZPF_COPY_SAME", transfer<false, true>},
                                   {"ZPF_MOVE_SAME", transfer<true, true>},
                                   {"IDM_DELETE", deletes<false>},
                                   {"ZPF_PERMANENT_DELETE", deletes<true>},
                                   {"IDM_RENAME", names<ZPFM_MUTATE_RENAME>},
                                   {"IDM_CREATE_FOLDER", names<ZPFM_MUTATE_CREATE_FOLDER>},
                                   {"IDM_CREATE_FILE", names<ZPFM_MUTATE_CREATE_FILE>},
                                   {"IDM_COMMENT", zpf::comment_plan},
                                   {"IDM_LINK", zpf::link_plan},
                                   {"IDM_SPLIT", parts<true>},
                                   {"IDM_COMBINE", parts<false>},
                                   {"IDM_EDIT_COPY", clipboard<false>},
                                   {"IDM_EDIT_CUT", clipboard<true>},
                                   {"IDM_EDIT_PASTE", zpf::paste_plan},
                                   {"ZPF_DROP", zpf::drop_plan},
                                   {"ZPF_DRAG_END", zpf::drag_end_plan},
                                   {"ZPF_EXTERNAL", zpf::external_plan}}};
// Keeps next as the plan's step and gives it in *out, its items too.
void give(ZpfCommandPlan &plan, zpf::PlanStep &&next, ZpfPlanStep *out) {
  std::vector<const char *> items(next.items.size()); // made first: a failure changes nothing
  plan.step = std::move(next);
  for (size_t i = 0; i < items.size(); ++i)
    items[i] = plan.step.items[i].c_str();
  plan.items = std::move(items);
  plan.over = plan.step.kind == ZPF_PLAN_DONE;
  const auto &s = plan.step;
  *out = {s.kind,
          s.what,
          s.panel,
          s.flags,
          s.title.c_str(),
          s.text.c_str(),
          s.path.c_str(),
          s.name.c_str(),
          plan.items.empty() ? nullptr : plan.items.data(),
          int64_t(plan.items.size())};
}
// Whether step can end with result: a box with one of its buttons, a dialog
// with OK or Cancel, any step with a failure. Another step's result is the
// frontend's.
bool ends(const zpf::PlanStep &step, int64_t result) {
  if (result < 0)
    return true;
  if (step.kind == ZPF_PLAN_DIALOG)
    return result == ZPF_PLAN_OK || result == ZPF_PLAN_CANCEL;
  if (step.kind != ZPF_PLAN_QUESTION)
    return true;
  const bool ok = step.what == ZPF_PLAN_ASK_OK || step.what == ZPF_PLAN_ASK_OK_CANCEL;
  switch (result) {
  case ZPF_PLAN_OK:
    return ok;
  case ZPF_PLAN_CANCEL:
    return step.what == ZPF_PLAN_ASK_YES_NO_CANCEL || step.what == ZPF_PLAN_ASK_OK_CANCEL;
  case ZPF_PLAN_YES:
  case ZPF_PLAN_NO:
    return !ok;
  default:
    return false;
  }
}
} // namespace

int64_t zpf::command_plan(std::unique_ptr<Planner> planner, ZpfTextLookup lookup, void *user,
                          ZpfCommandPlan **plan, ZpfPlanStep *step) noexcept {
  if (plan)
    *plan = nullptr;
  if (!planner || !plan || !step)
    return ZPFM_ERR_INVALID_ARG;
  return entry([&]() -> int64_t {
    std::unique_ptr<ZpfCommandPlan> made(new ZpfCommandPlan{std::move(planner), {}, {}, false});
    give(*made, made->planner->next(ZPFM_OK, nullptr, Text{lookup, user}), step);
    *plan = made.release();
    return ZPFM_OK;
  });
}

extern "C" {
int64_t zpf_command_plan(const char *symbol, const ZpfPlanInput *input, ZpfTextLookup lookup, void *user,
                         ZpfCommandPlan **plan, ZpfPlanStep *step) {
  if (plan)
    *plan = nullptr;
  if (!symbol || !input || !plan || !step || (input->panel != 0 && input->panel != 1))
    return ZPFM_ERR_INVALID_ARG;
  for (const Entry &row : plans)
    if (!std::strcmp(row.symbol, symbol))
      return zpf::entry([&]() -> int64_t {
        ZpfCtxUse here(input->folder), there(input->other);
        return zpf::command_plan(row.make(*input, zpf::Text{lookup, user}), lookup, user, plan, step);
      });
  return ZPFM_ERR_INVALID_ARG;
}
int64_t zpf_command_plan_next(ZpfCommandPlan *plan, int64_t result, const char *text, ZpfTextLookup lookup,
                              void *user, ZpfPlanStep *step) {
  if (!plan || !step || plan->over || !ends(plan->step, result))
    return ZPFM_ERR_INVALID_ARG;
  const int64_t r = zpf::entry([&]() -> int64_t {
    give(*plan, plan->planner->next(result, text, zpf::Text{lookup, user}), step);
    return ZPFM_OK;
  });
  if (r != ZPFM_OK)
    plan->over = true;
  return r;
}
int64_t zpf_route_leave_plan(ZpfRoute *route, int64_t panel, int64_t leaving, ZpfTextLookup lookup,
                             void *user, ZpfCommandPlan **plan, ZpfPlanStep *step) {
  if (plan)
    *plan = nullptr;
  if (!route || !plan || !step || (panel != 0 && panel != 1))
    return ZPFM_ERR_INVALID_ARG;
  return zpf::entry([&]() -> int64_t {
    return zpf::command_plan(zpf::leave_plan(route, panel, leaving), lookup, user, plan, step);
  });
}
void zpf_command_plan_free(ZpfCommandPlan *plan) {
  delete plan;
}
}
