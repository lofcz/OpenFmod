#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <cstdint>
#include <unordered_set>
namespace OpenFmod::Bank {
namespace {
constexpr std::uint32_t noIndex = 0xffffff;
constexpr std::size_t maxPathLength = 65536;
struct Node {
    std::uint32_t Key;
    std::uint32_t Link;
};
struct Frame {
    std::size_t NextChild;
    std::size_t EndChild;
    std::size_t PreviousLength;
};
std::vector<std::uint32_t> readIndices(Binary::Reader& reader, std::size_t expected) {
    if (reader.Compact() != expected) throw FormatError("Catalog index count mismatch");
    if (expected > reader.Remaining() / 3) throw FormatError("Truncated catalog indices");
    std::vector<std::uint32_t> result;
    result.reserve(expected);
    for (std::size_t index = 0; index < expected; ++index) {
        result.push_back(static_cast<std::uint32_t>(reader.Unsigned(3)));
    }
    return result;
}
}
std::vector<CatalogEntry> ReadCatalog(std::string_view bytes) {
    Binary::Reader reader(bytes);
    if (reader.Unsigned(4) != 1) throw FormatError("Unsupported catalog encoding");
    std::vector<Node> nodes;
    for (const auto element : reader.Elements(8)) {
        Binary::Reader node(element);
        nodes.push_back({static_cast<std::uint32_t>(node.Unsigned(4)), static_cast<std::uint32_t>(node.Unsigned(4))});
    }
    std::vector<CatalogEntry> entries;
    for (const auto element : reader.Elements(16)) {
        CatalogEntry entry;
        Binary::Reader identity(element);
        entry.Id = ReadGuid(identity);
        entries.push_back(std::move(entry));
    }
    const auto blobSize = reader.Compact();
    const auto blob = reader.Read(blobSize);
    const auto leaves = readIndices(reader, entries.size());
    const auto parents = readIndices(reader, nodes.size());
    reader.Finish();
    if (nodes.empty()) {
        if (!entries.empty() || !blob.empty()) throw FormatError("Missing catalog tree");
        return entries;
    }
    if (parents.front() != noIndex) throw FormatError("Invalid catalog root parent");
    std::vector<std::uint8_t> reached(nodes.size(), 0);
    reached.front() = 1;
    std::unordered_set<std::string_view> uniquePaths;
    std::size_t leafCount = 0;
    std::size_t visitedCount = 0;
    std::string current;
    std::vector<Frame> stack;
    const auto enter = [&](std::size_t index) {
        ++visitedCount;
        const auto& node = nodes[index];
        const std::size_t offset = node.Key & noIndex;
        const std::uint32_t prefix = node.Key >> 24;
        const std::size_t previousLength = current.size();
        if (offset == noIndex) {
            if (prefix) throw FormatError("Invalid empty catalog prefix");
        } else {
            if (!prefix || offset >= blob.size()) throw FormatError("Invalid catalog string offset");
            const auto end = blob.find('\0', offset);
            if (end == std::string_view::npos) throw FormatError("Unterminated catalog string");
            const std::size_t segmentLength = end - offset;
            if (segmentLength > maxPathLength - current.size()) throw FormatError("Catalog path exceeds maximum length");
            current.append(blob.data() + offset, segmentLength);
        }
        const std::size_t first = node.Link & noIndex;
        const std::size_t count = node.Link >> 24;
        if (!count) {
            if (first >= entries.size() || leaves[first] != index) throw FormatError("Invalid catalog leaf");
            entries[first].Path = current;
            if (!uniquePaths.insert(std::string_view(entries[first].Path)).second) throw FormatError("Duplicate catalog path");
            ++leafCount;
            current.resize(previousLength);
            return;
        }
        if (first <= index || first > nodes.size() || count > nodes.size() - first) {
            throw FormatError("Invalid catalog children");
        }
        for (std::size_t child = first; child < first + count; ++child) {
            if (reached[child] || parents[child] != index) throw FormatError("Invalid catalog parent link");
            reached[child] = 1;
        }
        stack.push_back(Frame{first, first + count, previousLength});
    };
    enter(0);
    while (!stack.empty()) {
        if (stack.back().NextChild < stack.back().EndChild) {
            const std::size_t child = stack.back().NextChild++;
            enter(child);
        } else {
            current.resize(stack.back().PreviousLength);
            stack.pop_back();
        }
    }
    if (visitedCount != nodes.size()) throw FormatError("Disconnected catalog node");
    if (leafCount != entries.size()) throw FormatError("Unreferenced catalog entry");
    return entries;
}
}
