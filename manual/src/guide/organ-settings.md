# Organ settings

The **Organ settings** window holds the settings of the organ that is loaded: which stops, ranks and perspectives are loaded, the levels and the routing of its ranks, their voicing, an equaliser for the whole organ, the MIDI of its keyboards, pedals and stops, the temperament and the wind, and the room. This page lists every control on every page in the order the window shows them: what it does, its default, its range or options, when it takes effect and where it is stored. [Memory, loading and streaming](memory.md) explains the loading choices in depth, and [Small, medium and large organs](sizing.md) helps to pick them for a given computer. The settings of the program and of the player's console are in [Settings](general-settings.md).

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/A0k8ZaZ32W4?rel=0" title="Tutorial 8: Tuning and voicing" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

## Opening the window

The **Organ** menu has the sections of the window: **Loading**, **Audio** and **MIDI**, each a submenu with its pages, then **Realism...** and **Reverb...**. Each entry opens the window on that page, and is greyed with no organ loaded.

![The Organ menu](../images/menu-organ.png)

The window opens by itself the first time an organ is loaded, when no settings file exists for it yet. Masterpiece first reads the organ without its audio, so the console appears within seconds and the **Stops, ranks and perspectives** page can show this organ's own stops with the memory each would take. Closing the window starts the load of the audio with the choices made. After that first time the window opens only from the menu.

The window is titled **Organ settings**, opens at 900 x 600 pixels and can be resized; the Esc key closes it. The sections are the first row of tabs, and the pages of a section the second. The **?** button at the right end of the first row opens this manual at the page in front.

In the standalone program the window stands beside the console once the organ has loaded. Stops and keys answer while it is open, on every screen. The window closes when an organ loads.

![The ? button at the end of the tab bar](../images/organ-help-button.png)

| Section | Page | Content |
|---|---|---|
| **Loading** | **Load** | What is this organ's alone in how it loads, and **Load the organ**. |
| | **Stops, ranks and perspectives** | Which perspectives, stops and ranks are loaded. |
| **Audio** | **Levels** | The mixer: the master volume, the divisions, the perspectives and the mixes. |
| | **Rank routing** | The output or speaker group each rank plays through. |
| | **Organ EQ** | An equaliser for the whole organ, its presets, and the attack's emphasis. |
| | **Division EQ** | EQ, pan and width for each division. |
| | **Voicing** | Level, tuning, EQ, pan and width for each rank and pipe. |
| **MIDI** | **Keyboards** | What plays each keyboard of the organ, the manual buttons, and the import of GrandOrgue's settings. Standalone application. |
| | **Expression pedals** | What moves each swell box of the organ, and its own crescendo. |
| | **Stops and controls** | What works each stop, coupler, piston and other control. |
| **Realism** | | Temperament, pitch, unevenness and wind. |
| **Reverb** | | The room: an impulse response and its wet level. |

Every page has one **Save** at its top. Most changes are saved by themselves a moment after they are made; **Save** writes them at once and says **Saved**.

In the VST3, LV2 and AU plugins the window has no **Keyboards** page, because the host owns the MIDI ports.

