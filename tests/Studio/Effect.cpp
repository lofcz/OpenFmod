#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "../Data/Writer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
void CheckEffect() {
    using namespace TestData;
    OpenFmod::Studio::Effect compressor;
    compressor.Type = 18;
    compressor.Parameters = {0.0f, 2.5f, 20.0f, 200.0f, 0.0f, std::string{}, true};
    OpenFmod::Studio::EffectProcessor processor(compressor, 48000);
    processor.SetParameter(4, 6.0f);
    std::array<float, 2> signal{0.01f, 0.01f};
    processor.Process(signal.data(), 1);
    if (signal[0] < 0.019f || signal[0] > 0.021f) throw std::runtime_error("Effect parameter was not applied");
    bool rejected = false;
    try { processor.SetParameter(4, 100.0f); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Invalid effect update accepted");
    processor.SetBypassed(true);
    signal = {0.01f, 0.01f};
    processor.Process(signal.data(), 1);
    if (signal[0] != 0.01f || signal[1] != 0.01f) throw std::runtime_error("Bypassed effect changed signal");
    processor.SetBypassed(false);
    processor.SetParameter(5, std::string("\1\0\0\0", 4));
    rejected = false;
    try { processor.Process(signal.data(), 1); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Sidechain compressor silently used its input");
    const std::array<float, 2> sidechain{};
    processor.ProcessWithSidechain(signal.data(), 1, sidechain.data(), 2);
    auto tap = std::make_shared<OpenFmod::Audio::SignalTap>();
    tap->SetGain(0.5f);
    signal = {0.1f, 0.2f};
    tap->Process(signal.data(), 1);
    if (signal[0] != 0.1f || signal[1] != 0.2f || tap->GetSamples(1)[1] != 0.1f) {
        throw std::runtime_error("Sidechain tap changed the audible signal");
    }
    processor.SetSidechains({tap});
    processor.Process(signal.data(), 1);
    rejected = false;
    try { tap->GetSamples(2); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Mismatched sidechain block accepted");
    OpenFmod::Studio::Effect panner;
    panner.Type = 27;
    panner.Parameters = {std::int32_t{1}, 0.0f, 0.0f, 360.0f, 0.0f, 0.0f, std::int32_t{1}, 60.0f, 0.0f, std::int32_t{4095}, std::string{}, std::int32_t{0}, 1.0f, 20.0f, std::int32_t{0}, 0.0f, 0.0f, 0.0f, std::int32_t{0}, std::string{}, std::int32_t{2}, 0.0f, std::string{}, false};
    OpenFmod::Studio::EffectProcessor cachedPanner(panner, 48000);
    const std::array<float, 8> surround{0.1f, 0.2f, 0.3f, 0.4f, 0.5f, 0.6f, 0.7f, 0.8f};
    for (const auto layout : {OpenFmod::Audio::SpeakerMode::Surround51, OpenFmod::Audio::SpeakerMode::Surround51, OpenFmod::Audio::SpeakerMode::Mono, OpenFmod::Audio::SpeakerMode::Surround71, OpenFmod::Audio::SpeakerMode::Stereo}) {
        OpenFmod::Studio::EffectProcessor freshPanner(panner, 48000);
        std::array<float, 2> expected{};
        std::array<float, 2> actual{};
        freshPanner.Process(surround.data(), expected.data(), 1, layout);
        cachedPanner.Process(surround.data(), actual.data(), 1, layout);
        if (actual != expected) throw std::runtime_error("Cached panner changed channel conversion");
    }
    std::string bytes(16, '\0');
    Append(bytes, 18, 4);
    Append(bytes, 0, 1);
    const auto offset = bytes.size();
    Append(bytes, 4, 4);
    Append(bytes, 0, 4);
    AppendFloat(bytes, -12);
    Append(bytes, 1, 4);
    Append(bytes, 0xfffffffe, 4);
    Append(bytes, 2, 4);
    Append(bytes, 1, 1);
    Append(bytes, 3, 4);
    Append(bytes, 3, 2);
    bytes.append("abc", 3);
    Append(bytes, 1, 1);
    OpenFmod::Bank::Chunk chunk{"LIST", "BEFF", 0, bytes.size(), {
        {"BEFB", {}, 0, offset, {}}, {"PMEF", {}, offset, bytes.size() - offset, {}}, {"LIST", "PRPS", 0, 0, {}}}};
    const auto effect = OpenFmod::Studio::ReadEffect(bytes, chunk);
    if (effect.Type != 18 || std::get<float>(effect.Parameters[0]) != -12
        || std::get<std::int32_t>(effect.Parameters[1]) != -2 || !std::get<bool>(effect.Parameters[2])
        || std::get<std::string>(effect.Parameters[3]) != "abc" || !effect.ParameterFlag) {
        throw std::runtime_error("Incorrect effect parameter decoding");
    }
    // SimpleHigh at cutoff <= 0 Hz (or rounding to keep == 1) must act as a
    // stable pass-through rather than an unbounded pole-zero integrator.
    for (const float cutoff : {0.0f, -10.0f, 1e-6f}) {
        OpenFmod::Studio::Effect high;
        high.Type = 26;
        high.Parameters = {cutoff};
        OpenFmod::Studio::EffectProcessor highPass(high, 48000);
        std::vector<float> dc(2 * 4096, 1.0f);
        highPass.Process(dc.data(), 4096);
        for (const float sample : dc) {
            if (sample != 1.0f) throw std::runtime_error("SimpleHigh at zero cutoff did not pass signal unchanged");
        }
    }
    {
        OpenFmod::Studio::Effect high;
        high.Type = 26;
        high.Parameters = {1000.0f};
        OpenFmod::Studio::EffectProcessor highPass(high, 48000);
        std::vector<float> dc(2 * 4096, 1.0f);
        highPass.Process(dc.data(), 4096);
        if (dc.back() >= 0.01f) throw std::runtime_error("SimpleHigh with positive cutoff did not attenuate DC");
    }
    // What FMOD 2.1.7 makes of the same input at 48 kHz.
    const auto play = [](std::uint32_t type, std::vector<OpenFmod::Studio::EffectParameter> parameters, std::size_t frames, auto input) {
        OpenFmod::Studio::Effect effect;
        effect.Type = type;
        effect.Parameters = std::move(parameters);
        OpenFmod::Studio::EffectProcessor unit(effect, 48000);
        std::vector<float> stereo(2 * frames);
        for (std::size_t frame = 0; frame < frames; ++frame) stereo[2 * frame] = stereo[2 * frame + 1] = input(frame);
        unit.Process(stereo.data(), frames);
        return stereo;
    };
    const auto expect = [](float value, float wanted, float tolerance, const char* message) {
        if (!(std::abs(value - wanted) <= tolerance)) throw std::runtime_error(message + (": " + std::to_string(value)) + " instead of " + std::to_string(wanted));
    };
    const auto impulse = [](std::size_t frame) { return frame ? 0.f : 1.f; };
    const auto level = [](std::size_t) { return 1.f; };
    const auto slope = [](std::size_t frame) { return static_cast<float>(frame) / 65536; };
    struct Response { std::uint32_t Type; std::vector<OpenFmod::Studio::EffectParameter> Parameters; std::array<float, 3> Values; };
    for (const auto& [type, parameters, values] : {
            Response{3, {1000.f, 1.f}, {1.55517e-5f, 1.19096e-4f, 4.50723e-4f}},
            Response{3, {1000.f, 3.f}, {1.73024e-5f, 1.35940e-4f, 5.31059e-4f}},
            Response{3, {22000.f, 1.f}, {0.70949f, 0.484717f, -0.312362f}}}) {
        const auto heard = play(type, parameters, 3, impulse);
        for (std::size_t frame = 0; frame < 3; ++frame)
            expect(heard[2 * frame], values[frame], 1e-5f * std::max(0.1f, std::abs(values[frame])), "Low-pass filter differs from FMOD");
    }
    for (const auto& [type, parameters, values] : {
            Response{20, {1000.f}, {0.0133977f, 0.0236938f, 0.0314269f}},
            Response{20, {18000.f}, {0.642596f, 0.254956f, 0.0758667f}},
            Response{20, {22000.f}, {1, 0, 0}}}) {
        const auto heard = play(type, parameters, 3, impulse);
        for (std::size_t frame = 0; frame < 3; ++frame)
            expect(heard[2 * frame], values[frame], 1e-5f, "Simple low-pass filter differs from FMOD");
    }
    {
        // Frequency, depth, shape, skew, duty, square, phase and spread.
        const auto triangle = play(22, {5.f, 1.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f}, 9600, level);
        for (const auto& [frame, value] : {std::pair{0, 0.f}, {400, 0.0833f}, {2400, 0.5f}, {4800, 1.f}, {7200, 0.5f}})
            expect(triangle[2 * frame], value, 1e-3f, "Tremolo differs from FMOD");
        const auto shaped = play(22, {5.f, 1.f, 0.54f, 0.f, 0.5f, 0.185f, 0.f, 0.f}, 9600, level);
        for (const auto& [frame, value] : {std::pair{1200, 0.1375f}, {2400, 0.5f}, {3600, 0.8625f}, {4800, 1.f}})
            expect(shaped[2 * frame], value, 2e-3f, "Shaped tremolo differs from FMOD");
        const auto pulsed = play(22, {5.f, 1.f, 0.f, 0.f, 0.25f, 0.5f, 0.f, 0.f}, 9600, level);
        for (const auto& [frame, value] : {std::pair{2800, 0.f}, {3600, 0.5f}, {4200, 1.f}, {7200, 0.f}})
            expect(pulsed[2 * frame], value, 1e-3f, "Pulsed tremolo differs from FMOD");
        const auto shallow = play(22, {0.3f, 0.635f, 0.f, 0.f, 0.5f, 0.f, 0.f, 0.f}, 80001, level);
        expect(shallow[0], 0.365f, 1e-3f, "Tremolo depth differs from FMOD");
        expect(shallow[2 * 80000], 1, 1e-3f, "Tremolo depth differs from FMOD");
        const auto spread = play(22, {5.f, 1.f, 0.f, 0.f, 0.5f, 0.f, 0.f, 1.f}, 401, level);
        expect(spread[800], 0.583f, 1e-3f, "Tremolo spread differs from FMOD");
        expect(spread[801], 0.417f, 1e-3f, "Tremolo spread differs from FMOD");
    }
    {
        // On a slope the output tells the delay. Mix, depth and rate.
        const auto flanged = play(8, {100.f, 0.5f, 1.f}, 48001, slope);
        expect(24000 - flanged[2 * 24000] * 65536, 240, 0.1f, "Flange delay differs from FMOD");
        expect(24000 - flanged[2 * 24000 + 1] * 65536, 240, 0.1f, "Flange delay differs from FMOD");
        expect(48000 - flanged[2 * 48000] * 65536, 0, 0.1f, "Flange delay differs from FMOD");
        const auto deep = play(8, {100.f, 1.f, 1.f}, 24001, slope);
        expect(24000 - deep[2 * 24000] * 65536, 960, 0.1f, "Flange depth differs from FMOD");
    }
    {
        // Mix, rate and depth. The wet part of each channel is a voice of its own.
        for (const auto& [mix, left, right] : {std::tuple{0.f, 1.f, 1.f}, {25.f, 1.33333f, 0.88889f}, {50.f, 1.6f, 0.8f},
                {74.5f, 1.45719f, 1.44262f}, {100.f, 1.33333f, 1.33333f}}) {
            const auto heard = play(14, {mix, 0.8f, 20.f}, 3000, level);
            expect(heard[5998], left, 1e-4f, "Chorus mix differs from FMOD");
            expect(heard[5999], right, 1e-4f, "Chorus mix differs from FMOD");
        }
        const auto swept = play(14, {100.f, 0.8f, 20.f}, 30001, slope);
        expect(60000 - swept[60000] * 65536 * 1.5f, 192, 0.2f, "Chorus depth differs from FMOD");
        expect(60000 - swept[60001] * 65536 * 1.5f, 96, 0.2f, "Chorus voices differ from FMOD");
    }
    bytes.back() = 2;
    try { OpenFmod::Studio::ReadEffect(bytes, chunk); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Invalid effect flag accepted");
}
