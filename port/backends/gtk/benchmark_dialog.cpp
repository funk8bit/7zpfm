// Benchmark, as Qt's benchmark_dialog.cpp: upstream's BenchmarkDialog.
#include "benchmark_dialog.h"

#include "localisation.h"
#include "menu_bar.h"
#include "message.h"
#include "seams.h"

#include <string>

namespace {
std::string rating(int64_t n) {
  return zpfCoreText(zpf_benchmark_rating_text, n);
}
GtkWidget *shownLabel(const std::string &text, const char *name, float xalign = 0) {
  GtkWidget *made = gtk_label_new(text.c_str());
  gtk_widget_set_name(made, name);
  gtk_label_set_xalign(GTK_LABEL(made), xalign);
  return made;
}
} // namespace

ZpfGtkBenchmark::ZpfGtkBenchmark(const ZpfEngineLink *link) : link_(link) {
  window_ = GTK_WIDGET(g_object_ref_sink(gtk_window_new()));
  gtk_widget_set_name(window_, "benchmarkDialog");
  g_object_set_data(G_OBJECT(window_), "zpf-benchmark", this);
  zpfSetWindowTitle(window(), zpfTr("Benchmark"));
  gtk_window_set_default_size(window(), 900, 520);
  GtkWidget *outer = zpfDialogBox(GTK_ORIENTATION_HORIZONTAL, 12);
  GtkWidget *left = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(left), 6);
  gtk_grid_set_column_spacing(GTK_GRID(left), 12);
  gtk_box_append(GTK_BOX(outer), left);
  // As upstream's (SS_LEFTNOWORDWRAP): the columns line up.
  log_ = shownLabel("", "frequencyLog");
  gtk_label_set_yalign(GTK_LABEL(log_), 0);
  gtk_widget_set_valign(log_, GTK_ALIGN_START);
  gtk_widget_set_size_request(log_, 200, -1);
  gtk_label_set_selectable(GTK_LABEL(log_), TRUE);
  gtk_box_append(GTK_BOX(outer), log_);
  const auto choice = [](const char *name) {
    GtkWidget *made = gtk_drop_down_new(G_LIST_MODEL(gtk_string_list_new(nullptr)), nullptr);
    gtk_widget_set_name(made, name);
    return made;
  };
  dictionary_ = choice("dictionary");
  threads_ = choice("threads");
  passes_ = choice("passes");
  const auto captioned = [](const char *text, const char *name, GtkWidget *target) {
    GtkWidget *made = gtk_label_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr(text)).c_str());
    gtk_widget_set_name(made, name);
    gtk_label_set_xalign(GTK_LABEL(made), 0);
    gtk_label_set_mnemonic_widget(GTK_LABEL(made), target);
    return made;
  };
  gtk_grid_attach(GTK_GRID(left), captioned(ZPF_TEXT("&Dictionary size:"), "dictionaryLabel", dictionary_), 0,
                  0, 1, 1);
  gtk_grid_attach(GTK_GRID(left), dictionary_, 1, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(left), captioned(ZPF_TEXT("&Number of CPU threads:"), "threadsLabel", threads_), 0,
                  1, 1, 1);
  gtk_grid_attach(GTK_GRID(left), threads_, 1, 1, 1, 1);
  memory_ = shownLabel("", "memory");
  gtk_grid_attach(GTK_GRID(left), memory_, 2, 0, 1, 1);
  GtkWidget *hardware = shownLabel("", "hardware");
  gtk_grid_attach(GTK_GRID(left), hardware, 2, 1, 1, 1);
  restart_ = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Restart")).c_str());
  gtk_widget_set_name(restart_, "restart");
  stop_ = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Stop")).c_str());
  gtk_widget_set_name(stop_, "stop");
  gtk_grid_attach(GTK_GRID(left), restart_, 3, 0, 1, 1);
  gtk_grid_attach(GTK_GRID(left), stop_, 3, 1, 1, 1);
  const char *const headings[] = {ZPF_TEXT("Size"), ZPF_TEXT("Speed"), ZPF_TEXT("CPU Usage"),
                                  ZPF_TEXT("Rating / Usage"), ZPF_TEXT("Rating")};
  GtkWidget *table = gtk_grid_new();
  gtk_grid_set_row_spacing(GTK_GRID(table), 6);
  gtk_grid_set_column_spacing(GTK_GRID(table), 12);
  gtk_grid_set_column_homogeneous(GTK_GRID(table), TRUE);
  for (int c = 0; c < 5; ++c)
    gtk_grid_attach(GTK_GRID(table),
                    shownLabel(zpfTr(headings[c]), ("heading" + std::to_string(c)).c_str(), 1), c + 1, 0, 1,
                    1);
  for (int d = 0; d < 2; ++d) {
    GtkWidget *group = gtk_frame_new(zpfTr(d ? ZPF_TEXT("Decompressing") : ZPF_TEXT("Compressing")).c_str());
    GtkWidget *grid = gtk_grid_new();
    gtk_grid_set_row_spacing(GTK_GRID(grid), 6);
    gtk_grid_set_column_spacing(GTK_GRID(grid), 12);
    gtk_grid_set_column_homogeneous(GTK_GRID(grid), TRUE);
    gtk_widget_set_margin_start(grid, 6);
    gtk_widget_set_margin_end(grid, 6);
    gtk_widget_set_margin_top(grid, 6);
    gtk_widget_set_margin_bottom(grid, 6);
    for (int r = 0; r < 2; ++r) {
      gtk_grid_attach(GTK_GRID(grid),
                      shownLabel(zpfTr(r ? ZPF_TEXT("Resulting") : ZPF_TEXT("Current")), "row"), 0, r, 1, 1);
      for (int c = 0; c < 5; ++c) {
        GtkWidget *cell =
            shownLabel("...", ("cell" + std::to_string(d * 2 + r) + "_" + std::to_string(c)).c_str(), 1);
        cells_[d * 2 + r][c] = cell;
        gtk_grid_attach(GTK_GRID(grid), cell, c + 1, r, 1, 1);
      }
    }
    gtk_frame_set_child(GTK_FRAME(group), grid);
    gtk_grid_attach(GTK_GRID(table), group, 0, d + 1, 6, 1);
  }
  gtk_grid_attach(GTK_GRID(left), table, 0, 2, 4, 1);
  error_ = shownLabel("", "error");
  gtk_grid_attach(GTK_GRID(left), error_, 0, 3, 4, 1);
  elapsed_ = shownLabel(zpfArg(zpfTr("%1 s"), {"0"}), "elapsed");
  finished_ = shownLabel("0 /", "finished");
  gtk_grid_attach(GTK_GRID(left), shownLabel(zpfTr("Elapsed time:"), "elapsedLabel"), 0, 4, 1, 1);
  gtk_grid_attach(GTK_GRID(left), elapsed_, 1, 4, 1, 1);
  gtk_grid_attach(GTK_GRID(left), shownLabel(zpfTr("Passes:"), "passesLabel"), 0, 5, 1, 1);
  gtk_grid_attach(GTK_GRID(left), finished_, 1, 5, 1, 1);
  gtk_grid_attach(GTK_GRID(left), passes_, 0, 6, 1, 1);
  GtkWidget *total = gtk_frame_new(zpfTr("Total Rating").c_str());
  GtkWidget *totals = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 12);
  gtk_widget_set_margin_start(totals, 6);
  gtk_widget_set_margin_end(totals, 6);
  gtk_widget_set_margin_top(totals, 6);
  gtk_widget_set_margin_bottom(totals, 6);
  for (int c = 0; c < 3; ++c) {
    total_[c] = shownLabel("...", ("total" + std::to_string(c)).c_str());
    gtk_box_append(GTK_BOX(totals), total_[c]);
  }
  gtk_frame_set_child(GTK_FRAME(total), totals);
  gtk_grid_attach(GTK_GRID(left), total, 2, 4, 2, 3);
  GtkWidget *cpu = shownLabel("", "cpu");
  gtk_label_set_wrap(GTK_LABEL(cpu), TRUE);
  gtk_grid_attach(GTK_GRID(left), cpu, 0, 7, 4, 1);
  GtkWidget *system = shownLabel("", "system");
  gtk_label_set_wrap(GTK_LABEL(system), TRUE);
  gtk_grid_attach(GTK_GRID(left), system, 0, 8, 3, 1);
  GtkWidget *version = shownLabel("", "version");
  gtk_grid_attach(GTK_GRID(left), version, 3, 8, 1, 1);
  GtkWidget *help = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Help")).c_str());
  gtk_widget_set_name(help, "help");
  GtkWidget *cancel = gtk_button_new_with_label(zpfTr("Cancel").c_str());
  gtk_widget_set_name(cancel, "cancel");
  gtk_grid_attach(GTK_GRID(left), help, 2, 9, 1, 1);
  gtk_grid_attach(GTK_GRID(left), cancel, 3, 9, 1, 1);
  gtk_window_set_child(window(), outer);
  gtk_window_set_default_widget(window(), restart_);
  zpfEscapeCloses(window());
  g_signal_connect(
      help, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
        zpfBarrier([&] { zpfShowHelp(static_cast<ZpfGtkBenchmark *>(self)->window(), ZPF_HELP_BENCHMARK); });
      }),
      this);
  // Cancel, as Escape and the close button: the run stops first.
  g_signal_connect(cancel, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkBenchmark *>(self)->reject(); });
                   }),
                   this);
  g_signal_connect(restart_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier(
                         [&] { static_cast<ZpfGtkBenchmark *>(self)->control(ZPF_BENCH_EVENT_RESTART); });
                   }),
                   this);
  g_signal_connect(stop_, "clicked", G_CALLBACK(+[](GtkButton *, gpointer self) {
                     zpfBarrier([&] { static_cast<ZpfGtkBenchmark *>(self)->control(ZPF_BENCH_EVENT_STOP); });
                   }),
                   this);
  const int64_t result = ZPF_CALL(link_, benchmark_open)(&bench_);
  if (result != ZPFM_OK) {
    bench_ = nullptr;
    gtk_label_set_text(GTK_LABEL(error_),
                       zpfArg(zpfTr("Cannot create benchmark: %1"), {zpfEngineError(result)}).c_str());
    gtk_widget_set_sensitive(restart_, FALSE);
    gtk_widget_set_sensitive(stop_, FALSE);
    return;
  }
  ZPF_CALL(link_, benchmark_info)(bench_, &info_);
  // Upstream's choices (zpf_benchmark_choice) and their words, the defaults
  // chosen.
  GtkWidget *const lists[] = {dictionary_, threads_, passes_};
  const int64_t kinds[] = {ZPF_BENCH_LIST_DICTIONARY, ZPF_BENCH_LIST_THREADS, ZPF_BENCH_LIST_PASSES};
  const int64_t chosen[] = {info_.defaults.dictionary, info_.defaults.threads, info_.defaults.passes};
  for (int k = 0; k < 3; ++k) {
    auto *rows = GTK_STRING_LIST(gtk_drop_down_get_model(GTK_DROP_DOWN(lists[k])));
    guint selected = GTK_INVALID_LIST_POSITION;
    for (int64_t i = 0, n; (n = zpf_benchmark_choice(&info_, kinds[k], i)) != 0; ++i) {
      gtk_string_list_append(rows,
                             (k == 0 ? zpfCoreText(zpf_benchmark_size_text, n) : std::to_string(n)).c_str());
      if (n == chosen[k])
        selected = guint(i);
      values_[k].push_back(n);
    }
    gtk_drop_down_set_selected(GTK_DROP_DOWN(lists[k]), selected);
  }
  gtk_label_set_text(GTK_LABEL(hardware), zpfCoreText(zpf_benchmark_threads_text).c_str());
  gtk_label_set_text(GTK_LABEL(cpu), info_.cpu ? info_.cpu : "");
  gtk_label_set_text(GTK_LABEL(system), info_.system ? info_.system : "");
  gtk_label_set_text(GTK_LABEL(version), info_.version ? info_.version : "");
  // Another choice restarts the run.
  for (GtkWidget *list : lists)
    g_signal_connect(list, "notify::selected", G_CALLBACK(+[](GObject *, GParamSpec *, gpointer data) {
                       zpfBarrier([&] {
                         auto &self = *static_cast<ZpfGtkBenchmark *>(data);
                         self.memory();
                         self.control(ZPF_BENCH_EVENT_RESTART);
                       });
                     }),
                     this);
  memory();
}

