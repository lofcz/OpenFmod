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
    // Discrete parameter with nonzero ascending seek speed and zero descending seek speed
    // must clear fractional ascending remainder immediately when targeting the current value.
    {
        auto discreteDescSnap = std::make_shared<OpenFmod::Studio::Parameter>(model);
        discreteDescSnap->Flags = 4 | 8;
        discreteDescSnap->SeekSpeed = 1;
        discreteDescSnap->DescendingSeekSpeed = 0;
        OpenFmod::Studio::ParameterState descState(discreteDescSnap, 0);
        descState.SetValue(2);
        descState.Advance(0.5);
        if (descState.GetValue() != 0) throw std::runtime_error("Discrete parameter stepped early");
        descState.SetValue(0);
        descState.SetValue(2);
        descState.Advance(0.5);
        if (descState.GetValue() != 0) throw std::runtime_error("Discrete descending zero seek speed kept stale remainder");
        descState.Advance(0.5);
        if (descState.GetValue() != 1) throw std::runtime_error("Discrete parameter failed to advance after remainder reset");
        const auto beforeSnap = OpenFmod::Studio::ParameterState::Revision();
        descState.SetValue(0);
        if (descState.GetValue() != 0 || OpenFmod::Studio::ParameterState::Revision() == beforeSnap) {
            throw std::runtime_error("Discrete zero descending seek speed did not snap");
        }
    }
    // Parameter velocity (AuxiliaryValue) integrates continuously for user parameters.
    {
        auto rising = std::make_shared<OpenFmod::Studio::Parameter>(model);
        rising->Flags = 0;
        rising->Type = 0;
        rising->Minimum = 0;
        rising->Maximum = 5;
        rising->Default = 0;
        rising->AuxiliaryValue = 2;
        rising->SeekSpeed = 0;
        OpenFmod::Studio::ParameterState risingState(rising, 0);
        const auto rev0 = OpenFmod::Studio::ParameterState::Revision();
        risingState.Advance(0.5);
        if (risingState.GetTarget() != 0 || risingState.GetValue() != 1
            || OpenFmod::Studio::ParameterState::Revision() == rev0) {
            throw std::runtime_error("Positive parameter velocity did not advance");
        }
        risingState.SetValue(0.5f);
        risingState.Advance(0.5);
        if (risingState.GetTarget() != 0.5f || risingState.GetValue() != 1.5f) {
            throw std::runtime_error("SetValue did not reset velocity position");
        }
        risingState.Advance(10);
        if (risingState.GetTarget() != 0.5f || risingState.GetValue() != 5) {
            throw std::runtime_error("Positive parameter velocity did not clamp to maximum");
        }
        const auto revClamped = OpenFmod::Studio::ParameterState::Revision();
        risingState.Advance(1);
        if (OpenFmod::Studio::ParameterState::Revision() != revClamped) {
            throw std::runtime_error("Clamped velocity parameter bumped revision");
        }

        auto decaying = std::make_shared<OpenFmod::Studio::Parameter>(*rising);
        decaying->Maximum = 1;
        decaying->AuxiliaryValue = -2;
        OpenFmod::Studio::ParameterState decayingState(decaying, 0);
        decayingState.SetValue(1);
        decayingState.Advance(0.25);
        if (decayingState.GetValue() != 0.5f) throw std::runtime_error("Negative parameter velocity did not decay");
        decayingState.Advance(1);
        if (decayingState.GetValue() != 0) throw std::runtime_error("Negative parameter velocity did not clamp to minimum");

        auto slewedVelocity = std::make_shared<OpenFmod::Studio::Parameter>(*rising);
        slewedVelocity->Maximum = 10;
        slewedVelocity->AuxiliaryValue = 2;
        slewedVelocity->SeekSpeed = 1;
        OpenFmod::Studio::ParameterState slewedState(slewedVelocity, 0);
        slewedState.Advance(1);
        if (slewedState.GetTarget() != 0 || slewedState.GetValue() != 1) {
            throw std::runtime_error("Parameter velocity did not interact correctly with seek speed");
        }

        auto discreteVelocity = std::make_shared<OpenFmod::Studio::Parameter>(*rising);
        discreteVelocity->Flags = 8;
        discreteVelocity->AuxiliaryValue = 1;
        discreteVelocity->SeekSpeed = 0;
        OpenFmod::Studio::ParameterState discreteVelState(discreteVelocity, 0);
        discreteVelState.Advance(0.5);
        if (discreteVelState.GetValue() != 0) throw std::runtime_error("Discrete velocity stepped before integer boundary");
        discreteVelState.Advance(0.5);
        if (discreteVelState.GetValue() != 1) throw std::runtime_error("Discrete velocity lost fractional progress");

        auto automatic = std::make_shared<OpenFmod::Studio::Parameter>(*rising);
        automatic->Flags = 16;
        automatic->Type = 1;
        automatic->AuxiliaryValue = 5;
        OpenFmod::Studio::ParameterState automaticState(automatic, 0);
        automaticState.Advance(1);
        if (automaticState.GetValue() != 0) throw std::runtime_error("Automatic parameter applied velocity");
    }
    // HoldValueDuringPlayback (Flags & 2) locks local parameters once playback advances,
    // while pre-start and start-update writes still apply and restarts pick up new values.
    {
        OpenFmod::Studio::Project holdProject;
        holdProject.Id = {20};
        auto heldParam = model;
        heldParam.Id = {21};
        heldParam.Name = "Surface";
        heldParam.Minimum = 0;
        heldParam.Maximum = 10;
        heldParam.Default = 1;
        heldParam.AuxiliaryValue = 2;
        heldParam.SeekSpeed = 0;
        heldParam.Flags = 2;
        holdProject.Parameters.emplace(heldParam.Id, heldParam);
        auto globalHeld = heldParam;
        globalHeld.Id = {22};
        globalHeld.Name = "GlobalSurface";
        globalHeld.AuxiliaryValue = 0;
        globalHeld.Flags = 1 | 2;
        holdProject.Parameters.emplace(globalHeld.Id, globalHeld);
        OpenFmod::Studio::ParameterLayout heldLayout;
        heldLayout.Id = {23};
        heldLayout.ParameterId = heldParam.Id;
        holdProject.ParameterLayouts.emplace(heldLayout.Id, heldLayout);
        const OpenFmod::Bank::Guid holdEventId{24};
        auto& holdEvent = holdProject.Events[holdEventId];
        holdEvent.Definition.Id = holdEventId;
        holdEvent.Definition.MaximumInstances = 4;
        holdEvent.Definition.Flags = 3;
        holdEvent.Definition.ParameterLayouts = {heldLayout.Id};

        OpenFmod::Studio::Library holdLibrary;
        holdLibrary.Load(holdProject);
        OpenFmod::Studio::ParameterScope holdGlobals(holdLibrary);
        OpenFmod::Studio::ParameterScope holdScope(holdLibrary, holdEvent.Definition, holdGlobals);
        holdScope.SetValue(heldParam.Id, 3);
        if (holdScope.GetValue(heldParam.Id) != 3) throw std::runtime_error("Pre-start held parameter did not apply");
        holdScope.Begin();
        holdScope.Advance(0);
        holdScope.SetValue(heldParam.Id, 4);
        if (holdScope.GetValue(heldParam.Id) != 4) throw std::runtime_error("Start-update held parameter did not apply");
        holdScope.Advance(0.5);
        if (holdScope.GetValue(heldParam.Id) != 4) throw std::runtime_error("Held parameter drifted by velocity during playback");
        const auto revHeld = OpenFmod::Studio::ParameterState::Revision();
        holdScope.SetValue(heldParam.Id, 9);
        holdScope.SetValue(heldParam.Id, 8, true);
        if (holdScope.GetValue(heldParam.Id) != 4 || OpenFmod::Studio::ParameterState::Revision() != revHeld) {
            throw std::runtime_error("Held parameter changed during playback");
        }
        holdScope.Advance(1);
        if (holdScope.GetValue(heldParam.Id) != 4) throw std::runtime_error("Held parameter moved during playback advance");
        holdScope.SetValue(heldParam.Id, 6);
        holdScope.Begin();
        if (holdScope.GetValue(heldParam.Id) != 6) throw std::runtime_error("Restarted held parameter did not adopt new value");
        holdScope.SetValue(heldParam.Id, 7);
        if (holdScope.GetValue(heldParam.Id) != 7) throw std::runtime_error("Restart start-update held parameter did not apply");
        holdScope.Advance(0.5);
        holdScope.SetValue(heldParam.Id, 2);
        if (holdScope.GetValue(heldParam.Id) != 7) throw std::runtime_error("Held parameter failed to relock after restart");

        // Global parameters are not held during playback.
        holdGlobals.Advance(1);
        holdGlobals.SetValue(globalHeld.Id, 5);
        if (holdGlobals.GetValue(globalHeld.Id) != 5) throw std::runtime_error("Global parameter was erroneously held");

        // End-to-end EventInstance verification across render and restart.
        OpenFmod::Studio::System holdSystem(1024);
        holdSystem.LoadBank(holdProject);
        auto instance = holdSystem.CreateInstance(holdEventId);
        instance->SetParameter(heldParam.Id, 3);
        instance->Start();
        if (instance->GetDetails().Parameters.GetValue(heldParam.Id) != 3) {
            throw std::runtime_error("EventInstance held parameter did not capture pre-start value");
        }
        std::array<float, 128> silence{};
        holdSystem.Render(silence.data(), 64);
        instance->SetParameter(heldParam.Id, 9);
        if (instance->GetDetails().Parameters.GetValue(heldParam.Id) != 3) {
            throw std::runtime_error("EventInstance held parameter changed mid-playback");
        }
        holdSystem.Render(silence.data(), 64);
        if (instance->GetDetails().Parameters.GetValue(heldParam.Id) != 3) {
            throw std::runtime_error("EventInstance held parameter changed after render");
        }
        instance->Stop(true);
        instance->SetParameter(heldParam.Id, 5);
        instance->Start();
        if (instance->GetDetails().Parameters.GetValue(heldParam.Id) != 5) {
            throw std::runtime_error("EventInstance held parameter did not update on restart");
        }
        instance->Stop(true);
    }
    try { OpenFmod::Studio::ReadParameter(bytes, chunk, 143); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Parameter version mismatch accepted");
}
