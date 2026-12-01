#ifndef SOLARSYSTEM_STARFIELDCONTROLLER_H
#define SOLARSYSTEM_STARFIELDCONTROLLER_H
#include "FrameContext.h"
#include "IAppModule.h"
#include "SimState.h"
#include "astro/StarTiles.h"
#include "core/JobSystem.h"
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class Renderer;
struct QualityTierSettings;

/**
 * The real star field (docs/ARCHITECTURE.md §15). Layer 0 (G < 6, ~7 000 Gaia/Hipparcos stars)
 * is preloaded (resource/sky/stars_base.bin) and always resident; deeper layers
 * (resource/stars/, a deploy artifact) stream tile by tile down to the tier's
 * starMagnitudeLimit, the tiles in view first. Contribute hands the passes a StarFieldFrame:
 *
 *  - Explore (`star-field` pass): drawn behind the scene when on — by default outside Sol, where
 *    the cubemap's sky is the wrong one; in Sol the cubemap stays unless the page asks
 *    (SetMode). The sky is seen from the active system's host star: every star with a parallax
 *    is re-projected, and the Sun becomes a star of its own.
 *  - Observe: the layers deeper than the Bright Star Catalogue, inside the observe-sky pass;
 *    a telescope field (ObserveSky::TelescopeGain) is what shows them.
 */
class StarFieldController final : public IAppModule {
public:
    StarFieldController(const ModuleContext& app, Renderer& renderer);
    ~StarFieldController() override;

    const char* Name() const override { return "star-field"; }
    void Configure(const QualityTierSettings& settings);
    /** -1 auto (on outside Sol), 0 off, 1 on: the page's "Real star field" switch. */
    void SetMode(int mode) { _mode = mode < 0 ? -1 : (mode > 0 ? 1 : 0); }
    int Mode() const { return _mode; }
    /** Whether Explore draws the field this frame (the mode resolved for the active system). */
    bool ExploreActive() const;

    void Update(SimState& sim) override;
    void Contribute(SceneSnapshot& scene) override;

    /** Highlight a picked star (tile slot and index), or none with slot < 0. */
    void Select(int slot, std::uint32_t index);
    /** The card for a picked star (SkyCards::StarJson); a deep star's Gaia id may need a fetch. */
    void Describe(std::uint32_t slot, std::uint32_t index, const std::function<void(std::string)>& done);
    std::string StatsJson() const;

private:
    struct Tile {
        int layer = 0;
        std::int64_t pixel = 0;
        std::uint32_t count = 0;
        bool uploaded = false;
        bool fetching = false;
        bool failed = false;
        Jobs::Future<std::shared_ptr<StarTiles::Tile>> parse;
        std::shared_ptr<StarTiles::Tile> parsed;
    };
    static constexpr std::uint32_t kBaseSlot = 0;
    static constexpr std::uint32_t kSunSlot = 1;
    /** Slot of a deep tile: 2 + the pixels of every shallower streamed layer + pixel. */
    std::uint32_t SlotOf(int layer, std::int64_t pixel) const;
    bool SlotToTile(std::uint32_t slot, int& layer, std::int64_t& pixel) const;
    void LoadBase();
    void StartIndexFetch();
    void Stream(const glm::dvec3& viewEquatorial, double viewRadius, bool wantDeep);
    void UpdateSun();

    const ModuleContext& _app;
    Renderer& _renderer;
    int _mode = -1;
    float _limit = 6.0f;
    std::uint32_t _generation = 0;

    // Layer 0, parsed in a job from the preloaded file, and its proper names.
    Jobs::Future<std::shared_ptr<StarTiles::Tile>> _baseJob;
    std::shared_ptr<StarTiles::Tile> _base;
    std::map<std::uint32_t, std::string> _baseNames;
    bool _baseUploaded = false;

    enum class IndexState { Idle, Fetching, Parsing, Ready, Missing } _indexState = IndexState::Idle;
    Jobs::Future<std::shared_ptr<StarTiles::Index>> _indexJob;
    std::shared_ptr<StarTiles::Index> _index;
    std::map<std::uint32_t, Tile> _tiles; // deep tiles by slot
    int _inFlight = 0;

    std::string _sunFor; // the system the Sun's entry was made for ("" none)
    StarTiles::Star _sun;
    glm::dvec3 _viewerPc{0.0};
    StarFieldFrame _frame;
    int _selectedSlot = -1;
    std::uint32_t _selectedIndex = 0;
};

#endif // SOLARSYSTEM_STARFIELDCONTROLLER_H
