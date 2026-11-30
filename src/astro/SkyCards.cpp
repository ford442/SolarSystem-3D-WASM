#include "SkyCards.h"

#include "SmallBodyCatalog.h"
#include "StarTiles.h"

#include <cmath>
#include <cstdio>
#include <string>
#include <string_view>

namespace SkyCards {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kRadToDeg = 180.0 / kPi;
constexpr double kLightYearsPerParsec = 3.26156;

std::string Number(double value, int digits = 6) {
    if (!std::isfinite(value)) {
        return "null";
    }
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.*g", digits, value);
    return buffer;
}

std::string Field(std::string_view key, const std::string& value) {
    return Quote(key) + ":" + value;
}

/** Effective temperature from BP−RP (via B−V, Ballesteros 2012), rounded to 10 K. */
double TemperatureK(double bpRp) {
    const double bv = StarTiles::BvFromBpRp(bpRp);
    const double kelvin = 4600.0 * (1.0 / (0.92 * bv + 1.7) + 1.0 / (0.92 * bv + 0.62));
    return std::round(kelvin / 10.0) * 10.0;
}

} // namespace

std::string Quote(std::string_view text) {
    std::string out = "\"";
    for (const char c : text) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(c));
                    out += buffer;
                } else {
                    out += c;
                }
        }
    }
    return out + "\"";
}

std::string SmallBodyJson(const SmallBodyFacts& facts) {
    const SmallBodies::Elements el = SmallBodies::Decode(facts.record);
    const glm::dvec3 position = SmallBodies::PositionAu(el, facts.julianDate - facts.blockEpochJd);
    const double sunDistance = glm::length(position);
    const double earthDistance = glm::length(position - facts.earthAu);
    const double magnitude = SmallBodies::ApparentMagnitude(el, position, facts.earthAu);
    const double periodYears = 2.0 * kPi / el.meanMotionRadPerDay / 365.25;
    const bool comet = el.comet;
    // Asteroid albedo by family: dark outer populations, brighter NEOs and inner belt (rough).
    double albedo = 0.14;
    if (facts.family == SmallBodies::Family::Trojan || facts.family == SmallBodies::Family::Centaur) {
        albedo = 0.07;
    } else if (facts.family == SmallBodies::Family::TransNeptunian) {
        albedo = 0.1;
    } else if (facts.family == SmallBodies::Family::NearEarth) {
        albedo = 0.2;
    }

    std::string json = "{";
    json += Field("kind", Quote("smallBody")) + ",";
    json += Field("name", Quote(facts.name)) + ",";
    json += Field("designation", Quote(SmallBodies::CadDesignation(facts.name))) + ",";
    json += Field("number", Number(facts.record.number, 10)) + ",";
    json += Field("family", Quote(SmallBodies::FamilyId(facts.family))) + ",";
    json += Field("familyName", Quote(SmallBodies::FamilyName(facts.family))) + ",";
    json += Field("comet", comet ? "true" : "false") + ",";
    json += Field("neo", (facts.record.flags & SmallBodies::kFlagNeo) ? "true" : "false") + ",";
    json += Field("pha", (facts.record.flags & SmallBodies::kFlagPha) ? "true" : "false") + ",";
    json += Field("absoluteMagnitude", Number(el.h, 4)) + ",";
    json += Field("diameterKm", comet ? "null" : Number(SmallBodies::DiameterKmFromH(el.h, albedo), 3)) + ",";
    json += Field("aAu", Number(el.aAu)) + ",";
    json += Field("e", Number(el.e, 4)) + ",";
    json += Field("iDeg", Number(el.iRad * kRadToDeg, 4)) + ",";
    json += Field("perihelionAu", Number(el.aAu * (1.0 - el.e), 4)) + ",";
    json += Field("aphelionAu", Number(el.aAu * (1.0 + el.e), 4)) + ",";
    json += Field("periodYears", Number(periodYears, 4)) + ",";
    json += Field("julianDate", Number(facts.julianDate, 12)) + ",";
    json += Field("elementsEpochJd", Number(facts.blockEpochJd, 12)) + ",";
    json += Field("sunDistanceAu", Number(sunDistance, 5)) + ",";
    json += Field("earthDistanceAu", Number(earthDistance, 5)) + ",";
    json += Field("magnitudeFromEarth", Number(magnitude, 3)) + ",";
    json += Field("approachesLoaded", facts.approachesLoaded ? "true" : "false") + ",";
    if (facts.nextApproach) {
        json += Field("nextApproach", "{" + Field("julianDate", Number(facts.nextApproach->julianDate, 12)) + "," +
                                          Field("distanceAu", Number(facts.nextApproach->distanceAu, 5)) + "," +
                                          Field("velocityKmS", Number(facts.nextApproach->velocityKmS, 4)) + "}");
    } else {
        json += Field("nextApproach", "null");
    }
    return json + "}";
}

