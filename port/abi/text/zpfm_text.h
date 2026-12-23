#ifndef ZPFM_TEXT_H
#define ZPFM_TEXT_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_TEXT_ABI_VERSION INT64_C(3)
int64_t zpf_text_abi_version(void);
/* Internal static presentation seam; the frozen exported ABI remains unchanged.
   Only application-owned source templates reach lookup, in context "7zpfm".
   argument is NULL or one verbatim UTF-8 value replacing %1 (never a source key).
   Calls are synchronous on the caller's thread, never retained. Do not throw or
   re-enter the same object from lookup. Return UTF-8 valid until the next lookup;
   the core copies immediately. NULL lookup/result uses the English template.
   The snapshot owns all resulting text, independent of callback/catalogue lifetime. */
typedef const char *(*ZpfTextLookup)(void *user, const char *source, const char *argument);
/* Text the core composes without a lookup of its own (upstream's messages
   for extraction, copies and archive updates, and the system's reasons inside
   them) uses the catalogue a frontend installs (zpf_language_install,
   zpfm_language.h). */
/* A system error (an errno value) in the lookup's words, as upstream gives the
   system's message: the common ones are worded for translation, any other is
   the system's own text. Buffer convention as for the functions below. */
int64_t zpf_system_error_text(int64_t error, ZpfTextLookup, void *, char *, int64_t);
int64_t zpf_properties_open_text(ZpfmFolder *, ZpfTextLookup, void *, ZpfmProperties **);
/* A property value as the Properties window shows it, as upstream's
   ListViewDialog does: longer than 1024 UTF-16 units, it is cut there (never
   inside a character) and " ..." follows; then each "\r\n", and each "\n"
   left, becomes one space. A lone "\r", which upstream keeps and its list
   draws on the same line (DT_SINGLELINE), becomes one space too, since a
   toolkit's label would break the line there and hide the rest. Names are
   shown as they are; Copy takes the value whole. Buffer convention as for the
   functions below. */
int64_t zpf_property_display_text(const char *value, char *out, int64_t capacity);
/* Buffer functions return required UTF-8 bytes including NUL, or a negative
   engine result; a buffer too small receives an empty text, nothing of the
   value. NULL/zero queries size. */
int64_t zpf_last_message_text(ZpfmCtx *, ZpfTextLookup, void *, char *, int64_t);
int64_t zpf_benchmark_poll_text(ZpfmBenchmark *, ZpfmBenchSnapshot *, ZpfTextLookup, void *);
/* The built-in Help's shared paragraphs for a topic: what both frontends say
   first, offline (upstream opens its local manual, 7-zip.chm, which 7zpfm
   cannot ship); each frontend adds only what is its platform's after them.
   The contents are the guide F1 shows. Buffer convention as above. */
#define ZPF_HELP_CONTENTS INT64_C(0)
#define ZPF_HELP_ADD INT64_C(1)
#define ZPF_HELP_EXTRACT INT64_C(2)
#define ZPF_HELP_OPTIONS INT64_C(3)
#define ZPF_HELP_BENCHMARK INT64_C(4)
/* The Add dialog's Options (upstream's add.htm#options). */
#define ZPF_HELP_ADD_OPTIONS INT64_C(5)
/* Delete Temporary Files (upstream's temp.htm). */
#define ZPF_HELP_TEMP INT64_C(6)
int64_t zpf_help_text(int64_t topic, ZpfTextLookup, void *, char *, int64_t);
/* Names at the operating system's edge. Every text this interface carries is
   UTF-8. A Linux file name is bytes: in its text each byte that does not
   start a UTF-8 character is upstream's escape character U+EF80 + (byte -
   0x80), and a name that holds one of U+EF80..U+EFFF itself has three, one
   per byte, as upstream's fs2us maps a name (macOS names are UTF-8: each is
   its text). zpf_os_native gives the bytes for a text, which a frontend hands
   the system itself (a path it opens, watches or checks); zpf_os_text the text
   for bytes the system gave it (the command line, the environment, the working
   folder, a name a watch reports). Each returns the size it needs, NUL
   included; when out cannot hold it, out holds an empty string. Nothing is
   allocated. ZPFM_ERR_INVALID_ARG for a NULL string. */
