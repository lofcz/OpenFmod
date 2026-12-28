#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <iterator>
#include <set>
#include <string>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t markerFlag = 1, loopFlag = 2, relativeFlag = 4, invertedFlag = 8, magnetFlag = 16;
std::string withFlag(const std::string& record, std::uint32_t flag, bool value) {
    const auto position = TransitionFields(record).Flags;
    const auto flags = UnsignedAt(record, position);
    return WithUnsigned(record, position, value ? flags | flag : flags & ~flag);
}
std::string emptySequence(std::uint32_t length) {
    std::string result;
    Append(result, length, 4);
    result += FixedElements({}, 32) + FixedElements({}, 24) + FixedElements({}, 24);
    Append(result, 0, 8);
    result += FixedElements({}, 32) + FixedElements({}, 32);
    AppendGuid(result, {});
    return result + FixedElements({}, 32);
}
std::vector<std::string>::iterator sustainAt(std::vector<std::string>& points, std::uint32_t position) {
    return std::find_if(points.begin(), points.end(), [&](const auto& point) { return UnsignedAt(point, 0) == position; });
}
void insertSustain(std::vector<std::string>& points, std::string point) {
    const auto position = UnsignedAt(point, 0);
    if (sustainAt(points, position) != points.end()) throw FormatError("The timeline has a sustain point at " + std::to_string(position));
    const auto place = std::find_if(points.begin(), points.end(), [&](const auto& other) { return UnsignedAt(other, 0) > position; });
    points.insert(place, std::move(point));
}
}
Document::Node* DocumentEditor::findTransition(const Guid& event, const Guid& id) {
    for (auto& child : timelineOf(event).Require("LIST", "TRNS").Children) {
        if (!child.IsList()) continue;
        const auto& record = child.Require("TRNB").Data;
        if (GuidAt(record, 0) == id || (GuidAt(record, TransitionFields::Destination) == id && ClosesLoop(record))) return &child;
    }
    return nullptr;
}
Document::Node& DocumentEditor::requireTransition(const Guid& event, const Guid& id) {
    auto* found = findTransition(event, id);
    if (!found) throw FormatError("The event has no transition " + FormatGuid(id));
    return *found;
}
const Document::Node& DocumentEditor::requireTransition(const Guid& event, const Guid& id) const {
    return const_cast<DocumentEditor&>(*this).requireTransition(event, id);
}
Guid DocumentEditor::AddTransition(const Guid& event, const TransitionSpec& spec) {
    const auto end = spec.End.value_or(spec.Start);
    if (spec.End && !spec.Magnet && end <= spec.Start) throw FormatError("A transition region needs a length");
    if (spec.Settings.Start || spec.Settings.End || spec.Settings.Destination) throw FormatError("The place of a new transition is given twice");
    auto& transitions = timelineOf(event).Require("LIST", "TRNS");
    const auto id = newGuid("transition", spec.Id);
    std::string record;
    AppendGuid(record, id);
    AppendGuid(record, {});
    Append(record, spec.Start, 4);
    Append(record, end, 4);
    Append(record, 0, 4); // No condition.
    Append(record, 0, 8); // No quantization.
    AppendFloat(record, 100);
    Append(record, spec.Magnet ? magnetFlag : spec.End ? 0 : markerFlag, 4);
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("TRNB", std::move(record)));
    parts.push_back(bank.MakeLeaf("TRTL", {}));
    bank.Insert(transitions, transitions.Children.size(), Document::MakeList("TRAN", std::move(parts)));
    auto settings = spec.Settings;
    settings.Destination = spec.Destination;
    try { SetTransition(event, id, settings); }
    catch (...) {
        bank.Erase(transitions, transitions.Children.size() - 1);
        throw;
    }
    return id;
}
void DocumentEditor::SetTransition(const Guid& event, const Guid& id, const TransitionChanges& changes) {
    auto& transitions = timelineOf(event).Require("LIST", "TRNS");
    auto& child = requireTransition(event, id);
    auto& node = child.Require("TRNB");
    auto record = std::string(node.Data);
    if (changes.Destination) {
        const auto& schedule = timelineBody(event).Data;
        const auto markers = ReadElements(schedule, TimelineFields(schedule).Markers);
        if (std::none_of(markers.begin(), markers.end(), [&](const auto marker) { return GuidAt(marker, 0) == *changes.Destination; })) {
            throw FormatError("The event has no marker " + FormatGuid(*changes.Destination));
        }
        record = WithGuid(record, TransitionFields::Destination, *changes.Destination);
    }
    const bool marker = UnsignedAt(record, TransitionFields(record).Flags) & (markerFlag | loopFlag);
    auto start = changes.Start.value_or(UnsignedAt(record, TransitionFields::Start));
    auto end = changes.End.value_or(UnsignedAt(record, TransitionFields::End));
    if (marker && changes.Start.has_value() != changes.End.has_value()) start = end = changes.Start ? start : end;
    if (start > end || (marker && start != end)) throw FormatError(marker ? "A transition marker has no length" : "Reversed transition region");
    record = WithUnsigned(WithUnsigned(record, TransitionFields::Start, start), TransitionFields::End, end);
    if (changes.Probability) {
        if (!(*changes.Probability >= 0 && *changes.Probability <= 100)) throw FormatError("Probability must lie between 0 and 100 percent");
        record = WithFloat(record, TransitionFields(record).Probability, *changes.Probability);
    }
    if (changes.Trigger) record = Replaced(record, TransitionFields(record).Condition, encodeTrigger(*changes.Trigger));
    const TransitionFields fields(record);
    if (changes.Quantization) record = WithUnsigned(record, fields.QuantizationMode, static_cast<std::uint32_t>(*changes.Quantization));
    if (changes.QuantizationInterval) record = WithUnsigned(record, fields.QuantizationInterval, *changes.QuantizationInterval);
    const auto mode = UnsignedAt(record, fields.QuantizationMode);
    if (mode > 2) throw FormatError("Invalid quantization mode");
    if (!mode) record = WithUnsigned(record, fields.QuantizationInterval, 0);
    else if (!UnsignedAt(record, fields.QuantizationInterval)) throw FormatError("Quantization needs an interval");
    if (changes.Relative) record = withFlag(record, relativeFlag, *changes.Relative);
    if (changes.Inverted) record = withFlag(record, invertedFlag, *changes.Inverted);
    const auto flags = UnsignedAt(record, fields.Flags);
    if ((flags & invertedFlag) && !(flags & relativeFlag)) throw FormatError("Only a relative transition can be inverted");
    const auto place = static_cast<std::size_t>(&child - transitions.Children.data());
    // The count of the list comes first.
    if (changes.Order && *changes.Order + 2 > transitions.Children.size()) throw FormatError("Transition order out of range");
    set(node, std::move(record));
    if (changes.Order) {
        auto moved = transitions.Children[place];
        transitions.Children.erase(transitions.Children.begin() + static_cast<std::ptrdiff_t>(place));
        transitions.Children.insert(transitions.Children.begin() + static_cast<std::ptrdiff_t>(*changes.Order + 1), std::move(moved));
    }
    refresh(event);
}

