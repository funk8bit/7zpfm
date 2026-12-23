#!/usr/bin/env python3
"""Check release packages for what a Mac or the packer's account adds to them.

Fails on ._ sidecar files, __MACOSX and .DS_Store entries, Apple's extended
attributes in a tar, and tar entries owned by the account that runs this. Reads
.tar.gz, .zip and, on macOS, .dmg files; changes nothing.
"""
import argparse
import getpass
from pathlib import Path
import subprocess
import sys
import tarfile
import tempfile
import zipfile


def stray(name):
    return any(part.startswith('._') or part in ('__MACOSX', '.DS_Store') for part in name.split('/'))


def check_tar(path):
    account = getpass.getuser()
    with tarfile.open(path, 'r:gz') as archive:
        for entry in archive:
            if stray(entry.name):
                yield 'stray file', entry.name
            if any('com.apple.' in key for key in entry.pax_headers):
                yield "Apple's extended attributes", entry.name
            if account != 'root' and account in (entry.uname, entry.gname):
                yield f'owned by the account {account}', entry.name


def check_zip(path):
    with zipfile.ZipFile(path) as archive:
        for name in archive.namelist():
            if stray(name):
                yield 'stray file', name


def check_dmg(path):
    if sys.platform != 'darwin':
        raise OSError('a disk image can be checked only on macOS')
    with tempfile.TemporaryDirectory(prefix='zpf-check-') as mount:
        subprocess.run(['hdiutil', 'attach', '-quiet', '-nobrowse', '-readonly', '-mountpoint', mount,
                        str(path)], check=True)
        try:
            for file in Path(mount).rglob('*'):
                name = str(file.relative_to(mount))
                # The image's own .DS_Store holds the layout of its window.
                if name != '.DS_Store' and stray(name):
                    yield 'stray file', name
        finally:
            subprocess.run(['hdiutil', 'detach', '-quiet', mount], check=True)


CHECKS = {'.tar.gz': check_tar, '.zip': check_zip, '.dmg': check_dmg}


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('packages', nargs='+', type=Path)
    failed = False
    for path in parser.parse_args().packages:
        found = {}
        try:
            check = next((check for end, check in CHECKS.items() if path.name.endswith(end)), None)
            if check is None:
                raise OSError('not a .tar.gz, .zip or .dmg file')
            for problem, name in check(path):
                found.setdefault(problem, []).append(name)
        except (OSError, EOFError, tarfile.TarError, zipfile.BadZipFile, subprocess.CalledProcessError) as error:
            found[f'cannot be checked: {error}'] = []
        print(f'{"FAIL" if found else "ok  "}  {path.name}')
        for problem, names in found.items():
            print(f'      {problem}' + (f': {len(names)}, the first {names[0]}' if names else ''))
        failed = failed or bool(found)
    return 1 if failed else 0


if __name__ == '__main__':
    sys.exit(main())
