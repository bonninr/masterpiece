// The console's buttons stay in their file (#1214): a save with no organ open
// keeps them, and a line of a newer version leaves the others in use.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;

namespace {

mp::MidiBinding button(mp::MidiTargetKind kind, mp::Id id, int note) {
  mp::MidiBinding b;
  b.source.kind = mp::MidiSourceKind::Note;
  b.source.channel = 5;
  b.source.number = note;
  b.targetKind = kind;
  b.targetId = id;
  return b;
}

class ConsoleMapKeptTest final : public mp::test::Test {
public:
  ConsoleMapKeptTest() : Test("functional.midi.console-map-kept", Category::Functional) {}
  struct Keep {
    juce::File file;
    bool existed;
    juce::String content;
    explicit Keep(juce::File f) : file(std::move(f)), existed(file.existsAsFile()) {
      if (existed) content = file.loadFileAsString();
    }
    ~Keep() {
      if (existed) file.replaceWithText(content);
      else file.deleteFile();
    }
  };
  static size_t rows(mp::MidiTargetKind kind, mp::Id id) {
    mp::MidiMap m;
    m.fromText(mp::MasterpieceProcessor::consoleMidiFile().loadFileAsString().toStdString());
    return m.bindingsFor(kind, id).size();
  }
  void run() override {
    using K = mp::MidiTargetKind;
    juce::MessageManager::getInstance();
    const auto cf = mp::MasterpieceProcessor::consoleMidiFile();
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    const Keep keepConsole(cf);
    cf.getParentDirectory().createDirectory();
    mp::MidiMap console;
    console.bind(button(K::PlayerReversible, 2, 40));
    console.bind(button(K::PlayerGeneral, 3, 41));
    const juce::String saved(console.toText());

    {
      cf.replaceWithText(saved);
      mp::MasterpieceProcessor proc;
      mp::MidiMap knob;
      knob.bind(button(K::ReverbWet, 0, 42));
      proc.addBindingsFrom(knob, knob.bindings());
      MP_CHECK(rows(K::ReverbWet, 0) == 1, "a control learned with no organ open is saved");
      MP_CHECK(rows(K::PlayerReversible, 2) == 1 && rows(K::PlayerGeneral, 3) == 1,
               "and the console's reversible and general stay in the file");
    }
    {
      const juce::String newer = "bind a-control-of-a-newer-version 1 2 3";
      cf.replaceWithText(saved + newer + "\n");
      mp::MasterpieceProcessor proc;
      const Keep keepOrgan(proc.midiMapFileFor(odf));
      const Keep keepSettings(proc.settingsFileFor(odf));
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the fixture loads");
      MP_CHECK(proc.midiMap().bindingsFor(K::PlayerReversible, 2).size() == 1 &&
                   proc.midiMap().bindingsFor(K::PlayerGeneral, 3).size() == 1,
               "a line of a newer version leaves the other buttons in use");
      proc.saveMidiMap();
      proc.saveMidiMap();
      MP_CHECK(rows(K::PlayerReversible, 2) == 1 && rows(K::PlayerGeneral, 3) == 1, "they stay after a save");
      const auto text = cf.loadFileAsString();
      MP_CHECK(text.contains(newer) && text.indexOf(newer) == text.lastIndexOf(newer),
               "and the newer version's line is kept, once");
      // A button cleared with the organ open leaves the file.
      proc.clearObjectMapping(K::PlayerReversible, 2);
      MP_CHECK(rows(K::PlayerReversible, 2) == 0 && rows(K::PlayerGeneral, 3) == 1, "a cleared button is gone");
    }
  }
};
static ConsoleMapKeptTest g_consoleMapKept;

}  // namespace

#endif
