#!/usr/bin/env python3
"""Bake the real small-body population into resource/smallbodies/ (docs/ARCHITECTURE.md §15).

Reads the Minor Planet Center's MPCORB.DAT (every asteroid with an orbit, ~1.5 M) and
CometEls.txt, and JPL's close-approach API, and writes the compact binary chunks
src/astro/SmallBodyCatalog.h reads:

    resource/smallbodies/index.json            the chunk list (families, parts, slices, H edges)
    resource/smallbodies/<family>-<part>[-s<slice>].bin   32-byte records, epoch-major blocks
    resource/smallbodies/<family>-<part>.txt   readable designations, one line per record
    resource/smallbodies/close-approaches.json Earth approaches < 0.05 AU (JPL SBDB CAD API)

The output is a deploy artifact, never committed (like terrain tiles): run this by hand, then
publish resource/smallbodies/ next to the textures (README, "Deploy-only assets").

Near-Earth objects start from JPL's own orbit solutions (SBDB query API, the ones Horizons
propagates) and get osculating elements at many epochs (default: every second year from 1926 to
2126), integrated here with REBOUND's IAS15 against the Sun, planets, Moon, Ceres, Pallas and
Vesta (states from JPL Horizons at the MPCORB epoch, cached) plus solar GR (REBOUNDx), so the
renderer's two-body solve never runs more than half a step from elements valid for the date:
a century of scrubbing stays within 0.01 AU of Horizons except after a deep planetary
encounter amplifies what is not modelled (scripts/check-small-bodies-horizons.py).
Everything else keeps the MPCORB epoch (two-body, which is what the belt needs to look right).

    python3 scripts/bake-small-bodies.py --download            # fetch MPCORB, comets, CAD; full bake
    python3 scripts/bake-small-bodies.py --mpcorb MPCORB.DAT.gz --comets CometEls.txt
    python3 scripts/bake-small-bodies.py ... --no-nbody        # every family single-epoch (fast)
    python3 scripts/bake-small-bodies.py ... --only 433,99942,101955 --out /tmp/sample

Needs numpy; `rebound` and `reboundx` (pip install rebound reboundx) for the NEO epochs.
"""
from __future__ import annotations

import argparse
import datetime as dt
import gzip
import io
import json
import math
import multiprocessing
import os
import struct
import sys
import time
import urllib.parse
import urllib.request
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
FORMAT_VERSION = 1
RECORD = struct.Struct('<ffffHHHhIBBH')  # SmallBodies::Record, 32 bytes
assert RECORD.size == 32
HEADER_BYTES = 16

K_GAUSS = 0.01720209895  # Gaussian gravitational constant, rad/day (MPC's two-body motion)
MU_SUN = K_GAUSS * K_GAUSS  # AU^3/day^2

FAMILIES = ['mba', 'neo', 'trojan', 'centaur', 'tno', 'comet']
FLAG_PHA, FLAG_NEO, FLAG_COMET = 1, 2, 4

MPCORB_URL = 'https://minorplanetcenter.net/iau/MPCORB/MPCORB.DAT.gz'
COMETS_URL = 'https://minorplanetcenter.net/iau/MPCORB/CometEls.txt'
CAD_URL = 'https://ssd-api.jpl.nasa.gov/cad.api'
HORIZONS_URL = 'https://ssd.jpl.nasa.gov/api/horizons.api'

# DE440 GM values (AU^3/day^2) for the bodies integrated against; Earth and Moon split from
# the Earth-Moon barycentre's with EMRAT. Horizons ids for their states.
GM_SUN = 0.295912208284119560e-03
EMRAT = 81.3005682214972154
GM_EMB = 0.899701139294734660e-09
MASSIVE = [
    ('Sun', '10', GM_SUN),
    ('Mercury', '199', 0.491250019488931820e-10),
    ('Venus', '299', 0.724345233264411870e-09),
    ('Earth', '399', GM_EMB * EMRAT / (1.0 + EMRAT)),
    ('Moon', '301', GM_EMB / (1.0 + EMRAT)),
    ('Mars', '4', 0.954954882972581190e-10),
    ('Jupiter', '5', 0.282534582522579170e-06),
    ('Saturn', '6', 0.845970599337629030e-07),
    ('Uranus', '7', 0.129202656496823990e-07),
    ('Neptune', '8', 0.152435734788519390e-07),
    # The three largest asteroids (DE440 small-body GMs): they move NEO orbits by ~1e-4 AU a century.
    ('Ceres', '1;', 0.139643532470000000e-12),
    ('Pallas', '2;', 0.304685049820000000e-13),
    ('Vesta', '4;', 0.385480002709000000e-13),
]
C_AU_PER_DAY = 173.144632674240
SBDB_QUERY_URL = 'https://ssd-api.jpl.nasa.gov/sbdb_query.api'


