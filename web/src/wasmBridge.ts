import type {
    OrbitScaleMode,
    PlanetIndex,
    QualityPreset,
    SettingsChangeField,
    ShadowQuality,
    SolarSystemModule,
} from './SolarSystem.js';
import type { NextConjunction } from './conjunction.js';
import {
    parseFlightPlanJson,
    parseFlightPresetsJson,
    parseFlightStateJson,
    parsePorkchopJson,
    type FlightPlanReport,
    type FlightPreset,
    type FlightState,
    type PorkchopGrid,
    type PorkchopRequest,
} from './flight.js';
import { parseObserveStateJson, type ObserveState } from './observe.js';
import { parseNeoFlybyJson, type NeoFlyby } from './skyCatalog.js';
import { parseSkyEventJson, type NextSkyEvent } from './skyEvents.js';
import { parseSpaceWeatherJson, type SpaceWeatherState } from './spaceWeather.js';
import { createCachedCwrapExports } from './wasmBridge.exports.js';
import { clearWasmCallback, emitWasmCallback, registerWasmCallbacks } from './wasmCallbacks.js';

/**
 * Planet index conventions (FocusPlanet / GetFocusedPlanetIndex): the focus index of every
 * body is generated into ./generated/planetIds.ts (PLANET_IDS) from resource/systems/sol.catalog.json and
 * matches OrbitLayout::Body — Sun=0 … Vesta=11 are frozen, then Eris … 1P/Halley.
 * GetNearestPlanetIndex returns 1–MAX_PLANET_INDEX for the nearest loaded planet, or -1 when
 * unknown (C++ adds +1 offset via GetNearestPlanetIndexForJs).
 */
export type { PlanetIndex, QualityPreset, SettingsChangeField, ShadowQuality, OrbitScaleMode };
export type { NextConjunction };
export type { NextSkyEvent };
export type { ObserveState };

export interface MissionInfo {
    id: string;
    name: string;
    index: number;
}

export interface FocusedMission {
    valid: boolean;
    id: string;
    index: number;
    x: number;
    y: number;
    z: number;
}

const INVALID_FOCUSED_MISSION: FocusedMission = {
    valid: false,
    id: '',
    index: -1,
    x: 0,
    y: 0,
    z: 0,
};

function parseMissionCatalogJson(json: string): MissionInfo[] {
    try {
        const raw = JSON.parse(json) as unknown;
        if (!Array.isArray(raw)) {
            return [];
        }
        const out: MissionInfo[] = [];
        for (const entry of raw) {
            if (typeof entry !== 'object' || entry === null) {
                continue;
            }
            const record = entry as Record<string, unknown>;
            const id = typeof record.id === 'string' ? record.id : '';
            const name = typeof record.name === 'string' ? record.name : id;
            const index = typeof record.index === 'number' && Number.isInteger(record.index) ? record.index : -1;
            if (!id || index < 0) {
                continue;
            }
            out.push({ id, name, index });
        }
        return out;
    } catch {
        return [];
    }
}

function parseFocusedMissionJson(json: string): FocusedMission {
    try {
        const raw = JSON.parse(json) as unknown;
        if (typeof raw !== 'object' || raw === null) {
            return INVALID_FOCUSED_MISSION;
        }
        const record = raw as Record<string, unknown>;
        if (record.valid !== true || typeof record.id !== 'string') {
            return INVALID_FOCUSED_MISSION;
        }
        return {
            valid: true,
            id: record.id,
            index: typeof record.index === 'number' ? record.index : -1,
            x: typeof record.x === 'number' ? record.x : 0,
            y: typeof record.y === 'number' ? record.y : 0,
            z: typeof record.z === 'number' ? record.z : 0,
        };
    } catch {
        return INVALID_FOCUSED_MISSION;
    }
}

