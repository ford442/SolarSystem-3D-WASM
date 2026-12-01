#ifndef SOLARSYSTEM_GFX_IDPICKER_H
#define SOLARSYSTEM_GFX_IDPICKER_H

#include "GlHandle.h"
#include "GlPlatform.h"
#include "GpuResourceRegistry.h"
#include <cstdint>
#include <optional>
#include <vector>

/**
 * A small R32UI id target for picking (docs/ARCHITECTURE.md §15): a pass draws ids into it
 * around the click (render/SkyPick.h's PickMatrix), End() starts an asynchronous readback into
 * a PIXEL_PACK buffer behind a fence, and Poll() — a frame or more later, so the GPU is never
 * waited on — hands back what was under the click. Nothing is allocated until the first pick.
 */
class IdPicker : public IGpuRestorable {
public:
    IdPicker();
    ~IdPicker() override;
    IdPicker(const IdPicker&) = delete;
    IdPicker& operator=(const IdPicker&) = delete;
    /** After a lost context: the target is rebuilt on the next pick and any readback is dropped. */
    void RestoreGpu() override;

    /** Bind the target (kTargetSize², cleared to 0 and depth 1). False if it cannot be made. */
    bool Begin();
    /** Reset the target's depth (between the stars, ordered by brightness, and the small bodies). */
    void ClearDepth();
    /** Copy the target into the pack buffer, fence it, and bind `framebuffer` again. */
    void End(unsigned framebuffer);
    /** A readback is under way. */
    bool InFlight() const { return _fence != nullptr; }
    /** The ids (row-major, bottom row first) once the fence has signalled; consumed. */
    std::optional<std::vector<std::uint32_t>> Poll();

private:
    bool Build();
    void DropFence();

    GlFramebuffer _fbo;
    GlTexture _ids;
    GlRenderbuffer _depth;
    GlBuffer _pack;
    GLsync _fence = nullptr;
    bool _broken = false; // the target was incomplete once: picking stays off
};

#endif // SOLARSYSTEM_GFX_IDPICKER_H
