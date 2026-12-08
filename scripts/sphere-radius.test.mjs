// The renderer sizes everything from SceneScale::kMeshRadius (realistic scale, the atmosphere and aurora shells,
// the Sun's art radius). A sphere.obj of another radius draws every body at the wrong size against those
// numbers: the committed stand-in was radius 1 while the code assumed 2.
import assert from 'node:assert/strict';
import { readFileSync } from 'node:fs';
import test from 'node:test';

const root = new URL('../', import.meta.url);
const read = (path) => readFileSync(new URL(path, root), 'utf8');

function codeRadius() {
    const match = /constexpr float kMeshRadius = ([0-9.]+)f;/.exec(read('src/Solar_System/SceneScale.h'));
    assert.ok(match, 'kMeshRadius not found in SceneScale.h');
    return Number(match[1]);
}

test('resource/models/sphere.obj has radius SceneScale::kMeshRadius', () => {
    let max = 0;
    let min = Infinity;
    for (const line of read('resource/models/sphere.obj').split('\n')) {
        if (!line.startsWith('v ')) continue;
        const [x, y, z] = line.slice(2).trim().split(/\s+/).map(Number);
        const r = Math.hypot(x, y, z);
        max = Math.max(max, r);
        min = Math.min(min, r);
    }
    const expected = codeRadius();
    assert.ok(Math.abs(max - expected) < 1e-3, `largest vertex radius ${max}, code expects ${expected}`);
    assert.ok(Math.abs(min - expected) < 1e-3, `smallest vertex radius ${min}, code expects ${expected}`);
});

test('scripts/generate_sphere.py defaults to the same radius', () => {
    const match = /^MESH_RADIUS = ([0-9.]+)/m.exec(read('scripts/generate_sphere.py'));
    assert.ok(match, 'MESH_RADIUS not found in generate_sphere.py');
    assert.equal(Number(match[1]), codeRadius());
});
