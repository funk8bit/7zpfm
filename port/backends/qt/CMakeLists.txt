# CMakeLists.txt — zpf Qt backend skeleton, a SEPARATE project on purpose.
#
# Standalone developer builds dlopen the engine.
# The root release project instead sets ZPF_INTERNAL_ENGINE and links objects
# into one executable; the flat-C seam remains the only backend/core contract.
# Product configure: cmake -S . -B build-qt-release -DCMAKE_BUILD_TYPE=Release
# The engine path is only a compile-time DEFAULT (baked as ZPF_DEFAULT_ENGINE_PATH);
# in a standalone build --engine / ZPF_ENGINE_PATH override it at run time. The release
# executable links the engine in and refuses both overrides.

cmake_minimum_required(VERSION 3.16)
project(zpf_fm_qt C CXX)

set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_INCLUDE_CURRENT_DIR OFF)
set(CMAKE_AUTOMOC OFF)
set(CMAKE_AUTOUIC OFF)
set(CMAKE_AUTORCC OFF)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../build/hardening.cmake")
zpf_harden_directory()
# The shared Linux layer's frontend side (the engine loader), for every target.
include_directories("${CMAKE_CURRENT_SOURCE_DIR}/../linux")

find_package(Qt6 6.2.4 REQUIRED COMPONENTS Widgets DBus)
# Linux dependency modes use the selected distribution's shared libraries.
set(ZPF_QT_MODE "auto" CACHE STRING "Qt dependency mode: auto, pre-6.11, or 6.11+")
set_property(CACHE ZPF_QT_MODE PROPERTY STRINGS auto pre-6.11 "6.11+")
if(Qt6_VERSION VERSION_LESS "6.11")
  set(ZPF_QT_DETECTED_MODE "pre-6.11")
else()
  set(ZPF_QT_DETECTED_MODE "6.11+")
endif()
if(NOT ZPF_QT_MODE STREQUAL "auto" AND NOT ZPF_QT_MODE STREQUAL ZPF_QT_DETECTED_MODE)
  message(FATAL_ERROR "ZPF_QT_MODE=${ZPF_QT_MODE} does not match Qt ${Qt6_VERSION}; use ${ZPF_QT_DETECTED_MODE}")
