#!/usr/bin/env python3
"""gen_core_sources.py — derive port/build/core_sources.cmake from the vendored engine closure.

Reads vendor/7zip/CPP/7zip/Bundles/Format7zF/Arc_gcc.mak (the vendor's own engine object list,
as used by both 7z.dll and 7zz), evaluates it for this build's configuration:

  Linux / gcc / non-mingw   -> IS_MINGW, SystemDrive, SYSTEMDRIVE undefined
  multithreaded             -> ST_MODE undefined (full MT_OBJS branch)
  internal codecs           -> Z7_EXTERNAL_CODECS never defined at compile time here
  no external asm           -> USE_ASM undefined (LzmaDec_gcc.mak contributes no objects);
                               CMake conditions add upstream's LZMA decoder assembly
                               (ARM64, x86-64) and x86-64 match finder, as USE_ASM would
  Rar kept (reading only)   -> DISABLE_RAR, DISABLE_RAR_COMPRESS undefined

and maps every $O/Name.o to its real source file under the mirror. Deterministic output:
group headers in ARC_OBJS order, entries sorted within each group, then the Format7zF
DLL-side additions, the non-mingw runtime, the UI/Common POSIX delta (guarded vendor files),
the UI/Agent POSIX delta (guarded vendor files + link closure), the port-owned sources
(zpf_port_source) and the OMITTED record lines for the files that stay out of the list.
A vendor source with a patch under port/patches/ is emitted as zpf_patched_source.

Usage: python3 port/build/gen_core_sources.py   (prints core_sources.cmake on stdout)
"""
import argparse
import os
import re
import sys

DEFINED = set()  # evaluation config: nothing defined (Linux gcc, MT, no asm, Rar kept)

ADDENDA = [
    ("Filesystem comment grammar", ["CPP/7zip/UI/FileManager/TextPairs.cpp"]),
    ("Format7zF DLL-side additions (makefile.gcc AR_OBJS_2 / COMPRESS_OBJS_2)", [
        "CPP/7zip/Archive/ArchiveExports.cpp",
        "CPP/7zip/Archive/DllExports2.cpp",
        "CPP/7zip/Compress/CodecExports.cpp",
    ]),
    ("Non-mingw runtime (makefile.gcc SYS_OBJS, else branch)", [
        "CPP/Common/MyWindows.cpp",
    ]),
]

