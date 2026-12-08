// Run with: node --test scripts/check-texture-limits.test.mjs  (npm run test:scripts in web/)
import assert from 'node:assert/strict';
import { createServer } from 'node:http';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { after, test } from 'node:test';
import { check, judgeTexture, levelsNeeded, parseArgs, parseTextureHeader } from './check-texture-limits.mjs';

/** A DDS header (+ a few body bytes) as texconv writes it: DXT5, with DDSD_MIPMAPCOUNT when mips > 1. */
function dds(width, height, mips, { cube = false } = {}) {
  const bytes = new Uint8Array(148 + 16);
  const view = new DataView(bytes.buffer);
  view.setUint32(0, 0x20534444, true);
  view.setUint32(4, 124, true);
  view.setUint32(8, 0x1007 | (mips > 1 ? 0x20000 : 0), true);
  view.setUint32(12, height, true);
  view.setUint32(16, width, true);
  view.setUint32(28, mips > 1 ? mips : 0, true);
  view.setUint32(76, 32, true);
  view.setUint32(80, 0x4, true);
  bytes.set([0x44, 0x58, 0x54, 0x35], 84); // 'DXT5'
  if (cube) view.setUint32(112, 0x200 | 0xfc00, true);
  return bytes;
}

function ktx2(width, height, levels) {
  const bytes = new Uint8Array(80);
  bytes.set([0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a]);
  const view = new DataView(bytes.buffer);
  view.setUint32(12, 145, true); // VK_FORMAT_BC7_SRGB_BLOCK
  view.setUint32(20, width, true);
  view.setUint32(24, height, true);
  view.setUint32(36, 1, true);
  view.setUint32(40, levels, true);
  return bytes;
}

const limits = { cap: 8192, midCap: 4096 };

test('parseTextureHeader reads DDS and KTX2 headers', () => {
  assert.deepEqual(parseTextureHeader(dds(16384, 8192, 1)), { format: 'dds', width: 16384, height: 8192, levels: 1, encoding: 'DXT5', cube: false });
  assert.equal(parseTextureHeader(dds(8192, 4096, 14)).levels, 14);
  assert.equal(parseTextureHeader(dds(512, 512, 1, { cube: true })).cube, true);
  assert.deepEqual(parseTextureHeader(ktx2(4096, 2048, 13)), { format: 'ktx2', width: 4096, height: 2048, levels: 13, encoding: 'vk145', cube: false });
  assert.equal(parseTextureHeader(new TextEncoder().encode('<!doctype html><html>')), null);
});

test('levelsNeeded: a chain down to 4 px', () => {
  assert.equal(levelsNeeded(8192, 4096), 12);
  assert.equal(levelsNeeded(4, 4), 1);
  assert.equal(levelsNeeded(5, 3), 2);
});

test('judgeTexture: cap, the textures_mid cap, mips and stand-ins', () => {
  assert.deepEqual(judgeTexture('resource/textures/Earth.dds', parseTextureHeader(dds(8192, 4096, 14)), limits).problems, []);
  const big = judgeTexture('resource/textures/Earth.dds', parseTextureHeader(dds(16384, 8192, 1)), limits).problems.join('; ');
  assert.match(big, /over the 8192 px cap/);
  assert.match(big, /1 mip level\(s\), needs 13/);
  assert.match(judgeTexture('resource/textures_mid/Earth_Mid.dds', parseTextureHeader(dds(8192, 4096, 14)), limits).problems.join(), /over the 4096 px cap/);
  assert.deepEqual(judgeTexture('resource/textures_low/A_Low.dds', parseTextureHeader(dds(4, 4, 1)), limits), { problems: [], placeholder: true });
  assert.match(judgeTexture('x.dds', null, limits).problems.join(), /not a DDS or KTX2/);
});

