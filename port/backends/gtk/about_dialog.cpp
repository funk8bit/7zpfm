// About and its licences, as Qt's about_dialog.cpp.
#include "about_dialog.h"

#include "../../specs/about_spec.h"
#include "../../../vendor/7zip/C/7zVersion.h"
#include "localisation.h"
#include "menu_bar.h"
#include "message.h"

namespace {
// The resources' folder in the executable (7zpfm.gresource.xml).
#define ZPF_GTK_ABOUT "/org/7zpfm/about/"

// The build's processor, as Qt's QSysInfo::buildCpuArchitecture names it.
// ponytail: the Linux targets 7zpfm builds for and their neighbours; another
// is "unknown" until it is built for.
constexpr const char *architecture =
#if defined(__x86_64__)
    "x86_64";
#elif defined(__aarch64__)
    "arm64";
#elif defined(__i386__)
    "i386";
#elif defined(__arm__)
    "arm";
#elif defined(__riscv) && __riscv_xlen == 64
    "riscv64";
#else
    "unknown";
#endif

// A link's page in the browser, through the desktop (GtkUriLauncher); one
// that does not open is said over the dialog while it shows.
void openLink(GtkWindow *dialog, const char *uri) {
  GtkUriLauncher *launcher = gtk_uri_launcher_new(uri);
  g_object_set_data_full(G_OBJECT(launcher), "zpf-uri", g_strdup(uri), g_free);
  gtk_uri_launcher_launch(
      launcher, dialog, nullptr,
      [](GObject *source, GAsyncResult *result, gpointer data) {
        zpfBarrier([&] {
          auto *shown = GTK_WINDOW(data);
          GError *error = nullptr;
          if (!gtk_uri_launcher_launch_finish(GTK_URI_LAUNCHER(source), result, &error) &&
              !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_DISMISSED) &&
              !g_error_matches(error, GTK_DIALOG_ERROR, GTK_DIALOG_ERROR_CANCELLED))
            zpfBox(gtk_widget_get_visible(GTK_WIDGET(shown)) ? shown : nullptr, zpfTr("Website"),
                   zpfFrontendText(ZPF_FRONTEND_TEXT_BROWSER,
                                   static_cast<const char *>(g_object_get_data(source, "zpf-uri"))));
          if (error)
            g_error_free(error);
          g_object_unref(source);
          g_object_unref(shown);
        });
      },
      g_object_ref(dialog));
}

// The three licences, a page each, as Qt's licence dialog.
void showLicences(GtkWindow *parent) {
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "licenceDialog");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr("Licences — 7zpfm"));
  gtk_window_set_default_size(GTK_WINDOW(window), 760, 560);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  GtkWidget *pages = gtk_notebook_new();
  gtk_widget_set_name(pages, "pages");
  gtk_widget_set_vexpand(pages, TRUE);
  for (int i = 0; i < 3; ++i) {
    GtkWidget *text = gtk_text_view_new();
    gtk_widget_set_name(text, zpf_about::files[i]);
    gtk_text_view_set_editable(GTK_TEXT_VIEW(text), FALSE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(text), GTK_WRAP_NONE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(text), TRUE);
    const std::string bytes = zpfLicenceBytes(zpf_about::files[i]);
    // A text view takes UTF-8 alone: anything else shown as U+FFFD.
    char *shown = g_utf8_make_valid(
        bytes.empty() ? zpfFrontendText(ZPF_FRONTEND_TEXT_LICENCE).c_str() : bytes.c_str(), -1);
    gtk_text_buffer_set_text(gtk_text_view_get_buffer(GTK_TEXT_VIEW(text)), shown, -1);
    g_free(shown);
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), text);
    gtk_notebook_append_page(GTK_NOTEBOOK(pages), scroll, gtk_label_new(zpfTr(zpf_about::tabs[i]).c_str()));
  }
  gtk_box_append(GTK_BOX(content), pages);
  GtkWidget *close = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Close")).c_str());
  gtk_widget_set_name(close, "close");
  gtk_widget_set_halign(close, GTK_ALIGN_END);
  gtk_box_append(GTK_BOX(content), close);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), close);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(close, 0);
  modal.run(GTK_WINDOW(window), parent);
  gtk_window_destroy(GTK_WINDOW(window));
}
} // namespace

std::string zpfLicenceBytes(const char *name) {
  GBytes *bytes = g_resources_lookup_data((std::string(ZPF_GTK_ABOUT) + name).c_str(),
                                          G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr);
  if (!bytes)
    return {};
  gsize size = 0;
  const auto *data = static_cast<const char *>(g_bytes_get_data(bytes, &size));
  std::string out(data ? data : "", data ? size : 0);
  g_bytes_unref(bytes);
  return out;
}

