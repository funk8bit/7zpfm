#include "progress_window.h"

#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/display/zpfm_taskbar.h"
#include "../../core/os/fatal_exit.hpp"
#include "desktop_integration.h"
#include "localisation.h"
#include "menu_bar.h"
#include "seams.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

namespace {
// The labels' sources, which the core gives by field (zpf_progress_label).
[[maybe_unused]] const char *const progressLabelSources[] = {
    ZPF_TEXT("Elapsed time:"), ZPF_TEXT("Remaining time:"),  ZPF_TEXT("Files:"),
    ZPF_TEXT("Errors:"),       ZPF_TEXT("Total size:"),      ZPF_TEXT("Speed:"),
    ZPF_TEXT("Processed:"),    ZPF_TEXT("Compressed size:"), ZPF_TEXT("Compression ratio:")};

GtkWidget *plainLabel(const char *name, float xalign = 0) {
  GtkWidget *label = gtk_label_new("");
  gtk_widget_set_name(label, name);
  gtk_label_set_xalign(GTK_LABEL(label), xalign);
  return label;
}

// A button with its mnemonic label, given only when it changes.
void setButtonText(GtkWidget *pressed, const std::string &text) {
  const char *now = gtk_button_get_label(GTK_BUTTON(pressed));
  if (!now || text != now)
    gtk_button_set_label(GTK_BUTTON(pressed), text.c_str());
}

// A message list (the progress window's, the messages window's): a number
// column and the message, each row a line; number gives the first's text.
struct Numbering {
  std::function<std::string(guint)> number;
};
void cellSetup(GtkSignalListItemFactory *, GObject *object, gpointer) {
  zpfBarrier([&] {
    GtkWidget *cell = gtk_label_new("");
    gtk_label_set_xalign(GTK_LABEL(cell), 0);
    gtk_list_item_set_child(GTK_LIST_ITEM(object), cell);
  });
}
void numberBind(GtkSignalListItemFactory *, GObject *object, gpointer data) {
  zpfBarrier([&] {
    auto *listItem = GTK_LIST_ITEM(object);
    const std::string text = static_cast<Numbering *>(data)->number(gtk_list_item_get_position(listItem));
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(listItem)), text.c_str());
  });
}
void textBind(GtkSignalListItemFactory *, GObject *object, gpointer) {
  zpfBarrier([&] {
    auto *listItem = GTK_LIST_ITEM(object);
    auto *row = GTK_STRING_OBJECT(gtk_list_item_get_item(listItem));
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(listItem)), gtk_string_object_get_string(row));
  });
}
void forget(gpointer data) {
  delete static_cast<Numbering *>(data);
}
GtkListItemFactory *factory(Numbering *numbering) {
  GtkListItemFactory *made = gtk_signal_list_item_factory_new();
  g_signal_connect(made, "setup", G_CALLBACK(cellSetup), nullptr);
  if (numbering)
    g_signal_connect_data(
        made, "bind", G_CALLBACK(numberBind), numbering,
        GClosureNotify(+[](gpointer data, GClosure *) { zpfBarrier([&] { forget(data); }); }),
        GConnectFlags(0));
  else
    g_signal_connect(made, "bind", G_CALLBACK(textBind), nullptr);
  return made;
}
// The list's columns, the headers shown or not (GTK 4 has no call to hide
// them: the header is the view's "header" child).
GtkWidget *messageList(GtkSelectionModel *rows, std::function<std::string(guint)> number, bool header) {
  GtkWidget *view = gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(rows)));
  gtk_widget_set_name(view, "messages");
  gtk_column_view_set_reorderable(GTK_COLUMN_VIEW(view), FALSE);
  GtkColumnViewColumn *first = gtk_column_view_column_new("", factory(new Numbering{std::move(number)}));
  gtk_column_view_append_column(GTK_COLUMN_VIEW(view), first);
  g_object_unref(first);
  const std::string caption = zpfTr("Message");
  GtkColumnViewColumn *second = gtk_column_view_column_new(caption.c_str(), factory(nullptr));
  gtk_column_view_column_set_expand(second, TRUE);
  gtk_column_view_append_column(GTK_COLUMN_VIEW(view), second);
  g_object_unref(second);
  if (!header)
    for (GtkWidget *child = gtk_widget_get_first_child(view); child;
         child = gtk_widget_get_next_sibling(child))
      if (!std::strcmp(gtk_widget_get_css_name(child), "header"))
        gtk_widget_set_visible(child, FALSE);
  return view;
}
GtkWidget *scrolledList(GtkWidget *list) {
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll, "listArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), list);
  gtk_widget_set_vexpand(scroll, TRUE);
  return scroll;
}
// The selected positions of rows, in order.
std::vector<guint> selectedRows(GtkSelectionModel *rows) {
  std::vector<guint> out;
  GtkBitset *set = gtk_selection_model_get_selection(rows);
  GtkBitsetIter at;
  guint position = 0;
  for (bool more = gtk_bitset_iter_init_first(&at, set, &position); more;
       more = gtk_bitset_iter_next(&at, &position))
    out.push_back(position);
  gtk_bitset_unref(set);
  return out;
}
// A key of the list's that runs fn (Ctrl+C and the others).
void listKey(GtkEventController *keys, guint keyval, GdkModifierType state, GtkShortcutFunc fn,
             gpointer data) {
  gtk_shortcut_controller_add_shortcut(
      GTK_SHORTCUT_CONTROLLER(keys),
      gtk_shortcut_new(gtk_keyval_trigger_new(keyval, state), gtk_callback_action_new(fn, data, nullptr)));
}
GtkEventController *listKeys(GtkWidget *list) {
  GtkEventController *keys = gtk_shortcut_controller_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  gtk_widget_add_controller(list, keys);
  return keys;
}
gboolean copyPressed(GtkWidget *, GVariant *, gpointer window) {
  return zpfBarrier([&]() -> gboolean {
    static_cast<ZpfGtkProgress *>(window)->copyMessages();
    return TRUE;
  });
}
void backgroundClicked(GtkButton *, gpointer window) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkProgress *>(window);
    zpf_schedule_set(self.schedule(), zpf_schedule_status(self.schedule()) == 1 ? 1 : 0);
    self.refresh();
  });
}
void pauseClicked(GtkButton *, gpointer window) {
  zpfBarrier([&] {
    auto &self = *static_cast<ZpfGtkProgress *>(window);
    zpf_progress_pause(self.model());
    self.refresh();
  });
}
void cancelClicked(GtkButton *, gpointer window) {
  zpfBarrier([&] { static_cast<ZpfGtkProgress *>(window)->reject(); });
}
} // namespace

