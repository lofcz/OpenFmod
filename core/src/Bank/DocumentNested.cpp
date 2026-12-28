#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <set>
#include <string>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
// The property of an event instrument that drives a parameter of its event.
std::uint32_t parameterKey(const Guid& parameter) {
    std::string bytes;
    AppendGuid(bytes, parameter);
    return UnsignedAt(bytes, 0) ^ UnsignedAt(bytes, 4) ^ UnsignedAt(bytes, 8) ^ UnsignedAt(bytes, 12);
}
}
// An event instrument needs an event that this bank or another one has, and no
// event may play itself.
void DocumentEditor::requireNestable(const NestedEvent& source, const std::optional<Guid>& parent) const {
    if (!find("EVTS", source.Event)) {
        if (GetPath(source.Event).empty()) throw FormatError("Unknown event: " + FormatGuid(source.Event));
        for (const auto& parameter : source.Parameters) require("PRMS", parameter.Parameter);
        return;
    }
    for (const auto& parameter : source.Parameters) layoutOf(source.Event, parameter.Parameter);
    if (!parent) return;
    std::set<Guid> visited;
    std::vector<Guid> waiting{source.Event};
    while (!waiting.empty()) {
        const auto event = waiting.back();
        waiting.pop_back();
        if (event == *parent) throw FormatError("The event would play itself: " + FormatGuid(event));
        if (!visited.insert(event).second || !find("EVTS", event)) continue;
        auto instruments = eventInstruments(event);
        for (std::size_t index = 0; index < instruments.size(); ++index) {
            const auto* node = findInstrument(instruments[index]);
            if (!node) continue;
            if (node->Form == "EVIT") waiting.push_back(GuidAt(node->Require("EVIB").Data, 16));
            if (const auto* playlist = node->Find("PLST")) for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) {
                instruments.push_back(GuidAt(entry, 0));
            }
        }
    }
}
void DocumentEditor::requireTarget(const EventCommand& command) const {
    const bool parameter = command.Kind == CommandKind::SetParameter || command.Kind == CommandKind::AddToParameter;
    if (command.Kind > CommandKind::StartEvent) throw FormatError("Unknown event command type");
    if (!find(parameter ? "PRMS" : "EVTS", command.Target) && GetPath(command.Target).empty()) {
        throw FormatError(std::string(parameter ? "Unknown parameter: " : "Unknown event: ") + FormatGuid(command.Target));
    }
    if (!parameter && command.Value != 0) throw FormatError("Only a command for a parameter has a value");
}
std::string DocumentEditor::encodeNested(const NestedEvent& source) const {
    std::string result;
    AppendGuid(result, source.Event);
    if (!(source.SnapshotIntensity >= 0 && source.SnapshotIntensity <= 100)) throw FormatError("Snapshot intensity must lie between 0 and 100 percent");
    AppendFloat(result, source.SnapshotIntensity);
    auto parameters = source.Parameters;
    std::sort(parameters.begin(), parameters.end(), [](const auto& a, const auto& b) { return a.Parameter < b.Parameter; });
    std::vector<std::string> entries;
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        if (index && parameters[index].Parameter == parameters[index - 1].Parameter) throw FormatError("Parameter set twice: " + FormatGuid(parameters[index].Parameter));
        std::string entry;
        Append(entry, parameterKey(parameters[index].Parameter), 4);
        AppendGuid(entry, parameters[index].Parameter);
        AppendFloat(entry, parameters[index].Value);
        entries.push_back(std::move(entry));
    }
    return result + FixedElements(entries, 24);
}
std::uint32_t DocumentEditor::sourceLayout(const InstrumentSpec& spec) const {
    std::uint32_t result = 2; // Mono, as FMOD Studio gives those without a sound of their own.
    for (const auto& choice : spec.Waves) result = std::max(result, channelLayout(choice.Wave));
    if (!spec.Event) return result;
    // An event sounds in the layout that it hands to its output.
    const auto* event = find("EVTS", spec.Event->Event);
    if (!event) return 3;
    const auto* input = find("IBSS", GuidAt(event->Require("EVTB").Data, EventFields::InputBus));
    return input ? UnsignedAt(input->Require("IBSB").Data, 34) : result;
}
std::pair<std::string, Document::Node> DocumentEditor::sourceInstrument(const Guid& id, const InstrumentSpec& spec, const Guid& owner, const Guid& bus) {
    std::string header;
    AppendGuid(header, id);
    std::string kind;
    if (spec.Event) {
        kind = "EVI";
        header += encodeNested(*spec.Event);
    } else if (spec.Command) {
        kind = "CMD";
        Append(header, static_cast<std::uint32_t>(spec.Command->Kind), 4);
        AppendGuid(header, spec.Command->Target);
        AppendFloat(header, spec.Command->Value);
    } else {
        kind = "PRI";
        AppendCompact(header, spec.Programmer->size());
        header += *spec.Programmer;
    }
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf(kind + 'B', std::move(header)));
    parts.push_back(instrumentSettings(owner, bus, sourceLayout(spec)));
    parts.push_back(Document::MakeList("PRPS"));
    return {kind + 'S', Document::MakeList(kind == "CMD" ? "CMDI" : kind + 'T', std::move(parts))};
}
void DocumentEditor::SetNestedEvent(const Guid& id, const NestedEvent& source) {
    auto& node = requireInstrument(id);
    if (node.Form != "EVIT") throw FormatError("Not an event instrument: " + FormatGuid(id));
    std::vector<Guid> users;
    if (const auto* events = collection("EVTS")) for (const auto& child : events->Children) {
        if (child.Id == "LCNT") continue;
        const auto event = identity(child);
        const auto instruments = eventInstruments(event);
        if (std::any_of(instruments.begin(), instruments.end(), [&](const auto& instrument) { return contains(instrument, id); })) users.push_back(event);
    }
    requireNestable(source, std::nullopt);
    for (const auto& event : users) requireNestable(source, event);
    std::vector<bool> spatial;
    for (const auto& event : users) spatial.push_back(isSpatial(event));
    std::string header;
    AppendGuid(header, id);
    header += encodeNested(source);
    // A curve of a parameter that the instrument no longer sets would hang loose.
    if (const auto* properties = node.Find("LIST", "PRPS")) for (const auto& child : properties->Children) {
        if (child.Id != "PROP") continue;
        const auto key = UnsignedAt(child.Data, 0);
        const auto entries = CopyElements(node.Require("EVIB").Data, {36, node.Require("EVIB").Data.size()});
        const auto sets = [&](const auto& entry) { return UnsignedAt(entry, 0) == key; };
        const auto next = CopyElements(header, {36, header.size()});
        if (std::any_of(entries.begin(), entries.end(), sets) && std::none_of(next.begin(), next.end(), sets)) throw FormatError("An automated parameter would go");
    }
    InstrumentSpec spec;
    spec.Event = source;
    const auto layout = sourceLayout(spec);
    set(node.Require("EVIB"), std::move(header));
    auto& settings = node.Require("INST");
    set(settings, WithUnsigned(settings.Data, InstrumentFields::Bus + 16, layout));
    for (std::size_t index = 0; index < users.size(); ++index) if (spatial[index]) clearSpatial(users[index]);
    refreshUsers(id);
}
void DocumentEditor::SetCommand(const Guid& id, const EventCommand& command) {
    auto& node = requireInstrument(id);
    if (node.Form != "CMDI") throw FormatError("Not a command instrument: " + FormatGuid(id));
    requireTarget(command);
    std::string header;
    AppendGuid(header, id);
    Append(header, static_cast<std::uint32_t>(command.Kind), 4);
    AppendGuid(header, command.Target);
    AppendFloat(header, command.Value);
    set(node.Require("CMDB"), std::move(header));
}

