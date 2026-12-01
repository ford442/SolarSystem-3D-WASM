import { isoDateFromJulianDate } from './ephemeris';

/**
 * The real sky (docs/ARCHITECTURE.md §15): the card for a clicked asteroid, comet or star
 * (C++ resolves the GPU pick and sends SkyCards JSON through Module['onSkyObjectPicked']), the
 * next near-Earth flyby chip, and the "Real asteroids" / "Real star field" settings. Every
 * number is computed in C++ (src/astro/SkyCards.cpp); this file only parses and formats.
 */

export interface CloseApproachInfo {
    julianDate: number;
    distanceAu: number;
    velocityKmS: number;
}

export interface SmallBodyCard {
    kind: 'smallBody';
    name: string;
    designation: string;
    number: number;
    family: string;
    familyName: string;
    comet: boolean;
    neo: boolean;
    pha: boolean;
    absoluteMagnitude: number;
    /** Estimated from H with a family albedo; null for comets. */
    diameterKm: number | null;
    aAu: number;
    e: number;
    iDeg: number;
    perihelionAu: number;
    aphelionAu: number;
    periodYears: number;
    julianDate: number;
    sunDistanceAu: number;
    earthDistanceAu: number;
    magnitudeFromEarth: number;
    approachesLoaded: boolean;
    nextApproach: CloseApproachInfo | null;
}

export interface StarCard {
    kind: 'star';
    name: string;
    /** "Gaia DR3 …", "HIP …", "Sun", or '' for an unnamed base-layer star. */
    catalogue: string;
    source: string;
    raDeg: number;
    decDeg: number;
    g: number;
    bpRp: number | null;
    temperatureK: number;
    parallaxMas: number | null;
    distanceLy: number | null;
    system: string;
    /** G as seen from the active system (re-projected through the parallax). */
    apparentG: number;
    distanceHereLy: number | null;
}

export type SkyObjectCard = SmallBodyCard | StarCard | { kind: 'none' };

export interface NeoFlyby {
    valid: boolean;
    /** False while close-approaches.json has not arrived (or this deployment has none). */
    loaded: boolean;
    designation: string;
    julianDate: number;
    distanceAu: number;
    distanceLunar: number;
    velocityKmS: number;
    h: number;
}

export const NO_FLYBY: NeoFlyby = {
    valid: false,
    loaded: false,
    designation: '',
    julianDate: 0,
    distanceAu: 0,
    distanceLunar: 0,
    velocityKmS: 0,
    h: 0,
};

function num(value: unknown, fallback = 0): number {
    return typeof value === 'number' && Number.isFinite(value) ? value : fallback;
}

function numOrNull(value: unknown): number | null {
    return typeof value === 'number' && Number.isFinite(value) ? value : null;
}

function str(value: unknown): string {
    return typeof value === 'string' ? value : '';
}

function parseObject(json: string): Record<string, unknown> | null {
    try {
        const raw: unknown = JSON.parse(json);
        return typeof raw === 'object' && raw !== null ? (raw as Record<string, unknown>) : null;
    } catch {
        return null;
    }
}

/** Parse onSkyObjectPicked's payload; anything unreadable is "nothing there". */
export function parseSkyObjectJson(json: string): SkyObjectCard {
    const r = parseObject(json);
    if (!r) {
        return { kind: 'none' };
    }
    if (r.kind === 'smallBody') {
        const next =
            typeof r.nextApproach === 'object' && r.nextApproach !== null
                ? (r.nextApproach as Record<string, unknown>)
                : null;
        return {
            kind: 'smallBody',
            name: str(r.name),
            designation: str(r.designation),
            number: num(r.number),
            family: str(r.family),
            familyName: str(r.familyName),
            comet: r.comet === true,
            neo: r.neo === true,
            pha: r.pha === true,
            absoluteMagnitude: num(r.absoluteMagnitude),
            diameterKm: numOrNull(r.diameterKm),
            aAu: num(r.aAu),
            e: num(r.e),
            iDeg: num(r.iDeg),
            perihelionAu: num(r.perihelionAu),
            aphelionAu: num(r.aphelionAu),
            periodYears: num(r.periodYears),
            julianDate: num(r.julianDate),
            sunDistanceAu: num(r.sunDistanceAu),
            earthDistanceAu: num(r.earthDistanceAu),
            magnitudeFromEarth: num(r.magnitudeFromEarth),
            approachesLoaded: r.approachesLoaded === true,
            nextApproach: next
                ? {
                      julianDate: num(next.julianDate),
                      distanceAu: num(next.distanceAu),
                      velocityKmS: num(next.velocityKmS),
                  }
                : null,
        };
    }
    if (r.kind === 'star') {
        return {
            kind: 'star',
            name: str(r.name),
            catalogue: str(r.catalogue),
            source: str(r.source),
            raDeg: num(r.raDeg),
            decDeg: num(r.decDeg),
            g: num(r.g),
            bpRp: numOrNull(r.bpRp),
            temperatureK: num(r.temperatureK),
            parallaxMas: numOrNull(r.parallaxMas),
            distanceLy: numOrNull(r.distanceLy),
            system: str(r.system),
            apparentG: num(r.apparentG),
            distanceHereLy: numOrNull(r.distanceHereLy),
        };
    }
    return { kind: 'none' };
}

