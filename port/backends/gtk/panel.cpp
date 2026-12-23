#include "panel.h"

#include "localisation.h"
#include "message.h"
#include "operations.h"
#include "progress_window.h"
#include "seams.h"
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/archive/zpfm_password_retry.h"
#include "../../abi/launch/zpfm_external.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/places/zpfm_places.h"
#include "../../core/os/fatal_exit.hpp"

#include <glib-unix.h>

#include <algorithm>
#include <climits>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>

// The panel's list model: a GListModel of the display rows that is its
// GtkSelectionModel too. Its items are plain objects made on demand, as
// GTK's own list models make them; a cell reads its row's position.
#define ZPF_TYPE_GTK_ROWS (zpf_gtk_rows_get_type())
G_DECLARE_FINAL_TYPE(ZpfGtkRows, zpf_gtk_rows, ZPF, GTK_ROWS, GObject)
struct _ZpfGtkRows {
  GObject parent_instance;
  ZpfGtkPanel *panel;
  guint count;
};
namespace {
GType rowsItemType(GListModel *) {
  return zpfBarrier([] { return G_TYPE_OBJECT; });
}
guint rowsCount(GListModel *model) {
  return zpfBarrier([&] { return ZPF_GTK_ROWS(model)->count; });
}
gpointer rowsItem(GListModel *model, guint position) {
  return zpfBarrier([&]() -> gpointer {
    return position < ZPF_GTK_ROWS(model)->count ? g_object_new(G_TYPE_OBJECT, nullptr) : nullptr;
  });
}
// The core's selection (ZPFM_SEL_OS, as upstream's list shows it): ".."
// while selected (zpf_display_parent_state), each item while in the set.
gboolean rowsSelected(GtkSelectionModel *model, guint position) {
  return zpfBarrier([&]() -> gboolean {
    const ZpfGtkPanel *panel = ZPF_GTK_ROWS(model)->panel;
    if (!panel || !panel->folder() || position >= ZPF_GTK_ROWS(model)->count)
      return FALSE;
    if (panel->dots() && position == 0) {
      int64_t focused = 0, selected = 0;
      return zpf_display_parent_state(panel->folder(), &focused, &selected) == ZPFM_OK && selected;
    }
    const int64_t item = panel->itemAt(position);
    return item >= 0 && zpfm_folder_sel_contains(panel->folder(), ZPFM_SEL_OS, item) == ZPFM_TRUE;
  });
}
void rowsListInit(GListModelInterface *iface) {
  iface->get_item_type = rowsItemType;
  iface->get_n_items = rowsCount;
  iface->get_item = rowsItem;
}
// Only the reading functions: every changing one keeps GTK's default, which
// changes nothing and returns FALSE.
void rowsSelectionInit(GtkSelectionModelInterface *iface) {
  iface->is_selected = rowsSelected;
}
} // namespace
G_DEFINE_TYPE_WITH_CODE(ZpfGtkRows, zpf_gtk_rows, G_TYPE_OBJECT,
                        G_IMPLEMENT_INTERFACE(G_TYPE_LIST_MODEL, rowsListInit)
                            G_IMPLEMENT_INTERFACE(GTK_TYPE_SELECTION_MODEL, rowsSelectionInit))
static void zpf_gtk_rows_class_init(ZpfGtkRowsClass *) {
}
static void zpf_gtk_rows_init(ZpfGtkRows *) {
}

// A cell's widgets, from its factory's setup to its teardown: its list item
// (a GtkColumnViewCell in Details, a GtkListItem in the grid), the widget
// that carries the look, its label and icon (NULL: none), its column's
// metadata id (Name in the grid) and kind, and where its last press was, in
// the child's coordinates.
struct ZpfGtkPanel::Cell {
  ZpfGtkPanel *panel;
  GObject *item;
  bool grid;
  int64_t id, kind;
  GtkWidget *child, *label, *image;
  // Details' Name cell: Tree view's indicator, before the icon.
  GtkWidget *branch = nullptr;
  GtkGesture *click = nullptr;
  // The click's drag (the band's), its handlers the panel's.
  GtkGesture *drag = nullptr;
  // The Name cell's drag source (a grid's cell's), grouped with the click.
  GtkGesture *source = nullptr;
  double x = 0, y = 0;
  // The gestures are held until the cell goes, which may be after its widget
  // went: GTK may still hold the widget under the pointer, whose release
  // then reaches the gestures, so their handlers no longer read the cell.
  ~Cell() {
    if (click) {
      g_signal_handlers_disconnect_by_data(click, this);
      g_object_unref(click);
    }
    if (drag) {
      ZpfGtkPanel *owner = panel;
      g_signal_handlers_disconnect_by_data(drag, owner);
      g_object_unref(drag);
    }
    if (source) {
      ZpfGtkPanel *owner = panel;
      g_signal_handlers_disconnect_by_data(source, this);
      g_signal_handlers_disconnect_by_data(source, owner);
      g_object_unref(source);
    }
  }
  guint position() const {
    return grid ? gtk_list_item_get_position(GTK_LIST_ITEM(item))
                : gtk_column_view_cell_get_position(GTK_COLUMN_VIEW_CELL(item));
  }
};

namespace {
// What a factory makes: Details' cells of one column, or the grid's in one
// mode.
struct Factory {
  ZpfGtkPanel *panel;
  bool grid;
  int64_t mode, id, kind;
};
// The store's reads (zpfm_settings_get), or none.
// The free-space line, on the window's thread: 7-Zip's own units
// (zpf_display_space_text), as Qt's zpfSpaceText.
std::string spaceText(const ZpfSpace &space) {
  if (space.state == ZpfSpace::NoThread)
    return zpfEngineError(ZPFM_ERR_THREAD);
  if (space.state != ZpfSpace::Known)
    return zpfTr("Space unavailable");
  return zpfCoreText(zpf_display_space_text, uint64_t(space.available), uint64_t(space.total));
}
ZpfExtractSettingsGet settingsGet(const ZpfEngineLink *link) {
  return ZPF_HAS(link, settings_get) ? ZPF_CALL(link, settings_get) : nullptr;
}
int64_t modifiersOf(GdkModifierType state) {
  return ((state & GDK_SHIFT_MASK) ? ZPF_KEY_SHIFT : 0) | ((state & GDK_CONTROL_MASK) ? ZPF_KEY_CTRL : 0) |
         ((state & GDK_ALT_MASK) ? ZPF_KEY_ALT : 0);
}
// A shown column's metadata id (its GTK id, the id in decimal).
int64_t columnId(GtkColumnViewColumn *column) {
  const char *id = gtk_column_view_column_get_id(column);
  return id ? std::strtoll(id, nullptr, 10) : ZPF_META_NoProperty;
}
void setClass(GtkWidget *widget, const char *name, bool on) {
  if (on)
    gtk_widget_add_css_class(widget, name);
  else
    gtk_widget_remove_css_class(widget, name);
}
// The look's classes, as Qt's ZpfRowDelegate paints them: a mark upstream's
// pink with black text, a deleted item's text red, the focus a dotted frame
// while the list has the keyboard; the grid's cells without the theme's
// padding and the theme's margin around an icon's box, so that a cell is the
// size the panel gives the core. With Full row select off ("zpf-name-select"
// on Details), the system's selection is the Name cell's alone, in the
// theme's selection colours, as Qt's ZpfRowDelegate and upstream's list
// without LVS_EX_FULLROWSELECT show it, and the row itself shows nothing while
// the pointer is over it or presses it, what a theme's "activatable" rows do.
// A selected row is in the theme's selection colour while its list does not
// have the keyboard focus too, so that the Name cell's and the whole row's
// selection look alike. ponytail: GTK 4.24's default theme greys such a row
// in a colour no named colour gives, so that grey is not followed; to follow
// it, the row would draw the theme's selection with the other cells painted
// over in the view's colours and its rows not "activatable".
// The band's rectangle is the theme's selection colour, its inside see-through,
// as GTK's own rubber band. What a theme may leave out is set here for every
// theme, at GTK's default theme's sizes: Details' cells' side padding, the gap
// Qt's item margin gives, its top and bottom left to the theme; Show grid
// lines' row and column lines, 1 px in the text's colour at low alpha, each
// column's line on its side toward the first column, right to left too; the
// sorted column's arrow, up when ascending and down when descending, as Qt's on
// Breeze; a toolbar button ("zpf-tool") with no box until the pointer is over
// it, as Qt's auto-raise tool buttons, and none on a disabled one.
const char *const style =
    "gridview.zpf-panel-grid > child { padding: 0; margin: 0; }\n"
    "gridview.zpf-panel-grid > child box { margin: 0; border-spacing: 4px; }\n"
    "columnview > listview > row > cell { padding-left: 6px; padding-right: 6px; }\n"
    "columnview > listview.separators > row { border-bottom: 1px solid alpha(currentColor, 0.15); }\n"
    "columnview.column-separators > listview > row > cell:not(:first-child) { border-left: 1px solid alpha(currentColor, 0.15); }\n"
    "columnview.column-separators > listview > row > cell:not(:first-child):dir(rtl) { border-left: none; border-right: 1px solid alpha(currentColor, 0.15); }\n"
    "columnview > listview:not(:focus-within) > row:selected { background-color: @theme_selected_bg_color; }\n"
    "columnview sort-indicator.ascending, columnview sort-indicator.descending { min-width: 16px; min-height: 16px; -gtk-icon-size: 16px; }\n"
    "columnview sort-indicator.ascending { -gtk-icon-source: -gtk-icontheme(\"pan-up-symbolic\"); }\n"
    "columnview sort-indicator.descending { -gtk-icon-source: -gtk-icontheme(\"pan-down-symbolic\"); }\n"
    "button.zpf-tool { background: none; border: 1px solid transparent; box-shadow: none; }\n"
    "button.zpf-tool:hover { background: alpha(currentColor, 0.1); border-color: alpha(currentColor, 0.3); }\n"
    "button.zpf-tool:active { background: alpha(currentColor, 0.2); }\n"
    "button.zpf-tool:disabled { background: none; border-color: transparent; }\n"
    "columnview.zpf-name-select > listview > row:selected, columnview.zpf-name-select > listview > row:hover, columnview.zpf-name-select > listview > row:active { background: none; box-shadow: none; color: inherit; }\n"
    "columnview.zpf-name-select row:selected .zpf-name { background-color: @theme_selected_bg_color; color: @theme_selected_fg_color; }\n"
    ".zpf-marked { background-color: rgb(255, 192, 192); color: black; }\n"
    ".zpf-deleted { color: rgb(255, 0, 0); }\n"
    "scrolledwindow:focus-within .zpf-focused { outline: 1px dotted currentColor; outline-offset: -1px; }\n"
    "entry.zpf-name-edit { min-height: 0; min-width: 0; padding: 0 2px; border-radius: 0; }\n"
    ".zpf-band { border: 1px solid @theme_selected_bg_color; background-color: alpha(@theme_selected_bg_color, 0.2); }\n";
// A system error (an errno value) in the user's language: the core's words.
std::string systemError(int error) {
  return zpfCoreText(zpf_system_error_text, int64_t(error));
}
// GTK's words for what the Linux layer's watch says.
ZpfWatchWords watchWords() {
  return {[](const char *source) { return zpfTr(source); }, [](int error) { return systemError(error); }};
}
// A modal window shows (a box, a question, a listing's window): Auto Refresh
// waits, as Qt's waits for QApplication::activeModalWidget.
bool modalShown() {
  GListModel *windows = gtk_window_get_toplevels();
  bool shown = false;
  for (guint i = 0; !shown && i < g_list_model_get_n_items(windows); ++i) {
    auto *window = GTK_WINDOW(g_list_model_get_item(windows, i));
    shown = gtk_window_get_modal(window) && gtk_widget_get_visible(GTK_WIDGET(window));
    g_object_unref(window);
  }
  return shown;
}
// The window a listing shows once it has taken ZPF_WAIT_WINDOW_MS, with
// Cancel alone, as Qt's ListingWindow (a Flat View listing on disk) and
// runTree (Tree view's changes): 7zFM lists with no window
// (DIVERGENCES.md). Nothing the user does reaches the panels before it
// shows; then its events every 50 ms, as the core asks between entries. With
// the seam set it shows at once, for the probe to answer.
struct Waiting {
  GtkWidget *over;
  std::string title, shown;
  GtkWidget *window = nullptr;
  bool cancelled = false;
  gint64 started = g_get_monotonic_time(), ran = 0;
  ~Waiting() {
    if (window)
      gtk_window_destroy(GTK_WINDOW(window));
  }
  void show() {
    window = gtk_window_new();
    gtk_widget_set_name(window, "listingProgress");
    zpfSetWindowTitle(GTK_WINDOW(window), title);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    if (GtkRoot *root = gtk_widget_get_root(over); root && GTK_IS_WINDOW(root))
      gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(root));
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 8);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_top(box, 12);
    gtk_widget_set_margin_bottom(box, 12);
    // The folder's name is untrusted: plain text, shortened in its middle.
    GtkWidget *label = gtk_label_new(shown.c_str());
    gtk_label_set_ellipsize(GTK_LABEL(label), PANGO_ELLIPSIZE_MIDDLE);
    gtk_label_set_max_width_chars(GTK_LABEL(label), 50);
    gtk_box_append(GTK_BOX(box), label);
    const std::string caption = zpfTr("Cancel");
    GtkWidget *stop = gtk_button_new_with_label(caption.c_str());
    gtk_widget_set_name(stop, "cancel");
    gtk_widget_set_halign(stop, GTK_ALIGN_END);
    g_signal_connect(stop, "clicked", G_CALLBACK(cancelClicked), this);
    gtk_box_append(GTK_BOX(box), stop);
    gtk_window_set_child(GTK_WINDOW(window), box);
    // Its close button is Cancel, the window going with the listing.
    g_signal_connect(window, "close-request", G_CALLBACK(closing), this);
    gtk_window_present(GTK_WINDOW(window));
  }
  static void cancelClicked(GtkButton *, gpointer at) {
    zpfBarrier([&] { static_cast<Waiting *>(at)->cancelled = true; });
  }
  static gboolean closing(GtkWindow *, gpointer at) {
    return zpfBarrier([&]() -> gboolean {
      static_cast<Waiting *>(at)->cancelled = true;
      return TRUE;
    });
  }
  // The core's question between entries: 1 to stop.
  static int64_t stopAsked(void *opaque) {
    auto &at = *static_cast<Waiting *>(opaque);
    if (!at.window) {
      const auto seam = zpfGtkSeams().waiting;
      if (!seam && g_get_monotonic_time() - at.started < ZPF_WAIT_WINDOW_MS * 1000)
        return 0;
      at.show();
      if (seam)
        seam(GTK_WINDOW(at.window));
    }
    if (g_get_monotonic_time() - at.ran >= 50000) {
      for (int i = 0; i < 100 && g_main_context_iteration(nullptr, FALSE); ++i) {
      }
      at.ran = g_get_monotonic_time();
    }
    return at.cancelled ? 1 : 0;
  }
  static int64_t asked(void *opaque, int64_t, int64_t, int64_t, int64_t) { return stopAsked(opaque); }
};
// The "Opening archive" window, as upstream's in wait mode
// (ProgressDialog2.cpp) and Qt's OpeningWindow: shown once the open has
// taken ZPF_WAIT_WINDOW_MS, at once with the waiting seam set; its Cancel,
// Escape and close button ask "Are you sure you want to cancel?" first. The
// question is the core's window model's (zpf_progress_cancel_begin and
// _resolve): one at a time, the open waiting at its next check while it is
// asked (zpf_progress_clock_wait), and a Yes a cancel even when the open
// ended meanwhile.
struct Opening {
  zpf_progress *model;
  GtkWidget *over;
  GtkWidget *window = nullptr, *bar = nullptr;
  ~Opening() {
    if (window)
      gtk_window_destroy(GTK_WINDOW(window));
  }
  // Shown while the open's worker runs: an exception unwinding past the
  // worker's joinable thread would end in std::terminate with nothing
  // handled, so one here (texts that cannot be made) ends here, at the
  // terminate seam's fatal exit (core/os/fatal_exit.hpp).
  void show() noexcept {
    window = gtk_window_new();
    gtk_widget_set_name(window, "openingProgress");
    const std::string title = zpfTr("Opening archive");
    zpfSetWindowTitle(GTK_WINDOW(window), title);
    gtk_window_set_modal(GTK_WINDOW(window), TRUE);
    gtk_window_set_resizable(GTK_WINDOW(window), FALSE);
    if (GtkRoot *root = gtk_widget_get_root(over); root && GTK_IS_WINDOW(root))
      gtk_window_set_transient_for(GTK_WINDOW(window), GTK_WINDOW(root));
    GtkWidget *box = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 8);
    gtk_box_append(GTK_BOX(box), gtk_label_new(title.c_str()));
    bar = gtk_progress_bar_new();
    gtk_box_append(GTK_BOX(box), bar);
    const std::string caption = zpfTr("Cancel");
    GtkWidget *stop = gtk_button_new_with_label(caption.c_str());
    gtk_widget_set_name(stop, "cancel");
    gtk_widget_set_halign(stop, GTK_ALIGN_END);
    g_signal_connect(stop, "clicked", G_CALLBACK(cancelClicked), this);
    gtk_box_append(GTK_BOX(box), stop);
    gtk_window_set_child(GTK_WINDOW(window), box);
    zpfEscapeCloses(GTK_WINDOW(window));
    g_signal_connect(window, "close-request", G_CALLBACK(closing), this);
    gtk_window_present(GTK_WINDOW(window));
  }
  void reject() {
    if (zpf_progress_cancel_begin(model) != 0)
      return;
    const int said =
        zpfAsk(GTK_WINDOW(window), zpfTr("Opening archive"), zpfTr("Are you sure you want to cancel?"),
               {zpfTr("&Yes"), zpfTr("&No"), zpfTr("&Cancel")}, 0, 2);
    zpf_progress_cancel_resolve(model, said == 0 ? 1 : 0);
  }
  static void cancelClicked(GtkButton *, gpointer at) {
    zpfBarrier([&] { static_cast<Opening *>(at)->reject(); });
  }
  static gboolean closing(GtkWindow *, gpointer at) {
    return zpfBarrier([&]() -> gboolean {
      static_cast<Opening *>(at)->reject();
      return TRUE;
    });
  }
};

// One archive open on a worker thread with a context of its own, as Qt's
// openArchive: the window's thread keeps using the panel's context and the
// folder it shows while the worker waits for a password. The new context is
// in *context, also on failure, for its message. Its password is asked for
// once (zpf_password_run); the route's open asks its own nested archives'
// (zpf_route_open). Until the window shows the window's thread runs only
// the open's questions; then its events.
int64_t
openArchive(const ZpfEngineLink *link, GtkWidget *over,
            const std::function<int64_t(ZpfmCtx *, const ZpfmReadCallbacks *, ZpfmFolder **)> &operation,
            ZpfmFolder **out, std::shared_ptr<ZpfmCtx> *context) {
  ZpfmCtx *ctx = nullptr;
  if (const auto opened = ZPF_CALL(link, open)(nullptr, &ctx); opened != ZPFM_OK || !ctx) {
    if (ctx)
      ZPF_CALL(link, close)(ctx);
    return opened != ZPFM_OK ? opened : ZPFM_ERR_INTERNAL;
  }
  const auto closeContext = ZPF_CALL(link, close);
  *context = std::shared_ptr<ZpfmCtx>(ctx, [closeContext](ZpfmCtx *owned) { closeContext(owned); });
  zpf_progress *progress = nullptr;
  if (zpf_progress_open(ZPF_PROGRESS_ABI_VERSION, &progress) != 0 || !progress)
    return ZPFM_ERR_NO_MEM;
  const std::unique_ptr<zpf_progress, void (*)(zpf_progress *)> owned(progress, zpf_progress_close);
  Opening window{progress, over};
  GtkRoot *root = gtk_widget_get_root(over);
  struct State {
    GtkWindow *owner;
    zpf_progress_clock *clock;
    std::atomic<bool> cancel{false}, done{false};
    std::string password;
    const std::function<int64_t(ZpfmCtx *, const ZpfmReadCallbacks *, ZpfmFolder **)> *operation;
    ZpfmCtx *ctx;
    ZpfmFolder **out;
    static int64_t attempt(void *p, const ZpfmReadCallbacks *cb, int64_t *final) noexcept {
      auto &s = *static_cast<State *>(p);
      int64_t r;
      try {
        r = (*s.operation)(s.ctx, cb, s.out);
      } catch (...) {
        r = zpfExceptionResult();
      }
      // The route's open words its own passwords' failures.
      *final = 1;
      return r;
    }
  } state{root && GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr,
          zpf_progress_clock_of(progress),
          false,
          false,
          {},
          &operation,
          ctx,
          out};
  const ZpfmReadCallbacks callbacks{sizeof callbacks, &state,
                                    [](void *p, int64_t, int64_t, int64_t, int64_t) -> int64_t {
                                      auto &s = *static_cast<State *>(p);
                                      // Held while the cancel question is open.
                                      return s.cancel || zpf_progress_clock_wait(s.clock) != ZPFM_OK ? 1 : 0;
                                    },
                                    [](void *p, const char **answer) -> int64_t {
                                      auto &s = *static_cast<State *>(p);
                                      // A cancelled open asks nothing. With the
                                      // open's clock the question waits for a
                                      // cancel question begun since this check,
                                      // and is not asked after its Yes.
                                      if (s.cancel || zpf_progress_clock_wait(s.clock) != ZPFM_OK)
                                        return ZPFM_ERR_ABORTED;
                                      const auto r = zpfAskPassword(s.owner, s.clock, s.password);
                                      if (r == ZPFM_OK)
                                        *answer = s.password.c_str();
                                      return r;
                                    }};
  int64_t result = ZPFM_ERR_INTERNAL, asked = 0;
  // With the seam set the window shows before the open starts, so that a
  // probe's Cancel comes first, whatever the open's speed.
  const auto seam = zpfGtkSeams().waiting;
  if (seam) {
    window.show();
    seam(GTK_WINDOW(window.window));
  }
  std::thread worker;
  const auto started = zpfStartThread(worker, [&] {
    result = zpf_password_run(&callbacks, State::attempt, &state, &asked);
    state.done = true;
    g_main_context_wakeup(nullptr);
  });
  // An open whose worker cannot start fails with its reason.
  if (started != ZPFM_OK)
    return started;
  const gint64 began = g_get_monotonic_time();
  while (!state.done) {
    if (!window.window && g_get_monotonic_time() - began >= ZPF_WAIT_WINDOW_MS * 1000)
      window.show();
    if (window.window) {
      gtk_progress_bar_pulse(GTK_PROGRESS_BAR(window.bar));
      g_main_context_iteration(nullptr, TRUE);
    } else if (zpfMainCalls() > 0) {
      g_main_context_iteration(nullptr, FALSE);
    } else {
      g_usleep(1000);
    }
  }
  worker.join();
  zpf_progress_finish(progress);
  // A Yes to the cancel question while the open ended is a cancel.
  zpf_progress_info info{};
  zpf_progress_get(progress, &info);
  if (info.cancelled)
    state.cancel = true;
  if (state.cancel && result == ZPFM_OK) {
    ZPF_CALL(link, folder_close)(ctx, *out);
    *out = nullptr;
    return ZPFM_ERR_ABORTED;
  }
  return result;
}

void installStyle() {
  static bool installed = false;
  GdkDisplay *display = gdk_display_get_default();
  if (installed || !display)
    return;
  installed = true;
  GtkCssProvider *css = gtk_css_provider_new();
  gtk_css_provider_load_from_string(css, style);
  gtk_style_context_add_provider_for_display(display, GTK_STYLE_PROVIDER(css),
                                             GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
  g_object_unref(css);
}
} // namespace

