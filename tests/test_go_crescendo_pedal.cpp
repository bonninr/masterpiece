// GrandOrgue's crescendo pedal placed on a panel, the setter element "Swell":
// the player's crescendo, drawn on every console that has it and moved from
// each. The swell shoes, drawn on several consoles too, follow the same way.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganModel.h"

#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"
#endif

#include <cstdlib>
#include <set>
#include <string>

namespace {

using mp::test::Category;

const char* const kSound =
    "[WindchestGroup001]\nName=Main\nNumberOfEnclosures=1\nEnclosure001=1\n"
    "[Manual001]\nName=Great\nNumberOfLogicalKeys=3\nFirstAccessibleKeyMIDINoteNumber=36\n"
    "NumberOfAccessibleKeys=3\nNumberOfStops=2\nStop001=1\nStop002=2\n"
    "[Stop001]\nName=Principal 8\nNumberOfLogicalPipes=2\nNumberOfAccessiblePipes=2\n"
    "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\nPipe001=P\\036.wav\nPipe002=P\\037.wav\n"
    "[Stop002]\nName=Octave 4\nNumberOfLogicalPipes=2\nNumberOfAccessiblePipes=2\n"
    "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\nPipe001=O\\036.wav\nPipe002=O\\037.wav\n";

std::string frames(const std::string& name, int count) {
  std::string s = "BitmapCount=" + std::to_string(count) + "\n";
  for (int i = 1; i <= count; ++i) {
    const std::string n = std::to_string(i);
    s += "Bitmap" + std::string(3 - n.size(), '0') + n + "=" + name + n + ".png\n";
  }
  return s;
}

// The older format: SetterElementNNN on the main console, PanelNNNSetter-
// ElementNNN on the others. Two consoles with pictures, a third without.
std::string olderFormat() {
  const std::string panel = "HasPedals=N\nNumberOfManuals=0\nNumberOfSetterElements=1\nNumberOfEnclosures=1\nEnclosure001=1\n";
  return "[Organ]\nChurchName=Older\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
         "NumberOfEnclosures=1\nNumberOfSetterElements=1\nNumberOfPanels=2\n"
         "[Enclosure001]\nName=Swell box\nDisplayed=Y\nPositionX=10\nPositionY=10\nWidth=20\nHeight=80\n" + frames("red", 4) +
         "[SetterElement001]\nType=Swell\nDispLabelText=\nPositionX=100\nPositionY=10\nWidth=40\nHeight=120\n"
         "TextRectWidth=40\nTextRectHeight=20\nMouseRectTop=20\nMouseRectHeight=100\n" + frames("dark", 101) +
         "[Panel001]\nName=Light\n" + panel +
         "[Panel001Enclosure001]\nPositionX=10\nPositionY=10\nWidth=20\nHeight=80\n" + frames("lightred", 8) +
         "[Panel001SetterElement001]\nType=Swell\nPositionX=100\nPositionY=10\nWidth=40\nHeight=120\n" + frames("light", 16) +
         "[Panel002]\nName=Plain\n" + panel +
         "[Panel002Enclosure001]\nPositionX=10\nPositionY=10\n"
         "[Panel002SetterElement001]\nType=Swell\nPositionX=100\nPositionY=10\nWidth=60\nHeight=150\n" + kSound;
}

// The newer format: PanelNNNElementNNN, the main console being Panel000.
std::string newerFormat() {
  return std::string("[Organ]\nChurchName=Newer\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\n"
                     "NumberOfEnclosures=1\nNumberOfPanels=1\n"
                     "[Enclosure001]\nName=Swell box\n"
                     "[Panel000]\nName=Main\nHasPedals=N\nNumberOfGUIElements=1\n"
                     "[Panel000Element001]\nType=Swell\nPositionX=5\nPositionY=6\n") +
         frames("a", 32) +
         "[Panel001]\nName=Second\nHasPedals=N\nNumberOfGUIElements=1\n"
         "[Panel001Element001]\nType=Swell\nPositionX=7\nPositionY=8\n" + kSound;
}

mp::OrganModel load(const std::string& organ) {
  const mp::GrandOrgueImportReport rep = mp::convertGrandOrgueText(organ);
  MP_CHECK(rep.ok, "the GrandOrgue definition converts: " + rep.error);
  mp::OdfLoader loader;
  mp::OrganModel model;
  mp::OdfDiagnostics diag;
  mp::OdfLoader::Options options;
  MP_CHECK(loader.loadFromXmlString(rep.xml, "crescendo.organ", options, model, diag), "it loads");
  return model;
}

const mp::ImageSetInstance* instanceOf(const mp::OrganModel& m, mp::Id id) {
  for (const auto& [page, p] : m.displayPages)
    for (const auto& i : p.instances)
      if (i.instanceId == id) return &i;
  return nullptr;
}

class GrandOrgueCrescendoPedalTest final : public mp::test::Test {
public:
  GrandOrgueCrescendoPedalTest() : Test("functional.grandorgue.crescendo-pedal", Category::Functional) {}

