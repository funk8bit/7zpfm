// ZPF: upstream calls the system with whole paths, which fail at PATH_MAX.
// Upstream's file primitives at any depth. CPP/Windows/FileDir.cpp,
// FileFind.cpp, FileIO.cpp, FileLink.cpp and CPP/7zip/UI/Common/
// ArchiveExtractCallback.cpp call the system with whole paths, which it
// refuses at PATH_MAX bytes or more; upstream's Windows build retries the same
// calls with super paths. This header is forced into exactly those sources
// (port/CMakeLists.txt, ZPF_VENDOR_OS_SOURCES), which stay as upstream wrote
// them, and makes each of their path calls through the operating system's
// edge (os_edge.hpp, zpf::os::sys), which reaches a path of any length and
// otherwise calls the system as they did. Upstream's FString is the system's
// bytes already: nothing is converted. The vendor_os_check test fails on a
// path call in a compiled upstream source that this header does not route.
#pragma once
#ifdef __cplusplus
#include "../os/os_edge.hpp"
// Every header the five sources read after this one that holds one of the
// names routed below (as a function, a member or a qualified call), read
// first, so that only the sources' own calls are routed: include guards keep
// the headers from being read again. A header missing here fails the build
// where it is read, naming the call it holds.
#include "../os/native_io.hpp"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <deque>
#include <forward_list>
#include <fstream>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include <stdio.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <unistd.h>
#include <utime.h>

#define open(...) zpf::os::sys::open(__VA_ARGS__)
#define stat(path, st) zpf::os::sys::stat(path, st)
#define lstat(path, st) zpf::os::sys::lstat(path, st)
#define fstatat(dir, name, st, flags) zpf::os::sys::fstatat(dir, name, st, flags)
#define mkdir(path, mode) zpf::os::sys::mkdir(path, mode)
#define rmdir(path) zpf::os::sys::rmdir(path)
#define unlink(path) zpf::os::sys::unlink(path)
#define rename(from, to) zpf::os::sys::rename(from, to)
#define remove(path) zpf::os::sys::remove(path)
#define chmod(path, mode) zpf::os::sys::chmod(path, mode)
#define fchmodat(dir, name, mode, flags) zpf::os::sys::fchmodat(dir, name, mode, flags)
#define chown(path, owner, group) zpf::os::sys::chown(path, owner, group)
#define lchown(path, owner, group) zpf::os::sys::lchown(path, owner, group)
#define link(from, to) zpf::os::sys::link(from, to)
#define symlink(target, path) zpf::os::sys::symlink(target, path)
#define readlink(path, buffer, size) zpf::os::sys::readlink(path, buffer, size)
#define utime(path, times) zpf::os::sys::utime(path, times)
#define utimensat(dir, name, times, flags) zpf::os::sys::utimensat(dir, name, times, flags)
#define opendir(path) zpf::os::sys::opendir(path)
#define chdir(path) zpf::os::sys::chdir(path)
#endif
