// The operations the panels run, each in its own file as Swift's are:
// archive_edit.cpp, delete.cpp, archive_level.cpp, transfer.cpp,
// file_parts.cpp, verify.cpp and link_dialog.cpp; the hidden-items question
// several of them ask is Tree view's (list_modes.cpp).
#pragma once
#include <QString>
#include <QStringList>
#include <QByteArray>
#include <vector>
#include <functional>
#include <cstdint>
#include "folder_model.h"
#include "../../abi/transfer/zpfm_transfer_target.h"
class QWidget;
class ZpfFolderModel;
struct ZpfEngineLink;
// archive_edit.cpp
int64_t zpfRunArchiveCreateFolder(const QString &name, QWidget *, ZpfFolderModel::OperationIdentity);
int64_t zpfReadArchiveComment(const QString &name, QWidget *parent,
                              ZpfFolderModel::OperationIdentity identity, QString *text);
int64_t zpfRunArchiveComment(const ZpfEngineLink *, const QString &name, const QString &comment, QWidget *,
                             ZpfFolderModel::OperationIdentity);
int64_t zpfRunArchiveRename(const ZpfEngineLink *, const QString &name, const QString &newName, QWidget *,
                            ZpfFolderModel::OperationIdentity);
int64_t zpfRunArchiveDelete(const ZpfEngineLink *, const QStringList &names, QWidget *,
                            ZpfFolderModel::OperationIdentity);
// delete.cpp
// A permanent delete of names in the folder root on disk, in a "Deleting..."
// window (zpf_delete_items).
int64_t zpfRunDelete(const QString &root, const QStringList &names, QWidget *);
// Moving names in root to the Trash in a "Deleting..." window: move takes one
// (its result: ZPFM_OK, or the failure with its words), ask is the question
// about one that was not moved (run on this thread), answering a ZPF_TRASH_*
// answer. Out of memory ends the run, reported, nothing asked (zpfm_trash.h).
int64_t
zpfRunTrash(const QString &root, const QStringList &names, QWidget *,
            const std::function<int64_t(const QString &name, QString *failure)> &move,
            const std::function<int64_t(const QString &name, const QString &failure, bool *all)> &ask);
// list_modes.cpp
// Tree view: before a command that removes the items it acts on (symbol, as
// zpf_tree_question takes it), the question about hidden selected items in
// the core's words: Yes acts on all, No on the rows shown (*shownOnly),
// Cancel on none (false; No with none shown too, or with the rows shown
// unread, said). hidden: their count, or -1 to ask the model; a model whose
// answer cannot be read is Cancel, said. True with no question.
bool zpfAskHiddenItems(QWidget *, const QString &title, ZpfFolderModel *, const char *symbol, bool *shownOnly,
                       int64_t hidden = -1);
// archive_level.cpp
// The levels route leaves, innermost first, as the core plans them
// (zpf_route_leave_plan): its boxes, its update windows and the copy kept.
// Returns ZPFM_OK once they are left, or the failure of a plan that could
// not go on (out of memory), unsaid: the levels stay held and shown, and
// the move or the close that leaves them stops there and says it.
int64_t zpfLeaveArchiveLevels(ZpfRoute *route, int64_t leaving, QWidget *);
// transfer.cpp
// The question before a move out of an archive view as a plan words it
// (ZPF_TRANSFER_PLAN_MOVE_OUT, ZPF_PASTE_PLAN_MOVE_OUT; moving out of an
// archive removes the items from it, which 7zFM refuses, DIVERGENCES.md): Yes
// or No, No the default, the names below it; true for Yes.
bool zpfAskMoveOut(QWidget *, const QString &title, const QString &text, const QString &names);
// Each step of a command's plan to its end (zpf_command_plan), the plan made
// by make: perform does a box's, a dialog's, a run's and a marks step and
// list lists the panel a step names again; a failure that ends the plan is
// returned (ZPFM_OK at its end) and, with say, said, titled title.
int64_t zpfFollowPlan(QWidget *window, const QString &title,
                      const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *)> &make,
                      const std::function<int64_t(const ZpfPlanStep &, QByteArray *)> &perform,
                      const std::function<void(const ZpfPlanStep &)> &list, bool say = true);
// Copy or Move, as upstream's OnCopy asks for the destination, listing the
// destinations used before (FM/CopyHistory) and naming the items; copyToSame
// for Shift+F5 and Shift+F6, the dialog with the focused item's name; other
// is the other panel (null with one panel).
void zpfTransferDialog(const ZpfEngineLink *, ZpfFolderModel *, bool move, QWidget *, bool copyToSame = false,
                       ZpfFolderModel *other = nullptr);
// A Copy or Move once its destination was read: the core's run
// (zpf_transfer_run) in a progress window. kind is how the destination was
// read (ZPF_TARGET_*: ARCHIVE for a typed archive path, opened first, its
// password asked for); a destination identity is the other panel's view.
// source empty with no source identity: names are absolute paths, files from
// another program. flags: MOVE, and TO_NAME for one item's new path. listed,
// when given, gets the rows the window listed (a drag's messages).
int64_t zpfRunTransfer(const ZpfEngineLink *, const QString &source, const QString &destination,
                       const std::vector<QByteArray> &names, int64_t flags, QWidget *,
                       ZpfFolderModel::OperationIdentity sourceIdentity = {},
                       ZpfFolderModel::OperationIdentity destinationIdentity = {},
                       int64_t kind = ZPF_TARGET_FOLDER, QStringList *listed = nullptr);
// file_parts.cpp
// Split File (split) or Combine Files as the core plans them
// (zpf_command_plan); other is the other panel (null with one panel).
void zpfFilePartsDialog(const ZpfEngineLink *, ZpfFolderModel *, bool split, QWidget *,
                        ZpfFolderModel *other = nullptr);
// verify.cpp
// Test ("Test") or a hash of names in the model's folder: the one path of the
// File menu, the toolbar and the 7-Zip submenu. Without names, the operated
// items, or every item when none is (upstream's Get_ItemIndices_OperSmart).
// folder, when given, is the folder on disk the names are below in place of
// the model's (the desktop action's archives of several folders).
void zpfVerifyDialog(ZpfFolderModel *, const char *method, QWidget *, const QStringList *names = nullptr,
                     const QString &folder = QString());
// link_dialog.cpp
// Link for the model's one operated item, proposing other's folder on disk
// (null with one panel).
void zpfLinkDialog(const ZpfEngineLink *, ZpfFolderModel *, ZpfFolderModel *other, QWidget *);
