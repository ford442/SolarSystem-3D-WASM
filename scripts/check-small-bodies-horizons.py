#!/usr/bin/env python3
"""Spot-check baked small bodies against JPL Horizons (docs/ARCHITECTURE.md §15).

Reads resource/smallbodies/ (or --dir) the way src/astro/SmallBodyCatalog.cpp does — the
slice valid for the date, the nearest epoch block, the quantised record, a two-body solve —
and compares the heliocentric ecliptic J2000 position with Horizons' at dates spread over the
baked century. Exits 1 if any sample is off by more than --tolerance AU (default 0.01).

    python3 scripts/check-small-bodies-horizons.py --objects 99942,101955,433 \
        --dates 1930-01-01,1975-06-15,2026-12-01,2029-04-13,2060-03-01,2120-07-01
    python3 scripts/check-small-bodies-horizons.py --json tests/data/smallbodies/horizons.json  # write refs

Needs numpy and network access to ssd.jpl.nasa.gov.
"""
from __future__ import annotations

import argparse
import importlib.util
import json
import math
import struct
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
RECORD = struct.Struct('<ffffHHHhIBBH')
HORIZONS_URL = 'https://ssd.jpl.nasa.gov/api/horizons.api'


def load_baker():
    spec = importlib.util.spec_from_file_location('bake_small_bodies', ROOT / 'scripts' / 'bake-small-bodies.py')
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def read_chunk(path: Path):
    data = path.read_bytes()
    assert data[:4] == b'SSSB', path
    _version, count, epochs, _family, _reserved = struct.unpack_from('<IIHBB', data, 4)
    epoch_list = list(struct.unpack_from(f'<{epochs}d', data, 16))
    offset = (16 + 8 * epochs + 15) & ~15
    return count, epoch_list, data, offset


def block_for(epochs, jd):
    best = 0
    for k, epoch in enumerate(epochs):
        if abs(epoch - jd) < abs(epochs[best] - jd):
            best = k
    return best


def position_au(record, dt_days):
    """SmallBodies::PositionAu in double from a packed record."""
    a, e, mean, n, incl, node, peri, _h, _number, _flags, _slope, _res = record
    i = incl / 65535.0 * math.pi
    o = node / 65535.0 * 2 * math.pi
    w = peri / 65535.0 * 2 * math.pi
    m = mean + n * dt_days
    m = (m + math.pi) % (2 * math.pi) - math.pi
    eanom = m + 0.85 * e * (1 if m >= 0 else -1)
    for _ in range(50):
        step = (eanom - e * math.sin(eanom) - m) / (1 - e * math.cos(eanom))
        eanom -= step
        if abs(step) < 1e-14:
            break
    xp = a * (math.cos(eanom) - e)
    yp = a * math.sqrt(1 - e * e) * math.sin(eanom)
    cw, sw, co, so, ci, si = math.cos(w), math.sin(w), math.cos(o), math.sin(o), math.cos(i), math.sin(i)
    p = (cw * co - sw * so * ci, cw * so + sw * co * ci, sw * si)
    q = (-sw * co - cw * so * ci, -sw * so + cw * co * ci, cw * si)
    return [xp * p[k] + yp * q[k] for k in range(3)]


def baked_position(directory: Path, index, name: str, jd: float):
    candidates = {}
    for chunk in index['chunks']:
        names = (directory / chunk['names']).read_text(encoding='utf-8').splitlines()
        if name not in names:
            continue
        row = names.index(name)
        key = (chunk['family'], chunk['part'])
        lo = chunk.get('validFrom', -1e300)
        hi = chunk.get('validTo', 1e300)
        distance = 0.0 if lo <= jd < hi else min(abs(jd - lo), abs(jd - hi))
        if key not in candidates or distance < candidates[key][0]:
            candidates[key] = (distance, chunk, row)
    if not candidates:
        return None
    _distance, chunk, row = min(candidates.values(), key=lambda c: c[0])
    count, epochs, data, offset = read_chunk(directory / chunk['file'])
    block = block_for(epochs, jd)
    record = RECORD.unpack_from(data, offset + (block * count + row) * RECORD.size)
    return position_au(record, jd - epochs[block]), epochs[block]


def horizons_position(command: str, jd: float):
    params = {
        'format': 'json', 'COMMAND': f"'{command}'", 'OBJ_DATA': 'NO', 'MAKE_EPHEM': 'YES',
        'EPHEM_TYPE': 'VECTORS', 'CENTER': "'500@10'", 'TLIST': f"'{jd}'", 'REF_PLANE': 'ECLIPTIC',
        'REF_SYSTEM': 'J2000', 'VEC_TABLE': '1', 'OUT_UNITS': 'AU-D', 'CSV_FORMAT': 'YES', 'VEC_LABELS': 'NO',
    }
    url = HORIZONS_URL + '?' + urllib.parse.urlencode(params)
    request = urllib.request.Request(url, headers={'User-Agent': 'solarsystem-3d-wasm-check'})
    with urllib.request.urlopen(request, timeout=120) as response:
        result = json.loads(response.read())['result']
    line = result.split('$$SOE')[1].split('$$EOE')[0].strip().splitlines()[0]
    fields = [f.strip() for f in line.split(',')]
    return [float(f) for f in fields[2:5]]


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--dir', type=Path, default=ROOT / 'resource' / 'smallbodies')
    parser.add_argument('--objects', default='99942,101955,433,65803,3200,1566,4179,1862',
                        help='MPC numbers (the names file line is "(N) Name")')
    parser.add_argument('--dates', default='1930-01-01,1955-07-01,1975-06-15,2000-01-01,2026-12-01,'
                                           '2029-04-13,2060-03-01,2090-09-15,2120-07-01')
    parser.add_argument('--tolerance', type=float, default=0.01, help='AU')
    parser.add_argument('--json', type=Path, help='also write the Horizons reference vectors here')
    args = parser.parse_args(argv)

    baker = load_baker()
    index = json.loads((args.dir / 'index.json').read_text())
    names_by_number = {}
    for chunk in index['chunks']:
        for line in (args.dir / chunk['names']).read_text(encoding='utf-8').splitlines():
            if line.startswith('('):
                names_by_number[line[1:line.index(')')]] = line
    worst = 0.0
    failures = 0
    references = []
    for number in args.objects.split(','):
        number = number.strip()
        name = names_by_number.get(number)
        if name is None:
            print(f'{number}: not in the bake', file=sys.stderr)
            failures += 1
            continue
        for date in args.dates.split(','):
            y, m, d = (int(v) for v in date.split('-'))
            jd = baker.jd_from_calendar(y, m, d)
            baked = baked_position(args.dir, index, name, jd)
            truth = horizons_position(f'{number};', jd)
            time.sleep(0.3)
            if baked is None:
                print(f'{name} {date}: not baked', file=sys.stderr)
                failures += 1
                continue
            position, epoch = baked
            error = math.dist(position, truth)
            worst = max(worst, error)
            ok = error <= args.tolerance
            failures += 0 if ok else 1
            print(f'{name:22s} {date}  |Δ| = {error:.6f} AU  (block epoch {epoch:.1f})  {"ok" if ok else "FAIL"}')
            references.append({'number': int(number), 'name': name, 'date': date, 'jd': jd, 'au': truth})
    print(f'worst {worst:.6f} AU over {len(references)} samples; tolerance {args.tolerance} AU')
    if args.json:
        args.json.write_text(json.dumps({
            'source': 'JPL Horizons API, geometric heliocentric (500@10) ecliptic J2000 vectors, AU, TDB',
            'samples': references}, indent=1) + '\n')
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
