# Memory, loading and streaming

This page explains how Masterpiece holds an organ in memory, what each loading choice costs and saves, and how loading, compression, the sample cache, release streaming, the memory limit and the voice pool fit together. Use it to decide the settings on **Sample loading**, **Performance** and **General** in the settings window and on the **Load** and **Stops, ranks and perspectives** pages of Organ settings, to read the memory figures Masterpiece shows, and to understand a load that stops for memory or a stream that falls behind. [Small, medium and large organs](sizing.md) turns these mechanisms into recommended settings per computer.

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/A6gjveVJ_SA?rel=0" title="Tutorial 13: Memory and performance" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

## Where the settings are

The settings on this page are in these places.

| Place | What it holds |
|---|---|
| **Settings > Sample loading...** | **Memory**, **Sound**, **Releases from disk** and its hold, **Short releases**, **Preload**, **Bits per sample**, **Sample rate**, **Notes loaded**, **Releases**, **Release length**, **Tail cutoff**, **Release buffer** and **Compression in memory**. One copy for all organs, or one of an organ's own. |
| **Organ > Loading > Load...** | **Extra couplers**, **Notes loaded**, **Keep a portable copy of this organ**, **Organ cache** and **Organ folder**. Saved per organ. |
| **Stops, ranks and perspectives** tab of the same window | Which stops, perspectives and ranks are loaded, with a memory estimate per entry. Saved per organ. |
| **Performance** tab of the settings window (**Settings > Performance...**) | **Performance**, **Faster audio engine**, **Real-time render threads**, **Render on every logical processor**, **Bind render threads to processors**, **Render threads**, **Quick sleep**, **Full processor speed**, **Memory limit**, **Polyphony limit** and **Automatic limit**. The same for every organ. |
| **General** tab of the settings window (**Settings > General...**) | **Sample cache**, **Cache saving**, **Cache folder** with **Delete all caches**, **Play while loading** and the settings under it, and **Click at each 10% while loading**. The same for every organ. |

The **Diagnostics** tab of the settings window (also **Help > Diagnostics...**) reports the cache folder and the cache files.

The **Display mode** box on the General tab decides how much of this is shown. In **Simple** mode the Sample loading page shows **Memory**, **Sound**, **Releases from disk** and **Short releases**, the Performance tab shows the **Performance** box, and the General tab shows **Sample cache** and **Cache saving**; **Custom** in the **Memory** and **Performance** boxes is greyed out. **Standard** adds the settings players change most, **Advanced** shows every one, each setting of a preset indented under it. **More** at the foot of a page shows the settings of the next mode there.

![The Sample loading page](../images/general-sample-loading.png)

The choices take effect in four ways.

| Group | Takes effect |
|---|---|
| **Memory**, **Short releases**, **Bits per sample**, **Preload**, **Sample rate**, **Notes loaded**, **Releases**, **Release length**, release streaming, its hold and **Release buffer**, **Sound**, **Compression in memory**, stops, perspectives and ranks left out | At the next organ load. The button **Load the organ to apply** in **Organ > Loading > Load...** loads the organ at once; it reads **Load the organ** while nothing is waiting. |
| **Tail cutoff** | At once, and saved with the organ. |
| **Performance**, **Faster audio engine**, **Real-time render threads**, **Render on every logical processor**, **Bind render threads to processors**, **Render threads**, **Quick sleep**, **Full processor speed**, **Polyphony limit**, **Automatic limit** | At once. Written to `settings.mpglobal`. |
| **Memory limit**, **Sample cache**, **Cache saving**, **Cache folder** | Written at once to `settings.mpglobal`; used at the next load. |

A change on the Sample loading page stays live for the session. **Revert changes** puts back the values the page opened with. **Save for this organ** writes the choices, as a copy of the organ's own, to the organ's settings file (`organs/<organ>.mporgan` in the settings folder). **Save for all organs** writes them to `settings.mpglobal`, for every organ with no copy of its own. **Delete this organ's copy** takes the organ back to those. An organ that has settings of its own keeps them, unless **Use defaults** is chosen in the question that follows.

In Advanced mode, while a change on the Sample loading page decides what the sample cache holds, the page says **The cache is rebuilt when this window closes. It can take several minutes.** When the window closes before the organ is loaded again, Masterpiece asks **Rebuild the sample cache?** with the buttons **Rebuild and load again** and **Back to settings**. The choices that trigger the question are the resident format, mono, compression, release streaming and its hold, **Preload**, the sample rate, **Notes loaded**, **Releases** and **Release length**, with an organ loaded and a sample cache in use.

## What an organ costs in memory

A sample set is the audio of every pipe: an attack with a sustain loop, and one or more releases, for each pipe of each rank, in some sets for several microphone positions. Masterpiece reads the files once, converts them, and holds the result in memory. Drawing a stop changes nothing in memory: every loaded rank is resident whether its stop is drawn or not. A rank whose samples are nowhere (not on disk, not in the archive, not held from the cache) counts as having no pipes, and its stops are shown as not available. In the measurement on Friesach with Masterpiece 0.3.3, peak process memory with one stop drawn and with all 44 stops drawn differed by 2 MB at 24-bit and by 12 MB at 16-bit, both with streamed releases.

The memory an organ takes follows from these choices, in this order of effect:

1. **Bits per sample**: 32-bit float, 24-bit, 20-bit or 16-bit.
2. Lossless compression of the held samples.
3. Whether release tails are streamed from disk.
4. Mono folding.
5. Which stops, perspectives and ranks are loaded, and how many notes of each rank.
6. The sample rate and the release choices.
7. The voice pool, which counts against the memory limit together with the samples.

### Bits per sample
The **Bits per sample** box chooses what one held frame costs.

| Option | Bytes per sample | What it holds |
|---|---|---|
| **As recorded** | 3 for a 24-bit file, 2 for a 16-bit file | The width of the file. A sample that needs no retuning at load is bit-for-bit what the file holds. A 16-bit file takes 2 bytes, in mono and at another sample rate too. |
| **20-bit** | 2.5 for a 24-bit file, 2 for a 16-bit file | Each sample requantised to 20 bits against its own file's peak, packed so two samples take five bytes. A 16-bit file is held at its own sixteen bits, bit-for-bit. |
| **16-bit** | 2 | Each sample requantised to 16 bits against its own file's peak, so a stop recorded 20 dB down keeps all sixteen bits. The scale folds into the voice gain and costs nothing while playing. |
| **32-bit float** | 4 | The decoder's floating-point result. |

**Default:** As recorded. **Takes effect:** at the next load. The settings file stores the width (`storage 16`, `storage 20`, `storage 24` or `storage 32`).

Measured on 60 files chosen at random from Friesach, 24-bit is bit-for-bit identical to the source file, and 16-bit has a signal to quantisation noise ratio of 78.1 dB (median) and 75.2 dB (lowest). Processing runs in 32-bit float whatever the resident format is.

> [!NOTE]
> **Bits per sample** changes only what is held. A streamed release tail is read from its file at the file's own precision and joined to the resident head, which is held in the chosen format.

> [!TIP]
> Advice: 16-bit is the usual choice when the organ does not fit at 24-bit. 32-bit float costs a third more than 24-bit and adds no content to a 24-bit set; keep it for a set whose files are floating point.

### Compression in memory

