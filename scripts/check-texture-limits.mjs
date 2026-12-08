#!/usr/bin/env node
// Are the published textures within the size cap and mip-mapped? (release step 4, #190; docs/RELEASE.md)
//
//   node scripts/check-texture-limits.mjs --dir resource/textures_web            # a tree about to be uploaded
//   node scripts/check-texture-limits.mjs --url https://host/solar-system/       # what a deployment serves
//   node scripts/check-texture-limits.mjs --url <app url> --manifest resource/asset-manifest.json --json
//
// Reads only headers: the first 148 bytes of a .dds, 80 of a .ktx2 (a Range request for a URL). A texture fails when
//   - its larger side is over --cap (default 8192: web GPUs commonly stop there, and the web build never uploads
//     more, src/assets/TextureDecode.h kWebTextureSizeCap), or over --mid-cap (default 4096) under textures_mid/,
//     the tier phones load (kMobileTextureSizeCap; a phone starts a larger map at the first mip level that fits);
//   - it has no mip chain down to 4 px (the GPU would sample a 16k map with no minification, and the cap above can
//     only be honoured by dropping top levels of a chain).
// A 4x4 stand-in (scripts/make_placeholder_dds.py) is reported as a placeholder: it fails only with --no-placeholders.
// With --url, the list of paths comes from the manifest's texture entries (optional ones too: a published file must
// still be valid); a path that is not served is listed, not judged (verify-deployment.mjs owns presence).
import { existsSync, readFileSync, readdirSync, statSync, openSync, readSync, closeSync } from 'node:fs';
import { dirname, join, relative, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const root = join(dirname(fileURLToPath(import.meta.url)), '..');
const HEADER_BYTES = 148;
const KTX2_ID = [0xab, 0x4b, 0x54, 0x58, 0x20, 0x32, 0x30, 0xbb, 0x0d, 0x0a, 0x1a, 0x0a];

/** Width, height, mip levels and kind from the first bytes of a .dds or .ktx2, or null when it is neither. */
export function parseTextureHeader(bytes) {
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  if (bytes.length >= 128 && view.getUint32(0, true) === 0x20534444 /* 'DDS ' */) {
    const height = view.getUint32(12, true);
    const width = view.getUint32(16, true);
    const flags = view.getUint32(8, true);
    const mipCount = view.getUint32(28, true);
    const fourCC = String.fromCharCode(...bytes.subarray(84, 88)).replace(/\0/g, '');
    const caps2 = view.getUint32(112, true);
    return {
      format: 'dds',
      width,
      height,
      // DDSD_MIPMAPCOUNT unset (or 0) means one level.
      levels: flags & 0x20000 && mipCount > 0 ? mipCount : 1,
      encoding: fourCC || 'uncompressed',
      cube: (caps2 & 0x200) !== 0,
    };
  }
  if (bytes.length >= 48 && KTX2_ID.every((value, i) => bytes[i] === value)) {
    return {
      format: 'ktx2',
      width: view.getUint32(20, true),
      height: Math.max(view.getUint32(24, true), 1),
      levels: Math.max(view.getUint32(40, true), 1),
      encoding: `vk${view.getUint32(12, true)}`,
      cube: view.getUint32(36, true) === 6,
    };
  }
  return null;
}

/** Levels of a chain that ends at 4 px or less on the larger side (BC blocks are 4x4; texconv goes to 1x1). */
export function levelsNeeded(width, height) {
  let size = Math.max(width, height, 1);
  let levels = 1;
  while (size > 4) {
    size = Math.floor(size / 2);
    levels += 1;
  }
  return levels;
}

/** Problems with one texture; `placeholder` is set for a 4x4 stand-in. */
export function judgeTexture(path, info, { cap, midCap }) {
  if (info === null) return { problems: ['not a DDS or KTX2 file'], placeholder: false };
  const longest = Math.max(info.width, info.height);
  if (longest <= 4) return { problems: [], placeholder: true };
  const problems = [];
  const limit = /(^|\/)textures_mid\//.test(path) ? Math.min(cap, midCap) : cap;
  if (longest > limit) problems.push(`${info.width}x${info.height} is over the ${limit} px cap`);
  const needed = levelsNeeded(info.width, info.height);
  if (info.levels < needed) problems.push(`${info.levels} mip level(s), needs ${needed} (down to 4 px)`);
  return { problems, placeholder: false };
}

export function parseArgs(argv) {
  const out = { dir: null, url: null, manifest: join(root, 'resource', 'asset-manifest.json'), cap: 8192, midCap: 4096, json: false, placeholders: true, concurrency: 6 };
  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    const value = () => {
      const operand = argv[++i];
      if (operand === undefined || operand.startsWith('--')) throw new Error(`${arg} needs a value`);
      return operand;
    };
    if (arg === '--dir') out.dir = resolve(value());
    else if (arg === '--url') {
      const url = value();
      out.url = url.endsWith('/') ? url : `${url}/`;
    } else if (arg === '--manifest') out.manifest = resolve(value());
    else if (arg === '--cap') out.cap = Number(value());
    else if (arg === '--mid-cap') out.midCap = Number(value());
    else if (arg === '--json') out.json = true;
    else if (arg === '--no-placeholders') out.placeholders = false;
    else if (arg === '--concurrency') out.concurrency = Number(value());
    else throw new Error(`Unknown argument: ${arg}`);
  }
  if ((out.dir === null) === (out.url === null)) throw new Error('usage: check-texture-limits.mjs (--dir <tree> | --url <app url>) [--cap 8192] [--mid-cap 4096] [--json]');
  if (!(out.cap > 0) || !(out.midCap > 0)) throw new Error('--cap and --mid-cap must be positive');
  // Zero workers would check nothing and report OK.
  if (!Number.isInteger(out.concurrency) || out.concurrency < 1) throw new Error('--concurrency must be a positive integer');
  return out;
}

