#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "DocumentShape.hpp"
#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <optional>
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

namespace {
void appendU(std::string& out, std::uint64_t value, std::size_t width) {
    for (std::size_t i = 0; i < width; ++i) {
        out.push_back(static_cast<char>((value >> (i * 8)) & 0xFFu));
    }
}

void appendCompact(std::string& out, std::uint32_t value) {
    if (value < 0x8000u) {
        appendU(out, value, 2);
    } else {
        if (value > 0x7FFFFFFFu) throw FormatError("Catalog compact integer overflow");
        appendU(out, (value & 0x7FFFu) | 0x8000u, 2);
        appendU(out, value >> 15, 2);
    }
}

char lowered(char byte) { return byte >= 'A' && byte <= 'Z' ? static_cast<char>(byte + ('a' - 'A')) : byte; }

struct TrieNode {
    std::string Edge;
    std::optional<std::uint32_t> EntryIndex;
    std::vector<std::uint32_t> Children;
};

// Nodes refer to each other by index, so that deep paths cost no recursion.
void insertTrie(std::vector<TrieNode>& nodes, std::string_view path, std::uint32_t entryIndex) {
    std::uint32_t current = 0;
    std::string_view rest = path;
    while (!rest.empty()) {
        auto& children = nodes[current].Children;
        const auto match = std::find_if(children.begin(), children.end(), [&](std::uint32_t child) {
            return lowered(nodes[child].Edge[0]) == lowered(rest[0]);
        });
        if (match == children.end()) {
            const auto leaf = static_cast<std::uint32_t>(nodes.size());
            children.push_back(leaf);
            nodes.push_back({std::string(rest), entryIndex, {}});
            return;
        }
        const auto child = *match;
        const auto& edge = nodes[child].Edge;
        std::size_t common = 0;
        while (common < std::min(rest.size(), edge.size()) && lowered(rest[common]) == lowered(edge[common])) ++common;
        if (common < edge.size()) {
            // The upper part takes the place of the node, which moves below it.
            const auto lower = static_cast<std::uint32_t>(nodes.size());
            auto tail = nodes[child];
            tail.Edge.erase(0, common);
            nodes[child].Edge.resize(common);
            nodes[child].EntryIndex.reset();
            nodes[child].Children.assign(1, lower);
            nodes.push_back(std::move(tail));
        }
        current = child;
        rest.remove_prefix(common);
    }
    if (nodes[current].EntryIndex) throw FormatError("Duplicate catalog path: " + std::string(path));
    nodes[current].EntryIndex = entryIndex;
}

// GUIDs in the order of their fields: three little endian numbers, then bytes.
std::array<std::uint64_t, 2> guidOrder(const Guid& id) {
    std::array<std::uint64_t, 2> result{};
    for (const std::size_t byte : {3u, 2u, 1u, 0u, 5u, 4u, 7u, 6u}) result[0] = result[0] << 8 | id[byte];
    for (std::size_t byte = 8; byte < 16; ++byte) result[1] = result[1] << 8 | id[byte];
    return result;
}
}

bool SamePath(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) { return lowered(x) == lowered(y); });
}

