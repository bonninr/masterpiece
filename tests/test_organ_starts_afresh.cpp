// What belongs to one organ alone: the folder set for it by hand, its room,
// its extra couplers. An organ whose file says nothing of them starts without
// them, whichever organ was open before it, and a room whose file is away
// stays named for when it is back.
#ifdef MP_TEST_HAS_AUDIO

#include "SmallOrgan.h"

#include "../src/mp_audio/SettingsArchive.h"

#ifdef MP_TEST_HAS_API
#include "../src/mp_api/ControlModel.h"
#endif

namespace {

using mp::test::Category;
using mp::test::SmallOrgan;

juce::File temporary(const juce::String& name) {
  return juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name);
}

juce::File writeRoom(const juce::String& name) {
  const auto file = temporary(name);
  file.deleteFile();
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
  juce::AudioBuffer<float> room(1, 4800);
  room.clear();
  room.setSample(0, 0, 0.9f);
  room.setSample(0, 2400, 0.4f);
  w->writeFromAudioSampleBuffer(room, 0, 4800);
  return file;
}

void setRoom(mp::MasterpieceProcessor& p, const juce::File& room, float wet) {
  MP_CHECK(p.convolver().loadImpulseResponse(room), "the room loads");
  p.convolver().setMix(wet);
  p.convolver().setEnabled(true);
  p.markSettingsDirty();
}

// An organ whose folder was set by hand, with a room and extra couplers, and
// then one that has never been opened.
class NextOrganTest final : public mp::test::Test {
public:
  NextOrganTest() : Test("functional.settings.afresh.next-organ", Category::Functional) {}
  void run() override {
    const auto room = writeRoom("mp-afresh-next.wav");
    SmallOrgan first("mp-afresh-first", 2, 7111), second("mp-afresh-second", 2, 7112);
    // The second organ's sound has a name of its own.
    const auto sounds = second.root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    MP_CHECK(sounds.getChildFile("tone.wav").moveFileTo(sounds.getChildFile("other.wav")), "renamed");
    second.odf.replaceWithText(second.odf.loadFileAsString().replace("tone.wav", "other.wav"));

    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    p.setOrganRootOverride(first.root);
    MP_CHECK(p.loadOrgan(first.odf, 0, false).ok, "the first organ loads from the folder set by hand");
    p.setProgramCouplers(true);
    p.setBassCouplers(true);
    setRoom(p, room, 0.4f);
    p.saveSettingsIfDirty();
    const auto fileOf = [&p](const SmallOrgan& o) { return p.settingsFileFor(o.odf).loadFileAsString(); };
    MP_CHECK(fileOf(first).contains("\nroot "), "its folder is in its file");

    const auto r = p.loadOrgan(second.odf, 0, false);
    MP_CHECK(r.ok && r.samples.missing == 0, "the second finds its samples in its own folder: " +
                                                 std::to_string(r.samples.missing) + " missing");
    MP_CHECK(p.organRootOverride() == juce::File(), "no folder is set for it");
    MP_CHECK(!p.programCouplers() && !p.bassCouplers(), "it has no extra couplers");
    MP_CHECK(!p.convolver().hasImpulseResponse() && !p.convolver().enabled(), "and no room");
    p.markSettingsDirty();
    p.saveSettingsIfDirty();
    MP_CHECK(!fileOf(second).contains("\nroot "), "and its file names no folder");

    MP_CHECK(p.loadOrgan(first.odf, 0, false).ok, "the first again");
    MP_CHECK(p.organRootOverride() == first.root && p.programCouplers() && p.bassCouplers(),
             "has its folder and its couplers");
    MP_CHECK(p.convolver().enabled() && p.convolver().impulseResponseFile() == room, "and its room");
    p.releaseResources();
    room.deleteFile();
  }
};
NextOrganTest g_nextOrgan;

