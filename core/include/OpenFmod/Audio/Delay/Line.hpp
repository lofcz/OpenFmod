#ifndef OPENFMOD_AUDIO_DELAY_LINE_HPP
#define OPENFMOD_AUDIO_DELAY_LINE_HPP
#include "OpenFmod/Binary/Reader.hpp"
#include "OpenFmod/Audio/Signal/Precision.hpp"
#include <algorithm>
#include <vector>
namespace OpenFmod::Audio {
class DelayLine {
public:
    explicit DelayLine(std::size_t maximumDelay) {
        std::size_t size = 1;
        while (size <= maximumDelay) {
            if (size > std::vector<float>().max_size() / 2) throw FormatError("Audio delay is too large");
            size *= 2;
        }
        values.resize(size);
    }
    DelayLine(const DelayLine&) = default;
    DelayLine(DelayLine&&) noexcept = default;
    DelayLine& operator=(DelayLine&&) noexcept = default;
    DelayLine& operator=(const DelayLine& source) {
        if (this == &source) return *this;
        if (!source.written && values.size() == source.values.size()) Reset();
        else {
            values = source.values;
            position = source.position;
            initialized = source.initialized;
            written = source.written;
        }
        return *this;
    }
    bool HasWritten() const { return written; }
    void Advance() {
        position = (position - 1) & (values.size() - 1);
        if (initialized < values.size()) {
            values[position] = 0;
            ++initialized;
        }
    }
    void Write(float value) {
        values[position] = FlushSubnormal(value);
        written = true;
    }
    float Read(std::size_t delay) const {
        if (delay >= values.size()) throw FormatError("Audio delay exceeds capacity");
        return delay < initialized ? values[(position + delay) & (values.size() - 1)] : 0;
    }
    // Direct access for loops over many frames. All cells are valid then.
    struct Cells {
        float* Values;
        std::size_t Mask;
        std::size_t& Position;
        void Write(float value) { Values[Position] = value; }
        void Advance() { Position = (Position - 1) & Mask; }
        float Read(std::size_t delay) const { return Values[(Position + delay) & Mask]; }
    };
    Cells Open() {
        for (; initialized < values.size(); ++initialized) values[(position + initialized) & (values.size() - 1)] = 0;
        written = true;
        return {values.data(), values.size() - 1, position};
    }
    std::size_t Size() const { return values.size(); }
    void Reset() {
        position = 0;
        initialized = 1;
        written = false;
        if (!values.empty()) values[0] = 0;
    }
private:
    std::vector<float> values;
    std::size_t position{};
    std::size_t initialized{1};
    bool written{};
};
}
#endif
