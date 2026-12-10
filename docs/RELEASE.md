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

`deploy.py` plans every file before it uploads any, uploads into a copy of the remote root that it then swaps in (the previous
tree stays as `<root>.bak-<UTC time>`), and cannot let a stand-in overwrite a real asset (README, "Separate deployment"). The dry run lists a placeholder only as `CREATE-ONLY`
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

## Performance and edge-case hardening (step 4, #190)

### Caching and versioned URLs

- **Binaries are versioned.** `build-web.sh` still copies `SolarSystem.wasm`, `.data` and `SolarSystem-mt.js/.wasm` into
  `web/public/`, but `vite build` moves them into `dist/wasm/<release>/`, where `<release>` is a hash of their bytes
  (`web/vite.wasmRelease.ts`), and writes `.br` and `.gz` beside each. `version.json` names it (`wasmRelease`), and the
  page resolves every binary there (`wasmBinaryBase` in `wasmVariant.ts`). The bundled glue is inside Vite's hashed
  `assets/index-*.js`, so new HTML can only ever load new JS and the new `.wasm`. The names inside the folder are
  unchanged because the threaded glue starts its workers from `new URL("SolarSystem-mt.js", import.meta.url)`.
  `npm run dev` has no release folder. Old `wasm/<release>/` folders on the server are harmless; `deploy.py` never
  deletes, so prune them by hand once no page can still be open on them.
