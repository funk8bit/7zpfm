#!/usr/bin/env python3
"""Deterministic source-text catalogs; resource symbols retained as translator notes.
Parse every physical UI .rc once, including conditional resources, not #include expansion.
Unsupported STRINGTABLE syntax fails rather than silently losing strings.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[2]
UI = ROOT / 'vendor/7zip/CPP/7zip/UI'
OUT = Path(__file__).resolve().parent
CONTEXT = '7zpfm'
STRING = r'"(?:[^"\\]|\\.|"")*"'

def parse(text, origin):
    # Preserve line numbers and don't mistake comment markers inside strings for comments.
    text = re.sub(STRING + r'|//[^\n]*|/\*.*?\*/',
                  lambda m: m[0] if m[0].startswith('"') else re.sub(r'[^\n]', ' ', m[0]), text, flags=re.S)
    entries = []
    # A closing brace inside a string (placeholders) must not end the block.
    blocks = list(re.finditer(r'\bSTRINGTABLE\b[^\n]*\n\s*(?:BEGIN|\{)(.*?)^\s*(?:END|\})\s*$', text, re.S | re.M))
    if len(blocks) != len(re.findall(r'\bSTRINGTABLE\b', text)):
        raise ValueError(f'{origin}: unterminated STRINGTABLE')
    for block in blocks:
        for n, line in enumerate(block[1].splitlines()):
            if not line.strip():
                continue
            m = re.fullmatch(r'\s*(\w+)\s*,?\s*(' + STRING + r')\s*', line)
            if not m:
                raise ValueError(f'{origin}: unsupported entry: {line}')
            value = json.loads('"' + m[2][1:-1].replace('""', '\\"') + '"')
            number = text[:block.start(1)].count('\n') + n + 1
            entries.append((m[1], value, f'{origin}:{number}'))
    return entries

def collect(root=UI):
    symbols = {}
    messages = {}
    for p in sorted(root.rglob('*.rc')):
        for symbol, value, location in parse(p.read_text(encoding='utf-8-sig'), p.relative_to(root).as_posix()):
            if symbol in symbols and symbols[symbol] != value:
                raise ValueError(f'{location}: conflicting duplicate {symbol}')
            symbols[symbol] = value
            messages.setdefault(value, []).append((symbol, location))
    return messages

def backend_messages(paths=None):
    """Qt parses calls/NOOP markers; shadow only the literal custom zpfTr wrapper.

    Do not infer contexts from filenames or translate arbitrary string literals.
    Explicit runtime-qualified calls handle classes inheriting tr without Q_OBJECT.
    Nonliteral helper/spec sources must carry QT_TRANSLATE_NOOP markers.
    """
    if paths is None:
        paths = sorted(p for base in (ROOT / 'port/backends/qt', ROOT / 'port/backends/gtk', ROOT / 'port/backends/linux',
                                      ROOT / 'port/specs')
                       for p in base.rglob('*')
                       if p.suffix in ('.cpp', '.h', '.inc') and 'tests' not in p.parts)
        paths += sorted(p for p in (ROOT / 'port/core').rglob('*')
                        if p.suffix in ('.cpp', '.hpp', '.h') and 'ZPF_TEXT(' in p.read_text())
    with tempfile.TemporaryDirectory(prefix='zpf-catalog-') as directory:
        shadow = Path(directory).resolve()
        sources = []
        origins = {}
        for path in paths:
            relative = path.relative_to(ROOT) if path.is_relative_to(ROOT) else Path(path.name)
            target = shadow / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            text = path.read_text()
            if path.name == 'menu_layout.inc':
                # Generated rows: kind, stable symbol, UI caption, shortcut, check.
                # Mark only column three; retain IDs and shortcut syntax as data.
                text = re.sub(r'(\{\s*"[^"\n]*",\s*"[^"\n]*",\s*)("(?:[^"\\]|\\.)*")',
                              r'\1QT_TRANSLATE_NOOP("7zpfm", \2)', text)
            # Core markers are literal templates only. Arguments/data never enter
            # this catalogue; the C callback uses the same fixed runtime context.
            # Keep newlines so lupdate reports the original source locations.
            text = re.sub(r'\bZPF_TEXT\(\s*("(?:[^"\\]|\\.)*")\s*\)',
                          lambda m: ('QT_TRANSLATE_NOOP("7zpfm", ' + m[1] + ')'
                                     + '\n' * (m[0].count('\n') - m[1].count('\n'))),
                          text)
            if 'core' in relative.parts:
                # The core's COM/preprocessor macros are not C++ syntax to Qt.
                # Feed only explicitly marked templates, preserving source lines.
                lines = ['' for _ in text.splitlines()]
                token = r'//[^\n]*|/\*.*?\*/|QT_TRANSLATE_NOOP\("7zpfm",\s*("(?:[^"\\]|\\.)*")\)|"(?:[^"\\]|\\.)*"'
                for match in re.finditer(token, text, re.S):
                    if match[1] is not None:
                        lines[text.count('\n', 0, match.start())] += 'QT_TRANSLATE_NOOP("7zpfm", ' + match[1] + ');'
                text = '\n'.join(lines) + '\n'
            # Skip comments and strings as tokens so examples/comments are not calls.
            token = r'"(?:[^"\\]|\\.)*"|//[^\n]*|/\*.*?\*/|\bzpfTr\s*\((?=\s*")'
            text = re.sub(token, lambda m: re.sub(r'zpfTr(\s*\()',
                          r'QCoreApplication::translate\1"7zpfm", ', m[0])
                          if m[0].startswith('zpfTr') else m[0], text, flags=re.S)
            target.write_text(text)
            sources.append(str(target))
            origins[str(target)] = path.relative_to(ROOT).as_posix() if path.is_relative_to(ROOT) else path.name
        output = shadow / 'source.ts'
        result = subprocess.run([shutil.which('lupdate6') or 'lupdate', *sources, '-no-obsolete', '-locations', 'absolute',
                                 '-source-language', 'en', '-target-language', 'en', '-ts', str(output)],
                                text=True, capture_output=True, check=True)
        # Warnings may expose a context mistake instead of silently losing strings.
        if result.stderr.strip():
            raise ValueError('Qt extraction diagnostics: ' + result.stderr.strip())
        found = []
        for context in ET.parse(output).getroot().findall('context'):
            for message in context.findall('message'):
                locations = [(origins[str((shadow / loc.get('filename')).resolve())], loc.get('line'))
                             for loc in message.findall('location')]
                found.append((context.findtext('name'), message.findtext('source'),
                              message.findtext('comment') or '', message.get('numerus') == 'yes', locations,
                              message.findtext('extracomment') or ''))
        return found


def render(messages, backend=None):
    entries = {}
    for value, refs in messages.items():
        entries[(CONTEXT, value, '', False)] = {
            'locations': {('vendor/7zip/CPP/7zip/UI/' + loc.rsplit(':', 1)[0], loc.rsplit(':', 1)[1]) for _, loc in refs},
            'notes': {symbol for symbol, _ in refs}}
    for context, value, comment, plural, locations, note in backend_messages() if backend is None else backend:
        entry = entries.setdefault((context, value, comment, plural), {'locations': set(), 'notes': set()})
        entry['locations'].update(locations)
        if note:
            entry['notes'].add(note)
    ts = ET.Element('TS', version='2.1', sourcelanguage='en', language='en')
    groups = {}
    po = ['# Generated English source template. Translate a locale-specific copy.',
          'msgid ""', 'msgstr ""', '"Content-Type: text/plain; charset=UTF-8\\n"',
          '"Language: en\\n"', '"Plural-Forms: nplurals=2; plural=(n != 1);\\n"', '']
    for (context, value, comment, plural), entry in sorted(entries.items()):
        if context not in groups:
            groups[context] = ET.SubElement(ts, 'context')
            ET.SubElement(groups[context], 'name').text = context
        message = ET.SubElement(groups[context], 'message', **({'numerus': 'yes'} if plural else {}))
        for file, line in sorted(entry['locations']):
            ET.SubElement(message, 'location', filename='../../' + file, line=line)
        ET.SubElement(message, 'source').text = value
        if comment:
            ET.SubElement(message, 'comment').text = comment
        if entry['notes']:
            ET.SubElement(message, 'extracomment').text = ', '.join(sorted(entry['notes']))
        translation = ET.SubElement(message, 'translation', type='unfinished')
        if plural:
            ET.SubElement(translation, 'numerusform')
            ET.SubElement(translation, 'numerusform')
        po += ['#. ' + line for note in sorted(entry['notes']) for line in note.splitlines()]
        po += ['#: ' + ' '.join(file + ':' + line for file, line in sorted(entry['locations']))]
        # Qt disambiguation is part of the key, never merged with an unqualified message.
        po += ['msgctxt ' + json.dumps(context + ('|' + comment if comment else ''), ensure_ascii=False),
               'msgid ' + json.dumps(value, ensure_ascii=False)]
        po += (['msgid_plural ' + json.dumps(value, ensure_ascii=False), 'msgstr[0] ""', 'msgstr[1] ""']
               if plural else ['msgstr ""'])
        po += ['']
    ET.indent(ts)
    return {'7zpfm_en.ts': ET.tostring(ts, encoding='unicode', xml_declaration=True) + '\n',
            '7zpfm_en.po': '\n'.join(po)}

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--check', action='store_true')
    args = ap.parse_args()
    messages = collect()
    for name, text in render(messages).items():
        p = OUT / name
        if args.check:
            if not p.exists() or p.read_text() != text:
                raise SystemExit(f'stale catalog: {p}')
        else:
            p.write_text(text)
    print(f'{len(messages)} source messages; {sum(map(len, messages.values()))} resource entries')

if __name__ == '__main__':
    main()
