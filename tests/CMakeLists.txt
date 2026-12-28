add_executable(OpenFmodChecks Container.cpp Catalog.cpp Sound.cpp Vorbis.cpp Playlist.cpp Modulation.cpp Condition.cpp Audio/Mixer.cpp Audio/Filters.cpp Audio/Dynamics.cpp Audio/Reverb.cpp Audio/Spatial.cpp Studio/Timeline.cpp Studio/Event.cpp Studio/Automation.cpp Studio/Instrument.cpp Studio/Parameter.cpp Studio/Effect.cpp Studio/Snapshot.cpp Studio/Project.cpp)
target_link_libraries(OpenFmodChecks PRIVATE OpenFmod::OpenFmod vorbisenc)
target_sources(OpenFmodChecks PRIVATE Studio/Versions.cpp Studio/Playback/Multi.cpp Studio/Playback/Scatter.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Playback/Command.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Playback/Timeline.cpp Studio/Playback/Transport.cpp Studio/Playback/Schedule.cpp)
target_sources(OpenFmodChecks PRIVATE Audio/Graph.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/PropertySet.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Panner.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Oscillator.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/StreamPool.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Lifecycle.cpp)
target_sources(OpenFmodChecks PRIVATE Studio/Library.cpp)
set_target_properties(OpenFmodChecks PROPERTIES CXX_EXTENSIONS OFF)
if(NOT MSVC)
    # Checks repeat the mixer's formulas and compare exactly: round alike.
    target_compile_options(OpenFmodChecks PRIVATE -ffp-contract=off)
endif()
add_test(NAME OpenFmodChecks COMMAND OpenFmodChecks)
# Load and play a game's own banks: OpenFmodPlayBanks SECONDS[:PART/PARTS] BANK...
add_executable(OpenFmodPlayBanks PlayBanks.cpp)
target_link_libraries(OpenFmodPlayBanks PRIVATE OpenFmod::OpenFmod)
set_target_properties(OpenFmodPlayBanks PROPERTIES CXX_EXTENSIONS OFF)





target_sources(OpenFmodChecks PRIVATE Studio/Playback/Follower.cpp BankTools.cpp)
target_sources(OpenFmodChecks PRIVATE BankDocument.cpp BankMixer.cpp BankSchedule.cpp)
target_sources(OpenFmodChecks PRIVATE SoundEditor.cpp)
if(TARGET openfmod-bank)
    add_executable(OpenFmodBankCliChecks BankCli.cpp)
    target_link_libraries(OpenFmodBankCliChecks PRIVATE OpenFmod::OpenFmod)
    set_target_properties(OpenFmodBankCliChecks PROPERTIES CXX_EXTENSIONS OFF)
    add_test(NAME OpenFmodBankCliChecks COMMAND OpenFmodBankCliChecks $<TARGET_FILE:openfmod-bank> ${CMAKE_CURRENT_BINARY_DIR}/bank-cli)
endif()
target_sources(OpenFmodChecks PRIVATE Studio/VoiceLimits.cpp)
