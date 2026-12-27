#ifndef OPENFMOD_STUDIO_PARAMETER_STATE_HPP
#define OPENFMOD_STUDIO_PARAMETER_STATE_HPP
#include "OpenFmod/Studio/Parameter/Model.hpp"
#include "OpenFmod/Studio/Modulation/Runtime/SlewState.hpp"
#include <functional>
#include <memory>
namespace OpenFmod::Studio {
class Library;
class ParameterState {
public:
    ParameterState(std::shared_ptr<const Parameter> model, float initialValue);
    ParameterState(std::shared_ptr<const Parameter> model, float initialValue,
        const Library& library, std::function<float()> random = {}, float tempo = 120.0f);
    ParameterState(ParameterState&&) noexcept;
    ParameterState& operator=(ParameterState&&) noexcept;
    ~ParameterState();
    const Parameter& GetModel() const;
    bool IsGlobal() const;
    bool IsReadOnly() const;
    float GetTarget() const;
    float GetValue() const;
    void SetValue(float value, bool immediate = false);
    void SetAutomaticValue(float value, bool immediate = false);
    void SetHeld(bool value);
    void ResetModulation();
    void SetTempo(float beatsPerMinute, std::uint32_t tick = 0);
    void Release();
    void Advance(double seconds);
    // Another number whenever any parameter of any system took another value.
    static std::uint64_t Revision();
    static void Touch();
private:
    struct ModulationBinding;
    static std::unique_ptr<ModulationBinding> createModulation(
        const Parameter& model, const Library& library, std::function<float()> random, float tempo);
    void assign(float value, bool immediate);
    float evaluate(float base);
    std::shared_ptr<const Parameter> model;
    SlewState slew;
    std::unique_ptr<ModulationBinding> modulation;
    float target{};
    float value{};
    double velocityPosition{};
    bool held{};
};
}
#endif
