#include "ObserveSky.h"
#include "../gfx/TextureUnits.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <ios>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include "../core/Log.h"
#include "../core/JobSystem.h"
#include "../astro/StarCatalog.h"
#include "../gfx/GpuResourceRegistry.h"

namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr float kDegToRad = kPi / 180.0f;

constexpr float kKindPoint = 0.0f;
constexpr float kKindSun = 1.0f;
constexpr float kKindMoon = 2.0f;
constexpr float kKindStar = 3.0f;

constexpr unsigned int kMoonTextureUnit = Unit(TextureUnit::Moon);

constexpr float kMoonRadiusKm = 1737.4f;
constexpr float kSunRadiusKm = 695700.0f;

constexpr const char* kStarCatalogPath = "resource/sky/bright_stars.json";
constexpr const char* kConstellationPath = "resource/sky/constellation_lines.json";
// Each segment is split so refraction (applied per vertex) bends it near the horizon the way it
// bends the stars; gnomonic projection keeps the straight pieces on great circles otherwise.
constexpr int kLineSubdivisions = 6;

// The Sun's quad reaches this many solar radii so the halo has room to fade out.
constexpr float kSunQuadRadii = 6.0f;
constexpr float kMoonQuadMargin = 1.03f;
constexpr float kPlanetQuadMargin = 1.03f;
// A planet's true disc replaces its point sprite once it is this many pixels in radius (and at
// least half the sprite): only a telescope field gets there (Jupiter needs FOV < ~10 deg).
constexpr float kPlanetDiscMinPixels = 2.0f;

glm::vec3 planetColor(int slot) {
    switch (slot) {
        case Observer::kSkyMercury: return {0.92f, 0.86f, 0.78f};
        case Observer::kSkyVenus: return {1.00f, 0.97f, 0.90f};
        case Observer::kSkyMars: return {1.00f, 0.58f, 0.42f};
        case Observer::kSkyJupiter: return {1.00f, 0.93f, 0.80f};
        case Observer::kSkySaturn: return {1.00f, 0.90f, 0.70f};
        default: return {1.0f, 1.0f, 1.0f};
    }
}

glm::vec3 toVec3(const double v[3]) {
    return glm::vec3(static_cast<float>(v[0]), static_cast<float>(v[1]), static_cast<float>(v[2]));
}

/** The tangent basis observeSprite.vs builds for a direction; keep the two in step. */
void tangentBasis(const glm::vec3& d, glm::vec3& right, glm::vec3& up) {
    const glm::vec3 helper = std::abs(d.y) > 0.99f ? glm::vec3(0.0f, 0.0f, -1.0f) : glm::vec3(0.0f, 1.0f, 0.0f);
    right = glm::normalize(glm::cross(d, helper));
    up = glm::cross(right, d);
}

} // namespace

