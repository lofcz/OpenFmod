#include "OpenFmod/Studio/Event/Model.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "../Data/Writer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>
#include <vector>
void CheckEvent() {
    using namespace TestData;
    std::string bytes(80, '\0');
    Append(bytes, 3, 4);
    Append(bytes, 128, 4);
    Append(bytes, 0, 1);
    Append(bytes, 1, 4);
    Append(bytes, 1, 2);
    Append(bytes, 2, 2);
    Append(bytes, 10, 2);
    Append(bytes, 4, 2);
    bytes += "test";
    AppendFloat(bytes, 12.5f);
    Append(bytes, 0, 2);
    AppendFloat(bytes, 50);
    Append(bytes, 2, 4);
    AppendFloat(bytes, 0.125f);
    Append(bytes, 1, 4);
    Append(bytes, 1, 2);
    Append(bytes, 3, 2);
    Append(bytes, 8, 2);
    Append(bytes, 123, 4);
    Append(bytes, 456, 4);
    Append(bytes, 1, 2);
    AppendFloat(bytes, 2);
    AppendFloat(bytes, 30);
    const auto event = OpenFmod::Studio::ReadEvent(bytes);
    if (event.MaximumInstances != 3 || event.DopplerPercent != 50 || event.CooldownSeconds != 0.125f
        || event.NumericProperties.at("test") != 12.5f || event.ParameterIds.at(0) != (std::uint64_t{456} << 32 | 123)
        || event.MinimumDistance != 2 || event.MaximumDistance != 30) throw std::runtime_error("Incorrect event model");
    bytes.pop_back();
    bool truncatedRejected = false;
    try { OpenFmod::Studio::ReadEvent(bytes); }
    catch (const OpenFmod::FormatError&) { truncatedRejected = true; }
    if (!truncatedRejected) throw std::runtime_error("Truncated event accepted");

    using namespace OpenFmod;
    using namespace OpenFmod::Studio;
    const auto makeTone = [](std::uint32_t rate, std::uint64_t frames, float sample = 1.f) {
        return [rate, frames, sample](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {rate, 2, frames};
            pcm->Samples.assign(static_cast<std::size_t>(frames * 2), sample);
            return std::make_unique<Audio::PcmSource>(pcm);
        };
    };
    const auto makeBaseProject = [] {
        Project project{};
        project.Id = {1};
        const Bank::Guid master{2}, evBus{3}, inst{4}, event{5};
        auto& root = project.Buses[master];
        root.Id = master;
        root.Kind = BusKind::Master;
        root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& bus = project.Buses[evBus];
        bus.Id = evBus;
        bus.Kind = BusKind::Group;
        bus.Routing.Bus = master;
        bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& instrument = project.Instruments[inst];
        instrument.Definition.Id = inst;
        instrument.Definition.Source = ProgrammerInstrument{"tone"};
        instrument.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        instrument.Settings.Routing.Bus = evBus;
        instrument.Settings.MaximumInstances = 4;
        auto& def = project.Events[event].Definition;
        def.Id = event;
        def.InputBus = master;
        def.MasterBus = evBus;
        def.MaximumInstances = 4;
        def.Stealing = StealingMode::Oldest;
        def.Flags = 0x1800;
        def.Instruments = {inst};
        return project;
    };

    // Bug 4: timelineRate must update from MasterBus pitch even without a Timeline.
    {
        auto project = makeBaseProject();
        const Bank::Guid modId{10};
        Envelope attack{};
        attack.Initial = -80;
        attack.Peak = 0;
        attack.Sustain = 0;
        attack.AttackMilliseconds = 200;
        project.Modulators[modId].Definition = {modId, {3}, 0, 0, attack};
        Property vol{};
        vol.Id = 0;
        vol.Modulators = {modId};
        project.Buses.at({3}).Properties.emplace(0, vol);
        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 1000));
        auto ev = sys.CreateInstance({5});
        ev->SetMix(1, 2.0f);
        ev->Start();
        std::vector<float> out(2 * 100);
        sys.Render(out.data(), 100);
        // The bus takes 64 frames to reach the gain of its last update.
        std::vector<float> tail(2 * 70);
        sys.Render(tail.data(), 70);
        // At 2x pitch, 100 ms of real time advances the 200 ms attack to 0 dB (gain ~1).
        // Without it the attack would still be 30 ms from its end.
        if (tail.back() < 0.8f) throw std::runtime_error("Event without timeline did not update timelineRate from bus pitch");
    }

    // Bug 3 (cutTick while held) and Bug 8 (>48 kHz zero-tick cutTick & repeated Stop(false) pause preservation).
    {
        auto project = makeBaseProject();
        project.Events.at({5}).Definition.SchedulingMode = 1;
        System heldCut(1000);
        heldCut.SetMixBlock(100); // delay = 200 frames, cut wait = 36 frames.
        heldCut.LoadBank(project);
        heldCut.SetProgrammerSoundFactory(makeTone(1000, 1000));
        auto ev = heldCut.CreateInstance({5});
        ev->Start();
        ev->Stop(false);
        std::vector<float> out(2 * 40);
        heldCut.Render(out.data(), 10);
        if (ev->GetState() != PlaybackState::Stopping) throw std::runtime_error("Stopping a held event ignored cutTick");
        heldCut.Render(out.data(), 30);
        if (ev->IsPlaying()) throw std::runtime_error("Held event did not stop at cutTick");

        // >48 kHz with MixBlock = 65 -> wait = 1 frame -> 0 ticks at 48 kHz clock; must not throw!
        auto hiRateProject = makeBaseProject();
        System hiRate(96000);
        hiRate.SetMixBlock(65);
        hiRate.LoadBank(std::move(hiRateProject));
        hiRate.SetProgrammerSoundFactory(makeTone(96000, 96000));
        auto hiEv = hiRate.CreateInstance({5});
        hiEv->Start();
        hiRate.Render(out.data(), 10);
        hiEv->Stop(false);
        hiRate.Render(out.data(), 10);
        if (hiEv->IsPlaying()) throw std::runtime_error("High sample rate zero-tick cutTick did not stop cleanly");

        // Repeated Stop(false) while Stopping must not clear pause state.
        auto fadeProject = makeBaseProject();
        const Bank::Guid modId{11};
        Envelope rel{};
        rel.Final = -80;
        rel.ReleaseMilliseconds = 200;
        fadeProject.Modulators[modId].Definition = {modId, {3}, 0, 0, rel};
        Property vol{};
        vol.Id = 0;
        vol.Modulators = {modId};
        fadeProject.Buses.at({3}).Properties.emplace(0, vol);
        System repStop(1000);
        repStop.SetMixBlock(0);
        repStop.LoadBank(std::move(fadeProject));
        repStop.SetProgrammerSoundFactory(makeTone(1000, 2000));
        auto fEv = repStop.CreateInstance({5});
        fEv->Start();
        repStop.Render(out.data(), 10);
        fEv->Stop(false);
        fEv->GetDetails().SetPaused(true);
        fEv->Stop(false); // Redundant Stop(false) must be a no-op!
        std::vector<float> pausedOut(2 * 250);
        repStop.Render(pausedOut.data(), 250);
        for (float v : pausedOut) if (v != 0) throw std::runtime_error("Redundant Stop(false) unpaused a stopping event");
        if (fEv->GetState() != PlaybackState::Stopping) throw std::runtime_error("Paused stopping event finished during redundant Stop(false)");
    }

    // Bug 5: mid-chunk delayed pause/unpause and delayed seek Prepare() synchronization.
    {
        auto project = makeBaseProject();
        const Bank::Guid tlId{20}, inst2{21};
        project.Instruments[inst2] = project.Instruments.at({4});
        project.Instruments[inst2].Definition.Id = inst2;
        project.Instruments[inst2].Definition.Source = ProgrammerInstrument{"second"};
        auto& tl = project.Timelines[tlId];
        tl.Definition.Id = tlId;
        tl.Definition.Triggered.push_back({{4}, 0, 48000});
        tl.Definition.Triggered.push_back({inst2, 48000, 48000});
        auto& def = project.Events.at({5}).Definition;
        def.Instruments.clear();
        def.Timeline = tlId;
        def.SchedulingMode = 1;

        System sys(1000);
        sys.SetMixBlock(10); // delay = 20 frames (mid-way through 64-frame chunk!).
        sys.LoadBank(std::move(project));
        unsigned secondStarts = 0;
        sys.SetProgrammerSoundFactory([&](const std::string& name) {
            if (name == "second") ++secondStarts;
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 1000};
            pcm->Samples.assign(2000, name == "second" ? 0.5f : 1.f);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto ev = sys.CreateInstance({5});
        ev->Start();
        std::vector<float> buf(2 * 64);
        sys.Render(buf.data(), 30); // 20 delay + 10 playing -> Position = 480.
        ev->SetPaused(true);
        sys.Render(buf.data(), 64); // Pauses at frame 20 of chunk -> Position = 480 + 20*48 = 1440.
        if (ev->GetDetails().Position != 30 * 48) throw std::runtime_error("Mid-chunk delayed pause had wrong timeline position");
        ev->SetPaused(false);
        sys.Render(buf.data(), 64); // Unpauses at frame 20 of chunk -> plays 44 frames!
        if (ev->GetTimelinePosition() != 74 * 48 || buf.back() == 0) {
            throw std::runtime_error("Mid-chunk delayed unpause did not prepare remaining chunk");
        }
        // Delayed seek mid-chunk to 48000: instrument "second" must start immediately at frame 20!
        ev->Seek(48000);
        sys.Render(buf.data(), 64);
        if (secondStarts != 1 || ev->GetTimelinePosition() != 48000 + 44 * 48 || buf.back() <= 0.1f || buf.back() > 0.5f) {
            throw std::runtime_error("Mid-chunk delayed seek did not prepare and activate destination timeline");
        }
    }

    // Bug 6: transition timeline must not corrupt Position with local sequence offset or stop prematurely.
    {
        auto project = makeBaseProject();
        const Bank::Guid tlId{25}, startMarker{26}, helperEv{28};
        auto& tl = project.Timelines[tlId];
        tl.Definition.Id = tlId;
        tl.Definition.Markers.push_back({startMarker, 0, "start", 0});
        // Timeline duration = 480 ticks (10 frames at 1000 Hz) via a marker at 480.
        tl.Definition.Markers.push_back({{27}, 480, "end", 0});
        Transition loop{};
        loop.Start = 480;
        loop.End = 480;
        loop.Destination = startMarker;
        loop.Probability = 100;
        loop.Sequence = TransitionSequence{};
        loop.Sequence->Duration = 960; // 20 frames of Transition-only cursor (SourceOffset=0, DestinationOffset=0).
        tl.Transitions.push_back(loop);
        // Helper event with a 15-frame tone forces a mid-chunk split at frame 15 (now < plannedUntil).
        project.Events[helperEv] = project.Events.at({5});
        project.Events[helperEv].Definition.Id = helperEv;
        auto& def = project.Events.at({5}).Definition;
        def.Instruments.clear();
        def.Timeline = tlId;
        System sys(1000);
        sys.SetMixBlock(15); // Block 1 starts at frame 15, inside the Transition-only span!
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 15));
        auto ev = sys.CreateInstance({5});
        auto helper = sys.CreateInstance(helperEv);
        ev->Start();
        helper->Start();
        std::vector<float> buf(2 * 30);
        // Single 25-frame chunk splits at frame 15 (now = 720 < plannedUntil = 1200), latching sampledPosition!
        sys.Render(buf.data(), 25);
        if (!ev->IsPlaying()) throw std::runtime_error("Event stopped prematurely during transition timeline");
        if (ev->GetTimelinePosition() != 480 || ev->GetDetails().Input().Tick != 480) {
            throw std::runtime_error("Transition-only cursor corrupted EventState::Position");
        }
        // Render 10 more frames -> completes transition (at frame 30) and wraps to 0 + 5*48 = 240.
        sys.Render(buf.data(), 10);
        if (!ev->IsPlaying() || ev->GetTimelinePosition() != 240) {
            throw std::runtime_error("Transition timeline did not reach destination cleanly");
        }
    }

    // Bug 7: Seek() while holding must preserve busFrozen and not start mode-0 instruments while paused.
    {
        auto project = makeBaseProject();
        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        unsigned starts = 0;
        sys.SetProgrammerSoundFactory([&](const auto&) {
            ++starts;
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 100};
            pcm->Samples.assign(200, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto ev = sys.CreateInstance({5});
        ev->Start();
        if (starts != 1) throw std::runtime_error("Expected initial instrument start");
        ev->SetPaused(true);
        ev->GetDetails().SetPaused(true);
        ev->Seek(0);
        if (starts != 1) throw std::runtime_error("Seek while paused started a mode-0 instrument");
        ev->SetPaused(false);
        std::vector<float> buf(2 * 10);
        sys.Render(buf.data(), 10);
        if (starts != 1 || buf.back() != 0) throw std::runtime_error("Seek while holding lost busFrozen state");
        ev->GetDetails().SetPaused(false);
        sys.Render(buf.data(), 10);
        if (starts != 2 || buf.back() == 0) throw std::runtime_error("Unfreezing after held Seek did not start instrument");
    }

    // Bug 9: EventState::plan() must stay on the MixBlock grid without accumulating chunk-alignment drift.
    {
        auto project = makeBaseProject();
        const Bank::Guid leave{30}, sheet{31}, outro{32}, tlId{33};
        project.Parameters[leave] = {leave, 0, 0, "leave", 0, 1, 0};
        project.ParameterLayouts[sheet] = {sheet, leave, {}, 0, {}};
        auto& def = project.Events.at({5}).Definition;
        def.ParameterLayouts.push_back(sheet);
        def.Instruments.clear();
        def.Timeline = tlId;
        def.Flags = 0x1802;
        auto& tl = project.Timelines[tlId];
        tl.Definition.Id = tlId;
        tl.Definition.Markers.push_back({outro, 480000, "outro", 0});
        const auto word = [](std::uint32_t value) {
            return std::string{static_cast<char>(value), static_cast<char>(value >> 8), static_cast<char>(value >> 16), static_cast<char>(value >> 24)};
        };
        Transition dep{};
        dep.Destination = outro;
        dep.End = 480000;
        dep.Probability = 100;
        dep.Trigger = Condition(word(0x11) + std::string(leave.begin(), leave.end()) + word(0x2310) + word(0x3f000000));
        tl.Transitions = {dep};
        System sys(48000);
        sys.SetMixBlock(100); // 100 ticks per mix block, non-multiple of 64-frame render chunks!
        sys.LoadBank(std::move(project));
        auto ev = sys.CreateInstance({5});
        ev->Start();
        std::vector<float> buf(2 * 64);
        // Advance 700 frames in 64-frame chunks (+ 60) -> grid planTick is 700 (old drifting code was 640 -> next at 768).
        for (int i = 0; i < 10; ++i) sys.Render(buf.data(), 64);
        sys.Render(buf.data(), 60);
        ev->SetParameter(leave, 1);
        // Render to tick 21721 (grid horizon from block 600 is 600 + 21120 = 21720; drifted code waited until 21760+).
        std::vector<float> run(2 * 21021);
        sys.Render(run.data(), 21021);
        if (ev->GetTimelinePosition() < 480000) throw std::runtime_error("EventState::plan() drifted off its MixBlock grid");
    }

    // Bug 10: ParameterLayout::Instruments must activate in EventState::Start() (deduplicated).
    {
        auto project = makeBaseProject();
        const Bank::Guid paramId{35}, sheetId{36}, sheetInst{37};
        project.Parameters[paramId] = {paramId, 0, 0, "p", 0, 1, 0};
        project.Instruments[sheetInst] = project.Instruments.at({4});
        project.Instruments[sheetInst].Definition.Id = sheetInst;
        project.Instruments[sheetInst].Definition.Source = ProgrammerInstrument{"sheet"};
        project.ParameterLayouts[sheetId] = {sheetId, paramId, {{4}, sheetInst}, 0, {}};
        project.Events.at({5}).Definition.ParameterLayouts.push_back(sheetId);
        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        unsigned mainCount = 0, sheetCount = 0;
        sys.SetProgrammerSoundFactory([&](const std::string& name) {
            if (name == "sheet") ++sheetCount;
            else ++mainCount;
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 10};
            pcm->Samples.assign(20, 1);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto ev = sys.CreateInstance({5});
        ev->Start();
        if (mainCount != 1 || sheetCount != 1) throw std::runtime_error("ParameterLayout instruments were not activated or deduplicated");
    }

    // Bug 11: EntryPriority() must reset stale sampledPosition/ending/controllerOverrides.
    {
        auto project = makeBaseProject();
        const Bank::Guid tlId{40}, curveId{41}, ctrlId{42};
        project.Timelines[tlId].Definition.Id = tlId;
        project.Timelines[tlId].Controllers = {ctrlId};
        project.Timelines[tlId].Definition.Markers.push_back({{43}, 20000, "end", 0});
        project.Curves.emplace(curveId, Curve(curveId, {}, {{0, 0.f, 0, Interpolation::Exponential}, {10000, -80.f, 0, Interpolation::Exponential}}));
        project.Controllers[ctrlId] = {ctrlId, {3}, curveId, 0};
        Property vol{};
        vol.Id = 0;
        vol.Resolution = 5;
        vol.Curves = {ctrlId};
        project.Buses.at({3}).Properties.emplace(0, vol);
        auto& def = project.Events.at({5}).Definition;
        def.Timeline = tlId;
        def.MaximumInstances = 1;
        def.Stealing = StealingMode::Quietest;
        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 2000));
        auto a = sys.CreateInstance({5});
        auto b = sys.CreateInstance({5});
        a->Start();
        std::vector<float> buf(2 * 250);
        sys.Render(buf.data(), 250); // Position = 12000 -> curve at -80 dB.
        a->Stop(true);
        b->SetMix(0.5f, 1);
        b->Start();
        // Restarting 'a' evaluates its entry priority at tick 0 (0 dB -> gain 1.0 > 0.5).
        a->Start();
        if (!a->IsPlaying()) throw std::runtime_error("EntryPriority used stale sampledPosition from previous playback");
    }

    // Bug 12: Virtualize() with MaximumInstances == 0, SetVirtual(false) on stop, and mid-render re-virtualization.
    {
        auto zeroProj = makeBaseProject();
        zeroProj.Events.at({5}).Definition.Stealing = StealingMode::Virtualize;
        zeroProj.Events.at({5}).Definition.MaximumInstances = 0;
        System zeroSys(1000);
        zeroSys.SetMixBlock(0);
        zeroSys.LoadBank(std::move(zeroProj));
        zeroSys.SetProgrammerSoundFactory(makeTone(1000, 100));
        auto z = zeroSys.CreateInstance({5});
        z->Start();
        std::vector<float> buf(2 * 10);
        zeroSys.Render(buf.data(), 10);
        if (!z->IsVirtual()) throw std::runtime_error("Virtualizing event with MaximumInstances == 0 was not virtual");
        z->Stop(true);
        if (z->IsVirtual()) throw std::runtime_error("Stopped event retained Virtual == true");

        auto midProj = makeBaseProject();
        midProj.Events.at({5}).Definition.Stealing = StealingMode::Virtualize;
        midProj.Events.at({5}).Definition.MaximumInstances = 1;
        System midSys(1000);
        midSys.SetMixBlock(0);
        midSys.LoadBank(std::move(midProj));
        unsigned call = 0;
        midSys.SetProgrammerSoundFactory([&](const auto&) {
            auto pcm = std::make_shared<Audio::PcmData>();
            const std::uint64_t len = (++call == 1) ? 200 : 20;
            pcm->Layout = {1000, 2, len};
            pcm->Samples.assign(static_cast<std::size_t>(len * 2), 1.f);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto quiet = midSys.CreateInstance({5});
        auto loud = midSys.CreateInstance({5});
        quiet->SetMix(0.5f, 1);
        loud->SetMix(1.0f, 1);
        quiet->Start();
        loud->Start();
        std::vector<float> big(2 * 100);
        midSys.Render(big.data(), 100); // loud finishes at frame 20; quiet must un-virtualize mid-render!
        if (loud->IsPlaying() || loud->IsVirtual() || quiet->IsVirtual() || std::abs(big.back() - 0.5f) > 0.01f) {
            throw std::runtime_error("Mid-render virtualization did not promote waiting instance after louder one stopped");
        }
    }

    // Bug 13: Parent pause must propagate to nested child events while preserving child's own pause state.
    {
        auto project = makeBaseProject();
        const Bank::Guid parentBus{60}, parentEv{61}, linkInst{62};
        auto& pBus = project.Buses[parentBus];
        pBus.Id = parentBus;
        pBus.Kind = BusKind::Group;
        pBus.Routing.Bus = {2};
        pBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& link = project.Instruments[linkInst];
        link.Definition.Id = linkInst;
        link.Definition.Source = EventInstrument{{5}, 0, {}};
        link.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        link.Settings.Routing.Bus = parentBus;
        link.Settings.MaximumInstances = 4;
        auto& pDef = project.Events[parentEv].Definition;
        pDef.Id = parentEv;
        pDef.InputBus = {2};
        pDef.MasterBus = parentBus;
        pDef.MaximumInstances = 4;
        pDef.Flags = 0x1800;
        pDef.Instruments = {linkInst};
        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 100));
        auto parent = sys.CreateInstance(parentEv);
        parent->Start();
        std::vector<float> out(2 * 150);
        sys.Render(out.data(), 10);
        if (out[18] == 0) throw std::runtime_error("Nested child event did not sound");
        parent->GetDetails().SetPaused(true);
        std::fill(out.begin(), out.end(), 0.f);
        sys.Render(out.data(), 150); // Longer than child's 100-frame clip!
        for (float v : out) if (v != 0) throw std::runtime_error("Paused parent emitted nested child audio");
        parent->GetDetails().SetPaused(false);
        std::vector<float> resumed(2 * 20);
        sys.Render(resumed.data(), 20);
        if (resumed.back() == 0) throw std::runtime_error("Nested child finished while parent was paused");
        // Child's own pause state must survive parent pause/unpause.
        std::shared_ptr<EventInstance> child;
        for (const auto& entry : sys.GetContext().Events) {
            if (auto candidate = entry.lock(); candidate && candidate->GetId() == Bank::Guid{5}) child = candidate;
        }
        if (!child) throw std::runtime_error("Nested child event missing");
        child->GetDetails().SetPaused(true);
        parent->GetDetails().SetPaused(true);
        parent->GetDetails().SetPaused(false);
        std::fill(resumed.begin(), resumed.end(), 0.f);
        sys.Render(resumed.data(), 20);
        for (float v : resumed) if (v != 0) throw std::runtime_error("Parent unpause cleared child's own pause state");
        child->GetDetails().SetPaused(false);
        sys.Render(resumed.data(), 20);
        if (resumed.back() == 0) throw std::runtime_error("Child did not resume after its own unpause");
    }

    // Bug 14: Block-held mix envelope must not jump backwards on pause/unpause or pitch change mid-block.
    {
        auto project = makeBaseProject();
        const Bank::Guid modId{65};
        Envelope attack{};
        attack.Initial = -20;
        attack.Peak = 0;
        attack.Sustain = 0;
        attack.AttackMilliseconds = 500;
        project.Modulators[modId].Definition = {modId, {3}, 0, 0, attack};
        Property vol{};
        vol.Id = 0;
        vol.Modulators = {modId};
        project.Buses.at({3}).Properties.emplace(0, vol);
        System sys(1000);
        sys.SetMixBlock(256);
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 4000));
        auto ev = sys.CreateInstance({5});
        ev->Start();
        std::vector<float> buf(2 * 330);
        sys.Render(buf.data(), 330); // Inside block 1 (256..511), past 64-frame gain ramp.
        const float block1Gain = buf.back();
        if (block1Gain < 0.25f) throw std::runtime_error("Expected block-1 attack gain");
        ev->GetDetails().SetPaused(true);
        std::vector<float> mid(2 * 100);
        sys.Render(mid.data(), 100);
        ev->GetDetails().SetPaused(false);
        ev->SetMix(1.f, 2.f);
        sys.Render(mid.data(), 60); // Still in block 1!
        if (std::abs(mid[2 * 60 - 1] - block1Gain) > 0.001f) {
            throw std::runtime_error("Block-held mix envelope jumped on mid-block unpause or pitch change");
        }
    }

    // Timeline-scheduled instruments also listed in ParameterLayout::Instruments must trigger only once.
    {
        auto project = makeBaseProject();
        const Bank::Guid paramId{70}, sheetId{71}, tlId{72}, timeLockedInst{73}, transInst{74}, sheetOnlyInst{75}, destMarker{76};
        Parameter param{};
        param.Id = paramId;
        param.Name = "p";
        param.Maximum = 1.f;
        project.Parameters[paramId] = std::move(param);
        for (const auto& entry : std::array<std::pair<Bank::Guid, const char*>, 3>{{
            {timeLockedInst, "timelocked"}, {transInst, "trans"}, {sheetOnlyInst, "sheet_only"}}}) {
            project.Instruments[entry.first] = project.Instruments.at({4});
            project.Instruments[entry.first].Definition.Id = entry.first;
            project.Instruments[entry.first].Definition.Source = ProgrammerInstrument{entry.second};
        }
        project.ParameterLayouts[sheetId] = {sheetId, paramId, {{4}, timeLockedInst, transInst, sheetOnlyInst}, 0, {}};
        auto& tl = project.Timelines[tlId];
        tl.Definition.Id = tlId;
        tl.Definition.Triggered.push_back({{4}, 0, 48000});
        tl.Definition.TimeLocked.push_back({timeLockedInst, 0, 48000});
        tl.Definition.Markers.push_back({destMarker, 48000, "dest", 0});
        Transition tr{};
        tr.Start = 48000;
        tr.End = 48000;
        tr.Destination = destMarker;
        tr.Probability = 0;
        tr.Sequence = TransitionSequence{};
        tr.Sequence->Duration = 4800;
        tr.Sequence->TimeLocked.push_back({transInst, 0, 4800});
        tl.Transitions.push_back(tr);
        auto& def = project.Events.at({5}).Definition;
        def.Instruments.clear();
        def.Timeline = tlId;
        def.ParameterLayouts.push_back(sheetId);

        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        unsigned triggeredCount = 0, timeLockedCount = 0, transCount = 0, sheetOnlyCount = 0;
        sys.SetProgrammerSoundFactory([&](const std::string& name) {
            if (name == "tone") ++triggeredCount;
            else if (name == "timelocked") ++timeLockedCount;
            else if (name == "trans") ++transCount;
            else if (name == "sheet_only") ++sheetOnlyCount;
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 200};
            pcm->Samples.assign(400, 0.5f);
            return std::make_unique<Audio::PcmSource>(pcm);
        });
        auto ev = sys.CreateInstance({5});
        ev->Start();
        std::vector<float> buf(2 * 20);
        sys.Render(buf.data(), 20);
        if (triggeredCount != 1 || timeLockedCount != 1 || transCount != 0 || sheetOnlyCount != 1) {
            throw std::runtime_error("Timeline instruments in ParameterLayout double-triggered or fired prematurely");
        }
    }

    // Virtualized parent must silence nested child events even through a global return send.
    {
        auto project = makeBaseProject();
        const Bank::Guid retBus{80}, sendId{81}, parentEv{82}, parentBus{83}, linkInst{84};
        auto& ret = project.Buses[retBus];
        ret.Id = retBus;
        ret.Kind = BusKind::Return;
        ret.Routing.Bus = {2};
        ret.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        Send send{};
        send.Id = sendId;
        send.ReturnBus = retBus;
        send.GainDecibels = 0.f;
        project.Sends[sendId] = std::move(send);
        project.Buses.at({3}).PreEffects.push_back({sendId, 0});

        auto& pBus = project.Buses[parentBus];
        pBus.Id = parentBus;
        pBus.Kind = BusKind::Group;
        pBus.Routing.Bus = {2};
        pBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& link = project.Instruments[linkInst];
        link.Definition.Id = linkInst;
        link.Definition.Source = EventInstrument{{5}, 0, {}};
        link.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        link.Settings.Routing.Bus = parentBus;
        link.Settings.MaximumInstances = 4;
        auto& pDef = project.Events[parentEv].Definition;
        pDef.Id = parentEv;
        pDef.InputBus = {2};
        pDef.MasterBus = parentBus;
        pDef.MaximumInstances = 0;
        pDef.Stealing = StealingMode::Virtualize;
        pDef.Flags = 0x1800;
        pDef.Instruments = {linkInst};

        // Case 1: Parent virtualized via MaximumInstances == 0 silences nested child & global return send.
        System zeroSys(1000);
        zeroSys.SetMixBlock(0);
        zeroSys.LoadBank(project);
        zeroSys.SetProgrammerSoundFactory(makeTone(1000, 200));
        auto virtParent = zeroSys.CreateInstance(parentEv);
        virtParent->Start();
        std::vector<float> out(2 * 20);
        zeroSys.Render(out.data(), 20);
        if (!virtParent->IsVirtual()) throw std::runtime_error("Parent event was not virtualized");
        for (float v : out) if (v != 0.f) throw std::runtime_error("Nested child under virtualized parent leaked audio via return send");

        // Case 2: Dynamic virtualization and un-virtualization of parent propagates to nested child.
        project.Events[parentEv].Definition.MaximumInstances = 1;
        System dynSys(1000);
        dynSys.SetMixBlock(0);
        dynSys.LoadBank(std::move(project));
        dynSys.SetProgrammerSoundFactory(makeTone(1000, 1000));
        std::vector<float> steady(2 * 80);
        auto parent = dynSys.CreateInstance(parentEv);
        parent->SetMix(0.5f, 1.f);
        parent->Start();
        dynSys.Render(steady.data(), 80);
        // Direct through parentBus (0.5) + child pre-fader return send (1.0) = 1.5.
        if (std::abs(steady.back() - 1.5f) > 0.05f) {
            throw std::runtime_error("Unvirtualized nested child did not emit expected audio (got " + std::to_string(steady.back()) + ")");
        }
        auto louder = dynSys.CreateInstance(parentEv);
        louder->SetMix(1.f, 1.f);
        louder->Start();
        std::fill(steady.begin(), steady.end(), 0.f);
        dynSys.Render(steady.data(), 80);
        // Only louder plays (direct 1.0 + return send 1.0 = 2.0); virtualized parent's child must NOT add +1.0!
        if (!parent->IsVirtual() || std::abs(steady.back() - 2.0f) > 0.05f) {
            throw std::runtime_error("Dynamically virtualized parent did not silence nested child return send (got " + std::to_string(steady.back()) + ")");
        }
        louder->Stop(true);
        dynSys.Render(steady.data(), 80);
        if (parent->IsVirtual() || std::abs(steady.back() - 1.5f) > 0.05f) {
            throw std::runtime_error("Unvirtualizing parent did not restore nested child audio (got " + std::to_string(steady.back()) + ")");
        }
    }

    // Unpausing at a loop or sustain boundary at duration must Prepare() before Update() checks completion.
    {
        // Loop boundary at duration (unpausing while positioned right at duration = 480).
        auto loopProj = makeBaseProject();
        const Bank::Guid tlId{85}, startMarker{86}, endMarker{87};
        auto& tl = loopProj.Timelines[tlId];
        tl.Definition.Id = tlId;
        tl.Definition.Markers.push_back({startMarker, 0, "start", 0});
        tl.Definition.Markers.push_back({endMarker, 480, "end", 0});
        Transition loop{};
        loop.Start = 480;
        loop.End = 480;
        loop.Destination = startMarker;
        loop.Probability = 100;
        tl.Transitions.push_back(loop);
        auto& def = loopProj.Events.at({5}).Definition;
        def.Instruments.clear();
        def.Timeline = tlId;
        def.Flags = 0x1800;

        System loopSys(1000);
        loopSys.SetMixBlock(0);
        loopSys.LoadBank(std::move(loopProj));
        auto ev = loopSys.CreateInstance({5});
        ev->Start();
        ev->GetDetails().SetPaused(true);
        ev->Seek(480); // Paused right at loop boundary duration = 480.
        if (!ev->IsPlaying() || ev->GetDetails().Position != 480) {
            throw std::runtime_error("Event did not pause cleanly at loop boundary duration");
        }
        std::vector<float> buf(2 * 30);
        ev->GetDetails().SetPaused(false);
        loopSys.Render(buf.data(), 5); // Must Prepare() and loop to 0 + 5*48 = 240 without stopping.
        if (!ev->IsPlaying() || ev->GetTimelinePosition() != 240) {
            throw std::runtime_error("Unpausing at loop boundary at duration stopped prematurely or did not loop");
        }

        // Sustain boundary at duration (both delayed mid-chunk unpause and direct bus unpause).
        auto susProj = makeBaseProject();
        auto& sTl = susProj.Timelines[tlId];
        sTl.Definition.Id = tlId;
        sTl.Definition.Markers.push_back({endMarker, 480, "end", 0});
        sTl.Definition.SustainPoints.push_back({480, Condition(std::string_view{})});
        auto& sDef = susProj.Events.at({5}).Definition;
        sDef.Instruments.clear();
        sDef.Timeline = tlId;
        sDef.SchedulingMode = 1;
        sDef.Flags = 0x1800;

        System susSys(1000);
        susSys.SetMixBlock(5); // delay = 10 frames = 480 ticks.
        susSys.LoadBank(std::move(susProj));
        auto sEv = susSys.CreateInstance({5});
        sEv->Start();
        susSys.Render(buf.data(), 10);
        sEv->SetPaused(true);
        susSys.Render(buf.data(), 20);
        if (!sEv->IsPlaying() || sEv->GetDetails().Position != 480) {
            throw std::runtime_error("Event did not pause cleanly at sustain boundary duration");
        }
        sEv->SetPaused(false);
        susSys.Render(buf.data(), 20);
        if (sEv->GetState() != PlaybackState::Sustaining) {
            throw std::runtime_error("Delayed unpause at sustain boundary at duration did not enter Sustaining");
        }
        sEv->GetDetails().SetPaused(true);
        susSys.Render(buf.data(), 10);
        sEv->GetDetails().SetPaused(false);
        susSys.Render(buf.data(), 20);
        if (sEv->GetState() != PlaybackState::Sustaining) {
            throw std::runtime_error("Direct bus unpause at sustain boundary at duration stopped prematurely");
        }
    }

    // System::UnloadBank must stop/clear cross-bank nested descendants and prune retained instances.
    {
        const Bank::Guid masterBus{2};
        const Bank::Guid bankMaster{90}, bankChild{91}, bankParent{92};
        const Bank::Guid childEv{93}, childBus{94}, childInst{95};
        const Bank::Guid otherEv{96}, otherBus{97}, otherInst{98};
        const Bank::Guid parentEv{99}, parentBus{100}, linkInst{101};

        Project masterProj{};
        masterProj.Id = bankMaster;
        auto& root = masterProj.Buses[masterBus];
        root.Id = masterBus;
        root.Kind = BusKind::Master;
        root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

        Project childProj{};
        childProj.Id = bankChild;
        auto& cBus = childProj.Buses[childBus];
        cBus.Id = childBus;
        cBus.Kind = BusKind::Group;
        cBus.Routing.Bus = masterBus;
        cBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& cInst = childProj.Instruments[childInst];
        cInst.Definition.Id = childInst;
        cInst.Definition.Source = ProgrammerInstrument{"child"};
        cInst.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        cInst.Settings.Routing.Bus = childBus;
        cInst.Settings.MaximumInstances = 4;
        auto& cDef = childProj.Events[childEv].Definition;
        cDef.Id = childEv;
        cDef.InputBus = masterBus;
        cDef.MasterBus = childBus;
        cDef.MaximumInstances = 4;
        cDef.Flags = 0x1800;
        cDef.Instruments = {childInst};

        auto& oBus = childProj.Buses[otherBus];
        oBus.Id = otherBus;
        oBus.Kind = BusKind::Group;
        oBus.Routing.Bus = masterBus;
        oBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& oInst = childProj.Instruments[otherInst];
        oInst.Definition.Id = otherInst;
        oInst.Definition.Source = ProgrammerInstrument{"other"};
        oInst.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        oInst.Settings.Routing.Bus = otherBus;
        oInst.Settings.MaximumInstances = 4;
        auto& oDef = childProj.Events[otherEv].Definition;
        oDef.Id = otherEv;
        oDef.InputBus = masterBus;
        oDef.MasterBus = otherBus;
        oDef.MaximumInstances = 4;
        oDef.Flags = 0x1800;
        oDef.Instruments = {otherInst};

        Project parentProj{};
        parentProj.Id = bankParent;
        auto& pBus = parentProj.Buses[parentBus];
        pBus.Id = parentBus;
        pBus.Kind = BusKind::Group;
        pBus.Routing.Bus = masterBus;
        pBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& lInst = parentProj.Instruments[linkInst];
        lInst.Definition.Id = linkInst;
        lInst.Definition.Source = EventInstrument{childEv, 0, {}};
        lInst.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        lInst.Settings.Routing.Bus = parentBus;
        lInst.Settings.MaximumInstances = 4;
        auto& pDef = parentProj.Events[parentEv].Definition;
        pDef.Id = parentEv;
        pDef.InputBus = masterBus;
        pDef.MasterBus = parentBus;
        pDef.MaximumInstances = 4;
        pDef.Flags = 0x1800;
        pDef.Instruments = {linkInst};

        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(masterProj));
        sys.LoadBank(std::move(childProj));
        sys.LoadBank(std::move(parentProj));
        sys.SetProgrammerSoundFactory(makeTone(1000, 500, 0.5f));

        auto other = sys.CreateInstance(otherEv);
        other->Start();
        std::weak_ptr<EventInstance> parentWeak, childWeak;
        {
            auto parent = sys.CreateInstance(parentEv);
            parentWeak = parent;
            parent->Start();
            std::vector<float> buf(2 * 10);
            sys.Render(buf.data(), 10);
            for (const auto& entry : sys.GetContext().Events) {
                if (auto inst = entry.lock(); inst && inst->GetId() == childEv) childWeak = inst;
            }
            if (childWeak.expired()) throw std::runtime_error("Cross-bank nested child event was not created");
        }
        // Unload parent bank while parent & nested child are only kept alive by retained.
        sys.UnloadBank(bankParent);
        if (!parentWeak.expired() || !childWeak.expired()) {
            throw std::runtime_error("UnloadBank leaked parent or cross-bank nested child via retained/Routing");
        }
        std::vector<float> buf(2 * 80);
        sys.Render(buf.data(), 80);
        if (!other->IsPlaying() || std::abs(buf.back() - 0.5f) > 0.01f) {
            throw std::runtime_error("UnloadBank disrupted unrelated playing event in child bank (playing="
                + std::to_string(other->IsPlaying()) + " sample=" + std::to_string(buf.back()) + ")");
        }
        sys.UnloadBank(bankChild);
        sys.UnloadBank(bankMaster);
    }

    // EventInstance::Start() must snap pre-start parameters before Admit()/EntryPriority() evaluates quietest stealing.
    {
        auto project = makeBaseProject();
        const Bank::Guid volParam{110}, volLayout{111}, volCurve{112}, volCtrl{113};
        Parameter param{};
        param.Id = volParam;
        param.Flags = 4;
        param.Name = "vol";
        param.Minimum = 0.f;
        param.Maximum = 1.f;
        param.Default = 0.f;
        param.SeekSpeed = 2.f;
        param.DescendingSeekSpeed = 2.f;
        project.Parameters[volParam] = std::move(param);
        project.Curves.emplace(volCurve, Curve(volCurve, volParam, {{0u, -80.f, 0.f, Interpolation::Exponential}, {0x3f800000u, 0.f, 0.f, Interpolation::Exponential}}));
        project.Controllers[volCtrl] = {volCtrl, {3}, volCurve, 0};
        project.ParameterLayouts[volLayout] = {volLayout, volParam, {}, 0, {volCtrl}};
        Property vol{};
        vol.Id = 0;
        vol.Resolution = 5;
        vol.Curves = {volCtrl};
        project.Buses.at({3}).Properties.emplace(0, vol);
        auto& def = project.Events.at({5}).Definition;
        def.MaximumInstances = 1;
        def.Stealing = StealingMode::Quietest;
        def.ParameterLayouts.push_back(volLayout);

        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(project));
        sys.SetProgrammerSoundFactory(makeTone(1000, 1000));
        auto a = sys.CreateInstance({5});
        a->SetParameter(volParam, 0.5f);
        a->Start();
        std::vector<float> buf(2 * 10);
        sys.Render(buf.data(), 10);
        auto b = sys.CreateInstance({5});
        b->SetParameter(volParam, 1.f);
        b->Start();
        if (!b->IsPlaying() || a->GetState() == PlaybackState::Playing) {
            throw std::runtime_error("Quietest stealing ignored pre-start automated volume parameter");
        }
        auto c = sys.CreateInstance({5});
        c->SetParameter(volParam, 0.25f);
        c->Start();
        if (c->IsPlaying() || !b->IsPlaying()) {
            throw std::runtime_error("Quieter pre-start instance stole from louder playing instance");
        }
    }

    // TimelineMarkerEvent and EventInstance::ConsumeMarkers() accuracy across timeline features.
    {
        const auto checkMarkers = [](const std::vector<TimelineMarkerEvent>& got,
                                     const std::vector<std::pair<std::string, std::uint32_t>>& expected,
                                     const char* message) {
            if (got.size() != expected.size()) throw std::runtime_error(message);
            for (std::size_t i = 0; i < got.size(); ++i) {
                if (got[i].Name != expected[i].first || got[i].Position != expected[i].second) {
                    throw std::runtime_error(message);
                }
            }
        };

        // 1. Chronological order (with tick-0 marker & ties), unnamed region filtering, and stop preservation.
        {
            auto project = makeBaseProject();
            const Bank::Guid tlId{120};
            auto& tl = project.Timelines[tlId];
            tl.Definition.Id = tlId;
            tl.Definition.Markers.push_back({{121}, 960, "third", 0});
            tl.Definition.Markers.push_back({{122}, 0, "zero", 0});
            tl.Definition.Markers.push_back({{123}, 480, "", 480});
            tl.Definition.Markers.push_back({{124}, 480, "mid_a", 0});
            tl.Definition.Markers.push_back({{125}, 480, "mid_b", 0});
            tl.Definition.Markers.push_back({{126}, 1440, "end", 0});
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = tlId;
            def.Flags = 0x1800;

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            if (!ev->ConsumeMarkers().empty()) throw std::runtime_error("Markers fired before timeline advanced");
            std::vector<float> buf(2 * 40);
            sys.Render(buf.data(), 15); // [0, 720)
            checkMarkers(ev->ConsumeMarkers(), {{"zero", 0}, {"mid_a", 480}, {"mid_b", 480}},
                "Chronological order or unnamed region filtering failed");
            if (!ev->ConsumeMarkers().empty()) throw std::runtime_error("ConsumeMarkers did not drain queue");
            sys.Render(buf.data(), 30); // [720, 2160) -> hits third (960) and end (1440) then stops.
            if (ev->IsPlaying()) throw std::runtime_error("Expected timeline event to finish after end marker");
            checkMarkers(ev->ConsumeMarkers(), {{"third", 960}, {"end", 1440}},
                "Markers reached before natural stop were not preserved");

            // Restarting must clear unconsumed markers from a previous playback.
            ev->Start();
            sys.Render(buf.data(), 5);
            ev->Start();
            if (!ev->ConsumeMarkers().empty()) throw std::runtime_error("Start() did not clear previous unconsumed markers");
        }

        // A loop region can be entirely anonymous. No callback can consume
        // its history, so only the current planning window should be kept.
        {
            auto project = makeBaseProject();
            const Bank::Guid timeline{127}, destination{128};
            auto& loop = project.Timelines[timeline];
            loop.Definition.Id = timeline;
            loop.Definition.Markers.push_back({destination, 0, "", 960});
            Transition repeat{};
            repeat.Start = repeat.End = 960;
            repeat.Destination = destination;
            repeat.Probability = 100;
            loop.Transitions.push_back(repeat);
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = timeline;
            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            std::array<float, 40> buffer{};
            sys.Render(buffer.data(), 20);
            const auto first = ev->GetDetails().BufferedSpanCount();
            for (int i = 0; i < 100; ++i) sys.Render(buffer.data(), 20);
            if (!ev->IsPlaying() || !ev->ConsumeMarkers().empty())
                throw std::runtime_error("Unnamed timeline region stopped looping or emitted callbacks");
            if (ev->GetDetails().BufferedSpanCount() > first)
                throw std::runtime_error("Timeline without named markers retained past loop spans");
        }

        // 2. Backward loop: NO repeated intro marker and NO outro marker.
        {
            auto project = makeBaseProject();
            const Bank::Guid tlId{130}, loopStart{131};
            auto& tl = project.Timelines[tlId];
            tl.Definition.Id = tlId;
            tl.Definition.Markers.push_back({{132}, 0, "intro", 0});
            tl.Definition.Markers.push_back({loopStart, 480, "loop_a", 0});
            tl.Definition.Markers.push_back({{133}, 960, "loop_b", 0});
            tl.Definition.Markers.push_back({{134}, 2400, "outro", 0});
            Transition loop{};
            loop.Start = 1440;
            loop.End = 1440;
            loop.Destination = loopStart;
            loop.Probability = 100;
            tl.Transitions.push_back(loop);
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = tlId;

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            std::vector<float> buf(2 * 60);
            sys.Render(buf.data(), 60); // 10 intro + 20 loop + 20 loop + 10 half-loop
            checkMarkers(ev->ConsumeMarkers(), {
                {"intro", 0}, {"loop_a", 480}, {"loop_b", 960}, {"loop_a", 480}, {"loop_b", 960}, {"loop_a", 480}
            }, "Backward loop emitted intro/outro or missed looped markers");
        }

        // 3. Forward transition: NO skipped markers.
        {
            auto project = makeBaseProject();
            const Bank::Guid tlId{140}, destId{141};
            auto& tl = project.Timelines[tlId];
            tl.Definition.Id = tlId;
            tl.Definition.Markers.push_back({{142}, 0, "begin", 0});
            tl.Definition.Markers.push_back({{143}, 960, "skipped", 0});
            tl.Definition.Markers.push_back({destId, 1920, "dest", 0});
            tl.Definition.Markers.push_back({{144}, 2400, "after", 0});
            tl.Definition.Markers.push_back({{145}, 2880, "end", 0});
            Transition fwd{};
            fwd.Start = 480;
            fwd.End = 480;
            fwd.Destination = destId;
            fwd.Probability = 100;
            tl.Transitions.push_back(fwd);
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = tlId;

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            std::vector<float> buf(2 * 25);
            sys.Render(buf.data(), 25); // 10 frames [0,480) + jump + 15 frames [1920,2640)
            checkMarkers(ev->ConsumeMarkers(), {{"begin", 0}, {"dest", 1920}, {"after", 2400}},
                "Forward transition emitted skipped marker or missed destination markers");
        }

        // 4. Delayed Seek(): preserves pre-seek markers and emits NO spurious skipped markers.
        {
            auto project = makeBaseProject();
            const Bank::Guid tlId{150};
            auto& tl = project.Timelines[tlId];
            tl.Definition.Id = tlId;
            tl.Definition.Markers.push_back({{151}, 0, "m0", 0});
            tl.Definition.Markers.push_back({{152}, 240, "m1", 0});
            tl.Definition.Markers.push_back({{153}, 1440, "skipped", 0});
            tl.Definition.Markers.push_back({{154}, 2400, "dest", 0});
            tl.Definition.Markers.push_back({{155}, 2640, "after", 0});
            tl.Definition.Markers.push_back({{156}, 4800, "end", 0});
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = tlId;
            def.SchedulingMode = 1;

            System sys(1000);
            sys.SetMixBlock(5); // delay = 10 frames (480 ticks).
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            std::vector<float> buf(2 * 20);
            sys.Render(buf.data(), 12); // 10 delay + 2 playing -> [0, 96): m0 queued, not yet consumed.
            ev->Seek(2400);             // delayed by 10 frames -> plays [96, 576) (hits m1), then jumps to 2400.
            sys.Render(buf.data(), 20); // 10 pre-seek + 10 post-seek [2400, 2880) -> hits dest & after.
            checkMarkers(ev->ConsumeMarkers(), {{"m0", 0}, {"m1", 240}, {"dest", 2400}, {"after", 2640}},
                "Delayed Seek lost pre-seek markers or emitted spurious markers");
        }

        // 5. Pause and explicit Stop(true) preserve queued markers without duplicates.
        {
            auto project = makeBaseProject();
            const Bank::Guid tlId{160};
            auto& tl = project.Timelines[tlId];
            tl.Definition.Id = tlId;
            tl.Definition.Markers.push_back({{161}, 0, "a", 0});
            tl.Definition.Markers.push_back({{162}, 480, "b", 0});
            tl.Definition.Markers.push_back({{163}, 960, "c", 0});
            tl.Definition.Markers.push_back({{164}, 1920, "end", 0});
            auto& def = project.Events.at({5}).Definition;
            def.Instruments.clear();
            def.Timeline = tlId;

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance({5});
            ev->Start();
            std::vector<float> buf(2 * 30);
            sys.Render(buf.data(), 15); // [0, 720): a, b
            ev->GetDetails().SetPaused(true);
            sys.Render(buf.data(), 30); // paused: no new markers
            ev->GetDetails().SetPaused(false);
            sys.Render(buf.data(), 10); // [720, 1200): c
            ev->Stop(true);
            checkMarkers(ev->ConsumeMarkers(), {{"a", 0}, {"b", 480}, {"c", 960}},
                "Pause or Stop(true) corrupted or cleared queued markers");
        }
    }

    // RuntimeContext::Render() must clear stale Commands on exception and tolerate Events reallocation in EventError.
    {
        // 1. Stale Commands cleared on exception (instantaneous command start cycle).
        {
            auto project = makeBaseProject();
            const Bank::Guid cycleInst{170}, cycleEv{171};
            auto& cmdInst = project.Instruments[cycleInst];
            cmdInst.Definition.Id = cycleInst;
            cmdInst.Definition.Source = CommandInstrument{4, cycleEv, 0.f};
            cmdInst.Settings.Properties = {{2, 0.f}, {8, 100.f}};
            cmdInst.Settings.Routing.Bus = {3};
            cmdInst.Settings.MaximumInstances = 4;
            auto& cDef = project.Events[cycleEv].Definition;
            cDef.Id = cycleEv;
            cDef.InputBus = {2};
            cDef.MasterBus = {3};
            cDef.MaximumInstances = 4;
            cDef.Flags = 0x1800;
            cDef.Instruments = {cycleInst};

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            auto ev = sys.CreateInstance(cycleEv);
            ev->Start();
            std::vector<float> buf(2 * 10);
            bool threw = false;
            try { sys.Render(buf.data(), 10); }
            catch (const FormatError&) { threw = true; }
            if (!threw) throw std::runtime_error("Instantaneous command start cycle did not throw");
            if (!sys.GetContext().Commands.empty()) {
                throw std::runtime_error("RuntimeContext::Render() retained stale Commands after exception");
            }
            sys.Render(buf.data(), 10);
        }

        // 2. EventError calling CreateInstance() reallocating Events must not invalidate iteration.
        {
            auto project = makeBaseProject();
            const Bank::Guid badTl{172}, badInst{173}, badEv{174};
            auto& bi = project.Instruments[badInst];
            bi.Definition.Id = badInst;
            bi.Definition.Source = CommandInstrument{99, Bank::Guid{}, 0.f};
            bi.Settings.Properties = {{2, 0.f}, {8, 100.f}};
            bi.Settings.Routing.Bus = {3};
            bi.Settings.MaximumInstances = 4;
            auto& tl = project.Timelines[badTl];
            tl.Definition.Id = badTl;
            tl.Definition.Triggered.push_back({badInst, 48, 480});
            auto& bDef = project.Events[badEv].Definition;
            bDef.Id = badEv;
            bDef.InputBus = {2};
            bDef.MasterBus = {3};
            bDef.Timeline = badTl;
            bDef.MaximumInstances = 4;
            bDef.Flags = 0x1800;

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 200, 0.5f));
            std::vector<std::shared_ptr<EventInstance>> spawned;
            bool errorHandled = false;
            sys.GetContext().EventError = [&](const Bank::Guid& id, const char* msg) {
                if (id == badEv && msg && *msg != '\0') errorHandled = true;
                for (int k = 0; k < 64; ++k) spawned.push_back(sys.CreateInstance({5}));
            };
            auto bad = sys.CreateInstance(badEv);
            auto good = sys.CreateInstance({5});
            bad->Start();
            good->Start();
            std::vector<float> buf(2 * 80);
            sys.Render(buf.data(), 80);
            if (!errorHandled || bad->IsPlaying() || !good->IsPlaying() || spawned.size() != 64
                || std::abs(buf.back() - 0.5f) > 0.01f) {
                throw std::runtime_error("EventError reallocating Events broke RuntimeContext::Render()");
            }
        }
    }

    // System::UnloadBank() must immediately clear/re-collect active snapshot layers on BusGraph.
    {
        const Bank::Guid masterBus{2}, groupBus{180}, bankMaster{181}, bankSnapA{182}, bankSnapB{183};
        const Bank::Guid snapAId{184}, snapEvA{185}, snapBusA{186}, snapBId{187}, snapEvB{188}, snapBusB{189};

        Project masterProj{};
        masterProj.Id = bankMaster;
        auto& root = masterProj.Buses[masterBus];
        root.Id = masterBus;
        root.Kind = BusKind::Master;
        root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
        auto& group = masterProj.Buses[groupBus];
        group.Id = groupBus;
        group.Kind = BusKind::Group;
        group.Routing.Bus = masterBus;
        group.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

        const auto makeSnapBank = [&](const Bank::Guid& bankId, const Bank::Guid& busId, const Bank::Guid& snapId,
                                      const Bank::Guid& evId, std::int32_t priority, float semitones) {
            Project proj{};
            proj.Id = bankId;
            auto& bus = proj.Buses[busId];
            bus.Id = busId;
            bus.Kind = BusKind::Group;
            bus.Routing.Bus = masterBus;
            bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            auto& snap = proj.Snapshots[snapId];
            snap.Id = snapId;
            snap.Priority = priority;
            snap.Intensity = 100.f;
            snap.Resolution = SnapshotResolution::Replace;
            snap.Values.push_back({1000, groupBus, 1, semitones});
            auto& def = proj.Events[evId].Definition;
            def.Id = evId;
            def.InputBus = masterBus;
            def.MasterBus = busId;
            def.Snapshot = snapId;
            def.MaximumInstances = 4;
            def.Flags = 0x1802;
            return proj;
        };

        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(masterProj));
        sys.LoadBank(makeSnapBank(bankSnapA, snapBusA, snapAId, snapEvA, 1, 12.f));
        sys.LoadBank(makeSnapBank(bankSnapB, snapBusB, snapBId, snapEvB, 2, -12.f));
        sys.GetContext().Buses.Resolve(groupBus);

        auto instA = sys.CreateInstance(snapEvA);
        auto instB = sys.CreateInstance(snapEvB);
        instA->Start();
        instB->Start();
        std::vector<float> buf(2 * 10);
        sys.Render(buf.data(), 10);
        if (std::abs(sys.GetContext().Buses.GetMixer(groupBus).GetPitch() - 0.5f) > 0.001f) {
            throw std::runtime_error("Expected active snapshots to apply priority-2 pitch");
        }
        sys.UnloadBank(bankSnapB);
        if (std::abs(sys.GetContext().Buses.GetMixer(groupBus).GetPitch() - 2.0f) > 0.001f) {
            throw std::runtime_error("UnloadBank did not immediately re-collect remaining live snapshots");
        }
        sys.UnloadBank(bankSnapA);
        if (std::abs(sys.GetContext().Buses.GetMixer(groupBus).GetPitch() - 1.0f) > 0.001f) {
            throw std::runtime_error("UnloadBank left stale snapshot layers on BusGraph");
        }
        sys.UnloadBank(bankMaster);
    }

    // System::UnloadBank() must prune unloaded PlaylistCursor entries from global PlaylistState.
    {
        const Bank::Guid masterBus{2}, bankMaster{190}, bankPlay{191};
        const Bank::Guid evBus{192}, multiId{193}, childA{194}, childB{195}, playEv{196};

        Project masterProj{};
        masterProj.Id = bankMaster;
        auto& root = masterProj.Buses[masterBus];
        root.Id = masterBus;
        root.Kind = BusKind::Master;
        root.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

        Project playProj{};
        playProj.Id = bankPlay;
        auto& bus = playProj.Buses[evBus];
        bus.Id = evBus;
        bus.Kind = BusKind::Group;
        bus.Routing.Bus = masterBus;
        bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

        auto& instA = playProj.Instruments[childA];
        instA.Definition.Id = childA;
        instA.Definition.Source = ProgrammerInstrument{"first"};
        instA.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        instA.Settings.MaximumInstances = 4;

        auto& instB = playProj.Instruments[childB];
        instB.Definition.Id = childB;
        instB.Definition.Source = ProgrammerInstrument{"second"};
        instB.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        instB.Settings.MaximumInstances = 4;

        auto& multi = playProj.Instruments[multiId];
        multi.Definition.Id = multiId;
        multi.Definition.Source = MultiInstrument{};
        multi.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        multi.Settings.Routing.Bus = evBus;
        multi.Settings.MaximumInstances = 4;
        multi.Variants = Playlist{3, 1, {{childA, 1.f}, {childB, 1.f}}};

        auto& def = playProj.Events[playEv].Definition;
        def.Id = playEv;
        def.InputBus = masterBus;
        def.MasterBus = evBus;
        def.MaximumInstances = 4;
        def.Flags = 0x1800;
        def.Instruments = {multiId};

        System sys(1000);
        sys.SetMixBlock(0);
        sys.LoadBank(std::move(masterProj));
        sys.LoadBank(playProj);
        std::vector<std::string> triggered;
        sys.SetProgrammerSoundFactory([&](const std::string& name) {
            triggered.push_back(name);
            auto pcm = std::make_shared<Audio::PcmData>();
            pcm->Layout = {1000, 2, 10};
            pcm->Samples.assign(20, 1.f);
            return std::make_unique<Audio::PcmSource>(pcm);
        });

        auto first = sys.CreateInstance(playEv);
        first->Start();
        std::vector<float> buf(2 * 20);
        sys.Render(buf.data(), 20);
        std::weak_ptr<PlaylistCursor> cursorWeak = sys.GetContext().Playlists.Acquire(multiId);
        if (triggered != std::vector<std::string>{"first"} || cursorWeak.expired()) {
            throw std::runtime_error("Expected global playlist cursor to advance on first play");
        }
        sys.UnloadBank(bankPlay);
        if (!cursorWeak.expired()) {
            throw std::runtime_error("UnloadBank did not prune unloaded PlaylistCursor from global PlaylistState");
        }
        sys.LoadBank(playProj);
        auto afterReload = sys.CreateInstance(playEv);
        afterReload->Start();
        sys.Render(buf.data(), 20);
        if (triggered != std::vector<std::string>{"first", "first"}) {
            throw std::runtime_error("Reloaded bank reused stale global PlaylistCursor state");
        }
        sys.UnloadBank(bankPlay);
        sys.UnloadBank(bankMaster);
    }

    // Group Bus MaximumInstances & StealingMode enforcement:
    // Reject, Oldest, Quietest (with child bus gain weighting), atomic rollback
    // when outer bus rejects, nested child exclusion, and Virtualize.
    {
        if (Bus{}.MaximumInstances != std::numeric_limits<std::int32_t>::max()) {
            throw std::runtime_error("Bus::MaximumInstances did not default to INT32_MAX");
        }
        const auto addGroupBus = [](Project& project, const Bank::Guid& id, const Bank::Guid& parent,
                                    std::int32_t maxInstances, StealingMode mode, float volumeDb = 0.f) {
            auto& bus = project.Buses[id];
            bus.Id = id;
            bus.Kind = BusKind::Group;
            bus.Routing.Bus = parent;
            bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            bus.MaximumInstances = maxInstances;
            bus.StealingMode = static_cast<std::int32_t>(mode);
            bus.Levels.VolumeDecibels = volumeDb;
        };
        const auto addSimpleEvent = [](Project& project, const Bank::Guid& evId, const Bank::Guid& masterBusId,
                                       const Bank::Guid& instId, const Bank::Guid& inputBus,
                                       std::uint32_t maxInstances, StealingMode mode) {
            auto& bus = project.Buses[masterBusId];
            bus.Id = masterBusId;
            bus.Kind = BusKind::Group;
            bus.Routing.Bus = inputBus;
            bus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);

            auto& inst = project.Instruments[instId];
            inst.Definition.Id = instId;
            inst.Definition.Source = ProgrammerInstrument{"tone"};
            inst.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
            inst.Settings.Routing.Bus = masterBusId;
            inst.Settings.MaximumInstances = 4;

            auto& def = project.Events[evId].Definition;
            def.Id = evId;
            def.InputBus = inputBus;
            def.MasterBus = masterBusId;
            def.MaximumInstances = maxInstances;
            def.Stealing = mode;
            def.Flags = 0x1800;
            def.Instruments = {instId};
        };

        // 1. Group Bus Reject across distinct events.
        {
            auto project = makeBaseProject();
            const Bank::Guid group{200, 1}, evA{200, 2}, busA{200, 3}, instA{200, 4};
            const Bank::Guid evB{200, 5}, busB{200, 6}, instB{200, 7};
            addGroupBus(project, group, {2}, 2, StealingMode::Reject);
            addSimpleEvent(project, evA, busA, instA, group, 4, StealingMode::Oldest);
            addSimpleEvent(project, evB, busB, instB, group, 4, StealingMode::Oldest);

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000));

            auto a1 = sys.CreateInstance(evA);
            auto b1 = sys.CreateInstance(evB);
            auto a2 = sys.CreateInstance(evA);
            a1->Start();
            b1->Start();
            a2->Start();
            if (!a1->IsPlaying() || !b1->IsPlaying() || a2->IsPlaying()) {
                throw std::runtime_error("Group Bus Reject failed to reject instance above bus limit");
            }
            a1->Stop(true);
            a2->Start();
            if (!a2->IsPlaying() || !b1->IsPlaying()) {
                throw std::runtime_error("Group Bus Reject did not admit after slot freed");
            }
        }

        // 2. Group Bus Oldest steals oldest instance across distinct events.
        {
            auto project = makeBaseProject();
            const Bank::Guid group{201, 1}, evA{201, 2}, busA{201, 3}, instA{201, 4};
            const Bank::Guid evB{201, 5}, busB{201, 6}, instB{201, 7};
            addGroupBus(project, group, {2}, 2, StealingMode::Oldest);
            addSimpleEvent(project, evA, busA, instA, group, 4, StealingMode::Reject);
            addSimpleEvent(project, evB, busB, instB, group, 4, StealingMode::Reject);

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000));

            auto a1 = sys.CreateInstance(evA);
            auto b1 = sys.CreateInstance(evB);
            auto b2 = sys.CreateInstance(evB);
            auto a2 = sys.CreateInstance(evA);
            a1->Start();
            b1->Start();
            b2->Start();
            if (a1->IsPlaying() || !b1->IsPlaying() || !b2->IsPlaying()) {
                throw std::runtime_error("Group Bus Oldest did not steal oldest cross-event instance");
            }
            a2->Start();
            if (b1->IsPlaying() || !b2->IsPlaying() || !a2->IsPlaying()) {
                throw std::runtime_error("Group Bus Oldest did not steal second oldest cross-event instance");
            }
        }

        // 3. Group Bus Quietest reflects intermediate child bus gains (and treats 0 / INT32_MAX as unlimited).
        {
            auto project = makeBaseProject();
            const Bank::Guid shared{202, 1}, quietChild{202, 2}, loudChild{202, 3};
            const Bank::Guid evQ{202, 4}, busQ{202, 5}, instQ{202, 6};
            const Bank::Guid evL{202, 7}, busL{202, 8}, instL{202, 9};
            addGroupBus(project, shared, {2}, 1, StealingMode::Quietest);
            addGroupBus(project, quietChild, shared, std::numeric_limits<std::int32_t>::max(), StealingMode::Reject, -12.f);
            addGroupBus(project, loudChild, shared, 0, StealingMode::Reject, 0.f);
            addSimpleEvent(project, evQ, busQ, instQ, quietChild, 4, StealingMode::Oldest);
            addSimpleEvent(project, evL, busL, instL, loudChild, 4, StealingMode::Oldest);

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000));

            auto q1 = sys.CreateInstance(evQ);
            q1->SetMix(1.0f, 1.0f); // Effective at shared bus: ~0.251
            q1->Start();

            auto l1 = sys.CreateInstance(evL);
            l1->SetMix(0.5f, 1.0f); // Effective at shared bus: 0.5 > ~0.251
            l1->Start();
            if (q1->IsPlaying() || !l1->IsPlaying()) {
                throw std::runtime_error("Group Bus Quietest ignored child bus attenuation when stealing");
            }

            auto q2 = sys.CreateInstance(evQ);
            q2->SetMix(1.0f, 1.0f); // Effective at shared bus: ~0.251 < 0.5
            q2->Start();
            if (q2->IsPlaying() || !l1->IsPlaying()) {
                throw std::runtime_error("Group Bus Quietest allowed quieter child-bus event to steal louder event");
            }

            // Boosting child bus user volume must immediately update Quietest comparison.
            sys.SetBusVolume(quietChild, 4.0f); // Effective at shared bus: ~1.005 > 0.5
            q2->Start();
            if (!q2->IsPlaying() || l1->IsPlaying()) {
                throw std::runtime_error("Group Bus Quietest did not reflect updated child bus user volume");
            }
        }

        // 4. Atomic rollback when outer bus rejects (inner planned victim stays alive)
        //    and planned victim exclusion when inner victim belongs to outer bus.
        {
            auto project = makeBaseProject();
            const Bank::Guid outerGroup{203, 1}, innerGroup{203, 2};
            const Bank::Guid childEv{203, 3}, childBus{203, 4}, childInst{203, 5};
            const Bank::Guid siblingEv{203, 6}, siblingBus{203, 7}, siblingInst{203, 8};
            const Bank::Guid parentEv{203, 9}, parentBus{203, 10}, linkInst{203, 11};
            const Bank::Guid outerQuietest{203, 12}, qParentEv{203, 13}, qParentBus{203, 14}, qLinkInst{203, 15};
            const Bank::Guid qChildEv{203, 16}, qChildBus{203, 17}, qChildInst{203, 18};

            addGroupBus(project, outerGroup, {2}, 1, StealingMode::Reject);
            addGroupBus(project, innerGroup, outerGroup, 1, StealingMode::Oldest);
            addSimpleEvent(project, childEv, childBus, childInst, innerGroup, 1, StealingMode::Oldest);
            addSimpleEvent(project, siblingEv, siblingBus, siblingInst, innerGroup, 4, StealingMode::Oldest);

            auto& pBus = project.Buses[parentBus];
            pBus.Id = parentBus;
            pBus.Kind = BusKind::Group;
            pBus.Routing.Bus = outerGroup;
            pBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            auto& link = project.Instruments[linkInst];
            link.Definition.Id = linkInst;
            link.Definition.Source = EventInstrument{childEv, 0, {}};
            link.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
            link.Settings.Routing.Bus = parentBus;
            link.Settings.MaximumInstances = 4;
            auto& pDef = project.Events[parentEv].Definition;
            pDef.Id = parentEv;
            pDef.InputBus = outerGroup;
            pDef.MasterBus = parentBus;
            pDef.MaximumInstances = 4;
            pDef.Stealing = StealingMode::Oldest;
            pDef.Flags = 0x1800;
            pDef.Instruments = {linkInst};

            addGroupBus(project, outerQuietest, {2}, 1, StealingMode::Quietest);
            addSimpleEvent(project, qChildEv, qChildBus, qChildInst, outerQuietest, 1, StealingMode::Oldest);
            auto& qpBus = project.Buses[qParentBus];
            qpBus.Id = qParentBus;
            qpBus.Kind = BusKind::Group;
            qpBus.Routing.Bus = outerQuietest;
            qpBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            auto& qLink = project.Instruments[qLinkInst];
            qLink.Definition.Id = qLinkInst;
            qLink.Definition.Source = EventInstrument{qChildEv, 0, {}};
            qLink.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
            qLink.Settings.Routing.Bus = qParentBus;
            qLink.Settings.MaximumInstances = 4;
            auto& qpDef = project.Events[qParentEv].Definition;
            qpDef.Id = qParentEv;
            qpDef.InputBus = outerQuietest;
            qpDef.MasterBus = qParentBus;
            qpDef.MaximumInstances = 4;
            qpDef.Stealing = StealingMode::Oldest;
            qpDef.Flags = 0x1800;
            qpDef.Instruments = {qLinkInst};

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000));

            // parent occupies outerGroup (1/1, Reject) and spawns nested childEv (occupying childEv 1/1, Oldest).
            auto parent = sys.CreateInstance(parentEv);
            parent->Start();
            std::shared_ptr<EventInstance> nestedChild;
            for (const auto& entry : sys.GetContext().Events) {
                if (auto inst = entry.lock(); inst && inst->GetId() == childEv) nestedChild = inst;
            }
            if (!nestedChild || !nestedChild->IsPlaying()) {
                throw std::runtime_error("Nested child event failed to start under parent on limited group bus");
            }
            // Top-level childEv plans nestedChild as event-level victim, then outerGroup Reject refuses it.
            // Atomic rollback must leave nestedChild alive!
            auto blocked = sys.CreateInstance(childEv);
            blocked->Start();
            if (blocked->IsPlaying() || !parent->IsPlaying() || !nestedChild->IsPlaying()) {
                throw std::runtime_error("Outer group bus rejection did not roll back planned inner victim");
            }
            parent->Stop(true);

            // When inner group bus victim IS on outerGroup, excluding planned victim allows replacement on outerGroup.
            auto firstTop = sys.CreateInstance(childEv);
            auto siblingTop = sys.CreateInstance(siblingEv);
            firstTop->Start();
            siblingTop->Start();
            if (firstTop->IsPlaying() || !siblingTop->IsPlaying()) {
                throw std::runtime_error("Inner planned victim was not excluded from outer group bus count");
            }
            siblingTop->Stop(true);

            // Atomic rollback on outer Quietest loss, then full commit when incoming wins outer Quietest.
            auto qParent = sys.CreateInstance(qParentEv);
            qParent->SetMix(1.0f, 1.0f);
            qParent->Start();
            std::shared_ptr<EventInstance> qNested;
            for (const auto& entry : sys.GetContext().Events) {
                if (auto inst = entry.lock(); inst && inst->GetId() == qChildEv) qNested = inst;
            }
            if (!qNested || !qNested->IsPlaying()) {
                throw std::runtime_error("Nested child under Quietest outer group bus failed to start");
            }
            auto quietIncoming = sys.CreateInstance(qChildEv);
            quietIncoming->SetMix(0.25f, 1.0f);
            quietIncoming->Start();
            if (quietIncoming->IsPlaying() || !qParent->IsPlaying() || !qNested->IsPlaying()) {
                throw std::runtime_error("Outer Quietest rejection did not roll back planned inner victim");
            }
            auto loudIncoming = sys.CreateInstance(qChildEv);
            loudIncoming->SetMix(2.0f, 1.0f);
            loudIncoming->Start();
            if (!loudIncoming->IsPlaying() || qParent->IsPlaying() || qNested->IsPlaying()) {
                throw std::runtime_error("Winning outer Quietest event did not commit planned victims");
            }
        }

        // 5. Nested child events are excluded from group bus limits.
        {
            auto project = makeBaseProject();
            const Bank::Guid limitedGroup{204, 1};
            const Bank::Guid childEv{204, 2}, childBus{204, 3}, childInst{204, 4};
            const Bank::Guid parentMasterEv{204, 5}, parentMasterBus{204, 6}, linkInst{204, 7};
            const Bank::Guid topEv{204, 8}, topBus{204, 9}, topInst{204, 10};

            addGroupBus(project, limitedGroup, {2}, 1, StealingMode::Reject);
            addSimpleEvent(project, childEv, childBus, childInst, limitedGroup, 4, StealingMode::Oldest);
            addSimpleEvent(project, topEv, topBus, topInst, limitedGroup, 4, StealingMode::Oldest);

            auto& pmBus = project.Buses[parentMasterBus];
            pmBus.Id = parentMasterBus;
            pmBus.Kind = BusKind::Group;
            pmBus.Routing.Bus = {2};
            pmBus.ChannelLayout = static_cast<unsigned>(Audio::SpeakerMode::Stereo);
            auto& link = project.Instruments[linkInst];
            link.Definition.Id = linkInst;
            link.Definition.Source = EventInstrument{childEv, 0, {}};
            link.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
            link.Settings.Routing.Bus = parentMasterBus;
            link.Settings.MaximumInstances = 4;
            auto& pmDef = project.Events[parentMasterEv].Definition;
            pmDef.Id = parentMasterEv;
            pmDef.InputBus = {2};
            pmDef.MasterBus = parentMasterBus;
            pmDef.MaximumInstances = 4;
            pmDef.Stealing = StealingMode::Oldest;
            pmDef.Flags = 0x1800;
            pmDef.Instruments = {linkInst};

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000, 0.5f));

            // Nested childEv has InputBus == limitedGroup, but runs nested under parentMasterEv (on Master).
            // It MUST NOT consume the 1/1 slot on limitedGroup.
            auto parent = sys.CreateInstance(parentMasterEv);
            parent->Start();
            auto top1 = sys.CreateInstance(topEv);
            auto top2 = sys.CreateInstance(topEv);
            top1->Start();
            top2->Start();
            if (!top1->IsPlaying() || top2->IsPlaying()) {
                throw std::runtime_error("Nested child event erroneously counted against mixer group bus limit");
            }
            std::vector<float> audio(2 * 80);
            sys.Render(audio.data(), 80);
            if (std::abs(audio.back() - 1.0f) > 0.05f) {
                throw std::runtime_error("Expected both nested child and top-level event to render audio");
            }
        }

        // 6. Group Bus Virtualize (child bus gain weighting and eventVirtual || busVirtual).
        {
            auto project = makeBaseProject();
            const Bank::Guid virtGroup{205, 1}, quietSub{205, 2}, loudSub{205, 3};
            const Bank::Guid evQ{205, 4}, busQ{205, 5}, instQ{205, 6};
            const Bank::Guid evL{205, 7}, busL{205, 8}, instL{205, 9};
            addGroupBus(project, virtGroup, {2}, 2, StealingMode::Virtualize);
            addGroupBus(project, quietSub, virtGroup, std::numeric_limits<std::int32_t>::max(), StealingMode::Reject, -12.f);
            addGroupBus(project, loudSub, virtGroup, std::numeric_limits<std::int32_t>::max(), StealingMode::Reject, 0.f);
            addSimpleEvent(project, evQ, busQ, instQ, quietSub, 4, StealingMode::Oldest);
            addSimpleEvent(project, evL, busL, instL, loudSub, 1, StealingMode::Virtualize);

            System sys(1000);
            sys.SetMixBlock(0);
            sys.LoadBank(std::move(project));
            sys.SetProgrammerSoundFactory(makeTone(1000, 1000));

            auto q1 = sys.CreateInstance(evQ);
            auto l1 = sys.CreateInstance(evL);
            auto l2 = sys.CreateInstance(evL);
            q1->SetMix(1.0f, 1.0f); // Effective at virtGroup: ~0.251
            l1->SetMix(0.6f, 1.0f); // Effective at virtGroup: 0.6 (eventVirtual = true, busVirtual = false)
            l2->SetMix(0.9f, 1.0f); // Effective at virtGroup: 0.9 (audible)
            q1->Start();
            l1->Start();
            l2->Start();

            std::vector<float> audio(2 * 20);
            sys.Render(audio.data(), 20);
            if (l2->IsVirtual() || !l1->IsVirtual() || !q1->IsVirtual()) {
                throw std::runtime_error("Group Bus Virtualize failed eventVirtual || busVirtual combination");
            }

            // Stopping l2 leaves l1 (1/1 on evL) and q1 (2/2 on virtGroup) both un-virtualized.
            l2->Stop(true);
            sys.Render(audio.data(), 20);
            if (l1->IsVirtual() || q1->IsVirtual()) {
                throw std::runtime_error("Group Bus Virtualize did not un-virtualize remaining instances");
            }
        }
    }
    // What FMOD 2.1.7 does with pauses, stops and seeks that overlap.
    {
        const auto fading = [&](std::uint32_t mode, float attack = 0) {
            auto project = makeBaseProject();
            const Bank::Guid modulator{95};
            Envelope envelope{};
            envelope.Initial = attack ? -80.f : 0.f;
            envelope.AttackMilliseconds = attack;
            envelope.Final = -80;
            envelope.ReleaseMilliseconds = 200;
            project.Modulators[modulator].Definition = {modulator, {3}, 0, 0, envelope};
            Property volume{};
            volume.Id = 0;
            volume.Modulators = {modulator};
            project.Buses.at({3}).Properties.emplace(0, volume);
            project.Events.at({5}).Definition.SchedulingMode = mode;
            return project;
        };
        const auto sounding = [](System& system, std::size_t frames) {
            std::vector<float> output(2 * frames);
            system.Render(output.data(), frames);
            return std::count_if(output.begin(), output.end(), [](float value) { return value != 0; }) / 2;
        };
        // At 1000 Hz a mix block of 10 frames gives a delay of 20.
        const auto prepare = [&](System& system, Project project, std::uint32_t block) {
            system.SetMixBlock(block);
            system.LoadBank(std::move(project));
            system.SetProgrammerSoundFactory(makeTone(1000, 5000));
            return system.CreateInstance({5});
        };
        {
            System system(1000);
            const auto instance = prepare(system, fading(1), 10);
            instance->Start();
            sounding(system, 30);
            instance->GetDetails().SetPaused(true);
            instance->Stop(false);
            if (sounding(system, 300) != 0 || instance->GetState() != PlaybackState::Stopping)
                throw std::runtime_error("A fading stop went through a paused bus");
            instance->GetDetails().SetPaused(false);
            if (sounding(system, 100) != 100 || !instance->IsPlaying()) throw std::runtime_error("The fade did not wait for its bus");
            sounding(system, 150);
            if (instance->IsPlaying()) throw std::runtime_error("The fade did not end after the pause of its bus");
        }
        {
            System system(1000);
            const auto instance = prepare(system, fading(1), 10);
            instance->Start();
            sounding(system, 30);
            instance->SetPaused(true);
            sounding(system, 30);
            instance->Stop(false);
            if (sounding(system, 300) != 0 || instance->GetState() != PlaybackState::Stopping)
                throw std::runtime_error("A stop let a paused event go on");
            instance->SetPaused(false);
            if (sounding(system, 100) != 80) throw std::runtime_error("The fade of a paused event did not go on after its delay");
        }
        {
            System system(1000);
            const auto instance = prepare(system, makeBaseProject(), 100);
            instance->Start();
            sounding(system, 10);
            instance->SetPaused(true);
            instance->Stop(false);
            if (sounding(system, 100) != 0 || instance->GetState() != PlaybackState::Stopping)
                throw std::runtime_error("The end of a mix block came during a pause");
            instance->SetPaused(false);
            if (sounding(system, 100) != 36 || instance->IsPlaying()) throw std::runtime_error("A paused event did not end with its mix block");
        }
        {
            System system(1000);
            const auto instance = prepare(system, fading(1), 10);
            instance->SetPaused(true);
            instance->Start();
            if (sounding(system, 100) != 0 || !instance->IsPlaying() || instance->GetTimelinePosition() != 0)
                throw std::runtime_error("A pause before the start was lost");
            instance->Start();
            if (sounding(system, 100) != 0) throw std::runtime_error("A second start ended a pause");
            instance->Stop(true);
            instance->Start();
            if (sounding(system, 100) != 0) throw std::runtime_error("A stop ended a pause");
            instance->SetPaused(false);
            // The first frame of a clip fades in from zero.
            if (sounding(system, 50) != 29) throw std::runtime_error("An event that started paused did not wait once");
        }
        {
            System system(1000);
            const auto instance = prepare(system, fading(1), 10);
            instance->Start();
            sounding(system, 30);
            instance->SetPaused(true);
            if (sounding(system, 5) != 5) throw std::runtime_error("A pause came before its delay");
            instance->GetDetails().SetPaused(true);
            if (sounding(system, 50) != 0) throw std::runtime_error("A paused bus sounded");
            instance->GetDetails().SetPaused(false);
            if (sounding(system, 50) != 15) throw std::runtime_error("The delay of a pause ran out while the bus was paused");
        }
        for (const bool pending : {false, true}) {
            System system(1000);
            const auto instance = prepare(system, fading(pending ? 1 : 0), 10);
            instance->Start();
            sounding(system, 30);
            if (pending) instance->Seek(4800);
            instance->Stop(false);
            sounding(system, 50);
            if (!pending) instance->Seek(4800);
            if (instance->GetState() != PlaybackState::Stopping) throw std::runtime_error("A seek revived a stopping event");
            sounding(system, 100);
            if (!instance->IsPlaying()) throw std::runtime_error("A seek cut a fade off");
            sounding(system, 70);
            if (instance->IsPlaying()) throw std::runtime_error("A seek started a fade again");
        }
        {
            System system(1000);
            const auto instance = prepare(system, fading(0, 100), 0);
            instance->Start();
            sounding(system, 200);
            instance->Seek(0);
            std::vector<float> output(2 * 70);
            system.Render(output.data(), 70);
            if (output.back() < 0.99f) throw std::runtime_error("A seek started the attack of an event again");
        }
        {
            // A pause that ends at once, just where the timeline reaches a sustain point.
            auto project = makeBaseProject();
            const Bank::Guid timeline{96}, marker{97};
            auto& model = project.Timelines[timeline];
            model.Definition.Id = timeline;
            model.Definition.Markers.push_back({marker, 480, "end", 0});
            model.Definition.SustainPoints.push_back({480, Condition(std::string_view{})});
            auto& definition = project.Events.at({5}).Definition;
            definition.Instruments.clear();
            definition.Timeline = timeline;
            definition.SchedulingMode = 1;
            System system(1000);
            const auto instance = prepare(system, std::move(project), 5);
            instance->Start();
            sounding(system, 10);
            instance->SetPaused(true);
            instance->SetPaused(false);
            sounding(system, 30);
            if (instance->GetState() != PlaybackState::Sustaining) throw std::runtime_error("A pause without length ended an event at its sustain point");
        }
    }
}
