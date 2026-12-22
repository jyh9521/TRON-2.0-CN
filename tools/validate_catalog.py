#!/usr/bin/env python3
"""Validate the reference data contract; this is not a game/runtime validator."""

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys

from locale_policies import check_locale

ROOT_FIELDS = {'schema_version', 'locale', 'source_revision', 'strings'}
ENTRY_FIELDS = {
    'id', 'resource', 'context', 'text_role', 'source', 'source_sha256',
    'target', 'disposition', 'review', 'review_source_sha256', 'reason',
}
ROLES = {'story', 'dialogue', 'other', 'unknown'}
DISPOSITIONS = {'translated', 'intentional_empty', 'keep_source', 'untranslated'}
REVIEWS = {'draft', 'needs_review', 'reviewed', 'in_game_verified'}
APPROVED = {'reviewed', 'in_game_verified'}
SHA256 = re.compile(r'[0-9a-f]{64}\Z')
LOCALE = re.compile(r'[A-Za-z]{2,8}(?:-[A-Za-z0-9]{1,8})*\Z')


def source_digest(source):
    return hashlib.sha256(source.encode('utf-8')).hexdigest()


def unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ValueError(f'duplicate JSON key: {key}')
        result[key] = value
    return result


def reject_constant(value):
    raise ValueError(f'non-JSON numeric constant: {value}')


def read_catalog(path):
    return json.loads(
        Path(path).read_text(encoding='utf-8'),
        object_pairs_hook=unique_object,
        parse_constant=reject_constant,
    )


def validate_catalog(data, release=False):
    errors = []
    if not isinstance(data, dict):
        return ['catalog: expected an object']
    if set(data) != ROOT_FIELDS:
        errors.append('catalog: fields must match schema version 1')
    if type(data.get('schema_version')) is not int or data['schema_version'] != 1:
        errors.append('catalog: schema_version must be integer 1')
    for field in ('locale', 'source_revision'):
        if not isinstance(data.get(field), str) or not data[field].strip():
            errors.append(f'catalog: {field} must be a nonempty string')
        elif any(0xD800 <= ord(char) <= 0xDFFF for char in data[field]):
            errors.append(f'catalog: {field} contains an unpaired surrogate')
    valid_locale = isinstance(data.get('locale'), str) and LOCALE.fullmatch(data['locale'])
    if not valid_locale:
        errors.append('catalog: locale must use the documented hyphenated locale syntax')
    if not isinstance(data.get('strings'), list):
        return errors + ['catalog: strings must be an array']
    if release and not data['strings']:
        errors.append('catalog: empty catalog is not eligible for release data; report not_applicable instead')
    seen = set()
    for position, entry in enumerate(data['strings']):
        label = f'entry[{position}]'
        if not isinstance(entry, dict):
            errors.append(f'{label}: expected an object')
            continue
        if set(entry) != ENTRY_FIELDS:
            errors.append(f'{label}: fields must match schema version 1')
            continue
        text_fields = ('id', 'resource', 'context', 'text_role', 'source',
                       'source_sha256', 'disposition', 'review', 'reason')
        invalid_type = False
        for field in text_fields:
            if not isinstance(entry[field], str):
                errors.append(f'{label}: {field} must be a string')
                invalid_type = True
            elif any(0xD800 <= ord(char) <= 0xDFFF for char in entry[field]):
                errors.append(f'{label}: {field} contains an unpaired surrogate')
                invalid_type = True
        for field in ('target', 'review_source_sha256'):
            if entry[field] is not None and not isinstance(entry[field], str):
                errors.append(f'{label}: {field} must be a string or null')
                invalid_type = True
            elif isinstance(entry[field], str) and any(
                0xD800 <= ord(char) <= 0xDFFF for char in entry[field]
            ):
                errors.append(f'{label}: {field} contains an unpaired surrogate')
                invalid_type = True
        if invalid_type:
            continue
        label = entry['id'] or label
        if not entry['id'].strip() or not entry['resource'].strip():
            errors.append(f'{label}: id and resource must be nonempty')
        if entry['id'] in seen:
            errors.append(f'{label}: duplicate ID')
        seen.add(entry['id'])
        if entry['text_role'] not in ROLES:
            errors.append(f'{label}: invalid text_role')
        if entry['disposition'] not in DISPOSITIONS:
            errors.append(f'{label}: invalid disposition')
        if entry['review'] not in REVIEWS:
            errors.append(f'{label}: invalid review state')
        if not SHA256.fullmatch(entry['source_sha256']) or entry['source_sha256'] != source_digest(entry['source']):
            errors.append(f'{label}: source_sha256 mismatch')
        review_hash = entry['review_source_sha256']
        if review_hash is not None and not SHA256.fullmatch(review_hash):
            errors.append(f'{label}: invalid review_source_sha256')
        if entry['review'] in APPROVED and review_hash != entry['source_sha256']:
            errors.append(f'{label}: stale or missing review fingerprint')
        disposition, target = entry['disposition'], entry['target']
        if disposition == 'untranslated':
            if target is not None or entry['review'] in APPROVED:
                errors.append(f'{label}: untranslated requires null target and unapproved review')
        elif disposition == 'translated':
            if not isinstance(target, str) or not target.strip():
                errors.append(f'{label}: translated target must contain text')
        elif disposition == 'intentional_empty':
            if target != '' or not entry['reason'].strip():
                errors.append(f'{label}: intentional_empty requires empty target and reason')
        elif disposition == 'keep_source':
            if target != entry['source'] or not entry['reason'].strip():
                errors.append(f'{label}: keep_source requires exact source and reason')
        if release and (disposition == 'untranslated' or entry['review'] not in APPROVED or entry['text_role'] == 'unknown'):
            errors.append(f'{label}: not eligible for release data')
        if valid_locale:
            errors.extend(check_locale(data['locale'], entry))
    return errors


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('catalog', type=Path)
    parser.add_argument('--release', action='store_true', help='require reviewed data; not proof of game acceptance')
    args = parser.parse_args(argv)
    try:
        data = read_catalog(args.catalog)
        errors = validate_catalog(data, release=args.release)
    except (OSError, UnicodeError, ValueError) as exc:
        print(f'ERROR: {exc}', file=sys.stderr)
        return 2
    if errors:
        for error in errors:
            print(f'ERROR: {error}')
        print(f'FAIL: {len(errors)} catalog error(s)')
        return 1
    print(f"PASS: {len(data['strings'])} entries; locale={data['locale']}; mode={'release-data' if args.release else 'draft-data'}")
    print('NOTE: reference contract/style checks only; game acceptance requires separate evidence')
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
