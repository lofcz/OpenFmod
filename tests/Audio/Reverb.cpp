#include "OpenFmod/Audio/Reverb/Reverb.hpp"
#include <algorithm>
#include <cmath>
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
}
