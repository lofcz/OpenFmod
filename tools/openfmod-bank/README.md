# `openfmod-bank` — Standalone OpenFmod Bank CLI & C++ SDK

`openfmod-bank` is an MIT-licensed, zero-proprietary-DLL command-line toolkit built on `OpenFmod` for inspecting, unpacking, packing, patching, and offline-rendering FMOD Studio `.bank`, `.strings.bank`, and `FSB5` containers. Every subcommand emits a single structured JSON object to `stdout` and exits `0` on success (errors go to `stderr` with non-zero exit).

## Building

```bash
cmake -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
ctest --test-dir build --output-on-failure
```

Binary output: `build/tools/openfmod-bank`  
(`OPENFMOD_BUILD_TOOLS` defaults to `ON` for top-level builds and `OFF` when `OpenFmod` is included as a Git submodule.)

---

## CLI Reference (All 12 Subcommands)

### 1. `inspect`
Inspects a `.bank`, `.strings.bank`, or raw `.fsb` (`FSB5`) file and dumps its RIFF/`FEV ` chunk tree, catalog (`GUID -> path`), events, buses, parameters, waves, and FSB5 sub-sound metadata as JSON.

```bash
openfmod-bank inspect <input.bank|input.strings.bank|input.fsb> [--key <key> | --key-file <file>]
```

#### Encrypted sound banks
`inspect`, `unpack`, `extract` and `rebuild` read encrypted `FSB5` data when given its key, as `--key <key>` or as a file that holds only the key (`--key-file`, which keeps it out of the process list). `rebuild` encrypts its output with the same key. A missing or wrong key is an error; keys are never searched for. `inspect` without the key still prints the rest of the bank, then fails.

### 2. `unpack`
Decodes all FSB5 sub-sounds (PCM8, PCM16, PCM24, PCM32, PCMFLOAT, IMA-ADPCM, FADPCM, Vorbis) from a `.bank` or `.fsb` into 16-bit PCM `.wav` files.

```bash
openfmod-bank unpack <input.bank|input.fsb> <output_dir> \
  [--rate 48000 | --native-rate] [--bank <idx>] [--limit <n>] [--key <key> | --key-file <file>]
```

### 3. `pack-fsb5`
Packs one or more `.wav` files (PCM8/16/24/32 or IEEE Float32) into a valid `FSB5` v1 sound bank with sample names, custom rate/channel metadata, and (for Vorbis) Type-11 setup CRC32 + overlap-aligned seek tables.

```bash
openfmod-bank pack-fsb5 <output.fsb> \
  [--format pcm16|float|vorbis] [--quality 30] \
  <input1.wav> [input2.wav ...]
```

### 4. `pack-strings`
Compiles a JSON catalog into a valid RIFF/`FEV ` `.strings.bank` containing a BFS-flattened, string-deduplicated Radix Trie (`STDT`), verified round-trip through `ReadContainer` + `ReadCatalog`.

```bash
openfmod-bank pack-strings <input.json> <output.strings.bank> \
  [--version 140] [--bank-guid {xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx}]
```

Accepted JSON input shapes:
- Direct `openfmod-bank inspect` output: `{"catalog": [{"guid": "{...}", "path": "event:/..."}]}`
- Array: `[{"guid": "{...}", "path": "event:/..."}, ...]`
- Flat map: `{"{guid}": "event:/..."}` or `{"event:/...": "{guid}"}` (auto-detected)

### 5. `patch-bank`
Replaces embedded FSB5 sub-bank `<bank_index>` inside an existing RIFF/`FEV ` `.bank`, 32-byte aligning sub-banks in `SND `, recalculating all `(offset, size)` pairs in `SNDH` without silent truncation, updating the outer `RIFF` size, and verifying full round-trip decode.

```bash
openfmod-bank patch-bank <input.bank> <bank_index> <replacement.fsb> <output.bank>
```

