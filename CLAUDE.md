# CLAUDE.md

> **Canonical docs:** [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) (system design) and [README.md](README.md) (build, assets, deploy). This file is Claude Code–specific quick reference; do not treat it as the sole architecture source.

This file provides guidance to Claude Code (claude.ai/code) when working with code in this repository.

## Project Overview

SolarSystem-3D-WASM is a dual-target 3D Solar System visualization:
- **Native**: C++17 with OpenGL 4.6 graphics (Windows and Linux)
- **Web**: WebAssembly (via Emscripten) with WebGL 2, served with Vite + TypeScript

The project showcases advanced graphics techniques: atmospheric scattering, PCF shadows, ray-traced shadows, cloud layer shadows, lens flare, HDR rendering, and normal mapping.

## Building & Development

### Web Development

```bash
# From project root
cd web
npm install
npm run dev          # Dev server at http://localhost:5173/solar-system/ (base path; `/` alone 404s)
npm run build        # build-web.sh (WASM) + tsc + vite build; prebuild regenerates planet metadata
```

The Vite dev server hot-reloads TypeScript changes. For C++ changes, rebuild the WASM module separately.

`VITE_BASE=/other-path/` serves/builds the app under another base (default `/solar-system/`; staging uses `/solar-system-staging/`).
Every build emits `<base>version.json` (full commit, `dirty`, build time, toolchain) and logs `[Build] <sha> …` first thing in the
console. Releasing, deploying to staging and checking a deployment: [docs/RELEASE.md](docs/RELEASE.md). The Emscripten version is pinned
in `.emsdk-version` (CI reads it). `scripts/check-bundle-size.mjs` is the CI gate on artifact growth (>10 % over `scripts/bundle-size-baseline.json`).

### Web Build (Emscripten)

```bash
# Full web build (CMake + Emscripten + Vite)
bash build-web.sh [--no-emsdk]

# Requires Emscripten SDK:
# source /path/to/emsdk/emsdk_env.sh
```

The build script:
1. Runs `setup_web_dependencies.sh` to prepare dependencies
2. Invokes `emcmake cmake` to configure for Emscripten
3. Builds with `emmake make`
4. Deploys artifacts: `SolarSystem.js` → `web/src/`, `SolarSystem.wasm` and `SolarSystem.data` → `web/public/`

The CMakeLists.txt has separate configurations for EMSCRIPTEN vs native builds, using Emscripten ports for GLFW and FreeType only (no SDL, SDL_image or SDL_mixer on web — `SDL_image.h`, `IMG_Init` and `LoadWindowIcon` are native-only).

### Native Build (Windows / Linux)

```bash
./build.sh
# CMake + Ninja Release into build/; run ./build/SolarSystem from repo root
# (Windows copies required DLLs; Linux uses system packages, see README apt list)
```

### Tests

```bash
# Native GoogleTest suite (tests/); also builds the LUT baker for the AtmosphereLutsFresh ctest
cmake -G Ninja -DCMAKE_BUILD_TYPE=Release -DSOLARSYSTEM_BUILD_TESTS=ON -B build-test
cmake --build build-test --target SolarSystemTests SolarSystemGlTests atmosphere_lut_baker
ctest --test-dir build-test --output-on-failure   # all three targets: without SolarSystemGlTests, ctest reports it as _NOT_BUILT
# or in one step (what CI runs; it skips the `gl.` tests, which need a GL 4.6 context):
cmake --workflow --preset native-tests

# Web: Playwright smoke (web/e2e/) against `npm run preview`; see docs/plans/TESTING_GUIDE.md
cd web && npm run test:smoke   # starts the previews itself; strict collector, fixtures: docs/RELEASE.md "Browser verification"
cd web && SMOKE_LIVE_URL=https://host/solar-system-staging/ npm run test:smoke:live   # a deployment, no local server

# Native golden images: a refactor that should not change pixels must diff as identical
# (Low/Medium/Full under Xvfb; stand-ins are staged for the deploy-only assets)
scripts/golden-native.sh <base build>/SolarSystem /tmp/golden-a
scripts/golden-native.sh build/SolarSystem /tmp/golden-b
scripts/golden-compare.py /tmp/golden-a /tmp/golden-b --diff /tmp/golden-diff
```

WebGPU backend (opt-in): `scripts/setup-webgpu-toolchain.sh` once (Dawn + Tint + glslang into `external/webgpu`), then
`cmake --workflow --preset native-wgpu`; `SolarSystemWgpuTests` needs a Vulkan adapter (`VK_ICD_FILENAMES` → lavapipe or
SwiftShader) and, for the parity cases, GL 4.6 under Xvfb. `./build-web.sh --webgpu` adds the `SolarSystem-wgpu` binary.

CI also runs `npm run generate:planet-metadata:check` and `npm run generate:wasm-exports:check` (in `web/`). After adding/changing an `EMSCRIPTEN_KEEPALIVE` export in `src/WasmExports.cpp`, run `npm run generate:wasm-exports` to regenerate `web/src/SolarSystem.d.ts` and `wasmBridge.exports.ts`.
### Presets, checks and formatting

`CMakePresets.json` has `native-release` (what `build.sh` runs), `native-debug`, `native-tests`, `web-release`
and `web-debug`; `build-web.sh` wraps the web ones. All write `compile_commands.json`.
`cmake --workflow --preset native-tests` configures, builds and runs the unit tests.

