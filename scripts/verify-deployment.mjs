#!/usr/bin/env node
// Is this deployment complete and is it the build we think it is? (docs/RELEASE.md)
//
//   node scripts/verify-deployment.mjs <app url> [--expect-sha <sha> | --dist web/dist] [--json]
//   node scripts/verify-deployment.mjs https://example.com/solar-system-staging/ --dist web/dist
//
// Read-only: HEAD requests (GET with a one-byte Range where a server refuses HEAD), nothing is uploaded.
// Checks, in the order a person would ask:
//   1. <url>version.json is JSON with a 40-hex sha, equal to --expect-sha / the one in --dist/version.json;
//   2. the core resources the page cannot start without (models, Star_Spectrum_Low, flares_bright_Low and
//      the skybox: src/ResourceManifest.cpp, kept in step by a test) answer 200;
//   3. every non-optional entry of resource/asset-manifest.json answers 200.
// "Answers 200" means a 200 whose Content-Type is not text/html. A missing path often answers 302 to an
// off-site 404 page, or 200 with index.html from a SPA fallback; neither is a file, so neither passes.
import { existsSync, readFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');

/** Mirrors Application::LoadCoreResources (src/ResourceManifest.cpp). verify-deployment.test.mjs checks it. */
export const CORE_MODELS = [
  'resource/models/sphere.obj',
  'resource/models/phobos.obj',
  'resource/models/deimos.obj',
  'resource/models/saturn_ring.obj',
  'resource/models/uranus_ring.obj',
];
export const CORE_TEXTURES = [
  'resource/textures_low/Star_Spectrum_Low.dds',
  'resource/textures_low/flares_bright_Low.dds',
];
const SKYBOX_FACES = ['PositiveX', 'NegativeX', 'PositiveY', 'NegativeY', 'PositiveZ', 'NegativeZ'];
/** The page fetches the low-res face and retries the high-res one, so either path satisfies a face. */
export const SKYBOX = SKYBOX_FACES.map((face) => [
  `resource/textures_low/Main_SkyBox/${face}.dds`,
  `resource/textures/Main_SkyBox/${face}.dds`,
]);

/** @param {{status: number, contentType: string}} r */
export function judge(r) {
  if (r.status !== 200) {
    return { ok: false, why: `HTTP ${r.status}` };
  }
  if (/^\s*text\/html/i.test(r.contentType)) {
    return { ok: false, why: '200 but text/html (a fallback page, not the file)' };
  }
  return { ok: true, why: '' };
}

export function parseArgs(argv) {
  const out = { url: '', expectSha: null, dist: null, json: false, concurrency: 6, manifest: join(root, 'resource', 'asset-manifest.json') };
  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === '--expect-sha') out.expectSha = argv[++i];
    else if (arg === '--dist') out.dist = resolve(argv[++i]);
    else if (arg === '--manifest') out.manifest = resolve(argv[++i]);
    else if (arg === '--json') out.json = true;
    else if (arg === '--concurrency') out.concurrency = Number(argv[++i]);
    else if (!arg.startsWith('--') && out.url === '') out.url = arg;
    else throw new Error(`Unknown argument: ${arg}`);
  }
  if (out.url === '') throw new Error('usage: verify-deployment.mjs <app url> [--expect-sha <sha> | --dist web/dist] [--json]');
  if (!out.url.endsWith('/')) out.url += '/';
  if (out.expectSha !== null && !/^[0-9a-f]{40}$/.test(out.expectSha)) throw new Error('--expect-sha must be the full 40-hex commit');
  return out;
}

async function probe(url, retries = 2) {
  for (let attempt = 0; ; attempt += 1) {
    try {
      let res = await fetch(url, { method: 'HEAD', redirect: 'manual' });
      if (res.status === 405 || res.status === 501) {
        res = await fetch(url, { method: 'GET', redirect: 'manual', headers: { Range: 'bytes=0-0' } });
        await res.arrayBuffer();
        if (res.status === 206) return { status: 200, contentType: res.headers.get('content-type') ?? '' };
      }
      return { status: res.status, contentType: res.headers.get('content-type') ?? '', location: res.headers.get('location') ?? '' };
    } catch (error) {
      if (attempt >= retries) return { status: 0, contentType: '', error: String(error?.cause?.code ?? error?.message ?? error) };
      await new Promise((done) => setTimeout(done, 400 * (attempt + 1)));
    }
  }
}

