// One tuning over organs recorded in several: what each definition says of its
// own pitch and temperament, and the tuning field each pipe of the composite
// gets so that they sound together.
#pragma once

#include "Composite.h"

#include <array>

namespace composite {

using Offsets = std::array<double, 12>;  // cents beside equal temperament, C first

struct OwnTuning {
  double pitchHz = 0.0;    // its A; 0 when nothing says
  bool stated = false;     // in so many words; else read from its A pipes
  std::string temperament; // the one it names
  bool tempered = false;   // `offsets` are what it plays unasked
  Offsets offsets{};
  bool measured = false;   // `recorded` holds what its pipes were recorded in, A at 0
  Offsets recorded{};
  // How far its A pipes sound above the pitch the player takes them for, in
  // cents, where it states no pitch: a definition that tells its samples only
  // by note, their files another pitch, and a correction of each pipe's own.
  double unseen = 0.0;
};
OwnTuning ownTuning(const SourceOrgan& organ);

// The temperaments there are by name, and one from a file: a Scala scale or a
// Hauptwerk temperament.
std::vector<std::string> temperamentNames();
bool readTemperament(const std::string& path, Tuning& out, std::string& error);

// A rank meant to beat with the others: a common pitch would silence it.
bool isCeleste(const std::string& rankName);

class Tuner {
 public:
  Tuner(const Composite& c, const std::map<int, const SourceOrgan*>& organs);

  double pitchHz() const { return pitch_; }        // the composite's A
  bool common() const { return common_; }          // one temperament for all
  const Offsets& offsets() const { return offsets_; }  // of it, A at 0
  const std::string& name() const { return name_; }
  // The A this source was recorded at: said by the player, or its definition's.
  double recordedAt(int source) const;
  bool pitchKnown(int source) const;
  // Whether the source's samples play at the pitch written in their files.
  bool fromSamples(int source) const;

  struct Pipe {
    int note = 60;
    double harmonic = 8.0;    // 64 ft = 1
    double cents = 0.0;       // the tuning its definition gives it
    double originalHz = 0.0;  // 0 when not stated
    bool celeste = false;
  };
  // What the pipe's tuning field has to say in the composite, without the trims.
  double cents(int source, const Pipe& p) const;

 private:
  struct Source {
    OwnTuning own;
    bool relative = false;  // plays its samples as recorded, moved by the field alone
    bool fromSamples = false;
    double stated = 0.0;
  };
  std::map<int, Source> sources_;
  double pitch_ = 440.0;
  bool each_ = false, common_ = false, recorded_ = false;
  Offsets offsets_{};
  std::string name_;
};

}  // namespace composite
