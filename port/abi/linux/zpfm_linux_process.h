#ifndef ZPFM_LINUX_PROCESS_H
#define ZPFM_LINUX_PROCESS_H
#include "../zpfm.h"
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component of the Linux build only; the dynamic ABI
   is unchanged. */
/* Another program started and watched for every Linux frontend: no shell,
   the argument vector as given, the environment as it is with what the
   frontend adds for this program alone (7zpfm's own is not changed, so workers
   may run). Its standard input
   and output are /dev/null, its error output /dev/null or, with
   ZPF_PROCESS_KEEP_OUTPUT, a temporary file without a name in TMPDIR (or
   /tmp), of which the first 4 KiB are kept (not a pipe: a program it starts
   in turn inherits it, and would be ended once 7zpfm stopped reading). What
   such a program writes there later takes space until the last of them ends;
   when the file cannot be made the error output is /dev/null. No descriptor
   of 7zpfm's reaches it, it starts with every signal at its default and none
   blocked, in a session of its own, and it is not ended when 7zpfm ends.
   7zpfm collects its end: a frontend that inherits SIGCHLD ignored sets it
   back to its default at startup, or no end can be read. A handle is used
   from one thread at a time. */
#define ZPF_PROCESS_ABI_VERSION INT64_C(1)
#define ZPF_PROCESS_KEEP_OUTPUT INT64_C(1)
typedef struct ZpfProcess ZpfProcess;
int64_t zpf_process_abi_version(void);
/* Starts program (an absolute path) with argv[0..argc) (argv[0] its name),
   in folder (NULL: this process's). Returns ZPFM_OK, or an engine result with
   *error the system's errno (0 when the result says all) and nothing
   started. */
int64_t zpf_process_start(const char *program, const char *const *argv, int64_t argc, const char *folder,
    int64_t flags, ZpfProcess **out, int64_t *error);
/* The same, with environment's "NAME=value" strings, up to a NULL, over this
   process's environment for this program alone (NULL: nothing added). */
int64_t zpf_process_start_with(const char *program, const char *const *argv, int64_t argc, const char *folder,
    const char *const *environment, int64_t flags, ZpfProcess **out, int64_t *error);
/* A descriptor that becomes readable when the program ends, for the
   toolkit's event loop (a pidfd), owned by the handle; -1 when the system
   gives none: the frontend then calls zpf_process_wait(0) on a timer. */
int64_t zpf_process_fd(const ZpfProcess *process);
/* Waits up to timeout_ms for the program to end (0: does not wait; -1: until
   it ends). Returns 1 once it has ended, with *status its exit status
   (0-255) or minus the signal that ended it; 0 while it runs; an engine
   result on failure. The end is collected once and remembered. */
int64_t zpf_process_wait(ZpfProcess *process, int64_t timeout_ms, int64_t *status);
/* Ends a program that still runs (SIGKILL) and collects its end, waiting
   for it: not for a thread that must go on, since a program asleep where no
   signal reaches it ends only when the system lets it. */
int64_t zpf_process_kill(ZpfProcess *process);
/* Ends a program that still runs (SIGKILL) without waiting: its end comes to
   zpf_process_fd and zpf_process_wait as any other, for the frontend's watch
   to collect. */
int64_t zpf_process_end(ZpfProcess *process);
/* What it wrote to its error output, its first 4 KiB as they are, with a
   NUL: the length (text-result convention, zpfm_text.h). Empty without
   ZPF_PROCESS_KEEP_OUTPUT. An engine result when it cannot be read, which a
   failure's text says (zpf_process_unread_text) in place of what it wrote. */
int64_t zpf_process_output(const ZpfProcess *process, char *out, int64_t capacity);
/* That its error output could not be read, and why (result, the failure
   zpf_process_output gave), in the lookup's words: a line for a failure's
   text, where an empty one would say the program wrote nothing. */
int64_t zpf_process_unread_text(int64_t result, ZpfTextLookup lookup, void *user, char *out,
                                int64_t capacity);
/* Frees the handle. A program that still runs goes on, unwatched. */
void zpf_process_free(ZpfProcess *process);
/* How a program ended (a status from zpf_process_wait), in the lookup's
   words: "exit status 3", "ended by signal 11 (Segmentation fault)". */
int64_t zpf_process_status_text(int64_t status, ZpfTextLookup lookup, void *user, char *out, int64_t capacity);

/* Compose a mail with an attachment, as 7zFM's Compress and email hands one
   to the system's mail program: xdg-email --utf8 --attach FILE (FILE's bytes
   as they are, whatever the locale's character set), xdg-email found on
   search (a PATH value; NULL: this process's). Its error output is kept. The
   frontend waits for it (at most ZPF_MAIL_WAIT_MS) and keeps the attachment
   for the mail program; ZPFM_ERR_NOT_FOUND without xdg-email. */
#define ZPF_MAIL_WAIT_MS INT64_C(30000)
int64_t zpf_mail_start(const char *attachment, const char *search, ZpfProcess **out, int64_t *error);
/* The name an attachment is made under for the archive name typed: name
   with '_' for each comma, backslash and control character, which xdg-email's
   way to the mail program would change (Thunderbird's -compose list splits
   at a comma, and the shell's echo turns a backslash and what follows into
   another character), and for each escape character (a byte of a name that
   is not UTF-8), which xdg-email --utf8 cannot pass, so the mail program is
   given the file that was made. Text result (zpfm_text.h);
   ZPFM_ERR_INVALID_ARG for NULL. */
int64_t zpf_mail_attachment_name(const char *name, char *out, int64_t capacity);
/* What a mail compose that did not succeed says, in the lookup's words, its
   lines ending '\n'. result: ZPFM_ERR_NOT_FOUND (no xdg-email: what to
   install), another engine result from zpf_mail_start (error the errno), or
   ZPFM_OK for a program that ran: status as zpf_process_wait gave it, or
   ZPF_MAIL_TIMED_OUT; output what it said. attachment is the file kept. */
#define ZPF_MAIL_TIMED_OUT INT64_C(1000)
int64_t zpf_mail_failure_text(int64_t result, int64_t error, int64_t status, const char *output,
    const char *attachment, ZpfTextLookup lookup, void *user, char *out, int64_t capacity);
#ifdef __cplusplus
}
#endif
#endif