ZpfPasswordStore &zpfPasswordSettings() {
  static ZpfPasswordStore store;
  return store;
}

int64_t zpfAskPassword(GtkWindow *owner, zpf_progress_clock *clock, std::string &answer) noexcept {
  // Read on the thread the engine asks on.
  const int64_t kind = zpf_password_question_kind();
  // The cancel question can open between the wait and the question's turn on
  // the main thread: the question then waits again.
  constexpr int64_t again = 2;
  int64_t result = again;
  while (result == again) {
    if (clock && zpf_progress_clock_ask(clock) != ZPFM_OK)
      return ZPFM_ERR_ABORTED;
    result = ZPF_PASSWORD_DECLINED;
    const auto ask = [&] {
      if (clock) {
        const auto ready = zpf_progress_clock_may_ask(clock);
        if (ready != ZPFM_OK) {
          result = ready == 1 ? again : ZPFM_ERR_ABORTED;
          return;
        }
      }
      try {
        const ZpfPasswordStore settings = zpfPasswordSettings();
        const bool store = settings.get && settings.set;
        const int64_t loaded = store ? zpf_password_show_load(kind, settings.get) : 0;
        if (loaded == ZPFM_ERR_NO_MEM) {
          result = loaded;
          return;
        }
        bool shown = loaded == 1;
        for (;;) {
          GtkWidget *window = gtk_window_new();
          gtk_widget_set_name(window, "passwordQuestion");
          zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("Enter password"));
          gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
          GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
          GtkWidget *prompt = gtk_label_new(zpfTr("Enter password:").c_str());
          gtk_widget_set_name(prompt, "prompt");
          gtk_label_set_xalign(GTK_LABEL(prompt), 0);
          // A field, not a GtkPasswordEntry, whose text shows only through
          // its own peek icon, never from a check box (2.9).
          GtkWidget *field = gtk_entry_new();
          gtk_widget_set_name(field, "password");
          gtk_entry_set_input_purpose(GTK_ENTRY(field), GTK_INPUT_PURPOSE_PASSWORD);
          gtk_entry_set_visibility(GTK_ENTRY(field), shown);
          gtk_entry_set_activates_default(GTK_ENTRY(field), TRUE);
          gtk_editable_set_width_chars(GTK_EDITABLE(field), 40);
          gtk_label_set_mnemonic_widget(GTK_LABEL(prompt), field);
          GtkWidget *showBox =
              gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Show password")).c_str());
          gtk_widget_set_name(showBox, "showPassword");
          gtk_check_button_set_active(GTK_CHECK_BUTTON(showBox), shown);
          g_signal_connect(showBox, "toggled", G_CALLBACK(+[](GtkCheckButton *box, gpointer entry) {
                             zpfBarrier([&] {
                               gtk_entry_set_visibility(GTK_ENTRY(entry), gtk_check_button_get_active(box));
                             });
                           }),
                           field);
          GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
          gtk_widget_set_halign(row, GTK_ALIGN_END);
          GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
          gtk_widget_set_name(ok, "ok");
          GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
          gtk_widget_set_name(cancel, "cancel");
          gtk_box_append(GTK_BOX(row), ok);
          gtk_box_append(GTK_BOX(row), cancel);
          // The check box below the field, above OK and Cancel, as upstream's.
          gtk_box_append(GTK_BOX(content), prompt);
          gtk_box_append(GTK_BOX(content), field);
          gtk_box_append(GTK_BOX(content), showBox);
          gtk_box_append(GTK_BOX(content), row);
          gtk_window_set_child(GTK_WINDOW(window), content);
          gtk_window_set_default_widget(GTK_WINDOW(window), ok);
          zpfEscapeCloses(GTK_WINDOW(window));
          gtk_widget_grab_focus(field);
          ZpfGtkModal modal(0);
          modal.answers(ok, 1);
          modal.answers(cancel, 0);
          const bool accepted = modal.run(GTK_WINDOW(window), owner) == 1;
          shown = gtk_check_button_get_active(GTK_CHECK_BUTTON(showBox));
          // The field's whole text, a NUL too, as its buffer holds it
          // (GTK's own text ends at one), so a NUL is refused below.
          GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(field));
          const std::string typed(gtk_entry_buffer_get_text(buffer), gtk_entry_buffer_get_bytes(buffer));
          gtk_window_destroy(GTK_WINDOW(window));
          if (!accepted)
            return;
          if (zpf_archive_password_check_text(nullptr, nullptr, typed.c_str(), int64_t(typed.size())) ==
              ZPF_ARCHIVE_PASSWORD_NUL) {
            zpfBox(owner, zpfTr("Enter password"), zpfFrontendText(ZPF_FRONTEND_TEXT_PASSWORD_NUL));
            continue;
          }
          // As upstream, OK keeps a change of a reading question's box; a
          // failed save is ignored, as upstream ignores Save_ShowPassword's,
          // but out of memory there, a settings save, ends 7zpfm at the
          // fatal exit (fatal_exit.hpp) before any answer is given.
          if (store && zpf_password_show_save(kind, loaded, shown ? 1 : 0, settings.set) == ZPFM_ERR_NO_MEM)
            zpf::out_of_memory_exit();
          answer = typed;
          result = ZPFM_OK;
          return;
        }
      } catch (...) {
        result = ZPFM_ERR_NO_MEM;
      }
    };
    try {
      zpfOnMain(ask);
    } catch (...) {
      return ZPFM_ERR_NO_MEM;
    }
  }
  return result;
}

void ZpfProgressEvents::take(int64_t kind, const char *path, int64_t result) {
  const auto changes = zpf_operation_event_changes(kind, result);
  if (changes <= 0)
    return;
  const std::string text = path ? path : "";
  const std::string words = changes & ZPF_EVENT_STATUS
                                ? zpfCoreText(zpf_operation_event_status, kind, path, result)
                                : std::string();
  std::lock_guard<std::mutex> lock(mutex);
  if (changes & ZPF_EVENT_STATUS)
    status = words;
  if (changes & ZPF_EVENT_ITEM)
    item = text;
  if (changes & ZPF_EVENT_TITLE)
    title = text;
}