**Display mode** on the [General](general-settings.md#display-mode) page of Settings decides how much some pages show. The tables below name the first mode that shows a row. **More** at the foot of a page shows the settings of the next mode there until you close the window.

## One organ, one set of settings

Settings belong to an organ definition. Many sample sets ship one organ as several definitions: a definition for each microphone perspective (near, far, surround), or a full and a light version. Each definition is an organ of its own with its own settings, MIDI mapping and combinations. **File > Other versions of this organ** lists the definitions beside the one loaded (in its package, or in its folder) and loads the one chosen. A package remembers which of its definitions was opened last.

Inside one definition, a set recorded from several microphone positions carries the whole organ once for each position, as separate ranks named for the position (for example `Principal 8 (close)` or `Principal 8 Rear`). The **Stops, ranks and perspectives** page lists these positions as perspectives, and leaving one out removes its ranks from the load.

The settings file of an organ is named by the organ key: the organ's name reduced to letters and digits, a hyphen, and the unique organ identifier of the definition (`p` and a path hash when the definition has none). Two definitions with the same name and identifier share one file; renaming or moving a sample set keeps its file. [Settings](general-settings.md#where-settings-are-kept) gives the exact rules.

## What a setting reaches {#what-a-setting-reaches}

Each page of **Organ settings** and of [Settings](general-settings.md), and each MIDI window, has a label at its top that says which organs its settings reach.

| Label | What it means |
|---|---|
| **All organs** | One value for the whole program: a change here is heard on every organ. |
| **This organ** | Saved for the organ loaded. Every other organ keeps its own. |
| **This organ's copy** | A setting every organ shares, of which the organ loaded keeps a copy of its own. |

Everything in the **Organ** menu is this organ's, except **Sample loading**: that is the same page as in **Settings**. Everything in **Settings** is every organ's, and two of its pages can also hold a copy for one organ: **Sample loading** and **Combination buttons**. Their three buttons say which:

| Button | What it does |
|---|---|
| **Save for all organs** | The settings shown become the ones every organ shares: every organ with no copy of its own follows them, new organs included. |
| **Save for this organ** | The organ loaded keeps the settings shown as a copy of its own. |
| **Delete this organ's copy** | The organ loaded goes back to the settings every organ shares. |

The **Save** button in the top bar writes everything at once: the program's settings and all of this organ's.

## Loading

![The Loading page](../images/organ-loading.png)

What is this organ's alone in how it loads, and the button that loads it. How samples are held (bits, compression, streaming, releases) is on [Sample loading](general-settings.md#sample-loading) in Settings, for every organ or as this organ's own copy.

**Sample loading** opens that page, the next tab of this window. The line beside it names the quality in use and whose settings they are, such as **Best  -  All organs** or **Compact  -  This organ's copy**.

**Standard** shows **Extra couplers**, **Notes loaded**, **Organ cache** and **Delete this organ's cache**. **Advanced** shows every row.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Extra couplers** | Adds the program's own couplers to this organ. The same switch is in **Window > Couplers**. See [Extra couplers](playing.md#extra-couplers). | Off | On, off | Next load, as **Load the organ** does it; organ file |
| **Notes loaded** | How many notes of a rank are loaded. A note that is not loaded plays the samples of its nearest loaded neighbour, retuned to its own pitch. **Half** keeps C and C#, E and F, G# and A; each other note plays its neighbour a whole tone away, which stands on the same side of the chest, so the stereo image stays. A noise, a percussive rank, a rank recorded with a tremulant and a rank of fewer than eight pipes keep every note. | **All** | **All**, **Every 2nd**, **Every 3rd**, **Half** | Next load; organ file |
| **Keep a portable copy of this organ** | Keeps this organ's own sample cache, whatever the **Sample cache** setting says, and a copy of its definition and console pictures in the `Portable` folder, so the organ opens with the drive that holds its installation files unplugged. Made at the next complete load; costs the cache's size on this disk. Streamed release tails still come from the installation files: turn streaming off for an organ that must play without them. | Off | On, off | At the next complete load; organ file |
| **Organ cache** | Whether this organ keeps a sample cache. **Own cache** keeps one whatever the **Sample cache** setting of [Settings](general-settings.md#general) says, so its next load is quick. **No cache** loads the organ from its files every time and uses no disk for a cache. | **As in Settings** | **As in Settings**, **Own cache**, **No cache** | Next load; organ file `organcache 1`, `0` or `2` (**As in Settings**), absent while it matches the program's default |
| **Delete this organ's cache** | Deletes this organ's sample cache. The organ reads its samples again at its next load. The tooltip gives the cache's size, or **No sample cache for this organ**. | | | At once |
| **Organ folder** | The folder that holds this organ's `OrganInstallationPackages`. Normally derived from the definition's path. A set whose folders are linked in from another tree can leave that path pointing away from the audio, and then the folder is named here. | **From the definition (PATH)** | **Choose...** opens a folder chooser (the display then reads **PATH  -- loads next time**); **Default** returns to the derived folder | Next load; organ file |

### Readout

A line under the controls reads **Resident samples: N MB (N samples, FORMAT, mono or stereo, RATE)**. With compression it adds **N held compressed**. When releases stream it adds **N streamed, N MB left on disk**. If the disk could not keep up it adds **DISK TOO SLOW: N underrun(s)**. It ends with **Voice pool: N voices, N MB**. The line updates twice a second. Shown in every mode.

### Load the organ {#footer}

**Load the organ**, under the page, loads the organ again with the settings as they are. It reads **Load the organ to apply** and is highlighted when a loading setting, here or in Settings, has changed since the organ was loaded.

A change that rebuilds the cache asks **Rebuild the sample cache?** when the window closes and the organ has not been loaded again: **Rebuild and load again**, or **Back to settings**.

## Stops, ranks and perspectives

![The Stops, ranks and perspectives page](../images/organ-stops.png)

Chooses what the load reads. A perspective, stop or rank that is left out costs no memory and makes no sound. A stop left out keeps its drawstop and its place in pistons, dimmed on the console, so that it is not taken for a broken one. The choice is saved with the organ at once, and it takes effect when the organ is loaded again. A rank that a loaded stop shares, and noises and ranks wired to keys directly, are always loaded.

The list has up to four groups.

| Group | Content |
|---|---|
| **Perspectives** | One row for each microphone position, with the number of ranks. Shown when the set has at least two. For a GrandOrgue organ the heading is **Windchest groups**, which stand in for perspectives. Leaving one out takes every rank recorded from that position; the stops still play from the others. At least one position always stays. |
| Divisions | The drawn stops, under a heading for each division. Click a heading to select or clear every stop of that division. |
| **Effects and noises** | Stops that no drawstop reaches: key-action noises, coupler and tremulant effects. |
| **Ranks** | Every rank by name, the finest choice. A rank left out is left out whichever stop plays it. Each rank's tooltip names the stops that play it (**Played by ...**), or says **Played by no stop: a noise, or wired to a key directly**. |

Each row has a tick box and, at the right, the memory it takes. A stop whose ranks ship no pipes in the set is greyed out (**This stop's ranks ship no pipes in this sample set**). A rank shows unticked and greyed when something above it leaves it out, and its tooltip says why: **Left out with the NAME perspective**, **Left out with the NAME windchest group**, **Left out with its stop**, or **Left out with every stop that plays it**. The rank's own choice waits underneath.

| Control | What it does | Default | Takes effect |
|---|---|---|---|
| **All stops** | Ticks every stop, including the effects and noises. | | At once |
| **No stops** | Unticks every drawn stop. Couplers, tremulants, effects and noises keep their state. | | At once |
| **Only the stops drawn now** | Loads only the stops drawn on the console at this moment. Couplers, tremulants, effects and noises keep their state. | | At once |
| Filter box | Shows only the perspectives, stops and ranks whose name holds the text, and the ranks of a division whose name holds it. The placeholder reads **Filter, for example: Rear, tremmed, Pedal**. Division headings are hidden while a filter is active. | Empty | At once |
| **Load only shown ranks** | Ticks every rank in the filtered list and unticks every other rank: filter for `middle`, then this button, to load one perspective. | | At once |
| **Load shown ranks** | Ticks every rank in the filtered list; the other ranks keep their state. | | At once |
| **Leave out shown ranks** | Unticks every rank in the filtered list. | | At once |
| **Mono** on a rank | Holds the rank in mono: about half the memory, and the sound in the middle. Deep pedal ranks are a good choice for it. A sample file that a stereo rank also plays stays stereo. | Off | At the next load |
| **Shown ranks mono**, **Shown ranks stereo** | Sets **Mono** on, or off, for every rank in the filtered list: filter for `Pedal`, then **Shown ranks mono**. | | At the next load |
| **Load the organ** | Loads the organ again with the choice. Highlighted when the choice differs from what is loaded. Closes the window. | | At once |
| Total line | **About N for this choice**, with **(the limit is N)** appended; red when the figure exceeds the limit. Reads **Estimating the memory each stop takes...** until the sample files have been measured. The figure is worked out as the load works it out, at the settings of the Loading tab: a sample a loaded rank shares counts once. When every single rank left out would leave nothing to play, it adds **The ranks left out would leave nothing to play, so they load**. | | Updated twice a second |

All stops are ticked by default. The keys work as follows: Space ticks or unticks the focused stop; Up and Down move to the previous and next stop shown; with Shift held, the arrows carry the focused stop's state onto each stop they reach. A press on a stop dragged across others gives them its new state. On a touch screen the finger scrolls a list longer than the window.

**Stored.** In the organ file: `skipstop <stop id>`, `skipperspective <name>` and `skiprank <rank id>`, one line for each item left out. The file is written shortly after a change.

## Levels {#levels}

![The Levels page](../images/organ-outputs.png)

A mixer for this organ: the master volume, and a strip for each division, each perspective and each mix. The outputs the ranks play through are in [Settings](general-settings.md#outputs), the same for every organ. [Audio, room and mixer](audio.md#output-routing-and-the-mixer) explains how the parts fit together.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **All to the default** | Every rank loses its own route and plays through the default destination. | | | At once |
| **Narrow strips** | More strips in view: the scales keep their ticks, without numbers. | Off | On, off | At once; global file `narrowstrips 1` |

The strips stand side by side by kind, each kind under its title: **Master** (the same as the top bar's volume), **Divisions** (a division of noises alone has no strip), **Perspectives** (**Windchest groups** for a GrandOrgue organ) and **Mixes**. A strip has a fader, a meter, **Mute**, **Solo** and a **MIDI** button. A narrow window shows the kinds as tabs, one at a time. A tab, or a right-click on it, opens that kind in a window of its own (**Own window**), to keep beside the console; closing the window puts it back. Phones and tablets have no such windows.

| Control | What it does | Default | Range | Takes effect |
|---|---|---|---|---|
| Fader | A live level, heard at once: 0 dB is the level as voiced. A drag moves the knob as far as the pointer moves along the fader. A division's fader acts on every rank in it. A double-click on the readout types a level in dB. | 0 dB | **Off**, -40 dB to +24 dB | At once |
| Meter | The strip's level. On the Master strip, the loudest output after the master volume; red near full scale. | | | Live |
| **Mute** | Silences the strip; the fader stays where it is. | Off | On, off | At once |
| **Solo** | On an output strip, only the soloed outputs sound, and an output that sends into a soloed output keeps playing its sends; on another strip, only the ranks under a soloed strip sound. | Off | On, off | At once |
| **MIDI** | Learns a knob or a pedal for the level (**Learn: move the knob or pedal**), and buttons for mute and solo (**Learn: press the button**). When a pedal stops short of the top or the bottom, **Closed position: where the pedal is now** and **Open position: where the pedal is now** take its ends from where it stands, and **Range...** takes them typed, 0 to 127. A closed value above the open one suits a pedal that counts down. **Use the pedal's whole travel** goes back to 0 to 127. **Clear mapping** removes the mapping. | | | At once |

A double-click on a mix's name renames it; a right-click on its strip offers **Rename** and **Remove mix**. The box on a strip sends every rank under it to one output or speaker group.

The faders are kept: an output's with the machine's outputs, for every organ, and the others (divisions, perspectives, mixes) with the organ, saved a moment after each move. Mute and solo are not kept. The knobs learned for them are kept with the organ's MIDI mapping; an output's knob is kept for every organ. The control API reads and sets the same faders as `divisions`, `pairs` and `ranklevels`, and the web console shows the division and output faders under **Levels**.

**Stored.** The organ file holds `mix` lines and `livelevel` lines, and `gain` for the master volume.

## Rank routing {#rank-routing}

![The Rank routing page](../images/organ-rank-routing.png)

Where each rank of this organ plays. No sample set declares an audio routing, so the routing is the player's.

A list of the ranks, each with a tick box and where it plays. A box at the top narrows the list to a division (**Every division** by default), to the noises of the organ (**Noises**), or to one perspective of every division or of one, and a filter box narrows it by name (**Filter, for example: Rear, tremmed**). A grid of divisions by perspectives (microphone positions) shows each cell's rank count; ticking a cell selects every rank of that division and position. **Select shown ranks** and **Deselect all** set the boxes; a right-click on a rank offers **Select whole stop** and **Deselect whole stop**. **Send selected ranks to...** sends them to an output, a speaker group or the default. **Add selected ranks to mix...** puts them in a mix: **New mix**, an existing mix, or **No mix**. A mix is a set of ranks with a fader of its own on the mixer; a rank is in one mix at most. The line under the heading reads **A rank with no route of its own plays through the default destination.**

To play the stop clicks, the blower and the noises of the keys on a speaker of their own, choose **Noises**, press **Select shown ranks** and pick the output under **Send selected ranks to...**.

A rank is routed when a note starts, so notes already sounding keep the output they began on. The output of a rank is independent of its enclosure: a Swell rank stays behind the Swell shades whichever output carries it.

**Stored.** The organ file holds `route <rank> bus <n>` or `route <rank> group <n>` for each rank routed by hand, written by **Save** and by any other change that makes Masterpiece rewrite the organ file.

## Equalizer

The **Organ EQ** page.

![The Organ EQ page](../images/organ-equalizer.png)

An equaliser for the whole organ, saved for this organ. The one every organ without its own plays through is [EQ for all organs](general-settings.md#eq-for-all-organs). The organ as recorded is the reference, so the equaliser is off until it is turned on here. The curve in the upper part of the tab shows the combined response from 20 Hz to 20 kHz on a logarithmic scale, over the live spectrum of the organ; it is drawn orange while the equaliser is on and grey while it is off.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **On** | Switches the equaliser on. A band moved turns it on too. | Off | On, off | At once |
| **Preset** | Sets the EQ to a preset at once and turns it on: the program's eleven under **Presets**, then the player's own under **Your presets**. Reads **Edited** when the sliders no longer match any preset, and **Off** while the equaliser is off. | | The eleven below and the player's own | At once |
| Headphone search | **Search headphones**: type part of a name, in any order (`600 senn`), and the preset list holds the headphones and speakers found under **Headphone corrections**, each with the correction that makes it sound neutral. Return opens the list. Choosing one sets the bands and the gain and turns the EQ on. At most 200 are listed; case, accents, spaces and hyphens do not matter. | | | At once |
| **Save as preset...** | Keeps the EQ as it is now as a preset of the player's own, under a name, for every organ. | | | At once |
| **Duplicate** | A copy of the preset last chosen, as one of the player's own. | | | At once |
| **Update** | Stores the EQ as it is now in the player's preset last chosen. The program's eleven cannot be changed. | | | At once |
| **Rename...**, **Delete** | Rename or delete the player's preset last chosen. A deleted preset's MIDI mapping goes with it. | | | At once |
| **MIDI...** | Maps a MIDI button to the preset chosen, or to **Voicing EQ: next preset** and **Voicing EQ: previous preset**, which go round the whole list. **Learn**, **MIDI window...** and **Clear mapping**, as on a piston. The mapping is the console's, the same on every organ. | | | At once |
| **Reset** | Brings back the EQ for all organs (off and flat when none is set), and forgets the EQ saved for this organ. | | | At once |
| Ten band faders | One fader for each band, at 31.5, 63, 125, 250, 500 Hz, 1, 2, 4, 8 and 16 kHz as they come. The lowest and highest bands are shelves; the other eight are peaks. A double-click returns a fader to 0. | 0 dB | -12 to +12 dB in steps of 0.5 | At once |
| Frequency knob (under each band) | The band's frequency. A double-click returns it to the frequency it came with. A value can be typed, in Hz or with `k`. | As above | 20 Hz to 20 kHz | At once |
| Width knob (under each band) | For a peak, the width as a Q: more is narrower. For a shelf, the slope as a Q: 1.4 the steepest, less a gentler slope. A double-click returns it to 1.4. | Q 1.4 | Q 0.3 to 8 | At once |
| **Gain** | The output gain, to make up for what the bands add or take. | 0 dB | -12 to +12 dB in steps of 0.5 | At once |
| **Attack** and **over** | The attack's emphasis: each pipe begins this much louder, or softer when negative, and comes to its own level over the time given. More or less chiff, on the pipes' own speech; noises and releases start as recorded. Applies whether the EQ is on or off. A double-click returns the level to 0. | 0 dB (off), 40 ms | -12 to +12 dB in steps of 0.5; 5 to 300 ms | From the next note |

Every organ starts from the EQ for all organs. An organ gets an EQ of its own only from **Save** at the top of this page, the **On** box included; other saves of the organ file leave it on the one for all organs. A change here is heard at once and kept by **Save**.

### Presets

The program's eleven presets, in dB for the bands from 31.5 Hz to 16 kHz:

| Preset | 31.5 | 63 | 125 | 250 | 500 | 1k | 2k | 4k | 8k | 16k | Gain | For |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| **Flat** | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | The organ as recorded |
| **Brighter** | 0 | 0 | 0 | 0 | 0 | 0 | +1 | +2 | +3 | +3 | -1 | Upper harmonics, for a set that sounds dull through the speakers |
| **Chiff** | 0 | 0 | 0 | 0 | 0 | +1 | +2 | +3 | +2 | +1 | -1.5 | The speaking attack of flue pipes |
| **Warm** | +1 | +2 | +2 | +1 | 0 | 0 | 0 | -1 | -2 | -3 | -1 | A fuller, rounder sound |
| **Less boom** | -3 | -3 | -2 | -1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | A room whose bass booms, or speakers close to a wall |
| **Small speakers** | +5 | +4 | +2 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | -3 | Speakers that cannot reach the pedal's fundamentals |
| **Softer treble** | 0 | 0 | 0 | 0 | 0 | 0 | -1 | -2 | -3 | -3 | 0 | Mixtures and reeds that sound harsh in a small room |
| **Clarity** | 0 | 0 | -1 | -2 | -2 | 0 | +1 | +1 | 0 | 0 | 0 | Less of the low middle that makes a full registration muddy |
| **Quiet listening** | +5 | +4 | +2 | 0 | 0 | 0 | 0 | +1 | +2 | +3 | -3 | Playing at a low level, where the ear hears less bass and treble |
| **Headphones** | +1 | +1 | 0 | 0 | 0 | 0 | -1 | -1.5 | -1 | 0 | 0 | Headphones |
| **Bass reduction** | cut | cut | +1.5 | +1 | 0 | 0 | 0 | 0 | 0 | 0 | 0 | Speakers that distort on the pedal's lowest notes. A cut-off at 70 Hz takes out what lies below, at 12 dB an octave. |

A preset of the player's own can start from any of them: choose it, move the faders, then **Save as preset...**.

**MIDI.** A button learned for a preset recalls it, and **next preset** and **previous preset** step through the list; the status line names the preset recalled. The mapping is kept with the console mapping (`eq-preset <id>`, `eq-preset-next`, `eq-preset-prev` in the `.mpmidi` files), so the same buttons work on every organ.

**Stored.** The default is the key `defaulteq <on> <gain> <band 1> ... <band 10>` in the global file, written while the default is on or not flat. The organ's own EQ is the key `eq <on> <gain> <band 1> ... <band 10>` in the organ file, written whatever it is, off and flat included, once **Save** on this page has been pressed. When a band's frequency or width has moved, both lines go on with the ten frequencies and the ten widths. **Reset** removes the `eq` line from the organ file. The attack is the key `attack <dB> <ms>` in the organ file, absent while it is off. The player's presets are the keys `eqpreset <id> <gain> <band 1> ... <band 10> <name>` in the global file, one per preset, numbered from 101, and `eqpresetnext <id>`, the number the next one gets; a number is never given twice. The program's eleven are numbered 1 to 11 and are not written.

## Division EQ {#division-eq}

![The Division EQ page](../images/organ-division-eq.png)

One row per division with pipes: **Brightness** (a shelf above 3 kHz), **Bass** (a shelf below 200 Hz), each -12 to +12 dB, **Pan**, **Width** and **EQ...**. **Brightness** and **Bass** are the two shelves of the division's EQ; **EQ...** opens the whole EQ, as the [Rank EQ](#eq-pan-and-width) has it. Every rank in the division hears the division's EQ before its own; the pans add, held to full left and full right, and the widths multiply. A division of noises alone (a blower, stop and key-action noises) has no row; its noises are voiced on the [Voicing](#voicing) tab. Heard at once and kept with the organ's voicing.

## Voicing

![The Voicing page](../images/organ-voicing.png)

The player's adjustments of level, tuning and tone, for a whole rank or for single pipes, in the way a voicer goes round an organ. A rank adjustment and a pipe adjustment add. Level and tuning are applied when a note starts, so they cost nothing while it sounds, and they work with **Bypass all effects** on. Notes already sounding keep what they began with. The **Voicing** box on the [Loading](general-settings.md#engine-switches) tab turns every level and tuning adjustment off while it is cleared; the organ then plays as recorded.

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Choose by** | Whether the next box picks one rank, or every rank of a stop, a division, a windchest, a perspective or the whole organ at once. A stop's ranks include the recordings its tremulant plays. A change reaches each rank chosen; with **One pipe** it reaches the pipe at that note in each. **By windchest** is offered on an organ with two windchests or more, and **By perspective** on a set recorded from several places. | **One rank** | **One rank**, **By stop**, **By division**, **By windchest**, **By perspective**, **All ranks** | At once |
| Rank box | The rank, stop, division, windchest or perspective, with the ranks it reaches. Ranks left out of the load are not offered. | The first | The items of the loaded organ | At once |
| **Test note** | A key plays what is chosen here alone; another key moves it there, and the same key again stops it. The keys drawn on screen sound it on every manual. It switches off when you leave the **Voicing** page. | Off | On, off | At once |
| **Keys choose the note** | A key played chooses its pipe, with the test note or without it. Off, the pipe chosen stays, and the test note plays its neighbours beside it. Cleared when **Applies to** leaves **One pipe**. | Off | On, off | At once |
| **MIDI** | Buttons on the console for level and tuning, acting on the rank or pipe chosen here: **Voicing: level -**, **Voicing: level +**, **Voicing: tuning -**, **Voicing: tuning +**, each with **Learn**, **MIDI window...** and **Clear mapping**. The mapping is the console's, the same on every organ. | | | At once |
| **Applies to** | Whether the sliders adjust the whole rank, one pipe of it, or the pipes on one side of the chest. | **Whole rank** | **Whole rank**, **One pipe**, **C side**, **C# side** | At once |
| **MIDI note** | The pipe, chosen by its note, shown with its name. Active when **One pipe** is selected. A rank without a pipe at that note reports **This rank has no pipe at that note**. | 60 | 0 to 127 | At once |
| **Level** | The level change of the rank or of the pipes chosen. | 0 dB | -12 to +12 dB in steps of 0.1 on the slider; -24 to +24 dB on the faders of [All pipes](#all-pipes) and with the console's voicing buttons; -24 to +12 dB through the control API | On the next note |
| **Tuning** | The pitch change. | 0 cents | -100 to +100 cents in steps of 0.1; the first 25 either way take four fifths of the travel | On the next note |
| **Brightness** | The treble shelf, above 3 kHz, of the rank's EQ or of the pipes chosen. A pipe's own shelf is on top of its rank's. | 0 dB | -12 to +12 dB in steps of 0.5 on the slider; -24 to +24 dB on the pipe faders and with the console's buttons; -12 to +12 dB through the control API | At once for a rank, on the pipes sounding too; from the next note for a pipe |
| **Bass** | The bass shelf, below 200 Hz, as **Brightness**. | 0 dB | As **Brightness** | As **Brightness** |
| **Pan** | Where the rank stands, from full left to full right. A rank's only. | 0 | -100 to +100 | At once |
| **C / C#** | The two sides of the chest apart: the C side (C, D, E, F#, G#, A#) this far to the left and the C# side as far to the right, on top of **Pan**. Below 0, the other way round. It opens up a mono rank, or one whose **Width** is reduced. A rank's only. | 0 | -100 to +100 | From the next note |
| **Width** | The rank's stereo width: 0% mono, 100% as recorded, 200% twice as wide. A rank's only. | 100% | 0 to 200% | At once |
| **Release** | The longest the rank sounds after the key is let go. The shorter of this and **Release tail** in [Sample loading](general-settings.md#sample-loading) counts. A rank's only. | Max | 50 ms to 5 s, Max | On the next note |
| **A / B** | Swaps between the two complete voicing sets A and B, so a change can be compared with what was there before. | Slot A | A, B | At once |
| **Copy to other** | Copies the live slot to the other, so that B starts as a variation of A. | | | At once |
| **Reset this** | Returns the selected rank or pipe to 0 dB and 0 cents, and a rank's EQ to its two shelves at 0 dB. | | | On the next note |
| **Reset everything** | Clears every adjustment in the live slot. | | | On the next note |
| **Copy to ranks...** | Gives the rank shown, with each of its pipes and their EQ, to the ranks chosen: **Every other rank** or one rank by name. Each pipe goes to the pipe on the same key; a key the target lacks is skipped, and a target pipe on a key the source lacks returns to neutral. With more than one rank chosen above, it asks for one. | | | At once |
| **Rank EQ...** | The parametric EQ of each rank chosen: **On**, the bands, and **Flat** (a bass shelf and a brightness shelf at 0 dB, as the EQ comes). Its two shelves are **Bass** and **Brightness**. Heard at once, on the pipes sounding too. | Two shelves at 0 dB | | At once |
| **Pipe EQ...** | A parametric EQ of the chosen pipe's own, on its attack, sustain and release: **On**, the bands, and **Flat** (two bands at 0 dB, as the pipe's EQ comes). Heard at once on the pipe sounding. On a rank it opens for the pipe at the note in **MIDI note**. | Off | | At once |
| **Tremulant rate...** | The rate of each tremulant that Masterpiece makes itself: the tremulant, its rate on a slider or as a number, the original rate of the definition, and **Reset** to return to it. The rate is the same in both slots, and is saved with the organ. Shown on an organ with such a tremulant; a tremulant recorded in the samples keeps its own rate. | The definition's | 1.0 to 10.0 Hz in steps of 0.1 | At once, on the pipes sounding too |
| Status line | **Slot A  -  N rank(s), N pipe(s) adjusted  -  takes effect on the next note**, after **Changes N ranks** or **Changes N pipes** when a change reaches more than one, and **Plays FILE** for one pipe: the file it plays, which names the sound of a noise rank's pipe. | | | |

### All pipes
Under the sliders, a desk of upright faders: the rank's own value at the left (**Rank**), then a fader per pipe, lowest note first, a gap between octaves, the sharps coloured as on a keyboard. **Shows** chooses what the desk shows and sets: **Level**, **Tuning**, **Brightness** or **Bass**. The faders go 24 dB either way, or 50 cents for **Tuning**. Every pipe is named under its fader; the C's and the chosen pipe are brighter, the sharps dimmer. A click on a pipe's fader chooses that pipe above and sets it; a drag across the pipes draws them, each note on the straight line between the two values; a double-click puts one back; the wheel moves one a step. With several ranks chosen, a pipe's fader moves the pipe at that note in every rank chosen.

**Fill between** shapes a rank from a few pipes. Set two or more pipes one at a time: each gets a dot. **Fill between** then puts the pipes between the dots on a smooth curve through them, which never goes above or below the two dots it runs between, and gives the pipes beyond the first and the last dot the value of the nearest one. A double-click makes a point at 0. A right-click marks a pipe at the value it has, or takes its mark away. The dots go when another rank or another value is shown.

### EQ, pan and width

Each rank and each division has a parametric EQ, the same as a pipe's: up to 32 bands, each a **Peak**, **Low shelf**, **High shelf**, **Low pass**, **High pass** or **Notch** with its frequency, width and gain, -24 to +24 dB. It comes as two shelves, the bass below 200 Hz and the treble above 3 kHz: these are **Bass** and **Brightness**, on the sliders, on the faders of [All pipes](#all-pipes), on the console's buttons and through the control API. Bass and Brightness kept by an earlier version open as those two shelves and sound the same. A rank hears its division's EQ, then its own; a pipe hears its rank's, then its own shelves and its own EQ. So a division can shape every rank in it, a rank can be shaped on its own, and a pipe that stands out from its neighbours can be brought back in line. While no EQ does anything, the organ sounds as recorded and the filters cost nothing; a pipe without shelves of its own is never filtered on its own. The same holds for pan and width: in the middle and at 100% nothing is processed. These need the effects: **Bypass all effects** switches them off. A division's EQ, pan and width are set in **Division EQ...** on the [Outputs](#division-eq) tab.

**Stored.** In the organ file, as `voicingadj` lines for both slots, `voicingdiv` lines for the divisions, `voicingpipeeq` lines for the pipes' own EQ, `voicingrankeq` and `voicingdiveq` lines for the ranks' and the divisions' EQ, and `voicingslot b` when slot B is live. The `voicingadj` and `voicingdiv` lines keep the two shelves too, for an earlier version. The voicing is saved with the organ a moment after each change, and by **Save for this organ**. A rank number has no meaning in another instrument, so adjustments never carry across organs, except between versions of the same organ through **Organ > Copy settings from another organ...**.

## MIDI {#midi}

What this organ adds to the console's MIDI. The inputs, the pedals and the buttons every organ shares are in [Settings](general-settings.md#midi). [MIDI and consoles](midi.md) explains the channel assignment in depth.

### Keyboards {#keyboards}

![The Keyboards page](../images/organ-midi.png)

The keyboards of the loaded organ.

| Control | What it does | Takes effect and storage | Shown in |
|---|---|---|---|
| **Keyboards** heading, then one row for each playable keyboard of the loaded organ | The keyboard's name, what plays it, one line per entry (`Any device  ch 2  keys C2 (36) to C7 (96)`), or **No MIDI device plays it**, and **MIDI window...**, which opens the [dialog for the manual](midi.md#the-dialog-for-one-manual). In a plugin a keyboard with no entry reads **Default (channel N)**. | | All |
| Shared line | When two keyboards answer one channel, a line **Shared -- Channel N: name, name** names them. One keyboard can play two divisions this way. When a keyboard's channel already plays another, a line says which channel to choose to play both. | | All |
| Line under the rows, with **Use default** | Where the channels come from: **The default channels: Settings > MIDI > Keyboards**, or **Channels of its own, saved with this organ**. **Use default** puts the keyboards back on the [default channels](midi.md#default-channels), which they follow from then on. | At once | All |
| **Manual buttons** | The controls that bring a manual to another keyboard, one line each, or **No controls yet.** **Learn manual buttons...** lists the manuals; choosing one opens its dialog at the **Controls** tab. | At once. Saved with the organ's MIDI mapping. | Advanced |
| **Clear all mappings** | Removes this organ's own mapping: its keyboards, pedals, stops and controls. The keyboards go back to the default channels. What the console does on every organ stays. | At once | Advanced |
| **From GrandOrgue...** | Reads GrandOrgue's settings file for this organ and brings over its MIDI, registrations, voicing, swells and temperament. The organ must be loaded from its GrandOrgue `.organ` file. See [Bringing an organ over from GrandOrgue](midi.md#bringing-an-organ-over-from-grandorgue). | At once | All |

### Expression pedals {#expression-pedals}

![The Expression pedals page](../images/organ-pedals.png)

The organ's swell boxes and other pedals in a list, its own crescendo with them, each with what moves it. The console's pedals from [Settings](general-settings.md#pedals) move the boxes by order: the first pedal the first box, the second the next. A row then names its pedal, such as **Expression pedal 1**.

**Console pedal** gives the box chosen another pedal on this organ:

| Choice | What moves the box |
|---|---|
| **By order** | The pedal in the box's place. This is the default. |
| **None** | Nothing |
| **Expression pedal 1** to **Expression pedal 4** | That pedal. It leaves the box it had by order. To move two boxes with one pedal, choose it for both. |

**Learn** gives the box a pedal of this organ's own. If that pedal is also one of the console's, it moves only the boxes you learn it for here. **Clear** leaves the box with no pedal until you choose one again.

The organ keeps these choices. The other organs keep the pedals from Settings. The other buttons are those of [Stops and controls](#stops-and-controls).

### Stops and controls {#stops-and-controls}

![The Stops and controls page](../images/organ-controls.png)

Every stop, coupler, tremulant, piston and other control of the organ in a list, each with what works it.

| Control | What it does |
|---|---|
| Filter box | Narrows the list to the rows whose name or section holds the words typed. |
| **Mapped only** | Shows only what has a mapping. |
| **Learn** | The row chosen waits for a control of the console: press it, or move it. The button reads **Stop** while it waits. A double-click on a row does the same. |
| **Learn in turn** | Learns the rows one after another from the row chosen: press the first control, then the next. **Skip** leaves a row as it is and goes on. |
| **Clear** | Removes the mapping of the row chosen. Its computer key and its Send events go too. |
| **MIDI window...** | Opens the row's [MIDI window](midi.md), with every choice for one mapping. |
| **Clear all** | Removes the mappings of every row of the list. Their computer keys and Send events go too. |

A control already in use elsewhere asks before it moves or is shared.

**Stored.** In the organ's `.mpmidi` file, at once.

## Realism {#realism}

![The Realism page](../images/organ-realism.png)

The temperament, the pitch, the unevenness of the pipes and the wind of this organ: the same controls as the top bar's **Tuning** button, described under [Temperament](playing.md#temperament). A GrandOrgue organ has two more:

| Control | What it does | Default | Range or options | Takes effect |
|---|---|---|---|---|
| **Tremulant pitch** | Adds a pitch swing to this organ's tremulants, in step with the level swing its definition sets. Shown for a GrandOrgue organ. | Off | On, off | At once; organ file `gotremulantpitch` |
| **Swell filter** | Darkens the tone of this organ's swell boxes as they close, on top of the level change its definition sets. Shown for a GrandOrgue organ. | Off | On, off | At once; organ file `goswellfilter` |

## Reverb

![The Reverb page](../images/organ-reverb.png)

The room of this organ: an impulse response, its wet level, and a room of its own for each output past the first, under **Other output pairs**. [The room](audio.md#the-room) describes every control and how the response is used.

## Where the organ's settings are kept

The organ file is `organs/<organ key>.mporgan` in the data folder (see [Settings](general-settings.md#where-settings-are-kept) for the folder on each system). It is plain text; each line is a key, a space and a value, and lines that start with `#` are ignored. When Masterpiece loads an organ it reads the global file first and the organ file after it, so an organ file overrides the global defaults and a value given on the [command line](command-line.md) overrides both for that run.

**Save** on any page writes the whole file from the live state; on the Organ EQ page it also keeps the EQ as this organ's own. So do the automatic writes that follow a change to the stops and perspectives, the voicing, the faders, the release tail cutoff, the reverb, the combinations window and a few other items. The sample loading lines are in the file only while the organ keeps a copy of its own, with the line `ownloading 1`.

| Key | Value | Set by |
|---|---|---|
| `ownloading` | `1` while the organ keeps its own copy of the Sample loading settings, the lines from here to `originalpitch` | **Save for this organ** on **Sample loading** |
| `owncombinationbuttons` | `1` while the organ keeps its own copy of the combination buttons, in its `.mpmidi` file | **Save for this organ** on **Combination buttons** |
| `storage` | `16`, `20`, `24` or `32` (32 is float) | **Bits per sample** |
| `mono` | `1` or `0` | **Sound**: **All mono** |
| `monopedal` | `1` or `0` | **Sound**: **Mono pedal** |
| `shortreleases` | `1` or `0` | **Short releases** |
| `compress` | `0` off; `5` light, `2` medium, `1` full, `6` lossy; `3`, `4` and `7`, from earlier versions, load at their own level | **Compression in memory** and its box |
| `releases` | `0` all, `1` longest, `2` shortest, `3` none | **Releases** |
| `releaselength` | Milliseconds, `0` for whole | **Release length** |
| `releasecutoff` | dB, `0` for never | **Tail cutoff** |
| `releaseshortgain` | `1` scaled, `2` scaled and faded | **Short note release** |
| `releasebuffer` | The release buffer in seconds, two decimals: `0.00` for automatic, `0.25`, `0.50`, `1.00`, `2.00` | **Release buffer** |
| `reverb` | `<on> <wet> <path>` | The **Reverb** page |
| `rate` | Hz, `0` as recorded | **Sample rate** |
| `sparse` | `2` every second note, `3` every third note, `4` half by the sides; absent means every note | **Notes loaded** |
| `stream` | `1` or `0` | **Releases from disk** |
| `streamhead` | Frames of a release held when streaming | Set by Masterpiece |
| `streamheadpct` | `0`, `25`, `50` or `75` | The stream box |
| `preload` | `0` whole, `1` up to the loop, or a frame count from an earlier version | **Preload** |
| `root` | A folder, written only when set | **Organ folder** |
| `simple`, `wind`, `bellows`, `tremulant`, `enclosure`, `voicing`, `originalpitch` | `1` or `0` | The engine switches |
| `gotremulantpitch`, `goswellfilter` | `1`, written only while on | **Tremulant pitch**, **Swell filter** |
| `programcouplers` | `1` or `0` | **Extra couplers** |
| `basscouplers`, `bassrange`, `pedalmanual` | The bass and melody couplers, the top key of the bass, the manual the pedal divisional follows | **Window > Couplers**, the Combinations window |
| `gain` | The master gain (linear) | The volume slider in the top bar |
| `routing`, `route <rank> bus <n>`, `route <rank> group <n>` | Where a rank plays | The **Rank routing** page |
| `mix` | A mix: its number, its ranks and its name | **Add selected ranks to mix...** |
| `livelevel` | A fader not at 0 dB: `rank`, `division`, `group` or `mix`, its number and its value | The mixer's strips |
| `tremulantrate` | A tremulant's number and its rate in Hz, for each one changed | **Tremulant rate...** on the **Voicing** page |
| `voicingadj`, `voicingdiv`, `voicingpipeeq`, `voicingrankeq`, `voicingdiveq`, `voicingslot` | The voicing sets A and B, the divisions and the live slot | The **Voicing** and **Division EQ** pages |
| `pipedetune`, `windsway`, `pipedrift` | The unevenness of the pipes' tuning and of the wind, in cents with one decimal; written only when above zero | **Unevenness** in the tuning panel |
| `windrealism` | `1` to `3`, **Fastest** to **Most realistic**; absent while it matches the default kept by the wizard | **Sound realism** in the tuning panel |
| `attack` | The attack's emphasis in dB and its length in ms, as `attack 4.0 60`; absent while it is off | The **Organ EQ** page |
| `eq` | The organ's own equaliser, written whatever it is, off and flat included; absent while the organ plays the default EQ (`defaulteq` in the [global file](general-settings.md#the-global-file)) | **Save** on the **Organ EQ** page |
| `skipstop`, `skipperspective`, `skiprank` | One item left out | The **Stops, ranks and perspectives** page |
| `portable` | `1` | **Keep a portable copy of this organ** |
| `organcache` | `1` its own cache, `0` no cache, `2` as in Settings; absent while it matches the program's default | **Organ cache** |
| `combset` | The combination set in use | **Set in use** in the Combinations window |
| `licenceconfirmed` | `1` | **Organ > Licence accepted** |
| `encryptedok` | number of encrypted samples | **Load the rest** in the dialog **Encrypted samples in this organ** |
| `temperament`, `pitchhz`, `pitchnote`, `transpose` | The tuning chosen for this organ | The tuning controls |
| `combwindow`, `pagewindow` | The place of the combinations window and of console pages in windows of their own | The windows themselves |
| `control`, `switch`, `state`, `stopon` | Controls and switches the organ asks to remember, and the registration saved as the starting state | The console |
| `keepon` | One control pistons and cancels leave on, by its id | **Keep on** in the control's right-click menu |
| `organname`, `definition` | The organ's name and its definition file, for the player reading the file | Every write |

The outputs (`buses`, `busir`, `groups` and the other output keys) are kept in the [global file](general-settings.md#the-global-file). The key `cache` of an earlier version is ignored: the sample cache is a program setting. When the volume slider moves, only the `gain` line is rewritten, so the slider writes no other unsaved change to disk.
