# Files and folders

Masterpiece keeps its own files in one settings folder in the user's profile and writes a few files next to an organ's installation. This page lists every file and folder the program reads or writes, where each lives on each system, what it holds, and what happens when it is deleted. It ends with what the program sends over a network: the update check, and nothing else.

## The settings folder

| System | Settings folder |
|---|---|
| Windows | `%APPDATA%\Masterpiece` (`C:\Users\<name>\AppData\Roaming\Masterpiece`) |
| macOS | `~/Library/Masterpiece` |
| Linux | `~/.config/Masterpiece` |
| Linux (Flatpak) | The same path inside the application's sandbox storage |
| Android | `Masterpiece` in the app's private storage, which other apps cannot reach |
| iPhone and iPad | `Masterpiece` in the app's private storage |

The folder is hidden on Windows (`AppData`) and on macOS (`Library`). **Open the log folder**, on the **Diagnostics** tab (**Help > Diagnostics...**), opens it on a desktop system.

The standalone program and the plugins share this folder, so both see the same settings, combinations, MIDI mappings and favourites. On a phone or tablet, uninstalling the app removes it.

The Flatpak sandbox gives the program access to the home folder, `/media`, `/run/media` and `/mnt`, so organs on those paths open without further steps. Other paths are outside the sandbox.

### Layout

```
Masterpiece/
  settings.mpglobal            global settings and favourites
  audio.xml                    audio device state (standalone program)
  window.txt                   main window position (standalone program)
  dialogs.txt                  dialog sizes
  jack-connections.txt         JACK MIDI connections (Linux)
  split-keyboard.txt           split keyboard presets and controls
  masterpiece.log              this session's log (standalone program)
  masterpiece.previous.log     the previous session's log
  backups/                     settings saved before an import or a copy
  organs/                      <organ>.mporgan, <organ>.mppanels
  midi/                        <organ>.mpmidi, console.mpmidi
  combinations/                <organ>.mpcomb, <organ>.<set>.mpcomb
  split/                       <organ>.mpsplit
  synth/                       <organ>.mpsynth
  cache/                       samples-<organ>.mpcache
  Packaged/<id>/               organs unpacked from their archives
  Artwork/<id>/                console images from archives joined to an organ
  Portable/                    copies that keep an organ playable without its files
  Standard noises/             generated stand-ins for a set's standard noises
  jOrgan/<name>-<hash>/        jOrgan organs: samples as WAV files, skin pictures, unpacked sfArk files
  consoles/                    console profiles, and active.txt naming the one in use
  editor/organs/               the stops of each installed organ, for the organ editor
  editor/draft/                pictures of an organ that is being edited and not saved yet
  Organs/                      packages copied into the app (Android)
  Linked/                      packages read where they are (Android)
```

### How a file is named for an organ

Per-organ files are named by the organ's identity, so renaming or moving the sample set keeps its files.

- An organ that declares an identity is `<name>-<UniqueOrganID>`. `<name>` is the organ's name with letters and digits kept, spaces, hyphens and underscores turned into hyphens, cut to 48 characters.
- An organ that declares none is `<name>-p<16 hexadecimal digits>`, a hash of the definition's full path in lower case. Moving such an organ starts it with fresh files.
- Files written by older versions under the definition's own file name are adopted and rewritten under the new name at the next save.

## Global files

### `settings.mpglobal`