async function mapLimit(items, limit, fn) {
  const results = new Array(items.length);
  let next = 0;
  await Promise.all(
    Array.from({ length: Math.min(limit, items.length) }, async () => {
      while (next < items.length) {
        const i = next++;
        results[i] = await fn(items[i]);
      }
    }),
  );
  return results;
}

async function check(base, relative) {
  const url = new URL(relative, base).toString();
  const r = await probe(url);
  const verdict = r.status === 0 ? { ok: false, why: `no response (${r.error})` } : judge(r);
  return { path: relative, url, ...verdict, status: r.status, contentType: r.contentType };
}

export async function verify(options, log = console.log) {
  const report = { url: options.url, version: null, core: [], manifest: [], failures: [] };

  // 1. version.json
  const version = await probe(new URL('version.json', options.url).toString());
  let remote = null;
  if (version.status === 200) {
    const res = await fetch(new URL('version.json', options.url));
    try {
      remote = await res.json();
    } catch {
      remote = null;
    }
  }
  let expected = options.expectSha;
  if (expected === null && options.dist !== null) {
    const file = join(options.dist, 'version.json');
    expected = existsSync(file) ? JSON.parse(readFileSync(file, 'utf8')).sha : null;
  }
  if (remote === null || !/^[0-9a-f]{40}$/.test(String(remote.sha ?? ''))) {
    report.failures.push(`version.json: not a JSON file with a 40-hex sha (HTTP ${version.status}, ${version.contentType || 'no type'})`);
  } else {
    report.version = remote;
    if (expected !== null && remote.sha !== expected) {
      report.failures.push(`version.json: deployed sha ${remote.sha} is not the expected ${expected}`);
    }
    if (remote.dirty === true) {
      report.failures.push('version.json: the deployed build was made from a tree with uncommitted changes (dirty: true)');
    }
  }

  // 2. core resources
  const coreChecks = await mapLimit([...CORE_MODELS, ...CORE_TEXTURES], options.concurrency, (p) => check(options.url, p));
  report.core.push(...coreChecks);
  for (const faces of SKYBOX) {
    const tried = await mapLimit(faces, 2, (p) => check(options.url, p));
    const ok = tried.find((entry) => entry.ok);
    report.core.push(ok ?? { ...tried[0], why: `neither ${faces.join(' nor ')} is served` });
  }

  // 3. every required manifest entry
  const manifest = JSON.parse(readFileSync(options.manifest, 'utf8'));
  const basePath = manifest.basePath ?? 'resource/';
  const required = manifest.files.filter((entry) => entry.optional !== true).map((entry) => `${basePath}${entry.path}`);
  report.manifest = await mapLimit(required, options.concurrency, (p) => check(options.url, p));

  for (const entry of [...report.core, ...report.manifest]) {
    if (!entry.ok) report.failures.push(`${entry.path}: ${entry.why}`);
  }
  summarize(report, log, options);
  return report;
}

function summarize(report, log, options) {
  if (options.json) {
    log(JSON.stringify(report, null, 2));
    return;
  }
  const bad = (list) => list.filter((entry) => !entry.ok);
  log(`Deployment: ${report.url}`);
  log(report.version ? `  version.json  sha ${report.version.sha}  built ${report.version.time}  base ${report.version.base}` : '  version.json  MISSING');
  log(`  core resources    ${report.core.length - bad(report.core).length}/${report.core.length} served`);
  log(`  manifest required ${report.manifest.length - bad(report.manifest).length}/${report.manifest.length} served`);
  const groups = new Map();
  for (const entry of bad(report.manifest)) {
    const dir = entry.path.split('/').slice(0, 2).join('/');
    groups.set(dir, (groups.get(dir) ?? 0) + 1);
  }
  for (const [dir, count] of groups) log(`    missing in ${dir}/: ${count}`);
  for (const failure of report.failures.slice(0, 40)) log(`  FAIL ${failure}`);
  if (report.failures.length > 40) log(`  ... and ${report.failures.length - 40} more (use --json for all)`);
  log(report.failures.length === 0 ? 'OK' : `FAILED: ${report.failures.length} problem(s)`);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    const report = await verify(parseArgs(process.argv.slice(2)));
    process.exit(report.failures.length === 0 ? 0 : 1);
  } catch (error) {
    console.error(error.message);
    process.exit(2);
  }
}
