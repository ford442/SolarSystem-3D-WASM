#!/usr/bin/env node
// Bundle-size gate (CI: web-build.yml). Measures the WebAssembly and web artifacts after a build and
// fails when one has grown more than the tolerance (default 10 %) past scripts/bundle-size-baseline.json.
//
//   node scripts/check-bundle-size.mjs            # compare, print a table, exit 1 on growth
//   node scripts/check-bundle-size.mjs --update   # write the current sizes as the new baseline
//
// Run it after `build-web.sh` and `vite build`. Raw bytes only: they are deterministic for one
// toolchain, and the baseline records which one it was taken with (.emsdk-version). An entry whose
// baseline is null is printed but not gated, so a new artifact can be added before its size is known.
// A missing artifact fails: a build that lost its .wasm must not pass for being smaller.
//
// Absolute budget (release step 4, #190): the bytes a cold first visit downloads before the scene can start
// (index.html, the app JS and CSS, the larger .wasm, the .data and the threaded glue), encoded as the server
// sends them (web/public/.htaccess), must stay under `budgets.firstLoadCompressedBytes`: the binaries as the
// precompressed .br in wasm/<release>/, the page's text as mod_deflate gzips it on the fly (level 6). The
// relative gate stops a jump; this stops slow creep across baseline refreshes.
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
import { brotliCompressSync, gzipSync, constants as zlib } from 'node:zlib';
import { dirname, join } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
export const BASELINE_PATH = join(root, 'scripts', 'bundle-size-baseline.json');

/** What is measured: a name, and a path (or a directory + extension, summed) relative to the repo root. */
export const ARTIFACTS = [
  { name: 'SolarSystem.wasm', path: 'web/public/SolarSystem.wasm' },
  { name: 'SolarSystem-mt.wasm', path: 'web/public/SolarSystem-mt.wasm' },
  { name: 'SolarSystem.data', path: 'web/public/SolarSystem.data' },
  { name: 'SolarSystem.js (glue)', path: 'web/src/SolarSystem.js' },
  { name: 'SolarSystem-mt.js (glue)', path: 'web/public/SolarSystem-mt.js' },
  { name: 'index.html', path: 'web/dist/index.html' },
  { name: 'app JS (dist/assets/*.js)', dir: 'web/dist/assets', ext: '.js' },
  { name: 'app CSS (dist/assets/*.css)', dir: 'web/dist/assets', ext: '.css' },
];

/** What a cold first visit downloads before the scene starts; the page loads one of the two .wasm files. */
export const FIRST_LOAD = {
  /** Compressed on the fly: gzip. */
  text: ['web/dist/index.html'],
  textDirs: [
    { dir: 'web/dist/assets', ext: '.js' },
    { dir: 'web/dist/assets', ext: '.css' },
  ],
  /** Precompressed at build time: Brotli. */
  binaries: ['web/public/SolarSystem.data', 'web/public/SolarSystem-mt.js'],
  oneOf: ['web/public/SolarSystem.wasm', 'web/public/SolarSystem-mt.wasm'],
};

/** mod_deflate's default level (DeflateCompressionLevel is zlib's 6). */
const gzip = (bytes) => gzipSync(bytes, { level: 6 }).length;

const brotli = (bytes) =>
  brotliCompressSync(bytes, {
    params: { [zlib.BROTLI_PARAM_QUALITY]: 11, [zlib.BROTLI_PARAM_SIZE_HINT]: bytes.length },
  }).length;

/** The .br the build already wrote for a binary (web/vite.wasmRelease.ts: dist/wasm/<release>/<name>.br), if any. */
function prebuiltBrotli(base, path) {
  const releases = join(base, 'web', 'dist', 'wasm');
  if (!existsSync(releases)) return null;
  const name = path.split(/[\\/]/).pop();
  for (const release of readdirSync(releases)) {
    const candidate = join(releases, release, `${name}.br`);
    // Only when it is this file's: the release folder of an older build may still be in dist/.
    if (existsSync(candidate) && statSync(join(releases, release, name), { throwIfNoEntry: false })?.size === statSync(path).size) {
      return statSync(candidate).size;
    }
  }
  return null;
}

const brotliOf = (base, path) => prebuiltBrotli(base, path) ?? brotli(readFileSync(path));

/** Bytes of the first load as the server encodes them, or null when a required file is missing. */
export function measureFirstLoad(base = root, spec = FIRST_LOAD) {
  let total = 0;
  for (const file of spec.text) {
    const path = join(base, file);
    if (!existsSync(path)) return null;
    total += gzip(readFileSync(path));
  }
  for (const { dir, ext } of spec.textDirs) {
    const path = join(base, dir);
    if (!existsSync(path)) return null;
    for (const name of readdirSync(path).filter((entry) => entry.endsWith(ext))) total += gzip(readFileSync(join(path, name)));
  }
  for (const file of spec.binaries) {
    const path = join(base, file);
    if (!existsSync(path)) return null;
    total += brotliOf(base, path);
  }
  const candidates = spec.oneOf.map((file) => join(base, file)).filter((path) => existsSync(path));
  if (candidates.length === 0) return null;
  total += Math.max(...candidates.map((path) => brotliOf(base, path)));
  return total;
}

