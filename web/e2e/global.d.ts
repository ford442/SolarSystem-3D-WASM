export {};

declare global {
    interface Window {
        setCameraPose?: (x: number, y: number, z: number, yaw: number, pitch: number) => void;
        setQualityPreset?: (preset: 0 | 1 | 2) => void;
        getQualityPreset?: () => 0 | 1 | 2;
        /** bootstrap.ts under ?crashtest=1: abort the Wasm runtime (fatalErrors.spec.ts). */
        __solarSystemCrashTest?: { abort: () => void };
        /** perfHud.ts under ?perf=1: the last parsed GetFrameStatsJson. */
        __solarSystemPerf?: {
            latest: () => {
                frameMs: number;
                worstFrameMs: number;
                frames: number;
                slowFrames: number;
                gpu: Record<string, number> | null;
                gpuSupported: boolean;
                jobs: { workers: number; queued: number; inFlight: number; completed: number };
                uploads: { bytes: number; pending: number };
            } | null;
            wasmMemoryBytes?: () => number;
        };
    }
}
