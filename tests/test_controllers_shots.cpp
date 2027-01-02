// Pictures of the Controllers window with an organ's stops on each device:
//   MP_SHOTS=<dir> MP_SHOTS_ODF=<definition> mp_tests --only probe.shots.controllers
#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/ControllersWindow.h"
#include "../src/mp_audio/DataFolder.h"

#include <cstdlib>

namespace {

struct ControllersShots final : mp::test::Test {
  ControllersShots() : Test("probe.shots.controllers", mp::test::Category::Functional) {}

  static void save(juce::Component& c, const juce::File& f) {
    const juce::Image shot = c.createComponentSnapshot(c.getLocalBounds(), true, 1.0f);
    juce::Image img(juce::Image::RGB, shot.getWidth(), shot.getHeight(), false);
    {
      juce::Graphics g(img);
      g.fillAll(juce::Colour(0xff15171c));
      g.drawImageAt(shot, 0, 0);
    }
    juce::FileOutputStream s(f);
    s.setPosition(0);
    s.truncate();
    juce::PNGImageFormat().writeImageToStream(img, s);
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
    const auto r = proc.loadOrgan(juce::File(juce::String::fromUTF8(odf)), 0, true);
    MP_CHECK(r.ok, "the organ loads: " + r.error);
    if (!r.ok) return;
    const auto profiles = mp::ui::ControllersPanel::loadProfiles();
    for (const char* name : {"Launchpad Mini MK3", "APC mini mk2", "Launchpad Pro MK3"}) {
      size_t i = 0;
      while (i < profiles.size() && profiles[i].name != name) ++i;
      MP_CHECK(i < profiles.size(), std::string("a device file for ") + name);
      if (i == profiles.size()) continue;
      proc.autoAssignDevice(profiles[i], "", mp::MasterpieceProcessor::DeviceColouring::ByFamily, true);
      // A registration drawn: the pads of drawn stops light in their colours.
      int n = 0;
      for (const auto& s : proc.stopList())
        if (s.playable && !s.control && (n++ % 3) == 0) proc.setStopEngaged(s.stopId, true);
      mp::ui::ControllersPanel panel(proc);
      panel.chooseProfile(static_cast<int>(i));
      // Three pads of the third row selected, as a player marks them.
      std::vector<size_t> picked;
      for (size_t k = 0; k < profiles[i].pads.size() && picked.size() < 3; ++k)
        if (profiles[i].pads[k].row == 2 && profiles[i].pads[k].shape == mp::PadShape::Square) picked.push_back(k);
      panel.selectPads(picked);
      const juce::String base = juce::String(name).replaceCharacter(' ', '-');
      save(panel, out.getChildFile(base + ".png"));
      if (std::string(name) == "APC mini mk2") {
        panel.selectPads({picked.empty() ? size_t(0) : picked.front()});
        if (auto picker = panel.makePicker()) {
          picker->setFilter("8");
          save(*picker, out.getChildFile("picker.png"));
          MP_CHECK(!picker->shown().empty(), "the picker lists stops with 8 in their names");
          for (size_t k : picker->shown()) MP_CHECK(picker->items()[k].name.contains("8"), "only names with 8");
        }
      }
    }
  }
};

ControllersShots registered;

}  // namespace