// The free-space line's holder, the line its one child. GtkPaned measures a
// panel's height for a width before it has laid out both panels (its
// position set, not yet applied) with the first at that position whatever
// the width (gtk_paned_compute_position), so the line wrapped there is
// taller than a label's height for no width, one line, and GTK's box warns
// that widgets overlap. The holder's height for no width is the line's at
// the panel's narrowest, the most it takes. ponytail: the panel's narrowest
// is read as the line is measured, and GTK keeps that until the line
// changes; a panel that could become narrower meanwhile (its header's least
// width fixes it now) would need the holder measured again then.
#define ZPF_TYPE_GTK_SPACE_LINE (zpf_gtk_space_line_get_type())
G_DECLARE_FINAL_TYPE(ZpfGtkSpaceLine, zpf_gtk_space_line, ZPF, GTK_SPACE_LINE, GtkWidget)
struct _ZpfGtkSpaceLine {
  GtkWidget parent_instance;
};
G_DEFINE_TYPE(ZpfGtkSpaceLine, zpf_gtk_space_line, GTK_TYPE_WIDGET)
namespace {
GtkSizeRequestMode spaceLineMode(GtkWidget *) {
  return zpfBarrier([] { return GTK_SIZE_REQUEST_HEIGHT_FOR_WIDTH; });
}
void spaceLineMeasure(GtkWidget *widget, GtkOrientation orientation, int forSize, int *minimum, int *natural,
                      int *minimumBaseline, int *naturalBaseline) {
  zpfBarrier([&] {
    if (orientation == GTK_ORIENTATION_VERTICAL && forSize < 0)
      gtk_widget_measure(gtk_widget_get_parent(widget), GTK_ORIENTATION_HORIZONTAL, -1, &forSize, nullptr,
                         nullptr, nullptr);
    gtk_widget_measure(gtk_widget_get_first_child(widget), orientation, forSize, minimum, natural,
                       minimumBaseline, naturalBaseline);
  });
}
void spaceLineAllocate(GtkWidget *widget, int width, int height, int baseline) {
  zpfBarrier(
      [&] { gtk_widget_allocate(gtk_widget_get_first_child(widget), width, height, baseline, nullptr); });
}
void spaceLineDispose(GObject *object) {
  zpfBarrier([&] {
    if (GtkWidget *line = gtk_widget_get_first_child(GTK_WIDGET(object)))
      gtk_widget_unparent(line);
    G_OBJECT_CLASS(zpf_gtk_space_line_parent_class)->dispose(object);
  });
}
} // namespace
static void zpf_gtk_space_line_class_init(ZpfGtkSpaceLineClass *lineClass) {
  zpfBarrier([&] {
    G_OBJECT_CLASS(lineClass)->dispose = spaceLineDispose;
    GTK_WIDGET_CLASS(lineClass)->get_request_mode = spaceLineMode;
    GTK_WIDGET_CLASS(lineClass)->measure = spaceLineMeasure;
    GTK_WIDGET_CLASS(lineClass)->size_allocate = spaceLineAllocate;
  });
}
static void zpf_gtk_space_line_init(ZpfGtkSpaceLine *) {
}

int64_t ZpfGtkPanel::selectedNames(int64_t what, std::vector<std::string> *names) const {
  names->clear();
  if (!folder_)
    return ZPFM_OK;
  // The list is as long as the selection: one that cannot be held refuses
  // what asked for it, as the core's out of memory does.
  try {
    int64_t count = 0;
    if (const int64_t r = zpf_display_selection(folder_, what, nullptr, 0, &count); r != ZPFM_OK)
      return r;
    if (count <= 0)
      return ZPFM_OK;
    std::vector<int64_t> items(size_t(count), -1);
    if (const int64_t r = zpf_display_selection(folder_, what, items.data(), count, &count); r != ZPFM_OK)
      return r;
    std::vector<std::string> read;
    for (int64_t i = 0; i < count && size_t(i) < items.size(); ++i) {
      std::string name;
      if (const int64_t r = itemName(items[size_t(i)], &name); r != ZPFM_OK)
        return r;
      read.push_back(std::move(name));
    }
    names->swap(read);
    return ZPFM_OK;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  }
}

bool ZpfGtkPanel::inspection() const {
  const char *format = nullptr;
  return shown_ &&
         ((zpf_operation_identity_get(shown_.get(), ZPF_OPERATION_IDENTITY_FORMAT, &format) == ZPFM_OK &&
           format && *format) ||
          zpf_route_depth(route_) > 1);
}

ZpfGtkPanel::ZpfGtkPanel(const ZpfEngineLink *link, ZpfmCtx *ctx) : link_(link), ctx_(ctx) {
  if (zpf_route_new(&route_) != ZPFM_OK || zpf_view_new(&zview_) != ZPFM_OK ||
      zpf_tree_new(&tree_) != ZPFM_OK) {
    zpf_view_free(zview_);
    zpf_route_free(route_);
    throw std::bad_alloc();
  }
  get_ = settingsGet(link);
  const char *failed = nullptr;
  // A preference that cannot be read is said in the status line at every
  // listing, and so is Auto Refresh's, which leaves it off.
  if (const int64_t read = zpf_panel_options(get_, &options_, &failed); read != ZPFM_OK)
    optionsWarning_ = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, failed, read);
  int64_t on = 1;
  if (const int64_t read = get_ ? zpf_refresh_setting(get_, &on) : ZPFM_OK; read != ZPFM_OK)
    settingsWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_SETTING, zpfEngineError(read).c_str());
  autoRefresh_ = on != 0;
  // The watch's descriptor is watched in the window's loop; a change lists
  // the folder again, and a watch that cannot be read is said.
  watch_ = std::make_unique<ZpfFolderWatch>();
  watch_->watchDescriptor = [this](int fd) {
    if (watchSource_)
      g_source_remove(watchSource_);
    watchSource_ = fd >= 0 ? g_unix_fd_add(fd, G_IO_IN, watchReadable, this) : 0;
  };
  watch_->changed = [this](int error) {
    if (!error) {
      scheduleRefresh();
      return;
    }
    const std::string said =
        zpfFrontendText(ZPF_FRONTEND_TEXT_WATCH, path().c_str(), systemError(error).c_str());
    watchWarning_ += (watchWarning_.empty() ? "" : " ") + said;
    refreshStatus();
  };
  installStyle();
  auto *rows = ZPF_GTK_ROWS(g_object_new(ZPF_TYPE_GTK_ROWS, nullptr));
  rows->panel = this;
  model_ = G_OBJECT(rows);
  box_ = gtk_box_new(GTK_ORIENTATION_VERTICAL, 0);
  buildHeader();
  // Both lists are the panel's, the one shown its scrolled window's child.
  view_ = GTK_COLUMN_VIEW(g_object_ref_sink(gtk_column_view_new(GTK_SELECTION_MODEL(g_object_ref(model_)))));
  gtk_widget_set_name(GTK_WIDGET(view_), "panelList");
  grid_ =
      GTK_GRID_VIEW(g_object_ref_sink(gtk_grid_view_new(GTK_SELECTION_MODEL(g_object_ref(model_)), nullptr)));
  gtk_widget_set_name(GTK_WIDGET(grid_), "panelGrid");
  gtk_widget_add_css_class(GTK_WIDGET(grid_), "zpf-panel-grid");
  // Show grid lines: Details' row and column separators, as upstream's
  // LVS_EX_GRIDLINES and Qt's setShowGrid; Full row select off: the
  // selection's look on the Name cell alone (style).
  gtk_column_view_set_show_row_separators(view_, options_.show_grid != 0);
  gtk_column_view_set_show_column_separators(view_, options_.show_grid != 0);
  if (!options_.full_row)
    gtk_widget_add_css_class(GTK_WIDGET(view_), "zpf-name-select");
  // A header click asks the core to sort (sortChanged); a column dragged
  // elsewhere or resized is kept by the view.
  gtk_column_view_set_reorderable(view_, TRUE);
  g_signal_connect(gtk_column_view_get_sorter(view_), "changed", G_CALLBACK(sortChanged), this);
  g_signal_connect(gtk_column_view_get_columns(view_), "items-changed", G_CALLBACK(columnsMoved), this);
  columnMenu_ = g_menu_new();
  columnActions_ = g_simple_action_group_new();
  gtk_widget_insert_action_group(GTK_WIDGET(view_), "columns", G_ACTION_GROUP(columnActions_));
  scroll_ = gtk_scrolled_window_new();
  gtk_widget_set_name(scroll_, "panelArea");
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), GTK_WIDGET(view_));
  gtk_widget_set_vexpand(scroll_, TRUE);
  // The band's rectangle over the list, which takes no input; GTK's own
  // rubber band stays off.
  GtkWidget *over = gtk_overlay_new();
  gtk_overlay_set_child(GTK_OVERLAY(over), scroll_);
  band_ = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(band_, "panelBand");
  gtk_widget_add_css_class(band_, "zpf-band");
  gtk_widget_set_can_target(band_, FALSE);
  gtk_widget_set_halign(band_, GTK_ALIGN_START);
  gtk_widget_set_valign(band_, GTK_ALIGN_START);
  gtk_widget_set_visible(band_, FALSE);
  gtk_overlay_add_overlay(GTK_OVERLAY(over), band_);
  gtk_widget_set_vexpand(over, TRUE);
  gtk_box_append(GTK_BOX(box_), over);
  // The grid's rows per line follow the list's size.
  g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll_)), "changed",
                   G_CALLBACK(viewportChanged), this);
  // Right to left the column view kept where it was from its start.
  g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll_)), "changed",
                   G_CALLBACK(acrossChanged), this);
  g_signal_connect(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll_)), "value-changed",
                   G_CALLBACK(acrossScrolled), this);
  g_signal_connect(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_)), "changed",
                   G_CALLBACK(viewportChanged), this);
  // Since when the list has the keyboard: a click that gives it is not one
  // that edits a name.
  GtkEventController *focus = gtk_event_controller_focus_new();
  g_signal_connect_swapped(focus, "enter", G_CALLBACK(+[](ZpfGtkPanel *panel) {
                             panel->focusedAt_ = g_get_monotonic_time();
                           }),
                           this);
  g_signal_connect_swapped(focus, "leave", G_CALLBACK(+[](ZpfGtkPanel *panel) {
                             panel->focusedAt_ = 0;
                             panel->dropNameClick();
                           }),
                           this);
  gtk_widget_add_controller(scroll_, focus);
  // Keys before either list's own bindings (capture phase).
  keys_ = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys_, GTK_PHASE_CAPTURE);
  g_signal_connect(keys_, "key-pressed", G_CALLBACK(keyPressed), this);
  g_signal_connect(keys_, "key-released", G_CALLBACK(keyReleased), this);
  gtk_widget_add_controller(scroll_, keys_);
  // As a click on the row, and with nothing held as a right press, which
  // keeps a selection the row is in and changes no mark.
  zpfHoverSelect(
      scroll_, [this](double x, double y) { return options_.single_click && !nameEdit_ ? rowAt(x, y) : -1; },
      [this](int64_t row, GdkModifierType held) {
        const int64_t modifiers = options_.alternative ? 0 : modifiersOf(held) & (ZPF_KEY_SHIFT | ZPF_KEY_CTRL);
        press(row, modifiers, !modifiers);
      });
  // The right button: its release opens the context menu, as upstream's
  // list (Windows') opens it, leaving the button free to start a drag.
  GtkGesture *secondary = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(secondary), GDK_BUTTON_SECONDARY);
  g_signal_connect(secondary, "pressed", G_CALLBACK(secondaryPressed), this);
  g_signal_connect(secondary, "released", G_CALLBACK(secondaryReleased), this);
  gtk_widget_add_controller(scroll_, GTK_EVENT_CONTROLLER(secondary));
  // A drag with the right button, the click's claim of the press holding it.
  GtkDragSource *rightDrag = gtk_drag_source_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(rightDrag), GDK_BUTTON_SECONDARY);
  g_signal_connect(rightDrag, "prepare", G_CALLBACK(secondaryDragPrepared), this);
  g_signal_connect(rightDrag, "drag-begin", G_CALLBACK(dragStarted), this);
  gtk_widget_add_controller(scroll_, GTK_EVENT_CONTROLLER(rightDrag));
  gtk_gesture_group(secondary, GTK_GESTURE(rightDrag));
  wheel_ = gtk_event_controller_scroll_new(GTK_EVENT_CONTROLLER_SCROLL_VERTICAL);
  gtk_event_controller_set_propagation_phase(wheel_, GTK_PHASE_CAPTURE);
  g_signal_connect(wheel_, "scroll", G_CALLBACK(wheelScrolled), this);
  gtk_widget_add_controller(scroll_, wheel_);
  // A press on a cell's padding that is on its row (paddingCell), before the
  // row's own gesture sees it, whose second press would be GTK's "activate";
  // and a double click's second press after one on a Tree view indicator.
  GtkGesture *padding = gtk_gesture_click_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(padding), GDK_BUTTON_PRIMARY);
  gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(padding), GTK_PHASE_CAPTURE);
  g_signal_connect(padding, "pressed", G_CALLBACK(paddingPressed), this);
  g_signal_connect(padding, "released", G_CALLBACK(paddingReleased), this);
  gtk_widget_add_controller(GTK_WIDGET(view_), GTK_EVENT_CONTROLLER(padding));
  // A press no cell claims is on blank space; its drag may be a band.
  for (GtkWidget *list : {GTK_WIDGET(view_), GTK_WIDGET(grid_)}) {
    GtkGesture *blank = gtk_gesture_click_new();
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(blank), GDK_BUTTON_PRIMARY);
    g_signal_connect(blank, "pressed", G_CALLBACK(blankPressed), this);
    gtk_widget_add_controller(list, GTK_EVENT_CONTROLLER(blank));
    addDrag(list, blank);
  }
  // The status line, as Qt's ZpfPanel lays it out: the count, the operated
  // items' size, the focused item's size and time, each part at least its
  // width and its text whole, so the panel, and the window with two, is as
  // wide as its line, as Qt's and Swift's windows are.
  GtkWidget *status = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_name(status, "panelStatus");
  const char *names[] = {"selectionCount", "selectedSize", "focusedSize", "focusedTime"};
  for (int i = 0; i < 4; ++i) {
    if (i)
      gtk_box_append(GTK_BOX(status), gtk_separator_new(GTK_ORIENTATION_VERTICAL));
    status_[i] = gtk_label_new(nullptr);
    gtk_widget_set_name(status_[i], names[i]);
    // Sizes and the time are data: an LTR paragraph right to left too
    // (zpfDataLabel).
    zpfDataLabel(GTK_LABEL(status_[i]), i == 0 ? 0.0f : 1.0f);
    gtk_label_set_width_chars(GTK_LABEL(status_[i]), i == 0 ? 28 : 12);
    gtk_widget_set_margin_start(status_[i], 2);
    gtk_widget_set_margin_end(status_[i], 2);
    gtk_box_append(GTK_BOX(status), status_[i]);
  }
  // After it the Archive View text while the panel shows an archive, as Qt's
  // (refreshStatus): at the panel's end.
  GtkWidget *bottom = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_set_hexpand(status, TRUE);
  gtk_box_append(GTK_BOX(bottom), status);
  archiveStatus_ = gtk_label_new(zpfTr("* * Archive View *  *").c_str());
  gtk_widget_set_name(archiveStatus_, "archiveViewStatus");
  gtk_widget_set_margin_start(archiveStatus_, 2);
  gtk_widget_set_margin_end(archiveStatus_, 2);
  gtk_widget_set_visible(archiveStatus_, FALSE);
  gtk_box_append(GTK_BOX(bottom), archiveStatus_);
  gtk_box_append(GTK_BOX(box_), bottom);
  // The free space on a line of its own, as Qt's, read off the window's
  // thread: its end posted to the window's loop. A read for another path
  // than the one asked for last shows nothing. A panel narrower than the
  // line wraps it, never cutting it short, in its holder (above).
  space_ = gtk_label_new(nullptr);
  gtk_widget_set_name(space_, "diskSpace");
  gtk_label_set_xalign(GTK_LABEL(space_), 0);
  gtk_label_set_wrap(GTK_LABEL(space_), TRUE);
  gtk_widget_set_margin_start(space_, 2);
  const std::string capacity = zpfTr(
      "Available space for the current user on the containing filesystem; archive contents do not have separate capacity.");
  gtk_widget_set_tooltip_text(space_, capacity.c_str());
  GtkWidget *spaceLine = GTK_WIDGET(g_object_new(ZPF_TYPE_GTK_SPACE_LINE, nullptr));
  gtk_widget_set_parent(space_, spaceLine);
  gtk_box_append(GTK_BOX(box_), spaceLine);
  spaceReads_ = std::make_unique<ZpfSpaceReads>(
      true, [](const std::string &path) { return zpfReadSpace(path); },
      [this](const std::string &path, const ZpfSpace &space) {
        if (path == spaceAsked_)
          gtk_label_set_text(GTK_LABEL(space_), spaceText(space).c_str());
      },
      [](std::function<void()> work) {
        g_idle_add_once(
            [](gpointer data) {
              zpfBarrier([&] {
                std::unique_ptr<std::function<void()>> run(static_cast<std::function<void()> *>(data));
                (*run)();
              });
            },
            new std::function<void()>(std::move(work)));
      },
      [](int64_t ms, std::function<void()> work) {
        g_timeout_add_once(
            guint(ms),
            [](gpointer data) {
              zpfBarrier([&] {
                std::unique_ptr<std::function<void()>> run(static_cast<std::function<void()> *>(data));
                (*run)();
              });
            },
            new std::function<void()>(std::move(work)));
      });
  g_object_ref_sink(box_);
  refreshStatus();
}

// Upstream's panel header (band 1: Up One Level; band 2: the path box), as
// Qt's ZpfPanel lays it out: the button takes no focus, as a tool button.
void ZpfGtkPanel::buildHeader() {
  GtkWidget *header = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 2);
  gtk_widget_set_name(header, "panelHeader");
  up_ = gtk_button_new_from_icon_name("go-up-symbolic");
  gtk_widget_set_name(up_, "panelUp");
  gtk_widget_set_focusable(up_, FALSE);
  gtk_button_set_has_frame(GTK_BUTTON(up_), FALSE);
  gtk_widget_set_tooltip_text(up_, zpfTr("Up One Level").c_str());
  gtk_accessible_update_property(GTK_ACCESSIBLE(up_), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 zpfTr("Up One Level").c_str(), -1);
  g_signal_connect(up_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer data) {
                     zpfBarrier([&] {
                       auto *panel = static_cast<ZpfGtkPanel *>(data);
                       std::string error;
                       if (!panel->up(&error) && !error.empty())
                         zpfBox(GTK_WINDOW(gtk_widget_get_root(panel->box_)), "7zpfm", error);
                       if (panel->changed)
                         panel->changed();
                     });
                   }),
                   this);
  // The entry and its list's button, drawn as one control.
  GtkWidget *combo = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 0);
  gtk_widget_add_css_class(combo, "linked");
  gtk_widget_set_hexpand(combo, TRUE);
  address_ = gtk_entry_new();
  gtk_widget_set_name(address_, "panelAddress");
  gtk_widget_set_hexpand(address_, TRUE);
  gtk_accessible_update_property(GTK_ACCESSIBLE(address_), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 zpfTr("Folder address").c_str(), -1);
  // A path reads left to right whatever the language.
  gtk_widget_set_direction(address_, GTK_TEXT_DIR_LTR);
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed", G_CALLBACK(addressKey), this);
  gtk_widget_add_controller(address_, keys);
  addressButton_ = gtk_menu_button_new();
  gtk_widget_set_name(addressButton_, "panelAddressList");
  gtk_widget_set_focusable(addressButton_, FALSE);
  // The list, as a pick opens one of its entries.
  addressList_ = gtk_string_list_new(nullptr);
  GtkSingleSelection *selection = gtk_single_selection_new(G_LIST_MODEL(g_object_ref(addressList_)));
  gtk_single_selection_set_autoselect(selection, FALSE);
  gtk_single_selection_set_can_unselect(selection, TRUE);
  GtkListItemFactory *rows = gtk_signal_list_item_factory_new();
  g_signal_connect(rows, "setup", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer) {
                     zpfBarrier([&] {
                       GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
                       gtk_box_append(GTK_BOX(row), gtk_image_new());
                       GtkWidget *label = gtk_label_new(nullptr);
                       gtk_label_set_xalign(GTK_LABEL(label), 0);
                       gtk_box_append(GTK_BOX(row), label);
                       gtk_list_item_set_child(GTK_LIST_ITEM(item), row);
                     });
                   }),
                   nullptr);
  g_signal_connect(rows, "bind", G_CALLBACK(+[](GtkSignalListItemFactory *, GObject *item, gpointer data) {
                     zpfBarrier([&] {
                       const auto &entries = static_cast<ZpfGtkPanel *>(data)->addresses_;
                       const guint at = gtk_list_item_get_position(GTK_LIST_ITEM(item));
                       GtkWidget *row = gtk_list_item_get_child(GTK_LIST_ITEM(item));
                       if (at >= entries.size() || !row)
                         return;
                       const auto &entry = entries[at];
                       // Each entry one indent deeper than the one above, two
                       // characters each, as upstream's.
                       gtk_widget_set_margin_start(row, int(entry.indent) * 16);
                       const char *icon = entry.kind == ZPF_ADDRESS_DOCUMENTS ? "folder-documents"
                                          : entry.kind == ZPF_ADDRESS_VOLUMES ? "computer"
                                          : entry.kind == ZPF_ADDRESS_VOLUME  ? "drive-harddisk"
                                          : entry.kind == ZPF_ADDRESS_ARCHIVE ? "package-x-generic"
                                                                              : "folder";
                       gtk_image_set_from_icon_name(GTK_IMAGE(gtk_widget_get_first_child(row)), icon);
                       gtk_label_set_text(GTK_LABEL(gtk_widget_get_last_child(row)), entry.label.c_str());
                     });
                   }),
                   this);
  addressRows_ = gtk_list_view_new(GTK_SELECTION_MODEL(selection), rows);
  gtk_widget_set_name(addressRows_, "panelAddressRows");
  gtk_list_view_set_single_click_activate(GTK_LIST_VIEW(addressRows_), TRUE);
  g_signal_connect(addressRows_, "activate", G_CALLBACK(+[](GtkListView *, guint at, gpointer data) {
                     zpfBarrier([&] {
                       auto *panel = static_cast<ZpfGtkPanel *>(data);
                       if (at >= panel->addresses_.size())
                         return;
                       const std::string path = panel->addresses_[at].path;
                       gtk_menu_button_popdown(GTK_MENU_BUTTON(panel->addressButton_));
                       panel->openAddress(path);
                     });
                   }),
                   this);
  GtkWidget *scroll = gtk_scrolled_window_new();
  gtk_scrolled_window_set_policy(GTK_SCROLLED_WINDOW(scroll), GTK_POLICY_NEVER, GTK_POLICY_AUTOMATIC);
  gtk_scrolled_window_set_propagate_natural_height(GTK_SCROLLED_WINDOW(scroll), TRUE);
  gtk_scrolled_window_set_max_content_height(GTK_SCROLLED_WINDOW(scroll), 600);
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), addressRows_);
  GtkWidget *popover = gtk_popover_new();
  gtk_popover_set_child(GTK_POPOVER(popover), scroll);
  gtk_popover_set_has_arrow(GTK_POPOVER(popover), FALSE);
  // Worked out each time it drops down, as upstream's (CBN_DROPDOWN).
  g_signal_connect(popover, "show", G_CALLBACK(+[](GtkWidget *, gpointer data) {
                     zpfBarrier([&] { static_cast<ZpfGtkPanel *>(data)->fillAddressList(); });
                   }),
                   this);
  gtk_menu_button_set_popover(GTK_MENU_BUTTON(addressButton_), popover);
  gtk_box_append(GTK_BOX(combo), address_);
  gtk_box_append(GTK_BOX(combo), addressButton_);
  gtk_box_append(GTK_BOX(header), up_);
  gtk_box_append(GTK_BOX(header), combo);
  gtk_box_append(GTK_BOX(box_), header);
}

