// What the organ's own stops sound like, heard in its samples: how loud they
// are, and the room they were recorded in. A new panel starts from this, so
// that its stops stand among the organ's.
#pragma once

#include "../mp_core/OrganModel.h"

#include <array>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace mp {
class SampleLibrary;
}

namespace mp::synth {

struct OrganSound {
  int pipes = 0;       // listened to; 0: there was nothing to go by
  float organDb = 0.0f;  // how much louder they are than synthetic ones of their kinds
  // The room: how much of a held note it is, from 0 to 1, and how long it
  // takes to fall 60 dB. A dry organ has none.
  int told = 0;   // pipes with a release to judge by
  int rooms = 0;  // those with a room behind them
  float reverb = 0.0f;
  float reverbSeconds = 0.0f;
  // How little the two sides of its recordings have in common, from 0 to 1.
  int stereo = 0;  // pipes recorded in stereo
  float width = 0.0f;
};

// The ranks to listen to.
struct Ranks {
  std::set<Id> only;  // empty: every one
  std::set<Id> but;   // not these
  // How much louder one is heard than its definition says, in dB.
  std::function<double(Id)> louder;
  bool takes(Id rank) const { return (only.empty() || only.count(rank) != 0) && but.count(rank) == 0; }
};

// A held pipe in octaves of its sound, from 63 Hz to 8 kHz.
inline constexpr int kOctaves = 8;
inline constexpr double octaveHz(int band) { return 62.5 * static_cast<double>(1 << band); }

// One pipe of a stop of the organ, as it stands in its samples: every
// perspective of it at once.
struct HeardPipe {
  Id stop = 0;
  int key = 0;
  double feet = 8.0;
  double levelDb = 0.0;  // one channel's rms, dB of full scale
  bool stereo = false;
  double likeness = 1.0;  // of its two sides: 1 the same, 0 nothing in common
  std::array<double, kOctaves> bandsDb{};
  bool tells = false, room = false;  // it has a release to judge by; there is a room in it
  std::vector<float> fallDb;  // every 20 ms after the key, below the held level
};
std::vector<HeardPipe> hearPipes(const OrganModel& model, const SampleLibrary& samples, const mp::Stop& stop, const std::vector<int>& keys,
                                 bool octaves = false, const Ranks& which = {});

// The kind of pipe (StopTypes) a stop of this name is, empty for none.
std::string typeNamed(const std::string& stopName);

// What a pipe of that kind has in the same octaves, from its figures.
struct PipeParams;
std::array<double, kOctaves> octavesOf(const PipeParams& p);

// The stops of one division, or of the whole organ where it has too few. The
// samples must be in memory.
OrganSound listenTo(const OrganModel& model, const SampleLibrary& samples, Id division, const Ranks& which = {});

// The room in the release of a pipe, from its level every `step` seconds after
// the key, in dB, and the level it had been held at. False when it stops too
// soon to tell a room from the pipe's own end.
bool roomOf(const std::vector<float>& levelsDb, double step, double heldDb, double& share, double& seconds);

}  // namespace mp::synth
