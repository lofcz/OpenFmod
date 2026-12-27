#include "OpenFmod/Bank/Catalog.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include "Data/Writer.hpp"
#include <stdexcept>
#include <string>
namespace {
std::string catalog() {
    std::string bytes;
    TestData::Append(bytes, 1, 4);
    TestData::Append(bytes, 5, 2);
    TestData::Append(bytes, 8, 2);
    TestData::Append(bytes, 0xffffff, 4);
    TestData::Append(bytes, 0x1000001, 4);
    TestData::Append(bytes, 0x65000000, 4);
    TestData::Append(bytes, 0, 4);
    TestData::Append(bytes, 3, 2);
    TestData::Append(bytes, 16, 2);
    bytes.append(16, '\x12');
    const std::string path = "event:/synthetic/test";
    TestData::Append(bytes, static_cast<std::uint32_t>(path.size() + 1), 2);
    bytes += path;
    bytes += '\0';
    TestData::Append(bytes, 1, 2);
    TestData::Append(bytes, 1, 3);
    TestData::Append(bytes, 2, 2);
    TestData::Append(bytes, 0xffffff, 3);
    TestData::Append(bytes, 0, 3);
    return bytes;
}
}
void CheckCatalog() {
    auto bytes = catalog();
    const auto entries = OpenFmod::Bank::ReadCatalog(bytes);
    if (entries.size() != 1 || entries[0].Path != "event:/synthetic/test" || entries[0].Id[15] != 0x12) {
        throw std::runtime_error("Catalog path or identity mismatch");
    }
    bytes.back() = '\x01';
    bool rejected = false;
    try { OpenFmod::Bank::ReadCatalog(bytes); }
    catch (const OpenFmod::FormatError&) { rejected = true; }
    if (!rejected) throw std::runtime_error("Invalid catalog parent accepted");
    bytes = catalog();
    for (std::size_t length = 0; length < bytes.size(); ++length) {
        rejected = false;
        try { OpenFmod::Bank::ReadCatalog(std::string_view(bytes).substr(0, length)); }
        catch (const OpenFmod::FormatError&) { rejected = true; }
        if (!rejected) throw std::runtime_error("Truncated catalog accepted");
    }
    std::string compact;
    TestData::Append(compact, 0x8001, 2);
    TestData::Append(compact, 2, 2);
    OpenFmod::Binary::Reader reader(compact);
    if (reader.Compact() != 65537) throw std::runtime_error("Extended integer mismatch");
    reader.Finish();

    // Multi-branch tree and iterative DFS path length bounds.
    const auto appendCompact = [](std::string& out, std::uint32_t value) {
        if (value < 0x8000) {
            TestData::Append(out, value, 2);
        } else {
            TestData::Append(out, (value & 0x7fffu) | 0x8000u, 2);
            TestData::Append(out, value >> 15, 2);
        }
    };
    {
        std::string branched;
        TestData::Append(branched, 1, 4);
        appendCompact(branched, (5u << 1) | 1u);
        TestData::Append(branched, 8, 2);
        // Node 0: root -> children [1, 3)
        TestData::Append(branched, 0xffffffu, 4);
        TestData::Append(branched, 0x02000001u, 4);
        // Node 1: "event:/" (offset 0, prefix 'e') -> children [3, 5)
        TestData::Append(branched, (static_cast<std::uint32_t>('e') << 24) | 0u, 4);
        TestData::Append(branched, 0x02000003u, 4);
        // Node 2: "bus:/master" (offset 8, prefix 'b') -> leaf 2
        TestData::Append(branched, (static_cast<std::uint32_t>('b') << 24) | 8u, 4);
        TestData::Append(branched, 2u, 4);
        // Node 3: "a" (offset 20, prefix 'a') -> leaf 0
        TestData::Append(branched, (static_cast<std::uint32_t>('a') << 24) | 20u, 4);
        TestData::Append(branched, 0u, 4);
        // Node 4: "b" (offset 22, prefix 'b') -> leaf 1
        TestData::Append(branched, (static_cast<std::uint32_t>('b') << 24) | 22u, 4);
        TestData::Append(branched, 1u, 4);
        // 3 GUIDs
        appendCompact(branched, (3u << 1) | 1u);
        TestData::Append(branched, 16, 2);
        for (unsigned char id = 1; id <= 3; ++id) branched.append(16, static_cast<char>(id));
        const std::string blob = std::string("event:/\0bus:/master\0a\0b\0", 24);
        appendCompact(branched, static_cast<std::uint32_t>(blob.size()));
        branched += blob;
        // Leaves: [3, 4, 2]
        appendCompact(branched, 3);
        TestData::Append(branched, 3, 3);
        TestData::Append(branched, 4, 3);
        TestData::Append(branched, 2, 3);
        // Parents: [noIndex, 0, 0, 1, 1]
        appendCompact(branched, 5);
        TestData::Append(branched, 0xffffffu, 3);
        TestData::Append(branched, 0, 3);
        TestData::Append(branched, 0, 3);
        TestData::Append(branched, 1, 3);
        TestData::Append(branched, 1, 3);
        const auto parsed = OpenFmod::Bank::ReadCatalog(branched);
        if (parsed.size() != 3 || parsed[0].Path != "event:/a" || parsed[1].Path != "event:/b"
            || parsed[2].Path != "bus:/master") {
            throw std::runtime_error("Branched catalog DFS path reconstruction mismatch");
        }
    }
    const auto makeChainCatalog = [&](std::uint32_t segments, std::size_t segmentLength) {
        std::string chain;
        const std::uint32_t nodeCount = segments + 1;
        TestData::Append(chain, 1, 4);
        appendCompact(chain, (nodeCount << 1) | 1u);
        TestData::Append(chain, 8, 2);
        // Root node 0: empty key -> child 1
        TestData::Append(chain, 0xffffffu, 4);
        TestData::Append(chain, 0x01000001u, 4);
        for (std::uint32_t index = 1; index < nodeCount; ++index) {
            TestData::Append(chain, (static_cast<std::uint32_t>('a') << 24) | 0u, 4);
            if (index + 1 < nodeCount) TestData::Append(chain, 0x01000000u | (index + 1), 4);
            else TestData::Append(chain, 0u, 4);
        }
        appendCompact(chain, (1u << 1) | 1u);
        TestData::Append(chain, 16, 2);
        chain.append(16, '\x55');
        appendCompact(chain, static_cast<std::uint32_t>(segmentLength + 1));
        chain.append(segmentLength, 'a');
        chain.push_back('\0');
        appendCompact(chain, 1);
        TestData::Append(chain, nodeCount - 1, 3);
        appendCompact(chain, nodeCount);
        TestData::Append(chain, 0xffffffu, 3);
        for (std::uint32_t index = 1; index < nodeCount; ++index) TestData::Append(chain, index - 1, 3);
        return chain;
    };
    const auto maxAllowed = OpenFmod::Bank::ReadCatalog(makeChainCatalog(16, 4096));
    if (maxAllowed.size() != 1 || maxAllowed[0].Path.size() != 65536) {
        throw std::runtime_error("Catalog failed at exact maximum allowed path length");
    }
    bool oversizeRejected = false;
    try { OpenFmod::Bank::ReadCatalog(makeChainCatalog(17, 4096)); }
    catch (const OpenFmod::FormatError&) { oversizeRejected = true; }
    if (!oversizeRejected) throw std::runtime_error("Oversized catalog path chain accepted");
}
