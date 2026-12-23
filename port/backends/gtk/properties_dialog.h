/* properties_dialog.h — Properties ("IDM_PROPERTIES"), as Qt's
 * properties_dialog.cpp: upstream's ListViewDialog over the core's rows
 * (zpf_properties_open_text), each value as that list shows it
 * (zpf_property_display_text).
 *
 * The windows, named as the tests and the scenario adapter find them:
 * - "propertiesDialog", titled "Properties": its list ("propertiesList",
 *   each value as shown its "zpf-values", a GtkStringList), a name and a
 *   value a row under two blank headers, rows selected whole, none at first;
 *   Ctrl+C or Ctrl+Insert copies the selected rows in the core's words
 *   (zpf_rows_copy_text), a failure said in a box; Ctrl+A selects every
 *   row; Enter or a double click, and with the Single-click option one click
 *   (Ctrl and Shift held only select), shows the one selected row's value
 *   whole; OK and Cancel ("ok", "cancel").
 * - the value whole ("propertyValueDialog", upstream's EditDialog), titled
 *   with the row's name: the value read-only and unwrapped
 *   ("propertyValue") and Close ("close"). */
#ifndef ZPF_GTK_PROPERTIES_DIALOG_H
#define ZPF_GTK_PROPERTIES_DIALOG_H

#include <gtk/gtk.h>

#include "engine_link.h"

#include <string>
#include <utility>
#include <vector>

class ZpfGtkPanel;

// Each row's name and its value whole.
using ZpfPropertyRows = std::vector<std::pair<std::string, std::string>>;

// The window over rows, modal over parent, until OK, Cancel or Escape;
// singleClick: the Single-click option (FM/SingleClick), as the panels have
// it. shown: each row's value as the list shows it, when the caller made
// them (to say a failure before the window); made here otherwise, the core
// out of memory for one throwing std::bad_alloc.
void zpfShowProperties(GtkWindow *parent, const ZpfPropertyRows &rows, bool singleClick,
                       const std::vector<std::string> *shown = nullptr);

// Properties of panel's folder and its operated items, as Qt's
// IDM_PROPERTIES: the rows read and each value made as the list shows it,
// or why not ("Cannot read properties: %1") in a box titled "Properties",
// no window opened.
void zpfProperties(const ZpfEngineLink *link, ZpfGtkPanel *panel, GtkWindow *parent);

#endif
