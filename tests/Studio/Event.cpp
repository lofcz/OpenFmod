#include "OpenFmod/Studio/Event/Model.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "../Data/Writer.hpp"
#include <algorithm>
#include <array>
#include <cmath>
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
        std::vector<float> tail(2 * 10);
        sys.Render(tail.data(), 10);
        // At 2x pitch, 100 ms of real time advances the 200 ms attack to 0 dB (gain ~1).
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
}
