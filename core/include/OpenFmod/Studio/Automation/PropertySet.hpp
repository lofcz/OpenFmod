#ifndef OPENFMOD_STUDIO_AUTOMATION_PROPERTYSET_HPP
#define OPENFMOD_STUDIO_AUTOMATION_PROPERTYSET_HPP
#include "OpenFmod/Studio/Automation/Instance.hpp"
#include <optional>
namespace OpenFmod::Studio {
class PropertySet {
public:
    PropertySet(const Library& library, std::map<std::uint32_t, float> base, const std::map<std::uint32_t, Property>& properties, const AutomationBindings& bindings, const std::function<float()>& random);
    void Update(const AutomationInput& input, double milliseconds);
    bool UpdateChanged(const AutomationInput& input, double milliseconds);
    float Get(std::uint32_t id) const;
    void SetBase(std::uint32_t id, float value);
    void ProcessMeter(std::uint32_t property, const Bank::Guid& modulator, float peak, float energy, double milliseconds);
    void Release(double milliseconds);
    bool IsFinished(double milliseconds) const;
    void ProcessAudio(std::uint32_t property, const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds);
private:
    PropertyInstance& requireInstance(std::uint32_t property);
    struct Entry {
        float Base;
        float Value;
        std::optional<PropertyInstance> Instance;
    };
    std::map<std::uint32_t, Entry> entries;
    bool baseChanged{};
    bool automated{};
};
}
#endif