# The UI/Common delta. `guard` entries are vendor files compiled as-is under the port's own
# compile flags; `omit` entries are non-portable and stay out
# of the list by construction; `reimplement` entries are vendor files left out in favour of a
# port/core/<name>_zpfm.cpp. docs/architecture.md describes how the port adapts upstream files.
UI_COMMON_GUARDED = [
    "CPP/7zip/UI/Common/ArchiveName.cpp",  # patched: the parent folder's name converted as a name
    # link dependencies named by the compiler:
    "CPP/7zip/UI/Common/ExtractingFilePath.cpp",   # Get_Correct_FsFile_Name() for ArchiveName
    "CPP/7zip/Common/MultiOutStream.cpp",          # seekable archive volume output
    "CPP/7zip/Common/FileStreams.cpp",             # COutFileStream vtable for WorkDir; patched

    "CPP/7zip/UI/Common/PropIDUtils.cpp",  # Properties value formatting
    "CPP/7zip/UI/Common/LoadCodecs.cpp",   # CCodecs format table (RegisterArc renamed below)
]
UI_COMMON_OMITTED = [
    "CPP/7zip/UI/Common/WorkDir.cpp",  # portable working-directory policy
    "CPP/7zip/UI/Common/CompressCall2.cpp",   # UI/GUI + HWND orchestration, not a settings/logic unit
    "CPP/7zip/UI/Common/ZipRegistry.cpp",     # registry: HKEY via CPP/Windows/Registry.h
]
# port-owned sources, relative to port/ — the intake for replaced upstream files
PORT_SOURCES = [
    "core/upstream/agent_hooks_zpfm.cpp",
    "core/upstream/ZipRegistry_zpfm.cpp",
    "core/ops/abi_zpfm.cpp",
    "core/upstream/altstream_zpfm.cpp",
    "core/ops/folder_zpfm.cpp",
    "core/upstream/guids_zpfm.cpp",
    "core/upstream/PanelSort_zpfm.cpp",
    "core/models/sort_zpfm.cpp",
    "core/models/kv_file_zpfm.cpp",
    "core/models/settings_zpfm.cpp",
    "core/models/viewsettings_zpfm.cpp",
    "core/upstream/WorkDir_zpfm.cpp",
    "core/ops/io_buffer.cpp",
    "core/ops/benchmark_zpfm.cpp",
    "core/models/compress_zpfm.cpp",
    "core/models/extract_zpfm.cpp",
    "core/models/extract_destination_zpfm.cpp",
    "core/ops/file_parts_zpfm.cpp",
    "core/models/launch_zpfm.cpp",
    "core/ops/mutate_zpfm.cpp",
    "core/models/progress_zpfm.cpp",
    "core/models/replace_zpfm.cpp",
    "core/models/display_zpfm.cpp",
    "core/ops/transfer_zpfm.cpp",
    "core/ops/archive_run_zpfm.cpp",
    "core/ops/checksum_zpfm.cpp",
    "core/ops/extract_run_zpfm.cpp",
    "core/ops/operation_read_zpfm.cpp",
    "core/ops/operation_mutation_zpfm.cpp",
    "core/models/columns_zpfm.cpp",
    "core/models/places_zpfm.cpp",
    "core/models/properties_zpfm.cpp",
    "core/models/metadata_zpfm.cpp",
    "core/models/commands_zpfm.cpp",
    "core/models/command_plan_zpfm.cpp",
    "core/models/extract_plan_zpfm.cpp",
    "core/models/start_plan_zpfm.cpp",
    "core/upstream/register_arc_zpfm.cpp",
    "core/models/naming_zpfm.cpp",
    "core/models/navigation_zpfm.cpp",
    "core/models/operation_text_zpfm.cpp",
    "core/models/transfer_target_zpfm.cpp",
    "core/ops/password_retry_zpfm.cpp",
    "core/ops/scratch_zpfm.cpp",
    "core/ops/external_zpfm.cpp",
    "core/ops/trash_zpfm.cpp",
    "core/upstream/win_resources_zpfm.cpp",
    "core/models/language_zpfm.cpp",
    "core/models/cli_zpfm.cpp",
    "core/models/taskbar_zpfm.cpp",
    "core/models/link_zpfm.cpp",
    "core/models/view_zpfm.cpp",
    "core/models/options_zpfm.cpp",
    "core/models/display_text_zpfm.cpp",
    "core/models/help_zpfm.cpp",
    "core/models/history_zpfm.cpp",
    "core/models/tree_zpfm.cpp",
    "core/os/os_edge_zpfm.cpp",
]
# port-owned sources of the Linux build only: the shared Linux layer
# (port/abi/linux/), which every Linux frontend uses
LINUX_PORT_SOURCES = [
    "core/os/linux_desktop_zpfm.cpp",
    "core/os/linux_dnd_zpfm.cpp",
    "core/os/linux_process_zpfm.cpp",
    "core/os/linux_trash_zpfm.cpp",
]

# UI/Agent has never been built for POSIX upstream. The adaptation record: docs/architecture.md. `guard` entries compile from vendor under the
# port's own flags plus the port/core/upstream/zpf_winshim.h force-include (wired in port/CMakeLists.txt);
# the Agent sources marked `# patched` below compile with patches under port/patches/
# (Win32-only struct members and the like); the icon-resource file compiles against core/upstream/win_resources_zpfm.cpp, patched
# only to contain exceptions in a throw() method.
# AGENT_CLOSURE lists the vendor objects the link with -Wl,--no-undefined demands from outside the
# Agent directory; each is POSIX-buildable per docs/architecture.md.
AGENT_GUARDED = [
    "CPP/7zip/UI/Agent/Agent.cpp",              # patched
    "CPP/7zip/UI/Agent/AgentOut.cpp",           # patched
    "CPP/7zip/UI/Agent/AgentProxy.cpp",         # patched
    "CPP/7zip/UI/Agent/ArchiveFolderOpen.cpp",  # patched; Win32 resource calls: core/upstream/win_resources_zpfm.cpp
    "CPP/7zip/UI/Agent/ArchiveFolder.cpp",
    "CPP/7zip/UI/Agent/ArchiveFolderOut.cpp",   # patched
    "CPP/7zip/UI/Agent/UpdateCallbackAgent.cpp",
]
AGENT_CLOSURE = [
    "CPP/Windows/SystemInfo.cpp",  # existing benchmark link closure
    "CPP/7zip/UI/Common/Bench.cpp",  # patched
    "CPP/7zip/Common/FilePathAutoRename.cpp",
    "CPP/7zip/UI/Common/ArchiveExtractCallback.cpp",  # patched: exceptions in throw() methods
    "CPP/7zip/UI/Common/ArchiveOpenCallback.cpp",
    "CPP/7zip/UI/Common/DefaultName.cpp",
    "CPP/7zip/UI/Common/EnumDirItems.cpp",
    "CPP/7zip/UI/Common/HashCalc.cpp",  # patched
    "CPP/7zip/UI/Common/OpenArchive.cpp",  # patched
    "CPP/7zip/UI/Common/SetProperties.cpp",
    "CPP/7zip/UI/Common/SortUtils.cpp",
    "CPP/7zip/UI/Common/UpdateAction.cpp",
    "CPP/7zip/UI/Common/UpdateProduce.cpp",
    "CPP/7zip/UI/Common/UpdateCallback.cpp",  # patched
    "CPP/7zip/UI/Common/UpdatePair.cpp",
    "CPP/Windows/ErrorMsg.cpp",
    "CPP/Windows/FileLink.cpp",
]
AGENT_OMITTED = [
    "CPP/Windows/ResourceString.cpp",            # hard Win32; core/upstream/win_resources_zpfm.cpp stands in
    "CPP/7zip/UI/FileManager/PanelSort.cpp",     # whole FM panel; only its name-compare symbol is referenced
]

