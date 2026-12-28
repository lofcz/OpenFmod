#include "OpenFmod/Studio/Playback/Multi.hpp"
#include <stdexcept>
#include <string>
namespace {
using namespace OpenFmod;
using namespace OpenFmod::Studio;
struct Voices {
    std::vector<double> Starts;
    std::vector<double> Stops;
    std::vector<SoundStart> Offsets;
    double Now{};
    double Length{1e9};
    float Pitch{};
};
class Voice final : public IPlayback {
public:
    explicit Voice(Voices& voices) : voices(voices) {}
    void Start(const SoundStart& start, const AutomationInput&) override {
        voices.Starts.push_back(voices.Now);
        voices.Offsets.push_back(start);
        playing = true;
    }
    void Update(const AutomationInput&, double milliseconds, float, float pitch) override {
        voices.Pitch = pitch;
        if (milliseconds >= voices.Length) playing = false;
    }
    void Stop(bool, double) override { voices.Stops.push_back(voices.Now); playing = false; }
    void End(bool, double) override {}
    bool IsPlaying() const override { return playing; }
private:
    Voices& voices;
    bool playing{};
};
void require(const std::vector<double>& actual, const std::vector<double>& expected, const char* message) {
    if (actual == expected) return;
    std::string found;
    for (const auto value : actual) found += ' ' + std::to_string(value);
    throw std::runtime_error(message + (':' + found));
}
struct Setup {
    ScatterSettings Scatter{4, 0, 0.0625f, 0.1875f, 0, 100, 0, 0};
    float Semitones{};
    // Added to the rate until this time.
    float LateRate{};
    float LateMilliseconds{};
    bool Finishes{};
};
void play(const Setup& setup, Voices& voices, double duration, float parentPitch = 1) {
    Project project{};
    project.Id = {9};
    auto& child = project.Instruments[{2}];
    child.Definition = {{2}, SilenceInstrument{1}};
    auto& model = project.Instruments[{1}];
    model.Definition = {{1}, MultiInstrument{setup.Scatter}};
    model.Settings.Properties = {{0, 0.f}, {1, setup.Semitones}};
    model.Variants = Playlist{0, 1, {{{2}, 1}}};
    if (setup.LateRate != 0) {
        // A modulated rate that steps when the envelope's hold ends.
        Envelope envelope{};
        envelope.Peak = 0;
        envelope.HoldMilliseconds = setup.LateMilliseconds;
        envelope.Sustain = setup.LateRate;
        project.Modulators[{3}].Definition = {{3}, {1}, 22, 0, envelope};
        Property rate{};
        rate.Id = 22;
        rate.Modulators = {{3}};
        model.Properties.emplace(22, rate);
    }
    Library library;
    library.Load(project);
    const AutomationBindings bindings(library, Event{});
    auto cursor = std::make_shared<PlaylistCursor>(*library.Require<Instrument>({1}).Variants, std::vector<bool>{false});
    MultiPlayback playback(library, {1}, bindings, [] { return 0.5f; }, cursor,
        [&](const auto&) { return std::make_unique<Voice>(voices); });
    playback.Start({}, {});
    for (voices.Now = 12.5; voices.Now <= duration; voices.Now += 12.5) playback.Update({}, voices.Now, 1, parentPitch);
    if (playback.IsPlaying() == setup.Finishes) throw std::runtime_error(setup.Finishes ? "Scatterer goes on after its last sound" : "Scatterer finished during its trigger");
}
}
void CheckScatter() {
    // Every interval is 125 ms here, the middle of 0.0625 to 0.1875 seconds,
    // and every update 12.5 ms.
    {
        Voices voices;
        play({}, voices, 312.5);
        require(voices.Starts, {0, 125, 250}, "Scatter intervals are not in seconds");
    }
    {
        Setup setup;
        setup.Scatter.SpawnRate = 200;
        Voices voices;
        play(setup, voices, 200);
        require(voices.Starts, {0, 62.5, 125, 187.5}, "Spawn rate did not speed up a scatterer");
    }
    {
        Setup setup;
        setup.Semitones = 12;
        Voices voices;
        play(setup, voices, 137.5);
        require(voices.Starts, {0, 62.5, 125}, "Instrument pitch did not speed up a scatterer");
        if (voices.Pitch != 2) throw std::runtime_error("Scattered voice lost its instrument pitch");
    }
    {
        // Nothing starts at a rate of zero, not even the first voice. The
        // first one is due as soon as the rate rises.
        Setup setup;
        setup.Scatter.SpawnRate = 0;
        setup.LateRate = 100;
        setup.LateMilliseconds = 250;
        Voices voices;
        play(setup, voices, 525);
        require(voices.Starts, {250, 375, 500}, "Scatterer did not wait for its spawn rate");
    }
    {
        // A countdown under way keeps its progress when the rate changes.
        Setup setup;
        setup.LateRate = -100;
        setup.LateMilliseconds = 187.5;
        Voices voices;
        play(setup, voices, 1250);
        require(voices.Starts, {0, 125}, "Scatterer went on at a rate of zero");
        setup.LateRate = 100;
        Voices faster;
        play(setup, faster, 325);
        // Half an interval is left at 187.5, which then takes 31.25 ms.
        require(faster.Starts, {0, 125, 225, 287.5}, "Rate change did not affect the running countdown");
    }
    {
        // Full and not allowed to steal: turns are missed, not postponed.
        Setup setup;
        setup.Scatter.MaxVoices = 1;
        Voices voices;
        voices.Length = 162.5;
        play(setup, voices, 562.5);
        require(voices.Starts, {0, 250, 500}, "Full scatterer did not skip its turn");
        require(voices.Stops, {}, "Full scatterer stole a voice");
    }
    {
        Setup setup;
        setup.Scatter.MaxVoices = 2;
        setup.Scatter.Mode = 2;
        Voices voices;
        play(setup, voices, 437.5);
        require(voices.Starts, {0, 125, 250, 375}, "Full scatterer did not start a voice in place of its oldest");
        require(voices.Stops, {250, 375}, "Scatterer did not steal its oldest voice");
    }
    {
        // Zero interval must not spawn duplicate voices at t = 0 or on repeated zero-elapsed updates.
        Project project{};
        project.Id = {10};
        auto& child = project.Instruments[{2}];
        child.Definition = {{2}, SilenceInstrument{1}};
        auto& model = project.Instruments[{1}];
        model.Definition = {{1}, MultiInstrument{ScatterSettings{8, 0, 0, 0, 0, 100, 0, 0}}};
        model.Settings.Properties = {{0, 0.f}, {1, 0.f}};
        model.Variants = Playlist{0, 1, {{{2}, 1}}};
        Library library;
        library.Load(project);
        const AutomationBindings bindings(library, Event{});
        auto cursor = std::make_shared<PlaylistCursor>(*library.Require<Instrument>({1}).Variants, std::vector<bool>{false});
        Voices voices;
        MultiPlayback playback(library, {1}, bindings, [] { return 0.0f; }, cursor,
            [&](const auto&) { return std::make_unique<Voice>(voices); });
        playback.Start({}, {});
        playback.Update({}, 0);
        playback.Update({}, 0);
        voices.Now = 12.5;
        playback.Update({}, 12.5);
        playback.Update({}, 12.5);
        require(voices.Starts, {0, 12.5}, "Zero-interval scatterer spawned duplicates on zero-elapsed updates");
    }
    {
        // A pending start offset is retained while SpawnRate is zero and applied to the first spawned voice only.
        Project project{};
        project.Id = {11};
        auto& child = project.Instruments[{2}];
        child.Definition = {{2}, SilenceInstrument{1}};
        auto& model = project.Instruments[{1}];
        model.Definition = {{1}, MultiInstrument{ScatterSettings{4, 0, 0.0625f, 0.1875f, 0, 0, 0, 0}}};
        model.Settings.Properties = {{0, 0.f}, {1, 0.f}};
        model.Variants = Playlist{0, 1, {{{2}, 1}}};
        Envelope envelope{};
        envelope.Peak = 0;
        envelope.HoldMilliseconds = 250;
        envelope.Sustain = 100;
        project.Modulators[{3}].Definition = {{3}, {1}, 22, 0, envelope};
        Property rate{};
        rate.Id = 22;
        rate.Modulators = {{3}};
        model.Properties.emplace(22, rate);
        Library library;
        library.Load(project);
        const AutomationBindings bindings(library, Event{});
        auto cursor = std::make_shared<PlaylistCursor>(*library.Require<Instrument>({1}).Variants, std::vector<bool>{false});
        Voices voices;
        MultiPlayback playback(library, {1}, bindings, [] { return 0.5f; }, cursor,
            [&](const auto&) { return std::make_unique<Voice>(voices); });
        playback.Start({480, 25.0f, 0}, {});
        for (voices.Now = 12.5; voices.Now <= 400; voices.Now += 12.5) playback.Update({}, voices.Now);
        require(voices.Starts, {250, 375}, "Delayed scatterer did not spawn at expected times");
        if (voices.Offsets.size() != 2 || voices.Offsets[0].OffsetTicks != 480 || voices.Offsets[0].OffsetPercent != 25.0f
            || voices.Offsets[1].OffsetTicks != 0 || voices.Offsets[1].OffsetPercent != 0.0f) {
            throw std::runtime_error("Scatterer lost pending start offset while SpawnRate was zero");
        }
    }
    {
        // It ends with the last of its sounds.
        Setup setup;
        setup.Scatter.SpawnTotal = 2;
        setup.Finishes = true;
        Voices voices;
        voices.Length = 100;
        play(setup, voices, 562.5);
        require(voices.Starts, {0, 125}, "Scatterer spawned more than its total");
        // No limit, whatever stands for it.
        setup.Finishes = false;
        for (const std::uint32_t total : {0u, 33u, 0x7fffffffu}) {
            setup.Scatter.SpawnTotal = total;
            Voices endless;
            endless.Length = 100;
            play(setup, endless, 4600);
            if (endless.Starts.size() != 37) throw std::runtime_error("Unlimited scatterer stopped");
        }
    }
    {
        Setup setup;
        setup.Scatter.Mode = 1;
        Voices voices;
        try { play(setup, voices, 12.5); }
        catch (const FormatError&) { return; }
        throw std::runtime_error("Unknown scatter voice limit accepted");
    }
}