The tick **Compression in memory** holds 16-bit and 24-bit samples in a compressed form and decodes them as they play; the box beside it sets how hard. **Adaptive compression** holds the samples in a third to a half of their memory; **Medium compression** holds them in about half; **Full compression** (the default level) in about a third, for more processor time per voice. The three are lossless: the sound is identical to the bit. The codec is split Rice coding: blocks of 4,096 frames, each standing alone so a loop can jump back into any block, with a fixed predictor of order 0 to 3 per block and channel, and stereo held as left and right or as left and side, whichever is smaller. On a tenth of the Friesach set the compressed bytes are a third of plain 24-bit storage.

**Default:** off. **Takes effect:** at the next load. The organ's settings file stores `compress 0` while it is off, then `8` for **Adaptive compression**, `2` for **Medium compression** and `1` for **Full compression**; `3` and `4`, written by earlier versions, still load at their own level and show as **Full compression**. `5`, the **Light compression** of 0.11, loads as **Adaptive compression**, which holds the same sound in less memory; the sample cache is converted once. A change between lossless levels converts the cache in the same way, and the sample files are not read again. The toggle is greyed out while **Bits per sample** is 20-bit or 32-bit float, which are held as they are; it keeps its tick, so a return to 16-bit or **As recorded** finds it as it was. The command line option is `--compress-samples <adaptive | medium | max | on | off>`; `on` is **Full compression**.

Each voice that plays a compressed sample decodes into two windows of its own, about 50 KB a voice, so the voice pool grows a little. The decoding costs processor time on every voice: a fuller tutti needs more processor with compression on. The readout in **Organ > Loading > Load...** counts the samples held this way: **%1 held compressed**.

Compression combines with every other setting: 16-bit and compressed, or as recorded and compressed with releases streamed, work together. The sample cache holds compressed samples compressed, so a compressed organ's cache is smaller too.

### Lossy compression

**Lossy compression** rounds away the low bits that lie under the recording's own noise, then codes the samples as **Full compression** does. The sound is no longer identical to the bit; what is removed lies under the noise already in the recording.

- Blocks of 512 frames, each with its own number of bits removed.
- Noise floor per block: the lowest smoothed spectral level over Hann-windowed FFTs of 32, 64 and 1,024 points, up to 16 kHz.
- Added noise at least 6 dB under that floor.
- A safety margin of 2 bits under what the floor allows; at most 2 bits of change from one block to the next.
- Triangular dither on blocks that lose more than 4 bits, so the added noise does not follow the signal.
- The same number of bits removed on both sides of every loop's seam: a loop stays seamless.
- Decoding: one shift per value on top of **Full compression**'s work.

What it saves depends on the recording. Friesach was measured whole; Melcer and Lemmer on 150 of their samples each.

| Set | **Full compression** | **Lossy compression** | Added noise, below the music |
|---|---|---|---|
| Friesach, 24-bit | 5.7 GB | 5.1 GB, 10% less | 92 dB |
| Lemmer, 24-bit | 2.3 times smaller than uncompressed | 2.6 times, 11% less | 97 dB |
| Melcer, 24-bit | 2.1 times smaller than uncompressed | 2.7 times, 22% less | 71 dB |

The first load takes longer, 376 s against 210 s for Friesach; a load from the sample cache takes about the same, 31 s against 25 s.

The organ's settings file stores `compress 6`. A file from an earlier version may hold `7`, a stronger level no longer offered: it still loads as it was, and shows as **Lossy compression**.

### Memory and sound

Two lists and two switches at the top of **Settings > Sample loading...** cover most organs.

**Memory** sets the compression, with **Bits per sample** at **As recorded** and **Preload** at **Whole samples**: **Uncompressed**, **Adaptive compression**, **Full compression** and **Lossy compression**. The first three play the original sound. **Custom** is shown for any other combination, such as 16-bit samples or **Medium compression**, and in Simple mode it cannot be chosen.

