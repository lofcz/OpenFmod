#include "DocumentProperty.hpp"
#include "DocumentRecord.hpp"
#include "OpenFmod/Bank/Effects.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include <algorithm>
#include <array>
#include <iterator>
namespace OpenFmod::Bank::Detail {
namespace {
using Points = std::vector<Studio::MappingPoint>;
enum class Scale { Decibels, Cutoff, Crossover, Frequency, ReverbFrequency, ShelfFrequency, Percent, Unit, Pitch, Quality, Gain, Distance,
    Decay, EarlyDelay, LateDelay, Damping, ShelfGain, Resonance, Threshold, Centre, Bandwidth, CentreGain, LimiterRelease, Ceiling, Boost,
    PitchRatio, FftSize, Rate, FiveHundred, Side, HalfTurn, Turn, Blend, WholeTurn, Direction, Elevation, Eighty, Depth, OscillatorRate };
Points pointsOf(Scale scale) {
    switch (scale) {
        case Scale::Decibels: return {{-42, -80}, {-39, -60}, {-36, -50}, {-32, -40}, {-27, -30}, {-20, -20}, {-10, -10}, {0, 0}, {10, 10}};
        case Scale::Cutoff: return {{0, 10}, {1, 100}, {2, 400}, {3, 750}, {4, 1250}, {5, 2000}, {6, 3200}, {7, 5500}, {8, 10000}, {9, 18000}, {10, 22000}};
        case Scale::Crossover: return {{0, 10}, {1, 100}, {2, 400}, {3, 750}, {4, 1250}, {5, 2000}, {6, 3200}, {7, 5500}, {8, 10000}, {9, 18000}, {9.3f, 22000}};
        case Scale::Centre: return {{0, 20}, {1, 100}, {2, 400}, {3, 750}, {4, 1250}, {5, 2000}, {6, 3200}, {7, 5500}, {8, 10000}, {9, 18000}, {10, 22000}};
        case Scale::Frequency: return {{0, 20}, {1, 40}, {2, 80}, {3, 160}, {4, 330}, {5, 660}, {6, 1300}, {7, 2700}, {8, 5400}, {9, 11000}, {10, 22000}};
        case Scale::ReverbFrequency: return {{0.2f, 20}, {1, 100}, {2, 400}, {3, 750}, {4, 1250}, {5, 2000}, {6, 3200}, {7, 5500}, {8, 10000}, {9, 18000}, {9.5f, 20000}};
        case Scale::ShelfFrequency: return {{0.2f, 20}, {1, 100}, {2, 400}, {3, 750}, {3.8f, 1000}};
        case Scale::Percent: return {{0, 0}, {1, 100}};
        case Scale::Unit: return {{0, 0}, {1, 1}};
        case Scale::Pitch: return {{-1, -24}, {1, 24}};
        case Scale::Quality: return {{0, 0.1f}, {1, 0.707f}, {2, 2}, {3, 5}, {4, 10}};
        case Scale::Gain: case Scale::CentreGain: return {{0, -30}, {1, 0}, {2, 30}};
        case Scale::Distance: return {{0, 0}, {2, 1}, {5, 5}, {10, 10}, {15, 100}, {20, 1000}, {27, 10000}};
        case Scale::Decay: return {{0, 100}, {0.5f, 300}, {1, 1000}, {2, 5000}, {3, 20000}};
        case Scale::EarlyDelay: return {{0, 0}, {1, 30}, {2, 100}, {3, 300}};
        case Scale::LateDelay: return {{0, 0}, {1, 30}, {2, 100}};
        case Scale::Damping: return {{0, 10}, {1, 100}};
        case Scale::ShelfGain: return {{-36, -36}, {0, 0}, {12, 12}};
        case Scale::Resonance: return {{0, 1}, {1, 2}, {2, 5}, {3, 10}};
        case Scale::Threshold: return {{0, -60}, {2, -40}, {5, -20}, {9, 0}};
        case Scale::Bandwidth: return {{0, 0.2f}, {1, 1}, {2, 5}};
        case Scale::LimiterRelease: return {{0, 1}, {1, 10}, {2, 100}, {3, 1000}};
        case Scale::Ceiling: return {{0, -12}, {1, -9}, {2, -6}, {3, -3}, {4, 0}};
        case Scale::Boost: return {{0, 0}, {1, 3}, {2, 6}, {3, 9}, {4, 12}};
        case Scale::PitchRatio: return {{0, 0.5f}, {1, 2}};
        case Scale::FftSize: return {{0, 256}, {1, 4096}};
        case Scale::Rate: return {{0, 0}, {1, 0.1f}, {2, 1}, {3, 5}, {4, 20}};
        case Scale::FiveHundred: return {{0, 0}, {1, 100}, {2, 500}};
        case Scale::Side: return {{-1, -100}, {0, 0}, {1, 100}};
        case Scale::HalfTurn: return {{-1, -180}, {0, 0}, {1, 180}};
        case Scale::Turn: case Scale::WholeTurn: return {{0, 0}, {1, 360}};
        case Scale::Blend: return {{-2, 0}, {-1, 0.5f}, {-0.0f, 1}};
        case Scale::Direction: return {{0, -180}, {1, 180}};
        case Scale::Elevation: return {{0, -90}, {1, 90}};
        case Scale::Depth: return {{0, -100}, {1, 100}};
        case Scale::OscillatorRate: return {{-4, 0}, {-3, 0.1f}, {-2, 0.2f}, {-1, 0.5f}, {0, 1}, {1, 2}, {2, 5}, {3, 10}};
        case Scale::Eighty: return {{0, 0}, {1, 80}};
    }
    throw FormatError("Unknown property scale");
}
struct Row {
    std::uint32_t Type;
    std::uint32_t Property;
    std::uint16_t Resolution;
    std::uint16_t ValueType;
    Scale Curve;
    const char* Mapping;
};
// Effects, by the number of their type. The mappings are FMOD Studio's own.
constexpr Row effectRows[]{
    {3, 0, 0, 0, Scale::Cutoff, "afb85753-9f2c-4304-86ca-dd51c48722c3"}, {3, 1, 1, 0, Scale::Resonance, "7eb2d1c8-6053-4edc-95fd-089e6ac78984"},
    {5, 0, 1, 0, Scale::Cutoff, "50e82d71-a7b6-4a6e-9fbf-d901212c3c9d"},
    {6, 3, 2, 1, Scale::Decibels, "fb947157-b0f0-4052-b925-119c6b8c9756"},
    {7, 0, 2, 1, Scale::Decibels, "887687bb-7fbe-4539-912b-74b6e2b0bf39"},
    {9, 0, 3, 0, Scale::Unit, "58b3c021-465c-4a0f-8215-a01c9195f33b"},
    {11, 0, 3, 0, Scale::LimiterRelease, "abd01e56-0390-4f5e-b3e0-8723a381435e"}, {11, 1, 0, 0, Scale::Ceiling, "2ddf2be0-7951-4417-82fb-0297cf4d5475"},
    {11, 2, 3, 0, Scale::Boost, "241754af-3f6f-41bf-a0c4-7abcae0bd3a1"},
    {12, 0, 3, 0, Scale::Centre, "577e50f7-d4bd-488e-889e-4b118d7aa7d1"}, {12, 1, 3, 0, Scale::Bandwidth, "d7dd044a-4793-41af-ba26-f54fededc8ff"},
    {12, 2, 2, 0, Scale::CentreGain, "1763d487-40e2-4bf2-ae75-63a72e6c1890"},
    {13, 0, 3, 0, Scale::PitchRatio, "adaaa0ad-9b4c-4e84-a403-fea852a55610"}, {13, 1, 3, 0, Scale::FftSize, "91bcd51a-0e5c-4d55-b0cc-197e9ceb2dc2"},
    {14, 0, 1, 0, Scale::Percent, "ed18e654-6538-46e9-a08b-18dbc0b68a2e"}, {14, 1, 3, 0, Scale::Rate, "bbdc1113-4bcb-4712-81c1-f28045fcbaab"},
    {14, 2, 1, 0, Scale::Percent, "d9d3f375-1392-455b-9087-4c1a2f2c240b"},
    {18, 0, 0, 0, Scale::Threshold, "8677ad3d-1007-4727-a5e5-6541d042ae8d"},
    {19, 0, 3, 0, Scale::Decay, "9b372eae-c0f8-49f1-9a39-6f54d11332c4"}, {19, 1, 3, 0, Scale::EarlyDelay, "8d9af343-395f-4ff1-96b5-239562cf7211"},
    {19, 2, 3, 0, Scale::LateDelay, "78a08fbe-aae4-4944-b98a-994818b65632"}, {19, 3, 3, 0, Scale::ReverbFrequency, "f8a22e7b-793f-455e-add8-b5fc9d713930"},
    {19, 4, 3, 0, Scale::Damping, "f8b453f2-c376-4b48-abb1-45055301ea70"}, {19, 5, 3, 0, Scale::Percent, "8173de7f-1d68-4b95-a079-1b88f805dd40"},
    {19, 6, 3, 0, Scale::Percent, "62a25927-ac61-4775-b1ff-1e7f5ad1031c"}, {19, 7, 3, 0, Scale::ShelfFrequency, "429af1b8-f9e5-4c16-8654-f61db83c226b"},
    {19, 8, 2, 0, Scale::ShelfGain, "0c835252-303e-42f4-84d5-9fed6268490d"}, {19, 9, 0, 0, Scale::ReverbFrequency, "b789576b-27ff-4d15-98e1-941636afddad"},
    {19, 10, 3, 0, Scale::Percent, "58648de7-042b-4792-8ef0-d2690cf54479"}, {19, 11, 2, 1, Scale::Decibels, "3d15fffc-3deb-4d9e-9288-e75bc0f1e368"},
    {19, 12, 2, 1, Scale::Decibels, "4b1f6e2f-0c38-42bf-958c-37c6a555ced8"},
    {20, 0, 1, 0, Scale::Cutoff, "55132a92-d55d-4b98-857b-f57c52272edf"},
    {26, 0, 1, 0, Scale::Cutoff, "5103bef4-77cf-4dd5-89c8-3123c3423eab"},
    {27, 1, 2, 0, Scale::Side, "c8bdcbb5-602c-49a7-b32c-44a97eb4b7ac"}, {27, 2, 2, 0, Scale::HalfTurn, "be5acb77-aa9a-45d9-b344-2dded0d5ba14"},
    {27, 3, 1, 0, Scale::Turn, "ca72847c-293c-47a0-929b-e21009214b75"},
    {27, 12, 3, 0, Scale::Distance, "ddd0ed14-5cb5-4a86-b80f-9b33da817f73"}, {27, 13, 3, 0, Scale::Distance, "506e7c91-5c0b-4f7b-ad8e-aa7dfca0f069"},
    {27, 16, 1, 0, Scale::WholeTurn, "c478cc5f-1a76-4553-b46e-384c5e9ce557"}, {27, 17, 1, 0, Scale::Blend, "d85bb576-8012-49c3-9d09-5e2d079632fc"},
    {StereoPanner, 1, 2, 0, Scale::Side, "c8bdcbb5-602c-49a7-b32c-44a97eb4b7ac"}, {StereoPanner, 2, 2, 0, Scale::HalfTurn, "51482438-7839-48f2-afef-ad4bacc1ec96"},
    {StereoPanner, 3, 1, 0, Scale::Turn, "37e091b5-9570-4b84-89ca-5dfc1eded79f"}, {StereoPanner, 5, 2, 1, Scale::Decibels, "5fb6dc8a-3c2d-4e1d-9abf-79b144b49a98"},
    {StereoPanner, 7, 2, 0, Scale::HalfTurn, "b230bdd2-3314-4a83-97c1-027b13df70bb"}, {StereoPanner, 8, 2, 0, Scale::HalfTurn, "e0851dc5-d903-42b5-93d6-a1fa6a63bc24"},
    {28, 0, 2, 1, Scale::Decibels, "723dff38-333e-478a-a236-22ae108b7df7"}, {28, 1, 2, 1, Scale::Decibels, "b85730eb-7a94-45ae-9def-28f4ff5bec8b"},
    {28, 2, 2, 1, Scale::Decibels, "6f55275f-5a98-4c18-a538-aa4aed112d9d"}, {28, 3, 3, 0, Scale::Crossover, "f4b9b090-0f1d-4264-a9c8-ba5e065b8327"},
    {28, 4, 3, 0, Scale::Crossover, "b32d7988-c51c-4050-832b-84b87ef81041"},
    {33, 1, 2, 1, Scale::Decibels, "781c2456-510b-4a1d-8e10-77b10e673519"}, {33, 2, 2, 1, Scale::Decibels, "3805c21e-1854-431e-832f-36bff000acdf"},
    {33, 3, 2, 1, Scale::Decibels, "2431a32b-282f-4e5f-97a8-be953a4297c9"}, {33, 4, 2, 1, Scale::Decibels, "da3f649e-6c40-4abe-a368-7f9417eee216"},
    {33, 5, 2, 1, Scale::Decibels, "15e37282-c8d1-4ef8-ba12-78476af2dffe"}, {33, 6, 2, 1, Scale::Decibels, "f01c962e-6f05-4d1d-8b1f-46ebe19ac355"},
    {36, 1, 3, 0, Scale::Frequency, "99bd0b85-f3ae-4a28-bccf-8b51eb9d6daa"}, {36, 2, 3, 0, Scale::Quality, "fe7a743b-a645-4894-a94f-4e5b67be9def"},
    {36, 3, 2, 0, Scale::Gain, "56eb2957-ce69-4051-beed-e1d42a2c0dbb"}, {36, 5, 3, 0, Scale::Frequency, "ef5d5aee-2fa3-45fb-90f7-d3d5d4d6db51"},
    {36, 6, 3, 0, Scale::Quality, "6eedcf52-95a8-4bb0-88d5-68302ff05362"}, {36, 7, 2, 0, Scale::Gain, "126dc4f6-0457-450c-8480-31b42491741b"},
    {36, 9, 3, 0, Scale::Frequency, "f8ed9ba7-ea65-4133-9a8d-cee084355cac"}, {36, 10, 3, 0, Scale::Quality, "5b776626-2514-4bd0-aff6-633e57288c33"},
    {36, 11, 2, 0, Scale::Gain, "bd8a61d2-f0c9-4857-b35c-334305f9c663"}, {36, 13, 3, 0, Scale::Frequency, "a28446fd-e298-4ddc-8e12-369bcbd5739c"},
    {36, 14, 3, 0, Scale::Quality, "64ca513d-38f7-404e-b7ce-67d2f152e05e"}, {36, 15, 2, 0, Scale::Gain, "f1503869-0cd9-4e95-9647-830ff97806ac"},
    {36, 17, 3, 0, Scale::Frequency, "9679c2e4-bbeb-4485-9489-41ad401c2623"}, {36, 18, 3, 0, Scale::Quality, "e90ea2b3-ed6d-4622-873c-68b50a9ea60d"},
    {36, 19, 2, 0, Scale::Gain, "308270af-efc3-49fb-9ae1-31e245398d38"},
};
struct NamedRow {
    const char* Name;
    Row Setup;
};
constexpr NamedRow instrumentRows[]{
    {"volume", {0, 0, 2, 1, Scale::Decibels, "7400f0ce-d180-44f9-94a2-dbe1fe7dbaf4"}}, {"pitch", {0, 1, 2, 0, Scale::Pitch, "c18c2107-7bb9-4cdc-8453-19b881db2e14"}},
    {"fade", {0, 4, 4, 0, Scale::Unit, "678d3693-0732-4013-83fc-6262aa4b587e"}}, {"start_offset", {0, 11, 1, 0, Scale::Percent, "7f2a7f25-64d1-4e57-90f6-27cfc24462fe"}},
};
constexpr NamedRow scatterRows[]{ // Of a multi instrument that a scatterer spawns.
    {"direction", {0, 5, 2, 0, Scale::Direction, "1002773e-1415-45a9-8481-e4aa16d012dc"}}, {"elevation", {0, 6, 2, 0, Scale::Elevation, "45ce424d-cfbe-454b-894f-da78705679f2"}},
    {"distance", {0, 7, 2, 0, Scale::Distance, "06f9f950-bebb-4c2b-9c60-283912746b36"}},
};
constexpr NamedRow spawnRow{"spawn_rate", {0, 22, 1, 0, Scale::FiveHundred, "fca5b36b-3b8f-48f6-882e-bd6eb1ef6df0"}};
constexpr NamedRow busRows[]{
    {"volume", {0, 0, 2, 1, Scale::Decibels, "d65ba128-a6f5-41d9-b6a1-a7c402f329ac"}}, {"pitch", {0, 1, 2, 0, Scale::Pitch, "a3954632-d7fa-45dc-838b-a64a1b271789"}},
};
constexpr NamedRow sendRow{"level", {0, 0, 2, 1, Scale::Decibels, "c021a555-2747-4628-a01b-b732941315e2"}};
constexpr NamedRow intensityRow{"intensity", {0, IntensityProperty, 4, 0, Scale::Percent, "832a008e-7173-475c-9bcb-960a5071c04e"}};
constexpr NamedRow eventRows[]{
    {"min_distance", {0, 30, 3, 0, Scale::Distance, "d762499c-381b-4585-b9ba-6e5d09a7315a"}}, {"max_distance", {0, 31, 3, 0, Scale::Distance, "c79ba1fd-6e75-4873-a3a4-479b9f08ebd5"}},
};
constexpr NamedRow amountRow{"amount", {0, 12, 2, 0, Scale::Percent, "2b64aeb9-a42e-43af-938c-1626bd16c676"}};
constexpr NamedRow oscillatorRows[]{
    {"phase", {0, 11, 3, 0, Scale::Direction, "696497c7-bf27-42ef-97af-9f68c9c723cb"}}, {"rate", {0, 27, 3, 0, Scale::OscillatorRate, "c35587e0-35b4-4517-a37a-97e88e7ac93f"}},
};
constexpr NamedRow depthRow{"depth", {0, 12, 2, 0, Scale::Depth, "446c1806-c162-499c-9b6d-2452a42716d5"}};
constexpr NamedRow volumeDepthRow{"depth", {0, 13, 2, 0, Scale::Eighty, "fd0ba62e-a021-437d-a26b-adede28026d1"}};
constexpr std::uint32_t volumeAmount = 13; // Of a random modulator.
bool isVolumeAmount(std::string_view form, std::uint32_t type) { return form == "MODS" && type == (VolumeModulator | 1u); }
const Row* find(const NamedRow* begin, const NamedRow* end, std::uint32_t property) {
    const auto found = std::find_if(begin, end, [&](const auto& row) { return row.Setup.Property == property; });
    return found == end ? nullptr : &found->Setup;
}
bool isInstrument(std::string_view form) {
    constexpr std::array<std::string_view, 7> forms{"WAIS", "MUIS", "SPIS", "EVIS", "PRIS", "CMDS", "SLNS"};
    return std::find(forms.begin(), forms.end(), form) != forms.end();
}
bool isBus(std::string_view form) { return form == "GBSS" || form == "MBSS" || form == "RBSS"; }
std::vector<NamedRow> named(std::string_view form, std::uint32_t type) {
    std::vector<NamedRow> result;
    const auto add = [&](const auto& rows) { result.insert(result.end(), std::begin(rows), std::end(rows)); };
    if (isInstrument(form)) add(instrumentRows);
    if (form == "MUIS") add(scatterRows);
    if (form == "SPIS") result.push_back(spawnRow);
    if (isBus(form)) add(busRows);
    if (form == "SEFX") result.push_back(sendRow);
    if (form == "SNAS") result.push_back(intensityRow);
    if (form == "EVTS") add(eventRows);
    if (form == "MODS") {
        const bool volume = type & VolumeModulator;
        if ((type & 0xffffu) == 1 && !volume) result.push_back(amountRow);
        if ((type & 0xffffu) == 3) {
            add(oscillatorRows);
            result.push_back(volume ? volumeDepthRow : depthRow);
        }
    }
    return result;
}
PropertySetup setup(const Row& row) { return {row.Resolution, row.ValueType, ParseGuid(row.Mapping), pointsOf(row.Curve)}; }
// FMOD Studio's mapping of this property is not known, but any will do: only
// its points matter. Ends of the range at 0 and 1, decibels on their usual scale.
PropertySetup ownSetup(const std::string& key, float minimum, float maximum, bool decibels) {
    PropertySetup result{static_cast<std::uint16_t>(decibels ? 2 : 3), static_cast<std::uint16_t>(decibels), DerivedGuid("OpenFmod mapping " + key), {}};
    result.Points = decibels ? pointsOf(Scale::Decibels) : maximum > 1e6f ? pointsOf(Scale::Distance) : Points{{0, minimum}, {1, maximum}};
    return result;
}
const EffectParameterInfo* parameterOf(std::uint32_t type, std::uint32_t property) {
    const auto* effect = property >= EffectProperties ? FindEffect(type & 0xffffu) : nullptr;
    if (!effect || property - EffectProperties >= effect->Parameters.size()) return nullptr;
    return &effect->Parameters[property - EffectProperties];
}
}
std::optional<PropertySetup> FindSetup(std::string_view form, std::uint32_t type, std::uint32_t property) {
    if (form == "BEFX") {
        const auto row = std::find_if(std::begin(effectRows), std::end(effectRows), [&](const auto& entry) { return entry.Type == type && entry.Property + EffectProperties == property; });
        if (row != std::end(effectRows)) return setup(*row);
        const auto* parameter = parameterOf(type, property);
        if (!parameter || parameter->Name.empty() || parameter->Kind != ParameterKind::Float) return std::nullopt;
        // A volume that can be silent, not a gain around zero.
        const bool decibels = parameter->Minimum == -80 && parameter->Maximum == 10;
        return ownSetup(std::to_string(type) + '/' + std::to_string(property), parameter->Minimum, parameter->Maximum, decibels);
    }
    if (form == "VCAS" && property == 0) return ownSetup("vca/0", 0, 0, true);
    if (isVolumeAmount(form, type) && property == volumeAmount) return ownSetup("random/13", 0, 80, false);
    const auto rows = named(form, type);
    const auto* row = rows.empty() ? nullptr : find(rows.data(), rows.data() + rows.size(), property);
    if (!row) return std::nullopt;
    return setup(*row);
}
std::optional<std::uint32_t> FindPropertyNumber(std::string_view form, std::uint32_t type, std::string_view name) {
    if (form == "BEFX") {
        const auto* effect = FindEffect(type & 0xffffu);
        const auto parameter = effect ? FindEffectParameter(*effect, name) : std::nullopt;
        if (!parameter) return std::nullopt;
        // Numbers may count from 0 or, as banks have them, from 1000.
        return *parameter >= EffectProperties ? *parameter : *parameter + EffectProperties;
    }
    if (form == "VCAS" && name == "volume") return 0;
    if (isVolumeAmount(form, type) && name == "amount") return volumeAmount;
    for (const auto& row : named(form, type)) if (row.Name == name || std::to_string(row.Setup.Property) == name) return row.Setup.Property;
    return std::nullopt;
}
std::string PropertyName(std::string_view form, std::uint32_t type, std::uint32_t property) {
    if (form == "BEFX") {
        const auto* parameter = parameterOf(type, property);
        if (parameter && !parameter->Name.empty()) return parameter->Name;
    }
    if (form == "VCAS" && property == 0) return "volume";
    if (isVolumeAmount(form, type) && property == volumeAmount) return "amount";
    for (const auto& row : named(form, type)) if (row.Setup.Property == property) return row.Name;
    if (form == "PRMS" && property == CursorProperty) return "value";
    return std::to_string(property);
}
PropertySetup CursorSetup(const Guid& parameter, float minimum, float maximum) {
    return {3, 0, Combined(parameter, CursorIdentity), {{0, minimum}, {1, maximum}}};
}
float CheckedLevel(float decibels) {
    if (!(decibels >= -80 && decibels <= 10)) throw FormatError("A level goes from -80 to 10 dB");
    return decibels;
}
std::string EncodeMapping(const std::vector<Studio::MappingPoint>& points) {
    std::vector<std::string> entries;
    for (const auto& point : points) {
        std::string entry;
        AppendFloat(entry, point.Input);
        AppendFloat(entry, point.Output);
        entries.push_back(std::move(entry));
    }
    return FixedElements(entries, 8);
}
}
