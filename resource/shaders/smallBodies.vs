#version 300 es
// webgpu: replaced - point sprites (gl_PointSize/gl_PointCoord); WebGPU will draw the small bodies as instanced quads (docs/ARCHITECTURE.md §15)
// permutations: PICK
//
// One point per minor planet or comet (docs/ARCHITECTURE.md §15): the 32-byte record of
// src/astro/SmallBodyCatalog.h solved for the frame's date here, so the CPU does nothing per
// object per frame and a scrubbed date moves every rock with the planets. Kepler's equation
// goes by Newton from Danby's start, eight steps, as SmallBodies::ShaderPositionAu does in
// C++: tests/test_small_bodies.cpp holds that mirror to the double solve and to JPL Horizons.
// Keep the two in step.

layout(location = 0) in vec4 aOrbit;   // a (AU), e, M at the drawn block's epoch (rad), n (rad/day)
layout(location = 1) in vec3 aAngles;  // i / π, Ω / 2π, ω / 2π (normalised uint16)
layout(location = 2) in float aAbsMag; // H × 500 (a comet's M1)
layout(location = 3) in uvec2 aFlags;  // SmallBodies::Flags, slope byte (G or K1)

#include "common/frame.glsl"
#include "common/log_depth.glsl"

uniform float uDtDays;     // this frame's date − the drawn block's epoch
uniform vec3 uObserverAu;  // the eye, heliocentric ecliptic AU (scene distance mapped back)
// OrbitLayout::AuToSceneKnots, 16 at most, four to a vec4 (named, not an array: Shader replays
// named uniforms after a lost context).
uniform vec4 uKnotAu0, uKnotAu1, uKnotAu2, uKnotAu3;
uniform vec4 uKnotScene0, uKnotScene1, uKnotScene2, uKnotScene3;
uniform int uKnotCount;
uniform vec3 uColor;       // the family's colour
uniform float uLimitMag;   // apparent magnitude whose flux is uFluxScale (and above which points grow)
uniform float uFluxScale;  // opacity of a uLimitMag object: smaller the more objects are drawn
uniform float uMinAlpha;   // what every object in the budget keeps, however faint
// The fraction of floor-level rocks drawn. The scene's target is 8-bit, where an additive
// contribution under ~1/255 rounds away, so a crowd too dense for a representable floor is
// thinned by a hash of the row instead (same mean brightness); rocks brighter than the floor stay.
uniform float uKeep;
uniform float uPointScale; // backing-store pixels per CSS pixel
uniform int uFirst;        // glDrawArrays' first: gl_VertexID - uFirst is the row in the part
uniform int uSelected;     // the picked object's row in this draw, -1 for none
#ifdef PICK
uniform int uIdBase;       // high bits say "small body"; the controller maps ids back to rows
uniform mat4 uPickMatrix;  // zooms the click's neighbourhood onto the pick target (render/SkyPick.h)
flat out uint vId;
#else
flat out vec4 vColor;
flat out float vSize;
#endif

const float PI = 3.14159265358979;
const float TWO_PI = 6.28318530717959;
const float LOG10_2 = 0.30102999566;

float KnotAu(int i) {
    vec4 q = i < 4 ? uKnotAu0 : (i < 8 ? uKnotAu1 : (i < 12 ? uKnotAu2 : uKnotAu3));
    return q[i - (i / 4) * 4];
}

float KnotScene(int i) {
    vec4 q = i < 4 ? uKnotScene0 : (i < 8 ? uKnotScene1 : (i < 12 ? uKnotScene2 : uKnotScene3));
    return q[i - (i / 4) * 4];
}

// OrbitLayout::AuToSceneDistance: piecewise linear through the knots, proportional outside.
float AuToScene(float au) {
    float a0 = KnotAu(0);
    float s0 = KnotScene(0);
    if (au <= a0) {
        return s0 * au / a0;
    }
    for (int i = 1; i < 16; ++i) {
        if (i >= uKnotCount) {
            break;
        }
        float a1 = KnotAu(i);
        float s1 = KnotScene(i);
        if (au <= a1) {
            return mix(s0, s1, (au - a0) / (a1 - a0));
        }
        a0 = a1;
        s0 = s1;
    }
    return s0 * au / a0;
}

