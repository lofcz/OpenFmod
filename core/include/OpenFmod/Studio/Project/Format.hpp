#ifndef OPENFMOD_STUDIO_PROJECT_FORMAT_HPP
#define OPENFMOD_STUDIO_PROJECT_FORMAT_HPP
#include <cstdint>
namespace OpenFmod::Studio {
// Which record layout a bank's FMT version has. 134, 135 and 142 are checked
// against games. The others follow published descriptions of the format and no
// bank of theirs was at hand.
struct Format {
    std::uint32_t Version{};
    bool IsSupported() const { return Version >= 134 && Version <= 146; }
    // Whether records can also be written.
    bool IsWritable() const { return Version >= 134 && Version <= 143; }
    bool HasSidechainLevel() const { return Version >= 136; }
    bool HasEventDistances() const { return Version >= 137; } // Before, the panner has them.
    bool HasParameterLabels() const { return Version >= 139; }
    bool HasPorts() const { return Version >= 140; } // Wider bus flags come with them.
    bool HasParameterSeekSpeeds() const { return Version < 143; } // Later, modulators have them.
    bool HasModulationClock() const { return Version >= 144; }
    bool HasSpectralSidechains() const { return Version >= 145; }
    bool HasEffectLevels() const { return Version >= 146; } // They replace the bypass flags.
    // The oldest runtime format that can load what is written in this one.
    std::uint32_t Compatible() const {
        if (Version == 134 || Version == 135) return 132;
        return Version >= 140 && Version <= 142 ? 140 : Version;
    }
};
}
#endif