void ZpfGtkPanel::focusAddress(bool drop) {
  gtk_widget_grab_focus(address_);
  gtk_editable_select_region(GTK_EDITABLE(address_), 0, -1);
  if (drop)
    gtk_menu_button_popup(GTK_MENU_BUTTON(addressButton_));
}

void ZpfGtkPanel::fillAddressList() {
  addresses_.clear();
  int64_t r = ZPFM_OK, volumes = ZPFM_OK;
  ZpfAddressList *list = nullptr;
  if (folder_ && (r = zpf_route_address_list(route_, &list)) == ZPFM_OK) {
    for (int64_t i = 0; i < zpf_address_list_count(list); ++i) {
      ZpfAddressEntry entry{};
      if (zpf_address_list_entry(list, i, &entry) == ZPFM_OK)
        addresses_.push_back({entry.kind, entry.indent, entry.label, entry.path});
    }
    volumes = zpf_address_list_volumes(list);
    zpf_address_list_free(list);
  }
  std::vector<const char *> labels;
  for (const auto &entry : addresses_)
    labels.push_back(entry.label.c_str());
  labels.push_back(nullptr);
  gtk_string_list_splice(addressList_, 0, g_list_model_get_n_items(G_LIST_MODEL(addressList_)),
                         labels.data());
  // What could not be listed is said in the status line: the list's reason
  // (out of memory), or the volumes'.
  if (r != ZPFM_OK)
    setWarning(zpfEngineError(r));
  else if (volumes != ZPFM_OK)
    setWarning(zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, zpfFrontendText(ZPF_FRONTEND_TEXT_VOLUMES).c_str(),
                               zpfEngineError(volumes).c_str()));
}

void ZpfGtkPanel::openAddress(const std::string &path) {
  if (!folder_)
    return;
  std::string error;
  int64_t result = ZPFM_OK;
  const bool opened = openPath(path, ZPF_NAVIGATION_NEAREST, &error, &result);
  gtk_editable_set_text(GTK_EDITABLE(address_), address().c_str());
  shownAddress_ = address();
  if (opened)
    gtk_widget_grab_focus(list());
  else if (!error.empty() && result != ZPFM_ERR_ABORTED)
    zpfBox(GTK_WINDOW(gtk_widget_get_root(box_)), "7zpfm", error);
  if (changed)
    changed();
}

// Upstream's keys in the box (CMyComboBoxEdit::OnMessage,
// OnNotifyComboBoxEndEdit): Enter opens what is typed, Escape puts the
// address back and returns to the list, Tab returns to this panel's list.
// Every other key is the entry's, unless the window's table took it first
// (menu_bar.cpp's key, for the rows the path box passes).
gboolean ZpfGtkPanel::addressKey(GtkEventControllerKey *, guint keyval, guint, GdkModifierType state,
                                 gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    const auto mods =
        state & (GDK_SHIFT_MASK | GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_SUPER_MASK | GDK_META_MASK);
    switch (keyval) {
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
    case GDK_KEY_ISO_Enter: {
      if (mods & (GDK_CONTROL_MASK | GDK_ALT_MASK | GDK_META_MASK | GDK_SUPER_MASK))
        return FALSE;
      // A text holding a NUL names no path: refused, as Qt's.
      GtkEntryBuffer *buffer = gtk_entry_get_buffer(GTK_ENTRY(panel->address_));
      const char *text = gtk_entry_buffer_get_text(buffer);
      if (std::strlen(text) != gtk_entry_buffer_get_bytes(buffer))
        zpfBox(GTK_WINDOW(gtk_widget_get_root(panel->box_)), "7zpfm",
               zpfTr("The text contains a NUL character."));
      else
        panel->openAddress(text);
      return TRUE;
    }
    case GDK_KEY_Escape:
      if (mods)
        return FALSE;
      gtk_editable_set_text(GTK_EDITABLE(panel->address_), panel->address().c_str());
      gtk_widget_grab_focus(panel->list());
      return TRUE;
    case GDK_KEY_Tab:
    case GDK_KEY_ISO_Left_Tab:
      gtk_widget_grab_focus(panel->list());
      return TRUE;
    default:
      return FALSE;
    }
  });
}

// The box shows the folder after each listing (upstream's
// LoadFullPathAndShow); text being typed stays while the same folder is
// listed again.
void ZpfGtkPanel::showAddress() {
  const std::string shown = address();
  if (shown != shownAddress_ || !gtk_widget_has_focus(gtk_widget_get_first_child(address_)))
    gtk_editable_set_text(GTK_EDITABLE(address_), shown.c_str());
  shownAddress_ = shown;
  gtk_widget_set_sensitive(up_, hasParent());
  if (listed)
    listed();
}

std::string ZpfGtkPanel::spacePath() const {
  return zpfSizedString(
      [&](char *out, int64_t capacity) { return zpf_space_path(route_, folder_, out, capacity); });
}

bool ZpfGtkPanel::placesAvailable() const {
  return link_ && ctx_ && (link_->caps & ZPFM_CAP_PLACES);
}

int64_t ZpfGtkPanel::places(int64_t kind, std::vector<std::string> *out) const {
  out->clear();
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  ZpfmProp p{};
  if (const int64_t r = ZPF_CALL(link_, places_get)(ctx_, kind, -1, &p, nullptr, 0); r != ZPFM_OK)
    return r;
  if (p.kind != ZPFM_KIND_I64 || p.v.i64 < 0 || p.v.i64 > ZPFM_HISTORY_LIMIT)
    return ZPFM_ERR_DATA;
  const int64_t count = p.v.i64;
  std::vector<std::string> next;
  std::string text;
  for (int64_t i = 0; i < count; ++i) {
    if (const int64_t r = zpf_read_text(text, &p, ZPF_CALL(link_, places_get), ctx_, kind, i); r != ZPFM_OK)
      return r;
    if (p.kind != ZPFM_KIND_STR || !p.v.str)
      return ZPFM_ERR_DATA;
    next.emplace_back(p.v.str);
  }
  *out = std::move(next);
  return ZPFM_OK;
}

int64_t ZpfGtkPanel::setBookmark(int slot) {
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  return folder_ ? zpf_places_save(ctx_, ZPFM_PLACES_BOOKMARKS, slot, path().c_str()) : ZPFM_ERR_INVALID_ARG;
}

int64_t ZpfGtkPanel::replaceHistory(const std::vector<std::string> &paths) {
  if (!placesAvailable())
    return ZPFM_ERR_NOT_SUPPORTED;
  std::vector<ZpfmProp> values;
  for (const auto &path : paths) {
    ZpfmProp p{};
    p.kind = ZPFM_KIND_STR;
    p.v.str = path.c_str();
    values.push_back(p);
  }
  return ZPF_CALL(link_, history_replace)(ctx_, values.data(), int64_t(values.size()));
}

void ZpfGtkPanel::visited(int64_t result) {
  if (result == ZPFM_ERR_NOT_SUPPORTED)
    return;
  historyFailure_ = result == ZPFM_OK ? std::string()
                                      : zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_FOLDER_HISTORY,
                                                        zpfEngineError(result).c_str());
  if (!historyFailure_.empty() && historyFailed)
    historyFailed(historyFailure_);
}

void ZpfGtkPanel::setShown(bool shown) {
  if (placesAvailable())
    visited(zpf_route_visit(route_, ctx_, shown ? ZPF_ROUTE_VISIT_SHOWN : ZPF_ROUTE_VISIT_HIDDEN));
}

ZpfGtkPanel::~ZpfGtkPanel() {
  // A band being dragged ends first: the drags GTK ends as the widgets go
  // then find none.
  endBand();
  endNameEdit(false, false);
  dropNameClick();
  spaceReads_.reset();
  // Nothing is watched or listed again once the panel goes.
  if (refreshSource_)
    g_source_remove(refreshSource_);
  if (watchSource_)
    g_source_remove(watchSource_);
  watch_.reset();
  // What GTK says while its widgets go is not the user's; a resize or move
  // not yet given to the view is dropped, as Qt drops one.
  projecting_ = true;
  if (arrangeSource_)
    g_source_remove(arrangeSource_);
  if (unlistSource_)
    g_source_remove(unlistSource_);
  if (showTick_)
    gtk_widget_remove_tick_callback(scroll_, showTick_);
  if (acrossTick_)
    gtk_widget_remove_tick_callback(scroll_, acrossTick_);
  // The widgets go first: their cells' handlers read the panel.
  g_object_unref(box_);
  g_object_unref(view_);
  g_object_unref(grid_);
  for (Cell *cell : cells_)
    delete cell;
  g_object_unref(columnActions_);
  g_object_unref(columnMenu_);
  g_object_unref(addressList_);
  ZPF_GTK_ROWS(model_)->panel = nullptr;
  ZPF_GTK_ROWS(model_)->count = 0;
  g_object_unref(model_);
  if (metadata_)
    zpf_metadata_close(metadata_);
  if (folder_)
    ZPF_CALL(link_, folder_close)(ctx_, folder_);
  zpf_view_free(zview_);
  zpf_tree_free(tree_);
  zpf_route_free(route_);
}

GListModel *ZpfGtkPanel::rows() const {
  return G_LIST_MODEL(model_);
}

GtkWidget *ZpfGtkPanel::list() const {
  return gridMode() ? GTK_WIDGET(grid_) : GTK_WIDGET(view_);
}

std::string ZpfGtkPanel::routeText(int64_t field) const {
  return zpfSizedString(
      [&](char *out, int64_t capacity) { return zpf_route_text(route_, field, out, capacity); });
}

std::string ZpfGtkPanel::address() const {
  if (!folder_)
    return {};
  const std::string address = routeText(ZPF_ROUTE_ADDRESS);
  return address.empty() ? zpfFrontendText(ZPF_FRONTEND_TEXT_VOLUMES) : address;
}

int64_t ZpfGtkPanel::itemAt(guint row) const {
  const guint first = dots_ ? 1 : 0;
  int64_t item = -1;
  if (!folder_ || row < first || row >= ZPF_GTK_ROWS(model_)->count ||
      ZPF_CALL(link_, folder_get_order)(folder_, int64_t(row - first), &item) != ZPFM_OK)
    return -1;
  return item;
}

int64_t ZpfGtkPanel::itemName(int64_t item, std::string *name) const {
  name->clear();
  // The name is as long as its archive says: one that cannot be held refuses
  // what asked for it, as the engine's out of memory does.
  try {
    std::string text;
    ZpfmProp prop{};
    if (const int64_t r = zpf_read_text(text, &prop, ZPF_CALL(link_, folder_get_item_prop), folder_, item,
                                        ZPFM_ITEM_PROP_NAME);
        r != ZPFM_OK)
      return r;
    if (prop.kind != ZPFM_KIND_STR || !prop.v.str)
      return ZPFM_ERR_INTERNAL;
    *name = prop.v.str;
    return ZPFM_OK;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  }
}

std::string ZpfGtkPanel::shownItemName(int64_t item, int64_t *result) const {
  std::string name;
  const int64_t r = itemName(item, &name);
  if (result)
    *result = r;
  if (r != ZPFM_OK)
    unlistLater(r);
  return name;
}

void ZpfGtkPanel::unlistLater(int64_t why) const {
  // GTK is binding a cell: its rows go once that has returned.
  if (!unlistSource_) {
    unlistWhy_ = why;
    unlistSource_ = g_idle_add(
        [](gpointer data) -> gboolean {
          return zpfBarrier([&]() -> gboolean {
            auto *panel = static_cast<ZpfGtkPanel *>(data);
            panel->unlistSource_ = 0;
            panel->unlist(panel->unlistWhy_);
            return G_SOURCE_REMOVE;
          });
        },
        const_cast<ZpfGtkPanel *>(this));
  }
}

void ZpfGtkPanel::unlist(int64_t why) {
  auto *model = ZPF_GTK_ROWS(model_);
  const guint before = model->count;
  endBand();
  model->count = 0;
  if (before)
    rowsChanged(0, before, 0);
  displayWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(why).c_str());
  refreshStatus();
}

bool ZpfGtkPanel::itemIsFolder(int64_t item, int64_t *result) const {
  ZpfmProp prop{};
  const int64_t r =
      ZPF_CALL(link_, folder_get_item_prop)(folder_, item, ZPFM_ITEM_PROP_IS_FOLDER, &prop, nullptr, 0);
  *result = r;
  return r == ZPFM_OK && prop.kind == ZPFM_KIND_BOOL && prop.v.i64 == ZPFM_TRUE;
}

// The Name cell's icon (W-15), as Qt's zpfFileIcon: ".." and a folder the
// theme's "folder"; a file, with Show real file icons on, its type's icon,
// the type guessed by GIO from the name alone against the shared MIME
// database's globs, as Qt's QMimeDatabase::MatchExtension (no file is read);
// with it off, "text-x-generic". A reference the caller drops.
GIcon *ZpfGtkPanel::itemIcon(int64_t item) const {
  if (item < 0)
    return g_themed_icon_new("folder");
  // An IS_FOLDER that cannot be read leaves the view unlisted, as Qt's.
  int64_t read = ZPFM_OK;
  const bool folder = itemIsFolder(item, &read);
  if (read != ZPFM_OK) {
    unlistLater(read);
    return g_themed_icon_new("text-x-generic");
  }
  if (folder)
    return g_themed_icon_new("folder");
  if (!options_.real_icons)
    return g_themed_icon_new("text-x-generic");
  // A name that cannot be read has no type to guess.
  int64_t named = ZPFM_OK;
  const std::string name = shownItemName(item, &named);
  if (named != ZPFM_OK)
    return g_themed_icon_new("text-x-generic");
  gchar *type = g_content_type_guess(name.c_str(), nullptr, 0, nullptr);
  GIcon *icon = g_content_type_get_icon(type);
  g_free(type);
  return icon;
}

std::vector<int64_t> ZpfGtkPanel::columnIds() const {
  std::vector<int64_t> out;
  GListModel *columns = gtk_column_view_get_columns(view_);
  for (guint i = 0; i < g_list_model_get_n_items(columns); ++i) {
    auto *column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(columns, i));
    out.push_back(columnId(column));
    g_object_unref(column);
  }
  return out;
}

std::string ZpfGtkPanel::cellText(guint row, guint column) const {
  const auto ids = columnIds();
  return column < ids.size() ? valueText(row, ids[column]) : std::string();
}

// A display row's text in the column of metadata id, kept until the next call.
const char *ZpfGtkPanel::valueText(guint row, int64_t id) const {
  if (!folder_ || row >= ZPF_GTK_ROWS(model_)->count)
    return "";
  // Upstream's ".." item: its Name is "..", the other columns are empty.
  if (dots_ && row == 0)
    return id == ZPF_META_Name ? ".." : "";
  const int64_t item = itemAt(row);
  if (item < 0 || !metadata_)
    return "";
  // The core's text: a time at the panel's Time level (zpf_display_time),
  // any other value its display text (a size as zpf_display_size), read at
  // the size it needs (engine_link.h) into the panel's buffer, kept for every
  // cell as Qt's metadataText_.
  ZpfMetadataValue value{};
  // A cell that cannot be read says why, as Qt's; Name shows the row's name.
  // A value out of memory (it is as long as the archive made it), or a name
  // that cannot be read, leaves the view unlisted, as Qt's.
  if (const int64_t r = zpf_read_text(cellRead_, &value, zpf_metadata_get, metadata_, item, id);
      r != ZPFM_OK) {
    if (r == ZPFM_ERR_NO_MEM) {
      unlistLater(r);
      return "";
    }
    cellShown_ = id == ZPF_META_Name ? shownItemName(item)
                                     : zpfArg(zpfTr("Cannot read metadata: %1"), {zpfEngineError(r)});
    return cellShown_.c_str();
  }
  if (value.kind == ZPF_META_TIME) {
    // Formatted in a buffer any time fits, as Qt's formatTime.
    char text[64];
    const int64_t size = zpf_display_time(uint64_t(value.number), value.precision, value.nanosecond_tail,
                                          options_.time_precision, options_.time_utc, text, sizeof text);
    return size > 0 && size <= int64_t(sizeof text) ? cellShown_.assign(text).c_str() : "";
  }
  return value.display ? value.display : "";
}

std::vector<std::string> ZpfGtkPanel::captions() const {
  std::vector<std::string> out;
  GListModel *columns = gtk_column_view_get_columns(view_);
  for (guint i = 0; i < g_list_model_get_n_items(columns); ++i) {
    auto *column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(columns, i));
    out.emplace_back(gtk_column_view_column_get_title(column));
    g_object_unref(column);
  }
  return out;
}

GtkWidget *ZpfGtkPanel::cellWidget(guint row, int64_t id) const {
  const bool grid = gridMode();
  for (const Cell *cell : cells_)
    if (cell->grid == grid && (grid || cell->id == id) && cell->position() == row)
      return cell->child;
  return nullptr;
}

GtkListItemFactory *ZpfGtkPanel::factory(bool grid, int64_t id, int64_t kind) {
  GtkListItemFactory *made = gtk_signal_list_item_factory_new();
  auto *data = new Factory{this, grid, mode_, id, kind};
  g_signal_connect(made, "setup", G_CALLBACK(cellSetup), data);
  g_signal_connect(made, "bind", G_CALLBACK(cellBind), data);
  g_signal_connect_data(
      made, "teardown", G_CALLBACK(cellTeardown), data,
      [](gpointer done, GClosure *) { zpfBarrier([&] { delete static_cast<Factory *>(done); }); },
      GConnectFlags(0));
  return made;
}

// The view's shown columns (zpf_view_columns), in its order, at its widths;
// each caption translated unless the provider names the column
// (ZPF_META_NAMED: its name as it is). Every header takes a click, a sorter
// on no sort model (sortChanged); every header's menu is the chooser.
// ponytail: every column is made again after each change of the columns,
// which binds the shown rows again; upgrade by inserting and removing the
// one column changed if a profile ever shows it.
int64_t ZpfGtkPanel::viewColumns(const ZpfView *view, std::vector<ZpfViewColumn> *columns) const {
  columns->clear();
  if (!view)
    return ZPFM_OK;
  int64_t count = 0;
  int64_t r = zpf_view_columns(view, nullptr, 0, &count);
  if (r == ZPFM_OK && count > 0) {
    columns->resize(static_cast<size_t>(count));
    r = zpf_view_columns(view, columns->data(), count, &count);
  }
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK)
    columns->clear();
  return r;
}

// GTK gives a column's title its caption's whole width from the title's left
// edge, so a caption wider than its column is cut at its end left to right
// but at its start right to left. Ellipsized at their end the captions fit
// either way, as a Windows header ends a long caption with "...".
static void ellipsizeCaptions(GtkWidget *widget) {
  for (GtkWidget *child = gtk_widget_get_first_child(widget); child;
       child = gtk_widget_get_next_sibling(child))
    if (GTK_IS_LABEL(child))
      gtk_label_set_ellipsize(GTK_LABEL(child), PANGO_ELLIPSIZE_END);
    else
      ellipsizeCaptions(child);
}

void ZpfGtkPanel::buildColumns(const std::vector<ZpfViewColumn> &columns) {
  const bool was = projecting_;
  projecting_ = true;
  GListModel *shown = gtk_column_view_get_columns(view_);
  while (g_list_model_get_n_items(shown)) {
    auto *column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(shown, 0));
    gtk_column_view_remove_column(view_, column);
    g_object_unref(column);
  }
  const int64_t known = metadata_ ? zpf_metadata_count(metadata_) : 0;
  for (const auto &c : columns) {
    // The chooser's check follows the view.
    if (GAction *toggle = g_action_map_lookup_action(G_ACTION_MAP(columnActions_),
                                                     ("toggle-" + std::to_string(c.id)).c_str()))
      g_simple_action_set_state(G_SIMPLE_ACTION(toggle), g_variant_new_boolean(c.visible != 0));
    if (!c.visible)
      continue;
    ZpfMetadataColumn meta{};
    for (int64_t i = 0; i < known; ++i)
      if (zpf_metadata_column(metadata_, i, &meta) == ZPFM_OK && meta.id == c.id)
        break;
    if (meta.id != c.id || !meta.name)
      continue;
    const std::string caption = (meta.flags & ZPF_META_NAMED) ? std::string(meta.name) : zpfTr(meta.name);
    GtkListItemFactory *cells = factory(false, c.id, meta.kind);
    GtkColumnViewColumn *column = gtk_column_view_column_new(caption.c_str(), cells);
    gtk_column_view_column_set_id(column, std::to_string(c.id).c_str());
    gtk_column_view_column_set_resizable(column, TRUE);
    gtk_column_view_column_set_fixed_width(column, int(c.width));
    GtkSorter *sorter = GTK_SORTER(gtk_custom_sorter_new(nullptr, nullptr, nullptr));
    gtk_column_view_column_set_sorter(column, sorter);
    g_object_unref(sorter);
    gtk_column_view_column_set_header_menu(column, G_MENU_MODEL(columnMenu_));
    g_signal_connect(column, "notify::fixed-width", G_CALLBACK(columnResized), this);
    gtk_column_view_append_column(view_, column);
    g_object_unref(column);
  }
  // The titles are the column view's header, its child named "header".
  for (GtkWidget *child = gtk_widget_get_first_child(GTK_WIDGET(view_)); child;
       child = gtk_widget_get_next_sibling(child))
    if (std::strcmp(gtk_widget_get_css_name(child), "header") == 0)
      ellipsizeCaptions(child);
  showSort();
  projecting_ = was;
}

// The chooser's entries for the folder shown: its columns in its order
// (upstream's _columns), without IsDir, which the view has none of; a
// caption's '_' doubled, as a menu reads one '_' as its mnemonic.
void ZpfGtkPanel::buildColumnMenu(const std::vector<ZpfViewColumn> &columns) {
  g_menu_remove_all(columnMenu_);
  if (gchar **names = g_action_group_list_actions(G_ACTION_GROUP(columnActions_))) {
    for (gchar **name = names; *name; ++name)
      g_action_map_remove_action(G_ACTION_MAP(columnActions_), *name);
    g_strfreev(names);
  }
  for (int64_t i = 0; metadata_ && i < zpf_metadata_count(metadata_); ++i) {
    ZpfMetadataColumn meta{};
    if (zpf_metadata_column(metadata_, i, &meta) != ZPFM_OK || !meta.name)
      continue;
    const auto shown =
        std::find_if(columns.begin(), columns.end(), [&](const ZpfViewColumn &c) { return c.id == meta.id; });
    if (shown == columns.end())
      continue;
    const std::string name = "toggle-" + std::to_string(meta.id);
    GSimpleAction *toggle =
        g_simple_action_new_stateful(name.c_str(), nullptr, g_variant_new_boolean(shown->visible != 0));
    g_simple_action_set_enabled(toggle, meta.id != ZPF_META_Name);
    g_signal_connect(toggle, "activate", G_CALLBACK(columnChosen), this);
    g_action_map_add_action(G_ACTION_MAP(columnActions_), G_ACTION(toggle));
    g_object_unref(toggle);
    std::string label;
    for (const char c : (meta.flags & ZPF_META_NAMED) ? std::string(meta.name) : zpfTr(meta.name))
      label += c == '_' ? "__" : std::string(1, c);
    g_menu_append(columnMenu_, label.c_str(), ("columns." + name).c_str());
  }
}

void ZpfGtkPanel::columnChosen(GSimpleAction *action, GVariant *, gpointer panel) {
  zpfBarrier([&] {
    // "toggle-" and the id.
    static_cast<ZpfGtkPanel *>(panel)->toggleColumn(
        std::strtoll(g_action_get_name(G_ACTION(action)) + 7, nullptr, 10));
  });
}

