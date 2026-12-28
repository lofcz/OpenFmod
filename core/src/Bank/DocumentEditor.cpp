#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentRecord.hpp"
#include "DocumentShape.hpp"
#include "OpenFmod/Studio/Project/Format.hpp"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <unordered_map>
namespace OpenFmod::Bank {
using namespace Detail;
namespace {
constexpr std::array<std::string_view, 7> instrumentForms{"WAIS", "MUIS", "SPIS", "EVIS", "PRIS", "CMDS", "SLNS"};
constexpr std::array<std::pair<std::string_view, std::string_view>, 23> headers{{{"IBUS", "IBSB"}, {"GBUS", "GBSB"}, {"MBUS", "MBSB"},
    {"RBUS", "RBSB"}, {"BEFF", "BEFB"}, {"SEFF", "SEFB"}, {"SCFF", "SCEF"}, {"VCA ", "VCAB"}, {"EVNT", "EVTB"}, {"TMLN", "TLNB"},
    {"PMLO", "PMLB"}, {"PARM", "PRMB"}, {"WAIT", "WAIB"}, {"MUIT", "MUIB"}, {"SPIT", "SPIB"}, {"EVIT", "EVIB"}, {"PRIT", "PRIB"},
    {"CMDI", "CMDB"}, {"SLNI", "SLNB"}, {"SNAP", "SNAB"}, {"MODU", "MODB"}, {"PEFF", "PEFB"},
    {"PORT", "PRTB"}}};
std::size_t rank(std::string_view form) {
    return static_cast<std::size_t>(std::find(CollectionOrder.begin(), CollectionOrder.end(), form) - CollectionOrder.begin());
}
std::uint64_t firstHalf(const char* bytes) {
    std::uint64_t result{};
    std::memcpy(&result, bytes, sizeof(result));
    return result;
}
// Finds identities at any place in a record, so that references in fields
// nobody knows are found as well.
class IdentitySearch {
public:
    explicit IdentitySearch(const std::set<Guid>& ids) {
        for (const auto& id : ids) {
            // A mostly empty identity would turn up between unrelated fields.
            if (std::count(id.begin(), id.end(), 0) > 8) throw FormatError("Identity is too plain to trace: " + FormatGuid(id));
            entries.emplace(firstHalf(reinterpret_cast<const char*>(id.data())), id);
        }
    }
    const Guid* At(std::string_view bytes, std::size_t position) const {
        const auto [begin, end] = entries.equal_range(firstHalf(bytes.data() + position));
        for (auto entry = begin; entry != end; ++entry) if (!std::memcmp(bytes.data() + position, entry->second.data(), 16)) return &entry->second;
        return nullptr;
    }
    bool Occurs(const Document::Node& node) const {
        if (node.IsList()) return std::any_of(node.Children.begin(), node.Children.end(), [&](const auto& child) { return Occurs(child); });
        for (std::size_t position = 0; position + 16 <= node.Data.size(); ++position) if (At(node.Data, position)) return true;
        return false;
    }
private:
    std::unordered_multimap<std::uint64_t, Guid> entries;
};
// Puts the sets within a record back in order after its identities changed.
void order(Document& bank, Document::Node& node, std::uint32_t version) {
    for (auto& child : node.Children) order(bank, child, version);
    auto record = std::string(node.Data);
    const auto sort = [&](const Range& range) {
        auto entries = CopyElements(record, range);
        if (entries.size() < 2) return;
        SortById(entries);
        record = Replaced(record, range, FixedElements(entries, entries.front().size()));
    };
    if (node.Id == "CTRO") sort({0, record.size()});
    else if (node.Id == "TLNB") {
        const TimelineFields fields(record);
        sort(fields.Triggered);
        sort(fields.TimeLocked);
    } else if (node.Id == "PMLB") sort(LayoutFields(record).Instruments);
    else if (node.Id == "PROP") {
        const PropertyFields fields(record);
        sort(fields.Curves);
        sort(fields.Modulators);
    } else if (node.Id == "EVTB") {
        const EventFields fields(record, version);
        sort(fields.Groups);
        // The numbers of the parameters run parallel to their layouts.
        auto layouts = CopyElements(record, fields.Layouts);
        const auto numbers = ReadElements(record, fields.ParameterIds);
        if (layouts.size() == numbers.size() && layouts.size() > 1) {
            for (std::size_t position = 0; position < layouts.size(); ++position) layouts[position] += numbers[position];
            SortById(layouts);
            std::vector<std::string> sorted;
            for (auto& entry : layouts) {
                sorted.push_back(entry.substr(16));
                entry.resize(16);
            }
            record = Replaced(record, fields.ParameterIds, FixedElements(sorted, 8));
            record = Replaced(record, fields.Layouts, FixedElements(layouts, 16));
        }
    } else return;
    if (record != node.Data) node.Data = bank.Store(std::move(record));
}
}
DocumentEditor::DocumentEditor(Document document, std::optional<Document> names) : bank(std::move(document)), strings(std::move(names)) {
    version = bank.GetVersion();
    if (!Studio::Format{version}.IsWritable()) throw FormatError("Cannot edit project format version: " + std::to_string(version));
    const auto* table = strings ? strings->GetProject().Find("STDT") : bank.GetProject().Find("STDT");
    if (table && !table->Data.empty()) catalog = ReadCatalog(table->Data);
    const auto& info = bank.GetProject().Require("BNKI").Data;
    identitySeed = std::string(info.substr(0, 16));
}
const Document& DocumentEditor::GetBank() const { return bank; }
void DocumentEditor::Apply(const std::function<void()>& edits) {
    if (applying) return edits(); // The outermost one goes back for all of them.
    auto oldBank = bank;
    auto oldStrings = strings;
    auto oldCatalog = catalog;
    const auto oldCreated = created;
    const auto oldChanged = pathsChanged;
    ++applying;
    try { edits(); }
    catch (...) {
        --applying;
        bank = std::move(oldBank);
        strings = std::move(oldStrings);
        catalog = std::move(oldCatalog);
        created = oldCreated;
        pathsChanged = oldChanged;
        index.clear();
        throw;
    }
    --applying;
}
Guid DocumentEditor::Resolve(std::string_view text) const {
    if (!text.empty() && text.front() == '{') return ParseGuid(text);
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const auto& entry) { return SamePath(entry.Path, text); });
    if (found == catalog.end()) throw FormatError("Unknown path: " + std::string(text));
    return found->Id;
}
std::string DocumentEditor::GetPath(const Guid& id) const {
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const auto& entry) { return entry.Id == id; });
    return found == catalog.end() ? std::string{} : found->Path;
}
const std::vector<CatalogEntry>& DocumentEditor::GetCatalog() const { return catalog; }

