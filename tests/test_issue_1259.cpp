// Points from #1259 (ppytprs, dev 94101): the file dialog from the Open
// window, the Organ EQ kept, the voicing range and the ranks it offers.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/VoicingSet.h"
#include "../src/mp_ui/OpenWindow.h"

#include <cmath>
#include <string>

namespace {

using mp::test::Category;

// One stop of one rank on one manual: enough for the organ to have
// settings of its own.
juce::File writeOrgan(const juce::File& root) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
    juce::AudioBuffer<float> tone(1, 4800);
    for (int i = 0; i < 4800; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 261.63 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 4800);
  }
  const auto odf = defs.getChildFile("issue1259.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Issue 1259</Identification_Name>"
      "<Identification_UniqueOrganID>1259</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>261.63</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>Principal</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID>"
      "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><Pipe_SoundEngine01_Layer><LayerID>401</LayerID>"
      "<PipeID>301</PipeID></Pipe_SoundEngine01_Layer></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\"><Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID>"
      "<LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample></ObjectList>"
      "<ObjectList ObjectType=\"Keyboard\"><Keyboard><KeyboardID>2</KeyboardID><Name>Great</Name>"
      "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
      "<Hint_PrimaryAssociatedDivisionID>3</Hint_PrimaryAssociatedDivisionID></Keyboard></ObjectList>"
      "<ObjectList ObjectType=\"Division\"><Division><DivisionID>3</DivisionID><Name>Great</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\"><KeyAction><SourceKeyboardID>2</SourceKeyboardID>"
      "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>3</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode>"
      "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction></ObjectList>"
      "<ObjectList ObjectType=\"Stop\"><Stop><StopID>901</StopID><Name>Principal 8</Name><DivisionID>3</DivisionID>"
      "<ControllingSwitchID>1302</ControllingSwitchID></Stop></ObjectList>"
      "<ObjectList ObjectType=\"StopRank\"><StopRank><StopID>901</StopID><RankID>201</RankID>"
      "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>"
      "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1302</SwitchID><Name>Principal 8</Name>"
      "<Latching>Y</Latching><DefaultToEngaged>N</DefaultToEngaged></Switch></ObjectList></Hauptwerk>");
  return odf;
}

