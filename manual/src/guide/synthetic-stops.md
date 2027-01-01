# Synthetic stops

Synthetic stops are stops that Masterpiece makes itself. Their pipes hold no recording. The program works out the sound of each one while you play. The [organ editor](organ-editor.md) adds them to any organ, one by one or as a panel with a page of its own.

![A new organ with the sound of one synthetic stop open](../images/organ-editor-new.jpg)

## Why to use them

- **A complete pedal.** Many small organs stop at a 16' Subbass. Synthetic stops give them a 32', a Principal 16' and a Posaune.
- **A crown for the manuals.** Mixtures, a Cornet or a chorus of reeds join the stops the organ has.
- **A second organ on the same keys.** The divisions of thirteen organs, from the French Classical to the English Cathedral, are ready to add.
- **Very little memory.** A rank of 61 pipes takes less than 0.1 MB, where a recorded one takes tens of megabytes.

The organ's own stops stay as they are. With every synthetic stop in, the organ sounds exactly as it does without them.

## First synthetic stops

1. Open the organ, then open **Organ > Edit organ**.
2. Press **Add > Panel** and choose one, for example **Small organ > Pedal 32' and 16'**. The panel gets a console page with its stops. For a single stop, press **Add > Organ stop** and choose one under **Synthetic**.
3. Press **Save** and give the organ a name.
4. Press **Done**, draw the new stops and play.

The level, the reverb and the width of new stops come from the organ. In the samples, Masterpiece hears how loud each stop of that keyboard is beside a synthetic one of its kind, how much of its sound is the church, how long the church rings, and how much the left and the right channel differ. The new stops then stand beside the recorded ones, in the same room.

One stop can hold recorded and synthetic ranks together, and so can one panel. [Ranks](organ-editor.md#ranks) describes their fields.

## Playing with them

A synthetic stop is a stop of the organ like the others:

- The pistons, the sequencer and the crescendo store it and recall it.
- The couplers play it, and so do the split keyboard and MIDI files.
- A MIDI button or a control surface can be mapped to its knob.
- The swell box and the tremulant of its division work on it.
- The temperament, the pitch and the transposer tune it, and the wind of the organ feeds it.
- It has its place in the voicing window, the Organ EQ, the mixer and the outputs.

## Sound editor

**Sound**, on a synthetic rank in the organ editor, opens its voicing. Every change is heard at once, on the keys you hold too. The picture shows the harmonics of the pipe on the key in **Key**.

| Name | What it does | Range |
|---|---|---|
| **Kind** | The kind of pipe: 76 of them, in five families. | |
| **Footage** | The length of the pipe. | 1/4' to 64' |
| **Breaks** | For a mixture, the footage from a key on. `48:2, 60:2-2/3` plays 2' from key 48 and 2 2/3' from key 60; the keys are MIDI notes, and 60 is middle C. | |
| **Style** | The voicing of the pipes: Dutch, English, French Classical, French Symphonic, German Romantic, Italian, North German, Spanish, Swedish, or none. | |
| **Brightness** | Tilts the harmonics by this much an octave. | -6 to +6 dB |
| **Even harmonics** | The 2nd, 4th, 6th and so on. With less of them a pipe sounds hollow, as a stopped one does. | -18 to +18 dB |
| **Harmonics** | The most harmonics a pipe has. | 1 to 48 |
| **Detune** | The distance from the organ's pitch, for a celeste. | -20 to +20 cents |
| **Speech time** | How long the pipes take to speak. | 0.25x to 4x |
| **Chiff** | The puff of air at the start of a note. | -24 to +24 dB |
| **Wind noise** | The air heard while a pipe sounds. | -24 to +24 dB |
| **Release time** | How long the pipes take to stop. | 0.25x to 4x |
| **Reverb** | How much of the sound comes from the church. 0% is a dry pipe, for a set recorded dry and for a room of your own. | 0 to 100% |
| **Reverb time** | How long the church rings, for every synthetic stop of this organ. | 0.5 to 12 s |
| **Width** | The stereo width of the pipes and their church, for every synthetic stop of this organ. 0% is mono. At 100% the left and the right have next to nothing in common, as in most sample sets. | 0 to 100% |

## The sound of a pipe

Each pipe is a sum of up to 48 harmonics. They speak one after the other, sway a little with the wind, and end each at its own pace. The chiff and the wind are noise shaped by the pipe. The levels of the harmonics, the speech and the sway come from measurements of recorded pipes; see [Credits](#credits).

In a church every harmonic of a pipe reaches the left and the right microphone at a level and a moment of its own. The program gives its pipes such a width too. A harmonic that gains level on the left loses as much on the right, so the stop stays even. The bass stays in the middle.

The reverb is a church made of filtered noise, with its highs dying first. It plays through the same convolution as the reverb of the program.

A synthetic voice takes about twice the processor time of a simple sampled one and almost no memory. It counts for the polyphony limit. The threads that play the recorded voices play it too.

## Files

Synthetic stops are part of the organ file the editor saves. A rank is a few lines of text there; [Organ files](../dev/organ-files.md) lists its keys.

## Credits

The harmonics, the speech and the sway come from measurements of two sample sets by [Lars Palo](http://www.familjenpalo.se/vpo/), the Bureå Church organ and the Quintadena 8' of the Norrfjärden Church organ. Both have the licence [CC BY-SA 2.5 SE](http://creativecommons.org/licenses/by-sa/2.5/se/), and so has the file with the measurements.