void DocumentEditor::SetTransitionTimeline(const Guid& event, const Guid& id, const TransitionTimeline& timeline) {
    if (!timeline.Length) throw FormatError("A transition timeline needs a length");
    if (timeline.SourceLength > timeline.Length || timeline.DestinationLength > timeline.Length) throw FormatError("Transition overlap exceeds its duration");
    auto tracks = GetTracks(event);
    tracks.push_back(GetMasterTrack(event));
    const auto& previous = requireTransition(event, id).Require("TRTL").Data;
    auto record = previous.empty() ? emptySequence(timeline.Length) : std::string(previous);
    const SequenceFields fields(record);
    for (const auto& range : {fields.Triggered, fields.TimeLocked}) for (const auto entry : ReadElements(record, range)) {
        const auto start = UnsignedAt(entry, 16);
        if (start > timeline.Length || UnsignedAt(entry, 20) > timeline.Length - start) throw FormatError("An instrument ends after the transition timeline");
    }
    std::set<Guid> gone;
    for (const auto& range : {fields.SourceFades, fields.DestinationFades}) for (const auto entry : ReadElements(record, range)) gone.insert(GuidAt(entry, 16));
    std::vector<Node> curves;
    const PropertySetup gain{0, 0, {}, {{0, 0}, {1, 1}}};
    const auto encode = [&](const std::vector<TransitionFade>& fades) {
        std::vector<std::string> entries;
        for (const auto& fade : fades) {
            if (std::find(tracks.begin(), tracks.end(), fade.Track) == tracks.end()) throw FormatError("The event has no track " + FormatGuid(fade.Track));
            if (std::any_of(entries.begin(), entries.end(), [&](const auto& entry) { return GuidAt(entry, 0) == fade.Track; })) throw FormatError("The track fades twice: " + FormatGuid(fade.Track));
            const auto curve = newGuid("transition fade");
            curves.push_back(bank.MakeLeaf("CURV", encodeCurve(curve, {}, fade.Points, true, gain)));
            std::string entry;
            AppendGuid(entry, fade.Track);
            AppendGuid(entry, curve);
            entries.push_back(std::move(entry));
        }
        SortById(entries);
        return FixedElements(entries, 32);
    };
    record = WithUnsigned(record, SequenceFields::Duration, timeline.Length);
    record = WithUnsigned(record, fields.SourceLength, timeline.SourceLength);
    record = WithUnsigned(record, fields.SourceLength + 4, timeline.DestinationLength);
    // The later range first, so that the earlier one stays where it is.
    record = Replaced(record, fields.DestinationFades, encode(timeline.DestinationFades));
    record = Replaced(record, fields.SourceFades, encode(timeline.SourceFades));
    auto& transition = requireTransition(event, id);
    set(transition.Require("TRTL"), std::move(record));
    // FMOD Studio marks the end of a loop region only while it jumps at once.
    auto& header = transition.Require("TRNB");
    if (ClosesLoop(header.Data)) set(header, withFlag(std::string(header.Data), loopFlag, false));
    if (!gone.empty()) erase(gone);
    for (auto& curve : curves) insert("CRVS", std::move(curve));
    refresh(event);
}
void DocumentEditor::RemoveTransitionTimeline(const Guid& event, const Guid& id) {
    auto& transition = requireTransition(event, id);
    auto& sequence = transition.Require("TRTL");
    if (sequence.Data.empty()) throw FormatError("The transition has no timeline");
    const auto before = owned(event);
    set(sequence, {});
    auto& header = transition.Require("TRNB");
    if (ClosesLoop(header.Data)) set(header, withFlag(std::string(header.Data), loopFlag, true));
    std::set<Guid> gone;
    const auto after = owned(event);
    std::set_difference(before.begin(), before.end(), after.begin(), after.end(), std::inserter(gone, gone.end()));
    if (!gone.empty()) erase(gone);
    refresh(event);
}
std::optional<TransitionTimeline> DocumentEditor::GetTransitionTimeline(const Guid& event, const Guid& id) const {
    const auto& record = requireTransition(event, id).Require("TRTL").Data;
    if (record.empty()) return std::nullopt;
    const SequenceFields fields(record);
    TransitionTimeline result;
    result.Length = UnsignedAt(record, SequenceFields::Duration);
    result.SourceLength = UnsignedAt(record, fields.SourceLength);
    result.DestinationLength = UnsignedAt(record, fields.SourceLength + 4);
    const auto decode = [&](const Range& range) {
        std::vector<TransitionFade> fades;
        for (const auto entry : ReadElements(record, range)) {
            TransitionFade fade;
            fade.Track = GuidAt(entry, 0);
            const auto& curve = require("CRVS", GuidAt(entry, 16)).Data;
            for (const auto value : ReadElements(curve, {32, curve.size()})) {
                fade.Points.push_back({static_cast<float>(UnsignedAt(value, 0)), FloatAt(value, 4), FloatAt(value, 8), static_cast<Studio::Interpolation>(UnsignedAt(value, 12))});
            }
            fades.push_back(std::move(fade));
        }
        return fades;
    };
    result.SourceFades = decode(fields.SourceFades);
    result.DestinationFades = decode(fields.DestinationFades);
    return result;
}

