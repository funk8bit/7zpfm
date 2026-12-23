/* operations.h — the changes and transfers, each as the core plans it
 * (zpf_command_plan) and each dialog over its core model, as Qt's
 * transfer.cpp, mutation.cpp, delete.cpp, archive_edit.cpp, link_dialog.cpp
 * and file_parts.cpp: Copy To and Move To with Copy and Move to Same, Delete
 * to the Trash or for good, Rename, Create Folder and Create File, Comment,
 * Link, and Split and Combine. Each run is on a worker in its progress window (progress_window.h),
 * an archive's on the view the panel showed as the command began (its
 * identity); each panel the plan names is listed again unless it has since
 * shown another folder.
 *
 * The windows, named as the tests and the scenario adapter find them:
 * - Copy and Move's dialog ("transferDialog", upstream's CopyDialog.rc),
 *   titled "Copy" or "Move": its caption ("caption"), the destination box as
 *   upstream's CBS_DROPDOWN combo as GTK 4 can have one (G-01): an entry
 *   ("path") and a menu button ("pathList") whose popover lists the
 *   destinations used before ("pathRows"), a pick putting its text in the
 *   entry; "..." ("browse"), a GtkFileDialog choosing a folder, put in the
 *   box with its '/'; the items' information ("info"), plain text; OK and
 *   Cancel ("ok", "cancel"). Escape and the close button are Cancel.
 * - the questions, zpfAsk's small window (G-04): Tree view's about hidden
 *   items ("hiddenItems"); the move out of an archive's and Delete's
 *   ("question"), No the default, the plan's list below ("detail"); the
 *   Trash's for an item it could not move ("trashQuestion"): Try Again (the
 *   default), Skip and Cancel, why below, "Do this for all current items"
 *   ("check").
 * - Create Folder's and Create File's box ("nameDialog") and
 *   Comment's ("commentDialog"), upstream's one-line ComboDialog: the
 *   caption ("caption"), the field ("name"), OK and Cancel; Comment's error
 *   line ("error") says, in the core's words, a comment an archive cannot
 *   take, and the box stays open.
 * - Link's dialog ("linkDialog", LinkDialog.rc): Link from and Link to
 *   ("from", "to") each with its "..." ("fromBrowse", "toBrowse"), a
 *   selected link's target as it stands ("current"), the type ("hard",
 *   "symbolic", enabled as the system makes them), Link ("link", the
 *   default) and Cancel ("cancel"); open across its plan's steps.
 *
 * - Split's and Combine's dialog ("partsDialog", SplitDialog.rc), titled
 *   as the plan titles it: the folder ("path") and "..." ("browse"); Split's
 *   volume sizes as upstream's CBS_DROPDOWN combo as GTK 4 can have one
 *   (G-01): an entry ("sizes") and a menu button ("sizesList") whose popover
 *   lists upstream's sizes ("sizesRows"); Combine's information
 *   ("partsInfo"), plain text; OK and Cancel ("ok", "cancel"); open across
 *   its plan's steps.
 *
 * launch.cpp: Open, Open Inside, Open Outside, View, Edit and Diff, as Qt's
 * launch.cpp and program.h: the core's open plan (zpf_open_plan) and its
 * safety question, the program started without a shell (zpf_process_start)
 * and its end watched (zpf_process_fd, a g_unix_fd_add source), and the
 * external file after it as the core plans it ("ZPF_EXTERNAL"). Its windows:
 * - the safety question before a desktop open of a program ("question"):
 *   Open and Cancel (the default);
 * - the external-file notice ("externalNotice", zpfAsk's small window,
 *   G-04): "Finished Using File(s)" and Keep Recovery (the default), with
 *   the explanation below ("detail") and "Show this next time" ("check")
 *   while it shows them; Diff's question about a changed copy ("question"):
 *   Discard Changes and Keep Recovery (the default); "Update archive"
 *   ("question"): Yes (the default), No and Cancel;
 * - the copy's staging, read and write-back, each in its progress window;
 *   View's folder totals in a window with Cancel ("listingProgress");
 * - leaving a changed archive inside an archive, "Update archive"
 *   ("leaveLevel", zpfAsk's small window): Yes (the default) and No; the
 *   update in its progress window; a failure in a box. */