ZpfGtkBenchmark::~ZpfGtkBenchmark() {
  for (const guint source : {poll_, first_})
    if (source)
      g_source_remove(source);
  ZPF_CALL(link_, benchmark_close)(bench_);
  gtk_window_destroy(window());
  g_object_unref(window_);
}

ZpfGtkBenchmark *ZpfGtkBenchmark::of(GtkWindow *window) {
  return static_cast<ZpfGtkBenchmark *>(g_object_get_data(G_OBJECT(window), "zpf-benchmark"));
}

gboolean ZpfGtkBenchmark::polled(gpointer self) {
  return zpfBarrier([&]() -> gboolean {
    static_cast<ZpfGtkBenchmark *>(self)->control(ZPF_BENCH_EVENT_POLL);
    return G_SOURCE_CONTINUE;
  });
}

void ZpfGtkBenchmark::run(GtkWindow *parent) {
  ZpfGtkModal modal(0);
  modal_ = &modal;
  modal.instead = [this] {
    reject();
  };
  // Polled every 100 ms while the window is open, the first run started at
  // once, as Qt's timer and its first restart.
  if (bench_) {
    poll_ = g_timeout_add(100, polled, this);
    first_ = g_idle_add(
        [](gpointer self) -> gboolean {
          return zpfBarrier([&]() -> gboolean {
            auto &dialog = *static_cast<ZpfGtkBenchmark *>(self);
            dialog.first_ = 0;
            dialog.control(ZPF_BENCH_EVENT_RESTART);
            return G_SOURCE_REMOVE;
          });
        },
        this);
  }
  modal.run(window(), parent);
  for (guint *source : {&poll_, &first_})
    if (*source) {
      g_source_remove(*source);
      *source = 0;
    }
  modal_ = nullptr;
}