const Document::Node* DocumentEditor::collection(std::string_view form) const { return bank.GetProject().Find("LIST", form); }
Document::Node* DocumentEditor::collection(std::string_view form) { return bank.GetProject().Find("LIST", form); }
Document::Node& DocumentEditor::requireCollection(std::string_view form) {
    if (auto* found = collection(form)) return *found;
    auto& project = bank.GetProject();
    const auto place = std::find_if(project.Children.begin(), project.Children.end(), [&](const auto& child) {
        return child.IsList() && rank(child.Form) > rank(form);
    });
    return *project.Children.insert(place, Document::MakeList(std::string(form)));
}
Guid DocumentEditor::identity(const Node& node) {
    if (!node.IsList()) return GuidAt(node.Data, 0);
    const auto header = std::find_if(headers.begin(), headers.end(), [&](const auto& entry) { return entry.first == node.Form; });
    if (header == headers.end()) throw FormatError("Unknown project object: " + node.Form);
    return GuidAt(node.Require(header->second).Data, node.Form == "MODU" ? 2 : 0);
}
const Document::Node* DocumentEditor::find(std::string_view form, const Guid& id) const {
    const auto* list = collection(form);
    if (!list) return nullptr;
    const auto [known, fresh] = index.try_emplace(std::string(form));
    if (fresh) for (std::size_t position = 0; position < list->Children.size(); ++position) {
        if (list->Children[position].Id != "LCNT") known->second.emplace(identity(list->Children[position]), position);
    }
    const auto found = known->second.find(id);
    return found == known->second.end() ? nullptr : &list->Children[found->second];
}
Document::Node* DocumentEditor::find(std::string_view form, const Guid& id) {
    return const_cast<Node*>(static_cast<const DocumentEditor&>(*this).find(form, id));
}
const Document::Node& DocumentEditor::require(std::string_view form, const Guid& id) const {
    const auto* found = find(form, id);
    if (!found) throw FormatError("The bank has no " + std::string(form) + " entry " + FormatGuid(id));
    return *found;
}
Document::Node& DocumentEditor::require(std::string_view form, const Guid& id) {
    return const_cast<Node&>(static_cast<const DocumentEditor&>(*this).require(form, id));
}
const Document::Node* DocumentEditor::findInstrument(const Guid& id) const {
    for (const auto form : instrumentForms) if (const auto* found = find(form, id)) return found;
    return nullptr;
}
Document::Node* DocumentEditor::findInstrument(const Guid& id) {
    return const_cast<Node*>(static_cast<const DocumentEditor&>(*this).findInstrument(id));
}
const Document::Node& DocumentEditor::requireInstrument(const Guid& id) const {
    const auto* found = findInstrument(id);
    if (!found) throw FormatError("The bank has no instrument " + FormatGuid(id));
    return *found;
}
Document::Node& DocumentEditor::requireInstrument(const Guid& id) {
    return const_cast<Node&>(static_cast<const DocumentEditor&>(*this).requireInstrument(id));
}
std::string DocumentEditor::formOf(const Guid& id) const {
    for (const auto form : CollectionOrder) if (find(form, id)) return std::string(form);
    return {};
}
void DocumentEditor::insert(std::string_view form, Node node) {
    const auto id = identity(node);
    if (id == Guid{} || find(form, id)) throw FormatError("Identity is already in use: " + FormatGuid(id));
    auto& list = requireCollection(form);
    // FMOD's banks sort every collection by the bytes of its identities.
    auto position = std::min<std::size_t>(1, list.Children.size());
    while (position < list.Children.size() && identity(list.Children[position]) < id) ++position;
    bank.Insert(list, position, std::move(node));
    index.erase(std::string(form));
}
void DocumentEditor::erase(const std::set<Guid>& ids) {
    for (const auto form : CollectionOrder) {
        auto* list = collection(form);
        if (!list) continue;
        const auto size = list->Children.size();
        list->Children.erase(std::remove_if(list->Children.begin(), list->Children.end(), [&](const auto& child) {
            return child.Id != "LCNT" && ids.count(identity(child));
        }), list->Children.end());
        if (list->Children.size() == size) continue;
        bank.Recount(*list);
        index.erase(std::string(form));
    }
}
void DocumentEditor::set(Node& leaf, std::string value) {
    if (leaf.IsList()) throw FormatError("Expected a bank record");
    if (leaf.Data != value) leaf.Data = bank.Store(std::move(value));
}
Guid DocumentEditor::newGuid(std::string_view purpose, std::optional<Guid> wanted) {
    if (wanted) {
        if (*wanted == Guid{} || !formOf(*wanted).empty()) throw FormatError("Identity is already in use: " + FormatGuid(*wanted));
        return *wanted;
    }
    // Derived, so that the same edits give the same bank.
    const auto base = std::string(purpose) + identitySeed;
    while (true) {
        const auto result = DerivedGuid(base + std::to_string(created++));
        if (std::count(result.begin(), result.end(), 0) < 8 && formOf(result).empty()) return result;
    }
}
const Sources& DocumentEditor::readSources() const {
    if (!sources) sources = std::make_shared<const Sources>(ReadSources(bank.GetSource(), ReadContainer(bank.GetSource())));
    return *sources;
}
std::optional<Guid> DocumentEditor::user(const std::set<Guid>& ids) const {
    const IdentitySearch search(ids);
    for (const auto form : CollectionOrder) {
        const auto* list = collection(form);
        if (!list) continue;
        for (const auto& child : list->Children) {
            if (child.Id == "LCNT") continue;
            const auto id = identity(child);
            if (!ids.count(id) && search.Occurs(child)) return id;
        }
    }
    return std::nullopt;
}
// HASH holds a 32-bit value of each event, wave and mixer bus that only FMOD
// Studio can compute, for live update. New objects have none; those of others stay.
void DocumentEditor::removeHashes(const std::set<Guid>& ids) {
    auto* hashes = bank.GetProject().Find("HASH");
    if (!hashes || hashes->Data.empty()) return;
    std::vector<std::string> entries;
    for (const auto entry : ReadElements(hashes->Data, {0, hashes->Data.size()})) {
        if (!ids.count(GuidAt(entry, 0))) entries.emplace_back(entry);
    }
    set(*hashes, FixedElements(entries, 20));
}