/** null when within budget (or no budget is set), else why not. */
export function budgetFailure(bytes, budget) {
  if (budget === undefined || budget === null) return null;
  if (bytes === null) return 'first-load files are missing (build first)';
  return bytes > budget ? `first load is ${bytes.toLocaleString('en-US')} B compressed, over the ${budget.toLocaleString('en-US')} B budget` : null;
}

/** Bytes of one artifact, or null when it is not there. */
export function measure(artifact, base = root) {
  if (artifact.path) {
    const file = join(base, artifact.path);
    return existsSync(file) ? statSync(file).size : null;
  }
  const dir = join(base, artifact.dir);
  if (!existsSync(dir)) {
    return null;
  }
  const names = readdirSync(dir).filter((name) => name.endsWith(artifact.ext));
  return names.length === 0 ? null : names.reduce((sum, name) => sum + statSync(join(dir, name)).size, 0);
}

/**
 * One row per artifact. status: ok | grew (over tolerance) | missing | untracked (no baseline yet).
 * @param {Record<string, number | null>} baseline name -> bytes
 * @param {Record<string, number | null>} current  name -> bytes, null when the artifact is missing
 */
export function compare(baseline, current, tolerance) {
  return Object.keys(current).map((name) => {
    const now = current[name];
    const was = baseline[name] ?? null;
    if (now === null) {
      return { name, was, now, deltaPct: null, status: 'missing' };
    }
    if (was === null || was === 0) {
      return { name, was, now, deltaPct: null, status: 'untracked' };
    }
    const deltaPct = ((now - was) / was) * 100;
    return { name, was, now, deltaPct, status: now > was * (1 + tolerance) ? 'grew' : 'ok' };
  });
}

export function failures(rows) {
  return rows.filter((row) => row.status === 'grew' || row.status === 'missing');
}

function formatBytes(value) {
  return value === null ? '-' : value.toLocaleString('en-US');
}

export function formatTable(rows, tolerance) {
  const lines = [`Bundle sizes (gate: +${(tolerance * 100).toFixed(0)}% over the baseline)`];
  for (const row of rows) {
    const delta = row.deltaPct === null ? '' : `${row.deltaPct >= 0 ? '+' : ''}${row.deltaPct.toFixed(2)}%`;
    lines.push(
      `  ${row.status.toUpperCase().padEnd(9)} ${row.name.padEnd(30)} ${formatBytes(row.now).padStart(12)} B` +
        `  (baseline ${formatBytes(row.was)} ${delta})`,
    );
  }
  return lines.join('\n');
}

function main() {
  const update = process.argv.includes('--update');
  const baselineFile = existsSync(BASELINE_PATH) ? JSON.parse(readFileSync(BASELINE_PATH, 'utf8')) : {};
  const tolerance = baselineFile.tolerance ?? 0.1;
  const current = Object.fromEntries(ARTIFACTS.map((artifact) => [artifact.name, measure(artifact)]));

  if (update) {
    const missing = Object.entries(current).filter(([, bytes]) => bytes === null).map(([name]) => name);
    if (missing.length > 0) {
      console.error(`Cannot record a baseline: missing ${missing.join(', ')} (build first).`);
      process.exit(1);
    }
    const emsdk = readFileSync(join(root, '.emsdk-version'), 'utf8').trim();
    const next = {
      tolerance,
      note:
        'Raw bytes of a Release web build. Refresh with `node scripts/check-bundle-size.mjs --update` after a ' +
        'build whose growth is intended, and say why in the commit.',
      emscripten: emsdk,
      recorded: new Date().toISOString().slice(0, 10),
      ...(baselineFile.budgets ? { budgets: baselineFile.budgets } : {}),
      files: current,
    };
    writeFileSync(BASELINE_PATH, `${JSON.stringify(next, null, 2)}\n`);
    console.log(`Wrote ${BASELINE_PATH}`);
    return;
  }

  const rows = compare(baselineFile.files ?? {}, current, tolerance);
  console.log(formatTable(rows, tolerance));
  const budget = baselineFile.budgets?.firstLoadCompressedBytes;
  const firstLoad = budget === undefined ? null : measureFirstLoad();
  const overBudget = budgetFailure(firstLoad, budget);
  if (budget !== undefined) {
    console.log(
      `First load (compressed): ${firstLoad === null ? '-' : firstLoad.toLocaleString('en-US')} B of a ${budget.toLocaleString('en-US')} B budget` +
        (overBudget ? '  OVER' : '  ok'),
    );
  }
  if (overBudget) {
    console.error(`\n${overBudget}. Budgets are in scripts/bundle-size-baseline.json (budgets), agreed in #190.`);
    process.exit(1);
  }
  const bad = failures(rows);
  if (bad.length > 0) {
    console.error(
      `\n${bad.length} artifact(s) over the gate or missing: ${bad.map((row) => row.name).join(', ')}.\n` +
        'If the growth is intended, run `node scripts/check-bundle-size.mjs --update` and commit the baseline.',
    );
    process.exit(1);
  }
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main();
}
