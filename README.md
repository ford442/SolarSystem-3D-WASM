<p align="center">
    <img src="doc/Project_Logo.jpg" alt="Project logo"/>
</p>

<div align="center">
  <a href="https://vk.com/glebchanskyy">
    <img src="https://img.shields.io/badge/ВКонтакте-0077B5?style=for-the-badge&logo=VK&logoColor=white" alt="">
  </a>

  <a href="https://www.instagram.com/glebchansky__">
    <img src="https://img.shields.io/badge/Instagram-E4405F?style=for-the-badge&logo=Instagram&logoColor=white" alt="">
  </a>

  <a href="https://github.com/GlebchanskyGit/SolarSystem-3D/blob/main/LICENSE.md">
    <img src="https://img.shields.io/github/license/GlebchanskyGit/SolarSystem-3D?color=%233da638&style=for-the-badge" alt="">
  </a>
</div>

<details open="open">
  <summary><h2>Table of contents</h2></summary>
  <ul>
    <li><a href="#overview">Overview</a></li>
    <li><a href="#features">Features</a></li>
    <li><a href="#educational-mode">Educational mode</a></li>
    <li><a href="#dependencies">Dependencies</a></li>
    <li><a href="#building">Building</a></li>
    <li><a href="#runtime-asset-hosting">Runtime asset hosting</a></li>
    <li><a href="#limitations">Limitations</a></li>
    <li><a href="#screenshots-and-videos">Project screenshots and video snippets</a></li>
      <ul>
      <li><a href="#earth">Earth</a></li>
      <li><a href="#earth-clouds-shadow">The shadow of the clouds on Earth</a></li>
      <li><a href="#view-from-moon-to-earth">View from the Moon to Earth</a></li>
      <li><a href="#phobos-background-mars">Phobos in the background of Mars</a></li>
      <li><a href="#jupiter">Jupiter</a></li>
      <li><a href="#saturn-flyover-video">A video snippet of a flyover of Saturn</a></li>
      <li><a href="#saturn">Saturn</a></li>
      <li><a href="#saturn-with-titan-from-behind">Saturn with Titan from behind</a></li>
      <li><a href="#saturn-with-mimas-and-titan">Saturn with Mimas and Titan</a></li>
      <li><a href="#shadow-of-titan">Shadow of Titan</a></li>
      <li><a href="#uranus">Uranus</a></li>
      <li><a href="#uranus-from-behind">Uranus from behind</a></li>
      <li><a href="#triton-background-neptune">Triton in the background of Neptune</a></li>
      <li><a href="#pluto">Pluto</a></li>
      <li><a href="#sun">Sun</a></li>
      <li><a href="#sun-modified-1">Sun with modified parameters 1</a></li>
      <li><a href="#sun-modified-2">Sun with modified parameters 2</a></li>
      </ul>
  </ul>
</details>

<h2 id="overview">Overview</h2>

The project is an animated 3D scene with a model of the Solar System.

<h2 id="features">Features</h2>

- 🎮 First-person camera control with acceleration and zoom capabilities
- 🖼️ High resolution textures (8K+) with `dds` extension
- 🖼️ Photoshop-processed skybox with high resolution textures (6K)
- 💡 High-quality shaders
- 💡 Blinn–Fong reflection model with normal maps to visualise surface irregularities
- 💡 Physically based atmospheres for Earth, Venus, Mars, Titan and the four giants: transmittance and
  multiple-scattering lookup tables baked offline from catalog parameters (Medium/Full), with a
  cheap single-scattering shell on Low. Jupiter, Saturn, Uranus and Neptune are oblate, and
  Saturn's and Uranus's rings shadow their air as the opening angle changes with the date. No float render target is
  needed, so GPUs without `EXT_color_buffer_float` still get the LUT path
- 💡 Mie scattering and accurate shadows for planetary rings
- 💡 High-quality soft shadows using PCF and ray tracing
- 💡 Omnidirectional shadow maps simulation when using a single unidirectional shadow map
- 💡 Shadows from the clouds
- 💡 Limb-darkened photosphere and a volumetric (instanced-slice) solar corona; on Medium/Full
  animated granulation, and on Full sunspots that follow the 11-year cycle
- 💡 Space weather: a GPU solar-wind particle stream, magnetopauses that compress under CMEs,
  and auroral ovals on Earth and the giant planets
- 💡 Lens flare
- 🎵 Background music
- ⚙️ FreeType status hints plus a browser settings panel for quality, time control, pause,
  shadows, and magnetic field ribbons
- ⚙️ Using 3D models with `obj` extension for planets, satellites, planetary rings, etc.

<h2 id="educational-mode">Educational mode</h2>

The web build is a small orrery you can send a URL into. None of this talks to live astronomy APIs — epochs, trajectories, and tour beats are sampled or computed locally.

