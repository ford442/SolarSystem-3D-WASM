import { expect, test as base } from '@playwright/test';
import { attachCollector, type StrictCollector } from './collector';

// Every spec imports `test` from here instead of '@playwright/test'. The collector (./collector.ts) watches the page
// for the whole test, and the test fails afterwards if it saw a console error, page error, failed request, 4xx/5xx,
// an HTML page answering for an asset, or a fallback-texture line that no `strict.expect(pattern, reason)` claimed.
export type { StrictCollector };
export const test = base.extend<{ strict: StrictCollector }>({
    strict: [
        async ({ page }, use, testInfo) => {
            const collector = attachCollector(page);
            if (testInfo.project.metadata.isolated !== null) {
                // The local previews serve the committed fixtures only. The streamed sky catalogues are deploy
                // artifacts (scripts/bake-small-bodies.py, bake-gaia-tiles.py, bake-terrain-tiles.py) and the app's
                // supported answer to their absence is "no catalogue deployed; the belt stays procedural / the base
                // layer only / the sphere stays smooth".
                // Live mode (no isolation metadata) gets no such exception: a deployment is expected to carry them.
                for (const kind of ['http-status', 'console-error'] as const) {
                    collector.expect(
                        /resource\/(?:smallbodies\/index|stars\/index|terrain\/[^/]+\/tileset)\.json/,
                        'the CI preview ships no streamed sky catalogue or terrain tileset; the app falls back to its procedural belt, base star layer and smooth spheres',
                        kind,
                        { optional: true },
                    );
                }
            }
            await use(collector);
            const warnings = collector.warnings();
            if (warnings.length > 0) {
                await testInfo.attach('console-warnings', { body: warnings.join('\n'), contentType: 'text/plain' });
            }
            const findings = collector.findings().map((finding) => `[${finding.kind}] ${finding.text}`);
            expect(findings, 'console errors, page errors, failed requests and fallback assets').toEqual([]);
        },
        { auto: true },
    ],
});

export { expect };
