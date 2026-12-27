#include "OpenFmod/Audio/Spatial/Projection.hpp"
#include "OpenFmod/Audio/Spatial/Layout.hpp"
#include "OpenFmod/Audio/Spatial/Speakers.hpp"
#include "OpenFmod/Audio/Spatial/MixMatrix.hpp"
#include "OpenFmod/Audio/Spatial/Panner.hpp"
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>
#include <vector>
void CheckSpatial() {
    using namespace OpenFmod::Audio;
    PlanarPanner panner({4, {{0, -45}, {1, 45}, {2, -135}, {3, 135}}, {}});
    const auto diffuse = panner.Project(0, 360);
    for (const auto gain : diffuse) if (gain != 0.5f) throw std::runtime_error("Unequal diffuse speaker gains");
    for (int angle = -180; angle < 180; angle += 5) {
        for (int extent = 0; extent <= 360; extent += 15) {
            const auto gains = panner.Project(static_cast<float>(angle), static_cast<float>(extent));
            float power = 0;
            for (const auto gain : gains) {
                if (gain < 0) throw std::runtime_error("Negative planar speaker gain");
                power += gain * gain;
            }
            if (std::abs(power - 1) > 0.000001f) throw std::runtime_error("Planar projection changed power");
        }
    }
    const auto single = panner.Project(-45, 0);
    if (single[0] != 1 || single[1] != 0 || single[2] != 0 || single[3] != 0) {
        throw std::runtime_error("Source on a speaker leaked into another channel");
    }
    const Speakers speakers(SpeakerMode::Surround51);
    for (int rotation = -180; rotation <= 180; rotation += 30) {
        const auto matrix = speakers.ProjectStereo(25, 210, static_cast<float>(rotation));
        for (std::size_t channel = 0; channel < 2; ++channel) {
            float power = 0;
            for (std::size_t speaker = 0; speaker < speakers.GetChannels(); ++speaker) {
                const auto gain = matrix[channel * speakers.GetChannels() + speaker];
                power += gain * gain;
            }
            if (std::abs(power - 1) > 0.000001f) throw std::runtime_error("Rotated stereo source changed power");
        }
    }
    // FMOD 2.01.05, one speaker at a time: for each input channel, how much of
    // it arrives in each output channel.
    const std::pair<std::pair<std::size_t, std::size_t>, std::vector<float>> conversions[]{
        {{1, 2}, {0.7071f, 0.7071f}},
        {{1, 4}, {0.7071f, 0.7071f, 0, 0}},
        {{1, 5}, {0.7071f, 0.7071f, 0, 0, 0}},
        {{1, 6}, {0.7071f, 0.7071f, 0, 0, 0, 0}},
        {{1, 8}, {0.7071f, 0.7071f, 0, 0, 0, 0, 0, 0}},
        {{2, 1}, {0.7071068f, 0.7071068f}},
        {{2, 4}, {1, 0, 0, 0, 0, 1, 0, 0}},
        {{2, 5}, {1, 0, 0, 0, 0, 0, 1, 0, 0, 0}},
        {{2, 6}, {1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0}},
        {{2, 8}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0}},
        {{4, 1}, {0.5f, 0.5f, 0.5f, 0.5f}},
        {{4, 2}, {1, 0, 0, 1, 0.7071f, 0, 0, 0.7071f}},
        {{4, 5}, {0.9616f, 0, 0, 0.2746f, 0, 0, 0.9616f, 0, 0, 0.2746f, 0, 0, 0, 0.9603f, 0.4226f, 0, 0, 0, 0.4226f, 0.9603f}},
        {{4, 6}, {0.9616f, 0, 0, 0, 0.2746f, 0, 0, 0.9616f, 0, 0, 0, 0.2746f, 0, 0, 0, 0, 0.9603f, 0.4226f, 0, 0, 0, 0, 0.4226f, 0.9603f}},
        {{4, 8}, {0.9391f, 0, 0, 0, 0.3437f, 0, 0, 0, 0, 0.9391f, 0, 0, 0, 0.3437f, 0, 0, 0, 0, 0, 0, 0.3437f, 0, 0.9391f, 0, 0, 0, 0, 0, 0, 0.3437f, 0, 0.9391f}},
        {{5, 1}, {0.4472136f, 0.4472136f, 0.4472136f, 0.4472136f, 0.4472136f}},
        {{5, 2}, {1, 0, 0, 1, 0.7071f, 0.7071f, 0.7071f, 0, 0, 0.7071f}},
        {{5, 4}, {1, 0, 0, 0, 0, 1, 0, 0, 0.7071f, 0.7071f, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {{5, 6}, {1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1}},
        {{5, 8}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0.8828f, 0, 0.4697f, 0, 0, 0, 0, 0, 0, 0.8828f, 0, 0.4697f}},
        {{6, 1}, {0.4472136f, 0.4472136f, 0.4472136f, 0, 0.4472136f, 0.4472136f}},
        {{6, 2}, {1, 0, 0, 1, 0.7071f, 0.7071f, 0, 0, 0.7071f, 0, 0, 0.7071f}},
        {{6, 4}, {1, 0, 0, 0, 0, 1, 0, 0, 0.7071f, 0.7071f, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}},
        {{6, 5}, {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1}},
        {{6, 8}, {1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0.8828f, 0, 0.4697f, 0, 0, 0, 0, 0, 0, 0.8828f, 0, 0.4697f}},
        {{8, 1}, {0.3779645f, 0.3779645f, 0.3779645f, 0, 0.3779645f, 0.3779645f, 0.3779645f, 0.3779645f}},
        {{8, 2}, {1, 0, 0, 1, 0.7071f, 0.7071f, 0, 0, 0.7071f, 0, 0, 0.7071f, 0.596f, 0, 0, 0.596f}},
        {{8, 4}, {0.9659f, 0.2588f, 0, 0, 0.2588f, 0.9659f, 0, 0, 0.7071f, 0.7071f, 0, 0, 0, 0, 0, 0, 0.7071f, 0, 0.7071f, 0, 0, 0.7071f, 0, 0.7071f, 0, 0, 0.9659f, 0.2588f, 0, 0, 0.2588f, 0.9659f}},
        {{8, 5}, {1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0.3673f, 0, 0, 0.93f, 0, 0, 0.3673f, 0, 0, 0.93f, 0, 0, 0, 0.7f, 0.46f, 0, 0, 0, 0.46f, 0.7f}},
        {{8, 6}, {1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0.3673f, 0, 0, 0, 0.93f, 0, 0, 0.3673f, 0, 0, 0, 0.93f, 0, 0, 0, 0, 0.7f, 0.46f, 0, 0, 0, 0, 0.46f, 0.7f}},
    };
    for (const auto& [channels, gains] : conversions) {
        const MixMatrix matrix(SpeakerLayout(channels.first), SpeakerLayout(channels.second));
        for (std::size_t index = 0; index < gains.size(); ++index)
            if (std::abs(matrix.Get(index / channels.second, index % channels.second) - gains[index]) > 0.000001f) throw std::runtime_error("Wrong conversion between speaker layouts");
    }
    // The same panner of FMOD 2.01.05 in each layout, mixed down to stereo.
    struct Measured { SpeakerMode Layout; float Direction, Extent; std::array<float, 2> Mono; std::array<float, 4> Stereo; };
    const Measured measured[]{
        {SpeakerMode::Stereo, 0, 0, {0.7071067f, 0.7071068f}, {0.7071067f, 0.7071068f, 0.7071067f, 0.7071068f}},
        {SpeakerMode::Stereo, 0, 360, {0.7071067f, 0.7071068f}, {0.94972f, 0.3131005f, 0.3131004f, 0.94972f}},
        {SpeakerMode::Stereo, 0, 180, {0.7071067f, 0.7071068f}, {0.94972f, 0.3131004f, 0.3131003f, 0.94972f}},
        {SpeakerMode::Stereo, 60, 0, {0.1260043f, 0.9920297f}, {0.1260043f, 0.9920297f, 0.1260043f, 0.9920297f}},
        {SpeakerMode::Stereo, 60, 90, {0.2000822f, 0.9797791f}, {0.2861778f, 0.9581766f, 0.095147f, 0.9954633f}},
        {SpeakerMode::Stereo, -120, 30, {0.990884f, 0.1347179f}, {0.9939861f, 0.1095065f, 0.9875799f, 0.1571179f}},
        {SpeakerMode::Quad, 0, 0, {0.7071068f, 0.7071068f}, {0.7071068f, 0.7071068f, 0.7071068f, 0.7071068f}},
        {SpeakerMode::Quad, 0, 360, {0.85355f, 0.85355f}, {1.191251f, 0.194976f, 0.194976f, 1.191251f}},
        {SpeakerMode::Quad, 0, 180, {0.7785829f, 0.7785829f}, {1.100224f, 0.1987568f, 0.1987568f, 1.100224f}},
        {SpeakerMode::Quad, 60, 0, {0, 1.148937f}, {0, 1.148937f, 0, 1.148937f}},
        {SpeakerMode::Quad, 60, 90, {0.0895891f, 1.178653f}, {0.2222209f, 1.080423f, 0, 1.194475f}},
        {SpeakerMode::Quad, -120, 30, {0.9418251f, 0}, {0.9750792f, 0, 0.8616011f, 0}},
        {SpeakerMode::Surround, 0, 0, {0.7071f, 0.7071f}, {0.7071f, 0.7071f, 0.7071f, 0.7071f}},
        {SpeakerMode::Surround, 0, 360, {1.079663f, 1.079663f}, {1.383886f, 0.3464603f, 0.3464603f, 1.383886f}},
        {SpeakerMode::Surround, 0, 180, {1.080573f, 1.080573f}, {1.357431f, 0.3193893f, 0.3193893f, 1.357431f}},
        {SpeakerMode::Surround, 60, 0, {0, 1.223893f}, {0, 1.223893f, 0, 1.223893f}},
        {SpeakerMode::Surround, 60, 90, {0.0853528f, 1.291948f}, {0.1609915f, 1.237113f, 0, 1.216233f}},
        {SpeakerMode::Surround, -120, 30, {0.7049423f, 0.1388259f}, {0.6962727f, 0.1232668f, 0.6966095f, 0.1834566f}},
        {SpeakerMode::Surround51, 0, 0, {0.7071f, 0.7071f}, {0.7071f, 0.7071f, 0.7071f, 0.7071f}},
        {SpeakerMode::Surround51, 0, 360, {1.079663f, 1.079663f}, {1.383886f, 0.3464603f, 0.3464603f, 1.383886f}},
        {SpeakerMode::Surround51, 0, 180, {1.080573f, 1.080573f}, {1.357431f, 0.3193893f, 0.3193893f, 1.357431f}},
        {SpeakerMode::Surround51, 60, 0, {0, 1.223893f}, {0, 1.223893f, 0, 1.223893f}},
        {SpeakerMode::Surround51, 60, 90, {0.0853528f, 1.291948f}, {0.1609915f, 1.237113f, 0, 1.216233f}},
        {SpeakerMode::Surround51, -120, 30, {0.7049423f, 0.1388259f}, {0.6962727f, 0.1232668f, 0.6966095f, 0.1834566f}},
        {SpeakerMode::Surround71, 0, 0, {0.7071f, 0.7071f}, {0.7071f, 0.7071f, 0.7071f, 0.7071f}},
        {SpeakerMode::Surround71, 0, 360, {1.137749f, 1.137749f}, {1.486703f, 0.2477202f, 0.2477202f, 1.486703f}},
        {SpeakerMode::Surround71, 0, 180, {1.101464f, 1.101464f}, {1.393841f, 0.2886723f, 0.2886723f, 1.393841f}},
        {SpeakerMode::Surround71, 60, 0, {0, 1.207102f}, {0, 1.207102f, 0, 1.207102f}},
        {SpeakerMode::Surround71, 60, 90, {0.0747612f, 1.305541f}, {0.1509594f, 1.272473f, 0, 1.130847f}},
        {SpeakerMode::Surround71, -120, 30, {0.9214308f, 0}, {0.9247314f, 0, 0.895192f, 0}},
    };
    for (const auto& row : measured) {
        PannerSettings flat;
        flat.Mode = 2;
        flat.Discrete = false;
        flat.Layout = row.Layout;
        flat.Direction = row.Direction;
        flat.Extent = row.Extent;
        flat.SpatialBlend = 0;
        const auto mono = MonoPannerMatrix(flat);
        const auto stereo = PannerMatrix(flat);
        for (std::size_t index = 0; index < 2; ++index) if (std::abs(mono[index] - row.Mono[index]) > 0.0001f) throw std::runtime_error("Wrong mono panner gain");
        for (std::size_t index = 0; index < 4; ++index) if (std::abs(stereo[index] - row.Stereo[index]) > 0.0001f) throw std::runtime_error("Wrong stereo panner gain");
    }
    PannerSettings settings;
    settings.Mode = 2;
    settings.Layout = SpeakerMode::Surround51;
    settings.SpatialBlend = 1;
    settings.Listeners[0].Distance = 100;
    const auto muted = PannerMatrix(settings);
    for (const auto value : muted) if (value != 0) throw std::runtime_error("Distant source was not attenuated");
    settings.Mode = 1;
    Panner whole(settings), partitioned(settings);
    settings.Balance = 100;
    whole.Configure(settings, 64);
    partitioned.Configure(settings, 64);
    std::vector<float> first(256, 1), second(first);
    whole.Process(first.data(), 128);
    partitioned.Process(second.data(), 23);
    partitioned.Process(second.data() + 46, 105);
    if (first != second) throw std::runtime_error("Panning ramp depends on block partitioning");
    const auto balance = StereoBalance(0);
    if (std::abs(balance[0] - 1) > 0.000001f || std::abs(balance[1] - 1) > 0.000001f) {
        throw std::runtime_error("Centered balance changes channel gain");
    }
    for (int angle = -180; angle <= 180; angle += 15) {
        for (int extent = 0; extent <= 360; extent += 45) {
            const auto left = StereoProjection(static_cast<float>(angle), static_cast<float>(extent));
            const auto right = StereoProjection(static_cast<float>(-angle), static_cast<float>(extent));
            if (std::abs(left[0] - right[1]) > 0.000001f || std::abs(left[0] * left[0] + left[1] * left[1] - 1) > 0.000001f) {
                throw std::runtime_error("Spatial projection lost symmetry or power");
            }
        }
    }
    if (DistanceAttenuation(Rolloff::Linear, 6, 2, 10) != 0.5f
        || DistanceAttenuation(Rolloff::LinearSquared, 6, 2, 10) != 0.25f
        || DistanceAttenuation(Rolloff::Inverse, 20, 2, 10) != 0.2f
        || DistanceAttenuation(Rolloff::InverseTapered, 20, 2, 10) != 0) {
        throw std::runtime_error("Incorrect distance attenuation");
    }
    if (AngularExtent(ExtentMode::Automatic, 0, 1, 0, 0) != 360
        || AngularExtent(ExtentMode::Off, 0, 1, 0, 360) != 0
        || AngularExtent(ExtentMode::User, 100, 1, 2, 60) != 60) {
        throw std::runtime_error("Incorrect spatial source extent");
    }
    settings = PannerSettings{};
    settings.Mode = 2;
    settings.SpatialBlend = 1;
    settings.Listeners[0].Direction = -90;
    settings.Listeners[0].Distance = settings.Listeners[0].HorizontalDistance = 1;
    settings.ExtentControl = ExtentMode::Off;
    Panner monoWhole(settings), monoPartitioned(settings);
    std::vector<float> mono(128, 0.25f), monoFirst(256), monoSecond(256);
    settings.Listeners[0].Direction = 90;
    monoWhole.Configure(settings, 64);
    monoPartitioned.Configure(settings, 64);
    monoWhole.ProcessMono(mono.data(), monoFirst.data(), 128);
    monoPartitioned.ProcessMono(mono.data(), monoSecond.data(), 23);
    monoPartitioned.ProcessMono(mono.data() + 23, monoSecond.data() + 46, 105);
    if (monoFirst != monoSecond) throw std::runtime_error("Mono panning ramp depends on block partitioning");
    const auto monoGain = MonoPannerMatrix(settings);
    if (std::abs(monoFirst.back() - monoGain[1] * 0.25f) > 0.000001f) throw std::runtime_error("Mono panning did not reach the target direction");

    // Tiny non-zero extents whose half-width rounds away in float32 or
    // underflows when squared must fall back to point-source projection.
    for (const float direction : {0.0f, 90.0f, -135.0f, 179.9f}) {
        const auto exact = panner.Project(direction, 0.0f);
        for (const float tiny : {1e-6f, 1e-7f, 1e-25f}) {
            const auto gains = panner.Project(direction, tiny);
            float power = 0;
            for (std::size_t index = 0; index < gains.size(); ++index) {
                power += gains[index] * gains[index];
                if (std::abs(gains[index] - exact[index]) > 1e-5f) {
                    throw std::runtime_error("Tiny planar extent diverged from point projection");
                }
            }
            if (std::abs(power - 1.0f) > 1e-6f) throw std::runtime_error("Tiny planar extent lost unit power");
        }
    }

    // Multi-listener stereo projection must normalize each input channel
    // independently so adding a silent or identical listener does not drop -3 dB.
    for (const auto layout : {SpeakerMode::Mono, SpeakerMode::Stereo, SpeakerMode::Surround51}) {
        PannerSettings singleListener;
        singleListener.Mode = 2;
        singleListener.Layout = layout;
        singleListener.SpatialBlend = 1.0f;
        singleListener.Listeners = {{1.0f, 30.0f, 0.0f, 0.0f, 0.0f}};
        const auto baseline = PannerMatrix(singleListener);

        auto withSilent = singleListener;
        withSilent.Listeners.push_back({1.0f, -60.0f, 0.0f, 100.0f, 100.0f});
        const auto activePlusSilent = PannerMatrix(withSilent);

        auto doubled = singleListener;
        doubled.Listeners = {{0.5f, 30.0f, 0.0f, 0.0f, 0.0f}, {0.5f, 30.0f, 0.0f, 0.0f, 0.0f}};
        const auto twoEqual = PannerMatrix(doubled);

        for (std::size_t index = 0; index < 4; ++index) {
            if (std::abs(activePlusSilent[index] - baseline[index]) > 1e-5f
                || std::abs(twoEqual[index] - baseline[index]) > 1e-5f) {
                throw std::runtime_error("Multi-listener stereo panner changed level");
            }
        }
    }
}
