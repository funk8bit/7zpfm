// The File menu's changes to the panel's items, as upstream's
// PanelOperations.cpp: Comment, Rename, Create Folder and Create File (Swift's
// Mutation.swift), and Delete (Delete.swift's deleteSelection). ZpfMenuBar's
// methods, declared in menu_bar.h.
#include "menu_bar.h"
#include "engine_error.h"
#include "engine_text.h"
#include "plain_message.h"
#include "folder_model.h"
#include "folder_view.h"
#include "operations.h"
#include "archive/zpfm_operation_mutation.h"
#include "mutate/zpfm_mutate_path.h"
#include "trash/zpfm_trash.h"
#include <QPointer>
#include "localisation.h"
#include "../../abi/linux/zpfm_linux_trash.h"
#include <QMainWindow>
#include <QMessageBox>
#include <QCheckBox>
#include <QPushButton>
#include <QInputDialog>
#include <QBoxLayout>
#include <QLabel>
#include <climits>
#include <QLineEdit>
#include <memory>
#include <utility>

namespace {
// An item that could not be moved to the Trash, asked about as the desktop's
// file operation asks (zpfm_trash.h): Try Again, Skip or Cancel, and whether a
// Skip holds for the rest.
int64_t askTrash(QWidget *parent, const QString &title, const QString &name, const QString &failure,
                 bool *all) {
  QMessageBox box(QMessageBox::Warning, zpfWindowTitle(title),
                  zpfFrontendText(ZPF_FRONTEND_TEXT_TRASH_FAILED, name), QMessageBox::NoButton, parent);
  box.setObjectName("ZpfTrashQuestion");
  box.setTextFormat(Qt::PlainText);
  zpfBoxText(box);
  box.setInformativeText(failure);
  auto *again = box.addButton(zpfFrontendText(ZPF_FRONTEND_TEXT_TRY_AGAIN), QMessageBox::AcceptRole);
  auto *skip = box.addButton(zpfTr("Skip"), QMessageBox::ActionRole);
  auto *cancel = box.addButton(zpfTr("Cancel"), QMessageBox::RejectRole);
  again->setObjectName("ZpfTrashTryAgain");
  skip->setObjectName("ZpfTrashSkip");
  cancel->setObjectName("ZpfTrashCancel");
  box.setDefaultButton(again);
  box.setEscapeButton(cancel);
  box.setCheckBox(new QCheckBox(zpfFrontendText(ZPF_FRONTEND_TEXT_FOR_ALL_ITEMS)));
  box.exec();
  *all = box.checkBox()->isChecked();
  return box.clickedButton() == again  ? ZPF_TRASH_TRY_AGAIN
         : box.clickedButton() == skip ? ZPF_TRASH_SKIP
                                       : ZPF_TRASH_CANCEL;
}
// Upstream's ComboDialog for a comment. An archive's item takes only a comment
// the core accepts (zpf_operation_comment_check): another is refused on OK in
// the box's error line, in the core's words, and the box stays open.
class ZpfCommentDialog : public QInputDialog {
public:
  ZpfCommentDialog(QWidget *parent, bool archive) : QInputDialog(parent), archive_(archive) {}
  void done(int result) override {
    if (result == QDialog::Accepted && archive_) {
      const QByteArray text = textValue().toUtf8();
      if (zpf_operation_comment_check(text.constData(), text.size()) != ZPFM_OK) {
        if (!error_) {
          error_ = new QLabel(this);
          error_->setObjectName("ZpfCommentError");
          error_->setWordWrap(true);
          if (auto *box = qobject_cast<QBoxLayout *>(layout()))
            box->insertWidget(box->count() - 1, error_);
        }
        error_->setText(zpfCoreText(zpf_operation_comment_refusal_text));
        error_->show();
        return;
      }
    }
    QInputDialog::done(result);
  }

private:
  bool archive_;
  QLabel *error_ = nullptr;
};
} // namespace
namespace {
// A change on disk that failed, said once, titled and worded as upstream's
// (zpf_mutate_failure_text).
void failedChange(QWidget *window, int64_t operation, const char *item, int64_t result, int64_t error) {
  zpfWarning(window, zpfCoreText(zpf_mutate_failure_text, operation, item, result, error, int64_t(0)),
             zpfCoreText(zpf_mutate_failure_text, operation, item, result, error, int64_t(1)));
}
} // namespace
// Comment as the core plans it (zpf_command_plan, upstream's ChangeComment):
// the item's comment read (in an archive on a worker, asking for a password
// when the archive needs one, its window listing a failure), upstream's box
// in the plan's words, the comment set, and the panel listed again with its
// marks and focus. A panel that moved meanwhile is not, even back to the
// same path: that is another view (as Extract's guard, sevenzip_menu.cpp).
void ZpfMenuBar::changeComment() {
  QPointer<ZpfFolderModel> source = model_;
  const auto retained = source->operationIdentity();
  bool moved = false;
  QObject completionScope;
  connect(source, &ZpfFolderModel::folderChanged, &completionScope, [&] { moved = true; });
  zpfFollowPlan(
      window_, QStringLiteral("7zpfm"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return source->commandPlan("IDM_COMMENT", nullptr, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        const QString name = QString::fromUtf8(step.name);
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(window_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_RUN && step.what == ZPF_COMMENT_PLAN_READ) {
          QString current;
          const int64_t read = zpfReadArchiveComment(name, window_, retained, &current);
          *given = current.toUtf8();
          return read;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          // Upstream's ComboDialog: one line.
          ZpfCommentDialog dialog(window_, (step.flags & ZPF_COMMENT_PLAN_CHECKED) != 0);
          dialog.setObjectName("ZpfCommentDialog");
          zpfSetWindowTitle(&dialog, QString::fromUtf8(step.title));
          dialog.setLabelText(QString::fromUtf8(step.text));
          // A comment is not cut to the line's default 32,767 characters.
          dialog.setInputMode(QInputDialog::TextInput);
          if (auto *line = dialog.findChild<QLineEdit *>())
            line->setMaxLength(INT_MAX);
          dialog.setTextValue(name);
          if (dialog.exec() != QDialog::Accepted)
            return ZPF_PLAN_CANCEL;
          // A comment the core cannot take is said, and nothing is set.
          if (const int64_t typed = zpfEngineText(dialog.textValue(), given)) {
            failedChange(window_, ZPF_MUTATE_COMMENT, "", typed, 0);
            return ZPF_PLAN_CANCEL;
          }
          return ZPF_PLAN_OK;
        }
        if (step.what == ZPF_COMMENT_PLAN_ARCHIVE)
          return zpfRunArchiveComment(link_, name, QString::fromUtf8(step.text), window_, retained);
        int64_t error = 0;
        const int64_t set = zpf_mutate_comment_set(step.path, step.name, step.text, &error);
        if (set != ZPFM_OK)
          failedChange(window_, ZPF_MUTATE_COMMENT, step.name, set, error);
        return set;
      },
      [&](const ZpfPlanStep &) {
        QString error;
        if (source && !moved && source->operationIdentity() == retained && !source->refresh(&error))
          zpfWarning(window_, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
  refresh();
}
// Rename's plan held at its dialog's step while the name is edited in the list,
// with the panel it was made for and the name typed.
struct ZpfMenuBar::NamePlan {
  QPointer<ZpfFolderModel> model;
  decltype(std::declval<ZpfFolderModel>().operationIdentity()) retained;
  QString source, typed;
  ZpfCommandPlan *plan = nullptr;
  ZpfPlanStep step{};
  ~NamePlan() { zpf_command_plan_free(plan); }
};
// Rename, as upstream's RenameFile: the name edited in the list. A refusal is
// said, but not of a click, as upstream's OnBeginLabelEdit.
void ZpfMenuBar::editName(bool clicked) {
  const auto begun = std::make_shared<NamePlan>();
  begun->model = model_;
  begun->retained = model_->operationIdentity();
  begun->source = model_->folderPath();
  QByteArray scratch;
  if (model_->commandPlan("IDM_RENAME", nullptr, zpfTextLookup, &scratch, &begun->plan, &begun->step) !=
          ZPFM_OK ||
      begun->step.kind != ZPF_PLAN_DIALOG) {
    if (!clicked)
      mutateName(ZPFM_MUTATE_RENAME);
    return;
  }
  view_->editName(QString::fromUtf8(begun->step.name), [this, begun](const QString &name) {
    begun->typed = name;
    if (begun->model)
      mutateName(ZPFM_MUTATE_RENAME, begun);
  });
}
// Rename, Create Folder and Create File (op: ZPFM_MUTATE_*) as the core plans
// them (zpf_command_plan, upstream's RenameFile, CreateFolder and CreateFile):
// Rename's name from its edit in the list (begun), a Create's from upstream's
// box in the plan's words, the change (on disk below the panel's
// folder, never through a link; in an archive on its retained view, its
// window listing a failure), and the panel listed again with the item the
// plan focuses.
void ZpfMenuBar::mutateName(int op, const std::shared_ptr<NamePlan> &begun) {
  ZpfFolderModel *const model = begun ? begun->model.data() : model_;
  const QString source = begun ? begun->source : model->folderPath();
  const auto retained = begun ? begun->retained : model->operationIdentity();
  const char *symbol = op == ZPFM_MUTATE_RENAME          ? "IDM_RENAME"
                       : op == ZPFM_MUTATE_CREATE_FOLDER ? "IDM_CREATE_FOLDER"
                                                         : "IDM_CREATE_FILE";
  zpfFollowPlan(
      window_, QStringLiteral("7zpfm"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        if (!begun)
          return model->commandPlan(symbol, nullptr, zpfTextLookup, user, plan, step);
        *plan = std::exchange(begun->plan, nullptr);
        *step = begun->step;
        return ZPFM_OK;
      },
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(window_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          QString name = begun ? begun->typed : QString();
          if (!begun) {
            QInputDialog dialog(window_);
            dialog.setObjectName("ZpfMutationName");
            zpfSetWindowTitle(&dialog, QString::fromUtf8(step.title));
            dialog.setLabelText(QString::fromUtf8(step.text));
            dialog.setTextValue(QString::fromUtf8(step.name));
            if (dialog.exec() != QDialog::Accepted)
              return ZPF_PLAN_CANCEL;
            name = dialog.textValue();
          }
          // A name the core cannot take closes the dialog and says why once.
          if (const int64_t typed = zpfEngineText(name, given)) {
            failedChange(window_, op, "", typed, 0);
            return ZPF_PLAN_CANCEL;
          }
          return ZPF_PLAN_OK;
        }
        // A cancel says nothing; the window has listed a failure.
        if (step.what == ZPF_NAME_PLAN_ARCHIVE)
          return step.flags == ZPFM_MUTATE_CREATE_FOLDER
                     ? zpfRunArchiveCreateFolder(QString::fromUtf8(step.name), window_, retained)
                     : zpfRunArchiveRename(link_, QString::fromUtf8(step.name), QString::fromUtf8(step.text),
                                           window_, retained);
        // Below the panel's folder, never through a link: a Flat View item in
        // a subfolder, a nested new folder, a rename into a folder beside the
        // item. A failure closes the dialog and says why once.
        int64_t error = 0;
        const int64_t result =
            zpf_mutate_path(step.path, step.flags, step.name, *step.text ? step.text : nullptr, &error);
        if (result != ZPFM_OK)
          failedChange(window_, step.flags, step.name, result, error);
        return result;
      },
      [&](const ZpfPlanStep &step) {
        QString error;
        if (model->folderPath() == source &&
            !model->refresh(&error, QString::fromUtf8(step.name), (step.flags & ZPF_PLAN_LIST_ALONE) != 0,
                            model->panelOptions().alternative != 0))
          zpfWarning(window_, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
}
std::function<int64_t(const QString &)> ZpfMenuBar::trashing;
// Delete as the core plans it (zpf_command_plan, upstream's DeleteItems): a
// refusal said, Tree view's question, upstream's question with the folder and
// the names below it, the archive's delete, the Trash or a permanent delete,
// and the panel listed again.
void ZpfMenuBar::deleteSelection(bool permanent) {
  const QString source = model_->folderPath();
  const auto retained = model_->operationIdentity();
  zpfFollowPlan(
      window_, zpfTr("Delete"),
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        return model_->commandPlan(permanent ? "ZPF_PERMANENT_DELETE" : "IDM_DELETE", nullptr, zpfTextLookup,
                                   user, plan, step);
      },
      [&](const ZpfPlanStep &step, QByteArray *) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DELETE_PLAN_HIDDEN)) {
          bool shownOnly = false;
          const bool all =
              zpfAskHiddenItems(window_, QString::fromUtf8(step.title), model_, "IDM_DELETE", &shownOnly);
          return shownOnly ? ZPF_PLAN_NO : all ? ZPF_PLAN_YES : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_DELETE_PLAN_CONFIRM)) {
          QMessageBox confirm(QMessageBox::Question, zpfWindowTitle(QString::fromUtf8(step.title)),
                              QString::fromUtf8(step.text),
                              QMessageBox::Yes | QMessageBox::No | QMessageBox::Cancel, window_);
          // 7zFM's Yes, No and Cancel; only Yes deletes, the default for
          // the Trash alone.
          confirm.setObjectName("ZpfDeleteConfirm");
          confirm.setTextFormat(Qt::PlainText);
          zpfBoxText(confirm);
          confirm.setDefaultButton(step.flags & ZPF_DELETE_PLAN_YES ? QMessageBox::Yes : QMessageBox::No);
          confirm.setDetailedText(QString::fromUtf8(step.path));
          const int answer = confirm.exec();
          return answer == QMessageBox::Yes  ? ZPF_PLAN_YES
                 : answer == QMessageBox::No ? ZPF_PLAN_NO
                                             : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(window_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        QStringList names;
        for (int64_t i = 0; i < step.count; ++i)
          names.append(QString::fromUtf8(step.items[i]));
        const QString folder = QString::fromUtf8(step.path);
        if (step.what == ZPF_DELETE_PLAN_ARCHIVE)
          return zpfRunArchiveDelete(link_, names, window_, retained);
        if (step.what == ZPF_DELETE_PLAN_DELETE)
          // Below the panel's folder, never through a link (Flat View).
          return zpfRunDelete(folder, names, window_);
        // The core's freedesktop Trash moves each item from its folder, a Flat
        // View item's folders walked never through a link (zpf_trash_move),
        // and says why one could not be moved.
        return zpfRunTrash(
            folder, names, window_,
            [&](const QString &name, QString *failure) {
              // The move's result goes to the run whole: its out of memory
              // ends the run (zpfm_trash.h).
              if (const int64_t refused = trashing ? trashing(name) : ZPFM_OK) {
                *failure = zpfEngineError(refused);
                return refused;
              }
              const auto root = folder.toUtf8(), item = name.toUtf8();
              QByteArray scratch;
              const auto moved = zpfWithMessage([&](char *message, int64_t capacity) {
                return zpf_trash_move(root.constData(), item.constData(), zpfTextLookup, &scratch, message,
                                      capacity);
              });
              if (moved.result != ZPFM_OK)
                *failure = !moved.text.isEmpty() ? moved.text : zpfEngineError(moved.result);
              return moved.result;
            },
            [&](const QString &name, const QString &failure, bool *all) {
              return askTrash(window_, QString::fromUtf8(step.title), name, failure, all);
            });
      },
      [&](const ZpfPlanStep &) {
        QString error;
        if (model_->folderPath() == source && !model_->refresh(&error))
          zpfWarning(window_, zpfFrontendText(ZPF_FRONTEND_TEXT_REFRESH_FAILED), error);
      });
  refresh();
}
