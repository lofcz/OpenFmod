#include "OpenFmod/Studio/Parameter/State.hpp"
#include "OpenFmod/Studio/Modulation/Runtime/Instance.hpp"
#include "OpenFmod/Studio/Project/Library.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <random>
#include <vector>
namespace OpenFmod::Studio {
namespace {
std::atomic<std::uint64_t> revision{1};
std::shared_ptr<const Parameter> RequireModel(std::shared_ptr<const Parameter> model) {
    if (!model) throw FormatError("Missing parameter model");
    if (!std::isfinite(model->Minimum) || !std::isfinite(model->Maximum)
        || model->Minimum > model->Maximum) throw FormatError("Invalid parameter range");
    return model;
}
}
struct ParameterState::ModulationBinding {
    std::shared_ptr<const Mapping> MappingModel;
    AutomationResolver Resolver;
    std::vector<Modulation> Models;
    std::vector<ModulationInstance> Instances;
    std::vector<ModulationValue> Values;
    std::function<float()> Random;
    std::unique_ptr<std::mt19937> FallbackRandom;
    double ElapsedMilliseconds{};
    float InitialTempo{120.0f};
    bool Discrete{};
    bool Released{};

    ModulationBinding(std::shared_ptr<const Mapping> mapping, Resolution resolution, AutomationType type,
        std::vector<Modulation> models, std::function<float()> random, float tempo, bool discrete)
        : MappingModel(std::move(mapping)),
          Resolver(resolution, type, MappingModel.get()),
          Models(std::move(models)),
          Random(std::move(random)),
          InitialTempo(tempo),
          Discrete(discrete) {
        if (!std::isfinite(InitialTempo) || InitialTempo < 0) throw FormatError("Invalid modulation tempo");
        Instances.reserve(Models.size());
        Values.reserve(Models.size());
        Reset();
    }

    float NextRandom() {
        float sample = 0;
        if (Random) {
            sample = Random();
        } else {
            if (!FallbackRandom) FallbackRandom = std::make_unique<std::mt19937>(0);
            sample = std::min(1.0f, std::generate_canonical<float, 24>(*FallbackRandom));
        }
        if (!std::isfinite(sample) || sample < 0 || sample > 1) {
            throw FormatError("Invalid random modulation sample");
        }
        return sample;
    }

    void Reset() {
        ElapsedMilliseconds = 0;
        Released = false;
        Instances.clear();
        for (const auto& definition : Models) {
            float sample = 0;
            const auto* osc = std::get_if<Oscillator>(&definition.Parameters);
            if (std::holds_alternative<RandomModulation>(definition.Parameters)
                || (osc && osc->Waveform >= 5)) {
                sample = NextRandom();
            }
            ModulationInstance instance(definition, MappingModel, Discrete, false, sample);
            instance.SetTempo(InitialTempo, 0, 0);
            Instances.push_back(std::move(instance));
        }
    }

