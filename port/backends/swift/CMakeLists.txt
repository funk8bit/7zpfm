# Clang generates Swift's C declarations directly from the canonical ABI headers.
# Custom swiftc commands also support the existing Unix Makefiles engine build.
if(NOT APPLE)
  message(FATAL_ERROR "The Swift backend is currently validated on macOS only")
endif()
find_program(ZPF_SWIFTC swiftc REQUIRED)
execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
  OUTPUT_VARIABLE ZPF_MACOS_SDK OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE ZPF_SDK_STATUS)
if(NOT ZPF_SDK_STATUS EQUAL 0)
  message(FATAL_ERROR "Cannot locate the macOS SDK")
endif()
if(IS_ABSOLUTE "${CMAKE_OSX_SYSROOT}")
  set(ZPF_MACOS_SDK "${CMAKE_OSX_SYSROOT}")
endif()
string(REPLACE ";" "," ZPF_SWIFT_ARCHITECTURES "${CMAKE_OSX_ARCHITECTURES}")
list(GET CMAKE_OSX_ARCHITECTURES 0 ZPF_SWIFT_FIRST_ARCH)
set(ZPF_SWIFT_COMPILER_DRIVER "${ZPF_ROOT}/port/build/swift_compile.py")
set(ZPF_SWIFT_COMMAND python3 "${ZPF_SWIFT_COMPILER_DRIVER}" --compiler "${ZPF_SWIFTC}"
  --architectures "${ZPF_SWIFT_ARCHITECTURES}"
  --deployment-target "${CMAKE_OSX_DEPLOYMENT_TARGET}" --sdk "${ZPF_MACOS_SDK}" --)
set(ZPF_SWIFT_DIR "${CMAKE_CURRENT_BINARY_DIR}")
set(ZPF_SWIFT_ABI "${ZPF_ROOT}/port/abi")
file(GLOB_RECURSE ZPF_SWIFT_HEADERS CONFIGURE_DEPENDS "${ZPF_SWIFT_ABI}/*.h")
# The shared Linux layer (port/abi/linux) is compiled into the Linux build only.
list(FILTER ZPF_SWIFT_HEADERS EXCLUDE REGEX "/abi/linux/")
list(SORT ZPF_SWIFT_HEADERS)
set(ZPF_SWIFT_MODULE_MAP "module CZpfm {\n")
set(ZPF_SWIFT_CONSTANT_HEADER "#include <stdint.h>\n")
set(ZPF_SWIFT_CONSTANT_SOURCE "import CZpfm\n")
foreach(header IN LISTS ZPF_SWIFT_HEADERS)
  string(APPEND ZPF_SWIFT_MODULE_MAP "  header \"${header}\"\n")
  string(APPEND ZPF_SWIFT_CONSTANT_HEADER "#include \"${header}\"\n")
endforeach()
# Clang's Swift importer rejects this SDK's INT64_C expansions and their aliases.
# Keep values C-evaluated from the header; generate only names/typed bridges.
foreach(header IN LISTS ZPF_SWIFT_HEADERS)
  file(STRINGS "${header}" numeric_macros REGEX "^#define ZPF[A-Za-z0-9_]+ +[(]*(INT64_C|ZPF[A-Za-z0-9_]+)")
  foreach(macro IN LISTS numeric_macros)
    string(REGEX REPLACE "^#define ([A-Za-z0-9_]+).*" "\\1" name "${macro}")
    string(APPEND ZPF_SWIFT_CONSTANT_HEADER "static const int64_t ZPF_SWIFT_${name} = ${name};\n")
    string(APPEND ZPF_SWIFT_CONSTANT_SOURCE "public let ${name}: Int64 = ZPF_SWIFT_${name}\n")
  endforeach()
endforeach()
# Zeroed storage for withEngineStorage (Zpfm.swift), NULL when memory is short:
# C's calloc, called from C. Swift's own use of calloc expands the SDK's
# bounds-safety macro (_SwiftifyImport), whose compiler plugin cannot start
# inside a sandboxed build.
string(APPEND ZPF_SWIFT_CONSTANT_HEADER "#include <stdlib.h>\n"
  "static inline void *zpf_swift_storage(size_t count, size_t size) { return calloc(count, size); }\n")
