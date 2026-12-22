#include "OpenFmod/Studio/Modulation/Runtime/Instance.hpp"
#include "../Data/Writer.hpp"
#include <cmath>
#include <stdexcept>
namespace {
using namespace OpenFmod::Studio;
std::string record(std::uint32_t waveform, std::uint32_t sync, float phase) {
    using namespace TestData;
    std::string bytes;
    Append(bytes, 44, 2);
    bytes.append(32, '\0');
    Append(bytes, 7, 4);
    Append(bytes, 3, 4);
    Append(bytes, 0, 4);
    Append(bytes, waveform, 4);
    Append(bytes, sync, 4);
    for (const float value : {2.f, 10.f, phase, 100.f}) AppendFloat(bytes, value);
    return bytes;
}
void require(bool ok) {
    if (!ok) throw std::runtime_error("Incorrect oscillator modulation");
}
ModulationInstance make(std::uint32_t waveform, float phase = 0, float random = .25f) {
    return {ReadModulation(record(waveform, 0, phase)), nullptr, false, false, random};
}
bool near(float left, float right) { return std::abs(left - right) < .0001f; }
}
void CheckOscillator() {
    const auto model = ReadModulation(record(2, 0, 90));
    const auto& oscillator = std::get<Oscillator>(model.Parameters);
    require(oscillator.Waveform == 2 && oscillator.Rate == 2 && oscillator.Depth == 10
        && oscillator.Phase == 90 && oscillator.Direction == 100);
    // At 2 Hz one cycle lasts 500 ms. A full positive direction shifts the
    // wave to the range between zero and the depth.
    require(near(make(0).Evaluate(0).Value, 5) && near(make(0).Evaluate(125).Value, 10));
    require(near(make(0, 180).Evaluate(125).Value, 0) && near(make(0, 90).Evaluate(0).Value, 10));
    require(near(make(1).Evaluate(100).Value, 10) && near(make(1).Evaluate(300).Value, 0));
    require(near(make(2).Evaluate(0).Value, 0) == near(make(2).Evaluate(500).Value, 0));
    require(near(make(2).Evaluate(250).Value - make(2).Evaluate(0).Value, 10)
        || near(make(2).Evaluate(0).Value - make(2).Evaluate(250).Value, 10));
    require(near(make(3).Evaluate(0).Value, 0) && near(make(3).Evaluate(250).Value, 5));
    require(near(make(4).Evaluate(0).Value, 10) && near(make(4).Evaluate(250).Value, 5));
    // Noise depends on the voice and the cycle, never on when it is sampled.
    const auto first = make(5), same = make(5), other = make(5, 0, .75f);
    require(first.Evaluate(10).Value == same.Evaluate(490).Value && first.Evaluate(10).Value != first.Evaluate(510).Value
        && first.Evaluate(10).Value != other.Evaluate(10).Value);
    const auto smooth = make(6);
    require(near(smooth.Evaluate(500).Value, first.Evaluate(500).Value)
        && near(smooth.Evaluate(250).Value, (first.Evaluate(0).Value + first.Evaluate(500).Value) / 2));
    for (int i = 0; i < 200; ++i) {
        const auto value = first.Evaluate(i * 500).Value;
        require(value >= 0 && value <= 10);
    }
    auto released = make(0);
    require(!released.IsFinished(0));
    released.Release(10);
    require(released.IsFinished(10));
    for (const auto& invalid : {record(7, 0, 0), record(0, 2, 0), record(0, 0, 181)}) {
        try { ReadModulation(invalid); }
        catch (const OpenFmod::FormatError&) { continue; }
        throw std::runtime_error("Invalid oscillator accepted");
    }
    try { ModulationInstance synced(ReadModulation(record(0, 1, 0)), nullptr, false, false, 0); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Unsupported tempo sync accepted");
}
