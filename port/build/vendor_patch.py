#!/usr/bin/env python3
"""Apply, check and refresh the exact-context patches under port/patches/.

vendor/7zip/ is never edited. Where an upstream file needs code changes, the
changes live in port/patches/<vendor path>.patch and the build compiles a
patched copy. A patch is a header followed by one unified diff:

    # Upstream: CPP/7zip/UI/Agent/AgentOut.cpp
    # Base-SHA256: <SHA-256 of the unchanged vendor file>
    # Hunk 1: <why this hunk is needed>
    # Hunk 2: <why this hunk is needed>
    --- a/CPP/7zip/UI/Agent/AgentOut.cpp
    +++ b/CPP/7zip/UI/Agent/AgentOut.cpp
    @@ -420,7 +420,13 @@
    ...

Hunks apply at their recorded line with exact context: no offset, no fuzz.
A patch fails when its vendor file no longer matches the pinned base, even if
the hunks would still apply, so every upstream upgrade reviews each patch.

Usage:
  vendor_patch.py apply ROOT PATCH OUTPUT [VENDOR]
      Write the patched copy (build step). OUTPUT is rewritten only when its
      content changes. VENDOR defaults to ROOT/vendor/7zip (CMake ZPF_VENDOR).
  vendor_patch.py check ROOT
      Every patch applies to its pinned base, has a reason for each hunk, is
      in canonical form, and is listed in port/build/core_sources.cmake.
  vendor_patch.py refresh ROOT PATCH EDITED
      Regenerate PATCH from an edited copy of the current vendor file and pin
      that file's SHA-256. Existing hunk reasons are kept by position; new
      hunks get a "TODO" reason that check rejects until it is written.

ROOT is the source root containing vendor/7zip and port/patches.
"""
import difflib
import hashlib
import os
from pathlib import Path
import re
import sys
import tempfile

CONTEXT = 3
HUNK = re.compile(r'@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@$')


class PatchError(Exception):
    pass


def read_lines(path):
    """Byte-preserving lines of an LF, newline-terminated text file."""
    data = path.read_bytes()
    if b'\r' in data:
        raise PatchError(f'{path}: carriage returns are not supported')
    if data and not data.endswith(b'\n'):
        raise PatchError(f'{path}: no newline at end of file')
    return data.decode('latin-1').splitlines(keepends=True)


def vendor_path(root, patch):
    relative = patch.resolve().relative_to((root / 'port' / 'patches').resolve()).as_posix()
    if not relative.endswith('.patch'):
        raise PatchError(f'{patch}: patch names end in .patch')
    return relative[:-len('.patch')]


def parse(root, patch):
    """Return (upstream path, base hash, reasons, header lines, hunks)."""
    lines = read_lines(patch)
    header = []
    while lines and lines[0].startswith('#'):
        header.append(lines.pop(0))
    fields = {}
    reasons = {}
    for line in header:
        match = re.match(r'# (Upstream|Base-SHA256|Hunk (\d+)): (.*\S)\s*$', line)
        if not match:
            continue
        if match.group(2):
            reasons[int(match.group(2))] = match.group(3)
        else:
            fields[match.group(1)] = match.group(3)
    rel = vendor_path(root, patch)
    if fields.get('Upstream') != rel:
        raise PatchError(f'{patch}: "# Upstream: {rel}" header missing or different')
    if not re.fullmatch(r'[0-9a-f]{64}', fields.get('Base-SHA256', '')):
        raise PatchError(f'{patch}: "# Base-SHA256:" header missing')
    if lines[:2] != [f'--- a/{rel}\n', f'+++ b/{rel}\n']:
        raise PatchError(f'{patch}: expected "--- a/{rel}" and "+++ b/{rel}" after the header')
    hunks = []
    index = 2
    while index < len(lines):
        match = HUNK.match(lines[index].rstrip('\n'))
        if not match:
            raise PatchError(f'{patch}:{index + len(header) + 1}: expected a hunk header')
        old_start, old_count = int(match.group(1)), int(match.group(2) or 1)
        new_count = int(match.group(4) or 1)
        index += 1
        old, new = [], []
        while index < len(lines) and not lines[index].startswith('@@'):
            line = lines[index]
            tag, text = line[0], line[1:]
            if tag not in ' -+':
                raise PatchError(f'{patch}:{index + len(header) + 1}: unexpected line in hunk')
            if tag != '+':
                old.append(text)
            if tag != '-':
                new.append(text)
            index += 1
        if (len(old), len(new)) != (old_count, new_count):
            raise PatchError(f'{patch}: hunk at line {old_start} does not match its line counts')
        hunks.append((old_start, old, new))
    if not hunks:
        raise PatchError(f'{patch}: no hunks')
    if sorted(reasons) != list(range(1, len(hunks) + 1)):
        raise PatchError(f'{patch}: needs "# Hunk N: reason" for each of its {len(hunks)} hunks')
    return rel, fields['Base-SHA256'], reasons, header, hunks