int64_t ZpfProgressEvents::observe(void *self, const ZpfArchiveProgress *snapshot) {
  auto &events = *static_cast<ZpfProgressEvents *>(self);
  std::lock_guard<std::mutex> lock(events.mutex);
  events.sizes = *snapshot;
  events.sized = true;
  return 0;
}

ZpfGtkProgress::ZpfGtkProgress(const std::string &title, GtkWindow *parent)
    : parent_(parent), operation_(title) {
  // The model is small bookkeeping made before the operation starts: out of
  // memory there ends 7zpfm (fatal_exit.hpp) before any worker; only an
  // invalid call leaves it null.
  if (const int opened = zpf_progress_open(ZPF_PROGRESS_ABI_VERSION, &state_)) {
    if (opened == -2)
      zpf::out_of_memory_exit();
    state_ = nullptr;
  }
  // The taskbar shows the newest operation; when this one ends the one
  // before shows again (zpfm_taskbar.h). The scheduling job and the lease
  // are small and have to be had: without either 7zpfm ends (fatal_exit.hpp),
  // where the operation would run unscheduled or unshown.
  if (zpf_schedule_open(1, &scheduling_) || (taskbar_ = zpf_taskbar_lease()) <= 0)
    zpf::out_of_memory_exit();
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "progressWindow");
  gtk_window_set_default_size(GTK_WINDOW(window_), 570, 350);
  gtk_window_set_modal(GTK_WINDOW(window_), TRUE);
  if (parent)
    gtk_window_set_transient_for(GTK_WINDOW(window_), parent);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *grid = gtk_grid_new();
  gtk_widget_set_name(grid, "statistics");
  gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
  gtk_grid_set_row_spacing(GTK_GRID(grid), 2);
  for (int i = 0; i < ZPF_P_FIELD_COUNT; ++i) {
    const int row = i < 5 ? i : i - 5, column = i < 5 ? 0 : 2;
    labels_[i] = plainLabel(("label" + std::to_string(i)).c_str());
    gtk_label_set_text(GTK_LABEL(labels_[i]), zpfTr(zpf_progress_label(i)).c_str());
    values_[i] = plainLabel(("value" + std::to_string(i)).c_str(), 1);
    // Numbers read left to right in every language, as Qt's.
    gtk_widget_set_direction(values_[i], GTK_TEXT_DIR_LTR);
    // The two value columns share the width equally, whatever their text, so
    // nothing moves as the values change (Qt's ignored size policy): each
    // asks for 140 pixels and no more, its text shortened if it must be.
    gtk_widget_set_hexpand(values_[i], TRUE);
    gtk_widget_set_size_request(values_[i], 140, -1);
    gtk_label_set_ellipsize(GTK_LABEL(values_[i]), PANGO_ELLIPSIZE_END);
    gtk_label_set_max_width_chars(GTK_LABEL(values_[i]), 1);
    gtk_grid_attach(GTK_GRID(grid), labels_[i], column, row, 1, 1);
    gtk_grid_attach(GTK_GRID(grid), values_[i], column + 1, row, 1, 1);
  }
  gtk_box_append(GTK_BOX(content), grid);
  // The status and the item's two lines, each shortened in its middle to the
  // window's width, as upstream's ReduceString.
  status_ = plainLabel("status");
  gtk_label_set_ellipsize(GTK_LABEL(status_), PANGO_ELLIPSIZE_MIDDLE);
  gtk_box_append(GTK_BOX(content), status_);
  path_ = plainLabel("path");
  gtk_widget_set_direction(path_, GTK_TEXT_DIR_LTR);
  gtk_label_set_ellipsize(GTK_LABEL(path_), PANGO_ELLIPSIZE_MIDDLE);
  gtk_label_set_text(GTK_LABEL(path_), " \n ");
  gtk_box_append(GTK_BOX(content), path_);
  bar_ = gtk_progress_bar_new();
  gtk_widget_set_name(bar_, "progress");
  gtk_box_append(GTK_BOX(content), bar_);
  // The message rows, each a line of a message, as upstream's list: Ctrl+C
  // or Ctrl+Insert copies the selected rows, every row when none is
  // selected, each with a line break and without its number.
  lines_ = gtk_string_list_new(nullptr);
  rows_ = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(g_object_ref(lines_))));
  messages_ = messageList(rows_, [this](guint row) { return messageNumber(row); }, false);
  GtkEventController *keys = listKeys(messages_);
  listKey(keys, GDK_KEY_c, GDK_CONTROL_MASK, copyPressed, this);
  listKey(keys, GDK_KEY_Insert, GDK_CONTROL_MASK, copyPressed, this);
  GtkWidget *list = scrolledList(messages_);
  gtk_widget_set_visible(list, FALSE);
  gtk_box_append(GTK_BOX(content), list);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_name(row, "actions");
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  gtk_widget_set_valign(row, GTK_ALIGN_END);
  gtk_widget_set_vexpand(row, TRUE);
  // Their words, states and the default are the core's (refresh).
  const char *const names[] = {"background", "pause", "cancel"};
  const GCallback pressed[] = {G_CALLBACK(backgroundClicked), G_CALLBACK(pauseClicked),
                               G_CALLBACK(cancelClicked)};
  for (int b = 0; b < ZPF_P_BUTTON_COUNT; ++b) {
    buttons_[b] = gtk_button_new();
    gtk_widget_set_name(buttons_[b], names[b]);
    gtk_button_set_use_underline(GTK_BUTTON(buttons_[b]), TRUE);
    g_signal_connect(buttons_[b], "clicked", pressed[b], this);
    gtk_box_append(GTK_BOX(row), buttons_[b]);
  }
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(window_), content);
  zpfEscapeCloses(GTK_WINDOW(window_));
  refresh();
  if (zpfGtkSeams().progress)
    zpfGtkSeams().progress(this);
}

ZpfGtkProgress::ZpfGtkProgress(int64_t operation, GtkWindow *parent, const char *method)
    : ZpfGtkProgress(
          zpfCoreText(zpf_operation_title_text, operation, method, static_cast<int64_t *>(nullptr)), parent) {
  int64_t rows = ZPF_OPERATION_ROWS_COMPRESSION;
  zpf_operation_title_text(operation, method, &rows, nullptr, nullptr, nullptr, 0);
  if (!(rows & ZPF_OPERATION_ROWS_COMPRESSION))
    showCompressionInfo(false);
}

std::function<void(const std::string &)> ZpfGtkProgress::mainTitle;