namespace {

/** The file's text, or nullopt; read on the main thread (MEMFS), parsed in a job. */
std::optional<std::string> ReadText(const char* path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

} // namespace

ObserveSky::ObserveSky() : IGpuRestorable(GpuResources::Phase::VertexArrays) {
    // Parse the star catalogue and constellation figures off the main thread now; the first
    // Observe frame takes the result (long finished by then).
    _parsedSky = Jobs::Submit([stars = ReadText(kStarCatalogPath), figures = ReadText(kConstellationPath)] {
        ParsedSky parsed;
        if (!stars) {
            parsed.starError = std::string("Could not open ") + kStarCatalogPath;
            return parsed;
        }
        if (!StarCatalog::Parse(*stars, parsed.stars, parsed.starError)) {
            if (parsed.starError.empty()) {
                parsed.starError = "malformed catalog";
            }
            return parsed;
        }
        parsed.starError.clear();
        if (!figures) {
            parsed.constellationError = std::string("Could not open ") + kConstellationPath;
        } else if (!StarCatalog::ParseConstellations(*figures, static_cast<int>(parsed.stars.stars.size()),
                                                     parsed.constellations, parsed.constellationError)) {
            parsed.constellations.clear();
            if (parsed.constellationError.empty()) {
                parsed.constellationError = "malformed constellation lines";
            }
        } else {
            parsed.constellationError.clear();
        }
        return parsed;
    });

    _skyShader = std::make_unique<Shader>("resource/shaders/observeSky.vs", "resource/shaders/observeSky.fs");
    _spriteShader = std::make_unique<Shader>("resource/shaders/observeSprite.vs", "resource/shaders/observeSprite.fs");
    _lineShader = std::make_unique<Shader>("resource/shaders/observeLines.vs", "resource/shaders/observeLines.fs");

    InitBuffers();
}

void ObserveSky::RestoreGpu() {
    InitBuffers();
    if (_starsLoaded) {
        UploadStars();
    }
    _linesBuiltForLimit = -1; // EnsureConstellationLines rebuilds the (now empty) line VBO
}

void ObserveSky::InitBuffers() {
    // A core-profile draw needs a bound VAO even when every vertex comes from gl_VertexID.
    _emptyVao = GlVertexArray::Create();

    const float quad[] = {-1.0f, -1.0f, 1.0f, -1.0f, -1.0f, 1.0f, 1.0f, 1.0f};
    _quadVbo = GlBuffer::Create();
    glBindBuffer(GL_ARRAY_BUFFER, _quadVbo.get());
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    InitBatch(_additiveBatch, 64);
    InitBatch(_moonBatch, 1);
}

void ObserveSky::InitBatch(SpriteBatch& batch, int capacity) const {
    batch.capacity = capacity;
    batch.count = 0;
    batch.vao = GlVertexArray::Create();
    batch.vbo = GlBuffer::Create();
    glBindVertexArray(batch.vao.get());

    glBindBuffer(GL_ARRAY_BUFFER, _quadVbo.get());
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 2 * sizeof(float), nullptr);

    glBindBuffer(GL_ARRAY_BUFFER, batch.vbo.get());
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(capacity * sizeof(SpriteInstance)), nullptr,
                 GL_DYNAMIC_DRAW);
    const GLsizei stride = static_cast<GLsizei>(sizeof(SpriteInstance));
    for (int i = 0; i < 3; ++i) {
        glEnableVertexAttribArray(1 + i);
        glVertexAttribPointer(1 + i, 4, GL_FLOAT, GL_FALSE, stride,
                              reinterpret_cast<void*>(sizeof(float) * 4 * i));
        glVertexAttribDivisor(1 + i, 1);
    }
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void ObserveSky::UploadBatch(SpriteBatch& batch, const std::vector<SpriteInstance>& instances) const {
    batch.count = std::min(static_cast<int>(instances.size()), batch.capacity);
    if (batch.count == 0) {
        return;
    }
    glBindBuffer(GL_ARRAY_BUFFER, batch.vbo.get());
    glBufferSubData(GL_ARRAY_BUFFER, 0, static_cast<GLsizeiptr>(batch.count * sizeof(SpriteInstance)),
                    instances.data());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
}

void ObserveSky::DrawBatch(const SpriteBatch& batch, int count) const {
    if (count <= 0) {
        return;
    }
    glBindVertexArray(batch.vao.get());
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
    glBindVertexArray(0);
}

void ObserveSky::EnsureStarsLoaded() {
    if (_starsTried) {
        return;
    }
    _starsTried = true;

    ParsedSky parsed = _parsedSky.Get();
    _constellations = std::move(parsed.constellations);
    _constellationError = std::move(parsed.constellationError);
    if (!parsed.starError.empty()) {
        // Observe still works without stars (planets, Sun and Moon), so this is not fatal.
        LOG_WARN("Observe", "star catalog unavailable (%s); drawing no stars", parsed.starError.c_str());
        return;
    }
    _stars = std::move(parsed.stars);
    UploadStars();
    LOG_INFO("Observe", "Loaded %zu stars from %s", _stars.stars.size(), kStarCatalogPath);
}

void ObserveSky::UploadStars() {
    std::vector<SpriteInstance> instances;
    instances.reserve(_stars.stars.size());
    for (const StarCatalog::Star& star : _stars.stars) {
        const float ra = star.raDeg * kDegToRad;
        const float dec = star.decDeg * kDegToRad;
        float rgb[3];
        StarCatalog::ColorFromBV(star.bv, rgb);
        SpriteInstance sprite;
        sprite.posSize = glm::vec4(std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec), 0.0f);
        sprite.color = glm::vec4(rgb[0], rgb[1], rgb[2], 1.0f);
        sprite.params = glm::vec4(kKindStar, star.vmag, 0.0f, 0.0f);
        instances.push_back(sprite);
    }
    InitBatch(_starBatch, static_cast<int>(instances.size()));
    UploadBatch(_starBatch, instances);
    _starsLoaded = _starBatch.count > 0;
}

