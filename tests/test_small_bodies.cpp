// The real small-body catalog (src/astro/SmallBodyCatalog.h, docs/ARCHITECTURE.md §15): the
// 32-byte record, the Kepler solve smallBodies.vs mirrors, the streaming budget, and the baked
// fixture in tests/data/smallbodies/ (scripts/bake-small-bodies.py --only …) held to JPL
// Horizons vectors fetched with scripts/check-small-bodies-horizons.py --json.
#include "astro/SmallBodyCatalog.h"
#include "core/Json.h"

#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace {

using namespace SmallBodies; // NOLINT(google-build-using-namespace): test file

constexpr double kPi = 3.14159265358979323846;
const std::string kFixture = std::string(SOLARSYSTEM_SOURCE_DIR) + "/tests/data/smallbodies/";

std::vector<std::uint8_t> ReadBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::string ReadText(const std::string& path) {
    std::ifstream in(path);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::vector<std::string> ReadLines(const std::string& path) {
    std::vector<std::string> lines;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    return lines;
}

Elements SampleOrbit(double a, double e, double iDeg) {
    Elements el;
    el.aAu = a;
    el.e = e;
    el.iRad = iDeg * kPi / 180.0;
    el.nodeRad = 1.1;
    el.periRad = 4.2;
    el.meanAnomalyRad = 2.5;
    el.meanMotionRadPerDay = 0.01720209895 / std::pow(a, 1.5);
    el.h = 15.3;
    el.slope = 0.15;
    return el;
}

TEST(SmallBodies, RecordIs32BytesAndRoundTrips) {
    static_assert(sizeof(Record) == 32);
    const Elements el = SampleOrbit(2.7, 0.15, 12.0);
    const Record r = Encode(el, 433, kFlagNeo);
    const Elements back = Decode(r);
    EXPECT_FLOAT_EQ(static_cast<float>(back.aAu), 2.7f);
    EXPECT_NEAR(back.iRad, el.iRad, kPi / 65535.0);
    EXPECT_NEAR(back.nodeRad, el.nodeRad, kPi / 65535.0);
    EXPECT_NEAR(back.periRad, el.periRad, kPi / 65535.0);
    EXPECT_NEAR(back.h, 15.3, 1.0 / 1000.0);
    EXPECT_NEAR(back.slope, 0.15, 0.005);
    EXPECT_EQ(r.number, 433u);
    EXPECT_EQ(r.flags, kFlagNeo);
    EXPECT_FALSE(back.comet);
}

TEST(SmallBodies, CometMagnitudeLawUsesK1) {
    Elements el = SampleOrbit(17.8, 0.967, 162.0);
    el.comet = true;
    el.h = 5.5;
    el.slope = 10.0; // K1
    const Record r = Encode(el, 0, 0);
    EXPECT_TRUE(r.flags & kFlagComet);
    const Elements back = Decode(r);
    EXPECT_TRUE(back.comet);
    EXPECT_NEAR(back.slope, 10.0, 0.05);
    // m = M1 + 5 log Δ + K1 log r: at r = 1, Δ = 1 it is M1.
    const double m = ApparentMagnitude(back, glm::dvec3(1.0, 0.0, 0.0), glm::dvec3(1.0, 1.0, 0.0));
    EXPECT_NEAR(m, 5.5, 1e-9);
}

TEST(SmallBodies, AsteroidMagnitudeAtOppositionIsHPlusDistanceTerm) {
    const Elements el = SampleOrbit(2.77, 0.08, 10.6);
    // Body at 2.5 AU, observer between it and the Sun at 1 AU: α = 0.
    const double m = ApparentMagnitude(el, glm::dvec3(2.5, 0.0, 0.0), glm::dvec3(1.0, 0.0, 0.0));
    EXPECT_NEAR(m, 15.3 + 5.0 * std::log10(2.5 * 1.5), 1e-9);
    // Seen from the side the phase function dims it.
    const double side = ApparentMagnitude(el, glm::dvec3(2.5, 0.0, 0.0), glm::dvec3(2.5, 1.5, 0.0));
    EXPECT_GT(side, 15.3 + 5.0 * std::log10(2.5 * 1.5) + 0.5);
}

TEST(SmallBodies, DiameterFromH) {
    // H = 3.34, p = 0.09 (Ceres): ~ 940 km.
    EXPECT_NEAR(DiameterKmFromH(3.34, 0.09), 950.0, 30.0);
    EXPECT_NEAR(DiameterKmFromH(22.0, 0.14), 0.13, 0.03);
}

TEST(SmallBodies, KeplerConvergesForEveryEccentricity) {
    for (const double e : {0.0, 0.1, 0.5, 0.9, 0.99, 0.999}) {
        for (int k = -40; k <= 40; ++k) {
            const double m = k * 0.157;
            const double eAnom = SolveKepler(m, e);
            double wrapped = std::fmod(m + kPi, 2.0 * kPi);
            wrapped = (wrapped < 0.0 ? wrapped + 2.0 * kPi : wrapped) - kPi;
            EXPECT_NEAR(eAnom - e * std::sin(eAnom), wrapped, 1e-12) << "e=" << e << " M=" << m;
        }
    }
}

TEST(SmallBodies, ShaderMirrorMatchesDoubleSolve) {
    // The float path smallBodies.vs runs, against the double reference, over a century of dt
    // and the eccentricities the bake keeps (comets to 0.999).
    struct Case {
        double a, e, i;
    };
    for (const Case c : {Case{2.7, 0.15, 12.0}, Case{1.1, 0.48, 6.0}, Case{0.92, 0.19, 3.3}, Case{39.5, 0.25, 17.0},
                         Case{17.8, 0.967, 162.0}, Case{3.0, 0.995, 40.0}}) {
        const Record r = Encode(SampleOrbit(c.a, c.e, c.i), 0, 0);
        const Elements el = Decode(r);
        for (const double dt : {0.0, 17.0, -365.0, 3652.5, -18262.0, 18262.0}) {
            const glm::dvec3 ref = PositionAu(el, dt);
            const glm::vec3 gpu = ShaderPositionAu(r, static_cast<float>(dt));
            // Float: a 1e-7 relative grid on the radius, plus the anomaly n·dt carries (its ulp grows
            // with the turns since the epoch; a NEO block is never more than a year away).
            const double turns = std::abs(el.meanMotionRadPerDay * dt);
            const double tolerance = c.a * (2e-6 + 2e-7 * turns) * (c.e > 0.98 ? 20.0 : 1.0);
            EXPECT_LT(glm::length(glm::dvec3(gpu) - ref), tolerance) << "a=" << c.a << " e=" << c.e << " dt=" << dt;
        }
    }
}

TEST(SmallBodies, PerihelionAndAphelionDistances) {
    const Elements el = SampleOrbit(2.0, 0.3, 5.0);
    double rMin = 1e9, rMax = 0.0;
    for (int k = 0; k < 2000; ++k) {
        const double r = glm::length(PositionAu(el, k * (2.0 * kPi / el.meanMotionRadPerDay) / 2000.0));
        rMin = std::min(rMin, r);
        rMax = std::max(rMax, r);
    }
    EXPECT_NEAR(rMin, 1.4, 1e-4);
    EXPECT_NEAR(rMax, 2.6, 1e-4);
}

TEST(SmallBodies, ChunkWriterAndParserAgree) {
    std::vector<Record> records;
    for (int k = 0; k < 6; ++k) {
        records.push_back(Encode(SampleOrbit(1.0 + k, 0.1, 5.0), static_cast<std::uint32_t>(k), 0));
    }
    const std::vector<double> epochs{2451545.0, 2452275.5, 2453006.0};
    const std::vector<std::uint8_t> bytes = WriteChunk(Family::NearEarth, epochs, records);
    Chunk chunk;
    std::string error;
    ASSERT_TRUE(ParseChunk(bytes, chunk, error)) << error;
    EXPECT_EQ(chunk.count, 2u);
    EXPECT_EQ(chunk.BlockCount(), 3u);
    EXPECT_EQ(chunk.family, Family::NearEarth);
    EXPECT_EQ(chunk.recordOffset % 16, 0u);
    EXPECT_EQ(chunk.At(2, 1).number, 5u);
    EXPECT_FLOAT_EQ(chunk.At(1, 0).a, 3.0f);

    std::vector<std::uint8_t> truncated = bytes;
    truncated.pop_back();
    EXPECT_FALSE(ParseChunk(truncated, chunk, error));
    std::vector<std::uint8_t> badMagic = bytes;
    badMagic[0] = 'X';
    EXPECT_FALSE(ParseChunk(badMagic, chunk, error));
}

TEST(SmallBodies, BlockForPicksTheNearestEpoch) {
    const std::vector<double> epochs{100.0, 200.0, 300.0};
    EXPECT_EQ(BlockFor(epochs, 0.0), 0u);
    EXPECT_EQ(BlockFor(epochs, 149.0), 0u);
    EXPECT_EQ(BlockFor(epochs, 151.0), 1u);
    EXPECT_EQ(BlockFor(epochs, 299.0), 2u);
    EXPECT_EQ(BlockFor(epochs, 1e6), 2u);
    EXPECT_EQ(BlockFor({42.0}, 1e6), 0u);
}

ChunkInfo MakeChunk(Family family, int part, std::uint32_t count, float hMin, float hMax) {
    ChunkInfo c;
    c.file = std::string(FamilyId(family)) + "-" + std::to_string(part) + ".bin";
    c.family = family;
    c.part = part;
    c.count = count;
    c.epochsJd = {2461200.5};
    c.hMin = hMin;
    c.hMax = hMax;
    for (int k = 0; k <= 16; ++k) {
        c.hEdges.push_back(hMin + (hMax - hMin) * static_cast<float>(k) / 16.0f);
    }
    return c;
}

TEST(SmallBodies, BudgetSharesOneMagnitudeCutoffAcrossFamilies) {
    Index index;
    index.chunks.push_back(MakeChunk(Family::MainBelt, 0, 100000, 3.0f, 13.0f));
    index.chunks.push_back(MakeChunk(Family::MainBelt, 1, 100000, 13.0f, 15.0f));
    index.chunks.push_back(MakeChunk(Family::NearEarth, 0, 1000, 9.0f, 29.0f));
    const Plan plan = PlanBudget(index, 120000, 2461200.5);
    EXPECT_LE(plan.total, 120000u);
    EXPECT_GT(plan.total, 119000u);
    std::map<std::size_t, std::uint32_t> drawn;
    for (const Plan::Item& item : plan.items) {
        drawn[item.chunk] = item.drawCount;
    }
    EXPECT_EQ(drawn[0], 100000u); // every bright main-belt rock
    EXPECT_GT(drawn[1], 15000u);  // a prefix of the next part
    EXPECT_GT(drawn[2], 0u);      // and the NEOs that bright
    EXPECT_LT(drawn[2], 1000u);
    EXPECT_EQ(plan.items.front().chunk, 0u); // brightest part first
    EXPECT_NEAR(plan.hCutoff, 13.0f + 2.0f * 0.2f, 0.1f);

    const Plan everything = PlanBudget(index, 10000000, 2461200.5);
    EXPECT_EQ(everything.total, 201000u);
    const Plan noBelt = PlanBudget(index, 10000000, 2461200.5, false);
    EXPECT_EQ(noBelt.total, 1000u);
    EXPECT_TRUE(PlanBudget(index, 0, 2461200.5).items.empty());
}

TEST(SmallBodies, BudgetPicksTheSliceServingTheDate) {
    Index index;
    ChunkInfo early = MakeChunk(Family::NearEarth, 0, 10, 15.0f, 20.0f);
    early.epochsJd = {2440000.5, 2441000.5};
    early.validToJd = 2442000.0;
    ChunkInfo late = early;
    late.file = "late.bin";
    late.epochsJd = {2443000.5, 2444000.5};
    late.validFromJd = 2442000.0;
    late.validToJd = 1e300;
    index.chunks = {early, late};
    ASSERT_EQ(PlanBudget(index, 100, 2441500.0).items.size(), 1u);
    EXPECT_EQ(PlanBudget(index, 100, 2441500.0).items[0].chunk, 0u);
    EXPECT_EQ(PlanBudget(index, 100, 2442000.0).items[0].chunk, 1u);
    EXPECT_EQ(PlanBudget(index, 100, 2500000.0).items[0].chunk, 1u);
    EXPECT_EQ(PlanBudget(index, 100, 2300000.0).items[0].chunk, 0u); // before every slice: the nearest
}

TEST(SmallBodies, IndexRejectsInconsistentChunks) {
    const std::string good = ReadText(kFixture + "index.json");
    Index index;
    std::string error;
    ASSERT_TRUE(ParseIndex(good, index, error)) << error;

    std::string badFormat = good;
    badFormat.replace(badFormat.find("ss-smallbodies"), 14, "ss-somethingel");
    EXPECT_FALSE(ParseIndex(badFormat, index, error));
    std::string badFamily = good;
    badFamily.replace(badFamily.find("\"family\": \"trojan\""), 18, "\"family\": \"trojax\"");
    EXPECT_FALSE(ParseIndex(badFamily, index, error));
    std::string escape = good;
    escape.replace(escape.find("\"mba-000.bin\""), 13, "\"../etc.bin\" ");
    EXPECT_FALSE(ParseIndex(escape, index, error));
    EXPECT_FALSE(ParseIndex("{}", index, error));
}

TEST(SmallBodies, FixtureChunksMatchTheirIndex) {
    Index index;
    std::string error;
    ASSERT_TRUE(ParseIndex(ReadText(kFixture + "index.json"), index, error)) << error;
    EXPECT_EQ(index.objects, 16u);
    std::map<Family, int> families;
    for (const ChunkInfo& info : index.chunks) {
        Chunk chunk;
        std::vector<std::uint8_t> bytes = ReadBytes(kFixture + info.file);
        EXPECT_EQ(bytes.size(), info.bytes) << info.file;
        ASSERT_TRUE(ParseChunk(std::move(bytes), chunk, error)) << info.file << ": " << error;
        EXPECT_EQ(chunk.family, info.family);
        EXPECT_EQ(chunk.count, info.count);
        EXPECT_EQ(chunk.epochsJd, info.epochsJd);
        EXPECT_EQ(ReadLines(kFixture + info.names).size(), info.count) << info.names;
        for (std::size_t i = 1; i < chunk.count; ++i) {
            EXPECT_LE(chunk.At(0, i - 1).absMag, chunk.At(0, i).absMag) << info.file << " is not sorted by H";
        }
        ++families[info.family];
    }
    EXPECT_EQ(families.size(), static_cast<std::size_t>(kFamilyCount));
    // Vesta (H 3.25) heads the main belt ahead of Ceres (H 3.34): parts are sorted by H.
    const auto mba = std::find_if(index.chunks.begin(), index.chunks.end(),
                                  [](const ChunkInfo& c) { return c.family == Family::MainBelt; });
    EXPECT_EQ(ReadLines(kFixture + mba->names).front(), "(4) Vesta");
    EXPECT_EQ(ReadLines(kFixture + mba->names).back(), "(1) Ceres");
}

struct Located {
    const ChunkInfo* chunk = nullptr;
    std::size_t row = 0;
};

/** The chunk (slice for `jd`) and row holding `name`, as the runtime finds it. */
Located Locate(const Index& index, const std::string& name, double jd) {
    Located best;
    double bestDistance = 1e300;
    for (const ChunkInfo& info : index.chunks) {
        const std::vector<std::string> names = ReadLines(kFixture + info.names);
        const auto it = std::find(names.begin(), names.end(), name);
        if (it == names.end()) {
            continue;
        }
        const double distance =
            jd < info.validFromJd ? info.validFromJd - jd : (jd >= info.validToJd ? jd - info.validToJd : 0.0);
        if (distance < bestDistance) {
            bestDistance = distance;
            best = {&info, static_cast<std::size_t>(it - names.begin())};
        }
    }
    return best;
}

TEST(SmallBodies, BakedPositionsMatchHorizons) {
    // The acceptance check of docs/ARCHITECTURE.md §15: NEOs over a century (n-body epochs,
    // 0.01 AU) and the single-epoch families near their epoch (quantised two-body).
    Index index;
    std::string error;
    ASSERT_TRUE(ParseIndex(ReadText(kFixture + "index.json"), index, error)) << error;
    Json::Value refs;
    ASSERT_TRUE(Json::ParseFile(kFixture + "horizons.json", refs, error)) << error;
    int checked = 0;
    int deep = 0;
    double worstNbody = 0.0;
    for (const Json::Value& sample : refs["samples"].Items()) {
        const std::string name = sample["name"].AsString("");
        const double jd = sample["jd"].AsNumber();
        const glm::dvec3 truth(sample["au"][0].AsNumber(), sample["au"][1].AsNumber(), sample["au"][2].AsNumber());
        const Located at = Locate(index, name, jd);
        ASSERT_NE(at.chunk, nullptr) << name;
        Chunk chunk;
        ASSERT_TRUE(ParseChunk(ReadBytes(kFixture + at.chunk->file), chunk, error)) << error;
        const std::size_t block = BlockFor(chunk.epochsJd, jd);
        const Record record = chunk.At(block, at.row);
        const double miss = glm::length(PositionAu(Decode(record), jd - chunk.epochsJd[block]) - truth);
        // What the GPU computes from the same record agrees to well under the tolerance.
        const glm::vec3 gpu = ShaderPositionAu(record, static_cast<float>(jd - chunk.epochsJd[block]));
        EXPECT_LT(glm::length(glm::dvec3(gpu) - truth), miss + 1e-4) << name << " " << sample["date"].AsString("");
        if (sample["afterDeepEncounter"].AsBool(false)) {
            ++deep;
            EXPECT_LT(miss, 2.0) << name; // chaotic past the flyby; only sane
            continue;
        }
        const bool nbody = sample["kind"].AsString("") == "nbody";
        if (nbody) {
            worstNbody = std::max(worstNbody, miss);
        }
        EXPECT_LT(miss, nbody ? 0.01 : 0.006) << name << " " << sample["date"].AsString("");
        ++checked;
    }
    EXPECT_GE(checked, 80);
    EXPECT_EQ(deep, 3);
    EXPECT_LT(worstNbody, 0.01);
}

TEST(SmallBodies, CloseApproachesParseAndSearch) {
    const std::string json = R"({"fields":["des","jd","distAu","vRelKmS","h"],"data":[
        ["99942",2462240.40,0.000254,7.42,19.09],
        ["2024 YR4",2465436.0,0.0018,13.0,23.9],
        ["99942",2475000.0,0.04,5.0,19.09]]})";
    std::vector<CloseApproach> list;
    std::string error;
    ASSERT_TRUE(ParseCloseApproaches(json, list, error)) << error;
    ASSERT_EQ(list.size(), 3u);
    EXPECT_EQ(NextApproach(list, 2461000.0)->designation, "99942");
    EXPECT_EQ(NextApproach(list, 2462240.40)->designation, "2024 YR4");
    EXPECT_EQ(NextApproach(list, 2480000.0), nullptr);
    EXPECT_DOUBLE_EQ(NextApproachOf(list, "99942", 2463000.0)->julianDate, 2475000.0);
    EXPECT_EQ(NextApproachOf(list, "433", 2400000.0), nullptr);
    EXPECT_FALSE(ParseCloseApproaches(R"({"fields":["des","jd"],"data":[]})", list, error));
    EXPECT_FALSE(ParseCloseApproaches(
        R"({"fields":["des","jd","distAu","vRelKmS","h"],"data":[["a",2.0,0.1,1,1],["b",1.0,0.1,1,1]]})", list, error));
}

TEST(SmallBodies, CadDesignationFromReadableNames) {
    EXPECT_EQ(CadDesignation("(433) Eros"), "433");
    EXPECT_EQ(CadDesignation("(99942) Apophis"), "99942");
    EXPECT_EQ(CadDesignation("2024 YR4"), "2024 YR4");
    EXPECT_EQ(CadDesignation("C/1995 O1 (Hale-Bopp)"), "C/1995 O1");
    EXPECT_EQ(CadDesignation("  1P/Halley "), "1P/Halley");
}

TEST(SmallBodies, FamilyIdsRoundTrip) {
    for (int k = 0; k < kFamilyCount; ++k) {
        Family family;
        ASSERT_TRUE(FamilyFromId(FamilyId(static_cast<Family>(k)), family));
        EXPECT_EQ(static_cast<int>(family), k);
    }
    Family family;
    EXPECT_FALSE(FamilyFromId("asteroid", family));
}

} // namespace