ZpfGtkProgress::~ZpfGtkProgress() {
  if (mainTitle)
    mainTitle({});
  zpf_taskbar_release(taskbar_);
  zpfPublishProgress();
  gtk_window_destroy(GTK_WINDOW(window_));
  g_object_unref(window_);
  g_object_unref(rows_);
  g_object_unref(lines_);
  zpf_schedule_close(scheduling_);
  zpf_progress_close(state_);
}

std::string ZpfGtkProgress::messageNumber(guint row) const {
  // The window numbers each message once, on its first row, as upstream's.
  const int64_t number = zpf_progress_message_number(state_, row);
  return number > 0 ? std::to_string(number) : std::string();
}

int ZpfGtkProgress::update(const zpf_progress_update &u, const std::string &status, const std::string &path) {
  const int r = taken(zpf_progress_update_set(state_, &u, status.c_str(), path.c_str()));
  refresh();
  return r;
}

void ZpfGtkProgress::fail(int64_t result) {
  if (failure_ == ZPFM_OK)
    failure_ = result;
}

int ZpfGtkProgress::taken(int r) {
  if (r == -2)
    fail(ZPFM_ERR_NO_MEM);
  return r;
}

int ZpfGtkProgress::displayEvents(const zpf_progress_update &u) {
  std::string status, item, title;
  bool sized;
  ZpfArchiveProgress sizes;
  {
    std::lock_guard<std::mutex> lock(shown_.mutex);
    status = shown_.status;
    item = shown_.item;
    title = shown_.title;
    sized = shown_.sized;
    sizes = shown_.sizes;
  }
  // The counters are the operation's progress; the sizes only the unpacked
  // and packed sizes (an operation's stages report them separately).
  int r = zpf_progress_update_set(state_, &u, status.c_str(), item.c_str());
  if (!r)
    r = zpf_progress_title_name_set(state_, title.c_str());
  if (!r && sized)
    r = zpf_progress_compression_set(state_, sizes.input, sizes.output);
  taken(r);
  refresh();
  return r;
}

void ZpfGtkProgress::showCompressionInfo(bool on) {
  zpf_progress_compression_info_set(state_, on ? 1 : 0);
  refresh();
}

int ZpfGtkProgress::addMessage(const std::string &text) {
  const int r = taken(zpf_progress_message_add(state_, text.c_str()));
  // A row the model cannot take is said in a box, once, and the window then
  // stays open rather than close as though nothing were listed. The box is
  // small: its own failure ends 7zpfm (zpfBarrier).
  if (r == -2 && !rowLost_) {
    rowLost_ = true;
    zpfBarrier([&] { zpfBox(window(), operation_, zpfEngineError(ZPFM_ERR_NO_MEM)); });
  }
  refresh();
  return r;
}

void ZpfGtkProgress::finish() {
  zpf_progress_finish(state_);
  refresh();
}

void ZpfGtkProgress::cancelNow() {
  if (!zpf_progress_cancel_begin(state_))
    zpf_progress_cancel_resolve(state_, 1);
}

void ZpfGtkProgress::refresh() {
  // A window without a model (an invalid open) shows nothing of it.
  if (!state_)
    return;
  zpf_progress_info i{};
  zpf_progress_get(state_, &i);
  zpf_schedule_info schedule{};
  zpf_schedule_get(scheduling_, &schedule);
  const int scheduled = int(schedule.state);
  // The buttons as upstream's window shows them (zpf_progress_buttons):
  // Background is the default while the operation runs, Close at the end.
  zpf_progress_button shown[ZPF_P_BUTTON_COUNT];
  if (!zpf_progress_buttons(state_, &schedule, shown))
    for (int b = 0; b < ZPF_P_BUTTON_COUNT; ++b) {
      setButtonText(buttons_[b], ZpfGtkMenuBar::mnemonic(zpfTr(shown[b].text)));
      gtk_widget_set_sensitive(buttons_[b], shown[b].enabled != 0);
      gtk_widget_set_visible(buttons_[b], shown[b].shown != 0);
      if (shown[b].preferred && gtk_window_get_default_widget(GTK_WINDOW(window_)) != buttons_[b])
        gtk_window_set_default_widget(GTK_WINDOW(window_), buttons_[b]);
    }
  const std::string tip =
      scheduled < 0 ? zpfCoreText(zpf_schedule_failure_text)
      : scheduled == 0
          ? zpfTr("Background scheduling unavailable: no registered normal-policy worker.")
          : zpfTr(
                "Linux CPU scheduling: Background uses batch policy for this operation and its codec workers; Foreground restores normal policy. I/O priority is unchanged.");
  gtk_widget_set_tooltip_text(buttons_[ZPF_P_BUTTON_BACKGROUND], tip.c_str());
  // Upstream's taskbar state; a finished or cancelled operation lets the one
  // before show again, while its window stays open with its messages.
  if (taskbar_ && (i.finished || i.cancelled)) {
    zpf_taskbar_release(taskbar_);
    taskbar_ = 0;
  } else if (taskbar_ &&
             zpf_taskbar_set(taskbar_, i.percent, i.paused, i.messages > 0 ? 1 : 0) == ZPFM_ERR_NO_MEM) {
    zpf::out_of_memory_exit();
  }
  const bool sent = zpfPublishProgress();
  gtk_widget_set_tooltip_text(
      bar_,
      (sent ? zpfTr("Plasma taskbar progress published (requires the registered 7zpfm launcher).")
            : zpfTr("Taskbar progress unavailable: no session bus. In-window progress remains available."))
          .c_str());
  // Upstream's title: "Paused", the percentage, "Background", the operation.
  const std::string title = zpfCoreText(zpf_progress_title_text, static_cast<const zpf_progress *>(state_),
                                        operation_.c_str(), int64_t(scheduled == 2));
  zpfSetWindowTitle(GTK_WINDOW(window_), title);
  if (mainTitle)
    mainTitle(zpfCoreText(zpf_progress_main_title_text, static_cast<const zpf_progress *>(state_),
                          operation_.c_str(), int64_t(scheduled == 2)));
  for (int n = 0; n < ZPF_P_FIELD_COUNT; ++n) {
    std::string text = zpf_progress_value(state_, n);
    if (n == ZPF_P_FILES)
      text += zpf_progress_value(state_, ZPF_P_FILES_TOTAL);
    gtk_label_set_text(GTK_LABEL(values_[n]), text.c_str());
    // Which rows show, as upstream's window shows them: labels with blank
    // values while unknown (zpf_progress_field_shown).
    const bool on = zpf_progress_field_shown(state_, n) == 1;
    gtk_widget_set_visible(labels_[n], on);
    gtk_widget_set_visible(values_[n], on);
  }
  const char *status = zpf_progress_status(state_), *path = zpf_progress_path(state_);
  if (std::strcmp(gtk_label_get_text(GTK_LABEL(status_)), status))
    gtk_label_set_text(GTK_LABEL(status_), status);
  // Two lines always, the item's folder and its name.
  const char *lines = *path ? path : " \n ";
  if (std::strcmp(gtk_label_get_text(GTK_LABEL(path_)), lines)) {
    gtk_label_set_text(GTK_LABEL(path_), lines);
    // The item's whole path, plain text however it reads.
    gtk_widget_set_tooltip_text(path_, *path ? path : nullptr);
  }
  if (i.percent < 0)
    gtk_progress_bar_pulse(GTK_PROGRESS_BAR(bar_));
  else
    gtk_progress_bar_set_fraction(GTK_PROGRESS_BAR(bar_), double(i.percent) / 100);
  for (guint row = g_list_model_get_n_items(G_LIST_MODEL(lines_)); int64_t(row) < i.messages; ++row)
    gtk_string_list_append(lines_, zpf_progress_message(state_, row));
  gtk_widget_set_visible(gtk_widget_get_parent(messages_), i.messages > 0);
  // Closes with nothing listed, or after a confirmed cancel (core rule);
  // not when a row was lost (addMessage).
  if (zpf_progress_closes(state_) == 1 && !closed_ && (!rowLost_ || i.cancelled))
    closeWith(i.cancelled != 0);
}

