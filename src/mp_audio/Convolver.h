// Impulse-response reverb (ADR-012 / M4.1).
//
// A dry organ recorded close-up needs a room. Hauptwerk sets often ship
// several perspectives (close / far / rear) which ARE the room, but a set that
// only offers a dry perspective -- or a player using headphones -- wants
// convolution. PartitionedConvolver does it; this class reads the room, sets
// its level, and mixes it with the dry organ.
//
// loadImpulseResponse() builds the room on the calling thread, never the
// audio thread, which takes it at its next block and fades it in.
#pragma once
#include <juce_dsp/juce_dsp.h>

#include <juce_core/juce_core.h>

#include <atomic>
#include <memory>

#include "PartitionedConvolver.h"

namespace mp {

class Convolver {
public:
  void prepare(const juce::dsp::ProcessSpec& spec);
  // Empty, and at its level with the next block. Frees nothing, so the audio
  // thread may call it.
  void reset();

  // Load an IR from a WAV/AIFF file. Returns false only when the file cannot
  // be read as a room.
  bool loadImpulseResponse(const juce::File& irFile);
  void clear();

  bool hasImpulseResponse() const { return loaded_; }
  // The room is in effect: the audio thread has taken it and faded it in. A
  // live device gets there in a few blocks; an offline render, many times
  // faster than real time, has to wait for it (settleOffline).
  bool ready() const { return loaded_ && settled_.load(std::memory_order_acquire); }
  juce::String impulseResponseName() const { return irName_; }
  // The file chosen, as the player picked it: saved with the organ.
  juce::File impulseResponseFile() const { return irFile_; }

  void setEnabled(bool on) { enabled_ = on; }
  bool enabled() const { return enabled_; }
  // Wet/dry as a fraction. Organs want far less than a typical reverb plugin:
  // the samples usually carry their own room already.
  void setMix(float wet01) { mix_ = juce::jlimit(0.0f, 1.0f, wet01); }
  float mix() const { return mix_; }

  // Wet/dry mixed in place. A new mix, and the room turned on or off, come in
  // over a twentieth of a second. Off, at no wet or with no IR loaded the
  // sound passes untouched, and the room empties: back on, it begins with
  // what is played then. Safe to call unconditionally from processBlock.
  void process(juce::AudioBuffer<float>& buffer);
  // An offline render (#1466): silence through the engines until the room is
  // in effect and has faded in over the placeholder, up to `maxMs`, so a
  // bounce that starts at once hears the room a live device hears after its
  // idle blocks. The engines hold nothing yet, and silence leaves them so.
  void settleOffline(int numSamples, int maxMs);

  // A Hauptwerk impulse-response package ships the same room once per
  // sample rate, as "<name>-44100Hz.wav", "-48000Hz.wav" and so on. Given any
  // one of them, the sibling recorded at `rate`, or the file itself if there
  // is none. Resampling a room is audible as a change of its size.
  static juce::File fileForRate(const juce::File& irFile, double rate);

private:
  // The room as read, at the file's rate and its level: built again when the
  // device's rate changes.
  struct Source {
    juce::AudioBuffer<float> taps;  // two channels, or four for true stereo
    double rate = 0.0;
  };
  std::unique_ptr<PartitionedConvolver> build() const;
  // The engines' output in place of `left` and `right`, a new room faded in
  // over the one before it (or over the plain sound, for the first).
  void processWet(float* left, float* right, int numSamples);
  // Nothing of what it has heard sounds on.
  void empty();

  Source source_;
  // Handed to the audio thread under `swap_`, which it only ever tries; the
  // engine it replaces comes back in `retired_`, freed by the next load.
  juce::SpinLock swap_;
  std::unique_ptr<PartitionedConvolver> pending_, retired_;
  std::unique_ptr<PartitionedConvolver> current_, previous_;  // the audio thread's
  int fadeLeft_ = 0, fadeLength_ = 0;
  std::atomic<bool> settled_{false};
  double sampleRate_ = 0.0;
  juce::AudioBuffer<float> fade_;
  juce::AudioBuffer<float> dry_;
  // Set by the window, a host or a MIDI control, read with every block.
  std::atomic<bool> enabled_{false}, loaded_{false};
  std::atomic<float> mix_{0.25f};
  bool prepared_ = false;
  // The audio thread's: the mix the gains belong to, 0 for the dry organ and
  // below 0 when the next block begins at its own; the gains as they stand;
  // the frames they still need to get there.
  float mixTo_ = 0.0f, wetNow_ = 0.0f, dryNow_ = 1.0f;
  int glide_ = 0;
  juce::String irName_;
  juce::File irFile_;
};

} // namespace mp