- **Server rules** are `web/public/.htaccess` (Apache 2.4, needs `AllowOverride FileInfo Indexes` or `All`):
  `no-cache` for everything unversioned (HTML, `version.json`, `resource/`: an unchanged file costs a 304),
  `public, max-age=31536000, immutable` only for `assets/<name>-<hash>.*` and `wasm/<release>/`; the precompressed
  `.br`/`.gz` when the browser accepts them (`RemoveType .br .gz`, or Debian's `application/x-gzip` replaces the
  type and the worker script is refused); `ErrorDocument 404 default` (a real 404, not the host's 302); and no
  COEP/COOP on data responses (scripts keep them: the threaded glue is also a worker script). It was checked against
  a local Apache 2.4.58 with the live host's global COEP, `ExpiresDefault` and off-site `ErrorDocument` rules.
  Another server needs the same rules in its own form.
- **The texture cache is per release.** `assetCache.ts` names its Cache API store after the build's commit
  (`assetCacheRelease`), so a deploy starts every returning visitor with an empty store and the old one is deleted. A
  miss is fetched with `cache: 'no-cache'`, so the HTTP cache cannot hand back a file replaced at the same URL either.
  A failed write (quota, private mode) stops further writes; downloads carry on.
- `verify-deployment.mjs` checks all of this on a deployment ("delivery": revalidation on HTML and `version.json`,
  `immutable` + compression on every binary, no COEP on data, a 404 for a missing path).

### Failures after start-up

`globalErrors.ts` turns what used to be a frozen or silently broken page into the fatal panel: `Module.onAbort` (an
out-of-memory `std::bad_alloc`, a failed check, a trap) shows "The simulation stopped" or "Out of memory" with Reload
only, into the view the page had; an uncaught error or unhandled rejection shows "Something went wrong" with Continue
and Reload. Cross-origin "Script error." events and the ResizeObserver notice are ignored. `?crashtest=1` exposes
`window.__solarSystemCrashTest.abort()` (the `DebugAbort` export), which `e2e/fatalErrors.spec.ts` uses.

### Texture limits

- At run time the web build never uploads a texture larger than 8192 px, or 4096 px on a phone
  (`kWebTextureSizeCap` / `kMobileTextureSizeCap`, `src/assets/TextureDecode.h`). A map with a mip chain starts at
  the first level that fits (logged as `[Texture] … uploading from mip level N`); one without a chain that is too
  large is still rejected, and the body keeps its lower tier. Native is uncapped (goldens unchanged).
- `scripts/check-texture-limits.mjs` reads only the headers and fails a texture over the cap (`textures_mid/` at
  4096) or without a mip chain down to 4 px: `--dir <tree>` before uploading, `--url <app url>` for a deployment.
  `scripts/generate_web_textures.py` writes such a tree (BC3, 8192 cap, full chain); `convert_textures_ktx2.py`
  makes the KTX2 packs, which a deployment announces with `VITE_TEXTURE_PACKS`.
- Node's `fetch` ignores `HTTPS_PROXY`: behind a proxy run these scripts with `NODE_USE_ENV_PROXY=1`.

### Budgets and the soak test

- **Size (CI):** `check-bundle-size.mjs` also gates `budgets.firstLoadCompressedBytes` in `bundle-size-baseline.json`:
  index.html and the app JS and CSS as gzip (mod_deflate compresses them on the fly), plus the larger `.wasm`,
  the `.data` and the threaded glue as their precompressed `.br`.
- **Run time (agreed in #190, measured on named hardware):** desktop Full median 60 fps; mid-range phone Low 30 fps;
  interactive in under 10 s on a cold 25 Mbit/s connection; peak memory under 700 MB desktop and 450 MB mobile.
  With `?perf=1`, `window.__solarSystemPerf.latest()` gives frame stats and `wasmMemoryBytes()` the Wasm heap.
- **Soak:** `node web/scripts/soak.mjs <app url> --minutes 30 --quality full --out soak.json` jumps to every star
  system and focuses every Sol planet until time is up, sampling every 10 s. It fails on the fatal panel, a page or
  console error, a context loss, or memory whose last quarter is more than 10 % above its peak during the first tour.
  Headless Chromium renders with SwiftShader: use its memory and error results, not its frame times.

## Production release and rollback (step 5, #191)

Do not start until #187–#190 are closed with their State of the App reports. From then on `main` takes release
fixes only. Release notes: [RELEASE_NOTES.md](RELEASE_NOTES.md).

### How a deploy switches

`deploy.py` never writes into the served directory. For each remote root it checksums the live tree, copies it to
`<root>.next-<UTC time>`, checks the copy, uploads into the copy, then renames the live tree to
`<root>.bak-<UTC time>` and the copy to `<root>`. A deploy that fails before the renames leaves the site as it was
(delete the `.next-` directory and the new `.sha256`). Release with `all`: an `assets` deploy to a `resource/` inside the app
root leaves `resource.bak-…` inside the served tree, where every later copy carries it; remove it. Because the new tree starts as a copy, files of the old build stay served, so a page
that is still open keeps working. Between the two renames the URL is briefly absent.

| Command | Does |
|---|---|
| `deploy.py all` (or `app`, `assets`) | the staged deploy above |
| `deploy.py backup --app-remote <root>` | a separate verified copy `<root>.bak-<UTC time>` plus `.sha256`; the live tree is only read |
| `deploy.py verify --tree <copy>` | the copy matches its `.sha256`: nothing changed, missing or added |
| `deploy.py switch --live <root> --to <tree>` | serve `<tree>` at `<root>`, keeping what was there as a new `.bak-`. Rolls back and forward |

`--to` is checked first when it has a `.sha256` (`--no-verify` skips that). A tree that `switch` took out of service
has none. `.bak-` and `.next-` directories sit beside the root, so they are reachable by URL if the root's parent is
served: remove or deny them after the watch period.

### Before the release

On the server:

- `ls -la <webroot>/solar-system`. On 2026-12-09 the directory URL and `index.html` answered with **different files**
  (6874 B of UTF-16 against 3436 B of UTF-8), so some other default document is in front. The new `.htaccess` names
  `index.html` (`DirectoryIndex`), which needs `AllowOverride Indexes`. Note any existing `.htaccess` there: the
  deploy replaces it, and `switch` brings it back.
- `find <webroot>/solar-system -type l` must print nothing (`deploy.py` refuses a tree with symbolic links).
- `du -sh <webroot>/solar-system` and `df -h`: the backup and the staged deploy each need room for a full copy.

Then take the pre-release backup, which nothing later renames or writes to, and prove it can be read back:

```bash
python3 deploy.py backup --app-remote <webroot>/solar-system        # note the printed path
python3 deploy.py verify --tree <that path>
rsync -a <user>@<host>:<that path>{,.sha256} <local backup dir>/    # an off-server copy
(cd <local backup dir>/solar-system.bak-* && sha256sum --quiet -c ../*.sha256)
```

Check the real assets before uploading them: `node scripts/check-texture-limits.mjs --dir <asset tree>`. The new build
does not upload a texture over 8192 px that has no mip chain, so the live site's current maps must be replaced.

### Release candidate

Set the version in `web/package.json` (and the lock file), tag `v1.0.0-rc.1`, build from a clean clone at the tag, and
deploy and check it on staging as in "Releasing to staging", then run `npm run test:smoke:live` there.

### Rehearsal on staging

Deploy twice, so there is a previous tree, then:

```bash
time python3 deploy.py switch --live <webroot>/solar-system-staging --to <the .bak- path the deploy printed>
node ../scripts/verify-deployment.mjs https://test.1ink.us/solar-system-staging/ --expect-sha <previous sha>
time python3 deploy.py switch --live <webroot>/solar-system-staging --to <the .bak- path the rollback printed>
node ../scripts/verify-deployment.mjs https://test.1ink.us/solar-system-staging/ --dist dist
```

| Rehearsal date | Tree size | Rollback (with checksum check) | Roll-forward | Page checked after each |
|---|---|---|---|---|
| not yet done | | | | |

### Production

1. **Before deploying**, open the current production site in the browser that will do the warm-cache check and leave
   its profile alone. This cannot be done afterwards.
2. Build the release commit from a clean clone (`npm ci && npm run build`, default base). Point the deploy at
   production, replacing whatever the staging steps exported:

   ```bash
   export SOLAR_DEPLOY_APP_REMOTE=<webroot>/solar-system
   export SOLAR_DEPLOY_ASSET_REMOTE=<webroot>/solar-system/resource
   python3 deploy.py all --asset-source <assets> --dry-run     # every destination must be under solar-system/
   python3 deploy.py all --asset-source <assets>
   ```
3. `node ../scripts/verify-deployment.mjs https://test.1ink.us/solar-system/ --dist dist`
4. `SMOKE_LIVE_URL=https://test.1ink.us/solar-system/ SMOKE_EXPECT_SHA=<sha> npm run test:smoke:live`
5. Reload in the warm browser: console and network clean, `[Build]` line shows the new SHA. Check one desktop and one
   phone with a hardware GPU.
6. Watch for 24 hours (repeat 3 and 4, read the server's error log; the app sends no telemetry).
7. Tag `v1.0.0` on the SHA in production's `version.json`, not on a later commit, and publish the GitHub release.

### Rollback plan

**Decides:** the repository owner.

**Triggers** (any one, seen on production):

- the page does not start (blank, or the fatal panel) on a supported desktop browser or phone;
- `verify-deployment.mjs` fails on `version.json`, the page, or a core resource;
- the live smoke run has a page error, console error or failed request that staging did not have;
- reproducible crashes, context loss or black bodies reported during the watch.

**Commands:**

```bash
cd web
export SOLAR_DEPLOY_HOST=… SOLAR_DEPLOY_USER=… SOLAR_DEPLOY_KEY_FILE=…
python3 deploy.py switch --live <webroot>/solar-system --to <the .bak- path the production deploy printed>
curl -sI https://test.1ink.us/solar-system/            # then load the page and read the console
```

If that tree is lost or fails its check, copy the pre-release backup on the server (`cp -a <backup> <webroot>/restore`)
and switch to the copy, so that the backup itself stays. With a separate asset root, switch the app first, then the assets.
The June build has no `version.json`, so `verify-deployment.mjs` cannot name it: check the page by loading it.

**Cache implications:**

- The June site sends `max-age=600` on HTML and `max-age=172800` on its unversioned `.wasm`, `.data` and textures. After
  the release, a browser may show the old page for up to 10 minutes; its files are still on the server.
- The new `.htaccess` sends `no-cache` on HTML and `resource/`, so a browser that loaded the new release revalidates and
  gets the restored files on its next load. Vite's hashed `assets/` and `wasm/<hash>/` stay cached and unused.
- A rollback to the June tree also restores the June headers.

**Expected duration:** the switch is two renames. Checking the checksums first reads the whole tree; record the time in
the rehearsal table, and use `--no-verify` if the site is unusable and the tree was just verified.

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
