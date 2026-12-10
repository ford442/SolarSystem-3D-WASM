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
//   3. every non-optional entry of resource/asset-manifest.json answers 200;
//   4. delivery (release step 4, #190): index.html and version.json revalidate (no-cache); the binaries live in
//      wasm/<version.json wasmRelease>/, are `immutable` and compressed; data carries no COEP/COOP; and a missing
//      path answers a real 404 (web/public/.htaccess);
//   5. the page: <url> and <url>index.html are the same bytes (equal to --dist/index.html when given), and no
//      charset other than UTF-8 is declared. version.json can name a new build while visitors get an old page.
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

/** This build's binaries under wasm/<wasmRelease>/ (web/vite.wasmRelease.ts); the threaded pair is optional (--no-threads). */
export const RELEASE_FILES = [
  { name: 'SolarSystem.wasm', type: /^application\/wasm/i, data: true },
  { name: 'SolarSystem.data', type: null, data: true },
  { name: 'SolarSystem-mt.wasm', type: /^application\/wasm/i, data: true, optional: true },
  { name: 'SolarSystem-mt.js', type: /javascript/i, data: false, optional: true },
];
/** Never deployed: it must answer 404, not a redirect or a fallback page. */
export const MISSING_PROBE = 'resource/__verify-deployment-404-probe.dds';

const maxAge = (cacheControl) => Number(/max-age=(\d+)/i.exec(cacheControl)?.[1] ?? NaN);

/**
 * Problems with how a response is delivered, for the rules a kind of URL must follow.
 * @param {{cacheControl?: string, contentEncoding?: string, coep?: string, coop?: string}} r
 * @param {{immutable?: boolean, revalidate?: boolean, compressed?: boolean, data?: boolean}} rules
 */
export function judgeDelivery(r, rules) {
  const problems = [];
  const cc = (r.cacheControl ?? '').toLowerCase();
  if (rules.immutable && !(cc.includes('immutable') && maxAge(cc) >= 86400)) {
    problems.push(`versioned URL is not cached as immutable (Cache-Control: ${cc || 'none'})`);
  }
  if (rules.revalidate && !(/no-cache|no-store/.test(cc) || maxAge(cc) === 0)) {
    problems.push(`must revalidate on every load (Cache-Control: ${cc || 'none'})`);
  }
  if (rules.compressed && !/^(br|gzip)$/i.test((r.contentEncoding ?? '').trim())) {
    problems.push(`not compressed (Content-Encoding: ${r.contentEncoding || 'none'})`);
  }
  if (rules.data && (r.coep || r.coop)) {
    problems.push('data carries Cross-Origin-Embedder/Opener-Policy (docs/CROSS_ORIGIN_HEADERS.md: page only)');
  }
  return problems;
}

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

function described(res, status = res.status) {
  return {
    status,
    contentType: res.headers.get('content-type') ?? '',
    location: res.headers.get('location') ?? '',
    cacheControl: res.headers.get('cache-control') ?? '',
    contentEncoding: res.headers.get('content-encoding') ?? '',
    coep: res.headers.get('cross-origin-embedder-policy') ?? '',
    coop: res.headers.get('cross-origin-opener-policy') ?? '',
  };
}

async function probe(url, retries = 2, headers = {}) {
  for (let attempt = 0; ; attempt += 1) {
    try {
      let res = await fetch(url, { method: 'HEAD', redirect: 'manual', headers });
      if (res.status === 405 || res.status === 501) {
        res = await fetch(url, { method: 'GET', redirect: 'manual', headers: { ...headers, Range: 'bytes=0-0' } });
        await res.arrayBuffer();
        if (res.status === 206) return described(res, 200);
      }
      return described(res);
    } catch (error) {
      if (attempt >= retries) return { status: 0, contentType: '', error: String(error?.cause?.code ?? error?.message ?? error) };
      await new Promise((done) => setTimeout(done, 400 * (attempt + 1)));
    }
  }
}

