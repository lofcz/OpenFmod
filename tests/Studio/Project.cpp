#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Project/Sources.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Context.hpp"
#include "../Data/Writer.hpp"
#include "../Data/Bank.hpp"
#include <stdexcept>
#include <cmath>
#include "OpenFmod/Audio/PcmSource.hpp"
namespace {
std::string project(unsigned char identity, float value) {
    using namespace TestData;
    std::string version;
    Append(version, 142, 4);
    std::string count;
    Append(count, 1, 4);
    std::string curve(32, '\0');
    curve[0] = 7;
    Append(curve, 3, 2);
    Append(curve, 16, 2);
    Append(curve, 0, 4);
    AppendFloat(curve, value);
    AppendFloat(curve, 0);
    Append(curve, 3, 4);
    std::string controller(52, '\0');
    controller[0] = 7;
    controller[32] = 7;
    std::string id(16, '\0');
    id[0] = static_cast<char>(identity);
    std::string body = "PROJ" + TestData::Chunk("BNKI", id) + TestData::Chunk("SNDH", {}) + TestData::Chunk("STDT", {});
    body += TestData::Chunk("LIST", "WAVS");
    body += TestData::Chunk("LIST", "CRVS" + TestData::Chunk("LCNT", count) + TestData::Chunk("CURV", curve));
    body += TestData::Chunk("LIST", "CTRS" + TestData::Chunk("LCNT", count) + TestData::Chunk("CTRL", controller));
    std::string masters;
    Append(masters, 2, 4);
    body += TestData::Chunk("LIST", "MBSS" + TestData::Chunk("LCNT", masters) + Bus(8, 0, "MB") + Bus(9, 0, "MB"));
    body += TestData::Chunk("LIST", "GBSS" + TestData::Chunk("LCNT", count) + Bus(10, 9, "GB"));
    return TestData::Chunk("RIFF", "FEV " + TestData::Chunk("FMT ", version) + TestData::Chunk("LIST", body));
}
}
void CheckProject() {
    using namespace OpenFmod::Studio;
    Library library;
    const auto first = library.Load(project(1, 3));
    const auto second = library.Load(project(2, 3));
    OpenFmod::Bank::Guid id{};
    id[0] = 7;
    if (library.Require<Curve>(id).Evaluate(0) != 3 || library.Require<Controller>(id).CurveId != id) {
        throw std::runtime_error("Resource identities must be scoped by type");
    }
    if (!library.Contains<Curve>(id) || library.GetAll<Curve>().size() != 1) throw std::runtime_error("Incorrect typed resource enumeration");
    Event event;
    event.InputBus[0] = 8;
    event.MasterBus[0] = 9;
    OpenFmod::Bank::Guid group{};
    group[0] = 10;
    event.Groups.push_back(group);
    BusGraph graph(library, 48000);
    const auto scope1 = graph.CreateScope(event);
    const auto scope2 = graph.CreateScope(event);
    if (&graph.GetMixer(group, scope1) == &graph.GetMixer(group, scope2)
        || &graph.GetMixer(event.InputBus, scope1) != &graph.GetMixer(event.InputBus, scope2)) {
        throw std::runtime_error("Local and shared bus scope isolation failed");
    }
    std::array<float, 32> silent{};
    graph.Render(silent.data(), 16);
    auto pcm = std::make_shared<OpenFmod::Audio::PcmData>();
    pcm->Layout = {48000, 2, 32};
    pcm->Samples.assign(64, 1);
    graph.GetMixer(group, scope1).Play(std::make_unique<OpenFmod::Audio::PcmSource>(pcm));
    graph.SetVolume(group, 0.5f, scope1);
    graph.SetSnapshots({{group, 0, {0, -80, 50, false}}});
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.25f) > 0.0001f) throw std::runtime_error("Snapshot did not preserve user bus volume");
    graph.SetSnapshots({});
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.5f) > 0.0001f) throw std::runtime_error("Removing snapshot did not restore bus volume");
    graph.GetMixer(group, scope1).Play(std::make_unique<OpenFmod::Audio::PcmSource>(pcm));
    graph.SetLevels(group, -6.0206f, 0, scope1);
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.25f) > 0.0001f) throw std::runtime_error("Animated bus gain replaced user volume");
    graph.SetSnapshots({{group, 0, {0, -80, 50, false}}});
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.125f) > 0.0001f) throw std::runtime_error("Snapshot ignored animated bus gain");
    graph.SetSnapshots({});
    graph.SetLevels(group, 0, 0, scope1);
    const auto nested = graph.CreateScope(event, scope1, group);
    graph.GetMixer(group, nested).Play(std::make_unique<OpenFmod::Audio::PcmSource>(pcm));
    graph.SetVolume(group, 0.25f, nested);
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.125f) > 0.0001f) throw std::runtime_error("Nested event bypassed its parent track");
    bool parentRejected = false;
    try { graph.RemoveScope(scope1); }
    catch (const OpenFmod::FormatError&) { parentRejected = true; }
    if (!parentRejected) throw std::runtime_error("Removing parent scope invalidated a nested event");
    graph.RemoveScope(nested);
    graph.RemoveScope(scope1);
    graph.RemoveScope(scope2);
    const auto retained = library.Retain<Curve>(id);
    library.Unload(first);
    if (library.Require<Curve>(id).Evaluate(0) != 3 || retained->Evaluate(0) != 3) {
        throw std::runtime_error("Unloading a shared resource invalidated its owners");
    }
    const auto revision = library.GetRevision();
    bool rejected = false;
    try { library.Load(project(3, 5)); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected || library.GetRevision() != revision || library.Require<Curve>(id).Evaluate(0) != 3) {
        throw std::runtime_error("Conflicting bank load changed the resource library");
    }
    graph.SetVolume(event.InputBus, 0.25f);
    library.Unload(second);
    graph.Refresh();
    library.Load(project(4, 3));
    graph.Refresh();
    graph.GetMixer(event.InputBus).Play(std::make_unique<OpenFmod::Audio::PcmSource>(pcm));
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (value != 1) throw std::runtime_error("Reloaded bank retained an unloaded bus processor or control");
    library.Unload(OpenFmod::Bank::Guid{4});
    graph.Refresh();
    if (library.GetRevision() != revision + 3) throw std::runtime_error("Bank unload did not invalidate cached resource indices");
    if (retained->Evaluate(0) != 3) throw std::runtime_error("Active resource did not survive bank unload");
    bool missingRejected = false;
    try { library.Require<Curve>(id); }
    catch (const OpenFmod::FormatError&) { missingRejected = true; }
    if (!missingRejected) throw std::runtime_error("Unloaded resource remains available");

    // Library::ExchangeSamples and System::ExchangeSamples hot-swap contract.
    {
        auto makeWaveProject = [](unsigned char bankId, unsigned char waveId, float peak, std::uint32_t version = 142, std::string_view encoded = "wave") {
            Project result{};
            result.Id[0] = bankId;
            result.Version = version;
            OpenFmod::Bank::Guid wave{};
            wave[0] = waveId;
            OpenFmod::Sound::Sample sample{};
            sample.Rate = 48000;
            sample.Channels = 2;
            sample.Frames = 64;
            sample.Peak = peak;
            OpenFmod::Sound::Bank bank{};
            bank.Samples.push_back(std::move(sample));
            result.Sources.Banks.push_back(std::move(bank));
            result.Sources.Waves.emplace(wave, OpenFmod::Bank::Wave{0, 0, OpenFmod::Bank::LoadingMode::Compressed});
            result.EncodedObjects.emplace(ResourceKey{typeid(OpenFmod::Sound::Sample), wave}, encoded);
            return result;
        };
        const OpenFmod::Bank::Guid bankId{20}, otherId{21}, waveId{30};
        Library live, prepared;
        live.Load(makeWaveProject(20, 30, 0.25f));
        live.Load(makeWaveProject(21, 31, 0.5f));
        prepared.Load(makeWaveProject(20, 30, 0.75f));
        const auto liveRev = live.GetRevision();
        const auto prepRev = prepared.GetRevision();
        live.ExchangeSamples(prepared, bankId);
        if (live.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.75f
            || prepared.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.25f
            || live.GetRevision() != liveRev + 1 || prepared.GetRevision() != prepRev + 1) {
            throw std::runtime_error("Library::ExchangeSamples did not swap samples and advance revisions");
        }
        // Unloading an unrelated bank must keep the exchanged sample.
        live.Unload(otherId);
        if (live.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.75f) {
            throw std::runtime_error("Unloading an unrelated bank reverted exchanged samples");
        }
        // Swapping back restores the original sample cleanly.
        live.ExchangeSamples(prepared, bankId);
        if (live.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.25f) {
            throw std::runtime_error("Library::ExchangeSamples failed on second swap");
        }
        // Changed definitions must be rejected without mutating either library.
        Library changed;
        changed.Load(makeWaveProject(20, 30, 0.9f, 142, "diff"));
        bool definitionRejected = false;
        try { live.ExchangeSamples(changed, bankId); }
        catch (const OpenFmod::FormatError&) { definitionRejected = true; }
        if (!definitionRejected || live.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.25f) {
            throw std::runtime_error("Library::ExchangeSamples accepted changed event definitions");
        }
        // Shared samples across loaded banks must be rejected even if bankId owns the active entry.
        live.Load(makeWaveProject(22, 30, 0.25f));
        bool sharedRejected = false;
        try { live.ExchangeSamples(prepared, bankId); }
        catch (const OpenFmod::FormatError&) { sharedRejected = true; }
        if (!sharedRejected || live.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.25f) {
            throw std::runtime_error("Library::ExchangeSamples allowed replacing a shared sample");
        }
        // Shadowed legacy samples must also be rejected.
        Library shadowedLive, shadowedPrepared;
        shadowedLive.Load(makeWaveProject(20, 30, 0.25f, 142));
        shadowedLive.Load(makeWaveProject(23, 30, 0.25f, 134));
        shadowedPrepared.Load(makeWaveProject(20, 30, 0.75f, 142));
        bool shadowedRejected = false;
        try { shadowedLive.ExchangeSamples(shadowedPrepared, bankId); }
        catch (const OpenFmod::FormatError&) { shadowedRejected = true; }
        if (!shadowedRejected) throw std::runtime_error("Library::ExchangeSamples allowed replacing a shadowed sample");
        // System::ExchangeSamples and SourceLibrary::Invalidate.
        System runtime(48000);
        runtime.LoadBank(makeWaveProject(20, 30, 0.25f));
        Library nextSystem;
        nextSystem.Load(makeWaveProject(20, 30, 0.8f));
        runtime.ExchangeSamples(nextSystem, bankId);
        runtime.GetContext().Sources.Invalidate(waveId);
        if (runtime.GetContext().Resources.Require<OpenFmod::Sound::Sample>(waveId).Peak != 0.8f) {
            throw std::runtime_error("System::ExchangeSamples did not swap runtime samples");
        }
    }

    // BusGraph::updateEffects must retry snapshots on buses without EffectProperties when refresh is set.
    {
        Library staticLib;
        Project mix{};
        mix.Id = {50};
        const OpenFmod::Bank::Guid busId{51}, effectId{52};
        auto& bus = mix.Buses[busId];
        bus.Id = busId;
        bus.ChannelLayout = static_cast<unsigned>(OpenFmod::Audio::SpeakerMode::Stereo);
        bus.PreEffects.push_back({effectId});
        auto& effect = mix.Effects[effectId];
        effect.Id = effectId;
        effect.Type = 7; // Fader, no automated EffectProperties.
        effect.Parameters = {0.f, 0.f};
        staticLib.Load(mix);
        BusGraph staticGraph(staticLib, 48000);
        staticGraph.Resolve(busId);
        std::array<float, 2> out{};
        staticGraph.Render(out.data(), 1);
        bool snapFailed = false;
        try { staticGraph.SetSnapshots({{effectId, 1002, {}}}); }
        catch (const OpenFmod::FormatError&) { snapFailed = true; }
        if (!snapFailed) throw std::runtime_error("Invalid snapshot target on static bus was accepted");
        bool renderFailed = false;
        try { staticGraph.Render(out.data(), 1); }
        catch (const OpenFmod::FormatError&) { renderFailed = true; }
        if (!renderFailed) throw std::runtime_error("BusGraph::updateEffects skipped refresh on bus with empty EffectProperties");
        staticGraph.SetSnapshots({});
        staticGraph.Render(out.data(), 1);
    }
}
