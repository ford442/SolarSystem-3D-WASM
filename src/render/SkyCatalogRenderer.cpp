#include "SkyCatalogRenderer.h"

#include "FrameContext.h"
#include "astro/SmallBodyCatalog.h"
#include "astro/StarTiles.h"
#include "gfx/GlHandle.h"
#include "gfx/GlPlatform.h"
#include "gfx/GpuResourceRegistry.h"
#include "gfx/Shader.h"
#include "gfx/ShaderLibrary.h"
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#ifdef __EMSCRIPTEN__
extern "C" void glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void* data);
#endif

namespace {

ShaderSpec Spec(bool smallBodies, bool observe, bool pick) {
    std::vector<std::string> defines;
    if (observe) {
        defines.emplace_back("OBSERVE");
    }
    if (pick) {
        defines.emplace_back("PICK");
    }
    return smallBodies ? ShaderSpec("resource/shaders/smallBodies.vs", "resource/shaders/smallBodies.fs", defines)
                       : ShaderSpec("resource/shaders/starField.vs", "resource/shaders/starField.fs", defines);
}

template <class T>
std::optional<T> ReadBack(const GlBuffer& vbo, std::size_t index) {
    T value{};
    glBindBuffer(GL_COPY_READ_BUFFER, vbo.get());
    glGetBufferSubData(GL_COPY_READ_BUFFER, static_cast<GLintptr>(index * sizeof(T)), sizeof(T), &value);
    glBindBuffer(GL_COPY_READ_BUFFER, 0);
    return value;
}

void SetKnots(const Shader& program, const std::vector<glm::vec2>& knots) {
    glm::vec4 au[4]{glm::vec4(1.0f), glm::vec4(1.0f), glm::vec4(1.0f), glm::vec4(1.0f)};
    glm::vec4 scene[4]{};
    const int count = std::min(static_cast<int>(knots.size()), 16);
    for (int i = 0; i < count; ++i) {
        au[i / 4][i % 4] = knots[static_cast<std::size_t>(i)].x;
        scene[i / 4][i % 4] = knots[static_cast<std::size_t>(i)].y;
    }
    static const char* const kAu[4] = {"uKnotAu0", "uKnotAu1", "uKnotAu2", "uKnotAu3"};
    static const char* const kScene[4] = {"uKnotScene0", "uKnotScene1", "uKnotScene2", "uKnotScene3"};
    for (int k = 0; k < 4; ++k) {
        program.SetVec4(kAu[k], au[k]);
        program.SetVec4(kScene[k], scene[k]);
    }
    program.SetInt("uKnotCount", std::max(count, 1));
}

} // namespace

SkyCatalogRenderer::SkyCatalogRenderer(ShaderLibrary& shaders)
    : IGpuRestorable(GpuResources::Phase::VertexArrays), _shaders(shaders) {
    // Compile in the background; the passes draw once they are ready.
    _shaders.Prefetch(Spec(true, false, false));
    _shaders.Prefetch(Spec(false, false, false));
}

SkyCatalogRenderer::~SkyCatalogRenderer() = default;

void SkyCatalogRenderer::RestoreGpu() {
    // Nothing kept a CPU copy (48 MB of rocks on Full): the controllers see the new generation
    // and fetch again, which the page's asset cache answers without the network.
    _smallBodies.clear();
    _stars.clear();
    _bytes = 0;
    ++_generation;
    _pickPixel.reset();
}

Shader* SkyCatalogRenderer::Program(bool smallBodies, bool observe, bool pick) {
    return _shaders.GetIfReady(Spec(smallBodies, observe && !smallBodies, pick));
}

bool SkyCatalogRenderer::Ready(bool pick) const {
    auto& shaders = const_cast<ShaderLibrary&>(_shaders);
    return shaders.GetIfReady(Spec(true, false, pick)) != nullptr &&
           shaders.GetIfReady(Spec(false, false, pick)) != nullptr;
}

