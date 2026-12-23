/* about_dialog.h — About ("IDM_ABOUT"), as Qt's about_dialog.cpp: the
 * content both frontends show (specs/about_spec.h), its links opened in the
 * browser through GtkUriLauncher, the logo and the licences compiled in
 * (7zpfm.gresource.xml).
 *
 * The windows, named as the tests and the scenario adapter find them:
 * - "aboutDialog", titled "About 7zpfm": the logo ("logo"), then the
 *   labels, plain text and selectable ("product", "productVersion",
 *   "version", "date", "copyright", "info", "licenceInfo"); Licences…
 *   ("licences"); the links ("github", "homepage"), a browser that does not
 *   open said in a box titled "Website"; OK ("ok", the default).
 * - "licenceDialog", titled "Licences — 7zpfm": a page a licence ("pages",
 *   a GtkNotebook), each a read-only, unwrapped, monospace text named as its
 *   file (zpf_about::files), and Close ("close"). */
#ifndef ZPF_GTK_ABOUT_DIALOG_H
#define ZPF_GTK_ABOUT_DIALOG_H

#include <gtk/gtk.h>

#include <string>

// About, modal over parent, until OK, Escape or the close button.
void zpfShowAbout(GtkWindow *parent);
// A licence's bytes as compiled in (zpf_about::files), empty when the
// executable has none.
std::string zpfLicenceBytes(const char *name);

#endif