void ObserveSky::EnsureConstellationLines() {
    if (!_starsLoaded) {
        return;
    }
    if (!_constellationsTried) {
        _constellationsTried = true;
        if (!_constellationError.empty()) {
            LOG_WARN("Observe", "constellation lines unavailable (%s)", _constellationError.c_str());
            _constellations.clear();
        }
    }
    const int limit = DrawnStarCount();
    if (limit == _linesBuiltForLimit && _coreConstellationsOnly == _linesBuiltCoreOnly) {
        return;
    }
    _linesBuiltForLimit = limit;
    _linesBuiltCoreOnly = _coreConstellationsOnly;

    const auto direction = [this](int index) {
        const StarCatalog::Star& star = _stars.stars[static_cast<size_t>(index)];
        const float ra = star.raDeg * kDegToRad;
        const float dec = star.decDeg * kDegToRad;
        return glm::vec3(std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec));
    };
    std::vector<glm::vec3> vertices;
    _lineSegmentCount = 0;
    for (const StarCatalog::Constellation& figure : _constellations) {
        if (_coreConstellationsOnly && !figure.core) {
            continue;
        }
        for (size_t i = 0; i + 1 < figure.lines.size(); i += 2) {
            const int a = figure.lines[i];
            const int b = figure.lines[i + 1];
            if (a >= limit || b >= limit) {
                continue; // a line to a star this tier does not draw would end in empty sky
            }
            const glm::vec3 from = direction(a);
            const glm::vec3 to = direction(b);
            for (int k = 0; k < kLineSubdivisions; ++k) {
                const float t0 = static_cast<float>(k) / kLineSubdivisions;
                const float t1 = static_cast<float>(k + 1) / kLineSubdivisions;
                vertices.push_back(glm::normalize(glm::mix(from, to, t0)));
                vertices.push_back(glm::normalize(glm::mix(from, to, t1)));
            }
            ++_lineSegmentCount;
        }
    }

    if (!_lineVao) {
        _lineVao = GlVertexArray::Create();
        _lineVbo = GlBuffer::Create();
        glBindVertexArray(_lineVao.get());
        glBindBuffer(GL_ARRAY_BUFFER, _lineVbo.get());
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(glm::vec3), nullptr);
        glBindVertexArray(0);
    }
    glBindBuffer(GL_ARRAY_BUFFER, _lineVbo.get());
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(vertices.size() * sizeof(glm::vec3)),
                 vertices.empty() ? nullptr : vertices.data(), GL_STATIC_DRAW);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    _lineVertexCount = static_cast<int>(vertices.size());
}

float ObserveSky::LimitingMagnitude(double sunAltDeg) {
    // Naked-eye limit through twilight: full dark below -18 deg, Venus alone by day.
    static const struct { double alt, mag; } kTable[] = {
        {-18.0, 6.5}, {-12.0, 3.0}, {-6.0, -0.5}, {0.0, -3.0}, {6.0, -4.2}};
    constexpr int kCount = sizeof(kTable) / sizeof(kTable[0]);
    if (sunAltDeg <= kTable[0].alt) return static_cast<float>(kTable[0].mag);
    for (int i = 1; i < kCount; ++i) {
        if (sunAltDeg <= kTable[i].alt) {
            const double t = (sunAltDeg - kTable[i - 1].alt) / (kTable[i].alt - kTable[i - 1].alt);
            return static_cast<float>(kTable[i - 1].mag + t * (kTable[i].mag - kTable[i - 1].mag));
        }
    }
    return static_cast<float>(kTable[kCount - 1].mag);
}

