#pragma once

// The playing a profile-guided build is trained on, and timed by (#1485): an
// organ written like a recorded set, loaded and played the way an organist
// plays it, in the settings players use. The program runs it with
// --train-profile (the only training that reaches the program on MSVC, one
// profile per program file); the test program runs the same session as
// train.session, which trains the shared libraries on the other compilers
// and prints how long each second of music took to render.

#include <juce_core/juce_core.h>

#include <functional>
#include <string>
#include <vector>

namespace mp::training {

struct Scale {
  // Every stop, full length: x86 and Apple silicon. Small is for the
  // Raspberry Pi builds, trained under emulation at a tenth of the speed:
  // half the stops, shorter samples, the same kinds of playing.
  bool small = false;
};

// What a pass did.
struct PassResult {
  std::string name;
  bool loaded = false;
  std::string error;
  double loadSeconds = 0.0;
  double audioSeconds = 0.0;   // the music played
  double renderSeconds = 0.0;  // the time the blocks took
  int mostVoices = 0;
  int stopsSounding = 0;       // stops heard on their own in the check at the start
  int stops = 0;
  double peak = 0.0;
  bool ok() const { return loaded && peak > 0.0 && stopsSounding == stops; }
};

// Writes the organ under root (its definition, samples and a room's impulse
// response) and returns the definition.
juce::File writeOrgan(const juce::File& root, Scale scale);

// Every pass, in order, each reported as it ends. The organ is written under
// root first. Returns the passes.
std::vector<PassResult> runSession(const juce::File& root, Scale scale,
                                   const std::function<void(const PassResult&)>& onPass = {});

}  // namespace mp::training