/** A row of the body catalog (GetBodyCatalogJson): the Sun is index 0, then every catalog body. */
export interface BodyCatalogEntry {
    index: number;
    id: string;
    name: string;
    parent: string | null;
    kind: 'star' | 'planet' | 'dwarf-planet' | 'satellite' | 'comet';
    radiusKm: number;
}

/**
 * Where everything is at the current date and scale (GetSceneStateJson): heliocentric scene
 * positions in double, drawn radii, indexed by catalog index and mission index. A moon whose
 * system has not loaded yet is null.
 */
export interface SceneStateSnapshot {
    jd: number;
    scale: OrbitScaleMode;
    bodies: ([number, number, number, number] | null)[];
    missions: ([number, number, number] | null)[];
    /** The flight planner's craft (timeline focus `flight`); absent or null without a flight. */
    flight?: [number, number, number] | null;
}

const EMPTY_SCENE_STATE: SceneStateSnapshot = { jd: 0, scale: 0, bodies: [], missions: [] };

/** A body's drawn surface along a direction from its centre (GetSurfaceJson). */
export interface SurfacePoint {
    /** Centre to surface, scene units. */
    radius: number;
    /** Outward unit normal of the facet there (the direction itself before the body loads). */
    normal: [number, number, number];
}

function parseBodyCatalogJson(json: string): BodyCatalogEntry[] {
    try {
        const raw = JSON.parse(json) as unknown;
        return Array.isArray(raw)
            ? raw.filter(
                  (entry): entry is BodyCatalogEntry =>
                      typeof entry === 'object' &&
                      entry !== null &&
                      typeof (entry as BodyCatalogEntry).id === 'string' &&
                      Number.isInteger((entry as BodyCatalogEntry).index),
              )
            : [];
    } catch {
        return [];
    }
}

function parseSceneStateJson(json: string): SceneStateSnapshot {
    // Read every frame of a timeline: C++ writes it, so trust the shape and skip a deep check.
    try {
        const raw = JSON.parse(json) as SceneStateSnapshot;
        return Array.isArray(raw.bodies) && Array.isArray(raw.missions) ? raw : EMPTY_SCENE_STATE;
    } catch {
        return EMPTY_SCENE_STATE;
    }
}

function parseSurfaceJson(json: string): SurfacePoint {
    try {
        const raw = JSON.parse(json) as SurfacePoint;
        return typeof raw.radius === 'number' && Array.isArray(raw.normal) ? raw : { radius: 0, normal: [0, 1, 0] };
    } catch {
        return { radius: 0, normal: [0, 1, 0] };
    }
}

/** Map quality preset + shadows toggle to C++ shadow quality (0=off, 1–3 = low…full). */
export function shadowQualityForPreset(preset: QualityPreset, shadowsEnabled: boolean): ShadowQuality {
    return shadowsEnabled ? ((preset + 1) as ShadowQuality) : 0;
}

export interface CameraPose {
    x: number;
    y: number;
    z: number;
    yaw: number;
    pitch: number;
}

/** Typed façade over all EMSCRIPTEN_KEEPALIVE cwrap exports. */
export interface SolarSystemRuntime {
    readonly heapF32: Float32Array;

