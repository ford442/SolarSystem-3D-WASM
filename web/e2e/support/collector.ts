import type { Page, Request, Response } from '@playwright/test';

// Strict runtime collector (docs/RELEASE.md). The pure part, so Vitest can prove it fails when it should
// (collector.vitest.ts); strict.ts wires it into every Playwright test. While a test runs, the page's
//   - console.error lines and uncaught page errors,
//   - failed requests (requestfailed),
//   - responses with status 400+,
//   - non-document responses that came back as text/html (a SPA fallback page answering for a missing
//     asset: `vite preview` and most static hosts do this with status 200), and
//   - console lines that mean "this asset did not arrive" (4x4 fallback texture, not a DDS file, ...)
// are collected, and the test fails at the end if any is left over. There is no blanket allowlist:
// an exception is a pattern plus the reason it is expected, either in KNOWN_EXCEPTIONS (every test)
// or passed to `strict.expect(pattern, reason)` by the one test that provokes it.

export type FindingKind =
    'console-error' | 'page-error' | 'request-failed' | 'http-status' | 'html-for-asset' | 'asset-fallback';

export interface Finding {
    kind: FindingKind;
    text: string;
}

export interface Exception {
    kind?: FindingKind;
    pattern: RegExp;
    /** Why this is expected. Required: an exception without a reason is a hidden failure. */
    reason: string;
    /** Tolerated when seen, but not required to happen. */
    optional?: boolean;
}

/**
 * Expected in every test. Keep this list empty unless the reason is a property of the test
 * environment, not of the app. Optional assets that the CI preview does not serve are NOT listed
 * here: the preview answers them with a real 404 and the spec that needs them stays red, or the
 * asset becomes a fixture (tests/fixtures/web-assets).
 */
export const KNOWN_EXCEPTIONS: readonly Exception[] = [];

/** Console lines that mean an asset was replaced by a stand-in, whatever their severity. */
const ASSET_FALLBACK_LINES: readonly RegExp[] = [
    /Created 4x4 fallback texture/i,
    /not a DDS file/i,
    /\[Texture\] Warning/i,
    /compressed textures are not supported/i,
    /\[Audio\] (?:Missing track|No playable tracks)/i, // not `Now playing`, which is the healthy path
    /Failed to load resource/i,
    /Failed to initialize planet explorer/i,
];

export interface StrictCollector {
    /**
     * Claim a finding that this one test provokes on purpose. It must happen, unless `optional` (a browser-version
     * dependent message): then it is only tolerated.
     */
    expect(pattern: RegExp, reason: string, kind?: FindingKind, options?: { optional?: boolean }): void;
    findings(): Finding[];
    /** Console warnings seen (reported, not failed on). */
    warnings(): string[];
    /** Every console line, for specs that assert on log output. */
    logs(): string[];
}

function describeRequest(request: Request): string {
    return `${request.method()} ${request.url()}`;
}

export function attachCollector(page: Page): StrictCollector {
    const found: Finding[] = [];
    const warnings: string[] = [];
    const logs: string[] = [];
    const expected: Exception[] = [];

    const add = (kind: FindingKind, text: string) => found.push({ kind, text });

    page.on('console', (message) => {
        const text = message.text();
        logs.push(text);
        const type = message.type();
        // Chromium's own "Failed to load resource" line names no URL; the message location does.
        const url = message.location().url;
        if (type === 'error')
            add('console-error', /^Failed to load resource/.test(text) && url ? `${text} (${url})` : text);
        else if (type === 'warning') warnings.push(text);
        if (ASSET_FALLBACK_LINES.some((pattern) => pattern.test(text)) && type !== 'error') {
            add('asset-fallback', text);
        }
    });
    page.on('pageerror', (error) => add('page-error', error.stack ?? error.message));
    page.on('requestfailed', (request) =>
        add('request-failed', `${describeRequest(request)}: ${request.failure()?.errorText ?? 'failed'}`),
    );
    page.on('response', (response: Response) => {
        const request = response.request();
        const status = response.status();
        if (status >= 400) {
            add('http-status', `${String(status)} ${describeRequest(request)}`);
            return;
        }
        const contentType = response.headers()['content-type'] ?? '';
        if (request.resourceType() !== 'document' && /^\s*text\/html/i.test(contentType)) {
            add('html-for-asset', `${describeRequest(request)} answered text/html`);
        }
    });

    const matches = (finding: Finding, exception: Exception) =>
        (exception.kind === undefined || exception.kind === finding.kind) && exception.pattern.test(finding.text);

    return {
        expect(pattern, reason, kind, options) {
            if (reason.trim() === '') throw new Error('strict.expect needs a reason');
            expected.push({ pattern, reason, kind, optional: options?.optional });
        },
        findings() {
            const unexpected: Finding[] = [];
            const seen = new Set<Exception>();
            for (const finding of found) {
                const own = expected.find((exception) => matches(finding, exception));
                if (own) {
                    seen.add(own);
                } else if (!KNOWN_EXCEPTIONS.some((exception) => matches(finding, exception))) {
                    unexpected.push(finding);
                }
            }
            // An exception a test asked for must really happen, or it stops guarding anything.
            for (const exception of expected) {
                if (!exception.optional && !seen.has(exception)) {
                    unexpected.push({
                        kind: exception.kind ?? 'console-error',
                        text: `expected but never seen: ${String(exception.pattern)} (${exception.reason})`,
                    });
                }
            }
            return unexpected;
        },
        warnings: () => [...warnings],
        logs: () => logs,
    };
}
