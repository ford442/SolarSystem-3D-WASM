#ifndef SOLARSYSTEM_ASTRO_HEALPIX_H
#define SOLARSYSTEM_ASTRO_HEALPIX_H

#include <glm/glm.hpp>
#include <cstdint>

/**
 * HEALPix (Górski et al. 2005), NESTED scheme only: what the Gaia star tiles are cut on
 * (docs/ARCHITECTURE.md §15). The baker (scripts/bake-gaia-tiles.py) has a numpy copy of
 * AngToPix; tests/test_star_tiles.cpp holds both to the same pixels through a baked fixture.
 *
 * Directions are unit vectors in the catalogue's frame (equatorial J2000 for the stars):
 * z toward the north celestial pole, x toward RA 0. An order-k map has 12·4^k pixels.
 */
namespace HealPix {

constexpr int kMaxOrder = 13;

inline std::int64_t PixelCount(int order) {
    return 12ll << (2 * order);
}

/** The order-`order` nested pixel containing `direction` (need not be normalised). */
std::int64_t VecToPix(int order, const glm::dvec3& direction);
/** The same from z = cos(colatitude) and longitude φ (radians, any range). */
std::int64_t AngToPix(int order, double z, double phi);

/** Pixel centre. */
glm::dvec3 PixToVec(int order, std::int64_t pix);
/**
 * A point inside the pixel: (fx, fy) in [0, 1]² across the pixel's face-local square, (0.5, 0.5)
 * the centre and the corners at 0/1 (the healpix_base boundary convention).
 */
glm::dvec3 PixPointToVec(int order, std::int64_t pix, double fx, double fy);

/**
 * Angular radius (radians) of a cone around the pixel centre that holds the whole pixel:
 * the largest centre-to-boundary distance over a sampled boundary, padded by 1%.
 */
double PixelBoundingRadius(int order, std::int64_t pix);

} // namespace HealPix

#endif // SOLARSYSTEM_ASTRO_HEALPIX_H
