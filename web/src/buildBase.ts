/**
 * The URL path the app is served under, from `VITE_BASE`.
 *
 * Production lives at `/solar-system/`; a staging deployment sets e.g. `VITE_BASE=/solar-system-staging/`
 * so one build tree can never be mistaken for the other (docs/RELEASE.md). vite.config.ts feeds the
 * result to Vite's `base`, and the app reads it back through `import.meta.env.BASE_URL`, so nothing else
 * hardcodes it. Pure, so the rules are unit-tested; vite.config.ts is not.
 */

export const DEFAULT_BASE = '/solar-system/';

/** A path (`/a/b/`) or an absolute http(s) URL (`https://cdn.example.com/a/`), always ending in `/`. */
export function normalizeBase(raw: string | undefined): string {
    const value = raw?.trim() ?? '';
    if (value === '') {
        return DEFAULT_BASE;
    }
    if (/^https?:\/\//i.test(value)) {
        const url = new URL(value);
        if (url.search !== '' || url.hash !== '') {
            throw new Error(`VITE_BASE must not carry a query or fragment: ${value}`);
        }
        return url.href.endsWith('/') ? url.href : `${url.href}/`;
    }
    // A typo in a path would otherwise ship as a build that 404s every asset, so be strict.
    if (!/^[A-Za-z0-9._~/-]+$/.test(value)) {
        throw new Error(`VITE_BASE must be a URL path such as /solar-system-staging/, got: ${value}`);
    }
    const segments = value.split('/').filter((segment) => segment !== '');
    if (segments.some((segment) => segment === '.' || segment === '..')) {
        throw new Error(`VITE_BASE must not contain "." or ".." segments: ${value}`);
    }
    return segments.length === 0 ? '/' : `/${segments.join('/')}/`;
}
