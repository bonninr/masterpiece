# Settings

The **Settings** window holds the program and the player's console: the display mode, the folders, the sample cache and the language, the audio device, the outputs and the speakers, the performance of the audio engine, MIDI, how samples are loaded, remote control and diagnostics. This page lists every control on every page in the order the window shows them: what it does, its default, its range or options, when it takes effect and where it is stored. The topics behind the controls have pages of their own ([Audio, room and mixer](audio.md), [MIDI and consoles](midi.md), [Memory, loading and streaming](memory.md), [Playing](playing.md), [Remote control](remote.md)); this page links to them for depth. The settings that belong to one organ (which stops load, its levels, routing, voicing, equaliser, MIDI, temperament and room) are in [Organ settings](organ-settings.md).

## Opening the window

The **Settings** button in the top bar opens a menu with the sections of the window: **General...**, **Performance...**, **Sample loading...**, **Remote control...** and **Diagnostics...**, and the submenus **Audio** and **MIDI** with their pages. Each entry opens the window on that page. No organ needs to be loaded.

![The Settings menu](../images/menu-settings.png)

| Section | Pages |
|---|---|
| **General** | |
| **Audio** | **Device**, **Outputs**, **Speaker groups**, **Output EQ**, **Crossovers**, **EQ for all organs** |
| **Performance** | |
| **MIDI** | **Keyboards**, **Pedals**, **Program buttons**, **Combination buttons**, **Console MIDI**, **Console display**, **Controllers** |
| **Sample loading** | |
| **Remote control** | |
| **Diagnostics** | |

The **Diagnostics** page also opens from **Help > Diagnostics...**. The organ's own settings are in the **Organ** menu; the metronome, the tuner, the recorder, the couplers and the split keyboard are in the **Window** menu; the combination sets are in the Combinations window. See [A tour of the window](window.md#the-top-bar).

The window is titled **Settings**, opens at 960 x 600 pixels and can be resized. The sections are the first row of tabs, and the pages of a section the second. Opened with no page named, it shows the page it was last closed on. The **?** button at the right end of the first row opens this manual at the page in front. The Esc key closes the window.

In the standalone program the window stands beside the console. Stops and keys answer while it is open, on every screen. The window closes when an organ loads.

