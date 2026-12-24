#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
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
}
