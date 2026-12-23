// 7zpfm on the Linux desktop, as Qt's desktop_integration.cpp.
#include "desktop_integration.h"

#include "../../abi/display/zpfm_taskbar.h"
#include "../../core/os/fatal_exit.hpp"
#include "localisation.h"
#include "os_names.h"

#include <memory>
#include <new>
#include <vector>

namespace {

constexpr int iconSizes[] = {16, 24, 32, 48, 64, 128, 256, 512, 1024};

// The application's icons, as the core writes them into the icon theme: the
// PNG bytes compiled in, as Qt's. Each reference is owned from its lookup on
// (g_resources_lookup_data gives the caller one), so whatever is thrown while
// they are gathered releases them all. Memory running out there (Options'
// Apply, the command line: outside any operation) then ends 7zpfm at the
// fatal exit (core/os/fatal_exit.hpp): the constructor's handler runs once
// its members, and with them the references, are gone.
struct Icons {
  struct Unref {
    void operator()(GBytes *data) const { g_bytes_unref(data); }
  };
  std::vector<std::unique_ptr<GBytes, Unref>> bytes;
  std::vector<ZpfDesktopIcon> list;
  std::string error;
  Icons() try {
    for (const int size : iconSizes) {
      GError *lookupError = nullptr;
      std::unique_ptr<GBytes, Unref> data(
          g_resources_lookup_data(zpfGtkIconPath(size).c_str(), G_RESOURCE_LOOKUP_FLAGS_NONE, &lookupError));
      if (!data) {
        error = lookupError ? lookupError->message : zpfEngineError(ZPFM_ERR_NOT_FOUND);
        g_clear_error(&lookupError);
        return;
      }
      gsize length = 0;
      const void *at = g_bytes_get_data(data.get(), &length);
      list.push_back({size, at, int64_t(length)});
      bytes.push_back(std::move(data));
    }
  } catch (const std::bad_alloc &) {
    zpf::out_of_memory_exit();
  }
  Icons(const Icons &) = delete;
  Icons &operator=(const Icons &) = delete;
};

// A call of the shared Linux layer: its message, empty when it went well; a
// failure without words (out of memory) in its result's words. returned,
// when given, gets the call's result.
template <typename Call> std::string layerText(Call call, int64_t *returned = nullptr) {
  std::string scratch;
  std::vector<char> message(65536, '\0');
  const int64_t result = call(&scratch, message.data(), int64_t(message.size()));
  if (returned)
    *returned = result;
  if (result >= ZPFM_OK)
    return {};
  return message[0] ? std::string(message.data()) : zpfEngineError(result);
}

} // namespace

std::string zpfGtkIconPath(int size) {
  const std::string side = std::to_string(size);
  return ZPF_GTK_ICONS "/" + side + "x" + side + "/apps/" ZPF_DESKTOP_ID ".png";
}

void zpfUseApplicationIcon() {
  if (GdkDisplay *display = gdk_display_get_default())
    gtk_icon_theme_add_resource_path(gtk_icon_theme_get_for_display(display), ZPF_GTK_ICONS);
  gtk_window_set_default_icon_name(ZPF_DESKTOP_ID);
}

