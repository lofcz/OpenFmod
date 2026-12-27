#include "OpenFmod/Sound/Vorbis/LowRate.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
namespace OpenFmod::Sound::Vorbis {
namespace {
// The bit layout is that of the Vorbis I specification, section 4.2.4.
class BitReader {
public:
    explicit BitReader(const std::vector<unsigned char>& bytes) : bytes(bytes) {
        if (bytes.size() > std::numeric_limits<std::size_t>::max() / 8) throw FormatError("Vorbis setup is too large");
    }
    std::uint32_t Read(unsigned count) {
        if (count > 32) throw FormatError("Invalid Vorbis bit read");
        const auto totalBits = bytes.size() * 8;
        if (Position > totalBits || count > totalBits - Position) throw FormatError("Truncated Vorbis setup");
        std::uint32_t result = 0;
        for (unsigned bit = 0; bit < count; ++bit, ++Position) {
            result |= static_cast<std::uint32_t>((bytes[Position / 8] >> (Position % 8)) & 1) << bit;
        }
        return result;
    }
    void Skip(std::uint64_t count) {
        const auto totalBits = bytes.size() * 8;
        if (Position > totalBits || count > totalBits - Position) throw FormatError("Truncated Vorbis setup");
        Position += static_cast<std::size_t>(count);
    }
    std::size_t Position{};
private:
    const std::vector<unsigned char>& bytes;
};
class BitWriter {
public:
    void Write(std::uint32_t value, unsigned count) {
        if (count > 32 || (count < 32 && (value >> count) != 0)) throw FormatError("Vorbis bit field overflow");
        for (unsigned bit = 0; bit < count; ++bit, ++position) {
            if (position % 8 == 0) Bytes.push_back(0);
            if ((value >> bit) & 1) Bytes.back() = static_cast<unsigned char>(Bytes.back() | (1u << (position % 8)));
        }
    }
    void Copy(const std::vector<unsigned char>& source, std::size_t begin, std::size_t end) {
        BitReader reader(source);
        if (begin > end || end > source.size() * 8) throw FormatError("Invalid Vorbis setup section");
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
unsigned blockSizeExponent(unsigned size) {
    if (size < 64 || size > 8192 || (size & (size - 1)) != 0) throw FormatError("Invalid Vorbis block size");
    return bitLength(size) - 1;
}
std::uint32_t latticeSize(std::uint32_t entries, std::uint32_t dimensions) {
    if (!entries || !dimensions) return 0;
    if (dimensions == 1) return entries;
    const auto fits = [&](std::uint32_t base) {
        std::uint32_t product = 1;
        for (std::uint32_t index = 0; index < dimensions; ++index) {
            if (product > entries / base) return false;
            product *= base;
        }
        return true;
    };
    std::uint32_t low = 1;
    std::uint32_t high = entries;
    while (low < high) {
        const auto middle = low + (high - low + 1) / 2;
        if (fits(middle)) low = middle;
        else high = middle - 1;
    }
    return low;
}
void skipCodebook(BitReader& reader) {
    if (reader.Read(24) != 0x564342) throw FormatError("Invalid Vorbis codebook");
    const auto dimensions = reader.Read(16);
    const auto entries = reader.Read(24);
    if (reader.Read(1)) {
        auto length = reader.Read(5) + 1;
        for (std::uint32_t entry = 0; entry < entries; ++length) {
            if (length > 32) throw FormatError("Invalid Vorbis codebook");
            const auto count = reader.Read(bitLength(entries - entry));
            if (count > entries - entry) throw FormatError("Invalid Vorbis codebook");
            entry += count;
        }
    } else {
        const auto sparse = reader.Read(1);
        for (std::uint32_t entry = 0; entry < entries; ++entry) if (!sparse || reader.Read(1)) reader.Read(5);
    }
    const auto lookup = reader.Read(4);
    if (!lookup) return;
    if (lookup > 2 || !dimensions) throw FormatError("Invalid Vorbis codebook lookup");
    reader.Skip(64);
    const auto width = reader.Read(4) + 1;
    reader.Read(1);
    const auto values = lookup == 1 ? std::uint64_t{latticeSize(entries, dimensions)} : std::uint64_t{entries} * dimensions;
    reader.Skip(values * width);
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
    if (!channels) throw FormatError("Invalid Vorbis channel count");
    BitReader reader(bytes);
    Setup result;
    if (reader.Read(8) != 5) throw FormatError("Invalid Vorbis setup");
    reader.Skip(48);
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
            for (const auto partition : partitions) reader.Skip(std::uint64_t{dimensions[partition]} * width);
        }));
        result.FloorBooks.push_back(books);
    }
    for (auto count = reader.Read(6) + 1; count; --count) {
        Residue residue;
        residue.Header = measure([&] {
            if (reader.Read(16) > 2) throw FormatError("Unsupported Vorbis residue");
            reader.Read(24);
        });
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
                for (auto steps = reader.Read(8) + 1; steps; --steps) reader.Skip(2 * std::uint64_t{bitLength(channels - 1)});
            }
            if (reader.Read(2)) throw FormatError("Invalid Vorbis mapping");
            if (submaps > 1) reader.Skip(4 * std::uint64_t{channels});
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
            const auto mapping = reader.Read(8);
            if (mapping >= mapped.size()) throw FormatError("Invalid Vorbis mode mapping");
            for (const auto residue : mapped[mapping]) {
                if (residue >= result.LongResidue.size()) throw FormatError("Invalid Vorbis mapping residue");
                result.LongResidue[residue] = isLong;
            }
        }
        if (!reader.Read(1)) throw FormatError("Invalid Vorbis setup end");
    });
    return result;
}
}
std::vector<unsigned char> CombineSetup(const std::vector<unsigned char>& rate, BlockSizes from,
    const std::vector<unsigned char>& floors, BlockSizes to, unsigned channels) {
    blockSizeExponent(from.Short);
    blockSizeExponent(from.Long);
    blockSizeExponent(to.Short);
    blockSizeExponent(to.Long);
    if (from.Short > from.Long || to.Short > to.Long) throw FormatError("Invalid Vorbis block sizes");
    const auto base = readSetup(rate, channels);
    const auto other = readSetup(floors, channels);
    if (other.Floors.size() < base.Floors.size()) throw FormatError("Missing Vorbis floor");
    const auto oldBooks = base.FloorBooks.back();
    const auto newBooks = other.FloorBooks[base.Floors.size() - 1];
    if (oldBooks >= base.Books.size() || newBooks > other.Books.size()) throw FormatError("Invalid Vorbis floor books");
    const auto totalBooks = static_cast<std::size_t>(newBooks) + (base.Books.size() - oldBooks);
    if (!totalBooks || totalBooks > 256) throw FormatError("Too many Vorbis codebooks");
    const auto remapBook = [&](std::uint32_t book) -> std::uint32_t {
        if (book < oldBooks || book >= base.Books.size()) throw FormatError("Invalid Vorbis residue codebook");
        const auto remapped = static_cast<std::size_t>(book - oldBooks) + newBooks;
        if (remapped >= totalBooks || remapped > 255) throw FormatError("Vorbis codebook index overflow");
        return static_cast<std::uint32_t>(remapped);
    };
    BitWriter writer;
    writer.Copy(rate, 0, 56);
    writer.Write(static_cast<std::uint32_t>(totalBooks - 1), 8);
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
        const auto scaledEnd = std::uint64_t{residue.End} * (isLong ? to.Long : to.Short) / (isLong ? from.Long : from.Short);
        if (scaledEnd > 0xFFFFFFu) throw FormatError("Invalid Vorbis residue end");
        writer.Write(static_cast<std::uint32_t>(scaledEnd), 24);
        copy(rate, residue.Shape);
        writer.Write(remapBook(residue.GroupBook), 8);
        copy(rate, residue.Cascades);
        for (const auto book : residue.Books) writer.Write(remapBook(book), 8);
    }
    copy(rate, base.Mappings);
    copy(rate, base.Modes);
    return writer.Bytes;
}
void SetBlockSizes(std::vector<unsigned char>& identification, BlockSizes sizes) {
    if (identification.size() < 30) throw FormatError("Truncated Vorbis identification");
    if (sizes.Short > sizes.Long) throw FormatError("Invalid Vorbis block sizes");
    identification[28] = static_cast<unsigned char>((blockSizeExponent(sizes.Long) << 4) | blockSizeExponent(sizes.Short));
}
}