#ifndef ZPF_GTK_OPERATIONS_H
#define ZPF_GTK_OPERATIONS_H

#include <gtk/gtk.h>

#include "engine_link.h"
#include "../../abi/archive/zpfm_operation_identity.h"
#include "../../abi/commands/zpfm_command_plan.h"
#include "../../abi/navigation/zpfm_navigation.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class ZpfGtkPanel;

// Each step of symbol's plan for input to its end, as Qt's zpfFollowPlan:
// perform does every step but a listing, giving its result, and with gave
// set what a dialog gave (given); list lists the panel the step names. A
// plan that fails is said in a box titled title.
void zpfFollowPlan(GtkWindow *parent, const std::string &title, const char *symbol, const ZpfPlanInput &input,
                   const std::function<int64_t(const ZpfPlanStep &, std::string &given, bool &gave)> &perform,
                   const std::function<void(const ZpfPlanStep &)> &list);
// The same for a plan make starts (its first step, worded through user, the
// lookup's scratch), as zpf_route_leave_plan's. Returns ZPFM_OK at the plan's
// end, or the failure that ended it, said only with say.
int64_t
zpfFollowPlan(GtkWindow *parent, const std::string &title,
              const std::function<int64_t(ZpfCommandPlan **, ZpfPlanStep *, void *user)> &make,
              const std::function<int64_t(const ZpfPlanStep &, std::string &given, bool &gave)> &perform,
              const std::function<void(const ZpfPlanStep &)> &list, bool say = true);

// "...", as upstream's OnButtonSetPath: the system's folder chooser
// (GtkFileDialog) titled "Specify a location for output folder", at the
// folder entry's text names, the folder chosen put in entry with its '/'; a
// chooser that cannot show is said in a box over dialog. *browsing is the
// chooser's cancellable, which the dialog cancels and unrefs as it goes.
// The probe build may answer the chooser (seams.h's choosing).
void zpfChooseFolder(GtkWindow *dialog, GtkWidget *entry, GCancellable **browsing);

// Copy To and Move To ("IDM_COPY_TO", "IDM_MOVE_TO"), Copy and Move to Same
// ("ZPF_COPY_SAME", "ZPF_MOVE_SAME") of panel's items, as the core plans
// them (Qt's zpfTransferDialog), other the other panel while both show
// (NULL otherwise): the questions it names, the dialog over the core's offer
// and information, its destination read as upstream reads it (missing
// folders made, a refusal said, the history kept), the run (a file met that
// exists asked about, "Confirm File Replace"), then the panels listed again
// and the marks cleared as it says.
void zpfTransfer(const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *other, const char *symbol,
                 GtkWindow *parent);
// A copy or move once its destination is known (zpf_transfer_run), on a
// worker in its progress window over parent: from source's view (an
// archive's) or else folder on disk, or with neither items that are
// absolute paths, each under its own name; into destination's view, or else
// path as kind reads it (ZPF_TARGET_*); a file met that exists asked about;
// flags the run's others (ZPFM_TRANSFER_OWN_NAMES). The run's result, with
// listed the rows its items listed added (a drag's messages).
int64_t zpfRunTransfer(GtkWindow *parent, const std::shared_ptr<ZpfOperationIdentity> &source,
                       const std::string &folder, const std::vector<const char *> &items,
                       const std::shared_ptr<ZpfOperationIdentity> &destination, const std::string &path,
                       int64_t kind, bool move, int64_t flags = 0,
                       std::vector<std::string> *listed = nullptr);