// A view's change whose save (*saved) ran out of memory ends 7zpfm at the
// fatal exit: the record is a small display setting saved outside any
// operation. Any other failure of the save is said, the change kept.
static void endIfSaveOutOfMemory(int64_t saved) {
  if (saved == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
}

int64_t ZpfGtkPanel::toggleColumn(int64_t id) {
  if (!folder_ || !zview_)
    return ZPFM_ERR_INVALID_ARG;
  flushArrangement();
  // The view decides (zpf_view_toggle): a column shown goes last; hiding the
  // one sorted by sorts by Name. A change it could not save still holds.
  int64_t saved = ZPFM_OK;
  const int64_t r = zpf_view_toggle(zview_, folder_, id, &saved);
  endIfSaveOutOfMemory(saved);
  if (r != ZPFM_OK) {
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, zpfEngineError(r).c_str()));
    return r;
  }
  // The view's columns, read before the header's go: a read that fails keeps
  // the header as it was, said.
  std::vector<ZpfViewColumn> columns;
  if (const int64_t read = viewColumns(zview_, &columns); read != ZPFM_OK) {
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(read).c_str()));
    return read;
  }
  buildColumns(columns);
  if (saved != ZPFM_OK)
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, zpfEngineError(saved).c_str()));
  return ZPFM_OK;
}

void ZpfGtkPanel::columnResized(GObject *, GParamSpec *, gpointer panel) {
  zpfBarrier([&] { static_cast<ZpfGtkPanel *>(panel)->scheduleArrangement(); });
}

// A header dragged elsewhere: GTK takes the column out and puts it back,
// which takes it out of the sorter too; the header shows the core's sort
// again, and the order is kept.
void ZpfGtkPanel::columnsMoved(GListModel *, guint, guint, guint, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (panel->projecting_)
      return;
    panel->showSort();
    panel->scheduleArrangement();
  });
}

// GTK says no resize or drag ended, so a change is kept once 0.4 s pass
// without another, as Swift's arrangement timer.
void ZpfGtkPanel::scheduleArrangement() {
  if (projecting_ || !zview_ || !folder_)
    return;
  if (arrangeSource_)
    g_source_remove(arrangeSource_);
  arrangeSource_ = g_timeout_add(
      400,
      [](gpointer data) -> gboolean {
        return zpfBarrier([&]() -> gboolean {
          auto *panel = static_cast<ZpfGtkPanel *>(data);
          panel->arrangeSource_ = 0;
          panel->arrangeColumns();
          return G_SOURCE_REMOVE;
        });
      },
      this);
}

void ZpfGtkPanel::flushArrangement() {
  if (!arrangeSource_)
    return;
  g_source_remove(arrangeSource_);
  arrangeSource_ = 0;
  arrangeColumns();
}

// The shown columns as the header shows them now, in its order, with their
// widths: the view keeps them (zpf_view_arrange), as upstream reads them from
// the list when it saves.
void ZpfGtkPanel::arrangeColumns() {
  if (!zview_)
    return;
  std::vector<ZpfViewColumn> shown;
  GListModel *columns = gtk_column_view_get_columns(view_);
  for (guint i = 0; i < g_list_model_get_n_items(columns); ++i) {
    auto *column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(columns, i));
    shown.push_back({columnId(column), 1, std::max(1, gtk_column_view_column_get_fixed_width(column))});
    g_object_unref(column);
  }
  int64_t saved = ZPFM_OK;
  const int64_t r = zpf_view_arrange(zview_, shown.data(), int64_t(shown.size()), &saved);
  endIfSaveOutOfMemory(saved);
  if (r != ZPFM_OK || saved != ZPFM_OK)
    actionFailed(
        zpfFrontendText(ZPF_FRONTEND_TEXT_COLUMNS_FAILED, zpfEngineError(r != ZPFM_OK ? r : saved).c_str()));
}

// The header shows the core's sort (zpf_view_sort_state), never GTK's own:
// a column not shown, or Unsorted, shows none.
void ZpfGtkPanel::showSort() {
  int64_t id = ZPF_META_NoProperty, ascending = ZPFM_SORT_ASC;
  if (!zview_ || zpf_view_sort_state(zview_, &id, &ascending) != ZPFM_OK)
    id = ZPF_META_NoProperty;
  GtkColumnViewColumn *sorted = nullptr;
  GListModel *columns = gtk_column_view_get_columns(view_);
  for (guint i = 0; i < g_list_model_get_n_items(columns) && !sorted; ++i) {
    auto *column = GTK_COLUMN_VIEW_COLUMN(g_list_model_get_item(columns, i));
    if (id != ZPF_META_NoProperty && columnId(column) == id)
      sorted = column;
    else
      g_object_unref(column);
  }
  const bool was = projecting_;
  projecting_ = true;
  // Cleared first, so that the sorter holds this one column alone.
  gtk_column_view_sort_by_column(view_, nullptr, GTK_SORT_ASCENDING);
  if (sorted)
    gtk_column_view_sort_by_column(view_, sorted,
                                   ascending == ZPFM_SORT_DESC ? GTK_SORT_DESCENDING : GTK_SORT_ASCENDING);
  projecting_ = was;
  if (sorted)
    g_object_unref(sorted);
}

// A header click (G-11): GTK's sorter names the column clicked, which the
// core sorts by as upstream's header does; GTK's own direction is not read.
// The sorter holds the core's column alone (showSort), so it names none
// only while that column is being moved, which columnsMoved shows again.
void ZpfGtkPanel::sortChanged(GtkSorter *sorter, GtkSorterChange, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    GtkColumnViewColumn *column =
        gtk_column_view_sorter_get_primary_sort_column(GTK_COLUMN_VIEW_SORTER(sorter));
    if (!panel->projecting_ && column)
      panel->sortBy(columnId(column));
  });
}

int64_t ZpfGtkPanel::sortId() const {
  int64_t id = ZPF_META_NoProperty, ascending = ZPFM_SORT_ASC;
  return folder_ && zview_ && zpf_view_sort_state(zview_, &id, &ascending) == ZPFM_OK ? id : -1;
}

int64_t ZpfGtkPanel::sortBy(int64_t id) {
  if (!folder_ || !zview_)
    return ZPFM_ERR_INVALID_ARG;
  flushArrangement();
  int64_t saved = ZPFM_OK;
  const int64_t r = zpf_view_sort(zview_, folder_, id, ZPFM_SORT_DEFAULT, &saved);
  endIfSaveOutOfMemory(saved);
  showSort();
  if (r != ZPFM_OK) {
    // As Qt's and Swift's: the reason in the core's words, the rows as they were.
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_SORT, zpfEngineError(r).c_str()));
    return r;
  }
  // The rows in the core's new order, the focus kept in view, as upstream's
  // EnsureVisible after its sort.
  const guint rows = ZPF_GTK_ROWS(model_)->count;
  if (rows)
    rowsChanged(0, rows, rows);
  marksChanged(focusRow());
  if (saved != ZPFM_OK) {
    settingsWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_SAVE_DISPLAY);
    refreshStatus();
  }
  return ZPFM_OK;
}

// ------------------------------------------------------------- the list modes

bool ZpfGtkPanel::setListMode(int64_t mode) {
  endNameEdit(false, true);
  if (mode < ZPF_LIST_MODE_LARGE_ICONS || mode > ZPF_LIST_MODE_TREE)
    return false;
  if (mode == mode_)
    return true;
  flushArrangement();
  GtkRoot *root = gtk_widget_get_root(box_);
  GtkWidget *had = root ? gtk_root_get_focus(root) : nullptr;
  const bool focused = had && (had == list() || gtk_widget_is_ancestor(had, list()));
  const int64_t was = mode_;
  mode_ = mode;
  // Into Tree view or out of it the folder is listed again, its marks and
  // focus kept, as Qt's setTreeView; one that cannot be listed so keeps the
  // mode, and says why.
  if ((mode == ZPF_LIST_MODE_TREE) != (was == ZPF_LIST_MODE_TREE) && folder_) {
    std::string error;
    if (!relist(&error)) {
      mode_ = was;
      if (!error.empty())
        zpfBox(root && GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, "7zpfm", error);
      return false;
    }
  }
  if (!gridMode()) {
    gtk_grid_view_set_factory(grid_, nullptr);
  } else {
    // List flows down a column, then to the next, scrolling sideways; the
    // icons flow along a line.
    gtk_orientable_set_orientation(GTK_ORIENTABLE(grid_), mode == ZPF_LIST_MODE_LIST
                                                              ? GTK_ORIENTATION_HORIZONTAL
                                                              : GTK_ORIENTATION_VERTICAL);
    measureCells();
    GtkListItemFactory *cells = factory(true, ZPF_META_Name, ZPFM_KIND_STR);
    gtk_grid_view_set_factory(grid_, cells);
    g_object_unref(cells);
  }
  gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll_), list());
  // At its start: right to left in Details and Tree view its right end
  // (acrossChanged).
  GtkAdjustment *across = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll_));
  fromStart_ = 0;
  gtk_adjustment_set_value(across, columnsMirrored() ? gtk_adjustment_get_upper(across) -
                                                           gtk_adjustment_get_page_size(across)
                                                     : 0);
  gtk_adjustment_set_value(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_)), 0);
  stride_ = 0;
  pinGrid();
  if (focused)
    gtk_widget_grab_focus(list());
  marksChanged(focusRow());
  return true;
}

// The grid's cell, as Qt's modeCellSize, in the list's font.
// ponytail: Small Icons and List measure every name at each listing, as Qt
// does; upgrade by measuring the rows as they bind if a large folder shows it.
void ZpfGtkPanel::measureCells() {
  // A line as a label lays it out.
  PangoLayout *layout = gtk_widget_create_pango_layout(GTK_WIDGET(grid_), "Ag");
  int line = 0;
  pango_layout_get_pixel_size(layout, nullptr, &line);
  PangoFontMetrics *metrics = pango_context_get_metrics(pango_layout_get_context(layout), nullptr, nullptr);
  const int average = PANGO_PIXELS(pango_font_metrics_get_approximate_char_width(metrics));
  pango_font_metrics_unref(metrics);
  if (mode_ == ZPF_LIST_MODE_LARGE_ICONS) {
    g_object_unref(layout);
    cellWidth_ = std::max(75, average * 10);
    cellHeight_ = std::max(75, 40 + line * 2);
    return;
  }
  int widest = 128;
  for (guint row = 0; row < ZPF_GTK_ROWS(model_)->count; ++row) {
    int width = 0;
    pango_layout_set_text(layout, valueText(row, ZPF_META_Name), -1);
    pango_layout_get_pixel_size(layout, &width, nullptr);
    widest = std::max(widest, width + 24);
  }
  g_object_unref(layout);
  cellWidth_ = widest;
  cellHeight_ = std::max(17, line + 2);
}

// The list's visible size: the adjustments' pages, or before they have one
// the scrolled window's.
namespace {
double viewport(GtkWidget *scroll, bool across) {
  GtkAdjustment *a = across ? gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll))
                            : gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll));
  const double page = gtk_adjustment_get_page_size(a);
  const double size = across ? gtk_widget_get_width(scroll) : gtk_widget_get_height(scroll);
  return page > 0 ? std::min(page, size > 0 ? size : page) : size;
}
// Whether the list has its size: both adjustments have a page.
bool hasPage(GtkWidget *scroll) {
  return gtk_adjustment_get_page_size(gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(scroll))) > 0 &&
         gtk_adjustment_get_page_size(gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll))) > 0;
}
} // namespace

// The rows per line (List: per column) the cell's size fits, pinned on the
// grid, so that the count the core is given is the count GTK lays out
// (G-10: GTK does not say its own).
// ponytail: the count follows the viewport only; with scroll bars that take
// room (no overlay scrolling) a bar that comes and goes changes it again.
void ZpfGtkPanel::pinGrid() {
  if (!gridMode()) {
    stride_ = 1;
    return;
  }
  const bool list = mode_ == ZPF_LIST_MODE_LIST;
  const double room = list ? viewport(scroll_, false) : viewport(scroll_, true);
  const int64_t stride = std::max<int64_t>(1, int64_t(room) / (list ? cellHeight_ : cellWidth_));
  if (stride == stride_)
    return;
  stride_ = stride;
  gtk_grid_view_set_min_columns(grid_, 1);
  gtk_grid_view_set_max_columns(grid_, guint(stride));
  gtk_grid_view_set_min_columns(grid_, guint(stride));
}

int64_t ZpfGtkPanel::page() const {
  if (!gridMode())
    return 0;
  if (mode_ == ZPF_LIST_MODE_LIST)
    return std::max<int64_t>(1, int64_t(viewport(scroll_, true)) / cellWidth_) * stride_;
  return std::max<int64_t>(1, int64_t(viewport(scroll_, false)) / cellHeight_) * stride_;
}

void ZpfGtkPanel::viewportChanged(GtkAdjustment *, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (panel->projecting_)
      return;
    panel->pinGrid();
    // The list is being laid out at its size: a row left for it is scrolled
    // to before the next layout, outside this one (scrollTo).
    if (panel->showLater_ >= 0 && !panel->showTick_ && hasPage(panel->scroll_))
      panel->showTick_ = gtk_widget_add_tick_callback(panel->scroll_, showLater, data, nullptr);
  });
}

bool ZpfGtkPanel::columnsMirrored() const {
  return !gridMode() && gtk_widget_get_direction(GTK_WIDGET(view_)) == GTK_TEXT_DIR_RTL;
}

// Where the view is to be, from its start, right to left (acrossChanged).
double ZpfGtkPanel::acrossTarget(GtkAdjustment *across) const {
  return std::max(gtk_adjustment_get_lower(across),
                  gtk_adjustment_get_upper(across) - gtk_adjustment_get_page_size(across) - fromStart_);
}

// The view's size changed (GTK says so as it lays the view out): moved
// before the next layout, outside this one, which would not lay it out
// again (scrollTo's showLater too).
void ZpfGtkPanel::acrossChanged(GtkAdjustment *across, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (!panel->projecting_ && !panel->acrossTick_ && panel->columnsMirrored() &&
        gtk_adjustment_get_value(across) != panel->acrossTarget(across))
      panel->acrossTick_ = gtk_widget_add_tick_callback(panel->scroll_, acrossKept, data, nullptr);
  });
}

gboolean ZpfGtkPanel::acrossKept(GtkWidget *, GdkFrameClock *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    panel->acrossTick_ = 0;
    GtkAdjustment *across = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(panel->scroll_));
    if (panel->columnsMirrored() && gtk_adjustment_get_value(across) != panel->acrossTarget(across))
      gtk_adjustment_set_value(across, panel->acrossTarget(across));
    return G_SOURCE_REMOVE;
  });
}

// Scrolled: how far from the start, unless a move is due (acrossKept).
void ZpfGtkPanel::acrossScrolled(GtkAdjustment *across, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (!panel->projecting_ && !panel->acrossTick_ && panel->columnsMirrored())
      panel->fromStart_ =
          std::max(0.0, gtk_adjustment_get_upper(across) - gtk_adjustment_get_page_size(across) -
                            gtk_adjustment_get_value(across));
  });
}

// In List the plain wheel scrolls sideways, a notch a column, as Qt's and
// upstream's list; the other modes leave it to the scrolled window.
gboolean ZpfGtkPanel::wheelScrolled(GtkEventControllerScroll *wheel, double, double dy, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (panel->mode_ != ZPF_LIST_MODE_LIST || dy == 0)
      return FALSE;
    GtkAdjustment *across = gtk_scrolled_window_get_hadjustment(GTK_SCROLLED_WINDOW(panel->scroll_));
    const double step =
        gtk_event_controller_scroll_get_unit(wheel) == GDK_SCROLL_UNIT_WHEEL ? panel->cellWidth_ : 1;
    gtk_adjustment_set_value(across, gtk_adjustment_get_value(across) + dy * step);
    return TRUE;
  });
}

// ------------------------------------------------------------------ the cells

void ZpfGtkPanel::cellSetup(GtkSignalListItemFactory *, GObject *object, gpointer data) {
  zpfBarrier([&] {
    const auto &made = *static_cast<const Factory *>(data);
    auto *cell =
        new Cell{made.panel, object, made.grid, made.id, made.kind, nullptr, gtk_label_new(nullptr), nullptr};
    made.panel->cells_.push_back(cell);
    GtkLabel *label = GTK_LABEL(cell->label);
    gtk_label_set_ellipsize(label, PANGO_ELLIPSIZE_END);
    // A list's names and values are data (zpfDataLabel); the grid's names
    // keep their own lines.
    if (made.grid)
      gtk_label_set_xalign(label, 0.0f);
    else
      zpfDataLabel(label, 0.0f);
    cell->child = cell->label;
    // The Name cell and the grid's: an icon before the name, in Large Icons
    // above it, the name on two lines. Details' icon is at the theme's size;
    // the grid's at the size its cells are measured for, as Qt's (32, 16).
    if (made.id == ZPF_META_Name) {
      const bool large = made.grid && made.mode == ZPF_LIST_MODE_LARGE_ICONS;
      cell->image = gtk_image_new();
      if (made.grid)
        gtk_image_set_pixel_size(GTK_IMAGE(cell->image), large ? 32 : 16);
      cell->child = gtk_box_new(large ? GTK_ORIENTATION_VERTICAL : GTK_ORIENTATION_HORIZONTAL, 4);
      if (!made.grid)
        gtk_widget_add_css_class(cell->child, "zpf-name");
      // Tree view's indicator, a fixed width, shown in Tree view alone.
      if (!made.grid) {
        cell->branch = gtk_image_new();
        gtk_widget_set_name(cell->branch, "treeIndicator");
        gtk_image_set_pixel_size(GTK_IMAGE(cell->branch), 16);
        gtk_widget_set_size_request(cell->branch, 16, -1);
        gtk_box_append(GTK_BOX(cell->child), cell->branch);
      }
      gtk_box_append(GTK_BOX(cell->child), cell->image);
      gtk_box_append(GTK_BOX(cell->child), cell->label);
      if (large) {
        gtk_label_set_wrap(label, TRUE);
        gtk_label_set_wrap_mode(label, PANGO_WRAP_WORD_CHAR);
        gtk_label_set_lines(label, 2);
        gtk_label_set_justify(label, GTK_JUSTIFY_CENTER);
        gtk_label_set_xalign(label, 0.5f);
      }
    }
    // A press on a cell is the core's (2.3): claimed in the capture phase,
    // before the row's own gesture sees it.
    GtkGesture *click = gtk_gesture_click_new();
    cell->click = GTK_GESTURE(g_object_ref(click));
    gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(click), GDK_BUTTON_PRIMARY);
    gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(click), GTK_PHASE_CAPTURE);
    g_signal_connect(click, "pressed", G_CALLBACK(cellPressed), cell);
    g_signal_connect(click, "released", G_CALLBACK(cellReleased), cell);
    gtk_widget_add_controller(cell->child, GTK_EVENT_CONTROLLER(click));
    cell->drag = GTK_GESTURE(g_object_ref(made.panel->addDrag(cell->child, click)));
    // A drag of the items from an item's name, the click's claim of the
    // press holding it too.
    if (made.grid || made.id == ZPF_META_Name) {
      GtkDragSource *source = gtk_drag_source_new();
      cell->source = GTK_GESTURE(g_object_ref(source));
      gtk_event_controller_set_propagation_phase(GTK_EVENT_CONTROLLER(source), GTK_PHASE_CAPTURE);
      g_signal_connect(source, "prepare", G_CALLBACK(cellDragPrepared), cell);
      g_signal_connect(source, "drag-begin", G_CALLBACK(dragStarted), made.panel);
      gtk_widget_add_controller(cell->child, GTK_EVENT_CONTROLLER(source));
      gtk_gesture_group(click, GTK_GESTURE(source));
    }
    if (made.grid)
      gtk_list_item_set_child(GTK_LIST_ITEM(object), cell->child);
    else
      gtk_column_view_cell_set_child(GTK_COLUMN_VIEW_CELL(object), cell->child);
    g_object_set_data(object, "zpf-cell", cell);
  });
}

void ZpfGtkPanel::cellBind(GtkSignalListItemFactory *, GObject *object, gpointer) {
  zpfBarrier([&] {
    const auto *cell = static_cast<const Cell *>(g_object_get_data(object, "zpf-cell"));
    if (!cell)
      return;
    const ZpfGtkPanel *panel = cell->panel;
    const guint row = cell->position();
    // Sizes and the other numbers are aligned right, as upstream's list.
    if (!cell->grid && (cell->kind == ZPFM_KIND_U64 || cell->kind == ZPFM_KIND_I64))
      zpfDataLabel(GTK_LABEL(cell->label), 1.0f);
    gtk_label_set_text(GTK_LABEL(cell->label), panel->valueText(row, cell->id));
    if (cell->image) {
      GIcon *icon = panel->itemIcon(panel->itemAt(row));
      gtk_image_set_from_gicon(GTK_IMAGE(cell->image), icon);
      g_object_unref(icon);
    }
    if (cell->grid)
      gtk_widget_set_size_request(cell->child, panel->cellWidth_, panel->cellHeight_);
    // Tree view: the Name cell indented by the row's depth, after the
    // indicator of a folder that expands, its state told to assistive
    // technology (W-46).
    if (cell->branch) {
      const ZpfTreeItem tree = panel->treeRow(row);
      gtk_widget_set_visible(cell->branch, panel->treeShown_);
      gtk_widget_set_margin_start(cell->child,
                                  panel->treeShown_ ? int(std::min<int64_t>(tree.depth, 64)) * 16 : 0);
      const bool expandable = (tree.flags & ZPF_TREE_EXPANDABLE) != 0,
                 expanded = (tree.flags & ZPF_TREE_EXPANDED) != 0;
      const bool rtl = gtk_widget_get_direction(cell->child) == GTK_TEXT_DIR_RTL;
      if (!expandable)
        gtk_image_clear(GTK_IMAGE(cell->branch));
      else
        gtk_image_set_from_icon_name(GTK_IMAGE(cell->branch), expanded ? "pan-down-symbolic"
                                                              : rtl    ? "pan-start-symbolic"
                                                                       : "pan-end-symbolic");
      if (expandable)
        gtk_accessible_update_state(GTK_ACCESSIBLE(cell->child), GTK_ACCESSIBLE_STATE_EXPANDED, expanded, -1);
      else
        gtk_accessible_reset_state(GTK_ACCESSIBLE(cell->child), GTK_ACCESSIBLE_STATE_EXPANDED);
    }
    panel->look(*cell);
  });
}

void ZpfGtkPanel::cellTeardown(GtkSignalListItemFactory *, GObject *object, gpointer) {
  zpfBarrier([&] {
    auto *cell = static_cast<Cell *>(g_object_get_data(object, "zpf-cell"));
    if (!cell)
      return;
    g_object_set_data(object, "zpf-cell", nullptr);
    // A drag its gesture holds ends with the cell, whose handlers go.
    // ponytail: a cell GTK tears down during a band ends the band; upgrade
    // by handing the drag on to the list if that shows.
    if (gtk_gesture_is_active(cell->drag))
      cell->panel->dragEnd();
    auto &cells = cell->panel->cells_;
    cells.erase(std::remove(cells.begin(), cells.end(), cell), cells.end());
    // The cell's widgets, and with them its gesture, go with it.
    if (cell->grid)
      gtk_list_item_set_child(GTK_LIST_ITEM(object), nullptr);
    else
      gtk_column_view_cell_set_child(GTK_COLUMN_VIEW_CELL(object), nullptr);
    delete cell;
  });
}

