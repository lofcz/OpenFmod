#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Modulation/Mapping.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::uint32_t unlimited = 0x7fffffff;
constexpr std::uint32_t pannerType = 27;
// How FMOD's own banks set up each property, and the mapping they share for it.
struct PropertySetup {
    std::uint16_t Resolution;
    std::uint16_t ValueType;
    Guid Mapping;
    std::vector<Studio::MappingPoint> Points;
};
const PropertySetup& setupOf(AutomatedProperty property, bool bus) {
    static const std::vector<Studio::MappingPoint> decibels{{-42, -80}, {-39, -60}, {-36, -50}, {-32, -40}, {-27, -30}, {-20, -20}, {-10, -10}, {0, 0}, {10, 10}};
    static const PropertySetup busVolume{2, 1, ParseGuid("d65ba128-a6f5-41d9-b6a1-a7c402f329ac"), decibels};
    static const PropertySetup busPitch{2, 0, ParseGuid("a3954632-d7fa-45dc-838b-a64a1b271789"), {{-1, -24}, {1, 24}}};
    static const PropertySetup volume{2, 1, ParseGuid("7400f0ce-d180-44f9-94a2-dbe1fe7dbaf4"), decibels};
    static const PropertySetup pitch{2, 0, ParseGuid("c18c2107-7bb9-4cdc-8453-19b881db2e14"), {{-1, -24}, {1, 24}}};
    static const PropertySetup fade{4, 0, ParseGuid("678d3693-0732-4013-83fc-6262aa4b587e"), {{0, 0}, {1, 1}}};
    static const PropertySetup offset{1, 0, ParseGuid("7f2a7f25-64d1-4e57-90f6-27cfc24462fe"), {{0, 0}, {1, 100}}};
    switch (property) {
        case AutomatedProperty::Volume: return bus ? busVolume : volume;
        case AutomatedProperty::Pitch: return bus ? busPitch : pitch;
        case AutomatedProperty::Fade: return fade;
        case AutomatedProperty::StartOffset: return offset;
    }
    throw FormatError("Unsupported automated property");
}
std::string encodeMapping(const PropertySetup& setup) {
    std::vector<std::string> entries;
    for (const auto& point : setup.Points) {
        std::string entry;
        AppendFloat(entry, point.Input);
        AppendFloat(entry, point.Output);
        entries.push_back(std::move(entry));
    }
    return FixedElements(entries, 8);
}
// Where the value of a parameter of an effect stands, after its type.
std::size_t effectParameter(std::string_view bytes, std::uint32_t wanted) {
    Binary::Reader reader(bytes);
    const auto count = reader.Unsigned(4);
    if (wanted >= count) throw FormatError("Effect parameter out of range");
    for (std::uint32_t position = 0;; ++position) {
        const auto type = reader.Unsigned(4);
        if (position == wanted) return reader.Position();
        if (type == 0 || type == 1) reader.Read(4);
        else if (type == 2) reader.Read(1);
        else if (type == 3) reader.Read(reader.Compact());
        else throw FormatError("Unsupported effect parameter type");
    }
}
float checked(float value, const char* name) {
    if (!std::isfinite(value)) throw FormatError(std::string("Nonfinite ") + name);
    return value;
}
}
Guid DocumentEditor::AddEvent(const EventSpec& spec) {
    if (spec.Output && *spec.Output != Guid{} && !find("GBSS", *spec.Output) && !find("MBSS", *spec.Output) && !find("RBSS", *spec.Output) && GetPath(*spec.Output).empty()) {
        throw FormatError("Unknown output bus: " + FormatGuid(*spec.Output));
    }
    const auto id = newGuid(spec.Path, spec.Id);
    const auto timeline = newGuid(spec.Path);
    const auto input = newGuid(spec.Path);
    const auto master = newGuid(spec.Path);
    // Public, and the bits that say which of the others are meant to be read.
    // The later two are known from FEV 142 alone.
    const std::uint32_t flags = Studio::Format{version}.HasPorts() ? 0x1441 : 0x41;

    std::string schedule;
    AppendGuid(schedule, timeline);
    schedule += FixedElements({}, 24) + FixedElements({}, 24) + VariableElements({}) + VariableElements({}) + FixedElements({}, 32);
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("TLNB", std::move(schedule)));
    parts.push_back(Document::MakeList("TRNS"));
    parts.push_back(bank.MakeLeaf("CTRO", GuidElements({})));
    insert("TLNS", Document::MakeList("TMLN", std::move(parts)));

    std::uint32_t layout = 0;
    if (spec.Instrument) for (const auto& choice : spec.Instrument->Waves) layout = std::max(layout, channelLayout(choice.Wave));
    insert("IBSS", BusNode(bank, "IBUS", input, spec.Output.value_or(Guid{}), 3, true));
    insert("MBSS", BusNode(bank, "MBUS", master, {}, layout ? layout : 3, false));

    std::string body;
    AppendGuid(body, id);
    AppendGuid(body, {}); // Snapshot.
    AppendGuid(body, timeline);
    AppendGuid(body, input);
    AppendGuid(body, master);
    Append(body, unlimited, 4);
    Append(body, 128, 4); // Medium priority.
    Append(body, 0, 1);
    Append(body, 0, 4);
    body += GuidElements({}); // Parameters.
    body += VariableElements({}); // User properties.
    body += VariableElements({});
    AppendFloat(body, 0); // Doppler.
    Append(body, 2, 4); // Steals the oldest.
    AppendFloat(body, 0); // Cooldown.
    Append(body, flags, 4);
    body += GuidElements({}); // Tracks.
    body += FixedElements({}, 8);
    body += GuidElements({});
    if (Studio::Format{version}.HasEventDistances()) {
        AppendFloat(body, 1);
        AppendFloat(body, 20);
    }
    std::vector<Node> event;
    event.push_back(bank.MakeLeaf("EVTB", std::move(body)));
    event.push_back(Document::MakeList("PRPS"));
    insert("EVTS", Document::MakeList("EVNT", std::move(event)));
    countEvents(1);
    SetEvent(id, spec.Settings);
    if (spec.Instrument) {
        auto instrument = *spec.Instrument;
        if (spec.Looped) instrument.Settings.LoopCount = -1;
        const auto added = AddInstrument(id, instrument);
        if (spec.Looped) AddLoopRegion(id, added);
    }
    refresh(id);
    if (!spec.Path.empty()) SetPath(id, spec.Path);
    return id;
}
void DocumentEditor::setPannerRange(const Guid& bus, std::optional<float> minimum, std::optional<float> maximum, bool always) {
    const auto& values = require("MBSS", bus).Require("BUS ").Data;
    const BusFields fields(values, version);
    bool found = false;
    for (const auto& range : {fields.PreEffects, fields.PostEffects}) for (const auto& id : ReadGuidElements(values, range)) {
        auto* effect = find("BEFX", id);
        if (!effect || UnsignedAt(effect->Require("BEFB").Data, 16) != pannerType) continue;
        auto& parameters = effect->Require("PMEF");
        found = true;
        if (!always && !parameters.Data[effectParameter(parameters.Data, 23)]) continue;
        auto record = std::string(parameters.Data);
        if (minimum) record = WithFloat(record, effectParameter(record, 12), *minimum);
        if (maximum) record = WithFloat(record, effectParameter(record, 13), *maximum);
        if (FloatAt(record, effectParameter(record, 12)) > FloatAt(record, effectParameter(record, 13))) throw FormatError("Reversed attenuation range");
        set(parameters, std::move(record));
    }
    if (always && !found) throw FormatError("The event has no panner to carry its distances");
}
void DocumentEditor::SetEvent(const Guid& id, const EventChanges& changes) {
    auto& node = require("EVTS", id).Require("EVTB");
    auto record = std::string(node.Data);
    const EventFields fields(record, version);
    if (changes.MaximumInstances) {
        if (!*changes.MaximumInstances) throw FormatError("An event needs at least one instance");
        record = WithUnsigned(record, EventFields::MaximumInstances, *changes.MaximumInstances);
    }
    if (changes.Priority) {
        if (*changes.Priority > 256) throw FormatError("Invalid event priority");
        record = WithUnsigned(record, EventFields::Priority, *changes.Priority);
    }
    if (changes.Stealing) {
        if (*changes.Stealing > 4) throw FormatError("Invalid event stealing mode");
        record = WithUnsigned(record, fields.Stealing, *changes.Stealing);
        record[EventFields::RejectNew] = *changes.Stealing == 0; // An older form of the same choice.
    }
    const auto positive = [](float value, const char* name) {
        if (!(checked(value, name) >= 0)) throw FormatError(std::string("Negative ") + name);
        return value;
    };
    if (changes.CooldownSeconds) record = WithFloat(record, fields.Cooldown, positive(*changes.CooldownSeconds, "cooldown"));
    if (changes.DopplerPercent) record = WithFloat(record, fields.Doppler, positive(*changes.DopplerPercent, "doppler scale"));
    if (changes.MinimumDistance) positive(*changes.MinimumDistance, "distance");
    if (changes.MaximumDistance) positive(*changes.MaximumDistance, "distance");
    if (fields.Distances) {
        if (changes.MinimumDistance) record = WithFloat(record, *fields.Distances, *changes.MinimumDistance);
        if (changes.MaximumDistance) record = WithFloat(record, *fields.Distances + 4, *changes.MaximumDistance);
        if (FloatAt(record, *fields.Distances) > FloatAt(record, *fields.Distances + 4)) throw FormatError("Reversed attenuation range");
    }
    const auto master = GuidAt(record, EventFields::MasterBus);
    set(node, std::move(record));
    // Before FEV 137 the panner holds the range; later it may override the event's.
    const bool alone = !Studio::Format{version}.HasEventDistances();
    if ((changes.MinimumDistance || changes.MaximumDistance) && (alone || find("MBSS", master))) {
        setPannerRange(master, changes.MinimumDistance, changes.MaximumDistance, alone);
    }
}
void DocumentEditor::SetEventOutput(const Guid& event, const Guid& bus) {
    if (bus != Guid{} && !find("GBSS", bus) && !find("MBSS", bus) && !find("RBSS", bus) && GetPath(bus).empty()) throw FormatError("Unknown output bus: " + FormatGuid(bus));
    auto& header = require("IBSS", GuidAt(require("EVTS", event).Require("EVTB").Data, EventFields::InputBus)).Require("IBSB");
    set(header, WithGuid(header.Data, 18, bus));
}
void DocumentEditor::SetBus(const Guid& id, const BusChanges& changes) {
    Node* bus = nullptr;
    for (const auto* form : {"GBSS", "MBSS", "RBSS", "IBSS"}) if (!bus) bus = find(form, id);
    if (!bus) throw FormatError("The bank has no bus " + FormatGuid(id));
    auto& values = bus->Require("BUS ");
    auto record = std::string(values.Data);
    const BusFields fields(record, version);
    if (changes.VolumeDecibels) record = WithFloat(record, fields.Volume, *changes.VolumeDecibels);
    if (changes.PitchSemitones) record = WithFloat(record, fields.Pitch, *changes.PitchSemitones);
    if (changes.MaximumInstances) {
        if (*changes.MaximumInstances < 1) throw FormatError("A bus needs at least one instance");
        record = WithUnsigned(record, fields.MaximumInstances, static_cast<std::uint32_t>(*changes.MaximumInstances));
    }
    if (changes.Stealing) {
        if (*changes.Stealing < 0 || *changes.Stealing > 4) throw FormatError("Invalid bus stealing mode");
        record = WithUnsigned(record, fields.Stealing, static_cast<std::uint32_t>(*changes.Stealing));
    }
    if (changes.Parent) {
        if (bus->Form == "MBUS") throw FormatError("A master bus has no parent");
        const auto headerOf = [](Node& node) -> Node& { return node.Require(node.Form.substr(0, 2) + "SB"); };
        auto parent = *changes.Parent;
        if (GetPath(parent).empty() && !find("GBSS", parent) && !find("MBSS", parent) && !find("RBSS", parent)) throw FormatError("Unknown bus: " + FormatGuid(parent));
        for (std::size_t depth = 0; parent != Guid{}; ++depth) {
            if (parent == id || depth > 1024) throw FormatError("A bus cannot play into itself");
            Node* next = nullptr;
            for (const auto* form : {"GBSS", "MBSS", "RBSS"}) if (!next) next = find(form, parent);
            if (!next) break; // It goes on in another bank.
            parent = GuidAt(headerOf(*next).Data, 18);
        }
        auto& header = headerOf(*bus);
        set(header, WithGuid(header.Data, 18, *changes.Parent));
    }
    set(values, std::move(record));
}

