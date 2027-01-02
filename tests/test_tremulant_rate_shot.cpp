// The Voicing page and its tremulant rates (D#1780), as pictures in MP_SHOTS
// (a folder) when it and MP_SHOTS_ODF (the organ) are set.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Settings.h"

#include <cstdlib>

namespace {

struct TremulantRateShotProbe final : mp::test::Test {
  TremulantRateShotProbe() : Test("probe.shots.tremulant-rate", mp::test::Category::Functional) {}

  static void save(juce::Component& c, const juce::File& to) {
    const juce::Image shot = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(juce::Colour(0xff15171c));
      g.drawImageAt(shot, 0, 0);
    }
    to.deleteFile();
    juce::FileOutputStream s(to);
    juce::PNGImageFormat().writeImageToStream(img, s);
  }

  static juce::TextButton* button(juce::Component& root, const juce::String& text) {
    if (auto* b = dynamic_cast<juce::TextButton*>(&root); b != nullptr && b->getButtonText() == text) return b;
    for (auto* child : root.getChildren())
      if (auto* b = button(*child, text)) return b;
    return nullptr;
  }

  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    const char* odf = std::getenv("MP_SHOTS_ODF");
    if (dir == nullptr || odf == nullptr) return;
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    mp::setDataFolder(out.getChildFile("data"));
    juce::MessageManager::getInstance();
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    proc.setSimpleMode(false, false);
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, true);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    const auto trems = proc.modelledTremulants();
    MP_CHECK(!trems.empty(), "it has modelled tremulants");
    if (trems.empty()) return;
    proc.setTremulantRate(trems[0], proc.originalTremulantRate(trems[0]) + 0.7);
    mp::ui::VoicingPanel panel(proc);
    panel.setSize(960, 720);
    save(panel, out.getChildFile("tremulant-rate-page.png"));
    auto* open = button(panel, TRANS("Tremulant rate..."));
    MP_CHECK(open != nullptr && open->isVisible(), "the button is there");
    if (open == nullptr) return;
    const int before = juce::Desktop::getInstance().getNumComponents();
    open->onClick();
    auto& desktop = juce::Desktop::getInstance();
    MP_CHECK(desktop.getNumComponents() > before, "the panel opens");
    for (int i = desktop.getNumComponents(); --i >= 0;)
      if (auto* box = dynamic_cast<juce::CallOutBox*>(desktop.getComponent(i))) {
        save(*box, out.getChildFile("tremulant-rate-panel.png"));
        delete box;
      }
  }
};
static TremulantRateShotProbe g_tremulantRateShot;

}  // namespace

#endif