# --- Dates -------------------------------------------------------------------------------

def jd_from_calendar(year: int, month: int, day: float) -> float:
    """Julian Date of a Gregorian calendar date (Meeus ch. 7)."""
    if month <= 2:
        year -= 1
        month += 12
    a = year // 100
    b = 2 - a + a // 4
    return math.floor(365.25 * (year + 4716)) + math.floor(30.6001 * (month + 1)) + day + b - 1524.5


def unpack_epoch(packed: str) -> float:
    """MPC packed date (K2669 = 2026 Jun 9.0 TT) → JD."""
    century = {'I': 1800, 'J': 1900, 'K': 2000, 'L': 2100}[packed[0]]
    year = century + int(packed[1:3])

    def digit(c: str) -> int:
        return int(c) if c.isdigit() else ord(c) - ord('A') + 10

    return jd_from_calendar(year, digit(packed[3]), digit(packed[4]))


def year_to_jd(year: float) -> float:
    return 2451545.0 + (year - 2000.0) * 365.25


# --- Parsing -----------------------------------------------------------------------------

def parse_float(text: str, default: float | None = None) -> float | None:
    text = text.strip()
    if not text:
        return default
    try:
        return float(text)
    except ValueError:
        return default


def parse_mpcorb(lines, only: set[str] | None = None):
    """MPCORB.DAT rows → dicts (angles in degrees). The header ends at the dashed line."""
    started = False
    for line in lines:
        if not started:
            started = line.startswith('-----')
            continue
        if len(line) < 103 or not line.strip():
            continue
        h = parse_float(line[8:13])
        if h is None:
            continue  # no magnitude: nothing to scale its point by
        name = line[166:194].strip() if len(line) > 166 else line[0:7].strip()
        number = 0
        if name.startswith('('):
            try:
                number = int(name[1:name.index(')')])
            except ValueError:
                number = 0
        if only is not None and str(number) not in only and name not in only:
            continue
        try:
            row = {
                'name': name,
                'number': number,
                'h': h,
                'g': parse_float(line[14:19], 0.15),
                'epoch': unpack_epoch(line[20:25]),
                'M': float(line[26:35]),
                'peri': float(line[37:46]),
                'node': float(line[48:57]),
                'incl': float(line[59:68]),
                'e': float(line[70:79]),
                'n': float(line[80:91]),
                'a': float(line[92:103]),
                'hexflags': int(line[161:165], 16) if len(line) >= 165 and line[161:165].strip() else 0,
            }
        except (ValueError, KeyError):
            continue
        if row['e'] >= 1.0 or row['a'] <= 0.0:
            continue
        yield row


def parse_comets(lines, epoch_jd: float, only: set[str] | None = None):
    """CometEls.txt rows (perihelion form) → the same dicts, mean anomaly at `epoch_jd`."""
    for line in lines:
        if len(line) < 103 or not line[14:18].strip():
            continue
        try:
            q = float(line[30:39])
            e = float(line[41:49])
            peri_time = jd_from_calendar(int(line[14:18]), int(line[19:21]), float(line[22:29]))
            row = {
                'peri': float(line[51:59]),
                'node': float(line[61:69]),
                'incl': float(line[71:79]),
            }
        except ValueError:
            continue
        name = line[102:158].strip()
        if only is not None and name not in only:
            continue
        # Hyperbolic, parabolic and near-parabolic orbits are passers-through: smallBodies.vs
        # solves the ellipse only (e < 0.999 keeps the float solve converged).
        if e >= 0.999 or q <= 0.0:
            continue
        a = q / (1.0 - e)
        n = K_GAUSS / a ** 1.5
        mean = math.degrees(n * (epoch_jd - peri_time)) % 360.0
        row.update({
            'name': name,
            'number': 0,
            'h': parse_float(line[91:95], 15.0),
            # MPC comet magnitudes: m = H + 5 log Δ + 2.5 G log r, so K1 = 2.5 G.
            'g': 2.5 * parse_float(line[96:100], 4.0),
            'epoch': epoch_jd,
            'M': mean,
            'e': e,
            'n': math.degrees(n),
            'a': a,
            'hexflags': 0,
            'comet': True,
        })
        yield row


def family_of(row) -> str:
    if row.get('comet'):
        return 'comet'
    a, e = row['a'], row['e']
    q = a * (1.0 - e)
    if q < 1.3:
        return 'neo'
    if a < 4.6:
        return 'mba'
    if a < 5.5:
        return 'trojan'
    if a < 30.1:
        return 'centaur'
    return 'tno'


