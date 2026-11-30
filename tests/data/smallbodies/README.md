A tiny `scripts/bake-small-bodies.py` output (one or two objects per family; the NEO sample
integrated to every second year 1926–2126, sliced 30 epochs per file):

    python3 scripts/bake-small-bodies.py --mpcorb MPCORB.DAT.gz --comets CometEls.txt \
        --only "1,4,588,2060,134340,136199,433,99942,101955,65803,3200,1566,4179,1862,1P/Halley,2P/Encke" \
        --cad skip --neo-slice-epochs 30 --out tests/data/smallbodies

`horizons.json` holds JPL Horizons heliocentric ecliptic J2000 vectors for those objects
(`scripts/check-small-bodies-horizons.py --json`), which `tests/test_small_bodies.cpp` holds the
bake to: 0.01 AU for the NEOs over the century, except the three samples past a deep Earth
flyby (`afterDeepEncounter`).
