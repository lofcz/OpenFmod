#ifndef OPENFMOD_STUDIO_PLAYBACK_MULTI_HPP
#define OPENFMOD_STUDIO_PLAYBACK_MULTI_HPP
#include "OpenFmod/Studio/Playback/Controls.hpp"
#include "OpenFmod/Studio/Playback/IPlayback.hpp"
#include <optional>
namespace OpenFmod::Studio {
using PlaybackFactory = std::function<std::unique_ptr<IPlayback>(const Bank::Guid&)>;
class MultiPlayback final : public IPlayback {
public:
    MultiPlayback(const Library& library, const Bank::Guid& instrument, const AutomationBindings& bindings, std::function<float()> random, std::shared_ptr<PlaylistCursor> cursor, PlaybackFactory factory);
    void Start(const SoundStart& start, const AutomationInput& input) override;
    void Update(const AutomationInput& input, double milliseconds, float parentGain = 1, float parentPitch = 1) override;
    void Stop(bool immediate, double milliseconds) override;
    void End(bool cutOff, double milliseconds) override;
    bool IsPlaying() const override;
private:
    void next(const AutomationInput& input, double milliseconds, const SoundStart& offset);
    void spawn(const AutomationInput& input, double milliseconds);
    void scatterVoices(const AutomationInput& input, double milliseconds, double elapsed, float pitch);
    const ScatterSettings* scatter{};
    std::vector<std::pair<double, std::unique_ptr<IPlayback>>> voices;
    double untilSpawn{};
    double spawnSpeed{};
    std::optional<double> lastSpawn;
    std::optional<SoundStart> pendingStart;
    std::uint32_t spawned{};
    bool emitting{};
    const Library& library;
    std::shared_ptr<const Instrument> model;
    InstrumentControls controls;
    std::function<float()> random;
    std::shared_ptr<PlaylistCursor> cursor;
    PlaybackFactory factory;
    std::optional<std::size_t> selected;
    std::unique_ptr<IPlayback> child;
    double childStart{};
    double lastUpdate{};
    std::int32_t repeats{};
    bool started{};
    bool releasing{};
    bool finished{};
};
}
#endif
