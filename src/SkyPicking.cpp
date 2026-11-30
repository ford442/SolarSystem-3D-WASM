// Application's side of the real sky (docs/ARCHITECTURE.md §15): the click → id-buffer pick →
// card round trip, the procedural belt giving way to the real one, and the JSON the page reads.
// The catalogues themselves are SmallBodyController's and StarFieldController's.
#include "Application.h"
#include "JsBridge.h"
#include "QualitySettings.h"
#include "Solar_System/AsteroidField.h"
#include "Solar_System/OrbitLayout.h"
#include "astro/SkyCards.h"
#include "core/Log.h"
#include "render/SkyPick.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <string>
#include <utility>

void Application::PickSkyObject(float x, float y) {
    // Page coordinates come top-left; GL's window pixels bottom-left.
    _renderer.RequestSkyPick(glm::vec2(x, static_cast<float>(_displayHeight) - y));
}

void Application::ClearSkySelection() {
    _smallBodies.Select(-1, 0);
    _starField.Select(-1, 0);
}

void Application::ApplyRealBelt() {
    // The belts exist in Sol only (UpdateScene and BuildFrameSnapshot skip them elsewhere).
    const QualityTierSettings settings = GetQualitySettings(_simState.qualityPreset, _simState.isMobileWeb);
    if (_asteroidField) {
        // Comets and their tails stay: they are drawn by the same field with no rocks.
        _asteroidField->SetInstanceCount(_smallBodies.ReplacesBelt() ? 0 : settings.asteroidInstanceCount);
    }
    if (_kuiperField) {
        _kuiperField->SetInstanceCount(_smallBodies.ReplacesKuiper() ? 0 : settings.kuiperInstanceCount);
    }
}

void Application::PollSkyPick() {
    ++_framesRun;
#ifndef __EMSCRIPTEN__
    // SOLARSYSTEM_PICK=x,y[,frame]: a scripted click for native checks (pixels from the top-left).
    static bool read = false;
    if (!read) {
        read = true;
        if (const char* value = std::getenv("SOLARSYSTEM_PICK")) {
            float x = 0.0f, y = 0.0f;
            int frame = 120;
            const int n = std::sscanf(value, "%f,%f,%d", &x, &y, &frame);
            if (n >= 2) {
                _scriptedPick = {true, x, y, frame};
            }
        }
    }
    if (_scriptedPick.armed && _framesRun >= _scriptedPick.frame) {
        _scriptedPick.armed = false;
        LOG_INFO("SkyPick", "scripted pick at (%.0f, %.0f)", static_cast<double>(_scriptedPick.x),
                 static_cast<double>(_scriptedPick.y));
        PickSkyObject(_scriptedPick.x, _scriptedPick.y);
    }
#endif
    const std::optional<std::uint32_t> id = _renderer.TakeSkyPickResult();
    if (!id) {
        return;
    }
    const auto deliver = [this](std::string json) {
        _lastSkyPickJson = std::move(json);
        LOG_INFO("SkyPick", "%s", _lastSkyPickJson.c_str());
        NotifySkyObjectPicked(_lastSkyPickJson.c_str());
    };
    const SkyPick::Hit hit = SkyPick::Decode(*id);
    ClearSkySelection();
    switch (hit.kind) {
        case SkyPick::Kind::SmallBody:
            _smallBodies.Select(static_cast<int>(hit.slot), hit.row);
            _smallBodies.Describe(hit.slot, hit.row, deliver);
            break;
        case SkyPick::Kind::Star:
            _starField.Select(static_cast<int>(hit.slot), hit.row);
            _starField.Describe(hit.slot, hit.row, deliver);
            break;
        case SkyPick::Kind::None: deliver(SkyCards::NoneJson()); break;
    }
}

std::string Application::GetSkyCatalogJson() const {
    return "{\"smallBodies\":" + _smallBodies.StatsJson() + ",\"stars\":" + _starField.StatsJson() +
           ",\"lastPick\":" + (_lastSkyPickJson.empty() ? std::string("null") : _lastSkyPickJson) + "}";
}

std::string Application::GetNextNeoFlybyJson() {
    return _smallBodies.NextFlybyJson(OrbitLayout::GetJulianDate());
}
