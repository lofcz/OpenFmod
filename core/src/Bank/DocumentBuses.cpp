#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <iterator>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::string_view busRoot = "bus:/";
constexpr std::string_view volumeControlRoot = "vca:/";
constexpr std::size_t headerParent = 18; // Within the header of a bus.
Document::Node& headerOf(Document::Node& bus) { return bus.Require(bus.Form.substr(0, 2) + "SB"); }
const Document::Node& headerOf(const Document::Node& bus) { return bus.Require(bus.Form.substr(0, 2) + "SB"); }
std::string joined(const std::string& parent, const std::string& name) { return parent == busRoot ? parent + name : parent + '/' + name; }
void checkName(const std::string& name) {
    if (name.empty() || name.find('/') != std::string::npos) throw FormatError("A bus or VCA needs a name without a slash");
}
// What a path has below another one, if it stands there: "/Voice" or nothing.
std::optional<std::string> below(const std::string& path, const std::string& parent) {
    if (path.size() < parent.size() || !SamePath(std::string_view(path).substr(0, parent.size()), parent)) return std::nullopt;
    if (path.size() > parent.size() && path[parent.size()] != '/') return std::nullopt;
    return path.substr(parent.size());
}
// Of a VCA: the buses it controls, and where its volume stands after them.
Range controlledBuses(std::string_view record) {
    Binary::Reader reader(record);
    reader.Read(16);
    Range result{reader.Position(), 0};
    reader.Elements();
    result.End = reader.Position();
    return result;
}
}
bool DocumentEditor::hasCatalog() const { return strings || !catalog.empty(); }
void DocumentEditor::movePaths(const std::string& from, const std::string& to) {
    if (from == to) return;
    std::vector<CatalogEntry*> moved;
    for (auto& entry : catalog) if (below(entry.Path, from)) moved.push_back(&entry);
    std::vector<std::string> paths;
    for (const auto* entry : moved) paths.push_back(to + *below(entry->Path, from));
    for (const auto& path : paths) if (std::any_of(catalog.begin(), catalog.end(), [&](const auto& entry) {
        return std::find(moved.begin(), moved.end(), &entry) == moved.end() && SamePath(entry.Path, path);
    })) throw FormatError("Path is already in use: " + path);
    for (std::size_t index = 0; index < moved.size(); ++index) moved[index]->Path = std::move(paths[index]);
    saveCatalog();
}
void DocumentEditor::reroute(const Guid& id, const Guid& parent) {
    auto& bus = requireBus(id);
    if (bus.Form == "MBUS") throw FormatError("A master bus has no parent");
    const auto event = isMixerBus(bus) ? std::nullopt : eventOf(id);
    if (event) {
        if (eventOf(parent) != event) throw FormatError("A track plays into another track or the master track of its event");
    } else if (!find("GBSS", parent) && !find("MBSS", parent) && !find("RBSS", parent)) {
        if (GetPath(parent).empty()) throw FormatError("Unknown bus: " + FormatGuid(parent));
    } else if (eventOf(parent)) throw FormatError("A bus of the mixer cannot play into an event");
    auto next = parent;
    for (std::size_t depth = 0; next != Guid{}; ++depth) {
        if (next == id || depth > 1024) throw FormatError("A bus cannot play into itself");
        const Node* node = nullptr;
        for (const auto* form : {"GBSS", "MBSS", "RBSS"}) if (!node) node = find(form, next);
        if (!node) break; // It goes on in another bank.
        next = GuidAt(headerOf(*node).Data, headerParent);
    }
    auto& header = headerOf(bus);
    set(header, WithGuid(header.Data, headerParent, parent));
    if (event || bus.Form == "IBUS") return;
    // The paths of the bus and of those below it follow.
    if (!hasCatalog()) throw FormatError("Paths live in the strings bank, which was not given");
    const auto path = GetPath(id);
    const auto place = GetPath(parent);
    if (!path.empty() && !place.empty()) movePaths(path, joined(place, path.substr(path.rfind('/') + 1)));
}
Guid DocumentEditor::AddBus(const BusSpec& spec) {
    Guid result{};
    Apply([&] {
        const auto& parent = requireBus(spec.Parent);
        const bool mixer = isMixerBus(parent);
        if (parent.Form == "IBUS" || parent.Form == "RBUS") throw FormatError("A bus plays into a group or a master bus");
        const auto& values = parent.Require("BUS ").Data;
        const auto layout = UnsignedAt(values, BusFields(values, version).PreEffects.Begin - 4);
        std::string path;
        if (mixer) {
            checkName(spec.Name);
            path = GetPath(spec.Parent);
            if (path.empty()) throw FormatError("Paths live in the strings bank, which was not given or does not name the parent bus");
            path = joined(path, spec.Name);
        } else {
            if (spec.Return) throw FormatError("Return buses belong to the mixer");
            if (!spec.Name.empty()) throw FormatError("The tracks of an event have no names in a bank");
        }
        result = newGuid(mixer ? "bus" : "track", spec.Id);
        const auto event = mixer ? std::nullopt : eventOf(spec.Parent);
        if (!mixer && !event) throw FormatError("The parent bus belongs to no event");
        insert(spec.Return ? "RBSS" : "GBSS", BusNode(bank, spec.Return ? "RBUS" : "GBUS", result, spec.Parent, layout, mixer));
        if (event) {
            auto& body = require("EVTS", *event).Require("EVTB");
            const auto range = EventFields(body.Data, version).Groups;
            set(body, Replaced(body.Data, range, SortedGuids(body.Data, range, result)));
        } else SetPath(result, path);
        for (const auto& child : spec.Children) reroute(find("EVTS", child) ? GuidAt(require("EVTS", child).Require("EVTB").Data, EventFields::InputBus) : child, result);
    });
    return result;
}
void DocumentEditor::RenameBus(const Guid& id, const std::string& name) {
    Apply([&] {
        const auto& bus = requireBus(id);
        checkName(name);
        if (!isMixerBus(bus) || bus.Form == "MBUS" || bus.Form == "IBUS") throw FormatError("Only groups and returns of the mixer have a name of their own");
        const auto path = GetPath(id);
        if (path.empty()) throw FormatError("No path names " + FormatGuid(id));
        movePaths(path, path.substr(0, path.rfind('/') + 1) + name);
    });
}
void DocumentEditor::RemoveBus(const Guid& id) {
    Apply([&] {
        const auto form = formOf(id);
        if (form != "GBSS" && form != "RBSS") throw FormatError("Only groups, returns and tracks can be removed");
        const auto path = GetPath(id);
        if (isMixerBus(requireBus(id))) {
            if (!hasCatalog()) throw FormatError("Paths live in the strings bank, which was not given");
            for (const auto& entry : catalog) if (entry.Id != id && !path.empty() && below(entry.Path, path)) throw FormatError("Bus " + path + " still has " + entry.Path + " below it");
        }
        const auto chain = GetEffectChain(id);
        for (const auto* side : {&chain.BeforeFader, &chain.AfterFader}) for (const auto& effect : *side) RemoveEffect(id, effect);
        if (const auto event = eventOf(id)) {
            auto& body = require("EVTS", *event).Require("EVTB");
            const auto range = EventFields(body.Data, version).Groups;
            auto tracks = ReadGuidElements(body.Data, range);
            tracks.erase(std::remove(tracks.begin(), tracks.end(), id), tracks.end());
            set(body, Replaced(body.Data, range, GuidElements(tracks)));
        }
        std::set<Guid> ids{id};
        std::set<Guid> mappings;
        const auto& bus = require(form, id);
        collectProperties(bus, ids);
        for (const auto& child : bus.Require("LIST", "PRPS").Children) if (child.Id == "PROP") mappings.insert(GuidAt(child.Data, PropertyFields::Mapping));
        dropControllers(ids);
        if (const auto other = user(ids)) throw FormatError("Bus " + (path.empty() ? FormatGuid(id) : path) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
        erase(ids);
        removeHashes(ids);
        dropMappings(mappings);
        if (!path.empty()) RemovePath(id);
    });
}

Guid DocumentEditor::AddVolumeControl(const std::string& name, const VolumeControlChanges& changes, std::optional<Guid> wanted) {
    Guid result{};
    Apply([&] {
        checkName(name);
        result = newGuid("vca", wanted);
        std::string record;
        AppendGuid(record, result);
        record += GuidElements({});
        Append(record, 8, 2);
        AppendFloat(record, 0);
        AppendFloat(record, 0);
        record += GuidElements({});
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("VCAB", std::move(record)));
        parts.push_back(Document::MakeList("PRPS"));
        insert("VCAS", Document::MakeList("VCA ", std::move(parts)));
        SetPath(result, std::string(volumeControlRoot) + name);
        SetVolumeControl(result, changes);
    });
    return result;
}
void DocumentEditor::SetVolumeControl(const Guid& id, const VolumeControlChanges& changes) {
    Apply([&] {
        auto& record = require("VCAS", id).Require("VCAB");
        if (changes.VolumeDecibels) set(record, WithFloat(record.Data, controlledBuses(record.Data).End + 2, CheckedLevel(*changes.VolumeDecibels)));
        if (!changes.Buses) return;
        const auto range = controlledBuses(record.Data);
        auto wanted = *changes.Buses;
        std::sort(wanted.begin(), wanted.end());
        if (std::adjacent_find(wanted.begin(), wanted.end()) != wanted.end()) throw FormatError("A bus is listed twice");
        const auto controls = [&](const Guid& bus, bool controlled) {
            auto& node = requireBus(bus);
            if (!isMixerBus(node) || node.Form == "IBUS") throw FormatError("A VCA controls buses of the mixer");
            auto& values = node.Require("BUS ");
            const auto list = BusFields(values.Data, version).VolumeControls;
            auto ids = ReadGuidElements(values.Data, list);
            const auto place = std::find(ids.begin(), ids.end(), id);
            if (controlled == (place != ids.end())) return;
            if (controlled) ids.push_back(id);
            else ids.erase(place);
            set(values, Replaced(values.Data, list, GuidElements(ids)));
        };
        for (const auto& bus : ReadGuidElements(record.Data, range)) if (!std::binary_search(wanted.begin(), wanted.end(), bus)) controls(bus, false);
        for (const auto& bus : wanted) controls(bus, true);
        set(record, Replaced(record.Data, range, GuidElements(wanted)));
    });
}
void DocumentEditor::RemoveVolumeControl(const Guid& id) {
    Apply([&] {
        SetVolumeControl(id, {std::nullopt, std::vector<Guid>{}});
        if (const auto other = user({id})) throw FormatError("VCA " + FormatGuid(id) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
        erase({id});
        if (!GetPath(id).empty()) RemovePath(id);
    });
}
}