// file_clipboard.cpp: the file clipboard, Edit's Cut, Copy and Paste (Ctrl+X,
// Ctrl+C or Ctrl+Insert, Ctrl+V or Shift+Insert), on the display's
// GdkClipboard, as Qt's file_clipboard.cpp writes and reads it.
// Copy and Cut ("IDM_EDIT_COPY", "IDM_EDIT_CUT") of panel's operated items,
// as the core plans them: Tree view's question about hidden items
// ("hiddenItems"), an archive's items exported into the scratch store in a
// progress window, then the clipboard written unless another program
// replaced it meanwhile: the files in Linux's formats (zpfFileListContent),
// Copy's names as text too, and what this process's Paste runs from, marked
// on the content this process set. A failure is said in a box over parent,
// in the plan's words.
void zpfClipboardCopy(ZpfGtkPanel *panel, bool cut, GtkWindow *parent);
// Paste ("IDM_EDIT_PASTE") into the folder panel shows, as the core plans
// it: this process's own Copy or Cut at once, run from its source, a move
// out of an archive asked first ("question"), a Cut used once; another
// program's files once each format it offers has been read (GTK reads only
// asynchronously, G-15), all asked for at the moment of Paste, decoded
// (zpf_file_list_decode) and checked by the plan. The panel is listed again;
// after a complete move the clipboard is cleared, unless it changed since
// Paste. A refusal or a failure is said in a box over the panel's window.
void zpfClipboardPaste(ZpfGtkPanel *panel);
// Whether clipboard holds files Paste takes: this process's own Copy or Cut
// while it can still be pasted (a Cut not yet used, an archive unchanged or
// whose check fails, which Paste says), or another program's offer of text/uri-list or GNOME's list, which Paste
// decodes and checks.
bool zpfClipboardFiles(GdkClipboard *clipboard);
// The Pastes whose reads have not ended, their plans included.
int zpfClipboardReads();
// paths (absolute) as the content of a clipboard or a drag, in each of
// Linux's formats (zpf_file_list_encode: text/uri-list, GNOME's and KDE's,
// cut marking a move), with text, when not empty, as plain text too: a new
// reference.
GdkContentProvider *zpfFileListContent(const std::vector<std::string> &paths, bool cut,
                                       const std::string &text = {});

// Drag and drop (FM.PANEL.DND), in file_clipboard.cpp, as Qt's
// ZpfFileClipboard drags and takes drops: the meaning from the core
// (zpf_transfer_drop), what follows it from its plans ("ZPF_DROP",
// "ZPF_DRAG_END"); the drag's session, its lifetime, GDK's protocol and Ark's
// deferred drag here. The window's panels take drops while the engine can
// transfer: panel, and second where the window has two; active() the index
// of the panel the commands act on, two() whether both show. Drops on the
// window outside the panels go to the panel the core names
// (zpf_transfer_drop_panel). Each GtkDropTargetAsync reads another
// program's formats first (GdkDrop's reads are asynchronous, G-15), then
// decides; this process's own drag is read from its content.
void zpfAcceptDrops(GtkWindow *window, const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *second,
                    std::function<int()> active, std::function<bool()> two);
// The window's panels take no drop and start no drag from now on.
void zpfForgetDrops(GtkWindow *window);
// The drag of panel's operated items, as its drag sources' "prepare" starts
// it (right: with the right button, only on disk), as Qt's prepareDrag: the
// topmost items checked; in Tree view the selected items hidden in collapsed
// folders counted; an archive's items offered as Ark's deferred drag over
// the session bus (ZpfArkRequest), or in compatibility mode and without the
// bus exported into the scratch store first in a progress window (G-14),
// kept for the receiver; the files in Linux's formats with 7zpfm's mark
// ("left" or "right", Qt's application/x-7zpfm-drag) and what this
// process's drop of it takes from its source. The content (a new
// reference) and in *actions what the drag offers (copy and move on disk,
// copy alone for an archive's items and hidden ones), or NULL when nothing
// is dragged (a failure said over the panel's window, "Drag files").
GdkContentProvider *zpfDragContent(ZpfGtkPanel *panel, bool right, GdkDragAction *actions);
// The drag panel's source began: its end (GdkDrag's "dnd-finished", a drop,
// or "cancel") goes to zpfDragEnded.
void zpfDragBegun(ZpfGtkPanel *panel, GdkDrag *drag);
// The drag of content from panel has ended, dropped where a drop took it:
// Ark's request that no one used withdrawn, the core's end ("ZPF_DRAG_END")
// followed, the panel's marks cleared after a drop that went through and
// listed nothing, then what the drag's own copies listed (its export, a drop
// onto a folder on disk here) shown in "7-Zip: Diagnostic messages"
// ("dragMessages"). The source never deletes: file managers move themselves.
void zpfDragEnded(ZpfGtkPanel *panel, GdkContentProvider *content, bool dropped);
// A drop as a drop target has read it, or a test makes it: own the content
// of this process's drag (the GdkDrop's drag's), or else each format another
// program offers that a drop reads, by its MIME type, with its bytes;
// actions what its source allows; keys the modifiers held.
struct ZpfGtkDropOffer {
  GdkContentProvider *own = nullptr;
  std::map<std::string, std::string> formats;
  GdkDragAction actions = GdkDragAction(0);
  GdkModifierType keys = GdkModifierType(0);
};
// Where on a panel a drop is: its list at a point of list(), elsewhere on
// the panel (its path box, its status line), or the window outside the
// panels, which the core gives a panel.
enum class ZpfGtkDropArea {
  List,
  Panel,
  Window
};
// The drop of offer on panel at x, y (in the coordinates of the area's
// widget: list(), the panel's widget(), the window), as
// Qt's ZpfFileClipboard::drop: the core's decision (zpf_transfer_drop) with
// the folder row under the point; another program's Ark drag asked to
// extract onto a folder on disk (its refusal said, "Extract files");
// another program's files that cannot be decoded or that the core's check
// refuses, and a panel whose provider cannot be read, out of memory
// included, refused, and said once the drop is made ("Drag files"); then,
// made, the drop menu of a right-button drag (a
// GtkPopoverMenu at the point,
// or the dropMenu seam) and the core's plan for the drop ("ZPF_DROP"): its
// questions ("question": "Confirm File Copy"; "hiddenItems"), the export
// before Add, the copy or move (this process's drag from its source), the
// panel listed again, and Add to Archive once the drop has returned. While
// the drag moves (made false) the action the pointer shows; made, the
// action the drop was taken with (a move the target made, told as a move;
// the source deletes nothing); 0 when refused.
GdkDragAction zpfDrop(ZpfGtkPanel *panel, ZpfGtkDropArea area, double x, double y,
                      const ZpfGtkDropOffer &offer, bool made);
