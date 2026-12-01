// The real asteroids and comets (docs/ARCHITECTURE.md §15): resource/smallbodies/ streamed
// under the tier's budget and handed to the small-bodies pass as a SmallBodyFrame. GL only
// through Renderer::SkyCatalog() (uploads, a picked record's readback).
#include "SmallBodyController.h"
#include "FrameContext.h"
#include "IAppModule.h"
#include "QualitySettings.h"
#include "Renderer.h"
#include "SimState.h"
#include "Solar_System/OrbitLayout.h"
#include "Solar_System/StarSystemCatalog.h"
#include "assets/WebResourceFetcher.h"
#include "astro/Ephemeris.h"
#include "astro/SkyCards.h"
#include "astro/SmallBodyCatalog.h"
#include "core/JobSystem.h"
#include "core/Log.h"
#include "render/SkyCatalogRenderer.h"
#include "render/SkyPick.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* kBase = "resource/smallbodies/";
constexpr int kMaxInFlight = 3;
constexpr int kUploadsPerFrame = 2;
// A date this far from the plan's re-plans it (NEO slices are decades; this only catches drift).
constexpr double kReplanDays = 30.0;

std::optional<std::vector<std::uint8_t>> ReadBytes(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

std::optional<std::string> ReadText(const std::string& path) {
    std::ifstream stream(path);
    if (!stream) {
        return std::nullopt;
    }
    std::ostringstream text;
    text << stream.rdbuf();
    return text.str();
}

/** Fetched bytes live in the page's asset cache; the MEMFS copy only grows the heap. */
void DropMemfsCopy(const std::string& path) {
#ifdef __EMSCRIPTEN__
    std::remove(path.c_str());
#else
    (void)path;
#endif
}

glm::vec3 FamilyColor(SmallBodies::Family family) {
    switch (family) {
        case SmallBodies::Family::MainBelt: return {0.78f, 0.74f, 0.68f};
        case SmallBodies::Family::NearEarth: return {1.0f, 0.62f, 0.28f};
        case SmallBodies::Family::Trojan: return {0.50f, 0.88f, 0.50f};
        case SmallBodies::Family::Centaur: return {0.92f, 0.82f, 0.42f};
        case SmallBodies::Family::TransNeptunian: return {0.55f, 0.68f, 1.0f};
        case SmallBodies::Family::Comet: return {0.45f, 0.95f, 1.0f};
    }
    return {1.0f, 1.0f, 1.0f};
}

/** OrbitLayout's AU → scene remap run backwards (it is monotonic, piecewise linear). */
double SceneDistanceToAu(double scene, const std::vector<glm::dvec2>& knots) {
    if (knots.empty() || scene <= 0.0) {
        return 0.0;
    }
    if (scene <= knots.front().y) {
        return knots.front().x * scene / knots.front().y;
    }
    for (std::size_t i = 1; i < knots.size(); ++i) {
        if (scene <= knots[i].y) {
            const double t = (scene - knots[i - 1].y) / (knots[i].y - knots[i - 1].y);
            return knots[i - 1].x + t * (knots[i].x - knots[i - 1].x);
        }
    }
    return knots.back().x * scene / knots.back().y;
}

glm::dvec3 EarthAu(double jd) {
    const Ephemeris::HelioLB earth = Ephemeris::Position(static_cast<int>(OrbitLayout::Body::Earth), jd);
    return earth.rAu * glm::dvec3(std::cos(earth.latRad) * std::cos(earth.lonRad),
                                  std::cos(earth.latRad) * std::sin(earth.lonRad), std::sin(earth.latRad));
}

} // namespace

SmallBodyController::SmallBodyController(const ModuleContext& app, Renderer& renderer)
    : _app(app), _renderer(renderer) {}

SmallBodyController::~SmallBodyController() = default;

void SmallBodyController::Configure(const QualityTierSettings& settings) {
    if (settings.smallBodyBudget != _budget || settings.realBelt != _realBelt) {
        _budget = settings.smallBodyBudget;
        _realBelt = settings.realBelt;
        _planDirty = true;
    }
}

void SmallBodyController::SetEnabled(bool enabled) {
    _enabled = enabled;
    _planDirty = true;
}

std::string SmallBodyController::FileUrl(const std::string& name) const {
    return std::string(kBase) + name;
}

std::string SmallBodyController::PartKey(std::size_t chunk) const {
    const SmallBodies::ChunkInfo& info = _index->chunks[chunk];
    return std::string(SmallBodies::FamilyId(info.family)) + "-" + std::to_string(info.part);
}

