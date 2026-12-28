#include "OpenFmod/Studio/Timeline/Playback/Schedule.hpp"
#include <stdexcept>
void CheckTimelineSchedule() {
    using namespace OpenFmod::Studio;
    TimelineResource model;
    ScheduledInstrument sound;
    sound.Instrument[0] = 1;
    sound.Start = 10;
    sound.Duration = 20;
    model.Definition.TimeLocked.push_back(sound);
    model.Definition.Triggered.push_back(sound);
    TimelineSchedule schedule(model);
    auto actions = schedule.Process({5, {{{15, 1, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 2 || actions[0].Offset != 0 || actions[1].Offset != 5
        || !actions[0].Activate || !actions[1].Activate) throw std::runtime_error("Timeline seek did not distinguish locked and triggered sound offsets");
    actions = schedule.Process({10, {{{20, 1, TimelineRole::Main, false}}}, 1});
    // Measured with FMOD 2.01 and 2.02: a held timeline silences time locked
    // instruments, which go on from where they were.
    if (actions.size() != 1 || actions[0].Activate || actions[0].Delay != 0 || !actions[0].Trigger.TimeLocked) throw std::runtime_error("Sustain did not silence only the time locked instrument");
    actions = schedule.Process({10, {{{20, 1, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 2 || !actions[0].Activate || actions[0].Delay != 0 || actions[0].Offset != 10 || !actions[0].Trigger.TimeLocked) throw std::runtime_error("Time locked instrument did not go on after a sustain");
    if (actions[1].Activate || actions[1].Delay != 10 || !actions[1].Trigger.TimeLocked) throw std::runtime_error("Instrument end was not scheduled on its exact boundary");
    // The timeline might have jumped from the end of the region, so the
    // asynchronous instrument ends with the next span, at the same tick.
    actions = schedule.Process({10, {{{30, 1, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 1 || actions[0].Activate || actions[0].Delay != 0 || actions[0].Trigger.TimeLocked) throw std::runtime_error("Asynchronous instrument outlived its region");
    actions = schedule.Process({10, {{{40, 1, TimelineRole::Main, true}}}, 1});
    if (!actions.empty()) throw std::runtime_error("Finished instrument retriggered");
    // A jump back into the region starts the locked sound again and leaves the
    // asynchronous one playing; a jump out of it ends both.
    schedule.Clear();
    schedule.Process({20, {{{10, 5, TimelineRole::Main, true}}}, 1});
    actions = schedule.Process({5, {{{12, 6, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 2 || !actions[0].Continues || actions[0].Continues->Generation != 5 || actions[0].Trigger.Generation != 6
        || !actions[1].Activate || !actions[1].Trigger.TimeLocked || actions[1].Offset != 2) throw std::runtime_error("A loop restarted an asynchronous instrument");
    actions = schedule.Process({5, {{{40, 7, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 2 || actions[0].Activate || actions[1].Activate || actions[0].Continues || actions[1].Continues) throw std::runtime_error("A jump left an instrument of another region playing");
    schedule.Clear();
    schedule.Process({5, {{{10, 2, TimelineRole::Source, true}}}, 1});
    actions = schedule.Process({5, {{{100, 3, TimelineRole::Destination, true}}}, 1});
    if (actions.size() != 2 || actions[0].Activate || actions[0].Delay != 0) throw std::runtime_error("Removed transition source was not deactivated");
    schedule.Clear();
    // A sustain point right at the end of an asynchronous instrument's region
    // must deactivate the deferred instrument immediately rather than leaking it.
    actions = schedule.Process({10, {{{20, 8, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 3 || !actions[0].Activate || !actions[1].Activate || actions[2].Activate || !actions[2].Trigger.TimeLocked) {
        throw std::runtime_error("Timeline setup before sustain end did not defer async deactivation");
    }
    actions = schedule.Process({10, {{{30, 8, TimelineRole::Main, false}}}, 1});
    if (actions.size() != 1 || actions[0].Activate || actions[0].Delay != 0 || actions[0].Trigger.TimeLocked) {
        throw std::runtime_error("Deferred async instrument leaked across sustain point");
    }
    actions = schedule.Process({10, {{{30, 8, TimelineRole::Main, false}}}, 1});
    if (!actions.empty()) throw std::runtime_error("Deactivated async instrument fired again on sustain");
    schedule.Clear();
    model.Definition.TimeLocked[0].Duration = 0;
    model.Definition.Triggered.clear();
    actions = schedule.Process({20, {{{0, 4, TimelineRole::Main, true}}}, 1});
    if (actions.size() != 2 || !actions[0].Activate || actions[1].Activate
        || actions[0].Delay != 10 || actions[1].Delay != 10) throw std::runtime_error("Zero length timeline trigger changed action ordering");
    TimelineResource empty;
    TimelineSchedule transitions(empty);
    TransitionSequence sequence;
    transitions.Process({5, {{{0, 1, TimelineRole::Source, true}, {10, 2, TimelineRole::Destination, true}, {20, 3, TimelineRole::Transition, true}}}, 3, &sequence});
    transitions.Process({5, {{{25, 3, TimelineRole::Transition, true}, {5, 1, TimelineRole::Source, true}, {15, 2, TimelineRole::Destination, true}}}, 3, &sequence});
    transitions.Process({5, {{{20, 2, TimelineRole::Main, true}}}, 1});
    bool rejected = false;
    try { transitions.Process({5, {{{24, 2, TimelineRole::Main, true}}}, 1}); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Timeline cursor continuity was not checked after a transition");
    rejected = false;
    try { transitions.Process({5, {{{25, 2, TimelineRole::Source, true}, {25, 2, TimelineRole::Destination, true}}}, 2}); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Duplicate timeline cursor generation was accepted");
    transitions.Clear();
    transitions.Process({5, {{{0, 2, TimelineRole::Main, true}}}, 1});

}
