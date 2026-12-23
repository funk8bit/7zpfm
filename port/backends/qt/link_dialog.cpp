#include "os_names.h"
#include "engine_text.h"
#include "engine_error.h"
#include "plain_message.h"
#include "operations.h"
#include "folder_model.h"
#include "engine_link.h"
#include "localisation.h"
#include "link/zpfm_link.h"
#include <QDialog>
#include <QVBoxLayout>
#include <QHBoxLayout>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QRadioButton>
#include <QGroupBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QMessageBox>
#include <QEventLoop>
#include <memory>

// Link as the core plans it (zpf_command_plan, upstream's LinkDialog.cpp):
// the dialog over the core's proposal for the item, open while the plan gives
// it again (an empty Link from, or a box over it saying why a link was not
// made), and the panel listed again once a link is made.
void zpfLinkDialog(const ZpfEngineLink *, ZpfFolderModel *model, ZpfFolderModel *other, QWidget *parent) {
  const QString source = model->folderPath();
  QComboBox *from = nullptr, *to = nullptr;
  QRadioButton *hard = nullptr;
  QEventLoop *waiting = nullptr;
  bool pressed = false;
  // Link from as typed, which the core cannot take when it holds a NUL: the
  // run then says so.
  int64_t typing = ZPFM_OK;
  // The dialog, open across the plan's steps; gone before what it uses.
  std::unique_ptr<QDialog> shown;
  // The dialog, made at the plan's first dialog step, for the item it names.
  const auto make = [&](const ZpfPlanStep &step) {
    const QByteArray selected(step.name), destination(step.text);
    // What 7zFM's Link proposes for the item (zpf_link_proposal): a link is
    // opened to change it, anything else to make a new link to it.
    const auto proposed = [&](int64_t field) {
      return zpfCoreText(zpf_link_proposal, selected.constData(),
                         destination.isEmpty() ? nullptr : destination.constData(), field);
    };
    shown.reset(new QDialog(parent));
    QDialog &dialog = *shown;
    dialog.setObjectName("ZpfLinkDialog");
    dialog.setWindowModality(Qt::ApplicationModal);
    zpfSetWindowTitle(&dialog, QString::fromUtf8(step.title));
    auto *layout = new QVBoxLayout(&dialog);
    auto field = [&](const QString &label, const char *id, const QString &initial) {
      auto *caption = new QLabel(label, &dialog);
      layout->addWidget(caption);
      auto *row = new QHBoxLayout;
      auto *combo = new QComboBox(&dialog);
      combo->setObjectName(id);
      combo->setEditable(true);
      // A text, no list, as upstream's: Enter adds nothing.
      combo->setInsertPolicy(QComboBox::NoInsert);
      combo->setEditText(initial);
      caption->setBuddy(combo);
      auto *browse = new QPushButton(zpfTr("..."), &dialog);
      browse->setAccessibleName(label);
      row->addWidget(combo, 1);
      row->addWidget(browse);
      layout->addLayout(row);
      QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, combo] {
        const auto chosen = QFileDialog::getExistingDirectory(
            &dialog, zpfTr("Specify a location for output folder"), zpfChooserStart(combo->currentText()));
        if (!chosen.isEmpty())
          combo->setEditText(chosen.endsWith('/') ? chosen : chosen + '/');
      });
      return combo;
    };
    from = field(zpfTr("Link from:"), "ZpfLinkFrom", proposed(ZPF_LINK_FROM));
    to = field(zpfTr("Link to:"), "ZpfLinkTo", proposed(ZPF_LINK_TO));
    // A selected link's target as it stands (IDT_LINK_PATH_TO_CUR); names on
    // disk are never rich text.
    auto *current = new QLabel(proposed(ZPF_LINK_CURRENT), &dialog);
    current->setObjectName("ZpfLinkCurrent");
    current->setTextFormat(Qt::PlainText);
    layout->addWidget(current);
    auto *group = new QGroupBox(zpfTr("Link Type"), &dialog);
    auto *types = new QVBoxLayout(group);
    hard = new QRadioButton(zpfTr("Hard Link"), group);
    hard->setObjectName("ZpfLinkHard");
    types->addWidget(hard);
    auto *symbolic = new QRadioButton(zpfTr("Symbolic Link"), group);
    symbolic->setObjectName("ZpfLinkSymbolic");
    types->addWidget(symbolic);
    // The type 7zFM proposes (zpf_link_default_kind).
    hard->setChecked(zpf_link_default_kind(selected.constData()) == ZPF_LINK_HARD);
    symbolic->setChecked(!hard->isChecked());
    hard->setEnabled(zpf_link_caps() & ZPF_LINK_CAP_HARD);
    symbolic->setEnabled(zpf_link_caps() & ZPF_LINK_CAP_SYMBOLIC);
    layout->addWidget(group);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, &dialog);
    auto *create = buttons->addButton(zpfTr("Link"), QDialogButtonBox::AcceptRole);
    create->setObjectName("ZpfLinkCreate");
    create->setDefault(true);
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    // Link ends the wait with the dialog still open; Cancel, Escape and the
    // window's close button close it.
    QObject::connect(create, &QPushButton::clicked, &dialog, [&] {
      pressed = true;
      if (waiting)
        waiting->quit();
    });
    QObject::connect(&dialog, &QDialog::finished, &dialog, [&] {
      if (waiting)
        waiting->quit();
    });
    dialog.resize(560, 300);
  };
  zpfFollowPlan(
      parent, QStringLiteral("7zpfm"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model->commandPlan("IDM_LINK", other, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfCritical(shown ? shown.get() : parent, QString::fromUtf8(step.title),
                      QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_RUN) {
          // The fields as typed; the core takes the link's folder and name from them.
          QByteArray target;
          int64_t result = typing;
          if (result == ZPFM_OK)
            result = zpfEngineText(to->currentText(), &target);
          if (result == ZPFM_OK)
            result = zpf_link_create_path(step.path, step.name, target.constData(),
                                          hard->isChecked() ? ZPF_LINK_HARD : ZPF_LINK_SYMBOLIC);
          return result;
        }
        if (!shown)
          make(step);
        QEventLoop loop;
        pressed = false;
        waiting = &loop;
        shown->show();
        loop.exec();
        waiting = nullptr;
        if (!pressed)
          return ZPF_PLAN_CANCEL;
        QString typed = from->currentText();
        typing = zpfEngineText(typed, given);
        if (typing != ZPFM_OK)
          *given = typed.replace(QChar(0), QChar::ReplacementCharacter).toUtf8();
        return ZPF_PLAN_OK;
      },
      [&](const ZpfPlanStep &) {
        shown->hide();
        QString error;
        if (model->folderPath() == source && !model->refresh(&error))
          zpfWarning(parent, zpfTr("Link created; refresh failed"), error);
      });
}
