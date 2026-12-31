// The Synthetic stops window on a small organ, and its pictures for the manual
// (MP_SHOTS, a folder; MP_SHOTS_ODF, another organ).
#include "MpTest.h"

#if defined(MP_SYNTH) && defined(MP_TEST_HAS_AUDIO)

#include "../SynthView.h"
#include "SynthTestOrgan.h"
#include "WordsFit.h"

#include "../../mp_audio/MasterpieceProcessor.h"
#include "../../mp_audio/Translations.h"
#include "../../mp_ui/Styles.h"
#include "../../mp_ui/Ui.h"

#include <cstdlib>

using mp::test::Category;

namespace {

namespace sy = mp::synth;
using mp::synth::test::Folder;
using mp::synth::test::writeOrgan;

const sy::PresetPanel* presetNamed(const char* organ, const char* panel, std::string* style = nullptr) {
  for (const auto& o : sy::presets())
    for (const auto& p : o.panels)
      if (o.name == organ && p.name == panel) {
        if (style != nullptr) *style = o.style;
        return &p;
      }
  throw mp::test::Failure(std::string("no panel ") + organ + ", " + panel);
}

class SynthWindowTest final : public mp::test::Test {
public:
  SynthWindowTest() : Test("functional.synth.window", Category::Functional) {}

  void run() override {
    Folder folder("mp-synth-window");
    juce::MessageManager::getInstance();
    const auto odf = writeOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    {
      // No organ yet: nothing to add to, and nothing breaks.
      const auto view = p.extension()->makeView(p, {});
      view->setSize(1000, 600);
      view->createComponentSnapshot(view->getLocalBounds());
    }
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
    auto* own = dynamic_cast<sy::SynthExtension*>(p.extension());
    {
      const auto made = p.extension()->makeView(p, {});
      auto& view = dynamic_cast<sy::SynthView&>(*made);
      MP_CHECK(!view.changesToLoad(), "an organ with no panels has nothing to load");
      view.addPanel(presetNamed("Small organ", "Pedal 32' and 16'"), "");
      std::string style;
      const auto* swell = presetNamed("English Cathedral", "Swell", &style);
      view.addPanel(swell, style);
      view.addPanel(presetNamed("Small organ", "Principal chorus"), "");
      const auto& panels = view.panels().panels;
      MP_CHECK(panels.size() == 3 && panels[0].divisionName == "Pedal" && panels[1].divisionName == "Swell" &&
                   panels[1].style == "english" && !text(panels[2].divisionName).contains("Pedal"),
               "each goes to the keyboard that suits it");
      MP_CHECK(view.changesToLoad(), "new stops wait for the organ to open again");
      for (const int width : {1120, 620, 380}) {
        view.setSize(width, 640);
        for (int s = 0; s < 3; ++s) {
          view.select(s, 0);
          view.createComponentSnapshot(view.getLocalBounds());
        }
      }
    }
    MP_CHECK(own->file().existsAsFile(), "the window saves as it closes");
    MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens again");
    const auto made = p.extension()->makeView(p, {});
    auto& view = dynamic_cast<sy::SynthView&>(*made);
    MP_CHECK(!view.changesToLoad() && own->placed().size() == 3, "with its three panels");

    // Test note: the stop that is shown, alone, whatever is drawn; and quiet
    // again.
    view.setSize(1120, 640);
    view.select(1, 0);
    juce::TextButton* const note = buttonIn(view, "Test note");
    MP_CHECK(note != nullptr && note->onClick != nullptr, "there is a button for a test note");
    const auto play = [&p](int blocks) {
      juce::AudioBuffer<float> b(2, 256);
      juce::MidiBuffer m;
      float peak = 0.0f;
      for (int i = 0; i < blocks; ++i) {
        b.clear();
        p.processBlock(b, m);
        peak = b.getMagnitude(0, 256);
      }
      return peak;
    };
    for (const mp::Id stop : {901, 902, 903}) p.setStopEngaged(stop, true);
    play(4);
    note->onClick();
    const float loud = play(150);
    const auto pipes = static_cast<int>(view.panels().panels[1].stops[0].ranks.size());
    MP_CHECK(loud > 1e-4f && own->source().sounding() == pipes && p.voiceEngine().activeVoiceCount() == pipes,
             "it sounds the stop alone: " + std::to_string(loud) + ", " + std::to_string(own->source().sounding()) + " pipes");
    note->onClick();
    play(1200);
    MP_CHECK(own->source().sounding() == 0, "and stops");
  }

private:
  static juce::String text(const std::string& s) { return juce::String::fromUTF8(s.c_str()); }
  static juce::TextButton* buttonIn(juce::Component& c, const juce::String& named) {
    if (auto* b = dynamic_cast<juce::TextButton*>(&c); b != nullptr && b->getButtonText() == named) return b;
    for (auto* child : c.getChildren())
      if (auto* b = buttonIn(*child, named)) return b;
    return nullptr;
  }
};
static SynthWindowTest g_window;

// Its names, buttons and lists keep their words whole in every language.
class SynthWordsTest final : public mp::test::Test {
public:
  SynthWordsTest() : Test("functional.synth.words-fit", Category::Functional) {}

