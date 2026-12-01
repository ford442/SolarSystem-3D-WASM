#!/usr/bin/env python3
"""Bake the real star field: Gaia DR3 plus Hipparcos for the brightest (docs/ARCHITECTURE.md §15).

Writes the 16-byte star records src/astro/StarTiles.h reads, in magnitude layers cut on
HEALPix (NESTED) tiles:

    resource/sky/stars_base.bin          layer 0, G < 6, whole sky: committed and preloaded
    resource/sky/stars_base.names.json   proper names of layer-0 stars (from bright_stars.json)
    resource/stars/index.json            every layer and how many stars each tile holds
    resource/stars/L<k>/<pixel>.bin      a deeper layer's tile (deploy artifact, never committed)
    resource/stars/L<k>/<pixel>.ids      its stars' Gaia source_id (Hipparcos: -HIP), for picking

Layers: 0 G<6 (base), 1 6–8 (order 0, 12 tiles), 2 8–9.5 (order 1), 3 9.5–11 (order 2),
4 11–12 (order 3). Positions are J2000 at epoch J2000 (Gaia's J2016.0 and Hipparcos' J1991.25
moved by their proper motions). Parallaxes under 5σ are written as 0 ("at infinity").

Gaia is saturated above G ≈ 4, so stars brighter than that, and Hipparcos stars Gaia has no
counterpart for, come from the Hipparcos new reduction (van Leeuwen 2007), with V from the
Yale Bright Star Catalogue (resource/sky/bright_stars.json) where it matches, turned into G
with the Gaia DR3 G−V(BP−RP) relation.

The data come from a Gaia DR3 TAP mirror (default: ARI Heidelberg's GAVO service, which also
holds the Hipparcos table; --tap for another) through async jobs cached in --cache.

    python3 scripts/bake-gaia-tiles.py                     # G < 12, writes base + resource/stars/
    python3 scripts/bake-gaia-tiles.py --gmax 9.5          # Medium's depth only
    python3 scripts/bake-gaia-tiles.py --base-only         # refresh the committed base layer

Needs numpy. Gaia data: ESA/Gaia/DPAC, CC BY-SA 3.0 IGO; Hipparcos: ESA (1997), van Leeuwen (2007).
"""
from __future__ import annotations

import argparse
import csv
import hashlib
import io
import json
import struct
import sys
import time
import urllib.error
import urllib.parse
import urllib.request
from pathlib import Path

import numpy as np

ROOT = Path(__file__).resolve().parent.parent
FORMAT_VERSION = 1
RECORD = np.dtype([('ra', '<u4'), ('dec', '<i4'), ('plx', '<u2'), ('g', '<i2'), ('bprp', '<i2'), ('flags', '<u2')])
assert RECORD.itemsize == 16
HEADER = struct.Struct('<4sIIiBBHffI')
assert HEADER.size == 32
FLAG_HIPPARCOS, FLAG_NO_COLOUR, FLAG_NAMED = 1, 2, 4
ALL_SKY = -1

# (layer, order, gMin, gMax); layer 0 is the preloaded whole-sky base.
LAYERS = [(0, 0, -2.0, 6.0), (1, 0, 6.0, 8.0), (2, 1, 8.0, 9.5), (3, 2, 9.5, 11.0), (4, 3, 11.0, 12.0)]
GAIA_SLICES = [(-2.0, 6.0), (6.0, 8.0), (8.0, 9.5), (9.5, 10.5), (10.5, 11.0), (11.0, 11.5), (11.5, 12.0)]
DEFAULT_TAP = 'https://gaia.ari.uni-heidelberg.de/tap'
SATURATED_G = 4.0
MIN_PARALLAX_SNR = 5.0


# --- HEALPix (NESTED), a numpy copy of src/astro/HealPix.cpp ------------------------------

