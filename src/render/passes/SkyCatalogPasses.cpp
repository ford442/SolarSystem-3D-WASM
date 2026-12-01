// The real sky's passes (docs/ARCHITECTURE.md §15): `star-field` (Gaia/Hipparcos behind the
// scene in Explore, re-projected from another star system), `small-bodies` (the MPC
// population solved on the GPU for the frame's date), Observe's deeper stars inside the
// `observe-sky` pass, and `sky-pick` (an id target around a click, read back asynchronously).
#include "FrameContext.h"
#include "Renderer.h"
#include "astro/StarTiles.h"
#include "gfx/GlPlatform.h"
#include "gfx/IdPicker.h"
#include "gfx/rhi/CommandList.h"
#include "gfx/rhi/RhiTypes.h"
#include "render/SkyCatalogRenderer.h"
#include "render/SkyPick.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <optional>
#include <vector>

namespace {

/** StarTiles::EquatorialToScene as a matrix. */
glm::mat3 EquatorialToSceneMatrix() {
    const glm::dvec3 x = StarTiles::EquatorialToScene(glm::dvec3(1.0, 0.0, 0.0));
    const glm::dvec3 y = StarTiles::EquatorialToScene(glm::dvec3(0.0, 1.0, 0.0));
    const glm::dvec3 z = StarTiles::EquatorialToScene(glm::dvec3(0.0, 0.0, 1.0));
    return glm::mat3(glm::vec3(x), glm::vec3(y), glm::vec3(z));
}

rhi::PipelineState AdditivePoints(bool depthTest) {
    return rhi::PipelineState()
        .SetBlend(true)
        .SetBlendFunc(rhi::BlendFactor::One, rhi::BlendFactor::One)
        .SetDepthTest(depthTest)
        .SetDepthWrite(false)
        .SetProgramPointSize(true);
}

rhi::PipelineState RestoreAfterPoints() {
    return rhi::PipelineState()
        .SetProgramPointSize(false)
        .SetDepthTest(true)
        .SetDepthWrite(true)
        .SetBlendFunc(rhi::BlendFactor::SrcAlpha, rhi::BlendFactor::OneMinusSrcAlpha)
        .SetBlend(false);
}

float PointScale(const FrameContext& ctx) {
    return ctx.sim.backingStoreScale > 0.0f ? ctx.sim.backingStoreScale : 1.0f;
}

} // namespace

void Renderer::StarField(rhi::CommandList& cmd, int view) {
    // Declared only with resident tiles in view (Features::starField). At infinity, no depth.
    const FrameContext& ctx = View(view);
    const StarFieldFrame& stars = *ctx.scene.starField;
    cmd.SetPipelineState(AdditivePoints(false));
    _skyCatalog->DrawStars(stars.explore, stars.viewerPc, stars.exploreLimitMag, EquatorialToSceneMatrix(),
                           glm::mat3(ctx.view.view), ctx.view.projection, PointScale(ctx), false, false);
    cmd.SetPipelineState(RestoreAfterPoints());
}

void Renderer::SmallBodies(rhi::CommandList& cmd, int view) {
    // After the planets: a rock behind a planet is hidden by its depth, and points never write depth.
    const FrameContext& ctx = View(view);
    cmd.SetPipelineState(AdditivePoints(true));
    _skyCatalog->DrawSmallBodies(*ctx.scene.smallBodies, PointScale(ctx), false);
    cmd.SetPipelineState(RestoreAfterPoints());
}

void Renderer::DrawObserveDeepStars(const FrameContext& ctx, const glm::mat3& starRotation, float limitMag) {
    // Inside ObserveSky::Render (raw GL state there): additive points between its catalogue
    // stars and the planets. Most of these are fainter than the eye's limit and only show in a
    // telescope field (ObserveSky::TelescopeGain).
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
#ifndef __EMSCRIPTEN__
    glEnable(GL_PROGRAM_POINT_SIZE); // always on in GLES 3 / WebGL 2
#endif
    _skyCatalog->DrawStars(ctx.scene.starField->observe, ctx.scene.starField->viewerPc, limitMag, starRotation,
                           _observeFrame.viewRot, _observeFrame.projection, PointScale(ctx), true, false);
#ifndef __EMSCRIPTEN__
    glDisable(GL_PROGRAM_POINT_SIZE);
#endif
}

void Renderer::SkyPick(rhi::CommandList& cmd) {
    // Mono Explore with a click pending and stars or rocks drawn (Features::skyPick). The same
    // draws as the visible passes with PICK programs, through a projection that zooms the
    // click's neighbourhood onto the picker's target: stars first, depth-tested on their
    // brightness so the brighter of two overlapping wins, then (depth cleared) the small bodies
    // on their own log depth, so any rock beats any star and the nearer rock wins.
    const FrameContext& ctx = View(0);
    const std::optional<glm::vec2> pixel = _skyCatalog->PendingPick();
    if (!pixel || !_skyCatalog->Ready(true)) {
        return; // the PICK programs are still compiling: try again next frame
    }
    _skyCatalog->ClearPick();
    IdPicker& picker = _skyCatalog->Picker();
    BeginView(cmd, 0);
    if (!picker.Begin()) {
        return;
    }
    const glm::mat4 pick = SkyPick::PickMatrix(*pixel, ctx.view.viewport);
    cmd.SetPipelineState(
        rhi::PipelineState().SetBlend(false).SetDepthTest(true).SetDepthWrite(true).SetProgramPointSize(true));
    if (ctx.scene.starField && !ctx.scene.starField->explore.empty()) {
        const StarFieldFrame& stars = *ctx.scene.starField;
        _skyCatalog->DrawStars(stars.explore, stars.viewerPc, stars.exploreLimitMag, EquatorialToSceneMatrix(),
                               glm::mat3(ctx.view.view), pick * ctx.view.projection, PointScale(ctx), false, true);
    }
    if (ctx.scene.smallBodies && !ctx.scene.smallBodies->draws.empty()) {
        picker.ClearDepth(); // the stars' depth was their brightness; rocks are in front of them all
        // smallBodies.vs projects through FrameUBO; the pick matrix goes in front of it.
        _skyCatalog->SetPickMatrix(pick);
        _skyCatalog->DrawSmallBodies(*ctx.scene.smallBodies, PointScale(ctx), true);
    }
    picker.End(ctx.defaultFramebuffer);
    cmd.SetPipelineState(RestoreAfterPoints());
    const glm::ivec4& viewport = ctx.view.viewport;
    cmd.SetViewport(viewport.x, viewport.y, viewport.z, viewport.w);
}

void Renderer::RequestSkyPick(glm::vec2 pixel) {
    if (_skyCatalog) {
        _skyCatalog->RequestPick(pixel);
    }
}

std::optional<std::uint32_t> Renderer::TakeSkyPickResult() {
    if (!_skyCatalog) {
        return std::nullopt;
    }
    const std::optional<std::vector<std::uint32_t>> ids = _skyCatalog->Picker().Poll();
    if (!ids) {
        return std::nullopt;
    }
    return SkyPick::Nearest(*ids);
}
