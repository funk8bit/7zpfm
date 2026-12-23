#include "message.h"

#include "../../abi/linux/zpfm_linux_desktop.h"
#include "../../abi/text/zpfm_text.h"
#include "../../core/os/fatal_exit.hpp"
#include "localisation.h"
#include "menu_bar.h"
#include "os_names.h"
#include "seams.h"

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <mutex>
#include <new>
#include <thread>
#include <utility>

ZpfGtkSeams &zpfGtkSeams() {
  static ZpfGtkSeams seams;
  return seams;
}

namespace {
// Static initialisation runs on the thread that starts 7zpfm.
const std::thread::id mainThread = std::this_thread::get_id();
std::atomic<int> posted{0};

// One call posted to the main loop, and its end, which its worker waits for.
struct MainCall {
  const std::function<void()> *fn;
  std::mutex mutex;
  std::condition_variable ended;
  bool done = false;
};
gboolean runPosted(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &call = *static_cast<MainCall *>(data);
    --posted;
    (*call.fn)();
    std::lock_guard<std::mutex> lock(call.mutex);
    call.done = true;
    call.ended.notify_all();
    return G_SOURCE_REMOVE;
  });
}
} // namespace

// GtkAlertDialog takes no title, where Qt's and upstream's boxes have one:
// the small titled window ("box"), its one button OK, as theirs.
void zpfBox(GtkWindow *parent, const std::string &title, const std::string &text) {
  if (zpfGtkSeams().box && zpfGtkSeams().box(text.c_str()))
    return;
  zpfAsk(parent, title, text, {zpfTr("OK")}, 0, 0, {}, nullptr, "box");
}

bool zpfChosenPath(GtkWindow *parent, const std::string &title, GFile *chosen, std::string *path) {
  char *native = g_file_get_path(chosen);
  if (!native) {
    zpfBox(parent, title, zpfTr("The item chosen has no local path."));
    return false;
  }
  *path = zpfTextBytes(native);
  g_free(native);
  return true;
}

void zpfShowHelp(GtkWindow *parent, int64_t topic) {
  // What both frontends say (zpf_help_text), built in and offline.
  // A box sized to its text, as Qt's and Swift's: the text whole, wrapped
  // at 80 characters, scrolling down only in a window the screen holds no
  // taller (zpfAsk's text).
  const std::string text = zpfCoreText(zpf_help_text, topic);
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "helpPage");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("Help"));
  gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *helpText = gtk_label_new(text.c_str());
  gtk_widget_set_name(helpText, "text");
  gtk_label_set_wrap(GTK_LABEL(helpText), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(helpText), 80);
  gtk_label_set_xalign(GTK_LABEL(helpText), 0);
  gtk_label_set_selectable(GTK_LABEL(helpText), TRUE);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "textArea");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), helpText);
  gtk_box_append(GTK_BOX(content), scroll);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  gtk_widget_set_halign(ok, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(content), ok);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), ok);
  gtk_widget_grab_focus(ok);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(ok, 0);
  modal.run(GTK_WINDOW(window), parent);
  gtk_window_destroy(GTK_WINDOW(window));
}

bool zpfOnMainThread() {
  return std::this_thread::get_id() == mainThread;
}

void zpfOnMain(const std::function<void()> &fn) {
  if (zpfOnMainThread()) {
    fn();
    return;
  }
  MainCall call{&fn, {}, {}, false};
  ++posted;
  g_idle_add_full(G_PRIORITY_DEFAULT, runPosted, &call, nullptr);
  std::unique_lock<std::mutex> lock(call.mutex);
  call.ended.wait(lock, [&] { return call.done; });
}

int zpfMainCalls() {
  return posted;
}

ZpfGtkModal::~ZpfGtkModal() {
  if (loop_)
    g_main_loop_unref(loop_);
}

void ZpfGtkModal::finishWith(int value) {
  if (given_)
    return;
  given_ = true;
  value_ = value;
  if (loop_)
    g_main_loop_quit(loop_);
}

void ZpfGtkModal::clicked(GtkButton *pressed, gpointer modal) {
  zpfBarrier([&] {
    static_cast<ZpfGtkModal *>(modal)->finishWith(
        GPOINTER_TO_INT(g_object_get_data(G_OBJECT(pressed), "zpf-answer")) - 1);
  });
}

gboolean ZpfGtkModal::closing(GtkWindow *, gpointer modal) {
  return zpfBarrier([&]() -> gboolean {
    auto &self = *static_cast<ZpfGtkModal *>(modal);
    if (self.instead)
      self.instead();
    else
      self.finishWith(self.cancel_);
    return TRUE;
  });
}