void SmallBodyController::StartIndexFetch() {
    _indexState = IndexState::Fetching;
    const std::string path = FileUrl("index.json");
    WebResourceFetcher::DownloadFile(path, path, [this, path](bool ok) {
        std::optional<std::string> text = ok ? ReadText(path) : std::nullopt;
        DropMemfsCopy(path);
        if (!text) {
            _indexState = IndexState::Missing;
            LOG_INFO("SmallBodies", "no catalogue deployed (%s); the belt stays procedural", path.c_str());
            return;
        }
        _indexState = IndexState::Parsing;
        _indexJob = Jobs::Submit([json = std::move(*text)]() -> std::shared_ptr<SmallBodies::Index> {
            auto index = std::make_shared<SmallBodies::Index>();
            std::string error;
            if (!SmallBodies::ParseIndex(json, *index, error)) {
                LOG_WARN("SmallBodies", "index.json: %s", error.c_str());
                return nullptr;
            }
            return index;
        });
    });
}

void SmallBodyController::Replan(double jd) {
    _plan = SmallBodies::PlanBudget(*_index, static_cast<std::size_t>(std::max(_budget, 0)), jd, _realBelt);
    _plannedJd = jd;
    _planDirty = false;
}

void SmallBodyController::Stream() {
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    int uploads = 0;
    std::vector<bool> planned(_index->chunks.size(), false);
    for (const SmallBodies::Plan::Item& item : _plan.items) {
        planned[item.chunk] = true;
        Resident& r = _residents[item.chunk];
        if (r.uploaded || r.failed) {
            continue;
        }
        if (r.parse.Valid() && r.parse.Ready()) {
            r.chunk = r.parse.Get();
            r.failed = r.chunk == nullptr;
        }
        if (r.chunk && uploads < kUploadsPerFrame) {
            r.uploaded = gpu->UploadSmallBodies(static_cast<std::uint32_t>(item.chunk), *r.chunk);
            LOG_DEBUG("SmallBodies", "%s resident (%u objects × %zu epochs)", _index->chunks[item.chunk].file.c_str(),
                      r.chunk->count, r.chunk->BlockCount());
            r.chunk.reset();
            ++uploads;
            continue;
        }
        if (r.fetching || r.parse.Valid() || r.chunk || r.failed || _inFlight >= kMaxInFlight) {
            continue;
        }
        const SmallBodies::ChunkInfo& info = _index->chunks[item.chunk];
        const std::string path = FileUrl(info.file);
        const std::uint32_t generation = _generation;
        const std::size_t index = item.chunk;
        r.fetching = true;
        ++_inFlight;
        WebResourceFetcher::DownloadFile(path, path, [this, path, generation, index, info](bool ok) {
            --_inFlight;
            const auto it = _residents.find(index);
            if (it == _residents.end() || generation != _generation) {
                DropMemfsCopy(path);
                return;
            }
            it->second.fetching = false;
            std::optional<std::vector<std::uint8_t>> bytes = ok ? ReadBytes(path) : std::nullopt;
            DropMemfsCopy(path);
            if (!bytes) {
                it->second.failed = true;
                LOG_WARN("SmallBodies", "could not fetch %s", path.c_str());
                return;
            }
            it->second.parse =
                Jobs::Submit([bytes = std::move(*bytes), info]() mutable -> std::shared_ptr<SmallBodies::Chunk> {
                    auto chunk = std::make_shared<SmallBodies::Chunk>();
                    std::string error;
                    if (!SmallBodies::ParseChunk(std::move(bytes), *chunk, error)) {
                        LOG_WARN("SmallBodies", "%s: %s", info.file.c_str(), error.c_str());
                        return nullptr;
                    }
                    if (chunk->count != info.count || chunk->epochsJd != info.epochsJd ||
                        chunk->count > SkyPick::kSlotStride) {
                        LOG_WARN("SmallBodies", "%s does not match its index entry", info.file.c_str());
                        return nullptr;
                    }
                    return chunk;
                });
        });
    }

    // Drop what the plan no longer wants, unless it still stands in for its replacement slice.
    for (auto it = _residents.begin(); it != _residents.end();) {
        if (planned[it->first]) {
            ++it;
            continue;
        }
        const SmallBodies::ChunkInfo& gone = _index->chunks[it->first];
        bool standsIn = false;
        for (const SmallBodies::Plan::Item& item : _plan.items) {
            const SmallBodies::ChunkInfo& want = _index->chunks[item.chunk];
            const auto found = _residents.find(item.chunk);
            const bool ready = found != _residents.end() && found->second.uploaded;
            standsIn = standsIn || (want.family == gone.family && want.part == gone.part && !ready);
        }
        if (standsIn && it->second.uploaded) {
            ++it;
            continue;
        }
        if (it->second.fetching) {
            ++it; // let the callback land; it is dropped next frame
            continue;
        }
        gpu->ForgetSmallBodies(static_cast<std::uint32_t>(it->first));
        it = _residents.erase(it);
    }
}

