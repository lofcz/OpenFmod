#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Event/Model.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "../Data/Bank.hpp"
#include "../Data/Writer.hpp"
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <future>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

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

static std::string multiAttributes(const std::vector<std::pair<float, float>>& listeners) {
    // Active listeners (distance, weight) in FMOD_DSP_PARAMETER_3DATTRIBUTES_MULTI.
    std::string data(468, '\0');
    const std::uint32_t count = static_cast<std::uint32_t>(listeners.size());
    std::memcpy(data.data(), &count, sizeof(count));
    for (std::size_t i = 0; i < listeners.size(); ++i) {
        const float distance = listeners[i].first;
        const float weight = listeners[i].second;
        std::memcpy(data.data() + 4 + i * 48, &distance, sizeof(distance));
        std::memcpy(data.data() + 388 + i * 4, &weight, sizeof(weight));
    }
    return data;
}

static std::string attributesXYZ(float x, float y, float z, float weight = 1.f) {
    std::string data(468, '\0');
    data[0] = 1;
    std::memcpy(data.data() + 4, &x, sizeof(x));
    std::memcpy(data.data() + 8, &y, sizeof(y));
    std::memcpy(data.data() + 12, &z, sizeof(z));
    std::memcpy(data.data() + 388, &weight, sizeof(weight));
    return data;
}

static std::string twoFloats(float first, float second) {
    std::string data;
    TestData::AppendFloat(data, first);
    TestData::AppendFloat(data, second);
    return data;
}

static std::uint32_t floatBits(float value) {
    std::uint32_t bits{};
    std::memcpy(&bits, &value, sizeof(bits));
    return bits;
}

static std::string testIdentity(unsigned char value) {
    std::string bytes(16, '\0');
    bytes[0] = static_cast<char>(value);
    return bytes;
}

static std::string testCollection(const std::string& name, const std::string& bytes, unsigned size = 1) {
    std::string count;
    TestData::Append(count, size, 4);
    return TestData::Chunk("LIST", name + TestData::Chunk("LCNT", count) + bytes);
}

static std::string legacyPannerBank(std::uint32_t version, float minimum, float maximum) {
    const auto noProps = testCollection("PRPS", {}, 0);
    const auto appendInt = [](std::string& out, std::uint32_t value) {
        TestData::Append(out, 1, 4);
        TestData::Append(out, value, 4);
    };
    const auto appendReal = [](std::string& out, float value) {
        TestData::Append(out, 0, 4);
        TestData::AppendFloat(out, value);
    };
    const auto appendData = [](std::string& out) {
        TestData::Append(out, 3, 4);
        TestData::Append(out, 0, 2);
    };

    auto header = testIdentity(3);
    TestData::Append(header, 27, 4);
    TestData::Append(header, 0, 1);
    std::string values;
    TestData::Append(values, 22, 4);
    appendInt(values, 0);
    for (int index = 1; index < 6; ++index) appendReal(values, 0.f);
    appendInt(values, 0);
    appendReal(values, 60.f);
    appendReal(values, 0.f);
    appendInt(values, 0xfff);
    appendData(values);
    appendInt(values, 0);
    appendReal(values, minimum);
    appendReal(values, maximum);
    appendInt(values, 0);
    for (int index = 15; index < 18; ++index) appendReal(values, 0.f);
    appendInt(values, 0);
    appendData(values);
    appendInt(values, 0);
    appendReal(values, 0.f);
    TestData::Append(values, 0, 1);
    const auto pannerChunk = TestData::Chunk("LIST", "BEFF" + TestData::Chunk("BEFB", header)
        + TestData::Chunk("PMEF", values) + noProps);

    std::string evBytes = testIdentity(4) + std::string(48, '\0') + testIdentity(1);
    TestData::Append(evBytes, 1, 4);
    TestData::Append(evBytes, 128, 4);
    TestData::Append(evBytes, 0, 1);
    TestData::Append(evBytes, 0, 4);
    for (int index = 0; index < 3; ++index) TestData::Append(evBytes, 0, 2);
    TestData::AppendFloat(evBytes, 0.f);
    TestData::Append(evBytes, 0, 4);
    TestData::AppendFloat(evBytes, 0.f);
    TestData::Append(evBytes, 0, 4);
    for (int index = 0; index < 3; ++index) TestData::Append(evBytes, 0, 2);
    const auto evChunk = TestData::Chunk("LIST", "EVNT" + TestData::Chunk("EVTB", evBytes) + noProps);

    std::string format;
    TestData::Append(format, version, 4);
    auto project = std::string("PROJ") + TestData::Chunk("BNKI", testIdentity(5))
        + TestData::Chunk("SNDH", {}) + TestData::Chunk("STDT", {}) + TestData::Chunk("LIST", "WAVS");
    project += testCollection("MBSS", TestData::Bus(1, 0, "MB", {3}, true));
    project += testCollection("EVTS", evChunk);
    project += testCollection("BEFX", pannerChunk);
    return TestData::Chunk("RIFF", "FEV " + TestData::Chunk("FMT ", format) + TestData::Chunk("LIST", project));
}