float ObserveSky::EffectiveLimitingMagnitude(const Observer::Sky& sky) {
    const float limit = LimitingMagnitude(sky.bodies[Observer::kSkySun].altDeg);
    // In totality the sky is as dark as twilight and the brightest stars and planets show (in
    // 2017 Venus, Jupiter, Mars, Mercury and Regulus did); fade the limit up as coverage nears 1.
    const float totality = glm::smoothstep(0.97f, 1.0f, static_cast<float>(sky.sunCoverage));
    return glm::mix(limit, std::max(limit, 1.5f), totality);
}

glm::vec3 ObserveSky::DiscTint(const Air* air, double apparentAltDeg, double observerAltitudeM) {
    if (!air || air->steps <= 0) {
        return glm::vec3(1.0f);
    }
    const AtmosphereModel::Params& params = air->params;
    const double r = params.bottomRadius + std::max(observerAltitudeM / 1000.0, 0.002);
    // Whatever part of a disc shows is above the horizon, so a half-set Sun keeps the horizon's tint
    // (below it the ray from 2 m up would already hit the ground and go black).
    const double mu = std::sin(std::clamp(apparentAltDeg, 0.0, 90.0) * kDegToRad);
    if (AtmosphereModel::RayIntersectsGround(params, r, mu)) {
        return glm::vec3(0.0f);
    }
    const glm::dvec3 t = AtmosphereModel::IntegrateTransmittance(params, r, mu, 48);
    const double peak = std::max({t.r, t.g, t.b, 1e-6});
    const double luminance = 0.2126 * t.r + 0.7152 * t.g + 0.0722 * t.b;
    const double strength = std::clamp(std::pow(luminance, 0.25), 0.3, 1.0);
    return glm::vec3(t / peak * strength);
}

bool ObserveSky::ProjectToPixels(const glm::vec3& dir, const Frame& frame, glm::vec2& outPixels) {
    const glm::vec4 clip = frame.projection * glm::vec4(frame.viewRot * dir, 1.0f);
    if (clip.w <= 1e-6f) {
        return false;
    }
    const glm::vec2 ndc = glm::vec2(clip.x, clip.y) / clip.w;
    outPixels = glm::vec2((ndc.x * 0.5f + 0.5f) * static_cast<float>(frame.viewportWidth),
                          (ndc.y * 0.5f + 0.5f) * static_cast<float>(frame.viewportHeight));
    return true;
}

glm::vec3 ObserveSky::GeomagneticPoleInHorizon(double latDeg, double lonDeg) {
    constexpr double kDeg = 3.14159265358979323846 / 180.0;
    // IGRF-2020 centred dipole: the same pole MagneticFieldModel::DipoleFrame gives Earth.
    const double poleLat = 80.65 * kDeg;
    const double poleLon = -72.68 * kDeg;
    const glm::dvec3 pole(std::cos(poleLat) * std::cos(poleLon), std::cos(poleLat) * std::sin(poleLon),
                          std::sin(poleLat));
    const double lat = latDeg * kDeg;
    const double lon = lonDeg * kDeg;
    const glm::dvec3 east(-std::sin(lon), std::cos(lon), 0.0);
    const glm::dvec3 north(-std::sin(lat) * std::cos(lon), -std::sin(lat) * std::sin(lon), std::cos(lat));
    const glm::dvec3 up(std::cos(lat) * std::cos(lon), std::cos(lat) * std::sin(lon), std::sin(lat));
    return glm::vec3(glm::normalize(glm::dvec3(glm::dot(pole, east), glm::dot(pole, up), -glm::dot(pole, north))));
}

float ObserveSky::TelescopeGain(float fovDeg) {
    if (!(fovDeg > 0.0f) || fovDeg > 2.0f) {
        return 0.0f;
    }
    return 3.0f + 2.5f * std::log10(2.0f / fovDeg);
}

