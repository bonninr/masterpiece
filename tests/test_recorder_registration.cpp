// A take's registration (#1360): the recorder keeps the stops as they stood
// when the take began and every move of one, as the organ's own switches.
// Played back, the take sets them itself, whatever console mapping moved them,
// and leaves out the console messages that worked them. A take of another
// organ keeps its notes and drops its registration.
#include "MpTest.h"

#if defined(MP_TEST_HAS_AUDIO)

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/MidiRecorder.h"

#include <string>

namespace {

using mp::test::Category;

constexpr mp::Id kPrincipal = 1101;  // the minimal organ's one stop knob
constexpr int kConsole = 2;

void render(mp::MasterpieceProcessor& proc, int blocks = 1) {
  for (int i = 0; i < blocks; ++i) {
    juce::AudioBuffer<float> buffer(2, 256);
    juce::MidiBuffer midi;
    proc.processBlock(buffer, midi);
  }
}

bool loadMinimal(mp::MasterpieceProcessor& proc) {
  proc.prepareToPlay(48000.0, 256);
  const bool ok =
      proc.loadOrgan(juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml"), 0, true).ok;
  proc.clearChannelAssignments();
  proc.midiMap().removeBindings([](const mp::MidiBinding&) { return true; });
  proc.setKeyboardForChannel(1, 701, kConsole, true);
  return ok;
}

class RecorderRegistrationEventsTest final : public mp::test::Test {
public:
  RecorderRegistrationEventsTest() : Test("functional.audio.recorder-registration-events", Category::Functional) {}
  void run() override {
    uint32_t id = 0;
    bool on = false;
    const auto m = mp::MidiRecorder::registrationEvent(70001, true);
    MP_CHECK(m.isMetaEvent() && m.getMetaEventType() == 0x7F, "a sequencer-specific meta event");
    MP_CHECK(mp::MidiRecorder::readRegistration(m, id, on) && id == 70001 && on, "read back: the switch and its state");
    MP_CHECK(mp::MidiRecorder::readRegistration(mp::MidiRecorder::registrationEvent(5, false), id, on) && id == 5 && !on,
             "a switch put in");
    std::string organ;
    MP_CHECK(mp::MidiRecorder::readOrgan(mp::MidiRecorder::organEvent("Nancy"), organ) && organ == "Nancy",
             "the organ's name");
    MP_CHECK(!mp::MidiRecorder::readRegistration(mp::MidiRecorder::organEvent("Nancy"), id, on),
             "a name is no registration");
    const juce::uint8 other[] = {0xFF, 0x7F, 0x04, 0x00, 0x00, 0x41, 0x01};
    MP_CHECK(!mp::MidiRecorder::readRegistration(juce::MidiMessage(other, 7), id, on),
             "another program's sequencer event is left alone");
    MP_CHECK(!mp::MidiRecorder::readRegistration(juce::MidiMessage::noteOn(1, 60, 1.0f), id, on), "a note is none");
  }
};
static RecorderRegistrationEventsTest g_recorderRegistrationEvents;

class RecorderRegistrationPlaybackTest final : public mp::test::Test {
public:
  RecorderRegistrationPlaybackTest()
      : Test("functional.audio.recorder-registration-playback", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    MP_CHECK(loadMinimal(proc), "the organ loads");
    MP_CHECK(!proc.switchEngaged(kPrincipal), "the stop starts in");

    // The stop drawn with the mouse, then a note: no MIDI moved the stop.
    proc.recorder().startRecording();
    render(proc, 4);
    proc.setSwitchEngaged(kPrincipal, true);
    render(proc, 4);
    proc.pushMidi(kConsole, juce::MidiMessage::noteOn(1, 60, 100.0f));
    render(proc, 4);
    proc.pushMidi(kConsole, juce::MidiMessage::noteOff(1, 60));
    render(proc, 4);
    proc.recorder().stopRecording();
    MP_CHECK(proc.recorder().hasRegistration(), "the take holds its registration");
    MP_CHECK(proc.recorder().registrationCount() >= 2,
             "the stop as it stood and its move: " + std::to_string(proc.recorder().registrationCount()));
    MP_CHECK(proc.recorder().eventCount() == 2, "the note and its release, counted alone");

    // Put in again, then played back: the take draws it before its note.
    proc.setSwitchEngaged(kPrincipal, false);
    proc.recorder().startPlayback();
    render(proc, 2);
    MP_CHECK(!proc.switchEngaged(kPrincipal), "the take opens on its own registration: the stop in");
    render(proc, 5);
    MP_CHECK(proc.switchEngaged(kPrincipal), "and draws the stop where the player drew it");
    render(proc, 12);
    MP_CHECK(!proc.recorder().isPlaying(), "the take has ended");

    // Saved and read back: the file keeps the registration and the organ.
    const juce::File file =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-registration-take.mid");
    MP_CHECK(proc.saveTake(file), "the take is saved");
    proc.recorder().clear();
    MP_CHECK(proc.loadTake(file), "and loaded");
    MP_CHECK(proc.recorder().hasRegistration() && proc.recorder().organName() == proc.organModel().organName,
             "with its registration and its organ");
    MP_CHECK(proc.recorder().eventCount() == 2, "and its notes");
    proc.setSwitchEngaged(kPrincipal, false);
    proc.recorder().startPlayback();
    render(proc, 20);
    MP_CHECK(proc.switchEngaged(kPrincipal), "the loaded take draws the stop");

    // The same file read as another organ's take: its notes, no registration.
    mp::MidiRecorder other;
    MP_CHECK(other.loadFromFile(file), "the file reads in a recorder of its own");
    other.setOrganName("Another organ");
    const juce::File foreign =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-registration-foreign.mid");
    MP_CHECK(other.saveToFile(foreign), "saved as another organ's take");
    MP_CHECK(proc.loadTake(foreign), "the other organ's take loads");
    MP_CHECK(!proc.recorder().hasRegistration() && proc.recorder().registrationCount() == 0,
             "without its registration");
    MP_CHECK(proc.recorder().eventCount() == 2, "with its notes");

    // A plain MIDI reader sees the notes; the registration is meta data.
    juce::FileInputStream in(file);
    juce::MidiFile mf;
    MP_CHECK(in.openedOk() && mf.readFrom(in), "any reader opens the file");
    int notes = 0;
    for (int t = 0; t < mf.getNumTracks(); ++t)
      for (int i = 0; i < mf.getTrack(t)->getNumEvents(); ++i)
        notes += mf.getTrack(t)->getEventPointer(i)->message.isNoteOnOrOff() ? 1 : 0;
    MP_CHECK(notes == 2, "and finds the note and its release");
    file.deleteFile();
    foreign.deleteFile();
  }
};
static RecorderRegistrationPlaybackTest g_recorderRegistrationPlayback;

// A console button that toggles the stop: played back with the take's own
// registration, the button's message stays out, or it would put the stop
// back in.
class RecorderRegistrationToggleTest final : public mp::test::Test {
public:
  RecorderRegistrationToggleTest() : Test("functional.audio.recorder-registration-toggle", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    MP_CHECK(loadMinimal(proc), "the organ loads");
    mp::MidiBinding button;
    button.source.kind = mp::MidiSourceKind::ControlChange;
    button.source.channel = 16;
    button.source.number = 30;
    button.source.deviceId = kConsole;
    button.targetKind = mp::MidiTargetKind::Switch;
    button.targetId = kPrincipal;
    button.trigger = mp::MidiTrigger::Toggle;
    proc.midiMap().setBindingsFor(mp::MidiTargetKind::Switch, kPrincipal, {button});

    proc.recorder().startRecording();
    render(proc, 2);
    proc.pushMidi(kConsole, juce::MidiMessage::controllerEvent(16, 30, 127));
    render(proc, 2);
    MP_CHECK(proc.switchEngaged(kPrincipal), "the button draws the stop");
    proc.pushMidi(kConsole, juce::MidiMessage::noteOn(1, 60, 100.0f));
    render(proc, 2);
    proc.pushMidi(kConsole, juce::MidiMessage::noteOff(1, 60));
    render(proc, 2);
    proc.recorder().stopRecording();

    proc.recorder().startPlayback();
    render(proc, 20);
    MP_CHECK(proc.switchEngaged(kPrincipal),
             "played back, the stop is drawn once: the take puts it in, then draws it, and the button stays out");
  }
};
static RecorderRegistrationToggleTest g_recorderRegistrationToggle;

}  // namespace

#endif
