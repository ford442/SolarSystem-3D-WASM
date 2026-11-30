// The sky pick's GL-free half (src/render/SkyPick.h) and the card it ends in
// (src/astro/SkyCards.h), docs/ARCHITECTURE.md §15.
#include "astro/SkyCards.h"
#include "astro/SmallBodyCatalog.h"
#include "astro/StarTiles.h"
#include "core/Json.h"
#include "render/SkyPick.h"

#include <gtest/gtest.h>
#include <glm/glm.hpp>
#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

Json::Value Parse(const std::string& json) {
    Json::Value value;
    std::string error;
    EXPECT_TRUE(Json::Parse(json, value, error)) << error << "\n" << json;
    return value;
}

TEST(SkyPick, IdsRoundTrip) {
    const std::uint32_t rock = SkyPick::BaseId(SkyPick::Kind::SmallBody, 23) + 4567;
    const SkyPick::Hit hit = SkyPick::Decode(rock);
    EXPECT_EQ(hit.kind, SkyPick::Kind::SmallBody);
    EXPECT_EQ(hit.slot, 23u);
    EXPECT_EQ(hit.row, 4567u);
    const SkyPick::Hit star = SkyPick::Decode(SkyPick::BaseId(SkyPick::Kind::Star, 1021) + 131071);
    EXPECT_EQ(star.kind, SkyPick::Kind::Star);
    EXPECT_EQ(star.slot, 1021u);
    EXPECT_EQ(star.row, 131071u);
    EXPECT_EQ(SkyPick::Decode(0).kind, SkyPick::Kind::None);
    // The id fits the 30 bits it has for every slot a bake can produce.
    EXPECT_GE(SkyPick::kMaxSlots, 8192u);
}

TEST(SkyPick, PickMatrixCentresTheClick) {
    const glm::ivec4 viewport(0, 0, 800, 600);
    const glm::vec2 pixel(100.0f, 50.0f);
    const glm::mat4 pick = SkyPick::PickMatrix(pixel, viewport);
    const auto toNdc = [&](glm::vec2 p) {
        return glm::vec4(2.0f * p.x / viewport.z - 1.0f, 2.0f * p.y / viewport.w - 1.0f, 0.0f, 1.0f);
    };
    const glm::vec4 centre = pick * toNdc(pixel);
    EXPECT_NEAR(centre.x, 0.0f, 1e-5f);
    EXPECT_NEAR(centre.y, 0.0f, 1e-5f);
    // Half the target's width to the right lands on its right edge; scale is 1:1 in pixels.
    const float half = 0.5f * static_cast<float>(SkyPick::kTargetSize);
    EXPECT_NEAR((pick * toNdc(pixel + glm::vec2(half, 0.0f))).x, 1.0f, 1e-5f);
    EXPECT_NEAR((pick * toNdc(pixel - glm::vec2(0.0f, half))).y, -1.0f, 1e-5f);
    // w is untouched (it carries the perspective divide and log depth).
    const glm::vec4 clip(0.3f, -0.2f, 0.5f, 2.0f);
    EXPECT_FLOAT_EQ((pick * clip).w, 2.0f);
    EXPECT_FLOAT_EQ((pick * clip).z, 0.5f);
}

TEST(SkyPick, NearestHitToTheCentreWins) {
    const int n = SkyPick::kTargetSize;
    std::vector<std::uint32_t> ids(static_cast<std::size_t>(n * n), 0u);
    EXPECT_EQ(SkyPick::Nearest(ids), 0u);
    ids[0] = 11u;                                   // a corner
    ids[static_cast<std::size_t>(7 * n + 9)] = 22u; // two right of the centre
    EXPECT_EQ(SkyPick::Nearest(ids), 22u);
    ids[static_cast<std::size_t>(7 * n + 7)] = 33u; // the centre
    EXPECT_EQ(SkyPick::Nearest(ids), 33u);
    EXPECT_EQ(SkyPick::Nearest(std::vector<std::uint32_t>(3, 5u)), 0u); // a short readback is no hit
}