function walk(dir) {
  const files = [];
  for (const name of readdirSync(dir).sort()) {
    const full = join(dir, name);
    if (statSync(full).isDirectory()) files.push(...walk(full));
    else if (/\.(dds|ktx2)$/i.test(name)) files.push(full);
  }
  return files;
}

function readHead(file) {
  const fd = openSync(file, 'r');
  try {
    const buffer = Buffer.alloc(HEADER_BYTES);
    const read = readSync(fd, buffer, 0, HEADER_BYTES, 0);
    return new Uint8Array(buffer.buffer, buffer.byteOffset, read);
  } finally {
    closeSync(fd);
  }
}

async function fetchHead(url, retries = 2) {
  for (let attempt = 0; ; attempt += 1) {
    try {
      const res = await fetch(url, { redirect: 'manual', headers: { Range: `bytes=0-${HEADER_BYTES - 1}` } });
      if (res.status !== 200 && res.status !== 206) {
        await res.arrayBuffer().catch(() => {});
        return { status: res.status, bytes: null };
      }
      // A server that ignores Range sends the whole file: read only what is needed.
      const reader = res.body.getReader();
      const chunks = [];
      let total = 0;
      while (total < HEADER_BYTES) {
        const { done, value } = await reader.read();
        if (done) break;
        chunks.push(value);
        total += value.length;
      }
      await reader.cancel().catch(() => {});
      const bytes = new Uint8Array(Math.min(total, HEADER_BYTES));
      let offset = 0;
      for (const chunk of chunks) {
        const take = Math.min(chunk.length, bytes.length - offset);
        bytes.set(chunk.subarray(0, take), offset);
        offset += take;
        if (offset >= bytes.length) break;
      }
      return { status: 200, bytes };
    } catch (error) {
      if (attempt >= retries) return { status: 0, bytes: null, error: String(error?.cause?.code ?? error?.message ?? error) };
      await new Promise((done) => setTimeout(done, 500 * (attempt + 1)));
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

export async function check(options) {
  let entries;
  if (options.dir !== null) {
    if (!existsSync(options.dir)) throw new Error(`no such directory: ${options.dir}`);
    // The tier (textures_mid/ has the lower cap) comes from the full path, so pointing --dir at
    // the tier folder itself judges it the same as pointing at its parent.
    entries = walk(options.dir).map((file) => ({
      path: relative(options.dir, file).split('\\').join('/'),
      tierPath: file.split('\\').join('/'),
      status: 200,
      info: parseTextureHeader(readHead(file)),
    }));
  } else {
    const manifest = JSON.parse(readFileSync(options.manifest, 'utf8'));
    const basePath = manifest.basePath ?? 'resource/';
    const paths = manifest.files.map((entry) => `${basePath}${entry.path}`).filter((path) => /\.(dds|ktx2)$/i.test(path));
    entries = await mapLimit(paths, options.concurrency, async (path) => {
      const head = await fetchHead(new URL(path, options.url).toString());
      return { path, status: head.status, error: head.error, info: head.bytes ? parseTextureHeader(head.bytes) : null };
    });
  }
  const rows = entries.map((entry) => {
    if (entry.status !== 200) return { ...entry, served: false, problems: [], placeholder: false };
    return { ...entry, served: true, ...judgeTexture(entry.tierPath ?? entry.path, entry.info, options) };
  });
  const failures = rows.filter((row) => row.problems.length > 0 || (!options.placeholders && row.placeholder));
  return { rows, failures };
}

function format(report, options) {
  const lines = [];
  const served = report.rows.filter((row) => row.served);
  const notServed = report.rows.length - served.length;
  lines.push(`Textures checked: ${served.length}${options.url ? ` served (${notServed} not served, not judged)` : ''}; cap ${options.cap} px, textures_mid ${Math.min(options.cap, options.midCap)} px`);
  for (const row of served) {
    const info = row.info;
    const what = info ? `${info.width}x${info.height} ${info.encoding} mips=${info.levels}${info.cube ? ' cube' : ''}` : '?';
    const status = row.problems.length > 0 ? 'FAIL' : row.placeholder ? 'STAND-IN' : 'ok';
    if (status !== 'ok' || options.verbose) lines.push(`  ${status.padEnd(8)} ${row.path}  ${what}${row.problems.length ? `  -- ${row.problems.join('; ')}` : ''}`);
  }
  const over = served.filter((row) => row.problems.some((p) => p.includes('cap'))).length;
  const noMips = served.filter((row) => row.problems.some((p) => p.includes('mip'))).length;
  const standIns = served.filter((row) => row.placeholder).length;
  lines.push(`Summary: ${over} over the cap, ${noMips} without a full mip chain, ${standIns} stand-in(s), ${report.failures.length} failing`);
  lines.push(report.failures.length === 0 ? 'OK' : 'FAILED');
  return lines.join('\n');
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  try {
    const options = parseArgs(process.argv.slice(2));
    const report = await check(options);
    console.log(options.json ? JSON.stringify(report, null, 2) : format(report, options));
    process.exit(report.failures.length === 0 ? 0 : 1);
  } catch (error) {
    console.error(error.message);
    process.exit(2);
  }
}
