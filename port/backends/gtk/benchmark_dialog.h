/* benchmark_dialog.h — Benchmark ("IDM_BENCHMARK"), as Qt's
 * benchmark_dialog.cpp: upstream's BenchmarkDialog over the engine's run,
 * its choices and words the core's (zpf_benchmark_choice and the other
 * zpf_benchmark_* texts), its run the core's controller
 * (zpf_benchmark_control), polled every 100 ms while the window is open.
 *
 * The window ("benchmarkDialog", titled "Benchmark"), its widgets named as
 * Qt's: the choices ("dictionary", "threads", "passes"), the memory and the
 * threads the process may use ("memory", "hardware"), Restart and Stop
 * ("restart", "stop"), the headings ("heading0" to "heading4"), the cells
 * ("cell<row>_<column>": Compressing's Current and Resulting rows 0 and 1,
 * Decompressing's 2 and 3) in the frames "Compressing" and "Decompressing",
 * the status line ("error"), the elapsed time and the passes finished
 * ("elapsed", "finished"), the Total Rating ("total0" to "total2"), the
 * log ("frequencyLog"), the CPU, the system and the version ("cpu",
 * "system", "version"), Help and Cancel ("help", "cancel"). Cancel, Escape
 * and the close button stop the run and close the window once it has
 * ended; a refused or failed run is said in a box titled "7-Zip". */
#ifndef ZPF_GTK_BENCHMARK_DIALOG_H
#define ZPF_GTK_BENCHMARK_DIALOG_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/text/zpfm_text.h"

#include <cstdint>
#include <optional>
#include <vector>

class ZpfGtkModal;

class ZpfGtkBenchmark {
public:
  explicit ZpfGtkBenchmark(const ZpfEngineLink *link);
  ~ZpfGtkBenchmark();
  ZpfGtkBenchmark(const ZpfGtkBenchmark &) = delete;
  ZpfGtkBenchmark &operator=(const ZpfGtkBenchmark &) = delete;
  // The dialog a window shows, or NULL (the tests' and the adapter's way
  // in).
  static ZpfGtkBenchmark *of(GtkWindow *window);
  GtkWindow *window() const { return GTK_WINDOW(window_); }
  // Shows the window modal over parent, its first run starting, until it
  // closes.
  void run(GtkWindow *parent);
  // Whether the run was going on when last read.
  bool running() const { return control_.state == ZPFM_BENCH_RUNNING; }
  // The RAM a run is fitted to when set (a test's own figure, as Swift's
  // availableMemory), else the system's (ZpfmBenchInfo's ram_bytes).
  std::optional<int64_t> availableMemory;

private:
  ZpfmBenchOptions options() const;
  void control(int64_t event, int64_t started = ZPFM_OK);
  void results(const ZpfmBenchSnapshot *shown);
  void memory();
  // Cancel, Escape and the close button: the run stops, then the window
  // closes; it closes at once without a run.
  void reject();
  void close();
  static gboolean polled(gpointer self);
  const ZpfEngineLink *link_;
  ZpfmBenchmark *bench_ = nullptr;
  ZpfmBenchInfo info_{};
  GtkWidget *window_ = nullptr, *dictionary_ = nullptr, *threads_ = nullptr, *passes_ = nullptr,
            *memory_ = nullptr, *elapsed_ = nullptr, *finished_ = nullptr, *error_ = nullptr, *log_ = nullptr,
            *cells_[4][5] = {}, *total_[3] = {}, *restart_ = nullptr, *stop_ = nullptr;
  // Each choice list's values, in its rows' order.
  std::vector<int64_t> values_[3];
  guint poll_ = 0, first_ = 0;
  ZpfGtkModal *modal_ = nullptr;
  // The run's states, the core's (zpf_benchmark_control).
  ZpfBenchControl control_{};
};

#endif