endif()
message(STATUS "7zpfm Qt mode: ${ZPF_QT_DETECTED_MODE} (Qt ${Qt6_VERSION})")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/qt-mode.txt" "${ZPF_QT_DETECTED_MODE}\n${Qt6_VERSION}\n")
qt_add_resources(ZPF_APPLICATION_ICON application_icon.qrc)
add_library(zpf_desktop_integration STATIC desktop_integration.cpp ${ZPF_APPLICATION_ICON})
target_link_libraries(zpf_desktop_integration PUBLIC Qt6::Widgets Qt6::DBus)
target_include_directories(zpf_desktop_integration PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# Catalogues are data, never a helper executable shipped with the app: the TS
# files themselves, which the core reads (port/core/models/language_zpfm.cpp), as the
# macOS bundle ships them. native-copy checks the committed identities and
# writes their exact bytes and the manifest.
file(GLOB ZPF_TS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/../../i18n/7zpfm_*.ts")
set(ZPF_I18N "${CMAKE_CURRENT_SOURCE_DIR}/../../i18n")
# The extraction outputs remain independent; the product uses their checked union.
list(FILTER ZPF_TS EXCLUDE REGEX "/7zpfm_en[.]ts$")
set(ZPF_CATALOGUE_FILES "${CMAKE_CURRENT_BINARY_DIR}/translations/7zpfm_en.ts")
foreach(ts IN LISTS ZPF_TS)
  get_filename_component(name "${ts}" NAME)
  list(APPEND ZPF_CATALOGUE_FILES "${CMAKE_CURRENT_BINARY_DIR}/translations/${name}")
endforeach()
set(ZPF_CATALOGUE_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/translations/catalogue-manifest.json")
# A build tree from before holds compiled QM files there, which the exact
# inventory check would refuse.
file(GLOB ZPF_STALE_QM "${CMAKE_CURRENT_BINARY_DIR}/translations/*.qm")
if(ZPF_STALE_QM)
  file(REMOVE ${ZPF_STALE_QM})
endif()
add_custom_command(OUTPUT ${ZPF_CATALOGUE_FILES} "${ZPF_CATALOGUE_MANIFEST}"
  COMMAND python3 "${ZPF_I18N}/catalogue.py" native-copy --directory "${ZPF_I18N}"
    --artifacts "${CMAKE_CURRENT_BINARY_DIR}/translations"
  DEPENDS ${ZPF_TS} "${ZPF_I18N}/merged_en.ts" "${ZPF_I18N}/7zpfm_en.ts" "${ZPF_I18N}/native_en.ts"
    "${ZPF_I18N}/catalogue.py" "${ZPF_I18N}/catalogue-manifest.json"
  VERBATIM)
# Catalogues are compiled into the executable under :/translations, compressed;
# QFile gives each one's exact bytes back. zlib, as the Qt that runs 7zpfm may
# lack zstd, rcc's default. The manifest stays in the build tree.
set(qrc "<RCC>\n<qresource prefix=\"/translations\">\n")
foreach(file IN LISTS ZPF_CATALOGUE_FILES)
  get_filename_component(name "${file}" NAME)
  string(APPEND qrc "<file alias=\"${name}\">translations/${name}</file>\n")
endforeach()
string(APPEND qrc "</qresource>\n</RCC>\n")
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/catalogues.qrc.in" "${qrc}")
configure_file("${CMAKE_CURRENT_BINARY_DIR}/catalogues.qrc.in" "${CMAKE_CURRENT_BINARY_DIR}/catalogues.qrc"
  COPYONLY)
qt_add_resources(ZPF_CATALOGUE_RESOURCE "${CMAKE_CURRENT_BINARY_DIR}/catalogues.qrc" OPTIONS --compress-algo zlib)
add_custom_target(zpf_translations ALL DEPENDS ${ZPF_CATALOGUE_FILES} "${ZPF_CATALOGUE_MANIFEST}"
  ${ZPF_CATALOGUE_RESOURCE})
# Compiled once, for the application.
add_library(zpf_catalogues OBJECT ${ZPF_CATALOGUE_RESOURCE})
set_target_properties(zpf_catalogues PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_link_libraries(zpf_catalogues PRIVATE Qt6::Core)
add_dependencies(zpf_catalogues zpf_translations)
set(ZPF_DIALOG_ONLY ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/../../build/core_sources.cmake")
unset(ZPF_DIALOG_ONLY)

set(ZPF_ENGINE_LIB "" CACHE FILEPATH
  "compile-time default engine path (run-time override: --engine / ZPF_ENGINE_PATH)")

get_filename_component(ZPF_ABI_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../../abi" ABSOLUTE)
if(NOT EXISTS "${ZPF_ABI_DIR}/zpfm.h")
  message(FATAL_ERROR "seam header not found at ${ZPF_ABI_DIR}/zpfm.h")
endif()

# The folder model is a QObject with Q_OBJECT, so the two targets that compile it
# need moc. AUTOMOC stays off everywhere else — the skeleton is still metaobject-free.
set(CMAKE_AUTOMOC ON)

add_executable(zpf_fm_qt layout_window.cpp main.cpp main_window.cpp menu_bar.cpp mutation.cpp places_menu.cpp ../linux/engine_link.cpp column_spec.cpp folder_model.cpp folder_navigation.cpp folder_refresh.cpp folder_columns.cpp
  folder_selection.cpp folder_modes.cpp folder_view.cpp row_delegate.cpp panel.cpp
  start_panels.cpp
  $<TARGET_OBJECTS:zpf_catalogues>)
add_dependencies(zpf_fm_qt zpf_translations)
set_target_properties(zpf_fm_qt PROPERTIES
  POSITION_INDEPENDENT_CODE ON
  C_VISIBILITY_PRESET hidden
  CXX_VISIBILITY_PRESET hidden)
target_compile_options(zpf_fm_qt PRIVATE -Wall -Wextra)
target_include_directories(zpf_fm_qt PRIVATE "${ZPF_ABI_DIR}")
target_compile_definitions(zpf_fm_qt PRIVATE ZPF_DEFAULT_ENGINE_PATH="${ZPF_ENGINE_LIB}")
target_link_libraries(zpf_fm_qt PRIVATE Qt6::Widgets ${CMAKE_DL_LIBS})
# engine_link.cpp's direct-call table for both projects, from the exports.
# It is rewritten only when its text changes, so a configure with nothing
# changed recompiles nothing. The list is an input of the configure, so a
# build after an edit of it alone writes the table again.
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
# The standalone developer project loads the engine at run time.
# The root release project links objects directly, preserving registration TUs.
if(ZPF_INTERNAL_ENGINE)
  zpf_link_obj(zpf_fm_qt)
  target_compile_definitions(zpf_fm_qt PRIVATE ZPF_INTERNAL_ENGINE=1 ZPF_DIRECT_ENGINE_CALLS=1)
  set_target_properties(zpf_fm_qt PROPERTIES OUTPUT_NAME 7zpfm)
  install(TARGETS zpf_fm_qt RUNTIME DESTINATION bin)
  install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/org.7zpfm.desktop"
    DESTINATION share/applications)
  foreach(size 16 24 32 48 64 128 256 512 1024)
    install(FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../packaging/icons/png/7zpfm-${size}.png"
      DESTINATION "share/icons/hicolor/${size}x${size}/apps" RENAME org.7zpfm.png)
  endforeach()
  target_include_directories(zpf_fm_qt PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_options(zpf_fm_qt PRIVATE -Wl,--no-undefined)
endif()


foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_sources(${target} PRIVATE list_modes.cpp column_chooser.cpp)
  endif()
endforeach()
add_library(zpf_cache_help STATIC help.cpp "${ZPF_HELP_SOURCE}")
target_link_libraries(zpf_cache_help PUBLIC Qt6::Widgets)
target_include_directories(zpf_cache_help PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
# The core's scratch store and Delete Temporary Files: for targets that link
# the engine objects.
add_library(zpf_scratch_store STATIC scratch_store.cpp)
target_link_libraries(zpf_scratch_store PUBLIC Qt6::Widgets zpf_cache_help)
target_include_directories(zpf_scratch_store PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
add_library(zpf_compress_dialog STATIC compress_dialog.cpp "${ZPF_COMPRESS_SOURCE}" "${ZPF_HISTORY_SOURCE}")
target_link_libraries(zpf_compress_dialog PUBLIC Qt6::Widgets)
target_include_directories(zpf_compress_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${ZPF_ABI_DIR}")
target_link_libraries(zpf_fm_qt PRIVATE zpf_compress_dialog)
add_library(zpf_extract_dialog STATIC extract_dialog.cpp "${ZPF_EXTRACT_SOURCE}" "${ZPF_HISTORY_SOURCE}")
target_link_libraries(zpf_extract_dialog PUBLIC Qt6::Widgets)
target_include_directories(zpf_extract_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${ZPF_ABI_DIR}")
target_link_libraries(zpf_fm_qt PRIVATE zpf_extract_dialog)
add_library(zpf_replace_dialog STATIC replace_dialog.cpp "${ZPF_REPLACE_SOURCE}")
target_link_libraries(zpf_replace_dialog PUBLIC Qt6::Widgets)
target_include_directories(zpf_replace_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zpf_fm_qt PRIVATE zpf_replace_dialog)
if(NOT TARGET zpf_schedule)
  add_library(zpf_schedule STATIC "${ZPF_SCHEDULE_SOURCE}")
  set_target_properties(zpf_schedule PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17 CXX_VISIBILITY_PRESET hidden)
endif()
add_library(zpf_progress_dialog STATIC progress_dialog.cpp "${ZPF_PROGRESS_SOURCE}")
target_link_libraries(zpf_progress_dialog PUBLIC zpf_schedule)
target_link_libraries(zpf_progress_dialog PUBLIC Qt6::Widgets zpf_desktop_integration)
target_include_directories(zpf_progress_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zpf_fm_qt PRIVATE zpf_progress_dialog)

add_library(zpf_benchmark_dialog STATIC benchmark_dialog.cpp)
target_include_directories(zpf_benchmark_dialog PUBLIC "${ZPF_ABI_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zpf_benchmark_dialog PUBLIC Qt6::Widgets)
foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE zpf_benchmark_dialog)
  endif()
endforeach()

add_library(zpf_about_dialog STATIC about_dialog.cpp about_resources.qrc)
set_target_properties(zpf_about_dialog PROPERTIES AUTORCC ON)
target_link_libraries(zpf_about_dialog PUBLIC Qt6::Widgets)
target_include_directories(zpf_about_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE zpf_about_dialog)
  endif()
endforeach()

add_library(zpf_properties_dialog STATIC properties_dialog.cpp)
target_link_libraries(zpf_properties_dialog PUBLIC Qt6::Widgets)
target_include_directories(zpf_properties_dialog PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_sources(${target} PRIVATE archive_edit.cpp archive_level.cpp delete.cpp file_parts.cpp transfer.cpp verify.cpp launch.cpp)
    target_link_libraries(${target} PRIVATE zpf_progress_dialog)
    target_link_libraries(${target} PRIVATE zpf_properties_dialog)
  endif()
endforeach()

add_library(zpf_options_dialog STATIC options_dialog.cpp)
target_include_directories(zpf_options_dialog PUBLIC "${ZPF_ABI_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zpf_options_dialog PUBLIC Qt6::Widgets zpf_desktop_integration)
foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE zpf_options_dialog)
  endif()
endforeach()

add_library(zpf_file_clipboard STATIC file_clipboard.cpp archive_edit.cpp archive_level.cpp delete.cpp file_parts.cpp transfer.cpp verify.cpp)
target_include_directories(zpf_file_clipboard PUBLIC "${ZPF_ABI_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(zpf_file_clipboard PUBLIC Qt6::Widgets Qt6::DBus zpf_progress_dialog zpf_replace_dialog)
foreach(target zpf_fm_qt)
  if(TARGET ${target})
    target_link_libraries(${target} PRIVATE zpf_file_clipboard)
  endif()
endforeach()

# Internal components are not dynamic ABI exports.
if(NOT TARGET zpf_obj)
  set(ZPF_INTERNAL_ENGINE ON)
  add_subdirectory("${CMAKE_CURRENT_SOURCE_DIR}/../.." "internal-core" EXCLUDE_FROM_ALL)
  unset(ZPF_INTERNAL_ENGINE)
endif()
add_library(zpf_sevenzip_menu STATIC sevenzip_menu.cpp link_dialog.cpp)
target_include_directories(zpf_sevenzip_menu PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}" "${ZPF_ABI_DIR}")
target_link_libraries(zpf_sevenzip_menu PUBLIC zpf_compress_dialog zpf_extract_dialog zpf_progress_dialog zpf_replace_dialog)
foreach(target zpf_fm_qt)
  if(NOT TARGET ${target})
    continue()
  endif()
  target_link_libraries(${target} PRIVATE zpf_sevenzip_menu)
  if(NOT (target STREQUAL "zpf_fm_qt" AND ZPF_INTERNAL_ENGINE))
    zpf_link_obj(${target})
  endif()
endforeach()

foreach(target zpf_compress_dialog zpf_extract_dialog zpf_options_dialog zpf_benchmark_dialog zpf_file_clipboard zpf_sevenzip_menu)
  target_link_libraries(${target} PUBLIC zpf_cache_help)
endforeach()
foreach(target zpf_file_clipboard zpf_sevenzip_menu)
  target_link_libraries(${target} PUBLIC zpf_scratch_store)
endforeach()

# The release executable calls the engine directly. Each library of this directory that the executable
# links is replaced by a direct-call twin, so no table-mode object reaches it.
if(ZPF_INTERNAL_ENGINE)
  function(zpf_direct_twins items out)
    set(mapped)
    foreach(item IN LISTS items)
      # A static library's private links appear in its interface as LINK_ONLY.
      if(item MATCHES "^\\$<LINK_ONLY:(.+)>$")
        zpf_direct_twins("${CMAKE_MATCH_1}" inner)
        list(APPEND mapped "$<LINK_ONLY:${inner}>")
        continue()
      endif()
      if(TARGET ${item})
        get_target_property(type ${item} TYPE)
        get_target_property(dir ${item} SOURCE_DIR)
      endif()
      if(NOT TARGET ${item} OR NOT type STREQUAL "STATIC_LIBRARY" OR NOT dir STREQUAL CMAKE_CURRENT_SOURCE_DIR)
        list(APPEND mapped "${item}")
        continue()
      endif()
      set(twin ${item}_direct)
      if(NOT TARGET ${twin})
        get_target_property(sources ${item} SOURCES)
        add_library(${twin} STATIC ${sources})
        foreach(property INCLUDE_DIRECTORIES INTERFACE_INCLUDE_DIRECTORIES COMPILE_DEFINITIONS
                         INTERFACE_COMPILE_DEFINITIONS COMPILE_OPTIONS AUTOMOC AUTORCC AUTOUIC
                         POSITION_INDEPENDENT_CODE CXX_STANDARD C_VISIBILITY_PRESET CXX_VISIBILITY_PRESET)
          get_target_property(value ${item} ${property})
          if(NOT value STREQUAL "value-NOTFOUND")
            set_property(TARGET ${twin} PROPERTY ${property} "${value}")
          endif()
        endforeach()
        target_compile_definitions(${twin} PRIVATE ZPF_INTERNAL_ENGINE=1 ZPF_DIRECT_ENGINE_CALLS=1)
        foreach(property LINK_LIBRARIES INTERFACE_LINK_LIBRARIES)
          get_target_property(links ${item} ${property})
          if(links)
            zpf_direct_twins("${links}" twin_links)
            set_property(TARGET ${twin} PROPERTY ${property} "${twin_links}")
          endif()
        endforeach()
        # A shared custom-command source must not be generated by both targets at once.
        foreach(source IN LISTS sources)
          get_source_file_property(generated "${source}" GENERATED)
          if(generated)
            add_dependencies(${twin} ${item})
            break()
          endif()
        endforeach()
      endif()
      list(APPEND mapped ${twin})
    endforeach()
    set(${out} "${mapped}" PARENT_SCOPE)
  endfunction()
  get_target_property(zpf_fm_links zpf_fm_qt LINK_LIBRARIES)
  zpf_direct_twins("${zpf_fm_links}" zpf_fm_links)
  set_property(TARGET zpf_fm_qt PROPERTY LINK_LIBRARIES "${zpf_fm_links}")
endif()

