// Stop types: what a synthetic stop is voiced from.
//
// A FAMILY is a set of pipes fitted to a real stop, one set of figures a key
// (data/measured-pipes.json). A TYPE (data/stop-types.json) names a family and
// how its pipes are revoiced: level, brightness, odd and even harmonics,
// speech, wind noise, a celeste's detune, release. A STYLE (data/styles.json)
// is a country or a period, and says how it voices each class of stop. On top
// of the three comes the player's own voicing of the rank.
#pragma once

#include "PipeVoice.h"

#include <juce_core/juce_core.h>

#include <map>
#include <string>
#include <vector>

namespace mp::synth {

// The level of a pipe where nothing is added: one channel's rms, dB of full
// scale.
inline constexpr double kPipeDb = -30.0;

struct Voicing {
  float levelDb = 0.0f;
  float tiltDb = 0.0f;  // an octave of harmonic number: above 0 brighter
  float evenDb = 0.0f;  // on harmonics 2, 4, 6... (a clarinet cuts them)
  int harmonics = 0;    // at most this many; 0 keeps the family's
  float attack = 1.0f;  // speech time, as a factor
  float chiffDb = 0.0f;
  float windDb = 0.0f;
  float celesteCents = 0.0f;
  float release = 1.0f;  // release time, as a factor
  float ovDb = 0.0f;     // added to the speech overshoot

  bool operator==(const Voicing&) const = default;
};

// How pipes speak, sound and stop (data/speech.json): "all", then the class,
// then the footage, then the type. A key that is not set keeps the value here,
// and these leave the fitted pipe as it is.
struct Speech {
  float attackPeriods = 1.0e9f, attackMin = 0.0f, attackMax = 1.0e9f;  // the fundamental's rise, in periods, clamped (s)
  float slope = 0.5f;                                                  // harmonic k rises in tau1 * k^slope
  float glideScale = 1.0f, glideMax = 1200.0f;                         // the pitch glide at the start: factor, limit (cents)
  float glideTauMin = 0.0f, glideTauAttacks = 1.0e9f;                  // its time: at least (s), at most so many tau1
  float ovScale = 1.0f, ovMax = 60.0f;                                 // the overshoot: factor, limit (dB)
  float ovDecayMin = 0.0f, ovDecayAttacks = 1.0e9f;
  float chiffDb = 0.0f;                                                  // added to the chiff
  float releaseSeconds = 0.5f, releasePower = 0.0f;  // the release of a 100 Hz pipe (s), and how it shortens with the pitch
  float releaseMin = 0.0f, releaseMax = 10.0f;       // clamped (s)
  float releaseTaper = 0.12f;                                            // harmonic k stops 1 + taper * (k - 1) times faster
  float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;                // life: level wobble, its rate, pitch jitter
  float wobHarmonics = 48.0f;
  float levelAt = 0.0f;                   // each harmonic at the level the fitted pipe reached this many seconds in
  float lifeFit = 0.0f;                   // 1: the family's measured life, under the footage and the type
  float wobMax = 1.0e9f, jitMax = 1.0e9f;  // caps on the measured wobble (dB) and jitter (cents)
  float attackFit = 1.0f;                 // 1: the fundamental never rises slower than the fit
  float chiffMax = 0.0f, chiffMin = -200.0f, windMax = 0.0f;  // bounds on the fitted chiff and wind (dB)
  float fundamentalDb = 0.0f;             // added to the fundamental: weight
  float brightDb = 0.0f;                  // added an octave above the fundamental: brightness
  float pitchDb = 0.0f;                   // level: every octave above middle C
  float feetDb = 0.0f;                    // level: every halving of the length from 8' up
};

class StopTypes {
public:
  // The program's own, read at the first call.
  static const StopTypes& get();

  bool known(const std::string& type) const { return types_.count(type) != 0 || families_.count(type) != 0; }
  std::vector<std::string> names() const;
  std::vector<std::string> styleNames() const;
  // principal, flute, string, reed or mixture.
  std::string classOf(const std::string& type) const;

  // The pipe of `type` for MIDI `key` in a rank of `feet`: its figures, its
  // pitch at A440 in equal temperament, and its level against kPipeDb, from the
  // type, the style, the pitch and the length. `own` is the player's voicing of
  // the rank; its level is the caller's.
  bool pipe(const std::string& type, double feet, int key, const std::string& style, const Voicing& own,
            PipeParams& out, float& levelDb) const;

private:
  struct Family {
    double feet = 8.0;  // the pitch it was fitted at
    int firstKey = 36;  // the MIDI key of pipes[0]
    float gainDb = 0.0f;
    bool hasLife = false;  // measured on the real pipes
    float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;
    std::vector<PipeParams> pipes;
  };
  struct Type {
    std::string family, cls;
    Voicing voicing;
    juce::var speech;
  };

  StopTypes();
  Speech speechFor(const Type& type, double feet) const;
  const Type* find(const std::string& type, Type& made) const;

  std::map<std::string, Family> families_;
  std::map<std::string, Type> types_;
  std::map<std::string, std::map<std::string, Voicing>> styles_;
  std::map<std::string, juce::var> speech_;
  std::map<double, juce::var> feetSpeech_;  // the largest footage at or below a stop's
};

// Feet as organ builders write them: 8, 2-2/3, 2 2/3, 1 3/5, 2.667.
double parseFeet(const std::string& text);
// The number a rank of `feet` has in the 64' series: 8 for 8', 16 for 4'.
int harmonicOf(double feet);

}  // namespace mp::synth
