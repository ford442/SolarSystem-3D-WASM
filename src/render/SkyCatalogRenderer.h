#ifndef SOLARSYSTEM_RENDER_SKYCATALOGRENDERER_H
#define SOLARSYSTEM_RENDER_SKYCATALOGRENDERER_H

#include "FrameContext.h"
#include "astro/SmallBodyCatalog.h"
#include "astro/StarTiles.h"
#include "gfx/GlHandle.h"
#include "gfx/GpuResourceRegistry.h"
#include "gfx/IdPicker.h"
#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <unordered_map>
#include <vector>

class Shader;
class ShaderLibrary;

/**
 * GPU side of the real small bodies and star field (docs/ARCHITECTURE.md §15): one vertex
 * buffer per resident small-body chunk and per star tile, uploaded as the bytes arrived (the
 * records are the vertex layout), the point draws for the small-bodies / star-field passes and
 * Observe's deep stars, and the id-buffer pick behind them.
 *
 * The controllers (SmallBodyController, StarFieldController) decide what is resident and hand
 * the passes a SmallBodyFrame / StarFieldFrame; this class only owns GL. After a lost context
 * every buffer is gone: Generation() changes and the controllers upload again.
 */
class SkyCatalogRenderer : public IGpuRestorable {
public:
    explicit SkyCatalogRenderer(ShaderLibrary& shaders);
    ~SkyCatalogRenderer() override;
    SkyCatalogRenderer(const SkyCatalogRenderer&) = delete;
    SkyCatalogRenderer& operator=(const SkyCatalogRenderer&) = delete;
    void RestoreGpu() override;
    /** Bumped when every buffer was lost (a context loss): re-upload what should be resident. */
    std::uint32_t Generation() const { return _generation; }

    bool UploadSmallBodies(std::uint32_t key, const SmallBodies::Chunk& chunk);
    void ForgetSmallBodies(std::uint32_t key);
    bool HasSmallBodies(std::uint32_t key) const { return _smallBodies.count(key) != 0; }
    /** One record back from the GPU (`vertex` = block × count + row): a picked object's elements. */
    std::optional<SmallBodies::Record> ReadSmallBody(std::uint32_t key, std::size_t vertex) const;

    bool UploadStars(std::uint32_t key, const std::vector<StarTiles::Record>& stars);
    void ForgetStars(std::uint32_t key);
    bool HasStars(std::uint32_t key) const { return _stars.count(key) != 0; }
    std::optional<StarTiles::Record> ReadStar(std::uint32_t key, std::size_t index) const;

    std::size_t GpuBytes() const { return _bytes; }
    /** Whether the programs built (they compile on first use; false until then or if they failed). */
    bool Ready(bool pick) const;

    /** The small bodies, inside a view bound by Renderer::BeginView (FrameUBO). */
    void DrawSmallBodies(const SmallBodyFrame& frame, float pointScale, bool pick);
    /**
     * Stars: `toWorld` takes equatorial J2000 into the world the view sees (the scene's axes, or
     * Observe's horizon frame), `viewRot` the world into the camera; `observe` refracts them.
     */
    void DrawStars(const std::vector<StarFieldFrame::Draw>& draws, const glm::dvec3& viewerPc, float limitMag,
                   const glm::mat3& toWorld, const glm::mat3& viewRot, const glm::mat4& projection, float pointScale,
                   bool observe, bool pick);

    // --- Picking (gfx/IdPicker, render/SkyPick.h) ------------------------------------------
    /** A click at `pixel` (window, origin bottom-left); the next frame's sky-pick pass runs it. */
    void RequestPick(glm::vec2 pixel) { _pickPixel = pixel; }
    std::optional<glm::vec2> PendingPick() const { return _pickPixel; }
    void ClearPick() { _pickPixel.reset(); }
    IdPicker& Picker() { return _picker; }
    /** What the next PICK draw of the small bodies puts in front of FrameUBO's projection. */
    void SetPickMatrix(const glm::mat4& pick) { _pickMatrix = pick; }

private:
    struct Buffer {
        GlBuffer vbo;
        GlVertexArray vao;
        std::size_t vertices = 0;
    };
    Shader* Program(bool smallBodies, bool observe, bool pick);

    ShaderLibrary& _shaders;
    std::unordered_map<std::uint32_t, Buffer> _smallBodies;
    std::unordered_map<std::uint32_t, Buffer> _stars;
    std::size_t _bytes = 0;
    std::uint32_t _generation = 1;
    IdPicker _picker;
    std::optional<glm::vec2> _pickPixel;
    glm::mat4 _pickMatrix{1.0f};
};

#endif // SOLARSYSTEM_RENDER_SKYCATALOGRENDERER_H
