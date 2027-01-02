// What a load reads from the player's choices (LoadPlan.h): perspectives,
// stops and single ranks left out, and the choices that give way when they
// would leave out the whole organ (#574).
#include "MpTest.h"

#include "../src/mp_core/LoadPlan.h"

#include <string>
#include <utility>
#include <vector>

namespace {

using mp::test::Category;

// Three stops recorded from the front and the rear, and a blower noise no
// stop plays: ranks 1 to 3 front, 4 to 6 rear, 7 the noise.
mp::OrganModel twoPerspectives(bool withNoise) {
  mp::OrganModel m;
  auto rank = [&m](mp::Id id, const char* name) {
    mp::Rank r;
    r.rankId = id;
    r.name = name;
    m.ranks[id] = r;
  };
  rank(1, "Principal 8 (front)");
  rank(2, "Flute 8 (front)");
  rank(3, "Octave 4 (front)");
  rank(4, "Principal 8 (rear)");
  rank(5, "Flute 8 (rear)");
  rank(6, "Octave 4 (rear)");
  if (withNoise) rank(7, "Blower");
  auto stop = [&m](mp::Id id, const char* name, mp::Id a, mp::Id b) {
    mp::Stop s;
    s.stopId = id;
    s.name = name;
    mp::StopRankEntry e;
    e.rankId = a;
    s.ranks.push_back(e);
    e.rankId = b;
    s.ranks.push_back(e);
    m.stops[id] = s;
  };
  stop(10, "Principal 8", 1, 4);
  stop(11, "Flute 8", 2, 5);
  stop(12, "Octave 4", 3, 6);
  return m;
}

std::string ids(const std::unordered_set<mp::Id>& s) {
  std::set<mp::Id> sorted(s.begin(), s.end());
  std::string out;
  for (mp::Id id : sorted) out += " " + std::to_string(id);
  return out;
}

class LoadPlanTest final : public mp::test::Test {
public:
  LoadPlanTest() : Test("functional.loader.load-plan", Category::Functional) {}
  void run() override {
    const mp::OrganModel m = twoPerspectives(true);
    MP_CHECK(mp::perspectivesOf(m).size() == 2, "the model has a front and a rear");

    auto p = mp::planLoad(m, {}, {}, {});
    MP_CHECK(p.onlyRanks.empty() && p.unloadedStops.empty(), "no choice reads every rank");

    p = mp::planLoad(m, {"rear"}, {}, {});
    MP_CHECK(ids(p.onlyRanks) == " 1 2 3 7" && p.perspectivesLeftOut.size() == 1,
             "the rear left out: the front and the noise read:" + ids(p.onlyRanks));

    p = mp::planLoad(m, {"rear", "front"}, {}, {});
    MP_CHECK(p.onlyRanks.empty() && p.perspectivesLeftOut.empty(), "both perspectives left out: both stay");

    p = mp::planLoad(m, {"rear"}, {}, {1});
    MP_CHECK(ids(p.onlyRanks) == " 2 3 7" && p.ranksLeftOut.size() == 1,
             "a single front rank left out too:" + ids(p.onlyRanks));
    MP_CHECK(p.unloadedStops.count(10) == 1 && p.unloadedStops.count(11) == 0,
             "and the stop with no rank left is dimmed, the others not");

    // Ashton's case: the rear left out, and then every rank with "Leave out
    // shown ranks" on an unfiltered list. The single ranks give way, and the
    // front loads as the perspectives say.
    p = mp::planLoad(m, {"rear"}, {}, {1, 2, 3, 4, 5, 6, 7});
    MP_CHECK(ids(p.onlyRanks) == " 1 2 3 7" && p.ranksLeftOut.empty() && p.perspectivesLeftOut.size() == 1,
             "every rank left out: the single ranks load:" + ids(p.onlyRanks));
    MP_CHECK(p.unloadedStops.empty(), "and no stop is dimmed");

    // Covering every rank together, though no single choice does.
    const mp::OrganModel bare = twoPerspectives(false);
    p = mp::planLoad(bare, {"rear"}, {}, {1, 2, 3});
    MP_CHECK(ids(p.onlyRanks) == " 1 2 3" && p.ranksLeftOut.empty(),
             "the front ranks with the rear perspective: the front loads:" + ids(p.onlyRanks));

    p = mp::planLoad(m, {}, {10}, {});
    MP_CHECK(ids(p.onlyRanks) == " 2 3 5 6 7" && p.unloadedStops.count(10) == 1,
             "a stop left out:" + ids(p.onlyRanks));

    MP_CHECK(!p.readsNothing, "and the rest is read");

    p = mp::planLoad(bare, {"rear"}, {10, 11, 12}, {});
    MP_CHECK(p.readsNothing && p.onlyRanks.empty() && ids(p.unloadedStops) == " 10 11 12",
             "every stop left out on an organ of nothing else: they stay out, and no rank is read:" +
                 ids(p.unloadedStops));

    p = mp::planLoad(bare, {}, {10, 11, 12}, {1});
    MP_CHECK(p.readsNothing && p.ranksLeftOut.empty(),
             "and the single ranks give way first, as ever");

    p = mp::planLoad(m, {}, {}, {99});
    MP_CHECK(p.onlyRanks.empty() && p.ranksLeftOut.empty(), "a rank this organ lacks counts for nothing");
  }
};
static LoadPlanTest g_loadPlan;

// Stops that play through pallets name no rank but the noise of their action;
// a coupler has no rank at all, and a tremulant swaps in recordings of its own.
class StopsThroughPalletsTest final : public mp::test::Test {
public:
  StopsThroughPalletsTest() : Test("functional.loader.stops-through-pallets", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (const mp::Id id : {1, 2, 3, 20, 21, 30}) {
      m.ranks[id].rankId = id;
      m.ranks[id].name = "Rank " + std::to_string(id);
    }
    const auto stop = [&m](mp::Id id, mp::Id rank, mp::Id tremmed, std::vector<mp::Id> behindPallets) {
      auto& s = m.stops[id];
      s.stopId = id;
      if (rank != 0) {
        s.ranks.emplace_back();
        s.ranks.back().rankId = rank;
        s.ranks.back().alternateRankId = tremmed;
      }
      s.palletRanks = std::move(behindPallets);
    };
    stop(10, 1, 0, {20, 21});
    stop(11, 2, 0, {21});
    stop(12, 3, 30, {});
    stop(13, 0, 0, {});

    auto p = mp::planLoad(m, {}, {10}, {});
    MP_CHECK(ids(p.onlyRanks) == " 2 3 21 30" && ids(p.unloadedStops) == " 10",
             "left out, its pipes stay out but for the rank another stop plays:" + ids(p.onlyRanks));
    p = mp::planLoad(m, {}, {12}, {});
    MP_CHECK(ids(p.onlyRanks) == " 1 2 20 21" && ids(p.unloadedStops) == " 12",
             "the tremulant's recordings go with their stop:" + ids(p.onlyRanks));
    p = mp::planLoad(m, {}, {13}, {});
    MP_CHECK(ids(p.onlyRanks) == " 1 2 3 20 21 30" && p.unloadedStops.empty() && !p.readsNothing,
             "a coupler has nothing to leave out, and works:" + ids(p.unloadedStops));
    p = mp::planLoad(m, {}, {}, {20, 21});
    MP_CHECK(ids(p.unloadedStops) == " 10 11", "the noises alone make no stop:" + ids(p.unloadedStops));
    p = mp::planLoad(m, {}, {}, {1, 2});
    MP_CHECK(p.unloadedStops.empty(), "and the pipes without them do:" + ids(p.unloadedStops));
  }
};
static StopsThroughPalletsTest g_stopsThroughPallets;

// Each rank's perspective, for the rank routing list's choices of a division
// and a perspective (#1341).
class PerspectiveByRankTest final : public mp::test::Test {
public:
  PerspectiveByRankTest() : Test("functional.loader.perspective-by-rank", Category::Functional) {}
  void run() override {
    const auto by = mp::perspectiveByRank(twoPerspectives(true));
    MP_CHECK(by.size() == 6, "six ranks have a perspective, the blower none: " + std::to_string(by.size()));
    MP_CHECK(by.count(1) && by.at(1) == "front" && by.count(5) && by.at(5) == "rear" && by.count(7) == 0,
             "the front's and the rear's");
    mp::OrganModel one;
    mp::Rank r;
    r.rankId = 1;
    r.name = "Principal 8";
    one.ranks[1] = r;
    MP_CHECK(mp::perspectiveByRank(one).empty(), "an organ recorded from one place: none");
  }
};
static PerspectiveByRankTest g_perspectiveByRank;

}  // namespace