std::string WriteCatalog(const std::vector<CatalogEntry>& source) {
    if (source.size() >= noIndex) throw FormatError("Catalog exceeds maximum entry count");
    auto entries = source;
    // The runtime searches the GUIDs in this order.
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return guidOrder(a.Id) < guidOrder(b.Id); });
    std::vector<std::uint32_t> byPath(entries.size());
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& path = entries[i].Path;
        if (i && entries[i].Id == entries[i - 1].Id) throw FormatError("Duplicate catalog identity of " + path);
        if (path.size() > maxPathLength) throw FormatError("Catalog path exceeds maximum length");
        if (path.find('\0') != std::string::npos) throw FormatError("Catalog path contains NUL byte");
        byPath[i] = static_cast<std::uint32_t>(i);
    }
    std::sort(byPath.begin(), byPath.end(), [&](auto a, auto b) { return entries[a].Path < entries[b].Path; });
    std::vector<TrieNode> trie(1);
    for (const auto entry : byPath) insertTrie(trie, entries[entry].Path, entry);
    // A path that ends where others go on gets a child of its own without a label.
    for (std::size_t i = 0; i < trie.size(); ++i) {
        if (!trie[i].EntryIndex || trie[i].Children.empty()) continue;
        const auto terminal = static_cast<std::uint32_t>(trie.size());
        const auto entry = trie[i].EntryIndex;
        trie[i].EntryIndex.reset();
        trie[i].Children.push_back(terminal);
        trie.push_back({{}, entry, {}});
    }
    for (auto& node : trie) std::sort(node.Children.begin(), node.Children.end(), [&](auto a, auto b) { return trie[a].Edge < trie[b].Edge; });

    // Visit depth first. The children of a node get their numbers together when
    // it is visited, and labels enter the pool in the order of the visits.
    std::string blob;
    std::vector<Node> nodes;
    std::vector<std::uint32_t> parents;
    std::vector<std::uint32_t> leaves(entries.size(), noIndex);
    if (!entries.empty()) {
        nodes.push_back({});
        parents.push_back(noIndex);
        std::vector<std::pair<std::uint32_t, std::uint32_t>> stack{{0u, 0u}}; // Trie node and its number.
        while (!stack.empty()) {
            const auto [current, number] = stack.back();
            stack.pop_back();
            const auto& node = trie[current];
            if (node.Edge.empty()) nodes[number].Key = noIndex;
            else {
                if (blob.size() >= noIndex) throw FormatError("Catalog string blob exceeds 24-bit offset limit");
                nodes[number].Key = static_cast<std::uint32_t>(static_cast<unsigned char>(lowered(node.Edge[0]))) << 24 | static_cast<std::uint32_t>(blob.size());
                blob.append(node.Edge);
                blob.push_back('\0');
            }
            if (node.Children.empty()) {
                nodes[number].Link = *node.EntryIndex;
                leaves[*node.EntryIndex] = number;
                continue;
            }
            const auto first = nodes.size();
            if (node.Children.size() > 255) throw FormatError("Catalog node exceeds 255 direct children");
            if (first + node.Children.size() >= noIndex) throw FormatError("Catalog exceeds maximum node count");
            nodes[number].Link = static_cast<std::uint32_t>(node.Children.size()) << 24 | static_cast<std::uint32_t>(first);
            nodes.resize(first + node.Children.size());
            parents.resize(nodes.size(), number);
            for (std::size_t child = node.Children.size(); child-- > 0;) stack.emplace_back(node.Children[child], static_cast<std::uint32_t>(first + child));
        }
    }

    std::string out;
    appendU(out, 1, 4); // encoding version 1
    appendCompact(out, (static_cast<std::uint32_t>(nodes.size()) << 1) | 1u);
    if (!nodes.empty()) appendU(out, 8, 2);
    for (const auto& node : nodes) {
        appendU(out, node.Key, 4);
        appendU(out, node.Link, 4);
    }
    appendCompact(out, (static_cast<std::uint32_t>(entries.size()) << 1) | 1u);
    if (!entries.empty()) appendU(out, 16, 2);
    for (const auto& entry : entries) {
        out.append(reinterpret_cast<const char*>(entry.Id.data()), entry.Id.size());
    }
    appendCompact(out, static_cast<std::uint32_t>(blob.size()));
    out.append(blob);
    appendCompact(out, static_cast<std::uint32_t>(leaves.size()));
    for (const auto leaf : leaves) appendU(out, leaf, 3);
    appendCompact(out, static_cast<std::uint32_t>(parents.size()));
    for (const auto parent : parents) appendU(out, parent, 3);
    return out;
}

std::string WriteStringsBank(const std::vector<CatalogEntry>& entries, const Guid& bankId, std::uint32_t version) {
    const std::string stdtPayload = WriteCatalog(entries);

    Guid effectiveId = bankId;
    const bool isZero = std::all_of(effectiveId.begin(), effectiveId.end(), [](std::uint8_t b) { return b == 0; });
    if (isZero) {
        const std::uint32_t h1 = Binary::Crc32(stdtPayload);
        const std::uint32_t h2 = Binary::Crc32(std::string_view("OpenFmodStringsBank"));
        const std::uint32_t h3 = h1 ^ 0x9E3779B9u;
        const std::uint32_t h4 = static_cast<std::uint32_t>(entries.size()) ^ h2;
        const std::uint32_t words[4]{h1 ? h1 : 1u, h2, h3, h4};
        for (std::size_t w = 0; w < 4; ++w) {
            for (std::size_t b = 0; b < 4; ++b) {
                effectiveId[w * 4 + b] = static_cast<std::uint8_t>((words[w] >> (b * 8)) & 0xFFu);
            }
        }
    }

    return Detail::EmptyBank(version, effectiveId, stdtPayload, {});
}
}
