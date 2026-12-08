# Credits and licences

What the app ships or depends on, where it comes from, and under what terms. The in-app list (Settings → "Credits and
licences…", `web/index.html` `#credits-dialog`) is the short form of this file; change both together.

Status column: **recorded** means the source and terms are written down in this repository; **to confirm** means they are
not, and the owner has to supply them before the release can claim attribution is complete (release step 3, #189).

| Asset | Source | Terms | Status |
|---|---|---|---|
| On-screen font, `resource/fonts/LiberationSans-Regular.ttf` | Liberation Fonts 2.1.5 (Google, Red Hat) | SIL Open Font License 1.1, full text in `resource/fonts/LICENSE-LiberationSans.txt` | recorded |
| Previous font, `Arial.ttf` | Monotype | Proprietary, not redistributable. **Removed**; Liberation Sans is metric-compatible and covers the Cyrillic labels | removed |
| Music, `resource/sounds/Stellardrone - *.mp3` (5 tracks) | Stellardrone | Creative Commons Attribution 4.0 per the artist's published terms (not checked from this build environment: confirm against the artist's page when the files are replaced) | to confirm |
| Planet and moon surface textures (`resource/textures*/`) | **Not recorded.** `ARCHITECTURE.md` §11 mentions a "Blue Marble / Solar System Scope" Earth map; nothing else names a source | unknown | **to confirm** |
| Skybox faces | **Not recorded** | unknown | **to confirm** |
| Terrain heights | MESSENGER MLA/MDIS (Mercury), SRTM v3 and ETOPO 2022 (Earth), MGS MOLA (Mars), LRO LOLA (Moon): NASA, USGS, NOAA | Public domain (`attribution` fields in `sol.catalog.json`) | recorded |
| Bright stars | Yale Bright Star Catalogue (CDS V/50) | Public domain | recorded |
| Faint stars | ESA Gaia DR3, Hipparcos | Gaia: CC BY-SA 3.0 IGO (`scripts/bake-gaia-tiles.py`) | recorded |
| Planet positions | JPL "Approximate Positions of the Planets" (Standish), Table 1 | NASA/JPL, public | recorded |
| Moon | Meeus, *Astronomical Algorithms*, ch. 47 | Published formulae | recorded |
| Asteroids and comets | Minor Planet Center `MPCORB.DAT`, `CometEls.txt`; JPL SBDB close-approach API | MPC / NASA, public data | recorded |
| Exoplanet systems | NASA Exoplanet Archive (PSCompPars) | NASA, public data | recorded |
| Libraries | Emscripten, GLFW, FreeType, Assimp, GLM, mp4-muxer, Vite | their own licences | see each project |

## Replacing a "to confirm" row

1. Put the source URL, author and licence in the table above, and in the in-app dialog if the licence asks for visible
   attribution (CC BY and CC BY-SA do).
2. If the licence does not allow redistribution, replace the file, do not hide the row.