    setCameraPose(x: number, y: number, z: number, yaw: number, pitch: number): void;
    getCameraPose(): CameraPose;
    setQualityPreset(preset: QualityPreset): void;
    getQualityPreset(): QualityPreset;
    setTimeScale(scale: number): void;
    getTimeScale(): number;
    setPaused(paused: boolean): void;
    getPaused(): boolean;
    setSimulationEpoch(julianDate: number): void;
    getSimulationEpoch(): number;
    setShadowQuality(quality: ShadowQuality): void;
    getShadowQuality(): ShadowQuality;
    setTouchMovement(forward: number, right: number, vertical: number): void;
    addTouchLook(deltaX: number, deltaY: number): void;
    addTouchZoom(delta: number): void;
    isMobileWeb(): boolean;
    focusPlanet(index: PlanetIndex): void;
    /**
     * Jump to a star system from systems/index.json (fade out, swap, fade in; see
     * Module['onSystemChanged']). `focusIndex` picks the landing body, -1 the Earth-like
     * planet. False for an id with no catalog.
     */
    loadStarSystem(id: string, focusIndex?: number): boolean;
    /** The active system's id ("sol" unless a jump has happened). */
    getActiveSystemId(): string;
    /** True between a jump's start and the end of its fade-in. */
    isSystemJumpActive(): boolean;
    setOrbitScaleMode(mode: OrbitScaleMode): void;
    getOrbitScaleMode(): OrbitScaleMode;
    /** 1–15 nearest loaded planet, or -1. See planet index note above. */
    getNearestPlanetIndex(): number;
    getFocusedPlanetIndex(): number;
    getPlanetSceneDistance(index: PlanetIndex): number;
    getNextConjunction(): NextConjunction;
    /** Next event of any kind — conjunction, eclipse, transit or shadow transit. */
    getNextSkyEvent(): NextSkyEvent;
    /** Observe mode: camera on Earth at a lat/lon looking at the sky (see observe.ts). */
    setObserveMode(enabled: boolean): void;
    getObserveMode(): boolean;
    setObserverSite(latDeg: number, lonDeg: number, altM?: number): void;
    /** Azimuth from north through east, elevation above the horizon, degrees. */
    setObserveView(azimuthDeg: number, elevationDeg: number): void;
    setObserveFov(fovDeg: number): void;
    /** Simulated seconds per wall second while running (1 = real time). */
    setObserveTimeRate(rate: number): void;
    /** Constellation stick figures over the star field. */
    setObserveConstellations(visible: boolean): void;
    getObserveState(): ObserveState;
    // Flight planner (flight.ts, flightPlanner.ts; docs/ARCHITECTURE.md §14).
    /** C3 / arrival v∞ grid, departure date × time of flight (tiles run as jobs in C++). */
    computePorkchop(request: PorkchopRequest): PorkchopGrid | null;
    /** Plan a direct transfer and put the craft on it; false outside Sol or without a solution. */
    planTransfer(from: number, to: number, departureJd: number, tofDays: number): boolean;
    /** Plan a real mission from its encounter dates ("voyager2", "cassini", "new-horizons"). */
    planFlightPreset(id: string): boolean;
    clearFlight(): void;
    /** The chase camera behind the craft (stops mission follow). */
    setFlightChase(enabled: boolean): void;
    getFlightPlan(): FlightPlanReport;
    getFlightState(): FlightState;
    getFlightPresets(): FlightPreset[];
    focusMission(index: number): void;
    getFocusedMissionIndex(): number;
    getMissionCount(): number;
    getMissionCatalog(): MissionInfo[];
    getFocusedMission(): FocusedMission;
    setOrbitLines(enabled: boolean): void;
    getOrbitLines(): boolean;
    setMagneticFields(enabled: boolean): void;
    getMagneticFields(): boolean;
    setMagneticFieldMode(enabled: boolean): void;
    getMagneticFieldMode(): boolean;
    /** The solar-wind particles (space weather, ARCHITECTURE §13); the auroras draw either way. */
    setSolarWind(enabled: boolean): void;
    getSolarWind(): boolean;
    /** < 0: Kp from the wind; 0–9 holds every auroral oval at that Kp. */
    setKpOverride(kp: number): void;
    getKpOverride(): number;
    /** An Earth-directed CME leaving the Sun now (turns the wind on). */
    launchCmeNow(): void;
    /** Play catalog event `index` from its launch, slowed so the pulse is seen; false if out of range. */
    playSpaceWeatherEvent(index: number): boolean;
    /** Set the date to an ISO-8601 UTC instant (`&cme=`) with the wind on; false if it does not parse. */
    jumpToSpaceWeatherDate(isoUtc: string): boolean;
    getSpaceWeather(): SpaceWeatherState;
    /**
     * The real sky (ARCHITECTURE §15). A click at backing-store pixel (x, y), origin top-left:
     * the card comes back through onSkyObjectPicked a frame or two later.
     */
    pickSkyObject(x: number, y: number): void;
    clearSkySelection(): void;
    /** -1 auto (on outside Sol), 0 off, 1 on. */
    setRealStarField(mode: number): void;
    getRealStarField(): number;
    setRealSmallBodies(enabled: boolean): void;
    getRealSmallBodies(): boolean;
    /** What is resident and drawn ({"smallBodies":…,"stars":…,"lastPick":…}). */
    getSkyCatalogJson(): string;
    getNextNeoFlyby(): NeoFlyby;
    setXrSessionActive(active: boolean): void;
    setXrBaseLayerFramebuffer(framebuffer: number): void;
    /**
     * Give an externally created WebGLFramebuffer (the XRWebGLLayer's) a name in
     * Emscripten's GL table so C++ can bind it. Returns 0 when that is not possible.
     */
    registerXrFramebuffer(framebuffer: WebGLFramebuffer | null): number;
    setXrEyeCount(count: number): void;
    setXrEyeViewport(eye: number, x: number, y: number, width: number, height: number): void;
    getXrMatrixScratchPtr(): number;
    commitXrEyeMatrices(eye: number): void;
    runXrFrame(): void;
    getCameraPosition(): { x: number; y: number; z: number };
    getCameraYaw(): number;
    getCameraPitch(): number;
    setXrControllerRay(
        hand: number,
        ox: number,
        oy: number,
        oz: number,
        dx: number,
        dy: number,
        dz: number,
        visible: boolean,
    ): void;
    /** Roll about the view direction, degrees (timelines only; 0 restores the level camera). */
    setCameraRoll(rollDeg: number): void;
    getCameraRoll(): number;
    /** Vertical field of view, degrees, clamped to the fly camera's 1–45. */
    setCameraFov(fovDeg: number): void;
    getCameraFov(): number;
    /** Move the date as the clock would (spins turn with it), without a settings notification. */
    advanceSimulationTo(julianDate: number): void;
    getBodyCatalog(): BodyCatalogEntry[];
    getSceneState(): SceneStateSnapshot;
    /** A body's drawn surface along a world direction: the facet once loaded, its sphere before. */
    getSurface(bodyIndex: number, dx: number, dy: number, dz: number): SurfacePoint;
    /** Start downloading the system a body belongs to, without moving the camera. */
    preloadBodySystem(bodyIndex: number): void;
    getPendingAssetCount(): number;
    /** Text overlays: bit 0 hints, bit 1 planet/star distances, bit 2 moon distances, bit 3 staging labels. */
    setHudOverlays(mask: number): void;
    getHudOverlays(): number;
    /** Stop the browser main loop and draw only on stepCaptureFrame, at width × height (0 = canvas). */
    beginCapture(width: number, height: number): boolean;
    stepCaptureFrame(deltaSeconds: number): void;
    endCapture(): void;
    /** The last frame's profile as JSON (core/FrameProfile.h); perfHud.ts parses it. */
    getFrameStatsJson(): string;
    /** GPU stage timers, when the context has EXT_disjoint_timer_query_webgl2. */
    setGpuTimersEnabled(enabled: boolean): void;
    /**
     * Rebuild every GPU resource after webglcontextrestored (ARCHITECTURE §7.8); false when the
     * scene cannot draw again. bootstrap.ts calls the export directly, as the loss can come
     * before this runtime exists; this is the same call for the console.
     */
    restoreGpuContext(): boolean;
    /** Files the live shader programs were built from (MEMFS paths); dev reload only. */
    getShaderSourceFiles(): string[];
    /** Rebuild the programs whose files changed in MEMFS; returns how many. Dev reload only. */
    reloadChangedShaders(): number;
    /** Abort the Wasm runtime on purpose (`?crashtest=1`, e2e/fatalErrors.spec.ts). Throws the abort's RuntimeError. */
    debugAbort(): void;
}

