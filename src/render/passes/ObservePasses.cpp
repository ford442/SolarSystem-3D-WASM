// Observe-mode drawing on the Renderer side: view setup for the ObserveSky pass and the
// text overlay (compass, body names, readout). The sky itself is Solar_System/ObserveSky.cpp.
#include "Renderer.h"
#include "FrameContext.h"
#include "gfx/rhi/CommandList.h"
#include "astro/SeatedView.h"
#include "astro/Observer.h"
#include "astro/StarCatalog.h"
#include "gfx/GlPlatform.h"
#include "render/TextRenderer.h"
#include "Solar_System/Atmosphere.h"
#include "Solar_System/AtmosphereModel.h"
#include "Solar_System/ObserveSky.h"
#include "Solar_System/BodyCatalog.h"
#include "Solar_System/OrbitLayout.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <ios>
#include <iomanip>
#include <sstream>
#include <string>

namespace {

constexpr float kSkyNear = 0.1f;
constexpr float kSkyFar = 10.0f;
constexpr double kDegToRad = 3.14159265358979323846 / 180.0;
// The catalog exposure is tuned for the limit seen from space, where a grazing ray crosses far
// more air than a ground observer's zenith ray. From inside the shell the eye adapts to the
// sky itself, so it is raised by this display factor (no new bake: exposure is not in the LUTs).
constexpr float kGroundExposureScale = 3.0f;

std::wstring widen(const std::string& ascii) {
    return std::wstring(ascii.begin(), ascii.end());
}

std::wstring formatCoordinate(double value, wchar_t positive, wchar_t negative) {
    std::wostringstream out;
    out << std::fixed << std::setprecision(2) << std::fabs(value) << L' ' << (value < 0.0 ? negative : positive);
    return out.str();
}

} // namespace

void Renderer::ObserveSkyPass(rhi::CommandList& /*cmd*/, int view) {
    RenderObserveSky(View(view));
}

void Renderer::ObserveHud(rhi::CommandList& /*cmd*/) {
    RenderObserveHud(View(0));
}

void Renderer::RenderObserveSky(const FrameContext& ctx) {
    if (!_observeSky || !ctx.scene.observeSky) {
        return;
    }

    ObserveSky::Frame frame;
    if (ctx.xr) {
        // Seated: the headset gives pitch/roll/yaw within the room; the camera's yaw (changed by a
        // snap turn) is the sky heading the room's forward faces. Pitch is the viewer's own head.
        frame.viewRot = SeatedView::ViewRotation(glm::mat3(ctx.view.view), ctx.view.yawDeg + 90.0f);
        frame.projection = ctx.view.projection;
    } else {
        frame.viewRot = glm::mat3(ctx.view.view); // rotation only: the sky is at infinity
        frame.projection = glm::perspective(glm::radians(ctx.view.zoomDeg), ctx.view.aspect, kSkyNear, kSkyFar);
    }
    frame.viewportWidth = ctx.view.viewport.z;
    frame.viewportHeight = ctx.view.viewport.w;
    _observeFrame = frame;

    // Daytime sky: Earth's LUT atmosphere from inside the shell, on the presets that run the
    // physical path for the planets too (_pbrAtmosphereSteps is 0 on Low); else the gradient.
    ObserveSky::Air air;
    const ObserveSky::Air* airPtr = nullptr;
    if (const Atmosphere* earthAir = ctx.scene.observeEarthAtmosphere; earthAir && _pbrAtmosphereSteps > 0) {
        air.transmittanceLut = earthAir->GetTransmittanceLut();
        air.multiScatteringLut = earthAir->GetMultiScatteringLut();
        air.params = AtmosphereModel::FromCatalog(earthAir->GetRow().physical);
        air.exposure = earthAir->GetRow().physical.exposure * kGroundExposureScale;
        air.steps = _pbrAtmosphereSteps;
        airPtr = &air;
    }
    // Earth's aurora overhead: the oval the orbit view's shell draws (docs/ARCHITECTURE.md §13).
    ObserveSky::Aurora aurora;
    const ObserveSky::Aurora* auroraPtr = nullptr;
    const SpaceWeatherFrame::Body* earth =
        ctx.scene.spaceWeather ? ctx.scene.spaceWeather->Find(static_cast<int>(OrbitLayout::Body::Earth)) : nullptr;
    if (const BodyCatalog::AuroraRow* row = BodyCatalog::FindAurora("earth"); earth && row) {
        aurora.ovalRad = earth->ovalRad;
        aurora.bottom = earth->shellBottom;
        aurora.top = earth->shellTop;
        aurora.kp = earth->kp;
        aurora.brightness = row->brightness;
        aurora.time = static_cast<float>(ctx.sim.animationSeconds);
        aurora.mode = ctx.scene.spaceWeather->auroraMode;
        aurora.colorLow = glm::vec3(row->colorLow.r, row->colorLow.g, row->colorLow.b);
        aurora.colorHigh = glm::vec3(row->colorHigh.r, row->colorHigh.g, row->colorHigh.b);
        aurora.colorEdge = glm::vec3(row->colorEdge.r, row->colorEdge.g, row->colorEdge.b);
        auroraPtr = &aurora;
    }
    _observeSky->SetConstellationsVisible(ctx.scene.observe && ctx.scene.observe->constellations);
    _observeSky->SetTelescopeGain(ctx.xr ? 0.0f : ObserveSky::TelescopeGain(ctx.view.zoomDeg));
    ObserveSky::ExtraStars deepStars;
    if (ctx.scene.starField && !ctx.scene.starField->observe.empty() && _skyCatalog) {
        deepStars = [this, &ctx](const glm::mat3& starRotation, float limitMag) {
            DrawObserveDeepStars(ctx, starRotation, limitMag);
        };
    }
    _observeSky->Render(*ctx.scene.observeSky, frame, ctx.scene.observeMoonTexture, airPtr, auroraPtr, deepStars);

#ifdef __EMSCRIPTEN__
    if (ctx.xr) {
        // The 2D HUD cannot go in a headset, but the labels are world-anchored: draw them per eye,
        // grown with the eye's resolution so they stay legible.
        const float textScale = glm::clamp(static_cast<float>(frame.viewportHeight) / 720.0f, 1.0f, 2.5f);
        RenderObserveLabels(ctx, static_cast<float>(frame.viewportWidth), static_cast<float>(frame.viewportHeight),
                            textScale);
    }
#endif
}

