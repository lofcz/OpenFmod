#include "OpenFmod/Studio/Modulation/Runtime/Instance.hpp"
#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include "OpenFmod/Studio/Timeline/Timing/TempoGrid.hpp"
#include "../Data/Writer.hpp"
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <string>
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
void require(bool ok, int line = __builtin_LINE()) {
    if (!ok) throw std::runtime_error("Incorrect oscillator modulation, line " + std::to_string(line));
}
ModulationInstance make(std::uint32_t waveform, float phase = 0, float random = .25f) {
    return {ReadModulation(record(waveform, 0, phase)), nullptr, false, false, random};
}
bool near(float left, float right) { return std::abs(left - right) < .0001f; }
// A pitch with one modulator, whose own settings follow a parameter.
class Animated {
public:
    Animated(const Modulation& modulation, std::uint32_t setting) {
        const OpenFmod::Bank::Guid parameter{1}, curve{2}, controller{3}, layout{4}, modulator{5};
        Project project{};
        project.Id = {9};
        auto& input = project.Parameters[parameter];
        input.Id = parameter;
        input.Maximum = 100;
        project.Curves.emplace(curve, Curve(curve, parameter, {{0, 0, 0, Interpolation::Exponential}, {bits(100), 100, 0, Interpolation::Exponential}}));
        project.Controllers[controller] = {controller, modulator, curve, setting};
        auto& sheet = project.ParameterLayouts[layout];
        sheet.ParameterId = parameter;
        sheet.Controllers = {controller};
        auto& model = project.Modulators[modulator];
        model.Definition = modulation;
        Property property{};
        property.Id = setting;
        property.Resolution = 5;
        property.Curves = {controller};
        model.Properties.emplace(setting, property);
        library.Load(project);
        Event event;
        event.ParameterLayouts = {layout};
        bindings.emplace(library, event);
        Property pitch{};
        pitch.Id = 1;
        pitch.Modulators = {modulator};
        properties.emplace(library, std::map<std::uint32_t, float>{{1, 0.f}}, std::map<std::uint32_t, Property>{{1, pitch}}, *bindings, [] { return 1.f; });
    }
    float Evaluate(float value, double milliseconds) {
        AutomationInput input;
        input.Parameters = [value](const auto&) { return value; };
        properties->Update(input, milliseconds);
        return properties->Get(1);
    }
private:
    static std::uint32_t bits(float value) {
        std::uint32_t result;
        std::memcpy(&result, &value, sizeof(result));
        return result;
    }
    Library library;
    std::optional<AutomationBindings> bindings;
    std::optional<PropertySet> properties;
};
void checkAnimated() {
    Modulation random;
    random.Parameters = RandomModulation{0};
    // The sample stays; only its range follows the parameter.
    Animated amount(random, 12);
    require(near(amount.Evaluate(0, 0), 0) && near(amount.Evaluate(20, 0), 10) && near(amount.Evaluate(100, 5), 50));
    Modulation saw;
    saw.Parameters = Oscillator{3, 0, 1, 10, 0, 100, 0};
    Animated depth(saw, 12);
    require(near(depth.Evaluate(40, 500), 20));
    Animated phase(saw, 11);
    require(near(phase.Evaluate(90, 0), 2.5f));
    // 1 Hz for 500 ms, then 2 Hz: the wave goes on from half a cycle.
    Animated rate(saw, 27);
    require(near(rate.Evaluate(1, 0), 0) && near(rate.Evaluate(2, 500), 5) && near(rate.Evaluate(2, 625), 7.5f));
    for (const auto unsupported : {10u, 27u}) {
        try { Animated invalid(random, unsupported); invalid.Evaluate(0, 0); }
        catch (const OpenFmod::FormatError&) { continue; }
        throw std::runtime_error("Unknown modulator setting accepted");
    }
}
}
// FMOD 2.01.05 gave these phases and rates.
void checkTempo() {
    const auto start = [](float tempo, std::uint32_t position) {
        ModulationInstance result(ReadModulation(record(3, 1, 0)), nullptr, false, false, 0);
        result.SetTempo(tempo, position * 48, 0);
        return result;
    };
    // Two beats per cycle: 1000 ms at 120. The saw rises from 0 to 10.
    require(near(start(120, 0).Evaluate(250).Value, 2.5f) && near(start(120, 700).Evaluate(0).Value, 7));
    require(near(start(130, 0).Evaluate(300).Value, 3.25f) && near(start(0, 700).Evaluate(500).Value, 0));
    auto synced = start(240, 1550);
    require(near(synced.Evaluate(0).Value, 1));
    // The phase goes on through a new tempo, wherever the timeline is.
    synced.SetTempo(120, 200 * 48, 100);
    require(near(synced.Evaluate(100).Value, 3) && near(synced.Evaluate(350).Value, 5.5f));
    synced.SetProperty(27, 4, 350);
    require(near(synced.Evaluate(550).Value, 6.5f));
    // First SetTempo at a non-zero elapsed time must anchor Since there.
    ModulationInstance delayed(ReadModulation(record(3, 1, 0)), nullptr, false, false, 0);
    delayed.SetTempo(120, 700 * 48, 250);
    require(near(delayed.Evaluate(250).Value, 7) && near(delayed.Evaluate(500).Value, 9.5f));
    const std::vector<TempoMarker> markers{{{}, 4, 4, 100, 90}, {{}, 6, 8, 200, 240}};
    require(TempoAt({}, 5) == 120 && TempoAt(markers, 99) == 120 && TempoAt(markers, 100) == 90 && TempoAt(markers, 200) == 240);
}
void CheckOscillator() {
    checkAnimated();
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
    checkTempo();
    // A mapped volume oscillator produces mapped-input values for the volume resolver.
    auto volumeMapping = std::make_shared<Mapping>(OpenFmod::Bank::Guid{}, std::vector<MappingPoint>{{0, -80}, {0.8f, 0}, {1, 10}});
    Modulation mappedVolume;
    mappedVolume.ValueMode = 1;
    mappedVolume.Parameters = Oscillator{3, 0, 1, 20, 0, -100, 0};
    ModulationInstance volumeOsc(mappedVolume, volumeMapping, false, false, 0);
    AutomationResolver volumeResolver(Resolution::Sum, AutomationType::Volume, volumeMapping.get());
    require(near(volumeResolver.Modulate(0, {volumeOsc.Evaluate(0)}), -20)
        && near(volumeResolver.Modulate(0, {volumeOsc.Evaluate(500)}), -10));
    mappedVolume.Parameters = Oscillator{3, 0, 1, 20, 0, 0, 0};
    ModulationInstance centeredOsc(mappedVolume, volumeMapping, false, false, 0);
    require(near(volumeResolver.Modulate(0, {centeredOsc.Evaluate(500)}), 0));
}
