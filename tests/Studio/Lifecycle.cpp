#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Studio/Playback/Sound.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>
namespace {
using namespace OpenFmod;
using namespace OpenFmod::Studio;
const Bank::Guid masterBus{2}, eventBus{3}, toneInstrument{4}, eventId{5}, timelineId{6};
void require(bool value, const char* message) {
    if (!value) throw std::runtime_error(message);
}
Instrument tone(const Bank::Guid& id, const char* name) {
    Instrument result;
    result.Definition.Id = id;
    result.Definition.Source = ProgrammerInstrument{name};
    result.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
    result.Settings.Routing.Bus = eventBus;
    result.Settings.MaximumInstances = 4;
    return result;
}
// One event on its own bus. One frame at 1000 Hz lasts 48 timeline ticks.
Project makeProject(bool timeline) {
    Project project{};
    project.Id = {1};
    auto& root = project.Buses[masterBus];
    root.Id = masterBus;
    root.Kind = BusKind::Master;
    root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
    auto& bus = project.Buses[eventBus];
    bus.Id = eventBus;
    bus.Kind = BusKind::Group;
    bus.Routing.Bus = masterBus;
    bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
    project.Instruments[toneInstrument] = tone(toneInstrument, "tone");
    auto& event = project.Events[eventId].Definition;
    event.Id = eventId;
    event.InputBus = masterBus;
    event.MasterBus = eventBus;
    event.MaximumInstances = 4;
    event.Flags = 0x1800;
    if (timeline) {
        event.Timeline = timelineId;
        project.Timelines[timelineId].Definition.Id = timelineId;
    } else event.Instruments = {toneInstrument};
    return project;
}
void addFade(Project& project, float milliseconds) {
    const Bank::Guid modulator{20};
    Envelope fade{};
    fade.Final = -80;
    fade.ReleaseMilliseconds = milliseconds;
    project.Modulators[modulator].Definition = {modulator, eventBus, 0, 0, fade};
    Property volume{};
    volume.Id = 0;
    volume.Modulators = {modulator};
    project.Buses.at(eventBus).Properties.emplace(0, volume);
}
// A parameter from 0 to 10 whose value a modulator moves.
Bank::Guid addModulated(Project& project, Modulation modulation, float initial) {
    const Bank::Guid parameter{30}, layout{31}, mapping{32}, modulator{33};
    project.Mappings.emplace(mapping, Mapping(mapping, {{0.f, 0.f}, {1.f, 10.f}}));
    modulation.Id = modulator;
    modulation.Owner = parameter;
    modulation.PropertyId = 2;
    project.Modulators[modulator].Definition = modulation;
    Property value{};
    value.Id = 2;
    value.Resolution = 2;
    value.MappingId = mapping;
    value.Modulators = {modulator};
    auto& model = project.Parameters[parameter];
    model.Id = parameter;
    model.Name = "modulated";
    model.Maximum = 10;
    model.Default = initial;
    model.Properties.emplace(2, value);
    project.ParameterLayouts[layout].Id = layout;
    project.ParameterLayouts[layout].ParameterId = parameter;
    project.Events.at(eventId).Definition.ParameterLayouts.push_back(layout);
    return parameter;
}
ProgrammerSoundFactory constant(std::uint64_t frames) {
    return [frames](const std::string&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, frames};
        pcm->Samples.assign(static_cast<std::size_t>(frames * 2), 1.f);
        return std::make_unique<Audio::PcmSource>(pcm);
    };
}
float render(System& system, std::size_t frames) {
    std::vector<float> output(frames * 2);
    system.Render(output.data(), frames);
    float peak = 0;
    for (const auto value : output) peak = std::max(peak, std::abs(value));
    return peak;
}
void checkStopDropsSeek() {
    auto project = makeProject(false);
    addFade(project, 400);
    project.Events.at(eventId).Definition.SchedulingMode = 1;
    System system(1000);
    system.SetMixBlock(20); // A seek waits 40 frames.
    system.LoadBank(project);
    system.SetProgrammerSoundFactory(constant(5000));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 100);
    event->Seek(0);
    event->Stop(false);
    render(system, 100);
    require(event->GetState() == PlaybackState::Stopping, "A seek under way revived a stopped event");
    render(system, 400);
    require(!event->IsPlaying(), "A seek under way kept a stopped event from ending");

    project.Events.at(eventId).Definition.SchedulingMode = 0;
    System direct(1000);
    direct.SetMixBlock(0);
    direct.LoadBank(project);
    direct.SetProgrammerSoundFactory(constant(5000));
    event = direct.CreateInstance(eventId);
    event->Start();
    render(direct, 100);
    event->Stop(false);
    event->Seek(0);
    require(event->GetState() == PlaybackState::Stopping, "A seek revived a stopping event");
    render(direct, 500);
    require(!event->IsPlaying(), "A seek kept a stopping event from ending");
}
void checkStopInGap() {
    auto project = makeProject(true);
    const Bank::Guid second{40};
    project.Instruments[second] = tone(second, "second");
    auto& timeline = project.Timelines[timelineId].Definition;
    timeline.Triggered.push_back({toneInstrument, 0, 480});
    timeline.Triggered.push_back({second, 50 * 48, 480});
    timeline.Markers.push_back({{41}, 48000, "end", 0});
    System system(1000);
    system.SetMixBlock(200); // A stop without a fade takes 136 frames.
    system.LoadBank(std::move(project));
    system.SetProgrammerSoundFactory(constant(10));
    auto event = system.CreateInstance(eventId);
    event->Start();
    require(render(system, 30) > 0, "The first clip did not sound");
    event->Stop(false);
    require(render(system, 10) == 0 && event->GetState() == PlaybackState::Stopping, "A stop in a silent gap did not wait for the mix block");
    require(render(system, 40) > 0, "A clip before the end of the mix block was lost");
    render(system, 90);
    require(!event->IsPlaying(), "The event outlived its mix block");
}
void checkTransitionPosition() {
    auto project = makeProject(true);
    const Bank::Guid destination{50};
    auto& timeline = project.Timelines[timelineId];
    timeline.Definition.Markers.push_back({destination, 48000, "destination", 0});
    timeline.Definition.Markers.push_back({{51}, 96000, "end", 0});
    Transition transition{};
    transition.Start = transition.End = 480;
    transition.Destination = destination;
    transition.Probability = 100;
    transition.Sequence = TransitionSequence{};
    transition.Sequence->Duration = 300 * 48;
    transition.Sequence->SourceOffset = 200 * 48;
    timeline.Transitions.push_back(transition);
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 10);
    for (std::uint32_t frames = 30; frames <= 210; frames += 20) {
        render(system, 20);
        require(event->GetTimelinePosition() == frames * 48, "The timeline fell back while the source of a transition played on");
    }
    render(system, 50);
    require(event->GetTimelinePosition() == 210 * 48, "The timeline moved between the source and the destination");
    render(system, 60);
    require(event->GetTimelinePosition() == 48000 + 10 * 48, "The transition missed its destination");
}
void checkParameterRandom() {
    auto project = makeProject(false);
    Modulation modulation;
    modulation.Parameters = RandomModulation{100};
    const auto parameter = addModulated(project, modulation, 5);
    System system(1000);
    system.LoadBank(std::move(project));
    system.SetProgrammerSoundFactory(constant(100));
    auto first = system.CreateInstance(eventId);
    auto second = system.CreateInstance(eventId);
    first->Start();
    second->Start();
    require(first->GetDetails().Parameters.GetValue(parameter) != second->GetDetails().Parameters.GetValue(parameter),
        "Every instance drew the same random parameter value");
}
void checkParameterRelease() {
    auto project = makeProject(false);
    addFade(project, 500);
    Modulation modulation;
    Envelope envelope{};
    envelope.Initial = envelope.Peak = envelope.Sustain = 50;
    envelope.ReleaseMilliseconds = 100;
    modulation.Parameters = envelope;
    const auto parameter = addModulated(project, modulation, 0);
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    system.SetProgrammerSoundFactory(constant(5000));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 64);
    require(std::abs(event->GetDetails().Parameters.GetValue(parameter) - 5) < 1e-3f, "Parameter envelope did not hold");
    event->Stop(false);
    render(system, 200);
    require(event->GetState() == PlaybackState::Stopping && event->GetDetails().Parameters.GetValue(parameter) == 0,
        "Stopping an event did not release its parameter envelope");
}
void checkParameterTempo() {
    auto project = makeProject(true);
    project.Timelines[timelineId].Definition.Tempo = {{{}, 4, 4, 0, 240}, {{}, 4, 4, 6000, 60}};
    project.Timelines[timelineId].Definition.Markers.push_back({{60}, 96000, "end", 0});
    Modulation modulation;
    Oscillator saw{};
    saw.Waveform = 3;
    saw.Sync = 1;
    saw.Rate = 2;
    saw.Depth = 100;
    saw.Direction = 100;
    modulation.Parameters = saw;
    const auto parameter = addModulated(project, modulation, 0);
    System system(48000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 6000);
    require(std::abs(event->GetDetails().Parameters.GetValue(parameter) - 2.5f) < 0.05f, "Synced parameter ran at a wrong tempo");
    render(system, 24000);
    require(std::abs(event->GetDetails().Parameters.GetValue(parameter) - 5) < 0.05f, "Synced parameter ignored a tempo change of the timeline");
}
void checkFailedStartCommand() {
    auto project = makeProject(false);
    const Bank::Guid command{70}, caller{71}, missing{72};
    auto& instrument = project.Instruments[command];
    instrument = tone(command, "");
    instrument.Definition.Source = CommandInstrument{4, missing, 0};
    instrument.Settings.Properties = {{2, 0.f}, {8, 100.f}};
    auto& event = project.Events[caller].Definition;
    event = project.Events.at(eventId).Definition;
    event.Id = caller;
    event.Instruments = {command};
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    system.SetProgrammerSoundFactory(constant(500));
    Bank::Guid failed{};
    system.GetContext().EventError = [&](const Bank::Guid& id, const char*) { failed = id; };
    auto other = system.CreateInstance(eventId);
    other->Start();
    system.CreateInstance(caller)->Start();
    require(render(system, 80) > 0, "Other events fell silent");
    require(failed == missing && other->IsPlaying(), "A failed start command was not reported for its event");
}
void checkKeyOffAhead() {
    auto project = makeProject(true);
    auto& timeline = project.Timelines[timelineId].Definition;
    // Bank order need not follow the time line.
    for (const std::uint32_t frame : {30, 10, 20}) timeline.SustainPoints.push_back({frame * 48, Condition(std::string_view{})});
    timeline.Markers.push_back({{80}, 48000, "end", 0});
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 5);
    event->KeyOff();
    event->KeyOff();
    render(system, 100);
    require(event->GetState() == PlaybackState::Sustaining && event->GetTimelinePosition() == 30 * 48, "Key offs ahead of time did not each pass one sustain point");
    event->KeyOff();
    render(system, 10);
    require(event->GetTimelinePosition() == 40 * 48, "Key off did not leave the sustain point");
    event->Start();
    render(system, 100);
    require(event->GetTimelinePosition() == 10 * 48, "A key off survived a restart");
}
void checkSoundPastEnd() {
    Sound::Sample sample;
    sample.Rate = 1000;
    sample.Frames = 100;
    require(SoundPosition(sample, {99 * 48, 0, 0}).StartFrame == 99, "Sound start lost its last frame");
    require(SoundPosition(sample, {150 * 48, 0, 0}).StartFrame == 100 && SoundPosition(sample, {0, 100, 0}).StartFrame == 100,
        "A sound started past its end repeats its last frame");
    require(SoundPosition(sample, {250 * 48, 0, 1}).StartFrame == 100, "A looped sound started past its last pass repeats its last frame");
    require(SoundPosition(sample, {150 * 48, 0, 1}).StartFrame == 50, "Sound start left its loop");
    auto project = makeProject(true);
    auto& timeline = project.Timelines[timelineId].Definition;
    timeline.TimeLocked.push_back({toneInstrument, 0, 48000});
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    system.SetProgrammerSoundFactory(constant(100));
    auto event = system.CreateInstance(eventId);
    event->Start({200 * 48, 0, 0});
    require(render(system, 80) == 0 && event->IsPlaying(), "A seek past a time locked clip was audible");
}
void checkLoopHistory() {
    auto project = makeProject(true);
    const Bank::Guid begin{90};
    auto& timeline = project.Timelines[timelineId];
    timeline.Definition.Triggered.push_back({toneInstrument, 0, 240});
    timeline.Definition.Markers.push_back({begin, 0, "", 480});
    Transition loop{};
    loop.Start = loop.End = 480;
    loop.Destination = begin;
    loop.Probability = 100;
    timeline.Transitions.push_back(loop);
    System system(1000);
    system.SetMixBlock(0);
    system.LoadBank(std::move(project));
    // Voices of one pass sound on through later ones.
    system.SetProgrammerSoundFactory(constant(75));
    auto event = system.CreateInstance(eventId);
    event->Start();
    render(system, 300);
    // How many are alive varies with the voices that still sound.
    const auto cursors = event->GetDetails().BufferedCursorCount();
    render(system, 3000);
    require(event->IsPlaying() && event->GetDetails().BufferedCursorCount() <= 2 * cursors, "Every pass of a loop left a timeline cursor behind");
}
}
void CheckLifecycle() {
    std::string failures;
    for (const auto run : {checkStopDropsSeek, checkStopInGap, checkTransitionPosition, checkParameterRandom, checkParameterRelease,
             checkParameterTempo, checkFailedStartCommand, checkKeyOffAhead, checkSoundPastEnd, checkLoopHistory}) {
        try { run(); }
        catch (const std::exception& error) { failures += failures.empty() ? error.what() : std::string("; ") + error.what(); }
    }
    if (!failures.empty()) throw std::runtime_error(failures);
}
