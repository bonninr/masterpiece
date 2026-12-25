# Performance

This page reports how much memory a sampled organ needs, how long it takes to open, and what each of Masterpiece's engine settings gains. Every figure is measured on a real sample set, and the method is at the end.

## Summary

| | Baseline | Masterpiece | Gain |
|---|---:|---:|---:|
| Sample memory, 24-bit as recorded | 21.6 GB | 16.2 GB | **1.3x less** |
| Sample memory, 24-bit compressed, releases streamed | 21.6 GB | 3.6 GB | **6.0x less** |
| Sample memory, 24-bit compressed, shortest release streamed | 21.6 GB | 2.8 GB | **7.6x less** |
| Time to open the organ, from the sample cache | 43.2 s | 3.8 s | **11x faster** |
| Memory added by drawing all 44 stops | | none | **flat** |

The baseline is the conventional approach: every sample decoded to 32-bit floating point and held in memory. For the opening time, the baseline is the first load at the same settings, decoded from the files.

## Test bed

| | |
|---|---|
| Instrument | Friesach: 44 stops, three manuals and pedal |
| Sample set | 17.0 GB, 12,148 WAV files, 24-bit / 48 kHz / stereo |
| Machine | 15.9 GB RAM, Windows |
| Build | Masterpiece 0.3.3, Release |

The figures are the project's own measurements, made with Masterpiece 0.3.3. The storage formats, release streaming, mono folding, the cache and rate conversion they measure work the same in 0.9.0; lossless compression, added since, is described below with its own figures.

## Techniques

The settings are in **Settings > Sample loading...**, and each takes effect at the next load of the organ.