### 6. `pack-bank`
Builds a standalone, self-contained FEV v143 `.bank` (`FMT `, `BNKI`, `SNDH`, `STDT` catalog, `MBSS`, `WAVS`, `WAIS`, `MUIS`, `EVTS` public flag, and embedded Vorbis/PCM16/Float32 `FSB5` in `SND `) from a JSON manifest, verified round-trip through `OpenFmod::Studio::System`.

```bash
openfmod-bank pack-bank <manifest.json> <output.bank> \
  [--format vorbis|pcm16|float] [--quality 30] [--version 143] [--bank-guid {guid}] \
  [--master-bus-guid {guid}] [--no-master-bus-path]
```

Every generated bank has a master bus of its own at `bus:/`, so two of them conflict when loaded together. Give the second one the `master_bus_guid` that the first printed (`--master-bus-guid`, or `"master_bus_guid"` in the manifest) to share the bus, or leave its path out (`--no-master-bus-path`, or `"include_master_bus_path": false`) to keep a separate one.

Manifest JSON schema:
```json
{
  "codec": "vorbis",
  "quality": 30,
  "version": 143,
  "events": [
    {
      "path": "event:/SFX/Laser",
      "files": ["laser_01.wav"],
      "looped": false,
      "volume_db": 0.0,
      "pitch_semitones": 0.0
    },
    {
      "path": "event:/SFX/Footstep",
      "files": ["step_a.wav", "step_b.wav"],
      "looped": false
    }
  ]
}
```
- Single-file events emit a wave instrument (`WAIS`); multi-file events emit a weighted shuffle playlist (`MUIS` + child `WAIS` instruments).

### 7. `render`
Loads one or more `.bank`/`.strings.bank` files into `OpenFmod::Studio::System`, applies global/local parameters, renders deterministic stereo audio to `.wav`, and prints loudness/clipping telemetry JSON (`{event, event_guid, out, sample_rate, channels, format, frames, duration_s, peak_dbfs, rms_dbfs, clipped}`).

```bash
openfmod-bank render \
  --bank Master.strings.bank --bank Master.bank \
  --event "event:/SFX/Laser" \
  --out preview.wav \
  [--duration 3.0] [--param Intensity=0.8 ...] \
  [--seed 1] [--mix-block 0] [--rate 48000] [--format pcm16|float]
```

### 8. `export-project`
Writes everything a bank says about its events (timeline, instruments, playlists, markers, loop regions, transitions, tempo, parameter sheets, automation with its points), buses with their effects, sends and sidechains, VCAs, snapshots, modulators, parameters, waves and paths as JSON, with the GUIDs that edits refer to.

```bash
openfmod-bank export-project <input.bank> [--strings <input.strings.bank>]
```

### 9. `edit-bank`
Applies a JSON array of operations to a bank of FEV 134 to 143 and, when paths change, to its strings bank. Records change only where an operation applies; everything else, unknown chunks included, stays byte for byte. The result is read back and checked, and nothing is written when an operation fails or a reference would dangle. `--with` names banks that are loaded beside it: they may resolve references, and they must agree on objects that both contain.

```bash
openfmod-bank edit-bank Sounds.bank operations.json Sounds.new.bank \
  --strings Master.strings.bank --strings-out Master.new.strings.bank --with Master.bank
```

```json
[
  {"op": "clone-event", "as": "e", "event": "event:/SFX/Door", "path": "event:/Mod/Door"},
  {"op": "set-instrument-wave", "event": "$e", "instrument": "$e.instrument", "wave": {"sample": "door_long"}, "ripple": true},
  {"op": "set-bus", "bus": "$e.track", "volume_db": -3},
  {"op": "add-parameter", "as": "p", "event": "$e", "name": "Distance", "max": 10},
  {"op": "add-automation", "event": "$e", "target": "$e.track", "property": "volume", "parameter": "$p",
   "points": [{"position": 0, "value": 0}, {"position": 10, "value": -20}]}
]
```

Objects are named by path, by GUID in braces, or as `$name` after an earlier operation with `"as": "name"`; `$name.track`, `$name.master` and `$name.instrument` are parts of an event. Times are ticks (48000 a second) or seconds with the suffix `_seconds`. A wave is a GUID, `{"bank": 0, "sample": 3}` or `{"sample": "name"}`. Unknown members are errors. Either all operations apply or none.

