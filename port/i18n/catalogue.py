#!/usr/bin/env python3
"""Merge TS templates and compare portable semantic identities (stdlib only)."""
import argparse
import copy
import hashlib
import json
from pathlib import Path
import re
import xml.etree.ElementTree as ET

HERE = Path(__file__).resolve().parent
PREFIX = 'zpfm-catalogue '
SCHEMA = 1


def canonical(value):
    return json.dumps(value, ensure_ascii=False, sort_keys=True, separators=(',', ':')).encode('utf-8')


def identity(value):
    return 'sha256:' + hashlib.sha256(canonical(value)).hexdigest()


def file_hash(path):
    return 'sha256:' + hashlib.sha256(Path(path).read_bytes()).hexdigest()


def read(path):
    data = Path(path).read_text(encoding='utf-8')
    if '<!ENTITY' in data or '<!DOCTYPE' in data.replace('<!DOCTYPE TS>', ''):
        raise ValueError('unsupported XML declaration: ' + str(path))
    root = ET.fromstring(data, parser=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)))
    if root.tag != 'TS':
        raise ValueError('expected TS root: ' + str(path))
    return root


def entries(root):
    result = {}
    for context in root.findall('context'):
        name = context.findtext('name', '')
        for message in context.findall('message'):
            key = (name, message.findtext('source', ''), message.findtext('comment', ''),
                   message.get('numerus') == 'yes')
            if not name or not key[1] or key in result:
                raise ValueError('empty or duplicate context/message key: ' + repr(key))
            if list(message.find('source')):
                raise ValueError('structured source text is unsupported')
            result[key] = message
    return result


def placeholders(text):
    return sorted(re.findall(r'%L?(?:[1-9][0-9]*|n)|\{[0-9]+\}', text))


def text_structure(text):
    """Nonlinguistic parts that translations must preserve.

    Treat angle-bracket labels such as <Archive> as text, not HTML. Only
    recognised rich-text tags participate; attributes (including links) stay
    literal. Mnemonic letters may change, but their number must not.
    """
    return {
        'placeholders': placeholders(text),
        'mnemonics': len(re.findall(r'&(?!&)', text.replace('&&', ''))),
        'literal_ampersands': text.count('&&'),
        'leading_whitespace': re.match(r'\s*', text)[0],
        'trailing_whitespace': re.search(r'\s*$', text)[0],
        'newlines': text.count('\n'),
        'markup': re.findall(r'</?(?:a|b|br|div|em|font|i|li|ol|p|span|strong|u|ul)(?:\s[^<>]*|\s*/)?\s*>', text, re.I),
    }


def quality(template, catalog):
    """Strict completeness and structural validation, without linguistic claims."""
    result = report(template, catalog)
    problems = [{'issue': issue} for issue in result['issues']]
    for state, keys in result['entries'].items():
        if state != 'translated':
            problems.extend({'key': key, 'issue': state} for key in keys)
    for key, message in entries(catalog).items():
        tr = message.find('translation')
        if tr is None or translated(message, key) != 'translated':
            continue
        leaves = list(tr.iter('lengthvariant')) or list(tr.iter('numerusform')) or [tr]
        expected = text_structure(key[1])
        for form, leaf in enumerate(leaves):
            text = ''.join(leaf.itertext())
            found = text_structure(text)
            for name in expected:
                if expected[name] != found[name]:
                    problems.append({'key': list(key), 'form': form, 'issue': name})
            if any(ord(ch) in (*range(0x202A, 0x202F), *range(0x2066, 0x206A)) for ch in text):
                problems.append({'key': list(key), 'form': form, 'issue': 'bidi-controls'})
    return {'language': catalog.get('language'), 'counts': result['counts'], 'problems': problems}


def contract(root):
    return {'catalog_schema': SCHEMA, 'messages': [
        {'key': list(key), 'placeholders': placeholders(key[1])}
        for key in sorted(entries(root))]}


def template_id(root):
    return identity(contract(root))


def node_content(node):
    if node is None:
        return None
    children = [c for c in node if isinstance(c.tag, str)]
    # Container indentation is XML formatting; leaf whitespace is translation content.
    return [node.tag, dict(node.attrib), node.text if not children else (node.text or '').strip(),
            [node_content(c) for c in children]]


def catalog_id(root):
    return identity({'catalog_schema': SCHEMA, 'language': root.get('language', ''),
                     'sourcelanguage': root.get('sourcelanguage', ''),
                     'messages': [[list(key), node_content(message.find('translation'))]
                                  for key, message in sorted(entries(root).items())]})


