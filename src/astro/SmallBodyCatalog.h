#ifndef SOLARSYSTEM_ASTRO_SMALLBODYCATALOG_H
#define SOLARSYSTEM_ASTRO_SMALLBODYCATALOG_H

#include <glm/glm.hpp>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/**
 * The real small-body population (docs/ARCHITECTURE.md §15): asteroids and comets from the
 * Minor Planet Center's MPCORB / CometEls, baked by scripts/bake-small-bodies.py into
 * `smallbodies/` (a deploy artifact, never committed — like terrain tiles).
 *
 * GL-free, so the format, the Kepler solve the vertex shader mirrors (smallBodies.vs) and the
 * streaming budget are unit-tested (tests/test_small_bodies.cpp).
 *
 * Layout. Each family's objects are sorted by absolute magnitude H (brightest first) and cut
 * into parts; a part is one chunk file per time slice. Most parts have one slice with one
 * epoch. Near-Earth objects are baked by n-body integration into osculating elements at many
 * epochs (one a year by default), split into slices of a few decades, so a date scrubbed a
 * century away still lands within half an epoch step of elements valid for it. A slice holds
 * every epoch's block of the part's objects in the same order, so the renderer draws one block
 * with glDrawArrays(first = block × count) and never rebinds.
 *
 * Positions are heliocentric ecliptic J2000 in AU; the scene maps (x, y, z) to (x, z, y)
 * (OrbitLayout's axes) and the distance through OrbitLayout::AuToSceneKnots.
 */
namespace SmallBodies {

enum class Family : std::uint8_t {
    MainBelt = 0,       // q ≥ 1.3 AU and a < 4.6 AU (Hungarias, Mars-crossers, Hildas included)
    NearEarth = 1,      // q < 1.3 AU
    Trojan = 2,         // 4.6 ≤ a < 5.5 AU
    Centaur = 3,        // 5.5 ≤ a < 30.1 AU
    TransNeptunian = 4, // a ≥ 30.1 AU
    Comet = 5,          // CometEls, e < 1
};
constexpr int kFamilyCount = 6;
const char* FamilyId(Family family);   // "mba", "neo", "trojan", "centaur", "tno", "comet"
const char* FamilyName(Family family); // "Main belt", …
bool FamilyFromId(std::string_view id, Family& out);

enum Flags : std::uint8_t {
    kFlagPha = 1, // potentially hazardous: MOID ≤ 0.05 AU and H ≤ 22 (the baker's call)
    kFlagNeo = 2,
    kFlagComet = 4, // absMag is the comet's total magnitude M1, slope byte its K1 × 10
};

/**
 * One object at one epoch, 32 bytes little-endian; the vertex buffer the shader reads
 * (smallBodies.vs attribute locations in brackets). Angles are quantised over their range:
 * inclination to π/65535, node and perihelion argument to 2π/65535 — 1e-4 rad, 15 000 km at
 * 1 AU. The anomaly and the semi-major axis stay float.
 */
struct Record {
    float a = 0.0f;           // [0] semi-major axis, AU
    float e = 0.0f;           // [0] eccentricity (< 1: the baker drops hyperbolic orbits)
    float meanAnomaly = 0.0f; // [0] at the block's epoch, radians in [0, 2π)
    float meanMotion = 0.0f;  // [0] radians per day
    std::uint16_t incl = 0;   // [1] i = v / 65535 · π
    std::uint16_t node = 0;   // [1] Ω = v / 65535 · 2π
    std::uint16_t peri = 0;   // [1] ω = v / 65535 · 2π
    std::int16_t absMag = 0;  // [2] H = v / 500
    std::uint32_t number = 0; // MPC number; 0 when unnumbered or a comet
    std::uint8_t flags = 0;   // [3] Flags
    std::uint8_t slope = 0;   // [3] G = v / 100 − 0.5 (asteroids), K1 = v / 10 (comets)
    std::uint16_t reserved = 0;
};
static_assert(sizeof(Record) == 32, "Record must stay 32 bytes: it is the GPU vertex layout");

constexpr std::size_t kRecordBytes = sizeof(Record);
constexpr std::size_t kChunkHeaderBytes = 16;
constexpr std::uint32_t kFormatVersion = 1;

/** A record decoded to doubles. */
struct Elements {
    double aAu = 0.0;
    double e = 0.0;
    double iRad = 0.0;
    double nodeRad = 0.0;
    double periRad = 0.0;
    double meanAnomalyRad = 0.0;
    double meanMotionRadPerDay = 0.0;
    double h = 0.0;     // H, or M1 for a comet
    double slope = 0.0; // G, or K1 for a comet
    bool comet = false;
};

Elements Decode(const Record& record);
/** Quantise `elements` the way the baker does (round to nearest, angles wrapped). */
Record Encode(const Elements& elements, std::uint32_t number, std::uint8_t flags);

/** Eccentric anomaly for mean anomaly `m` (any range) and e < 1. */
double SolveKepler(double m, double e);
/** Heliocentric ecliptic J2000 position (AU), `dtDays` after the elements' epoch. */
glm::dvec3 PositionAu(const Elements& elements, double dtDays);
/**
 * smallBodies.vs in float, operation for operation: the GPU's answer to within rounding.
 * tests hold it to PositionAu; keep the two in step when either changes.
 */
glm::vec3 ShaderPositionAu(const Record& record, float dtDays);

/**
 * Apparent visual magnitude from the observer: H–G for asteroids (Bowell et al. 1989),
 * M1 + 5 log Δ + K1 log r for comets. Positions in AU, same frame.
 */
double ApparentMagnitude(const Elements& elements, const glm::dvec3& bodyAu, const glm::dvec3& observerAu);
/** Rough diameter (km) from H with an assumed geometric albedo (0.14 when unknown). */
double DiameterKmFromH(double h, double albedo = 0.14);

/** One chunk file of the index. */
struct ChunkInfo {
    std::string file;  // relative to the index: "mba-000.bin"
    std::string names; // designations, one line per object of the part ("" when not baked)
    Family family = Family::MainBelt;
    int part = 0;                 // index of the part within its family (brightest first)
    std::uint32_t count = 0;      // objects per epoch block
    std::vector<double> epochsJd; // block epochs, ascending
    double validFromJd = -1e300;  // the slice serves dates in [validFromJd, validToJd)
    double validToJd = 1e300;
    float hMin = 0.0f;
    float hMax = 0.0f;
    // H at every 1/16 of the part (17 values, ascending): the planner's count below a cutoff.
    std::vector<float> hEdges;
    std::size_t bytes = 0;

    bool MultiEpoch() const { return epochsJd.size() > 1; }
};

struct Index {
    int version = 0;
    std::string source;
    std::string generated;
    std::string closeApproaches; // file name relative to the index, "" if none
    std::vector<ChunkInfo> chunks;
    std::size_t objects = 0; // distinct objects (one slice per part counted)
};

/** Parse smallbodies/index.json. False (and an empty index) on anything malformed. */
bool ParseIndex(std::string_view json, Index& out, std::string& error);

/** A chunk file in memory: its header checked against the size it claims. */
struct Chunk {
    Family family = Family::MainBelt;
    std::uint32_t count = 0;
    std::vector<double> epochsJd;
    std::vector<std::uint8_t> bytes; // the whole file
    std::size_t recordOffset = 0;    // where block 0 starts

    std::size_t BlockCount() const { return epochsJd.size(); }
    /** Record `i` of block `block` (bounds are the caller's: count × BlockCount()). */
    Record At(std::size_t block, std::size_t i) const;
};
bool ParseChunk(std::vector<std::uint8_t> bytes, Chunk& out, std::string& error);
/** Bytes of a chunk file with these blocks (the C++ writer tests and tools use). */
std::vector<std::uint8_t> WriteChunk(Family family, const std::vector<double>& epochsJd,
                                     const std::vector<Record>& recordsEpochMajor);
/** The block whose epoch is nearest `jd` (0 for a single-epoch chunk). */
std::size_t BlockFor(const std::vector<double>& epochsJd, double jd);

/**
 * What to draw for a budget: the parts covering the brightest `budget` objects at `jd`, each
 * as one chunk (its slice for that date) and how many of its objects (a prefix: parts are
 * sorted by H). The cut-off H is shared by every family, so a budget takes the biggest
 * objects of the whole population rather than the first family in the file.
 */
struct Plan {
    struct Item {
        std::size_t chunk = 0; // into Index::chunks
        std::uint32_t drawCount = 0;
    };
    std::vector<Item> items;
    std::size_t total = 0;
    float hCutoff = 0.0f;
};
Plan PlanBudget(const Index& index, std::size_t budget, double jd, bool includeMainBelt = true);
/** Objects of `chunk` with H below `h`, from its hEdges (piecewise linear). */
double CountBelow(const ChunkInfo& chunk, float h);

/** A close approach to Earth from JPL's SBDB close-approach API, baked beside the index. */
struct CloseApproach {
    std::string designation; // "99942" for a numbered object, else the provisional designation
    double julianDate = 0.0; // TDB
    double distanceAu = 0.0; // nominal
    double velocityKmS = 0.0;
    double h = 0.0;
};
/** Parse close-approaches.json (sorted by date). */
bool ParseCloseApproaches(std::string_view json, std::vector<CloseApproach>& out, std::string& error);
/** The first approach after `jd` (nullptr when there is none). */
const CloseApproach* NextApproach(const std::vector<CloseApproach>& list, double jd);
/** The first approach of `designation` after `jd`. */
const CloseApproach* NextApproachOf(const std::vector<CloseApproach>& list, std::string_view designation, double jd);
/**
 * The CAD designation of a names-file line: "(433) Eros" → "433", "2024 YR4" → "2024 YR4",
 * "(99942) Apophis" → "99942".
 */
std::string CadDesignation(std::string_view readableName);

} // namespace SmallBodies

#endif // SOLARSYSTEM_ASTRO_SMALLBODYCATALOG_H
