#include "os_names.h"
#include "engine_text.h"
#include "operation_worker.h"
#include "../../abi/replace/zpfm_replace.h"
#include "../../core/os/fatal_exit.hpp"
#include <algorithm>
#include <cstring>
#include "../../abi/naming/zpfm_naming.h"
#include "../../abi/archive/zpfm_test_progress.h"
#include "plain_message.h"
#include "../../abi/text/zpfm_text.h"
#include "localisation.h"
#include "engine_error.h"
#include "sevenzip_menu.h"
#include "../../abi/launch/zpfm_open_safety.h"
#include "scratch_store.h"
#include "engine_link.h"
#include "folder_model.h"
#include "compress_dialog.h"
#include "extract_dialog.h"
#include "progress_dialog.h"
#include "launch.h"
#include "operations.h"
#include "../../abi/archive/zpfm_archive.h"
#include "../../abi/archive/zpfm_compress_advanced.h"
#include "../../abi/archive/zpfm_operation_read.h"
#include "../../abi/extract/zpfm_extract_run.h"
#include "../../abi/checksum/zpfm_checksum.h"
#include "../../abi/options/zpfm_options.h"
#include <QApplication>
#include <QGuiApplication>
#include <QMenu>
#include <QPointer>
#include <QAction>
#include <QDir>
#include <QFileInfo>
#include "program.h"
#include "../../abi/launch/zpfm_cli.h"
#include <climits>
#include <sys/stat.h>
#include <QThread>
#include <QTimer>
#include <QElapsedTimer>
#include <QMessageBox>
#include <QInputDialog>
#include <QLineEdit>
#include "replace_dialog.h"
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QPushButton>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <unistd.h>
namespace {
// None, why in *result, when a name cannot be read.
QStringList selection(ZpfFolderModel *m, int64_t what, int64_t *result) {
  *result = ZPFM_OK;
  return m ? m->selNames(what, result) : QStringList();
}
// The submenu's command name for a core entry, as the actions are named.
QString commandName(const ZpfSevenZipEntry &e) {
  const QString argument = QString::fromUtf8(e.argument);
  switch (e.command) {
  case ZPF_SEVENZIP_OPEN:
    return "open";
  case ZPF_SEVENZIP_OPEN_AS:
    return "open_type_" + argument;
  case ZPF_SEVENZIP_EXTRACT:
    return "extract";
  case ZPF_SEVENZIP_EXTRACT_HERE:
    return "here";
  case ZPF_SEVENZIP_EXTRACT_TO:
    return "extract_to";
  case ZPF_SEVENZIP_TEST:
    return "test";
  case ZPF_SEVENZIP_ADD:
    return "add";
  case ZPF_SEVENZIP_EMAIL:
    return "email";
  case ZPF_SEVENZIP_ADD_TO:
    return "quick_" + argument;
  case ZPF_SEVENZIP_EMAIL_TO:
    return "email_" + argument;
  case ZPF_SEVENZIP_HASH:
    return "hash_" + argument;
  case ZPF_SEVENZIP_GENERATE:
    return "generate";
  case ZPF_SEVENZIP_CHECKSUM_TEST:
    return "checksum_test";
  default:
    return {};
  }
}
// The 7-Zip page's values (zpf_context_menu_options); upstream's defaults
// for a value or a store that cannot be read, as its menu reads them. Out of
// memory, a setting's read outside any operation, ends 7zpfm at the fatal
// exit (core/os/fatal_exit.hpp).
ZpfContextMenuOptions pageOptions(const ZpfEngineLink *link) {
  ZpfContextMenuOptions page{};
  const char *failed = nullptr;
  if (zpf_context_menu_options(link && ZPF_HAS(link, settings_get) ? ZPF_CALL(link, settings_get) : nullptr,
                               &page, &failed) == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return page;
}
// The 7-Zip submenu's entries for the operated items, as the core composes
// them; empty when there are none, with the call's failure if it failed.
struct SevenZipEntries {
  std::unique_ptr<ZpfSevenZipMenu, void (*)(ZpfSevenZipMenu *)> menu{nullptr, zpf_sevenzip_menu_free};
  int64_t reason = 2;
  int64_t result = ZPFM_OK;
  SevenZipEntries(ZpfFolderModel *m, const ZpfContextMenuOptions &page, bool extended = false) {
    ZpfSevenZipMenu *made = nullptr;
    if (m)
      result = m->sevenZipMenu(&made, &reason, page.flags,
                               (page.cascaded ? ZPF_SEVENZIP_CASCADED : 0) |
                                   (extended ? ZPF_SEVENZIP_EXTENDED : 0));
    menu.reset(made);
  }
  int64_t count() const { return menu ? zpf_sevenzip_menu_count(menu.get()) : 0; }
  ZpfSevenZipEntry at(int64_t i) const {
    ZpfSevenZipEntry e{};
    zpf_sevenzip_menu_entry(menu.get(), i, &e);
    return e;
  }
};
// Whether the 7-Zip submenu offers command for m's operated items now, as
// the core composes it (Shift held or not): 1 when it does, 0 when it does
// not, the composition's failure (out of memory included) when it could not
// be asked.
int64_t offered(ZpfFolderModel *m, const ZpfEngineLink *link, const QString &command, bool extended) {
  if (!m || !m->isOpen() || !link || !(link->caps & ZPFM_CAP_VERIFY) || !(link->caps & ZPFM_CAP_TRANSFER))
    return 0;
  // The 7-Zip page's items: an action turned off there is not offered.
  const SevenZipEntries entries(m, pageOptions(link), extended);
  if (entries.result != ZPFM_OK)
    return entries.result;
  for (int64_t i = 0; i < entries.count(); ++i)
    if (commandName(entries.at(i)) == command)
      return 1;
  return 0;
}
int64_t compressionProgress(void *p, const ZpfArchiveProgress *snapshot) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  ZpfProgressEvents::observe(&s.gui->events(), snapshot);
  return s.stopping() ? 1 : 0;
}
void report(void *p, const char *text) {
  auto &s = *static_cast<ZpfWorkerState *>(p);
  try {
    s.reports << QString::fromUtf8(text);
  } catch (...) {
    zpfCallbackFailed(s);
  }
}
// What a run shows once its window is done (zpfShowResults).
enum class Results {
  None,
  Test,
  Hash
};
using Operation = std::function<int64_t(const ZpfmUpdateCallbacks *, void *, ZpfmReportFn)>;
// The window of operation (ZPF_OPERATION_*), titled as the core gives it.
int64_t run(const ZpfEngineLink *link, int64_t title, QWidget *parent, const Operation &operation,
            Results results = Results::None, const QString &resultsTitle = {}) {
  ZpfWorkerState state;
  ZpfProgressDialog dialog(title, parent);
  dialog.setObjectName("ZpfSevenZipProgress");
  state.gui = &dialog;
  state.events = &dialog.events();
  ZpfmUpdateCallbacks cb{sizeof(cb),
                         {sizeof(cb.read), &state, ZpfWorkerState::progress, ZpfWorkerState::password},
                         ZpfWorkerState::operationEvent};
  auto refresh = [&](qint64 active) {
    int64_t total, completed, files, filesTotal;
    {
      std::lock_guard<std::mutex> lock(state.mutex);
      total = state.total;
      completed = state.completed;
      files = state.files;
      filesTotal = state.filesTotal;
    }
    dialog.display({total, completed, -1, files, filesTotal, active});
  };
  zpfRunWorker(
      dialog, state, [&] { return operation(&cb, &state, report); },
      [&](qint64 active) {
        refresh(active);
        state.drain(dialog);
      },
      [&](qint64 active) {
        refresh(active);
        // A final callback can arrive between the preceding drain and done;
        // then the result's reason, when the operation stopped at it or
        // nothing listed says it.
        state.report(dialog);
      });
  if (results != Results::None && zpf_progress_results_shown(state.result))
    zpfShowResults(parent, results == Results::Hash, resultsTitle, state.reports);
  return state.result;
}
// A file that meets an existing name while extracting, asked with upstream's
// replace dialog and both files' sizes and times. The dialog's model keeps
// the answers that hold for the rest of the operation (the "to all" answers
// and Auto Rename), so the engine's own policy stays unset.
int64_t extractCollision(void *user, const ZpfExtractCollision *c, int64_t *all) {
  *all = 0;
  const QByteArray existing = QByteArray(c->existing) + (c->existing_directory ? "/" : ""),
                   incoming = QByteArray(c->path) + (c->incoming_directory ? "/" : "");
  return zpf_replace_answer(static_cast<ZpfReplaceDialog *>(user)->askFromWorker(
                                {existing.constData(), incoming.constData(), c->existing_size,
                                 c->incoming_size, c->existing_time, c->incoming_time, true}),
                            1);
}
// What absolute paths put outside the chosen folder, asked before anything is
// written; Cancel is the default.
int64_t extractOutside(void *user, const char *text) {
  auto *window = static_cast<ZpfReplaceDialog *>(user)->parentWidget();
  int64_t answer = 0;
  QMetaObject::invokeMethod(
      window,
      [&] {
        const QString extract = QCoreApplication::translate("ZpfSevenZipMenu", "Extract");
        QMessageBox box(QMessageBox::Warning, zpfWindowTitle(extract), QString::fromUtf8(text),
                        QMessageBox::Cancel, window);
        box.setObjectName("extractOutside");
        box.setTextFormat(Qt::PlainText);
        zpfBoxText(box);
        auto *go = box.addButton(extract, QMessageBox::AcceptRole);
        box.setDefaultButton(QMessageBox::Cancel);
        box.setEscapeButton(QMessageBox::Cancel);
        box.exec();
        answer = box.clickedButton() == go ? 1 : 0;
      },
      Qt::BlockingQueuedConnection);
  return answer;
}
} // namespace
// A path the core gives (ZPFM_TEXT_RESULT), or the reason it could not, read
// as every text at a size is (zpfSizedBytes): a size no string can hold is out
// of memory, not a narrowed one. The core's path is never empty.
template <typename Fn> static int64_t zpfCorePath(Fn fill, QByteArray &path) {
  int64_t result = ZPFM_OK;
  const QByteArray text = zpfSizedBytes(std::move(fill), &result);
  if (result != ZPFM_OK)
    return result;
  if (text.isEmpty())
    return ZPFM_ERR_INTERNAL;
  path = text;
  return ZPFM_OK;
}
ZpfMailStart zpfStartMail(const QString &attachment) {
  // xdg-email --attach, through the shared Linux layer (zpf_mail_start): its
  // start fails at once when it cannot be started, and what it says on its
  // error output is kept, so a failure says how it ended and why.
  ZpfMailStart start;
  const QByteArray file = attachment.toUtf8();
  start.result = zpf_mail_start(file.constData(), nullptr, &start.process, &start.errnum);
  return start;
}
bool zpfComposeMail(const QString &attachment, QString *error, bool *handedOut, const ZpfMailStart *given) {
  if (handedOut)
    *handedOut = false;
  const QByteArray file = attachment.toUtf8();
  const ZpfMailStart start = given ? *given : zpfStartMail(attachment);
  ZpfProcess *process = start.process;
  const int64_t errnum = start.errnum, started = start.result;
  auto failed = [&](int64_t result, int64_t status, const QByteArray &output) {
    if (error)
      *error =
          zpfCoreText(zpf_mail_failure_text, result, errnum, status, output.constData(), file.constData())
              .trimmed();
    return false;
  };
  if (started != ZPFM_OK)
    return failed(started, 0, {});
  // From here the mail program may read the attachment.
  if (handedOut)
    *handedOut = true;
  // The window answers while the desktop helper finds and starts the mail
  // program, for at most ZPF_MAIL_WAIT_MS.
  QEventLoop loop;
  bool ended = false;
  int64_t status = 0;
  QByteArray output;
  // What it wrote, or that it could not be read and why.
  const auto said = [](const ZpfProgram *watched) {
    int64_t read = 0;
    const QByteArray wrote = watched->output(&read);
    return read < 0 ? zpfCoreBytes(zpf_process_unread_text, read) : wrote;
  };
  auto *program = ZpfProgram::watch(process, [&](ZpfProgram *watched, int64_t how) {
    ended = true;
    status = how;
    output = said(watched);
    loop.quit();
  });
  QTimer timeout;
  timeout.setSingleShot(true);
  QObject::connect(&timeout, &QTimer::timeout, &loop, &QEventLoop::quit);
  timeout.start(int(start.wait > 0 ? start.wait : ZPF_MAIL_WAIT_MS));
  loop.exec();
  if (!ended) {
    // The watch outlives this frame: its end is no longer ours to handle.
    // Only a mail program that ran out of time is ended, without a wait for
    // its end, which the watch collects; one still running when the
    // application quits goes on.
    const bool late = !timeout.isActive();
    if (late) {
      output = said(program);
      program->kill();
    }
    program->forget();
    if (!late)
      return true;
    status = ZPF_MAIL_TIMED_OUT;
  }
  // An end that could not be read tells nothing: the attachment was handed out.
  return status == 0 || status == ZpfProgram::kUnknownEnd || failed(ZPFM_OK, status, output);
}
ZpfSevenZipActions::ZpfSevenZipActions(QMenu *parentMenu, const ZpfEngineLink *link,
                                       std::function<ZpfFolderModel *()> model, QWidget *window)
    : QObject(parentMenu), link_(link), model_(std::move(model)), window_(window), host_(parentMenu) {
  menu_ = new QMenu("7-Zip", parentMenu);
  menu_->setObjectName("ZpfSevenZipMenu");
  menu_->menuAction()->setObjectName("ZpfSevenZipMenu");
  // Shift is read once, as the menu opens (upstream's CreateFileMenu); a
  // context menu asked for with Shift says so first (setExtended).
  connect(parentMenu, &QMenu::aboutToShow, this, [this] {
    if (!extendedSet_)
      extended_ = QGuiApplication::queryKeyboardModifiers() & Qt::ShiftModifier;
    extendedSet_ = false;
    rebuild();
  });
  rebuild();
}
void ZpfSevenZipActions::setExtended(bool extended) {
  extended_ = extended;
  extendedSet_ = true;
}
void ZpfSevenZipActions::rebuild() {
  // What the last build put in the menu goes: the 7-Zip submenu's actions with
  // it (it owns them), the rest as this made them.
  for (auto *a : placed_)
    host_->removeAction(a);
  menu_->clear();
  qDeleteAll(owned_);
  qDeleteAll(ownedMenus_);
  placed_.clear();
  owned_.clear();
  ownedMenus_.clear();
  auto *m = model_();
  int64_t captured = ZPFM_OK;
  source_ = m && m->isOpen() ? m->contextSource({}, &captured) : nullptr;
  const auto page = pageOptions(link_);
  // Composed only for a source kept.
  const SevenZipEntries entries(captured == ZPFM_OK ? m : nullptr, page, extended_);
  // As upstream's (QueryContextMenu with nothing operated): nothing at all
  // when nothing applies; entries that could not be prepared (their source
  // not kept, or not composed, out of memory included) are said, on a
  // disabled "7-Zip" submenu: nothing runs without its source.
  const int64_t failure = captured != ZPFM_OK ? captured : entries.result;
  const bool failed = failure != ZPFM_OK;
  if (!failed && (entries.count() == 0 || !link_ || !(link_->caps & ZPFM_CAP_VERIFY) ||
                  !(link_->caps & ZPFM_CAP_TRANSFER)))
    return;
  QAction *before = host_->actions().value(0);
  const auto place = [&](QAction *a) {
    host_->insertAction(before, a);
    placed_ << a;
  };
  // With Icons, 7zpfm's icon on every entry and on the "7-Zip" submenu.
  const QIcon icon = page.icons ? QApplication::windowIcon() : QIcon();
  // As upstream: cascaded, a "7-Zip" submenu; otherwise a separator and the
  // entries in the menu itself.
  menu_->menuAction()->setEnabled(!failed);
  menu_->setToolTip(failed ? zpfEngineError(failure) : QString());
  if (failed || page.cascaded) {
    menu_->menuAction()->setIcon(icon);
    place(menu_->menuAction());
    if (failed)
      return;
  } else {
    auto *separator = new QAction(host_);
    separator->setSeparator(true);
    separator->setObjectName("ZpfSevenZipSeparator");
    owned_ << separator;
    place(separator);
  }
  // Upstream's submenu, as the core composes it: an entry is shown only where
  // it applies and the 7-Zip page asks for it. An entry goes in the 7-Zip
  // submenu (which owns it), or in the menu itself (made here).
  QMenu *submenu = nullptr;
  const auto holder = [&](bool outside) -> QObject * {
    return page.cascaded && !outside ? menu_ : host_;
  };
  const auto add = [&](QAction *a, bool outside) {
    if (page.icons)
      a->setIcon(icon);
    if (page.cascaded && !outside)
      menu_->addAction(a);
    else {
      owned_ << a;
      place(a);
    }
  };
  for (int64_t i = 0; i < entries.count(); ++i) {
    const auto e = entries.at(i);
    // Qt shows '&' only doubled: it marks a mnemonic otherwise.
    const QString label = QString::fromUtf8(e.label).replace("&", "&&");
    if (e.level == 0 &&
        (e.command == ZPF_SEVENZIP_CRC || (e.command == ZPF_SEVENZIP_OPEN_AS && !*e.argument))) {
      submenu = new QMenu(label, static_cast<QWidget *>(holder(e.outside != 0)));
      submenu->setObjectName(e.command == ZPF_SEVENZIP_CRC ? "ZpfSevenZipHash" : "ZpfSevenZipOpen");
      submenu->menuAction()->setObjectName(submenu->objectName());
      ownedMenus_ << submenu;
      if (page.icons)
        submenu->menuAction()->setIcon(icon);
      if (page.cascaded && !e.outside)
        menu_->addAction(submenu->menuAction());
      else
        place(submenu->menuAction());
      continue;
    }
    if (e.level && !submenu)
      continue;
    if (e.command == ZPF_SEVENZIP_SEPARATOR) {
      if (e.level)
        submenu->addSeparator();
      continue;
    }
    const QString cmd = commandName(e);
    auto *a = new QAction(label, e.level ? static_cast<QObject *>(submenu) : holder(e.outside != 0));
    a->setObjectName("sevenzip_" + cmd);
    if (e.command == ZPF_SEVENZIP_OPEN_AS)
      a->setToolTip(QCoreApplication::translate(
          "ZpfSevenZipMenu",
          "Open with this handler or parser. Available operations depend on the selected view."));
    connect(a, &QAction::triggered, this, [this, cmd, extended = extended_, source = source_] {
      if (current(source))
        invoke(cmd, false, extended);
    });
    if (e.level) {
      if (page.icons)
        a->setIcon(icon);
      submenu->addAction(a);
    } else
      add(a, e.outside != 0);
  }
}
bool ZpfSevenZipActions::current(const std::shared_ptr<ZpfContextSource> &source) const {
  auto *m = model_();
  const int64_t r = m ? m->contextCheck(source.get()) : ZPFM_ERR_CHANGED;
  if (r != ZPFM_OK)
    zpfWarning(window_, QStringLiteral("7zpfm"),
               r == ZPFM_ERR_CHANGED ? zpfCoreText(zpf_context_source_text) : zpfEngineError(r));
  return r == ZPFM_OK;
}
bool ZpfSevenZipActions::canInvoke(const QString &command, bool extended) const {
  return offered(model_(), link_, command, extended) > 0;
}
bool ZpfSevenZipActions::invokePaths(const QString &command, const QStringList &chosen, QString *error) {
  auto refuse = [&](const QString &why) {
    if (error)
      *error = why;
    return false;
  };
  // The file manager's selection, as the core takes it for every frontend
  // (zpf_cli_desktop_selection): a known action; Extract and Test leave out
  // what has gone, as upstream's do; absolute paths, none twice but Add's.
  std::vector<QByteArray> owned;
  std::vector<const char *> list;
  for (const auto &path : chosen)
    owned.push_back(path.toUtf8());
  for (const auto &path : owned)
    list.push_back(path.constData());
  std::vector<int64_t> keep(list.size(), 0);
  int64_t index = -1;
  char selected[PATH_MAX + 1] = {};
  const QByteArray action = command.toUtf8();
  const auto checked = zpf_cli_desktop_selection(action.constData(), list.data(), int64_t(list.size()),
                                                 keep.data(), &index, selected, sizeof selected);
  if (checked < 0)
    return refuse(zpfEngineError(checked));
  // Items of several folders, or Add's one named twice: their cleaned paths
  // to the action, as upstream's shell extension hands them to CompressFiles
  // (a drop's, the archive in the first's folder), ExtractArchives (into the
  // first's folder) and TestArchives (named below the folder above them all).
  if (checked == ZPF_CLI_SELECTION_ITEMS) {
    QStringList paths;
    for (size_t k = 0; k < keep.size(); ++k)
      if (keep[k]) {
        QByteArray item;
        if (const int64_t r = zpfCorePath(
                [&](char *out, int64_t capacity) { return zpf_cli_desktop_item(list[k], out, capacity); },
                item))
          return refuse(zpfEngineError(r));
        paths << QString::fromUtf8(item);
      }
    const QString folder = QString::fromUtf8(selected);
    if (command == "test") {
      QStringList below;
      for (const auto &path : paths)
        below << path.mid(folder == "/" ? 1 : folder.size() + 1);
      if (auto *m = model_())
        zpfVerifyDialog(m, "Test", window_, &below, folder);
    } else if (command == "add" || command == "quick_7z" || command == "quick_zip")
      zpfAddDrop(link_, window_, paths, folder, {},
                 command == "add"        ? "kCompress"
                 : command == "quick_7z" ? "kCompressTo7z"
                                         : "kCompressToZip");
    else
      invoke(command, false, false, &paths);
    return true;
  }
  if (checked != ZPF_CLI_SELECTION_OK)
    return refuse(zpfCoreText(zpf_cli_selection_text, checked, index >= 0 ? list[size_t(index)] : nullptr));
  const QString folder = QString::fromUtf8(selected);
  // Each item's name where the core found it: a path is taken as it was
  // cleaned ("/t/sub/." is sub in /t).
  QStringList names;
  for (size_t k = 0; k < keep.size(); ++k)
    if (keep[k]) {
      const QByteArray &path = owned[k];
      const int at = int(keep[k] - 1), end = path.indexOf('/', at);
      names << QString::fromUtf8(path.mid(at, end < 0 ? -1 : end - at));
    }
  auto *m = model_();
  QString detail;
  if (!m || !m->openFolder(folder, &detail))
    return refuse(
        QCoreApplication::translate("ZpfSevenZipMenu", "Cannot open selection folder: %1").arg(detail));
  // The panel selects the items the desktop named; one that has gone or
  // cannot be selected leaves the selection another, which the core refuses
  // as a context menu's entry chosen too late (zpf_context_source_check).
  int64_t made = ZPFM_OK;
  const auto source = m->contextSource(names, &made);
  if (!source)
    return refuse(zpfEngineError(made));
  // A name that cannot be read selects nothing, said.
  for (int k = 0, selected = 0; k < names.size(); ++k)
    for (int r = 0; r < m->rowCount(); ++r) {
      const int64_t item = m->itemIndexAt(r);
      int64_t read = ZPFM_OK;
      const QString name = item >= 0 ? m->itemName(item, &read) : QString();
      if (read != ZPFM_OK)
        return refuse(zpfEngineError(read));
      if (item >= 0 && name == names[k]) {
        selected += m->selApply(selected ? ZPFM_SEL_OP_CTRL_CLICK : ZPFM_SEL_OP_CLICK, item, &detail);
        break;
      }
    }
  if (const int64_t r = m->contextCheck(source.get()); r != ZPFM_OK)
    return refuse(r == ZPFM_ERR_CHANGED ? zpfCoreText(zpf_context_source_text) : zpfEngineError(r));
  if (const int64_t r = offered(m, link_, command, false); r <= 0)
    return refuse(r < 0 ? zpfEngineError(r)
                        : QCoreApplication::translate(
                              "ZpfSevenZipMenu", "This operation is unavailable for the selected items."));
  invoke(command);
  return true;
}
// Add to "name.7z" and the like (the plan's ZPF_ADD_PLAN_DEFAULTS): upstream's
// defaults for the step's format, its checks
// (not for Compress and email), and the defaults' properties given to collect
// with sink. False when nothing runs.
static bool quickAddDefaults(QWidget *window_, const ZpfPlanStep &step, zpf_compress_parameter_fn collect,
                             void *sink, QByteArray &diagnostic) {
  // The model's failures are allocations: the fatal exit.
  zpf_compress *raw = nullptr;
  if (zpf_compress_open(ZPF_COMPRESS_ABI_VERSION, 0, -1, &raw))
    zpf::out_of_memory_exit();
  std::unique_ptr<zpf_compress, void (*)(zpf_compress *)> model(raw, zpf_compress_close);
  int64_t count = 0, selected = 0, enabled = 0;
  if (zpf_compress_set_single_file(raw, step.flags & ZPF_ADD_PLAN_SINGLE ? 1 : 0) ||
      zpf_compress_field(raw, ZPF_C_FORMAT, &count, &selected, &enabled))
    zpf::out_of_memory_exit();
  for (int64_t i = 0; i < count; ++i)
    if (!std::strcmp(step.text, zpf_compress_choice(raw, ZPF_C_FORMAT, i)) &&
        zpf_compress_select(raw, ZPF_C_FORMAT, i))
      zpf::out_of_memory_exit();
  if (!(step.flags & ZPF_ADD_PLAN_EMAIL)) {
    const ZpfCompressDraft draft{ZPF_COMPRESS_ABI_VERSION,
                                 sizeof(draft),
                                 step.path,
                                 step.name,
                                 nullptr,
                                 nullptr,
                                 0,
                                 0,
                                 nullptr,
                                 ZPF_ARCHIVE_MODE_ADD,
                                 0,
                                 ZPF_COMPRESS_QUICK};
    for (int64_t from = 0;;) {
      ZpfCompressStep check{};
      if (const int64_t r = zpf_compress_check(raw, &draft, from, &check)) {
        zpfWarning(window_, QCoreApplication::translate("ZpfSevenZipMenu", "Add to Archive"),
                   zpfEngineError(r));
        return false;
      }
      if (check.kind == ZPF_COMPRESS_DONE)
        break;
      const QString title = zpfCompressCheckText(raw, &draft, check.check, 0),
                    message = zpfCompressCheckText(raw, &draft, check.check, 1);
      if (check.kind == ZPF_COMPRESS_REFUSE) {
        zpfWarning(window_, title, message);
        return false;
      }
      if (zpfQuestion(window_, title, message, QMessageBox::Yes | QMessageBox::No,
                      check.yes ? QMessageBox::Yes : QMessageBox::No) != QMessageBox::Yes)
        return false;
      from = check.check + 1;
    }
  }
  QByteArray scratch;
  if (zpf_compress_properties_text(raw, 0, collect, sink, diagnostic.data(), kZpfMessageCapacity,
                                   zpfTextLookup, &scratch)) {
    zpfWarning(window_, QCoreApplication::translate("ZpfSevenZipMenu", "Add to Archive"),
               QString::fromUtf8(diagnostic.constData()));
    return false;
  }
  return true;
}
void zpfAddItems(const ZpfEngineLink *link_, QWidget *window_, ZpfFolderModel *model,
                 const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *)> &make,
                 const std::function<QStringList(const ZpfPlanStep &, bool deleting)> &items,
                 const std::function<void(const ZpfPlanStep &)> &list) {
  // The dialog's choices (or the defaults), kept for the run.
  int64_t updateMode = ZPF_ARCHIVE_MODE_ADD;
  ZpfArchiveAdvanced advanced{1, sizeof(advanced), 0, 0, 0, 0, 0, 0, 0, 0, 0, nullptr, nullptr};
  QByteArray format, pass, volumeSizes;
  bool encrypt = false;
  // Links are followed, as upstream's Add; stored as links only where the
  // Options dialog's Store symbolic links is on for tar or wim.
  int64_t storeLinks = 0;
  std::vector<QByteArray> propNames, propTexts;
  std::vector<int64_t> propTypes, propValues;
  struct Sink {
    std::vector<QByteArray> &names, &texts;
    std::vector<int64_t> &types, &values;
  } sink{propNames, propTexts, propTypes, propValues};
  const zpf_compress_parameter_fn collect = [](void *user, const char *name, int64_t value,
                                               const char *text) -> int {
    auto &s = *static_cast<Sink *>(user);
    s.names.emplace_back(name);
    s.texts.emplace_back(text ? text : "");
    s.types.push_back(text ? ZPF_ARCHIVE_PROP_TEXT : ZPF_ARCHIVE_PROP_UINT);
    s.values.push_back(value);
    return 0;
  };
  // The model writes its diagnostic once (zpfWithMessage's room).
  QByteArray diagnostic(qsizetype(kZpfMessageCapacity), 0);
  // Compress and email's attachment folder, in the store's mail folder, which
  // the plan removes when the attachment never reaches the mail program.
  std::unique_ptr<ZpfScratchItem> mail;
  // The plan's hand-off before any file is deleted, started on the worker:
  // what the program does with it is waited for once the operation is done.
  struct MailHandoff {
    QByteArray output;
    bool asked = false;
    ZpfMailStart start;
  } handoff;
  zpfFollowPlan(
      window_, QCoreApplication::translate("ZpfSevenZipMenu", "Add to Archive"), make,
      [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
        if (step.kind == ZPF_PLAN_QUESTION && (step.flags & ZPF_ADD_PLAN_DELETING)) {
          // Tree view's question, asked only before Delete files after
          // compression.
          if (!advanced.delete_sources)
            return ZPF_PLAN_YES;
          bool shownOnly = false;
          const bool all = zpfAskHiddenItems(window_, QString::fromUtf8(step.title), model,
                                             "ZPF_ADD_DELETE_AFTER", &shownOnly);
          return shownOnly ? ZPF_PLAN_NO : all ? ZPF_PLAN_YES : ZPF_PLAN_CANCEL;
        }
        if (step.kind == ZPF_PLAN_QUESTION) {
          zpfWarning(window_, QString::fromUtf8(step.title), QString::fromUtf8(step.text));
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG && step.what == ZPF_ADD_PLAN_DEFAULTS) {
          if (!quickAddDefaults(window_, step, collect, &sink, diagnostic))
            return ZPF_PLAN_CANCEL;
          format = step.text;
          return ZPF_PLAN_OK;
        }
        if (step.kind == ZPF_PLAN_DIALOG) {
          ZpfCompressDialog d(QString::fromUtf8(step.path), 0, -1, window_);
          // gzip, bzip2 and xz name the archive after the file.
          d.setSingleFileInput(step.flags & ZPF_ADD_PLAN_SINGLE, QString::fromUtf8(step.name));
          if (step.flags & ZPF_ADD_PLAN_EMAIL)
            d.setEmail();
          d.enableExecution(link_);
          // OK has checked the fields and asked its questions (the core's order).
          if (d.exec() != QDialog::Accepted)
            return ZPF_PLAN_CANCEL;
          int64_t failure = ZPFM_OK;
          const QString output = d.archivePath(&failure);
          if (failure == ZPFM_ERR_NO_MEM) {
            zpfWarning(window_, QString::fromUtf8(step.title), zpfEngineError(failure));
            return failure;
          }
          format = d.choice(ZPF_C_FORMAT).toUtf8();
          updateMode = d.findChild<QComboBox *>("update")->currentIndex();
          advanced = d.advanced(&storeLinks);
          // The sizes where the format offers volumes (not Compress and email).
          if (d.info().caps & ZPF_C_VOLUMES) {
            if (zpfEngineText(d.findChild<QComboBox *>("volumes")->currentText().trimmed(), &volumeSizes)) {
              zpfWarning(window_, QString::fromUtf8(step.title), zpfEngineTextRefusal());
              return ZPFM_ERR_INVALID_ARG;
            }
            // As upstream's dialog, '-' ends the sizes: with none before it
            // ("-"), there are no volumes.
            const int64_t split = zpf_archive_volume_split(volumeSizes.constData());
            if (split < 0) {
              zpfWarning(window_, QString::fromUtf8(step.title), zpfEngineError(split));
              return split;
            }
            if (split == 0)
              volumeSizes.clear();
          }
          // A format that cannot encrypt keeps the typed password in its
          // disabled field, as upstream's; the run takes none for it.
          if (d.info().caps & ZPF_C_ENCRYPT)
            pass = d.findChild<QLineEdit *>("password")->text().toUtf8();
          encrypt = !pass.isEmpty();
          if (d.properties(encrypt, collect, &sink, diagnostic.data(), kZpfMessageCapacity)) {
            zpfWarning(window_, QString::fromUtf8(step.title), QString::fromUtf8(diagnostic.constData()));
            return ZPFM_ERR_INVALID_ARG;
          }
          if (output.isEmpty()) {
            zpfWarning(window_, QString::fromUtf8(step.title),
                       zpfCompressCheckText(nullptr, nullptr, ZPF_COMPRESS_CHECK_PATH, 1));
            return ZPFM_ERR_INVALID_ARG;
          }
          *given = output.toUtf8();
          return ZPF_PLAN_OK;
        }
        if (step.kind != ZPF_PLAN_RUN)
          return ZPFM_OK;
        if (step.what == ZPF_ADD_PLAN_ATTACH) {
          // Made as upstream makes it in a temporary folder; kept until the
          // plan removes it, where a failure can be told.
          mail = std::make_unique<ZpfScratchItem>(ZPF_SCRATCH_MAIL);
          *given = (mail->isValid() ? mail->path() : mail->errorString()).toUtf8();
          if (!mail->isValid())
            return ZPFM_ERR_WRITE;
          mail->setAutoRemove(false);
          return ZPFM_OK;
        }
        if (step.what == ZPF_ADD_PLAN_MAIL) {
          // Started before the files were deleted (then watched whatever the
          // run returned), or now.
          if (!(step.flags & ZPF_ADD_PLAN_MADE) && !handoff.asked)
            return ZPFM_ERR_NOT_FOUND;
          QString error;
          bool handedOut = false;
          if (!zpfComposeMail(QString::fromUtf8(step.path), &error, &handedOut,
                              handoff.asked ? &handoff.start : nullptr))
            *given = error.toUtf8();
          return handedOut ? ZPFM_OK : ZPFM_ERR_NOT_FOUND;
        }
        if (step.what == ZPF_ADD_PLAN_DISCARD) {
          if (mail && !mail->remove()) {
            *given = mail->errorString().toUtf8();
            return ZPFM_ERR_WRITE;
          }
          return ZPFM_OK;
        }
        const QStringList names = items(step, advanced.delete_sources);
        if (names.isEmpty())
          return ZPFM_ERR_ABORTED;
        std::vector<QByteArray> owned;
        for (const auto &n : names)
          owned.push_back(n.toUtf8());
        std::vector<const char *> inputs;
        for (const auto &n : owned)
          inputs.push_back(n.constData());
        std::vector<ZpfArchiveProperty> props;
        for (size_t i = 0; i < propNames.size(); ++i)
          props.push_back({propNames[i].constData(), propTypes[i], propValues[i], propTexts[i].constData()});
        // An existing archive is updated, as upstream's Add.
        ZpfArchiveOptions options{1,
                                  sizeof(options),
                                  format.constData(),
                                  ZPF_ARCHIVE_EXISTING_UPDATE,
                                  encrypt ? pass.constData() : nullptr,
                                  props.data(),
                                  int64_t(props.size())};
        ZpfArchivePolicy policy{ZPF_ARCHIVE_POLICY_LINKS_VERSION, sizeof(policy), 0, storeLinks};
        // The archive goes to the mail program before any file is deleted;
        // one whose mail program cannot be started keeps every file.
        if (step.flags & ZPF_ADD_PLAN_MAIL_FIRST) {
          handoff.output = step.path;
          advanced.before_delete = [](void *user, const char *) -> int64_t {
            auto &h = *static_cast<MailHandoff *>(user);
            try {
              h.asked = true;
              h.start = zpfStartMail(QString::fromUtf8(h.output));
            } catch (...) {
              h.start.result = zpfExceptionResult();
            }
            return h.start.result == ZPFM_OK ? 0 : 1;
          };
          advanced.before_delete_user = &handoff;
        }
        return run(link_, ZPF_OPERATION_COMPRESS, window_,
                   [&](const ZpfmUpdateCallbacks *cb, void *user, ZpfmReportFn) {
                     return zpf_archive_run_advanced_progress(
                         step.name, step.path, inputs.data(), inputs.size(), &options, &policy, updateMode,
                         volumeSizes.isEmpty() ? nullptr : volumeSizes.constData(), &advanced, cb, user,
                         compressionProgress);
                   });
      },
      list);
}
void zpfAddDrop(const ZpfEngineLink *link, QWidget *window, const QStringList &paths,
                const QString &archiveFolder, const std::function<bool(QStringList *)> &deleteAfter,
                const char *symbol) {
  std::vector<QByteArray> owned;
  for (const auto &path : paths)
    owned.push_back(path.toUtf8());
  std::vector<const char *> list;
  for (const auto &path : owned)
    list.push_back(path.constData());
  const QByteArray at = archiveFolder.toUtf8();
  zpfAddItems(
      link, window, nullptr,
      [&](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
        const ZpfPlanInput input{
            0, nullptr, nullptr, 0, at.constData(), nullptr, ZPFM_OK, list.data(), int64_t(list.size())};
        return zpf_command_plan(symbol, &input, zpfTextLookup, user, plan, step);
      },
      [&](const ZpfPlanStep &step, bool deleting) {
        // The paths, or with Delete files after compression those the drop's
        // own question leaves, below the folder the plan names them from.
        QStringList chosen = paths, names;
        if (deleting && deleteAfter && !deleteAfter(&chosen))
          return names;
        const QString source = QString::fromUtf8(step.name);
        for (const auto &path : chosen)
          names << path.mid(source == "/" ? 1 : source.size() + 1);
        return names;
      },
      [](const ZpfPlanStep &) {});
}
void ZpfSevenZipActions::invoke(const QString &command, bool toolbar, bool extended,
                                const QStringList *archives) {
  // The menu bar's gate allowed a toolbar command; the submenu offers its own,
  // as it was built (Shift held or not), and one it could not be asked about
  // is that failure, said. The desktop's archives are the core's selection.
  if (const int64_t r = toolbar || archives ? 1 : offered(model_(), link_, command, extended); r <= 0) {
    if (r < 0)
      zpfWarning(window_, QStringLiteral("7zpfm"), zpfEngineError(r));
    return;
  }
  QPointer<ZpfFolderModel> model = model_();
  if (!model)
    return;
  // Nested modal loops can navigate or destroy the source panel. A path match
  // alone cannot distinguish leaving and returning to the same folder.
  bool sourceChanged = false;
  QObject completionScope;
  connect(model, &ZpfFolderModel::folderChanged, &completionScope, [&] { sourceChanged = true; });
  const auto retained = archives ? decltype(model->operationIdentity())() : model->operationIdentity();
  if (!archives && model->providerKind() != ZPFM_PROVIDER_FS && !retained)
    return;
  // The menu bar's commands act on every item when none is selected
  // (upstream's Get_ItemIndices_OperSmart).
  int64_t read = ZPFM_OK;
  const QStringList names =
      archives ? *archives : selection(model, toolbar ? ZPFM_SEL_OPERATED_SMART : ZPFM_SEL_OPERATED, &read);
  if (read != ZPFM_OK)
    zpfWarning(window_, QStringLiteral("7zpfm"), zpfEngineError(read));
  if (names.isEmpty())
    return;
  const QString folder = model->folderPath();
  const QByteArray source = folder.toUtf8();
  std::vector<QByteArray> owned;
  for (const auto &n : names)
    owned.push_back(n.toUtf8());
  std::vector<const char *> items;
  for (const auto &n : owned)
    items.push_back(n.constData());
  if (command.startsWith("open_type_")) {
    QString error;
    if (!model->enterItem(names.first(), false, command.mid(10), &error))
      zpfWarning(window_, QCoreApplication::translate("ZpfSevenZipMenu", "Open failed"), error);
    return;
  }
  if (command == "open") {
    zpfLaunchSelection(link_, model, ZpfOpenMode::Inside, window_);
    return;
  }
  // Test and the hashes run as the File menu's and the toolbar's do: one path.
  if (command.startsWith("hash_") || command == "test") {
    const auto method = (command == "test" ? QString("Test") : command.mid(5)).toUtf8();
    zpfVerifyDialog(model, method.constData(), window_, &names);
    return;
  }
  // Extract's plan and "SHA-256 -> name.sha256"'s, as the core gives them
  // (zpf_command_plan): perform does a dialog's step and a run's; the panel
  // is listed again, its marks and focus kept, unless it has
  // since navigated elsewhere (writes may leave output even after a cancel); a
  // failure keeps the rows, said stale.
  const auto make = [&](const char *symbol) {
    return [&, symbol](ZpfCommandPlan **plan, ZpfPlanStep *step, void *user) {
      // The desktop's archives are the plan's items (zpfm_command_plan.h).
      const ZpfPlanInput input{
          0, nullptr, nullptr, 0, nullptr, nullptr, ZPFM_OK, items.data(), int64_t(items.size())};
      return archives ? zpf_command_plan(symbol, &input, zpfTextLookup, user, plan, step)
                      : model->commandPlan(symbol, nullptr, zpfTextLookup, user, plan, step);
    };
  };
  const auto listed = [&](const ZpfPlanStep &) {
    if (model && !sourceChanged && model->operationIdentity() == retained) {
      QString error;
      model->refresh(&error);
    }
  };
  const auto follow = [&](const char *symbol, const QString &title,
                          const std::function<int64_t(const ZpfPlanStep &, QByteArray *)> &perform) {
    zpfFollowPlan(window_, title, make(symbol), perform, listed);
  };
  if (command == "generate") {
    // As upstream's "SHA-256 -> name.sha256", written at once where the plan
    // names, an existing checksum file merged without a question, and no
    // results follow.
    follow("kHash_Generate_SHA256", zpfTr("Checksum"), [&](const ZpfPlanStep &step, QByteArray *) {
      return run(link_, ZPF_OPERATION_GENERATE, window_,
                 [&](const ZpfmUpdateCallbacks *cb, void *u, ZpfmReportFn report) {
                   QByteArray scratch;
                   return zpf_checksum_generate_text(source, items.data(), items.size(), step.path,
                                                     step.flags & ZPF_GENERATE_PLAN_MERGE, cb, u, report,
                                                     zpfTextLookup, &scratch);
                 });
    });
    return;
  }
  if (command == "checksum_test") {
    // A Test's summary is titled as upstream's: "Testing" for archives on disk,
    // "7-Zip" for items inside an archive.
    run(
        link_, ZPF_OPERATION_TEST, window_,
        [&](const ZpfmUpdateCallbacks *cb, void *u, ZpfmReportFn report) {
          QByteArray scratch;
          return zpf_checksum_test_text(source, items.data(), items.size(), cb, u, report, zpfTextLookup,
                                        &scratch);
        },
        Results::Test, zpfRowsText(retained ? ZPF_ROWS_TEST_ARCHIVE_TITLE : ZPF_ROWS_TEST_TITLE));
    // Testing consumes the snapshot without changing its contents. Reopening
    // here discards selection/focus and resets every list viewport.
    return;
  }
  if (command == "extract" || command == "here" || command == "extract_to") {
    // The menu bar's and the toolbar's Extract, or the 7-Zip submenu's
    // (upstream's context menu commands).
    const char *symbol = toolbar                ? "kMenuCmdID_Toolbar_Extract"
                         : command == "extract" ? "kExtract"
                         : command == "here"    ? "kExtractHere"
                                                : "kExtractTo";
    const QString title = QCoreApplication::translate("ZpfSevenZipMenu", "Extract");
    QByteArray extractPassword;
    bool dialogued = false;
    ZpfReplaceDialog replace(true, false, window_);
    replace.setObjectName("ZpfReplaceDialog");
    ZpfExtractOptions options{ZPF_EXTRACT_OPTIONS_VERSION,
                              sizeof(options),
                              0,
                              0,
                              0,
                              nullptr,
                              &replace,
                              extractCollision,
                              extractOutside};
    follow(symbol, title, [&](const ZpfPlanStep &step, QByteArray *given) -> int64_t {
      if (step.kind == ZPF_PLAN_DIALOG) {
        ZpfExtractDialog d(QString::fromUtf8(step.title), QString::fromUtf8(step.path),
                           QString::fromUtf8(step.name), window_);
        d.enableExecution(link_);
        if (d.exec() != QDialog::Accepted)
          return ZPF_PLAN_CANCEL;
        dialogued = true;
        zpf_extract_get(d.state(), ZPF_E_PATH_MODE, &options.path_mode);
        zpf_extract_get(d.state(), ZPF_E_OVERWRITE_MODE, &options.overwrite_mode);
        zpf_extract_get(d.state(), ZPF_E_ELIM_DUP, &options.eliminate_duplicate);
        extractPassword = zpf_extract_text(d.state(), ZPF_E_PASSWORD);
        options.password = extractPassword.isEmpty() ? nullptr : extractPassword.constData();
        int64_t split = 0;
        zpf_extract_get(d.state(), ZPF_E_SPLIT, &split);
        const QByteArray directory = zpf_extract_text(d.state(), ZPF_E_DIRECTORY),
                         name = zpf_extract_text(d.state(), ZPF_E_NAME);
        // The fields read as upstream reads them, a relative folder against the
        // proposal; a '*' in them is each archive's name, which the core fills
        // in once that archive has opened.
        if (const int64_t r = zpfCorePath(
                [&](char *out, int64_t capacity) {
                  return zpf_extract_destination(step.path, directory.constData(),
                                                 split ? name.constData() : nullptr, out, capacity);
                },
                *given)) {
          zpfWarning(window_, title, zpfEngineError(r));
          return r;
        }
        return ZPF_PLAN_OK;
      }
      // Without the dialog, upstream's defaults; Extract to "name/" removes a
      // duplicated root folder unless the 7-Zip options turn it off.
      if (!dialogued)
        options.eliminate_duplicate = step.flags & ZPF_EXTRACT_PLAN_ELIM_DUP ? 1 : 0;
      // The folder Extract to "name/" makes beneath the destination, never
      // through a link: in a view the view's, made on the worker, as the core
      // makes every extraction's folder; one archive's own.
      const char *leaf = *step.name ? step.name : nullptr;
      if (retained)
        return run(link_, ZPF_OPERATION_EXTRACT, window_,
                   [&](const ZpfmUpdateCallbacks *cb, void *, ZpfmReportFn) {
                     return zpf_operation_read_extract_into(retained.get(), items.data(), items.size(),
                                                            step.path, leaf, &options, cb);
                   });
      // One operation for all the archives, as upstream runs them: one that
      // does not open is listed and the next is extracted, and each folder is
      // made only once its archive has opened.
      std::vector<QByteArray> archives;
      for (const auto &name : names)
        archives.push_back(QDir(folder).filePath(name).toUtf8());
      std::vector<const char *> archivePaths;
      for (const auto &archive : archives)
        archivePaths.push_back(archive.constData());
      QByteArray scratch;
      return run(
          link_, ZPF_OPERATION_EXTRACT, window_, [&](const ZpfmUpdateCallbacks *cb, void *, ZpfmReportFn) {
            return zpf_extract_batch_text(archivePaths.data(), static_cast<int64_t>(archivePaths.size()),
                                          step.path, leaf ? &leaf : nullptr, &options, cb, zpfTextLookup,
                                          &scratch);
          });
    });
    return;
  }
  // Add's plan: the menu bar's and the toolbar's Add, the 7-Zip submenu's
  // (upstream's context menu commands), Tree view's No adding the shown items.
  const char *symbol = toolbar                  ? "kMenuCmdID_Toolbar_Add"
                       : command == "add"       ? "kCompress"
                       : command == "email"     ? "kCompressEmail"
                       : command == "quick_7z"  ? "kCompressTo7z"
                       : command == "quick_zip" ? "kCompressToZip"
                       : command == "email_7z"  ? "kCompressTo7zEmail"
                       : command == "email_zip" ? "kCompressToZipEmail"
                                                : nullptr;
  if (symbol)
    zpfAddItems(
        link_, window_, model, make(symbol),
        [&](const ZpfPlanStep &step, bool) {
          if (!(step.flags & ZPF_ADD_PLAN_SHOWN))
            return names;
          // None ends the command: one that cannot be read is said.
          const QStringList shown = selection(model, ZPF_SEL_OPERATED_SHOWN, &read);
          if (read != ZPFM_OK)
            zpfWarning(window_, QCoreApplication::translate("ZpfSevenZipMenu", "Add to Archive"),
                       zpfEngineError(read));
          return shown;
        },
        listed);
}