void DocumentEditor::collectProperties(const Node& owner, std::set<Guid>& result) const {
    const auto* properties = owner.Find("LIST", "PRPS");
    if (!properties) return;
    for (const auto& child : properties->Children) {
        if (child.Id != "PROP") continue;
        const PropertyFields fields(child.Data);
        for (const auto& id : ReadGuidElements(child.Data, fields.Curves)) {
            const auto* controller = find("CTRS", id);
            if (!controller) continue;
            result.insert(id);
            const auto curve = GuidAt(controller->Data, 32);
            if (find("CRVS", curve)) result.insert(curve);
        }
        for (const auto& id : ReadGuidElements(child.Data, fields.Modulators)) {
            const auto* modulator = find("MODS", id);
            if (modulator && result.insert(id).second) collectProperties(*modulator, result);
        }
    }
}
void DocumentEditor::collectInstrument(const Guid& id, std::set<Guid>& result) const {
    const auto* node = findInstrument(id);
    if (!node || !result.insert(id).second) return;
    collectProperties(*node, result);
    if (const auto* playlist = node->Find("PLST")) for (const auto entry : ReadElements(playlist->Data, {8, playlist->Data.size()})) {
        collectInstrument(GuidAt(entry, 0), result);
    }
}
void DocumentEditor::collectBus(std::string_view form, const Guid& id, std::set<Guid>& result) const {
    const auto* node = find(form, id);
    if (!node || !result.insert(id).second) return;
    collectProperties(*node, result);
    const auto& values = node->Require("BUS ").Data;
    const BusFields fields(values, version);
    for (const auto& range : {fields.PreEffects, fields.PostEffects}) for (const auto& effect : ReadGuidElements(values, range)) {
        for (const auto* kind : {"BEFX", "SEFX", "SCFX", "PEFX"}) {
            const auto* found = find(kind, effect);
            if (found && result.insert(effect).second && found->IsList()) collectProperties(*found, result);
        }
    }
}
// Everything that exists for one event alone. Waves, parameters, mappings,
// project buses and other events are shared.
std::set<Guid> DocumentEditor::owned(const Guid& event) const {
    const auto& node = require("EVTS", event);
    std::set<Guid> result{event};
    collectProperties(node, result);
    const auto& body = node.Require("EVTB").Data;
    const EventFields fields(body, version);
    if (const auto* snapshot = find("SNAS", GuidAt(body, EventFields::Snapshot))) {
        result.insert(identity(*snapshot));
        collectProperties(*snapshot, result);
    }
    collectBus("IBSS", GuidAt(body, EventFields::InputBus), result);
    collectBus("MBSS", GuidAt(body, EventFields::MasterBus), result);
    for (const auto& group : ReadGuidElements(body, fields.Groups)) collectBus("GBSS", group, result);
    const auto controllers = [&](const Node& sheet) {
        const auto& list = sheet.Require("CTRO").Data;
        for (const auto& id : ReadGuidElements(list, {0, list.size()})) if (const auto* controller = find("CTRS", id)) {
            result.insert(id);
            const auto curve = GuidAt(controller->Data, 32);
            if (find("CRVS", curve)) result.insert(curve);
        }
    };
    if (const auto* timeline = find("TLNS", GuidAt(body, EventFields::Timeline))) {
        result.insert(identity(*timeline));
        controllers(*timeline);
        for (const auto& transition : timeline->Require("LIST", "TRNS").Children) {
            const auto* sequence = transition.IsList() ? transition.Find("TRTL") : nullptr;
            if (!sequence || sequence->Data.empty()) continue;
            const SequenceFields ranges(sequence->Data);
            for (const auto& range : {ranges.Curves, ranges.SourceFades, ranges.DestinationFades, ranges.CurveReplacements}) {
                for (const auto entry : ReadElements(sequence->Data, range)) if (const auto curve = GuidAt(entry, 16); find("CRVS", curve)) result.insert(curve);
            }
        }
    }
    for (const auto& id : ReadGuidElements(body, fields.Layouts)) if (const auto* layout = find("PMLS", id)) {
        result.insert(id);
        controllers(*layout);
    }
    for (const auto& id : eventInstruments(event)) collectInstrument(id, result);
    // An effect that other buses have as well is a preset of the project.
    for (const auto* form : {"GBSS", "MBSS", "RBSS"}) if (const auto* list = collection(form)) for (const auto& child : list->Children) {
        if (!child.IsList() || result.count(identity(child))) continue;
        const auto& values = child.Require("BUS ").Data;
        const BusFields buses(values, version);
        for (const auto& range : {buses.PreEffects, buses.PostEffects}) for (const auto& effect : ReadGuidElements(values, range)) {
            if (!result.count(effect)) continue;
            std::set<Guid> shared{effect};
            for (const auto* kind : {"BEFX", "SEFX", "SCFX", "PEFX"}) if (const auto* node = find(kind, effect); node && node->IsList()) collectProperties(*node, shared);
            for (const auto& id : shared) result.erase(id);
        }
    }
    return result;
}
void DocumentEditor::dropControllers(const std::set<Guid>& ids) {
    for (const auto* form : {"TLNS", "PMLS"}) {
        auto* list = collection(form);
        if (!list) continue;
        for (auto& child : list->Children) {
            auto* controllers = child.IsList() ? child.Find("CTRO") : nullptr;
            if (!controllers) continue;
            auto remaining = ReadGuidElements(controllers->Data, {0, controllers->Data.size()});
            const auto size = remaining.size();
            remaining.erase(std::remove_if(remaining.begin(), remaining.end(), [&](const auto& id) { return ids.count(id) != 0; }), remaining.end());
            if (remaining.size() != size) set(*controllers, GuidElements(remaining));
        }
    }
}
std::vector<Guid> DocumentEditor::GetTracks(const Guid& event) const {
    const auto& body = require("EVTS", event).Require("EVTB").Data;
    return ReadGuidElements(body, EventFields(body, version).Groups);
}
Guid DocumentEditor::GetMasterTrack(const Guid& event) const { return GuidAt(require("EVTS", event).Require("EVTB").Data, EventFields::MasterBus); }
std::vector<Guid> DocumentEditor::GetInstruments(const Guid& event) const { return eventInstruments(event); }

