import type { Page } from '@playwright/test';
import { expect, test } from './support/strict';

// Core user flows against the production build (docs/RELEASE.md). Every test runs under the strict
// collector (./support/strict.ts): a console error, page error, failed request, 4xx/5xx or an HTML page
// answering for an asset fails it, whatever the assertions say.

async function boot(page: Page, url: string): Promise<void> {
    const response = await page.goto(url, { waitUntil: 'domcontentloaded' });
    expect(response?.ok()).toBeTruthy();
    await page.waitForFunction(
        () => document.getElementById('settings-status')?.textContent === 'Controls ready',
        undefined,
        { timeout: 60_000 },
    );
}

const copiedLink = async (page: Page): Promise<URL> => {
    await page.locator('#copy-view-link').click();
    await expect(page.locator('#settings-status')).toHaveText('View link copied to clipboard');
    return new URL(await page.evaluate(() => navigator.clipboard.readText()));
};

test.describe('desktop flows', () => {
    test.beforeEach(async ({ context }) => {
        await context.grantPermissions(['clipboard-read', 'clipboard-write']);
    });

    test('planet focus, date set and jump, quality presets and the copied view link agree', async ({
        page,
        baseURL,
        strict,
    }) => {
        await boot(page, baseURL ?? '/');
        const logs = strict.logs();

        // Focus a planet from the explorer: the card, the selection and the camera follow.
        await page.locator('#explorer-body-list [data-planet-index="5"]').click();
        await expect(page.locator('#planet-info-title')).toHaveText('Jupiter');
        await expect(page.locator('#explorer-body-list [data-planet-index="5"]')).toHaveClass(/is-selected/);

        // Hold the clock still, or the epoch moves on while the test reads it back.
        await page.locator('#simulation-paused').check();

        // Set a date: the epoch reaches C++ and comes back out in the shareable link.
        await page.locator('#simulation-date').fill('2017-08-21');
        await page.locator('#simulation-date-set').click();
        await expect(page.locator('#settings-status')).toHaveText('Date set to 2017-08-21');
        const link = await copiedLink(page);
        expect(Number(link.searchParams.get('jd'))).toBeGreaterThan(2457986.4);
        expect(Number(link.searchParams.get('jd'))).toBeLessThan(2457987.6);
        expect(link.searchParams.get('date')).toBe('2017-08-21');

        // A bad date is refused without touching the epoch.
        await page.locator('#simulation-date').fill('');
        await page.locator('#simulation-date-set').click();
        await expect(page.locator('#settings-status')).toHaveText('Invalid date');

        // Jump to the next sky event the chip offers: the date field moves.
        await page.locator('#simulation-date').fill('2017-08-21');
        await page.locator('#simulation-date-set').click();
        // The event can fall on the same UTC calendar day, so compare the epoch, not the date field.
        const epochBefore = Number((await copiedLink(page)).searchParams.get('jd'));
        await expect(page.locator('#next-sky-event')).not.toHaveAttribute('hidden');
        await page.locator('#next-sky-event-jump').click();
        await expect
            .poll(async () => Number((await copiedLink(page)).searchParams.get('jd')), { timeout: 10_000 })
            .not.toBeCloseTo(epochBefore, 3);

        // "Now" returns to today's UTC date.
        await page.locator('#simulation-date-now').click();
        await expect(page.locator('#settings-status')).toContainText('Date set to now');

        // The quality select drives the same tiers as window.setQualityPreset.
        for (const [value, atmosphere] of [
            ['0', "atmosphere=O'Neil"],
            ['2', 'atmosphere=LUT 16 steps'],
        ] as const) {
            const linesBefore = logs.length; // the start-up tier line already says LUT 16 steps on Full
            await page.locator('#quality-preset').selectOption(value);
            await expect
                .poll(
                    () =>
                        logs
                            .slice(linesBefore)
                            .some((line) => line.includes('[Quality] Active tier') && line.includes(atmosphere)),
                    {
                        timeout: 10_000,
                    },
                )
                .toBe(true);
        }
    });

    test('Observe: enter from the toolbar, look at the Sun, and leave', async ({ page, baseURL }) => {
        await boot(page, baseURL ?? '/');
        await expect(page.locator('#observe-controls')).toBeHidden();
        await page.locator('#mode-observe').click();
        await page.waitForFunction(() => window.getObserveState?.()?.active === true, undefined, { timeout: 15_000 });
        await expect(page.locator('#mode-observe')).toHaveAttribute('aria-pressed', 'true');
        await expect(page.locator('#observe-controls')).toBeVisible();
        await page.locator('#observe-look-sun').click();
        const state = await page.evaluate(() => window.getObserveState?.());
        expect(Math.abs((state?.azDeg ?? 1000) - (state?.sunAzDeg ?? -1000)) % 360).toBeLessThan(1);
        await page.locator('#mode-explore').click();
        await page.waitForFunction(() => window.getObserveState?.()?.active === false, undefined, { timeout: 5_000 });
        await expect(page.locator('#observe-controls')).toBeHidden();
    });

    test('star-system jump and return', async ({ page, baseURL }) => {
        test.setTimeout(150_000);
        await boot(page, baseURL ?? '/');
        await expect(page.locator('#system-current')).toHaveText(/Sol|Solar/i);
        await page.locator('#system-list [data-system-id="trappist-1"]').click();
        await expect(page.locator('#system-current')).toHaveText(/TRAPPIST/i, { timeout: 90_000 });
        await expect(page.locator('#system-home')).toBeVisible();
        // Observe stands on Earth, so it is greyed out away from Sol.
        await expect(page.locator('#mode-observe')).toBeDisabled();
        await page.locator('#system-home').click();
        await expect(page.locator('#system-current')).toHaveText(/Sol|Solar/i, { timeout: 90_000 });
        await expect(page.locator('#mode-observe')).toBeEnabled();
    });

    test('flight planner: open, plot a porkchop, plan a cell, launch, clear and close', async ({ page, baseURL }) => {
        await boot(page, baseURL ?? '/');
        await expect(page.locator('#flight-panel')).toBeHidden();
        await page.locator('#flight-open').click();
        await expect(page.locator('#flight-panel')).toBeVisible();
        await page.locator('#flight-compute').click();
        await expect(page.locator('#flight-status')).toContainText('Lambert solves', { timeout: 30_000 });
        // The plot is drawn: not every pixel is transparent.
        const painted = await page.locator('#flight-porkchop').evaluate((el: HTMLCanvasElement) => {
            const data = el.getContext('2d')?.getImageData(0, 0, el.width, el.height).data;
            return !!data && data.some((value, index) => index % 4 === 3 && value > 0);
        });
        expect(painted).toBe(true);
        await page.locator('#flight-porkchop').click();
        // The status line goes on to report the live flight state, so the plan shows in the report and the button.
        await expect(page.locator('#flight-report')).toContainText('Total Δv');
        await expect(page.locator('#flight-launch')).toBeEnabled();
        await page.locator('#flight-launch').click();
        await expect(page.locator('#flight-status')).toContainText(/Launched|Cruise|Waiting for launch/);
        await page.locator('#flight-clear').click();
        await expect(page.locator('#flight-launch')).toBeDisabled();
        await page.locator('#flight-close').click();
        await expect(page.locator('#flight-panel')).toBeHidden();
    });

    test('timeline: play a shipped timeline, then record one short video', async ({ page, baseURL, context }) => {
        test.setTimeout(150_000);
        // A two-second timeline of our own, so recording is quick and does not depend on what ships.
        await page.route('**/smoke-2s.json', (route) =>
            route.fulfill({
                contentType: 'application/json',
                body: JSON.stringify({
                    id: 'smoke-2s',
                    title: 'Smoke test, two seconds',
                    durationSec: 2,
                    keyframes: [
                        { t: 0, jd: 2460483.0, focus: 'earth', camera: { position: [0, 0, 6], units: 'radii' } },
                        { t: 2, focus: 'earth', camera: { position: [0, 0, 3], units: 'radii' } },
                    ],
                }),
            }),
        );
        await boot(page, baseURL ?? '/');
        await expect(page.locator('#timeline-panel')).toBeHidden();
        await page.locator('#timeline-open').click();
        await expect(page.locator('#timeline-panel')).toBeVisible();
        await expect(page.locator('#timeline-select option')).not.toHaveCount(0);
        // The editor opens on an empty "My timeline"; pick a shipped one to have something to play.
        await page.locator('#timeline-select').selectOption({ index: 0 });
        await expect(page.locator('#timeline-play')).toBeEnabled({ timeout: 30_000 });
        await page.locator('#timeline-play').click();
        await expect(page.locator('#timeline-play')).toHaveText(/Pause|Playing/i);
        await page.locator('#timeline-stop').click();

        const loaded = await page.evaluate(
            async (url) => {
                const result = await window.solarSystemTimeline?.load(url);
                return result?.ok ?? false;
            },
            new URL('smoke-2s.json', baseURL ?? 'http://127.0.0.1/').toString(),
        );
        expect(loaded).toBe(true);
        await page.locator('#capture-size').selectOption('canvas');
        await page.locator('#capture-fps').selectOption('30');
        const download = page.waitForEvent('download', { timeout: 120_000 });
        await page.locator('#capture-start').click();
        const file = await download;
        expect(file.suggestedFilename()).toMatch(/^smoke-2s\.(mp4|webm)$/);
        await expect(page.locator('#timeline-status')).toContainText(/Saved smoke-2s/, { timeout: 30_000 });
        void context;
        await page.locator('#timeline-close').click();
        await expect(page.locator('#timeline-panel')).toBeHidden();
    });

    test('every panel opens and closes, and none is open on first load', async ({ page, baseURL }) => {
        await boot(page, baseURL ?? '/');
        // On-demand panels start closed (the `hidden` attribute must win over the panel's own display).
        for (const id of ['flight-panel', 'timeline-panel', 'telescope-overlay', 'sky-object-card', 'storm-card']) {
            await expect(page.locator(`#${id}`), `${id} on first load`).toBeHidden();
        }
        await expect(page.locator('#fatal-panel')).toHaveCount(0);

        // The two side panels collapse and expand.
        for (const [toggle, controls] of [
            ['#explorer-toggle', '#explorer-controls'],
            ['#settings-toggle', '#settings-controls'],
        ] as const) {
            await expect(page.locator(toggle)).toHaveAttribute('aria-expanded', 'true');
            await expect(page.locator(controls)).toBeVisible();
            await page.locator(toggle).click();
            await expect(page.locator(toggle)).toHaveAttribute('aria-expanded', 'false');
            await expect(page.locator(controls)).toBeHidden();
            await page.locator(toggle).click();
            await expect(page.locator(toggle)).toHaveAttribute('aria-expanded', 'true');
            await expect(page.locator(controls)).toBeVisible();
        }

        // The docks open from the settings panel and close with their own button.
        for (const [open, panel, close] of [
            ['#flight-open', '#flight-panel', '#flight-close'],
            ['#timeline-open', '#timeline-panel', '#timeline-close'],
        ] as const) {
            await page.locator(open).click();
            await expect(page.locator(panel)).toBeVisible();
            await page.locator(close).click();
            await expect(page.locator(panel)).toBeHidden();
        }

        // Credits: a modal dialog that Escape closes.
        await page.locator('#credits-open').click();
        await expect(page.locator('#credits-dialog')).toBeVisible();
        await expect(page.locator('#credits-dialog')).toContainText('SIL Open Font License');
        await page.keyboard.press('Escape');
        await expect(page.locator('#credits-dialog')).toBeHidden();

        // The planet card opens on focus and its dismiss button hides it.
        await page.locator('#explorer-body-list [data-planet-index="3"]').click();
        await expect(page.locator('#planet-info-card')).toBeVisible();
        await page.locator('#planet-info-dismiss').click();
        await expect(page.locator('#planet-info-card')).toBeHidden();

        // Observe's own controls come and go with the mode.
        await page.locator('#mode-observe').click();
        await expect(page.locator('#observe-controls')).toBeVisible();
        await page.locator('#mode-explore').click();
        await expect(page.locator('#observe-controls')).toBeHidden();
    });
});

