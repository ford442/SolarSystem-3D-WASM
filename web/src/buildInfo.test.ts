import { describe, expect, it } from 'vitest';

import { formatBuildLine, readBuildInfo } from './buildInfo';

const SHA = '13315b4c47c85499007afd076b561e6a13892909';

describe('readBuildInfo', () => {
    it('reads the baked-in commit, time and base', () => {
        expect(
            readBuildInfo({
                VITE_BUILD_SHA: SHA,
                VITE_BUILD_TIME: '2026-12-07T10:00:00.000Z',
                BASE_URL: '/solar-system/',
            }),
        ).toEqual({ sha: SHA, time: '2026-12-07T10:00:00.000Z', base: '/solar-system/' });
    });

    it('says "dev" rather than inventing a commit when nothing was baked in', () => {
        expect(readBuildInfo({ BASE_URL: '/solar-system/' })).toEqual({ sha: 'dev', time: '', base: '/solar-system/' });
        expect(readBuildInfo({ VITE_BUILD_SHA: '  ', BASE_URL: '/' }).sha).toBe('dev');
    });
});

describe('formatBuildLine', () => {
    it('starts with [Build] and the full SHA', () => {
        const line = formatBuildLine({ sha: SHA, time: '2026-12-07T10:00:00.000Z', base: '/solar-system-staging/' });
        expect(line).toBe(`[Build] ${SHA} built 2026-12-07T10:00:00.000Z base=/solar-system-staging/`);
        expect(line.startsWith(`[Build] ${SHA}`)).toBe(true);
    });

    it('omits the time when there is none', () => {
        expect(formatBuildLine({ sha: 'dev', time: '', base: '/solar-system/' })).toBe(
            '[Build] dev base=/solar-system/',
        );
    });
});