void DocumentEditor::AddSustainPoint(const Guid& event, std::uint32_t position, const TriggerCondition& trigger) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).SustainPoints;
    auto points = CopyElements(body.Data, range);
    std::string point;
    Append(point, position, 4);
    insertSustain(points, point + encodeTrigger(trigger));
    set(body, Replaced(body.Data, range, VariableElements(points)));
    refresh(event);
}
void DocumentEditor::SetSustainPoint(const Guid& event, std::uint32_t position, std::optional<std::uint32_t> newPosition, const std::optional<TriggerCondition>& trigger) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).SustainPoints;
    auto points = CopyElements(body.Data, range);
    const auto found = sustainAt(points, position);
    if (found == points.end()) throw FormatError("The timeline has no sustain point at " + std::to_string(position));
    auto point = *found;
    points.erase(found);
    if (newPosition) point = WithUnsigned(point, 0, *newPosition);
    if (trigger) point = point.substr(0, 4) + encodeTrigger(*trigger);
    insertSustain(points, std::move(point));
    set(body, Replaced(body.Data, range, VariableElements(points)));
    refresh(event);
}
void DocumentEditor::RemoveSustainPoint(const Guid& event, std::uint32_t position) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).SustainPoints;
    auto points = CopyElements(body.Data, range);
    const auto found = sustainAt(points, position);
    if (found == points.end()) throw FormatError("The timeline has no sustain point at " + std::to_string(position));
    points.erase(found);
    set(body, Replaced(body.Data, range, VariableElements(points)));
    refresh(event);
}
}
