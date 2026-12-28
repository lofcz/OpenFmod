#ifndef OPENFMOD_STUDIO_RUNTIME_CONTEXT_HPP
#define OPENFMOD_STUDIO_RUNTIME_CONTEXT_HPP
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Parameter/Scope.hpp"
#include "OpenFmod/Studio/Playback/Factory.hpp"
#include "OpenFmod/Studio/Timeline/Timing/Clock.hpp"
#include <random>
namespace OpenFmod::Studio {
struct RenderProfile;
struct EventRouting {
    EventRouting(BusGraph& graph, const Event& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile);
    ~EventRouting();
    BusGraph& Graph;
    std::shared_ptr<EventRouting> Parent;
    std::uint64_t Scope{};
    float ListenerDistance{};
};
class RuntimeContext : public std::enable_shared_from_this<RuntimeContext> {
public:
    RuntimeContext(std::uint32_t sampleRate, std::uint32_t seed);
    std::shared_ptr<EventInstance> Create(const Bank::Guid& event, std::shared_ptr<EventRouting> parent = {}, std::optional<Bank::Guid> input = {}, EventCreationProfile* profile = nullptr);
    bool Admit(EventInstance& event);
    void Virtualize();
    void Retain(const std::shared_ptr<EventInstance>& event);
    void StopAll(bool immediate);
    void Render(float* stereo, std::size_t frames, RenderProfile* profile);
    float Random();
    bool IsOneshot(const Bank::Guid& event);
    // Clock ticks between a start and the first sound of an event.
    std::uint64_t GetStartDelay(const Bank::Guid& event);
    std::shared_ptr<const AutomationBindings> GetAutomationBindings(const Event& event);
    std::uint32_t GetTimelineDuration(const Bank::Guid& id, const TimelineResource& timeline);
    Library Resources;
    SourceLibrary Sources;
    BusGraph Buses;
    ParameterScope Globals;
    PlaylistState Playlists;
    ProgrammerSoundFactory Programmer;
    std::function<void(const Bank::Guid&, const char*)> EventError;
    TimelineClock Clock;
    std::uint32_t SampleRate;
    std::uint32_t MixBlock{1024};
    std::vector<std::function<void()>> Commands;
    std::vector<std::weak_ptr<EventInstance>> Events;
private:
    std::mt19937 generator;
    std::map<Bank::Guid, bool> oneshotEvents;
    std::map<Bank::Guid, std::uint32_t> schedulingModes;
    std::map<Bank::Guid, std::shared_ptr<const AutomationBindings>> automationBindings;
    std::map<Bank::Guid, std::uint32_t> timelineDurations;
    std::map<Bank::Guid, std::vector<Bank::Guid>> limitedGroups;
    std::uint64_t inspectionRevision{};
    void refreshInspectionCache();
    const std::vector<Bank::Guid>& limitedGroupBuses(const Bank::Guid& inputBus);
    std::vector<std::shared_ptr<EventInstance>> retained;
    std::map<Bank::Guid, std::uint64_t> lastStarts;
    std::uint64_t launchSequence{};
    // What the last look for crowded events saw. Only a start can crowd one.
    bool crowded{true};
    std::uint64_t crowdedLaunch{};
    std::uint64_t crowdedRevision{};
    std::vector<SnapshotLayer> snapshots;
    std::vector<std::function<void()>> pendingCommands;
    bool rendering{};
};
}
#endif
