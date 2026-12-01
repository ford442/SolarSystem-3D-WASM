#ifndef SOLARSYSTEM_ASTRO_SKYCARDS_H
#define SOLARSYSTEM_ASTRO_SKYCARDS_H

#include "SmallBodyCatalog.h"
#include "StarTiles.h"
#include <glm/glm.hpp>
#include <cstdint>
#include <string>
#include <string_view>

/**
 * The educational card for a picked asteroid, comet or star (docs/ARCHITECTURE.md §15), as
 * the JSON web/src/skyObjectCard.ts shows. GL-free and unit-tested: every number on the card
 * is derived here from the record, the date and where Earth (or the viewer) is.
 */
namespace SkyCards {

struct SmallBodyFacts {
    std::string name; // the names file's line: "(433) Eros", "2024 YR4", "1P/Halley"
    SmallBodies::Family family = SmallBodies::Family::MainBelt;
    SmallBodies::Record record;
    double blockEpochJd = 0.0; // the epoch of the block the record came from
    double julianDate = 0.0;   // now
    glm::dvec3 earthAu{1.0, 0.0, 0.0};
    // The next Earth approach of this object after now; null with none (or none loaded yet).
    const SmallBodies::CloseApproach* nextApproach = nullptr;
    bool approachesLoaded = false;
};
std::string SmallBodyJson(const SmallBodyFacts& facts);

struct StarFacts {
    std::string name;    // proper name, or "" (the card falls back to the catalogue id)
    std::int64_t id = 0; // Gaia DR3 source_id, or -HIP; 0 when not known
    StarTiles::Star star;
    std::string systemId; // the active star system ("sol", "proxima-cen", …)
    glm::dvec3 viewerPc{0.0};
    bool isSun = false; // the Sun as seen from another system
};
std::string StarJson(const StarFacts& facts);

/** {"kind":"none"}: the click hit nothing. */
std::string NoneJson();

/** The sky-event chip's NEO line: the next close approach after `jd` (valid:false when none). */
std::string NextFlybyJson(const SmallBodies::CloseApproach* next, bool loaded);

/** A JSON string literal (quotes included) for UTF-8 `text`. */
std::string Quote(std::string_view text);

} // namespace SkyCards

#endif // SOLARSYSTEM_ASTRO_SKYCARDS_H