def flags_of(row, family: str) -> int:
    flags = 0
    if family == 'comet':
        flags |= FLAG_COMET
    if family == 'neo' or row['hexflags'] & 0x0800:
        flags |= FLAG_NEO
    if row['hexflags'] & 0x8000:
        flags |= FLAG_PHA
    return flags


# --- Elements and records ----------------------------------------------------------------

def propagate_mean_anomaly(row, epoch_jd: float) -> float:
    """Mean anomaly (degrees) at `epoch_jd`: two-body, which is exact for the elements given."""
    return (row['M'] + row['n'] * (epoch_jd - row['epoch'])) % 360.0


def quantise(angle_deg: float, full_turn: bool) -> int:
    rad = math.radians(angle_deg)
    if full_turn:
        return int(round((rad % (2 * math.pi)) / (2 * math.pi) * 65535.0)) % 65535
    return max(0, min(65535, int(round(rad / math.pi * 65535.0))))


def pack_record(a, e, mean_deg, n_deg, incl_deg, node_deg, peri_deg, h, slope, number, flags) -> bytes:
    mean = math.radians(mean_deg % 360.0)
    if mean >= 2 * math.pi:
        mean = 0.0
    comet = bool(flags & FLAG_COMET)
    slope_byte = slope * 10.0 if comet else (slope + 0.5) * 100.0
    return RECORD.pack(
        a, e, mean, math.radians(n_deg),
        quantise(incl_deg, False), quantise(node_deg, True), quantise(peri_deg, True),
        max(-32768, min(32767, int(round(h * 500.0)))),
        number & 0xFFFFFFFF, flags, max(0, min(255, int(round(slope_byte)))), 0)


def elements_from_state(r, v, mu=MU_SUN):
    """Heliocentric state (AU, AU/day) → osculating elements (a, e, i, Ω, ω, M in degrees, n deg/day)."""
    r = np.asarray(r, dtype=float)
    v = np.asarray(v, dtype=float)
    rn = np.linalg.norm(r)
    h = np.cross(r, v)
    hn = np.linalg.norm(h)
    evec = np.cross(v, h) / mu - r / rn
    e = np.linalg.norm(evec)
    energy = 0.5 * np.dot(v, v) - mu / rn
    a = -mu / (2.0 * energy)
    incl = math.degrees(math.acos(max(-1.0, min(1.0, h[2] / hn))))
    node_vec = np.array([-h[1], h[0], 0.0])
    nn = np.linalg.norm(node_vec)
    node = math.degrees(math.atan2(h[0], -h[1])) % 360.0 if nn > 1e-14 else 0.0
    if e > 1e-10:
        if nn > 1e-14:
            peri = math.degrees(math.atan2(np.dot(np.cross(node_vec, evec), h) / hn, np.dot(node_vec, evec)))
        else:
            peri = math.degrees(math.atan2(evec[1], evec[0]))
        peri %= 360.0
        nu = math.atan2(np.dot(np.cross(evec, r), h) / hn, np.dot(evec, r))
    else:
        peri = 0.0
        nu = math.atan2(np.dot(np.cross(node_vec, r), h) / hn, np.dot(node_vec, r)) if nn > 1e-14 else math.atan2(r[1], r[0])
    if e >= 1.0 or a <= 0.0:
        return None
    eanom = 2.0 * math.atan2(math.sqrt(1.0 - e) * math.sin(nu / 2.0), math.sqrt(1.0 + e) * math.cos(nu / 2.0))
    mean = math.degrees(eanom - e * math.sin(eanom)) % 360.0
    n = math.degrees(math.sqrt(mu / a ** 3))
    return {'a': a, 'e': e, 'incl': incl, 'node': node, 'peri': peri, 'M': mean, 'n': n}


def state_from_elements(row, epoch_jd: float, mu=MU_SUN):
    """Elements (degrees) → heliocentric ecliptic state at `epoch_jd` (two-body)."""
    a, e = row['a'], row['e']
    mean = math.radians(propagate_mean_anomaly(row, epoch_jd))
    eanom = mean
    for _ in range(60):
        step = (eanom - e * math.sin(eanom) - mean) / (1.0 - e * math.cos(eanom))
        eanom -= step
        if abs(step) < 1e-15:
            break
    cos_e, sin_e = math.cos(eanom), math.sin(eanom)
    xp = a * (cos_e - e)
    yp = a * math.sqrt(1.0 - e * e) * sin_e
    n = math.sqrt(mu / a ** 3)
    rdot = n * a / (1.0 - e * cos_e)
    vxp = -rdot * sin_e
    vyp = rdot * math.sqrt(1.0 - e * e) * cos_e
    w, o, i = (math.radians(row[k]) for k in ('peri', 'node', 'incl'))
    cw, sw, co, so, ci, si = math.cos(w), math.sin(w), math.cos(o), math.sin(o), math.cos(i), math.sin(i)
    p = np.array([cw * co - sw * so * ci, cw * so + sw * co * ci, sw * si])
    q = np.array([-sw * co - cw * so * ci, -sw * so + cw * co * ci, cw * si])
    return xp * p + yp * q, vxp * p + vyp * q


