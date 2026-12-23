# CMakeLists.txt — zpf engine-only shared build, seam closed.
#
# The source list lives in build/core_sources.cmake and is the only place that
# decides what compiles. Vendor tree is read-only; nothing here
# writes to it. Flags mirror vendor CPP/7zip/7zip_gcc.mak (non-mingw branch);
# internal codecs: no -DZ7_EXTERNAL_CODECS anywhere (the 7zz way).
#
# Seam shape:
#   - ONE OBJECT library zpf_obj compiles the whole engine closure hidden
#     (C/CXX_VISIBILITY_PRESET hidden). OBJECT, not STATIC, on purpose: handler/codec
#     registration objects are referenced by nobody, and a static archive would let
#     the linker drop them and the engine would register no formats.
#   - shared zpf_engine is built from $<TARGET_OBJECTS:zpf_dll_obj> and
#     $<TARGET_OBJECTS:zpf_obj> and linked with a
#     version script GENERATED AT BUILD TIME from port/abi/abi_exports.txt (the single
#     source of truth), so it exports exactly the allowlisted zpfm_* symbols and zero
#     other dynamic symbols, with -Wl,--no-undefined.
#   - the applications link the OBJECT files directly (zpf_link_obj): they resolve
#     CreateArchiver/CreateArchiveName/Agent classes statically, which hiding the .so
#     takes away.

cmake_minimum_required(VERSION 3.16)
include(build/macos.cmake)
project(zpf_engine C CXX)
# Port helpers use C++17; do not depend on the compiler's default dialect.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include("${CMAKE_CURRENT_SOURCE_DIR}/build/hardening.cmake")
zpf_harden_directory()