test('parseArgs: exactly one source', () => {
  assert.throws(() => parseArgs([]), /usage/);
  assert.throws(() => parseArgs(['--dir', 'a', '--url', 'https://x/']), /usage/);
  assert.equal(parseArgs(['--url', 'https://x/app']).url, 'https://x/app/');
  assert.throws(() => parseArgs(['--dir', 'a', '--cap', '0']), /positive/);
  assert.equal(parseArgs(['--dir', 'a']).concurrency, 6);
  for (const bad of ['0', '0.5', 'x']) {
    assert.throws(() => parseArgs(['--url', 'https://x/', '--concurrency', bad]), /positive integer/);
  }
  assert.throws(() => parseArgs(['--url', 'https://x/', '--concurrency']), /needs a value/);
  assert.throws(() => parseArgs(['--dir', '--json']), /needs a value/);
});

const dir = mkdtempSync(join(tmpdir(), 'texture-limits-'));
after(() => rmSync(dir, { recursive: true, force: true }));

test('--dir: a tree with an oversize map fails, a good tree passes, stand-ins only with --no-placeholders', async () => {
  mkdirSync(join(dir, 'textures'), { recursive: true });
  mkdirSync(join(dir, 'textures_low'), { recursive: true });
  writeFileSync(join(dir, 'textures', 'Good.dds'), dds(8192, 4096, 14));
  writeFileSync(join(dir, 'textures_low', 'Stand_Low.dds'), dds(4, 4, 1));
  let report = await check({ ...parseArgs(['--dir', dir]) });
  assert.deepEqual(report.failures, []);
  report = await check({ ...parseArgs(['--dir', dir, '--no-placeholders']) });
  assert.deepEqual(report.failures.map((row) => row.path), ['textures_low/Stand_Low.dds']);

  writeFileSync(join(dir, 'textures', 'Huge.dds'), dds(16384, 8192, 1));
  report = await check({ ...parseArgs(['--dir', dir]) });
  assert.deepEqual(report.failures.map((row) => row.path), ['textures/Huge.dds']);
});

test('--dir at a tier folder keeps the tier cap: textures_mid is 4096 either way', async () => {
  const mid = join(dir, 'tiers', 'textures_mid');
  mkdirSync(mid, { recursive: true });
  writeFileSync(join(mid, 'Wide.dds'), dds(8192, 4096, 14));
  writeFileSync(join(mid, 'Fits.dds'), dds(4096, 2048, 13));
  for (const root of [join(dir, 'tiers'), mid]) {
    const report = await check(parseArgs(['--dir', root]));
    assert.deepEqual(
      report.failures.map((row) => row.problems),
      [['8192x4096 is over the 4096 px cap']],
      root,
    );
  }
});

test('--url: reads only the header of each manifest texture and skips what is not served', async () => {
  const files = new Map([
    ['/app/resource/textures/Earth.dds', dds(16384, 8192, 1)],
    ['/app/resource/textures/Moon.dds', dds(4096, 2048, 13)],
  ]);
  const ranges = [];
  const server = createServer((req, res) => {
    const body = files.get(req.url);
    if (!body) {
      res.writeHead(302, { Location: 'https://elsewhere.invalid/' }).end();
      return;
    }
    ranges.push(req.headers.range);
    res.writeHead(206, { 'Content-Type': 'application/octet-stream' }).end(body.subarray(0, 148));
  });
  await new Promise((done) => server.listen(0, '127.0.0.1', done));
  after(() => server.close());
  const manifest = join(dir, 'asset-manifest.json');
  writeFileSync(manifest, JSON.stringify({ basePath: 'resource/', files: [{ path: 'textures/Earth.dds' }, { path: 'textures/Moon.dds' }, { path: 'textures/Gone.dds' }, { path: 'sounds/a.mp3' }] }));
  const url = `http://127.0.0.1:${server.address().port}/app/`;
  const report = await check(parseArgs(['--url', url, '--manifest', manifest]));
  assert.deepEqual(report.failures.map((row) => row.path), ['resource/textures/Earth.dds']);
  assert.equal(report.rows.find((row) => row.path.endsWith('Gone.dds')).served, false);
  assert.deepEqual(ranges, ['bytes=0-147', 'bytes=0-147']);
});