# --- Horizons and the n-body epochs ------------------------------------------------------

def http_get(url: str, params: dict | None = None, timeout: int = 120) -> bytes:
    if params:
        url = url + '?' + urllib.parse.urlencode(params)
    request = urllib.request.Request(url, headers={'User-Agent': 'solarsystem-3d-wasm-baker'})
    with urllib.request.urlopen(request, timeout=timeout) as response:
        return response.read()


def horizons_vectors(command: str, jd: float, center: str = '500@0'):
    """Geometric state (AU, AU/day), ecliptic J2000, of `command` at TDB `jd`."""
    text = http_get(HORIZONS_URL, {
        'format': 'json', 'COMMAND': f"'{command}'", 'OBJ_DATA': 'NO', 'MAKE_EPHEM': 'YES',
        'EPHEM_TYPE': 'VECTORS', 'CENTER': f"'{center}'", 'TLIST': f"'{jd}'", 'REF_PLANE': 'ECLIPTIC',
        'REF_SYSTEM': 'J2000', 'VEC_TABLE': '2', 'OUT_UNITS': 'AU-D', 'CSV_FORMAT': 'YES', 'VEC_LABELS': 'NO',
    })
    result = json.loads(text)['result']
    block = result.split('$$SOE')[1].split('$$EOE')[0].strip().splitlines()[0]
    fields = [f.strip() for f in block.split(',')]
    x, y, z, vx, vy, vz = (float(f) for f in fields[2:8])
    return [x, y, z], [vx, vy, vz]


def massive_states(epoch_jd: float, cache_dir: Path):
    cache = cache_dir / f'massive-{epoch_jd:.1f}.json'
    if cache.exists():
        states = json.loads(cache.read_text())
        if all(name in states for name, _c, _gm in MASSIVE):
            return states
    states = {}
    for name, command, _gm in MASSIVE:
        print(f'  Horizons: {name} at JD {epoch_jd}', file=sys.stderr)
        states[name] = horizons_vectors(command, epoch_jd)
        time.sleep(0.5)
    cache_dir.mkdir(parents=True, exist_ok=True)
    cache.write_text(json.dumps(states))
    return states


def make_simulation(massive, gr=True):
    """Sun, planets, Moon and the big three asteroids at `massive`'s epoch (t = 0), GR on if REBOUNDx is there."""
    import rebound  # noqa: PLC0415
    sim = rebound.Simulation()
    sim.G = 1.0
    sim.integrator = 'ias15'
    for name, _command, gm in MASSIVE:
        (x, y, z), (vx, vy, vz) = massive[name]
        sim.add(m=gm, x=x, y=y, z=z, vx=vx, vy=vy, vz=vz)
    sim.N_active = len(MASSIVE)
    sim.testparticle_type = 0
    extras = None
    if gr:
        try:
            import reboundx  # noqa: PLC0415
            extras = reboundx.Extras(sim)
            force = extras.load_force('gr')
            extras.add_force(force)
            force.params['c'] = C_AU_PER_DAY
        except ImportError:
            extras = None
    return sim, extras


def integrate_batch(args):
    """Integrate NEOs that share an epoch to every output epoch: elements per epoch (None if lost)."""
    rows, epoch_jd, out_epochs, massive = args
    results = [[None] * len(out_epochs) for _ in rows]
    order_back = [k for k in range(len(out_epochs)) if out_epochs[k] < epoch_jd][::-1]
    order_fwd = [k for k in range(len(out_epochs)) if out_epochs[k] >= epoch_jd]
    for direction, order in ((-1, order_back), (1, order_fwd)):
        if not order:
            continue
        sim, _extras = make_simulation(massive)
        sun_r = np.array(massive['Sun'][0])
        sun_v = np.array(massive['Sun'][1])
        for row in rows:
            r, v = state_from_elements(row, row['epoch'])
            r = r + sun_r
            v = v + sun_v
            sim.add(m=0.0, x=r[0], y=r[1], z=r[2], vx=v[0], vy=v[1], vz=v[2])
        if direction < 0:
            sim.dt = -1.0
        for k in order:
            sim.integrate(out_epochs[k] - epoch_jd, exact_finish_time=1)
            sun = sim.particles[0]
            for j in range(len(rows)):
                p = sim.particles[len(MASSIVE) + j]
                results[j][k] = elements_from_state([p.x - sun.x, p.y - sun.y, p.z - sun.z],
                                                    [p.vx - sun.vx, p.vy - sun.vy, p.vz - sun.vz])
    return results


