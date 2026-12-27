#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Audio/Dynamics/SignalTap.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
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
}
