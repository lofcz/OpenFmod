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

## CLI Reference (All 7 Subcommands)

### 1. `inspect`
Inspects a `.bank`, `.strings.bank`, or raw `.fsb` (`FSB5`) file and dumps its RIFF/`FEV ` chunk tree, catalog (`GUID -> path`), events, buses, parameters, waves, and FSB5 sub-sound metadata as JSON.

```bash
openfmod-bank inspect <input.bank|input.strings.bank|input.fsb>
```

### 2. `unpack`
Decodes all FSB5 sub-sounds (PCM8, PCM16, PCM24, PCM32, PCMFLOAT, IMA-ADPCM, FADPCM, Vorbis) from a `.bank` or `.fsb` into 16-bit PCM `.wav` files.

```bash
openfmod-bank unpack <input.bank|input.fsb> <output_dir> \
  [--rate 48000 | --native-rate] [--bank <idx>] [--limit <n>]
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
  [--format vorbis|pcm16|float] [--quality 30] [--version 143] [--bank-guid {guid}]
```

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

---

## C++ SDK APIs (MIT Licensed)

| Header | Functions / Types | Purpose |
|---|---|---|
| `OpenFmod/Sound/Bank.hpp` | `CodecId`, `CodecName`, `ReadBank` | Parse FSB5 v1 (`PCM8`, `PCM16`, `PCM24`, `PCM32`, `PCMFLOAT`, `IMAADPCM`, `VORBIS`, `FADPCM`) |
| `OpenFmod/Sound/Decode.hpp` | `Sound::DecodeSample` | Decode any supported FSB5 sample to normalized interleaved float PCM |
| `OpenFmod/Sound/Writer.hpp` | `Sound::WriteFsb5Pcm16`, `Sound::WriteFsb5Float`, `Sound::WriteFsb5Vorbis` | Encode valid FSB5 v1 banks (with metadata, names, Vorbis Type-11 CRC32 + seek tables) |
| `OpenFmod/Bank/Catalog.hpp` | `Bank::WriteCatalog`, `Bank::WriteStringsBank` | Compile `(Guid, Path)` tables into `STDT` Radix Trie payloads and `.strings.bank` files |
| `OpenFmod/Bank/Patcher.hpp` | `Bank::PatchBankSnd` | In-place `SND `/`SNDH` FSB5 sub-bank replacement in existing `.bank` files |
| `OpenFmod/Bank/Builder.hpp` | `Bank::WriteSimpleBank` | Build standalone playable FEV v139–v143 `.bank` files from scratch |
| `OpenFmod/Bank/Inspector.hpp` | `Bank::FormatGuid`, `Bank::ParseGuid`, `Bank::InspectBank` | Mixed-endian FMOD GUID conversion & structured JSON inspection |