A bank keeps hashes of the keys of its audio table, not the keys. `export-project` writes the hash of each entry, and the key where it is the name of the sample. Programmer instruments look their sound up in it: FMOD through `Studio::System::getSoundInfo`, OpenFmod by the name of the instrument unless the host gives a factory, which can call `System::CreateTableSound` with a key of its own.

| Operations | Members besides the object |
|---|---|
| `add-wave`, `set-wave`, `remove-wave` | `bank`, `sample`, `mode` (compressed, decoded, streaming) |
| `add-event` | `path`, `output`, `looped`, `nested_only`, `spatializer` (as in `add-spatializer`, makes it a 3D event), `instrument` (as in `add-instrument`), and those of `set-event` |
| `clone-event`, `remove-event`, `clear-timeline` | `path` for a clone |
| `set-event` | `output`, `max_instances`, `stealing`, `priority`, `cooldown_seconds`, `doppler_percent`, `min_distance`, `max_distance` |
| `add-spatializer`, `set-spatializer`, `remove-spatializer` | `attenuation` (linear_squared, linear, inverse, inverse_tapered), `min_distance`, `max_distance` |
| `set-audio-key`, `remove-audio-key` | `key` (or `hash`, as exported), `bank`, `sample` |
| `set-path`, `remove-path` | `target`, `path` |
| `add-instrument` | `wave` or `waves` (with `weight`), or `nested_event`, `command` or `programmer` (its name; these three are always asynchronous), `transition` (on its timeline), `start`, `length`, `async`, `parameter` (its sheet), `track`, `new_track`, and those of `set-instrument` and `set-playlist` |
| `set-instrument` | `volume_db`, `pitch_semitones`, `loop_count`, `probability`, `min_delay_ms`, `max_delay_ms`, `max_instances`, `stealing`, `source_offset`, `start_offset_percent`, `condition` (a list of `parameter`, `min`, `max`, `exclude_max`, `inverted`, or `stopping`: whether the event was told to stop), `match_any` |
| `set-nested-event`, `set-command` | `nested_event` (a path, or `event`, `parameters` with `parameter` and `value`, `snapshot_intensity`; where the parent event has the same parameter, that one drives the nested event); `command` (`kind`: stop_events, cut_events, set_parameter, add_to_parameter, start_event; `target`, `value`) |
| `set-instrument-wave` | `wave`; with `event` the region takes the length of the sound, with `ripple` later content follows |
| `move-instrument`, `resize-instrument`, `remove-instrument` | `start`; `length` (default: that of the sound), `ripple` |
| `add-playlist-entry`, `remove-playlist-entry`, `set-playlist-entry`, `set-playlist` | `wave`, `weight`, `index`; `play_mode` (0 in order, 1 random, 2 shuffled), `selection_mode` |
| `add-marker`, `set-marker`, `remove-marker` | `name`, `position`, `length` |
| `add-loop-region`, `loop-instrument`, `set-loop-region`, `remove-loop-region` | `start`, `length`, `region` |
| `add-transition`, `set-transition`, `remove-transition` | `start`, `end` (without it: a transition marker), `destination` (a marker; one with a `length` is a destination region), `probability`, `condition`, `match_any`, `quantization` (none, bars, eighth_notes), `quantization_interval`, `relative`, `inverted`, `magnet` (from anywhere outside the destination region; for a new one), `order` (of several at one position the first wins) |
| `set-transition-timeline`, `remove-transition-timeline` | `transition` (or a loop region), `length`, `source_length`, `destination_length`, `source_fades`, `destination_fades` (`track`, `points` from 0 to 1 over the transition timeline). Instruments go onto it by `add-instrument` with `transition` |
| `add-sustain-point`, `set-sustain-point`, `remove-sustain-point` | `position`, `new_position`, `condition`, `match_any` |
| `add-tempo-marker`, `set-tempo-marker`, `remove-tempo-marker` | `position`, `bpm`, `numerator`, `denominator` |
| `set-bus` | `volume_db`, `pitch_semitones`, `max_instances`, `stealing`, `parent` (the paths of the bus and of those below it follow) |
| `add-parameter`, `attach-parameter`, `set-parameter`, `remove-parameter` | `name`, `min`, `max`, `default`, `seek_speed`, `descending_seek_speed` (up to FEV 142), `labels` (from FEV 139) |
| `add-automation`, `set-automation`, `remove-automation` | `target`, `property` (see below), `parameter` (else the timeline), `points` (`position`, `value` in the units of the property, `tension`, `interpolation`) |

