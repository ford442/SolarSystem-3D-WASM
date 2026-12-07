// Run with: node --test scripts/check-bundle-size.test.mjs  (npm run test:scripts in web/)
import assert from 'node:assert/strict';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { test } from 'node:test';
import { compare, failures, formatTable, measure } from './check-bundle-size.mjs';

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
