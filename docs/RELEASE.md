# Release runbook

How a commit of `main` becomes a build that is checked, deployed to a staging URL, and recognisable as that commit.
Step 1 of the release sequence (tracking issue #185, step issue #187); the next steps (#188 onward) add the smoke test
against the deployed app and the production switch.

## Which build is this?

Every web build carries its commit.

| Where | What |
|---|---|
| `<base>version.json` | `sha` (full 40 hex), `dirty`, `time` (UTC), `base`, `toolchain` (node, vite, and the emsdk / build type / `-Werror` of the `build-web.sh` run that made the `.wasm`) |
| Browser console, first line | `[Build] <sha> built <time> base=<base>` (`<sha>+dirty` if tracked files had edits) |
| `import.meta.env.VITE_BUILD_SHA` / `VITE_BUILD_TIME` | the same two values, baked in by `web/vite.buildInfo.ts` |

`sha` comes from `BUILD_SHA` if set (a `git archive` export or a container build has no `.git`), else `git rev-parse HEAD`,
else `GITHUB_SHA`, else `unknown`. `SOURCE_DATE_EPOCH` fixes `time`. **A build with `dirty: true` is not that commit**:
`scripts/verify-deployment.mjs` fails it.

## URLs and the base path

| | URL | Vite base | Server directory |
|---|---|---|---|
| Production | `https://test.1ink.us/solar-system/` | `/solar-system/` (the default) | the existing live tree: **never a deploy target before step 5** |
| Staging | `https://test.1ink.us/solar-system-staging/` | `VITE_BASE=/solar-system-staging/` | a sibling directory of the live one |

The staging name is the sibling the issue suggested; the directory has to exist on the server and be served at that URL
(that is server configuration, outside this repository). Staging never shares a directory with production, so a
deploy to it cannot touch the live tree.

`VITE_BASE` is read by `web/vite.config.ts` (`web/src/buildBase.ts` validates it: a path such as `/a/b/`, or an
`https://` URL; anything with spaces or `..` is an error). Everything at runtime derives from `import.meta.env.BASE_URL`,
so no other file needs changing. The test servers still default to `/solar-system/`; for another base give them the URL
(`SMOKE_TEST_URL=https://…/solar-system-staging/`).

## Toolchain pins

- **Emscripten**: `.emsdk-version` at the repo root is the only place. CI reads it (and keys the Assimp cache on it);
  `build-web.sh` warns when `emcc` is another version. The WebGPU port's Dawn tag (`scripts/setup-webgpu-toolchain.sh`)
  is the one that Emscripten release pins, so change both together.
- **Runner image**: the workflows use `ubuntu-24.04`, not `ubuntu-latest`, which now resolves to 26.04; on that image the
  Native Linux job's `clang-tidy-diff` was "command not found" (the 24.04 `clang-tidy` package links it). `scripts/run-clang-tidy-diff.sh` finds the tool by
  any of its names and fails (rather than passes) when there is none.
- **Dawn**: `scripts/setup-webgpu-toolchain.sh` clones from `https://github.com/google/dawn` (`DAWN_REPO` overrides). The
  `vYYYYMMDD.HHMMSS` release tags exist there and not on `dawn.googlesource.com`.
- **Build parallelism**: `build-web.sh` exports `BUILD_JOBS` (default `nproc`) to `setup_web_dependencies.sh`, which used
  to fall back to 55 jobs.

## CI

Native Linux build, Web build and Texture verification run on pull requests to `main` **and on every push to `main`**.
A pull request cancels its own superseded runs; runs on `main` are never cancelled, so every commit has a result.

Web build, in order: planet metadata / texture-unit / wasm-export generator checks, ESLint, Prettier, `tsc` + `vite build`,
**bundle sizes**, Vitest, generator script tests, deploy script tests, Playwright smoke (threaded and single-threaded).
Smoke and Texture verification are step 2's (#188); see "Browser verification" below.

### Browser verification

`npm run test:smoke` (Playwright, `web/e2e/`) runs every spec against the production preview twice: `threaded`
(cross-origin isolated, `SolarSystem-mt.wasm`, jobs on workers) and `single` (no isolation, jobs inline). Retries are off.

- **Strict by default.** Every spec imports `test` from `e2e/support/strict.ts`. While it runs, a collector watches for
  `console.error`, page errors, `requestfailed`, any status 400+, a non-document response that came back as `text/html`
  (a SPA fallback answering for a missing file) and console lines that mean an asset was replaced by a stand-in (`Created
  4x4 fallback texture`, `not a DDS file`, `[Texture] Warning`, `[Audio]`, ...). The test fails afterwards if any is
  left. There is no allowlist: a test that provokes one on purpose says so with `strict.expect(pattern, reason, kind)`,
  and that call fails too if the thing never happens. `e2e/support/collector.vitest.ts` proves the collector fails on a
  removed asset and on a thrown page error.
- **No dependency on deploy-only files.** The preview started by `playwright.config.ts` (and the Texture-verification job)
  runs with `SOLARSYSTEM_TEST_FIXTURES=1` (`web/vite.testFixtures.ts`): the Phobos/Deimos/ring meshes, `Star_Spectrum_Low.dds`
  and `flares_bright_Low.dds` come from `tests/fixtures/web-assets/` when `dist/` has none, and any other missing file
  answers a real 404 instead of `vite preview`'s `200 index.html`. The fixtures are written by
  `scripts/make-test-fixtures.py` (CI checks they are reproducible). They never enter `dist/` or `resource/`, so
  `deploy.py` cannot upload one over a real asset.
- **Against a deployment**, no local server is started:

  ```bash
  cd web
  SMOKE_LIVE_URL=https://host/solar-system-staging/ SMOKE_EXPECT_SHA=<full sha> npm run test:smoke:live
  ```

  `e2e/buildInfo.spec.ts` asserts `version.json` names `SMOKE_EXPECT_SHA`, is not `dirty`, and equals the `[Build]` line the
  page prints. The deployed server's own headers decide which build loads (`jobs.spec.ts` checks whichever one did).
  A deployment has no fixtures, so a missing core resource there fails the run, as it should.

### Bundle-size gate

`scripts/check-bundle-size.mjs` compares the raw sizes of `SolarSystem.wasm`, `SolarSystem-mt.wasm`, `SolarSystem.data`,
both Emscripten glue files, `index.html` and the app JS/CSS with `scripts/bundle-size-baseline.json` and fails when one grew
more than 10 %, or is missing. A growth you intend: build, run `npm run check:bundle-size -- --update` in `web/`, commit the
baseline, and say why. The baseline is taken with the emsdk in `.emsdk-version`; a different compiler moves the numbers.
An entry whose baseline is `null` is printed but not gated.

## Releasing to staging

(a) A fresh production build, from a clean clone at the commit being reported (no reused `dist/`, `build-web*/` or
`web/public` output):

```bash
git clone https://github.com/ford442/SolarSystem-3D-WASM.git release && cd release
git checkout <full sha>
source /path/to/emsdk/emsdk_env.sh            # emsdk $(cat .emsdk-version)
cd web
npm ci
VITE_BASE=/solar-system-staging/ SOLARSYSTEM_WERROR=ON npm run build
```

`npm run build` runs `build-web.sh` (both `.wasm` binaries, from-scratch Assimp builds, `-Werror`), then `tsc` and
`vite build`. Check `dist/version.json`: `sha` is the commit and `dirty` is `false`.

(b) Deploy to the **staging** directory (connection details in the environment, see the README; paramiko from
`web/requirements-deploy.txt`):

```bash
export SOLAR_DEPLOY_APP_REMOTE=<webroot>/solar-system-staging
export SOLAR_DEPLOY_ASSET_REMOTE=<webroot>/solar-system-staging/resource
python3 deploy.py all --asset-source <dir holding the real assets> --dry-run     # read the plan first
python3 deploy.py all --asset-source <dir holding the real assets>
node ../scripts/verify-deployment.mjs https://test.1ink.us/solar-system-staging/ --dist dist
```

`deploy.py` plans every file before it uploads any, copies each remote root to `<root>.bak-<UTC time>` first, and cannot let a
stand-in overwrite a real asset (README, "Separate deployment"). The dry run lists a placeholder only as `CREATE-ONLY`
(uploaded only if the remote file does not exist), and `resource/` is left to the `assets` target.

`verify-deployment.mjs` is read-only. It checks that `version.json` carries the expected `sha`, that the core resources the
page cannot start without are served (the five models, `Star_Spectrum_Low`, `flares_bright_Low`, the skybox), and that every
non-optional entry of `resource/asset-manifest.json` answers 200 with a non-HTML type. A missing path on this host
answers `302` to an off-site error page, so "not 404" does not mean "present".

(c) The "State of the App" report, from the deployed app at that commit: console and network capture, the smoke run, and
screenshots at 1366×768 and 390×844, against the template in the step issue.

## Visual polish (step 3, #189)

- `[hidden]` always wins: `style.css` has one global `[hidden] { display: none !important }`, so a component's own
  `display` can no longer reopen a panel the code closed. `e2e/support/pageContract.vitest.ts` fails without it.
- `resource/models/sphere.obj` is a radius-2 sphere (`scripts/generate_sphere.py`), the radius `SceneScale::kMeshRadius`
  and every size computed from it assume. The committed stand-in was radius 1 and 32x16 facets. `scripts/sphere-radius.test.mjs`
  fails when the file and the constant disagree. **The live `sphere.obj` has to be replaced too** (it is a deploy-only file
  on the server): check `verify-deployment.mjs` output and the atmosphere halo against the planet limb after deploying.
- The on-screen font is Liberation Sans (OFL), not Arial. Credits and licences: [CREDITS.md](CREDITS.md).

## Known gaps (as found on 2026-12-07)

- **The core models are not in git.** `phobos.obj`, `deimos.obj`, `saturn_ring.obj` and `uranus_ring.obj` exist only on the
  server; the repo has `resource/models/sphere.obj` alone, and the manifest does not list models. `deploy.py assets` now
  uploads `resource/models/` when it exists, so copy the four files there from the live tree before deploying, or
  staging will not start.
- **99 of the 207 required manifest assets are not served on the live site** (each answers `302`): all 85
  `textures_mid/*`, ten in `textures_low/` (the six skybox faces and Ceres/Vesta), and `textures/{Ceres,Vesta}_{Diffuse,Normal}.dds`
  (reproduce with `verify-deployment.mjs https://test.1ink.us/solar-system/`). The core resources all pass there; the page
  gets its skybox from the high-res path when the low-res one is missing. Each of the 99 is either uploaded from the real
  asset source or marked `"optional": true` in the manifest with a reason; that is a content decision and is not made here.
- 56 manifest entries have no `sha256` (`deploy.py assets --update-manifest` fills them from local files).
- `vite build` warns that `new URL("SolarSystem.wasm", import.meta.url)` does not exist at build time. It comes from the
  Emscripten glue; the page passes its own `locateFile`, so the URL is never used.
- Not covered by any check: Windows and macOS builds.
