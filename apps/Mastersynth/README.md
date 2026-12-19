# Mastersynth

Mastersynth is a virtual pipe organ that synthesizes every pipe. It builds on Masterpiece and shares most of its code: organ model, stops, couplers, combinations, MIDI, console, reverb and audio output. Its own part is the organ synth engine, which replaces the samples.

## Playing

1. Unpack the archive and start `Mastersynth` (`Mastersynth.exe` on Windows).
2. Open a disposition from `data` with File > Open. Symphonic opens at first start.
3. Draw stops with the mouse and play from a MIDI keyboard: pedal on channel 1, manuals on channels 2 to 4.

Mastersynth keeps its settings and expanded organs in its own folder: `%APPDATA%\Mastersynth` on Windows, `~/.config/Mastersynth` on Linux.

## Synthesis

- **Additive pipes**: up to 48 harmonics per pipe; their levels come from measurements of the Bureå Church organ sample set by Lars Palo (`data/measured-pipes.json`, CC BY-SA 2.5 SE, see `data/ATTRIBUTION.md`).
- **Pipe speech**: per-harmonic build-up, chiff, wind noise, onset overshoot, onset pitch glide (`data/speech.json`).
- **Living tone**: slow level and pitch drift.
- **Voicing rules**: by class, footage and stop type (`data/stop-types.json`, `data/styles.json`).
- **Reverb**: a synthetic room, on by default, and impulse response files. The program writes the room (`room-synthetic.wav`) into its data folder on the first start; a `data/room-synthetic.wav` beside the program takes its place.

## Dispositions

The format is GrandOrgue's `.organ`, with three extra keys in a `[RankNNN]` section. A rank with `StopType` has no `Pipe` lines: the synth voices its pipes.

| Key | Meaning |
| --- | --- |
| `StopType=<type>` | Stop type from `data/stop-types.json` |
| `Footage=<feet>` | Pitch of the rank when it differs from the type's |
| `LevelDb=<dB>` | Level of the rank, added to its `Gain` |

Everything else (manuals, pedal, windchests, enclosures, couplers, tremulants, divisionals, combinations, panels) goes to Masterpiece's GrandOrgue loader unchanged. Mastersynth expands each `data/*.synth.organ` at first start, and again after each change, into its settings folder and opens that copy.

## Build

CMake 3.25+, Ninja and a C++20 compiler (MSVC 19.4x or later, GCC 12 or later). From the repository root:

```
cmake -S apps/Mastersynth -B build/mastersynth -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build/mastersynth --target Mastersynth
```

The build reads Masterpiece's `apps/MasterpieceApp/Main.cpp` and `src/mp_sampler/VoiceEngine.cpp` and changes copies in the build folder; the Masterpiece sources stay untouched. `ms-presettest` checks that every disposition expands.