file(GENERATE OUTPUT "${ZPF_SWIFT_DIR}/Constants.h" CONTENT "${ZPF_SWIFT_CONSTANT_HEADER}")
file(GENERATE OUTPUT "${ZPF_SWIFT_DIR}/Constants.swift" CONTENT "${ZPF_SWIFT_CONSTANT_SOURCE}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${ZPF_SWIFT_HEADERS})
string(APPEND ZPF_SWIFT_MODULE_MAP "  header \"${ZPF_SWIFT_DIR}/Constants.h\"\n")
# The interface versions this frontend is written against, checked when the module builds.
string(APPEND ZPF_SWIFT_MODULE_MAP "  header \"${CMAKE_CURRENT_SOURCE_DIR}/../abi_versions.h\"\n")
string(APPEND ZPF_SWIFT_MODULE_MAP "  export *\n}\n")
file(GENERATE OUTPUT "${ZPF_SWIFT_DIR}/module.modulemap" CONTENT "${ZPF_SWIFT_MODULE_MAP}")

# Typecheck references to every frozen export. No copied signatures or constants.
# Every line but a comment is an export: a name of another shape fails the
# compile rather than dropping out of the check, as Qt's and GTK's tables do.
file(STRINGS "${ZPF_SWIFT_ABI}/abi_exports.txt" ZPF_SWIFT_EXPORT_LINES ENCODING UTF-8 REGEX "^[^#]")
set(ZPF_SWIFT_IMPORT_CHECK "import CZpfm\nfunc checkFrozenImports() {\n")
foreach(symbol IN LISTS ZPF_SWIFT_EXPORT_LINES)
  string(APPEND ZPF_SWIFT_IMPORT_CHECK "  _ = ${symbol}\n")
endforeach()
string(APPEND ZPF_SWIFT_IMPORT_CHECK "}\n")
file(GENERATE OUTPUT "${ZPF_SWIFT_DIR}/ImportCheck.swift" CONTENT "${ZPF_SWIFT_IMPORT_CHECK}")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${ZPF_SWIFT_ABI}/abi_exports.txt")

# Swift compiles as one module (one object per architecture). Release is
# optimized; debug builds stay unoptimized.
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(ZPF_SWIFT_OPTIMIZATION -Onone -whole-module-optimization)
else()
  set(ZPF_SWIFT_OPTIMIZATION -O -whole-module-optimization)
endif()
set(ZPF_SWIFT_FLAGS -swift-version 6 -warnings-as-errors ${ZPF_SWIFT_OPTIMIZATION}
  -I "${ZPF_SWIFT_DIR}" -Xcc -std=c11
  -module-cache-path "${ZPF_SWIFT_DIR}/module-cache")
set(ZPF_SWIFT_MODULES)
foreach(arch IN LISTS CMAKE_OSX_ARCHITECTURES)
  list(APPEND ZPF_SWIFT_MODULES "${ZPF_SWIFT_DIR}/Zpfm.swiftmodule/${arch}-apple-macos.swiftmodule")
endforeach()
add_custom_command(OUTPUT "${ZPF_SWIFT_DIR}/Zpfm.o" ${ZPF_SWIFT_MODULES}
  COMMAND ${ZPF_SWIFT_COMMAND} ${ZPF_SWIFT_FLAGS} -parse-as-library -emit-object
    -emit-module -module-name Zpfm -emit-module-path "${ZPF_SWIFT_DIR}/Zpfm.swiftmodule"
    "${CMAKE_CURRENT_SOURCE_DIR}/Zpfm.swift" "${CMAKE_CURRENT_SOURCE_DIR}/Localisation.swift" "${CMAKE_CURRENT_SOURCE_DIR}/CompressionModel.swift" "${ZPF_SWIFT_DIR}/Constants.swift" -o "${ZPF_SWIFT_DIR}/Zpfm.o"
  DEPENDS "${ZPF_SWIFT_COMPILER_DRIVER}" "${CMAKE_CURRENT_SOURCE_DIR}/Zpfm.swift" "${CMAKE_CURRENT_SOURCE_DIR}/Localisation.swift" "${CMAKE_CURRENT_SOURCE_DIR}/CompressionModel.swift" ${ZPF_SWIFT_HEADERS}
    "${ZPF_SWIFT_DIR}/module.modulemap" "${ZPF_SWIFT_DIR}/Constants.h" "${ZPF_SWIFT_DIR}/Constants.swift"
    "${CMAKE_CURRENT_SOURCE_DIR}/../abi_versions.h"
  VERBATIM)
add_custom_target(zpf_swift_bindings ALL
  DEPENDS "${ZPF_SWIFT_DIR}/Zpfm.o" ${ZPF_SWIFT_MODULES})
# A Swift program's sources compile into output.o as one module, apart from
# its link: the link that takes output.o, the bindings and the engine is a
# step of its own, so an engine change relinks the program without compiling it.
function(zpf_swift_object output)
  set(sources ${ARGN})
  list(FILTER sources INCLUDE REGEX "[.]swift$")
  add_custom_command(OUTPUT "${ZPF_SWIFT_DIR}/${output}.o"
    COMMAND ${ZPF_SWIFT_COMMAND} ${ZPF_SWIFT_FLAGS} -parse-as-library -emit-object ${ARGN}
      -o "${ZPF_SWIFT_DIR}/${output}.o"
    DEPENDS "${ZPF_SWIFT_COMPILER_DRIVER}" zpf_swift_bindings "${ZPF_SWIFT_DIR}/Zpfm.o"
      "${ZPF_SWIFT_DIR}/module.modulemap" ${sources}
    VERBATIM)
endfunction()


# Embed exact notices and shared About fields, with rebuild dependencies on every input.
set(ZPF_ABOUT_INPUTS "${CMAKE_CURRENT_SOURCE_DIR}/Resources/toolbar-icons.png"
  "${ZPF_ROOT}/port/specs/about_spec.h"
  "${ZPF_ROOT}/vendor/7zip/C/7zVersion.h"
  "${ZPF_ROOT}/vendor/7zip/DOC/License.txt"
  "${ZPF_ROOT}/vendor/7zip/DOC/copying.txt"
  "${ZPF_ROOT}/vendor/7zip/DOC/unRarLicense.txt"
  "${ZPF_ROOT}/vendor/7zip/CPP/7zip/UI/FileManager/7zipLogo.ico")
add_custom_command(OUTPUT "${ZPF_SWIFT_DIR}/AboutResources.swift"
  COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/about_resources.py"
    "${ZPF_ROOT}" "${ZPF_SWIFT_DIR}/AboutResources.swift"
  DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/about_resources.py" ${ZPF_ABOUT_INPUTS}
  VERBATIM)

# The app's sources, compiled with an entry into the application (App.swift).
set(ZPF_SWIFT_APP_SOURCES DesktopApp.swift Desktop.swift DockProgress.swift TemporaryFiles.swift
  ContextActions.swift ComposeMail.swift FileClipboard.swift Places.swift Refresh.swift Pane.swift PaneList.swift
  PaneSelection.swift PaneKeys.swift PaneOperations.swift Browser.swift ToolbarIcons.swift PaneModes.swift
  CompressionChoices.swift Compression.swift CompressionAdvanced.swift CompressionVolumes.swift
  CompressionRequest.swift CompressionSource.swift CompressionConsent.swift CompressionOperation.swift
  CompressionDispatch.swift CompressionEncryption.swift Settings.swift Properties.swift About.swift Help.swift
  Benchmark.swift Replace.swift Extract.swift ExtractDestination.swift ExtractOperation.swift Progress.swift
  Verify.swift Mutation.swift Link.swift ArchiveEdit.swift ArchiveLevel.swift Delete.swift FileParts.swift
  Transfer.swift Options.swift OptionsMemory.swift OptionsSystem.swift OptionsShell.swift OptionsLanguage.swift
  OptionsEditor.swift Launch.swift Open.swift ArchiveExternal.swift Diff.swift ArchiveDiff.swift)
list(TRANSFORM ZPF_SWIFT_APP_SOURCES PREPEND "${CMAKE_CURRENT_SOURCE_DIR}/")
list(APPEND ZPF_SWIFT_APP_SOURCES "${ZPF_SWIFT_DIR}/AboutResources.swift")
# The app's sources and the entry sources after output, compiled into
# output.o, then linked with the other objects after output into output.
function(zpf_swift_pane output)
  set(sources ${ARGN})
  list(FILTER sources INCLUDE REGEX "[.]swift$")
  set(objects ${ARGN})
  list(FILTER objects EXCLUDE REGEX "[.]swift$")
  zpf_swift_object(${output} ${ZPF_SWIFT_APP_SOURCES} ${sources})
  add_custom_command(OUTPUT "${ZPF_SWIFT_DIR}/${output}"
    COMMAND ${ZPF_SWIFT_COMMAND} ${ZPF_SWIFT_FLAGS} -parse-as-library "${ZPF_SWIFT_DIR}/${output}.o" ${objects}
      "${ZPF_SWIFT_DIR}/Zpfm.o"
      $<TARGET_OBJECTS:zpf_dll_obj> $<TARGET_OBJECTS:zpf_obj> $<TARGET_FILE:zpf_schedule>
      -lc++ -framework CoreFoundation -framework AppKit -o "${ZPF_SWIFT_DIR}/${output}"
    DEPENDS "${ZPF_SWIFT_COMPILER_DRIVER}" zpf_swift_bindings zpf_obj zpf_dll_obj zpf_schedule
      $<TARGET_OBJECTS:zpf_dll_obj> $<TARGET_OBJECTS:zpf_obj> $<TARGET_FILE:zpf_schedule>
      "${ZPF_SWIFT_DIR}/Zpfm.o" "${ZPF_SWIFT_DIR}/${output}.o" ${objects}
    COMMAND_EXPAND_LISTS VERBATIM)
endfunction()
zpf_swift_pane(7zpfm "${CMAKE_CURRENT_SOURCE_DIR}/App.swift")
add_custom_target(zpf_fm_swift ALL DEPENDS "${ZPF_SWIFT_DIR}/7zpfm")
# Always check committed identities and refresh byte-exact TS payloads, including
# deleted locales. Named product builds must also populate the private app bundle.
set(ZPF_NATIVE_I18N "${ZPF_ROOT}/port/i18n")
set(ZPF_NATIVE_COPY python3 "${ZPF_NATIVE_I18N}/catalogue.py" native-copy
  --directory "${ZPF_NATIVE_I18N}")
add_custom_target(zpf_swift_catalogues
  COMMAND ${ZPF_NATIVE_COPY} --artifacts "${ZPF_SWIFT_DIR}/translations"
  VERBATIM)
add_dependencies(zpf_fm_swift zpf_swift_catalogues)
if(ZPF_INTERNAL_ENGINE)
  add_custom_command(TARGET zpf_swift_catalogues POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E remove_directory "${ZPF_SWIFT_DIR}/7zpfm.app/Contents/MacOS/translations"
    COMMAND ${ZPF_NATIVE_COPY} --artifacts "${ZPF_SWIFT_DIR}/7zpfm.app/Contents/Resources/translations"
    VERBATIM)
endif()


# Local desktop routing metadata only: one executable, no extension/helper.
# Build does not launch/register the bundle or change any desktop default.
if(ZPF_INTERNAL_ENGINE)
  set(ZPF_APP "${ZPF_SWIFT_DIR}/7zpfm.app/Contents")
  set(ZPF_APP_ICON "${ZPF_ROOT}/port/packaging/icons/7zpfm.icns")
  # Finder Services' titles in each catalogue's language (desktop_bundle.py).
  file(GLOB ZPF_APP_CATALOGUES CONFIGURE_DEPENDS "${ZPF_ROOT}/port/i18n/7zpfm_*.ts")
  add_custom_command(OUTPUT "${ZPF_APP}/Info.plist" "${ZPF_APP}/MacOS/7zpfm" "${ZPF_APP}/Resources/7zpfm.icns"
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${ZPF_APP}/MacOS" "${ZPF_APP}/Resources"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ZPF_APP_ICON}" "${ZPF_APP}/Resources/7zpfm.icns"
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${ZPF_SWIFT_DIR}/7zpfm" "${ZPF_APP}/MacOS/7zpfm"
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/desktop_bundle.py" "${ZPF_APP}/Info.plist" --deployment-target "${CMAKE_OSX_DEPLOYMENT_TARGET}" --architectures "${ZPF_SWIFT_ARCHITECTURES}"
    COMMAND python3 "${CMAKE_CURRENT_SOURCE_DIR}/bundle_runtime.py" "${ZPF_SWIFT_DIR}/7zpfm.app"
    # Notify desktop observers when an existing bundle's contents change.
    COMMAND "${CMAKE_COMMAND}" -E touch "${ZPF_SWIFT_DIR}/7zpfm.app"
    DEPENDS "${ZPF_SWIFT_DIR}/7zpfm" "${CMAKE_CURRENT_SOURCE_DIR}/desktop_bundle.py" "${ZPF_ROOT}/port/specs/desktop_spec.h" "${CMAKE_CURRENT_SOURCE_DIR}/bundle_runtime.py"
      "${ZPF_ROOT}/port/core/models/commands_zpfm.cpp" "${ZPF_ROOT}/port/abi/commands/zpfm_command_gate.h" ${ZPF_APP_CATALOGUES}
      "${ZPF_ROOT}/port/specs/about_spec.h" "${ZPF_ROOT}/port/packaging/notices/swift-LICENSE.txt" "${ZPF_APP_ICON}" VERBATIM)
  add_custom_target(zpf_swift_app ALL DEPENDS zpf_swift_catalogues "${ZPF_APP}/Info.plist" "${ZPF_APP}/MacOS/7zpfm" "${ZPF_APP}/Resources/7zpfm.icns")
endif()
