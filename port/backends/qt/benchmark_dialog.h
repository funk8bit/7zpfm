#pragma once
#include "engine_link.h"
#include <QDialog>
class QComboBox;
class QLabel;
class QPushButton;
class QTimer;
class ZpfBenchmarkDialog final : public QDialog {
public:
  explicit ZpfBenchmarkDialog(const ZpfEngineLink *link, QWidget *parent = nullptr);
  ~ZpfBenchmarkDialog() override;
  void reject() override;
  // Whether the run was going on when last read.
  bool running() const { return control_.state == ZPFM_BENCH_RUNNING; }

private:
  const ZpfEngineLink *link_;
  ZpfmBenchmark *bench_ = nullptr;
  ZpfmBenchInfo info_{};
  QComboBox *dictionary_, *threads_, *passes_;
  QLabel *memory_, *elapsed_, *finished_, *error_, *log_, *cells_[4][5], *total_[3];
  QPushButton *restart_, *stop_;
  QTimer *timer_;
  // The run's states, the core's (zpf_benchmark_control).
  ZpfBenchControl control_{};
  ZpfmBenchOptions options() const;
  void control(int64_t event, int64_t started = ZPFM_OK);
  void results(const ZpfmBenchSnapshot *shown);
  void memory();
};