TEST(SkyCards, AsteroidCardCarriesItsOrbitAndApproach) {
    SmallBodies::Elements el;
    el.aAu = 0.9224;
    el.e = 0.1911;
    el.iRad = 3.341 * 3.14159265358979 / 180.0;
    el.nodeRad = 3.5586;
    el.periRad = 2.2110;
    el.meanAnomalyRad = 3.06;
    el.meanMotionRadPerDay = 0.01942;
    el.h = 19.09;
    el.slope = 0.24;
    SkyCards::SmallBodyFacts facts;
    facts.name = "(99942) Apophis";
    facts.family = SmallBodies::Family::NearEarth;
    facts.record = SmallBodies::Encode(el, 99942, SmallBodies::kFlagNeo | SmallBodies::kFlagPha);
    facts.blockEpochJd = 2461200.5;
    facts.julianDate = 2461200.5;
    facts.earthAu = glm::dvec3(-0.13, -1.0, 0.0);
    const SmallBodies::CloseApproach flyby{"99942", 2462240.40, 0.000254, 7.42, 19.09};
    facts.nextApproach = &flyby;
    facts.approachesLoaded = true;
    const Json::Value card = Parse(SkyCards::SmallBodyJson(facts));
    EXPECT_EQ(card["kind"].AsString(""), "smallBody");
    EXPECT_EQ(card["name"].AsString(""), "(99942) Apophis");
    EXPECT_EQ(card["designation"].AsString(""), "99942");
    EXPECT_TRUE(card["pha"].AsBool(false));
    EXPECT_EQ(card["family"].AsString(""), "neo");
    EXPECT_NEAR(card["perihelionAu"].AsNumber(), 0.746, 0.001);
    EXPECT_NEAR(card["periodYears"].AsNumber(), 0.886, 0.01);
    EXPECT_NEAR(card["diameterKm"].AsNumber(), 0.45, 0.15); // Apophis is ~0.34 km; H with p = 0.2
    EXPECT_NEAR(card["nextApproach"]["distanceAu"].AsNumber(), 0.000254, 1e-9);
    EXPECT_GT(card["sunDistanceAu"].AsNumber(), 0.7);
}

TEST(SkyCards, TheSunFromProximaHasACard) {
    SkyCards::StarFacts facts;
    facts.isSun = true;
    facts.name = "Sun";
    facts.systemId = "proxima-cen";
    facts.viewerPc = StarTiles::PositionPc(217.3934657, -62.6761821, 1.30119);
    facts.star = StarTiles::SunSeenFrom(facts.viewerPc);
    const Json::Value card = Parse(SkyCards::StarJson(facts));
    EXPECT_EQ(card["kind"].AsString(""), "star");
    EXPECT_EQ(card["catalogue"].AsString(""), "Sun");
    EXPECT_NEAR(card["apparentG"].AsNumber(), 0.24, 0.01);
    EXPECT_NEAR(card["distanceLy"].AsNumber(), 4.24, 0.01);
    EXPECT_NEAR(card["temperatureK"].AsNumber(), 5700.0, 300.0);
}

TEST(SkyCards, AGaiaStarNamesItsCatalogue) {
    SkyCards::StarFacts facts;
    facts.id = 5853498713190525696; // Proxima's Gaia DR3 source_id
    facts.systemId = "sol";
    facts.star.raDeg = 217.43;
    facts.star.decDeg = -62.68;
    facts.star.parallaxMas = 768.07;
    facts.star.g = 8.98;
    facts.star.bpRp = 3.8;
    const Json::Value card = Parse(SkyCards::StarJson(facts));
    EXPECT_EQ(card["catalogue"].AsString(""), "Gaia DR3 5853498713190525696");
    EXPECT_NEAR(card["distanceLy"].AsNumber(), 4.246, 0.01);
    EXPECT_LT(card["temperatureK"].AsNumber(), 3600.0);
    facts.id = -71683;
    EXPECT_EQ(Parse(SkyCards::StarJson(facts))["catalogue"].AsString(""), "HIP 71683");
}

TEST(SkyCards, NextFlybyAndEscaping) {
    const SmallBodies::CloseApproach next{"2024 YR4", 2465436.0, 0.0018, 13.0, 23.9};
    const Json::Value flyby = Parse(SkyCards::NextFlybyJson(&next, true));
    EXPECT_TRUE(flyby["valid"].AsBool(false));
    EXPECT_NEAR(flyby["distanceLunar"].AsNumber(), 0.70, 0.01);
    EXPECT_FALSE(Parse(SkyCards::NextFlybyJson(nullptr, false))["valid"].AsBool(true));
    EXPECT_EQ(SkyCards::Quote("a\"b\\c\n"), "\"a\\\"b\\\\c\\n\"");
    EXPECT_EQ(Parse(SkyCards::NoneJson())["kind"].AsString(""), "none");
}

} // namespace