A text file, one `key value` per line, lines starting with `#` ignored. It holds the settings that apply to every organ, the outputs with their EQ profiles, the favourites, and the defaults an organ without settings of its own starts with. The first start of the standalone program shows the first-run wizard while this file does not exist; a plugin load creates it. [Where settings are kept](general-settings.md#where-settings-are-kept) lists every key, its value and the control that writes it.

The standalone program rewrites the file at once when most of these change. The plugins read it at each organ load, and read the favourites again when another instance has written them.

Deleting `settings.mpglobal` resets every program-wide setting and the outputs, empties the favourites and the library list, turns the first-run wizard on again, and removes the crash mark. Organs keep their own files.

### `audio.xml`

The audio device state: driver, device, sample rate, buffer size and channels, as the audio device manager writes it. Written when the standalone program quits. A saved state that no longer matches the hardware is dropped and the defaults return. Deleting it resets the audio device. The plugins do not use it.

### `window.txt` and `dialogs.txt`

`window.txt` holds the position and state of the main window. `dialogs.txt` holds the size each kind of dialog was last left at, one `kind=width height` line each. A window position that no screen shows is moved onto a screen at the next start. Deleting either resets the layout.

### `settings-lock.txt`

The [lock](general-settings.md#lock) of the settings. It holds a number made
from the code. Deleting it takes the lock off.

### `jack-connections.txt`

On Linux, the JACK ports connected to Masterpiece's JACK MIDI input, one port name per line, restored at the next start. Deleting it drops the connections.

### `split-keyboard.txt`

The split keyboard's presets, triggers and the chosen source keyboard. See [Split keyboard](split-keyboard.md). Deleting it removes the presets.

## Per-organ files

All files below are in the settings folder, named `<organ>` as described above.

| File | Holds | Written |
|---|---|---|
| `organs/<organ>.mporgan` | The organ's settings: loading choices, engine switches, master gain, reverb impulse response, voicing and the organ's own voicing EQ (the `eq` line, present once **Save** has been pressed on the **Organ EQ** page), mixer routes, stops, ranks and perspectives left out, the notes loaded, tuning, window places, the registration saved with **Organ > Save starting stops**, and the controls and switches the organ marks to be remembered. | **Save** in the top bar or on a page of Organ settings, **Save starting stops**, the volume slider, and when controls move |
| `organs/<organ>.mppanels` | The organ's panels (**View** menu panels). | When a panel changes |
| `midi/<organ>.mpmidi` | The organ's MIDI mapping: manuals, stops, shoes, divisionals. | When the mapping changes |
| `midi/console.mpmidi` | The player's console on every organ: stepper, generals, setter, **Again**, the crescendo's **<** and **>**, the reversibles and the expression pedals. | With the organ's MIDI mapping |
| `combinations/<organ>.mpcomb` | The default combination set: the organ's pistons as the player set them, and the player's generals, divisionals, reversibles and stepper frames (lines prefixed `player`). The organ's own switches are not stored in them. | When a piston is stored |
| `combinations/<organ>.<set>.mpcomb` | A named combination set. | **Save as new set...** |
| `split/<organ>.mpsplit` | The organ's split keyboard layout. | When the layout changes |
| `synth/<organ>.mpsynth` | The organ's [synthetic stops](synthetic-stops.md): its panels, their stops and the voicing of each rank. | When a panel changes |

Deleting a per-organ file resets that part for that organ. Deleting `organs/<organ>.mporgan` makes the standalone program open **Organ settings** again before the organ's next first load. Deleting a `.mpcomb` file removes the stored pistons and cannot be undone; copy the file first if the registrations matter.

### Files next to an organ's samples

When a composite organ plays packages that are not in its folder, Masterpiece records where it found them in the organ's root folder, the folder that holds `OrganInstallationPackages` (for an organ opened from packages, its folder under `Packaged`):

| File | Holds |
|---|---|
| `package-folders.txt` | One line per package: its number, a tab, and the folder the player chose. |
| `joined-packages.txt` | Archives of other organs that supply packages, one path per line. |
| `joined-<id>.txt` | The file index of such an archive, so that it is read once. |

Deleting them makes the next load search again and, if needed, ask for the packages again. For an installed Hauptwerk-format organ these files are written inside the installation folder. Masterpiece writes nothing else there.

## The sample cache

With **Sample cache** **On**, each organ has `cache/samples-<organ>.mpcache`, its decoded samples. `cache/samples.mpcache` is the one shared file of `--cache single`. A cache is read only when the organ's definition (size and modification time) and every loading setting that changes the stored bytes match; any difference rebuilds it. A file ending in `.part` is a cache being written; the program moves it into place when it is whole.

The folder is the `cache` folder of the settings folder, or the **Cache folder** chosen on the **General** tab of the settings window. If the chosen folder cannot be created, the usual folder is used and **Run the checks** reports it. A cache is written only when the disk has room for it and a margin, a twentieth of the disk between 64 MB and 512 MB; the cache it replaces counts as room. **Delete all caches**, beside **Cache folder**, removes the cache files.

Deleting a cache file is safe: the next load of the organ decodes the samples again and writes a new cache, which takes as long as the first load. Caches can reach several gigabytes. An organ set to **Keep a portable copy of this organ** depends on its cache when its drive is unplugged; deleting that cache ends this until the organ loads completely again with its drive connected.

## Organs opened from packages

### `Packaged/<id>/`

When a `.rar` or `.orgue` package opens, Masterpiece unpacks the definition and the console artwork into `Packaged/<id>`: in the **Cache folder** when one is chosen, otherwise in the settings folder. A set unpacked before a cache folder was chosen stays where it is. `<id>` is derived from the archives themselves, so the same packages open the same folder from any location. The samples stay in the archives and are read in place.

| File in the folder | Holds |
|---|---|
| `masterpiece-archive.txt` | The path of the archive. It exists only after an unpack finished without damage. |
| `archive-index.txt` | The list of files in the archives and where each one starts. |
| `chosen-definition.txt` | The definition last opened, when the packages hold several. |
| The unpacked definitions and artwork | Everything except the samples. |

Deleting a folder under `Packaged` is safe while the original archives exist: the next open indexes and unpacks them again, which can take several minutes for a large set. The organ's settings are in `organs/` and stay. A folder without `masterpiece-archive.txt` counts as an unpack that did not finish and is rebuilt. The count of these folders is one line in **Run the checks**.

### `Artwork/<id>/`

The console images of an archive that supplies packages to an organ kept elsewhere (see [Packages found elsewhere](opening.md#packages-found-elsewhere)), beside `Packaged`. `complete.txt` names the archive and exists only after an unpack finished without damage. Deleting a folder is safe while the archive exists: the next load unpacks it again.

### `Portable/`

Created for organs with **Keep a portable copy of this organ**. `Portable/<organ>/` holds a copy of everything under the organ's root except the audio files (the definition, the console pictures and masks) and a `stamp.txt`; `Portable/index.txt` maps each original definition to its copy, one `original<TAB>copy` per line. When the original is missing, the program opens the copy and plays from the organ's cache. Deleting the folder removes the option until the next complete load.

### `editor/`

`editor/organs/` holds one list for each installed organ: its stops with their divisions and ranks, as the [organ editor](organ-editor.md) read them from the definition. A list is read again when the definition has another size or another time. `editor/draft/` holds the library pictures of an organ before its first save, and starts empty with each editing session. Both are safe to delete while the editor is closed.

The organs the editor saves are in the organs folder, `GrandOrgue/<name>/`. They are organs like any other, and the settings of each are in the files of the table above.

### `Standard noises/`

Generated 16-bit stereo WAV files that stand in for a set's standard key, stop and blower noises when the set does not ship them. They are created when needed and are safe to delete.

## Phones and tablets

| Folder | Holds |
|---|---|
| `Organs/` | On Android, packages copied into the app when the player picks them. A package picked again with the same size is reused. |
| `Linked/` | On Android, links to packages read where they are, with `documents.txt` listing the documents to link again at the next start. |

On iPhone and iPad, packages come through the Files app and are read where they are. Deleting these folders on Android removes the copies; open the packages again to restore them. See [Phones and tablets](mobile.md).

## Logs

| File | Holds |
|---|---|
| `masterpiece.log` | The current session: version, audio device, each load stage with its time, MIDI events when logging is on, the once-a-second figures of the **Log ...** switches on the **Diagnostics** tab (`log: <type>: <figures>`), warnings and failures. |
| `masterpiece.previous.log` | The session before. |

The standalone program moves `masterpiece.log` to `masterpiece.previous.log` at each start and replaces the older previous log, so two starts in a row leave only the later two sessions. `--log <file>` writes the log to the named file and bypasses both. The plugins write no log. Deleting the logs is safe. See [Troubleshooting and caveats](troubleshooting.md).

**Run the checks** writes a temporary file `.masterpiece-check` in the settings and cache folders to test them and deletes it at once. **Send the report and the log** on a phone writes `masterpiece-report.txt` in the system's temporary folder and shares it with the log files.

## Recordings and other files you choose

Masterpiece writes these where the player says.

| Output | Format | Chosen in |
|---|---|---|
| Audio recording | 24-bit WAV of the output after the master fader and before the metronome | **Window > Recorder**, **Record audio** |
| MIDI performance | Standard MIDI file with notes, stops and shoes, with a tempo of 60 bpm (one quarter note per second), so that a take keeps its length | **Window > Recorder**, **Save MIDI...** |
| MIDI file for other programs | Standard MIDI file with a track per keyboard, the registration as markers when **Write the registration as markers** is ticked | **Window > Recorder**, **Save for a sequencer...** |
| `--record-audio`, `--record-midi` | The same formats | The command line |

A file dialog asks before it replaces a file of the same name; the command line replaces it.

Two outputs go to a fixed folder, `Documents/Masterpiece/Recordings` in the user's documents folder:

| Folder | Holds |
|---|---|
| `Recordings/` | The takes saved by the console's Record button, one MIDI file each, named `<organ> <date> <time>.mid`. |
| `Recordings/Archive/<date>/` | With **Archive everything played** on (**Settings > MIDI > Keyboards...**), every take, one MIDI file each, named by its time and organ. A take begins with the first note and ends after the silence chosen. The oldest files go first when the folder passes its size or age. |

## Settings exported to a file

**File > Export settings...** writes every setting into one `.zip` file, `Masterpiece settings.zip` by default; **File > Export organ settings...** writes the loaded organ's, `<organ> settings.zip`. **File > Import settings...** reads either kind back, after a window says what it holds and which version wrote it. Desktop systems only.

| In the archive | Holds |
|---|---|
| `masterpiece-settings.txt` | The manifest: the scope, the organ, the version that wrote it and the path of each file. |
| `f1`, `f2`, ... | The files: for an organ, its `.mporgan`, `.mppanels`, `.mpmidi`, `.mpcomb`, `.mpsplit` and `.mpsynth` files; for everything, those of every organ and `settings.mpglobal`, `midi/console.mpmidi` and `split-keyboard.txt`. |

The audio device setup stays out, because it belongs to the computer. An import first saves the files it replaces to `backups/` in the settings folder; the message at the end names the file. **Organ > Copy settings from another organ...** saves the organ's files there in the same way. The file dialogs reopen in the folder last used for each kind.

Masterpiece reads the organs the player opens, the MIDI files the player loads, and the impulse responses, room correction filters, Equalizer APO texts and Scala `.scl` files the player picks. The paths of an impulse response and a Scala file are stored in the organ's `.mporgan` file.

## Privacy

Masterpiece's one connection is the update check, from version 0.8.1. The control API and the web console, when the player turns them on, serve the local network and send nothing out; see [Remote control](remote.md).

- **The update check.** Once a day, ten seconds after the standalone program starts, it asks GitHub for the newest release of Masterpiece, at `https://api.github.com/repos/bonninr/masterpiece/releases/latest`, and reads its version number. When that number is newer, the right of the status bar reads **Masterpiece %1 is out** (with the number) for 30 seconds, with **Download**, which opens the release page, **Never check again** and a close button. Nothing takes the focus or waits for an answer. **Help > Check for updates...** asks at once, and the status line says **Masterpiece %1 is the latest version.** or shows the notice. The request carries nothing about the player or the organs; like any request for a web page, it reaches GitHub with the computer's IP address. Masterpiece keeps only the time of the last check (`updatecheckedat`). A check that gets no answer within 5 seconds says nothing and is tried again the next day. The plugins never check on their own, and neither does a scripted run (`--play-midi`, `--gui-only`, `--draw-only`, or the environment variable `MASTERPIECE_UPDATE_CHECK=0`). `MASTERPIECE_UPDATE_URL` reads another address, for a test server.
- **Turning it off.** **Check for updates daily** on the **Diagnostics** tab of the settings window, or **Never check again** in the notice (`updatecheck 0` in `settings.mpglobal`).
- **On Linux** the release is read with the system's `curl` command; without one, the check does nothing. The build switches off JUCE's web browser and `curl` features.
- **On Android** the app asks for the internet permission for this check, besides Bluetooth (to find Bluetooth MIDI devices), location up to Android 11 (a platform requirement for Bluetooth scanning, never read) and storage up to Android 12 (to open organ files).
- **The Flatpak bundle** has network access for this check.
- There is no account, no analytics and no crash reporting.
- The log records what the program did, such as the organ that loaded and the devices found. It leaves the computer only when the player attaches it to a report. On a phone, **Send the report and the log** opens the system's share sheet, and the player chooses the destination.
- The LV2 identifier `https://masterpiece.audio/plugins/masterpiece` is a name that hosts compare. No program opens it.

The privacy policy is at [masterpieceorgan.com/privacy.html](https://masterpieceorgan.com/privacy.html).

## What is safe to delete

| Item | Effect of deleting it |
|---|---|
| `masterpiece.log`, `masterpiece.previous.log` | None. |
| `cache/` files | The next load rebuilds the cache. |
| `backups/` | The settings saved before imports and copies are gone. |
| `Standard noises/` | Regenerated when needed. |
| `editor/` | The organ editor reads the installed organs again. |
| `Packaged/<id>/` | Unpacked again at the next open; needs the original archives. |
| `Artwork/<id>/` | Unpacked again at the next load; needs the archives. |
| `Portable/` | An organ kept playable without its files needs a complete load again. |
| `window.txt`, `dialogs.txt` | Window and dialog sizes reset. |
| `audio.xml` | The audio device resets to the defaults. |
| `jack-connections.txt` | JACK connections must be made again. |
| `midi/<organ>.mpmidi`, `midi/console.mpmidi` | MIDI mappings must be made again. |
| `organs/<organ>.mporgan` | The organ's settings reset; its **Organ settings** open before its next first load. |
| `settings.mpglobal` | All program-wide settings, the outputs, favourites and libraries reset; the first-run wizard returns. |
| `consoles/` | The console profiles are lost for good. |
| `jOrgan/<name>-<hash>/` | Converted again at the next open of that jOrgan organ. |
| `combinations/*.mpcomb`, `split/*.mpsplit`, `split-keyboard.txt` | The stored pistons, splits and presets are lost for good. |
| `synth/*.mpsynth` | The synthetic stops of that organ are lost for good. |

Close Masterpiece before deleting files in the settings folder: the program rewrites several of them as it runs and at exit.
