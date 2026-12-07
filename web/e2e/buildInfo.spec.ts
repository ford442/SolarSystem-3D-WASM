import { expect, test } from '@playwright/test';

// A deployed page must say which commit it is (docs/RELEASE.md): the `[Build]` console line at start-up
// and `<base>version.json` come from the same build and have to agree.
test('the [Build] line matches version.json', async ({ page, request, baseURL }) => {
    const pageBase = new URL(baseURL ?? 'http://127.0.0.1:4173/solar-system/');
    const logs: string[] = [];
    page.on('console', (message) => logs.push(message.text()));

    const versionResponse = await request.get(new URL('version.json', pageBase).toString());
    expect(versionResponse.ok()).toBe(true);
    expect(versionResponse.headers()['content-type'] ?? '').toContain('json');
    const version = (await versionResponse.json()) as { sha: string; time: string; base: string };
    expect(version.sha).toMatch(/^[0-9a-f]{40}$/);
    expect(version.base).toBe(pageBase.pathname);

    await page.goto(pageBase.toString(), { waitUntil: 'domcontentloaded' });
    await expect.poll(() => logs.some((line) => line.startsWith('[Build] ')), { timeout: 15_000 }).toBe(true);
    const line = logs.find((entry) => entry.startsWith('[Build] '));
    expect(line).toContain(`[Build] ${version.sha}`);
    expect(line).toContain(`built ${version.time}`);
    expect(line).toContain(`base=${version.base}`);
});