float Log10(float x) {
    return log2(x) * LOG10_2;
}

void main() {
    float e = clamp(aOrbit.y, 0.0, 0.999);
    float m = aOrbit.z + aOrbit.w * uDtDays;
    m = m - TWO_PI * floor((m + PI) / TWO_PI); // [-π, π)
    float E = m + 0.85 * e * (m < 0.0 ? -1.0 : 1.0);
    for (int k = 0; k < 8; ++k) {
        E -= (E - e * sin(E) - m) / (1.0 - e * cos(E));
    }
    float inc = aAngles.x * PI;
    float node = aAngles.y * TWO_PI;
    float peri = aAngles.z * TWO_PI;
    float xp = aOrbit.x * (cos(E) - e);
    float yp = aOrbit.x * sqrt(1.0 - e * e) * sin(E);
    float cw = cos(peri), sw = sin(peri), cn = cos(node), sn = sin(node), ci = cos(inc), si = sin(inc);
    vec3 P = vec3(cw * cn - sw * sn * ci, cw * sn + sw * cn * ci, sw * si);
    vec3 Q = vec3(-sw * cn - cw * sn * ci, -sw * sn + cw * cn * ci, cw * si);
    vec3 au = xp * P + yp * Q; // heliocentric ecliptic J2000
    float r = max(length(au), 1e-6);

    // Scene axes are ecliptic (x, z, y); the distance goes through the scale mode's remap.
    vec3 scene = vec3(au.x, au.z, au.y) * (AuToScene(r) / r);
    gl_Position = ApplyLogDepth(frame.viewProj * vec4(frame.sunPos.xyz + scene, 1.0));

    // Apparent magnitude from the eye: H–G (Bowell et al. 1989), or M1 + 5 log Δ + K1 log r.
    vec3 toBody = au - uObserverAu;
    float delta = max(length(toBody), 1e-6);
    float h = aAbsMag / 500.0;
    bool comet = (aFlags.x & 4u) != 0u;
    float mag;
    if (comet) {
        mag = h + 5.0 * Log10(delta) + (float(aFlags.y) / 10.0) * Log10(r);
    } else {
        float g = float(aFlags.y) / 100.0 - 0.5;
        float cosAlpha = clamp(dot(au, toBody) / (r * delta), -1.0, 1.0);
        float t = tan(0.5 * acos(cosAlpha));
        float phase = (1.0 - g) * exp(-3.33 * pow(t, 0.63)) + g * exp(-1.87 * pow(t, 1.22));
        mag = h + 5.0 * Log10(r * delta) - 2.5 * Log10(max(phase, 1e-6));
    }
    float margin = uLimitMag - mag;
    bool selected = gl_VertexID - uFirst == uSelected;
    float size = uPointScale * (selected ? 9.0 : clamp(1.0 + 0.4 * margin, 1.0, 5.0));

#ifdef PICK
    gl_Position = uPickMatrix * gl_Position;
    // Generous in the pick target: a 1-pixel rock should still be hit by a click near it.
    gl_PointSize = max(size, 5.0);
    vId = uint(uIdBase) + uint(gl_VertexID - uFirst);
#else
    gl_PointSize = size;
    vSize = size;
    vec3 colour = uColor;
    if ((aFlags.x & 1u) != 0u) {
        colour = vec3(1.0, 0.32, 0.25); // potentially hazardous
    } else if ((aFlags.x & 2u) != 0u) {
        colour = vec3(1.0, 0.62, 0.28); // near-Earth
    }
    // Opacity follows flux, not magnitude: summed over a crowd, a population then has the same
    // surface brightness from any distance, as the real belt or the zodiacal band would; a
    // nearby rock is bright on its own.
    float physical = uFluxScale * exp2(margin * 1.32877124); // 10^(0.4 margin)
    float alpha = clamp(physical, uMinAlpha, 1.0);
    vColor = selected ? vec4(1.0, 1.0, 0.55, 1.0) : vec4(colour, alpha);
    uint hash = uint(gl_VertexID - uFirst) * 2654435761u;
    if (!selected && physical < uMinAlpha && float(hash >> 8u) * (1.0 / 16777216.0) >= uKeep) {
        gl_Position = vec4(2.0, 2.0, 2.0, 1.0); // thinned out (outside the clip volume)
    }
#endif
}
