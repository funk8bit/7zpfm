# Compiler and linker hardening for product code: stack protector, FORTIFY,
# stack-clash protection, CET on x86-64, full RELRO with BIND_NOW and format
# string warnings. Each flag is used only when the toolchain accepts it.
#
# ZPF_HARDENING_COMPILE / ZPF_HARDENING_LINK hold the accepted flags. Call
# zpf_harden_directory() before defining targets to apply them to every
# target in that directory.
# Included by each directory that defines product targets (results are cached).
include(CheckCSourceCompiles)
include(CheckCCompilerFlag)

option(ZPF_HARDENING "Enable compiler and linker hardening" ON)

set(ZPF_HARDENING_COMPILE)
set(ZPF_HARDENING_LINK)
if(ZPF_HARDENING)
  set(flags -fstack-protector-strong -Wformat -Wformat-security)
  # Darwin targets accept but do not implement stack-clash protection.
  if(NOT APPLE)
    list(APPEND flags -fstack-clash-protection)
  endif()
  foreach(flag IN LISTS flags)
    string(MAKE_C_IDENTIFIER "ZPF_HAS${flag}" accepted)
    check_c_compiler_flag("${flag}" ${accepted})
    if(${accepted})
      list(APPEND ZPF_HARDENING_COMPILE "${flag}")
    endif()
  endforeach()

  # Control-flow enforcement (IBT and shadow stack markers) exists on x86-64.
  if(NOT APPLE AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    check_c_compiler_flag(-fcf-protection=full ZPF_HAS_CF_PROTECTION)
    if(ZPF_HAS_CF_PROTECTION)
      list(APPEND ZPF_HARDENING_COMPILE -fcf-protection=full)
    endif()
  endif()

  # FORTIFY level 3 needs glibc 2.34+ and __builtin_dynamic_object_size;
  # other C libraries use level 2. It only acts in optimized builds.
  set(CMAKE_REQUIRED_FLAGS "-O2")
  check_c_source_compiles("
#include <string.h>
#if !defined(__GLIBC__) || __GLIBC__ < 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ < 34)
#error glibc 2.34 or later required
#endif
#if !defined(__has_builtin)
#error no __has_builtin
#elif !__has_builtin(__builtin_dynamic_object_size)
#error no dynamic object size
#endif
int main(void) { return 0; }" ZPF_HAS_FORTIFY_3)
  unset(CMAKE_REQUIRED_FLAGS)
  if(ZPF_HAS_FORTIFY_3)
    set(ZPF_FORTIFY_LEVEL 3)
  else()
    set(ZPF_FORTIFY_LEVEL 2)
  endif()
  list(APPEND ZPF_HARDENING_COMPILE
    "$<$<NOT:$<CONFIG:Debug>>:-U_FORTIFY_SOURCE>"
    "$<$<NOT:$<CONFIG:Debug>>:-D_FORTIFY_SOURCE=${ZPF_FORTIFY_LEVEL}>")

  # ELF: read-only relocations bound at load, and a non-executable stack.
  if(NOT APPLE)
    set(CMAKE_REQUIRED_LINK_OPTIONS "-Wl,-z,relro" "-Wl,-z,now" "-Wl,-z,noexecstack")
    check_c_source_compiles("int main(void) { return 0; }" ZPF_HAS_FULL_RELRO)
    unset(CMAKE_REQUIRED_LINK_OPTIONS)
    if(ZPF_HAS_FULL_RELRO)
      list(APPEND ZPF_HARDENING_LINK "-Wl,-z,relro" "-Wl,-z,now" "-Wl,-z,noexecstack")
    endif()
  endif()
endif()

macro(zpf_harden_directory)
  foreach(flag IN LISTS ZPF_HARDENING_COMPILE)
    add_compile_options("$<$<COMPILE_LANGUAGE:C,CXX>:${flag}>")
  endforeach()
  if(ZPF_HARDENING_LINK)
    add_link_options(${ZPF_HARDENING_LINK})
  endif()
endmacro()
