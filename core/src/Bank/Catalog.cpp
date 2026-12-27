#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Binary/Checksum.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <queue>
#include <unordered_map>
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

std::string makeRiffChunk(std::string_view id, std::string_view payload) {
    if (payload.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("RIFF chunk exceeds 4 GiB limit");
    }
    std::string out;
    out.reserve(8 + payload.size() + 1);
    out.append(id.data(), 4);
    appendU(out, payload.size(), 4);
    out.append(payload.data(), payload.size());
    if (payload.size() & 1u) out.push_back('\0');
    return out;
}

struct TrieNode {
    std::string Edge;
    std::optional<std::uint32_t> EntryIndex;
    std::vector<std::unique_ptr<TrieNode>> Children;

    TrieNode() = default;
    TrieNode(const TrieNode&) = delete;
    TrieNode& operator=(const TrieNode&) = delete;
    TrieNode(TrieNode&&) = default;
    TrieNode& operator=(TrieNode&&) = default;

    ~TrieNode() {
        std::vector<std::unique_ptr<TrieNode>> stack;
        stack.swap(Children);
        while (!stack.empty()) {
            std::unique_ptr<TrieNode> node = std::move(stack.back());
            stack.pop_back();
            if (!node) continue;
            for (auto& child : node->Children) {
                if (child) stack.push_back(std::move(child));
            }
            node->Children.clear();
        }
    }
};

void insertTrie(TrieNode& root, std::string_view path, std::uint32_t entryIndex) {
    TrieNode* node = &root;
    std::string_view rem = path;
    while (true) {
        if (rem.empty()) {
            if (node->EntryIndex) throw FormatError("Duplicate catalog path: " + std::string(path));
            node->EntryIndex = entryIndex;
            return;
        }
        TrieNode* match = nullptr;
        for (auto& child : node->Children) {
            if (!child->Edge.empty() && child->Edge[0] == rem[0]) {
                match = child.get();
                break;
            }
        }
        if (!match) {
            auto leaf = std::make_unique<TrieNode>();
            leaf->Edge = std::string(rem);
            leaf->EntryIndex = entryIndex;
            node->Children.push_back(std::move(leaf));
            return;
        }
        std::size_t lcp = 0;
        const std::size_t maxLcp = std::min(rem.size(), match->Edge.size());
        while (lcp < maxLcp && rem[lcp] == match->Edge[lcp]) ++lcp;
        if (lcp == match->Edge.size()) {
            node = match;
            rem = rem.substr(lcp);
            continue;
        }
        // Split `match` at `lcp`.
        auto split = std::make_unique<TrieNode>();
        split->Edge = match->Edge.substr(0, lcp);
        std::unique_ptr<TrieNode> movedChild;
        for (auto& slot : node->Children) {
            if (slot.get() == match) {
                movedChild = std::move(slot);
                movedChild->Edge = movedChild->Edge.substr(lcp);
                slot = std::move(split);
                match = slot.get();
                break;
            }
        }
        match->Children.push_back(std::move(movedChild));
        if (lcp == rem.size()) {
            match->EntryIndex = entryIndex;
        } else {
            auto leaf = std::make_unique<TrieNode>();
            leaf->Edge = std::string(rem.substr(lcp));
            leaf->EntryIndex = entryIndex;
            match->Children.push_back(std::move(leaf));
        }
        return;
    }
}

void normalizeTrie(TrieNode& root) {
    std::vector<TrieNode*> worklist;
    worklist.push_back(&root);
    while (!worklist.empty()) {
        TrieNode* node = worklist.back();
        worklist.pop_back();
        if (node->EntryIndex && !node->Children.empty()) {
            auto terminal = std::make_unique<TrieNode>();
            terminal->EntryIndex = node->EntryIndex;
            node->EntryIndex.reset();
            node->Children.push_back(std::move(terminal));
        }
        std::sort(node->Children.begin(), node->Children.end(), [](const auto& a, const auto& b) {
            const unsigned int ka = a->Edge.empty() ? 0u : static_cast<unsigned int>(static_cast<unsigned char>(a->Edge[0]));
            const unsigned int kb = b->Edge.empty() ? 0u : static_cast<unsigned int>(static_cast<unsigned char>(b->Edge[0]));
            return ka < kb;
        });
        for (auto& child : node->Children) {
            worklist.push_back(child.get());
        }
    }
}
}