void ZpfGtkBenchmark::reject() {
  if (bench_)
    return control(ZPF_BENCH_EVENT_CLOSE);
  close();
}

void ZpfGtkBenchmark::close() {
  if (modal_)
    modal_->finishWith(0);
}

ZpfmBenchOptions ZpfGtkBenchmark::options() const {
  auto o = info_.defaults;
  int64_t *const fields[] = {&o.dictionary, &o.threads, &o.passes};
  GtkWidget *const lists[] = {dictionary_, threads_, passes_};
  for (int k = 0; k < 3; ++k) {
    const guint selected = gtk_drop_down_get_selected(GTK_DROP_DOWN(lists[k]));
    if (selected < values_[k].size())
      *fields[k] = values_[k][selected];
  }
  return o;
}

void ZpfGtkBenchmark::memory() {
  auto o = options();
  // Upstream's label, then the memory a run needs and the RAM when the
  // system gives it (zpf_benchmark_usage_text).
  const auto required = ZPF_CALL(link_, benchmark_memory)(&o);
  gtk_label_set_text(GTK_LABEL(memory_),
                     (zpfTr("Memory usage:") + "\n" +
                      (required < 0 ? zpfEngineError(required)
                                    : zpfCoreText(zpf_benchmark_usage_text, required, info_.ram_bytes)))
                         .c_str());
}

