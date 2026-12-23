#ifndef ZPFM_SELECTION_TYPE_H
#define ZPFM_SELECTION_TYPE_H
#include "../zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
#define ZPF_SELECTION_TYPE_ABI_VERSION INT64_C(1)
int64_t zpf_selection_type_abi_version(void);
/* SelectByType from 26.03 PanelSelect.cpp. Uses the focused provider basename:
   directories match directories, dotless files match dotless files, otherwise
   upstream wildcard matching on '*' plus the last-dot suffix. Focus/anchor stay
   unchanged. alternative preserves OS selection; normal mirrors marked items.
   Property failures leave both sets unchanged. No focus is a successful no-op. */
int64_t zpf_selection_type_apply(ZpfmFolder *, int64_t select, int64_t alternative);
#ifdef __cplusplus
}
#endif
#endif
