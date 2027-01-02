# Plugins in a DAW

Masterpiece is also built as a VST3, an LV2 and an Audio Unit (AU) plugin, so that a digital audio workstation (DAW) can host an organ as an instrument track. This page covers where each plugin is installed, how a host loads it, how an organ is chosen inside it, what it stores in the host's project, which MIDI and audio connections it offers, and what differs from the standalone program.

The standalone program is the main product. The plugins use the same engine, the same console and the same files, and add the limits that come with living inside a host.

## Formats and installation

| Format | Systems | Delivered as |
|---|---|---|
| VST3 | Windows, macOS, Linux | `Masterpiece.vst3`, in `masterpiece-<version>-plugins-windows.zip`, `-plugins-macos-arm64.zip`, `-plugins-macos-x86_64.zip` and `-plugins-linux-x86_64.tar.gz` |
| LV2 | Windows, Linux | `Masterpiece.lv2`, in `masterpiece-<version>-plugins-windows.zip` and `-plugins-linux-x86_64.tar.gz` |
| AU | macOS | `Masterpiece.component`, in `masterpiece-<version>-plugins-macos-arm64.zip` and `-plugins-macos-x86_64.zip` |

Each archive unpacks to a folder `Masterpiece-plugins`. Copy the bundles to a folder that the host scans, then rescan the plugins in the host:

| Format | System | Folders hosts scan |
|---|---|---|
| VST3 | Windows | `C:\Program Files\Common Files\VST3` |
| VST3 | macOS | `~/Library/Audio/Plug-Ins/VST3` (one user), `/Library/Audio/Plug-Ins/VST3` (all users) |
| VST3 | Linux | `~/.vst3` (one user), `/usr/lib/vst3` or `/usr/local/lib/vst3` (all users) |
| AU | macOS | `~/Library/Audio/Plug-Ins/Components` (one user), `/Library/Audio/Plug-Ins/Components` (all users) |
| LV2 | Windows | `%APPDATA%\LV2` (one user), `%COMMONPROGRAMFILES%\LV2` (all users) |
| LV2 | Linux | `~/.lv2` (one user), `/usr/lib/lv2` or `/usr/local/lib/lv2` (all users) |

The program's packages, the Windows setup program among them, hold the standalone program only. Up to 0.8.1 the plugins came inside the program's zips and tarballs, and the amd64 `.deb` installed them to `/usr/lib/vst3` and `/usr/lib/lv2`.

The macOS build is unsigned; see [Installing Masterpiece](installing.md).

The plugins are not built for these packages:

- The Flatpak bundle (the build sets `MP_BUILD_PLUGIN=OFF`).
- The Raspberry Pi 32-bit and 64-bit Debian packages (their build presets build no plugins).
- Android, iPhone and iPad.

A CLAP plugin can be built from the source with `-DMP_BUILD_CLAP=ON`; the releases do not carry it. See [Building from source](../dev/building.md).

### Plugin identity

| Property | Value |
|---|---|
| Name | Masterpiece |
| Manufacturer code | `Mspc` |
| Plugin code | `Msp1` |
| Bundle identifier | `org.masterpiece.player` |
| LV2 URI | `https://masterpiece.audio/plugins/masterpiece`, an identifier that hosts compare; no program contacts this address |
| Category | Instrument (a synthesiser) |

## Loading it in a host

Add Masterpiece as an instrument on a new track, as for any sampled instrument. The host shows a stereo output bus, **Out**, with fifteen more stereo buses (**Pair 2** to **Pair 16**) that stay off until the host turns them on, and a MIDI input. On a computer the menus **File**, **Organ**, **View**, **Settings**, **Window** and **Help** show as a bar along the top of the plugin window. After a rescan, a host lists it under the manufacturer name Masterpiece.

The plugin window is the console of the standalone program. It opens at 1280 by 760 pixels and can be resized; the host decides whether a plugin window may change size. A new instance shows **No organ loaded.** in the status line. The window opens again on the tab last used, such as a jamb or a panel.

## Choosing an organ

Open **File > Open organ...** in the plugin window. The window lists the organs saved as favourites (one list for the standalone program and every plugin instance on the computer), with a button for the file dialog; with no favourite yet, the file dialog opens at once. The plugin accepts the same files as the standalone program: Hauptwerk-format definitions, GrandOrgue `.organ` files, and `.rar` and `.orgue` packages. See [Opening an organ](opening.md).

When an organ has several definitions beside it (perspectives, or full and light versions), **File > Other versions of this organ** switches between them.

While an organ loads, the load dialog is on screen and the plugin outputs silence. MIDI notes that reach the plugin during the load are dropped, because they were played on the organ being replaced. You can close the plugin window meanwhile: the load goes on, and the window shows it when you open it again.