int64_t zpf_os_native(const char *text, char *out, int64_t capacity);
int64_t zpf_os_text(const char *native, char *out, int64_t capacity);
/* A path as the system holds it, for a frontend's own checks (the clipboard's
   stamps of what it copied): the item itself, a link not followed, at any
   path length, through the edge. 1 with stamp filled when it is there, 0 when
   it is not (ENOENT, or ENOTDIR for a folder above that is a file); otherwise
   a negative result: it cannot be examined, and *error holds the system's
   reason (errno). stamp's struct_size is set by the caller. */
typedef struct ZpfPathStamp {
  int64_t struct_size;
  int64_t device, inode, mode, size;
  int64_t modified_seconds, modified_nanos, changed_seconds, changed_nanos;
} ZpfPathStamp;
int64_t zpf_os_stamp(const char *path, ZpfPathStamp *stamp, int64_t *error);
/* What upstream's benchmark says for a failed run (BenchmarkDialog.cpp), shown
   in a message box and on the dialog: "ERROR: Decoding error" for
   ZPFM_ERR_DATA (a decoding mismatch: unstable hardware), otherwise "ERROR: "
   and the reason. Empty (1 byte) for success and for a stop
   (ZPFM_ERR_ABORTED), which says nothing. */
int64_t zpf_benchmark_error_text(int64_t result, ZpfTextLookup, void *, char *, int64_t);
/* What upstream's benchmark says when a run would need more memory than it
   allows (BenchmarkDialog.cpp, SetErrorMessage_MemUsage): "ERROR: The
   operation was blocked by 7-Zip." with the sizes in MB, shown in a message
   box and on the dialog; the results are cleared first. ram is the
   computer's RAM in bytes (0 when unknown: upstream's default size, 4 GiB on
   64-bit, is used). Empty (1 byte) when the run fits: 1 MiB above required
   stays within 15/16 of the RAM. */
int64_t zpf_benchmark_memory_text(int64_t required, int64_t ram, ZpfTextLookup, void *, char *, int64_t);
/* The Benchmark dialog's choices, as upstream's (BenchmarkDialog.cpp): the
   dictionary sizes 256 KB to 4 GB in half steps, the thread counts 1, 2,
   then every second up to twice the hardware's threads (at most 16384), and
   the passes 1, 2, 5, 10, then each ten times more up to 10000000. index's
   value; 0 past the end. */
#define ZPF_BENCH_LIST_DICTIONARY INT64_C(0)
#define ZPF_BENCH_LIST_THREADS INT64_C(1)
#define ZPF_BENCH_LIST_PASSES INT64_C(2)
int64_t zpf_benchmark_choice(const ZpfmBenchInfo *info, int64_t list, int64_t index);
/* A dictionary size as the list words it: "N GB" from 2 GB, "N MB" from
   2 MB, else "N KB". Buffer convention as above. */
int64_t zpf_benchmark_size_text(int64_t size, ZpfTextLookup, void *, char *, int64_t);
/* A Size cell (ZpfmBenchRow's size) as upstream's dialog shows it: "N MB",
   or "N GB" from 1 TB, truncated. Buffer convention as above. */
int64_t zpf_benchmark_data_size_text(int64_t size, ZpfTextLookup, void *, char *, int64_t);
/* A rating or rating per usage (instructions per second) as upstream's
   dialog shows it: whole MIPS, rounded, as "G.mmm GIPS". Notation, not
   translated. Buffer convention as above. */
int64_t zpf_benchmark_rating_text(int64_t rating, ZpfTextLookup, void *, char *, int64_t);
/* The threads label beside the thread list, as upstream's 7-Zip gives it on
   Linux and macOS (Bench.cpp's GetProcessThreadsInfo): "/ N", N the threads
   the process may use, then " / M : mask" (the system's threads and the
   process's CPUs in hex, the highest first) when it may use fewer. macOS has
   no affinity: "/ N" alone. Notation, not translated. Buffer convention as
   above. */
int64_t zpf_benchmark_threads_text(ZpfTextLookup, void *, char *, int64_t);
/* The elapsed time of a polled run as upstream's dialog shows it: "N s"
   while it runs, "N.mmm s" once it has ended (finished, stopped or failed),
   empty before a run. Buffer convention as above. */
int64_t zpf_benchmark_elapsed_text(const ZpfmBenchSnapshot *, ZpfTextLookup, void *, char *, int64_t);
/* What the dialog's status line says while a run stops, until it has ended,
   as upstream's: "Stop for restart ..." (a restart or another choice in a
   list), "Stop ..." and "Cancel ..." (the dialog closes when it has ended).
   Buffer convention as above. */