def _spread_bits(v):
    v = v.astype(np.uint64) & np.uint64(0xffffffff)
    for shift, mask in ((16, 0x0000ffff0000ffff), (8, 0x00ff00ff00ff00ff), (4, 0x0f0f0f0f0f0f0f0f),
                        (2, 0x3333333333333333), (1, 0x5555555555555555)):
        v = (v | (v << np.uint64(shift))) & np.uint64(mask)
    return v


def ang2pix_nest(order: int, z, phi):
    """HealPix::AngToPix over arrays (z = cos colatitude, phi longitude in radians)."""
    nside = 1 << order
    z = np.clip(np.asarray(z, dtype=float), -1.0, 1.0)
    za = np.abs(z)
    tt = np.mod(np.asarray(phi, dtype=float) / (np.pi / 2.0), 4.0)
    face = np.zeros(z.shape, dtype=np.int64)
    ix = np.zeros(z.shape, dtype=np.int64)
    iy = np.zeros(z.shape, dtype=np.int64)

    eq = za <= 2.0 / 3.0
    temp1 = nside * (0.5 + tt[eq])
    temp2 = nside * (z[eq] * 0.75)
    jp = (temp1 - temp2).astype(np.int64)
    jm = (temp1 + temp2).astype(np.int64)
    ifp = jp >> order
    ifm = jm >> order
    face[eq] = np.where(ifp == ifm, ifp | 4, np.where(ifp < ifm, ifp, ifm + 8))
    ix[eq] = jm & (nside - 1)
    iy[eq] = nside - (jp & (nside - 1)) - 1

    pol = ~eq
    ntt = np.minimum(3, tt[pol].astype(np.int64))
    tp = tt[pol] - ntt
    tmp = nside * np.sqrt(3.0 * (1.0 - za[pol]))
    jp = np.minimum((tp * tmp).astype(np.int64), nside - 1)
    jm = np.minimum(((1.0 - tp) * tmp).astype(np.int64), nside - 1)
    north = z[pol] >= 0.0
    face[pol] = np.where(north, ntt, ntt + 8)
    ix[pol] = np.where(north, nside - jm - 1, jp)
    iy[pol] = np.where(north, nside - jp - 1, jm)
    return (face << (2 * order)) + (_spread_bits(ix) | (_spread_bits(iy) << np.uint64(1))).astype(np.int64)


# --- TAP ---------------------------------------------------------------------------------

def http(url: str, data: dict | None = None, timeout: int = 300):
    body = urllib.parse.urlencode(data).encode() if data is not None else None
    request = urllib.request.Request(url, data=body, headers={'User-Agent': 'solarsystem-3d-wasm-baker'})
    return urllib.request.urlopen(request, timeout=timeout)


def tap_query(tap: str, adql: str, cache: Path, expect_rows: bool = True) -> str:
    """Run `adql` (sync, MAXREC raised) and return its CSV, cached by the query's hash.

    A service can cap a result without saying so in CSV, so each query is held to a COUNT(*)
    of the same FROM/WHERE and refused when rows are missing (split the slice finer then).
    Async jobs are not used: GAVO mirrors queue them and cap them lower than sync."""
    cache.mkdir(parents=True, exist_ok=True)
    path = cache / (hashlib.sha1((tap + adql).encode()).hexdigest()[:16] + '.csv')
    if path.exists():
        return path.read_text()
    print(f'  TAP: {adql[:110]}…', file=sys.stderr)
    with http(f'{tap}/sync', {'REQUEST': 'doQuery', 'LANG': 'ADQL', 'FORMAT': 'csv', 'QUERY': adql,
                              'MAXREC': '5000000'}, timeout=3600) as response:
        text = response.read().decode()
    if expect_rows:
        tail = adql[adql.upper().index(' FROM '):]
        with http(f'{tap}/sync', {'REQUEST': 'doQuery', 'LANG': 'ADQL', 'FORMAT': 'csv',
                                  'QUERY': 'SELECT COUNT(*) AS n' + tail}) as response:
            expected = int(response.read().decode().splitlines()[1])
        got = text.count('\n') - 1
        if got != expected:
            raise RuntimeError(f'TAP returned {got} of {expected} rows; split the query finer')
    path.write_text(text)
    return text


