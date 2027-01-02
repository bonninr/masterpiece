# Playing

This page covers what a player does at the console: drawing stops, couplers
and tremulants, the organ's own pistons, the player's own combinations and
sequencer, the crescendo and the swell boxes, the transposer, temperament and
pitch, the metronome, the recorder, the score panel, and what Masterpiece
remembers between sessions. Each section says how the feature is reached. The window itself is
described on [A tour of the window](window.md).

## Drawing stops, couplers and tremulants

A stop, coupler or tremulant is drawn from any of these:

- its drawstop on the console, or its rectangle in a panel or tile in the stop
  list (see [A tour of the window](window.md));
- a MIDI message mapped to it, or a computer key assigned to it in its MIDI
  window (see [MIDI and consoles](midi.md));
- a piston, a general, a divisional, the crescendo or the sequencer.

Drawing goes through the organ's own wiring: the click moves the knob a player
would move, and the stops, couplers and noises that the wiring joins to the knob
follow it. A drawstop latches when clicked, whatever the definition marks it:
one click draws it and the next pushes it in. This holds for a clickable switch
wired to its stop through plain follow linkages; the engine's own nodes,
registration aids that reach several stops, reversible pistons and switches no
player can reach keep the setting the definition gives them.

Some organs group switches so that one of them is on at a time, such as a
matrix of three swell settings. Drawing one releases the others of its group;
pushing one in draws none of the others.

A press dragged across the stops of the console, of a panel or of the stop
list moves each stop the pointer passes over the way the first one moved: a
drag that started by drawing a stop draws the others, and one that started by
pushing a stop in pushes the others in. Each stop is set once, as the pointer
enters it.

A key that is down answers to the registration as it changes. Drawing a stop
while a key is held makes that rank speak, and pushing it in silences it. A
coupler drawn or pushed in while keys are held reaches, or stops reaching, the
divisions it couples at once. A coupler reaches every division the coupled keyboard's keys play through the wiring: a tirasse to a manual whose keys also open a division of reeds, behind an appel d'anches, plays those reeds too while the appel is drawn. A tremulant switch that swaps a stop's rank for
its alternate recording sounds the held notes again on the other rank. With
**Stop changes leave the notes already held alone** ticked in
**Settings > MIDI > Keyboards...**, held notes keep what they started with and only the
keys pressed afterwards play the new registration. Off by default.

