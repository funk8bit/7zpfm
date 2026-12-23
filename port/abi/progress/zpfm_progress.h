#ifndef ZPFM_PROGRESS_H
#define ZPFM_PROGRESS_H
#include <stdint.h>
#include "../text/zpfm_text.h"
#include "../schedule/zpfm_schedule.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Statically linked presentation ABI. Serialize calls on the UI thread; workers
   dispatch updates there and consume state through their operation coordinator.
   Strings are copied on input, borrowed until next mutation/close on output.
   No I/O or thread termination. Cancel requests cooperative abort; finish is the
   worker's acknowledgement. -1 invalid (unchanged), -2 allocation failure.
   A fresh handle represents one operation. Counters use -1 for unknown. */
enum { ZPF_PROGRESS_ABI_VERSION=1, ZPF_P_CAP_PAUSE=1, ZPF_P_CAP_CANCEL=2 };
enum { ZPF_P_RUNNING, ZPF_P_PAUSED, ZPF_P_CONFIRMING, ZPF_P_CANCELLING, ZPF_P_FINISHED };
enum { ZPF_P_ELAPSED, ZPF_P_REMAINING, ZPF_P_FILES, ZPF_P_FILES_TOTAL, ZPF_P_ERRORS,
 ZPF_P_TOTAL, ZPF_P_SPEED, ZPF_P_PROCESSED, ZPF_P_PACKED, ZPF_P_RATIO, ZPF_P_FIELD_COUNT };
typedef struct zpf_progress zpf_progress;
typedef struct { int64_t total, completed, packed, files, files_total, elapsed_ms; } zpf_progress_update;
typedef struct { int64_t abi_version, caps, state, paused, cancelled, finished, percent, messages; } zpf_progress_info;
int zpf_progress_open(int64_t version, zpf_progress **out);
void zpf_progress_close(zpf_progress *model);
int zpf_progress_get(const zpf_progress *model, zpf_progress_info *out);
int zpf_progress_update_set(zpf_progress *model, const zpf_progress_update *update, const char *status, const char *path);
int zpf_progress_pause(zpf_progress *model);
int zpf_progress_cancel_begin(zpf_progress *model);
/* yes=0 restores pre-confirm pause state; yes=1 requests abort. Finish may arrive
   during confirmation: resolve still succeeds without reviving the operation,
   and a Yes still marks the operation cancelled (zpf_progress_closes). */
int zpf_progress_cancel_resolve(zpf_progress *model, int64_t yes);
int zpf_progress_finish(zpf_progress *model);
/* Each newline becomes a row, including an empty trailing row (upstream). */
int zpf_progress_message_add(zpf_progress *model, const char *message);
const char *zpf_progress_message(const zpf_progress *model, int64_t row);
const char *zpf_progress_value(const zpf_progress *model, int64_t field);
const char *zpf_progress_status(const zpf_progress *model);
/* The item in upstream's two lines (ProgressDialog2.cpp): a path ending in
   '/' (a folder) whole on the first, otherwise its folder with its '/' on the
   first and its name on the second. The window shortens each line in its
   middle to its width. */
const char *zpf_progress_path(const zpf_progress *model);
const char *zpf_progress_label(int64_t field);
/* The file name upstream's title ends with (Set_TitleFileName): an archive
   being extracted, tested or made, the file being split. Empty for none. */
int zpf_progress_title_name_set(zpf_progress *model, const char *name);
/* Upstream's ShowCompressionInfo: 0 hides the compressed size and ratio rows,
   as for Split, Combine and the hash of files on disk; 1 (the default) shows
   them, blank while unknown. */
int zpf_progress_compression_info_set(zpf_progress *model, int64_t shown);
/* Whether a field's label and value are shown: the Errors row once a message
   is listed, the compressed size and ratio as above, the total of files never
   on its own (its text follows the count of files); every other field always.
   -1 for an invalid model or field. */
int zpf_progress_field_shown(const zpf_progress *model, int64_t field);
/* What Ctrl+C copies from the message list, as upstream's CopyToClipboard:
   the rows given (count of them, in that order), or every row when count is
   0, each row's text followed by a line break, without its number. Buffer
   convention of zpfm_text.h (ZPFM_TEXT_RESULT); ZPFM_ERR_INVALID_ARG for a
   row out of range. */
int64_t zpf_progress_messages_text(const zpf_progress *model, const int64_t *rows, int64_t count,
                                   char *out, int64_t capacity);
