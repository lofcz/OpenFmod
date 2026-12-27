#include "OpenFmod/Studio/Event/Inspection.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Bounds.hpp"
#include <algorithm>
#include <set>
#include <vector>
namespace OpenFmod::Studio {
namespace {
class Inspection {
public:
    explicit Inspection(const Library& library) : library(library) {}
    bool EventOneshot(const Bank::Guid& id) {
        const auto cached = events.find(id);
        if (cached != events.end()) return cached->second;
        if (!activeEvents.insert(id).second) throw FormatError("Cyclic nested event reference");
        const auto& event = library.Require<PropertyModel<Event>>(id).Definition;
        if (event.Flags & 0x1000) {
            activeEvents.erase(id);
            const bool result = (event.Flags & 0x800) != 0;
            events.emplace(id, result);
            return result;
        }
        bool result = (event.Flags & 2) == 0;
        for (const auto& instrument : event.Instruments) {
            if (!result) break;
            if (!instrumentOneshot(instrument)) { result = false; break; }
        }
        for (const auto& layoutId : event.ParameterLayouts) {
            if (!result) break;
            const auto& layout = library.Require<ParameterLayout>(layoutId);
            library.Require<Parameter>(layout.ParameterId);
            for (const auto& instrument : layout.Instruments) {
                if (!instrumentOneshot(instrument)) { result = false; break; }
            }
        }
        if (result && event.Timeline != Bank::Guid{}) result = timelineOneshot(library.Require<TimelineResource>(event.Timeline));
        activeEvents.erase(id);
        events.emplace(id, result);
        return result;
    }
private:
    bool timelineOneshot(const TimelineResource& timeline) const {
        if (!timeline.Definition.SustainPoints.empty()) return false;
        for (const auto& transition : timeline.Transitions) {
            if (transition.Destination == Bank::Guid{}) continue;
            if (RequireMarker(timeline.Definition, transition.Destination).Position < transition.End) return false;
        }
        return true;
    }
    bool instrumentOneshot(const Bank::Guid& id) {
        if (!activeInstruments.insert(id).second) throw FormatError("Cyclic playlist instrument reference");
        const auto& model = library.Require<Instrument>(id);
        bool result = model.Settings.LoopCount != -1;
        if (result) {
            if (std::holds_alternative<ProgrammerInstrument>(model.Definition.Source)) result = false;
            else if (const auto* silence = std::get_if<SilenceInstrument>(&model.Definition.Source)) result = silence->DurationMilliseconds >= 0;
            else if (const auto* nested = std::get_if<EventInstrument>(&model.Definition.Source)) result = EventOneshot(nested->Event);
            else if (std::holds_alternative<MultiInstrument>(model.Definition.Source)) {
                if (!model.Variants) throw FormatError("Multi instrument has no playlist");
                for (const auto& entry : model.Variants->Entries) {
                    if (!instrumentOneshot(entry.Id)) { result = false; break; }
                }
            }
        }
        activeInstruments.erase(id);
        return result;
    }
    const Library& library;
    std::map<Bank::Guid, bool> events;
    std::set<Bank::Guid> activeEvents;
    std::set<Bank::Guid> activeInstruments;
};
}
bool IsEventOneshot(const Library& library, const Bank::Guid& event) { return Inspection(library).EventOneshot(event); }
std::uint32_t EventScheduling(const Library& library, const Bank::Guid& event) {
    std::uint32_t result = 0;
    std::set<Bank::Guid> seen;
    std::vector<Bank::Guid> events{event}, instruments;
    while (!events.empty() || !instruments.empty()) {
        if (!instruments.empty()) {
            const auto id = instruments.back();
            instruments.pop_back();
            if (!seen.insert(id).second) continue;
            const auto& model = library.Require<Instrument>(id);
            if (const auto* nested = std::get_if<EventInstrument>(&model.Definition.Source)) events.push_back(nested->Event);
            if (model.Variants) for (const auto& entry : model.Variants->Entries) instruments.push_back(entry.Id);
            continue;
        }
        const auto id = events.back();
        events.pop_back();
        if (!seen.insert(id).second) continue;
        const auto& model = library.Require<PropertyModel<Event>>(id).Definition;
        result = std::max(result, model.SchedulingMode);
        instruments.insert(instruments.end(), model.Instruments.begin(), model.Instruments.end());
        for (const auto& layout : model.ParameterLayouts) {
            const auto& list = library.Require<ParameterLayout>(layout).Instruments;
            instruments.insert(instruments.end(), list.begin(), list.end());
        }
        if (model.Timeline == Bank::Guid{}) continue;
        const auto& timeline = library.Require<TimelineResource>(model.Timeline);
        const auto add = [&](const auto& schedule) { for (const auto& entry : schedule) instruments.push_back(entry.Instrument); };
        add(timeline.Definition.Triggered);
        add(timeline.Definition.TimeLocked);
        for (const auto& transition : timeline.Transitions) {
            if (!transition.Sequence) continue;
            add(transition.Sequence->Triggered);
            add(transition.Sequence->TimeLocked);
        }
    }
    return result;
}
}
