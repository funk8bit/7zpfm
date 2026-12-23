#pragma once
#include <QList>
#include <QObject>
#include <QStringList>
#include <cstdint>
#include <functional>
#include <memory>
#include "zpfm.h"
typedef struct ZpfContextSource ZpfContextSource;
class QMenu;
class QWidget;
class ZpfFolderModel;
struct ZpfEngineLink;
// Selection names are copied at invocation, before any nested dialog/event loop.
// The 7-Zip entries at the top of a menu (the panel's context menu, the File
// menu), built again each time it opens, as the 7-Zip page sets them: in the
// "7-Zip" submenu (menu()) when Cascaded, else after a separator in the menu
// itself; CRC SHA beside the submenu unless it is asked for inside. Not named
// ZpfSevenZipMenu: that is the core's menu (commands/zpfm_command_gate.h), and
// one name for two classes in one program breaks the one-definition rule.
class ZpfSevenZipActions : public QObject {
public:
  // Nothing is shown when nothing applies, as upstream's.
  ZpfSevenZipActions(QMenu *parentMenu, const ZpfEngineLink *, std::function<ZpfFolderModel *()> model,
                     QWidget *window);
  void rebuild();
  // Shift held as the menu was asked for (upstream's extended verbs), for
  // the build as it opens; otherwise the keyboard's state then is read.
  void setExtended(bool extended);
  QMenu *menu() const { return menu_; }
  // Whether the 7-Zip submenu offers command for the operated items, as the
  // core composes it (zpf_sevenzip_menu), Shift held or not.
  bool canInvoke(const QString &command, bool extended = false) const;
  // toolbar: the menu bar's or the toolbar's command ("extract", "test",
  // "hash_<method>", "add"), which the menu bar's gate allowed: it acts on
  // every item when none is selected, as upstream's OperSmart.
  // extended: the entry was offered with Shift held (upstream's extended
  // verbs). archives: the desktop action's archives of several folders
  // (absolute, zpf_cli_desktop_selection's ITEMS) for Extract, Extract Here
  // and Extract To, in place of the panel's items.
  void invoke(const QString &command, bool toolbar = false, bool extended = false,
              const QStringList *archives = nullptr);
  // Validate a native desktop selection before entering the shared operation path.
  bool invokePaths(const QString &command, const QStringList &paths, QString *error);

private:
  const ZpfEngineLink *link_;
  std::function<ZpfFolderModel *()> model_;
  QWidget *window_;
  QMenu *host_;
  QMenu *menu_;
  // What the last build put in the host menu, and what it made.
  QList<QAction *> placed_, owned_;
  QList<QMenu *> ownedMenus_;
  bool extended_ = false, extendedSet_ = false;
  // What the menu opened for (zpf_context_source): an entry chosen once the
  // panel moved or its selection changed runs no more, said in the core's
  // words (current).
  std::shared_ptr<ZpfContextSource> source_;
  bool current(const std::shared_ptr<ZpfContextSource> &source) const;
};
// Add's plan followed (zpf_command_plan, the plan made by make): the 7-Zip
// submenu's and the toolbar's Add, Compress and email and their quick forms,
// and a drop that makes an archive. items gives the names a run adds, from
// the folder the step names (deleting: Delete files after compression is
// on), none ending the command; list lists the panel a step names again;
// model, when given, asks Tree view's question about hidden items.
typedef struct ZpfCommandPlan ZpfCommandPlan;
struct ZpfPlanStep;
void zpfAddItems(const ZpfEngineLink *link, QWidget *window, ZpfFolderModel *model,
                 const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *)> &make,
                 const std::function<QStringList(const ZpfPlanStep &, bool deleting)> &items,
                 const std::function<void(const ZpfPlanStep &)> &list);
// Add to Archive for dropped paths (absolute, of one folder or several), the
// archive proposed in archiveFolder, as upstream's CompressDropFiles: each
// item stored under its own name, two of one name refused. deleteAfter, when
// given, asks before "Delete files after compression" runs and may narrow
// the paths (Tree view's question about a drag's hidden items); false ends
// the command. symbol: Add's command, the desktop action's for its Add of
// items of several folders (zpf_cli_desktop_selection's ITEMS).
void zpfAddDrop(const ZpfEngineLink *link, QWidget *window, const QStringList &paths,
                const QString &archiveFolder, const std::function<bool(QStringList *)> &deleteAfter,
                const char *symbol = "kMenuCmdID_Toolbar_Add");
// xdg-email started with an attachment (zpf_mail_start): its process, or the
// result that says why it did not start; wait, when a test sets it, is how
// long its end is waited for, in milliseconds, in place of ZPF_MAIL_WAIT_MS.
typedef struct ZpfProcess ZpfProcess;
struct ZpfMailStart {
  ZpfProcess *process = nullptr;
  int64_t result = ZPFM_ERR_INTERNAL, errnum = 0;
  int64_t wait = 0;
};
ZpfMailStart zpfStartMail(const QString &attachment);
// Native desktop composition, never sends mail: xdg-email started (or the
// start already made, started), then waited for. handedOut says whether it
// started with the attachment, so the mail program may read it: one that was
// never handed out is the caller's to remove. One that runs out of time is
// ended without a wait for its end, which its watch collects.
bool zpfComposeMail(const QString &attachment, QString *error, bool *handedOut = nullptr,
                    const ZpfMailStart *started = nullptr);
