#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <cmath>
#include <set>
#include <string>
#include <utility>
#include <vector>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t pannerType = 27;
constexpr std::uint32_t attenuationIndex = 11, minimumIndex = 12, maximumIndex = 13, spatialBlendIndex = 17, overrideIndex = 23;
std::size_t parameterAt(std::string_view bytes, std::uint32_t wanted) {
    Binary::Reader reader(bytes);
    if (wanted >= reader.Unsigned(4)) throw FormatError("Effect parameter out of range");
    for (std::uint32_t position = 0;; ++position) {
        const auto type = reader.Unsigned(4);
        if (position == wanted) return reader.Position();
        if (type == 3) reader.Read(reader.Compact());
        else reader.Read(type == 2 ? 1 : 4);
    }
}
// The panner that FMOD Studio puts into a new 3D event.
std::string pannerParameters(bool ownRange) {
    std::string result;
    const auto number = [&](float value) { Append(result, 0, 4); AppendFloat(result, value); };
    const auto whole = [&](std::uint32_t value) { Append(result, 1, 4); Append(result, value, 4); };
    const auto data = [&] { Append(result, 3, 4); AppendCompact(result, 0); };
    Append(result, ownRange ? 22 : 24, 4);
    whole(2); // Surround.
    number(0); // Balance.
    number(0); // Direction and extent.
    number(360);
    number(0);
    number(0); // Level of the low frequencies.
    whole(1); // Discrete stereo, its separation and axis.
    number(60);
    number(0);
    whole(0xfff); // All speakers.
    data(); // The position, which comes at runtime.
    whole(1); // Linear attenuation, from 1 to 20.
    number(1);
    number(20);
    whole(0); // Automatic extent.
    number(0);
    number(0);
    number(1); // Follows the position in full.
    whole(0);
    data();
    whole(3); // Out in stereo.
    number(0); // Height.
    if (!ownRange) {
        data(); // The range of the event, which comes at runtime.
        Append(result, 2, 4); // It counts.
        Append(result, 0, 1);
    }
    Append(result, 0, 1); // No sidechain.
    return result;
}
}
const Document::Node* DocumentEditor::spatializer(const Guid& event) const {
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    auto buses = ReadGuidElements(body, EventFields(body, version).Groups);
    buses.push_back(GuidAt(body, EventFields::MasterBus));
    for (auto id = buses.rbegin(); id != buses.rend(); ++id) {
        const auto* bus = find("MBSS", *id);
        if (!bus) bus = find("GBSS", *id);
        if (!bus) continue;
        const auto& values = bus->Require("BUS ").Data;
        const BusFields fields(values, version);
        for (const auto& range : {fields.PostEffects, fields.PreEffects}) for (const auto& effect : ReadGuidElements(values, range)) {
            const auto* node = find("BEFX", effect);
            if (!node || UnsignedAt(node->Require("BEFB").Data, 16) != pannerType) continue;
            const auto& parameters = node->Require("PMEF").Data;
            if (FloatAt(parameters, parameterAt(parameters, spatialBlendIndex)) != 0) return node;
        }
    }
    return nullptr;
}
Document::Node* DocumentEditor::spatializer(const Guid& event) {
    return const_cast<Node*>(static_cast<const DocumentEditor&>(*this).spatializer(event));
}
// This gives the flag of all but one of the events in three games.
bool DocumentEditor::isSpatial(const Guid& event) const {
    if (spatializer(event)) return true;
    auto instruments = eventInstruments(event);
    for (std::size_t index = 0; index < instruments.size(); ++index) {
        const auto* node = findInstrument(instruments[index]);
        if (!node) continue;
        if (const auto* playlist = node->Find("PLST")) for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) {
            instruments.push_back(GuidAt(entry, 0));
        }
        if (node->Form != "EVIT") continue;
        const auto* nested = find("EVTS", GuidAt(node->Require("EVIB").Data, 16));
        if (!nested) continue;
        const auto& body = nested->Require("EVTB").Data;
        if (UnsignedAt(body, EventFields(body, version).Flags) & 0x20u) return true;
    }
    return false;
}
void DocumentEditor::clearSpatial(const Guid& event) {
    if (isSpatial(event)) return;
    auto& body = require("EVTS", event).Require("EVTB");
    const auto position = EventFields(body.Data, version).Flags;
    const auto flags = UnsignedAt(body.Data, position);
    if (!(flags & 0x20u)) return;
    set(body, WithUnsigned(body.Data, position, flags & ~0x20u));
    // Events that play this one may have been 3D through it alone.
    std::vector<Guid> users;
    for (const auto& child : requireCollection("EVTS").Children) {
        if (child.Id == "LCNT") continue;
        const auto id = identity(child);
        const auto instruments = eventInstruments(id);
        if (id != event && std::any_of(instruments.begin(), instruments.end(), [&](const auto& instrument) { return contains(instrument, event); })) users.push_back(id);
    }
    for (const auto& id : users) clearSpatial(id);
}
// The channel layout in which an event leaves its master track.
void DocumentEditor::setEventLayout(const Guid& event, std::uint32_t layout) {
    const auto body = std::string(require("EVTS", event).Require("EVTB").Data);
    auto& routing = require("MBSS", GuidAt(body, EventFields::MasterBus)).Require("MBSB");
    const auto previous = UnsignedAt(routing.Data, 34);
    set(routing, WithUnsigned(routing.Data, 34, layout));
    auto* input = find("IBSS", GuidAt(body, EventFields::InputBus));
    if (!input) return;
    // An input bus follows its event unless it has a layout of its own.
    auto& header = input->Require("IBSB");
    if (UnsignedAt(header.Data, 34) != previous) return;
    set(header, WithUnsigned(header.Data, 34, layout));
    auto& values = input->Require("BUS ");
    set(values, WithUnsigned(values.Data, Studio::Format{version}.HasPorts() ? 4 : 1, layout));
}
void DocumentEditor::AddSpatializer(const Guid& event, const SpatializerChanges& changes) {
    if (spatializer(event)) throw FormatError("The event has a spatializer");
    Apply([&] {
        const bool ownRange = !Studio::Format{version}.HasEventDistances();
        const auto id = newGuid("spatializer");
        std::string header;
        AppendGuid(header, id);
        Append(header, pannerType, 4);
        Append(header, 0, 1); // Not bypassed.
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("BEFB", std::move(header)));
        parts.push_back(bank.MakeLeaf("PMEF", pannerParameters(ownRange)));
        parts.push_back(Document::MakeList("PRPS"));
        insert("BEFX", Document::MakeList("BEFF", std::move(parts)));
        const auto body = std::string(require("EVTS", event).Require("EVTB").Data);
        auto& master = require("MBSS", GuidAt(body, EventFields::MasterBus));
        auto& values = master.Require("BUS ");
        const BusFields fields(values.Data, version);
        const auto append = [&](const Range& range, const std::string& entry) {
            auto entries = CopyElements(values.Data, range);
            entries.push_back(entry);
            return FixedElements(entries, entry.size());
        };
        std::string effect, layout;
        AppendGuid(effect, id);
        Append(layout, UnsignedAt(master.Require("MBSB").Data, 34), 4); // What the last effect gives out.
        // The later range first, so that the earlier one stays where it is.
        auto record = Replaced(values.Data, fields.PostLayouts, append(fields.PostLayouts, layout));
        record = Replaced(record, fields.PostEffects, append(fields.PostEffects, effect));
        set(values, std::move(record));
        setEventLayout(event, 3); // The panner gives out stereo.
        SetSpatializer(event, changes);
        refresh(event);
        refreshUsers(event);
    });
}
void DocumentEditor::SetSpatializer(const Guid& event, const SpatializerChanges& changes) {
    auto* node = spatializer(event);
    if (!node) throw FormatError("The event has no spatializer");
    auto& parameters = node->Require("PMEF");
    auto record = std::string(parameters.Data);
    if (changes.Attenuation) {
        if (*changes.Attenuation < Audio::Rolloff::LinearSquared || *changes.Attenuation >= Audio::Rolloff::Custom) throw FormatError("Attenuation without a law of its own");
        record = WithUnsigned(record, parameterAt(record, attenuationIndex), static_cast<std::uint32_t>(*changes.Attenuation));
    }
    // From FEV 137 on the panner follows the range of its event unless it
    // overrides it. It keeps a copy even then.
    auto& body = require("EVTS", event).Require("EVTB");
    const auto distances = EventFields(body.Data, version).Distances;
    const bool follows = distances && !record[parameterAt(record, overrideIndex)];
    auto minimum = follows ? FloatAt(body.Data, *distances) : FloatAt(record, parameterAt(record, minimumIndex));
    auto maximum = follows ? FloatAt(body.Data, *distances + 4) : FloatAt(record, parameterAt(record, maximumIndex));
    minimum = changes.MinimumDistance.value_or(minimum);
    maximum = changes.MaximumDistance.value_or(maximum);
    if (!std::isfinite(minimum) || !std::isfinite(maximum) || minimum < 0) throw FormatError("Invalid attenuation range");
    if (minimum > maximum) throw FormatError("Reversed attenuation range");
    if (changes.MinimumDistance || changes.MaximumDistance) {
        record = WithFloat(record, parameterAt(record, minimumIndex), minimum);
        record = WithFloat(record, parameterAt(record, maximumIndex), maximum);
        if (follows) set(body, WithFloat(WithFloat(body.Data, *distances, minimum), *distances + 4, maximum));
    }
    set(parameters, std::move(record));
}
void DocumentEditor::RemoveSpatializer(const Guid& event) {
    const auto* node = spatializer(event);
    if (!node) throw FormatError("The event has no spatializer");
    const auto id = identity(*node);
    std::set<Guid> gone{id};
    collectProperties(*node, gone);
    for (const auto* form : {"MBSS", "GBSS"}) if (auto* list = collection(form)) for (auto& child : list->Children) {
        if (!child.IsList()) continue;
        auto& values = child.Require("BUS ");
        for (const bool post : {true, false}) {
            const BusFields fields(values.Data, version);
            const auto effectsAt = post ? fields.PostEffects : fields.PreEffects;
            const auto layoutsAt = post ? fields.PostLayouts : fields.PreLayouts;
            auto effects = ReadGuidElements(values.Data, effectsAt);
            const auto found = std::find(effects.begin(), effects.end(), id);
            if (found == effects.end()) continue;
            auto layouts = CopyElements(values.Data, layoutsAt);
            if (layouts.size() != effects.size()) throw FormatError("Effects and their layouts differ in count");
            const auto place = found - effects.begin();
            const auto layout = UnsignedAt(layouts[static_cast<std::size_t>(place)], 0);
            const bool last = child.Form == "MBUS" && (post || ReadGuidElements(values.Data, fields.PostEffects).empty()) && found + 1 == effects.end();
            layouts.erase(layouts.begin() + place);
            effects.erase(found);
            const auto record = Replaced(values.Data, layoutsAt, FixedElements(layouts, 4));
            set(values, Replaced(record, effectsAt, GuidElements(effects)));
            if (last) setEventLayout(event, layout);
        }
    }
    dropControllers(gone);
    erase(gone);
    clearSpatial(event);
    refresh(event);
}
}
