#include "plain_message.h"
#include "../../abi/text/zpfm_text.h"
#include "localisation.h"
// Fixed labels supplied by the presentation core; data rows are kept verbatim.
namespace {
[[maybe_unused]] const char *const replaceSources[] = {
    QT_TRANSLATE_NOOP("7zpfm", "Confirm File Replace"),
    QT_TRANSLATE_NOOP("7zpfm", "Destination folder already contains processed file."),
    QT_TRANSLATE_NOOP("7zpfm", "Would you like to replace the existing file"),
    QT_TRANSLATE_NOOP("7zpfm", "with this one?"),
    QT_TRANSLATE_NOOP("7zpfm", "&Yes"),
    QT_TRANSLATE_NOOP("7zpfm", "Yes to &All"),
    QT_TRANSLATE_NOOP("7zpfm", "A&uto Rename"),
    QT_TRANSLATE_NOOP("7zpfm", "&No"),
    QT_TRANSLATE_NOOP("7zpfm", "No to A&ll"),
    QT_TRANSLATE_NOOP("7zpfm", "&Cancel"),
};
}
#include "replace_dialog.h"
#include "operation_worker.h"
#include "../../abi/options/zpfm_options.h"
#include <QDateTime>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>
#include <QGridLayout>
#include <QStyle>
#include <new>
ZpfReplaceDialog::ZpfReplaceDialog(bool extras, bool no, QWidget *parent) : QDialog(parent) {
  if (zpf_replace_open(ZPF_REPLACE_ABI_VERSION, extras, no, &model))
    throw std::bad_alloc();
  zpfSetWindowTitle(this, zpfTr(zpf_replace_title()));
  setModal(true);
  auto *layout = new QVBoxLayout(this);
  auto label = [&](int i) {
    auto *l = new QLabel(zpfTr(zpf_replace_label(i)), this);
    l->setObjectName(QString("prompt%1").arg(i));
    l->setTextFormat(Qt::PlainText);
    layout->addWidget(l);
  };
  label(0);
  layout->addSpacing(12);
  label(1);
  for (int i = 0; i < 2; ++i) {
    if (i)
      label(2);
    auto *row = new QHBoxLayout;
    auto *icon = new QLabel(this);
    icon->setObjectName(QString("icon%1").arg(i));
    icon->setPixmap(style()->standardIcon(QStyle::SP_FileIcon).pixmap(32, 32));
    row->addWidget(icon, 0, Qt::AlignTop);
    files[i] = new QLabel(this);
    files[i]->setObjectName(i ? "incoming" : "existing");
    files[i]->setTextFormat(Qt::PlainText);
    files[i]->setTextInteractionFlags(Qt::TextSelectableByMouse);
    row->addWidget(files[i], 1);
    layout->addLayout(row);
    layout->addSpacing(16);
  }
  auto *grid = new QGridLayout;
  grid->setObjectName("actions");
  grid->setColumnStretch(0, 1);
  zpf_replace_info info{};
  zpf_replace_info_get(model, &info);
  for (int i = 0; i < ZPF_R_ACTION_COUNT; ++i) {
    auto *b = buttons[i] = new QPushButton(zpfTr(zpf_replace_button(i)), this);
    b->setObjectName(QString("action%1").arg(i));
    grid->addWidget(b, i / 3, 1 + i % 3);
    b->setVisible(extras || (i != ZPF_R_YES_ALL && i != ZPF_R_NO_ALL && i != ZPF_R_AUTO_RENAME));
    b->setDefault(i == info.default_action);
    b->setAutoDefault(false);
    b->setEnabled(false);
    connect(b, &QPushButton::clicked, this, [this, i] { choose(i); });
  }
  layout->addLayout(grid);
  resize(540, 350);
}
ZpfReplaceDialog::~ZpfReplaceDialog() {
  zpf_replace_close(model);
}
int ZpfReplaceDialog::begin(const zpf_replace_file &a, const zpf_replace_file &b) {
  int64_t result;
  QByteArray scratch;
  int error = zpf_replace_begin_text(model, &a, &b, &result, zpfTextLookup, &scratch);
  if (error)
    return error;
  for (int i = 0; i < 2; ++i)
    files[i]->setText(QString::fromUtf8(zpf_replace_file_text(model, i)));
  for (auto *button : buttons)
    button->setEnabled(result == ZPF_R_ASK);
  setResult(QDialog::Rejected);
  zpf_replace_info info{};
  zpf_replace_info_get(model, &info);
  buttons[info.default_action]->setFocus();
  return int(result);
}
int64_t ZpfReplaceDialog::askFromWorker(const ZpfReplaceQuestion &q) {
  int64_t answer = ZPF_R_ABORT;
  QMetaObject::invokeMethod(
      this,
      [&] {
        // Each time as the core words it (zpf_replace_time), in UTC when
        // View > Time > UTC is on, as the panels read it (zpf_panel_options)
        // from the store the password question reads; a preference that
        // cannot be read is the panels' to say, its default shown here.
        ZpfPanelOptions shown{};
        const char *failed = nullptr;
        zpf_panel_options(zpfPasswordSettings().get, &shown, &failed);
        const auto when = [&](int64_t seconds) {
          char text[32];
          return q.timesKnown && zpf_replace_time(seconds, shown.time_utc, text, sizeof text) > 0
                     ? QByteArray(text)
                     : QByteArray();
        };
        const QByteArray existingTime = when(q.existingTime), incomingTime = when(q.incomingTime);
        const zpf_replace_file existing{q.existing, q.existingSize,
                                        existingTime.isEmpty() ? nullptr : existingTime.constData()};
        const zpf_replace_file incoming{q.incoming, q.incomingSize,
                                        incomingTime.isEmpty() ? nullptr : incomingTime.constData()};
        // A question the model could not word (out of memory) is the
        // operation's failure, not a Cancel.
        const int asked = begin(existing, incoming);
        if (asked < 0) {
          answer = asked;
          return;
        }
        if (asked == ZPF_R_ASK)
          exec();
        answer = decision();
      },
      Qt::BlockingQueuedConnection);
  return answer;
}
int64_t ZpfReplaceDialog::decision() const {
  int64_t d = ZPF_R_ABORT;
  zpf_replace_decision(model, &d);
  return d;
}
void ZpfReplaceDialog::choose(int action) {
  int64_t d;
  if (zpf_replace_choose(model, action, &d))
    return;
  for (auto *b : buttons)
    b->setEnabled(false);
  done(d == ZPF_R_ABORT ? QDialog::Rejected : QDialog::Accepted);
}
void ZpfReplaceDialog::reject() {
  if (decision() == ZPF_R_ASK)
    choose(ZPF_R_CANCEL);
  // Also permit closing an uninitialised dialog (there is no pending conflict).
  QDialog::reject();
}
