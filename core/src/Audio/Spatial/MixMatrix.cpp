#include "OpenFmod/Audio/Spatial/MixMatrix.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <cmath>
#include <limits>
#include <optional>
namespace OpenFmod::Audio {
SpeakerMode SpeakerLayout(std::size_t channels) {
    switch (channels) {
        case 1: return SpeakerMode::Mono;
        case 2: return SpeakerMode::Stereo;
        case 4: return SpeakerMode::Quad;
        case 5: return SpeakerMode::Surround;
        case 6: return SpeakerMode::Surround51;
        case 8: return SpeakerMode::Surround71;
        default: throw FormatError("Unsupported channel count");
    }
}
namespace {
// The left half of a layout. The right counterpart of each speaker follows it.
struct Side {
    std::optional<std::size_t> Centre, LowFrequency, Surround, Back;
};
Side sideOf(SpeakerMode mode) {
    switch (mode) {
        case SpeakerMode::Quad: return {{}, {}, 2, {}};
        case SpeakerMode::Surround: return {2, {}, 3, {}};
        case SpeakerMode::Surround51: return {2, 3, 4, {}};
        case SpeakerMode::Surround71: return {2, 3, 4, 6};
        default: return {};
    }
}
}
// The conversions that FMOD 2.01.05 makes between two layouts, measured one
// speaker at a time. Its gains have four digits.
MixMatrix::MixMatrix(SpeakerMode input, SpeakerMode output)
    : identity(input == output), inputChannels(SpeakerChannels(input)), outputChannels(SpeakerChannels(output)), coefficients(identity ? 0 : inputChannels * outputChannels) {
    if (identity) return;
    const auto from = sideOf(input), to = sideOf(output);
    const auto set = [&](std::size_t source, std::size_t destination, float gain) { coefficients[destination * inputChannels + source] = gain; };
    if (output == SpeakerMode::Mono) {
        const auto gain = 1 / std::sqrt(static_cast<float>(inputChannels - (from.LowFrequency ? 1 : 0)));
        for (std::size_t channel = 0; channel < inputChannels; ++channel) set(channel, 0, channel == from.LowFrequency ? 0 : gain);
        return;
    }
    if (input == SpeakerMode::Mono) {
        set(0, 0, 0.7071f);
        set(0, 1, 0.7071f);
        return;
    }
    const auto both = [&](std::size_t source, std::size_t destination, float gain) {
        set(source, destination, gain);
        set(source + 1, destination + 1, gain);
    };
    const auto across = [&](std::size_t source, std::size_t destination, float gain) {
        set(source, destination + 1, gain);
        set(source + 1, destination, gain);
    };
    if (from.Centre) {
        if (to.Centre) set(*from.Centre, *to.Centre, 1);
        else {
            set(*from.Centre, 0, 0.7071f);
            set(*from.Centre, 1, 0.7071f);
        }
    }
    if (from.LowFrequency && to.LowFrequency) set(*from.LowFrequency, *to.LowFrequency, 1);
    both(0, 0, 1);
    if (!from.Surround) return;
    const auto side = *from.Surround;
    if (!to.Surround) {
        both(side, 0, 0.7071f);
        if (from.Back) both(*from.Back, 0, 0.596f);
        return;
    }
    const auto target = *to.Surround;
    if (input == SpeakerMode::Quad && to.Back) {
        both(0, 0, 0.9391f);
        both(0, target, 0.3437f);
        both(side, target, 0.3437f);
        both(side, *to.Back, 0.9391f);
    } else if (input == SpeakerMode::Quad) {
        both(0, 0, 0.9616f);
        both(0, target, 0.2746f);
        both(side, target, 0.9603f);
        across(side, target, 0.4226f);
    } else if (to.Back) {
        both(side, target, 0.8828f);
        both(side, *to.Back, 0.4697f);
    } else if (from.Back && output == SpeakerMode::Quad) {
        both(0, 0, 0.9659f);
        across(0, 0, 0.2588f);
        both(side, 0, 0.7071f);
        both(side, target, 0.7071f);
        both(*from.Back, target, 0.9659f);
        across(*from.Back, target, 0.2588f);
    } else if (from.Back) {
        both(side, 0, 0.3673f);
        both(side, target, 0.93f);
        both(*from.Back, target, 0.7f);
        across(*from.Back, target, 0.46f);
    } else both(side, target, 1);
}
float MixMatrix::Get(std::size_t input, std::size_t output) const {
    if (input >= inputChannels || output >= outputChannels) throw FormatError("Invalid conversion channel");
    return identity ? input == output : coefficients[output * inputChannels + input];
}
std::size_t MixMatrix::GetInputChannels() const { return inputChannels; }
std::size_t MixMatrix::GetOutputChannels() const { return outputChannels; }
void MixMatrix::Add(const float* input, float* output, std::size_t frames, float gain) const {
    if ((frames && (!input || !output || input == output)) || !std::isfinite(gain)
        || frames > std::numeric_limits<std::size_t>::max() / inputChannels
        || frames > std::numeric_limits<std::size_t>::max() / outputChannels) throw FormatError("Invalid channel conversion buffer");
    if (identity) {
        for (std::size_t index = 0; index < frames * inputChannels; ++index) output[index] += input[index] * gain;
        return;
    }
    for (std::size_t frame = 0; frame < frames; ++frame) {
        for (std::size_t destination = 0; destination < outputChannels; ++destination) {
            float value = 0;
            for (std::size_t source = 0; source < inputChannels; ++source) value += input[frame * inputChannels + source] * coefficients[destination * inputChannels + source];
            output[frame * outputChannels + destination] += value * gain;
        }
    }
}
}
