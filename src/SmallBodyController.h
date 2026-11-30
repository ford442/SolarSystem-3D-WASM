#ifndef SOLARSYSTEM_SMALLBODYCONTROLLER_H
#define SOLARSYSTEM_SMALLBODYCONTROLLER_H
#include "FrameContext.h"
#include "IAppModule.h"
#include "SimState.h"
#include "astro/SmallBodyCatalog.h"
#include "core/JobSystem.h"
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

class Renderer;
struct QualityTierSettings;

/**
 * The real asteroids and comets (docs/ARCHITECTURE.md §15): resource/smallbodies/ (a deploy
 * artifact baked by scripts/bake-small-bodies.py) streamed under the tier's budget. Each frame
 * it plans which parts the brightest `smallBodyBudget` objects need at the date
 * (SmallBodies::PlanBudget — near-Earth objects come in time slices), fetches what is missing
 * through WebResourceFetcher (the page's asset cache answers a revisit), parses chunks in jobs,
 * uploads at most a couple a frame, and hands the renderer a SmallBodyFrame: which buffer,
 * which epoch block, how far past it. The GPU solves every orbit (smallBodies.vs).
 *
 * Sol only. A deployment without the catalogue keeps the procedural belt and logs it once.
 */
class SmallBodyController final : public IAppModule {
public:
    SmallBodyController(const ModuleContext& app, Renderer& renderer);
    ~SmallBodyController() override;

    const char* Name() const override { return "small-bodies"; }
    /** Budget and whether the real main belt replaces the procedural one (Medium+). */
    void Configure(const QualityTierSettings& settings);
    /** The page's "Real asteroids" switch (on by default; off draws nothing and keeps the procedural belt). */
    void SetEnabled(bool enabled);
    bool Enabled() const { return _enabled; }
    /** The real main belt is drawn this frame: the procedural belt's rocks should give way. */
    bool ReplacesBelt() const { return _drawsMainBelt; }
    /** Real trans-Neptunian objects are drawn: the procedural Kuiper disk gives way. */
    bool ReplacesKuiper() const { return _drawsTno; }

    void Update(SimState& sim) override;
    void Contribute(SceneSnapshot& scene) override;

    /** Highlight the picked object (chunk slot and row), or none with slot < 0. */
    void Select(int slot, std::uint32_t row);
    /**
     * The card for a picked object (SkyCards::SmallBodyJson). Its name and next close approach
     * may need a fetch, so `done` is called once they are in (at once when they already are).
     */
    void Describe(std::uint32_t slot, std::uint32_t row, const std::function<void(std::string)>& done);
    /** The next Earth flyby after `jd` (SkyCards::NextFlybyJson); starts loading the list on first use. */
    std::string NextFlybyJson(double jd);
    /** What is planned, resident and in flight, for the perf HUD and the page. */
    std::string StatsJson() const;

private:
    enum class IndexState { Idle, Fetching, Parsing, Ready, Missing };
    struct Resident {
        bool uploaded = false;
        bool fetching = false;
        Jobs::Future<std::shared_ptr<SmallBodies::Chunk>> parse;
        std::shared_ptr<SmallBodies::Chunk> chunk; // parsed, waiting for its upload
        bool failed = false;
    };
    void StartIndexFetch();
    void Replan(double jd);
    void Stream();
    void EnsureNames(int part, std::function<void()> then);
    void EnsureApproaches(std::function<void()> then);
    std::string PartKey(std::size_t chunk) const;
    std::string FileUrl(const std::string& name) const;

    const ModuleContext& _app;
    Renderer& _renderer;
    int _budget = 0;
    bool _realBelt = false;
    bool _enabled = true;

    IndexState _indexState = IndexState::Idle;
    Jobs::Future<std::shared_ptr<SmallBodies::Index>> _indexJob;
    std::shared_ptr<SmallBodies::Index> _index;
    SmallBodies::Plan _plan;
    double _plannedJd = 0.0;
    bool _planDirty = true;
    std::uint32_t _generation = 0; // SkyCatalogRenderer::Generation the residents belong to

    std::map<std::size_t, Resident> _residents; // by chunk index
    int _inFlight = 0;
    SmallBodyFrame _frame;
    bool _drawsMainBelt = false;
    bool _drawsTno = false;
    int _selectedSlot = -1;
    std::uint32_t _selectedRow = 0;

    // Names files by part key ("neo-000"), fetched on a pick; callbacks waiting on one.
    std::map<std::string, std::vector<std::string>> _names;
    std::map<std::string, std::vector<std::function<void()>>> _namesWaiting;
    // close-approaches.json, fetched on the first card or sky-event query.
    enum class ApproachState { Idle, Fetching, Ready, Missing } _approachState = ApproachState::Idle;
    Jobs::Future<std::shared_ptr<std::vector<SmallBodies::CloseApproach>>> _approachJob;
    std::shared_ptr<std::vector<SmallBodies::CloseApproach>> _approaches;
    std::vector<std::function<void()>> _approachesWaiting;
};

#endif // SOLARSYSTEM_SMALLBODYCONTROLLER_H
