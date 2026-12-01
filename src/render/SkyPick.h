#ifndef SOLARSYSTEM_RENDER_SKYPICK_H
#define SOLARSYSTEM_RENDER_SKYPICK_H

#include <glm/glm.hpp>
#include <cstdint>
#include <vector>

/**
 * The id-buffer pick of an asteroid or a star (docs/ARCHITECTURE.md §15), GL-free: what a pick
 * id means, the projection that zooms the pick region onto the small target, and which hit a
 * click meant. gfx/IdPicker draws and reads back; tests/test_sky_pick.cpp covers this half.
 *
 * An id is 32 bits: bit 30 a small body, bit 31 a star, and the low 30 bits
 * `slot × kSlotStride + row`, the slot being the small-body chunk's index in its index.json or
 * the star tile's slot. 0 is "nothing here".
 */
namespace SkyPick {

constexpr std::uint32_t kSmallBodyBit = 0x40000000u;
constexpr std::uint32_t kStarBit = 0x80000000u;
constexpr std::uint32_t kIndexMask = 0x3FFFFFFFu;
constexpr std::uint32_t kSlotStride = 1u << 17; // rows per slot: a part or a tile never holds more
constexpr std::uint32_t kMaxSlots = (kIndexMask + 1u) / kSlotStride;
/** Side of the square pick target in pixels: the region around the click it can hit. */
constexpr int kTargetSize = 15;

enum class Kind { None, SmallBody, Star };

struct Hit {
    Kind kind = Kind::None;
    std::uint32_t slot = 0;
    std::uint32_t row = 0;
};

/** The id of row 0 of `slot` (what a draw passes as uIdBase). */
std::uint32_t BaseId(Kind kind, std::uint32_t slot);
Hit Decode(std::uint32_t id);

/**
 * The matrix to put in front of the view's projection so that the kTargetSize² window pixels
 * centred on `pixel` (origin bottom-left) fill the pick target (gluPickMatrix).
 */
glm::mat4 PickMatrix(glm::vec2 pixel, glm::ivec4 viewport, int targetSize = kTargetSize);

/**
 * The id the click meant from a read-back target (row-major, bottom row first): the non-zero
 * one nearest the centre; 0 when the target is empty.
 */
std::uint32_t Nearest(const std::vector<std::uint32_t>& ids, int targetSize = kTargetSize);

} // namespace SkyPick

#endif // SOLARSYSTEM_RENDER_SKYPICK_H
