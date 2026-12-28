#ifndef OPENFMOD_STUDIO_PROJECT_LIBRARY_HPP
#define OPENFMOD_STUDIO_PROJECT_LIBRARY_HPP
#include "OpenFmod/Studio/Project/Model.hpp"
#include <variant>
namespace OpenFmod::Studio {
using Resource = std::variant<const PropertyModel<Event>*, const TimelineResource*, const Instrument*, const Bus*,
    const Effect*, const Send*, const Sidechain*, const Snapshot*, const VolumeControl*, const Parameter*, const ParameterLayout*,
    const Controller*, const Curve*, const Mapping*, const PropertyModel<Modulation>*, const Sound::Sample*>;
class Library {
public:
    std::uint64_t GetRevision() const;
    std::uint64_t GetSampleRevision(const Bank::Guid& wave) const;
    Bank::Guid Load(std::string bytes);
    Bank::Guid Load(Project project);
    void Unload(const Bank::Guid& id);
    void ExchangeSamples(Library& prepared, const Bank::Guid& id);
    std::shared_ptr<const Project> GetProject(const Bank::Guid& id) const;
    /// The sound that an audio table of a loaded bank has under this key, or nothing.
    std::shared_ptr<const Sound::Sample> FindSound(std::string_view key) const;
    /// Ignores the case of ASCII letters. Of several paths that differ in
    /// nothing else, the exact one wins, then the first in byte order.
    Bank::Guid FindId(const std::string& path) const;
    std::string GetPath(const Bank::Guid& id) const;
    template<class TValue>
    bool Contains(const Bank::Guid& id) const {
        return objects.count(ResourceKey{typeid(TValue), id}) != 0;
    }
    template<class TValue>
    std::vector<std::shared_ptr<const TValue>> GetAll() const {
        std::vector<std::shared_ptr<const TValue>> result;
        const std::type_index type(typeid(TValue));
        for (auto item = objects.lower_bound({type, {}}); item != objects.end() && item->first.first == type; ++item) {
            const auto& entry = active(item->second);
            result.emplace_back(entry.Owner, std::get<const TValue*>(entry.Value));
        }
        return result;
    }
    template<class TValue>
    std::shared_ptr<const Project> GetOwner(const Bank::Guid& id) const {
        return requireEntry(ResourceKey{typeid(TValue), id}).Owner;
    }
    template<class TValue>
    std::shared_ptr<const TValue> Retain(const Bank::Guid& id) const {
        const auto& value = Require<TValue>(id);
        return std::shared_ptr<const TValue>(GetOwner<TValue>(id), &value);
    }
    template<class TValue>
    const TValue& Require(const Bank::Guid& id) const {
        const auto& entry = requireEntry(ResourceKey{typeid(TValue), id});
        const auto* value = std::get_if<const TValue*>(&entry.Value);
        if (!value) throw FormatError("Project resource has unexpected type");
        return **value;
    }
private:
    struct Entry {
        Resource Value;
        std::shared_ptr<const Project> Owner;
    };
    struct Definitions {
        // The owner that loading chose. The next unload anywhere hands a
        // shared resource to the first of its definitions.
        Entry Loaded;
        std::uint64_t Revision{};
        // Every definition of a resource that several banks hold, in the
        // order of precedence; empty while there is only one.
        std::vector<Entry> Shared;
    };
    struct PathEntry {
        std::string Path;
        Bank::Guid Id;
        std::size_t Uses{};
    };
    const Entry& active(const Definitions& definitions) const {
        return definitions.Shared.empty() || definitions.Revision > unloadRevision ? definitions.Loaded : definitions.Shared.front();
    }
    const Entry& requireEntry(const ResourceKey& key) const;
    std::map<Bank::Guid, std::shared_ptr<const Project>> projects;
    std::map<ResourceKey, Definitions> objects;
    // By the path in lower case, each with its spellings in byte order.
    std::map<std::string, std::vector<PathEntry>> paths;
    std::map<Bank::Guid, std::uint64_t> sampleRevisions;
    std::uint64_t revision{};
    std::uint64_t unloadRevision{};
};
}
#endif
