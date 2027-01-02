// The score panel over a change of organ, before a score is open, and with a
// file that cannot be written.
#ifdef MP_TEST_HAS_SCORE

#include "MpTest.h"

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/ScorePanel.h"
#include "../src/mp_ui/Ui.h"

#include <string>
#include <vector>

namespace {

using mp::test::Category;

struct Manual {
  int id;
  const char* name;
  int place;  // 0: the definition gives none
};

// An organ of keyboards alone, for a console without its samples.
juce::File organOf(const juce::File& folder, const char* name, int uniqueId, const std::vector<Manual>& manuals) {
  juce::String keyboards, divisions, actions;
  for (const auto& m : manuals) {
    keyboards << "<Keyboard><KeyboardID>" << m.id << "</KeyboardID><Name>" << m.name << "</Name>";
    if (m.place > 0)
      keyboards << "<DefaultInputOutputKeyboardAsgnCode>" << m.place << "</DefaultInputOutputKeyboardAsgnCode>";
    keyboards << "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36"
                 "</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>";
    divisions << "<Division><DivisionID>" << 800 + m.id << "</DivisionID><Name>" << m.name << "</Name></Division>";
    actions << "<KeyAction><SourceKeyboardID>" << m.id
            << "</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>"
            << 800 + m.id << "</DestDivisionID><ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
            << "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>";
  }
  const auto defs = folder.getChildFile(name).getChildFile("OrganDefinitions");
  defs.createDirectory();
  const auto odf = defs.getChildFile(juce::String(name) + ".Organ_Hauptwerk_xml");
  odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\"><ObjectList ObjectType=\"_General\">"
                      "<_General><Identification_Name>" +
                      juce::String(name) + "</Identification_Name><Identification_UniqueOrganID>" +
                      juce::String(uniqueId) +
                      "</Identification_UniqueOrganID></_General></ObjectList><ObjectList ObjectType=\"Keyboard\">" +
                      keyboards + "</ObjectList><ObjectList ObjectType=\"Division\">" + divisions +
                      "</ObjectList><ObjectList ObjectType=\"KeyAction\">" + actions + "</ObjectList></Hauptwerk>");
  return odf;
}

// One staff, a whole note a measure.
std::string threeMeasures() {
  std::string s =
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><score-partwise version=\"3.1\"><part-list><score-part id=\"P1\">"
      "<part-name>Right</part-name></score-part></part-list><part id=\"P1\">";
  const char steps[] = {'C', 'D', 'E'};
  for (int i = 0; i < 3; ++i) {
    s += "<measure number=\"" + std::to_string(i + 1) + "\">";
    if (i == 0)
      s += "<attributes><divisions>1</divisions><key><fifths>0</fifths></key><time><beats>4</beats><beat-type>4"
           "</beat-type></time><clef><sign>G</sign><line>2</line></clef></attributes>";
    s += std::string("<note><pitch><step>") + steps[i] +
         "</step><octave>5</octave></pitch><duration>4</duration><type>whole</type></note></measure>";
  }
  return s + "</part></score-partwise>";
}

mp::ui::ScorePanel* scoreIn(juce::Component& in) {
  for (auto* c : in.getChildren()) {
    if (auto* score = dynamic_cast<mp::ui::ScorePanel*>(c)) return score;
    if (auto* deeper = scoreIn(*c)) return deeper;
  }
  return nullptr;
}

// A data folder of the test's own, with the score fonts in it.
struct OwnData {
  juce::File folder, previous;
  explicit OwnData(const char* name)
      : folder(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)), previous(mp::dataFolder()) {
    folder.deleteRecursively();
    folder.createDirectory();
    mp::setDataFolder(folder);
  }
  ~OwnData() {
    mp::setDataFolder(previous);
    folder.deleteRecursively();
  }
};

