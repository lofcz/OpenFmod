#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <limits>
#include <stdexcept>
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
}