void SmallBodyController::Update(SimState& sim) {
    (void)sim;
    _frame.draws.clear();
    _drawsMainBelt = false;
    _drawsTno = false;
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    if (!gpu || !_enabled || _budget <= 0 || !StarSystemCatalog::IsSol()) {
        return;
    }
    if (gpu->Generation() != _generation) {
        // A lost context took every buffer: fetch again (the asset cache answers).
        _residents.clear();
        _generation = gpu->Generation();
        _planDirty = true;
    }
    if (_indexState == IndexState::Idle) {
        StartIndexFetch();
    }
    if (_indexState == IndexState::Parsing && _indexJob.Valid() && _indexJob.Ready()) {
        _index = _indexJob.Get();
        _indexState = _index ? IndexState::Ready : IndexState::Missing;
        if (_index) {
            LOG_INFO("SmallBodies", "catalogue: %zu objects in %zu chunks (%s)", _index->objects, _index->chunks.size(),
                     _index->generated.c_str());
        }
    }
    if (_indexState != IndexState::Ready) {
        return;
    }
    if (_approachState == ApproachState::Fetching) {
        EnsureApproaches(nullptr); // lands the parsed list and runs the cards waiting on it
    }
    const double jd = OrbitLayout::GetJulianDate();
    if (_planDirty || std::abs(jd - _plannedJd) > kReplanDays) {
        Replan(jd);
    }
    Stream();

    // The draws: every planned part with its slice for the date, or the slice it replaces
    // while that one is still on its way.
    for (const SmallBodies::Plan::Item& item : _plan.items) {
        std::size_t use = item.chunk;
        const auto found = _residents.find(item.chunk);
        if (found == _residents.end() || !found->second.uploaded) {
            const SmallBodies::ChunkInfo& want = _index->chunks[item.chunk];
            bool fallback = false;
            for (const auto& [index, resident] : _residents) {
                const SmallBodies::ChunkInfo& have = _index->chunks[index];
                if (resident.uploaded && have.family == want.family && have.part == want.part) {
                    use = index;
                    fallback = true;
                    break;
                }
            }
            if (!fallback) {
                continue;
            }
        }
        const SmallBodies::ChunkInfo& info = _index->chunks[use];
        const std::size_t block = SmallBodies::BlockFor(info.epochsJd, jd);
        SmallBodyFrame::Draw draw;
        draw.key = static_cast<std::uint32_t>(use);
        draw.first = static_cast<std::uint32_t>(block * info.count);
        draw.count = std::min(item.drawCount, info.count);
        draw.dtDays = static_cast<float>(jd - info.epochsJd[block]);
        draw.color = FamilyColor(info.family);
        draw.idBase = SkyPick::BaseId(SkyPick::Kind::SmallBody, static_cast<std::uint32_t>(use));
        draw.selected =
            _selectedSlot == static_cast<int>(use) && _selectedRow < draw.count ? static_cast<int>(_selectedRow) : -1;
        _frame.draws.push_back(draw);
        _drawsMainBelt = _drawsMainBelt || (info.family == SmallBodies::Family::MainBelt && info.part == 0);
        _drawsTno = _drawsTno || info.family == SmallBodies::Family::TransNeptunian;
    }
    _drawsMainBelt = _drawsMainBelt && _realBelt;
    _drawsTno = _drawsTno && _realBelt;

    const std::vector<glm::dvec2> knots = OrbitLayout::AuToSceneKnots();
    _frame.knots.clear();
    for (std::size_t i = 0; i < knots.size() && i < 16; ++i) {
        _frame.knots.emplace_back(static_cast<float>(knots[i].x), static_cast<float>(knots[i].y));
    }
    // The eye in heliocentric AU: the scene's direction (axes x, z, y = ecliptic x, y, z), the
    // distance mapped back through the scale mode's remap.
    const CameraView& head = _app.views[0];
    const glm::dvec3 eye = head.renderOrigin + glm::dvec3(head.headPosition);
    const double sceneDistance = glm::length(eye);
    const double au = SceneDistanceToAu(sceneDistance, knots);
    const glm::dvec3 dir = sceneDistance > 0.0 ? eye / sceneDistance : glm::dvec3(0.0);
    _frame.observerAu = glm::vec3(glm::dvec3(dir.x, dir.z, dir.y) * au);
    // Opacity is flux-scaled (smallBodies.vs): summed over the crowd the belt has one surface
    // brightness from any distance. The more objects are drawn, the less each one carries, so
    // a Full budget and a Low one show the same band; a tiny floor keeps a lone rock findable.
    std::size_t drawn = 0;
    for (const SmallBodyFrame::Draw& draw : _frame.draws) {
        drawn += draw.count;
    }
    _frame.limitMag = 19.5f;
    _frame.fluxScale = std::clamp(6000.0f / static_cast<float>(std::max<std::size_t>(drawn, 1)), 0.002f, 1.0f);
    // The floor carries the crowd: with the belt's radius R on screen ∝ R / d, a pixel holds
    // ~N·d²/R² rocks, so each keeps ∝ R² / (N·d²) and the band reads the same from the inner
    // system or from past Neptune, in either scale mode (R from the scene's own remap).
    const double beltRadius = OrbitLayout::AuToSceneDistanceDouble(2.7);
    const double eyeDistance = std::max(sceneDistance, 0.25 * beltRadius);
    const double crowd =
        static_cast<double>(std::max<std::size_t>(drawn, 1)) * (eyeDistance * eyeDistance) / (beltRadius * beltRadius);
    const double floor = std::clamp(1.0e5 / crowd, 1e-6, 0.6);
    // An 8-bit target rounds an additive 0.002 away: below a representable floor, draw a share
    // of the faint rocks at that floor instead (smallBodies.vs's hash), the same on average.
    constexpr double kSmallestFloor = 0.012;
    _frame.minAlpha = static_cast<float>(std::max(floor, kSmallestFloor));
    _frame.keep = static_cast<float>(std::min(1.0, floor / kSmallestFloor));
}