void ZpfGtkProgress::closeWith(bool cancelled) {
  closed_ = true;
  cancelled_ = cancelled;
  gtk_widget_set_visible(window_, FALSE);
  if (modal_)
    modal_->finishWith(cancelled ? 1 : 0);
}

void ZpfGtkProgress::reject() {
  zpf_progress_button shown[ZPF_P_BUTTON_COUNT];
  if (zpf_progress_buttons(state_, nullptr, shown) || !shown[ZPF_P_BUTTON_CANCEL].enabled)
    return;
  const char *question = shown[ZPF_P_BUTTON_CANCEL].question;
  if (!question) {
    zpf_progress_info i{};
    zpf_progress_get(state_, &i);
    closeWith(i.cancelled != 0);
    return;
  }
  if (zpf_progress_cancel_begin(state_))
    return;
  refresh();
  // Titled as the window's operation, which GtkAlertDialog cannot show.
  const int said =
      zpfAsk(window(), operation_, zpfTr(question), {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 0, 2);
  zpf_progress_cancel_resolve(state_, said == 0 ? 1 : 0);
  refresh();
}

bool ZpfGtkProgress::run() {
  if (!closed_) {
    // Escape and the close button ask as Cancel does.
    ZpfGtkModal modal(1);
    modal.instead = [this] {
      reject();
    };
    modal_ = &modal;
    modal.run(window(), parent_);
    modal_ = nullptr;
  }
  return cancelled_;
}

void ZpfGtkProgress::copyMessages() {
  std::vector<int64_t> rows;
  for (const guint row : selectedRows(rows_))
    rows.push_back(row);
  const int64_t count = int64_t(rows.size());
  int64_t result = ZPFM_OK;
  const std::string text = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_progress_messages_text(state_, rows.data(), count, out, capacity);
      },
      &result);
  // Text that cannot be made (out of memory) is said, not left uncopied in silence.
  if (result != ZPFM_OK) {
    zpfBox(window(), operation_, zpfEngineError(result));
    return;
  }
  gdk_clipboard_set_text(gtk_widget_get_clipboard(window_), text.c_str());
}

int64_t zpfRunWorker(ZpfGtkProgress &window, ZpfWorkerFlags &flags, const std::function<int64_t()> &operation,
                     const std::function<void(int64_t)> &update, const std::function<void(int64_t)> &done) {
  // A window whose progress model was refused as an invalid call runs
  // nothing and says so (out of memory there has ended 7zpfm).
  if (!window.model()) {
    flags.result = ZPFM_ERR_INTERNAL;
    flags.told = true;
    zpfBox(window.parent(), window.title(), zpfEngineError(flags.result));
    return flags.result;
  }
  flags.clock = zpf_progress_clock_of(window.model());
  std::thread worker;
  const auto started = zpfStartThread(worker, [&] {
    ZpfOperationScheduleScope scheduling(window.schedule());
    ZpfMemoryRequestScope memory(&window, flags);
    // The sizes upstream's window shows for every operation (SetRatioInfo).
    zpf_archive_progress_install(ZpfProgressEvents::observe, &window.events());
    try {
      flags.result = operation();
    } catch (...) {
      flags.result = zpfExceptionResult();
    }
    zpf_archive_progress_install(nullptr, nullptr);
    if (flags.failure != ZPFM_OK)
      flags.result = flags.failure;
    flags.done = true;
    g_main_context_wakeup(nullptr);
  });
  // Nothing ran: the window lists why, as it lists a failure.
  if (started != ZPFM_OK) {
    flags.result = started;
    flags.told = true;
    window.addMessage(zpfEngineError(started));
    window.finish();
    // A row the window could not take is the operation's out of memory.
    if (window.failure() != ZPFM_OK)
      flags.result = window.failure();
    window.run();
    return flags.result;
  }
  struct Poll {
    ZpfGtkProgress *window;
    ZpfWorkerFlags *flags;
    std::thread *worker;
    const std::function<void(int64_t)> *update, *done;
    guint source;
  } poll{&window, &flags, &worker, &update, &done, 0};
  poll.source = g_timeout_add(
      20,
      +[](gpointer data) -> gboolean {
        return zpfBarrier([&]() -> gboolean {
          auto &p = *static_cast<Poll *>(data);
          // Out of memory in the window's work for its operation (its
          // copies, rows and updates: archive names) ends the operation, not
          // 7zpfm, as a callback's does (zpfCallbackFailed): latched in the
          // window, it stops the worker, whose callbacks then answer stop,
          // and is the operation's result.
          const auto forOperation = [&p](const auto &work) {
            try {
              work();
            } catch (const std::bad_alloc &) {
              p.window->fail(ZPFM_ERR_NO_MEM);
            }
            int64_t none = ZPFM_OK;
            if (p.window->failure() != ZPFM_OK)
              p.flags->failure.compare_exchange_strong(none, p.window->failure());
          };
          const auto settle = [&p] {
            if (p.flags->failure != ZPFM_OK)
              p.flags->result = p.flags->failure;
          };
          zpf_progress_info info{};
          zpf_progress_get(p.window->model(), &info);
          p.flags->cancelled = info.cancelled != 0;
          forOperation([&] { (*p.update)(zpf_progress_clock_elapsed(p.flags->clock)); });
          if (!p.flags->done)
            return G_SOURCE_CONTINUE;
          p.worker->join();
          // A failure latched after the worker returned, before done words
          // the result.
          settle();
          if (*p.done)
            forOperation([&] { (*p.done)(zpf_progress_clock_elapsed(p.flags->clock)); });
          p.source = 0;
          forOperation([&] { p.window->finish(); });
          settle();
          return G_SOURCE_REMOVE;
        });
      },
      &poll);
  window.run();
  if (poll.source)
    g_source_remove(poll.source);
  if (worker.joinable()) {
    // Closed early: the operation is cancelled, which also ends a wait.
    flags.cancelled = true;
    window.cancelNow();
    worker.join();
  }
  return flags.result;
}

