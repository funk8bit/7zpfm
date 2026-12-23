// A command's plan inside the core (commands/zpfm_command_plan.h): each
// command's plan is a Planner, which zpf_command_plan makes by the command's
// symbol and zpf_command_plan_next asks for each step in turn.
#pragma once
#include "../../abi/commands/zpfm_command_plan.h"
#include "text.hpp"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace zpf {
// A step as a plan makes it: ZpfPlanStep with its strings and its items.
struct PlanStep {
  int64_t kind = ZPF_PLAN_DONE, what = 0, panel = 0, flags = 0;
  std::string title, text, path, name;
  std::vector<std::string> items;
};
// A command's steps in order. next gives the first step (result ZPFM_OK,
// text NULL), then each one after the result of the step before, as
// zpf_command_plan_next takes it, worded in t. A failure, out of memory
// among them, is thrown, and ends the plan.
class Planner {
public:
  virtual ~Planner() = default;
  virtual PlanStep next(int64_t result, const char *text, const Text &t) = 0;
};
// The plan of planner and its first step, as zpf_command_plan gives a
// command's: ZPFM_OK with *plan set, or the failure with *plan NULL
// (INVALID_ARG for a NULL argument).
int64_t command_plan(std::unique_ptr<Planner> planner, ZpfTextLookup lookup, void *user,
                     ZpfCommandPlan **plan, ZpfPlanStep *step) noexcept;
// Each command's plan, by its symbol's row (command_plan_zpfm.cpp).
std::unique_ptr<Planner> start_plan(const ZpfPlanInput &input, const Text &t); // ZPF_START
// Extract's (extract_plan_zpfm.cpp): which is 0 for the toolbar's, else the
// 7-Zip submenu's ZPF_SEVENZIP_EXTRACT, _EXTRACT_HERE or _EXTRACT_TO.
std::unique_ptr<Planner> extract_plan(const ZpfPlanInput &input, int64_t which);
std::unique_ptr<Planner> generate_plan(const ZpfPlanInput &input, const Text &t); // kHash_Generate_SHA256
// Add's: format "" for the Add dialog's ("kMenuCmdID_Toolbar_Add", "kCompress",
// "kCompressEmail"), else the format Add to "name.7z" and the like take; email
// for Compress and email's.
std::unique_ptr<Planner> add_plan(const ZpfPlanInput &input, const char *format, bool email, const Text &t);
// Copy To's and Move To's (move), and Copy and Move to Same's (same).
std::unique_ptr<Planner> transfer_plan(const ZpfPlanInput &input, bool move, bool same, const Text &t);
// Delete's, permanent for Shift+Delete's.
std::unique_ptr<Planner> delete_plan(const ZpfPlanInput &input, bool permanent, const Text &t);
// Rename's, Create Folder's and Create File's (operation: zpfm.h's ZPFM_MUTATE_*).
std::unique_ptr<Planner> name_plan(const ZpfPlanInput &input, int64_t operation, const Text &t);
std::unique_ptr<Planner> comment_plan(const ZpfPlanInput &input, const Text &t); // IDM_COMMENT
std::unique_ptr<Planner> link_plan(const ZpfPlanInput &input, const Text &t);    // IDM_LINK
// Split File's (split) and Combine Files'.
std::unique_ptr<Planner> parts_plan(const ZpfPlanInput &input, bool split, const Text &t);
// Copy's and Cut's (cut) of files, and Paste's.
std::unique_ptr<Planner> clipboard_plan(const ZpfPlanInput &input, bool cut, const Text &t);
std::unique_ptr<Planner> paste_plan(const ZpfPlanInput &input, const Text &t); // IDM_EDIT_PASTE
// A drop's once zpf_transfer_drop decided it (ZPF_DROP), and the end of this
// process's own drag (ZPF_DRAG_END).
std::unique_ptr<Planner> drop_plan(const ZpfPlanInput &input, const Text &t);
std::unique_ptr<Planner> drag_end_plan(const ZpfPlanInput &input, const Text &t);
// The external file's, and Diff's, once its program has ended (ZPF_EXTERNAL).
std::unique_ptr<Planner> external_plan(const ZpfPlanInput &input, const Text &t);
// The levels a panel leaves (zpf_route_leave_plan).
std::unique_ptr<Planner> leave_plan(ZpfRoute *route, int64_t panel, int64_t leaving);
} // namespace zpf
