#include "OpenFmod/Sound/Vorbis/LowRate.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
namespace OpenFmod::Sound::Vorbis {
namespace {
// The bit layout is that of the Vorbis I specification, section 4.2.4.
class BitReader {
public:
    explicit BitReader(const std::vector<unsigned char>& bytes) : bytes(bytes) {}
    std::uint32_t Read(unsigned count) {
        std::uint32_t result = 0;
        for (unsigned bit = 0; bit < count; ++bit, ++Position) {
            if (Position / 8 >= bytes.size()) throw FormatError("Truncated Vorbis setup");
            result |= static_cast<std::uint32_t>((bytes[Position / 8] >> (Position % 8)) & 1) << bit;
        }
        return result;
    }
    std::size_t Position{};
private:
    const std::vector<unsigned char>& bytes;
};
class BitWriter {
public:
    void Write(std::uint32_t value, unsigned count) {
        for (unsigned bit = 0; bit < count; ++bit, ++position) {
            if (position % 8 == 0) Bytes.push_back(0);
            if ((value >> bit) & 1) Bytes.back() = static_cast<unsigned char>(Bytes.back() | (1u << (position % 8)));
        }
    }
    void Copy(const std::vector<unsigned char>& source, std::size_t begin, std::size_t end) {
        BitReader reader(source);
        for (reader.Position = begin; reader.Position < end;) Write(reader.Read(1), 1);
    }
    std::vector<unsigned char> Bytes;
private:
    std::size_t position{};
};
unsigned bitLength(std::uint32_t value) {
    unsigned result = 0;
    for (; value; value >>= 1) ++result;
    return result;
}
std::uint32_t latticeSize(std::uint32_t entries, std::uint32_t dimensions) {
    const auto fits = [&](std::uint64_t base) {
        std::uint64_t product = 1;
        for (std::uint32_t index = 0; index < dimensions; ++index) if ((product *= base) > entries) return false;
        return true;
    };
    std::uint32_t result = 0;
    while (result < entries && fits(result + 1)) ++result;
    return result;
}
void skipCodebook(BitReader& reader) {
    if (reader.Read(24) != 0x564342) throw FormatError("Invalid Vorbis codebook");
    const auto dimensions = reader.Read(16);
    const auto entries = reader.Read(24);
    if (reader.Read(1)) {
        reader.Read(5);
        for (std::uint32_t entry = 0; entry < entries;) entry += reader.Read(bitLength(entries - entry));
    } else {
        const auto sparse = reader.Read(1);
        for (std::uint32_t entry = 0; entry < entries; ++entry) if (!sparse || reader.Read(1)) reader.Read(5);
    }
    const auto lookup = reader.Read(4);
    if (!lookup) return;
    if (lookup > 2 || !dimensions) throw FormatError("Invalid Vorbis codebook lookup");
    reader.Position += 64;
    const auto width = reader.Read(4) + 1;
    reader.Read(1);
    const auto values = lookup == 1 ? latticeSize(entries, dimensions) : std::uint64_t{entries} * dimensions;
    reader.Position += static_cast<std::size_t>(values * width);
}
struct Section {
    std::size_t Begin{};
    std::size_t End{};
};
struct Residue {
    Section Header; // Type and first sample.
    std::uint32_t End{};
    Section Shape; // Partition size and count.
    std::uint32_t GroupBook{};
    Section Cascades;
    std::vector<std::uint32_t> Books;
};
struct Setup {
    std::vector<Section> Books;
    Section Times;
    std::vector<Section> Floors;
    std::vector<std::uint32_t> FloorBooks; // Used up to and including each floor.
    std::vector<Residue> Residues;
    Section Mappings;
    std::vector<std::uint32_t> LongResidue; // Per residue, whether a long block uses it.
    Section Modes;
};
Setup readSetup(const std::vector<unsigned char>& bytes, unsigned channels) {
    BitReader reader(bytes);
    Setup result;
    if (reader.Read(8) != 5) throw FormatError("Invalid Vorbis setup");
    reader.Position += 48;
    const auto measure = [&](auto&& read) {
        Section section{reader.Position, 0};
        read();
        section.End = reader.Position;
        return section;
    };
    for (auto count = reader.Read(8) + 1; count; --count) result.Books.push_back(measure([&] { skipCodebook(reader); }));
    result.Times = measure([&] { for (auto count = reader.Read(6) + 1; count; --count) reader.Read(16); });
    std::uint32_t books = 0;
    for (auto count = reader.Read(6) + 1; count; --count) {
        result.Floors.push_back(measure([&] {
            if (reader.Read(16) != 1) throw FormatError("Unsupported Vorbis floor");
            std::vector<std::uint32_t> partitions(reader.Read(5));
            std::uint32_t classes = 0;
            for (auto& partition : partitions) classes = std::max(classes, (partition = reader.Read(4)) + 1);
            std::array<std::uint32_t, 16> dimensions{};
            for (std::uint32_t index = 0; index < classes; ++index) {
                dimensions[index] = reader.Read(3) + 1;
                const auto subclasses = reader.Read(2);
                if (subclasses) books = std::max(books, reader.Read(8) + 1);
                for (std::uint32_t book = 0; book < (1u << subclasses); ++book) books = std::max(books, reader.Read(8));
            }
            reader.Read(2);
            const auto width = reader.Read(4);
            for (const auto partition : partitions) reader.Position += std::size_t{dimensions[partition]} * width;
        }));
        result.FloorBooks.push_back(books);
    }
    for (auto count = reader.Read(6) + 1; count; --count) {
        Residue residue;
        residue.Header = measure([&] { reader.Read(16); reader.Read(24); });
        residue.End = reader.Read(24);
        std::uint32_t classes = 0;
        residue.Shape = measure([&] { reader.Read(24); classes = reader.Read(6) + 1; });
        residue.GroupBook = reader.Read(8);
        unsigned used = 0;
        residue.Cascades = measure([&] {
            for (; classes; --classes) {
                auto cascade = reader.Read(3);
                if (reader.Read(1)) cascade |= reader.Read(5) << 3;
                for (; cascade; cascade >>= 1) used += cascade & 1;
            }
        });
        for (; used; --used) residue.Books.push_back(reader.Read(8));
        result.Residues.push_back(std::move(residue));
    }
    std::vector<std::vector<std::uint32_t>> mapped;
    result.Mappings = measure([&] {
        for (auto count = reader.Read(6) + 1; count; --count) {
            if (reader.Read(16)) throw FormatError("Unsupported Vorbis mapping");
            const auto submaps = reader.Read(1) ? reader.Read(4) + 1 : 1;
            if (reader.Read(1)) {
                for (auto steps = reader.Read(8) + 1; steps; --steps) reader.Position += 2 * bitLength(channels - 1);
            }
            reader.Read(2);
            if (submaps > 1) reader.Position += 4 * std::size_t{channels};
            mapped.emplace_back();
            for (std::uint32_t submap = 0; submap < submaps; ++submap) {
                reader.Read(16);
                mapped.back().push_back(reader.Read(8));
            }
        }
    });
    result.LongResidue.resize(result.Residues.size());
    result.Modes = measure([&] {
        for (auto count = reader.Read(6) + 1; count; --count) {
            const auto isLong = reader.Read(1);
            reader.Read(32);
            for (const auto residue : mapped.at(reader.Read(8))) result.LongResidue.at(residue) = isLong;
        }
        if (!reader.Read(1)) throw FormatError("Invalid Vorbis setup end");
    });
    return result;
}
}
std::vector<unsigned char> CombineSetup(const std::vector<unsigned char>& rate, BlockSizes from,
    const std::vector<unsigned char>& floors, BlockSizes to, unsigned channels) {
    const auto base = readSetup(rate, channels);
    const auto other = readSetup(floors, channels);
    if (other.Floors.size() < base.Floors.size()) throw FormatError("Missing Vorbis floor");
    const auto oldBooks = base.FloorBooks.back();
    const auto newBooks = other.FloorBooks[base.Floors.size() - 1];
    if (oldBooks >= base.Books.size() || newBooks > other.Books.size()) throw FormatError("Invalid Vorbis floor books");
    BitWriter writer;
    writer.Copy(rate, 0, 56);
    writer.Write(static_cast<std::uint32_t>(newBooks + base.Books.size() - oldBooks - 1), 8);
    const auto copy = [&](const std::vector<unsigned char>& source, Section section) { writer.Copy(source, section.Begin, section.End); };
    // libvorbis numbers the books of the floors before those of the residues.
    for (std::size_t book = 0; book < newBooks; ++book) copy(floors, other.Books[book]);
    for (std::size_t book = oldBooks; book < base.Books.size(); ++book) copy(rate, base.Books[book]);
    copy(rate, base.Times);
    writer.Write(static_cast<std::uint32_t>(base.Floors.size() - 1), 6);
    for (std::size_t floor = 0; floor < base.Floors.size(); ++floor) copy(floors, other.Floors[floor]);
    writer.Write(static_cast<std::uint32_t>(base.Residues.size() - 1), 6);
    for (std::size_t index = 0; index < base.Residues.size(); ++index) {
        const auto& residue = base.Residues[index];
        copy(rate, residue.Header);
        const auto isLong = base.LongResidue[index] != 0;
        writer.Write(static_cast<std::uint32_t>(std::uint64_t{residue.End} * (isLong ? to.Long : to.Short) / (isLong ? from.Long : from.Short)), 24);
        copy(rate, residue.Shape);
        writer.Write(residue.GroupBook - oldBooks + newBooks, 8);
        copy(rate, residue.Cascades);
        for (const auto book : residue.Books) writer.Write(book - oldBooks + newBooks, 8);
    }
    copy(rate, base.Mappings);
    copy(rate, base.Modes);
    return writer.Bytes;
}
void SetBlockSizes(std::vector<unsigned char>& identification, BlockSizes sizes) {
    if (identification.size() < 30) throw FormatError("Truncated Vorbis identification");
    identification[28] = static_cast<unsigned char>((bitLength(sizes.Long) - 1) << 4 | (bitLength(sizes.Short) - 1));
}
}