def metadata(root):
    comments = [(node.text or '')[len(PREFIX):] for node in root
                if node.tag is ET.Comment and (node.text or '').startswith(PREFIX)]
    if not comments:
        return {}, ['missing-metadata']
    try:
        if len(comments) != 1:
            raise ValueError()
        value = json.loads(comments[0])
        if not isinstance(value, dict) or value.get('catalog_schema') != SCHEMA:
            return {}, ['unsupported-metadata']
        return value, []
    except (ValueError, TypeError):
        return {}, ['invalid-metadata']


def stamp(root, value):
    for child in list(root):
        if child.tag is ET.Comment and (child.text or '').startswith(PREFIX):
            root.remove(child)
    # Avoid XML's forbidden double-hyphen in arbitrary metadata values.
    text = canonical({'catalog_schema': SCHEMA, **value}).decode().replace('--', r'\u002d\u002d')
    root.insert(0, ET.Comment(PREFIX + text))


def render(root):
    root = copy.deepcopy(root)
    ET.indent(root, space='  ')
    return '<?xml version="1.0" encoding="utf-8"?>\n<!DOCTYPE TS>\n' + ET.tostring(root, encoding='unicode') + '\n'


def merge(roots):
    collected = {}
    for root in roots:
        for key, message in entries(root).items():
            collected.setdefault(key, []).append(message)
    result = ET.Element('TS', version='2.1', language='en', sourcelanguage='en')
    contexts = {}
    for key, messages in sorted(collected.items()):
        name, source, comment, plural = key
        if name not in contexts:
            contexts[name] = ET.SubElement(result, 'context')
            ET.SubElement(contexts[name], 'name').text = name
        message = ET.SubElement(contexts[name], 'message', **({'numerus': 'yes'} if plural else {}))
        locations = {tuple(sorted(loc.attrib.items())) for m in messages for loc in m.findall('location')}
        for attrs in sorted(locations):
            ET.SubElement(message, 'location', dict(attrs))
        ET.SubElement(message, 'source').text = source
        if comment:
            ET.SubElement(message, 'comment').text = comment
        notes = sorted({m.findtext('extracomment') for m in messages if m.findtext('extracomment')})
        if notes:
            ET.SubElement(message, 'extracomment').text = '\n'.join(notes)
        tr = ET.SubElement(message, 'translation', type='unfinished')
        if plural:
            # English template scaffolding; locale form counts belong to translators.
            ET.SubElement(tr, 'numerusform')
            ET.SubElement(tr, 'numerusform')
    stamp(result, {'template_id': template_id(result)})
    return result


def translated(message, key):
    tr = message.find('translation')
    # Finished only with no type, as the core's loader takes it (core/models/language_zpfm.cpp).
    if tr is None or tr.get('type') is not None:
        return 'unfinished'
    leaves = list(tr.iter('lengthvariant')) or list(tr.iter('numerusform')) or [tr]
    if key[3] and not tr.findall('numerusform'):
        return 'invalid-plural'
    texts = [''.join(n.itertext()) for n in leaves]
    if not texts or any(not t.strip() for t in texts):
        return 'unfinished'
    if any(placeholders(t) != placeholders(key[1]) for t in texts):
        return 'invalid-placeholders'
    return 'translated'


def report(template, catalog):
    expected, found = entries(template), entries(catalog)
    meta, issues = metadata(catalog)
    if meta:
        if meta.get('catalog_id') != catalog_id(catalog):
            issues.append('catalog-id-mismatch')
        if meta.get('based_on_template') != template_id(template):
            issues.append('template-mismatch')
    groups = {key: [] for key in ('translated', 'unfinished', 'missing', 'obsolete',
                                  'invalid-placeholders', 'invalid-plural')}
    for key in sorted(expected):
        state = translated(found[key], key) if key in found else 'missing'
        groups[state].append(list(key))
    groups['obsolete'] = [list(key) for key in sorted(found.keys() - expected.keys())]
    return {'issues': issues, 'expected_template': template_id(template),
            'based_on_template': meta.get('based_on_template'), 'catalog_id': catalog_id(catalog),
            'counts': {key: len(value) for key, value in groups.items()}, 'entries': groups}