AudioTable DocumentEditor::GetAudioTable() const {
    const auto* table = bank.GetProject().Find("STBL");
    return ReadAudioTable(table ? table->Data : std::string_view{});
}
void DocumentEditor::SetAudioKey(std::string_view key, std::uint32_t soundBank, std::uint32_t sample) { SetAudioKey(HashAudioKey(key), soundBank, sample); }
void DocumentEditor::SetAudioKey(std::uint64_t key, std::uint32_t soundBank, std::uint32_t sample) {
    const auto& banks = readSources().Banks;
    if (soundBank >= banks.size() || sample >= banks[soundBank].Samples.size()) throw FormatError("Audio table references a missing sound bank or sample");
    auto* node = bank.GetProject().Find("STBL");
    if (!node) throw FormatError("The bank has no place for an audio table");
    auto table = GetAudioTable();
    if (table.Entries.empty()) table.SoundBank = soundBank;
    if (table.SoundBank != soundBank) throw FormatError("The audio table leads into sound bank " + std::to_string(table.SoundBank));
    const auto place = std::find_if(table.Entries.begin(), table.Entries.end(), [&](const auto& entry) { return entry.Key >= key; });
    if (place != table.Entries.end() && place->Key == key) place->Sample = sample;
    else table.Entries.insert(place, {key, sample});
    set(*node, WriteAudioTable(table));
}
void DocumentEditor::RemoveAudioKey(std::string_view key) { RemoveAudioKey(HashAudioKey(key)); }
void DocumentEditor::RemoveAudioKey(std::uint64_t key) {
    auto table = GetAudioTable();
    const auto* found = table.Find(key);
    if (!found) throw FormatError("The audio table has no such key");
    table.Entries.erase(table.Entries.begin() + (found - table.Entries.data()));
    set(bank.GetProject().Require("STBL"), WriteAudioTable(table));
}
}
