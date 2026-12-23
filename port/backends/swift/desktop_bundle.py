#!/usr/bin/env python3
"""Local app metadata for document events and Services; no OS registration."""
import argparse
import re
import plistlib
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('--deployment-target', default='11.0')
parser.add_argument('--architectures', default='arm64,x86_64')
args = parser.parse_args()
output = args.output
root = Path(__file__).resolve().parents[3]
version = re.search(r'productVersion = "([^"]+)"', (root / 'port/specs/about_spec.h').read_text())[1]
sys.path.insert(0, str(root / 'port/build'))
from swift_compile import minimum
minimums = {arch: minimum(args.deployment_target) for arch in args.architectures.split(',')}
# The archive types and actions of every platform (port/specs/desktop_spec.h).
spec = (root / 'port/specs/desktop_spec.h').read_text()
archive_types = [(ext, mime, uti, disk == '1') for ext, mime, _aliases, uti, disk in re.findall(
    r'\{"([a-z0-9]+)", "([^"]+)", "([^"]*)", "([^"]+)", ([01])\}', spec)]
actions = [(command, int(bit, 16)) for command, bit in re.findall(
    r'\{"([a-z_0-9]+)", (0x[0-9A-Fa-f]+)\}', re.search(r'actions\[\] = \{(.*?)\};', spec, re.S)[1])]
if len(archive_types) != 40 or len(actions) != 8:
    sys.exit('desktop_bundle.py: cannot read port/specs/desktop_spec.h')
# Each Services title is its row of the 7-Zip page's list, as the core composes
# it (port/core/models/commands_zpfm.cpp menuRows, zpf_context_menu_row): the words,
# their {0} filled with the filler and the suffix, in macOS's ellipsis; in
# each catalogue's language too (ServicesMenu.strings), which Finder takes by
# the system's language.
bits = {name: int(value, 16) for name, value in re.findall(
    r'#define (ZPF_CONTEXT_MENU_\w+) INT64_C\((0x[0-9A-Fa-f]+)\)',
    (root / 'port/abi/commands/zpfm_command_gate.h').read_text())}
found = re.findall(
    r'\{(ZPF_CONTEXT_MENU_\w+), ZPF_TEXT\("([^"]*)"\), (?:ZPF_TEXT\("([^"]*)"\)|nullptr),\s*"([^"]*)"\}',
    (root / 'port/core/models/commands_zpfm.cpp').read_text())
rows = {bits[name]: (words, filler, suffix) for name, words, filler, suffix in found}
# One table, of plain words: a second one, or an escape this file would take
# literally, stops the build rather than giving other titles.
if len(rows) != len(found) or any('\\' in ''.join(row) for row in found) or \
        any(bit not in rows for _command, bit in actions):
    sys.exit('desktop_bundle.py: cannot read the 7-Zip page\'s rows in port/core/models/commands_zpfm.cpp')


def english(source):
    return source


def title(bit, words=english):
    source, filler, suffix = rows[bit]
    text = words(source)
    text = text.replace('{0}', words(filler) + suffix, 1) if filler else text + suffix
    return text[:-3] + '…' if text.endswith('...') else text


def catalogue(path):
    """A catalogue's finished translations of the core's words (context 7zpfm)."""
    found = {}
    for context in ET.parse(path).getroot().iter('context'):
        if context.findtext('name') != '7zpfm':
            continue
        for message in context.iter('message'):
            translation = message.find('translation')
            if translation is not None and translation.text and not translation.get('type'):
                found[message.findtext('source')] = translation.text
    return found


languages = {path.stem[len('7zpfm_'):]: catalogue(path) for path in sorted((root / 'port/i18n').glob('7zpfm_*.ts'))
             if path.stem != '7zpfm_en'}


def translated(language, words):
    """A catalogue's words for a row: every one translated, never English by default."""
    def lookup(source):
        if source not in words:
            sys.exit(f'desktop_bundle.py: 7zpfm_{language}.ts has no finished translation of {source!r}')
        return words[source]
    return lookup
# Each type once, in the list's order, with its extensions (lzh and lha
# share one); macOS's own families are declared by the system.
types = {}
for ext, mime, uti, disk in archive_types:
    entry = types.setdefault(uti, {'extensions': [], 'mime': [], 'disk': disk})
    entry['extensions'].append(ext)
    if not mime.startswith('application/x-7zpfm-') and mime not in entry['mime']:
        entry['mime'].append(mime)
imported = [uti for uti in types if not uti.startswith(('public.', 'com.apple.'))]
# Open and extraction are offered for archives only, as Dolphin's are.
archive_only = {'open', 'extract', 'here', 'extract_to', 'test'}
metadata = dict(
    CFBundleIdentifier='org.7zpfm', CFBundleName='7zpfm', CFBundleDisplayName='7zpfm',
    CFBundleDevelopmentRegion='en',
    CFBundleExecutable='7zpfm', CFBundlePackageType='APPL', CFBundleVersion='1',
    CFBundleIconFile='7zpfm.icns',
    CFBundleShortVersionString=version, NSPrincipalClass='NSApplication',
    LSMinimumSystemVersion=min(minimums.values(), key=lambda value: tuple(map(int, value.split('.')))),
    LSMinimumSystemVersionByArchitecture=minimums,
    NSHighResolutionCapable=True,
    # Backstop for explicit quarantine propagation: when launched through Launch
    # Services, every file this app creates is quarantined by the system.
    LSFileQuarantineEnabled=True,
    CFBundleDocumentTypes=[dict(CFBundleTypeName='Archive', CFBundleTypeRole='Viewer',
        LSHandlerRank='Alternate', LSItemContentTypes=list(types))],
    UTImportedTypeDeclarations=[dict(UTTypeIdentifier=uti,
        UTTypeConformsTo=['public.data', 'public.disk-image' if types[uti]['disk'] else 'public.archive'],
        UTTypeDescription=types[uti]['extensions'][0].upper() + (' disk image' if types[uti]['disk'] else ' archive'),
        UTTypeTagSpecification={'public.filename-extension': types[uti]['extensions'],
                                **({'public.mime-type': types[uti]['mime']} if types[uti]['mime'] else {})})
        for uti in imported],
    NSServices=[dict(NSMenuItem={'default': '7zpfm/' + title(bit)}, NSMessage='archiveAction',
        NSPortName='7zpfm', NSUserData=command,
        NSSendTypes=['NSFilenamesPboardType', 'public.file-url'],
        **({'NSSendFileTypes': list(types)} if command in archive_only else {}),
        NSRequiredContext={}, NSTimeout='10000') for command, bit in actions])
output.parent.mkdir(parents=True, exist_ok=True)
output.write_bytes(plistlib.dumps(metadata, sort_keys=False))
# A language dropped since an earlier build leaves no folder behind.
for stale in (output.parent / 'Resources').glob('*.lproj'):
    for item in stale.iterdir():
        item.unlink()
    stale.rmdir()
for language, words in languages.items():
    folder = output.parent / 'Resources' / (language.replace('_', '-') + '.lproj')
    folder.mkdir(parents=True, exist_ok=True)
    strings = {}
    for _command, bit in actions:
        value = title(bit, translated(language, words))
        # A '/' would make another submenu level in the Services menu.
        if '/' in value:
            sys.exit(f'desktop_bundle.py: a Services title holds "/" in 7zpfm_{language}.ts: {value!r}')
        strings['7zpfm/' + title(bit)] = '7zpfm/' + value
    (folder / 'ServicesMenu.strings').write_bytes(plistlib.dumps(strings))
