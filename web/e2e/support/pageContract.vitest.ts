import { readFileSync } from 'node:fs';
import { describe, expect, it } from 'vitest';
import { isBackdropClick } from '../../src/credits';

const html = readFileSync(new URL('../../index.html', import.meta.url), 'utf8');
// Comments out first: the explanation of a rule must not be mistaken for the rule.
const css = readFileSync(new URL('../../src/style.css', import.meta.url), 'utf8').replace(/\/\*[\s\S]*?\*\//g, '');

/** The declaration block of the first rule whose selector list is exactly `selector`. */
function ruleBody(selector: string): string | null {
    const escaped = selector.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    const match = new RegExp(`(?:^|\\})\\s*${escaped}\\s*\\{([^}]*)\\}`, 'm').exec(css);
    return match?.[1] ?? null;
}

describe('hidden attribute', () => {
    it('is not overridable by a component display rule', () => {
        // `.timeline-panel { display: flex }` beats the user-agent `[hidden]` rule, so the stylesheet needs its own,
        // and `!important` so that no later component rule can reopen a panel that the code closed.
        const body = ruleBody('[hidden]');
        expect(body).not.toBeNull();
        expect(body).toMatch(/display:\s*none\s*!important/);
    });

    it('is the only open/closed switch the on-demand panels start with', () => {
        for (const id of ['timeline-panel', 'flight-panel', 'telescope-overlay', 'xr-hud', 'touch-controls']) {
            const tag = new RegExp(`<[a-z]+[^>]*\\bid="${id}"[^>]*>`).exec(html)?.[0] ?? '';
            expect(tag, id).toMatch(/\bhidden\b/);
        }
    });
});

describe('index.html metadata', () => {
    it('names the app and describes it', () => {
        expect(html).toMatch(/<title>Solar System 3D<\/title>/);
        expect(html).toMatch(/<meta\s+name="description"\s+content="[^"]{60,}"/);
        expect(html).toMatch(/<meta\s+property="og:title"/);
        expect(html).toMatch(/<meta\s+name="theme-color"/);
    });

    it('does not ship the Vite favicon or the generated title', () => {
        expect(html).not.toContain('vite.svg');
        expect(html).not.toContain('SolarSystem WASM');
        expect(html).toContain('href="/favicon.svg"');
    });

    it('lets people zoom the page', () => {
        const viewport = /<meta\s+name="viewport"\s+content="([^"]*)"/.exec(html)?.[1] ?? '';
        expect(viewport).not.toMatch(/user-scalable\s*=\s*no/);
        expect(viewport).not.toMatch(/maximum-scale/);
    });

    it('says what is needed when JavaScript is off', () => {
        expect(html).toMatch(/<noscript>[\s\S]*JavaScript[\s\S]*<\/noscript>/);
    });

    it('has a credits dialog that names the font and music licences', () => {
        const dialog = /<dialog id="credits-dialog"[\s\S]*?<\/dialog>/.exec(html)?.[0] ?? '';
        expect(dialog).toContain('SIL Open Font License');
        expect(dialog).toContain('Stellardrone');
        expect(html).toContain('id="credits-open"');
    });
});

describe('isBackdropClick', () => {
    const rect = { left: 100, right: 300, top: 50, bottom: 250 };
    it('is true outside the dialog box', () => {
        expect(isBackdropClick({ clientX: 10, clientY: 100 }, rect)).toBe(true);
        expect(isBackdropClick({ clientX: 200, clientY: 300 }, rect)).toBe(true);
    });
    it('is false inside it, edges included', () => {
        expect(isBackdropClick({ clientX: 200, clientY: 100 }, rect)).toBe(false);
        expect(isBackdropClick({ clientX: 100, clientY: 50 }, rect)).toBe(false);
    });
});