#define ZPF_BENCH_STATUS_RESTART INT64_C(0)
#define ZPF_BENCH_STATUS_STOP INT64_C(1)
#define ZPF_BENCH_STATUS_CANCEL INT64_C(2)
int64_t zpf_benchmark_status_text(int64_t status, ZpfTextLookup, void *, char *, int64_t);
/* Benchmark's run as upstream's dialog runs it (BenchmarkDialog.cpp), for
   every frontend: what the window does at each of its events. The window
   keeps a ZpfBenchControl, zeroed as it opens. At each event but STARTED it
   polls the run first (zpf_benchmark_poll_text), and gives the controller
   the event; result, what the poll returned (with STARTED, what
   zpfm_benchmark_start returned); run, the snapshot (read only after a poll
   that succeeded); the dialog's choices; and the RAM (ZpfmBenchInfo's
   ram_bytes). The events:
   - RESTART: the dialog opens, Restart, or another choice in a list. With no
     run going on the next starts at once; otherwise the run stops, the
     status line saying so, and the next starts once it has ended, a failed
     one said first. Nothing while the dialog closes.
   - STOP: Stop. The run stops, Stop is disabled, and a pending restart still
     follows. Nothing while the dialog closes.
   - CLOSE: Cancel, Escape or the window's close button. The run stops and the
     window closes once it has ended; a pending restart is dropped.
   - POLL: the window's timer, every 100 ms while it is open.
   - SHOWN: the box the controller asked for has closed.
   - STARTED: the window started the run the controller asked for.
   Each start clears the results first. A run that would need more memory
   than it allows (zpf_benchmark_memory_text) does not start: its words go
   on the status line and in a box, and the results stay cleared until a run
   starts. While a run stops the status line says so (zpf_benchmark_status_text),
   until it has ended; a run that has ended stops at once and says nothing. A
   failed run is said on the status line and once in a box. Closing changes
   no control, as upstream's. Each start serves a pending restart. A read
   that runs out of memory while a run goes on ends that run as out of
   memory (the poll fails it): it stops, Stop is disabled and a pending
   restart is dropped, the status line saying that the read failed until
   the run's end is said.
   After a call the window, in this order: stops the run when stop_run is 1
   (zpfm_benchmark_stop); enables Stop when stop is 1; shows
   zpf_benchmark_control_text's words on the status line; when clear is 1,
   shows "..." in each cell and the Total Rating, the log and the elapsed
   time empty, as before a run; when show is 1, shows run's results, elapsed
   time, passes and log; when box is 1, shows the status line's words in a
   box titled ZPF_FRONTEND_TEXT_APP_TITLE's and gives SHOWN once it has
   closed; when start_run is 1, starts a run with the dialog's choices
   (zpfm_benchmark_start) and gives STARTED with what it returned; when close
   is 1, closes. state is the run's state as last read (ZPFM_BENCH_*); the
   other fields are the controller's own. ZPFM_ERR_INVALID_ARG for a NULL
   control or options, another event, a negative ram, or a NULL run after a
   poll that succeeded. */
#define ZPF_BENCH_EVENT_POLL INT64_C(0)
#define ZPF_BENCH_EVENT_RESTART INT64_C(1)
#define ZPF_BENCH_EVENT_STOP INT64_C(2)
#define ZPF_BENCH_EVENT_CLOSE INT64_C(3)
#define ZPF_BENCH_EVENT_SHOWN INT64_C(4)
#define ZPF_BENCH_EVENT_STARTED INT64_C(5)
typedef struct ZpfBenchControl {
  int64_t stop_run, stop, clear, show, box, start_run, close, state;
  int64_t pending, closing, waiting, said, blocked, line, value, ram;
} ZpfBenchControl;
int64_t zpf_benchmark_control(ZpfBenchControl *control, int64_t event, int64_t result, const ZpfmBenchSnapshot *run,
                              const ZpfmBenchOptions *options, int64_t ram);
