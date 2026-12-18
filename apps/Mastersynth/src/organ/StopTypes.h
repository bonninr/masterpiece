// Stop types: what a rank of a Mastersynth organ is voiced from.
//
// A FAMILY is a set of pipes fitted to a real stop (data/*-pipes.json, one
// parameter set per key). A TYPE (data/stop-types.json) names a family and
// how its pipes are revoiced: level, brightness, odd and even harmonics,
// speech, wind noise, céleste detune, release. A rank names a type, or a
// family directly, and the footage it sounds at.
#pragma once

#include <map>
#include <string>
#include <vector>

#include <juce_core/juce_core.h>

#include "PipeVoice.h"

namespace mastersynth::organ {

struct Family {
  std::string name;
  double feet = 8.0;  // the pitch it was fitted at
  int firstKey = 36;  // MIDI key of pipes[0]
  float gainDb = 0.0f;
  bool hasLife = false;  // measured on the real pipes: level wobble (dB), its rate, pitch jitter (cents)
  float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;
  std::vector<ms::PipeParams> pipes;
};

struct Voicing {
  std::string family;
  float levelDb = 0.0f;
  float tiltDb = 0.0f;    // per octave of harmonic number: above 0 brighter
  float evenDb = 0.0f;    // on harmonics 2, 4, 6... (a clarinet cuts them)
  int harmonics = 0;      // at most this many; 0 keeps the family's
  float attack = 1.0f;    // speech time factor
  float chiffDb = 0.0f;   // added to the chiff
  float windDb = 0.0f;    // added to the wind noise
  float celesteCents = 0.0f;
  float release = 1.0f;   // release time factor
  float ovDb = 0.0f;      // added to the attack overshoot
  std::string cls;        // principal, flute, string, reed, mixture
};

// How pipes speak, sound and stop: data/speech.json, per class ("all",
// principal, flute, stopped, string, reed, mixture), then per type (the
// type's "speech" object). Each key overrides the one before; unset keys
// keep these values, which leave the fitted pipe as it is.
struct Speech {
  float attackPeriods = 1.0e9f, attackMin = 0.0f, attackMax = 1.0e9f;  // fundamental rise, in periods, clamped (s)
  float slope = 0.5f;                                                  // harmonic k rises in tau1 * k^slope
  float glideScale = 1.0f, glideMax = 1200.0f;                        // onset glide: factor, limit (cents)
  float glideTauMin = 0.0f, glideTauAttacks = 1.0e9f;                 // its time: floor (s), at most this many tau1
  float ovScale = 1.0f, ovMax = 60.0f;                                 // onset overshoot: factor, limit (dB)
  float ovDecayMin = 0.0f, ovDecayAttacks = 1.0e9f;
  float chiffDb = 0.0f;                                                // added to the chiff
  float releasePeriods = 1.0e9f, releaseMin = 0.5f, releaseMax = 0.5f;  // release, in periods, clamped (s)
  float releaseTaper = 0.12f;                                          // harmonic k stops 1 + taper*(k-1) times faster
  float wobDb = 0.0f, lifeRateHz = 2.6f, jitCents = 0.0f;              // life: level wobble, its rate, pitch jitter
  float wobHarmonics = 48.0f;
  // Each harmonic at the level the fitted pipe really reached this many
  // seconds in (its slow fitted rise included); 0 keeps the nominal levels.
  float levelAt = 0.0f;
  float lifeFit = 0.0f;                    // 1: the family's measured life, below the footage and type layers
  float wobMax = 1.0e9f, jitMax = 1.0e9f;  // caps on the measured wobble (dB) and jitter (cents)
  // 1: the fundamental never rises slower than the fit; 0: the periods rule alone.
  float attackFit = 1.0f;
  // Ceilings on the fitted chiff and wind noise (dB): some fits put air
  // where the recording had none.
  float chiffMax = 0.0f, chiffMin = -200.0f, windMax = 0.0f;
  float fundamentalDb = 0.0f;  // added to the fundamental: weight
  float brightDb = 0.0f;       // added per octave above the fundamental: brightness                                          // only harmonics up to this one wobble
  juce::var toVar() const;
};

// Speech applied to one fitted pipe.
void applySpeech(const Speech& s, ms::PipeParams& p);

// A national or period style: how it voices each class of stop, as changes
// to the type's voicing (dB added, time factors multiplied).
struct Style {
  std::map<std::string, Voicing> classes;
};

class StopTypes {
public:
  // Families from every *-pipes.json in `dir`, types from dir/stop-types.json.
  bool load(const juce::File& dir);
  bool known(const std::string& type) const;
  // The pipe of `type` that sounds at `feet` on MIDI `key`: its parameters,
  // f0 set, and the level to add to the rank's (dB).
  // `style` names an entry of data/styles.json; empty or unknown voices plainly.
  // `own`: the rank's own voicing from the organ file (TiltDb, EvenDb,
  // Harmonics, Attack, ChiffDb, WindDb, CelesteCents, Release), on top of
  // the style's; its levelDb is left to the caller.
  bool pipe(const std::string& type, double feet, int key, ms::PipeParams& out, float& levelDb,
            const std::string& style = {}, const Voicing* own = nullptr) const;
  bool knownStyle(const std::string& style) const { return styles_.count(style) != 0; }
  // For the organ editor's menus: every type, every fitted family, every style.
  std::vector<std::string> typeNames() const {
    std::vector<std::string> out;
    for (const auto& [n, v] : types_) out.push_back(n);
    return out;
  }
  std::vector<std::string> styleNames() const {
    std::vector<std::string> out;
    for (const auto& [n, v] : styles_) out.push_back(n);
    return out;
  }
  // The speech a type's pipes get: speech.json's layers and the type's own.
  Speech speechFor(const Voicing& v, const std::string& type, double feet = 8.0) const;
  // Every file the types come from, for noticing a change.
  juce::String fingerprint() const { return fingerprint_; }

private:
  std::map<std::string, Family> families_;
  std::map<std::string, Voicing> types_;
  std::map<std::string, Style> styles_;
  std::map<std::string, juce::var> speech_, typeSpeech_;
  // speech.json "feet": the layer for the largest footage at or below a stop's.
  std::map<double, juce::var> feetSpeech_;
  juce::String fingerprint_;
};

// Footage as organ builders write it: 8, 2-2/3, 2 2/3, 1 3/5, 2.667.
double parseFeet(const std::string& text);

}  // namespace mastersynth::organ