- **Date scrubber** — Simulation panel sets a Julian date; heliocentric positions come from the Standish/Keplerian ephemeris already in the WASM module.
- **Orbit scale toggle** — Explorer **Orbit scale**: compressed (art spacing for navigation) vs realistic AU. Shareable as `?orbit=0` / `?orbit=1`.
- **Magnetic fields** — Simulation toggle (also `M` on native) draws dipole/toroidal ribbons. Bloom on Medium/Full.
- **Space weather** — Auroral ovals on Earth, Jupiter, Saturn, Uranus and Neptune that widen toward the equator as Kp rises. A **Solar wind** toggle streams particles (Medium and Full) past each magnetopause and down to the ovals. Curated CMEs (Carrington, Halloween 2003, May 2024, …) replay with **Play storm**, and an **Aurora Kp** slider and **Launch CME now** let you make your own. Share a storm with `?kp=7&cme=2003-10-29T06:00Z`. See [docs/ARCHITECTURE.md §13](docs/ARCHITECTURE.md).
- **Sky-event overlays** — Next conjunction, eclipse, or transit chip plus documented landmarks (for example the 2017-08-21 total solar eclipse).
- **Mission paths** — Sampled Voyager 1/2 polylines (`resource/missions/catalog.json`). Click a mission in Explorer to follow the probe; share with `?mission=voyager1&jd=…`. Low quality draws fewer samples.
- **Flight planner** — **Plan a flight…** (under the tour controls) picks a departure body, a target and a date window and draws the **porkchop plot** (departure C3 and arrival v∞ from 3 456 Lambert solves, Izzo's method, run as job tiles). Click a cell to plan that transfer, **Launch** to jump to the departure date and ride behind the craft with the chase camera to its arrival on the right date (both scale modes), or **Video timeline…** to record the flight in the cinematic dock. **Real missions** rebuilds Voyager 1/2, Cassini (VVEJGA) and New Horizons from their encounter dates with patched-conic flybys (turn, periapsis, B-plane, powered Δv). Share with `?flight=earth-mars&dep=2026-11-01&tof=210` or `?flight=voyager2`; native `SOLARSYSTEM_FLIGHT=earth-mars:2026-11-01:210`. Patched conics on the scene's own ephemeris, with an n-body (DOPRI5) check: a teaching tool, not mission design. See [docs/ARCHITECTURE.md §14](docs/ARCHITECTURE.md).
- **Guided tours** — **Play inner-system tour** runs a 60-second playlist (Sun → Earth scale modes → Saturn → 2017 eclipse). `?tour=inner-system&step=2` deep-links a beat; **Copy link to this tour step** reuses the share URL.
- **Cinematic timelines** — **Cinematics and video…** (under the tour controls) opens a dock that plays keyframed camera-and-date shots: *Voyager 2 Grand Tour*, *2024-04-08 eclipse from the Moon*, and *Seamless descent to 1 m above Earth*. Scrub, add a keyframe at the current pose, export/import the JSON (`web/public/timelines/`), and share with `?timeline=voyager2-grand-tour&tt=13` (an id or an http(s) URL to a timeline file). **Record video** renders the timeline frame by frame at 720p/1080p/4K and 30/60 fps and downloads an `.mp4`. The video is identical however slow the GPU is (WebCodecs + mp4-muxer); browsers without WebCodecs record the canvas in real time instead (MediaRecorder).
- **Other star systems** — Explorer's **Star system** list holds Sol plus eight exoplanet systems from the NASA Exoplanet Archive (TRAPPIST-1, Proxima Centauri, τ Ceti, TOI-700, Kepler-186, Kepler-90, 55 Cancri, 51 Pegasi), nearest first. Picking one fades out in the departing star's light, swaps the scene, and lands beside the planet closest to Earth's insolation. Orbits, sizes and periods are the archive's (gaps filled and flagged as fits). Each star's temperature sets its colour and the colour of the light on its planets, so TRAPPIST-1's 2,566 K dwarf is red. Surfaces are procedural, since no exoplanet has been imaged. **⌂ Sol** returns home. Share with `?system=trappist-1&planet=e`; native `SOLARSYSTEM_SYSTEM=trappist-1:e`. Observe, missions and sky events need Earth and stay in Sol. See [docs/ARCHITECTURE.md §12](docs/ARCHITECTURE.md).
- **Observe mode** — Simulation panel **Observe** (or `O`) puts the camera on Earth at a lat/lon and a UTC instant and shows the sky at true angular size: the Sun, Moon (with phase) and the five naked-eye planets over a flat horizon, under Earth's physically based atmosphere seen from the ground on Medium/Full (blue toward the Sun by day, dark at totality) or a day/twilight/night gradient on Low. Pick a site or enter lat/lon, scrub the date and time, change the rate (paused to ×86400), and share it with `?mode=observe&lat=42.87&lon=-106.31&jd=2457986.2375&az=150&el=50&fov=20`. **2017 total eclipse (Casper, WY)** jumps to mid-totality (17:43:45 UTC on 2017-08-21). A visualization, not an almanac — planets are good to ~an arcminute, the Moon and Sun to a few arcseconds (eclipse contacts to ~10 s), refraction is for a standard atmosphere (a Sun on the geometric horizon shows ~0.5° up), and times are UTC. About 5000 catalog stars (Yale Bright Star Catalogue, V ≲ 6, with B−V colours) fade in through twilight and dim toward the horizon with air mass; Low draws the brightest 500, Medium 2000. **Constellation lines** (a panel switch) draw 39 stick figures over them — the 20 best-known on Low. The Moon wears its diffuse texture once its system has loaded, oriented from the IAU lunar rotation model (so libration and the sky position angle of its pole come out right), and the next-sky-event chip says whether the bodies involved are above your horizon when it happens. **Telescope**: pick a 2° / 1° / 0.5° / 0.25° eyepiece (or scroll/pinch below 2°) for a circular eyepiece view; at 0.25° Jupiter, Saturn (no rings yet) and Mars show their true discs and Venus its phase (`?mode=observe&lat=40.71&lon=-74&jd=2459848.667&az=160.56&el=47.6&fov=0.25` is Jupiter at its 2022 opposition). It narrows the field only — no optics are simulated. In VR, Observe is a seated sky: look around with your head, the left stick scrubs time, the right stick snap-turns, and nothing flies. Native: `SOLARSYSTEM_OBSERVE=lat,lon[,jd[,az,el,fov]]` opens straight into Observe, and `SOLARSYSTEM_CAMERA_POSE=x,y,z,yaw,pitch[,jd]` applies the web's `setCameraPose` pose (with an optional pinned date) for side-by-side captures.
- **The real sky** — Every asteroid and comet with an MPC orbit (~1.59 M; Low draws the 20 000 brightest outside the main belt, Medium 250 000, Full all), their orbits solved on the GPU for the date, so scrubbing moves them with the planets: near-Earth objects carry n-body elements every second year from 1926 to 2126 and stay within 0.01 AU of JPL Horizons over that century except past a deep Earth flyby (Apophis after 2029, Bennu after 2060). On Medium and Full they replace the drawn belt. **Click** a rock or a star for its card (orbit, size from H, distance, next close approach); the sky-event panel adds the **next NEO flyby**. Gaia DR3 and Hipparcos stars (G < 6 preloaded, to G 9.5 / 12 streamed on Medium / Full) are seen from the active star system: from Proxima Centauri the Sun is a 0.2-magnitude star in Cassiopeia. **Real asteroids** and **Real star field** are in the settings (`?asteroids=0`, `?stars=on|off|auto`); a telescope field in Observe shows the deeper stars. Details in docs/ARCHITECTURE.md §15.
- **VR** — Enter VR when `navigator.xr` reports immersive-vr. Controller rays and a focus-planet tooltip show in-headset (HTML overlay and/or a tiny GL ribbon). Non-XR browsers never see the button.

Console helpers: `window.focusMission(0)`, `window.startTour('inner-system')`, `window.setObserveMode(true)`, `window.getObserveState()`, `window.solarSystemTimeline.load('eclipse-2024-from-the-moon')` / `.snapshot(t, w, h)`.

<h2 id="documentation">Documentation</h2>

| Document | Purpose |
|----------|---------|
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | **Canonical** system design: loading layers, LOD, asset URLs, module map |
| [resource/systems/sol.catalog.json](resource/systems/sol.catalog.json) | **Canonical** planet metadata (facts, staged load, companion); run `npm run generate:planet-metadata` |
| [docs/plans/PORTING_GUIDE.md](docs/plans/PORTING_GUIDE.md) | Emscripten port history and CMake/WebGL details |
| [docs/CROSS_ORIGIN_HEADERS.md](docs/CROSS_ORIGIN_HEADERS.md) | COEP/CORS/CORP header matrix and CDN setup |
| [docs/plans/TESTING_GUIDE.md](docs/plans/TESTING_GUIDE.md) | Manual verification (staged loading, LOD, teleport helpers) |
| [AGENTS.md](AGENTS.md) | Cursor Cloud / AI agent environment notes only |

<h2 id="web-porting">Web Porting (Emscripten)</h2>

See [docs/plans/PORTING_GUIDE.md](docs/plans/PORTING_GUIDE.md) for Emscripten build flags, shader migration, and platform substitutions.

<h2 id="dependencies">Dependencies</h2>

- [C++17](https://en.cppreference.com/w/cpp/17)
- [OpenGL 4.6](https://www.khronos.org/registry/OpenGL/specs/gl/glspec46.core.pdf)
- [GLFW](https://github.com/glfw/glfw)
- [GLEW](https://github.com/nigels-com/glew)
- [SDL2](https://www.libsdl.org/download-2.0.php), [SDL2_image](https://www.libsdl.org/projects/SDL_image/), and [SDL2_mixer](https://www.libsdl.org/projects/SDL_mixer/) (Linux/macOS native only; SDL2_mixer is not linked on web)
- [Assimp](https://github.com/assimp/assimp)
- [FreeType](https://gitlab.freedesktop.org/freetype/freetype)
- [irrKlang](https://www.ambiera.com/irrklang/) (Windows native only)

<h2 id="building">Building</h2>

### For Windows (Native)
Run an auxiliary script from the command line to automatically run the necessary [cmake](https://cmake.org/install/)
commands using the `.\build.sh` command, while in the directory with the root `CMakeLists.txt` file 
(the root project folder). Then an exe file with all necessary dlls will appear in the `build` folder.

### For Linux (Native)

Install build tools and development libraries (Ubuntu/Debian):

```bash
sudo apt install build-essential cmake ninja-build \
  libglew-dev libglfw3-dev libgl1-mesa-dev \
  libsdl2-dev libsdl2-image-dev libsdl2-mixer-dev \
  libfreetype-dev libassimp-dev
```

Build and run from the repository root (assets are loaded from `resource/` relative to the
working directory):

```bash
./build.sh
./build/SolarSystem
```

`build.sh` is a thin wrapper over the CMake presets in `CMakePresets.json` (CMake 3.25+), which
you can also use directly:

| Preset | What it builds | Output |
|---|---|---|
| `native-release` | the game, Release | `build/` |
| `native-debug` | the game, Debug | `cmake-build-debug/` |
| `native-tests` | unit tests, GL tests, atmosphere LUT baker | `build-test/` |
| `web-release` / `web-debug` | WebAssembly (needs `$EMSDK`; `build-web.sh` finds it) | `build-web/`, `build-web-debug/` |

```bash
cmake --preset native-debug && cmake --build --preset native-debug
cmake --workflow --preset native-tests     # configure + build + ctest (not the GL tests)
```

Every preset writes `compile_commands.json` for clangd and clang-tidy, and a `ccache` on `PATH` is
used automatically. Warnings are errors in CI only (`-DSOLARSYSTEM_WERROR=ON`).

On Linux, background music uses SDL_mixer instead of irrKlang. The web build links no audio library; see below. MP3 tracks are
optional: place them under `resource/sounds/` if you have the assets locally.

High-resolution textures and the skybox (`resource/textures/`) are not in git; deploy or copy them
locally for a full native run (low-res placeholders under `resource/textures_low/` are bundled for web).

macOS (Homebrew):

```bash
brew install cmake ninja glew glfw sdl2 sdl2_image sdl2_mixer freetype assimp
./build.sh
./build/SolarSystem
```

### For Web (Emscripten)
To build for the web using WebAssembly:

1. Install the [Emscripten SDK](https://emscripten.org/docs/getting_started/downloads.html) at the version in
   [`.emsdk-version`](.emsdk-version) (what CI builds with: `./emsdk install $(cat .emsdk-version)`; `build-web.sh`
   warns when `emcc` differs)
2. Activate the Emscripten environment: `source /path/to/emsdk/emsdk_env.sh`
3. Build the project (this is what `build-web.sh` runs, then copies the output into `web/`):
```bash
cmake --preset web-release && cmake --build --preset web-release
```
4. For a quick look without Vite, serve the build directory (due to CORS restrictions):
```bash
cd build-web && python3 -m http.server 8000
# Then open http://localhost:8000/SolarSystem.html
```

See [docs/plans/PORTING_GUIDE.md](docs/plans/PORTING_GUIDE.md) for detailed information about the WebAssembly port.

### Web development workflow

```bash
./build-web.sh          # Release WASM (default: -O3 -flto)
./build-web.sh --debug  # Debug WASM with symbols (-O0 -g -gsource-map)
cd web
npm run dev             # http://localhost:5173/solar-system/
npm run preview         # http://localhost:4173/solar-system/ (production bundle)
```

**Runtime asset URLs (one rule for all modes):** dev, preview, and production default to
**same-origin** assets — the page base URL plus `resource/...`. After `./build-web.sh`, bundled
4×4 placeholder DDS files are available under `web/public/resource/textures_low/`, so local work
does not require a remote CDN.

To use a separate asset host (recommended for production), set `VITE_ASSET_BASE` to the URL that
**contains** the `resource/` directory (trailing slash required). This applies to `dev`, `build`,
and `preview` equally:

```bash
VITE_ASSET_BASE=https://assets.example.com/solar-system/2026.07.0/ npm run dev
```

See [docs/ARCHITECTURE.md § Runtime asset hosting](docs/ARCHITECTURE.md#6-runtime-asset-hosting) for resolution details.

### WebGPU backend (opt-in)

WebGL 2 is the default and needs none of this. The WebGPU backend of the renderer's RHI
(`src/gfx/rhi/wgpu/`, [docs/plans/WEBGPU_BACKEND_PLAN.md](docs/plans/WEBGPU_BACKEND_PLAN.md))
is built only on request:

```bash
scripts/setup-webgpu-toolchain.sh   # Dawn + Tint + glslang into external/webgpu (once; takes a while)
cmake --workflow --preset native-wgpu
./build-web.sh --webgpu             # adds SolarSystem-wgpu.{js,wasm,data} to web/public
cd web && VITE_WEBGPU_BUILD=1 npm run dev   # open /solar-system/?gpu=webgpu&perf=1
```

`?gpu=webgpu` loads the WebGPU binary when the browser has `navigator.gpu` and the deployment
publishes it; `?gpu=webgl` forces WebGL 2. Anything else stays on WebGL 2 for now.

### Web simulation controls

The **Simulation** panel in the upper-right corner controls the running C++/WASM scene without
requiring URL parameters. Quality, time scale, pause, and shadow preferences are saved in
`localStorage` and restored on the next visit. An explicit `?quality=low|medium|full` URL value
still overrides the saved quality for shareable test links. The panel uses 44-48 px controls and
collapses on small screens so it remains practical on touch devices.

**Magnetic fields** (off by default, also `?fields=1` or the **M** key) draws educational
dipole / toroidal ribbons. While the mode is on, planet surfaces dim so the lines read clearly
and orbit paths fade (they stay available via the Orbit lines checkbox). Medium and Full add
a half-resolution plasma bloom; Low keeps the Sun’s field only and skips bloom. Values are
visual, not SI magnetosphere physics. The toggle persists in `localStorage` like orbit lines.
With space weather, the ribbons' day side compresses with the magnetopause standoff.

**Space weather** (Solar System only):

- **Aurora.** Auroral ovals always draw, sized from the modelled Kp.
- **Solar wind** (off by default, `?wind=1`) adds the particle stream on Medium (50k) and
  Full (200k).
- **Aurora Kp** holds every oval at a Kp from 0 to 9 (`?kp=`), and far left follows the wind.
- **Launch CME now** sends an Earth-directed CME from the current date.
- **Storms.** The sky-event chip lists the next catalogued geomagnetic storm (past the end of the
  list, the latest one) and plays it from its launch. While a storm is on, a card gives Kp, the oval latitude and the magnetopause
  distance.

Native: `SOLARSYSTEM_SOLAR_WIND=1`, `SOLARSYSTEM_KP=7`, `SOLARSYSTEM_CME=2003-10-29T06:00Z`.

### Educational mode

Everything below is driven by the ephemeris at the current epoch, not by baked animation, so a
shared link reproduces exactly what you were looking at.

| Feature | How to reach it | What it shows |
|---------|-----------------|---------------|
| **Date scrubber** | Simulation panel, or `P` / `+` / `-` / `.` keys; `?date=` in a deep link | Moves the simulation epoch. Planet positions come from JPL's Standish series; Pluto, Ceres, Vesta, Eris, Haumea, Makemake, and 1P/Halley from fixed Keplerian elements; the Moon, the four Galileans, Titan, and Triton from catalog Keplerian elements with secular node/periapsis rates. Every body's rotation is a function of the scrubbed date (IAU prime-meridian elements; Earth's map is turned so the real sub-solar longitude is under the Sun), so a shared `?date=` link shows the same face of every planet — and scrubbing back is exact. |
| **Scale toggle** | Simulation panel, or `?scale=realistic` | Switches between artistic compressed orbits and AU-proportional spacing. |
| **Magnetic fields** | `M` key or `?fields=1` | Dipole / toroidal ribbons (visual, not SI values) — see the note above. |
| **Geomagnetic storms** | Simulation panel's storm chip, or `?cme=2003-10-29T06:00Z` | The next catalogued CME to reach Earth, or the latest once the date is past the list. **Play storm** starts just before its launch with the clock slowed, so the pulse can be followed out to Earth, where the magnetopause is pushed in and the oval moves toward the equator (~50° in the Halloween 2003 storm). Earth's numbers come from a pressure-balance / drag-model simulation calibrated to each storm's observed arrival and peak Kp. |
| **Next sky event** | Simulation panel chip, or text hints overlay (`TAB`) | The next conjunction, solar or lunar eclipse, Mercury/Venus transit, or Galilean shadow transit. All four searches read the live ephemeris — nothing is baked — so scrubbing the date re-runs them. **Jump to event** moves the epoch to what the search found; **Play &lt;date&gt;** jumps to a documented landmark instead (2017-08-21 by default). Both go through `SetSimulationEpoch` / `?jd=`, so the resulting view is shareable. |
| **Next conjunction** | Explorer chip | The conjunction-only chip, kept for the explorer panel: the next date two of Mercury, Venus, and Mars share a geocentric ecliptic longitude, with their apparent separation. |
| **Eclipse shadows** | Automatic — scrub to an eclipse date and watch Earth | The Moon's umbra on Earth, and a Galilean moon's shadow on Jupiter, projected in the lighting pass from the moon's real ephemeris position. Whether a shadow happens is decided in kilometres, not in scene units, so over 2017–2019 the umbra appears on the real eclipse dates rather than at every new moon. Low quality draws a hard-edged disc; Full adds the penumbra falloff. |
| **Ceres and Vesta** | Focus index 10 and 11, or `?planet=ceres` / `?planet=vesta` | The two largest main-belt bodies, orbiting inside the existing asteroid field with the same staged LOD texture path as the planets. |
| **Outer system** | Focus 12–14, or `?planet=eris` / `haumea` / `makemake` | Catalog-only trans-Neptunian dwarf planets on their real eccentric, inclined orbits (placeholder textures until real maps are deployed). In realistic scale a sparse instanced Kuiper disk (30–50 AU, off on Low) sits beyond Neptune. |
| **1P/Halley** | Focus 15, or `?planet=halley&date=1986-02-09` (last perihelion; next is 2061-07-28) | Catalog nucleus on an unperturbed e = 0.967 retrograde ellipse with the anti-sunward comet tail attached; the tail fades away from perihelion. |

Accuracy is deliberately "visualiser grade": positions are good to roughly an arcminute for the
planets near the present day, and the belt bodies drift about half a degree per decade away from
their element epoch because nothing models Jupiter's perturbations. Conjunction dates are
therefore reliable to within a day, not a minute. `tests/test_sky_events.cpp` and
`tests/test_ephemeris.cpp` pin these against JPL Horizons.

The moons are held to the same bar. Their elements are a least-squares fit of Horizons
osculating elements over 2000–2036, carried forward with secular node and periapsis rates but
**no periodic terms**: measured direction error over that span is under 0.1° for Titan and the
outer Galileans and under 0.7° for Io and Triton. The Moon is the exception: it does not use
catalog elements at all but the 120 periodic terms of Meeus ch. 47 (a truncated ELP-2000/82,
good to ~10″), with the Sun's light-time/aberration shift (20.5″, which is worth 37 s of the
Moon's motion) and a proper ΔT (the ~69 s UT→TT offset, worth a minute). That is what puts
every solar and lunar eclipse in the 2017–2019 canon on its published *date* and the geocentric
greatest eclipse of 2017-08-21 within ~1 s of NASA's 18:25:32 UT. The other moons are still
elements-only: treat them as not observing-grade — these are not contact times.
The umbra is drawn on a planet rendered several times oversized relative to its moon's orbit,
so the spot tracks across the disc faster than life and, on Jupiter, cannot reach the poles —
but *whether* it appears is decided from real radii and distances, which is why it shows up on
the right days. Time is handled as UTC throughout; only the Moon gets the ~69 s UT→TT offset
(`Ephemeris::DeltaTSeconds`), because it is the one body fast enough for it to show — the planets
move far less than the arcminute their series is good for in that time.

<h2 id="runtime-asset-hosting">Runtime asset hosting</h2>

The multi-gigabyte high-resolution DDS files and music are release artifacts, not source-code
artifacts. The recommended production design is **object storage (S3, R2, or B2) behind a CDN,
using a versioned immutable prefix**, with [`resource/asset-manifest.json`](resource/asset-manifest.json)
as the inventory and integrity contract. For example:

```text
https://assets.example.com/solar-system/2026.07.0/
└── resource/
    ├── asset-manifest.json
    ├── textures/
    │   ├── Earth_Day_Diffuse.dds
    │   └── Main_SkyBox/          # 6 cubemap faces (6K); fetched at core load
    │       ├── PositiveX.dds
    │       ├── NegativeX.dds
    │       └── …
    ├── textures_low/
    ├── textures_mid/
    │   ├── Earth_Day_Diffuse_Low.dds
    │   └── Main_SkyBox/          # 4×4 placeholders (committed; skybox fallback)
    └── sounds/
        └── Stellardrone - Galaxies.mp3
```

**Skybox note:** Core startup downloads high-res faces from `resource/textures/Main_SkyBox/` but
writes them into `resource/textures_low/Main_SkyBox/` in MEMFS. If the CDN fetch fails, the
bundled low-res placeholders are used so initialization still succeeds. Planet high-res textures
are never in the core manifest — they arrive later via staged loading and the LOD queue.

Set the public asset origin when building or starting Vite. The value is the directory that
contains `resource/`, not the `resource/` directory itself:

```bash
VITE_ASSET_BASE=https://assets.example.com/solar-system/2026.07.0/ npm run build
```

Vite embeds `VITE_ASSET_BASE` in the frontend bundle and `web/src/main.ts` publishes the normalized
value as `window.__solarSystemAssetBase`. `WebResourceFetcher` then resolves every
`resource/...` request against it. When the variable is unset, assets remain same-origin under
the deployed Vite base (normally `/solar-system/resource/...`). The value is public configuration,
so it must never contain credentials or signed secrets.

#### Texture packs (`VITE_TEXTURE_PACKS`)

The textures ship as DXT/S3TC `.dds`, which Safari, iOS and most Android GPUs cannot accept.
Those GPUs still render real surfaces — the loader CPU-decodes the DXT blocks to RGBA8 — but
that costs GPU memory and decode time. To serve them a native compressed format instead, build
per-format KTX2 packs and tell the bundle which ones you published:

```bash
python3 scripts/convert_textures_ktx2.py --formats astc,etc2,bc3
# deploy the new resource/textures_*/<pack>/ subdirectories, then:
VITE_TEXTURE_PACKS=astc,etc2,bc3 npm run build
```

The list is published as `window.__solarSystemTexturePacks`. At startup the WASM module probes
the WebGL context, picks its preferred pack (BC7 → BC3 → ASTC → ETC2) and uses it only if that
pack appears in the list; otherwise it stays on `.dds`. Leaving the variable unset is a supported
configuration and changes nothing. See `docs/plans/PORTING_GUIDE.md` § 3d.

### Distribution options

| Option | Assessment |
|---|---|
| Object storage + CDN | **Recommended.** Handles several GB cheaply, supports immutable version prefixes, range requests, CORS, and independent app/asset deploys. |
| GitHub Releases | Useful as a versioned recovery source or for downloadable asset archives. Multi-part bundles and release bandwidth make it less convenient as the browser's hot path. |
| Separate Git LFS repo | Acceptable as an authoring source with a deploy hook, but LFS quotas and checkout/deploy overhead still require a serving origin. Do not point the browser at Git LFS URLs. |
| Content-addressed manifest | Recommended as a verification layer on top of object storage. Fill each manifest `sha256` after publishing; changing content requires a new asset version rather than overwriting a cached key. |

The committed manifest lists every bundled low-resolution DDS, every runtime-hosted high-resolution
DDS referenced by the application, and the optional sound files.
`sha256` may be `null` while an asset is unavailable in a source checkout. The deploy command verifies
every non-null checksum and refuses to publish if a required listed asset is missing. Low-resolution
placeholders stay in git and are also uploaded under `resource/textures_low/` for staged requests.

### Required HTTP headers

Full matrix, production recommendations, and local testing: **[docs/CROSS_ORIGIN_HEADERS.md](docs/CROSS_ORIGIN_HEADERS.md)**.

**Summary:** This build uses no pthreads / `SharedArrayBuffer` (and no `ASYNCIFY`/`JSPI`), so **COEP/COOP are optional**. The simplest production setup omits them on both app and CDN.

| Deployment | App origin (`app.example.com`) | Asset CDN (`cdn.example.com`) |
|------------|-------------------------------|------------------------------|
| **Recommended today** | No COEP/COOP | `Access-Control-Allow-Origin: *` + `Cross-Origin-Resource-Policy: cross-origin` |
| **If adding pthreads later** | `Cross-Origin-Embedder-Policy: require-corp` + `Cross-Origin-Opener-Policy: same-origin` | CORS + CORP only — **never** COEP/COOP on DDS/MP3 |

For **same-origin** assets (default when `VITE_ASSET_BASE` is unset), no CORS or CORP headers are required.

`emscripten_async_wget2` uses CORS-enabled XHR. Under COEP, cross-origin assets need `Cross-Origin-Resource-Policy: cross-origin` in addition to `Access-Control-Allow-Origin`. Failed fetches log `Failed to download … Status: N` in the console — check the Network tab for 0-status or missing CORP.

**Local COEP testing:** `web/vite.config.ts` sets COEP+COOP on the Vite dev/preview server. Use `npm run serve:mock-cdn` plus `VITE_ASSET_BASE=http://127.0.0.1:5199/` to simulate a subdomain CDN, then `npm run verify:cross-origin`.

**test.1ink.us note:** The live host applies `require-corp` to HTML *and* DDS responses via a global Apache rule. That works with current CORS+CORP but is **misconfigured** — remove COEP/COOP from the asset vhost; keep them on the app vhost only if you need `crossOriginIsolated`.

For versioned asset prefixes on a CDN, prefer immutable caching:

```http
Cache-Control: public, max-age=31536000, immutable
```

Keep `asset-manifest.json` on a shorter cache lifetime only if a stable alias points at the newest
version. A manifest inside an immutable version directory can use the immutable policy too.

For an S3-compatible origin, publish the three directories first and the manifest last. This makes
the manifest the completion marker for a release (adapt the endpoint/profile flags for R2 or B2):

```bash
ASSET_URI=s3://solar-system-assets/solar-system/2026.07.0/resource
aws s3 sync resource/textures/ "$ASSET_URI/textures/" --cache-control 'public,max-age=31536000,immutable'
aws s3 sync resource/textures_low/ "$ASSET_URI/textures_low/" --cache-control 'public,max-age=31536000,immutable'
aws s3 sync resource/textures_mid/ "$ASSET_URI/textures_mid/" --cache-control 'public,max-age=31536000,immutable'
aws s3 sync resource/sounds/ "$ASSET_URI/sounds/" --cache-control 'public,max-age=31536000,immutable'
aws s3 cp resource/asset-manifest.json "$ASSET_URI/asset-manifest.json" --cache-control 'public,max-age=31536000,immutable'
```

Background music uses the same origin and `VITE_ASSET_BASE` resolution as textures. The five
Stellardrone MP3 files live under `resource/sounds/` and are **not** embedded in the WASM
`.data` bundle (they are stored via Git LFS and may be absent in local checkouts). At runtime
the web build streams them with an `HTMLAudioElement` from `web/src/music.ts` (shuffled
playlist, 5 s fades, loops); the WASM module opens no audio device:

- `[Audio] Now playing: ...` when a track starts
- `[Audio] Missing track (skipped): resource/sounds/...` on 404 or offline hosts

Missing tracks do not block the loading screen; playback starts on the first user gesture if
the browser blocks autoplay. C++ only reports a 0–1 proximity duck via `Module.onMusicDuck`. Use the settings panel **Music volume** slider or **Mute music**
toggle (persisted in `localStorage`) to control output. Page Up/Page Down still adjust volume
from the keyboard.

Configure CORS on the bucket and response-header/CORP injection on the CDN before switching
`VITE_ASSET_BASE` to the new version. Keep the previous version prefix available for rollback.

### Terrain tiles

The Moon, Mars, Mercury and Earth (catalog `render.terrain`) draw height tiles instead of
their sphere when the camera is low, on Medium and Full (docs/ARCHITECTURE.md §11.3). The
tiles are not in git or in `SolarSystem.data`: bake them by hand from the public elevation
models named in each row's attribution, then publish `terrain/` with the other runtime assets.
Without them a body simply stays its sphere.

```bash
pip install numpy gdal          # GDAL for the source rasters (a global .npy works without it)
python3 scripts/bake-terrain-tiles.py moon --source LDEM_118M.tif --datum-km 1737.4 \
    --levels 6 --region -89.9 0 60 9 --out build/terrain
cp -r build/terrain/moon resource/terrain/   # then: node scripts/generate-planet-metadata.mjs --write-checksums
```

`--levels` bakes the whole body to that depth, and each `--region LAT LON RADIUS_KM MAX_LEVEL`
goes deeper around one place (Shackleton above, Olympus Mons with `18.65 -133.8 400 9` on
Mars). Repeat `--source` in priority order (Earth: SRTM, then ETOPO 2022 for the sea floor and
the rest); `--datum-km` is the radius the source's heights are measured from. Each
`terrain/<body>/tileset.json` is listed (optional) in `resource/asset-manifest.json` and
records the SHA-256 of every tile. Tiles are fetched through the same asset cache as
textures, so a body visited once still draws its tiles offline. For `npm run dev`, put a
baked set under `web/public/resource/terrain/`.

### Small bodies and the Gaia star field

The real asteroids and the deeper star layers (docs/ARCHITECTURE.md §15) are deploy artifacts
too: bake them, then publish `resource/smallbodies/` and `resource/stars/` beside the textures.
Without them the belt stays procedural and the star field is the preloaded base layer
(`resource/sky/stars_base.bin`, committed).

```bash
pip install numpy rebound reboundx
python3 scripts/bake-small-bodies.py --download        # MPCORB, comets, JPL NEO orbits + CAD; ~2 h on 4 cores
python3 scripts/check-small-bodies-horizons.py          # spot-check against JPL Horizons
python3 scripts/bake-gaia-tiles.py                      # Gaia DR3 to G 12 (~3 M stars) via a TAP mirror
```

`--no-nbody` skips the NEO integration (every family single-epoch, minutes); `--gmax 9.5` stops
the star bake at Medium's depth; `--base-only` refreshes the committed base layer. Both are
fetched through the same asset cache as textures.

### Separate deployment

`web/deploy.py` has independent `app` and `assets` targets. It reads connection details from the
environment, checks SSH host keys, validates the asset manifest, and never stores credentials in
the repository:

```bash
export SOLAR_DEPLOY_HOST=files.example.com
export SOLAR_DEPLOY_USER=deploy
export SOLAR_DEPLOY_KEY_FILE="$HOME/.ssh/solar-assets"
export SOLAR_DEPLOY_APP_REMOTE=public_html/solar-system
export SOLAR_DEPLOY_ASSET_REMOTE=public_html/solar-assets/2026.07.0/resource

cd web
python3 -m venv .venv-deploy && .venv-deploy/bin/pip install -r requirements-deploy.txt   # paramiko, once
python3 deploy.py app --dry-run   # what would happen; needs neither paramiko nor a connection
python3 deploy.py app       # uploads dist/ (not dist/resource/, see below)
python3 deploy.py assets    # uploads resource/{models,textures,textures_low,textures_mid,sounds,terrain,...} + manifest
# Or publish both explicitly:
python3 deploy.py all
```

`SOLAR_DEPLOY_PASSWORD` is supported for CI but a key or an interactive password is preferred.
Use `--dry-run` to inspect an upload without connecting. SFTP cannot set HTTP response headers;
configure the headers and cache policy on the web server, bucket, or CDN distribution.

An upload cannot replace a real asset with a stand-in. `build-web.sh` copies 136-192 byte placeholder
textures into `dist/resource/` so a preview never answers a missing DDS with `index.html`; `deploy.py` therefore
leaves `resource/` to the `assets` target, lets any placeholder-sized `.dds`/`.ktx2` only *create* a missing remote
file, refuses a runtime asset that would replace a larger remote one (`--allow-shrink` to override), and plans every
file before uploading any.

A deploy does not write into the served directory. It copies each remote root to `<root>.next-<UTC time>`, uploads
there, and swaps it in with two renames, keeping the previous tree as `<root>.bak-<UTC time>` with a `.sha256` list
beside it. `deploy.py switch --live <root> --to <tree>` rolls back or forward, `backup` and `verify` make and check a
copy (`--no-backup` uploads straight into the live tree instead). This needs a shell on the server, room there for
another copy of the tree, and no symbolic links inside it. Procedure: [docs/RELEASE.md](docs/RELEASE.md).
The staging and production roots, `VITE_BASE`, and how to check a deployment are in [docs/RELEASE.md](docs/RELEASE.md).

<h2 id="limitations">Limitations</h2>

Due to virtual memory limitations (mainly if the executable file is compiled with a 32-bit 
compiler and uses 32-bit libraries, as in my case), a `bad_alloc` exception may be thrown when 
launching the entire Solar System at once (with all planets, satellites, etc.).

<h2 id="screenshots-and-videos">Project screenshots and video snippets</h2>

If you want to see all the beauties of the Solar System in person,
[download](https://github.com/GlebchanskyGit/SolarSystem-3D/releases) the archive and run the 
executables I've specially prepared for you.

More screenshots and video snippets can be seen [here](https://ibb.co/album/8Y7GLh?sort=date_asc&page=1).

<h3 id="earth">Earth</h3>
<p align="center">
    <img src="doc/screenshots/Earth4.jpg" alt="Earth"/>
</p>

<h3 id="earth-clouds-shadow">The shadow of the clouds on Earth</h3>
<p align="center">
    <img src="doc/screenshots/Earth_CloudsShadow.jpg" alt="The shadow of the clouds on Earth"/>
</p>

<h3 id="view-from-moon-to-earth">View from the Moon to Earth</h3>
<p align="center">
    <img src="doc/screenshots/Earth_MoonEarthBack.jpg" alt="View from the Moon to Earth"/>
</p>

<h3 id="phobos-background-mars">Phobos in the background of Mars</h3>
<p align="center">
    <img src="doc/screenshots/Mars2_PhobosMars.jpg" alt="Phobos in the background of Mars"/>
</p>

<h3 id="jupiter">Jupiter</h3>
<p align="center">
    <img src="doc/screenshots/Jupiter.jpg" alt="Jupiter"/>
</p>

<h3 id="saturn-flyover-video">A video snippet of a flyover of Saturn</h3>
<p align="center">
    <img src="doc/gifs/FlyoverOfSaturn.gif" alt="A video snippet of a flyover of Saturn"/>
</p>

<h3 id="saturn">Saturn</h3>
<p align="center">   
    <img src="doc/screenshots/Saturn_LeftSide2.jpg" alt="Saturn screenshot"/>
</p>

<h3 id="saturn-with-titan-from-behind">Saturn with Titan from behind</h3>
<p align="center">   
    <img src="doc/screenshots/Saturn_Back_Titan.jpg" alt="Saturn with Titan from behind"/>
</p>

<h3 id="saturn-with-mimas-and-titan">Saturn with Mimas and Titan</h3>
<p align="center">   
    <img src="doc/screenshots/Saturn_MimasTitan.jpg" alt="Saturn with Mimas and Titan"/>
</p>

<h3 id="shadow-of-titan">Shadow of Titan</h3>
<p align="center">   
    <img src="doc/screenshots/Saturn_TitanShadow2.jpg" alt="Shadow of Titan"/>
</p>

<h3 id="uranus">Uranus</h3>
<p align="center">   
    <img src="doc/screenshots/Uranus.jpg" alt="Uranus"/>
</p>

<h3 id="uranus-from-behind">Uranus from behind</h3>
<p align="center">   
    <img src="doc/screenshots/Uranus_Back.jpg" alt="Uranus from behind"/>
</p>

<h3 id="triton-background-neptune">Triton in the background of Neptune</h3>
<p align="center">
    <img src="doc/screenshots/Neptune_TritonNeptune2.jpg" alt="Triton in the background of Neptune"/>
</p>

<h3 id="pluto">Pluto</h3>
<p align="center">
    <img src="doc/screenshots/Pluto.jpg" alt="Pluto"/>
</p>

<h3 id="sun">Sun</h3>
<p align="center">
    <img src="doc/screenshots/Sun2.jpg" alt="Sun"/>
</p>

<h3 id="sun-modified-1">Sun with modified parameters 1</h3>
<p align="center">
    <img src="doc/screenshots/Modified_Sun1.jpg" alt="Sun with modified parameters 1"/>
</p>

<h3 id="sun-modified-2">Sun with modified parameters 2</h3>
<p align="center">
    <img src="doc/screenshots/Modified_Sun2.jpg" alt="Sun with modified parameters 2"/>
</p>
