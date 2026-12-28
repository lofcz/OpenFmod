#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t unlimited = 0x7fffffff;
constexpr std::uint32_t noRoutingFlags = 0xffffffff;
constexpr auto endOfTime = std::numeric_limits<std::uint32_t>::max();
std::uint32_t endOf(std::uint32_t start, std::uint32_t length) {
    if (length > endOfTime - start) throw FormatError("Timeline position overflow");
    return start + length;
}
std::string scheduleEntry(const Guid& id, std::uint32_t start, std::uint32_t length) {
    std::string result;
    AppendGuid(result, id);
    Append(result, start, 4);
    Append(result, length, 4);
    return result;
}
std::string markerEntry(const Guid& id, std::uint32_t position, std::string_view name, std::uint32_t length) {
    std::string result;
    AppendGuid(result, id);
    Append(result, position, 4);
    AppendCompact(result, name.size());
    result += name;
    Append(result, length, 4);
    return result;
}
struct Marker {
    Guid Id{};
    std::uint32_t Position{};
    std::string Name;
    std::uint32_t Length{};
};
Marker readMarker(std::string_view bytes) {
    Binary::Reader reader(bytes);
    Marker result;
    result.Id = ReadGuid(reader);
    result.Position = static_cast<std::uint32_t>(reader.Unsigned(4));
    result.Name = std::string(reader.Read(reader.Compact()));
    result.Length = static_cast<std::uint32_t>(reader.Unsigned(4));
    return result;
}
std::size_t placeOf(const std::vector<std::string>& entries, const Guid& id, const char* kind) {
    const auto found = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return GuidAt(entry, 0) == id; });
    if (found == entries.end()) throw FormatError(std::string("The event has no ") + kind + ' ' + FormatGuid(id));
    return static_cast<std::size_t>(found - entries.begin());
}
// Keeps a list in the order of its positions, which follow the identity.
void insertByPosition(std::vector<std::string>& entries, std::string entry, std::size_t field = 16) {
    const auto position = UnsignedAt(entry, field);
    const auto place = std::find_if(entries.begin(), entries.end(), [&](const auto& other) { return UnsignedAt(other, field) > position; });
    entries.insert(place, std::move(entry));
}
}
const Document::Node& DocumentEditor::timelineOf(const Guid& event) const {
    return require("TLNS", GuidAt(require("EVTS", event).Require("EVTB").Data, EventFields::Timeline));
}
Document::Node& DocumentEditor::timelineOf(const Guid& event) {
    return const_cast<Node&>(static_cast<const DocumentEditor&>(*this).timelineOf(event));
}
Document::Node& DocumentEditor::timelineBody(const Guid& event) { return timelineOf(event).Require("TLNB"); }
std::vector<Guid> DocumentEditor::eventInstruments(const Guid& event) const {
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    const EventFields fields(body, version);
    auto result = ReadGuidElements(body, fields.Instruments);
    const auto add = [&](std::string_view bytes, const Range& range) {
        for (const auto entry : ReadElements(bytes, range)) result.push_back(GuidAt(entry, 0));
    };
    if (const auto* timeline = find("TLNS", GuidAt(body, EventFields::Timeline))) {
        const auto& schedule = timeline->Require("TLNB").Data;
        const TimelineFields ranges(schedule);
        add(schedule, ranges.Triggered);
        add(schedule, ranges.TimeLocked);
        for (const auto& transition : timeline->Require("LIST", "TRNS").Children) {
            const auto* sequence = transition.IsList() ? transition.Find("TRTL") : nullptr;
            if (!sequence || sequence->Data.empty()) continue;
            const SequenceFields parts(sequence->Data);
            add(sequence->Data, parts.Triggered);
            add(sequence->Data, parts.TimeLocked);
        }
    }
    for (const auto& id : ReadGuidElements(body, fields.Layouts)) if (const auto* layout = find("PMLS", id)) {
        const auto& sheet = layout->Require("PMLB").Data;
        add(sheet, LayoutFields(sheet).Instruments);
    }
    std::vector<Guid> unique;
    for (const auto& id : result) if (std::find(unique.begin(), unique.end(), id) == unique.end()) unique.push_back(id);
    return unique;
}
std::optional<bool> DocumentEditor::streams(const Guid& id) const {
    const auto* node = findInstrument(id);
    if (!node) return std::nullopt;
    if (node->Form == "WAIT") {
        const auto wave = GuidAt(node->Require("WAIB").Data, 16);
        if (wave == Guid{}) return false;
        const auto* found = find("WAVS", wave);
        if (!found) return std::nullopt;
        return UnsignedAt(found->Data, 26) == static_cast<std::uint32_t>(LoadingMode::Streaming);
    }
    std::optional<bool> result = false; // A nested event answers for itself.
    if (const auto* playlist = node->Find("PLST")) for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) {
        const auto child = streams(GuidAt(entry, 0));
        if (child && *child) return true;
        if (!child) result.reset();
    }
    return result;
}
std::optional<bool> DocumentEditor::instrumentOneshot(const Guid& id) const {
    const auto* node = findInstrument(id);
    if (!node) return std::nullopt;
    if (UnsignedAt(node->Require("INST").Data, InstrumentFields::LoopCount) == 0xffffffffu) return false;
    if (node->Form == "SLNI") return FloatAt(node->Require("SLNB").Data, 16) >= 0;
    if (node->Form == "EVIT") {
        const auto nested = GuidAt(node->Require("EVIB").Data, 16);
        if (!find("EVTS", nested)) return std::nullopt;
        return isOneshot(nested);
    }
    std::optional<bool> result = true;
    if (const auto* playlist = node->Find("PLST")) for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) {
        const auto child = instrumentOneshot(GuidAt(entry, 0));
        if (child && !*child) return false;
        if (!child) result.reset();
    }
    return result;
}
// Loops on the timeline do not matter, only what keeps the timeline itself from
// ending and what plays on parameter sheets. This gives the flag of all 4469
// events of a FEV 142 game, and what FMOD 2.01 says of 3993 older ones.
std::optional<bool> DocumentEditor::isOneshot(const Guid& event) const {
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    if (UnsignedAt(body, EventFields(body, version).Flags) & 2u) return false;
    std::set<Guid> scheduled;
    if (const auto* timeline = find("TLNS", GuidAt(body, EventFields::Timeline))) {
        const auto& schedule = timeline->Require("TLNB").Data;
        const TimelineFields ranges(schedule);
        if (!ReadElements(schedule, ranges.SustainPoints).empty()) return false;
        for (const auto& range : {ranges.Triggered, ranges.TimeLocked}) for (const auto entry : ReadElements(schedule, range)) scheduled.insert(GuidAt(entry, 0));
        std::map<Guid, std::uint32_t> markers;
        for (const auto entry : ReadElements(schedule, ranges.Markers)) markers.emplace(GuidAt(entry, 0), UnsignedAt(entry, 16));
        for (const auto& transition : timeline->Require("LIST", "TRNS").Children) {
            if (!transition.IsList()) continue;
            const auto& record = transition.Require("TRNB").Data;
            const auto destination = markers.find(GuidAt(record, TransitionFields::Destination));
            if (destination != markers.end() && destination->second < UnsignedAt(record, TransitionFields::End)) return false;
        }
    }
    std::optional<bool> result = true;
    for (const auto& id : eventInstruments(event)) {
        if (scheduled.count(id)) continue;
        const auto instrument = instrumentOneshot(id);
        if (instrument && !*instrument) return false;
        if (!instrument) result.reset();
    }
    return result;
}
// An event states what its content asks of the scheduler: 2 for streams, 1 for
// several instruments, or one that spawns sounds as it goes. Later versions flag streams and
// events that end by themselves as well.
void DocumentEditor::refresh(const Guid& event) {
    auto instruments = eventInstruments(event);
    std::optional<bool> streaming = false;
    for (const auto& id : instruments) {
        const auto instrument = streams(id);
        if (instrument && *instrument) { streaming = true; break; }
        if (!instrument) streaming.reset();
    }
    const auto oneshot = isOneshot(event);
    // Snapshots make no sound that needs scheduling.
    const auto isSnapshot = [&](const Guid& id) {
        const auto* node = findInstrument(id);
        const auto* nested = node && node->Form == "EVIT" ? find("EVTS", GuidAt(node->Require("EVIB").Data, 16)) : nullptr;
        return nested && GuidAt(nested->Require("EVTB").Data, EventFields::Snapshot) != Guid{};
    };
    instruments.erase(std::remove_if(instruments.begin(), instruments.end(), isSnapshot), instruments.end());
    auto& body = require("EVTS", event).Require("EVTB");
    const auto previous = std::string(body.Data);
    const auto position = EventFields(previous, version).Flags;
    auto scheduling = UnsignedAt(previous, EventFields::Scheduling);
    if (streaming && *streaming) scheduling = 2;
    else if (streaming) {
        if (scheduling == 2) scheduling = 0;
        const bool looksAhead = instruments.size() > 1 || std::any_of(instruments.begin(), instruments.end(), [&](const auto& id) {
            const auto* node = findInstrument(id);
            return node && (node->Form == "SPIT" || node->Form == "EVIT" || (node->Form == "MUIT" && UnsignedAt(node->Require("INST").Data, InstrumentFields::LoopCount)));
        });
        if (looksAhead) scheduling = std::max(scheduling, 1u);
    }
    auto flags = UnsignedAt(previous, position);
    if (flags & 0x40u && isSpatial(event)) flags |= 0x20u;
    if (flags & 0x1000u) {
        if (streaming) flags = *streaming ? flags | 0x200u : flags & ~0x200u;
        if (oneshot) flags = *oneshot ? flags | 0x800u : flags & ~0x800u;
    }
    auto updated = WithUnsigned(WithUnsigned(previous, EventFields::Scheduling, scheduling), position, flags);
    if (updated == previous) return;
    set(body, std::move(updated));
    refreshUsers(event);
}
bool DocumentEditor::contains(const Guid& instrument, const Guid& object) const {
    if (instrument == object) return true;
    const auto* node = findInstrument(instrument);
    if (!node) return false;
    if (node->Form == "WAIT") return GuidAt(node->Require("WAIB").Data, 16) == object;
    if (node->Form == "EVIT") return GuidAt(node->Require("EVIB").Data, 16) == object;
    const auto* playlist = node->Find("PLST");
    if (!playlist) return false;
    const auto entries = ReadElements(playlist->Data, {8, playlist->Data.size()});
    return std::any_of(entries.begin(), entries.end(), [&](const auto entry) { return contains(GuidAt(entry, 0), object); });
}
void DocumentEditor::refreshUsers(const Guid& object) {
    const auto* events = collection("EVTS");
    if (!events) return;
    std::vector<Guid> affected;
    for (const auto& child : events->Children) {
        if (child.Id == "LCNT") continue;
        const auto id = identity(child);
        const auto instruments = eventInstruments(id);
        if (std::any_of(instruments.begin(), instruments.end(), [&](const auto& instrument) { return contains(instrument, object); })) affected.push_back(id);
    }
    for (const auto& id : affected) refresh(id);
}

