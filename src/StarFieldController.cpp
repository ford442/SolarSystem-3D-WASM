// The real star field (docs/ARCHITECTURE.md §15): the preloaded base layer, the deeper Gaia
// tiles streamed in view first, the viewpoint of the active star system and the Sun as one of
// its stars. GL only through Renderer::SkyCatalog().
#include "StarFieldController.h"
#include "FrameContext.h"
#include "IAppModule.h"
#include "ObserveState.h"
#include "QualitySettings.h"
#include "Renderer.h"
#include "SimState.h"
#include "Solar_System/OrbitLayout.h"
#include "Solar_System/StarSystemCatalog.h"
#include "assets/WebResourceFetcher.h"
#include "astro/HealPix.h"
#include "astro/Observer.h"
#include "astro/SkyCards.h"
#include "astro/StarTiles.h"
#include "core/JobSystem.h"
#include "core/Json.h"
#include "core/Log.h"
#include "render/SkyCatalogRenderer.h"
#include "render/SkyPick.h"
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <ios>
#include <iterator>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

constexpr const char* kBasePath = "resource/sky/stars_base.bin";
constexpr const char* kBaseNamesPath = "resource/sky/stars_base.names.json";
constexpr const char* kIndexPath = "resource/stars/index.json";
constexpr int kMaxInFlight = 4;
constexpr int kUploadsPerFrame = 3;
constexpr double kPi = 3.14159265358979323846;
// The cubemap's brightness under the real field: its Milky Way stays, its painted stars fade.
constexpr float kSkyboxDim = 0.3f;

std::optional<std::vector<std::uint8_t>> ReadBytes(const std::string& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return std::nullopt;
    }
    return std::vector<std::uint8_t>((std::istreambuf_iterator<char>(stream)), std::istreambuf_iterator<char>());
}

void DropMemfsCopy(const std::string& path) {
#ifdef __EMSCRIPTEN__
    std::remove(path.c_str());
#else
    (void)path;
#endif
}

double AngleBetween(const glm::dvec3& a, const glm::dvec3& b) {
    return std::acos(std::clamp(glm::dot(a, b), -1.0, 1.0));
}

} // namespace

StarFieldController::StarFieldController(const ModuleContext& app, Renderer& renderer)
    : _app(app), _renderer(renderer) {
#ifndef __EMSCRIPTEN__
    // SOLARSYSTEM_STARS=on|off|auto: the web's ?stars= (the settings panel's "Real star field").
    if (const char* value = std::getenv("SOLARSYSTEM_STARS")) {
        const std::string mode(value);
        _mode = mode == "on" || mode == "1" ? 1 : (mode == "off" || mode == "0" ? 0 : -1);
    }
#endif
}

StarFieldController::~StarFieldController() = default;

void StarFieldController::Configure(const QualityTierSettings& settings) {
    _limit = settings.starMagnitudeLimit;
    // A lower tier forgets the layers it no longer reaches.
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    for (auto it = _tiles.begin(); it != _tiles.end();) {
        const bool reached = _index && it->second.layer < static_cast<int>(_index->layers.size()) &&
                             _index->layers[static_cast<std::size_t>(it->second.layer)].gMin < _limit;
        if (reached || it->second.fetching) {
            ++it;
            continue;
        }
        if (gpu) {
            gpu->ForgetStars(it->first);
        }
        it = _tiles.erase(it);
    }
}

bool StarFieldController::ExploreActive() const {
    return _mode > 0 || (_mode < 0 && !StarSystemCatalog::IsSol());
}

std::uint32_t StarFieldController::SlotOf(int layer, std::int64_t pixel) const {
    std::uint32_t slot = 2;
    for (int l = 1; l < layer && _index && l < static_cast<int>(_index->layers.size()); ++l) {
        slot += static_cast<std::uint32_t>(HealPix::PixelCount(_index->layers[static_cast<std::size_t>(l)].order));
    }
    return slot + static_cast<std::uint32_t>(pixel);
}

bool StarFieldController::SlotToTile(std::uint32_t slot, int& layer, std::int64_t& pixel) const {
    if (!_index || slot < 2) {
        return false;
    }
    std::uint32_t at = slot - 2;
    for (std::size_t l = 1; l < _index->layers.size(); ++l) {
        const auto count = static_cast<std::uint32_t>(HealPix::PixelCount(_index->layers[l].order));
        if (at < count) {
            layer = static_cast<int>(l);
            pixel = at;
            return true;
        }
        at -= count;
    }
    return false;
}