zpf_progress_update ZpfWorkerState::snapshot(int64_t elapsed) {
  std::lock_guard<std::mutex> lock(mutex);
  return {total, completed, -1, files, filesTotal, elapsed};
}

void ZpfWorkerState::drain(ZpfGtkProgress &window) {
  std::vector<std::string> pending;
  {
    std::lock_guard<std::mutex> lock(mutex);
    pending.swap(diagnostics);
  }
  for (const auto &message : pending)
    window.addMessage(message);
}

void ZpfWorkerState::report(ZpfGtkProgress &window) {
  drain(window);
  const auto line = zpfOperationResult(firstListed, result);
  if (!line.empty())
    window.addMessage(line);
}

int64_t ZpfWorkerState::progress(void *p, int64_t filesTotal, int64_t total, int64_t files,
                                 int64_t completed) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  {
    std::lock_guard<std::mutex> lock(s.mutex);
    s.total = total;
    s.completed = completed;
    s.files = files;
    s.filesTotal = filesTotal;
  }
  return s.check();
}

int64_t ZpfWorkerState::password(void *p, const char **out) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  // A callback that failed (memory) has stopped the operation: nothing is asked.
  if (s.failure != ZPFM_OK)
    return s.failure;
  const auto r = zpfAskPassword(s.gui ? s.gui->window() : nullptr, s.clock, s.answer);
  if (r == ZPFM_OK)
    *out = s.answer.c_str();
  return r;
}

// Lists each input left out, and a failure that names its input, as
// upstream's window does, in the core's words; paths are shown literally.
int64_t ZpfWorkerState::operationEvent(void *p, int64_t kind, const char *path, int64_t result) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  try {
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      const std::string message = zpfOperationEvent(&s.firstListed, kind, path, result);
      if (!message.empty())
        s.diagnostics.push_back(message);
    }
    if (s.events)
      s.events->take(kind, path, result);
  } catch (...) {
    return zpfCallbackFailed(s);
  }
  return s.stopping() ? 1 : 0;
}

namespace {
// The Checksum information list's state: its rows, its window.
struct Results {
  GtkStringList *reports;
  GtkSelectionModel *rows;
  GtkWidget *window;
};
void nameBind(GtkSignalListItemFactory *, GObject *object, gpointer part) {
  zpfBarrier([&] {
    auto *listItem = GTK_LIST_ITEM(object);
    const std::string report =
        gtk_string_object_get_string(GTK_STRING_OBJECT(gtk_list_item_get_item(listItem)));
    const std::string text = zpfRowsText(GPOINTER_TO_INT(part), {report});
    gtk_label_set_text(GTK_LABEL(gtk_list_item_get_child(listItem)), text.c_str());
  });
}
GtkListItemFactory *resultFactory(int64_t part) {
  GtkListItemFactory *made = gtk_signal_list_item_factory_new();
  g_signal_connect(made, "setup", G_CALLBACK(cellSetup), nullptr);
  g_signal_connect(made, "bind", G_CALLBACK(nameBind), GINT_TO_POINTER(int(part)));
  return made;
}
gboolean resultsCopied(GtkWidget *, GVariant *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &r = *static_cast<Results *>(data);
    std::vector<std::string> rows;
    for (const guint row : selectedRows(r.rows)) {
      const std::string report = gtk_string_list_get_string(r.reports, row);
      rows.push_back(zpfRowsText(ZPF_ROWS_NAME, {report}));
      rows.push_back(zpfRowsText(ZPF_ROWS_VALUE, {report}));
    }
    // Text that cannot be made (out of memory) is said, not left uncopied in silence.
    int64_t result = ZPFM_OK;
    const std::string text = zpfRowsText(ZPF_ROWS_COPY, rows, &result);
    if (result != ZPFM_OK)
      zpfBox(GTK_WINDOW(r.window), zpfTr("Checksum information"), zpfEngineError(result));
    else
      gdk_clipboard_set_text(gtk_widget_get_clipboard(r.window), text.c_str());
    return TRUE;
  });
}
gboolean resultsRemoved(GtkWidget *, GVariant *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto &r = *static_cast<Results *>(data);
    const auto rows = selectedRows(r.rows);
    for (auto row = rows.rbegin(); row != rows.rend(); ++row)
      gtk_string_list_remove(r.reports, *row);
    return TRUE;
  });
}
} // namespace

std::string zpfRowsText(int64_t part, const std::vector<std::string> &rows, int64_t *result) {
  std::vector<const char *> text;
  for (const auto &row : rows)
    text.push_back(row.c_str());
  const int64_t count = part == ZPF_ROWS_COPY ? int64_t(text.size() / 2) : int64_t(text.size());
  std::string scratch;
  return zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_rows_copy_text(part, text.data(), count, zpfTextLookup, &scratch, out, capacity);
      },
      result);
}

