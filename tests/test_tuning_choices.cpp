// The tuning controls of D#1787: which note keeps its pitch, a temperament
// typed as twelve cents, the pitches organs were built to, and faders fine
// around the middle.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/Temperament.h"
#include "../src/mp_ui/FineCents.h"
#include "../src/mp_ui/TuningPanel.h"

#include <cmath>
#include <cstdlib>

using mp::test::Category;

class TuningChoicesTest final : public mp::test::Test {
public:
  TuningChoicesTest() : Test("functional.tuning.choices", Category::Functional) {}

  static double fifth(const mp::Temperament& t, int root) {
    const auto& c = t.centsOffset12;
    return 700.0 + c[static_cast<size_t>((root + 7) % 12)] - c[static_cast<size_t>(root)];
  }
  static double sounds(const mp::MasterpieceProcessor& p, int midiNote) {
    return mp::pipeTargetHz(midiNote, 8, p.masterPitchHz(), 0.0, p.soundingTemperament());
  }

  void run() override {
    juce::MessageManager::getInstance();
    // The temperaments, by the fifths that define them.
    const double pc = 1200.0 * (12.0 * std::log2(1.5) - 7.0), sc = 1200.0 * std::log2(81.0 / 80.0), pure = 701.955;
    const auto near = [](double a, double b) { return std::abs(a - b) < 0.01; };
    const auto* young = mp::findTemperament("Young I");
    const auto* w4 = mp::findTemperament("Werckmeister IV");
    const auto* w5 = mp::findTemperament("Werckmeister V");
    const auto* fifthComma = mp::findTemperament("Meantone 1/5 comma");
    MP_CHECK(young && w4 && w5 && fifthComma, "the new temperaments are in the library");
    for (int root : {0, 7, 2, 9}) MP_CHECK(near(fifth(*young, root), pure - 3.0 * sc / 16.0), "Young I: C-G-D-A-E");
    for (int root : {6, 1, 8, 3}) MP_CHECK(near(fifth(*young, root), pure), "Young I: F#-C#-G#-Eb-Bb pure");
    for (int root : {0, 2, 4, 6, 10}) MP_CHECK(near(fifth(*w4, root), pure - pc / 3.0), "Werckmeister IV narrow fifths");
    for (int root : {8, 3}) MP_CHECK(near(fifth(*w4, root), pure + pc / 3.0), "Werckmeister IV wide fifths");
    for (int root : {2, 9, 6, 1, 5}) MP_CHECK(near(fifth(*w5, root), pure - pc / 4.0), "Werckmeister V narrow fifths");
    MP_CHECK(near(fifth(*w5, 8), pure + pc / 4.0), "Werckmeister V wide fifth");
    for (int root : {3, 10, 5, 0, 7, 2, 9, 4, 11, 6, 1})
      MP_CHECK(near(fifth(*fifthComma, root), pure - sc / 5.0), "fifth-comma meantone");
    MP_CHECK(mp::temperamentLibrary()[7].name == "Silbermann 1/6 comma", "the first eight keep their places");
    MP_CHECK(mp::temperamentLibrary()[11].name == "Young I", "and so do the next four");
    // The tables of D#1787, by what their own headings say of them.
    const auto lib = [](const char* n) {
      const auto* t = mp::findTemperament(n);
      MP_CHECK(t != nullptr, std::string("in the library: ") + n);
      return *t;
    };
    const auto third = [](const mp::Temperament& t, int root) {
      return 400.0 + t.centsOffset12[static_cast<size_t>((root + 4) % 12)] - t.centsOffset12[static_cast<size_t>(root)];
    };
    const auto tenth = [](double a, double b) { return std::abs(a - b) < 0.35; };
    const double justThird = 1200.0 * std::log2(1.25);
    for (const auto& t : mp::temperamentLibrary()) {
      double round = 0.0;
      for (int root = 0; root < 12; ++root) round += fifth(t, root);
      MP_CHECK(near(round, 8400.0), t.name + ": twelve fifths close");
    }
    for (const char* n : {"Rameau", "D'Alembert 1/5 comma", "D'Alembert 1/3 comma", "Rousseau"})
      MP_CHECK(tenth(third(lib(n), 0), justThird), std::string(n) + ": C-E is pure");
    MP_CHECK(tenth(third(lib("D'Alembert 1/5 comma"), 4), justThird + sc / 5.0), "D'Alembert: E-G# a fifth of a comma wide");
    MP_CHECK(tenth(third(lib("D'Alembert 1/3 comma"), 4), justThird + sc / 3.0), "D'Alembert: E-G# a third of a comma wide");
    for (const char* n : {"Schlick 1/5 comma", "Schlick 1/6 comma"})
      MP_CHECK(fifth(lib(n), 8) > pure + 3.0, std::string(n) + ": one fifth unusable");
    // Neidhardt: no fifth wide, each a whole number of twelfths of the comma narrow.
    for (const char* n : {"Neidhardt 1724 Village", "Neidhardt 1724 Small City", "Neidhardt 1724 Big City", "Neidhardt 1732 Village"})
      for (int root = 0; root < 12; ++root) {
        const double twelfths = (pure - fifth(lib(n), root)) / (pc / 12.0);
        MP_CHECK(twelfths > -0.02 && twelfths < 3.02 && std::abs(twelfths - std::round(twelfths)) < 0.02,
                 std::string(n) + ": narrow by twelfths, " + std::to_string(root));
      }

    // A list of cents, as a line and back.
    std::string name;
    std::array<double, 12> cents{11.73, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, -3.5}, read{};
    MP_CHECK(mp::parseCents(mp::formatCents("A|B", cents), name, read) && name == "A B" && read == cents,
             "a list reads back as written");
    for (const char* bad : {"no bar", "x|1,2", "x|0,0,0,0,0,0,0,0,0,0,0,x", "x|0,0,0,0,0,0,0,0,0,0,0,101",
                            "x|0,0,0,0,0,0,0,0,0,0,0,0,0"})
      MP_CHECK(!mp::parseCents(bad, name, read), std::string("refused: ") + bad);

    // The fader: a quarter tone's half in the middle, the whole range at the ends.
    juce::Slider s;
    mp::ui::setFineCents(s, 100.0);
    MP_CHECK(near(s.valueToProportionOfLength(25.0), 0.9) && near(s.valueToProportionOfLength(0.0), 0.5),
             "25 cents take four fifths of the way");
    s.setValue(73.4, juce::dontSendNotification);
    MP_CHECK(near(s.getValue(), 73.4), "a value beyond is kept");
    MP_CHECK(mp::voicingRange(mp::VoicingField::Tuning) >= 50.0f, "no pipe loses range");

    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/m24.expression.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    const auto settings = proc.settingsFileFor(odf);
    settings.deleteFile();
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    MP_CHECK(!proc.pitchFromA(), "C is fixed unless chosen otherwise, as before");
    proc.setMasterPitchHz(440.0);
    proc.setTemperament("Werckmeister III");
    MP_CHECK(near(sounds(proc, 60), 261.626) && std::abs(sounds(proc, 69) - 437.03) < 0.01, "C fixed: A comes down");
    // Any rank with a pipe: the ranks have no order, and one may be empty.
    const mp::Pipe* pipe = nullptr;
    for (const auto& [id, rank] : proc.organModel().ranks)
      if (pipe == nullptr && !rank.pipes.empty()) pipe = &rank.pipes.front();
    MP_CHECK(pipe != nullptr, "the organ has a pipe");
    const double before = proc.pipeTargetHzForTest(*pipe);
    proc.setPitchFromA(true);
    MP_CHECK(std::abs(sounds(proc, 69) - 440.0) < 0.001, "A fixed: A sounds the pitch set");
    MP_CHECK(near(1200.0 * std::log2(proc.pipeTargetHzForTest(*pipe) / before), 11.730), "and the pipes move with it");

    const std::string mine = "cents:" + mp::formatCents("Mine", {5, 0, 0, 0, 0, 0, 0, 0, 0, -5, 0, 0});
    MP_CHECK(proc.setTemperament(mine), "a typed list is taken");
    MP_CHECK(proc.temperamentName() == "Mine", "under its name");
    proc.setPitchFromA(false);
    MP_CHECK(near(proc.soundingTemperament().centsOffset12[0], 0.0) && near(proc.soundingTemperament().centsOffset12[9], -10.0),
             "measured from C");
    proc.setPitchFromA(true);
    proc.saveTemperament(mine);
    const std::string edited = "cents:" + mp::formatCents("Mine", {0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0});
    proc.saveTemperament(edited);
    MP_CHECK(proc.savedTemperaments().size() == 1 && proc.savedTemperaments()[0] == edited, "saved again: replaced");
    MP_CHECK(proc.saveSettings(), "saved for the organ");
    {
      mp::MasterpieceProcessor later;
      later.loadGlobalDefaults();
      MP_CHECK(later.savedTemperaments().size() == 1, "the list is there at the next start");
      later.prepareToPlay(48000.0, 256);
      MP_CHECK(later.loadOrgan(odf, 0, true).ok && later.pitchFromA() && later.temperamentChoice() == mine,
               "and the organ comes back with its tuning");
      mp::ui::TuningPanel panel(later);
      if (const char* dir = std::getenv("MP_SHOTS")) shots(later, panel, juce::File(juce::String::fromUTF8(dir)));
    }
    proc.deleteTemperament(edited);
    MP_CHECK(proc.savedTemperaments().empty(), "and deleted");
    settings.deleteFile();
  }

  static void shots(mp::MasterpieceProcessor& proc, mp::ui::TuningPanel& panel, const juce::File& dir) {
    const auto save = [&](const char* name) {
      const auto image = panel.createComponentSnapshot(panel.getLocalBounds(), true, 1.5f);
      auto file = dir.getChildFile(name);
      file.deleteFile();
      juce::FileOutputStream out(file);
      juce::PNGImageFormat().writeImageToStream(image, out);
    };
    save("tuning.png");
    proc.setTemperament("Young I");
    for (auto* c : panel.getChildren())
      if (auto* b = dynamic_cast<juce::TextButton*>(c); b != nullptr && b->getButtonText() == "Edit...") b->onClick();
    save("tuning-edit.png");
  }
};
static TuningChoicesTest g_tuningChoices;

#endif