export function parseNeoFlybyJson(json: string): NeoFlyby {
    const r = parseObject(json);
    if (r?.valid !== true) {
        return { ...NO_FLYBY, loaded: r?.loaded === true };
    }
    const julianDate = num(r.julianDate);
    if (julianDate <= 0) {
        return NO_FLYBY;
    }
    return {
        valid: true,
        loaded: true,
        designation: str(r.designation),
        julianDate,
        distanceAu: num(r.distanceAu),
        distanceLunar: num(r.distanceLunar),
        velocityKmS: num(r.velocityKmS),
        h: num(r.h),
    };
}

/** The sky-event chip's NEO line: "Next NEO flyby: 2029 Apr 13 — 99942 at 0.10 lunar distances". */
export function formatNeoFlyby(flyby: NeoFlyby): string {
    if (!flyby.valid) {
        return '';
    }
    const distance =
        flyby.distanceLunar < 10
            ? `${flyby.distanceLunar.toFixed(2)} lunar distances`
            : `${flyby.distanceAu.toFixed(3)} AU`;
    return `Next NEO flyby: ${flyby.designation}, ${isoDateFromJulianDate(flyby.julianDate)} (${distance}, ${flyby.velocityKmS.toFixed(1)} km/s)`;
}

function formatRa(deg: number): string {
    const hours = (((deg % 360) + 360) % 360) / 15;
    const h = Math.floor(hours);
    const m = Math.floor((hours - h) * 60);
    const s = ((hours - h) * 60 - m) * 60;
    return `${String(h).padStart(2, '0')}h ${String(m).padStart(2, '0')}m ${s.toFixed(1).padStart(4, '0')}s`;
}

function formatDec(deg: number): string {
    const sign = deg < 0 ? '−' : '+';
    const a = Math.abs(deg);
    const d = Math.floor(a);
    const m = Math.floor((a - d) * 60);
    const s = Math.round(((a - d) * 60 - m) * 60);
    return `${sign}${String(d).padStart(2, '0')}° ${String(m).padStart(2, '0')}′ ${String(s).padStart(2, '0')}″`;
}

function formatKm(km: number): string {
    return km >= 10
        ? `${Math.round(km).toLocaleString('en-US')} km`
        : km >= 1
          ? `${km.toFixed(1)} km`
          : `${Math.round(km * 1000)} m`;
}

export interface CardView {
    title: string;
    subtitle: string;
    facts: [string, string][];
}