void StarFieldController::LoadBase() {
    // Preloaded, so it is read now (no fetch) and parsed off the main thread.
    _baseJob = Jobs::Submit([bytes = ReadBytes(kBasePath)]() -> std::shared_ptr<StarTiles::Tile> {
        if (!bytes) {
            LOG_WARN("Stars", "%s missing: no real star field", kBasePath);
            return nullptr;
        }
        auto tile = std::make_shared<StarTiles::Tile>();
        std::string error;
        if (!StarTiles::ParseTile(*bytes, *tile, error) || tile->stars.size() >= SkyPick::kSlotStride) {
            LOG_WARN("Stars", "%s: %s", kBasePath, error.c_str());
            return nullptr;
        }
        return tile;
    });
    Json::Value names;
    std::string error;
    if (Json::ParseFile(kBaseNamesPath, names, error)) {
        for (const auto& [index, name] : names["names"].Members()) {
            _baseNames[static_cast<std::uint32_t>(std::atoi(index.c_str()))] = name.AsString("");
        }
    }
}

void StarFieldController::StartIndexFetch() {
    _indexState = IndexState::Fetching;
    WebResourceFetcher::DownloadFile(kIndexPath, kIndexPath, [this](bool ok) {
        std::optional<std::vector<std::uint8_t>> bytes = ok ? ReadBytes(kIndexPath) : std::nullopt;
        DropMemfsCopy(kIndexPath);
        if (!bytes) {
            _indexState = IndexState::Missing;
            LOG_INFO("Stars", "no deep Gaia layers deployed (%s); the base layer only", kIndexPath);
            return;
        }
        _indexState = IndexState::Parsing;
        _indexJob =
            Jobs::Submit([json = std::string(bytes->begin(), bytes->end())]() -> std::shared_ptr<StarTiles::Index> {
                auto index = std::make_shared<StarTiles::Index>();
                std::string error;
                if (!StarTiles::ParseIndex(json, *index, error)) {
                    LOG_WARN("Stars", "stars/index.json: %s", error.c_str());
                    return nullptr;
                }
                return index;
            });
    });
}

void StarFieldController::Stream(const glm::dvec3& viewEquatorial, double viewRadius, bool wantDeep) {
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    int uploads = 0;
    for (auto& [slot, tile] : _tiles) {
        if (tile.parse.Valid() && tile.parse.Ready()) {
            tile.parsed = tile.parse.Get();
            tile.failed = tile.parsed == nullptr;
        }
        if (tile.parsed && uploads < kUploadsPerFrame) {
            tile.uploaded = gpu->UploadStars(slot, tile.parsed->stars);
            tile.count = static_cast<std::uint32_t>(tile.parsed->stars.size());
            tile.parsed.reset();
            ++uploads;
        }
    }
    if (!wantDeep || _inFlight >= kMaxInFlight) {
        return;
    }
    // Tiles the limit reaches, in view first (shallow layers first), then the rest.
    struct Candidate {
        bool inView;
        int layer;
        double angle;
        std::int64_t pixel;
    };
    std::vector<Candidate> candidates;
    for (std::size_t l = 1; l < _index->layers.size(); ++l) {
        const StarTiles::Layer& layer = _index->layers[l];
        if (layer.gMin >= _limit) {
            break;
        }
        for (std::int64_t pixel = 0; pixel < HealPix::PixelCount(layer.order); ++pixel) {
            if (layer.tileSize[static_cast<std::size_t>(pixel)] == 0 ||
                _tiles.count(SlotOf(static_cast<int>(l), pixel)) != 0) {
                continue;
            }
            const double angle = AngleBetween(viewEquatorial, HealPix::PixToVec(layer.order, pixel));
            const bool inView = angle - HealPix::PixelBoundingRadius(layer.order, pixel) < viewRadius;
            candidates.push_back({inView, static_cast<int>(l), angle, pixel});
        }
    }
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b) {
        if (a.inView != b.inView) {
            return a.inView;
        }
        return a.layer != b.layer ? a.layer < b.layer : a.angle < b.angle;
    });
    for (const Candidate& c : candidates) {
        if (_inFlight >= kMaxInFlight) {
            break;
        }
        const std::uint32_t slot = SlotOf(c.layer, c.pixel);
        if (slot >= SkyPick::kMaxSlots) {
            continue;
        }
        Tile& tile = _tiles[slot];
        tile.layer = c.layer;
        tile.pixel = c.pixel;
        tile.fetching = true;
        ++_inFlight;
        const std::string path = "resource/" + StarTiles::TilePath(c.layer, c.pixel);
        const std::uint32_t generation = _generation;
        WebResourceFetcher::DownloadFile(
            path, path, [this, path, slot, generation, layer = c.layer, pixel = c.pixel](bool ok) {
                --_inFlight;
                const auto it = _tiles.find(slot);
                if (it == _tiles.end() || generation != _generation) {
                    DropMemfsCopy(path);
                    return;
                }
                it->second.fetching = false;
                std::optional<std::vector<std::uint8_t>> bytes = ok ? ReadBytes(path) : std::nullopt;
                DropMemfsCopy(path);
                if (!bytes) {
                    it->second.failed = true;
                    return;
                }
                it->second.parse =
                    Jobs::Submit([bytes = std::move(*bytes), layer, pixel, path]() -> std::shared_ptr<StarTiles::Tile> {
                        auto tile = std::make_shared<StarTiles::Tile>();
                        std::string error;
                        if (!StarTiles::ParseTile(bytes, *tile, error) || tile->layer != layer ||
                            tile->pixel != pixel || tile->stars.size() >= SkyPick::kSlotStride) {
                            LOG_WARN("Stars", "%s: %s", path.c_str(),
                                     error.empty() ? "does not match its index" : error.c_str());
                            return nullptr;
                        }
                        return tile;
                    });
            });
    }
}

