# Room correction

Room correction is a filter that evens out what your speakers and your room do to the organ's sound. This page explains what it corrects, how you make a correction in a measurement program such as Room EQ Wizard (REW), and how you load it on an output pair in Masterpiece and listen to the result.

## What room correction is

Every room colours the sound that reaches you. Between parallel walls, the floor and the ceiling, the bass builds up at some frequencies and fades at others: these are the room's modes. In a small room one pedal note can boom while its neighbour almost disappears. The speakers add their own colour on top, especially in the lowest octave and near their crossover.

A correction is a filter made from a measurement of your speakers in your room. It lowers the peaks the room adds and lifts the dips a little, so that every note of the pedal and every rank sounds with the weight the voicer gave it. Masterpiece plays the correction as a convolution, the same way it plays a room's impulse response.

## Why to use it

- **An even pedal.** The notes of a 16' stop come out at one strength, each as clear as its neighbours.
- **The set as it was recorded.** The balance of the ranks stays as the sample set's voicing intends, in your room.
- **Speakers of every size.** Small monitors and a subwoofer join smoothly once their joint response is measured and corrected.

Room correction works best in the bass, where the room's modes are strongest and one position of the microphone tells a lot about the whole listening area. Higher up, the sound changes from one seat to the next, so a gentle correction, or none, is usually the better choice there.

## Making a correction

Masterpiece reads a correction as a WAV impulse response. Any measurement program that writes one will do; the steps here follow REW, which is free.

What you need:

- A measurement microphone, for example a USB microphone with its calibration file, or an analogue one through your audio interface.
- The measurement program on the same computer, playing through the same audio interface and the same channels that Masterpiece uses for the output pair.

Then:

1. **Set the level.** Close Masterpiece, or keep the organ silent. Put the microphone at the organist's ear height, at the bench. Turn the amplifiers to the level you play at, and let the measurement program's level check set its test signal.
2. **Measure each speaker.** Measure the left speaker, then the right, with a sine sweep from about 20 Hz to 20 kHz. Measure each output pair you want to correct, with each of its speakers.
3. **Measure a few positions.** Move the microphone a little, some 30 to 50 cm around the bench, and measure again. Averaging three to five positions gives a correction that suits the whole bench.
4. **Choose a target.** A flat target is a good start. Many players prefer a target that falls gently towards the treble, because a room usually sounds a little bright with a flat response at the bench.
5. **Make the filter.** Let the program match the response to the target. Keep the boosts small, at most about +6 dB, and let it cut as much as it needs: a boost into a deep dip only spends the amplifier's power. Limit the correction to the bass, for example up to 300 or 500 Hz, unless you know you want more.
6. **Export it as a WAV file.** In REW, the EQ window exports the filters as an impulse response in WAV. Choose the sample rate your audio device runs at in Masterpiece (see [The audio device](audio.md#the-audio-device)).

A mono file corrects both speakers of the pair in the same way. A two-channel file corrects them separately: the first channel for the left speaker, the second for the right. <!-- CHECK: channels of a stereo correction file, on feat/room-correction-fir -->

FIR filters from rePhase or DRC-FIR are WAV impulse responses too, and load in the same way. A linear-phase filter delays the sound by half its length: 32768 taps at 48 kHz add about 0.34 s, which you feel at the keys. A minimum-phase filter adds almost no delay, so choose minimum phase for playing, and keep linear-phase filters for recording.

## Loading the correction

Each output pair has its own correction, so the main speakers and a pair at the back of the room can each have theirs. You find them in **Settings > Outputs**, on the pair's room correction row. <!-- CHECK: exact place and labels of the room correction row, from the UI code of feat/room-correction-fir -->

| Control | What it does |
|---|---|
| **Load...** | Opens a file chooser for the correction's WAV file, and switches the correction on when the file loads |
| **On** | Switches the correction on and off, so you can compare |
| Level | The level of the corrected pair, to match it with the uncorrected sound |
| **Clear** | Removes the correction from the pair |

Masterpiece keeps the correction with the outputs, for every organ you open. It stores the file by its path, so keep the WAV file where you loaded it from. <!-- CHECK: stored with the outputs in the global file, on feat/room-correction-fir -->

## Checking the result

1. **Play the pedal.** Hold a soft 16' stop and play a slow chromatic scale over the whole pedal, with the correction off and then on. With it on, the notes come out at a more even strength.
2. **Play pieces you know.** Listen to a few pieces you play often, in the registrations you use. The organ should sound fuller and clearer in the bass, and the same in the treble.
3. **Look at the prediction.** The measurement program shows the response it expects with the filter. Compare it with the first measurement: the peaks of the bass are lower, and the dips no deeper.

If the organ sounds thin, dull or strained, the correction asks too much. Make it again with smaller boosts, a narrower range or a target that falls more towards the treble. **Clear** brings back the sound you had before.
