#include "WasmExports.h"
#include "Application.h"
#include "JsBridge.h"
#include "QualitySettings.h"
#include "SimState.h"
#include "Solar_System/OrbitLayout.h"
#include "gfx/Shader.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <glm/glm.hpp>
#include <string>

#ifdef __EMSCRIPTEN__
#include "Solar_System/StarSystemCatalog.h"
#include "core/Log.h"
#include <exception>
#endif

namespace {
    Application* activeApplication = nullptr;

#ifdef __EMSCRIPTEN__
    // Settings written before the Application exists (or after it is gone) land here and
    // are dropped, as they were with the old global fallback.
    SimState& Sim() {
        static SimState fallback;
        return activeApplication ? activeApplication->GetSimState() : fallback;
    }

    // Used by the extern "C" exports below only; native builds have no JS to call them.
    float g_touchForward = 0.0f;
    float g_touchRight = 0.0f;
    float g_touchVertical = 0.0f;

    void ApplyMagneticFieldMode(int enabled) {
        if (activeApplication) {
            activeApplication->SetMagneticFieldsEnabled(enabled != 0);
        }
        NotifySettingsChanged("magneticFields");
        NotifySettingsChanged("magneticFieldMode");
    }
#endif
}

Application* GetActiveApplication() {
    return activeApplication;
}

void SetActiveApplication(Application* application) {
    activeApplication = application;
}

