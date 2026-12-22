#ifndef OPENFMOD_STUDIO_AUTOMATION_INSTANCE_HPP
#define OPENFMOD_STUDIO_AUTOMATION_INSTANCE_HPP
#include "OpenFmod/Studio/Automation/Property.hpp"
#include "OpenFmod/Studio/Modulation/Runtime/Instance.hpp"
namespace OpenFmod::Studio {
class PropertySet;
class PropertyInstance {
public:
    PropertyInstance(const Library& library, Property property, const AutomationBindings& bindings, const std::function<float()>& random, bool discrete = false);
    PropertyInstance(PropertyInstance&&) noexcept;
    ~PropertyInstance();
    float Evaluate(float base, const AutomationInput& input, double milliseconds);
    void ProcessAudio(const Bank::Guid& modulator, const float* samples, std::size_t count, double milliseconds);
    void ProcessMeter(const Bank::Guid& modulator, float peak, float energy, double milliseconds);
    void Release(double milliseconds);
    bool IsFinished(double milliseconds) const;
private:
    ModulationInstance& requireModulator(const Bank::Guid& modulator);
    PropertyAutomation automation;
    struct Modulator {
        ModulationInstance Instance;
        // Automation of the modulator's own settings, if it has any.
        std::vector<std::uint32_t> Automated;
        std::unique_ptr<PropertySet> Properties;
    };
    std::vector<Modulator> modulators;
    std::vector<ModulationValue> values;
};
}
#endif
