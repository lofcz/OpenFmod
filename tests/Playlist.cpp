#include "OpenFmod/Studio/Playlist.hpp"
#include <stdexcept>
void CheckPlaylist() {
    using namespace OpenFmod::Studio;
    Playlist playlist{2, 1, {{{}, 100}, {{}, 100}, {{}, 100}}};
    PlaylistCursor cursor(playlist, {false, false, false});
    for (std::size_t index = 0; index < 3; ++index) {
        if (cursor.Next(0) != index % 3) throw std::runtime_error("Shuffle repeated an exhausted variant");
    }
    auto previous = std::optional<std::size_t>(2);
    for (std::size_t index = 0; index < 30; ++index) {
        const auto selected = cursor.Next(0);
        if (selected == previous) throw std::runtime_error("Shuffle immediately repeated its last variant");
        previous = selected;
    }
    playlist.PlayMode = 1;
    playlist.Entries[0].Weight = 10;
    playlist.Entries[1].Weight = 20;
    playlist.Entries[2].Weight = 70;
    PlaylistCursor random(playlist, {false, false, false});
    if (random.Next(0.05f) != 0 || random.Next(0.2f) != 1 || random.Next(0.9f) != 2) {
        throw std::runtime_error("Random selection ignored variant weights");
    }
    playlist.SelectionMode = 0;
    PlaylistCursor once(playlist, {false, false, false});
    if (once.Next(0.2f) != 1 || once.Next(0.9f) != 1) throw std::runtime_error("One-time selection changed variant");
    PlaylistCursor empty({2, 1, {}}, {});
    if (empty.Next(0)) throw std::runtime_error("Empty playlist selected a variant");
    // Zero-weight entries must not zero out minimum weight or break Shuffle refill.
    Playlist zeroShuffle{2, 1, {{{}, 0}, {{}, 100}, {{}, 100}}};
    PlaylistCursor zeroCursor(zeroShuffle, {false, false, false});
    const auto firstZero = zeroCursor.Next(0);
    const auto secondZero = zeroCursor.Next(0);
    if (firstZero != 1 || secondZero != 2) throw std::runtime_error("Zero-weight entry broke shuffle exhaustion");
    auto lastZero = secondZero;
    for (std::size_t index = 0; index < 10; ++index) {
        const auto selected = zeroCursor.Next(0);
        if (!selected || *selected == 0 || selected == lastZero) throw std::runtime_error("Zero-weight entry broke shuffle non-repetition");
        lastZero = selected;
    }
    Playlist singlePositive{2, 1, {{{}, 0}, {{}, 100}}};
    PlaylistCursor singleCursor(singlePositive, {false, false});
    if (singleCursor.Next(0) != 1 || singleCursor.Next(0) != 1) throw std::runtime_error("Single positive entry with zero-weight sibling failed refill");
}
