/**
 * Errors that happen after start-up. Start-up failures and an unrecoverable context loss already
 * have their own fatal panels (bootstrap.ts, contextLoss.ts); this file covers everything later:
 *
 * - a Wasm abort (Module.onAbort): out of memory (std::bad_alloc), a failed check, a trap. The
 *   main loop is dead, so the canvas would freeze on its last frame. Fatal: only Reload is offered.
 * - an uncaught error or unhandled promise rejection in page code. The simulation may well still be
 *   running, so the panel says what broke and offers Continue as well as Reload.
 *
 * Cross-origin "Script error." events (extensions, injected scripts) and the benign ResizeObserver
 * loop notice are ignored: neither comes from this page, and neither breaks it.
 *
 * Pure logic with injected `target`/`show`, so it is unit-tested without a browser.
 */
import type { FatalPanelOptions } from './fatalOverlay';

export interface FailureDescription {
    message: string;
    /** From the Wasm runtime: an abort, a trap, or the RuntimeError an abort throws afterwards. */
    wasm: boolean;
    outOfMemory: boolean;
}

const OOM = /out of memory|\bOOM\b|Cannot enlarge memory|bad_alloc|could not allocate|Array buffer allocation failed/i;

export function describeFailure(reason: unknown): FailureDescription {
    let message: string;
    if (reason instanceof Error) {
        message = reason.message || reason.name;
    } else if (typeof reason === 'string') {
        message = reason;
    } else {
        try {
            // undefined for undefined, a function or a symbol, whatever the typings say.
            const json = JSON.stringify(reason) as string | undefined;
            message = json ?? String(reason);
        } catch {
            message = String(reason);
        }
    }
    const runtimeError =
        typeof WebAssembly !== 'undefined' &&
        typeof WebAssembly.RuntimeError === 'function' &&
        reason instanceof WebAssembly.RuntimeError;
    const wasm = runtimeError || /^(RuntimeError: )?Aborted\(/.test(message) || /^RuntimeError\b/.test(message);
    return { message, wasm, outOfMemory: OOM.test(message) };
}

/** Errors that are not this page's to report. */
export function isIgnorableError(message: string, error: unknown): boolean {
    if (/^ResizeObserver loop (limit exceeded|completed with undelivered notifications)/.test(message)) {
        return true;
    }
    // A cross-origin script's error reaches the page with its details stripped.
    return (error === null || error === undefined) && /^(Uncaught )?Script error\.?$/.test(message.trim());
}

export type ShowPanel = (options: FatalPanelOptions) => void;

export interface GlobalErrorOptions {
    target: Pick<Window, 'addEventListener'>;
    show: ShowPanel;
    /** The view to reload into (the "Copy view link" URL), as for a lost context. */
    reloadUrl: () => string;
    /** Called once when the runtime aborts (stop music, timers). */
    onRuntimeStopped?: () => void;
    /**
     * False until the module's start-up promise has resolved. An abort before then also rejects that
     * promise, and bootstrap.ts's "failed to start" panel reports it, so onAbort leaves it alone.
     */
    started?: () => boolean;
    log?: (message: string, detail?: unknown) => void;
}

export interface GlobalErrorHandling {
    /** For Module.onAbort: Emscripten calls it with the abort reason before it throws. */
    onAbort: (what: unknown) => void;
    /** True once the Wasm runtime is gone. */
    readonly stopped: boolean;
}

const MEMORY_HINTS = [
    'Close other tabs or apps to free memory, then reload.',
    'Choose the Low quality preset in Settings after reloading: it uses less memory.',
];
const GENERIC_HINTS = ['Reload to start again from the view you had.'];

function truncate(text: string, max = 300): string {
    return text.length > max ? `${text.slice(0, max - 1)}…` : text;
}

export function installGlobalErrorHandling(options: GlobalErrorOptions): GlobalErrorHandling {
    const log = options.log ?? ((message: string, detail?: unknown) => console.error(message, detail));
    let stopped = false;

    const runtimeStopped = (failure: FailureDescription): void => {
        if (stopped) {
            return;
        }
        stopped = true;
        log('[Fatal] the simulation stopped:', failure.message);
        try {
            options.onRuntimeStopped?.();
        } catch (error) {
            log('[Fatal] cleanup after the abort failed:', error);
        }
        options.show({
            title: failure.outOfMemory ? 'Out of memory' : 'The simulation stopped',
            message: failure.outOfMemory
                ? 'The 3D engine ran out of memory and had to stop.'
                : `The 3D engine hit an error it cannot recover from: ${truncate(failure.message)}`,
            hints: failure.outOfMemory ? MEMORY_HINTS : GENERIC_HINTS,
            reloadUrl: options.reloadUrl,
        });
    };

    const pageError = (reason: unknown): void => {
        const failure = describeFailure(reason);
        // Only the runtime's own failure is terminal: a page-side RangeError for a large ArrayBuffer
        // is out of memory too, but the simulation may still be running.
        if (failure.wasm) {
            runtimeStopped(failure);
            return;
        }
        if (stopped) {
            return; // the abort panel already says the page has to reload
        }
        options.show({
            title: 'Something went wrong',
            message: `Part of the page failed: ${truncate(failure.message)}`,
            hints: failure.outOfMemory
                ? ['Continue may work.', ...MEMORY_HINTS]
                : ['Continue may work; reload if controls stop responding.'],
            reloadUrl: options.reloadUrl,
            dismissible: true,
        });
    };

    options.target.addEventListener('error', (event: ErrorEvent) => {
        // Resource load errors do not bubble to window; this is a script error.
        if (isIgnorableError(event.message, event.error)) {
            return;
        }
        pageError(event.error ?? event.message);
    });
    options.target.addEventListener('unhandledrejection', (event: PromiseRejectionEvent) => {
        pageError(event.reason);
    });

    return {
        onAbort: (what: unknown) => {
            if (options.started && !options.started()) {
                return;
            }
            const failure = describeFailure(what);
            runtimeStopped({ ...failure, wasm: true });
        },
        get stopped() {
            return stopped;
        },
    };
}
