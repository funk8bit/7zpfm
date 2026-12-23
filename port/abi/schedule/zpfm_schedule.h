#ifndef ZPFM_SCHEDULE_H
#define ZPFM_SCHEDULE_H
#include <stdint.h>
#include "../text/zpfm_text.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static seam. Thread-safe job handle; close only after all workers join.
   enter/leave bracket a dedicated coordinator thread, never the GUI thread.
   Linux OTHER/BATCH; macOS Mach precedence 0/-10. No process nice,
   I/O-priority or realtime policy changes.
   status: 0 unavailable/empty, 1 foreground, 2 background, -1 policy error.
   The job and its list of threads are small and have to be had: no memory
   for the job (open), for the thread that enters it or for a codec thread it
   starts ends the process at the fatal exit (core/os/fatal_exit.hpp), before
   that thread's work runs unlisted. open then refuses only a version this
   build lacks or no out, and enter only no job, a thread already entered or
   one whose policy is not the normal one (status 0). A progress window takes
   a refused open as that exit too: no operation runs unscheduled. */
enum { ZPF_SCHEDULE_ABI_VERSION=1, ZPF_S_CAP_BACKGROUND=1, ZPF_S_CAP_FOREGROUND=2 };
typedef struct zpf_schedule zpf_schedule;
typedef struct { int64_t abi_version, caps, state; } zpf_schedule_info;
int zpf_schedule_get(zpf_schedule *job, zpf_schedule_info *out);
int zpf_schedule_open(int64_t abi_version, zpf_schedule **out);
void zpf_schedule_close(zpf_schedule *job);
int zpf_schedule_enter(zpf_schedule *job);
void zpf_schedule_leave(void);
int zpf_schedule_set(zpf_schedule *job, int64_t background);
int zpf_schedule_status(zpf_schedule *job);
/* A progress window's Background button after a scheduling change failed
   (zpfm_schedule.h: state -1). Buffer convention as zpfm_text.h. */
int64_t zpf_schedule_failure_text(ZpfTextLookup, void *, char *, int64_t);
#ifdef __cplusplus
}
#endif
#endif