// The run as the core runs it (zpf_benchmark_control): each event with the
// run as just read, then what the controller asks for.
void ZpfGtkBenchmark::control(int64_t event, int64_t started) {
  if (!bench_)
    return;
  ZpfmBenchSnapshot s{};
  std::string scratch;
  const auto read = event == ZPF_BENCH_EVENT_STARTED ? started
                    : ZPF_HAS(link_, benchmark_poll_text)
                        ? ZPF_CALL(link_, benchmark_poll_text)(bench_, &s, zpfTextLookup, &scratch)
                        : ZPF_CALL(link_, benchmark_poll)(bench_, &s);
  auto o = options();
  const auto r =
      zpf_benchmark_control(&control_, event, read, &s, &o, availableMemory.value_or(info_.ram_bytes));
  if (r != ZPFM_OK) {
    gtk_label_set_text(GTK_LABEL(error_), zpfEngineError(r).c_str());
    return;
  }
  if (control_.stop_run)
    ZPF_CALL(link_, benchmark_stop)(bench_);
  gtk_widget_set_sensitive(stop_, control_.stop != 0);
  const std::string status = zpfCoreText(zpf_benchmark_control_text, &control_);
  gtk_label_set_text(GTK_LABEL(error_), status.c_str());
  if (control_.clear)
    results(nullptr);
  if (control_.show)
    results(&s);
  if (control_.box) {
    zpfBox(window(), zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE), status);
    return control(ZPF_BENCH_EVENT_SHOWN);
  }
  if (control_.start_run) {
    // The run as chosen; a probe may shorten it (seams.h).
    ZpfmBenchOptions chosen = o;
    if (zpfGtkSeams().benchmarking)
      zpfGtkSeams().benchmarking(&chosen);
    return control(ZPF_BENCH_EVENT_STARTED, ZPF_CALL(link_, benchmark_start)(bench_, &chosen));
  }
  if (control_.close)
    close();
}