def to_standard_epoch(args):
    """Phase 1: carry rows that share an epoch of their own to the standard epoch.

    The massive bodies start from Horizons' states at the standard epoch, run (alone) to the
    rows' epoch, where the rows join them; then everything runs back. Returns each row with its
    osculating elements at the standard epoch (None where an orbit became unbound)."""
    rows, epoch_jd, standard_jd, massive_std = args
    sim, _extras = make_simulation(massive_std)
    sim.integrate(epoch_jd - standard_jd, exact_finish_time=1)
    sun = sim.particles[0]
    sun_r = np.array([sun.x, sun.y, sun.z])
    sun_v = np.array([sun.vx, sun.vy, sun.vz])
    for row in rows:
        r, v = state_from_elements(row, row['epoch'])
        r = r + sun_r
        v = v + sun_v
        sim.add(m=0.0, x=r[0], y=r[1], z=r[2], vx=v[0], vy=v[1], vz=v[2])
    sim.integrate(0.0, exact_finish_time=1)
    sun = sim.particles[0]
    out = []
    for j, row in enumerate(rows):
        p = sim.particles[len(MASSIVE) + j]
        el = elements_from_state([p.x - sun.x, p.y - sun.y, p.z - sun.z], [p.vx - sun.vx, p.vy - sun.vy, p.vz - sun.vz])
        if el is None:
            out.append(None)
            continue
        moved = dict(row)
        moved.update(el)
        moved['epoch'] = standard_jd
        out.append(moved)
    return out


def run_pool(function, jobs, workers, label, sizes):
    started = time.time()
    done = 0
    if workers > 1 and len(jobs) > 1:
        with multiprocessing.Pool(workers) as pool:
            for size, result in zip(sizes, pool.imap(function, jobs)):
                done += size
                print(f'  {label}: {done}/{sum(sizes)} ({time.time() - started:.0f} s)', file=sys.stderr)
                yield result
    else:
        for size, job in zip(sizes, jobs):
            result = function(job)
            done += size
            print(f'  {label}: {done}/{sum(sizes)} ({time.time() - started:.0f} s)', file=sys.stderr)
            yield result


def nbody_epochs(rows, standard_jd, out_epochs, cache_dir, workers, batch):
    """Per row, its elements at every output epoch.

    Phase 1 brings the rows whose orbit has an epoch of its own (a third of JPL's NEOs, over
    thousands of epochs) to the standard epoch, a short run each; phase 2 integrates everything
    from there through the century in batches that share one set of planets."""
    massive = massive_states(standard_jd, cache_dir)
    groups = {}
    for index, row in enumerate(rows):
        if abs(row['epoch'] - standard_jd) > 1e-6:
            groups.setdefault(round(row['epoch'], 6), []).append(index)
    rows = list(rows)
    lost = set()
    if groups:
        jobs = [([rows[m] for m in members], epoch, standard_jd, massive) for epoch, members in sorted(groups.items())]
        owners = [members for _epoch, members in sorted(groups.items())]
        print(f'  phase 1: {sum(len(m) for m in owners)} NEOs over {len(owners)} epochs to JD {standard_jd}',
              file=sys.stderr)
        for members, moved in zip(owners, run_pool(to_standard_epoch, jobs, workers, 'to standard epoch',
                                                   [len(m) for m in owners])):
            for m, row in zip(members, moved):
                if row is None:
                    lost.add(m)
                else:
                    rows[m] = row
    live = [i for i in range(len(rows)) if i not in lost]
    chunks = [live[i:i + batch] for i in range(0, len(live), batch)]
    jobs = [([rows[m] for m in chunk], standard_jd, out_epochs, massive) for chunk in chunks]
    results = [[None] * len(out_epochs) for _ in rows]
    for chunk, part in zip(chunks, run_pool(integrate_batch, jobs, workers, 'n-body', [len(c) for c in chunks])):
        for m, series in zip(chunk, part):
            results[m] = series
    return results


