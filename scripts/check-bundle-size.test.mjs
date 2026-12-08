// Run with: node --test scripts/check-bundle-size.test.mjs  (npm run test:scripts in web/)
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join } from 'node:path';
import { brotliCompressSync, gzipSync, constants as zlib } from 'node:zlib';
import { test } from 'node:test';
import { budgetFailure, compare, failures, formatTable, measure, measureFirstLoad } from './check-bundle-size.mjs';

test('growth up to the tolerance passes, past it fails', () => {
  const rows = compare({ a: 1000, b: 1000, c: 1000 }, { a: 1100, b: 1101, c: 900 }, 0.1);
  assert.deepEqual(
    rows.map((row) => [row.name, row.status]),
    [
      ['a', 'ok'], // exactly +10 %
      ['b', 'grew'], // +10.1 %
      ['c', 'ok'], // shrinking is never a failure
    ],
  );
  assert.deepEqual(
    failures(rows).map((row) => row.name),
    ['b'],
  );
});

test('a missing artifact fails even though "smaller" would otherwise pass', () => {
  const rows = compare({ wasm: 3_000_000 }, { wasm: null }, 0.1);
  assert.equal(rows[0].status, 'missing');
  assert.equal(failures(rows).length, 1);
});

test('an artifact with no baseline is reported but not gated', () => {
  const rows = compare({}, { fresh: 5 }, 0.1);
  assert.equal(rows[0].status, 'untracked');
  assert.equal(failures(rows).length, 0);
  assert.equal(compare({ fresh: null }, { fresh: 5 }, 0.1)[0].status, 'untracked');
});

test('measure reads a file, sums a directory by extension, and returns null for nothing', () => {
  const base = mkdtempSync(join(tmpdir(), 'bundle-size-'));
  try {
    mkdirSync(join(base, 'dist', 'assets'), { recursive: true });
    writeFileSync(join(base, 'file.bin'), Buffer.alloc(7));
    writeFileSync(join(base, 'dist', 'assets', 'a.js'), Buffer.alloc(10));
    writeFileSync(join(base, 'dist', 'assets', 'b.js'), Buffer.alloc(5));
    writeFileSync(join(base, 'dist', 'assets', 'c.css'), Buffer.alloc(3));
    assert.equal(measure({ path: 'file.bin' }, base), 7);
    assert.equal(measure({ dir: 'dist/assets', ext: '.js' }, base), 15);
    assert.equal(measure({ dir: 'dist/assets', ext: '.css' }, base), 3);
    assert.equal(measure({ path: 'nope.bin' }, base), null);
    assert.equal(measure({ dir: 'dist/assets', ext: '.map' }, base), null);
    assert.equal(measure({ dir: 'no/such/dir', ext: '.js' }, base), null);
  } finally {
    rmSync(base, { recursive: true, force: true });
  }
});

test('the table names every artifact and its status', () => {
  const table = formatTable(compare({ a: 100 }, { a: 150, b: 1 }, 0.1), 0.1);
  assert.match(table, /GREW\s+a\s+150 B\s+\(baseline 100 \+50\.00%\)/);
  assert.match(table, /UNTRACKED\s+b/);
  assert.match(table, /gate: \+10%/);
});

test('the first-load budget: what a cold visit downloads, encoded as the server sends it, gated when a budget is set', () => {
  const dir = mkdtempSync(join(tmpdir(), 'first-load-'));
  try {
    const put = (path, bytes) => {
      mkdirSync(dirname(join(dir, path)), { recursive: true });
      writeFileSync(join(dir, path), bytes);
    };
    const html = '<!doctype html>'.repeat(100);
    const js = 'console.log(1);'.repeat(100);
    const big = new Uint8Array(4000).map((_, i) => (i * 7919) % 251);
    put('web/dist/index.html', html);
    put('web/dist/assets/a.js', js);
    put('web/dist/assets/a.css', 'not counted: only .js is listed');
    put('web/public/small.wasm', new Uint8Array(10));
    put('web/public/big.wasm', big);
    put('web/public/data.bin', new Uint8Array(300));
    // The build's precompressed sibling is what the server sends, so it is what counts...
    put('web/dist/wasm/0123456789abcdef/big.wasm', big);
    put('web/dist/wasm/0123456789abcdef/big.wasm.br', new Uint8Array(3210));
    // ...but only when it is this file's: an older release folder's .br of another size is ignored.
    put('web/dist/wasm/fedcba9876543210/data.bin', new Uint8Array(299));
    put('web/dist/wasm/fedcba9876543210/data.bin.br', new Uint8Array(5000));
    const spec = {
      text: ['web/dist/index.html'],
      textDirs: [{ dir: 'web/dist/assets', ext: '.js' }],
      binaries: ['web/public/data.bin'],
      oneOf: ['web/public/small.wasm', 'web/public/big.wasm'],
    };
    const gzip = (text) => gzipSync(Buffer.from(text), { level: 6 }).length;
    const brotli = (bytes) =>
      brotliCompressSync(bytes, {
        params: { [zlib.BROTLI_PARAM_QUALITY]: 11, [zlib.BROTLI_PARAM_SIZE_HINT]: bytes.length },
      }).length;
    const expected = gzip(html) + gzip(js) + brotli(new Uint8Array(300)) + Math.max(3210, brotli(new Uint8Array(10)));
    const bytes = measureFirstLoad(dir, spec);
    assert.equal(bytes, expected);
    assert.equal(measureFirstLoad(dir, { ...spec, text: ['missing.html'] }), null);

    assert.equal(budgetFailure(bytes, undefined), null);
    assert.equal(budgetFailure(bytes, bytes), null);
    assert.match(budgetFailure(bytes, bytes - 1), /over the .* B budget/);
    assert.match(budgetFailure(null, 10), /missing/);
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
