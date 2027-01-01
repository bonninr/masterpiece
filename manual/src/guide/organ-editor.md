# Organ editor

The organ editor changes an organ inside Masterpiece: its console pages, its stops, and the pipes each stop sounds. Stops come from the organ itself, from the other installed organs, and from the [synthetic stops](synthetic-stops.md) of the program. The editor also makes a new organ, with a console of its own. The result is saved as an organ of its own beside the others, and the sample set stays as it was installed.

![Edit mode with a knob on the move](../images/organ-editor.jpg)

The editor is part of the standalone program on Windows, macOS and Linux. The plugins and the apps for phones and tablets open the organs it makes.

## Edit mode

**Organ > Edit organ** turns edit mode on and off. It needs an organ that shows its console. A blue frame surrounds the page, and a pane with the fields of the selected thing stands on the right. The keyboards, the top bar and the tabs of the pages work as usual.

| Button | What it does | Key |
|---|---|---|
| **Undo**, **Redo** | Steps back and forward through the changes. Undo goes back past a save. | `Ctrl+Z`, `Ctrl+Y` |
| **Save** | Saves the organ. See [Saving](#saving). | `Ctrl+S` |
| **Done** | Leaves edit mode. With changes that are not saved it offers **Save**, **Discard** and **Cancel**. | |
| **Add** | Adds an organ stop, a panel, a text, a picture or a page. | |
| **Play organ** | Gives the mouse back to the console, to draw stops and press keys. The frame is green while it is on. | |

On macOS the keys are `Cmd` in place of `Ctrl`.

### Selecting and moving

| Action | Result |
|---|---|
| Click | Selects one thing. The name on a knob belongs to the knob. |
| `Shift` or `Ctrl` with a click | Adds a thing to the selection, or takes it out. |
| Drag over an empty place | Selects everything the box touches. |
| Drag a thing | Moves the whole selection. The sides and the middle of near things hold it, with a line that shows the match. |
| `Shift` while dragging | Keeps to one direction. |
| `Ctrl` while dragging | Moves freely, past the lines. |
| `Alt` while dragging | Leaves the things in place and moves a copy. |
| Drag a handle | Changes the size. A corner keeps the proportions. |
| Arrow keys | Move by 1 pixel, with `Shift` by 10. |
| Double click | Opens the name or the text for typing. On the background it selects the background. |
| Right click | Opens a menu with the same actions, and with **Second knob**, **To page** and **Align**. |
| `Delete` | Deletes the selection. A stop leaves the organ with the last of its knobs; a knob on another page keeps it. |
| `Ctrl+A`, `Ctrl+D` | Selects everything on the page; duplicates the selection. |

**Duplicate** on a stop makes a second stop with the same pipes, which can then go to another division or get other ranks. **Second knob** makes another knob for the same stop.

Many sample sets paint their knobs into the photo of the console. A knob moved away from such a place leaves the painted one behind. **Add > Picture** puts a piece of wood over it.

### Fields

With nothing selected the pane shows the page: its name, its place among the tabs, and the names of the organ and its divisions. The fields of a thing depend on its kind:

| Kind | Fields |
|---|---|
| Organ stop | **Name**, **Division**, **Key** with **Test note**, **Ranks** |
| Coupler, tremulant, piston, switch, expression pedal | **Name** |
| Text | **Text**, **Font**, **Size**, **Bold**, **Italic**, **Colour**, **Align** |
| Every picture | **Picture** |
| All of them | **Position**, **Width**, **Height**, **Page**, **Duplicate**, **Delete**, **To front**, **To back** |
| Several stops | **Division**, **Key** with **Test note**, and **Level**, which moves all their ranks by the same amount. **Sound** opens the voicing of their synthetic ranks. |
| Several things | The pictures they share, and buttons that align them and space them evenly |

A stop moved to another **Division** plays from the keyboard of that division and takes its swell box, its wind and its tremulant.

### Pictures

**Picture** opens the pictures a thing can have. **This organ** lists the ones the open organ has for that kind of thing. **Library** lists the ones of the program: knobs, tabs and pistons with letters, an expression pedal, eight woods, and plain pieces such as a panel, a desk and a name plate. **Colour** and **Letters** change a picture of the library. The letters follow the name of the stop until other letters are typed.

Pictures of other sample sets stay with their sets. A stop from another organ brings its sound and gets a knob of this organ or of the library.

## Stops

**Add > Organ stop** opens a list with every stop there is to take:

- **This organ**: the stops of the open organ.
- **Synthetic**: the finished stops of thirteen organs and of a few small panels. They have no samples and need next to no memory.
- **Installed**: the stops of every other installed organ. The program reads each organ once and remembers its list. An organ that cannot be used stays among the organs to choose from, and choosing it shows the reason: its samples are missing or encrypted, or its definition has a fault.

**Search** looks in the names of the stops, the divisions and the organs. The family, the footage and the organ narrow the list down. Several stops can be chosen at once. **Division** says where they go. Each new stop gets a knob like the others on the page, or an ivory one of the library.

**Choose stop**, on a stop that is there already, replaces its name and its pipes and keeps its knob. This is the way to fill the sample knobs of a new organ.

### Ranks

A stop sounds one rank or several. Each can be recorded or synthetic, in any mixture. **Add rank** adds one.

| Name | What it does | Default | Range |
|---|---|---|---|
| **Sound** | The kind of pipes and their voicing, for a synthetic rank. The fields are those of the [sound editor](synthetic-stops.md#sound-editor), and **Reverb** sets how much of the sound comes from the church. | | |
| **Level** | The level of the rank. | 0 dB | -40 to +20 dB |
| **Release** | How long the reverb lasts after the key is released. A recording can end sooner than it was made; it cannot ring longer. Present for a rank with at least 0.6 seconds of reverb. | As recorded | 0.3 s to the recorded length |
| **Keys** | The lowest and the highest key that play the rank. Takes a note name such as `C4`, or a MIDI number. | The whole keyboard | |
| **Shift** | Semitones from the key to the pipe. 12 sounds one octave higher. | 0 | -60 to 60 |
| **Tuning** | The tuning of the rank in cents. | 0 | -1200 to 1200 |

Level, release, tuning and sound are heard at once, on the keys held too. New ranks with samples need **Save**, which loads the organ again.

### Test note

**Test note** sounds the selected stops alone, whatever is drawn, while their fields change. It sounds on the key in **Key**, or on the nearest key that has a pipe. A key pressed on any keyboard takes over, and the same key pressed again stops the note.

The note follows the selection, so a click on another knob lets that stop be heard. It ends with a second press on **Test note**, with **Play organ**, with **Save** when the organ loads again, and with **Done**.

### Sound

**Sound**, on a synthetic rank or on a selection with such ranks, opens the voicing: the kind of pipe, its footage, its harmonics, its speech and its release. The picture at the top shows the harmonics of the pipe on the key in **Key**. With several ranks a change goes to all of them, and **Rank** picks a single one. Where the ranks differ, a list stays empty and a slider shows the value of the first. **Back** returns to the fields of the stop.

### A stop beside others

A stop from another organ is made to fit, without a setting:

- **Tuning**: it takes the pitch and the temperament of this organ. An organ with a scale of its own keeps that scale, and the new pipes follow it.
- **Level and release**: after the load that brings it, the program hears the new pipes and those of the division in the samples. It gives the new ones the same loudness, and shortens their release when they come from a larger church. **Match** does this again for the selected stops.
- **Keys**: a rank with fewer pipes than the keyboard is carried up to one octave past its ends.
- **Tremulant and swell box**: those of the division.

The stops of one organ keep their balance among each other.

### Panels

**Add > Panel** adds a console page with the stops of one division, ready to play. There are 58, from a small pedal to the Récit of a French Symphonic organ. **Empty panel** makes a page for stops of your own choice. A panel can hold recorded and synthetic stops side by side.

## New organs

**Organ > New organ...** makes an organ from a template and opens it in edit mode.

| Name | What it does | Default | Options |
|---|---|---|---|
| **Name** | The name of the organ. | New organ | |
| **Stops** | **Sample knobs** makes knobs without pipes, to be filled with **Choose stop**. The other entries make a complete synthetic organ of that kind. | Sample knobs | Thirteen kinds of organ |
| **Manuals** | The number of manuals. A kind of organ sets it to its own. | 2 | 1 to 5 |
| **Keys** | The keys of each manual, from C2. | 61 | 61, 58, 56, 54 |
| **Pedal** | The keys of the pedal. | 32 | 32, 30, 27, None |

![A new organ with the sound of one stop open](../images/organ-editor-new.jpg)

The console is one page: the knobs of each division, the couplers, a tremulant for each manual, ten general pistons with **Set** and **Cancel**, and an expression pedal for the highest of two or more manuals. Its keyboards, panels and plates are separate pieces and can be moved like everything else.

## Saving

The first **Save** of an installed organ asks for a name and makes a new organ. It opens from the list of organs like the others, and it starts with the settings, the MIDI map and the combinations of the organ it was made from. Every later **Save** writes the same organ again.

The organ is a folder in the [organs folder](opening.md#installing-an-organ-package), `GrandOrgue/<name>/`, with the file `<name>.organ` and the pictures of the library it uses. The file of a changed organ names the installed organ and holds the changes alone, so it is small and contains no sample and no picture of the set.

A changed organ needs the installed organ it was made from; without it a message names that organ. When an organ it takes stops from is missing, the rest plays. Those stops stay on the console, sound nothing, and the loading messages name the organ.

To remove such an organ, delete its folder.

[Organ files](../dev/organ-files.md) describes the format.