Document::Node DocumentEditor::instrumentSettings(const Guid& owner, const Guid& bus, std::uint32_t layout) {
    std::string record;
    AppendGuid(record, owner);
    AppendFloat(record, 0); // Volume.
    AppendFloat(record, 0); // Pitch.
    Append(record, 0, 4); // Loop count.
    Append(record, 0, 4); // Flags.
    AppendFloat(record, 0);
    AppendFloat(record, 100); // Probability.
    AppendFloat(record, 0); // Delay range.
    AppendFloat(record, 0);
    Append(record, 0, 8); // Quantization.
    AppendGuid(record, {}); // Automatic pitch.
    AppendFloat(record, 1);
    AppendFloat(record, 0);
    Append(record, unlimited, 4);
    Append(record, 24, 2);
    AppendGuid(record, bus);
    Append(record, layout, 4);
    Append(record, noRoutingFlags, 4);
    Append(record, 2, 4); // Steals the oldest.
    Append(record, 0, 4); // Source offset.
    AppendFloat(record, 0); // Start offset.
    AppendFloat(record, 0); // Automatic pitch minimum.
    Append(record, 0, 4); // No condition.
    return bank.MakeLeaf("INST", std::move(record));
}
Document::Node DocumentEditor::waveInstrument(const Guid& id, const Guid& wave, const Guid& owner, const Guid& bus) {
    std::string header;
    AppendGuid(header, id);
    AppendGuid(header, wave);
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("WAIB", std::move(header)));
    parts.push_back(instrumentSettings(owner, bus, channelLayout(wave)));
    parts.push_back(Document::MakeList("PRPS"));
    return Document::MakeList("WAIT", std::move(parts));
}
std::string DocumentEditor::encodeTrigger(const TriggerCondition& trigger) const {
    std::string condition;
    for (std::size_t position = 0; position < trigger.Ranges.size(); ++position) {
        const auto& range = trigger.Ranges[position];
        if (!(range.Minimum <= range.Maximum)) throw FormatError("Reversed trigger condition range");
        if (position) Append(condition, trigger.MatchesAny ? 0x1102 : 0x1002, 4);
        Append(condition, 0x11, 4);
        AppendGuid(condition, range.Parameter);
        Append(condition, (range.IncludesMaximum ? 0x5020u : 0x5220u) + (range.Inverted ? 0x100u : 0u), 4);
        AppendFloat(condition, range.Minimum);
        AppendFloat(condition, range.Maximum);
        if (position) Append(condition, 0x30, 4);
    }
    if (trigger.Stopping) {
        const std::uint32_t state = *trigger.Stopping ? 3 : 0x103;
        if (condition.empty()) Append(condition, state, 4);
        else {
            Append(condition, trigger.MatchesAny ? 0x1102 : 0x1002, 4);
            Append(condition, state, 4);
            Append(condition, 0x30, 4);
        }
    }
    std::string result;
    Append(result, condition.size(), 4);
    return result + condition;
}
std::uint32_t DocumentEditor::GetInstrumentLength(const Guid& id) const {
    const auto& node = requireInstrument(id);
    std::uint32_t length = 0;
    if (node.Form == "WAIT") {
        const auto wave = GuidAt(node.Require("WAIB").Data, 16);
        if (wave != Guid{}) length = GetWaveLength(wave);
    } else if (node.Form == "SLNI") {
        const auto milliseconds = FloatAt(node.Require("SLNB").Data, 16);
        if (milliseconds > 0) length = static_cast<std::uint32_t>(std::min(std::lround(milliseconds * 48.0), static_cast<long>(unlimited)));
    } else if (node.Form == "CMDI") {
        length = 9600; // What FMOD Studio draws, though a command takes no time.
    } else if (node.Form == "EVIT" && find("EVTS", GuidAt(node.Require("EVIB").Data, 16))) {
        const auto& nested = timelineOf(GuidAt(node.Require("EVIB").Data, 16)).Require("TLNB").Data;
        const TimelineFields ranges(nested);
        for (const auto& range : {ranges.Triggered, ranges.TimeLocked}) for (const auto entry : ReadElements(nested, range)) {
            length = std::max(length, endOf(UnsignedAt(entry, 16), UnsignedAt(entry, 20)));
        }
    } else if (const auto* playlist = node.Find("PLST")) {
        for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) length = std::max(length, GetInstrumentLength(GuidAt(entry, 0)));
    } else throw FormatError("The length of a " + node.Form + " instrument is not known from its bank");
    const auto& settings = node.Require("INST").Data;
    const auto offset = UnsignedAt(settings, InstrumentFields(settings).SourceOffset);
    return length > offset ? length - offset : 0;
}
Guid DocumentEditor::AddInstrument(const Guid& event, const InstrumentSpec& spec) {
    Guid result{};
    Apply([&] { result = addInstrument(event, spec); });
    return result;
}
Guid DocumentEditor::addInstrument(const Guid& event, const InstrumentSpec& spec) {
    const auto kinds = !spec.Waves.empty() + spec.Event.has_value() + spec.Command.has_value() + spec.Programmer.has_value();
    if (kinds != 1) throw FormatError("An instrument needs one source: waves, an event, a command or a programmer");
    if (spec.Parameter && spec.Transition) throw FormatError("An instrument stands on one timeline or sheet");
    if (spec.Event) requireNestable(*spec.Event, event);
    if (spec.Command) requireTarget(*spec.Command);
    if (spec.Transition && requireTransition(event, *spec.Transition).Require("TRTL").Data.empty()) throw FormatError("The transition has no timeline");
    const auto layout = sourceLayout(spec);
    const auto eventBody = std::string(require("EVTS", event).Require("EVTB").Data);
    const EventFields fields(eventBody, version);
    const auto timeline = GuidAt(eventBody, EventFields::Timeline);
    if (!spec.Parameter) require("TLNS", timeline);
    const auto sheet = spec.Parameter ? layoutOf(event, *spec.Parameter) : Guid{};
    const auto groups = ReadGuidElements(eventBody, fields.Groups);
    const auto master = GuidAt(eventBody, EventFields::MasterBus);
    Guid track{};
    if (spec.Track) {
        track = *spec.Track;
        if (track != master && std::find(groups.begin(), groups.end(), track) == groups.end()) throw FormatError("The event has no track " + FormatGuid(track));
    } else if (!spec.NewTrack && !groups.empty()) track = groups.front();
    else {
        track = newGuid("track");
        insert("GBSS", BusNode(bank, "GBUS", track, master, layout, false));
        set(require("EVTS", event).Require("EVTB"), Replaced(eventBody, fields.Groups, SortedGuids(eventBody, fields.Groups, track)));
    }
    const auto owner = spec.Parameter ? Guid{} : timeline;
    const auto id = newGuid("instrument", spec.Id);
    if (spec.Waves.size() == 1) insert("WAIS", waveInstrument(id, spec.Waves.front().Wave, owner, track));
    else if (spec.Waves.empty()) {
        auto [form, node] = sourceInstrument(id, spec, owner, track);
        insert(form, std::move(node));
    } else {
        std::vector<std::string> entries;
        for (const auto& choice : spec.Waves) {
            if (!(choice.Weight >= 0)) throw FormatError("Invalid playlist weight");
            const auto child = newGuid("playlist entry");
            insert("WAIS", waveInstrument(child, choice.Wave, {}, {}));
            std::string entry;
            AppendGuid(entry, child);
            AppendFloat(entry, choice.Weight);
            entries.push_back(std::move(entry));
        }
        std::string header, playlist;
        AppendGuid(header, id);
        Append(playlist, 2, 4);
        Append(playlist, 1, 4);
        playlist += FixedElements(entries, 20);
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("MUIB", std::move(header)));
        parts.push_back(bank.MakeLeaf("PLST", std::move(playlist)));
        parts.push_back(instrumentSettings(owner, track, layout));
        parts.push_back(Document::MakeList("PRPS"));
        insert("MUIS", Document::MakeList("MUIT", std::move(parts)));
        SetPlaylist(id, spec.Playlist);
    }
    SetInstrument(id, spec.Settings);
    if (spec.Parameter) {
        auto& body = require("PMLS", sheet).Require("PMLB");
        const auto range = LayoutFields(body.Data).Instruments;
        set(body, Replaced(body.Data, range, SortedGuids(body.Data, range, id)));
    } else {
        const auto length = spec.Length ? *spec.Length : GetInstrumentLength(id);
        if (!length) throw FormatError("An instrument needs a length");
        const bool asynchronous = spec.Asynchronous || spec.Waves.empty();
        if (spec.Transition && endOf(spec.Start, length) > UnsignedAt(requireTransition(event, *spec.Transition).Require("TRTL").Data, 0)) {
            throw FormatError("The instrument ends after its transition timeline");
        }
        endOf(spec.Start, length);
        auto& body = spec.Transition ? requireTransition(event, *spec.Transition).Require("TRTL") : timelineBody(event);
        const auto range = [&] {
            if (spec.Transition) {
                const SequenceFields ranges(body.Data);
                return asynchronous ? ranges.Triggered : ranges.TimeLocked;
            }
            const TimelineFields ranges(body.Data);
            return asynchronous ? ranges.Triggered : ranges.TimeLocked;
        }();
        auto entries = CopyElements(body.Data, range);
        entries.push_back(scheduleEntry(id, spec.Start, length));
        SortById(entries);
        set(body, Replaced(body.Data, range, FixedElements(entries, 24)));
    }
    refresh(event);
    return id;
}
void DocumentEditor::RemoveInstrument(const Guid& event, const Guid& instrument) {
    const auto instruments = eventInstruments(event);
    if (std::find(instruments.begin(), instruments.end(), instrument) == instruments.end()) {
        throw FormatError("The event has no instrument " + FormatGuid(instrument));
    }
    const bool spatial = isSpatial(event);
    const auto without = [&](Node& record, const Range& range, bool scheduled) {
        auto entries = CopyElements(record.Data, range);
        const auto size = entries.size();
        entries.erase(std::remove_if(entries.begin(), entries.end(), [&](const auto& entry) { return GuidAt(entry, 0) == instrument; }), entries.end());
        if (entries.size() != size) set(record, Replaced(record.Data, range, FixedElements(entries, scheduled ? 24 : 16)));
    };
    const auto eventBody = std::string(require("EVTS", event).Require("EVTB").Data);
    if (find("TLNS", GuidAt(eventBody, EventFields::Timeline))) {
        auto& body = timelineBody(event);
        without(body, TimelineFields(body.Data).Triggered, true);
        without(body, TimelineFields(body.Data).TimeLocked, true);
        for (auto& transition : timelineOf(event).Require("LIST", "TRNS").Children) {
            auto* sequence = transition.IsList() ? transition.Find("TRTL") : nullptr;
            if (!sequence || sequence->Data.empty()) continue;
            without(*sequence, SequenceFields(sequence->Data).Triggered, true);
            without(*sequence, SequenceFields(sequence->Data).TimeLocked, true);
        }
    }
    for (const auto& id : ReadGuidElements(eventBody, EventFields(eventBody, version).Layouts)) if (auto* layout = find("PMLS", id)) {
        auto& body = layout->Require("PMLB");
        without(body, LayoutFields(body.Data).Instruments, false);
    }
    auto& body = require("EVTS", event).Require("EVTB");
    without(body, EventFields(body.Data, version).Instruments, false);
    std::set<Guid> ids;
    collectInstrument(instrument, ids);
    dropControllers(ids);
    if (const auto other = user(ids)) throw FormatError("Instrument " + FormatGuid(instrument) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
    erase(ids);
    if (spatial) clearSpatial(event);
    refresh(event);
}
void DocumentEditor::ClearTimeline(const Guid& event) {
    std::vector<Guid> transitions;
    for (const auto& child : timelineOf(event).Require("LIST", "TRNS").Children) {
        if (child.IsList()) transitions.push_back(GuidAt(child.Require("TRNB").Data, 0));
    }
    for (const auto& id : transitions) RemoveTransition(event, id);
    const auto schedule = std::string(timelineBody(event).Data);
    const TimelineFields fields(schedule);
    for (const auto& range : {fields.Triggered, fields.TimeLocked}) for (const auto& entry : CopyElements(schedule, range)) {
        const auto instruments = eventInstruments(event);
        const auto id = GuidAt(entry, 0);
        if (std::find(instruments.begin(), instruments.end(), id) != instruments.end()) RemoveInstrument(event, id);
    }
    auto& body = timelineBody(event);
    set(body, Replaced(body.Data, TimelineFields(body.Data).Markers, VariableElements({})));
    set(body, Replaced(body.Data, TimelineFields(body.Data).SustainPoints, VariableElements({})));
    refresh(event);
}
void DocumentEditor::SetInstrument(const Guid& id, const InstrumentChanges& changes) {
    auto& node = requireInstrument(id).Require("INST");
    auto record = std::string(node.Data);
    const auto fraction = [](float value, const char* name) {
        if (!(value >= 0 && value <= 100)) throw FormatError(std::string(name) + " must lie between 0 and 100 percent");
        return value;
    };
    if (changes.VolumeDecibels) record = WithFloat(record, InstrumentFields::Volume, *changes.VolumeDecibels);
    if (changes.PitchSemitones) record = WithFloat(record, InstrumentFields::Pitch, *changes.PitchSemitones);
    if (changes.LoopCount) {
        if (*changes.LoopCount < -1) throw FormatError("Invalid loop count");
        record = WithUnsigned(record, InstrumentFields::LoopCount, static_cast<std::uint32_t>(*changes.LoopCount));
    }
    if (changes.Probability) record = WithFloat(record, InstrumentFields::Probability, fraction(*changes.Probability, "Probability"));
    if (changes.MinimumDelayMilliseconds) record = WithFloat(record, InstrumentFields::MinimumDelay, *changes.MinimumDelayMilliseconds);
    if (changes.MaximumDelayMilliseconds) record = WithFloat(record, InstrumentFields::MaximumDelay, *changes.MaximumDelayMilliseconds);
    if (changes.MaximumInstances) {
        if (!*changes.MaximumInstances) throw FormatError("An instrument needs at least one instance");
        record = WithUnsigned(record, InstrumentFields::MaximumInstances, *changes.MaximumInstances);
    }
    const InstrumentFields fields(record);
    if (changes.Stealing) {
        if (*changes.Stealing > 2) throw FormatError("Invalid instrument stealing mode");
        record = WithUnsigned(record, fields.Stealing, *changes.Stealing);
    }
    if (changes.SourceOffset) record = WithUnsigned(record, fields.SourceOffset, *changes.SourceOffset);
    if (changes.StartOffsetPercent) record = WithFloat(record, fields.StartOffset, fraction(*changes.StartOffsetPercent, "Start offset"));
    if (changes.Trigger) record = Replaced(record, fields.Condition, encodeTrigger(*changes.Trigger));
    if (record == node.Data) return;
    set(node, std::move(record));
    if (changes.LoopCount) refreshUsers(id);
}
void DocumentEditor::SetInstrumentWave(const Guid& id, const Guid& wave) {
    const auto layout = channelLayout(wave);
    auto& node = requireInstrument(id);
    if (node.Form != "WAIT") throw FormatError("Only a single instrument has one wave: " + FormatGuid(id));
    auto& header = node.Require("WAIB");
    set(header, WithGuid(header.Data, 16, wave));
    auto& settings = node.Require("INST");
    set(settings, WithUnsigned(settings.Data, InstrumentFields::Bus + 16, layout));
    refreshUsers(id);
}

Guid DocumentEditor::AddPlaylistEntry(const Guid& id, const WaveChoice& choice, std::optional<std::size_t> place) {
    if (!(choice.Weight >= 0)) throw FormatError("Invalid playlist weight");
    if (!requireInstrument(id).Find("PLST")) throw FormatError("The instrument has no playlist: " + FormatGuid(id));
    const auto child = newGuid("playlist entry");
    insert("WAIS", waveInstrument(child, choice.Wave, {}, {}));
    auto& playlist = requireInstrument(id).Require("PLST");
    auto entries = CopyElements(playlist.Data, {8, playlist.Data.size()});
    if (place && *place > entries.size()) throw FormatError("Playlist position out of range");
    std::string entry;
    AppendGuid(entry, child);
    AppendFloat(entry, choice.Weight);
    entries.insert(entries.begin() + static_cast<std::ptrdiff_t>(place.value_or(entries.size())), entry);
    set(playlist, Replaced(playlist.Data, {8, playlist.Data.size()}, FixedElements(entries, 20)));
    refreshUsers(id);
    return child;
}
void DocumentEditor::RemovePlaylistEntry(const Guid& id, std::size_t place) {
    auto& playlist = requireInstrument(id).Require("PLST");
    auto entries = CopyElements(playlist.Data, {8, playlist.Data.size()});
    if (place >= entries.size()) throw FormatError("Playlist position out of range");
    const auto child = GuidAt(entries[place], 0);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(place));
    set(playlist, Replaced(playlist.Data, {8, playlist.Data.size()}, FixedElements(entries, 20)));
    std::set<Guid> ids;
    collectInstrument(child, ids);
    if (!ids.empty() && !user(ids)) erase(ids);
    refreshUsers(id);
}
void DocumentEditor::SetPlaylistWeight(const Guid& id, std::size_t place, float weight) {
    if (!(weight >= 0)) throw FormatError("Invalid playlist weight");
    auto& playlist = requireInstrument(id).Require("PLST");
    auto entries = CopyElements(playlist.Data, {8, playlist.Data.size()});
    if (place >= entries.size()) throw FormatError("Playlist position out of range");
    entries[place] = WithFloat(entries[place], 16, weight);
    set(playlist, Replaced(playlist.Data, {8, playlist.Data.size()}, FixedElements(entries, 20)));
}
void DocumentEditor::SetPlaylist(const Guid& id, const PlaylistChanges& changes) {
    auto& playlist = requireInstrument(id).Require("PLST");
    if (changes.PlayMode) {
        if (*changes.PlayMode > 2) throw FormatError("Invalid playlist mode");
        set(playlist, WithUnsigned(playlist.Data, 0, *changes.PlayMode));
    }
    if (changes.SelectionMode) {
        if (*changes.SelectionMode > 1) throw FormatError("Invalid playlist mode");
        set(playlist, WithUnsigned(playlist.Data, 4, *changes.SelectionMode));
    }
}

