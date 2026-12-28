#include "OpenFmod/Bank/Document.hpp"
#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "DocumentRecord.hpp"
#include <algorithm>
#include <iterator>
#include <limits>
namespace OpenFmod::Bank {
namespace {
constexpr std::size_t soundAlignment = 32;
Document::Node convert(std::string_view bytes, const Chunk& chunk) {
    Document::Node result;
    result.Id = chunk.Id;
    result.Form = chunk.Form;
    if (chunk.Id == "LIST") {
        result.Children.reserve(chunk.Children.size());
        for (const auto& child : chunk.Children) result.Children.push_back(convert(bytes, child));
    } else result.Data = chunk.Data(bytes);
    if (chunk.Size & 1) result.Padding = bytes[chunk.Offset + chunk.Size];
    return result;
}
template<class TNode>
TNode* find(TNode& node, std::string_view id, std::string_view form) {
    const auto found = std::find_if(node.Children.begin(), node.Children.end(), [&](const auto& child) { return child.Id == id && child.Form == form; });
    return found == node.Children.end() ? nullptr : &*found;
}
template<class TNode>
TNode& require(TNode& node, std::string_view id, std::string_view form) {
    auto* found = find(node, id, form);
    if (!found) throw FormatError("Missing bank chunk: " + std::string(id) + std::string(form));
    return *found;
}
void patch(std::string& bytes, std::size_t position, std::size_t value) {
    if (value > std::numeric_limits<std::uint32_t>::max()) throw FormatError("Bank exceeds the 4 GiB RIFF limit");
    std::string field;
    Detail::Append(field, value, 4);
    bytes.replace(position, 4, field);
}
// Where the offsets of the sound banks stand within SNDH.
std::vector<std::size_t> soundEntries(std::string_view header) {
    std::vector<std::size_t> result;
    if (header.empty()) return result;
    Binary::Reader reader(header);
    for (const auto entry : reader.Elements(8)) result.push_back(static_cast<std::size_t>(entry.data() - header.data()));
    reader.Finish();
    return result;
}
// A sound bank that SNDH names: where its offset is written and what it was.
struct SoundEntry {
    std::size_t Field{};
    std::size_t Offset{};
};
struct Writer {
    std::string Bytes;
    std::size_t SoundHeader{};
    void Write(const Document::Node& node) {
        const auto start = Bytes.size();
        Bytes += node.Id;
        Bytes.append(4, '\0');
        if (node.IsList()) {
            Bytes += node.Form;
            for (const auto& child : node.Children) Write(child);
        } else {
            if (node.Id == "SNDH") SoundHeader = Bytes.size();
            Bytes += node.Data;
        }
        finish(node, start);
    }
    // Sounds keep their distance to a 32-byte boundary. Returns how far they moved.
    std::ptrdiff_t WriteSounds(const Document::Node& node, std::size_t origin, std::size_t first) {
        const auto start = Bytes.size();
        Bytes += node.Id;
        Bytes.append(4, '\0');
        const auto position = Bytes.size();
        auto lead = std::string(node.Data.substr(0, first - origin));
        if (position != origin) {
            const auto padding = [&](std::size_t from) { return (first % soundAlignment + soundAlignment - from % soundAlignment) % soundAlignment; };
            // Plain padding is laid out anew; anything else stays and is only pushed along.
            if (lead.size() < soundAlignment && lead.find_first_not_of('\0') == std::string::npos) lead.assign(padding(position), '\0');
            else lead.insert(0, padding(position + lead.size()), '\0');
        }
        Bytes += lead;
        const auto moved = static_cast<std::ptrdiff_t>(Bytes.size()) - static_cast<std::ptrdiff_t>(first);
        Bytes += node.Data.substr(first - origin);
        finish(node, start);
        return moved;
    }
private:
    void finish(const Document::Node& node, std::size_t start) {
        const auto size = Bytes.size() - start - 8;
        patch(Bytes, start + 4, size);
        if (size & 1) Bytes += node.Padding;
    }
};
}
Document::Node* Document::Node::Find(std::string_view id, std::string_view form) { return find(*this, id, form); }
const Document::Node* Document::Node::Find(std::string_view id, std::string_view form) const { return find(*this, id, form); }
Document::Node& Document::Node::Require(std::string_view id, std::string_view form) { return require(*this, id, form); }
const Document::Node& Document::Node::Require(std::string_view id, std::string_view form) const { return require(*this, id, form); }
Document::Document(std::string bytes) : source(std::make_shared<const std::string>(std::move(bytes))) {
    const auto container = ReadContainer(*source);
    chunks.reserve(container.Children.size());
    for (const auto& child : container.Children) {
        chunks.push_back(convert(*source, child));
        if (child.Id == "SND ") sounds.emplace_back(chunks.back().Data.data(), child.Offset);
    }
}
std::string_view Document::GetSource() const { return *source; }
std::vector<Document::Node>& Document::GetChunks() { return chunks; }
const std::vector<Document::Node>& Document::GetChunks() const { return chunks; }
const Document::Node& Document::GetProject() const {
    const auto found = std::find_if(chunks.begin(), chunks.end(), [](const auto& node) { return node.IsList() && node.Form == "PROJ"; });
    if (found == chunks.end()) throw FormatError("Missing bank chunk: LISTPROJ");
    return *found;
}
Document::Node& Document::GetProject() { return const_cast<Node&>(static_cast<const Document&>(*this).GetProject()); }
std::uint32_t Document::GetVersion() const {
    const auto found = std::find_if(chunks.begin(), chunks.end(), [](const auto& node) { return node.Id == "FMT "; });
    if (found == chunks.end()) throw FormatError("Missing bank chunk: FMT ");
    return static_cast<std::uint32_t>(Binary::Reader(found->Data).Unsigned(4));
}
std::string_view Document::Store(std::string bytes) {
    storage.push_back(std::make_shared<const std::string>(std::move(bytes)));
    return *storage.back();
}
Document::Node Document::MakeLeaf(std::string id, std::string payload) {
    if (id.size() != 4 || id == "LIST") throw FormatError("Invalid bank chunk identifier");
    Node result;
    result.Id = std::move(id);
    result.Data = Store(std::move(payload));
    return result;
}
Document::Node Document::MakeList(std::string form, std::vector<Node> children) {
    if (form.size() != 4) throw FormatError("Invalid bank list form");
    Node result;
    result.Id = "LIST";
    result.Form = std::move(form);
    result.Children = std::move(children);
    return result;
}
void Document::Recount(Node& list) {
    if (!list.IsList()) throw FormatError("Expected counted bank list");
    auto& entries = list.Children;
    const auto count = std::find_if(entries.begin(), entries.end(), [](const auto& node) { return node.Id == "LCNT"; });
    const auto size = entries.size() - (count != entries.end());
    if (!size) {
        entries.clear();
        return;
    }
    std::string value;
    Detail::Append(value, size, 4);
    if (count == entries.end()) entries.insert(entries.begin(), MakeLeaf("LCNT", std::move(value)));
    else if (count->Data != value) count->Data = Store(std::move(value));
}
void Document::Insert(Node& list, std::size_t index, Node node) {
    if (!list.IsList() || index > list.Children.size()) throw FormatError("Bank list position out of range");
    list.Children.insert(list.Children.begin() + static_cast<std::ptrdiff_t>(index), std::move(node));
    Recount(list);
}
void Document::Erase(Node& list, std::size_t index) {
    if (index >= list.Children.size() || list.Children[index].Id == "LCNT") throw FormatError("Bank list position out of range");
    list.Children.erase(list.Children.begin() + static_cast<std::ptrdiff_t>(index));
    Recount(list);
}
std::string Document::Serialize() const {
    std::vector<SoundEntry> entries;
    if (!sounds.empty()) if (const auto* header = GetProject().Find("SNDH")) for (const auto field : soundEntries(header->Data)) {
        entries.push_back({field, static_cast<std::size_t>(Binary::Reader(header->Data.substr(field)).Unsigned(4))});
    }
    Writer writer;
    writer.Bytes.reserve(source->size() + source->size() / 16);
    writer.Bytes = "RIFF";
    writer.Bytes.append(4, '\0');
    writer.Bytes += "FEV ";
    std::vector<std::pair<std::size_t, std::size_t>> moved;
    for (const auto& chunk : chunks) {
        const auto origin = std::find_if(sounds.begin(), sounds.end(), [&](const auto& sound) { return chunk.Id == "SND " && sound.first == chunk.Data.data(); });
        std::vector<SoundEntry> inside;
        if (origin != sounds.end()) std::copy_if(entries.begin(), entries.end(), std::back_inserter(inside), [&](const auto& entry) {
            return entry.Offset >= origin->second && entry.Offset - origin->second <= chunk.Data.size();
        });
        if (inside.empty()) {
            writer.Write(chunk);
            continue;
        }
        const auto first = std::min_element(inside.begin(), inside.end(), [](const auto& a, const auto& b) { return a.Offset < b.Offset; })->Offset;
        const auto shift = writer.WriteSounds(chunk, origin->second, first);
        for (const auto& entry : inside) moved.emplace_back(entry.Field, static_cast<std::size_t>(static_cast<std::ptrdiff_t>(entry.Offset) + shift));
    }
    if (moved.size() != entries.size()) throw FormatError("Sound bank outside its chunk");
    for (const auto& [field, offset] : moved) patch(writer.Bytes, writer.SoundHeader + field, offset);
    patch(writer.Bytes, 4, writer.Bytes.size() - 8);
    return std::move(writer.Bytes);
}
}