void zpfShowAbout(GtkWindow *parent) {
  GtkWidget *window = gtk_window_new();
  gtk_widget_set_name(window, "aboutDialog");
  zpfSetWindowTitle(GTK_WINDOW(window), zpfTr(zpf_about::title));
  gtk_window_set_default_size(GTK_WINDOW(window), 480, 360);
  GtkWidget *content = zpfDialogBox(GTK_ORIENTATION_VERTICAL, 6);
  // Upstream's logo, as GTK reads an icon (its picture loaders, gdk-pixbuf's
  // for ICO). ponytail: a system whose gdk-pixbuf has no ICO loader shows
  // none (gdk-pixbuf can be built without it); the upgrade is decoding the
  // icon's one bitmap here.
  GtkWidget *logo = gtk_picture_new();
  gtk_widget_set_name(logo, "logo");
  gtk_widget_set_halign(logo, GTK_ALIGN_START);
  gtk_picture_set_can_shrink(GTK_PICTURE(logo), FALSE);
  if (GBytes *icon =
          g_resources_lookup_data(ZPF_GTK_ABOUT "7zipLogo.ico", G_RESOURCE_LOOKUP_FLAGS_NONE, nullptr)) {
    if (GdkTexture *texture = gdk_texture_new_from_bytes(icon, nullptr)) {
      gtk_picture_set_paintable(GTK_PICTURE(logo), GDK_PAINTABLE(texture));
      g_object_unref(texture);
    }
    g_bytes_unref(icon);
  }
  gtk_box_append(GTK_BOX(content), logo);
  const auto label = [&](const char *name, const std::string &text, bool wrap = false) {
    GtkWidget *made = gtk_label_new(text.c_str());
    gtk_widget_set_name(made, name);
    gtk_label_set_xalign(GTK_LABEL(made), 0);
    gtk_label_set_selectable(GTK_LABEL(made), TRUE);
    gtk_label_set_wrap(GTK_LABEL(made), wrap);
    gtk_box_append(GTK_BOX(content), made);
  };
  // The content both frontends show (specs/about_spec.h).
  label("product", zpfTr(zpf_about::product), true);
  label("productVersion", std::string("7zpfm ") + zpf_about::productVersion);
  label("version", std::string("7-Zip ") + MY_VERSION + " (" + architecture + ")");
  label("date", MY_DATE);
  label("copyright", zpf_about::copyright);
  label("info", zpfTr(zpf_about::info));
  label("licenceInfo", zpfTr(zpf_about::licenceInfo), true);
  GtkWidget *licences = gtk_button_new_with_mnemonic(ZpfGtkMenuBar::mnemonic(zpfTr("&Licences…")).c_str());
  gtk_widget_set_name(licences, "licences");
  gtk_widget_set_halign(licences, GTK_ALIGN_START);
  g_signal_connect(licences, "clicked", G_CALLBACK(+[](GtkButton *, gpointer dialog) {
                     zpfBarrier([&] { showLicences(GTK_WINDOW(dialog)); });
                   }),
                   window);
  gtk_box_append(GTK_BOX(content), licences);
  GtkWidget *buttons = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 6);
  gtk_widget_set_halign(buttons, GTK_ALIGN_END);
  gtk_widget_set_margin_top(buttons, 6);
  GtkWidget *github = gtk_button_new_with_label(zpfTr("7zpfm Github").c_str());
  gtk_widget_set_name(github, "github");
  GtkWidget *home = gtk_button_new_with_label("www.7-zip.org");
  gtk_widget_set_name(home, "homepage");
  for (const auto &[button, uri] :
       {std::make_pair(github, zpf_about::github), std::make_pair(home, zpf_about::homepage)}) {
    g_object_set_data(G_OBJECT(button), "zpf-uri", const_cast<char *>(uri));
    g_signal_connect(button, "clicked", G_CALLBACK(+[](GtkButton *pressed, gpointer dialog) {
                       zpfBarrier([&] {
                         openLink(GTK_WINDOW(dialog),
                                  static_cast<const char *>(g_object_get_data(G_OBJECT(pressed), "zpf-uri")));
                       });
                     }),
                     window);
  }
  GtkWidget *ok = gtk_button_new_with_label(zpfTr("OK").c_str());
  gtk_widget_set_name(ok, "ok");
  for (GtkWidget *button : {github, home, ok})
    gtk_box_append(GTK_BOX(buttons), button);
  gtk_box_append(GTK_BOX(content), buttons);
  gtk_window_set_child(GTK_WINDOW(window), content);
  gtk_window_set_default_widget(GTK_WINDOW(window), ok);
  zpfEscapeCloses(GTK_WINDOW(window));
  ZpfGtkModal modal(0);
  modal.answers(ok, 0);
  modal.run(GTK_WINDOW(window), parent);
  gtk_window_destroy(GTK_WINDOW(window));
}