void zpfShowResults(GtkWindow *parent, bool hash, const std::string &title,
                    const std::vector<std::string> &reports) {
  if (reports.empty())
    return;
  if (!hash) {
    std::string text;
    for (const auto &line : reports)
      text += (text.empty() ? "" : "\n") + line;
    zpfAsk(parent, title, text, {zpfTr("OK")}, 0, 0, {}, nullptr, "testResults");
    return;
  }
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "checksumInformation");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("Checksum information"));
  gtk_window_set_default_size(GTK_WINDOW(window), 680, 420);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  Results r{gtk_string_list_new(nullptr), nullptr, window};
  for (const auto &report : reports)
    gtk_string_list_append(r.reports, report.c_str());
  r.rows = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(r.reports)));
  GtkWidget *list = gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(r.rows)));
  gtk_widget_set_name(list, "results");
  // Each report's name and value, as the core splits it.
  for (const int64_t part : {int64_t(ZPF_ROWS_NAME), int64_t(ZPF_ROWS_VALUE)}) {
    GtkColumnViewColumn *column = gtk_column_view_column_new("", resultFactory(part));
    gtk_column_view_column_set_expand(column, part == ZPF_ROWS_VALUE);
    gtk_column_view_append_column(GTK_COLUMN_VIEW(list), column);
    g_object_unref(column);
  }
  for (GtkWidget *child = gtk_widget_get_first_child(list); child; child = gtk_widget_get_next_sibling(child))
    if (!std::strcmp(gtk_widget_get_css_name(child), "header"))
      gtk_widget_set_visible(child, FALSE);
  // As upstream's list (ListViewDialog.cpp): Ctrl+C or Ctrl+Insert copies
  // the selected rows, each "name: value" and a line break; Ctrl+A selects
  // every row (the list's own); Delete removes the selected rows.
  GtkEventController *keys = listKeys(list);
  listKey(keys, GDK_KEY_c, GDK_CONTROL_MASK, resultsCopied, &r);
  listKey(keys, GDK_KEY_Insert, GDK_CONTROL_MASK, resultsCopied, &r);
  listKey(keys, GDK_KEY_Delete, GdkModifierType(0), resultsRemoved, &r);
  gtk_box_append(GTK_BOX(content), scrolledList(list));
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(row, GTK_ALIGN_END);
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  GtkWidget *cancel = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Cancel")).c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_box_append(GTK_BOX(row), ok);
  gtk_box_append(GTK_BOX(row), cancel);
  gtk_box_append(GTK_BOX(content), row);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), ok);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(1);
  modal.answers(ok, 0);
  modal.answers(cancel, 1);
  modal.run(GTK_WINDOW(window), parent);
  gtk_window_destroy(GTK_WINDOW(window));
  g_object_unref(r.rows);
}

void zpfShowDragMessages(GtkWindow *parent, const std::vector<std::string> &rows) {
  if (rows.empty())
    return;
  GtkStringList *lines = gtk_string_list_new(nullptr);
  for (const auto &line : rows)
    gtk_string_list_append(lines, line.c_str());
  GtkSelectionModel *model = GTK_SELECTION_MODEL(gtk_multi_selection_new(G_LIST_MODEL(lines)));
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "dragMessages");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("7-Zip: Diagnostic messages"));
  gtk_window_set_default_size(GTK_WINDOW(window), 680, 285);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  // The messages window numbers its rows from 0.
  gtk_box_append(GTK_BOX(content),
                 scrolledList(messageList(model, [](guint row) { return std::to_string(row); }, true)));
  GtkWidget *closeButton = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Close")).c_str());
  gtk_widget_set_name(closeButton, "close");
  gtk_widget_set_halign(closeButton, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(content), closeButton);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), closeButton);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(closeButton, 0);
  modal.run(GTK_WINDOW(window), parent);
  gtk_window_destroy(GTK_WINDOW(window));
  g_object_unref(model);
}

namespace {
void limitStepped(GtkButton *pressed, gpointer data) {
  zpfBarrier([&] {
    auto &limit = *static_cast<ZpfGtkLimit *>(data);
    limit.stepBy(GTK_WIDGET(pressed) == limit.higher ? 1 : -1);
  });
}
} // namespace

ZpfGtkLimit::ZpfGtkLimit(const std::string &name, int64_t least, int64_t most)
    : field(gtk_entry_new()), lower(gtk_button_new_with_label("-")), higher(gtk_button_new_with_label("+")),
      least(least), most(most) {
  gtk_widget_set_name(field, name.c_str());
  gtk_widget_set_name(lower, (name + "Down").c_str());
  gtk_widget_set_name(higher, (name + "Up").c_str());
  gtk_entry_set_input_purpose(GTK_ENTRY(field), GTK_INPUT_PURPOSE_DIGITS);
  // Upstream's limit edit (ES_NUMBER) takes digits alone.
  g_signal_connect(gtk_editable_get_delegate(GTK_EDITABLE(field)), "insert-text",
                   G_CALLBACK(+[](GtkEditable *typed, const char *text, int length, int *, gpointer) {
                     zpfBarrier([&] {
                       for (int i = 0; length < 0 ? text[i] != '\0' : i < length; ++i)
                         if (!g_ascii_isdigit(text[i])) {
                           g_signal_stop_emission_by_name(typed, "insert-text");
                           return;
                         }
                     });
                   }),
                   nullptr);
  gtk_editable_set_width_chars(GTK_EDITABLE(field), 8);
  g_signal_connect(lower, "clicked", G_CALLBACK(limitStepped), this);
  g_signal_connect(higher, "clicked", G_CALLBACK(limitStepped), this);
  g_signal_connect(field, "changed", G_CALLBACK(+[](GtkEditable *, gpointer data) {
                     zpfBarrier([&] { static_cast<ZpfGtkLimit *>(data)->shown(); });
                   }),
                   this);
}

int64_t ZpfGtkLimit::value() const {
  return std::strtoll(gtk_editable_get_text(GTK_EDITABLE(field)), nullptr, 10);
}

void ZpfGtkLimit::enable(bool on) const {
  gtk_widget_set_sensitive(field, on);
  shown();
}

void ZpfGtkLimit::shown() const {
  const bool on = gtk_widget_get_sensitive(field);
  gtk_widget_set_sensitive(higher, on && value() < most);
  gtk_widget_set_sensitive(lower, on && value() > least);
}

void ZpfGtkLimit::stepBy(int64_t by) const {
  const std::string text = std::to_string(std::clamp(value() + by, least, std::max(most, least)));
  gtk_editable_set_text(GTK_EDITABLE(field), text.c_str());
}

