#include "OpenFmod/Studio/Parameter/Model.hpp"
#include "../Data/Writer.hpp"
#include <stdexcept>
#include "OpenFmod/Studio/Modulation/Runtime/SlewState.hpp"
#include "OpenFmod/Studio/Parameter/State.hpp"
#include "OpenFmod/Studio/Parameter/Scope.hpp"
#include "OpenFmod/Studio/Playback/Control/Nested.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <array>
void CheckParameter() {
    using namespace TestData;
    OpenFmod::Studio::SlewState slew(2, 1);
    slew.Reset(0);
    if (slew.Process(10, 1) != 2 || slew.Process(0, 1) != 1 || slew.Process(0, 4) != 0) {
        throw std::runtime_error("Incorrect directional slew speed");
    }
    OpenFmod::Studio::SlewState discrete(1, 1, nullptr, true);
    discrete.Reset(0);
    if (discrete.Process(2, 0.5) != 0 || discrete.Process(2, 0.5) != 1
        || discrete.Process(0, 0.5) != 1 || discrete.Process(0, 0.5) != 0) {
        throw std::runtime_error("Slew lost fractional progress");
    }
    OpenFmod::Studio::SlewState revert(1, 1, nullptr, true);
    revert.Reset(0);
    if (revert.Process(2, 0.5) != 0 || revert.Process(0, 0.5) != 0 || revert.Process(2, 0.5) != 0
        || revert.Process(2, 0.5) != 1) {
        throw std::runtime_error("Discrete slew kept stale fractional remainder");
    }
    OpenFmod::Studio::Mapping mapping({}, {{0, 0}, {0.5f, 2}, {1, 10}});
    OpenFmod::Studio::SlewState mapped(0.5f, 1, &mapping);
    mapped.Reset(0);
    if (mapped.Process(10, 1) != 2 || mapped.Process(10, 1) != 10) {
        throw std::runtime_error("Slew ignored property mapping");
    }
    std::string bytes(16, '\0');
    Append(bytes, 4, 4);
    Append(bytes, 0, 4);
    Append(bytes, 4, 2);
    bytes += "wind";
    for (float value : {0.f, 10.f, 2.f, 0.f, 3.f, 1.f}) AppendFloat(bytes, value);
    Append(bytes, 0, 2);
    OpenFmod::Bank::Chunk chunk{"LIST", "PARM", 0, bytes.size(), {
        {"PRMB", {}, 0, bytes.size(), {}}, {"LIST", "PRPS", 0, 0, {}}}};
    const auto model = OpenFmod::Studio::ReadParameter(bytes, chunk, 142);
    if (model.Name != "wind" || model.Default != 2 || model.SeekSpeed != 3 || model.DescendingSeekSpeed != 1) {
        throw std::runtime_error("Incorrect parameter model");
    }
    auto owned = std::make_shared<OpenFmod::Studio::Parameter>(model);
    OpenFmod::Studio::ParameterState state(owned, model.Default);
    state.SetValue(20);
    state.Advance(1);
    if (state.GetTarget() != 10 || state.GetValue() != 5) throw std::runtime_error("Incorrect parameter ascent");
    state.SetValue(-10);
    state.Advance(1);
    if (state.GetTarget() != 0 || state.GetValue() != 4) throw std::runtime_error("Incorrect parameter descent");
    OpenFmod::Studio::Project project;
    project.Parameters.emplace(model.Id, model);
    OpenFmod::Studio::ParameterLayout layout;
    layout.Id.fill(7);
    layout.ParameterId = model.Id;
    project.ParameterLayouts.emplace(layout.Id, layout);
    OpenFmod::Studio::Library library;
    library.Load(std::move(project));
    OpenFmod::Studio::ParameterScope globals(library);
    OpenFmod::Studio::Event event;
    event.ParameterLayouts = {layout.Id};
    OpenFmod::Studio::ParameterScope scope(library, event, globals);
    // A start and a value in one update: the value applies at once.
    scope.Begin();
    scope.Advance(0);
    scope.SetValue(model.Id, 10);
    if (scope.GetValue(model.Id) != 10) throw std::runtime_error("A value of the first update took its seek speed");
    scope.Advance(1);
    scope.SetValue(model.Id, 0);
    if (scope.GetValue(model.Id) != 10) throw std::runtime_error("A later value ignored its seek speed");
    scope.Advance(1);
    if (scope.GetValue(model.Id) != 9) throw std::runtime_error("Incorrect seek after the first update");
    // Values set before Begin() (including pre-Start and NestedPlayback overrides)
    // snap immediately on start while post-start updates continue to slew.
    OpenFmod::Studio::ParameterScope preStart(library, event, globals);
    preStart.SetValue(model.Id, 10);
    preStart.Begin();
    if (preStart.GetValue(model.Id) != 10) throw std::runtime_error("Pre-start parameter value slewed from default");
    preStart.Advance(1);
    preStart.SetValue(model.Id, 0);
    if (preStart.GetValue(model.Id) != 10) throw std::runtime_error("Post-start parameter ignored seek speed");
    preStart.Advance(1);
    if (preStart.GetValue(model.Id) != 9) throw std::runtime_error("Incorrect post-start parameter seek");
    preStart.SetValue(model.Id, 4);
    preStart.Begin();
    if (preStart.GetValue(model.Id) != 4) throw std::runtime_error("Restarted parameter did not snap to target");
    {
        OpenFmod::Studio::Project runtimeProject;
        runtimeProject.Id = {1};
        auto localParam = model;
        localParam.Id = {10};
        localParam.Name = "local";
        localParam.Default = 2;
        localParam.SeekSpeed = 2;
        localParam.DescendingSeekSpeed = 2;
        localParam.Flags = 4;
        runtimeProject.Parameters.emplace(localParam.Id, localParam);
        OpenFmod::Studio::ParameterLayout localLayout;
        localLayout.Id = {11};
        localLayout.ParameterId = localParam.Id;
        runtimeProject.ParameterLayouts.emplace(localLayout.Id, localLayout);
        const OpenFmod::Bank::Guid childId{12};
        auto& childEvent = runtimeProject.Events[childId];
        childEvent.Definition.Id = childId;
        childEvent.Definition.MaximumInstances = 4;
        childEvent.Definition.Flags = 3;
        childEvent.Definition.ParameterLayouts = {localLayout.Id};
        const OpenFmod::Bank::Guid nestedId{13};
        auto& nestedInstrument = runtimeProject.Instruments[nestedId];
        nestedInstrument.Definition.Id = nestedId;
        nestedInstrument.Definition.Source = OpenFmod::Studio::EventInstrument{
            childId, 100.f, {{1000, localParam.Id, 9.f}}};
        nestedInstrument.Settings.Properties = {{0, 0.f}, {1, 0.f}};
        OpenFmod::Studio::System system(1024);
        system.LoadBank(runtimeProject);
        auto direct = system.CreateInstance(childId);
        direct->SetParameter(localParam.Id, 8);
        direct->Start();
        if (direct->GetDetails().Parameters.GetValue(localParam.Id) != 8) {
            throw std::runtime_error("Pre-Start EventInstance SetParameter slewed from default");
        }
        std::array<float, 128> silence{};
        system.Render(silence.data(), 64);
        direct->SetParameter(localParam.Id, 0);
        if (direct->GetDetails().Parameters.GetValue(localParam.Id) != 8) {
            throw std::runtime_error("Post-Start EventInstance SetParameter ignored seek speed");
        }
        system.Render(silence.data(), 64);
        if (direct->GetDetails().Parameters.GetValue(localParam.Id) != 7.875f) {
            throw std::runtime_error("Post-Start EventInstance SetParameter did not slew");
        }
        direct->Stop(true);
        OpenFmod::Studio::Library nestedLibrary;
        nestedLibrary.Load(runtimeProject);
        const OpenFmod::Studio::AutomationBindings emptyBindings(nestedLibrary, OpenFmod::Studio::Event{});
        std::shared_ptr<OpenFmod::Studio::EventInstance> childInstance;
        OpenFmod::Studio::NestedPlayback nested(nestedLibrary, nestedId, emptyBindings, {},
            [&](const OpenFmod::Bank::Guid& id) {
                childInstance = system.CreateInstance(id);
                return childInstance;
            });
        nested.Start({}, {});
        if (childInstance->GetDetails().Parameters.GetValue(localParam.Id) != 9) {
            throw std::runtime_error("NestedPlayback override slewed from child default");
        }
        system.Render(silence.data(), 64);
        childInstance->SetParameter(localParam.Id, 1);
        if (childInstance->GetDetails().Parameters.GetValue(localParam.Id) != 9) {
            throw std::runtime_error("NestedPlayback child ignored seek speed after start");
        }
        nested.Stop(true, 62.5);
    }
    auto zeroSpeed = std::make_shared<OpenFmod::Studio::Parameter>(model);
    zeroSpeed->Flags = 0;
    zeroSpeed->SeekSpeed = 0;
    OpenFmod::Studio::ParameterState immediateState(zeroSpeed, 0);
    immediateState.SetValue(5);
    if (immediateState.GetValue() != 5) throw std::runtime_error("Zero-seek-speed parameter stayed stale");
    auto asymmetric = std::make_shared<OpenFmod::Studio::Parameter>(model);
    asymmetric->Flags = 4;
    asymmetric->SeekSpeed = 0;
    asymmetric->DescendingSeekSpeed = 2;
    OpenFmod::Studio::ParameterState asymmetricState(asymmetric, 0);
    asymmetricState.SetValue(6);
    if (asymmetricState.GetValue() != 6) throw std::runtime_error("Zero ascending seek speed stayed stale");
    asymmetricState.SetValue(0);
    if (asymmetricState.GetValue() != 6) throw std::runtime_error("Nonzero descending seek speed applied immediately");
    asymmetricState.Advance(1);
    if (asymmetricState.GetValue() != 4) throw std::runtime_error("Incorrect asymmetric descending seek");
    owned = std::make_shared<OpenFmod::Studio::Parameter>(model);
    owned->Flags = 8;
    OpenFmod::Studio::ParameterState stepped(owned, 0);
    stepped.SetValue(4.9f, true);
    if (stepped.GetValue() != 4) throw std::runtime_error("Discrete parameter did not round down");
    try { OpenFmod::Studio::ReadParameter(bytes, chunk, 143); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Parameter version mismatch accepted");
}
