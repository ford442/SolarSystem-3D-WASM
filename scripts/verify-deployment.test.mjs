// Run with: node --test scripts/verify-deployment.test.mjs  (npm run test:scripts in web/)
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import {
  CORE_MODELS,
  CORE_TEXTURES,
  MISSING_PROBE,
  RELEASE_FILES,
  SKYBOX,
  judge,
  judgeDelivery,
  parseArgs,
  verify,
} from './verify-deployment.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const SHA = 'a'.repeat(40);
const RELEASE = '0123456789abcdef';

test('judge: only a 200 that is not HTML is a file', () => {
  assert.equal(judge({ status: 200, contentType: 'model/obj' }).ok, true);
  assert.equal(judge({ status: 200, contentType: 'application/octet-stream' }).ok, true);
  assert.equal(judge({ status: 200, contentType: '' }).ok, true);
  assert.match(judge({ status: 200, contentType: 'text/html; charset=utf-8' }).why, /text\/html/);
  assert.equal(judge({ status: 302, contentType: '' }).ok, false); // the live site answers a missing path with 302
  assert.equal(judge({ status: 404, contentType: 'text/plain' }).ok, false);
});

test('parseArgs: url, sha and the trailing slash', () => {
  const a = parseArgs(['https://x.test/solar-system-staging', '--expect-sha', SHA, '--json']);
  assert.equal(a.url, 'https://x.test/solar-system-staging/');
  assert.equal(a.expectSha, SHA);
  assert.equal(a.json, true);
  assert.throws(() => parseArgs([]), /usage/);
  assert.throws(() => parseArgs(['https://x.test/', '--expect-sha', 'abc']), /40-hex/);
  assert.throws(() => parseArgs(['https://x.test/', '--bogus']), /Unknown argument/);
});

