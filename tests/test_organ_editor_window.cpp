// The organ editor in the main window: edit mode by mouse, keys and fields.
#include "MpTest.h"

#if defined(MP_TEST_HAS_EDITOR) && defined(MP_TEST_HAS_AUDIO)

#include "EditorTestOrgan.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/OrganExtension.h"
#include "../src/mp_editor/Editor.h"
#include "../src/mp_editor/Harmonics.h"
#include "../src/mp_editor/InstallEditor.h"
#include "../src/mp_editor/Library.h"
#include "../src/mp_editor/OrganFile.h"
#include "../src/mp_ui/Ui.h"

#include <algorithm>
#include <optional>
#include <string>
#include <vector>

using mp::test::Category;
using mp::test::EditorFolder;
using mp::test::Heard;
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

  explicit Window(const char* name, const mp::test::ConsoleOrgan& organ = {}) : folder(name), odf(writeConsoleOrgan(folder.dir, organ)) {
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
  Heard hear(int blocks) {
    Heard h;
    for (int b = 0; b < blocks; ++b) {
      juce::AudioBuffer<float> buf(2, 256);
      buf.clear();
      juce::MidiBuffer m;
      p.processBlock(buf, m);
      h.take(buf);
    }
    return h;
  }
  float block() { return hear(1).peak; }
  juce::Slider& slider(const char* field) {
    auto* f = dynamic_cast<juce::Slider*>(form().field(TRANS(field)));
    MP_CHECK(f != nullptr, std::string("the pane has the slider ") + field);
    return *f;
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
    MP_CHECK(w.key('z', M::commandModifier) && w.picture(32).leftPx == 160 && w.shown("X") == "160", "and Ctrl+Z takes it back");
    MP_CHECK(w.key('y', M::commandModifier) && w.picture(32).leftPx == 200, "Ctrl+Y forward");
    w.drag(230, 185, -1000, 0);
    MP_CHECK(w.picture(32).leftPx == -52, "it cannot be lost beyond the edge");
    w.key('z', M::commandModifier);
    // Near the line of the others it goes to that line.
    w.drag(230, 185, 0, -57, 0);
    MP_CHECK(w.picture(32).topPx == 100 && w.picture(32).leftPx == 200, "near the others it stands in their line");
    w.key('z', M::commandModifier);
    w.key('z', M::commandModifier);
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
    w.key('z', M::commandModifier);
    MP_CHECK(s.look()->stops.size() == 4, "and one step brings them back");

    // Keys.
    w.click(190, 125);
    w.key(juce::KeyPress::rightKey);
    w.key(juce::KeyPress::rightKey);
    w.key(juce::KeyPress::downKey, M::shiftModifier);
    MP_CHECK(w.picture(32).leftPx == 162 && w.picture(32).topPx == 110, "the arrow keys move it, Shift by ten");
    w.key('z', M::commandModifier);
    MP_CHECK(!s.changed(), "in one step");

    // Sized by its corner, keeping its shape.
    w.drag(222, 152, 60, 10, 0);
    MP_CHECK(w.picture(32).widthPx == 120 && w.picture(32).heightPx == 100 && w.picture(32).leftPx == 160 && w.picture(32).topPx == 100,
             "a corner sizes it: " + std::to_string(w.picture(32).widthPx) + " x " + std::to_string(w.picture(32).heightPx));
    w.type("Width", "90");
    MP_CHECK(w.picture(32).widthPx == 90 && w.picture(32).heightPx == 100, "and so does its field");
    while (s.canUndo()) w.key('z', M::commandModifier);

    // Copied, by key and by the mouse with Alt.
    w.click(190, 125);
    w.key('d', M::commandModifier);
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
    w.key('s', M::commandModifier);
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

// What a knob looks like: the organ's own pictures, and the program's.
class EditorPictureTest final : public mp::test::Test {
public:
  EditorPictureTest() : Test("functional.editor.pictures", Category::Functional) {}
  void run() override {
    using M = juce::ModifierKeys;
    Window w("mp-editor-pictures");
    auto& s = w.session();
    const auto folderOf = [&] { return juce::File(juce::String(s.folder())); };
    const auto files = [&] { return folderOf().getChildFile("console").getNumberOfChildFiles(juce::File::findFiles); };
    w.click(190, 125);
    const auto before = w.layer().boundsOf(knob(32));
    w.press("Picture");
    for (const char* style : {"Ivory", "Ringed", "Round", "Tab", "Tablet", "Piston"}) MP_CHECK(w.form().field(TRANS(style)) != nullptr, std::string("the library has ") + style);
    MP_CHECK(w.form().field(TRANS("Shoe")) == nullptr && w.form().field(TRANS("Letters")) == nullptr, "and for a knob no shoe");
    // Whether a stop is drawn is seen from afar.
    using mp::editor::Library;
    Library library;
    for (const auto& style : Library::styles(Library::For::Switch)) {
      if (style.id == "piston") continue;  // it goes out again
      mp::editor::Art a;
      a.style = style.id, a.name = "Principal 8", a.width = style.width, a.height = style.height;
      const auto light = [&](bool on) {
        const auto image = library.preview(a, on);
        const auto r = image.getBounds().withSizeKeepingCentre(image.getWidth() / 3, image.getHeight() / 3);
        double sum = 0.0;
        for (int y = r.getY(); y < r.getBottom(); ++y)
          for (int x = r.getX(); x < r.getRight(); ++x) sum += image.getPixelAt(x, y).getPerceivedBrightness();
        return sum / std::max(1, r.getWidth() * r.getHeight());
      };
      const double off = light(false), on = light(true);
      MP_CHECK(off > 0.2 && on > 1.1 * off, style.id + " is brighter when drawn: " + std::to_string(off) + " and " + std::to_string(on));
    }

    w.press("Ivory");
    auto art = w.editor->artOf(32);
    MP_CHECK(art && art->style == "ivory" && art->name == "Principal 8" && s.undoes() == "Picture" && !s.soundsOther(), "a knob of the library bears the stop's name");
    MP_CHECK(files() == 2 && s.edits().images.size() == 1, "its two pictures are beside the organ file: " + std::to_string(files()));
    const auto now = w.layer().boundsOf(knob(32));
    const auto whole = w.layer().wholeFor(knob(32), now);
    MP_CHECK(std::abs(now.getCentreX() - before.getCentreX()) <= 1 && std::abs(now.getCentreY() - before.getCentreY()) <= 1 && now.getWidth() == art->width && whole.getWidth() > now.getWidth(),
             "it stands where the other one stood, with its stem and shadow round it: " + now.toString().toStdString() + " in " + whole.toString().toStdString());
    MP_CHECK(s.text(52) == nullptr, "the text beside it is not needed any more");
    MP_CHECK(w.form().field(TRANS("Letters")) != nullptr && w.shown("Letters") == "Principal 8", "and now has letters and a colour");

    // The name goes onto the picture; its size and its colour too.
    const auto first = s.edits().images.begin()->second.files[0];
    w.press("Back");
    w.type("Name", "Montre 8");
    MP_CHECK(w.editor->artOf(32)->name == "Montre 8" && s.edits().images.size() == 1 && s.edits().images.begin()->second.files[0] != first && files() == 4, "another name, another picture");
    w.key('z', M::commandModifier);
    MP_CHECK(w.editor->artOf(32)->name == "Principal 8" && s.edits().images.begin()->second.files[0] == first && s.look()->stops.at(902).name == "Principal 8", "one step takes both back");
    w.type("Width", "90");
    w.type("Height", "90");
    art = w.editor->artOf(32);
    MP_CHECK(art->width == 90 && art->height == 90 && w.layer().boundsOf(knob(32)).getWidth() == 90 && s.picture(32)->widthPx == 90 + 2 * 22, "a larger knob is made at that size");
    w.press("Picture");
    w.type("Letters", "Pr. 8");
    MP_CHECK(w.editor->artOf(32)->text == "Pr. 8" && s.look()->stops.at(902).name == "Principal 8", "it may bear other letters than the stop's name");
    w.type("Letters", "");
    MP_CHECK(!w.editor->artOf(32)->text, "or the name again");
    w.press("Tablet");
    art = w.editor->artOf(32);
    MP_CHECK(art->style == "tablet" && art->width > art->height && w.layer().boundsOf(knob(32)).getWidth() == art->width, "a tablet has a shape of its own");

    // A copy has the picture until it gets a name.
    w.press("Back");
    w.key('d', M::commandModifier);
    const Id copy = w.editor->marked()[0].id;
    MP_CHECK(w.editor->artOf(copy) && s.edits().images.size() == 1, "a copy shares the picture");
    w.type("Name", "Second 8");
    MP_CHECK(w.editor->artOf(copy)->name == "Second 8" && w.editor->artOf(32)->name == "Principal 8" && s.edits().images.size() == 2, "until it has a name of its own");
    w.key(juce::KeyPress::deleteKey);
    MP_CHECK(s.edits().images.size() == 1, "gone, its picture is not in the file any more");

    // The organ's own again, with the text beside it.
    const auto own = s.pictures(32);
    MP_CHECK(own.size() == 1 && own[0].image == 11 && own[0].on == 2 && own[0].off == 1 && own[0].used == 7, "the organ's own knobs are offered, and none of the library's");
    w.editor->dress({32}, own[0]);
    MP_CHECK(!w.editor->artOf(32) && s.edits().images.empty() && w.layer().boundsOf(knob(32)).getWidth() == 60 && s.textsOf(32).size() == 1 && s.text(s.textsOf(32)[0])->text == "Principal 8",
             "a knob like the others, its name written as on them");

    // A shoe, and wood.
    w.click(640, 460);
    w.press("Picture");
    w.press("Shoe");
    MP_CHECK(w.editor->artOf(39) && s.edits().images.begin()->second.files.size() == 18, "a shoe has a picture for each stage");
    const auto frame = [&](int value) {
      w.p.setControlValue(5, value);
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer m;
      for (int i = 0; i < 40; ++i) w.p.processBlock(buf, m);
      const auto at = w.layer().boundsOf(knob(39));
      return w.editor->console().createComponentSnapshot(w.editor->console().getLocalBounds(), false).getClippedImage(at).createCopy();
    };
    const auto shut = frame(0), open = frame(127);
    int unlike = 0;
    for (int y = 0; y < shut.getHeight(); ++y)
      for (int x = 0; x < shut.getWidth(); ++x) unlike += shut.getPixelAt(x, y) != open.getPixelAt(x, y) ? 1 : 0;
    MP_CHECK(unlike > shut.getWidth() * shut.getHeight() / 10, "which follows it: " + std::to_string(unlike) + " pixels");
    w.editor->addPicture();
    const Id wood = w.editor->marked()[0].id;
    MP_CHECK(w.editor->artOf(wood) && w.form().field(TRANS("Wood") + " 3") != nullptr && s.picture(wood)->tiles(), "a piece of wood is put on the page");
    for (const auto& in : s.look()->displayPages.at(1).instances)
      if (s.switchOf(in.instanceId) == 0 && s.controlOf(in.instanceId) == 0) MP_CHECK(in.layer <= s.picture(wood)->layer, "over the page's own pictures");
    w.form();
    dynamic_cast<juce::Button&>(*w.form().field(TRANS("Wood") + " 3")).onClick();
    MP_CHECK(w.editor->artOf(wood)->style == "wood3" && w.layer().boundsOf(knob(wood)).getWidth() == 200, "of the kind that is chosen");

    // Saved, the pictures go along, and those of steps taken back do not stay.
    w.click(190, 125);
    w.press("Picture");
    w.press("Round");
    bool saved = false;
    w.editor->saveAs("Pictures", [&](bool ok) { saved = ok; });
    MP_CHECK(saved && files() == 18 + 2 + 1, "the saved organ has the pictures it needs: " + std::to_string(files()));
    MP_CHECK(w.editor->artOf(32) && w.editor->artOf(32)->style == "round" && w.editor->artOf(39), "and they are the library's still");
    w.press("Tab");
    w.key('z', M::commandModifier);
    MP_CHECK(files() == 18 + 4 + 1, "one tried out is there for the undo");
    w.editor->leave({});
    const auto left = w.p.loadedOrganFile().getSiblingFile("console").getNumberOfChildFiles(juce::File::findFiles);
    MP_CHECK(left == 18 + 2 + 1, "and goes with the editor: " + std::to_string(left));

    // The console plays while the editor is open.
    w.window->editForTest();
    w.editor->setPlaying(true);
    bool mine = false, others = false;
    w.layer().getInterceptsMouseClicks(mine, others);
    MP_CHECK(!mine && w.editor->marked().empty(), "with Play the clicks go to the console");
    w.editor->leave({});
    w.window->editForTest();
    w.layer().getInterceptsMouseClicks(mine, others);
    MP_CHECK(mine, "and edit mode begins with editing");
  }
};
static EditorPictureTest g_pictures;

// A list done with waits for the next message. At the end of the program none
// comes: the list goes with the window, while there is still a screen.
class EditorListGoesTest final : public mp::test::Test {
public:
  EditorListGoesTest() : Test("functional.editor.list-goes", Category::Functional) {}
  void run() override {
    juce::Component::SafePointer<juce::Component> list;
    {
      Window w("mp-editor-list");
      w.click(190, 125);
      MP_CHECK(w.editor->added(23), "the list of stops opens");
      auto& pane = w.editor->paneForTest();
      list = pane.chooser();
      pane.chose();
      MP_CHECK(pane.chooser() == nullptr && list != nullptr && !list->isVisible(), "closed, and kept for the one that asked");
    }
    MP_CHECK(list == nullptr, "gone with the window");
  }
};
static EditorListGoesTest g_listGoes;

// Panels, stops and ranks from the list beside the console, and the sound of
// what the program makes by itself.
class EditorPanelsTest final : public mp::test::Test {
public:
  EditorPanelsTest() : Test("functional.editor.panels", Category::Functional) {}
  void run() override {
    Window w("mp-editor-panels");
    auto& s = w.session();
    auto& pane = w.editor->paneForTest();
    const int pages = w.editor->console().pageCount();

    // The organ's own stops are there in every build.
    w.click(190, 125);
    MP_CHECK(w.editor->added(23) && pane.chooser() != nullptr, "the list of stops");
    pane.chooser()->search("flute");
    MP_CHECK(pane.chooser()->rows() >= 1 && pane.chooser()->rowText(0) == "Flute 8, Swell, This organ", "its own come first: " + pane.chooser()->rowText(0).toStdString());
    pane.chooser()->pick({0});
    pane.chooser()->add();
    MP_CHECK(pane.chooser() == nullptr && w.editor->marked().size() == 1 && s.look()->stops.size() == 5, "a stop more, with its knob marked");
    const Id flute = s.stopOf(w.editor->marked()[0].id);
    MP_CHECK(s.look()->stops.at(flute).divisionId == 802 && s.look()->stops.at(flute).name == "Flute 8" && s.parts(flute).size() == 1 && s.edits().ranks.empty(),
             "in the division of the knob that was marked, on the same pipes");
    const auto place = w.layer().boundsOf(w.editor->marked()[0]);
    MP_CHECK(place.getWidth() == 60 && place.getHeight() == 50 && s.textsOf(w.editor->marked()[0].id).size() == 1, "with a knob like it");
    for (const auto& in : s.look()->displayPages.at(1).instances)
      if (s.switchOf(in.instanceId) != 0 && in.instanceId != w.editor->marked()[0].id)
        MP_CHECK(!w.layer().boundsOf(knob(in.instanceId)).intersects(place), "in a free place: " + place.toString().toStdString());
    w.editor->undo();
    MP_CHECK(s.look()->stops.size() == 4 && !s.changed(), "one step");

    if (w.p.extension() == nullptr || w.p.extension()->readyPanels().empty()) return;  // a build without them
    w.layer().mark({});
    MP_CHECK(w.editor->added(24) && pane.chooser()->rows() == 59, "the ready panels, and an empty one: " + std::to_string(pane.chooser()->rows()));
    pane.chooser()->search("dutch hoofdwerk");
    MP_CHECK(pane.chooser()->rows() == 1 && pane.chooser()->rowText(0) == "Hoofdwerk, Dutch Baroque, 11 stops", pane.chooser()->rowText(0).toStdString());
    pane.chooser()->add();
    MP_CHECK(pane.chooser() == nullptr && w.editor->console().pageCount() == pages + 1 && w.editor->console().currentPage() == pages && s.look()->stops.size() == 15,
             "a page with its eleven stops, on show");
    const auto page = s.look()->displayPages.at(w.editor->page());
    std::vector<juce::Rectangle<int>> knobs;
    for (const auto& in : page.instances)
      if (s.stopOf(in.instanceId) != 0) knobs.push_back(w.layer().boundsOf(knob(in.instanceId)));
    bool apart = knobs.size() == 11;
    for (size_t i = 0; i < knobs.size(); ++i) {
      apart = apart && juce::Rectangle<int>(0, 0, 800, 600).contains(knobs[i]);
      for (size_t k = 0; k < i; ++k) apart = apart && !knobs[i].intersects(knobs[k]);
    }
    MP_CHECK(apart, "every knob in a place of its own on it");
    MP_CHECK(!s.undoes().empty(), "a step");

    // All of them voiced at once.
    std::vector<Thing> all;
    for (const auto& in : page.instances)
      if (s.stopOf(in.instanceId) != 0) all.push_back(knob(in.instanceId));
    w.layer().mark(all);
    size_t ranks = 0;
    const auto saying = [&](const char* key, const std::string& value) {
      size_t n = 0;
      ranks = 0;
      for (const auto& t : all)
        for (const auto& p : s.parts(s.stopOf(t.id))) {
          const auto* v = mp::recipeValue(p.made.recipe, key);
          ++ranks;
          n += v != nullptr && *v == value ? 1 : 0;
        }
      return n;
    };
    w.press("Sound");
    w.slider("Brightness").setValue(1.5, juce::sendNotificationSync);
    MP_CHECK(saying("TiltDb", "1.50") == ranks && ranks >= 11, "every rank of the panel is brighter: " + std::to_string(saying("TiltDb", "1.50")) + " of " + std::to_string(ranks));
    auto* style = dynamic_cast<juce::ComboBox*>(w.form().field(TRANS("Style")));
    MP_CHECK(style != nullptr && style->getText() == "Dutch" && w.form().field(TRANS("Rank")) == nullptr, "the style is the same for all of them");
    style->setText("English", juce::sendNotificationSync);
    MP_CHECK(saying("Style", "english") == ranks, "and another one is put into all: " + std::to_string(saying("Style", "english")));
    w.editor->undo();
    w.editor->undo();
    MP_CHECK(saying("TiltDb", "1.50") == 0 && saying("Style", "dutch") == ranks, "two steps");
    w.press("Back");
    w.layer().mark({});
    w.editor->undo();
    MP_CHECK(s.look()->stops.size() == 4 && w.editor->console().pageCount() == pages && !s.changed(), "one step back takes all of it");
    w.editor->redo();
    MP_CHECK(s.look()->stops.size() == 15 && w.editor->console().pageCount() == pages + 1, "and one brings it again");

    // Its sound, on a knob of it.
    w.window->showConsolePageOf(page.pageId);
    Id first = 0;
    for (const auto& in : page.instances)
      if (first == 0 && s.stopOf(in.instanceId) != 0) first = in.instanceId;
    w.layer().mark({knob(first)});
    const Id stop = s.stopOf(first);
    w.press("Sound");
    auto* bright = dynamic_cast<juce::Slider*>(w.form().field(TRANS("Brightness")));
    MP_CHECK(bright != nullptr, "the sound has a slider for the brightness");
    bright->setValue(1.5, juce::sendNotificationSync);
    bright->setValue(2.0, juce::sendNotificationSync);
    MP_CHECK(*mp::recipeValue(s.parts(stop)[0].made.recipe, "TiltDb") == "2.00", "it goes into the recipe");
    // What the pipe is made of, drawn.
    const auto* drawn = dynamic_cast<mp::editor::Harmonics*>(w.form().field("Harmonics"));
    MP_CHECK(drawn != nullptr && drawn->tone().harmonicsDb.size() > 4, "the harmonics are drawn");
    const double pitch = drawn->tone().hz, second = drawn->tone().harmonicsDb[1] - drawn->tone().harmonicsDb[0];
    bright->setValue(-4.0, juce::sendNotificationSync);
    MP_CHECK(std::abs(drawn->tone().harmonicsDb[1] - drawn->tone().harmonicsDb[0] - second + 6.0) < 0.2, "and follow the slider: " + std::to_string(second) + " dB, " + std::to_string(drawn->tone().harmonicsDb[1] - drawn->tone().harmonicsDb[0]));
    w.type("Key", "C5");
    MP_CHECK(std::abs(drawn->tone().hz / pitch - 2.0) < 0.01, "and the key: " + std::to_string(pitch) + " Hz, " + std::to_string(drawn->tone().hz));
    w.type("Key", "C4");
    auto* pipes = dynamic_cast<juce::ComboBox*>(w.form().field(TRANS("Footage")));
    MP_CHECK(pipes != nullptr && pipes->getNumItems() > 10, "and a list for the footage");
    pipes->setText("4'", juce::sendNotificationSync);
    MP_CHECK(*mp::recipeValue(s.parts(stop)[0].made.recipe, "Footage") == "4", "which goes there as well");
    w.press("Back");

    // One rank more, a mixture's three.
    w.press("Add rank");
    MP_CHECK(pane.chooser() != nullptr && pane.chooser()->what() == mp::editor::Chooser::What::Rank, "the list again, for a rank");
    pane.chooser()->search("mixtuur");
    MP_CHECK(pane.chooser()->rows() > 0, "with mixtures");
    pane.chooser()->pick({0});
    pane.chooser()->add();
    MP_CHECK(pane.chooser() == nullptr && s.parts(stop).size() >= 2 && s.stopOf(w.editor->marked().at(0).id) == stop, "the stop has the ranks of both");

    // Saved, all of it plays.
    bool ended = false;
    w.editor->saveAs("Panels", [&](bool ok) { ended = ok; });
    MP_CHECK(ended && w.p.stopList().size() == 15 && w.editor->isOn() && !s.changed(), "saved and open again");
    int sounding = 0;
    for (const auto& [id, one] : w.p.organModel().stops) {
      if (one.divisionId != 802 || id < 1000) continue;
      w.p.setStopEngaged(id, true);
      for (int b = 0; b < 8; ++b) w.block();
      w.p.pressKeyDirect(702, 72, true);
      float peak = 0.0f;
      for (int b = 0; b < 60; ++b) peak = std::max(peak, w.block());
      w.p.pressKeyDirect(702, 72, false);
      w.p.setStopEngaged(id, false);
      for (int b = 0; b < 400; ++b) w.block();
      sounding += peak > 1e-4f ? 1 : 0;
    }
    MP_CHECK(sounding == 11, "every stop of the panel sounds: " + std::to_string(sounding));
  }
};
static EditorPanelsTest g_panels;

// The marked stops alone on a key, while they are worked on.
class EditorListenTest final : public mp::test::Test {
public:
  EditorListenTest() : Test("functional.editor.listen", Category::Functional) {}

  void run() override {
    Window w("mp-editor-listen");
    auto& s = w.session();
    const double c = 261.6256;
    // After what rang before has died away.
    const auto now = [&] {
      w.hear(150);
      return w.hear(60);
    };
    const auto says = [](const Heard& h) { return std::to_string(h.at(261.6256)) + " " + std::to_string(h.at(523.2511)) + " " + std::to_string(h.at(1046.5023)); };
    w.p.setStopEngaged(902, true);
    w.hear(8);
    w.p.pressKeyDirect(702, 60, true);
    const auto own = now();
    w.p.pressKeyDirect(702, 60, false);
    w.p.setStopEngaged(902, false);
    const float rest = now().peak;
    MP_CHECK(own.at(c) > 0.01 && rest < 1e-4f, "the Principal by its knob: " + says(own) + ", and then nothing: " + std::to_string(rest));

    w.layer().mark({knob(32)});
    MP_CHECK(w.shown("Key") == "C4" && !w.editor->isListening(), "a key to sound it at");
    w.press("Test note");
    auto h = now();
    MP_CHECK(w.editor->isListening() && !w.p.stopEngaged(902) && std::abs(h.at(c) / own.at(c) - 1.0) < 0.02, "the same with the test note, and no stop drawn: " + says(h));
    w.layer().mark({knob(33)});
    h = now();
    MP_CHECK(w.editor->isListening() && h.at(c) < 0.02 * own.at(c) && h.at(2.0 * c) > 0.5 * own.at(c), "it goes on to the Octave: " + says(h));
    w.layer().mark({knob(32), knob(33)});
    h = now();
    MP_CHECK(std::abs(h.at(c) / own.at(c) - 1.0) < 0.02 && h.at(2.0 * c) > own.at(2.0 * c) + 0.5 * own.at(c), "or to both of them: " + says(h));

    // Every edit is heard on it.
    w.layer().mark({knob(32)});
    w.type("Key", "C5");
    h = now();
    MP_CHECK(w.p.testNoteKey() == 72 && h.at(c) < 0.02 * own.at(c) && std::abs(h.at(2.0 * c) / own.at(c) - 1.0) < 0.05, "another key: " + says(h));
    w.type("Key", "60");
    w.slider("Level").setValue(-20.0, juce::sendNotificationSync);
    h = now();
    MP_CHECK(std::abs(h.at(c) / own.at(c) - 0.1) < 0.01, "a level: " + says(h));
    w.editor->undo();
    w.type("Shift", "12");
    h = now();
    MP_CHECK(w.p.testNoteKey() == 60 && h.at(c) < 0.02 * own.at(c) && std::abs(h.at(2.0 * c) / own.at(c) - 1.0) < 0.05, "a shift: " + says(h));
    w.editor->undo();
    w.type("Tuning", "100");
    h = now();
    MP_CHECK(std::abs(h.at(c * std::exp2(1.0 / 12.0)) / own.at(c) - 1.0) < 0.05, "a tuning: " + std::to_string(h.at(c * std::exp2(1.0 / 12.0))));
    w.editor->undo();
    w.type("Keys", "C5");
    h = now();
    MP_CHECK(w.p.testNoteKey() == 72 && w.shown("Key") == "C5" && h.at(2.0 * c) > 0.9 * own.at(c), "without that key it goes to the nearest one: " + std::to_string(w.p.testNoteKey()) + ", " + says(h));
    w.editor->undo();
    h = now();
    MP_CHECK(!s.changed() && w.p.testNoteKey() == 60 && w.shown("Key") == "C4", "all back, and the key it was asked for with it: " + w.shown("Key").toStdString());

    // The player's keys move it, and the field follows.
    w.p.pressKeyDirect(703, 64, true);
    w.p.pressKeyDirect(703, 64, false);
    h = now();
    w.editor->followKey();
    MP_CHECK(w.p.testNoteKey() == 64 && w.shown("Key") == "E4" && h.at(c * std::exp2(4.0 / 12.0)) > 0.9 * own.at(c), "the player's key: " + w.shown("Key").toStdString());
    w.press("Test note");
    MP_CHECK(!w.editor->isListening() && now().peak < 1e-4f && w.p.voicingTarget().ranks.empty(), "the button ends it");

    // It ends with the marks, with playing, and with the load after a save.
    w.press("Test note");
    now();
    MP_CHECK(w.p.testNoteKey() == 64, "it remembers the key");
    w.layer().mark({});
    MP_CHECK(!w.editor->isListening() && now().peak < 1e-4f, "without a mark there is nothing to hear");
    w.layer().mark({knob(39)});
    MP_CHECK(w.form().field(TRANS("Test note")) == nullptr, "a shoe has no sound");
    w.layer().mark({knob(32)});
    w.press("Test note");
    w.editor->setPlaying(true);
    MP_CHECK(!w.editor->isListening() && now().peak < 1e-4f, "the organ played ends it");
    w.p.setStopEngaged(902, true);
    w.hear(8);
    w.p.pressKeyDirect(702, 60, true);
    h = now();
    MP_CHECK(std::abs(h.at(c) / own.at(c) - 1.0) < 0.02, "and its keys play it: " + says(h));
    w.p.pressKeyDirect(702, 60, false);
    w.p.setStopEngaged(902, false);
    w.editor->setPlaying(false);
    w.editor->edit([](mp::editor::EditSession& e) { e.renameStop(902, "Diapason"); });
    w.layer().mark({knob(32)});
    w.press("Test note");
    w.editor->saveAs("Heard", {});
    MP_CHECK(!w.editor->isListening() && now().peak < 1e-4f && w.p.organModel().stops.at(902).name == "Diapason", "a load ends it");

    // A copy that is not in the file yet sounds on the rank it is a copy of.
    w.layer().mark({knob(32)});
    w.editor->duplicate();
    const Id copy = w.session().stopOf(w.editor->marked().at(0).id);
    w.slider("Level").setValue(-6.0, juce::sendNotificationSync);
    w.type("Key", "C4");
    w.press("Test note");
    h = now();
    MP_CHECK(copy != 902 && std::abs(h.at(c) / own.at(c) - 0.501) < 0.02, "a copy of it: " + says(h));
    w.press("Test note");

    // The levels of several move together.
    w.layer().mark({knob(32), knob(33), knob(34)});
    w.editor->undo();
    auto& now2 = w.session();
    now2.sound(903, 0, "Level", [](mp::OrganEdits::Rank& r) { r.gain = 3.0; });
    const auto gain = [&](Id stop) { return now2.parts(stop).at(0).made.gain.value_or(0.0); };
    w.slider("Level").setValue(-4.0, juce::sendNotificationSync);
    MP_CHECK(gain(902) == -4.0 && gain(903) == -1.0 && gain(904) == -4.0 && gain(901) == 0.0, "all by the same amount: " + std::to_string(gain(902)) + " " + std::to_string(gain(903)) + " " + std::to_string(gain(904)));
    w.editor->undo();
    MP_CHECK(gain(902) == 0.0 && gain(903) == 3.0 && gain(904) == 0.0, "in one step");
  }
};
static EditorListenTest g_listen;

// Organ > New: the console, what works on it, and stops given to its knobs.
class EditorNewOrganTest final : public mp::test::Test {
public:
  EditorNewOrganTest() : Test("functional.editor.new-organ", Category::Functional) {}

  static float peakOf(Window& w, int blocks) {
    float peak = 0.0f;
    for (int b = 0; b < blocks; ++b) peak = std::max(peak, w.block());
    return peak;
  }
  // The knob on the page with this name.
  static Id named(Window& w, const std::string& name) {
    auto& s = w.session();
    for (const auto& in : s.look()->displayPages.at(w.editor->page()).instances)
      if (s.nameOf(in.instanceId) == name) return in.instanceId;
    MP_CHECK(false, "the console has " + name);
    return 0;
  }

  void run() override {
    using Kind = Editor::Kind;
    Window w("mp-editor-new");
    w.editor->leave({});
    mp::editor::NewOrgan what;
    what.name = "Little organ";
    w.editor->makeNew(what);
    MP_CHECK(w.editor->isOn() && w.p.organModel().organName == "Little organ", "the new organ is open in edit mode");
    {
      auto& s = w.session();
      const auto keys = s.keyed();
      MP_CHECK(keys.size() == 3 && keys[0].pedal && keys[0].count == 32 && keys[1].count == 61 && keys[2].count == 61 && keys[2].lowest == 36, "a pedal and two manuals");
      const auto& page = s.look()->displayPages.at(w.editor->page());
      std::map<Kind, int> count;
      std::vector<juce::Rectangle<int>> places;
      for (const auto& in : page.instances) {
        const auto kind = w.editor->kindOf(knob(in.instanceId));
        ++count[kind];
        if (kind != Kind::Picture) places.push_back(w.layer().boundsOf(knob(in.instanceId)));
        if (kind == Kind::Stop) MP_CHECK(!in.tiles() && in.widthPx > 0 && places.back().getWidth() * 3 / 2 - in.widthPx <= 1, "every knob is drawn whole: " + places.back().toString().toStdString());
        MP_CHECK(w.editor->console().picture(in.imageSetId, 1).isValid(), "every picture is there: " + std::to_string(in.imageSetId));
      }
      MP_CHECK(count[Kind::Stop] == 6 + 8 + 8 && count[Kind::Coupler] == 3 && count[Kind::Tremulant] == 2 && count[Kind::Piston] == 12 && count[Kind::Shoe] == 1,
               "knobs, couplers, tremulants, pistons and a shoe: " + std::to_string(count[Kind::Stop]) + " " + std::to_string(count[Kind::Coupler]) + " " +
                   std::to_string(count[Kind::Tremulant]) + " " + std::to_string(count[Kind::Piston]) + " " + std::to_string(count[Kind::Shoe]));
      bool apart = true;
      for (size_t i = 0; i < places.size(); ++i) {
        apart = apart && juce::Rectangle<int>(0, 0, page.widthPx, page.heightPx).contains(places[i]);
        for (size_t k = 0; k < i; ++k) apart = apart && !places[i].intersects(places[k]);
      }
      MP_CHECK(apart, "each in a place of its own");
      MP_CHECK(!s.changed() && s.notes().empty(), "it is saved as it is");
    }

    // Two of the organ's stops, given to two of the knobs in one go.
    auto& pane = w.editor->paneForTest();
    auto& s = w.session();
    std::vector<Thing> first;
    for (const auto& in : s.look()->displayPages.at(w.editor->page()).instances)
      if (const auto stop = s.look()->stops.find(s.stopOf(in.instanceId)); stop != s.look()->stops.end() && stop->second.divisionId == 2 && first.size() < 2) first.push_back(knob(in.instanceId));
    MP_CHECK(first.size() == 2 && s.parts(s.stopOf(first[0].id)).empty(), "knobs with no pipes yet");
    w.layer().mark(first);
    w.press("Choose stop");
    w.editor->catalogue().waitForTest(20000);
    MP_CHECK(pane.chooser() != nullptr, "the list");
    pane.chooser()->refresh();
    pane.chooser()->search("principal 8");
    const int found = pane.chooser()->rows();
    pane.chooser()->search("edit test");  // the name of the other organ
    MP_CHECK(found > 0 && pane.chooser()->rows() >= 4, "with the stops of the installed organ: " + std::to_string(pane.chooser()->rows()));
    pane.chooser()->pick({1, 2});
    pane.chooser()->add();
    const Id great = s.stopOf(first[0].id), other = s.stopOf(first[1].id);
    MP_CHECK(s.parts(great).size() == 1 && s.parts(other).size() == 1 && s.nameOf(first[0].id) != s.nameOf(first[1].id) && w.editor->artOf(first[0].id)->name == s.nameOf(first[0].id),
             "the knobs have their names and their pipes: " + s.nameOf(first[0].id) + ", " + s.nameOf(first[1].id));
    MP_CHECK(s.undoes() == "Choose stop" && !s.isLoaded(great), "one step, to be heard once it is saved");
    bool ended = false;
    w.editor->save([&](bool ok) { ended = ok; });
    MP_CHECK(ended && w.session().isLoaded(great) && !w.session().changed(), "saved");

    // It plays, by its keys and through its couplers.
    w.p.setStopEngaged(great, true);
    w.p.pressKeyDirect(2, 60, true);
    MP_CHECK(peakOf(w, 60) > 1e-3f, "the stop sounds");
    w.p.pressKeyDirect(2, 60, false);
    peakOf(w, 400);
    w.p.pressKeyDirect(1, 40, true);
    MP_CHECK(peakOf(w, 40) < 1e-4f, "not from the pedal");
    w.p.pressKeyDirect(1, 40, false);
    const Id coupler = w.session().switchOf(named(w, "I/P"));
    w.p.setSwitchEngaged(coupler, true);
    peakOf(w, 8);
    w.p.pressKeyDirect(1, 60, true);
    MP_CHECK(peakOf(w, 60) > 1e-3f, "but with the coupler");
    w.p.pressKeyDirect(1, 60, false);

    // Its titles bear the names of the divisions.
    const std::string before = w.session().look()->divisions.at(2).name;
    int titles = 0;
    w.editor->edit([](mp::editor::EditSession& e) { e.renameDivision(2, "Great"); });
    for (const auto& t : w.session().look()->displayPages.at(w.editor->page()).texts) titles += t.text == "Great" ? 1 : t.text == before ? 100 : 0;
    MP_CHECK(titles == 1, "a title follows the name of its division");
    w.editor->undo();

    // An organ of ready stops.
    if (w.p.extension() == nullptr || w.p.extension()->readyPanels().empty()) return;
    w.editor->leave({});
    what.name = "Schnitger";
    what.kind = "North German Baroque";
    what.manuals = 3;
    what.keys = 56;
    what.pedalKeys = 30;
    w.editor->makeNew(what);
    size_t knobs = 0;
    for (const auto& in : w.session().look()->displayPages.at(w.editor->page()).instances) knobs += w.editor->kindOf(knob(in.instanceId)) == Kind::Stop ? 1 : 0;
    MP_CHECK(w.editor->isOn() && knobs == 10 + 11 + 9 + 5, "an organ of ready stops: " + std::to_string(knobs));
    MP_CHECK(w.session().notes().empty() && w.session().keyed().size() == 4 && w.session().keyed()[3].count == 56, "with nothing missing");
    for (const auto& [id, stop] : w.p.organModel().stops) w.p.setStopEngaged(id, true);
    peakOf(w, 8);
    for (const int note : {48, 55, 60, 64, 67, 72}) w.p.pressKeyDirect(2, note, true);
    const float full = peakOf(w, 200);
    MP_CHECK(full > 0.02f && full < 1.0f, "the full organ sounds and stays in range: " + std::to_string(full));
    const auto level = w.p.extension()->soundBeside(w.p, {}, 2);
    MP_CHECK(level.pipes >= 3 && level.levelDb > -20.0 && level.levelDb < -8.0 && level.seconds >= 1.0, "a recorded stop finds its level there: " + std::to_string(level.levelDb) + " dB, " + std::to_string(level.seconds) + " s");
  }
};
static EditorNewOrganTest g_newOrgan;

// A stop of another organ: as loud as those beside it, and in their church.
class EditorMatchTest final : public mp::test::Test {
public:
  EditorMatchTest() : Test("functional.editor.match", Category::Functional) {}

  // A stop alone, held; and how far it falls from 0.2 to 0.6 seconds after
  // the key.
  struct Sound {
    double heldDb = 0.0, fallDb = 0.0;
    std::string text() const { return std::to_string(heldDb) + " dB, falls " + std::to_string(fallDb) + " dB"; }
  };
  static Sound soundOf(Window& w, Id stop) {
    const auto play = [&](int blocks) {
      double sum = 0.0;
      for (int b = 0; b < blocks; ++b) {
        juce::AudioBuffer<float> buf(2, 256);
        buf.clear();
        juce::MidiBuffer m;
        w.p.processBlock(buf, m);
        for (int i = 0; i < 256; ++i) sum += static_cast<double>(buf.getSample(0, i)) * buf.getSample(0, i);
      }
      return 10.0 * std::log10(std::max(1.0e-14, sum / (256.0 * blocks)));
    };
    Sound s;
    w.p.setStopEngaged(stop, true);
    play(8);
    w.p.pressKeyDirect(702, 60, true);
    play(60);
    s.heldDb = play(40);
    w.p.pressKeyDirect(702, 60, false);
    play(34);
    const double first = play(8);
    play(67);
    s.fallDb = first - play(8);
    w.p.setStopEngaged(stop, false);
    play(1200);
    return s;
  }

  void run() override {
    mp::test::ConsoleOrgan here, loud;
    here.church = 1.0;
    Window w("mp-editor-match", here);
    if (w.p.extension() == nullptr || w.p.extension()->readyPanels().empty()) return;  // a build that cannot listen
    loud.name = "Louder";
    loud.id = 9202;
    loud.package = 921;
    loud.level = 0.3;
    loud.church = 2.5;
    const auto there = mp::editor::Catalogue::read(writeConsoleOrgan(w.folder.dir.getChildFile("Two"), loud), {}, false);
    MP_CHECK(there.stops.size() == 4, "the stops of the other organ: " + there.why);
    int loads = 0;
    const auto load = w.editor->reopen;
    w.editor->reopen = [&](const juce::File& organ) {
      ++loads;
      load(organ);
    };
    Id guest = 0;
    w.editor->edit([&](mp::editor::EditSession& e) { guest = e.addStop({"Principal 8 B", 802, there.stops[1].ranks}, 1, mp::EditRef::of(11), 500, 100, 2, 1, 31); });
    bool ended = false;
    w.editor->saveAs("Matched", [&](bool ok) { ended = ok; });
    MP_CHECK(ended && loads == 1 && !w.session().changed(), "saved, and nothing left to save");
    const auto rank = [&] { return w.session().edits().ranks.begin()->second; };
    const auto said = [&] { return std::to_string(rank().gain.value_or(0.0)) + " dB, " + std::to_string(rank().releaseDecay.value_or(0.0)) + " dB a second"; };
    MP_CHECK(rank().gain && std::abs(*rank().gain + 9.5) < 3.0 && rank().releaseDecay && std::abs(*rank().releaseDecay - 36.0) < 4.0, "its level and its release are found once it is loaded: " + said());
    MP_CHECK(w.p.loadedOrganFile().loadFileAsString().contains("ReleaseDecay="), "and are in the file");
    const auto matched = rank();
    const Sound own = soundOf(w, 902), theirs = soundOf(w, guest);
    MP_CHECK(std::abs(own.heldDb - theirs.heldDb) < 3.0, "as loud as the organ's own: " + own.text() + " and " + theirs.text());
    MP_CHECK(own.fallDb > 20.0 && std::abs(own.fallDb - theirs.fallDb) < 2.0, "and it dies away with them: " + own.text() + " and " + theirs.text());

    // A step back, as it was recorded; heard at once, without another load.
    w.editor->undo();
    MP_CHECK(!rank().gain && !rank().releaseDecay, "one step takes it back");
    const Sound recorded = soundOf(w, guest);
    MP_CHECK(std::abs(recorded.heldDb - own.heldDb - 9.5) < 0.5 && std::abs(recorded.fallDb - 9.6) < 1.5, "as it was recorded: " + recorded.text());

    // By hand, in the pane.
    w.layer().mark({knob(w.session().knobsOf(guest).at(0))});
    auto* release = dynamic_cast<juce::Slider*>(w.form().field(TRANS("Release")));
    MP_CHECK(release != nullptr && std::abs(release->getMaximum() - 2.5) < 0.2 && release->getValue() == release->getMaximum(), "the pane says how long it rings");
    release->setValue(1.5, juce::sendNotificationSync);
    const Sound shorter = soundOf(w, guest);
    MP_CHECK(rank().releaseDecay && std::abs(*rank().releaseDecay - 16.0) < 2.0 && std::abs(shorter.fallDb - 16.0) < 1.5, "a shorter one: " + said() + "; " + shorter.text());
    w.press("Match");
    MP_CHECK(rank().gain == matched.gain && rank().releaseDecay == matched.releaseDecay, "the button finds both again: " + said());
    w.layer().mark({knob(32)});
    MP_CHECK(w.form().field(TRANS("Release")) != nullptr && w.form().field(TRANS("Match")) == nullptr, "a stop of the organ itself has a release, and nothing to be matched to");

    // The same from the file.
    w.editor->save([&](bool ok) { ended = ok; });
    MP_CHECK(ended && loads == 1 && w.p.loadOrgan(w.p.loadedOrganFile(), 0, false).ok, "saved without a load, and opened again");
    const Sound again = soundOf(w, guest);
    MP_CHECK(std::abs(again.heldDb - theirs.heldDb) < 0.3 && std::abs(again.fallDb - theirs.fallDb) < 0.5, "it sounds the same: " + again.text() + " and " + theirs.text());
  }
};
static EditorMatchTest g_match;

}  // namespace

#endif  // MP_TEST_HAS_EDITOR && MP_TEST_HAS_AUDIO