void ZpfGtkModal::answers(GtkWidget *pressed, int value) {
  g_object_set_data(G_OBJECT(pressed), "zpf-answer", GINT_TO_POINTER(value + 1));
  g_signal_connect(pressed, "clicked", G_CALLBACK(clicked), this);
}

int ZpfGtkModal::run(GtkWindow *window, GtkWindow *parent) {
  gtk_window_set_modal(window, TRUE);
  if (parent)
    gtk_window_set_transient_for(window, parent);
  const gulong closed = g_signal_connect(window, "close-request", G_CALLBACK(closing), this);
  gtk_window_present(window);
  if (zpfGtkSeams().asking)
    zpfGtkSeams().asking(window);
  if (!given_) {
    loop_ = g_main_loop_new(nullptr, FALSE);
    g_main_loop_run(loop_);
  }
  g_signal_handler_disconnect(window, closed);
  if (!keepShown)
    gtk_widget_set_visible(GTK_WIDGET(window), FALSE);
  return value_;
}

// ponytail: GTK 4.14 names no call to turn hover selection off; it comes
// from the row's own motion controller ("enter", its handler's data the row:
// gtklistfactorywidget.c), whose handler is blocked here, once per row. A
// GTK that selects on hover elsewhere selects again (each list's test says).
void zpfNoHoverSelect(GtkWidget *child) {
  GtkWidget *row = child;
  while (row && gtk_widget_get_parent(row) && !GTK_IS_LIST_VIEW(gtk_widget_get_parent(row)))
    row = gtk_widget_get_parent(row);
  if (!gtk_widget_get_parent(row)) {
    // A row added to a list already shown is bound before it is in the list,
    // which it is once it is shown.
    if (!g_object_get_data(G_OBJECT(child), "zpf-no-hover")) {
      g_object_set_data(G_OBJECT(child), "zpf-no-hover", GINT_TO_POINTER(1));
      g_signal_connect(child, "map", G_CALLBACK(+[](GtkWidget *cell, gpointer) { zpfNoHoverSelect(cell); }),
                       nullptr);
    }
    return;
  }
  if (g_object_get_data(G_OBJECT(row), "zpf-no-hover"))
    return;
  g_object_set_data(G_OBJECT(row), "zpf-no-hover", GINT_TO_POINTER(1));
  GListModel *controllers = gtk_widget_observe_controllers(row);
  for (guint i = 0; i < g_list_model_get_n_items(controllers); ++i) {
    GObject *controller = G_OBJECT(g_list_model_get_item(controllers, i));
    if (GTK_IS_EVENT_CONTROLLER_MOTION(controller))
      g_signal_handlers_block_matched(controller, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, row);
    g_object_unref(controller);
  }
  g_object_unref(controllers);
}

namespace {
struct Hover {
  GtkWidget *list;
  std::function<int64_t(double, double)> row;
  std::function<void(int64_t, GdkModifierType)> select;
  double x = -1, y = -1;
  int64_t at = -1;
  guint timer = 0;
  ~Hover() { stop(); }
  void stop() {
    if (timer)
      g_source_remove(std::exchange(timer, 0));
  }
  void rest() {
    GtkRoot *root = gtk_widget_get_root(list);
    GdkSeat *seat = gdk_display_get_default_seat(gtk_widget_get_display(list));
    if (!root || !seat || !GTK_IS_WINDOW(root) || !gtk_window_is_active(GTK_WINDOW(root)))
      return;
    GdkDevice *pointer = gdk_seat_get_pointer(seat), *keyboard = gdk_seat_get_keyboard(seat);
    if (pointer && (gdk_device_get_modifier_state(pointer) &
                    (GDK_BUTTON1_MASK | GDK_BUTTON2_MASK | GDK_BUTTON3_MASK)))
      return;
    const int64_t last = std::exchange(at, row(x, y));
    if (at >= 0 && at != last)
      select(at, keyboard ? gdk_device_get_modifier_state(keyboard) : GdkModifierType(0));
  }
};
// The row of a list view or column view at a point of list, and its cell
// there (the row's own child in a list view), which may be none.
GtkWidget *rowUnder(GtkWidget *list, double x, double y, GtkWidget **cell) {
  GtkWidget *row = gtk_widget_pick(list, x, y, GTK_PICK_DEFAULT);
  for (*cell = nullptr; row && row != list; row = gtk_widget_get_parent(row)) {
    if (GtkWidget *above = gtk_widget_get_parent(row); above && GTK_IS_LIST_VIEW(above))
      return row;
    *cell = row;
  }
  return nullptr;
}
} // namespace

