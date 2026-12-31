// The organ editor in the main window: edit mode by mouse, keys and fields.
#include "MpTest.h"

#if defined(MP_TEST_HAS_EDITOR) && defined(MP_TEST_HAS_AUDIO)

#include "EditorTestOrgan.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_editor/Editor.h"
#include "../src/mp_editor/InstallEditor.h"
#include "../src/mp_editor/OrganFile.h"
#include "../src/mp_ui/Ui.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using mp::test::Category;
using mp::test::EditorFolder;
using mp::test::writeConsoleOrgan;

namespace {

using mp::Id;
using mp::editor::Editor;
using mp::editor::Thing;

Thing knob(Id id) { return {Thing::Kind::Picture, id}; }
Thing words(Id id) { return {Thing::Kind::Text, id}; }

// The main window with the test organ open in edit mode.
struct Window {
  EditorFolder folder;
  juce::File odf;
  mp::MasterpieceProcessor p;
  std::unique_ptr<mp::ui::MasterpieceEditor> window;
  Editor* editor = nullptr;

  explicit Window(const char* name) : folder(name), odf(writeConsoleOrgan(folder.dir)) {
    p.setOrgansFolder(folder.dir.getChildFile("Organs"));
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    mp::editor::install();
    window = std::make_unique<mp::ui::MasterpieceEditor>(p);
    window->setSize(1320, 760);
    window->organLoadedForTest();
    window->editForTest();
    editor = dynamic_cast<Editor*>(window->editToolForTest());
    MP_CHECK(editor != nullptr && editor->isOn(), "edit mode is on");
    editor->reopen = [this](const juce::File& organ) {
      MP_CHECK(p.loadOrgan(organ, 0, false).ok, "the saved organ opens");
      window->organLoadedForTest();
    };
  }
  mp::editor::EditSession& session() { return *editor->session(); }
  mp::editor::EditLayer& layer() { return editor->marks(); }
  mp::editor::Form& form() { return editor->paneForTest().form(); }
  const mp::ImageSetInstance& picture(Id id) { return *session().picture(id); }

