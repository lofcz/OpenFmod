add_library(OpenFmod STATIC
    src/Binary/Reader.cpp
    src/Binary/Md5.cpp
    src/Bank/Container.cpp
    src/Bank/Catalog.cpp
    src/Bank/Sources.cpp
    src/Bank/Patcher.cpp
    src/Bank/SoundEditor.cpp
    src/Bank/Inspector.cpp
    src/Bank/Builder.cpp
    src/Bank/Document.cpp
    src/Bank/DocumentRecord.cpp
    src/Bank/DocumentShape.cpp
    src/Bank/DocumentEditor.cpp
    src/Bank/DocumentTimeline.cpp
    src/Bank/DocumentMix.cpp
    src/Bank/DocumentBuses.cpp
    src/Bank/DocumentEffects.cpp
    src/Bank/DocumentModulation.cpp
    src/Bank/DocumentProperty.cpp
    src/Bank/DocumentSnapshots.cpp
    src/Bank/Effects.cpp
    src/Bank/DocumentTransitions.cpp
    src/Bank/DocumentNested.cpp
    src/Bank/DocumentSpatial.cpp
    src/Bank/AudioTable.cpp
    src/Bank/DocumentValidation.cpp
    src/Bank/DocumentJson.cpp
    src/Sound/Bank.cpp
    src/Sound/Metadata.cpp
    src/Sound/Decode.cpp
    src/Sound/Writer.cpp
    src/Sound/Editor.cpp
    src/Sound/Encryption.cpp
    src/Sound/Vorbis/Setup.cpp
    src/Sound/Vorbis/KnownSetups.cpp
    src/Sound/Vorbis/LowRate.cpp
    src/Sound/Vorbis/DecoderSetup.cpp
    src/Sound/Vorbis/Decoder.cpp
    src/Audio/VorbisSource.cpp
    src/Audio/PcmSource.cpp
    src/Audio/SilenceSource.cpp
    src/Audio/Voice.cpp
    src/Audio/Mixer.cpp
    src/Audio/Graph.cpp
    src/Audio/Spatial/Layout.cpp
    src/Audio/Spatial/MixMatrix.cpp
    src/Audio/Spatial/Speakers.cpp
    src/Audio/Spatial/Panner.cpp
    src/Audio/Spatial/PannerMatrix.cpp
    src/Audio/Spatial/Projection.cpp
    src/Audio/Reverb/Reverb.cpp
    src/Audio/Reverb/Design.cpp
    src/Audio/Reverb/Settings.cpp
    src/Audio/Dynamics/SignalTap.cpp
    src/Audio/Dynamics/Compressor.cpp
    src/Audio/Filters/Biquad.cpp
    src/Audio/Filters/ThreeBandEq.cpp
    src/Audio/Filters/EqualizerDesign.cpp
    src/Audio/Filters/MultibandEq.cpp
    src/Studio/Project/Model.cpp
    src/Studio/Project/Library.cpp
    src/Studio/Project/Sources.cpp
    src/Studio/Playlist.cpp
    src/Studio/Levels.cpp
    src/Studio/Playback/Position.cpp
    src/Studio/Playback/Controls.cpp
    src/Studio/Playback/Factory.cpp
    src/Studio/Playback/Multi.cpp
    src/Studio/Playback/PlaylistState.cpp
    src/Studio/Playback/Control/Command.cpp
    src/Studio/Playback/Control/Nested.cpp
    src/Studio/Playback/Sound.cpp
    src/Studio/Condition.cpp
    src/Studio/Automation/Controller.cpp
    src/Studio/Automation/Bindings.cpp
    src/Studio/Automation/Property.cpp
    src/Studio/Automation/Instance.cpp
    src/Studio/Automation/PropertySet.cpp
    src/Studio/Automation/Resolver.cpp
    src/Studio/Effect/Configuration.cpp
    src/Studio/Effect/PannerConfiguration.cpp
    src/Studio/Effect/Channels.cpp
    src/Studio/Effect/Processor.cpp
    src/Studio/Effect/Standard.cpp
    src/Studio/Effect/Model.cpp
    src/Studio/Snapshot/Model.cpp
    src/Studio/Snapshot/Resolver.cpp
    src/Studio/Snapshot/Instance.cpp
    src/Studio/Snapshot/Mix.cpp
    src/Studio/Bus/Controls.cpp
    src/Studio/Bus/Model.cpp
    src/Studio/Bus/Graph.cpp
    src/Studio/Bus/Effects.cpp
    src/Studio/Bus/Metering.cpp
    src/Studio/Bus/Registry.cpp
    src/Studio/Bus/Snapshots.cpp
    src/Studio/Bus/Scope.cpp
    src/Studio/Parameter/Model.cpp
    src/Studio/Parameter/State.cpp
    src/Studio/Parameter/Scope.cpp
    src/Studio/Event/Model.cpp
    src/Studio/Event/Inspection.cpp
    src/Studio/Event/Playback/Instruments.cpp
    src/Studio/Event/Playback/Scheduling.cpp
    src/Studio/Runtime/System.cpp
    src/Studio/Runtime/Context.cpp
    src/Studio/Runtime/Admission.cpp
    src/Studio/Runtime/Mix.cpp
    src/Studio/Runtime/Cursors.cpp
    src/Studio/Runtime/Event.cpp
    src/Studio/Runtime/State.cpp
    src/Studio/Runtime/Timeline.cpp
    src/Studio/Instrument/Settings.cpp
    src/Studio/Instrument/Definition.cpp
    src/Studio/Instrument/Model.cpp
    src/Studio/Timeline/Model.cpp
    src/Studio/Timeline/Timing/Clock.cpp
    src/Studio/Timeline/Playback/Scan.cpp
    src/Studio/Timeline/Playback/Transport.cpp
    src/Studio/Timeline/Playback/Overlap.cpp
    src/Studio/Timeline/Playback/Schedule.cpp
    src/Studio/Timeline/Playback/Bounds.cpp
    src/Studio/Timeline/Transition.cpp
    src/Studio/Timeline/Sequence.cpp
    src/Studio/Timeline/Timing/TempoGrid.cpp
    src/Studio/Timeline/Timing/TempoConversion.cpp
    src/Studio/Timeline/Playback/Destination.cpp
    src/Studio/Modulation/Property.cpp
    src/Studio/Modulation/Model.cpp
    src/Studio/Modulation/Runtime/Instance.cpp
    src/Studio/Modulation/Runtime/EnvelopeState.cpp
    src/Studio/Modulation/Runtime/FollowerState.cpp
    src/Studio/Modulation/Runtime/RandomState.cpp
    src/Studio/Modulation/Runtime/SlewState.cpp
    src/Studio/Modulation/Curve.cpp
    src/Studio/Modulation/Mapping.cpp
)
add_library(OpenFmod::OpenFmod ALIAS OpenFmod)
target_include_directories(OpenFmod PUBLIC include)
target_compile_features(OpenFmod PUBLIC cxx_std_17)
find_package(Threads REQUIRED)
target_link_libraries(OpenFmod PRIVATE vorbis vorbisenc Threads::Threads)
set_target_properties(OpenFmod PROPERTIES CXX_EXTENSIONS OFF POSITION_INDEPENDENT_CODE ON)
if(MSVC)
    target_compile_options(OpenFmod PRIVATE /W4 /permissive- /utf-8 $<$<CONFIG:Debug>:/O2> $<$<CONFIG:Debug>:/Ob2> $<$<CONFIG:Debug>:/Zo>)
else()
    # Compilers fuse multiplications and additions differently in vector and
    # scalar loops. Without it a sample does not depend on the channel count.
    target_compile_options(OpenFmod PRIVATE -ffp-contract=off)
    target_compile_options(OpenFmod PRIVATE -Wall -Wextra -Wpedantic -pedantic-errors $<$<CONFIG:Debug>:-O2>)
endif()