- C++: `.clang-format` captures the existing style and CI checks only the lines a PR changes
  (`git clang-format origin/main`); `.clang-tidy` makes `cppcoreguidelines-owning-memory` and
  `misc-include-cleaner` errors, also on changed lines only (`clang-tidy-diff`). Warnings are errors in CI
  (`-DSOLARSYSTEM_WERROR=ON`, native and Emscripten). `scripts/check-source-rules.sh` bans `using namespace` in `src/`.
- Web: `npm run lint` (typescript-eslint strict-type-checked), `npm run format:check` (Prettier), `npm run test:unit`
  (Vitest), `npm run test:scripts` (the wasm-export generator). DOM lookups go through `web/src/dom.ts`
  `queryRequired(id, HTMLButtonElement)`, which throws a named error at startup if `index.html` drifts.
- Generated, never hand-edited: `resource/shaders-wgsl/` (gitignored; `tools/wgsl_shader_compiler`, the `wgsl_shaders` target or `scripts/build-wgsl-shaders.sh`), `resource/spaceweather/cmes.json` (`npm run generate:cme-list`), `web/src/SolarSystem.d.ts` signature blocks and `wasmBridge.exports.ts` (from the C
  declarations in `WasmExports.cpp`), `web/src/generated/planetIds.ts` (from `resource/systems/sol.catalog.json`).

## Code Architecture

### C++ Source Structure (`src/`)

**Core Modules**
- `main.cpp` — Application entry point
- `Application.h` — The `Application` class: lifecycle, the frame loop, window/input/audio, scene
  construction, the public API the page calls, and the module list. Subsystems with state of their
  own are owned objects with their own headers (ARCHITECTURE §7.1):
  - `IAppModule.h` — `IAppModule { Update(SimState&), Contribute(SceneSnapshot&) }` and `ModuleContext`
    (read-only references into Application). `RenderFrame` runs `MissionController`, `TerrainController`
    and `SpaceWeatherController` once a frame after the scene is placed; what they contribute to the
    snapshot is all the renderer sees of them. A new per-frame subsystem is a new module, not new
    `Application` members
  - `CameraController.h`, `Cinematics.h` (+ `GoldenCapture.h`), `FrameProfiler.h`, `SkyEventCache.h` — owned
    classes outside the module loop (camera steps bracket the input; captures are driven by the page)
  Application's own members are split across a few translation units by responsibility:
  - `Application.cpp` — lifecycle (ctor/dtor, `InitScene`/`InitSceneObjects`), `RunOneFrame`, the golden capture driver
  - `SceneFrame.cpp` — `UpdateScene` (placement, light boxes), `CullScene`, `BuildFrameSnapshot`, `RenderFrame`
  - `PlatformWindow.cpp` — GLFW/SDL/GL bring-up, window icon, resize, vsync, `Dispose`
  - `InputHandler.cpp` — polled input plus the mouse/scroll/key callbacks
  - `CameraController.h/.cpp` — per-frame camera navigation: co-moving anchor, altitude-scaled speed, the surface floor, clip planes (math in `core/CameraNavigation`)
  - `AudioPlayer.cpp` — native background music (SDL_mixer on Linux, irrKlang on Windows); web music is `web/src/music.ts`, C++ only reports `MusicDuckAmount()` via `onMusicDuck`
  - `RenderSettings.cpp` — quality/shadow presets, orbit scale mode, texture LOD manager
  - `StarSystemFactory.cpp` / `PlanetSystemLoader.cpp` — scene construction and staged web loading
  - `XrSession.cpp` — WebXR eye state and the stereo render pass (web only)
  - `GpuContextRestore.cpp` — `RestoreGpuContext` after a lost context (web `OnContextRestored`, native `GL_KHR_robustness` reset or `SOLARSYSTEM_LOSE_CONTEXT=<s>`), ARCHITECTURE §7.8
  - `ObserveMode.cpp` / `render/passes/ObservePasses.cpp` (+ `ObserveState.h`) — Observe mode: ground-level sky from a lat/lon and UTC instant, drawn in a separate true-angular-size pass (ARCHITECTURE §7.4)
- `WasmExports.cpp` / `JsBridge.cpp` — exported C API (cwrap) and C++→JS callbacks
  - `TerrainController.h/.cpp` (module) — terrain fetch hook, per-frame tile selection into the frame snapshot, the `[Terrain]` log line
  - `SceneQueries.cpp` — what web timelines call: body catalog / scene state JSON, surface queries, system preload, HUD mask; `Cinematics.h/.cpp` is `BeginCapture`/`StepCaptureFrame`/`EndCapture` and the golden readback (ARCHITECTURE §11.2)
  - `SpaceWeatherController.h/.cpp` (module) — evaluates `astro/SpaceWeather` each frame into `SpaceWeatherFrame` (snapshot), the solar-wind/Kp/CME controls and `GetSpaceWeatherJson` (ARCHITECTURE §13)
  - `MissionController.h/.cpp` (module) — the probe catalog (parsed in a job), mission focus/follow, each probe's position per frame
  - `SmallBodyController.h/.cpp`, `StarFieldController.h/.cpp` (modules) — the real asteroids/comets and Gaia star field (ARCHITECTURE §15): stream `resource/smallbodies/` and `resource/stars/` (deploy artifacts from `scripts/bake-small-bodies.py` / `bake-gaia-tiles.py`; `resource/sky/stars_base.bin` is committed and preloaded), plan the tier's budget, contribute `SmallBodyFrame`/`StarFieldFrame`; `SkyPicking.cpp` is the click → `sky-pick` pass → `IdPicker` readback → card round trip