// A cell's look, as Qt's ZpfRowDelegate paints it: the system's selection
// (GTK's own, from "is selected") wins over a mark's pink and a deleted
// item's red; the focus is the core's. With Full row select off, Details
// shows them on the Name cell alone.
void ZpfGtkPanel::look(const Cell &cell) const {
  const guint row = cell.position();
  bool marked = false, focused = false, deleted = false;
  const bool shown = cell.grid == gridMode();
  if (shown && folder_ && row < ZPF_GTK_ROWS(model_)->count &&
      (cell.grid || cell.id == ZPF_META_Name || options_.full_row)) {
    int64_t dotsFocused = 0, dotsSelected = 0, focus = -1;
    if (dots_ && zpf_display_parent_state(folder_, &dotsFocused, &dotsSelected) != ZPFM_OK)
      dotsFocused = 0;
    const int64_t item = itemAt(row);
    if (item < 0) {
      focused = dotsFocused != 0;
    } else {
      focused =
          !dotsFocused && ZPF_CALL(link_, folder_sel_focus)(folder_, &focus) == ZPFM_OK && focus == item;
      if (zpfm_folder_sel_contains(folder_, ZPFM_SEL_OS, item) != ZPFM_TRUE) {
        marked = zpfm_folder_sel_contains(folder_, ZPFM_SEL_MARKED, item) == ZPFM_TRUE;
        ZpfmProp prop{};
        deleted = ZPF_CALL(link_, folder_get_item_prop)(folder_, item, ZPFM_ITEM_PROP_IS_DELETED, &prop,
                                                        nullptr, 0) == ZPFM_OK &&
                  prop.kind == ZPFM_KIND_BOOL && prop.v.i64 == ZPFM_TRUE;
      }
    }
  }
  setClass(cell.child, "zpf-marked", marked);
  setClass(cell.child, "zpf-focused", focused);
  setClass(cell.child, "zpf-deleted", deleted);
}

void ZpfGtkPanel::cellPressed(GtkGestureClick *gesture, int presses, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *cell = static_cast<Cell *>(data);
    const guint position = cell->position();
    cell->x = x;
    cell->y = y;
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    // On Tree view's indicator: the folder expands or collapses, and nothing
    // is selected, as Qt's mousePressEvent. The press is kept, in the list's
    // coordinates (the change makes the rows, and with them this gesture's
    // count, again), for a double click's second, which changes nothing
    // more: the list's own handler takes that one first (paddingPressed).
    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
    if (cell->branch && gtk_widget_get_visible(cell->branch) && position != GTK_INVALID_LIST_POSITION &&
        gtk_widget_compute_point(cell->child, cell->branch, &at, &in) &&
        gtk_widget_contains(cell->branch, in.x, in.y)) {
      if (!gtk_widget_compute_point(cell->child, GTK_WIDGET(cell->panel->view_), &at, &in))
        in = at;
      if (!cell->panel->indicatorClicks_.secondPress(gesture, in.x, in.y))
        cell->panel->indicatorPressed(int64_t(position), modifiersOf(state));
      return;
    }
    cell->panel->nameHit_ = gtk_widget_compute_point(cell->child, cell->label, &at, &in) &&
                            gtk_widget_contains(cell->label, in.x, in.y);
    cell->panel->pressAt(position != GTK_INVALID_LIST_POSITION ? int64_t(position) : -1,
                         cell->grid || cell->id == ZPF_META_Name, presses, modifiersOf(state));
  });
}

// The release of the press this cell's gesture claimed: on the same row
// while it is still over the cell and has moved less than 4 pixels, as Qt's.
// Its count is not read: GTK zeroes it once a press is held past the
// double-click time.
void ZpfGtkPanel::cellReleased(GtkGestureClick *, int, double x, double y, gpointer data) {
  zpfBarrier([&] {
    const auto *cell = static_cast<const Cell *>(data);
    const guint position = cell->position();
    const bool still =
        std::abs(x - cell->x) + std::abs(y - cell->y) < 4 && gtk_widget_contains(cell->child, x, y);
    cell->panel->releaseAt(still && position != GTK_INVALID_LIST_POSITION ? int64_t(position) : -1);
  });
}

void ZpfGtkPanel::blankPressed(GtkGestureClick *gesture, int presses, double, double, gpointer panel) {
  zpfBarrier([&] {
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    static_cast<ZpfGtkPanel *>(panel)->pressAt(-1, false, presses, modifiersOf(state));
  });
}

// The Details cell whose padding holds x, y in the list's coordinates (the
// theme's and the style's: the child the cell's gestures are on stops short
// of it) when a press on the cell is on its row: as much the cell's as Qt's
// whole cell. Any other press is the cells' and the blank space's.
const ZpfGtkPanel::Cell *ZpfGtkPanel::paddingCell(double x, double y) const {
  GtkWidget *hit = gtk_widget_pick(GTK_WIDGET(view_), x, y, GTK_PICK_DEFAULT);
  for (const Cell *cell : cells_)
    if (!cell->grid && gtk_widget_get_parent(cell->child) == hit &&
        (cell->id == ZPF_META_Name || options_.full_row) && cell->position() != GTK_INVALID_LIST_POSITION)
      return cell;
  return nullptr;
}

bool ZpfGtkClicks::secondPress(GtkGestureClick *gesture, double x, double y) {
  GtkEventController *controller = GTK_EVENT_CONTROLLER(gesture);
  int interval = 400, distance = 5;
  g_object_get(gtk_widget_get_settings(gtk_event_controller_get_widget(controller)), "gtk-double-click-time",
               &interval, "gtk-double-click-distance", &distance, nullptr);
  // The event's time in milliseconds; a press that comes with none
  // (GDK_CURRENT_TIME) is now's.
  guint32 time = gtk_event_controller_get_current_event_time(controller);
  if (time == GDK_CURRENT_TIME)
    time = guint32(g_get_monotonic_time() / 1000);
  const bool second = known_ && time - time_ < guint32(std::max(interval, 0)) &&
                      std::abs(x - x_) < distance && std::abs(y - y_) < distance;
  known_ = !second;
  time_ = time;
  x_ = x;
  y_ = y;
  return second;
}

// ponytail: the second press of a double click told by GTK's time and distance
// settings from the last press here (ZpfGtkClicks), since this gesture's own
// count restarts at each press (GTK 4.14 on X11, under real input). Upgrade to
// its count if that is ever found to hold. Any other press on the list (a
// cell's, blank space's) comes here first and ends a double click begun here,
// so that one is never made of presses on two items.
void ZpfGtkPanel::paddingPressed(GtkGestureClick *gesture, int, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    // A double click's second press, its first on a Tree view indicator,
    // changes nothing more, as Qt's mouseDoubleClickEvent. It is taken here,
    // before GTK gives it to the cell now under the pointer, which would
    // expand or collapse again, or, while GTK has not found that cell among
    // the rows the first press made again, to the blank space, which would
    // deselect.
    if (panel->indicatorClicks_.secondPress(gesture, x, y)) {
      gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
      panel->paddingClicks_.forget();
      return;
    }
    panel->indicatorClicks_.forget();
    const Cell *cell = panel->paddingCell(x, y);
    gtk_gesture_set_state(GTK_GESTURE(gesture),
                          cell ? GTK_EVENT_SEQUENCE_CLAIMED : GTK_EVENT_SEQUENCE_DENIED);
    if (!cell) {
      panel->paddingClicks_.forget();
      return;
    }
    const bool second = panel->paddingClicks_.secondPress(gesture, x, y);
    panel->paddingX_ = x;
    panel->paddingY_ = y;
    const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    panel->pressAt(int64_t(cell->position()), cell->id == ZPF_META_Name, second ? 2 : 1, modifiersOf(state));
  });
}

// As cellReleased, for that press.
void ZpfGtkPanel::paddingReleased(GtkGestureClick *, int, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    const bool still = std::abs(x - panel->paddingX_) + std::abs(y - panel->paddingY_) < 4;
    const Cell *cell = still ? panel->paddingCell(x, y) : nullptr;
    panel->releaseAt(cell ? int64_t(cell->position()) : -1);
  });
}

void ZpfGtkPanel::pressAt(int64_t row, bool nameCell, int presses, int64_t modifiers) {
  if (!nameCell && !options_.full_row)
    row = -1;
  int wait = 400;
  g_object_get(gtk_widget_get_settings(box_), "gtk-double-click-time", &wait, nullptr);
  GtkRoot *root = gtk_widget_get_root(scroll_);
  GtkWidget *focused = root ? gtk_root_get_focus(root) : nullptr;
  const bool onName = std::exchange(nameHit_, false) && focused &&
                      (focused == scroll_ || gtk_widget_is_ancestor(focused, scroll_)) &&
                      g_get_monotonic_time() - focusedAt_ > gint64(wait) * 1000;
  dropNameClick();
  gtk_widget_grab_focus(list());
  pressed_ = -1;
  endBand();
  const int64_t deferred = deferred_;
  deferred_ = -1;
  // With Single click on, a double click's second press does nothing, as
  // Qt's: the gesture's second press, or any press until GTK's double-click
  // time has passed since an item opened on a release (the open can make the
  // cells again, which starts their count afresh).
  // ponytail: by time alone, not the distance Qt's double click also needs.
  if (options_.single_click && (presses == 2 || g_get_monotonic_time() < quiet_))
    return;
  if (presses == 2 && row >= 0) {
    // The first press, still the release's: the core's first.
    if (deferred == row)
      press(row, 0);
    openNow();
    return;
  }
  // A drag from a selected item's name drags the selection: the press is
  // the release's, as Qt's deferred press.
  if (presses == 1 && !modifiers && nameCell && row >= 0 && itemAt(guint(row)) >= 0 &&
      zpfm_folder_sel_contains(folder_, ZPFM_SEL_OS, itemAt(guint(row))) == ZPFM_TRUE) {
    deferred_ = row;
    int64_t focus = -1, selected = 0;
    nameClick_ = onName && !options_.single_click &&
                 ZPF_CALL(link_, folder_sel_focus)(folder_, &focus) == ZPFM_OK &&
                 focus == itemAt(guint(row)) &&
                 zpfm_folder_sel_count(folder_, ZPFM_SEL_OS, &selected) == ZPFM_OK && selected == 1;
    return;
  }
  if (press(row, modifiers) == ZPFM_OK && !modifiers)
    pressed_ = row;
  // Off an item a drag selects a group of rows, as upstream's list view
  // (none in alternative selection mode, a single-selection list).
  if (row < 0 && !options_.alternative && ZPF_GTK_ROWS(model_)->count > 0) {
    bandArmed_ = true;
    bandModifiers_ = modifiers;
  }
}

// ------------------------------------------------------------------ the band

// A drag gesture for the band on the widget of a click, grouped with it, so
// that the click's claim of the press holds the drag too.
GtkGesture *ZpfGtkPanel::addDrag(GtkWidget *on, GtkGesture *click) {
  GtkGesture *drag = gtk_gesture_drag_new();
  gtk_gesture_single_set_button(GTK_GESTURE_SINGLE(drag), GDK_BUTTON_PRIMARY);
  gtk_event_controller_set_propagation_phase(
      GTK_EVENT_CONTROLLER(drag), gtk_event_controller_get_propagation_phase(GTK_EVENT_CONTROLLER(click)));
  g_signal_connect(drag, "drag-begin", G_CALLBACK(dragBegun), this);
  g_signal_connect(drag, "drag-update", G_CALLBACK(dragUpdated), this);
  g_signal_connect(drag, "drag-end", G_CALLBACK(dragEnded), this);
  gtk_widget_add_controller(on, GTK_EVENT_CONTROLLER(drag));
  gtk_gesture_group(click, drag);
  return drag;
}

void ZpfGtkPanel::dragBegun(GtkGestureDrag *gesture, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in = at;
    if (!gtk_widget_compute_point(gtk_event_controller_get_widget(GTK_EVENT_CONTROLLER(gesture)),
                                  panel->list(), &at, &in))
      in = at;
    panel->dragBegin(in.x, in.y);
  });
}

void ZpfGtkPanel::dragUpdated(GtkGestureDrag *, double dx, double dy, gpointer panel) {
  zpfBarrier([&] { static_cast<ZpfGtkPanel *>(panel)->dragTo(dx, dy); });
}

void ZpfGtkPanel::dragEnded(GtkGestureDrag *, double, double, gpointer panel) {
  zpfBarrier([&] { static_cast<ZpfGtkPanel *>(panel)->dragEnd(); });
}

void ZpfGtkPanel::dragBegin(double x, double y) {
  dragFrom_ = GRAPHENE_POINT_INIT(float(x), float(y));
  bandOrigin_ = inContent(x, y);
}

// A point of the list in its content: the scrolled distance added, measured
// from the edge GTK measures that scroll from. Right to left GTK's grid lays
// its rows out mirrored and measures its scroll from the right edge; Details'
// and Tree view's column view measures its own from the left whatever the
// direction (columnsMirrored), so taken from the right there a band's origin
// moved the wrong way as the view scrolled sideways.
graphene_point_t ZpfGtkPanel::inContent(double x, double y) const {
  GtkScrolledWindow *scrolled = GTK_SCROLLED_WINDOW(scroll_);
  const bool rtl = gridMode() && gtk_widget_get_direction(list()) == GTK_TEXT_DIR_RTL;
  const double across = rtl ? gtk_widget_get_width(list()) - x : x;
  return GRAPHENE_POINT_INIT(
      float(across + gtk_adjustment_get_value(gtk_scrolled_window_get_hadjustment(scrolled))),
      float(y + gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(scrolled))));
}

// The rows' part of the list shown, in its coordinates, as Qt's viewport:
// in Details the column view's own list, below its header (GTK names no
// call for it: the view's child list), in the other modes the whole grid.
graphene_rect_t ZpfGtkPanel::rowsArea() const {
  graphene_rect_t area =
      GRAPHENE_RECT_INIT(0, 0, float(gtk_widget_get_width(list())), float(gtk_widget_get_height(list())));
  for (GtkWidget *child = gridMode() ? nullptr : gtk_widget_get_first_child(list()); child;
       child = gtk_widget_get_next_sibling(child)) {
    graphene_rect_t bounds;
    if (GTK_IS_LIST_VIEW(child) && gtk_widget_compute_bounds(child, list(), &bounds))
      return bounds;
  }
  return area;
}

// The display rows a band covers (the content's rectangle), worked out over
// the whole content as Qt's bandRows, whether GTK has made a row's cells or
// not: from the rows' place, measured on the cells GTK shows (it says no
// pitch of its own). In Details the rows whose Name cell it touches, as
// the list view's items are their labels with Full row select off, and with
// it on the rows across its height; in the other modes the cells it
// touches, the lines' pitch measured and the cells across a line GTK's
// share of the list (its width, in List its height, over the rows per line).
std::vector<int64_t> ZpfGtkPanel::bandRows(const graphene_rect_t &band) const {
  std::vector<int64_t> rows;
  const int64_t count = ZPF_GTK_ROWS(model_)->count;
  const bool grid = gridMode(), sideways = mode_ == ZPF_LIST_MODE_LIST;
  const int64_t stride = grid ? std::max<int64_t>(1, stride_) : 1;
  // A cell's place in the content: the cell itself (Details' Name column's
  // cell, a grid's item), not its contents; only the cells GTK shows, which
  // are mapped (it keeps those of about 200 rows around them, unmapped,
  // where it last put them).
  const graphene_rect_t view = rowsArea();
  graphene_rect_t firstAt{}, lastAt{};
  int64_t first = -1, last = -1;
  for (const Cell *cell : cells_) {
    graphene_rect_t bounds, shown;
    const int64_t row = cell->position();
    GtkWidget *outer = gtk_widget_get_parent(cell->child);
    if (cell->grid != grid || (!grid && cell->id != ZPF_META_Name) || row >= count ||
        !gtk_widget_get_mapped(outer) || !gtk_widget_compute_bounds(outer, list(), &bounds) ||
        bounds.size.height <= 0 || !graphene_rect_intersection(&bounds, &view, &shown))
      continue;
    const graphene_point_t a = inContent(bounds.origin.x, bounds.origin.y),
                           b = inContent(bounds.origin.x + bounds.size.width,
                                         bounds.origin.y + bounds.size.height);
    graphene_rect_t at;
    graphene_rect_init(&at, std::min(a.x, b.x), std::min(a.y, b.y), std::abs(b.x - a.x), std::abs(b.y - a.y));
    if (first < 0 || row / stride < first / stride) {
      first = row;
      firstAt = at;
    }
    if (last < 0 || row / stride > last / stride) {
      last = row;
      lastAt = at;
    }
  }
  if (first < 0)
    return rows;
  // Along the lines (Details' rows): where line 0 begins and the pitch.
  const auto along = [&](const graphene_rect_t &r) {
    return sideways ? r.origin.x : r.origin.y;
  };
  const auto length = [&](const graphene_rect_t &r) {
    return sideways ? r.size.width : r.size.height;
  };
  const int64_t firstLine = first / stride, lastLine = last / stride;
  const double pitch = lastLine > firstLine ? (along(lastAt) - along(firstAt)) / double(lastLine - firstLine)
                                            : double(length(firstAt));
  const double origin = along(firstAt) - double(firstLine) * pitch;
  const double from = along(band), to = from + length(band);
  if (pitch <= 0 || to < origin)
    return rows;
  const int64_t lines = (count + stride - 1) / stride;
  const int64_t line0 = std::max<int64_t>(0, int64_t(std::floor((from - origin) / pitch))),
                line1 = std::min<int64_t>(lines - 1, int64_t(std::floor((to - origin) / pitch)));
  if (!grid) {
    if (!options_.full_row && (band.origin.x > firstAt.origin.x + firstAt.size.width ||
                               band.origin.x + band.size.width < firstAt.origin.x))
      return rows;
    for (int64_t row = line0; row <= line1; ++row)
      rows.push_back(row);
    return rows;
  }
  // Across a line: the cells GTK shares the list's breadth out to.
  const auto across = [&](const graphene_rect_t &r) {
    return sideways ? r.origin.y : r.origin.x;
  };
  const auto breadth = [&](const graphene_rect_t &r) {
    return sideways ? r.size.height : r.size.width;
  };
  const double share =
      (sideways ? gtk_widget_get_height(list()) : gtk_widget_get_width(list())) / double(stride);
  const double start = across(firstAt) - double(first % stride) * share;
  const double near = across(band), far = near + breadth(band);
  if (share <= 0 || far < start)
    return rows;
  const int64_t place0 = std::max<int64_t>(0, int64_t(std::floor((near - start) / share))),
                place1 = std::min<int64_t>(stride - 1, int64_t(std::floor((far - start) / share)));
  for (int64_t line = line0; line <= line1; ++line)
    for (int64_t place = place0; place <= place1; ++place)
      if (line * stride + place < count)
        rows.push_back(line * stride + place);
  return rows;
}

void ZpfGtkPanel::dragTo(double dx, double dy) {
  if (!bandArmed_ || !folder_)
    return;
  const auto failed = [&](int64_t why) {
    endBand();
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(why).c_str()));
  };
  if (!banding_) {
    if (!gtk_drag_check_threshold(list(), 0, 0, int(dx), int(dy)))
      return;
    if (const int64_t r = zpf_display_band(folder_, ZPF_BAND_BEGIN, nullptr, 0, bandModifiers_); r != ZPFM_OK)
      return failed(r);
    banding_ = true;
    gtk_widget_set_visible(band_, TRUE);
    // Past the rows' edge the list scrolls, as Qt's and the list view.
    bandScroll_ = g_timeout_add(50, bandScrolled, this);
    bandStepped_ = false;
  }
  dragAt_ = GRAPHENE_POINT_INIT(float(dx), float(dy));
  const graphene_point_t at = inContent(dragFrom_.x + dx, dragFrom_.y + dy);
  graphene_rect_t band;
  graphene_rect_init(&band, std::min(bandOrigin_.x, at.x), std::min(bandOrigin_.y, at.y),
                     std::abs(at.x - bandOrigin_.x), std::abs(at.y - bandOrigin_.y));
  const std::vector<int64_t> rows = bandRows(band);
  if (const int64_t r =
          zpf_display_band(folder_, ZPF_BAND_MOVE, rows.data(), int64_t(rows.size()), bandModifiers_);
      r != ZPFM_OK)
    return failed(r);
  marksChanged(-1);
  // Shown in the list's coordinates, within the rows' area (below Details'
  // header, as Qt's viewport), over the overlay.
  GtkScrolledWindow *scrolled = GTK_SCROLLED_WINDOW(scroll_);
  const double h = gtk_adjustment_get_value(gtk_scrolled_window_get_hadjustment(scrolled)),
               v = gtk_adjustment_get_value(gtk_scrolled_window_get_vadjustment(scrolled));
  const double width = gtk_widget_get_width(list());
  const graphene_rect_t area = rowsArea();
  // From the right edge as inContent measures it: the grid's, right to left.
  const bool rtl = gridMode() && gtk_widget_get_direction(list()) == GTK_TEXT_DIR_RTL;
  const auto shownX = [&](double x) {
    return std::clamp(rtl ? width - (x - h) : x - h, double(area.origin.x),
                      double(area.origin.x + area.size.width));
  };
  const auto shownY = [&](double y) {
    return std::clamp(y - v, double(area.origin.y), double(area.origin.y + area.size.height));
  };
  const double x0 = std::min(shownX(band.origin.x), shownX(band.origin.x + band.size.width)),
               x1 = std::max(shownX(band.origin.x), shownX(band.origin.x + band.size.width)),
               y0 = shownY(band.origin.y), y1 = shownY(band.origin.y + band.size.height);
  graphene_point_t corner = GRAPHENE_POINT_INIT(float(x0), float(y0)), placed = corner;
  if (!gtk_widget_compute_point(list(), gtk_widget_get_parent(band_), &corner, &placed))
    placed = corner;
  // Its start margin is from the right right to left.
  const double start = gtk_widget_get_direction(band_) == GTK_TEXT_DIR_RTL
                           ? gtk_widget_get_width(gtk_widget_get_parent(band_)) - placed.x - (x1 - x0)
                           : placed.x;
  gtk_widget_set_margin_start(band_, int(std::max(0.0, start)));
  gtk_widget_set_margin_top(band_, int(placed.y));
  gtk_widget_set_size_request(band_, int(x1 - x0), int(y1 - y0));
}

// Every 50 ms while a band is dragged, as Qt's timer: with the pointer past
// the rows' edge (down them; in List across them) the list scrolls one step
// of its own, and the band moves again. It moves at the next tick, once GTK
// has laid the rows out where the step put them (GTK lays them out at its
// next frame), so that they are measured there.
gboolean ZpfGtkPanel::bandScrolled(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    panel->scrollBand();
    return G_SOURCE_CONTINUE;
  });
}

void ZpfGtkPanel::scrollBand() {
  if (bandStepped_) {
    bandStepped_ = false;
    dragTo(dragAt_.x, dragAt_.y);
    if (!banding_)
      return;
  }
  const bool sideways = mode_ == ZPF_LIST_MODE_LIST;
  const graphene_rect_t area = rowsArea();
  double at = sideways ? dragFrom_.x + dragAt_.x : dragFrom_.y + dragAt_.y;
  // Right to left the row's start is the right edge.
  if (sideways && gtk_widget_get_direction(list()) == GTK_TEXT_DIR_RTL)
    at = gtk_widget_get_width(list()) - at;
  const double near = sideways ? area.origin.x : area.origin.y,
               far = near + (sideways ? area.size.width : area.size.height);
  const int step = at < near ? -1 : at > far ? 1 : 0;
  GtkScrolledWindow *scrolled = GTK_SCROLLED_WINDOW(scroll_);
  GtkAdjustment *bar = sideways ? gtk_scrolled_window_get_hadjustment(scrolled)
                                : gtk_scrolled_window_get_vadjustment(scrolled);
  const double value = gtk_adjustment_get_value(bar),
               next = std::clamp(value + step * std::max(1.0, gtk_adjustment_get_step_increment(bar)),
                                 gtk_adjustment_get_lower(bar),
                                 gtk_adjustment_get_upper(bar) - gtk_adjustment_get_page_size(bar));
  if (step && next != value) {
    gtk_adjustment_set_value(bar, next);
    bandStepped_ = true;
  }
}