def update(template, catalog, language):
    if not re.fullmatch(r'[A-Za-z][A-Za-z0-9_]*', language) or language == 'en':
        raise ValueError('supply a non-English locale identifier using underscores')
    result = copy.deepcopy(template)
    result.set('language', language)
    old = entries(catalog)
    for key, message in entries(result).items():
        if key in old and old[key].find('translation') is not None:
            tr = copy.deepcopy(old[key].find('translation'))
            if translated(old[key], key) != 'translated':
                tr.set('type', 'unfinished')
            message.remove(message.find('translation'))
            message.append(tr)
            note = old[key].find('translatorcomment')
            if note is not None:
                message.append(copy.deepcopy(note))
    old_metadata, _ = metadata(catalog)
    provenance = ({'translation_provenance': old_metadata['translation_provenance']}
                  if 'translation_provenance' in old_metadata else {})
    stamp(result, {'based_on_template': template_id(template), 'catalog_id': catalog_id(result), **provenance})
    return result


def manifest(directory=HERE):
    template = read(directory / 'merged_en.ts')
    expected = merge([read(directory / name) for name in ('7zpfm_en.ts', 'native_en.ts')])
    if render(template) != render(expected):
        raise ValueError('merged_en.ts is stale or its metadata was changed; run catalogue.py merge')
    tid = template_id(template)
    catalogs = []
    for path in sorted(directory.glob('7zpfm_*.ts')):
        if path.name == '7zpfm_en.ts':
            continue
        root = read(path)
        locale = root.get('language', '')
        if path.stem != '7zpfm_' + locale:
            raise ValueError('catalogue filename/language mismatch: ' + path.name)
        coverage = report(template, root)
        catalogs.append({'file': path.name, 'language': locale, 'catalog_id': catalog_id(root),
                         'based_on_template': coverage['based_on_template'],
                         'issues': coverage['issues'], 'coverage': coverage['counts'],
                         'file_sha256': file_hash(path)})
    semantic = {'catalog_schema': SCHEMA, 'template_id': tid,
                'inputs': {name: template_id(read(directory / file)) for name, file in
                           [('shared', '7zpfm_en.ts'), ('native', 'native_en.ts')]},
                'catalogues': [{k: c[k] for k in ('file', 'language', 'catalog_id', 'based_on_template')}
                              for c in catalogs]}
    return {**semantic, 'manifest_id': identity(semantic), 'catalogues': catalogs,
            'template': {'file': 'merged_en.ts', 'file_sha256': file_hash(directory / 'merged_en.ts')}}


def validate_manifest(value):
    semantic = {k: value[k] for k in ('catalog_schema', 'template_id', 'inputs')}
    if semantic['catalog_schema'] != SCHEMA:
        raise ValueError('unsupported manifest schema')
    semantic['catalogues'] = [{k: c[k] for k in ('file', 'language', 'catalog_id', 'based_on_template')}
                             for c in value['catalogues']]
    if identity(semantic) != value['manifest_id']:
        raise ValueError('manifest-id-mismatch')


def compare(before, after):
    validate_manifest(before)
    validate_manifest(after)
    a = {c['language']: c for c in before['catalogues']}
    b = {c['language']: c for c in after['catalogues']}
    return {'changed': before['manifest_id'] != after['manifest_id'],
            'template_changed': before['template_id'] != after['template_id'],
            'changed_inputs': [key for key in sorted(before['inputs'].keys() | after['inputs'].keys())
                               if before['inputs'].get(key) != after['inputs'].get(key)],
            'changed_catalogues': [key for key in sorted(a.keys() | b.keys())
                                   if {k: a.get(key, {}).get(k) for k in ('catalog_id', 'based_on_template')}
                                   != {k: b.get(key, {}).get(k) for k in ('catalog_id', 'based_on_template')}]}


def build_manifest(directory, artifacts, extension):
    value = manifest(directory)
    files = ['7zpfm_en.' + extension] + [Path(c['file']).stem + '.' + extension for c in value['catalogues']]
    value['artifact_format'] = extension
    value['artifacts'] = {name: file_hash(artifacts / name) for name in files}
    return value


def verify_artifacts(value, directory):
    validate_manifest(value)
    extension = value.get('artifact_format')
    if extension not in ('qm', 'ts'):
        raise ValueError('unsupported translation artifact format')
    expected = {'7zpfm_en.' + extension} | {
        Path(c['file']).stem + '.' + extension for c in value['catalogues']}
    if expected != set(value.get('artifacts', {})):
        raise ValueError('translation artifact inventory mismatch')
    actual = {p.name for p in directory.iterdir() if p.is_file() and p.name != 'catalogue-manifest.json'}
    if not expected or expected != actual:
        raise ValueError('translation artifact inventory mismatch')
    for name, sha in value['artifacts'].items():
        if Path(name).name != name or file_hash(directory / name) != sha:
            raise ValueError('translation artifact checksum mismatch: ' + name)