**Sound** is **Full stereo**, **Mono pedal** or **All mono**; see [Mono](#mono).

**Releases from disk** is explained under [Release streaming](#release-streaming), **Short releases** under [Short releases](#short-releases).

**Default:** **Uncompressed**, **Full stereo**, both switches off. **Takes effect:** at the next load. The lists do not change the sample rate, **Notes loaded**, the cache or the limits. An organ saved with an earlier version keeps every setting it had.

**An order to try when an organ does not fit:**

1. **Adaptive compression**, then **Full compression**. The sound stays the original.
2. **Releases from disk**, on a solid-state drive. The sound stays the original.
3. **Lossy compression**.
4. **Mono pedal**, then **All mono**.
5. **Short releases**.

### Which choice for which computer

| The computer and the organ | What to choose |
|---|---|
| The organ fits in memory with room to spare | **Uncompressed**, the default |
| The organ is too large for it | **Adaptive compression**. It is lossless and saves memory |
| Still too large, with processor time to spare | **Full compression**, which takes more processor time per voice |
| Still too large, with the samples on a solid-state drive | Add **Releases from disk** |
| A hard disk, an SD card or a network drive | Keep the releases in memory; try **Mono pedal** or **Short releases** |
| Raspberry Pi, phone or tablet | A compressed choice in **Memory**, with **Mono pedal** or **All mono** |
| An organ larger than the memory with every choice tried | Keep **When memory is full** at **Load the most used**, on a solid-state drive |

[Small, medium and large organs](sizing.md) gives figures for each size of computer.

### Short releases

A release is what a pipe sounds after the key is let go, with the room's echo in it. Many organs record several for each pipe: one for a short key press, one for a held note. **Short releases** keeps one per pipe, the one for the shortest key press, or the only one there is.

Each is then cut where it has fallen 40 dB below its own start, and 2 s after it at most, with a fade over the last tenth of a second. In a dry room that is where it has already died away. In a large church the echo ends early, at 2 s, and that can be heard.

The noises of keys and stops keep their whole releases. Short releases are held in memory, also with **Releases from disk** on, and the **Releases** box is greyed while the switch is on.

**Default:** off. **Takes effect:** at the next load. The settings file stores `shortreleases 1`.

### Preload
**Preload** limits how much of each attack is resident. **Whole samples** holds the file from its start to its end. **First loop** holds each attack from its start to the end of its sustain loop plus a margin of 8,192 frames for the loop crossfade, which is all a held note plays. Bells, drums and noises play to the end of their file, and **First loop** keeps them whole.

**Default:** **Whole samples**. **Takes effect:** at the next load.

The setting has a small effect. In an organ sample the loop runs nearly to the end of the file, so the part after the loop is short. A sample whose release is in the same file (marked by a cue point) is always held whole, and a release in a file of its own is held whole or streamed as described below. Earlier versions offered **Loop + 1 s** and **Loop + 2 s**; the box shows them as **Loop + 1 s (earlier choice)** and **Loop + 2 s (earlier choice)** while a saved organ still uses them.

### Mono

The **Sound** list folds stereo files to one channel as they are read. **All mono** folds every one. **Mono pedal** folds the ranks of the pedal, their tremulant recordings and the noises; a rank that a manual's stop plays too stays in stereo. The channels are averaged, which avoids the clipping a sum of two correlated channels can cause. A streamed tail is folded the same way, so the join from the resident head to the tail does not step from a downmix to one bare channel.

**Default:** **Full stereo**. **Takes effect:** at the next load. The settings file stores `mono 1` for **All mono** and `monopedal 1` for **Mono pedal**.

Mono halves the memory of stereo files and has no effect on files that are already mono. It does not reduce the disk reads of streamed tails, because both channels are read to make the average.

The **Mono** tick on a rank does the same for that rank alone: see [Making a large organ fit](#making-a-large-organ-fit).

> [!CAUTION]
> Mono folding gives up the recorded stereo image. For a set recorded in a building the image is part of the sound, and folding it changes the character of the room. Use mono when the choice is between mono and an organ that does not load.

### Sample rate

The **Sample rate** box converts every sample to one rate as it is read, with a Lagrange interpolator. Conversion happens once, at load, where nobody listens.

| Option | Effect |
|---|---|
| **As recorded** | Each sample takes the rate of the sound card as the program retunes it at load. |
| **48 kHz** | Every file is converted to 48,000 Hz. |
| **44.1 kHz** | Every file is converted to 44,100 Hz. |

**Default:** **As recorded**. **Takes effect:** at the next load. The settings file stores the rate in Hz (`rate 48000`); `--load-rate <Hz>` accepts any rate.

Memory is in exact proportion to the load rate. A 96 kHz set converted to 48 kHz takes half the memory. Verified on five ranks of our reference sample set, converted from their native 48 kHz:

| Load rate | Held in memory |
|---|---|
| 48 kHz, as recorded | 1,599.7 MB |
| 44.1 kHz | 1,469.8 MB |
| 24 kHz | 799.9 MB |

Pitch and level are unchanged at every rate. Nothing above half of the chosen rate survives the conversion. Conversion goes both ways: a file whose rate differs from the chosen one by more than 1 Hz is converted up or down. Memory changes by the ratio of the rates, so a conversion that raises the rate (44.1 kHz material at **48 kHz**) increases the memory by 8.8% and adds no content, and a conversion that lowers it (48 kHz material at **44.1 kHz**) reduces the memory by 8.1%.

Playback also converts the rate of any voice whose sample rate differs from the audio device's rate, so pitch is correct at every setting, and the setting saves memory and processor time.

### Notes loaded

**Notes loaded** reads only some notes of each rank. A note that is not loaded plays the samples of its nearest loaded neighbour, retuned to its own pitch, so the samples it would have played are never read.

| Option | What is loaded |
|---|---|
| **All** | Every note. |
| **Every 2nd** | Half the notes of each rank. |
| **Every 3rd** | A third of the notes of each rank. |
| **Half** | The notes on one side of the organ (C and C#, E and F, G# and A). Each other note plays its neighbour a whole tone away, so the stereo image stays. |

**Default:** **All**. **Takes effect:** at the next load. The settings file stores `sparse 2`, `sparse 3` or `sparse 4` for **Half**, and nothing for **All**. The memory estimate on the Stops, ranks and perspectives tab follows the choice.

> [!TIP]
> Advice: a note that is not loaded sounds the pipe a semitone away, retuned, so each recorded pipe's own character is lost on those notes. Use it to fit a large set on a small computer, or to try a set before loading it whole.

### Releases

A release is the sound of a pipe after its key is let go. Many sets record several releases per pipe, chosen by how long the key was held. Three settings control which releases are loaded and how much of each.

**Releases** chooses which of each pipe's releases are loaded.

| Option | What it loads |
|---|---|
| **Organ default** | All releases. |
| **Longest only** | The release written for the longest hold time. It answers a key held for any time. |
| **Shortest only** | The release written for the shortest hold time. It answers every key. |
| **None** | No release samples. A note fades from where it is. |

**Default:** **Organ default**. **Takes effect:** at the next load. The settings file stores the choice as a number from 0 (all) to 3 (none) in the key `releases`.

**Release length** keeps each release up to a given length after its start and fades it out over its whole length, a straight line in gain from the start of the release to silence at its end.

| Option | Kept |
|---|---|
| **Whole** | The whole release. |
| **Up to 0.15 s**, **Up to 0.3 s** | The first 0.15 or 0.3 seconds: a note ends quickly, as on a tracker action, for fast repeated notes. |
| **Up to 0.5 s**, **Up to 1 s**, **Up to 1.5 s**, **Up to 2 s**, **Up to 3 s**, **Up to 4 s** | The first 0.5, 1, 1.5, 2, 3 or 4 seconds. |

**Default:** **Whole**. The settings file stores the length in milliseconds in `releaselength`; a length in the file that is none of the choices is shown as itself. **Takes effect:** at the next load. A release shortened this way is always held in memory. A **Release length** other than **Whole** therefore turns off release streaming for the releases it shortens, and the memory estimate follows the shortened length.

**Release tail** fades each release to silence over a set length while the organ plays. The slider goes from 50 ms to 5 s, with equal travel for each doubling, and ends at **Max**. A drag lands on round lengths; any length in the range can be typed in the box, as `800`, `800 ms` or `2.5 s`. A number up to 5 without a unit is read as seconds.

**Default:** **Max**, which plays every release to its end. **Takes effect:** on the next note, with no reload. The settings file stores the length in milliseconds in `releasetail`.

**Tail cutoff** stops a release tail once it has stayed below a level for a twentieth of a second.

| Option | Level |
|---|---|
| **Never** | No cutoff. |
| **-80 dB** | |
| **-90 dB** | Default. |
| **-100 dB** | |

**Default:** -90 dB. **Takes effect:** at once, and is saved with the organ. A tail only fades, so one that is far down stays there. A fast passage on many stops leaves hundreds of tails sounding far below hearing, each costing as much processor time as a note. Each tail is judged on its own level, measured from sixteen of the frames the voice is about to play. With many stops drawn, -80 dB can end the last decay of a full chord audibly early, which is why -90 dB is the default. The cutoff applies to release samples; a note that fades because no release is loaded is not cut.

> [!TIP]
> Advice: a set recorded in a reverberant room carries the room in its releases. A shorter **Release length** or **Shortest only** removes part of that reverberation. Use them with an impulse-response reverb, or when memory leaves no other choice.

## Memory figures before a load

The **Stops, ranks and perspectives** tab estimates what the organ will take before it is loaded, at the settings on the Sample loading page. The estimate reads the sizes and the WAV or WavPack headers of the sample files and decodes nothing. It runs on a worker thread while the tab shows **Estimating the memory each stop takes...**. File names are matched in any case, as the load matches them.

![The Stops, ranks and perspectives tab](../images/organ-stops.png)

For each sample the estimate takes the frame count, the bit depth, the channels and the rate from the file header, and applies the current settings:

- the resident format: 2, 2.5, 3 or 4 bytes per sample, and 2 for a 16-bit file at **As recorded** or **20-bit**;
- compression: half the plain size, the larger end of what the codec reaches, so a set that fits by the estimate fits;
- mono and **Notes loaded**;
- the rate of the samples in memory: the one chosen in **Sample rate**, or the rate of the sound card at **As recorded**, so a 96 kHz set takes half on a 48 kHz sound card. A release streamed from the disk counts at the rate of its file;
- **Releases**: a release the choice leaves out counts nothing;
- **Release length**, and, for a release played only as a release, the streamed head. A release inside a package is held whole and counted whole.

It does not apply **Preload**, so **First loop** is not reflected. A file that exists only inside an archive has no header to read and is taken to be 24-bit stereo; a WavPack file without a readable header is taken to be 55% of its uncompressed size. A file that several pipes play is read once by the load and counted once.

The footer shows **About 5.6 GB for this choice (the limit is 12.7 GB)**, in the form **About %1 for this choice (the limit is %2)**. The figure turns red when it exceeds the limit. The total is worked out the way the load decides what to read, so it is what the load takes. Each stop, perspective and rank shows its own figure. A sample used by a rank that stays loaded is counted once and stays in the total even when another stop that uses it is left out. When the ranks left out would leave nothing to play, the footer adds **The ranks left out would leave nothing to play, so they load**.

The figure covers the samples. The load itself is checked against the memory limit minus the memory of the voice pool (see [The memory limit](#the-memory-limit)), so a total just under the limit can still stop a load.

## Release streaming

A release tail is several seconds of room sound, played once from its start to its end and never looped. Masterpiece can hold only the first part of each such release in memory and read the rest from the file on disk while the release sounds. An attack cannot be treated the same way: its sustain loop has to be resident, and the loop is most of the file.

### The settings

The toggle **Releases from disk** turns streaming on. **Default:** off. **Takes effect:** at the next load.

A release streams from a sample file on disk. An organ opened straight from a RAR package reads its samples from the archive, so its releases are held whole with streaming on or off. Installing the package into a folder lets its releases stream.

The box beside it, enabled while streaming is on, chooses how much of each release stays resident.

| Option | Resident part of each release |
|---|---|
| **First second** | The first 48,000 frames (one second at 48 kHz). |
| **First 25%** | A quarter of its length, and at least the first 48,000 frames. |
| **First 50%** | Half. |
| **First 75%** | Three quarters. |

**Default:** **First second**. **Takes effect:** at the next load. The fixed head is the floor for every option: the resident part of a release is the larger of 48,000 frames and the chosen share. A release no longer than its head is held whole and has nothing to stream.

**Release buffer**, enabled while streaming is on, sets how much of each streamed release a voice reads ahead of where it plays.

| Option | Buffer |
|---|---|
| **Automatic** | Sized at each load from timed reads of the organ's own release files: a quarter of a second on a solid-state drive, up to 2 s on a hard disk. With an organ loaded the box shows the length chosen, for example **Automatic (0.25 s)**. |
| **0.25 s**, **0.5 s**, **1 s**, **2 s** | That length for every voice. |

**Default:** **Automatic**. **Takes effect:** at the next load. Saved with the organ as `releasebuffer` in seconds, 0 for Automatic. A longer buffer gives a busy disk more time and takes more memory per voice. When the memory left after the samples allows no more, the buffer is made shorter than the one asked for, never below 0.25 s, and the log says `streaming: rings of ... s, shorter than the release buffer chosen: the memory left allows no more`.

For **Automatic**, the load times reads of up to 16 of the organ's streamed release files, past their resident heads, three rounds over the files so each read is a seek to another file. From the fixed cost of a read and the rate past it, it takes the shortest buffer with which the streaming thread keeps 256 releases fed while using at most half of the disk's time, rounded up to a twentieth of a second, between 0.25 s and 2 s. The log records the measurement: `streaming: reads of N release files, ... ms each plus ... ms a second of sound, ...; rings of ... s`.

### What is held and what is read

| Part | Where it is while playing |
|---|---|
| Attacks and their sustain loops | In memory, always. |
| The resident head of a release | In memory, in the resident format. |
| The rest of a release | In the sample file on disk. |
| A release that is also used as an attack | In memory, whole. One buffer serves both uses. |
| A release inside the same file as its attack | In memory, whole. |
| A release shortened by **Release length** | In memory, shortened. |
| A sample read out of an archive (a RAR or `.orgue` package) | In memory, whole. There is no file to stream from. |

Every voice has a ring buffer the length of the release buffer for its streamed release. When a key is let go, the voice plays the resident head while one streaming thread reads the rest of the release into the ring. A ring is topped up once half of it is free, in one read of all that is free, so a hard disk makes a few long reads where it would otherwise make many short ones; a ring whose file ends within the room it has is due at once. Each pass serves the eight voices closest to running out, then looks again. A pass that found nothing due waits up to 10 milliseconds, and a voice that starts streaming ends the wait. A plain 16-bit or 24-bit PCM WAV is read straight from the file into the ring. Any other file, a WavPack file for example, goes through its decoder on the streaming thread. A voice that reaches material the thread has not delivered plays silence for the shortfall and adds one to the underrun count. Only a streamed release can underrun.

The ring is part of the voice pool, and its memory is counted with the voices. Its size is the release buffer of stereo 32-bit float at the audio device's rate: 96,000 bytes a voice at 0.25 s and 768,000 bytes at 2 s, at 48 kHz. At the default 1,536 voices the rings take about 141 MB at 0.25 s and about 1.1 GB at 2 s. The **Polyphony limit** box shows the exact figure for each choice. This memory is counted against the memory limit, and it is why a streamed organ takes more process memory than the sample figure alone. A load counts the shortest ring, or the release buffer chosen, against the limit before it reads the samples; a longer automatic ring comes out of what is left once they are in.

Streamed tails open their files on first use and keep them open while they are played. The number of tail files open at once is half of the process's file limit, between 96 and 4,096; when the limit is reached the tail read longest ago is closed and reopens when it is needed again.

### The disk it needs

A streamed release is read at the rate of its source file, whatever the resident format and whether the set is folded to mono.

| Source file | Read while one release plays, at 48 kHz |
|---|---|
| 24-bit stereo | 288,000 bytes per second |
| 16-bit stereo | 192,000 bytes per second |
| 24-bit mono | 144,000 bytes per second |
| 16-bit mono | 96,000 bytes per second |

A chord of 100 pipes let go together is 100 releases in 100 different files. At 24-bit stereo that is about 29 MB per second sustained, and the first read of every one of them has to arrive before the resident head ends, one second at the default. The load is many reads from many files, each a seek on a hard disk. **Release buffer** set to **Automatic** measures the disk at each load and sizes the rings for it; the bandwidth figures above are worked from the file formats. Advice: use a solid-state drive. A hard disk, an SD card or a network drive may not keep up, and the underrun messages below report it.

A larger share (**First 25%**, **First 50%**, **First 75%**) gives a slow disk longer before a release reaches the end of its resident part, and costs memory in proportion. **First 75%** leaves a quarter of each release on disk. A longer **Release buffer** gives a busy disk more time on every read, and costs memory per voice.

The two places Masterpiece reports a disk that falls behind:

- The readout line in **Organ > Loading > Load...** shows **DISK TOO SLOW: %1 underrun(s)**.
- The status line shows **streamed releases fell behind %1x: turn off "Releases from disk" in Sample loading**. The setting it names is **Releases from disk** on the Sample loading page.

> [!WARNING]
> A streamed release that underruns goes quiet partway. When either message appears, choose a longer **Release buffer**, raise the hold share, move the sample files to a faster drive, or turn streaming off.

### Savings

Streaming is the largest single saving. On our reference sample set it leaves 56% of the sample data on disk. The readout in **Organ > Loading > Load...** shows how many samples stream and how much stays on disk: **%1 streamed, %2 MB left on disk**.

The note on the Sample loading page states that on the Nancy demo streaming takes the memory from 12.2 GB to 5.6 GB, with the rendered audio identical sample for sample.

## Memory by configuration

Measured on our reference sample set: 44 stops, three manuals and pedal, 17.0 GB and 12,148 WAV files on disk, 24-bit, 48 kHz, stereo. Machine with 15.9 GB of RAM, Windows. Masterpiece 0.3.3. The figures are the sample library's own accounting at the end of each load (the log line `memory: resident ...`).

| Configuration | Held in memory | Left on disk | Time to open |
|---|---:|---:|---:|
| 32-bit float, resident | 21,606.5 MB | | 77.1 s |
| 24-bit, resident | 16,204.9 MB | | 55.8 s |
| 24-bit, streamed | 6,976.0 MB | 8,891.9 MB | 28.9 s |

The settings multiply, and each step is an exact ratio of the one before.

| Step | Before | After | Ratio |
|---|---:|---:|---:|
| 32-bit float to 24-bit | 21,606.5 MB | 16,204.9 MB | 0.750 |

Relative to 24-bit resident, which equals about the size of the WAV files on disk, the other configurations take 1.33 (32-bit float) and 0.43 (24-bit streamed). These ratios depend on how much of a set is release data. [Small, medium and large organs](sizing.md) uses them to estimate organs of other sizes. The figures in this section were measured with Masterpiece 0.3.3.

**Compression in memory** multiplies again. The estimate counts a compressed sample at half its size; on the whole reference set the codec holds about a third. Measured with Masterpiece 0.9.0, every stop loaded, opened straight from its RAR package, so every release is held whole:

| Configuration | Plain | Compressed | Ratio |
|---|---:|---:|---:|
| 24-bit, resident | 16,204.9 MB | 5,394.5 MB | 0.333 |

The compressed column is the **memory: resident** line of the log. Streaming the releases of the installed set as well, the 24-bit samples take 3,615.2 MB (4.5x less than as recorded), and 2,844.7 MB with the shortest release only (5.7x less), bit for bit.

**Bits per sample** at 20-bit takes 2.5 bytes a sample, five sixths of 24-bit.

The files of a WavPack set are about 55% of their uncompressed size (the estimate's assumption for a file without a readable header), so such a set takes about twice its disk size in memory at 24-bit resident.

## The sample cache

Loading decodes every file and converts it. The result depends only on the files and the settings, so Masterpiece can keep it. The sample cache is a decoded, converted copy of the organ's samples in one file. The next load of the same organ with the same settings reads that file in one sequential pass, and skips the file opens, the WavPack decoding, the archive reading and the conversion.

### What the file holds

The cache holds the resident form of every sample: the audio in the chosen resident format, the channels, the rate, the loop points, the release marker, the pitch the file declares, and a checksum of each sample's audio. For a streamed release it holds the resident head and, beside it, the path of the source file and the rates needed to reopen the tail when a note asks for it. The cache therefore has about the size of the resident memory. On a five-rank load the cache file was 437.7 MB at 24-bit.

Time saved on our reference sample set at 24 bits, compressed, with releases streamed, measured with Masterpiece 0.9.0 on a 4-core Debian machine; the cache file is 3,617 MB:

| | Decoded from the files | Read from the cache | Speed-up |
|---|---:|---:|---:|
| Sample loading | 42.7 s | 3.3 s | 13x |
| Whole organ | 43.2 s | 3.8 s | 11x |

The rest of a load (reading the definition, building the wind model, wiring the console, building the console artwork) takes the same time whether or not a cache is read, which is why the whole organ gains less than the sample loading.

### Settings

The cache settings are on the **General** tab of the settings window, the same for every organ, and each choice is written to `settings.mpglobal` at once. **Sample cache** and **Cache saving** show in Simple mode too. **Organ cache**, in **Organ > Loading > Load...**, turns the cache of one organ on or off.

**Sample cache** chooses whether organs keep a cache.

| Option | What it does |
|---|---|
| **On** | Each organ keeps one file, `samples-<organ name>-<organ id>.mpcache`, rebuilt in place when its loading settings, its pitch or its temperament change. A 48 kHz organ keeps one file for the audio device at 48 and at 96 kHz. |
| **Off** | No cache is read or written. |

**Default:** **On**. **Takes effect:** at the next load. `settings.mpglobal` stores `samplecache 0` for **Off**. **Organ cache** offers **As in Settings** (the default), **Own cache** and **No cache**. The command line option `--cache <off | single | per-organ>` holds for that session over the setting and is never written; `single` keeps one file, `samples.mpcache`, which each organ replaces.

**Cache saving** chooses when a new cache is written.

| Option | What it does |
|---|---|
| **Before playing** | The organ opens with its cache complete, and nothing competes with the sound. On a fast disk Masterpiece writes the cache while the samples load. On a slower disk, and for an organ under 512 MB, it writes the cache after them. The loading dialog shows **Creating the sample cache** for the part still to write, with the bytes written, the rate and the time left. The button **Skip cache** opens the organ at once and stops the write; the next load reads the samples again. |
| **During silences** | The organ plays at once. On a fast disk part of the cache is there by then. The rest runs on its own thread at the system's lowest scheduling class and waits while the organ is being played. The status line shows **creating the sample cache: N%** with the time left. Until the write finishes, the next load reads the samples again. |

**Default:** **Before playing**. **Takes effect:** at the next load. Stored as `cachewhileplaying` in `settings.mpglobal`.

**Play while loading** opens an organ after its first pipes, and the others come in while it plays. With a sample cache it opens after the first pipes are read from the cache. On the first load Masterpiece reads the file headers and the first pipes, then writes the cache while the organ plays. An organ still in its packages needs a cache for this. The loading window closes and the console is free to play. The status bar shows **reduced performance while loading: N%** until the last pipe is in. **Cancel loading** beside it stops the load. The pipes not loaded stay silent. A pipe played before its turn comes in ahead of the others. Its key sounds a moment late the first time, and at once from then on. The sound comes first: the pipes load in the processor time it leaves. The **Automatic limit** of the Performance page is on until the load ends. It lowers the number of voices if the computer falls behind. Short gaps in the sound are possible until every pipe is in.

The box is off by default. The organ then opens with all its pipes in memory, after the shortest load. **Play while loading** suits organs that take many minutes to load. A first load opens each sample file twice, once for its header and once for its sound.

**Show loaded stops** draws a blue-green light over each stop on the console while the organ loads. The light grows as the pipes of the stop come in. **Count played notes** records how often each pipe is played, for **Load first**. Both are on by default.

**When memory is full** chooses what happens when the organ is larger than the memory allows. It applies with **Play while loading** on or off.

| Option | What it does |
|---|---|
| **Load the most used** | The pipes first in the **Load first** order stay in memory, and the others stay on the disk. A key asks for its pipe, which is read and then sounds. Masterpiece keeps some room free for these pipes. When that room is used up, the least used pipes make way during a silence. An offline render in a DAW waits for each pipe, and the least used ones make way while the music plays. The status line shows **N % in memory, the rest on disk**. |
| **Stop loading** | The load stops at the limit, and the pipes not loaded stay silent. |

The sample cache always holds the whole organ. **Default:** **Load the most used**. **Takes effect:** at the next load. `settings.mpglobal` holds `whenmemoryfull 0` for **Stop loading**.

**Load first** chooses the pipes that come first.

| Option | What comes first |
|---|---|
| **Last session** | The pipes played the last time this organ was open, then those played in the sessions before, then the rest of their ranks. |
| **Most played** | The pipes played most over the last sessions, then the rest of their ranks. |
| **Main manual** | The main manual and the pedal, from the middle of the keyboard outwards. Then the second manual, the third and the others, and the noises last. |
| **Whole ranks** | One rank after another, in the same order of manuals. A mechanical disk loads soonest this way. |

After **Last session** and **Most played**, the remaining pipes come in the order of **Main manual**, and so does an organ played for the first time. Masterpiece keeps the count of played pipes in one small file for each organ, in the `played` folder of its data folder. **Forget** deletes these files for every organ.

**Default:** off, **Last session**. **Takes effect:** at the next load. `settings.mpglobal` holds them as `playwhileloading` and `loadfirst`.

> [!TIP]
> Advice: **Last session** suits a player who practises the same registrations for days. **Most played** suits a repertoire spread over several sessions. **Main manual** lets practice on the first manual and pedal start early. **Whole ranks** suits a mechanical disk. As soon as the loading window closes, draw the stops that show a full light.

**Cache folder** shows the folder that holds the cache files. **Default** (the button) returns to the usual place, shown in the box as **Default (&lt;path&gt;)**. **Choose...** opens a folder chooser titled **Where should the sample cache be written?**. The choice is written at once to `settings.mpglobal` as `cachedir`. **Delete all caches** removes every cache file in the folder; its tooltip gives their size, and each organ reads its samples again on its next load. The button is greyed out while a cache is being written and while the folder holds none.

The usual place is the `cache` folder inside the `Masterpiece` folder of the user's application data: `%APPDATA%\Masterpiece\cache` on Windows. On the other systems the parent is the system's user application data folder. The **Diagnostics** tab of the settings window shows the folder in use, whether it can be written, the free space, and the number of cache files in it with their total size.

On iPhone and iPad, **Choose...** opens the system folder picker, which is the Files app. The folder it returns is lent to Masterpiece, held for the session and lent again at the next start, so the choice persists across restarts.

### How the cache is keyed

A cache is read only when its stored fingerprint equals the fingerprint of the load that wants it. The fingerprint is one string built from everything that changes the bytes in memory:

- The organ's stamp, `loadedStamp`: the definition's path, its size and its modification time. For a GrandOrgue organ the stamp also holds a hash of the converted sample table, so a cache made by an older importer has a different fingerprint. For an organ opened from its kept copy (see below) the stamp is the original's.
- The resident format, mono, the load rate and **Preload**.
- **Compression in memory**: a compressed organ's cache holds the samples compressed.
- The loop selection, and the loops a GrandOrgue definition states.
- Release streaming, the fixed head, the hold share, **Releases** and **Release length**.
- **Notes loaded**.
- Whether the publisher's licence was confirmed for the organ, and how many samples wait for it.
- The packages a composite organ found with other organs.
- The set of ranks loaded. Each distinct set of ranks left out is its own fingerprint.

The cache file also carries a format version. The memory limit, the polyphony, **Release buffer**, **Tail cutoff** and the cache mode are outside the fingerprint and do not rebuild the cache.

### When the cache is rebuilt

Any difference in the fingerprint is a miss. The load decodes the files and writes a new cache over the old one. Every mismatch rebuilds, so a stale cache is never played. Verified on a five-rank load: a 16-bit cache is reused at 16-bit and rebuilt at 24-bit and at 16-bit mono. Because one file holds one fingerprint, switching back to the earlier settings rebuilds again.

A cache is also rebuilt when:

- the definition file changes (size or modification time);
- a sample inside the cache fails its checksum. Masterpiece logs `cache: sample N is damaged on the disk; the samples are read instead and the cache written again`;
- the cache file is truncated or has another format version.

**From version 0.11 and earlier:** the first load of an organ whose cache holds uncompressed 16-bit or 24-bit samples moves the organ to **Adaptive compression**. The load reads the old cache and writes the new one, the organ plays meanwhile, and the window says **Migrating the sample cache**. The sound stays identical to the bit. It happens once for each organ; to go back, untick **Compression in memory**. An organ with another compression, 20-bit or 32-bit samples or a portable copy stays as it is, as does one whose disk has less free space than the size of its earlier cache. An organ whose sample files are not there plays from its earlier cache. It moves at a load that finds the files.

A cache is written only after a complete load: one that was not cancelled, did not stop for memory, read at least one sample and had no file fail to read. A partial or damaged installation is therefore cached only as what it is, and only a complete one is trusted on later loads. The write goes to a file with the extension `.part` and is moved into place when finished, so an interrupted write, including one cut short by quitting, leaves the earlier cache as it was. The next load then reads the samples again. A cache that cannot be written whole is removed.

Before a byte is written, the write checks the room on the disk: the cache, its sample records, and a margin of a twentieth of the disk, between 64 MB and 512 MB. The cache it replaces counts as room, and is removed first when the disk needs it. When even that is too little, nothing is written, the log says `cache: not written: it needs ... MB`, and the status line shows **sample cache not saved: the disk is full** until the next load.

### Size, disk space and clearing

A cache has about the size of the resident memory of the organ. Each organ keeps its own, so the caches of several large organs fill a disk. The Diagnostics tab shows the free space of the cache folder and the sum of the `.mpcache` files in it.

To clear the cache, press **Delete all caches** on the General tab, or close Masterpiece and delete the `.mpcache` files in the cache folder. The next load of each organ rebuilds its cache. **Off** stops reading and writing caches and leaves existing files in place.

### Failures

A problem with the cache does not fail a load.

- A cache folder that cannot be created, for example on a drive that is unplugged, falls back to the usual folder. The Diagnostics tab reports `The cache folder chosen in Loading cannot be used, so the usual one is: ...`.
- A cache that cannot be written logs `cache: could not be written to <path>`, and the status line shows **sample cache not saved**.
- A cache of the wrong fingerprint, version or size is ignored, and the samples are read.
- A cache larger than the memory limit is read in part with **Load the most used**; otherwise it stops the load before reading it, like any other load.

### Playing an organ when its drive is unplugged

The toggle **Keep a portable copy of this organ**, in **Organ > Loading > Load...**, gives the organ a cache of its own, whatever **Sample cache** says, and keeps a copy of the organ's definition and console pictures. With its cache, the organ opens without its installation files: unplug the drive that holds the sample set and open the organ from its usual place or from **File > Open organ...**. Masterpiece opens the kept copy. Leave its settings in **Settings > Sample loading...** as they were at the last load with the drive connected. Another compression, bit depth or sample rate needs the files.

**Default:** off. **Takes effect:** at the next complete load. The copy is made only after a load that read every sample and was not incomplete. It holds everything under the organ's folder except the audio and archive files (`.wav`, `.wv`, `.aif`, `.aiff`, `.flac`, `.hbw`, `.hbx`, `.rar`, `.zip`, `.orgue`), in the `Portable` folder of the Masterpiece settings folder. It costs the size of the cache on that disk.

> [!WARNING]
> Streamed release tails still read the installation files. Turn release streaming off for an organ that must play without them. With streaming on, the notes sound and the releases go quiet after their resident part.

## The memory limit

The box **Memory limit**, on the **Performance** tab of the settings window (Advanced mode), is the most memory the samples and the voices of one load may take. A load that would take more stops and says so, which keeps the computer from running out of memory.

| Option | Limit |
|---|---|
| **Default: 95% (%1)** | 95% of the computer's RAM. |
| **50% of memory**, **60%**, **70%**, **90%** | That share of the RAM, with the figure in GB beside each. |
| A size from the file | A `memlimit` value in megabytes in `settings.mpglobal` that matches none of the above is shown as itself. |

**Default:** 95% of RAM. On iPhone and iPad, where the system ends a program at a ceiling of its own, the default stays under that ceiling with the reserve below kept free. **Takes effect:** at the next load; the choice is written at once to `settings.mpglobal` as `memlimit`.

The budget of a load is the limit minus the memory of the voice pool, because both come from the same memory; the pool is counted with the shortest ring, or the release buffer chosen. The loader charges every sample against the budget as it lands. A cached load charges the size of the cache file before it reads it.

A load also watches the memory the system has free, on every platform, and stops before it runs short. A sample cache larger than the memory free at the start is read in part with **Load the most used**; otherwise it is passed over, and the samples are read from their files. It keeps 300 MB free for the system on a computer, or a tenth of the memory when that is less, unless **Memory kept free (MB)** says otherwise; on iPhone and iPad, the larger of 256 MB and a twentieth of the ceiling the system sets for one program. While the samples load, the loading window adds up what the whole organ will take, from the samples read so far with the long ones left out of the mean, and shows it beside the memory available, "projected memory 21.4 GB, available 13.0 GB". The line turns amber while the organ will not fit: cancel there and choose 16-bit samples, streamed releases or compression. On Windows the memory free is the smaller of the physical memory free and the commit still open, so memory paged out counts too.

With **Play while loading** on and **When memory is full** set to **Load the most used**, the organ opens whole and the pipes that do not fit are read from the disk when played. See [The sample cache](#settings). In the other cases, when the budget is exceeded or the free memory runs low, the load stops at the sample that crosses it.

- If some samples were read, the organ is kept as it stands. The status line ends with **INCOMPLETE (memory limit)**, or **INCOMPLETE (memory low)** when the system ran low, and a window titled **Only part of this organ fits** states how many of the samples (and what percentage) were loaded, with the ways to load all of it. At the limit, the window names the limit and ends with raising it on the same tab if the computer has the memory to spare; for low memory, it names the reserve kept free and starts with closing other programs. The organ plays, and some stops or notes are silent. No cache is written for it.
- If no sample was read, the load fails. A window titled **Not enough memory for this organ** names the limit, or says the computer had too little memory free. The console is drawn without sound so that Organ settings can be opened from the **Organ** menu.

After the samples are in, the voice pool is built under the same limit and in the memory still free. When fewer voices fit than the polyphony asks for, the pool is made smaller, never below 64 voices, and the log says `voices: N of the M asked for: the memory free allows no more`.

A **Cancel** during the sample loading keeps every sample read, in the same way: the status line ends with **INCOMPLETE (load cancelled)** and the stops whose samples arrived play.

The ways to make an organ fit, in order of cost to the sound: leave out perspectives, stops or ranks on the Stops, ranks and perspectives tab; stream release tails; hold the samples compressed; load 16-bit; load fewer notes; load in mono; raise **Memory limit** on the Performance tab when the computer has the memory. **Memory kept free (MB)**, on the same tab, sets how much free memory a load leaves to the system. [Memory and sound](#memory-and-sound) lists the first choices to try.

On Linux, the memory of an organ that is let go is handed back to the system at the next load or unload, so loading an organ again finds the memory free.

> [!CAUTION]
> The limit is a ceiling for the samples and the voice pool. The program, the console artwork, the audio system and other programs use memory of their own. A limit above the default leaves less room for them; the 90% choice can slow a computer that starts to swap.

## The voice pool and polyphony

Each sounding pipe, attack or release, uses one voice. The pool of voices is built when audio starts and when the polyphony limit grows. It is allocated once, because the audio thread allocates nothing.

**Polyphony limit**, on the **Performance** tab of the settings window (Advanced mode), sets the number of voices in the pool, which is the most pipes that sound at once.

| Option | Voices |
|---|---|
| **Default: %1 voices (%2 MB)** | Chosen from the computer, see below. |
| 256, 512, 768, 1024, 2048, 3072, 4096, 6144, 8192, 10240, 16384, 32768, 65536, 131072, 262144 | That number, each with the memory of the pool in MB. |
| A typed number | Any number typed over the list, kept between 64 and 262,144. |
| A number from the file | Any value from 64 to 262,144 in `polyphony` of `settings.mpglobal`; one that matches none of the choices is shown as itself. |

**Default:** 1,450 voices for each processor thread, at least 1,536 and at most 65,536; 1,536 when release streaming is on. On a computer with 4 threads without streaming that is 5,800. A value equal to the default is stored as the default. **Takes effect:** at once. A smaller number limits the pool that exists. A larger number builds a new pool at once with the organ staying loaded; the voices sounding at that moment stop. The choice is stored in `settings.mpglobal`.

The memory shown with each choice is the memory the voices take. With release streaming on it includes the rings described above, at the release buffer's length: 96,000 bytes a voice at 0.25 s and 768,000 bytes at 2 s, at 48 kHz, so a pool of 4,096 voices takes from about 0.4 GB to about 3 GB. With compression on, each voice adds its two decoding windows.

The **Performance** box above it sets the polyphony with the engine's threads, and applies at once.

| Preset | Threads | Voices |
|---|---|---|
| **Most voices** | Every logical processor | Twice the default, at least 8,192 |
| **Balanced (default)** | Every logical processor | The default |
| **Steady** | Every processor but one, eight at most | The default |
| **Fewer voices** | Every processor but one, eight at most | 1,024 |
| **Fewest voices** | Every processor but one, eight at most | 512 |
| **Custom** | Any other combination | |

Every preset turns on **Faster audio engine** and, where the system allows it, **Real-time render threads**. **Default:** **Balanced**. The box shows **Custom** whenever the four settings match none of the presets; in Simple mode **Custom** cannot be chosen. Advice from the box's own help: start with **Balanced**; if the sound crackles in a full chord, move down the list until it plays clean; **Steady** helps when other programs run beside the organ.

When a pipe starts and the pool (or the limit) is full, a voice is taken over, in this order:

1. A voice that is already dying away in its release: the one released longest ago, which is the most decayed.
2. If none is releasing, the quietest sounding voice, the oldest first among equals.

A voice that started in the current audio block is left alone. If nothing can be taken, the new pipe is dropped, and the status line shows **dropped %1**. A passage with more simultaneous pipes than the limit therefore loses its oldest and quietest pipes first. A fuller tutti with couplers needs several hundred voices to over a thousand.

> [!NOTE]
> Fewer voices make a thinner tutti on a full organ. More voices than the computer can render make the audio fall behind: the status line shows **late blocks %1**. Lower the limit, raise the audio buffer or turn on **Faster audio engine**, which renders several samples at a time with the processor's vector unit (AVX2 on a PC, NEON on ARM) and is on by default. The panel shows which unit it found: **Faster audio engine: using %1**.

Release tails that end below the **Tail cutoff** level free their voices early. A cutoff that ends a tail before its natural end can be heard as a decay that stops short, most easily on the last chord of a piece with many stops drawn; -90 dB is the default for that reason.

### Automatic limit

**Automatic limit**, under **Polyphony limit**, lowers the limit while playing takes nearly all the time an audio block lasts, so the sound does not break up. A block that takes 85% of its time or more sets the limit to 85% of the voices sounding, never below 64, and the next step down waits 20 blocks; the pipes past the limit are the release tails first. After 200 blocks under 60% (about a second at 256 samples) the limit rises again, by a twentieth of the player's own limit and at least 8 voices, until it is back at the player's own. While it is lowered the status line reads `limit N, N held in time`. A load and **Reset** on the status line give the player's own limit back.

**Default:** off. **Takes effect:** at once. Written as `autovoicelimit 1` while on.

## Loading only some ranks or stops

The **Stops, ranks and perspectives** tab of Organ settings chooses what is loaded. The choices are saved for the organ and take effect at the next load, with the button **Load the organ** on the tab (marked when the choice here or on another tab differs from what is loaded).

| Entry | What leaving it out does |
|---|---|
| **Perspectives** (**Windchest groups** for a GrandOrgue organ) | Leaves out every rank recorded from that microphone position, or in that windchest group. The stops still play from the others. At least one position stays. |
| A stop under its division heading | Leaves out the ranks that only left-out stops use, including the alternate ranks a tremulant swaps in. The stop keeps its drawstop, dimmed, and makes no sound. A rank shared with a stop that stays loaded, a noise and a rank wired to the pallets always load. |
| **Effects and noises** | Stops nobody draws: key-action noises, coupler and tremulant effects. They keep their own choice. |
| **Ranks** | Leaves out one rank, whichever stop plays it. This is the finest choice, for the rear ranks of a few stops or a set's tremmed copies. **Mono** beside a rank holds it in mono, at about half the memory. |

The buttons **All stops**, **No stops** and **Only the stops drawn now** set the stop ticks; the filter box and the buttons **Load only shown ranks**, **Load shown ranks** and **Leave out shown ranks** act on the ranks that match the filter; **Load only shown ranks** also leaves out every rank that does not. Clicking a division heading selects or clears its stops. A Shift-click sets every row from the one clicked before to this one, and a drag over the ticks sets every row it passes, within its own list of stops or ranks.

A set recorded from three or four places holds the whole organ that many times over, so leaving out a perspective can decide whether the organ fits. Each entry shows its estimated memory. A left-out perspective or stop costs no memory; a stop shown dimmed was left out of the load and plays again once it is ticked and loaded.

A partial load is a different set of samples from a full one and has its own cache fingerprint. Leaving a stop out is therefore a cache miss the first time.

## Making a large organ fit

The figures on the **Stops, ranks and perspectives** tab follow each choice, so every step below can be tried before the load.

**Example: an organ of 10 GB on a computer with 8 GB to give.** The pedal ranks take 4 GB of the 10.

1. Open **Organ settings**, then the **Stops, ranks and perspectives** tab.
2. Type `Pedal` in the filter box. The list shows the ranks of the pedal.
3. Press **Shown ranks mono**. The 4 GB become about 2 GB, and the total about 8 GB.
4. Clear the filter and read the total. It turns red while it is over the limit.
5. Press **Load the organ**.

The manuals keep their stereo sound. The pedal keeps every pipe and sounds from the middle, where low notes are hard to place by ear in any case.

| To save memory on | Do this | What changes in the sound |
|---|---|---|
| Pedal and noises together | **Mono pedal** in **Settings > Sample loading...** | The pedal sounds from the middle |
| Key and stop noises | Tick **Mono** on the noise ranks | The noises sound from the middle |
| A set recorded from several places | Untick the perspectives you play least | The other perspectives play on |
| Tremmed ranks, when you play without tremulant | Filter `trem`, check the list, then **Leave out shown ranks** | The tremulant has no ranks of its own |
| Long release tails | [Stream the releases](#release-streaming) | None, on a fast disk |
| Every rank at once | [Hold the samples compressed](#compression-in-memory) | None with the lossless levels; the processor works harder |

A rank in mono also takes less work to play than the same rank in stereo, which helps a Raspberry Pi or a phone.

## Load time

The loading dialog names each phase and shows its progress.

![The loading dialog](../images/loading-dialog.png)

| Phase | What happens |
|---|---|
| **Opening the archive**, **Reading the archive**, **Extracting definitions and artwork** | Only for an organ opened from a RAR or `.orgue` package: the archive is indexed and the definitions and artwork are unpacked once. |
| **Reading the organ definition** | The definition is parsed. |
| **Building the wind model** | The wind system is solved. On a large set this is about ten seconds. |
| **Wiring the console** | Linkages, couplers and the key-flow walk. |
| **Finding the samples** | The previous organ's audio is released, then the samples the pipework plays are listed and looked for on disk and in the cache. |
| **Loading samples from the cache** | A valid cache is read in one pass, with a progress bar. |
| **Loading samples** | The long phase, with a count of samples and an estimate of the time left. |
| **Creating the sample cache** | Masterpiece writes what the cache still lacks, when **Before playing** is chosen and no valid cache existed. The button reads **Skip cache** during this phase; it stops the write, and the organ opens without its cache. |
| **Preparing to play** | The audio graph, MIDI map and combinations. |
| **Building the console** | The console artwork is decoded. |

The log, `masterpiece.log` in the settings folder, records a `stage:` line with the seconds spent in each phase and a `load: TOTAL` line, and for a cache the line `cache: read ... MB, samples not decoded`. Between the phases the dialog names the shorter steps: **Letting the previous organ go**, **Setting up %1 voices**, **Checking the releases**, **Checking which stops have samples** and **Restoring the combinations**.

The toggle **Click at each 10% while loading**, on the **General** tab of the settings window, plays a short click at every tenth of the sample loading, so a long load can be followed by ear. It is off by default.

On iPhone and iPad a load holds while Masterpiece is in the background and goes on when it comes back to the front.

### What makes a load slow

- **Number of files.** A large set is ten thousand files or more. Each is opened, read and converted.
- **Archives.** Samples inside a RAR or `.orgue` package are read in one pass per archive, front to back, with one reading thread per archive, and decompressed in memory. Nothing is written out. These samples are always resident.
- **WavPack decoding.** WavPack files cost processor time. The loader uses twice as many threads as the computer has processor threads, between 4 and 32, because loading waits on disk as much as on the processor.
- **The disk.** A hard disk or a network drive is much slower than a solid-state drive for many small files. On Linux and Android the pages of every file read whole are released from the system's file cache after reading, so a cold load does not push the program's own code out of memory.
- **The cache write.** On the first load of an organ, **Before playing** adds the time of writing the cache.

### How the cache and streaming change it

Streaming leaves unread the part of each release that stays on disk, which is more than half the data on our reference sample set, and so shortens the load: 55.8 s at 24-bit resident became 28.9 s at 24-bit streamed. A cache replaces the file reads with one sequential read: sample loading fell from 13.0 s to 2.6 s on Friesach. The time of the other phases remains. These times were measured with Masterpiece 0.3.3 on a Windows computer with 15.9 GB of RAM.

## Caveats

- **Streaming on slow disks.** A hard disk, an SD card and a network drive are unsuited to release streaming, as the derivation above shows. The status line and the readout report underruns; turn streaming off, or raise the hold share, when they appear.
- **Streaming and WavPack.** A streamed tail in a file that is not a plain 16-bit or 24-bit PCM WAV, a WavPack file for example, is read through its decoder on the one streaming thread while playing.
- **Streaming and the installation files.** A streamed organ needs its sample files on disk while it plays, even when its cache is present. Samples read from archives are always resident.
- **Mono folding.** Mono loses the stereo image of a stereo set, and saves nothing on a set that is already mono.
- **16-bit.** The quantisation step is set by the file's peak, so the signal to noise ratio of a passage falls with its level. The measured ratios (78.1 dB median, 75.2 dB lowest, over 60 files) are for whole files.
- **Release length and the cutoff.** A shortened release and a release cutoff end a tail before the recording does, and can be heard as a decay that stops short.
- **Cache disk space.** The cache has the size of the resident memory. The caches of several large organs fill a disk; keep the cache folder on a drive with the room.
- **Plugins.** Each plugin instance holds its own copy of the organ's samples. In the plugin editor, the **Organ** menu opens Organ settings without its **Keyboards** page, so the Loading section is there. A plugin loads an organ with the settings files in the same folder as the standalone application, so choose the loading settings in either and save them for the organ.
- **Phones and tablets.** The memory limit follows the device's RAM, 95% by default, and the **Memory limit** box offers 50%, 60%, 70% and 90% as well. The sample files are read where they are, from the Files app on iPhone and iPad. [Phones and tablets](mobile.md) covers the platform details.
- **Process memory.** The memory figures are those of the sample library. The process takes more: the voice pool and its rings, the console artwork and the program itself. On whole Friesach with compression on, the pool of 5,800 voices takes 277 MB; with **Releases from disk** on, each voice carries a ring as well, and the pool takes 1,198 MB for 1,536 voices.
- **Streaming and compression.** A compressed sample is decoded into two small windows per voice as it plays, which costs processor time on every voice.

Related pages: [Audio, room and mixer](audio.md), [Organ settings](organ-settings.md), [Files and folders](files.md), [Troubleshooting and caveats](troubleshooting.md).
