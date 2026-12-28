#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Event/Inspection.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Bounds.hpp"
#include <algorithm>
#include <chrono>
#include <limits>
#include <set>
namespace OpenFmod::Studio {
RuntimeContext::RuntimeContext(std::uint32_t sampleRate, std::uint32_t seed)
    : Sources(Resources), Buses(Resources, sampleRate, Audio::Mixer::Access::Serialized), Globals(Resources, [this] { return Random(); }), Playlists(Resources), Clock(sampleRate), SampleRate(sampleRate), generator(seed) { Buses.SetSendDelay(MixBlock); }
float RuntimeContext::Random() { return std::generate_canonical<float, 24>(generator); }
void RuntimeContext::refreshInspectionCache() {
    const auto revision = Resources.GetRevision();
    if (inspectionRevision == revision) return;
    oneshotEvents.clear();
    schedulingModes.clear();
    automationBindings.clear();
    timelineDurations.clear();
    limitedGroups.clear();
    inspectionRevision = revision;
}
const std::vector<Bank::Guid>& RuntimeContext::limitedGroupBuses(const Bank::Guid& inputBus) {
    refreshInspectionCache();
    if (const auto found = limitedGroups.find(inputBus); found != limitedGroups.end()) return found->second;
    std::vector<Bank::Guid> chain;
    std::set<Bank::Guid> visited;
    for (auto current = inputBus; current != Bank::Guid{};) {
        if (!visited.insert(current).second) throw FormatError("Cyclic bus routing");
        if (!Resources.Contains<Bus>(current)) break;
        const auto& bus = Resources.Require<Bus>(current);
        if (bus.Kind == BusKind::Group && bus.MaximumInstances > 0
            && bus.MaximumInstances != std::numeric_limits<std::int32_t>::max()) {
            chain.push_back(current);
        }
        current = bus.Routing.Bus;
    }
    return limitedGroups.emplace(inputBus, std::move(chain)).first->second;
}
std::shared_ptr<const AutomationBindings> RuntimeContext::GetAutomationBindings(const Event& event) {
    refreshInspectionCache();
    if (const auto found = automationBindings.find(event.Id); found != automationBindings.end()) return found->second;
    return automationBindings.emplace(event.Id, std::make_shared<const AutomationBindings>(Resources, event)).first->second;
}
bool RuntimeContext::IsOneshot(const Bank::Guid& event) {
    refreshInspectionCache();
    if (const auto found = oneshotEvents.find(event); found != oneshotEvents.end()) return found->second;
    return oneshotEvents.emplace(event, IsEventOneshot(Resources, event)).first->second;
}
std::uint64_t RuntimeContext::GetStartDelay(const Bank::Guid& event) {
    refreshInspectionCache();
    auto found = schedulingModes.find(event);
    if (found == schedulingModes.end()) found = schedulingModes.emplace(event, EventScheduling(Resources, event)).first;
    if (!MixBlock || !found->second) return 0;
    const std::uint64_t frames = found->second == 1 ? 2 * MixBlock : 8192;
    return frames * 48000 / SampleRate;
}
std::uint32_t RuntimeContext::GetTimelineDuration(const Bank::Guid& id, const TimelineResource& timeline) {
    refreshInspectionCache();
    if (const auto found = timelineDurations.find(id); found != timelineDurations.end()) return found->second;
    return timelineDurations.emplace(id, TimelineDuration(timeline)).first->second;
}
std::shared_ptr<EventInstance> RuntimeContext::Create(const Bank::Guid& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile) {
    auto result = std::shared_ptr<EventInstance>(new EventInstance(shared_from_this(), event, std::move(parent), input, profile));
    Events.push_back(result);
    return result;
}
void RuntimeContext::Retain(const std::shared_ptr<EventInstance>& event) {
    if (!event) {
        retained.erase(std::remove_if(retained.begin(), retained.end(), [](const auto& item) { return !item->IsPlaying(); }), retained.end());
        Events.erase(std::remove_if(Events.begin(), Events.end(), [](const auto& item) { return item.expired(); }), Events.end());
        return;
    }
    if (std::find(retained.begin(), retained.end(), event) == retained.end()) retained.push_back(event);
}
void RuntimeContext::StopAll(bool immediate) {
    for (std::size_t i = 0; i < Events.size(); ++i) if (auto event = Events[i].lock()) event->Stop(immediate);
    if (immediate) { retained.clear(); Commands.clear(); }
}
void RuntimeContext::Render(float* stereo, std::size_t frames, RenderProfile* profile) {
    if (rendering || (frames && !stereo) || frames > std::numeric_limits<std::size_t>::max() / 2) throw FormatError("Invalid or recursive system render");
    auto dispatch = [&](const auto& event, auto work) {
        try {
            work();
        } catch (const FormatError& error) {
            if (!EventError) throw;
            event->Stop(true);
            EventError(event->GetId(), error.what());
        }
    };
    auto collectSnapshot = [&](const auto& event) {
        if (event->state->Snapshot) {
            const auto& layers = event->state->Snapshot->GetLayers();
            snapshots.insert(snapshots.end(), layers.begin(), layers.end());
        }
    };
    rendering = true;
    try {
        // Values set since the last render count from its first frame on.
        Globals.Advance(0);
        Virtualize();
        std::chrono::steady_clock::duration busTime{};
        std::size_t frame = 0;
        std::size_t restFrame = 0;
        auto ranking = Buses.GetRanking();
        while (frame < frames) {
            const auto block = std::min<std::size_t>(64, frames - frame);
            auto after = Clock;
            after.Advance(block);
            const auto endTick = after.GetTick();
            std::size_t prepared = Events.size();
            // The transport and PCM mixer must see the same bus pitch, even
            // on the first block after a snapshot parameter changes.
            // Once per mix block, let those rest that nobody hears.
            std::uint64_t restTick = 0;
            if (Buses.LimitsVoices() && frame >= restFrame) {
                restFrame = std::min<std::size_t>(frames, frame + std::max<std::size_t>(MixBlock, block));
                auto ahead = Clock;
                ahead.Advance(restFrame - frame);
                restTick = ahead.GetTick();
            }
            snapshots.clear();
            for (std::size_t i = 0; i < prepared && i < Events.size(); ++i) if (auto event = Events[i].lock(); event && event->IsPlaying()) {
                if (event->state->Rests()) continue;
                if (!event->state->NeedsPrepare() || !event->state->Transport)
                    dispatch(event, [&] { event->state->Update(); });
                if (event->IsPlaying()) collectSnapshot(event);
            }
            Buses.SetSnapshots(snapshots);
            for (std::size_t i = 0; i < prepared && i < Events.size(); ++i) if (auto event = Events[i].lock(); event && event->IsPlaying() && !event->state->Rests())
                dispatch(event, [&] {
                    if (!restTick || !event->state->TryRest(restTick)) event->state->Prepare(static_cast<std::uint32_t>(endTick - Clock.GetTick()));
                });
            std::size_t remaining = block;
            while (remaining) {
                for (unsigned pass = 0;; ++pass) {
                    if (pass == 100) throw FormatError("Event commands contain an instantaneous start cycle");
                    for (std::size_t i = 0; i < Events.size(); ++i) if (auto event = Events[i].lock(); event && event->IsPlaying()) {
                        if (i > prepared + 1000) throw FormatError("Nested events contain an instantaneous start cycle");
                        if (event->state->Rests()) continue;
                        dispatch(event, [&] {
                            const auto remainingTicks = static_cast<std::uint32_t>(endTick - Clock.GetTick());
                            if (i >= prepared || event->state->NeedsPrepare()) event->state->Prepare(remainingTicks);
                            event->state->Update();
                            for (unsigned sync = 0; sync < 4 && event->IsPlaying() && event->state->NeedsPrepare(); ++sync) {
                                event->state->Prepare(remainingTicks);
                                event->state->Update();
                            }
                        });
                    }
                    prepared = Events.size();
                    if (Commands.empty()) break;
                    Commands.swap(pendingCommands);
                    for (auto& command : pendingCommands) command();
                    pendingCommands.clear();
                }
                snapshots.clear();
                auto count = remaining;
                const auto eventCount = Events.size();
                for (std::size_t i = 0; i < eventCount && i < Events.size(); ++i) if (auto event = Events[i].lock(); event && event->IsPlaying()) {
                    if (event->state->Rests()) {
                        count = std::min<std::uint64_t>(count, Clock.FramesUntil(event->state->RestsUntil()));
                        continue;
                    }
                    dispatch(event, [&] {
                        if (const auto next = event->state->NextBoundary()) {
                            if (*next <= Clock.GetTick()) throw FormatError("Event scheduler did not consume a due boundary");
                            count = std::min<std::uint64_t>(count, Clock.FramesUntil(*next));
                        }
                    });
                    if (event->IsPlaying()) collectSnapshot(event);
                }
                const auto busStarted = profile ? std::chrono::steady_clock::now() : std::chrono::steady_clock::time_point{};
                Buses.SetSnapshots(snapshots);
                Virtualize();
                if (const auto end = Buses.PruneAndGetNextEnd()) count = std::min<std::uint64_t>(count, *end);
                if (!count) throw FormatError("Audio render made no progress");
                Buses.Render(stereo + frame * 2, count);
                if (profile) busTime += std::chrono::steady_clock::now() - busStarted;
                Clock.Advance(count);
                // Those that have become heard go on in fine steps.
                if (ranking != Buses.GetRanking()) {
                    ranking = Buses.GetRanking();
                    for (const auto& entry : Events) if (auto event = entry.lock(); event && event->state->Rests()
                        && event->CountVoices().Audible) event->state->Wake();
                }
                Globals.Advance(static_cast<double>(count) / SampleRate);
                frame += count;
                remaining -= count;
            }
            retained.erase(std::remove_if(retained.begin(), retained.end(), [](const auto& event) { return !event->IsPlaying(); }), retained.end());
            Events.erase(std::remove_if(Events.begin(), Events.end(), [](const auto& event) { return event.expired(); }), Events.end());
        }
        for (std::size_t i = 0; i < Events.size(); ++i) if (auto event = Events[i].lock(); event && event->IsPlaying())
            dispatch(event, [&] { event->state->Update(); });
        Virtualize();
        if (profile) profile->BusMicroseconds = std::chrono::duration_cast<std::chrono::microseconds>(busTime).count();
        snapshots.clear();
        rendering = false;
    } catch (...) {
        Commands.clear();
        pendingCommands.clear();
        snapshots.clear();
        rendering = false;
        throw;
    }
}
}
