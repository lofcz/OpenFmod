#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
namespace OpenFmod::Bank {
namespace {
std::vector<Chunk> readChunks(std::string_view bytes, std::size_t base, unsigned depth) {
    if (depth > 64) throw FormatError("Excessive bank container nesting");
    Binary::Reader reader(bytes);
    std::vector<Chunk> result;
    while (reader.Remaining()) {
        Chunk chunk;
        chunk.Id = std::string(reader.Read(4));
        chunk.Size = static_cast<std::size_t>(reader.Unsigned(4));
        chunk.Offset = base + reader.Position();
        const auto payload = reader.Read(chunk.Size);
        if (chunk.Id == "LIST") {
            Binary::Reader list(payload);
            chunk.Form = std::string(list.Read(4));
            chunk.Children = readChunks(list.Read(list.Remaining()), chunk.Offset + 4, depth + 1);
        }
        if (chunk.Size & 1) reader.Read(1);
        result.push_back(std::move(chunk));
    }
    return result;
}
// Some edited banks grew without their "SND " and RIFF sizes. Return where a
// "SND " chunk ends by the table of the sounds in it, which such banks have right.
std::size_t findSoundEnd(std::string_view bytes, const std::vector<Chunk>& chunks, std::size_t begin, std::size_t end) {
    for (const auto& project : chunks) {
        if (project.Form != "PROJ") continue;
        for (const auto& table : project.Children) {
            if (table.Id != "SNDH" || !table.Size) continue;
            for (const auto element : Binary::Reader(table.Data(bytes)).Elements(8)) {
                Binary::Reader range(element);
                const auto offset = static_cast<std::size_t>(range.Unsigned(4));
                const auto size = static_cast<std::size_t>(range.Unsigned(4));
                if (offset >= begin && offset < end && offset <= bytes.size() && size <= bytes.size() - offset) {
                    end = std::max(end, offset + size);
                }
            }
        }
    }
    return end;
}
}
const Chunk& Chunk::Require(std::string_view id, std::string_view form) const {
    const Chunk* found = nullptr;
    for (const auto& child : Children) {
        if (child.Id != id || child.Form != form) continue;
        if (found) throw FormatError("Duplicate bank chunk: " + std::string(id) + std::string(form));
        found = &child;
    }
    if (!found) throw FormatError("Missing bank chunk: " + std::string(id) + std::string(form));
    return *found;
}
std::string_view Chunk::Data(std::string_view bytes) const {
    if (Offset > bytes.size() || Size > bytes.size() - Offset) throw FormatError("Bank chunk outside source bytes");
    return bytes.substr(Offset, Size);
}
void Chunk::ValidateCount(std::string_view bytes) const {
    if (Id != "LIST") throw FormatError("Expected counted bank list");
    if (Children.empty()) return;
    Binary::Reader count(Require("LCNT").Data(bytes));
    const auto expected = count.Unsigned(4);
    count.Finish();
    if (expected != Children.size() - 1) throw FormatError("Bank list count mismatch");
}
Chunk ReadCollection(std::string_view bytes) {
    auto chunks = readChunks(bytes, 0, 0);
    if (chunks.size() != 1) throw FormatError("Expected one bank collection");
    chunks.front().ValidateCount(bytes);
    return std::move(chunks.front());
}
Chunk ReadContainer(std::string_view bytes) {
    Binary::Reader reader(bytes);
    Chunk result;
    result.Id = std::string(reader.Read(4));
    if (result.Id != "RIFF") throw FormatError("Expected a little endian RIFF bank");
    result.Size = static_cast<std::size_t>(reader.Unsigned(4));
    result.Offset = reader.Position();
    if (result.Size > reader.Remaining()) throw FormatError("RIFF bank length does not match its header");
    auto end = result.Offset + result.Size;
    result.Form = std::string(reader.Read(4));
    if (result.Form != "FEV ") throw FormatError("Expected an FEV bank");
    for (auto position = reader.Position(); position < end;) {
        Binary::Reader header(bytes.substr(position, end - position));
        const bool isSound = header.Read(4) == "SND ";
        const auto size = static_cast<std::size_t>(header.Unsigned(4));
        const auto begin = position + 8;
        if (isSound) {
            const auto soundEnd = findSoundEnd(bytes, result.Children, begin, size > bytes.size() - begin ? bytes.size() : begin + size);
            if (soundEnd - begin > size) {
                result.Children.push_back({"SND ", {}, begin, soundEnd - begin, {}});
                position = std::min(soundEnd + (soundEnd - begin & 1), bytes.size());
                end = std::max(end, position);
                continue;
            }
        }
        auto chunk = readChunks(bytes.substr(position, std::min(end - position, size + 8 + (size & 1))), position, 0);
        result.Children.push_back(std::move(chunk.front()));
        position = begin + size + (size & 1);
    }
    if (end != bytes.size()) throw FormatError("RIFF bank length does not match its header");
    result.Size = end - result.Offset;
    return result;
}
}
