#include "OpenFmod/Studio/Playback/Multi.hpp"
#include "OpenFmod/Studio/Event/Playback/Instruments.hpp"
#include "../../Data/EventControl.hpp"
#include "../../Data/Bank.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Studio/Playback/Sound.hpp"
#include "OpenFmod/Studio/Playback/PlaylistState.hpp"
#include "../../Data/Writer.hpp"
#include <stdexcept>
#include "OpenFmod/Audio/PcmSource.hpp"
namespace {
std::string instrument(unsigned char id, bool multi, unsigned mode, bool empty, bool programmer = false, bool onEnd = false, float begin = 0) {
    using namespace TestData;
    std::string settings(80, '\0');
    std::string probability;
    AppendFloat(probability, 100);
    settings.replace(36, 4, probability);
    Append(settings, 1, 4);
    Append(settings, 24, 2);
    settings.append(24, '\0');
    if (id != 2) settings[86] = 11;
    settings.append(16, '\0');
    std::string share;
    AppendFloat(share, begin);
    settings.replace(118, 4, share);
    Append(settings, onEnd ? 4 : 0, 4);
    if (onEnd) Append(settings, 3, 4);
    std::string identity(16, '\0');
    identity[0] = static_cast<char>(id);
    if (programmer) { Append(identity, 4, 2); identity += "tone"; }
    else if (!multi) AppendFloat(identity, 7);
    auto body = std::string(programmer ? "PRIT" : multi ? "MUIT" : "SLNI") + Chunk("INST", settings)
        + Chunk(programmer ? "PRIB" : multi ? "MUIB" : "SLNB", identity) + Chunk("LIST", "PRPS" + Chunk("LCNT", std::string(4, '\0')));
    if (multi) {
        std::string playlist;
        Append(playlist, mode, 4);
        Append(playlist, 1, 4);
        Append(playlist, empty ? 0 : 3, 2);
        if (!empty) {
        Append(playlist, 20, 2);
        std::string child(16, '\0');
        child[0] = 2;
        playlist += child;
        AppendFloat(playlist, 1);
        }
        body += Chunk("PLST", playlist);
    }
    return Chunk("LIST", body);
}
std::string event(unsigned char id, unsigned char source, unsigned maximum, unsigned stealing, float cooldown, unsigned flags) {
    using namespace TestData;
    std::string bytes(80, '\0');
    bytes[0] = static_cast<char>(id);
    bytes[64] = 11;
    Append(bytes, maximum, 4);
    Append(bytes, 128, 4);
    Append(bytes, 0, 5);
    Append(bytes, 1, 2);
    Append(bytes, 0, 4);
    AppendFloat(bytes, 0);
    Append(bytes, stealing, 4);
    AppendFloat(bytes, cooldown);
    Append(bytes, flags, 4);
    Append(bytes, 1, 2);
    Append(bytes, 0, 2);
    Append(bytes, 3, 2);
    Append(bytes, 16, 2);
    std::string instrument(16, '\0');
    instrument[0] = static_cast<char>(source);
    bytes += instrument;
    AppendFloat(bytes, 0);
    AppendFloat(bytes, 0);
    return Chunk("LIST", "EVNT" + Chunk("EVTB", bytes) + Chunk("LIST", "PRPS" + Chunk("LCNT", std::string(4, '\0'))));
}
std::string bank(unsigned mode = 0, bool empty = false, unsigned maximum = 4, unsigned stealing = 2, float cooldown = 0, unsigned flags = 0x1800, bool onEnd = false, std::array<float, 3> begin = {}) {
    using namespace TestData;
    std::string version;
    Append(version, 142, 4);
    std::string count;
    Append(count, 1, 4);
    auto body = std::string("PROJ") + Chunk("BNKI", std::string(16, '\0')) + Chunk("SNDH", {}) + Chunk("STDT", {}) + Chunk("LIST", "WAVS");
    body += Chunk("LIST", "MUIS" + Chunk("LCNT", count) + instrument(1, true, mode, empty, false, false, begin[0]));
    body += Chunk("LIST", "SLNS" + Chunk("LCNT", count) + instrument(2, false, mode, empty, false, false, begin[1]));
    body += Chunk("LIST", "PRIS" + Chunk("LCNT", count) + instrument(3, false, mode, empty, true, onEnd, begin[2]));
    body += Chunk("LIST", "MBSS" + Chunk("LCNT", count) + Bus(11, 0, "MB"));
    std::string events;
    Append(events, 2, 4);
    body += Chunk("LIST", "EVTS" + Chunk("LCNT", events) + event(4, 1, maximum, stealing, cooldown, flags) + event(5, 3, maximum, stealing, cooldown, flags));
    return Chunk("RIFF", "FEV " + Chunk("FMT ", version) + Chunk("LIST", body));
}
}
void CheckMultiPlayback() {
    using namespace OpenFmod;
    using namespace OpenFmod::Studio;
    Library library;
    library.Load(bank());
    SourceLibrary sources(library);
    AutomationBindings bindings(library, Event{});
    Bank::Guid id{};
    id[0] = 1;
    auto run = [&](std::size_t block) {
        Audio::Mixer mixer(1000);
        auto cursor = std::make_shared<PlaylistCursor>(*library.Require<Instrument>(id).Variants, std::vector<bool>{true});
        std::size_t created = 0;
        MultiPlayback playback(library, id, bindings, [] { return 0.5f; }, cursor, [&](const auto& child) {
            ++created;
            return std::make_unique<SoundPlayback>(library, sources, mixer, child, bindings, [] { return 0.5f; }, 1000);
        });
        playback.Start({0, 0, 2}, {});
        std::uint64_t position = 0;
        std::vector<float> output(block * 2);
        while (playback.IsPlaying()) {
            const auto frames = std::min<std::uint64_t>(block, mixer.FramesUntilNextEnd().value_or(block));
            if (!frames || position > 100) throw std::runtime_error("Playlist stalled at its audio boundary");
            mixer.Render(output.data(), frames);
            position += frames;
            playback.Update({}, static_cast<double>(position));
        }
        if (position != 21 || created != 3) throw std::runtime_error("Playlist repeats introduced a gap or lost an entry");
        playback.Stop(true, static_cast<double>(position));
    };
    run(1);
    run(64);
    // An instrument may begin at a share of its length. A playlist hands its own
    // to the first entry alone; the entry's own counts at each of its starts.
    for (const auto& [begin, expected] : {std::pair{std::array{50.0f, 0.0f, 0.0f}, 18u}, {{0, 50, 0}, 12u}, {{50, 30, 0}, 12u}, {{0, -5, 0}, 21u}}) {
        Library shifted;
        shifted.Load(bank(0, false, 4, 2, 0, 0x1800, false, begin));
        SourceLibrary shiftedSources(shifted);
        Audio::Mixer mixer(1000);
        MultiPlayback playback(shifted, id, bindings, [] { return 0.5f; }, std::make_shared<PlaylistCursor>(*shifted.Require<Instrument>(id).Variants, std::vector<bool>{true}), [&](const auto& child) {
            return std::make_unique<SoundPlayback>(shifted, shiftedSources, mixer, child, bindings, [] { return 0.5f; }, 1000);
        });
        playback.Start({0, 0, 2}, {});
        std::array<float, 2> output{};
        unsigned position = 0;
        while (playback.IsPlaying() && position < 100) {
            mixer.Render(output.data(), 1);
            playback.Update({}, ++position);
        }
        if (position != expected) throw std::runtime_error("Instrument ignored the share of its length to begin at");
    }
    Audio::Mixer endingMixer(1000);
    SoundPlayback ending(library, sources, endingMixer, Bank::Guid{2}, bindings, [] { return 0.5f; }, 1000);
    ending.Start({0, 0, -1}, {});
    std::array<float, 14> endingOutput{};
    endingMixer.Render(endingOutput.data(), 3);
    ending.End(false, 3);
    if (endingMixer.FramesUntilNextEnd() != 4) throw std::runtime_error("Asynchronous instrument end cut its active iteration");
    endingMixer.Render(endingOutput.data(), 4);
    if (ending.IsPlaying()) throw std::runtime_error("Asynchronous instrument end kept looping");
    Audio::Mixer scheduledMixer(1000);
    TestData::EventControl commands;
    PlaylistState playlists(library);
    InstrumentFactory factory(library, sources, bindings, playlists, [] { return 0.5f; }, 1000,
        [&](const auto&) -> Audio::Mixer& { return scheduledMixer; },
        [](auto&&...) -> std::unique_ptr<IEventVoice> { throw std::runtime_error("Unexpected nested event"); }, commands);
    EventInstruments scheduled(library, bindings, factory, [] { return 0.0f; }, [](auto tick, auto, auto) { return tick; });
    const TimelineTrigger first{1, 0, false};
    const TimelineTrigger second{1, 1, false};
    scheduled.Activate(first, id, 0, {}, 0);
    scheduled.Update({}, 0);
    scheduled.Activate(second, id, 0, {}, 0);
    if (scheduled.NextStart()) throw std::runtime_error("Instrument instance limit accepted an overlapping launch");
    scheduled.Update({}, 0);
    scheduledMixer.Render(endingOutput.data(), 3);
    scheduled.Update({}, 144);
    scheduled.Deactivate(first, 144);
    scheduled.Deactivate(second, 144);
    if (scheduledMixer.FramesUntilNextEnd() != 4) throw std::runtime_error("Timeline end cut asynchronous playlist audio");
    scheduledMixer.Render(endingOutput.data(), 4);
    scheduled.Update({}, 336);
    if (scheduled.IsPlaying()) throw std::runtime_error("Scheduled playlist did not finish");
    Audio::Mixer programmerMixer(1000);
    Bank::Guid programmerId{};
    programmerId[0] = 3;
    bool supplied = false;
    SoundPlayback programmer(library, sources, programmerMixer, programmerId, bindings, [] { return 0.5f; }, 1000,
        [&](const std::string& name) {
            if (name != "tone") throw std::runtime_error("Programmer instrument changed its resource name");
            supplied = true;
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 4};
            pcm->Samples = {1, 1, 2, 2, 3, 3, 4, 4};
            return std::make_unique<Audio::PcmSource>(pcm);
        });
    programmer.Start({48, 0, 0}, {});
    std::array<float, 6> pcm{};
    programmerMixer.Render(pcm.data(), 3);
    if (!supplied || pcm != std::array<float, 6>{0, 0, 3.0f / 4096, 3.0f / 4096, 16.0f / 4096, 16.0f / 4096} || programmer.IsPlaying()) {
        throw std::runtime_error("Programmer audio source was not rendered with its requested offset");
    }
    System published(1000);
    published.LoadBank(bank(0, false, 4, 2, 0, 0x1801));
    if (published.GetEvents().size() != 2 || published.GetEvents(Bank::Guid{}).size() != 2) throw std::runtime_error("Public bank events were not enumerated");
    System runtime(1000);
    runtime.LoadBank(bank());
    if (!runtime.GetEvents().empty() || !runtime.GetEvents(Bank::Guid{}).empty()) throw std::runtime_error("Private nested events were published");
    runtime.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 4};
        pcm->Samples = {1, 1, 2, 2, 3, 3, 4, 4};
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto instance = runtime.CreateInstance(Bank::Guid{5});
    instance->SetMix(0.5f, 1);
    instance->Start();
    std::array<float, 12> rendered{};
    runtime.Render(rendered.data(), 6);
    if (instance->IsPlaying() || rendered != std::array<float, 12>{0, 0, 1.0f / 4096, 1.0f / 4096, 6.0f / 4096, 6.0f / 4096, 18.0f / 4096, 18.0f / 4096, 0, 0}) {
        throw std::runtime_error("Runtime event lost routing, gain, audio or natural completion");
    }
    // Half of four frames in, only the last two are heard.
    System shifted(1000);
    shifted.LoadBank(bank(0, false, 4, 2, 0, 0x1800, false, {0, 0, 50}));
    shifted.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 4};
        pcm->Samples = {1, 1, 2, 2, 3, 3, 4, 4};
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto late = shifted.CreateInstance(Bank::Guid{5});
    late->Start();
    std::array<float, 8> tail{};
    shifted.Render(tail.data(), 4);
    if (late->IsPlaying() || tail[0] != 0 || tail[2] != 4.0f / 4096 || tail[4] != 0) throw std::runtime_error("Sound did not begin at its share of the clip");
    instance->Start();
    instance->Stop(true);
    runtime.Render(rendered.data(), 6);
    for (auto value : rendered) if (value != 0) throw std::runtime_error("Stopped runtime event emitted audio");
    for (unsigned policy = 0; policy <= 2; ++policy) {
        System limited(1000);
        limited.LoadBank(bank(0, false, 1, policy));
        auto first = limited.CreateInstance(Bank::Guid{4});
        auto second = limited.CreateInstance(Bank::Guid{4});
        first->Start();
        second->Start();
        if (!first->IsPlaying() || (first->GetState() == PlaybackState::Stopping) != (policy == 2) || second->IsPlaying() != (policy != 0)) throw std::runtime_error("Event polyphony policy was not applied");
    }
    // A full event also refuses an instance that is quieter or further away
    // than all that play. An equal one replaces the older.
    for (const auto mode : {3u, 4u}) for (const auto change : {-1, 0, 1}) {
        System limited(1000);
        limited.LoadBank(bank(0, false, 1, mode));
        auto first = limited.CreateInstance(Bank::Guid{4});
        auto second = limited.CreateInstance(Bank::Guid{4});
        const auto place = [&](EventInstance& instance, float rank) {
            if (mode == 3) instance.SetMix(rank, 1);
            else instance.GetDetails().Routing->ListenerDistance = 10 - rank;
        };
        place(*first, 2);
        place(*second, 2.0f + change);
        first->Start();
        second->Start();
        const bool accepted = change >= 0;
        if ((first->GetState() == PlaybackState::Stopping) != accepted || second->IsPlaying() != accepted) throw std::runtime_error("A full event ignored the rank of a new instance");
    }
    // One that fades out holds no place, even where a full event refuses.
    System fading(1000);
    fading.LoadBank(bank(0, false, 1, 0));
    auto leaving = fading.CreateInstance(Bank::Guid{4});
    auto entering = fading.CreateInstance(Bank::Guid{4});
    leaving->Start();
    leaving->Stop(false);
    entering->Start();
    if (!entering->IsPlaying()) throw std::runtime_error("A fading instance kept its place in a full event");
    // Only the loudest are heard, the newest of equal ones; the rest run on.
    System crowded(1000);
    crowded.LoadBank(bank(0, false, 1, 1));
    crowded.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 1000};
        pcm->Samples.assign(2000, 1);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto older = crowded.CreateInstance(Bank::Guid{5});
    auto newer = crowded.CreateInstance(Bank::Guid{5});
    older->Start();
    newer->Start();
    std::array<float, 200> heard{};
    const auto level = [&](float first, float second) {
        older->SetMix(first, 1);
        newer->SetMix(second, 1);
        crowded.Render(heard.data(), 100);
        if (older->IsVirtual() == newer->IsVirtual() || !older->IsPlaying() || !newer->IsPlaying()) throw std::runtime_error("A crowded event played or stopped both instances");
        return heard.back();
    };
    if (level(1, 1) != 1 || !older->IsVirtual() || level(0.5f, 0.25f) != 0.5f || level(0.5f, 0.75f) != 0.75f) throw std::runtime_error("A crowded event did not play its loudest instance");
    newer->Stop(true);
    crowded.Render(heard.data(), 100);
    if (older->IsVirtual() || heard.back() != 0.5f) throw std::runtime_error("A virtual instance did not take the free place");
    // While the bus of a stopped event fades, its instruments play on, whatever
    // their own envelopes; the event ends with the fade.
    auto released = ReadProject(bank());
    const auto fade = [&](Bank::Guid owner, Bank::Guid modulator, float milliseconds) {
        Envelope envelope{};
        envelope.Final = -80;
        envelope.ReleaseMilliseconds = milliseconds;
        released.Modulators[modulator].Definition = {modulator, owner, 0, 0, envelope};
        Property volume{};
        volume.Id = 0;
        volume.Modulators = {modulator};
        return volume;
    };
    released.Buses.at({11}).Properties.insert_or_assign(0, fade({11}, {20}, 500));
    released.Instruments.at({3}).Properties.insert_or_assign(0, fade({3}, {21}, 10));
    System stopping(1000);
    stopping.SetMixBlock(50);
    stopping.LoadBank(std::move(released));
    stopping.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 2000};
        pcm->Samples.assign(4000, 1);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto stopped = stopping.CreateInstance(Bank::Guid{5});
    stopped->Start();
    stopping.Render(heard.data(), 100);
    stopped->Stop(false);
    stopping.Render(heard.data(), 100);
    if (stopped->GetState() != PlaybackState::Stopping || heard.back() < 0.1f || heard.back() > 0.9f) throw std::runtime_error("A fading event released its instruments");
    for (unsigned block = 0; block < 5; ++block) stopping.Render(heard.data(), 100);
    if (stopped->IsPlaying()) throw std::runtime_error("An event outlived its fade");
    // Curves and envelopes are read once per mix block. The gain takes the new
    // value within 64 frames and then stands still.
    auto rising = ReadProject(bank());
    rising.Modulators[{21}].Definition = {{21}, {3}, 0, 0, Envelope{-80, 0, 0, 0, 1000, 0, 0, 0}};
    Property attack{};
    attack.Id = 0;
    attack.Modulators = {{21}};
    rising.Instruments.at({3}).Properties.insert_or_assign(0, attack);
    System stepping(1000);
    stepping.SetMixBlock(256);
    stepping.LoadBank(std::move(rising));
    stepping.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 2000};
        pcm->Samples.assign(4000, 1);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto climbing = stepping.CreateInstance(Bank::Guid{5});
    climbing->Start();
    std::vector<float> steps(2 * 768);
    stepping.Render(steps.data(), 768);
    for (std::size_t block = 1; block < 3; ++block) {
        const auto first = steps[2 * (256 * block + 70)];
        if (first != steps[2 * (256 * block + 250)]) throw std::runtime_error("An envelope moved within a mix block");
        if (first <= steps[2 * (256 * block - 6)]) throw std::runtime_error("An envelope did not move with the mix block");
    }
    // An envelope of an instrument alone does not hold a stopped event.
    auto unfaded = ReadProject(bank());
    unfaded.Modulators[{21}].Definition = {{21}, {3}, 0, 0, Envelope{0, 0, 0, -80, 0, 0, 0, 500}};
    Property held{};
    held.Id = 0;
    held.Modulators = {{21}};
    unfaded.Instruments.at({3}).Properties.insert_or_assign(0, held);
    System cutting(1000);
    cutting.SetMixBlock(100);
    cutting.LoadBank(std::move(unfaded));
    cutting.SetProgrammerSoundFactory([](const auto&) {
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 2000};
        pcm->Samples.assign(4000, 1);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto cut = cutting.CreateInstance(Bank::Guid{5});
    cut->Start();
    cutting.Render(heard.data(), 100);
    if (!cut->IsPlaying() || heard.back() < 0.4f) throw std::runtime_error("The event to stop does not sound");
    cut->Stop(false);
    cutting.Render(heard.data(), 30);
    if (cut->GetState() != PlaybackState::Stopping || heard[59] < 0.4f) throw std::runtime_error("A stopped event did not sound until the next mix block");
    cutting.Render(heard.data(), 100);
    if (cut->IsPlaying() || heard.back() != 0) throw std::runtime_error("An envelope of an instrument held a stopped event");
    // A nested event takes the place of one that was already updated in the
    // same moment.
    {
        auto crowd = ReadProject(bank(0, false, 1, 2));
        const Bank::Guid outer{40}, link{42};
        crowd.Instruments[link] = crowd.Instruments.at({3});
        crowd.Instruments[link].Definition.Id = link;
        crowd.Instruments[link].Definition.Source = EventInstrument{{5}, 0, {}};
        crowd.Instruments[link].Properties.clear();
        crowd.Events[outer] = crowd.Events.at({5});
        auto& around = crowd.Events[outer].Definition;
        around.Id = outer;
        around.MaximumInstances = 4;
        around.SchedulingMode = 1;
        around.Instruments = {link};
        System replacing(1000);
        replacing.SetMixBlock(10);
        replacing.LoadBank(std::move(crowd));
        replacing.SetProgrammerSoundFactory([](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 2000};
            pcm->Samples.assign(4000, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto older = replacing.CreateInstance(outer);
        older->Start();
        replacing.Render(heard.data(), 50);
        if (heard[99] == 0) throw std::runtime_error("A nested event does not sound");
        auto younger = replacing.CreateInstance(outer);
        younger->Start();
        replacing.Render(heard.data(), 100);
        if (older->IsPlaying() || !younger->IsPlaying() || heard.back() == 0) throw std::runtime_error("A nested event did not take the place of another");
    }
    // The one place of a virtualizing nested event goes to the newest of equal
    // ones, however quiet the parent of that is.
    {
        auto crowd = ReadProject(bank(0, false, 1, 1));
        const Bank::Guid outer{40}, link{42};
        crowd.Instruments[link] = crowd.Instruments.at({3});
        crowd.Instruments[link].Definition.Id = link;
        crowd.Instruments[link].Definition.Source = EventInstrument{{5}, 0, {}};
        crowd.Instruments[link].Properties.clear();
        crowd.Events[outer] = crowd.Events.at({5});
        auto& around = crowd.Events[outer].Definition;
        around.Id = outer;
        around.MaximumInstances = 4;
        around.Instruments = {link};
        System ranking(1000);
        ranking.LoadBank(std::move(crowd));
        ranking.SetProgrammerSoundFactory([](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 2000};
            pcm->Samples.assign(4000, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto older = ranking.CreateInstance(outer);
        auto younger = ranking.CreateInstance(outer);
        older->Start();
        younger->Start();
        ranking.Render(heard.data(), 100);
        if (heard.back() == 0) throw std::runtime_error("The newest nested event does not sound");
        younger->SetMix(0, 1);
        ranking.Render(heard.data(), 100);
        ranking.Render(heard.data(), 100);
        if (heard.back() != 0) throw std::runtime_error("A nested event was ranked by the volume of its parent");
    }
    // The timeline is laid down 440 ms ahead at every mix block. A value set
    // after 100 frames sends it elsewhere from where the block before had got to.
    {
        auto departing = ReadProject(bank());
        const Bank::Guid leave{30}, sheet{31}, outro{32};
        departing.Parameters[leave] = {leave, 0, 0, "leave", 0, 1, 0};
        departing.ParameterLayouts[sheet] = {sheet, leave, {}, 0, {}};
        auto& leavingEvent = departing.Events.at({5}).Definition;
        leavingEvent.ParameterLayouts.push_back(sheet);
        leavingEvent.Instruments.clear();
        leavingEvent.Timeline = {33};
        auto& leavingTimeline = departing.Timelines[{33}];
        leavingTimeline.Definition.Id = {33};
        leavingTimeline.Definition.Triggered.push_back({{3}, 0, 96000});
        leavingTimeline.Definition.Markers.push_back({outro, 480000, "outro", 0});
        const auto word = [](std::uint32_t value) { return std::string{static_cast<char>(value), static_cast<char>(value >> 8), static_cast<char>(value >> 16), static_cast<char>(value >> 24)}; };
        Transition departure;
        departure.Destination = outro;
        departure.End = 480000;
        departure.Probability = 100;
        // leave >= 0.5
        departure.Trigger = Condition(word(0x11) + std::string(leave.begin(), leave.end()) + word(0x2310) + word(0x3f000000));
        leavingTimeline.Transitions = {departure};
        System planning(1000);
        planning.SetMixBlock(10);
        planning.LoadBank(std::move(departing));
        planning.SetProgrammerSoundFactory([](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 2000};
            pcm->Samples.assign(4000, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto planned = planning.CreateInstance(Bank::Guid{5});
        planned->Start();
        unsigned left = 0;
        for (; left < 100 && planned->IsPlaying() && planned->GetTimelinePosition() < 480000; ++left) {
            if (left == 10) planned->SetParameter(leave, 1);
            planning.Render(heard.data(), 10);
        }
        if (left != 54) throw std::runtime_error("A transition was not decided 440 ms ahead but after " + std::to_string(left));
    }
    // How long an event waits before it sounds depends on its scheduling mode:
    // not at all, two mix blocks, or 8192 frames.
    for (const auto& [mode, delay] : {std::pair{0u, 0u}, {1u, 20u}, {2u, 8192u}}) {
        auto project = ReadProject(bank());
        project.Events.at({5}).Definition.SchedulingMode = mode;
        System delayed(1000);
        delayed.SetMixBlock(10);
        delayed.LoadBank(std::move(project));
        delayed.SetProgrammerSoundFactory([](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 100};
            pcm->Samples.assign(200, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto waiting = delayed.CreateInstance(Bank::Guid{5});
        std::array<float, 2> frame{};
        const auto silent = [&] {
            unsigned count = 0;
            while (waiting->IsPlaying() && count < 9000) {
                delayed.Render(frame.data(), 1);
                if (frame[0] != 0) break;
                ++count;
            }
            return count;
        };
        // The first frame of a clip fades in from zero.
        waiting->Start();
        if (silent() != delay + 1) throw std::runtime_error("Event did not wait for its scheduling mode");
        // A seek waits as long, and the event plays on until then: 100 frames.
        if (mode < 2) {
            waiting->Seek(0);
            std::vector<float> through(2 * (delay + 90));
            delayed.Render(through.data(), delay + 90);
            if (through[2 * delay] != 0 || through.back() != 1 || (delay && through[2 * delay - 2] == 0)) throw std::runtime_error("A seek did not wait like a start");
        }
        if (mode < 2) {
            // Its own pause comes as late, and it waits again when it goes on.
            // A paused bus, or a seek while it is paused, takes effect at once.
            const auto sounding = [&](unsigned frames) {
                std::vector<float> output(2 * frames);
                delayed.Render(output.data(), frames);
                unsigned count = 0;
                for (unsigned index = 0; index < frames; ++index) count += output[2 * index] != 0;
                return count;
            };
            waiting->Stop(true);
            waiting->Start();
            sounding(delay + 10);
            waiting->SetPaused(true);
            if (sounding(50) != delay) throw std::runtime_error("A paused event did not play on for its delay");
            waiting->SetPaused(false);
            if (sounding(delay + 10) != 10) throw std::runtime_error("An event did not wait before it went on");
            waiting->GetDetails().SetPaused(true);
            if (sounding(20) != 0) throw std::runtime_error("A frozen event sounded");
            waiting->GetDetails().SetPaused(false);
            if (sounding(10) != 10) throw std::runtime_error("A frozen event did not go on at once");
            waiting->SetPaused(true);
            sounding(40);
            waiting->Seek(0);
            waiting->SetPaused(false);
            if (sounding(2 * delay + 11) != 10) throw std::runtime_error("A seek of a paused event did not wait twice");
        }
        waiting->Start();
        waiting->Stop(false);
        delayed.Render(frame.data(), 1);
        if (waiting->IsPlaying()) throw std::runtime_error("A waiting event outlived its stop");
    }
    System cooling(1000);
    cooling.LoadBank(bank(0, false, 4, 2, 0.01f));
    auto coolingFirst = cooling.CreateInstance(Bank::Guid{4});
    auto coolingSecond = cooling.CreateInstance(Bank::Guid{4});
    coolingFirst->Start();
    coolingSecond->Start();
    if (coolingSecond->IsPlaying()) throw std::runtime_error("Event cooldown was not shared across instances");
    std::array<float, 20> silence{};
    cooling.Render(silence.data(), 9);
    coolingSecond->Start();
    if (coolingSecond->IsPlaying()) throw std::runtime_error("Event cooldown expired early");
    cooling.Render(silence.data(), 1);
    coolingSecond->Start();
    if (!coolingSecond->IsPlaying()) throw std::runtime_error("Event cooldown did not expire");
    cooling.UnloadBank(Bank::Guid{});
    if (coolingSecond->IsPlaying()) throw std::runtime_error("Unloaded bank retained active event audio");
    cooling.LoadBank(bank());
    bool rejected = false;
    try { coolingSecond->Start(); } catch (const FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Reloaded bank revived an invalidated instance");
    cooling.UnloadBank(Bank::Guid{});
    System persistent(1000);
    persistent.LoadBank(bank(0, false, 4, 2, 0, 0x1802));
    auto sustained = persistent.CreateInstance(Bank::Guid{4});
    sustained->Start();
    persistent.Render(silence.data(), 10);
    if (!sustained->IsPlaying()) throw std::runtime_error("Persistent event stopped after its audio ended");
    sustained->End(false);
    persistent.Render(silence.data(), 1);
    if (sustained->IsPlaying()) throw std::runtime_error("Natural ending retained a persistent event");
    System outro(1000);
    outro.LoadBank(bank(0, false, 4, 2, 0, 0x1802, true));
    unsigned outroStarts = 0;
    outro.SetProgrammerSoundFactory([&](const auto&) {
        ++outroStarts;
        auto pcm = std::make_shared<Audio::PcmData>();
        pcm->Layout = {1000, 2, 4};
        pcm->Samples.assign(8, 1);
        return std::make_unique<Audio::PcmSource>(pcm);
    });
    auto outroEvent = outro.CreateInstance(Bank::Guid{5});
    outroEvent->Start();
    outro.Render(silence.data(), 10);
    if (outroStarts) throw std::runtime_error("Stop condition started during normal playback");
    outroEvent->End(false);
    outro.Render(silence.data(), 10);
    if (outroStarts != 1 || outroEvent->IsPlaying()) throw std::runtime_error("Stop condition did not play its ending instrument exactly once");
    for (unsigned mode = 0; mode <= 4; ++mode) {
        Library scopedLibrary;
        scopedLibrary.Load(bank(mode));
        PlaylistState global(scopedLibrary);
        PlaylistState first(scopedLibrary, global);
        PlaylistState second(scopedLibrary, global);
        const bool shared = first.Acquire(id) == second.Acquire(id);
        if (shared != (mode != 0 && mode != 4)) throw std::runtime_error("Incorrect playlist state scope");
    }
    Library emptyLibrary;
    emptyLibrary.Load(bank(0, true));
    PlaylistState state(emptyLibrary);
    AutomationBindings emptyBindings(emptyLibrary, Event{});
    MultiPlayback empty(emptyLibrary, id, emptyBindings, [] { return 0.5f; }, state.Acquire(id), [](const auto&) -> std::unique_ptr<IPlayback> {
        throw std::runtime_error("Empty playlist attempted to construct a child");
    });
    empty.Start({}, {});
    if (empty.IsPlaying()) throw std::runtime_error("Empty playlist remained active");
    empty.Stop(true, 0);
    // A trigger condition becoming false cuts an async instrument only when Cut (Flags & 1) is set.
    for (const bool cutFlag : {false, true}) {
        Project project{};
        project.Id[0] = 61;
        const Bank::Guid param{70};
        const Bank::Guid instId{71};
        auto& gateParam = project.Parameters[param];
        gateParam.Id = param;
        gateParam.Name = "gate";
        gateParam.Maximum = 1;
        const auto word = [](std::uint32_t value) {
            return std::string{static_cast<char>(value), static_cast<char>(value >> 8), static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
        };
        auto& inst = project.Instruments[instId];
        inst.Definition = {instId, SilenceInstrument{7.0f}};
        inst.Settings.Properties = {{0, 0.0f}, {1, 0.0f}, {8, 100.0f}};
        inst.Settings.LoopCount = -1;
        inst.Settings.Flags = cutFlag ? 1u : 0u;
        inst.Settings.MaximumInstances = 1;
        inst.Settings.Trigger = Condition(word(0x11) + std::string(param.begin(), param.end()) + word(0x2310) + word(0x3f000000));
        Library condLibrary;
        condLibrary.Load(project);
        SourceLibrary condSources(condLibrary);
        AutomationBindings condBindings(condLibrary, Event{});
        PlaylistState condPlaylists(condLibrary);
        Audio::Mixer condMixer(1000);
        TestData::EventControl condCommands;
        InstrumentFactory condFactory(condLibrary, condSources, condBindings, condPlaylists, [] { return 0.5f; }, 1000,
            [&](const auto&) -> Audio::Mixer& { return condMixer; },
            [](auto&&...) -> std::unique_ptr<IEventVoice> { throw std::runtime_error("Unexpected nested event"); }, condCommands);
        EventInstruments condScheduled(condLibrary, condBindings, condFactory, [] { return 0.5f; }, [](auto tick, auto, auto) { return tick; });
        float gateValue = 1.0f;
        AutomationInput input{};
        input.Parameters = [&](const Bank::Guid&) { return gateValue; };
        condScheduled.Activate({1, 0, false}, instId, 0, input, 0);
        condScheduled.Update(input, 0);
        std::array<float, 14> condOut{};
        condMixer.Render(condOut.data(), 3);
        gateValue = 0.0f;
        condScheduled.Update(input, 144);
        if (cutFlag) {
            if (condMixer.FramesUntilNextEnd().has_value()) throw std::runtime_error("Cut-flagged async instrument was not stopped when trigger condition cleared");
        } else {
            if (condMixer.FramesUntilNextEnd() != 4) throw std::runtime_error("Non-cut async instrument was cut off when trigger condition cleared");
            condMixer.Render(condOut.data(), 4);
            condScheduled.Update(input, 336);
            if (condScheduled.IsPlaying()) throw std::runtime_error("Non-cut async instrument kept looping after trigger condition cleared");
        }
    }
    // Zero-probability instruments must never trigger, even when random() returns 0.
    {
        Project project{};
        project.Id[0] = 62;
        const Bank::Guid zeroId{72};
        auto& zeroInst = project.Instruments[zeroId];
        zeroInst.Definition = {zeroId, SilenceInstrument{7.0f}};
        zeroInst.Settings.Properties = {{0, 0.0f}, {1, 0.0f}, {8, 0.0f}};
        zeroInst.Settings.MaximumInstances = 1;
        Library probLibrary;
        probLibrary.Load(project);
        SourceLibrary probSources(probLibrary);
        AutomationBindings probBindings(probLibrary, Event{});
        PlaylistState probPlaylists(probLibrary);
        Audio::Mixer probMixer(1000);
        TestData::EventControl probCommands;
        InstrumentFactory probFactory(probLibrary, probSources, probBindings, probPlaylists, [] { return 0.0f; }, 1000,
            [&](const auto&) -> Audio::Mixer& { return probMixer; },
            [](auto&&...) -> std::unique_ptr<IEventVoice> { throw std::runtime_error("Unexpected nested event"); }, probCommands);
        EventInstruments probScheduled(probLibrary, probBindings, probFactory, [] { return 0.0f; }, [](auto tick, auto, auto) { return tick; });
        probScheduled.Activate({1, 0, false}, zeroId, 0, {}, 0);
        probScheduled.Update({}, 0);
        if (probScheduled.IsPlaying()) throw std::runtime_error("Zero-probability instrument triggered when random() returned 0");
    }
    // SelectionMode == 0 locks a single MultiPlayback's repeats to one entry without
    // permanently freezing a shared PlaylistCursor for subsequent playbacks.
    {
        Project project{};
        project.Id[0] = 63;
        const Bank::Guid multiId{80}, childA{81}, childB{82}, childC{83};
        for (const auto& cid : {childA, childB, childC}) {
            auto& child = project.Instruments[cid];
            child.Definition = {cid, SilenceInstrument{1.0f}};
            child.Settings.Properties = {{0, 0.0f}, {1, 0.0f}, {8, 100.0f}};
        }
        auto& multi = project.Instruments[multiId];
        multi.Definition = {multiId, MultiInstrument{std::nullopt}};
        multi.Settings.Properties = {{0, 0.0f}, {1, 0.0f}, {8, 100.0f}};
        multi.Variants = Playlist{3, 0, {{childA, 1}, {childB, 1}, {childC, 1}}};
        Library selLibrary;
        selLibrary.Load(project);
        SourceLibrary selSources(selLibrary);
        AutomationBindings selBindings(selLibrary, Event{});
        PlaylistState selGlobal(selLibrary);
        PlaylistState selFirst(selLibrary, selGlobal);
        PlaylistState selSecond(selLibrary, selGlobal);
        std::vector<Bank::Guid> pickedFirst, pickedSecond;
        auto runSelection = [&](PlaylistState& state, std::vector<Bank::Guid>& picked) {
            Audio::Mixer mixer(1000);
            MultiPlayback playback(selLibrary, multiId, selBindings, [] { return 0.0f; }, state.Acquire(multiId),
                [&](const Bank::Guid& cid) {
                    picked.push_back(cid);
                    return std::make_unique<SoundPlayback>(selLibrary, selSources, mixer, cid, selBindings, [] { return 0.0f; }, 1000);
                });
            playback.Start({0, 0, 2}, {});
            std::array<float, 2> out{};
            unsigned pos = 0;
            while (playback.IsPlaying() && pos < 20) {
                mixer.Render(out.data(), 1);
                playback.Update({}, ++pos);
            }
        };
        runSelection(selFirst, pickedFirst);
        runSelection(selSecond, pickedSecond);
        if (pickedFirst != std::vector<Bank::Guid>{childA, childA, childA}
            || pickedSecond != std::vector<Bank::Guid>{childB, childB, childB}) {
            throw std::runtime_error("SelectionMode == 0 locked shared playlist cursor across playbacks");
        }
        project.Instruments[multiId].Variants->PlayMode = 0;
        project.Instruments[multiId].Variants->SelectionMode = 1;
        Library localLibrary;
        localLibrary.Load(project);
        PlaylistState localState(localLibrary);
        auto c1 = localState.Acquire(multiId);
        auto c2 = localState.Acquire(multiId);
        if (c1 == c2 || c1->Advance(0) != 0 || c2->Advance(0) != 0) {
            throw std::runtime_error("Local-scope sequential playlist did not start fresh per playback");
        }
    }
}