void SmallBodyController::Contribute(SceneSnapshot& scene) {
    scene.smallBodies = _frame.draws.empty() ? nullptr : &_frame;
}

void SmallBodyController::Select(int slot, std::uint32_t row) {
    _selectedSlot = slot;
    _selectedRow = row;
}

void SmallBodyController::EnsureNames(int chunk, std::function<void()> then) {
    const std::string key = PartKey(static_cast<std::size_t>(chunk));
    if (_names.count(key) != 0) {
        then();
        return;
    }
    auto& waiting = _namesWaiting[key];
    waiting.push_back(std::move(then));
    if (waiting.size() > 1) {
        return; // already on its way
    }
    const std::string file = _index->chunks[static_cast<std::size_t>(chunk)].names;
    const std::string path = FileUrl(file);
    WebResourceFetcher::DownloadFile(path, path, [this, key, path, file](bool ok) {
        std::vector<std::string> lines;
        if (const std::optional<std::string> text = ok && !file.empty() ? ReadText(path) : std::nullopt) {
            std::istringstream in(*text);
            for (std::string line; std::getline(in, line);) {
                lines.push_back(std::move(line));
            }
        }
        DropMemfsCopy(path);
        // A few parts at most stay in memory: a card is for one object at a time.
        if (_names.size() >= 4) {
            _names.erase(_names.begin());
        }
        _names[key] = std::move(lines);
        std::vector<std::function<void()>> callbacks = std::move(_namesWaiting[key]);
        _namesWaiting.erase(key);
        for (auto& callback : callbacks) {
            callback();
        }
    });
}