// A room on a drive that is not there today.
class RoomAwayTest final : public mp::test::Test {
public:
  RoomAwayTest() : Test("functional.settings.afresh.room-away", Category::Functional) {}
  void run() override {
    const auto roomA = writeRoom("mp-afresh-a.wav"), roomB = writeRoom("mp-afresh-b.wav");
    const auto away = temporary("mp-afresh-away.wav");
    away.deleteFile();
    SmallOrgan a("mp-afresh-room-a", 1, 7113), b("mp-afresh-room-b", 1, 7114);
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(a.odf, 0, false).ok, "the first organ loads");
      setRoom(p, roomA, 0.4f);
      p.saveSettingsIfDirty();
      MP_CHECK(p.loadOrgan(b.odf, 0, false).ok, "the second loads");
      setRoom(p, roomB, 0.2f);
      p.saveSettingsIfDirty();
      p.releaseResources();
    }
    MP_CHECK(roomA.moveFileTo(away), "the first organ's room is away");
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(b.odf, 0, false).ok && p.convolver().impulseResponseFile() == roomB,
               "the second organ has its room");
      MP_CHECK(p.loadOrgan(a.odf, 0, false).ok, "the first loads");
      MP_CHECK(!p.convolver().hasImpulseResponse(), "and plays with no room, not with the other organ's");
      p.markSettingsDirty();
      p.saveSettingsIfDirty();
      MP_CHECK(p.settingsFileFor(a.odf).loadFileAsString().contains(roomA.getFullPathName()),
               "its file names its room still");
      MP_CHECK(p.loadOrgan(b.odf, 0, false).ok && p.convolver().impulseResponseFile() == roomB,
               "the second organ still has its own");
      MP_CHECK(away.moveFileTo(roomA), "the room is back");
      MP_CHECK(p.loadOrgan(a.odf, 0, false).ok, "the first loads once more");
      MP_CHECK(p.convolver().enabled() && p.convolver().impulseResponseFile() == roomA &&
                   std::abs(p.convolver().mix() - 0.4f) < 1e-3f,
               "in its room, as it was set");
      p.releaseResources();
    }
    roomA.deleteFile();
    roomB.deleteFile();
  }
};
RoomAwayTest g_roomAway;

// Clear organ settings, as the menu does it: the files go, then the organ
// loads again.
class ClearedOrganTest final : public mp::test::Test {
public:
  ClearedOrganTest() : Test("functional.settings.afresh.cleared", Category::Functional) {}
  void run() override {
    const auto room = writeRoom("mp-afresh-cleared.wav");
    SmallOrgan organ("mp-afresh-clear", 2, 7115);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    p.setOrganRootOverride(organ.root);
    MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    p.setProgramCouplers(true);
    setRoom(p, room, 0.4f);
    p.saveEverythingPending();
    juce::File backup;
    juce::String error;
    MP_CHECK(mp::settings::clear(mp::MasterpieceProcessor::settingsRoot(), juce::String(p.organKey()),
                                 mp::settings::programVersion(), backup, error),
             "its settings are cleared: " + error.toStdString());
    p.holdSavesUntilReload();
    MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "it loads again");
    MP_CHECK(!p.convolver().hasImpulseResponse() && !p.convolver().enabled(), "with no room");
    MP_CHECK(!p.programCouplers(), "no extra couplers");
    MP_CHECK(p.organRootOverride() == juce::File(), "and no folder set by hand");
    p.releaseResources();
    room.deleteFile();
  }
};
ClearedOrganTest g_clearedOrgan;