class ScoreOtherOrganTest final : public mp::test::Test {
public:
  ScoreOtherOrganTest() : Test("functional.score.other-organ", Category::Functional) {}
  void run() override {
    juce::ScopedJuceInitialiser_GUI gui;
    const OwnData data("mp-score-other-organ");
    // The same three keyboards at other places; two of them; one with none.
    const auto first = organOf(data.folder, "first", 7183, {{11, "Pedal", 1}, {12, "Great", 2}, {13, "Swell", 3}});
    const auto turned = organOf(data.folder, "turned", 7184, {{11, "Swell", 3}, {12, "Pedal", 1}, {13, "Great", 2}});
    const auto small = organOf(data.folder, "small", 7185, {{11, "Pedal", 1}, {12, "Great", 2}});
    const auto plain = organOf(data.folder, "plain", 7186, {{21, "Manual", 0}});

    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(first, 0, true).ok, "the first organ loads");
    mp::ui::MasterpieceEditor editor(proc);
    editor.setSize(1200, 700);
    editor.organLoadedForTest();
    editor.chooseViewItemForTest(16);
    auto* panel = scoreIn(editor);
    MP_CHECK(panel != nullptr, "the score's page opens");
    if (panel == nullptr) return;

    // Presses of the console's buttons with no score open.
    proc.queueScoreCommand(static_cast<int>(mp::ScoreCommandId::PlayStop));
    proc.queueScoreCommand(static_cast<int>(mp::ScoreCommandId::Forward));
    const std::string xml = threeMeasures();
    MP_CHECK(panel->openData(juce::MemoryBlock(xml.data(), xml.size()), "three.musicxml"), "the score opens");
    panel->takeConsoleCommands();
    MP_CHECK(!panel->playing(), "a press from before does not start it");
    panel->stop();
    panel->setStart(0);

    const auto load = [&](const juce::File& odf) {
      const bool ok = proc.loadOrgan(odf, 0, true).ok;
      if (ok) editor.organLoadedForTest();
      return ok;
    };
    const auto staff = [panel] { return std::to_string(panel->keyboardForStaff(1)); };
    const auto kept = [panel](const char* line) { return panel->settingsText().find(line) != std::string::npos; };

    panel->setKeyboardForStaff(1, 13);
    MP_CHECK(kept("staff 1 3 0"), "the staff plays the third manual: " + panel->settingsText());
    const int reg = panel->addMark(mp::ScoreMark::Kind::Registration, "mpn1");
    MP_CHECK(reg >= 0 && panel->currentRegistration() == reg, "a registration, set now");

    MP_CHECK(load(turned), "the organ with its manuals turned round loads");
    MP_CHECK(panel->keyboardForStaff(1) == 11, "the staff plays its third manual, 11, got " + staff());
    MP_CHECK(panel->currentRegistration() == -1, "and nothing of the score is set on it");

    MP_CHECK(load(small), "the organ of one manual and pedal loads");
    MP_CHECK(panel->keyboardForStaff(1) == 12, "the staff plays its manual, 12, got " + staff());
    MP_CHECK(kept("staff 1 3 0"), "and the third one is kept for the next organ: " + panel->settingsText());
    panel->setMuted(1, true);
    MP_CHECK(kept("staff 1 3 1"), "muted too: " + panel->settingsText());
    panel->setMuted(1, false);
    panel->applySettings(panel->settingsText());
    MP_CHECK(kept("staff 1 3 0"), "and as the file is opened here again: " + panel->settingsText());

    MP_CHECK(load(first) && panel->keyboardForStaff(1) == 13, "back on the first, 13, got " + staff());

