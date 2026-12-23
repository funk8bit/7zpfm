// The main window's wiring, as 7zpfm runs it. main() and the scenario adapter
// (the project's tests) both use it, so the adapter drives the same window.
#pragma once
#include "../../abi/zpfm.h"
#include <QByteArray>
#include <QString>
#include <cstdint>
#include <functional>
class QWidget;
class ZpfFolderModel;
class ZpfLocalisation;
class ZpfLayoutWindow;
class ZpfMenuBar;
class ZpfPanel;
struct ZpfEngineLink;
struct ZpfCatalogue;
// The engine composes some text itself (the messages of extraction, copies
// and archive updates, system errors, units): it uses this process's catalogue
// (zpf_language_install; NULL for English).
void zpfShareCatalogue(const ZpfEngineLink *link, const ZpfCatalogue *catalogue);
// The password question keeps its Show password in the store link gives
// (zpfPasswordSettings): from the start path and the desktop actions on.
void zpfUsePasswordSettings(const ZpfEngineLink *link);
// The Lang setting as it was read: ZPFM_OK with its bytes, ZPFM_ERR_NOT_FOUND
// when none is saved (or there is no settings store), or why it cannot be
// read (the core then takes the system's language, as upstream).
struct ZpfSavedLanguage {
  int64_t result = ZPFM_ERR_NOT_FOUND;
  QByteArray value;
};
ZpfSavedLanguage zpfSavedLanguage(const ZpfEngineLink *link);
// What 7zpfm says once its window is up after the start's own
// (zpfStartWarnings): that the language's catalogue is there but could not be
// loaded, in upstream's "Error in Lang file" (7zpfm says so at startup too:
// DIVERGENCES.md).
void zpfLanguageWarning(const ZpfLocalisation &localisation, QWidget *parent);
// Leaving a modified nested archive asks whether to update it, and opening an
// archive with a level that does not open says so, as upstream does.
void zpfInstallFolderHooks();
// Wires the window's two panels: the menu bar acts on the active panel, and
// Link, Copy and Move offer the other panel while both show. The window owns
// the menu bar and takes the panels (setPanels); the models outlive it.
ZpfMenuBar *zpfConnectPanels(ZpfLayoutWindow &window, const ZpfEngineLink *link, ZpfFolderModel &model,
                             ZpfPanel *panel, ZpfFolderModel &secondModel, ZpfPanel *second);
// As upstream's panels close their archives before the window goes, each
// panel leaves its archive levels as the window closes (the window's
// closing), a changed one asked about. A leave that cannot go on (out of
// memory) is said and keeps the window open, the levels held and shown:
// ending 7zpfm would delete a changed copy unasked. *left is set once every
// level is left, so that closeFolder(*left) after the loop asks nothing again.
void zpfLeaveLevelsAtClose(ZpfLayoutWindow &window, ZpfFolderModel *const models[2], bool *left);
// Each panel's list mode, upstream's FM/ListMode: read when the panels are
// made, saved when 7zpfm closes (zpf_list_modes_load).
// Returns what to say when the modes cannot be read (empty when they can).
QString zpfRestoreListModes(const ZpfEngineLink *link, ZpfPanel *const panels[2]);
void zpfSaveListModes(const ZpfEngineLink *link, ZpfPanel *const panels[2]);
// Each panel's Flat View setting for archives, upstream's FM/FlatViewArc0
// and FM/FlatViewArc1 (zpf_flat_view_load), read at start and saved at
// close; a setting that cannot be read is off, and said.
QString zpfRestoreFlatView(const ZpfEngineLink *link, ZpfFolderModel *const models[2]);
void zpfSaveFlatView(const ZpfEngineLink *link, ZpfFolderModel *const models[2]);
// What 7zpfm keeps once its window has closed, as upstream's CApp::Save: each
// panel's folder (in an archive the folder holding it), the list modes and
// Flat View's settings.
void zpfSaveAtExit(const ZpfEngineLink *link, ZpfFolderModel *const models[2], ZpfPanel *const panels[2]);
// The probe build's hook into main(): a file of the project's tests, compiled only into
// zpf_fm_qt_probes, sets it. The application leaves it empty, a seam that does
// nothing until a test sets it, as ZpfProgressDialog::opened.
struct ZpfMainHook {
  // Lines for the usage text.
  QString usage;
  // An option the command line does not know: the arguments it takes, 0 for
  // none of the probe build's, -1 when refused (with *refusal, said as it is,
  // when set). It may set the window's folder (*startPath) and *mode, as
  // zpf_cli_parse's frontend options do.
  std::function<int64_t(int64_t argc, const char *const *argv, int64_t i, int64_t *mode,
                        const char **startPath, const char **refusal)>
      option;
  // Once the command line is read: what refuses it, said as it is, or null.
  std::function<const char *()> parsed;
  // Once the engine is linked (linked false: refused, with reason and
  // detail): true when the probe build ran instead, with its exit status.
  std::function<bool(ZpfEngineLink *link, bool linked, const char *reason, const char *detail, int &argc,
                     char **argv, int *status)>
      linked;
  // The application was made: the window's, or, failing, the one made for
  // the message box of an exception nothing caught.
  std::function<void(bool failing)> started;
  // Before the window is made: true when the probe build ran instead, with
  // its exit status.
  std::function<bool(int *status)> opening;
  // True when an engine context is refused, as running out of memory would.
  std::function<bool()> refuseContext;
  // The window is shown (title as given): true when the probe build ran it,
  // and nothing is saved.
  std::function<bool(QWidget *window, const char *title)> shown;
};
ZpfMainHook &zpfMainHook();