- `Renderer.h` — The `Renderer` class: the draw passes and the GPU resources they own (shaders,
  shadow FBO, HDR, bloom chains, skybox, lens flare, text renderer, orbit/mission/magnetic-field
  overlay meshes), all private. `Application` holds one (`_renderer`). Every pass reads a
  `FrameContext` (`FrameContext.h`: `CameraView`, `SceneSnapshot`, `SimState`, display size, XR
  flag), which `Application::BuildFrameSnapshot` and the modules fill after `UpdateScene`. The
  renderer has no reference back to `Application`, and there is no global `SimState`: anything a
  pass needs goes into the snapshot.
  - **The frame is a graph** (ARCHITECTURE §7.5): `render/graph/FrameGraph` (GL-free) — passes declare versioned reads/writes of virtual resources; `Compile()` culls passes nothing consumes, orders them, aliases transients. `render/graph/FramePlan` (GL-free) declares this app's frame from a `Features` struct; `Renderer` implements its `PassSink`. A new pass is a `PassSink` method plus its declaration in `FramePlan::Build` with honest reads/writes — never a hand-placed call in the frame loop. A feature that is off must not declare its pass (`FramePlan.TurningAFeatureOffRemovesItsPasses`); a producer with no consumer is culled by the graph. Both are unit-tested (`test_frame_graph.cpp`, `test_frame_plan.cpp`)
  - `gfx/rhi/` — `CommandList` (+ `GlCommandList`): passes set target, clears, `PipelineState` and `BindGroup` through it. `PipelineState` fields are optional deltas: set exactly the GL state the pass needs, because later passes may rely on what an earlier one left (pixel-identical goldens depend on it). The graph opens each pass's GPU timer scope there, not by hand
  - `gfx/rhi/wgpu/` — the WebGPU backend (CMake `SOLARSYSTEM_WEBGPU`, off by default; ARCHITECTURE §7.9, `docs/plans/WEBGPU_BACKEND_PLAN.md`): `rhi::webgpu::CommandList` over the GL-free `PipelineTracker` (deltas → whole pipelines), `RenderPassPlanner` (clears → load ops) and `TimestampPairs`. Every pass still records through `GlCommandList` in this phase; a pass moved to WebGPU gets a `WgpuParity` test (ΔE < 2 vs GL). WebGPU renders y-flipped so targets keep GL's row order — don't "fix" a viewport or a readback for it
  - `Application::CullScene` drops components no view sees (bounding spheres vs `gfx/Frustum.h`) and orders the rest front to back; each light frustum's depth range is fitted to its component's bodies (ARCHITECTURE §7.5)
  - Scene objects hold no shader: a pass calls `SpaceObject::Draw(shader)` with the program it bound
  - `render/passes/` — `Renderer`'s members by pass family: `RendererSetup` (resources), `RendererFrame` (`DescribeFrame`/`RenderFrame`/`BeginView`), `ShadowPasses`, `ScenePasses` (bodies, terrain, eclipse), `ShellPasses` (atmospheres, clouds, rings), `StarPasses` (star, corona, glow, HDR composite, lens flare), `OverlayPasses` (field lines and their bloom, orbit/mission paths, XR rays, belts), `SpaceWeatherPasses`, `HudPasses`, `ObservePasses`
- `SystemModules.h` — Convenience headers bundling system includes

**Auxiliary Modules** (`Auxiliary_Modules/`)
- Graphics: `Shader`, `Mesh`, `MeshHolder`, `TextureImage2D`
- Camera system: `Camera` with acceleration/zoom, `FPS_Handler`
- Rendering: `ShadowMapFBO` (PCF/ray-traced shadows), `LensFlare`, `HDR`, `TextRenderer`
- Astronomy: `Ephemeris`, `LunarTheory` (Meeus ch. 47 Moon), `Observer` (GL-free horizon-frame maths), `StarCatalog` (BSC5 stars in `resource/sky/`), `SkyEvents`
- Async loading: `WebResourceFetcher` (Emscripten-specific async file loading via callback-based `emscripten_async_wget2`; the blocking `emscripten_wget_data` path is gone — see "No blocking fetches" below)
  - `render/passes/SpaceWeatherPasses.cpp` — `MagnetosphereUBO`, solar-wind particles (transform feedback; the `solar-wind-update` pass is culled when nothing draws them), auroral shells and their bloom, the photosphere permutation per tier
- `SystemModules.h` — Convenience headers bundling system includes (GL itself comes from `gfx/GlPlatform.h`)

