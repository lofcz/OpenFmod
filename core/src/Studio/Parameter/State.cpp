#include "OpenFmod/Studio/Parameter/State.hpp"
#include <algorithm>
#include <atomic>
#include <cmath>
namespace OpenFmod::Studio {
namespace {
std::atomic<std::uint64_t> revision{1};
std::shared_ptr<const Parameter> RequireModel(std::shared_ptr<const Parameter> model) {
    if (!model) throw FormatError("Missing parameter model");
    if (!std::isfinite(model->Minimum) || !std::isfinite(model->Maximum)
        || model->Minimum > model->Maximum) throw FormatError("Invalid parameter range");
    return model;
}
}
ParameterState::ParameterState(std::shared_ptr<const Parameter> model, float initialValue)
    : model(RequireModel(std::move(model))), slew(this->model->SeekSpeed,
        (this->model->Flags & 4) ? this->model->DescendingSeekSpeed : this->model->SeekSpeed,
        nullptr, (this->model->Flags & 8) != 0) {
    assign(initialValue, true);
}
const Parameter& ParameterState::GetModel() const { return *model; }
bool ParameterState::IsGlobal() const { return (model->Flags & 1) != 0; }
bool ParameterState::IsReadOnly() const { return (model->Flags & 16) != 0; }
float ParameterState::GetTarget() const { return target; }
float ParameterState::GetValue() const { return slew.GetValue(); }
void ParameterState::SetValue(float value, bool immediate) {
    if (IsReadOnly()) throw FormatError("Parameter is read only");
    assign(value, immediate);
}
void ParameterState::SetAutomaticValue(float value, bool immediate) {
    if (!IsReadOnly()) throw FormatError("Parameter is not automatic");
    assign(value, immediate);
}
void ParameterState::SetHeld(bool value) {
    held = value && (model->Flags & 2) != 0 && !IsGlobal();
}
void ParameterState::assign(float value, bool immediate) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite parameter value");
    value = std::clamp(value, model->Minimum, model->Maximum);
    target = (model->Flags & 8) ? std::floor(value) : value;
    velocityPosition = target;
    if (held) return;
    if (immediate) {
        if (slew.IsInitialized() && slew.GetValue() == target) return slew.Reset(target);
        slew.Reset(target);
        Touch();
        return;
    }
    const auto before = slew.GetValue();
    if (slew.Process(target, 0) != before) Touch();
}
void ParameterState::Advance(double seconds) {
    if (!std::isfinite(seconds) || seconds < 0) throw FormatError("Invalid parameter elapsed time");
    if (held) return;
    if (seconds > 0 && model->AuxiliaryValue != 0 && model->Type == 0 && !IsReadOnly()) {
        const double minValue = (model->Flags & 8)
            ? std::floor(static_cast<double>(model->Minimum))
            : static_cast<double>(model->Minimum);
        const double maxValue = (model->Flags & 8)
            ? std::floor(static_cast<double>(model->Maximum))
            : static_cast<double>(model->Maximum);
        velocityPosition = std::clamp(
            velocityPosition + static_cast<double>(model->AuxiliaryValue) * seconds,
            minValue, maxValue);
        if (model->Flags & 8) {
            double integer = 0;
            std::modf(velocityPosition - static_cast<double>(target), &integer);
            target = static_cast<float>(static_cast<double>(target) + integer);
        } else {
            target = static_cast<float>(velocityPosition);
        }
    }
    const auto before = slew.GetValue();
    if (slew.Process(target, seconds) != before) Touch();
}
std::uint64_t ParameterState::Revision() { return revision.load(std::memory_order_relaxed); }
void ParameterState::Touch() { revision.fetch_add(1, std::memory_order_relaxed); }
}
