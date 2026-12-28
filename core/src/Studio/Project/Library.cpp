#include "OpenFmod/Studio/Project/Library.hpp"
#include <algorithm>
#include <limits>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>
namespace OpenFmod::Studio {
namespace {
bool sameSample(const Sound::Sample& a, const Sound::Sample& b) {
    if (a.Name != b.Name || a.Codec != b.Codec || a.Rate != b.Rate || a.Channels != b.Channels || a.Frames != b.Frames
        || a.Peak != b.Peak || a.VorbisSetup != b.VorbisSetup || a.Data != b.Data
        || a.Repeat.has_value() != b.Repeat.has_value() || a.Cues.size() != b.Cues.size()
        || a.SeekPoints.size() != b.SeekPoints.size()) return false;
    if (a.Repeat && (a.Repeat->Begin != b.Repeat->Begin || a.Repeat->End != b.Repeat->End)) return false;
    for (std::size_t index = 0; index < a.Cues.size(); ++index) {
        if (a.Cues[index].Frame != b.Cues[index].Frame || a.Cues[index].Name != b.Cues[index].Name) return false;
    }
    for (std::size_t index = 0; index < a.SeekPoints.size(); ++index) {
        if (a.SeekPoints[index].Frame != b.SeekPoints[index].Frame || a.SeekPoints[index].Offset != b.SeekPoints[index].Offset) return false;
    }
    return true;
}
bool sameCatalog(const std::vector<Bank::CatalogEntry>& a, const std::vector<Bank::CatalogEntry>& b) {
    if (a.size() != b.size()) return false;
    for (std::size_t index = 0; index < a.size(); ++index) {
        if (a[index].Id != b[index].Id || a[index].Path != b[index].Path) return false;
    }
    return true;
}
template<class TValue>
bool sameKeys(const std::map<Bank::Guid, TValue>& a, const std::map<Bank::Guid, TValue>& b) {
    if (a.size() != b.size()) return false;
    auto ia = a.begin();
    auto ib = b.begin();
    for (; ia != a.end(); ++ia, ++ib) {
        if (ia->first != ib->first) return false;
    }
    return true;
}
bool sameResourceKeys(const Project& a, const Project& b) {
    return sameKeys(a.Events, b.Events)
        && sameKeys(a.Timelines, b.Timelines)
        && sameKeys(a.Instruments, b.Instruments)
        && sameKeys(a.Buses, b.Buses)
        && sameKeys(a.Effects, b.Effects)
        && sameKeys(a.Sends, b.Sends)
        && sameKeys(a.Sidechains, b.Sidechains)
        && sameKeys(a.Snapshots, b.Snapshots)
        && sameKeys(a.VolumeControls, b.VolumeControls)
        && sameKeys(a.Parameters, b.Parameters)
        && sameKeys(a.ParameterLayouts, b.ParameterLayouts)
        && sameKeys(a.Controllers, b.Controllers)
        && sameKeys(a.Curves, b.Curves)
        && sameKeys(a.Mappings, b.Mappings)
        && sameKeys(a.Modulators, b.Modulators);
}
template<class TValue>
const TValue* findIn(const std::map<Bank::Guid, TValue>& collection, const Bank::Guid& id) {
    const auto found = collection.find(id);
    return found == collection.end() ? nullptr : &found->second;
}
std::optional<Resource> lookupResource(const Project& project, const ResourceKey& key) {
    const auto& type = key.first;
    const auto& id = key.second;
    if (type == typeid(PropertyModel<Event>)) { if (const auto* value = findIn(project.Events, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(TimelineResource)) { if (const auto* value = findIn(project.Timelines, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Instrument)) { if (const auto* value = findIn(project.Instruments, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Bus)) { if (const auto* value = findIn(project.Buses, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Effect)) { if (const auto* value = findIn(project.Effects, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Send)) { if (const auto* value = findIn(project.Sends, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Sidechain)) { if (const auto* value = findIn(project.Sidechains, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Snapshot)) { if (const auto* value = findIn(project.Snapshots, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(VolumeControl)) { if (const auto* value = findIn(project.VolumeControls, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Parameter)) { if (const auto* value = findIn(project.Parameters, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(ParameterLayout)) { if (const auto* value = findIn(project.ParameterLayouts, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Controller)) { if (const auto* value = findIn(project.Controllers, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Curve)) { if (const auto* value = findIn(project.Curves, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Mapping)) { if (const auto* value = findIn(project.Mappings, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(PropertyModel<Modulation>)) { if (const auto* value = findIn(project.Modulators, id)) return Resource{value}; return std::nullopt; }
    if (type == typeid(Sound::Sample)) {
        if (!project.Sources.Waves.count(id)) return std::nullopt;
        return Resource{&project.Sources.Require(id)};
    }
    return std::nullopt;
}
std::string foldPath(std::string path) {
    for (auto& letter : path) if (letter >= 'A' && letter <= 'Z') letter = static_cast<char>(letter - 'A' + 'a');
    return path;
}
template<class TSpellings>
auto findSpelling(TSpellings& spellings, const std::string& path) {
    return std::lower_bound(spellings.begin(), spellings.end(), path, [](const auto& entry, const auto& value) { return entry.Path < value; });
}
bool isLegacy(const Project& project) { return project.Version == 134 || project.Version == 135; }
template<class TVisitor>
void visitResources(const Project& project, TVisitor visitor) {
    const auto visit = [&](const auto& resources) {
        for (const auto& [id, value] : resources) visitor(id, &value);
    };
    visit(project.Events);
    visit(project.Timelines);
    visit(project.Instruments);
    visit(project.Buses);
    visit(project.Effects);
    visit(project.Sends);
    visit(project.Sidechains);
    visit(project.Snapshots);
    visit(project.VolumeControls);
    visit(project.Parameters);
    visit(project.ParameterLayouts);
    visit(project.Controllers);
    visit(project.Curves);
    visit(project.Mappings);
    visit(project.Modulators);
    for (const auto& [id, wave] : project.Sources.Waves) {
        visitor(id, &project.Sources.Require(id));
        static_cast<void>(wave);
    }
}
}

std::uint64_t Library::GetRevision() const { return revision; }
std::uint64_t Library::GetSampleRevision(const Bank::Guid& wave) const {
    const auto found = sampleRevisions.find(wave);
    return found == sampleRevisions.end() ? 0 : found->second;
}
Bank::Guid Library::Load(std::string bytes) { return Load(ReadProject(std::move(bytes))); }
Bank::Guid Library::Load(Project parsed) {
    if (revision == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Library revision overflow");
    const auto project = std::make_shared<const Project>(std::move(parsed));
    if (projects.count(project->Id)) throw FormatError("Project is already loaded");
    const auto legacy = isLegacy(*project);
    // Everything that can fail comes before the first change to the library.
    decltype(projects) addedProject{{project->Id, project}};
    std::vector<std::pair<decltype(objects)::const_iterator, decltype(objects)::node_type>> addedObjects;
    decltype(paths) changedPaths;
    std::vector<std::pair<Definitions*, Definitions>> sharedObjects;
    visitResources(*project, [&](const Bank::Guid& id, const auto* resource) {
        const ResourceKey key{typeid(*resource), id};
        const Entry added{resource, project};
        const auto found = objects.lower_bound(key);
        if (found == objects.end() || found->first != key) {
            decltype(objects) single;
            single.emplace(key, Definitions{added, revision + 1, {}});
            addedObjects.emplace_back(found, single.extract(single.begin()));
            return;
        }
        const auto& owner = active(found->second);
        auto shared = found->second.Shared;
        if (shared.empty()) shared.push_back(owner);
        // Definitions must agree within the old formats and within the newer
        // ones: a conflict must fail now, not during unload.
        const auto existing = std::find_if(shared.begin(), shared.end(), [&](const Entry& entry) { return isLegacy(*entry.Owner) == legacy; });
        if (existing != shared.end()) {
            bool same = false;
            if constexpr (std::is_same_v<std::decay_t<decltype(*resource)>, Sound::Sample>) {
                same = sameSample(*resource, *std::get<const Sound::Sample*>(existing->Value));
            } else same = project->EncodedObjects.at(key) == existing->Owner->EncodedObjects.at(key);
            if (!same) throw FormatError(std::string("Loaded banks contain conflicting resource definitions: ") + typeid(*resource).name());
        }
        // The newer project owns shared GUIDs regardless of load order. The
        // earliest load decides among equals until something is unloaded.
        const auto& loaded = !legacy && isLegacy(*owner.Owner) ? added : owner;
        shared.insert(std::find_if(shared.begin(), shared.end(), [&](const Entry& entry) {
            const auto other = isLegacy(*entry.Owner);
            return other == legacy ? project->Id < entry.Owner->Id : other;
        }), added);
        sharedObjects.emplace_back(&found->second, Definitions{loaded, revision + 1, std::move(shared)});
    });
    for (const auto& item : project->Catalog) {
        const auto folded = foldPath(item.Path);
        auto changed = changedPaths.find(folded);
        if (changed == changedPaths.end()) {
            const auto found = paths.find(folded);
            changed = changedPaths.emplace(folded, found == paths.end() ? std::vector<PathEntry>{} : found->second).first;
        }
        auto& spellings = changed->second;
        auto entry = findSpelling(spellings, item.Path);
        if (entry == spellings.end() || entry->Path != item.Path) entry = spellings.insert(entry, PathEntry{item.Path, item.Id});
        if (entry->Id != item.Id) throw FormatError("Conflicting bank resource path");
        ++entry->Uses;
    }
    // From here on nodes only move, which neither allocates nor throws.
    projects.merge(addedProject);
    for (auto& [position, node] : addedObjects) objects.insert(position, std::move(node));
    for (auto& [target, replacement] : sharedObjects) *target = std::move(replacement);
    for (auto& [folded, spellings] : changedPaths) {
        if (const auto found = paths.find(folded); found != paths.end()) found->second.swap(spellings);
    }
    paths.merge(changedPaths);
    ++revision;
    return project->Id;
}
void Library::Unload(const Bank::Guid& id) {
    if (revision == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Library revision overflow");
    const auto loaded = projects.find(id);
    if (loaded == projects.end()) throw FormatError("Cannot unload an unknown project");
    // The identity may live in the project.
    const auto project = loaded->second;
    std::vector<std::string> folded;
    folded.reserve(project->Catalog.size());
    for (const auto& item : project->Catalog) folded.push_back(foldPath(item.Path));
    // Nothing below allocates or throws.
    visitResources(*project, [&](const Bank::Guid& resourceId, const auto* resource) {
        const auto found = objects.find(ResourceKey{typeid(*resource), resourceId});
        auto& definitions = found->second;
        auto& shared = definitions.Shared;
        if (shared.empty()) {
            objects.erase(found);
            if constexpr (std::is_same_v<std::decay_t<decltype(*resource)>, Sound::Sample>) sampleRevisions.erase(resourceId);
            return;
        }
        shared.erase(std::find_if(shared.begin(), shared.end(), [&](const Entry& entry) { return entry.Owner == project; }));
        definitions.Loaded = shared.front();
        if (shared.size() == 1) shared.clear();
    });
    for (std::size_t index = 0; index < folded.size(); ++index) {
        const auto found = paths.find(folded[index]);
        auto& spellings = found->second;
        const auto entry = findSpelling(spellings, project->Catalog[index].Path);
        if (--entry->Uses) continue;
        spellings.erase(entry);
        if (spellings.empty()) paths.erase(found);
    }
    projects.erase(loaded);
    unloadRevision = ++revision;
}
void Library::ExchangeSamples(Library& prepared, const Bank::Guid& id) {
    const auto currentIt = projects.find(id);
    if (currentIt == projects.end()) throw FormatError("Unknown loaded project");
    const auto candidateIt = prepared.projects.find(id);
    if (candidateIt == prepared.projects.end()) throw FormatError("Unknown loaded project");
    const auto current = currentIt->second;
    const auto candidate = candidateIt->second;
    if (this == &prepared) return;
    if (revision == std::numeric_limits<std::uint64_t>::max()
        || prepared.revision == std::numeric_limits<std::uint64_t>::max()) {
        throw FormatError("Library revision overflow");
    }
    if (candidate->Version != current->Version || candidate->EncodedObjects != current->EncodedObjects
        || !sameCatalog(candidate->Catalog, current->Catalog)
        || !sameResourceKeys(*candidate, *current)
        || candidate->Sources.Waves.size() != current->Sources.Waves.size()) {
        throw FormatError("Event definitions changed; restart required");
    }
    const auto isSoleOwner = [](const Library& lib, const Bank::Guid& ownerId, const Bank::Guid& wave) {
        const ResourceKey key{typeid(Sound::Sample), wave};
        const auto found = lib.objects.find(key);
        return found != lib.objects.end() && found->second.Shared.empty() && found->second.Loaded.Owner->Id == ownerId;
    };
    for (const auto& [wave, info] : candidate->Sources.Waves) {
        const auto existing = current->Sources.Waves.find(wave);
        if (existing == current->Sources.Waves.end() || existing->second.Mode != info.Mode) {
            throw FormatError("Event definitions changed; restart required");
        }
        if (!isSoleOwner(*this, id, wave) || !isSoleOwner(prepared, id, wave)) {
            throw FormatError("Cannot replace a shared sample");
        }
    }
    std::vector<std::pair<Entry*, Entry>> updates;
    const auto collectRebinds = [&](Library& library,
                                    const std::shared_ptr<const Project>& from,
                                    const std::shared_ptr<const Project>& to) {
        for (auto& [key, definitions] : library.objects) {
            const auto rebind = [&, &key = key](Entry& entry) {
                if (entry.Owner != from) return;
                const auto resource = lookupResource(*to, key);
                if (!resource) throw FormatError("Event definitions changed; restart required");
                updates.emplace_back(&entry, Entry{*resource, to});
            };
            rebind(definitions.Loaded);
            for (auto& entry : definitions.Shared) rebind(entry);
        }
    };
    collectRebinds(*this, current, candidate);
    collectRebinds(prepared, candidate, current);
    auto nextSampleRevisions = sampleRevisions;
    auto nextPreparedSampleRevisions = prepared.sampleRevisions;
    const auto nextRevision = revision + 1;
    const auto nextPreparedRevision = prepared.revision + 1;
    for (const auto& [wave, info] : candidate->Sources.Waves) {
        static_cast<void>(info);
        nextSampleRevisions[wave] = nextRevision;
        nextPreparedSampleRevisions[wave] = nextPreparedRevision;
    }
    for (auto& [target, replacement] : updates) *target = std::move(replacement);
    std::swap(currentIt->second, candidateIt->second);
    sampleRevisions = std::move(nextSampleRevisions);
    prepared.sampleRevisions = std::move(nextPreparedSampleRevisions);
    revision = nextRevision;
    prepared.revision = nextPreparedRevision;
}
std::shared_ptr<const Sound::Sample> Library::FindSound(std::string_view key) const {
    const auto hash = Bank::HashAudioKey(key);
    for (const auto& [id, project] : projects) {
        const auto& table = project->Sources.Table;
        if (const auto* entry = table.Find(hash)) return {project, &project->Sources.Banks[table.SoundBank].Samples[entry->Sample]};
        static_cast<void>(id);
    }
    return nullptr;
}
std::shared_ptr<const Project> Library::GetProject(const Bank::Guid& id) const {
    const auto found = projects.find(id);
    if (found == projects.end()) throw FormatError("Unknown loaded project");
    return found->second;
}
Bank::Guid Library::FindId(const std::string& path) const {
    const auto found = paths.find(foldPath(path));
    if (found == paths.end()) throw FormatError("Unknown bank resource path: " + path);
    const auto& spellings = found->second;
    const auto exact = findSpelling(spellings, path);
    return exact != spellings.end() && exact->Path == path ? exact->Id : spellings.front().Id;
}
std::string Library::GetPath(const Bank::Guid& id) const {
    const std::string* result = nullptr;
    for (const auto& [folded, spellings] : paths) {
        for (const auto& entry : spellings) if (entry.Id == id && (!result || entry.Path < *result)) result = &entry.Path;
        static_cast<void>(folded);
    }
    if (!result) throw FormatError("Resource path is not present in loaded string banks");
    return *result;
}
const Library::Entry& Library::requireEntry(const ResourceKey& key) const {
    const auto found = objects.find(key);
    if (found == objects.end()) throw FormatError("Missing project resource owner");
    return active(found->second);
}
}