    float Evaluate(float base) {
        Values.clear();
        for (const auto& instance : Instances) Values.push_back(instance.Evaluate(ElapsedMilliseconds));
        return Resolver.Modulate(base, Values);
    }
};
std::unique_ptr<ParameterState::ModulationBinding> ParameterState::createModulation(
    const Parameter& parameter, const Library& library, std::function<float()> random, float tempo) {
    if (!std::isfinite(tempo) || tempo < 0) throw FormatError("Invalid modulation tempo");
    const auto found = parameter.Properties.find(2);
    if (found == parameter.Properties.end()) return {};
    const auto& property = found->second;
    if (property.Id != 2) throw FormatError("Mismatched parameter property identity");
    if (property.Modulators.empty()) return {};
    auto mapping = property.MappingId == Bank::Guid{} ? nullptr : library.Retain<Mapping>(property.MappingId);
    std::vector<Modulation> models;
    models.reserve(property.Modulators.size());
    for (const auto& id : property.Modulators) {
        models.push_back(library.Require<PropertyModel<Modulation>>(id).Definition);
    }
    const bool discrete = (parameter.Flags & 8) != 0 && mapping != nullptr && mapping->GetOutputRange() > 0;
    return std::make_unique<ModulationBinding>(
        std::move(mapping),
        static_cast<Resolution>(property.Resolution),
        static_cast<AutomationType>(property.ValueType),
        std::move(models), std::move(random), tempo, discrete);
}
ParameterState::ParameterState(std::shared_ptr<const Parameter> model, float initialValue)
    : model(RequireModel(std::move(model))), slew(this->model->SeekSpeed,
        (this->model->Flags & 4) ? this->model->DescendingSeekSpeed : this->model->SeekSpeed,
        nullptr, (this->model->Flags & 8) != 0) {
    assign(initialValue, true);
}
ParameterState::ParameterState(std::shared_ptr<const Parameter> model, float initialValue,
    const Library& library, std::function<float()> random, float tempo)
    : model(RequireModel(std::move(model))), slew(this->model->SeekSpeed,
        (this->model->Flags & 4) ? this->model->DescendingSeekSpeed : this->model->SeekSpeed,
        nullptr, (this->model->Flags & 8) != 0),
      modulation(createModulation(*this->model, library, std::move(random), tempo)) {
    assign(initialValue, true);
}
ParameterState::ParameterState(ParameterState&&) noexcept = default;
ParameterState& ParameterState::operator=(ParameterState&&) noexcept = default;
ParameterState::~ParameterState() = default;
const Parameter& ParameterState::GetModel() const { return *model; }
bool ParameterState::IsGlobal() const { return (model->Flags & 1) != 0; }
bool ParameterState::IsReadOnly() const { return (model->Flags & 16) != 0; }
float ParameterState::GetTarget() const { return target; }
float ParameterState::GetValue() const { return value; }
void ParameterState::SetValue(float input, bool immediate) {
    if (IsReadOnly()) throw FormatError("Parameter is read only");
    assign(input, immediate);
}
void ParameterState::SetAutomaticValue(float input, bool immediate) {
    if (!IsReadOnly()) throw FormatError("Parameter is not automatic");
    assign(input, immediate);
}
void ParameterState::SetHeld(bool flag) {
    held = flag && (model->Flags & 2) != 0 && !IsGlobal();
}
void ParameterState::ResetModulation() {
    if (!modulation) return;
    modulation->Reset();
    if (held) return;
    const auto before = value;
    value = evaluate(slew.GetValue());
    if (value != before) Touch();
}
void ParameterState::SetTempo(float beatsPerMinute, std::uint32_t tick) {
    if (!std::isfinite(beatsPerMinute) || beatsPerMinute < 0) throw FormatError("Invalid modulation tempo");
    if (!modulation) return;
    for (auto& instance : modulation->Instances) {
        instance.SetTempo(beatsPerMinute, tick, modulation->ElapsedMilliseconds);
    }
    if (held) return;
    const auto before = value;
    value = evaluate(slew.GetValue());
    if (value != before) Touch();
}
void ParameterState::Release() {
    if (!modulation || modulation->Released) return;
    for (auto& instance : modulation->Instances) {
        instance.Release(modulation->ElapsedMilliseconds);
    }
    modulation->Released = true;
    if (held) return;
    const auto before = value;
    value = evaluate(slew.GetValue());
    if (value != before) Touch();
}
float ParameterState::evaluate(float base) {
    if (!modulation) return base;
    float result = modulation->Evaluate(base);
    result = std::clamp(result, model->Minimum, model->Maximum);
    return (model->Flags & 8) ? std::floor(result) : result;
}
void ParameterState::assign(float input, bool immediate) {
    if (!std::isfinite(input)) throw FormatError("Nonfinite parameter value");
    input = std::clamp(input, model->Minimum, model->Maximum);
    target = (model->Flags & 8) ? std::floor(input) : input;
    velocityPosition = target;
    if (held) return;
    if (!slew.IsInitialized()) {
        slew.Reset(target);
        value = evaluate(slew.GetValue());
        Touch();
        return;
    }
    const auto before = value;
    if (immediate) slew.Reset(target);
    else slew.Process(target, 0);
    value = evaluate(slew.GetValue());
    if (value != before) Touch();
}
void ParameterState::Advance(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) throw FormatError("Invalid parameter elapsed time");
    if (held) return;
    float destination = target;
    if (seconds > 0 && model->AuxiliaryValue != 0 && model->Type == 0 && !IsReadOnly()) {
        const double minValue = (model->Flags & 8)
            ? std::floor(static_cast<double>(model->Minimum))
            : static_cast<double>(model->Minimum);
        const double maxValue = (model->Flags & 8)
            ? std::floor(static_cast<double>(model->Maximum))
            : static_cast<double>(model->Maximum);
        velocityPosition = std::clamp(
            velocityPosition + static_cast<double>(model->AuxiliaryValue) * seconds,
            minValue, maxValue);
        destination = (model->Flags & 8)
            ? static_cast<float>(static_cast<double>(target) + std::trunc(velocityPosition - static_cast<double>(target)))
            : static_cast<float>(velocityPosition);
    }
    const auto before = value;
    const auto base = slew.Process(destination, seconds);
    if (modulation && seconds > 0) {
        const double nextMilliseconds = modulation->ElapsedMilliseconds + seconds * 1000.0;
        if (!std::isfinite(nextMilliseconds)) throw FormatError("Parameter modulation time overflow");
        modulation->ElapsedMilliseconds = nextMilliseconds;
    }
    value = evaluate(base);
    if (value != before) Touch();
}
std::uint64_t ParameterState::Revision() { return revision.load(std::memory_order_relaxed); }
void ParameterState::Touch() { revision.fetch_add(1, std::memory_order_relaxed); }
}
