"""The one check before a blank disk image's disk is erased, for the macOS
packager: an erase destroys whatever device it is given."""
import plistlib
import re
import subprocess


def run(*args):
    """Runs a command and returns its standard output; a failure raises ValueError
    naming the command and its words."""
    result = subprocess.run([str(a) for a in args], capture_output=True)
    if result.returncode:
        raise ValueError(f'{" ".join(str(a) for a in args)} failed ({result.returncode}): '
                         + (result.stdout + result.stderr).decode(errors='replace').strip())
    return result.stdout


def blank_disk(image, size):
    """Attaches the blank IMAGE unmounted and returns its disk, the only device
    the erase is given. An erase destroys whatever device it is given, so the
    disk must come from this attach's own plist, as its one entity, a whole
    disk of SIZE holding nothing, and diskutil must say the same of that disk;
    otherwise this raises ValueError, nothing is erased, and the disk, when
    known, is left attached for a person to check."""
    attached = run('diskutil', 'image', 'attach', '--plist', '--noMount', image)
    try:
        entities = plistlib.loads(attached)['system-entities']
    except Exception as error:  # malformed XML (expat), not a plist, or no such key
        raise ValueError(f'diskutil image attach of {image} gave no readable plist ({error!r}), '
                         f'so nothing was erased: find its disk in diskutil list and eject it. '
                         f'It said: {attached!r}') from error
    entity = entities[0] if isinstance(entities, list) and len(entities) == 1 else {}
    disk = entity.get('dev-entry', '') if isinstance(entity, dict) else ''
    if re.fullmatch(r'disk[0-9]+', disk) and entity.get('size') == size and entity.get('content-hint') == '':
        info = plistlib.loads(run('diskutil', 'info', '-plist', disk))
        if (info.get('BusProtocol'), info.get('WholeDisk'), info.get('Size'), info.get('Content'),
                info.get('MountPoint')) == ('Disk Image', True, size, '', ''):
            return disk
    raise ValueError(f'diskutil image attach of {image} did not give one blank whole disk of {size} '
                     f'bytes, so nothing was erased; check and eject what it attached: {entities!r}')
