#include "plain_message.h"
#include "os_names.h"
#include "start_panels.h"
#include "engine_error.h"
#include "engine_link.h"
#include "folder_model.h"
#include "localisation.h"
#include "navigation/zpfm_navigation.h"
#include "../../core/os/fatal_exit.hpp"
#include <QMessageBox>
#include <QStatusBar>

QString zpfStartPath(const QString &given) {
  const QByteArray base = zpfWorkingFolder().toUtf8(), path = given.toUtf8();
  return QString::fromUtf8(zpfSizedBytes([&](char *out, int64_t capacity) {
    return zpf_navigation_absolute(base.constData(), path.constData(), out, capacity);
  }));
}

void zpfSavePanelPaths(const ZpfEngineLink *link, const QStringList &paths) {
  if (!link || !ZPF_HAS(link, settings_set))
    return;
  // As upstream's, a folder that cannot be saved does not stop 7zpfm closing.
  for (int panel = 0; panel < paths.size(); ++panel)
    if (!paths[panel].isEmpty())
      zpf_panel_path_save(ZPF_CALL(link, settings_set), panel, paths[panel].toUtf8().constData());
}

QString zpfStartFailureText(const QString &path, int64_t result, int passwordPrompts,
                            const QString &openErrors) {
  const QByteArray where = path.toUtf8(), errors = openErrors.toUtf8();
  return zpfCoreText(zpf_navigation_failure_text, result, int64_t(passwordPrompts), where.constData(),
                     errors.constData());
}

void zpfShowOpenErrors(QWidget *parent, const QString &text) {
  QMessageBox box(QMessageBox::Critical, zpfWindowTitle(QStringLiteral("7zpfm")), text, QMessageBox::Ok,
                  parent);
  box.setObjectName("ZpfOpenErrors");
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.exec();
}

int64_t zpfStartOpen(ZpfFolderModel &model, const ZpfPlanStep &step, QString *failure) {
  if (step.flags & ZPF_START_HIDDEN)
    model.setShown(false);
  const QString path = QString::fromUtf8(step.path);
  QString error;
  if (model.openFolder(path, &error, step.flags & ZPF_START_REACH))
    return ZPFM_OK;
  *failure = zpfStartFailureText(path, model.navigationResult(), model.navigationPasswordPrompts(),
                                 model.navigationOpenErrors());
  return model.navigationResult() < 0 ? model.navigationResult() : ZPFM_ERR_INTERNAL;
}

// Does the plan's steps until the window is to show, or 7zpfm ends: boxes
// over parent (the last one's text in *box), the status line's words in
// status, or the last in *line.
static int64_t zpfStartSteps(ZpfCommandPlan *plan, ZpfPlanStep &step, ZpfFolderModel *const models[2],
                             QWidget *parent, QStatusBar *status, QString *box, QString *line) {
  int64_t r = ZPFM_OK;
  QByteArray scratch;
  while (r == ZPFM_OK && step.kind != ZPF_PLAN_DONE &&
         !(step.kind == ZPF_PLAN_RUN && step.what == ZPF_START_SHOW)) {
    int64_t result = ZPFM_OK;
    QByteArray told;
    const QString text = QString::fromUtf8(step.text);
    if (step.kind == ZPF_PLAN_QUESTION) {
      zpfWarning(parent, QString::fromUtf8(step.title), text);
      if (box)
        *box = text;
    } else if (step.what == ZPF_START_OPEN && models) {
      QString failure;
      result = zpfStartOpen(*models[step.panel], step, &failure);
      zpfEngineText(failure, &told);
    } else if (step.what == ZPF_START_SAY) {
      if (status)
        status->showMessage(text);
      else if (line)
        *line = text;
    }
    r = zpf_command_plan_next(plan, result, told.constData(), zpfTextLookup, &scratch, &step);
  }
  // A plan that cannot go on (out of memory) says why.
  if (r != ZPFM_OK) {
    zpfWarning(parent, QStringLiteral("7zpfm"), zpfEngineError(r));
    if (box)
      *box = zpfEngineError(r);
  }
  return r;
}

ZpfCommandPlan *zpfStartPanels(const ZpfEngineLink *link, ZpfFolderModel *const models[2], int current,
                               bool twoPanels, int64_t layout, const char *startPath, QStatusBar *status,
                               QString *said) {
  // The command line is the system's bytes (os_names.h); a path that cannot
  // be made absolute is the plan's to say.
  QByteArray path;
  if (startPath && startPath[0]) {
    const QString given = zpfText(QByteArray(startPath)), absolute = zpfStartPath(given);
    zpfEngineText(absolute.isEmpty() ? given : absolute, &path);
  }
  const ZpfPlanInput input{current == 1 ? 1 : 0,
                           nullptr,
                           nullptr,
                           (twoPanels ? ZPF_START_TWO_PANELS : 0) | (models ? 0 : ZPF_START_NO_PANELS),
                           path.isEmpty() ? nullptr : path.constData(),
                           link && ZPF_HAS(link, settings_get) ? ZPF_CALL(link, settings_get) : nullptr,
                           layout,
                           nullptr,
                           0};
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  QByteArray scratch;
  int64_t r = zpf_command_plan("ZPF_START", &input, zpfTextLookup, &scratch, &plan, &step);
  said->clear();
  // A plan that cannot be made for want of memory is a failed allocation
  // outside an operation: the fatal exit (core/os/fatal_exit.hpp).
  if (r == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  if (r != ZPFM_OK) {
    *said = zpfEngineError(r);
    zpfWarning(nullptr, QStringLiteral("7zpfm"), *said);
    return nullptr;
  }
  r = zpfStartSteps(plan, step, models, nullptr, status, said, nullptr);
  if (r == ZPFM_OK && step.kind == ZPF_PLAN_RUN)
    return plan;
  zpf_command_plan_free(plan);
  return nullptr;
}

QString zpfStartWarnings(ZpfCommandPlan *plan, QWidget *parent) {
  QString said;
  ZpfPlanStep step{};
  QByteArray scratch;
  if (const int64_t r = plan ? zpf_command_plan_next(plan, ZPFM_OK, nullptr, zpfTextLookup, &scratch, &step)
                             : ZPFM_ERR_INVALID_ARG;
      r == ZPFM_OK)
    zpfStartSteps(plan, step, nullptr, parent, nullptr, nullptr, &said);
  else if (plan)
    zpfWarning(parent, QStringLiteral("7zpfm"), zpfEngineError(r));
  zpf_command_plan_free(plan);
  return said;
}