/* The status line's words after a zpf_benchmark_control call: empty; what it
   says while the run stops (zpf_benchmark_status_text); a failed run's
   (zpf_benchmark_error_text) or a refused run's (zpf_benchmark_memory_text)
   words; or "Cannot start benchmark: %1" or "Cannot read benchmark: %1"
   (ZPF_FRONTEND_TEXT_BENCHMARK_START, ZPF_FRONTEND_TEXT_BENCHMARK_READ) with
   the reason. Buffer convention as above. */
int64_t zpf_benchmark_control_text(const ZpfBenchControl *control, ZpfTextLookup, void *, char *, int64_t);
/* The memory a run needs, after the dialog's "Memory usage:" label: "N MB",
   with " / M MB" (the RAM) when the system gives its RAM (ram not 0), as
   upstream's Print_MemUsage. Buffer convention as above. */
int64_t zpf_benchmark_usage_text(int64_t required, int64_t ram, ZpfTextLookup, void *, char *, int64_t);
/* The warning both frontends show once at startup when the settings file is
   corrupted (lines that could not be read are left out, the rest is used, and
   the next save drops them) or cannot be used at all (it cannot be read or is
   of another version: defaults are used and nothing is saved over it), and
   when its folder (or the nearest one above that exists) takes no new file,
   so that settings cannot be saved. It names the file. Empty (1 byte) when
   the file is fine or absent and can be saved. */
int64_t zpf_settings_store_warning_text(ZpfTextLookup, void *, char *, int64_t);
/* Why --reset-settings scope (zpfm_settings_reset) failed with result:
   "Cannot reset the settings: %1" with the reason, and for a store that
   cannot be read, or another version's, that resetting all of it replaces
   it. Empty for ZPFM_OK. */
int64_t zpf_settings_reset_text(int64_t result, int64_t scope, ZpfTextLookup, void *, char *, int64_t);
/* A result's reason: zpfm_strerror's text, translated. Buffer convention as
   above. */
int64_t zpf_result_text(int64_t result, ZpfTextLookup, void *, char *, int64_t);
/* Why a Copy of archive items put nothing on the clipboard: another program
   replaced the clipboard while the items were extracted, and its contents
   stay. Buffer convention as above. */
int64_t zpf_clipboard_changed_text(ZpfTextLookup, void *, char *, int64_t);
/* Why a command is unavailable: words for zpfm_command_state's reason
   (zpfm.h). Empty (1 byte) for 0, an available command. */
int64_t zpf_command_reason_text(int64_t reason, ZpfTextLookup, void *, char *, int64_t);
/* A sentence both frontends show, by id, in the lookup's words: first and
   second (NULL for none) fill %1 and %2 in one pass, so that neither is read
   as a placeholder. A sentence that names the Refresh key names the
   platform's (Ctrl+R; Command-R on macOS), in the lookup's words too. Where
   each is shown is the frontend's. Buffer convention as above;
   ZPFM_ERR_INVALID_ARG for an id not listed. A reason that follows the
   words (": ", " : " or a line, as the id says) follows them only when first
   is given. The panels': */
