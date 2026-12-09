#!/usr/bin/env node
// Soak test (release step 4, #190; docs/RELEASE.md "Budgets and the soak test").
//
//   node scripts/soak.mjs <app url> [--minutes 30] [--quality full|medium|low] [--out soak.json] [--headed]
//   node scripts/soak.mjs https://host/solar-system-staging/ --minutes 30 --out soak-full.json
//
// Opens the app with ?perf=1, then until the time is up: jumps to every star system in turn through the picker
// (the real jump: fade, LoadSystem teardown and rebuild), and back home to Sol, where it focuses each planet. Every
// 10 s it records the perf HUD's frame stats, the Wasm heap (__solarSystemPerf.wasmMemoryBytes) and the JS heap.
// It fails when the page shows the fatal panel, throws, loses its GL context, or when memory keeps growing: the
// Wasm heap or the JS heap of the last quarter of the run is more than --growth (default 10 %) above its peak
// during the first full tour, which is when every system has been loaded once.
//
// Run it against a deployment, on the machine whose numbers you want. Headless Chromium on a CI box renders with
// SwiftShader: its frame times say nothing about a user's GPU, only its memory and error results do.
import { chromium } from 'playwright';
import { writeFileSync } from 'node:fs';
import { pathToFileURL } from 'node:url';

export function parseArgs(argv) {
  const out = { url: '', minutes: 30, quality: 'full', out: null, headed: false, growth: 0.1, sampleSeconds: 10, dwellSeconds: 12 };
  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === '--minutes') out.minutes = Number(argv[++i]);
    else if (arg === '--quality') out.quality = argv[++i];
    else if (arg === '--out') out.out = argv[++i];
    else if (arg === '--headed') out.headed = true;
    else if (arg === '--growth') out.growth = Number(argv[++i]);
    else if (arg === '--dwell') out.dwellSeconds = Number(argv[++i]);
    else if (!arg.startsWith('--') && out.url === '') out.url = arg;
    else throw new Error(`Unknown argument: ${arg}`);
  }
  if (out.url === '') throw new Error('usage: soak.mjs <app url> [--minutes 30] [--quality full|medium|low] [--out file.json]');
  if (!out.url.endsWith('/') && !out.url.includes('?')) out.url += '/';
  return out;
}

const median = (values) => {
  const sorted = [...values].sort((a, b) => a - b);
  return sorted.length === 0 ? 0 : sorted[Math.floor(sorted.length / 2)];
};

/** Growth verdict over samples [{t, wasm, js}], given when the first full tour ended. */
export function judgeGrowth(samples, firstTourEnd, growth) {
  const baseline = samples.filter((s) => s.t <= firstTourEnd);
  const end = samples.length === 0 ? 0 : samples[samples.length - 1].t;
  const tail = samples.filter((s) => s.t >= end - (end - firstTourEnd) / 4 && s.t > firstTourEnd);
  // No completed tour, or nothing sampled after it: there is no baseline, so this is not a pass.
  if (baseline.length === 0 || tail.length === 0) return { ok: false, note: 'inconclusive: no full tour plus later samples to compare', wasm: null, js: null };
  const verdict = (key) => {
    const peak = Math.max(...baseline.map((s) => s[key]));
    const late = median(tail.map((s) => s[key]));
    return { peak, late, ratio: peak > 0 ? late / peak : 1 };
  };
  const wasm = verdict('wasm');
  const js = verdict('js');
  const ok = wasm.ratio <= 1 + growth && js.ratio <= 1 + growth;
  return { ok, wasm, js, note: ok ? 'no steady growth' : `memory grew past ${Math.round(growth * 100)} % of the first tour's peak` };
}

