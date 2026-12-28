#ifndef OPENFMOD_STUDIO_RUNTIME_EVENT_HPP
#define OPENFMOD_STUDIO_RUNTIME_EVENT_HPP
#include "OpenFmod/Audio/Graph.hpp"
#include "OpenFmod/Studio/Playback/Control/IEventVoice.hpp"
#include <cstdint>
#include <string>
#include <vector>
namespace OpenFmod::Studio {
class RuntimeContext;
class EventState;
struct EventRouting;
struct EventCreationProfile;
enum class PlaybackState { Stopped, Playing, Sustaining, Stopping };
struct TimelineMarkerEvent {
    std::string Name;
    std::uint32_t Position{};
};
class EventInstance final : public IEventVoice, public std::enable_shared_from_this<EventInstance> {
public:
    ~EventInstance() override;
    EventState& GetDetails() const { return *state; }
    void Start(const SoundStart& position = {}) override;
    // Moves a playing event. It plays on where it is for the delay of a start.
    void Seek(std::uint32_t ticks);
    // The event plays on for the delay of a start, and waits as long again when
    // it goes on. A paused bus freezes its events at once instead. It may be
    // called before a start, and stays in force until it is called again.
    void SetPaused(bool paused);
    void Stop(bool immediate) override;
    void End(bool cutOff) override;
    bool IsPlaying() const override;
    void SetMix(float gain, float pitch) override;
    void SetParameter(const Bank::Guid& parameter, float value) override;
    void SetSnapshotIntensity(float percent) override;
    // Passes the sustain point that holds the event, or else the next one.
    void KeyOff();
    PlaybackState GetState() const;
    std::uint32_t GetTimelinePosition() const;
    std::vector<TimelineMarkerEvent> ConsumeMarkers();
    // Whether louder instances of the event took its place: it runs on unheard.
    bool IsVirtual() const;
    // The voices that play for it now, and how many of them are heard.
    Audio::VoiceCount CountVoices() const;
    bool IsOneshot() const;
    const Bank::Guid& GetId() const;
private:
    friend class System;
    friend class RuntimeContext;
    friend class EventState;
    EventInstance(std::shared_ptr<RuntimeContext> context, const Bank::Guid& event, std::shared_ptr<EventRouting> parent, std::optional<Bank::Guid> input, EventCreationProfile* profile);
    std::unique_ptr<EventState> state;
};
}
#endif
