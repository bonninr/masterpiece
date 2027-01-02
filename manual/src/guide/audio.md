# Audio, room and mixer

This page covers everything between the organ and the loudspeakers: the audio device and its latency, the signal chain, the outputs and the mixer, the impulse-response room, the player's voicing of ranks and pipes, the master level, the metronome, and what to do when the sound breaks up. Use it to set up a device for low latency, to place a dry organ in a room, and to find the cause of dropouts. To even out what your speakers and your room do to the sound, see [Room correction](room-correction.md).

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/AWNcSe_ND7s?rel=0" title="Tutorial 9: Outputs, mixer and room" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

The controls described here are on the **Audio** and **Performance** tabs of **Settings**, on the **Outputs**, **Voicing**, **Organ EQ** and **Reverb** tabs of Organ settings (each opened from the **Organ** menu), and in **Window > Metronome**. The memory and loading choices that decide how many voices a machine can render are in **Settings > Sample loading...**; see [Memory, loading and streaming](memory.md) and [Small, medium and large organs](sizing.md).

## The signal chain

Each audio block passes through these stages, in this order.

| Stage | What it does | Bypassed by Bypass all effects |
|---|---|---|
| Voices | Every sounding pipe is rendered on the output its rank is routed to (see [Output routing](#output-routing-and-the-mixer)) and, where its rank is enclosed, filtered by its swell shades | Shades and tremulants are bypassed; the voices play |
| Sends into the output | What other outputs play into this one, through its fader | No |
| Output room | The room of an output past the first, on the **Reverb** tab under **Other output pairs** | Yes |
| Output EQ, room correction and crossover | The output's own EQ, then the room correction of its pair, then its high-pass, low-pass, delay and polarity; then its meter | No |
| Organ EQ | The ten-band equaliser of **Organ settings > Organ EQ** | Yes |
| Reverb | The organ's impulse-response room, on the first output | Yes |
| Organ trim and master level | The organ's own output trim and the master fader, applied as one multiplication | No |
| Output compressor | Brings the loud passages towards the quiet ones, where the compressor is switched on | No |
| Output limiter | Holds the output under a ceiling, where the limiter is switched on | No |
| Audio recorder | Captures the signal at this point, so a recording does not contain the metronome | No |
| Metronome, load-progress clicks, speaker keep-alive tone | Added after the fader | No |
| Level meter | Reads the finished block | No |

The **Bypass all effects** box in **Settings > Sample loading...** switches off wind model, tremulants, enclosures, the Organ EQ, the rooms and detuning; the output EQ and crossover stay, because they correct the speakers. The per-rank and per-pipe level and tuning of the **Voicing** tab, the organ trim and the master level stay active, because each is a single multiplication or ratio taken when a note starts. The shelves, pan and width of the **Voicing** tab are filters, so they need the effects. The per-rank and per-pipe voicing follows the **Voicing** box of **Settings > Sample loading...**; see [Relation to the Equalizer](#relation-to-the-organ-eq).

The output compressor and limiter follow their own switches on **Settings > Audio > Device...** and keep working with **Bypass all effects** on.

## The audio device

Open **Settings > Audio > Device...**. The page is the device selector with two additions below it, a latency line and the **Keep portable speakers awake** control, and under them the output preset, compressor and limiter ([Output compressor and limiter](#output-compressor-and-limiter)).

![The Device page](../images/general-audio.png)

### Driver types

The **Audio device type** box lists the driver types the system offers. It appears when more than one type exists.

| System | Driver types | Notes |
|---|---|---|
| Windows | **Windows Audio**, **Windows Audio (Low Latency Mode)**, **Windows Audio (Exclusive Mode)**, **DirectSound**, **ASIO** | ASIO is compiled into every Windows build and lists the ASIO drivers installed on the machine. With an ASIO driver the **Control Panel** button opens the interface's own panel. |
| macOS | **CoreAudio** | |
| iPhone and iPad | **iOS Audio** | |
| Linux, Raspberry Pi | **ALSA**, **JACK** | JACK is compiled into the Linux builds and listed when the JACK library (`libjack.so.0`) is present, which includes the JACK layer of PipeWire. The JACK client is named `Masterpiece`. |
| Android | **Android Oboe** | Oboe prefers AAudio, which Android provides from version 8.0 (API 26), the lowest version the app supports. |

### Selector controls

| Control | What it does | Takes effect |
|---|---|---|
| **Audio device type** | Chooses the driver type | At once |
| **Output** (**Device** on drivers that join inputs and outputs) | Chooses the output device | At once |
| **Active output channels** | Lists the device's output channels as stereo pairs. The program opens two, and as many as the outputs name when the device has them. | At once |
| **Sample rate** | The rates the device offers | At once |
| **Audio buffer size** | The buffers the device offers, each shown as `N samples (X ms)` | At once |
| **Test** | Plays a test tone on the output | At once |
| **Control Panel**, **Reset Device** | Shown for drivers that have their own control panel (ASIO) | |

The selector offers one to 1,024 output channels and no input channels. On Linux the **Output** list shows only the ALSA devices that open: each is tried once, the device in use and the `default` and `pulse` entries always stay, and the full list returns when every test fails. A device plugged in or out refreshes the list. The advanced options are visible. The MIDI inputs and the MIDI outputs are on the **Keyboards** page; see [MIDI and consoles](midi.md). A change to device, rate or buffer size stops the device and starts it again; sounding notes stop while the engine rebuilds its voice pool.

### Latency

The line under the selector reads: **Note delay: X ms (buffer Y ms, output Z ms)**, with **room correction W ms** added while a correction filter plays. X is the sum of the buffer length, the output latency the driver reports and the delay of the room correction. **Automatic setup**, at the right end of the line, measures the computer on a generated organ and sets the engine settings that give the most voices; driver, rate and buffer stay as they are. See [Automatic setup](general-settings.md#automatic-setup). The line updates whenever the device changes. The convolution of the room is partitioned with a head at the audio block size, so it adds no latency of its own.

The keyboard-to-sound time also contains the delay of the MIDI interface and of the console, which the line does not include.

| Goal | Choice |
|---|---|
| Lowest latency | A native low-latency driver (ASIO on Windows, CoreAudio on macOS, ALSA or JACK on Linux) with a small buffer. At 48 kHz, 128 to 256 samples gives 2.7 to 5.3 ms of buffer. |
| Safety | A buffer of 256 to 512 samples. The first-run wizard recommends this range for most machines. |
| Large organs, many stops, convolution | The larger buffer. A buffer that is too small makes late blocks (see [Audio dropouts](#audio-dropouts)). |

A first start, and any start where the saved setup failed, sets the buffer to the smallest available size of at least 20 ms (1,024 samples at 48 kHz), or the largest when none is that long. A setup that the player saved is left as it is.

### What happens at start and when the device changes

- The setup (driver, device, rate, buffer, channels) is written to `audio.xml` in the `Masterpiece` folder of the user's application data when the program exits. A crash loses the changes of that session.
- At start the saved setup is opened. If it fails to open, or opens with no active output channel, the factory default device is used and the reason is written to the log.
- A device that opens below 44.1 kHz (some virtual outputs default to 8 kHz) is moved to 48 kHz, or to 44.1 kHz when 48 kHz is missing.
- A MIDI input that another program holds is retried every three seconds.
- The latency line follows every change the device manager reports and is empty while no device is open.

The program renders at the device's sample rate. A sample set recorded at another rate is converted as it loads when **Sample rate** in **Settings > Sample loading...** is set to 48 kHz or 44.1 kHz; with **As recorded** each sample is retuned once at load to its pipe's pitch and the device rate, so a voice plays without interpolation while its pitch holds still; a pitch that moves while sounding, and every pipe after a temperament or pitch change until the organ is loaded again, is resampled during play. Where the samples are at half the device's rate, such as 48 kHz on a 96 kHz device, the voices render at that rate, with half the work, and each output is raised to the device rate once, which adds a few frames of latency. Pipes recorded at a lower rate are brought to it as they load, and up to one sample in ten may stay lower, so a noise at 44.1 kHz does not hold the organ back.

### Keep portable speakers awake

| Field | Value |
|---|---|
| Name | **Keep portable speakers awake**, with a level slider beside it |
| What it does | Adds a 20 Hz sine under the organ so that a battery speaker on a cable never sees silence, switches itself off, and swallows the first notes while it wakes. The tone is added after the recorder, so recordings do not contain it. |
| Default | Off |
| Range | The slider runs from -80 dB to -40 dB in 1 dB steps and is shown at -60 dB when the box is off |
| Takes effect | At once |
| Stored | Program-wide, as `speakerkeepalive` in `settings.mpglobal` |
| Advice | Raise the level when the speaker still sleeps; lower it when the tone is audible |

### The audio engine

**Settings > Performance** sets how the engine uses the processor. Its **Performance** preset moves the four settings below together; [Settings](general-settings.md#performance) lists the presets.

**Faster audio engine** renders several samples per instruction with the processor's vector unit. The box label shows what was found: **Faster audio engine: using AVX2**, **using SSE2** or **using NEON**, or **Faster audio engine: not available on this processor**.

| Unit | Processors |
|---|---|
| AVX2 | x86-64 processors with AVX2, checked at start |
| SSE2 | Every x86-64 processor without AVX2, four frames at a time |
| NEON | ARM processors |

| Field | Value |
|---|---|
| Default | On |
| Takes effect | At once; a chord can be played with the box on and off to compare. The state is written to `settings.mpglobal` as `fasterengine` |
| Stored | Program-wide |
| Environment | `MASTERPIECE_SIMD=0` forces the per-frame path whatever the box says |
| Advice | Leave it on. It gives more polyphony for the same CPU. Turn it off to rule it out when something sounds wrong. The log records the active path as `audio engine: faster (AVX2)` or `audio engine: per-frame`. |

### Real-time render threads

A large organ is rendered by the audio thread and several render threads that share each block. The audio thread is a real-time thread; the render threads are ordinary threads, and the system may run other work first, or put them on slower cores, while the audio thread waits for them. **Real-time render threads**, under **Faster audio engine**, makes them real-time threads the way each system offers it.

| System | What the box does |
|---|---|
| Windows | Registers each render thread with MMCSS as "Pro Audio", the class Windows gives audio threads, and asks the system never to slow it down to save power. The system still chooses the core for each thread: on a processor with performance and efficiency cores, the performance cores first, and the efficiency cores too when the performance cores are busy. **Bind render threads to processors** chooses the processors instead. |
| Linux, Raspberry Pi | SCHED_FIFO at priority 40, or the highest the user may have, for the render threads and for the audio thread when it is an ordinary thread (ALSA). A thread JACK has made real-time keeps the priority JACK gave it. When the user has no real-time rights, the program asks rtkit, the service most desktops run for this (priority 20 by default); in the Flatpak it asks the desktop's realtime portal. |
| macOS, iOS | The time-constraint policy for each render thread, and a place in the audio device's workgroup, so the system runs them with the audio thread, to its deadline, on the performance cores of Apple silicon. |
| Android | The priority of urgent audio work for each render thread, so the drawing of the screen waits for the sound. The audio callback is real-time already. |

| Field | Value |
|---|---|
| Default | On, where the system offers it |
| Takes effect | At once: each thread changes at its next share. The state is written to `settings.mpglobal` as `realtimethreads`, on Android as `audiopriority` |
| Stored | Program-wide |
| Label | With the box on, it says what it found: **Real-time render threads: using SCHED_FIFO** (or MMCSS Pro Audio, rtkit, the realtime portal, Mach time constraint, URGENT_AUDIO), or **Real-time render threads: no real-time rights on this system** |
| Log | `real-time render threads: on (MMCSS Pro Audio)` and the like at load and when it is turned on; each **late blocks** line adds how many render threads are real-time and how many are in the audio workgroup |
| Advice | Leave it on. To find out whether it is the cause of a problem, compare the **late blocks** count in the status bar with the box on and off on a heavy registration. |

It helps when another program gets in the way of the organ. A registration too large for the processor stays too large: on a 2-core i3 with every stop of a large organ drawn, half the blocks were late with the box on or off.

### Render threads and polyphony

**Render on every logical processor** (on by default) renders the organ on every logical processor, with none kept for the interface, disk streaming and the system: more polyphony on a machine doing nothing else. Off, the organ renders on every processor but one, eight at most. It is written to `settings.mpglobal` as `everyprocessor`. The **Steady** preset turns it off, for a computer that runs other programs beside the organ.

**Render threads** sets the number of threads that render the organ, the audio thread included. **Automatic: N** (the default) follows **Render on every logical processor** and shows the count it gives on this computer; a number from 1 to the number of logical processors replaces it, and **Render on every logical processor** is greyed out while a number is chosen. The threads start again at once, between two blocks. It is written to `settings.mpglobal` as `renderthreads`, `0` for automatic. A preset sets it back to automatic.

**Bind render threads to processors** (off by default) keeps each render thread on a processor of its own. Off, the system places the threads, on any core, efficiency cores included. It is a choice of its own beside **Real-time render threads**: the priority and the placement combine either way.

| Field | Value |
|---|---|
| Order | One thread on each physical core first, the fastest cores first (the efficiency class on Windows, the highest clock on Linux), then the second thread of each core the same way. The first processor in the order is left to the audio thread. With more threads than processors, the order starts again |
| Systems | Windows (CPU sets) and Linux. Hidden on macOS, iOS and Android, where the system places every thread |
| Takes effect | At once: each thread changes at its next share. Written to `settings.mpglobal` as `bindthreads` |
| Log | `render threads: each worker bound to a processor of its own` when it is turned on, and at each start of the threads |
| Advice | Off on a processor with performance and efficiency cores. On an older computer with late blocks, compare the **late blocks** count in the status bar with the box on and off on a heavy registration |

A settings file from before **Render threads** and **Bind render threads to processors** plays as it did: the automatic count, the threads placed by the system.

**Full processor speed** (on by default; Linux on Intel and AMD processors, Android 13 and later) keeps the processor at full speed while the organ needs much of it. Linux leaves many Intel processors at their lowest speed while each core rests between two audio blocks, and full organ then runs late on a computer with plenty in reserve. Once a block takes 45% of its time, threads of idle priority keep the processor busy, until ten seconds after the heavy playing. The computer uses more power meanwhile. Other programs keep about 97% of their speed. It is written to `settings.mpglobal` as `fullclock`.

Under Android the same setting tells the system how long each audio block takes. The system then runs the render threads at a higher speed, or on faster cores, while a block takes more than 45% of its time. How much a phone does with it depends on its maker.

**Polyphony limit** is the most pipes that sound at once, applied as soon as it is chosen; a number can also be typed in the box. [Audio dropouts](#causes-and-remedies) gives its default and range.

**Real-time rights on Linux.** The label reads **no real-time rights on this system** when the user may not have SCHED_FIFO and no rtkit answers. `ulimit -r` in a terminal prints the user's limit; 0 means none. Most audio distributions give the `audio` group a limit in `/etc/security/limits.d/audio.conf`:

```
@audio   -  rtprio     95
@audio   -  memlock    unlimited
```

On Debian and Ubuntu the jackd2 package writes this file as `audio.conf.disabled` when its question about real-time priority is answered no; `sudo dpkg-reconfigure jackd2` asks again, or the file can be renamed. Add the user to the group with `sudo usermod -aG audio $USER`, then log out and in again.

## Output routing and the mixer

The outputs are where the organ leaves the program. **Settings > Audio > Outputs...** sets them up, **Organ > Audio > Rank routing...** sends the ranks to them, and **Organ > Audio > Levels...** is the mixer of the organ; [Settings: Outputs](general-settings.md#outputs) describes every control. No sample set declares an audio routing, so the layout is the player's, in the way a MIDI mapping is.

![The Outputs page](../images/general-outputs.png)

| Part | What it is | Kept |
|---|---|---|
| Output | One of up to 1,024, stereo or mono, on device channels of its own, with a name | For every organ, in `settings.mpglobal` |
| Send | An output also playing into another output, at a level of its own | With the outputs |
| Room | An impulse response for an output past the first (see [The room](#the-room)) | With the outputs |
| Output EQ | Ten bands to start with, up to 32, for the speaker on one output, with the room correction of its pair; a named EQ profile is shared by every output that follows it | With the outputs |
| Crossover | High-pass, low-pass, delay and polarity of one output | With the outputs |
| Speaker group | Outputs that share the pipes sent to them, note by note, under a name of its own; a group with no output ticked is silent | With the outputs |
| Route | Where a rank plays: an output, a speaker group, or the default destination (**Ranks play through**) | Per organ, in its `.mporgan` file |
| Mix | A set of ranks with a fader of its own | Per organ |

Each output is rendered on its own, with the enclosure processing of its ranks, then in this order: what the other outputs send into it, its room, the copy it sends on to other outputs, its EQ, its room correction, its crossover, its meter. On a device with the channels an output names, the output plays on them; on a device with fewer channels the outputs past them are mixed into the first two channels, and the sends play there too. A device with one channel plays half of each side. A plugin has a stereo bus for each output pair, up to 16: **Out** for the first pair and **Pair 2** to **Pair 16** for the rest, off until the host turns them on; a pair whose bus is off plays on **Out**. While an output is soloed, an output that sends into it keeps playing its sends. An output with no channels of its own that plays into others is heard through them only.

A rank is routed when a note starts, so notes already sounding keep the output they began on. A rank with no route of its own plays through the default destination, so an organ is audible before any of these pages is opened. The output of a rank is independent of its enclosure: a Swell rank stays behind the Swell shades whichever output carries it. The sum of the outputs is the whole organ, so splitting the ranks over more outputs leaves the total unchanged.

An organ file from an earlier version that still holds outputs gives them to the global file once, when the global file has none; after that the organ file's outputs are left alone.

### A subwoofer, or a speaker of several ways

The crossover splits the organ into bands in the program, so no crossover is needed between the interface and the amplifiers. Nothing is decided for you: each band is an output of its own, fed by the output that carries the ranks. An output plays into others through its sends; one that already plays into this output, itself or through others, cannot be sent back to, so no loop is made: its box in **Outputs...** is greyed.

A subwoofer under a stereo pair, crossing at 80 Hz:

1. **Outputs...**: two outputs. Output 1 stereo on channels 1-2; output 2 mono on the subwoofer's channel, for example 3.
2. **Outputs...**: output 1 plays into output 2, at **+6 dB**: a mono output takes half of each side, and the send puts the level back.
3. **Crossover...**: output 1, **High-pass** 80 Hz, **Linkwitz-Riley 24 dB**. Output 2, **Low-pass** 80 Hz, **Linkwitz-Riley 24 dB**, and if the subwoofer stands nearer than the speakers, a **Delay** to bring it in time: 1 ms for every 34 cm it is nearer.

The two speakers and the subwoofer then add up to what the pair carried alone. A three-way speaker is built the same way, with an output per driver and a band on each: low-pass on the lowest, high-pass and low-pass on the middle, high-pass on the highest, the edges that meet at the same frequency. A Linkwitz-Riley filter of 12 dB an octave needs one of the two outputs at a crossing inverted. Never connect a tweeter to an output without its high-pass: the organ's lowest notes would reach it.

## The room

The **Reverb** tab of Organ settings (**Organ > Reverb...**) places the organ in a room by convolution with an impulse response (IR). Most sample sets are recorded in the room they live in, and several sets ship close, far and rear perspectives that are the room. Use the Reverb tab for a dry set or for headphones. A wet fraction far below what a reverb plug-in would use is usually enough.

![The Reverb tab](../images/organ-reverb.png)

| Name | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Impulse-response reverb** | Switches the room on | Off | On, off | At once |
| **Load impulse response...** | Opens a file chooser for WAV, AIFF or FLAC files, and switches the room on when the file loads | No IR | | At once |
| **Clear** | Removes the IR; the label reads **No IR loaded** | | | At once |
| IR label | **IR:** and the file name | | | |
| **Wet** | The share of the convolved signal in the output | 0.25 | 0 to 1 in steps of 0.01 | At once |
| **MIDI** | Learns a knob or a pedal for the wet level | | | At once |
| **Other output pairs** | Shown with two outputs or more: a row per output past the first, **Pair N**, with **Load impulse response...**, the file and a **Wet** slider. Ticked with no file of its own, a row takes the room above; with none there either, it asks for a file. | Off | | At once |

How the IR is used:

- **Mix.** **Wet** is an equal-power crossfade between the organ as it is and the room, so the level stays as the slider moves. At the default 0.25 the room's tail follows each release, and at 1 the room alone plays, at about the organ's own level. At 0 the room is bypassed. A room at 0 or switched off empties, so it starts silent when it comes back.
- **Channels.** A mono file feeds both sides. A two-channel file is an ordinary stereo room. A file with four or more channels is read as true stereo: channels 1 and 2 carry the left input to the left and right outputs, channels 3 and 4 the right input to the left and right outputs.
- **Level.** The file is scaled by its power where the organ sounds, octave by octave, with one gain for all channels so that a true-stereo room keeps its balance. At full wet a pipe's tone comes out of the room at about the level it went in. Leading silence is trimmed.
- **Sample rate.** When the chosen file is named `<room>-48000Hz.wav` (a rate in hertz before the extension) and a sibling for the device's rate exists, that sibling is loaded. The file's own sample rate is passed to the convolution engine with its samples.
- **Position.** The organ's room plays on the first output, after the Organ EQ and before the master fader; the room of another output plays on that output, after what the other outputs send into it. **Bypass all effects** bypasses it. Convolution is the most expensive stage of the audio callback; the engine uses partitioned convolution with a 256-sample head.

The chosen file, the wet fraction and the on/off state belong to the loaded organ: they are written to its `.mporgan` file as the `reverb` line, saved automatically, and restored when that organ opens. The file is stored as a path, so the IR must stay where it was chosen. The rooms of the other outputs belong to the machine: they are kept with the outputs in the global file as `busir` lines, for every organ.

If a file cannot be read, a warning titled **The impulse response was not loaded** gives the reason, either *The file could not be read where it is.* or *&lt;name&gt; is not an impulse response Masterpiece can read (WAV, AIFF or FLAC).* The same reason goes to the log (`impulse response not loaded: <path>: <reason>`). The previous IR and the state of the box stay as they were. When an organ's saved IR is missing at load time, the log records `reverb: the impulse response saved with this organ was not found: <path>` and the organ plays with no room. The organ keeps the IR's path, so the room is back at the next load once the file is.

## Voicing

**Organ settings > Voicing** is the voicer's tab: a level, a tuning, two shelves, a pan and a width for a whole rank, a stop, a division, a windchest or one pipe, in two sets for comparison. [Organ settings: Voicing](organ-settings.md#voicing) describes every control. How it fits into the sound:

- A rank adjustment and a pipe adjustment add.
- Level is a gain and tuning a pitch ratio, both taken once when a note starts. Notes already sounding keep what they began with. Both work with **Bypass all effects** on and cost nothing while a note sounds.
- Voicing is stored per organ, as `voicingadj` lines for both slots, `voicingdiv` lines for the divisions and the live slot (`voicingslot`), because a rank number has no meaning in another instrument. The tab changes the live set at once; **Save** writes it.
- The tab sets where each rank and each division stands: **Pan**, a constant-power law with the middle at unity, and **Width**, by mid and side. They are heard at once with the EQ, need the DSP, and are stored with the voicing. In the middle and at 100% nothing is processed.
- The tab holds an equaliser for each rank and each division: a shelf for the treble and one for the bass. It is heard at once, it needs the effects, and it is stored with the voicing. See [EQ, pan and width](organ-settings.md#eq-pan-and-width).

### Relation to the Organ EQ

The **Organ EQ** tab of Organ settings is a different tool. It is a ten-band equaliser for the whole organ (31.5 Hz to 16 kHz, plus an output gain, up to 12 dB per band), with eleven presets and the player's own, off by default, applied before the room. The EQ for all organs is in **Settings > Audio > EQ for all organs...**, and an organ can have one of its own. The same tab holds the attack's emphasis, which makes each pipe begin louder or softer. The **Voicing** tab changes single ranks and pipes in level and pitch, and holds an equaliser for each rank and each division. What it changes is stored per organ. See [Organ settings](organ-settings.md#equalizer) for the equaliser.

The **Voicing** box among the switches of **Settings > Sample loading...** is saved with the organ. With the box off, the organ plays as recorded: the per-rank and per-pipe level and tuning of the **Voicing** tab are not applied. The adjustments stay in the voicing sets and apply again when the box is ticked. A change reaches the notes that start afterwards.

## Level

| Control | Where | Range | Default | Stored |
|---|---|---|---|---|
| Master volume slider | Top bar of the main window | -40 dB to +24 dB in steps of 0.1 dB; -40 dB is silence | The starting volume in **Settings > Audio > Device...**, 0 dB unless set; an organ opened for the first time starts at the volume in force, at most the starting volume | Per organ, as `gain`; written on its own, apart from the other settings |
| Organ trim | Not adjustable | The organ definition's own output trim, limited to -24 dB to +24 dB | The definition's value | Not stored |
| Level meter | Top bar | 14 lamps per channel, from -48 dB; lamps 10 to 12 amber, 13 red. The 14th lights for two seconds when an output goes over 0 dBFS | | |

The organ trim is the producer's calibration, which brings sets recorded at different levels to comparable loudness. It is applied under **Bypass all effects** as well. The meter shows the finished output, metronome included; it rises instantly and falls with a time constant of 0.3 s.

The wind model's depth has no control in the program; the engine uses the physics as solved (depth 1).

## Output compressor and limiter

**Settings > Audio > Device...** holds a compressor and a peak limiter for the output, in the standalone application. Both are off until they are switched on, and while off the engine does not touch the signal at all. **Output preset** sets them together: **Both off**, **Limiter only**, **Gentle**, **Small speakers**, **Laptop speakers** and **Headphones, quiet practice**. [Settings](general-settings.md#output-dynamics) lists every control and the values of each preset.

In the VST3, LV2 and AU plugins neither runs, whatever the program's settings hold: the host's own effects shape the output there.

### The compressor

| Control | What it does | Default | Range |
|---|---|---|---|
| **Output compressor** | Switches the compressor on | Off | On, off |
| **Threshold** | The level the compression begins at | -18 dBFS | -40 to 0 dBFS |
| **Ratio** | How much a level over the threshold is held down | 3:1 | 1.5:1 to 10:1 |
| **Attack** | How long the gain takes to come down | 10 ms | 1 to 100 ms |
| **Release** | How long the gain takes to come back | 200 ms | 50 to 1000 ms |
| **Make-up gain** | Lifts the whole output after the compression | 0 dB | 0 to 18 dB |
| **Bass left out** | The pitch below which the compressor does not listen | **Below 120 Hz** | **None**, **Below 80 Hz**, **Below 120 Hz**, **Below 200 Hz** |

The compressor brings the loud passages towards the quiet ones, and the make-up gain lifts the whole, so small speakers can play louder without a full organ reaching the limiter. It sits after the master fader and ahead of the limiter. The level it listens to leaves out the bass below **Bass left out**, so a 32' or a full pedal leaves the manuals at their level; the bass itself sounds in full. **Reduction N dB** beside the switch shows how far it holds the level down now, before the make-up gain.

### The limiter

| Control | What it does | Default | Range |
|---|---|---|---|
| **Output limiter** | Switches the limiter on | Off | On, off |
| **Ceiling** | The level the output is held under | -1 dBFS | -0.1 to -12 dBFS in steps of 0.1 dB |
| **Release** | How long the gain takes to come back after a peak | 100 ms | 50 to 1000 ms in steps of 10 ms |

The limiter sits after the master fader and the compressor, and before the recorder, so a recording carries it as well. It watches the two channels of a pair together: the louder of them sets the gain and both channels get it, so a loud left channel does not leave the right one to clip on its own.

The gain that holds a sample down is the one that sample asks for, so no part of the signal is delayed and the limiter needs no look-ahead. The knee is 3 dB wide: a level just under the ceiling is barely touched, and the reduction grows smoothly to the full amount. Once the loud passage is over the gain comes back at the release rate; after one release time it has closed about two thirds of the distance back to where it was.

With the compressor and the limiter off the output is bit for bit what the engine made.

## The metronome

**Window > Metronome** adds a click to the output; [Metronome](playing.md#metronome) describes the window and its controls.

![The Metronome window](../images/window-metronome.png)

The click is added after the master fader, so the master level does not change it, and after the audio recorder, so recordings do not contain it. It plays on the pair chosen in the window's **Output** box: **Main** (the first output) by default; a pair the device lacks plays on the main pair. The click starts silent at each start.

## Audio dropouts

A late block is an audio block that took longer to compute than the audio in it lasts. Each late block is a click or a gap in the sound. The engine counts blocks on the audio thread and reports the figures below.

### The figures the program shows

| Figure | Where | Meaning |
|---|---|---|
| `voices N, highest N` | Status line of the main window | Voices sounding now, and the most at once since the organ loaded or since **Reset** |
| `dropped N` | Status line | Note starts that found no free voice at all |
| `no audio N` | Status line | Note starts whose samples were not resident |
| `late blocks N` | Status line | Blocks that took longer than their audio since the program started, the organ loaded, or **Reset** |
| `limit N, N held in time` | Status line | **Automatic limit** has lowered the polyphony limit to N |
| `streamed releases fell behind Nx: turn off "Releases from disk" in Sample loading` | Status line | The disk did not deliver a streamed release in time; the release went quiet partway |
| `Resident samples: ...` | **Organ > Loading > Load...**, under the controls | Memory held, with `N streamed, M MB left on disk` and `DISK TOO SLOW: N underrun(s)` when the disk fell behind |
| `Voice pool: N voices, M MB` | Same readout | The size of the voice pool and its memory |
| `audio: N late block(s) of M; the slowest took P% of its time` | The log, at most once every five seconds; once a second with **Log audio blocks: late ones and the slowest, once a second** on the **Diagnostics** tab | A figure of 100% or more is a late block |
| **Statistics** window | **Window > Statistics** | Processor load per core, the time of each audio block (median, slowest 1 in 100, late ones), each render thread's share, voices by phase, and memory; see [Statistics](window.md#statistics) |

The log is `masterpiece.log` in the `Masterpiece` folder of the application data (the previous session is `masterpiece.previous.log`). The **Open the log folder** button on the **Diagnostics** tab of Settings opens that folder.

While an organ loads, the engine answers with silence and drops notes that arrive.

### Causes and remedies

| Cause | Sign | What to change |
|---|---|---|
| Buffer too small | Late blocks with few voices | Raise the buffer size on the **Device** page, one step at a time |
| Polyphony | `voices` high on full organ, `late blocks` rising, or `dropped` above 0 | A lower **Performance** preset in **Settings > Performance**, **Polyphony limit** there, or **Automatic limit**, which lowers the limit while blocks run late and raises it again as they recover. The default is 1,450 voices per logical processor and at least 1,536 (1,536 when release streaming is on), at most 65,536; the box offers 256 to 262,144 voices, and a number from 64 to 262,144 can be typed. A lower value keeps a small computer from falling behind; a higher value raises CPU use. Past the limit a new pipe takes the place of one that is dying away, or of the quietest. Each choice shows the memory its voices take; the limit applies at once. |
| Processor | Late blocks on every busy passage | Turn on **Faster audio engine**. Turn off the room, or switch **Bypass all effects** on to find out whether the effects are the cause. Use **Tail cutoff** (default -90 dB; at -80 dB the last decay of a full chord can end audibly early), **Releases** and **Release length** to end sounding tails sooner. |
| Convolution | Dropouts after the room is switched on | A shorter IR, or **Clear**; the room is the costliest stage |
| Disk streaming | `DISK TOO SLOW` or the status line message about streamed releases | Raise the share each release holds in memory (**First 25%** to **First 75%**), or a longer **Release buffer**, or turn off **Releases from disk** and load the organ again; see [Memory, loading and streaming](memory.md) |
| Memory | Dropouts together with heavy disk use | **Full compression** or **Mono pedal** in **Settings > Sample loading...**, or a smaller set of ranks; see [Small, medium and large organs](sizing.md) |
| Other work on the computer | Late blocks while other programs run | The **Steady** preset in **Settings > Performance**, which leaves one processor free |
| Other programs | Irregular late blocks | A native low-latency driver, and the larger buffer |

The voice-rendering threads follow **Render threads**: a number from 1 to the logical processor count, or **Automatic**, which follows **Render on every logical processor**: on, every logical processor; off, every processor but one, at most eight. **Bind render threads to processors** (Windows and Linux) keeps each render thread on a processor of its own, one per core first and the fastest cores first.

The sample cache writing "during silences" waits for silence and takes no voices from the organ; **Cache saving** on the **General** tab of Settings chooses between this and writing before the organ plays.

## Platform notes

- **Plug-ins.** The host owns the audio device and the MIDI ports. The plug-in's **Settings** window has no **Device** or **Keyboards** page, so the device selector, the compressor and the limiter of this page are not there: the host's own effects shape the output. See [Plugins in a DAW](plugins.md).
- **Phones and tablets.** The same selector is used with the driver types above; see [Phones and tablets](mobile.md).
- **Raspberry Pi.** The faster audio engine uses the NEON unit.