  // A point of the page, on the layer.
  juce::Point<float> at(int x, int y) { return layer().getLocalPoint(&editor->console(), juce::Point<int>(x, y).toFloat()); }
  juce::MouseEvent event(juce::Point<float> now, juce::Point<float> down, int mods, int clicks = 1) {
    const auto t = juce::Time::getCurrentTime();
    return {juce::Desktop::getInstance().getMainMouseSource(), now, juce::ModifierKeys(mods), juce::MouseInputSource::defaultPressure, 0.0f, 0.0f, 0.0f, 0.0f,
            &layer(), &layer(), t, down, t, clicks, now.getDistanceFrom(down) > 3.0f};
  }
  static constexpr int kLeft = juce::ModifierKeys::leftButtonModifier;
  void click(int x, int y, int mods = 0) {
    layer().mouseDown(event(at(x, y), at(x, y), kLeft | mods));
    layer().mouseUp(event(at(x, y), at(x, y), mods));
  }
  void drag(int x, int y, int byX, int byY, int mods = juce::ModifierKeys::commandModifier) {
    // Ctrl keeps it from lining up with others; it is pressed after the
    // button, which marks.
    const auto from = at(x, y), to = at(x + byX, y + byY);
    layer().mouseDown(event(from, from, kLeft | (mods & juce::ModifierKeys::altModifier)));
    layer().mouseDrag(event((from + to) / 2.0f, from, kLeft | mods));
    layer().mouseDrag(event(to, from, kLeft | mods));
    layer().mouseUp(event(to, from, mods));
  }
  bool key(int code, int mods = 0, juce::juce_wchar text = 0) { return layer().keyPressed(juce::KeyPress(code, juce::ModifierKeys(mods), text)); }
  void type(const char* field, const char* text) {
    auto* f = dynamic_cast<juce::TextEditor*>(form().field(TRANS(field)));
    MP_CHECK(f != nullptr, std::string("the pane has the field ") + field);
    f->setText(text, false);
    f->onReturnKey();
  }
  juce::String shown(const char* field) {
    auto* f = dynamic_cast<juce::TextEditor*>(form().field(TRANS(field)));
    MP_CHECK(f != nullptr, std::string("the pane has the field ") + field);
    return f->getText();
  }
  void press(const char* button) {
    auto* b = dynamic_cast<juce::Button*>(form().field(TRANS(button)));
    MP_CHECK(b != nullptr && b->isEnabled(), std::string("the pane has the button ") + button);
    b->onClick();
  }
};

class EditorMouseTest final : public mp::test::Test {
public:
  EditorMouseTest() : Test("functional.editor.window", Category::Functional) {}
  void run() override {
    using M = juce::ModifierKeys;
    Window w("mp-editor-window");
    auto& s = w.session();
    MP_CHECK(w.editor->pane().isVisible() && w.editor->pane().getWidth() == 320 && w.layer().isVisible() && w.layer().getWidth() > 600, "the pane stands beside the console, the layer over it");
    MP_CHECK(w.shown("Name") == "Console", "with nothing marked the pane shows the page");

    // A click marks, and the engine's stop stays as it is.
    w.click(190, 125);
    MP_CHECK(w.editor->marked() == std::vector<Thing>{knob(32)} && !w.p.stopEngaged(902), "a click marks a knob and does not draw its stop");
    MP_CHECK(w.shown("Name") == "Principal 8" && w.shown("X") == "160" && w.shown("Y") == "100" && w.shown("Width") == "60" && w.shown("Height") == "50", "and the pane shows it");
    w.click(700, 500);
    MP_CHECK(w.editor->marked().empty(), "a click on the wood marks nothing");
    w.click(190, 170);
    MP_CHECK(w.editor->marked() == std::vector<Thing>{knob(32)}, "the name of a knob is the knob's");
    w.layer().mouseDoubleClick(w.event(w.at(190, 170), w.at(190, 170), Window::kLeft, 2));
    MP_CHECK(w.editor->marked() == std::vector<Thing>{words(52)} && w.shown("Text") == "Principal 8", "a double click takes the name itself");
    w.layer().mouseDoubleClick(w.event(w.at(700, 500), w.at(700, 500), Window::kLeft, 2));
    MP_CHECK(w.editor->marked() == std::vector<Thing>{knob(21)}, "and on the wood, the wood");

    // Dragged.
    w.drag(190, 125, 40, 60);
    MP_CHECK(w.picture(32).leftPx == 200 && w.picture(32).topPx == 160 && s.undoes() == "Move" && w.shown("X") == "200", "a knob is dragged");
    MP_CHECK(w.key('z', M::ctrlModifier) && w.picture(32).leftPx == 160 && w.shown("X") == "160", "and Ctrl+Z takes it back");
    MP_CHECK(w.key('y', M::ctrlModifier) && w.picture(32).leftPx == 200, "Ctrl+Y forward");
    w.drag(230, 185, -1000, 0);
    MP_CHECK(w.picture(32).leftPx == -52, "it cannot be lost beyond the edge");
    w.key('z', M::ctrlModifier);
    // Near the line of the others it goes to that line.
    w.drag(230, 185, 0, -57, 0);
    MP_CHECK(w.picture(32).topPx == 100 && w.picture(32).leftPx == 200, "near the others it stands in their line");
    w.key('z', M::ctrlModifier);
    w.key('z', M::ctrlModifier);
    MP_CHECK(!s.changed(), "all back");

    // Several.
    w.click(80, 125);
    w.click(190, 125, M::shiftModifier);
    MP_CHECK(w.editor->marked() == std::vector<Thing>({knob(31), knob(32)}), "Shift marks another");
    w.click(80, 125, M::shiftModifier);
    MP_CHECK(w.editor->marked() == std::vector<Thing>{knob(32)}, "or takes the mark away");
    w.drag(30, 80, 420, 60, 0);
    MP_CHECK(w.editor->marked() == std::vector<Thing>({knob(31), knob(32), knob(33), knob(34)}), "a box drawn round the knobs marks them");
    w.press("Delete");
    MP_CHECK(s.look()->stops.empty() && w.editor->marked().empty(), "Delete takes them away with their stops");
    w.key('z', M::ctrlModifier);
    MP_CHECK(s.look()->stops.size() == 4, "and one step brings them back");

    // Keys.
    w.click(190, 125);
    w.key(juce::KeyPress::rightKey);
    w.key(juce::KeyPress::rightKey);
    w.key(juce::KeyPress::downKey, M::shiftModifier);
    MP_CHECK(w.picture(32).leftPx == 162 && w.picture(32).topPx == 110, "the arrow keys move it, Shift by ten");
    w.key('z', M::ctrlModifier);
    MP_CHECK(!s.changed(), "in one step");

    // Sized by its corner, keeping its shape.
    w.drag(222, 152, 60, 10, 0);
    MP_CHECK(w.picture(32).widthPx == 120 && w.picture(32).heightPx == 100 && w.picture(32).leftPx == 160 && w.picture(32).topPx == 100,
             "a corner sizes it: " + std::to_string(w.picture(32).widthPx) + " x " + std::to_string(w.picture(32).heightPx));
    w.type("Width", "90");
    MP_CHECK(w.picture(32).widthPx == 90 && w.picture(32).heightPx == 100, "and so does its field");
    while (s.canUndo()) w.key('z', M::ctrlModifier);

    // Copied, by key and by the mouse with Alt.
    w.click(190, 125);
    w.key('d', M::ctrlModifier);
    MP_CHECK(w.editor->marked().size() == 1 && mp::isEditId(w.editor->marked()[0].id) && s.look()->stops.size() == 5, "Ctrl+D copies the stop and marks the copy");
    w.type("Name", "Second 8");
    const Id copy = w.editor->marked()[0].id;
    MP_CHECK(s.look()->stops.at(s.stopOf(copy)).name == "Second 8" && s.text(s.textsOf(copy).at(0))->text == "Second 8", "the pane renames it, with the text on the console");
    w.click(80, 125);
    w.drag(80, 125, 0, 300, M::altModifier | M::commandModifier);
    MP_CHECK(s.look()->stops.size() == 6 && w.picture(31).topPx == 100 && w.picture(w.editor->marked()[0].id).topPx == 400, "dragged with Alt a copy goes along");

    // Another division, by the list.
    auto* division = dynamic_cast<juce::ComboBox*>(w.form().field(TRANS("Division")));
    MP_CHECK(division != nullptr && division->getText() == "Pedal", "the stop's division");
    division->setSelectedItemIndex(2, juce::sendNotificationSync);
    MP_CHECK(s.look()->stops.at(s.stopOf(w.editor->marked()[0].id)).divisionId == 803, "is changed in the list");

    // A page of its own.
    w.editor->addPage();
    MP_CHECK(w.editor->console().pageCount() == 3 && w.editor->console().currentPage() == 2 && w.window->tabCountForTest() == 3 && w.shown("Name") == "Page 3",
             "a new page comes on show, with its tab");
    w.type("Name", "Echo");
    MP_CHECK(w.editor->console().pageName(2) == "Echo", "and gets a name");
    w.editor->addText();
    MP_CHECK(w.editor->marked().size() == 1 && w.editor->kindOf(w.editor->marked()[0]) == Editor::Kind::Text, "a text is put on it");
    w.type("Text", "Echo organ");
    MP_CHECK(s.text(w.editor->marked()[0].id)->text == "Echo organ", "and written");

    // Saved: the organ file opens in place of the set, still in edit mode.
    const bool couplers = !w.p.programCouplers();
    w.p.setProgramCouplers(couplers);
    w.p.saveSettings();
    bool saved = false;
    w.editor->saveAs("Mine", [&](bool ok) { saved = ok; });
    MP_CHECK(saved && w.editor->isOn() && !w.editor->isBusy() && !w.session().changed(), "it is saved");
    MP_CHECK(w.p.organModel().organName == "Mine" && w.p.stopList().size() == 6 && w.p.loadedOrganFile().getFileName() == "Mine.organ", "and open");
    MP_CHECK(w.p.programCouplers() == couplers, "with the settings of the organ under it");
    MP_CHECK(w.session().canUndo() && w.editor->console().pageCount() == 3, "and the steps before it still there");
    w.editor->leave({});
    MP_CHECK(!w.editor->isOn() && !w.editor->pane().isVisible() && w.editor->console().pageCount() == 3, "Done leaves edit mode at once, nothing is unsaved");
    w.window->editForTest();
    MP_CHECK(w.editor->isOn() && !w.session().changed() && !w.session().canUndo(), "and it opens again");
    w.click(190, 125);
    MP_CHECK(w.editor->marked() == std::vector<Thing>{knob(32)}, "on the same organ");

    // A change of the look alone is saved without loading the organ again.
    const auto load = w.editor->reopen;
    int loads = 0;
    w.editor->reopen = [&](const juce::File& organ) {
      ++loads;
      load(organ);
    };
    w.p.setStopEngaged(902, true);
    w.drag(190, 125, 0, 300);
    w.type("Name", "Montre 8");
    w.key('s', M::ctrlModifier);
    MP_CHECK(loads == 0 && !w.session().changed() && w.p.stopEngaged(902), "a move and a name are saved with the organ playing on");
    w.editor->leave({});
    const auto& shown = w.p.organModel();
    const auto& page = shown.displayPages.at(1).instances;
    const auto moved = std::find_if(page.begin(), page.end(), [](const mp::ImageSetInstance& i) { return i.instanceId == 32; });
    MP_CHECK(moved != page.end() && moved->topPx == 400 && shown.stops.at(902).name == "Montre 8", "and the open organ shows them");
    bool drawn = false;
    for (const auto& d : w.editor->console().drawn()) drawn |= d.id == 32 && d.bounds.getY() == 400;
    MP_CHECK(drawn, "on its console");
    MP_CHECK(w.p.loadOrgan(w.p.loadedOrganFile(), 0, false).ok && w.p.organModel().stops.at(902).name == "Montre 8", "as it does when it is opened again");
  }
};
static EditorMouseTest g_mouse;

}  // namespace

#endif  // MP_TEST_HAS_EDITOR && MP_TEST_HAS_AUDIO