bool SkyCatalogRenderer::UploadSmallBodies(std::uint32_t key, const SmallBodies::Chunk& chunk) {
    ForgetSmallBodies(key);
    Buffer buffer;
    buffer.vertices = static_cast<std::size_t>(chunk.count) * chunk.BlockCount();
    const std::size_t bytes = buffer.vertices * SmallBodies::kRecordBytes;
    buffer.vbo = GlBuffer::Create();
    buffer.vao = GlVertexArray::Create();
    glBindVertexArray(buffer.vao.get());
    glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo.get());
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), chunk.bytes.data() + chunk.recordOffset,
                 GL_STATIC_DRAW);
    constexpr GLsizei kStride = static_cast<GLsizei>(SmallBodies::kRecordBytes);
    glEnableVertexAttribArray(0); // a, e, M, n
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, kStride, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(1); // i, Ω, ω
    glVertexAttribPointer(1, 3, GL_UNSIGNED_SHORT, GL_TRUE, kStride, reinterpret_cast<void*>(16));
    glEnableVertexAttribArray(2); // H × 500
    glVertexAttribPointer(2, 1, GL_SHORT, GL_FALSE, kStride, reinterpret_cast<void*>(22));
    glEnableVertexAttribArray(3); // flags, slope
    glVertexAttribIPointer(3, 2, GL_UNSIGNED_BYTE, kStride, reinterpret_cast<void*>(28));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    _bytes += bytes;
    _smallBodies.emplace(key, std::move(buffer));
    return true;
}

void SkyCatalogRenderer::ForgetSmallBodies(std::uint32_t key) {
    const auto it = _smallBodies.find(key);
    if (it != _smallBodies.end()) {
        _bytes -= it->second.vertices * SmallBodies::kRecordBytes;
        _smallBodies.erase(it);
    }
}

std::optional<SmallBodies::Record> SkyCatalogRenderer::ReadSmallBody(std::uint32_t key, std::size_t vertex) const {
    const auto it = _smallBodies.find(key);
    if (it == _smallBodies.end() || vertex >= it->second.vertices) {
        return std::nullopt;
    }
    return ReadBack<SmallBodies::Record>(it->second.vbo, vertex);
}

bool SkyCatalogRenderer::UploadStars(std::uint32_t key, const std::vector<StarTiles::Record>& stars) {
    ForgetStars(key);
    if (stars.empty()) {
        return false;
    }
    Buffer buffer;
    buffer.vertices = stars.size();
    const std::size_t bytes = stars.size() * StarTiles::kRecordBytes;
    buffer.vbo = GlBuffer::Create();
    buffer.vao = GlVertexArray::Create();
    glBindVertexArray(buffer.vao.get());
    glBindBuffer(GL_ARRAY_BUFFER, buffer.vbo.get());
    glBufferData(GL_ARRAY_BUFFER, static_cast<GLsizeiptr>(bytes), stars.data(), GL_STATIC_DRAW);
    constexpr GLsizei kStride = static_cast<GLsizei>(StarTiles::kRecordBytes);
    glEnableVertexAttribArray(0); // RA (uint32), Dec (int32), normalised
    glVertexAttribPointer(0, 1, GL_UNSIGNED_INT, GL_TRUE, kStride, reinterpret_cast<void*>(0));
    glEnableVertexAttribArray(4); // the Dec half of location 0 goes through its own pointer: types differ
    glVertexAttribPointer(4, 1, GL_INT, GL_TRUE, kStride, reinterpret_cast<void*>(4));
    glEnableVertexAttribArray(1); // parallax × 50
    glVertexAttribPointer(1, 1, GL_UNSIGNED_SHORT, GL_FALSE, kStride, reinterpret_cast<void*>(8));
    glEnableVertexAttribArray(2); // G × 1000, BP−RP × 1000
    glVertexAttribPointer(2, 2, GL_SHORT, GL_FALSE, kStride, reinterpret_cast<void*>(10));
    glEnableVertexAttribArray(3); // flags
    glVertexAttribIPointer(3, 1, GL_UNSIGNED_SHORT, kStride, reinterpret_cast<void*>(14));
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    _bytes += bytes;
    _stars.emplace(key, std::move(buffer));
    return true;
}

