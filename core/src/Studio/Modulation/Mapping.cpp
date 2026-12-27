#include "OpenFmod/Studio/Modulation/Mapping.hpp"
#include <cmath>
namespace OpenFmod::Studio {
Mapping::Mapping(Bank::Guid id, std::vector<MappingPoint> points) : id(id), points(std::move(points)) {
    if (this->points.empty()) throw FormatError("Empty property mapping");
    const MappingPoint* previous = nullptr;
    for (const auto& point : this->points) {
        if (!std::isfinite(point.Input) || !std::isfinite(point.Output)) throw FormatError("Nonfinite mapping point");
        if (previous && (point.Input < previous->Input || point.Output < previous->Output)) {
            throw FormatError("Unordered property mapping");
        }
        previous = &point;
    }
}
const Bank::Guid& Mapping::GetId() const { return id; }
float Mapping::GetOutputRange() const {
    const double range = static_cast<double>(points.back().Output) - static_cast<double>(points.front().Output);
    const float result = static_cast<float>(range);
    if (!std::isfinite(result)) throw FormatError("Nonfinite mapping output range");
    return result;
}
float Mapping::GetInputRange() const {
    const double range = static_cast<double>(points.back().Input) - static_cast<double>(points.front().Input);
    const float result = static_cast<float>(range);
    if (!std::isfinite(result)) throw FormatError("Nonfinite mapping input range");
    return result;
}
float Mapping::Transform(float value) const { return evaluate(value, false); }
float Mapping::Inverse(float value) const { return evaluate(value, true); }
float Mapping::evaluate(float value, bool inverse) const {
    if (!std::isfinite(value)) throw FormatError("Nonfinite mapping input");
    const double target = static_cast<double>(value);
    double previousInput = static_cast<double>(inverse ? points.front().Output : points.front().Input);
    double previousOutput = static_cast<double>(inverse ? points.front().Input : points.front().Output);
    if (target < previousInput) return static_cast<float>(previousOutput);
    for (const auto& point : points) {
        const double input = static_cast<double>(inverse ? point.Output : point.Input);
        const double output = static_cast<double>(inverse ? point.Input : point.Output);
        if (target < input) {
            const double span = input - previousInput;
            const double ratio = (target - previousInput) / span;
            const double interpolated = previousOutput + (output - previousOutput) * ratio;
            const float result = static_cast<float>(interpolated);
            if (!std::isfinite(result)) throw FormatError("Nonfinite mapping output");
            return result;
        }
        previousInput = input;
        previousOutput = output;
    }
    return static_cast<float>(previousOutput);
}
Mapping ReadMapping(std::string_view bytes) {
    Binary::Reader reader(bytes);
    const auto id = Bank::ReadGuid(reader);
    std::vector<MappingPoint> points;
    for (const auto element : reader.Elements(8)) {
        Binary::Reader entry(element);
        const auto input = entry.Float();
        const auto output = entry.Float();
        points.push_back({input, output});
    }
    reader.Finish();
    return Mapping(id, std::move(points));
}
}
