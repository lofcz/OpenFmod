#include "OpenFmod/Audio/Reverb/Reverb.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>
void CheckReverb() {
    using namespace OpenFmod::Audio;
    ReverbSettings settings;
    settings.DryDecibels = -80;
    Reverb whole(48000, settings), blocks(48000, settings);
    // The first block with sound brings a reverb in; a negative zero is no silence.
    std::vector<float> opening(512, -0.0f);
    whole.Process(opening.data(), 256);
    std::fill(opening.begin(), opening.end(), -0.0f);
    blocks.Process(opening.data(), 256);
    std::vector<float> first(96000), second;
    first[0] = 1;
    second = first;
    whole.Process(first.data(), first.size() / 2);
    for (std::size_t frame = 0; frame < second.size() / 2; frame += 127) {
        blocks.Process(second.data() + frame * 2, std::min<std::size_t>(127, second.size() / 2 - frame));
    }
    if (first != second) throw std::runtime_error("Reverb changes with render block size");
    // The first echo as FMOD 2.1.5 gives it for early delays of 8 and 162 ms.
    for (const auto& [delay, frame] : {std::pair{8.0f, 7}, std::pair{162.0f, 57}}) {
        ReverbSettings echo;
        echo.DryDecibels = -80;
        echo.EarlyDelayMilliseconds = delay;
        echo.LateMixPercent = 0;
        Reverb reverb(48000, echo);
        std::vector<float> impulse(2048, -0.0f);
        reverb.Process(impulse.data(), 1024);
        std::fill(impulse.begin(), impulse.end(), 0.0f);
        impulse[0] = impulse[1] = 1;
        reverb.Process(impulse.data(), 1024);
        const auto heard = std::find_if(impulse.begin(), impulse.end(), [](float x) { return std::abs(x) > 1e-3f; });
        if (heard - impulse.begin() != 2 * frame) throw std::runtime_error("The first echo of the reverb comes at another time");
    }
    double energy = 0;
    for (const auto value : first) {
        if (!std::isfinite(value)) throw std::runtime_error("Nonfinite reverb impulse response");
        energy += value * value;
    }
    if (energy <= 0 || energy >= 10) throw std::runtime_error("Invalid reverb tail energy");
    whole.Reset();
    std::fill(first.begin(), first.end(), 0);
    whole.Process(first.data(), first.size() / 2);
    for (const auto value : first) {
        if (value != 0) throw std::runtime_error("Reverb reset retained audio");
    }
    settings.DryDecibels = 0;
    settings.WetDecibels = -80;
    whole.Configure(settings);
    std::fill(first.begin(), first.end(), -0.0f);
    whole.Process(first.data(), 256);
    std::fill(first.begin(), first.end(), 0.25f);
    whole.Process(first.data(), first.size() / 2);
    for (const auto value : first) {
        if (value != 0.25f) throw std::runtime_error("Muted reverb changed dry audio");
    }

    // Low sample rates must clamp high-cut and HF-reference frequencies below
    // Nyquist rather than aliasing cos(2*pi*f/rate) back toward DC.
    for (const std::uint32_t lowRate : {8000u, 16000u, 20000u}) {
        ReverbSettings wide;
        wide.DryDecibels = -80;
        wide.HighCutFrequency = 20000;
        wide.HighFrequencyReference = static_cast<float>(lowRate);
        ReverbSettings narrow = wide;
        narrow.HighCutFrequency = 500;
        Reverb bright(lowRate, wide), dark(lowRate, narrow);
        std::vector<float> prime(512, -0.0f);
        bright.Process(prime.data(), 256);
        std::fill(prime.begin(), prime.end(), -0.0f);
        dark.Process(prime.data(), 256);
        std::vector<float> a(4096, 0.0f), b(4096, 0.0f);
        a[0] = a[1] = b[0] = b[1] = 1.0f;
        bright.Process(a.data(), 2048);
        dark.Process(b.data(), 2048);
        double brightEnergy = 0, darkEnergy = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            if (!std::isfinite(a[i]) || !std::isfinite(b[i])) throw std::runtime_error("Nonfinite low-rate reverb output");
            brightEnergy += a[i] * a[i];
            darkEnergy += b[i] * b[i];
        }
        if (!(brightEnergy > darkEnergy)) throw std::runtime_error("Low-rate reverb high-cut aliased below Nyquist");
    }

    // Disabling and re-enabling the low shelf must reset its DF2 state so
    // stale low-frequency buildup does not discharge on re-enable.
    {
        ReverbSettings shelfSettings;
        shelfSettings.DryDecibels = -80;
        shelfSettings.WetDecibels = 0;
        shelfSettings.EarlyDelayMilliseconds = 0;
        shelfSettings.LateDelayMilliseconds = 0;
        shelfSettings.LateMixPercent = 0;
        shelfSettings.DecayMilliseconds = 100;
        shelfSettings.LowShelfFrequency = 20;
        shelfSettings.LowShelfDecibels = -36;
        Reverb shelfReverb(48000, shelfSettings);
        std::vector<float> charge(48000 * 2, 1.0f);
        shelfReverb.Process(charge.data(), 48000);
        shelfSettings.LowShelfDecibels = 0;
        shelfReverb.Configure(shelfSettings);
        std::vector<float> drain(96000 * 2, 0.0f);
        shelfReverb.Process(drain.data(), 96000);
        shelfSettings.LowShelfFrequency = 1000;
        shelfSettings.LowShelfDecibels = 12;
        shelfReverb.Configure(shelfSettings);
        std::vector<float> silence(2048 * 2, 0.0f);
        shelfReverb.Process(silence.data(), 2048);
        float peak = 0;
        for (const float sample : silence) {
            if (!std::isfinite(sample)) throw std::runtime_error("Nonfinite reverb output after low-shelf re-enable");
            peak = std::max(peak, std::abs(sample));
        }
        if (peak > 1e-4f) throw std::runtime_error("Reverb low-shelf discharged stale DF2 state on re-enable");
    }

    // Automating LowShelfFrequency and LowShelfDecibels from steady state must
    // take effect and remain consistent across steady and transition paths.
    {
        ReverbSettings base;
        base.DryDecibels = -80;
        base.WetDecibels = 0;
        base.LowShelfFrequency = 250;
        base.LowShelfDecibels = 0;
        Reverb whole(48000, base), split(48000, base), unchanged(48000, base);
        std::vector<float> prime(512, -0.0f);
        whole.Process(prime.data(), 256);
        std::fill(prime.begin(), prime.end(), -0.0f);
        split.Process(prime.data(), 256);
        std::fill(prime.begin(), prime.end(), -0.0f);
        unchanged.Process(prime.data(), 256);

        ReverbSettings boosted = base;
        boosted.LowShelfFrequency = 800;
        boosted.LowShelfDecibels = 12;
        whole.Configure(boosted);
        split.Configure(boosted);
        std::vector<float> a(4096 * 2), b, c;
        for (std::size_t frame = 0; frame < 4096; ++frame) {
            const float sample = std::sin(static_cast<float>(frame) * (6.2831853071795864769f * 100.0f / 48000.0f));
            a[frame * 2] = a[frame * 2 + 1] = sample;
        }
        b = a;
        c = a;
        whole.Process(a.data(), 4096);
        split.Process(b.data(), 1);
        split.Process(b.data() + 2, 4095);
        unchanged.Process(c.data(), 4096);
        if (a != b) throw std::runtime_error("Reverb low-shelf automation depends on block boundaries");
        double boostedEnergy = 0, baseEnergy = 0;
        for (std::size_t i = 0; i < a.size(); ++i) {
            boostedEnergy += a[i] * a[i];
            baseEnergy += c[i] * c[i];
        }
        if (!(boostedEnergy > baseEnergy * 2.0)) throw std::runtime_error("Reverb low-shelf automation had no effect");

        ReverbSettings shifted = boosted;
        shifted.LowShelfFrequency = 80;
        whole.Configure(shifted);
        split.Configure(shifted);
        std::vector<float> midA(4096 * 2), midB;
        for (std::size_t frame = 0; frame < 4096; ++frame) {
            const float sample = std::sin(static_cast<float>(frame) * (6.2831853071795864769f * 400.0f / 48000.0f));
            midA[frame * 2] = midA[frame * 2 + 1] = sample;
        }
        midB = midA;
        whole.Process(midA.data(), 4096);
        split.Process(midB.data(), 1);
        split.Process(midB.data() + 2, 4095);
        if (midA != midB) throw std::runtime_error("Reverb low-shelf frequency change depends on block boundaries");
    }

    // Muted reverb must reject nonfinite inputs and nonfinite dry outputs cleanly.
    {
        const auto expectNonfiniteRejected = [](auto&& fn, const char* message) {
            bool rejected = false;
            try { fn(); }
            catch (const OpenFmod::FormatError&) { rejected = true; }
            if (!rejected) throw std::runtime_error(message);
        };
        ReverbSettings mutedSettings;
        mutedSettings.DryDecibels = 20;
        mutedSettings.WetDecibels = -80;
        Reverb muted(48000, mutedSettings);
        std::vector<float> prime(512, -0.0f);
        muted.Process(prime.data(), 256);

        std::vector<float> dryCancelOverflow{2e38f, -2e38f, 0.25f, -0.25f};
        expectNonfiniteRejected([&] { muted.Process(dryCancelOverflow.data(), 2); },
            "Muted reverb allowed cancelling nonfinite dry output");
        std::vector<float> drySingleOverflow{2e38f, 0.0f};
        expectNonfiniteRejected([&] { muted.Process(drySingleOverflow.data(), 1); },
            "Muted reverb allowed single-channel nonfinite dry output");
        std::vector<float> nanInput{std::numeric_limits<float>::quiet_NaN(), 0.0f};
        expectNonfiniteRejected([&] { muted.Process(nanInput.data(), 1); },
            "Muted reverb accepted NaN input");
        std::vector<float> clean{0.25f, -0.25f};
        muted.Process(clean.data(), 1);
        if (!std::isfinite(clean[0]) || !std::isfinite(clean[1]) || std::abs(clean[0] - 2.5f) > 1e-4f || std::abs(clean[1] + 2.5f) > 1e-4f) {
            throw std::runtime_error("Muted reverb state corrupted after rejecting nonfinite block");
        }
    }

    // Steady-state reverb must reject nonfinite inputs before mutating delay lines or filter state.
    {
        const auto expectNonfiniteRejected = [](auto&& fn, const char* message) {
            bool rejected = false;
            try { fn(); }
            catch (const OpenFmod::FormatError&) { rejected = true; }
            if (!rejected) throw std::runtime_error(message);
        };
        ReverbSettings steadySettings;
        steadySettings.DryDecibels = 20;
        steadySettings.WetDecibels = 0;
        Reverb tested(48000, steadySettings), reference(48000, steadySettings);
        std::vector<float> warmup(512, 0.0f);
        warmup[0] = warmup[1] = 0.5f;
        auto warmupRef = warmup;
        tested.Process(warmup.data(), 256);
        reference.Process(warmupRef.data(), 256);

        std::vector<float> withNan{0.25f, 0.25f, std::numeric_limits<float>::quiet_NaN(), 0.0f};
        expectNonfiniteRejected([&] { tested.Process(withNan.data(), 2); },
            "Steady reverb accepted NaN input");
        std::vector<float> withInf{0.25f, 0.25f, std::numeric_limits<float>::infinity(), -std::numeric_limits<float>::infinity()};
        expectNonfiniteRejected([&] { tested.Process(withInf.data(), 2); },
            "Steady reverb accepted infinite input");
        std::vector<float> withSumOverflow{0.25f, 0.25f, 2e38f, 2e38f};
        expectNonfiniteRejected([&] { tested.Process(withSumOverflow.data(), 2); },
            "Steady reverb accepted overflowing channel sum");
        std::vector<float> withDryOverflow{0.25f, 0.25f, 2e38f, -2e38f};
        expectNonfiniteRejected([&] { tested.Process(withDryOverflow.data(), 2); },
            "Steady reverb accepted overflowing dry output");

        std::vector<float> afterTested(1024, 0.0f);
        afterTested[0] = 0.125f;
        afterTested[1] = -0.125f;
        auto afterReference = afterTested;
        tested.Process(afterTested.data(), 512);
        reference.Process(afterReference.data(), 512);
        for (const float sample : afterTested) {
            if (!std::isfinite(sample)) throw std::runtime_error("Steady reverb state poisoned by rejected nonfinite call");
        }
        if (afterTested != afterReference) {
            throw std::runtime_error("Steady reverb mutated delay or filter state on rejected nonfinite call");
        }
    }
}
