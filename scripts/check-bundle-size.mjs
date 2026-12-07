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
import { existsSync, readFileSync, readdirSync, statSync, writeFileSync } from 'node:fs';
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
      files: current,
    };
    writeFileSync(BASELINE_PATH, `${JSON.stringify(next, null, 2)}\n`);
    console.log(`Wrote ${BASELINE_PATH}`);
    return;
  }

  const rows = compare(baselineFile.files ?? {}, current, tolerance);
  console.log(formatTable(rows, tolerance));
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