std::vector<std::uint32_t> DocumentEditor::curveTicks(const Guid& controller) const {
    const auto& curve = require("CRVS", GuidAt(require("CTRS", controller).Data, 32)).Data;
    std::vector<std::uint32_t> result;
    for (const auto point : ReadElements(curve, {32, curve.size()})) result.push_back(UnsignedAt(point, 0));
    return result;
}
void DocumentEditor::setCurveTicks(const Guid& controller, const std::vector<std::uint32_t>& ticks) {
    auto& curve = require("CRVS", GuidAt(require("CTRS", controller).Data, 32));
    auto points = CopyElements(curve.Data, {32, curve.Data.size()});
    if (points.size() != ticks.size()) throw FormatError("Curve point count mismatch");
    for (std::size_t point = 0; point < points.size(); ++point) points[point] = WithUnsigned(points[point], 0, ticks[point]);
    set(curve, Replaced(curve.Data, {32, curve.Data.size()}, FixedElements(points, 16)));
}
void DocumentEditor::MoveInstrument(const Guid& event, const Guid& instrument, std::uint32_t start) {
    auto& body = timelineBody(event);
    const auto previous = std::string(body.Data);
    const TimelineFields fields(previous);
    std::optional<std::uint32_t> old;
    auto record = previous;
    // Both lists keep their size, so the ranges stay valid.
    for (const auto& range : {fields.Triggered, fields.TimeLocked}) {
        auto entries = CopyElements(previous, range);
        for (auto& entry : entries) {
            if (GuidAt(entry, 0) != instrument) continue;
            if (old) throw FormatError("The instrument stands on the timeline more than once");
            old = UnsignedAt(entry, 16);
            endOf(start, UnsignedAt(entry, 20));
            entry = WithUnsigned(entry, 16, start);
        }
        if (!entries.empty()) record = Replaced(record, range, FixedElements(entries, 24));
    }
    if (!old) throw FormatError("The timeline has no instrument " + FormatGuid(instrument));
    set(body, std::move(record));
    const auto controllers = timelineOf(event).Require("CTRO").Data;
    for (const auto& id : ReadGuidElements(controllers, {0, controllers.size()})) {
        const auto* controller = find("CTRS", id);
        if (!controller || GuidAt(controller->Data, 16) != instrument || UnsignedAt(controller->Data, 48) != 4) continue;
        auto ticks = curveTicks(id);
        for (auto& tick : ticks) tick = tick >= *old ? endOf(start, tick - *old) : start;
        setCurveTicks(id, ticks);
    }
    refresh(event);
}
void DocumentEditor::ResizeInstrument(const Guid& event, const Guid& instrument, std::uint32_t length, bool ripple) {
    if (!length) throw FormatError("An instrument needs a length");
    auto& body = timelineBody(event);
    const auto previous = std::string(body.Data);
    const TimelineFields fields(previous);
    std::optional<std::pair<std::uint32_t, std::uint32_t>> old;
    for (const auto& range : {fields.Triggered, fields.TimeLocked}) for (const auto entry : ReadElements(previous, range)) {
        if (GuidAt(entry, 0) != instrument) continue;
        if (old) throw FormatError("The instrument stands on the timeline more than once");
        old.emplace(UnsignedAt(entry, 16), UnsignedAt(entry, 20));
    }
    if (!old) throw FormatError("The timeline has no instrument " + FormatGuid(instrument));
    const auto start = old->first;
    const auto oldEnd = endOf(start, old->second);
    const auto newEnd = endOf(start, length);
    // What follows the old end moves along; what lay in a part that is cut away
    // gathers at the new end. The order of positions never changes.
    const auto moved = [&](std::uint32_t position) {
        if (!ripple || position == endOfTime) return position;
        if (position >= oldEnd) return endOf(newEnd, position - oldEnd);
        return std::min(position, std::max(newEnd, start));
    };
    std::map<Guid, std::pair<std::uint32_t, std::uint32_t>> shifts;
    auto record = previous;
    const auto rewrite = [&](Range TimelineFields::*list, auto change) {
        const auto range = TimelineFields(record).*list;
        auto entries = CopyElements(record, range);
        for (auto& entry : entries) entry = change(entry);
        const bool variable = list == &TimelineFields::Markers || list == &TimelineFields::SustainPoints;
        if (entries.empty()) return;
        record = Replaced(record, range, variable ? VariableElements(entries) : FixedElements(entries, entries.front().size()));
    };
    for (const auto list : {&TimelineFields::Triggered, &TimelineFields::TimeLocked}) rewrite(list, [&](const std::string& entry) {
        if (GuidAt(entry, 0) == instrument) return WithUnsigned(entry, 20, length);
        const auto position = UnsignedAt(entry, 16);
        shifts.emplace(GuidAt(entry, 0), std::make_pair(position, moved(position)));
        return WithUnsigned(entry, 16, moved(position));
    });
    if (ripple) {
        rewrite(&TimelineFields::SustainPoints, [&](const std::string& entry) { return WithUnsigned(entry, 0, moved(UnsignedAt(entry, 0))); });
        rewrite(&TimelineFields::Markers, [&](const std::string& entry) {
            auto marker = readMarker(entry);
            const auto end = marker.Length > endOfTime - marker.Position ? endOfTime : marker.Position + marker.Length;
            marker.Position = moved(marker.Position);
            marker.Length = moved(end) - marker.Position;
            return markerEntry(marker.Id, marker.Position, marker.Name, marker.Length);
        });
        rewrite(&TimelineFields::Tempo, [&](const std::string& entry) { return WithUnsigned(entry, 24, moved(UnsignedAt(entry, 24))); });
        for (auto& transition : timelineOf(event).Require("LIST", "TRNS").Children) {
            if (!transition.IsList()) continue;
            auto& region = transition.Require("TRNB");
            auto value = WithUnsigned(region.Data, TransitionFields::Start, moved(UnsignedAt(region.Data, TransitionFields::Start)));
            set(region, WithUnsigned(value, TransitionFields::End, moved(UnsignedAt(region.Data, TransitionFields::End))));
        }
    }
    set(body, std::move(record));
    const auto controllers = timelineOf(event).Require("CTRO").Data;
    for (const auto& id : ReadGuidElements(controllers, {0, controllers.size()})) {
        const auto* controller = find("CTRS", id);
        if (!controller) continue;
        auto ticks = curveTicks(id);
        if (ticks.empty()) continue;
        const auto target = GuidAt(controller->Data, 16);
        const bool fade = UnsignedAt(controller->Data, 48) == 4;
        if (fade && target == instrument) {
            const auto first = ticks.front();
            const auto last = ticks.back();
            if (first > start && last + 1 >= oldEnd) {
                // A fade out keeps its length and ends with the instrument.
                for (auto& tick : ticks) tick = tick >= oldEnd ? endOf(newEnd, tick - oldEnd) : newEnd - std::min(oldEnd - tick, length);
            } else if (last == oldEnd) ticks.back() = newEnd; // It spans the instrument.
            for (auto& tick : ticks) tick = std::min(tick, std::max(newEnd, ticks.back() > newEnd ? ticks.back() : newEnd));
        } else if (const auto shift = shifts.find(target); fade && shift != shifts.end()) {
            for (auto& tick : ticks) tick = tick - shift->second.first + shift->second.second;
        } else for (auto& tick : ticks) tick = moved(tick);
        setCurveTicks(id, ticks);
    }
    refresh(event);
}