#define ZPF_FRONTEND_TEXT_MOVE_FOCUS INT64_C(1)          /* "Cannot move focus: %1"; first: the reason */
#define ZPF_FRONTEND_TEXT_OPEN INT64_C(2)                /* "Cannot open %1: %2"; the path, the reason */
#define ZPF_FRONTEND_TEXT_SORT INT64_C(3)                /* "Cannot sort: %1" */
#define ZPF_FRONTEND_TEXT_UPDATE_DISPLAY INT64_C(4)      /* "Cannot update display: %1" */
#define ZPF_FRONTEND_TEXT_SAVE_DISPLAY INT64_C(5)        /* "Cannot save display settings" */
#define ZPF_FRONTEND_TEXT_COLUMNS_FAILED INT64_C(6)      /* the column settings were not saved; the reason */
#define ZPF_FRONTEND_TEXT_READ_LAYOUT INT64_C(7)         /* the window layout unread, ": " and the reason */
#define ZPF_FRONTEND_TEXT_OPEN_SAVED INT64_C(8)          /* "Could not open saved folder: %1" */
#define ZPF_FRONTEND_TEXT_READ_FOLDER_HISTORY INT64_C(9) /* "Could not read folder history: %1" */
#define ZPF_FRONTEND_TEXT_SAVE_FOLDER_HISTORY INT64_C(10) /* "Could not save folder history: %1" */
#define ZPF_FRONTEND_TEXT_SAVE_BOOKMARK INT64_C(12)      /* "Could not save bookmark %1: %2"; its number, the reason */
#define ZPF_FRONTEND_TEXT_FAVOURITES INT64_C(13)         /* "Favourites unavailable: %1" */
#define ZPF_FRONTEND_TEXT_REFRESH_FAILED INT64_C(14)     /* "Refresh failed", a box's title */
#define ZPF_FRONTEND_TEXT_REFRESH_STALE INT64_C(15)      /* the rows kept stale, the Refresh key; the reason */
#define ZPF_FRONTEND_TEXT_TOTALS INT64_C(16)             /* "Calculating folder totals…" */
#define ZPF_FRONTEND_TEXT_TOTALS_FAILED INT64_C(17)      /* "Cannot calculate folder totals: %1" */
#define ZPF_FRONTEND_TEXT_WATCH INT64_C(18)              /* Auto Refresh cannot watch, the Refresh key; the path, the reason */
/* The operations': */
#define ZPF_FRONTEND_TEXT_PASSWORD_NUL INT64_C(19)       /* "The password contains a NUL character." */
#define ZPF_FRONTEND_TEXT_TRASH_FAILED INT64_C(20)       /* "Cannot move %1 to Trash."; the item */
#define ZPF_FRONTEND_TEXT_TRY_AGAIN INT64_C(21)          /* "Try Again", the Trash question's button */
#define ZPF_FRONTEND_TEXT_FOR_ALL_ITEMS INT64_C(22)      /* "Do this for all current items", its check box */
#define ZPF_FRONTEND_TEXT_REMOVE_FOLDER INT64_C(23)      /* "Cannot remove folder", " : " and the reason */
#define ZPF_FRONTEND_TEXT_TEMP_FOLDER INT64_C(24)        /* "Cannot create temporary directory.", a line, the reason */
#define ZPF_FRONTEND_TEXT_ATTACHMENT_FOLDER INT64_C(25)  /* "Cannot create attachment directory.", a line, the reason */
#define ZPF_FRONTEND_TEXT_CHANGES_NOT_KEPT INT64_C(26)   /* "The changes could not be kept: %1" */
#define ZPF_FRONTEND_TEXT_BROWSER INT64_C(27)            /* "Could not open %1 in a browser."; the address */
#define ZPF_FRONTEND_TEXT_LICENCE INT64_C(28)            /* "ERROR: embedded licence is unavailable." */
#define ZPF_FRONTEND_TEXT_BENCHMARK_START INT64_C(29)    /* "Cannot start benchmark: %1" */
#define ZPF_FRONTEND_TEXT_BENCHMARK_READ INT64_C(30)     /* "Cannot read benchmark: %1" */
#define ZPF_FRONTEND_TEXT_FILE_TYPE INT64_C(31)          /* "On this system .%1 files are %2."; the extension, the type */
#define ZPF_FRONTEND_TEXT_LANGUAGE_RESTART INT64_C(32)   /* "Language changes take effect after restarting 7zpfm." */
#define ZPF_FRONTEND_TEXT_APP_TITLE INT64_C(33)          /* "7-Zip", the title of upstream's message boxes */
/* 34 to 37, 39 and 40 were the notes of Add's and Extract's dialogs.
   Add's Compress shared files, checked and disabled on Linux: */
#define ZPF_FRONTEND_TEXT_SHARED_FILES INT64_C(38)
/* The panels' again: */
#define ZPF_FRONTEND_TEXT_REFRESH_SETTING INT64_C(41)    /* Auto Refresh's setting unread, the Refresh key; the reason */
/* "Volumes", the address of a panel that lists the volumes and the path
   box's entry for them (zpf_route_address_list, zpfm_navigation.h) */
#define ZPF_FRONTEND_TEXT_VOLUMES INT64_C(42)
/* The operations' again: an archive view kept without the identity an
   operation inside it needs */
#define ZPF_FRONTEND_TEXT_NO_IDENTITY INT64_C(43)
/* A Cut already pasted, or an archive changed since the view its items were
   cut, copied or dragged from was opened (commands/zpfm_command_plan.h) */
#define ZPF_FRONTEND_TEXT_SOURCE_CHANGED INT64_C(44)
int64_t zpf_frontend_text(int64_t id, const char *first, const char *second, ZpfTextLookup, void *, char *,
                          int64_t);
#ifdef __cplusplus
}
#endif
#endif