def apply(root, patch, vendor=None):
    rel, base, _, _, hunks = parse(root, patch)
    source = (vendor or root / 'vendor' / '7zip') / rel
    actual = hashlib.sha256(source.read_bytes()).hexdigest()
    if actual != base:
        raise PatchError(f'{patch}: {source} is not the pinned base ({actual}); '
                         'review the upstream diff, re-apply the changes and refresh the patch')
    lines = read_lines(source)
    result = []
    position = 0
    for old_start, old, new in hunks:
        start = old_start - 1 if old else old_start
        if start < position:
            raise PatchError(f'{patch}: hunks overlap or are out of order at line {old_start}')
        if lines[start:start + len(old)] != old:
            raise PatchError(f'{patch}: hunk at line {old_start} does not match {source} exactly')
        result += lines[position:start] + new
        position = start + len(old)
    result += lines[position:]
    return rel, lines, result


def diff(rel, before, after):
    return list(difflib.unified_diff(before, after, f'a/{rel}', f'b/{rel}', n=CONTEXT, lineterm='\n'))


def write_if_changed(path, text):
    data = text.encode('latin-1')
    if path.exists() and path.read_bytes() == data:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    # A unique temporary name: build rules for two targets may write the same output.
    temporary_name = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, prefix=path.name + '.', delete=False) as temporary:
            temporary_name = temporary.name
            temporary.write(data)
        # Ordinary file mode under the umask, not the temporary file's 0600.
        mask = os.umask(0)
        os.umask(mask)
        os.chmod(temporary_name, 0o666 & ~mask)
        os.replace(temporary_name, path)
        temporary_name = None
    finally:
        if temporary_name is not None:
            try:
                os.unlink(temporary_name)
            except FileNotFoundError:
                pass


def command_apply(root, patch, output, vendor=None):
    _, _, result = apply(root, patch, vendor)
    write_if_changed(output, ''.join(result))


def command_check(root):
    patches = sorted((root / 'port' / 'patches').rglob('*.patch'))
    sources = (root / 'port' / 'build' / 'core_sources.cmake').read_text(encoding='utf-8')
    listed = set(re.findall(r'^zpf_patched_source\(([^)]+)\)', sources, re.M))
    problems = []
    for patch in patches:
        try:
            rel, before, after = apply(root, patch)
            _, _, reasons, _, _ = parse(root, patch)
            if any(reason.upper().startswith('TODO') for reason in reasons.values()):
                problems.append(f'{patch}: a hunk reason is still TODO')
            body = read_lines(patch)
            body = body[next(i for i, line in enumerate(body) if line.startswith('--- ')):]
            if body != diff(rel, before, after):
                problems.append(f'{patch}: not in canonical form; run refresh')
            if rel not in listed:
                problems.append(f'{patch}: not listed as zpf_patched_source({rel})')
            listed.discard(rel)
        except (PatchError, OSError) as error:
            problems.append(str(error))
    for rel in sorted(listed):
        problems.append(f'core_sources.cmake: zpf_patched_source({rel}) has no patch')
    if problems:
        print('vendor patch problems:\n  ' + '\n  '.join(problems))
        return 1
    print(f'{len(patches)} vendor patches apply exactly to their pinned bases')
    return 0


def command_refresh(root, patch, edited):
    rel = vendor_path(root, patch)
    source = root / 'vendor' / '7zip' / rel
    before = read_lines(source)
    after = read_lines(edited)
    body = diff(rel, before, after)
    if not body:
        raise PatchError(f'{edited}: no changes from vendor/7zip/{rel}')
    count = sum(line.startswith('@@') for line in body)
    reasons = {}
    if patch.exists():
        try:
            reasons = parse(root, patch)[2]
        except PatchError:
            for line in read_lines(patch):
                match = re.match(r'# Hunk (\d+): (.*\S)', line)
                if match:
                    reasons[int(match.group(1))] = match.group(2)
    header = [f'# Upstream: {rel}\n',
              f'# Base-SHA256: {hashlib.sha256(source.read_bytes()).hexdigest()}\n']
    header += [f'# Hunk {n}: {reasons.get(n, "TODO")}\n' for n in range(1, count + 1)]
    write_if_changed(patch, ''.join(header + body))
    if count != len(reasons):
        print(f'{patch}: {count} hunks (was {len(reasons)}); review the hunk reasons')


def main(argv):
    if len(argv) < 2 or argv[0] not in ('apply', 'check', 'refresh'):
        print(__doc__.strip().split('Usage:')[1].split('ROOT is')[0], file=sys.stderr)
        return 2
    root = Path(argv[1]).resolve()
    try:
        if argv[0] == 'apply' and len(argv) in (4, 5):
            command_apply(root, Path(argv[2]), Path(argv[3]), Path(argv[4]).resolve() if len(argv) == 5 else None)
        elif argv[0] == 'check' and len(argv) == 2:
            return command_check(root)
        elif argv[0] == 'refresh' and len(argv) == 4:
            command_refresh(root, Path(argv[2]), Path(argv[3]))
        else:
            print('wrong number of arguments', file=sys.stderr)
            return 2
    except PatchError as error:
        print(f'vendor_patch.py: {error}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