void SmallBodyController::EnsureApproaches(std::function<void()> then) {
    if (_approachState == ApproachState::Ready || _approachState == ApproachState::Missing) {
        if (then) {
            then();
        }
        return;
    }
    if (then) {
        _approachesWaiting.push_back(std::move(then));
    }
    if (_approachState == ApproachState::Fetching) {
        if (_approachJob.Valid() && _approachJob.Ready()) {
            _approaches = _approachJob.Get();
            _approachState = _approaches ? ApproachState::Ready : ApproachState::Missing;
            std::vector<std::function<void()>> callbacks = std::move(_approachesWaiting);
            _approachesWaiting.clear();
            for (auto& callback : callbacks) {
                callback();
            }
        }
        return;
    }
    if (!_index || _index->closeApproaches.empty()) {
        _approachState = ApproachState::Missing;
        std::vector<std::function<void()>> callbacks = std::move(_approachesWaiting);
        _approachesWaiting.clear();
        for (auto& callback : callbacks) {
            callback();
        }
        return;
    }
    _approachState = ApproachState::Fetching;
    const std::string path = FileUrl(_index->closeApproaches);
    WebResourceFetcher::DownloadFile(path, path, [this, path](bool ok) {
        std::optional<std::string> text = ok ? ReadText(path) : std::nullopt;
        DropMemfsCopy(path);
        _approachJob =
            Jobs::Submit([json = text ? std::move(*text)
                                      : std::string()]() -> std::shared_ptr<std::vector<SmallBodies::CloseApproach>> {
                auto list = std::make_shared<std::vector<SmallBodies::CloseApproach>>();
                std::string error;
                if (json.empty() || !SmallBodies::ParseCloseApproaches(json, *list, error)) {
                    if (!json.empty()) {
                        LOG_WARN("SmallBodies", "close-approaches.json: %s", error.c_str());
                    }
                    return nullptr;
                }
                return list;
            });
    });
}

void SmallBodyController::Describe(std::uint32_t slot, std::uint32_t row,
                                   const std::function<void(std::string)>& done) {
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    if (!_index || !gpu || slot >= _index->chunks.size()) {
        done(SkyCards::NoneJson());
        return;
    }
    const SmallBodies::ChunkInfo& info = _index->chunks[slot];
    const double jd = OrbitLayout::GetJulianDate();
    const std::size_t block = SmallBodies::BlockFor(info.epochsJd, jd);
    const std::optional<SmallBodies::Record> record = gpu->ReadSmallBody(slot, block * info.count + row);
    if (!record || row >= info.count) {
        done(SkyCards::NoneJson());
        return;
    }
    SkyCards::SmallBodyFacts facts;
    facts.family = info.family;
    facts.record = *record;
    facts.blockEpochJd = info.epochsJd[block];
    facts.julianDate = jd;
    facts.earthAu = EarthAu(jd);
    const std::string key = PartKey(slot);
    EnsureNames(static_cast<int>(slot), [this, facts, key, row, done]() mutable {
        const auto names = _names.find(key);
        facts.name = names != _names.end() && row < names->second.size() ? names->second[row] : std::string();
        if (facts.name.empty()) {
            facts.name = facts.record.number ? "(" + std::to_string(facts.record.number) + ")" : "unnamed";
        }
        EnsureApproaches([this, facts, done]() mutable {
            facts.approachesLoaded = _approachState == ApproachState::Ready;
            if (_approaches) {
                facts.nextApproach = SmallBodies::NextApproachOf(*_approaches, SmallBodies::CadDesignation(facts.name),
                                                                 facts.julianDate);
            }
            done(SkyCards::SmallBodyJson(facts));
        });
    });
}

std::string SmallBodyController::NextFlybyJson(double jd) {
    if (_indexState != IndexState::Ready) {
        return SkyCards::NextFlybyJson(nullptr, _indexState == IndexState::Missing);
    }
    EnsureApproaches(nullptr);
    if (_approachState != ApproachState::Ready || !_approaches) {
        return SkyCards::NextFlybyJson(nullptr, _approachState == ApproachState::Missing);
    }
    return SkyCards::NextFlybyJson(SmallBodies::NextApproach(*_approaches, jd), true);
}

std::string SmallBodyController::StatsJson() const {
    int resident = 0;
    for (const auto& [index, r] : _residents) {
        resident += r.uploaded ? 1 : 0;
    }
    std::size_t drawn = 0;
    for (const SmallBodyFrame::Draw& draw : _frame.draws) {
        drawn += draw.count;
    }
    const char* state = "idle";
    switch (_indexState) {
        case IndexState::Idle: state = "idle"; break;
        case IndexState::Fetching:
        case IndexState::Parsing: state = "loading"; break;
        case IndexState::Ready: state = "ready"; break;
        case IndexState::Missing: state = "missing"; break;
    }
    char buffer[320];
    std::snprintf(buffer, sizeof(buffer),
                  "{\"state\":\"%s\",\"enabled\":%s,\"budget\":%d,\"catalogue\":%zu,\"planned\":%zu,\"drawn\":%zu,"
                  "\"residentChunks\":%d,\"inFlight\":%d,\"realBelt\":%s}",
                  state, _enabled ? "true" : "false", _budget, _index ? _index->objects : std::size_t{0}, _plan.total,
                  drawn, resident, _inFlight, _drawsMainBelt ? "true" : "false");
    return buffer;
}
