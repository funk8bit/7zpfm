#!/usr/bin/env python3
"""Generate native UI content from the shared spec and byte-exact vendor resources."""
import base64
import json
from pathlib import Path
import re
import sys

root, output = map(Path, sys.argv[1:])
spec_path = root / 'port/specs/about_spec.h'
version_path = root / 'vendor/7zip/C/7zVersion.h'
spec = spec_path.read_text()
version = version_path.read_text()


def found(pattern, text, path, what):
    """pattern's first group in text; one that is not there stops the build, naming what and where."""
    match = re.search(pattern, text, re.M)
    if not match:
        sys.exit(f'about_resources.py: {what} not found in {path}')
    return match[1]


lines = ['// Generated; edit shared inputs, not this file.', 'import Foundation', 'enum AboutResources {']
# A value may be marked ZPF_TEXT("...") for the catalogues; the text is the same.
scalars = re.findall(r'const char \*(\w+) = (?:ZPF_TEXT\()?"([^"]*)"\)?;', spec)
lists = re.findall(r'const char \*(\w+)\[\] = \{([^}]+)\};', spec)
# Every declaration becomes a member: one written in another form would be
# left out, and only the Swift compiler would say so.
unread = [name for name in re.findall(r'\bconst\s+char\s*\*\s*(\w+)', spec) if name not in dict(scalars + lists)]
if unread:
    sys.exit(f'about_resources.py: cannot read the declaration of {", ".join(unread)} in {spec_path}')
for name, value in scalars:
    lines.append(f'    static let {name} = {json.dumps(value, ensure_ascii=False)}')
for name, body in lists:
    items = re.findall(r'"([^"]*)"', body)
    lines.append(f'    static let {name} = [{", ".join(json.dumps(i, ensure_ascii=False) for i in items)}]')
for name, macro in [('version', 'MY_VERSION_NUMBERS'), ('date', 'MY_DATE')]:
    value = found(r'^#define ' + macro + r' "([^"]+)"', version, version_path, macro)
    lines.append(f'    static let {name} = {json.dumps(value)}')
files = found(r'const char \*files\[\] = \{([^}]+)\}', spec, spec_path, 'files[]')
paths = [root / 'vendor/7zip/DOC' / name for name in re.findall(r'"([^"]+)"', files)]
paths.append(root / 'vendor/7zip/CPP/7zip/UI/FileManager/7zipLogo.ico')
lines.append('    static let data: [String: Data] = [')
for path in paths:
    data = base64.b64encode(path.read_bytes()).decode('ascii')
    lines.append(f'        "{path.name}": Data(base64Encoded: "{data}")!,')
lines.extend(['    ]', '}'])
toolbar = root / 'port/backends/swift/Resources/toolbar-icons.png'
lines.extend(['enum ToolbarResources {',
              '    static let data = Data(base64Encoded: "' +
              base64.b64encode(toolbar.read_bytes()).decode('ascii') + '")!', '}'])
output.write_text('\n'.join(lines) + '\n')
