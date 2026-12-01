#version 300 es
// webgpu: replaced - point sprites (gl_PointSize/gl_PointCoord); WebGPU will draw the star field as instanced quads (docs/ARCHITECTURE.md §15)
// permutations: OBSERVE PICK
//
// The real star field (docs/ARCHITECTURE.md §15): one point per Gaia / Hipparcos star, the
// 16-byte record of src/astro/StarTiles.h. A star with a parallax sits at 1000 / ϖ parsecs, so
// from a viewer elsewhere (another star system: uViewerPc) it shifts against the far ones and
// brightens or dims by 5 log10(d' / d), exactly StarTiles::Reproject. Explore draws them at
// infinity behind the scene; OBSERVE draws the layers deeper than the Bright Star Catalogue in
// the horizon frame, refracted and dimmed by the air like observeSprite.vs's stars.

layout(location = 0) in float aRa;       // RA / 360° (normalised uint32)
layout(location = 4) in float aDec;      // Dec / 90° (normalised int32)
layout(location = 1) in float aParallax; // mas × 50 (0: no usable parallax)
layout(location = 2) in vec2 aMagColour; // G × 1000, BP−RP × 1000
layout(location = 3) in uint aFlags;     // StarTiles::Flags

uniform mat3 uToWorld;    // equatorial J2000 → the scene's axes (Explore) or the horizon frame (OBSERVE)
uniform mat3 uViewRot;    // world → camera
uniform mat4 uProjection;
uniform vec3 uViewerPc;   // where the stars are seen from, equatorial parsecs from the Sun (0 in Sol)
uniform float uLimitMag;  // faintest star that stands out
uniform vec2 uSize;       // half-extent in pixels: x + y · margin (margin = uLimitMag − G, clamped 0–9)
uniform vec2 uAlpha;      // opacity: x + y · margin
uniform float uPointScale;
uniform int uSelected;    // the picked star's index in this draw, -1 for none
#ifdef OBSERVE
#include "common/refraction.glsl"
#endif
#ifdef PICK
uniform int uIdBase;
flat out uint vId;
#else
flat out vec4 vColor;
#endif

const float PI = 3.14159265358979;
const float TWO_PI = 6.28318530717959;

// StarCatalog::ColorFromBV after StarTiles::BvFromBpRp: Ballesteros' temperature, Helland's
// blackbody fit, half the saturation.
vec3 StarColour(float bpRp) {
    float bv = clamp(-0.02 + 0.90 * bpRp - 0.07 * bpRp * bpRp, -0.4, 2.0);
    float kelvin = 4600.0 * (1.0 / (0.92 * bv + 1.7) + 1.0 / (0.92 * bv + 0.62));
    float t = clamp(kelvin, 1000.0, 40000.0) / 100.0;
    vec3 rgb;
    if (t <= 66.0) {
        rgb.r = 255.0;
        rgb.g = 99.4708025861 * log(t) - 161.1195681661;
    } else {
        rgb.r = 329.698727446 * pow(t - 60.0, -0.1332047592);
        rgb.g = 288.1221695283 * pow(t - 60.0, -0.0755148492);
    }
    if (t >= 66.0) {
        rgb.b = 255.0;
    } else if (t <= 19.0) {
        rgb.b = 0.0;
    } else {
        rgb.b = 138.5177312231 * log(t - 10.0) - 305.0447927307;
    }
    return 0.5 + 0.5 * clamp(rgb / 255.0, 0.0, 1.0);
}

void main() {
    float ra = aRa * TWO_PI;
    float dec = aDec * (0.5 * PI);
    vec3 dir = vec3(cos(dec) * cos(ra), cos(dec) * sin(ra), sin(dec));
    float g = aMagColour.x / 1000.0;
    bool visible = true;
    if (aParallax > 0.0) {
        float distance = 1000.0 / (aParallax / 50.0);
        vec3 relative = dir * distance - uViewerPc;
        float seen = length(relative);
        visible = seen > 0.002;
        dir = relative / max(seen, 1e-6);
        g += 5.0 * log2(max(seen, 1e-6) / distance) * 0.30102999566;
    }
    vec3 world = uToWorld * dir;
    float margin = uLimitMag - g;
#ifdef OBSERVE
    world = RefractDirection(normalize(world));
    margin -= ExtinctionMagnitudes(degrees(asin(clamp(world.y, -1.0, 1.0))));
#endif
    bool selected = gl_VertexID == uSelected;
    bool culled = !visible || (margin < -0.2 && !selected);
    vec4 clip = uProjection * vec4(uViewRot * world, 1.0);
#ifndef OBSERVE
    clip.z = 0.0; // at infinity: drawn without depth, behind everything the scene draws later
#endif
    float halfExtent = selected ? 6.0 : uSize.x + uSize.y * clamp(margin, 0.0, 9.0);
    gl_Position = culled ? vec4(2.0, 2.0, 2.0, 1.0) : clip;
#ifdef PICK
    // Brighter wins where picks overlap: depth from G (−2 → near, 18 → far), depth-tested.
    gl_Position.z = (clamp((g + 2.0) / 20.0, 0.0, 1.0) * 2.0 - 1.0) * gl_Position.w;
    gl_PointSize = max(2.0 * halfExtent * uPointScale, 5.0);
    vId = uint(uIdBase) + uint(gl_VertexID);
#else
    gl_PointSize = 2.0 * halfExtent * uPointScale;
    bool noColour = (aFlags & 2u) != 0u;
    vec3 colour = StarColour(noColour ? 0.82 : aMagColour.y / 1000.0);
    vColor = selected ? vec4(1.0, 1.0, 0.55, 1.0) : vec4(colour, clamp(uAlpha.x + uAlpha.y * margin, 0.0, 1.0));
#endif
}