void StarFieldController::UpdateSun() {
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    const std::string& id = StarSystemCatalog::ActiveId();
    if (_sunFor == id) {
        return;
    }
    _sunFor = id;
    if (StarSystemCatalog::IsSol()) {
        gpu->ForgetStars(kSunSlot);
        return;
    }
    _sun = StarTiles::SunSeenFrom(_viewerPc);
    gpu->UploadStars(kSunSlot, {StarTiles::Encode(_sun)});
    LOG_INFO("Stars", "from %s (%.2f pc) the Sun is a G %.2f star at RA %.1f°, Dec %+.1f°", id.c_str(),
             glm::length(_viewerPc), _sun.g, _sun.raDeg, _sun.decDeg);
}

void StarFieldController::Update(SimState& sim) {
    (void)sim;
    _frame.explore.clear();
    _frame.observe.clear();
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    if (!gpu) {
        return;
    }
    if (gpu->Generation() != _generation) {
        _generation = gpu->Generation();
        _baseUploaded = false;
        _tiles.clear();
        _sunFor.clear();
    }
    if (!_base && !_baseJob.Valid()) {
        LoadBase();
    }
    if (_baseJob.Valid() && _baseJob.Ready()) {
        _base = _baseJob.Get();
        if (_base) {
            LOG_INFO("Stars", "base layer: %zu stars (G < %.1f)", _base->stars.size(),
                     static_cast<double>(_base->gMax));
        }
    }
    if (_base && !_baseUploaded) {
        _baseUploaded = gpu->UploadStars(kBaseSlot, _base->stars);
    }

    const StarSystemCatalog::System* system = StarSystemCatalog::ActiveSystem();
    _viewerPc = StarSystemCatalog::IsSol() || !system
                    ? glm::dvec3(0.0)
                    : StarTiles::PositionPc(system->raDeg, system->decDeg, system->distancePc);
    UpdateSun();

    const bool observe = _app.observe.active;
    const bool explore = !observe && ExploreActive();
    // Where the view looks, in equatorial axes, and how far its corners reach.
    const CameraView& head = _app.views[0];
    glm::dvec3 front = glm::dvec3(head.front);
    if (observe) {
        // Observe's world is the horizon frame: equatorial = Hᵀ · horizon.
        const Observer::Mat3 h = Observer::HorizonFromEquatorialJ2000(OrbitLayout::GetJulianDate(), _app.observe.site);
        front = glm::dvec3(h.m[0][0] * front.x + h.m[1][0] * front.y + h.m[2][0] * front.z,
                           h.m[0][1] * front.x + h.m[1][1] * front.y + h.m[2][1] * front.z,
                           h.m[0][2] * front.x + h.m[1][2] * front.y + h.m[2][2] * front.z);
    } else {
        front = StarTiles::SceneToEquatorial(front);
    }
    front = glm::length(front) > 0.0 ? glm::normalize(front) : glm::dvec3(0.0, 0.0, 1.0);
    const double halfFov = 0.5 * static_cast<double>(head.zoomDeg) * kPi / 180.0;
    const double aspect = std::max(static_cast<double>(head.aspect), 1e-3);
    const double viewRadius = std::atan(std::tan(halfFov) * std::sqrt(1.0 + aspect * aspect)) + 0.02;

    const bool wantDeep = _limit > 6.0f && (explore || observe);
    if (wantDeep && _indexState == IndexState::Idle) {
        StartIndexFetch();
    }
    if (_indexState == IndexState::Parsing && _indexJob.Valid() && _indexJob.Ready()) {
        _index = _indexJob.Get();
        _indexState = _index ? IndexState::Ready : IndexState::Missing;
    }
    if (_indexState == IndexState::Ready) {
        Stream(front, viewRadius, wantDeep);
    }

    const auto selected = [this](std::uint32_t slot) {
        return _selectedSlot == static_cast<int>(slot) ? static_cast<int>(_selectedIndex) : -1;
    };
    const auto addTiles = [&](std::vector<StarFieldFrame::Draw>& out) {
        for (const auto& [slot, tile] : _tiles) {
            if (!tile.uploaded || !_index) {
                continue;
            }
            const StarTiles::Layer& layer = _index->layers[static_cast<std::size_t>(tile.layer)];
            if (layer.gMin >= _limit) {
                continue;
            }
            const double angle = AngleBetween(front, HealPix::PixToVec(layer.order, tile.pixel));
            if (angle - HealPix::PixelBoundingRadius(layer.order, tile.pixel) > viewRadius) {
                continue;
            }
            out.push_back({slot, tile.count, SkyPick::BaseId(SkyPick::Kind::Star, slot), selected(slot)});
        }
    };
    if (explore && _baseUploaded) {
        _frame.explore.push_back({kBaseSlot, static_cast<std::uint32_t>(_base->stars.size()),
                                  SkyPick::BaseId(SkyPick::Kind::Star, kBaseSlot), selected(kBaseSlot)});
        if (!StarSystemCatalog::IsSol()) {
            _frame.explore.push_back(
                {kSunSlot, 1u, SkyPick::BaseId(SkyPick::Kind::Star, kSunSlot), selected(kSunSlot)});
        }
        addTiles(_frame.explore);
    }
    if (observe && StarSystemCatalog::IsSol()) {
        addTiles(_frame.observe);
    }
    _frame.viewerPc = _viewerPc;
    _frame.exploreLimitMag = std::max(_limit, 6.0f) + 0.5f;
    _frame.skyboxDim = kSkyboxDim;
}