def fetch_sbdb_neos(cache_dir: Path, refresh: bool = False):
    """Every NEO's JPL orbit (full precision, at its own epoch) from the SBDB query API.

    JPL's non-gravitational (Yarkovsky) terms are not integrated: a REBOUNDx force cannot carry
    them and a Python callback would replace REBOUNDx's GR, which matters far more (Apophis to
    5e-9 AU before its 2029 flyby with GR, 3e-7 without)."""
    cache = cache_dir / 'sbdb-neo.json'
    if refresh or not cache.exists():
        print('Fetching NEO orbits (JPL SBDB query API)', file=sys.stderr)
        cache_dir.mkdir(parents=True, exist_ok=True)
        cache.write_bytes(http_get(SBDB_QUERY_URL, {
            'fields': 'full_name,pdes,epoch,e,a,i,om,w,ma,n,H,G,pha',
            'sb-group': 'neo', 'full-prec': 'true'}, timeout=1800))
    payload = json.loads(cache.read_text())
    fields = payload['fields']
    rows = []
    for values in payload['data']:
        rec = dict(zip(fields, values))
        try:
            row = {k: float(rec[k]) for k in ('epoch', 'e', 'a', 'i', 'om', 'w', 'ma', 'n')}
        except (TypeError, ValueError):
            continue
        if rec['H'] is None or row['e'] >= 1.0 or row['a'] <= 0.0:
            continue
        full = rec['full_name'].strip()
        pdes = rec['pdes'].strip()
        if pdes.isdigit():
            # "433 Eros (A898 PA)" → "(433) Eros"; "99942 Apophis (2004 MN4)" → "(99942) Apophis"
            rest = full[len(pdes):].strip()
            label = rest.split(' (')[0].strip() if not rest.startswith('(') else rest.strip('()')
            name = f'({pdes}) {label}'
            number = int(pdes)
        else:
            name, number = pdes, 0
        rows.append({
            'name': name, 'number': number, 'h': float(rec['H']),
            'g': float(rec['G']) if rec['G'] is not None else 0.15,
            'epoch': row['epoch'], 'M': row['ma'], 'peri': row['w'], 'node': row['om'], 'incl': row['i'],
            'e': row['e'], 'n': row['n'], 'a': row['a'],
            'hexflags': 0x0800 | (0x8000 if rec.get('pha') == 'Y' else 0),
        })
    return rows


# --- Close approaches --------------------------------------------------------------------

def fetch_close_approaches(date_min: str, date_max: str, dist_max: float):
    payload = json.loads(http_get(CAD_URL, {
        'date-min': date_min, 'date-max': date_max, 'dist-max': str(dist_max), 'sort': 'date',
    }, timeout=600))
    fields = payload['fields']
    idx = {name: fields.index(name) for name in ('des', 'jd', 'dist', 'v_rel', 'h')}
    rows = []
    for row in payload.get('data', []):
        h = row[idx['h']]
        rows.append([row[idx['des']], round(float(row[idx['jd']]), 5), float(f"{float(row[idx['dist']]):.6g}"),
                     round(float(row[idx['v_rel']]), 3), float(h) if h is not None else 99.0])
    rows.sort(key=lambda r: r[1])
    return {
        'source': 'JPL SBDB close-approach data API (ssd-api.jpl.nasa.gov/cad.api), Earth, nominal distance',
        'dateMin': date_min, 'dateMax': date_max, 'distMaxAu': dist_max,
        'fields': ['des', 'jd', 'distAu', 'vRelKmS', 'h'], 'data': rows,
    }


# --- Writing -----------------------------------------------------------------------------

