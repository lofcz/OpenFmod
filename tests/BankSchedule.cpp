#include "OpenFmod/Bank/AudioTable.hpp"
#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/DocumentJson.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Bank/SoundEditor.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>
// Transitions, sustain points, nested events, commands, spatializers and audio
// tables. What each edit does was measured with FMOD 2.01.05, 2.01.07 and 2.02.33.
namespace {
using namespace OpenFmod;
using Bank::DocumentEditor;
using Bank::Guid;
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
// A refused edit leaves the bank as it was.
void requireRejected(DocumentEditor& editor, const std::string& message, const std::function<void()>& action) {
    const auto before = editor.GetBank().Serialize();
    try { action(); }
    catch (const FormatError&) {
        require(editor.GetBank().Serialize() == before, "Refused edit left a trace: " + message);
        return;
    }
    throw std::runtime_error(message);
}
// Tones that the ear and a counter of zero crossings tell apart.
Sound::SampleInput tone(const std::string& name, std::size_t frames, std::size_t halfPeriod) {
    Sound::SampleInput result;
    result.Name = name;
    result.Channels = 1;
    for (std::size_t frame = 0; frame < frames; ++frame) result.Samples.push_back(frame / halfPeriod % 2 ? 0.5f : -0.5f);
    return result;
}
constexpr std::size_t source = 48, destination = 24, extra = 12;
DocumentEditor makeEditor(std::uint32_t version) {
    std::vector<Bank::SimpleEventSpec> events(3);
    events[0].Path = "event:/Source";
    events[0].Samples = {tone("source", 48000, source)};
    events[1].Path = "event:/Destination";
    events[1].Samples = {tone("destination", 48000, destination)};
    events[2].Path = "event:/Extra";
    events[2].Samples = {tone("extra", 24000, extra)};
    Bank::SimpleBankOptions options;
    options.Version = version;
    options.Codec = Sound::CodecId::Pcm16;
    return DocumentEditor(Bank::Document(Bank::WriteSimpleBank(events, options)));
}
using Step = std::function<void(Studio::System&, Studio::EventInstance&)>;
struct Recording {
    std::vector<float> Samples;
    // How much of each tone sounds from `begin` on, 480 frames long.
    float Level(std::size_t halfPeriod, std::size_t begin) const {
        float product = 0;
        float quadrature = 0;
        for (std::size_t frame = begin; frame < begin + 480; ++frame) {
            const auto value = Samples.at(frame * 2);
            product += frame / halfPeriod % 2 ? value : -value;
            quadrature += (frame + halfPeriod / 2) / halfPeriod % 2 ? value : -value;
        }
        return std::max(std::abs(product), std::abs(quadrature)) / 480;
    }
    bool Plays(std::size_t halfPeriod, std::size_t begin) const { return Level(halfPeriod, begin) > 0.05f; }
};
Recording render(const DocumentEditor& editor, const std::string& path, std::size_t frames, const Step& setup = {}, std::size_t stepAt = 0, const Step& step = {}) {
    Studio::System system(48000, 3);
    system.SetMixBlock(0);
    system.LoadBank(editor.Save());
    const auto event = system.CreateInstance(system.FindId(path));
    if (setup) setup(system, *event);
    event->Start();
    Recording result;
    result.Samples.resize(frames * 2);
    for (std::size_t frame = 0; frame < frames; frame += 240) {
        if (step && frame == stepAt) step(system, *event);
        system.Render(result.Samples.data() + frame * 2, std::min<std::size_t>(240, frames - frame));
    }
    return result;
}
Studio::Project project(const DocumentEditor& editor) { return Studio::ReadProject(editor.Save()); }
const Studio::Event& definition(const Studio::Project& model, const Guid& event) { return model.Events.at(event).Definition; }
const Studio::TimelineResource& timeline(const Studio::Project& model, const Guid& event) { return model.Timelines.at(definition(model, event).Timeline); }
// The source for a second, the destination for another one from 48000 on.
Guid addMusic(DocumentEditor& editor, const std::string& path = "event:/Music") {
    Bank::EventSpec spec;
    spec.Path = path;
    spec.Output = editor.Resolve("bus:/");
    spec.Instrument.emplace();
    spec.Instrument->Waves.push_back({editor.RequireWave("source")});
    const auto event = editor.AddEvent(spec);
    Bank::InstrumentSpec next;
    next.Waves.push_back({editor.RequireWave("destination")});
    next.Start = 48000;
    editor.AddInstrument(event, next);
    return event;
}
void checkTransitions(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto marker = editor.AddMarker(event, "there", 48000);
    const auto original = editor.Save();
    Bank::TransitionSpec spec;
    spec.Start = 12000;
    spec.Destination = marker;
    const auto jump = editor.AddTransition(event, spec);
    auto sound = render(editor, "event:/Music", 60480);
    require(sound.Plays(source, 11000) && !sound.Plays(source, 13000) && sound.Plays(destination, 13000) && !sound.Plays(destination, 60000), "Transition marker does not jump");
    editor.RemoveTransition(event, jump);
    require(editor.Save() == original, "Removed transition leaves a trace");

    // Of two at one place the first counts, until the order changes.
    const auto later = editor.AddMarker(event, "later", 95000);
    spec.Destination = later;
    editor.AddTransition(event, spec);
    spec.Destination = marker;
    const auto second = editor.AddTransition(event, spec);
    require(!render(editor, "event:/Music", 24000).Plays(destination, 20000), "Later transition goes before an earlier one");
    Bank::TransitionChanges changes;
    changes.Order = 0;
    editor.SetTransition(event, second, changes);
    require(render(editor, "event:/Music", 24000).Plays(destination, 20000), "Order of transitions has no effect");
    requireRejected(editor, "Order out of range accepted", [&] {
        changes.Order = 2;
        editor.SetTransition(event, second, changes);
    });
    requireRejected(editor, "Unknown destination accepted", [&] {
        Bank::TransitionSpec wrong;
        wrong.Destination = Guid{9};
        editor.AddTransition(event, wrong);
    });
    requireRejected(editor, "Empty region accepted", [&] {
        Bank::TransitionSpec wrong;
        wrong.Start = 100;
        wrong.End = 100;
        wrong.Destination = marker;
        editor.AddTransition(event, wrong);
    });
    requireRejected(editor, "Marker with a length accepted", [&] {
        Bank::TransitionChanges wrong;
        wrong.Start = 100;
        wrong.End = 200;
        editor.SetTransition(event, second, wrong);
    });
    requireRejected(editor, "Used marker removed", [&] { editor.RemoveMarker(event, marker); });
}
void checkRegions(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto marker = editor.AddMarker(event, "there", 48000, 24000);
    editor.AddTempoMarker(event, 0, 150);
    Bank::TransitionSpec spec;
    spec.Start = 3000;
    spec.End = 44000;
    spec.Destination = marker;
    spec.Settings.Quantization = Studio::QuantizationMode::EighthNotes;
    spec.Settings.QuantizationInterval = 3;
    const auto region = editor.AddTransition(event, spec);
    // Three eighths at 150 beats a minute are 28800 ticks.
    auto sound = render(editor, "event:/Music", 48000);
    require(sound.Plays(source, 28000) && sound.Plays(destination, 29500) && !sound.Plays(source, 29500), "Transition is not quantized");
    Bank::TransitionChanges changes;
    changes.Quantization = Studio::QuantizationMode::None;
    changes.Relative = true;
    editor.SetTransition(event, region, changes);
    const auto model = project(editor);
    const auto& stored = timeline(model, event).Transitions.front();
    require(stored.Flags == 4 && !stored.QuantizationMode && !stored.QuantizationInterval, "Relative region is stored otherwise");
    changes = {};
    changes.Relative = false;
    changes.Inverted = true;
    requireRejected(editor, "Inverted transition without a relative one accepted", [&] { editor.SetTransition(event, region, changes); });
    changes = {};
    changes.Quantization = Studio::QuantizationMode::Bars;
    requireRejected(editor, "Quantization without an interval accepted", [&] { editor.SetTransition(event, region, changes); });
    editor.RemoveTransition(event, region);

    // From anywhere outside into the destination region, and back to its start.
    spec = {};
    spec.Destination = marker;
    spec.Magnet = true;
    editor.AddTransition(event, spec);
    sound = render(editor, "event:/Music", 96000);
    require(sound.Plays(destination, 480) && sound.Plays(destination, 90000) && !sound.Plays(source, 480), "Magnet does not hold the timeline");
}
void checkEventState(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    Bank::ParameterChanges parameter;
    parameter.Name = "go";
    const auto go = editor.AddParameter(event, parameter);
    const auto marker = editor.AddMarker(event, "there", 48000);
    Bank::TransitionSpec spec;
    spec.Start = 24000;
    spec.Destination = marker;
    spec.Settings.Trigger = Bank::TriggerCondition{{}, false, false};
    const auto transition = editor.AddTransition(event, spec);
    const auto jumps = [&](float value) {
        return render(editor, "event:/Music", 36000, [&](auto&, auto& instance) { instance.SetParameter(go, value); }).Plays(destination, 30000);
    };
    require(jumps(0), "Transition of a playing event is not taken");
    Bank::TransitionChanges changes;
    changes.Trigger = Bank::TriggerCondition{{}, false, true};
    editor.SetTransition(event, transition, changes);
    require(!jumps(0), "Transition of a stopping event is taken early");
    changes.Trigger = Bank::TriggerCondition{{{go, 0.5f, 1}}, false, false};
    editor.SetTransition(event, transition, changes);
    require(!jumps(0) && jumps(1), "Transition does not need both conditions");
    changes.Trigger = Bank::TriggerCondition{{{go, 0.5f, 1}}, true, true};
    editor.SetTransition(event, transition, changes);
    require(!jumps(0) && jumps(1), "Transition does not take either condition");
    const auto model = project(editor);
    const auto terms = timeline(model, event).Transitions.front().Trigger.GetTerms();
    require(terms && terms->MatchesAny && terms->Entries.size() == 2 && terms->Entries[0].Parameter == go && !terms->Entries[1].Parameter && !terms->Entries[1].Inverted, "Condition cannot be read back");
}
void checkTransitionTimelines(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto track = editor.GetTracks(event).front();
    Bank::TransitionSpec spec;
    spec.Start = 12000;
    spec.Destination = editor.AddMarker(event, "there", 48000);
    const auto transition = editor.AddTransition(event, spec);
    const auto original = editor.Save();
    Bank::TransitionTimeline between;
    between.Length = 24000;
    between.SourceLength = 9600;
    between.DestinationLength = 4800;
    // Fades belong to a track.
    between.SourceFades = {{track, {{0, 1}, {9600, 0}}}};
    editor.SetTransitionTimeline(event, transition, between);
    Bank::InstrumentSpec fill;
    fill.Transition = transition;
    fill.Waves.push_back({editor.RequireWave("extra")});
    fill.Start = 12000;
    fill.Length = 4800;
    const auto instrument = editor.AddInstrument(event, fill);
    auto sound = render(editor, "event:/Music", 72000);
    require(sound.Plays(source, 12500) && sound.Level(source, 16560) < sound.Level(source, 5000) * 0.6f && sound.Level(source, 16560) > sound.Level(source, 5000) * 0.4f && !sound.Plays(source, 22000), "Source does not fade out in the transition");
    require(!sound.Plays(extra, 23000) && sound.Plays(extra, 25000) && !sound.Plays(extra, 29500), "Time locked instrument does not keep its place in the transition");
    require(!sound.Plays(destination, 30000) && sound.Plays(destination, 32000) && sound.Plays(destination, 60000), "Destination does not lead in");
    const auto read = editor.GetTransitionTimeline(event, transition);
    require(read && read->Length == 24000 && read->SourceLength == 9600 && read->DestinationLength == 4800 && read->SourceFades.size() == 1 && read->SourceFades[0].Track == track
        && read->SourceFades[0].Points.back().Position == 9600 && read->DestinationFades.empty(), "Transition timeline cannot be read back");
    // An asynchronous one plays its sound to the end.
    editor.RemoveInstrument(event, instrument);
    fill.Asynchronous = true;
    editor.AddInstrument(event, fill);
    require(render(editor, "event:/Music", 72000).Plays(extra, 40000), "Asynchronous instrument is cut off in the transition");
    requireRejected(editor, "Instrument beyond the transition accepted", [&] {
        auto wrong = fill;
        wrong.Start = 20000;
        editor.AddInstrument(event, wrong);
    });
    requireRejected(editor, "Transition shorter than its instrument accepted", [&] {
        auto wrong = between;
        wrong.Length = 14000;
        editor.SetTransitionTimeline(event, transition, wrong);
    });
    requireRejected(editor, "Fade of a foreign track accepted", [&] {
        auto wrong = between;
        wrong.SourceFades[0].Track = Guid{9};
        editor.SetTransitionTimeline(event, transition, wrong);
    });
    // A copy has fades and instruments of its own.
    const auto copy = editor.CloneEvent(event, "event:/Copy");
    require(render(editor, "event:/Copy", 72000).Plays(extra, 25000), "Copied transition lost its instrument");
    editor.RemoveEvent(copy);
    editor.RemoveTransitionTimeline(event, transition);
    require(editor.Save() == original, "Removed transition timeline leaves a trace");

    // The end of a loop region can have one as well.
    const auto region = editor.AddLoopRegion(event, 0, 9600);
    const auto looped = editor.Save();
    between = {};
    between.Length = 9600;
    editor.SetTransitionTimeline(event, region, between);
    sound = render(editor, "event:/Music", 48000);
    require(sound.Plays(source, 5000) && !sound.Plays(source, 14000) && sound.Plays(source, 22000), "Loop does not pause for its transition");
    editor.SetLoopRegion(event, region, 0, 4800);
    require(!render(editor, "event:/Music", 48000).Plays(source, 7000), "Loop region with a transition timeline does not follow");
    editor.SetLoopRegion(event, region, 0, 9600);
    editor.RemoveTransitionTimeline(event, region);
    require(editor.Save() == looped, "Loop region does not close at once again");
    // Nothing follows the loop on the timeline, and still it goes on.
    Bank::EventSpec last;
    last.Path = "event:/Last";
    last.Output = editor.Resolve("bus:/");
    last.Looped = true;
    last.Instrument.emplace();
    last.Instrument->Waves.push_back({editor.RequireWave("source")});
    last.Instrument->Length = 9600;
    const auto alone = editor.AddEvent(last);
    editor.SetTransitionTimeline(alone, timeline(project(editor), alone).Definition.Markers.front().Id, between);
    sound = render(editor, "event:/Last", 72000);
    require(!sound.Plays(source, 14000) && sound.Plays(source, 22000) && sound.Plays(source, 60000), "Event ends in the transition of its loop");
}
void checkSustain(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto original = editor.Save();
    editor.AddSustainPoint(event, 9600);
    require(version < 140 || !(definition(project(editor), event).Flags & 0x800), "Event with a sustain point calls itself a one-shot");
    const auto keyOff = [](auto&, auto& instance) { instance.KeyOff(); };
    auto sound = render(editor, "event:/Music", 96000, {}, 48000, keyOff);
    // The time locked instrument is silent for as long, then goes on.
    require(sound.Plays(source, 8000) && !sound.Plays(source, 20000) && sound.Plays(source, 60000) && !sound.Plays(destination, 80000), "Sustain point does not hold the timeline");
    requireRejected(editor, "Two sustain points at one place accepted", [&] { editor.AddSustainPoint(event, 9600); });
    editor.SetSustainPoint(event, 9600, 19200, std::nullopt);
    require(render(editor, "event:/Music", 36000).Plays(source, 15000) && !render(editor, "event:/Music", 36000).Plays(source, 25000), "Sustain point did not move");
    requireRejected(editor, "Missing sustain point changed", [&] { editor.SetSustainPoint(event, 9600, 1, std::nullopt); });
    editor.RemoveSustainPoint(event, 19200);
    require(editor.Save() == original, "Removed sustain point leaves a trace");
    Bank::ParameterChanges parameter;
    parameter.Name = "stay";
    const auto stay = editor.AddParameter(event, parameter);
    editor.AddSustainPoint(event, 9600, Bank::TriggerCondition{{{stay, 0.5f, 1}}, false, std::nullopt});
    const auto held = [&](float value) {
        return !render(editor, "event:/Music", 36000, [&](auto&, auto& instance) { instance.SetParameter(stay, value); }).Plays(source, 30000);
    };
    require(held(1) && !held(0), "Sustain point does not follow its condition");
}
Guid addNested(DocumentEditor& editor, const Bank::NestedEvent& nested, const std::string& path = "event:/Parent") {
    Bank::EventSpec spec;
    spec.Path = path;
    spec.Output = editor.Resolve("bus:/");
    spec.Instrument.emplace();
    spec.Instrument->Event = nested;
    return editor.AddEvent(spec);
}
void checkNested(std::uint32_t version) {
    auto editor = makeEditor(version);
    Bank::EventSpec spec;
    spec.Path = "event:/Child";
    spec.Public = false;
    spec.Instrument.emplace();
    spec.Instrument->Waves.push_back({editor.RequireWave("source")});
    const auto child = editor.AddEvent(spec);
    Bank::ParameterChanges parameter;
    parameter.Name = "level";
    const auto level = editor.AddParameter(child, parameter);
    editor.AddAutomation(child, editor.GetTracks(child).front(), Bank::AutomatedProperty::Volume, level, {{0, 0}, {1, -20}});
    const auto original = editor.Save();
    const auto loud = [&] { return render(editor, "event:/Parent", 9600).Level(source, 4800); };
    const auto parent = addNested(editor, {child, {}, 100});
    const auto full = loud();
    require(full > 0.1f, "Nested event does not play");
    const auto instrument = editor.GetInstruments(parent).front();
    require(editor.GetInstrumentLength(instrument) == 48000, "Wrong length of a nested event");
    editor.SetNestedEvent(instrument, {child, {{level, 1}}, 100});
    require(std::abs(loud() / full - 0.1f) < 0.01f, "Parameter of a nested event is not set");
    auto model = project(editor);
    require(!(definition(model, child).Flags & 1) && definition(model, parent).Flags & 1 && definition(model, parent).SchedulingMode == 1, "Events do not know what they are");
    requireRejected(editor, "Event that plays itself accepted", [&] {
        Bank::InstrumentSpec wrong;
        wrong.Event = Bank::NestedEvent{parent, {}, 100};
        editor.AddInstrument(child, wrong);
    });
    requireRejected(editor, "Unknown nested event accepted", [&] { editor.SetNestedEvent(instrument, {Guid{9}, {}, 100}); });
    requireRejected(editor, "Foreign parameter accepted", [&] { editor.SetNestedEvent(instrument, {child, {{Guid{9}, 1}}, 100}); });
    requireRejected(editor, "Used event removed", [&] { editor.RemoveEvent(child); });

    // What the child is, its parent becomes: 3D, streaming, without an end.
    editor.AddSpatializer(child);
    require(definition(project(editor), parent).Flags & 0x20, "Parent of a 3D event is not 3D");
    editor.RemoveSpatializer(child);
    require(!(definition(project(editor), parent).Flags & 0x20), "Parent of a former 3D event stays 3D");
    // Its instrument ends an endless event, while a one-shot plays on.
    editor.SetNestedEvent(instrument, {child, {}, 100});
    editor.ResizeInstrument(parent, instrument, 9600);
    require(render(editor, "event:/Parent", 24000).Plays(source, 12000), "One-shot event ends with its instrument");
    editor.AddSustainPoint(child, 4800);
    editor.ResizeInstrument(parent, instrument, 9600);
    require(!render(editor, "event:/Parent", 24000).Plays(source, 12000), "Endless event outlives its instrument");
    editor.ResizeInstrument(parent, instrument, 48000);
    require(version < 140 || (!(definition(project(editor), child).Flags & 0x800) && definition(project(editor), parent).Flags & 0x800), "Parent of an endless event is no one-shot");
    editor.RemoveSustainPoint(child, 4800);
    editor.RemoveEvent(parent);
    require(editor.Save() == original, "Removed nested event leaves a trace");
}
void checkCommands(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto original = editor.Save();
    Bank::InstrumentSpec spec;
    spec.Command = Bank::EventCommand{Bank::CommandKind::StartEvent, editor.Resolve("event:/Extra"), 0};
    spec.Start = 9600;
    editor.RemoveInstrument(event, editor.AddInstrument(event, spec));
    require(editor.Save() == original, "Removed command leaves a trace");
    const auto command = editor.AddInstrument(event, spec);
    auto sound = render(editor, "event:/Music", 24000);
    require(!sound.Plays(extra, 9000) && sound.Plays(extra, 12000) && sound.Plays(source, 12000), "Command does not start its event");
    Bank::ParameterChanges parameter;
    parameter.Name = "level";
    const auto level = editor.AddParameter(event, parameter);
    editor.AddAutomation(event, editor.GetTracks(event).front(), Bank::AutomatedProperty::Volume, level, {{0, 0}, {1, -20}});
    editor.SetCommand(command, {Bank::CommandKind::SetParameter, level, 1});
    sound = render(editor, "event:/Music", 24000);
    require(std::abs(sound.Level(source, 15840) / sound.Level(source, 5280) - 0.1f) < 0.02f && !sound.Plays(extra, 12000), "Command does not set its parameter");
    requireRejected(editor, "Command without a target accepted", [&] { editor.SetCommand(command, {Bank::CommandKind::StopEvents, level, 0}); });
    requireRejected(editor, "Instrument of two sources accepted", [&] {
        auto wrong = spec;
        wrong.Programmer = "name";
        editor.AddInstrument(event, wrong);
    });
    editor.RemoveInstrument(event, command);
}
void checkSpatializer(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto event = addMusic(editor);
    const auto original = editor.Save();
    editor.AddSpatializer(event, {Audio::Rolloff::Inverse, 2.0f, 50.0f});
    auto model = project(editor);
    const auto& master = model.Buses.at(definition(model, event).MasterBus);
    require(definition(model, event).Flags & 0x20 && definition(model, event).MinimumDistance == 2 && definition(model, event).MaximumDistance == 50, "Event does not know its distances");
    require(master.PostEffects.size() == 1 && model.Effects.at(master.PostEffects.front().Id).Type == 27, "Event has no panner");
    require(model.Effects.at(master.PostEffects.front().Id).Parameters.size() == 24, "Panner has another number of parameters");
    require(Bank::ExportProject(editor.Save()).find("\"attenuation\":\"inverse\",\"min_distance\":2,\"max_distance\":50") != std::string::npos, "Spatializer is not exported");
    require(render(editor, "event:/Music", 9600).Plays(source, 4800), "3D event does not play");
    editor.SetSpatializer(event, {Audio::Rolloff::Linear, std::nullopt, 10.0f});
    Bank::EventChanges changes;
    changes.MinimumDistance = 3.0f;
    editor.SetEvent(event, changes);
    model = project(editor);
    require(definition(model, event).MinimumDistance == 3 && definition(model, event).MaximumDistance == 10, "Changed distances are lost");
    requireRejected(editor, "Second spatializer accepted", [&] { editor.AddSpatializer(event); });
    requireRejected(editor, "Reversed distances accepted", [&] { editor.SetSpatializer(event, {std::nullopt, 11.0f, std::nullopt}); });
    editor.RemoveSpatializer(event);
    requireRejected(editor, "Missing spatializer removed", [&] { editor.RemoveSpatializer(event); });
    if (version < 137) require(editor.Save() == original, "Removed spatializer leaves a trace");
    else require(!(definition(project(editor), event).Flags & 0x20), "Event without a spatializer stays 3D");
}
void checkAudioTable(std::uint32_t version) {
    auto editor = makeEditor(version);
    const auto original = editor.Save();
    Bank::EventSpec spec;
    spec.Path = "event:/Voice";
    spec.Output = editor.Resolve("bus:/");
    spec.Instrument.emplace();
    spec.Instrument->Programmer = "line_042";
    spec.Instrument->Length = 24000;
    const auto event = editor.AddEvent(spec);
    editor.SetAudioKey("line_042", 0, 1);
    editor.SetAudioKey("extra", 0, 2);
    require(render(editor, "event:/Voice", 9600).Plays(destination, 4800), "Programmer instrument does not find its key");
    editor.SetAudioKey("line_042", 0, 2);
    require(render(editor, "event:/Voice", 9600).Plays(extra, 4800), "Changed key plays its former sound");
    // A host can pick the key.
    require(render(editor, "event:/Voice", 9600, [](auto& system, auto&) {
        require(!system.CreateTableSound("LINE_042"), "Key is found in another case");
        system.SetProgrammerSoundFactory([&system](const std::string&) { return system.CreateTableSound("extra"); });
    }).Plays(extra, 4800), "Sound of the table cannot be made");
    require(Bank::ExportProject(editor.Save()).find("\"name\":\"extra\",\"key\":\"extra\"") != std::string::npos, "Audio table is not exported");
    requireRejected(editor, "Missing sample accepted", [&] { editor.SetAudioKey("x", 0, 3); });
    requireRejected(editor, "Missing sound bank accepted", [&] { editor.SetAudioKey("x", 1, 0); });
    requireRejected(editor, "Missing key removed", [&] { editor.RemoveAudioKey("x"); });
    // The table follows samples that move, and holds on to those it uses.
    editor.RemoveAudioKey("line_042");
    editor.RemoveEvent(event);
    editor.RemoveEvent(editor.Resolve("event:/Source"));
    editor.RemoveWave(editor.RequireWave("source"));
    Bank::SoundEditor sounds(editor.Save());
    sounds.Get(0).Remove(0);
    const auto moved = Studio::ReadProject(sounds.Write());
    require(moved.Sources.Table.Entries.size() == 1 && moved.Sources.Table.Entries[0].Sample == 1, "Audio table does not follow its sample");
    sounds.Get(0).Remove(1);
    bool refused = false;
    try { sounds.Write(); }
    catch (const FormatError&) { refused = true; }
    require(refused, "Sample of the audio table removed");

    auto undone = makeEditor(version);
    for (int key = 0; key < 40; ++key) undone.SetAudioKey("key" + std::to_string(key), 0, static_cast<std::uint32_t>(key % 3));
    require(undone.GetAudioTable().Entries.size() == 40, "Audio table lost a key");
    for (int key = 0; key < 40; ++key) undone.RemoveAudioKey("key" + std::to_string(key));
    require(undone.Save() == original, "Emptied audio table leaves a trace");
}
void checkHash() {
    // The published test values of lookup3.
    require(Bank::HashAudioKey("") == 0xdeadbeefdeadbeefu, "Wrong hash of the empty key");
    require(Bank::HashAudioKey("Four score and seven years ago") == 0xce7226e617770551u, "Wrong hash of a long key");
    std::vector<std::string> broken{std::string("\2\0\0\0", 4), std::string("\1\0\0\0\0\0\0\0\5\0", 10)};
    for (const auto& bytes : broken) {
        try {
            Bank::ReadAudioTable(bytes);
            throw std::runtime_error("Broken audio table accepted");
        } catch (const FormatError&) {}
    }
}
void checkJson() {
    auto editor = makeEditor(142);
    const auto original = editor.GetBank().Serialize();
    Bank::ApplyOperations(editor, R"([
        {"op": "add-event", "as": "child", "path": "event:/Child", "nested_only": true, "spatializer": {"attenuation": "inverse_tapered", "max_distance": 30},
         "instrument": {"wave": {"sample": "source"}}},
        {"op": "add-event", "as": "e", "path": "event:/Json", "output": "bus:/", "instrument": {"nested_event": "$child"}},
        {"op": "add-parameter", "as": "p", "event": "$e", "name": "go"},
        {"op": "add-instrument", "event": "$e", "start_seconds": 0.5, "command": {"kind": "add_to_parameter", "target": "$p", "value": 0.25}},
        {"op": "add-marker", "as": "m", "event": "$e", "name": "there", "position": 24000, "length": 4800},
        {"op": "add-transition", "as": "t", "event": "$e", "start": 1000, "end": 9000, "destination": "$m", "relative": true, "inverted": true, "probability": 50,
         "quantization": "bars", "quantization_interval": 2, "match_any": true, "condition": [{"parameter": "$p", "min": 0, "max": 0.5}, {"stopping": true}]},
        {"op": "set-transition-timeline", "event": "$e", "transition": "$t", "length": 4800, "destination_length": 2400,
         "destination_fades": [{"track": "$e.track", "points": [{"position": 2400, "value": 0}, {"position": 4800, "value": 1}]}]},
        {"op": "add-instrument", "event": "$e", "transition": "$t", "programmer": "line", "length": 2400},
        {"op": "add-sustain-point", "event": "$e", "position": 30000, "condition": [{"stopping": false}]},
        {"op": "set-audio-key", "key": "line", "sample": 2}
    ])");
    const auto text = Bank::ExportProject(editor.Save());
    for (const auto* part : {"\"kind\":\"event\",\"event\":\"event:/Child\"", "\"command\":\"add_to_parameter\"", "\"value\":0.25", "\"quantization\":\"bars\",\"quantization_interval\":2",
        "\"relative\":true,\"inverted\":true,\"magnet\":false", "{\"stopping\":true}],\"match_any\":true", "\"length\":4800,\"source_length\":0,\"destination_length\":2400",
        "\"destination_fades\":[{\"track\":", "\"kind\":\"programmer\",\"name\":\"line\"", "\"sustain_points\":[{\"position\":30000,\"condition\":[{\"stopping\":false}]",
        "\"attenuation\":\"inverse_tapered\",\"min_distance\":1,\"max_distance\":30", "\"audio_table\":{\"bank\":0"}) {
        require(text.find(part) != std::string::npos, std::string("Not exported: ") + part);
    }
    // All operations apply, or none.
    auto other = makeEditor(142);
    requireRejected(other, "Failed operations accepted", [&] {
        Bank::ApplyOperations(other, R"([{"op": "set-audio-key", "key": "line", "sample": 2}, {"op": "add-spatializer", "event": "event:/None"}])");
    });
    require(other.GetBank().Serialize() == original, "Banks are not made alike");
}
}
void CheckBankSchedule() {
    checkHash();
    for (std::uint32_t version = 134; version <= 143; ++version) {
        try {
            checkTransitions(version);
            checkRegions(version);
            checkEventState(version);
            checkTransitionTimelines(version);
            checkSustain(version);
            checkNested(version);
            checkCommands(version);
            checkSpatializer(version);
            checkAudioTable(version);
        } catch (const std::exception& error) {
            throw std::runtime_error("FEV " + std::to_string(version) + ": " + error.what());
        }
    }
    checkJson();
}
