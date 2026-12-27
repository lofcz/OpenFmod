#include "OpenFmod/Studio/Instrument/Settings.hpp"
#include "OpenFmod/Studio/Instrument/Definition.hpp"
#include "OpenFmod/Studio/Instrument/Model.hpp"
#include "OpenFmod/Studio/Event/Inspection.hpp"
#include "../Data/Writer.hpp"
#include <limits>
#include <stdexcept>
void CheckInstrument() {
    using namespace TestData;
    std::string nested(32, '\0');
    AppendFloat(nested, 70);
    Append(nested, 3, 2);
    Append(nested, 24, 2);
    Append(nested, 1002, 4);
    nested.append(16, '\1');
    AppendFloat(nested, 7);
    const auto definition = OpenFmod::Studio::ReadInstrumentDefinition("EVIB", nested);
    const auto& event = std::get<OpenFmod::Studio::EventInstrument>(definition.Source);
    if (event.SnapshotIntensity != 70 || event.Parameters.size() != 1
        || event.Parameters[0].Value != 7 || event.Parameters[0].PropertyId != 1002) {
        throw std::runtime_error("Incorrect nested event definition");
    }
    std::string bytes(16, '\0');
    AppendFloat(bytes, -6);
    AppendFloat(bytes, 3);
    Append(bytes, 0xffffffff, 4);
    Append(bytes, 1, 4);
    AppendFloat(bytes, 0);
    AppendFloat(bytes, 75);
    AppendFloat(bytes, 10);
    AppendFloat(bytes, 20);
    Append(bytes, 1, 4);
    Append(bytes, 2, 4);
    bytes.append(16, '\0');
    AppendFloat(bytes, 1);
    AppendFloat(bytes, 0);
    Append(bytes, 3, 4);
    Append(bytes, 24, 2);
    bytes.append(16, '\0');
    Append(bytes, 2, 4);
    Append(bytes, 0xffffffff, 4);
    Append(bytes, 2, 4);
    Append(bytes, 4800, 4);
    AppendFloat(bytes, 0);
    AppendFloat(bytes, 0);
    Append(bytes, 0, 4);
    const auto result = OpenFmod::Studio::ReadInstrumentSettings(bytes);
    if (result.LoopCount != -1 || result.Properties.at(8) != 75 || result.MaximumDelayMilliseconds != 20
        || result.SourceOffsetTicks != 4800 || result.Routing.ChannelLayout != 2 || result.MaximumInstances != 3) {
        throw std::runtime_error("Incorrect instrument settings");
    }
    auto complete = bytes + std::string(16, '\0') + std::string(16, '\1');
    OpenFmod::Bank::Chunk container{"LIST", "WAIT", 0, complete.size(), {
        {"INST", {}, 0, bytes.size(), {}}, {"WAIB", {}, bytes.size(), 32, {}}, {"LIST", "PRPS", 0, 0, {}}}};
    const auto instrument = OpenFmod::Studio::ReadInstrument(complete, container);
    if (instrument.Variants || !std::holds_alternative<OpenFmod::Studio::WaveInstrument>(instrument.Definition.Source)) {
        throw std::runtime_error("Incorrect assembled instrument");
    }
    const auto unassigned = OpenFmod::Studio::ReadInstrumentDefinition("WAIB", std::string(32, '\0'));
    if (!std::holds_alternative<OpenFmod::Studio::SilenceInstrument>(unassigned.Source)) {
        throw std::runtime_error("Unassigned wave was not read as silence");
    }
    std::string signedBytes(8, '\0');
    signedBytes.back() = static_cast<char>(0x80);
    OpenFmod::Binary::Reader reader(signedBytes);
    if (reader.Signed(8) != std::numeric_limits<std::int64_t>::min()) throw std::runtime_error("Incorrect signed integer boundary");
    // Event inspection checks event-level instruments for oneshot and transition sequences for scheduling mode.
    {
        using namespace OpenFmod::Studio;
        Project project{};
        project.Id[0] = 50;
        auto& looping = project.Instruments[{1}];
        looping.Definition = {{1}, SilenceInstrument{100.0f}};
        looping.Settings.LoopCount = -1;
        auto& event = project.Events[{2}].Definition;
        event.Id = {2};
        event.Instruments = {{1}};
        auto& nestedEvent = project.Events[{3}].Definition;
        nestedEvent.Id = {3};
        nestedEvent.SchedulingMode = 2;
        auto& nestedInst = project.Instruments[{4}];
        nestedInst.Definition = {{4}, EventInstrument{{3}, 0.0f, {}}};
        auto& nestedEventLocked = project.Events[{5}].Definition;
        nestedEventLocked.Id = {5};
        nestedEventLocked.SchedulingMode = 3;
        auto& nestedInstLocked = project.Instruments[{6}];
        nestedInstLocked.Definition = {{6}, EventInstrument{{5}, 0.0f, {}}};
        auto& hostTriggered = project.Events[{7}].Definition;
        hostTriggered.Id = {7};
        hostTriggered.Timeline = {8};
        auto& timelineTriggered = project.Timelines[{8}];
        timelineTriggered.Definition.Id = {8};
        Transition tr1;
        tr1.Sequence = TransitionSequence{};
        tr1.Sequence->Triggered.push_back({{4}, 0, 100});
        timelineTriggered.Transitions.push_back(tr1);
        auto& hostLocked = project.Events[{9}].Definition;
        hostLocked.Id = {9};
        hostLocked.Timeline = {10};
        auto& timelineLocked = project.Timelines[{10}];
        timelineLocked.Definition.Id = {10};
        Transition tr2;
        tr2.Sequence = TransitionSequence{};
        tr2.Sequence->TimeLocked.push_back({{6}, 0, 100});
        timelineLocked.Transitions.push_back(tr2);
        Library library;
        library.Load(project);
        if (IsEventOneshot(library, {2})) {
            throw std::runtime_error("IsEventOneshot ignored looping event-level instrument");
        }
        if (EventScheduling(library, {7}) != 2 || EventScheduling(library, {9}) != 3) {
            throw std::runtime_error("EventScheduling ignored nested events inside transition sequences");
        }
    }
    bytes.pop_back();
    try { OpenFmod::Studio::ReadInstrumentSettings(bytes); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Truncated instrument accepted");
}
