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
