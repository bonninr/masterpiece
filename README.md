<p align="center">
  <img width="800" alt="Jehmlich Organ Composit in Masterpiece" src="manual/src/images/console-composite.jpg" />
</p>
<p align="center"><sub><a href="https://hauptwerk-augustine.info/Jehmlich_composite.php">Jehmlich Organ Composit</a>, Augustine's Virtual Organs (<a href="https://hauptwerk-augustine.info/Completely_free_samples.php">free samples</a>)</sub></p>

### High-performance pipe organ sampler for Hauptwerk, GrandOrgue and jOrgan sample sets.

[![ko-fi](https://ko-fi.com/img/githubbutton_sm.svg)](https://ko-fi.com/openpipesorg)

https://github.com/user-attachments/assets/f9e38610-aaf4-4b95-8d1c-e8f7f04b7d77

<!-- hero: the demonstration clip goes on the next line, as a github.com/user-attachments URL -->
**[Watch the demonstration](https://masterpieceorgan.com/#hear)** — thirty-three works on nine organs, recorded from the application's own output · [programme and credits](ATTRIBUTION.md#music)  
**[Watch "New tested instruments"](https://masterpieceorgan.com/#hear-2)** — thirty works on fifteen organs, filmed from the running console · [programme and credits](https://masterpieceorgan.com/attribution-2.html)

[![Windows](https://img.shields.io/badge/Download-Windows%20installer-0078D6?logo=windows&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-windows-setup.exe)
[![macOS Apple silicon](https://img.shields.io/badge/Download-macOS%20Apple%20silicon-000000?logo=apple&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-macos-arm64.zip)
[![macOS Intel](https://img.shields.io/badge/Download-macOS%20Intel-000000?logo=apple&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-macos-x86_64.zip)
[![Debian and Ubuntu](https://img.shields.io/badge/Download-Debian%20%2F%20Ubuntu%20.deb-A81D33?logo=debian&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-linux-amd64.deb)
[![Raspberry Pi 64-bit](https://img.shields.io/badge/Download-Raspberry%20Pi%2064--bit%20.deb-A22846?logo=raspberrypi&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-linux-arm64.deb)
[![Raspberry Pi 32-bit](https://img.shields.io/badge/Download-Raspberry%20Pi%2032--bit%20.deb-A22846?logo=raspberrypi&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-linux-armhf.deb)
[![Flatpak](https://img.shields.io/badge/Download-Linux%20Flatpak-4A86CF?logo=flatpak&logoColor=white)](https://github.com/bonninr/masterpiece/releases/download/v0.10.0/masterpiece-0.10.0-linux-x86_64.flatpak)

Portable archives for every platform are on the
[releases page](https://github.com/bonninr/masterpiece/releases/latest), and
the plugins have archives of their own for Windows, macOS and Linux. The
[manual](https://masterpieceorgan.com/docs/) covers installing and every setting.

[![build](https://github.com/bonninr/masterpiece/actions/workflows/build.yml/badge.svg)](https://github.com/bonninr/masterpiece/actions/workflows/build.yml)
[![release](https://img.shields.io/github/v/release/bonninr/masterpiece?include_prereleases&label=release&color=c8a97e)](https://github.com/bonninr/masterpiece/releases)
[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](https://en.cppreference.com/w/cpp/20)
[![JUCE 9](https://img.shields.io/badge/JUCE-9-8DC63F?logo=juce&logoColor=white)](https://juce.com/)
[![CMake](https://img.shields.io/badge/CMake%20%2B%20Ninja-064F8C?logo=cmake&logoColor=white)](https://cmake.org/)
[![platforms](https://img.shields.io/badge/Windows%20%7C%20macOS%20%7C%20Linux%20%7C%20Raspberry%20Pi-555?logo=linux&logoColor=white)](#building)
[![formats](https://img.shields.io/badge/Standalone%20%7C%20VST3%20%7C%20LV2%20%7C%20AU-6b4f9e)](#building)
[![licence](https://img.shields.io/badge/licence-GPL--3.0--only-blue)](LICENCE)

---

Masterpiece plays sampled pipe organs from Hauptwerk, GrandOrgue and jOrgan
sample sets. It draws each instrument's own console and plays it from the
mouse, a MIDI keyboard or a full console. Independent implementation in C++20
and JUCE, licensed GPL-3.0-only.

- **Formats:** standalone application, VST3 and LV2 plugins, Audio Unit on macOS
- **Systems:** Windows, macOS (Apple silicon and Intel), Linux, Raspberry Pi
  (64- and 32-bit), Android, iPhone and iPad
- **Tested sets:** more than 100 published sample sets, from 9-register
  Flentrop to Nancy's 65 stops on four manuals; **55** jOrgan dispositions

## Features

**Sample sets**
- **Hauptwerk:** reads full and compact definitions directly
- **GrandOrgue:** converts `.organ` definitions on load, console included;
  reads MIDI mappings, pistons and voicing from GrandOrgue's settings file
- **jOrgan:** `.disposition` files with SoundFonts (`.sf2`, `.sfArk`) and skins
- **Packages:** plays RAR 4 and 5 (solid, multi-part, multi-volume) and `.orgue`
  in place; reads patches and split sets with their main archive
- **Installer:** Open window with favourites, recent and installed organs;
  package installation with free space; component upgrades
- **Samples:** WAV and WavPack at any rate; optional conversion to device rate
- **Licensed sets:** load once you confirm the licence
- **Test organ:** simple synthetic organ, generated automatically, for audio and MIDI tests

**Console**
- **Artwork:** drawstops, keys, pedals, shoes, jamb pages; up to ten panels and several view sizes
- **Switch network:** couplers, sub- and super-octaves, unison off, reversible
  pistons, crescendo and alternate ranks, all through set's own wiring
- **Stop list:** stops by division, for sets with many jambs or a text-only console
- **Windows:** any page in its own window, per organ; Couplers, Tuner and Metronome windows

**Sound**
- **Pipe model:** attack, crossfaded sustain loop, release by key-hold time
- **Wind model:** solves chests, bellows and valves as one system; pressure, pitch
  and level follow the registration
- **Tremulants:** recorded waveforms; rate and depth drift; per pipe and per chest
- **Enclosures:** level and filter per box
- **Voices:** Hermite interpolation; 725 voices a processor thread (at least
  1,536); steals longest-fading releases first
- **Vector engine:** AVX2, SSE2 or NEON, 3 to 5 times faster on 512 voices, on by default

**Outputs and mixer**
- **Outputs:** up to **64**; routes ranks by division, by perspective or one by one
- **Mixer:** fader, meter, mute and solo per division and output
- **Tone:** Output EQ, Division EQ, crossover with typed frequencies (`80`, `1.2k`), speaker groups
- **Rooms:** convolution reverb with an impulse response per output

**Memory and loading**
- **Sample formats:** 24-bit (bit-identical to the files), 20-bit or 16-bit;
  folds stereo to mono on request
- **Streaming:** streams release tails from disk through per-voice ring buffers;
  keeps the first second or 25, 50 or 75% of each release in memory
- **Partial loads:** leaves out stops, perspectives or single ranks, with their tremulant ranks
- **Sample cache:** second load reads one cache file
- **Memory limit:** 80% of RAM by default; load stops at the limit and names the setting to change
- **Portable copy:** organ plays after you delete its installation files

**Combinations and registration**
- **Combinations:** generals in levels of 1 to 10, divisionals per manual,
  General Cancel, 999-frame sequencer, on any organ beside its own pistons
- **Names:** for generals, divisionals and combination sets, per organ
- **Crescendo:** **32** steps for organs that lack a staged crescendo
- **Divisionals:** learn once, play on every organ

**Tuning**
- **Temperaments:** organ's own, equal, Werckmeister III, Kirnberger III,
  Vallotti, Young II, quarter-comma meantone, Pythagorean, Silbermann
  sixth-comma; Scala `.scl` files
- **Pitch:** in Hz (415, 440, 442 one click away); transposer ±12 semitones
- **Voicing:** level, tuning, EQ, pan and width per rank and per pipe, with A/B sets

**MIDI and consoles**
- **Inputs:** all at once, each on a manual by channel; key range, transpose,
  velocity window, short octaves, debounce, split keyboards
- **MIDI learn:** drawstops, pistons, shoes, pages, sequencer and transposer;
  learns a manual's tabs in turn
- **MIDI feedback:** sends lamps and displays back to the console;
  jamb text over system exclusive; messages on organ load and unload
- **Melody split:** plays the top note of a chord as solo on its own manual
- **Virtual input:** on macOS and Linux

**Recording and practice**
- **Score player:** repeats, endings, D.C., D.S. and ornaments; jump marks; mutes
  a staff for playing along; settings per score
- **MIDI recording:** records notes, stops and shoes; replays them through another registration
- **Audio recording:** alongside; metronome in the organ's own audio stream

## Limitations

- **Encrypted samples:** Masterpiece skips `.hbw` and `.hbx` and lists them in the load report
- **Divisional couplers:** the GrandOrgue import skips them

## Measured

Friesach, 44 stops, 17 GB, 12,148 files ([method and full figures](PERFORMANCE.md)):

| Resident format | Memory |
|---|---|
| 32-bit float | 21.6 GB |
| 24-bit | 16.2 GB |
| 16-bit, releases streamed | 4.65 GB |
| 16-bit mono, releases streamed | 2.33 GB |

Opening: 77.1 s at 32-bit float, 25.9 s at 16-bit mono streamed, 18.9 s from the
sample cache.
Streaming assumes SSD-class storage; the status line says when a disk falls behind.

## Tested organs

Each set below is a separate, freely published library: 23 by
[Piotr Grabowski](https://piotrgrabowski.pl/), 14 by
[Augustine's Virtual Organs](https://hauptwerk-augustine.info/). Full credits
in [ATTRIBUTION.md](ATTRIBUTION.md).

<details>
<summary>Screenshots of all 37</summary>

| | |
|:--:|:--:|
| **Lipiny** — a historic case, drawstops lettered in Fraktur | **Melcer Chamber Music Hall** |
| ![Lipiny](screenshots/Lipiny.jpg) | ![Melcer](screenshots/MelcerChamberMusicHall.jpg) |
| A. Volkmann, 1898 · 25 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/lipiny/) | chamber organ · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/melcer-chamber-music-hall/) |
| **Azzio** | **Kraków, St. John Cantius** |
| ![Azzio](screenshots/Azzio.jpg) | ![Kraków](screenshots/CracowStJohnCantius.jpg) |
| Mascioni, 2016 · 12 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/azzio/) | 40 stops, three manuals · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/cracow-st-john-cantius/) |
| **Długa Kościelna** | **Raszczyce** |
| ![Długa Kościelna](screenshots/DlugaKoscielna.jpg) | ![Raszczyce](screenshots/Raszczyce.jpg) |
| 22 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/dluga-koscielna/) | Vermeulen, 1965 · 21 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/raszczyce/) |
| **Strassburg** | **Friesach** — three manuals, jambs on their own pages |
| ![Strassburg](screenshots/Strassburg.jpg) | ![Friesach](screenshots/Friesach.jpg) |
| C. Werner, 1743 · 20 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/strassburg/) | Eisenbarth, 2000 · 44 stops · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/friesach/) |
| **Nancy** — four manuals; the keys are part of the photograph, and the drawstops are colour-coded by division | **Lemmer** — a Flentrop under the saints, with the recording perspective on the case |
| ![Nancy](screenshots/Nancy.jpg) | ![Lemmer](screenshots/Lemmer.jpg) |
| 65 stops, four manuals · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/nancy/) | Flentrop, 1977–78 · 9 registers · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Lemmer.php) |
| **Giubiasco** | **Alessandria** — pipes reached through pallet switches |
| ![Giubiasco](screenshots/Giubiasco.jpg) | ![Alessandria](screenshots/Alessandria.jpg) |
| complete set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/giubiasco/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/alessandria/) |
| **Pinerolo** | **Ermelo** |
| ![Pinerolo](screenshots/Pinerolo.jpg) | ![Ermelo](screenshots/Ermelo.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/pinerolo/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/ermelo/) |
| **Święta Lipka** — pipes reached through pallet switches | **Nitra** |
| ![Święta Lipka](screenshots/SwietaLipka.jpg) | ![Nitra](screenshots/Nitra.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/swieta-lipka/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/nitra/) |
| **Erfurt-Büßleben** | **Erfurt, Predigerkirche** — pipes reached through pallet switches |
| ![Erfurt-Büßleben](screenshots/ErfurtBussleben.jpg) | ![Erfurt, Predigerkirche](screenshots/ErfurtPredigerkirche.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/erfurt-bussleben/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/erfurt-predigerkirche/) |
| **Obervellach** | **Düren** |
| ![Obervellach](screenshots/Obervellach.jpg) | ![Düren](screenshots/Duren.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/obervellach/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/duren/) |
| **Chorzów, St Hedwig of Silesia** | **Goch** |
| ![Chorzów, St Hedwig of Silesia](screenshots/Chorzow.jpg) | ![Goch](screenshots/Goch.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/chorzow-sw-jadwiga-slaska/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/goch/) |
| **Oloron-Sainte-Marie** | **Bégard** |
| ![Oloron-Sainte-Marie](screenshots/OloronSainteMarie.jpg) | ![Bégard](screenshots/Begard.jpg) |
| demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/oloron-sainte-marie/) | demonstration set · [sample set by Piotr Grabowski](https://piotrgrabowski.pl/begard/) |
| **Nagyrákos** — an Angster organ | **Hungarian village organs** — the organs of two village churches in one set |
| ![Nagyrákos](screenshots/AngsterNagyrakos.jpg) | ![Hungarian village organs](screenshots/HungarianVillage.jpg) |
| Angster, 1938 · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Angster_Nagyrakos.php) | composite set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Hungarian_village.php) |
| **Zalalövő** — a modern baroque organ | **Császár** — a Luber organ |
| ![Zalalövő](screenshots/Zalalovo.jpg) | ![Császár](screenshots/LuberCsaszar.jpg) |
| Aquincum · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Zalalovo.php) | F. X. Luber, 1793 · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Luber_Csaszar.php) |
| **Vasvár, Dominican church** | **Kézdimartonfalva** — a Dutch harmonium |
| ![Vasvár, Dominican church](screenshots/Vasvar.jpg) | ![Kézdimartonfalva](screenshots/DutchHarmonium.jpg) |
| demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Vasvar.php) | harmonium · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Dutch_harmonium.php) |
| **Szombathely** — an Eule organ | **Hajós** — an Angster organ |
| ![Szombathely](screenshots/EuleSzombathely.jpg) | ![Hajós](screenshots/AngsterHajos.jpg) |
| Eule · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Eule_Szombathely.php) | Angster · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Angster_Hajos.php) |
| **Székesfehérvár, Franciscan church** — a Mauracher organ | **Székesfehérvár, Cistercian church** — an Angster organ |
| ![Székesfehérvár, Franciscan church](screenshots/MauracherSzekesfehervar.jpg) | ![Székesfehérvár, Cistercian church](screenshots/AngsterCistercian.jpg) |
| Mauracher · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Mauracher_Fehervar.php) | Angster · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Angster__Cistercian.php) |
| **Ják Abbey** — an Angster organ | **Monor, Reformed church** — a Rieger organ |
| ![Ják Abbey](screenshots/AngsterJak.jpg) | ![Monor, Reformed church](screenshots/RiegerMonor.jpg) |
| Angster, 1902 · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Angster_Jak.php) | Rieger · demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Rieger_Monor.php) |
| **Budapest, Church of the Holy Spirit** |  |
| ![Budapest, Church of the Holy Spirit](screenshots/HolySpiritBudapest.jpg) |  |
| demonstration set · [sample set by Augustine's Virtual Organs](https://hauptwerk-augustine.info/Holy_Spirit.php) |  |

</details>

## Installing

| System | Oldest version |
|---|---|
| Windows | Windows 10, version 1607 |
| macOS, Apple silicon | macOS 11 |
| macOS, Intel | macOS 10.15 |

**Windows.** `masterpiece-<version>-windows-setup.exe` installs with a Start
menu entry; the portable `.zip` runs from any folder. The VST3 and LV2 plugins
are in `masterpiece-<version>-plugins-windows.zip`, in its `VST3` and `LV2`
folders.

**Debian, Ubuntu, Raspberry Pi OS.**

```
sudo apt install ./masterpiece-0.10.0-linux-amd64.deb     # PC
sudo apt install ./masterpiece-0.10.0-linux-arm64.deb     # Raspberry Pi OS, 64-bit
sudo apt install ./masterpiece-0.10.0-linux-armhf.deb     # Raspberry Pi OS, 32-bit
```

Runs as `masterpiece`. The VST3 and LV2 plugins for the PC are in
`masterpiece-<version>-plugins-linux-x86_64.tar.gz`.

**Other Linux distributions.** The Flatpak bundle runs on any x86-64
distribution with Flatpak installed; it uses the freedesktop 25.08 runtime,
which Flatpak installs with it when it is not there yet:

```
flatpak install --user ./masterpiece-0.10.0-linux-x86_64.flatpak
flatpak run io.github.bonninr.Masterpiece
```

The `.tar.gz` archives hold the same program in a `Masterpiece` folder.

**macOS.** Move `Masterpiece.app` to Applications. The build is unsigned; if
Gatekeeper reports it as damaged, run
`xattr -cr /Applications/Masterpiece.app` and open it with right-click, Open.
The Audio Unit and VST3 plugins are in
`masterpiece-<version>-plugins-macos-arm64.zip` and `-plugins-macos-x86_64.zip`.

**Android, iPhone and iPad.** The `.apk` and `.ipa` on the releases page are
installed directly; see the [0.7.0 release notes](https://github.com/bonninr/masterpiece/releases/tag/v0.7.0).

## Running

**Open** takes a definition, a GrandOrgue `.organ` file, or a RAR or `.orgue`
package. File managers offer *Open with Masterpiece*; `Masterpiece <file>`
does the same from a terminal.

| Option | |
|---|---|
| `--odf <file>` | Load this organ at startup |
| `--gui-only` | Draw the console only, silent, in a second or two |
| `--log <file>` | Write a log, with load timings |
| `--log-midi` | Log every MIDI message and where it went |
| `--record-midi <file>` | Record the session, saved on quit |
| `--play-midi <file>` | Play a MIDI file through the organ |
| `--virtual-midi [name]` | Publish a MIDI input (macOS, Linux) |

All options: `Masterpiece --help` and [COMMAND-LINE.md](COMMAND-LINE.md).
Each session writes `masterpiece.log` in the settings folder; attach it to bug reports.

**Audio on Windows:** WASAPI exclusive or ASIO for low latency; shared mode adds
noticeable delay. **On Linux:** ALSA and JACK (including PipeWire's JACK);
JACK is listed when a JACK library is installed.

## Building

C++20 (MSVC 2022, GCC 12+, Clang 14+), CMake 3.22+, Ninja. JUCE, pugixml and
the archive libraries are fetched by CMake.

- **Debian, Ubuntu, Raspberry Pi OS:**
  ```bash
  sudo apt-get install -y build-essential git cmake ninja-build pkg-config \
    libasound2-dev libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev \
    libxcomposite-dev libfreetype6-dev libfontconfig1-dev libglu1-mesa-dev \
    mesa-common-dev libxi-dev libjack-jackd2-dev
  ```
- **macOS:** `xcode-select --install`, then `brew install cmake ninja`.
- **Windows:** Visual Studio 2022 Build Tools with *Desktop development with
  C++*; build from the *x64 Native Tools* prompt.

```bash
cmake --preset dev
cmake --build --preset dev
```

CI presets: `ci-linux`, `ci-macos`, `ci-windows`, `ci-linux-arm` (32-bit
Raspberry Pi cross-build).

**Tests** run on the small organs in `tests/fixtures`, in seconds:

```
cmake --build --preset dev --target mp_tests
build/dev/tests/mp_tests --no-perf
```

**Releasing:** `cmake/set-version.sh <version>`, merge, then tag `v<version>`;
the release workflow builds and publishes every platform.

## Layout

```
mp_core      definition loader, GrandOrgue import, validator, temperaments
mp_sampler   voice engine, release streaming
mp_control   key flow, couplers, switch network, pistons, stepper, crescendo, wind
mp_archive   RAR and .orgue packages, read in place
mp_dsp       enclosure filters, tremulant modulation
mp_audio     audio processor, sample storage, cache, routing
mp_ui        console, settings, MIDI learn
```

`mp_core`, `mp_sampler`, `mp_control` and `mp_archive` are plain C++20 and
pugixml, so the musical path is tested against synthesised tones.

## Credits

Written with four projects as references:
[GrandOrgue](https://github.com/GrandOrgue/GrandOrgue) (voice engine, release
crossfades), [OdfEdit](https://github.com/GrandOrgue/OdfEdit) (the definition
format), [rusty-pipes](https://github.com/dividebysandwich/rusty-pipes) (samples,
loops, file formats) and [HISE](https://github.com/christophhart/HISE)
(streaming through per-voice buffers). Sample sets and MIDI sequences:
[ATTRIBUTION.md](ATTRIBUTION.md).

## Licence

GPL-3.0-only, with an additional permission for combining it with JUCE under
its own licence: [`LICENCE`](LICENCE), [`COPYING`](COPYING).
Contributing: [`CONTRIBUTING.md`](CONTRIBUTING.md).

The Windows build includes ASIO support, used under the GPL option of the
Steinberg ASIO SDK. ASIO is a trademark of Steinberg Media Technologies GmbH.
Hauptwerk is a trademark of its owner. Masterpiece is an independent project.