def patched_sources(root):
    """Vendor paths that have an exact-context patch under port/patches/."""
    base = os.path.join(root, "port", "patches")
    found = set()
    for directory, _, files in os.walk(base):
        for name in files:
            if name.endswith(".patch"):
                path = os.path.relpath(os.path.join(directory, name), base)
                found.add(path[:-len(".patch")].replace(os.sep, "/"))
    return found


# Per-source compile definitions on unchanged vendor files. Upstream never links
# LoadCodecs.cpp and ArchiveExports.cpp together; each defines RegisterArc(), so each is
# compiled with its own name and core/upstream/register_arc_zpfm.cpp feeds both tables.
SOURCE_DEFINITIONS = {
    "CPP/7zip/Archive/ArchiveExports.cpp": "RegisterArc=ZPF_AE_RegisterArc",
    "CPP/7zip/UI/Common/LoadCodecs.cpp": "RegisterArc=ZPF_LC_RegisterArc",
}

SRC_ROOTS = [
    "C",
    "CPP/Common",
    "CPP/Windows",
    "CPP/7zip/Common",
    "CPP/7zip/Archive",
    "CPP/7zip/Compress",
    "CPP/7zip/Crypto",
]

VAR_ASSIGN = re.compile(r"^([A-Za-z0-9_]+)\s*(\+?)\s*=(.*)$")
COND = re.compile(r"^(ifdef|ifndef|else|endif)\s*(\S*)\s*$")
OBJ_LINE = re.compile(r"^\$O/([A-Za-z0-9_]+)\.o\s*\\?$")


def parse_makefile(path):
    """Return {var: [obj names]} for the evaluated configuration."""
    vars_ = {}
    stack = []  # per open conditional: tuple(taken_parent, own_taken, seen_else)
    pending = None  # [var, append, [obj names], expecting_continuation]

    def active():
        return all(f[1] for f in stack)

    def store(var, append, objs):
        if append:
            vars_.setdefault(var, [])
            vars_[var].extend(objs)
        else:
            vars_[var] = objs

    with open(path) as fh:
        for raw in fh:
            line = raw.rstrip("\n")
            cont = line.rstrip().endswith("\\")
            s = line.strip()

            if pending is not None and pending[3]:
                m = OBJ_LINE.match(s)
                if m:
                    pending[2].append(m.group(1))
                if not cont or s == "":
                    # upstream style: blocks end on a blank line (even after a trailing backslash)
                    store(pending[0], pending[1], pending[2])
                    pending = None
                continue

            if not s or s.startswith("#"):
                continue
            m = COND.match(s)
            if m:
                kw, name = m.group(1), m.group(2)
                parent = active()
                if kw == "ifdef":
                    stack.append((parent, parent and (name in DEFINED), False))
                elif kw == "ifndef":
                    stack.append((parent, parent and (name not in DEFINED), False))
                elif kw == "else":
                    if stack:
                        p, own, seen = stack[-1]
                        stack[-1] = (p, p and (not own) and not seen, True)
                elif kw == "endif" and stack:
                    stack.pop()
                continue
            if s.startswith("include "):
                continue  # LzmaDec_gcc.mak: USE_ASM off -> contributes no objects
            m = VAR_ASSIGN.match(s)
            if m:
                var, append, val = m.group(1), m.group(2) == "+", m.group(3).strip()
                if active():
                    if cont:
                        pending = [var, append, [], True]
                    elif val:
                        vars_[var] = [t for t in val.split() if OBJ_LINE.match(t)] \
                            if val.startswith("$O") else []
                        store(var, append, vars_[var])
                    else:
                        store(var, append, [])
                continue
    return vars_