def read_csv(text: str):
    rows = list(csv.reader(io.StringIO(text)))
    header, body = rows[0], rows[1:]
    columns = {}
    for k, name in enumerate(header):
        values = [r[k] for r in body]
        try:
            columns[name] = np.array([float(v) if v not in ('', 'null', 'NaN') else np.nan for v in values])
        except ValueError:
            columns[name] = np.array(values)
    return columns


# --- Photometry --------------------------------------------------------------------------

def bv_from_bprp(c):
    """StarTiles::BvFromBpRp."""
    return -0.02 + 0.90 * c - 0.07 * c * c


def bprp_from_bv(bv):
    """The inverse of bv_from_bprp on its rising branch."""
    bv = np.clip(np.asarray(bv, dtype=float), -0.4, 2.2)
    a, b, c = -0.07, 0.90, -0.02 - bv
    return (-b + np.sqrt(np.maximum(b * b - 4 * a * c, 0.0))) / (2 * a)


def g_minus_v(bprp):
    """Gaia DR3 G − V as a function of BP − RP (Riello et al. 2021, Table C2)."""
    c = np.asarray(bprp, dtype=float)
    return -0.02704 + 0.01424 * c - 0.2156 * c * c + 0.01426 * c ** 3


# --- Assembly ----------------------------------------------------------------------------

def propagate(ra, dec, pmra, pmdec, years):
    """Move J-epoch positions by proper motion (pmra is μα*, mas/yr) over `years`."""
    pmra = np.nan_to_num(pmra)
    pmdec = np.nan_to_num(pmdec)
    cosd = np.maximum(np.cos(np.radians(dec)), 1e-6)
    return (ra + pmra / 3.6e6 / cosd * years) % 360.0, np.clip(dec + pmdec / 3.6e6 * years, -90.0, 90.0)


def load_bsc():
    data = json.loads((ROOT / 'resource' / 'sky' / 'bright_stars.json').read_text())
    values = np.array(data['data'], dtype=float).reshape(-1, 4)
    names = {int(k): v for k, v in data.get('names', {}).items()}
    return values[:, 0], values[:, 1], values[:, 2], names


def unit(ra, dec):
    r, d = np.radians(ra), np.radians(dec)
    return np.stack([np.cos(d) * np.cos(r), np.cos(d) * np.sin(r), np.sin(d)], axis=-1)


def nearest(src_ra, src_dec, ref_ra, ref_dec, max_arcsec):
    """For each source, the index of the nearest reference within max_arcsec (or -1)."""
    ref = unit(ref_ra, ref_dec)
    out = np.full(len(src_ra), -1, dtype=np.int64)
    limit = np.cos(np.radians(max_arcsec / 3600.0))
    src = unit(src_ra, src_dec)
    for start in range(0, len(src), 2048):
        dots = src[start:start + 2048] @ ref.T
        best = np.argmax(dots, axis=1)
        ok = dots[np.arange(len(best)), best] >= limit
        out[start:start + 2048] = np.where(ok, best, -1)
    return out