async function main() {
  const options = parseArgs(process.argv.slice(2));
  const browser = await chromium.launch({ headless: !options.headed, args: ['--enable-precise-memory-info'] });
  const page = await browser.newPage({ viewport: { width: 1366, height: 768 } });
  const events = [];
  page.on('pageerror', (error) => events.push({ t: Date.now(), kind: 'page-error', text: error.message }));
  page.on('console', (message) => {
    const text = message.text();
    // Chromium's line for a failed response has no URL; the response listener below records it with one.
    if (message.type() === 'error' && /^Failed to load resource: the server responded with a status of/.test(text)) return;
    if (message.type() === 'error') events.push({ t: Date.now(), kind: 'console-error', text });
    else if (/Context lost|context restored/i.test(text)) events.push({ t: Date.now(), kind: 'context', text });
  });
  page.on('response', (response) => {
    if (response.status() >= 400) events.push({ t: Date.now(), kind: 'http-error', text: `${response.status()} ${response.url()}` });
  });

  const start = Date.now();
  const url = new URL(options.url);
  url.searchParams.set('perf', '1');
  url.searchParams.set('quality', options.quality);
  await page.goto(url.toString(), { waitUntil: 'domcontentloaded' });
  await page.waitForFunction(() => document.getElementById('settings-status')?.textContent === 'Controls ready', undefined, { timeout: 120_000 });
  const readyMs = Date.now() - start;
  // The picker is built when the system index arrives, which can be after the controls are ready.
  await page.waitForFunction(() => document.querySelectorAll('[data-system-id]').length > 0, undefined, { timeout: 120_000 });
  const systems = await page.evaluate(() => [...document.querySelectorAll('[data-system-id]')].map((b) => b.getAttribute('data-system-id')));
  console.log(`[soak] ready after ${(readyMs / 1000).toFixed(1)} s; ${systems.length} systems: ${systems.join(', ')}`);

  const samples = [];
  const sample = async (label) => {
    const s = await page.evaluate(() => {
      const perf = window.__solarSystemPerf;
      const stats = perf?.latest() ?? null;
      return {
        frames: stats?.frames ?? 0,
        frameMs: stats?.frameMs ?? 0,
        worstFrameMs: stats?.worstFrameMs ?? 0,
        slowFrames: stats?.slowFrames ?? 0,
        wasm: perf?.wasmMemoryBytes?.() ?? 0,
        js: performance.memory?.usedJSHeapSize ?? 0,
        fatal: document.getElementById('fatal-panel')?.textContent ?? null,
      };
    });
    samples.push({ t: (Date.now() - start) / 1000, at: label, ...s });
    return s;
  };

  const jump = async (id) => {
    await page.evaluate((target) => document.querySelector(`[data-system-id="${target}"]`)?.click(), id);
    // The jump fades out, rebuilds and fades in; the picker is busy until it lands.
    await page.waitForFunction(() => !document.getElementById('system-picker')?.classList.contains('is-jumping'), undefined, { timeout: 120_000 });
  };

  const deadline = start + options.minutes * 60_000;
  let tours = 0;
  let firstTourEnd = null;
  let lastSample = 0;
  let stop = false;
  const dwell = async (label) => {
    const until = Date.now() + options.dwellSeconds * 1000;
    while (Date.now() < until) {
      if (Date.now() - lastSample >= options.sampleSeconds * 1000) {
        lastSample = Date.now();
        const s = await sample(label);
        if (s.fatal) {
          stop = true;
          return;
        }
      }
      await page.waitForTimeout(500);
    }
  };

  const out = () => Date.now() >= deadline || stop;
  while (!out()) {
    // A tour counts (and the first one sets the growth baseline) only if every stop on it ran.
    let complete = true;
    for (const id of [...systems.filter((s) => s !== 'sol'), 'sol']) {
      if (out()) {
        complete = false;
        break;
      }
      await jump(id);
      await dwell(id);
      if (id === 'sol') {
        for (let planet = 0; planet <= 8; planet += 1) {
          if (out()) {
            complete = false;
            break;
          }
          await page.evaluate((index) => document.querySelector(`#explorer-body-list [data-planet-index="${index}"]`)?.click(), planet);
          await dwell(`sol:${planet}`);
        }
      }
    }
    if (!complete || stop) break;
    tours += 1;
    if (firstTourEnd === null) firstTourEnd = (Date.now() - start) / 1000;
    console.log(`[soak] tour ${tours} done at ${((Date.now() - start) / 60000).toFixed(1)} min; wasm ${(samples.at(-1)?.wasm / 2 ** 20).toFixed(0)} MiB`);
  }
  await sample('end');
  await browser.close();

  const growth = judgeGrowth(samples, firstTourEnd ?? Infinity, options.growth);
  const fatal = samples.find((s) => s.fatal);
  const errors = events.filter((e) => e.kind !== 'context');
  const contextEvents = events.filter((e) => e.kind === 'context');
  const frameMs = samples.map((s) => s.frameMs).filter((v) => v > 0);
  const report = {
    url: options.url,
    quality: options.quality,
    minutes: options.minutes,
    readySeconds: readyMs / 1000,
    tours,
    medianFrameMs: median(frameMs),
    p95FrameMs: [...frameMs].sort((a, b) => a - b)[Math.floor(frameMs.length * 0.95)] ?? 0,
    peakWasmBytes: Math.max(0, ...samples.map((s) => s.wasm)),
    peakJsHeapBytes: Math.max(0, ...samples.map((s) => s.js)),
    growth,
    fatal: fatal?.fatal ?? null,
    errors,
    contextEvents,
    samples,
  };
  if (options.out) writeFileSync(options.out, `${JSON.stringify(report, null, 2)}\n`);
  const mib = (b) => `${(b / 2 ** 20).toFixed(0)} MiB`;
  console.log(
    `[soak] ${tours} tour(s) in ${options.minutes} min at ${options.quality}; ready ${report.readySeconds.toFixed(1)} s; ` +
      `median frame ${report.medianFrameMs.toFixed(1)} ms (p95 ${report.p95FrameMs.toFixed(1)}); peak wasm ${mib(report.peakWasmBytes)}, ` +
      `JS heap ${mib(report.peakJsHeapBytes)}; ${growth.note}; ${errors.length} error(s); ${contextEvents.length} context event(s); ` +
      `fatal panel: ${report.fatal ? 'YES' : 'no'}`,
  );
  const distinct = new Map();
  for (const error of errors) distinct.set(`${error.kind}: ${error.text}`, (distinct.get(`${error.kind}: ${error.text}`) ?? 0) + 1);
  for (const [text, count] of distinct) console.log(`[soak]   ${count}x ${text}`);
  const ok = growth.ok && !fatal && errors.length === 0 && contextEvents.length === 0;
  process.exit(ok ? 0 : 1);
}

if (process.argv[1] && import.meta.url === pathToFileURL(process.argv[1]).href) {
  main().catch((error) => {
    console.error(error);
    process.exit(2);
  });
}