// A run's results, or with none the "..." and the empty log and time a run
// starts with.
void ZpfGtkBenchmark::results(const ZpfmBenchSnapshot *shown) {
  const auto set = [](GtkWidget *cell, const std::string &text) {
    gtk_label_set_text(GTK_LABEL(cell), text.c_str());
  };
  if (!shown) {
    for (auto &row : cells_)
      for (GtkWidget *cell : row)
        set(cell, "...");
    for (GtkWidget *cell : total_)
      set(cell, "...");
    set(log_, "");
    set(elapsed_, "");
    return;
  }
  const auto &s = *shown;
  set(elapsed_, zpfCoreText(zpf_benchmark_elapsed_text, &s));
  set(finished_, std::to_string(s.passes) + " /");
  set(log_, s.log ? s.log : "");
  for (int d = 0; d < 2; ++d)
    for (int r = 0; r < 2; ++r) {
      const auto &v = r ? s.resulting[d] : s.current[d];
      const std::string text[] = {zpfCoreText(zpf_benchmark_data_size_text, v.size),
                                  zpfArg(zpfTr("%1 KB/s"), {std::to_string(v.speed >> 10)}),
                                  std::to_string(v.usage) + "%", rating(v.rating_per_usage),
                                  rating(v.rating)};
      for (int c = 0; c < 5; ++c)
        set(cells_[2 * d + r][c], v.samples ? text[c] : "...");
    }
  set(total_[0], s.total.samples ? std::to_string(s.total.usage) + "%" : "...");
  set(total_[1], s.total.samples ? rating(s.total.rating_per_usage) : "...");
  set(total_[2], s.total.samples ? rating(s.total.rating) : "...");
}
