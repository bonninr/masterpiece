// Test Sound, the organ Masterpiece generates for itself (#882): it is written
// complete or not at all, the same on any number of threads, its definition
// converts and loads with one manual, one stop and a swell, and it sounds.
#include "MpTest.h"
#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/TestSound.h"
#include "../src/mp_core/Utf8Path.h"
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/MasterpieceProcessor.h"
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>

namespace {

namespace fs = std::filesystem;
using mp::test::Category;

// A few keys and a short room: the shape of the real organ in a fraction of
// the time.
mp::TestSoundOptions smallOrgan(int threads) {
  mp::TestSoundOptions o;
  o.firstKey = 36;
  o.lastKey = 48;
  o.keyStep = 6;
  o.roomSeconds = 1.0;
  o.threads = threads;
  return o;
}

fs::path freshFolder(const char* name) {
  std::error_code ec;
  const fs::path dir = fs::temp_directory_path(ec) / name;
  fs::remove_all(dir, ec);
  fs::create_directories(dir, ec);
  return dir;
}

std::string bytes(const fs::path& p) {
  std::ifstream f(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(f), {});
}

class TestSoundOrganTest final : public mp::test::Test {
public:
  TestSoundOrganTest() : Test("functional.odf.test-sound-organ", Category::Functional) {}
  void run() override {
    const fs::path one = freshFolder("mp_test_sound_1t");
    const fs::path four = freshFolder("mp_test_sound_4t");
    double last = -1.0;
    bool rising = true;
    const mp::TestSoundResult a = mp::writeTestSound(mp::utf8Of(one), smallOrgan(1), [&](double p) {
      rising = rising && p >= last;
      last = p;
      return true;
    });
    MP_CHECK(a.ok, "the organ is written: " + a.error);
    MP_CHECK(rising && last == 1.0, "progress rises to 1");
    // Keys 36, 42 and 48: one in six, and the last.
    MP_CHECK(a.samples == 3, "three keys are generated, got " + std::to_string(a.samples));
    MP_CHECK(fs::exists(a.organFile) && fs::exists(a.roomFile), "the definition and the room are there");
    MP_CHECK(mp::testSoundSourceKey(37, smallOrgan(1)) == 36 && mp::testSoundSourceKey(39, smallOrgan(1)) == 36 &&
                 mp::testSoundSourceKey(40, smallOrgan(1)) == 42 && mp::testSoundSourceKey(48, smallOrgan(1)) == 48,
             "each key sounds from the nearest generated key, the lower on a tie");

    const mp::TestSoundResult b = mp::writeTestSound(mp::utf8Of(four), smallOrgan(4));
    MP_CHECK(b.ok, "written on four threads: " + b.error);
    for (const char* f : {"036.wav", "042.wav", "048.wav", "room.wav"})
      MP_CHECK(bytes(one / "TestSound" / f) == bytes(four / "TestSound" / f),
               std::string(f) + " is the same on one thread and on four");

    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgue(a.organFile.string());
    MP_CHECK(rep.ok, "the definition converts: " + rep.error);
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(rep.xml, a.organFile.string(), o, m, d), "and loads");
    MP_CHECK(m.keyboards.size() == 1, "one manual");
    MP_CHECK(m.stops.size() == 1, "one stop");
    MP_CHECK(m.enclosures.size() == 1, "one swell");
    std::size_t pipes = 0;
    for (const auto& [id, r] : m.ranks) pipes += r.pipes.size();
    MP_CHECK(pipes == 13, "a pipe for every key, got " + std::to_string(pipes));

    // Stopped part way, it leaves nothing behind: no definition, no folder.
    const fs::path cut = freshFolder("mp_test_sound_cut");
    std::atomic<int> calls{0};
    const mp::TestSoundResult c = mp::writeTestSound(mp::utf8Of(cut), smallOrgan(2), [&](double) { return ++calls < 2; });
    MP_CHECK(!c.ok, "a cancelled generation reports it");
    MP_CHECK(!fs::exists(cut / "TestSound.organ") && !fs::exists(cut / "TestSound"), "and leaves nothing");

    std::error_code ec;
    fs::remove_all(one, ec);
    fs::remove_all(four, ec);
    fs::remove_all(cut, ec);
  }
};
TestSoundOrganTest g_testSoundOrgan;