void ZpfGtkPanel::dragEnd() {
  endBand();
}

// The band ends: the core's selection stays as it left it (END only clears
// its band, never failing on a folder).
void ZpfGtkPanel::endBand() {
  bandArmed_ = false;
  if (!banding_)
    return;
  banding_ = false;
  if (bandScroll_)
    g_source_remove(bandScroll_);
  bandScroll_ = 0;
  if (folder_)
    zpf_display_band(folder_, ZPF_BAND_END, nullptr, 0, 0);
  gtk_widget_set_visible(band_, FALSE);
}

void ZpfGtkPanel::releaseAt(int64_t row) {
  if (deferred_ >= 0) {
    const int64_t at = deferred_;
    deferred_ = -1;
    const bool named = std::exchange(nameClick_, false) && row == at;
    if (press(at, 0) == ZPFM_OK)
      pressed_ = at;
    if (named) {
      int wait = 400;
      g_object_get(gtk_widget_get_settings(box_), "gtk-double-click-time", &wait, nullptr);
      nameTimer_ = g_timeout_add(guint(wait), [](gpointer data) -> gboolean {
        return zpfBarrier([&]() -> gboolean {
          auto *panel = static_cast<ZpfGtkPanel *>(data);
          panel->nameTimer_ = 0;
          if (panel->nameClicked)
            panel->nameClicked();
          return G_SOURCE_REMOVE;
        });
      }, this);
    }
  }
  const int64_t pressed = pressed_;
  pressed_ = -1;
  if (!options_.single_click || pressed < 0 || row != pressed)
    return;
  int interval = 400;
  g_object_get(gtk_widget_get_settings(box_), "gtk-double-click-time", &interval, nullptr);
  quiet_ = g_get_monotonic_time() + gint64(interval) * 1000;
  openNow();
}

// Open as the window runs it (openRow: the menu's Open, refused as its key
// says it), or the panel's own without a window.
void ZpfGtkPanel::openNow() {
  if (openRow) {
    openRow();
    return;
  }
  std::string error, title;
  if (!open(&error, &title) && !error.empty())
    zpfBox(GTK_WINDOW(gtk_widget_get_root(box_)), title, error);
}

void ZpfGtkPanel::secondaryPressed(GtkGestureClick *gesture, int, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    gtk_gesture_set_state(GTK_GESTURE(gesture), GTK_EVENT_SEQUENCE_CLAIMED);
    panel->menuPending_ = true;
    panel->dropNameClick();
    panel->endNameEdit(true, true);
    // The menu and a right drag act on the item under the pointer.
    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
    if (gtk_widget_compute_point(panel->scroll_, panel->list(), &at, &in))
      panel->press(panel->rowAt(in.x, in.y), 0, true);
  });
}

void ZpfGtkPanel::secondaryReleased(GtkGestureClick *gesture, int, double x, double y, gpointer data) {
  zpfBarrier([&] {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    if (!panel->menuPending_)
      return;
    const auto state = gtk_event_controller_get_current_event_state(GTK_EVENT_CONTROLLER(gesture));
    panel->contextAt(x, y, (state & GDK_SHIFT_MASK) != 0);
  });
}

GdkContentProvider *ZpfGtkPanel::cellDragPrepared(GtkDragSource *source, double x, double y, gpointer data) {
  return zpfBarrier([&]() -> GdkContentProvider * {
    auto *cell = static_cast<Cell *>(data);
    const guint position = cell->position();
    // An item's name: not "..", nor Tree view's indicator, which its press
    // takes.
    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
    if (position == GTK_INVALID_LIST_POSITION || cell->panel->itemAt(position) < 0 ||
        (cell->branch && gtk_widget_get_visible(cell->branch) &&
         gtk_widget_compute_point(cell->child, cell->branch, &at, &in) &&
         gtk_widget_contains(cell->branch, in.x, in.y)))
      return nullptr;
    return cell->panel->dragFrom(source, false);
  });
}

// Upstream starts a drag with the right button from a folder on disk only
// ("why we don't allow drag with rightButton from archive?"), from a row. A
// provider that cannot be read starts it, and the drag says why.
GdkContentProvider *ZpfGtkPanel::secondaryDragPrepared(GtkDragSource *source, double x, double y,
                                                       gpointer data) {
  return zpfBarrier([&]() -> GdkContentProvider * {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    graphene_point_t at = GRAPHENE_POINT_INIT(float(x), float(y)), in{};
    int64_t provider = ZPFM_OK;
    if ((panel->providerKind(&provider) != ZPFM_PROVIDER_FS && provider == ZPFM_OK) ||
        !gtk_widget_compute_point(panel->scroll_, panel->list(), &at, &in) || panel->rowAt(in.x, in.y) < 0)
      return nullptr;
    return panel->dragFrom(source, true);
  });
}

void ZpfGtkPanel::dragStarted(GtkDragSource *, GdkDrag *drag, gpointer panel) {
  zpfBarrier([&] { zpfDragBegun(static_cast<ZpfGtkPanel *>(panel), drag); });
}

// The drag's content and the actions it offers; a drag that starts takes the
// press, which is then no click.
GdkContentProvider *ZpfGtkPanel::dragFrom(GtkDragSource *source, bool right) {
  GdkDragAction actions = GdkDragAction(0);
  GdkContentProvider *content = zpfDragContent(this, right, &actions);
  gtk_drag_source_set_actions(source, actions);
  if (content) {
    deferred_ = pressed_ = -1;
    menuPending_ = nameClick_ = false;
  }
  return content;
}

int64_t ZpfGtkPanel::rowAt(double x, double y) const {
  const graphene_rect_t area = rowsArea();
  const graphene_point_t point = GRAPHENE_POINT_INIT(float(x), float(y));
  if (!folder_ || !graphene_rect_contains_point(&area, &point))
    return -1;
  const graphene_point_t at = inContent(x, y);
  const graphene_rect_t probe = GRAPHENE_RECT_INIT(at.x, at.y, 1, 1);
  const std::vector<int64_t> rows = bandRows(probe);
  return rows.empty() ? -1 : rows.front();
}

void ZpfGtkPanel::contextAt(double x, double y, bool shift) {
  menuPending_ = false;
  gtk_widget_grab_focus(list());
  if (contextMenu)
    contextMenu(x, y, false, shift);
}

gboolean ZpfGtkPanel::keyPressed(GtkEventControllerKey *, guint keyval, guint keycode, GdkModifierType state,
                                 gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    panel->dropNameClick();
    const int64_t modifiers = modifiersOf(state);
    int64_t key = 0;
    // A key pressed with no Ctrl held: the right-hand one is not, whatever
    // release the list did not see (one that came as the focus moved).
    if (!(state & GDK_CONTROL_MASK))
      panel->rightControl_ = false;
    // The right-hand Ctrl with a top-row digit: a bookmark, Shift to keep it
    // (W-22), by its key code (X key codes 10 to 19) whatever the layout and
    // Shift give, as upstream's virtual keys '0' to '9' and Qt's listKey.
    if (panel->rightControl_ && (state & GDK_CONTROL_MASK) && !(state & GDK_ALT_MASK) && panel->bookmarkKey) {
      const int digit = keycode >= 10 && keycode <= 19 ? (keycode == 19 ? 0 : int(keycode) - 9)
                        : keycode == 0 && keyval >= GDK_KEY_0 && keyval <= GDK_KEY_9 ? int(keyval - GDK_KEY_0)
                                                                                     : -1;
      if (digit >= 0) {
        panel->bookmarkKey(digit, (state & GDK_SHIFT_MASK) != 0);
        return TRUE;
      }
    }
    switch (keyval) {
    // Which Ctrl is held, for the right-hand Ctrl's digits (W-22).
    case GDK_KEY_Control_R:
      panel->rightControl_ = true;
      return TRUE;
    case GDK_KEY_Return:
    case GDK_KEY_KP_Enter:
    case GDK_KEY_ISO_Enter:
      if (!modifiers)
        panel->openNow();
      return TRUE;
    case GDK_KEY_Up:
    case GDK_KEY_KP_Up:
      key = ZPF_KEY_UP;
      break;
    case GDK_KEY_Down:
    case GDK_KEY_KP_Down:
      key = ZPF_KEY_DOWN;
      break;
    case GDK_KEY_Left:
    case GDK_KEY_KP_Left:
      key = ZPF_KEY_LEFT;
      break;
    case GDK_KEY_Right:
    case GDK_KEY_KP_Right:
      key = ZPF_KEY_RIGHT;
      break;
    case GDK_KEY_Home:
    case GDK_KEY_KP_Home:
      key = ZPF_KEY_HOME;
      break;
    case GDK_KEY_End:
    case GDK_KEY_KP_End:
      key = ZPF_KEY_END;
      break;
    case GDK_KEY_Page_Up:
    case GDK_KEY_KP_Page_Up:
      key = ZPF_KEY_PAGE_UP;
      break;
    case GDK_KEY_Page_Down:
    case GDK_KEY_KP_Page_Down:
      key = ZPF_KEY_PAGE_DOWN;
      break;
    case GDK_KEY_space:
      key = ZPF_KEY_SPACE;
      break;
    case GDK_KEY_Insert:
    case GDK_KEY_KP_Insert:
      key = ZPF_KEY_INSERT;
      break;
    // Shift itself going down ends alternative selection mode's run
    // (upstream's VK_SHIFT).
    case GDK_KEY_Shift_L:
    case GDK_KEY_Shift_R:
      if (panel->options_.alternative)
        key = ZPF_KEY_SHIFT_PRESSED;
      break;
    default:
      break;
    }
    if (key)
      panel->key(key, modifiers);
    // Every key that reaches the list is claimed, so that the list's own
    // bindings never act behind the core (Qt's ZpfFolderView::keyPressEvent).
    return TRUE;
  });
}

void ZpfGtkPanel::keyReleased(GtkEventControllerKey *, guint keyval, guint, GdkModifierType, gpointer data) {
  zpfBarrier([&] {
    if (keyval == GDK_KEY_Control_R)
      static_cast<ZpfGtkPanel *>(data)->rightControl_ = false;
  });
}

int64_t ZpfGtkPanel::press(int64_t row, int64_t modifiers, bool right) {
  if (!folder_)
    return ZPFM_ERR_INVALID_ARG;
  const int64_t r = right ? zpf_display_right_press(folder_, row, options_.alternative)
                          : zpf_display_press(folder_, row, modifiers, options_.alternative);
  if (r == ZPFM_OK)
    marksChanged(-1);
  else
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(r).c_str()));
  return r;
}

int64_t ZpfGtkPanel::key(int64_t key, int64_t modifiers) {
  if (!folder_)
    return ZPFM_ERR_INVALID_ARG;
  // What the list shows: in Details the fully visible rows, from the
  // vertical adjustment over the rows' height; in the other modes a page and
  // the rows per line or column, as the grid is pinned to them.
  // ponytail: Details' row height is the adjustment's upper bound over the
  // rows, so PageUp and PageDown can land a row off should GTK count the
  // header in it; upgrade by measuring a bound row.
  const guint rows = ZPF_GTK_ROWS(model_)->count;
  ZpfListGeometry geometry{sizeof geometry,
                           mode_,
                           0,
                           rows ? int64_t(rows) - 1 : 0,
                           page(),
                           stride_,
                           gtk_widget_get_direction(list()) == GTK_TEXT_DIR_RTL ? 1 : 0,
                           options_.alternative};
  if (!gridMode()) {
    GtkAdjustment *v = gtk_scrolled_window_get_vadjustment(GTK_SCROLLED_WINDOW(scroll_));
    const double height = rows ? gtk_adjustment_get_upper(v) / rows : 0;
    if (height > 0) {
      const double top = gtk_adjustment_get_value(v), visible = gtk_adjustment_get_page_size(v);
      geometry.first = int64_t((top + height - 1) / height);
      geometry.last = std::max(geometry.first, int64_t((top + visible) / height) - 1);
      geometry.last = std::min(geometry.last, int64_t(rows) - 1);
    }
  }
  int64_t show = -1;
  // In Tree view Right and Left expand and collapse, go in and up
  // (zpf_tree_key), listing a folder as an expansion does.
  const bool branch = treeShown_ && (key == ZPF_KEY_LEFT || key == ZPF_KEY_RIGHT);
  int64_t r = ZPFM_OK;
  if (branch) {
    const int64_t first = std::max<int64_t>(focusRow(), 0);
    int64_t focus = -1;
    ZPF_CALL(link_, folder_sel_focus)(folder_, &focus);
    // The folder's name, which its window and a failure say: one that cannot
    // be read stops the key, said as a key that cannot move the focus is.
    std::string name;
    if (focus >= 0)
      r = itemName(focus, &name);
    if (r != ZPFM_OK)
      actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(r).c_str()));
    else
      r = runTree(name, [&](int64_t (*cancel)(void *), void *opaque) {
        return zpf_tree_key(tree_, folder_, key, modifiers, &geometry, &show, cancel, opaque);
      });
    if (r == ZPFM_OK)
      treeChanged(first);
  } else {
    r = zpf_display_key(folder_, key, modifiers, &geometry, &show);
  }
  if (r == ZPFM_OK)
    marksChanged(show);
  else if (r != ZPFM_ERR_NOT_SUPPORTED && !branch)
    actionFailed(zpfFrontendText(ZPF_FRONTEND_TEXT_MOVE_FOCUS, zpfEngineError(r).c_str()));
  if (r == ZPFM_OK && branch)
    rebuildWatches();
  return r;
}

// The display row the core focuses, -1 for none.
int64_t ZpfGtkPanel::focusRow(int64_t *result) const {
  int64_t focused = 0, selected = 0, item = -1;
  if (result)
    *result = ZPFM_OK;
  if (!folder_)
    return -1;
  if (dots_ && zpf_display_parent_state(folder_, &focused, &selected) == ZPFM_OK && focused)
    return 0;
  const int64_t read = ZPF_CALL(link_, folder_sel_focus)(folder_, &item);
  if (result)
    *result = read;
  if (read != ZPFM_OK || item < 0)
    return -1;
  for (guint row = dots_ ? 1 : 0; row < ZPF_GTK_ROWS(model_)->count; ++row)
    if (itemAt(row) == item)
      return row;
  return -1;
}

// The core's marks changed: GTK draws them again, the cells' looks follow,
// its focus follows the row the core shows (never GTK_LIST_SCROLL_SELECT,
// which would select through the model), and the status line says them.
void ZpfGtkPanel::marksChanged(int64_t showRow) {
  const guint rows = ZPF_GTK_ROWS(model_)->count;
  // ponytail: every row is said changed, which redraws only the bound ones;
  // upgrade by diffing the marks if a profile ever shows it.
  if (rows)
    gtk_selection_model_selection_changed(GTK_SELECTION_MODEL(model_), 0, rows);
  for (const Cell *cell : cells_)
    look(*cell);
  if (showRow >= 0 && guint(showRow) < rows) {
    // GTK's focus follows only while the list has it: a panel listed while
    // the other has the focus (Alt+Up, the start) does not take it.
    GtkRoot *root = gtk_widget_get_root(scroll_);
    GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
    const GtkListScrollFlags follow = !focus || focus == scroll_ || gtk_widget_is_ancestor(focus, scroll_)
                                          ? GTK_LIST_SCROLL_FOCUS
                                          : GTK_LIST_SCROLL_NONE;
    scrollTo(guint(showRow), follow);
  }
  actionWarning_.clear();
  refreshStatus();
  if (changed)
    changed();
}

// GTK's scroll to row. GTK 4.14 leaves a list that has no size yet (its
// window not drawn yet, a panel not shown yet) at the top: the alignment it
// keeps for the row divides by the page of 0. The row is then scrolled to
// again at the frame after the list gets its size (viewportChanged).
// ponytail: that first frame shows the list's top; upgrade by scrolling in
// the layout that gives the size, should GTK take a scroll there.
void ZpfGtkPanel::scrollTo(guint row, GtkListScrollFlags flags) {
  if (!gridMode())
    gtk_column_view_scroll_to(view_, row, nullptr, flags, nullptr);
  else
    gtk_grid_view_scroll_to(grid_, row, flags, nullptr);
  showLater_ = hasPage(scroll_) ? -1 : int64_t(row);
}

// GTK 4.14 drops the widget of a row it lists no more, the focused row's
// too, and at its next frame moves the window's focus on from it
// (gtkwindow.c's maybe_unset_focus_and_default): to the window's first
// focusable widget, the left panel's path box, its text selected, when the
// window is inactive (measured under Xvfb with no window manager).
// Upstream's list keeps the keyboard as its rows change (RefreshListCtrl):
// the list takes it back at once, which ends GTK's move.
void ZpfGtkPanel::rowsChanged(guint from, guint removed, guint added) {
  dropNameClick();
  endNameEdit(false, true);
  GtkRoot *root = gtk_widget_get_root(scroll_);
  const auto keyed = [&] {
    GtkWidget *focus = root ? gtk_root_get_focus(root) : nullptr;
    return focus && (focus == scroll_ || gtk_widget_is_ancestor(focus, scroll_));
  };
  const bool had = keyed();
  g_list_model_items_changed(G_LIST_MODEL(model_), from, removed, added);
  if (had && !keyed())
    gtk_widget_grab_focus(list());
}

// ----------------------------------------------------- the name edited in place

void ZpfGtkPanel::dropNameClick() {
  nameClick_ = false;
  if (nameTimer_)
    g_source_remove(nameTimer_);
  nameTimer_ = 0;
}

void ZpfGtkPanel::editName(const char *name, std::function<void(const std::string &)> done) {
  dropNameClick();
  endNameEdit(false, false);
  // Rename's item: the focused one, or with none the one operated (the
  // gate's rule).
  int64_t focus = -1;
  if (!folder_ || ZPF_CALL(link_, folder_sel_focus)(folder_, &focus) != ZPFM_OK)
    return;
  nameRow_ = -1;
  for (guint row = dots_ ? 1 : 0; row < ZPF_GTK_ROWS(model_)->count && nameRow_ < 0; ++row)
    if (focus >= 0 ? itemAt(row) == focus
                   : zpfm_folder_sel_contains(folder_, ZPFM_SEL_OPERATED, itemAt(row)) == ZPFM_TRUE)
      nameRow_ = row;
  if (nameRow_ < 0)
    return;
  nameDone_ = std::move(done);
  nameEdit_ = gtk_entry_new();
  gtk_widget_set_name(nameEdit_, "nameEdit");
  gtk_widget_add_css_class(nameEdit_, "zpf-name-edit");
  gtk_accessible_update_property(GTK_ACCESSIBLE(nameEdit_), GTK_ACCESSIBLE_PROPERTY_LABEL,
                                 zpfTr("Name").c_str(), -1);
  gtk_editable_set_text(GTK_EDITABLE(nameEdit_), name);
  nameShown_ = gtk_editable_get_text(GTK_EDITABLE(nameEdit_));
  gtk_editable_set_width_chars(GTK_EDITABLE(nameEdit_), 1);
  gtk_editable_set_max_width_chars(GTK_EDITABLE(nameEdit_), 1);
  gtk_widget_set_halign(nameEdit_, GTK_ALIGN_START);
  gtk_widget_set_valign(nameEdit_, GTK_ALIGN_START);
  if (mode_ == ZPF_LIST_MODE_LARGE_ICONS)
    gtk_editable_set_alignment(GTK_EDITABLE(nameEdit_), 0.5f);
  g_signal_connect_swapped(nameEdit_, "activate",
                           G_CALLBACK(+[](ZpfGtkPanel *panel) { panel->endNameEdit(true, true); }), this);
  GtkEventController *keys = gtk_event_controller_key_new();
  gtk_event_controller_set_propagation_phase(keys, GTK_PHASE_CAPTURE);
  g_signal_connect(keys, "key-pressed",
                   G_CALLBACK(+[](GtkEventControllerKey *, guint keyval, guint, GdkModifierType,
                                  gpointer data) -> gboolean {
                     auto *panel = static_cast<ZpfGtkPanel *>(data);
                     switch (keyval) {
                     case GDK_KEY_Escape:
                       panel->endNameEdit(false, true);
                       return TRUE;
                     case GDK_KEY_Tab:
                     case GDK_KEY_ISO_Left_Tab:
                     case GDK_KEY_KP_Tab:
                       panel->endNameEdit(true, true);
                       return TRUE;
                     // GTK would move the focus with these.
                     case GDK_KEY_Up:
                     case GDK_KEY_KP_Up:
                     case GDK_KEY_Down:
                     case GDK_KEY_KP_Down:
                       return TRUE;
                     default:
                       return FALSE;
                     }
                   }),
                   this);
  gtk_widget_add_controller(nameEdit_, keys);
  GtkEventController *focused = gtk_event_controller_focus_new();
  g_signal_connect_swapped(focused, "leave",
                           G_CALLBACK(+[](ZpfGtkPanel *panel) { panel->endNameEdit(true, false); }), this);
  gtk_widget_add_controller(nameEdit_, focused);
  gtk_widget_set_opacity(nameEdit_, 0);
  gtk_overlay_add_overlay(GTK_OVERLAY(gtk_widget_get_parent(band_)), nameEdit_);
  gtk_widget_grab_focus(nameEdit_); // which selects the whole name
  // Placed once the row, scrolled into view, has its place: two frames on.
  scrollTo(guint(nameRow_), GTK_LIST_SCROLL_NONE);
  nameTicks_ = 0;
  gtk_widget_add_tick_callback(
      nameEdit_,
      [](GtkWidget *edit, GdkFrameClock *, gpointer data) -> gboolean {
        auto *panel = static_cast<ZpfGtkPanel *>(data);
        if (edit != panel->nameEdit_)
          return G_SOURCE_REMOVE;
        return ++panel->nameTicks_ < 2 || panel->placeName() ? G_SOURCE_CONTINUE : G_SOURCE_REMOVE;
      },
      this, nullptr);
}

// The field over its row's name, followed at each frame; false, the edit
// ended, once the row is out of view.
bool ZpfGtkPanel::placeName() {
  GtkWidget *over = gtk_widget_get_parent(nameEdit_);
  for (const Cell *cell : cells_) {
    graphene_rect_t name{}, whole{}, seen{};
    if (cell->grid != gridMode() || cell->id != ZPF_META_Name || int64_t(cell->position()) != nameRow_ ||
        !gtk_widget_get_mapped(cell->child) || !gtk_widget_compute_bounds(cell->label, over, &name) ||
        !gtk_widget_compute_bounds(cell->child, over, &whole) ||
        !gtk_widget_compute_bounds(scroll_, over, &seen))
      continue;
    const bool large = mode_ == ZPF_LIST_MODE_LARGE_ICONS;
    const bool rtl = gtk_widget_get_direction(nameEdit_) == GTK_TEXT_DIR_RTL;
    int height = 0;
    gtk_widget_measure(nameEdit_, GTK_ORIENTATION_VERTICAL, -1, nullptr, &height, nullptr, nullptr);
    height -= gtk_widget_get_margin_top(nameEdit_); // which GTK measures too
    // From the name's start to its cell's end; Large Icons' the whole cell.
    float x0 = large || rtl ? whole.origin.x : name.origin.x - 3;
    float x1 = large || !rtl ? whole.origin.x + whole.size.width : name.origin.x + name.size.width + 3;
    x0 = std::max(x0, seen.origin.x);
    x1 = std::min(large ? x1 : std::max(x1, x0 + 90), seen.origin.x + seen.size.width);
    const float y = large ? name.origin.y : name.origin.y + (name.size.height - float(height)) / 2;
    if (x1 - x0 < 20 || y + float(height) / 2 < seen.origin.y ||
        y + float(height) / 2 > seen.origin.y + seen.size.height)
      break;
    // Its start margin is from the right right to left.
    gtk_widget_set_margin_start(nameEdit_, int(rtl ? float(gtk_widget_get_width(over)) - x1 : x0));
    gtk_widget_set_margin_top(nameEdit_, std::max(0, int(y)));
    gtk_widget_set_size_request(nameEdit_, int(x1 - x0), -1);
    gtk_widget_set_opacity(nameEdit_, 1);
    return true;
  }
  if (nameTicks_ < 10)
    return true; // GTK has not made the row's cell yet
  endNameEdit(true, true);
  return false;
}

