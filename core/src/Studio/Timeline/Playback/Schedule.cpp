#include "OpenFmod/Studio/Timeline/Playback/Schedule.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Bounds.hpp"
#include <algorithm>
#include <tuple>
namespace OpenFmod::Studio {
bool TimelineTrigger::operator<(const TimelineTrigger& other) const {
    return std::tie(Generation, TimeLocked, Index) < std::tie(other.Generation, other.TimeLocked, other.Index);
}
TimelineSchedule::TimelineSchedule(const TimelineResource& model) : model(model) {}
void TimelineSchedule::schedule(const TimelineSpan& span, const TimelineCursor& cursor, const std::vector<ScheduledInstrument>& entries, bool timeLocked, std::vector<TimelineAction>& actions) {
    const auto end = cursor.Advancing ? TimelineEnd(cursor.Position, span.Duration) : cursor.Position;
    const bool entering = std::none_of(positions.begin(), positions.begin() + positionCount, [&](const auto& entry) { return entry.first == cursor.Generation; });
    for (std::size_t index = 0; index < entries.size(); ++index) {
        const auto& entry = entries[index];
        const auto finish = TimelineEnd(entry.Start, entry.Duration);
        const TimelineTrigger key{cursor.Generation, index, timeLocked};
        const bool starts = cursor.Advancing && cursor.Position <= entry.Start && entry.Start < end;
        // While a sustain point holds the timeline, time locked instruments are
        // silent. They go on from the same place afterwards.
        const bool holds = timeLocked && !cursor.Advancing;
        const bool overlaps = (entering || (timeLocked && held)) && !holds && entry.Start <= cursor.Position && cursor.Position < finish;
        auto found = active.find(key);
        if ((starts || overlaps) && found == active.end()) {
            const auto position = std::max(cursor.Position, entry.Start);
            TimelineAction action{key, entry.Instrument, position - cursor.Position, timeLocked ? position - entry.Start : 0, cursor.Role, true, std::nullopt};
            actions.push_back(action);
            found = active.emplace_hint(found, key, action);
        }
        if (found != active.end()) {
            found->second.Role = cursor.Role;
            // A span may end where the timeline jumps. What the jump does with an
            // instrument whose region ends there shows only in the next span.
            const bool undecided = !timeLocked && finish == end && finish != cursor.Position;
            const bool ended = cursor.Advancing ? (cursor.Position <= finish && finish <= end && !undecided) : (holds || cursor.Position == finish);
            if (ended) {
                auto action = found->second;
                action.Activate = false;
                action.Delay = holds ? 0 : finish - cursor.Position;
                actions.push_back(action);
                active.erase(found);
            }
        }
    }
}
// A jump that lands in the region of an asynchronous instrument leaves it
// alone, even from the very end of the region. A time locked one starts again.
void TimelineSchedule::follow(const TimelineSpan& span, std::vector<TimelineAction>& actions) {
    for (std::size_t i = 0; i < span.Count; ++i) {
        const auto& cursor = span.Cursors[i];
        const auto known = [&](std::uint64_t generation) {
            return std::any_of(positions.begin(), positions.begin() + positionCount, [&](const auto& entry) { return entry.first == generation; });
        };
        if (cursor.Role != TimelineRole::Main || known(cursor.Generation)) continue;
        for (auto it = active.begin(); it != active.end();) {
            const auto& key = it->first;
            const auto& value = it->second;
            const auto gone = std::none_of(span.Cursors.begin(), span.Cursors.begin() + span.Count, [&](const auto& other) { return other.Generation == key.Generation; });
            const auto* entry = key.TimeLocked || value.Role != TimelineRole::Main ? nullptr : &model.Definition.Triggered[key.Index];
            if (!gone || !entry || cursor.Position < entry->Start || cursor.Position >= TimelineEnd(entry->Start, entry->Duration)) { ++it; continue; }
            auto action = value;
            action.Trigger = {cursor.Generation, key.Index, false};
            action.Delay = 0;
            action.Continues = key;
            actions.push_back(action);
            action.Continues.reset();
            it = active.erase(it);
            active.emplace(action.Trigger, action);
        }
    }
}
std::vector<TimelineAction> TimelineSchedule::Process(const TimelineSpan& span) {
    std::vector<TimelineAction> actions;
    Process(span, actions);
    return actions;
}
void TimelineSchedule::Process(const TimelineSpan& span, std::vector<TimelineAction>& actions) {
    if (!span.Duration || !span.Count || span.Count > span.Cursors.size()) throw FormatError("Invalid timeline schedule span");
    const auto containsGeneration = [&](std::uint64_t generation) {
        return std::any_of(span.Cursors.begin(), span.Cursors.begin() + span.Count, [&](const auto& cursor) { return cursor.Generation == generation; });
    };
    for (std::size_t i = 0; i < span.Count; ++i) {
        const auto& cursor = span.Cursors[i];
        if (!cursor.Generation || std::any_of(span.Cursors.begin(), span.Cursors.begin() + i, [&](const auto& previous) { return previous.Generation == cursor.Generation; })) throw FormatError("Duplicate timeline cursor generation");
        const auto found = std::find_if(positions.begin(), positions.begin() + positionCount, [&](const auto& previous) { return previous.first == cursor.Generation; });
        if (found != positions.begin() + positionCount && found->second != cursor.Position) throw FormatError("Discontinuous timeline cursor generation");
        if (cursor.Role == TimelineRole::Transition && !span.Sequence) throw FormatError("Transition cursor has no sequence");
    }
    actions.clear();
    follow(span, actions);
    for (auto it = active.begin(); it != active.end();) {
        if (!containsGeneration(it->first.Generation)) {
            auto action = it->second;
            action.Activate = false;
            action.Delay = 0;
            actions.push_back(action);
            it = active.erase(it);
        } else ++it;
    }
    for (std::size_t i = 0; i < span.Count; ++i) {
        const auto& cursor = span.Cursors[i];
        const auto& triggered = cursor.Role == TimelineRole::Transition ? span.Sequence->Triggered : model.Definition.Triggered;
        const auto& locked = cursor.Role == TimelineRole::Transition ? span.Sequence->TimeLocked : model.Definition.TimeLocked;
        schedule(span, cursor, triggered, false, actions);
        schedule(span, cursor, locked, true, actions);
    }
    held = !span.Cursors[0].Advancing;
    positionCount = span.Count;
    for (std::size_t i = 0; i < span.Count; ++i) {
        const auto& cursor = span.Cursors[i];
        positions[i] = {cursor.Generation, cursor.Advancing ? TimelineEnd(cursor.Position, span.Duration) : cursor.Position};
    }
    std::stable_sort(actions.begin(), actions.end(), [](const auto& left, const auto& right) { return left.Delay < right.Delay; });
}
std::vector<TimelineAction> TimelineSchedule::Clear() {
    std::vector<TimelineAction> result;
    result.reserve(active.size());
    for (const auto& [key, value] : active) {
        auto action = value;
        action.Delay = 0;
        action.Activate = false;
        result.push_back(action);
        static_cast<void>(key);
    }
    active.clear();
    held = false;
    positionCount = 0;
    return result;
}
}
