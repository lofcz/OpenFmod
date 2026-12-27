#include "OpenFmod/Studio/Project/Library.hpp"
#include <limits>
#include <type_traits>
#include <utility>
namespace OpenFmod::Studio {
namespace {
bool sameSample(const Sound::Sample& a, const Sound::Sample& b) {
    if (a.Name != b.Name || a.Rate != b.Rate || a.Channels != b.Channels || a.Frames != b.Frames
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
}

void Library::add(const std::shared_ptr<const Project>& project) {
    if (!projects.emplace(project->Id, project).second) throw FormatError("Project is already loaded");
    const auto store = [&](Bank::Guid id, const auto* resource) {
        const ResourceKey key{typeid(*resource), id};
        const auto found = objects.find(key);
        if (found != objects.end()) {
            // The newer project owns shared GUIDs regardless of load order.
            // Retain a separate comparison entry for shadowed legacy objects:
            // a conflict within either format must fail now, not during unload.
            const Entry* existing = &found->second;
            const auto legacy = [](const Project& owner) { return owner.Version == 134 || owner.Version == 135; };
            if (legacy(*project) && !legacy(*existing->Owner)) {
                const auto [entry, inserted] = shadowed.emplace(key, Entry{resource, project});
                if (inserted) return;
                existing = &entry->second;
            } else if (!legacy(*project) && legacy(*existing->Owner)) {
                shadowed.emplace(key, std::move(found->second));
                found->second = Entry{resource, project};
                return;
            }
            bool same = Resource(resource).index() == existing->Value.index();
            if constexpr (std::is_same_v<std::decay_t<decltype(*resource)>, Sound::Sample>) {
                same = same && sameSample(*resource, *std::get<const Sound::Sample*>(existing->Value));
            } else same = same && project->EncodedObjects.at(key) == existing->Owner->EncodedObjects.at(key);
            if (!same) throw FormatError(std::string("Loaded banks contain conflicting resource definitions: ") + typeid(*resource).name());
        } else objects.emplace(key, Entry{resource, project});
    };
    const auto collect = [&](const auto& resources) {
        for (const auto& [id, value] : resources) store(id, &value);
    };
    collect(project->Events);
    collect(project->Timelines);
    collect(project->Instruments);
    collect(project->Buses);
    collect(project->Effects);
    collect(project->Sends);
    collect(project->Sidechains);
    collect(project->Snapshots);
    collect(project->VolumeControls);
    collect(project->Parameters);
    collect(project->ParameterLayouts);
    collect(project->Controllers);
    collect(project->Curves);
    collect(project->Mappings);
    collect(project->Modulators);
    for (const auto& [id, wave] : project->Sources.Waves) {
        store(id, &project->Sources.Require(id));
        static_cast<void>(wave);
    }
    for (const auto& item : project->Catalog) {
        const auto [existing, inserted] = paths.emplace(item.Path, item.Id);
        if (!inserted && existing->second != item.Id) throw FormatError("Conflicting bank resource path");
    }
}
std::uint64_t Library::GetRevision() const { return revision; }
Bank::Guid Library::Load(std::string bytes) { return Load(ReadProject(std::move(bytes))); }
Bank::Guid Library::Load(Project parsed) {
    if (revision == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Library revision overflow");
    const auto project = std::make_shared<const Project>(std::move(parsed));
    Library staged = *this;
    staged.add(project);
    ++staged.revision;
    *this = std::move(staged);
    return project->Id;
}
void Library::Unload(const Bank::Guid& id) {
    if (revision == std::numeric_limits<std::uint64_t>::max()) throw FormatError("Library revision overflow");
    if (!projects.count(id)) throw FormatError("Cannot unload an unknown project");
    Library staged;
    staged.revision = revision + 1;
    for (const auto& [key, project] : projects) if (key != id) staged.add(project);
    *this = std::move(staged);
}
void Library::ExchangeSamples(Library& prepared, const Bank::Guid& id) {
    const auto current = GetProject(id);
    const auto candidate = prepared.GetProject(id);
    if (this == &prepared) return;
    if (revision == std::numeric_limits<std::uint64_t>::max()
        || prepared.revision == std::numeric_limits<std::uint64_t>::max()) {
        throw FormatError("Library revision overflow");
    }
    if (candidate->Version != current->Version || candidate->EncodedObjects != current->EncodedObjects
        || candidate->Sources.Waves.size() != current->Sources.Waves.size()) {
        throw FormatError("Event definitions changed; restart required");
    }
    const auto isSoleOwner = [](const Library& lib, const Bank::Guid& ownerId, const Bank::Guid& wave) {
        const ResourceKey key{typeid(Sound::Sample), wave};
        const auto found = lib.objects.find(key);
        if (found == lib.objects.end() || found->second.Owner->Id != ownerId || lib.shadowed.count(key)) return false;
        for (const auto& [projectId, project] : lib.projects) {
            if (projectId != ownerId && project->Sources.Waves.count(wave)) return false;
        }
        return true;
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
    for (const auto& [wave, info] : candidate->Sources.Waves) {
        static_cast<void>(info);
        const ResourceKey key{typeid(Sound::Sample), wave};
        std::swap(objects.at(key), prepared.objects.at(key));
    }
    std::swap(projects.at(id), prepared.projects.at(id));
    ++revision;
    ++prepared.revision;
}
std::shared_ptr<const Project> Library::GetProject(const Bank::Guid& id) const {
    const auto found = projects.find(id);
    if (found == projects.end()) throw FormatError("Unknown loaded project");
    return found->second;
}
Bank::Guid Library::FindId(const std::string& path) const {
    const auto found = paths.find(path);
    if (found == paths.end()) throw FormatError("Unknown bank resource path: " + path);
    return found->second;
}
std::string Library::GetPath(const Bank::Guid& id) const {
    for (const auto& [path, value] : paths) if (value == id) return path;
    throw FormatError("Resource path is not present in loaded string banks");
}
const Library::Entry& Library::requireEntry(const ResourceKey& key) const {
    const auto found = objects.find(key);
    if (found == objects.end()) throw FormatError("Missing project resource owner");
    return found->second;
}
}