def gather(tap: str, gmax: float, cache: Path):
    """Every star brighter than gmax: arrays ra, dec, plx, g, bprp, flags, ids."""
    gaia_cols = []
    for lo, hi in GAIA_SLICES:
        if lo >= gmax:
            break
        text = tap_query(tap, 'SELECT source_id, ra, dec, parallax, parallax_over_error, pmra, pmdec, '
                              f'phot_g_mean_mag, bp_rp FROM gaiadr3.gaia_source WHERE phot_g_mean_mag >= {lo} '
                              f'AND phot_g_mean_mag < {min(hi, gmax)}', cache)
        gaia_cols.append(read_csv(text))
    gaia = {k: np.concatenate([c[k] for c in gaia_cols]) for k in gaia_cols[0]}
    gaia['source_id'] = gaia['source_id'].astype(np.int64) if gaia['source_id'].dtype != object else \
        np.array([int(v) for v in gaia['source_id']], dtype=np.int64)
    hip = read_csv(tap_query(tap, 'SELECT hip, ra, dec, plx, e_plx, pmra, pmdec, hpmag, b_v FROM hipparcos', cache))
    neighbours = read_csv(tap_query(tap, 'SELECT source_id, original_ext_source_id FROM '
                                         'gaiadr3.hipparcos2_best_neighbour', cache))
    neighbour_hips = set(int(h) for h in neighbours['original_ext_source_id'])
    hip_of_gaia = dict(zip((int(s) for s in neighbours['source_id']), (int(h) for h in neighbours['original_ext_source_id'])))
    print(f'  {len(gaia["ra"])} Gaia stars, {len(hip["hip"])} Hipparcos, {len(neighbour_hips)} cross-matched',
          file=sys.stderr)

    # Hipparcos takes over where Gaia saturates, and adds the stars Gaia does not have.
    gaia_hip = np.array([hip_of_gaia.get(int(s), 0) for s in gaia['source_id']], dtype=np.int64)
    saturated = gaia['phot_g_mean_mag'] < SATURATED_G
    replaced_hips = set(int(h) for h in gaia_hip[saturated & (gaia_hip > 0)])
    keep = ~(saturated & (gaia_hip > 0))
    hip_numbers = hip['hip'].astype(np.int64)
    take_hip = np.array([(h in replaced_hips) or (h not in neighbour_hips) for h in hip_numbers])

    # Hipparcos magnitudes: V from the BSC where a star matches, else Hp; then G from V.
    h_ra, h_dec = propagate(hip['ra'][take_hip], hip['dec'][take_hip], hip['pmra'][take_hip], hip['pmdec'][take_hip],
                            2000.0 - 1991.25)
    h_bv = np.nan_to_num(hip['b_v'][take_hip], nan=0.6)
    h_bprp = bprp_from_bv(h_bv)
    v = hip['hpmag'][take_hip] - 0.05 - 0.15 * h_bv  # rough Hp → V where the BSC has no match
    bsc_ra, bsc_dec, bsc_v, _names = load_bsc()
    match = nearest(h_ra, h_dec, bsc_ra, bsc_dec, 60.0)
    matched = (match >= 0)
    matched_v = np.where(matched, bsc_v[np.maximum(match, 0)], np.nan)
    use_bsc = matched & (np.abs(matched_v - v) < 0.8)
    v = np.where(use_bsc, matched_v, v)
    h_g = v + g_minus_v(h_bprp)
    h_plx = hip['plx'][take_hip]
    h_snr = h_plx / np.maximum(hip['e_plx'][take_hip], 1e-6)
    hipparcos = {
        'ra': h_ra, 'dec': h_dec, 'plx': np.where((h_plx > 0) & (h_snr > MIN_PARALLAX_SNR), h_plx, 0.0),
        'g': h_g, 'bprp': h_bprp, 'flags': np.full(len(h_ra), FLAG_HIPPARCOS, dtype=np.uint16),
        'id': -hip_numbers[take_hip],
    }
    g_ra, g_dec = propagate(gaia['ra'][keep], gaia['dec'][keep], gaia['pmra'][keep], gaia['pmdec'][keep], -16.0)
    g_plx = gaia['parallax'][keep]
    g_snr = gaia['parallax_over_error'][keep]
    g_bprp = gaia['bp_rp'][keep]
    gaia_part = {
        'ra': g_ra, 'dec': g_dec,
        'plx': np.where((g_plx > 0) & (np.nan_to_num(g_snr) > MIN_PARALLAX_SNR), g_plx, 0.0),
        'g': gaia['phot_g_mean_mag'][keep], 'bprp': np.nan_to_num(g_bprp, nan=0.82),
        'flags': np.where(np.isnan(g_bprp), FLAG_NO_COLOUR, 0).astype(np.uint16),
        'id': gaia['source_id'][keep],
    }
    # The same star twice: a Hipparcos stand-in and a Gaia entry the cross-match table does not
    # pair with it. Drop the Gaia one when it is within 5" and 1 mag (wide doubles keep both).
    bright = np.nonzero(gaia_part['g'] < 9.0)[0]
    twin = nearest(gaia_part['ra'][bright], gaia_part['dec'][bright], hipparcos['ra'], hipparcos['dec'], 5.0)
    same = (twin >= 0) & (np.abs(gaia_part['g'][bright] - hipparcos['g'][np.maximum(twin, 0)]) < 1.0)
    drop = np.zeros(len(gaia_part['ra']), dtype=bool)
    drop[bright[same]] = True
    gaia_part = {k: v[~drop] for k, v in gaia_part.items()}
    print(f'  {int(np.sum(same))} Gaia duplicates of Hipparcos stand-ins dropped', file=sys.stderr)
    stars = {k: np.concatenate([gaia_part[k], hipparcos[k]]) for k in gaia_part}
    inside = stars['g'] < gmax
    stars = {k: v[inside] for k, v in stars.items()}
    order = np.argsort(stars['g'], kind='stable')
    print(f'  {len(order)} stars after the merge ({int(np.sum(stars["flags"] & FLAG_HIPPARCOS))} from Hipparcos)',
          file=sys.stderr)
    return {k: v[order] for k, v in stars.items()}


