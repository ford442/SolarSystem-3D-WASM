import { describe, expect, it, vi } from 'vitest';
import type { FatalPanelOptions } from './fatalOverlay';
import { describeFailure, installGlobalErrorHandling, isIgnorableError } from './globalErrors';

type Listener = (event: unknown) => void;

function setup() {
    const listeners = new Map<string, Listener>();
    const target = {
        addEventListener: (name: string, listener: Listener) => listeners.set(name, listener),
    } as unknown as Pick<Window, 'addEventListener'>;
    const panels: FatalPanelOptions[] = [];
    const stopped = vi.fn();
    const handling = installGlobalErrorHandling({
        target,
        show: (options) => panels.push(options),
        reloadUrl: () => 'https://example.test/?planet=earth',
        onRuntimeStopped: stopped,
        log: () => {},
    });
    const fire = (name: string, event: unknown) => listeners.get(name)?.(event);
    return { handling, panels, stopped, fire };
}

describe('describeFailure', () => {
    it('recognises the Wasm runtime and out-of-memory', () => {
        expect(describeFailure(new WebAssembly.RuntimeError('Aborted(native code called abort())')).wasm).toBe(true);
        expect(describeFailure('Aborted(OOM)')).toMatchObject({ wasm: true, outOfMemory: true });
        expect(describeFailure(new RangeError('Array buffer allocation failed')).outOfMemory).toBe(true);
        expect(describeFailure(new TypeError('x is undefined'))).toMatchObject({ wasm: false, outOfMemory: false });
        expect(describeFailure({ code: 7 }).message).toBe('{"code":7}');
    });
});

describe('isIgnorableError', () => {
    it('ignores cross-origin script errors and the ResizeObserver notice only', () => {
        expect(isIgnorableError('Script error.', null)).toBe(true);
        expect(isIgnorableError('ResizeObserver loop completed with undelivered notifications.', null)).toBe(true);
        expect(isIgnorableError('Script error.', new Error('real'))).toBe(false);
        expect(isIgnorableError('Uncaught TypeError: boom', new TypeError('boom'))).toBe(false);
    });
});

describe('installGlobalErrorHandling', () => {
    it('shows a fatal panel with only Reload when the runtime aborts, once', () => {
        const { handling, panels, stopped, fire } = setup();
        handling.onAbort('native code called abort()');
        // Emscripten then throws a RuntimeError from the frame callback; it must not stack a second panel.
        fire('error', {
            message: 'RuntimeError: Aborted(native code called abort())',
            error: new WebAssembly.RuntimeError('Aborted(x)'),
        });
        fire('error', { message: 'later', error: new Error('later') });

        expect(handling.stopped).toBe(true);
        expect(stopped).toHaveBeenCalledTimes(1);
        expect(panels).toHaveLength(1);
        expect(panels[0]).toMatchObject({ title: 'The simulation stopped' });
        expect(panels[0].dismissible).toBeUndefined();
        expect(panels[0].reloadUrl?.()).toBe('https://example.test/?planet=earth');
    });

    it('leaves an abort during start-up to the start-up panel', () => {
        const listeners = new Map<string, (event: unknown) => void>();
        const panels: FatalPanelOptions[] = [];
        let started = false;
        const handling = installGlobalErrorHandling({
            target: {
                addEventListener: (name: string, listener: (event: unknown) => void) => listeners.set(name, listener),
            },
            show: (options) => panels.push(options),
            reloadUrl: () => '',
            started: () => started,
            log: () => {},
        });
        handling.onAbort('both async and sync fetching of the wasm failed');
        expect(panels).toEqual([]);
        expect(handling.stopped).toBe(false);
        started = true;
        handling.onAbort('OOM');
        expect(panels.map((panel) => panel.title)).toEqual(['Out of memory']);
    });

    it('names out-of-memory and suggests a lower preset', () => {
        const { handling, panels } = setup();
        handling.onAbort('OOM');
        expect(panels[0].title).toBe('Out of memory');
        expect(panels[0].hints?.join(' ')).toMatch(/Low quality preset/);
    });

    it('keeps a page-side allocation failure dismissible', () => {
        const { handling, panels, fire } = setup();
        fire('unhandledrejection', { reason: new RangeError('Array buffer allocation failed') });
        expect(handling.stopped).toBe(false);
        expect(panels[0].dismissible).toBe(true);
        expect(panels[0].hints?.join(' ')).toMatch(/Low quality preset/);
    });

    it('treats a Wasm trap that reaches window.onerror as an abort', () => {
        const { handling, panels, fire } = setup();
        fire('error', { message: 'RuntimeError: unreachable', error: new WebAssembly.RuntimeError('unreachable') });
        expect(handling.stopped).toBe(true);
        expect(panels[0].title).toBe('The simulation stopped');
    });

    it('shows a dismissible panel for an uncaught page error or rejection', () => {
        const { handling, panels, fire } = setup();
        fire('error', { message: 'Uncaught TypeError: boom', error: new TypeError('boom') });
        fire('unhandledrejection', { reason: new Error('fetch went wrong') });
        expect(handling.stopped).toBe(false);
        expect(panels.map((panel) => [panel.title, panel.dismissible])).toEqual([
            ['Something went wrong', true],
            ['Something went wrong', true],
        ]);
        expect(panels[1].message).toContain('fetch went wrong');
    });

    it('stays quiet for errors that are not the page’s', () => {
        const { panels, fire } = setup();
        fire('error', { message: 'Script error.', error: null });
        fire('error', { message: 'ResizeObserver loop limit exceeded', error: null });
        expect(panels).toEqual([]);
    });
});
