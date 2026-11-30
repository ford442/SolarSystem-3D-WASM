`L1-sample.bin`: HEALPix order-0 pixel 5 of layer 1 written by `scripts/bake-gaia-tiles.py`
(Gaia DR3, ESA/Gaia/DPAC), cut to G < 6.5 to stay small. `tests/test_star_tiles.cpp` checks that
every star lies in the pixel the C++ HEALPix code assigns, i.e. that the baker's numpy copy
agrees with `src/astro/HealPix.cpp`.
