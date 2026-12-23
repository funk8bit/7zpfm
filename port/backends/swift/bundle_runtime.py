#!/usr/bin/env python3
"""Bundle Xcode's Swift concurrency compatibility runtime for pre-12 macOS."""
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys


def bundle(app):
    contents = app / 'Contents'
    metadata = plistlib.loads((contents / 'Info.plist').read_bytes())
    minimums = metadata['LSMinimumSystemVersionByArchitecture']
    destination = contents / 'Frameworks'
    if destination.exists():
        shutil.rmtree(destination)
    if all(tuple(map(int, value.split('.'))) >= (12, 0) for value in minimums.values()):
        return
    binary = contents / 'MacOS/7zpfm'
    libraries = subprocess.check_output(['xcrun', 'swift-stdlib-tool', '--print', '--platform',
        'macosx', '--scan-executable', str(binary)], text=True).splitlines()
    # Swift Core is supplied by every supported OS (11.0+). The standalone
    # stdlib tool also offers its pre-ABI-stability copy, which we do not need.
    libraries = [Path(path) for path in libraries if Path(path).name != 'libswiftCore.dylib']
    if {path.name for path in libraries} != {'libswift_Concurrency.dylib'}:
        raise ValueError('Unexpected Swift compatibility runtime inventory: ' + repr(libraries))
    destination.mkdir()
    shutil.copyfile(libraries[0], destination / libraries[0].name)
    (destination / libraries[0].name).chmod(0o644)
    notices = contents / 'Resources/notices'
    notices.mkdir(parents=True, exist_ok=True)
    root = Path(__file__).resolve().parents[3]
    shutil.copyfile(root / 'port/packaging/notices/swift-LICENSE.txt', notices / 'swift-LICENSE.txt')


if __name__ == '__main__':
    bundle(Path(sys.argv[1]))
