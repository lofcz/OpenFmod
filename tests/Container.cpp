#include "OpenFmod/Bank/Container.hpp"
#include "OpenFmod/Binary/Reader.hpp"
#include <iostream>
#include <stdexcept>
#include <string>
void CheckCatalog();
void CheckSound();
void CheckVorbis();
void CheckPlaylist();
void CheckModulation();
void CheckCondition();
void CheckMixer();
void CheckFilters();
void CheckDynamics();
void CheckReverb();
void CheckSpatial();
void CheckTimeline();
void CheckEvent();
void CheckAutomation();
void CheckInstrument();
void CheckParameter();
void CheckEffect();
void CheckSnapshot();
void CheckProject();
void CheckMultiPlayback();
void CheckPlaybackCommands();
void CheckTimelineScan();
void CheckEffectFollower();
void CheckAudioGraph();
void CheckPropertySet();
void CheckPannerUpdates();
void CheckOscillator();
void CheckStreamPool();
void CheckVersions();
void CheckScatter();
void CheckBankTools();
void CheckBankDocument();
void CheckBankMixer();
void CheckBankSchedule();
void CheckLifecycle();
void CheckLibrary();
void CheckSoundEditor();
void CheckVoiceLimits();
namespace {
bool failed = false;
// Run every check, so that one failure does not hide the ones after it.
template<class TCheck>
void check(const char* name, TCheck run) {
    try { run(); }
    catch (const std::exception& error) {
        std::cerr << name << ": " << error.what() << '\n';
        failed = true;
    }
}
void checkContainer() {
    std::string bytes = "RIFF";
    bytes.append("\x10\0\0\0", 4);
    bytes += "FEV LIST";
    bytes.append("\x04\0\0\0", 4);
    bytes += "PROJ";
    const auto bank = OpenFmod::Bank::ReadContainer(bytes);
    if (bank.Require("LIST", "PROJ").Offset != 20) throw std::runtime_error("Wrong nested chunk offset");
    bytes.pop_back();
    try { OpenFmod::Bank::ReadContainer(bytes); }
    catch (const OpenFmod::FormatError&) { return; }
    throw std::runtime_error("Truncated bank accepted");
}
}
int main() {
    check("StreamPool", CheckStreamPool);
    check("Oscillator", CheckOscillator);
    check("PannerUpdates", CheckPannerUpdates);
    check("PropertySet", CheckPropertySet);
    check("AudioGraph", CheckAudioGraph);
    check("Catalog", CheckCatalog);
    check("Sound", CheckSound);
    check("Vorbis", CheckVorbis);
    check("Playlist", CheckPlaylist);
    check("Modulation", CheckModulation);
    check("Condition", CheckCondition);
    check("Mixer", CheckMixer);
    check("Filters", CheckFilters);
    check("Dynamics", CheckDynamics);
    check("Reverb", CheckReverb);
    check("Spatial", CheckSpatial);
    check("Timeline", CheckTimeline);
    check("Event", CheckEvent);
    check("Automation", CheckAutomation);
    check("Instrument", CheckInstrument);
    check("Parameter", CheckParameter);
    check("Effect", CheckEffect);
    check("EffectFollower", CheckEffectFollower);
    check("Snapshot", CheckSnapshot);
    check("Project", CheckProject);
    check("Versions", CheckVersions);
    check("Scatter", CheckScatter);
    check("MultiPlayback", CheckMultiPlayback);
    check("PlaybackCommands", CheckPlaybackCommands);
    check("TimelineScan", CheckTimelineScan);
    check("Lifecycle", CheckLifecycle);
    check("Library", CheckLibrary);
    check("BankTools", CheckBankTools);
    check("BankDocument", CheckBankDocument);
    check("BankSchedule", CheckBankSchedule);
    check("SoundEditor", CheckSoundEditor);
    check("VoiceLimits", CheckVoiceLimits);
    check("BankMixer", CheckBankMixer);
    check("Container", checkContainer);
    return failed;
}