void ZpfGtkPanel::endNameEdit(bool rename, bool toList) {
  GtkWidget *edit = std::exchange(nameEdit_, nullptr);
  if (!edit)
    return;
  struct Ended {
    GtkWidget *edit;
    std::string name;
    std::function<void(const std::string &)> done;
  };
  auto *ended = new Ended{GTK_WIDGET(g_object_ref(edit)), gtk_editable_get_text(GTK_EDITABLE(edit)),
                          std::exchange(nameDone_, nullptr)};
  if (!rename || ended->name == nameShown_)
    ended->done = nullptr;
  g_signal_handlers_disconnect_by_data(edit, this);
  if (toList)
    gtk_widget_grab_focus(list());
  // The field may be ending its own signal: it goes, and the name is given,
  // once that and the event behind it are done.
  // simplified: a window closed in that moment leaves the name as it was.
  g_idle_add_full(
      G_PRIORITY_HIGH,
      [](gpointer data) -> gboolean {
        return zpfBarrier([&]() -> gboolean {
          const std::unique_ptr<Ended> ended(static_cast<Ended *>(data));
          if (GtkWidget *over = gtk_widget_get_parent(ended->edit)) {
            gtk_overlay_remove_overlay(GTK_OVERLAY(over), ended->edit);
            if (ended->done)
              ended->done(ended->name);
          }
          g_object_unref(ended->edit);
          return G_SOURCE_REMOVE;
        });
      },
      ended, nullptr);
}

gboolean ZpfGtkPanel::showLater(GtkWidget *, GdkFrameClock *, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    panel->showTick_ = 0;
    const int64_t row = panel->showLater_;
    panel->showLater_ = -1;
    if (row >= 0 && guint(row) < ZPF_GTK_ROWS(panel->model_)->count)
      panel->scrollTo(guint(row), GTK_LIST_SCROLL_NONE);
    return G_SOURCE_REMOVE;
  });
}

void ZpfGtkPanel::loadOptions() {
  const char *failed = nullptr;
  optionsWarning_.clear();
  if (const int64_t read = zpf_panel_options(get_, &options_, &failed); read != ZPFM_OK)
    optionsWarning_ = zpfCoreText(zpf_settings_failure_text, ZPF_SETTINGS_FAILED_PANEL, failed, read);
  // ponytail: Show ".." item takes its effect at the next listing, as the
  // dots are the listing's (show); the Options step relists the panel.
  gtk_column_view_set_show_row_separators(view_, options_.show_grid != 0);
  gtk_column_view_set_show_column_separators(view_, options_.show_grid != 0);
  setClass(GTK_WIDGET(view_), "zpf-name-select", !options_.full_row);
  if (const guint rows = ZPF_GTK_ROWS(model_)->count)
    rowsChanged(0, rows, rows);
  for (const Cell *cell : cells_)
    look(*cell);
  refreshStatus();
}

void ZpfGtkPanel::setWarning(const std::string &warning) {
  warning_ = warning;
  refreshStatus();
}

std::string ZpfGtkPanel::lastingWarning() const {
  return optionsWarning_ + (optionsWarning_.empty() || settingsWarning_.empty() ? "" : " ") +
         settingsWarning_;
}

std::string ZpfGtkPanel::warning() const {
  if (!actionWarning_.empty())
    return actionWarning_;
  std::string said = lastingWarning();
  for (const std::string *part : {&warning_, &displayWarning_, &watchWarning_})
    if (!part->empty())
      said += (said.empty() ? "" : " ") + *part;
  return said;
}

void ZpfGtkPanel::actionFailed(const std::string &said) {
  actionWarning_ = said;
  refreshStatus();
}

// The status line as upstream's Refresh_StatusBar: the core's words around
// its numbers (zpf_display_status_text); a warning in the count's place; a
// panel showing nothing has no numbers.
void ZpfGtkPanel::refreshStatus() {
  const int64_t provider = providerKind();
  gtk_widget_set_visible(archiveStatus_,
                         provider == ZPFM_PROVIDER_ARCHIVE_ROOT || provider == ZPFM_PROVIDER_ARCHIVE_INSIDE);
  for (GtkWidget *label : status_)
    gtk_label_set_text(GTK_LABEL(label), "");
  // The path the core gives (zpf_space_path), read off the window's thread
  // from the nearest folder that exists: a hung mount never blocks the
  // window. Another path's line goes until the read for this one ends.
  const std::string space = folder_ ? spacePath() : std::string();
  if (space != spaceAsked_)
    gtk_label_set_text(GTK_LABEL(space_), "");
  spaceAsked_ = space;
  spaceReads_->request(space);
  ZpfDisplayStatus status{};
  status.struct_size = sizeof status;
  const int64_t parts = folder_ ? zpf_display_status(folder_, &status) : ZPFM_ERR_NOT_SUPPORTED;
  const ZpfDisplayStatus *shown = parts == ZPFM_OK ? &status : nullptr;
  std::string warning = this->warning();
  if (warning.empty() && folder_ && parts != ZPFM_OK)
    warning = zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(parts).c_str());
  // Beside the count, Auto Refresh's notice of what it does not watch.
  const std::string &notice = warning.empty() ? refreshNotice_ : warning;
  const std::string count = zpfCoreText(zpf_display_status_text, shown, ZPF_DISPLAY_STATUS_COUNT,
                                        warning.empty() ? nullptr : warning.c_str(),
                                        refreshNotice_.empty() ? nullptr : refreshNotice_.c_str());
  gtk_label_set_text(GTK_LABEL(status_[0]), count.c_str());
  gtk_widget_set_tooltip_text(status_[0], notice.empty() ? nullptr : notice.c_str());
  // The count whole, the panel as wide as it; a warning in its place, which
  // may name a long path, shortened at its end, its tooltip holding it
  // whole, as Qt's part of a fixed width shows it.
  gtk_label_set_ellipsize(GTK_LABEL(status_[0]),
                          warning.empty() ? PANGO_ELLIPSIZE_NONE : PANGO_ELLIPSIZE_END);
  if (!shown)
    return;
  const std::string size =
      zpfCoreText(zpf_display_status_text, shown, ZPF_DISPLAY_STATUS_SIZE, static_cast<const char *>(nullptr),
                  static_cast<const char *>(nullptr));
  gtk_label_set_text(GTK_LABEL(status_[1]), size.c_str());
  if (status.focused) {
    const std::string focused = zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_display_size(status.focused_size, out, capacity); });
    // The time to the second (level 2), as upstream's status bar.
    const std::string time = zpfSizedString([&](char *out, int64_t capacity) {
      return zpf_display_time(status.focused_time, ZPF_DISPLAY_TIME_1NS, 0, 2, options_.time_utc, out,
                              capacity);
    });
    gtk_label_set_text(GTK_LABEL(status_[2]), focused.c_str());
    gtk_label_set_text(GTK_LABEL(status_[3]), time.c_str());
  }
}

bool ZpfGtkPanel::openPath(const std::string &path, int64_t reach, std::string *error, int64_t *result,
                           int64_t *prompts, std::string *openErrors) {
  const ZpfRouteRequest request{sizeof request, ZPF_ROUTE_GO_PATH, path.c_str(), "", reach, 0, 0, 0};
  return go(request, path, error, nullptr, result, prompts, openErrors);
}

bool ZpfGtkPanel::openSubFolderOf(const ZpfGtkPanel &peer, std::string *error) {
  error->clear();
  if (!peer.folder_)
    return false;
  // The focused item when it is a folder (a volume in Volumes), as the core
  // takes it; none: nothing happens, as upstream.
  int64_t size = ZPFM_OK;
  const std::string path = zpfSizedString(
      [&](char *out, int64_t capacity) {
        return zpf_route_focused_folder(peer.route_, peer.folder_, out, capacity);
      },
      &size);
  const auto refuse = [&](int64_t r) {
    int64_t focus = -1;
    zpfm_folder_sel_focus(peer.folder_, &focus);
    // The refusal is said with the item's name, or without one that cannot
    // be read.
    std::string name;
    peer.itemName(focus, &name);
    *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, name.c_str(), zpfEngineError(r).c_str());
    return false;
  };
  if (size < 0)
    return refuse(size);
  if (path.empty())
    return false;
  ZpfRoute *copy = nullptr;
  if (const int64_t copied = zpf_route_copy(peer.route_, &copy); copied != ZPFM_OK)
    return refuse(copied);
  const ZpfRouteRequest request{
      sizeof request, ZPF_ROUTE_GO_PATH, path.c_str(), "", ZPF_NAVIGATION_EXACT, 0, 0, 0};
  const bool opened = go(request, path, error, nullptr, nullptr, nullptr, nullptr, copy);
  zpf_route_free(copy);
  return opened;
}

bool ZpfGtkPanel::up(std::string *error) {
  if (!folder_)
    return false;
  const std::string parent = routeText(ZPF_ROUTE_PARENT);
  if (parent.empty())
    return false; // nowhere above: nothing happens, as upstream
  // The folder left, focused and selected (zpf_display_named).
  const std::string focus = routeText(ZPF_ROUTE_UP_FOCUS);
  ZpfDisplayState *state = nullptr;
  if (!focus.empty())
    if (const int64_t named = zpf_display_named(focus.c_str(), options_.alternative, &state);
        named != ZPFM_OK) {
      *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, parent.c_str(), zpfEngineError(named).c_str());
      return false;
    }
  const ZpfRouteRequest request{sizeof request, ZPF_ROUTE_GO_PARENT, nullptr, "", 0, 0, 0, 0};
  const bool ok = go(request, parent, error, state);
  zpf_display_state_free(state);
  return ok;
}

bool ZpfGtkPanel::open(std::string *error, std::string *title) {
  if (!folder_)
    return false;
  // The box's title, as Qt's: Up's for "..", its open's (launch.cpp) else.
  if (title)
    *title = zpfTr("Open failed");
  int64_t focused = 0, selected = 0;
  if (dots_ && zpf_display_parent_state(folder_, &focused, &selected) == ZPFM_OK && focused &&
      zpf_open_plan("..", ZPFM_OPEN_DEFAULT, selected ? ZPF_OPEN_PARENT_SELECTED : ZPF_OPEN_PARENT, 1) ==
          ZPF_OPEN_STEP_UP) {
    if (title)
      *title = "7zpfm";
    return up(error);
  }
  // A selection that cannot be counted is no empty one: nothing opens, said.
  int64_t count = 0;
  if (const int64_t counted = ZPF_CALL(link_, folder_sel_count)(folder_, ZPFM_SEL_OPERATED, &count);
      counted != ZPFM_OK) {
    *error = zpfEngineError(counted);
    return false;
  }
  if (count <= 0)
    return true;
  // As upstream: more than 20 items open nothing.
  if (!zpf_open_selection_allowed(count)) {
    *error = zpfCoreText(zpf_external_text, ZPF_EXTERNAL_TEXT_TOO_MANY, static_cast<const char *>(nullptr));
    return false;
  }
  // The operated items in the order shown, as upstream's loop takes them;
  // whether an item is one that cannot be read opens nothing, said.
  std::vector<int64_t> items;
  for (guint row = 0; row < ZPF_GTK_ROWS(model_)->count; ++row) {
    const int64_t item = itemAt(row);
    const int64_t operated =
        item >= 0 ? zpfm_folder_sel_contains(folder_, ZPFM_SEL_OPERATED, item) : ZPFM_FALSE;
    if (operated < 0) {
      *error = zpfEngineError(operated);
      return false;
    }
    if (operated == ZPFM_TRUE)
      items.push_back(item);
  }
  for (const int64_t item : items) {
    // An item whose name, or whether it is a folder, cannot be read opens
    // nothing, said.
    std::string name;
    int64_t read = itemName(item, &name);
    const bool folder = read == ZPFM_OK && itemIsFolder(item, &read);
    if (read != ZPFM_OK) {
      *error = zpfEngineError(read);
      return false;
    }
    const int64_t steps = zpf_open_plan(name.c_str(), ZPFM_OPEN_DEFAULT, folder ? 1 : 0, count);
    if (steps < 0) {
      *error = zpfEngineError(steps);
      return false;
    }
    // ponytail: only the panel's own step (NAVIGATE) is taken; an item the
    // plan hands to another program (EXTERNAL, after its name's CHECK) is
    // the window's Open (launch.cpp), which this panel has none of.
    if (steps & ZPF_OPEN_STEP_NAVIGATE) {
      int64_t result = ZPFM_OK;
      if (!enter(name, folder, "", error, &result)) {
        if (zpf_open_next(steps, ZPFM_OPEN_DEFAULT, result) != ZPF_OPEN_NEXT_REPORT &&
            zpf_open_next(steps, ZPFM_OPEN_DEFAULT, result) != ZPF_OPEN_NEXT_WRONG_PASSWORD)
          error->clear();
        return false;
      }
    }
    // As upstream's loop: a folder entered from several items is the last.
    if (steps & ZPF_OPEN_STEP_LAST)
      break;
  }
  return true;
}

bool ZpfGtkPanel::enter(const std::string &name, bool folder, const std::string &format, std::string *error,
                        int64_t *result) {
  *result = ZPFM_OK;
  if (!folder_)
    return false;
  const std::string here = routeText(ZPF_ROUTE_PATH);
  const std::string shown = (here == "/" ? "" : here) + "/" + name;
  const ZpfRouteRequest request{
      sizeof request, ZPF_ROUTE_GO_CHILD, name.c_str(), format.c_str(), 0, folder ? 1 : 0, 0, 0};
  return go(request, shown, error, nullptr, result);
}

bool ZpfGtkPanel::countOperatedFolders(std::string *error) {
  error->clear();
  if (!folder_ || !metadata_ || providerKind() != ZPFM_PROVIDER_FS || refreshing_)
    return false;
  // The listing's window, Cancel alone, as Qt's QProgressDialog shows it.
  Waiting waiting{box_, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE),
                  zpfFrontendText(ZPF_FRONTEND_TEXT_TOTALS)};
  const ZpfmReadCallbacks callbacks{sizeof callbacks, &waiting, &Waiting::asked, nullptr};
  int64_t counted = 0, failed = -1;
  // Nothing lists the folder while its totals are counted.
  refreshing_ = true;
  const int64_t r = zpf_metadata_scan_operated(folder_, &callbacks, &counted, &failed);
  refreshing_ = false;
  if (counted)
    if (const guint rows = ZPF_GTK_ROWS(model_)->count) {
      rowsChanged(0, rows, rows);
      refreshStatus();
    }
  // The first folder that could not be counted, by name, with its reason.
  // Without the name when that cannot be read.
  if (r != ZPFM_OK && r != ZPFM_ERR_ABORTED) {
    std::string name;
    const bool named = failed >= 0 && itemName(failed, &name) == ZPFM_OK;
    *error = zpfFrontendText(ZPF_FRONTEND_TEXT_TOTALS_FAILED,
                             ((named ? name + ": " : std::string()) + zpfEngineError(r)).c_str());
  }
  return counted || r != ZPFM_OK;
}

int64_t ZpfGtkPanel::writtenName(const std::string &name, std::string *written) const {
  written->clear();
  // The name is as long as the archive's: one that cannot be held refuses
  // what asked for it, as the core's out of memory does.
  try {
    const int64_t provider = providerKind();
    if (provider != ZPFM_PROVIDER_ARCHIVE_ROOT && provider != ZPFM_PROVIDER_ARCHIVE_INSIDE) {
      *written = name;
      return ZPFM_OK;
    }
    // The length convention, as zpf_archive_default_name gives it.
    int64_t r = ZPFM_OK;
    std::string out = zpfLengthString(
        [&](char *text, int64_t capacity) {
          return zpf_archive_name(name.c_str(), ZPF_ARCHIVE_NAME_WRITTEN, text, capacity);
        },
        &r);
    if (r == ZPFM_OK)
      written->swap(out);
    return r;
  } catch (const std::bad_alloc &) {
    return ZPFM_ERR_NO_MEM;
  }
}

bool ZpfGtkPanel::openAsArchive(const std::string &format, std::string *error) {
  std::vector<std::string> names;
  if (const int64_t read = selectedNames(ZPFM_SEL_OPERATED, &names); read != ZPFM_OK) {
    *error = zpfEngineError(read);
    return false;
  }
  if (names.size() != 1)
    return true;
  const std::string &name = names.front();
  const int64_t steps = zpf_open_plan(name.c_str(), ZPFM_OPEN_INSIDE, 0, 1);
  if (steps < 0) {
    *error = zpfEngineError(steps);
    return false;
  }
  int64_t result = ZPFM_OK;
  if (enter(name, false, format, error, &result))
    return true;
  // As Qt's: Open archive says what Open Inside says (zpf_open_next), a
  // parser chosen every failure.
  if (format.empty() && zpf_open_next(steps, ZPFM_OPEN_INSIDE, result) == ZPF_OPEN_NEXT_SILENT)
    error->clear();
  return false;
}

// ---------------------------------------------- Auto Refresh and Refresh

int64_t ZpfGtkPanel::providerKind(int64_t *result) const {
  ZpfmProp prop{};
  const int64_t read =
      folder_ ? ZPF_CALL(link_, folder_get_prop)(folder_, ZPFM_FOLDER_PROP_PROVIDER, &prop, nullptr, 0)
              : ZPFM_OK;
  const bool told = folder_ && read == ZPFM_OK && prop.kind == ZPFM_KIND_I64;
  if (result)
    *result = !folder_ || told ? ZPFM_OK : read != ZPFM_OK ? read : ZPFM_ERR_INTERNAL;
  return told ? prop.v.i64 : -1;
}

// The folder listed again where it is, its marks and focus kept
// (zpf_display_save), or changed as refresh says, in the panel's modes now.
bool ZpfGtkPanel::relist(std::string *error, const std::string &focus, bool created) {
  ZpfDisplayState *state = nullptr;
  if (const int64_t saved = zpf_display_save(folder_, &state); saved != ZPFM_OK) {
    *error = zpfEngineError(saved);
    return false;
  }
  const int64_t alternative = options_.alternative ? 1 : 0;
  if (!focus.empty() || created)
    if (const int64_t changed = zpf_display_change(state, focus.empty() ? nullptr : focus.c_str(),
                                                   created && !alternative ? 1 : 0, alternative);
        changed != ZPFM_OK) {
      zpf_display_state_free(state);
      *error = zpfEngineError(changed);
      return false;
    }
  const bool was = refreshing_;
  refreshing_ = true;
  const ZpfRouteRequest request{sizeof request, ZPF_ROUTE_GO_REFRESH, nullptr, "", 0, 0, 0, 0};
  const bool ok = go(request, path(), error, state);
  zpf_display_state_free(state);
  refreshing_ = was;
  if (!refreshing_)
    rebuildWatches();
  return ok;
}

// Refresh, as Qt's ZpfFolderModel::refresh: a folder on disk that can no
// longer be listed shows empty with the reason; a refresh that fails keeps
// the rows, said stale.
bool ZpfGtkPanel::refresh(std::string *error, const std::string &focus, bool created) {
  error->clear();
  if (!folder_ || refreshing_)
    return false;
  refreshing_ = true;
  std::string why;
  const bool ok = relist(&why, focus, created);
  refreshing_ = false;
  // A listing says why its folder is empty itself (show).
  if (!ok && !why.empty()) {
    setWarning(zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_STALE, why.c_str()));
    *error = why;
  }
  rebuildWatches();
  // A cancelled listing is no failure: nothing is said.
  return ok || why.empty();
}

// As upstream's menu item, the choice applies until 7zpfm closes; the window
// saves it (zpf_refresh_setting_save).
void ZpfGtkPanel::setAutoRefresh(bool on) {
  autoRefresh_ = on;
  settingsWarning_.clear();
  rebuildWatches();
  if (on)
    scheduleRefresh();
}

void ZpfGtkPanel::scheduleRefresh() {
  if (autoRefresh_ && !refreshSource_)
    refreshSource_ = g_timeout_add(guint(refreshWait_), refreshDue, this);
}

void ZpfGtkPanel::stopRefresh() {
  if (refreshSource_)
    g_source_remove(refreshSource_);
  refreshSource_ = 0;
}

gboolean ZpfGtkPanel::watchReadable(gint, GIOCondition, gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    // A read that fails removes this source (watchDescriptor).
    static_cast<ZpfGtkPanel *>(data)->watch_->read();
    return G_SOURCE_CONTINUE;
  });
}

// Auto Refresh's listing, never while a modal window (an operation's, a
// question) is open or the panel lists: later. Under changes that never stop
// the next waits at least as long as this one took, so that a slow listing
// leaves the window at least half its time (W-41).
gboolean ZpfGtkPanel::refreshDue(gpointer data) {
  return zpfBarrier([&]() -> gboolean {
    auto *panel = static_cast<ZpfGtkPanel *>(data);
    panel->refreshSource_ = 0;
    if (!panel->autoRefresh_ || !panel->folder_)
      return G_SOURCE_REMOVE;
    if (panel->refreshing_ || panel->navigating_ || panel->nameEdit_ || modalShown()) {
      panel->scheduleRefresh();
      return G_SOURCE_REMOVE;
    }
    const gint64 started = g_get_monotonic_time();
    std::string error;
    panel->timerRefresh_ = true;
    panel->refresh(&error);
    panel->timerRefresh_ = false;
    // Rounded up: never less than it took.
    panel->refreshWait_ =
        std::max<int64_t>(ZPF_REFRESH_WAIT_MS, (g_get_monotonic_time() - started + 999) / 1000);
    // A change seen while this listing ran (its window's loop, an archive's
    // open) set the next refresh by the wait before this one: it waits from
    // now instead, as long as this one took.
    if (panel->refreshSource_) {
      panel->stopRefresh();
      panel->scheduleRefresh();
    }
    return G_SOURCE_REMOVE;
  });
}