// The same on window outside its panels at x, y (W-06): on the panel
// zpf_transfer_drop_panel names, the focused one or during this process's
// drag from one panel the other.
GdkDragAction zpfWindowDrop(GtkWindow *window, double x, double y, const ZpfGtkDropOffer &offer, bool made);
// The drops whose work (their reads, their plans, the Add after them) has
// not ended.
int zpfDropsRunning();

// Delete ("IDM_DELETE"; permanent: "ZPF_PERMANENT_DELETE") of panel's
// items, as the core plans it (Qt's ZpfMenuBar::deleteSelection): a refusal
// said, Tree view's question, upstream's question with the folder and the
// names below it, then an archive's delete, the Trash (the core's
// freedesktop Trash, its question for an item it could not move) or a
// permanent delete, and the panel listed again.
void zpfDelete(ZpfGtkPanel *panel, bool permanent, GtkWindow *parent);

// Rename, Create Folder and Create File ("IDM_RENAME", "IDM_CREATE_FOLDER",
// "IDM_CREATE_FILE") in panel, as the core plans them (Qt's
// ZpfMenuBar::mutateName): the box in the plan's words, the change (on disk
// below the panel's folder, never through a link; in an archive on its
// view), a failure on disk said, and the panel listed again with the item
// the plan focuses.
struct ZpfNamePlan;
void zpfMutateName(ZpfGtkPanel *panel, const char *symbol, GtkWindow *parent,
                   ZpfNamePlan *begun = nullptr);
// Rename: the name edited in the list; clicked, by a click on it.
void zpfEditName(ZpfGtkPanel *panel, GtkWindow *parent, bool clicked);

// Comment ("IDM_COMMENT") of panel's item, as the core plans it (Qt's
// ZpfMenuBar::changeComment): read (an archive's on a worker, asking a
// password), the box, set, and the panel listed again, its marks and focus
// kept.
void zpfComment(ZpfGtkPanel *panel, GtkWindow *parent);

// Link ("IDM_LINK") of panel's item, as the core plans it (Qt's
// zpfLinkDialog), other the other panel while both show: the dialog over the
// core's proposal, open while the plan gives it again, a failure said in a
// box over it, and the panel listed again once a link is made.
void zpfLink(ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent);

