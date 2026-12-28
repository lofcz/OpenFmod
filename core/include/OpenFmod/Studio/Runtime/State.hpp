#ifndef OPENFMOD_STUDIO_RUNTIME_STATE_HPP
#define OPENFMOD_STUDIO_RUNTIME_STATE_HPP
#include "OpenFmod/Studio/Runtime/Context.hpp"
#include "OpenFmod/Studio/Event/Playback/Instruments.hpp"
#include "OpenFmod/Studio/Snapshot/Instance.hpp"
#include <cstddef>
#include "OpenFmod/Studio/Timeline/Timing/TempoGrid.hpp"
#include <deque>
namespace OpenFmod::Studio {
class EventState : public IEventControl {
public:
    EventState(std::shared_ptr<RuntimeContext> context, const Bank::Guid& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile);
    void Start(const SoundStart& position);
    // Without `immediate` a pause holds the stop up as it does the event itself.
    void Stop(bool immediate);
    float StealPriority(StealingMode mode) const;
    float EntryPriority(StealingMode mode);
    // The mix for the next start has been drawn to compare its level.
    bool MixPrepared{};
    // Freezes the event at once, as a paused bus does.
    void SetPaused(bool value);
    // Pauses the event itself. Like a start it takes the delay of the event. It
    // may come before a start, and lasts through a stop and the start after it.
    void Hold(bool value);
    bool IsHolding() const { return holding; }
    std::uint32_t GetPosition() const { return holding && State != PlaybackState::Stopped ? heldPosition : Position; }
    std::vector<TimelineMarkerEvent> ConsumeMarkers();
    std::size_t BufferedSpanCount() const { return spans.size(); }
    std::size_t BufferedCursorCount() const { return cursors.size(); }
    void SetVirtual(bool value);
    void Seek(std::uint32_t ticks);
    bool Virtual{};
    void End(bool cutOff);
    bool NeedsPrepare() const { return needsPrepare; }
    // An event of which no voice is heard needs no fine steps. It is prepared
    // for some time ahead and rests until its next boundary in it.
    bool TryRest(std::uint64_t until);
    bool Rests() const { return Context->Clock.GetTick() < restUntil; }
    std::uint64_t RestsUntil() const { return restUntil; }
    void Wake() { restUntil = 0; }
    void Prepare(std::uint32_t ticks);
    void Update();
    std::optional<std::uint64_t> NextBoundary() const;
    AutomationInput Input() const;
    void StartEvent(const Bank::Guid& event) override;
    void StopEvents(const Bank::Guid& event, bool immediate) override;
    float GetParameter(const Bank::Guid& parameter) const override;
    const Parameter& GetParameterModel(const Bank::Guid& parameter) const override;
    void SetParameter(const Bank::Guid& parameter, float value) override;
    Bank::Guid BankId{};
    bool Available{true};
    std::shared_ptr<RuntimeContext> Context;
    std::shared_ptr<const PropertyModel<Event>> Model;
    ProgrammerSoundFactory Programmer;
    std::shared_ptr<EventRouting> Routing;
    ParameterScope Parameters;
    std::shared_ptr<const AutomationBindings> Bindings;
    PlaylistState Playlists;
    std::shared_ptr<const TimelineResource> Timeline;
    std::unique_ptr<TimelineTransport> Transport;
    std::unique_ptr<TimelineSchedule> Schedule;
    std::unique_ptr<SnapshotInstance> Snapshot;
    std::unique_ptr<InstrumentFactory> Factory;
    std::unique_ptr<EventInstruments> Instruments;
    PlaybackState State{PlaybackState::Stopped};
    std::uint64_t LaunchOrder{};
    bool Oneshot{};
    float Gain{1};
    float Pitch{1};
    float Intensity{100};
    float MaximumDistance{};
    std::unique_ptr<PropertySet> EventProperties;
    std::vector<std::shared_ptr<PropertySet>> EffectProperties;
    std::uint32_t Position{};
private:
    std::optional<std::uint64_t> pausedAt;
    std::uint64_t pausedTicks{};
    std::uint64_t clockTick() const { return pausedAt.value_or(Context->Clock.GetTick()) - pausedTicks; }
    // A seek continues: the envelopes of the event and its snapshot run on.
    void start(const SoundStart& position, bool startHolding, bool startBusFrozen, std::optional<std::uint64_t> delayOverride = {}, bool continuing = false);
    void freeze();
    void applyVirtual();
    void applyHolds();
    struct HoldChange { std::uint64_t Tick; bool Value; };
    std::deque<HoldChange> holdChanges;
    // The delays of the event's own pause stand still while its bus is paused.
    std::uint64_t busFrozenAt{};
    std::uint64_t holdClock() const;
    std::uint32_t heldPosition{};
    bool holding{};
    bool heldFrozen{};
    bool busFrozen{};
    bool parentFrozen{};
    bool parentVirtual{};
    bool needsPrepare{};
    std::uint64_t restUntil{};
    bool nests{};
    // Until then only the levels of the event run, not its timeline.
    std::uint64_t heldUntil{};
    double heldElapsed{};
    struct Jump { std::uint64_t Tick; std::uint32_t Position; };
    std::optional<Jump> jump;
    bool nested{};
    bool held() const { return clockTick() < heldUntil; }
    double timelineRate{1};
    double elapsed{};
    std::uint64_t localTick() const { return started + static_cast<std::uint64_t>(elapsed); }
    struct CursorFrame {
        std::uint32_t Position{};
        TimelineRole Role{};
        const TransitionSequence* Sequence{};
        std::uint32_t SequencePosition{};
        std::uint64_t SequenceGeneration{};
        std::uint32_t DestinationTick{};
    };
    void updateCursors(std::uint64_t tick);
    InstrumentFrame instrumentFrame(const TimelineTrigger& trigger, const Bank::Guid& instrument) const;
    std::map<std::uint64_t, CursorFrame> cursors;
    CursorFrame automationCursor;
    std::map<Bank::Guid, float> controllerOverrides;
    AutomationBlend controllerBlend(const Bank::Guid& controller, const CursorFrame& cursor) const;
    void initializeMix();
    // Envelopes and oscillators of the event run with its timeline, so its
    // pitch speeds them up.
    double mixOrigin{};
    double snapshotOrigin{};
    double mixMilliseconds() const { return mixOrigin + (heldElapsed + elapsed + static_cast<double>(clockTick() - updated) * timelineRate) / 48; }
    void updateMix(const AutomationInput& input, double milliseconds);
    // Mix blocks are counted from the start of the outermost event.
    std::uint64_t blockOrigin{};
    std::uint64_t blockLag() const;
    void sampleBlock();
    std::optional<std::uint64_t> sampledBlock;
    std::uint32_t sampledPosition{};
    double sampledMixMilliseconds{};
    double sampledSnapshotMilliseconds{};
    std::uint64_t sampledLocalTick{};
    std::map<std::uint64_t, std::uint32_t> sampledCursors;
    bool mixFinished(double milliseconds) const;
    std::map<std::pair<Bank::Guid, Bank::Guid>, std::unique_ptr<PropertySet>> mix;
    struct Action { std::uint64_t Tick; TimelineAction Value; };
    struct Span { std::uint64_t Tick; TimelineSpan Value; };
    std::deque<Action> actions;
    std::vector<TimelineAction> scheduledActions;
    std::vector<Span> spans;
    std::uint64_t started{};
    std::uint64_t updated{};
    std::uint32_t duration{};
    std::uint32_t plannedPosition{};
    std::uint64_t plannedUntil{};
    bool plannedTransitioning{};
    bool ending{};
    bool fading{};
    // Stopped without a fade. It sounds until 64 frames before the next mix
    // block, where FMOD's next update would find it, on the event's own clock.
    std::optional<std::uint64_t> cutTick;
    // FMOD lays the timeline down 440 ms ahead, once per mix block. A transition
    // is decided by the parameters of that moment, not by those of its own time.
    struct Plan { std::uint64_t From; std::vector<float> Values; };
    void plan();
    void advance(std::uint64_t tick, std::uint32_t ticks, std::uint64_t clock, bool released);
    std::vector<Bank::Guid> planParameters;
    std::deque<Plan> plans;
    std::uint64_t planTick{};
    std::uint64_t planHorizon{};
    static constexpr std::size_t maxQueuedMarkers = 256;
    std::vector<std::size_t> orderedMarkers;
    std::uint64_t markerTick{};
    std::deque<std::size_t> reachedMarkers;
    void collectMarkers(std::uint64_t now);
};
}
#endif
