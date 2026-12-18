// A Mastersynth organ definition, expanded for Masterpiece's loader.
//
// The source is a GrandOrgue definition whose [RankNNN] sections may carry,
// in place of Pipe lines:
//   StopType=<type>     a type of data/stop-types.json, or a fitted family
//   Footage=<feet>      the rank's pitch: 16, 8, 2-2/3, 1 3/5...
//   Breaks=<key:feet>,  where a mixture or a repeating rank changes pitch,
//                       e.g. Breaks=49:2-2/3,61:4 (MIDI key from which on)
//   LevelDb=<dB>        added to the rank's Gain
//   TiltDb, EvenDb, Harmonics, Attack, ChiffDb, WindDb, CelesteCents, Release
//                       the rank's own voicing, as the web editor writes it:
//                       dB/octave, dB on even harmonics, a harmonic limit,
//                       speech and release time factors, dB on chiff and
//                       wind, céleste detune in cents
// Every other line passes through to Masterpiece's own GrandOrgue loader.
// Each pipe of a live rank names one short silent file, the rank's own: the
// definition loads like any organ, and the file tells which rank a loaded
// pipe belongs to.
#pragma once

#include <map>
#include <string>
#include <vector>

#include "StopTypes.h"

namespace mastersynth::organ {

struct Expanded {
  std::string odf;
  // By "<stem>/RankNNN.wav": the live pipes of that rank by MIDI key.
  std::map<std::string, std::map<int, ms::PipeParams>> ranks;
  std::vector<std::string> unknownTypes;
};

Expanded expand(const juce::String& source, const StopTypes& types, const std::string& stem);

// The key a loaded sample's file name gives in Expanded::ranks: its folder and name.
std::string rankKeyOf(const std::string& fileName);

// The short silent file every pipe of a live rank names.
bool writeSilentWav(const juce::File& file);

}  // namespace mastersynth::organ
