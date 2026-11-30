#ifndef SOLARSYSTEM_ASTRO_STARTILES_H
#define SOLARSYSTEM_ASTRO_STARTILES_H

#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * The real star field (docs/ARCHITECTURE.md §15): Gaia DR3, with Hipparcos (new reduction)
 * standing in for the stars too bright for Gaia, baked by scripts/bake-gaia-tiles.py into
 * magnitude layers cut on HEALPix tiles (astro/HealPix.h). Layer 0 (G < 6.5, ~9 000 stars) is
 * committed and preloaded (resource/sky/stars_base.bin); the deeper layers are a deploy
 * artifact (`stars/`) streamed tile by tile, the tiles in view first.
 *
 * GL-free; tests/test_star_tiles.cpp. Each star is 16 bytes, which is also the vertex layout
 * starField.vs reads: J2000 position (proper motion applied from Gaia's J2016.0 epoch),
 * parallax, G and BP−RP. Positions are equatorial J2000; EquatorialToScene takes them into
 * the scene's ecliptic axes.
 */
namespace StarTiles {

enum Flags : std::uint16_t {
    kFlagHipparcos = 1, // astrometry and photometry from Hipparcos (too bright for Gaia)
    kFlagNoColour = 2,  // BP−RP unknown; drawn as 0.82 (solar)
    kFlagNamed = 4,     // the layer's names file has an entry for it
};

struct Record {
    std::uint32_t ra = 0;       // RA = v / 2^32 · 360°
    std::int32_t dec = 0;       // Dec = v / (2^31 − 1) · 90°
    std::uint16_t parallax = 0; // mas = v / 50 (0: unknown or not significant — "at infinity")
    std::int16_t g = 0;         // G = v / 1000
    std::int16_t bpRp = 0;      // BP−RP = v / 1000
    std::uint16_t flags = 0;
};
static_assert(sizeof(Record) == 16, "Record must stay 16 bytes: it is the GPU vertex layout");

constexpr std::size_t kRecordBytes = sizeof(Record);
constexpr std::size_t kTileHeaderBytes = 32;
constexpr std::uint32_t kFormatVersion = 1;
constexpr std::int64_t kAllSky = -1; // a tile's pixel when it is a whole layer (the base layer)
/** Absolute G magnitude of the Sun (Casagrande & VandenBerg 2018) and its BP−RP. */
constexpr double kSunAbsoluteG = 4.67;
constexpr double kSunBpRp = 0.82;
/** Mean obliquity of the ecliptic at J2000, degrees (IAU 2006). */
constexpr double kObliquityJ2000Deg = 23.4392911;

struct Star {
    double raDeg = 0.0;
    double decDeg = 0.0;
    double parallaxMas = 0.0;
    double g = 0.0;
    double bpRp = kSunBpRp;
    std::uint16_t flags = 0;
};

Star Decode(const Record& record);
Record Encode(const Star& star);

/** Equatorial J2000 unit vector (x → RA 0, z → north pole). */
glm::dvec3 Direction(double raDeg, double decDeg);
/** Equatorial J2000 → the scene's axes: ecliptic (x, y, z) laid out as (x, z, y) (OrbitLayout). */
glm::dvec3 EquatorialToScene(const glm::dvec3& equatorial);
/** The inverse. */
glm::dvec3 SceneToEquatorial(const glm::dvec3& scene);

/** Where a star appears from a viewer `viewerPc` parsecs from the Sun (equatorial axes). */
struct Apparent {
    glm::dvec3 direction{0.0, 0.0, 1.0}; // equatorial unit vector
    double g = 0.0;                      // apparent G from there
    double distancePc = 0.0;             // 0: no parallax (treated as infinitely far)
    bool visible = true;                 // false: the viewer is (almost) at the star
};
/**
 * Re-project a star for a viewer elsewhere: the star sits at direction × 1000 / parallax pc,
 * so it shifts against the far ones and brightens or dims by 5 log10(d' / d). A star with no
 * parallax is at infinity: same direction, same G. starField.vs does the same in float.
 */
Apparent Reproject(const Star& star, const glm::dvec3& viewerPc);
/** The Sun as a star from `viewerPc`: opposite the viewer's direction, G = 4.67 + 5 log10(d / 10 pc). */
Star SunSeenFrom(const glm::dvec3& viewerPc);
/** A host star's position (pc, equatorial) from its catalogue RA, Dec and distance. */
glm::dvec3 PositionPc(double raDeg, double decDeg, double distancePc);

/**
 * Approximate B−V of a BP−RP (a quadratic through the Sun at 0.82 → 0.65, Vega and an M3 V),
 * for StarCatalog::ColorFromBV; the inverse is in the baker for Hipparcos colours.
 */
double BvFromBpRp(double bpRp);

/** One magnitude layer of the index. */
struct Layer {
    int layer = 0;
    int order = 0; // HEALPix order its tiles are cut on
    float gMin = 0.0f;
    float gMax = 0.0f;
    std::size_t count = 0;
    std::string preloaded;               // a whole-sky file in resource/ (layer 0), else ""
    std::vector<std::uint32_t> tileSize; // stars per pixel (12·4^order entries; empty when preloaded)
};

struct Index {
    int version = 0;
    std::string source;
    std::string epoch;
    std::vector<Layer> layers; // ascending gMin, contiguous
};
bool ParseIndex(std::string_view json, Index& out, std::string& error);
/** "stars/L2/37.bin": a streamed tile's path under the asset base. */
std::string TilePath(int layer, std::int64_t pixel);
/** The same tile's star identifiers (Gaia source_id / Hipparcos number), fetched only on a pick. */
std::string TileIdsPath(int layer, std::int64_t pixel);
/** Layers a magnitude limit reaches: every layer with gMin below it. */
std::vector<int> LayersFor(const Index& index, float gLimit);

struct Tile {
    int layer = 0;
    int order = 0;
    std::int64_t pixel = kAllSky;
    float gMin = 0.0f;
    float gMax = 0.0f;
    std::vector<Record> stars; // sorted by G within the tile
};
bool ParseTile(const std::vector<std::uint8_t>& bytes, Tile& out, std::string& error);
std::vector<std::uint8_t> WriteTile(const Tile& tile);

/** Star identifiers beside a tile: one int64 per star (Gaia source_id; Hipparcos: −HIP). */
bool ParseIds(const std::vector<std::uint8_t>& bytes, std::size_t expected, std::vector<std::int64_t>& out,
              std::string& error);

} // namespace StarTiles

#endif // SOLARSYSTEM_ASTRO_STARTILES_H