def group_order(path):
    """Group variable names as listed inside the ARC_OBJS block, in file order."""
    groups = []
    in_arc = False
    with open(path) as fh:
        for raw in fh:
            s = raw.strip()
            if s.startswith("ARC_OBJS"):
                in_arc = True
                continue
            if in_arc:
                m = re.match(r"^\$\(([A-Za-z0-9_]+)\)\s*\\?$", s)
                if m:
                    groups.append(m.group(1))
                    if not s.endswith("\\"):
                        break
    return groups


def build_index(vendor):
    """Map object name -> set of vendor-relative paths; ambiguity only fatal at lookup."""
    index = {}
    for root in SRC_ROOTS:
        base = os.path.join(vendor, root)
        for dirpath, _dirs, files in os.walk(base):
            for fname in files:
                stem, ext = os.path.splitext(fname)
                if ext in (".c", ".cpp"):
                    rel = os.path.relpath(os.path.join(dirpath, fname), vendor)
                    if "/Util/" in rel or rel.startswith("C/Util"):
                        continue  # standalone utility programs, not engine closure
                    index.setdefault(stem, set()).add(rel)
    return index


def lookup(index, obj, group):
    hits = index.get(obj, set())
    if len(hits) != 1:
        sys.exit(f"gen_core_sources: object {obj!r} (group {group}) maps to "
                 f"{len(hits)} sources: {sorted(hits)}")
    return next(iter(hits))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--vendor", default=None)
    args = ap.parse_args()
    here = os.path.dirname(os.path.abspath(__file__))
    root = os.path.abspath(os.path.join(here, "..", ".."))
    vendor = os.path.abspath(args.vendor or os.path.join(root, "vendor", "7zip"))
    mak = os.path.join(vendor, "CPP", "7zip", "Bundles", "Format7zF", "Arc_gcc.mak")

    vars_ = parse_makefile(mak)
    index = build_index(vendor)

    groups = []  # (group name, [vendor-relative paths])
    seen = set()
    for group in group_order(mak):
        srcs = []
        for obj in vars_.get(group, []):
            src = lookup(index, obj, group)
            if src in seen:
                continue
            seen.add(src)
            srcs.append(src)
        if srcs:
            groups.append((group, sorted(srcs)))

    for name, paths in ADDENDA:
        for p in paths:
            if not os.path.isfile(os.path.join(vendor, p)):
                sys.exit(f"gen_core_sources: addendum missing: {p}")
            if p in seen:
                sys.exit(f"gen_core_sources: addendum duplicates closure entry: {p}")
            seen.add(p)
        groups.append((name, sorted(paths)))

    for p in UI_COMMON_OMITTED + AGENT_OMITTED:
        if not os.path.isfile(os.path.join(vendor, p)):
            sys.exit(f"gen_core_sources: omitted delta file not in vendor: {p}")
    for p in UI_COMMON_GUARDED + AGENT_GUARDED + AGENT_CLOSURE:
        if not os.path.isfile(os.path.join(vendor, p)):
            sys.exit(f"gen_core_sources: guarded delta file not in vendor: {p}")
        if p in seen:
            sys.exit(f"gen_core_sources: guarded delta duplicates closure entry: {p}")
        seen.add(p)
    groups.append(("UI/Common POSIX delta - guarded vendor sources", sorted(UI_COMMON_GUARDED)))
    groups.append(("UI/Agent POSIX delta - guarded vendor sources",
                   sorted(AGENT_GUARDED + AGENT_CLOSURE)))

    port_dir = os.path.join(root, "port")
    for p in PORT_SOURCES + LINUX_PORT_SOURCES:
        if not os.path.isfile(os.path.join(port_dir, p)):
            sys.exit(f"gen_core_sources: port source missing: port/{p}")

    patched = patched_sources(root)
    unlisted = patched - seen
    if unlisted:
        sys.exit(f"gen_core_sources: patches for sources outside the list: {sorted(unlisted)}")

    total = sum(len(s) for _, s in groups)
    print("# core_sources.cmake - the only place that decides what compiles.")
    print("# Generated by port/build/gen_core_sources.py from the vendored engine closure")
    print("#   CPP/7zip/Bundles/Format7zF/Arc_gcc.mak, evaluated for:")
    print("#   linux / gcc / non-mingw / multithread (ST_MODE off) / no USE_ASM / Rar kept (reading only).")
    print("# USE_ASM's LZMA decoder (ARM64, x86-64) and x86-64 match finder are CMake conditions.")
    print("# Built WITHOUT -DZ7_EXTERNAL_CODECS: codecs link in, the 7zz way.")
    print(f"# Total vendor sources: {total}. Regenerate: python3 port/build/gen_core_sources.py")
    print("")
    print("if(NOT ZPF_DIALOG_ONLY)")
    for name, srcs in groups:
        print(f"# ---- {name} ({len(srcs)}) ----")
        for s in srcs:
            if s in patched:
                print(f"zpf_patched_source({s})")
            elif s == "C/Alloc.c":
                print("# OMITTED C/Alloc.c — unchanged ordinary allocators included by hugetlb adapter.")
                print("zpf_port_source(core/upstream/Alloc_zpfm.c)")
            elif s == "C/Threads.c":
                print("zpf_port_source(core/upstream/Threads_zpfm.cpp)")
                print("# OMITTED C/Threads.c — included unchanged by the scheduling adapter.")
            elif s == "C/LzFindOpt.c":
                print('if(ZPF_USE_X64_ASM)')
                print('  zpf_x64_asm_source(Asm/x86/LzFindOpt.asm GetMatchesSpecN_2)')
                print('endif()')
                print('if(NOT ZPF_X64_ASM_MODE STREQUAL "elf")')
                print(f'  zpf_source({s})')
                print('endif()')
                print('if(ZPF_X64_ASM_MODE STREQUAL "slice")')
                print('  # Other slices keep the C match finder; the x86_64 slice renames its copy.')
                print(f'  zpf_slice_definition(x86_64 {s} GetMatchesSpecN_2=zpf_unused_GetMatchesSpecN_2)')
                print('endif()')
            else:
                print(f"zpf_source({s})")
                if s in SOURCE_DEFINITIONS:
                    print(f'set_property(SOURCE "${{ZPF_VENDOR}}/{s}" APPEND PROPERTY')
                    print(f'  COMPILE_DEFINITIONS {SOURCE_DEFINITIONS[s]})')
                if s == "C/LzmaDec.c":
                    print('# Match upstream LzmaDec_gcc.mak/7zip_gcc.mak; keep the C fallback elsewhere.')
                    print('if(ZPF_USE_ARM64_LZMA_ASM)')
                    print('  zpf_port_source(core/upstream/LzmaDecOpt_arm64.S)')
                    print('  zpf_slice_definition(arm64 C/LzmaDec.c Z7_LZMA_DEC_OPT)')
                    print('endif()')
                    print('if(ZPF_USE_X64_ASM)')
                    print('  zpf_x64_asm_source(Asm/x86/LzmaDecOpt.asm LzmaDec_DecodeReal_3)')
                    print('  zpf_slice_definition(x86_64 C/LzmaDec.c Z7_LZMA_DEC_OPT)')
                    print('endif()')
        print("")

    print(f"# ---- port-owned sources ({len(PORT_SOURCES)}) - port code lives only under port/ ----")
    print("# Shims, hook files and replacements for upstream files that cannot compile here;")
    print("# docs/architecture.md describes how the port adapts upstream files.")
    for p in sorted(PORT_SOURCES):
        print(f"zpf_port_source({p})")
    print("")
    print(f"# ---- port-owned sources of the Linux build ({len(LINUX_PORT_SOURCES)}) - the shared Linux layer ----")
    print('if(CMAKE_SYSTEM_NAME STREQUAL "Linux")')
    for p in sorted(LINUX_PORT_SOURCES):
        print(f"  zpf_port_source({p})")
    print("endif()")
    print("")

    print("endif()")
    # The dialog models' production translation units, by name.
    for name, source in [("COMPRESS", "models/compress"), ("HELP", "models/help"),
                         ("EXTRACT", "models/extract"), ("REPLACE", "models/replace"),
                         ("PROGRESS", "models/progress"), ("SCHEDULE", "ops/operation_schedule"),
                         ("LANGUAGE", "models/language"), ("HISTORY", "models/history")]:
        print(f'set(ZPF_{name}_SOURCE "${{CMAKE_CURRENT_LIST_DIR}}/../core/{source}_zpfm.cpp")')
    print("# ---- omitted from this list on purpose (never add back without a reviewed change) ----")
    for p in sorted(UI_COMMON_OMITTED + AGENT_OMITTED):
        print(f"# OMITTED {p}")


if __name__ == "__main__":
    main()
