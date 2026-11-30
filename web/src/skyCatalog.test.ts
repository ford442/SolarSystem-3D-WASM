import { describe, expect, it } from 'vitest';
import { describeCard, formatNeoFlyby, parseNeoFlybyJson, parseSkyObjectJson, parseSkyParams } from './skyCatalog';

// Payloads as src/astro/SkyCards.cpp writes them (tests/test_sky_pick.cpp covers that side).
const APOPHIS = JSON.stringify({
    kind: 'smallBody',
    name: '(99942) Apophis',
    designation: '99942',
    number: 99942,
    family: 'neo',
    familyName: 'Near-Earth object',
    comet: false,
    neo: true,
    pha: true,
    absoluteMagnitude: 19.09,
    diameterKm: 0.45,
    aAu: 0.9224,
    e: 0.1911,
    iDeg: 3.341,
    perihelionAu: 0.7461,
    aphelionAu: 1.0987,
    periodYears: 0.886,
    julianDate: 2461375.5,
    elementsEpochJd: 2461200.5,
    sunDistanceAu: 0.93,
    earthDistanceAu: 1.5,
    magnitudeFromEarth: 21.3,
    approachesLoaded: true,
    nextApproach: { julianDate: 2462240.4, distanceAu: 0.000254, velocityKmS: 7.42 },
});

const SUN_FROM_PROXIMA = JSON.stringify({
    kind: 'star',
    name: 'Sun',
    catalogue: 'Sun',
    source: 'the Sun',
    raDeg: 37.39347,
    decDeg: 62.67618,
    g: 0.2414,
    bpRp: 0.82,
    temperatureK: 5700,
    parallaxMas: null,
    distanceLy: 4.2433,
    system: 'proxima-cen',
    apparentG: 0.2414,
    distanceHereLy: 4.2433,
});

describe('sky object cards', () => {
    it('parses an asteroid and shows its close approach in lunar distances', () => {
        const card = parseSkyObjectJson(APOPHIS);
        expect(card.kind).toBe('smallBody');
        const view = describeCard(card);
        expect(view?.title).toBe('(99942) Apophis');
        expect(view?.subtitle).toBe('Potentially hazardous asteroid');
        const facts = new Map(view?.facts);
        expect(facts.get('Next close approach')).toBe('2029-04-13 at 0.10 lunar distances');
        expect(facts.get('Size (from H)')).toBe('~450 m');
        expect(facts.get('Orbit')).toBe('a 0.922 AU · e 0.191 · i 3.3°');
    });

    it('shows the Sun as a star from another system', () => {
        const view = describeCard(parseSkyObjectJson(SUN_FROM_PROXIMA));
        expect(view?.title).toBe('Sun');
        expect(view?.subtitle).toBe('Our Sun, seen from proxima-cen');
        const facts = new Map(view?.facts);
        expect(facts.get('Position (J2000)')).toBe('02h 29m 34.4s  +62° 40′ 34″');
        expect(facts.get('Seen from here')).toBe('G 0.24 at 4.24 ly');
    });

    it('treats nothing, garbage and unknown kinds as no card', () => {
        expect(describeCard(parseSkyObjectJson('{"kind":"none"}'))).toBeNull();
        expect(describeCard(parseSkyObjectJson('not json'))).toBeNull();
        expect(describeCard(parseSkyObjectJson('{"kind":"galaxy"}'))).toBeNull();
    });

    it('says when a star has no reliable parallax', () => {
        const view = describeCard(
            parseSkyObjectJson(
                JSON.stringify({
                    kind: 'star',
                    name: '',
                    catalogue: 'Gaia DR3 1',
                    source: 'Gaia DR3',
                    system: 'sol',
                    g: 11,
                }),
            ),
        );
        expect(view?.title).toBe('Gaia DR3 1');
        expect(new Map(view?.facts).get('Distance')).toBe('no reliable parallax');
    });
});

describe('next NEO flyby', () => {
    it('formats a valid approach and hides an invalid one', () => {
        const flyby = parseNeoFlybyJson(
            '{"valid":true,"loaded":true,"designation":"2024 YR4","julianDate":2465436.0,"distanceAu":0.0018,"distanceLunar":0.70,"velocityKmS":13.0,"h":23.9}',
        );
        expect(flyby.valid).toBe(true);
        expect(formatNeoFlyby(flyby)).toBe('Next NEO flyby: 2024 YR4, 2038-01-12 (0.70 lunar distances, 13.0 km/s)');
        const none = parseNeoFlybyJson('{"valid":false,"loaded":false}');
        expect(none.valid).toBe(false);
        expect(formatNeoFlyby(none)).toBe('');
        expect(parseNeoFlybyJson('{"valid":true,"julianDate":0}').valid).toBe(false);
    });
});

describe('sky deep links', () => {
    it('reads stars= and asteroids=', () => {
        expect(parseSkyParams('?stars=on&asteroids=0')).toEqual({ starField: 1, smallBodies: false });
        expect(parseSkyParams('?stars=auto')).toEqual({ starField: -1, smallBodies: undefined });
        expect(parseSkyParams('?stars=off&asteroids=1')).toEqual({ starField: 0, smallBodies: true });
        expect(parseSkyParams('')).toEqual({ starField: undefined, smallBodies: undefined });
    });
});
