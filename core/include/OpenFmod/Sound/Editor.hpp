#ifndef OPENFMOD_SOUND_EDITOR_HPP
#define OPENFMOD_SOUND_EDITOR_HPP
#include "OpenFmod/Sound/Bank.hpp"
#include "OpenFmod/Sound/Writer.hpp"
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
namespace OpenFmod::Sound {
// Interleaved float PCM: Samples.size() = frames * Channels.
struct AudioInput {
    std::uint32_t Rate = 48000;
    std::uint32_t Channels = 1;
    std::vector<float> Samples;
};

// The samples of an FSB5 bank, open for editing. A sample is encoded only when its
// audio is given; the others keep their encoded bytes and metadata exactly.
class BankEditor {
public:
    // Quality of new Vorbis audio, as in WriteFsb5Vorbis.
    int Quality = 30;

    // Start a new, empty bank.
    explicit BankEditor(CodecId codec);
    explicit BankEditor(std::string bytes);
    // `bytes` must stay valid as long as `storage` is held.
    BankEditor(std::shared_ptr<const void> storage, std::string_view bytes);

    std::size_t Count() const;
    CodecId GetCodec() const;
    // The current state of a sample. Valid until the sample is changed or removed.
    const Sample& Get(std::size_t index) const;
    // The stored peak, unset when the sample has none.
    std::optional<float> GetPeak(std::size_t index) const;
    // The index the sample had when the bank was opened, unset for an added one.
    std::optional<std::size_t> GetOrigin(std::size_t index) const;
    bool IsChanged() const;

    void SetName(std::size_t index, std::string name);
    // The loop covers Begin to End, both included.
    void SetLoop(std::size_t index, std::optional<Loop> loop);
    void SetCues(std::size_t index, std::vector<Cue> cues);
    void SetPeak(std::size_t index, std::optional<float> peak);

    // Encode new audio of any length, rate and channel count with the bank's codec.
    // The name, loop and cues stay, and a stored peak is measured anew.
    void Replace(std::size_t index, const AudioInput& audio);
    // Append a sample, encoded with the bank's codec, and return its index.
    std::size_t Add(const SampleInput& sample);
    // The samples after it move down by one.
    void Remove(std::size_t index);
    // Encode every sample anew, because a bank has one codec for all of them.
    void Convert(CodecId codec);

    // The new index of each original sample, unset for a removed one.
    std::vector<std::optional<std::uint32_t>> MapSamples() const;
    // Checks loops and cues against the final samples. An unchanged bank
    // gives its original bytes.
    std::string Write() const;
private:
    struct Entry {
        Sample Value;
        std::uint64_t Bits{}; // The packed header without the data offset.
        std::vector<std::pair<std::uint32_t, std::string>> Metadata; // Encoded, by type.
        std::shared_ptr<const void> Storage; // Owns Value.Data.
        std::optional<std::size_t> Origin;
    };
    void read(std::shared_ptr<const void> storage, std::string_view bytes);
    Entry encode(const AudioInput& audio) const;
    Entry& at(std::size_t index);
    static void store(Entry& entry, std::uint32_t type, std::optional<std::string> payload);
    CodecId codec;
    std::uint32_t dataVersion{};
    std::vector<Entry> samples;
    std::size_t originalCount{};
    std::shared_ptr<const void> storage;
    std::string_view original;
    bool changed{};
};
}
#endif