std::string StarJson(const StarFacts& facts) {
    const StarTiles::Apparent seen = StarTiles::Reproject(facts.star, facts.viewerPc);
    const bool hasParallax = facts.star.parallaxMas > 0.0;
    const double distancePc =
        facts.isSun ? glm::length(facts.viewerPc) : (hasParallax ? 1000.0 / facts.star.parallaxMas : 0.0);
    std::string catalogue;
    if (facts.isSun) {
        catalogue = "Sun";
    } else if (facts.id < 0) {
        catalogue = "HIP " + std::to_string(-facts.id);
    } else if (facts.id > 0) {
        catalogue = "Gaia DR3 " + std::to_string(facts.id);
    }
    std::string json = "{";
    json += Field("kind", Quote("star")) + ",";
    json += Field("name", Quote(facts.name)) + ",";
    json += Field("catalogue", Quote(catalogue)) + ",";
    json += Field("source",
                  Quote(facts.isSun ? "the Sun"
                                    : ((facts.star.flags & StarTiles::kFlagHipparcos) ? "Hipparcos" : "Gaia DR3"))) +
            ",";
    json += Field("raDeg", Number(facts.star.raDeg, 8)) + ",";
    json += Field("decDeg", Number(facts.star.decDeg, 8)) + ",";
    json += Field("g", Number(facts.star.g, 4)) + ",";
    json += Field("bpRp", (facts.star.flags & StarTiles::kFlagNoColour) ? "null" : Number(facts.star.bpRp, 3)) + ",";
    json += Field("temperatureK", Number(TemperatureK(facts.star.bpRp), 5)) + ",";
    json += Field("parallaxMas", hasParallax ? Number(facts.star.parallaxMas, 6) : "null") + ",";
    json += Field("distanceLy", distancePc > 0.0 ? Number(distancePc * kLightYearsPerParsec, 5) : "null") + ",";
    json += Field("system", Quote(facts.systemId)) + ",";
    // From another system: where it is and how bright it is from there.
    const bool elsewhere = glm::length(facts.viewerPc) > 0.0;
    json += Field("apparentG", Number(facts.isSun ? facts.star.g : seen.g, 4)) + ",";
    json += Field("distanceHereLy", elsewhere && seen.distancePc > 0.0
                                        ? Number(seen.distancePc * kLightYearsPerParsec, 5)
                                        : (facts.isSun ? Number(distancePc * kLightYearsPerParsec, 5) : "null"));
    return json + "}";
}

std::string NoneJson() {
    return R"({"kind":"none"})";
}

std::string NextFlybyJson(const SmallBodies::CloseApproach* next, bool loaded) {
    if (!next) {
        return std::string(R"({"valid":false,"loaded":)") + (loaded ? "true" : "false") + "}";
    }
    return "{" + Field("valid", "true") + "," + Field("loaded", "true") + "," +
           Field("designation", Quote(next->designation)) + "," + Field("julianDate", Number(next->julianDate, 12)) +
           "," + Field("distanceAu", Number(next->distanceAu, 5)) + "," +
           Field("distanceLunar", Number(next->distanceAu / 0.00256955529, 4)) + "," +
           Field("velocityKmS", Number(next->velocityKmS, 4)) + "," + Field("h", Number(next->h, 4)) + "}";
}

} // namespace SkyCards
