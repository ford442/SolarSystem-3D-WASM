# SolarSystem 3D 1.0.0 — release notes (draft)

Draft for the GitHub release (step 5, #191). Not released: no `v1.0.0` tag exists. Changes are since the production
deploy of 2026-06-29. Re-check "Known issues" and "Supported browsers" against the release candidate before publishing.

## New

- **Sky from the ground (Observe):** a latitude, longitude and UTC instant; Sun, Moon, planets, stars, constellation
  lines, daytime and refraction, eclipses, telescope fields down to 0.25°.
- **More of the system:** moons placed from Keplerian elements with eclipses from the ephemeris; Ceres, Vesta, Eris,
  Haumea, Makemake and 1P/Halley; asteroid and Kuiper belts; real asteroids, comets and the Gaia star field where the
  deployment carries that data.
- **Other star systems:** a catalogue of exoplanet systems to jump to.
- **Flight planner:** porkchop plots, planned transfers, Voyager, Cassini and New Horizons flights, chase camera.
- **Space weather:** solar wind, magnetospheres, magnetic field lines, auroras, sunspot cycle, coronal mass ejections.
- **Scale and surfaces:** a true-scale mode, terrain on the Moon, Mars, Mercury and Earth where tiles are deployed,
  atmospheres for the giant planets.
- **Sharing and viewing:** deep links, planet cards, an inner-system tour, cinematic timelines with video capture,
  WebXR.

## Better

- A threaded build runs on cross-origin isolated pages.
- GPU texture format chosen at run time, with a CPU fallback.
- Rebuilds the scene when the browser restores a lost graphics context; failures after start-up show a panel with a
  reload link.
- Binaries are served at versioned URLs, so a new page cannot load an old `.wasm`.
- A credits and licences dialog; the on-screen font is now Liberation Sans.

## Supported browsers

Requires WebGL 2 and WebAssembly with SIMD and native exception handling. Automated tests run in Chromium only, with software
rendering. **Firefox, Safari, phones and hardware GPUs have not been tested** for this release.

## Known issues

- The largest texture uploaded is 8192 px (4096 px on phones), or the GPU's own limit if that is smaller. A larger
  map starts at its first mip level that fits; with no such level it is not uploaded and the body keeps its lower
  resolution. The large textures on the June site have one level only and need replacing.
- A lost graphics context that the browser never restores leaves the picture frozen, with no reload panel.
- Losing the context while the scene is still being built can leave placeholder textures, or stop the app with the
  fatal panel (fix proposed in #199; remove this item once it is merged).
- 99 of the 207 required assets in the manifest were not served by the June site ([RELEASE.md](RELEASE.md), "Known gaps").
- The sources and licences of the planet textures and the skybox are not recorded, and the music licence is
  unconfirmed ([CREDITS.md](CREDITS.md)).
- The WebGPU backend is an opt-in first phase; the renderer is WebGL 2.

## Credits

[CREDITS.md](CREDITS.md): Gaia DR3 (ESA, CC BY-SA 3.0 IGO), Hipparcos, Yale Bright Star Catalogue, NASA/JPL, USGS, NOAA,
the Minor Planet Center, the NASA Exoplanet Archive, Stellardrone, Liberation Fonts, and the open-source libraries.