    // A keyboard the definition gives no place.
    MP_CHECK(load(plain), "the organ with no places loads");
    panel->setKeyboardForStaff(1, 21);
    MP_CHECK(panel->keyboardForStaff(1) == 21, "the staff plays its keyboard, 21, got " + staff());
    MP_CHECK(!kept("staff 1 0"), "which is not written as none: " + panel->settingsText());
    const int change = panel->addMark(mp::ScoreMark::Kind::Manuals, "mpn2");
    MP_CHECK(change >= 0 && panel->keyboardForStaffAt(1, 1.0e6) == 21,
             "a manual change there keeps it, got " + std::to_string(panel->keyboardForStaffAt(1, 1.0e6)));
    panel->setMarkKeyboardForStaff(change, 1, 21);
    MP_CHECK(panel->keyboardForStaffAt(1, 1.0e6) == 21,
             "and so does choosing it, got " + std::to_string(panel->keyboardForStaffAt(1, 1.0e6)));
    panel->setMarkKeyboardForStaff(change, 1, 0);
    MP_CHECK(panel->keyboardForStaffAt(1, 1.0e6) == 0, "None is none");
  }
};
static ScoreOtherOrganTest g_scoreOtherOrgan;

class ScoreUnwrittenTest final : public mp::test::Test {
public:
  ScoreUnwrittenTest() : Test("functional.score.unwritten-marks", Category::Functional) {}
  void run() override {
    juce::ScopedJuceInitialiser_GUI gui;
    const OwnData data("mp-score-unwritten");
    const auto away = data.folder.getChildFile("stick");
    away.createDirectory();
    const auto file = away.getChildFile("three.musicxml");
    file.replaceWithText(threeMeasures());
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    mp::ui::ScorePanel panel(proc);
    panel.setSize(900, 700);
    MP_CHECK(panel.openFile(file), "the score opens");
    int told = 0;
    panel.onUnwritten = [&told] { ++told; };
    const auto wait = [] {
      for (int i = 0; i < 30; ++i) {
        juce::Thread::sleep(50);
        juce::Timer::callPendingTimersSynchronously();
      }
    };
    MP_CHECK(panel.addMark(mp::ScoreMark::Kind::Jump, "mpn2") == 0, "a jump mark");
    wait();
    MP_CHECK(file.loadFileAsString().contains("masterpiece-jump"), "the mark is in the file");
    MP_CHECK(told == 0, "with nothing to tell");
    away.deleteRecursively();
    MP_CHECK(panel.addMark(mp::ScoreMark::Kind::Jump, "mpn3") == 1, "another, with the disk taken out");
    wait();
    MP_CHECK(told == 1, "the player is told");
    panel.setMarkText(1, "Coda");
    wait();
    MP_CHECK(told == 1, "and once is enough");
  }
};
static ScoreUnwrittenTest g_scoreUnwritten;

// Ctrl+Z with the mark still under the mouse.
class ScoreDragAndUndoTest final : public mp::test::Test {
public:
  ScoreDragAndUndoTest() : Test("functional.score.drag-and-undo", Category::Functional) {}
  void run() override {
    juce::ScopedJuceInitialiser_GUI gui;
    const OwnData data("mp-score-drag");
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    mp::ui::ScorePanel panel(proc);
    panel.setSize(900, 700);
    const std::string xml = threeMeasures();
    MP_CHECK(panel.openData(juce::MemoryBlock(xml.data(), xml.size()), "three.musicxml"), "the score opens");
    MP_CHECK(panel.addMark(mp::ScoreMark::Kind::Jump, "mpn1") == 0, "a jump mark");
    panel.render();
    const auto from = panel.markBounds(0).getCentre();
    const auto to = panel.notePosition("mpn3");
    MP_CHECK(!panel.markBounds(0).isEmpty() && to.x >= 0, "the mark and the third note are on the page");
    const auto now = juce::Time::getCurrentTime();
    const auto at = [&](juce::Point<float> p) {
      return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                              juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 1.0f, 0.0f, 0.0f, 0.0f, 0.0f,
                              &panel, &panel, now, from, now, 1, true);
    };
    panel.mouseDown(at(from));
    panel.mouseDrag(at(to));
    MP_CHECK(panel.undo() && panel.marks().empty(), "the mark is taken back while it is dragged");
    panel.mouseUp(at(to));
    MP_CHECK(panel.marks().empty(), "and letting go leaves the score as it is");
  }
};
static ScoreDragAndUndoTest g_scoreDragAndUndo;

}  // namespace

#endif  // MP_TEST_HAS_SCORE
