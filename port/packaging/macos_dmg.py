#!/usr/bin/env python3
"""Build a binary-only drag-install DMG from an existing signed app.

Requires macOS/Xcode and Finder automation in a logged-in session. No app launch,
installation, signing or upload. Sign/notarize/staple the resulting DMG separately.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from macos_disk import blank_disk


def run(*args):
    subprocess.run([str(x) for x in args], check=True)


def tree_hashes(root):
    return {str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
            for p in root.rglob('*') if p.is_file()}


def check_image_contents(root, app):
    allowed = {'7zpfm.app', 'Applications', '.background', '.DS_Store',
               '.fseventsd', '.Trashes', '.Spotlight-V100', '.HFS+ Private Directory Data\r'}
    if {p.name for p in root.iterdir()} - allowed:
        raise ValueError('unexpected disk-image payload; source and build tools belong on GitHub')
    if tree_hashes(root / '7zpfm.app') != tree_hashes(app):
        raise ValueError('app payload changed')
    if (root / 'Applications').readlink() != Path('/Applications'):
        raise ValueError('incorrect Applications shortcut')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--app', required=True, type=Path)
    parser.add_argument('--output', required=True, type=Path)
    args = parser.parse_args()
    app, output = args.app.resolve(), args.output.resolve()
    if app.name != '7zpfm.app' or not app.is_dir() or output.exists():
        parser.error('require an existing 7zpfm.app and new output')
    output.parent.mkdir(parents=True, exist_ok=True)
    tooling = Path(__file__).resolve().parent
    with tempfile.TemporaryDirectory(prefix='zpf-dmg-') as directory:
        work = Path(directory)
        stage = work / 'stage'
        stage.mkdir()
        run('ditto', app, stage / '7zpfm.app')
        (stage / 'Applications').symlink_to('/Applications')
        background = stage / '.background'
        background.mkdir()
        run('xcrun', 'swiftc', tooling / 'dmg_background.swift', '-o', work / 'render')
        run(work / 'render', background / 'install.png')
        writable = work / 'writable.dmg'
        size = 96 * 1024 * 1024
        # diskutil image formats no HFS+ volume (only APFS, ExFAT or MS-DOS); eraseDisk does.
        run('diskutil', 'image', 'create', 'blank', '--fs', 'None', '--size', size, writable)
        disk = blank_disk(writable, size)
        try:
            run('diskutil', 'eraseDisk', 'HFS+', '7zpfm', 'GPT', disk)
        finally:
            run('diskutil', 'eject', disk)
        mount = work / 'mount'
        # Filled out of Finder's sight, its root 0755, as hdiutil's -srcfolder left it.
        run('diskutil', 'image', 'attach', '--nobrowse', '--mountPoint', mount, writable)
        try:
            run('ditto', stage, mount)
            mount.chmod(0o755)
        finally:
            run('diskutil', 'eject', mount)
        run('diskutil', 'image', 'attach', '--mountPoint', mount, writable)
        try:
            script = '''on run argv
set volumeFolder to POSIX file (item 1 of argv) as alias
tell application "Finder"
    open volumeFolder
    set installerWindow to container window of volumeFolder
    set current view of installerWindow to icon view
    set toolbar visible of installerWindow to false
    set statusbar visible of installerWindow to false
    set bounds of installerWindow to {200, 160, 840, 630}
    set opts to icon view options of installerWindow
    set arrangement of opts to not arranged
    set icon size of opts to 80
    set text size of opts to 13
    set background picture of opts to file ".background:install.png" of volumeFolder
    set position of item "7zpfm.app" of volumeFolder to {165, 170}
    set position of item "Applications" of volumeFolder to {475, 170}
    -- Below the window, for a Finder that shows hidden files.
    set position of item ".background" of volumeFolder to {165, 620}
    if exists item ".fseventsd" of volumeFolder then
        set position of item ".fseventsd" of volumeFolder to {475, 620}
    end if
    update volumeFolder without registering applications
    delay 2
    close installerWindow
end tell
end run
'''
            script_file = work / 'layout.applescript'
            script_file.write_text(script)
            run('osascript', script_file, mount)
            run('sync')
            if not (mount / '.DS_Store').is_file():
                raise ValueError('Finder layout not persisted')
            check_image_contents(mount, app)
        finally:
            run('diskutil', 'eject', mount)
        run('diskutil', 'image', 'create', 'from', '--format', 'UDZO', writable, output)
        run('hdiutil', 'verify', output)
    print(json.dumps({'dmg': str(output), 'sha256': hashlib.sha256(output.read_bytes()).hexdigest()}))


if __name__ == '__main__':
    main()
