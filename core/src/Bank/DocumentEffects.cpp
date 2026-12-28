#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Effects.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <iterator>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t pannerType = 27;
constexpr std::uint32_t compressorType = 18;
constexpr std::uint32_t pannerBlend = 17;
constexpr std::uint32_t pannerSpeakerMode = 20;
constexpr std::uint32_t spatialFlag = 0x20;
// The fields of a parameter record, without its closing flag.
struct Parameter {
    ParameterKind Kind{};
    std::size_t Position{}; // Of its value; of the length for data.
    std::size_t End{};
};
std::vector<Parameter> readParameters(std::string_view bytes) {
    Binary::Reader reader(bytes);
    const auto count = reader.Unsigned(4);
    std::vector<Parameter> result;
    for (std::uint64_t index = 0; index < count; ++index) {
        Parameter parameter;
        const auto kind = reader.Unsigned(4);
        if (kind > 3) throw FormatError("Unsupported effect parameter type");
        parameter.Kind = static_cast<ParameterKind>(kind);
        parameter.Position = reader.Position();
        if (kind < 2) reader.Read(4);
        else if (kind == 2) reader.Read(1);
        else reader.Read(reader.Compact());
        parameter.End = reader.Position();
        result.push_back(parameter);
    }
    return result;
}
std::string encodeValue(ParameterKind kind, float value) {
    std::string result;
    if (kind == ParameterKind::Float) AppendFloat(result, value);
    else if (kind == ParameterKind::Integer) Append(result, static_cast<std::uint32_t>(static_cast<std::int32_t>(value)), 4);
    else Append(result, value != 0, 1);
    return result;
}
std::uint32_t effectType(const Document::Node& effect) { return UnsignedAt(effect.Require("BEFB").Data, 16); }
std::uint32_t parameterAt(const Document::Node& effect, std::uint32_t index) {
    const auto& bytes = effect.Require("PMEF").Data;
    const auto parameters = readParameters(bytes);
    if (index >= parameters.size() || parameters[index].Kind > ParameterKind::Integer) throw FormatError("Unexpected effect parameters");
    return UnsignedAt(bytes, parameters[index].Position);
}
std::string without(std::string_view bytes, const Range& range, const Guid& id) {
    auto ids = ReadGuidElements(bytes, range);
    ids.erase(std::remove(ids.begin(), ids.end(), id), ids.end());
    return GuidElements(ids);
}
// The lists of a sidechain, whose record has a level from FEV 136 on.
struct SidechainFields {
    Range Compressors;
    Range Followers;
    explicit SidechainFields(std::string_view bytes) {
        Binary::Reader reader(bytes);
        reader.Read(17);
        for (auto* range : {&Compressors, &Followers}) {
            range->Begin = reader.Position();
            reader.Elements();
            range->End = reader.Position();
        }
    }
};
Document::Node& sidechainRecord(Document::Node& node) { return node.IsList() ? node.Require("SCEF") : node; }
const Document::Node& sidechainRecord(const Document::Node& node) { return node.IsList() ? node.Require("SCEF") : node; }
// Whether something moves the blend of a panner between flat and spatial.
bool blends(const Document::Node& panner) {
    const auto& properties = panner.Require("LIST", "PRPS").Children;
    return std::any_of(properties.begin(), properties.end(), [](const auto& child) {
        return child.Id == "PROP" && UnsignedAt(child.Data, 0) == EffectProperties + pannerBlend;
    });
}
void changeParameters(std::string& record, const EffectInfo& info, const std::map<std::string, float>& changes) {
    for (const auto& [name, value] : changes) {
        const auto index = FindEffectParameter(info, name);
        const auto parameters = readParameters(record);
        if (!index || *index >= parameters.size() || *index >= info.Parameters.size() || info.Parameters[*index].Name.empty()) throw FormatError("The effect " + info.Name + " has no parameter " + name);
        const auto& expected = info.Parameters[*index];
        const auto& parameter = parameters[*index];
        // The limiter's link was a number once.
        if (parameter.Kind != expected.Kind) throw FormatError("Unexpected type of the effect parameter " + expected.Name);
        if (!(value >= expected.Minimum && value <= expected.Maximum)) {
            throw FormatError("The effect parameter " + expected.Name + " goes from " + std::to_string(expected.Minimum) + " to " + std::to_string(expected.Maximum));
        }
        if (parameter.Kind != ParameterKind::Float && value != std::trunc(value)) throw FormatError("Expected a whole number: " + expected.Name);
        record = Replaced(record, {parameter.Position, parameter.End}, encodeValue(parameter.Kind, value));
    }
    if (info.Type == pannerType) {
        const auto parameters = readParameters(record);
        if (FloatAt(record, parameters.at(12).Position) > FloatAt(record, parameters.at(13).Position)) throw FormatError("Reversed attenuation range");
    }
}
}
const Document::Node& DocumentEditor::requireBus(const Guid& id) const {
    for (const auto* form : {"GBSS", "MBSS", "RBSS", "IBSS"}) if (const auto* found = find(form, id)) return *found;
    throw FormatError("The bank has no bus " + FormatGuid(id));
}
Document::Node& DocumentEditor::requireBus(const Guid& id) { return const_cast<Node&>(static_cast<const DocumentEditor&>(*this).requireBus(id)); }
bool DocumentEditor::isMixerBus(const Node& bus) const { return bus.Require("BUS ").Data.at(0) & 1; }
EffectChain DocumentEditor::GetEffectChain(const Guid& bus) const {
    const auto& values = requireBus(bus).Require("BUS ").Data;
    const BusFields fields(values, version);
    return {ReadGuidElements(values, fields.PreEffects), ReadGuidElements(values, fields.PostEffects)};
}
std::vector<Guid> DocumentEditor::effectUsers(const Guid& effect) const {
    std::vector<Guid> result;
    for (const auto* form : {"IBSS", "GBSS", "RBSS", "MBSS"}) if (const auto* list = collection(form)) for (const auto& child : list->Children) {
        if (!child.IsList()) continue;
        const auto id = identity(child);
        const auto chain = GetEffectChain(id);
        for (const auto* side : {&chain.BeforeFader, &chain.AfterFader}) if (std::find(side->begin(), side->end(), effect) != side->end()) result.push_back(id);
    }
    return result;
}
bool DocumentEditor::isSpatializer(const Node& effect) const {
    // Other panners never have a blend and pan in stereo, not in surround.
    return effect.Form == "BEFF" && effectType(effect) == pannerType && (parameterAt(effect, pannerBlend) || (parameterAt(effect, 0) == 2 && parameterAt(effect, pannerSpeakerMode) == 3) || blends(effect));
}
void DocumentEditor::setChain(const Guid& id, const EffectChain& chain) {
    auto& bus = requireBus(id);
    auto& values = bus.Require("BUS ");
    auto& header = bus.Require(bus.Form.substr(0, 2) + "SB");
    constexpr std::size_t headerLayout = 34;
    const BusFields fields(values.Data, version);
    // Each effect is listed with the channel layout that reaches it, and the bus
    // hands on the last one. Panners set the layout; what the other effects do
    // to it is taken over from the chain as it was.
    std::map<Guid, std::uint32_t> changed;
    {
        const auto old = GetEffectChain(id);
        std::vector<Guid> effects = old.BeforeFader;
        effects.insert(effects.end(), old.AfterFader.begin(), old.AfterFader.end());
        std::vector<std::uint32_t> layouts;
        for (const auto& range : {fields.PreLayouts, fields.PostLayouts}) for (const auto entry : ReadElements(values.Data, range)) layouts.push_back(UnsignedAt(entry, 0));
        if (layouts.size() != effects.size()) throw FormatError("Bus effect layouts count mismatch");
        layouts.push_back(UnsignedAt(header.Data, headerLayout));
        for (std::size_t index = 0; index < effects.size(); ++index) if (layouts[index] != layouts[index + 1]) changed[effects[index]] = layouts[index + 1];
    }
    auto layout = UnsignedAt(values.Data, fields.PreEffects.Begin - 4);
    const auto list = [&](const std::vector<Guid>& effects) {
        std::vector<std::string> entries;
        for (const auto& effect : effects) {
            entries.emplace_back();
            Append(entries.back(), layout, 4);
            const auto* node = find("BEFX", effect);
            if (node && effectType(*node) == pannerType) {
                if (const auto mode = parameterAt(*node, pannerSpeakerMode)) layout = mode;
            } else if (const auto found = changed.find(effect); found != changed.end()) layout = found->second;
        }
        return FixedElements(entries, 4);
    };
    const auto before = list(chain.BeforeFader);
    const auto after = list(chain.AfterFader);
    // From the last range to the first, so that the others stay in place.
    auto record = Replaced(values.Data, fields.PostLayouts, after);
    record = Replaced(record, fields.PreLayouts, before);
    record = Replaced(record, fields.PostEffects, GuidElements(chain.AfterFader));
    record = Replaced(record, fields.PreEffects, GuidElements(chain.BeforeFader));
    set(values, std::move(record));
    set(header, WithUnsigned(header.Data, headerLayout, layout));
}
// Whether the event of a bus is spatial by its own doing.
bool DocumentEditor::soundsSpatial(const Guid& bus) const {
    const auto event = isMixerBus(requireBus(bus)) ? std::nullopt : eventOf(bus);
    if (!event) return false;
    auto buses = GetTracks(*event);
    buses.push_back(GetMasterTrack(*event));
    for (const auto& id : buses) {
        const auto chain = GetEffectChain(id);
        for (const auto* side : {&chain.BeforeFader, &chain.AfterFader}) for (const auto& effect : *side) {
            const auto* node = find("BEFX", effect);
            if (node && effectType(*node) == pannerType && (parameterAt(*node, pannerBlend) || blends(*node))) return true;
        }
    }
    // Parameters that FMOD drives by distance and angle make it spatial as well.
    const auto& body = require("EVTS", *event).Require("EVTB").Data;
    for (const auto& id : ReadGuidElements(body, EventFields(body, version).Layouts)) {
        const auto* sheet = find("PMLS", id);
        const auto* parameter = sheet ? find("PRMS", GuidAt(sheet->Require("PMLB").Data, LayoutFields::Parameter)) : nullptr;
        if (parameter && UnsignedAt(parameter->Require("PRMB").Data, ParameterFields::Type)) return true;
    }
    return false;
}
void DocumentEditor::refreshSpatial(const Guid& bus, bool before) {
    const bool after = soundsSpatial(bus);
    if (after == before) return; // It may be spatial for a reason not known here.
    const auto event = *eventOf(bus);
    if (!after) return clearSpatial(event);
    auto& body = require("EVTS", event).Require("EVTB");
    const auto position = EventFields(body.Data, version).Flags;
    const auto flags = UnsignedAt(body.Data, position);
    set(body, WithUnsigned(body.Data, position, flags | spatialFlag));
    refreshUsers(event);
}
std::optional<Guid> DocumentEditor::eventOf(const Guid& bus) const {
    if (const auto* events = collection("EVTS")) for (const auto& child : events->Children) {
        if (!child.IsList()) continue;
        const auto& body = child.Require("EVTB").Data;
        if (GuidAt(body, EventFields::MasterBus) == bus) return identity(child);
        const auto groups = ReadGuidElements(body, EventFields(body, version).Groups);
        if (std::find(groups.begin(), groups.end(), bus) != groups.end()) return identity(child);
    }
    return std::nullopt;
}
void DocumentEditor::place(const EffectPlace& place, const Guid& effect) {
    if (requireBus(place.Bus).Form == "IBUS") throw FormatError("The input of an event takes no effects; use its master track");
    auto chain = GetEffectChain(place.Bus);
    for (const auto* side : {&chain.BeforeFader, &chain.AfterFader}) if (std::find(side->begin(), side->end(), effect) != side->end()) throw FormatError("The bus has the effect already");
    auto& side = place.AfterFader ? chain.AfterFader : chain.BeforeFader;
    const auto index = place.Index.value_or(side.size());
    if (index > side.size()) throw FormatError("Effect place out of range");
    side.insert(side.begin() + static_cast<std::ptrdiff_t>(index), effect);
    const bool before = soundsSpatial(place.Bus);
    setChain(place.Bus, chain);
    refreshSpatial(place.Bus, before);
}
void DocumentEditor::take(const Guid& bus, const Guid& effect) {
    auto chain = GetEffectChain(bus);
    bool found = false;
    for (auto* side : {&chain.BeforeFader, &chain.AfterFader}) {
        const auto entry = std::find(side->begin(), side->end(), effect);
        if (entry == side->end()) continue;
        side->erase(entry);
        found = true;
    }
    if (!found) throw FormatError("The bus has no effect " + FormatGuid(effect));
    const bool before = soundsSpatial(bus);
    setChain(bus, chain);
    refreshSpatial(bus, before);
}
Guid DocumentEditor::AddEffect(const EffectPlace& position, std::string_view name, const EffectChanges& changes, std::optional<Guid> wanted) {
    Guid result{};
    Apply([&] {
        const auto* info = FindEffect(name);
        if (!info) throw FormatError("Unknown effect: " + std::string(name));
        if (!info->CanCreate) throw FormatError("The effect " + info->Name + " can be edited but not added");
        const bool spatial = info->Name == "spatializer";
        if (spatial && isMixerBus(requireBus(position.Bus))) throw FormatError("A spatializer belongs on a bus of an event");
        result = newGuid("effect", wanted);
        std::string header, parameters;
        AppendGuid(header, result);
        Append(header, info->Type, 4);
        Append(header, changes.Bypassed.value_or(false), 1);
        // The range of the event and its override came to the panner in FEV 137.
        const auto count = info->Type == pannerType && !Studio::Format{version}.HasEventDistances() ? 22 : info->Parameters.size();
        Append(parameters, count, 4);
        for (std::size_t index = 0; index < count; ++index) {
            const auto& parameter = info->Parameters[index];
            Append(parameters, static_cast<std::uint32_t>(parameter.Kind), 4);
            if (parameter.Kind != ParameterKind::Data) parameters += encodeValue(parameter.Kind, parameter.Default);
            else if (info->Type == compressorType) {
                AppendCompact(parameters, 4);
                Append(parameters, 0, 4); // Listens to no sidechain.
            } else AppendCompact(parameters, 0);
        }
        Append(parameters, 0, 1);
        changeParameters(parameters, *info, changes.Parameters);
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("BEFB", std::move(header)));
        parts.push_back(bank.MakeLeaf("PMEF", std::move(parameters)));
        parts.push_back(Document::MakeList("PRPS"));
        insert("BEFX", Document::MakeList("BEFF", std::move(parts)));
        place(position, result);
    });
    return result;
}
void DocumentEditor::ShareEffect(const EffectPlace& position, const Guid& effect) {
    Apply([&] {
        const auto form = formOf(effect);
        if (form != "BEFX" && form != "PEFX" && form != "SEFX") throw FormatError("Only effects and sends can be on several buses");
        if (form == "SEFX") checkSend(position.Bus, GuidAt(require("SEFX", effect).Require("SEFB").Data, 16));
        if (const auto* node = find("BEFX", effect); node && isSpatializer(*node) && isMixerBus(requireBus(position.Bus))) throw FormatError("A spatializer belongs on a bus of an event");
        place(position, effect);
    });
}
void DocumentEditor::MoveEffect(const Guid& bus, const Guid& effect, const EffectPlace& position) {
    Apply([&] {
        const auto form = formOf(effect);
        if (form == "SEFX") checkSend(position.Bus, GuidAt(require("SEFX", effect).Require("SEFB").Data, 16));
        if (const auto* node = find("BEFX", effect); node && isSpatializer(*node) && isMixerBus(requireBus(position.Bus))) throw FormatError("A spatializer belongs on a bus of an event");
        take(bus, effect);
        place(position, effect);
    });
}
Guid DocumentEditor::SplitEffect(const Guid& bus, const Guid& effect) {
    Guid result{};
    Apply([&] {
        const auto form = formOf(effect);
        if (form != "BEFX" && form != "PEFX" && form != "SEFX") throw FormatError("Only effects and sends can be split");
        auto copy = require(form, effect);
        auto& properties = copy.Require("LIST", "PRPS");
        for (const auto& child : properties.Children) {
            if (child.Id != "PROP") continue;
            const PropertyFields fields(child.Data);
            if (!ReadGuidElements(child.Data, fields.Curves).empty() || !ReadGuidElements(child.Data, fields.Modulators).empty()) throw FormatError("The effect is automated and cannot be split");
        }
        properties = Document::MakeList("PRPS");
        result = newGuid("effect");
        auto& header = copy.Require(form == "BEFX" ? "BEFB" : form == "PEFX" ? "PEFB" : "SEFB");
        header.Data = bank.Store(WithGuid(header.Data, 0, result));
        insert(form, std::move(copy));
        auto chain = GetEffectChain(bus);
        bool found = false;
        for (auto* side : {&chain.BeforeFader, &chain.AfterFader}) for (auto& entry : *side) if (entry == effect) {
            entry = result;
            found = true;
        }
        if (!found) throw FormatError("The bus has no effect " + FormatGuid(effect));
        if (effectUsers(effect).size() < 2) throw FormatError("The bus has the effect for itself already");
        // It goes on listening to the same sidechains.
        if (auto* list = collection("SCFX")) for (auto& child : list->Children) {
            if (child.Id == "LCNT") continue;
            auto& record = sidechainRecord(child);
            const auto range = SidechainFields(record.Data).Compressors;
            const auto listed = ReadGuidElements(record.Data, range);
            if (std::find(listed.begin(), listed.end(), effect) != listed.end()) set(record, Replaced(record.Data, range, SortedGuids(record.Data, range, result)));
        }
        setChain(bus, chain);
    });
    return result;
}
void DocumentEditor::RemoveEffect(const Guid& bus, const Guid& effect) {
    Apply([&] {
        take(bus, effect);
        if (!effectUsers(effect).empty()) return;
        const auto form = formOf(effect);
        auto& node = require(form, effect);
        std::set<Guid> ids{effect};
        std::vector<Guid> compressors;
        if (form == "SCFX") {
            const auto& record = sidechainRecord(static_cast<const Node&>(node)).Data;
            const SidechainFields fields(record);
            if (!ReadGuidElements(record, fields.Followers).empty()) throw FormatError("A modulator follows the sidechain; remove it first");
            compressors = ReadGuidElements(record, fields.Compressors);
        }
        std::set<Guid> mappings;
        if (node.IsList()) {
            collectProperties(node, ids);
            for (const auto& child : node.Require("LIST", "PRPS").Children) if (child.Id == "PROP") mappings.insert(GuidAt(child.Data, PropertyFields::Mapping));
        }
        dropControllers(ids);
        for (const auto& id : ids) unlinkSidechains(id);
        if (const auto other = user(ids)) throw FormatError("Effect " + FormatGuid(effect) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
        erase(ids);
        for (const auto& compressor : compressors) linkCompressor(compressor);
        dropMappings(mappings);
    });
}
void DocumentEditor::SetEffect(const Guid& effect, const EffectChanges& changes) {
    Apply([&] {
        const auto form = formOf(effect);
        if (form != "BEFX" && form != "PEFX" && form != "SEFX") throw FormatError(form == "SCFX" ? "A sidechain has no bypass or parameters" : "The bank has no effect " + FormatGuid(effect));
        auto& node = require(form, effect);
        if (changes.Bypassed) {
            // The last byte of each of the three headers.
            auto& header = node.Require(form == "BEFX" ? "BEFB" : form == "PEFX" ? "PEFB" : "SEFB");
            auto record = std::string(header.Data);
            record.back() = *changes.Bypassed ? '\1' : '\0';
            set(header, std::move(record));
        }
        if (changes.Parameters.empty()) return;
        if (form == "PEFX") throw FormatError("The parameters of a plugin effect are not known");
        if (form == "SEFX") throw FormatError("A send has a level but no parameters");
        const auto* info = FindEffect(effectType(node));
        if (!info) throw FormatError("The parameters of effect type " + std::to_string(effectType(node)) + " are not known");
        auto& parameters = node.Require("PMEF");
        auto record = std::string(parameters.Data);
        changeParameters(record, *info, changes.Parameters);
        if (info->Type != pannerType) return set(parameters, std::move(record));
        const auto users = effectUsers(effect);
        std::vector<bool> before;
        for (const auto& bus : users) before.push_back(soundsSpatial(bus));
        set(parameters, std::move(record));
        for (std::size_t index = 0; index < users.size(); ++index) {
            setChain(users[index], GetEffectChain(users[index]));
            refreshSpatial(users[index], before[index]);
        }
    });
}
std::vector<EffectParameterValue> DocumentEditor::GetEffectParameters(const Guid& effect) const {
    const auto& node = require("BEFX", effect);
    const auto& bytes = node.Require("PMEF").Data;
    const auto* info = FindEffect(effectType(node));
    std::vector<EffectParameterValue> result;
    const auto parameters = readParameters(bytes);
    for (std::size_t index = 0; index < parameters.size(); ++index) {
        const auto& parameter = parameters[index];
        if (parameter.Kind == ParameterKind::Data) continue;
        const bool known = info && index < info->Parameters.size() && !info->Parameters[index].Name.empty();
        const auto value = parameter.Kind == ParameterKind::Float ? FloatAt(bytes, parameter.Position)
            : parameter.Kind == ParameterKind::Integer ? static_cast<float>(static_cast<std::int32_t>(UnsignedAt(bytes, parameter.Position))) : static_cast<float>(bytes[parameter.Position]);
        result.push_back({known ? info->Parameters[index].Name : std::to_string(index), value});
    }
    return result;
}

// Refuses a send whose sound would come back to it. A return below the sending
// bus itself is a feedback loop that FMOD allows, one mix block late.
void DocumentEditor::checkSend(const Guid& bus, const Guid& target) const {
    if (!find("RBSS", target)) {
        if (GetPath(target).empty()) throw FormatError("Unknown return bus: " + FormatGuid(target));
        for (const auto* form : {"GBSS", "MBSS", "IBSS"}) if (find(form, target)) throw FormatError("A send feeds a return bus, not a " + std::string(form) + " entry");
        return; // It goes on in another bank.
    }
    std::set<Guid> seen;
    std::vector<Guid> pending{target};
    while (!pending.empty()) {
        const auto next = pending.back();
        pending.pop_back();
        if (next == bus) throw FormatError("The send would feed itself");
        if (!seen.insert(next).second) continue;
        const Node* node = nullptr;
        for (const auto* form : {"GBSS", "RBSS", "MBSS"}) if (!node) node = find(form, next);
        if (!node) continue;
        const auto parent = GuidAt(node->Require(node->Form.substr(0, 2) + "SB").Data, 18);
        if (parent != Guid{} && !(next == target && parent == bus)) pending.push_back(parent);
        const auto chain = GetEffectChain(next);
        for (const auto* side : {&chain.BeforeFader, &chain.AfterFader}) for (const auto& effect : *side) {
            if (const auto* send = find("SEFX", effect)) pending.push_back(GuidAt(send->Require("SEFB").Data, 16));
        }
    }
}
Guid DocumentEditor::AddSend(const EffectPlace& position, const Guid& target, float decibels, std::optional<Guid> wanted) {
    Guid result{};
    Apply([&] {
        checkSend(position.Bus, target);
        result = newGuid("send", wanted);
        std::string record;
        AppendGuid(record, result);
        AppendGuid(record, target);
        AppendFloat(record, CheckedLevel(decibels));
        Append(record, 0, 1);
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("SEFB", std::move(record)));
        parts.push_back(Document::MakeList("PRPS"));
        insert("SEFX", Document::MakeList("SEFF", std::move(parts)));
        place(position, result);
    });
    return result;
}
void DocumentEditor::SetSend(const Guid& send, const SendChanges& changes) {
    Apply([&] {
        auto& record = require("SEFX", send).Require("SEFB");
        if (changes.Return) {
            for (const auto& bus : effectUsers(send)) checkSend(bus, *changes.Return);
            set(record, WithGuid(record.Data, 16, *changes.Return));
        }
        if (changes.LevelDecibels) set(record, WithFloat(record.Data, 32, CheckedLevel(*changes.LevelDecibels)));
    });
}

