#include "OpenFmod/Studio/Event/Playback/Instruments.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Studio {
EventInstruments::EventInstruments(const Library& library, const AutomationBindings& bindings, InstrumentFactory& factory, std::function<float()> random, InstrumentQuantizer quantize, InstrumentFrameProvider frames)
    : library(library), bindings(bindings), factory(factory), random(std::move(random)), quantize(std::move(quantize)), frames(std::move(frames)) {
    if (!this->random || !this->quantize) throw FormatError("Missing instrument scheduling dependency");
}
void EventInstruments::checkTime(std::uint64_t tick) {
    if (tick < lastTick) throw FormatError("Instrument scheduling time moved backwards");
    lastTick = tick;
}
float EventInstruments::sample() {
    const auto value = random();
    if (!std::isfinite(value) || value < 0 || value > 1) throw FormatError("Invalid instrument scheduling random sample");
    return value;
}
void EventInstruments::Activate(const TimelineTrigger& key, const Bank::Guid& instrument, std::uint32_t offset, const AutomationInput& input, std::uint64_t tick) {
    checkTime(tick);
    if (stopping) throw FormatError("Cannot activate a stopped instrument scheduler");
    if (triggers.count(key)) throw FormatError("Instrument trigger is already active");
    Trigger trigger{library.Retain<Instrument>(instrument), tick, offset, false};
    trigger.Enabled = trigger.Model->Settings.Trigger.Evaluate(input.Parameters, input.Stopping);
    if (trigger.Enabled) schedule(key, trigger, input, tick);
    triggers.emplace(key, std::move(trigger));
}
void EventInstruments::Continue(const TimelineTrigger& from, const TimelineTrigger& key) {
    const auto found = triggers.find(from);
    if (found == triggers.end() || triggers.count(key)) throw FormatError("Instrument trigger cannot be continued");
    triggers.emplace(key, std::move(found->second));
    triggers.erase(found);
    for (auto& instance : instances) if (!(from < instance.Key) && !(instance.Key < from)) instance.Key = key;
}
void EventInstruments::Deactivate(const TimelineTrigger& key, std::uint64_t tick) {
    checkTime(tick);
    const auto found = triggers.find(key);
    if (found == triggers.end()) throw FormatError("Instrument trigger is not active");
    end(key, key.TimeLocked, tick);
    triggers.erase(found);
}
void EventInstruments::end(const TimelineTrigger& key, bool cutOff, std::uint64_t tick) {
    for (auto it = instances.begin(); it != instances.end();) {
        if (key < it->Key || it->Key < key) { ++it; continue; }
        if (!it->Started) it = instances.erase(it);
        else {
            it->Playback->End(cutOff, static_cast<double>(tick - it->Due) / 48);
            ++it;
        }
    }
}
bool EventInstruments::Update(const AutomationInput& input, std::uint64_t tick) {
    checkTime(tick);
    if (!stopping) for (auto& [key, trigger] : triggers) {
        const bool enabled = trigger.Model->Settings.Trigger.Evaluate(input.Parameters, input.Stopping);
        if (enabled && !trigger.Enabled) schedule(key, trigger, input, tick);
        else if (!enabled && trigger.Enabled) end(key, key.TimeLocked, tick);
        trigger.Enabled = enabled;
    }
    for (auto it = instances.begin(); it != instances.end();) {
        if (it->Due > tick) { ++it; continue; }
        const auto frame = frames ? frames(it->Key, it->Model->Definition.Id) : InstrumentFrame{input, 1};
        if (!it->Started) {
            it->Playback = factory.Create(it->Model->Definition.Id);
            it->Playback->Start({it->Offset, 0, it->Model->Settings.LoopCount}, frame.Input);
            it->Started = true;
        }
        it->Playback->Update(frame.Input, static_cast<double>(tick - it->Due) / 48, frame.Gain);
        if (!it->Playback->IsPlaying()) it = instances.erase(it);
        else ++it;
    }
    return !instances.empty();
}
void EventInstruments::Stop(bool immediate, std::uint64_t tick) {
    checkTime(tick);
    for (auto it = instances.begin(); it != instances.end();) {
        if (!it->Started) it = instances.erase(it);
        else {
            it->Playback->Stop(immediate, static_cast<double>(tick - it->Due) / 48);
            ++it;
        }
    }
    triggers.clear();
    stopping = true;
}
bool EventInstruments::IsPlaying() const {
    return std::any_of(instances.begin(), instances.end(), [](const auto& instance) { return !instance.Started || instance.Playback->IsPlaying(); });
}
bool EventInstruments::Uses(std::uint64_t generation) const {
    return std::any_of(triggers.begin(), triggers.end(), [generation](const auto& entry) { return entry.first.Generation == generation; })
        || std::any_of(instances.begin(), instances.end(), [generation](const auto& instance) { return instance.Key.Generation == generation; });
}
std::optional<std::uint64_t> EventInstruments::NextStart() const {
    std::optional<std::uint64_t> result;
    for (const auto& instance : instances) if (!instance.Started && (!result || instance.Due < *result)) result = instance.Due;
    return result;
}
}
