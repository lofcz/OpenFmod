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
void ParameterState::assign(float value, bool immediate) {
    if (!std::isfinite(value)) throw FormatError("Nonfinite parameter value");
    value = std::clamp(value, model->Minimum, model->Maximum);
    target = (model->Flags & 8) ? std::floor(value) : value;
    const bool instant = immediate
        || (target >= slew.GetValue() ? model->SeekSpeed : ((model->Flags & 4) ? model->DescendingSeekSpeed : model->SeekSpeed)) == 0;
    if (instant) {
        if (slew.IsInitialized() && slew.GetValue() == target) return slew.Reset(target);
        slew.Reset(target);
        Touch();
    }
}
void ParameterState::Advance(double seconds) {
    const auto before = slew.GetValue();
    if (slew.Process(target, seconds) != before) Touch();
}
std::uint64_t ParameterState::Revision() { return revision.load(std::memory_order_relaxed); }
void ParameterState::Touch() { revision.fetch_add(1, std::memory_order_relaxed); }
}
