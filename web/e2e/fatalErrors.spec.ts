import type { Page } from '@playwright/test';
import { expect, test } from './support/strict';

// Failures after start-up must be visible (globalErrors.ts): a Wasm abort, which is the path an
// out-of-memory std::bad_alloc takes, stops the main loop, and an uncaught page error may break a
// control. Without a handler both leave the page looking alive. `?crashtest=1` exposes the abort hook.

async function boot(page: Page, url: string): Promise<void> {
    const response = await page.goto(url, { waitUntil: 'domcontentloaded' });
    expect(response?.ok()).toBeTruthy();
    await page.waitForFunction(
        () => document.getElementById('settings-status')?.textContent === 'Controls ready',
        undefined,
        { timeout: 60_000 },
    );
}

test('a Wasm abort after start-up shows the fatal panel with Reload', async ({ page, baseURL, strict }) => {
    strict.expect(
        /Aborted\(|\[Fatal\] the simulation stopped/,
        'the test aborts the runtime on purpose',
        'console-error',
    );
    strict.expect(/Aborted\(/, 'Emscripten rethrows the abort as a RuntimeError', 'page-error', { optional: true });
    strict.expect(/forced page error after the abort/, 'the test throws on purpose', 'page-error');
    strict.expect(/net::ERR_ABORTED/, 'Reload cancels downloads that are still in flight', 'request-failed', {
        optional: true,
    });
    await boot(page, `${baseURL ?? '/'}?crashtest=1&planet=earth`);
    await expect(page.locator('#fatal-panel')).toHaveCount(0);

    // The abort throws out of the call that made it; the page sees it through onAbort.
    await page.evaluate(() => {
        try {
            window.__solarSystemCrashTest?.abort();
        } catch {
            // expected: RuntimeError: Aborted(...)
        }
    });

    await expect(page.locator('#fatal-panel')).toBeVisible();
    await expect(page.locator('#fatal-panel-title')).toHaveText('The simulation stopped');
    await expect(page.locator('#fatal-panel-reload')).toBeVisible();
    await expect(page.locator('#fatal-panel-dismiss')).toHaveCount(0);
    await expect(page.locator('#settings-status')).toHaveText('Controls unavailable');

    // A later page error cannot cover it with a panel that offers Continue.
    await page.evaluate(() => {
        setTimeout(() => {
            throw new Error('forced page error after the abort');
        }, 0);
    });
    await expect(page.locator('#fatal-panel-title')).toHaveText('The simulation stopped');
    await expect(page.locator('#fatal-panel-dismiss')).toHaveCount(0);

    // Reload goes back to the view the page had (its share link: the focused planet, not debug flags
    // such as crashtest), not to a blank start.
    await Promise.all([page.waitForEvent('load'), page.locator('#fatal-panel-reload').click()]);
    const reloaded = new URL(page.url());
    expect(reloaded.searchParams.get('planet')).toBe('earth');
    expect(reloaded.searchParams.get('crashtest')).toBeNull();
    await page.waitForFunction(
        () => document.getElementById('settings-status')?.textContent === 'Controls ready',
        undefined,
        { timeout: 60_000 },
    );
    await expect(page.locator('#fatal-panel')).toHaveCount(0);
});

test('an uncaught page error and an unhandled rejection each show a dismissible panel', async ({
    page,
    baseURL,
    strict,
}) => {
    strict.expect(/forced page error/, 'the test throws on purpose', 'page-error');
    strict.expect(/forced rejection|Something went wrong/, 'the test rejects on purpose', 'console-error', {
        optional: true,
    });
    strict.expect(/forced rejection/, 'Chromium reports the unhandled rejection as a page error', 'page-error', {
        optional: true,
    });
    await boot(page, baseURL ?? '/');

    await page.evaluate(() => {
        setTimeout(() => {
            throw new Error('forced page error');
        }, 0);
    });
    await expect(page.locator('#fatal-panel-title')).toHaveText('Something went wrong');
    await expect(page.locator('#fatal-panel')).toContainText('forced page error');
    await expect(page.locator('#fatal-panel-reload')).toBeVisible();
    await page.locator('#fatal-panel-dismiss').click();
    await expect(page.locator('#fatal-panel')).toHaveCount(0);

    await page.evaluate(() => {
        void Promise.reject(new Error('forced rejection'));
    });
    await expect(page.locator('#fatal-panel')).toContainText('forced rejection');
    await page.locator('#fatal-panel-dismiss').click();

    // The simulation kept running underneath.
    await expect(page.locator('#settings-status')).toHaveText('Controls ready');
});