A host project reopens the organ that its instance played; see [What the plugin saves in the host's project](#what-the-plugin-saves-in-the-hosts-project). An instance in a new track starts with no organ and never reopens the last organ used elsewhere.

### Prepare the organ in the standalone program

The plugin reads the settings that the standalone program saved: the global defaults in `settings.mpglobal` and each organ's file in `organs/`. See [Files and folders](files.md). Open each organ once in the standalone program, choose its memory settings in **Settings > Sample loading...** (see [Memory, loading and streaming](memory.md)), save them with **Save for this organ**, and the plugin loads the organ with them.

The plugin has no first-load settings step. The standalone program opens **Organ settings** before the first load of an organ; the plugin starts the load at once with the global defaults. An organ that has no settings file loads with 24-bit samples held resident, the format that needs the most memory, under a memory limit of 95% of the computer's memory.

## What the plugin saves in the host's project

The state that the plugin hands to the host holds the full path of the definition file of the organ the instance has loaded, and the value of each [host parameter](#host-parameters) that reaches something on it: the stops drawn, the swell shoes, the levels, the pan and tuning of the ranks, the transposer and the reverb. An instance with no organ stores no path. A project saved while its organ still loads, or while the organ's disk is away, keeps the path it had.

When the project opens, the host hands the state back and the instance loads that organ again:

- With the plugin window open, the load runs through the window, as **File > Open organ...** does, with its load dialog.
- With no plugin window open, the load starts straight away without it.

An instance that already holds that organ does not load it again. A state with no path, or one that does not belong to Masterpiece, changes nothing.

| Item | Where it is kept |
|---|---|
| The organ's path | In the host's project. The organ opens again when the project opens. |
| Master gain | In the organ's file `organs/<organ>.mporgan`, line `gain`. It returns when the organ is opened again. |
| Stops and couplers drawn, swell shoes, levels | In the host's project, as the values of the host parameters. |
| Combinations, starting registration | `combinations/<organ>.mpcomb`; the starting registration with **Organ > Save starting stops**, which writes the organ's file. |
| MIDI mapping | `midi/<organ>.mpmidi` and `midi/console.mpmidi` |
| Last organ used | `lastorgan` in `settings.mpglobal`. The plugin writes this line on every successful load. |

Because the plugin and the standalone program share one folder, a project opened on a computer that has the same organ in the same place finds the same settings, combinations and MIDI mapping.

## Host parameters

The plugin offers two parameters of its own for automation, and a pool of parameters that reach the organ loaded.

| Name | What it does | Default | Range | Takes effect |
|---|---|---|---|---|
| **Master Gain** | The master fader, after the organ's own output trim. | 1.0 (unity, 0 dB) | 0.0 to 16.0 as a linear gain; 16.0 is +24 dB | At once |
| **Simple WAV (no DSP)** | Bypasses all DSP, including the Organ EQ and the rooms. Same switch as **Bypass all effects** in **Settings > Sample loading...**. | Off | Off, on | At once |

The volume slider in the console's top bar moves **Master Gain** and covers -40 dB to +24 dB; -40 dB is silence. Loading an organ applies the `gain` saved for that organ; an organ without one starts at the volume in force, at most 0 dB or the starting volume set in the standalone program.

The pool is the same on every organ, so a host project recalls each parameter by its slot. Each slot takes the name of what it reaches on the organ loaded; a slot with nothing behind it reads **unused** and does nothing. A stop drawn on the console or recalled by a piston moves its parameter in the host too.

| Parameters | What they reach | Range |
|---|---|---|
| `reg001` to `reg256` | The stops, couplers and tremulants a combination holds, in the order the combinations list them | Off, on |
| `swell1` to `swell8`, `crescendo` | The organ's swell shoes and the crescendo | 0 to 1 |
| `general01` to `general64`, `cancel` | The generals, pressed when the parameter goes from off to on, and the general cancel | Off, on |
| `rank001level` to `rank200level`, with `pan` and `tuning` for each | The level, pan and tuning of 200 ranks, in their order in the organ | 0 to 1 |
| `pair01level` to `pair16level` | The level of 16 output pairs | 0 to 1 |
| `transpose`, `reverb` | The transposer and the room's level | 0 to 1 |

Settings that rebuild the organ (the sample format, storage and loading) are not in the pool.

## MIDI from the host

The plugin declares a MIDI input and produces no MIDI output.

- Notes and controllers from the host's MIDI stream reach the engine through the same handling as a hardware keyboard. The host's merged stream carries no device name, so the engine treats it as one unnamed source ("any device").
- A manual answers to the MIDI channel assigned to it in the organ's MIDI settings, or to the channel the organ defines. A mapping bound to one named keyboard applies to that hardware input and matches nothing from the host; a mapping bound to any device matches.
- With no mapping, a controller number acts as the control with that number, so a swell shoe can be driven from a controller out of the box.
- All-notes-off (controller 123) and all-sound-off (controller 120) release the notes of that channel.
- The split keyboard (**Window > Split keyboard**) works on the host's notes.
- The plugin opens no MIDI device and offers no MIDI output port. The lights and displays of a console (**Send stop changes on the MIDI output**, console displays) need a MIDI output that only the standalone program opens.

## Audio outputs and buses

| Property | Value |
|---|---|
| Inputs | None |
| Outputs | **Out**, stereo, for the first output pair; **Pair 2** to **Pair 16**, stereo, off until the host turns them on |
| Reported tail length | 5 seconds |
| MIDI in / out | In only |

The engine renders the organ to this bus. The outputs set in **Settings > Audio > Outputs...** play in pairs on the buses: the first pair on **Out**, the next on **Pair 2**, and so on; a pair whose bus is off plays on **Out**. A host that adds and removes buses (Audio Unit hosts on macOS) may keep any number of pair buses from one to 16. With the perspectives on outputs of their own, a host can process each one apart: a surround or ambisonic encoder after the plugin places them in space.

The plugin takes the sample rate and the block size from the host. A rate change in the host rebuilds the voice pool.

## What differs from the standalone program

| Area | Standalone program | Plugin |
|---|---|---|
| Audio device, rate, buffer | Chosen in **Settings > Audio > Device...** | Owned by the host |
| MIDI inputs | All enabled by default; selectable in **Settings > MIDI > Keyboards...** | The host's MIDI stream only |
| MIDI output | Chosen in **Settings > MIDI > Keyboards...** | None |
| Output compressor and limiter | On the **Device** page, with the output presets | Left to the host's own effects: the plugin never runs them, whatever the saved settings hold |
| Settings windows | The **Organ** menu with one item per tab of Organ settings, and the **Settings** menu with one item per tab of the settings window | The **Organ** menu opens Organ settings without its **Keyboards** page. The **Settings** menu lists **General...**, **Performance...** and **Console display...**: the settings window has no **Audio**, **MIDI**, **Console MIDI** or **Remote control** tab, because the host owns the audio device and the MIDI ports. |
| Remote control and the web console | **Settings > Remote control...** | Absent |
| **Help > Diagnostics...** | Available | Greyed out |
| First-run wizard | Shown at the first start | Not shown |
| Startup | Opens the last organ when **Reopen the last organ when Masterpiece starts** is on | Opens the organ stored in the host's project when a project opens, and no organ otherwise |
| Crash guard | Remembers the organ being loaded and writes a note to the log after a crash | Absent |
| Log | `masterpiece.log` and `masterpiece.previous.log` | No log file is written |
| Command-line options | All | None |
| Pages in their own windows | Any console page can open in a window of its own | Pages stay tabs in the plugin window |
| Window position | Remembered in `window.txt` | Decided by the host |
| `--virtual-midi`, JACK MIDI | Available on macOS and Linux | Not applicable |
| Offline render (bounce) | | Sounds as live playing: the render starts once the room is in effect, and a render faster than real time waits for streamed samples from the disk. It waits for the pipes of an organ larger than the memory too, so the recording has them all |

The recorder (**Window > Recorder**), the **Combinations** window (**Organ > Combinations**), the split keyboard, the on-screen keyboard and **Organ > Temperament and tuning...** work as in the standalone program. The audio recorder captures the plugin's output after the master fader.

## Several instances

Each instance holds its own copy of the samples. Two instances that load the same organ use twice the memory; the memory limit is checked per load and does not count what other instances hold. Choose the 16-bit and streamed-release settings for organs that several instances share, and read [Small, medium and large organs](sizing.md) before loading more than one large set.

All instances share the files in the settings folder. With **Sample cache** **On**, each organ keeps a cache of its own, so instances that load different organs keep their caches apart.

## Limitations

- The host's project stores the organ's path and the values of the host parameters. The settings and the combinations come from the files in the settings folder.
- The settings window has no **Device**, **Keyboards**, **Pedals**, **Console MIDI** or **Remote control** page and Organ settings has no **Keyboards** page, because the host owns the audio and MIDI devices.
- The output compressor and the output limiter are left to the host, which chains its own effects. The Organ EQ and the voicing work as in the standalone program.
- No log is written, so a fault inside a host leaves no `masterpiece.log`. Reproduce it in the standalone program and attach that log, as described in [Troubleshooting and caveats](troubleshooting.md).
- A console's lights and displays need the standalone program, which opens the MIDI output.