/* Whether a failed result needs a message of its own. An operation that went on
   past failing items returns the first of them, already listed with its path:
   as upstream's window does, the list and its error count say it all then. A
   cancel (ZPFM_ERR_ABORTED) needs none: upstream says nothing for it.
   first_listed is the result of the first failure listed (0 if none, and 0
   once an operation that stopped at a failure closed with it:
   zpf_operation_event_text). */
int zpf_progress_result_needs_message(int64_t result, int64_t first_listed);
/* Whether a Test or hash shows its results once its window is done: after a
   run that finished, also one that left inputs out (ZPFM_COMPLETED_WITH_OMISSIONS),
   as upstream's hash of files shows them; not after a failure or a cancel. */
int zpf_progress_results_shown(int64_t result);
/* The number of the message row starts, as upstream numbers its list: a
   message's first row has its number (from 1), its other rows 0. -1 for a row
   out of range. */
int64_t zpf_progress_message_number(const zpf_progress *model, int64_t row);
/* Whether the window closes by itself: once finished and not asking, when
   nothing is listed, or after a cancel the user confirmed even when messages
   are listed, as upstream's window closes (ProgressDialog2.cpp). Otherwise it
   stays open with its messages until closed. */
int zpf_progress_closes(const zpf_progress *model);
/* The window's buttons, as upstream's (ProgressDialog2.cpp), for every
   frontend, from the model and the operation's scheduling (zpf_schedule_get;
   NULL for none): Background, Pause and Cancel, in that order
   (ZPF_P_BUTTON_*). text is the English source a frontend looks up, its
   mnemonic marked by '&': "&Background", or "&Foreground" while the
   operation runs in the background or its scheduling failed (state 2 or -1,
   zpfm_schedule.h); "&Pause", or "&Continue" while paused or asking whether
   to cancel; "Cancel", or "&Close" once finished. While the operation runs
   Background is the default (preferred), which Enter presses; once it has
   finished Close is, and Background and Pause are hidden. Background is
   enabled while the scheduling offers the change it makes
   (ZPF_S_CAP_BACKGROUND in the foreground, else ZPF_S_CAP_FOREGROUND), Pause
   while the operation runs or is paused, and Cancel then and as Close; none
   while the cancel question is open, and Cancel only as Close once the
   operation was cancelled. The model's caps are not read: upstream's window
   has none, and the model offers both. question is what a press of Cancel
   (Escape, the window's close button) asks while it is enabled, NULL for
   none: until the operation has finished, "Are you sure you want to
   cancel?", in a box titled as the window's operation with Yes, No and
   Cancel, Yes the default. The frontend asks it once zpf_progress_cancel_begin
   holds the operation, and gives zpf_progress_cancel_resolve 1 for Yes, else
   0. A press of Close closes the window. -1 for an invalid model or out. */
enum { ZPF_P_BUTTON_BACKGROUND, ZPF_P_BUTTON_PAUSE, ZPF_P_BUTTON_CANCEL, ZPF_P_BUTTON_COUNT };
typedef struct { const char *text, *question; int64_t enabled, shown, preferred; } zpf_progress_button;
int zpf_progress_buttons(const zpf_progress *model, const zpf_schedule_info *schedule, zpf_progress_button *out);
/* A list of names and values as upstream's ListViewDialog shows one (a
   hash's "Checksum information", Properties), and a Test's summary box, for
   every frontend. part says which text:
   - ZPF_ROWS_COPY: what Copy puts on the clipboard (ListViewDialog.cpp's
     CopyToClipboard): each of the count rows, in the order given, its name,
     ": ", its value and a line break; rows holds each row's name, then its
     value (2 * count strings). No row (count 0) is an empty text, which
     Copy still puts there;
   - ZPF_ROWS_NAME, ZPF_ROWS_VALUE: a hash's report (rows[0], count 1, as
     zpf_verify_text reports it) as its list shows it: the report split at
     its last tab into its name and its value, since a path may hold a tab
     and a value never does; a report without a tab is a name alone;
   - ZPF_ROWS_TEST_TITLE, ZPF_ROWS_TEST_ARCHIVE_TITLE: the title of a Test's
     summary box (rows NULL, count 0): "Testing" for items on disk, as 7zG's;
     "7-Zip" in an archive, as upstream's own Test (ZPF_FRONTEND_TEXT_APP_TITLE).
   Buffer convention of zpfm_text.h; ZPFM_ERR_INVALID_ARG for another part,
   count or a row missing. */
