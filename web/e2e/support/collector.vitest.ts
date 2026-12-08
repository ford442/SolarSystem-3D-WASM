import { EventEmitter } from 'node:events';
import { describe, expect, it } from 'vitest';
import { attachCollector } from './collector';

// The collector is what makes the browser suite strict, so it has to fail when it should. A fake page
// stands in for Playwright's: it only needs `on`, and requests/responses are plain objects.
function fakePage() {
    const emitter = new EventEmitter();
    const page = { on: (event: string, handler: (...args: unknown[]) => void) => emitter.on(event, handler) };
    return { page: page as never, emit: (event: string, payload: unknown) => emitter.emit(event, payload) };
}

const request = (url: string, resourceType = 'fetch', failure?: string) => ({
    method: () => 'GET',
    url: () => url,
    resourceType: () => resourceType,
    failure: () => (failure ? { errorText: failure } : null),
});
const response = (url: string, status: number, contentType: string, resourceType = 'fetch') => ({
    status: () => status,
    url: () => url,
    headers: () => ({ 'content-type': contentType }),
    request: () => request(url, resourceType),
});
const message = (type: string, text: string, url = '') => ({
    type: () => type,
    text: () => text,
    location: () => ({ url }),
});

describe('strict collector', () => {
    it('is silent for a clean run', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        emit('console', message('log', '[Quality] Active tier'));
        emit('console', message('log', '[Audio] Now playing: Stellardrone - Mars.mp3'));
        emit('console', message('warning', 'a warning is reported, not failed on'));
        emit('response', response('http://x/solar-system/resource/models/sphere.obj', 200, 'text/plain'));
        emit('response', response('http://x/solar-system/', 200, 'text/html', 'document'));
        expect(collector.findings()).toEqual([]);
        expect(collector.warnings()).toHaveLength(1);
    });

    it('fails on a deliberately thrown page error', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        emit('pageerror', new Error('boom'));
        expect(collector.findings().map((f) => f.kind)).toEqual(['page-error']);
    });

    it('fails on console.error and failed requests', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        emit('console', message('error', 'Failed to initialize SolarSystem WASM'));
        emit('requestfailed', request('http://x/SolarSystem.wasm', 'fetch', 'net::ERR_FAILED'));
        expect(collector.findings().map((f) => f.kind)).toEqual(['console-error', 'request-failed']);
    });

    it('fails on a removed asset: a 404, and an HTML page answering a file request with 200', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        emit('response', response('http://x/resource/models/phobos.obj', 404, 'text/plain'));
        emit(
            'response',
            response('http://x/resource/textures_low/Star_Spectrum_Low.dds', 200, 'text/html; charset=utf-8', 'xhr'),
        );
        expect(collector.findings().map((f) => f.kind)).toEqual(['http-status', 'html-for-asset']);
    });

    it('fails on a fallback-texture line whatever its console level', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        for (const text of [
            '[Texture] Created 4x4 fallback texture',
            '[Audio] Missing track (skipped): x',
            'foo not a DDS file',
        ]) {
            emit('console', message('log', text));
        }
        expect(collector.findings().map((f) => f.kind)).toEqual(['asset-fallback', 'asset-fallback', 'asset-fallback']);
    });

    it('lets a test claim an exception, but only with a reason, and only if it really happens', () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        expect(() => collector.expect(/x/, '  ')).toThrow(/reason/);
        collector.expect(/WebGL2/, 'the init script removes WebGL 2', 'console-error');
        emit('console', message('error', '[WebGL] Failed to create a WebGL2 context'));
        expect(collector.findings()).toEqual([]);
        // The same message under another kind is still a finding, and a never-seen exception is one too.
        const second = fakePage();
        const other = attachCollector(second.page);
        other.expect(/WebGL2/, 'claimed but never provoked', 'console-error');
        expect(other.findings()[0]?.text).toContain('expected but never seen');
    });

    it("names the URL on Chromium's anonymous 'Failed to load resource' error", () => {
        const { page, emit } = fakePage();
        const collector = attachCollector(page);
        emit(
            'console',
            message('error', 'Failed to load resource: the server responded with a status of 404', 'http://h/a.json'),
        );
        expect(collector.findings().map((finding) => finding.text)).toEqual([
            'Failed to load resource: the server responded with a status of 404 (http://h/a.json)',
        ]);
    });
});
