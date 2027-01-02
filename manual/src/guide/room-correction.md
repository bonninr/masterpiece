# Room correction

Room correction is a filter that evens out what your speakers and your room do to the organ's sound. This page explains what it corrects, how you make a correction in a measurement program, and how you load it on an output pair in Masterpiece and listen to the result.

## What room correction is

Every room colours the sound that reaches you. Between parallel walls, the floor and the ceiling, the bass builds up at some frequencies and fades at others: these are the room's modes. In a small room one pedal note can boom while its neighbour almost disappears. The speakers add their own colour on top, especially in the lowest octave and near their crossover.

A correction is a filter made from a measurement of your speakers in your room. It lowers the peaks the room adds and lifts the dips a little, so that every note of the pedal and every rank sounds with the weight the voicer gave it. Masterpiece plays the correction as a convolution, the same way it plays a room's impulse response.

## Why to use it

- **An even pedal.** The notes of a 16' stop come out at one strength, each as clear as its neighbours.
- **The set as it was recorded.** The balance of the ranks stays as the sample set's voicing intends, in your room.
- **Speakers of every size.** Small monitors and a subwoofer join smoothly once their joint response is measured and corrected.

Room correction works best in the bass, where the room's modes are strongest and one position of the microphone tells a lot about the whole listening area. Higher up, the sound changes from one seat to the next, so a gentle correction, or none, is usually the better choice there.

## Making a correction

Masterpiece reads a correction as an impulse response in a WAV, AIFF or FLAC file, at any sample rate. Any measurement program that writes one will do.

What you need:

- A measurement microphone, for example a USB microphone with its calibration file, or an analogue one through your audio interface.
- The measurement program on the same computer, playing through the same audio interface and the same channels that Masterpiece uses for the output pair.

Then:

1. **Set the level.** Close Masterpiece, or keep the organ silent. Put the microphone at the organist's ear height, at the bench. Turn the amplifiers to the level you play at, and let the measurement program's level check set its test signal.
2. **Measure each speaker.** Measure the left speaker, then the right, with a sine sweep from about 20 Hz to 20 kHz. Measure each output pair you want to correct, with each of its speakers.
3. **Measure a few positions.** Move the microphone a little, some 30 to 50 cm around the bench, and measure again. Averaging three to five positions gives a correction that suits the whole bench.
4. **Choose a target.** A flat target is a good start. Many players prefer a target that falls gently towards the treble, because a room usually sounds a little bright with a flat response at the bench.
5. **Make the filter.** Let the program match the response to the target. Keep the boosts small, at most about +6 dB, and let it cut as much as it needs: a boost into a deep dip only spends the amplifier's power. Limit the correction to the bass, for example up to 300 or 500 Hz, unless you know you want more.
6. **Export it as a WAV file.** Export the filter as an impulse response. Masterpiece converts it to the sample rate of your audio device (see [The audio device](audio.md#the-audio-device)).

A mono file corrects both speakers of the pair in the same way. A two-channel file corrects them separately: the first channel for the left speaker, the second for the right.

FIR filters from filter design programs are impulse responses too, and load in the same way. A linear-phase filter delays the sound by half its length: 32768 taps at 48 kHz add about 0.34 s, which you feel at the keys. A minimum-phase filter adds almost no delay, so choose minimum phase for playing, and keep linear-phase filters for recording.

## Loading the correction

Each output pair has its own correction, so the main speakers and a pair at the back of the room can each have theirs. You find them in **Settings > Audio > Output EQ...**: choose the pair, and the **Room correction** row is at the bottom.

| Control | What it does |
|---|---|
| **Load...** | Opens a file chooser for the correction's WAV file, and switches the correction on when the file loads |
| **On** | Switches the correction on and off, so you can compare |
| Level | The level of the corrected pair, to match it with the uncorrected sound |
| **Clear** | Removes the correction from the pair |
| **?** | Opens this page |

Masterpiece keeps the correction in its own settings, with the outputs, so it applies to every organ you open. It stores the file by its path, so keep the WAV file where you loaded it from.

## Filters as EQ bands

Many measurement programs also export the correction as a list of parametric filters in a text file. **Import...** in the Output EQ window reads such a file: each filter becomes one band of the output EQ, up to 32 bands. Masterpiece lists any filter it skips.

The imported bands are saved as an EQ profile named after the file. **Export...** writes the pair's bands back to a text file.

## Speaker corrections

Spinorama measures speakers and publishes a parametric EQ for about 1,100 models. The **Speaker** box in the Output EQ window finds one by any words of its brand or model, in any order.

1. Type part of the name, such as `ls50 kef` or `8030`, and press Enter. The first search fetches the list of speakers from the network; later searches use the copy on the computer.
2. Choose the speaker from the list. Masterpiece fetches its correction and reads it as an import: the preamp sets the EQ's gain, and each filter becomes a band.
3. The bands are saved as a profile named after the speaker, such as `KEF LS50 Meta (Spinorama)`, and the pair follows it.

A credit line beside the box names Spinorama, the source of the measurement and the licence, CC BY-NC-SA 4.0, with a link to the site. **Export...** of such a profile writes the credit and the licence at the top of the file. The licence allows non-commercial use and asks that shared copies keep the same licence.

**Fetch the speaker list again**, at the end of the list, reads the list from the network again, for speakers added since. Without a network the saved list still shows, and a speaker fetched once still works. A speaker never fetched needs the network. The site answers at most 60 requests an hour from one address.

The list and the fetched corrections are kept in the `spinorama` folder beside `settings.mpglobal`.

## Speaker profiles

An EQ profile is a set of output EQ bands with a name, such as "Studio monitors" or "Church speakers". Profiles belong to your speakers, so every organ uses them.

- **Save as profile...** keeps the pair's bands under a name. Masterpiece asks first when another profile has that name.
- The **Profile** list chooses the profile a pair follows; **No profile** gives the pair its own bands again.
- A change to the bands of a pair that follows a profile changes the profile, and every pair that follows it.
- **Delete profile** removes the profile from the list.

## Checking the result

1. **Play the pedal.** Hold a soft 16' stop and play a slow chromatic scale over the whole pedal, with the correction off and then on. With it on, the notes come out at a more even strength.
2. **Play pieces you know.** Listen to a few pieces you play often, in the registrations you use. The organ should sound fuller and clearer in the bass, and the same in the treble.
3. **Look at the prediction.** The measurement program shows the response it expects with the filter. Compare it with the first measurement: the peaks of the bass are lower, and the dips no deeper.

If the organ sounds thin, dull or strained, the correction asks too much. Make it again with smaller boosts, a narrower range or a target that falls more towards the treble. **Clear** brings back the sound you had before.