// Small and fixed: the layer allocates the icons' paths, the entry (its fixed
// lines, the type list and this executable's path) and the temporary names,
// none sized by anything it reads, so out of memory there takes the fatal
// exit (core/os/fatal_exit.hpp).
std::string zpfDesktopRegister() {
  const Icons icons;
  if (!icons.error.empty())
    return icons.error;
  const std::string executable = zpfExecutableBytes();
  int64_t result = ZPFM_OK;
  std::string error = layerText(
      [&](std::string *scratch, char *message, int64_t cap) {
        return zpf_desktop_register(executable.c_str(), icons.list.data(), int64_t(icons.list.size()),
                                    zpfTextLookup, scratch, message, cap);
      },
      &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}

// Sized by data: the layer reads each data folder's mime/globs2 and the
// user's mimeapps.list whole, so out of memory there refuses the rows, said
// as out of memory, and 7zpfm goes on.
std::string zpfDesktopRows(ZpfDesktopRows **rows) {
  return layerText([&](std::string *scratch, char *message, int64_t cap) {
    return zpf_desktop_rows(rows, zpfTextLookup, scratch, message, cap);
  });
}

// Sized by data: the layer reads the globs and mimeapps.list whole, as
// zpfDesktopRows does, and rewrites mimeapps.list from what it read, so out of memory
// there ends the changes where they stand (done says which were made), said
// as out of memory, and 7zpfm goes on. ponytail: the result does not say
// which allocation failed, so a small one of the same call (a path, the
// entry registered first) is said the same way; telling them apart needs
// the layer to return the fatal exit's case on its own.
std::string zpfDesktopSetDefaults(const ZpfDesktopChange *changes, int64_t count, int64_t *done) {
  const Icons icons;
  if (!icons.error.empty())
    return icons.error;
  const std::string executable = zpfExecutableBytes();
  return layerText([&](std::string *scratch, char *message, int64_t cap) {
    return zpf_desktop_set_defaults(executable.c_str(), icons.list.data(), int64_t(icons.list.size()),
                                    changes, count, done, nullptr, zpfTextLookup, scratch, message, cap);
  });
}

std::string zpfDesktopMenuInstall(int64_t flags, bool cascaded, bool icons) {
  const Icons shown;
  if (!shown.error.empty())
    return shown.error;
  const std::string executable = zpfExecutableBytes();
  int64_t result = ZPFM_OK;
  std::string error = layerText(
      [&](std::string *scratch, char *message, int64_t cap) {
        return zpf_desktop_menu_install(executable.c_str(), shown.list.data(), int64_t(shown.list.size()),
                                        flags, cascaded ? 1 : 0, icons ? 1 : 0, zpfTextLookup, scratch,
                                        message, cap);
      },
      &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}

// Small and fixed: the layer allocates the three menus' paths in the data
// folder and their message, none sized by anything it reads, so out of memory
// there takes the fatal exit, as the install's does.
std::string zpfDesktopMenuRemove() {
  int64_t result = ZPFM_OK;
  std::string error =
      layerText([](std::string *scratch, char *message,
                   int64_t cap) { return zpf_desktop_menu_remove(zpfTextLookup, scratch, message, cap); },
                &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return error;
}

bool zpfDesktopMenuInstalled(std::string *error) {
  int64_t result = ZPFM_OK;
  *error =
      layerText([](std::string *scratch, char *message,
                   int64_t cap) { return zpf_desktop_menu_installed(zpfTextLookup, scratch, message, cap); },
                &result);
  if (result == ZPFM_ERR_NO_MEM)
    zpf::out_of_memory_exit();
  return result == 1;
}

bool zpfPublishProgress() {
  // What the core's leases show: the newest operation's progress, sent once
  // for each change. The launcher protocol has no paused or error state.
  static int64_t sent = -1;
  ZpfTaskbarState state{sizeof(ZpfTaskbarState), 0, 0, 0, 0, 0};
  if (zpf_taskbar_get(&state) != ZPFM_OK)
    return false;
  // The session bus, looked for once, as Qt's sessionBus: without one each
  // look could start dbus-launch.
  static GDBusConnection *const bus = g_bus_get_sync(G_BUS_TYPE_SESSION, nullptr, nullptr);
  if (!bus)
    return false;
  bool done = true;
  if (state.revision != sent) {
    GVariantBuilder *properties = g_variant_builder_new(G_VARIANT_TYPE("a{sv}"));
    g_variant_builder_add(properties, "{sv}", "progress",
                          g_variant_new_double(double(state.percent) / 100.0));
    g_variant_builder_add(properties, "{sv}", "progress-visible", g_variant_new_boolean(state.visible != 0));
    done = g_dbus_connection_emit_signal(
        bus, nullptr, ZPF_DESKTOP_LAUNCHER_PATH, ZPF_DESKTOP_LAUNCHER_INTERFACE, ZPF_DESKTOP_LAUNCHER_MEMBER,
        g_variant_new("(sa{sv})", ZPF_DESKTOP_LAUNCHER_URI, properties), nullptr);
    g_variant_builder_unref(properties);
    if (done)
      sent = state.revision;
  }
  return done;
}