std::string WriteCatalog(const std::vector<CatalogEntry>& entries) {
    if (entries.empty()) {
        std::string out;
        appendU(out, 1, 4); // encoding version
        appendCompact(out, 1); // 0 nodes (fixed-size bit set, count=0)
        appendCompact(out, 1); // 0 guids
        appendCompact(out, 0); // 0 blob bytes
        appendCompact(out, 0); // 0 leaves
        appendCompact(out, 0); // 0 parents
        return out;
    }
    if (entries.size() >= noIndex) throw FormatError("Catalog exceeds maximum entry count");

    TrieNode root;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const auto& path = entries[i].Path;
        if (path.size() > maxPathLength) throw FormatError("Catalog path exceeds maximum length");
        if (path.find('\0') != std::string::npos) throw FormatError("Catalog path contains NUL byte");
        insertTrie(root, path, static_cast<std::uint32_t>(i));
    }
    normalizeTrie(root);

    // Flatten trie in BFS order so each parent's children are contiguous and strictly after parent.
    std::vector<const TrieNode*> ordered;
    std::vector<std::uint32_t> parents;
    std::vector<std::uint32_t> firstChild;
    std::vector<std::uint32_t> childCount;

    ordered.push_back(&root);
    parents.push_back(noIndex);
    firstChild.push_back(0);
    childCount.push_back(0);

    std::size_t cursor = 0;
    while (cursor < ordered.size()) {
        const TrieNode* cur = ordered[cursor];
        if (!cur->Children.empty()) {
            if (cur->Children.size() > 255) throw FormatError("Catalog node exceeds 255 direct children");
            const std::size_t first = ordered.size();
            if (first + cur->Children.size() >= noIndex) throw FormatError("Catalog exceeds maximum node count");
            firstChild[cursor] = static_cast<std::uint32_t>(first);
            childCount[cursor] = static_cast<std::uint32_t>(cur->Children.size());
            for (const auto& child : cur->Children) {
                ordered.push_back(child.get());
                parents.push_back(static_cast<std::uint32_t>(cursor));
                firstChild.push_back(0);
                childCount.push_back(0);
            }
        }
        ++cursor;
    }

    std::string blob;
    std::unordered_map<std::string, std::uint32_t> blobOffsets;
    std::vector<Node> nodes(ordered.size());
    std::vector<std::uint32_t> leaves(entries.size(), noIndex);

    for (std::size_t i = 0; i < ordered.size(); ++i) {
        const TrieNode* cur = ordered[i];
        if (cur->Edge.empty()) {
            nodes[i].Key = noIndex;
        } else {
            std::uint32_t offset = 0;
            const auto found = blobOffsets.find(cur->Edge);
            if (found != blobOffsets.end()) {
                offset = found->second;
            } else {
                if (blob.size() >= noIndex) throw FormatError("Catalog string blob exceeds 24-bit offset limit");
                offset = static_cast<std::uint32_t>(blob.size());
                blobOffsets.emplace(cur->Edge, offset);
                blob.append(cur->Edge);
                blob.push_back('\0');
            }
            const auto prefix = static_cast<std::uint32_t>(static_cast<unsigned char>(cur->Edge[0]));
            nodes[i].Key = (prefix << 24) | offset;
        }

        if (childCount[i] > 0) {
            nodes[i].Link = (childCount[i] << 24) | firstChild[i];
        } else {
            if (!cur->EntryIndex) throw FormatError("Internal error: catalog leaf missing entry index");
            nodes[i].Link = *cur->EntryIndex;
            leaves[*cur->EntryIndex] = static_cast<std::uint32_t>(i);
        }
    }

    std::string out;
    appendU(out, 1, 4); // encoding version 1
    appendCompact(out, (static_cast<std::uint32_t>(nodes.size()) << 1) | 1u);
    appendU(out, 8, 2);
    for (const auto& node : nodes) {
        appendU(out, node.Key, 4);
        appendU(out, node.Link, 4);
    }
    appendCompact(out, (static_cast<std::uint32_t>(entries.size()) << 1) | 1u);
    appendU(out, 16, 2);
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
    const bool validVersion = version == 134 || version == 135 || (version >= 139 && version <= 143);
    if (!validVersion) {
        throw FormatError("Unsupported strings bank format version: " + std::to_string(version));
    }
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

    std::string fmtPayload;
    appendU(fmtPayload, version, 4);
    appendU(fmtPayload, version, 4);
    const std::string fmtChunk = makeRiffChunk("FMT ", fmtPayload);

    std::string bnkiPayload(reinterpret_cast<const char*>(effectiveId.data()), effectiveId.size());
    bnkiPayload.append(16, '\0');
    const std::string bnkiChunk = makeRiffChunk("BNKI", bnkiPayload);

    const std::string wavsChunk = makeRiffChunk("LIST", "WAVS");
    const std::string sndhChunk = makeRiffChunk("SNDH", "");
    const std::string stdtChunk = makeRiffChunk("STDT", stdtPayload);

    const std::string projChunk = makeRiffChunk("LIST", "PROJ" + bnkiChunk + wavsChunk + sndhChunk + stdtChunk);
    const std::string body = "FEV " + fmtChunk + projChunk;
    if (body.size() > std::numeric_limits<std::uint32_t>::max()) {
        throw FormatError("Strings bank exceeds 4 GiB RIFF limit");
    }

    std::string bank;
    bank.reserve(8 + body.size());
    bank.append("RIFF", 4);
    appendU(bank, body.size(), 4);
    bank.append(body);
    return bank;
}
}
