#include "OpenFmod/Bank/DocumentJson.hpp"
#include "OpenFmod/Bank/Inspector.hpp"
#include "DocumentRecord.hpp"
#include "OpenFmod/Studio/Effect/Configuration.hpp"
#include "OpenFmod/Studio/Project/Model.hpp"
#include "OpenFmod/Studio/Timeline/Playback/Bounds.hpp"
#include "DocumentJsonMix.hpp"
#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <locale>
#include <set>
#include <sstream>
namespace OpenFmod::Bank {
namespace {
struct JsonMember;
struct Json {
    enum class Kind { Null, Boolean, Number, String, Array, Object };
    Kind Type{};
    bool Boolean{};
    double Number{};
    std::string Text;
    std::vector<Json> Items;
    std::vector<JsonMember> Members;
};
struct JsonMember {
    std::string Name;
    Json Value;
};
class Parser {
public:
    explicit Parser(std::string_view text) : text(text) {}
    Json Read() {
        auto result = value(0);
        space();
        if (position != text.size()) fail("Unexpected trailing data");
        return result;
    }
private:
    [[noreturn]] void fail(const std::string& reason) const { throw FormatError(reason + " in JSON at byte " + std::to_string(position)); }
    void space() { while (position < text.size() && std::string_view(" \t\r\n").find(text[position]) != std::string_view::npos) ++position; }
    char peek() {
        space();
        if (position >= text.size()) fail("Unexpected end");
        return text[position];
    }
    bool accept(char wanted) {
        if (peek() != wanted) return false;
        ++position;
        return true;
    }
    void expect(char wanted) { if (!accept(wanted)) fail(std::string("Expected ") + wanted); }
    std::uint32_t unit() {
        if (text.size() - position < 4) fail("Truncated escape");
        std::uint32_t result = 0;
        for (int digit = 0; digit < 4; ++digit) {
            const auto place = std::string_view("0123456789abcdef").find(static_cast<char>(text[position] | (text[position] >= 'A' ? 0x20 : 0)));
            if (place == std::string_view::npos) fail("Invalid escape");
            result = result << 4 | static_cast<std::uint32_t>(place);
            ++position;
        }
        return result;
    }
    void escape(std::string& result) {
        if (position >= text.size()) fail("Unterminated string");
        const char kind = text[position++];
        const auto place = std::string_view("\"\\/bfnrt").find(kind);
        if (place != std::string_view::npos) { result += "\"\\/\b\f\n\r\t"[place]; return; }
        if (kind != 'u') fail("Invalid escape");
        auto code = unit();
        if (code >= 0xd800 && code < 0xdc00) {
            if (text.substr(position, 2) != "\\u") fail("Invalid escape");
            position += 2;
            const auto low = unit();
            if (low < 0xdc00 || low > 0xdfff) fail("Invalid escape");
            code = 0x10000 + ((code - 0xd800) << 10) + (low - 0xdc00);
        } else if (code >= 0xdc00 && code < 0xe000) fail("Invalid escape");
        if (code < 0x80) { result += static_cast<char>(code); return; }
        const int tail = code < 0x800 ? 1 : code < 0x10000 ? 2 : 3;
        result += static_cast<char>((0xff00u >> (tail + 1) & 0xffu) | code >> (tail * 6));
        for (int byte = tail - 1; byte >= 0; --byte) result += static_cast<char>(0x80u | (code >> (byte * 6) & 0x3fu));
    }
    std::string string() {
        expect('"');
        std::string result;
        while (true) {
            if (position >= text.size()) fail("Unterminated string");
            const char byte = text[position++];
            if (byte == '"') return result;
            if (static_cast<unsigned char>(byte) < 0x20) fail("Control character");
            if (byte == '\\') escape(result);
            else result += byte;
        }
    }
    Json value(unsigned depth) {
        if (depth > 64) fail("Excessive nesting");
        Json result;
        const char first = peek();
        if (first == '"') {
            result.Type = Json::Kind::String;
            result.Text = string();
        } else if (first == '[') {
            result.Type = Json::Kind::Array;
            ++position;
            if (accept(']')) return result;
            do result.Items.push_back(value(depth + 1)); while (accept(','));
            expect(']');
        } else if (first == '{') {
            result.Type = Json::Kind::Object;
            ++position;
            if (accept('}')) return result;
            do {
                if (peek() != '"') fail("Expected a name");
                auto name = string();
                expect(':');
                if (std::any_of(result.Members.begin(), result.Members.end(), [&](const auto& member) { return member.Name == name; })) fail("Repeated name " + name);
                auto member = value(depth + 1);
                result.Members.push_back({std::move(name), std::move(member)});
            } while (accept(','));
            expect('}');
        } else if (text.substr(position, 4) == "true" || text.substr(position, 5) == "false") {
            result.Type = Json::Kind::Boolean;
            result.Boolean = first == 't';
            position += result.Boolean ? 4 : 5;
        } else if (text.substr(position, 4) == "null") position += 4;
        else {
            const auto begin = position;
            while (position < text.size() && std::string_view("+-.0123456789eE").find(text[position]) != std::string_view::npos) ++position;
            const std::string token(text.substr(begin, position - begin));
            const auto digits = token.empty() ? token : token.substr(token.front() == '-');
            std::istringstream stream(token);
            stream.imbue(std::locale::classic());
            stream >> result.Number;
            if (digits.empty() || digits.front() < '0' || digits.front() > '9' || !stream || stream.peek() != std::char_traits<char>::eof() || !std::isfinite(result.Number)) {
                position = begin;
                fail("Invalid value");
            }
            result.Type = Json::Kind::Number;
        }
        return result;
    }
    std::string_view text;
    std::size_t position{};
};
std::string quote(std::string_view text) {
    std::ostringstream result;
    result << '"' << std::hex << std::setfill('0');
    for (const char byte : text) {
        if (byte == '"' || byte == '\\') result << '\\' << byte;
        else if (static_cast<unsigned char>(byte) < 0x20) result << "\\u" << std::setw(4) << static_cast<int>(byte);
        else result << byte;
    }
    result << '"';
    return result.str();
}
std::string quote(const Guid& id) { return id == Guid{} ? "null" : quote(FormatGuid(id)); }

// Writes JSON with the commas in place.
class Output {
public:
    Output() { stream.imbue(std::locale::classic()); stream << std::setprecision(9); }
    void Name(std::string_view name) { separate(); stream << quote(name) << ':'; fresh = true; }
    void Open(char bracket) { separate(); stream << bracket; fresh = true; }
    void Close(char bracket) { stream << bracket; fresh = false; }
    void Raw(std::string_view value) { separate(); stream << value; }
    void Field(std::string_view name, const Guid& id) { Name(name); Raw(quote(id)); }
    void Field(std::string_view name, std::string_view text) { Name(name); Raw(quote(text)); }
    void Field(std::string_view name, const char* text) { Field(name, std::string_view(text)); }
    void Field(std::string_view name, bool value) { Name(name); Raw(value ? "true" : "false"); }
    void Field(std::string_view name, double value) {
        Name(name);
        separate();
        if (std::isfinite(value)) stream << value;
        else stream << "null";
    }
    void Field(std::string_view name, float value) { Field(name, static_cast<double>(value)); }
    void Field(std::string_view name, std::uint32_t value) { Name(name); Raw(std::to_string(value)); }
    void Field(std::string_view name, std::int32_t value) { Name(name); Raw(std::to_string(value)); }
    std::string Take() const { return stream.str(); }
private:
    void separate() { if (!fresh) stream << ','; fresh = false; }
    std::ostringstream stream;
    bool fresh = true;
};
// In the order of their numbers in a bank.
constexpr std::array<std::string_view, 5> commandNames{"stop_events", "cut_events", "set_parameter", "add_to_parameter", "start_event"};
constexpr std::array<std::string_view, 5> attenuationNames{"linear_squared", "linear", "inverse", "inverse_tapered", "custom"};
constexpr std::array<std::string_view, 3> quantizationNames{"none", "bars", "eighth_notes"};
class Exporter {
public:
    Exporter(const Studio::Project& project, std::vector<CatalogEntry> catalog) : project(project), catalog(std::move(catalog)) {
        for (const auto& entry : this->catalog) paths.emplace(entry.Id, entry.Path);
    }
    std::string Run() {
        out.Open('{');
        out.Field("version", project.Version);
        out.Field("id", project.Id);
        out.Name("events"); out.Open('[');
        for (const auto& [id, event] : project.Events) writeEvent(id, event.Definition, event.Properties);
        out.Close(']');
        out.Name("buses"); out.Open('[');
        for (const auto& [id, bus] : project.Buses) writeBus(id, bus);
        out.Close(']');
        out.Name("parameters"); out.Open('[');
        for (const auto& [id, parameter] : project.Parameters) writeParameter(id, parameter);
        out.Close(']');
        out.Name("waves"); out.Open('[');
        for (const auto& [id, wave] : project.Sources.Waves) {
            const auto& sample = project.Sources.Require(id);
            out.Open('{');
            out.Field("id", id);
            out.Field("bank", wave.BankIndex);
            out.Field("sample", wave.SampleIndex);
            out.Field("name", sample.Name);
            out.Field("mode", wave.Mode == LoadingMode::Streaming ? "streaming" : wave.Mode == LoadingMode::Decoded ? "decoded" : "compressed");
            out.Field("seconds", sample.Rate ? static_cast<double>(sample.Frames) / sample.Rate : 0);
            out.Close('}');
        }
        out.Close(']');
        Detail::MixExport<Output>(out, project).WriteLists([&](const Guid& id) { identify(id); }, [&](std::string_view name, const Guid& id) { reference(name, id); },
            [&](const auto& properties, std::string_view form, std::uint32_t type) { writeCurves(properties, form, type); });
        if (const auto& table = project.Sources.Table; !table.Entries.empty()) {
            out.Name("audio_table"); out.Open('{');
            out.Field("bank", table.SoundBank);
            out.Name("entries"); out.Open('[');
            for (const auto& entry : table.Entries) {
                std::ostringstream hash;
                hash << std::hex << std::setfill('0') << std::setw(16) << entry.Key;
                out.Open('{');
                out.Field("hash", hash.str());
                out.Field("sample", entry.Sample);
                const auto& samples = project.Sources.Banks.at(table.SoundBank).Samples;
                const auto& name = samples[entry.Sample].Name;
                out.Field("name", name);
                // The key itself is not in the bank, but often it is the name.
                if (HashAudioKey(name) == entry.Key) out.Field("key", name);
                out.Close('}');
            }
            out.Close(']');
            out.Close('}');
        }
        out.Name("paths"); out.Open('[');
        for (const auto& entry : catalog) {
            out.Open('{');
            out.Field("id", entry.Id);
            out.Field("path", entry.Path);
            out.Close('}');
        }
        out.Close(']');
        out.Close('}');
        return out.Take();
    }
private:
    void identify(const Guid& id) {
        out.Field("id", id);
        if (const auto path = paths.find(id); path != paths.end()) out.Field("path", path->second);
    }
    void reference(std::string_view name, const Guid& id) {
        const auto path = paths.find(id);
        if (path != paths.end()) out.Field(name, path->second);
        else out.Field(name, id);
    }
    void writeCurves(const std::map<std::uint32_t, Studio::Property>& properties, std::string_view form = {}, std::uint32_t type = 0) {
        if (properties.empty()) return;
        out.Name("automation"); out.Open('[');
        for (const auto& [number, property] : properties) for (const auto& id : property.Curves) {
            out.Open('{');
            out.Field("id", id);
            out.Field("property", form.empty() ? propertyName(number) : Detail::PropertyName(form, type, number));
            const auto controller = project.Controllers.find(id);
            if (controller != project.Controllers.end()) {
                out.Field("curve", controller->second.CurveId);
                writePoints(property, controller->second);
            }
            out.Close('}');
        }
        out.Close(']');
        out.Name("modulators"); out.Open('[');
        for (const auto& [number, property] : properties) for (const auto& id : property.Modulators) {
            out.Open('{');
            out.Field("id", id);
            out.Field("property", form.empty() ? propertyName(number) : Detail::PropertyName(form, type, number));
            out.Close('}');
        }
        out.Close(']');
    }
    // In the units of the property, as add-automation takes them.
    void writePoints(const Studio::Property& property, const Studio::Controller& controller) {
        const auto curve = project.Curves.find(controller.CurveId);
        const auto mapping = project.Mappings.find(property.MappingId);
        if (curve == project.Curves.end() || mapping == project.Mappings.end()) return;
        const bool ticks = std::any_of(project.Timelines.begin(), project.Timelines.end(), [&](const auto& entry) {
            const auto& ids = entry.second.Controllers;
            return std::find(ids.begin(), ids.end(), controller.Id) != ids.end();
        });
        out.Name("points"); out.Open('[');
        for (const auto& point : curve->second.GetPoints()) {
            out.Open('{');
            if (ticks) out.Field("position", point.Coordinate);
            else {
                float position{};
                std::memcpy(&position, &point.Coordinate, sizeof(position));
                out.Field("position", position);
            }
            out.Field("value", mapping->second.Transform(point.Value));
            out.Field("tension", point.Tension);
            out.Field("interpolation", static_cast<std::uint32_t>(point.Type));
            out.Close('}');
        }
        out.Close(']');
    }
    void writeCondition(const Studio::Condition& condition) {
        const auto terms = condition.GetTerms();
        if (!terms) return out.Field("condition", "of another kind");
        if (terms->Entries.empty()) return;
        out.Name("condition"); out.Open('[');
        for (const auto& term : terms->Entries) {
            out.Open('{');
            if (term.Parameter) {
                reference("parameter", *term.Parameter);
                out.Field("min", term.Minimum);
                out.Field("max", term.Maximum);
                out.Field("exclude_max", !term.IncludesMaximum);
                out.Field("inverted", term.Inverted);
            } else out.Field("stopping", !term.Inverted);
            out.Close('}');
        }
        out.Close(']');
        out.Field("match_any", terms->MatchesAny);
    }
    void writeFades(const char* name, const std::vector<Studio::CurveBinding>& fades) {
        out.Name(name); out.Open('[');
        for (const auto& fade : fades) {
            out.Open('{');
            out.Field("track", fade.Target);
            out.Name("points"); out.Open('[');
            if (const auto curve = project.Curves.find(fade.Curve); curve != project.Curves.end()) for (const auto& point : curve->second.GetPoints()) {
                out.Open('{');
                out.Field("position", point.Coordinate);
                out.Field("value", point.Value);
                out.Field("tension", point.Tension);
                out.Field("interpolation", static_cast<std::uint32_t>(point.Type));
                out.Close('}');
            }
            out.Close(']');
            out.Close('}');
        }
        out.Close(']');
    }
    void writeSequence(const Studio::TransitionSequence& sequence) {
        out.Name("timeline"); out.Open('{');
        out.Field("length", sequence.Duration);
        out.Field("source_length", sequence.SourceOffset);
        out.Field("destination_length", sequence.DestinationOffset);
        writeFades("source_fades", sequence.SourceFades);
        writeFades("destination_fades", sequence.DestinationFades);
        writeSchedule(sequence.Triggered, sequence.TimeLocked);
        out.Close('}');
    }
    void writeSchedule(const std::vector<Studio::ScheduledInstrument>& triggered, const std::vector<Studio::ScheduledInstrument>& timeLocked) {
        out.Name("instruments"); out.Open('[');
        for (const auto* list : {&triggered, &timeLocked}) for (const auto& entry : *list) {
            out.Open('{');
            out.Field("start", entry.Start);
            out.Field("length", entry.Duration);
            out.Field("async", list == &triggered);
            writeInstrument(entry.Instrument);
            out.Close('}');
        }
        out.Close(']');
    }
    void writeSpatializer(const Studio::Event& event) {
        auto buses = event.Groups;
        buses.push_back(event.MasterBus);
        for (const auto& id : buses) if (const auto bus = project.Buses.find(id); bus != project.Buses.end()) {
            for (const auto* chain : {&bus->second.PreEffects, &bus->second.PostEffects}) for (const auto& item : *chain) {
                const auto effect = project.Effects.find(item.Id);
                if (effect == project.Effects.end() || effect->second.Type != 27) continue;
                const auto panner = Studio::PannerConfiguration(effect->second.Parameters);
                if (panner.SpatialBlend == 0) continue;
                const auto kind = static_cast<std::size_t>(panner.Attenuation);
                const auto* follows = std::get_if<bool>(&effect->second.Parameters[23]);
                const bool own = !follows || *follows;
                out.Name("spatializer"); out.Open('{');
                out.Field("id", item.Id);
                if (kind < attenuationNames.size()) out.Field("attenuation", attenuationNames[kind]);
                out.Field("min_distance", own ? panner.MinimumDistance : event.MinimumDistance);
                out.Field("max_distance", own ? panner.MaximumDistance : event.MaximumDistance);
                out.Close('}');
                return;
            }
        }
    }
    static bool closesLoop(const Studio::Transition& transition) {
        return (transition.Flags & 2) || transition.Id == Detail::Combined(transition.Destination, Detail::LoopIdentity);
    }
    static std::string propertyName(std::uint32_t number) {
        switch (number) {
            case 0: return "volume";
            case 1: return "pitch";
            case 4: return "fade";
            case 11: return "start_offset";
            default: return std::to_string(number);
        }
    }
    void writeInstrument(const Guid& id) {
        const auto found = project.Instruments.find(id);
        out.Field("id", id);
        if (found == project.Instruments.end()) return;
        const auto& instrument = found->second;
        if (const auto* wave = std::get_if<Studio::WaveInstrument>(&instrument.Definition.Source)) {
            out.Field("kind", "single");
            out.Field("wave", wave->Source);
        } else if (const auto* multi = std::get_if<Studio::MultiInstrument>(&instrument.Definition.Source)) out.Field("kind", multi->Scatter ? "scatterer" : "multi");
        else if (const auto* nested = std::get_if<Studio::EventInstrument>(&instrument.Definition.Source)) {
            out.Field("kind", "event");
            reference("event", nested->Event);
            out.Field("snapshot_intensity", nested->SnapshotIntensity);
            out.Name("parameters"); out.Open('[');
            for (const auto& parameter : nested->Parameters) {
                out.Open('{');
                reference("parameter", parameter.Parameter);
                out.Field("value", parameter.Value);
                out.Close('}');
            }
            out.Close(']');
        } else if (const auto* programmer = std::get_if<Studio::ProgrammerInstrument>(&instrument.Definition.Source)) {
            out.Field("kind", "programmer");
            out.Field("name", programmer->Name);
        } else if (const auto* command = std::get_if<Studio::CommandInstrument>(&instrument.Definition.Source)) {
            out.Field("kind", "command");
            if (command->Type < commandNames.size()) out.Field("command", commandNames[command->Type]);
            reference("target", command->Target);
            out.Field("value", command->Value);
        } else out.Field("kind", "silence");
        const auto& settings = instrument.Settings;
        out.Field("track", settings.Routing.Bus);
        out.Field("volume_db", settings.Properties.at(0));
        out.Field("pitch_semitones", settings.Properties.at(1));
        out.Field("loop_count", settings.LoopCount);
        out.Field("probability", settings.Properties.at(8));
        out.Field("min_delay_ms", settings.MinimumDelayMilliseconds);
        out.Field("max_delay_ms", settings.MaximumDelayMilliseconds);
        out.Field("max_instances", settings.MaximumInstances);
        out.Field("stealing", settings.StealingMode);
        out.Field("source_offset", settings.SourceOffsetTicks);
        out.Field("start_offset_percent", settings.Properties.at(11));
        writeCondition(settings.Trigger);
        writeCurves(instrument.Properties);
        if (!instrument.Variants) return;
        out.Field("play_mode", instrument.Variants->PlayMode);
        out.Field("selection_mode", instrument.Variants->SelectionMode);
        out.Name("playlist"); out.Open('[');
        for (const auto& entry : instrument.Variants->Entries) {
            out.Open('{');
            out.Field("weight", entry.Weight);
            if (++depth < 16) writeInstrument(entry.Id);
            --depth;
            out.Close('}');
        }
        out.Close(']');
    }
    void writeEvent(const Guid& id, const Studio::Event& event, const std::map<std::uint32_t, Studio::Property>& properties) {
        out.Open('{');
        identify(id);
        out.Field("public", (event.Flags & 1) != 0);
        const auto input = project.Buses.find(event.InputBus);
        if (input != project.Buses.end()) reference("output", input->second.Routing.Bus);
        out.Field("master_track", event.MasterBus);
        out.Name("tracks"); out.Open('[');
        for (const auto& group : event.Groups) out.Raw(quote(group));
        out.Close(']');
        out.Field("max_instances", event.MaximumInstances);
        out.Field("stealing", static_cast<std::uint32_t>(event.Stealing));
        out.Field("priority", event.Priority);
        out.Field("cooldown_seconds", event.CooldownSeconds);
        out.Field("doppler_percent", event.DopplerPercent);
        out.Field("min_distance", event.MinimumDistance);
        out.Field("max_distance", event.MaximumDistance);
        writeSpatializer(event);
        writeCurves(properties);
        out.Name("sheets"); out.Open('[');
        for (const auto& sheet : event.ParameterLayouts) if (const auto layout = project.ParameterLayouts.find(sheet); layout != project.ParameterLayouts.end()) {
            out.Open('{');
            out.Field("parameter", layout->second.ParameterId);
            out.Name("instruments"); out.Open('[');
            for (const auto& instrument : layout->second.Instruments) {
                out.Open('{');
                writeInstrument(instrument);
                out.Close('}');
            }
            out.Close(']');
            out.Close('}');
        }
        out.Close(']');
        if (const auto timeline = project.Timelines.find(event.Timeline); timeline != project.Timelines.end()) writeTimeline(timeline->second);
        out.Close('}');
    }
    void writeTimeline(const Studio::TimelineResource& timeline) {
        const auto& model = timeline.Definition;
        out.Name("timeline"); out.Open('{');
        out.Field("length", Studio::TimelineDuration(timeline));
        writeSchedule(model.Triggered, model.TimeLocked);
        std::map<Guid, const Studio::Transition*> loops;
        for (const auto& transition : timeline.Transitions) if (closesLoop(transition)) loops.emplace(transition.Destination, &transition);
        for (const bool loop : {false, true}) {
            out.Name(loop ? "loop_regions" : "markers"); out.Open('[');
            for (const auto& marker : model.Markers) {
                if ((loops.count(marker.Id) != 0) != loop) continue;
                out.Open('{');
                out.Field("id", marker.Id);
                out.Field("name", marker.Name);
                out.Field(loop ? "start" : "position", marker.Position);
                out.Field("length", marker.Duration);
                if (loop) {
                    writeCondition(loops.at(marker.Id)->Trigger);
                    out.Field("probability", loops.at(marker.Id)->Probability);
                    if (loops.at(marker.Id)->Sequence) writeSequence(*loops.at(marker.Id)->Sequence);
                }
                out.Close('}');
            }
            out.Close(']');
        }
        out.Name("transitions"); out.Open('[');
        for (const auto& transition : timeline.Transitions) {
            if (closesLoop(transition)) continue;
            out.Open('{');
            out.Field("id", transition.Id);
            out.Field("destination", transition.Destination);
            out.Field("start", transition.Start);
            out.Field("end", transition.End);
            out.Field("probability", transition.Probability);
            writeCondition(transition.Trigger);
            if (transition.QuantizationMode && transition.QuantizationMode < quantizationNames.size()) {
                out.Field("quantization", quantizationNames[transition.QuantizationMode]);
                out.Field("quantization_interval", transition.QuantizationInterval);
            }
            out.Field("marker", (transition.Flags & 1) != 0);
            out.Field("relative", (transition.Flags & 4) != 0);
            out.Field("inverted", (transition.Flags & 8) != 0);
            out.Field("magnet", (transition.Flags & 16) != 0);
            if (transition.Sequence) writeSequence(*transition.Sequence);
            out.Close('}');
        }
        out.Close(']');
        out.Name("tempo"); out.Open('[');
        for (const auto& marker : model.Tempo) {
            out.Open('{');
            out.Field("id", marker.Id);
            out.Field("position", marker.Position);
            out.Field("bpm", marker.BeatsPerMinute);
            out.Field("numerator", marker.Numerator);
            out.Field("denominator", marker.Denominator);
            out.Close('}');
        }
        out.Close(']');
        out.Name("sustain_points"); out.Open('[');
        for (const auto& point : model.SustainPoints) {
            out.Open('{');
            out.Field("position", point.Position);
            writeCondition(point.Trigger);
            out.Close('}');
        }
        out.Close(']');
        out.Close('}');
    }
    void writeBus(const Guid& id, const Studio::Bus& bus) {
        constexpr const char* kinds[]{"input", "group", "master", "return", "port"};
        out.Open('{');
        identify(id);
        out.Field("kind", kinds[static_cast<std::size_t>(bus.Kind)]);
        reference("parent", bus.Routing.Bus);
        out.Field("volume_db", bus.Levels.VolumeDecibels);
        out.Field("pitch_semitones", bus.Levels.PitchSemitones);
        out.Field("max_instances", bus.MaximumInstances);
        out.Field("stealing", bus.StealingMode);
        out.Field("effects", static_cast<std::uint32_t>(bus.PreEffects.size() + bus.PostEffects.size()));
        writeCurves(bus.Properties);
        Detail::MixExport<Output>(out, project).WriteChain(bus, [&](std::string_view name, const Guid& target) { reference(name, target); },
            [&](const auto& properties, std::string_view form, std::uint32_t type) { writeCurves(properties, form, type); });
        out.Close('}');
    }
    void writeParameter(const Guid& id, const Studio::Parameter& parameter) {
        out.Open('{');
        identify(id);
        out.Field("name", parameter.Name);
        out.Field("type", parameter.Type);
        out.Field("flags", parameter.Flags);
        out.Field("min", parameter.Minimum);
        out.Field("max", parameter.Maximum);
        out.Field("default", parameter.Default);
        if (project.Version < 143) {
            out.Field("seek_speed", parameter.SeekSpeed);
            out.Field("descending_seek_speed", parameter.DescendingSeekSpeed);
        }
        out.Name("labels"); out.Open('[');
        for (const auto& label : parameter.Labels) out.Raw(quote(label));
        out.Close(']');
        out.Close('}');
    }
    const Studio::Project& project;
    std::vector<CatalogEntry> catalog;
    std::map<Guid, std::string> paths;
    Output out;
    unsigned depth{};
};
using Names = std::map<std::string, Guid>;
// The members of an operation. Asking for one marks it as known, so that a
// misspelt member is an error instead of an edit that did less than it says.
class Fields {
public:
    Fields(const DocumentEditor& editor, const Names& names, const Json& object) : editor(editor), names(names), object(object) {
        if (object.Type != Json::Kind::Object) throw FormatError("Expected a JSON object");
    }
    const Json* Find(const std::string& name) {
        known.insert(name);
        for (const auto& member : object.Members) if (member.Name == name) return member.Value.Type == Json::Kind::Null ? nullptr : &member.Value;
        return nullptr;
    }
    const Json& Require(const char* name) {
        const auto* result = Find(name);
        if (!result) throw FormatError(std::string("Missing member: ") + name);
        return *result;
    }
    std::optional<std::string> Text(const char* name) {
        const auto* value = Find(name);
        if (!value) return std::nullopt;
        if (value->Type != Json::Kind::String) throw FormatError(std::string("Expected a string: ") + name);
        return value->Text;
    }
    std::optional<float> Number(const char* name) {
        const auto* value = Find(name);
        if (!value) return std::nullopt;
        if (value->Type != Json::Kind::Number || std::abs(value->Number) > static_cast<double>(std::numeric_limits<float>::max())) throw FormatError(std::string("Expected a number: ") + name);
        return static_cast<float>(value->Number);
    }
    template<class TValue>
    std::optional<TValue> Whole(const char* name) {
        const auto* value = Find(name);
        if (!value) return std::nullopt;
        if (value->Type != Json::Kind::Number || std::trunc(value->Number) != value->Number
            || value->Number < static_cast<double>(std::numeric_limits<TValue>::lowest()) || value->Number > static_cast<double>(std::numeric_limits<TValue>::max())) {
            throw FormatError(std::string("Expected a whole number: ") + name);
        }
        return static_cast<TValue>(value->Number);
    }
    bool Flag(const char* name) {
        const auto* value = Find(name);
        if (!value) return false;
        if (value->Type != Json::Kind::Boolean) throw FormatError(std::string("Expected true or false: ") + name);
        return value->Boolean;
    }
    // Ticks as "start", or seconds as "start_seconds".
    std::optional<std::uint32_t> Time(const char* name) {
        const auto seconds = std::string(name) + "_seconds";
        const auto* value = Find(seconds);
        const auto ticks = Whole<std::uint32_t>(name);
        if (!value) return ticks;
        if (ticks || value->Type != Json::Kind::Number || !(value->Number >= 0 && value->Number * 48000 < 4294967295.0)) throw FormatError("Invalid time: " + seconds);
        return static_cast<std::uint32_t>(std::llround(value->Number * 48000));
    }
    Guid Identity(const Json& value) const {
        if (value.Type != Json::Kind::String) throw FormatError("Expected a path, a GUID or a name");
        if (!value.Text.empty() && value.Text.front() == '$') {
            const auto dot = value.Text.find('.');
            const auto found = names.find(value.Text.substr(1, dot == std::string::npos ? dot : dot - 1));
            if (found == names.end()) throw FormatError("No earlier operation is named " + value.Text);
            return dot == std::string::npos ? found->second : part(found->second, value.Text.substr(dot + 1));
        }
        return editor.Resolve(value.Text);
    }
    std::optional<Guid> Id(const char* name) {
        const auto* value = Find(name);
        if (!value) return std::nullopt;
        return Identity(*value);
    }
    Guid RequireId(const char* name) { return Identity(Require(name)); }
    std::uint32_t RequireTime(const char* name) {
        const auto result = Time(name);
        if (!result) throw FormatError(std::string("Missing member: ") + name);
        return *result;
    }
    Fields Nested(const Json& value) const { return Fields(editor, names, value); }
    void Finish() const {
        for (const auto& member : object.Members) if (!known.count(member.Name)) throw FormatError("Unknown member: " + member.Name);
    }
private:
    // What an event is made of: "$name.track", "$name.master" or "$name.instrument".
    Guid part(const Guid& event, const std::string& kind) const {
        if (kind == "master") return editor.GetMasterTrack(event);
        const auto list = kind == "track" ? editor.GetTracks(event) : kind == "instrument" ? editor.GetInstruments(event) : std::vector<Guid>{};
        if (list.empty()) throw FormatError("The event has no " + kind);
        return list.front();
    }
    const DocumentEditor& editor;
    const Names& names;
    const Json& object;
    std::set<std::string> known;
};
class Operations {
public:
    explicit Operations(DocumentEditor& editor) : editor(editor) {}
    std::string Run(std::string_view json) {
        const auto list = Parser(json).Read();
        if (list.Type != Json::Kind::Array) throw FormatError("Expected a JSON array of operations");
        Output out;
        out.Open('[');
        for (std::size_t position = 0; position < list.Items.size(); ++position) {
            std::string kind;
            try {
                Fields fields(editor, names, list.Items[position]);
                kind = fields.Text("op").value_or("");
                const auto name = fields.Text("as");
                const auto id = apply(kind, fields);
                fields.Finish();
                if (name) {
                    if (id == Guid{}) throw FormatError("The operation makes nothing to name");
                    names[*name] = id;
                }
                out.Raw(quote(id));
            } catch (const std::exception& error) {
                throw FormatError("Operation " + std::to_string(position) + " (" + kind + "): " + error.what());
            }
        }
        out.Close(']');
        return out.Take();
    }
private:
    // A wave by GUID or name, {"bank": 0, "sample": 3} or {"sample": "name"}.
    Guid wave(Fields& fields, const Json& value) {
        if (value.Type == Json::Kind::String) return fields.Identity(value);
        auto choice = fields.Nested(value);
        const auto bank = choice.Whole<std::uint32_t>("bank");
        const auto& sample = choice.Require("sample");
        Guid result;
        if (sample.Type == Json::Kind::String && !bank) result = editor.RequireWave(sample.Text);
        else {
            const auto number = choice.Whole<std::uint32_t>("sample");
            result = editor.RequireWave(bank.value_or(0), *number);
        }
        choice.Finish();
        return result;
    }
    static std::optional<LoadingMode> mode(Fields& fields) {
        const auto name = fields.Text("mode");
        if (!name) return std::nullopt;
        if (*name == "compressed") return LoadingMode::Compressed;
        if (*name == "decoded") return LoadingMode::Decoded;
        if (*name == "streaming") return LoadingMode::Streaming;
        throw FormatError("Unknown loading mode: " + *name);
    }
    static std::optional<TriggerCondition> trigger(Fields& fields) {
        const auto* value = fields.Find("condition");
        const bool any = fields.Flag("match_any");
        if (!value) return std::nullopt;
        if (value->Type != Json::Kind::Array) throw FormatError("Expected an array: condition");
        TriggerCondition result;
        result.MatchesAny = any;
        for (const auto& item : value->Items) {
            auto entry = fields.Nested(item);
            if (const auto* stopping = entry.Find("stopping")) {
                if (stopping->Type != Json::Kind::Boolean || result.Stopping) throw FormatError("Expected true or false once: stopping");
                result.Stopping = stopping->Boolean;
                entry.Finish();
                continue;
            }
            RangeCondition range;
            range.Parameter = entry.RequireId("parameter");
            const auto minimum = entry.Number("min");
            const auto maximum = entry.Number("max");
            if (!minimum || !maximum) throw FormatError("A condition needs min and max");
            range.Minimum = *minimum;
            range.Maximum = *maximum;
            range.IncludesMaximum = !entry.Flag("exclude_max");
            range.Inverted = entry.Flag("inverted");
            entry.Finish();
            result.Ranges.push_back(range);
        }
        return result;
    }
    static InstrumentChanges instrumentChanges(Fields& fields) {
        InstrumentChanges result;
        result.VolumeDecibels = fields.Number("volume_db");
        result.PitchSemitones = fields.Number("pitch_semitones");
        result.LoopCount = fields.Whole<std::int32_t>("loop_count");
        result.Probability = fields.Number("probability");
        result.MinimumDelayMilliseconds = fields.Number("min_delay_ms");
        result.MaximumDelayMilliseconds = fields.Number("max_delay_ms");
        result.MaximumInstances = fields.Whole<std::uint32_t>("max_instances");
        result.Stealing = fields.Whole<std::uint32_t>("stealing");
        result.SourceOffset = fields.Time("source_offset");
        result.StartOffsetPercent = fields.Number("start_offset_percent");
        result.Trigger = trigger(fields);
        return result;
    }
    static PlaylistChanges playlistChanges(Fields& fields) {
        PlaylistChanges result;
        result.PlayMode = fields.Whole<std::uint32_t>("play_mode");
        result.SelectionMode = fields.Whole<std::uint32_t>("selection_mode");
        return result;
    }
    InstrumentSpec instrumentSpec(Fields& fields) {
        InstrumentSpec result;
        if (const auto* single = fields.Find("wave")) result.Waves.push_back({wave(fields, *single)});
        if (const auto* list = fields.Find("waves")) {
            if (list->Type != Json::Kind::Array || !result.Waves.empty()) throw FormatError("Expected either wave or an array of waves");
            for (const auto& item : list->Items) {
                WaveChoice choice;
                if (item.Type == Json::Kind::Object && std::any_of(item.Members.begin(), item.Members.end(), [](const auto& member) { return member.Name == "wave"; })) {
                    auto entry = fields.Nested(item);
                    choice.Wave = wave(entry, entry.Require("wave"));
                    choice.Weight = entry.Number("weight").value_or(1);
                    entry.Finish();
                } else choice.Wave = wave(fields, item);
                result.Waves.push_back(choice);
            }
        }
        result.Start = fields.Time("start").value_or(0);
        result.Length = fields.Time("length");
        result.Asynchronous = fields.Flag("async");
        result.Parameter = fields.Id("parameter");
        result.Track = fields.Id("track");
        result.NewTrack = fields.Flag("new_track");
        result.Settings = instrumentChanges(fields);
        result.Playlist = playlistChanges(fields);
        result.Transition = fields.Id("transition");
        result.Programmer = fields.Text("programmer");
        if (const auto* nested = fields.Find("nested_event")) result.Event = nestedEvent(fields, *nested);
        if (const auto* order = fields.Find("command")) result.Command = command(fields, *order);
        return result;
    }
    static NestedEvent nestedEvent(Fields& fields, const Json& value) {
        NestedEvent result;
        if (value.Type == Json::Kind::String) {
            result.Event = fields.Identity(value);
            return result;
        }
        auto source = fields.Nested(value);
        result.Event = source.RequireId("event");
        result.SnapshotIntensity = source.Number("snapshot_intensity").value_or(100);
        if (const auto* parameters = source.Find("parameters")) {
            if (parameters->Type != Json::Kind::Array) throw FormatError("Expected an array: parameters");
            for (const auto& item : parameters->Items) {
                auto entry = fields.Nested(item);
                const auto parameter = entry.RequireId("parameter");
                const auto number = entry.Number("value");
                if (!number) throw FormatError("Missing member: value");
                result.Parameters.push_back({parameter, *number});
                entry.Finish();
            }
        }
        source.Finish();
        return result;
    }
    static EventCommand command(Fields& fields, const Json& value) {
        auto source = fields.Nested(value);
        const auto kind = source.Text("kind").value_or("");
        const auto found = std::find(commandNames.begin(), commandNames.end(), kind);
        if (found == commandNames.end()) throw FormatError("Unknown command: " + kind);
        EventCommand result;
        result.Kind = static_cast<CommandKind>(found - commandNames.begin());
        result.Target = source.RequireId("target");
        result.Value = source.Number("value").value_or(0);
        source.Finish();
        return result;
    }
    static SpatializerChanges spatializer(Fields& fields) {
        SpatializerChanges result;
        if (const auto name = fields.Text("attenuation")) {
            const auto found = std::find(attenuationNames.begin(), attenuationNames.end(), *name);
            if (found == attenuationNames.end()) throw FormatError("Unknown attenuation: " + *name);
            result.Attenuation = static_cast<Audio::Rolloff>(found - attenuationNames.begin());
        }
        result.MinimumDistance = fields.Number("min_distance");
        result.MaximumDistance = fields.Number("max_distance");
        return result;
    }
    static TransitionChanges transitionChanges(Fields& fields) {
        TransitionChanges result;
        result.Probability = fields.Number("probability");
        result.Trigger = trigger(fields);
        if (const auto name = fields.Text("quantization")) {
            const auto found = std::find(quantizationNames.begin(), quantizationNames.end(), *name);
            if (found == quantizationNames.end()) throw FormatError("Unknown quantization: " + *name);
            result.Quantization = static_cast<Studio::QuantizationMode>(found - quantizationNames.begin());
        }
        result.QuantizationInterval = fields.Whole<std::uint32_t>("quantization_interval");
        if (fields.Find("relative")) result.Relative = fields.Flag("relative");
        if (fields.Find("inverted")) result.Inverted = fields.Flag("inverted");
        if (const auto order = fields.Whole<std::uint32_t>("order")) result.Order = *order;
        return result;
    }
    static std::vector<TransitionFade> fades(Fields& fields, const char* name) {
        std::vector<TransitionFade> result;
        const auto* list = fields.Find(name);
        if (!list) return result;
        if (list->Type != Json::Kind::Array) throw FormatError(std::string("Expected an array: ") + name);
        for (const auto& item : list->Items) {
            auto entry = fields.Nested(item);
            result.push_back({entry.RequireId("track"), points(entry)});
            entry.Finish();
        }
        return result;
    }
    static std::optional<std::uint64_t> audioKey(Fields& fields) {
        const auto key = fields.Text("key");
        const auto hash = fields.Text("hash");
        if (key.has_value() == hash.has_value()) throw FormatError("Expected either key or hash");
        if (key) return HashAudioKey(*key);
        if (hash->size() != 16 || hash->find_first_not_of("0123456789abcdef") != std::string::npos) throw FormatError("A hash has 16 hexadecimal digits");
        std::uint64_t result = 0;
        for (const char digit : *hash) result = result << 4 | static_cast<std::uint64_t>(digit <= '9' ? digit - '0' : digit - 'a' + 10);
        return result;
    }
    // Transitions, sustain points, nested events, commands, spatializers and
    // audio tables. False: another kind of operation.
    bool applyTimeline(const std::string& kind, Fields& fields, Guid& made) {
        if (kind == "add-transition") {
            TransitionSpec spec;
            spec.Start = fields.Time("start").value_or(0);
            spec.End = fields.Time("end");
            spec.Magnet = fields.Flag("magnet");
            spec.Destination = fields.RequireId("destination");
            spec.Settings = transitionChanges(fields);
            made = editor.AddTransition(fields.RequireId("event"), spec);
        } else if (kind == "set-transition") {
            auto changes = transitionChanges(fields);
            changes.Start = fields.Time("start");
            changes.End = fields.Time("end");
            changes.Destination = fields.Id("destination");
            editor.SetTransition(fields.RequireId("event"), fields.RequireId("transition"), changes);
        } else if (kind == "set-transition-timeline") {
            TransitionTimeline timeline;
            timeline.Length = fields.RequireTime("length");
            timeline.SourceLength = fields.Time("source_length").value_or(0);
            timeline.DestinationLength = fields.Time("destination_length").value_or(0);
            timeline.SourceFades = fades(fields, "source_fades");
            timeline.DestinationFades = fades(fields, "destination_fades");
            editor.SetTransitionTimeline(fields.RequireId("event"), fields.RequireId("transition"), timeline);
        } else if (kind == "remove-transition-timeline") editor.RemoveTransitionTimeline(fields.RequireId("event"), fields.RequireId("transition"));
        else if (kind == "add-sustain-point") editor.AddSustainPoint(fields.RequireId("event"), fields.RequireTime("position"), trigger(fields).value_or(TriggerCondition{}));
        else if (kind == "set-sustain-point") editor.SetSustainPoint(fields.RequireId("event"), fields.RequireTime("position"), fields.Time("new_position"), trigger(fields));
        else if (kind == "remove-sustain-point") editor.RemoveSustainPoint(fields.RequireId("event"), fields.RequireTime("position"));
        else if (kind == "set-nested-event") editor.SetNestedEvent(fields.RequireId("instrument"), nestedEvent(fields, fields.Require("nested_event")));
        else if (kind == "set-command") editor.SetCommand(fields.RequireId("instrument"), command(fields, fields.Require("command")));
        else if (kind == "add-spatializer") editor.AddSpatializer(fields.RequireId("event"), spatializer(fields));
        else if (kind == "set-spatializer") editor.SetSpatializer(fields.RequireId("event"), spatializer(fields));
        else if (kind == "remove-spatializer") editor.RemoveSpatializer(fields.RequireId("event"));
        else if (kind == "set-audio-key") {
            const auto sample = fields.Whole<std::uint32_t>("sample");
            if (!sample) throw FormatError("Missing member: sample");
            editor.SetAudioKey(*audioKey(fields), fields.Whole<std::uint32_t>("bank").value_or(0), *sample);
        } else if (kind == "remove-audio-key") editor.RemoveAudioKey(*audioKey(fields));
        else return false;
        return true;
    }
    static EventChanges eventChanges(Fields& fields) {
        EventChanges result;
        result.MaximumInstances = fields.Whole<std::uint32_t>("max_instances");
        result.Stealing = fields.Whole<std::uint32_t>("stealing");
        result.Priority = fields.Whole<std::uint32_t>("priority");
        result.CooldownSeconds = fields.Number("cooldown_seconds");
        result.DopplerPercent = fields.Number("doppler_percent");
        result.MinimumDistance = fields.Number("min_distance");
        result.MaximumDistance = fields.Number("max_distance");
        return result;
    }
    static ParameterChanges parameterChanges(Fields& fields) {
        ParameterChanges result;
        result.Name = fields.Text("name");
        result.Minimum = fields.Number("min");
        result.Maximum = fields.Number("max");
        result.Default = fields.Number("default");
        result.SeekSpeed = fields.Number("seek_speed");
        result.DescendingSeekSpeed = fields.Number("descending_seek_speed");
        if (const auto* labels = fields.Find("labels")) {
            result.Labels.emplace();
            if (labels->Type != Json::Kind::Array) throw FormatError("Expected an array: labels");
            for (const auto& label : labels->Items) {
                if (label.Type != Json::Kind::String) throw FormatError("Expected a string: labels");
                result.Labels->push_back(label.Text);
            }
        }
        return result;
    }
    static std::vector<AutomationPoint> points(Fields& fields) {
        const auto& list = fields.Require("points");
        if (list.Type != Json::Kind::Array) throw FormatError("Expected an array: points");
        std::vector<AutomationPoint> result;
        for (const auto& item : list.Items) {
            auto entry = fields.Nested(item);
            AutomationPoint point;
            const auto time = entry.Find("position_seconds") ? entry.Time("position") : std::nullopt;
            const auto position = time ? std::optional<float>(static_cast<float>(*time)) : entry.Number("position");
            const auto value = entry.Number("value");
            if (!position || !value) throw FormatError("A point needs a position and a value");
            point.Position = *position;
            point.Value = *value;
            point.Tension = entry.Number("tension").value_or(0);
            const auto type = entry.Whole<std::uint32_t>("interpolation").value_or(0);
            if (type > 3) throw FormatError("Invalid interpolation type");
            point.Type = static_cast<Studio::Interpolation>(type);
            entry.Finish();
            result.push_back(point);
        }
        return result;
    }
    Guid apply(const std::string& kind, Fields& fields) {
        Detail::MixOperations<Fields> mix(editor, fields);
        if (const auto result = mix.Run(kind)) return *result;
        if (kind == "add-wave" || kind == "set-wave") {
            const auto bank = fields.Whole<std::uint32_t>("bank").value_or(0);
            const auto sample = fields.Whole<std::uint32_t>("sample");
            if (!sample) throw FormatError("Missing member: sample");
            if (kind == "add-wave") return editor.AddWave(bank, *sample, mode(fields).value_or(LoadingMode::Compressed));
            editor.SetWave(fields.RequireId("wave"), bank, *sample, mode(fields));
        } else if (kind == "remove-wave") editor.RemoveWave(fields.RequireId("wave"));
        else if (kind == "add-event") {
            EventSpec spec;
            spec.Path = fields.Text("path").value_or("");
            spec.Output = fields.Id("output");
            spec.Looped = fields.Flag("looped");
            spec.Settings = eventChanges(fields);
            spec.Public = !fields.Flag("nested_only");
            if (const auto* panner = fields.Find("spatializer")) {
                auto entry = fields.Nested(*panner);
                spec.Spatializer = spatializer(entry);
                entry.Finish();
            }
            if (const auto* instrument = fields.Find("instrument")) {
                auto entry = fields.Nested(*instrument);
                spec.Instrument = instrumentSpec(entry);
                entry.Finish();
            }
            return editor.AddEvent(spec);
        } else if (kind == "clone-event") return editor.CloneEvent(fields.RequireId("event"), fields.Text("path").value_or(""));
        else if (kind == "remove-event") editor.RemoveEvent(fields.RequireId("event"));
        else if (kind == "clear-timeline") editor.ClearTimeline(fields.RequireId("event"));
        else if (kind == "set-event") {
            const auto event = fields.RequireId("event");
            editor.SetEvent(event, eventChanges(fields));
            if (const auto output = fields.Id("output")) editor.SetEventOutput(event, *output);
        } else if (kind == "set-path") {
            const auto path = fields.Text("path");
            if (!path) throw FormatError("Missing member: path");
            editor.SetPath(fields.RequireId("target"), *path);
        } else if (kind == "remove-path") editor.RemovePath(fields.RequireId("target"));
        else if (kind == "add-instrument") return editor.AddInstrument(fields.RequireId("event"), instrumentSpec(fields));
        else if (kind == "remove-instrument") editor.RemoveInstrument(fields.RequireId("event"), fields.RequireId("instrument"));
        else if (kind == "set-instrument") editor.SetInstrument(fields.RequireId("instrument"), instrumentChanges(fields));
        else if (kind == "set-instrument-wave") {
            const auto instrument = fields.RequireId("instrument");
            editor.SetInstrumentWave(instrument, wave(fields, fields.Require("wave")));
            const auto event = fields.Id("event"); // Given: the region takes the length of the new sound.
            const bool ripple = fields.Flag("ripple");
            if (event) editor.ResizeInstrument(*event, instrument, editor.GetInstrumentLength(instrument), ripple);
            else if (ripple) throw FormatError("Missing member: event");
        } else if (kind == "move-instrument") editor.MoveInstrument(fields.RequireId("event"), fields.RequireId("instrument"), fields.RequireTime("start"));
        else if (kind == "resize-instrument") {
            const auto instrument = fields.RequireId("instrument");
            const auto length = fields.Time("length");
            editor.ResizeInstrument(fields.RequireId("event"), instrument, length ? *length : editor.GetInstrumentLength(instrument), fields.Flag("ripple"));
        } else if (kind == "add-playlist-entry") {
            return editor.AddPlaylistEntry(fields.RequireId("instrument"), {wave(fields, fields.Require("wave")), fields.Number("weight").value_or(1)}, fields.Whole<std::uint32_t>("index"));
        } else if (kind == "remove-playlist-entry" || kind == "set-playlist-entry") {
            const auto place = fields.Whole<std::uint32_t>("index");
            if (!place) throw FormatError("Missing member: index");
            if (kind == "remove-playlist-entry") editor.RemovePlaylistEntry(fields.RequireId("instrument"), *place);
            else {
                const auto weight = fields.Number("weight");
                if (!weight) throw FormatError("Missing member: weight");
                editor.SetPlaylistWeight(fields.RequireId("instrument"), *place, *weight);
            }
        } else if (kind == "set-playlist") editor.SetPlaylist(fields.RequireId("instrument"), playlistChanges(fields));
        else if (kind == "add-marker") return editor.AddMarker(fields.RequireId("event"), fields.Text("name").value_or(""), fields.RequireTime("position"), fields.Time("length").value_or(0));
        else if (kind == "set-marker") editor.SetMarker(fields.RequireId("event"), fields.RequireId("marker"), fields.Text("name"), fields.Time("position"), fields.Time("length"));
        else if (kind == "remove-marker") editor.RemoveMarker(fields.RequireId("event"), fields.RequireId("marker"));
        else if (kind == "add-loop-region") return editor.AddLoopRegion(fields.RequireId("event"), fields.RequireTime("start"), fields.RequireTime("length"));
        else if (kind == "loop-instrument") return editor.AddLoopRegion(fields.RequireId("event"), fields.RequireId("instrument"));
        else if (kind == "set-loop-region") editor.SetLoopRegion(fields.RequireId("event"), fields.RequireId("region"), fields.RequireTime("start"), fields.RequireTime("length"));
        else if (kind == "remove-loop-region") editor.RemoveLoopRegion(fields.RequireId("event"), fields.RequireId("region"));
        else if (kind == "remove-transition") editor.RemoveTransition(fields.RequireId("event"), fields.RequireId("transition"));
        else if (kind == "add-tempo-marker") {
            const auto tempo = fields.Number("bpm");
            if (!tempo) throw FormatError("Missing member: bpm");
            return editor.AddTempoMarker(fields.RequireId("event"), fields.RequireTime("position"), *tempo, fields.Whole<std::uint32_t>("numerator").value_or(4), fields.Whole<std::uint32_t>("denominator").value_or(4));
        } else if (kind == "set-tempo-marker") {
            editor.SetTempoMarker(fields.RequireId("event"), fields.RequireId("marker"), fields.Time("position"), fields.Number("bpm"), fields.Whole<std::uint32_t>("numerator"), fields.Whole<std::uint32_t>("denominator"));
        } else if (kind == "remove-tempo-marker") editor.RemoveTempoMarker(fields.RequireId("event"), fields.RequireId("marker"));
        else if (kind == "set-bus") {
            BusChanges changes;
            changes.VolumeDecibels = fields.Number("volume_db");
            changes.PitchSemitones = fields.Number("pitch_semitones");
            changes.MaximumInstances = fields.Whole<std::int32_t>("max_instances");
            changes.Stealing = fields.Whole<std::int32_t>("stealing");
            changes.Parent = fields.Id("parent");
            editor.SetBus(fields.RequireId("bus"), changes);
        } else if (kind == "add-parameter") return editor.AddParameter(fields.RequireId("event"), parameterChanges(fields));
        else if (kind == "attach-parameter") editor.AttachParameter(fields.RequireId("event"), fields.RequireId("parameter"));
        else if (kind == "remove-parameter") editor.RemoveParameter(fields.RequireId("event"), fields.RequireId("parameter"));
        else if (kind == "set-parameter") editor.SetParameter(fields.RequireId("parameter"), parameterChanges(fields));
        else if (kind == "add-automation") {
            const auto target = fields.RequireId("target");
            return editor.AddAutomation(fields.RequireId("event"), target, mix.Property(target), fields.Id("parameter"), points(fields));
        }
        else if (kind == "set-automation") editor.SetAutomation(fields.RequireId("automation"), points(fields));
        else if (kind == "remove-automation") editor.RemoveAutomation(fields.RequireId("automation"));
        else {
            Guid made{};
            if (!applyTimeline(kind, fields, made)) throw FormatError("Unknown operation");
            return made;
        }
        return {};
    }
    DocumentEditor& editor;
    Names names;
};
}
std::string ExportProject(std::string_view bank, std::string_view strings) {
    const auto project = Studio::ReadProject(std::shared_ptr<const void>{}, bank);
    auto catalog = project.Catalog;
    if (!strings.empty()) catalog = ReadCatalog(ReadContainer(strings).Require("LIST", "PROJ").Require("STDT").Data(strings));
    return Exporter(project, std::move(catalog)).Run();
}
std::string ApplyOperations(DocumentEditor& editor, std::string_view json) {
    std::string result;
    editor.Apply([&] { result = Operations(editor).Run(json); });
    return result;
}
}
