#include "../../abi/text/zpfm_text.h"
#include "localisation.h"
#include "benchmark_dialog.h"
#include "engine_error.h"
#include "plain_message.h"
#include "literal_combo.h"
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QTimer>
#include <QGridLayout>
#include <QGroupBox>
#include <QMessageBox>

namespace {
QString rating(int64_t n) {
  return zpfCoreText(zpf_benchmark_rating_text, n);
}
} // namespace
ZpfBenchmarkDialog::ZpfBenchmarkDialog(const ZpfEngineLink *link, QWidget *parent)
    : QDialog(parent), link_(link) {
  zpfSetWindowTitle(this, zpfTr("Benchmark"));
  setObjectName("Benchmark");
  resize(900, 520);
  auto *outer = new QGridLayout(this);
  auto *left = new QGridLayout;
  outer->addLayout(left, 0, 0);
  log_ = new QLabel;
  log_->setObjectName("frequencyLog");
  log_->setAlignment(Qt::AlignTop | Qt::AlignLeft);
  // As upstream's (SS_LEFTNOWORDWRAP): the columns line up. At least 200
  // wide and as wide as its lines, as GTK's: a wider log widens the window,
  // not cut at its edge.
  log_->setWordWrap(false);
  outer->addWidget(log_, 0, 1);
  outer->setColumnMinimumWidth(1, 200);
  auto combo = [&](const char *name) {
    auto *c = new ZpfLiteralComboBox;
    c->setObjectName(name);
    return c;
  };
  dictionary_ = combo("dictionary");
  threads_ = combo("threads");
  passes_ = combo("passes");
  auto label = [&](const QString &s, const char *name) {
    auto *l = new QLabel(s);
    l->setObjectName(name);
    return l;
  };
  auto *dictLabel = label(zpfTr("&Dictionary size:"), "dictionaryLabel");
  dictLabel->setBuddy(dictionary_);
  auto *threadLabel = label(zpfTr("&Number of CPU threads:"), "threadsLabel");
  threadLabel->setBuddy(threads_);
  left->addWidget(dictLabel, 0, 0);
  left->addWidget(dictionary_, 0, 1);
  left->addWidget(threadLabel, 1, 0);
  left->addWidget(threads_, 1, 1);
  memory_ = label("", "memory");
  left->addWidget(memory_, 0, 2);
  auto *hardware = label("", "hardware");
  left->addWidget(hardware, 1, 2);
  restart_ = new QPushButton(zpfTr("&Restart"));
  restart_->setObjectName("restart");
  restart_->setDefault(true);
  stop_ = new QPushButton(zpfTr("&Stop"));
  stop_->setObjectName("stop");
  left->addWidget(restart_, 0, 3);
  left->addWidget(stop_, 1, 3);
  const QStringList headings = {zpfTr("Size"), zpfTr("Speed"), zpfTr("CPU Usage"), zpfTr("Rating / Usage"),
                                zpfTr("Rating")};
  auto *table = new QGridLayout;
  for (int c = 0; c < 5; ++c) {
    auto *l = label(headings[c], qPrintable(QString("heading%1").arg(c)));
    l->setAlignment(Qt::AlignRight);
    table->addWidget(l, 0, c + 1);
  }
  for (int d = 0; d < 2; ++d) {
    auto *group = new QGroupBox(d ? zpfTr("Decompressing") : zpfTr("Compressing"));
    auto *grid = new QGridLayout(group);
    for (int r = 0; r < 2; ++r) {
      grid->addWidget(new QLabel(r ? zpfTr("Resulting") : zpfTr("Current")), r, 0);
      for (int c = 0; c < 5; ++c) {
        auto *l = label("...", qPrintable(QString("cell%1_%2").arg(d * 2 + r).arg(c)));
        l->setAlignment(Qt::AlignRight);
        cells_[d * 2 + r][c] = l;
        grid->addWidget(l, r, c + 1);
      }
    }
    table->addWidget(group, d + 1, 0, 1, 6);
  }
  left->addLayout(table, 2, 0, 1, 4);
  error_ = label("", "error");
  left->addWidget(error_, 3, 0, 1, 4);
  elapsed_ = label(zpfTr("%1 s").arg(0), "elapsed");
  finished_ = label("0 /", "finished");
  left->addWidget(new QLabel(zpfTr("Elapsed time:")), 4, 0);
  left->addWidget(elapsed_, 4, 1);
  left->addWidget(new QLabel(zpfTr("Passes:")), 5, 0);
  left->addWidget(finished_, 5, 1);
  left->addWidget(passes_, 6, 0);
  auto *total = new QGroupBox(zpfTr("Total Rating"));
  auto *tg = new QGridLayout(total);
  for (int c = 0; c < 3; ++c) {
    total_[c] = label("...", qPrintable(QString("total%1").arg(c)));
    tg->addWidget(total_[c], 0, c);
  }
  left->addWidget(total, 4, 2, 3, 2);
  auto *cpu = label("", "cpu");
  cpu->setWordWrap(true);
  left->addWidget(cpu, 7, 0, 1, 4);
  auto *system = label("", "system");
  system->setWordWrap(true);
  left->addWidget(system, 8, 0, 1, 3);
  auto *version = label("", "version");
  left->addWidget(version, 8, 3);
  auto *help = new QPushButton(zpfTr("&Help"));
  help->setObjectName("help");
  auto *cancel = new QPushButton(zpfTr("Cancel"));
  cancel->setObjectName("cancel");
  left->addWidget(help, 9, 2);
  left->addWidget(cancel, 9, 3);
  connect(help, &QPushButton::clicked, this, [this] { zpfShowHelp(this, "benchmark"); });
  connect(cancel, &QPushButton::clicked, this, &ZpfBenchmarkDialog::reject);
  connect(restart_, &QPushButton::clicked, this, [this] { control(ZPF_BENCH_EVENT_RESTART); });
  connect(stop_, &QPushButton::clicked, this, [this] { control(ZPF_BENCH_EVENT_STOP); });
  timer_ = new QTimer(this);
  timer_->setInterval(100);
  connect(timer_, &QTimer::timeout, this, [this] { control(ZPF_BENCH_EVENT_POLL); });
  int64_t result = ZPF_CALL(link_, benchmark_open)(&bench_);
  if (result != ZPFM_OK) {
    error_->setText(zpfTr("Cannot create benchmark: %1").arg(zpfEngineError(result)));
    restart_->setEnabled(false);
    stop_->setEnabled(false);
    return;
  }
  ZPF_CALL(link_, benchmark_info)(bench_, &info_);
  // Upstream's choices (zpf_benchmark_choice) and their words.
  for (int64_t i = 0, d; (d = zpf_benchmark_choice(&info_, ZPF_BENCH_LIST_DICTIONARY, i)) != 0; ++i)
    dictionary_->addItem(zpfCoreText(zpf_benchmark_size_text, d), QVariant::fromValue<qlonglong>(d));
  for (int64_t i = 0, n; (n = zpf_benchmark_choice(&info_, ZPF_BENCH_LIST_THREADS, i)) != 0; ++i)
    threads_->addItem(QString::number(n), QVariant::fromValue<qlonglong>(n));
  for (int64_t i = 0, n; (n = zpf_benchmark_choice(&info_, ZPF_BENCH_LIST_PASSES, i)) != 0; ++i)
    passes_->addItem(QString::number(n), QVariant::fromValue<qlonglong>(n));
  dictionary_->setCurrentIndex(
      dictionary_->findData(QVariant::fromValue<qlonglong>(info_.defaults.dictionary)));
  threads_->setCurrentIndex(threads_->findData(QVariant::fromValue<qlonglong>(info_.defaults.threads)));
  passes_->setCurrentIndex(passes_->findData(QVariant::fromValue<qlonglong>(info_.defaults.passes)));
  hardware->setText(zpfCoreText(zpf_benchmark_threads_text));
  cpu->setText(QString::fromUtf8(info_.cpu));
  system->setText(QString::fromUtf8(info_.system));
  version->setText(QString::fromUtf8(info_.version));
  for (auto *c : {dictionary_, threads_, passes_})
    connect(c, &QComboBox::currentIndexChanged, this, [this] {
      memory();
      control(ZPF_BENCH_EVENT_RESTART);
    });
  memory();
  timer_->start();
  QTimer::singleShot(0, this, [this] { control(ZPF_BENCH_EVENT_RESTART); });
}
ZpfBenchmarkDialog::~ZpfBenchmarkDialog() {
  ZPF_CALL(link_, benchmark_close)(bench_);
}
ZpfmBenchOptions ZpfBenchmarkDialog::options() const {
  auto o = info_.defaults;
  o.dictionary = dictionary_->currentData().toLongLong();
  o.threads = threads_->currentData().toLongLong();
  o.passes = passes_->currentData().toLongLong();
  return o;
}
void ZpfBenchmarkDialog::memory() {
  auto o = options();
  // Upstream's label, then the memory a run needs and the RAM when the
  // system gives it (zpf_benchmark_usage_text), isolated left to right: the
  // label takes its direction from its first letter, the caption's.
  const auto required = ZPF_CALL(link_, benchmark_memory)(&o);
  memory_->setText(zpfTr("Memory usage:") + "\n" +
                   (required < 0 ? zpfEngineError(required)
                                 : ZpfLiteralDelegate::isolatedText(
                                       zpfCoreText(zpf_benchmark_usage_text, required, info_.ram_bytes))));
}
void ZpfBenchmarkDialog::reject() {
  if (bench_)
    return control(ZPF_BENCH_EVENT_CLOSE);
  QDialog::reject();
}
// The run as the core runs it (zpf_benchmark_control): each event with the
// run as just read, then what the controller asks for.
void ZpfBenchmarkDialog::control(int64_t event, int64_t started) {
  if (!bench_)
    return;
  ZpfmBenchSnapshot s{};
  QByteArray scratch;
  const auto read = event == ZPF_BENCH_EVENT_STARTED ? started
                    : ZPF_HAS(link_, benchmark_poll_text)
                        ? ZPF_CALL(link_, benchmark_poll_text)(bench_, &s, zpfTextLookup, &scratch)
                        : ZPF_CALL(link_, benchmark_poll)(bench_, &s);
  auto o = options();
  const auto r = zpf_benchmark_control(&control_, event, read, &s, &o, info_.ram_bytes);
  if (r != ZPFM_OK) {
    error_->setText(zpfEngineError(r));
    return;
  }
  if (control_.stop_run)
    ZPF_CALL(link_, benchmark_stop)(bench_);
  stop_->setEnabled(control_.stop);
  error_->setText(zpfCoreText(zpf_benchmark_control_text, &control_));
  if (control_.clear)
    results(nullptr);
  if (control_.show)
    results(&s);
  if (control_.box) {
    zpfCritical(this, zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE), error_->text());
    return control(ZPF_BENCH_EVENT_SHOWN);
  }
  if (control_.start_run)
    return control(ZPF_BENCH_EVENT_STARTED, ZPF_CALL(link_, benchmark_start)(bench_, &o));
  if (control_.close)
    QDialog::reject();
}
// A run's results, or with none the "..." and the empty log and time a run
// starts with.
void ZpfBenchmarkDialog::results(const ZpfmBenchSnapshot *shown) {
  if (!shown) {
    for (auto &row : cells_)
      for (auto *cell : row)
        cell->setText("...");
    for (auto *cell : total_)
      cell->setText("...");
    log_->clear();
    elapsed_->clear();
    return;
  }
  const auto &s = *shown;
  elapsed_->setText(zpfCoreText(zpf_benchmark_elapsed_text, &s));
  finished_->setText(QString("%1 /").arg(s.passes));
  log_->setText(QString::fromUtf8(s.log));
  for (int d = 0; d < 2; ++d)
    for (int r = 0; r < 2; ++r) {
      const auto &v = r ? s.resulting[d] : s.current[d];
      QStringList text = {zpfCoreText(zpf_benchmark_data_size_text, v.size),
                          zpfTr("%1 KB/s").arg(v.speed >> 10), QString::number(v.usage) + "%",
                          rating(v.rating_per_usage), rating(v.rating)};
      for (int c = 0; c < 5; ++c)
        cells_[2 * d + r][c]->setText(v.samples ? text[c] : "...");
    }
  total_[0]->setText(s.total.samples ? QString::number(s.total.usage) + "%" : "...");
  total_[1]->setText(s.total.samples ? rating(s.total.rating_per_usage) : "...");
  total_[2]->setText(s.total.samples ? rating(s.total.rating) : "...");
}
