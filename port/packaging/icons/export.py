#!/usr/bin/env python3
"""Export the approved transparent master using macOS system image tools.

Run on macOS after changing 7zpfm.png. Committed exports let source releases
build without an image-generation service or extra imaging dependencies.
"""
from pathlib import Path
import shutil
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parent


def main():
    with tempfile.TemporaryDirectory(prefix='7zpfm-icon-') as temporary:
        iconset = Path(temporary) / '7zpfm.iconset'
        iconset.mkdir()
        pngs = ROOT / 'png'
        pngs.mkdir(exist_ok=True)
        for size in (16, 24, 32, 48, 64, 128, 256, 512, 1024):
            subprocess.run(['/usr/bin/sips', '-z', str(size), str(size),
                            str(ROOT / '7zpfm.png'), '--out',
                            str(pngs / f'7zpfm-{size}.png')], check=True,
                           stdout=subprocess.DEVNULL)
        for size in (16, 32, 128, 256, 512):
            for scale in (1, 2):
                suffix = '@2x' if scale == 2 else ''
                shutil.copyfile(pngs / f'7zpfm-{size * scale}.png',
                                iconset / f'icon_{size}x{size}{suffix}.png')
        subprocess.run(['/usr/bin/iconutil', '-c', 'icns', str(iconset),
                        '-o', str(ROOT / '7zpfm.icns')], check=True)


if __name__ == '__main__':
    main()
