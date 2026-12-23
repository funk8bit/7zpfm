#pragma once
#include "zpfm.h"
#include <QByteArray>
#include <QString>
class ZpfFolderModel;
struct ZpfEngineLink;
class QWidget;
enum class ZpfOpenMode {
  Open = ZPFM_OPEN_DEFAULT,
  Inside = ZPFM_OPEN_INSIDE,
  Outside = ZPFM_OPEN_OUTSIDE,
  View = ZPFM_OPEN_VIEW,
  Edit = ZPFM_OPEN_EDIT
};
// Whether a Diff program is configured (FM/Diff, zpf_command_read): 1, 0 for
// an empty command or no engine, or why the setting could not be read (no
// descriptor free; a store that cannot be read gives the default, none),
// which is neither: the menu keeps Diff as it last showed it, and Diff says
// the reason when it runs. Out of memory, a setting's read outside any
// operation, ends 7zpfm at the fatal exit (core/os/fatal_exit.hpp).
int64_t zpfDiffConfigured(const ZpfEngineLink *);
bool zpfDiffSelection(const ZpfEngineLink *, ZpfFolderModel *, ZpfFolderModel *, QWidget *);
bool zpfLaunchSelection(const ZpfEngineLink *, ZpfFolderModel *, ZpfOpenMode, QWidget *);
bool zpfLaunch(const ZpfEngineLink *, ZpfFolderModel *, int row, ZpfOpenMode, QWidget *);
// A test's token for what a command starts, on a display with none (offscreen).
// Unset, the display is asked.
extern QByteArray (*zpfStartupTokenSeam)();
// The XCB client's calls that X11's startup notification makes: libxcb's,
// found in the process (launch.cpp), or a test's in their place on a display
// with none (offscreen), which takes X11's path through them. Unset, X11's
// path is xcb's platform's alone.
struct ZpfXcbClient {
  struct Cookie {
    unsigned sequence;
  };
  struct Screens {
    const void *screen;
    int left, index;
  };
  void *(*connect)(const char *, int *);
  int (*hasError)(void *);
  void (*disconnect)(void *);
  const void *(*setup)(void *);
  Screens (*screens)(const void *);
  void (*nextScreen)(Screens *);
  uint32_t (*newId)(void *);
  Cookie (*createWindow)(void *, uint8_t, uint32_t, uint32_t, int16_t, int16_t, uint16_t, uint16_t, uint16_t,
                         uint16_t, uint32_t, uint32_t, const void *);
  Cookie (*destroyWindow)(void *, uint32_t);
  Cookie (*internAtom)(void *, uint8_t, uint16_t, const char *);
  void *(*internAtomReply)(void *, Cookie, void **);
  Cookie (*changeProperty)(void *, uint8_t, uint32_t, uint32_t, uint32_t, uint8_t, uint32_t, const void *);
  Cookie (*sendEvent)(void *, uint8_t, uint32_t, uint32_t, const char *);
  void *(*waitForEvent)(void *);
  int (*flush)(void *);
  bool ready;
};
extern const ZpfXcbClient *zpfXcbClientSeam;
// Open Outside of a file or folder on disk by its path, as a panel's: the
// open-safety policy first, then the desktop's opener; a failure is said.
bool zpfOpenOutsidePath(QWidget *parent, const QString &path);