enum { ZPF_ROWS_COPY, ZPF_ROWS_NAME, ZPF_ROWS_VALUE, ZPF_ROWS_TEST_TITLE, ZPF_ROWS_TEST_ARCHIVE_TITLE };
int64_t zpf_rows_copy_text(int64_t part, const char *const *rows, int64_t count, ZpfTextLookup, void *, char *,
    int64_t);
/* The operation's clock, kept by the model and set by its own transitions
   (pause, cancel, finish): the one part of this interface a worker calls, from
   any thread, while the model is open. Close the model only once its worker is
   done. NULL for a NULL model. */
typedef struct zpf_progress_clock zpf_progress_clock;
zpf_progress_clock *zpf_progress_clock_of(zpf_progress *model);
/* The time the operation has run, in milliseconds, as upstream's window counts
   it (ProgressDialog2.cpp): from the model's opening, less the time it was
   paused or asking whether to cancel (upstream pauses for that question), up
   to its finish. A question the operation asks (a password, a file to
   replace, memory) counts. -1 for a NULL clock. */
int64_t zpf_progress_clock_elapsed(zpf_progress_clock *clock);
/* For the worker's progress callback, as upstream's CheckStop: waits while the
   operation is paused or the cancel question is open; ZPFM_ERR_ABORTED once it
   is cancelled, else ZPFM_OK. */
int64_t zpf_progress_clock_wait(zpf_progress_clock *clock);
/* Before the worker asks the user something (a password): waits while the
   cancel question is open, not while paused, since upstream asks at once;
   ZPFM_ERR_ABORTED once the operation is cancelled, when nothing is asked,
   else ZPFM_OK. */
int64_t zpf_progress_clock_ask(zpf_progress_clock *clock);
/* zpf_progress_clock_ask without waiting, for the UI thread just before it
   shows the question (a Cancel can open the cancel question in between): 1
   while the cancel question is open (wait again on the worker), else as
   zpf_progress_clock_ask. */
int64_t zpf_progress_clock_may_ask(zpf_progress_clock *clock);
/* What a progress window says. Each function words one thing in the lookup's
   words; buffer convention as zpfm_text.h. */
/* The message a progress window lists for an operation's event (the kind,
   path and result ZpfmUpdateCallbacks.event gives), one row per line
   (zpf_progress_message_add):
   - an item and its reason as upstream lists an input it cannot read
     (AddError_Code_Name): the path, then the reason on the next line. For a
     ZPFM_UPDATE_ERROR that names its item, an input left out
     (ZPFM_UPDATE_INPUT_SKIPPED) and archive creation's events (ZPF_ARCHIVE_*
     in zpfm_archive.h), each with a reason of its own;
   - an item that failed (ZPFM_UPDATE_ITEM_ERROR), on one row: its reason in
     the words of upstream's item list, " : " and the item; an item of an
     encrypted archive (ZPFM_UPDATE_ENCRYPTED_ERROR) the same with " : Wrong
     password?" after the reason, or "Wrong password" for the handler's
     claim, as upstream's SetExtractErrorMessage;
   - upstream's own message (ZPFM_UPDATE_MESSAGE), as it is;
   - data after the end of a block, in upstream's words, with the member.
   Empty (1 byte) for an event a window does not list: progress, an item or
   archive it is at, a commit, a ZPFM_UPDATE_ERROR that names nothing (the
   operation's result says it).
   first_listed (may be NULL) keeps the result of the first listed failure that
   fails the operation; inputs left out, links skipped, sources and volumes
   kept and data after the end do not. It is set only when the whole message
   is copied, so a size query sets nothing. The closing ZPFM_UPDATE_ERROR of
   an operation that stopped at a failure (naming nothing, zpfm.h) clears it:
   the result is then said once more as the window's last row, as upstream's
   window ends with a message box giving it. */
int64_t zpf_operation_event_text(int64_t *first_listed, int64_t kind, const char *path, int64_t result,
    ZpfTextLookup, void *, char *, int64_t);
/* The message a progress window lists once the operation returned result:
   its reason, unless a row says it and the operation went on past it
   (zpf_progress_result_needs_message; an operation that stopped at it closed
   with it, which cleared first_listed). Empty (1 byte) for success,
   omissions, a cancel and a listed failure the operation went on past. */