test.describe('touch viewport (390x844)', () => {
    test.use({ viewport: { width: 390, height: 844 }, hasTouch: true, isMobile: true, deviceScaleFactor: 2 });

    test('boots, shows the touch controls, and fits the screen', async ({ page, baseURL }) => {
        await boot(page, baseURL ?? '/');
        await expect(page.locator('#touch-controls')).toBeVisible();
        await expect(page.locator('#touch-joystick-zone')).toBeVisible();
        // The page itself never scrolls sideways.
        const overflow = await page.evaluate(() => document.documentElement.scrollWidth - window.innerWidth);
        expect(overflow).toBeLessThanOrEqual(0);
        // Panels open by touch and the on-demand docks are closed. Touch devices start with the explorer
        // collapsed, and the toggle must say so.
        await expect(page.locator('#flight-panel')).toBeHidden();
        await expect(page.locator('#timeline-panel')).toBeHidden();
        await expect(page.locator('#explorer-toggle')).toHaveAttribute('aria-expanded', 'false');
        await page.locator('#explorer-toggle').tap();
        await expect(page.locator('#explorer-toggle')).toHaveAttribute('aria-expanded', 'true');
        await page.locator('#explorer-toggle').tap();
        await expect(page.locator('#explorer-toggle')).toHaveAttribute('aria-expanded', 'false');
        await page.locator('#explorer-toggle').tap();
        await expect(page.locator('#explorer-toggle')).toHaveAttribute('aria-expanded', 'true');
        await page.locator('#explorer-body-list [data-planet-index="4"]').tap();
        await expect(page.locator('#planet-info-title')).toHaveText('Mars');
        // Touch devices start on the Low tier.
        expect(await page.evaluate(() => window.getQualityPreset?.())).toBe(0);
    });
});

