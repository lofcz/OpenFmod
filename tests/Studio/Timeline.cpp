#include "OpenFmod/Studio/Timeline/Model.hpp"
#include "OpenFmod/Studio/Timeline/Transition.hpp"
#include "OpenFmod/Studio/Timeline/Timing/TempoGrid.hpp"
#include "OpenFmod/Studio/Timeline/Timing/Clock.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Bounds.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Scan.hpp"
#include "../Data/Writer.hpp"
#include <stdexcept>
void CheckTimeline() {
    using namespace TestData;
    using namespace OpenFmod::Studio;
    TimelineResource bounds;
    bounds.Definition.Triggered.push_back({{}, 10, 40});
    bounds.Definition.Markers.push_back({{}, 60, "destination", 10});
    Transition sequenceTransition;
    sequenceTransition.Sequence = TransitionSequence{};
    sequenceTransition.Sequence->Duration = 20;
    sequenceTransition.Sequence->DestinationOffset = 35;
    bounds.Transitions.push_back(sequenceTransition);
    if (TimelineDuration(bounds) != 95 || TimelineEnd(0xfffffff0u, 32) != 0xffffffffu) {
        throw std::runtime_error("Incorrect timeline transition or saturated endpoint");
    }
    for (const auto rate : {22050u, 44100u, 48000u, 96000u}) {
        TimelineClock whole(rate), split(rate);
        whole.Advance(rate * 17 + 13);
        for (unsigned index = 0; index < rate * 17 + 13; ++index) split.Advance(1);
        if (whole.GetTick() != split.GetTick() || whole.GetMilliseconds() != split.GetMilliseconds()) {
            throw std::runtime_error("Timeline time depends on render block size");
        }
        const auto target = whole.GetTick() + 127;
        const auto distance = whole.FramesUntil(target);
        whole.Advance(distance - 1);
        if (whole.GetTick() >= target) throw std::runtime_error("Timeline scheduled a boundary too late");
        whole.Advance(1);
        if (whole.GetTick() < target) throw std::runtime_error("Timeline scheduled a boundary too early");
    }
    TempoGrid standard({});
    if (standard.Quantize(1, QuantizationMode::Bars, 1) != 96000
        || standard.Quantize(12000, QuantizationMode::EighthNotes, 1) != 12000
        || standard.Quantize(12001, QuantizationMode::EighthNotes, 1) != 24000) {
        throw std::runtime_error("Incorrect musical quantization");
    }
    TempoGrid changed({{{}, 4, 4, 24000, 120}, {{}, 3, 4, 60000, 60}});
    if (changed.Quantize(1, QuantizationMode::EighthNotes, 1) != 12000
        || changed.Quantize(24001, QuantizationMode::Bars, 1) != 60000
        || changed.Quantize(60001, QuantizationMode::EighthNotes, 1) != 84000) {
        throw std::runtime_error("Tempo change lost its grid anchor");
    }
    std::string bytes(16, '\0');
    Append(bytes, 1, 2);
    Append(bytes, 3, 2);
    Append(bytes, 24, 2);
    bytes.append(16, '\1');
    Append(bytes, 123, 4);
    Append(bytes, 456, 4);
    Append(bytes, 2, 2);
    Append(bytes, 8, 2);
    Append(bytes, 400, 4);
    Append(bytes, 0, 4);
    Append(bytes, 2, 2);
    Append(bytes, 30, 2);
    bytes.append(16, '\2');
    Append(bytes, 500, 4);
    Append(bytes, 4, 2);
    bytes += "test";
    Append(bytes, 0, 4);
    Append(bytes, 3, 2);
    Append(bytes, 32, 2);
    bytes.append(16, '\3');
    Append(bytes, 3, 4);
    Append(bytes, 8, 4);
    Append(bytes, 700, 4);
    AppendFloat(bytes, 96);
    const auto model = OpenFmod::Studio::ReadTimeline(bytes);
    if (!model.Triggered.empty() || model.TimeLocked.size() != 1 || model.TimeLocked[0].Start != 123
        || model.TimeLocked[0].Duration != 456 || model.Markers[0].Name != "test"
        || model.Tempo[0].BeatsPerMinute != 96 || !model.SustainPoints[0].Trigger.Evaluate({}, false)) {
        throw std::runtime_error("Incorrect timeline model");
    }
    std::string transition(32, '\0');
    Append(transition, 100, 4);
    Append(transition, 900, 4);
    Append(transition, 0, 4);
    Append(transition, 1, 4);
    Append(transition, 2, 4);
    AppendFloat(transition, 75);
    Append(transition, 4, 4);
    const auto region = OpenFmod::Studio::ReadTransition(transition);
    if (region.Start != 100 || region.End != 900 || region.QuantizationMode != 1
        || region.QuantizationInterval != 2 || region.Probability != 75 || region.Flags != 4) {
        throw std::runtime_error("Incorrect transition region");
    }
    // Magnet regions trigger anywhere outside their destination marker (including before Start),
    // ignore unassigned destinations, and clear rejections across [Position, end].
    {
        TimelineResource magnetModel;
        NamedMarker dest{};
        dest.Id[0] = 7;
        dest.Position = 100;
        dest.Duration = 50;
        magnetModel.Definition.Markers.push_back(dest);
        Transition magnet;
        magnet.Destination = dest.Id;
        magnet.Start = 100;
        magnet.End = 150;
        magnet.Probability = 100;
        magnet.Flags = 16;
        magnetModel.Transitions.push_back(magnet);
        Transition unassignedMagnet;
        unassignedMagnet.Start = 100;
        unassignedMagnet.End = 150;
        unassignedMagnet.Probability = 100;
        unassignedMagnet.Flags = 16;
        magnetModel.Transitions.push_back(unassignedMagnet);
        TimelineScan magnetScan(magnetModel);
        const auto before = magnetScan.Find({10, 50}, {}, {});
        if (!before || before->Tick != 10 || before->Transition != 0) {
            throw std::runtime_error("Magnet region clamped candidate tick to region.Start");
        }
        magnetModel.Transitions[0].Probability = 50;
        magnetScan.Reset();
        unsigned rolls = 0;
        const auto failOnce = [&] { ++rolls; return 0.9f; };
        if (magnetScan.Find({10, 50}, {}, failOnce) || rolls != 1) {
            throw std::runtime_error("Magnet region failed to roll once before destination");
        }
        if (magnetScan.Find({100, 150}, {}, failOnce)) {
            throw std::runtime_error("Magnet region fired inside its destination marker");
        }
        const auto after = magnetScan.Find({160, 200}, {}, [&] { ++rolls; return 0.1f; });
        if (!after || after->Tick != 160 || rolls != 2) {
            throw std::runtime_error("Magnet region did not clear rejection at exact destination end");
        }
    }
    // Non-4/4 time signatures scale bar rates by Denominator / Numerator.
    {
        TempoGrid threeFour({{{}, 3, 4, 0, 120}});
        if (threeFour.ToBars(0, 72000) != 4.0 || threeFour.ToTicks(0, 4.0) != 72000) {
            throw std::runtime_error("TempoGrid inverted time signature ratio in musical conversion");
        }
        Timeline sigTimeline;
        sigTimeline.Tempo = {{{}, 4, 4, 0, 120}, {{}, 3, 4, 100000, 120}};
        NamedMarker target{};
        target.Id[0] = 9;
        target.Position = 100000;
        target.Duration = 72000;
        sigTimeline.Markers.push_back(target);
        Transition rel;
        rel.Destination = target.Id;
        rel.Start = 0;
        rel.Flags = 4;
        if (TransitionDestination(sigTimeline, rel, 48000) != 136000) {
            throw std::runtime_error("Relative transition across time signatures landed at wrong musical position");
        }
    }
    // /16 time signatures must not truncate bar length to whole eighth notes.
    {
        TempoGrid sevenSixteen({{{}, 7, 16, 0, 120}});
        if (sevenSixteen.Quantize(1, QuantizationMode::Bars, 1) != 42000) {
            throw std::runtime_error("7/16 bar quantization truncated to eighth notes");
        }
        TempoGrid oneSixteen({{{}, 1, 16, 0, 120}});
        if (oneSixteen.Quantize(1, QuantizationMode::Bars, 1) != 6000) {
            throw std::runtime_error("1/16 bar quantization failed");
        }
    }
    bytes.pop_back();
    try { OpenFmod::Studio::ReadTimeline(bytes); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Truncated timeline accepted");
}
