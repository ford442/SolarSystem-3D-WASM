# AGENTS.md — AI agent notes

**Canonical project docs:** [README.md](README.md) (build, deploy, assets) and [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) (system design, loading, LOD).

This file only records environment-specific facts for automated agents (e.g. Cursor Cloud). Do not duplicate architecture here.

---

## Runnable targets (Cursor Cloud / Linux VM)

- **Web (WASM):** primary target for day-to-day work — `./build-web.sh`, then `cd web && npm run dev`.
- **Native Linux:** `./build.sh` now builds with system packages (see README apt list). Run from repo root: `./build/SolarSystem`. Full textures under `resource/textures/` are deploy artifacts; without them init may fail on skybox load. `scripts/golden-native.sh` stages a scratch `resource/` with stand-ins for them (and the moon/ring models), so it runs on a bare checkout; its `<out>/.root` is also a tree the binary can be run from by hand.

## Emscripten toolchain

- SDK path: `/content/build_space/emsdk` (v6.0.0; `.emsdk-version` is the one place the pin lives, and CI reads it). `build-web.sh` uses `emcc` if already on PATH, else auto-sources that path or `/root/emsdk`.
- Prebuilt deps persist in the snapshot: `external/glm/`, `external/assimp/build-wasm/lib/libassimp.a`.
- Rebuild WASM after C++ changes: `./build-web.sh` (copies artifacts to `web/src/` and `web/public/`).
- Skip emsdk sourcing if `emcc` is already on PATH: `./build-web.sh --no-emsdk`.

## Build / lint / run (web)

```bash
./build-web.sh                              # C++ → WASM Release (slow)
./build-web.sh --debug                      # Debug symbols (-O0 -g)
cd web && npx tsc                           # TypeScript check (closest to lint)
cd web && npm run dev                       # http://localhost:5173/solar-system/
cd web && npm run preview                   # http://localhost:4173/solar-system/
```

- Base path is `/solar-system/` — opening `/` alone 404s.
- TypeScript hot-reloads in dev; C++ requires `./build-web.sh` + browser refresh.
- Wipe `build-web/` when switching Debug↔Release or changing LTO/exception flags.
- Emscripten flag model / Wasm exceptions fallback: [docs/plans/PORTING_GUIDE.md](docs/plans/PORTING_GUIDE.md) §3b.
- Shaders, fonts, `resource/sky`, and atmosphere LUTs are `--preload-file`d into `SolarSystem.data`, so shader edits also need `./build-web.sh` on web.
- After changing `EMSCRIPTEN_KEEPALIVE` exports in `src/WasmExports.cpp`, run `cd web && npm run generate:wasm-exports` (regenerates `SolarSystem.d.ts` / `wasmBridge.exports.ts`). After editing `resource/planets.catalog.json`, run `npm run generate:planet-metadata` (also runs as `prebuild`). CI runs both with `:check`.

## Tests

```bash
# Native GoogleTest suite (tests/), incl. the AtmosphereLutsFresh check
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DSOLARSYSTEM_BUILD_TESTS=ON -B build-test
cmake --build build-test --target SolarSystemTests SolarSystemGlTests atmosphere_lut_baker
ctest --test-dir build-test --output-on-failure   # all three targets: without SolarSystemGlTests, ctest reports it as _NOT_BUILT
# or in one step (what CI runs; it skips the `gl.` tests, which need a GL 4.6 context):
cmake --workflow --preset native-tests

# Web smoke (Playwright, web/e2e/) against a production preview
cd web && npx tsc && npx vite build
npm run preview -- --host 127.0.0.1 &
SMOKE_TEST_URL=http://127.0.0.1:4173/solar-system/ npm run test:smoke
```

Details and manual checklists: [docs/plans/TESTING_GUIDE.md](docs/plans/TESTING_GUIDE.md).

## Runtime assets in this environment

- Git contains **4×4 placeholder** DDS files only. Full planet textures and the 6K skybox are deploy artifacts under `resource/textures/` (see [docs/ARCHITECTURE.md §6](docs/ARCHITECTURE.md#6-runtime-asset-hosting)).
- **Dev, preview, and production all default to same-origin assets** (`VITE_ASSET_BASE` unset → page base URL). Bundled placeholders live under `web/public/resource/textures_low/` after `./build-web.sh`.
- To test against a remote CDN: `VITE_ASSET_BASE=https://your-cdn.example/solar-system/VERSION/ npm run dev`
- COEP/CORS/CORP rules: [docs/CROSS_ORIGIN_HEADERS.md](docs/CROSS_ORIGIN_HEADERS.md). Vite dev/preview sets COEP+COOP on the app; use `npm run serve:mock-cdn` + `npm run verify:cross-origin` for subdomain CDN simulation.
- Without high-res assets deployed, expect: procedural **Sun**, 3D labels, camera navigation — planet surfaces and skybox may show placeholders or stay minimal.
- **FPS counter may read 0** when the tab is unfocused (`requestAnimationFrame` throttling). Move the mouse or press WASD to confirm the loop is alive.

## Quick test helpers

```js
// Browser console — teleport camera (heliocentric scene units, Sun at origin; doubles)
window.setCameraPose(x, y, z, yaw, pitch);  // yaw=0 → +X, yaw=90 → +Z
window.setQualityPreset(0);                 // 0=low, 1=medium, 2=full; no LOD upgrades on 0
window.getQualityPreset();                  // read the active preset
window.focusMission(0);                     // follow Voyager 1
window.startTour('inner-system');           // 60s guided tour
window.setObserveMode(true);                // Observe: ground-level sky view from Earth
window.setObserverSite(lat, lon);           // degrees; getObserveState() reads it back
```

Deep link straight into Observe: `?mode=observe&lat=..&lon=..` (also `az`, `el`, `fov`, `rate`; see `web/src/deepLink.ts`).

Planets load when the camera enters each manifest's activation radius (800–1500 units). Use teleport to trigger staged loading without flying across orbital distances.

## Agent constraints (do not violate)

1. Use `#ifdef __EMSCRIPTEN__` for web-specific code; never invert as the primary branch.
2. Never add a blocking `while` main loop on WASM — use `RunOneFrame()`.
3. Never spawn `std::thread` in the web build.
4. Never use geometry/compute shaders on web.
5. Never call `glUniform1d` on web — use `Shader::Set*Double`.
6. Never open HTML via `file://`.
7. Do not commit credentials; `web/deploy.py` reads from environment variables.

*Last updated: 2026-10-17*
