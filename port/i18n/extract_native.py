#!/usr/bin/env python3
"""Extract explicit Swift L source templates.
Dynamic source arguments must be verified separately against shared/core templates.
Translator-provided locale files are never touched. Merge this template and the
shared 7zpfm_en.ts when preparing 7zpfm_<locale>.ts for either backend.
"""
import argparse
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET

root = Path(__file__).resolve().parents[2]
parser = argparse.ArgumentParser()
parser.add_argument('--check', action='store_true')
args = parser.parse_args()
messages = {}
for path in sorted((root/'port/backends/swift').glob('*.swift')):
    text = path.read_text()
    for match in re.finditer(r'\b(LD|LE|LM|LS|L)\(\s*("(?:[^"\\]|\\.)*")', text):
        source = json.loads(match[2])  # Explicit single-line source literals only.
        if '\\(' in source:
            raise ValueError('Interpolated translation source: ' + str(path))
        context = {'LD': 'QDialog', 'LE': 'ZpfExtractDialog', 'L': '7zpfm', 'LM': '7zpfm', 'LS': 'ZpfSevenZipMenu'}[match[1]]
        messages.setdefault((context, source), []).append((path.relative_to(root), text.count('\n', 0, match.start()) + 1))
output = ET.Element('TS', version='2.1', language='en')
contexts = {}
for (name, source), locations in sorted(messages.items()):
    if name not in contexts:
        contexts[name] = ET.SubElement(output, 'context')
        ET.SubElement(contexts[name], 'name').text = name
    context = contexts[name]
    message = ET.SubElement(context, 'message')
    for path, line in locations:
        ET.SubElement(message, 'location', filename='../'+str(path.relative_to('port')), line=str(line))
    ET.SubElement(message, 'source').text = source
    ET.SubElement(message, 'translation', type='unfinished')
ET.indent(output, space='  ')
content = '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n'+ET.tostring(output, encoding='unicode')+'\n'
target = root/'port/i18n/native_en.ts'
if args.check:
    if target.read_text() != content:
        raise SystemExit('native_en.ts is stale; run port/i18n/extract_native.py')
else:
    target.write_text(content)
print('PASS: explicit native templates current (not a coverage claim)')