#ifdef __EMSCRIPTEN__
extern "C" {
    // Keep this small control surface as an explicit C ABI consumed through
    // cwrap. Structured JS values (conjunction, camera pose) are assembled in
    // web/src/wasmBridge.ts from these scalars — do not add GetFooX/Y/Z-style
    // exports for new payloads.
    //
    // Embind (--bind) is rejected for this control plane: camera pose and
    // conjunction are tiny tuples already covered by keepalives plus one
    // façade adapter each. Enabling embind would add a second ABI, extra link
    // size, and Closure/externs work without buying lists or settings structs.
    // If the web API grows to return planet lists or settings snapshots,
    // migrate those structured values to embind then; keep these scalars as
    // cwrap. See docs/plans/PORTING_GUIDE.md § JS control surface.
    // Heliocentric scene position, in double: on realistic scale a pose at Neptune needs
    // more digits than a float carries (see OrbitLayout's render origin).
    EMSCRIPTEN_KEEPALIVE void SetCameraPose(double x, double y, double z, float yaw, float pitch) {
        if (!activeApplication) return;
        if (activeApplication->IsObserveActive()) return; // Observe keeps the viewer on the ground
        activeApplication->SetCameraHeliocentricPose(glm::dvec3(x, y, z), yaw, pitch);
    }
    EMSCRIPTEN_KEEPALIVE void SetQualityPreset(int preset) {
        Sim().qualityPreset = (preset < 0 ? 0 : preset > 2 ? 2 : preset);
        if (activeApplication) {
            activeApplication->ApplyQualityPreset(Sim().qualityPreset);
        }
        NotifySettingsChanged("quality");
    }
    EMSCRIPTEN_KEEPALIVE int GetQualityPreset() {
        return Sim().qualityPreset;
    }
    EMSCRIPTEN_KEEPALIVE void SetTimeScale(float scale) {
        Sim().timeScale = glm::clamp(scale, 0.01f, 10000.0f);
        NotifySettingsChanged("timeScale");
    }
    EMSCRIPTEN_KEEPALIVE float GetTimeScale() {
        return Sim().timeScale;
    }
    EMSCRIPTEN_KEEPALIVE void SetPaused(bool paused) {
        Sim().timePaused = paused;
        NotifySettingsChanged("paused");
    }
    EMSCRIPTEN_KEEPALIVE int GetPaused() {
        return Sim().timePaused ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetSimulationEpoch(double julianDate) {
        OrbitLayout::SetJulianDate(julianDate);
        NotifySettingsChanged("simulationEpoch");
    }
    EMSCRIPTEN_KEEPALIVE double GetSimulationEpoch() {
        return OrbitLayout::GetJulianDate();
    }
    EMSCRIPTEN_KEEPALIVE void SetShadowQuality(int quality) {
        if (activeApplication) {
            activeApplication->ApplyShadowQuality(quality);
        } else {
            Sim().shadowQuality = std::clamp(quality, 0, 3);
        }
        NotifySettingsChanged("shadowQuality");
    }
    EMSCRIPTEN_KEEPALIVE int GetShadowQuality() {
        return Sim().shadowQuality;
    }
    EMSCRIPTEN_KEEPALIVE void SetTouchMovement(float forward, float right, float vertical) {
        g_touchForward = glm::clamp(forward, -1.0f, 1.0f);
        g_touchRight = glm::clamp(right, -1.0f, 1.0f);
        g_touchVertical = glm::clamp(vertical, -1.0f, 1.0f);
    }
    EMSCRIPTEN_KEEPALIVE void AddTouchLook(float deltaX, float deltaY) {
        if (activeApplication) {
            activeApplication->GetCamera().ProcessMouseMovement(deltaX, deltaY);
        }
    }
    EMSCRIPTEN_KEEPALIVE void AddTouchZoom(float delta) {
        if (activeApplication && std::abs(delta) > 0.0001f) {
            activeApplication->GetCamera().ProcessMouseScroll(delta);
        }
    }
    EMSCRIPTEN_KEEPALIVE int IsMobileWeb() {
        return Sim().isMobileWeb ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void FocusPlanet(int idx) {
        if (activeApplication) {
            activeApplication->FocusPlanetByIndex(idx);
        }
    }
    EMSCRIPTEN_KEEPALIVE void FocusMission(int idx) {
        if (activeApplication) {
            activeApplication->FocusMissionByIndex(idx);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetFocusedMissionIndex() {
        return activeApplication ? activeApplication->GetFocusedMissionIndex() : -1;
    }
    EMSCRIPTEN_KEEPALIVE int GetMissionCount() {
        return activeApplication ? activeApplication->GetMissionCount() : 0;
    }
    // Mission list / focused probe pose as JSON — same rationale as GetNextSkyEventJson:
    // one string keeps C++ authoritative instead of a GetProbeX/Y/Z scalar cluster.
    EMSCRIPTEN_KEEPALIVE const char* GetMissionCatalogJson() {
        static std::string json = "[]";
        json = activeApplication ? activeApplication->GetMissionCatalogJson() : "[]";
        return json.c_str();
    }
    // The last frame's profile (core/FrameProfile.h) for ?perf=1's HUD; each read also
    // restarts the "worst frame since the last read" window.
    EMSCRIPTEN_KEEPALIVE const char* GetFrameStatsJson() {
        static std::string json = "{}";
        json = activeApplication ? activeApplication->GetFrameStatsJson() : "{}";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE void SetGpuTimersEnabled(int enabled) {
        if (activeApplication) {
            activeApplication->SetGpuTimersEnabled(enabled != 0);
        }
    }
    // web/src/bootstrap.ts on webglcontextrestored, with the main loop still paused: rebuild
    // every GPU resource on the restored context (docs/ARCHITECTURE.md §7.8). 1 when the scene
    // can draw again, 0 when the restore failed (the page then offers a reload).
    EMSCRIPTEN_KEEPALIVE int OnContextRestored() {
        if (!activeApplication) {
            return 0;
        }
        try {
            activeApplication->RestoreGpuContext();
            return 1;
        } catch (const std::exception& error) {
            LOG_ERROR("GL", "context restore failed: %s", error.what());
            return 0;
        }
    }
    EMSCRIPTEN_KEEPALIVE const char* GetFocusedMissionJson() {
        static std::string json = R"({"valid":false})";
        json = activeApplication ? activeApplication->GetFocusedMissionJson() : R"({"valid":false})";
        return json.c_str();
    }
    // Flight planner (docs/ARCHITECTURE.md §14). Bodies are OrbitLayout indices (3 Earth,
    // 4 Mars, …); dates are Julian; the grid is row-major [tof][departure] inside the JSON.
    EMSCRIPTEN_KEEPALIVE const char* GetPorkchopJson(int fromBody, int toBody, double departureStartJd,
                                                     double departureSpanDays, double tofMinDays, double tofMaxDays,
                                                     int departureSteps, int tofSteps) {
        static std::string json = "{}";
        json = activeApplication
                   ? activeApplication->ComputePorkchop(fromBody, toBody, departureStartJd, departureSpanDays,
                                                        tofMinDays, tofMaxDays, departureSteps, tofSteps)
                   : "{}";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE int PlanTransfer(int fromBody, int toBody, double departureJd, double tofDays) {
        return activeApplication && activeApplication->PlanTransfer(fromBody, toBody, departureJd, tofDays) ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE int PlanFlightPreset(const char* id) {
        return id && activeApplication && activeApplication->PlanFlightPreset(id) ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void ClearFlight() {
        if (activeApplication) {
            activeApplication->ClearFlight();
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetFlightChase(int enabled) {
        if (activeApplication) {
            activeApplication->SetFlightChase(enabled != 0);
        }
    }
    EMSCRIPTEN_KEEPALIVE const char* GetFlightPlanJson() {
        static std::string json = R"({"ok":false})";
        json = activeApplication ? activeApplication->GetFlightPlanJson() : R"({"ok":false})";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetFlightStateJson() {
        static std::string json = R"({"valid":false})";
        json = activeApplication ? activeApplication->GetFlightStateJson() : R"({"valid":false})";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetFlightPresetsJson() {
        static std::string json = Application::GetFlightPresetsJson();
        return json.c_str();
    }
    // Star systems (docs/ARCHITECTURE.md §12). `id` is a resource/systems/index.json id;
    // focusIndex picks the landing body (-1: the system's Earth-like planet). 1 if the jump
    // started (Module['onSystemChanged'] reports its phases), 0 for an unknown id.
    EMSCRIPTEN_KEEPALIVE int LoadStarSystem(const char* id, int focusIndex) {
        if (!id) return 0;
        if (!activeApplication) {
            return 0;
        }
        return activeApplication->RequestSystemJump(id, focusIndex) ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE const char* GetActiveSystemId() {
        static std::string id;
        id = StarSystemCatalog::ActiveId();
        return id.c_str();
    }
    EMSCRIPTEN_KEEPALIVE int IsSystemJumpActive() {
        return activeApplication && activeApplication->IsSystemJumpActive() ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetOrbitScaleMode(int mode) {
        if (activeApplication) {
            activeApplication->ApplyOrbitScaleMode(mode);
        } else {
            OrbitLayout::SetScaleMode(mode == 1 ? OrbitLayout::ScaleMode::Realistic : OrbitLayout::ScaleMode::Compressed);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetOrbitScaleMode() {
        return static_cast<int>(OrbitLayout::GetScaleMode());
    }
    EMSCRIPTEN_KEEPALIVE int GetNearestPlanetIndex() {
        return activeApplication ? activeApplication->GetNearestPlanetIndexForJs() : -1;
    }
    EMSCRIPTEN_KEEPALIVE int GetFocusedPlanetIndex() {
        return activeApplication ? activeApplication->GetFocusedPlanetIndex() : -1;
    }
    EMSCRIPTEN_KEEPALIVE float GetPlanetSceneDistance(int idx) {
        idx = std::clamp(idx, 0, OrbitLayout::BodyCount() - 1);
        return OrbitLayout::GetSceneDistance(static_cast<OrbitLayout::Body>(idx));
    }
    // Next inner-planet conjunction at the current epoch, as four scalars.
    // JS assembles { valid, bodyA, bodyB, julianDate, separationDeg } in
    // SolarSystemRuntime.getNextConjunction() — no extra cwrap and no Embind.
    EMSCRIPTEN_KEEPALIVE double GetNextConjunctionJulianDate() {
        if (!activeApplication) return 0.0;
        const auto& next = activeApplication->GetNextConjunction();
        return next.valid ? next.julianDate : 0.0;
    }
    EMSCRIPTEN_KEEPALIVE int GetNextConjunctionBodyA() {
        if (!activeApplication) return -1;
        const auto& next = activeApplication->GetNextConjunction();
        return next.valid ? next.bodyA : -1;
    }
    EMSCRIPTEN_KEEPALIVE int GetNextConjunctionBodyB() {
        if (!activeApplication) return -1;
        const auto& next = activeApplication->GetNextConjunction();
        return next.valid ? next.bodyB : -1;
    }
    EMSCRIPTEN_KEEPALIVE double GetNextConjunctionSeparationDeg() {
        if (!activeApplication) return -1.0;
        const auto& next = activeApplication->GetNextConjunction();
        return next.valid ? next.separationDeg : -1.0;
    }
    // Next sky event of any kind, as one JSON object. This is deliberately NOT four more
    // GetFooX scalars: an event carries a kind tag and a body pair whose meaning depends on
    // that tag, so a scalar-per-field surface would push the assembly rules into JS and
    // break the moment a new kind lands. One string keeps the C++ struct authoritative and
    // still costs a single cwrap — see the ABI note at the top of this block.
    //
    // The buffer is function-local static: JS copies it out inside cwrap's UTF8ToString
    // before any other call can run, since the whole control surface is synchronous.
    EMSCRIPTEN_KEEPALIVE const char* GetNextSkyEventJson() {
        static std::string json;
        if (!activeApplication) {
            json = R"({"valid":false})";
            return json.c_str();
        }

        const SkyEvents::SkyEvent& event = activeApplication->GetNextSkyEvent();
        if (!event.valid) {
            json = R"({"valid":false})";
            return json.c_str();
        }

        char buffer[320];
        std::snprintf(buffer, sizeof(buffer),
                      R"({"valid":true,"kind":"%s","bodyA":%d,"bodyB":%d,"bodyAName":"%s",)"
                      R"("bodyBName":"%s","julianDate":%.6f,"missDeg":%.6f,"limitDeg":%.6f})",
                      SkyEvents::EventKindSlug(event.kind), event.bodyA, event.bodyB,
                      SkyEvents::BodyName(event.bodyA), SkyEvents::BodyName(event.bodyB),
                      event.julianDate, event.missDeg, event.limitDeg);
        json = buffer;
        return json.c_str();
    }
    // Observe mode (camera on Earth at a lat/lon, sky from Observer::ComputeSky). The state is
    // one JSON string for the same reason as GetNextSkyEventJson; the setters stay scalar.
    // Mode and site changes notify "observeMode" / "observeSite" / "observeTimeRate" /
    // "observeConstellations".
    EMSCRIPTEN_KEEPALIVE void SetObserveMode(int enabled) {
        if (activeApplication) {
            activeApplication->SetObserveMode(enabled != 0);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetObserveMode() {
        return activeApplication && activeApplication->IsObserveActive() ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetObserverSite(double latDeg, double lonDeg, double altM) {
        if (activeApplication) {
            activeApplication->SetObserverSite(latDeg, lonDeg, altM);
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetObserveView(float azimuthDeg, float elevationDeg) {
        if (activeApplication) {
            activeApplication->SetObserveView(azimuthDeg, elevationDeg);
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetObserveFov(float fovDeg) {
        if (activeApplication) {
            activeApplication->SetObserveFov(fovDeg);
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetObserveTimeRate(double rate) {
        if (activeApplication) {
            activeApplication->SetObserveTimeRate(rate);
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetObserveConstellations(int visible) {
        if (activeApplication) {
            activeApplication->SetObserveConstellations(visible != 0);
        }
    }
    EMSCRIPTEN_KEEPALIVE const char* GetObserveStateJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetObserveStateJson() : R"({"active":false})";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE void SetOrbitLines(int enabled) {
        if (activeApplication) {
            activeApplication->SetOrbitLinesEnabled(enabled != 0);
        }
        NotifySettingsChanged("orbitLines");
    }
    EMSCRIPTEN_KEEPALIVE int GetOrbitLines() {
        return activeApplication && activeApplication->GetOrbitLinesEnabled() ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetMagneticFields(int enabled) {
        ApplyMagneticFieldMode(enabled);
    }
    EMSCRIPTEN_KEEPALIVE int GetMagneticFields() {
        return activeApplication && activeApplication->GetMagneticFieldsEnabled() ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetMagneticFieldMode(int enabled) {
        ApplyMagneticFieldMode(enabled);
    }
    EMSCRIPTEN_KEEPALIVE int GetMagneticFieldMode() {
        return activeApplication && activeApplication->GetMagneticFieldsEnabled() ? 1 : 0;
    }

    // --- Space weather (SpaceWeatherController.cpp, docs/ARCHITECTURE.md §13) ---
    // Application notifies "solarWind" / "kpOverride" / "timeScale" / "simulationEpoch" itself.
    EMSCRIPTEN_KEEPALIVE void SetSolarWind(int enabled) {
        if (activeApplication) {
            activeApplication->SetSolarWindEnabled(enabled != 0);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetSolarWind() {
        return activeApplication && activeApplication->GetSolarWindEnabled() ? 1 : 0;
    }
    // Below 0: Kp from the wind; 0–9 holds every auroral oval there.
    EMSCRIPTEN_KEEPALIVE void SetKpOverride(double kp) {
        if (activeApplication) {
            activeApplication->SetKpOverride(kp);
        }
    }
    EMSCRIPTEN_KEEPALIVE double GetKpOverride() {
        return activeApplication ? activeApplication->GetKpOverride() : -1.0;
    }
    EMSCRIPTEN_KEEPALIVE void LaunchCmeNow() {
        if (activeApplication) {
            activeApplication->LaunchCmeNow();
        }
    }
    // A CME catalog index (GetSpaceWeatherJson's nextStorm / lastStorm .index); 1 if it played.
    EMSCRIPTEN_KEEPALIVE int PlaySpaceWeatherEvent(int index) {
        return activeApplication && activeApplication->PlaySpaceWeatherEvent(index) ? 1 : 0;
    }
    // `&cme=2003-10-29T06:00Z`: the date to that UTC instant with the wind on; 1 if it parsed.
    EMSCRIPTEN_KEEPALIVE int JumpToSpaceWeatherDate(const char* isoUtc) {
        return activeApplication && isoUtc && activeApplication->JumpToSpaceWeatherDate(isoUtc) ? 1 : 0;
    }
    // The real sky (docs/ARCHITECTURE.md §15). A click on the canvas at backing-store pixel
    // (x, y), origin top-left: the card arrives through Module['onSkyObjectPicked'] a frame or
    // two later. The star field's mode is -1 auto (on outside Sol), 0 off, 1 on.
    EMSCRIPTEN_KEEPALIVE void PickSkyObject(double x, double y) {
        if (activeApplication) {
            activeApplication->PickSkyObject(static_cast<float>(x), static_cast<float>(y));
        }
    }
    EMSCRIPTEN_KEEPALIVE void ClearSkySelection() {
        if (activeApplication) {
            activeApplication->ClearSkySelection();
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetRealStarField(int mode) {
        if (activeApplication) {
            activeApplication->SetRealStarField(mode);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetRealStarField() {
        return activeApplication ? activeApplication->GetRealStarField() : -1;
    }
    EMSCRIPTEN_KEEPALIVE void SetRealSmallBodies(int enabled) {
        if (activeApplication) {
            activeApplication->SetRealSmallBodies(enabled != 0);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetRealSmallBodies() {
        return activeApplication && activeApplication->GetRealSmallBodies() ? 1 : 0;
    }
    EMSCRIPTEN_KEEPALIVE const char* GetSkyCatalogJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetSkyCatalogJson() : "{}";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetNextNeoFlybyJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetNextNeoFlybyJson() : R"({"valid":false,"loaded":false})";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetSpaceWeatherJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetSpaceWeatherJson() : R"({"sol":false})";
        return json.c_str();
    }

    // --- WebXR stereo control surface ---
    EMSCRIPTEN_KEEPALIVE void SetXrSessionActive(int active) {
        if (!activeApplication) {
            return;
        }
        activeApplication->SetXrActive(active != 0);
        if (active) {
            emscripten_pause_main_loop();
        } else {
            emscripten_resume_main_loop();
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetXrBaseLayerFramebuffer(int framebuffer) {
        if (activeApplication) {
            activeApplication->SetXrBaseLayerFramebuffer(static_cast<unsigned int>(framebuffer < 0 ? 0 : framebuffer));
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetXrEyeCount(int count) {
        if (activeApplication) {
            activeApplication->SetXrEyeCount(count);
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetXrEyeViewport(int eye, int x, int y, int width, int height) {
        if (activeApplication) {
            activeApplication->SetXrEyeViewport(eye, x, y, width, height);
        }
    }
    EMSCRIPTEN_KEEPALIVE float* GetXrMatrixScratch() {
        return activeApplication ? activeApplication->GetXrMatrixScratch() : nullptr;
    }
    EMSCRIPTEN_KEEPALIVE void CommitXrEyeMatrices(int eye) {
        if (activeApplication) {
            activeApplication->CommitXrEyeMatrices(eye);
        }
    }
    EMSCRIPTEN_KEEPALIVE void RunXrFrame() {
        if (activeApplication) {
            activeApplication->RunOneFrame();
        }
    }
    EMSCRIPTEN_KEEPALIVE void SetXrControllerRay(int hand, float ox, float oy, float oz, float dx, float dy,
                                                 float dz, int visible) {
        if (activeApplication) {
            activeApplication->SetXrControllerRay(hand, ox, oy, oz, dx, dy, dz, visible);
        }
    }
    // Render-frame camera position (relative to the render origin, which follows the camera,
    // so about zero between frames). webxr.ts composes the eye views from it, so it must be
    // the frame the scene is drawn in; deep links and tours read GetCameraHeliocentric*.
    EMSCRIPTEN_KEEPALIVE float GetCameraPositionX() {
        return activeApplication ? activeApplication->CameraRenderPosition().x : 0.0f;
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraPositionY() {
        return activeApplication ? activeApplication->CameraRenderPosition().y : 0.0f;
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraPositionZ() {
        return activeApplication ? activeApplication->CameraRenderPosition().z : 0.0f;
    }
    EMSCRIPTEN_KEEPALIVE double GetCameraHeliocentricX() {
        return activeApplication ? activeApplication->GetCameraHeliocentricPosition().x : 0.0;
    }
    EMSCRIPTEN_KEEPALIVE double GetCameraHeliocentricY() {
        return activeApplication ? activeApplication->GetCameraHeliocentricPosition().y : 0.0;
    }
    EMSCRIPTEN_KEEPALIVE double GetCameraHeliocentricZ() {
        return activeApplication ? activeApplication->GetCameraHeliocentricPosition().z : 0.0;
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraYaw() {
        return activeApplication ? activeApplication->GetCamera().GetYaw() : -90.0f;
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraPitch() {
        return activeApplication ? activeApplication->GetCamera().GetPitch() : 0.0f;
    }
    EMSCRIPTEN_KEEPALIVE void SetCameraRoll(float roll) {
        if (activeApplication) {
            activeApplication->GetCamera().SetRoll(roll);
        }
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraRoll() {
        return activeApplication ? activeApplication->GetCamera().GetRoll() : 0.0f;
    }
    // Vertical field of view in degrees, within the fly camera's 1–45 zoom range.
    EMSCRIPTEN_KEEPALIVE void SetCameraFov(float fovDeg) {
        if (activeApplication) {
            activeApplication->GetCamera().SetZoom(fovDeg);
        }
    }
    EMSCRIPTEN_KEEPALIVE float GetCameraFov() {
        return activeApplication ? activeApplication->GetCamera().GetZoom() : 45.0f;
    }

    // --- Timelines and capture (web/src/timeline.ts, web/src/capture.ts) ---
    // A timeline drives the date with this rather than SetSimulationEpoch. Spins are
    // functions of the date, so both land on the same pose; this one sends no settings
    // notification: it runs every frame, and the timeline panel shows the date itself.
    EMSCRIPTEN_KEEPALIVE void AdvanceSimulationTo(double julianDate) {
        OrbitLayout::SetJulianDate(julianDate);
    }
    // Bodies and probes at the current date and scale, one JSON string for the same reason
    // as GetNextSkyEventJson: {"jd","scale","bodies":[[x,y,z,radius]|null…],"missions":[…]}.
    EMSCRIPTEN_KEEPALIVE const char* GetSceneStateJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetSceneStateJson() : R"({"jd":0,"scale":0,"bodies":[],"missions":[]})";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetBodyCatalogJson() {
        static std::string json;
        json = activeApplication ? activeApplication->GetBodyCatalogJson() : "[]";
        return json.c_str();
    }
    EMSCRIPTEN_KEEPALIVE const char* GetSurfaceJson(int bodyIndex, double dx, double dy, double dz) {
        static char json[160];
        const glm::dvec3 direction(dx, dy, dz);
        const Application::SurfacePoint surface = activeApplication
            ? activeApplication->SurfaceAlong(bodyIndex, direction)
            : Application::SurfacePoint{0.0, direction};
        std::snprintf(json, sizeof(json), R"({"radius":%.17g,"normal":[%.17g,%.17g,%.17g]})", surface.radius,
                      surface.normal.x, surface.normal.y, surface.normal.z);
        return json;
    }
    EMSCRIPTEN_KEEPALIVE void PreloadBodySystem(int bodyIndex) {
        if (activeApplication) {
            activeApplication->PreloadBodySystem(bodyIndex);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetPendingAssetCount() {
        return activeApplication ? activeApplication->PendingAssetCount() : 0;
    }
    EMSCRIPTEN_KEEPALIVE void SetHudOverlays(int mask) {
        if (activeApplication) {
            activeApplication->SetHudOverlays(mask);
        }
    }
    EMSCRIPTEN_KEEPALIVE int GetHudOverlays() {
        return activeApplication ? activeApplication->GetHudOverlays() : 15;
    }
    // Offline capture: the browser's main loop stops (as for WebXR) and JS draws each frame
    // with StepCaptureFrame, a fixed step of the animation clock, at width × height (0 keeps
    // the canvas size).
    EMSCRIPTEN_KEEPALIVE int BeginCapture(int width, int height) {
        if (!activeApplication || activeApplication->IsXrActive()) {
            return 0;
        }
        activeApplication->BeginCapture(width, height);
        emscripten_pause_main_loop();
        return 1;
    }
    EMSCRIPTEN_KEEPALIVE void StepCaptureFrame(double deltaSeconds) {
        if (activeApplication) {
            activeApplication->StepCaptureFrame(deltaSeconds);
        }
    }
    EMSCRIPTEN_KEEPALIVE void EndCapture() {
        if (activeApplication && activeApplication->IsCaptureActive()) {
            activeApplication->EndCapture();
            emscripten_resume_main_loop();
        }
    }
    // Dev-only shader hot reload (web/src/shaderReload.ts): the page lists the files every
    // live program was built from, rewrites them in MEMFS, then asks for a rebuild of the
    // programs whose files changed. Returns how many were replaced.
    EMSCRIPTEN_KEEPALIVE const char* GetShaderSourceFiles() {
        static std::string files;
        files.clear();
        for (const std::string& file : Shader::LiveSourceFiles()) {
            files += file;
            files += '\n';
        }
        return files.c_str();
    }
    EMSCRIPTEN_KEEPALIVE int ReloadShaders() {
        return Shader::ReloadChanged();
    }
    // Test hook (web/e2e/fatalErrors.spec.ts): a real Wasm abort, the path an out-of-memory
    // std::bad_alloc or a failed check takes, so the page's fatal panel can be checked against it.
    EMSCRIPTEN_KEEPALIVE void DebugAbort() {
        std::abort();
    }
}

#ifdef __EMSCRIPTEN__
float GetTouchForward() {
    return g_touchForward;
}

float GetTouchRight() {
    return g_touchRight;
}

float GetTouchVertical() {
    return g_touchVertical;
}
#endif
#endif
