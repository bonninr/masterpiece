// What the ranks of a composite sound like, measured from a few of their
// samples, and the settings that bring them together: releases of one length,
// organs of one level and of one brightness. All of it is written as levels
// and elements of Sound, so the player sees it and can move it.
#pragma once

#include "Composite.h"

#include <map>
#include <utility>

namespace composite {

// A sustained tone: its level (dB of full scale) and the level of its third
// and upper harmonics against its first two. False for silence.
bool measureTone(const float* x, size_t n, double rate, double hz, double& levelDb, double& brightDb);

// The time a release takes to fall 60 dB, from its slope after the first
// 5 dB; 0 where it is too short or too noisy to tell.
double decaySeconds(const float* x, size_t n, double rate);

struct RankFigures {
  double levelDb = 0.0, brightDb = 0.0, seconds = 0.0;  // seconds 0: no release told its length
  bool tone = false;
  bool silent = false;  // it has no release of its own
};
using Figures = std::map<std::pair<int, long long>, RankFigures>;  // by source and rank

struct OrganFigures {
  int ranks = 0;
  double levelDb = 0.0, brightDb = 0.0, seconds = 0.0;  // the middle one of its ranks
};
OrganFigures organFigures(const Composite& c, const Figures& f, int source);

struct Evened {
  int changed = 0, tooShort = 0, unknown = 0, without = 0;  // ranks; tooShort: already end sooner; without: no release of their own
};
// Every rank dies away in `seconds`. A rank can be shortened, never lengthened.
Evened evenReleases(Composite& c, const Figures& f, double seconds);
// The shortest of the organs' releases; 0 when none is known.
double shortestRelease(const Composite& c, const Figures& f);
// One characteristic as recorded again, the others left alone.
bool plainReleases(Composite& c);
bool plainLevels(Composite& c);
bool plainBrightness(Composite& c);
// The organs to the level, or the brightness, of `like`: by the ranks of the
// same family and footage, so that a soft string is not made as loud as a reed.
Evened evenLevels(Composite& c, const Figures& f, int like);
Evened evenBrightness(Composite& c, const Figures& f, int like);

}  // namespace composite