// The setup assistant run again while an organ is open: what it saves is every
// organ's start, and that organ's own lines are not in it.
class DefaultsFromOpenOrganTest final : public mp::test::Test {
public:
  DefaultsFromOpenOrganTest() : Test("functional.settings.afresh.defaults", Category::Functional) {}
  void run() override {
    const auto room = writeRoom("mp-afresh-defaults.wav");
    SmallOrgan open("mp-afresh-open", 2, 7116), other("mp-afresh-other", 2, 7117);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    p.setOrganRootOverride(open.root);
    MP_CHECK(p.loadOrgan(open.odf, 0, false).ok, "an organ loads");
    p.setProgramCouplers(true);
    p.setBassCouplers(true);
    p.setPedalManual(802);
    setRoom(p, room, 0.4f);
    p.setReleaseTailMs(300);
    MP_CHECK(p.saveGlobalDefaults(), "the defaults are saved");
    const auto text = p.globalSettingsFile().loadFileAsString();
    for (const char* line : {"\nroot ", "\npedalmanual ", "\nprogramcouplers 1", "\nbasscouplers 1", "\nreverb 1"})
      MP_CHECK(!text.contains(line), "this organ's own line is not among them: " + juce::String(line).trim().toStdString());
    MP_CHECK(text.contains("\nreleasetail 300"), "a loading choice is");

    mp::MasterpieceProcessor next;
    next.prepareToPlay(48000.0, 256);
    next.loadGlobalDefaults();
    MP_CHECK(next.loadOrgan(other.odf, 0, false).ok, "another organ, on another day");
    next.markSettingsDirty();
    next.saveSettingsIfDirty();
    MP_CHECK(!next.programCouplers() && !next.bassCouplers() &&
                 !next.settingsFileFor(other.odf).loadFileAsString().contains("\npedalmanual "),
             "starts with no couplers and no pedal manual of the first");
    MP_CHECK(!next.convolver().hasImpulseResponse() && next.organRootOverride() == juce::File(),
             "and with neither its room nor its folder");
    next.releaseResources();
    p.releaseResources();
    room.deleteFile();
  }
};
DefaultsFromOpenOrganTest g_defaultsFromOpenOrgan;

// How a note let go early ends is the organ's choice, and off at first.
class ShortNoteReleaseKeptTest final : public mp::test::Test {
public:
  ShortNoteReleaseKeptTest() : Test("functional.settings.short-note-release", Category::Functional) {}
  void run() override {
    using Kind = mp::MasterpieceProcessor::ShortNoteRelease;
    SmallOrgan organ("mp-short-release", 1, 7192);
    Kind before = Kind::Recorded;
    for (const Kind next : {Kind::Scaled, Kind::Faded, Kind::Recorded}) {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
      MP_CHECK(p.shortNoteRelease() == before, "with the choice made before: " + std::to_string(static_cast<int>(before)));
      p.setShortNoteRelease(next);
      p.markSettingsDirty();
      MP_CHECK(p.saveSettingsIfDirty(), "another one is saved");
      const auto text = p.settingsFileFor(organ.odf).loadFileAsString();
      MP_CHECK(next == Kind::Recorded ? !text.contains("releaseshortgain")
                                      : text.contains("\nreleaseshortgain " + juce::String(static_cast<int>(next))),
               "in the organ's file");
      before = next;
    }
  }
};
ShortNoteReleaseKeptTest g_shortNoteReleaseKept;

#ifdef MP_TEST_HAS_API
// The room turned on and its wet share, set over the network: kept with the
// organ, as on the Reverb page.
class RoomOverNetworkTest final : public mp::test::Test {
public:
  RoomOverNetworkTest() : Test("functional.settings.afresh.room-over-network", Category::Functional) {}
  void run() override {
    using mp::api::ControlModel;
    using mp::api::Error;
    using mp::api::ProgramProp;
    const auto room = writeRoom("mp-afresh-network.wav");
    SmallOrgan organ("mp-afresh-net", 1, 7118);
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(organ.odf, 0, false).ok, "the organ loads");
    setRoom(p, room, 0.2f);
    p.saveSettingsIfDirty();
    ControlModel m(p);
    MP_CHECK(m.setProgram(ProgramProp::RoomWet, 55) == Error::None, "the wet share is set");
    MP_CHECK(p.saveSettingsIfDirty(), "and saved");
    MP_CHECK(p.settingsFileFor(organ.odf).loadFileAsString().contains("\nreverb 1 0.55"), "with the organ");
    MP_CHECK(m.setProgram(ProgramProp::RoomOn, 0) == Error::None, "the room is turned off");
    MP_CHECK(p.saveSettingsIfDirty(), "and saved");
    MP_CHECK(p.settingsFileFor(organ.odf).loadFileAsString().contains("\nreverb 0 0.55"), "as off");
    p.releaseResources();
    room.deleteFile();
  }
};
RoomOverNetworkTest g_roomOverNetwork;
#endif

}  // namespace

#endif
