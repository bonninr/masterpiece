// Scoped pistons in the player's own combinations (D#1653): each has a scope,
// the controls it may move, and a registration of those controls. A press
// moves the scope's controls and leaves every other control alone. Show
// scope draws the scope; one scope serves every level. Kept in the
// combination set file, with a label per row of ten.
#include "MpTest.h"

#include "../src/mp_control/PlayerCombinations.h"

#include <set>

using mp::test::Category;

namespace {

using PC = mp::PlayerCombinations;

PC::Element stop(mp::Id id) {
  PC::Element e;
  e.id = id;
  e.name = "stop " + std::to_string(id);
  return e;
}

struct Organ {
  std::set<mp::Id> drawn;
  PC::Reader reader() const {
    return [this](const PC::Element& e) { return drawn.count(e.id) != 0; };
  }
  void apply(const std::vector<PC::Change>& changes) {
    for (const auto& c : changes) {
      if (c.engage) drawn.insert(c.id);
      else drawn.erase(c.id);
    }
  }
};

class ScopedPistonsTest final : public mp::test::Test {
public:
  ScopedPistonsTest() : Test("functional.combinations.scoped-pistons", Category::Functional) {}

  void run() override {
    PC pc;
    pc.reset({stop(1), stop(2), stop(3), stop(4), stop(5)}, {});
    Organ organ;
    std::vector<PC::Change> out;

    MP_CHECK(PC::kMaxScoped == 100 && PC::kScopedPerRow == 10, "a hundred scoped pistons, ten to a row");
    MP_CHECK(pc.scopedCount() == 0, "none shown until the player asks");
    MP_CHECK(!pc.scopeSet(1) && !pc.scopedSet(1), "a scoped piston has no scope at first");
    organ.drawn = {1, 2};
    MP_CHECK(!pc.captureScoped(1, organ.reader()), "Set on a piston with no scope stores nothing");
    pc.recallScoped(1, out);
    MP_CHECK(out.empty(), "and a press does nothing");

    // Set scope with 2, 3 and 4 drawn.
    organ.drawn = {2, 3, 4};
    MP_CHECK(pc.setScope(1, organ.reader()), "Set scope stores what is drawn as the scope");
    MP_CHECK(pc.scopeSet(1) && !pc.scopedSet(1), "a scope without a registration yet");
    MP_CHECK(pc.inScope(1, 1) && !pc.inScope(1, 0) && !pc.inScope(1, 4), "the scope is what was drawn");

    // Set with 1, 2 and 5 drawn: only 2 is in the scope.
    organ.drawn = {1, 2, 5};
    MP_CHECK(pc.captureScoped(1, organ.reader()), "Set stores the registration");
    MP_CHECK(pc.scopedSet(1) && pc.scopedLit(1), "the piston is set and lit");

    // Another registration: the press moves 2, 3 and 4 only.
    organ.drawn = {1, 3, 4, 5};
    out.clear();
    pc.recallScoped(1, out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{1, 2, 5}), "a press moves the scope's controls only");
    MP_CHECK(out.size() == 3, "one change per control of the scope");

    // Show scope: the scope drawn, every other control off.
    out.clear();
    pc.drawScope(1, out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{2, 3, 4}), "Show scope draws the scope alone");

    // Copy a scope: shown, then Set scope on another piston.
    MP_CHECK(pc.setScope(2, organ.reader()), "a shown scope is stored into another piston");
    MP_CHECK(pc.inScope(2, 1) && pc.inScope(2, 2) && pc.inScope(2, 3) && !pc.inScope(2, 0), "the copy is the same scope");

    // A smaller scope drops what the registration held outside it.
    organ.drawn = {3};
    pc.setScope(1, organ.reader());
    organ.drawn = {};
    out.clear();
    pc.recallScoped(1, out);
    organ.apply(out);
    MP_CHECK(organ.drawn.empty() && out.size() == 1, "the new scope moves stop 3 alone");

    // A hand-drawn change unlights it; a general unlights it.
    pc.lightScoped(1);
    pc.registrationMoved(5);
    MP_CHECK(!pc.scopedLit(1), "a hand-drawn change unlights it");
    pc.lightScoped(1);
    pc.lightGeneral(1);
    MP_CHECK(!pc.scopedLit(1), "a general unlights it");
    // One scoped piston lit at a time: the next one pressed unlights it (#1730).
    pc.lightScoped(1);
    pc.lightScoped(2);
    MP_CHECK(!pc.scopedLit(1) && pc.scopedLit(2), "a second scoped piston unlights the first");
    pc.lightGeneral(1);

    // The file: count, scopes, registrations, row labels.
    pc.setScopedCount(20);
    pc.setScopedRowName(0, "  Swell\nreeds ");
    MP_CHECK(pc.scopedRowName(0) == "Swell reeds", "a row label is one line, trimmed");
    organ.drawn = {2, 4};
    pc.setScope(3, organ.reader());
    pc.captureScoped(3, organ.reader());
    const std::string text = pc.toText();
    PC back;
    back.reset({stop(1), stop(2), stop(3), stop(4), stop(5)}, {});
    MP_CHECK(back.fromText(text), "the file reads back");
    MP_CHECK(back.scopedCount() == 20, "with the count");
    MP_CHECK(back.scopeSet(1) && back.scopeSet(2) && back.scopedSet(3) && !back.scopeSet(4), "the scopes read back");
    MP_CHECK(back.scopedRowName(0) == "Swell reeds", "and the row label");
    organ.drawn = {1};
    out.clear();
    back.recallScoped(3, out);
    organ.apply(out);
    MP_CHECK((organ.drawn == std::set<mp::Id>{1, 2, 4}), "with the registration");

    back.clearScoped(3);
    MP_CHECK(!back.scopeSet(3) && !back.scopedSet(3), "a scoped piston is emptied");
    back.clearAll();
    MP_CHECK(!back.scopeSet(1) && back.scopedCount() == 0 && back.scopedRowName(0).empty(),
             "clearing the set clears the scoped pistons");
  }
};

ScopedPistonsTest g_scopedPistons;

} // namespace
