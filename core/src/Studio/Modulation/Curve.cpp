#include "OpenFmod/Studio/Modulation/Curve.hpp"
#include <algorithm>
#include <cmath>
#include <cstring>
namespace OpenFmod::Studio {
float Interpolate(float start, float end, float fraction, float tension, Interpolation type) {
    if (!std::isfinite(start) || !std::isfinite(end) || !std::isfinite(fraction) || !std::isfinite(tension)) {
        throw FormatError("Nonfinite interpolation parameter");
    }
    if (fraction < 0 || fraction > 1) throw FormatError("Interpolation fraction is outside its segment");
    if (type > Interpolation::Constant) throw FormatError("Invalid interpolation type");
    if (fraction == 0 || type == Interpolation::Constant) return start;
    if (fraction == 1) return end;
    double position = fraction;
    switch (type) {
        case Interpolation::Exponential:
            if (std::abs(tension) >= 0.00578f) {
                const double exponent = 6.952197551727295 * static_cast<double>(tension);
                position = exponent > 0
                    ? std::exp(exponent * (position - 1)) * -std::expm1(-exponent * position) / -std::expm1(-exponent)
                    : std::expm1(exponent * position) / std::expm1(exponent);
            }
            break;
        case Interpolation::Symmetric: {
            const double clampedTension = std::clamp(static_cast<double>(tension), -1.0, 1.0);
            if (clampedTension > 0) {
                const double power = 2.0 * clampedTension + 1;
                position = position <= 0.5 ? 0.5 * std::pow(2 * position, power)
                    : 1 - 0.5 * std::pow(2 * (1 - position), power);
            } else {
                const auto centered = 2 * position - 1;
                position += (position - (centered * centered * centered * 0.5 + 0.5)) * clampedTension;
            }
            break;
        }
        case Interpolation::Power: {
            const double maximum = std::max(start, end);
            const auto power = (1 - position) * std::exp2(2 * (start - maximum))
                + position * std::exp2(2 * (end - maximum));
            const auto result = static_cast<float>(maximum + std::log2(power) * 0.5);
            if (!std::isfinite(result)) throw FormatError("Nonfinite interpolation result");
            return result;
        }
        case Interpolation::Constant: return start;
        default: throw FormatError("Invalid interpolation type");
    }
    const auto result = static_cast<float>(static_cast<double>(start) + (static_cast<double>(end) - static_cast<double>(start)) * position);
    if (!std::isfinite(result)) throw FormatError("Nonfinite interpolation result");
    return result;
}
Curve::Curve(Bank::Guid id, Bank::Guid input, std::vector<CurvePoint> points)
    : id(id), input(input), points(std::move(points)) {
    for (const auto& point : this->points) {
        if (!std::isfinite(point.Value) || !std::isfinite(point.Tension) || point.Type > Interpolation::Constant) {
            throw FormatError("Invalid curve point");
        }
    }
}
const Bank::Guid& Curve::GetId() const { return id; }
const Bank::Guid& Curve::GetInput() const { return input; }
const std::vector<CurvePoint>& Curve::GetPoints() const { return points; }
bool Curve::IsEmpty() const { return points.empty(); }
float Curve::Evaluate(float position) const { return evaluate(position, false); }
std::pair<std::uint32_t, std::uint32_t> Curve::GetTickRange() const {
    if (points.empty()) throw FormatError("Empty curve has no tick range");
    for (std::size_t index = 1; index < points.size(); ++index) {
        if (points[index].Coordinate < points[index - 1].Coordinate) {
            throw FormatError("Invalid curve coordinate order");
        }
    }
    return {points.front().Coordinate, points.back().Coordinate};
}
float Curve::EvaluateTick(std::uint32_t tick) const { return evaluate(tick, true); }
float Curve::evaluate(double position, bool timeline) const {
    if (!std::isfinite(position)) throw FormatError("Nonfinite curve position");
    const CurvePoint* previous = nullptr;
    double previousPosition = 0;
    const CurvePoint* lower = nullptr;
    const CurvePoint* upper = nullptr;
    double lowerPosition = 0;
    double upperPosition = 0;
    bool found = false;
    for (const auto& point : points) {
        float coordinate{};
        if (!timeline) std::memcpy(&coordinate, &point.Coordinate, sizeof(coordinate));
        const double current = timeline ? static_cast<double>(point.Coordinate) : static_cast<double>(coordinate);
        if (!std::isfinite(current) || (previous && current < previousPosition)) {
            throw FormatError("Invalid curve coordinate order");
        }
        if (!found && current > position) {
            lower = previous;
            upper = &point;
            lowerPosition = previousPosition;
            upperPosition = current;
            found = true;
        }
        previous = &point;
        previousPosition = current;
    }
    if (found) {
        if (!lower) return upper->Value;
        const auto fraction = static_cast<float>((position - lowerPosition) / (upperPosition - lowerPosition));
        return Interpolate(lower->Value, upper->Value, fraction, lower->Tension, lower->Type);
    }
    return previous ? previous->Value : 0;
}
Curve ReadCurve(std::string_view bytes) {
    Binary::Reader reader(bytes);
    const auto id = Bank::ReadGuid(reader);
    const auto input = Bank::ReadGuid(reader);
    std::vector<CurvePoint> points;
    for (const auto bytes : reader.Elements(16)) {
        Binary::Reader entry(bytes);
        CurvePoint point;
        point.Coordinate = static_cast<std::uint32_t>(entry.Unsigned(4));
        point.Value = entry.Float();
        point.Tension = entry.Float();
        point.Type = static_cast<Interpolation>(entry.Unsigned(4));
        points.push_back(point);
    }
    reader.Finish();
    return Curve(id, input, std::move(points));
}
}
