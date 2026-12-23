#ifndef ZPFM_COMMAND_PLAN_H
#define ZPFM_COMMAND_PLAN_H
#include "../zpfm.h"
#include "../extract/zpfm_extract.h"
#include "../navigation/zpfm_navigation.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* A command's plan, for every frontend: the steps a command takes, in order,
   and after each step's result the next, as the core decides. Upstream's
   command handlers string these together (what is asked, in which order, what
   is listed again with which focus); the plan is that sequence, with each
   step's words. Open has its own (zpf_open_plan, launch/zpfm_open_safety.h).

   The frontend keeps every widget: it does the step it is given (shows the
   box or the dialog, runs the operation on its worker, lists the panel),
   gives the step's result to zpf_command_plan_next, at once or later from its
   event loop, and does the step that gives, until ZPF_PLAN_DONE. A plan is
   used on one thread at a time, as a presentation model (docs/abi.md). Each
   command's plan says which dialogs and operations its steps name and what
   their flags and strings hold.

   A step (ZpfPlanStep), by kind:
   - ZPF_PLAN_DONE: the command is over;
   - ZPF_PLAN_QUESTION: a box titled title says text, with the buttons what
     names (ZPF_PLAN_ASK_*); its result is the button chosen;
   - ZPF_PLAN_DIALOG: the dialog what names, titled title, proposing path
     and name; its result is ZPF_PLAN_OK or ZPF_PLAN_CANCEL, with what the
     user typed or chose as text where the plan reads it;
   - ZPF_PLAN_RUN: the operation what names, on path and name, with flags;
     its result is the operation's;
   - ZPF_PLAN_LIST: panel is listed again, the item name focused ("" keeps
     the focus as the listing keeps it) and selected among the marks, or
     with ZPF_PLAN_LIST_ALONE in flags alone, as a new item (the marks
     cleared, unless the frontend's alternative selection keeps them);
   - ZPF_PLAN_MARKS: panel's marks are cleared.
   panel is a panel's index, 0 or 1; a string the step has no use for is "".
   items and count are the items a step acts on, as its command's plan names
   them, NULL and 0 where it names none. */
#define ZPF_PLAN_DONE INT64_C(0)
#define ZPF_PLAN_QUESTION INT64_C(1)
#define ZPF_PLAN_DIALOG INT64_C(2)
#define ZPF_PLAN_RUN INT64_C(3)
#define ZPF_PLAN_LIST INT64_C(4)
#define ZPF_PLAN_MARKS INT64_C(5)
#define ZPF_PLAN_LIST_ALONE INT64_C(1) /* LIST */
/* A box's buttons. A box closed another way (Escape, its window closed)
   gives CANCEL where it has the button, OK for a message, otherwise NO. */
#define ZPF_PLAN_ASK_OK INT64_C(0) /* a message */
#define ZPF_PLAN_ASK_YES_NO INT64_C(1)
#define ZPF_PLAN_ASK_YES_NO_CANCEL INT64_C(2)
#define ZPF_PLAN_ASK_OK_CANCEL INT64_C(3)
/* The button that closed a box or a dialog, as its step's result. */
#define ZPF_PLAN_OK INT64_C(0)
#define ZPF_PLAN_YES INT64_C(1)
#define ZPF_PLAN_NO INT64_C(2)
#define ZPF_PLAN_CANCEL INT64_C(3)
typedef struct ZpfPlanStep {
  int64_t kind;  /* ZPF_PLAN_DONE ... ZPF_PLAN_MARKS */
  int64_t what;  /* a box's buttons, or the dialog or operation the plan names; else 0 */
  int64_t panel; /* the panel the step is for, 0 or 1 */
  int64_t flags; /* the plan's, by step; else 0 */
  const char *title;
  const char *text;
  const char *path;
  const char *name;
  const char *const *items;
  int64_t count;
} ZpfPlanStep;
/* What a command is planned for, read only while zpf_command_plan runs: the
   plan keeps what it needs and no reference to the folders. panel is the
   index of the panel the command runs in, 0 or 1; folder its folder and
   other the other panel's, NULL where the command needs none; flags and
   argument are the command's plan's, 0 and NULL where it takes none; get
   the settings store's reader (zpfm_settings_get, as zpf_extract_load takes
   it), NULL for a plan that reads no setting; result a result the command's
   plan names, ZPFM_OK where it takes none; items and count the paths the
   command's plan names (a drop's), NULL and 0 where it takes none. */
typedef struct ZpfPlanInput {
  int64_t panel;
  ZpfmFolder *folder;
  ZpfmFolder *other;
  int64_t flags;
  const char *argument;
  ZpfExtractSettingsGet get;
  int64_t result;
  const char *const *items;
  int64_t count;
} ZpfPlanInput;
typedef struct ZpfCommandPlan ZpfCommandPlan;
/* The start ("ZPF_START"): the panels 7zpfm opens and what it says as it
   starts, as upstream's file manager starts (FM.cpp's WinMain, App.cpp's
   CApp::Create): panel 0, then panel 1, but the active panel 1 first when
   the start path is a file (there and no folder, links followed: upstream's
   needOpenArc), which it opens as an archive, so that one that does not open
   ends 7zpfm before panel 0 opens. input: panel the panel that was
   active (zpfm_layout.h's current), which takes the start path; flags
   ZPF_START_TWO_PANELS when both show, ZPF_START_STAY_OPEN where a start
   path that does not open leaves 7zpfm open (macOS: DIVERGENCES.md),
   ZPF_START_NO_PANELS for a window without them (a desktop action's: only
   what is said once it shows); argument the path 7zpfm was started with,
   absolute (zpf_navigation_absolute) or as given where it cannot be made
   so, NULL for none; get the store's reader (each panel's saved folder,
   zpf_panel_path_load); result the window layout's read (zpfm_layout_load).
   Its steps:
   - RUN ZPF_START_OPEN: panel opens path with the reach in flags
     (flags & ZPF_START_REACH: ZPF_NAVIGATION_START for the start path, else
     ZPF_NAVIGATION_NEAREST); with ZPF_START_HIDDEN the panel is hidden first
     (zpf_route_visit HIDDEN), so its listing is no visit Folders History
     keeps, as upstream creates a panel only once it shows. Its result is
     the open's; after a failure text is what zpf_navigation_failure_text
     says of it (with the archive's open errors), empty after a cancel. The
     active panel takes the start path, each other panel its saved folder.
     A saved folder that does not open, or nothing saved, gives Volumes, then
     "/"; the first saved folder that did not open is said once the window
     shows (DIVERGENCES.md). A start path that does not open is said, and
     7zpfm ends, as upstream's; with ZPF_START_STAY_OPEN the panel shows the
     folder holding it instead (Volumes for a path that is not absolute). A
     panel that cannot show even "/" is said, and 7zpfm ends, as upstream
     ends when a panel cannot be made.
   - QUESTION ZPF_PLAN_ASK_OK: a warning box titled title says text.
   - RUN ZPF_START_SAY: the status line (the window's, or the active
     panel's) says text in place of what it said.
   - RUN ZPF_START_SHOW: the panels are open; the window shows, and the
     steps after it are said in it.
   - DONE: with ZPF_START_EXIT 7zpfm ends here, its window not shown.
   What is said, in order: the window layout that could not be read (a SAY
   before the panels open, so that what they say of their own settings as
   the window shows comes after it); a start path that does not open (a
   box); once the window shows, the settings file's warning (a box,
   zpf_settings_store_warning_text), then the saved folder that did not
   open (a SAY). */
#define ZPF_START_TWO_PANELS INT64_C(1)
#define ZPF_START_STAY_OPEN INT64_C(2)
#define ZPF_START_NO_PANELS INT64_C(4)
#define ZPF_START_OPEN INT64_C(1)
#define ZPF_START_SAY INT64_C(2)
#define ZPF_START_SHOW INT64_C(3)
#define ZPF_START_REACH INT64_C(3)
#define ZPF_START_HIDDEN INT64_C(4)
#define ZPF_START_EXIT INT64_C(1)
/* Extract: the menu's and the toolbar's ("kMenuCmdID_Toolbar_Extract",
   upstream's CPanel::ExtractArchives) and the 7-Zip submenu's ("kExtract",
   "kExtractHere", "kExtractTo", upstream's context menu's ExtractArchives),
   for the panel's operated items, archives on disk or the items of an
   archive's view, where the toolbar's is refused: there Extract is Copy To
   ("IDM_COPY_TO"), as upstream's, and the frontend runs that. input: panel and folder the panel's; argument
   the folder's path as the panel shows it (zpf_route_text's ZPF_ROUTE_PATH:
   in an archive inside an archive, through the archives), NULL for the
   folder's own (ZPFM_FOLDER_PROP_PATH). The desktop action's archives of several folders
   (zpf_cli_desktop_selection's ITEMS), as upstream's shell extension hands
   them to ExtractArchives: the submenu's symbols with folder NULL and items
   and count the archives' paths, absolute, proposed in the first's folder
   (its folderPrefix); the run extracts those paths. Its steps:
   - DIALOG ZPF_EXTRACT_PLAN_DIALOG ("kMenuCmdID_Toolbar_Extract", "kExtract"):
     the Extract dialog titled title, proposing the folder path
     (zpf_extract_proposal: on disk the folder that holds one archive, as Flat
     View lists it, or the submenu's first; in an archive's view beside the
     archive) and name, the
     separate folder's name (zpf_extract_folder_name of the archive, or of the
     view's archive folder; "*" for several archives), with
     ZPF_EXTRACT_PLAN_BATCH in flags for several archives on disk. The title
     is upstream's: "Extract : " and the archive's path for one archive,
     "Extract" for several; in an archive's view the names joined by ", ".
     Its OK gives as text the folder the fields name (zpf_extract_destination
     against path); Cancel ends the plan.
   - RUN ZPF_EXTRACT_PLAN_RUN: the items extracted into path, which ends in "*"
     for each of several archives' own folder (Extract to "name/"). name is
     the folder made beneath path for Extract to "name/", without following a
     link: one archive's own (zpf_extract_batch's folders, a list of one), or
     the view's (zpf_operation_read_extract_into's leaf); "" for none. After
     the dialog the dialog's choices apply; without it upstream's defaults,
     and ZPF_EXTRACT_PLAN_ELIM_DUP in flags removes a duplicated root folder
     (zpf_extract_to_eliminates, for Extract to "name/").
   - LIST, after any result of the run: the panel it ran in. */
#define ZPF_EXTRACT_PLAN_DIALOG INT64_C(1)
#define ZPF_EXTRACT_PLAN_RUN INT64_C(2)
#define ZPF_EXTRACT_PLAN_BATCH INT64_C(1)
#define ZPF_EXTRACT_PLAN_ELIM_DUP INT64_C(1)
/* "SHA-256 -> name.sha256" ("kHash_Generate_SHA256", the 7-Zip submenu's,
   upstream's CalcChecksum with its name): the panel's operated items on disk.
   input: panel, folder and argument as Extract's. Its steps:
   - RUN ZPF_GENERATE_PLAN_RUN: the items' SHA-256 written at once to path, in
     the panel's folder, named after the items (zpf_archive_default_name for a
     hash) with ".sha256"; with ZPF_GENERATE_PLAN_MERGE an existing file is
     merged without a question (zpf_checksum_generate_text's merge), as
     upstream's. No results window follows.
   - LIST, after any result of the run: the panel (DIVERGENCES.md). */
#define ZPF_GENERATE_PLAN_RUN INT64_C(1)
#define ZPF_GENERATE_PLAN_MERGE INT64_C(1)
/* Add: the menu's and the toolbar's ("kMenuCmdID_Toolbar_Add", upstream's
   CPanel::AddToArchive), the 7-Zip submenu's ("kCompress", "kCompressEmail",
   "kCompressTo7z", "kCompressTo7zEmail", "kCompressToZip",
   "kCompressToZipEmail", upstream's context menu's CompressFiles) for the
   panel's operated items on disk (ZPFM_SEL_OPERATED, upstream's
   Get_ItemIndices_Operated), and a drop's ("kMenuCmdID_Toolbar_Add",
   upstream's CompressDropFiles). input: panel and folder the panel's,
   argument the folder's path as the panel shows it (NULL for its own); for a
   drop, folder NULL, items and count the dropped paths, absolute, argument
   the folder the archive is proposed in (zpf_transfer_drop_folder); the
   desktop action's Add of items of several folders or one named twice
   (zpf_cli_desktop_selection's ITEMS) gives its paths so under its own
   symbol, argument the first's folder, as upstream's shell extension hands
   them to CompressFiles. A drop's
   items run below the folder above them all, each stored under its own name
   as upstream's 7zG stores the absolute paths it is handed; two of one name
   (folders included) are refused by the run, as 7zG refuses them
   ("Duplicate filename on disk:"). A step that says a failure is a QUESTION
   ZPF_PLAN_ASK_OK titled title ("Add to Archive"), which text says. Its
   steps:
   - QUESTION ZPF_PLAN_ASK_OK: an item that cannot be examined
     (zpf_compress_single_input), "name : reason"; the plan ends.
   - DIALOG ZPF_ADD_PLAN_DIALOG ("kMenuCmdID_Toolbar_Add", "kCompress",
     "kCompressEmail"): the Add dialog titled title, proposing path, the
     archive in the items' folder (a drop's: argument) under upstream's name
     for them (zpf_archive_default_name) with ".7z", which the dialog renames
     for the format it restores; name the one file's name without its folder
     (zpf_compress_archive_name's original), "" for several items or a
     folder; text the folder the items are named from, as the run's name.
     flags: ZPF_ADD_PLAN_SINGLE for one file
     (zpf_compress_set_single_file), ZPF_ADD_PLAN_EMAIL for Compress and
     email (ZPF_C_FLAG_EMAIL, ZPF_COMPRESS_EMAIL's checks). Its OK, once its
     checks and questions are past, gives as text the archive's path the
     fields name; Cancel ends the plan.
   - DIALOG ZPF_ADD_PLAN_DEFAULTS (the others): no dialog, as upstream's:
     the defaults (an unloaded zpf_compress) of the format text names ("7z",
     "zip"), for the archive name in folder path; flags as the dialog's.
     Without ZPF_ADD_PLAN_EMAIL the frontend asks OK's checks
     (ZPF_COMPRESS_QUICK); OK (text NULL) goes on, Cancel ends the plan.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_ADD_PLAN_DELETING in flags: after
     the dialog in Tree view, with operated items hidden in collapsed folders
     (zpf_tree_question's "ZPF_ADD_DELETE_AFTER"), text its words. It is shown
     only while the dialog's Delete files after compression is on; otherwise
     the frontend answers YES without showing it. Yes adds every item, No the
     shown ones, Cancel none, as No with none shown.
   - RUN ZPF_ADD_PLAN_ATTACH (Compress and email): the frontend makes the
     attachment's folder (the store's mail item, ZPF_SCRATCH_MAIL) for name,
     the name the attachment takes (the typed one; on Linux as
     zpf_mail_attachment_name makes it). Its result is ZPFM_OK with the folder
     as text, or a failure with its reason as text, which the plan says
     (ZPF_FRONTEND_TEXT_ATTACHMENT_FOLDER) before it ends. A typed name that
     names no file is said as ZPF_COMPRESS_CHECK_PATH's message instead.
   - RUN ZPF_ADD_PLAN_RUN: the items compressed into path, named from the
     folder name, with the dialog's choices or the defaults; with
     ZPF_ADD_PLAN_SHOWN only the shown ones (ZPF_SEL_OPERATED_SHOWN). Compress
     and email's archive is made in the attachment's folder whatever folder
     was typed, as upstream's Update makes it in a temporary folder; with
     ZPF_ADD_PLAN_MAIL_FIRST the run's before_delete (zpfm_archive.h) hands it
     to the mail program, so that Delete files after compression deletes no
     file before the mail program has it, and keeps every file when the mail
     program cannot start, as upstream's Update mails it first.
   - RUN ZPF_ADD_PLAN_MAIL (Compress and email, after any result of the run):
     path handed to the mail program, with ZPF_ADD_PLAN_MADE when the run made
     it (ZPFM_OK, ZPF_ARCHIVE_CREATED_WITH_OMISSIONS or _SOURCES_RETAINED),
     unless the run's before_delete handed it out already; neither: it is not
     handed out. Its result is ZPFM_OK once the mail program has it, else a
     failure; text what to say of it, NULL for nothing. The plan says it.
   - RUN ZPF_ADD_PLAN_DISCARD: an attachment never handed out goes, its
     folder path removed (zpf_scratch_discard), as upstream's temporary
     folder; a failure gives its reason as text, which the plan says
     (ZPF_FRONTEND_TEXT_REMOVE_FOLDER). One handed out is kept for the mail
     program, which may read it later.
   - LIST, after any result of the run: the panel (DIVERGENCES.md). */
#define ZPF_ADD_PLAN_DIALOG INT64_C(1)
#define ZPF_ADD_PLAN_DEFAULTS INT64_C(2)
#define ZPF_ADD_PLAN_ATTACH INT64_C(3)
#define ZPF_ADD_PLAN_RUN INT64_C(4)
#define ZPF_ADD_PLAN_MAIL INT64_C(5)
#define ZPF_ADD_PLAN_DISCARD INT64_C(6)
#define ZPF_ADD_PLAN_SINGLE INT64_C(1)     /* DIALOG */
#define ZPF_ADD_PLAN_EMAIL INT64_C(2)      /* DIALOG */
#define ZPF_ADD_PLAN_DELETING INT64_C(1)   /* QUESTION */
#define ZPF_ADD_PLAN_SHOWN INT64_C(1)      /* RUN ZPF_ADD_PLAN_RUN */
#define ZPF_ADD_PLAN_MAIL_FIRST INT64_C(2) /* RUN ZPF_ADD_PLAN_RUN */
#define ZPF_ADD_PLAN_MADE INT64_C(1)       /* RUN ZPF_ADD_PLAN_MAIL */
/* Copy To and Move To ("IDM_COPY_TO", "IDM_MOVE_TO"), Copy to Same and Move
   to Same ("ZPF_COPY_SAME", "ZPF_MOVE_SAME"), as upstream's CApp::OnCopy:
   input: panel and folder the panel's, argument the folder's path as the
   panel shows it (NULL for its own), other the other panel's folder when
   both show, else NULL. The items: for Copy and Move to Same the focused one
   (none focused: the plan ends), in a folder on disk only; otherwise every
   item when none is selected (ZPFM_SEL_OPERATED_SMART). Its steps:
   - QUESTION ZPF_PLAN_ASK_OK, titled title ("Copy" or "Move"): Copy or Move
     to Same outside a folder on disk says text, ZPF_TARGET_UNSUPPORTED's
     words (zpf_transfer_refusal_text), as upstream's; the plan ends.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_TRANSFER_PLAN_HIDDEN in flags:
     Move To in Tree view with operated items hidden in collapsed folders
     (zpf_tree_question's "IDM_MOVE_TO"), titled "Move", text its words. Yes
     acts on every item, No on the shown ones (ZPF_SEL_OPERATED_SHOWN), Cancel
     on none, as No with none shown.
   - DIALOG ZPF_TRANSFER_PLAN_DIALOG: the Copy or Move dialog titled title,
     proposing path (zpf_transfer_offer: Copy and Move to Same the item's
     name, else the other panel's folder, or with one panel this one's
     nearest real folder); text the items' information
     (zpf_transfer_info_text); name the other panel's folder its reading takes
     (zpf_transfer_target's other), "" with one panel; the other panel's
     folder is the path that panel shows (ZPF_ROUTE_PATH), an archive inside
     an archive by the archives that hold it, never its private copy; items
     the items, as the reading takes them; flags ZPF_TRANSFER_PLAN_MOVE for a move,
     ZPF_TRANSFER_PLAN_SAME for Copy and Move to Same. The frontend reads
     the destination typed (zpfm_transfer_target.h: made, refused, kept in
     the history, as OnCopy) and keeps how it was read for the run; OK gives
     the destination's path as text, Cancel (or a refusal said) ends the plan.
   - QUESTION ZPF_PLAN_ASK_YES_NO, ZPF_TRANSFER_PLAN_MOVE_OUT in flags: a move
     out of an archive's view asks first (DIVERGENCES.md): title and text its
     words (zpf_transfer_move_out_text), path the items' names as the panel
     shows them, one a line, shown below it; No is the default, and ends the
     plan.
   - RUN ZPF_TRANSFER_PLAN_RUN: the items copied or moved
     (ZPF_TRANSFER_PLAN_MOVE) to path, the destination the dialog gave, as
     the dialog read it (zpf_transfer_run).
   - LIST and MARKS, after any result of the run, as OnCopy: the panel listed
     again for a move, Copy or Move to Same or one panel shown, the other
     panel unless Copy or Move to Same, and the panel's marks cleared unless
     Copy or Move to Same. */
#define ZPF_TRANSFER_PLAN_DIALOG INT64_C(1)
#define ZPF_TRANSFER_PLAN_RUN INT64_C(2)
#define ZPF_TRANSFER_PLAN_MOVE INT64_C(1)     /* DIALOG, RUN */
#define ZPF_TRANSFER_PLAN_SAME INT64_C(2)     /* DIALOG */
#define ZPF_TRANSFER_PLAN_HIDDEN INT64_C(1)   /* QUESTION */
#define ZPF_TRANSFER_PLAN_MOVE_OUT INT64_C(2) /* QUESTION */
/* Delete ("IDM_DELETE") and Shift+Delete ("ZPF_PERMANENT_DELETE"), as
   upstream's DeleteItems: input: panel and folder the panel's, argument the
   folder's path as the panel shows it (NULL for its own). Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: Delete refused (zpf_command_gate's
     "IDM_DELETE"), titled "7zpfm", says text, why
     (zpf_command_refusal_text), as upstream's CheckBeforeUpdate; one it has
     no words for says nothing. The plan ends.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_DELETE_PLAN_HIDDEN in flags: in
     Tree view with operated items hidden in collapsed folders
     (zpf_tree_question's "IDM_DELETE"), titled "Delete", text its words. Yes
     acts on every item, No on the shown ones, Cancel on none, as No with
     none shown.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_DELETE_PLAN_CONFIRM in flags:
     upstream's question for the operated items, a folder and items below it
     taken as the folder alone (zpf_names_topmost; not in an archive's Flat
     View, where a folder is its own entry alone): title and text its words
     (zpf_delete_question_text: one file, one folder or several items, for
     the Trash when they go there), path the list shown below it, the folder
     as the panel shows it, a blank line and the items' names as the panel
     shows them, one a line; items the items. Only Yes deletes. No is the
     default, or Yes with ZPF_DELETE_PLAN_YES in flags, for the Trash.
   - RUN ZPF_DELETE_PLAN_TRASH (on disk, zpf_delete_uses_trash),
     ZPF_DELETE_PLAN_DELETE (on disk, permanently: zpf_delete_items) or
     ZPF_DELETE_PLAN_ARCHIVE (an archive's view:
     zpf_operation_mutation_delete): the items deleted from path, the
     folder; title is the question's, which the Trash's question for an item
     it could not move takes (zpfm_trash.h, ZPF_FRONTEND_TEXT_TRASH_FAILED).
   - LIST, after any result of the run but an archive's cancelled change
     (ZPFM_ERR_ABORTED): the panel, its focus at its place, as upstream's. */
#define ZPF_DELETE_PLAN_TRASH INT64_C(1)
#define ZPF_DELETE_PLAN_DELETE INT64_C(2)
#define ZPF_DELETE_PLAN_ARCHIVE INT64_C(3)
#define ZPF_DELETE_PLAN_HIDDEN INT64_C(1)  /* QUESTION */
#define ZPF_DELETE_PLAN_CONFIRM INT64_C(2) /* QUESTION */
#define ZPF_DELETE_PLAN_YES INT64_C(4)     /* QUESTION: Yes is the default */
/* Rename, Create Folder and Create File ("IDM_RENAME", "IDM_CREATE_FOLDER",
   "IDM_CREATE_FILE"), as upstream's RenameFile with OnEndLabelEdit,
   CreateFolder and CreateFile (PanelOperations.cpp): input: panel and folder
   the panel's, argument the folder's path as the panel shows it (NULL for
   its own). Rename's item is the focused one, or with none focused the one
   operated item (the gate's rule). Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: the command refused (zpf_command_gate's
     symbol; Create File in an archive is one), titled "7zpfm", says text,
     why (zpf_command_refusal_text), as upstream's CheckBeforeUpdate; one it
     has no words for says nothing. The plan ends.
   - DIALOG ZPF_NAME_PLAN_DIALOG: the name asked for. Rename's is edited in
     the list, as upstream's, the plan held until the edit ends (it names its
     item, wherever the focus goes meanwhile); a Create's in a box. title
     ("Rename", "Create Folder", "Create File") and text, its caption
     ("Name:", "Folder name:", "File Name:"), word a box; name is proposed:
     Rename's item's own name as the panel shows it (a Flat View item's
     without its folders), else
     upstream's default ("New Folder", "New File"); path the folder. OK gives
     the name typed as text (NULL for an empty one); Cancel ends the plan.
   - QUESTION ZPF_PLAN_ASK_OK: in an archive's view, a name it cannot take
     (zpf_name_check's ZPF_NAME_ARCHIVE | ZPF_NAME_PATH) is said before
     anything runs, title and text zpf_mutate_failure_text's for it; the plan
     ends.
   - RUN ZPF_NAME_PLAN_RUN (on disk: zpf_mutate_path) or ZPF_NAME_PLAN_ARCHIVE
     (an archive's view: zpf_operation_mutation_rename, or _create_folder),
     flags the operation (zpfm.h's ZPFM_MUTATE_RENAME, _CREATE_FOLDER or
     _CREATE_FILE), in path, the folder: name zpf_mutate_path's name (the
     item renamed, as the panel lists it, or the name typed), text its
     new_name (the name typed for Rename, else ""). A failure on disk the
     frontend says, titled and worded by zpf_mutate_failure_text for name; an
     archive's change lists its own in its window.
   - LIST, after any result of the run but a failed Create File or an
     archive's cancelled change (ZPFM_ERR_ABORTED), as upstream's: the panel,
     name focused as zpf_mutate_focus gives it (the renamed item, the old
     one after a failed rename, a new item's first folder; "" after a failed
     Create Folder), with ZPF_PLAN_LIST_ALONE after a Create that ran. */
#define ZPF_NAME_PLAN_DIALOG INT64_C(1)
#define ZPF_NAME_PLAN_RUN INT64_C(2)
#define ZPF_NAME_PLAN_ARCHIVE INT64_C(3)
/* Comment ("IDM_COMMENT"), as upstream's ChangeComment (PanelOperations.cpp):
   input: panel and folder the panel's, argument the folder's path as the
   panel shows it (NULL for its own). The item is Rename's. Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: refused, as Rename's; the plan ends.
   - QUESTION ZPF_PLAN_ASK_OK: on disk, a comment that cannot be read from
     the folder's descript.ion (zpf_mutate_comment, read as the plan is made),
     title and text zpf_mutate_failure_text's ZPF_MUTATE_COMMENT; the plan
     ends.
   - RUN ZPF_COMMENT_PLAN_READ: in an archive's view, name's comment read in
     path, the folder (zpf_operation_comment_get), asking a password, in a
     window that lists a failure. Its result is ZPFM_OK with the comment as
     text (NULL for none), or a failure (a cancel among them), which ends the
     plan.
   - DIALOG ZPF_COMMENT_PLAN_DIALOG: upstream's one-line box titled title (the
     item as the panel shows it, " : " and "Comment"), with text its caption
     ("&Comment:"), proposing name, the comment; with ZPF_COMMENT_PLAN_CHECKED
     in flags (an archive's view) its OK takes only a comment
     zpf_operation_comment_check accepts, and refuses another in the box,
     which stays open. OK gives the comment as text (NULL for an empty one,
     which removes it); Cancel ends the plan.
   - RUN ZPF_COMMENT_PLAN_SET (on disk: zpf_mutate_comment_set, its failure
     said by the frontend as the read's) or ZPF_COMMENT_PLAN_ARCHIVE (an
     archive's view: zpf_operation_mutation_comment): name's comment set to
     text, in path.
   - LIST, after any result of the run but an archive's cancelled change: the
     panel, its marks and focus kept. */
#define ZPF_COMMENT_PLAN_READ INT64_C(1)
#define ZPF_COMMENT_PLAN_DIALOG INT64_C(2)
#define ZPF_COMMENT_PLAN_SET INT64_C(3)
#define ZPF_COMMENT_PLAN_ARCHIVE INT64_C(4)
#define ZPF_COMMENT_PLAN_CHECKED INT64_C(1) /* DIALOG */
/* Link ("IDM_LINK"), as upstream's LinkDialog.cpp: input: panel and folder
   the panel's, argument the folder's path as the panel shows it (NULL for
   its own), other the other panel's folder when both show. Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: refused, as Rename's (Link says nothing); the
     plan ends.
   - DIALOG ZPF_LINK_PLAN_DIALOG: the Link dialog (link/zpfm_link.h's pieces)
     titled title ("Link"), for name, the one operated item's path, with text
     the other panel's folder on disk as zpf_link_proposal takes it ("" for
     none); path the folder. OK gives "Link from" as typed as text; Cancel
     ends the plan. An empty "Link from" does nothing, as upstream's: the
     plan gives the dialog again.
   - RUN ZPF_LINK_PLAN_RUN: the link made while the dialog stays open, from
     name, the "Link from" typed, against path (zpf_link_create_path's base
     and from), with the dialog's "Link to" and type. Its result is the
     link's; out of memory (ZPFM_ERR_NO_MEM) ends 7zpfm at the fatal exit
     (core/os/fatal_exit.hpp) inside zpf_command_plan_next, with no box and
     no dialog again: Link is its dialog's action, not an operation.
   - QUESTION ZPF_PLAN_ASK_OK: a link not made, said in a box over the
     dialog, as upstream's ShowError: titled title ("7-Zip",
     ZPF_FRONTEND_TEXT_APP_TITLE), text why (zpf_link_failure_text). The
     dialog stays open: the plan gives it again, its fields as they were.
   - LIST, after a link is made: the dialog closes, and the panel is listed
     again (DIVERGENCES.md). */
#define ZPF_LINK_PLAN_DIALOG INT64_C(1)
#define ZPF_LINK_PLAN_RUN INT64_C(2)
/* Split File and Combine Files ("IDM_SPLIT", "IDM_COMBINE"), as upstream's
   CApp::Split and CApp::Combine (PanelSplitFile.cpp) with SplitDialog's
   OnOK: input: panel and folder the panel's, argument the folder's path as
   the panel shows it (NULL for its own), other the other panel's folder when
   both show. The file is the one operated item, on disk. A box that ends the
   command is a QUESTION ZPF_PLAN_ASK_OK titled title ("7-Zip",
   ZPF_FRONTEND_TEXT_APP_TITLE), text the reason's words (zpf_file_parts_text,
   parts/zpfm_file_parts.h), shown as an error. Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: Combine's parts checked before its dialog
     (zpf_file_parts_check: no first part, one part, no data); the plan ends.
   - DIALOG ZPF_PARTS_PLAN_DIALOG: Split's dialog (ZPF_PARTS_PLAN_SPLIT in
     flags, offering zpf_volume_size_choice's sizes) or Combine's, titled
     title (ZPF_PARTS_TEXT_SPLIT_TITLE or _COMBINE_TITLE of the item as the
     panel names it), proposing path, the other panel's folder on disk, else
     the file's own, with its '/'; text Combine's information
     (ZPF_PARTS_TEXT_INFO), "" for Split; name the file. OK gives the folder
     as typed as text (NULL or "" for the folder proposed); Cancel ends the
     plan. A field holding a NUL the frontend refuses in a box over the
     dialog, which stays open (ZPFM_ERR_TEXT_NUL's words).
   - DIALOG ZPF_PARTS_PLAN_SIZES (Split): the dialog, still open, gives its
     volume sizes as typed as text with OK; nothing is shown. They are taken
     without the spaces, tabs and line ends around them, as upstream's.
   - QUESTION ZPF_PLAN_ASK_OK, ZPF_PARTS_PLAN_OVER in flags: an incorrect
     volume size, said in a box over the dialog, which stays open: the plan
     gives the dialog again, its fields as they were.
   The dialog closes before any other step. Then:
   - QUESTION ZPF_PLAN_ASK_OK: the file checked again (zpf_file_parts_check):
     Split's not found, or not larger than the first volume, Combine's parts,
     a file that cannot be examined; the plan ends.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL: Split into 100 volumes or more,
     titled "Confirm Splitting", text ZPF_PARTS_TEXT_CONFIRM's words. Yes is
     the default, and only Yes goes on.
   - QUESTION ZPF_PLAN_ASK_OK, after Yes: Split into 2^29 volumes or more,
     "too big number of parts"; the plan ends.
   - QUESTION ZPF_PLAN_ASK_OK: the folder typed, taken against the folder
     proposed (zpf_navigation_absolute) and made with its missing parents
     (zpf_transfer_target_make), that could not be made (ZPF_PARTS_TEXT_FOLDER);
     Combine's output already there (ZPF_PARTS_OUTPUT_EXISTS); the plan ends.
   - RUN ZPF_PARTS_PLAN_RUN: zpf_file_parts_run of name, the file, into path,
     the folder made, with text the volume sizes for Split
     (ZPF_PARTS_PLAN_SPLIT in flags), NULL for Combine, in a progress window
     (ZPF_OPERATION_SPLIT or _COMBINE) whose title names title for Split, the
     file's name without its folders (upstream's Set_TitleFileName), "" for
     Combine.
   - LIST, after any result of the run: the panel, its marks and focus kept
     (DIVERGENCES.md). */
#define ZPF_PARTS_PLAN_DIALOG INT64_C(1)
#define ZPF_PARTS_PLAN_SIZES INT64_C(2)
#define ZPF_PARTS_PLAN_RUN INT64_C(3)
#define ZPF_PARTS_PLAN_SPLIT INT64_C(1) /* DIALOG, RUN */
#define ZPF_PARTS_PLAN_OVER INT64_C(1)  /* QUESTION */
/* Copy and Cut of files ("IDM_EDIT_COPY", "IDM_EDIT_CUT"), 7zpfm's own
   (DIVERGENCES.md: 7zFM's Copy puts only the names on the clipboard, its Cut
   does nothing): the panel's operated items on disk or in an archive's view,
   for this process's Paste, which runs them from their source, and for other
   programs, which read the files. input: panel and folder the panel's,
   argument the folder's path as the panel shows it (NULL for its own). The
   frontend notes the clipboard as the plan is made, for its PUBLISH step. A
   step that says a failure is a QUESTION ZPF_PLAN_ASK_OK titled title ("File
   clipboard"), which text says. Its steps:
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_CLIPBOARD_PLAN_HIDDEN in flags:
     Cut in Tree view with operated items hidden in collapsed folders
     (zpf_tree_question's "IDM_EDIT_CUT"), titled "File clipboard", text its
     words. Yes takes every item, No the shown ones, Cancel none, as No with
     none shown. Then the items' topmost (zpf_names_topmost).
   - QUESTION ZPF_PLAN_ASK_OK: an archive's view changed since it was opened
     (zpf_operation_identity_check), ZPF_FRONTEND_TEXT_SOURCE_CHANGED's words;
     on disk an item the core's check refuses (zpf_transfer_sources_check of
     each item alone), its words (zpf_transfer_sources_text); the plan ends.
   - RUN ZPF_CLIPBOARD_PLAN_STAGE, in an archive's view: the frontend makes an
     export item of the scratch store (zpf_scratch_item, ZPF_SCRATCH_EXPORTS).
     Its result is ZPFM_OK with the item's folder as text, or a failure with
     its reason as text, which the plan says titled "7-Zip"
     (ZPF_FRONTEND_TEXT_APP_TITLE), "Can't create temp folder" and the reason
     on the next line, as upstream's drag says it; the plan ends.
   - RUN ZPF_CLIPBOARD_PLAN_EXPORT: the items copied out of the view at path
     into name, the export's folder (zpf_transfer_run, in a progress window
     that lists a failure). Any result but ZPFM_OK discards the export.
   - QUESTION ZPF_PLAN_ASK_OK: the view changed meanwhile, as above; the
     export is discarded. Out of memory checking it, or making the step
     after, discards the export too, then the plan fails with
     ZPFM_ERR_NO_MEM.
   - RUN ZPF_CLIPBOARD_PLAN_PUBLISH: the items put on the clipboard, path
     their folder, items their names (a Flat View item's path below it), name
     the export's folder ("" on disk), which holds each as the copy out wrote
     it (zpf_archive_name's ZPF_ARCHIVE_NAME_WRITTEN); text for Copy the names
     as text, one a line, each without its folders and as the panel shows it,
     "" for Cut; flags ZPF_CLIPBOARD_PLAN_CUT for Cut, ZPF_CLIPBOARD_PLAN_MOVE
     where other programs may move the files (a Cut on disk; an archive's
     items are a copy). The frontend writes the files in its platform's
     formats (zpf_file_list_encode on Linux, file URLs on macOS), keeps what
     its Paste runs from (the folder, the names, an archive view's identity,
     whether they were cut), and keeps the export until Delete Temporary
     Files removes it (DIVERGENCES.md). Its result is ZPFM_OK;
     ZPF_CLIPBOARD_PLAN_REPLACED, nothing written, when another program
     replaced the clipboard since the plan was made, which the plan says
     (zpf_clipboard_changed_text); or a failure with its reason as text, which
     the plan says. After either the export is discarded.
   - RUN ZPF_CLIPBOARD_PLAN_DISCARD: the export's folder, path, removed
     (zpf_scratch_discard); a failure gives its reason as text, which the
     plan says (ZPF_FRONTEND_TEXT_REMOVE_FOLDER), before any failure the
     plan ends with. */
#define ZPF_CLIPBOARD_PLAN_STAGE INT64_C(1)
#define ZPF_CLIPBOARD_PLAN_EXPORT INT64_C(2)
#define ZPF_CLIPBOARD_PLAN_PUBLISH INT64_C(3)
#define ZPF_CLIPBOARD_PLAN_DISCARD INT64_C(4)
#define ZPF_CLIPBOARD_PLAN_HIDDEN INT64_C(1)   /* QUESTION */
#define ZPF_CLIPBOARD_PLAN_CUT INT64_C(1)      /* RUN ZPF_CLIPBOARD_PLAN_PUBLISH */
#define ZPF_CLIPBOARD_PLAN_MOVE INT64_C(2)     /* RUN ZPF_CLIPBOARD_PLAN_PUBLISH */
#define ZPF_CLIPBOARD_PLAN_REPLACED INT64_C(1) /* ZPF_CLIPBOARD_PLAN_PUBLISH's result */
/* Paste of files ("IDM_EDIT_PASTE"), 7zpfm's own (DIVERGENCES.md): what the
   clipboard holds, as the frontend read it (GTK reads it asynchronously, then
   makes the plan), into the panel's folder. input: panel and folder the
   panel's, argument the folder's path as the panel shows it (NULL for its
   own); flags ZPF_PASTE_PLAN_OWN for this process's own Copy or Cut, items
   its names (its PUBLISH step's), else items the absolute paths another
   program put there, as decoded (zpf_file_list_decode on Linux), count at
   least 1; ZPF_PASTE_PLAN_MOVE for a move (a Cut, or files another program
   cut; on macOS Move Items Here too). A step that says a failure is a
   QUESTION ZPF_PLAN_ASK_OK titled title ("File clipboard"), which text says.
   Its steps:
   - QUESTION ZPF_PLAN_ASK_OK: another program's paths the core's check
     refuses (zpf_transfer_sources_check), its words; the plan ends.
   - RUN ZPF_PASTE_PLAN_SOURCE, for this process's own: whether it can still
     be pasted. Its result is ZPFM_OK, with as text the archive file a move
     out of it changes (its identity's ZPF_OPERATION_IDENTITY_PHYSICAL, or
     the file of a view with no identity), NULL for items on disk; or
     ZPFM_ERR_CHANGED for a Cut already pasted or an archive changed since
     its view was opened, said in ZPF_FRONTEND_TEXT_SOURCE_CHANGED's words;
     the plan ends.
   - QUESTION ZPF_PLAN_ASK_YES_NO, ZPF_PASTE_PLAN_MOVE_OUT in flags: a move out
     of an archive asks first (DIVERGENCES.md): title and text its words
     (zpf_transfer_move_out_text), path the items' names as the panel showed
     them, one a line; No is the default, and ends the plan, the Cut kept.
     After Yes, SOURCE again: the archive is checked again.
   - RUN ZPF_PASTE_PLAN_RUN: the items copied or moved (ZPF_PASTE_PLAN_MOVE in
     flags) into path, the folder, in one run (zpf_transfer_run): with
     ZPF_PASTE_PLAN_OWN from their source, a Cut used once, before it runs,
     so that no other Paste takes it; else each path under its own name.
   - LIST, after any result of the run: the panel.
   - RUN ZPF_PASTE_PLAN_CLEAR, after a complete move (ZPFM_OK, or a positive
     result but ZPFM_COMPLETED_SOURCES_RETAINED): the clipboard cleared if it
     still holds what was pasted, never a newer one. Its result is not
     read. */
#define ZPF_PASTE_PLAN_SOURCE INT64_C(1)
#define ZPF_PASTE_PLAN_RUN INT64_C(2)
#define ZPF_PASTE_PLAN_CLEAR INT64_C(3)
#define ZPF_PASTE_PLAN_OWN INT64_C(1)      /* input, RUN ZPF_PASTE_PLAN_RUN */
#define ZPF_PASTE_PLAN_MOVE INT64_C(2)     /* input, RUN ZPF_PASTE_PLAN_RUN */
#define ZPF_PASTE_PLAN_MOVE_OUT INT64_C(1) /* QUESTION */
/* A drop of files ("ZPF_DROP") once zpf_transfer_drop
   (transfer/zpfm_transfer_target.h) has decided it, as upstream's
   CDropTarget::Drop goes on (PanelDrag.cpp, CPanel::CompressDropFiles, the
   source's CopyTo): the drag's archive items exported for Add, the
   questions, the run from this process's own source, and whether the drop
   is taken. The frontend reads the drop's files first (GTK reads them
   asynchronously) and makes the plan in its drop handler; the drag's
   session, its lifetime and each platform's protocol stay the frontend's.
   input: panel and folder the panel the drop goes to (on the window outside
   the panels zpf_transfer_drop_panel's), argument the folder it goes into,
   as the frontend found it under the pointer and gave it
   zpf_transfer_same_volume: a folder row's (a volume's in Volumes), else
   the panel's folder as it shows it, "" for Volumes outside a row; result
   the drop's ZPF_DROP_* bits, zpf_transfer_drop's or after the drop menu
   zpf_transfer_drop_choice's (REFUSE: its Cancel), never MENU; flags
   ZPF_DROP_PLAN_OWN for this process's own drag (in any of its windows),
   other then the folder of the panel it came from, items its names
   (topmost, below that folder); else items another program's absolute paths
   as the frontend read and checked them (zpf_transfer_sources_check), count
   at least 1. A step that says a failure is a QUESTION ZPF_PLAN_ASK_OK
   titled title ("Drag files"), which text says. The drop is taken only at
   TAKE; a plan that ends without it refuses the drop. Its steps:
   - RUN ZPF_DROP_PLAN_TAKE: the drop is made and its source told so, a move
     the target made with ZPF_DROP_PLAN_MOVED in flags (the source deletes
     nothing), else a copy (where the source offers none, a move the target
     made). For REFUSE, the drop menu's Cancel, nothing more is done, as
     upstream's returns once its menu is cancelled. Its result is not read.
   - ADD, this process's own drag checked first (SOURCE, below), then an
     archive's items of it exported, as upstream's drag extracts them to a
     temporary folder for the archive it makes:
     - RUN ZPF_DROP_PLAN_STAGE: the frontend makes an export item of the
       scratch store (zpf_scratch_item, ZPF_SCRATCH_EXPORTS). Its result is
       ZPFM_OK with the item's folder as text, or a failure with its reason
       as text, said titled "7-Zip" (ZPF_FRONTEND_TEXT_APP_TITLE), "Can't
       create temp folder" and the reason on the next line; the plan ends.
     - RUN ZPF_DROP_PLAN_EXPORT: the items copied out of the view at path
       into name, the export's folder (zpf_transfer_run, in a progress window
       that lists a failure). One that failed goes on with what it made, as
       upstream's drop takes what its copy made; after a cancel, after out
       of memory (ZPFM_ERR_NO_MEM, which ends the drop: no TAKE, no ADD), or
       with none of the items made, the export is removed; out of memory
       examining what it made ends the drop too, the export removed, then
       the plan failing with ZPFM_ERR_NO_MEM, as a written name that cannot
       be made (zpf_archive_name) does with its failure:
     - RUN ZPF_DROP_PLAN_DISCARD: path, the export's folder, removed
       (zpf_scratch_discard); a failure gives its reason as text, which the
       plan says (ZPF_FRONTEND_TEXT_REMOVE_FOLDER); the plan ends.
     Then TAKE, a copy, and:
     - RUN ZPF_DROP_PLAN_ADD, once the frontend's drop handler has returned,
       as upstream's Add runs apart from the drop, so that the program the
       files came from is not held while the dialog is open: Add to Archive
       (Add's plan for a drop) for items, absolute paths (the export's
       items as the copy out wrote them, zpf_archive_name's
       ZPF_ARCHIVE_NAME_WRITTEN; the export is kept until Delete Temporary
       Files, DIVERGENCES.md), the archive proposed in zpf_transfer_drop_folder's
       folder for path: the folder the drop goes into on disk, "" for an
       archive's view or Volumes outside a row. ZPF_DROP_PLAN_OWN in flags
       for this process's own items on disk, whose items hidden in Tree view
       Add asks about before Delete files after compression. Its result is
       not read.
   - CONFIRM: QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, title and text "Confirm
     File Copy" (zpf_transfer_drop_text of the folder); only Yes goes on.
   - RUN ZPF_DROP_PLAN_SOURCE, for this process's own drag (before Add, and
     after "Confirm File Copy"): whether its items can still be taken. Its result is ZPFM_OK, or ZPFM_ERR_CHANGED for an
     archive changed since its view was opened, said in
     ZPF_FRONTEND_TEXT_SOURCE_CHANGED's words; the plan ends.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL, ZPF_DROP_PLAN_HIDDEN in flags: a
     move of this process's drag in Tree view with items hidden in collapsed
     folders (zpf_tree_question's "ZPF_DROP_MOVE" of other), title and text
     its words. Yes moves every item, No the shown ones (other's
     ZPF_SEL_OPERATED_SHOWN, topmost), Cancel none, as No with none shown.
     Then SOURCE again.
   - RUN ZPF_DROP_PLAN_RUN: the items copied, or moved with ZPF_DROP_PLAN_MOVE
     in flags, into path in one run (zpf_transfer_run): with
     ZPF_DROP_PLAN_OWN from their source, a move used once before it runs,
     and into a folder on disk the run's rows kept for the drag's Diagnostic
     messages (upstream's source copies, CopyTo with its Messages); else each
     path under its own name.
   - LIST, after any result of the run: the panel.
   - TAKE, after a complete run (ZPFM_OK, or a positive result but
     ZPFM_COMPLETED_SOURCES_RETAINED), MOVED for a move.
   An archive's items of this process's drag are a copy only (no right-button
   drag starts in an archive, and zpf_transfer_drop moves only what its
   source allows to move): their move is refused, INVALID_ARG. */
#define ZPF_DROP_PLAN_TAKE INT64_C(1)
#define ZPF_DROP_PLAN_STAGE INT64_C(2)
#define ZPF_DROP_PLAN_EXPORT INT64_C(3)
#define ZPF_DROP_PLAN_DISCARD INT64_C(4)
#define ZPF_DROP_PLAN_ADD INT64_C(5)
#define ZPF_DROP_PLAN_SOURCE INT64_C(6)
#define ZPF_DROP_PLAN_RUN INT64_C(7)
#define ZPF_DROP_PLAN_OWN INT64_C(1)    /* input, RUN ZPF_DROP_PLAN_RUN and ZPF_DROP_PLAN_ADD */
#define ZPF_DROP_PLAN_MOVE INT64_C(2)   /* RUN ZPF_DROP_PLAN_RUN */
#define ZPF_DROP_PLAN_MOVED INT64_C(1)  /* RUN ZPF_DROP_PLAN_TAKE */
#define ZPF_DROP_PLAN_HIDDEN INT64_C(1) /* QUESTION */
/* The end of this process's own drag ("ZPF_DRAG_END"), here or in another
   program, as upstream's drag ends (PanelDrag.cpp, KillSelection after
   DoDragDrop): once the drag's session is over. input: panel the panel the
   drag came from, folder NULL; flags what the frontend tells of it:
   ZPF_DRAG_END_DROPPED where a drop was made (on a panel, the drop menu's
   Cancel included, or another program took it), ZPF_DRAG_END_PENDING where
   another program may still ask for an archive's items (a deferred
   extraction or a file promise of a drop not made here: that copy's end
   decides), ZPF_DRAG_END_CLEAN where each copy of the drag's own went
   through (ZPFM_OK: its export, a drop here), ZPF_DRAG_END_LISTED where they
   listed rows (shown again in Diagnostic messages), ZPF_DRAG_END_SAME where
   the panel still shows the folder the drag came from. Its steps:
   - MARKS, after a drop that went through and listed nothing: the panel's
     marks cleared; nothing is listed again (Auto Refresh follows). */
#define ZPF_DRAG_END_DROPPED INT64_C(1)
#define ZPF_DRAG_END_PENDING INT64_C(2)
#define ZPF_DRAG_END_CLEAN INT64_C(4)
#define ZPF_DRAG_END_LISTED INT64_C(8)
#define ZPF_DRAG_END_SAME INT64_C(16)
/* The external file ("ZPF_EXTERNAL"), once the program it was handed to has
   ended: View, Edit and Open Outside of an archive's member, and Diff's
   (launch/zpfm_external.h), as upstream's OpenItemInArchive goes on after
   the program (PanelItemOpen.cpp). The frontend stages the copy on a worker,
   starts the program and tells its end; the plan is what follows. input:
   panel the panel the item was opened from; argument the folder it was
   opened from as the panel showed it; items the member's name (as the
   archive names it) and the copy's path (zpf_external_path), count 2;
   result how long the program ran in milliseconds, -1 when its end is not
   known (zpf_external_notice's elapsed_ms); flags ZPF_EXTERNAL_PLAN_UNOPENED
   when the desktop opener could not open the copy, which the frontend said.
   The run steps name the copy as path and the member as name. A failure the
   plan says is a QUESTION ZPF_PLAN_ASK_OK titled title ("External file"),
   text its words. Its steps:
   - DIALOG ZPF_EXTERNAL_PLAN_NOTICE (zpf_external_notice; none while the
     notice is hidden after a program that ran 2 seconds or more): the notice
     titled title, saying text (after a program that ended sooner, the
     launcher's sentence first), with Keep Recovery (ZPF_EXTERNAL_TEXT_KEEP),
     the default, which gives CANCEL, and name ("Finished Using File"), which
     gives OK; with ZPF_EXTERNAL_PLAN_SHOW_AGAIN in flags, also the
     explanation (ZPF_EXTERNAL_TEXT_EXPLAIN) and the check box "Show this next
     time" (ZPF_EXTERNAL_TEXT_SHOW_AGAIN), checked. Its text is any text when
     the check box was cleared, else NULL: the notice is then hidden from now
     on (zpf_external_notice_hide), whatever the button, and a failure to save
     that is said (ZPF_EXTERNAL_TEXT_SAVE_FAILED). Cancel ends the plan: the
     copy is kept.
   - RUN ZPF_EXTERNAL_PLAN_CHECK: the copy read back (zpf_external_check) on
     a worker, in a window. Its result is the copy's state
     (ZPF_EXTERNAL_UNCHANGED, _CHANGED or _GONE), or a failure, which the
     window lists, then text (the copy kept and named, ZPF_EXTERNAL_TEXT_KEPT),
     but nothing after a cancel; the plan ends, the copy kept.
   - RUN ZPF_EXTERNAL_PLAN_WRITABLE, for a changed copy: whether the view it
     came from can take it back (zpf_external_writable). Its result is
     ZPF_OPERATION_MUTATION_WRITABLE when it can, else the reason
     (ZPF_OPERATION_MUTATION_*), or a failure, said; the plan ends, the copy
     kept.
   - QUESTION ZPF_PLAN_ASK_OK titled "Update archive": a view that cannot take
     it back is said before anything is asked, as upstream's: text "Cannot
     update file" with the copy, "Read-only", the folder and the reason
     (zpf_operation_mutation_reason_text); the plan ends, the copy kept.
   - QUESTION ZPF_PLAN_ASK_YES_NO_CANCEL titled "Update archive": upstream's
     question for the member as the panel shows it; Yes is the default. No
     and Cancel remove the copy.
   - RUN ZPF_EXTERNAL_PLAN_WRITEBACK, after Yes: the copy written into the
     view as the member (zpf_external_writeback) on a worker, in a window. A
     failure, a cancel too, is listed there after text ("Cannot update file"
     with the copy, a row a line), then its reason; the plan ends, the copy
     kept.
   - LIST, after the write-back: the panel, its marks and focus kept, where it
     still shows the archive the copy came from (upstream lists it only
     there).
   - RUN ZPF_EXTERNAL_PLAN_REMOVE: the copy removed (zpf_external_remove),
     after a copy unchanged or gone, No, Cancel, the write-back, or an opener
     that could not open it, and where the frontend's store holds its item,
     the item forgotten (zpf_scratch_discard). Its result is ZPFM_OK, or the
     failure of either with text its message, said (the message, or the
     result's words).
   Diff's form (ZPF_EXTERNAL_PLAN_DIFF in flags, IDM_DIFF), once the Diff tool
   has ended: items the copies staged of the archive members it was handed
   (zpf_diff_pair's pair; a file on disk is handed over as it is, and is not
   among them), count 1 or 2; argument and UNOPENED unused. The run steps
   name a copy as path, name "". Its title is "External Diff files"
   (ZPF_EXTERNAL_TEXT_DIFF_TITLE). Nothing is written back. Its steps:
   - DIALOG ZPF_EXTERNAL_PLAN_NOTICE, as above: text naming the copies, one
     a line (ZPF_EXTERNAL_TEXT_DIFF_NOTICE), name "Finished Using Files".
   - RUN ZPF_EXTERNAL_PLAN_CHECK, for each copy in turn: one that could not
     be read is kept and named, as above, and the others go on; but out of
     memory (ZPFM_ERR_NO_MEM) ends the plan there, its window having said
     so: nothing more is read, asked or removed, and every copy is kept.
   - DIALOG ZPF_EXTERNAL_PLAN_MODIFIED, when a copy read back has changed:
     titled title ("Modified Diff files"), saying text, the copies read back,
     one a line (ZPF_EXTERNAL_TEXT_MODIFIED), with Keep Recovery, the
     default, which gives CANCEL and ends the plan, every copy kept, and name
     ("Discard Changes", ZPF_EXTERNAL_TEXT_DISCARD), which gives OK.
   - RUN ZPF_EXTERNAL_PLAN_REMOVE, for each copy read back in turn: a failure
     said, as above, and the others still removed. */
#define ZPF_EXTERNAL_PLAN_NOTICE INT64_C(1)
#define ZPF_EXTERNAL_PLAN_CHECK INT64_C(2)
#define ZPF_EXTERNAL_PLAN_WRITABLE INT64_C(3)
#define ZPF_EXTERNAL_PLAN_WRITEBACK INT64_C(4)
#define ZPF_EXTERNAL_PLAN_REMOVE INT64_C(5)
#define ZPF_EXTERNAL_PLAN_MODIFIED INT64_C(6)   /* DIALOG, Diff's */
#define ZPF_EXTERNAL_PLAN_UNOPENED INT64_C(1)  /* input */
#define ZPF_EXTERNAL_PLAN_DIFF INT64_C(2)      /* input */
#define ZPF_EXTERNAL_PLAN_SHOW_AGAIN INT64_C(1) /* DIALOG */
/* The levels a panel leaves (zpf_route_leave_plan), innermost first, as
   upstream's panel closes each archive it opened inside another
   (PanelItemOpen.cpp's OpenParentArchiveFolder): Up, a path, a panel closed
   and Exit alike. Each level is left (zpf_route_leave) once it is decided:
   the outer archive and an unchanged level at once, a changed nested level
   (zpf_operation_identity_modified) after its steps:
   - QUESTION ZPF_PLAN_ASK_YES_NO titled title ("Update archive"): upstream's
     question for the level, name its name as zpf_route_level gives it; Yes
     is the default, and there is no Cancel (DIVERGENCES.md). No leaves the
     level discarded.
   - RUN ZPF_LEAVE_PLAN_UPDATE, after Yes: the level whose index flags gives
     (zpf_route_level) written into the level above as its copy now is
     (zpf_operation_identity_current, zpf_operation_mutation_update_parent)
     in a window titled title, name its name. Its result is the update's,
     with text why where the window did not say it (the update could not
     start), else NULL. ZPFM_OK leaves the level updated.
   - RUN ZPF_LEAVE_PLAN_RECOVERY, after any other result: a recovery item of
     the scratch store made for the copy (zpf_scratch_item,
     ZPF_SCRATCH_RECOVERY). Its result is ZPFM_OK with the item's folder as
     text, or the failure that made none, with its reason as text (NULL for
     the result's words), which the plan says below; out of memory
     (ZPFM_ERR_NO_MEM: the item's path is small bookkeeping) ends 7zpfm at
     the fatal exit (core/os/fatal_exit.hpp) inside zpf_command_plan_next.
     Without an item the plan keeps the copy where it is
     (zpf_operation_identity_keep).
   - RUN ZPF_LEAVE_PLAN_KEEP, after an item was made: the copy of the level
     whose index flags gives (zpf_route_level) kept in the item path names
     (zpf_operation_identity_keep_in) on a worker, in a window titled title,
     name the level's name: onto another filesystem the whole archive is
     copied, with progress and cancel. Its result is ZPFM_OK with the copy's
     new path as text. After any other result, a cancel too, the plan keeps
     the copy where it is, and the item is removed; why the copy did not go
     into it, a cancel aside, is said below (the result's words, out of
     memory as such, " : " and the item's folder). The level is not left
     until the step ends.
   - RUN ZPF_LEAVE_PLAN_DISCARD: the recovery item path names removed
     (zpf_scratch_discard), the copy not kept in it. Its result is ZPFM_OK,
     or a failure with its reason as text (NULL for the result's words and
     path), which the plan says below: the item stays in the store.
   - QUESTION ZPF_PLAN_ASK_OK titled title: "Cannot update file" with the
     copy kept, then, a line each, why the update could not start, why no
     recovery item was made (ZPF_FRONTEND_TEXT_TEMP_FOLDER with the reason)
     or why the copy did not go into the one made (KEEP's), and a recovery
     item that could not be removed
     (ZPF_FRONTEND_TEXT_REMOVE_FOLDER with the reason); a copy that could
     not be kept is not named as kept: the level's name, and "The changes
     could not be kept" with why (ZPF_FRONTEND_TEXT_CHANGES_NOT_KEPT). The
     level is left discarded. */
#define ZPF_LEAVE_PLAN_UPDATE INT64_C(1)
#define ZPF_LEAVE_PLAN_RECOVERY INT64_C(2)
#define ZPF_LEAVE_PLAN_DISCARD INT64_C(3)
#define ZPF_LEAVE_PLAN_KEEP INT64_C(4)
/* The plan of the command symbol names (zpf_command_gate's symbols, or
   7zpfm's own) for input, worded in the lookup's words, and its first step
   in *step. Returns ZPFM_OK with *plan set, or a failure with *plan NULL:
   INVALID_ARG for a NULL symbol, input, plan or step, a panel other than 0
   or 1, a symbol that has no plan, or a folder its plan does not act on;
   NO_MEM. *step's strings belong to the plan until its next
   step or its free. */
int64_t zpf_command_plan(const char *symbol, const ZpfPlanInput *input, ZpfTextLookup lookup, void *user,
    ZpfCommandPlan **plan, ZpfPlanStep *step);
/* The step after the last one given, once that step ended with result, in
   *step. result is the button that closed a box (one it has) or a dialog
   (OK or CANCEL), a run's result, ZPFM_OK after a list or the marks cleared,
   or for any step the negative result of a failure that kept the frontend
   from doing it. text is what a dialog gave back, or a failure's detail
   (zpfm_last_message), borrowed for the call; NULL for none. Returns ZPFM_OK;
   INVALID_ARG, the plan unchanged, for a NULL plan or step, a box's or
   dialog's result that is not one of its buttons, or a plan that is over (it
   gave ZPF_PLAN_DONE, or failed); any other failure (NO_MEM) ends the plan:
   the command stops there, and the frontend says why. */
int64_t zpf_command_plan_next(ZpfCommandPlan *plan, int64_t result, const char *text, ZpfTextLookup lookup,
    void *user, ZpfPlanStep *step);
/* The plan for the levels route leaves (above): leaving, how many of its
   innermost levels (zpf_route_leaving's count; its depth as the panel
   closes), from the panel of index panel. route is borrowed until the plan is
   over or freed, and nothing else changes it meanwhile. Returns as
   zpf_command_plan: INVALID_ARG also for a NULL route, or leaving below 0 or
   past its depth. */
int64_t zpf_route_leave_plan(ZpfRoute *route, int64_t panel, int64_t leaving, ZpfTextLookup lookup, void *user,
    ZpfCommandPlan **plan, ZpfPlanStep *step);
/* Frees a plan at any step: the command ends there. NULL is ignored. */
void zpf_command_plan_free(ZpfCommandPlan *plan);
#ifdef __cplusplus
}
#endif
#endif
