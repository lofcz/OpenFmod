#include "OpenFmod/Audio/Spatial/Panner.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <limits>
namespace OpenFmod::Audio {
Panner::Panner(const PannerSettings& settings) : matrix(PannerMatrix(settings)), target(matrix), monoMatrix(MonoPannerMatrix(settings)), monoTarget(monoMatrix) {}
void Panner::Configure(const PannerSettings& settings, std::uint32_t rampFrames) {
    target = PannerMatrix(settings);
    remaining = rampFrames;
    monoTarget = MonoPannerMatrix(settings);
    monoRemaining = rampFrames;
    if (!monoRemaining) monoMatrix = monoTarget;
    else for (std::size_t index = 0; index < 2; ++index) monoIncrement[index] = (monoTarget[index] - monoMatrix[index]) / monoRemaining;
    if (!remaining) matrix = target;
    else for (std::size_t index = 0; index < 4; ++index) increment[index] = (target[index] - matrix[index]) / remaining;
}
void Panner::Process(float* stereo, std::size_t frames) {
    if ((frames && !stereo) || frames > std::numeric_limits<std::size_t>::max() / 2) throw FormatError("Invalid panner buffer");
    for (std::size_t frame = 0; frame < frames; ++frame) {
        const auto left = stereo[frame * 2];
        const auto right = stereo[frame * 2 + 1];
        stereo[frame * 2] = left * matrix[0] + right * matrix[2];
        stereo[frame * 2 + 1] = left * matrix[1] + right * matrix[3];
        if (remaining) {
            if (--remaining == 0) matrix = target;
            else for (std::size_t index = 0; index < 4; ++index) matrix[index] += increment[index];
        }
    }
}
void Panner::Skip(std::size_t frames) {
    // The mono and the stereo way each run only while they are in use.
    const auto run = [frames](auto& current, const auto& wanted, const auto& change, std::uint32_t& left) {
        if (!left) return;
        if (frames >= left) { current = wanted; left = 0; return; }
        for (std::size_t index = 0; index < current.size(); ++index) current[index] += change[index] * static_cast<float>(frames);
        left -= static_cast<std::uint32_t>(frames);
    };
    run(matrix, target, increment, remaining);
    run(monoMatrix, monoTarget, monoIncrement, monoRemaining);
}
void Panner::ProcessMono(const float* input, float* stereo, std::size_t frames) {
    if ((frames && (!input || !stereo || input == stereo)) || frames > std::numeric_limits<std::size_t>::max() / 2) throw FormatError("Invalid mono panner buffer");
    for (std::size_t frame = 0; frame < frames; ++frame) {
        stereo[frame * 2] = input[frame] * monoMatrix[0];
        stereo[frame * 2 + 1] = input[frame] * monoMatrix[1];
        if (monoRemaining) {
            if (--monoRemaining == 0) monoMatrix = monoTarget;
            else for (std::size_t index = 0; index < 2; ++index) monoMatrix[index] += monoIncrement[index];
        }
    }
}

}
