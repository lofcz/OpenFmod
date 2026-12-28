#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Audio/Dynamics/SignalTap.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include "OpenFmod/Studio/Runtime/Context.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>
void CheckAudioGraph() {
    OpenFmod::Audio::Graph graph(48000);
    auto pitch = [&](std::uint64_t id, float expected) {
        if (graph.GetMixer(id).GetPitch() != expected)
            throw std::runtime_error("Incorrect inherited bus pitch");
    };
    auto reject = [](auto action) {
        try {
            action();
        } catch (const OpenFmod::FormatError&) {
            return;
        }
        throw std::runtime_error("Expected audio graph validation failure");
    };

    const auto a = graph.AddBus(0);
    const auto b = graph.AddBus(0);
    const auto first = graph.AddBus(a);
    const auto middle = graph.AddBus(a);
    const auto last = graph.AddBus(a);
    const auto leaf = graph.AddBus(first);
    graph.SetPitch(0, .5f);
    graph.SetPitch(a, 2.f);
    graph.SetPitch(first, 4.f);
    graph.SetPitch(leaf, .25f);
    pitch(a, 1.f);
    pitch(first, 4.f);
    pitch(leaf, 1.f);
    pitch(b, .5f);

    reject([&] { graph.RemoveBus(a); });
    graph.RemoveBus(middle);
    // Overflow in a descendant must leave the entire branch unchanged.
    reject([&] { graph.SetPitch(a, std::numeric_limits<float>::max()); });
    pitch(a, 1.f);
    pitch(first, 4.f);
    pitch(last, 1.f);
    graph.SetPitch(first, 2.f);
    pitch(leaf, .5f);
    graph.SetPitch(a, 3.f);
    pitch(first, 3.f);
    pitch(last, 1.5f);
    pitch(leaf, .75f);
    pitch(b, .5f);

    graph.RemoveBus(last);
    graph.RemoveBus(leaf);
    graph.RemoveBus(first);
    pitch(graph.AddBus(a), 1.5f);
    graph.SetPitch(0, 1.f);
    pitch(a, 3.f);
    pitch(b, 1.f);

    // A return hears a send after its delay, whatever the size of the blocks.
    using namespace OpenFmod::Audio;
    for (const std::size_t block : {64, 37, 100}) {
        Graph sending(48000);
        const auto source = sending.AddBus(0);
        const auto target = sending.AddBus(0);
        sending.AddDependency(source, target);
        sending.SetSendDelay(100);
        auto send = std::make_shared<Graph::Send>();
        send->Destination = target;
        send->Gain = 1;
        sending.AddSend(source, ProcessingStage::BeforeFader, send);
        auto pcm = std::make_shared<PcmData>();
        pcm->Layout = {48000, 2, 400};
        pcm->Samples.assign(800, 1);
        sending.GetMixer(source).Play(std::make_unique<PcmSource>(pcm));
        std::vector<float> heard(2 * 400);
        for (std::size_t frame = 0; frame < 400; frame += block)
            sending.Render(heard.data() + 2 * frame, std::min<std::size_t>(block, 400 - frame));
        if (heard[2 * 99] != 1 || heard[2 * 100] != 2 || heard[2 * 300] != 2) throw std::runtime_error("A send arrives at another time");
    }

    // Shrinking render blocks must not overlap or reorder queued send audio,
    // while sends from distinct buses in the same block still sum together.
    {
        Graph shrinking(48000);
        const auto s1 = shrinking.AddBus(0);
        const auto s2 = shrinking.AddBus(0);
        const auto target = shrinking.AddBus(0);
        shrinking.SetGain(s1, 0);
        shrinking.SetGain(s2, 0);
        shrinking.SetSendDelay(32);
        auto send1 = std::make_shared<Graph::Send>();
        send1->Destination = target;
        send1->Gain = 1;
        auto send2 = std::make_shared<Graph::Send>();
        send2->Destination = target;
        send2->Gain = 1;
        shrinking.AddSend(s1, ProcessingStage::BeforeFader, send1);
        shrinking.AddSend(s2, ProcessingStage::BeforeFader, send2);
        auto ramp = std::make_shared<PcmData>();
        ramp->Layout = {48000, 2, 128};
        ramp->Samples.resize(256);
        for (std::size_t i = 0; i < 128; ++i) ramp->Samples[2 * i] = ramp->Samples[2 * i + 1] = static_cast<float>(i + 1);
        auto bias = std::make_shared<PcmData>();
        bias->Layout = {48000, 2, 128};
        bias->Samples.assign(256, 1000.f);
        shrinking.GetMixer(s1).Play(std::make_unique<PcmSource>(ramp));
        shrinking.GetMixer(s2).Play(std::make_unique<PcmSource>(bias));
        std::vector<float> out(2 * 192);
        shrinking.Render(out.data(), 64);
        for (std::size_t frame = 64; frame < 192; frame += 16) shrinking.Render(out.data() + 2 * frame, 16);
        for (std::size_t frame = 0; frame < 64; ++frame) {
            if (out[2 * frame] != 0.f) throw std::runtime_error("Delayed send arrived before initial block finished");
        }
        for (std::size_t frame = 0; frame < 128; ++frame) {
            const float expected = 1000.f + static_cast<float>(frame + 1);
            if (out[2 * (64 + frame)] != expected) throw std::runtime_error("Shrinking block overlapped or reordered delayed sends");
        }
    }

    // Zero-delay feedback send to a child bus must also stay ordered when block size shrinks.
    {
        Graph feedback(48000);
        const auto parent = feedback.AddBus(0);
        const auto child = feedback.AddBus(parent);
        auto send = std::make_shared<Graph::Send>();
        send->Destination = child;
        send->Gain = 0.5f;
        feedback.AddSend(parent, ProcessingStage::BeforeFader, send);
        auto impulse = std::make_shared<PcmData>();
        impulse->Layout = {48000, 2, 80};
        impulse->Samples.resize(160);
        for (std::size_t i = 0; i < 80; ++i) impulse->Samples[2 * i] = impulse->Samples[2 * i + 1] = static_cast<float>(i + 1);
        feedback.GetMixer(parent).Play(std::make_unique<PcmSource>(impulse));
        std::vector<float> out(2 * 144);
        feedback.Render(out.data(), 64);
        for (std::size_t frame = 64; frame < 144; frame += 16) feedback.Render(out.data() + 2 * frame, 16);
        // Frame 64..79 gets direct (65..80) + 0.5 * delayed(1..16); frame 80..127 gets 0.5 * delayed(17..64).
        if (out[2 * 64] != 65.5f || out[2 * 80] != 8.5f || out[2 * 127] != 32.0f) {
            throw std::runtime_error("Feedback send overlapped when render block shrank");
        }
    }

    // Pausing a sidechain source bus must silence its SignalTap rather than
    // throwing on block-size changes or serving stale pre-pause audio.
    {
        Graph sidechainGraph(48000);
        const auto source = sidechainGraph.AddBus(0);
        const auto consumer = sidechainGraph.AddBus(0);
        sidechainGraph.AddDependency(source, consumer);
        auto tap = std::make_shared<SignalTap>();
        sidechainGraph.AddTransform(source, ProcessingStage::BeforeFader, tap);
        OpenFmod::Studio::Effect comp;
        comp.Type = 18;
        comp.Parameters = {-20.0f, 4.0f, 1.0f, 10.0f, 0.0f, std::string("\1\0\0\0", 4), true};
        auto compressor = std::make_shared<OpenFmod::Studio::EffectProcessor>(comp, 48000);
        compressor->SetSidechains({tap});
        sidechainGraph.AddTransform(consumer, ProcessingStage::BeforeFader, compressor);

        auto loud = std::make_shared<PcmData>();
        loud->Layout = {48000, 2, 256};
        loud->Samples.assign(512, 1.0f);
        sidechainGraph.GetMixer(source).Play(std::make_unique<PcmSource>(loud));

        // Paused before first render must still prepare silent samples.
        sidechainGraph.SetPaused(source, true);
        std::vector<float> out(2 * 64);
        sidechainGraph.Render(out.data(), 32);
        const auto initial = tap->GetSamples(32);
        if (std::any_of(initial.begin(), initial.end(), [](float v) { return v != 0.f; })
            || tap->GetMeter().Peak != 0.f) {
            throw std::runtime_error("Paused sidechain tap was not silenced before first render");
        }

        // Unpause, populate tap, then pause and change block size.
        sidechainGraph.SetPaused(source, false);
        sidechainGraph.Render(out.data(), 64);
        if (tap->GetMeter().Peak != 1.0f) throw std::runtime_error("Active sidechain tap did not capture signal");
        sidechainGraph.SetPaused(source, true);
        sidechainGraph.Render(out.data(), 16);
        const auto pausedSamples = tap->GetSamples(16);
        if (std::any_of(pausedSamples.begin(), pausedSamples.end(), [](float v) { return v != 0.f; })
            || tap->GetMeter().Peak != 0.f || tap->GetMeter().Energy != 0.f) {
            throw std::runtime_error("Paused sidechain tap retained stale audio or meter");
        }
    }

    // Silencing a bus must advance its voices while suppressing direct output,
    // pre-fader sends, and sidechain taps.
    {
        Graph silenced(48000);
        const auto source = silenced.AddBus(0);
        const auto ret = silenced.AddBus(0);
        silenced.AddDependency(source, ret);
        auto send = std::make_shared<Graph::Send>();
        send->Destination = ret;
        send->Gain = 1.0f;
        silenced.AddSend(source, ProcessingStage::BeforeFader, send);
        auto tap = std::make_shared<SignalTap>();
        silenced.AddTransform(source, ProcessingStage::BeforeFader, tap);
        auto ramp = std::make_shared<PcmData>();
        ramp->Layout = {48000, 2, 100};
        ramp->Samples.resize(200);
        for (std::size_t i = 0; i < 100; ++i) ramp->Samples[2 * i] = ramp->Samples[2 * i + 1] = static_cast<float>(i + 1);
        silenced.GetMixer(source).Play(std::make_unique<PcmSource>(ramp));

        silenced.SetSilent(source, true);
        std::vector<float> out(2 * 60, 99.f);
        silenced.Render(out.data(), 60);
        if (std::any_of(out.begin(), out.end(), [](float v) { return v != 0.f; })) {
            throw std::runtime_error("Silenced bus leaked audio via direct output or pre-fader send");
        }
        const auto silentTap = tap->GetSamples(60);
        if (std::any_of(silentTap.begin(), silentTap.end(), [](float v) { return v != 0.f; })
            || tap->GetMeter().Peak != 0.f) {
            throw std::runtime_error("Silenced bus did not silence sidechain tap");
        }
        if (silenced.FramesUntilNextEnd() != std::optional<std::uint64_t>{40}) {
            throw std::runtime_error("Silenced bus did not advance voice playback");
        }

        silenced.SetSilent(source, false);
        out.assign(2 * 40, 0.f);
        silenced.Render(out.data(), 40);
        // Voice resumes at frame 60 (value 61) and contributes both directly and via ret send.
        if (out[0] != 122.f || out[2 * 39] != 200.f || silenced.FramesUntilNextEnd().has_value()) {
            throw std::runtime_error("Un-silenced bus did not resume at skipped position");
        }
    }

    // Delayed sends in BusGraph allow multi-hop and mutual return-bus feedback
    // without falsely reporting a cyclic processing dependency.
    {
        using namespace OpenFmod::Studio;
        OpenFmod::Bank::Guid bankId{}, masterId{}, g1Id{}, g2Id{}, r1Id{}, r2Id{}, s1Id{}, s2Id{}, s3Id{};
        bankId[0] = 1; masterId[0] = 2; g1Id[0] = 3; g2Id[0] = 4; r1Id[0] = 5; r2Id[0] = 6;
        s1Id[0] = 7; s2Id[0] = 8; s3Id[0] = 9;
        Project project;
        project.Id = bankId;
        auto makeBus = [](OpenFmod::Bank::Guid id, BusKind kind, OpenFmod::Bank::Guid parent) {
            Bus bus;
            bus.Id = id;
            bus.Kind = kind;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
            return bus;
        };
        auto master = makeBus(masterId, BusKind::Master, {});
        auto g1 = makeBus(g1Id, BusKind::Group, masterId);
        auto g2 = makeBus(g2Id, BusKind::Group, g1Id);
        auto r1 = makeBus(r1Id, BusKind::Return, g2Id);
        auto r2 = makeBus(r2Id, BusKind::Return, masterId);
        g1.PreEffects.push_back({s1Id, 0});
        r1.PreEffects.push_back({s2Id, 0});
        r2.PreEffects.push_back({s3Id, 0});
        project.Buses.emplace(masterId, master);
        project.Buses.emplace(g1Id, g1);
        project.Buses.emplace(g2Id, g2);
        project.Buses.emplace(r1Id, r1);
        project.Buses.emplace(r2Id, r2);
        auto makeSend = [](OpenFmod::Bank::Guid id, OpenFmod::Bank::Guid dest, float db) {
            Send send;
            send.Id = id;
            send.ReturnBus = dest;
            send.GainDecibels = db;
            return send;
        };
        project.Sends.emplace(s1Id, makeSend(s1Id, r1Id, -6.0206f));
        project.Sends.emplace(s2Id, makeSend(s2Id, r2Id, -6.0206f));
        project.Sends.emplace(s3Id, makeSend(s3Id, r1Id, -6.0206f));
        Library library;
        library.Load(std::move(project));
        BusGraph studioGraph(library, 48000);
        studioGraph.SetSendDelay(32);
        studioGraph.Resolve(g1Id);
        auto impulse = std::make_shared<PcmData>();
        impulse->Layout = {48000, 2, 16};
        impulse->Samples.assign(32, 1.0f);
        studioGraph.GetMixer(g1Id).Play(std::make_unique<PcmSource>(impulse));
        std::vector<float> out(2 * 128);
        for (std::size_t frame = 0; frame < 128; frame += 32) {
            studioGraph.Render(out.data() + 2 * frame, 32);
        }
        // Direct pulse at [0..16), delayed feedback arrives at [32..48) and [64..80).
        if (std::abs(out[0] - 1.0f) > 1e-4f || std::abs(out[2 * 32] - 0.5f) > 1e-3f || out[2 * 64] <= 0.2f) {
            throw std::runtime_error("Delayed multi-hop / mutual feedback sends did not propagate");
        }
    }

    // Silencing an ancestor bus must silence descendants immediately, suppressing
    // child sends to global returns, zeroing sidechain taps, and still advancing voices.
    {
        Graph ancestorSilenced(48000);
        const auto parent = ancestorSilenced.AddBus(0);
        const auto child = ancestorSilenced.AddBus(parent);
        const auto globalReturn = ancestorSilenced.AddBus(0);
        ancestorSilenced.AddDependency(child, globalReturn);
        auto send = std::make_shared<Graph::Send>();
        send->Destination = globalReturn;
        send->Gain = 1.0f;
        ancestorSilenced.AddSend(child, ProcessingStage::BeforeFader, send);
        auto tap = std::make_shared<SignalTap>();
        ancestorSilenced.AddTransform(child, ProcessingStage::BeforeFader, tap);
        auto ramp = std::make_shared<PcmData>();
        ramp->Layout = {48000, 2, 100};
        ramp->Samples.resize(200);
        for (std::size_t i = 0; i < 100; ++i) ramp->Samples[2 * i] = ramp->Samples[2 * i + 1] = static_cast<float>(i + 1);
        ancestorSilenced.GetMixer(child).Play(std::make_unique<PcmSource>(ramp));

        std::vector<float> out(2 * 60, 0.f);
        ancestorSilenced.Render(out.data(), 10);
        if (out[0] != 2.f || tap->GetMeter().Peak != 10.f) {
            throw std::runtime_error("Child bus did not emit audio and tap meter before ancestor silence");
        }

        ancestorSilenced.SetSilent(parent, true);
        out.assign(2 * 50, 99.f);
        ancestorSilenced.Render(out.data(), 50);
        if (std::any_of(out.begin(), out.end(), [](float v) { return v != 0.f; })) {
            throw std::runtime_error("Child of silenced ancestor leaked audio via direct output or global return send");
        }
        const auto silentTap = tap->GetSamples(50);
        if (std::any_of(silentTap.begin(), silentTap.end(), [](float v) { return v != 0.f; })
            || tap->GetMeter().Peak != 0.f || tap->GetMeter().Energy != 0.f) {
            throw std::runtime_error("Child of silenced ancestor did not silence its sidechain tap");
        }
        if (ancestorSilenced.FramesUntilNextEnd() != std::optional<std::uint64_t>{40}) {
            throw std::runtime_error("Child of silenced ancestor did not advance voice playback");
        }

        ancestorSilenced.SetSilent(parent, false);
        out.assign(2 * 40, 0.f);
        ancestorSilenced.Render(out.data(), 40);
        if (out[0] != 122.f || out[2 * 39] != 200.f || tap->GetMeter().Peak != 100.f
            || ancestorSilenced.FramesUntilNextEnd().has_value()) {
            throw std::runtime_error("Child of un-silenced ancestor did not resume at skipped position");
        }
    }

    // BusGraph::prune() must retain unscoped buses that still have active voices
    // (including infinite loops) or are referenced by a live scope, preventing UAF.
    {
        using namespace OpenFmod::Studio;
        OpenFmod::Bank::Guid bank1Id{}, bank2Id{}, bank3Id{}, masterId{}, evMasterId{}, extBusId{};
        bank1Id[0] = 20; bank2Id[0] = 21; bank3Id[0] = 22;
        masterId[0] = 23; evMasterId[0] = 24; extBusId[0] = 25;
        auto makeBus = [](OpenFmod::Bank::Guid id, BusKind kind, OpenFmod::Bank::Guid parent) {
            Bus bus;
            bus.Id = id;
            bus.Kind = kind;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
            return bus;
        };
        Project p1{};
        p1.Id = bank1Id;
        p1.Buses.emplace(masterId, makeBus(masterId, BusKind::Master, {}));
        p1.Buses.emplace(evMasterId, makeBus(evMasterId, BusKind::Master, {}));
        Project p2{};
        p2.Id = bank2Id;
        p2.Buses.emplace(extBusId, makeBus(extBusId, BusKind::Group, masterId));

        Library library;
        library.Load(p1);
        library.Load(p2);
        BusGraph studioGraph(library, 48000);

        auto tone = std::make_shared<PcmData>();
        tone->Layout = {48000, 2, 16};
        tone->Samples.assign(32, 1.0f);
        VoiceSettings loopSettings{};
        loopSettings.LoopBegin = 0;
        loopSettings.LoopEnd = 16;
        loopSettings.Repeats = -1;
        auto& extMixer = studioGraph.GetMixer(extBusId);
        const auto loopVoice = extMixer.Play(std::make_unique<PcmSource>(tone), loopSettings);
        if (studioGraph.FramesUntilNextEnd().has_value()) {
            throw std::runtime_error("Infinite loop unexpectedly reported a finite end");
        }

        // Unloading the bank owning extBusId must NOT prune extBusId while loopVoice is active.
        library.Unload(bank2Id);
        studioGraph.Refresh();
        std::vector<float> out(2 * 16, 0.f);
        studioGraph.Render(out.data(), 16);
        if (out[0] != 1.0f || !extMixer.IsPlaying(loopVoice)) {
            throw std::runtime_error("BusGraph::prune removed an unscoped bus with an active looping voice");
        }
        extMixer.Stop(loopVoice);
        // Nothing sounds in this block, so the next volume applies at once.
        studioGraph.Render(out.data(), 16);

        // Reload, bind extBusId to a live scope, let a finite voice end, then unload:
        // the unscoped bus must stay alive until the scope itself is removed.
        Project p3{};
        p3.Id = bank3Id;
        p3.Buses.emplace(extBusId, makeBus(extBusId, BusKind::Group, masterId));
        library.Load(p3);
        studioGraph.Refresh();

        Event ev{};
        ev.MasterBus = evMasterId;
        ev.InputBus = masterId;
        const auto scope = studioGraph.CreateScope(ev);
        auto& scopedExt = studioGraph.GetMixer(extBusId, scope);
        studioGraph.SetVolume(extBusId, 0.5f);
        const auto finiteVoice = scopedExt.Play(std::make_unique<PcmSource>(tone));
        studioGraph.Render(out.data(), 16);
        if (out[0] != 0.5f || scopedExt.IsPlaying(finiteVoice)) {
            throw std::runtime_error("Finite voice on scope-referenced unscoped bus did not complete");
        }
        library.Unload(bank3Id);
        studioGraph.Refresh();
        // Safe while scope still references extBusId.
        scopedExt.Stop(finiteVoice);
        studioGraph.RemoveScope(scope);

        // Once the scope is gone and no voices remain, extBusId is pruned; reloading gets default gain 1.0.
        library.Load(p2);
        studioGraph.Refresh();
        studioGraph.GetMixer(extBusId).Play(std::make_unique<PcmSource>(tone));
        studioGraph.Render(out.data(), 16);
        if (out[0] != 1.0f) {
            throw std::runtime_error("Pruned unscoped bus retained stale state after reload");
        }
    }

    // BusGraph::RemoveScope() must defer connect() instead of throwing inside ~EventRouting().
    {
        using namespace OpenFmod::Studio;
        OpenFmod::Bank::Guid bank1Id{}, bank2Id{}, masterId{}, evMasterId{}, fxBusId{}, compId{}, scId{};
        bank1Id[0] = 30; bank2Id[0] = 31; masterId[0] = 32; evMasterId[0] = 33;
        fxBusId[0] = 34; compId[0] = 35; scId[0] = 36;
        auto makeBus = [](OpenFmod::Bank::Guid id, BusKind kind, OpenFmod::Bank::Guid parent) {
            Bus bus;
            bus.Id = id;
            bus.Kind = kind;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
            return bus;
        };
        Project p1{};
        p1.Id = bank1Id;
        p1.Buses.emplace(masterId, makeBus(masterId, BusKind::Master, {}));
        p1.Buses.emplace(evMasterId, makeBus(evMasterId, BusKind::Master, {}));
        auto fxBus = makeBus(fxBusId, BusKind::Group, masterId);
        fxBus.PreEffects.push_back({compId, 0});
        p1.Buses.emplace(fxBusId, fxBus);
        Effect comp{};
        comp.Id = compId;
        comp.Type = 18;
        comp.Parameters = {-20.0f, 4.0f, 1.0f, 10.0f, 0.0f, std::string("\1\0\0\0", 4), true};
        p1.Effects.emplace(compId, comp);

        Project p2{};
        p2.Id = bank2Id;
        Sidechain orphan{};
        orphan.Id = scId;
        orphan.Effects.push_back(compId);
        p2.Sidechains.emplace(scId, orphan);

        Library library;
        library.Load(p1);
        BusGraph studioGraph(library, 48000);
        studioGraph.Resolve(fxBusId);
        Event ev{};
        ev.MasterBus = evMasterId;
        ev.InputBus = masterId;
        const auto scope = studioGraph.CreateScope(ev);

        // Loading an orphan sidechain makes connect() fail; RemoveScope() must NOT throw.
        library.Load(p2);
        studioGraph.Refresh();
        studioGraph.RemoveScope(scope);
        std::vector<float> out(2 * 16, 0.f);
        reject([&] { studioGraph.Render(out.data(), 16); });
    }

    // SetMixBlock(1024) -> SetMixBlock(0) -> SetMixBlock(1024) must reconcile send
    // dependency edges in BusGraph::connect().
    {
        using namespace OpenFmod::Studio;
        OpenFmod::Bank::Guid bankId{}, masterId{}, sourceId{}, retId{}, evMasterId{}, sendId{}, scId{}, compId{};
        bankId[0] = 40; masterId[0] = 41; sourceId[0] = 42; retId[0] = 43;
        evMasterId[0] = 44; sendId[0] = 45; scId[0] = 46; compId[0] = 47;
        auto makeBus = [](OpenFmod::Bank::Guid id, BusKind kind, OpenFmod::Bank::Guid parent) {
            Bus bus;
            bus.Id = id;
            bus.Kind = kind;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
            return bus;
        };
        Project project{};
        project.Id = bankId;
        project.Buses.emplace(masterId, makeBus(masterId, BusKind::Master, {}));
        auto source = makeBus(sourceId, BusKind::Group, masterId);
        source.PreEffects.push_back({sendId, 0});
        project.Buses.emplace(sourceId, source);
        auto ret = makeBus(retId, BusKind::Return, masterId);
        ret.PreEffects.push_back({scId, 0});
        project.Buses.emplace(retId, ret);
        auto evMaster = makeBus(evMasterId, BusKind::Master, {});
        evMaster.PreEffects.push_back({compId, 0});
        project.Buses.emplace(evMasterId, evMaster);
        Send send{};
        send.Id = sendId;
        send.ReturnBus = retId;
        send.GainDecibels = 0.0f;
        project.Sends.emplace(sendId, send);
        Sidechain sc{};
        sc.Id = scId;
        sc.Effects.push_back(compId);
        project.Sidechains.emplace(scId, sc);
        Effect comp{};
        comp.Id = compId;
        comp.Type = 18;
        comp.Parameters = {-20.0f, 4.0f, 1.0f, 10.0f, 0.0f, std::string("\1\0\0\0", 4), true};
        project.Effects.emplace(compId, comp);

        System sys(48000);
        sys.SetMixBlock(1024);
        sys.LoadBank(project);
        // Resolve source while delayed sends are active (no dependency edge source -> ret).
        sys.SetBusVolume(sourceId, 0.0f);

        // Switching 1024 -> 0 must add the immediate send dependency edge so source runs before ret.
        sys.SetMixBlock(0);
        auto pulse = std::make_shared<PcmData>();
        pulse->Layout = {48000, 2, 32};
        pulse->Samples.assign(64, 1.0f);
        sys.GetContext().Buses.GetMixer(sourceId).Play(std::make_unique<PcmSource>(pulse));
        std::vector<float> out(2 * 32, 0.f);
        sys.Render(out.data(), 32);
        if (std::abs(out[0] - 1.0f) > 1e-5f) {
            throw std::runtime_error("SetMixBlock(1024 -> 0) did not add immediate send dependency edge");
        }

        // In zero-delay mode, evMaster -> source -> ret -> evMaster forms a dependency cycle.
        Event ev{};
        ev.MasterBus = evMasterId;
        ev.InputBus = sourceId;
        reject([&] { sys.GetContext().Buses.CreateScope(ev); });

        // Switching 0 -> 1024 must remove the stale send dependency edge so delayed routing succeeds.
        sys.SetMixBlock(1024);
        const auto evScope = sys.GetContext().Buses.CreateScope(ev);
        sys.GetContext().Buses.GetMixer(sourceId).Play(std::make_unique<PcmSource>(pulse));
        out.assign(2 * 32, 0.f);
        sys.Render(out.data(), 32);
        if (out[0] != 0.f) {
            throw std::runtime_error("SetMixBlock(0 -> 1024) did not restore delayed send timing");
        }
        std::vector<float> wait(2 * 992, 0.f);
        sys.Render(wait.data(), 992);
        out.assign(2 * 32, 0.f);
        sys.Render(out.data(), 32);
        if (std::abs(out[0] - 1.0f) > 1e-5f) {
            throw std::runtime_error("Delayed send after SetMixBlock(0 -> 1024) did not arrive at 1024 frames");
        }
        sys.GetContext().Buses.RemoveScope(evScope);
    }

    // LoadBank / UnloadBank with sidechain follower providers must reconcile connections
    // in BusGraph::Render() and guard BusGraph::updateEffects() against missing providers.
    {
        using namespace OpenFmod::Studio;
        OpenFmod::Bank::Guid bank1Id{}, bank2Id{}, masterId{}, targetId{}, sourceId{}, fxId{}, modId{}, scId{};
        bank1Id[0] = 50; bank2Id[0] = 51; masterId[0] = 52; targetId[0] = 53;
        sourceId[0] = 54; fxId[0] = 55; modId[0] = 56; scId[0] = 57;
        auto makeBus = [](OpenFmod::Bank::Guid id, BusKind kind, OpenFmod::Bank::Guid parent) {
            Bus bus;
            bus.Id = id;
            bus.Kind = kind;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
            return bus;
        };
        Project p1{};
        p1.Id = bank1Id;
        p1.Buses.emplace(masterId, makeBus(masterId, BusKind::Master, {}));
        auto target = makeBus(targetId, BusKind::Group, masterId);
        target.PreEffects.push_back({fxId, 0});
        p1.Buses.emplace(targetId, target);
        Effect fx{};
        fx.Id = fxId;
        fx.Type = 18;
        fx.Parameters = {0.f, 1.f, 20.f, 200.f, 0.f, std::string("\0\0\0\0", 4), true};
        Property gainProp{};
        gainProp.Id = 1004;
        gainProp.Modulators.push_back(modId);
        fx.Properties.emplace(1004, gainProp);
        p1.Effects.emplace(fxId, fx);
        PropertyModel<Modulation> mod{};
        mod.Definition.Id = modId;
        mod.Definition.Owner = fxId;
        mod.Definition.PropertyId = 1004;
        mod.Definition.ValueMode = 0;
        EnvelopeFollower follower{};
        follower.Amount = -12.f;
        follower.MinimumDecibels = -60.f;
        follower.MaximumDecibels = 0.f;
        mod.Definition.Parameters = follower;
        p1.Modulators.emplace(modId, mod);

        Project p2{};
        p2.Id = bank2Id;
        auto source = makeBus(sourceId, BusKind::Group, masterId);
        source.PreEffects.push_back({scId, 0});
        p2.Buses.emplace(sourceId, source);
        Sidechain sc{};
        sc.Id = scId;
        sc.Followers.push_back(modId);
        p2.Sidechains.emplace(scId, sc);

        System sys(48000);
        sys.LoadBank(p1);
        sys.GetContext().Buses.Resolve(targetId);
        std::vector<float> out(2 * 64, 0.f);
        sys.Render(out.data(), 64);

        // Loading bank2 registers a new sidechain provider for modId; Render() must
        // reconcile connections before updateEffects() without throwing std::out_of_range.
        const auto loaded2 = sys.LoadBank(p2);
        sys.Render(out.data(), 64);

        sys.SetBusVolume(sourceId, 0.0f);
        auto tone = std::make_shared<PcmData>();
        tone->Layout = {48000, 2, 128};
        tone->Samples.assign(256, 1.0f);
        sys.GetContext().Buses.GetMixer(sourceId).Play(std::make_unique<PcmSource>(tone));
        sys.GetContext().Buses.GetMixer(targetId).Play(std::make_unique<PcmSource>(tone));
        sys.Render(out.data(), 64);
        sys.Render(out.data(), 64);
        if (std::abs(out.back() - std::pow(10.f, -12.f / 20.f)) > 1e-4f) {
            throw std::runtime_error("Loaded sidechain follower provider did not modulate effect");
        }

        sys.UnloadBank(loaded2);
        sys.Render(out.data(), 64);
    }
    {
        // As measured with FMOD 2.1.7, a fader and a send that change while they
        // sound take 64 frames to their new gain, starting with the old one.
        using namespace OpenFmod::Audio;
        const auto constant = [] {
            auto pcm = std::make_shared<PcmData>();
            pcm->Layout = {48000, 2, 4096};
            pcm->Samples.assign(8192, 1.0f);
            return std::make_unique<PcmSource>(pcm);
        };
        std::vector<float> heard(2 * 100);
        const auto ramps = [&](float from, float to, const char* message) {
            for (std::size_t frame = 0; frame < 100; ++frame) {
                const auto wanted = from + (to - from) * std::min(1.f, static_cast<float>(frame) / 64);
                if (std::abs(heard[2 * frame] - wanted) > 1e-5f || heard[2 * frame] != heard[2 * frame + 1]) throw std::runtime_error(message);
            }
        };
        Graph faders(48000);
        const auto bus = faders.AddBus(0);
        faders.GetMixer(bus).Play(constant());
        faders.SetGain(bus, 0.75f);
        faders.Render(heard.data(), 100);
        ramps(0.75f, 0.75f, "A gain set before a bus sounds did not apply at once");
        faders.SetGain(bus, 0.25f);
        faders.Render(heard.data(), 40);
        faders.Render(heard.data() + 80, 60);
        ramps(0.75f, 0.25f, "A fader jumped to its new gain or depends on block boundaries");
        faders.SetGain(bus, 0);
        faders.Render(heard.data(), 100);
        ramps(0.25f, 0, "A closing fader cut its sound off");
        faders.SetGain(bus, 1);
        faders.Render(heard.data(), 100);
        ramps(0, 1, "An opening fader jumped");
        faders.SetPaused(bus, true);
        faders.Render(heard.data(), 100);
        faders.SetGain(bus, 0.5f);
        faders.SetPaused(bus, false);
        faders.Render(heard.data(), 100);
        ramps(0.5f, 0.5f, "A gain set during a pause did not apply at once");

        Graph sending(48000);
        const auto from = sending.AddBus(0), to = sending.AddBus(0);
        auto send = std::make_shared<Graph::Send>();
        send->Destination = to;
        send->Gain = 1;
        sending.AddSend(from, ProcessingStage::BeforeFader, send);
        sending.AddDependency(from, to);
        sending.SetGain(from, 0);
        sending.GetMixer(from).Play(constant());
        sending.Render(heard.data(), 100);
        ramps(1, 1, "The first block of a send did not have its gain");
        send->Gain = 0.5f;
        sending.Render(heard.data(), 40);
        sending.Render(heard.data() + 80, 60);
        ramps(1, 0.5f, "A send jumped to its new gain or depends on block boundaries");
        send->Gain = 0;
        sending.Render(heard.data(), 100);
        ramps(0.5f, 0, "A closing send cut its sound off");
    }
    {
        // An automated filter moves over many frames once it runs: 128 for the
        // pass filters and 1024 for the bands of an equalizer.
        using namespace OpenFmod::Audio;
        using namespace OpenFmod::Studio;
        const OpenFmod::Bank::Guid bankId{90}, busId{91}, passId{92}, bandId{93};
        Effect pass{};
        pass.Id = passId;
        pass.Type = 5;
        pass.Parameters = {1000.f, 1.f};
        Effect bands{};
        bands.Id = bandId;
        bands.Type = 36;
        bands.Parameters = {std::int32_t{9}, 1000.f, 1.f, 6.f};
        while (bands.Parameters.size() < 20) for (const EffectParameter& value : {EffectParameter{std::int32_t{0}}, EffectParameter{1000.f}, EffectParameter{0.7f}, EffectParameter{0.f}})
            bands.Parameters.push_back(value);
        Project project{};
        project.Id = bankId;
        project.Effects.emplace(passId, pass);
        project.Effects.emplace(bandId, bands);
        auto& bus = project.Buses[busId];
        bus.Id = busId;
        bus.Kind = BusKind::Master;
        bus.ChannelLayout = static_cast<std::uint32_t>(SpeakerMode::Stereo);
        bus.PreEffects = {{passId, 0}, {bandId, 0}};
        Library library;
        library.Load(std::move(project));
        BusGraph automated(library, 48000);
        auto wave = std::make_shared<PcmData>();
        wave->Layout = {48000, 2, 4096};
        for (std::size_t index = 0; index < 8192; ++index) wave->Samples.push_back(std::sin(static_cast<float>(index * index % 6283) * 0.001f));
        automated.GetMixer(busId).Play(std::make_unique<PcmSource>(wave));
        EffectProcessor first(pass, 48000), second(bands, 48000);
        for (std::size_t block = 0; block < 4; ++block) {
            if (block == 1) {
                automated.SetSnapshots({{passId, 1000, {0, 4000, 100, false}}, {bandId, 1001, {0, 4000, 100, false}}});
                first.SetParameter(0, 4000.f, 128);
                second.SetParameter(1, 4000.f, 1024);
            }
            std::vector<float> actual(2 * 1024), wanted(wave->Samples.begin() + 2048 * block, wave->Samples.begin() + 2048 * (block + 1));
            automated.Render(actual.data(), 1024);
            first.Process(wanted.data(), 1024);
            second.Process(wanted.data(), 1024);
            if (actual != wanted) throw std::runtime_error("An automated filter jumped to its new setting");
        }
    }
}
