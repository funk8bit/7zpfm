/* Window layout settings, internal flat-C seam. Coordinates are toolkit logical
 * pixels; right/bottom are exclusive. Missing/malformed blobs leave defaults.
 * current is the panel that was active (upstream's LastFocusedPanel): it takes
 * the start path, and in one-panel mode (panels 1) it is the panel shown. */
#ifndef ZPFM_LAYOUT_H
#define ZPFM_LAYOUT_H
#include "zpfm.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct ZpfmLayout {
  int64_t position_defined, panels_defined;
  int64_t left, top, right, bottom, maximized;
  int64_t panels, current, splitter;
} ZpfmLayout;
ZPFM_API int64_t zpfm_layout_load(ZpfmLayout *);
ZPFM_API int64_t zpfm_layout_save(const ZpfmLayout *);
#ifdef __cplusplus
}
#endif
#endif
