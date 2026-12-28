#include "OpenFmod/Studio/Project/Library.hpp"
#include <algorithm>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace OpenFmod;
using namespace OpenFmod::Studio;
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
template<class TAction>
bool rejects(TAction action) {
    try { action(); }
    catch (const FormatError&) { return true; }
    return false;
}
constexpr unsigned char Resources = 12;
constexpr unsigned char Banks = 9;
const std::vector<std::string> Paths{"bus:/", "bus:/SFX", "event:/a", "event:/a/B", "event:/a/b", "event:/b", "event:/c", "event:/d", "snapshot:/a"};
bool isLegacy(std::uint32_t version) { return version == 134 || version == 135; }
// Two generations of formats define the same resources differently.
struct Builder {
    explicit Builder(unsigned char bank, std::uint32_t version) {
        Result.Id[0] = bank;
        Result.Version = version;
        Result.Storage = std::make_shared<int>(bank);
        Result.Sources.Banks.emplace_back();
    }
    void Add(unsigned char value, bool conflicting = false) {
        const Bank::Guid id{value};
        const float level = (isLegacy(Result.Version) ? 100.0f : 0.0f) + static_cast<float>(value) + (conflicting ? 0.5f : 0.0f);
        const std::string_view encoded = conflicting ? "conflict" : isLegacy(Result.Version) ? "legacy" : "newer";
        // The type decides together with the identity, so reuse the latter.
        if (value % 4 != 1) {
            Result.Curves.emplace(id, Curve(id, {}, {{0, level, 0.0f, Interpolation::Exponential}}));
            Result.EncodedObjects.emplace(ResourceKey{typeid(Curve), id}, encoded);
        }
        if (value % 4 != 2) {
            auto& bus = Result.Buses[id];
            bus.Id = id;
            Result.EncodedObjects.emplace(ResourceKey{typeid(Bus), id}, encoded);
        }
        if (value % 4 != 3) {
            auto& samples = Result.Sources.Banks.front().Samples;
            Sound::Sample sample{};
            sample.Rate = 48000;
            sample.Channels = 1;
            sample.Frames = 64;
            sample.Peak = level;
            Result.Sources.Waves.emplace(id, Bank::Wave{0, static_cast<std::uint32_t>(samples.size()), Bank::LoadingMode::Compressed});
            samples.push_back(std::move(sample));
            Result.EncodedObjects.emplace(ResourceKey{typeid(Sound::Sample), id}, encoded);
        }
    }
    Project Result{};
};
// The library as it is defined: an unload leaves what loading the remaining
// banks into an empty library in the order of their identities would give.
struct Rebuilt {
    void Load(const Project& project) {
        Content.Load(project);
        Loaded.emplace(project.Id, project);
        ++Revision;
    }
    void Unload(const Bank::Guid& id) {
        Loaded.erase(id);
        Content = {};
        for (const auto& [key, project] : Loaded) {
            Content.Load(project);
            static_cast<void>(key);
        }
        ++Revision;
        for (auto entry = Samples.begin(); entry != Samples.end();) {
            if (Content.Contains<Sound::Sample>(entry->first)) ++entry;
            else entry = Samples.erase(entry);
        }
    }
    std::map<Bank::Guid, Project> Loaded;
    std::map<Bank::Guid, std::uint64_t> Samples;
    Library Content;
    std::uint64_t Revision{};
};
template<class TValue>
const std::map<Bank::Guid, TValue>& collection(const Project& project) {
    if constexpr (std::is_same_v<TValue, Curve>) return project.Curves;
    else return project.Buses;
}
template<class TValue>
const TValue& definition(const Project& project, const Bank::Guid& id) {
    if constexpr (std::is_same_v<TValue, Sound::Sample>) return project.Sources.Require(id);
    else return collection<TValue>(project).at(id);
}
template<class TValue>
void compareResources(const Library& actual, const Library& expected) {
    std::vector<const TValue*> values;
    for (unsigned char value = 0; value <= Resources; ++value) {
        const Bank::Guid id{value};
        require(actual.Contains<TValue>(id) == expected.Contains<TValue>(id), "Library kept or lost a resource");
        if (!expected.Contains<TValue>(id)) {
            require(rejects([&] { actual.GetOwner<TValue>(id); }), "Library gave an owner to a missing resource");
            continue;
        }
        const auto owner = actual.GetOwner<TValue>(id);
        require(owner->Id == expected.GetOwner<TValue>(id)->Id, "Shared resource fell back to the wrong bank");
        require(owner == actual.GetProject(owner->Id), "Library kept a resource of an unloaded bank");
        require(&actual.Require<TValue>(id) == &definition<TValue>(*owner, id), "Resource does not belong to its owner");
        values.push_back(&actual.Require<TValue>(id));
    }
    const auto all = actual.GetAll<TValue>();
    require(std::equal(all.begin(), all.end(), values.begin(), values.end(),
        [](const auto& a, const auto* b) { return a.get() == b; }), "Library enumerated the wrong resources");
}
void compare(const Library& actual, const Rebuilt& expected) {
    require(actual.GetRevision() == expected.Revision, "Library counted a revision wrongly");
    compareResources<Curve>(actual, expected.Content);
    compareResources<Bus>(actual, expected.Content);
    compareResources<Sound::Sample>(actual, expected.Content);
    for (unsigned char value = 0; value <= Resources; ++value) {
        const Bank::Guid id{value};
        const auto sample = expected.Samples.find(id);
        require(actual.GetSampleRevision(id) == (sample == expected.Samples.end() ? 0 : sample->second), "Library lost a sample revision");
        std::string path;
        const bool missing = rejects([&] { path = expected.Content.GetPath(id); });
        if (missing) require(rejects([&] { actual.GetPath(id); }), "Library kept the path of an unloaded bank");
        else require(actual.GetPath(id) == path, "Library changed the path of a resource");
    }
    for (const auto& path : Paths) {
        Bank::Guid id{};
        const bool missing = rejects([&] { id = expected.Content.FindId(path); });
        if (missing) require(rejects([&] { actual.FindId(path); }), "Library finds a path of an unloaded bank");
        else require(actual.FindId(path) == id, "Library finds another resource by its path");
    }
}
std::vector<Project> makeBanks(std::mt19937& random) {
    std::vector<Project> result;
    for (unsigned char bank = 0; bank < Banks; ++bank) {
        constexpr std::uint32_t versions[]{134, 135, 142, 146};
        Builder builder(static_cast<unsigned char>(bank + 1), versions[random() % 4]);
        // One bank in four shares nothing but may still list paths.
        const auto share = random() % 4;
        for (unsigned char value = 1; value <= Resources; ++value) if (random() % 4 < share) builder.Add(value);
        for (std::size_t index = 0; index < Paths.size(); ++index) {
            // Some resources have several paths, and some catalogs repeat one.
            for (auto uses = random() % 6; uses >= 4; --uses) {
                builder.Result.Catalog.push_back({Bank::Guid{static_cast<unsigned char>(index / 2 + 1)}, Paths[index]});
            }
        }
        result.push_back(std::move(builder.Result));
    }
    return result;
}
void checkOrders() {
    std::mt19937 random(1);
    for (int round = 0; round < 200; ++round) {
        const auto banks = makeBanks(random);
        Library actual;
        Rebuilt expected;
        for (int step = 0; step < 40; ++step) {
            const auto& bank = banks[random() % banks.size()];
            if (!expected.Loaded.count(bank.Id)) {
                require(rejects([&] { actual.Unload(bank.Id); }), "Library unloaded an unknown bank");
                // A bank that conflicts in its last definition or path must
                // not leave the ones before it behind.
                Builder conflicting(static_cast<unsigned char>(Banks + 1), bank.Version);
                for (unsigned char value = 1; value <= Resources; ++value) conflicting.Add(value, value == Resources);
                bool clash = false;
                for (const auto& [id, project] : expected.Loaded) {
                    clash = clash || (isLegacy(project.Version) == isLegacy(bank.Version) && project.Curves.count(Bank::Guid{Resources}));
                    static_cast<void>(id);
                }
                if (clash) require(rejects([&] { actual.Load(conflicting.Result); }), "Library accepted a conflicting bank");
                conflicting = Builder(static_cast<unsigned char>(Banks + 1), bank.Version);
                for (unsigned char value = 1; value <= Resources; ++value) conflicting.Add(value);
                conflicting.Result.Catalog = {{Bank::Guid{1}, "event:/new"}, {Bank::Guid{2}, "event:/new"}};
                require(rejects([&] { actual.Load(conflicting.Result); }), "Library accepted a conflicting path");
                compare(actual, expected);
                actual.Load(bank);
                expected.Load(bank);
            } else if (random() % 3 == 0) {
                require(rejects([&] { actual.Load(bank); }), "Library loaded a bank twice");
            } else {
                const auto project = actual.GetProject(bank.Id);
                const auto before = actual;
                const auto previous = expected;
                // The identity may belong to the bank that goes away.
                actual.Unload(project->Id);
                expected.Unload(bank.Id);
                compare(before, previous);
                compare(actual, expected);
                require(before.GetProject(bank.Id) == project, "Unloading a bank changed a copy of the library");
            }
            compare(actual, expected);
        }
        for (const auto& bank : banks) if (expected.Loaded.count(bank.Id)) {
            const std::weak_ptr<const Project> released = actual.GetProject(bank.Id);
            actual.Unload(bank.Id);
            expected.Unload(bank.Id);
            require(released.expired(), "Library pins an unloaded bank");
            compare(actual, expected);
        }
    }
}
// Exchanged samples and the definitions around them survive unloads.
void checkExchange() {
    const auto make = [](unsigned char bank, unsigned char sample, float peak, std::uint32_t version) {
        Builder builder(bank, version);
        builder.Add(1);
        builder.Add(2);
        builder.Result.Sources = {};
        for (auto entry = builder.Result.EncodedObjects.begin(); entry != builder.Result.EncodedObjects.end();) {
            if (entry->first.first == typeid(Sound::Sample)) entry = builder.Result.EncodedObjects.erase(entry);
            else ++entry;
        }
        Sound::Bank sounds{};
        sounds.Samples.emplace_back();
        sounds.Samples.back().Peak = peak;
        builder.Result.Sources.Banks.push_back(std::move(sounds));
        builder.Result.Sources.Waves.emplace(Bank::Guid{sample}, Bank::Wave{0, 0, Bank::LoadingMode::Compressed});
        builder.Result.EncodedObjects.emplace(ResourceKey{typeid(Sound::Sample), Bank::Guid{sample}}, "sample");
        return builder.Result;
    };
    // The exchanged bank owns the shared resources, waits behind the owner,
    // or waits behind a newer format.
    for (const unsigned char exchanged : {1, 2, 3}) {
        Library live;
        Library prepared;
        std::weak_ptr<const Project> old;
        for (const unsigned char bank : {2, 1, 3}) {
            live.Load(make(bank, static_cast<unsigned char>(bank + 10), 0.25f, bank == 3 ? 134 : 142));
            if (bank == exchanged) old = live.GetProject(Bank::Guid{bank});
        }
        prepared.Load(make(exchanged, static_cast<unsigned char>(exchanged + 10), 0.75f, exchanged == 3 ? 134 : 142));
        live.ExchangeSamples(prepared, Bank::Guid{exchanged});
        prepared = {};
        require(old.expired(), "Exchanging samples kept a waiting definition of the old bank");
        const Bank::Guid wave{static_cast<unsigned char>(exchanged + 10)};
        const auto revision = live.GetSampleRevision(wave);
        require(revision == live.GetRevision(), "Exchanging samples did not mark the new revision");
        for (const unsigned char bank : {1, 2, 3}) {
            if (bank == exchanged) continue;
            live.Unload(Bank::Guid{bank});
            require(live.Require<Sound::Sample>(wave).Peak == 0.75f && live.GetSampleRevision(wave) == revision,
                "Unloading another bank reverted exchanged samples");
        }
        require(live.GetOwner<Curve>(Bank::Guid{2}) == live.GetProject(Bank::Guid{exchanged}), "Exchanged bank did not inherit a shared resource");
        live.Unload(Bank::Guid{exchanged});
        require(!live.GetSampleRevision(wave) && live.GetAll<Bus>().empty(), "Library kept resources of its last bank");
    }
}
// FMOD finds a path in any case but reports it as the bank spells it.
void checkPaths() {
    const auto make = [](unsigned char bank, std::vector<Bank::CatalogEntry> catalog) {
        Builder builder(bank, 142);
        builder.Result.Catalog = std::move(catalog);
        return builder.Result;
    };
    const Bank::Guid first{1};
    const Bank::Guid second{2};
    const Bank::Guid third{3};
    Library library;
    library.Load(make(1, {{first, "event:/SFX/Dash"}, {third, "event:/\xc3\x84"}}));
    for (const auto* path : {"event:/SFX/Dash", "event:/sfx/dash", "EVENT:/SFX/DASH"}) {
        require(library.FindId(path) == first, "Library does not find a path in another case");
    }
    require(library.GetPath(first) == "event:/SFX/Dash", "Library changed the spelling of a path");
    require(rejects([&] { library.FindId("event:/SFX/Das"); }) && rejects([&] { library.FindId("event:/SFX\\Dash"); }),
        "Library finds a path that is not there");
    // Only ASCII letters fold; other bytes, here of an umlaut, are compared.
    require(library.FindId("Event:/\xc3\x84") == third && rejects([&] { library.FindId("event:/\xc3\xa4"); }),
        "Library folds bytes outside ASCII");
    // Both load orders give the same answers when paths differ only in case.
    library.Load(make(2, {{second, "event:/SFX/DASH"}, {second, "event:/sfx/dash"}}));
    Library reversed;
    reversed.Load(*library.GetProject(Bank::Guid{2}));
    reversed.Load(*library.GetProject(Bank::Guid{1}));
    for (const auto* current : {&library, &reversed}) {
        require(current->FindId("event:/SFX/Dash") == first && current->FindId("event:/SFX/DASH") == second
            && current->FindId("event:/sfx/dash") == second, "Library prefers another spelling to the exact path");
        require(current->FindId("event:/Sfx/Dash") == second, "Library does not fall back to the first spelling");
        require(current->GetPath(first) == "event:/SFX/Dash" && current->GetPath(second) == "event:/SFX/DASH", "Library mixes up spellings");
    }
    require(rejects([&] { library.Load(make(3, {{third, "event:/sfx/DASH"}, {first, "event:/SFX/DASH"}})); }), "Library accepted a conflicting path");
    require(rejects([&] { library.GetProject(Bank::Guid{3}); }) && library.FindId("event:/sfx/DASH") == second, "Rejected bank left a path behind");
    library.Unload(Bank::Guid{2});
    require(library.FindId("event:/SFX/DASH") == first, "Library kept a spelling of an unloaded bank");
    library.Unload(Bank::Guid{1});
    require(rejects([&] { library.FindId("event:/SFX/Dash"); }), "Library kept a path of an unloaded bank");
}
}
void CheckLibrary() {
    checkOrders();
    checkExchange();
    checkPaths();
}