| Technique | Setting | What it does |
|---|---|---|
| **Release streaming** | **Releases from disk** | A release tail is several seconds of room sound, played once from its start and never looped. Masterpiece keeps only its first frames in memory and streams the rest from disk into a per-voice ring buffer while it sounds. Attacks and sustain loops stay in memory. |
| **24-bit storage** | **Bits per sample**: **As recorded** | The source files are 24-bit. Samples are held as 24-bit integers, so the audio in memory is bit-for-bit identical to the file. A 16-bit file is held as 16-bit integers, also bit-for-bit. The 32-bit float baseline widens every sample. |
| **20-bit storage** | **Bits per sample**: **20-bit - a sixth less than the source** | Samples are requantised to 20 bits against each file's own peak and packed so two samples take five bytes: two and a half bytes a sample. |
| **16-bit storage** | **Bits per sample**: **16-bit - two thirds of that, inaudible** | Samples are requantised to 16 bits against each file's own peak, so a quiet stop still uses every bit. |
| **Lossless compression** | **Compression in memory** | 16-bit and 24-bit samples are held split Rice coded and decoded as they play, bit for bit what the file holds. See [Compression](#compression). Greyed out for 20-bit and 32-bit float storage. |
| **Mono folding** | **All mono** | A stereo sample set is folded to mono as it loads. |
| **Sample cache** | **Sample cache** | The decoded, converted samples are written to one file, so the next load of the same organ with the same settings is one sequential read in place of 12,148 decodes. |
| **Load-time rate conversion** | **Sample rate** | Samples are converted to the chosen rate as they load (**As recorded**, **48 kHz** or **44.1 kHz**), so playback needs no per-voice rate conversion. |

Two lists and two switches at the top of the page set these for most organs:

| Control | Choices |
|---|---|
| **Memory** | **Uncompressed**, **Adaptive compression**, **Full compression**, **Lossy compression**, each with the samples as recorded; **Custom** when the settings match none of them |
| **Sound** | **Full stereo**, **Mono pedal** (the pedal and the noises folded to mono), **All mono** |
| **Releases from disk** | Release streaming |
| **Short releases** | The release for the shortest key press, cut 40 dB below its start and at 2 s |

## Compression

With **Compression in memory** on, each sample is cut into blocks of 4,096 frames, each block predicted and its residuals Rice coded, and the voices decode the blocks they play as they play them. The samples a voice plays are bit for bit the file's samples. Measured on a tenth of the Friesach set on a two-core Intel Core i3, the coded samples take a third of the bytes of plain 24-bit storage, and they decode at 224 million frames a second. On the whole Friesach set with the 0.9.0 build, the coded samples take 5,394.5 MB at 24 bits (0.333 of plain), 3,301.5 MB at 16 bits (0.306) and 1,661.9 MB at 16 bits mono (0.308).

The box beside **Compression in memory** chooses the level: **Adaptive compression** (31 to 42 % of plain on three complete sets, with the least processor time), **Medium compression** (about half) and **Full compression** (the figures above). **Lossy compression** first rounds away the low bits under each recording's own noise floor, then codes as **Full compression**.

The decoding is done on the render threads, so a compressed organ takes more processor time per voice than a plain one. The benchmarks `perf.voice.coded-playback` and `perf.codec.split-rice-decode` measure it on the machine they run on. See [Architecture](architecture.md#samples-held-compressed).

## Memory

![Sample memory by configuration](../images/performance-memory.png)

| Configuration | Held in memory | Left on disk | Memory saved | Reduction |
|---|---:|---:|---:|---:|
| 32-bit float, resident (baseline) | 21,606.5 MB | | | |
| 24-bit, resident | 16,204.9 MB | | 5,401.6 MB | 1.3x |
| 24-bit, streamed | 6,976.0 MB | 8,891.9 MB | 14,630.5 MB | 3.1x |

Release streaming is the largest single saving: it leaves **56% of the sample data** on disk. The settings multiply, and each step is an exact ratio of the one before.

| Step | Before | After | Ratio |
|---|---:|---:|---:|
| 32-bit float to 24-bit | 21,606.5 MB | 16,204.9 MB | 0.750 |

The exact ratio confirms that the accounting measures the sample data itself.

### Memory while loading and playing

![Process memory over a session](../images/performance-memory-timeline.png)

Each run opens the organ, then walks the registration from a single Principal 8′ to full organ in eight steps. At each step it plays the same 15-second passage: notes build up to sixteen held voices, then all are released together, so every voice is in its release tail at once.

Memory rises only while the organ loads. After that it stays level through every registration step and every chord, including sixteen simultaneous release tails streaming from disk.

### Memory against registration

![Process memory against stops drawn](../images/performance-memory-vs-stops.png)

Every rank is loaded whether its stop is drawn or not, so full organ costs the same memory as a single stop. Peak process memory at each step:

| Configuration | 1 stop | 44 stops | Change |
|---|---:|---:|---:|
| 24-bit, streamed | 8,270 MB | 8,268 MB | −2 MB |

Drawing a stop waits for no samples, and a registration change allocates nothing.

## Load time

![Time to open the organ](../images/performance-load-time.png)

| Configuration | Time to open | Speed-up |
|---|---:|---:|
| 32-bit float, resident (baseline) | 77.1 s | |
| 24-bit, resident | 55.8 s | 1.4x |
| 24-bit, streamed | 28.9 s | 2.7x |

Holding less also opens faster: a streaming load reads no release tails, and they are more than half the data on disk.

## Sample cache

| 24-bit, compressed, releases streamed | Decoded from WAV | Read from cache | Speed-up |
|---|---:|---:|---:|
| Sample loading | 42.7 s | 3.3 s | **13x** |
| Whole organ | 43.2 s | 3.8 s | **11x** |

Measured with Masterpiece 0.9.0 on a 4-core Debian 13 machine with an NVMe disk, every stop loaded, the source files already in the system's file cache. The cache file is 3,617 MB.

The cache is keyed to a fingerprint of everything that changes the bytes in memory: the organ definition's size and modification time, storage width, mono folding, load rate, preload head, loop selection, release streaming and the ranks requested. Any change is a cache miss that rebuilds the cache, so a stale cache is never read. This was verified on a five-rank load: a cache is reused at the settings it was written with, and rebuilt to exactly the expected size when the storage width or the channels change.

With **Sample cache** **On**, each organ keeps one cache file, rebuilt in place when its loading settings change; **Off** keeps none. An organ's own **Organ cache** setting can turn its cache on or off.

## Sample-rate conversion

![Memory against load rate](../images/performance-sample-rate.png)

Memory falls in exact proportion to the load rate: a 96 kHz sample set played through a 48 kHz device takes half the memory. Verified on Friesach (five ranks) by converting from its native 48 kHz:

| Load rate | Held in memory |
|---|---|
| 48 kHz, as recorded | 1,599.7 MB |
| 44.1 kHz | 1,469.8 MB |
| 24 kHz | 799.9 MB |

Pitch and level are unchanged at every rate. A converted attack joined to a converted streamed release tail matches a fully resident render to 0.0 dB across the whole release.

The **Sample rate** list offers **As recorded**, **48 kHz** and **44.1 kHz**.

At **As recorded**, each sample is retuned once at load to its pipe's pitch and the device rate, so a voice plays its samples without interpolation while its pitch holds still. A pitch that moves while sounding, and every pipe after a temperament or pitch change until the organ is loaded again, is interpolated during play. Where the samples are at half the device's rate, such as 48 kHz on a 96 kHz device, the voices render at that rate, with half the work, and each output is raised to the device rate once by a half-band upsampler; the latency it adds is reported to a plugin host. Pipes recorded at a lower rate are brought to it as they load, and up to one sample in ten may stay lower, so a noise at 44.1 kHz does not hold the organ back. The environment variable `MP_FEAT_NATIVE_RATE=0` turns that path off.

## Audio fidelity

Measured on the sample data directly, applying exactly what the loader applies, to 60 files chosen at random from the 12,148:

| Storage | Compared with the source file |
|---|---|
| 24-bit | Bit-for-bit identical |
| 16-bit | 78.1 dB signal to quantisation noise (median), 75.2 dB lowest |

## Method

- **Held / left on disk.** The sample library's own accounting, logged at the end of each load: `residentBytes()` sums the sample buffers actually held, `streamedBytesSaved()` sums what streaming left on disk.
- **Process memory.** The process's private bytes, sampled from outside it every 250 ms.
- **Load time.** From the start of the load to the organ being ready to play, as logged by the application.

Friesach is a freely published sample set by Piotr Grabowski and is not part of this repository. See `ATTRIBUTION.md` in the repository root.