async function fetchBytes(url) {
  try {
    const res = await fetch(url, { redirect: 'manual', cache: 'no-store' });
    return { status: res.status, contentType: res.headers.get('content-type') ?? '', body: Buffer.from(await res.arrayBuffer()) };
  } catch (error) {
    return { status: 0, contentType: '', body: Buffer.alloc(0), error: String(error?.cause?.code ?? error?.message ?? error) };
  }
}

/** Is what a visitor gets at <url> the index.html that was deployed? */
export async function checkPage(base, dist = null) {
  const page = await fetchBytes(base);
  const file = await fetchBytes(new URL('index.html', base).toString());
  const problems = [];
  if (page.status !== 200 || file.status !== 200) {
    problems.push(`HTTP ${page.status} for the app URL, ${file.status} for index.html`);
  } else {
    if (!page.body.equals(file.body)) {
      problems.push(`the app URL does not serve index.html (${page.body.length} B against ${file.body.length} B): check DirectoryIndex`);
    }
    const built = dist === null ? null : join(dist, 'index.html');
    if (built !== null && !existsSync(built)) {
      problems.push(`${built} does not exist, so the page cannot be compared with the build`);
    } else if (built !== null && !page.body.equals(readFileSync(built))) {
      problems.push(`the page is not ${built}`);
    }
  }
  const charset = /charset\s*=\s*"?([^";\s]+)/i.exec(page.contentType)?.[1];
  if (charset !== undefined && charset.toLowerCase() !== 'utf-8') {
    problems.push(`the page is declared as ${charset}, not UTF-8`);
  }
  return { path: '(page)', status: page.status, problems };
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
  const report = { url: options.url, version: null, core: [], manifest: [], delivery: [], failures: [] };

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

  // 4. delivery
  report.delivery = await checkDelivery(options.url, report.version);
  report.delivery.push(await checkPage(options.url, options.dist));
  for (const entry of report.delivery) {
    for (const problem of entry.problems) report.failures.push(`${entry.path}: ${problem}`);
  }
  summarize(report, log, options);
  return report;
}

async function checkDelivery(base, version) {
  const out = [];
  const add = (path, r, rules, extra = []) => out.push({ path, status: r.status, ...r, problems: [...extra, ...judgeDelivery(r, rules)] });
  const accept = { 'Accept-Encoding': 'br, gzip' };

  for (const path of ['', 'version.json']) {
    const r = await probe(new URL(path, base).toString());
    add(path || '(index.html)', r, { revalidate: true }, r.status === 200 ? [] : [`HTTP ${r.status}`]);
  }

  const release = version?.wasmRelease;
  if (typeof release !== 'string' || !/^[0-9a-f]{8,64}$/.test(release)) {
    out.push({ path: 'version.json', problems: ['no wasmRelease: the binaries are not at versioned URLs (built before #190)'] });
  } else {
    for (const file of RELEASE_FILES) {
      const path = `wasm/${release}/${file.name}`;
      const r = await probe(new URL(path, base).toString(), 2, accept);
      if (file.optional && r.status === 404) continue;
      const verdict = judge(r);
      const extra = verdict.ok ? [] : [verdict.why];
      if (verdict.ok && file.type && !file.type.test(r.contentType)) extra.push(`Content-Type ${r.contentType || 'none'}`);
      add(path, r, { immutable: true, compressed: true, data: file.data }, extra);
    }
  }

  const missing = await probe(new URL(MISSING_PROBE, base).toString());
  out.push({
    path: MISSING_PROBE,
    status: missing.status,
    problems: missing.status === 404 ? [] : [`a missing file answers HTTP ${missing.status}${missing.location ? ` -> ${missing.location}` : ''}, not 404`],
  });

  const texture = CORE_TEXTURES[0];
  const t = await probe(new URL(texture, base).toString());
  if (t.status === 200) add(texture, t, { data: true });
  return out;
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
  const deliveryBad = report.delivery.filter((entry) => entry.problems.length > 0).length;
  log(`  delivery          ${report.delivery.length - deliveryBad}/${report.delivery.length} as required (cache, compression, COEP, 404, page)`);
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
    process.exitCode = report.failures.length === 0 ? 0 : 1; // not exit(): that cuts off piped --json output
  } catch (error) {
    console.error(error.message);
    process.exit(2);
  }
}
