import { describe, expect, it } from 'vitest';

import { DEFAULT_BASE, normalizeBase } from './buildBase';

describe('normalizeBase', () => {
    it('defaults to the production path when unset or blank', () => {
        expect(normalizeBase(undefined)).toBe(DEFAULT_BASE);
        expect(normalizeBase('')).toBe(DEFAULT_BASE);
        expect(normalizeBase('   ')).toBe(DEFAULT_BASE);
        expect(DEFAULT_BASE).toBe('/solar-system/');
    });

    it('adds the leading and trailing slash', () => {
        expect(normalizeBase('solar-system-staging')).toBe('/solar-system-staging/');
        expect(normalizeBase('/solar-system-staging')).toBe('/solar-system-staging/');
        expect(normalizeBase('/solar-system-staging/')).toBe('/solar-system-staging/');
    });

    it('collapses repeated slashes and keeps nested paths', () => {
        expect(normalizeBase('//a///b//')).toBe('/a/b/');
        expect(normalizeBase('/releases/2026.12.0/')).toBe('/releases/2026.12.0/');
    });

    it('accepts the site root', () => {
        expect(normalizeBase('/')).toBe('/');
    });

    it('accepts an absolute URL and terminates it with a slash', () => {
        expect(normalizeBase('https://cdn.example.com/solar-system')).toBe('https://cdn.example.com/solar-system/');
        expect(normalizeBase('https://cdn.example.com/a/')).toBe('https://cdn.example.com/a/');
    });

    it('rejects a base that would 404 every asset', () => {
        expect(() => normalizeBase('/solar system/')).toThrow(/URL path/);
        expect(() => normalizeBase('/a/../b/')).toThrow(/segments/);
        expect(() => normalizeBase('/a/./b/')).toThrow(/segments/);
        expect(() => normalizeBase('https://cdn.example.com/a/?x=1')).toThrow(/query/);
    });
});