Each page has a **Save** button at its top. Most settings act and are saved as they are changed, and the **Takes effect** column below says when; **Save** writes them at once and says **Saved**. A label beside it reads **All organs**: what is set here is the same on every organ. Two pages, **Sample loading** and **Combination buttons**, can also hold a copy for one organ, and have three buttons in place of the one; see [What a setting reaches](organ-settings.md#what-a-setting-reaches).

![The ? button at the end of the tab bar](../images/settings-help-button.png)

> [!NOTE]
> In the VST3, LV2 and AU plugins the window has no **Device**, **Keyboards**, **Pedals**, **Console MIDI** or **Remote control** page: the host owns the audio device and the MIDI ports. The output limiter and compressor of the **Device** page are a standalone feature; in a plugin the host's own effects shape the output.

### Display mode

**Display mode** on the **General** page chooses how much the window shows:

- **Simple** shows the main settings, with the **Memory**, **Sound** and **Performance** lists.
- **Standard** adds the settings players change most.
- **Advanced** shows every setting.

**More** at the foot of a page shows the settings of the next mode on that page until you close the window. On the **General** page it stands above **Language**. With every setting in sight it reads **Less** and goes back. The display mode stays as it is.

The **Shown in** column names the first mode that shows a row, and **All** stands for the three of them. **Simple** greys **Custom** in both preset boxes, because there you choose a preset whole.

## General

![The General page](../images/general-general.png)

| Control | What it does | Default | Range or options | Takes effect | Shown in |
|---|---|---|---|---|---|
| **Display mode** | How much the Settings and Organ settings windows show. | **Simple** | **Simple**, **Standard**, **Advanced** | At once | All |
| **Reopen the last organ when Masterpiece starts** | Loads, at start, the organ that last loaded completely, after an unexpected close too. | Off | On, off | At the next start | All |
| **Start Masterpiece in full screen** | Opens the window in full screen, so a console that starts with the computer comes up ready to play. F11 or Escape leaves full screen. Windows, macOS and Linux. | Off | On, off | At the next start | All |
| **Glow on drawn stops** | A bright outline round every stop, coupler and tremulant that is on, in the shape of its knob or tab, on the console of every organ. For players who find the pictures hard to tell apart. | Off | On, off | At once. Global file key `stopglow`, written only while on. | All |
| **Click at each 10% while loading** | Plays a short tap at each 10% of a load, so a large set can be followed by ear. | Off | On, off | At the next load | Advanced |
| **Open organs on** | What the window shows when an organ has loaded. **Console**: the organ's own pictures. **Panel**: every stop, in a column for each division, the same way for every organ. **Two panels**: half of the columns in the window and half in a second one on the next screen. An organ with a [panel](window.md#panels) of your own opens on that one. | **Console** | **Console**, **Panel**, **Two panels** | At the next load | Standard |
| **Cache folder** | Where the sample cache is written, and where organs unpacked from their archives are kept (`Packaged/`). A folder that cannot be created is replaced by the default for that load. | **Default**, the `cache` folder in the data folder | **Choose...** opens a folder chooser; **Default** returns to the default folder | At the next load | Standard |
| **Delete all caches** | Deletes the sample cache in the folder shown. Each organ then reads its samples again at its next load. The tooltip gives the size, or **No sample cache in this folder**. | | | At once | Standard |
| **Package folder** | Where the player keeps packages. A composite organ looks here, and in the folders directly in it, for the organs it plays. | **None** | **Choose...** opens a folder chooser; **Clear** removes it | At the next load | Advanced |
| **Sample cache** | Whether organs keep a cache of their decoded samples on disk, so the next load of the same organ is a read. **On**: each organ keeps one cache, rebuilt in place when its loading settings change. An organ's own setting, **Organ cache** on [Organ settings > Loading](organ-settings.md#loading), can turn its cache on or off. | **On** | **On**, **Off** | At the next load | All |
| **Cache saving** | When the cache of a new load is written. **Before playing**: the first load takes longer and nothing competes with the sound. **During silences**: the organ plays at once and the samples are saved whenever nothing sounds; until they are, the next load reads them again. | **Before playing** | **Before playing**, **During silences** | At the next load | All |
| **Play while loading** | Whether an organ opens after its first pipes, with the others coming in while it plays. See [Sample loading and memory](memory.md). | Off | On, off | At the next load | Standard |
| **When memory is full** | **Load the most used**: the most played pipes stay in memory and another one is read from the disk when a key asks for it. **Stop loading**: the pipes not loaded stay silent. | **Load the most used** | **Load the most used**, **Stop loading** | At the next load | Standard |
| **Load first** | Which pipes come first. These are the pipes of the last session, the most played ones, the main manual and the pedal, or whole ranks. **Forget** deletes the record of the pipes played. | **Last session** | **Last session**, **Most played**, **Main manual**, **Whole ranks** | At the next load | Advanced |
| **Count played notes** | Whether the pipes played are counted for **Load first**. The count stays on this computer. | On | On, off | At once | Advanced |
| **Show loaded stops** | Whether a glow on the console shows how much of each stop is ready while an organ loads. | On | On, off | At once | Advanced |

Under them, the language and the look of the text:

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Language** | The language of the program's own words. Each language is named in itself, so a player who cannot read the current language can find theirs. Names of organs, stops and pages stay as the organ gives them. | **System default** | **System default** (the language of the system when a translation exists, otherwise English), **English**, then the translations in this version: **Čeština**, **Deutsch**, **Español**, **Français**, **Italiano**, **Nederlands**, **Polski**, **Português** | At the next start |
| **Text size** | Scales the text and the controls of every window. | 100 % | 100 %, 115 %, 130 %, 150 %, 175 %, 200 % | At once on computers |
| **Font** | The font of the program's words. | **Default** | **Default** and every font of the system | At the next start |

The note under them reads **Language and font apply at the next start.** A string that a translation lacks appears in English.

### Style {#style}

A style is the look of the whole program. The colours of the windows, the drawing of lists and sliders, the shape of the buttons, their colours and round pistons are its five parts. **Style** sets the five together. Each part below it can then change on its own.

![The General page in the Black and gold style](../images/style-black-and-gold.png)

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Style** | Sets the five parts. The box reads **Custom** while they match no style in the list. | **Standard** | **Standard**, **Midnight**, **Grey**, **Light**, **High contrast**, **Black and gold**, **V3**, **V2**, **V1**, then the styles you saved | At once |
| **Save style...** | Keeps the five parts under a name of your own and puts it in the list. A name of a saved style replaces that style. | | | At once |
| **Delete style** | Removes the saved style shown in the box. | | | At once |
| **Colours** | The colours of every window. **High contrast** suits low vision. | **Standard** | **Standard**, **Midnight**, **Grey**, **Light**, **High contrast**, **Black and gold**, **Classic grey** | At once |
| **Lists and sliders** | The drawing of lists, boxes, sliders and scroll bars. | **Flat** | **Flat**, **V3**, **V2**, **V1** | At once |
| **Buttons** | The shape of the buttons and the pistons. | **Standard** | **Standard**, **Flat**, **Outline**, **Lit**, **Bevel**, **Glossy**, **Pill**, **Inset**, **Relief**, **Lit bar**, **Soft**, **Square** | At once |
| **Button colours** | The colours of the buttons and the pistons. | **Standard** | **Standard**, **Blue**, **Silver**, **Ivory**, **Ebony**, **Brass**, **Gold on black**, **Amber**, **High contrast** | At once |
| **Round pistons** | Draws generals and divisionals as round pistons. | Off | On, off | At once |

The console of an organ keeps its own pictures in every style. The player bar under it follows the style.

**Stored.** In the global file: `displaymode`, `reopenlastorgan`, `loadticks`, `cachedir`, `packagedir`, `samplecache` and `cachewhileplaying`; `language <code>` (`en`, `cs`, `de`, `es`, `fr`, `hu`, `it`, `nl` or `pl`; absent for **System default**), `textsize` (absent at 100) and `textfont` (absent for the program's own); `style` (absent for **Standard**) and a `styleuser` line for each style you saved.

### Lock {#lock}

A lock keeps the settings of an organ with many players as they are, in a
church or a school. Playing stays free: keys, stops, couplers, pistons, the
sequencer, the volume and the choice of an organ. The lock holds the
[remote control](remote.md) too: its voicing, routing, learning, reverb and
engine settings are refused, and playing from it stays free.

| Setting | What it does |
|---|---|
| **Lock settings** | Asks for a code of four characters or more and puts the lock on. It covers **Settings**, **Organ settings**, the right-click MIDI menus, MIDI learning, the panels' **Edit**, **Arrange top bar**, the keyboard and the manuals of the **Split keyboard** window, the import of settings and the removal of an organ. |
| **Lock combinations** | Covers the combinations too: **Set**, clearing, naming, and the frames and sets of the Combinations window. Recalling stays free. |
| **Change code** | Asks for a new code. |

A padlock in the top bar shows the state. With the lock closed, a press asks
for the code. With the lock open, a press closes it. Masterpiece starts with
the lock closed.

The lock keeps hands off the settings. It is no protection against somebody
with access to the computer's files. For a forgotten code, close Masterpiece
and delete `settings-lock.txt` in the [settings folder](files.md#the-settings-folder).
The lock is then off and every setting stays.

## Audio

### Device {#device}

![The Device page](../images/general-audio.png)

The upper part of the page is the device selector of the audio library. It chooses where Masterpiece sends sound. Its controls are described here generically; their labels and the choices offered depend on the system and the driver. The MIDI inputs and outputs are on the [Keyboards](#keyboards) page.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| Device type | The driver family, on systems that offer more than one. | The system default | The families the system reports | At once |
| Output device | The sound device. | The system default output | The devices of that family | At once |
| Output channels | Which outputs of the device carry sound. | As the device opens | Up to 1,024 output channels | At once |
| Sample rate | The rate the device runs at. | The device's own rate on a first start; a saved setup keeps its rate | The rates the device reports | At once |
| Buffer size | The block the device processes at a time. It sets the delay between a key and its sound. | On a first start, and after a saved setup fails, the smallest size of at least 20 ms (1,024 frames at 48 kHz where the device offers it), or the largest size when none is that large | The sizes the device reports | At once |
| Test | Plays a test tone through the selected channels. | | | At once |

Below the selector, a line reads **Note delay: N ms (buffer N ms, output N ms)**, with **room correction N ms** added while a room correction filter adds delay. It shows the whole delay from a key to the speaker for the open device.

#### Automatic setup

**Automatic setup**, at the right end of the note delay line, measures this computer on a generated organ (two manuals of 61 keys with 12 stops each, or 32 stops each on a computer with at least 8 processor threads and 8 GB of memory), silently, and sets the engine settings that give the most voices: the settings of the [Performance](#performance) tab and the polyphony limit. The device, rate and buffer size stay as they are. Close web browsers and other heavy programs first.

The window **Automatic setup** has **Start**, **Stop**, **Apply the best settings**, **Restore previous settings**, **Copy report** and **Close**. It measures the player's settings and each engine option turned the other way, each twice, as the [Performance check](window.md#performance-check) does on the loaded organ, and applies a setup only when it plays at least 5 % more voices. **Restore previous settings** puts back the settings in force before the last apply.

After the first-run wizard, the check runs on its own, silently, two seconds after the next organ loads. The button is also on the **Diagnostics** page. It is offered on Windows, macOS, Linux, Raspberry Pi and iPad, and missing on Android and on iPhone.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Keep portable speakers awake** | Plays a 20 Hz tone, too low and too quiet to hear under the organ, so that a battery speaker does not switch itself off during silence and swallow the first notes. | Off | On, off | At once |
| Level slider (beside the box) | The level of the tone. Raise it if the speaker still sleeps; lower it if the tone is audible. Active while the box is ticked. | -60 dB when first switched on | -80 to -40 dB in steps of 1 dB | At once |
| **Starting volume** | The master volume each time the program starts, and the most a new organ starts at. An organ with a volume of its own loads at that. -40 dB is silence. | 0 dB | -40 to 0 dB in steps of 1 dB | Next start; a new organ when it loads |

Which device channels each output of the organ plays on is set in [Organ settings > Outputs](#outputs).

#### Output dynamics

Under them, the compressor and the peak limiter on the output, after the master fader. Both are off until they are switched on, and while off the engine does not call them. A graph beside the compressor draws its transfer curve: input level across, output level up, in dBFS. [Audio, room and mixer](audio.md#output-compressor-and-limiter) describes how they work.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Output preset** | Sets the compressor and the limiter together. Reads **Own settings** when the controls match no preset. | **Both off** | **Both off**, **Limiter only**, **Gentle**, **Small speakers**, **Laptop speakers**, **Headphones, quiet practice** | At once |
| **Output compressor** | Brings the loud passages towards the quiet ones; the make-up gain lifts the whole. It works ahead of the limiter. | Off | On, off | At once |
| **Threshold** | The level the compression begins at. | -18 dBFS | -40 to 0 dBFS in steps of 0.5 | At once |
| **Ratio** | How much a level over the threshold is held down: at 3:1, 3 dB over comes out 1 dB over. | 3:1 | 1.5:1 to 10:1 in steps of 0.1 | At once |
| **Attack** | How long the gain takes to come down. A longer one lets the speech of the pipes through. | 10 ms | 1 to 100 ms | At once |
| **Release** | How long the gain takes to come back. | 200 ms | 50 to 1000 ms in steps of 10 | At once |
| **Make-up gain** | Lifts the whole output after the compression. | 0 dB | 0 to 18 dB in steps of 0.5 | At once |
| **Bass left out** | The compressor does not hear the bass below this pitch, so a 32' or a full pedal leaves the manuals at their level. The bass itself sounds in full. | **Below 120 Hz** | **None**, **Below 80 Hz**, **Below 120 Hz**, **Below 200 Hz** | At once |
| Reduction readout | **Reduction N dB**: how far the compressor holds the level down now, before the make-up gain. Shown while the compressor is on. | | | Ten times a second |
| **Output limiter** | Holds the output below the ceiling. It adds no delay. | Off | On, off | At once |
| **Ceiling** | The level the output is held under. | -1 dBFS | -12 to -0.1 dBFS in steps of 0.1 | At once |
| **Release** | How long the limiter's gain takes to come back after a peak. | 100 ms | 50 to 1000 ms in steps of 10 | At once |

The sliders and the boxes under the compressor are greyed while it is off. The presets:

| Preset | Compressor | Threshold | Ratio | Attack | Release | Make-up | Bass left out | Limiter | Ceiling | Limiter release |
|---|---|---|---|---|---|---|---|---|---|---|
| **Both off** | Off | | | | | | | Off | | |
| **Limiter only** | Off | | | | | | | On | -1 dBFS | 100 ms |
| **Gentle** | On | -18 dBFS | 2:1 | 20 ms | 400 ms | 4 dB | Below 120 Hz | On | -1 dBFS | 100 ms |
| **Small speakers** | On | -24 dBFS | 3:1 | 10 ms | 250 ms | 8 dB | Below 120 Hz | On | -1 dBFS | 100 ms |
| **Laptop speakers** | On | -30 dBFS | 4:1 | 5 ms | 200 ms | 12 dB | Below 200 Hz | On | -1 dBFS | 80 ms |
| **Headphones, quiet practice** | On | -30 dBFS | 2.5:1 | 10 ms | 300 ms | 10 dB | Below 80 Hz | On | -3 dBFS | 150 ms |

**Stored.** The device, rate, buffer size and channel choices are written to `audio.xml` when Masterpiece quits. A saved setup that no longer matches the hardware, or that opens with no live output, is replaced by the defaults. A device that opens below 44.1 kHz is moved to 48 kHz, or to 44.1 kHz where 48 kHz is unavailable. The speaker setting is the key `speakerkeepalive` in the global file, written only while it is on. The starting volume is the key `startvolume`, written only below 0 dB. The limiter is the key `limiter <on> <ceiling> <release>` and the compressor the key `compressor <on> <threshold> <ratio> <attack> <release> <make-up> <Hz>`, both in the global file.

[Audio, room and mixer](audio.md) explains choosing a buffer size and a driver.

### Outputs {#outputs}

![The Outputs page](../images/general-outputs.png)

The outputs of the machine, with a strip for each. Up to 1,024 outputs can be set up, each stereo or mono, each on device channels of its own; an output can also play into other outputs through sends. The outputs belong to the machine and are the same for every organ; where the ranks play belongs to the organ, on [Rank routing](organ-settings.md#rank-routing). [Audio, room and mixer](audio.md#output-routing-and-the-mixer) explains how the parts fit together.


| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Outputs** | The number of outputs. Lowering the count sends the ranks that played on a removed output to the default destination. The output's fader and its place in the groups come back with it. | **1 output** | **1 output** to **1024 outputs** | At once |
| **Ranks play through** | The default destination: where every rank with no route of its own plays, on every organ. | Output 1 | Each output, each speaker group | At once |
| **Narrow strips** | More strips in view: the scales keep their ticks, without numbers. | Off | On, off | At once; global file `narrowstrips 1` |
| Status line | **N ranks, N routed by hand**, with **N stale** when a rank points at an output that no longer exists. | | | |
| Outputs line | Each output's device channels, such as **Output 2: 3-4**; a run of stereo outputs on consecutive channels as one entry, such as **Outputs 1-24: 1-48**; a mono, named or copied output by its name, with **(mono)** for a mono one. **the device gives N channels: the outputs past them play on 1-2** follows when the device has fewer channels than the outputs name. | | | |

Each output has a strip with a fader, a meter, **Mute**, **Solo** and a **MIDI** button, as on [Levels](organ-settings.md#levels). The faders are kept for every organ.

**Stored.** In the global file: `buses` (each output's number, `m` for mono, its device channels counted from 0, and its sends with their levels), `busname`, `defaultroute`, `busir` (the rooms), `buseq`, `busfilt`, `livepair` (the output faders not at 0 dB) and `groups` (the speaker groups). An organ file from an earlier version that still holds outputs gives them to the global file once, when the global file has none.

#### Channels of each output {#speaker-channels}

Between the count and the faders, one row per output: a button **Output N** that picks it, a name (placeholder **Name, for example: Gallery left**; the name shows on its strip and in every list), and **Stereo** or **Mono**. The output picked shows its device channels and the other outputs as boxes to tick, under the list: **NAME plays on the device channels** and **NAME also plays into**. Stereo takes the channels two at a time: the first two are the output, the rest copies. Each send has its own level, from -60 to +12 dB in steps of 0.5; a double-click sets 0 dB. An output that already plays into the one picked, itself or through others, takes no send back, so no loop can be made: its box is greyed, with the tooltip **NAME already plays into NAME: a send back would make a loop**.

**All stereo, in order** and **All mono, in order** give every output its channels in turn from channel 1, two in stereo and one in mono, without copies.

### Speaker groups {#speaker-groups}

![The Speaker groups page](../images/general-speaker-groups.png)

A rank sent to a speaker group sounds on the group's outputs, note by note. **Add a speaker group** adds one; each group has a name (placeholder **Name, for example: Swell box**; it replaces the group's number in every list of where ranks play), a box per output to tick, a way to spread the notes, and **Remove**. A group without a name is **Speaker group N**. A rank sent to a group with no output ticked is silent. A rank sent to a group or an output you remove plays through the default, on every organ.

| Spread | What it does |
|---|---|
| **Across the octave** (default) | Each note of an octave on the next output; each octave and each stop starts one further on. |
| **Chromatic** | Each note on the next output. |
| **By stop** | Each stop whole on one output, the stops taking the outputs in turn. |

A stop's perspectives, tremulant ranks and mixture ranks sound together on one output.

### Output EQ {#output-eq}

![The Output EQ page](../images/general-output-eq.png)

One output's EQ at a time, chosen in the box at the top: ten bands to start with, up to 32, each a **Peak**, **Low shelf**, **High shelf**, **Low pass**, **High pass** or **Notch** with its frequency, width and gain; **Add** adds a peak at 1 kHz and **Remove band** takes one away. It is a correction for the speaker on that output. It acts after what the output sends to the other outputs, which have their own, and before its meter. The curve shows the output's crossover filters too. A fader moved turns the EQ on; **Flat** puts every band back to 0 dB at the frequency and width it came with. Off or flat, the output is not filtered.

- **Room correction**: a correction filter from a room measurement, per output pair. **Load...** reads the file, **On** switches it, **Clear** takes it away, and a level slider (-24 to +12 dB, 0 dB by default) sets its level on top of the file's own. It acts after the output's EQ and before the crossover filters. See [Room correction](room-correction.md).
- **Profile**: **No profile** or a named EQ. **Save as profile...** keeps the output's EQ under a name, such as the speaker's; **Delete profile** removes it. A profile is the same on every organ, and a change to it reaches every output that follows it.
- **Import...** and **Export...** read and write the EQ as Equalizer APO text. Lines the program cannot use are listed after an import.

### Crossovers {#crossovers}

![The Crossovers page](../images/general-crossovers.png)

One row per output: **High-pass** and **Low-pass**, each **Off** or 20 Hz to 20 kHz, picked from its list or typed in Hz or kHz (`80`, `1.2k`), with its kind: **Butterworth 12 dB**, **Butterworth 24 dB**, **Linkwitz-Riley 12 dB** or **Linkwitz-Riley 24 dB**; a **Delay** of 0 to 100 ms; and **Invert** under **Polarity**. Butterworth is 3 dB down at its frequency, for keeping the lowest or highest notes from a speaker; Linkwitz-Riley is 6 dB down, so a low-pass and a high-pass at the same frequency add up flat. The delay sets drivers at different depths in time: 1 ms is 34 cm. The filters act after the output's EQ and before its meter. All off, the output is not touched. Nothing decides the bands: [A subwoofer, or a speaker of several ways](audio.md#a-subwoofer-or-a-speaker-of-several-ways) gives the steps.

### EQ for all organs {#eq-for-all-organs}

![The EQ for all organs page](../images/general-eq.png)

An equaliser for the speakers and the room, heard on every organ with none of its own. The controls are those of [Organ EQ](organ-settings.md#equalizer): the bands, the presets to choose from and the headphone search. **Reset** sets it off and flat. An organ keeps an EQ of its own with **Save** on its Organ EQ page.

**Stored.** The global file key `defaulteq`.

## Performance

![The Performance page](../images/general-performance.png)

How the audio engine uses the processor, and how many pipes sound at once. Every setting here holds for every organ.

| Control | What it does | Default | Range or options | Takes effect | Shown in |
|---|---|---|---|---|---|
| **Performance** | Sets the audio engine's threads and the number of voices together. Start with **Balanced**. If the sound crackles in a full chord, move down the list until it plays clean. **Steady** helps when other programs run beside the organ. Reads **Custom** when the four settings below match no preset. | **Balanced (default)** | The presets below, and **Custom** | At once | All |
| **Faster audio engine** | Renders several samples at a time with the processor's vector unit. The sound is the same, with more polyphony to spare. The label reads **Faster audio engine: using AVX2** (or SSE2, NEON) when the unit is found. | On | On, off | At once | Advanced |
| **Real-time render threads** | Makes the threads that render the organ real-time threads, so the system runs them first, on the fastest cores: MMCSS on Windows, SCHED_FIFO or rtkit on Linux, the audio workgroup on macOS, audio priority on Android. The label says what it found: **Real-time render threads: using ...**. | On | On, off | At once | Advanced |
| **Render on every logical processor** | Renders the organ on every logical processor, with none kept for the interface, disk streaming and the system: more polyphony on a machine doing nothing else. Off: every processor but one, eight at most. Greyed out while **Render threads** has a number. | On | On, off | At once | Advanced |
| **Bind render threads to processors** | Keeps each render thread on a processor of its own: one on each core first, the fastest cores first. Off: the system places the threads, on any core, efficiency cores included. Apart from **Real-time render threads**. Hidden on macOS, iOS and Android. | Off | On, off | At once | Advanced |
| **Quick sleep** | Render threads with no work left sleep at once and wake on a signal. Gives far more voices on some Macs, where the performance check tries it. | Off | On, off | At once | Advanced |
| **Full processor speed** | Keeps the processor at full speed while audio blocks take 45% of their time or more. Linux leaves many Intel processors at their lowest speed between two blocks. Threads of idle priority keep the processor busy, and other programs keep about 97% of their speed. The processor rests again ten seconds after the heavy playing. Uses more power meanwhile. Under Android the system gives the program the speed it needs, from the time each block takes. Linux on Intel and AMD processors, Android 13 and later. | On | On, off | At once | Advanced |
| **Render threads** | How many threads render the organ, the audio thread included. **Automatic** follows **Render on every logical processor** and shows the count it gives. | **Automatic: N** | **Automatic**, or 1 to the number of logical processors | At once | Advanced |
| **Polyphony limit** | The most pipes that sound at once. Past it, a new pipe takes the place of one that is dying away, or of the quietest. Each choice shows the memory its voices take, which is larger with release streaming on. A lower number keeps a small computer from falling behind on a full organ. A number can be typed in the box. | **Default: N voices (N MB)**: 1,450 voices for each logical processor, at least 1,536, at most 65,536; 1,536 while releases stream | 256, 512, 768, 1024, 2048, 3072, 4096, 6144, 8192, 10240, 16384, 32768, 65536, 131072, 262144 voices, or a number typed, from 64 to 262,144 | At once | Standard |
| **Automatic limit** | When playing takes nearly all the time an audio block lasts, fewer pipes sound at once, release tails first, so the sound does not break up. The limit goes back up as the computer catches up, to the polyphony limit. The status line shows **limit N, N held in time** while it is lowered. | Off | On, off | At once | Standard |
| **Memory limit** | The most the samples and the voice pool of one organ may take. What happens to a larger organ is under [The memory limit](memory.md#the-memory-limit). | **Default: 95% (N GB)** | **Default: 95% of memory**, **50%**, **60%**, **70%** and **90% of memory**, each with its size; a size set in the file shows as itself | At the next load | Advanced |
| **Memory kept free (MB)** | A load stops when the free memory of the computer falls to this many megabytes, so the system and other programs keep room. A lower number loads more of a large organ. A number that is too low makes the system move samples to disk. The sound then breaks up. | Empty: 300 MB, or a tenth of the memory when that is less | A number of megabytes, from 50 to half the memory. Global file key `memreserve`, written only when a number is set | At the next load | Advanced |

The presets:

Each preset sets **Render threads** to **Automatic** and leaves **Bind render threads to processors** as it is.

| Preset | Faster audio engine | Real-time render threads | Every logical processor | Polyphony limit |
|---|---|---|---|---|
| **Most voices** | On | On | On | Twice the default, at least 8192 |
| **Balanced (default)** | On | On | On | Default |
| **Steady** | On | On | Off | Default |
| **Fewer voices** | On | On | Off | 1024 |
| **Fewest voices** | On | On | Off | 512 |

**Stored.** In the global file: `fasterengine`, `realtimethreads` (`audiopriority` on Android), `everyprocessor` and `bindthreads`, each always written as `1` or `0`; `renderthreads`, always written, `0` for automatic; `quicksleep`, always written; `polyphony` and `memlimit`, written only when set; `autovoicelimit 1`, written only while on. [Audio, room and mixer](audio.md#the-audio-engine) describes the engine and the threads.

## MIDI

The console: its keyboards, its pedals, its buttons, its messages and displays. What plays the loaded organ in particular is in the **MIDI** section of [Organ settings](organ-settings.md#midi). [MIDI and consoles](midi.md) explains the channel assignment and learning in depth.

### Keyboards {#keyboards}

![The Keyboards page](../images/general-midi.png)

#### Inputs, channels and outputs

| Control | What it does | Default | Range or options | Takes effect and storage | Shown in |
|---|---|---|---|---|---|
| **MIDI inputs** | One tick box per MIDI input device, plus inputs Masterpiece opens itself (the JACK MIDI port on Linux, the port made by `--virtual-midi`). A device another program holds is shown as **NAME  -  in use by another program; opened when it is free** and stays ticked; Masterpiece opens it when it is released. | All inputs ticked | Each input on or off | At once. Unticked inputs are kept in the global file as `midiinputoff <name>`. | All |
| **Bluetooth MIDI...** | Opens the system's pairing dialog for a Bluetooth MIDI device. Shown where the system offers it. | | | At once | All |
| **MIDI outputs** | A tick box per output port, beside the inputs (under them in a narrow window): the ports that light a console's drawstops and receive the console display and the messages of the Console MIDI page. Ticked ports stay listed while disconnected. Reads **None** when the system has no output. | None ticked | Each output port of the system | At once. Global file key `midioutput <name>`, a line per ticked port. | All |
| **Default channels** | One box for the pedal and one for each of manuals 1 to 5: the channel each keyboard of an organ comes in on, for organs with no channels of their own, each with a box for the device it comes from (**Any device**: every device sending on the channel plays it). An organ with channels of its own keeps them; while it is loaded, a line beside the heading says so. | **-** (none), **Any device** | **-**, 1 to 16; **Any device** and each device known | At once, on the organ loaded too unless it has channels of its own. Global file key `consolechannel <role> <channel> [<device>]`, with role 0 for the pedal and 1 onward for the manuals. | All |
| **Copy from this organ** | Takes the channels of the organ loaded as the default channels. The line beside it names the defaults, such as **Default for organs with no channels saved: Pedal 1; Manual 1 2**. | | | At once. | Standard |
| **Clear default** | Removes the default channels. | | | At once. | Standard |
| **Ignore velocity on newly mapped manuals** | A manual mapped from now on plays every key at the same strength, on every organ. Turn it off for velocity-sensitive keyboards. Manuals already mapped keep their own setting, in their MIDI window. | On | On, off | At once, for manuals mapped afterwards and for organs on the default channels. Global file key `newkeyboardsignorevelocity 0`, written only while off. | All |

> [!NOTE]
> The processor holds the MIDI output ports, so lamps, key echo and the console display work with any window open or none. The ports open again at the next start. A port that is not plugged in keeps its name and its tick.

#### Answering and echoing

| Control | What it does | Default | Range or options | Takes effect and storage | Shown in |
|---|---|---|---|---|---|
| **Send stop changes on the MIDI output** | Sends each stop change on the MIDI outputs, on the message the stop was learned on, so that lit drawstops or a pad controller follow the screen. Off by default because a console that echoes what it just received can latch itself into a loop. | Off | On, off | At once. Global file key `midifeedback 1`, written only while on. | All |
| **Lit**, **Unlit** | The velocity sent to a button when its stop comes on (on a pad grid it picks the colour), and what it is sent when the stop goes off: a Note Off, or a velocity for a dimmer colour. | 127; **Note Off** | 1 to 127; **Note Off**, 0 to 127 | At once. Global file key `midifeedbackvalues <lit> <unlit>`, `-1` for Note Off, written when not the defaults. | All |
| **Send events leave out a console's own message** | For a console that lights its own lamps: a stop moved from the console leaves out the Send event that repeats the same message. | Off | On, off | At once. Global file key `midisendsholdecho 1`. | All |
| **Sustain pedal: controller 64 holds the notes let go** | For directing a choir. While controller 64 is held down, the keys you let go keep sounding, and they stop when it is lifted. The controller works on any channel. A controller 64 learned for something else keeps doing this. | Off | On, off | At once. Global file key `sustainpedal`, written only while on. | All |
| **General Cancel also puts the keyboards back on their own manuals** | After controls have moved a keyboard to another manual, General Cancel returns every keyboard to the manual it started on. | Off | On, off | At once. Global file key `cancelresetskeyboards`, written only while on. | Standard |
| **Stop changes leave the notes already held alone** | Off, a stop or coupler moved while keys are held sounds or stops on those notes at once, as on a console with electric action. On, the held notes keep the pipes they started with until their keys are let go, and only keys pressed afterwards play the new registration. | Off | On, off | At once. Global file key `stopsleaveheldnotes`, written only while on. | Advanced |
| **Debounce: when learning, a key counts once held a quarter second** | For a console whose contacts send stray notes: a shorter note is not learned. Controllers and program changes are learned at once. Leave it off for pistons that send only a short note. | Off | On, off | At once. Global file key `learnnoisefilter`, written only while on. | Advanced |
| **Archive everything played** | Records every MIDI message played into files of their own, one for each stretch of playing. Three boxes beside it: **ends after 10 s of silence**, **30 s**, **1 min**, **2 min**, **5 min** or **10 min** (default 30 s); **up to 100 MB**, **250 MB**, **500 MB**, **1 GB**, **2 GB** or **5 GB** (default 500 MB); **kept 7 days**, **30**, **90** or **365 days** (default 90). Each stretch is a standard MIDI file in `Documents/Masterpiece/Recordings/Archive`, by date. The oldest files go first when the folder passes its size or age. | Off | On, off | At once. Global file keys `archive`, `archivesilence`, `archivemb`, `archivedays`. | Advanced |

Under them, **Clear all mappings** removes every binding of the console and of the organ loaded, at once. The status reads **MIDI mappings: N**, and adds **LEARNING: move a control now** while a learn waits. The button is shown in **Advanced**.

**Stored.** The mapping is written to the user's data folder, and the sample set stays untouched. Bindings for one organ's stops, shoes, manuals and divisionals go to that organ's `.mpmidi` file. Bindings for the console's own actions (the sequencer, generals, page, layout, transpose, temperament, recorder and power buttons) go to `midi/console.mpmidi` and apply to every organ. The files are rewritten after each learned binding.

### Pedals {#pedals}

![The Pedals page](../images/general-pedals.png)

The console's pedals, learned once for every organ: **Expression pedal 1** to **Expression pedal 4**, and the **Crescendo pedal**. The first pedal works the organ's first swell box, the second the next. The row also names the boxes the pedal moves on the organ open. One organ can have other pedals for its boxes, or its own: see [Expression pedals](organ-settings.md#expression-pedals). The crescendo pedal moves the organ's own crescendo, or the player's on an organ without one.

**Player's crescendo on every organ** gives [the player's crescendo](playing.md#the-players-crescendo) to organs with one of their own too, and the crescendo pedal then moves the player's. It is off by default, and an organ already open takes it at its next load. Global file key `playerscrescendo`, written only while on.

**Learn** waits for a pedal: the row reads **Move the pedal now** and the button **Cancel**. **Clear** removes it.

**Closed** and **Open** set the two ends of a pedal that does not reach 0 or 127. Move the pedal to its closed position and press **Closed**. Move it to its open position and press **Open**. The row then shows both values, such as **(12 - 118)**, and every organ uses them. A pedal wired backwards works too: its closed value is the higher one. **Learn** starts over with the whole travel. An organ that maps the box itself keeps its own positions.

### Program buttons {#program-buttons}

![The Program buttons page](../images/general-program-buttons.png)

What the console's buttons do in the program, the same on every organ: panic, the pages and the layouts, the windows, the transposer, the temperaments, the recorder, the volume and more, in a list with what works each. The list has a filter, **Learn**, **Learn in turn**, **Clear** and **MIDI window...**, described under [Stops and controls](organ-settings.md#stops-and-controls).

**Master volume +** and **Master volume -** move the master volume a step with each press. **Volume buttons**, under the list, sets the step (**Step 1 dB** by default, 0.5 to 6 dB) and where the buttons stop (**Lowest -40 dB** and **Highest 24 dB** by default). Global file key `volumebuttons`.

### Combination buttons {#combination-buttons}

![The Combination buttons page](../images/general-combination-buttons.png)

The buttons of the combinations: Set, the generals, the sequencer, the divisionals, the reversibles, the scoped pistons and the two of the crescendo, in a list of the same kind. **Learn in turn** teaches a row of pistons in one go: press them one after another.

You can set the console up here before you load the first organ. The list then names the divisionals by manual, **Pedal** and **Manual 1** to **Manual 5**. The button you learn for **Manual 1: Divisional 2** presses the second divisional of the first manual on every organ. It replaces the button an organ used before. An organ with a copy of its own keeps that copy.

The buttons are the same on every organ. An organ on which a button does something else can keep a copy of its own: learn it with that organ loaded, then **Save for this organ**. The buttons as they were stay for the other organs. **Delete this organ's copy** goes back to them.

| Control | What it does | Default | Range or options | Takes effect and storage |
|---|---|---|---|---|
| **Generals**, **Frames**, **Divisionals**, **Reversibles** and **Scoped pistons**, each with its number, **-** and **+** | How many of each this list and the [Combinations window](playing.md#the-combinations-window) show. **-** and **+** take the same steps in both. A button no longer shown keeps its mapping and its registration. | 10, 0, 5, 0, 0 | 1 to 100, 0 to 100, 1 to 20, 0 to 100, 0 to 100 | At once. Each organ keeps its numbers with its combinations. Every organ has the same while **Same combination buttons on every organ** is on, and a change with no organ loaded turns that tick on. **Frames** is the same on every organ (global file key `framebuttons`). |
| **Same combination buttons on every organ** | The numbers of generals, divisionals, reversibles and scoped pistons in the Combinations window stay as they are now on every organ, so a console's pistons are set up once. A change on one organ is every organ's. | Off | On, off | At once. Global file key `sharedpistoncounts <generals> <divisionals> <reversibles> <scoped>`, written only while on. |

### Console MIDI {#messages-to-the-console}

![The Console MIDI page](../images/general-console-midi.png)

The console's power buttons, and the messages Masterpiece sends to the console. Each message goes out on the ports ticked under **MIDI outputs**. Each learn button opens a menu: the mapping it has (or **Not mapped**), **Learn**, **Clear** and **MIDI window...**. After **Learn**, press or move the control on the console. The button is orange while it waits and green once it is mapped. [MIDI and consoles](midi.md) covers right-click learning on the console itself; the sequencer and the pistons are learned in the [Combinations window](playing.md#mapping-the-pistons-to-a-console), the temperament and transposer buttons in the [tuning panel](playing.md#temperament), and the recorder's buttons in the [Recorder](playing.md#record-and-play-on-the-console).

| Row | Controls | What each does | Shown in |
|---|---|---|---|
| **Power** | **Learn quit**, **Learn power off** | Quit Masterpiece, or quit and shut the computer down, for a console with no screen. Obeyed once Masterpiece has run two minutes, and only on a button held for three seconds; a button whose message has no release is pressed twice within two seconds. Masterpiece saves before it quits. Power off also needs **Allow quitting Masterpiece and shutting the computer down** on the Remote control tab; while it is off a line under the row says so. | All |
| **Ready lamp** | **Off**, **Note** or **Controller**; a channel 1 to 16; a number 0 to 127 | A message that lights a lamp once the organ is ready, blinks once a second while one loads and four times a second while a quit or power-off button is held, and goes out with no organ. | All |
| | **Lit: hex messages**, **Dark: hex messages** | MIDI messages in hex sent when the lamp lights and when it goes dark, as well as the one above; several are separated by commas (`90 3C 7F, B0 14 7F`). | All |
| **On organ load** | Hex messages, **Send now** | Sent each time an organ loads, before any stop moves or lamp lights: for a controller that needs a mode set first, such as a pad grid's programmer layout. Empty sends nothing. **Send now** sends them at once, to try them. | All |
| **On organ unload** | Hex messages, **Send now** | Sent when an organ unloads: before the next organ loads, and when the program quits. For a relay that turns the speakers off. | All |
| **Score app** | **Learn score page -**, **Learn score page +**, then **Sends**: message, channel and two numbers | A piston learned here turns the page in a score app on a tablet or another program: it sends the message chosen (**Note**, **Controller** or **Program change**) on the MIDI outputs, the first number for the next page and the second for the page before. Default: notes 127 and 126 on channel 16. Teach the same message to the score app. The same buttons turn the page of the program's own score panel. | All |

A message field that does not read is outlined in red and keeps its last good value.

**Stored.** In the global file: `readylamp note|cc <channel> <number>`, `readylamplit`, `readylampdark`, `loadmessage`, `unloadmessage` and `scorepage <kind> <channel> <next> <before>`. The learned buttons go to `midi/console.mpmidi`.

### Console display

![The Console display page](../images/general-display.png)

This page drives the text displays on a console's jamb by system exclusive messages through the MIDI outputs. It drives external hardware only. The default prefix 7D sends the Hauptwerk LCD message, which console display units read: two lines of 16 characters per display. Lines 1 and 2 go to the display number and lines 3 and 4 to the next display; with lines 3 and 4 blank, one display is enough. Another prefix sends one message per line for other hardware. Tick a port under **MIDI outputs** on the **MIDI** tab first: the messages leave through the ports that light the drawstops.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Drive a console display** | Switches the display on. | Off | On, off | At once |
| **Display number** | The number of the display on the console. | 0 | 0 to 16383 with prefix 7D; 0 to 127 otherwise | At once |
| **Characters per line** | The width of the display, for a prefix other than 7D. | 32 | 16, 20, 32, 40 | At once |
| **Colour** | The colour of the display's light. Prefix 7D only. | **White** | **Off**, **White**, **Red**, **Green**, **Yellow**, **Blue**, **Magenta**, **Cyan** | At once |
| **Sys-ex prefix (hex)** | The bytes that follow the opening system exclusive byte and introduce a message to this console. 7D is the identifier the MIDI specification reserves for non-commercial use. A prefix that cannot be read falls back to 7D. | 7D | One to eight bytes of 00 to 7F, in hexadecimal, separated by spaces; the field takes up to 23 characters | When the field loses focus or Return is pressed |
| **Send to display** | Sends every line again, for a console connected after the organ loaded. | | | At once |
| **Lines** (four boxes) | The content of line 1 to line 4. | **Organ**, **Temperament**, **Pitch**, **Crescendo** | **(blank)**, **Organ**, **Temperament**, **Pitch**, **Transpose**, **Stops drawn**, **Crescendo**, **Combination set**, **Combination**, **Level**, **General** | At once |
| **Display text** | A preview of the lines as the hardware shows them, between bars that mark where the panel ends. A value longer than the width is cut and a shorter one is padded with spaces. | | | Twice a second |

The fields show: the organ's name; the temperament's name; the pitch as `A=440.0 Hz`; the transposition as `+2`, `0` or `-3`; the number of stops drawn; the crescendo step (0 with the shoe closed); the name of the combination set (`(default)` for the default set); and the stepper's place: `Frame 012` with the sequencer, `L2 G3` with levels of generals (`L2 D3` after a divisional), `-` before any frame; and the level and the general on lines of their own, `Level 2` and `General 3`, or `L2` and `G3` where the label leaves no room. With prefix 7D a message is `F0 7D 01`, the display number as two 7-bit bytes (low byte first), the colour (`00` off, `01` white, `02` red, `03` green, `04` yellow, `05` blue, `06` magenta, `07` cyan), the 32 characters of the two lines, `F7`. With another prefix a message is `F0`, the prefix, the display number, the line number (0 to 3), the text as 7-bit ASCII, `F7`. Accented Latin letters lose their accents; other characters above 7F become `?`. Only lines whose text changed since the last send go out, checked four times a second.

**Notices.** A notice takes the place of the lines on every display while it lasts:

- **Loading**: `Loading 45%` and the name of the organ.
- **Power button held**: `Power off: hold` or `Quit: hold` and the seconds left of the three.
- **Closing**: `Shutting down` and `Please wait`, or `Closing` and `Goodbye`.

Masterpiece clears the displays as it closes.

**Stored.** In the global file as `lcd <on> <display> <width> <line1> <line2> <line3> <line4> <prefix>`: `<on>` is 1 or 0, `<display>` the display number, `<width>` the characters per line, each `<line>` the number of the choice in its box (1 for **(blank)** to 11 for **General**, in the order of the table above) and `<prefix>` the hexadecimal bytes, which run to the end of the line. The colour has its own line, `lcdcolour`. The setup is read again at the next start. The main window sends the display four times a second whether or not this tab is open, so the display follows the organ with any window open or none.

### Controllers {#controllers}

![The Controllers page](../images/general-controllers.png)

The pad controllers, such as a Launchpad: the device, and what each pad does. The same as **Window > Controllers**; see [MIDI and consoles](midi.md). The device is the same on every organ, and the stops on its pads are saved for the organ loaded.

## Sample loading {#sample-loading}

![The Sample loading page](../images/general-sample-loading.png)

How samples are held in memory and what they play through. The settings are every organ's, or a copy of the organ loaded: the label at the top says which are shown, and the three buttons choose who keeps them (see [What a setting reaches](organ-settings.md#what-a-setting-reaches)). When other organs have copies of their own, **Save for all organs** asks: **Keep copies** changes nothing in them; **Delete copies** makes them follow the settings for all organs, and leaves the rest of each organ's settings as it is.

The engine switches act at once. The others take effect the next time an organ is loaded; **Load the organ** is on the organ's [Loading](organ-settings.md#loading) page. In **Simple** the page shows **Memory**, **Sound**, **Releases from disk** and **Short releases**. **Revert changes** returns every control to its state when the page opened. Changes left without a **Save** are kept as the copy of the organ loaded, or for all organs with none loaded.

### Engine switches

**Standard** shows **Wind model**, **Tremulants** and **Play at the original organ's pitch**. **Advanced** shows every row.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Bypass all effects** | Plays the samples with no wind model, tremulants, enclosures or voicing, for a slow computer. While it is on, the switches below it are greyed out. | Off | On, off | At once |
| **Wind model** | Simulates the wind supply. Off uses the constant-volume fast path. | On | On, off | At once |
| **Moving reservoir boards** | Treats the reservoir boards as moving bodies: the wind overshoots and wobbles when a chord lands. | Off | On, off | At the next load |
| **Tremulants** | Applies the organ's tremulants. | On | On, off | At once |
| **Enclosures (swell shades)** | Applies the organ's enclosures. | On | On, off | At once |
| **Voicing** | Applies the level and tuning of the [Voicing](organ-settings.md#voicing) page. With the box off the organ plays as recorded; the adjustments stay in the voicing sets and apply again when the box is ticked. | On | On, off | At once, for the notes that start afterwards |
| **Play at the original organ's pitch** | Plays each pipe at the pitch it had on the original instrument; with the box off, each pipe takes a tempered pitch derived from the keyboard. Pipes without that data always use the tempered pitch. A GrandOrgue organ has no such data: in its original temperament it sounds as recorded, with the box on or off. | Off | On, off | At once, for the notes that start afterwards |

### Memory and sound

Two lists and two switches, shown in every mode. Each takes effect at the next organ load, and any mix of them works.

**Memory** says how the samples are held, from the most memory to the least.

| Memory | What it holds | Sound |
|---|---|---|
| **Uncompressed** (default) | Every sample as recorded | Original |
| **Adaptive compression** | A third to a half of that | Original, to the bit |
| **Full compression** | A third to a half | Original, to the bit |
| **Lossy compression** | Less still, most of all on noisy recordings | Detail under the recording's own noise is removed |
| **Custom** | Shown when **Bits per sample**, **Preload** or **Compression in memory** are set another way; greyed in **Simple** | As set |

**Sound** is **Full stereo** (default), **Mono pedal** or **All mono**. Mono halves the memory of a stereo sample. **Mono pedal** holds the pedal and the key and stop noises in mono and leaves the manuals in stereo; a rank that a manual plays too stays in stereo.

| Switch | What it does | Default |
|---|---|---|
| **Releases from disk** | Keeps the start of each release in memory and reads the rest while it plays. Needs a fast disk. | Off |
| **Short releases** | Each pipe keeps one release, the one for the shortest key press, cut where it has died away and 2 s at most. | Off |

The two lists and the switches are explained in [Memory, loading and streaming](memory.md#memory-and-sound).

### Memory details

**Standard** shows **Preload**, **Bits per sample** and **Releases**. **Advanced** shows every row.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Preload** | How much of each sample is held in memory. An attack is always held to the end of its sustain loop, which in an organ sample lies close to the end of the file. | **Whole samples** | **Whole samples**, **First loop**. A file written by an earlier version may show **Loop + 1 s (earlier choice)** or **Loop + 2 s (earlier choice)**, which stay as they are. A sample whose release is in the same file is always held whole. Bells, drums and noises play to the end of their file, and **First loop** keeps them whole too. | Next load |
| **Bits per sample** | What a held frame costs in memory. **As recorded** keeps each file's 16 or 24 bits. **20-bit** holds a 16-bit file at its own sixteen bits. **16-bit** scales each sample by its own peak first, so a quiet stop keeps the full sixteen bits. | **As recorded** | **As recorded**, **20-bit**, **16-bit**, **32-bit float** | Next load |
| **Releases** | Which of each pipe's releases are loaded. Many organs record a short and a long release per pipe; keeping one uses less memory and loads faster. | **Organ default** | **Organ default**, **Longest only**, **Shortest only**, **None** | Next load |
| **Releases from disk** | Holds only the start of each release in memory and reads the rest from disk while it plays. Releases are the only samples worth streaming: they run several seconds and play once from the start, straight through. Needs a disk that keeps up. | Off | On, off | Next load |
| Stream box (beside the tick) | How much of each release stays in memory when streaming is on. A larger share gives a slow disk longer to catch up. Greyed out while streaming is off. | **First second** | **First second**, **First 25%**, **First 50%**, **First 75%** | Next load |
| **Compression in memory** | Holds 16- and 24-bit samples in a lossless compressed form and decodes them as they play. The sound is identical; memory use is lower. Greyed for **20-bit** and **32-bit float**. | Off | On, off | Next load |
| Compression box (beside the tick) | How hard the samples are compressed. **Adaptive compression**: lossless, a third to a half of their memory. **Medium compression**: about half. **Full compression**: about a third, for more processor time per voice. **Lossy compression**: the low bits under each sample's own noise floor rounded away, then coded as **Full compression**; see [Lossy compression](memory.md#lossy-compression). | **Full compression** | **Adaptive compression**, **Medium compression**, **Full compression**, **Lossy compression** | Next load |
| **Sample rate** | Converts samples to this rate while loading. A 96 kHz set on a 48 kHz device is held at twice the size it needs otherwise. Only the two lower rates are offered. | **As recorded** | **As recorded**, **48 kHz**, **44.1 kHz** | Next load |

A change to a setting that decides what the sample cache holds (resident format, mono, compression, streaming, preload, sample rate, releases, release length) rebuilds the cache at the next load. While such a change is pending the page shows **The cache is rebuilt when this window closes. It can take several minutes.** The cache itself is set on the [General](#general) page.

### Releases

**Standard** shows **Release length**. **Advanced** shows every row.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Release length** | Each release is kept up to this length and fades out over its whole length. Bells and chimes ring to this length as recorded and die away over one more second. A shortened release is always held in memory. Useful for an organ played in a room with its own reverberation or under an impulse response. The two shortest end a note quickly, as a tracker action does: for fast repeated notes. **Releases** set to **None** loads no release at all, for a player with an external reverb. | **Whole** | **Whole**, **Up to 0.15 s**, **Up to 0.3 s**, **Up to 0.5 s**, **Up to 1 s**, **Up to 1.5 s**, **Up to 2 s**, **Up to 3 s**, **Up to 4 s**; another length set in the file shows as itself | Next load |
| **Tail cutoff** | A release tail stops once it has stayed below this level for a twentieth of a second. A fast passage on many stops leaves hundreds of tails sounding far below hearing, each costing as much as a note. Each tail is judged alone, so with many stops drawn -80 dB can end the last decay of a full chord audibly early. | **-90 dB** | **Never**, **-80 dB**, **-90 dB**, **-100 dB** | At once; saved with the organ |
| **Short note release** | A note let go during its attack has not reached the level its release was recorded from. **Scaled** starts the release lower, up to the recorded level at the end of the attack. **Scaled and faded** also lets it die away sooner, for so short a note had no time to fill the room: in a church that rings for 5 s, a note of 50 ms ends after 1.2 s. A note held for 0.1 to 0.35 s or longer, by the length of its release, rings to the end. | **Recorded** | **Recorded**, **Scaled**, **Scaled and faded** | At once; organ file `releaseshortgain`, `1` scaled, `2` scaled and faded |
| **Release crossfade** | How long the held sound and its release overlap when a key is let go. A definition that gives no overlap, or a very short one, can click or cut the sound off abruptly; a longer crossfade smooths it. **Organ default** keeps the definition's own. | **Organ default** | **Organ default**, **10 ms**, **25 ms**, **50 ms**, **100 ms**, **200 ms** | At once; organ file `releasexfademin <ms>` |
| **Crossfade curve** | How the two levels move through the overlap. **Straight**: each side's level moves evenly. **Equal power**: the loudness stays even through the overlap. **Exponential**: the held sound dies away as a pipe does, and the release takes over. | **Straight** | **Straight**, **Equal power**, **Exponential** | At once; organ file `releasecurve <0-2>` |
| **Release buffer** | How much of each streamed release a voice reads ahead of where it plays. **Automatic** times reads of the organ's own files at each load: a quarter of a second on an SSD, up to 2 s on a hard disk; with an organ loaded it reads **Automatic (N s)**. A longer buffer gives a busy disk more time and uses more memory per voice. Greyed while streaming is off. | **Automatic** | **Automatic**, **0.25 s**, **0.5 s**, **1 s**, **2 s** | Next load |

Each release starts where it joins the sustain, aligned by phase, and crosses over from the sustain at a length set by the pipe's pitch. This needs no setting.

## Remote control

![The Remote control page](../images/general-remote.png)

The web console and the control API, for a tablet or another program on the same network. Present in the standalone application. [Remote control](remote.md) describes the web console, the API, SysEx and OSC in depth.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Serve the web console and the control API on this network** | Starts the web server. | Off | On, off | At once |
| **Port** | The HTTP port of the web console and the API. | 8080 | A port number | At once |
| **Token** | A word every request that changes something must carry. | Empty | Text | At once |
| **Allow changes from the network** | Lets the network draw stops and move controls. Off, the network can only read: the stops drawn, the levels, the organ loaded. | On | On, off | At once |
| **Allow quitting Masterpiece and shutting the computer down** | Lets the API quit the program and power the computer off, and the power-off button of the Console MIDI page work. Shown in the **Simple** display mode too. | Off | On, off | At once |
| **This computer only** | Serves the page, the API and OSC on 127.0.0.1 only. | Off | On, off | At once |
| **Answer the same requests over MIDI (System Exclusive)** | The same protocol over system exclusive messages, on the MIDI inputs and the MIDI outputs, under a unit number. | Off, unit 0 | On, off; unit 0 to 126 | At once |
| **Answer the same requests over OSC** | The same protocol over OSC, on a UDP port. | Off, port 9000 | On, off; a port number | At once |
| **Open in the browser** | Opens the web console in the system's browser. | | | At once |

**Stored.** In the global file: `api`, `apiport`, `apiwrite` (`0` while changes are refused), `apitoken`, `apipoweroff`, `apilocal`, `apisysex`, `apisysexunit`, `apiosc`, `apioscport`.

## Diagnostics

![The Diagnostics page](../images/general-diagnostics.png)

Masterpiece always keeps a log of the session and the previous one beside it. The log and the report on this tab are what a bug report needs. The tab opens from **Help > Diagnostics...**. The text at the top of the tab gives the log's path, or **No log is being written.**

| Control | What it does | Default | Takes effect |
|---|---|---|---|
| **Open the log folder** | Shows the log file in the system's file manager. Absent on phones and tablets. | | At once |
| **Run the checks** | Tests the folders Masterpiece writes to, the audio, the organ and its files, and prints the result in the box below. | | At once |
| **Copy the report** | Copies the checks (run first if the box is empty) and the last 200 lines of the log to the clipboard, to paste into a bug report. | | At once |
| **Send the report and the log** | Shares the report, the log and the previous log through the share sheet. Present only on phones and tablets. | | At once |
| **Log every MIDI message and what became of it** | The same as `--log-midi`: which manual, stop or control each message reached and, when nothing sounded, why. For keys or pedals that do nothing, or the wrong thing. | Off | At once; lasts until Masterpiece closes |
| **Log every key release: the release played, its length and start** | The same as `--log-releases`: the release chosen for each key release, its length and where it started. | Off | At once; lasts until Masterpiece closes |
| **Log audio blocks: late ones and the slowest, once a second**, **Log render threads, once a second**, **Log voices: sounding, the most at once, the pool, once a second**, **Log compression, once a second**, **Log disk streaming: reads and underruns, once a second**, **Log memory: the samples resident, once a second** | Each writes one line a second to the log (`log: <type>: <figures>`), and its figures go into **Copy the report**. | Off | At once; lasts until Masterpiece closes |
| **Export the diagnostics** | Saves a `.zip` with the report, the logs, the settings, these counters and `cache-history.txt`, the last 200 cache outcomes with their reasons, to attach to a bug report: `masterpiece-diagnostics-<date>-<time>.zip`. | | At once |
| **Automatic setup** | The same as on the Device page. See [Automatic setup](#automatic-setup). | | At once |
| **Check for updates daily** | Reads the newest version's number from GitHub, a few bytes, once a day, and offers the download page when it is newer. **Help > Check for updates...** checks at once. See [Files and folders](files.md#privacy). | On | At the next start; `updatecheck` in the global file |

The report box is read-only and shows **Run the checks to see what Masterpiece finds on this device.** until the checks have run. See [Command line](command-line.md) for the log and its options.

### What the checks test

Each line of the report starts with `ok` for a passed test, `FAILED` for a failed one, or spaces for a fact with nothing to pass.

| Line | What it tests |
|---|---|
| Header | The Masterpiece version, the operating system and the device; the number of processors and the memory in MB; the time of the check. Facts only. |
| **Settings folder** | The user's data folder. The check creates it if it is missing, writes a small file `.masterpiece-check`, reads it back and deletes it. It reports the path, whether it can be written and the free space in GB. |
| **Sample cache** | The same write test for the cache folder in use, with the free space. |
| Cache folder chosen | Appears as `FAILED` when the folder chosen under **Cache folder** cannot be used and the usual one is in use instead. |
| **Temporary folder** | The same write test for the system's temporary folder. |
| **Cache files** | The number and total size of the `.mpcache` files in the cache folder. A fact. |
| **Organs unpacked from their archives** | The number of folders in `Packaged`, where package archives are unpacked. A fact. |
| **Log** | Passes when the log file exists; reports its path and size in KB. Fails when no log is being written. |
| Keyboards | One line per keyboard of the organ loaded: its number and name, its stops, and the channels and devices that play it, such as `Keyboard 2 "Great": 24 stops; played by channel 2 of any device`. Facts only. |
| **Audio** | Passes when the audio device runs; reports its rate and block size in frames. Fails with **Audio: not running**. |
| **MIDI inputs** | The names of the MIDI inputs the system lists, or `none`. A fact. |
| **Organ** | When an organ is loaded: passes when its definition file still exists. Without an organ the line reads **No organ is loaded**. |
| The organ's definition | Passes when the definition file can be read. |
| **Organ folder** | Passes when the folder that holds the organ's installation packages exists. |
| Organ counts | The number of ranks, stops and console pages. A fact. |
| **Samples kept as** | The resident format, the memory limit (**not set** for the default) and the number of stream underruns. A fact. |
| **Impulse response** | The name of the loaded impulse response, or `none`. A fact. |
| Wind and tremulants | The state of the wind model and the tremulants of the loaded organ. |
| Documents lent by the Files app | On iPhone and iPad: the number of documents the Files app has lent, with a pass or fail for each according to whether it can be read now. |

The report also has a line per keyboard of the loaded organ (its stops, and the channel and device that play it, or why nothing does), a **Disk streaming** section (underruns, reads and their times) and a **Latency** section (block, device latency, render time per block and late blocks), each with advice when a figure is poor.

**Stored.** The log is `masterpiece.log` in the data folder, and the run before it is `masterpiece.previous.log`. The logging switches return to off at every start.

## Back up and restore

The **File** menu holds three items for the settings, on computers. The **Organ** menu holds the last two.

| Item | What it does |
|---|---|
| **Export organ settings...** | Writes a zip file holding the loaded organ's own settings: its MIDI map, its combinations, its split keyboard and its organ settings. |
| **Export settings...** | Writes a zip file holding every setting, the program's own and each organ's. The audio device stays with the computer. |
| **Import settings...** | Reads a zip file written by one of the export items and puts the settings back. A file that is not one of ours is refused, and nothing changes. |
| **Copy settings from another organ...** | Takes the MIDI map, the combinations, or the mixer and voicing from another organ, each on its own toggle. The mixer and voicing are the speakers and levels of the ranks, the mixes, the voicing and the tremulant speeds. |
| **Clear organ settings...** | Makes the organ loaded open as new: everything set for it goes. For an organ whose settings went wrong, and for the next organist at the same computer. |

Every import, every copy and every clearing saves what was there first, in the `backups` folder, and says where. **Import settings...** brings a file from that folder back. The export and import dialogs start in the folder used last.

The mixer and voicing of one organ mean something only between versions of the same organ, a demo and the full set: the ids of stops, ranks and pipes must be the same. The dialog says how many of the ranks and pipes the other organ names are in this one.

## Where settings are kept

Masterpiece keeps everything in text files in its data folder.

| System | Data folder |
|---|---|
| Windows | `%APPDATA%\Masterpiece` |
| macOS | `~/Library/Masterpiece` |
| Linux | `~/.config/Masterpiece` |

The sample sets are left untouched. [Files and folders](files.md) lists the whole folder.

### The global file

The global file is `settings.mpglobal` in the data folder. It holds what belongs to the program and the machine, and the defaults an organ starts from before its own file is applied. The file is plain text. The first line is the comment `# Masterpiece defaults for organs that have no settings of their own`; every other line is a key, a space and a value, and the value is taken whole so that a path may contain spaces. Lines that start with `#` are ignored. Masterpiece rewrites the whole file at each change, so edit it only while Masterpiece is closed.

| Key | Value | Written by |
|---|---|---|
| `reopenlastorgan` | `1` or `0`. Always written. | **Reopen the last organ when Masterpiece starts** on the General page |
| `startfullscreen` | `1` while the setting is on; absent while it is off. | **Start Masterpiece in full screen** on the General page |
| `organsopenon` | `panel` or `twopanels`; absent for the console. | **Open organs on** on the General page |
| `updatecheck` | `0` when the update check is off; absent while it is on. | **Check for updates daily** on the Diagnostics page |
| `updatecheckedat` | Seconds since 1970 of the last update check. | The update check |
| `api`, `apiport`, `apiwrite`, `apitoken`, `apipoweroff`, `apilocal`, `apisysex`, `apisysexunit`, `apiosc`, `apioscport` | The remote control settings. | The **Remote control** page |
| `readylamp`, `readylamplit`, `readylampdark`, `loadmessage`, `unloadmessage` | The messages to the console. | The **Console MIDI** page |
| `speakerkeepalive` | The level in dB, -80 to -40. Written only while on. | **Keep portable speakers awake** |
| `startvolume` | The starting volume in dB, -40 to 0. Written only below 0 dB. | **Starting volume** on the Device page |
| `memlimit` | The sample memory limit in MB. Written only when set. | **Memory limit** on the Performance page |
| `defaulteq` | `<on> <gain> <band 1> ... <band 10>`, and the frequencies and widths when a band has moved. Written only while the default EQ is on or not flat. | **EQ for all organs** in the Audio section |
| `polyphony` | The voice limit. Written only when set. | **Polyphony limit** on the Performance page |
| `autovoicelimit` | `1` while the automatic limit is on. Written only while on. | **Automatic limit** on the Performance page |
| `quicksleep` | `1` or `0`. Always written. | **Quick sleep** on the Performance page |
| `fullclock` | `1` or `0`. Always written. | **Full processor speed** on the Performance page |
| `running` | The path of the organ being loaded or played. Removed at a clean exit; one still present at the next start means the last session ended unexpectedly, which the log records. | The crash guard |
| `language`, `textsize`, `textfont` | The language code, the text size in percent and the font. Written only when not the default. | The General page |
| `style` | Five words for the five parts of the style, such as `gold modern bevel gold 1`. The last one is `1` with round pistons and `0` without. Absent for **Standard**. | **Style** on the General page |
| `styleuser` | The same five words, then the name. One line for each saved style. | **Save style...** on the General page |
| `metronome` | `<bpm> <beats> <level>`, then the sound: the tempo, the beats per bar, the level. | The **Metronome** window |
| `metronomeoutput`, `metronomewindow` | The output pair of the click (written when not **Main**), and the window's place. | The **Metronome** window |
| `limiter` | `<on> <ceilingDb> <releaseMs>`. | **Output limiter** on the **Device** page |
| `compressor` | `<on> <thresholdDb> <ratio> <attackMs> <releaseMs> <makeupDb> <Hz>`. | **Output compressor** on the **Device** page |
| `loadticks` | `1` or `0`. Always written. | **Click at each 10% while loading** on the General page |
| `cancelresetskeyboards` | `1`. Written only while on. | **General Cancel also puts the keyboards back on their own manuals** |
| `emptycombinationsclear` | `1`. Written only while on. | **Empty combinations clear the stops** in the combinations window |
| `stopsleaveheldnotes` | `1`. Written only while on. | **Stop changes leave the notes already held alone** |
| `sustainpedal` | `1`. Written only while on. | **Sustain pedal: controller 64 holds the notes let go** |
| `pedalcombinationscoupled` | `1`. Written only while on. | **Pedal with** in the combinations window |
| `learnnoisefilter` | `1`. Written only while on. | **Debounce: when learning, a key counts once held a quarter second** |
| `archive`, `archivesilence`, `archivemb`, `archivedays` | The archive switch, and its silence in seconds, size in MB and age in days, each written when it differs from the default. | **Archive everything played** |
| `combinationsontop`, `combinationsview` | `1` while on top; the view, `1` combinations only, `2` sequencer only. Written only when not the default. | **Always on top** and the view box in the combinations window |
| `cachewhileplaying` | `1`. Written only while on. | **Cache saving** set to **During silences** |
| `playwhileloading` | `1`. Written only while on. | **Play while loading** |
| `whenmemoryfull` | `0`. Written only for **Stop loading**. | **When memory is full** |
| `countplayed` | `0`. Written only while off. | **Count played notes** |
| `showloadedstops` | `0`. Written only while off. | **Show loaded stops** |
| `loadfirst` | `2` most played, `3` main manual, `4` whole ranks. Written only for a choice other than **Last session**. | **Load first** |
| `samplecache` | `0` off; on otherwise. Always written. | **Sample cache** on the General page |
| `setoffafterstore` | `1`. Written only while on. | **Set turns off after storing** in the combinations window |
| `pistonsleavebass` | `1`. Written only while on. | **Pistons leave the bass coupler** in the combinations window |
| `pistonsstaylit` | `1`. Written only while on. | **Pistons stay lit until another is pressed** in the combinations window |
| `stepperlevels`, `levelsize`, `levelsfromzero` | The sequencer as levels of generals, the generals in a level, and levels numbered from 0. Written only when not the default. | The sequencer's box in the combinations window |
| `divisionallevels` | `1`: the divisionals have a level of their own. Written only while on. | **Own level** in the combinations window |
| `showkeys` | `0`. Written only while off. | **View > Highlight played keys** |
| `smallpagesfill` | `1`. Written only while on. | **View > Scale small pages to fit** |
| `rememberwindows` | `0`. Written only while off. | **View > Remember window positions** |
| `stoplistsize`, `pistonsize`, `bigframenumber` | The sizes of the stop list and the pistons, `1` Large or `2` Larger, and the large frame number. Written only when not the default. | **View > Stop list size**, **Piston size**, **Large frame number** |
| `playerbar` | `0`. Written only while the bar is closed. | **View > Player bar** |
| `topbar` | The controls of the top bar in their order, with commas between them: `volume`, `set`, `frame`, `tuning`, `save`, `panic`, `cancel`, `record`, `showscope`, `setscope`, `metronome`, `midi`, `fullscreen`, `space`; `none` for no control. Written only when not the standard bar. | **View > Arrange top bar...** |
| `narrowstrips` | `1`. Written only while on. | **Narrow strips** on the Outputs and the Levels pages |
| `displaymode` | `simple`, `standard` or `professional`. Always written. | **Display mode** on the General page (`professional` is **Advanced**) |
| `fasterengine`, `realtimethreads` (`audiopriority` on Android), `everyprocessor`, `bindthreads` | `1` or `0`. Always written. | The Performance page |
| `renderthreads` | The number of render threads, `0` for automatic. Always written. | **Render threads** on the Performance page |
| `midiinputoff` | A device name. One line per unticked input. | **MIDI inputs** |
| `midioutput` | The name of a ticked MIDI output port, a line each. A port that is not plugged in keeps its name. | **MIDI outputs** |
| `scorepage` | `<kind> <channel> <next> <before>`. | **Score app** on the Console MIDI page |
| `midifeedback`, `midifeedbackvalues`, `midisendsholdecho` | The echo switch, its lit and unlit values, and the leave-out switch. | The **Keyboards** and **Combination buttons** pages |
| `newkeyboardsignorevelocity`, `sharedpistoncounts`, `consoledivisionals` | Velocity for manuals mapped from now on (written only while off); the shared numbers of generals, divisionals and reversibles (written only while on); the divisionals learned with no organ loaded, each as its manual times 100 plus its piston. | The **Keyboards** and **Combination buttons** pages |
| `combinationsfolded` | The folded sections of the Combinations window: 1 the generals, 2 the divisionals, 4 the reversibles, 8 the scoped pistons, added together. Written when not 0. | The headings of the Combinations window |
| `framebuttons` | The numbered frame buttons the Combinations window shows, 10 to 100 in tens. Written when not 0. | **Frames**, **-** and **+** in the Combinations window |
| `learnalsosends` | `1`. Written only while on. | The learn option of an object's MIDI window |
| `consolechannel` | A role (0 for the pedal, 1 onward for the manuals), a channel 1 to 16 and, when one is chosen, a device. | **Default channels** and **Copy from this organ** on the Keyboards page |
| `eqpreset`, `eqpresetnext` | The player's EQ presets. | **Save as preset...** on the **Organ EQ** page of Organ settings |
| `library` | A folder holding a sample library (an `OrganInstallationPackages` folder beside it). Added when an organ is loaded from such a folder, and for the standard library folder of a Hauptwerk-format installation when it exists. | Opening organs |
| `lcd` | `<on> <display> <width> <line1> <line2> <line3> <line4> <prefix>`. The prefix is the hexadecimal bytes, separated by spaces. | The **Console display** page |
| `lcdcolour` | `0` to `7`: off, white, red, green, yellow, blue, magenta, cyan. Written when not 1. | **Colour** on the **Console display** page |
| `cachedir` | The cache folder, which also holds `Packaged/`. Absent for the default. | **Cache folder** on the General page |
| `organsfolder`, `organsfolderconfirmed` | The folder organ packages are installed into, and whether the player has confirmed it. | **File > Install organ package...** |
| `packagedir` | The package folder. Absent for none. | **Package folder** on the General page |
| `backupdir` | The folder the settings exports and imports last used. | **Export settings...**, **Import settings...** |
| `lastorgan` | The definition of the organ opened last. | Opening an organ |
| `openfolder` | The folder the last organ was chosen from. | The **Open** window |
| `dialogfolder` | A kind and a folder: `ir`, `midi`, `recording` or `scala`, then the folder where that kind of file dialog was last used. | The file dialogs of **Load impulse response...**, the recorder and the tuning panel |
| `favourite`, `favouriteuse`, `favouritesort` | `<kind> <slot> <name> \| <target>`: the kind is `organ`, `temperament` or `combinationset`; how often and when each was used; the order of the list. One list serves the program and every plugin instance on the computer; an instance reads it again when another has written it. | The favourites in the **Open** window and the tuning panel |
| `favouriteoffered` | An organ's definition, offered once as a favourite on Quit. | The question **Add to the favourites?** |
| `lasttab` | `<tab> \| <definition>`: the page, panel or score tab last chosen on that organ. | The page tabs |
| `hiddentab` | `<page> \| <definition>`: a page tab hidden on that organ, one line a page. | **Hide this tab** on a page tab |
| `buses`, `busname`, `defaultroute`, `busir`, `buseq`, `busfilt`, `livepair`, `groups`, `groupname` | The outputs, the same for every organ: their device channels and sends, names, the default destination, rooms, EQ, crossovers, faders, speaker groups and their names. | The pages of the **Audio** section, at once |

**Save for all organs** on **Sample loading** writes the settings every organ shares to the global file: `storage`, `mono`, `compress`, `releases`, `releaselength`, `releasecutoff`, `rate`, `stream`, `streamhead`, `streamheadpct`, `releasebuffer`, `preload`, the engine switches (`simple`, `wind`, `bellows`, `tremulant`, `enclosure`, `voicing`, `originalpitch`). The master volume stays out of the defaults: an organ opened for the first time starts at the volume in force, at most 0 dB. These are described under [Where the organ's settings are kept](organ-settings.md#where-the-organs-settings-are-kept). The outputs are always in the global file and need no **Save for new organs**. An organ that has a file of its own takes the values from that file. The obsolete keys `reopenlast`, and `cache` in an organ file, are ignored when read.

### Other files

| File | Content |
|---|---|
| `organs/<organ key>.mporgan` | The settings of one organ: [Organ settings](organ-settings.md). |
| `midi/<organ key>.mpmidi` | The MIDI mapping of one organ. |
| `midi/console.mpmidi` | The console's own actions, valid for every organ. |
| `combinations/<organ key>.mpcomb` and `combinations/<organ key>.<set>.mpcomb` | The combination sets of one organ. |
| `split/<organ key>.mpsplit` | The split keyboard of one organ ([Split keyboard](split-keyboard.md)). |
| `audio.xml` | The audio device setup, written when Masterpiece quits. |
| `window.txt` | The place and size of the main window. |
| `cache/` | The sample cache, unless **Cache folder** names another. |
| `masterpiece.log`, `masterpiece.previous.log` | The logs of this session and the one before. |

The organ key names a file after the organ and keeps the file when the sample set moves or is renamed. It is the organ's name reduced to letters and digits (spaces, hyphens and underscores become hyphens, at most 48 characters), a hyphen, and the unique organ identifier of the definition. A definition without an identifier uses `p` and 16 hexadecimal digits that are a hash of its path.