static std::string eventWithNumericProperty(float propValue) {
    std::string bytes(80, '\0');
    TestData::Append(bytes, 1, 4);
    TestData::Append(bytes, 128, 4);
    TestData::Append(bytes, 0, 1);
    TestData::Append(bytes, 0, 4);
    TestData::Append(bytes, 0, 2);
    TestData::Append(bytes, 2, 2);
    TestData::Append(bytes, 10, 2);
    TestData::Append(bytes, 4, 2);
    bytes += "prop";
    TestData::AppendFloat(bytes, propValue);
    TestData::Append(bytes, 0, 2);
    TestData::AppendFloat(bytes, 0.f);
    TestData::Append(bytes, 0, 4);
    TestData::AppendFloat(bytes, 0.f);
    TestData::Append(bytes, 0, 4);
    TestData::Append(bytes, 0, 2);
    TestData::Append(bytes, 0, 2);
    TestData::Append(bytes, 0, 2);
    TestData::AppendFloat(bytes, 1.f);
    TestData::AppendFloat(bytes, 20.f);
    return bytes;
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

    // Constructor must initialize pannerGain from the initial spatial parameters.
    {
        auto initialFar = effect;
        initialFar.Parameters[10] = attributes(20.f);
        Studio::EffectProcessor constructed(initialFar, 48000);
        require(constructed.PannerGain() == 0.f);
    }

    // PannerGain must aggregate attenuation across all active listeners.
    {
        Studio::EffectProcessor multi(effect, 48000);
        multi.SetParameter(10, multiAttributes({{20.f, 1.f}, {0.f, 1.f}}));
        require(multi.PannerGain() == 1.f);
        multi.SetParameter(10, multiAttributes({{0.f, 0.5f}, {20.f, 0.5f}}));
        require(std::abs(multi.PannerGain() - 0.5f) < 1e-6f);
    }

    // SetPannerBlend must not commit invalid values, must allow updating an
    // existing override, and must keep overriding subsequent SetParameter(17).
    {
        auto farEffect = effect;
        farEffect.Parameters[10] = attributes(20.f);
        Studio::EffectProcessor blended(farEffect, 48000);
        require(blended.PannerGain() == 0.f);
        reject([&] { blended.SetPannerBlend(2.f); });
        // Failed SetPannerBlend must not poison later SetParameter(17) calls.
        blended.SetParameter(17, 0.25f);
        require(std::abs(blended.PannerGain() - 0.75f) < 1e-6f);
        blended.SetPannerBlend(0.f);
        require(blended.PannerGain() == 1.f);
        blended.SetParameter(17, 1.f);
        require(blended.PannerGain() == 1.f);
        blended.SetPannerBlend(0.5f);
        require(std::abs(blended.PannerGain() - 0.5f) < 1e-6f);
        reject([&] { blended.SetPannerBlend(-0.5f); });
        require(std::abs(blended.PannerGain() - 0.5f) < 1e-6f);
        blended.SetParameter(17, 1.f);
        require(std::abs(blended.PannerGain() - 0.5f) < 1e-6f);
    }

    // SetEventMaximumDistance updates Spatializer panner maximum distance when
    // overrideRange is false (both with empty and authored range blob), keeps
    // overriding snapshot/bus refreshes, rejects invalid values cleanly, and
    // preserves authored DSP ranges when overrideRange is true.
    {
        auto linearEffect = effect;
        linearEffect.Parameters[10] = attributes(20.f);
        linearEffect.Parameters[11] = std::int32_t{1}; // Rolloff::Linear
        linearEffect.Parameters[23] = false;
        Studio::EffectProcessor proc(linearEffect, 48000);
        require(proc.PannerGain() == 0.f);
        proc.SetEventMaximumDistance(40.f);
        require(std::abs(proc.PannerGain() - (20.f / 39.f)) < 1e-5f);
        proc.SetParameter(13, 20.f);
        require(std::abs(proc.PannerGain() - (20.f / 39.f)) < 1e-5f);
        reject([&] { proc.SetEventMaximumDistance(-5.f); });
        reject([&] { proc.SetEventMaximumDistance(std::numeric_limits<float>::quiet_NaN()); });
        reject([&] { proc.SetEventMaximumDistance(std::numeric_limits<float>::infinity()); });
        require(std::abs(proc.PannerGain() - (20.f / 39.f)) < 1e-5f);

        auto withRange = linearEffect;
        withRange.Parameters[22] = twoFloats(1.f, 20.f);
        Studio::EffectProcessor ranged(withRange, 48000);
        require(ranged.PannerGain() == 0.f);
        ranged.SetEventMaximumDistance(40.f);
        require(std::abs(ranged.PannerGain() - (20.f / 39.f)) < 1e-5f);
        reject([&] { ranged.SetEventMaximumDistance(-1.f); });
        require(std::abs(ranged.PannerGain() - (20.f / 39.f)) < 1e-5f);

        auto overridden = withRange;
        overridden.Parameters[23] = true;
        Studio::EffectProcessor locked(overridden, 48000);
        require(locked.PannerGain() == 0.f);
        locked.SetEventMaximumDistance(40.f);
        require(locked.PannerGain() == 0.f);

        Studio::Effect compressor;
        compressor.Type = 18;
        compressor.Parameters = {0.f, 2.5f, 20.f, 200.f, 0.f, std::string{}, true};
        Studio::EffectProcessor nonPanner(compressor, 48000);
        nonPanner.SetEventMaximumDistance(40.f);
    }

    // Automated Event MaximumDistance (Property 31) must propagate to event
    // Spatializer panners with overrideRange == false while preserving panners
    // with overrideRange == true across bus mix updates.
    {
        Studio::Project project{};
        project.Id = {1};
        const Bank::Guid masterBus{2}, evBus{3}, pannerFollow{4}, pannerOverride{5};
        const Bank::Guid paramId{6}, layoutId{7}, curveId{8}, ctrlId{9}, eventId{10};

        auto& root = project.Buses[masterBus];
        root.Id = masterBus;
        root.Kind = Studio::BusKind::Master;
        root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

        auto& bus = project.Buses[evBus];
        bus.Id = evBus;
        bus.Kind = Studio::BusKind::Group;
        bus.Routing.Bus = masterBus;
        bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        bus.PreEffects.push_back({pannerFollow, 0});
        bus.PreEffects.push_back({pannerOverride, 0});

        Studio::Effect follow = effect;
        follow.Id = pannerFollow;
        follow.Parameters[10] = attributes(20.f);
        follow.Parameters[11] = std::int32_t{1}; // Rolloff::Linear
        follow.Parameters[22] = twoFloats(1.f, 20.f);
        follow.Parameters[23] = false;
        project.Effects.emplace(pannerFollow, follow);

        Studio::Effect authored = follow;
        authored.Id = pannerOverride;
        authored.Parameters[23] = true;
        project.Effects.emplace(pannerOverride, authored);

        Studio::Parameter param{};
        param.Id = paramId;
        param.Name = "max_dist";
        param.Minimum = 0.f;
        param.Maximum = 1.f;
        param.Default = 0.f;
        project.Parameters.emplace(paramId, param);

        project.Curves.emplace(curveId, Studio::Curve(curveId, paramId, {
            {floatBits(0.f), 20.f, 0.f, Studio::Interpolation::Exponential},
            {floatBits(1.f), 40.f, 0.f, Studio::Interpolation::Exponential}
        }));
        project.Controllers.emplace(ctrlId, Studio::Controller{ctrlId, eventId, curveId, 31});

        Studio::ParameterLayout layout{};
        layout.Id = layoutId;
        layout.ParameterId = paramId;
        layout.Controllers = {ctrlId};
        project.ParameterLayouts.emplace(layoutId, layout);

        auto& evModel = project.Events[eventId];
        auto& def = evModel.Definition;
        def.Id = eventId;
        def.InputBus = masterBus;
        def.MasterBus = evBus;
        def.MaximumInstances = 4;
        def.Flags = 0x1802;
        def.ParameterLayouts = {layoutId};
        def.MinimumDistance = 1.f;
        def.MaximumDistance = 20.f;
        Studio::Property maxProp{};
        maxProp.Id = 31;
        maxProp.Resolution = 5;
        maxProp.Curves = {ctrlId};
        evModel.Properties.emplace(31, maxProp);

        Studio::System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        auto instance = sys.CreateInstance(eventId);
        instance->Start();
        const auto panners = sys.GetContext().Buses.GetPanners(instance->GetDetails().Routing->Scope);
        require(panners.size() == 2);
        require(panners[0]->PannerGain() == 0.f);
        require(panners[1]->PannerGain() == 0.f);

        instance->SetParameter(paramId, 1.f);
        std::vector<float> audio(2 * 10);
        sys.Render(audio.data(), 10);
        require(std::abs(instance->GetDetails().MaximumDistance - 40.f) < 1e-5f);
        require(std::abs(panners[0]->PannerGain() - (20.f / 39.f)) < 1e-5f);
        require(panners[1]->PannerGain() == 0.f);

        // Bus level / snapshot refresh must not clobber automated max distance.
        sys.GetContext().Buses.SetLevels(evBus, -6.f, 0.f, instance->GetDetails().Routing->Scope);
        require(std::abs(panners[0]->PannerGain() - (20.f / 39.f)) < 1e-5f);
        require(panners[1]->PannerGain() == 0.f);
    }

    // PannerConfiguration validation: reject NaN/Inf/negative listener weights
    // (including inactive padding slots), use std::hypot on huge finite
    // coordinates without overflow, and validate overall-gain float finiteness.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const float badWeight : {-0.1f, nan, inf, -inf}) {
            auto badActive = effect.Parameters;
            badActive[10] = attributesXYZ(1.f, 0.f, 0.f, badWeight);
            reject([&] { static_cast<void>(Studio::PannerConfiguration(badActive)); });

            auto badPadding = effect.Parameters;
            auto data = attributesXYZ(1.f, 0.f, 0.f, 1.f);
            std::memcpy(data.data() + 392, &badWeight, sizeof(badWeight)); // slot 1 (inactive)
            badPadding[10] = data;
            reject([&] { static_cast<void>(Studio::PannerConfiguration(badPadding)); });
        }

        auto hugeCoords = effect.Parameters;
        hugeCoords[10] = attributesXYZ(1e30f, 1e30f, 1e30f, 1.f);
        const auto hugeSettings = Studio::PannerConfiguration(hugeCoords);
        require(!hugeSettings.Listeners.empty());
        require(std::isfinite(hugeSettings.Listeners[0].HorizontalDistance) && std::isfinite(hugeSettings.Listeners[0].Distance));
        require(std::abs(hugeSettings.Listeners[0].HorizontalDistance - std::hypot(1e30f, 1e30f)) / 1e30f < 1e-5f);
        require(std::abs(hugeSettings.Listeners[0].Distance - std::hypot(1e30f, 1e30f, 1e30f)) / 1e30f < 1e-5f);

        auto overflowCoords = effect.Parameters;
        overflowCoords[10] = attributesXYZ(3e38f, 3e38f, 3e38f, 1.f);
        reject([&] { static_cast<void>(Studio::PannerConfiguration(overflowCoords)); });

        auto validGain = effect.Parameters;
        validGain[19] = twoFloats(1.f, 0.5f);
        static_cast<void>(Studio::PannerConfiguration(validGain));

        for (const float bad : {nan, inf, -inf}) {
            auto badLinear = effect.Parameters;
            badLinear[19] = twoFloats(bad, 0.f);
            reject([&] { static_cast<void>(Studio::PannerConfiguration(badLinear)); });

            auto badAdditive = effect.Parameters;
            badAdditive[19] = twoFloats(1.f, bad);
            reject([&] { static_cast<void>(Studio::PannerConfiguration(badAdditive)); });
        }
    }

    // ReadEvent must reject NaN/Inf numeric event properties.
    {
        const auto valid = Studio::ReadEvent(eventWithNumericProperty(12.5f));
        require(valid.NumericProperties.at("prop") == 12.5f);
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const float bad : {nan, inf, -inf}) {
            reject([&] { static_cast<void>(Studio::ReadEvent(eventWithNumericProperty(bad))); });
        }
    }

    // FEV 134/135 legacy panner distance copy must validate finiteness,
    // non-negativity, and MaximumDistance >= MinimumDistance.
    {
        const float nan = std::numeric_limits<float>::quiet_NaN();
        const float inf = std::numeric_limits<float>::infinity();
        for (const std::uint32_t version : {134u, 135u}) {
            const auto ok = Studio::ReadProject(legacyPannerBank(version, 7.f, 8.f));
            const auto& ev = ok.Events.at({4}).Definition;
            require(ev.MinimumDistance == 7.f && ev.MaximumDistance == 8.f);

            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, nan, 8.f))); });
            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, 1.f, nan))); });
            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, inf, 8.f))); });
            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, 1.f, inf))); });
            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, -1.f, 8.f))); });
            reject([&] { static_cast<void>(Studio::ReadProject(legacyPannerBank(version, 10.f, 5.f))); });
        }
    }
}
