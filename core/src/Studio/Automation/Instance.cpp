#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include <algorithm>
namespace OpenFmod::Studio {
PropertyInstance::PropertyInstance(const Library& library, Property property, const AutomationBindings& bindings, const std::function<float()>& random, bool discrete)
    : automation(library, std::move(property), bindings) {
    const auto& settings = automation.GetModel();
    auto mapping = settings.MappingId == Bank::Guid{} ? nullptr : library.Retain<Mapping>(settings.MappingId);
    modulators.reserve(settings.Modulators.size());
    values.reserve(settings.Modulators.size());
    for (const auto& id : settings.Modulators) {
        const auto& model = library.Require<PropertyModel<Modulation>>(id);
        float sample = 0;
        const auto* osc = std::get_if<Oscillator>(&model.Definition.Parameters);
        if (std::holds_alternative<RandomModulation>(model.Definition.Parameters) ||
            (osc && osc->Waveform >= 5)) {
            if (!random) throw FormatError("Missing modulation random source");
            sample = random();
        }
        Modulator modulator{ModulationInstance(model.Definition, mapping, discrete, settings.Id == 6, sample), {}, {}};
        if (!model.Properties.empty()) {
            for (const auto& [property, automated] : model.Properties) {
                if (!automated.Modulators.empty()) throw FormatError("Modulator setting is itself modulated");
                modulator.Automated.push_back(property);
            }
            modulator.Properties = std::make_unique<PropertySet>(library, modulator.Instance.GetProperties(), model.Properties, bindings, random);
        }
        modulators.push_back(std::move(modulator));
    }
}
PropertyInstance::PropertyInstance(PropertyInstance&&) noexcept = default;
PropertyInstance::~PropertyInstance() = default;
float PropertyInstance::Evaluate(float base, const AutomationInput& input, double milliseconds) {
    values.clear();
    for (auto& modulator : modulators) {
        if (modulator.Properties) {
            modulator.Properties->Update(input, milliseconds);
            for (const auto property : modulator.Automated) modulator.Instance.SetProperty(property, modulator.Properties->Get(property), milliseconds);
        }
        modulator.Instance.SetTempo(input.Tempo, input.Tick, milliseconds);
        values.push_back(modulator.Instance.Evaluate(milliseconds));
    }
    return automation.Evaluate(base, input, values);
}
ModulationInstance& PropertyInstance::requireModulator(const Bank::Guid& modulator) {
    const auto& ids = automation.GetModel().Modulators;
    const auto found = std::find(ids.begin(), ids.end(), modulator);
    if (found == ids.end()) throw FormatError("Modulator does not belong to property");
    return modulators[static_cast<std::size_t>(found - ids.begin())].Instance;
}
void PropertyInstance::ProcessAudio(const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds) {
    requireModulator(modulator).ProcessAudio(samples, count, milliseconds);
}
void PropertyInstance::Release(double milliseconds) {
    for (auto& modulator : modulators) modulator.Instance.Release(milliseconds);
}
bool PropertyInstance::IsFinished(double milliseconds) const {
    return std::all_of(modulators.begin(), modulators.end(), [milliseconds](const auto& modulator) { return modulator.Instance.IsFinished(milliseconds); });
}
void PropertyInstance::ProcessMeter(const Bank::Guid& modulator, float peak, float energy, double milliseconds) {
    requireModulator(modulator).ProcessMeter(peak, energy, milliseconds);
}

}
