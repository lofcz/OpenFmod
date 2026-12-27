#include "OpenFmod/Audio/Filters/ThreeBandEq.hpp"
#include "OpenFmod/Audio/Filters/MultibandEq.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Audio/Signal/Precision.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <vector>
namespace {
std::vector<float> signal() {
    std::vector<float> result(12000);
    for (std::size_t i = 0; i < result.size() / 2; ++i) {
        result[i * 2] = std::sin(static_cast<float>(i) * 0.07f);
        result[i * 2 + 1] = std::cos(static_cast<float>(i) * 0.41f);
    }
    return result;
}
}
void CheckFilters() {
    using namespace OpenFmod::Audio;
    const auto normal = std::numeric_limits<float>::min();
    if (FlushSubnormal(normal) != normal || FlushSubnormal(-normal) != -normal
        || FlushSubnormal(std::numeric_limits<float>::denorm_min()) != 0) {
        throw std::runtime_error("Audio precision discarded normal values or retained subnormal values");
    }
    Biquad decay;
    decay.Configure(DesignPassFilter(48000, 1000, 0.7f, false));
    std::array<float, 2> impulse{1, 1};
    decay.Process(impulse.data(), 2);
    for (std::size_t frame = 0; frame < 48000; ++frame) {
        impulse = {};
        decay.Process(impulse.data(), 2);
    }
    if (impulse != std::array<float, 2>{}) throw std::runtime_error("Filter retained a subnormal tail");
    for (std::size_t channels : {1u, 4u, 6u, 8u}) {
        ThreeBandSettings settings;
        settings.GainDecibels = {-4, 2, -8};
        ThreeBandEq combined(48000, settings);
        std::vector<ThreeBandEq> individual(channels, ThreeBandEq(48000, settings));
        std::vector<float> input(128 * channels);
        for (std::size_t index = 0; index < input.size(); ++index) input[index] = std::sin(static_cast<float>(index) * 0.13f);
        auto output = input;
        combined.Process(output.data(), 128, channels);
        for (std::size_t channel = 0; channel < channels; ++channel) {
            std::vector<float> mono(128);
            for (std::size_t frame = 0; frame < 128; ++frame) mono[frame] = input[frame * channels + channel];
            individual[channel].Process(mono.data(), 128, 1);
            for (std::size_t frame = 0; frame < 128; ++frame) {
                const float together = output[frame * channels + channel];
                if (mono[frame] != together) {
                    std::ostringstream message;
                    message << "Equalizer leaked state across channels: channel " << channel << " of " << channels << ", frame " << frame
                        << std::hexfloat << ", alone " << mono[frame] << ", together " << together;
                    throw std::runtime_error(message.str());
                }
            }
        }
    }
    for (std::uint32_t slope = 0; slope < 3; ++slope) {
        ThreeBandSettings settings;
        settings.Slope = slope;
        settings.GainDecibels = {-4, 2, -8};
        ThreeBandEq whole(48000, settings);
        ThreeBandEq split(48000, settings);
        auto a = signal();
        auto b = a;
        whole.Process(a.data(), 6000);
        split.Process(b.data(), 17);
        split.Process(b.data() + 34, 5983);
        if (a != b) throw std::runtime_error("Equalizer output depends on block boundaries");
        settings.GainDecibels = {-8, -2, -4};
        settings.LowCrossover = 600;
        settings.HighCrossover = 3200;
        whole.Configure(settings);
        split.Configure(settings);
        a = signal();
        b = a;
        whole.Process(a.data(), 6000);
        for (std::size_t i = 0; i < 6000; ++i) split.Process(b.data() + i * 2, 1);
        if (a != b) throw std::runtime_error("Equalizer automation depends on block boundaries");
        settings.GainDecibels = {-80, -80, -80};
        whole.Configure(settings);
        whole.Process(a.data(), 6000);
        if (std::any_of(a.begin() + 512, a.end(), [](float value) { return value != 0; })) {
            throw std::runtime_error("Muted equalizer bands leak audio");
        }
    }
    for (int type = 0; type <= static_cast<int>(FilterType::HighPass6); ++type) {
        MultibandEq whole(48000), split(48000);
        EqualizerBand band{static_cast<FilterType>(type), 2300, 1.2f, -7};
        whole.Configure(0, band);
        split.Configure(0, band);
        auto a = signal(), b = a;
        whole.Process(a.data(), 6000);
        split.Process(b.data(), 137);
        split.Process(b.data() + 274, 5863);
        if (a != b) throw std::runtime_error("Multiband equalizer depends on block boundaries");
        band.Frequency = 4100;
        whole.Configure(0, band, 256);
        split.Configure(0, band, 256);
        a = signal();
        b = a;
        whole.Process(a.data(), 6000);
        for (std::size_t i = 0; i < 6000; ++i) split.Process(b.data() + i * 2, 1);
        if (a != b) throw std::runtime_error("Multiband coefficient ramp depends on block boundaries");
    }
    // Switching filter type or re-enabling/increasing stages must reset DF2 state so low-frequency
    // state buildup does not discharge as a massive transient.
    for (const auto nextType : {FilterType::Peaking, FilterType::HighPass12}) {
        MultibandEq switched(48000);
        switched.Configure(0, EqualizerBand{FilterType::LowPass12, 20.0f, 0.70710678f, 0.0f});
        std::vector<float> warmup(48000 * 2, 1.0f);
        switched.Process(warmup.data(), 48000);
        switched.Configure(0, EqualizerBand{nextType, 1000.0f, 0.70710678f, 0.0f}, 64);
        std::vector<float> silence(512 * 2, 0.0f);
        switched.Process(silence.data(), 512);
        for (const float sample : silence) {
            if (sample != 0.0f) throw std::runtime_error("Multiband equalizer leaked DF2 state across filter type change");
        }
    }
    {
        MultibandEq switched(48000);
        switched.Configure(0, EqualizerBand{FilterType::LowPass12, 20.0f, 0.70710678f, 0.0f});
        std::vector<float> warmup(48000 * 2, 1.0f);
        switched.Process(warmup.data(), 48000);
        switched.Configure(0, EqualizerBand{FilterType::Peaking, 1000.0f, 0.70710678f, 3.0f});
        std::vector<float> active(512 * 2, 1.0f);
        switched.Process(active.data(), 512);
        for (const float sample : active) {
            if (!std::isfinite(sample) || std::abs(sample) > 4.0f) {
                throw std::runtime_error("Multiband equalizer produced a DF2 spike after switching filter type");
            }
        }
    }
    {
        MultibandEq staged(48000);
        staged.Configure(0, EqualizerBand{FilterType::LowPass48, 20.0f, 0.70710678f, 0.0f});
        std::vector<float> warmup(48000 * 2, 1.0f);
        staged.Process(warmup.data(), 48000);
        staged.Configure(0, EqualizerBand{FilterType::Disabled, 20.0f, 0.70710678f, 0.0f});
        staged.Configure(0, EqualizerBand{FilterType::LowPass48, 1000.0f, 0.70710678f, 0.0f});
        std::vector<float> silence(512 * 2, 0.0f);
        staged.Process(silence.data(), 512);
        for (const float sample : silence) {
            if (sample != 0.0f) throw std::runtime_error("Multiband equalizer retained DF2 state after disable and re-enable");
        }
    }
    ThreeBandEq isolated(48000);
    auto stereo = signal();
    for (std::size_t i = 1; i < stereo.size(); i += 2) stereo[i] = 0;
    isolated.Process(stereo.data(), stereo.size() / 2);
    for (std::size_t i = 1; i < stereo.size(); i += 2) {
        if (stereo[i] != 0) throw std::runtime_error("Equalizer leaks between channels");
    }
    {
        const auto expectNullRejected = [](auto&& fn, const char* message) {
            bool rejected = false;
            try { fn(); }
            catch (const OpenFmod::FormatError&) { rejected = true; }
            if (!rejected) throw std::runtime_error(message);
        };
        Biquad single, second;
        single.Configure(DesignPassFilter(48000, 1000, 0.7f, false));
        second.Configure(DesignPassFilter(48000, 2000, 0.7f, true));
        single.ProcessStereo(nullptr, 0);
        Biquad::ProcessPair(single, second, nullptr, 0);
        Biquad::ProcessChain(single, second, nullptr, 0);
        expectNullRejected([&] { single.ProcessStereo(nullptr, 4); }, "Biquad::ProcessStereo accepted null buffer");
        expectNullRejected([&] { Biquad::ProcessPair(single, second, nullptr, 4); }, "Biquad::ProcessPair accepted null buffer");
        expectNullRejected([&] { Biquad::ProcessChain(single, second, nullptr, 4); }, "Biquad::ProcessChain accepted null buffer");
        single.Configure(DesignPassFilter(48000, 1500, 0.7f, false), 8);
        expectNullRejected([&] { single.ProcessStereo(nullptr, 4); }, "Ramping Biquad::ProcessStereo accepted null buffer");
        expectNullRejected([&] { Biquad::ProcessPair(single, second, nullptr, 4); }, "Ramping Biquad::ProcessPair accepted null buffer");
    }
    ThreeBandSettings invalid;
    invalid.Slope = 3;
    try { isolated.Configure(invalid); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Invalid equalizer slope accepted");
}
