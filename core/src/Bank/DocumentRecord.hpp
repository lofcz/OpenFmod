#ifndef OPENFMOD_BANK_DOCUMENTRECORD_HPP
#define OPENFMOD_BANK_DOCUMENTRECORD_HPP
#include "OpenFmod/Bank/Identity.hpp"
#include <optional>
#include <string>
#include <string_view>
#include <vector>
// Field positions within the records of a bank, for edits that leave every
// other byte of a record alone.
namespace OpenFmod::Bank::Detail {
struct Range {
    std::size_t Begin{};
    std::size_t End{};
};
void Append(std::string& bytes, std::uint64_t value, std::size_t width);
void AppendFloat(std::string& bytes, float value);
void AppendCompact(std::string& bytes, std::size_t value);
void AppendGuid(std::string& bytes, const Guid& id);
// Entries of one size carry it once, the others each their own.
std::string FixedElements(const std::vector<std::string>& entries, std::size_t size);
std::string VariableElements(const std::vector<std::string>& entries);
std::string GuidElements(const std::vector<Guid>& ids);
std::vector<std::string_view> ReadElements(std::string_view bytes, const Range& range);
std::vector<Guid> ReadGuidElements(std::string_view bytes, const Range& range);
Guid GuidAt(std::string_view bytes, std::size_t position);
std::uint32_t UnsignedAt(std::string_view bytes, std::size_t position);
float FloatAt(std::string_view bytes, std::size_t position);
// The entries of a range as strings, to be changed and put back.
std::vector<std::string> CopyElements(std::string_view bytes, const Range& range);
// FMOD's banks sort sets of objects by the bytes of their identities.
void SortById(std::vector<std::string>& entries);
std::string SortedGuids(std::string_view bytes, const Range& range, const Guid& added);
std::string Replaced(std::string_view bytes, const Range& range, std::string_view value);
std::string WithUnsigned(std::string_view bytes, std::size_t position, std::uint32_t value);
std::string WithFloat(std::string_view bytes, std::size_t position, float value);
std::string WithGuid(std::string_view bytes, std::size_t position, const Guid& id);
Guid Combined(const Guid& a, const Guid& b);
// Exclusive or with these turns one identity into another that belongs to it.
extern const Guid LoopIdentity; // Marker of a loop region to its transition.
extern const Guid SnapshotIdentity; // Snapshot event to its snapshot.
extern const Guid SnapshotBusIdentity; // Snapshot event to its master bus.
extern const Guid CursorIdentity; // Parameter to the mapping of its value.
// The number that stands for a property of an object within a snapshot.
std::uint32_t SnapshotKey(const Guid& target, std::uint32_t property);
// The same key always gives the same GUID, marked as a random one.
Guid DerivedGuid(std::string_view key);
// Bob Jenkins' hash of a key, which starts from both values and replaces them.
void Lookup3(std::string_view key, std::uint32_t& first, std::uint32_t& second);
// The 64-bit number by which games may name a parameter.
std::string ParameterNumber(const Guid& parameter);

struct EventFields {
    static constexpr std::size_t Snapshot = 16, Timeline = 32, InputBus = 48, MasterBus = 64;
    static constexpr std::size_t MaximumInstances = 80, Priority = 84, RejectNew = 88, Scheduling = 89;
    Range Layouts;
    std::size_t Doppler{};
    std::size_t Stealing{};
    std::size_t Cooldown{};
    std::size_t Flags{};
    Range Groups;
    Range ParameterIds;
    Range Instruments;
    std::optional<std::size_t> Distances; // Absent before FEV 137.
    EventFields(std::string_view bytes, std::uint32_t version);
};
struct TimelineFields {
    Range Triggered;
    Range TimeLocked;
    Range SustainPoints;
    Range Markers;
    Range Tempo;
    explicit TimelineFields(std::string_view bytes);
};
struct TransitionFields {
    static constexpr std::size_t Destination = 16, Start = 32, End = 36;
    Range Condition; // With its size.
    std::size_t QuantizationMode{};
    std::size_t QuantizationInterval{};
    std::size_t Probability{};
    std::size_t Flags{};
    explicit TransitionFields(std::string_view bytes);
};
// Whether a transition leads from the end of a loop region back to its start.
bool ClosesLoop(std::string_view transition);
struct SequenceFields {
    static constexpr std::size_t Duration = 0;
    Range Curves;
    Range Triggered;
    Range TimeLocked;
    std::size_t SourceLength{}; // The length of the destination follows.
    Range SourceFades;
    Range DestinationFades;
    std::size_t FadeMapping{};
    Range CurveReplacements;
    explicit SequenceFields(std::string_view bytes);
};
struct InstrumentFields {
    static constexpr std::size_t Owner = 0, Volume = 16, Pitch = 20, LoopCount = 24, Flags = 28, Probability = 36;
    static constexpr std::size_t MinimumDelay = 40, MaximumDelay = 44, AutoPitchParameter = 56, MaximumInstances = 80, Bus = 86;
    std::size_t Stealing{};
    std::size_t SourceOffset{};
    std::size_t StartOffset{};
    Range Condition; // With its size.
    explicit InstrumentFields(std::string_view bytes);
};
struct BusFields {
    Range PreEffects;
    Range PostEffects;
    std::size_t Volume{};
    std::size_t Pitch{};
    Range VolumeControls;
    std::size_t MaximumInstances{};
    std::size_t Stealing{};
    Range PreLayouts; // Channel layouts at the effects.
    Range PostLayouts;
    BusFields(std::string_view bytes, std::uint32_t version);
};
struct ParameterFields {
    static constexpr std::size_t Flags = 16, Type = 20;
    Range Name; // With its length.
    std::size_t Minimum{};
    std::size_t Maximum{};
    std::size_t Default{};
    std::optional<std::size_t> SeekSpeeds; // Absent in FEV 143.
    std::optional<Range> Labels; // Absent before FEV 139.
    ParameterFields(std::string_view bytes, std::uint32_t version);
};
struct LayoutFields {
    static constexpr std::size_t Parameter = 16;
    Range Instruments;
    explicit LayoutFields(std::string_view bytes);
};
struct PropertyFields {
    static constexpr std::size_t Mapping = 8;
    Range Curves;
    Range Modulators;
    explicit PropertyFields(std::string_view bytes);
};
}
#endif