  void run() override {
    struct EnglishAgain {
      ~EnglishAgain() { mp::applyLanguage("en"); }
    };
    const EnglishAgain backToEnglish;
    Folder folder("mp-synth-words");
    juce::MessageManager::getInstance();
    const auto odf = writeOrgan(folder.dir);
    juce::StringArray cut;
    for (const auto& language : mp::availableLanguages()) {
      mp::applyLanguage(language.code);
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(odf, 0, false).ok, "the organ opens");
      const auto made = p.extension()->makeView(p, {});
      auto& view = dynamic_cast<sy::SynthView&>(*made);
      view.addPanel(presetNamed("Small organ", "Pedal 32' and 16'"), "");
      view.setSize(1120, 640);
      view.select(0, 0);
      juce::StringArray here;
      mp::test::findCutWords(view, here);
      for (const auto& line : here) cut.add(language.code + ": " + line);
    }
    MP_CHECK(cut.isEmpty(), "words cut:\n         " + cut.joinIntoString("\n         ").toStdString());
  }
};
static SynthWordsTest g_words;

struct SynthShotsProbe final : mp::test::Test {
  SynthShotsProbe() : Test("probe.shots.synth", Category::Functional) {}

  static void save(juce::Component& c, const juce::File& file) {
    const juce::Image shot = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(mp::ui::windowBackground());
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(file);
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
  }

  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    if (dir == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    Folder folder("mp-synth-shots");
    juce::MessageManager::getInstance();
    const char* other = std::getenv("MP_SHOTS_ODF");
    const auto odf = other != nullptr ? juce::File(juce::String::fromUTF8(other)) : writeOrgan(folder.dir);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(odf, 96000, false).ok, "the organ opens");
    const size_t own = p.organModel().displayPages.size();
    {
      const auto made = p.extension()->makeView(p, {});
      auto& view = dynamic_cast<sy::SynthView&>(*made);
      view.addPanel(presetNamed("Small organ", "Pedal 32' and 16'"), "");
      std::string style;
      const auto* hw = presetNamed("North German Baroque", "Hauptwerk", &style);
      view.addPanel(hw, style);
    }
    const auto loaded = p.loadOrgan(odf, 96000, false);
    MP_CHECK(loaded.ok, "and opens with its panels");
    const auto made = p.extension()->makeView(p, {});
    auto& view = dynamic_cast<sy::SynthView&>(*made);
    int n = 0;
    for (const auto& panel : view.panels().panels)
      for (const auto& stop : panel.stops)
        if (n++ % 3 == 0) p.setSwitchEngaged(sy::switchIdOf(stop), true);
    view.setSize(1120, 640);
    view.select(1, 0);
    save(view, out.getChildFile("synth-window.png"));
    const auto& stops = view.panels().panels[1].stops;
    for (size_t i = 0; i < stops.size(); ++i)
      if (stops[i].ranks.size() > 2) view.select(1, static_cast<int>(i), 1);
    save(view, out.getChildFile("synth-window-mixture.png"));
    view.setSize(420, 820);
    save(view, out.getChildFile("synth-window-narrow.png"));

    mp::ui::MasterpieceEditor editor(p);
    editor.setSize(1600, 960);
    editor.organLoadedForTest(loaded, false);
    for (int page = 0; page < 2; ++page) {
      editor.chooseViewItemForTest(1400 + static_cast<int>(own) + page);
      save(editor, out.getChildFile("synth-page-" + juce::String(page + 1) + ".png"));
    }
  }
};
static SynthShotsProbe g_shots;

}  // namespace

#endif