class Issue1259Test final : public mp::test::Test {
public:
  Issue1259Test() : Test("functional.ui.issue-1259", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();

    // Voicing: 24 dB either way, 100 cents of tuning; only loaded ranks.
    MP_CHECK(mp::voicingRange(mp::VoicingField::Level) == 24.0f, "level: 24 dB either way");
    MP_CHECK(mp::voicingRange(mp::VoicingField::Brightness) == 24.0f, "brightness: 24 dB too");
    MP_CHECK(mp::voicingRange(mp::VoicingField::Tuning) == 100.0f, "tuning: a semitone (D#1787)");
    const auto loaded = mp::loadedRanks({201, 202, 203}, std::set<mp::Id>{202});
    MP_CHECK(loaded == std::vector<mp::Id>({201, 203}), "a rank the partial load left out is not offered");
    MP_CHECK(mp::loadedRanks({202}, std::set<mp::Id>{202}).empty(), "a stop of left-out ranks offers nothing");

    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-issue-1259");
    const juce::File odf = writeOrgan(root);
    juce::File settings;
    {
      // The Organ EQ, edited on its tab, is the organ's and is kept.
      mp::MasterpieceProcessor proc;
      settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      auto eq = proc.voicingEq();
      eq.on = true;
      eq.bandsDb[3] = 4.5;
      proc.setVoicingEq(eq);
      proc.voicingEqEdited();
      MP_CHECK(proc.saveSettingsIfDirty(), "the edit marks the organ's settings to be saved");

      // The Open window's file dialog starts after the window, not inside
      // the click while it closes.
      bool browsed = false;
      mp::ui::OpenPanel panel(proc, [](const juce::File&) {}, [&browsed] { browsed = true; });
      juce::Button* another = nullptr;
      for (auto* c : panel.getChildren())
        if (auto* b = dynamic_cast<juce::Button*>(c); b != nullptr && b->getTooltip().startsWith("Any organ"))
          another = b;
      MP_CHECK(another != nullptr, "the Open window has its file dialog button");
      if (another != nullptr && another->onClick) another->onClick();
      MP_CHECK(!browsed, "the file dialog is not started inside the click");

      // Settings, beside each organ: its settings before its samples (#1802).
      MP_CHECK(proc.addCurrentOrganToFavourites() > 0, "the organ is a favourite");
      const auto rowButton = [](juce::Component& in) {
        juce::Button* found = nullptr;
        const std::function<void(juce::Component&)> walk = [&](juce::Component& c) {
          for (auto* child : c.getChildren()) {
            if (auto* b = dynamic_cast<juce::Button*>(child); b != nullptr && b->isVisible() && b->getButtonText() == TRANS("Settings"))
              found = b;
            walk(*child);
          }
        };
        walk(in);
        return found;
      };
      juce::File opened, asked;
      mp::ui::OpenPanel with(proc, [&opened](const juce::File& f) { opened = f; }, [] {},
                             [&asked](const juce::File& f) { asked = f; });
      auto* settingsButton = rowButton(with);
      MP_CHECK(settingsButton != nullptr, "each organ has a Settings button");
      // The row tells the whole name and the file under the pointer (#1836).
      auto* row = settingsButton != nullptr
                      ? dynamic_cast<juce::SettableTooltipClient*>(settingsButton->getParentComponent())
                      : nullptr;
      const juce::String tip = row != nullptr ? row->getTooltip() : juce::String();
      MP_CHECK(tip.endsWith("\n" + odf.getFullPathName()) && !tip.startsWith("\n"),
               "a row's tooltip holds its name and its file, got " + tip.toStdString());
      if (settingsButton != nullptr) settingsButton->onClick();
      MP_CHECK(asked == odf && opened == juce::File(), "it opens that organ's settings and does not load it");
      mp::ui::OpenPanel without(proc, [](const juce::File&) {}, [] {});
      MP_CHECK(rowButton(without) == nullptr, "a plugin, which has no such step, shows none");

      // The search box names the list it searches, and draws its new words as
      // the list changes.
      struct Drawn final : juce::CachedComponentImage {
        explicit Drawn(int& n) : times(n) {}
        void paint(juce::Graphics&) override {}
        bool invalidateAll() override { return ++times > 0; }
        bool invalidate(const juce::Rectangle<int>&) override { return true; }
        void releaseResources() override {}
        int& times;
      };
      juce::TextEditor* search = nullptr;
      juce::ComboBox* list = nullptr;
      for (auto* c : with.getChildren()) {
        if (auto* e = dynamic_cast<juce::TextEditor*>(c)) search = e;
        if (auto* b = dynamic_cast<juce::ComboBox*>(c)) list = b;
      }
      MP_CHECK(search != nullptr && list != nullptr, "the Open window has its search box and its list");
      int times = 0;
      search->setCachedComponentImage(new Drawn(times));
      list->setSelectedItemIndex(list->getNumItems() - 1, juce::sendNotificationSync);
      MP_CHECK(list->getText() == TRANS("Installed") && search->getTextToShowWhenEmpty() == TRANS("Search the installed organs"),
               "the box names the installed organs");
      MP_CHECK(times > 0, "and shows it at once");
      search->setCachedComponentImage(nullptr);
    }
    {
      mp::MasterpieceProcessor proc;
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads again");
      MP_CHECK(proc.voicingEq().on && std::abs(proc.voicingEq().bandsDb[3] - 4.5) < 1e-6,
               "the Organ EQ is as it was left");
    }
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static Issue1259Test g_issue1259;

}  // namespace

#endif