// What Auto Refresh watches for the folder shown, as Qt's rebuildWatches:
// the folder (an archive through its file, a location that has gone from
// the nearest folder above it) and the folder above for its own name
// (zpf_route_watch); Volumes nothing, saying nothing, as 7zFM's drives
// folder. Flat View through its subfolders too and Tree view through its
// expanded folders, the nearest the top first, up to the limit
// (zpf_watch_subfolders), which 7zFM does not do.
void ZpfGtkPanel::rebuildWatches() {
  const bool armed = preArmed_;
  preArmed_ = false;
  // How long the listing these watches follow took, rounded up: none after
  // another change.
  const int64_t took = listedAt_ ? (g_get_monotonic_time() - listedAt_ + 999) / 1000 : 0;
  listedAt_ = 0;
  refreshNotice_.clear();
  // What cannot be watched is said anew each time, after the listing's own
  // warning: a target no longer asked for, or watched now, says nothing.
  watchWarning_.clear();
  std::vector<ZpfFolderWatch::Target> targets;
  const int64_t asked =
      autoRefresh_ && folder_ ? ZpfFolderWatch::targetsOf(route_, nullptr, &targets) : ZPFM_OK;
  if (targets.empty()) {
    stopRefresh();
    watch_->clear();
    // Nothing is watched: the reason said, unless nothing is to be.
    if (asked != ZPFM_OK)
      watchWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_WATCH, path().c_str(), zpfEngineError(asked).c_str());
    refreshStatus();
    return;
  }
  int subfolders = 0;
  std::string unlisted;
  if ((flat_ || treeShown_) && targets.front().path == path() && providerKind() == ZPFM_PROVIDER_FS) {
    ZpfWatchList *list = nullptr;
    if (const int64_t listed = zpf_watch_subfolders(folder_, &list); listed == ZPFM_OK) {
      subfolders = int(std::min<int64_t>(zpf_watch_count(list), INT_MAX));
      const std::string base = targets.front().path + "/";
      for (int i = 0; i < std::min(subfolders, kZpfWatchedSubfolders); ++i) {
        const char *below = nullptr;
        if (zpf_watch_entry(list, i, &below) == ZPFM_OK && below)
          targets.push_back({base + below, std::string(), true});
      }
      zpf_watch_free(list);
    } else {
      unlisted = zpfEngineError(listed);
    }
  }
  std::vector<ZpfFolderWatch::Failure> failures;
  std::vector<int> added;
  // A pending refresh belongs to the watches it came from. Watches set
  // before the listing for another folder (a move that failed, or reached
  // another folder than the one asked for) saw nothing of this one: it is
  // listed again once.
  if (watch_->set(targets, &failures, &added)) {
    if (armed)
      scheduleRefresh();
    else
      stopRefresh();
  }
  // A subfolder watched only from now on may have changed after the listing
  // read it, which the folder's own time need not tell (a file written in
  // place changes only the file's): listed again once, after at least as
  // long as the listing took, as Qt's rebuildWatches.
  // ponytail: a second listing of each Flat View opened, and of the tree at
  // each expansion; arming each subfolder before the core reads it would
  // save it, but needs a hook in the core's listing (ZpfmFsFolder::ListBelow).
  if (!refreshSource_ &&
      std::any_of(added.begin(), added.end(), [&](int target) { return targets[size_t(target)].inside; })) {
    refreshWait_ = std::max(refreshWait_, took);
    scheduleRefresh();
  }
  const auto said = ZpfFolderWatch::said(targets, failures, subfolders, treeShown_, unlisted, watchWords());
  refreshNotice_ = said.notice;
  watchWarning_ = said.warning;
  refreshStatus();
}

// The watches for the folder request will show, set before it is listed;
// what cannot be watched is told once the folder reached is watched. A
// request whose watches cannot be worked out (text that names no path on
// disk fails so) sets none: rebuildWatches asks for the folder reached.
void ZpfGtkPanel::armWatches(const ZpfRouteRequest &request) {
  if (!autoRefresh_)
    return;
  std::vector<ZpfFolderWatch::Target> targets;
  ZpfFolderWatch::targetsOf(route_, &request, &targets);
  if (targets.empty())
    return;
  std::vector<ZpfFolderWatch::Failure> failures;
  std::vector<int> added;
  if (watch_->set(targets, &failures, &added))
    stopRefresh();
  preArmed_ = true;
}

// --------------------------------------------------------------- Flat View

bool ZpfGtkPanel::flatSetting() const {
  ZpfFlatView settings = flatSettings_;
  return zpf_flat_view(route_, &settings, ZPF_FLAT_VIEW_SETTING) == 1;
}

// As Qt's setFlatView: the setting where the panel is turned (upstream's
// ChangeFlatMode), the folder listed again in it.
bool ZpfGtkPanel::setFlatView(bool on, std::string *error) {
  error->clear();
  if (!folder_ || refreshing_)
    return false;
  ZpfFlatView next = flatSettings_;
  if (flatSetting() != on)
    zpf_flat_view(route_, &next, ZPF_FLAT_VIEW_TOGGLE);
  // Volumes lists nothing flat: the setting is kept for the folders on disk.
  if (providerKind() == ZPFM_PROVIDER_VOLUMES) {
    flatSettings_ = next;
    return true;
  }
  const ZpfFlatView previous = flatSettings_;
  flatSettings_ = next;
  const bool ok = relist(error);
  if (!ok)
    flatSettings_ = previous;
  return ok;
}

// --------------------------------------------------------------- Tree view

ZpfTreeItem ZpfGtkPanel::treeRow(guint row) const {
  ZpfTreeItem out{};
  out.struct_size = sizeof out;
  const int64_t item = itemAt(row);
  if (!treeShown_ || item < 0 || zpf_tree_item(folder_, item, &out) != ZPFM_OK) {
    out = {};
    out.struct_size = sizeof out;
  }
  return out;
}

GtkWidget *ZpfGtkPanel::indicator(guint row) const {
  for (const Cell *cell : cells_)
    if (!cell->grid && cell->branch && cell->position() == row)
      return cell->branch;
  return nullptr;
}

// A change that lists folders shows its window once it takes a while, its
// Cancel stopping it; a folder that cannot be listed is said, as an open
// says it (Qt's runTree).
int64_t ZpfGtkPanel::runTree(const std::string &name,
                             const std::function<int64_t(int64_t (*)(void *), void *)> &run) {
  Waiting waiting{box_, zpfTr("Tree View"), name};
  refreshing_ = true;
  const int64_t r = run(&Waiting::stopAsked, &waiting);
  refreshing_ = false;
  if (r != ZPFM_OK && r != ZPFM_ERR_ABORTED && r != ZPFM_ERR_NOT_SUPPORTED) {
    GtkRoot *root = gtk_widget_get_root(box_);
    zpfBox(root && GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr, zpfTr("Tree View"),
           zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, name.c_str(), zpfEngineError(r).c_str()));
  }
  return r;
}

// The rows from first on are the tree's again (an expansion or a collapse
// changes only the rows after the folder's own), the indicators with them.
// Rows that cannot be read again are not shown as they were (an item's row
// moves when a folder above it expands): none is shown, and the panel says
// why until a change or a listing reads them again, as Qt's treeChanged.
void ZpfGtkPanel::treeChanged(int64_t first) {
  auto *model = ZPF_GTK_ROWS(model_);
  const std::string said = displayWarning_;
  displayWarning_.clear();
  int64_t rows = 0;
  if (const int64_t r = zpf_display_rows(folder_, &rows); r != ZPFM_OK) {
    rows = 0;
    first = 0;
    displayWarning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_UPDATE_DISPLAY, zpfEngineError(r).c_str());
  }
  const guint before = model->count, after = guint(rows) + (dots_ ? 1 : 0);
  const guint from = guint(std::clamp<int64_t>(first, 0, std::min(before, after)));
  model->count = after;
  if (before - from || after - from)
    rowsChanged(from, before - from, after - from);
  if (displayWarning_ != said)
    refreshStatus();
}

bool ZpfGtkPanel::treeChange(int64_t row, bool expand, bool all) {
  const int64_t item = row >= 0 ? itemAt(guint(row)) : -1;
  if (item < 0 || !treeShown_ || refreshing_ || navigating_)
    return false;
  const int64_t how = all ? ZPF_TREE_ALL : ZPF_TREE_ONE;
  // The folder's name, which its window and a failure say: one that cannot
  // be read changes nothing, said where a folder that cannot be listed is.
  std::string name;
  if (const int64_t named = itemName(item, &name); named != ZPFM_OK) {
    zpfBox(owner(), zpfTr("Tree View"), zpfEngineError(named));
    return false;
  }
  const int64_t r = runTree(name, [&](int64_t (*cancel)(void *), void *opaque) {
    return expand ? zpf_tree_expand(tree_, folder_, item, how, cancel, opaque)
                  : zpf_tree_collapse(tree_, folder_, item, how);
  });
  if (r == ZPFM_OK)
    treeChanged(row);
  marksChanged(focusRow());
  // The expanded folders are watched.
  if (r == ZPFM_OK)
    rebuildWatches();
  return r == ZPFM_OK;
}

void ZpfGtkPanel::indicatorPressed(int64_t row, int64_t modifiers) {
  gtk_widget_grab_focus(list());
  pressed_ = -1;
  if (row < 0 || !(treeRow(guint(row)).flags & ZPF_TREE_EXPANDABLE))
    return;
  treeChange(row, !(treeRow(guint(row)).flags & ZPF_TREE_EXPANDED), (modifiers & ZPF_KEY_ALT) != 0);
}

GtkWindow *ZpfGtkPanel::owner() const {
  GtkRoot *root = gtk_widget_get_root(box_);
  return root && GTK_IS_WINDOW(root) ? GTK_WINDOW(root) : nullptr;
}

int64_t ZpfGtkPanel::leaveArchives() {
  if (navigating_)
    return ZPFM_OK;
  // Nothing opens once the levels have gone, Auto Refresh included.
  navigating_ = true;
  int64_t left = ZPFM_OK;
  if (const int64_t depth = zpf_route_depth(route_); depth > 0)
    left = zpfLeaveArchiveLevels(route_, depth, owner());
  if (left != ZPFM_OK)
    navigating_ = false;
  return left;
}

// Moves the panel as request says; a failure leaves it as it was. state (may
// be null) marks and focuses the new listing. An archive's open runs on a
// worker, with its window and password question (openArchive).
bool ZpfGtkPanel::go(const ZpfRouteRequest &asked, const std::string &shown, std::string *error,
                     const ZpfDisplayState *state, int64_t *result, int64_t *prompts, std::string *openErrors,
                     const ZpfRoute *from) {
  if (openErrors)
    openErrors->clear();
  navigationFailed_.clear();
  navigationDetail_.clear();
  // Each way out sets the caller's result, ZPFM_OK only once the folder is
  // shown, as Qt's go.
  if (result)
    *result = ZPFM_ERR_INTERNAL;
  if (navigating_) {
    if (result)
      *result = ZPFM_ERR_NOT_SUPPORTED;
    *error = zpfTr("This panel is already opening a folder.");
    return false;
  }
  // The panel's Flat View settings, which do not apply in Tree view
  // (zpf_list_mode_flat).
  ZpfRouteRequest request = asked;
  const bool flat =
      zpf_list_mode_flat(mode_ == ZPF_LIST_MODE_TREE ? ZPF_LIST_MODE_TREE : ZPF_LIST_MODE_DETAILS) == 1;
  request.flat = flat ? flatSettings_.disk : 0;
  request.flat_archive = flat ? flatSettings_.archive : 0;
  // A column resized or moved is the folder type's before the panel moves.
  flushArrangement();
  // The levels the move leaves, innermost first, a changed one asked about
  // (upstream's CloseOneLevel), the panel opening nothing meanwhile; a move
  // that does not open keeps them shown.
  const int64_t leaving = zpf_route_leaving(route_, &request);
  if (leaving < 0) {
    if (result)
      *result = leaving;
    *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown.c_str(), zpfEngineError(leaving).c_str());
    return false;
  }
  navigating_ = true;
  // A leave that cannot go on (out of memory) stops the move before it opens
  // anything: the levels stay held and shown.
  if (leaving > 0)
    if (const int64_t left = zpfLeaveArchiveLevels(route_, leaving, owner()); left != ZPFM_OK) {
      navigating_ = false;
      if (result)
        *result = left;
      navigationFailed_ = shown;
      *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown.c_str(), zpfEngineError(left).c_str());
      return false;
    }
  // As upstream's CFSFolder::Init sets its notification before LoadItems,
  // the folder is watched before it is listed, so that a change made
  // meanwhile is seen; a refresh stays where it is, already watched. From
  // here every way out sets the watches (rebuildWatches), which take how
  // long the listing took.
  listedAt_ = g_get_monotonic_time();
  if (request.kind != ZPF_ROUTE_GO_REFRESH)
    armWatches(request);
  ZpfmFolder *folder = nullptr;
  ZpfRoute *reached = nullptr;
  int64_t questions = 0;
  const ZpfRoute *source = from ? from : route_;
  // A Flat View listing on disk shows its window once it takes a while.
  const bool listing = request.flat && zpf_route_reads_archive(source, &request) != 1;
  Waiting waiting{box_, zpfTr("Flat View"), shown};
  const ZpfmReadCallbacks callbacks{sizeof callbacks, listing ? &waiting : nullptr,
                                    listing ? &Waiting::asked : nullptr, nullptr};
  // An open that may read an archive runs on a worker with a context of its
  // own, which the panel takes when it shows the folder.
  std::shared_ptr<ZpfmCtx> owned = owned_;
  int64_t r;
  if (zpf_route_reads_archive(source, &request) == 1) {
    r = openArchive(
        link_, box_,
        [&](ZpfmCtx *ctx, const ZpfmReadCallbacks *cb, ZpfmFolder **out) {
          zpf_route_free(reached);
          reached = nullptr;
          return zpf_route_open(source, ctx, &request, cb, out, &reached, &questions);
        },
        &folder, &owned);
  } else {
    r = zpf_route_open(source, ctx_, &request, &callbacks, &folder, &reached, &questions);
  }
  ZpfmCtx *const opened = owned ? owned.get() : ctx_;
  navigating_ = false;
  if (result)
    *result = r != ZPFM_OK ? r : folder ? ZPFM_OK : ZPFM_ERR_INTERNAL;
  if (prompts)
    *prompts = questions;
  if (r != ZPFM_OK || !folder) {
    zpf_route_free(reached);
    // The panel shows what it showed: so are its watches.
    if (!refreshing_)
      rebuildWatches();
    // A listing cancelled in its window says nothing.
    if (r == ZPFM_ERR_ABORTED) {
      error->clear();
      return false;
    }
    // What the archive's handlers said of a file that did not open as one,
    // read as the detail below is: errors that cannot be had for memory (the
    // archive chooses their length) refuse the open as out of memory, as
    // Qt's; another failure is said in their place.
    if (openErrors && r == ZPFM_ERR_NO_FORMAT) {
      int64_t read = ZPFM_OK;
      *openErrors = openErrorsText(opened, nullptr, &read);
      if (read == ZPFM_ERR_NO_MEM) {
        openErrors->clear();
        if (result)
          *result = read;
        *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown.c_str(), zpfEngineError(read).c_str());
        return false;
      }
      if (read != ZPFM_OK)
        *openErrors = zpfEngineError(read);
    }
    // Said as upstream says it: the reason, and the engine's detail. A detail
    // that cannot be had for memory (it is as long as the engine made it)
    // refuses the open as out of memory, as Qt's; another failure is said in
    // its place.
    std::string reason = zpfEngineError(r != ZPFM_OK ? r : ZPFM_ERR_INTERNAL);
    int64_t told = ZPFM_OK;
    std::string scratch, detail;
    if (ZPF_HAS(link_, last_message_text))
      detail = zpfSizedString(
          [&](char *out, int64_t capacity) {
            return ZPF_CALL(link_, last_message_text)(opened, zpfTextLookup, &scratch, out, capacity);
          },
          &told);
    if (told == ZPFM_ERR_NO_MEM) {
      if (result)
        *result = told;
      *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown.c_str(), zpfEngineError(told).c_str());
      return false;
    }
    if (told != ZPFM_OK)
      detail = zpfEngineError(told);
    navigationFailed_ = shown;
    navigationDetail_ = detail;
    if (!detail.empty())
      reason += zpfArg(zpfTr(": %1"), {detail});
    *error = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, shown.c_str(), reason.c_str());
    return false;
  }
  if (show(folder, reached, error, state, opened, owned, result))
    return true;
  if (!refreshing_)
    rebuildWatches();
  return false;
}

// The panel shows an opened folder: its metadata, view, ".." and marks are
// read or applied first, so a failure leaves the panel as it was.
bool ZpfGtkPanel::show(ZpfmFolder *folder, ZpfRoute *reached, std::string *error,
                       const ZpfDisplayState *state, ZpfmCtx *ctx, std::shared_ptr<ZpfmCtx> owned,
                       int64_t *result) {
  ZpfMetadata *metadata = nullptr;
  ZpfView *next = nullptr;
  ZpfOperationIdentity *captured = nullptr;
  auto refuse = [&](int64_t why) {
    if (next)
      zpf_view_free(next);
    if (metadata)
      zpf_metadata_close(metadata);
    zpf_operation_identity_free(captured);
    ZPF_CALL(link_, folder_close)(ctx, folder);
    zpf_route_free(reached);
    if (result)
      *result = why;
    *error = zpfEngineError(why);
    return false;
  };
  // In Tree view the folder is listed as a tree first, before its columns
  // and sort: with the folders the panel expanded there, and those holding
  // the selected items a refresh keeps (zpf_tree_list). Volumes are listed as
  // Details; any other failure ends the move. The folders it lists again
  // show the listing's window once they take a while, as an expansion does
  // (runTree), the panel opening and listing nothing else meanwhile; its
  // Cancel leaves the panel as it was, and says nothing.
  bool tree = false;
  if (mode_ == ZPF_LIST_MODE_TREE) {
    const std::string location = zpfSizedString(
        [&](char *out, int64_t capacity) { return zpf_route_text(reached, ZPF_ROUTE_PATH, out, capacity); });
    Waiting waiting{box_, zpfTr("Tree View"), location};
    navigating_ = true;
    const int64_t listed =
        zpf_tree_list(tree_, location.c_str(), folder, state, &Waiting::stopAsked, &waiting);
    navigating_ = false;
    if (listed == ZPFM_ERR_ABORTED) {
      refuse(listed);
      error->clear();
      return false;
    }
    if (listed != ZPFM_OK && listed != ZPFM_ERR_NOT_SUPPORTED)
      return refuse(listed);
    tree = listed == ZPFM_OK;
  }
  if (const int64_t r = zpf_metadata_open(folder, &metadata); r != ZPFM_OK)
    return refuse(r);
  // An archive's view is bound to its identity, which every operation on it
  // takes: one that cannot be captured (the archive changed since or while
  // it was opened, or out of memory) is not shown, as Qt's captureIdentity.
  if (const int64_t took = zpf_operation_identity_capture(folder, &captured); took != ZPFM_OK) {
    captured = nullptr;
    ZpfmProp provider{};
    const bool archive =
        ZPF_CALL(link_, folder_get_prop)(folder, ZPFM_FOLDER_PROP_PROVIDER, &provider, nullptr, 0) ==
            ZPFM_OK &&
        provider.kind == ZPFM_KIND_I64 &&
        (provider.v.i64 == ZPFM_PROVIDER_ARCHIVE_ROOT || provider.v.i64 == ZPFM_PROVIDER_ARCHIVE_INSIDE);
    if (took != ZPFM_ERR_NOT_SUPPORTED)
      return refuse(took);
    if (archive)
      return refuse(ZPFM_ERR_CHANGED);
  }
  // The panel's view for the folder: its type's columns and sort, the folder
  // sorted by it.
  if (const int64_t r = zpf_view_open(zview_, folder, &next); r != ZPFM_OK)
    return refuse(r);
  // Upstream's ".." item, with the option on in a folder that has a parent.
  const int64_t parent = zpf_route_text(reached, ZPF_ROUTE_PARENT, nullptr, 0);
  if (parent < 0)
    return refuse(parent);
  const bool dots = options_.show_dots != 0 && parent > 1;
  if (const int64_t r = zpf_display_parent(folder, dots ? 1 : 0); r != ZPFM_OK)
    return refuse(r);
  // A folder listed afresh focuses its first row (upstream's empty state).
  if (const int64_t r = zpf_display_restore(folder, state, options_.alternative); r != ZPFM_OK)
    return refuse(r);
  int64_t rows = 0;
  if (const int64_t r = zpf_display_rows(folder, &rows); r != ZPFM_OK)
    return refuse(r);
  // The view's columns, read while the panel can still stay as it was.
  std::vector<ZpfViewColumn> columns;
  if (const int64_t r = viewColumns(next, &columns); r != ZPFM_OK)
    return refuse(r);
  // The archive shown before, to tell an archive opened now (below).
  const std::string archiveBefore = routeText(ZPF_ROUTE_ARCHIVE);
  // The route takes the folder before the panel changes: one that refuses
  // it (zpf_route_adopt: a changed level left unasked) ends the move.
  if (const int64_t r = zpf_route_adopt(route_, reached); r != ZPFM_OK)
    return refuse(r);
  auto *model = ZPF_GTK_ROWS(model_);
  const guint before = model->count;
  const bool first = !folder_;
  // A listing ends a band being dragged, its rows staying selected: its
  // folder is another, as Qt's ends at its model's reset.
  endBand();
  if (metadata_)
    zpf_metadata_close(metadata_);
  if (folder_)
    ZPF_CALL(link_, folder_close)(ctx_, folder_);
  folder_ = folder;
  // The context the folder was opened on is the panel's from now on; the
  // one it leaves closes once nothing holds it.
  ctx_ = ctx;
  owned_ = std::move(owned);
  shown_ = Identity(captured, zpf_operation_identity_free);
  metadata_ = metadata;
  zpf_view_free(zview_);
  zview_ = next;
  flat_ = zpf_route_flat(route_) == 1;
  treeShown_ = tree;
  dots_ = dots;
  model->count = guint(rows) + (dots ? 1 : 0);
  // The rows are listed again: none are left to unlist.
  if (unlistSource_) {
    g_source_remove(unlistSource_);
    unlistSource_ = 0;
  }
  buildColumnMenu(columns);
  buildColumns(columns);
  // The grid's cells for the new names, in the mode kept.
  if (gridMode()) {
    measureCells();
    stride_ = 0;
    pinGrid();
  }
  // Every row is new: the view keeps none of the old ones, nor a row left
  // to scroll to.
  showLater_ = -1;
  if (before || model->count)
    rowsChanged(0, before, model->count);
  // GTK's focus on the core's focused row; the last listing's warning goes.
  // Every listing, Refresh's, Flat View's and Tree view's alike, says why its
  // folder is empty when it could not be listed (zpf_navigation_unlisted), as
  // Qt's show; the first keeps what the start said before it when there are
  // no lasting warnings.
  if (const int64_t unlisted = zpf_navigation_unlisted(folder_))
    warning_ = zpfFrontendText(ZPF_FRONTEND_TEXT_OPEN, path().c_str(), zpfEngineError(unlisted).c_str());
  else if (!first || !lastingWarning().empty())
    warning_.clear();
  displayWarning_.clear();
  marksChanged(focusRow());
  showAddress();
  // Folders History keeps the folder shown, unless the panel is hidden;
  // Auto Refresh's listing is no visit (upstream's RefreshListCtrl with
  // CalledFromTimer).
  if (placesAvailable())
    visited(zpf_route_visit(route_, ctx_, timerRefresh_ ? ZPF_ROUTE_VISIT_TIMER : ZPF_ROUTE_VISIT_LISTED));
  // Another location: a slow refresh of the last one sets no wait here, and
  // its watches are set. A listing again sets them itself.
  if (!refreshing_) {
    refreshWait_ = ZPF_REFRESH_WAIT_MS;
    rebuildWatches();
  }
  // As upstream's panel does once it has opened an archive, say what could
  // not be opened inside it, such as a member that is not of the type its
  // name says; not for an archive already shown or a level returned to, as
  // Qt's and Swift's. Errors that cannot be read (out of memory: the archive
  // chooses their length) are said by the reason in their place.
  const std::string archive = routeText(ZPF_ROUTE_ARCHIVE);
  if (!archive.empty() && archive != archiveBefore && archiveBefore.rfind(archive + "/", 0) != 0) {
    int64_t read = ZPFM_OK;
    const std::string errors = openErrorsText(ctx_, folder_, &read);
    if (read != ZPFM_OK || !errors.empty())
      zpfBox(owner(), "7zpfm", read != ZPFM_OK ? zpfEngineError(read) : errors);
  }
  return true;
}

std::string ZpfGtkPanel::openErrorsText(ZpfmCtx *ctx, ZpfmFolder *folder, int64_t *result) const {
  *result = ZPFM_OK;
  if (!ctx || !ZPF_HAS(link_, open_errors_text))
    return {};
  std::string scratch;
  return zpfSizedString(
      [&](char *out, int64_t capacity) {
        return ZPF_CALL(link_, open_errors_text)(ctx, folder, zpfTextLookup, &scratch, out, capacity);
      },
      result);
}