  void run() override {
    {
      const auto m = load(olderFormat());
      const auto it = m.continuousControls.find(mp::kPlayerCrescendoControlId);
      MP_CHECK(it != m.continuousControls.end(), "older format: the crescendo is a control");
      if (it == m.continuousControls.end()) return;
      const auto& c = it->second;
      MP_CHECK(c.clickable && c.defaultValue == 0 && c.imageSetInstanceId != 0, "drawn, clickable, closed");
      MP_CHECK(c.displays.size() == 3, "on three consoles, got " + std::to_string(c.displays.size()));
      if (c.displays.size() != 3) return;
      MP_CHECK(!c.displays[0].levelColumn && !c.displays[1].levelColumn && c.displays[2].levelColumn,
               "its pictures where the set gives them, a level column where not");
      MP_CHECK(c.displays[2].widthPx == 60 && c.displays[2].heightPx == 150, "the column has the size stated");
      MP_CHECK(c.displays[0].textWidth == 40 && c.displays[0].textHeight == 20, "the percentage in the text's box");
      const size_t bands[2] = {101, 16};
      for (size_t i = 0; i < 2; ++i) {
        const auto* inst = instanceOf(m, c.displays[i].instanceId);
        MP_CHECK(inst != nullptr, "its instance is on a page");
        if (inst == nullptr) return;
        const auto stages = m.continuousControlStages.find(inst->imageSetId);
        MP_CHECK(stages != m.continuousControlStages.end() && stages->second.size() == bands[i] &&
                     stages->second.back().highestValue == 127,
                 "a band for each picture of each console");
      }
      size_t shoes = 0;
      for (const auto& [id, s] : m.continuousControls)
        if (id != mp::kPlayerCrescendoControlId && s.displays.size() == 3) {
          ++shoes;
          for (const auto& d : s.displays) {
            const auto* inst = instanceOf(m, d.instanceId);
            MP_CHECK(inst != nullptr && m.continuousControlStages.count(inst->imageSetId) == 1,
                     "the swell shoe has its bands on every console");
          }
        }
      MP_CHECK(shoes == 1, "the swell shoe is on all three consoles");
    }
    {
      const auto m = load(newerFormat());
      const auto it = m.continuousControls.find(mp::kPlayerCrescendoControlId);
      MP_CHECK(it != m.continuousControls.end() && it->second.displays.size() == 2 &&
                   !it->second.displays[0].levelColumn && it->second.displays[1].levelColumn,
               "newer format: on both panels, pictures and column");
    }
#ifdef MP_TEST_HAS_AUDIO
    runOnConsole();
#endif
  }

#ifdef MP_TEST_HAS_AUDIO
  static juce::Image shotOf(mp::ui::ConsoleView& console) {
    return console.createComponentSnapshot(console.getLocalBounds(), true, 1.0f);
  }