Guid DocumentEditor::AddMarker(const Guid& event, const std::string& name, std::uint32_t position, std::uint32_t length) {
    endOf(position, length);
    const auto id = newGuid("marker");
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Markers;
    auto entries = CopyElements(body.Data, range);
    insertByPosition(entries, markerEntry(id, position, name, length));
    set(body, Replaced(body.Data, range, VariableElements(entries)));
    return id;
}
void DocumentEditor::SetMarker(const Guid& event, const Guid& id, std::optional<std::string> name, std::optional<std::uint32_t> position, std::optional<std::uint32_t> length) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Markers;
    auto entries = CopyElements(body.Data, range);
    const auto place = placeOf(entries, id, "marker");
    const auto marker = readMarker(entries[place]);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(place));
    const auto start = position.value_or(marker.Position);
    const auto size = length.value_or(marker.Length);
    endOf(start, size);
    insertByPosition(entries, markerEntry(id, start, name.value_or(marker.Name), size));
    set(body, Replaced(body.Data, range, VariableElements(entries)));
    refresh(event);
}
void DocumentEditor::RemoveMarker(const Guid& event, const Guid& id) {
    for (const auto& child : timelineOf(event).Require("LIST", "TRNS").Children) {
        if (child.IsList() && GuidAt(child.Require("TRNB").Data, TransitionFields::Destination) == id) throw FormatError("A transition leads to marker " + FormatGuid(id));
    }
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Markers;
    auto entries = CopyElements(body.Data, range);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(placeOf(entries, id, "marker")));
    set(body, Replaced(body.Data, range, VariableElements(entries)));
}
Guid DocumentEditor::AddLoopRegion(const Guid& event, std::uint32_t start, std::uint32_t length) {
    if (!length) throw FormatError("A loop region needs a length");
    const auto end = endOf(start, length);
    const auto marker = AddMarker(event, {}, start, length);
    std::string record;
    AppendGuid(record, Combined(marker, LoopIdentity));
    AppendGuid(record, marker);
    Append(record, end, 4);
    Append(record, end, 4);
    Append(record, 0, 4); // No condition.
    Append(record, 0, 8); // No quantization.
    AppendFloat(record, 100);
    Append(record, 2, 4);
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("TRNB", std::move(record)));
    parts.push_back(bank.MakeLeaf("TRTL", {}));
    auto& transitions = timelineOf(event).Require("LIST", "TRNS");
    bank.Insert(transitions, transitions.Children.size(), Document::MakeList("TRAN", std::move(parts)));
    refresh(event);
    return marker;
}
Guid DocumentEditor::AddLoopRegion(const Guid& event, const Guid& instrument) {
    const auto& body = timelineBody(event).Data;
    const TimelineFields fields(body);
    for (const auto& range : {fields.Triggered, fields.TimeLocked}) for (const auto entry : ReadElements(body, range)) {
        if (GuidAt(entry, 0) == instrument) return AddLoopRegion(event, UnsignedAt(entry, 16), UnsignedAt(entry, 20));
    }
    throw FormatError("The timeline has no instrument " + FormatGuid(instrument));
}
void DocumentEditor::SetLoopRegion(const Guid& event, const Guid& region, std::uint32_t start, std::uint32_t length) {
    if (!length) throw FormatError("A loop region needs a length");
    const auto end = endOf(start, length);
    bool found = false;
    for (auto& child : timelineOf(event).Require("LIST", "TRNS").Children) {
        if (!child.IsList()) continue;
        auto& record = child.Require("TRNB");
        if (GuidAt(record.Data, TransitionFields::Destination) != region || !ClosesLoop(record.Data)) continue;
        set(record, WithUnsigned(WithUnsigned(record.Data, TransitionFields::Start, end), TransitionFields::End, end));
        found = true;
    }
    if (!found) throw FormatError("The event has no loop region " + FormatGuid(region));
    SetMarker(event, region, std::nullopt, start, length);
}
void DocumentEditor::RemoveLoopRegion(const Guid& event, const Guid& region) {
    std::optional<Guid> transition;
    for (const auto& child : timelineOf(event).Require("LIST", "TRNS").Children) {
        if (!child.IsList()) continue;
        const auto& record = child.Require("TRNB").Data;
        if (GuidAt(record, TransitionFields::Destination) == region && ClosesLoop(record)) transition = GuidAt(record, 0);
    }
    if (!transition) throw FormatError("The event has no loop region " + FormatGuid(region));
    RemoveTransition(event, *transition);
    RemoveMarker(event, region);
}
void DocumentEditor::RemoveTransition(const Guid& event, const Guid& id) {
    auto& transitions = timelineOf(event).Require("LIST", "TRNS");
    const auto found = std::find_if(transitions.Children.begin(), transitions.Children.end(), [&](const auto& child) {
        return child.IsList() && GuidAt(child.Require("TRNB").Data, 0) == id;
    });
    if (found == transitions.Children.end()) throw FormatError("The event has no transition " + FormatGuid(id));
    std::set<Guid> before = owned(event);
    bank.Erase(transitions, static_cast<std::size_t>(found - transitions.Children.begin()));
    // What only its transition timeline held goes with it.
    std::set<Guid> gone;
    const auto after = owned(event);
    std::set_difference(before.begin(), before.end(), after.begin(), after.end(), std::inserter(gone, gone.end()));
    if (!gone.empty()) erase(gone);
    refresh(event);
}
Guid DocumentEditor::AddTempoMarker(const Guid& event, std::uint32_t position, float beatsPerMinute, std::uint32_t numerator, std::uint32_t denominator) {
    if (!numerator || !denominator || denominator > 16 || !(beatsPerMinute > 0)) throw FormatError("Invalid timeline tempo marker");
    const auto id = newGuid("tempo marker");
    std::string entry;
    AppendGuid(entry, id);
    Append(entry, numerator, 4);
    Append(entry, denominator, 4);
    Append(entry, position, 4);
    AppendFloat(entry, beatsPerMinute);
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Tempo;
    auto entries = CopyElements(body.Data, range);
    insertByPosition(entries, std::move(entry), 24);
    set(body, Replaced(body.Data, range, FixedElements(entries, 32)));
    return id;
}
void DocumentEditor::SetTempoMarker(const Guid& event, const Guid& id, std::optional<std::uint32_t> position, std::optional<float> beatsPerMinute, std::optional<std::uint32_t> numerator, std::optional<std::uint32_t> denominator) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Tempo;
    auto entries = CopyElements(body.Data, range);
    const auto place = placeOf(entries, id, "tempo marker");
    auto entry = entries[place];
    if (numerator) entry = WithUnsigned(entry, 16, *numerator);
    if (denominator) entry = WithUnsigned(entry, 20, *denominator);
    if (position) entry = WithUnsigned(entry, 24, *position);
    if (beatsPerMinute) entry = WithFloat(entry, 28, *beatsPerMinute);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(place));
    insertByPosition(entries, std::move(entry), 24);
    set(body, Replaced(body.Data, range, FixedElements(entries, 32)));
}
void DocumentEditor::RemoveTempoMarker(const Guid& event, const Guid& id) {
    auto& body = timelineBody(event);
    const auto range = TimelineFields(body.Data).Tempo;
    auto entries = CopyElements(body.Data, range);
    entries.erase(entries.begin() + static_cast<std::ptrdiff_t>(placeOf(entries, id, "tempo marker")));
    set(body, Replaced(body.Data, range, FixedElements(entries, 32)));
}
}
