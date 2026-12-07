// Run with: node --test scripts/verify-deployment.test.mjs  (npm run test:scripts in web/)
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { after, test } from 'node:test';
import { fileURLToPath } from 'node:url';
import { CORE_MODELS, CORE_TEXTURES, SKYBOX, judge, parseArgs, verify } from './verify-deployment.mjs';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const SHA = 'a'.repeat(40);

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
  res.writeHead(entry[0], { 'Content-Type': entry[1] }).end(req.method === 'HEAD' ? undefined : entry[2] ?? '');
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

function serveEverything() {
  served.clear();
  served.set('/staging/version.json', [200, 'application/json', JSON.stringify({ sha: SHA, time: 't', base: '/staging/', dirty: false })]);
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