**Subsystem folders** (ARCHITECTURE §7.2; there is no `Auxiliary_Modules/` any more)
- `core/` — `Log` (`LOG_*`), `Camera` (double world position) with acceleration/zoom, `CameraNavigation` (GL-free floor/speed/clip/anchor math), `FrameTimer`, `JobSystem` (`Jobs::Submit` → `Future`, ARCHITECTURE §7.7), `FrameProfile` (per-stage and per-pass-kind CPU/GPU times, `[FrameStats]`, `GetFrameStatsJson`)
- `gfx/` — every GL object: `GlHandle` (the only `glGen*`/`glDelete*`; tracked by `GpuResourceRegistry` for lost-context restore), `GpuTimer` (`GL_TIME_ELAPSED` per frame stage), `Shader`/`ShaderLibrary`/`ShaderSource`, `Mesh`/`MeshHolder`, `LineStripBatch`, `TextureImage2D`, `FloatLutTexture`, `ShadowMapFBO`, `HDR`, `FrameUniforms`, `TextureUnits.h`, `Frustum.h`, `GlCapabilities`
- `render/` — features built on `gfx/`: `LensFlare`, `TextRenderer`, orbit/mission/XR-pointer/magnetic-field renderers, field-line bloom
- `assets/` — `WebResourceFetcher` (callback-based `emscripten_async_wget2`; the blocking `emscripten_wget_data` path is gone — see "No blocking fetches" below), `TextureDecode` (GL-free DDS/KTX2 → `TexturePayload`, run in jobs), `UploadQueue` (per-frame upload byte budget), `ModelCache` (Assimp parse in a job → `MeshPayload`), `TextureLoadingQueue`, `TextureLODController`, `PlanetManifestLoader`, `TextureFormatSupport`, `BlockCompression`
- `render/terrain/` — cube-sphere height tiles for `render.terrain` bodies (Moon, Mars, Mercury, Earth): GL-free `CubeSphere`/`TerrainTile`/`TerrainQuadtree`/`TileCache`/`TerrainSystem` (unit-tested in `test_terrain_quadtree.cpp`) plus the GL `TerrainRenderer`; `TerrainController.cpp` runs it per frame, `terrain.vs`/`terrain.fs` share the catalog material through `common/planet_surface.glsl`. Tiles are baked offline (`scripts/bake-terrain-tiles.py`), never committed; Low never fetches one (ARCHITECTURE §11.3)
- `astro/` — GL-free: `Ephemeris`, `SkyEvents`, `Observer`, `LunarTheory`, `StarCatalog`, `MissionCatalog`, `MagneticField*` models, `SpaceWeather` (standoffs, Kp, ovals, sunspot cycle, CMEs; `tests/test_space_weather.cpp`), `SeatedView.h`, `SmallBodyCatalog` (32-byte orbit records, `ShaderPositionAu` mirrors `smallBodies.vs`, `PlanBudget`, close approaches), `StarTiles` + `HealPix` (16-byte star records, re-projection from another star), `SkyCards` (the pick card JSON); `tests/test_small_bodies.cpp` holds a baked fixture to JPL Horizons vectors
- `astro/flight/` — GL-free flight planner (ARCHITECTURE §14): `Lambert` (Izzo, multi-rev), `Porkchop` (job tiles), `Propagator` (universal-variable Kepler, DOPRI5 n-body against the ephemeris, SOI crossings, flyby/B-plane), `FlightPlan` (patched-conic legs, mission presets, residuals vs `resource/missions`), `Spacecraft` (date → scene position, stretched per leg so it lands on the drawn planet in both scales); `tests/test_flight.cpp`. `FlightController.h/.cpp` is its module; the craft draws in the `mission-paths` pass
- Headers carry no `using namespace`, and `Renderer.h` forward-declares the GPU helpers it holds by `unique_ptr` — include their headers in the `.cpp` that uses them. `scripts/check-source-rules.sh` and `scripts/check-gl-handles.sh` (CI) enforce both rules plus "no `std::cout`/`std::cerr` in `src/`"

**Solar System** (`Solar_System/`)
- Base classes:
  - `SpaceObject.h/cpp` — Abstract base for all celestial bodies
  - `Transformable.h/cpp` — Rotation/translation transformations
  - `Planet.h/cpp`, `Satellite.h/cpp`, `Star.h/cpp` — Specializations
  - `CatalogBody` / `CatalogSatellite` / `CatalogClouds` — catalog-driven construction (Mercury–Pluto, moons, cloud shells)
  - `CatalogMaterial.h/cpp` — the one `planetLighting` material binder (flags from `render.shaderFlags`, fixed texture units)
  
- Specific celestial bodies that still have dedicated classes:
  - `Sun/Sun.h/cpp` — Star with corona and lens flare
  - `Saturn_System/SaturnRing`, `Uranus_System/UranusRing` — ring meshes
  - Ring *numbers* live in `SystemVisuals.h`; atmosphere numbers are catalog data (`render.atmosphere`); everything else is a catalog row
  
