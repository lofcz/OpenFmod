#ifndef OPENFMOD_STUDIO_AUTOMATION_PROPERTYSET_HPP
#define OPENFMOD_STUDIO_AUTOMATION_PROPERTYSET_HPP
#include "OpenFmod/Studio/Automation/Instance.hpp"
#include <vector>
namespace OpenFmod::Studio {
class PropertySet {
public:
    PropertySet(const Library& library, std::map<std::uint32_t, float> base, const std::map<std::uint32_t, Property>& properties, const AutomationBindings& bindings, const std::function<float()>& random);
    void Update(const AutomationInput& input, double milliseconds);
    bool UpdateChanged(const AutomationInput& input, double milliseconds);
    // A scoped effect can receive multiple event updates before the
    // bus renders. Keep every change pending until that render.
    bool ConsumeChange() {
        const auto value = modified;
        modified = false;
        return value;
    }
    float Get(std::uint32_t id) const;
    void SetBase(std::uint32_t id, float value);
    void ProcessMeter(std::uint32_t property, const Bank::Guid& modulator, float peak, float energy, double milliseconds);
    void Release(double milliseconds);
    bool IsFinished(double milliseconds) const;
    void ProcessAudio(std::uint32_t property, const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds);
private:
    PropertyInstance& requireInstance(std::uint32_t property);
    std::size_t index(std::uint32_t id) const;
    struct Entry {
        std::uint32_t Id;
        float Base;
        float Value;
        std::size_t Automation;
    };
    struct Animated {
        std::size_t EntryIndex;
        PropertyInstance Instance;
    };
    std::vector<Entry> entries;
    std::vector<Animated> automated;
    // What the values were last evaluated with.
    struct Evaluated {
        std::uint64_t Revision{};
        std::uint32_t Tick{};
        double Milliseconds{};
        float Tempo{};
        bool Stopping{};
    } evaluated;
    bool baseChanged{};
    bool modified{true};
};
}
#endif
