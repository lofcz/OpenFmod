#include "OpenFmod/Studio/Playback/Control/Command.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <limits>
#include <stdexcept>
#include "../../Data/EventControl.hpp"
void CheckPlaybackCommands() {
    using namespace OpenFmod::Studio;
    TestData::EventControl target;
    CommandInstrument command;
    command.Target[0] = 7;
    command.Type = 4;
    ExecuteCommand(command, 0, target);
    if (target.Started != command.Target) throw std::runtime_error("Command started the wrong event");
    command.Type = 1;
    ExecuteCommand(command, 0, target);
    if (!target.Immediate || target.Stopped != command.Target) throw std::runtime_error("Command lost immediate stop mode");
    command.Type = 0;
    ExecuteCommand(command, 0, target);
    if (target.Immediate) throw std::runtime_error("Command lost fading stop mode");
    command.Type = 2;
    ExecuteCommand(command, 2.9f, target);
    if (target.Value != 2.9f) throw std::runtime_error("Continuous command rounded its value");
    target.Model.Flags = 8;
    target.Model.Minimum = 0;
    target.Model.Maximum = 3;
    ExecuteCommand(command, 2.9f, target);
    if (target.Value != 3) throw std::runtime_error("Discrete command did not account for inclusive range");
    target.Value = 1;
    command.Type = 3;
    ExecuteCommand(command, 1.8f, target);
    if (target.Value != 3) throw std::runtime_error("Discrete increment used an absolute parameter range");
    target.Model.Flags = 0;
    target.Value = std::numeric_limits<float>::max();
    bool rejected = false;
    try { ExecuteCommand(command, target.Value, target); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected || target.Value != std::numeric_limits<float>::max()) throw std::runtime_error("Overflowing command changed its target");
    // Two same-tick increment commands and a pre-Start global parameter with zero seek speed.
    {
        const OpenFmod::Bank::Guid globalId{10}, eventId{11}, firstId{12}, secondId{13};
        Project project;
        project.Id = {1};
        auto& global = project.Parameters[globalId];
        global.Id = globalId;
        global.Name = "counter";
        global.Minimum = 0;
        global.Maximum = 10;
        global.Default = 0;
        global.SeekSpeed = 0;
        global.Flags = 1;
        auto& first = project.Instruments[firstId];
        first.Definition.Id = firstId;
        first.Definition.Source = CommandInstrument{3, globalId, 1.f};
        first.Settings.MaximumInstances = 4;
        first.Settings.Properties = {{2, 1.f}, {8, 100.f}};
        auto& second = project.Instruments[secondId];
        second.Definition.Id = secondId;
        second.Definition.Source = CommandInstrument{3, globalId, 1.f};
        second.Settings.MaximumInstances = 4;
        second.Settings.Properties = {{2, 1.f}, {8, 100.f}};
        auto& event = project.Events[eventId];
        event.Definition.Id = eventId;
        event.Definition.MaximumInstances = 4;
        event.Definition.Flags = 3;
        event.Definition.Instruments = {firstId, secondId};
        System system(48000);
        system.LoadBank(std::move(project));
        system.SetParameter(globalId, 3);
        auto instance = system.CreateInstance(eventId);
        instance->Start();
        if (instance->GetDetails().GetParameter(globalId) != 5) {
            throw std::runtime_error("Zero-seek-speed global parameter or same-tick command increments were stale");
        }
    }
    command.Type = 5;
    try { ExecuteCommand(command, 0, target); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Unknown command was ignored");
}
