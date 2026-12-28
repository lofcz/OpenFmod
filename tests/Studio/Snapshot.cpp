#include "OpenFmod/Studio/Snapshot/Resolver.hpp"
#include "OpenFmod/Studio/Runtime/System.hpp"
#include "OpenFmod/Studio/Runtime/Event.hpp"
#include "OpenFmod/Studio/Runtime/State.hpp"
#include "OpenFmod/Audio/PcmSource.hpp"
#include "../Data/Writer.hpp"
#include <array>
#include <cmath>
#include <stdexcept>
#include <vector>
void CheckSnapshot() {
    using namespace OpenFmod::Studio;
    using namespace TestData;
    std::string bytes(16, '\0');
    Append(bytes, 2, 4);
    Append(bytes, 3, 2);
    Append(bytes, 28, 2);
    Append(bytes, 17, 4);
    bytes.append(16, '\0');
    Append(bytes, 1, 4);
    AppendFloat(bytes, -12);
    Append(bytes, 1, 1);
    Append(bytes, 3, 4);
    AppendFloat(bytes, 50);
    OpenFmod::Bank::Chunk chunk{"LIST", "SNAP", 0, bytes.size(), {
        {"SNAB", {}, 0, bytes.size(), {}}, {"LIST", "PRPS", 0, 0, {}}}};
    const auto model = ReadSnapshot(bytes, chunk);
    if (model.Priority != 2 || model.Values.size() != 1 || model.Values[0].Value != -12
        || !model.Additive || model.Intensity != 50) throw std::runtime_error("Incorrect snapshot decoding");
    SnapshotResolver normal(AutomationType::Normal);
    const auto mixed = normal.Resolve(10, {{0, 20, 50, false}, {0, 40, 100, false}});
    if (std::abs(mixed - 100.0f / 3) > 0.0001f) throw std::runtime_error("Incorrect weighted snapshot average");
    const auto layered = normal.Resolve(10, {{2, 100, 50, false}, {1, 40, 100, false}});
    if (layered != 70) throw std::runtime_error("Incorrect snapshot priority");
    SnapshotResolver volume(AutomationType::Volume);
    const auto attenuated = volume.Resolve(-6, {{0, -12, 100, true}});
    if (std::abs(attenuated + 18) > 0.0001f) throw std::runtime_error("Incorrect additive volume snapshot");
    const auto muted = volume.Resolve(0, {{0, -80, 50, false}});
    if (std::abs(muted + 6.0206f) > 0.0001f) throw std::runtime_error("Volume snapshots must blend linear amplitudes");
    // Measured with FMOD 2.1.7: a volume blends as a gain whatever its mapping, other values blend along theirs.
    const Mapping decibels({1}, {{-42, -80}, {-32, -40}, {-20, -20}, {0, 0}, {10, 10}});
    if (std::abs(SnapshotResolver(AutomationType::Volume, &decibels).Resolve(-3, {{0, -35, 100, true}}) + 38) > 0.001f
        || std::abs(SnapshotResolver(AutomationType::Volume, &decibels).Resolve(-3, {{0, -40, 50, false}}) + 8.8988f) > 0.001f) throw std::runtime_error("Volume snapshot went through its mapping");
    const Mapping frequency({2}, {{0, 10}, {1, 100}, {2, 1000}, {3, 10000}});
    if (std::abs(SnapshotResolver(AutomationType::Normal, &frequency).Resolve(10000, {{0, 100, 50, false}}) - 1000) > 0.01f) throw std::runtime_error("Snapshot value did not blend along its mapping");
    const auto replaced = normal.Resolve(10, {{0, 20, 50, false, SnapshotResolution::Replace},
        {0, 40, 50, false, SnapshotResolution::Replace}});
    if (replaced != 27.5f) throw std::runtime_error("Incorrect ordered snapshot replacement");

    // Per-snapshot Additive evaluation within the same priority group.
    const auto addThenOverride = volume.Resolve(-6, {{0, -6, 100, true}, {0, -12, 100, false}});
    if (std::abs(addThenOverride + 12) > 0.001f) throw std::runtime_error("Override snapshot inherited additive flag from earlier snapshot");
    const auto overrideThenAdd = volume.Resolve(-6, {{0, -12, 100, false}, {0, -6, 100, true}});
    if (std::abs(overrideThenAdd + 18) > 0.001f) throw std::runtime_error("Additive snapshot lost additive flag after earlier override");
    const auto repAddThenOverride = volume.Resolve(-6, {{0, -6, 100, true, SnapshotResolution::Replace}, {0, -12, 100, false, SnapshotResolution::Replace}});
    if (std::abs(repAddThenOverride + 12) > 0.001f) throw std::runtime_error("Replace override snapshot inherited additive flag");
    const auto repOverrideThenAdd = volume.Resolve(-6, {{0, -12, 100, false, SnapshotResolution::Replace}, {0, -6, 100, true, SnapshotResolution::Replace}});
    if (std::abs(repOverrideThenAdd + 18) > 0.001f) throw std::runtime_error("Replace additive snapshot lost additive flag");
    // Replace vs Average ordering within the same priority group.
    const auto avgThenRep = normal.Resolve(10, {{0, 20, 100, false, SnapshotResolution::Average}, {0, 40, 100, false, SnapshotResolution::Replace}});
    if (std::abs(avgThenRep - 40) > 0.0001f) throw std::runtime_error("Average snapshot overwrote later Replace snapshot in same priority");
    const auto repThenAvg = normal.Resolve(10, {{0, 40, 100, false, SnapshotResolution::Replace}, {0, 20, 50, false, SnapshotResolution::Average}});
    if (std::abs(repThenAvg - 30) > 0.0001f) throw std::runtime_error("Replace followed by Average in same priority resolved incorrectly");

    // Held snapshot event stopping and unscaled block-latched snapshot time under pitch != 1.
    {
        Project project{};
        project.Id = {70};
        const OpenFmod::Bank::Guid master{71}, snapBus{72}, snapId{73}, modId{74}, snapEvent{75}, toneEvent{76}, toneInst{77};
        auto& outBus = project.Buses[master];
        outBus.Id = master;
        outBus.Kind = BusKind::Master;
        outBus.ChannelLayout = static_cast<unsigned>(OpenFmod::Audio::SpeakerMode::Stereo);
        auto& evBus = project.Buses[snapBus];
        evBus.Id = snapBus;
        evBus.Kind = BusKind::Group;
        evBus.Routing.Bus = master;
        evBus.ChannelLayout = static_cast<unsigned>(OpenFmod::Audio::SpeakerMode::Stereo);

        Envelope env{};
        env.Initial = 0;
        env.Peak = 100;
        env.Sustain = 100;
        env.Final = 0;
        env.AttackMilliseconds = 100;
        env.ReleaseMilliseconds = 200;
        project.Modulators[modId].Definition = {modId, snapId, 3, 0, env};

        auto& snap = project.Snapshots[snapId];
        snap.Id = snapId;
        snap.Intensity = 0;
        snap.Resolution = SnapshotResolution::Replace;
        snap.Values.push_back({1000, master, 0, -80});
        Property intensityProp{};
        intensityProp.Id = 3;
        intensityProp.Modulators = {modId};
        snap.Properties.emplace(3, intensityProp);

        auto& sEv = project.Events[snapEvent].Definition;
        sEv.Id = snapEvent;
        sEv.InputBus = master;
        sEv.MasterBus = snapBus;
        sEv.Snapshot = snapId;
        sEv.MaximumInstances = 4;
        sEv.SchedulingMode = 1;
        sEv.Flags = 0x1802; // Persistent so it keeps playing until stopped.

        auto& inst = project.Instruments[toneInst];
        inst.Definition.Id = toneInst;
        inst.Definition.Source = ProgrammerInstrument{"tone"};
        inst.Settings.Properties = {{0, 0.f}, {1, 0.f}, {8, 100.f}};
        inst.Settings.Routing.Bus = snapBus;
        inst.Settings.MaximumInstances = 4;

        auto& tEv = project.Events[toneEvent].Definition;
        tEv.Id = toneEvent;
        tEv.InputBus = master;
        tEv.MasterBus = snapBus;
        tEv.MaximumInstances = 4;
        tEv.Flags = 0x1800;
        tEv.Instruments = {toneInst};

        // Stopping a held event must not destroy its fading snapshot.
        System heldSys(1000);
        heldSys.SetMixBlock(100);
        heldSys.LoadBank(project);
        auto sInst = heldSys.CreateInstance(snapEvent);
        sInst->Start();
        std::vector<float> buf(2 * 400);
        heldSys.Render(buf.data(), 10); // Still held (delay = 200 frames).
        sInst->Stop(false);
        heldSys.Render(buf.data(), 50); // Still held and snapshot releasing (200 ms).
        if (!sInst->IsPlaying()) throw std::runtime_error("Stopping a held event immediately destroyed its fading snapshot");
        heldSys.Render(buf.data(), 300);
        if (sInst->IsPlaying()) throw std::runtime_error("Held fading snapshot event did not finish after release");

        // Snapshot update time must not be pitch-scaled or jump backwards under pitch != 1 or pause/unpause.
        project.Events[snapEvent].Definition.SchedulingMode = 0;
        System pitchedSys(1000);
        pitchedSys.SetMixBlock(50);
        pitchedSys.LoadBank(project);
        pitchedSys.SetProgrammerSoundFactory([](const auto&) {
            auto pcm = std::make_shared<OpenFmod::Audio::PcmData>();
            pcm->Layout = {1000, 2, 2000};
            pcm->Samples.assign(4000, 1);
            return std::make_unique<OpenFmod::Audio::PcmSource>(pcm);
        });
        auto pSnap = pitchedSys.CreateInstance(snapEvent);
        auto pTone = pitchedSys.CreateInstance(toneEvent);
        pSnap->SetMix(1, 2.0f); // 2x pitch on snapshot event!
        pTone->Start();
        pSnap->Start();
        std::vector<float> out(2 * 100);
        // At 50 ms (block 1), unscaled attack is 50% (NOT 100% from 2x pitch, and NOT 0% from backwards jump!).
        pitchedSys.Render(out.data(), 60);
        const float midIntensity = pSnap->GetDetails().Snapshot->GetLayers().at(0).Contribution.Intensity;
        if (std::abs(midIntensity - 50.f) > 1.f) {
            throw std::runtime_error("Snapshot attack did not follow unscaled block-latched time under pitch != 1");
        }
        // Pause and unpause mid-block: must not jump backwards or throw.
        pSnap->GetDetails().SetPaused(true);
        pitchedSys.Render(out.data(), 20);
        pSnap->GetDetails().SetPaused(false);
        pitchedSys.Render(out.data(), 10);
        const float afterUnpause = pSnap->GetDetails().Snapshot->GetLayers().at(0).Contribution.Intensity;
        if (afterUnpause < midIntensity) {
            throw std::runtime_error("Snapshot time jumped backwards after pause/unpause");
        }
    }
}