#### Effects, mixer, snapshots and modulators

| Operations | Members besides the object |
|---|---|
| `add-effect` | `bus`, `effect` (a name from the list below, or an effect that exists, which is then shared), `after_fader`, `index` on that side of the fader, `bypass`, `parameters` |
| `set-effect` | `effect`, `bypass`, `parameters` by name or number |
| `move-effect`, `remove-effect`, `split-effect` | `bus`, `effect` (sends and sidechains too, except for `split-effect`); `to` another bus, `after_fader`, `index` |
| `add-send`, `set-send` | `bus` and place as in `add-effect`, or `send`; `return`, `level_db`, `bypass` |
| `add-sidechain`, `set-sidechain` | `bus` and place, or `sidechain`; `compressors` that listen to it, `level_db` (from FEV 136). FMOD connects a sidechain within the mixer or within one event, not across |
| `add-bus` | `parent`, `name`, `return`, `children` (buses and events that play into it from now on), `volume_db`, `pitch_semitones`. Below a track or master track of an event it is a track without a name |
| `rename-bus`, `remove-bus` | `bus`, `name` |
| `add-vca`, `set-vca`, `remove-vca` | `name` or `vca`, `buses`, `volume_db` |
| `add-snapshot`, `set-snapshot` | `path` or `snapshot`, `blending` (else it overrides), `intensity` in percent, `priority` (higher is applied later), `entries` for a new one |
| `clone-snapshot`, `remove-snapshot` | `snapshot`, `path` |
| `set-snapshot-entry`, `remove-snapshot-entry` | `snapshot`, `target` in the mixer, `property`, `value` |
| `add-modulator`, `set-modulator`, `remove-modulator` | `target`, `property`, `kind` and its settings, or `modulator` |

```json
[
  {"op": "add-bus", "as": "sfx", "parent": "bus:/", "name": "Mod", "children": ["event:/SFX/Door"]},
  {"op": "add-effect", "as": "low", "bus": "$sfx", "effect": "lowpass", "parameters": {"cutoff": 4000}},
  {"op": "add-bus", "as": "room", "parent": "$sfx", "name": "Room", "return": true},
  {"op": "add-effect", "bus": "$room", "effect": "reverb", "parameters": {"decay_ms": 900, "dry_db": -80}},
  {"op": "add-send", "bus": "$sfx", "after_fader": true, "return": "$room", "level_db": -9},
  {"op": "add-snapshot", "as": "muffled", "path": "snapshot:/Muffled",
   "entries": [{"target": "$low", "property": "cutoff", "value": 400}]},
  {"op": "add-modulator", "target": "$muffled", "property": "intensity", "kind": "adsr", "attack_ms": 500, "peak": 100, "sustain": 100}
]
```

