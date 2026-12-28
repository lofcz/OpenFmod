#include "OpenFmod/Bank/Builder.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Bank/DocumentEditor.hpp"
#include "OpenFmod/Bank/DocumentJson.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "Data/Bank.hpp"
#include <algorithm>
#include <cmath>
#include <functional>
#include <stdexcept>
namespace {
using namespace OpenFmod;
using namespace TestData;
using Bank::DocumentEditor;
using Bank::Guid;
void require(bool condition, const std::string& message) { if (!condition) throw std::runtime_error(message); }
void requireRejected(const std::string& message, const std::function<void()>& action) {
    try { action(); }
    catch (const FormatError&) { return; }
    throw std::runtime_error(message);
}
const Guid projectBus{1};
const Guid secondBus = Bank::ParseGuid("{6f8a3c51-2f0d-4b3e-9a41-0c5d7e8f9a1b}");
Sound::SampleInput tone(const std::string& name, std::size_t frames, std::uint32_t channels, float level = 0.5f) {
    Sound::SampleInput result;
    result.Name = name;
    result.Channels = channels;
    for (std::size_t frame = 0; frame < frames; ++frame) for (std::uint32_t channel = 0; channel < channels; ++channel) {
        result.Samples.push_back(frame / 24 % 2 ? level : -level);
    }
    return result;
}
std::string text(const Guid& id) { return std::string(reinterpret_cast<const char*>(id.data()), id.size()); }
// Three sounds of 4800, 9600 and 24000 frames, two project buses, chunks of
// unknown meaning and nonzero padding.
std::string makeBank(std::uint32_t version) {
    const bool narrow = version < 140;
    std::string format;
    Append(format, version, 4);
    Append(format, version - 2, 4);
    std::string info = text({5});
    info.append(12, '\0');
    Append(info, 7, 4);
    std::string hashes;
    Append(hashes, 1, 2);
    std::string unknown = "XYZ ";
    Append(unknown, 3, 4);
    unknown += "abc\x7f";
    const auto sounds = Sound::WriteFsb5Pcm16(std::vector<Sound::SampleInput>{tone("short", 4800, 1), tone("middle", 9600, 2), tone("long", 24000, 1)});
    std::string result;
    for (std::size_t offset = 0;;) {
        std::string ranges;
        Append(ranges, 3, 2);
        Append(ranges, 8, 2);
        Append(ranges, offset, 4);
        Append(ranges, sounds.size(), 4);
        const auto project = "PROJ" + Chunk("BNKI", info) + Chunk("LIST", "GBSS") + Chunk("LIST", "MBSS" + Chunk("LCNT", std::string("\1\0\0\0", 4)) + Bus(1, 0, "MB", {}, narrow))
            + Chunk("LIST", "WAVS") + Chunk("SNDH", ranges) + Chunk("STDT", {}) + Chunk("HASH", hashes) + unknown;
        const auto body = "FEV " + Chunk("FMT ", format) + Chunk("LIST", project);
        const auto place = 8 + body.size() + 8;
        const auto lead = (32 - place % 32) % 32;
        result = Chunk("RIFF", body + Chunk("SND ", std::string(lead, '\0') + sounds));
        if (offset == place + lead) return result;
        offset = place + lead;
    }
}
struct Banks {
    std::string Bank;
    std::string Strings;
};
Banks makeBanks(std::uint32_t version) { return {makeBank(version), Bank::WriteStringsBank({{projectBus, "bus:/"}}, {}, version)}; }
DocumentEditor open(const Banks& banks) { return DocumentEditor(Bank::Document(banks.Bank), Bank::Document(banks.Strings)); }
Banks save(const DocumentEditor& editor) { return {editor.Save(), editor.SaveStrings()}; }
using Setup = std::function<void(Studio::System&, Studio::EventInstance&)>;
std::vector<float> render(const Banks& banks, const std::string& path, std::size_t frames, const Setup& setup = {}) {
    Studio::System system(48000, 3);
    system.SetMixBlock(0);
    system.LoadBank(banks.Strings);
    system.LoadBank(banks.Bank);
    const auto event = system.CreateInstance(system.FindId(path));
    if (setup) setup(system, *event);
    event->Start();
    std::vector<float> result(frames * 2);
    for (std::size_t frame = 0; frame < frames; frame += 240) system.Render(result.data() + frame * 2, std::min<std::size_t>(240, frames - frame));
    return result;
}
float peak(const std::vector<float>& samples, std::size_t begin, std::size_t end) {
    float result = 0;
    for (auto index = begin * 2; index < std::min(end * 2, samples.size()); ++index) result = std::max(result, std::abs(samples[index]));
    return result;
}
std::size_t length(const std::vector<float>& samples) {
    for (auto index = samples.size(); index > 0; --index) if (std::abs(samples[index - 1]) > 0.001f) return (index + 1) / 2;
    return 0;
}
void requireNear(float actual, float expected, const std::string& message) {
    if (std::abs(actual - expected) > 0.02f * std::max(0.1f, std::abs(expected))) throw std::runtime_error(message + ": " + std::to_string(actual) + " instead of " + std::to_string(expected));
}
Guid addEvent(DocumentEditor& editor, const std::string& path, std::uint32_t sample, bool looped = false) {
    Bank::EventSpec spec;
    spec.Path = path;
    spec.Output = projectBus;
    spec.Looped = looped;
    spec.Instrument.emplace();
    spec.Instrument->Waves.push_back({editor.RequireWave(0, sample)});
    return editor.AddEvent(spec);
}
Studio::Project project(const Banks& banks) { return Studio::ReadProject(banks.Bank); }
Guid firstInstrument(const Banks& banks, const Guid& event) {
    const auto model = project(banks);
    const auto& timeline = model.Timelines.at(model.Events.at(event).Definition.Timeline).Definition;
    return (timeline.TimeLocked.empty() ? timeline.Triggered : timeline.TimeLocked).front().Instrument;
}

void checkRoundTrip(std::uint32_t version) {
    const auto banks = makeBanks(version);
    require(Bank::Document(banks.Bank).Serialize() == banks.Bank, "Unedited bank changed");
    require(Bank::Document(banks.Strings).Serialize() == banks.Strings, "Unedited strings bank changed");
    require(open(banks).Save() == banks.Bank, "Untouched editor changed the bank");
    // A growing chunk pushes the sounds along; taking it back restores the file.
    for (std::size_t size = 1; size < 70; ++size) {
        Bank::Document document(banks.Bank);
        auto& chunks = document.GetProject().Children;
        const auto original = chunks.back();
        chunks.back() = document.MakeLeaf("XYZ ", std::string(size, 'x'));
        const auto moved = document.Serialize();
        const auto container = Bank::ReadContainer(moved);
        const auto sources = Bank::ReadSources(moved, container);
        require(sources.Banks.size() == 1 && sources.Banks[0].Samples.size() == 3, "Sounds lost by a move");
        Binary::Reader ranges(container.Require("LIST", "PROJ").Require("SNDH").Data(moved));
        ranges.Read(4);
        require(ranges.Unsigned(4) % 32 == 0, "Moved sounds lost their alignment");
        chunks.back() = original;
        require(document.Serialize() == banks.Bank, "Undone edit left a trace");
        Bank::Document again(moved);
        for (auto& child : again.GetProject().Children) if (child.Id == "XYZ ") child = original;
        require(again.Serialize() == banks.Bank, "Reopened edit cannot be undone");
    }
}
// One SND chunk for each sound bank, as large banks have.
void checkSeveralSounds() {
    const std::string first(37, 'a');
    const std::string second(64, 'b');
    const auto build = [&](std::size_t a, std::size_t b, const std::string& extra) {
        std::string ranges;
        Append(ranges, 2 << 1 | 1, 2);
        Append(ranges, 8, 2);
        for (const auto value : {a, first.size(), b, second.size()}) Append(ranges, value, 4);
        const auto head = "FEV " + Chunk("LIST", "PROJ" + Chunk("SNDH", ranges) + Chunk("XYZ ", extra));
        const auto lead = [](std::size_t position) { return std::string((32 - position % 32) % 32, '\0'); };
        const auto one = head + Chunk("SND ", lead(head.size() + 16) + first);
        return Chunk("RIFF", one + Chunk("SND ", lead(one.size() + 16) + second));
    };
    const auto place = [&](const std::string& extra) {
        const auto draft = build(0, 0, extra);
        return build(draft.find(first), draft.find(second), extra);
    };
    const auto bytes = place("x");
    Bank::Document document(bytes);
    require(document.Serialize() == bytes, "Bank with two sound chunks changed");
    for (std::size_t size = 1; size < 70; ++size) {
        const std::string extra(size, 'y');
        document.GetProject().Children.back() = document.MakeLeaf("XYZ ", extra);
        require(document.Serialize() == place(extra), "Two sound chunks not moved apart from each other");
    }
}
void checkEvents(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    const auto event = addEvent(editor, "event:/New/One", 0);
    auto banks = save(editor);
    require(length(render(banks, "event:/New/One", 12000)) == 4800, "New event does not play its sound");
    const auto model = project(banks);
    require(model.Structure.Require("LIST", "PROJ").Require("XYZ ").Data(banks.Bank) == "abc", "Unknown chunk changed");
    Binary::Reader info(model.Structure.Require("LIST", "PROJ").Require("BNKI").Data(banks.Bank));
    info.Read(24);
    require(info.Unsigned(4) == 1 && info.Unsigned(4) == 7, "Event count not maintained");
    require(model.Structure.Require("LIST", "PROJ").Require("HASH").Size == 2, "Hash entries made up");
    require(Bank::Document(banks.Bank).Serialize() == banks.Bank, "Edited bank does not round trip");

    editor = open(banks);
    const auto looped = addEvent(editor, "event:/New/Looped", 1, true);
    const auto copy = editor.CloneEvent(event, "event:/New/Copy");
    editor.SetPath(event, "event:/Renamed");
    const auto cloned = save(editor);
    require(peak(render(cloned, "event:/New/Looped", 48000), 40000, 48000) > 0.1f, "Looped event ends");
    require(render(cloned, "event:/New/Copy", 9600) == render(banks, "event:/New/One", 9600), "Clone sounds different");
    require(render(cloned, "event:/Renamed", 9600) == render(banks, "event:/New/One", 9600), "Cloning changed the original");
    const auto both = project(cloned);
    const auto& first = both.Events.at(event).Definition;
    const auto& second = both.Events.at(copy).Definition;
    require(first.Timeline != second.Timeline && first.MasterBus != second.MasterBus && first.InputBus != second.InputBus && first.Groups != second.Groups, "Clone shares owned objects");
    require(both.Buses.at(second.InputBus).Routing.Bus == projectBus, "Clone lost its output");
    require(both.Sources.Waves.size() == 2, "Clone duplicated a wave");
    // The transition of a loop region is named after its marker.
    const auto loops = editor.CloneEvent(looped, "event:/New/Looped copy");
    const auto third = project(save(editor));
    const auto& region = third.Timelines.at(third.Events.at(loops).Definition.Timeline);
    const auto marker = region.Definition.Markers.front().Id;
    Guid link{};
    for (std::size_t byte = 0; byte < link.size(); ++byte) link[byte] = static_cast<std::uint8_t>(marker[byte] ^ region.Transitions.front().Id[byte]);
    require(link == Bank::ParseGuid("{071550f9-589b-4f5f-9936-a8a83cbc041e}") && region.Transitions.front().Destination == marker
        && marker != third.Timelines.at(third.Events.at(looped).Definition.Timeline).Definition.Markers.front().Id, "Clone shares its loop region");

    editor = open(cloned);
    editor.RemoveEvent(copy);
    editor.RemoveEvent(looped);
    editor.SetPath(event, "event:/New/One");
    for (const auto& wave : both.Sources.Waves) if (wave.second.SampleIndex == 1) editor.RemoveWave(wave.first);
    requireRejected("Used wave removed", [&] { editor.RemoveWave(editor.RequireWave(0, 0)); });
    require(editor.Save() == banks.Bank && editor.SaveStrings() == banks.Strings, "Removing what was added leaves a trace");
    requireRejected("Duplicate path accepted", [&] { addEvent(editor, "event:/New/One", 0); });
    requireRejected("Missing sample accepted", [&] { editor.AddWave(0, 3); });
    requireRejected("Unknown bus accepted", [&] { editor.SetEventOutput(event, Guid{9}); });
}
void checkLengths(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    const auto event = addEvent(editor, "event:/Length", 0);
    auto banks = save(editor);
    const auto first = firstInstrument(banks, event);
    Bank::InstrumentSpec spec;
    spec.Waves.push_back({editor.RequireWave(0, 1)});
    spec.Start = 4800;
    spec.NewTrack = true;
    const auto second = editor.AddInstrument(event, spec);
    const auto marker = editor.AddMarker(event, "after", 6000);
    const auto fade = editor.AddAutomation(event, first, Bank::AutomatedProperty::Fade, std::nullopt, {{3800, 1}, {4800, 0}});
    editor.AddTempoMarker(event, 4800, 90);
    banks = save(editor);
    require(length(render(banks, "event:/Length", 24000)) == 14400, "Second instrument does not follow the first");
    require(project(banks).Events.at(event).Definition.SchedulingMode == 1, "Several instruments not scheduled together");

    // The long sound takes the place of the short one.
    editor.SetInstrumentWave(first, editor.RequireWave(0, 2));
    require(length(render(save(editor), "event:/Length", 48000)) == 14400, "Replacing a sound moved the region");
    editor.ResizeInstrument(event, first, editor.GetInstrumentLength(first), true);
    auto longer = save(editor);
    const auto samples = render(longer, "event:/Length", 48000);
    require(peak(samples, 4900, 22000) > 0.1f && length(samples) == 24000 + 9600, "Longer sound does not play in full");
    auto model = project(longer);
    const auto* timeline = &model.Timelines.at(model.Events.at(event).Definition.Timeline).Definition;
    const auto* found = &timeline->Markers.front();
    require(found->Id == marker && found->Position == 6000 + 19200 && timeline->Tempo.front().Position == 24000, "Later content did not move");
    const auto points = editor.GetAutomation(fade);
    require(points[0].Position == 23000 && points[1].Position == 24000, "Fade out left the end of its instrument");

    editor.ResizeInstrument(event, first, 2400, true);
    const auto shorter = save(editor);
    require(length(render(shorter, "event:/Length", 24000)) == 2400 + 9600, "Shorter region does not end sooner");
    editor.MoveInstrument(event, second, 9600);
    require(length(render(save(editor), "event:/Length", 24000)) == 19200, "Moved instrument keeps its place");

    const auto loop = editor.AddLoopRegion(event, 0, 19200);
    require(peak(render(save(editor), "event:/Length", 96000), 80000, 96000) > 0.1f, "Loop region does not repeat");
    editor.ResizeInstrument(event, first, 4800, true);
    const auto looped = project(save(editor));
    const auto& region = looped.Timelines.at(looped.Events.at(event).Definition.Timeline);
    require(region.Definition.Markers.front().Duration == 21600 && region.Transitions.front().Start == 21600, "Loop region did not grow");
    editor.SetLoopRegion(event, loop, 0, 4800);
    require(peak(render(save(editor), "event:/Length", 96000), 80000, 96000) > 0.1f, "Changed loop region does not repeat");
    editor.RemoveLoopRegion(event, loop);
    require(length(render(save(editor), "event:/Length", 96000)) == 21600, "Removed loop region repeats");
    editor.RemoveInstrument(event, first);
    editor.RemoveMarker(event, marker);
    require(peak(render(save(editor), "event:/Length", 24000), 0, 11000) == 0, "Removed instrument plays");
    require(project(save(editor)).Controllers.empty() && project(save(editor)).Curves.empty(), "Removed instrument leaves its fade");
    requireRejected("Timeline overflow accepted", [&] { editor.ResizeInstrument(event, second, 0xffffffff); });
}
void checkWaves(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    const auto event = addEvent(editor, "event:/Wave", 0);
    const auto wave = editor.RequireWave(0, 0);
    const auto instrument = editor.GetInstruments(event).front();
    editor.SetWave(wave, 0, 2);
    editor.ResizeInstrument(event, instrument, editor.GetInstrumentLength(instrument));
    require(length(render(save(editor), "event:/Wave", 48000)) == 24000, "Retargeted wave plays its former sound");
    const auto flags = [&] { return project(save(editor)).Events.at(event).Definition; };
    editor.SetWave(wave, 0, 2, Bank::LoadingMode::Streaming);
    require(flags().SchedulingMode == 2 && ((flags().Flags & 0x200) != 0) == (version >= 140), "Event does not know that it streams");
    editor.SetWave(wave, 0, 2, Bank::LoadingMode::Compressed);
    require(flags().SchedulingMode == 0 && !(flags().Flags & 0x200), "Event still claims to stream");
    requireRejected("Missing sample accepted", [&] { editor.SetWave(wave, 1, 0); });
}
void checkTransitions(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    const auto event = addEvent(editor, "event:/Jump", 0, true);
    Bank::ParameterChanges spec;
    spec.Name = "stay";
    const auto parameter = editor.AddParameter(event, spec);
    const auto transition = project(save(editor)).Timelines.begin()->second.Transitions.front().Id;
    const auto loops = [&](float value) {
        return peak(render(save(editor), "event:/Jump", 24000, [&](auto&, auto& instance) { instance.SetParameter(parameter, value); }), 12000, 24000) > 0.1f;
    };
    Bank::TransitionChanges changes;
    changes.Trigger = Bank::TriggerCondition{{{parameter, 0, 0.5f}}, false};
    editor.SetTransition(event, transition, changes);
    require(loops(0) && !loops(1), "Transition does not follow its condition");
    // The rest of the range, either as two parts or as what lies outside one.
    changes.Trigger = Bank::TriggerCondition{{{parameter, 0, 0.25f}, {parameter, 0.75f, 1}}, true};
    editor.SetTransition(event, transition, changes);
    require(loops(0) && !loops(0.5f) && loops(1), "Transition does not follow either condition");
    changes.Trigger = Bank::TriggerCondition{{{parameter, 0.25f, 1}, {parameter, 0, 0.75f, false}}, false};
    editor.SetTransition(event, transition, changes);
    require(!loops(0) && loops(0.5f) && !loops(0.75f), "Transition does not follow both conditions");
    changes.Trigger = Bank::TriggerCondition{{{parameter, 0, 0.5f, true, true}}, false};
    editor.SetTransition(event, transition, changes);
    require(!loops(0) && loops(1), "Transition does not follow its inverted condition");
    changes = {};
    changes.Trigger = Bank::TriggerCondition{};
    changes.Probability = 0.0f;
    editor.SetTransition(event, transition, changes);
    require(!loops(1), "Transition ignores its probability");
    require(!(project(save(editor)).Events.at(event).Definition.Flags & 0x800), "Event that may loop calls itself a one-shot");
    editor.RemoveTransition(event, transition);
    require(!loops(1), "Removed transition is taken");
    require(version < 140 || project(save(editor)).Events.at(event).Definition.Flags & 0x800, "Event that ends is no one-shot");
}
void checkInstruments(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    Bank::EventSpec spec;
    spec.Path = "event:/Multi";
    spec.Output = projectBus;
    spec.Instrument.emplace();
    spec.Instrument->Waves = {{editor.RequireWave(0, 0)}, {editor.RequireWave(0, 2)}};
    spec.Instrument->Playlist.PlayMode = 0;
    const auto event = editor.AddEvent(spec);
    auto banks = save(editor);
    const auto instrument = firstInstrument(banks, event);
    require(project(banks).Instruments.at(instrument).Variants->Entries.size() == 2, "Playlist lost an entry");
    require(length(render(banks, "event:/Multi", 48000)) == 4800, "Multi instrument does not play its first entry");
    editor.AddPlaylistEntry(instrument, {editor.RequireWave(0, 1), 2}, 0);
    require(length(render(save(editor), "event:/Multi", 48000)) == 9600, "New playlist entry does not play");
    editor.RemovePlaylistEntry(instrument, 0);
    editor.RemovePlaylistEntry(instrument, 0);
    editor.SetPlaylistWeight(instrument, 0, 5);
    banks = save(editor);
    require(length(render(banks, "event:/Multi", 48000)) == 24000 && project(banks).Instruments.at(instrument).Variants->Entries.front().Weight == 5, "Removed playlist entry plays");
    const auto full = peak(render(banks, "event:/Multi", 4800), 1000, 4800);
    Bank::InstrumentChanges changes;
    changes.VolumeDecibels = -20.0f;
    editor.SetInstrument(instrument, changes);
    requireNear(peak(render(save(editor), "event:/Multi", 4800), 1000, 4800), full * 0.1f, "Instrument volume");
    changes = {};
    changes.PitchSemitones = 12.0f;
    editor.SetInstrument(instrument, changes);
    require(length(render(save(editor), "event:/Multi", 48000)) <= 12010, "Instrument pitch has no effect");
    changes = {};
    changes.Probability = 0.0f;
    editor.SetInstrument(instrument, changes);
    require(length(render(save(editor), "event:/Multi", 48000)) == 0, "Instrument plays against its probability");
    changes = {};
    changes.LoopCount = -2;
    requireRejected("Invalid loop count accepted", [&] { editor.SetInstrument(instrument, changes); });

    // Loop counts decide whether an event ends by itself.
    const auto single = addEvent(editor, "event:/Single", 0);
    const auto one = firstInstrument(save(editor), single);
    changes = {};
    changes.LoopCount = 1;
    editor.SetInstrument(one, changes);
    editor.ResizeInstrument(single, one, 9600);
    require(length(render(save(editor), "event:/Single", 24000)) == 9600, "Loop count has no effect");
}
void checkParameters(std::uint32_t version) {
    auto editor = open(makeBanks(version));
    const auto event = addEvent(editor, "event:/Parameter", 2);
    Bank::ParameterChanges spec;
    spec.Name = "intensity";
    spec.Maximum = 10.0f;
    const auto parameter = editor.AddParameter(event, spec);
    const auto tracks = project(save(editor)).Events.at(event).Definition.Groups;
    const auto curve = editor.AddAutomation(event, tracks.front(), Bank::AutomatedProperty::Volume, parameter, {{0, 0}, {10, -20}});
    const auto at = [&](float value) {
        return peak(render(save(editor), "event:/Parameter", 9600, [&](auto&, auto& instance) { instance.SetParameter(parameter, value); }), 2000, 9600);
    };
    const auto full = at(0);
    requireNear(at(10), full * 0.1f, "Volume over a parameter");
    editor.SetAutomation(curve, {{0, 0}, {10, -6.0205999f}});
    requireNear(at(10), full * 0.5f, "Changed curve");
    require(editor.GetAutomation(curve).back().Value < -6 && editor.GetAutomation(curve).back().Value > -6.05f, "Curve is not in decibels");
    editor.RemoveAutomation(curve);
    requireNear(at(10), full, "Removed curve");
    const auto model = project(save(editor));
    require(model.Controllers.empty() && model.Curves.empty() && model.Buses.at(tracks.front()).Properties.empty(), "Removed curve leaves records");

    // A sound on the sheet of the parameter, from 5 on.
    Bank::InstrumentSpec sheet;
    sheet.Waves.push_back({editor.RequireWave(0, 1)});
    sheet.Parameter = parameter;
    sheet.Settings.VolumeDecibels = 6.0205999f;
    sheet.Settings.Trigger = Bank::TriggerCondition{{{parameter, 5, 10}}, false};
    const auto added = editor.AddInstrument(event, sheet);
    require(at(10) > at(0) * 1.5f, "Sheet instrument does not follow its condition");
    requireNear(at(0), full, "Sheet instrument plays outside its condition");
    requireRejected("Used parameter removed", [&] {
        auto copy = editor;
        const auto instruments = project(save(copy)).Timelines.begin()->second.Definition.TimeLocked;
        Bank::InstrumentChanges changes;
        changes.Trigger = Bank::TriggerCondition{{{parameter, 0, 5}}, false};
        copy.SetInstrument(instruments.front().Instrument, changes);
        copy.RemoveParameter(event, parameter);
    });
    editor.RemoveInstrument(event, added);

    const auto other = addEvent(editor, "event:/Shared", 0);
    editor.AttachParameter(other, parameter);
    requireRejected("Parameter attached twice", [&] { editor.AttachParameter(other, parameter); });
    const auto shared = project(save(editor));
    require(shared.Events.at(other).Definition.ParameterIds == shared.Events.at(event).Definition.ParameterIds, "Shared parameter got two numbers");
    editor.RemoveParameter(event, parameter);
    require(project(save(editor)).Parameters.size() == 1, "Shared parameter removed");
    editor.RemoveParameter(other, parameter);
    require(project(save(editor)).Parameters.empty(), "Unused parameter left behind");

    const auto last = editor.AddParameter(event, spec);
    Bank::ParameterChanges changes;
    changes.Labels = std::vector<std::string>{"low", "high"};
    if (version < 139) requireRejected("Labels accepted in an old bank", [&] { editor.SetParameter(last, changes); });
    else {
        editor.SetParameter(last, changes);
        require(project(save(editor)).Parameters.at(last).Labels.size() == 2, "Labels lost");
    }
    changes = {};
    changes.SeekSpeed = 2.0f;
    if (version == 143) requireRejected("Seek speed accepted in FEV 143", [&] { editor.SetParameter(last, changes); });
    else {
        editor.SetParameter(last, changes);
        require(project(save(editor)).Parameters.at(last).SeekSpeed == 2, "Seek speed lost");
    }
    changes = {};
    changes.Default = 11.0f;
    requireRejected("Default outside the range accepted", [&] { editor.SetParameter(last, changes); });
}
void checkMix(std::uint32_t version) {
    auto banks = makeBanks(version);
    {
        // Insert the second bus by hand: project buses come with a master bank.
        Bank::Document document(banks.Bank);
        const auto source = Chunk("RIFF", "FEV " + Chunk("LIST", "PROJ" + Bus(2, 1, "GB", {}, version < 140)));
        const Bank::Document donor(source);
        auto bus = donor.GetProject().Children.front();
        for (auto& child : bus.Children) if (!child.IsList()) child.Data = document.Store(std::string(child.Data));
        auto header = std::string(bus.Require("GBSB").Data);
        header.replace(0, 16, text(secondBus));
        bus.Require("GBSB").Data = document.Store(header);
        document.Insert(document.GetProject().Require("LIST", "GBSS"), 0, bus);
        banks.Bank = document.Serialize();
    }
    auto editor = open(banks);
    const auto event = addEvent(editor, "event:/Mix", 2);
    const auto full = peak(render(save(editor), "event:/Mix", 9600), 1000, 9600);
    editor.SetEventOutput(event, secondBus);
    Bank::BusChanges changes;
    changes.VolumeDecibels = -20.0f;
    editor.SetBus(secondBus, changes);
    requireNear(peak(render(save(editor), "event:/Mix", 9600), 1000, 9600), full * 0.1f, "Bus volume");
    changes.VolumeDecibels = -6.0205999f;
    changes.MaximumInstances = 3;
    changes.Stealing = 1;
    changes.Parent = projectBus;
    editor.SetBus(secondBus, changes);
    const auto model = project(save(editor));
    require(model.Buses.at(secondBus).MaximumInstances == 3 && model.Buses.at(secondBus).StealingMode == 1, "Bus limits lost");
    changes = {};
    changes.Parent = secondBus;
    requireRejected("Bus routed into itself", [&] { editor.SetBus(secondBus, changes); });

    Bank::EventChanges settings;
    settings.MaximumInstances = 1;
    settings.Stealing = 0;
    settings.Priority = 64;
    settings.CooldownSeconds = 0.5f;
    editor.SetEvent(event, settings);
    const auto limited = save(editor);
    const auto stored = project(limited).Events.at(event).Definition;
    require(stored.MaximumInstances == 1 && stored.Stealing == Studio::StealingMode::Reject && stored.LegacyRejectNew && stored.Priority == 64 && stored.CooldownSeconds == 0.5f, "Event settings lost");
    settings = {};
    settings.MinimumDistance = 2.0f;
    settings.MaximumDistance = 50.0f;
    if (version < 137) requireRejected("Distances accepted without a panner", [&] { auto copy = editor; copy.SetEvent(event, settings); });
    else {
        editor.SetEvent(event, settings);
        require(project(save(editor)).Events.at(event).Definition.MaximumDistance == 50, "Distances lost");
    }
}
void checkValidation() {
    const auto banks = makeBanks(142);
    auto editor = open(banks);
    const auto event = addEvent(editor, "event:/Valid", 0);
    const auto base = editor;
    const auto marker = editor.AddLoopRegion(event, 0, 4800);
    const auto model = project(save(editor));
    const auto transition = model.Timelines.begin()->second.Transitions.front().Id;
    Bank::TransitionChanges changes;
    changes.Destination = Bank::ParseGuid("{11111111-2222-4333-8444-555555555555}");
    editor.SetTransition(event, transition, changes);
    requireRejected("Dangling transition saved", [&] { editor.Save(); });
    static_cast<void>(marker);

    // Another bank may define what this one refers to, but not differently.
    const auto saved = save(base);
    const auto other = [&](float volume) {
        auto copy = base;
        Bank::InstrumentChanges change;
        change.VolumeDecibels = volume;
        copy.SetInstrument(firstInstrument(saved, event), change);
        auto bytes = copy.Save();
        bytes[bytes.find("BNKI") + 8] = 6;
        return bytes;
    };
    const auto same = other(0);
    const auto different = other(-3);
    base.Save({same});
    requireRejected("Conflicting banks saved", [&] { base.Save({different}); });
    requireRejected("Unsupported version accepted", [&] { DocumentEditor(Bank::Document(makeBank(144))); });
}
void checkJson() {
    auto editor = open(makeBanks(142));
    const auto ids = Bank::ApplyOperations(editor, R"([
        {"op": "add-event", "as": "e", "path": "event:/Json", "output": "bus:/", "max_instances": 4,
         "instrument": {"wave": {"sample": "short"}, "volume_db": -6}},
        {"op": "add-instrument", "as": "i", "event": "$e", "waves": [{"bank": 0, "sample": 1}, {"wave": {"sample": 2}, "weight": 2}], "start_seconds": 0.1, "play_mode": 0},
        {"op": "add-parameter", "as": "p", "event": "event:/Json", "name": "x", "max": 2},
        {"op": "set-instrument", "instrument": "$i", "condition": [{"parameter": "$p", "min": 0, "max": 1}]},
        {"op": "set-bus", "bus": "$e.track", "volume_db": -1},
        {"op": "set-bus", "bus": "$e.master", "volume_db": -2},
        {"op": "set-instrument", "instrument": "$i", "probability": 100},
        {"op": "clone-event", "event": "$e", "path": "event:/Json \u00e9"}
    ])");
    require(std::count(ids.begin(), ids.end(), '{') == 4 && ids.find("null") != std::string::npos, "Operation results lost");
    const auto banks = save(editor);
    require(length(render(banks, "event:/Json \xc3\xa9", 24000)) == 14400, "JSON operations not applied");
    const auto json = Bank::ExportProject(banks.Bank, banks.Strings);
    for (const auto* part : {"\"path\":\"event:/Json\"", "\"kind\":\"multi\"", "\"output\":\"bus:/\"", "\"volume_db\":-6", "\"start\":4800"}) {
        require(json.find(part) != std::string::npos, std::string("Export lacks ") + part);
    }
    for (const auto* wrong : {"{}", "[{\"op\": \"nothing\"}]", "[{\"op\": \"remove-event\", \"event\": \"event:/None\"}]", "[{\"op\": \"remove-event\", \"event\": \"event:/Json\", \"more\": 1}]",
        "[1", "[{\"op\": \"set-event\", \"event\": \"event:/Json\", \"max_instances\": 1.5}]"}) {
        requireRejected(std::string("Accepted ") + wrong, [&] { auto copy = editor; Bank::ApplyOperations(copy, wrong); });
    }
}
// What FMOD insists on in a bank that was written from nothing.
void checkShape(std::uint32_t version) {
    Bank::SimpleBankOptions options;
    options.Codec = Sound::CodecId::Pcm16;
    options.Version = version;
    const auto bytes = Bank::WriteSimpleBank({{"event:/One", {tone("one", 4800, 1)}}, {"event:/Two", {tone("two", 4800, 1), tone("three", 4800, 2)}, true}}, options);
    const auto model = Studio::ReadProject(bytes);
    const auto& children = model.Structure.Require("LIST", "PROJ").Children;
    std::string order;
    for (const auto& child : children) order += child.Form.empty() ? child.Id : child.Form;
    require(order == "BNKIIBSSGBSSRBSS" + std::string(version < 140 ? "" : "PRTS") + "MBSSBEFXPEFXSEFXSCFXVCASEVTSTLNSPMLSPRMSCTRSCRVSMPGSMUISSPISPRISEVISWAISEFISCMDSSLNSLWVSWAVSSNASMODS"
        "SNDHSTDTSTBLHASHDEL MUTEREFIPLAT", "Collections out of order: " + order);
    for (const auto& child : children) {
        if (child.Id != "LIST") continue;
        std::vector<std::string> ids;
        for (const auto& entry : child.Children) if (entry.Id != "LCNT") {
            const auto& record = entry.Id == "LIST" ? entry.Children.front() : entry;
            ids.emplace_back(record.Data(bytes).substr(0, 16));
        }
        require(std::is_sorted(ids.begin(), ids.end()), "Collection is not sorted: " + child.Form);
    }
    Binary::Reader info(model.Structure.Require("LIST", "PROJ").Require("BNKI").Data(bytes));
    info.Read(24);
    require(info.Unsigned(4) == 2 && info.Unsigned(4) == 7, "Wrong bank information");
    for (const auto& [id, event] : model.Events) {
        const auto& input = model.Buses.at(event.Definition.InputBus);
        require(input.Kind == Studio::BusKind::Input && input.Flags == 1 && model.Buses.at(input.Routing.Bus).Flags == 1, "Event has no input bus into the mixer");
        require(model.Timelines.count(event.Definition.Timeline) && event.Definition.Flags & 0x40, "Event has no timeline or lacks its flags");
        static_cast<void>(id);
    }
}
}
void CheckBankDocument() {
    for (std::uint32_t version = 134; version <= 143; ++version) {
        try {
            checkRoundTrip(version);
            checkEvents(version);
            checkLengths(version);
            checkWaves(version);
            checkTransitions(version);
            checkInstruments(version);
            checkParameters(version);
            checkMix(version);
            checkShape(version);
        } catch (const std::exception& error) {
            throw std::runtime_error("FEV " + std::to_string(version) + ": " + error.what());
        }
    }
    checkSeveralSounds();
    checkValidation();
    checkJson();
}
