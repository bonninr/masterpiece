// Ranks by division and mic position (#1387): the grid's rows and columns,
// each cell's ranks, and a stop's ranks from every position.
#include "MpTest.h"

#include "../src/mp_core/Perspectives.h"
#include "../src/mp_core/RankMatrix.h"

class RankMatrixTest final : public mp::test::Test {
public:
  RankMatrixTest() : Test("functional.ui.rank-matrix", mp::test::Category::Functional) {}

  void run() override {
    // Two positions in two divisions, and a rank of one place only.
    auto m = mp::rankMatrix({{1, 0, "front"}, {2, 0, "rear"}, {3, 1, "front"}, {4, 1, "rear"}, {5, 1, "rear"}, {9, 2, ""}});
    MP_CHECK(m.useful(), "two positions make a grid");
    MP_CHECK((m.divisions == std::vector<int>{0, 1}), "a row for each division with positions");
    MP_CHECK((m.perspectives == std::vector<std::string>{"front", "rear"}), "a column for each position");
    MP_CHECK((m.ranks(1, "rear") == std::vector<mp::Id>{4, 5}), "a cell holds its division's ranks of that position");
    MP_CHECK(m.ranks(2, "front").empty(), "a rank of one place is in no cell");
    MP_CHECK(!mp::rankMatrix({{1, 0, "front"}, {2, 1, "front"}}).useful(), "one position makes no grid");

    // A slider for each division's position (Alessandria): the groups
    // "close", "close (1201)" and the like share one column per position.
    auto s = mp::rankMatrix({{1, 0, "close"}, {2, 0, "rear"}, {3, 1, "close (1201)"}, {4, 1, "rear (1202)"},
                             {5, 2, "close (1301)"}, {6, 2, "rear (1302)"}, {7, 2, "level (a)"}});
    MP_CHECK((s.perspectives == std::vector<std::string>{"close", "level (a)", "rear"}), "a column for each position");
    MP_CHECK((s.ranks(1, "close") == std::vector<mp::Id>{3}), "a division's own slider group in the position's column");
    MP_CHECK((s.ranks(2, "rear") == std::vector<mp::Id>{6}), "the third division's rear in the rear column");

    // Groups named by their sliders, with the division in the name: one
    // column per position all the same (JPIL04, D#1420).
    auto named = mp::rankMatrix({{1, 0, "pedale close"}, {2, 0, "pedale rear"}, {3, 1, "grande organo close"},
                                 {4, 1, "grande organo rear (1202)"}});
    MP_CHECK((named.perspectives == std::vector<std::string>{"close", "rear"}), "the position word alone heads a column");

    // Slider names with a word after the position: "03. AudioGroup Close
    // Level" and a division's own "Pedale Close Level" (Alessandria).
    auto levels = mp::rankMatrix({{1, 0, "03. audiogroup close level"}, {2, 0, "05. audiogroup rear level"},
                                  {3, 1, "pedale close level"}, {4, 1, "pedale rear level (1202)"},
                                  {5, 2, "grande organo front level"}, {6, 2, "close front level"}});
    MP_CHECK((levels.perspectives == std::vector<std::string>{"close", "close front level", "front", "rear"}),
             "the position word inside a slider's name heads a column; two positions keep the name whole");
    MP_CHECK((levels.ranks(1, "close") == std::vector<mp::Id>{3}), "a division's close slider in the close column");

    // The full set's windchest groups name the position in brackets, "1.
    // Pedale (Close)" and "Key action noises (Rear)" (Alessandria, #1722).
    auto chests = mp::rankMatrix({{1, 0, "1. pedale (close)"}, {2, 0, "1. pedale (front)"}, {3, 0, "1. pedale (rear)"},
                                  {4, 1, "2. grande organo (close)"}, {5, 1, "2. grande organo (rear)"},
                                  {6, -1, "key action noises (close)"}, {7, -1, "blower and ambient noise (rear)"}});
    MP_CHECK((chests.perspectives == std::vector<std::string>{"close", "front", "rear"}),
             "a position in brackets heads its column");
    MP_CHECK((chests.ranks(1, "rear") == std::vector<mp::Id>{5}), "a division's rear group in the rear column");
    MP_CHECK((chests.ranks(-1, "close") == std::vector<mp::Id>{6}), "the noises' close group in the close column");

    // Positions as the set's names give them, with their usual spellings.
    MP_CHECK(mp::perspectiveOf("Principal 8 Rear") == "rear", "Rear at the end");
    MP_CHECK(mp::perspectiveOf("Rear: Ped Octave 4") == "rear", "Rear as a prefix");
    MP_CHECK(mp::perspectiveOf("Difuse: 1. Principal 8") == "diffuse", "a misspelt Diffuse");
    MP_CHECK(mp::perspectiveOf("Trompette 8").empty(), "a stop's own name is no position");

    // One click for every position of a stop: its ranks, front and rear.
    mp::OrganModel model;
    auto& stop = model.stops[10];
    for (mp::Id r : {21, 22, 23}) {
      stop.ranks.push_back({});
      stop.ranks.back().rankId = r;
    }
    auto& other = model.stops[11];
    other.ranks.push_back({});
    other.ranks.back().rankId = 30;
    MP_CHECK((mp::stopSiblings(model, 22) == std::vector<mp::Id>{21, 22, 23}), "the stop's ranks from every position");
    MP_CHECK((mp::stopSiblings(model, 30) == std::vector<mp::Id>{30}), "a stop of one rank gives that rank");
    MP_CHECK((mp::stopSiblings(model, 99) == std::vector<mp::Id>{99}), "a rank of no stop gives itself");
    // With the recordings of its tremulant, and the ranks behind its pallets.
    stop.ranks.front().alternateRankId = 24;
    other.palletRanks = {31, 32};
    MP_CHECK((mp::stopSiblings(model, 22) == std::vector<mp::Id>{21, 22, 23, 24}) &&
                 (mp::stopSiblings(model, 24) == std::vector<mp::Id>{21, 22, 23, 24}),
             "and the tremulant's recordings");
    MP_CHECK((mp::stopSiblings(model, 31) == std::vector<mp::Id>{30, 31, 32}), "and the ranks its pallets open");
  }
};
static RankMatrixTest g_rankMatrix;