void Renderer::RenderObserveLabels(const FrameContext& ctx, float width, float height, float textScale) {
    if (!_textRenderer || !_mainTextShader || !ctx.scene.observeSky) {
        return;
    }

    const Observer::Sky& sky = *ctx.scene.observeSky;

    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    _mainTextShader->Use();
    _mainTextShader->SetMat4("projection", glm::ortho(0.0f, width, 0.0f, height));
    _mainTextShader->SetBool("is3D", false);

    // Compass points on the horizon.
    struct Cardinal {
        const wchar_t* label;
        glm::vec3 dir;
    };
    const Cardinal cardinals[] = {
        {L"N", {0.0f, 0.0f, -1.0f}},
        {L"E", {1.0f, 0.0f, 0.0f}},
        {L"S", {0.0f, 0.0f, 1.0f}},
        {L"W", {-1.0f, 0.0f, 0.0f}},
    };
    const glm::vec3 compassColor(0.95f, 0.80f, 0.45f);
    for (const Cardinal& cardinal : cardinals) {
        glm::vec2 px;
        const glm::vec3 raised = glm::normalize(cardinal.dir + glm::vec3(0.0f, 0.035f, 0.0f));
        if (ObserveSky::ProjectToPixels(raised, _observeFrame, px) && px.x > 0.0f && px.x < width && px.y > 0.0f &&
            px.y < height) {
            _textRenderer->Render(*_mainTextShader, std::wstring(cardinal.label), px.x - 8.0f * textScale, px.y,
                                  0.7f * textScale, compassColor);
        }
    }

    // Body names next to whatever is actually visible.
    const float limit = ObserveSky::EffectiveLimitingMagnitude(sky);
    const glm::vec3 labelColor(0.80f, 0.88f, 1.0f);
    for (int slot = 0; slot < Observer::kSkyBodyCount; ++slot) {
        const Observer::SkyBody& body = sky.bodies[slot];
        if (body.apparentAltDeg < -0.5) {
            continue;
        }
        if (slot >= Observer::kSkyMercury && static_cast<float>(body.magnitude + body.extinctionMag) > limit + 0.5f) {
            continue;
        }
        glm::vec2 px;
        const glm::vec3 dir(static_cast<float>(body.apparentDir[0]), static_cast<float>(body.apparentDir[1]),
                            static_cast<float>(body.apparentDir[2]));
        if (ObserveSky::ProjectToPixels(dir, _observeFrame, px) && px.x > 0.0f && px.x < width && px.y > 0.0f &&
            px.y < height) {
            // Clear of the disc when a narrow field makes it big (the Moon at a few degrees, planets
            // in a telescope field): the label sits off its upper-right edge.
            const float discPx = static_cast<float>(std::tan(body.angRadiusDeg * kDegToRad)) * 0.5f *
                                 _observeFrame.projection[1][1] * static_cast<float>(_observeFrame.viewportHeight);
            const float offset = std::max(12.0f * textScale, 0.71f * discPx + 4.0f * textScale);
            _textRenderer->Render(*_mainTextShader, widen(body.name), px.x + offset, px.y + offset, 0.35f * textScale,
                                  labelColor);
        }
    }

    // Names of the brightest catalog stars that are actually drawn and above the sky glow.
    if (_observeSky) {
        const StarCatalog::Catalog& catalog = _observeSky->Stars();
        const int drawn = _observeSky->DrawnStarCount();
        const Observer::Mat3 toHorizon = Observer::HorizonFromEquatorialJ2000(sky.julianDate, sky.site);
        const glm::vec3 starLabelColor(0.62f, 0.72f, 0.92f);
        constexpr float kStarLabelMaxMagnitude = 1.9f;
        for (const auto& [index, name] : catalog.names) {
            if (index >= drawn) {
                continue;
            }
            const StarCatalog::Star& star = catalog.stars[static_cast<size_t>(index)];
            if (star.vmag > kStarLabelMaxMagnitude || star.vmag > limit - 0.5f) {
                continue;
            }
            const double ra = star.raDeg * kDegToRad;
            const double dec = star.decDeg * kDegToRad;
            const double equatorial[3] = {std::cos(dec) * std::cos(ra), std::cos(dec) * std::sin(ra), std::sin(dec)};
            double geometric[3], horizon[3];
            toHorizon.Apply(equatorial, geometric);
            Observer::RefractDirection(geometric, horizon); // where observeSprite.vs draws it
            if (horizon[1] < 0.0) {
                continue;
            }
            const double apparentAltDeg = std::asin(std::clamp(horizon[1], -1.0, 1.0)) / kDegToRad;
            if (star.vmag + Observer::ExtinctionMagnitudes(apparentAltDeg) > limit - 0.5f) {
                continue;
            }
            glm::vec2 px;
            const glm::vec3 dir(static_cast<float>(horizon[0]), static_cast<float>(horizon[1]),
                                static_cast<float>(horizon[2]));
            if (ObserveSky::ProjectToPixels(dir, _observeFrame, px) && px.x > 0.0f && px.x < width && px.y > 0.0f &&
                px.y < height) {
                _textRenderer->Render(*_mainTextShader, widen(name), px.x + 8.0f * textScale, px.y + 8.0f * textScale,
                                      0.3f * textScale, starLabelColor);
            }
        }
    }

    glDisable(GL_BLEND);
}

