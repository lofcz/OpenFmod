#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include "OpenFmod/Studio/Bus/Graph.hpp"
#include <cstring>
#include <limits>
#include <stdexcept>
void CheckPropertySet() {
    using namespace OpenFmod::Studio;
    auto require = [](bool ok) {
        if (!ok) throw std::runtime_error("Incorrect property automation state");
    };
    auto reject = [](auto action) {
        try {
            action();
        } catch (const OpenFmod::FormatError&) {
            return;
        }
        throw std::runtime_error("Expected property validation failure");
    };

    Library library;
    Project project{};
    project.Id = {1};
    const OpenFmod::Bank::Guid id{2};
    auto& mod = project.Modulators[id].Definition;
    mod.Id = id;
    Envelope envelope{};
    envelope.Peak = envelope.Sustain = 2;
    envelope.AttackMilliseconds = 10;
    envelope.ReleaseMilliseconds = 5;
    mod.Parameters = envelope;
    library.Load(project);
    const AutomationBindings bindings(library, Event{});
    Property plain{}, moving{};
    plain.Id = 1;
    moving.Id = 1044;
    moving.Modulators = {id};
    PropertySet props(library, {{0, 1}, {1, 2}, {7, 3}, {1044, 4}},
                      {{1, plain}, {1044, moving}}, bindings, {});
    require(props.ConsumeChange() && !props.ConsumeChange());
    require(!props.UpdateChanged({}, 0) && !props.ConsumeChange());
    props.SetBase(7, 40);
    props.SetBase(1, 9);
    require(props.Get(7) == 3 && props.Get(1) == 2);
    require(props.UpdateChanged({}, 0) && !props.UpdateChanged({}, 0));
    require(props.ConsumeChange() && !props.ConsumeChange());
    require(props.Get(0) == 1 && props.Get(7) == 40 && props.Get(1) == 9);
    require(props.UpdateChanged({}, 10) && props.Get(1044) == 6);
    props.SetBase(1044, 5);
    require(props.UpdateChanged({}, 10) && props.Get(1044) == 7);
    reject([&] { props.Get(2); });
    reject([&] { props.SetBase(1045, 0); });
    reject([&] { props.SetBase(7, std::numeric_limits<float>::infinity()); });
    reject([&] { props.ProcessMeter(7, id, 0, 0, 10); });
    reject([&] { PropertySet invalid(library, {{0, 1}}, {{0, moving}}, bindings, {}); });

    // An existing voice keeps its own envelope when the bank is replaced.
    library.Unload(project.Id);
    envelope.Sustain = 4;
    mod.Parameters = envelope;
    library.Load(project);
    PropertySet next(library, {{1044, 5}}, {{1044, moving}}, bindings, {});
    require(next.UpdateChanged({}, 10) && next.Get(1044) == 9);
    require(!props.UpdateChanged({}, 10) && props.Get(1044) == 7);
    props.Release(10);
    require(!props.IsFinished(14) && props.IsFinished(15));
    require(props.UpdateChanged({}, 15) && props.Get(1044) == 5);
    require(!next.IsFinished(15) && !next.UpdateChanged({}, 15));

    // A failed snapshot has already changed the layer set. Even though
    // automation is steady, the next render must retry the rejected bus.
    Project mix{};
    mix.Id={3};
    const OpenFmod::Bank::Guid busId{4}, effectId{5};
    auto& bus=mix.Buses[busId];
    bus.Id=busId;
    bus.ChannelLayout=static_cast<unsigned>(OpenFmod::Audio::SpeakerMode::Stereo);
    bus.PreEffects.push_back({effectId});
    auto& effect=mix.Effects[effectId];
    effect.Id=effectId;
    effect.Type=7; // Fader
    effect.Parameters={0.f,0.f};
    effect.Properties[1000].Id=1000;
    library.Load(mix);
    BusGraph graph(library,48000);
    graph.Resolve(busId);
    float stereo[2]{};
    graph.Render(stereo,1);
    graph.Render(stereo,1);
    reject([&] { graph.SetSnapshots({{effectId,1002,{}}}); });
    reject([&] { graph.Render(stereo,1); });
    graph.SetSnapshots({});
    graph.Render(stereo,1);

    // TransitionBlend must bypass the steady-state cache and not poison subsequent unblended reads.
    {
        Project blended{};
        blended.Id = {6};
        const OpenFmod::Bank::Guid timelineId{7}, curveId{8}, controllerId{9};
        blended.Curves.emplace(curveId, Curve(curveId, {}, {{0, 0, 0, Interpolation::Exponential}, {100, 10, 0, Interpolation::Exponential}}));
        blended.Controllers[controllerId] = {controllerId, timelineId, curveId, 1};
        auto& timeline = blended.Timelines[timelineId];
        timeline.Definition.Id = timelineId;
        timeline.Controllers = {controllerId};
        Library blendLibrary;
        blendLibrary.Load(blended);
        Event blendEvent{};
        blendEvent.Timeline = timelineId;
        const AutomationBindings blendBindings(blendLibrary, blendEvent);
        Property curved{};
        curved.Id = 1;
        curved.Resolution = 5;
        curved.Curves = {controllerId};
        PropertySet blendProps(blendLibrary, {{1, 0}}, {{1, curved}}, blendBindings, {});
        AutomationInput input{};
        input.Tick = 20;
        input.Revision = 1;
        require(blendProps.UpdateChanged(input, 0) && blendProps.Get(1) == 2);
        require(!blendProps.UpdateChanged(input, 0));
        input.Blend = {TransitionBlend::FromCurrent, 8, 0.5f, 80};
        require(blendProps.UpdateChanged(input, 0) && blendProps.Get(1) == 5);
        input.Blend = {TransitionBlend::FromCurrent, 10, 0.5f, 80};
        require(blendProps.UpdateChanged(input, 0) && blendProps.Get(1) == 6);
        input.Blend = {};
        require(blendProps.UpdateChanged(input, 0) && blendProps.Get(1) == 2);
        require(!blendProps.UpdateChanged(input, 0));
    }

    // A failed UpdateChanged must not commit the cache key before throwing.
    {
        Project failing{};
        failing.Id = {10};
        const OpenFmod::Bank::Guid paramId{11}, layoutId{12}, curveId{13}, controllerId{14};
        auto& param = failing.Parameters[paramId];
        param.Id = paramId;
        param.Maximum = 10;
        std::uint32_t maxBits = 0;
        const float maxVal = 10.f;
        std::memcpy(&maxBits, &maxVal, sizeof(maxBits));
        failing.Curves.emplace(curveId, Curve(curveId, paramId, {{0, 0, 0, Interpolation::Exponential}, {maxBits, 10, 0, Interpolation::Exponential}}));
        failing.Controllers[controllerId] = {controllerId, layoutId, curveId, 1};
        auto& layout = failing.ParameterLayouts[layoutId];
        layout.Id = layoutId;
        layout.ParameterId = paramId;
        layout.Controllers = {controllerId};
        Library failLibrary;
        failLibrary.Load(failing);
        Event failEvent{};
        failEvent.ParameterLayouts = {layoutId};
        const AutomationBindings failBindings(failLibrary, failEvent);
        Property paramProp{};
        paramProp.Id = 1;
        paramProp.Resolution = 5;
        paramProp.Curves = {controllerId};
        PropertySet failProps(failLibrary, {{1, 0}}, {{1, paramProp}}, failBindings, {});
        AutomationInput bad{};
        bad.Revision = 1;
        reject([&] { failProps.UpdateChanged(bad, 0); });
        reject([&] { failProps.UpdateChanged(bad, 0); });
        AutomationInput good{};
        good.Revision = 1;
        good.Parameters = [](const auto&) { return 5.f; };
        require(failProps.UpdateChanged(good, 0) && failProps.Get(1) == 5);
    }
}
