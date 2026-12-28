#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <limits>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::size_t entrySize = 28;
struct SnapshotFields {
    static constexpr std::size_t Priority = 16;
    Range Entries;
    std::size_t Blending{};
    std::size_t Intensity{};
    explicit SnapshotFields(std::string_view bytes) {
        Binary::Reader reader(bytes);
        reader.Read(20);
        Entries.Begin = reader.Position();
        reader.Elements(entrySize);
        Entries.End = reader.Position();
        Blending = reader.Position();
        Intensity = Blending + 5; // Past the way in which equal priorities mix.
    }
};
float checkedIntensity(float percent) {
    if (!(percent >= 0 && percent <= 100)) throw FormatError("The intensity goes from 0 to 100 percent");
    return percent;
}
}
Guid DocumentEditor::snapshotOf(const Guid& event) const {
    const auto id = GuidAt(require("EVTS", event).Require("EVTB").Data, EventFields::Snapshot);
    if (id == Guid{}) throw FormatError("The event is not a snapshot: " + FormatGuid(event));
    require("SNAS", id);
    return id;
}
// Snapshots change the mixer of the project, not what an event has of its own.
bool DocumentEditor::isMixerObject(const Guid& id) const {
    const auto form = formOf(id);
    if (form == "GBSS" || form == "MBSS" || form == "RBSS") return isMixerBus(requireBus(id));
    if (form == "BEFX" || form == "SEFX") {
        const auto users = effectUsers(id);
        return std::any_of(users.begin(), users.end(), [&](const auto& bus) { return isMixerBus(requireBus(bus)); });
    }
    return form == "VCAS";
}
bool DocumentEditor::inSnapshot(const Guid& target, std::uint32_t property) const {
    const auto* list = collection("SNAS");
    if (!list) return false;
    return std::any_of(list->Children.begin(), list->Children.end(), [&](const auto& child) {
        if (!child.IsList()) return false;
        const auto& record = child.Require("SNAB").Data;
        const auto entries = ReadElements(record, SnapshotFields(record).Entries);
        return std::any_of(entries.begin(), entries.end(), [&](const auto entry) { return GuidAt(entry, 4) == target && UnsignedAt(entry, 20) == property; });
    });
}
Guid DocumentEditor::AddSnapshot(const std::string& path, const SnapshotChanges& changes, std::optional<Guid> wanted) {
    Guid result{};
    Apply([&] {
        result = newGuid(path, wanted);
        const auto snapshot = newGuid(path, Combined(result, SnapshotIdentity));
        const auto master = newGuid(path, Combined(result, SnapshotBusIdentity));
        const auto timeline = newGuid(path);
        // A new one stands above the others.
        std::int32_t priority = 0;
        if (const auto* list = collection("SNAS")) for (const auto& child : list->Children) if (child.IsList()) {
            const auto other = static_cast<std::int32_t>(UnsignedAt(child.Require("SNAB").Data, SnapshotFields::Priority));
            if (other < std::numeric_limits<std::int32_t>::max()) priority = std::max(priority, other + 1);
        }
        std::string record;
        AppendGuid(record, snapshot);
        Append(record, static_cast<std::uint32_t>(priority), 4);
        record += FixedElements({}, entrySize);
        Append(record, 0, 1); // Overrides.
        Append(record, 3, 4); // Snapshots of one priority meet halfway.
        AppendFloat(record, 100);
        std::vector<Node> parts;
        parts.push_back(bank.MakeLeaf("SNAB", std::move(record)));
        parts.push_back(Document::MakeList("PRPS"));
        insert("SNAS", Document::MakeList("SNAP", std::move(parts)));

        auto bus = BusNode(bank, "MBUS", master, {}, 2, false);
        auto& values = bus.Require("BUS ");
        values.Data = bank.Store(WithUnsigned(values.Data, BusFields(values.Data, version).Stealing, 0));
        insert("MBSS", std::move(bus));
        insertTimeline(timeline);
        insertEvent(result, snapshot, timeline, {}, master, Studio::Format{version}.HasPorts() ? 0x1443 : 0x43, 0, 0);
        SetSnapshot(result, changes);
        SetPath(result, path);
    });
    return result;
}
void DocumentEditor::SetSnapshot(const Guid& event, const SnapshotChanges& changes) {
    Apply([&] {
        auto& node = require("SNAS", snapshotOf(event)).Require("SNAB");
        auto record = std::string(node.Data);
        const SnapshotFields fields(record);
        if (changes.Priority) record = WithUnsigned(record, SnapshotFields::Priority, static_cast<std::uint32_t>(*changes.Priority));
        if (changes.Blending) record[fields.Blending] = *changes.Blending ? '\1' : '\0';
        if (changes.IntensityPercent) record = WithFloat(record, fields.Intensity, checkedIntensity(*changes.IntensityPercent));
        set(node, std::move(record));
    });
}
std::vector<SnapshotEntry> DocumentEditor::GetSnapshotEntries(const Guid& event) const { return snapshotEntries(require("SNAS", snapshotOf(event))); }
std::vector<SnapshotEntry> DocumentEditor::snapshotEntries(const Node& snapshot) const {
    const auto& record = snapshot.Require("SNAB").Data;
    std::vector<SnapshotEntry> result;
    for (const auto entry : ReadElements(record, SnapshotFields(record).Entries)) result.push_back({GuidAt(entry, 4), UnsignedAt(entry, 20), FloatAt(entry, 24)});
    return result;
}
void DocumentEditor::SetSnapshotEntry(const Guid& event, const SnapshotEntry& entry) {
    Apply([&] {
        auto& node = require("SNAS", snapshotOf(event)).Require("SNAB");
        const auto range = SnapshotFields(node.Data).Entries;
        auto entries = CopyElements(node.Data, range);
        const auto known = std::find_if(entries.begin(), entries.end(), [&](const auto& other) { return GuidAt(other, 4) == entry.Target && UnsignedAt(other, 20) == entry.Property; });
        if (formOf(entry.Target).empty()) {
            if (known == entries.end()) throw FormatError("The target of the snapshot is in another bank: " + FormatGuid(entry.Target));
            if (!std::isfinite(entry.Value)) throw FormatError("Nonfinite snapshot value");
        } else {
            if (!isMixerObject(entry.Target)) throw FormatError("A snapshot changes buses, VCAs, effects and sends of the mixer, not " + FormatGuid(entry.Target));
            const auto setup = propertyOf(entry.Target, entry.Property);
            if (!(entry.Value >= setup.Points.front().Output && entry.Value <= setup.Points.back().Output)) {
                throw FormatError("The value goes from " + std::to_string(setup.Points.front().Output) + " to " + std::to_string(setup.Points.back().Output));
            }
            requireProperty(entry.Target, entry.Property);
        }
        if (known != entries.end()) *known = WithFloat(*known, 24, entry.Value);
        else {
            const auto key = SnapshotKey(entry.Target, entry.Property);
            // Lower numbers are the snapshot's own properties.
            if (key < EffectProperties || std::any_of(entries.begin(), entries.end(), [&](const auto& other) { return UnsignedAt(other, 0) == key; })) {
                throw FormatError("The snapshot cannot tell this property from another one");
            }
            std::string added;
            Append(added, key, 4);
            AppendGuid(added, entry.Target);
            Append(added, entry.Property, 4);
            AppendFloat(added, entry.Value);
            const auto place = std::upper_bound(entries.begin(), entries.end(), added, [](const auto& a, const auto& b) {
                const auto order = std::memcmp(a.data() + 4, b.data() + 4, 16);
                return order < 0 || (!order && UnsignedAt(a, 20) < UnsignedAt(b, 20));
            });
            entries.insert(place, std::move(added));
        }
        auto& record = require("SNAS", snapshotOf(event)).Require("SNAB");
        set(record, Replaced(record.Data, range, FixedElements(entries, entrySize)));
    });
}
void DocumentEditor::RemoveSnapshotEntry(const Guid& event, const Guid& target, std::uint32_t property) {
    Apply([&] {
        auto& snapshot = require("SNAS", snapshotOf(event));
        const auto key = SnapshotKey(target, property);
        for (const auto& child : snapshot.Require("LIST", "PRPS").Children) {
            if (child.Id == "PROP" && UnsignedAt(child.Data, 0) == key) throw FormatError("The entry is automated or modulated; remove that first");
        }
        auto& node = snapshot.Require("SNAB");
        const auto range = SnapshotFields(node.Data).Entries;
        auto entries = CopyElements(node.Data, range);
        const auto found = std::find_if(entries.begin(), entries.end(), [&](const auto& entry) { return GuidAt(entry, 4) == target && UnsignedAt(entry, 20) == property; });
        if (found == entries.end()) throw FormatError("The snapshot does not change this property");
        entries.erase(found);
        set(node, Replaced(node.Data, range, FixedElements(entries, entrySize)));
        releaseProperty(target, property);
    });
}
}