void ObserveSky::Render(const Observer::Sky& sky, const Frame& frame, unsigned int moonTexture, const Air* air,
                        const Aurora* aurora, const ExtraStars& extraStars) {
    const Observer::SkyBody& sun = sky.bodies[Observer::kSkySun];
    const Observer::SkyBody& moon = sky.bodies[Observer::kSkyMoon];
    // Light comes from where the Sun is; its disc is drawn where refraction shows it.
    const glm::vec3 sunLightDir = toVec3(sun.dir);
    const glm::vec3 sunDir = toVec3(sun.apparentDir);
    const bool physical = air && air->steps > 0 && air->transmittanceLut != 0 && air->multiScatteringLut != 0;

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDepthMask(GL_FALSE);

    // 1. Sky gradient and ground, one fullscreen triangle.
    glDisable(GL_BLEND);
    Shader* skyShader = _skyShader.get();
    if (aurora && aurora->mode == 1) {
        if (!_skyAnimatedShader) {
            _skyAnimatedShader =
                std::make_unique<Shader>("resource/shaders/observeSky.vs", "resource/shaders/observeSky.fs",
                                         std::vector<std::string>{"AURORA_ANIMATED"});
        }
        skyShader = _skyAnimatedShader.get();
    } else if (aurora && aurora->mode >= 2) {
        if (!_skyCurtainsShader) {
            _skyCurtainsShader =
                std::make_unique<Shader>("resource/shaders/observeSky.vs", "resource/shaders/observeSky.fs",
                                         std::vector<std::string>{"AURORA_CURTAINS"});
        }
        skyShader = _skyCurtainsShader.get();
    }
    const Shader& skyProgram = *skyShader;
    skyProgram.Use();
    skyProgram.SetMat3("invViewRot", glm::transpose(frame.viewRot)); // rotation: transpose = inverse
    skyProgram.SetMat4("invProjection", glm::inverse(frame.projection));
    skyProgram.SetVec3("sunDir", sunLightDir);
    skyProgram.SetFloat("eclipse", static_cast<float>(sky.sunCoverage));
    skyProgram.SetInt("uSteps", physical ? air->steps : 0);
    if (aurora) {
        static constexpr int kAuroraSteps[] = {4, 8, 16};
        skyProgram.SetInt("uAuroraSteps", kAuroraSteps[std::clamp(aurora->mode, 0, 2)]);
        skyProgram.SetVec3("uAuroraPole", GeomagneticPoleInHorizon(sky.site.latDeg, sky.site.lonDeg));
        skyProgram.SetVec4("uAuroraOval", aurora->ovalRad);
        skyProgram.SetVec3("uAuroraShell",
                           glm::vec3(aurora->bottom, aurora->top,
                                     1.0f + static_cast<float>(std::max(sky.site.altM, 2.0) / 6371000.0)));
        skyProgram.SetVec3("uAuroraActivity", glm::vec3(aurora->kp, aurora->brightness, aurora->time));
        skyProgram.SetVec3("uAuroraColorLow", aurora->colorLow);
        skyProgram.SetVec3("uAuroraColorHigh", aurora->colorHigh);
        skyProgram.SetVec3("uAuroraColorEdge", aurora->colorEdge);
    } else {
        skyProgram.SetInt("uAuroraSteps", 0);
    }
    if (physical) {
        const AtmosphereModel::Params& params = air->params;
        skyProgram.SetFloat("uExposure", air->exposure);
        skyProgram.SetFloat("uAtmosphere.bottomRadius", static_cast<float>(params.bottomRadius));
        skyProgram.SetFloat("uAtmosphere.topRadius", static_cast<float>(params.topRadius));
        skyProgram.SetVec3("uAtmosphere.rayleighScattering", glm::vec3(params.rayleighScattering));
        skyProgram.SetFloat("uAtmosphere.rayleighScaleHeight", static_cast<float>(params.rayleighScaleHeight));
        skyProgram.SetVec3("uAtmosphere.mieScattering", glm::vec3(params.mieScattering));
        skyProgram.SetVec3("uAtmosphere.mieExtinction", glm::vec3(params.mieExtinction));
        skyProgram.SetFloat("uAtmosphere.mieScaleHeight", static_cast<float>(params.mieScaleHeight));
        skyProgram.SetFloat("uAtmosphere.miePhaseG", static_cast<float>(params.miePhaseG));
        skyProgram.SetVec3("uAtmosphere.absorptionExtinction", glm::vec3(params.absorptionExtinction));
        skyProgram.SetFloat("uAtmosphere.absorptionCenter", static_cast<float>(params.absorptionCenter));
        skyProgram.SetFloat("uAtmosphere.absorptionHalfWidth", static_cast<float>(params.absorptionHalfWidth));
        skyProgram.SetFloat("observerAltitudeKm", static_cast<float>(sky.site.altM / 1000.0));
        skyProgram.SetVec3("moonOffsetKm", toVec3(moon.dir) * static_cast<float>(moon.distanceKm));
        skyProgram.SetFloat("moonRadiusKm", kMoonRadiusKm);
        skyProgram.SetFloat("sunDistanceKm", static_cast<float>(sun.distanceKm));
        skyProgram.SetFloat("sunRadiusKm", kSunRadiusKm);
        // Units come from the shader's `layout(binding = TU_*)` qualifiers (gfx/TextureUnits.h).
        glBindTextureUnit(Unit(TextureUnit::TransmittanceLut), air->transmittanceLut);
        glBindTextureUnit(Unit(TextureUnit::MultiScatteringLut), air->multiScatteringLut);
    }
    glBindVertexArray(_emptyVao.get());
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glBindVertexArray(0);

    // 2. Stars (static catalog, rotated into the horizon frame by one matrix), then planets
    // as point sprites, then the Sun — all additive.
    const float limit = EffectiveLimitingMagnitude(sky);
    EnsureStarsLoaded();
    _scratch.clear();
    // projection[1][1] is 1 / tan(half the vertical FOV), for an XR eye's off-axis frustum too.
    const float pixelsPerTan = 0.5f * frame.projection[1][1] * static_cast<float>(frame.viewportHeight);
    for (int slot = Observer::kSkyMercury; slot < Observer::kSkyBodyCount; ++slot) {
        const Observer::SkyBody& body = sky.bodies[slot];
        const float margin = limit - static_cast<float>(body.magnitude + body.extinctionMag);
        if (margin < -0.5f) {
            continue; // lost in the sky glow
        }
        const float brightness = glm::clamp(0.4f + 0.09f * margin, 0.0f, 1.0f);
        const float pixels = 2.4f + 0.45f * glm::clamp(margin, 0.0f, 10.0f);
        const glm::vec3 dir = toVec3(body.apparentDir);
        const float tanRadius = static_cast<float>(std::tan(body.angRadiusDeg * kDegToRad));
        SpriteInstance sprite;
        sprite.color = glm::vec4(planetColor(slot), brightness);
        if (tanRadius * pixelsPerTan >= std::max(kPlanetDiscMinPixels, 0.5f * pixels)) {
            // Resolved: a tangent-plane disc lit from the Sun's side, so Venus shows its phase.
            glm::vec3 right, up;
            tangentBasis(dir, right, up);
            const glm::vec3 limb(static_cast<float>(body.brightLimbDir[0]), static_cast<float>(body.brightLimbDir[1]),
                                 static_cast<float>(body.brightLimbDir[2]));
            sprite.posSize = glm::vec4(dir, tanRadius * kPlanetQuadMargin);
            sprite.params = glm::vec4(kKindPoint, 1.0f / kPlanetQuadMargin,
                                      static_cast<float>(body.phaseAngleDeg) * kDegToRad,
                                      std::atan2(glm::dot(limb, up), glm::dot(limb, right)));
        } else {
            sprite.posSize = glm::vec4(dir, pixels); // half-size in pixels: an unresolved point
            sprite.params = glm::vec4(kKindPoint, 0.0f, 0.0f, 0.0f);
        }
        _scratch.push_back(sprite);
    }
    {
        const float radius = static_cast<float>(std::tan(sun.angRadiusDeg * kDegToRad));
        SpriteInstance sprite;
        sprite.posSize = glm::vec4(sunDir, radius * kSunQuadRadii);
        sprite.color = glm::vec4(DiscTint(air, sun.apparentAltDeg, sky.site.altM), 1.0f); // the shader adds the warm white
        sprite.params = glm::vec4(kKindSun, 1.0f / kSunQuadRadii, 0.0f, 0.0f);
        _scratch.push_back(sprite);
    }
    UploadBatch(_additiveBatch, _scratch);

    _spriteShader->Use();
    _spriteShader->SetMat3("viewRot", frame.viewRot);
    _spriteShader->SetMat4("projection", frame.projection);
    _spriteShader->SetVec3("sunDir", sunDir);
    _spriteShader->SetFloat("sunTanRadius", static_cast<float>(std::tan(sun.angRadiusDeg * kDegToRad)));
    _spriteShader->SetFloat("sunCoverage", static_cast<float>(sky.sunCoverage));

    glm::mat3 starRotation(1.0f);
    {
        const Observer::Mat3 rotation = Observer::HorizonFromEquatorialJ2000(sky.julianDate, sky.site);
        for (int row = 0; row < 3; ++row) {
            for (int col = 0; col < 3; ++col) {
                starRotation[col][row] = static_cast<float>(rotation.m[row][col]); // glm is column-major
            }
        }
    }
    // Constellation lines go under the stars, so a star sits on top of the line ending at it.
    // They show once the sky is dark enough for their stars (limit ~3) and are full by ~5.
    EnsureConstellationLines();
    const float lineAlpha = 0.30f * glm::smoothstep(2.0f, 5.0f, limit);
    if (_constellationsVisible && _lineVertexCount > 0 && lineAlpha > 0.003f) {
        _lineShader->Use();
        _lineShader->SetMat3("viewRot", frame.viewRot);
        _lineShader->SetMat4("projection", frame.projection);
        _lineShader->SetMat3("starRotation", starRotation);
        _lineShader->SetVec4("lineColor", glm::vec4(0.45f, 0.62f, 0.95f, lineAlpha));
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
        glBindVertexArray(_lineVao.get());
        glDrawArrays(GL_LINES, 0, _lineVertexCount);
        glBindVertexArray(0);
        _spriteShader->Use();
    }

    // A telescope field reaches fainter stars than the eye (SetTelescopeGain); planets, the
    // constellation lines and the sky itself keep the naked-eye limit.
    const float starLimit = limit + _telescopeGain;
    _spriteShader->SetMat3("starRotation", starRotation);
    _spriteShader->SetFloat("limitMag", starLimit);
    _spriteShader->SetVec2("viewportPx", static_cast<float>(frame.viewportWidth), static_cast<float>(frame.viewportHeight));

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    DrawBatch(_starBatch, DrawnStarCount());
    if (extraStars) {
        extraStars(starRotation, starLimit);
        _spriteShader->Use();
        glEnable(GL_BLEND);
        glBlendFunc(GL_SRC_ALPHA, GL_ONE);
    }
    DrawBatch(_additiveBatch, _additiveBatch.count);

    // 3. The Moon, an alpha-blended lit disc so it hides what is behind it.
    _scratch.clear();
    {
        const float radius = static_cast<float>(std::tan(moon.angRadiusDeg * kDegToRad));
        SpriteInstance sprite;
        sprite.posSize = glm::vec4(toVec3(moon.apparentDir), radius * kMoonQuadMargin);
        sprite.color = glm::vec4(0.80f, 0.79f, 0.76f, 1.0f);
        sprite.params = glm::vec4(kKindMoon, 1.0f / kMoonQuadMargin, 0.0f, 0.0f);
        _scratch.push_back(sprite);
    }
    UploadBatch(_moonBatch, _scratch);
    // Orientation: surface normals come out in the horizon frame; the transpose of the body
    // axes (orthonormal) takes them to selenographic coordinates.
    glm::mat3 moonBodyFromHorizon(1.0f);
    for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
            moonBodyFromHorizon[col][row] = static_cast<float>(sky.moonBodyToHorizon.m[col][row]); // transpose
        }
    }
    _spriteShader->SetMat3("moonBodyFromHorizon", moonBodyFromHorizon);
    _spriteShader->SetBool("hasMoonTexture", moonTexture != 0);
    _spriteShader->SetVec3("moonTint", DiscTint(air, moon.apparentAltDeg, sky.site.altM));
    if (moonTexture != 0) {
        glActiveTexture(GL_TEXTURE0 + kMoonTextureUnit);
        glBindTexture(GL_TEXTURE_2D, moonTexture);
    }
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    DrawBatch(_moonBatch, _moonBatch.count);
    if (moonTexture != 0) {
        glBindTexture(GL_TEXTURE_2D, 0);
        glActiveTexture(GL_TEXTURE0);
    }

    glDisable(GL_BLEND);
    glDepthMask(GL_TRUE);
    glEnable(GL_DEPTH_TEST);
}