let activeRuntime: SolarSystemRuntime | null = null;

export function getSolarSystemRuntime(): SolarSystemRuntime | null {
    return activeRuntime;
}

export function createSolarSystemRuntime(instance: SolarSystemModule): SolarSystemRuntime {
    const exports = createCachedCwrapExports(instance.cwrap);

    const runtime: SolarSystemRuntime = {
        heapF32: instance.HEAPF32,

        setCameraPose: exports.setCameraPose,
        // Heliocentric, in double, the frame setCameraPose takes. getCameraPosition below is
        // the render frame (relative to the render origin) that WebXR composes eye views in.
        getCameraPose: () => ({
            x: exports.getCameraHeliocentricX(),
            y: exports.getCameraHeliocentricY(),
            z: exports.getCameraHeliocentricZ(),
            yaw: exports.getCameraYaw(),
            pitch: exports.getCameraPitch(),
        }),
        setQualityPreset: (preset) => exports.setQualityPreset(preset),
        getQualityPreset: () => exports.getQualityPreset() as QualityPreset,
        setTimeScale: exports.setTimeScale,
        getTimeScale: exports.getTimeScale,
        setPaused: (paused) => exports.setPaused(paused ? 1 : 0),
        getPaused: () => exports.getPaused() !== 0,
        setSimulationEpoch: exports.setSimulationEpoch,
        getSimulationEpoch: exports.getSimulationEpoch,
        setShadowQuality: (quality) => exports.setShadowQuality(quality),
        getShadowQuality: () => exports.getShadowQuality() as ShadowQuality,
        setTouchMovement: exports.setTouchMovement,
        addTouchLook: exports.addTouchLook,
        addTouchZoom: exports.addTouchZoom,
        isMobileWeb: () => exports.isMobileWeb() !== 0,
        focusPlanet: (index) => exports.focusPlanet(index),
        loadStarSystem: (id, focusIndex = -1) => exports.loadStarSystem(id, focusIndex) !== 0,
        getActiveSystemId: () => exports.getActiveSystemId(),
        isSystemJumpActive: () => exports.isSystemJumpActive() !== 0,
        setOrbitScaleMode: (mode) => {
            exports.setOrbitScaleMode(mode);
            // Only JS ever changes the scale mode, so the event is raised here rather than in C++.
            emitWasmCallback('onSettingsChanged', 'orbitScaleMode');
        },
        getOrbitScaleMode: () => exports.getOrbitScaleMode() as OrbitScaleMode,
        getNearestPlanetIndex: exports.getNearestPlanetIndex,
        getFocusedPlanetIndex: exports.getFocusedPlanetIndex,
        getPlanetSceneDistance: (index) => exports.getPlanetSceneDistance(index),
        getNextConjunction: () => {
            const bodyA = exports.getNextConjunctionBodyA();
            const bodyB = exports.getNextConjunctionBodyB();
            const julianDate = exports.getNextConjunctionJulianDate();
            const separationDeg = exports.getNextConjunctionSeparationDeg();
            return {
                valid: bodyA >= 0 && bodyB >= 0,
                bodyA,
                bodyB,
                julianDate,
                separationDeg,
            };
        },
        getNextSkyEvent: () => parseSkyEventJson(exports.getNextSkyEventJson()),
        setObserveMode: (enabled) => exports.setObserveMode(enabled ? 1 : 0),
        getObserveMode: () => exports.getObserveMode() !== 0,
        setObserverSite: (latDeg, lonDeg, altM = 0) => exports.setObserverSite(latDeg, lonDeg, altM),
        setObserveView: (azimuthDeg, elevationDeg) => exports.setObserveView(azimuthDeg, elevationDeg),
        setObserveFov: (fovDeg) => exports.setObserveFov(fovDeg),
        setObserveTimeRate: (rate) => exports.setObserveTimeRate(rate),
        setObserveConstellations: (visible) => exports.setObserveConstellations(visible ? 1 : 0),
        getObserveState: () => parseObserveStateJson(exports.getObserveStateJson()),
        computePorkchop: (r) =>
            parsePorkchopJson(
                exports.getPorkchopJson(
                    r.from,
                    r.to,
                    r.departureStartJd,
                    r.departureSpanDays,
                    r.tofMinDays,
                    r.tofMaxDays,
                    r.departureSteps,
                    r.tofSteps,
                ),
            ),
        planTransfer: (from, to, departureJd, tofDays) => exports.planTransfer(from, to, departureJd, tofDays) !== 0,
        planFlightPreset: (id) => exports.planFlightPreset(id) !== 0,
        clearFlight: () => exports.clearFlight(),
        setFlightChase: (enabled) => exports.setFlightChase(enabled ? 1 : 0),
        getFlightPlan: () => parseFlightPlanJson(exports.getFlightPlanJson()),
        getFlightState: () => parseFlightStateJson(exports.getFlightStateJson()),
        getFlightPresets: () => parseFlightPresetsJson(exports.getFlightPresetsJson()),
        focusMission: (index) => {
            exports.focusMission(index);
            emitWasmCallback('onMissionFocused', exports.getFocusedMissionIndex());
        },
        getFocusedMissionIndex: exports.getFocusedMissionIndex,
        getMissionCount: exports.getMissionCount,
        getMissionCatalog: () => parseMissionCatalogJson(exports.getMissionCatalogJson()),
        getFrameStatsJson: () => exports.getFrameStatsJson(),
        setGpuTimersEnabled: (enabled) => {
            exports.setGpuTimersEnabled(enabled ? 1 : 0);
        },
        restoreGpuContext: () => exports.onContextRestored() !== 0,
        getFocusedMission: () => parseFocusedMissionJson(exports.getFocusedMissionJson()),
        setOrbitLines: (enabled) => exports.setOrbitLines(enabled ? 1 : 0),
        getOrbitLines: () => exports.getOrbitLines() !== 0,
        setMagneticFields: (enabled) => exports.setMagneticFields(enabled ? 1 : 0),
        getMagneticFields: () => exports.getMagneticFields() !== 0,
        setMagneticFieldMode: (enabled) => exports.setMagneticFieldMode(enabled ? 1 : 0),
        getMagneticFieldMode: () => exports.getMagneticFieldMode() !== 0,
        setSolarWind: (enabled) => exports.setSolarWind(enabled ? 1 : 0),
        getSolarWind: () => exports.getSolarWind() !== 0,
        setKpOverride: (kp) => exports.setKpOverride(kp),
        getKpOverride: () => exports.getKpOverride(),
        launchCmeNow: () => exports.launchCmeNow(),
        playSpaceWeatherEvent: (index) => exports.playSpaceWeatherEvent(index) !== 0,
        jumpToSpaceWeatherDate: (isoUtc) => exports.jumpToSpaceWeatherDate(isoUtc) !== 0,
        getSpaceWeather: () => parseSpaceWeatherJson(exports.getSpaceWeatherJson()),
        pickSkyObject: (x, y) => exports.pickSkyObject(x, y),
        clearSkySelection: () => exports.clearSkySelection(),
        setRealStarField: (mode) => exports.setRealStarField(mode),
        getRealStarField: () => exports.getRealStarField(),
        setRealSmallBodies: (enabled) => exports.setRealSmallBodies(enabled ? 1 : 0),
        getRealSmallBodies: () => exports.getRealSmallBodies() !== 0,
        getSkyCatalogJson: () => exports.getSkyCatalogJson(),
        getNextNeoFlyby: () => parseNeoFlybyJson(exports.getNextNeoFlybyJson()),
        setXrSessionActive: (active) => exports.setXrSessionActive(active ? 1 : 0),
        setXrBaseLayerFramebuffer: exports.setXrBaseLayerFramebuffer,
        registerXrFramebuffer: (framebuffer) => {
            const gl = instance.GL;
            if (!framebuffer || !gl || typeof gl.getNewId !== 'function' || !gl.framebuffers) {
                console.warn('[WebXR] Emscripten GL table unavailable; cannot name the XR framebuffer');
                return 0;
            }
            // Emscripten stamps the table index onto the object as `name`; reuse it so a
            // per-frame call does not leak a new id every frame.
            const named = framebuffer as WebGLFramebuffer & { name?: number };
            if (typeof named.name === 'number' && gl.framebuffers[named.name] === framebuffer) {
                return named.name;
            }
            const id = gl.getNewId(gl.framebuffers);
            named.name = id;
            gl.framebuffers[id] = framebuffer;
            return id;
        },
        setXrEyeCount: exports.setXrEyeCount,
        setXrEyeViewport: exports.setXrEyeViewport,
        getXrMatrixScratchPtr: exports.getXrMatrixScratch,
        commitXrEyeMatrices: exports.commitXrEyeMatrices,
        runXrFrame: exports.runXrFrame,
        getCameraPosition: () => ({
            x: exports.getCameraPositionX(),
            y: exports.getCameraPositionY(),
            z: exports.getCameraPositionZ(),
        }),
        getCameraYaw: exports.getCameraYaw,
        getCameraPitch: exports.getCameraPitch,
        setXrControllerRay: (hand, ox, oy, oz, dx, dy, dz, visible) => {
            exports.setXrControllerRay(hand, ox, oy, oz, dx, dy, dz, visible ? 1 : 0);
        },
        setCameraRoll: exports.setCameraRoll,
        getCameraRoll: exports.getCameraRoll,
        setCameraFov: exports.setCameraFov,
        getCameraFov: exports.getCameraFov,
        advanceSimulationTo: exports.advanceSimulationTo,
        getBodyCatalog: () => parseBodyCatalogJson(exports.getBodyCatalogJson()),
        getSceneState: () => parseSceneStateJson(exports.getSceneStateJson()),
        getSurface: (bodyIndex, dx, dy, dz) => parseSurfaceJson(exports.getSurfaceJson(bodyIndex, dx, dy, dz)),
        preloadBodySystem: exports.preloadBodySystem,
        getPendingAssetCount: exports.getPendingAssetCount,
        setHudOverlays: exports.setHudOverlays,
        getHudOverlays: exports.getHudOverlays,
        beginCapture: (width, height) => exports.beginCapture(width, height) !== 0,
        stepCaptureFrame: exports.stepCaptureFrame,
        endCapture: exports.endCapture,
        getShaderSourceFiles: () =>
            exports
                .getShaderSourceFiles()
                .split('\n')
                .filter((path) => path.length > 0),
        reloadChangedShaders: exports.reloadShaders,
        debugAbort: exports.debugAbort,
    };

    activeRuntime = runtime;
    return runtime;
}

/** Console helpers documented in AGENTS.md — thin aliases over the typed bridge. */
export function exposeConsoleHelpers(runtime: SolarSystemRuntime): void {
    window.setCameraPose = runtime.setCameraPose.bind(runtime);
    window.setQualityPreset = runtime.setQualityPreset.bind(runtime);
    window.getQualityPreset = runtime.getQualityPreset.bind(runtime);
    window.getNextConjunction = runtime.getNextConjunction.bind(runtime);
    window.focusMission = runtime.focusMission.bind(runtime);
    window.getFocusedMission = runtime.getFocusedMission.bind(runtime);
    window.setObserveMode = runtime.setObserveMode.bind(runtime);
    window.setObserverSite = runtime.setObserverSite.bind(runtime);
    window.getObserveState = runtime.getObserveState.bind(runtime);
}

export function subscribeSettingsChanges(handler: (field: SettingsChangeField) => void): () => void {
    const wrapped = (field: string) => handler(field as SettingsChangeField);
    registerWasmCallbacks({ onSettingsChanged: wrapped });
    return () => {
        clearWasmCallback('onSettingsChanged', wrapped);
    };
}