// The folder of a user whose name has letters of any alphabet.
class TestSoundAnyFolderTest final : public mp::test::Test {
public:
  TestSoundAnyFolderTest() : Test("functional.odf.test-sound-any-folder", Category::Functional) {}
  void run() override {
    const fs::path top = freshFolder("mp_test_sound_names");
    const std::string names = "J\xc3\xb3zef \xd0\x98\xd0\xb2\xd0\xb0\xd0\xbd";
    const fs::path dir = top / mp::pathOf(names);
    const mp::TestSoundResult r = mp::writeTestSound(mp::utf8Of(dir), smallOrgan(0));
    MP_CHECK(r.ok && fs::exists(dir / "TestSound.organ"), "the test organ goes there: " + r.error);
    mp::BenchOrganOptions o;
    o.sampleRate = 8000;
    o.manuals = 1;
    o.stopsPerManual = 1;
    const mp::TestSoundResult b = mp::writeBenchOrgan(mp::utf8Of(dir), o);
    MP_CHECK(b.ok && fs::exists(dir / "PerformanceBench.organ"), "and the performance check's: " + b.error);
    std::error_code ec;
    fs::remove_all(top, ec);
  }
};
TestSoundAnyFolderTest g_testSoundAnyFolder;

#ifdef MP_TEST_HAS_AUDIO
class TestSoundPlaysTest final : public mp::test::Test {
public:
  TestSoundPlaysTest() : Test("functional.playing.test-sound-plays", Category::Functional) {}
  void run() override {
    const fs::path dir = freshFolder("mp_test_sound_play");
    const mp::TestSoundResult r = mp::writeTestSound(mp::utf8Of(dir), smallOrgan(0));
    MP_CHECK(r.ok, "the organ is written: " + r.error);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(44100.0, 256);
      const juce::File odf(juce::String::fromUTF8(r.organFile.u8string().c_str()));
      const juce::File settings = proc.settingsFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      juce::AudioBuffer<float> buf(2, 256);
      const auto peakOver = [&](int blocks, juce::MidiBuffer first) {
        float peak = 0.0f;
        for (int b = 0; b < blocks; ++b) {
          buf.clear();
          juce::MidiBuffer midi;
          if (b == 0) midi = first;
          proc.processBlock(buf, midi);
          peak = std::max(peak, buf.getMagnitude(0, buf.getNumSamples()));
        }
        return peak;
      };
      peakOver(8, {});
      juce::MidiBuffer on;
      // The organ's channels count from the pedal: with no pedal, its one
      // manual is channel 2.
      on.addEvent(juce::MidiMessage::noteOn(2, 40, 0.8f), 0);
      // Key 40 has no file of its own: it plays 42's, retuned.
      const float peak = peakOver(80, on);
      MP_CHECK(peak > 0.01f && peak < 1.0f, "a key sounds, peak " + std::to_string(peak));
      MP_CHECK(proc.voiceStats().activeVoices >= 1, "and its pipe speaks");
      settings.deleteFile();
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
TestSoundPlaysTest g_testSoundPlays;

// The device changes again and again while an organ loads on another thread,
// as a player switching interfaces during a load does: the load and the device
// both rebuilt the engine at once and the program crashed. Each load ends with
// the organ, which then plays at the last block size asked for.
class DeviceChangeDuringLoadTest final : public mp::test::Test {
public:
  DeviceChangeDuringLoadTest() : Test("functional.playing.device-change-during-load", Category::Functional) {}
  void run() override {
    const fs::path dir = freshFolder("mp_test_sound_device");
    mp::TestSoundOptions o;
    o.keyStep = 1;
    o.roomSeconds = 2.0;
    const mp::TestSoundResult r = mp::writeTestSound(mp::utf8Of(dir), o);
    MP_CHECK(r.ok, "the organ is written: " + r.error);
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      const juce::File odf(juce::String::fromUTF8(r.organFile.u8string().c_str()));
      const juce::File settings = proc.settingsFileFor(odf);
      const double rates[] = {44100.0, 96000.0, 22050.0, 48000.0};
      const int blocks[] = {1, 17, 4096, 64, 512};
      int during = 0, i = 0;
      for (int round = 0; round < 12; ++round) {
        std::atomic<bool> done{false};
        bool ok = false;
        std::thread loader([&] {
          ok = proc.loadOrgan(odf, 0, false).ok;
          done = true;
        });
        while (!done) {
          proc.releaseResources();
          proc.prepareToPlay(rates[i % 4], blocks[i % 5]);
          if (proc.organLoading()) ++during;
          ++i;
          std::this_thread::sleep_for(std::chrono::microseconds(200));
        }
        loader.join();
        MP_CHECK(ok, "load " + std::to_string(round + 1) + " ends with the organ");
      }
      MP_CHECK(during > 20, "the device changed during the loads, " + std::to_string(during) + " times");
      proc.releaseResources();
      proc.prepareToPlay(48000.0, 4096);
      juce::AudioBuffer<float> buf(2, 4096);
      float peak = 0.0f;
      bool finite = true;
      for (int b = 0; b < 12; ++b) {
        buf.clear();
        juce::MidiBuffer midi;
        if (b == 0) midi.addEvent(juce::MidiMessage::noteOn(2, 60, 0.8f), 0);
        proc.processBlock(buf, midi);
        for (int c = 0; c < 2; ++c)
          for (int s = 0; s < buf.getNumSamples(); ++s) finite = finite && std::isfinite(buf.getSample(c, s));
        peak = std::max(peak, buf.getMagnitude(0, buf.getNumSamples()));
      }
      MP_CHECK(finite && peak > 0.01f && peak < 1.0f, "the organ plays at 4096 frames, peak " + std::to_string(peak));
      settings.deleteFile();
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};

// A sample changed after its organ was cached is read again: the cache knows
// the sample files by name, size and time of change. The changed file keeps
// its size, as a corrected sample of the same length does.
class CacheSeesChangedSamplesTest final : public mp::test::Test {
public:
  CacheSeesChangedSamplesTest() : Test("functional.playing.cache-sees-changed-samples", Category::Functional) {}
  void run() override {
    const fs::path dir = freshFolder("mp_test_sound_cache");
    mp::TestSoundOptions o;
    o.roomSeconds = 1.0;
    const mp::TestSoundResult r = mp::writeTestSound(mp::utf8Of(dir), o);
    MP_CHECK(r.ok, "the organ is written: " + r.error);
    const juce::File odf(juce::String::fromUTF8(r.organFile.u8string().c_str()));
    const juce::File cache(juce::String::fromUTF8((dir / "cache").u8string().c_str()));
    const auto keyPeak = [&] {
      mp::MasterpieceProcessor proc;
      proc.setCacheDirectory(cache);
      proc.prepareToPlay(48000.0, 256);
      const juce::File settings = proc.settingsFileFor(odf);
      MP_CHECK(proc.loadOrgan(odf, 0, false).ok, "the organ loads");
      for (int i = 0; i < 600 && proc.cacheWriting(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
      juce::AudioBuffer<float> buf(2, 256);
      float peak = 0.0f;
      for (int b = 0; b < 60; ++b) {
        buf.clear();
        juce::MidiBuffer midi;
        if (b == 4) midi.addEvent(juce::MidiMessage::noteOn(2, 60, 0.8f), 0);
        proc.processBlock(buf, midi);
        peak = std::max(peak, buf.getMagnitude(0, buf.getNumSamples()));
      }
      settings.deleteFile();
      return peak;
    };
    const float first = keyPeak();
    MP_CHECK(first > 0.01f, "key 60 sounds, peak " + std::to_string(first));
    const float cached = keyPeak();
    MP_CHECK(std::abs(cached - first) < 0.1f * first, "and sounds the same from the cache, peak " + std::to_string(cached));

    // Key 60's sample silenced in place: the same size, a later time.
    const fs::path wav = dir / "TestSound" / "060.wav";
    std::string b = bytes(wav);
    const size_t data = b.find("data");
    MP_CHECK(data != std::string::npos && data + 8 < b.size(), "060.wav has its data");
    std::fill(b.begin() + static_cast<std::ptrdiff_t>(data + 8), b.end(), '\0');
    {
      std::ofstream f(wav, std::ios::binary | std::ios::trunc);
      f.write(b.data(), static_cast<std::streamsize>(b.size()));
    }
    const juce::File wavFile(juce::String::fromUTF8(wav.u8string().c_str()));
    wavFile.setLastModificationTime(wavFile.getLastModificationTime() + juce::RelativeTime::seconds(10));
    const float changed = keyPeak();
    MP_CHECK(changed < 0.001f, "the silenced sample is read again, not taken from the cache: peak " +
                                   std::to_string(changed));
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
DeviceChangeDuringLoadTest g_deviceChangeDuringLoad;
CacheSeesChangedSamplesTest g_cacheSeesChangedSamples;
#endif

}  // namespace
