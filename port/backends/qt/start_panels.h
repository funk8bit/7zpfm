// The panels at startup, as the core plans the start (ZPF_START,
// commands/zpfm_command_plan.h): which folder each panel opens and how, what
// a folder that does not open gives way to, and what is said in which order.
#pragma once
#include "commands/zpfm_command_plan.h"
#include <QString>
#include <QStringList>
#include <cstdint>

class QStatusBar;
class QWidget;
class ZpfFolderModel;
struct ZpfEngineLink;

// The absolute form of a path given on the command line, relative to the
// working directory (empty when it cannot be formed).
QString zpfStartPath(const QString &given);
// Saves each panel's folder (its route's ZPF_ROUTE_RESTORE: in an archive, the
// folder holding it), as upstream does when it closes.
void zpfSavePanelPaths(const ZpfEngineLink *link, const QStringList &paths);
// Upstream's message for a start path that did not open; empty after a cancel,
// when upstream exits without one. openErrors says why the file did not open
// as an archive, when the engine could tell (FM.cpp adds it the same way).
QString zpfStartFailureText(const QString &path, int64_t result, int passwordPrompts,
                            const QString &openErrors = {});
// Upstream's message box when a panel opens an archive with a level it could
// not open (PanelItemOpen.cpp), shown as plain text.
void zpfShowOpenErrors(QWidget *parent, const QString &text);
// A start plan's ZPF_START_OPEN step done in model: the panel hidden first
// when the step says so, then its path opened with the step's reach. Returns
// the open's result; after a failure *failure is what the plan is told
// (zpfStartFailureText), empty after a cancel.
int64_t zpfStartOpen(ZpfFolderModel &model, const ZpfPlanStep &step, QString *failure);
// The start until the window shows: both panels (models[0] the left one;
// NULL for a window without them, a desktop action's) opened as the plan
// says, current the panel that was active (ZpfmLayout), layout the layout's
// read, startPath the command line's (the system's bytes; NULL or empty for
// none), what is said before the window shows in status (may be NULL) and
// in boxes. Returns the plan at its ZPF_START_SHOW step, for
// zpfStartWarnings; NULL when 7zpfm ends instead, *said what it said (empty
// after a cancel, when upstream exits without a word). A plan that cannot be
// made for want of memory ends 7zpfm at the fatal exit.
ZpfCommandPlan *zpfStartPanels(const ZpfEngineLink *link, ZpfFolderModel *const models[2], int current,
                               bool twoPanels, int64_t layout, const char *startPath, QStatusBar *status,
                               QString *said);
// The rest of the start once its window shows: its boxes over parent, and
// what the status line says after them, which this returns (empty for
// nothing). Frees the plan; NULL does nothing.
QString zpfStartWarnings(ZpfCommandPlan *plan, QWidget *parent);
