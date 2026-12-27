#include "OpenFmod/Studio/Automation/Controller.hpp"
#include "OpenFmod/Studio/Automation/PropertySet.hpp"
#include "OpenFmod/Studio/Automation/Resolver.hpp"
#include "../Data/Writer.hpp"
#include <cmath>
#include <cstring>
#include <stdexcept>
#include <limits>
void CheckAutomation() {
    using namespace OpenFmod::Studio;
    Library library;
    AutomationBindings bindings(library, {});
    PropertySet properties(library, {{0, 1}, {1, 2}}, {}, bindings, {});
    properties.Update({}, 0);
    properties.SetBase(0, 3);
    if (properties.Get(0) != 1) throw std::runtime_error("Base property changed before update");
    properties.Update({}, 1);
    properties.Update({}, 2);
    if (properties.Get(0) != 3 || properties.Get(1) != 2) throw std::runtime_error("Static property update was lost");
    AutomationResolver average(Resolution::Average, AutomationType::Normal);
    if (average.Resolve(10, {}) != 10 || average.Resolve(0, {{4, 1}, {8, 1}}) != 6
        || average.Resolve(0, {{4, 1}, {8, 0.5f}}) != 5) throw std::runtime_error("Incorrect averaged automation");
    AutomationResolver multiply(Resolution::Multiply, AutomationType::Normal);
    if (multiply.Resolve(9, {{2, 1}, {3, 1}}) != 6) throw std::runtime_error("Incorrect multiplied automation");
    AutomationResolver volume(Resolution::Sum, AutomationType::Volume);
    if (volume.Resolve(0, {{-80, 1}, {20, 1}}) != -80) throw std::runtime_error("Silent automation contribution became audible");
    Mapping mapping({}, {{0, -10}, {1, 10}});
    AutomationResolver mapped(Resolution::Sum, AutomationType::Normal, &mapping);
    if (mapped.Resolve(0, {{0.75f, 1}, {0.5f, 1}}) != 5) throw std::runtime_error("Incorrect mapped automation origin");
    AutomationResolver replace(Resolution::Replace, AutomationType::Normal);
    if (replace.Resolve(0, {{8, 0.5f}, {4, 1}}) != 4
        || replace.Resolve(0, {{4, 1}, {8, 0.5f}}) != 6) throw std::runtime_error("Automation controller order was lost");
    if (multiply.Modulate(4, {{2, false}, {0.5f, true}}) != 3
        || multiply.Modulate(4, {{0.5f, true}, {2, false}}) != 3) throw std::runtime_error("Envelope did not scale the modulated property");
    if (mapped.Modulate(0, {{25, false}}) != 5) throw std::runtime_error("Modulation ignored mapping scale");
    if (volume.Modulate(0, {{-80, false}, {20, false}}) != std::numeric_limits<float>::lowest()) {
        throw std::runtime_error("Silent modulation contribution became audible");
    }
    if (volume.Modulate(-80, {{20, false}}) != std::numeric_limits<float>::lowest()) {
        throw std::runtime_error("Positive volume modulation revived silent base");
    }
    if (volume.Modulate(-80, {}) != -80) {
        throw std::runtime_error("Unmodulated silent volume base changed");
    }
    std::string bytes(48, '\0');
    TestData::Append(bytes, 4, 4);
    const auto model = ReadController(bytes);
    if (model.PropertyId != 4) throw std::runtime_error("Controller property lost");
    Curve curve({}, {}, {{0, 0, 0, Interpolation::Exponential}, {100, 10, 0, Interpolation::Exponential}});
    ControllerState state(model, curve);
    const auto plain = state.EvaluateTimeline(20);
    const auto outgoing = state.EvaluateTimeline(20, {TransitionBlend::FromCurrent, 8, 0.5f, 80});
    const auto incoming = state.EvaluateTimeline(20, {TransitionBlend::FromDestination, 4, 0.5f, 80});
    const auto crossfade = state.EvaluateTimeline(20, {TransitionBlend::ToDestination, 0, 0.5f, 80});
    if (plain.Value != 2 || plain.Weight != 1 || outgoing.Value != 5 || incoming.Value != 6
        || crossfade.Value != 5) throw std::runtime_error("Incorrect timeline automation blend");
    Controller fading = model;
    fading.PropertyId = 0;
    Curve bridge({}, {}, {{20, 4, 0, Interpolation::Exponential}, {60, 8, 0, Interpolation::Exponential}});
    const auto enter = BlendTransitionCurve(fading, bridge, 10, 100, 80);
    const auto middle = BlendTransitionCurve(fading, bridge, 40, 100, 80);
    const auto leave = BlendTransitionCurve(fading, bridge, 80, 100, 80);
    if (enter.Mode != TransitionBlend::FromCurrent || enter.Fraction != 0.5f || enter.Value != 4
        || middle.Fraction != 1 || middle.Value != 6 || leave.Mode != TransitionBlend::FromDestination
        || leave.Fraction != 0.5f || leave.Value != 8) throw std::runtime_error("Transition curve lost its entry or exit blend");
    if (BlendTransitionCurve(model, bridge, 10, 100, 80).Fraction != 0) throw std::runtime_error("Discrete transition property blended before its first point");
    Curve empty({}, {}, {});
    ControllerState sparse(model, empty);
    const auto inactive = sparse.EvaluateTimeline(20);
    const auto partial = sparse.EvaluateTimeline(20, {TransitionBlend::FromCurrent, 8, 0.5f, 80});
    if (inactive.Weight != 0 || partial.Value != 8 || partial.Weight != 0.5f) {
        throw std::runtime_error("Empty automation lost transition weight");
    }
    bool invalidWeightRejected = false;
    try { state.EvaluateTimeline(20, {TransitionBlend::FromCurrent, 1, 2, 0}); }
    catch (const OpenFmod::FormatError&) { invalidWeightRejected = true; }
    if (!invalidWeightRejected) throw std::runtime_error("Invalid automation weight accepted");

    // Extreme finite tension values must not overflow to +/-Inf or break
    // monotonicity across any interpolation mode.
    for (const auto type : {Interpolation::Exponential, Interpolation::Symmetric, Interpolation::Power}) {
        for (const float tension : {-3e38f, -1e38f, -100.0f, -2.0f, 2.0f, 100.0f, 1e38f, 3e38f}) {
            float previous = 0.0f;
            for (int index = 0; index <= 20; ++index) {
                const float value = Interpolate(0.0f, 100.0f, index / 20.0f, tension, type);
                if (!std::isfinite(value) || value < previous || value > 100.0f) {
                    throw std::runtime_error("Extreme tension broke interpolation finiteness or monotonicity");
                }
                previous = value;
            }
            const float wide = Interpolate(-3e38f, 3e38f, 0.5f, tension, type);
            if (!std::isfinite(wide)) {
                throw std::runtime_error("Wide-range interpolation overflowed on extreme tension");
            }
        }
    }

    // Curve must validate monotonic ordering across all points (including
    // trailing points after the active segment and in GetTickRange).
    const auto rejectCurve = [](auto action) {
        try { action(); }
        catch (const OpenFmod::FormatError&) { return; }
        throw std::runtime_error("Unordered or nonfinite curve was accepted");
    };
    const auto floatCoord = [](float value) {
        std::uint32_t bits{};
        std::memcpy(&bits, &value, sizeof(bits));
        return bits;
    };
    Curve unorderedTrailing({}, {}, {
        {0, 0.f, 0.f, Interpolation::Exponential},
        {100, 10.f, 0.f, Interpolation::Exponential},
        {50, 5.f, 0.f, Interpolation::Exponential}
    });
    rejectCurve([&] { static_cast<void>(unorderedTrailing.EvaluateTick(20)); });
    rejectCurve([&] { static_cast<void>(unorderedTrailing.GetTickRange()); });

    Curve unorderedHead({}, {}, {
        {100, 10.f, 0.f, Interpolation::Exponential},
        {50, 5.f, 0.f, Interpolation::Exponential}
    });
    rejectCurve([&] { static_cast<void>(unorderedHead.EvaluateTick(10)); });
    rejectCurve([&] { static_cast<void>(unorderedHead.GetTickRange()); });

    Curve unorderedParam({}, {}, {
        {floatCoord(0.f), 0.f, 0.f, Interpolation::Exponential},
        {floatCoord(10.f), 10.f, 0.f, Interpolation::Exponential},
        {floatCoord(5.f), 5.f, 0.f, Interpolation::Exponential}
    });
    rejectCurve([&] { static_cast<void>(unorderedParam.Evaluate(2.f)); });

    Curve trailingNanParam({}, {}, {
        {floatCoord(0.f), 0.f, 0.f, Interpolation::Exponential},
        {floatCoord(10.f), 10.f, 0.f, Interpolation::Exponential},
        {floatCoord(std::numeric_limits<float>::quiet_NaN()), 5.f, 0.f, Interpolation::Exponential}
    });
    rejectCurve([&] { static_cast<void>(trailingNanParam.Evaluate(2.f)); });

    Curve stepCurve({}, {}, {
        {0, 1.f, 0.f, Interpolation::Exponential},
        {10, 2.f, 0.f, Interpolation::Exponential},
        {10, 8.f, 0.f, Interpolation::Exponential},
        {20, 10.f, 0.f, Interpolation::Exponential}
    });
    const auto stepRange = stepCurve.GetTickRange();
    if (stepRange.first != 0 || stepRange.second != 20
        || stepCurve.EvaluateTick(5) != 1.5f || stepCurve.EvaluateTick(10) != 8.f) {
        throw std::runtime_error("Valid monotonic step curve failed");
    }
}