int64_t zpf_operation_result_text(int64_t first_listed, int64_t result, ZpfTextLookup, void *, char *, int64_t);
/* What an operation's event (kind, path, result as ZpfmUpdateCallbacks.event
   gives them) changes in its progress window, as upstream's window takes it
   (Set_Status, Set_FilePath, Set_Status2, Set_TitleFileName in
   ProgressDialog2.cpp): ZPF_EVENT_STATUS, the status becomes
   zpf_operation_event_status's text; ZPF_EVENT_ITEM, the item becomes the
   event's path (zpf_progress_update_set); ZPF_EVENT_TITLE, the title's file
   name becomes the path (zpf_progress_title_name_set). 0 for an event that
   changes none of them. */
enum { ZPF_EVENT_STATUS = 1, ZPF_EVENT_ITEM = 2, ZPF_EVENT_TITLE = 4 };
int64_t zpf_operation_event_changes(int64_t kind, int64_t result);
/* The status a progress window shows for an event that changes it, in
   upstream's words: an item's step (ZPFM_UPDATE_ITEM: "Extracting",
   "Testing", "Skipping", "Reading", "Adding", "Updating", "Analyzing",
   "Replicating", "Repacking", "Deleting", "Header creating", a hash's
   folder), and an archive update's
   ("Scanning...", "Compressing", "Deleting", "Removing", "Moving...").
   Empty (1 byte) otherwise. */
int64_t zpf_operation_event_status(int64_t kind, const char *path, int64_t result, ZpfTextLookup, void *,
    char *, int64_t);
/* Upstream's progress window title (ProgressDialog2.cpp SetTitleText):
   "Paused" while paused, the percentage once known, "Background" while the
   operation runs in the background (zpf_schedule), then the operation's
   title and the model's file name (zpf_progress_title_name_set), shortened
   to 36 UTF-16 units as upstream's (" ... " in its middle, a character
   outside the BMP never cut in two), separated by spaces. */
int64_t zpf_progress_title_text(const zpf_progress *, const char *operation, int64_t background,
    ZpfTextLookup, void *, char *, int64_t);
/* What upstream titles the main window while the operation's window is open
   (SetTitleText's AddToTitle): the same without the file name, then the
   program's name, here "7zpfm" ("45% Extracting 7zpfm"). */
int64_t zpf_progress_main_title_text(const zpf_progress *, const char *operation, int64_t background,
    ZpfTextLookup, void *, char *, int64_t);
/* An operation's title, the operation zpf_progress_title_text takes, in
   upstream's words (its windows' titles, PanelCopy.cpp's and the others'):
   "Deleting...", "Copying...", "Moving...", "Extracting", "Compressing",
   "Testing" (a Test, also of a checksum file), "Checksum calculating..."
   (a hash of files on disk, and the checksum file Generate writes; inside an
   archive, method's name, except for "*"), "Splitting...", "Combining...",
   "Renaming...", "External file" (a member's copy for a program,
   ZPF_EXTERNAL_TEXT_TITLE of zpfm_external.h) and "Comment" (upstream's
   IDS_COMMENT, an archive item's comment read or set). rows (may be NULL)
   receives which rows its window shows: ZPF_OPERATION_ROWS_COMPRESSION when
   the compressed size and ratio show, as zpf_progress_compression_info_set
   takes it (upstream's ShowCompressionInfo, off for Split, Combine, a hash
   of files on disk and Generate, which upstream runs in 7zG's HashCalcGUI).
   method is read for ZPF_OPERATION_HASH_ARCHIVE only. Buffer convention of
   zpfm_text.h; ZPFM_ERR_INVALID_ARG for an operation not listed, rows then
   unchanged. */
enum { ZPF_OPERATION_DELETE = 1, ZPF_OPERATION_COPY, ZPF_OPERATION_MOVE, ZPF_OPERATION_EXTRACT,
 ZPF_OPERATION_COMPRESS, ZPF_OPERATION_TEST, ZPF_OPERATION_HASH, ZPF_OPERATION_HASH_ARCHIVE,
 ZPF_OPERATION_GENERATE, ZPF_OPERATION_SPLIT, ZPF_OPERATION_COMBINE, ZPF_OPERATION_RENAME,
 ZPF_OPERATION_EXTERNAL, ZPF_OPERATION_COMMENT };
enum { ZPF_OPERATION_ROWS_COMPRESSION = 1 };
int64_t zpf_operation_title_text(int64_t operation, const char *method, int64_t *rows, ZpfTextLookup, void *,
    char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
