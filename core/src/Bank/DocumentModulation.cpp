#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <cmath>
#include <iterator>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t pannerType = 27;
void checkRange(float value, float minimum, float maximum, const char* name) {
    if (!(value >= minimum && value <= maximum)) throw FormatError(std::string(name) + " goes from " + std::to_string(minimum) + " to " + std::to_string(maximum));
}
void checkTime(float milliseconds) { checkRange(milliseconds, 0, 3600000, "A modulator time"); }
// The payload after the header, or an error for settings that make no sense.
struct SettingsWriter {
    bool Volume;
    std::string operator()(const Studio::Envelope& value) const {
        std::string result;
        for (const auto level : {value.Initial, value.Peak, value.Sustain, value.Final}) checkRange(level, Volume ? -80.0f : -100.0f, Volume ? 10.0f : 100.0f, "An envelope level");
        for (const auto time : {value.AttackMilliseconds, value.HoldMilliseconds, value.DecayMilliseconds, value.ReleaseMilliseconds}) checkTime(time);
        for (const auto shape : value.Curvature) checkRange(shape, -1.001f, 1.001f, "An envelope shape"); // Banks round a little past the ends.
        for (const auto field : {value.Initial, value.Peak, value.Sustain, value.AttackMilliseconds, value.HoldMilliseconds, value.DecayMilliseconds, value.ReleaseMilliseconds,
            value.Curvature[0], value.Curvature[1], value.Curvature[2], value.Final}) AppendFloat(result, field);
        return result;
    }
    std::string operator()(const Studio::RandomModulation& value) const {
        checkRange(value.Amount, 0, amount(), "A random amount");
        std::string result;
        AppendFloat(result, value.Amount);
        return result;
    }
    std::string operator()(const Studio::EnvelopeFollower& value) const {
        checkRange(value.Amount, -amount(), amount(), "A follower amount");
        checkRange(value.MinimumDecibels, -80, 10, "A follower threshold");
        checkRange(value.MaximumDecibels, value.MinimumDecibels, 10, "The upper follower threshold");
        checkTime(value.AttackMilliseconds);
        checkTime(value.ReleaseMilliseconds);
        std::string result;
        for (const auto field : {value.Amount, value.MinimumDecibels, value.MaximumDecibels, value.AttackMilliseconds, value.ReleaseMilliseconds}) AppendFloat(result, field);
        Append(result, value.RootMeanSquare, 1);
        return result;
    }
    std::string operator()(const Studio::Oscillator& value) const {
        if (value.Waveform > 6 || value.Sync > 1) throw FormatError("Unknown oscillator waveform or clock");
        checkRange(value.Rate, 0, 1000, "An oscillator rate");
        checkRange(value.Depth, 0, amount(), "An oscillator depth");
        checkRange(value.Phase, -180, 180, "An oscillator phase");
        checkRange(value.Direction, -100, 100, "An oscillator direction");
        std::string result;
        Append(result, value.Waveform, 4);
        Append(result, value.Sync, 4);
        for (const auto field : {value.Rate, value.Depth, value.Phase, value.Direction}) AppendFloat(result, field);
        return result;
    }
    std::string operator()(const Studio::SeekModulation& value) const {
        checkRange(value.AscendingSpeed, 0, 1e9f, "A seek speed");
        checkRange(value.DescendingSpeed, 0, 1e9f, "A seek speed");
        std::string result;
        Append(result, value.Asymmetric, 4);
        AppendFloat(result, value.AscendingSpeed);
        AppendFloat(result, value.DescendingSpeed);
        return result;
    }
private:
    float amount() const { return Volume ? 80.0f : 100.0f; }
};
Document::Node* findProperty(Document::Node& object, std::uint32_t property) {
    auto& children = object.Require("LIST", "PRPS").Children;
    const auto found = std::find_if(children.begin(), children.end(), [&](const auto& child) { return child.Id == "PROP" && UnsignedAt(child.Data, 0) == property; });
    return found == children.end() ? nullptr : &*found;
}
const Document::Node* findProperty(const Document::Node& object, std::uint32_t property) { return findProperty(const_cast<Document::Node&>(object), property); }
std::vector<Studio::MappingPoint> readPoints(std::string_view mapping) {
    std::vector<Studio::MappingPoint> result;
    for (const auto entry : ReadElements(mapping, {16, mapping.size()})) result.push_back({FloatAt(entry, 0), FloatAt(entry, 4)});
    return result;
}
}
// What a property belongs to: a snapshot stands for its event.
Guid DocumentEditor::propertyOwner(const Guid& id) const {
    if (const auto* event = find("EVTS", id)) {
        const auto snapshot = GuidAt(event->Require("EVTB").Data, EventFields::Snapshot);
        if (snapshot != Guid{}) return snapshot;
    }
    return id;
}
std::uint32_t DocumentEditor::objectType(std::string_view form, const Node& object) const {
    if (form == "MODS") {
        const auto& record = object.Require("MODB").Data;
        return UnsignedAt(record, 38) | (UnsignedAt(record, 42) == 1 ? VolumeModulator : 0);
    }
    if (form != "BEFX") return 0;
    const auto type = UnsignedAt(object.Require("BEFB").Data, 16);
    return type == pannerType && !isSpatializer(object) ? StereoPanner : type;
}
PropertySetup DocumentEditor::propertyOf(const Guid& id, std::uint32_t property) const {
    const auto owner = propertyOwner(id);
    const auto form = formOf(owner);
    if (form.empty()) throw FormatError("The bank has no object " + FormatGuid(owner));
    const auto& object = require(form, owner);
    // As the bank has it already, else as FMOD Studio would set it up.
    if (object.IsList() && object.Find("LIST", "PRPS")) if (const auto* known = findProperty(object, property)) {
        const auto id = GuidAt(known->Data, PropertyFields::Mapping);
        if (const auto* mapping = find("MPGS", id)) {
            const auto kind = UnsignedAt(known->Data, 4);
            return {static_cast<std::uint16_t>(kind), static_cast<std::uint16_t>(kind >> 16), id, readPoints(mapping->Data)};
        }
    }
    if (form == "PRMS" && property == CursorProperty) {
        const auto& body = object.Require("PRMB").Data;
        const ParameterFields fields(body, version);
        return CursorSetup(owner, FloatAt(body, fields.Minimum), FloatAt(body, fields.Maximum));
    }
    if (form == "SNAS" && property >= EffectProperties) {
        for (const auto& entry : snapshotEntries(object)) if (SnapshotKey(entry.Target, entry.Property) == property) return propertyOf(entry.Target, entry.Property);
        throw FormatError("The snapshot does not change this property");
    }
    if (form == "EVTS" && !Studio::Format{version}.HasEventDistances()) throw FormatError("Events have no distances of their own before FEV 137");
    const auto result = FindSetup(form, objectType(form, object), property);
    if (!result) throw FormatError("Property " + std::to_string(property) + " of a " + form + " entry cannot be automated");
    return *result;
}
std::uint32_t DocumentEditor::FindProperty(const Guid& id, std::string_view name) const {
    const auto owner = propertyOwner(id);
    const auto form = formOf(owner);
    if (form.empty()) throw FormatError("The bank has no object " + FormatGuid(owner));
    if (form == "PRMS" && name == "value") return CursorProperty;
    const auto result = FindPropertyNumber(form, objectType(form, require(form, owner)), name);
    if (!result) throw FormatError("A " + form + " entry has no property " + std::string(name));
    return *result;
}
std::uint32_t DocumentEditor::FindProperty(const Guid& snapshot, const Guid& target, std::uint32_t property) const {
    const auto entries = GetSnapshotEntries(snapshot);
    if (std::none_of(entries.begin(), entries.end(), [&](const auto& entry) { return entry.Target == target && entry.Property == property; })) {
        throw FormatError("The snapshot does not change this property");
    }
    return SnapshotKey(target, property);
}
Document::Node& DocumentEditor::requireProperty(const Guid& id, std::uint32_t property) {
    const auto setup = propertyOf(id, property);
    const auto owner = propertyOwner(id);
    auto& object = require(formOf(owner), owner);
    if (auto* known = findProperty(object, property)) return *known;
    const auto points = EncodeMapping(setup.Points);
    if (const auto* mapping = find("MPGS", setup.Mapping)) {
        if (mapping->Data.substr(16) != points) throw FormatError("The bank has another mapping " + FormatGuid(setup.Mapping));
    } else {
        std::string record;
        AppendGuid(record, setup.Mapping);
        insert("MPGS", bank.MakeLeaf("MAP ", record + points));
    }
    std::string value;
    Append(value, property, 4);
    Append(value, setup.Resolution, 2);
    Append(value, setup.ValueType, 2);
    AppendGuid(value, setup.Mapping);
    value += GuidElements({}) + GuidElements({});
    auto& properties = object.Require("LIST", "PRPS");
    const auto place = std::find_if(properties.Children.begin(), properties.Children.end(), [&](const auto& child) {
        return child.Id == "PROP" && UnsignedAt(child.Data, 0) > property;
    });
    bank.Insert(properties, static_cast<std::size_t>(place - properties.Children.begin()), bank.MakeLeaf("PROP", std::move(value)));
    return *findProperty(object, property);
}
// A property is listed while a curve, a modulator or a snapshot acts on it.
void DocumentEditor::releaseProperty(const Guid& owner, std::uint32_t property) {
    const auto form = formOf(owner);
    auto* object = form.empty() ? nullptr : &require(form, owner);
    const auto* known = object && object->IsList() && object->Find("LIST", "PRPS") ? findProperty(*object, property) : nullptr;
    if (!known) return;
    const PropertyFields fields(known->Data);
    if (!ReadGuidElements(known->Data, fields.Curves).empty() || !ReadGuidElements(known->Data, fields.Modulators).empty() || inSnapshot(owner, property)) return;
    const auto mapping = GuidAt(known->Data, PropertyFields::Mapping);
    auto& properties = object->Require("LIST", "PRPS");
    bank.Erase(properties, static_cast<std::size_t>(known - properties.Children.data()));
    dropMappings({mapping});
}
void DocumentEditor::dropMappings(const std::set<Guid>& ids) {
    for (const auto& id : ids) if (id != Guid{} && find("MPGS", id) && !user({id})) erase({id});
}
bool DocumentEditor::ownedBySome(const Guid& target) const {
    const auto form = formOf(target);
    if (form == "GBSS" || form == "MBSS" || form == "RBSS" || form == "BEFX" || form == "SEFX") return !isMixerObject(target);
    return form != "VCAS";
}

