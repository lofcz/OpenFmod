#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Project/Sources.hpp"
#include "OpenFmod/Studio/Project/IPcmCache.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Context.hpp"
#include "OpenFmod/Sound/Vorbis/State.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "../Data/Writer.hpp"
#include "../Data/Bank.hpp"
#include <vorbis/vorbisenc.h>
#include <chrono>
#include <future>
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
    pcm->Layout = {48000, 2, 1024};
    pcm->Samples.assign(2048, 1);
    const auto voice = graph.GetMixer(group, scope1).Play(std::make_unique<OpenFmod::Audio::PcmSource>(pcm));
    // A sounding bus takes 64 frames to reach a new gain.
    const auto settle = [&graph] {
        std::array<float, 128> passed{};
        graph.Render(passed.data(), 64);
    };
    graph.SetVolume(group, 0.5f, scope1);
    graph.SetSnapshots({{group, 0, {0, -80, 50, false}}});
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.25f) > 0.0001f) throw std::runtime_error("Snapshot did not preserve user bus volume");
    graph.SetSnapshots({});
    settle();
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.5f) > 0.0001f) throw std::runtime_error("Removing snapshot did not restore bus volume");
    graph.SetLevels(group, -6.0206f, 0, scope1);
    settle();
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.25f) > 0.0001f) throw std::runtime_error("Animated bus gain replaced user volume");
    graph.SetSnapshots({{group, 0, {0, -80, 50, false}}});
    settle();
    graph.Render(silent.data(), 16);
    for (const auto value : silent) if (std::abs(value - 0.125f) > 0.0001f) throw std::runtime_error("Snapshot ignored animated bus gain");
    graph.SetSnapshots({});
    graph.SetLevels(group, 0, 0, scope1);
    graph.GetMixer(group, scope1).Stop(voice);
    settle();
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

        // Library::ExchangeSamples must release old Project::Storage (rebinding non-sample objects
        // and shadowed entries) and reject Catalog mismatches.
        {
            const OpenFmod::Bank::Guid rebindBank{60}, legacyBank{61}, rebindWave{62}, legacyWave{63}, curveId{64};
            auto makeFullProject = [&](unsigned char bankByte, unsigned char waveByte, float peak,
                                       std::uint32_t version, std::string catalogPath,
                                       std::weak_ptr<const void>* storageOut = nullptr) {
                Project result{};
                auto storage = std::make_shared<std::string>(64, static_cast<char>(bankByte));
                if (storageOut) *storageOut = storage;
                result.Storage = std::move(storage);
                result.Id[0] = bankByte;
                result.Version = version;
                OpenFmod::Bank::Guid wave{};
                wave[0] = waveByte;
                OpenFmod::Sound::Sample sample{};
                sample.Rate = 48000;
                sample.Channels = 2;
                sample.Frames = 64;
                sample.Peak = peak;
                OpenFmod::Sound::Bank bank{};
                bank.Samples.push_back(std::move(sample));
                result.Sources.Banks.push_back(std::move(bank));
                result.Sources.Waves.emplace(wave, OpenFmod::Bank::Wave{0, 0, OpenFmod::Bank::LoadingMode::Compressed});
                result.EncodedObjects.emplace(ResourceKey{typeid(OpenFmod::Sound::Sample), wave}, "wave");
                result.Curves.emplace(curveId, Curve(curveId, {}, {{0, 3.0f, 0.0f, Interpolation::Exponential}}));
                result.EncodedObjects.emplace(ResourceKey{typeid(Curve), curveId}, "curve");
                if (!catalogPath.empty()) {
                    result.Catalog.push_back(OpenFmod::Bank::CatalogEntry{curveId, std::move(catalogPath)});
                }
                return result;
            };
            std::weak_ptr<const void> oldStorage, oldLegacyStorage;
            Library liveRebind;
            liveRebind.Load(makeFullProject(60, 62, 0.25f, 142, "event:/test/rebind", &oldStorage));
            liveRebind.Load(makeFullProject(61, 63, 0.35f, 134, "", &oldLegacyStorage));

            // Catalog mismatch must be rejected without mutating either library.
            {
                Library mismatchCatalog;
                mismatchCatalog.Load(makeFullProject(60, 62, 0.9f, 142, "event:/test/different"));
                const auto beforeRev = liveRebind.GetRevision();
                bool catalogRejected = false;
                try { liveRebind.ExchangeSamples(mismatchCatalog, rebindBank); }
                catch (const OpenFmod::FormatError&) { catalogRejected = true; }
                if (!catalogRejected || liveRebind.GetRevision() != beforeRev
                    || liveRebind.Require<OpenFmod::Sound::Sample>(rebindWave).Peak != 0.25f) {
                    throw std::runtime_error("Library::ExchangeSamples accepted a mismatched catalog");
                }
            }

            // Swapping the owning bank must rebind non-sample objects so old Storage expires.
            {
                Library preparedRebind;
                preparedRebind.Load(makeFullProject(60, 62, 0.75f, 142, "event:/test/rebind"));
                liveRebind.ExchangeSamples(preparedRebind, rebindBank);
            }
            if (!oldStorage.expired()) {
                throw std::runtime_error("Library::ExchangeSamples pinned old Project::Storage via non-sample objects");
            }
            if (liveRebind.GetOwner<Curve>(curveId) != liveRebind.GetProject(rebindBank)
                || liveRebind.Require<Curve>(curveId).Evaluate(0) != 3.0f
                || liveRebind.Require<OpenFmod::Sound::Sample>(rebindWave).Peak != 0.75f) {
                throw std::runtime_error("Library::ExchangeSamples did not rebind non-sample resources to new Project");
            }

            // Swapping a shadowed legacy bank must rebind shadowed entries so old legacy Storage expires.
            {
                Library preparedLegacy;
                preparedLegacy.Load(makeFullProject(61, 63, 0.85f, 134, ""));
                liveRebind.ExchangeSamples(preparedLegacy, legacyBank);
            }
            if (!oldLegacyStorage.expired()) {
                throw std::runtime_error("Library::ExchangeSamples pinned old Project::Storage via shadowed entries");
            }
            if (liveRebind.Require<OpenFmod::Sound::Sample>(legacyWave).Peak != 0.85f) {
                throw std::runtime_error("Library::ExchangeSamples did not swap shadowed legacy bank sample");
            }
        }

        // SourceLibrary + IPcmCache must bypass stale cached PCM after ExchangeSamples and Invalidate.
        {
            struct MockPcmCache final : public IPcmCache {
                std::map<OpenFmod::Bank::Guid, std::shared_ptr<const OpenFmod::Audio::PcmData>> Entries;
                unsigned Reads = 0;
                unsigned Writes = 0;
                std::shared_ptr<const OpenFmod::Audio::PcmData> Read(
                    const OpenFmod::Bank::Guid& wave, const OpenFmod::Audio::Format& format) override {
                    ++Reads;
                    const auto found = Entries.find(wave);
                    if (found == Entries.end()) return nullptr;
                    const auto& layout = found->second->Layout;
                    if (layout.Rate != format.Rate || layout.Channels != format.Channels || layout.Frames != format.Frames) {
                        return nullptr;
                    }
                    return found->second;
                }
                void Write(const OpenFmod::Bank::Guid& wave, const OpenFmod::Audio::PcmData& data) override {
                    ++Writes;
                    Entries[wave] = std::make_shared<OpenFmod::Audio::PcmData>(data);
                }
            };
            const auto encodeSine = [](float sign, std::uint32_t frames) {
                OpenFmod::Sound::Vorbis::State encoder;
                if (vorbis_encode_init_vbr(&encoder.Info, 1, 48000, 0.4f)) {
                    throw std::runtime_error("Cannot initialize Vorbis encoder for PCM cache test");
                }
                if (vorbis_analysis_init(&encoder.Dsp, &encoder.Info)
                    || vorbis_block_init(&encoder.Dsp, &encoder.Block)) {
                    throw std::runtime_error("Cannot initialize Vorbis analysis for PCM cache test");
                }
                ogg_packet identification{}, comment{}, setup{};
                if (vorbis_analysis_headerout(&encoder.Dsp, &encoder.Comment, &identification, &comment, &setup)) {
                    throw std::runtime_error("Cannot emit Vorbis headers for PCM cache test");
                }
                OpenFmod::Sound::Sample sample{};
                sample.Rate = 48000;
                sample.Channels = 1;
                sample.Frames = frames;
                sample.VorbisSetup = OpenFmod::Binary::Crc32(
                    {reinterpret_cast<const char*>(setup.packet), static_cast<std::size_t>(setup.bytes)});
                float** pcm = vorbis_analysis_buffer(&encoder.Dsp, static_cast<int>(frames));
                if (!pcm) throw std::runtime_error("Cannot allocate Vorbis PCM buffer");
                for (std::size_t frame = 0; frame < frames; ++frame) {
                    pcm[0][frame] = sign * 0.25f * std::sin(static_cast<float>(frame) * 0.057595865f);
                }
                if (vorbis_analysis_wrote(&encoder.Dsp, static_cast<int>(frames))
                    || vorbis_analysis_wrote(&encoder.Dsp, 0)) {
                    throw std::runtime_error("Cannot finalize Vorbis PCM buffer");
                }
                auto bytes = std::make_shared<std::string>();
                while (vorbis_analysis_blockout(&encoder.Dsp, &encoder.Block) == 1) {
                    if (vorbis_analysis(&encoder.Block, nullptr) || vorbis_bitrate_addblock(&encoder.Block)) {
                        throw std::runtime_error("Cannot encode Vorbis test block");
                    }
                    ogg_packet packet{};
                    while (vorbis_bitrate_flushpacket(&encoder.Dsp, &packet)) {
                        bytes->push_back(static_cast<char>(packet.bytes & 255));
                        bytes->push_back(static_cast<char>((packet.bytes >> 8) & 255));
                        bytes->append(reinterpret_cast<const char*>(packet.packet), static_cast<std::size_t>(packet.bytes));
                    }
                }
                sample.Data = *bytes;
                return std::pair<std::shared_ptr<const void>, OpenFmod::Sound::Sample>{std::move(bytes), std::move(sample)};
            };
            const auto checkSignalSign = [](OpenFmod::Audio::IAudioSource& source, float expectedSign, std::uint32_t frames) {
                std::vector<float> output(frames);
                if (source.Read(output.data(), frames) != frames) {
                    throw std::runtime_error("Unexpected decoded PCM read length");
                }
                double error = 0.0;
                for (std::size_t frame = 0; frame < frames; ++frame) {
                    const double expected = expectedSign * 0.25 * std::sin(static_cast<double>(frame) * 0.057595865);
                    const double diff = output[frame] - expected;
                    error += diff * diff;
                }
                if (std::sqrt(error / frames) > 0.02) {
                    throw std::runtime_error("Decoded PCM did not match expected swapped waveform");
                }
            };
            constexpr std::uint32_t testFrames = 2048;
            const OpenFmod::Bank::Guid cacheBank{70}, warmWave{71}, coldWave{72};
            auto makeVorbisBank = [&](float warmSign, float coldSign) {
                Project result{};
                result.Id = cacheBank;
                result.Version = 142;
                auto warm = encodeSine(warmSign, testFrames);
                auto cold = encodeSine(coldSign, testFrames);
                auto storages = std::make_shared<std::pair<std::shared_ptr<const void>, std::shared_ptr<const void>>>(
                    std::move(warm.first), std::move(cold.first));
                result.Storage = std::move(storages);
                OpenFmod::Sound::Bank bank{};
                bank.Samples.push_back(std::move(warm.second));
                bank.Samples.push_back(std::move(cold.second));
                result.Sources.Banks.push_back(std::move(bank));
                result.Sources.Waves.emplace(warmWave, OpenFmod::Bank::Wave{0, 0, OpenFmod::Bank::LoadingMode::Decoded});
                result.Sources.Waves.emplace(coldWave, OpenFmod::Bank::Wave{0, 1, OpenFmod::Bank::LoadingMode::Decoded});
                result.EncodedObjects.emplace(ResourceKey{typeid(OpenFmod::Sound::Sample), warmWave}, "warm");
                result.EncodedObjects.emplace(ResourceKey{typeid(OpenFmod::Sound::Sample), coldWave}, "cold");
                return result;
            };
            auto cache = std::make_shared<MockPcmCache>();
            // Pre-populate coldWave in the external PCM cache with stale +1.0f sign data.
            {
                OpenFmod::Audio::PcmData stale{};
                stale.Layout = {48000, 1, testFrames};
                stale.Samples.resize(testFrames);
                for (std::size_t frame = 0; frame < testFrames; ++frame) {
                    stale.Samples[frame] = 0.25f * std::sin(static_cast<float>(frame) * 0.057595865f);
                }
                cache->Entries[coldWave] = std::make_shared<OpenFmod::Audio::PcmData>(std::move(stale));
            }
            System cachedRuntime(48000);
            cachedRuntime.SetPcmCache(cache);
            cachedRuntime.LoadBank(makeVorbisBank(1.0f, 1.0f));
            // Warm up warmWave (cache miss -> decodes +1.0f -> writes cache).
            auto warmBefore = cachedRuntime.GetContext().Sources.Create(warmWave);
            checkSignalSign(*warmBefore, 1.0f, testFrames);
            if (cache->Writes != 1) throw std::runtime_error("Initial decode did not populate PCM cache");

            // Exchange samples with identical {Rate, Channels, Frames} but inverted waveform (-1.0f).
            Library swapped;
            swapped.Load(makeVorbisBank(-1.0f, -1.0f));
            cachedRuntime.ExchangeSamples(swapped, cacheBank);

            // Both the previously decoded warmWave and the never-decoded coldWave must bypass stale cache.
            const auto readsBeforeSwapPlay = cache->Reads;
            auto warmAfter = cachedRuntime.GetContext().Sources.Create(warmWave);
            checkSignalSign(*warmAfter, -1.0f, testFrames);
            auto coldAfter = cachedRuntime.GetContext().Sources.Create(coldWave);
            checkSignalSign(*coldAfter, -1.0f, testFrames);
            if (cache->Reads != readsBeforeSwapPlay || cache->Writes != 3) {
                throw std::runtime_error("SourceLibrary did not bypass stale PCM cache and overwrite after ExchangeSamples");
            }

            // Direct SourceLibrary::Invalidate must also bypass cache->Read and overwrite cache->Write.
            const auto readsBeforeInvalidate = cache->Reads;
            const auto writesBeforeInvalidate = cache->Writes;
            cachedRuntime.GetContext().Sources.Invalidate(warmWave);
            auto warmRevalidated = cachedRuntime.GetContext().Sources.Create(warmWave);
            checkSignalSign(*warmRevalidated, -1.0f, testFrames);
            if (cache->Reads != readsBeforeInvalidate || cache->Writes != writesBeforeInvalidate + 1) {
                throw std::runtime_error("SourceLibrary::Invalidate did not bypass stale PCM cache");
            }

            // System::PrepareBank must not keep a mixer waiting while it decodes.
            struct WaitingCache final : public IPcmCache {
                OpenFmod::Bank::Guid Slow{};
                std::promise<void> Entered;
                std::promise<void> Released;
                bool Waited = true;
                std::shared_ptr<const OpenFmod::Audio::PcmData> Read(const OpenFmod::Bank::Guid& wave, const OpenFmod::Audio::Format&) override {
                    if (wave == Slow) {
                        Entered.set_value();
                        Waited = Released.get_future().wait_for(std::chrono::seconds(10)) == std::future_status::ready;
                    }
                    return {};
                }
                void Write(const OpenFmod::Bank::Guid&, const OpenFmod::Audio::PcmData&) override {}
            };
            auto waiting = std::make_shared<WaitingCache>();
            waiting->Slow = coldWave;
            System shared(48000);
            shared.SetPcmCache(waiting);
            shared.LoadBank(makeVorbisBank(1.0f, -1.0f));
            shared.GetContext().Sources.Prepare(warmWave);
            auto preparing = std::async(std::launch::async, [&] { shared.PrepareBank(cacheBank); });
            waiting->Entered.get_future().wait();
            checkSignalSign(*shared.GetContext().Sources.Create(warmWave), 1.0f, testFrames);
            std::vector<float> block(2048);
            shared.Render(block.data(), block.size() / 2);
            waiting->Released.set_value();
            preparing.get();
            if (!waiting->Waited) throw std::runtime_error("PrepareBank blocked a prepared sound while decoding");
            checkSignalSign(*shared.GetContext().Sources.Create(coldWave), -1.0f, testFrames);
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
