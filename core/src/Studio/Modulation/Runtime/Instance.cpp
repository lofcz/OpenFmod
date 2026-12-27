#include "OpenFmod/Studio/Modulation/Runtime/Instance.hpp"
#include <cmath>
namespace OpenFmod::Studio {
ModulationInstance::ModulationInstance(Modulation model, std::shared_ptr<const Mapping> mapping, bool discrete, bool angular, float random)
    : model(std::move(model)), mapping(std::move(mapping)), state(create(discrete, angular, random)) {}
ModulationInstance::State ModulationInstance::create(bool discrete, bool angular, float random) const {
    if (model.ValueMode > 1) throw FormatError("Invalid continuous modulation value mode");
    if (const auto* envelope = std::get_if<Envelope>(&model.Parameters)) {
        auto configured = *envelope;
        if (model.ValueMode == 1 && mapping) {
            configured.Initial = mapping->Inverse(configured.Initial);
            configured.Peak = mapping->Inverse(configured.Peak);
            configured.Sustain = mapping->Inverse(configured.Sustain);
            configured.Final = mapping->Inverse(configured.Final);
        }
        return EnvelopeState(configured);
    }
    if (const auto* parameters = std::get_if<RandomModulation>(&model.Parameters)) {
        RandomState result(parameters->Amount, model.ValueMode == 0 ? RandomRange::Symmetric : RandomRange::Negative,
            mapping.get(), discrete, angular);
        result.Start(random);
        return result;
    }
    if (const auto* osc = std::get_if<Oscillator>(&model.Parameters)) {
        OscillatorState state{*osc};
        state.Seed = static_cast<std::uint32_t>(random * 16777215.f);
        return state;
    }
    return FollowerState(std::get<EnvelopeFollower>(model.Parameters));
}
ModulationValue ModulationInstance::Evaluate(double milliseconds) const {
    if (!std::isfinite(milliseconds) || milliseconds < 0) throw FormatError("Invalid modulation time");
    if (const auto* envelope = std::get_if<EnvelopeState>(&state)) return {envelope->Evaluate(milliseconds), true};
    if (const auto* random = std::get_if<RandomState>(&state)) return {random->GetValue(), false};
    if (const auto* osc = std::get_if<OscillatorState>(&state)) {
        const auto cycles = osc->Cycles + (milliseconds - osc->Since) * osc->Hertz() / 1000. + osc->Phase / 360.;
        const auto fraction = cycles - std::floor(cycles);
        // Key noise to the cycle, so mixer block boundaries cannot change it.
        const auto noise = [&](double cycle) {
            std::uint32_t x = osc->Seed + static_cast<std::uint32_t>(static_cast<std::int64_t>(cycle));
            x ^= x >> 16; x *= 0x7feb352dU;
            x ^= x >> 15; x *= 0x846ca68bU;
            x ^= x >> 16;
            return x / 2147483647.5 - 1.;
        };
        double wave;
        switch (osc->Waveform) {
            case 0: wave = std::sin(6.283185307179586 * fraction); break;
            case 1: wave = fraction < .5 ? 1 : -1; break;
            case 2: wave = 1 - 4 * std::abs(fraction - .5); break;
            case 3: wave = fraction * 2 - 1; break;
            case 4: wave = 1 - fraction * 2; break;
            case 5: wave = noise(std::floor(cycles)); break;
            case 6: {
                const double i = std::floor(cycles);
                wave = noise(i) * (1 - fraction) + noise(i + 1) * fraction;
                break;
            }
            default: throw FormatError("Invalid modulation waveform");
        }
        float delta = static_cast<float>((wave + osc->Direction / 100.) * osc->Depth * .5);
        if (model.ValueMode == 1 && mapping) delta = mapping->Inverse(delta);
        return {delta, false};
    }
    const auto amount = std::get<EnvelopeFollower>(model.Parameters).Amount;
    float minimum = 0;
    float maximum = amount;
    if (model.ValueMode == 1) {
        minimum = mapping ? mapping->Inverse(0) : 0;
        maximum = mapping ? mapping->Inverse(-amount) : -amount;
    }
    return {minimum + (maximum - minimum) * std::get<FollowerState>(state).GetLevel(), false};
}
std::map<std::uint32_t, float> ModulationInstance::GetProperties() const {
    if (const auto* random = std::get_if<RandomModulation>(&model.Parameters)) return {{12, random->Amount}, {13, random->Amount}};
    if (const auto* osc = std::get_if<Oscillator>(&model.Parameters)) return {{11, osc->Phase}, {12, osc->Depth}, {13, osc->Depth}, {27, osc->Rate}};
    return {};
}
void ModulationInstance::SetProperty(std::uint32_t property, float value, double milliseconds) {
    if (!std::isfinite(value) || !std::isfinite(milliseconds) || milliseconds < 0) throw FormatError("Invalid modulator property");
    const bool amount = property == 12 || property == 13;
    if (auto* random = std::get_if<RandomState>(&state); random && amount) random->SetAmount(value);
    else if (auto* osc = std::get_if<OscillatorState>(&state); osc && amount) osc->Depth = value;
    else if (osc && property == 11) osc->Phase = value;
    else if (osc && property == 27) {
        if (value < 0) throw FormatError("Invalid oscillator rate");
        if (value == osc->Rate) return;
        // Go on from the current position; a new rate must not jump.
        osc->Settle(milliseconds);
        osc->Rate = value;
    } else throw FormatError("Modulator property cannot be automated");
}
void ModulationInstance::SetTempo(float beatsPerMinute, std::uint32_t tick, double milliseconds) {
    auto* osc = std::get_if<OscillatorState>(&state);
    if (!osc || !osc->Sync || osc->Tempo == beatsPerMinute) return;
    if (!std::isfinite(beatsPerMinute) || beatsPerMinute < 0) throw FormatError("Invalid modulation tempo");
    const bool starting = !osc->Tempo;
    if (!starting) osc->Settle(milliseconds);
    osc->Tempo = beatsPerMinute;
    if (starting) {
        osc->Cycles = tick / 48000. * osc->Hertz();
        osc->Since = milliseconds;
    }
}
void ModulationInstance::ProcessAudio(const float* samples, std::size_t count, double milliseconds) {
    auto* follower = std::get_if<FollowerState>(&state);
    if (!follower) throw FormatError("Audio input requires an envelope follower");
    follower->Process(samples, count, milliseconds);
}
void ModulationInstance::ProcessMeter(float peak, float energy, double milliseconds) {
    auto* follower = std::get_if<FollowerState>(&state);
    if (!follower) throw FormatError("Meter input requires an envelope follower");
    if (!std::isfinite(peak) || peak < 0 || !std::isfinite(energy) || energy < 0) throw FormatError("Invalid modulation meter");
    follower->ProcessLevel(std::get<EnvelopeFollower>(model.Parameters).RootMeanSquare ? std::sqrt(energy) : peak, milliseconds);
}
void ModulationInstance::Release(double milliseconds) {
    if (!std::isfinite(milliseconds) || milliseconds < 0) throw FormatError("Invalid modulation release time");
    if (released) throw FormatError("Modulation instance has already been released");
    if (auto* envelope = std::get_if<EnvelopeState>(&state)) envelope->Release(milliseconds);
    released = true;
}
bool ModulationInstance::IsFinished(double milliseconds) const {
    if (!std::isfinite(milliseconds) || milliseconds < 0) throw FormatError("Invalid modulation time");
    if (const auto* envelope = std::get_if<EnvelopeState>(&state)) return envelope->IsFinished(milliseconds);
    return released;
}
}
