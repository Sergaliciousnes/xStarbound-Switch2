#!/usr/bin/env python3
"""Summarize world-memory snapshots without treating reserved bytes as live use."""
import argparse
import json
from pathlib import Path
import shlex


def parse_snapshots(text):
    records = []
    invalid = 0
    run = 1
    previous_event = 0
    for line in text.splitlines():
        marker = '[world-memory] '
        if marker not in line:
            continue
        try:
            fields = dict(word.split('=', 1) for word in shlex.split(line.split(marker, 1)[1]))
            for key in ('event', 'phase', 'charged', 'partial-retained', 'global-span-cache',
                        'assets-snapshot', 'sdk-free-lower-bound'):
                if key not in fields:
                    raise ValueError('truncated record')
            for key, value in list(fields.items()):
                if key != 'world' and value.isdigit():
                    fields[key] = int(value)
            for key in ('event', 'charged', 'partial-retained', 'global-span-cache',
                        'assets-snapshot', 'sdk-free-lower-bound'):
                fields[key] = int(fields[key])
                if fields[key] < 0:
                    raise ValueError('invalid unsigned measurement')
            event = int(fields['event'])
            if event <= previous_event:
                run += 1
            previous_event = event
            fields['run'] = run
            records.append(fields)
        except (ValueError, TypeError):
            invalid += 1
    return records, invalid


def mib(row, key, available='snapshot'):
    if not row.get(available) or key not in row:
        return '-'
    return f"{row[key] / 1048576:.1f}"


def lua_cache_mib(row):
    if not row.get('lua-cache-snapshot') or 'lua-code-capacity' not in row:
        return '-'
    prefix = '>=' if row.get('lua-caches-busy') or row.get('lua-caches-overflow') else ''
    return prefix + f"{row['lua-code-capacity'] / 1048576:.1f}"


def owner_mib(row, prefix):
    value = mib(row, prefix + '-bytes', 'retained-snapshot')
    if value != '-' and row.get(prefix + '-stale'):
        value = '~' + value
    return value


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('log', type=Path)
    parser.add_argument('--json', action='store_true')
    args = parser.parse_args()
    rows, invalid = parse_snapshots(args.log.read_text(encoding='utf-8-sig', errors='replace'))
    if args.json:
        print(json.dumps({'records': rows, 'invalid_records': invalid}, indent=2))
        return
    print('All byte columns are MiB. Thread cache covers only the named sampling thread.')
    print('Image payload excludes audio/JSON/fonts/metadata/GPU and may be truncated.')
    print('Run Event Thread Phase                           Backing  Partial   Global   Thread   Images SDK-free Spans Reuse Lua-code')
    for row in rows:
        thread = '-'
        if row.get('current-thread-heap'):
            thread = f"{(row.get('current-thread-free-blocks', 0) + row.get('current-thread-span-cache', 0)) / 1048576:.1f}"
        partial = mib(row, 'partial-retained') if row.get('partial-tracking') else '-'
        image = mib(row, 'image-payload', 'assets-snapshot')
        if row.get('assets-snapshot') and not row.get('image-payload-complete', 1):
            image = '>=' + image
        print(f"{row['run']:3} {row['event']:5} {str(row.get('thread', '-')):6} {row['phase']:31} "
              f"{mib(row, 'charged'):>8} {partial:>8} "
              f"{row.get('global-span-cache', 0) / 1048576:8.1f} {thread:>8} "
              f"{image:>8} "
              f"{mib(row, 'sdk-free-lower-bound', 'sdk-metrics'):>8} "
              f"{str(row.get('map-spans', '-')):>5} {str(row.get('reusable-spans', '-')):>5} {lua_cache_mib(row):>8}")
    print(f'Records: {len(rows)}; invalid/truncated: {invalid}')
    if any('retained-snapshot' in row for row in rows):
        print('Owner samples (MiB): ~ marks owners with samples older than 30 seconds.')
        print('Run Event Lua-VM Texture-CPU Client-tiles Server-tiles DB-cache')
        for row in rows:
            if 'retained-snapshot' not in row:
                continue
            values = [owner_mib(row, key) for key in ('lua-vm', 'texture-images', 'client-tiles', 'server-tiles')]
            print(f"{row['run']:3} {row['event']:5} " + ' '.join(f'{v:>12}' for v in values) +
                  f" {mib(row, 'db-bytes', 'db-snapshot'):>8}")
        print('Texture CPU payload can overlap asset images and other groups. Do not add these columns.')
    print('These categories are not a complete or atomic breakdown of live memory.')


if __name__ == '__main__':
    main()
