#ifndef OPENFMOD_STUDIO_AUTOMATION_PROPERTY_HPP
#define OPENFMOD_STUDIO_AUTOMATION_PROPERTY_HPP
#include "OpenFmod/Studio/Automation/Bindings.hpp"
#include "OpenFmod/Studio/Automation/Resolver.hpp"
namespace OpenFmod::Studio {
struct AutomationInput {
    std::uint32_t Tick{};
    std::function<float(const Bank::Guid&)> Parameters;
    AutomationBlend Blend;
    std::function<AutomationBlend(const Bank::Guid&)> ControllerBlends;
    bool Stopping{};
    float Tempo{120}; // Beats per minute at Tick.
    // Curves and envelopes are read once per mix block and stand still until
    // the next. Tick is of the begin of the block, and so far back it lies.
    double LagMilliseconds{};
    // Equal numbers mean equal parameters; without one everything is evaluated.
    std::uint64_t Revision{};
    double Held(double milliseconds) const { return milliseconds > LagMilliseconds ? milliseconds - LagMilliseconds : 0; }
};
class PropertyAutomation {
public:
    PropertyAutomation(const Library& library, Property property, const AutomationBindings& bindings);
    float Evaluate(float base, const AutomationInput& input, const std::vector<ModulationValue>& modulation);
    const Property& GetModel() const;
private:
    Property property;
    const AutomationBindings& bindings;
    std::shared_ptr<const Mapping> mapping;
    AutomationResolver resolver;
    std::vector<AutomationValue> values;
};
}
#endif