test.describe('when the platform cannot run the app', () => {
    test('WebGL 2 unavailable: a readable panel replaces the loading screen', async ({ page, baseURL, strict }) => {
        strict.expect(
            /\[WebGL\] Failed to create a WebGL2 context/,
            'the init script removes WebGL 2 on purpose',
            'console-error',
        );
        strict.expect(
            /Failed to initialize SolarSystem WASM/,
            'the module cannot start without a context',
            'console-error',
        );
        await page.addInitScript(() => {
            const original = HTMLCanvasElement.prototype.getContext;
            HTMLCanvasElement.prototype.getContext = function (
                this: HTMLCanvasElement,
                kind: string,
                ...rest: unknown[]
            ) {
                if (kind === 'webgl2') return null;
                return (original as (...args: unknown[]) => unknown).call(
                    this,
                    kind,
                    ...rest,
                ) as RenderingContext | null;
            } as typeof original;
        });
        await page.goto(baseURL ?? '/', { waitUntil: 'domcontentloaded' });
        await expect(page.locator('#fatal-panel')).toBeVisible({ timeout: 60_000 });
        await expect(page.locator('#fatal-panel-title')).toHaveText('WebGL 2 is not available');
        await expect(page.locator('#fatal-panel-reload')).toBeVisible();
        await expect(page.locator('#loading-container')).toBeHidden();
    });

    test('the WebAssembly download fails: the panel says the simulation failed to start', async ({
        page,
        baseURL,
        strict,
    }) => {
        strict.expect(/SolarSystem(-mt)?\.wasm/, 'the route aborts the Wasm download on purpose', 'request-failed');
        strict.expect(
            /Failed to load resource: net::ERR_FAILED/,
            'Chromium reports the aborted Wasm request as a console error (not every build path logs it)',
            'console-error',
            { optional: true },
        );
        strict.expect(
            /wasm streaming compile failed|falling back to ArrayBuffer|failed to asynchronously prepare wasm|Aborted\(/,
            'Emscripten reports the missing Wasm through these console errors before it rejects',
            'console-error',
        );
        await page.route(/SolarSystem(-mt)?\.wasm$/, (route) => route.abort('failed'));
        await page.goto(baseURL ?? '/', { waitUntil: 'domcontentloaded' });
        await expect(page.locator('#fatal-panel')).toBeVisible({ timeout: 60_000 });
        await expect(page.locator('#fatal-panel-title')).toHaveText('The simulation failed to start');
        await expect(page.locator('#fatal-panel-reload')).toBeVisible();
        await expect(page.locator('#loading-container')).toBeHidden();
    });
});