void SkyCatalogRenderer::ForgetStars(std::uint32_t key) {
    const auto it = _stars.find(key);
    if (it != _stars.end()) {
        _bytes -= it->second.vertices * StarTiles::kRecordBytes;
        _stars.erase(it);
    }
}

std::optional<StarTiles::Record> SkyCatalogRenderer::ReadStar(std::uint32_t key, std::size_t index) const {
    const auto it = _stars.find(key);
    if (it == _stars.end() || index >= it->second.vertices) {
        return std::nullopt;
    }
    return ReadBack<StarTiles::Record>(it->second.vbo, index);
}

void SkyCatalogRenderer::DrawSmallBodies(const SmallBodyFrame& frame, float pointScale, bool pick) {
    Shader* program = Program(true, false, pick);
    if (!program || frame.draws.empty()) {
        return;
    }
    program->Use();
    program->SetVec3("uObserverAu", frame.observerAu);
    SetKnots(*program, frame.knots);
    program->SetFloat("uLimitMag", frame.limitMag);
    program->SetFloat("uMinAlpha", frame.minAlpha);
    program->SetFloat("uFluxScale", frame.fluxScale);
    program->SetFloat("uKeep", pick ? 1.0f : frame.keep);
    program->SetFloat("uPointScale", pointScale);
    if (pick) {
        program->SetMat4("uPickMatrix", _pickMatrix);
    }
    for (const SmallBodyFrame::Draw& draw : frame.draws) {
        const auto it = _smallBodies.find(draw.key);
        if (it == _smallBodies.end() || draw.count == 0) {
            continue;
        }
        const std::size_t end = static_cast<std::size_t>(draw.first) + draw.count;
        if (end > it->second.vertices) {
            continue;
        }
        program->SetFloat("uDtDays", draw.dtDays);
        program->SetVec3("uColor", draw.color);
        program->SetInt("uFirst", static_cast<int>(draw.first));
        program->SetInt("uSelected", draw.selected);
        program->SetInt("uIdBase", static_cast<int>(draw.idBase));
        glBindVertexArray(it->second.vao.get());
        glDrawArrays(GL_POINTS, static_cast<GLint>(draw.first), static_cast<GLsizei>(draw.count));
    }
    glBindVertexArray(0);
}

void SkyCatalogRenderer::DrawStars(const std::vector<StarFieldFrame::Draw>& draws, const glm::dvec3& viewerPc,
                                   float limitMag, const glm::mat3& toWorld, const glm::mat3& viewRot,
                                   const glm::mat4& projection, float pointScale, bool observe, bool pick) {
    Shader* program = Program(false, observe, pick);
    if (!program || draws.empty()) {
        if (!program && observe) {
            _shaders.Prefetch(Spec(false, true, pick));
        }
        return;
    }
    program->Use();
    program->SetMat3("uToWorld", toWorld);
    program->SetMat3("uViewRot", viewRot);
    program->SetMat4("uProjection", projection);
    program->SetVec3("uViewerPc", glm::vec3(viewerPc));
    program->SetFloat("uLimitMag", limitMag);
    program->SetFloat("uPointScale", pointScale);
    // Observe keeps observeSprite.vs's stars (BSC) and these on one curve; Explore's sky holds
    // millions, so each is fainter and smaller for the same margin.
    program->SetVec2("uSize", observe ? glm::vec2(1.1f, 0.3f) : glm::vec2(0.7f, 0.22f));
    program->SetVec2("uAlpha", observe ? glm::vec2(0.35f, 0.1f) : glm::vec2(0.18f, 0.11f));
    for (const StarFieldFrame::Draw& draw : draws) {
        const auto it = _stars.find(draw.key);
        if (it == _stars.end()) {
            continue;
        }
        program->SetInt("uSelected", draw.selected);
        program->SetInt("uIdBase", static_cast<int>(draw.idBase));
        glBindVertexArray(it->second.vao.get());
        glDrawArrays(GL_POINTS, 0, static_cast<GLsizei>(std::min<std::size_t>(draw.count, it->second.vertices)));
    }
    glBindVertexArray(0);
}
