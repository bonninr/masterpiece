# Organ files

The [organ editor](../guide/organ-editor.md) saves an organ as a GrandOrgue `.organ` file with sections of its own. This page lists those sections and their keys, and says how the loader applies them. The format is open for editing by hand.

## Two uses

- **A new organ** holds everything. Its keyboards, couplers, tremulants, windchests, enclosures and pistons are plain GrandOrgue sections. Its stops, its knobs and the pictures of its pages are in Masterpiece's sections.
- **A changed organ** names its base with `MasterpieceBase` and holds the changes alone. The base is any organ the program opens: a full or a compact Hauptwerk-format definition, or a GrandOrgue file.

A GrandOrgue file without any of these sections loads exactly as before. Keys and sections the program does not know stay in the file when it is saved, in their place.

## Conventions

- The file is UTF-8 with a byte order mark, one `key=value` a line. The names of sections and keys may be in capitals or small letters.
- A section is `[Masterpiece<Kind>NNN]`. `NNN` is its number, from 1 to 250000.
- `Base` is the number of the thing in the base organ that the section changes. A section without `Base` adds a thing.
- A reference is a number of the base organ, or `+N` for the added thing in the section with the number N.
- A key that is absent leaves the base organ's value as it is.
- A line break in a text is `\n`, and a backslash is `\\`.
- A value out of range is clamped. A value that makes no sense is left out, and the loading messages name its section and key.

## The organ

Keys in the section `[Organ]`, beside GrandOrgue's:

| Key | Holds |
|---|---|
| `MasterpieceFormat` | The version of the format: 1. |
| `MasterpieceOrganID` | The organ's own number. Settings, MIDI map and combinations are kept under it. |
| `MasterpieceBase`, `MasterpieceBaseName`, `MasterpieceBaseID` | The file, the name and the number of the base organ. When the file is gone, the program looks for the number among the installed organs. |
| `MasterpieceReverb` | The reverb time of the synthetic stops, 0.3 to 12 seconds. |
| `MasterpieceWidth` | Their stereo width, 0 to 1. |
| `MasterpieceNext` | The number the next new section gets. |

## The console

| Section | Keys |
|---|---|
| `MasterpiecePageNNN` | `Base`, `Name`, `Order` (its place among the tabs, from 1), `Width`, `Height`, `Hidden` |
| `MasterpieceImageNNN` | `Bitmap1`, `Bitmap2`... (one file for each frame, in the folder of the organ file), `Mask`, `MouseRectLeft`, `MouseRectTop`, `MouseRectWidth`, `MouseRectHeight` (the part a click counts on), and the keys that begin with `Library`, from which the editor draws the picture again with other letters |
| `MasterpieceElementNNN` | A picture on a page. `Base`, `Page`, `Image`, the place, `Layer` (0 is the furthest back), `Tiled`, `Hidden`, one of `Stop`, `Switch` and `Control` (what it works), `FrameOn`, `FrameOff` (the frames for on and off, from 1) |
| `MasterpieceLabelNNN` | A text. `Base`, `Page`, `DispLabelText`, the place, `DispLabelFontName`, `DispLabelFontSize` (pixels), `Bold`, `Italic`, `DispLabelColour` (`#RRGGBB`), `Across` (`Left`, `Right`, `Centre`), `Down` (`Top`, `Bottom`, `Middle`), `Element` (the picture it stands on and moves with), `Hidden` |
| `MasterpieceKeyboardNNN` | `Base`, `Page`, the place, `Hidden` |
| `MasterpieceSwitchNNN` | `Base`, `Name`: the name of a coupler, a tremulant or a piston |
| `MasterpieceControlNNN` | `Base`, `Name`: the name of an expression pedal |

The place is `PositionX`, `PositionY`, `Width` and `Height`, in pixels of the page. The same keys after `Layout1`, `Layout2` and `Layout3` are for the other layouts of the console, and `Layout1Image` gives an element another picture there.

