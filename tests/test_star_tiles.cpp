// HEALPix (src/astro/HealPix.h) and the Gaia star tiles (src/astro/StarTiles.h,
// docs/ARCHITECTURE.md §15): the nested scheme, the 16-byte record, re-projection from another
// star, and the committed base layer (resource/sky/stars_base.bin, scripts/bake-gaia-tiles.py).
// tests/data/stars/ holds one baked deeper tile, which pins the baker's numpy HEALPix to ours.
#include "astro/HealPix.h"
#include "astro/StarTiles.h"
#include "core/Json.h"

#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr double kPi = 3.14159265358979323846;
const std::string kRoot = std::string(SOLARSYSTEM_SOURCE_DIR) + "/";

std::vector<std::uint8_t> ReadBytes(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

double AngleDeg(const glm::dvec3& a, const glm::dvec3& b) {
    return std::acos(std::clamp(glm::dot(glm::normalize(a), glm::normalize(b)), -1.0, 1.0)) * 180.0 / kPi;
}

TEST(HealPix, EveryPixelCentreMapsBackToItself) {
    for (int order = 0; order <= 5; ++order) {
        for (std::int64_t pix = 0; pix < HealPix::PixelCount(order); ++pix) {
            ASSERT_EQ(HealPix::VecToPix(order, HealPix::PixToVec(order, pix)), pix) << "order " << order;
        }
    }
}

TEST(HealPix, BaseFacesSitWhereTheSchemeSaysTheyDo) {
    // Face 4 is centred on the equator at φ = 0; faces 0–3 at z = 2/3, φ = 45°, 135°, …;
    // the north pole is in face 0's corner pixel.
    EXPECT_EQ(HealPix::AngToPix(0, 0.0, 0.0), 4);
    EXPECT_EQ(HealPix::AngToPix(0, 2.0 / 3.0 + 0.01, kPi / 4.0), 0);
    EXPECT_EQ(HealPix::AngToPix(0, 2.0 / 3.0 + 0.01, 3.0 * kPi / 4.0), 1);
    EXPECT_EQ(HealPix::AngToPix(0, -0.9, kPi / 4.0), 8);
    EXPECT_EQ(HealPix::AngToPix(0, 1.0, 0.0), 0);
    const glm::dvec3 face0 = HealPix::PixToVec(0, 0);
    EXPECT_NEAR(face0.z, 2.0 / 3.0, 1e-12);
    EXPECT_NEAR(std::atan2(face0.y, face0.x), kPi / 4.0, 1e-12);
    // Nested: the four children of pixel p at the next order are 4p … 4p + 3.
    for (std::int64_t child = 0; child < HealPix::PixelCount(3); ++child) {
        EXPECT_EQ(HealPix::VecToPix(2, HealPix::PixToVec(3, child)), child / 4);
    }
}

TEST(HealPix, PixelsHaveEqualArea) {
    std::mt19937 rng(7);
    std::uniform_real_distribution<double> uz(-1.0, 1.0), uphi(0.0, 2.0 * kPi);
    constexpr int kOrder = 1;
    constexpr int kSamples = 480000;
    std::vector<int> counts(static_cast<std::size_t>(HealPix::PixelCount(kOrder)), 0);
    for (int k = 0; k < kSamples; ++k) {
        ++counts[static_cast<std::size_t>(HealPix::AngToPix(kOrder, uz(rng), uphi(rng)))];
    }
    const double expected = static_cast<double>(kSamples) / counts.size();
    for (const int c : counts) {
        EXPECT_NEAR(c, expected, 5.0 * std::sqrt(expected)); // 5σ of a Poisson count
    }
}

TEST(HealPix, BoundingRadiusHoldsThePixel) {
    std::mt19937 rng(11);
    std::uniform_real_distribution<double> uz(-1.0, 1.0), uphi(0.0, 2.0 * kPi);
    constexpr int kOrder = 2;
    std::vector<double> radius(static_cast<std::size_t>(HealPix::PixelCount(kOrder)));
    for (std::int64_t p = 0; p < HealPix::PixelCount(kOrder); ++p) {
        radius[static_cast<std::size_t>(p)] = HealPix::PixelBoundingRadius(kOrder, p);
    }
    for (int k = 0; k < 20000; ++k) {
        const double z = uz(rng), phi = uphi(rng), s = std::sqrt(1.0 - z * z);
        const glm::dvec3 v(s * std::cos(phi), s * std::sin(phi), z);
        const std::int64_t p = HealPix::VecToPix(kOrder, v);
        const double away = std::acos(std::clamp(glm::dot(v, HealPix::PixToVec(kOrder, p)), -1.0, 1.0));
        ASSERT_LE(away, radius[static_cast<std::size_t>(p)]) << "pixel " << p;
    }
}

TEST(StarTiles, RecordRoundTripsToMilliarcseconds) {
    StarTiles::Star s;
    s.raDeg = 101.2871553;
    s.decDeg = -16.7161159;
    s.parallaxMas = 379.21;
    s.g = -1.52;
    s.bpRp = 0.02;
    const StarTiles::Star back = StarTiles::Decode(StarTiles::Encode(s));
    EXPECT_NEAR(back.raDeg, s.raDeg, 1e-7);
    EXPECT_NEAR(back.decDeg, s.decDeg, 1e-7);
    EXPECT_NEAR(back.parallaxMas, s.parallaxMas, 0.0101); // 0.02 mas steps
    EXPECT_NEAR(back.g, s.g, 0.001);
    EXPECT_NEAR(back.bpRp, s.bpRp, 0.001);
    s.raDeg = 359.99999999;
    EXPECT_LT(StarTiles::Decode(StarTiles::Encode(s)).raDeg, 360.0);
    s.raDeg = -10.0;
    EXPECT_NEAR(StarTiles::Decode(StarTiles::Encode(s)).raDeg, 350.0, 1e-7);
}

TEST(StarTiles, SceneAxesAreTheEcliptic) {
    // The vernal equinox is scene +X and the north ecliptic pole (RA 18h, Dec 66.56°) scene +Y.
    const glm::dvec3 equinox = StarTiles::EquatorialToScene(StarTiles::Direction(0.0, 0.0));
    EXPECT_NEAR(equinox.x, 1.0, 1e-12);
    const glm::dvec3 pole = StarTiles::EquatorialToScene(StarTiles::Direction(270.0, 90.0 - 23.4392911));
    EXPECT_NEAR(pole.y, 1.0, 1e-9);
    const glm::dvec3 any = StarTiles::Direction(37.0, -12.0);
    EXPECT_LT(glm::length(StarTiles::SceneToEquatorial(StarTiles::EquatorialToScene(any)) - any), 1e-12);
}

TEST(StarTiles, TheSunFromProximaIsAZeroMagnitudeStarInCassiopeia) {
    // Proxima Centauri: RA 217.39°, Dec −62.68°, 1.301 pc. The Sun is at the antipode,
    // RA 37.4°, Dec +62.7° (Cassiopeia), at G ≈ 4.67 + 5 log10(0.1301) ≈ 0.24.
    const glm::dvec3 proxima = StarTiles::PositionPc(217.3934657, -62.6761821, 1.30119);
    const StarTiles::Star sun = StarTiles::SunSeenFrom(proxima);
    EXPECT_NEAR(sun.raDeg, 37.39, 0.01);
    EXPECT_NEAR(sun.decDeg, 62.68, 0.01);
    EXPECT_NEAR(sun.g, 0.24, 0.01);
    // A star with no parallax does not move.
    StarTiles::Star far;
    far.raDeg = 10.0;
    far.decDeg = 20.0;
    far.g = 5.0;
    const StarTiles::Apparent same = StarTiles::Reproject(far, proxima);
    EXPECT_LT(AngleDeg(same.direction, StarTiles::Direction(10.0, 20.0)), 1e-12);
    EXPECT_DOUBLE_EQ(same.g, 5.0);
}

TEST(StarTiles, AlphaCentauriBlazesFromProxima) {
    // α Cen A: 1.339 pc in nearly Proxima's direction, 2.2° away. From Proxima (~13 000 AU off)
    // it is a −6.5ish star; a viewer at the star itself sees nothing.
    StarTiles::Star a;
    a.raDeg = 219.9021;
    a.decDeg = -60.8340;
    a.parallaxMas = 1000.0 / 1.339;
    a.g = -0.05;
    const glm::dvec3 proxima = StarTiles::PositionPc(217.3934657, -62.6761821, 1.30119);
    const StarTiles::Apparent seen = StarTiles::Reproject(a, proxima);
    EXPECT_TRUE(seen.visible);
    EXPECT_NEAR(seen.distancePc, 0.063, 0.01);
    EXPECT_LT(seen.g, -6.0);
    EXPECT_GT(seen.g, -7.5);
    const StarTiles::Apparent at = StarTiles::Reproject(a, StarTiles::PositionPc(a.raDeg, a.decDeg, 1.339));
    EXPECT_FALSE(at.visible);
}

TEST(StarTiles, NearbyStarsShiftAgainstTheFarOnes) {
    // From TRAPPIST-1 (12.4 pc) Sirius (2.64 pc) moves by tens of degrees; a 1 kpc star by ~0.6°.
    const glm::dvec3 trappist = StarTiles::PositionPc(346.6263919, -5.0434618, 12.42988881);
    StarTiles::Star sirius;
    sirius.raDeg = 101.2872;
    sirius.decDeg = -16.7161;
    sirius.parallaxMas = 379.21;
    sirius.g = -1.5;
    StarTiles::Star distant = sirius;
    distant.parallaxMas = 1.0;
    const glm::dvec3 home = StarTiles::Direction(sirius.raDeg, sirius.decDeg);
    EXPECT_GT(AngleDeg(StarTiles::Reproject(sirius, trappist).direction, home), 20.0);
    EXPECT_LT(AngleDeg(StarTiles::Reproject(distant, trappist).direction, home), 1.0);
    EXPECT_GT(StarTiles::Reproject(sirius, trappist).g, 1.0); // much fainter from there
}

TEST(StarTiles, TileWriterAndParserAgree) {
    StarTiles::Tile tile;
    tile.layer = 2;
    tile.order = 1;
    tile.pixel = 37;
    tile.gMin = 8.0f;
    tile.gMax = 9.5f;
    StarTiles::Star s;
    s.raDeg = 1.0;
    s.decDeg = 2.0;
    s.g = 8.5;
    tile.stars.push_back(StarTiles::Encode(s));
    const std::vector<std::uint8_t> bytes = StarTiles::WriteTile(tile);
    EXPECT_EQ(bytes.size(), StarTiles::kTileHeaderBytes + StarTiles::kRecordBytes);
    StarTiles::Tile back;
    std::string error;
    ASSERT_TRUE(StarTiles::ParseTile(bytes, back, error)) << error;
    EXPECT_EQ(back.layer, 2);
    EXPECT_EQ(back.order, 1);
    EXPECT_EQ(back.pixel, 37);
    EXPECT_FLOAT_EQ(back.gMax, 9.5f);
    ASSERT_EQ(back.stars.size(), 1u);
    std::vector<std::uint8_t> bad = bytes;
    bad.push_back(0);
    EXPECT_FALSE(StarTiles::ParseTile(bad, back, error));
    std::vector<std::int64_t> ids;
    EXPECT_FALSE(StarTiles::ParseIds(std::vector<std::uint8_t>(12, 0), 2, ids, error));
    ASSERT_TRUE(StarTiles::ParseIds(std::vector<std::uint8_t>(16, 0), 2, ids, error));
    EXPECT_EQ(StarTiles::TilePath(2, 37), "stars/L2/37.bin");
}

TEST(StarTiles, IndexListsContiguousLayers) {
    std::string tiles = "[";
    for (int p = 0; p < 12; ++p) {
        tiles += (p ? "," : "") + std::string("1");
    }
    tiles += "]";
    const std::string json = R"({"format":"ss-stars","version":1,"layers":[
        {"layer":0,"order":0,"gMin":-2,"gMax":6,"count":5000,"preloaded":"resource/sky/stars_base.bin"},
        {"layer":1,"order":0,"gMin":6,"gMax":8,"count":12,"tiles":)" +
                             tiles + "}]}";
    StarTiles::Index index;
    std::string error;
    ASSERT_TRUE(StarTiles::ParseIndex(json, index, error)) << error;
    EXPECT_EQ(index.layers.size(), 2u);
    EXPECT_EQ(StarTiles::LayersFor(index, 6.0f), std::vector<int>{0});
    EXPECT_EQ(StarTiles::LayersFor(index, 9.5f), (std::vector<int>{0, 1}));
    std::string gap = json;
    gap.replace(gap.find("\"gMin\":6"), 8, "\"gMin\":7");
    EXPECT_FALSE(StarTiles::ParseIndex(gap, index, error));
    std::string shortTiles = json;
    shortTiles.replace(shortTiles.find("[1,"), 3, "[");
    EXPECT_FALSE(StarTiles::ParseIndex(shortTiles, index, error));
}

TEST(StarTiles, CommittedBaseLayerIsTheBrightSky) {
    StarTiles::Tile base;
    std::string error;
    ASSERT_TRUE(StarTiles::ParseTile(ReadBytes(kRoot + "resource/sky/stars_base.bin"), base, error)) << error;
    EXPECT_EQ(base.layer, 0);
    EXPECT_EQ(base.pixel, StarTiles::kAllSky);
    EXPECT_GT(base.stars.size(), 4000u);
    EXPECT_LT(base.stars.size(), 9000u); // G < 6: what the Low tier and the .data budget allow
    for (std::size_t i = 1; i < base.stars.size(); ++i) {
        ASSERT_LE(base.stars[i - 1].g, base.stars[i].g) << "base layer not sorted by G at " << i;
    }
    // Sirius first, where it belongs, with its parallax; and its name in the sidecar.
    const StarTiles::Star sirius = StarTiles::Decode(base.stars.front());
    EXPECT_NEAR(sirius.raDeg, 101.287, 0.01);
    EXPECT_NEAR(sirius.decDeg, -16.716, 0.01);
    EXPECT_NEAR(sirius.parallaxMas, 379.2, 1.0);
    EXPECT_LT(sirius.g, -1.0);
    Json::Value names;
    ASSERT_TRUE(Json::ParseFile(kRoot + "resource/sky/stars_base.names.json", names, error)) << error;
    EXPECT_EQ(names["names"]["0"].AsString(""), "Sirius");
    EXPECT_GT(names["names"].Size(), 50u);
    // Most of the bright sky has a usable parallax (re-projection needs it).
    std::size_t withParallax = 0;
    for (const StarTiles::Record& r : base.stars) {
        withParallax += r.parallax > 0 ? 1 : 0;
    }
    EXPECT_GT(withParallax, base.stars.size() * 8 / 10);
}

TEST(StarTiles, BakedTileStarsFallInTheirPixel) {
    // A deeper-layer tile written by the baker's numpy HEALPix: every star must be in the
    // pixel the C++ code puts it in, or tiles would be culled while their stars are in view.
    StarTiles::Tile tile;
    std::string error;
    ASSERT_TRUE(StarTiles::ParseTile(ReadBytes(kRoot + "tests/data/stars/L1-sample.bin"), tile, error)) << error;
    ASSERT_NE(tile.pixel, StarTiles::kAllSky);
    ASSERT_GT(tile.stars.size(), 50u);
    for (const StarTiles::Record& r : tile.stars) {
        const StarTiles::Star s = StarTiles::Decode(r);
        EXPECT_EQ(HealPix::VecToPix(tile.order, StarTiles::Direction(s.raDeg, s.decDeg)), tile.pixel)
            << "RA " << s.raDeg << " Dec " << s.decDeg;
        EXPECT_GE(s.g, tile.gMin - 1e-3);
        EXPECT_LT(s.g, tile.gMax + 1e-3);
    }
}

} // namespace