// A compressor says itself whether it listens to a sidechain.
void DocumentEditor::linkCompressor(const Guid& id) {
    auto* effect = find("BEFX", id);
    if (!effect) return;
    if (effectType(*effect) != compressorType) throw FormatError("Only compressors listen to a sidechain");
    bool listening = false;
    if (const auto* list = collection("SCFX")) for (const auto& child : list->Children) {
        if (child.Id == "LCNT") continue;
        const auto& record = sidechainRecord(child).Data;
        const auto ids = ReadGuidElements(record, SidechainFields(record).Compressors);
        listening = listening || std::find(ids.begin(), ids.end(), id) != ids.end();
    }
    auto& parameters = effect->Require("PMEF");
    const auto field = readParameters(parameters.Data).at(5);
    if (field.Kind != ParameterKind::Data) throw FormatError("Unexpected effect parameters");
    std::string value;
    AppendCompact(value, 4);
    Append(value, listening, 4);
    auto record = Replaced(parameters.Data, {field.Position, field.End}, value);
    record.back() = listening ? '\1' : '\0';
    set(parameters, std::move(record));
}
void DocumentEditor::unlinkSidechains(const Guid& id) {
    auto* list = collection("SCFX");
    if (!list) return;
    for (auto& child : list->Children) {
        if (child.Id == "LCNT") continue;
        auto& record = sidechainRecord(child);
        const SidechainFields fields(record.Data);
        // The later range first, so that the earlier one stays where it is.
        auto value = Replaced(record.Data, fields.Followers, without(record.Data, fields.Followers, id));
        value = Replaced(value, fields.Compressors, without(record.Data, fields.Compressors, id));
        set(record, std::move(value));
    }
}
// FMOD connects a sidechain within the mixer or within one event, not across.
void DocumentEditor::checkSidechain(const Guid& sidechain, const Guid& listener) const {
    const auto users = effectUsers(sidechain);
    if (users.empty()) throw FormatError("No bus has the sidechain " + FormatGuid(sidechain));
    const bool mixer = isMixerBus(requireBus(users.front()));
    const auto event = mixer ? std::nullopt : eventOf(users.front());
    if (mixer ? !isMixerObject(listener) : !event || !owned(*event).count(listener)) throw FormatError("A sidechain is heard within the mixer or within its own event only");
}
void DocumentEditor::followSidechain(const Guid& sidechain, const Guid& modulator) {
    auto& record = sidechainRecord(require("SCFX", sidechain));
    const auto range = SidechainFields(record.Data).Followers;
    set(record, Replaced(record.Data, range, SortedGuids(record.Data, range, modulator)));
}
Guid DocumentEditor::AddSidechain(const EffectPlace& position, const SidechainChanges& changes, std::optional<Guid> wanted) {
    Guid result{};
    Apply([&] {
        result = newGuid("sidechain", wanted);
        std::string record;
        AppendGuid(record, result);
        Append(record, 1, 1);
        record += GuidElements({}) + GuidElements({});
        if (Studio::Format{version}.HasSidechainLevel()) {
            AppendFloat(record, 0);
            std::vector<Node> parts;
            parts.push_back(bank.MakeLeaf("SCEF", std::move(record)));
            parts.push_back(Document::MakeList("PRPS"));
            insert("SCFX", Document::MakeList("SCFF", std::move(parts)));
        } else insert("SCFX", bank.MakeLeaf("SCEF", std::move(record)));
        place(position, result);
        SetSidechain(result, changes);
    });
    return result;
}
void DocumentEditor::SetSidechain(const Guid& sidechain, const SidechainChanges& changes) {
    Apply([&] {
        auto& record = sidechainRecord(require("SCFX", sidechain));
        if (changes.LevelDecibels) {
            if (!Studio::Format{version}.HasSidechainLevel()) throw FormatError("Sidechains have no level before FEV 136");
            set(record, WithFloat(record.Data, record.Data.size() - 4, CheckedLevel(*changes.LevelDecibels)));
        }
        if (!changes.Compressors) return;
        const auto range = SidechainFields(record.Data).Compressors;
        auto affected = ReadGuidElements(record.Data, range);
        auto wanted = *changes.Compressors;
        std::sort(wanted.begin(), wanted.end());
        if (std::adjacent_find(wanted.begin(), wanted.end()) != wanted.end()) throw FormatError("A compressor is listed twice");
        for (const auto& id : wanted) {
            if (effectType(require("BEFX", id)) != compressorType) throw FormatError("Only compressors listen to a sidechain");
            if (std::find(affected.begin(), affected.end(), id) == affected.end()) checkSidechain(sidechain, id);
        }
        set(record, Replaced(record.Data, range, GuidElements(wanted)));
        affected.insert(affected.end(), wanted.begin(), wanted.end());
        for (const auto& id : affected) linkCompressor(id);
    });
}
}