void Renderer::RenderObserveHud(const FrameContext& ctx) {
    if (!_textRenderer || !_mainTextShader || !ctx.scene.observeSky || !ctx.scene.observe) {
        return;
    }

    const float width = static_cast<float>(ctx.display.x);
    const float height = static_cast<float>(ctx.display.y);
    const Observer::Sky& sky = *ctx.scene.observeSky;
    const ObserveState& observe = *ctx.scene.observe;

    RenderObserveLabels(ctx, width, height, 1.0f);

    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    // Readout.
    const glm::vec3 textColor(0.98431f, 0.80784f, 0.69412f);
    {
        std::wostringstream line;
        line << L"Observe  " << formatCoordinate(observe.site.latDeg, L'N', L'S') << L"  "
             << formatCoordinate(observe.site.lonDeg, L'E', L'W') << L"  UTC "
             << widen(Observer::FormatUtc(OrbitLayout::GetJulianDate())) << L"  ";
        if (ctx.sim.timePaused) {
            line << L"paused";
        } else {
            line << L"x" << static_cast<long long>(observe.timeRate);
        }
        _textRenderer->Render(*_mainTextShader, line.str(), 0.01f * width, 0.95f * height, 0.35f, textColor);
    }
    {
        const Observer::SkyBody& sun = sky.bodies[Observer::kSkySun];
        const Observer::SkyBody& moon = sky.bodies[Observer::kSkyMoon];
        std::wostringstream line;
        line << std::fixed << std::setprecision(0) << L"Az " << std::fmod(ctx.view.yawDeg + 450.0f, 360.0f) << L"  Alt "
             << ctx.view.pitchDeg << L"  FOV " << std::setprecision(ctx.view.zoomDeg < 10.0f ? 2 : 0)
             << ctx.view.zoomDeg << L"   Sun " << std::setprecision(1) << sun.altDeg << L"  Moon " << moon.altDeg
             << L" (" << std::setprecision(0) << moon.illuminatedFraction * 100.0 << L"% lit)";
        if (sky.sunCoverage > 0.001) {
            line << (sky.sunCoverage >= 0.9999 ? std::wstring(L"   TOTAL ECLIPSE")
                                               : std::wstring(L"   Eclipse ") +
                                                     std::to_wstring(static_cast<int>(sky.sunCoverage * 100.0)) + L"%");
        }
        _textRenderer->Render(*_mainTextShader, line.str(), 0.01f * width, 0.925f * height, 0.35f, textColor);
    }
    _textRenderer->Render(*_mainTextShader, std::wstring(L"Visualization, not an almanac.  (O: back to Explore)"),
                          0.01f * width, 0.02f * height, 0.35f, textColor);

    glDisable(GL_BLEND);
}

int Renderer::ObserveConstellationSegments() const {
    return _observeSky ? _observeSky->ConstellationSegmentCount() : 0;
}

int Renderer::ObserveStarsDrawn() const {
    return _observeSky ? _observeSky->DrawnStarCount() : 0;
}
