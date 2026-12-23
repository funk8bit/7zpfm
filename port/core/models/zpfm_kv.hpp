// zpfm_kv.hpp — the port's own key/value settings backend.
//
// Port-owned (port code lives under port/). Internal to the core: this header is never
// included from port/abi/ and no type declared here crosses the flat-C boundary.
//
// Why it exists: upstream settings live in the Windows registry (`UI/Common/ZipRegistry.cpp`,
// `CPP/Windows/Registry.cpp`, hard Win32). The port needs the same settings with the same
// defaults on a platform with no registry, and it needs to be honest about where the bytes are —
// never a no-op that lies.
//
// Store format v2: # zpf-kv-2 followed by hex(key)=hex(value) lines, lossless
// for NUL-free text including newlines. Legacy unescaped files remain readable.
// As upstream keeps each registry value it can read, a line that cannot be read
// is left out and the rest is used (State() reports it).
// Names retain spelling and compare Unicode case-insensitively using C.UTF-8
// (where the C library has no such locale, by their ASCII letters alone);
// schema paths use '/'. Values: decimal integers, true/false, UTF-8 strings.
// The typed seam stores opaque bytes as blob:<hex>, including registry UTF-16LE
// string-list blobs. Defaults belong to consumers, not storage.
//
// Location, first match wins: the path given to Set_Path() (tests), $ZPF_KV_FILE, then
// $XDG_CONFIG_HOME/7zpfm/7zpfm.conf, then $HOME/.config/7zpfm/7zpfm.conf. The parent directory is
// created on Flush(); the file is replaced via a temp file + rename so a crash cannot truncate it.
//
// The file is read at the first access. One that could not be read is read again at the next
// access, and is never written until it has been read in full; another version's format is
// refused for the rest of the process. Failures are errno values: negative when the store could
// not be read (kOtherVersion for another version's format), positive when a write failed.
// Result() gives the ABI result for one.

#ifndef ZIP7_INC_ZPFM_KV_HPP
#define ZIP7_INC_ZPFM_KV_HPP

#include <cstdint>
#include <vector>
#include "../../../vendor/7zip/CPP/Common/MyTypes.h"
#include "../../../vendor/7zip/CPP/Common/MyString.h"

namespace NZpfm {
namespace NKv {

// A store another version wrote: a failure that is no errno, so that a filesystem's own ENOTSUP is
// not taken for it.
const int kOtherVersion = -0x10000;

// Must be called before the first access if the default location is not wanted.
void Set_Path(const FString &path);
// Effective store path, for diagnostics / UI ("where are my settings").
void Path(FString &dest);

// Getters return false when the key is absent or its value does not parse; the destination is
// untouched in that case, so callers keep their documented defaults.
bool Get_UInt32(const char *key, UInt32 &dest);
bool Get_Bool(const char *key, bool &dest);
bool Get_String(const char *key, UString &dest);

void Set_UInt32(const char *key, UInt32 value);
void Set_Bool(const char *key, bool value);
void Set_String(const char *key, const UString &value);

// Writes every pending Set_* (merged over what was read) back to the store path.
bool Flush();
// Strict reads: 0 found, 1 absent, or a failure. Atomic write: 0, or a failure (the store is
// then as it was). A value equal to the one saved writes nothing; one equal to a pending Set_*
// is written, and every write, deletion or reset that reaches the file saves the pending values.
int Read_String(const char *key, AString &value);
int Write_String(const char *key, const AString &value);
// 0 or a failure. Delete absent is successful.
int Delete(const char *key, bool recursive);
int Names(const char *key, std::vector<AString> &names);
// Scope 1 = local to this user's machine; 2 = portable preference. Unknown = local.
int Scope(const char *key);
// 1 local, 2 shared, 3 all; atomic deletion, same errors as Delete. All replaces a store that
// cannot be read, or another version's, with an empty one.
int Reset(int scope);
// What the last load of the store found (a write does not change it, so a save during startup
// does not hide it). 0: read in full, or absent. 1: corrupted: lines that could not be read were
// left out, the rest is in use, and the next write drops them. -errno: nothing could be read
// (kOtherVersion for another version's format); reads fail and writes are refused, so the file is
// never overwritten, until a later access reads it.
int State();
// 0 when the store can be written: its folder, or the nearest folder above it that exists, takes
// new files; else the errno that refuses it (EACCES, EROFS, ENOTDIR...).
int Writable();
// The ABI result (zpfm.h) for a failure above.
int64_t Result(int failure);
// For a reader that keeps its default, as upstream's registry reads do: a store that cannot be
// read gives DATA, as a value that cannot be read does. No memory or no descriptor free keeps its
// own reason, as it ends what is being done.
int64_t DefaultResult(int64_t result);

} // namespace NKv
} // namespace NZpfm

#endif
