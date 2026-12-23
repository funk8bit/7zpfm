// Split File and Combine Files (Swift's FileParts.swift).
#include "os_names.h"
#include "engine_error.h"
#include "engine_text.h"
#include "operation_worker.h"
#include "plain_message.h"
#include "literal_combo.h"
#include "operations.h"
#include "localisation.h"
#include "folder_model.h"
#include "progress_dialog.h"
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <QFileDialog>
#include <QDialogButtonBox>
#include <QEventLoop>
#include <QVBoxLayout>
#include <memory>
#include "../../abi/parts/zpfm_file_parts.h"
// Split File and Combine Files as the core plans them (zpf_command_plan,
// upstream's PanelSplitFile.cpp): the dialog over the plan's proposal, open
// while the plan reads its fields and says an incorrect size over it; the
// boxes that end the command, a folder off disk's and a selection other than
// one file's too, the 100 volumes' question, the run, whose failure names its
// file, and the panel listed again.
void zpfFilePartsDialog(const ZpfEngineLink *, ZpfFolderModel *model, bool split, QWidget *parent,
                        ZpfFolderModel *other) {
  const QString folder = model->folderPath(), app = zpfFrontendText(ZPF_FRONTEND_TEXT_APP_TITLE);
  // A selection that cannot be counted starts nothing, said, as GTK's names;
  // any other count is the plan's.
  int64_t counted = ZPFM_OK;
  model->selCount(ZPFM_SEL_OPERATED, &counted);
  if (counted != ZPFM_OK) {
    zpfCritical(parent, app, zpfEngineError(counted));
    return;
  }
  QComboBox *dest = nullptr, *sizes = nullptr;
  QEventLoop *waiting = nullptr;
  bool pressed = false;
  // The volume sizes as typed at OK, which the plan reads after the folder.
  QByteArray typedSizes;
  // The dialog, open across the plan's steps that read it or say something
  // over it; gone before what it uses.
  std::unique_ptr<QDialog> shown;
  // The dialog, made at the plan's first dialog step, as upstream's: Split's
  // with its volume sizes, Combine's with its information.
  const auto make = [&](const ZpfPlanStep &step) {
    shown.reset(new QDialog(parent));
    QDialog &input = *shown;
    input.setObjectName("ZpfFilePartsDestination");
    input.setWindowModality(Qt::ApplicationModal);
    zpfSetWindowTitle(&input, QString::fromUtf8(step.title));
    auto *layout = new QVBoxLayout(&input);
    layout->addWidget(new QLabel(split ? zpfTr("Split to:") : zpfTr("Combine to:"), &input));
    auto *row = new QHBoxLayout;
    dest = new QComboBox(&input);
    dest->setObjectName("partsPath");
    dest->setEditable(true);
    // A text, no list, as upstream's: Enter adds nothing.
    dest->setInsertPolicy(QComboBox::NoInsert);
    dest->setEditText(QString::fromUtf8(step.path));
    row->addWidget(dest);
    auto *browse = new QPushButton("...", &input);
    row->addWidget(browse);
    layout->addLayout(row);
    QObject::connect(browse, &QPushButton::clicked, &input, [&input, &dest] {
      auto path = QFileDialog::getExistingDirectory(&input, zpfTr("Specify a location for output folder"),
                                                    zpfChooserStart(dest->currentText()));
      if (!path.isEmpty())
        dest->setEditText(path.endsWith('/') ? path : path + '/');
    });
    if (split) {
      layout->addWidget(new QLabel(zpfTr("Split to volumes,  bytes:"), &input));
      sizes = new QComboBox(&input);
      sizes->setObjectName("partsSizes");
      sizes->setEditable(true);
      for (int64_t i = 0;; ++i) {
        const QByteArray choice = zpfSizedBytes(
            [i](char *out, int64_t capacity) { return zpf_volume_size_choice(i, out, capacity); });
        if (choice.isEmpty())
          break;
        sizes->addItem(QString::fromUtf8(choice));
      }
      layout->addWidget(sizes);
    } else {
      // Upstream's information: the parts found and their folder.
      // Names on disk: never rich text, on an LTR paragraph base.
      auto *label = new ZpfLiteralLabel(QString::fromUtf8(step.text), &input);
      label->setObjectName("partsInfo");
      layout->addWidget(label);
    }
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &input);
    layout->addWidget(buttons);
    // OK ends the wait with the dialog still open; Cancel, Escape and the
    // window's close button close it.
    QObject::connect(buttons, &QDialogButtonBox::accepted, &input, [&] {
      pressed = true;
      if (waiting)
        waiting->quit();
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &input, &QDialog::reject);
    QObject::connect(&input, &QDialog::finished, &input, [&] {
      if (waiting)
        waiting->quit();
    });
  };
  zpfFollowPlan(
      parent, app,
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model->commandPlan(split ? "IDM_SPLIT" : "IDM_COMBINE", other, zpfTextLookup, user, plan,
                                  step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        const bool over = step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_PARTS_PLAN_OVER);
        // The dialog closes before any step but its own and a box over it.
        if (shown && step.kind != ZPF_PLAN_DIALOG && !over)
          shown->hide();
        if (step.kind == ZPF_PLAN_QUESTION) {
          const QString title = QString::fromUtf8(step.title), text = QString::fromUtf8(step.text);
          if (step.what == ZPF_PLAN_ASK_YES_NO_CANCEL) {
            const auto answer =
                zpfQuestion(parent, title, text, QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel,
                            QMessageBox::Yes);
            return answer == QMessageBox::Yes  ? ZPF_PLAN_YES
                   : answer == QMessageBox::No ? ZPF_PLAN_NO
                                               : ZPF_PLAN_CANCEL;
          }
          zpfCritical(over ? shown.get() : parent, title, text);
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_PARTS_PLAN_SIZES) {
          *given = typedSizes;
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          if (!shown)
            make(step);
          for (;;) {
            QEventLoop loop;
            pressed = false;
            waiting = &loop;
            shown->show();
            loop.exec();
            waiting = nullptr;
            if (!pressed)
              return ZPF_PLAN_CANCEL;
            // A field holding a NUL, which the core cannot take, is refused
            // over the dialog, which stays open.
            int64_t refused = zpfEngineText(dest->currentText(), given);
            if (refused == ZPFM_OK && sizes)
              refused = zpfEngineText(sizes->currentText(), &typedSizes);
            if (refused == ZPFM_OK)
              return ZPF_PLAN_OK;
            zpfCritical(shown.get(), app, zpfEngineTextRefusal());
          }
        }
        const QByteArray source(step.name), destination(step.path), volumes(step.text), titled(step.title);
        const bool splitting = step.flags & ZPF_PARTS_PLAN_SPLIT;
        int64_t count = 0, total = 0;
        ZpfWorkerState state;
        ZpfmUpdateCallbacks callbacks{
            sizeof(callbacks),
            {sizeof(ZpfmReadCallbacks), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
            ZpfWorkerState::operationEvent};
        // As upstream's (PanelSplitFile.cpp): no compressed size or ratio
        // (zpf_operation_title_text), each volume or part as the item, and a
        // split's title names the file.
        ZpfProgressDialog dialog(splitting ? ZPF_OPERATION_SPLIT : ZPF_OPERATION_COMBINE, parent);
        dialog.setObjectName("ZpfFilePartsProgress");
        state.gui = &dialog;
        state.events = &dialog.events();
        if (!titled.isEmpty())
          dialog.events().take(ZPFM_UPDATE_ARCHIVE, titled.constData(), ZPFM_OK);
        zpfRunWorker(
            dialog, state,
            [&] {
              state.result = zpf_file_parts_run(source.constData(), splitting ? volumes.constData() : nullptr,
                                                destination.constData(), &callbacks, &count, &total);
              return state.result;
            },
            [&](qint64 active) {
              dialog.display(state.snapshot(active));
              state.drain(dialog);
            },
            [&](qint64) { state.report(dialog); });
        return state.result;
      },
      // The acting panel is listed again, its marks and focus kept.
      [&](const ZpfPlanStep &) {
        QString error;
        if (model->folderPath() == folder && !model->refresh(&error))
          zpfWarning(parent, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
}