- **Effects**: `lowpass`, `highpass`, `simple_lowpass`, `simple_highpass`, `echo`, `gain`, `flange`, `distortion`, `limiter`, `parametric_eq`, `pitch_shifter`, `chorus`, `compressor`, `reverb`, `tremolo`, `three_eq`, `multiband_eq`, `panner` and, on buses of events, `spatializer`. `export-project` shows the names and values of their parameters; ranges are checked. `it_lowpass`, `it_echo`, `normalize`, `delay`, `convolution_reverb` and `channel_mix` can be edited where a bank has them. Plugin effects can be moved, shared, split, bypassed and removed, but their parameters are not known. FMOD plays `parametric_eq`, OpenFmod does not yet.
- FMOD Studio puts a **preset** on many buses as one effect. A change applies to all of them; `split-effect` first gives one bus its own copy. An automated effect cannot be split.
- **Properties** for `add-automation` and `add-modulator`: `volume` and `pitch` of tracks and instruments, `fade`, `start_offset` and `spawn_rate` of instruments, `level` of a send, every numeric parameter of an effect by its name, `amount`, `depth`, `rate` and `phase` of a modulator, `min_distance` and `max_distance` of an event (from FEV 137), `intensity` of a snapshot. With `"entry": <target>` the property is that of an entry of the snapshot. FMOD Studio's own curve mapping is written where it is known; a few parameters get one of ours, which plays the same.
- **Modulators**: `adsr` (`initial`, `peak`, `sustain`, `final`, `attack_ms`, `hold_ms`, `decay_ms`, `release_ms`, `attack_shape`, `decay_shape`, `release_shape`), `random` (`amount`), `oscillator` (`waveform` sine, square, triangle, saw_up, saw_down, noise_step or noise_smooth, `rate` in Hz, `tempo_sync`, `depth`, `phase`, `direction`), `follower` (`sidechains` it listens to, `amount`, `min_db`, `max_db`, `attack_ms`, `release_ms`, `rms`) and, from FEV 143, `seek` on the `value` of a parameter (`ascending`, `descending`, `asymmetric`). Levels and amounts are decibels on a volume, else percent of the range of the property's curve. In the mixer only followers are allowed.
- Buses of the mixer, VCAs and snapshots need the strings bank, since their paths change with them. What is still used cannot be removed, also when a bank given by `--with` uses it. An object that several banks contain, such as a snapshot, has to be changed in each of them alike.

### 10. `add-event`
Adds an event that plays a sample of the bank, or a WAV that it first adds as a new sample (`--wav` instead of `--sample`; `--name`, `--quality` and `--sound-bank` as needed). `--like` clones an event first, with its mix, limits and distances, and replaces what is on its timeline.

```bash
openfmod-bank add-event <input.bank> <output.bank> --path event:/Mod/Horn --sample horn_01 \
  [--output bus:/SFX] [--like event:/SFX/Bell] [--looped] [--volume -3] \
  --strings Master.strings.bank --strings-out Master.new.strings.bank [--with <other.bank> ...]

# A new sound and its event in one step
openfmod-bank add-event Sounds.bank Sounds.new.bank --path event:/Mod/Horn --wav horn.wav --like event:/SFX/Bell \
  --strings Master.strings.bank --strings-out Master.new.strings.bank
```

### 11. `extract`
Writes every sample of a `.bank` or `.fsb` to `<folder>/bank<N>/<sample name>.wav` at its native rate, with `manifest.json` beside them: sample order, names, files, rate, channels, frames, peak, loop, cues (sync points) and a hash of the audio. File names are sanitised and made unique. A folder that already has a manifest is only overwritten with `--force`.

```bash
openfmod-bank extract <input.bank|input.fsb> <folder> \
  [--format pcm16|float] [--force] [--key <key> | --key-file <file>]
```

### 12. `rebuild`
Makes a new file from the original and the edited folder. Only samples whose audio changed are encoded; all others keep their encoded bytes and metadata, and all chunks but the sounds are copied. Without an edit the output is byte-identical to the original.

```bash
openfmod-bank rebuild <original.bank|original.fsb> <folder> <output> \
  [--format vorbis|pcm16|fadpcm|float|pcm8|pcm24|pcm32] [--quality 30] \
  [--no-loops] [--no-cues] [--no-names] [--no-peaks] [--key <key> | --key-file <file>]
```