def h_edges(hs):
    count = len(hs)
    return [round(hs[(k * (count - 1)) // 16], 3) for k in range(17)]


def chunk_bytes(family: str, epochs, blocks) -> bytes:
    """blocks[k] = list of packed records at epochs[k] (same object order)."""
    head = bytearray(b'SSSB')
    head += struct.pack('<IIHBB', FORMAT_VERSION, len(blocks[0]), len(epochs), FAMILIES.index(family), 0)
    for epoch in epochs:
        head += struct.pack('<d', epoch)
    while len(head) % 16:
        head += b'\0'
    return bytes(head) + b''.join(b''.join(block) for block in blocks)


def write_family(out_dir: Path, family: str, rows, epoch_jd, part_size, chunks, nbody=None, slice_epochs=None):
    """rows sorted by H. nbody: per row, per epoch elements; slice_epochs: list of epoch lists."""
    for part, start in enumerate(range(0, len(rows), part_size)):
        part_rows = rows[start:start + part_size]
        hs = [r['h'] for r in part_rows]
        names_file = f'{family}-{part:03d}.txt'
        (out_dir / names_file).write_text(''.join(r['name'] + '\n' for r in part_rows), encoding='utf-8')
        if nbody is None:
            records = [pack_record(r['a'], r['e'], propagate_mean_anomaly(r, epoch_jd), r['n'], r['incl'],
                                   r['node'], r['peri'], r['h'], r['g'], r['number'], r['flags'])
                       for r in part_rows]
            data = chunk_bytes(family, [epoch_jd], [records])
            name = f'{family}-{part:03d}.bin'
            (out_dir / name).write_bytes(data)
            chunks.append({'file': name, 'names': names_file, 'family': family, 'part': part,
                           'count': len(part_rows), 'epochs': [epoch_jd], 'hMin': hs[0], 'hMax': hs[-1],
                           'hEdges': h_edges(hs), 'bytes': len(data)})
            continue
        part_nbody = nbody[start:start + part_size]
        all_epochs = [e for s in slice_epochs for e in s]
        for s, epochs in enumerate(slice_epochs):
            first = all_epochs.index(epochs[0])
            blocks = []
            for k, epoch in enumerate(epochs):
                block = []
                for r, series in zip(part_rows, part_nbody):
                    el = series[first + k]
                    if el is None:  # escaped or hyperbolic at this epoch: keep the catalogue orbit
                        el = {'a': r['a'], 'e': r['e'], 'M': propagate_mean_anomaly(r, epoch), 'n': r['n'],
                              'incl': r['incl'], 'node': r['node'], 'peri': r['peri']}
                    block.append(pack_record(el['a'], el['e'], el['M'], el['n'], el['incl'], el['node'],
                                             el['peri'], r['h'], r['g'], r['number'], r['flags']))
                blocks.append(block)
            data = chunk_bytes(family, epochs, blocks)
            name = f'{family}-{part:03d}-s{s:02d}.bin'
            (out_dir / name).write_bytes(data)
            prev_last = all_epochs[first - 1] if first > 0 else None
            last_index = first + len(epochs) - 1
            next_first = all_epochs[last_index + 1] if last_index + 1 < len(all_epochs) else None
            entry = {'file': name, 'names': names_file, 'family': family, 'part': part, 'count': len(part_rows),
                     'epochs': epochs, 'hMin': hs[0], 'hMax': hs[-1], 'hEdges': h_edges(hs), 'bytes': len(data)}
            if prev_last is not None:
                entry['validFrom'] = 0.5 * (prev_last + epochs[0])
            if next_first is not None:
                entry['validTo'] = 0.5 * (epochs[-1] + next_first)
            chunks.append(entry)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--mpcorb', type=Path, help='MPCORB.DAT or MPCORB.DAT.gz')
    parser.add_argument('--comets', type=Path, help='CometEls.txt')
    parser.add_argument('--download', action='store_true', help='fetch MPCORB.DAT.gz and CometEls.txt into --cache')
    parser.add_argument('--cache', type=Path, default=ROOT / 'build-data' / 'smallbodies-cache')
    parser.add_argument('--out', type=Path, default=ROOT / 'resource' / 'smallbodies')
    parser.add_argument('--part-size', type=int, default=65536)
    parser.add_argument('--neo-part-size', type=int, default=8192)
    parser.add_argument('--neo-years', default='1926:2126:2', help='START:END:STEP years of the NEO epochs')
    parser.add_argument('--neo-slice-epochs', type=int, default=10, help='epochs per NEO slice file')
    parser.add_argument('--no-nbody', action='store_true', help='NEOs single-epoch too (no rebound needed)')
    parser.add_argument('--neo-source', choices=['sbdb', 'mpcorb'], default='sbdb',
                        help="NEO orbits: JPL's (Horizons' own solutions, with non-grav terms) or MPCORB's")
    parser.add_argument('--workers', type=int, default=max(1, (os.cpu_count() or 2) - 1))
    parser.add_argument('--batch', type=int, default=64, help='NEOs per n-body simulation')
    parser.add_argument('--cad', choices=['fetch', 'skip'], default='fetch')
    parser.add_argument('--cad-file', type=Path, help='a close-approaches.json to copy instead of fetching')
    parser.add_argument('--only', help='comma-separated numbers or designations (samples and test fixtures)')
    parser.add_argument('--limit', type=int, help='at most this many objects per family (smoke runs)')
    args = parser.parse_args(argv)

    if args.download:
        args.cache.mkdir(parents=True, exist_ok=True)
        args.mpcorb = args.mpcorb or args.cache / 'MPCORB.DAT.gz'
        args.comets = args.comets or args.cache / 'CometEls.txt'
        for url, path in ((MPCORB_URL, args.mpcorb), (COMETS_URL, args.comets)):
            if not path.exists():
                print(f'Downloading {url}', file=sys.stderr)
                path.write_bytes(http_get(url, timeout=1800))
    if not args.mpcorb:
        parser.error('--mpcorb (or --download) is required')

    only = set(s.strip() for s in args.only.split(',')) if args.only else None
    opener = gzip.open if str(args.mpcorb).endswith('.gz') else open
    with opener(args.mpcorb, 'rt', encoding='ascii', errors='replace') as stream:
        rows = list(parse_mpcorb(stream, only))
    if not rows:
        print('No MPCORB rows parsed', file=sys.stderr)
        return 1
    # The standard epoch: the one most rows share (MPCORB re-epochs nearly everything to it).
    epochs = {}
    for r in rows:
        epochs[r['epoch']] = epochs.get(r['epoch'], 0) + 1
    epoch_jd = max(epochs, key=epochs.get)
    if args.comets and args.comets.exists():
        with open(args.comets, encoding='ascii', errors='replace') as stream:
            rows.extend(parse_comets(stream, epoch_jd, only))
    print(f'{len(rows)} objects, standard epoch JD {epoch_jd}', file=sys.stderr)

    by_family = {f: [] for f in FAMILIES}
    for r in rows:
        family = family_of(r)
        r['flags'] = flags_of(r, family)
        by_family[family].append(r)
    if args.neo_source == 'sbdb':
        # JPL's NEO orbits replace MPCORB's: they are the solutions Horizons propagates.
        sbdb = fetch_sbdb_neos(args.cache)
        if only is not None:
            sbdb = [r for r in sbdb if str(r['number']) in only or r['name'] in only]
        for r in sbdb:
            r['flags'] = flags_of(r, 'neo')
        print(f'  NEOs: {len(sbdb)} JPL orbits replace {len(by_family["neo"])} MPCORB rows', file=sys.stderr)
        by_family['neo'] = sbdb
    for family in FAMILIES:
        by_family[family].sort(key=lambda r: (r['h'], r['number'] or 1 << 31, r['name']))
        if args.limit:
            del by_family[family][args.limit:]

    args.out.mkdir(parents=True, exist_ok=True)
    for stale in list(args.out.glob('*.bin')) + list(args.out.glob('*.txt')):
        stale.unlink()
    chunks = []
    for family in FAMILIES:
        family_rows = by_family[family]
        if not family_rows:
            continue
        if family == 'neo' and not args.no_nbody:
            start, end, step = (float(v) for v in args.neo_years.split(':'))
            years = np.arange(start, end + 0.5 * step, step)
            out_epochs = [round(year_to_jd(y), 1) for y in years]
            slices = [out_epochs[i:i + args.neo_slice_epochs]
                      for i in range(0, len(out_epochs), args.neo_slice_epochs)]
            print(f'Integrating {len(family_rows)} NEOs to {len(out_epochs)} epochs '
                  f'({years[0]:.0f}-{years[-1]:.0f})', file=sys.stderr)
            nbody = nbody_epochs(family_rows, epoch_jd, out_epochs, args.cache, args.workers, args.batch)
            write_family(args.out, family, family_rows, epoch_jd, args.neo_part_size, chunks, nbody, slices)
        else:
            write_family(args.out, family, family_rows, epoch_jd, args.part_size, chunks)
        print(f'  {family}: {len(family_rows)}', file=sys.stderr)

    close_file = ''
    if args.cad_file:
        close_file = 'close-approaches.json'
        (args.out / close_file).write_bytes(args.cad_file.read_bytes())
    elif args.cad == 'fetch':
        print('Fetching close approaches (JPL CAD API)', file=sys.stderr)
        cad = fetch_close_approaches('1900-01-01', '2200-12-31', 0.05)
        close_file = 'close-approaches.json'
        (args.out / close_file).write_text(json.dumps(cad, separators=(',', ':')), encoding='utf-8')
        print(f'  {len(cad["data"])} approaches', file=sys.stderr)

    index = {
        'format': 'ss-smallbodies',
        'version': FORMAT_VERSION,
        'source': 'Minor Planet Center MPCORB.DAT and CometEls.txt; NEO epochs integrated with REBOUND '
                  '(IAS15) against JPL Horizons planet states; close approaches from JPL SBDB',
        'generated': dt.date.today().isoformat(),
        'standardEpochJd': epoch_jd,
        'closeApproaches': close_file,
        'families': {f: len(by_family[f]) for f in FAMILIES},
        'chunks': chunks,
    }
    (args.out / 'index.json').write_text(json.dumps(index, indent=1) + '\n', encoding='utf-8')
    total = sum(c['bytes'] for c in chunks)
    print(f'Wrote {len(chunks)} chunks ({total / 1e6:.1f} MB) to {args.out}', file=sys.stderr)
    return 0


if __name__ == '__main__':
    sys.exit(main())