void StarFieldController::Contribute(SceneSnapshot& scene) {
    scene.starField = (_frame.explore.empty() && _frame.observe.empty()) ? nullptr : &_frame;
}

void StarFieldController::Select(int slot, std::uint32_t index) {
    _selectedSlot = slot;
    _selectedIndex = index;
}

void StarFieldController::Describe(std::uint32_t slot, std::uint32_t index,
                                   const std::function<void(std::string)>& done) {
    SkyCatalogRenderer* gpu = _renderer.SkyCatalog();
    SkyCards::StarFacts facts;
    facts.systemId = StarSystemCatalog::ActiveId();
    facts.viewerPc = _viewerPc;
    if (slot == kSunSlot && !StarSystemCatalog::IsSol()) {
        facts.isSun = true;
        facts.name = "Sun";
        facts.star = _sun;
        done(SkyCards::StarJson(facts));
        return;
    }
    const std::optional<StarTiles::Record> record = gpu ? gpu->ReadStar(slot, index) : std::nullopt;
    if (!record) {
        done(SkyCards::NoneJson());
        return;
    }
    facts.star = StarTiles::Decode(*record);
    if (slot == kBaseSlot) {
        const auto name = _baseNames.find(index);
        facts.name = name != _baseNames.end() ? name->second : std::string();
        done(SkyCards::StarJson(facts));
        return;
    }
    int layer = 0;
    std::int64_t pixel = 0;
    if (!SlotToTile(slot, layer, pixel)) {
        done(SkyCards::StarJson(facts));
        return;
    }
    // The tile's identifiers come on demand: only a pick needs them.
    const std::string path = "resource/" + StarTiles::TileIdsPath(layer, pixel);
    const auto tile = _tiles.find(slot);
    const std::size_t expected = tile != _tiles.end() ? tile->second.count : 0;
    WebResourceFetcher::DownloadFile(path, path, [path, facts, index, expected, done](bool ok) mutable {
        std::vector<std::int64_t> ids;
        std::string error;
        if (const std::optional<std::vector<std::uint8_t>> bytes = ok ? ReadBytes(path) : std::nullopt;
            bytes && StarTiles::ParseIds(*bytes, expected, ids, error) && index < ids.size()) {
            facts.id = ids[index];
        }
        DropMemfsCopy(path);
        done(SkyCards::StarJson(facts));
    });
}

std::string StarFieldController::StatsJson() const {
    int resident = 0;
    std::size_t stars = _baseUploaded && _base ? _base->stars.size() : 0;
    for (const auto& [slot, tile] : _tiles) {
        if (tile.uploaded) {
            ++resident;
            stars += tile.count;
        }
    }
    const char* state = _indexState == IndexState::Ready     ? "ready"
                        : _indexState == IndexState::Missing ? "missing"
                        : _indexState == IndexState::Idle    ? "base-only"
                                                             : "loading";
    char buffer[256];
    std::snprintf(
        buffer, sizeof(buffer),
        "{\"state\":\"%s\",\"mode\":%d,\"explore\":%s,\"limitG\":%.1f,\"residentTiles\":%d,\"residentStars\":%zu,"
        "\"inFlight\":%d}",
        state, _mode, ExploreActive() ? "true" : "false", static_cast<double>(_limit), resident, stars, _inFlight);
    return buffer;
}
