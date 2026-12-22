#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <array>
#include <cstring>
#include <future>
#include <limits>
#include <stdexcept>
#include <string>

using namespace OpenFmod;
namespace {

static void require(bool value) {
    if (!value) throw std::runtime_error("Incorrect spatial update");
}

template<class Action>
static void reject(Action action) {
    try {
        action();
    } catch (const FormatError&) {
        return;
    }
    throw std::runtime_error("Invalid spatial input accepted");
}

static std::string attributes(float distance, float padding = 0) {
    // One active listener in FMOD_DSP_PARAMETER_3DATTRIBUTES_MULTI.
    std::string data(468, '\0');
    data[0] = 1;
    std::memcpy(data.data() + 4, &distance, sizeof(distance));
    std::memcpy(data.data() + 52, &padding, sizeof(padding));
    return data;
}

static void exercise(const Studio::Effect& model, float distance) {
    Studio::EffectProcessor processor(model, 48000);
    auto point = attributes(distance);
    processor.SetParameter(10, point);
    point.clear();  // The caller can immediately reuse its storage.
    const float gain = processor.PannerGain();
    require(gain == (distance >= 20.f ? 0.f : 1.f));
    // Failed configuration cannot poison the next comparison or update.
    for (int i = 0; i < 2; ++i) {
        reject([&] { processor.SetParameter(10, std::string("short")); });
        reject([&] { processor.SetParameter(10, attributes(100, std::numeric_limits<float>::infinity())); });
        reject([&] { processor.SetParameter(17, 2.f); });
    }
    require(processor.PannerGain() == gain);
    processor.SetParameter(17, .5f);
    require(processor.PannerGain() == .5f + .5f * gain);
    processor.SetParameter(17, 1.f);
    processor.SetParameter(10, attributes(0));
    require(processor.PannerGain() == 1.f);
}

}
void CheckPannerUpdates() {
    Studio::Effect effect;
    effect.Type = 27;
    effect.Parameters = {2, 0.f, 0.f, 360.f, 0.f, -80.f, 1, 60.f, 0.f, 4095,
        std::string{}, 0, 1.f, 20.f, 0, 0.f, 0.f, 1.f, 0, std::string{},
        static_cast<int>(Audio::SpeakerMode::Stereo), 0.f, std::string{}, false};
    auto other = std::async(std::launch::async, [&] { exercise(effect, 20.f); });
    exercise(effect, .5f);
    other.get();
    require(std::get<std::string>(effect.Parameters[10]).empty());

    auto nearPoint = Studio::PannerConfiguration(effect.Parameters);
    auto farPoint = nearPoint;
    farPoint.Listeners[0].Distance = farPoint.MaximumDistance;
    auto audible = [](const auto& settings) {
        return Audio::PannerMatrix(settings) != std::array<float, 4>{}
            && Audio::MonoPannerMatrix(settings) != std::array<float, 2>{};
    };
    require(audible(nearPoint));
    require(Audio::PannerMatrix(farPoint) == std::array<float, 4>{});
    require(Audio::MonoPannerMatrix(farPoint) == std::array<float, 2>{});
    auto inverse = farPoint;
    inverse.Attenuation = Audio::Rolloff::Inverse;
    require(audible(inverse));
    auto mixed = farPoint;
    mixed.Listeners.push_back(nearPoint.Listeners.front());
    require(audible(mixed));
    auto invalid = farPoint;
    invalid.ExtentControl = static_cast<Audio::ExtentMode>(-1);
    reject([&] { Audio::PannerMatrix(invalid); });

    // A silent destination must still ramp and recover like an explicitly
    // muted speaker matrix. Check both source widths at every sample.
    Audio::Panner actual(nearPoint), control(nearPoint);
    auto muted = nearPoint;
    muted.EnabledSpeakers = 0;
    for (bool far : {true, false}) {
        actual.Configure(far ? farPoint : nearPoint);
        control.Configure(far ? muted : nearPoint);
        for (int i = 0; i <= 64; ++i) {
            std::array<float, 2> a{1, 1}, b{1, 1};
            actual.Process(a.data(), 1);
            control.Process(b.data(), 1);
            require(a == b);
            const float mono = 1;
            actual.ProcessMono(&mono, a.data(), 1);
            control.ProcessMono(&mono, b.data(), 1);
            require(a == b);
        }
    }
}
