#include "IdPicker.h"

#include "../core/Log.h"
#include "../render/SkyPick.h"
#include "GlHandle.h"
#include "GlPlatform.h"
#include "GpuResourceRegistry.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#ifdef __EMSCRIPTEN__
// WebGL 2's getBufferSubData; Emscripten implements it but GLES3/gl3.h does not declare it.
extern "C" void glGetBufferSubData(GLenum target, GLintptr offset, GLsizeiptr size, void* data);
#endif

namespace {
constexpr int kSize = SkyPick::kTargetSize;
// RGBA_INTEGER / UNSIGNED_INT is the readback every GLES 3 / WebGL 2 implementation must take
// from an unsigned-integer attachment: 16 bytes a pixel, the id in the red channel.
constexpr std::size_t kPackBytes = static_cast<std::size_t>(kSize) * kSize * 4 * sizeof(std::uint32_t);
} // namespace

IdPicker::IdPicker() : IGpuRestorable(GpuResources::Phase::Framebuffers) {}

IdPicker::~IdPicker() {
    DropFence();
}

void IdPicker::RestoreGpu() {
    // The fence died with the context; the GL names were zeroed by the registry.
    _fence = nullptr;
    _fbo = {};
    _ids = {};
    _depth = {};
    _pack = {};
    _broken = false;
}

void IdPicker::DropFence() {
    if (_fence) {
        glDeleteSync(_fence);
        _fence = nullptr;
    }
}

bool IdPicker::Build() {
    _ids = GlTexture::Create();
    glBindTexture(GL_TEXTURE_2D, _ids.get());
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R32UI, kSize, kSize, 0, GL_RED_INTEGER, GL_UNSIGNED_INT, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    _depth = GlRenderbuffer::Create();
    glBindRenderbuffer(GL_RENDERBUFFER, _depth.get());
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, kSize, kSize);
    glBindRenderbuffer(GL_RENDERBUFFER, 0);
    _fbo = GlFramebuffer::Create();
    glBindFramebuffer(GL_FRAMEBUFFER, _fbo.get());
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, _ids.get(), 0);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, _depth.get());
    const GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        LOG_WARN("SkyPick", "pick target incomplete (0x%x); picking is off", static_cast<unsigned>(status));
        _broken = true;
        return false;
    }
    _pack = GlBuffer::Create();
    glBindBuffer(GL_PIXEL_PACK_BUFFER, _pack.get());
    glBufferData(GL_PIXEL_PACK_BUFFER, static_cast<GLsizeiptr>(kPackBytes), nullptr, GL_STREAM_READ);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    return true;
}

bool IdPicker::Begin() {
    if (_broken) {
        return false;
    }
    if (!_fbo && !Build()) {
        return false;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, _fbo.get());
    glViewport(0, 0, kSize, kSize);
    const GLuint zero[4] = {0u, 0u, 0u, 0u};
    glClearBufferuiv(GL_COLOR, 0, zero);
    const GLfloat one = 1.0f;
    glClearBufferfv(GL_DEPTH, 0, &one);
    return true;
}

void IdPicker::ClearDepth() {
    const GLfloat one = 1.0f;
    glClearBufferfv(GL_DEPTH, 0, &one);
}

void IdPicker::End(unsigned framebuffer) {
    DropFence(); // a newer click wins
    glBindBuffer(GL_PIXEL_PACK_BUFFER, _pack.get());
    glReadPixels(0, 0, kSize, kSize, GL_RGBA_INTEGER, GL_UNSIGNED_INT, nullptr);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    _fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, framebuffer);
}

std::optional<std::vector<std::uint32_t>> IdPicker::Poll() {
    if (!_fence) {
        return std::nullopt;
    }
    const GLenum state = glClientWaitSync(_fence, 0, 0);
    if (state != GL_ALREADY_SIGNALED && state != GL_CONDITION_SATISFIED) {
        if (state == GL_WAIT_FAILED) {
            DropFence();
        }
        return std::nullopt;
    }
    DropFence();
    std::vector<std::uint32_t> rgba(static_cast<std::size_t>(kSize) * kSize * 4, 0u);
    glBindBuffer(GL_PIXEL_PACK_BUFFER, _pack.get());
    glGetBufferSubData(GL_PIXEL_PACK_BUFFER, 0, static_cast<GLsizeiptr>(kPackBytes), rgba.data());
    glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
    std::vector<std::uint32_t> ids(static_cast<std::size_t>(kSize) * kSize);
    for (std::size_t i = 0; i < ids.size(); ++i) {
        ids[i] = rgba[i * 4];
    }
    return ids;
}
