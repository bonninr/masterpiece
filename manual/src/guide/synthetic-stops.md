# Synthetic stops

Synthetic stops are stops that Masterpiece makes itself. Their pipes hold no recording. The program works out the sound of each one while you play. You add them to any organ as panels. A panel is a set of stops for one keyboard, with a page of its own on the console.

![The Synthetic stops window](../images/synthetic-stops.png)

## Why to use them

- **A complete pedal.** Many small organs stop at a 16' Subbass. A panel gives them a 32', a Principal 16' and a Posaune.
- **A crown for the manuals.** Mixtures, a Cornet or a chorus of reeds join the stops the organ has.
- **A second organ on the same keys.** The panels of thirteen organs, from the French Classical to the English Cathedral, are ready to add.
- **Very little memory.** A rank of 61 pipes takes less than 0.1 MB, where a recorded one takes tens of megabytes.

The organ's own stops stay as they are. With every synthetic stop in, the organ sounds exactly as it does without them.

## A first panel

1. Open the organ, then open **Organ > Synthetic stops**.
2. Press **Add panel** and choose one, for example **For a small organ > Pedal 32' and 16'**. The panel goes to the keyboard that suits it, here the pedal.
3. Press **Load the changes**. The organ opens again and the console has a page with the new stops.
4. Draw them there and play.

![A synthetic panel on the console of the Bureå Church organ](../images/synthetic-stops-page.jpg)

The level, the reverb and the width of a new panel come from the organ. In the samples, Masterpiece hears how loud each stop of that keyboard is beside a synthetic one of its kind, how much of its sound is the church, how long the church rings, and how much the left and the right channel differ. The new stops then stand beside them, in the same room.

## Playing with them

A synthetic stop is a stop of the organ like the others:

- The pistons, the sequencer and the crescendo store it and recall it.
- The couplers play it, and so do the split keyboard and MIDI files.
- A MIDI button or a control surface can be mapped to its knob.
- The swell box and the tremulant of its division work on it.
- The temperament, the pitch and the transposer tune it, and the wind of the organ feeds it.
- It has its place in the voicing window, the Organ EQ, the mixer and the outputs.

## Window fields

Every change to a sound is heard at once, on the keys you hold too, and saved half a second later. Panels and stops added or removed wait for **Load the changes**.

### Panels

| Name | What it does | Default |
|---|---|---|
| **Add panel** | Opens the list of panels. Seven are for a small organ, 51 are the divisions of thirteen organs, and one is empty. | |
| **Delete** | Removes the panel. | |
| **Name** | The name of the panel and of its console page. | The name in the list |
| **Keyboard** | The keyboard the panel plays from. Moving a panel to another keyboard sets its level from the stops there. | The keyboard that suits it |
| **Style** | The voicing of the pipes: Dutch, English, French Classical, French Symphonic, German Romantic, Italian, North German, Spanish, Swedish, or none. | The style of the organ in the list |
| **Level** | The level of the whole panel, from -24 to +24 dB. 0 is the level of the organ's own stops. | 0 dB |
| **Reverb** | How much of the sound comes from the church. 0% is a dry pipe, for a set recorded dry and for a room of your own. | As the organ's pipes |
| **Reverb time** | How long the church rings, for every panel of this organ, from 0.5 to 12 seconds. | As the organ's pipes |
| **Width** | The stereo width of the pipes and their church, for every panel of this organ. 0% is mono. At 100% the left and the right have next to nothing in common, as in most sample sets. | As the organ's pipes; 50% for a mono organ |

### Stops

The lamp beside a stop draws it. **Add stop** opens the list of pipes by family, and below it the finished stops of every panel in the program, with their mixtures and cornets. **Duplicate** copies the stop, **Delete** removes it, and the arrows move it along the row of knobs.

| Name | What it does |
|---|---|
| **Stop name** | The name on the knob. |
| **From key** | The lowest key the stop plays. A Cornet often starts at C4. |
| **1**, **2-2/3**... **+** and **-** | The ranks of the stop. **+** adds a rank like the one shown, up to sixteen; **-** removes the one shown. |

### Sound editor

The editor works on one rank. The picture shows the harmonics of its pipe on the key below.

| Name | What it does | Range |
|---|---|---|
| **Pipes** | The kind of pipe: 76 of them, in five families. | |
| **Footage** | The length of the pipe. Type any footage, such as `1-3/5`. | 1/8' to 64' |
| **Breaks** | For a mixture, the footage from a key on. `48:2, 60:2-2/3` plays 2' from key 48 and 2 2/3' from key 60; the keys are MIDI notes, and 60 is middle C. | |
| **Level** | The level of the rank. | -24 to +24 dB |
| **Brightness** | Tilts the harmonics by this much an octave. | -6 to +6 dB |
| **Even harmonics** | The 2nd, 4th, 6th and so on. With less of them a pipe sounds hollow, as a stopped one does. | -18 to +18 dB |
| **Harmonics** | The most harmonics a pipe has. | 1 to 48 |
| **Detune** | The distance from the organ's pitch, for a celeste. | -20 to +20 cents |
| **Speech time** | How long the pipes take to speak. | 0.25x to 4x |
| **Chiff** | The puff of air at the start of a note. | -24 to +24 dB |
| **Wind noise** | The air heard while a pipe sounds. | -24 to +24 dB |
| **Release time** | How long the pipes take to stop. | 0.25x to 4x |
| **Key** | The key of the picture and of the test note. | C2 to C7 |
| **Test note** | Sounds the stop alone, on this key or on the one you play, while you move the sliders. | |

A double click on a slider returns it to where it was made to be.

## The sound of a pipe

Each pipe is a sum of up to 48 harmonics. They speak one after the other, sway a little with the wind, and end each at its own pace. The chiff and the wind are noise shaped by the pipe. The levels of the harmonics, the speech and the sway come from measurements of recorded pipes; see [Credits](#credits).

In a church every harmonic of a pipe reaches the left and the right microphone at a level and a moment of its own. The program gives its pipes such a width too. A harmonic that gains level on the left loses as much on the right, so the stop stays even. The bass stays in the middle.

The reverb is a church made of filtered noise, with its highs dying first. It plays through the same convolution as the reverb of the program.

A synthetic voice takes about twice the processor time of a simple sampled one and almost no memory. It counts for the polyphony limit. The threads that play the recorded voices play it too.

## Files

The panels of an organ are in `synth/<organ>.mpsynth` in the [settings folder](files.md), a text file in JSON. **File > Export organ settings...** takes it along. Deleting it removes the panels.

## Credits

The harmonics, the speech and the sway come from measurements of two sample sets by [Lars Palo](http://www.familjenpalo.se/vpo/), the Bureå Church organ and the Quintadena 8' of the Norrfjärden Church organ. Both have the licence [CC BY-SA 2.5 SE](http://creativecommons.org/licenses/by-sa/2.5/se/), and so has the file with the measurements.