- Atmosphere/rings:
  - `Atmosphere.h/cpp` — Atmospheric scattering (O'Neil shell, plus LUT path on Medium/Full); `AtmosphereModel.h/cpp` — physical model shared with the LUT baker
  - `ObserveSky.h/cpp` — Observe-mode sky (Sun, Moon, planets, stars, eclipse effects)
  - `PlanetaryRing.h/cpp`, `SaturnRing.h/cpp`, `UranusRing.h/cpp` — Ring rendering
  - `Clouds.h/cpp`, `OuterShell.h/cpp` — Cloud layer and outer atmospheric shells
  
- Scene: `SkyBox.h/cpp`, `SolarSystem.h` — High-level scene management

**3rd Party** (`3rdparty/`)
- `nv_dds.h/cpp` — DDS texture format loader

### Web Frontend (`web/`)

- `index.html` — Canvas and loading UI
- `src/main.ts` — just imports `src/bootstrap.ts`, the real entry point, which:
  1. Imports the Emscripten-generated `SolarSystem.js` module
  2. Sets up canvas and loading progress bar
  3. Exposes `updateLoadingProgress()` for C++ to call
  4. Configures module locateFile() to resolve WASM/data files under Vite's base path
  5. Initializes the module with canvas and callbacks
- `src/timeline.ts` / `timelinePlayer.ts` / `timelineEditor.ts` / `capture.ts` — cinematic timelines (`public/timelines/*.json`, `?timeline=`), their dock, and deterministic WebCodecs + mp4-muxer capture (ARCHITECTURE §11.2). `timeline.ts` is pure and unit-tested: `npm run test:unit` (Vitest, `src/**/*.test.ts`)
- `src/style.css` — Loading screen and UI styling
- `vite.config.ts` — Vite configuration for module/ES6 export compatibility
- `tsconfig.json` — TypeScript configuration
- `package.json` — Dependencies (Vite, TypeScript)

### Key Integration Points

**Progress Tracking (C++ ↔ Web)**
- C++ calls `Module['updateLoadingProgress'](loaded, total, failed)` from an `EM_ASM` block in `JsBridge.cpp` (same for `onSettingsChanged` / `updateStreamingProgress` / `onPlanetFocused` / `onNearestPlanetChanged` / `onMissionFocused`); `web/src/wasmCallbacks.ts` installs them on the module instance (`setModuleInstance`). The build is `MODULARIZE`, so there is no global `Module` — writing to `globalThis.Module` reaches nothing
- Bracket notation is load-bearing: Release links with `--closure 1`, which renames dotted property reads. A new bridge written as `Module.foo` is silently renamed and never fires in Release while working in Debug
- Web receives `WebResourceFetcher` events and updates progress bar

**Asset Resolution**
- Shaders, fonts, missions, sky and the baked atmosphere LUTs (`resource/atmosphere/`) preloaded into Emscripten virtual filesystem via `--preload-file`
- Textures lazy-loaded at runtime via `WebResourceFetcher`
- Web sets `window.__solarSystemAssetBase` for runtime asset fetch base URL

**Memory Management**
- Emscripten initial memory: 256 MB; max 1 GB; `ALLOW_MEMORY_GROWTH=1`
- No `ASYNCIFY`/`JSPI`: downloads are callback-based, so nothing suspends the Wasm stack

## Key Architectural Decisions

- **Catalog-driven celestial bodies**: planets and moons are `CatalogBody`/`CatalogSatellite` rows from `resource/systems/sol.catalog.json` (other star systems: generated catalogs beside it, ARCHITECTURE §12), and all of them bind their material through `CatalogMaterial::BindMaterial`. The only dedicated classes left are for the Sun, the ring meshes, cloud shells, and atmospheres (list in ARCHITECTURE §9.1). Atmosphere numbers are catalog data too (`render.atmosphere`, ARCHITECTURE §9.2).
- **Star systems** (ARCHITECTURE §12): Sol stays compiled in (`kSolEntries`/`kSolAtmospheres`/`kSolStar`) and renders unchanged; every other system is a generated `resource/systems/generated/<id>.runtime.json` that `StarSystemCatalog::Activate` swaps in. Read rows through `BodyCatalog.h` (`Entries()`, `Star()`), never `kSol*`, and gate Earth/Sol-only features (Observe, missions, belts, magnetic field, sky events) on `StarSystemCatalog::IsSol()`. The star's colour reaches lit shaders as `FrameUBO.starColor` (`StarPhysics::RelativeTint`, exactly 1 for Sol). `Application::LoadSystem` tears down and rebuilds; `RequestSystemJump` wraps it in the fade, and `?system=<id>&planet=<letter>` / `SOLARSYSTEM_SYSTEM=<id>:<letter>` start in a system. A new system is JSON only: `CURATED` in `scripts/generate-exoplanet-systems.mjs`, then `generate-planet-metadata.mjs`.
- **Baked atmosphere LUTs**: `render.atmosphere.physical` is baked by `tools/atmosphere_lut_baker` into `resource/atmosphere/*.ktx2`, which are committed. After editing it, rerun the generator and the baker; the `AtmosphereLutsFresh` ctest fails on a stale bake.
- **Precision and scale** (ARCHITECTURE §11.1): world positions are heliocentric doubles (`GetWorldPosition`, `Camera::GetWorldPosition`); the render origin sits on the camera every frame in both modes, so scene floats are world minus camera taken in double (`OrbitLayout::ToRenderFrame`) and the view matrix has no translation. Realistic scale is true scale (Earth 0.081 units); compressed is a per-body remap, and art lengths tied to a body multiply by `SpaceObject::SizeFactor()`. Don't keep a render-frame position across frames (shift it in `Application::MoveRenderOrigin`, or better store the world position). Close to a body its programs use the `NEAR_SURFACE` permutation (fragment log depth, relative-to-eye vertices, `gfx/SurfacePatch` under a camera metres up). Native `SOLARSYSTEM_SCALE=realistic` switches scale at start-up.
- **Poses are functions of the date**: planets (`OrbitLayout`), moons (`SatelliteOrbit::EphemerisOffset` / `MeanAnomalyAt`), and spins (`SpinDegreesAt`) derive from `OrbitLayout::GetJulianDate()`. Do not add per-frame accumulators — they break date-scrubber jumps. Planet spins are date functions too: `OrbitLayout::AxialSpinDegreesAt(body, jd)` evaluates the catalog's IAU `primeMeridianDegJ2000` + `primeMeridianRateDegPerDay` (Earth is solved for the true sub-solar longitude, ARCHITECTURE §11), and there is no `g_axialSpinDeg`. A hovering camera (inside `CameraNavigation::kHoverRadii`) co-rotates with its anchor via `CarryEye`; the light box fits the visible cap near a planet (`gfx/ShadowFit.h`, ARCHITECTURE §7.5).
- **Flight planner** (ARCHITECTURE §14): physics in `astro/flight/` (GL-free, unit-tested), `FlightController` owns the plan and contributes a `FlightFrame`; TS (`web/src/flight.ts`, `flightPlanner.ts`) only draws the porkchop from `GetPorkchopJson()` and calls `PlanTransfer`/`PlanFlightPreset`. Positions are functions of the date, and the craft's scene position goes through `Flight::PlanToScene` (never raw AU), or it will miss the drawn planets. Sol only. `?flight=earth-mars&dep=2026-11-01&tof=210`, native `SOLARSYSTEM_FLIGHT=…`
- **The real sky** (ARCHITECTURE §15): small bodies are GPU-solved points — `smallBodies.vs` evaluates Kepler per object from the 32-byte record and the frame's date (mirror: `SmallBodies::ShaderPositionAu`, keep them in step); NEOs come as n-body epoch blocks the controller selects by date, never a per-frame CPU pass. Additive points go into an 8-bit target, so a per-point opacity under ~0.012 is thinned by hash (`uKeep`) rather than drawn faint. Stars are re-projected from the active system's host (`System::raDeg/decDeg/distancePc`), and the Sun is added as a star outside Sol. The skybox's `dim` uniform must stay exactly 1 when the star field is off (Sol goldens). Deploy data is never committed; `resource/sky/stars_base.bin` (G < 6) is the only preloaded addition. Native: `SOLARSYSTEM_PICK=x,y[,frame]`.
- **Space weather** (ARCHITECTURE §13): physics is `astro/SpaceWeather` (GL-free, a function of the date plus the Kp override and hand-launched CMEs), TS only formats `GetSpaceWeatherJson()`. Kp comes from the model, never from a GPU readback of particles. The aurora (`render.aurora` rows → `AuroraShell`, `common/aurora.glsl`, shared with `observeSky.fs`) always draws in Sol; the solar wind is a toggle (`SOLARSYSTEM_SOLAR_WIND=1`, `?wind=1`) whose 7 particle groups are culled separately and cost nothing — not even a UBO upload — when off or on Low. Tier fields: `solarWindParticles`, `auroraMode`, `photosphereMode`. CMEs: `resource/spaceweather/cmes.json` (curated + DONKI via `npm run generate:cme-list`, snapshot in `archive/`, `--check` in CI). Native `SOLARSYSTEM_KP=<0–9>`, `SOLARSYSTEM_CME=<ISO UTC>`; web `?kp=7&cme=2003-10-29T06:00Z`
- **A lost GL context is rebuilt in place** (ARCHITECTURE §7.8): `GpuResources::InvalidateAll()` zeroes every live `GlHandle` without deleting, then `RecreateAll()` calls `RestoreGpu()` on every `IGpuRestorable` (textures reload their source path from MEMFS, meshes keep their vertices, every `Shader` is rebuilt with its uniform values). A new GL owner must be lazy (`if (!_vao) Build();`) or derive from `IGpuRestorable` — one that builds once in its constructor goes blank after a loss. Web: `web/src/contextLoss.ts` → `OnContextRestored`; test with `?losecontext=5` (web) or `SOLARSYSTEM_LOSE_CONTEXT=5` (native).
- **Animation time is the frame-delta sum**: animated shaders and overlays read `SimState::animationSeconds` (FrameUBO `time`), not `glfwGetTime()`, so a capture that steps a fixed 1/fps per frame is deterministic. Don't read wall-clock time in a pass.
- **Context is MSAA-free when HDR is on; the tone-map pass antialiases**: `ContextMsaaSamples()` returns 0 for any tier with HDR, and `hdr.fs` runs FXAA on the tone-mapped value (ARCHITECTURE §9.6). `web/src/gpuContext.ts` is the only place web context attributes are set — don't add a second table in C++.
- **Fetched assets are cached by the page, not by C++**: `WebResourceFetcher` calls `window['__solarSystemFetchAsset']` (`web/src/assetCache.ts`, Cache API, named by asset base) when present and only writes the bytes to MEMFS (ARCHITECTURE §6.1.1). Preloaded `.data` is unaffected. Off under `npm run dev`; `?assetcache=0|1` overrides.
- **Preload edits relink**: `--preload-file` dirs and `scripts/wasm-exports.json` are `LINK_DEPENDS`. A directory added to the preload list also needs adding to `SOLAR_EM_PRELOAD_DIRS` in `CMakeLists.txt`.
- **Lazy texture loading**: Large DDS textures are not preloaded; `WebResourceFetcher` fetches them on-demand to avoid blocking initialization.
- **Jobs never touch GL or MEMFS** (ARCHITECTURE §7.7): read the bytes on the main thread, move them into `Jobs::Submit`, and upload the payload on the main thread, through `UploadQueue` when it is large (`TextureImage2D::ReloadTextureAsync` is the texture path). `check-gl-handles.sh` rejects `gl*` inside a `Jobs::Submit(...)`. `SOLARSYSTEM_JOBS=0` / `?jobs=0` runs every job inline. The web build is two binaries: `SolarSystem.wasm` (no pthreads) and `SolarSystem-mt.wasm` (`-DSOLARSYSTEM_WEB_THREADS=ON`, preset `web-release-mt`, Assimp from `external/assimp/build-wasm-mt`), which `web/src/wasmVariant.ts` loads only on a cross-origin isolated page. A worker cannot start without isolation, so one binary cannot serve both kinds of page. `?perf=1` shows the perf HUD (`web/src/perfHud.ts`)
- **No blocking fetches**: every download goes through callback-based `WebResourceFetcher::DownloadFile` (`emscripten_async_wget2`), and C++ only ever reads files that are already resident in MEMFS. That keeps the build free of `ASYNCIFY`/`JSPI` and lets it use native `-fwasm-exceptions`. Anything that needs a new asset must stage it through `DownloadFile` (core resources, a planet manifest, or `TextureLoadingQueue`) before the code that reads it runs — see `docs/plans/PORTING_GUIDE.md` §3b.
- **Separate build paths**: CMakeLists.txt uses `if(EMSCRIPTEN)` to toggle library linking and compiler flags, avoiding duplication of core logic.
- **High memory ceiling**: 1 GB max allows the entire Solar System to load with high-resolution textures in modern browsers.

## Common Tasks

### Adding a New Celestial Body

**Catalog-driven path (preferred for a body with no unique shader needs).** No new class:
1. Add a body to `resource/systems/sol.catalog.json` with a `render` block, `system.initTag` (also on `initTagAllowlist`), and `assets.requiredLow`
2. Run `node scripts/generate-planet-metadata.mjs`
3. Add the `OrbitLayout::Body` enum value and its `BodyFromName` mapping (focus indices 0–11 are frozen; Eris–Halley are 12–15, satellites follow at 16+)
4. Add Keplerian elements to `Ephemeris.cpp` if the body is not in the Standish table
5. No factory edit: `InitStarSystem()` / `MakePlanetInitFunc` construct any catalog primary via `InitCatalogSystem`

An atmosphere is a `render.atmosphere` row block, on a planet or a moon (Titan is the moon example): `oneil` for the cheap shell, plus `physical` for the LUT path — then build the `atmosphere_lut_baker` target (`-DSOLARSYSTEM_BUILD_TOOLS=ON`) and run `atmosphere_lut_baker --out resource/atmosphere` from the repo root (ARCHITECTURE §9.2). The giants are the cloud-deck example (ground = 1-bar equatorial radius). A flattened primary sets `render.oblateness`; `BodyShape.h` applies it to the surface, cloud and atmosphere meshes and gives the shaders their sphere-frame map — don't scale one mesh by hand.

Ceres, Vesta, Eris/Haumea/Makemake, 1P/Halley (kind `comet`), Mercury–Pluto, the Moon, and the Galileans are the worked examples. Moons need `parent`, `orbit.keplerian` (elements plus the `OmegaDotDegPerDay` / `omegaDotDegPerDay` secular rates), and `orbit.sceneOrbitRadius`. A moon is only *placed* from those elements once its row sets `orbit.placeFromElements: true`; until then it keeps the circular `SatelliteOrbit` offset, which is the right default while a row still carries placeholder node/periapsis angles. See docs/ARCHITECTURE.md § 11. `scripts/make_placeholder_dds.py` writes the stand-in textures that `resource/textures_low/` ships until real ones are uploaded.

**Hand-written path (Sun, ring meshes, or a shader that does not fit catalog flags).**
1. Keep or add a dedicated class (e.g., `Sun`, `SaturnRing`)
2. Register ring *numbers* in `src/Solar_System/SystemVisuals.h` rather than a new `Init*System`
3. Add textures/models to `resource/` and ensure they are accessible to the loader

### Modifying Shaders
- Shaders are in `resource/shaders/`
- On web they are `--preload-file`d into `SolarSystem.data`, so shader edits need `./build-web.sh` + refresh (Vite HMR does not pick them up)
- Every shader is authored once as `#version 300 es`; native `Shader.cpp` rewrites the directive to `#version 460 core` at load (ARCHITECTURE §9.1)
- Shared helpers live in `resource/shaders/common/` and are pulled in with `#include "common/x.glsl"` (expanded once per stage by `ShaderSource`, with `#line` so errors name the right file); `common/preamble.glsl` supplies the precision defaults. Don't paste a helper into a shader that can include it — `test_shader_source.cpp` fails on duplicate definitions
- Samplers name their unit: `layout(binding = TU_SHADOW_MAP) uniform sampler2D shadowMap;`. The `TU_*` names come from `src/gfx/TextureUnits.h` via the generated `common/texture_units.glsl` (`npm run generate:texture-units`, checked in CI). ShaderSource strips the qualifier and Shader sets the unit once at link, so C++ never `SetInt`s a sampler; bind with `glBindTextureUnit(Unit(TextureUnit::X), tex)`
- Depth is logarithmic everywhere: `ApplyLogDepth(gl_Position)` from `common/log_depth.glsl` in a vertex shader, or, under `NEAR_SURFACE`, `PrepareLogFragDepth` in the vertex stage and `gl_FragDepth = LogFragDepth(...)` in the fragment stage (ARCHITECTURE §11.1)
- Per-view values (view/proj matrices, eye and Sun position, near/far planes, zCoef, logDepthC, time) live in `FrameUBO` (`#include "common/frame.glsl"`, read as `frame.view` etc.), uploaded once per view by `Renderer::BeginView`. Don't add `uniform mat4 projection/view` or `zCoef` to a lit shader
- `Shader::Set*` takes a `string_view`, looks up a link-time location table, and skips the GL call when the value is unchanged. At debug level the `[FrameStats]` line logs pass counts and `glUniform*` calls every N frames (`SOLARSYSTEM_FRAME_STATS=N`, default 120)
- WebGPU (ARCHITECTURE §7.9): every stage permutation is also translated GLSL → SPIR-V → WGSL. A fragment shader drawn behind a vertex shader of another name lists it on a `// vertex: x.vs` line (stages link by location); a stage WebGPU replaces instead says `// webgpu: <why>`. New uniform blocks need a binding in `gfx/rhi/WgslBindings.h`
- Per-material switches are `#define` permutations, not `uniform bool`s: a stage tests `#ifdef HAS_CLOUDS` and lists its switches on a `// permutations: …` line; programs are `ShaderSpec`s (files + defines) built once by `ShaderLibrary`. planetLighting's variant comes from `CatalogMaterial::Variant` per draw (ARCHITECTURE §9.1)
- `SOLARSYSTEM_SHADER_SELFTEST=1 ./build/SolarSystem` compiles every stage as both `460 core` and `300 es`, once per subset of its declared permutations, and exits (under Mesa/Xvfb also set `MESA_GLSL_VERSION_OVERRIDE=460`)
- Hot reload: native polls `resource/shaders/` mtimes every 0.5 s and rebuilds changed programs in place (`SOLARSYSTEM_SHADER_HOT_RELOAD=0` disables); under `npm run dev` call `await window.__solarSystem.reloadShaders()` in the console. A failed compile keeps the old program

### Adjusting Graphics Settings (Shadows, Scattering, etc.)
- Most parameters are exposed in the UI (accessed via GUI)
- Fine-tuning uniforms: search for `glUniform*()` calls in rendering code
- Shadow map resolution: tune `ShadowMapFBO` resolution
- Memory constraints: may require adjusting texture resolution or preload lists for large texture sets

### Testing Web Locally
```bash
cd web
npm run dev
# Browser opens; changes to TypeScript auto-reload
# For C++ changes, rebuild via build-web.sh and refresh
npm run test:unit    # Vitest (timeline interpolation); no WASM build needed
```

To check a timeline shot without real-time playback, `window.solarSystemTimeline.load('<id>')` then `snapshot(t, width, height)` returns a PNG data URL drawn through the capture path.

## Debugging Notes

- **Logging**: use `LOG_DEBUG/INFO/WARN/ERROR("Category", fmt, ...)` from `src/core/Log.h`, not `std::cout`/`std::cerr`; lines read `[Category] …` (tests grep for them). Level: `SOLARSYSTEM_LOG=debug` native, `?log=debug` web. Native Debug builds get a KHR_debug context whose messages arrive as `[GL] 0x…` (`SOLARSYSTEM_GL_DEBUG=1/0` overrides), and every frame-graph pass is a debug group. See ARCHITECTURE §7.6
- **Frame graph**: `?graph=1` (web) / `SOLARSYSTEM_GRAPH=1` (native) logs the compiled graph as `[FrameGraph]` JSON and DOT whenever its passes change; `?perf=1` lists per-pass CPU/GPU ms
- **Emscripten console output**: Appears in browser DevTools Console (`console.debug` lines need the Verbose filter)
- **WebResourceFetcher errors**: Check Network tab for CORS or 404 errors
- **Memory issues**: If the app crashes during texture load, check Emscripten memory ceiling and Browser console for OOM messages
- **Performance**: Use WebGL profiling in DevTools; consider LOD (Level of Detail) for distant objects if needed
- **Progress bar stuck**: If `updateLoadingProgress()` is not called, verify `WebResourceFetcher` is invoking the callback and the window object is accessible from C++

## Dependencies & Third-Party

**C++ Libraries**
- GLFW — Window/input management (Emscripten port on web); SDL2/SDL2_image are native-only (window icon)
- Assimp — 3D model loading (pre-built WASM version in `external/assimp/build-wasm/`)
- GLM — Math library (header-only, in `external/glm/`)
- FreeType — Font rendering (Emscripten port)
- irrKlang — Audio (Windows native only; SDL_mixer on Linux; web uses HTMLAudioElement)

**Web Libraries**
- Vite 7.2+ — Build tool and dev server
- TypeScript 5.9+ — Type-safe JavaScript

## Notes for Future Development

- [docs/plans/PORTING_GUIDE.md](docs/plans/PORTING_GUIDE.md) — Emscripten porting notes (memory, async, library substitutions)
- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) — staged loading, LOD, asset URL resolution
- Sound assets are managed via Git LFS and excluded from web preload to avoid CI/sandbox issues
- Textures are format-aware at runtime: `GlCapabilities` probes S3TC/BPTC/ETC2/ASTC, `TextureFormats::PreferredPackName()` picks a pack, and `TexturePaths::Resolve()` rewrites `.dds` paths to `<pack>/*.ktx2` when a deployment publishes one via `VITE_TEXTURE_PACKS`. With no pack published, a GPU without S3TC CPU-decodes the DXT blocks (`BlockCompression.cpp`) instead of showing the fallback checkerboard. No Basis/libktx transcoder is linked in — see docs/plans/PORTING_GUIDE.md § 3d
- Most DDS payloads are deploy artifacts; placeholders live in `resource/textures_low/`. Runtime fetches use `VITE_ASSET_BASE` or same-origin `resource/` (see README)
- Web deployment should use a server that correctly sets MIME types for `.wasm` files (application/wasm)
