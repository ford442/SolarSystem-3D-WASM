import { expect, test } from './support/strict';

// A deployed page must say which commit it is (docs/RELEASE.md): the `[Build]` console line at start-up
// and `<base>version.json` come from the same build and have to agree. Against a deployment
// (`npm run test:smoke:live`), SMOKE_EXPECT_SHA names the commit that was meant to be deployed.
test('the [Build] line matches version.json (and the commit that was meant to ship)', async ({
    page,
    request,
    baseURL,
}, testInfo) => {
    const pageBase = new URL(baseURL ?? 'http://127.0.0.1:4173/solar-system/');
    const logs: string[] = [];
    page.on('console', (message) => logs.push(message.text()));

    const versionResponse = await request.get(new URL('version.json', pageBase).toString());
    expect(versionResponse.ok()).toBe(true);
    expect(versionResponse.headers()['content-type'] ?? '').toContain('json');
    const version = (await versionResponse.json()) as { sha: string; dirty: boolean; time: string; base: string };
    expect(version.sha).toMatch(/^[0-9a-f]{40}$/);
    expect(version.base).toBe(pageBase.pathname);
    if (testInfo.project.name === 'live') {
        // A deployed build is a commit, not a working tree.
        expect(version.dirty, 'a deployment must be built from a clean checkout').toBe(false);
    }
    const expected = process.env.SMOKE_EXPECT_SHA?.trim();
    if (expected) {
        expect(version.sha).toBe(expected);
    }
    testInfo.annotations.push({ type: 'sha', description: version.sha });

    await page.goto(pageBase.toString(), { waitUntil: 'domcontentloaded' });
    await expect.poll(() => logs.some((line) => line.startsWith('[Build] ')), { timeout: 15_000 }).toBe(true);
    const line = logs.find((entry) => entry.startsWith('[Build] '));
    // The whole line, `+dirty` included: a dirty bundle must not pass for the clean version.json beside it.
    expect(line).toBe(
        `[Build] ${version.sha}${version.dirty ? '+dirty' : ''} built ${version.time} base=${version.base}`,
    );
});