Guid DocumentEditor::layoutOf(const Guid& event, const Guid& parameter) const {
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    for (const auto& id : ReadGuidElements(body, EventFields(body, version).Layouts)) {
        const auto* layout = find("PMLS", id);
        if (layout && GuidAt(layout->Require("PMLB").Data, LayoutFields::Parameter) == parameter) return id;
    }
    throw FormatError("The event does not use parameter " + FormatGuid(parameter));
}
void DocumentEditor::addLayout(const Guid& event, const Guid& parameter) {
    const auto layout = newGuid("parameter layout", Combined(event, parameter));
    std::string record;
    AppendGuid(record, layout);
    AppendGuid(record, parameter);
    record += GuidElements({});
    Append(record, 0, 4);
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("PMLB", std::move(record)));
    parts.push_back(bank.MakeLeaf("CTRO", GuidElements({})));
    insert("PMLS", Document::MakeList("PMLO", std::move(parts)));
    auto& body = require("EVTS", event).Require("EVTB");
    const auto layouts = EventFields(body.Data, version).Layouts;
    const auto numbers = EventFields(body.Data, version).ParameterIds;
    const auto known = ReadGuidElements(body.Data, layouts);
    auto ids = CopyElements(body.Data, numbers);
    if (ids.size() != known.size()) throw FormatError("Event parameters and their numbers differ in count");
    // Both lists run in parallel.
    const auto place = std::upper_bound(known.begin(), known.end(), layout) - known.begin();
    ids.insert(ids.begin() + place, ParameterNumber(parameter));
    // The later range first, so that the earlier one stays where it is.
    set(body, Replaced(body.Data, numbers, FixedElements(ids, 8)));
    set(body, Replaced(body.Data, layouts, SortedGuids(body.Data, layouts, layout)));
}
Guid DocumentEditor::AddParameter(const Guid& event, const ParameterChanges& parameter) {
    if (!parameter.Name || parameter.Name->empty()) throw FormatError("A parameter needs a name");
    const auto& eventBody = require("EVTS", event).Require("EVTB").Data;
    for (const auto& id : ReadGuidElements(eventBody, EventFields(eventBody, version).Layouts)) if (const auto* layout = find("PMLS", id)) {
        const auto* other = find("PRMS", GuidAt(layout->Require("PMLB").Data, LayoutFields::Parameter));
        if (!other) continue;
        const auto& body = other->Require("PRMB").Data;
        const auto name = ParameterFields(body, version).Name;
        if (body.substr(name.Begin + 2, name.End - name.Begin - 2) == *parameter.Name) throw FormatError("The event has a parameter of that name: " + *parameter.Name);
    }
    const auto id = newGuid(*parameter.Name);
    std::string record;
    AppendGuid(record, id);
    Append(record, 0, 4); // Flags: local, continuous.
    Append(record, 0, 4); // Set by the game.
    AppendCompact(record, parameter.Name->size());
    record += *parameter.Name;
    AppendFloat(record, 0);
    AppendFloat(record, 1);
    AppendFloat(record, 0);
    AppendFloat(record, 0);
    if (Studio::Format{version}.HasParameterSeekSpeeds()) Append(record, 0, 8);
    if (Studio::Format{version}.HasParameterLabels()) record += VariableElements({});
    std::vector<Node> parts;
    parts.push_back(bank.MakeLeaf("PRMB", std::move(record)));
    parts.push_back(Document::MakeList("PRPS"));
    insert("PRMS", Document::MakeList("PARM", std::move(parts)));
    auto changes = parameter;
    if (!changes.Default) changes.Default = changes.Minimum.value_or(0);
    SetParameter(id, changes);
    addLayout(event, id);
    return id;
}
void DocumentEditor::AttachParameter(const Guid& event, const Guid& parameter) {
    require("PRMS", parameter);
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    for (const auto& id : ReadGuidElements(body, EventFields(body, version).Layouts)) {
        const auto* layout = find("PMLS", id);
        if (layout && GuidAt(layout->Require("PMLB").Data, LayoutFields::Parameter) == parameter) throw FormatError("The event uses the parameter already");
    }
    addLayout(event, parameter);
}
void DocumentEditor::RemoveParameter(const Guid& event, const Guid& parameter) {
    const auto id = layoutOf(event, parameter);
    const auto& controllers = require("PMLS", id).Require("CTRO").Data;
    for (const auto& controller : ReadGuidElements(controllers, {0, controllers.size()})) if (find("CTRS", controller)) RemoveAutomation(controller);
    std::vector<Guid> scheduled;
    const auto& schedule = timelineBody(event).Data;
    const TimelineFields ranges(schedule);
    for (const auto& range : {ranges.Triggered, ranges.TimeLocked}) for (const auto entry : ReadElements(schedule, range)) scheduled.push_back(GuidAt(entry, 0));
    const auto& sheet = require("PMLS", id).Require("PMLB").Data;
    for (const auto& instrument : ReadGuidElements(sheet, LayoutFields(sheet).Instruments)) {
        if (std::find(scheduled.begin(), scheduled.end(), instrument) == scheduled.end()) RemoveInstrument(event, instrument);
    }
    auto& body = require("EVTS", event).Require("EVTB");
    auto layouts = ReadGuidElements(body.Data, EventFields(body.Data, version).Layouts);
    const auto place = std::find(layouts.begin(), layouts.end(), id) - layouts.begin();
    layouts.erase(layouts.begin() + place);
    set(body, Replaced(body.Data, EventFields(body.Data, version).Layouts, GuidElements(layouts)));
    const auto range = EventFields(body.Data, version).ParameterIds;
    std::vector<std::string> ids;
    for (const auto entry : ReadElements(body.Data, range)) ids.emplace_back(entry);
    if (place < static_cast<std::ptrdiff_t>(ids.size())) {
        ids.erase(ids.begin() + place);
        set(body, Replaced(body.Data, range, FixedElements(ids, 8)));
    }
    erase({id});
    // Conditions of the event would silently read a parameter it lacks.
    std::string bytes;
    AppendGuid(bytes, parameter);
    const auto uses = [&](const auto& self, const Node& node) -> bool {
        if (!node.IsList()) return node.Data.find(bytes) != std::string_view::npos;
        return std::any_of(node.Children.begin(), node.Children.end(), [&](const auto& child) { return self(self, child); });
    };
    for (const auto& object : owned(event)) if (uses(uses, require(formOf(object), object))) {
        throw FormatError("Parameter " + FormatGuid(parameter) + " is still used by " + formOf(object) + " entry " + FormatGuid(object));
    }
    if (GetPath(parameter).empty() && !user({parameter})) erase({parameter});
    refresh(event);
}
void DocumentEditor::SetParameter(const Guid& id, const ParameterChanges& changes) {
    auto& node = require("PRMS", id).Require("PRMB");
    auto record = std::string(node.Data);
    if (changes.Name) {
        std::string name;
        AppendCompact(name, changes.Name->size());
        record = Replaced(record, ParameterFields(record, version).Name, name + *changes.Name);
    }
    const ParameterFields fields(record, version);
    if (changes.Minimum) record = WithFloat(record, fields.Minimum, *changes.Minimum);
    if (changes.Maximum) record = WithFloat(record, fields.Maximum, *changes.Maximum);
    if (changes.Default) record = WithFloat(record, fields.Default, *changes.Default);
    if (changes.SeekSpeed || changes.DescendingSeekSpeed) {
        if (!fields.SeekSpeeds) throw FormatError("Parameters have no seek speed in FEV " + std::to_string(version));
        if (changes.SeekSpeed) record = WithFloat(record, *fields.SeekSpeeds, *changes.SeekSpeed);
        if (changes.DescendingSeekSpeed) record = WithFloat(record, *fields.SeekSpeeds + 4, *changes.DescendingSeekSpeed);
    }
    if (changes.Labels) {
        if (!fields.Labels) throw FormatError("Parameters have no labels in FEV " + std::to_string(version));
        std::vector<std::string> labels;
        for (const auto& text : *changes.Labels) {
            std::string label;
            AppendCompact(label, text.size());
            labels.push_back(label + text);
        }
        record = Replaced(record, *fields.Labels, VariableElements(labels));
    }
    const auto minimum = FloatAt(record, fields.Minimum);
    const auto maximum = FloatAt(record, fields.Maximum);
    const auto initial = FloatAt(record, fields.Default);
    if (minimum > maximum) throw FormatError("Reversed parameter range");
    if (initial != std::numeric_limits<float>::max() && (initial < minimum || initial > maximum)) throw FormatError("Parameter default outside range");
    set(node, std::move(record));
}