// file_parts.cpp: Split File and Combine Files ("IDM_SPLIT", "IDM_COMBINE")
// of panel's operated item on disk, as the core plans them (Qt's
// zpfFilePartsDialog), other the other panel while both show: the boxes that
// end the command (titled "7-Zip"), a folder off disk's, several items' or a
// folder's too, the
// dialog over the plan's proposal, open while the plan reads its fields and
// says an incorrect size over it, the 100 volumes' question ("Confirm Splitting": Yes the default, No and
// Cancel), the run in its progress window, whose failure names its file,
// and the panel listed again, its marks and focus kept.
void zpfFileParts(ZpfGtkPanel *panel, ZpfGtkPanel *other, bool split, GtkWindow *parent);

// Open ("IDM_OPEN", mode ZPFM_OPEN_DEFAULT), Open Inside ("IDM_OPEN_INSIDE",
// ZPFM_OPEN_INSIDE), Open Outside ("IDM_OPEN_OUTSIDE"), View
// ("IDM_FILE_VIEW") and Edit ("IDM_FILE_EDIT") of panel's items, as Qt's
// zpfLaunchSelection: ".." focused goes up where the plan says
// (ZPF_OPEN_STEP_UP); View first counts the folders' totals among the items
// on disk, opening nothing once it has (ZPF_OPEN_STEP_TOTALS); View, Edit
// and Open Inside take the focused item, Open and Open Outside each operated
// item (20 at most) as the plan says: its name checked, a folder entered, a
// file opened as an archive in the panel or handed to the desktop's opener
// (xdg-open) or the configured program (zpf_command_read; one that is not an
// executable regular file said as one not found), an archive's member from
// a copy staged in the store. A failure is said in a box over parent.
void zpfLaunchSelection(const ZpfEngineLink *link, ZpfGtkPanel *panel, int64_t mode, GtkWindow *parent);

// Open Inside * and # ("IDM_OPEN_INSIDE_ONE", "IDM_OPEN_INSIDE_PARSER",
// format "*" or "#") of panel's focused item, as Qt's: on "..", the parent;
// a cancel and a file that is no archive say nothing, another failure is
// said in the core's words (zpf_open_failure_text). The menu's * and #
// handler (menu_bar.cpp) sends a focused folder to zpfLaunchSelection
// instead, entered as Open Inside enters it.
void zpfOpenInsideAs(ZpfGtkPanel *panel, const char *format, GtkWindow *parent);

// Whether a Diff program is configured (FM/Diff, zpf_command_read): 1, 0 for
// an empty command, or why the setting could not be read (no descriptor
// free; a store that cannot be read gives the default, none), which is
// neither. Out of memory, a setting's read outside any operation, ends 7zpfm
// at the fatal exit (core/os/fatal_exit.hpp).
int64_t zpfDiffConfigured();

// Diff ("IDM_DIFF") while a Diff program is configured, as Qt's
// zpfDiffSelection: the pair as the core makes it (zpf_diff_pair), other
// the other panel while both show (NULL otherwise); a file on disk handed
// as it is, an archive's member as a copy staged in the store, a folder of
// an archive refused; the copies once the program has ended as the core
// plans Diff's (ZPF_EXTERNAL_PLAN_DIFF). A setting that could not be read
// (zpfDiffConfigured) starts nothing, said with its reason.
void zpfDiffSelection(const ZpfEngineLink *link, ZpfGtkPanel *panel, ZpfGtkPanel *other, GtkWindow *parent);

// Open Outside of path, a file or folder on disk (Delete Temporary Files'
// list), as Qt's zpfOpenOutsidePath: its name checked, the desktop's opener
// started with it (its safety question first for a program); a failure said
// over parent, or once parent has closed over the window it was over.
bool zpfOpenOutsidePath(GtkWindow *parent, const std::string &path);

// The levels route leaves, innermost first, as the core plans them
// (zpf_route_leave_plan), as Qt's zpfLeaveArchiveLevels: a changed one
// asked about ("Update archive", Yes and No), Yes writing it into the level
// above in its progress window; a copy whose update failed kept in a
// recovery item of the store, and the failure said in a box over parent.
// Returns ZPFM_OK once they are left, or the failure of a plan that could
// not go on (out of memory), unsaid: the levels stay held and shown, and
// the move or the close that leaves them stops there and says it.
int64_t zpfLeaveArchiveLevels(ZpfRoute *route, int64_t leaving, GtkWindow *parent);

#endif