bool zpfAskMemory(GtkWindow *parent, const ZpfMemoryRequest &request, const ZpfMemoryDialog &shape,
                  ZpfMemoryAnswer &answer, ZpfMemoryAnswer &kept) {
  // The core words the request and gives its controls (zpf_memory_request_answer).
  // Its words first: they hold the archive's and item's names, and out of
  // memory making them leaves no window, and no content box, behind.
  const std::string text = zpfCoreText(zpf_memory_request_text, &request);
  const std::string unit = zpfCoreText(zpf_memory_request_unit_text, &request);
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "memoryRequest");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("Memory usage request"));
  gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *message = gtk_label_new(text.c_str());
  gtk_widget_set_name(message, "message");
  gtk_label_set_xalign(GTK_LABEL(message), 0);
  gtk_box_append(GTK_BOX(content), message);
  GtkWidget *save = gtk_check_button_new_with_mnemonic(
      ZpfGtkMenuBar::mnemonic(zpfTr("Change allowed limit for next operations")).c_str());
  gtk_widget_set_name(save, "save");
  gtk_box_append(GTK_BOX(content), save);
  GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  // The core refuses a limit it does not take (zpf_memory_request_answer).
  ZpfGtkLimit limit("limit", std::max<int64_t>(shape.least, 0), shape.most);
  gtk_editable_set_text(GTK_EDITABLE(limit.field),
                        std::to_string(std::min(shape.initial, shape.typed)).c_str());
  limit.enable(false);
  g_signal_connect(save, "toggled", G_CALLBACK(+[](GtkCheckButton *box, gpointer data) {
                     zpfBarrier(
                         [&] { static_cast<ZpfGtkLimit *>(data)->enable(gtk_check_button_get_active(box)); });
                   }),
                   &limit);
  gtk_box_append(GTK_BOX(row), limit.field);
  gtk_box_append(GTK_BOX(row), limit.lower);
  gtk_box_append(GTK_BOX(row), limit.higher);
  GtkWidget *unitLabel = gtk_label_new(unit.c_str());
  gtk_widget_set_name(unitLabel, "unit");
  gtk_box_append(GTK_BOX(row), unitLabel);
  gtk_box_append(GTK_BOX(content), row);
  GtkWidget *group = gtk_frame_new(zpfTr("Action").c_str());
  GtkWidget *actions = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 4);
  GtkWidget *allow =
      gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Allow archive unpacking")).c_str());
  GtkWidget *skip =
      gtk_check_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Skip archive unpacking")).c_str());
  GtkWidget *again = gtk_check_button_new_with_mnemonic(
      ZpfGtkMenuBar::mnemonic(zpfTr("&Repeat selected action for current operation")).c_str());
  gtk_widget_set_name(allow, "allow");
  gtk_widget_set_name(skip, "skip");
  gtk_widget_set_name(again, "remember");
  gtk_check_button_set_group(GTK_CHECK_BUTTON(skip), GTK_CHECK_BUTTON(allow));
  gtk_check_button_set_active(GTK_CHECK_BUTTON(shape.fits ? allow : skip), TRUE);
  gtk_widget_set_visible(again, shape.remember != 0);
  gtk_box_append(GTK_BOX(actions), allow);
  gtk_box_append(GTK_BOX(actions), skip);
  gtk_box_append(GTK_BOX(actions), again);
  gtk_frame_set_child(GTK_FRAME(group), actions);
  gtk_box_append(GTK_BOX(content), group);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  GtkWidget *continueButton =
      gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Continue")).c_str());
  gtk_widget_set_name(continueButton, "continue");
  GtkWidget *cancel = gtk_button_new_with_label(zpfTr("Cancel").c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_box_append(GTK_BOX(buttons), continueButton);
  gtk_box_append(GTK_BOX(buttons), cancel);
  gtk_box_append(GTK_BOX(content), buttons);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), continueButton);
  zpfEscapeCloses(GTK_WINDOW(window));
  // As upstream's Continue: a limit the core refuses is said and the
  // question stays.
  bool accepted = false;
  for (;;) {
    ZpfGtkModal modal(0);
    modal.answers(continueButton, 1);
    modal.answers(cancel, 0);
    const bool continued = modal.run(GTK_WINDOW(window), parent) == 1;
    // The buttons answer the next pass's modal.
    for (GtkWidget *button : {continueButton, cancel})
      g_signal_handlers_disconnect_matched(button, G_SIGNAL_MATCH_DATA, 0, 0, nullptr, nullptr, &modal);
    if (!continued)
      break;
    const std::string typed = gtk_editable_get_text(GTK_EDITABLE(limit.field));
    const ZpfMemoryChoice choice{sizeof choice, gtk_check_button_get_active(GTK_CHECK_BUTTON(skip)) ? 1 : 0,
                                 gtk_check_button_get_active(GTK_CHECK_BUTTON(save)) ? 1 : 0,
                                 gtk_check_button_get_active(GTK_CHECK_BUTTON(again)) ? 1 : 0, typed.c_str()};
    const int64_t r = zpf_memory_request_answer(&request, &choice, nullptr, &kept, &answer);
    if (r == ZPFM_OK) {
      accepted = true;
      break;
    }
    zpfBox(GTK_WINDOW(window), zpfTr("Memory usage request"), zpfEngineError(r));
  }
  gtk_window_destroy(GTK_WINDOW(window));
  return accepted;
}

int64_t ZpfMemoryRequestScope::ask(void *self, const ZpfMemoryRequest *request, ZpfMemoryAnswer *answer) {
  auto &scope = *static_cast<ZpfMemoryRequestScope *>(self);
  // An answer the operation repeats is given without asking.
  ZpfMemoryDialog shape{sizeof shape, 0, 0, 0, 0, 0, 0};
  const int64_t asked = zpf_memory_request_answer(request, nullptr, &shape, &scope.kept, answer);
  if (asked != ZPF_MEMORY_ASK)
    return asked == ZPFM_OK ? 0 : 1;
  // The question's text holds the operation's archive and item names: out of
  // memory asking it refuses, and ends the operation as out of memory, not
  // 7zpfm (the worker's callbacks then answer stop).
  bool accepted = false, failed = false;
  zpfOnMain([&] {
    try {
      accepted = zpfAskMemory(scope.progressWindow->window(), *request, shape, *answer, scope.kept);
    } catch (const std::bad_alloc &) {
      failed = true;
    }
  });
  if (failed) {
    int64_t none = ZPFM_OK;
    scope.workerFlags.failure.compare_exchange_strong(none, ZPFM_ERR_NO_MEM);
  }
  return accepted ? 0 : 1;
}
