cmake_minimum_required(VERSION 3.16)
# Release entry point: engine objects are linked into the sole shipped executable.
set(ZPF_INTERNAL_ENGINE ON)
include(port/build/macos.cmake)
project(7zpfm C CXX)
# Debug is not optimized; every other build is -O2, over CMake's -O3 for
# Release. The engine sets the same (port/CMakeLists.txt): an optimized engine
# with unoptimized dialog libraries does not link in the Qt client.
add_compile_options("$<$<AND:$<COMPILE_LANGUAGE:C,CXX>,$<NOT:$<CONFIG:Debug>>>:-O2>")
add_subdirectory(port engine EXCLUDE_FROM_ALL)
if(APPLE)
  set(ZPF_ROOT "${CMAKE_CURRENT_SOURCE_DIR}")
  add_subdirectory(port/backends/swift swift)
else()
  # The Linux frontend: Qt (every existing build) or GTK, each in its own
  # build subfolder.
  set(ZPF_LINUX_FRONTEND "qt" CACHE STRING "Linux frontend: qt or gtk")
  set_property(CACHE ZPF_LINUX_FRONTEND PROPERTY STRINGS qt gtk)
  if(NOT ZPF_LINUX_FRONTEND MATCHES "^(qt|gtk)$")
    message(FATAL_ERROR "ZPF_LINUX_FRONTEND=${ZPF_LINUX_FRONTEND}: use qt or gtk")
  endif()
  add_subdirectory(port/backends/${ZPF_LINUX_FRONTEND} ${ZPF_LINUX_FRONTEND} EXCLUDE_FROM_ALL)
  # Keep developer targets out of ALL while building and installing the single application.
  set_property(TARGET zpf_fm_${ZPF_LINUX_FRONTEND} PROPERTY EXCLUDE_FROM_ALL OFF)
  install(SCRIPT "${CMAKE_CURRENT_BINARY_DIR}/${ZPF_LINUX_FRONTEND}/cmake_install.cmake")
endif()
