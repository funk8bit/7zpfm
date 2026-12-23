#!/usr/bin/env python3
"""Compile explicit macOS Swift slices, then combine them into one Mach-O output."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import sys

# A compiler diagnostic's warning line (a linker's "ld: warning:" names no line).
WARNING = re.compile(rb'^[^\s:][^:\n]*:\d+(?::\d+)?: warning: ', re.M)


def swiftc(command):
    """Runs swiftc. Under -warnings-as-errors a warning it prints fails the command too: swiftc
    leaves as a warning, exiting 0, an error it downgrades (an actor-isolated reference from a
    nonisolated local function, actor_isolated_non_self_reference, in Swift 6.4), which the flag
    does not raise."""
    done = subprocess.run(command, stderr=subprocess.PIPE)
    sys.stderr.buffer.write(done.stderr)
    sys.stderr.flush()
    if done.returncode:
        raise subprocess.CalledProcessError(done.returncode, command)
    warnings = WARNING.findall(done.stderr)
    if warnings and '-warnings-as-errors' in command:
        sys.exit(f'swift_compile.py: swiftc printed {len(warnings)} warning(s) above under '
                 '-warnings-as-errors: a Swift warning fails the build')


def minimum(requested):
    floor = (11, 0)
    version = tuple(map(int, requested.split('.')))
    return '.'.join(map(str, max(version, floor)))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--compiler', required=True)
    parser.add_argument('--architectures', required=True)
    parser.add_argument('--deployment-target', required=True)
    parser.add_argument('--sdk', required=True)
    parser.add_argument('arguments', nargs=argparse.REMAINDER)
    args = parser.parse_args()
    flags = args.arguments[1:] if args.arguments[:1] == ['--'] else args.arguments
    architectures = args.architectures.split(',')
    if not architectures or len(set(architectures)) != len(architectures) or set(architectures) - {'arm64', 'x86_64'}:
        parser.error('architectures must be arm64 and/or x86_64, without duplicates')
    output_index = flags.index('-o') + 1
    output = Path(flags[output_index])
    slices = []
    for architecture in architectures:
        command = flags.copy()
        target = f'{architecture}-apple-macos{minimum(args.deployment_target)}'
        slice_output = output.parent / 'slices' / architecture / output.name
        slice_output.parent.mkdir(parents=True, exist_ok=True)
        command[output_index] = str(slice_output)
        if '-emit-module-path' in command:
            index = command.index('-emit-module-path') + 1
            module = Path(command[index])
            module.mkdir(parents=True, exist_ok=True)
            command[index] = str(module / f'{architecture}-apple-macos.swiftmodule')
        if '-module-cache-path' in command:
            index = command.index('-module-cache-path') + 1
            command[index] = str(Path(command[index]) / architecture)
        if '-emit-object' not in command:
            # The system runtime remains first; pre-12 macOS uses the bundled
            # Swift concurrency compatibility runtime when it is absent there.
            command += ['-Xlinker', '-rpath', '-Xlinker', '@executable_path/../Frameworks']
        compiler = [args.compiler, '-sdk', args.sdk, '-target', target]
        if '-emit-object' in command and '-num-threads' in command:
            # Whole-module code generation on several threads writes one
            # object per source, named by an output file map; ld -r joins
            # them into the one object the program's link takes.
            # ponytail: each object is named by its source's file name, so two
            # sources with one name are refused; name objects by position to
            # lift it.
            sources = [item for item in command if item.endswith('.swift')]
            stems = {}
            for source in sources:
                other = stems.setdefault(Path(source).stem, source)
                if other != source:
                    parser.error(f'-num-threads writes one object per source file name: '
                                 f'{other} and {source} share the name {Path(source).stem}')
            parts = slice_output.parent / f'{output.name}.parts'
            objects = [str(parts / f'{Path(source).stem}.o') for source in sources]
            outputs = parts / 'outputs.json'
            try:
                parts.mkdir(exist_ok=True)
                outputs.write_text(json.dumps({s: {'object': o} for s, o in zip(sources, objects)}))
            except OSError as error:
                sys.exit(f'swift_compile.py: cannot write {error.filename or outputs}: {error.strerror or error}')
            del command[output_index - 1:output_index + 1]
            swiftc([*compiler, *command, '-output-file-map', str(outputs)])
            subprocess.run(['xcrun', 'ld', '-r', '-arch', architecture, *objects, '-o', str(slice_output)],
                           check=True)
        else:
            swiftc([*compiler, *command])
        slices.append(str(slice_output))
    # lipo also accepts one slice and preserves its Mach-O architecture.
    subprocess.run(['xcrun', 'lipo', '-create', *slices, '-output', str(output)], check=True)


if __name__ == '__main__':
    try:
        main()
    except subprocess.CalledProcessError as error:
        sys.exit(error.returncode)
