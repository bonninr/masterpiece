// Offline bounce in the plugin (#1466): a host that renders faster than real
// time gets what playing live gives. Streamed samples are waited for, the
// room is in effect from the first block, and the time a block takes says
// nothing about the computer keeping up.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_core/Utf8Path.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <string>
#include <thread>
#include <vector>

namespace {

namespace fs = std::filesystem;
using mp::test::Category;

constexpr double kRate = 44100.0;
constexpr int kBlock = 256;
constexpr int kIdleBlocks = 100;
constexpr int kPlayBlocks = 300;

struct Take {
  std::vector<float> left, right;
  int64_t underruns = 0;
  int64_t reads = 0;
  bool roomReady = false;
  bool waited = false;
};

// The organ played as a host plays it: idle blocks, then a chord held for
// most of a second and released. Live, the idle blocks come at the pace of a
// device, and the room is in by the time the chord starts; offline they come
// back to back. `head`: 0 holds every release whole; above 0, the releases
// stream from the disk past a head of that many frames.
Take play(const juce::File& odf, const juce::File& room, bool offline, int64_t head) {
  Take t;
  mp::MasterpieceProcessor proc;
  // Each take reads the files: a cache from the take before would hold the
  // releases whole.
  proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
  // The samples as recorded: the takes compare the disk path with the memory one.
  proc.setTuneAtLoad(false);
  proc.setStreamReleases(head > 0);
  if (head > 0) proc.setStreamHeadFrames(head);
  proc.prepareToPlay(kRate, kBlock);
  proc.setNonRealtime(offline);
  MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
  if (!proc.convolver().hasImpulseResponse()) proc.convolver().loadImpulseResponse(room);
  proc.convolver().setEnabled(true);
  proc.convolver().setMix(0.3f);
  juce::AudioBuffer<float> buf(2, kBlock);
  juce::MidiBuffer none;
  for (int b = 0; b < kIdleBlocks; ++b) {
    buf.clear();
    proc.processBlock(buf, none);
    if (!offline) std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  t.roomReady = proc.convolver().ready();
  t.waited = proc.voiceEngine().waitsForStreams();
  for (int b = 0; b < kPlayBlocks; ++b) {
    juce::MidiBuffer midi;
    // The organ's channels count from the pedal: with no pedal, its one
    // manual is channel 2.
    for (int key : {40, 44, 47}) {
      if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(2, key, 0.8f), 0);
      if (b == 180) midi.addEvent(juce::MidiMessage::noteOff(2, key), 0);
    }
    buf.clear();
    proc.processBlock(buf, midi);
    t.left.insert(t.left.end(), buf.getReadPointer(0), buf.getReadPointer(0) + kBlock);
    t.right.insert(t.right.end(), buf.getReadPointer(1), buf.getReadPointer(1) + kBlock);
  }
  t.underruns = proc.streamUnderruns();
  t.reads = proc.voiceEngine().streamReads();
  proc.releaseResources();
  proc.settingsFileFor(odf).deleteFile();
  return t;
}

double worstOf(const Take& a, const Take& b) {
  double worst = a.left.size() == b.left.size() ? 0.0 : 1.0;
  for (size_t i = 0; i < std::min(a.left.size(), b.left.size()); ++i) {
    worst = std::max(worst, static_cast<double>(std::fabs(a.left[i] - b.left[i])));
    worst = std::max(worst, static_cast<double>(std::fabs(a.right[i] - b.right[i])));
  }
  return worst;
}

float peakOf(const Take& t) {
  float peak = 0.0f;
  for (float v : t.left) peak = std::max(peak, std::fabs(v));
  return peak;
}

class OfflineBounceTest final : public mp::test::Test {
public:
  OfflineBounceTest() : Test("functional.playing.offline-bounce", Category::Functional) {}
  void run() override {
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_offline_bounce";
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    mp::TestSoundOptions o;
    o.sampleRate = static_cast<int>(kRate);
    o.firstKey = 36;
    o.lastKey = 48;
    o.keyStep = 6;
    o.roomSeconds = 1.0;
    const mp::TestSoundResult r = mp::writeTestSound(mp::utf8Of(dir), o);
    MP_CHECK(r.ok, "the organ is written: " + r.error);
    const juce::File odf(juce::String::fromUTF8(r.organFile.u8string().c_str()));
    const juce::File room(juce::String::fromUTF8(r.roomFile.u8string().c_str()));
    // Only a release in a file of its own, with no loop and no marker,
    // streams: every pipe gets the same one, two seconds of a fading tone, in
    // every take.
    {
      const juce::File rel = odf.getParentDirectory().getChildFile("release.wav");
      juce::AudioBuffer<float> tone(2, static_cast<int>(kRate * 2));
      for (int i = 0; i < tone.getNumSamples(); ++i) {
        const double t = i / kRate;
        const auto v = static_cast<float>(0.1 * std::exp(-2.0 * t) * std::sin(2.0 * 3.14159265358979 * 220.0 * t));
        tone.setSample(0, i, v);
        tone.setSample(1, i, v);
      }
      {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(
            new juce::FileOutputStream(rel), kRate, 2, 16, {}, 0));
        MP_CHECK(w != nullptr && w->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples()),
                 "the release file is written");
      }
      juce::StringArray lines;
      lines.addLines(odf.loadFileAsString());
      juce::StringArray out;
      for (const auto& line : lines) {
        out.add(line);
        if (!line.startsWith("Pipe") || !line.endsWith(".wav")) continue;
        const juce::String key = line.upToFirstOccurrenceOf("=", false, false);
        out.add(key + "LoadRelease=N");
        out.add(key + "ReleaseCount=1");
        out.add(key + "Release001=release.wav");
      }
      MP_CHECK(odf.replaceWithText(out.joinIntoString("\r\n")), "the organ gets its release file");
    }

    const Take live = play(odf, room, false, 0);
    MP_CHECK(peakOf(live) > 0.01f, "live, the chord sounds: peak " + std::to_string(peakOf(live)));
    MP_CHECK(live.roomReady, "live, the room is in before the chord");
    MP_CHECK(!live.waited, "live, the engine never waits for the disk");

    // Offline, every sample held whole: the room in from the first block.
    const Take bounce = play(odf, room, true, 0);
    MP_CHECK(bounce.roomReady, "offline, the room is in with no pause");
    MP_CHECK(bounce.waited, "offline, the engine waits for the disk");
    const double whole = worstOf(live, bounce);
    MP_CHECK(whole == 0.0, "offline, bit for bit the live take: worst " + std::to_string(whole));

    // Offline, the releases streamed past a head of 4096 frames, the least
    // the loader keeps.
    const Take streamed = play(odf, room, true, 4096);
    MP_CHECK(streamed.reads > 0, "the streamed bounce reads from the disk: " + std::to_string(streamed.reads));
    MP_CHECK(streamed.underruns == 0, "with no underrun: " + std::to_string(streamed.underruns));
    const double viaDisk = worstOf(live, streamed);
    // The ring holds the file's frames as read, the resident copy as stored:
    // the two conversions round apart by a few parts in a billion.
    MP_CHECK(viaDisk < 1e-6, "streamed, the live take within -120 dB: worst " + juce::String(viaDisk, 12).toStdString());

    fs::remove_all(dir, ec);
  }
};
OfflineBounceTest g_offlineBounce;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
