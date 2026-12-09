import { expect, test } from '@playwright/test';
import { test as strictTest } from './support/strict';

// A lost WebGL context is rebuilt in place (ARCHITECTURE §7.8): `?losecontext=4` drops the
// context through WEBGL_lose_context every 4 s and gives it back half a second later. Each
// time, C++ must rebuild every GPU resource from the CPU state it kept, so the frame count
// keeps climbing within 2 s of the restore, nothing is downloaded a second time, the GL layer
// reports no errors, and the reload panel never appears.
test('the scene keeps drawing through repeated context losses without refetching', async ({ page, baseURL }) => {
    test.setTimeout(90_000);
    const consoleLogs: string[] = [];
    const glErrors: string[] = [];
    const pageErrors: string[] = [];
    page.on('console', (message) => {
        const text = message.text();
        consoleLogs.push(text);
        if (/\[GL\] 0x|ERROR +\[GL\]|WebGL: INVALID_|GL_INVALID_/.test(text)) {
            glErrors.push(text);
        }
    });
    page.on('pageerror', (error) => pageErrors.push(error.message));

    // Every asset request, and whether it was made after the first loss.
    let lossesSeen = 0;
    const assetRequests: { url: string; afterLoss: boolean }[] = [];
    page.on('request', (request) => {
        const url = request.url();
        if (/\/resource\/|\.(dds|ktx2|obj|bin|json)(\?|$)/.test(url)) {
            assetRequests.push({ url, afterLoss: lossesSeen > 0 });
        }
    });
    page.on('console', (message) => {
        if (message.text().includes('[WebGL] Context lost')) lossesSeen += 1;
    });

    const response = await page.goto(`${baseURL ?? '/'}?perf=1&losecontext=4&planet=earth`, {
        waitUntil: 'domcontentloaded',
    });
    expect(response?.ok()).toBeTruthy();
    const frames = async (): Promise<number> => page.evaluate(() => window.__solarSystemPerf?.latest()?.frames ?? 0);
    await page.waitForFunction(() => (window.__solarSystemPerf?.latest()?.frames ?? 0) > 0, undefined, {
        timeout: 60_000,
    });

    for (let restore = 1; restore <= 2; restore += 1) {
        await expect
            .poll(() => consoleLogs.filter((line) => line.includes('[GL] context restored')).length, {
                message: `restore #${String(restore)}`,
                timeout: 20_000,
            })
            .toBeGreaterThanOrEqual(restore);
        const atRestore = await frames();
        await expect
            .poll(frames, { message: `frames after restore #${String(restore)}`, timeout: 2_000, intervals: [100] })
            .toBeGreaterThan(atRestore);
    }

    expect(consoleLogs.some((line) => line.includes('[WebGL] Context restored after'))).toBe(true);
    await expect(page.locator('#fatal-panel')).toHaveCount(0);
    expect(glErrors).toEqual([]);
    expect(pageErrors).toEqual([]);
    // Staged loading may still be fetching systems it had not reached, but nothing the page had
    // already downloaded may be requested again: the restore reads MEMFS, not the network.
    const before = new Set(assetRequests.filter((entry) => !entry.afterLoss).map((entry) => entry.url));
    const refetched = assetRequests
        .filter((entry) => entry.afterLoss && before.has(entry.url))
        .map((entry) => entry.url);
    expect(refetched).toEqual([]);
});

// The browser loses a context at once and tells the page afterwards, so frames can run on a dead context before
// `webglcontextlost` pauses the loop. A planet system built in that gap must come out of the restore with its real
// textures, not 4x4 placeholders (which would stay until a reload). The init script holds the gap open by keeping the
// page's own handler back until the test delivers the event; the strict collector fails on any fallback-texture line.
strictTest(
    'a planet system built before the context-lost event arrives keeps its textures',
    async ({ page, baseURL, strict }) => {
        strict.expect(
            /\[WebGL\] Context lost; pausing the main loop/,
            'the test loses the context on purpose; the page logs it as an error',
            'console-error',
        );
        await page.addInitScript(() => {
            // eslint-disable-next-line @typescript-eslint/unbound-method -- called with .call() below
            const add = HTMLCanvasElement.prototype.addEventListener;
            HTMLCanvasElement.prototype.addEventListener = function (
                this: HTMLCanvasElement,
                type: string,
                listener: EventListenerOrEventListenerObject,
                options?: boolean | AddEventListenerOptions,
            ) {
                if (type !== 'webglcontextlost' || typeof listener !== 'function') {
                    add.call(this, type, listener, options);
                    return;
                }
                add.call(
                    this,
                    type,
                    (event) => {
                        event.preventDefault(); // has to happen now, or the context cannot be restored
                        (window as unknown as { deliverContextLost?: () => void }).deliverContextLost = () => {
                            listener.call(this, event);
                        };
                    },
                    options,
                );
            };
        });
        const logs: string[] = [];
        page.on('console', (message) => logs.push(message.text()));
        const seen = (pattern: RegExp) => () => logs.some((line) => pattern.test(line));

        await page.goto(baseURL ?? '/', { waitUntil: 'domcontentloaded' });
        await expect.poll(seen(/\[StagedLoading\] Loaded manifest/), { timeout: 60_000 }).toBe(true);
        const neptune = page.locator('#explorer-body-list [data-planet-index="8"]');
        await expect(neptune).toBeVisible();
        expect(logs.filter((line) => /Required assets ready for neptune/i.test(line))).toEqual([]);

        await page.evaluate(() => {
            const canvas = document.getElementById('canvas') as HTMLCanvasElement;
            const extension = canvas.getContext('webgl2')?.getExtension('WEBGL_lose_context') ?? null;
            (window as unknown as { loseContextExtension: WEBGL_lose_context | null }).loseContextExtension = extension;
            extension?.loseContext();
        });
        await neptune.click();
        // Built while the context is dead and the loop is still running: the case under test.
        await expect.poll(seen(/Required assets ready for neptune/i), { timeout: 10_000 }).toBe(true);
        expect(seen(/\[WebGL\] Context lost/)()).toBe(false);

        await page.evaluate(() => {
            (window as unknown as { deliverContextLost: () => void }).deliverContextLost();
        });
        await expect.poll(seen(/\[WebGL\] Context lost/), { timeout: 10_000 }).toBe(true);
        await page.evaluate(() => {
            (
                window as unknown as { loseContextExtension: WEBGL_lose_context | null }
            ).loseContextExtension?.restoreContext();
        });
        await expect.poll(seen(/\[GL\] context restored/), { timeout: 15_000 }).toBe(true);
        // The restore queued a reload for what was built on the dead context (Neptune alone has six maps).
        const restored = logs.find((line) => line.includes('[GL] context restored')) ?? '';
        expect(Number(/(\d+) uploads queued/.exec(restored)?.[1]), restored).toBeGreaterThanOrEqual(6);
        await expect(page.locator('#fatal-panel')).toHaveCount(0);
    },
);
