// A key let go goes dark on the console with the organ transposed (#1761):
// the engine marks the key the hand played, down and up alike, in either
// network. Event mode marked it down under the key played and up under the
// key sounded, so a drawn key stayed pressed after the mouse let go.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/Console.h"
#include "../src/mp_ui/Ui.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>

using mp::test::Category;

namespace {

class KeyUpTransposedTest final : public mp::test::Test {
public:
  KeyUpTransposedTest() : Test("functional.console.key-up-transposed", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-key-up-transposed");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    const juce::File odf = defs.getChildFile("minimal.Organ_Hauptwerk_xml");
    juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml").copyFileTo(odf);
    for (const char* name : {"001-C.wav", "001-C_Trem.wav"}) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile(name).createOutputStream());
      juce::StringPairArray meta;
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 4800);
      for (int i = 0; i < 4800; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 4800);
    }
    for (const auto kind : {mp::OrganNetwork::Kind::Event, mp::OrganNetwork::Kind::Legacy}) {
      const juce::String mode = kind == mp::OrganNetwork::Kind::Event ? "event" : "legacy";
      for (const int semitones : {0, 2, -3}) {
        mp::MasterpieceProcessor proc;
        proc.setNetworkOverride(kind);
        proc.setRateAndBufferSizeDetails(48000.0, 256);
        proc.prepareToPlay(48000.0, 256);
        MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
        proc.setTranspose(semitones);
        std::vector<mp::Id> keyboards;
        for (const auto& [id, kb] : proc.organModel().keyboards) keyboards.push_back(id);
        MP_CHECK(!keyboards.empty(), "the organ has a keyboard");
        const std::string where = (mode + ", transposed " + juce::String(semitones)).toStdString();

        juce::AudioBuffer<float> buf(2, 256);
        juce::MidiBuffer down;
        down.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
        proc.processBlock(buf, down);
        bool lit = false;
        for (const auto id : keyboards) lit = lit || proc.keyDownOnKeyboard(id, 60);
        MP_CHECK(lit, "the key played shows down (" + where + ")");

        juce::MidiBuffer up;
        up.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
        proc.processBlock(buf, up);
        juce::MidiBuffer none;
        proc.processBlock(buf, none);
        for (const auto id : keyboards)
          for (int note = 0; note < 128; ++note)
            MP_CHECK(!proc.keyDownOnKeyboard(id, note),
                     "no key shows down once let go (" + where + ", key " + std::to_string(note) + ")");

        // A drawn key of a manual no channel reaches, clicked and let go.
        proc.pressKeyDirect(keyboards.front(), 62, true);
        proc.processBlock(buf, none);
        MP_CHECK(proc.keyDownOnKeyboard(keyboards.front(), 62), "the key clicked shows down (" + where + ")");
        proc.pressKeyDirect(keyboards.front(), 62, false);
        proc.processBlock(buf, none);
        proc.processBlock(buf, none);
        for (int note = 0; note < 128; ++note)
          MP_CHECK(!proc.keyDownOnKeyboard(keyboards.front(), note),
                   "no key shows down once the click lets go (" + where + ", key " + std::to_string(note) + ")");
        proc.settingsFileFor(odf).deleteFile();
        proc.combinationFileFor(odf).deleteFile();
      }
    }
    root.deleteRecursively();
  }
};
static KeyUpTransposedTest g_keyUpTransposed;

// Pictures of the console with the organ transposed: a chord held, then let go.
// MP_SHOTS (a folder) and MP_SHOTS_ODF (an organ) when both are set.
class KeyUpShotsProbe final : public mp::test::Test {
public:
  KeyUpShotsProbe() : Test("probe.shots.key-up", Category::Functional) {}
  void run() override {
    const char* dir = std::getenv("MP_SHOTS");
    const char* organ = std::getenv("MP_SHOTS_ODF");
    if (dir == nullptr || organ == nullptr) return;
    juce::MessageManager::getInstance();
    const juce::File out(juce::String::fromUTF8(dir));
    out.createDirectory();
    mp::setDataFolder(out.getChildFile("data"));
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(juce::File(juce::String::fromUTF8(organ)), 0, false).ok, "the organ loads");
      proc.setTranspose(2);
      mp::ui::MasterpieceEditor editor(proc);
      editor.setSize(1600, 1000);
      editor.organLoadedForTest();
      // The console's looks at the engine, as its timer makes them on the
      // screen; the keys are looked at every other one.
      std::function<mp::ui::ConsoleView*(juce::Component&)> findConsole = [&](juce::Component& c) {
        if (auto* view = dynamic_cast<mp::ui::ConsoleView*>(&c)) return view;
        for (auto* child : c.getChildren())
          if (auto* view = findConsole(*child)) return view;
        return static_cast<mp::ui::ConsoleView*>(nullptr);
      };
      auto* console = findConsole(editor);
      MP_CHECK(console != nullptr, "the console is drawn");
      const auto save = [&](const juce::String& name) {
        editor.tickForTest();
        console->lookForChanges();
        console->lookForChanges();
        const juce::Image img = editor.createComponentSnapshot(editor.getLocalBounds(), true, 1.0f);
        juce::FileOutputStream s(out.getChildFile(name));
        s.setPosition(0);
        s.truncate();
        juce::PNGImageFormat().writeImageToStream(img, s);
      };
      // A chord clicked on every drawn manual, held, then let go.
      juce::AudioBuffer<float> buf(2, 256);
      juce::MidiBuffer none;
      const auto chord = [&](bool on) {
        for (const auto& [id, kb] : proc.organModel().keyboards)
          for (const int note : {60, 64, 67}) proc.pressKeyDirect(id, note, on);
        proc.processBlock(buf, none);
        proc.processBlock(buf, none);
      };
      chord(true);
      save("key-held.png");
      chord(false);
      juce::Thread::sleep(200);  // past the moment a struck key stays lit
      save("key-let-go.png");
    }
    mp::setDataFolder({});
  }
};
static KeyUpShotsProbe g_keyUpShots;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