/** What the card shows: a title, a one-line kind, and label/value rows. */
export function describeCard(card: SkyObjectCard): CardView | null {
    if (card.kind === 'none') {
        return null;
    }
    if (card.kind === 'smallBody') {
        const kind = card.comet ? 'Comet' : card.pha ? 'Potentially hazardous asteroid' : card.familyName;
        const facts: [string, string][] = [];
        if (card.diameterKm !== null) {
            facts.push(['Size (from H)', `~${formatKm(card.diameterKm)}`]);
        }
        facts.push(['Absolute magnitude', `${card.comet ? 'M1' : 'H'} ${card.absoluteMagnitude.toFixed(1)}`]);
        facts.push(['Orbit', `a ${card.aAu.toFixed(3)} AU · e ${card.e.toFixed(3)} · i ${card.iDeg.toFixed(1)}°`]);
        facts.push(['Perihelion – aphelion', `${card.perihelionAu.toFixed(2)} – ${card.aphelionAu.toFixed(2)} AU`]);
        facts.push([
            'Period',
            `${card.periodYears < 2 ? card.periodYears.toFixed(2) : card.periodYears.toFixed(1)} years`,
        ]);
        facts.push([
            'From the Sun / Earth',
            `${card.sunDistanceAu.toFixed(3)} AU / ${card.earthDistanceAu.toFixed(3)} AU`,
        ]);
        facts.push(['Brightness from Earth', `V ${card.magnitudeFromEarth.toFixed(1)}`]);
        if (card.nextApproach) {
            const lunar = card.nextApproach.distanceAu / 0.00256955529;
            facts.push([
                'Next close approach',
                `${isoDateFromJulianDate(card.nextApproach.julianDate)} at ${
                    lunar < 10 ? `${lunar.toFixed(2)} lunar distances` : `${card.nextApproach.distanceAu.toFixed(3)} AU`
                }`,
            ]);
        } else if (card.neo && card.approachesLoaded) {
            facts.push(['Next close approach', 'none within 0.05 AU before 2200']);
        }
        return { title: card.name || card.designation || 'Unnamed', subtitle: kind, facts };
    }
    const facts: [string, string][] = [];
    if (card.catalogue && card.catalogue !== card.name) {
        facts.push(['Catalogue', card.catalogue]);
    }
    facts.push(['Position (J2000)', `${formatRa(card.raDeg)}  ${formatDec(card.decDeg)}`]);
    facts.push(['Brightness', `G ${card.g.toFixed(2)}${card.bpRp !== null ? ` · BP−RP ${card.bpRp.toFixed(2)}` : ''}`]);
    facts.push(['Temperature (from colour)', `~${Math.round(card.temperatureK).toLocaleString('en-US')} K`]);
    if (card.distanceLy !== null) {
        facts.push(['Distance from the Sun', `${card.distanceLy.toFixed(card.distanceLy < 100 ? 2 : 0)} light-years`]);
    } else {
        facts.push(['Distance', 'no reliable parallax']);
    }
    if (card.system !== 'sol') {
        facts.push([
            'Seen from here',
            `G ${card.apparentG.toFixed(2)}${card.distanceHereLy !== null ? ` at ${card.distanceHereLy.toFixed(2)} ly` : ''}`,
        ]);
    }
    const subtitle = card.catalogue === 'Sun' ? `Our Sun, seen from ${card.system}` : `Star (${card.source})`;
    return { title: card.name || card.catalogue || 'Star', subtitle, facts };
}

/** `?stars=on|off|auto` → 1 / 0 / -1, and `?asteroids=0|1`. */
export function parseSkyParams(search: string): { starField?: number; smallBodies?: boolean } {
    const params = new URLSearchParams(search);
    const stars = params.get('stars');
    const asteroids = params.get('asteroids');
    const starField =
        stars === 'on' || stars === '1' ? 1 : stars === 'off' || stars === '0' ? 0 : stars === 'auto' ? -1 : undefined;
    const smallBodies =
        asteroids === '1' || asteroids === 'on' ? true : asteroids === '0' || asteroids === 'off' ? false : undefined;
    return { starField, smallBodies };
}

/** A press that moved less than this (CSS px) and lasted less than kClickMs is a click, not a drag. */
const CLICK_SLOP_PX = 5;
const CLICK_MS = 400;
const STORAGE_KEY = 'solar-system.sky.v1';

export interface SkyCatalogRuntime {
    pickSkyObject(x: number, y: number): void;
    clearSkySelection(): void;
    setRealStarField(mode: number): void;
    getRealStarField(): number;
    setRealSmallBodies(enabled: boolean): void;
    getNextNeoFlyby(): NeoFlyby;
    setSimulationEpoch(julianDate: number): void;
    getObserveMode(): boolean;
}

export interface SkyCatalogElements {
    canvas: HTMLCanvasElement;
    card: HTMLElement;
    cardTitle: HTMLElement;
    cardSubtitle: HTMLElement;
    cardFacts: HTMLElement;
    cardClose: HTMLButtonElement;
    flybyChip: HTMLElement;
    flybyText: HTMLElement;
    flybyJump: HTMLButtonElement;
    smallBodiesInput: HTMLInputElement;
    starFieldSelect: HTMLSelectElement;
}