void zpfHoverSelect(GtkWidget *list, std::function<int64_t(double, double)> row,
                    std::function<void(int64_t, GdkModifierType)> select) {
  auto *hover = new Hover{list, std::move(row), std::move(select)};
  g_object_set_data_full(G_OBJECT(list), "zpf-hover", hover,
                         +[](gpointer data) { delete static_cast<Hover *>(data); });
  GtkEventController *motion = gtk_event_controller_motion_new();
  g_signal_connect(motion, "motion",
                   G_CALLBACK(+[](GtkEventControllerMotion *, double x, double y, gpointer data) {
                     zpfBarrier([&] {
                       auto &hover = *static_cast<Hover *>(data);
                       // Not one sent again as the list changes under it.
                       if (x == hover.x && y == hover.y)
                         return;
                       hover.x = x;
                       hover.y = y;
                       hover.stop();
                       // Windows' SPI_GETMOUSEHOVERTIME.
                       hover.timer = g_timeout_add(400, [](gpointer data) -> gboolean {
                         return zpfBarrier([&]() -> gboolean {
                           auto &hover = *static_cast<Hover *>(data);
                           hover.timer = 0;
                           hover.rest();
                           return G_SOURCE_REMOVE;
                         });
                       }, data);
                     });
                   }),
                   hover);
  g_signal_connect(motion, "leave", G_CALLBACK(+[](GtkEventControllerMotion *, gpointer data) {
                     auto &hover = *static_cast<Hover *>(data);
                     hover.stop();
                     hover.at = -1;
                   }),
                   hover);
  gtk_widget_add_controller(list, motion);
  // Any button, seen before the rows see it and left to them.
  GtkEventController *presses = gtk_event_controller_legacy_new();
  gtk_event_controller_set_propagation_phase(presses, GTK_PHASE_CAPTURE);
  g_signal_connect(presses, "event",
                   G_CALLBACK(+[](GtkEventControllerLegacy *, GdkEvent *event, gpointer data) -> gboolean {
                     return zpfBarrier([&]() -> gboolean {
                       auto &hover = *static_cast<Hover *>(data);
                       if (gdk_event_get_event_type(event) == GDK_BUTTON_PRESS) {
                         hover.stop();
                         hover.at = hover.row(hover.x, hover.y);
                       }
                       return FALSE;
                     });
                   }),
                   hover);
  gtk_widget_add_controller(list, presses);
}

void zpfHoverSelectRows(GtkWidget *list, std::function<bool(GtkWidget *)> takes,
                        std::function<void(GtkWidget *)> after) {
  // A row is told by its widget, which GTK 4.14 gives no position for, and
  // selected by GTK's own action for a click on it.
  zpfHoverSelect(
      list,
      [list, takes](double x, double y) -> int64_t {
        GtkWidget *cell = nullptr, *row = rowUnder(list, x, y, &cell);
        if (cell && !GTK_IS_LABEL(cell))
          cell = gtk_widget_get_first_child(cell);
        return row && (!takes || (cell && takes(cell))) ? int64_t(reinterpret_cast<intptr_t>(row)) : -1;
      },
      [after](int64_t at, GdkModifierType held) {
        auto *row = reinterpret_cast<GtkWidget *>(intptr_t(at));
        const bool modify = held & GDK_CONTROL_MASK, extend = held & GDK_SHIFT_MASK;
        if (modify || extend || !(gtk_widget_get_state_flags(row) & GTK_STATE_FLAG_SELECTED))
          gtk_widget_activate_action(row, "listitem.select", "(bb)", modify, extend);
        if (after)
          after(gtk_widget_get_first_child(row));
      });
}

GtkWidget *zpfDialogBox(GtkOrientation orientation, int spacing) {
  GtkWidget *box = gtk_box_new(orientation, spacing);
  gtk_widget_set_margin_start(box, 12);
  gtk_widget_set_margin_end(box, 12);
  gtk_widget_set_margin_top(box, 12);
  gtk_widget_set_margin_bottom(box, 12);
  return box;
}

void zpfEscapeCloses(GtkWindow *window) {
  GtkEventController *keys = gtk_shortcut_controller_new();
  gtk_shortcut_controller_add_shortcut(
      GTK_SHORTCUT_CONTROLLER(keys),
      gtk_shortcut_new(gtk_keyval_trigger_new(GDK_KEY_Escape, GdkModifierType(0)),
                       gtk_named_action_new("window.close")));
  gtk_widget_add_controller(GTK_WIDGET(window), keys);
}

