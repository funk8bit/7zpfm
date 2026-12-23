# CMakeLists.txt — the GTK frontend (plain GTK 4 through its C API), a separate
# project, as Qt's port/backends/qt/CMakeLists.txt.
#
# The root project adds it with ZPF_LINUX_FRONTEND=gtk into gtk/, its engine
# objects linked into the one executable (zpf_link_obj) and called directly
# (ZPF_DIRECT_ENGINE_CALLS); standalone, it adds the engine itself. GTK 4.14
# and GLib 2.80 are the floor (Ubuntu 24.04): pkg-config refuses an older GTK,
# and the version pins make every declaration newer than the floor, or
# deprecated by it, a deprecation, which -Werror=deprecated-declarations
# makes an error. Nothing may define GDK_DISABLE_DEPRECATION_WARNINGS.

cmake_minimum_required(VERSION 3.16)
project(zpf_fm_gtk C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../build/hardening.cmake")
zpf_harden_directory()
# The shared Linux layer's frontend side, for every target.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../linux")

# zpf_link_obj links Threads::Threads, an imported target CMake shows only in
# the folder that found it (Qt's folder gets it through Qt's own package).
find_package(Threads REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.14)
pkg_get_variable(ZPF_GLIB_COMPILE_RESOURCES gio-2.0 glib_compile_resources)
if(NOT ZPF_GLIB_COMPILE_RESOURCES)
  message(FATAL_ERROR "gio-2.0 names no glib_compile_resources; install GLib's development tools")
endif()
message(STATUS "7zpfm GTK: GTK ${GTK4_VERSION}")
get_filename_component(ZPF_ABI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../abi" ABSOLUTE)

if(NOT TARGET zpf_obj)
  set(ZPF_INTERNAL_ENGINE ON)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." "internal-core" EXCLUDE_FROM_ALL)
endif()

# The catalogues, as Qt's build ships them: the TS files themselves, which the
# core reads, written with the manifest by catalogue.py native-copy, and
# compiled into the executable as a GResource, compressed; GLib gives each
# one's exact bytes back.
set(ZPF_I18N "${CMAKE_CURRENT_SOURCE_DIR}/../../i18n")
file(GLOB ZPF_TS CONFIGURE_DEPENDS "${ZPF_I18N}/7zpfm_*.ts")
list(FILTER ZPF_TS EXCLUDE REGEX "/7zpfm_en[.]ts$")
set(ZPF_CATALOGUE_FILES "${CMAKE_CURRENT_BINARY_DIR}/translations/7zpfm_en.ts")
set(ZPF_GRESOURCE_FILES "    <file compressed=\"true\">7zpfm_en.ts</file>\n")
foreach(ts IN LISTS ZPF_TS)
  get_filename_component(name "${ts}" NAME)
  list(APPEND ZPF_CATALOGUE_FILES "${CMAKE_CURRENT_BINARY_DIR}/translations/${name}")
  string(APPEND ZPF_GRESOURCE_FILES "    <file compressed=\"true\">${name}</file>\n")
endforeach()
set(ZPF_CATALOGUE_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/translations/catalogue-manifest.json")
add_custom_command(OUTPUT ${ZPF_CATALOGUE_FILES} "${ZPF_CATALOGUE_MANIFEST}"
  COMMAND python3 "${ZPF_I18N}/catalogue.py" native-copy --directory "${ZPF_I18N}"
    --artifacts "${CMAKE_CURRENT_BINARY_DIR}/translations"
  DEPENDS ${ZPF_TS} "${ZPF_I18N}/merged_en.ts" "${ZPF_I18N}/7zpfm_en.ts" "${ZPF_I18N}/native_en.ts"
    "${ZPF_I18N}/catalogue.py" "${ZPF_I18N}/catalogue-manifest.json"
  VERBATIM)
# About's logo and licences, upstream's, as Qt's about_resources.qrc.
get_filename_component(ZPF_UPSTREAM "${CMAKE_CURRENT_SOURCE_DIR}/../../../vendor/7zip" ABSOLUTE)
set(ZPF_ABOUT_FILES "${ZPF_UPSTREAM}/DOC/License.txt" "${ZPF_UPSTREAM}/DOC/copying.txt"
  "${ZPF_UPSTREAM}/DOC/unRarLicense.txt" "${ZPF_UPSTREAM}/CPP/7zip/UI/FileManager/7zipLogo.ico")
# The application's icons, as Qt's application_icon.qrc: the desktop
# registration writes them into the icon theme (zpf_desktop_register).
get_filename_component(ZPF_ICONS "${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/icons/png" ABSOLUTE)
set(ZPF_ICON_FILES "")
foreach(size 16 24 32 48 64 128 256 512 1024)
  list(APPEND ZPF_ICON_FILES "${ZPF_ICONS}/7zpfm-${size}.png")
endforeach()
configure_file(7zpfm.gresource.xml "${CMAKE_CURRENT_BINARY_DIR}/7zpfm.gresource.xml" @ONLY)
add_custom_command(OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/7zpfm_resources.c"
  COMMAND "${ZPF_GLIB_COMPILE_RESOURCES}" --generate-source
    --target "${CMAKE_CURRENT_BINARY_DIR}/7zpfm_resources.c"
    --sourcedir "${CMAKE_CURRENT_BINARY_DIR}/translations" --sourcedir "${ZPF_UPSTREAM}/DOC"
    --sourcedir "${ZPF_UPSTREAM}/CPP/7zip/UI/FileManager" --sourcedir "${ZPF_ICONS}"
    "${CMAKE_CURRENT_BINARY_DIR}/7zpfm.gresource.xml"
  DEPENDS ${ZPF_CATALOGUE_FILES} ${ZPF_ABOUT_FILES} ${ZPF_ICON_FILES} "${CMAKE_CURRENT_BINARY_DIR}/7zpfm.gresource.xml"
  VERBATIM)

# engine_link.cpp's lookup table for a build that negotiates the internal
# engine instead of calling it directly (gtk_direct_calls), from the exports,
# as Qt's build writes it; rewritten only when its text changes. The list is
# an input of the configure, so a build after an edit of it alone writes the
# table again.
# Every line but a comment is an export: a name of another shape fails the
# compile rather than dropping out of the table.
file(STRINGS "${ZPF_ABI_DIR}/abi_exports.txt" zpf_exports ENCODING UTF-8 REGEX "^[^#]")
set(zpf_lookup "")
foreach(sym IN LISTS zpf_exports)
  string(APPEND zpf_lookup "ZPF_INTERNAL_SYMBOL(${sym})\n")
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/internal_symbols.inc.in" "${zpf_lookup}")
configure_file("${CMAKE_CURRENT_BINARY_DIR}/internal_symbols.inc.in" "${CMAKE_CURRENT_BINARY_DIR}/internal_symbols.inc"
  COPYONLY)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ZPF_ABI_DIR}/abi_exports.txt")

# The frontend's code, compiled once for the application; an object library, so the resource's registration (a constructor
# no symbol names) is always linked.
add_library(zpf_gtk_frontend OBJECT panel.cpp menu_bar.cpp places_menu.cpp window.cpp message.cpp
  progress_window.cpp replace_dialog.cpp verify.cpp extract_dialog.cpp compress_dialog.cpp transfer.cpp mutation.cpp
  file_clipboard.cpp launch.cpp temp_files.cpp properties_dialog.cpp benchmark_dialog.cpp file_parts.cpp
  about_dialog.cpp options_dialog.cpp desktop_integration.cpp ../linux/engine_link.cpp
  "${CMAKE_CURRENT_BINARY_DIR}/7zpfm_resources.c")
target_include_directories(zpf_gtk_frontend PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${ZPF_ABI_DIR}")
target_compile_definitions(zpf_gtk_frontend PUBLIC ZPF_INTERNAL_ENGINE=1 ZPF_DIRECT_ENGINE_CALLS=1
  GDK_VERSION_MIN_REQUIRED=GDK_VERSION_4_14 GDK_VERSION_MAX_ALLOWED=GDK_VERSION_4_14
  GLIB_VERSION_MIN_REQUIRED=GLIB_VERSION_2_80 GLIB_VERSION_MAX_ALLOWED=GLIB_VERSION_2_80)
target_compile_options(zpf_gtk_frontend PUBLIC -Wall -Wextra -Werror=deprecated-declarations)
target_link_libraries(zpf_gtk_frontend PUBLIC PkgConfig::GTK4)

# The application: the frontend's code and the engine objects.
add_executable(zpf_fm_gtk main.cpp)
target_link_libraries(zpf_fm_gtk PRIVATE zpf_gtk_frontend)
zpf_link_obj(zpf_fm_gtk)
target_link_options(zpf_fm_gtk PRIVATE -Wl,--no-undefined)
# The release executable is 7zpfm, as Qt's.
if(ZPF_INTERNAL_ENGINE)
  set_target_properties(zpf_fm_gtk PROPERTIES OUTPUT_NAME 7zpfm)
  install(TARGETS zpf_fm_gtk RUNTIME DESTINATION bin)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/org.7zpfm.desktop" DESTINATION share/applications)
  foreach(size 16 24 32 48 64 128 256 512 1024)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/icons/png/7zpfm-${size}.png"
      DESTINATION "share/icons/hicolor/${size}x${size}/apps" RENAME org.7zpfm.png)
  endforeach()
endif()