## The stops

| Section | Keys |
|---|---|
| `MasterpieceDivisionNNN` | `Base`, `Name`, `Enclosure`, `Tremulant`: the enclosure and the tremulant for the stops added to a division that has none of its own |
| `MasterpieceSourceNNN` | Another organ that stops come from. `Name`, `OrganID`, `File` |
| `MasterpieceRankNNN` | An added rank; see below |
| `MasterpieceStopNNN` | `Base`, `Was` (the stop's name in the base organ, which finds it in another edition of the set), `Name`, `Division`, `Hidden` (takes the stop out of the organ), `DefaultToEngaged`, `NumberOfRanks`, and for each rank `RankNNN` (a reference), `RankNNNFirstKey`, `RankNNNKeys` (how many), `RankNNNShift` (semitones) |

A stop has up to 64 ranks. With `NumberOfRanks` its ranks replace those of the base organ.

A rank is a copy of a rank of this organ, a rank of another organ, or a synthetic one:

| Key | Holds |
|---|---|
| `Name` | Its name. |
| `Source` | The number of the `MasterpieceSource` section it comes from. Absent for a rank of this organ. |
| `Rank`, `RankName` | Its number in that organ, and its name there. |
| `Gain` | Its level in dB, -120 to 40. |
| `PitchTuning` | Its tuning in cents. |
| `ReleaseDecay` | How much faster than recorded its releases die away, 0 to 240 dB a second. |
| `LayersLeftOut` | The layers of its pipes that are left out, such as a take recorded with the tremulant on, separated by commas. |
| `StopType` | The kind of synthetic pipe. With it, every other key of the section belongs to the recipe of the pipes: `Footage`, `Breaks`, `Style`, `LevelDb`, `TiltDb`, `EvenDb`, `Harmonics`, `CelesteCents`, `Attack`, `ChiffDb`, `WindDb`, `Release`, `Reverb` (percent). |

The recipe works in GrandOrgue's own rank sections too: a `[RankNNN]` with `StopType` and without pipes is a synthetic rank.

## An example

A flute of another organ on the base organ's second manual, and a synthetic 32' in the pedal:

```ini
[Organ]
ChurchName=Village church, larger
MasterpieceFormat=1
MasterpieceOrganID=1402811763
MasterpieceBase=D:/Organs/Village/Village.organ
MasterpieceBaseName=Village church

[MasterpieceSource001]
Name=Town hall
OrganID=2217
File=D:/Organs/TownHall/OrganDefinitions/TownHall.Organ_Hauptwerk_xml

[MasterpieceRank002]
Name=Flauto 4
Source=1
Rank=14
RankName=Flauto 4

[MasterpieceStop003]
Name=Flauto 4
Division=3
NumberOfRanks=1
Rank001=+2

[MasterpieceRank004]
Name=Untersatz 32
StopType=Subbass
Footage=32
Reverb=35

[MasterpieceStop005]
Name=Untersatz 32
Division=1
NumberOfRanks=1
Rank001=+4
```

## How it loads

`OrganEdits` (`src/mp_core`) reads the sections and writes them. `OdfLoader` loads the base organ first. `applyEdits` then changes the `OrganModel`: it opens every source organ, copies its ranks with their samples and release data, and builds the stops, the knobs, the texts and the pages. Everything after the loader sees an ordinary organ. Added things have numbers from `0x24000000` on, clear of every number a definition can hold. An organ without these sections takes none of this path.

A changed organ cannot be the base of another. Its stops can be taken like those of any other organ.

## In GrandOrgue

GrandOrgue reads past the keys it does not know and lists them in its log as unused. A new organ is a valid file for it, with keyboards and pistons and without the stops and the knobs in Masterpiece's sections. <!-- CHECK: open a new organ in GrandOrgue --> A changed organ has no keyboards of its own in the file, so only Masterpiece opens it.