int zpfAsk(GtkWindow *parent, const std::string &title, const std::string &text,
           const std::vector<std::string> &buttons, int preferred, int cancel, const std::string &checkText,
           bool *checked, const char *name, const std::string &detail) {
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, name);
  zpfSetWindowTitle(GTK_WINDOW(window), title);
  gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 12);
  // The text may hold names: plain text, wrapped.
  GtkWidget *said = gtk_label_new(text.c_str());
  gtk_widget_set_name(said, "text");
  gtk_label_set_wrap(GTK_LABEL(said), TRUE);
  gtk_label_set_max_width_chars(GTK_LABEL(said), 60);
  gtk_label_set_xalign(GTK_LABEL(said), 0);
  gtk_label_set_selectable(GTK_LABEL(said), TRUE);
  // Whole, unless the window would be taller than the screen gives it (a
  // path deeper than the system takes as one): then it scrolls, down.
  GtkWidget *saying = gtk_scrolled_window_new();
  gtk_widget_set_name(saying, "textArea");
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(saying), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(saying), TRUE);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(saying), TRUE);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(saying), said);
  gtk_box_append(GTK_BOX(content), saying);
  if (!detail.empty()) {
    // Wrapped as the text, a name too long for a line broken within it, as
    // Qt's informative and detailed texts; only a long list scrolls, down.
    GtkWidget *below = gtk_label_new(detail.c_str());
    gtk_widget_set_name(below, "detail");
    gtk_label_set_wrap(GTK_LABEL(below), TRUE);
    gtk_label_set_wrap_mode(GTK_LABEL(below), PANGO_WRAP_WORD_CHAR);
    gtk_label_set_max_width_chars(GTK_LABEL(below), 60);
    gtk_label_set_xalign(GTK_LABEL(below), 0);
    gtk_label_set_yalign(GTK_LABEL(below), 0);
    gtk_label_set_selectable(GTK_LABEL(below), TRUE);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_widget_set_name(scroll, "detailArea");
    gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
    gtk_scrolled_window_set_propagate_natural_width(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
    gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 200);
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), below);
    gtk_box_append(GTK_BOX(content), scroll);
  }
  GtkWidget *box = nullptr;
  if (!checkText.empty()) {
    box = gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(checkText).c_str());
    gtk_widget_set_name(box, "check");
    gtk_check_button_set_active(GTK_CHECK_BUTTON(box), checked && *checked);
    gtk_box_append(GTK_BOX(content), box);
  }
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  ZpfGtkModal modal(cancel);
  GtkWidget *first = nullptr;
  for (size_t i = 0; i < buttons.size(); ++i) {
    GtkWidget *choice = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(buttons[i]).c_str());
    gtk_widget_set_name(choice, ("answer" + std::to_string(i)).c_str());
    modal.answers(choice, int(i));
    gtk_box_append(GTK_BOX(row), choice);
    if (int(i) == preferred)
      first = choice;
  }
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(window), content);
  zpfEscapeCloses(GTK_WINDOW(window));
  if (first) {
    gtk_window_set_default_widget(GTK_WINDOW(window), first);
    gtk_widget_grab_focus(first);
  }
  const int pressed = modal.run(GTK_WINDOW(window), parent);
  if (box && checked)
    *checked = gtk_check_button_get_active(GTK_CHECK_BUTTON(box));
  gtk_window_destroy(GTK_WINDOW(window));
  return pressed;
}

void zpfFatal() noexcept {
  std::string text;
  try {
    try {
      throw;
    } catch (const std::bad_alloc &) {
      zpf::out_of_memory_exit();
    } catch (const std::exception &e) {
      char *valid = g_utf8_make_valid(e.what(), -1);
      text = valid;
      g_free(valid);
    } catch (...) {
      text = zpfTr("Unknown error");
    }
    std::fprintf(stderr, "7zpfm: %s\n", text.c_str());
    std::fflush(nullptr);
    // Outside the main loop GTK may not have started: it starts for the box
    // when there is a display to show it on (a failed gtk_init_check leaves
    // GTK started, with no display). Titled as upstream's (FM.cpp's
    // ErrorMessage) and Qt's.
    if (gdk_display_get_default() || (zpf_desktop_has_display() && gtk_init_check()))
      zpfBox(nullptr, "7-Zip", text);
  } catch (const std::bad_alloc &) {
    // The text or its box could not be made.
    zpf::out_of_memory_exit();
  } catch (...) {
  }
  std::fflush(nullptr);
  std::_Exit(1);
}
