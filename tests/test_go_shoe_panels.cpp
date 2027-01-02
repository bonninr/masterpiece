// A swell shoe that a GrandOrgue set draws on several panels: every drawing
// moves with the pedal, and every drawing moves it. Only the first did, so
// the shoe on a set's simple screen stood still while the box moved (D#1721).
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"

#include <string>

namespace {

using mp::test::Category;

const std::string kSound =
    "[WindchestGroup001]\nName=W\nNumberOfEnclosures=1\nEnclosure001=1\n"
    "[Enclosure001]\nName=Recit\nAmpMinimumLevel=20\nMIDIInputNumber=1\n";
const std::string kManual =
    "[Rank001]\nName=P\nFirstMidiNoteNumber=36\nNumberOfLogicalPipes=1\nWindchestGroup=1\nPipe001=p.wav\n"
    "[Manual001]\nName=Recit\nNumberOfLogicalKeys=1\nNumberOfAccessibleKeys=1\n"
    "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfStops=1\nStop001=1\n"
    "[Stop001]\nName=Principal\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n";

// Panel000 is the main console, Panel001 the simple screen. The simple
// screen has fewer pictures of the shoe than the console.
std::string newerFormat() {
  return "[Organ]\nChurchName=Newer\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\nNumberOfWindchestGroups=1\n"
         "NumberOfEnclosures=1\nNumberOfPanels=1\n"
         "[Panel000]\nName=Main\nHasPedals=N\nNumberOfGUIElements=1\n"
         "[Panel000Element001]\nType=Enclosure\nEnclosure=1\nPositionX=20\nPositionY=30\n"
         "[Panel001]\nName=Simple screen\nHasPedals=N\nNumberOfGUIElements=1\n"
         "[Panel001Element001]\nType=Enclosure\nEnclosure=1\nPositionX=60\nPositionY=80\nBitmapCount=8\n" +
         kSound + kManual;
}

std::string olderFormat() {
  return "[Organ]\nChurchName=Older\nHasPedals=N\nNumberOfManuals=1\nNumberOfRanks=1\nNumberOfWindchestGroups=1\n"
         "NumberOfEnclosures=1\nNumberOfPanels=1\n" +
         kSound + "Displayed=Y\nPositionX=20\nPositionY=30\n" + kManual +
         "[Panel001]\nName=Simple screen\nHasPedals=N\nNumberOfManuals=0\nNumberOfEnclosures=1\nEnclosure001=1\n"
         "[Panel001Enclosure001]\nPositionX=60\nPositionY=80\n";
}

class GrandOrgueShoePanelsTest final : public mp::test::Test {
public:
  GrandOrgueShoePanelsTest() : Test("functional.grandorgue.shoe-on-every-panel", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-shoe-panels");
    for (const bool newer : {false, true}) {
      const std::string which = newer ? "newer format: " : "older format: ";
      dir.deleteRecursively();
      dir.createDirectory();
      const juce::File file = dir.getChildFile(newer ? "newer.organ" : "older.organ");
      file.replaceWithText(newer ? newerFormat() : olderFormat());
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(file);
      MP_CHECK(proc.loadOrgan(file, 0, true).ok, which + "the organ loads");
      const auto& model = proc.organModel();

      const mp::ContinuousControl* shoe = nullptr;
      for (const auto& [id, c] : model.continuousControls)
        if (c.imageSetInstanceId != 0) shoe = &c;
      MP_CHECK(shoe != nullptr, which + "the shoe is drawn");
      if (shoe == nullptr) continue;
      const mp::Id id = shoe->controlId;

      mp::ui::ConsoleView console(proc);
      console.rebuild();
      MP_CHECK(console.pageCount() == 2, which + "two panels, got " + std::to_string(console.pageCount()));
      const juce::Point<int> at[2] = {{20, 30}, {60, 80}};
      for (int page = 0; page < 2; ++page) {
        const std::string panel = which + "panel " + std::to_string(page + 1);
        console.setPage(page);
        const auto shoeTop = at[page] + juce::Point<int>(10, 6);
        const auto shoeBottom = at[page] + juce::Point<int>(10, 50);
        console.lookForChanges();

        // The pedal moves the picture.
        proc.setContinuousControl(id, 0);
        console.lookForChanges();
        const juce::Image shut = console.createComponentSnapshot(console.artworkBounds());
        proc.setContinuousControl(id, 127);
        MP_CHECK(console.lookForChanges(), panel + " sees the pedal move");
        const juce::Image open = console.createComponentSnapshot(console.artworkBounds());
        int changed = 0;
        for (int y = 0; y < std::min(shut.getHeight(), open.getHeight()); ++y)
          for (int x = 0; x < std::min(shut.getWidth(), open.getWidth()); ++x)
            if (shut.getPixelAt(x, y) != open.getPixelAt(x, y)) ++changed;
        MP_CHECK(changed > 20, panel + " draws the shoe open, " + std::to_string(changed) + " pixels changed");

        // The picture moves the pedal.
        proc.setContinuousControl(id, 64);
        console.lookForChanges();
        console.pressAt(shoeBottom, false);
        console.dragTo(shoeTop);
        console.releaseAt(shoeTop);
        const int up = proc.continuousControlValue(id);
        console.pressAt(shoeTop, false);
        console.dragTo(shoeBottom);
        console.releaseAt(shoeBottom);
        const int down = proc.continuousControlValue(id);
        MP_CHECK(up != down, panel + " moves the pedal, " + std::to_string(up) + " and " + std::to_string(down));
      }
      settings.deleteFile();
    }
    dir.deleteRecursively();
  }
};
GrandOrgueShoePanelsTest g_goShoePanels;

// A definition that counts no pictures for a shoe still loads.
class GrandOrgueShoeWithoutPicturesTest final : public mp::test::Test {
public:
  GrandOrgueShoeWithoutPicturesTest() : Test("functional.grandorgue.shoe-with-no-pictures", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-go-shoe-none");
    dir.deleteRecursively();
    dir.createDirectory();
    const juce::File file = dir.getChildFile("none.organ");
    file.replaceWithText(juce::String(newerFormat()).replace("BitmapCount=8", "BitmapCount=0"));
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(file);
    MP_CHECK(proc.loadOrgan(file, 0, true).ok, "the organ loads");
    int drawn = 0;
    for (const auto& [id, c] : proc.organModel().continuousControls) drawn += c.imageSetInstanceId != 0 ? 1 : 0;
    MP_CHECK(drawn == 1, "and its shoe is drawn, got " + std::to_string(drawn));
    settings.deleteFile();
    dir.deleteRecursively();
  }
};
GrandOrgueShoeWithoutPicturesTest g_goShoeWithoutPictures;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