Guid DocumentEditor::AddWave(std::uint32_t soundBank, std::uint32_t sample, LoadingMode mode, std::optional<Guid> wanted) {
    const auto& banks = readSources().Banks;
    if (soundBank >= banks.size() || sample >= banks[soundBank].Samples.size()) throw FormatError("Wave references a missing sound bank or sample");
    const auto id = newGuid("wave", wanted);
    std::string record;
    AppendGuid(record, id);
    Append(record, 12, 2);
    Append(record, soundBank, 4);
    Append(record, sample, 4);
    Append(record, static_cast<std::uint32_t>(mode), 4);
    insert("WAVS", bank.MakeLeaf("WAV ", std::move(record)));
    return id;
}
Guid DocumentEditor::RequireWave(std::uint32_t soundBank, std::uint32_t sample) {
    if (const auto* waves = collection("WAVS")) for (const auto& wave : waves->Children) {
        if (wave.Id == "WAV " && UnsignedAt(wave.Data, 18) == soundBank && UnsignedAt(wave.Data, 22) == sample) return identity(wave);
    }
    return AddWave(soundBank, sample);
}
Guid DocumentEditor::RequireWave(std::string_view name) {
    std::optional<std::pair<std::uint32_t, std::uint32_t>> found;
    const auto& banks = readSources().Banks;
    for (std::uint32_t soundBank = 0; soundBank < banks.size(); ++soundBank) for (std::uint32_t sample = 0; sample < banks[soundBank].Samples.size(); ++sample) {
        if (banks[soundBank].Samples[sample].Name != name) continue;
        if (found) throw FormatError("Several samples are named " + std::string(name) + "; give an index");
        found.emplace(soundBank, sample);
    }
    if (!found) throw FormatError("No sample is named " + std::string(name));
    return RequireWave(found->first, found->second);
}
void DocumentEditor::SetWave(const Guid& id, std::uint32_t soundBank, std::uint32_t sample, std::optional<LoadingMode> mode) {
    const auto& banks = readSources().Banks;
    if (soundBank >= banks.size() || sample >= banks[soundBank].Samples.size()) throw FormatError("Wave references a missing sound bank or sample");
    auto& wave = require("WAVS", id);
    auto record = WithUnsigned(WithUnsigned(wave.Data, 18, soundBank), 22, sample);
    if (mode) record = WithUnsigned(record, 26, static_cast<std::uint32_t>(*mode));
    set(wave, record);
    // The routing of a wave instrument carries the channel layout of its sound.
    if (auto* instruments = collection("WAIS")) for (auto& child : instruments->Children) {
        if (!child.IsList() || GuidAt(child.Require("WAIB").Data, 16) != id) continue;
        auto& settings = child.Require("INST");
        set(settings, WithUnsigned(settings.Data, InstrumentFields::Bus + 16, channelLayout(id)));
    }
    if (mode) refreshUsers(id);
}
void DocumentEditor::RemoveWave(const Guid& id) {
    require("WAVS", id);
    if (const auto other = user({id})) throw FormatError("Wave " + FormatGuid(id) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
    erase({id});
    removeHashes({id});
}
std::uint32_t DocumentEditor::GetWaveLength(const Guid& id) const {
    const auto& wave = require("WAVS", id);
    const auto& sample = readSources().Banks.at(UnsignedAt(wave.Data, 18)).Samples.at(UnsignedAt(wave.Data, 22));
    if (!sample.Rate) throw FormatError("Sample has no rate");
    const auto ticks = (static_cast<std::uint64_t>(sample.Frames) * 48000 + sample.Rate / 2) / sample.Rate;
    return static_cast<std::uint32_t>(std::min<std::uint64_t>(ticks, std::numeric_limits<std::uint32_t>::max()));
}
std::uint32_t DocumentEditor::channelLayout(const Guid& id) const {
    const auto& wave = require("WAVS", id);
    const auto channels = readSources().Banks.at(UnsignedAt(wave.Data, 18)).Samples.at(UnsignedAt(wave.Data, 22)).Channels;
    // FMOD's speaker modes.
    switch (channels) {
        case 1: return 2;
        case 2: return 3;
        case 4: return 4;
        case 5: return 5;
        case 6: return 6;
        case 8: return 7;
        case 12: return 8;
        default: return 1;
    }
}

void DocumentEditor::countEvents(int change) {
    // BNKI counts the public events. Banks from elsewhere may leave it zero.
    auto& info = bank.GetProject().Require("BNKI");
    if (info.Data.size() < 28) return;
    const auto count = UnsignedAt(info.Data, 24);
    std::uint32_t actual = 0;
    if (const auto* events = collection("EVTS")) for (const auto& child : events->Children) {
        if (!child.IsList()) continue;
        const auto& body = child.Require("EVTB").Data;
        actual += UnsignedAt(body, EventFields(body, version).Flags) & 1u;
    }
    if (static_cast<std::int64_t>(count) + change == actual) set(info, WithUnsigned(info.Data, 24, actual));
}
Guid DocumentEditor::CloneEvent(const Guid& event, const std::string& path, std::optional<Guid> wanted) {
    const auto ids = owned(event);
    const auto result = newGuid(path, wanted);
    std::map<Guid, Guid> renamed{{event, result}};
    // Some identities follow from others, as in FMOD Studio's own banks.
    for (const auto& id : ids) if (const auto* layout = find("PMLS", id)) {
        renamed.emplace(id, Combined(result, GuidAt(layout->Require("PMLB").Data, LayoutFields::Parameter)));
    }
    const auto& original = require("EVTS", event).Require("EVTB").Data;
    if (const auto snapshot = GuidAt(original, EventFields::Snapshot); snapshot != Guid{}) {
        renamed.emplace(snapshot, Combined(result, SnapshotIdentity));
        if (ids.count(GuidAt(original, EventFields::MasterBus))) renamed.emplace(GuidAt(original, EventFields::MasterBus), Combined(result, SnapshotBusIdentity));
    }
    if (const auto* timeline = find("TLNS", GuidAt(original, EventFields::Timeline))) {
        const auto& schedule = timeline->Require("TLNB").Data;
        const TimelineFields fields(schedule);
        for (const auto& range : {fields.Markers, fields.Tempo}) for (const auto entry : ReadElements(schedule, range)) {
            renamed.emplace(GuidAt(entry, 0), newGuid(path));
        }
        for (const auto& child : timeline->Require("LIST", "TRNS").Children) {
            if (!child.IsList()) continue;
            const auto id = GuidAt(child.Require("TRNB").Data, 0);
            const auto destination = GuidAt(child.Require("TRNB").Data, TransitionFields::Destination);
            const bool loops = renamed.count(destination) && id == Combined(destination, LoopIdentity);
            renamed.emplace(id, loops ? Combined(renamed.at(destination), LoopIdentity) : newGuid(path));
        }
    }
    for (const auto& id : ids) if (!renamed.count(id)) renamed.emplace(id, newGuid(path));
    std::set<Guid> known;
    for (const auto& entry : renamed) known.insert(entry.first);
    const IdentitySearch search(known);
    const auto copy = [&](const auto& self, const Node& node) -> Node {
        auto result = node;
        if (node.IsList()) {
            for (std::size_t child = 0; child < node.Children.size(); ++child) result.Children[child] = self(self, node.Children[child]);
            return result;
        }
        std::string bytes(node.Data);
        bool changed = false;
        for (std::size_t position = 0; position + 16 <= bytes.size();) {
            const auto* id = search.At(bytes, position);
            if (!id) { ++position; continue; }
            std::memcpy(bytes.data() + position, renamed.at(*id).data(), 16);
            position += 16;
            changed = true;
        }
        if (changed) result.Data = bank.Store(std::move(bytes));
        return result;
    };
    // A controller and its curve may share their identity.
    for (const auto& id : ids) for (const auto form : CollectionOrder) {
        const auto* source = find(form, id);
        if (!source) continue;
        auto node = copy(copy, *source);
        order(bank, node, version);
        insert(form, std::move(node));
    }
    const auto& body = require("EVTS", result).Require("EVTB").Data;
    if (UnsignedAt(body, EventFields(body, version).Flags) & 1u) countEvents(1);
    if (!path.empty()) SetPath(result, path);
    return result;
}
void DocumentEditor::RemoveEvent(const Guid& event) {
    Apply([&] {
        const auto ids = owned(event);
        for (const auto& id : ids) unlinkSidechains(id);
        if (const auto other = user(ids)) throw FormatError("Event " + FormatGuid(event) + " is still used by " + formOf(*other) + " entry " + FormatGuid(*other));
        const auto& body = require("EVTS", event).Require("EVTB").Data;
        const bool counted = UnsignedAt(body, EventFields(body, version).Flags) & 1u;
        const auto snapshot = GuidAt(body, EventFields::Snapshot);
        std::set<Guid> mappings;
        for (const auto& id : ids) if (const auto form = formOf(id); !form.empty()) {
            const auto& node = require(form, id);
            const auto* properties = node.IsList() ? node.Find("LIST", "PRPS") : nullptr;
            if (properties) for (const auto& child : properties->Children) if (child.Id == "PROP") mappings.insert(GuidAt(child.Data, PropertyFields::Mapping));
        }
        const auto entries = ids.count(snapshot) ? GetSnapshotEntries(event) : std::vector<SnapshotEntry>{};
        erase(ids);
        removeHashes(ids);
        for (const auto& entry : entries) releaseProperty(entry.Target, entry.Property);
        dropMappings(mappings);
        if (counted) countEvents(-1);
        if (!GetPath(event).empty()) RemovePath(event);
    });
}

void DocumentEditor::SetPath(const Guid& id, const std::string& path) {
    if (path.empty()) throw FormatError("Path cannot be empty");
    // FMOD finds paths whatever their case.
    if (std::any_of(catalog.begin(), catalog.end(), [&](const auto& entry) { return entry.Id != id && SamePath(entry.Path, path); })) {
        throw FormatError("Path is already in use: " + path);
    }
    const auto found = std::find_if(catalog.begin(), catalog.end(), [&](const auto& entry) { return entry.Id == id; });
    if (found != catalog.end()) found->Path = path;
    else catalog.push_back({id, path});
    saveCatalog();
}
void DocumentEditor::RemovePath(const Guid& id) {
    const auto size = catalog.size();
    catalog.erase(std::remove_if(catalog.begin(), catalog.end(), [&](const auto& entry) { return entry.Id == id; }), catalog.end());
    if (catalog.size() == size) throw FormatError("No path names " + FormatGuid(id));
    saveCatalog();
}
void DocumentEditor::saveCatalog() {
    auto* table = (strings ? *strings : bank).GetProject().Find("STDT");
    if (!table || (!strings && table->Data.empty())) throw FormatError("Paths live in the strings bank, which was not given");
    auto value = WriteCatalog(catalog);
    table->Data = (strings ? *strings : bank).Store(std::move(value));
    pathsChanged = true;
}
bool DocumentEditor::HasStrings() const { return strings.has_value(); }
bool DocumentEditor::HasChangedPaths() const { return pathsChanged; }
}