def encode(stars, flags_extra=None):
    rec = np.zeros(len(stars['ra']), dtype=RECORD)
    ra_units = np.round(np.mod(stars['ra'], 360.0) / 360.0 * 4294967296.0)
    rec['ra'] = np.where(ra_units >= 4294967296.0, 0, ra_units).astype(np.uint32)
    rec['dec'] = np.round(np.clip(stars['dec'], -90, 90) / 90.0 * 2147483647.0).astype(np.int32)
    rec['plx'] = np.clip(np.round(stars['plx'] * 50.0), 0, 65535).astype(np.uint16)
    rec['g'] = np.clip(np.round(stars['g'] * 1000.0), -32768, 32767).astype(np.int16)
    rec['bprp'] = np.clip(np.round(stars['bprp'] * 1000.0), -32768, 32767).astype(np.int16)
    rec['flags'] = stars['flags'] | (flags_extra if flags_extra is not None else 0)
    return rec


def tile_bytes(records, layer, order, pixel, g_min, g_max):
    return HEADER.pack(b'SSST', FORMAT_VERSION, len(records), pixel, layer, order, 0, g_min, g_max, 0) + \
        records.tobytes()


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--tap', default=DEFAULT_TAP, help='TAP service base URL (async + sync under it)')
    parser.add_argument('--gmax', type=float, default=12.0)
    parser.add_argument('--cache', type=Path, default=ROOT / 'build-data' / 'gaia-cache')
    parser.add_argument('--out', type=Path, default=ROOT / 'resource' / 'stars')
    parser.add_argument('--base-out', type=Path, default=ROOT / 'resource' / 'sky' / 'stars_base.bin')
    parser.add_argument('--base-only', action='store_true', help='write the committed base layer only')
    args = parser.parse_args(argv)

    stars = gather(args.tap, args.gmax, args.cache)
    vec = unit(stars['ra'], stars['dec'])

    # Layer 0: the whole sky in one file, with names.
    base_g_max = LAYERS[0][3]
    base = stars['g'] < base_g_max
    base_stars = {k: v[base] for k, v in stars.items()}
    _bra, _bdec, _bv, bsc_names = load_bsc()
    named_bsc = sorted(bsc_names)
    names = {}
    if named_bsc:
        bsc_ra, bsc_dec, bsc_v, _ = load_bsc()
        idx = np.array(named_bsc)
        match = nearest(base_stars['ra'], base_stars['dec'], bsc_ra[idx], bsc_dec[idx], 60.0)
        taken = set()
        for star, m in enumerate(match):
            if m >= 0 and m not in taken and abs(base_stars['g'][star] - bsc_v[idx[m]]) < 1.0:
                names[star] = bsc_names[int(idx[m])]
                taken.add(m)
    named_flag = np.zeros(len(base_stars['ra']), dtype=np.uint16)
    for star in names:
        named_flag[star] = FLAG_NAMED
    records = encode(base_stars, named_flag)
    args.base_out.parent.mkdir(parents=True, exist_ok=True)
    args.base_out.write_bytes(tile_bytes(records, 0, 0, ALL_SKY, LAYERS[0][2], base_g_max))
    names_path = args.base_out.with_suffix('.names.json')
    names_path.write_text(json.dumps({
        'version': 1, 'source': 'Yale Bright Star Catalogue names (resource/sky/bright_stars.json), matched within 60"',
        'names': {str(k): v for k, v in sorted(names.items())}}, indent=0, ensure_ascii=False) + '\n',
        encoding='utf-8')
    print(f'Base layer: {len(records)} stars (G < {base_g_max}), {len(names)} named → {args.base_out}', file=sys.stderr)
    if args.base_only:
        return 0

    index_layers = [{'layer': 0, 'order': 0, 'gMin': LAYERS[0][2], 'gMax': base_g_max, 'count': int(len(records)),
                     'preloaded': 'resource/sky/stars_base.bin'}]
    args.out.mkdir(parents=True, exist_ok=True)
    for layer, order, g_min, g_max in LAYERS[1:]:
        if g_min >= args.gmax:
            break
        g_max = min(g_max, args.gmax)
        inside = (stars['g'] >= g_min) & (stars['g'] < g_max)
        pix = ang2pix_nest(order, vec[inside, 2], np.arctan2(vec[inside, 1], vec[inside, 0]))
        layer_stars = {k: v[inside] for k, v in stars.items()}
        layer_dir = args.out / f'L{layer}'
        layer_dir.mkdir(parents=True, exist_ok=True)
        for stale in layer_dir.glob('*'):
            stale.unlink()
        sizes = []
        for p in range(12 << (2 * order)):
            members = np.nonzero(pix == p)[0]  # already sorted by G
            sizes.append(int(len(members)))
            tile = {k: v[members] for k, v in layer_stars.items()}
            (layer_dir / f'{p}.bin').write_bytes(tile_bytes(encode(tile), layer, order, p, g_min, g_max))
            (layer_dir / f'{p}.ids').write_bytes(tile['id'].astype('<i8').tobytes())
        index_layers.append({'layer': layer, 'order': order, 'gMin': g_min, 'gMax': g_max, 'count': sum(sizes),
                             'tiles': sizes})
        print(f'Layer {layer}: {sum(sizes)} stars in {len(sizes)} tiles (G {g_min}–{g_max})', file=sys.stderr)
    (args.out / 'index.json').write_text(json.dumps({
        'format': 'ss-stars', 'version': FORMAT_VERSION,
        'source': 'Gaia DR3 (ESA/Gaia/DPAC, gaiadr3.gaia_source) with the Hipparcos new reduction '
                  '(van Leeuwen 2007) for G < 4 and stars Gaia lacks; via ' + args.tap,
        'epoch': 'J2000 positions at epoch J2000 (proper motion applied)',
        'layers': index_layers}, separators=(',', ':')) + '\n')
    return 0


if __name__ == '__main__':
    sys.exit(main())
