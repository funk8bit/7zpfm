#ifndef ZPFM_TASKBAR_H
#define ZPFM_TASKBAR_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
/* Internal static flat-C component; the dynamic ABI is unchanged. */
/* The application's progress on the taskbar (Linux) or the Dock (macOS), as
   upstream's progress window sets it on its main window (ProgressDialog2.cpp,
   ITaskbarList3): the bar, paused, or after errors were shown. Upstream's
   window is modal, so it shows one operation; 7zpfm can run several, so each
   operation window holds a lease and the newest shows: the lease set last
   for the first time. Setting an older lease again changes nothing that
   shows. Releasing the newest brings back the one before; with none, nothing
   shows. One state for the process, safe from any thread. A lease and its
   entry are small and have to be had: a progress window ends 7zpfm at the
   fatal exit (core/os/fatal_exit.hpp) when a lease cannot be had or a set
   returns NO_MEM, where it would run on with nothing shown. */
#define ZPF_TASKBAR_ABI_VERSION INT64_C(1)
typedef struct ZpfTaskbarState {
  int64_t struct_size;
  int64_t visible;  /* nonzero: a lease shows a bar */
  int64_t percent;  /* 0-100 */
  int64_t paused;   /* nonzero: upstream's TBPF_PAUSED */
  int64_t errors;   /* nonzero: upstream's TBPF_ERROR, errors were shown */
  int64_t revision; /* changes whenever what shows changes */
} ZpfTaskbarState;
int64_t zpf_taskbar_abi_version(void);
/* A new lease (> 0), taking no place until it is first set; NO_MEM. */
int64_t zpf_taskbar_lease(void);
/* What lease shows: percent below 0 shows no bar (nothing is known yet). */
int64_t zpf_taskbar_set(int64_t lease, int64_t percent, int64_t paused, int64_t errors);
/* Ends lease; the lease before it shows again. Unknown leases are ignored. */
int64_t zpf_taskbar_release(int64_t lease);
/* What shows now. state->struct_size must be set. */
int64_t zpf_taskbar_get(ZpfTaskbarState *state);
#ifdef __cplusplus
}
#endif
#endif