test('the core list is the one the page loads (src/ResourceManifest.cpp)', () => {
  const source = readFileSync(join(root, 'src', 'ResourceManifest.cpp'), 'utf8');
  const cpp = new Set([...source.matchAll(/"(resource\/[^"]+\.(?:obj|dds))"/g)].map((m) => m[1]));
  const listed = new Set([...CORE_MODELS, ...CORE_TEXTURES, ...SKYBOX.flat()]);
  assert.deepEqual([...listed].sort(), [...cpp].sort());
});

// ---- a local server that fails the way the live one does --------------------------------------------

const served = new Map(); // path -> [status, content-type, headers]
const server = createServer((req, res) => {
  const entry = served.get(new URL(req.url, 'http://x').pathname);
  if (!entry) {
    res.writeHead(302, { Location: 'https://elsewhere.invalid/404' }).end(); // not a 404, as on the live site
    return;
  }
  res.writeHead(entry[0], { 'Content-Type': entry[1], ...(entry[3] ?? {}) }).end(req.method === 'HEAD' ? undefined : entry[2] ?? '');
});
await new Promise((done) => server.listen(0, '127.0.0.1', done));
const base = `http://127.0.0.1:${server.address().port}/staging/`;
after(() => server.close());

const dir = mkdtempSync(join(tmpdir(), 'verify-deploy-'));
after(() => rmSync(dir, { recursive: true, force: true }));
const manifest = join(dir, 'asset-manifest.json');
writeFileSync(
  manifest,
  JSON.stringify({
    basePath: 'resource/',
    files: [{ path: 'textures/Earth_Diffuse.dds' }, { path: 'textures/Moon_Diffuse.dds' }, { path: 'sounds/a.mp3', optional: true }],
  }),
);

const REVALIDATE = { 'Cache-Control': 'no-cache' };
const IMMUTABLE = { 'Cache-Control': 'public, max-age=31536000, immutable', 'Content-Encoding': 'br' };

function serveEverything() {
  served.clear();
  served.set('/staging/', [200, 'text/html', '<!doctype html>', REVALIDATE]);
  served.set('/staging/index.html', [200, 'text/html', '<!doctype html>', REVALIDATE]);
  served.set('/staging/version.json', [
    200,
    'application/json',
    JSON.stringify({ sha: SHA, time: 't', base: '/staging/', dirty: false, wasmRelease: RELEASE }),
    REVALIDATE,
  ]);
  for (const file of RELEASE_FILES) {
    const type = file.name.endsWith('.wasm') ? 'application/wasm' : file.name.endsWith('.js') ? 'text/javascript' : 'application/octet-stream';
    served.set(`/staging/wasm/${RELEASE}/${file.name}`, [200, type, '', IMMUTABLE]);
  }
  served.set(`/staging/${MISSING_PROBE}`, [404, 'text/html']);
  for (const path of [...CORE_MODELS, ...CORE_TEXTURES]) served.set(`/staging/${path}`, [200, 'application/octet-stream']);
  for (const [low] of SKYBOX) served.set(`/staging/${low}`, [200, 'application/octet-stream']);
  served.set('/staging/resource/textures/Earth_Diffuse.dds', [200, 'application/octet-stream']);
  served.set('/staging/resource/textures/Moon_Diffuse.dds', [200, 'application/octet-stream']);
}

const run = (extra = {}) => verify({ url: base, expectSha: SHA, dist: null, json: false, concurrency: 4, manifest, ...extra }, () => {});

test('a complete deployment of the expected commit passes', async () => {
  serveEverything();
  const report = await run();
  assert.deepEqual(report.failures, []);
  assert.equal(report.core.length, CORE_MODELS.length + CORE_TEXTURES.length + 6);
  assert.equal(report.manifest.length, 2); // the optional sound is not required
});

test('a skybox face may be served from the high-res path instead', async () => {
  serveEverything();
  served.delete(`/staging/${SKYBOX[0][0]}`);
  served.set(`/staging/${SKYBOX[0][1]}`, [200, 'application/octet-stream']);
  assert.deepEqual((await run()).failures, []);
  served.delete(`/staging/${SKYBOX[0][1]}`);
  assert.match((await run()).failures.join('\n'), /neither .*PositiveX.* nor .*PositiveX.* is served/);
});

test('a missing model, a missing texture and an HTML fallback are each reported', async () => {
  serveEverything();
  served.delete('/staging/resource/models/phobos.obj'); // answered with the 302
  served.delete('/staging/resource/textures/Moon_Diffuse.dds');
  served.set('/staging/resource/textures/Earth_Diffuse.dds', [200, 'text/html', '<!doctype html>']);
  const failures = (await run()).failures.join('\n');
  assert.match(failures, /models\/phobos\.obj: HTTP 302/);
  assert.match(failures, /textures\/Moon_Diffuse\.dds: HTTP 302/);
  assert.match(failures, /textures\/Earth_Diffuse\.dds: 200 but text\/html/);
});

test('the deployed sha must be the expected one, and not from a dirty tree', async () => {
  serveEverything();
  assert.match((await run({ expectSha: 'b'.repeat(40) })).failures.join('\n'), /is not the expected b{40}/);
  served.set('/staging/version.json', [200, 'application/json', JSON.stringify({ sha: SHA, dirty: true })]);
  assert.match((await run()).failures.join('\n'), /dirty: true/);
});

test('--dist reads the expected sha from the build that was uploaded', async () => {
  serveEverything();
  writeFileSync(join(dir, 'version.json'), JSON.stringify({ sha: 'c'.repeat(40) }));
  assert.match((await run({ expectSha: null, dist: dir })).failures.join('\n'), /not the expected c{40}/);
});

test('no version.json at all is a failure', async () => {
  serveEverything();
  served.delete('/staging/version.json');
  assert.match((await run()).failures[0], /version\.json: not a JSON file with a 40-hex sha \(HTTP 302/);
});

test('judgeDelivery: the rules for versioned, revalidated and data URLs', () => {
  const immutable = { cacheControl: 'public, max-age=31536000, immutable', contentEncoding: 'br' };
  assert.deepEqual(judgeDelivery(immutable, { immutable: true, compressed: true, data: true }), []);
  assert.match(judgeDelivery({ cacheControl: 'max-age=172800' }, { immutable: true }).join(), /not cached as immutable/);
  assert.match(judgeDelivery({ cacheControl: 'max-age=600' }, { revalidate: true }).join(), /must revalidate/);
  assert.deepEqual(judgeDelivery({ cacheControl: 'max-age=0, must-revalidate' }, { revalidate: true }), []);
  assert.match(judgeDelivery({ contentEncoding: '' }, { compressed: true }).join(), /not compressed/);
  assert.match(judgeDelivery({ coep: 'require-corp' }, { data: true }).join(), /Embedder/);
});

test('delivery: the live host’s old headers, a missing release folder and a 302 for missing files all fail', async () => {
  serveEverything();
  assert.deepEqual((await run()).failures, []);

  served.set('/staging/', [200, 'text/html', '', { 'Cache-Control': 'max-age=600' }]);
  served.set(`/staging/wasm/${RELEASE}/SolarSystem.data`, [200, 'application/octet-stream', '', { 'Cache-Control': 'max-age=172800' }]);
  served.set(`/staging/${CORE_TEXTURES[0]}`, [200, 'application/octet-stream', '', { 'Cross-Origin-Embedder-Policy': 'require-corp' }]);
  served.delete(`/staging/${MISSING_PROBE}`); // the default answer is the live site's 302
  const failures = (await run()).failures.join('\n');
  assert.match(failures, /\(index\.html\): must revalidate/);
  assert.match(failures, /SolarSystem\.data: versioned URL is not cached as immutable/);
  assert.match(failures, /SolarSystem\.data: not compressed/);
  assert.match(failures, /Star_Spectrum_Low\.dds: data carries Cross-Origin/);
  assert.match(failures, /404-probe\.dds: a missing file answers HTTP 302 -> https:\/\/elsewhere\.invalid\/404, not 404/);

  serveEverything();
  served.set('/staging/version.json', [200, 'application/json', JSON.stringify({ sha: SHA, dirty: false }), REVALIDATE]);
  assert.match((await run()).failures.join('\n'), /no wasmRelease/);
});

test('page: another file behind the app URL, a wrong charset, or another build all fail', async () => {
  serveEverything();
  writeFileSync(join(dir, 'index.html'), '<!doctype html>');
  writeFileSync(join(dir, 'version.json'), JSON.stringify({ sha: SHA }));
  assert.deepEqual((await run({ dist: dir })).failures, []);

  // The live host on 2026-12-09: a UTF-16 default document beside an updated index.html.
  served.set('/staging/', [200, 'text/html; charset=utf-16', 'the old page', REVALIDATE]);
  const failures = (await run({ dist: dir })).failures.join('\n');
  assert.match(failures, /\(page\): the app URL does not serve index\.html/);
  assert.match(failures, /\(page\): the page is not .*index\.html/);
  assert.match(failures, /\(page\): the page is declared as utf-16/);

  serveEverything();
  writeFileSync(join(dir, 'index.html'), '<!doctype html>a newer build');
  assert.match((await run({ dist: dir })).failures.join('\n'), /\(page\): the page is not/);
  assert.match((await run({ dist: join(dir, 'nowhere') })).failures.join('\n'), /index\.html does not exist/);
});
