// The start's plan (ZPF_START, commands/zpfm_command_plan.h): which folder
// each panel opens and how, what a folder that does not open gives way to,
// and what is said in which order, as upstream's file manager starts (FM.cpp's
// WinMain, App.cpp's CApp::Create, PanelFolderChange.cpp's BindToPath).
#include "command_plan.hpp"
#include "../../abi/navigation/zpfm_navigation.h"
#include "../os/os_edge.hpp"
#include <cerrno>
#include <new>
#include <string>
#include <sys/stat.h>

namespace {
// A text-result call (zpfm_text.h) as a string; empty for none or another
// failure. Out of memory is thrown: it ends the start.
template <class Call> std::string text_of(const Call &call) {
  int64_t size = call(nullptr, 0);
  std::string text(size > 1 ? size_t(size) : 0, '\0');
  if (size > 1 && (size = call(&text[0], size)) == int64_t(text.size()))
    return text.substr(0, text.size() - 1);
  if (size == ZPFM_ERR_NO_MEM)
    throw std::bad_alloc();
  return {};
}
// The nearest folder above path on disk, else "/": what macOS shows for a
// start path that did not open (DIVERGENCES.md).
std::string folder_above(std::string path) {
  struct stat st{};
  for (;;) {
    const size_t slash = path.rfind('/');
    path = slash == 0 || slash == std::string::npos ? "/" : path.substr(0, slash);
    if (path.size() == 1)
      return path;
    const zpf::os::Presence found = zpf::os::presence(path.c_str(), true, &st);
    if (found.kind == zpf::os::Presence::There && S_ISDIR(st.st_mode))
      return path;
    if (found.kind == zpf::os::Presence::Failed && found.error == ENOMEM)
      throw std::bad_alloc();
  }
}
// Whether path, absolute, is there and no folder, links followed: a file the
// start opens as an archive (upstream's needOpenArc: FM.cpp's
// DoesFileExist_FollowLink).
bool names_file(const std::string &path) {
  struct stat st{};
  if (path.empty() || path[0] != '/')
    return false;
  const zpf::os::Presence found = zpf::os::presence(path.c_str(), true, &st);
  if (found.kind == zpf::os::Presence::Failed && found.error == ENOMEM)
    throw std::bad_alloc();
  return found.kind == zpf::os::Presence::There && !S_ISDIR(st.st_mode);
}

class StartPlan final : public zpf::Planner {
public:
  StartPlan(const ZpfPlanInput &input)
      : active(int(input.panel)), flags(input.flags), layout(input.result),
        given(input.argument ? input.argument : ""), first(active == 1 && names_file(given) ? 1 : 0) {
    for (int p = 0; p < 2 && input.get; ++p)
      saved[p] = text_of(
          [&](char *out, int64_t capacity) { return zpf_panel_path_load(input.get, p, out, capacity); });
  }
  zpf::PlanStep next(int64_t result, const char *text, const zpf::Text &t) override {
    switch (at) {
    case At::Begin:
      if (flags & ZPF_START_NO_PANELS)
        return show();
      if (layout != ZPFM_OK) {
        at = At::Said;
        return say(
            zpf::frontend_text(ZPF_FRONTEND_TEXT_READ_LAYOUT, t(zpfm_strerror(layout)).c_str(), nullptr, t));
      }
      return begin(first, t);
    case At::Said:
      return begin(first, t);
    case At::Opening:
      if (result >= 0)
        return panel == first ? begin(1 - first, t) : show();
      return failed(text ? text : "");
    case At::Told:
      return elsewhere();
    case At::Ending:
      return end();
    case At::Shown:
      if (const std::string store = text_of([&](char *out, int64_t capacity) {
            return zpf_settings_store_warning_text(t.lookup, t.user, out, capacity);
          });
          !store.empty())
        return box(At::Stored, store);
      [[fallthrough]];
    case At::Stored:
      if (!folderWarning.empty()) {
        at = At::Over;
        return say(folderWarning);
      }
      [[fallthrough]];
    default:
      return {};
    }
  }

private:
  // What the last open tried; after a failure, the next to try.
  enum class Try {
    Given,
    Above,
    Saved,
    Volumes,
    Root
  };
  enum class At {
    Begin,
    Said,
    Opening,
    Told,
    Ending,
    Shown,
    Stored,
    Over
  };
  // Panel p's first open: the start path in the active panel, else its saved
  // folder, else Volumes, as upstream binds its root.
  zpf::PlanStep begin(int p, const zpf::Text &t) {
    panel = p;
    if (p != active || given.empty())
      return saved[p].empty() ? opening(Try::Volumes, ZPFM_PATH_VOLUMES) : opening(Try::Saved, saved[p]);
    if (given[0] == '/')
      return opening(Try::Given, given);
    trying = Try::Given;
    return failed(text_of([&](char *out, int64_t capacity) {
      return zpf_navigation_failure_text(ZPFM_ERR_INVALID_ARG, 0, given.c_str(), nullptr, t.lookup, t.user,
                                         out, capacity);
    }));
  }
  zpf::PlanStep failed(const std::string &told) {
    switch (trying) {
    case Try::Given:
      // Upstream says why and exits; macOS stays open (DIVERGENCES.md).
      if (flags & ZPF_START_STAY_OPEN)
        return told.empty() ? elsewhere() : box(At::Told, told);
      return told.empty() ? end() : box(At::Ending, told);
    case Try::Saved:
      // Said once the window shows, the first only (DIVERGENCES.md).
      if (folderWarning.empty())
        folderWarning = told;
      return opening(Try::Volumes, ZPFM_PATH_VOLUMES);
    case Try::Above:
      return opening(Try::Volumes, ZPFM_PATH_VOLUMES);
    case Try::Volumes:
      return opening(Try::Root, "/");
    default:
      // Upstream ends when a panel cannot be made.
      return told.empty() ? end() : box(At::Ending, told);
    }
  }
  // Where a start path that did not open leaves the panel on macOS.
  zpf::PlanStep elsewhere() {
    return given[0] == '/' ? opening(Try::Above, folder_above(given))
                           : opening(Try::Volumes, ZPFM_PATH_VOLUMES);
  }
  zpf::PlanStep opening(Try what, const std::string &path) {
    at = At::Opening;
    trying = what;
    const bool hidden = !(flags & ZPF_START_TWO_PANELS) && panel != active;
    zpf::PlanStep s;
    s.kind = ZPF_PLAN_RUN;
    s.what = ZPF_START_OPEN;
    s.panel = panel;
    s.flags = (what == Try::Given ? ZPF_NAVIGATION_START : ZPF_NAVIGATION_NEAREST) |
              (hidden ? ZPF_START_HIDDEN : 0);
    s.path = path;
    return s;
  }
  zpf::PlanStep say(const std::string &text) const {
    zpf::PlanStep s;
    s.kind = ZPF_PLAN_RUN;
    s.what = ZPF_START_SAY;
    s.panel = active;
    s.text = text;
    return s;
  }
  zpf::PlanStep show() {
    at = At::Shown;
    zpf::PlanStep s;
    s.kind = ZPF_PLAN_RUN;
    s.what = ZPF_START_SHOW;
    s.panel = active;
    return s;
  }
  zpf::PlanStep box(At after, const std::string &text) {
    at = after;
    zpf::PlanStep s;
    s.kind = ZPF_PLAN_QUESTION;
    s.what = ZPF_PLAN_ASK_OK;
    s.panel = active;
    s.title = "7zpfm";
    s.text = text;
    return s;
  }
  static zpf::PlanStep end() {
    zpf::PlanStep s;
    s.flags = ZPF_START_EXIT;
    return s;
  }
  const int active;
  const int64_t flags, layout;
  const std::string given;
  // The panel opened first: panel 0, or the active panel 1 when the start
  // path is a file, as upstream's CApp::Create, so that one that does not
  // open ends 7zpfm before the other panel opens.
  const int first;
  std::string saved[2], folderWarning;
  At at = At::Begin;
  Try trying = Try::Given;
  int panel = 0;
};
} // namespace

std::unique_ptr<zpf::Planner> zpf::start_plan(const ZpfPlanInput &input, const Text &) {
  return std::unique_ptr<Planner>(new StartPlan(input));
}