Edits:
- **Audio:** overwrite a WAV. Length, sample rate and channel count may change. The sample keeps its name, loop and cues, which must fit the new length, and its peak is measured anew. Event timelines are not changed; a warning names samples whose duration did.
- **Metadata:** change `name`, `loop` (`{"begin", "end"}`, both included, or `null`), `cues` or `peak` in the manifest. `rate`, `channels` and `frames` only inform.
- **New sample:** append an entry with a `file` and no `index` after the others. It is encoded with the codec of its sound bank.
- **New sound bank:** append `{"codec": "fadpcm", "samples": [...]}` without an `index` to `banks`, for samples that need another codec. Give new samples an event with `add-event --sample <name>` or `edit-bank`.
- **Removal:** delete a sample's entry. This fails while a wave of the bank uses it. Waves follow samples that move.
- **Codec:** `--format`, or another `codec` in the manifest, encodes all samples of a sound bank again, from the original where the WAV did not change. FMOD's own runtime opens `vorbis`, `fadpcm` and `pcm16` banks, but not the other formats.

---

## C++ SDK APIs (MIT Licensed)

| Header | Functions / Types | Purpose |
|---|---|---|
| `OpenFmod/Sound/Bank.hpp` | `CodecId`, `CodecName`, `ReadBank` | Parse FSB5 v1 (`PCM8`, `PCM16`, `PCM24`, `PCM32`, `PCMFLOAT`, `IMAADPCM`, `VORBIS`, `FADPCM`) |
| `OpenFmod/Sound/Decode.hpp` | `Sound::DecodeSample` | Decode any supported FSB5 sample to normalized interleaved float PCM |
| `OpenFmod/Sound/Writer.hpp` | `Sound::WriteFsb5Pcm16`, `Sound::WriteFsb5Float`, `Sound::WriteFsb5Vorbis`, `Sound::WriteFsb5` | Encode valid FSB5 v1 banks (with metadata, names, Vorbis Type-11 CRC32 + seek tables) |
| `OpenFmod/Sound/Editor.hpp` | `Sound::BankEditor` | Replace, add, remove, rename and convert the samples of an FSB5 bank, and edit loops, cues and peaks; the rest stays as encoded |
| `OpenFmod/Sound/Encryption.hpp` | `Sound::DecryptFsb5`, `Sound::EncryptFsb5` | FSB5 encryption with a known key |
| `OpenFmod/Bank/SoundEditor.hpp` | `Bank::SoundEditor`, `Bank::DecryptSounds` | Edit all sound banks of a `.bank` or `.fsb` file and add new ones |
| `OpenFmod/Bank/Catalog.hpp` | `Bank::WriteCatalog`, `Bank::WriteStringsBank` | Compile `(Guid, Path)` tables into `STDT` Radix Trie payloads and `.strings.bank` files |
| `OpenFmod/Bank/Patcher.hpp` | `Bank::PatchSounds`, `Bank::PatchBankSnd` | Replace and add FSB5 sub-banks in existing `.bank` files, with one or several `SND ` chunks |
| `OpenFmod/Bank/Builder.hpp` | `Bank::WriteSimpleBank` | Build standalone playable FEV v134–v143 `.bank` files from scratch, in the shape that FMOD itself loads |
| `OpenFmod/Bank/Document.hpp` | `Bank::Document` | A bank as an editable chunk tree that keeps every byte it is not asked to change |
| `OpenFmod/Bank/DocumentEditor.hpp` | `Bank::DocumentEditor` | Typed edits of events, instruments, timelines, transitions, audio tables, effects, buses, VCAs, snapshots, modulators, parameters, automation, waves and paths, checked on saving |
| `OpenFmod/Bank/Effects.hpp` | `Bank::GetEffects`, `Bank::FindEffect` | Names, ranges and defaults of the parameters of FMOD's built-in effects |
| `OpenFmod/Bank/AudioTable.hpp` | `Bank::HashAudioKey`, `Bank::ReadAudioTable`, `Bank::WriteAudioTable` | The table that leads from the keys of programmer sounds to samples |
| `OpenFmod/Bank/DocumentJson.hpp` | `Bank::ExportProject`, `Bank::ApplyOperations` | The same as JSON |
| `OpenFmod/Bank/Inspector.hpp` | `Bank::FormatGuid`, `Bank::ParseGuid`, `Bank::InspectBank` | Mixed-endian FMOD GUID conversion & structured JSON inspection |
