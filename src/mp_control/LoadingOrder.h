// Which samples come into memory first, when an organ is played while the
// rest of it loads: the pipes of the last session, the ones played most, or
// the main manual and the pedal from the middle of the keyboard outwards.
// And the record behind the first two: how often each pipe has been played.
#pragma once

#include "../mp_core/OrganModel.h"

#include <cstdint>
#include <istream>
#include <ostream>
#include <unordered_map>
#include <vector>

namespace mp {

enum class LoadFirst { LastSession = 1, MostPlayed = 2, MainManual = 3, WholeRanks = 4 };

// One organ's record: the strikes of each pipe in the last session, and over
// all of them, each session's weight fading as others follow.
class PlayedPipes {
public:
  struct Count {
    uint32_t last = 0;
    float total = 0.0f;
  };
  // A session ends: its strikes become the last ones, and the older sessions
  // fade. A session with nothing played leaves the record as it was.
  void endSession(const std::unordered_map<Id, uint32_t>& struck);
  static constexpr float kFade = 0.8f;
  // A pipe under this has not been played for a long time, and is forgotten.
  static constexpr float kForgotten = 0.5f;

  bool empty() const { return pipes_.empty(); }
  void clear() { pipes_.clear(); }
  const std::unordered_map<Id, Count>& pipes() const { return pipes_; }

  void write(std::ostream& os) const;
  // False, and nothing read, for a file that is no record.
  bool read(std::istream& is);

private:
  std::unordered_map<Id, Count> pipes_;
};

// The samples of every pipe, the most wanted first, each in one tier. Each
// pipe's attacks and releases come together.
//
//   Last session   the pipes struck in it; the ones played before; the rest
//                  of those ranks; then as Main manual
//   Most played    the record's pipes in four parts, most played first; the
//                  rest of their ranks; then as Main manual
//   Main manual    the main manual and the pedal, from the middle octaves
//                  outwards; the second manual; the third and the others; the
//                  ranks no key plays, the noises, last
//   Whole ranks    each rank whole, in that order of manuals: for a mechanical
//                  disk, which reads one rank straight on and loses time
//                  jumping between them
//
// With no record yet the first two are Main manual.
std::vector<std::vector<Id>> loadingTiers(const OrganModel& model, LoadFirst first, const PlayedPipes& played);

}  // namespace mp
