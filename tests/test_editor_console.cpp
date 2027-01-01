// The library behind the organ editor: what a stop's name says, and the page
// of a new organ.
#include "MpTest.h"

#if defined(MP_TEST_HAS_EDITOR)

#include "../src/mp_editor/console/Layout.h"
#include "../src/mp_editor/console/Naming.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <utility>

using mp::test::Category;
using namespace mp::editor::console;

namespace {

class EditorNamesTest final : public mp::test::Test {
public:
  EditorNamesTest() : Test("functional.editor.stop-names", Category::Functional) {}
  void run() override {
    const std::pair<const char*, const char*> families[] = {
        {"Principal 8", "principal"}, {"Montre 8'", "principal"}, {"Prestant 4", "principal"}, {"Gedackt 8", "flute"},
        {"Fl\xC3\xBBte harmonique 8", "flute"}, {"Bourdon 16", "flute"}, {"Viola da Gamba 8", "string"}, {"Voix c\xC3\xA9leste 8", "string"},
        {"Trompette 8", "reed"}, {"Voce umana 8", "principal"}, {"Vox humana 8", "reed"}, {"Posaune 16", "reed"},
        {"Mixtur 4 fach", "mixture"}, {"Fourniture V", "mixture"}};
    for (const auto& [name, family] : families) MP_CHECK(familyOf(name) == family, std::string(name) + " is a " + family + ": " + familyOf(name));
    const std::pair<const char*, const char*> lengths[] = {
        {"Principal 8'", "8"}, {"Nasard 2 2/3", "2 2/3"}, {"Subbass 16 ft", "16"}, {"Tierce 1 3/5'", "1 3/5"}, {"Mixtur IV", ""}};
    for (const auto& [name, f] : lengths) MP_CHECK(footageIn(name) == f, std::string(name) + " says " + f + ": " + footageIn(name));
    MP_CHECK(nameWithoutFootage("Principal 8'") == "Principal", "a name without its footage: " + nameWithoutFootage("Principal 8'"));
    MP_CHECK(std::abs(feet("2 2/3") - 2.6667) < 0.001, "2 2/3 in feet");
    MP_CHECK(plainLetters("Fl\xC3\xBBte C\xC3\x89LESTE") == "flute celeste", "small letters without accents");
  }
};
EditorNamesTest g_editorNames;

class EditorNewPageTest final : public mp::test::Test {
public:
  EditorNewPageTest() : Test("functional.editor.new-page", Category::Functional) {}
  void run() override {
    int round = 0;
    for (const int stops : {3, 20, 60, 120})
      for (const int manuals : {1, 2, 3, 5, 6}) {
        Organ o = Organ::make("Page", manuals);
        MP_CHECK(o.manuals() == manuals && static_cast<int>(o.couplers().size()) == manuals * (manuals + 1) / 2, "its manuals and their couplers");
        for (int i = 0; i < stops; ++i) o.stops.push_back({i + 1, 1 + i % (manuals + 1), "Principal 8", "principal", "8"});
        for (auto& d : o.divisions) d.enclosed = d.id == manuals + 1, d.tremulant = !d.pedal;
        const std::string best = fittingStyle(o);
        for (const char* style : {"ivory", "round"}) {
          const Layout l = layOut(o, style);
          const std::string label = std::to_string(stops) + " stops, " + std::to_string(manuals) + " manuals, " + style;
          const Box page{0, 0, l.width, l.height};
          int outside = 0, over = 0;
          for (size_t i = 0; i < l.controls.size(); ++i) {
            const Box& a = l.controls[i].box;
            outside += a.inside(page) ? 0 : 1;
            for (size_t j = i + 1; j < l.controls.size(); ++j) over += a.overlaps(l.controls[j].box) ? 1 : 0;
            over += std::any_of(l.keys.begin(), l.keys.end(), [&a](const ConsoleKey& k) { return a.overlaps(k.box); }) ? 1 : 0;
          }
          for (const ConsoleKey& k : l.keys) outside += k.box.inside(page) ? 0 : 1;
          MP_CHECK(outside == 0, label + ": everything on the page, " + std::to_string(outside) + " out");
          MP_CHECK(over == 0, label + ": nothing over anything else, " + std::to_string(over));
          // The keyboards in the middle, the stops at both sides of them.
          int first = l.width, last = 0, within = 0, drawn = 0;
          for (const ConsoleKey& k : l.keys) first = std::min(first, k.box.x), last = std::max(last, k.box.right());
          for (const Control& k : l.controls)
            if (k.what == Control::What::Stop) ++drawn, within += k.box.right() > first && k.box.x < last ? 1 : 0;
          MP_CHECK(first < last && std::abs(first + last - l.width) <= 40, label + ": the keyboards in the middle");
          MP_CHECK(within == 0, label + ": the stops beside them");
          if (style == best) MP_CHECK(l.leftOut == 0 && drawn == stops, label + ": all of it fits, " + std::to_string(l.leftOut) + " left out");
        }
        MP_CHECK(stops > 3 || best == "ivory", std::to_string(stops) + " stops look best as " + best);
        std::printf("    %d stops, %d manuals: %s\n", stops, manuals, best.c_str());
        round += best == "round" ? 1 : 0;
      }
    MP_CHECK(round > 0, "where the ivory knobs get too small, the round ones take over");
  }
};
EditorNewPageTest g_editorNewPage;

}  // namespace

#endif  // MP_TEST_HAS_EDITOR