Guid DocumentEditor::requireMapping(const Guid& target, AutomatedProperty property) {
    const auto& setup = setupOf(property, !findInstrument(target));
    const auto points = encodeMapping(setup);
    if (const auto* mapping = find("MPGS", setup.Mapping)) {
        if (mapping->Data.substr(16) != points) throw FormatError("The bank has another mapping " + FormatGuid(setup.Mapping));
        return setup.Mapping;
    }
    std::string record;
    AppendGuid(record, setup.Mapping);
    insert("MPGS", bank.MakeLeaf("MAP ", record + points));
    return setup.Mapping;
}
bool DocumentEditor::followsTimeline(const Guid& controller) const {
    for (const auto* form : {"TLNS", "PMLS"}) if (const auto* list = collection(form)) for (const auto& child : list->Children) {
        if (!child.IsList()) continue;
        const auto& controllers = child.Require("CTRO").Data;
        const auto ids = ReadGuidElements(controllers, {0, controllers.size()});
        if (std::find(ids.begin(), ids.end(), controller) != ids.end()) return std::string_view(form) == "TLNS";
    }
    throw FormatError("Neither a timeline nor a parameter drives controller " + FormatGuid(controller));
}
std::string DocumentEditor::encodeCurve(const Guid& curve, const Guid& controller, const std::vector<AutomationPoint>& points, bool timeline, AutomatedProperty property) const {
    if (points.empty()) throw FormatError("Automation needs a point");
    const auto& setup = setupOf(property, false); // Instruments and buses share the points.
    const Studio::Mapping mapping(setup.Mapping, setup.Points);
    std::vector<std::string> entries;
    float previous = 0;
    for (const auto& point : points) {
        if (!std::isfinite(point.Position) || (timeline && point.Position < 0) || (!entries.empty() && point.Position < previous)) throw FormatError("Invalid curve coordinate order");
        previous = point.Position;
        if (!(point.Value >= setup.Points.front().Output && point.Value <= setup.Points.back().Output)) throw FormatError("Automation value out of range");
        std::string entry;
        if (timeline) Append(entry, static_cast<std::uint32_t>(std::min(std::llround(static_cast<double>(point.Position)), 0xffffffffll)), 4);
        else AppendFloat(entry, point.Position);
        AppendFloat(entry, mapping.Inverse(point.Value));
        AppendFloat(entry, point.Tension);
        Append(entry, static_cast<std::uint32_t>(point.Type), 4);
        entries.push_back(std::move(entry));
    }
    std::string result;
    AppendGuid(result, curve);
    AppendGuid(result, controller);
    return result + FixedElements(entries, 16);
}
Guid DocumentEditor::AddAutomation(const Guid& event, const Guid& target, AutomatedProperty property, std::optional<Guid> parameter, const std::vector<AutomationPoint>& points) {
    if (!owned(event).count(target)) throw FormatError("The event does not own " + FormatGuid(target));
    const auto form = formOf(target);
    const bool bus = form == "GBSS" || form == "MBSS";
    if (!bus && !findInstrument(target)) throw FormatError("Only instruments and buses can be automated here, not a " + form + " entry");
    if (bus && property != AutomatedProperty::Volume && property != AutomatedProperty::Pitch) throw FormatError("A bus has no such property");
    const auto sheet = parameter ? layoutOf(event, *parameter) : identity(timelineOf(event));
    const auto controller = newGuid("controller");
    const auto curve = controller; // FMOD's own banks always give both one identity.
    auto curveRecord = encodeCurve(curve, controller, points, !parameter, property);
    const auto mapping = requireMapping(target, property);
    std::string record;
    AppendGuid(record, controller);
    AppendGuid(record, target);
    AppendGuid(record, curve);
    Append(record, static_cast<std::uint32_t>(property), 4);
    insert("CTRS", bank.MakeLeaf("CTRL", std::move(record)));
    insert("CRVS", bank.MakeLeaf("CURV", std::move(curveRecord)));
    auto& properties = require(form, target).Require("LIST", "PRPS");
    const auto entry = std::find_if(properties.Children.begin(), properties.Children.end(), [&](const auto& child) {
        return child.Id == "PROP" && UnsignedAt(child.Data, 0) == static_cast<std::uint32_t>(property);
    });
    if (entry != properties.Children.end()) {
        const PropertyFields fields(entry->Data);
        set(*entry, Replaced(entry->Data, fields.Curves, SortedGuids(entry->Data, fields.Curves, controller)));
    } else {
        const auto& setup = setupOf(property, bus);
        std::string value;
        Append(value, static_cast<std::uint32_t>(property), 4);
        Append(value, setup.Resolution, 2);
        Append(value, setup.ValueType, 2);
        AppendGuid(value, mapping);
        value += GuidElements({controller}) + GuidElements({});
        const auto place = std::find_if(properties.Children.begin(), properties.Children.end(), [&](const auto& child) {
            return child.Id == "PROP" && UnsignedAt(child.Data, 0) > static_cast<std::uint32_t>(property);
        });
        bank.Insert(properties, static_cast<std::size_t>(place - properties.Children.begin()), bank.MakeLeaf("PROP", std::move(value)));
    }
    auto& controllers = require(parameter ? "PMLS" : "TLNS", sheet).Require("CTRO");
    set(controllers, SortedGuids(controllers.Data, {0, controllers.Data.size()}, controller));
    return controller;
}
void DocumentEditor::SetAutomation(const Guid& id, const std::vector<AutomationPoint>& points) {
    const auto& controller = require("CTRS", id).Data;
    const auto curve = GuidAt(controller, 32);
    auto& record = require("CRVS", curve);
    const auto value = encodeCurve(curve, GuidAt(record.Data, 16), points, followsTimeline(id), static_cast<AutomatedProperty>(UnsignedAt(controller, 48)));
    set(record, value);
}
std::vector<AutomationPoint> DocumentEditor::GetAutomation(const Guid& id) const {
    const auto& controller = require("CTRS", id).Data;
    // Both owners share the points.
    const auto& setup = setupOf(static_cast<AutomatedProperty>(UnsignedAt(controller, 48)), false);
    const Studio::Mapping mapping(setup.Mapping, setup.Points);
    const bool timeline = followsTimeline(id);
    const auto& curve = require("CRVS", GuidAt(controller, 32)).Data;
    std::vector<AutomationPoint> result;
    for (const auto entry : ReadElements(curve, {32, curve.size()})) {
        AutomationPoint point;
        point.Position = timeline ? static_cast<float>(UnsignedAt(entry, 0)) : FloatAt(entry, 0);
        point.Value = mapping.Transform(FloatAt(entry, 4));
        point.Tension = FloatAt(entry, 8);
        point.Type = static_cast<Studio::Interpolation>(UnsignedAt(entry, 12));
        result.push_back(point);
    }
    return result;
}
void DocumentEditor::RemoveAutomation(const Guid& id) {
    const auto controller = std::string(require("CTRS", id).Data);
    const auto target = GuidAt(controller, 16);
    const auto form = formOf(target);
    if (!form.empty()) if (auto* properties = require(form, target).Find("LIST", "PRPS")) {
        for (std::size_t position = 0; position < properties->Children.size(); ++position) {
            auto& child = properties->Children[position];
            if (child.Id != "PROP") continue;
            const PropertyFields fields(child.Data);
            auto curves = ReadGuidElements(child.Data, fields.Curves);
            const auto found = std::find(curves.begin(), curves.end(), id);
            if (found == curves.end()) continue;
            curves.erase(found);
            if (curves.empty() && ReadGuidElements(child.Data, fields.Modulators).empty()) bank.Erase(*properties, position);
            else set(child, Replaced(child.Data, fields.Curves, GuidElements(curves)));
            break;
        }
    }
    const std::set<Guid> ids{id, GuidAt(controller, 32)};
    dropControllers(ids);
    if (const auto other = user(ids)) throw FormatError("Controller " + FormatGuid(id) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
    erase(ids);
}
}
