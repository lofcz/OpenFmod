#include "OpenFmod/Studio/Runtime/State.hpp"
#include <algorithm>
#include <cmath>
namespace OpenFmod::Studio {
void EventState::updateCursors(std::uint64_t tick) {
    const auto known = cursors.size();
    for (const auto& span : spans) {
        if (span.Tick > tick) break;
        const auto elapsed = static_cast<std::uint32_t>(std::min<std::uint64_t>(tick - span.Tick, span.Value.Duration));
        std::uint64_t sequenceGeneration = 0;
        for (std::size_t index = 0; index < span.Value.Count; ++index) {
            const auto& cursor = span.Value.Cursors[index];
            if (cursor.Role == TimelineRole::Transition) sequenceGeneration = cursor.Generation;
        }
        const auto sequencePosition = span.Value.SequencePosition + elapsed;
        for (std::size_t index = 0; index < span.Value.Count; ++index) {
            const auto& cursor = span.Value.Cursors[index];
            cursors[cursor.Generation] = {cursor.Position + (cursor.Advancing ? elapsed : 0), cursor.Role, span.Value.Sequence, sequencePosition, sequenceGeneration, span.Value.DestinationTick};
        }
        automationCursor = {0, TimelineRole::Main, span.Value.Sequence, sequencePosition, sequenceGeneration, span.Value.DestinationTick};
        if (span.Value.Sequence) for (const auto& replacement : span.Value.Sequence->CurveReplacements) {
            controllerOverrides[replacement.Target] = Context->Resources.Require<Curve>(replacement.Curve).EvaluateTick(sequencePosition);
        }
        if (sequenceGeneration) for (auto& [generation, cursor] : cursors) {
            if (cursor.SequenceGeneration == sequenceGeneration) cursor.SequencePosition = sequencePosition;
            static_cast<void>(generation);
        }
    }
    // Every jump brings a new cursor. Drop the old ones once nothing refers to them.
    if (cursors.size() == known) return;
    for (auto it = cursors.begin(); it != cursors.end();) {
        const auto generation = it->first;
        const bool current = std::any_of(spans.begin(), spans.end(), [generation](const auto& span) {
            const auto end = span.Value.Cursors.begin() + span.Value.Count;
            return std::any_of(span.Value.Cursors.begin(), end, [generation](const auto& cursor) { return cursor.Generation == generation; });
        });
        if (current || Instruments->Uses(generation)) ++it;
        else {
            sampledCursors.erase(generation);
            it = cursors.erase(it);
        }
    }
}
AutomationBlend EventState::controllerBlend(const Bank::Guid& controller, const CursorFrame& cursor) const {
    if (cursor.Sequence) {
        for (const auto& binding : cursor.Sequence->Curves) if (binding.Target == controller) {
            return BlendTransitionCurve(Context->Resources.Require<Controller>(controller), Context->Resources.Require<Curve>(binding.Curve),
                cursor.SequencePosition, cursor.Sequence->Duration, cursor.DestinationTick);
        }
        for (const auto& binding : cursor.Sequence->CurveReplacements) if (binding.Target == controller) {
            return {TransitionBlend::Override, Context->Resources.Require<Curve>(binding.Curve).EvaluateTick(cursor.SequencePosition), 1, cursor.DestinationTick};
        }
    }
    const auto retained = controllerOverrides.find(controller);
    if (retained != controllerOverrides.end()) return {TransitionBlend::Override, retained->second, 1, 0};
    if (cursor.Sequence) {
        if (!cursor.Sequence->Duration || cursor.SequencePosition > cursor.Sequence->Duration) throw FormatError("Invalid controller transition duration");
        return {TransitionBlend::ToDestination, 0, static_cast<float>(cursor.SequencePosition) / cursor.Sequence->Duration, cursor.DestinationTick};
    }
    return {};
}
InstrumentFrame EventState::instrumentFrame(const TimelineTrigger& trigger, const Bank::Guid& instrument) const {
    InstrumentFrame frame{Input(), 1};
    if (!trigger.Generation) return frame;
    const auto found = cursors.find(trigger.Generation);
    if (found == cursors.end()) throw FormatError("Instrument timeline cursor is missing");
    const auto& cursor = found->second;
    const auto sampled = sampledCursors.find(trigger.Generation);
    frame.Input.Tick = sampled == sampledCursors.end() ? cursor.Position : sampled->second;
    if (Timeline) frame.Input.Tempo = TempoAt(Timeline->Definition.Tempo, cursor.Position);
    frame.Input.ControllerBlends = [this, cursor = &cursor](const auto& id) { return controllerBlend(id, *cursor); };
    if (cursor.Sequence) frame.Input.Revision = 0;
    if (!cursor.Sequence || (cursor.Role != TimelineRole::Source && cursor.Role != TimelineRole::Destination)) return frame;
    // A fade belongs to a track and holds for all instruments on it.
    const auto& track = Context->Resources.Require<Instrument>(instrument).Settings.Routing.Bus;
    const auto& fades = cursor.Role == TimelineRole::Source ? cursor.Sequence->SourceFades : cursor.Sequence->DestinationFades;
    for (const auto& fade : fades) if (fade.Target == track) {
        frame.Gain = Context->Resources.Require<Curve>(fade.Curve).EvaluateTick(cursor.SequencePosition);
        if (cursor.Sequence->FadeMapping != Bank::Guid{}) frame.Gain = Context->Resources.Require<Mapping>(cursor.Sequence->FadeMapping).Transform(frame.Gain);
        if (!std::isfinite(frame.Gain) || frame.Gain < 0) throw FormatError("Invalid transition fade gain");
        break;
    }
    return frame;
}
}