  void runOnConsole() {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-crescendo-pedal");
    root.deleteRecursively();
    root.createDirectory();
    const juce::File before = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    // Every picture the size stated, its shade telling the frame: red for the
    // first console, blue for the second.
    const auto picture = [&](const juce::String& name, int w, int h, juce::Colour colour) {
      juce::Image img(juce::Image::RGB, w, h, true);
      img.clear(img.getBounds(), colour);
      juce::FileOutputStream s(root.getChildFile(name));
      juce::PNGImageFormat().writeImageToStream(img, s);
    };
    for (int i = 1; i <= 101; ++i)
      picture("dark" + juce::String(i) + ".png", 40, 120, juce::Colour(static_cast<juce::uint8>(100 + i), 0, 0));
    for (int i = 1; i <= 16; ++i)
      picture("light" + juce::String(i) + ".png", 40, 120, juce::Colour(0, 0, static_cast<juce::uint8>(100 + i)));
    for (int i = 1; i <= 4; ++i)
      picture("red" + juce::String(i) + ".png", 20, 80, juce::Colour(0, static_cast<juce::uint8>(100 + i), 0));
    for (int i = 1; i <= 8; ++i)
      picture("lightred" + juce::String(i) + ".png", 20, 80, juce::Colour(0, static_cast<juce::uint8>(150 + i), 0));
    const juce::File file = root.getChildFile("crescendo.organ");
    file.replaceWithText(olderFormat());
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
      const mp::Id pedal = proc.playerCrescendoControl();
      MP_CHECK(pedal == mp::kPlayerCrescendoControlId, "the pedal drawn is the player's crescendo");
      MP_CHECK(proc.continuousControlValue(pedal) == 0 && proc.playerCrescendoStep() == 0, "closed at load");

      mp::Id octave = 0, shoe = 0;
      for (const auto& [id, s] : proc.organModel().stops)
        if (s.name.find("Octave") != std::string::npos) octave = id;
      for (const auto& [id, c] : proc.organModel().continuousControls)
        if (id != pedal && c.displays.size() == 3) shoe = id;
      MP_CHECK(octave != 0, "the Octave");
      MP_CHECK(shoe != 0, "the swell shoe");
      proc.gotoCrescendoStep(16);
      proc.setStopEngaged(octave, true);
      MP_CHECK(proc.storeIntoTarget(), "step 16 set");
      proc.setStopEngaged(octave, false);
      proc.setContinuousControl(pedal, 0);
      std::set<int> steps;
      for (int v = 0; v <= 127; ++v) {
        proc.setContinuousControl(pedal, v);
        steps.insert(proc.playerCrescendoStep());
      }
      MP_CHECK(steps.size() == 33 && *steps.rbegin() == 32, "closed and 32 steps over the travel");
      MP_CHECK(proc.stopEngaged(octave), "open: the Octave added");
      proc.setContinuousControl(pedal, 0);
      MP_CHECK(!proc.stopEngaged(octave), "closed: the Octave retired");

      mp::ui::ConsoleView console(proc);
      for (int page = 0; page < 3; ++page) {
        console.setPage(page);
        const std::string on = "console " + std::to_string(page + 1);
        proc.setContinuousControl(pedal, 0);
        proc.setContinuousControl(shoe, 0);
        const auto closed = shotOf(console);
        proc.setContinuousControl(pedal, 127);
        proc.setContinuousControl(shoe, 127);
        const auto open = shotOf(console);
        // Low in each picture, clear of the percentage; mid-column on the
        // third, where the fill stands or does not.
        const juce::Point<int> at = page == 2 ? juce::Point<int>(130, 120) : juce::Point<int>(120, 100);
        MP_CHECK(closed.getPixelAt(at.x, at.y) != open.getPixelAt(at.x, at.y), on + " shows the crescendo move");
        bool shoeMoved = false;
        for (int y = 15; y < 65 && !shoeMoved; ++y)
          for (int x = 12; x < 28 && !shoeMoved; ++x) shoeMoved = closed.getPixelAt(x, y) != open.getPixelAt(x, y);
        MP_CHECK(shoeMoved, on + " shows the swell shoe move");
        bool percentMoved = false;
        for (int y = 10; y < 70 && !percentMoved; ++y)
          for (int x = 100; x < 160 && !percentMoved; ++x)
            percentMoved = page == 2 && closed.getPixelAt(x, y) != open.getPixelAt(x, y);
        MP_CHECK(page != 2 || percentMoved, on + ": the percentage changes");

        proc.setContinuousControl(pedal, 0);
        console.pressAt({at.x, at.y}, true);
        console.dragTo({at.x, at.y - 60});
        console.releaseAt({at.x, at.y - 60});
        MP_CHECK(proc.continuousControlValue(pedal) > 20, on + ": dragging up opens the crescendo");

        // A click takes it there: the foot, the middle and the top of the
        // travel drawn.
        const int foot = page == 0 ? 128 : page == 1 ? 128 : 156, head = page == 0 ? 32 : page == 1 ? 12 : 73;
        const auto click = [&](int y) {
          console.pressAt({at.x, y}, true);
          console.releaseAt({at.x, y});
          return proc.continuousControlValue(pedal);
        };
        const int middle = click((foot + head) / 2);
        MP_CHECK(middle > 58 && middle < 69, on + ": a click half way up, got " + std::to_string(middle));
        MP_CHECK(click(head) == 127, on + ": a click at the top opens it");
        MP_CHECK(click(foot) == 0, on + ": a click at the foot closes it");

        // The wheel, a step a notch, and not elsewhere on the console.
        MP_CHECK(console.wheelAt(at, 0.2f, false) && proc.playerCrescendoStep() == 1, on + ": a notch up");
        MP_CHECK(console.wheelAt(at, 0.2f, false) && proc.playerCrescendoStep() == 2, on + ": another");
        MP_CHECK(console.wheelAt(at, -0.2f, false) && proc.playerCrescendoStep() == 1, on + ": a notch down");
        MP_CHECK(console.wheelAt(at, 0.06f, true) && proc.playerCrescendoStep() == 1 &&
                     console.wheelAt(at, 0.06f, true) && proc.playerCrescendoStep() == 2,
                 on + ": small moves of a touchpad add up");
        MP_CHECK(!console.wheelAt({80, 200}, 0.2f, false) && proc.playerCrescendoStep() == 2,
                 on + ": the wheel beside them is left alone");

        // The swell shoe, 80 high on the first two consoles, the same way.
        proc.setContinuousControl(shoe, 64);
        MP_CHECK(console.wheelAt({20, 40}, 0.2f, false) && proc.continuousControlValue(shoe) == 68 &&
                     console.wheelAt({20, 40}, -0.2f, false) && proc.continuousControlValue(shoe) == 64 &&
                     proc.playerCrescendoStep() == 2,
                 on + ": the wheel over the swell shoe moves it alone");
        console.pressAt({20, 11}, true);
        console.releaseAt({20, 11});
        MP_CHECK(proc.continuousControlValue(shoe) == 127, on + ": a click at the top opens the swell shoe");
        if (page < 2) {
          console.pressAt({20, 89}, true);
          console.releaseAt({20, 89});
          MP_CHECK(proc.continuousControlValue(shoe) == 0, on + ": a click at its foot closes it");
        }
        if (page == 0) {
          // A finger held on it opens its menu; one that lifts moves it.
          proc.setContinuousControl(pedal, 0);
          console.setTouchInput(true, false);
          console.pressAt({at.x, head}, true);
          MP_CHECK(proc.continuousControlValue(pedal) == 0, "a finger down leaves the crescendo");
          console.releaseAt({at.x, head});
          MP_CHECK(proc.continuousControlValue(pedal) == 127, "and moves it as it lifts");
          console.setTouchInput(false);
        }
      }
      if (const char* dir = std::getenv("MP_SHOTS")) {
        proc.setContinuousControl(pedal, 64);
        const juce::File out(juce::String::fromUTF8(dir));
        out.createDirectory();
        juce::FileOutputStream s(out.getChildFile("go-crescendo-column.png"));
        juce::PNGImageFormat().writeImageToStream(shotOf(console), s);
      }
    }
    mp::setDataFolder(before);
    root.deleteRecursively();
  }
#endif
};
GrandOrgueCrescendoPedalTest g_grandOrgueCrescendoPedal;

}  // namespace