get_filename_component(ZPF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(ZPF_VENDOR "${ZPF_ROOT}/vendor/7zip" CACHE PATH "Vendor mirror root (read-only)")

if(NOT EXISTS "${ZPF_VENDOR}/C/7zVersion.h")
  message(FATAL_ERROR "vendor mirror not found at ${ZPF_VENDOR}")
endif()

# --- zpf_obj: the whole engine closure, once, hidden.
add_library(zpf_obj OBJECT)
add_library(zpf_dll_obj OBJECT)   # DLL-side TU only (DllExports2.cpp), see zpf_source
foreach(zpfO zpf_obj zpf_dll_obj)
  set_target_properties(${zpfO} PROPERTIES
    POSITION_INDEPENDENT_CODE ON
    C_VISIBILITY_PRESET hidden
    CXX_VISIBILITY_PRESET hidden)
  target_compile_definitions(${zpfO} PRIVATE
    _REENTRANT _FILE_OFFSET_BITS=64 _LARGEFILE_SOURCE Z7_LARGE_PAGES)
  target_compile_options(${zpfO} PRIVATE "$<$<NOT:$<CONFIG:Debug>>:-O2>" -Wall)
endforeach()

# 7zip_gcc.mak: -O2 -DNDEBUG -D_REENTRANT -D_FILE_OFFSET_BITS=64
#               -D_LARGEFILE_SOURCE -fPIC
# Upstream objects always build with NDEBUG (zpf_source, zpf_patched_source).
# Port sources follow the build type, so Debug builds keep their assertions.

# Debug builds stop when two threads use one engine context at once
# (zpf_folder.h ZpfCtxUse).
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  set(ZPF_CONTEXT_GUARD_DEFAULT ON)
else()
  set(ZPF_CONTEXT_GUARD_DEFAULT OFF)
endif()
option(ZPF_CONTEXT_GUARD "Stop on concurrent use of one engine context" ${ZPF_CONTEXT_GUARD_DEFAULT})
if(ZPF_CONTEXT_GUARD)
  set_property(SOURCE "${CMAKE_CURRENT_SOURCE_DIR}/core/ops/abi_zpfm.cpp" APPEND PROPERTY
    COMPILE_DEFINITIONS ZPF_CONTEXT_GUARD)
endif()

# The guarded UI/Agent sources assume a sliver of the Win32 SDK that the vendor POSIX branch
# does not replicate (see port/core/upstream/zpf_winshim.h). Force-include it for C++ only — never for the
# vendored C sources. Declarations and one constant; no definitions live in the shim.
target_compile_options(zpf_obj PRIVATE
  "$<$<COMPILE_LANGUAGE:CXX>:-include>"
  "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/core/upstream/zpf_winshim.h>")
target_compile_options(zpf_dll_obj PRIVATE
  "$<$<COMPILE_LANGUAGE:CXX>:-include>"
  "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/core/upstream/zpf_winshim.h>")

# zpf_source(<path relative to vendor root>) — the intake of core_sources.cmake.
# ONE routing rule here: DllExports2.cpp is the DLL-side TU — it is the vendor's
# "one C++ file in the project" that defines every interface GUID (MyInitGuid.h pattern)
# plus the module entry points. Keeping it in its own OBJECT library makes the GUID
# provider an explicit link ingredient: the shared engine and every application take it, and
# no consumer TU may self-define IIDs.
function(zpf_source rel)
  set_property(SOURCE "${ZPF_VENDOR}/${rel}" APPEND PROPERTY COMPILE_DEFINITIONS NDEBUG)
  if(rel STREQUAL "CPP/7zip/Archive/DllExports2.cpp")
    target_sources(zpf_dll_obj PRIVATE "${ZPF_VENDOR}/${rel}")
  else()
    target_sources(zpf_obj PRIVATE "${ZPF_VENDOR}/${rel}")
  endif()
endfunction()

# zpf_port_source(<path relative to port/>) — port-owned sources listed by core_sources.cmake
# (port code lives only under port/; it replaces a vendor file that cannot compile here).
function(zpf_port_source rel)
  target_sources(zpf_obj PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/${rel}")
endfunction()

# zpf_patched_source(<path relative to vendor root>) — an upstream file that needs code
# changes. The build applies port/patches/<path>.patch with exact context to a copy in
# the build tree and compiles that copy; -iquote resolves the file's own includes in its
# vendor directory, then port hook headers in port/core. port/build/vendor_patch.py
# documents the format and the base pinning.
function(zpf_patched_source rel)
  set(patch "${ZPF_ROOT}/port/patches/${rel}.patch")
  set(out "${CMAKE_CURRENT_BINARY_DIR}/zpf-patched/${rel}")
  get_filename_component(dir "${ZPF_VENDOR}/${rel}" DIRECTORY)
  add_custom_command(OUTPUT "${out}"
    COMMAND python3 "${ZPF_ROOT}/port/build/vendor_patch.py" apply "${ZPF_ROOT}" "${patch}" "${out}" "${ZPF_VENDOR}"
    DEPENDS "${ZPF_VENDOR}/${rel}" "${patch}" "${ZPF_ROOT}/port/build/vendor_patch.py"
    COMMENT "Applying port/patches/${rel}.patch" VERBATIM)
  set_source_files_properties("${out}" PROPERTIES COMPILE_OPTIONS "-iquote;${dir};-iquote;${ZPF_ROOT}/port/core"
    COMPILE_DEFINITIONS NDEBUG)
  target_sources(zpf_obj PRIVATE "${out}")
endfunction()
# Detect the compiler target, not the machine running CMake (cross builds).
# A multi-architecture Apple build with an arm64 slice uses the assembly in
# that slice only, as upstream's macOS ARM64 build (var_mac_arm64.mak) does.
include(CheckCSourceCompiles)
unset(ZPF_TARGET_ARM64 CACHE)
check_c_source_compiles("
#if !defined(__aarch64__) && !defined(__arm64__)
#error not an ARM64 target
#endif
int main(void) { return 0; }
" ZPF_TARGET_ARM64)
set(ZPF_ARM64_SLICE OFF)
if(APPLE AND NOT ZPF_TARGET_ARM64 AND "arm64" IN_LIST CMAKE_OSX_ARCHITECTURES)
  set(ZPF_ARM64_SLICE ON)
endif()
option(ZPF_ARM64_LZMA_ASM "Use upstream ARM64 LZMA decoder assembly" ON)
set(ZPF_USE_ARM64_LZMA_ASM OFF)
if((ZPF_TARGET_ARM64 OR ZPF_ARM64_SLICE) AND ZPF_ARM64_LZMA_ASM)
  enable_language(ASM)
  set(ZPF_USE_ARM64_LZMA_ASM ON)
endif()
message(STATUS "7zpfm upstream ARM64 LZMA assembly: ${ZPF_USE_ARM64_LZMA_ASM}")

# zpf_slice_definition(<arm64|x86_64> <path relative to vendor root> <definition>)
# - a definition for one architecture's code only: plain when every slice is
# that architecture, through -Xarch_<arch> in a multi-architecture Apple build.
function(zpf_slice_definition arch rel definition)
  if((arch STREQUAL "arm64" AND ZPF_TARGET_ARM64) OR (arch STREQUAL "x86_64" AND ZPF_TARGET_X64))
    set_property(SOURCE "${ZPF_VENDOR}/${rel}" APPEND PROPERTY COMPILE_DEFINITIONS ${definition})
  else()
    set_property(SOURCE "${ZPF_VENDOR}/${rel}" APPEND PROPERTY COMPILE_OPTIONS
      -Xarch_${arch} -D${definition})
  endif()
endfunction()

# Upstream's Linux x86-64 build (var_gcc_x64.mak, USE_ASM=1) links its LZMA
# decoder and match finder assembly. Its macOS x86-64 build does not; ours
# embeds the same code in the x86_64 slice. The other x86 assembly (CRC,
# SHA, AES, Sort) is entered through function pointers and lacks endbr64, so
# it stays in C (README.md, "Hardening").
unset(ZPF_TARGET_X64 CACHE)
check_c_source_compiles("
#if !defined(__x86_64__)
#error not an x86-64 target
#endif
int main(void) { return 0; }
" ZPF_TARGET_X64)
unset(ZPF_TARGET_X64_ELF CACHE)
check_c_source_compiles("
#if !defined(__x86_64__) || !defined(__ELF__)
#error not an x86-64 ELF target
#endif
int main(void) { return 0; }
" ZPF_TARGET_X64_ELF)
option(ZPF_X64_ASM "Use upstream x86-64 LZMA decoder and match finder assembly" ON)
# elf: link the assembled objects. slice: embed their code in the x86_64
# slice of a Mach-O build, whether it is the only slice or one of several.
set(ZPF_X64_ASM_MODE "")
if(ZPF_X64_ASM AND ZPF_TARGET_X64_ELF)
  set(ZPF_X64_ASM_MODE elf)
elseif(ZPF_X64_ASM AND APPLE AND (ZPF_TARGET_X64 OR "x86_64" IN_LIST CMAKE_OSX_ARCHITECTURES))
  set(ZPF_X64_ASM_MODE slice)
  enable_language(ASM)
endif()
set(ZPF_USE_X64_ASM OFF)
if(ZPF_X64_ASM_MODE)
  find_program(ZPF_MASM NAMES uasm asmc)
  if(NOT ZPF_MASM)
    message(FATAL_ERROR "x86-64 builds need a MASM-syntax assembler (uasm or asmc) for upstream's "
      "LZMA assembly. Install uasm, or configure with -DZPF_X64_ASM=OFF for the slower C code.")
  endif()
  set(ZPF_USE_X64_ASM ON)
endif()
message(STATUS "7zpfm upstream x86-64 LZMA assembly: ${ZPF_USE_X64_ASM} ${ZPF_X64_ASM_MODE}")

# zpf_x64_asm_source(<path relative to vendor root> <symbol>) - upstream x86-64
# assembly, assembled as 7zip_gcc.mak does. build/asm_code.py checks the object
# (one code section, no relocations, <symbol> at its start) and extracts the
# code, which x64_paths also finds in its binary.
#   elf: the assembler writes no CET or stack notes, and one unmarked object
#   clears IBT and SHSTK from the whole executable. A relocatable link marks it:
#   these routines are entered by direct calls, make no indirect branches and
#   return through their own call.
#   slice: build/x64_slice_code.S.in embeds the code in the x86_64 slice (the
#   System V ABI, as on Linux); other slices assemble nothing.
function(zpf_x64_asm_source rel symbol)
  get_filename_component(name "${rel}" NAME_WE)
  set(dir "${CMAKE_CURRENT_BINARY_DIR}/zpf-asm")
  set(raw "${dir}/${name}.unmarked.o")
  set(code "${dir}/${name}.bin")
  set(assemble
    COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
    COMMAND "${ZPF_MASM}" -nologo -elf64 -DABI_LINUX "-Fo${raw}" "${ZPF_VENDOR}/${rel}"
    COMMAND python3 "${ZPF_ROOT}/port/build/asm_code.py" "${raw}" ${symbol} "${code}")
  set(inputs "${ZPF_VENDOR}/${rel}" "${ZPF_VENDOR}/Asm/x86/7zAsm.asm" "${ZPF_ROOT}/port/build/asm_code.py")
  if(ZPF_X64_ASM_MODE STREQUAL "elf")
    set(out "${dir}/${name}.o")
    add_custom_command(OUTPUT "${out}" "${code}" ${assemble}
      COMMAND "${CMAKE_C_COMPILER}" -r -nostdlib -Wl,-z,ibt -Wl,-z,shstk -Wl,-z,noexecstack
              "${raw}" -o "${out}"
      DEPENDS ${inputs} COMMENT "Assembling ${rel}" VERBATIM)
    set_source_files_properties("${out}" PROPERTIES EXTERNAL_OBJECT TRUE GENERATED TRUE)
    # STATIC, unlike zpf_obj: both routines are referenced by name (LzmaDec.c,
    # LzFindMt.c), and an object library does not pass prebuilt objects on.
    if(NOT TARGET zpf_x64_asm)
      add_library(zpf_x64_asm STATIC)
      set_target_properties(zpf_x64_asm PROPERTIES LINKER_LANGUAGE C)
    endif()
    target_sources(zpf_x64_asm PRIVATE "${out}")
  else()
    add_custom_command(OUTPUT "${code}" ${assemble}
      DEPENDS ${inputs} COMMENT "Assembling ${rel}" VERBATIM)
    set(ZPF_ASM_SOURCE "${rel}")
    set(ZPF_ASM_SYMBOL "${symbol}")
    set(ZPF_ASM_CODE "${code}")
    set(wrapper "${dir}/${name}_x86_64.S")
    configure_file("${ZPF_ROOT}/port/build/x64_slice_code.S.in" "${wrapper}" @ONLY)
    set_source_files_properties("${wrapper}" PROPERTIES OBJECT_DEPENDS "${code}")
    target_sources(zpf_obj PRIVATE "${wrapper}")
  endif()
endfunction()
include("${CMAKE_CURRENT_SOURCE_DIR}/build/core_sources.cmake")

# Upstream's file primitives reach paths of any length through the operating
# system's edge: core/upstream/vendor_os.h is forced into exactly these sources, which
# stay as upstream wrote them. The list covers every path call in the compiled
# upstream sources.
set(ZPF_VENDOR_OS_SOURCES
  "${ZPF_VENDOR}/CPP/Windows/FileDir.cpp"
  "${ZPF_VENDOR}/CPP/Windows/FileFind.cpp"
  "${ZPF_VENDOR}/CPP/Windows/FileLink.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/zpf-patched/CPP/Windows/FileIO.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/zpf-patched/CPP/7zip/UI/Common/ArchiveExtractCallback.cpp")
foreach(source IN LISTS ZPF_VENDOR_OS_SOURCES)
  set_property(SOURCE "${source}" APPEND PROPERTY COMPILE_OPTIONS
    "-include;${CMAKE_CURRENT_SOURCE_DIR}/core/upstream/vendor_os.h")
  set_property(SOURCE "${source}" APPEND PROPERTY OBJECT_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/core/upstream/vendor_os.h")
endforeach()

# ponytail: GCC's -Warray-bounds (GCC 16) is a false positive in these two upstream files:
# it flags the branch GCC adds when it speculatively devirtualizes a COM AddRef or Release,
# which inlines another class's method and is guarded by a vtable compare that the object
# never matches (HandlerCont.cpp's CHandlerImgProgress taken for a CLocalProgress, RarHandler.cpp's
# CCopyCoder for a CFilterCoder); -fno-devirtualize-speculatively clears both. Silenced for these
# files alone, on GCC alone. Ceiling: a real out-of-bounds finding there goes unseen on GCC
# (clang still reports it); on each GCC or upstream upgrade, compile them without this and drop it
# once GCC is quiet.
set_property(SOURCE "${ZPF_VENDOR}/CPP/7zip/Archive/HandlerCont.cpp" "${ZPF_VENDOR}/CPP/7zip/Archive/Rar/RarHandler.cpp"
  APPEND PROPERTY COMPILE_OPTIONS "$<$<CXX_COMPILER_ID:GNU>:-Wno-array-bounds>")

if(NOT TARGET zpf_schedule)
  add_library(zpf_schedule STATIC "${ZPF_SCHEDULE_SOURCE}")
  set_target_properties(zpf_schedule PROPERTIES POSITION_INDEPENDENT_CODE ON CXX_STANDARD 17 CXX_VISIBILITY_PRESET hidden)
endif()

# --- version script rendered from the allowlist at build time (deterministic;
# gen_exports_map.sh re-runs when the allowlist or the script changes, and an
# export missing from the list cannot link out, only in).
set(ZPF_EXPORTS "${CMAKE_CURRENT_SOURCE_DIR}/abi/abi_exports.txt")
set(ZPF_EXPORT_MAP "${CMAKE_CURRENT_BINARY_DIR}/zpf_exports.map")
if(APPLE)
  set(ZPF_EXPORT_STYLE macho)
else()
  set(ZPF_EXPORT_STYLE elf)
endif()
add_custom_command(OUTPUT "${ZPF_EXPORT_MAP}"
  COMMAND /bin/bash "${CMAKE_CURRENT_SOURCE_DIR}/build/gen_exports_map.sh"
          "${ZPF_EXPORTS}" "${ZPF_EXPORT_MAP}" "${ZPF_EXPORT_STYLE}"
  DEPENDS "${ZPF_EXPORTS}" "${CMAKE_CURRENT_SOURCE_DIR}/build/gen_exports_map.sh"
  COMMENT "rendering zpf_exports.map from abi_exports.txt"
  VERBATIM)
add_custom_target(zpf_export_map DEPENDS "${ZPF_EXPORT_MAP}")

# --- zpf_engine: shared shell of zpf_obj, seam-enforced.
# The engine links complete: no undefined symbols, no UI objects, no hidden deps.
find_package(Threads REQUIRED)
if(APPLE)
  find_library(ZPF_CORE_FOUNDATION CoreFoundation REQUIRED)
  set(ZPF_HOST_LIBRARIES "${ZPF_CORE_FOUNDATION}")
endif()
# DllExports2 initializes upstream locale conversion. Link it before port
# constructors so our UTF-8 seam policy is established last, before main/dlopen
# returns. Keep the same ordering for direct-object consumers below.
add_library(zpf_engine SHARED)
target_sources(zpf_engine PRIVATE $<TARGET_OBJECTS:zpf_dll_obj> $<TARGET_OBJECTS:zpf_obj>)
add_dependencies(zpf_engine zpf_export_map)
target_link_libraries(zpf_engine PRIVATE Threads::Threads zpf_schedule ${ZPF_HOST_LIBRARIES})
if(TARGET zpf_x64_asm)
  target_link_libraries(zpf_engine PRIVATE zpf_x64_asm)
endif()
if(APPLE)
  # Apple's linker refuses undefined symbols unless told otherwise; it calls
  # an explicit -undefined error deprecated.
  target_link_options(zpf_engine PRIVATE -Wl,-exported_symbols_list,${ZPF_EXPORT_MAP})
else()
  target_link_options(zpf_engine PRIVATE
    -Wl,--version-script=${ZPF_EXPORT_MAP} -Wl,--no-undefined)
endif()
set_property(TARGET zpf_engine APPEND PROPERTY LINK_DEPENDS "${ZPF_EXPORT_MAP}")

# --- applications: link the engine OBJECT files directly (see header note).
# The GUID-defining TU (zpf_dll_obj) is linked into every application (one defining
# TU per static link, per vendor MyInitGuid.h).
function(zpf_link_obj tgt)
  target_sources(${tgt} PRIVATE $<TARGET_OBJECTS:zpf_dll_obj> $<TARGET_OBJECTS:zpf_obj>)
  target_link_libraries(${tgt} PRIVATE Threads::Threads zpf_schedule ${ZPF_HOST_LIBRARIES})
  if(TARGET zpf_x64_asm)
    target_link_libraries(${tgt} PRIVATE zpf_x64_asm)
  endif()
endfunction()

# The applications consume only the object closure; the shared engine is
# built only by the standalone engine project.
if(ZPF_INTERNAL_ENGINE)
  return()
endif()


# Swift is opt-in so the engine-only and Linux builds need no Swift toolchain.
option(ZPF_BUILD_SWIFT_BINDINGS "Build native Swift bindings and ABI consumer" OFF)
if(ZPF_BUILD_SWIFT_BINDINGS)
  add_subdirectory(backends/swift swift)
endif()