def native_copy(directory, artifacts, check=False):
    """Stage exact TS bytes, or verify a native delivery against its source."""
    source = manifest(directory)
    if json.loads((directory / 'catalogue-manifest.json').read_text()) != source:
        raise ValueError('stale source catalogue-manifest.json')
    files = {'7zpfm_en.ts': directory / 'merged_en.ts'}
    files.update({item['file']: directory / item['file'] for item in source['catalogues']})
    if not check:
        if artifacts.resolve() == directory.resolve():
            raise ValueError('native output must differ from source directory')
        artifacts.mkdir(parents=True, exist_ok=True)
        # Remove only generated TS payloads left by a deleted source locale.
        for old in artifacts.glob('7zpfm_*.ts'):
            if old.name not in files:
                old.unlink()
        for name, path in files.items():
            (artifacts / name).write_bytes(path.read_bytes())
        value = build_manifest(directory, artifacts, 'ts')
        (artifacts / 'catalogue-manifest.json').write_text(
            json.dumps(value, indent=2, ensure_ascii=False) + '\n', encoding='utf-8')
    value = json.loads((artifacts / 'catalogue-manifest.json').read_text())
    verify_artifacts(value, artifacts)
    expected = {**source, 'artifact_format': 'ts',
                'artifacts': {name: file_hash(path) for name, path in files.items()}}
    if value != expected:
        raise ValueError('native translation source/manifest mismatch')
    return value


def save_or_check(path, text, check):
    if check:
        if not path.exists() or path.read_text(encoding='utf-8') != text:
            raise ValueError('stale output: ' + str(path))
    else:
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    sub = parser.add_subparsers(dest='command', required=True)
    for command in ('merge', 'manifest'):
        p = sub.add_parser(command)
        p.add_argument('--directory', type=Path, default=HERE)
        p.add_argument('--check', action='store_true')
    for command in ('report', 'quality'):
        p = sub.add_parser(command)
        p.add_argument('catalogue', type=Path)
        p.add_argument('--template', type=Path, default=HERE / 'merged_en.ts')
    p = sub.add_parser('update')
    p.add_argument('catalogue', type=Path)
    p.add_argument('--template', type=Path, default=HERE / 'merged_en.ts')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--language', required=True)
    p = sub.add_parser('compare')
    p.add_argument('before', type=Path)
    p.add_argument('after', type=Path)
    p = sub.add_parser('build-manifest')
    p.add_argument('--directory', type=Path, default=HERE)
    p.add_argument('--artifacts', type=Path, required=True)
    p.add_argument('--extension', choices=('qm', 'ts'), required=True)
    p = sub.add_parser('verify')
    p.add_argument('artifacts', type=Path)
    p = sub.add_parser('native-copy')
    p.add_argument('--directory', type=Path, default=HERE)
    p.add_argument('--artifacts', type=Path, required=True)
    p.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.command == 'merge':
        value = merge([read(args.directory / n) for n in ('7zpfm_en.ts', 'native_en.ts')])
        save_or_check(args.directory / 'merged_en.ts', render(value), args.check)
    elif args.command == 'manifest':
        value = manifest(args.directory)
        save_or_check(args.directory / 'catalogue-manifest.json', json.dumps(value, indent=2, ensure_ascii=False) + '\n', args.check)
    elif args.command == 'report':
        print(json.dumps(report(read(args.template), read(args.catalogue)), indent=2, ensure_ascii=False))
    elif args.command == 'quality':
        result = quality(read(args.template), read(args.catalogue))
        print(json.dumps(result, indent=2, ensure_ascii=False))
        return 1 if result['problems'] else 0
    elif args.command == 'update':
        value = update(read(args.template), read(args.catalogue), args.language)
        save_or_check(args.output, render(value), False)
    elif args.command == 'compare':
        result = compare(json.loads(args.before.read_text()), json.loads(args.after.read_text()))
        print(json.dumps(result, indent=2))
        return 1 if result['changed'] else 0
    elif args.command == 'native-copy':
        native_copy(args.directory, args.artifacts, args.check)
    elif args.command == 'build-manifest':
        value = build_manifest(args.directory, args.artifacts, args.extension)
        save_or_check(args.artifacts / 'catalogue-manifest.json', json.dumps(value, indent=2, ensure_ascii=False) + '\n', False)
    else:
        value = json.loads((args.artifacts / 'catalogue-manifest.json').read_text())
        verify_artifacts(value, args.artifacts)
    return 0


if __name__ == '__main__':
    try:
        raise SystemExit(main())
    except (ValueError, KeyError, OSError, ET.ParseError) as error:
        raise SystemExit(str(error))