/** Wire the card, the flyby chip and the two settings; returns what the page calls on events. */
export function initSkyCatalogUi(options: {
    runtime: SkyCatalogRuntime;
    elements: SkyCatalogElements;
    search: string;
    onJumped?: (julianDate: number) => void;
}): { showCard: (json: string) => void; refresh: () => void } {
    const { runtime, elements } = options;
    const link = parseSkyParams(options.search);
    let saved: { smallBodies?: boolean; starField?: number } = {};
    try {
        saved = JSON.parse(window.localStorage.getItem(STORAGE_KEY) ?? '{}') as typeof saved;
    } catch {
        saved = {};
    }
    const smallBodies = link.smallBodies ?? (typeof saved.smallBodies === 'boolean' ? saved.smallBodies : true);
    const starField = link.starField ?? (saved.starField === 0 || saved.starField === 1 ? saved.starField : -1);
    elements.smallBodiesInput.checked = smallBodies;
    elements.starFieldSelect.value = String(starField);
    runtime.setRealSmallBodies(smallBodies);
    runtime.setRealStarField(starField);
    const persist = (): void => {
        try {
            window.localStorage.setItem(
                STORAGE_KEY,
                JSON.stringify({
                    smallBodies: elements.smallBodiesInput.checked,
                    starField: Number(elements.starFieldSelect.value),
                }),
            );
        } catch {
            // Storage off (private window): the settings still apply for this visit.
        }
    };
    elements.smallBodiesInput.addEventListener('change', () => {
        runtime.setRealSmallBodies(elements.smallBodiesInput.checked);
        persist();
    });
    elements.starFieldSelect.addEventListener('change', () => {
        runtime.setRealStarField(Number(elements.starFieldSelect.value));
        persist();
    });

    // A click (not a drag) on the canvas picks what is under it, in backing-store pixels.
    // A click (not a drag) on the canvas picks what is under it, in backing-store pixels. The
    // first click also takes pointer lock for mouse-look (PlatformWindow.cpp); under the lock
    // the cursor is hidden and its position frozen, so a click picks at the centre of the view.
    let down: { x: number; y: number; t: number; locked: boolean } | null = null;
    elements.canvas.addEventListener('pointerdown', (event) => {
        down = event.isPrimary
            ? {
                  x: event.clientX,
                  y: event.clientY,
                  t: performance.now(),
                  locked: document.pointerLockElement === elements.canvas,
              }
            : null;
    });
    elements.canvas.addEventListener('pointerup', (event) => {
        const start = down;
        down = null;
        if (!start || runtime.getObserveMode()) {
            return;
        }
        const moved = Math.hypot(event.clientX - start.x, event.clientY - start.y);
        if (moved > CLICK_SLOP_PX || performance.now() - start.t > CLICK_MS) {
            return;
        }
        if (start.locked) {
            runtime.pickSkyObject(elements.canvas.width / 2, elements.canvas.height / 2);
            return;
        }
        const rect = elements.canvas.getBoundingClientRect();
        const sx = rect.width > 0 ? elements.canvas.width / rect.width : 1;
        const sy = rect.height > 0 ? elements.canvas.height / rect.height : 1;
        runtime.pickSkyObject((event.clientX - rect.left) * sx, (event.clientY - rect.top) * sy);
    });

    const hideCard = (): void => {
        elements.card.hidden = true;
        runtime.clearSkySelection();
    };
    elements.cardClose.addEventListener('click', hideCard);
    const showCard = (json: string): void => {
        const view = describeCard(parseSkyObjectJson(json));
        if (!view) {
            elements.card.hidden = true;
            return;
        }
        elements.cardTitle.textContent = view.title;
        elements.cardSubtitle.textContent = view.subtitle;
        elements.cardFacts.replaceChildren(
            ...view.facts.flatMap(([label, value]) => {
                const dt = document.createElement('dt');
                dt.textContent = label;
                const dd = document.createElement('dd');
                dd.textContent = value;
                return [dt, dd];
            }),
        );
        elements.card.hidden = false;
    };

    const refresh = (): void => {
        const flyby = runtime.getNextNeoFlyby();
        elements.flybyChip.hidden = !flyby.valid;
        elements.flybyText.textContent = formatNeoFlyby(flyby);
        elements.flybyJump.disabled = !flyby.valid;
    };
    elements.flybyJump.addEventListener('click', () => {
        const flyby = runtime.getNextNeoFlyby();
        if (flyby.valid) {
            runtime.setSimulationEpoch(flyby.julianDate);
            options.onJumped?.(flyby.julianDate);
            refresh();
        }
    });
    refresh();
    return { showCard, refresh };
}
