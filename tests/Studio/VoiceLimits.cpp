#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "OpenFmod/Studio/Effect/Processor.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <exception>
#include <functional>
#include <memory>
#include <new>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>
// The audio callback must not wait for memory. Counts what it asks for, except
// under sanitizers, which bring allocation functions of their own.
static std::atomic<std::size_t> allocations{0};
#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define OPENFMOD_CHECKS_SANITIZED
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define OPENFMOD_CHECKS_SANITIZED
#endif
#endif
#ifndef OPENFMOD_CHECKS_SANITIZED
void* operator new(std::size_t size) {
    allocations.fetch_add(1, std::memory_order_relaxed);
    if (void* result = std::malloc(size ? size : 1)) return result;
    throw std::bad_alloc();
}
void operator delete(void* memory) noexcept { std::free(memory); }
void operator delete(void* memory, std::size_t) noexcept { std::free(memory); }
#endif
namespace {
using namespace OpenFmod;
using Audio::Graph;
void require(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
// Counts what is read, so that a voice that nobody hears can be told apart.
class Source final : public Audio::IAudioSource {
public:
    Source(std::size_t frames, std::function<float(std::uint64_t)> value, std::shared_ptr<std::size_t> reads)
        : frames(frames), value(std::move(value)), reads(std::move(reads)) {}
    Audio::Format GetFormat() const override { return {48000, 1, frames}; }
    void Seek(std::uint64_t frame) override { position = frame; }
    std::size_t Read(float* samples, std::size_t count) override {
        count = std::min<std::size_t>(count, frames - static_cast<std::size_t>(position));
        for (std::size_t index = 0; index < count; ++index) samples[index] = value(position++);
        *reads += count;
        return count;
    }
private:
    std::uint64_t frames, position{};
    std::function<float(std::uint64_t)> value;
    std::shared_ptr<std::size_t> reads;
};
struct Stage {
    explicit Stage(std::size_t audible, std::size_t total = Audio::VoiceLimits::Unlimited, float silence = 0) : graph(48000) {
        graph.SetSendDelay(256);
        graph.SetVoiceLimits({audible, total, silence});
    }
    std::uint64_t Play(float level, std::uint32_t priority = 128, std::size_t frames = 48000 * 10) {
        const auto bus = graph.AddBus(0);
        graph.SetGain(bus, level);
        graph.SetPriority(bus, priority);
        reads.push_back(std::make_shared<std::size_t>());
        graph.GetMixer(bus).Play(std::make_unique<Source>(frames, [](auto) { return 1.f; }, reads.back()));
        return bus;
    }
    std::vector<float> Render(std::size_t frames = 512) {
        std::vector<float> result(frames * 2);
        for (std::size_t frame = 0; frame < frames; frame += 64) graph.Render(result.data() + 2 * frame, std::min<std::size_t>(64, frames - frame));
        return result;
    }
    bool Heard(std::uint64_t bus) const { return graph.CountVoices(bus).Audible == 1; }
    bool Lives(std::uint64_t bus) const { return graph.CountVoices(bus).Total == 1; }
    Graph graph;
    std::vector<std::shared_ptr<std::size_t>> reads;
};
void checkRanking() {
    Stage loudest(2);
    const auto quiet = loudest.Play(.1f), loud = loudest.Play(.5f), middle = loudest.Play(.3f);
    loudest.Render();
    require(!loudest.Heard(quiet) && loudest.Heard(loud) && loudest.Heard(middle), "The loudest voices are not the ones heard");
    require(loudest.graph.CountVoices().Total == 3 && loudest.graph.CountVoices().Audible == 2, "Voices are miscounted");
    require(!*loudest.reads[0], "A voice that nobody hears was decoded");
    loudest.graph.SetPriority(quiet, 64);
    loudest.Render();
    require(loudest.Heard(quiet) && loudest.Heard(loud) && !loudest.Heard(middle), "Level counts for more than priority");

    // Equal voices keep their places, older ones first. A thousandth decides.
    Stage equal(1);
    const auto older = equal.Play(.5f), newer = equal.Play(.5f);
    equal.Render();
    require(equal.Heard(older) && !equal.Heard(newer), "A newer voice displaced an equal one");
    equal.graph.SetGain(newer, .5005f);
    equal.Render();
    require(equal.Heard(older), "Voices trade places over less than a thousandth");
    equal.graph.SetGain(newer, .502f);
    equal.Render();
    require(equal.Heard(newer), "A louder voice was not heard");
    equal.graph.SetGain(newer, .5f);
    equal.Render();
    require(equal.Heard(newer), "A voice lost its place to an equal one");
    equal.graph.SetPaused(newer, true);
    equal.Render();
    require(equal.Heard(older) && !equal.Heard(newer), "A paused voice kept its place");
    equal.graph.SetPaused(newer, false);
    equal.graph.SetSilent(older, true);
    equal.Render();
    require(equal.Heard(newer), "A voice on a silent bus kept its place");

    // Silent voices leave their places, except the most important.
    Stage silent(2, Audio::VoiceLimits::Unlimited, .01f);
    const auto below = silent.Play(.01f, 1), above = silent.Play(.02f), needed = silent.Play(0, 0);
    silent.Render();
    require(!silent.Heard(below) && silent.Heard(above) && silent.Heard(needed), "The silence level is not applied by priority");

    // Compressed voices share fewer decoders; the places left go to others.
    Stage decoding(4);
    decoding.graph.SetVoiceLimits({4, Audio::VoiceLimits::Unlimited, 0, 2});
    std::vector<std::uint64_t> mixed;
    for (int index = 0; index < 8; ++index) {
        mixed.push_back(decoding.graph.AddBus(0));
        decoding.graph.SetGain(mixed.back(), .9f - .1f * static_cast<float>(index));
        Audio::VoiceSettings settings;
        settings.Compressed = index != 5 && index != 7;
        decoding.graph.GetMixer(mixed.back()).Play(std::make_unique<Source>(480000, [](auto) { return .1f; }, std::make_shared<std::size_t>()), settings);
    }
    for (const bool raised : {false, true}) {
        if (raised) decoding.graph.SetGain(mixed[6], 1);
        decoding.Render();
        for (int index = 0; index < 8; ++index) {
            const bool expected = index == 0 || index == 5 || index == 7 || index == (raised ? 6 : 1);
            require(decoding.Heard(mixed[static_cast<std::size_t>(index)]) == expected, "Compressed voices do not share their decoders by rank");
        }
    }

    // A bus and what it sends elsewhere both count.
    Stage sending(1);
    const auto wet = sending.Play(.3f), dry = sending.Play(.5f);
    auto send = std::make_shared<Graph::Send>();
    send->Destination = sending.graph.AddBus(0);
    send->Gain = 1;
    sending.graph.AddSend(wet, Audio::ProcessingStage::AfterFader, send);
    sending.Render(1024);
    require(sending.Heard(wet) && !sending.Heard(dry), "The level of a voice leaves out its sends");
}
void checkTotal() {
    Stage full(1, 3);
    const auto quiet = full.Play(.1f, 10), equal = full.Play(.5f, 10), last = full.Play(.5f, 10);
    full.Render();
    const auto newcomer = full.Play(1, 200);
    full.Render();
    require(!full.Lives(quiet) && full.Lives(equal) && full.Lives(last) && full.Lives(newcomer), "A new voice did not end the least important");
    const auto next = full.Play(.1f, 10);
    full.Render();
    require(!full.Lives(newcomer) && full.Lives(next), "Priority does not protect a voice from ending");
    full.graph.SetGain(next, .5f);
    full.Render();
    full.Play(.9f, 10);
    full.Render();
    require(full.Lives(equal) && full.Lives(last) && !full.Lives(next), "Of equal voices an older one ended");
}
void checkReturn() {
    // The clip rises steadily: its value tells how far it is.
    const auto run = [](bool interrupted) {
        Stage stage(1);
        const auto bus = stage.graph.AddBus(0);
        const auto reads = std::make_shared<std::size_t>();
        stage.graph.GetMixer(bus).Play(std::make_unique<Source>(96000, [](auto frame) { return static_cast<float>(frame) / 96000; }, reads));
        const auto rival = stage.Play(0);
        // Of no sound of its own, only of rank.
        stage.graph.AddTransform(rival, Audio::ProcessingStage::AfterFader, std::make_shared<Studio::EffectProcessor>([] {
            Studio::Effect fader{};
            fader.Type = 7;
            fader.Parameters = {-80.f, 0.f};
            return fader;
        }(), 48000));
        std::vector<float> out = stage.Render(4096);
        const auto before = *reads;
        if (interrupted) stage.graph.SetPriority(rival, 0);
        const auto away = stage.Render(8192);
        if (interrupted) require(*reads - before <= 1024, "A displaced voice went on decoding");
        out.insert(out.end(), away.begin(), away.end());
        stage.graph.SetPriority(rival, 200);
        const auto back = stage.Render(4096);
        out.insert(out.end(), back.begin(), back.end());
        return out;
    };
    const auto whole = run(false), parted = run(true);
    require(parted[2 * 8000] == 0, "A displaced voice is heard");
    float step = 0;
    for (std::size_t frame = 1; frame < whole.size() / 2; ++frame) step = std::max(step, std::abs(parted[2 * frame] - parted[2 * frame - 2]));
    require(step < .004f, "A voice comes or goes with a click");
    for (std::size_t frame = 12288 + 256 + 64; frame < whole.size() / 2; ++frame)
        require(std::abs(whole[2 * frame] - parted[2 * frame]) < 1e-6f, "A voice returned to another place");
    // It also ends on time.
    Stage ending(1);
    ending.Play(1);
    const auto brief = ending.Play(.5f, 128, 1000);
    ending.Render(960);
    require(ending.Lives(brief), "An unheard voice ended early");
    ending.Render(320);
    require(!ending.Lives(brief), "An unheard voice did not end");
}
// Limits that are not reached change no sample, whatever sleeps meanwhile.
void checkIdentity() {
    const auto run = [](std::size_t limit) {
        Stage stage(limit);
        Studio::Effect equalizer{};
        equalizer.Type = 28;
        equalizer.Parameters = {-10.f, 3.f, -5.f, 400.f, 4000.f, std::int32_t{1}};
        std::vector<std::uint64_t> buses;
        const auto shared = stage.graph.AddBus(0);
        for (int index = 0; index < 6; ++index) {
            const auto outer = stage.graph.AddBus(0), inner = stage.graph.AddBus(outer);
            stage.graph.AddTransform(outer, Audio::ProcessingStage::BeforeFader, std::make_shared<Studio::EffectProcessor>(equalizer, 48000));
            auto send = std::make_shared<Graph::Send>();
            send->Destination = shared;
            send->Gain = .5f;
            stage.graph.AddSend(outer, Audio::ProcessingStage::AfterFader, send);
            buses.push_back(inner);
        }
        std::vector<float> out;
        for (std::size_t round = 0; round < 40; ++round) {
            if (round % 7 < 3) stage.graph.GetMixer(buses[round * 5 % 6]).Play(std::make_unique<Source>(700 + 90 * round,
                [round](auto frame) { return std::sin(static_cast<float>(frame) * (.01f + .003f * static_cast<float>(round))); }, std::make_shared<std::size_t>()));
            stage.graph.SetPaused(buses[2], round % 9 == 4);
            stage.graph.SetGain(buses[round % 6], .1f * static_cast<float>(1 + round % 10));
            const auto part = stage.Render(320);
            out.insert(out.end(), part.begin(), part.end());
        }
        return out;
    };
    const auto free = run(Audio::VoiceLimits::Unlimited), roomy = run(1000);
    for (std::size_t index = 0; index < free.size(); ++index) require(std::abs(free[index] - roomy[index]) <= 2e-6f, "Limits out of reach changed the sound");
}
// Choosing among many voices, and ending some for others, takes no memory once
// there has been room for as many before.
void checkMemory() {
    Stage stage(4, 24);
    std::size_t asked = 0;
    std::vector<float> out(512);
    for (int round = 0; round < 60; ++round) {
        for (int index = 0; index < 8; ++index) stage.Play(.01f * static_cast<float>(1 + (round * 7 + index * 3) % 50), 128, 48000);
        for (int block = 0; block < 6; ++block) {
            const auto before = allocations.load();
            const auto ranked = stage.graph.GetRanking();
            stage.graph.Render(out.data(), 256);
            require(stage.graph.GetRanking() != ranked, "A mix block passed without a choice of voices");
            // Buses begun in this round get their buffers in its first block.
            if (round >= 20 && block) asked += allocations.load() - before;
        }
        require(stage.graph.CountVoices().Total <= 24 && stage.graph.CountVoices().Audible == 4, "The limits do not hold under load");
    }
    require(!asked, "Rendering with voice limits allocates memory");

    // The block in which voices end for new ones, on buses that are in use.
    Stage crowded(4, 24);
    crowded.graph.SetVoiceLimits({4, 24, 0, 1});
    std::vector<std::uint64_t> buses;
    for (int index = 0; index < 24; ++index) buses.push_back(crowded.Play(.01f * static_cast<float>(1 + index)));
    for (int block = 0; block < 8; ++block) crowded.graph.Render(out.data(), 256);
    for (int round = 0; round < 40; ++round) {
        for (int index = 0; index < 6; ++index) crowded.graph.GetMixer(buses[static_cast<std::size_t>((round * 5 + index) % 24)])
            .Play(std::make_unique<Source>(480000, [](auto) { return .1f; }, crowded.reads.front()));
        const auto before = allocations.load();
        crowded.graph.Render(out.data(), 256);
        if (round >= 30) require(allocations.load() == before, "Ending voices for new ones allocates memory");
        require(crowded.graph.CountVoices().Total == 24, "New voices did not end others");
    }
}
// Mixers of a synchronized graph may be used beside its rendering.
void checkThreads() {
    Stage stage(3, 12);
    constexpr std::size_t count = 8;
    std::vector<Audio::Mixer*> mixers;
    for (std::size_t index = 0; index < count; ++index) {
        const auto bus = stage.graph.AddBus(0);
        stage.graph.SetGain(bus, .1f + .1f * static_cast<float>(index));
        mixers.push_back(&stage.graph.GetMixer(bus));
    }
    std::atomic<bool> done{false};
    std::atomic<std::size_t> blocks{0};
    std::exception_ptr failure;
    std::thread player([&] {
        try {
            const auto reads = std::make_shared<std::size_t>();
            std::vector<std::pair<std::size_t, std::uint64_t>> playing;
            for (std::size_t step = 0; step < 4000 || blocks < 200; ++step) {
                const auto place = step * 5 % count;
                auto& mixer = *mixers[place];
                const auto voice = mixer.Play(std::make_unique<Source>(200 + step % 3000, [](auto) { return .1f; }, reads));
                mixer.IsPlaying(voice);
                mixer.SetGain(.5f + .1f * static_cast<float>(step % 5));
                mixer.SetPitch(step % 2 ? 1.f : 1.5f);
                playing.emplace_back(place, voice);
                if (playing.size() > 20) {
                    const auto [old, id] = playing.front();
                    playing.erase(playing.begin());
                    mixers[old]->IsPlaying(id);
                    mixers[old]->Stop(id);
                    mixers[old]->FramesUntilNextEnd();
                }
            }
        } catch (...) { failure = std::current_exception(); }
        done = true;
    });
    std::vector<float> out(256);
    while (!done) {
        stage.graph.Render(out.data(), 128);
        const auto voices = stage.graph.CountVoices();
        static_cast<void>(voices);
        ++blocks;
    }
    player.join();
    if (failure) std::rethrow_exception(failure);
    stage.graph.Render(out.data(), 128);
    require(stage.graph.CountVoices().Total <= 12 && stage.graph.CountVoices().Audible <= 3, "The limits do not hold for voices of another thread");
}
void checkEvents() {
    using namespace Studio;
    const auto project = [] {
        Project result{};
        result.Id = {1};
        const auto addBus = [&](Bank::Guid id, BusKind kind) -> Bus& {
            auto& bus = result.Buses[id];
            bus.Id = id;
            bus.Kind = kind;
            bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            return bus;
        };
        addBus({2}, BusKind::Master);
        // A tone of priority 0 and 0.4 s of another of priority 128 with markers.
        for (const unsigned char base : {10, 20}) {
            addBus({base}, BusKind::Group).Routing.Bus = {2};
            auto& instrument = result.Instruments[{static_cast<unsigned char>(base + 1)}];
            instrument.Definition.Id = {static_cast<unsigned char>(base + 1)};
            instrument.Definition.Source = ProgrammerInstrument{base == 10 ? "long" : "short"};
            instrument.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
            instrument.Settings.Routing.Bus = {base};
            instrument.Settings.MaximumInstances = 100;
            auto& event = result.Events[{static_cast<unsigned char>(base + 2)}].Definition;
            event.Id = {static_cast<unsigned char>(base + 2)};
            event.InputBus = {2};
            event.MasterBus = {base};
            event.MaximumInstances = 100;
            event.Priority = base == 10 ? 0 : 128;
            event.Flags = 0x1800;
        }
        result.Events.at({12}).Definition.Instruments = {{11}};
        auto& timeline = result.Timelines[{30}];
        timeline.Definition.Id = {30};
        ScheduledInstrument place{};
        place.Instrument = {21};
        place.Start = 0;
        place.Duration = 19200;
        timeline.Definition.TimeLocked.push_back(place);
        for (const std::uint32_t at : {4800u, 14400u}) {
            NamedMarker marker{};
            marker.Name = at == 4800 ? "a" : "b";
            marker.Position = at;
            timeline.Definition.Markers.push_back(marker);
        }
        result.Events.at({22}).Definition.Timeline = {30};
        return result;
    };
    struct Trace { std::vector<std::size_t> Ends; std::vector<std::string> Marks; std::vector<std::uint32_t> Places; std::size_t Heard{}; };
    const auto run = [&](std::size_t audible, std::size_t total) {
        System system(48000);
        system.LoadBank(project());
        system.SetVoiceLimits({audible, total, 0});
        system.SetProgrammerSoundFactory([](const auto& name) {
            auto pcm = std::make_shared<Audio::PcmData>();
            const std::uint64_t frames = name == "long" ? 48000 : 19200;
            pcm->Layout = {48000, 2, frames};
            pcm->Samples.assign(static_cast<std::size_t>(frames) * 2, .5f);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto front = system.CreateInstance({12});
        front->Start();
        std::vector<std::shared_ptr<EventInstance>> crowd;
        for (int index = 0; index < 20; ++index) crowd.push_back(system.CreateInstance({22}));
        for (auto& event : crowd) event->Start();
        Trace trace;
        trace.Ends.assign(crowd.size(), 0);
        std::vector<float> out(2 * 1024);
        for (std::size_t block = 1; block <= 40; ++block) {
            system.Render(out.data(), 1024);
            if (block == 5) trace.Heard = front->CountVoices().Audible * 100 + system.CountVoices().Audible;
            for (std::size_t index = 0; index < crowd.size(); ++index) {
                for (const auto& marker : crowd[index]->ConsumeMarkers()) trace.Marks.push_back(marker.Name + std::to_string(index));
                if (!trace.Ends[index] && !crowd[index]->IsPlaying()) trace.Ends[index] = block;
            }
            trace.Places.push_back(crowd.back()->GetTimelinePosition());
        }
        require(std::count(trace.Ends.begin(), trace.Ends.end(), std::size_t{0}) == 0, "An event did not end");
        return trace;
    };
    const auto free = run(Audio::VoiceLimits::Unlimited, Audio::VoiceLimits::Unlimited);
    require(free.Heard == 121 && free.Marks.size() == 40, "Events without limits are not all heard");
    const auto few = run(4, Audio::VoiceLimits::Unlimited);
    require(few.Heard == 104, "The limit does not hold across events, or left out the most important");
    require(few.Marks == free.Marks && few.Places == free.Places, "An unheard event lost its markers or its place");
    for (std::size_t index = 0; index < few.Ends.size(); ++index)
        require(few.Ends[index] == free.Ends[index], "An unheard event ended at another time");
    // Events whose voices were ended for new ones still play to their end.
    const auto stolen = run(4, 8);
    require(stolen.Heard == 104 && stolen.Marks == free.Marks && stolen.Ends == free.Ends, "An event without voices lost its time");

    // Banks come and go while events are unheard; a stop reaches those as well.
    System system(48000);
    system.SetVoiceLimits({2, 8, 0});
    system.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {48000, 2, 48000};
        pcm->Samples.assign(96000, .5f);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    std::vector<float> out(2 * 1024);
    for (int round = 0; round < 3; ++round) {
        system.LoadBank(project());
        std::vector<std::shared_ptr<EventInstance>> crowd;
        for (int index = 0; index < 12; ++index) {
            crowd.push_back(system.CreateInstance({22}));
            crowd.back()->Start();
        }
        for (int block = 0; block < 4; ++block) system.Render(out.data(), 1024);
        const auto count = system.CountVoices();
        require(count.Audible == 2 && count.Total == 8, "A bank loaded again plays by other limits");
        for (int index = 0; index < 6; ++index) crowd[static_cast<std::size_t>(index)]->Stop(false);
        for (int block = 0; block < 2; ++block) system.Render(out.data(), 1024);
        for (int index = 0; index < 12; ++index)
            require(crowd[static_cast<std::size_t>(index)]->IsPlaying() == (index >= 6), "A stop did not reach an unheard event");
        system.UnloadBank({1});
        system.Render(out.data(), 1024);
        require(!system.CountVoices().Total && !system.CountVoices().Audible, "Voices outlived their bank");
        for (const auto& event : crowd) require(!event->IsPlaying(), "An unheard event outlived its bank");
    }
}
}
void CheckVoiceLimits() {
    checkRanking();
    checkTotal();
    checkReturn();
    checkIdentity();
    checkMemory();
    checkThreads();
    checkEvents();
}