Guid DocumentEditor::AddModulator(const ModulatorSpec& spec) {
    Guid result{};
    Apply([&] {
        const auto target = propertyOwner(spec.Target);
        const auto form = formOf(target);
        const bool follower = std::holds_alternative<Studio::EnvelopeFollower>(spec.Settings);
        const bool seek = std::holds_alternative<Studio::SeekModulation>(spec.Settings);
        if (form == "MODS" || form == "EVTS") throw FormatError("A modulator acts on instruments, buses, effects, sends, snapshots and parameters");
        if (!follower && !form.empty() && !ownedBySome(target)) throw FormatError("In the mixer only a follower has something to follow; its other modulators need an event");
        if (follower == spec.Sidechains.empty()) throw FormatError(follower ? "A follower needs a sidechain to listen to" : "Only a follower listens to a sidechain");
        if (seek && Studio::Format{version}.HasParameterSeekSpeeds()) throw FormatError("Before FEV 143 the seek speed is a setting of the parameter");
        if (seek != (form == "PRMS") && !(form == "PRMS" && std::holds_alternative<Studio::Oscillator>(spec.Settings))) throw FormatError(seek ? "Only parameters have a seek speed" : "A parameter takes an oscillator or a seek speed");
        for (const auto& sidechain : spec.Sidechains) checkSidechain(sidechain, target);
        const auto setup = propertyOf(target, spec.Property);
        const bool volume = setup.ValueType == 1;
        const auto payload = std::visit(SettingsWriter{volume}, spec.Settings);
        result = newGuid("modulator", spec.Id);
        auto& entry = requireProperty(target, spec.Property);
        const auto range = PropertyFields(entry.Data).Modulators;
        if (seek && !ReadGuidElements(entry.Data, range).empty()) throw FormatError("The parameter has a modulator already");
        set(entry, Replaced(entry.Data, range, SortedGuids(entry.Data, range, result)));
        std::string record;
        Append(record, 44, 2);
        AppendGuid(record, result);
        AppendGuid(record, target);
        Append(record, spec.Property, 4);
        Append(record, spec.Settings.index(), 4);
        Append(record, volume, 4);
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("MODB", record + payload));
        parts.push_back(Document::MakeList("PRPS"));
        insert("MODS", Document::MakeList("MODU", std::move(parts)));
        for (const auto& sidechain : spec.Sidechains) followSidechain(sidechain, result);
    });
    return result;
}
ModulatorSettings DocumentEditor::GetModulator(const Guid& id) const { return Studio::ReadModulation(require("MODS", id).Require("MODB").Data).Parameters; }
void DocumentEditor::SetModulator(const Guid& id, const ModulatorSettings& settings) {
    Apply([&] {
        auto& record = require("MODS", id).Require("MODB");
        const auto previous = Studio::ReadModulation(record.Data);
        if (previous.Parameters.index() != settings.index()) throw FormatError("The modulator is of another kind");
        set(record, std::string(record.Data.substr(0, 46)) + std::visit(SettingsWriter{previous.ValueMode == 1}, settings));
    });
}
void DocumentEditor::RemoveModulator(const Guid& id) {
    Apply([&] {
        const auto& node = require("MODS", id);
        const auto owner = GuidAt(node.Require("MODB").Data, 18);
        const auto property = UnsignedAt(node.Require("MODB").Data, 34);
        std::set<Guid> ids{id};
        std::set<Guid> mappings;
        collectProperties(node, ids);
        for (const auto& child : node.Require("LIST", "PRPS").Children) if (child.Id == "PROP") mappings.insert(GuidAt(child.Data, PropertyFields::Mapping));
        const auto form = formOf(owner);
        if (form.empty()) throw FormatError("The modulator belongs to nothing in the bank");
        if (auto* entry = findProperty(require(form, owner), property)) {
            const auto range = PropertyFields(entry->Data).Modulators;
            auto modulators = ReadGuidElements(entry->Data, range);
            modulators.erase(std::remove(modulators.begin(), modulators.end(), id), modulators.end());
            set(*entry, Replaced(entry->Data, range, GuidElements(modulators)));
        }
        dropControllers(ids);
        unlinkSidechains(id);
        if (const auto other = user(ids)) throw FormatError("Modulator " + FormatGuid(id) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
        erase(ids);
        releaseProperty(owner, property);
        dropMappings(mappings);
    });
}
}