**Sustain pedal: controller 64 holds the notes let go**, on the same tab, keeps
released keys sounding while a sustain pedal is down, for directing a choir from
the bench. Off by default. See [MIDI and consoles](midi.md#echo-playing-and-learn-options).

A tremulant shakes the pipes only when the engine runs its detailed path. The
**Tremulants** box in **Settings > Sample loading...** is on by
default. **Standard** and **Advanced** show it. The **Bypass all effects** box
on the same tab bypasses tremulants together with the wind model, enclosure
shading and voicing. **Advanced** shows it.

A stop that was left out of the load, and a locked stop of a demo set, are
described under [Stops that make no sound](window.md#stops-that-make-no-sound).

### Extra couplers

![The Couplers window](../images/window-couplers.png)

**Window > Couplers** opens the Couplers window: the organ's own couplers, by
division, and two boxes for couplers of the program's own.

**Extra couplers** adds couplers between the divisions a player can play, at
16', 8' and 4', on any organ: a key on the destination's keyboard sounds the
source division at the key's note an octave down, at the same note, or an
octave up. They do not chain, as a console's couplers do not. Turning them on
or off saves the setting for the organ and loads the organ again with it. It is
the same setting as the **Extra couplers** box in
**Organ > Loading > Load...**. Off by default; while it is off, nothing is added.

**Bass and melody couplers** adds those alone: the lowest key held on a manual
plays the pedal, and the highest key held plays another manual. They are part
of the extra couplers, so the box is ticked and greyed while those are on.
**Bass up to** limits the bass coupler to the keys up to the one chosen, from
C2 to C5, so a melody played above it has no pedal; **Whole keyboard** is the
default. Turning them on or off loads the organ again.

The program's couplers are drawn in a section of their own, **Extra couplers**
or **Bass and melody couplers**, in a generated panel, the stop list and the
Couplers window. The player's generals store them and the general cancel pushes
them in; the organ's own generals and cancels hold them too. An organ that draws
no couplers of its own shows **This organ draws no couplers of its own. The
extra couplers add them.** The keys are `programcouplers`, `basscouplers` and
`bassrange` in the organ's settings file.

### Drawing every stop

The program has no button that draws every stop. The command line draws them for
a scripted take: `--draw-stops all`, described on
[Command line](command-line.md). The opposite is the general cancel, which
pushes in every stop, coupler and tremulant of the registration (see
[Generals and cancels](#generals-and-cancels)).

### Panic

**Panic** in the top bar releases every key on every channel, as a console's
cancel does. An organ pipe has no decay, so a note left down by a lost MIDI
note-off, or by a coupler changed in mid-chord, sounds until something releases
it. Panic then closes and opens again every ticked MIDI input, so a keyboard
that stopped sending plays again without a restart; this part is in the
standalone program. **Organ > All notes off** releases every key in the same
way and leaves the inputs open as they are.

A right-click on **Panic** opens its MIDI menu: the mapping in force, **Learn**,
**MIDI window...** and **Clear mapping**. After **Learn**, the next piston or key
pressed on the console becomes Panic. With the **Touch screen** setting on, a
finger held still on the button opens the same menu.

## The organ's own pistons

An organ declares the pistons its builder put on the console, and the console
draws the ones the set draws. They work as follows.

- A piston fires on the press and lets itself out again, as a button does.
- Which combination a piston fires is declared by the organ, either directly or
  by a type code (101 for General 01, 100 for General cancel).
- The organ's setter is the switch with assignment code 12. While it is engaged,
  a press on any piston stores what is drawn into that piston, and recalls
  nothing. The setter of the organ and the **Set** button of the
  Combinations window follow each other: pressing either lights both.
- A capture reads the state that results from the wiring, which is what is seen
  and heard. A stop pulled by a coupler or by another piston is stored as drawn.
- A combination the organ marks as fixed does not capture. A cancel disengages
  and never engages; a combination marked so engages and never disengages.
- Stored combinations belong to the player. They are kept in the combination
  file described under [Combination sets](#combination-sets), and never in the
  sample set. A combination that was never captured recalls what the organ
  declares for it.
- A drawn **Set**, **GC** and cancels that are wired to the organ's real switches
  work from the drawn picture.
- The General cancel of GrandOrgue organs is the player's own general cancel.
- Option **General Cancel also puts the keyboards back on their own manuals**
  (**Settings > MIDI > Keyboards...**, off by default): the cancel then also returns every
  keyboard moved by a manual button to the manual it started on.
- **Set turns off after storing** (see [The Combinations window](#the-combinations-window))
  applies to the organ's own pistons too, pressed on the console, in a panel or
  over MIDI.

## The player's own combinations

Every organ has generals, divisionals, cancels and a sequencer of the player's
own, whatever its file declares. They are the same on every organ, answer the
same setter as the organ's pistons, and are saved per organ in the player's data.

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/mvzIxxqv4x4?rel=0" title="Tutorial 6: Combinations and crescendo" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

![The Combinations window](../images/combinations.png)

### What a registration holds

A registration holds the drawn state of stops, couplers and tremulants, and of
the knobs that choose a stop's pitch or ranks, such as a **16** beside a
Clarinet that plays at 8′ or 16′. A knob counts as one when up to three stops
play by it, some with it on and others with it off, or when the organ's own
generals store it. A combination or a score mark stored before 0.12 has that knob
off; store it again to keep it on. The blower, noises, action sounds and page switches are left out
of it, so a general cancel never stops the blower. A stop whose name contains
`noise` or `blower`, a stop in a division with `noise` in its name, a stop that
sounds only noise ranks and a stop worked from a switch named `blower` are left
out. A coupler whose knob also sounds an action noise stays a coupler and is
stored; a blower or a motor stays out.

On an organ with a drawn console, the registration holds what has a drawstop on
the console. An organ that draws no console offers every stop, coupler and
tremulant. Unison offs (a knob that gates at least half of a division's key
inputs), octave couplers and the [extra couplers](#extra-couplers) are stored
with the rest.

A **divisional** covers one division: its stops, the couplers that feed it
(counted to the division of the keyboard they are played from), and the
tremulant that shakes it. A coupler or tremulant whose division the file does
not make clear belongs to the generals only. The Combinations window lists the
divisions that hold at least one element, the pedal first and then by manual
number.

### The Combinations window

**Organ > Combinations** shows or hides the window; the item is ticked while it
is shown. It is a window of its own, resizable in height, with a close button
that hides it. The first time an organ opens, the window is closed; after that
it opens as the player left it, at the position and size saved with the organ.
On the first showing it sits at the bottom right of the main window.

The boxes along the top are read from the program each time the window is
shown, so they match the settings in force.

| Control | What it does |
|---|---|
| View box | **Combinations and sequencer**, **Combinations only** or **Sequencer only**: which parts the window shows. Kept for every organ (`combinationsview`). |
| **Pistons stay lit until another is pressed** | A piston stays lit until another piston or a cancel is pressed, whatever stops and couplers are moved by hand meanwhile. Off, any hand-drawn change unlights every piston. Off by default; kept for every organ (`pistonsstaylit`). |
| **Empty combinations clear the stops** | A general, divisional or sequencer step with nothing stored cancels what it could set: a general and a step the whole organ, a divisional its own division. Off, the stops stay as they are. Off by default; kept for every organ (`emptycombinationsclear`). |
| **Always on top** | Keeps the window above every other program's windows. Off, the window stays above the console while Masterpiece is in front. Off by default; kept for every organ. On Linux the stacking is fixed when the window opens. |
| **Set turns off after storing** | After a piston has stored a combination, **Set** turns off, so the next press recalls it: the pistons of this window, the organ's own pistons on the console and in panels, and pistons pressed over MIDI. A sequencer step that stores a frame lets **Set** go as well. Off by default; kept for every organ. |
| **Pistons leave the bass coupler** | The generals, divisionals and sequencer steps neither store nor recall the organ's bass and melody couplers, which stay as the player set them, as on consoles where they belong to the hands. The cancels still push them in. Off by default; kept for every organ. |
| **Set** | A toggle. While on, a piston stores what is drawn and recalls nothing. It is lit red while capture is on. |
| **GC** | The general cancel: pushes in every stop, coupler and tremulant of the registration, and the switches the organ's own cancels hold that no player control reaches. |
| **--**, **\|<**, **-10**, **<**, readout, **>**, **+10**, **>\|** | The sequencer: no frame, first frame, ten frames back, previous, the frame readout, next, ten frames on, last frame that holds anything. |
| **Again** | Recalls the current frame: its registration comes back after a change by hand. Disabled while no frame is current. A right-click maps it to a console button. |
| **Insert**, **Delete** | **Insert** copies the current frame into a new one after it, and the frames after it move up one. **Delete** takes the current frame out, and the frames after it move down one. |
| Digits **0** to **9** | Go to the frame, among the ten the current frame belongs to, whose number ends in that digit: from frame 012, **5** goes to frame 015. |
| **Frames** with **-** and **+** | Buttons **00** to **99**, ten to a row. Each goes to the frame, among the hundred the current frame belongs to, whose number ends in those two figures: from frame 212, **37** goes to frame 237. **-** and **+** show ten fewer or ten more (**Show ten frames fewer**, **Show ten frames more**). Shown with the sequencer, hidden while it walks levels. |
| **-100**, **+100** | A hundred frames back and a hundred frames on, beside the **Frames** heading. |
| Sequencer box | **Sequencer**: frames 000 to 998. **Levels from 1** or **Levels from 0**: the stepper walks levels of generals. See [Levels of generals](#levels-of-generals). Hidden in the **Simple** display mode, which always shows levels. |
| **Generals** with **-** and **+** | One button per general, 10 to a row. **-** and **+** show one fewer or one more up to 10 generals, then ten fewer or ten more. Hidden in the **Simple** display mode. |
| **Ready-made...** | Fills the generals not yet set with PP, P, MF, F, Plein jeu and Tutti, built from the organ's stop names, each named. After the question **Ready-made registrations**, **Fill** stores them; generals already set stay as they are. |
| **Divisionals** with **-** and **+** | One row per division, with one button per divisional and a **0** at the end of the row that cancels the division. **-** and **+** show one fewer or one more on every division. |
| **Reversibles** with **-** and **+** | The player's reversible pistons, numbered from 1, ten to a row. **-** and **+** show ten fewer or ten more (**Show ten reversibles fewer**, **Show ten reversibles more**). See [Reversibles](#reversibles). Hidden in the **Simple** display mode. |
| **Scoped pistons** with **-** and **+**, **Show scope**, **Set scope** | Pistons that move only the controls you choose, numbered from 1, ten to a row. See [Scoped pistons](#scoped-pistons). Hidden in the **Simple** display mode. |
| **Pedal with** *manual* | The Pedal combinations coupler, the French *combinaison* coupler. While it is lit, each divisional of the manual it names also recalls the Pedal divisional of the same number, **Set** stores both, and the manual's **0** cancels the Pedal too. The manual is the division named as the Great (Great, Grand Orgue, Hauptwerk, Hoofdwerk, Huvudverk, Hovedværk, Grand'Organo, Gran Órgano, G.O.), wherever it sits among the manuals, and the first manual on an organ with none of these. Shown when the organ has a Pedal and such a manual with divisionals. Off by default; kept for every organ in the global settings file (`pedalcombinationscoupled 1`). A right-click maps it to a console button, held or toggling, like **Set**; the control API sets it too. |
| **Crescendo** with **<**, the step, **>**, **Clear step**, **Ready-made...** | The player's crescendo, on an organ with no crescendo of its own. See [The player's crescendo](#the-players-crescendo). |
| **Set in use**, **Save as...**, **Delete** | The combination sets. See [Combination sets](#combination-sets). |

| Quantity | Default | Range |
|---|---|---|
| Generals | 10 | 1 to 10 in steps of 1, then up to 100 in steps of 10 |
| Divisionals per division | 5 | 1 to 20 |
| Reversibles | 0 | 0 to 100 in steps of 10 |
| Scoped pistons | 0 | 0 to 100 in steps of 10 |
| Frames of the sequencer | none stored | 000 to 998 |
| Numbered frame buttons | 0 | 0 to 100 in steps of 10; the same on every organ, kept in `settings.mpglobal` as `framebuttons` |

The headings **Generals**, **Divisionals** and **Reversibles** fold their
section on a click (**Click to fold or open**); an arrow before the heading
shows whether it is open (▾) or folded (▸). The folding is kept for every organ
in `settings.mpglobal` (`combinationsfolded`).

The counts are saved with the combination set. **Settings > MIDI > Combination
buttons** has the same **-** and **+**, also before you load the first organ.
**Same combination buttons on
every organ** (**Settings > MIDI > Combination buttons...**, off by default) keeps the numbers of
generals, divisionals and reversibles the same on every organ, so a console's
pistons are set up once; a change on one organ is every organ's. It is kept in
`settings.mpglobal` as `sharedpistoncounts`. A piston button is dim when it
was never set, lighter when it holds a registration, and amber when it is the one
whose registration is drawn now. Any hand-drawn change unlights every piston,
unless **Pistons stay lit until another is pressed** is ticked. A named piston
shows its name in place of its number. Recalling a general replaces every lit piston; recalling a divisional lights it
and unlights only the general.

### Capture

There are two ways to store a registration.

1. Turn **Set** on, then press the piston. Pressing a piston while **Set** is on
   stores what is drawn into it. **Set** stays on until it is turned off again,
   or turns off after the store when **Set turns off after storing** is ticked.
2. Press the piston, draw the stops, then press **Set** in the top bar. **Set**
   in the top bar is momentary. It stores what is drawn into the piston or the
   step chosen last, which is the last general, divisional or frame pressed or
   reached, and the status line reads **Stored in \<name\>**. With nothing chosen
   it reads **Choose a piston or a step first; then Set stores what is drawn into
   it**. When capture is on from the console or the Combinations window, **Set**
   lights, and a press on it lets capture go (**Set is off: pistons recall
   again**).

Names of targets read `General 3`, `Pedal divisional 2` (the division's name) and
`Step 12`. A step counts from 1, so frame 011 is `Step 12`.

### Recall

Pressing a general sets every element of the registration to its stored state.
Pressing a divisional sets the elements of its division. A registration stored
with nothing drawn recalls as a cancel. A piston or sequencer step that was never
set leaves the stops as they are and lights for a quarter of a second; pressing
it also chooses it as the target for **Set**. With **Empty combinations clear the
stops** (in the combinations window, off by default), it cancels what it could
set: a general and a step the whole organ, a divisional its own division.

### Generals and cancels

**GC** pushes in every element of the registration. It also lets go of the
switches the organ's own cancels hold when no player control reaches them, such
as a stop a divisional of the organ draws behind the console. Each division's
**0** pushes in the elements of that division. A cancel leaves the blower,
noises and page switches alone.

### Keep on {#keep-on}

A Barker machine, a ventil or a coupler can stay on while the registration
changes. Right-click the control and tick **Keep on**. The control's MIDI window
has the same box.

- The control is on after every load of the organ.
- No piston, cancel, sequencer step, crescendo step or score mark moves it. This
  holds for the program's own and for the organ's.
- A click, a key or a MIDI message still moves it. The pistons then leave it where
  the player put it.
- A piston stores where the control stands and recalls that once the tick is gone.
- The copies of the control on other pages of the console stay on with it.

Every control that stays where it is put has the item, such as a stop, a coupler,
a tremulant or the blower. A piston has none. The choice belongs to the
organ (`keepon` lines in its settings file).

### Reversibles

A reversible piston of the player's own works one group of stops, couplers and
tremulants: the first press draws them, the next press pushes them in again.
The organ has none until the player asks for them with **+** on the
**Reversibles** row of the Combinations window, ten at a time, up to 100.

- **Storing**: with **Set** on, a press on a reversible stores what is drawn as
  its group (its scope).
- **First press**: when part of the group is in, the press draws that part and
  remembers what it drew.
- **Next press**: when the whole group is drawn, the press pushes in what the
  reversible drew itself and leaves the stops the player drew by hand.
- A group of one element is a plain on and off.
- Nothing outside the group moves.
- The piston is lit while the whole group is drawn.
- The right-click menu has **Empty**, which clears the group, and the MIDI
  learn items of every piston.

The count and the groups are saved with the combination set
(`player reversiblecount` and `player reversible` lines).

### Scoped pistons

A scoped piston moves the stops, couplers and tremulants you choose for it and
leaves every other one as it is, as an *Appel Anches* does. The organ has none
until you ask for them with **+** on the **Scoped pistons** row of the
Combinations window or on **Settings > MIDI > Combination buttons**, ten at a
time, up to 100.

1. Draw every control the piston may move. Press **Set scope**, then the piston.
2. Draw the ones you want on. Press **Set**, then the piston.

A press then puts the controls of the scope as you stored them.

- **Show scope**: while it is lit, a press draws the piston's scope and puts
  every other control off. Your registration comes back when you turn it off.
- **Name...** on the right-click menu gives the piston a name. A double-click
  beside a row of ten writes a label for the row.
- **Empty** on the same menu clears the scope and what the piston holds.

The combination set keeps the count, the scopes and the registrations
(`player scopedcount`, `player scope` and `player scoped` lines).

### The sequencer and its frames

The sequencer holds 999 frames, numbered 000 to 998, each a registration of the
whole console. It is walked with two pistons, previous and next, and is meant
for the pistons of a piece: one press, no looking.

- The frame readout in the top bar shows the current frame alone, **003**,
  large in pale orange, and **---** before the first frame. The one in the
  Combinations window reads **Frame 003 of 012**: the second number is the last
  frame that holds anything. A frame that holds nothing reads **Frame 013,
  empty**. With no frame current it reads **No frames** when none is stored, and
  **- of 012** otherwise.
- Every frame is there, set or not. Stepping forward stops at frame 998, and
  stepping back stops at frame 000. It never wraps. The first step forward with
  no frame current goes to frame 000.
- A frame that holds nothing leaves the stops as they are. With **Empty
  combinations clear the stops** on, it cancels them.
- With **Set** on, stepping captures what is drawn into the frame it lands on.
  Keep **Set** on, walk forwards and set each frame as you go: that is how a
  sequence for a piece is built.
- **--** goes back before frame 000 and leaves the stops as they are. **>** then
  recalls frame 000.
- **\|<** goes to frame 000, **>\|** to the last frame that holds anything.
  Pressed there again, they recall it again.
  **-10** and **+10** move by ten frames and stop at frames 000 and 998.
- The digits **0** to **9** pick among the ten frames the current one belongs
  to, by the last figure of the number: from frame 012, **5** goes to frame 015
  and **0** to frame 010. With **Set** on, the digit goes to its frame and stores
  what is drawn into it, the digit of the current frame included.
- A click on the readout, in either place, asks for a frame number of up to 3
  digits (**Go to a frame**, **A frame number, 000 to 998:**).
- A program change can choose the frame: see
  [Frame numbers from an app](midi.md#frame-numbers-from-an-app).
- **Insert** copies the current frame into a new one just after it, and the
  frames after it move up one; the current frame stays where it is. It does
  nothing with no frame current, at frame 998, or when frame 998 holds a
  registration. **Delete** takes the current frame out and the frames after it
  move down one.
- A sequence is edited by stepping to a frame, pressing **Insert**, then
  stepping on to the copy and setting it with **Set** and its digit.
- A frame recalled by the sequencer behaves exactly as the same registration
  pressed by hand.
- **Again** in the Combinations window recalls the current frame, so a
  registration changed by hand during a piece comes back with one press.
- The sequencer buttons in the top bar, **<** and **>**, step the same
  sequencer; **<** is disabled at frame 000 and with no frame current, and **>**
  is disabled at the last frame unless **Set** is on.

### Levels of generals

The stepper can walk levels of generals in place of frames, as on consoles with
a memory level per bank of pistons. The sequencer box in the Combinations window
chooses **Levels from 1** or **Levels from 0**; the
**Simple** display mode always uses levels, numbered from 1.

- A level holds a number of generals, set with **-** and **+** beside the box
  (**10 a level** by default, 1 to 10).
- **<** and **>** step through the generals (**The general before**, **The next
  general**); the numbered buttons pick a general of the level.
- The level buttons (**The level before**, **The next level**) choose a level.
  The stops stay as they are until a general is pressed, and the display shows a
  dash for the general. **>** then recalls the first general of the level.
- The main window shows two large numbers for level 2, general 3: the level
  in pale green and the general in pale orange.
- A level button chooses the level. The stops stay as they are until you press
  a general, and the displays show a dash in its place: **L2 -**. **>** recalls
  the first general of the level.
- Console displays read **L2 G3**. A divisional leaves the general shown.
  A two-line console display shows **L2** on its first line and **G3** on its
  second.
- The divisionals are the same at every level of generals.
- **Own level** on the Divisionals row gives the divisionals levels of their
  own, up to 40. Their **-** and **+** beside it move it, and the generals'
  level buttons leave it alone. Right-click **-** or **+** to map a console
  button to it. Each organ load starts at level 1, the set's own bank.
- Kept for every organ: `stepperlevels`, `levelsize`, `levelsfromzero` and
  `divisionallevels` in
  `settings.mpglobal`.

### Combination sets

A combination set is a whole registration book: a recital's, a service's. An
organ has the default set and any number of named sets. **Set** turns off when
the set in use changes.

| Control | What it does |
|---|---|
| **Set in use** | Chooses the set. The set being left is saved first. The default set is listed as **(default)**. The choice is kept for the organ. |
| **Save as...** | Asks for a name (**A name for this registration set:**), writes a copy of the live registrations under it and switches to it. Masterpiece asks first when a set has that name already. |
| **Delete** | Deletes the set in use, after a question, and returns to the default set. The default set cannot be deleted. |

A set holds the organ's own pistons that were captured, the player's generals,
divisionals, reversibles and frames, and the counts of generals,
divisionals and reversibles. A set that
defines fewer pistons than the last one leaves none of the last one behind.

The sets are files in the data folder, `combinations/<organ>.mpcomb` for the
default set and `combinations/<organ>.<name>.mpcomb` for a named set. The name
becomes part of the file name; the characters `/ \ : * ? " < > |` and control
characters become `_`, and trailing dots and spaces are dropped. The file holds
the organ's own pistons first, then the player's lines, each starting with
`player`. Elements are stored as `s<stop>` and `w<switch>`, so a file survives
an organ update that adds or reorders stops; an element the organ no longer has
is dropped when the file is read. To copy a set to another computer, copy the
file.

A capture is written within a quarter of a second, and at once when the
program closes. Switching a set writes the set being left.

### Mapping the pistons to a console

A right-click on **Set**, **GC**, a general, a divisional, a reversible, a
**0**, or any sequencer button opens a menu: the current mappings or **Not mapped**,
**Learn** (for **Set**, **Learn: while held** and **Learn: toggle**),
**MIDI window...** and **Clear mapping**. Press the control on the console after
**Learn**; a second right-click cancels. The mappings of the sequencer,
generals, setter and the page and tuning buttons are kept for every organ in
`midi/console.mpmidi`. See [MIDI and consoles](midi.md).

### Names for generals and divisionals

The right-click menu of a general or a divisional also has **Name...** and
**Empty**.

- **Name...**: a name shown on the piston in place of its number, such as
  Tutti, Plenum, Cornet or Plein jeu. The number stays in the tooltip,
  **General 3: Tutti**. An empty name shows the number again.
- **Empty**: the piston unused again, its registration and its name gone.
- Names are kept in the combination set with its registrations, so a set made
  for a piece keeps its own names. The control API gives a named general as
  `3 Tutti`.

## Crescendo and swell boxes

### Swell boxes

A swell box is an enclosure. Its shoe is a continuous control with values from
0 to 127. The shoe is worked in these ways:

- the organ's drawn shoe, dragged on the console;
- a fader of **View > Expression pedals**, one for each shoe (the item is
  listed when the organ has a shoe);
- a fader in the **Expression** section of a panel;
- a pedal or fader mapped to it (right-click the shoe, see
  [MIDI and consoles](midi.md)).

Every shoe starts open, at 127, when an organ loads, and is forgotten at the next load. The
effect of the box on the sound is the **Enclosures (swell shades)** box in
**Settings > Sample loading...**, shown in Advanced mode; it is on
by default, and the **Bypass all effects** box bypasses it.

When a pedal does not send the whole of 0 to 127, put the pedal in the closed
position, right-click the shoe and choose **Closed position: where the pedal is
now**; do the same for **Open position: where the pedal is now**. **Use the
pedal's whole travel** restores 0 to 127.

### Crescendo

A crescendo is one continuous control with a row for each step. Each row names
the switch that fires that step's registration. The same mechanism starts the
blower and fires enclosure noises, so a shoe that drives switches may do more
than one thing.

- Moving the control fires every threshold it sweeps past, in the order it
  passes them. A drag from nothing to full fires each step in turn and the top
  one lands last; a drag back fires them in reverse, so the registration that
  stays is the one that belongs to where the control stopped.
- The steps are alternatives. A new step disengages the previous one, so the
  shoe can fire it again.
- A step is a threshold crossing, which lets an organ give a switch hysteresis:
  a blower can start at 120 on the way up and stop at 126 on the way down.
- The crescendo is the organ's drawn control, or the **Crescendo** fader in a
  panel's **Expression** section, which is present when the organ has a staged
  control with at least 3 steps; the control with the most steps is taken. It is
  mapped to a pedal like a shoe.
- The control that a player moves can differ from the control that carries the
  steps; Masterpiece follows the organ's linkages up to the control that nothing
  feeds and moves that one.

The player's generals and the sequencer do not hold the crescendo.

### The player's crescendo

An organ with no crescendo of its own, as every GrandOrgue set, gets the
player's: a **Crescendo** fader in a panel's **Expression** section, mapped to a
pedal like a shoe, with 32 steps.

An organ with a crescendo of its own can have the player's too: tick **Player's
crescendo on every organ** in **Settings > MIDI > Pedals** and load the organ.
The panel then shows both faders, the player's as **Player's crescendo**, and
the console's crescendo pedal moves the player's.

![The Combinations window with its Crescendo row](../images/combinations.png)

- **What a step does:** it adds its stops to what the hands drew. Going back
  retires only what the crescendo added; a stop drawn by hand stays.
- **A step not set** adds what the nearest set step below it adds, so steps 1,
  8, 16, 24 and 32 are enough to start.
- **Setting a step:** move the pedal to the step, or use **<** and **>** on the
  **Crescendo** row of the Combinations window, draw the stops, and press
  **Set**. The row reads **Closed, N set** with the pedal closed, and the step
  otherwise, with **, empty** for a step not set. **Clear step** empties the
  step the pedal is on.
- **From the console:** a right-click on **<** or **>** maps it to a console
  button, which steps the crescendo a stage back or on.
- **Ready-made...** on that row fills all 32 steps from the organ's stop names,
  from PP to Tutti, a few stops a step, when no step is set yet.
- **Kept** with the combination set in use. A GrandOrgue settings file brings
  its crescendo's bank A; banks B to D are left out.
- **The console display** shows the step, as for an organ's own crescendo.
- The **Standard** and **Advanced** display modes show the row.

## Transposer, temperament and pitch

The tuning button in the top bar shows what is in force, for example `Equal  A
440.0  +2`: the temperament, the pitch of A in Hz, and the transposition when it
is not zero. A click opens the tuning panel next to the button.

![The tuning panel](../images/tuning-panel.jpg)

Each setting applies to notes played after it changes. A held note keeps the
pitch it started with. The three settings are saved with the organ.

### Temperament

The **Temperament** selector lists **Original temperament** (followed by the name of
that temperament, or `Equal` when the organ declares none), the 27
temperaments below by kind, the lists of cents saved, and a loaded Scala file as **Scala: \<name\>**. The offsets
are cents against equal temperament, for the pitch classes C to B; the offset
applies to the sounding pitch class, which is the key played plus the
transposition.

| Name | Definition |
|---|---|
| Equal | Every offset is zero. |
| Werckmeister III | Werckmeister, 1691. The fifths C-G, G-D, D-A and B-F# are each narrowed by a quarter Pythagorean comma. |
| Kirnberger III | Kirnberger, 1779. C-G, G-D, D-A and A-E are each narrowed by a quarter syntonic comma. |
| Vallotti | Vallotti, 1754. The six natural fifths F-C-G-D-A-E-B are each narrowed by a sixth of a Pythagorean comma; the other six stay pure. |
| Young II | Young, 1799, second temperament. Vallotti shifted by one fifth, so that C-G through B-F# carry the sixth-comma tempering. |
| Meantone 1/4 comma | Every fifth narrowed by a quarter syntonic comma: pure major thirds and the wolf on G#-Eb. |
| Pythagorean | Pure fifths throughout; the Pythagorean comma lies on G#-Eb. |
| Silbermann 1/6 comma | Every fifth narrowed by a sixth of a syntonic comma. |
| Meantone 1/5 comma | Every fifth narrowed by a fifth of a syntonic comma. |
| Werckmeister IV | Werckmeister, 1691. C-G, D-A, E-B, F#-C# and Bb-F are each narrowed by a third of a Pythagorean comma; G#-Eb and Eb-Bb are widened by as much. |
| Werckmeister V | Werckmeister, 1691. D-A, A-E, F#-C#, C#-G# and F-C are each narrowed by a quarter of a Pythagorean comma; G#-Eb is widened by as much. |
| Young I | Young, 1799, first temperament. C-G, G-D, D-A and A-E are each narrowed by three sixteenths of a syntonic comma; F#-C#-G#-Eb-Bb are pure and the other four fifths share the rest. |
| Schlick 1/5 comma | Schlick, 1511, read with C-G-D-A-E-B and F-C each narrowed by a fifth of a syntonic comma. G#-Eb and C#-G# are wide. |
| Schlick 1/6 comma | Schlick, 1511, read with the same fifths each narrowed by about a sixth of a syntonic comma. |
| Werckmeister Continuo 1/5 comma | Werckmeister, 1698, for continuo. The fifths C-G through F#-C# are each narrowed by about a fifth of a syntonic comma; G#-Eb-Bb-F are wide. |
| Werckmeister Continuo 1/6 comma | The same instructions, read with about a sixth of a syntonic comma and F-C narrowed as well. |
| Werckmeister Continuo 1/7 comma | The same instructions, read with about a seventh of a syntonic comma. |
| Rameau | Rameau, 1726. Bb-F-C-G-D-A-E-B are each narrowed by a quarter of a syntonic comma; G#-Eb and Eb-Bb are wide. |
| D'Alembert 1/5 comma | D'Alembert, 1752, the ordinary temperament. C-G-D-A-E are each narrowed by a quarter of a syntonic comma, and the third E-G# is a fifth of a comma wider than pure. |
| D'Alembert 1/3 comma | The same instructions, with the third E-G# a third of a comma wider than pure. |
| Rousseau | Rousseau, 1768. C-G-D-A-E-B are each narrowed by a quarter of a syntonic comma; G#-Eb-Bb-F are wide. |
| Cavallo 1 | Cavallo, 1788, the common tuning of London, first reading. F-C-G-D-A-E are each narrowed by about a sixth of a syntonic comma. |
| Cavallo 2 | The same tuning, second reading. Bb-F-C-G-D-A-E-B are each narrowed by about a sixth of a syntonic comma. |
| Neidhardt 1724 Village | Neidhardt, 1724, for a village; in 1732 for a small city. C-G-D-A-E are each narrowed by a sixth of a Pythagorean comma, and E-B-F#, G#-Eb-Bb by a twelfth. |
| Neidhardt 1724 Small City | Neidhardt, 1724, for a small city; in 1732 for a big city. C-G-D-A are each narrowed by a sixth of a Pythagorean comma, and six more fifths by a twelfth. |
| Neidhardt 1724 Big City | Neidhardt, 1724, for a big city. C-G-D-A are each narrowed by a sixth of a Pythagorean comma, and A-E, B-F#-C#-G#, Eb-Bb-F by a twelfth. |
| Neidhardt 1732 Village | Neidhardt, 1732, for a village. D-A-E are each narrowed by a quarter of a Pythagorean comma, G-D by a sixth, and C-G, B-F#, C#-G#, Bb-F by a twelfth. |

| Name | C | C# | D | D# | E | F | F# | G | G# | A | A# | B |
|---|---|---|---|---|---|---|---|---|---|---|---|---|
| Equal | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 | 0.000 |
| Werckmeister III | 0.000 | -9.775 | -7.820 | -5.865 | -9.775 | -1.955 | -11.730 | -3.910 | -7.820 | -11.730 | -3.910 | -7.820 |
| Kirnberger III | 0.000 | -9.775 | -6.843 | -5.865 | -13.686 | -1.955 | -9.776 | -3.422 | -7.820 | -10.265 | -3.910 | -11.731 |
| Vallotti | 0.000 | -5.865 | -3.910 | -1.955 | -7.820 | 1.955 | -7.820 | -1.955 | -3.910 | -5.865 | 0.000 | -9.775 |
| Young II | 0.000 | -9.775 | -3.910 | -5.865 | -7.820 | -1.955 | -11.730 | -1.955 | -7.820 | -5.865 | -3.910 | -9.775 |
| Meantone 1/4 comma | 0.000 | -23.951 | -6.843 | 10.265 | -13.686 | 3.422 | -20.529 | -3.422 | -27.373 | -10.265 | 6.843 | -17.108 |
| Pythagorean | 0.000 | 13.685 | 3.910 | -5.865 | 7.820 | -1.955 | 11.730 | 1.955 | 15.640 | 5.865 | -3.910 | 9.775 |
| Silbermann 1/6 comma | 0.000 | -11.406 | -3.259 | 4.888 | -6.518 | 1.629 | -9.776 | -1.629 | -13.035 | -4.888 | 3.259 | -8.147 |
| Meantone 1/5 comma | 0.000 | -16.424 | -4.693 | 7.039 | -9.385 | 2.346 | -14.078 | -2.346 | -18.770 | -7.039 | 4.693 | -11.731 |
| Werckmeister IV | 0.000 | -17.595 | -3.910 | -5.865 | -7.820 | -1.955 | -11.730 | -5.865 | -15.640 | -9.775 | 3.910 | -13.685 |
| Werckmeister V | 0.000 | -3.910 | 3.910 | 0.000 | -3.910 | 3.910 | 0.000 | 1.955 | -7.820 | 0.000 | 1.955 | -1.955 |
| Young I | 0.000 | -6.110 | -4.155 | -2.200 | -8.310 | -0.122 | -8.065 | -2.077 | -4.155 | -6.232 | -0.245 | -8.187 |
| Schlick 1/5 comma | 0.000 | -12.700 | -4.800 | 3.100 | -9.600 | 2.400 | -12.300 | -2.400 | -2.700 | -7.200 | 2.700 | -12.000 |
| Schlick 1/6 comma | 0.000 | -8.600 | -3.400 | 1.700 | -6.800 | 1.700 | -8.600 | -1.700 | -3.400 | -5.100 | 1.700 | -8.600 |
| Werckmeister Continuo 1/5 comma | 0.000 | -16.800 | -4.800 | -11.300 | -9.600 | 0.300 | -14.400 | -2.400 | -17.100 | -7.200 | -5.500 | -12.000 |
| Werckmeister Continuo 1/6 comma | 0.000 | -12.000 | -3.400 | -6.800 | -6.800 | 1.700 | -10.300 | -1.700 | -12.000 | -5.100 | -1.700 | -8.600 |
| Werckmeister Continuo 1/7 comma | 0.000 | -8.600 | -2.400 | -5.100 | -4.900 | 1.200 | -7.300 | -1.200 | -8.300 | -3.700 | -2.000 | -6.100 |
| Rameau | 0.000 | -18.800 | -6.800 | -5.100 | -13.700 | 3.400 | -18.800 | -3.400 | -17.100 | -10.300 | 6.800 | -17.100 |
| D'Alembert 1/5 comma | 0.000 | -20.900 | -6.800 | -17.500 | -13.700 | -5.800 | -18.500 | -3.400 | -23.300 | -10.300 | -11.600 | -16.100 |
| D'Alembert 1/3 comma | 0.000 | -18.800 | -6.800 | -15.400 | -13.700 | -5.100 | -17.100 | -3.400 | -20.500 | -10.300 | -10.300 | -15.400 |
| Rousseau | 0.000 | -20.500 | -6.800 | -13.700 | -13.700 | 1.700 | -18.800 | -3.400 | -22.200 | -10.300 | -5.100 | -17.100 |
| Cavallo 1 | 0.000 | -5.100 | -3.400 | 1.700 | -6.800 | 1.700 | -6.800 | -1.700 | -3.400 | -5.100 | 1.700 | -6.800 |
| Cavallo 2 | 0.000 | -6.800 | -3.400 | 1.700 | -6.800 | 1.700 | -8.600 | -1.700 | -3.400 | -5.100 | 3.400 | -8.600 |
| Neidhardt 1724 Village | 0.000 | -5.865 | -3.910 | -3.910 | -7.820 | -1.955 | -7.820 | -1.955 | -3.910 | -5.865 | -3.910 | -7.820 |
| Neidhardt 1724 Small City | 0.000 | -3.910 | -3.910 | -1.955 | -5.865 | 0.000 | -3.910 | -1.955 | -3.910 | -5.865 | 0.000 | -3.910 |
| Neidhardt 1724 Big City | 0.000 | -3.910 | -3.910 | -1.955 | -5.865 | -1.955 | -3.910 | -1.955 | -3.910 | -5.865 | -1.955 | -3.910 |
| Neidhardt 1732 Village | 0.000 | -5.865 | -1.955 | -3.910 | -9.775 | -1.955 | -7.820 | 0.000 | -5.865 | -5.865 | -1.955 | -7.820 |

The instructions of Schlick, Werckmeister (1698), D'Alembert and Cavallo leave
room for more than one reading. The values here are those of a professional
tuner, from the [proposal on temperaments](https://github.com/bonninr/masterpiece/discussions/1787).

**Edit...** opens the twelve notes of the temperament in force, C to B, in cents
from equal temperament. Any of them can be changed, from -100 to 100; **Save**
keeps the list under its name for every organ and plays it. The saved lists come
last in the selector. **Delete** removes the one in force.

**Scala file...** opens a file dialog for a `.scl` file. The scale must have
twelve notes after the description and note count, and its last note must be
1200 cents (the octave) to within 0.5 cent. Notes are given in cents (with a
decimal point) or as ratios (`3/2`, or a whole number). On a note line, text after the first word is a comment. The scale's first note is applied to C# and the
scale is measured from C. The description line becomes the name. A file that
cannot be used leaves the previous temperament in force, and the panel reports
`<file> was not loaded` with one of: the file is empty; no note count; a
keyboard temperament has 12 notes; the scale lists fewer than 12 notes; cannot
read the note; the scale does not repeat at the octave; the Scala file is
missing. The dialog opens in the folder last used for Scala files.

A temperament piston on a console steps through **Original temperament** and the
27 temperaments in this order, then the saved lists, and wraps round. A loaded Scala file is not a
step of the cycle. The **MIDI** button of the tuning panel learns the console buttons: a submenu each
for **Temperament -**, **Temperament +**, **Transpose -**, **Transpose +** and
**Temperament: \<name\>**, the temperament now chosen, which a button then brings
in. Each submenu has the mapping or **Not mapped**, **Learn**, **Clear** and
**MIDI window...**.

### Pitch

| Control | What it does |
|---|---|
| **C** / **A** | The note that keeps its pitch in every temperament. **C**, the default, is where historical tuning instructions start: the other notes move around it, and with Werckmeister III at 440 the A sounds 437.0 Hz. **A** keeps A at the pitch set, for an ensemble that tunes to it. Saved for the organ. |
| Slider | Tunes around the pitch chosen with a button. 25 cents either way take four fifths of the travel; the ends reach 100 cents. A double-click returns to the button's pitch. |
| Pitch box | The fixed note's pitch in Hz, from 0.75 to 1.34 times the organ's own. A typed A is understood while C is fixed, and a C while A is. |
| **Original (440.0)** | Returns to the pitch the organ declares; the figure is that pitch. An organ that declares none is taken as 440 Hz. |

| Button | Pitch | C | A |
|---|---|---|---|
| **392** | French opera | 233.1 | 392.0 |
| **415** | German chamber pitch (Cammerton) | 246.9 | 415.3 |
| **440** | Modern pitch | 261.6 | 440.0 |
| **442** | Modern orchestra pitch | 262.8 | 442.0 |
| **466** | German choir pitch (Chorton) | 277.2 | 466.2 |

The line under the buttons gives the C and the A that sound in the temperament
chosen, then **The organ's own pitch** or the distance from it in cents. The
organ's own pitch is stored as "the organ's own", so a later organ with another
pitch does not inherit a number.

### Transpose

**Transpose** has **-** and **+** buttons, a readout and **0**. The range is -12
to +12 semitones; the buttons are disabled at the ends. Transposing moves the keys: +2 plays the pipes two keys up, and the samples keep their pitch. Learn console pistons
with **Transpose -** and **Transpose +** under the panel's **MIDI** button.

The temperament, pitch and transposition are saved per organ and apply again
when the organ is next opened.

### Unevenness

Three sliders under **Unevenness** make an organ sound less exact, as pipes and
wind do. All three are off by default, saved per organ, and cost nothing while off.

| Control | What it does | Range |
|---|---|---|
| **Pipe detune** | Puts each pipe up to this many cents off true. A pipe keeps its own amount, sharp or flat, at every note and on every computer, so a chord beats the same way each time it is played. Heard from the next note. | Off to 10 cents |
| **Wind sway** | Moves the pitch of each division slowly, by up to this many cents, as an organ's wind does: two slow waves per division, between about one in ten seconds and one in three, so the divisions drift apart. Heard on the notes started while it is on. | Off to 10 cents |
| **Pipe drift** | Lets each pipe's pitch wander slowly while it sounds, by up to this many cents either way, every pipe on its own: a held note moves, and a pipe struck twice starts from a different place. It crosses its range in a few seconds. Heard on the notes started while it is on. | Off to 10 cents |

The control API sets them as the program properties `pipeDetune`,
`windSway` and `pipeDrift`, in tenths of a cent.

### Sound realism

**Sound realism** in the tuning panel sets what the wind of a chest moves in its
pipes while it sags and rises under a full chord.

| Option | What the wind moves |
|---|---|
| **Fastest** | The pipes' level. The default at first. |
| **Balanced** | Their level and pitch: a pipe goes a little flat while its wind sags. |
| **Most realistic** | Their level, pitch and harmonics: a pipe sounds darker while its wind sags and brighter while it rises. |

**Balanced** and **Most realistic** also read a moving pitch more finely, from
eight recorded frames in place of four. Bright pipes keep a clean treble under a
tremulant and while the wind moves their pitch.

On a desktop computer, **Balanced** plays as many voices as **Fastest**, and **Most
realistic** nearly as many. A Raspberry Pi 5 plays about a twentieth fewer at
**Balanced** and a sixth fewer at **Most realistic**.
The setting applies at once and is saved per organ (`windrealism` in
`organs/<organ>.mporgan`); an organ with no saved setting loads at the default:
the wizard's choice, or the one kept with **Save for new organs** in the organ
settings. **Fastest** until either sets one.

At **Most realistic**, each pipe follows the wind curve its definition gives
for the upper harmonics: the level they lose when its air flow drops to a
stated share of its reference.

### Wind darkening

A full chord sags the wind, and pipes on sagging wind lose some of their upper
harmonics. **Wind darkening** in the tuning panel sets how much, as a share of
the organ's own figures. A larger share softens the high stops and the reeds at
full organ and leaves a single stop as it was. On wind above its usual pressure
the pipes gain upper harmonics by the same share.

1. Set **Sound realism** to **Most realistic**. The slider is greyed on the
   other two.
2. Hold a full chord with the bright stops drawn.
3. Raise **Wind darkening** until the top is as soft as you like it.

| Control | What it does | Default | Range |
|---|---|---|---|
| **Wind darkening** | The share of the organ's own figures. A double click returns to 100%. | 100% | 0 to 500% in steps of 5% |
| **Reset** | Returns to 100%, the organ's own figures. | | |

The setting applies at once. Masterpiece saves it per organ as `winddarkening`
in `organs/<organ>.mporgan` when it differs from 100%.

### Harmonics knobs

Some Hauptwerk-format sets give each stop a **Harmonics** knob, such as the
Caen demo with 16 of them. The knob raises or lowers the third and upper
harmonics of the stop's pipes by about 0.19 dB a step, 6 dB for 32 steps. At
its starting value the pipes sound as recorded. Pipes already sounding follow
the knob as it moves.

### Pipe wind flow

**Pipe wind flow** in the tuning panel scales the air every pipe draws from the
wind, as a share of the organ's own figures: a larger share makes a full chord
pull the wind further. A set that plays fewer perspectives than its producer
recorded draws less air; the figure the producer gives brings the wind's
movement back.

| Control | What it does | Default | Range |
|---|---|---|---|
| **Pipe wind flow** | The share of the organ's own figures. A double click returns to 100%. | 100% | 0 to 500% in steps of 5% |
| **Reset** | Returns to 100%, the organ's own figures. | | |

The setting applies at once. Masterpiece saves it per organ as `pipeflow` in
`organs/<organ>.mporgan` when it differs from 100%.

## Metronome

![The Metronome window](../images/window-metronome.png)

The metronome is a click generated inside the audio callback, so it keeps time
with what is heard. **Window > Metronome** opens it in a window of its own.

| Control | What it does | Default | Range or options |
|---|---|---|---|
| **Start** / **Stop** | Starts and stops the click; green while it runs. | Stopped | |
| **Tempo** | Beats per minute. The four buttons beside it set the tempo 5 or 1 beats a minute slower or faster. | 90 bpm | 20 to 300 |
| **Beats per bar** | The first beat of each bar is accented. 0 gives no accent. | 4 | 0 to 12 |
| **Level** | Loudness of the click. | 0.5 | 0 to 1 |
| **Sound** | The click. | **Electronic beep** | **Electronic beep**, **Wood block**, **Pendulum** |
| **Output** | The output pair the click plays on. Headphones on another pair let the player hear it while the organ plays on the speakers. A pair the device lacks plays on the main pair. | **Main** | **Main**, **Outputs 3-4** and every further pair of the device |

The window shows the beat as **Beat 2**. The click comes after the master
fader, so the fader leaves it at its level, and it is absent from an audio
recording. The settings apply at once. The tempo, the beats per bar, the level
and the sound are written to the global settings file as
`metronome <bpm> <beats> <level> <sound>`, the output pair as
`metronomeoutput`, and the window's place as `metronomewindow`; they return at
the next start. The click itself starts silent at each start.

## Tuner

![The Tuner window](../images/window-tuner.png)

**Window > Tuner** opens the tuner: hold a key, and it shows the note that
sounds, its distance in cents from the temperament in force, on a scale from
-50 to +50, and the levels of its first eight **Harmonics**. It reads the
organ's own output, and only while the window shows. With no key held it reads
**Hold a key to measure its pitch.**

## Recorder

**Window > Recorder** shows the Recorder window, a small window of its own that
opens at the top right of the main window and leaves the console playable while
it records. Its close button hides it.

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/SqGEKgvyHfk?rel=0" title="Tutorial 10: Recording and metronome" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

![The Recorder window](../images/recorder.png)

### MIDI recording

| Control | What it does |
|---|---|
| **Record** | Starts recording and discards the previous take. |
| **Play** | Plays the take from the start through the organ. Pressed again, it starts over. Disabled with an empty take. |
| **Stop** | Stops recording and playback. |
| **Save MIDI...** | Writes the take to a `.mid` file; asks before overwriting. Disabled with an empty take. |
| **Load MIDI...** | Reads a `.mid` or `.midi` file and replaces the take. Masterpiece asks first before it drops an unsaved take. The file's tempo events time the notes; meta events (tempo, names) are not kept in the take. |
| **Clear** | Discards the take. Masterpiece asks first before it drops an unsaved take. |
| **Save for a sequencer...** | Writes the take as a `.mid` file for a sequencer or a notation program. See [A file for other programs](#a-file-for-other-programs). |
| **Write the registration as markers** | With **Save for a sequencer...**: each stop or coupler change as a marker named after it. On by default. |
| **MIDI...** | **Record** and **Play**, each with **Learn** and **Clear**: a button on the console for each. |

The status reads **Nothing recorded**, **Recording - 12.3 s, 450 events**,
**Playing - 4.1 / 12.3 s** or **450 events, 12.3 s**.

The recorder takes everything that reaches the engine: notes from the on-screen
keyboard, from the drawn manuals and from consoles, and the stop changes,
couplers and shoe movements that arrive as MIDI. A recording plays back as the
same performance with its registration changes.
A drawstop or piston clicked with the mouse sets a switch directly and sends no
MIDI message, so it is absent from the take.

Playback drives the same path as live input. When playback ends, or is stopped
or restarted with keys still down, they are released in the next block, and keys
that the player holds stay held. Playback stops at the end of the take and does
not loop.

A saved file has a time base of 960 ticks per quarter note. Each event is
stamped at 960 ticks per second of the take, and the first track holds a tempo
event of 60 bpm, one quarter note per second. A reader that follows the tempo
event, Masterpiece's own **Load MIDI...** included, reads the saved take at its
recorded length.

Each MIDI device has a track of its own, opening with the device's name (a
Device Name event); the on-screen keys and the host's MIDI are in a track with
no name. **Load MIDI...** gives each track back to the device of that name, so
two consoles that share a channel play their own keyboards again. A track with
no name, or the name of a device this computer does not know, plays by the
organ's own channels.

### A file for other programs

**Save for a sequencer...** writes the same take for other programs:

| Part | In the file |
|---|---|
| Format | MIDI file type 1, 960 ticks per quarter note, 120 bpm |
| First track | The tempo, the organ's name and the markers |
| A track per keyboard | Named after the keyboard, in the organ's order; the notes played on it |
| **Other** | Notes that reach no keyboard; present when there are any |
| **Pedals** | The swell and crescendo pedals as controller 11; present when there are any |
| Markers | A stop or coupler change, named after the stop, with **on** or **off** |
| Left out | System exclusive, clock, active sensing, start and stop, the pistons and every other console button |
| Time | From the first event kept, exact to the tick |

Every note-on has its note-off. A key pressed twice is let go before the
second press, a note-off for a key not down is left out, and a key still down at
the end of the take is let go there. **Save MIDI...** stays the recorder's own
file and keeps everything Masterpiece plays back.

The take is kept in memory until it is saved or replaced. The folder of the last
file dialog is remembered for MIDI files.

### Record and Play on the console

A console button learned for **Record** starts a take, and stops the take being
made. A take that was never saved is kept before a new one begins: a button
cannot answer a question, so it is saved as
`Documents/Masterpiece/Recordings/<organ> <yyyy-mm-dd hh-mm-ss>.mid`, the status
line names the file and the Recorder window shows it while the new take records.
A button learned for **Play** plays the take, and stops it. Both are learned in
the Recorder window under **MIDI...**, and they are the console's, the same on
every organ.

Each can light a lamp: a MIDI send for **recorder-record** or **recorder-play**,
lit while the recorder records or plays. The buttons' own messages are not
recorded into a take, and a take played back never presses them.

### Everything played

**Archive everything played** in **Settings > MIDI > Keyboards...** records all the time, in
the background, apart from the Recorder window. Off by default.

| Setting | Choices | Default |
|---|---|---|
| **ends after 30 s of silence** | 10 s, 30 s, 1 min, 2 min, 5 min, 10 min | 30 s |
| **up to 500 MB** (the folder's size) | 100 MB, 250 MB, 500 MB, 1 GB, 2 GB, 5 GB | 500 MB |
| **kept 90 days** | 7, 30, 90, 365 | 90 days |

A take begins with the first note and ends after the silence chosen. Each take
is a file, `Documents/Masterpiece/Recordings/Archive/<yyyy-mm-dd>/<hh-mm-ss> <organ>.mid`,
in the same format as **Save MIDI...**, with a track per device, and opens with
**Load MIDI...**. A take longer than two hours is saved and the next note begins
a new one. Closing Masterpiece, or switching the setting off, saves the take in
progress.

After each take the oldest files go first until the folder is under its size
and every file is younger than its age. The archive lists the files it writes in
`archive-index.txt` and deletes only those: a file put in the folder by hand
stays, and the newest take is always kept. Clock and active sensing messages are
left out.

### Audio recording

| Control | What it does |
|---|---|
| **Record audio** | Asks for a `.wav` file (**Record the organ to**) and starts recording to it, replacing a file of that name. |
| **Stop** | Ends the recording and completes the file. |
| **Show recordings** | Opens the recordings folder with the last take selected. Disabled while recording. Missing on phones and tablets. |

The recording is a 24-bit WAV at the audio device's sample rate with one or two
channels, as many as the output has. It is taken after the master fader and
before the metronome, so the click stays out of the file. It is written on a
background thread. The status reads **Recording \<file\> - 12.3 s** or **Not
recording**, and **Could not open that file for writing** when the file cannot
be opened. A recording in progress when the program quits is completed. The
folder of the last file is remembered.

For scripted recordings with `--play-midi` and `--record-audio`, see
[Command line](command-line.md).

## Score

**View > Score** opens the score panel: a MusicXML score engraved to the size of
the panel and played through the organ, with a cursor that follows the playing.
The panel is a **Score** tab after the console pages and the panels; the tab
appears the first time **View > Score** is chosen. **File > Open score...**
opens a score straight away.

<div class="video"><iframe src="https://www.youtube-nocookie.com/embed/rKx4DmuqXkM?rel=0" title="Tutorial 11: Score playback" loading="lazy" allow="accelerometer; encrypted-media; gyroscope; picture-in-picture; fullscreen" referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe></div>

| Control | What it does |
|---|---|
| **Open score...** | Opens a `.musicxml`, `.xml` or `.mxl` file. |
| **<**, page readout, **>** | Turn the pages, or scroll the line in the one-line view. The readout reads the first page shown and the number of pages. |
| **-**, zoom, **+** | Make the notation smaller or larger, from 50 % to 250 % in steps of 10 %. The staves fill the panel's width at every zoom, so a larger zoom breaks the lines again and gives more pages. A click on the figure returns to 100 %. |
| **Play**, **Stop** | Plays the score through the organ from the start chosen, and stops it. |
| Tempo box | The tempo in **BPM**: the score's own to start with, from its first tempo mark. Type or step another, from a quarter of the score's tempo to four times it; a double-click returns to the score's. The tempo marks that follow keep their proportion. |
| **Manuals...** | One row per staff (**Staff 1**, with the part's name when the score gives one): the manual that staff plays, or **None**, and **Mute**. |
| **Mark...** | Adds a mark on the note the cursor marks; see [Marks](#marks). |
| **<**, registration name, **>** | The registration or combination mark before and the next one, set at once. |
| **View...** | **Pages** or **One line, scrolling with the playing**; **Two pages** side by side; **Invert**, the page light on dark; **Hold fermatas**, off to play the fermatas and caesuras straight through. With the panel detached, also **Keep this window on top**. |
| **Buttons...** | Console buttons for the score; see [Keys and console buttons](#keys-and-console-buttons). |
| **Detach**, **Attach** | Moves the panel into a window of its own and back. Absent on phones and tablets. |

- A click on a note sets the start there. While the score plays, the click
  starts it again from that note.
- The pages turn as the playing reaches them. In the one-line view the line
  scrolls with the playing.
- A box at the top left of the page reads **Bar 12**: the bar the playing is
  in, or the start while stopped, numbered as the score numbers it.
- Each staff plays on the channel a click on its manual's drawn keys uses, so
  couplers and the drawn keys follow the playing. A staff whose manual no MIDI
  channel reaches plays that manual directly, up to 16 such manuals a score.
- By default a part named Pedal (Pedal, Ped., Pedale, Pédale) plays the Pedal,
  and so does the last staff of a score with three staves or more. The other
  staves play the organ's preferred manual.
- **Mute** leaves a staff silent, to play it yourself; its notes stay on the
  page and the cursor goes on.

### What the playing follows

- **Repeats and endings.** Repeat signs, first and second endings, D.C., D.S.,
  Fine and To Coda. The page shows the score as written; the cursor goes back
  with the playing.
- **Ornaments.** Trills (from the note above, ending on the main note),
  mordents and inverted mordents, turns and inverted turns. The neighbouring
  notes come from the key, or from an accidental over the sign. The ornament's
  notes are thirty-seconds of the score's beat, between 50 and 125 ms.
- **Fermatas.** A note, a rest or a barline under a fermata lasts twice its
  written length. The angled signs are shorter (1.5 and 1.25 times), the square
  ones longer (3 and 4 times). A voice that still moves under the sign arrives
  first. In a piece with a D.C. or D.S. the fermata in the bar of the Fine is
  held at the end alone.
- **Caesuras.** One beat of silence after the note.
- **A note already sounding** where the playing starts is struck at once.
- **Manual changes in the score's text.** Staff text that names a manual moves
  the staff to that manual from that note: **Man. II** or **Manual 2** (the
  keyboard by its place, 1 the pedal, 2 the first manual, up to VI), or a
  division word such as **Gt**, **Great**, **G.O.**, **HW**, **Sw**,
  **Récit**, **Pos**, **Positif**, **RP**, **Ch**, **Solo**, **Bomb**, **OW**,
  **BW**, **Echo** or **Ped**, matched to the organ's manual of that name.
  Case, and dots, colons and spaces at the ends, do not matter.

### Marks

A right-click on a note, or **Mark...** for the note the cursor marks, adds a
mark. Each mark shows as an icon over its note; a click opens it, and a drag
moves it to another note. **Undo the last change to the marks**, in the same
menu, or Ctrl+Z takes a change back.

| Mark | Icon | What it does |
|---|---|---|
| **Add a note here** | A yellow sticky note | Text of your own. An empty note is removed. |
| **Add a registration here (the organ as it is now)** | A stop knob: orange when set now, blue when it holds this organ, grey when it holds only other organs | Holds the drawn stops and switches, the volume, the Organ EQ and the swell and crescendo pedals, one line per organ. The box offers **Set now**, **Store** (this organ's state now), **Forget organ** and **Delete**, and lists the other organs it is set for. |
| **Add a combination here (a general or a sequencer step, for every organ)** | A square piston, **G** or **S**: orange when set now | Presses a general, or goes to a sequencer step, by the number the sequencer shows: the same on every organ. The box offers **General** or **Sequencer step**, the number, **Set now** and **Delete**. |
| **Add a jump mark here** | A green flag | A named place, **Jump 1** and on. The up and down keys go from one to the next. The box offers **Go there** and **Delete**. |
| **Add a manual change here (each staff on the manual set now)** | A keyboard on a teal square | From that note on, each staff plays the manual chosen in its box (**From this note on**), on each pass of a repeat. The manual is kept by its place on the console, so the change works on another organ too. |

Registrations and combinations are set as the playing reaches their note, and
when a page is turned forward (the first one on the new page). Turning back
leaves the organ as it is.

### Keys and console buttons

With the score panel in front:

| Key | What it does |
|---|---|
| Space | Play and stop |
| Left, Right | A measure back, a measure on |
| Up, Down | The jump mark before, the next jump mark |
| Page Up, Page Down | A page back, a page on |
| Home, End | The first measure, the last measure |
| Ctrl+Z | Undoes the last change to the marks |

**Buttons...** learns a console button for **Play / Stop**, **A measure back**,
**A measure on**, **The jump mark before**, **The next jump mark**, **Page back**
and **Page forward**, each with **Learn** and **Clear**. The two page buttons are
the score-page buttons of the **Console MIDI** page, so the same button turns the
panel's page and a score app's page.

### Kept with the score

The panel writes the marks and the score's settings into the score's own file,
a second after each change and when the panel closes: the tempo when changed,
each staff's manual (by its place on the console) and mute, the one-line view,
two pages, the zoom, **Invert** and **Hold fermatas**. A `.mxl` file keeps them inside the same
zip. Other score programs show nothing extra. The file as it was before the
first change is kept once beside it as `<file>.bak`. The file can also hold a
cream paper (`paper cream`) and blue staff lines (`lines blue`); the panel has
no control for them yet.

**Keep this window on top** is the program's own setting, kept in
`score-window.txt` in the data folder.

The panel reads **Open a MusicXML score (.musicxml, .xml or .mxl).** while empty,
and **No score was found in this file.** or **The file could not be read.** when a
file cannot be used.

## Remembered between sessions

Masterpiece keeps the player's data in its data folder, never inside a sample
set. The folder and the files in it are described on
[Files and folders](files.md). The files are named from the organ's own
identity, so a set moved to another drive or renamed keeps its settings.

| What | Remembered | Kept in | Written |
|---|---|---|---|
| Stops, couplers and tremulants drawn | Only through **Save starting stops** (below) | `organs/<organ>.mporgan` | When it is chosen |
| Levels, noise and audio-group balance, and switches such as a blower that starts on load, which the organ marks to be remembered | Yes, each organ's own marked ones, and only where they differ from the organ's default | `organs/<organ>.mporgan`, `control` and `switch` lines | One second after the last change, and at once on closing or before another organ loads |
| Controls ticked **Keep on** | Yes, per organ | `organs/<organ>.mporgan`, `keepon` lines | When changed |
| Swell shoes and the crescendo | No; shoes start open | | |
| Master volume | Yes, per organ; an organ opened for the first time starts at the volume in force, at most 0 dB | `organs/<organ>.mporgan` | While the fader is dragged |
| Temperament, pitch, transposition, unevenness, **Sound realism** | Yes, per organ | `organs/<organ>.mporgan` | Within a quarter of a second of the change |
| Combination set in use, window place and state of the Combinations window, page windows | Yes, per organ | `organs/<organ>.mporgan` | When changed |
| Registrations, counts, frames | Yes, per set | `combinations/<organ>[.<set>].mpcomb` | When captured |
| Panels | Yes, per organ | `organs/<organ>.mppanels` | See [Panels](window.md#panels) |
| Show played keys, **Always on top**, **Set turns off after storing** | Yes, for every organ | The global settings file | When changed |
| Expression pedals and on-screen keyboard shown | No; both are off at each start | | |
| Metronome tempo, beats per bar and level | Yes, for every organ | The global settings file, `metronome` line | When the Metronome tab closes |
| Metronome running, recorded take | No; the metronome starts silent | | |

### Save starting stops {#save-state}

**Organ > Save starting stops** saves the organ's starting state. It records every latching switch that is not at its
default, and the stops drawn, and writes them to the organ's settings file. The
next time the organ loads, it comes up with those stops and switches drawn.
Each time replaces the state saved before.

### Save everything {#save-everything}

**Save** in the top bar (the disk icon, between the tuning button and the Panic
button) writes every setting at once: the program's, and this organ's settings,
combinations, MIDI mapping and master volume. The status line reads **All
settings saved**. The stops drawn are not part of it: they have **Save starting
stops**.

A locked stop of a demo set is pushed in again after the starting state is applied.
