#include "SkyPick.h"

#include <cstddef>
#include <cstdint>
#include <glm/gtc/matrix_transform.hpp>
#include <limits>
#include <vector>

namespace SkyPick {

std::uint32_t BaseId(Kind kind, std::uint32_t slot) {
    const std::uint32_t bit = kind == Kind::Star ? kStarBit : (kind == Kind::SmallBody ? kSmallBodyBit : 0u);
    return bit | ((slot % kMaxSlots) * kSlotStride);
}

Hit Decode(std::uint32_t id) {
    Hit hit;
    if ((id & kStarBit) != 0u) {
        hit.kind = Kind::Star;
    } else if ((id & kSmallBodyBit) != 0u) {
        hit.kind = Kind::SmallBody;
    } else {
        return hit;
    }
    const std::uint32_t index = id & kIndexMask;
    hit.slot = index / kSlotStride;
    hit.row = index % kSlotStride;
    return hit;
}

glm::mat4 PickMatrix(glm::vec2 pixel, glm::ivec4 viewport, int targetSize) {
    const float size = static_cast<float>(targetSize);
    const float w = static_cast<float>(viewport.z);
    const float h = static_cast<float>(viewport.w);
    const float tx = (w - 2.0f * (pixel.x - static_cast<float>(viewport.x))) / size;
    const float ty = (h - 2.0f * (pixel.y - static_cast<float>(viewport.y))) / size;
    glm::mat4 m = glm::translate(glm::mat4(1.0f), glm::vec3(tx, ty, 0.0f));
    return glm::scale(m, glm::vec3(w / size, h / size, 1.0f));
}

std::uint32_t Nearest(const std::vector<std::uint32_t>& ids, int targetSize) {
    if (static_cast<int>(ids.size()) < targetSize * targetSize) {
        return 0;
    }
    const float centre = 0.5f * static_cast<float>(targetSize - 1);
    std::uint32_t best = 0;
    float bestDistance = std::numeric_limits<float>::max();
    for (int y = 0; y < targetSize; ++y) {
        for (int x = 0; x < targetSize; ++x) {
            const std::uint32_t id =
                ids[static_cast<std::size_t>(y) * static_cast<std::size_t>(targetSize) + static_cast<std::size_t>(x)];
            if (id == 0u) {
                continue;
            }
            const float dx = static_cast<float>(x) - centre;
            const float dy = static_cast<float>(y) - centre;
            const float d = dx * dx + dy * dy;
            if (d < bestDistance) {
                bestDistance = d;
                best = id;
            }
        }
    }
    return best;
}

} // namespace SkyPick
