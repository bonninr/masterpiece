#include "test_core.h"

// One tilt filter for every pipe sounding into a bus (#1569) gives the sound
// the filter on each pipe gives, with one thread or several.
class ChestTiltTest final : public mp::test::Test {
public:
  ChestTiltTest() : Test("functional.voice.chest-tilt", Category::Functional) {}

  // `pairs`: the voices on two mix pairs, each pair's buses rendered on its
  // own, one pair after the other in every block.
  static std::vector<float> play(bool chest, int threads, float brightness, float depth = 0.04f, float rate = 0.05f,
                                 bool pairs = false) {
    constexpr int kBlocks = 200, kFrames = 256, kVoices = 24;
    voicetest::Fixture fx;
    // A fundamental and a high harmonic, so the tilt has something to move.
    for (int i = 0; i < fx.attack.numFrames; ++i)
      fx.attack.frames[static_cast<size_t>(i)] = static_cast<float>(
          0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0) +
          0.3 * std::sin(2.0 * 3.141592653589793 * 7040.0 * i / 48000.0));
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 64, 2, kFrames);
    eng.setBusCount(2);
    eng.setSampleProvider(fx.provider());
    eng.setWindBrightness(brightness);
    eng.setChestTilt(chest);
    if (threads > 1) eng.setRenderThreads(threads, 1);
    for (int i = 0; i < kVoices; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.velocity = 100;
      st.ratio = 1.0 + 0.004 * i;
      st.gain = 0.05f;
      st.windIndex = i % 2;
      st.busIndex = (i / 2) % 2;
      st.mixBus = pairs ? (i / 4) % 2 : 0;
      st.windAmpDepth = 0.5f + 0.25f * static_cast<float>(i % 5);
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    mp::VoiceEngine::WindMod wind[2];
    std::vector<float> out;
    std::vector<float> plane[2][2];
    for (auto& bus : plane)
      for (auto& ch : bus) ch.assign(kFrames, 0.0f);
    float* b0[2] = {plane[0][0].data(), plane[0][1].data()};
    float* b1[2] = {plane[1][0].data(), plane[1][1].data()};
    float* const* buses[2] = {b0, b1};
    for (int b = 0; b < kBlocks; ++b) {
      for (int k = 0; k < 2; ++k) {
        wind[k].ampMul = 0.95f + depth * static_cast<float>(std::sin(static_cast<double>(rate) * b + 1.7 * k));
        wind[k].pitchRatio = 1.0;
      }
      eng.setWindMods(wind, 2);
      for (auto& bus : plane)
        for (auto& ch : bus) std::fill(ch.begin(), ch.end(), 0.0f);
      eng.beginBlock(kFrames);
      for (int p = 0; p < (pairs ? 2 : 1); ++p) {
        if (pairs)
          for (auto& bus : plane)
            for (auto& ch : bus) std::fill(ch.begin(), ch.end(), 0.0f);
        if (pairs)
          eng.renderBuses(buses, 2, 2, kFrames, p);
        else
          eng.renderBuses(buses, 2, 2, kFrames);
        for (auto& bus : plane)
          for (auto& ch : bus) out.insert(out.end(), ch.begin(), ch.end());
      }
    }
    return out;
  }

  static double db(const std::vector<float>& a, const std::vector<float>& ref) {
    double diff = 0.0, sig = 0.0;
    for (size_t i = 0; i < ref.size(); ++i) {
      const double d = static_cast<double>(a[i]) - ref[i];
      diff += d * d;
      sig += static_cast<double>(ref[i]) * ref[i];
    }
    return 10.0 * std::log10(std::max(diff, 1.0e-30) / std::max(sig, 1.0e-30));
  }

  void run() override {
    constexpr float on = mp::VoiceEngine::kWindBrightnessOn;
    for (const int threads : {1, 4}) {
      const auto perVoice = play(false, threads, on);
      const auto perChest = play(true, threads, on);
      const auto flat = play(true, threads, 0.0f);
      MP_CHECK(perVoice.size() == perChest.size() && !perVoice.empty(), "both renders have output");
      const double moved = db(perVoice, flat);
      const double gap = db(perChest, perVoice);
      std::printf("        %d thread(s): tilt moves the sound %.1f dB below it; one filter per chest and bus differs %.1f dB below it\n",
                  threads, moved, gap);
      MP_CHECK(moved > -40.0, "the tilt is audible in this setup");
      MP_CHECK(gap < -70.0, "one filter per chest and bus matches one per voice: " + std::to_string(gap) + " dB");
    }
    // Two mix pairs rendered one after the other: each pair keeps its own
    // filter memory.
    for (const int threads : {1, 4}) {
      const auto perVoice = play(false, threads, on, 0.04f, 0.05f, true);
      const auto perChest = play(true, threads, on, 0.04f, 0.05f, true);
      const double gap = db(perChest, perVoice);
      std::printf("        two pairs, %d thread(s): one filter per chest and bus differs %.1f dB below it\n", threads, gap);
      MP_CHECK(perVoice.size() == perChest.size() && gap < -70.0,
               "two pairs one after the other match one filter per voice: " + std::to_string(gap) + " dB");
    }
    const auto strongChest = play(true, 1, on, 0.2f, 0.25f);
    const auto strongVoice = play(false, 1, on, 0.2f, 0.25f);
    std::printf("        strong wind (0.2, 0.25 rad a block): one filter per chest and bus differs %.1f dB below the sound\n",
                db(strongChest, strongVoice));
    const auto one = play(true, 1, on);
    const auto four = play(true, 4, on);
    double worst = 0.0;
    for (size_t i = 0; i < one.size() && i < four.size(); ++i)
      worst = std::max(worst, static_cast<double>(std::fabs(one[i] - four[i])));
    std::printf("        1 thread against 4 helpers: largest difference %.2e\n", worst);
    MP_CHECK(one.size() == four.size() && worst < 1.0e-5, "four helpers match one thread: " + std::to_string(worst));
  }
};
static ChestTiltTest g_chestTilt;

// Once a pipe's valve closes, the chest no longer reaches it: what sounds is
// its release and the room. A releasing voice therefore keeps the wind it last
// spoke with. Following the chest instead slid every tail in pitch and level
// as the pressure recovered after a chord let go, which is exactly when a
// player hears it.
class ReleaseIgnoresWindTest final : public mp::test::Test {
public:
  ReleaseIgnoresWindTest()
    : Test("functional.voice.release-ignores-wind", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.velocity = 100;
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.windIndex = 0;

    mp::VoiceEngine::WindMod steady;          // nominal
    mp::VoiceEngine::WindMod sagged;
    sagged.ampMul = 0.5f;

    auto make = [&](mp::VoiceEngine& eng) {
      eng.prepare(48000.0, 64, 1);
      eng.setSampleProvider(fx.provider());
      eng.setWindMods(&steady, 1);
      eng.startVoice(st, 1);
    };
    std::vector<float> a(512), b(512);
    float* outA[1] = {a.data()};
    float* outB[1] = {b.data()};

    // While the key is down the wind is heard.
    mp::VoiceEngine held, heldSag;
    make(held);
    make(heldSag);
    heldSag.setWindMods(&sagged, 1);
    held.render(outA, 1, 512);
    heldSag.render(outB, 1, 512);
    MP_CHECK(voicetest::rms(b) < 0.75 * voicetest::rms(a),
             "a sustaining pipe follows its chest");

    // Once it is released, it does not.
    mp::VoiceEngine rel, relSag;
    make(rel);
    make(relSag);
    std::fill(a.begin(), a.end(), 0.0f);
    rel.render(outA, 1, 512);
    relSag.render(outA, 1, 512);
    rel.noteOff(1, mp::NoteRelease{});
    relSag.noteOff(1, mp::NoteRelease{});
    relSag.setWindMods(&sagged, 1);
    std::fill(a.begin(), a.end(), 0.0f);
    std::fill(b.begin(), b.end(), 0.0f);
    rel.render(outA, 1, 512);
    relSag.render(outB, 1, 512);
    MP_CHECK(voicetest::rms(a) > 0.0, "the release is sounding");
    MP_CHECK(std::fabs(voicetest::rms(a) - voicetest::rms(b)) < 1e-6,
             "a releasing pipe keeps the wind it last spoke with");
  }
};
static ReleaseIgnoresWindTest g_releaseIgnoresWind;

// A pipe's own share of its chest's movement (#821). Most sets trim it per
// layer, a flue far below a reed; read as full, every rank on a chest sagged
// alike, by as much as the most sensitive pipe on it.
class WindDepthPerPipeTest final : public mp::test::Test {
public:
  WindDepthPerPipeTest() : Test("functional.voice.wind-depth-per-pipe", Category::Functional) {}
  void run() override {
    using WM = mp::VoiceEngine::WindMod;
    WM sag;
    sag.ampMul = 0.8f;
    sag.pitchRatio = std::pow(2.0, -0.2 / 12.0);
    const WM full = mp::VoiceEngine::windForPipe(sag, 1.0f, 1.0);
    MP_CHECK(full.ampMul == sag.ampMul && full.pitchRatio == sag.pitchRatio,
             "a pipe at full depth takes the chest's values untouched");
    const WM quarter = mp::VoiceEngine::windForPipe(sag, 0.25f, 0.25);
    MP_CHECK(std::fabs(quarter.ampMul - 0.95f) < 1e-6f, "a quarter of the level's movement");
    MP_CHECK(std::fabs(12.0 * std::log2(quarter.pitchRatio) + 0.05) < 1e-9,
             "a quarter of the pitch's movement, in cents");
    WM empty;
    empty.ampMul = 0.0f;
    empty.supply = 0.0f;
    MP_CHECK(mp::VoiceEngine::windForPipe(empty, 0.25f, 0.25).ampMul == 0.0f,
             "an empty chest silences a pipe whatever its depth");
    WM draining;
    draining.supply = 0.5f;
    draining.ampMul = 0.5f * 0.65f;
    MP_CHECK(std::fabs(mp::VoiceEngine::windForPipe(draining, 0.0f, 1.0).ampMul - 0.5f) < 1e-6f,
             "a draining chest still starves a pipe that ignores the pressure's movement");

    // And in the engine: two pipes on one sagging chest, one at full depth
    // and one at a quarter.
    voicetest::Fixture fx;
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.velocity = 100;
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.windIndex = 0;
    WM steady;
    WM level;
    level.ampMul = 0.8f;
    const auto rmsWith = [&](const WM& wind, float depth) {
      mp::VoiceEngine eng;
      eng.prepare(48000.0, 512, 1);
      eng.setSampleProvider(fx.provider());
      eng.setWindMods(&wind, 1);
      eng.setWindBrightness(0.0f);  // the level alone; the tone has its own test
      mp::VoiceStart s = st;
      s.windAmpDepth = depth;
      eng.startVoice(s, 1);
      std::vector<float> out(512);
      float* ch[1] = {out.data()};
      eng.render(ch, 1, 512);
      return voicetest::rms(out);
    };
    const double ref = rmsWith(steady, 1.0f);
    const double fullDepth = rmsWith(level, 1.0f) / ref;
    const double quarterDepth = rmsWith(level, 0.25f) / ref;
    std::printf("    level on a chest at 0.8: full depth %.4f, quarter depth %.4f\n", fullDepth,
                quarterDepth);
    MP_CHECK(std::fabs(fullDepth - 0.8) < 1e-3, "a pipe at full depth follows the chest");
    MP_CHECK(std::fabs(quarterDepth - 0.95) < 1e-3, "a pipe at a quarter takes a quarter of it");
    MP_CHECK(rmsWith(steady, 0.25f) == ref, "a steady chest sounds the same at any depth");
  }
};
static WindDepthPerPipeTest g_windDepthPerPipe;

// A level that changes between blocks reaches a sounding pipe as a ramp
// across the next block (#1121). Held for the block, it stepped at every
// block boundary: a tremulant an organ makes with its wind crackled at the
// block rate. A level that does not change leaves the pipe as it was.
class BlockLevelRampTest final : public mp::test::Test {
public:
  BlockLevelRampTest() : Test("functional.voice.block-level-ramp", Category::Functional) {}
  void run() override {
    using WM = mp::VoiceEngine::WindMod;
    voicetest::Fixture fx;
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.velocity = 100;
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.windIndex = 0;
    constexpr int kBlock = 128;
    WM steadyWind, movingWind;
    mp::VoiceEngine steady, moving;
    for (auto* e : {&steady, &moving}) {
      e->prepare(48000.0, kBlock, 1);
      e->setSampleProvider(fx.provider());
      e->setWindBrightness(0.0f);  // the level alone; the tone has its own test
      e->startVoice(st, 1);
    }
    steady.setWindMods(&steadyWind, 1);
    moving.setWindMods(&movingWind, 1);
    std::vector<float> a(kBlock), b(kBlock);
    float* outA[1] = {a.data()};
    float* outB[1] = {b.data()};
    const auto block = [&] {
      std::fill(a.begin(), a.end(), 0.0f);
      std::fill(b.begin(), b.end(), 0.0f);
      steady.render(outA, 1, kBlock);
      moving.render(outB, 1, kBlock);
    };
    for (int i = 0; i < 4; ++i) {
      block();
      MP_CHECK(a == b, "an unchanged level sounds exactly as before");
    }
    // The chest falls to half between two blocks.
    movingWind.ampMul = 0.5f;
    block();
    // The level the moving pipe had, frame by frame, from the steady one.
    double first = -1.0, lastRatio = -1.0;
    int read = 0;
    for (int f = 0; f < kBlock; ++f) {
      if (std::fabs(a[static_cast<size_t>(f)]) < 0.02f) continue;
      const double r = b[static_cast<size_t>(f)] / a[static_cast<size_t>(f)];
      const double want = 1.0 - 0.5 * f / kBlock;
      MP_CHECK(std::fabs(r - want) < 0.01,
               "frame " + std::to_string(f) + " at " + std::to_string(r) + ", the ramp at " + std::to_string(want));
      if (first < 0.0) first = r;
      lastRatio = r;
      ++read;
    }
    std::printf("    level across the block after the chest fell to half: %.4f at first, %.4f at last (%d frames)\n",
                first, lastRatio, read);
    MP_CHECK(read > kBlock / 4, "enough frames read");
    // The next block holds the new level.
    block();
    for (int f = 0; f < kBlock; ++f)
      if (std::fabs(a[static_cast<size_t>(f)]) >= 0.02f)
        MP_CHECK(std::fabs(b[static_cast<size_t>(f)] / a[static_cast<size_t>(f)] - 0.5) < 1e-4,
                 "the level then holds at half");
  }
};
static BlockLevelRampTest g_blockLevelRamp;

#ifdef MP_TEST_HAS_AUDIO  // the processor and JUCE: full build only
// Several consoles push MIDI from their own threads at once. Every press has
// to reach the audio thread whole and exactly once: a slot read between a
// writer claiming it and filling it gave a lost or garbled message.
class MidiQueueThreadsTest final : public mp::test::Test {
public:
  MidiQueueThreadsTest()
    : Test("functional.midi.queue-from-threads", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    // The recorder takes a console's messages as they arrive, before anything
    // routes them: a count of what came through the queue. (A console set to
    // no keyboard lights no key, #942, so the drawn keys cannot count them.)
    proc.recorder().startRecording();
    // Four consoles, a channel each, 96 keys apiece, all at the same time.
    std::vector<std::thread> consoles;
    for (int c = 0; c < 4; ++c)
      consoles.emplace_back([&proc, c] {
        for (int note = 16; note < 112; ++note)
          proc.pushMidi(c + 1, juce::MidiMessage::noteOn(c + 1, note, 0.8f));
      });
    for (auto& t : consoles) t.join();
    for (int i = 0; i < 4; ++i) {
      buf.clear();
      proc.processBlock(buf, none);
    }
    proc.recorder().stopRecording();
    const int arrived = static_cast<int>(proc.recorder().eventCount());
    MP_CHECK(arrived == 4 * 96, "every press from every console arrives, got " +
                                    std::to_string(arrived) + " of 384");
    proc.releaseResources();
  }
};
static MidiQueueThreadsTest g_midiQueueThreads;

// A load stops at the memory limit instead of running the machine out of
// memory: the sample that would take it past the ceiling is not kept, the load
// says why it stopped, and under a generous limit the same load completes.
class MemoryLimitTest final : public mp::test::Test {
public:
  MemoryLimitTest() : Test("functional.samples.memory-limit", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-memory-limit");
    root.createDirectory();
    mp::OrganModel m;
    for (int n = 1; n <= 3; ++n) {
      const auto f = root.getChildFile("s" + juce::String(n) + ".wav");
      f.deleteFile();
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
      std::unique_ptr<juce::AudioFormatWriter> w(
          fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(0.05 * i)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
      w.reset();
      mp::SampleRef ref;
      ref.sampleId = n;
      ref.fileName = f.getFileName().toStdString();
      m.samples[n] = ref;
    }
    const auto rootPath = root.getFullPathName().toStdString();

    mp::LoadProgress tight;
    tight.resetBudget(1000);  // far less than one second of audio
    mp::SampleLibrary a;
    const auto ra = a.loadAll(m, rootPath, 0, mp::LoopSelection::Longest, &tight);
    MP_CHECK(tight.overBudget.load(), "the load says it stopped at the limit");
    MP_CHECK(tight.isCancelled(), "and it stopped");
    MP_CHECK(ra.loaded == 0, "no sample past the limit is kept");

    mp::LoadProgress roomy;
    roomy.resetBudget(int64_t(1) << 30);
    mp::SampleLibrary b;
    const auto rb = b.loadAll(m, rootPath, 0, mp::LoopSelection::Longest, &roomy);
    MP_CHECK(!roomy.overBudget.load() && rb.loaded == 3,
             "under a generous limit every sample loads");
    root.deleteRecursively();
  }
};
static MemoryLimitTest g_memoryLimit;

// Reopening the last organ is off unless chosen, the old key that was written
// on every save does not count as a choice, and an organ loaded when the
// program died is named at the next start and cleared by a clean exit.
class StartupSafetyTest final : public mp::test::Test {
public:
  StartupSafetyTest() : Test("functional.settings.startup-safety", Category::Functional) {}
  struct Keep {
    juce::File file;
    bool existed = false;
    juce::String content;
    explicit Keep(juce::File f) : file(std::move(f)) {
      existed = file.existsAsFile();
      if (existed) content = file.loadFileAsString();
    }
    ~Keep() {
      if (existed) file.replaceWithText(content);
      else file.deleteFile();
    }
  };
  void run() override {
    const juce::File odf(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor probe;
    Keep global(probe.globalSettingsFile());
    Keep organ(probe.settingsFileFor(odf));
    // A clean machine -- a CI runner -- has no settings folder yet, and a
    // file written into a folder that is not there is silently not written.
    global.file.getParentDirectory().createDirectory();

    global.file.replaceWithText("reopenlast 1\n");
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(!p.reopenLastOrgan(), "the old always-written key is not a choice");
    }
    global.file.replaceWithText("reopenlastorgan 1\n");
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(p.reopenLastOrgan(), "the new key is honoured");
      MP_CHECK(!p.startFullScreen(), "full screen at start is off by default (#1683)");
      p.setStartFullScreen(true);
      MP_CHECK(global.file.loadFileAsString().contains("startfullscreen 1"), "full screen at start is saved");
    }
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(p.startFullScreen(), "full screen at start is read back");
      p.setStartFullScreen(false);
      MP_CHECK(!global.file.loadFileAsString().contains("startfullscreen"), "off writes no key");
    }

    global.file.deleteFile();
    {
      mp::MasterpieceProcessor p;
      MP_CHECK(!p.reopenLastOrgan(), "reopening is off by default");
      p.setCrashGuard(true);
      p.loadOrgan(odf, 0, false);
      // No clean exit: the program "dies" here.
    }
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(p.crashedOrgan() == odf, "the next start names the organ it died with");
      p.setCrashGuard(true);
      p.loadOrgan(odf, 0, false);
      MP_CHECK(p.crashedOrgan() == odf,
               "a load in the new session does not rewrite what the last one did");
      p.clearRunningOrgan();  // a clean exit
    }
    {
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      MP_CHECK(p.crashedOrgan() == juce::File(), "after a clean exit nothing crashed");
    }
  }
};
static StartupSafetyTest g_startupSafety;

// An All Notes Off is a CHANNEL message. Releasing every manual on it let a
// keyboard that sends one of its own accord silence the rest of the console:
// press a key on one manual and the other manual's held notes stopped (#33).
class AllNotesOffChannelTest final : public mp::test::Test {
public:
  AllNotesOffChannelTest()
    : Test("functional.midi.all-notes-off-per-channel", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-issue33");
    root.deleteRecursively();
    const auto defs = root.getChildFile("OrganDefinitions");
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    defs.createDirectory();
    pkg.createDirectory();
    {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
      juce::StringPairArray meta;
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", "1000");
      meta.set("Loop0End", "47000");
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      juce::AudioBuffer<float> tone(1, 48000);
      for (int i = 0; i < 48000; ++i)
        tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 48000);
    }
    const auto odf = defs.getChildFile("two.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Two manuals</Identification_Name>"
        "<Identification_UniqueOrganID>33</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
        "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
        "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank><Rank><RankID>202</RankID><Name>B</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
        "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
        "<Pipe_SoundEngine01_Layer><LayerID>402</LayerID><PipeID>302</PipeID></Pipe_SoundEngine01_Layer>"
        "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
        "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>402</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
        "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "<Keyboard><KeyboardID>702</KeyboardID><Name>II</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
        "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division>"
        "<Division><DivisionID>802</DivisionID><Name>S</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "<KeyAction><SourceKeyboardID>702</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>802</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
        // II to I: manual I also plays division S while switch 1103 is drawn.
        "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>802</DestDivisionID>"
        "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys>"
        "<ConditionSwitchID>1103</ConditionSwitchID></KeyAction>"
        "</ObjectList><ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
        "<Stop><StopID>902</StopID><Name>B</Name><DivisionID>802</DivisionID><ControllingSwitchID>1102</ControllingSwitchID></Stop>"
        "</ObjectList><ObjectList ObjectType=\"StopRank\">"
        "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
        "<StopRank><StopID>902</StopID><RankID>202</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
        "</ObjectList><ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1102</SwitchID><Name>B</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>1103</SwitchID><Name>II to I</Name><Latching>Y</Latching></Switch>"
        "</ObjectList></Hauptwerk>");

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    proc.prepareToPlay(48000.0, 256);
    auto r = proc.loadOrgan(odf, 0, false);
    MP_CHECK(r.ok, "the two-manual organ loads");
    proc.setStopEngaged(901, true);
    proc.setStopEngaged(902, true);

    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](juce::MidiBuffer m) {
      buf.clear();
      proc.processBlock(buf, m);
    };
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    on.addEvent(juce::MidiMessage::noteOn(2, 36, 0.8f), 0);
    block(on);
    for (int i = 0; i < 4; ++i) block({});
    const int both = proc.voiceStats().activeVoices;
    MP_CHECK(both == 2, "a key held on each manual sounds, got " + std::to_string(both));

    // Manual II's keyboard sends All Notes Off on its own channel.
    juce::MidiBuffer off;
    off.addEvent(juce::MidiMessage::allNotesOff(2), 0);
    block(off);
    for (int i = 0; i < 400; ++i) block({});  // past any release
    MP_CHECK(proc.voiceStats().activeVoices == 1,
             "manual I is still held after manual II's All Notes Off");

    // #942: a device nobody has set up plays no manual and lights no key, on
    // the organ's own channel too. Many controllers send their pads as notes.
    proc.pushMidi(3, juce::MidiMessage::noteOn(2, 36, 0.8f));
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(proc.voiceStats().activeVoices == 1 && !proc.keyDownOnKeyboard(702, 36) &&
                 !proc.keyboardState().isNoteOn(2, 36),
             "a device with no keyboard set for it plays nothing, got " +
                 std::to_string(proc.voiceStats().activeVoices) + " voices");
    proc.pushMidi(3, juce::MidiMessage::noteOff(2, 36));
    block({});

    // The status line says so: a console that played on the organ's own
    // channels up to 0.9 is silent until its channels are set. The device,
    // its channel, and a count that moves with each such note.
    {
      const int keystation = proc.registerMidiDevice("Keystation 61");
      const auto before = proc.lastUnplayedNote();
      proc.pushMidi(keystation, juce::MidiMessage::noteOn(2, 36, 0.8f));
      for (int i = 0; i < 4; ++i) block({});
      proc.pushMidi(keystation, juce::MidiMessage::noteOff(2, 36));
      block({});
      const auto after = proc.lastUnplayedNote();
      MP_CHECK(after.count == before.count + 1 && after.deviceId == keystation && after.channel == 2,
               "the note that played no manual is kept with its device and channel");
      MP_CHECK(proc.unplayedNoteText(after) ==
                   "Keystation 61 plays no manual on channel 2: set its channel in Settings > MIDI > Keyboards",
               "and said with the device's name: " + proc.unplayedNoteText(after).toStdString());
      // A note with no device, the on-screen keys, is not the console's.
      juce::MidiBuffer screenOn, screenOff;
      screenOn.addEvent(juce::MidiMessage::noteOn(9, 40, 0.8f), 0);
      screenOff.addEvent(juce::MidiMessage::noteOff(9, 40), 0);
      block(screenOn);
      block(screenOff);
      MP_CHECK(proc.lastUnplayedNote().count == after.count, "a note from no device is not counted");

      // Channels set for the default console, as the keyboard step asked
      // after an upgrade sets them, play the organ loaded now.
      proc.setDefaultConsoleChannel(1, 2);  // the first manual's role, II here
      proc.applyDefaultConsoleNow();
      proc.pushMidi(keystation, juce::MidiMessage::noteOn(2, 36, 0.8f));
      for (int i = 0; i < 4; ++i) block({});
      MP_CHECK(proc.voiceStats().activeVoices == 2,
               "the device plays manual II once its channel is set, got " +
                   std::to_string(proc.voiceStats().activeVoices) + " voices");
      proc.pushMidi(keystation, juce::MidiMessage::noteOff(2, 36));
      for (int i = 0; i < 400; ++i) block({});
      proc.setDefaultConsoleChannel(1, 0);
      proc.clearChannelAssignments();
    }

    // And the same arriving from a device, the way a console delivers it,
    // once the player has chosen channel 2 for manual II: with no device
    // named, every device plays it.
    proc.setKeyboardForChannel(2, 702);
    proc.pushMidi(3, juce::MidiMessage::noteOn(2, 36, 0.8f));
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(proc.voiceStats().activeVoices == 2,
             "with channel 2 chosen for manual II, the device plays it, got " +
                 std::to_string(proc.voiceStats().activeVoices) + " voices");
    proc.pushMidi(3, juce::MidiMessage::allNotesOff(2));
    for (int i = 0; i < 400; ++i) block({});
    MP_CHECK(proc.voiceStats().activeVoices == 1,
             "a device's All Notes Off leaves the other manual sounding too");

    // #90: one spare tab steps a keyboard through manuals. A Johannus tab
    // sends one message going on and another going off, and each is a press.
    // General Cancel puts the keyboard back where it started.
    proc.clearChannelAssignments();
    proc.setKeyboardForChannel(1, 701);
    mp::MidiBinding tab;
    tab.source.kind = mp::MidiSourceKind::Note;
    tab.source.channel = 16;
    tab.source.number = 70;
    tab.targetKind = mp::MidiTargetKind::RouteKeyboard;
    tab.trigger = mp::MidiTrigger::Toggle;
    tab.latching = true;
    tab.targetId = mp::routeKeyboardTarget(701, 1);
    proc.midiMap().bind(tab);
    tab.targetId = mp::routeKeyboardTarget(702, 1);
    proc.midiMap().bind(tab);
    MP_CHECK(proc.midiMap().bindingsFor(mp::MidiTargetKind::RouteKeyboard, mp::routeKeyboardTarget(701, 1)).size() == 1 &&
                 proc.midiMap().bindingsFor(mp::MidiTargetKind::RouteKeyboard, mp::routeKeyboardTarget(702, 1)).size() == 1,
             "the same tab is kept for both manuals");
    juce::MidiBuffer tabOn, tabOff;
    tabOn.addEvent(juce::MidiMessage::noteOn(16, 70, 0.8f), 0);
    tabOff.addEvent(juce::MidiMessage::noteOff(16, 70), 0);
    block(tabOn);
    MP_CHECK(proc.keyboardForChannel(1) == 702, "the tab going on moves keyboard 1 to manual II");
    block(tabOff);
    MP_CHECK(proc.keyboardForChannel(1) == 701, "and going off moves it on again, back to manual I");
    block(tabOn);
    MP_CHECK(proc.keyboardForChannel(1) == 702, "round again");
    // The switch is the player's, saved with the program's settings: kept
    // as it was found.
    const juce::File global = proc.globalSettingsFile();
    const bool hadGlobal = global.existsAsFile();
    const juce::String keptGlobal = hadGlobal ? global.loadFileAsString() : juce::String();
    proc.setCancelResetsKeyboards(false);
    proc.pressGeneralCancel();
    MP_CHECK(proc.keyboardForChannel(1) == 702,
             "by default General Cancel leaves the keyboard where the tab put it");
    proc.setCancelResetsKeyboards(true);
    proc.pressGeneralCancel();
    MP_CHECK(proc.keyboardForChannel(1) == 701,
             "with the switch on, General Cancel puts it back on manual I");
    if (hadGlobal) global.replaceWithText(keptGlobal);
    else global.deleteFile();

    // #131: a coupler drawn while a key is held reaches the coupled division
    // at once, and pushed in lets it go, without the key moving.
    for (int i = 0; i < 400; ++i) block({});  // past every release above
    // General Cancel above pushed every stop in.
    proc.setStopEngaged(901, true);
    proc.setStopEngaged(902, true);
    block({});
    const int idle = proc.voiceStats().activeVoices;
    juce::MidiBuffer hold;
    hold.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
    block(hold);
    for (int i = 0; i < 4; ++i) block({});
    const int one = proc.voiceStats().activeVoices;
    MP_CHECK(one == idle + 1, "a key on manual I sounds its own division, got " +
                                  std::to_string(one - idle));
    proc.setSwitchEngaged(1103, true);
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(proc.voiceStats().activeVoices == one + 1,
             "drawing II to I while the key is held sounds division S at once, got " +
                 std::to_string(proc.voiceStats().activeVoices - idle));
    proc.setSwitchEngaged(1103, false);
    for (int i = 0; i < 400; ++i) block({});
    MP_CHECK(proc.voiceStats().activeVoices == one,
             "pushing it in lets division S go while the key stays down, got " +
                 std::to_string(proc.voiceStats().activeVoices - idle));

    // #240: two consoles on one channel, each bound to its own manual. A key
    // lights on the drawn manual it reached, and only there; lit by channel,
    // as before, either console lit both manuals.
    proc.clearChannelAssignments();
    proc.midiMap().clearKeyboardBindings();
    for (const auto& [device, manual] : {std::pair{5, mp::Id{701}}, std::pair{6, mp::Id{702}}}) {
      mp::MidiMap::KeyboardBinding kb;
      kb.deviceId = device;
      kb.channel = 1;
      kb.keyboardId = manual;
      proc.midiMap().addKeyboardBinding(kb);
    }
    proc.pushMidi(6, juce::MidiMessage::noteOn(1, 40, 0.8f));
    block({});
    MP_CHECK(proc.keyDownOnKeyboard(702, 40) && !proc.keyDownOnKeyboard(701, 40),
             "a key from the console bound to manual II lights manual II only");
    proc.pushMidi(6, juce::MidiMessage::noteOff(1, 40));
    block({});
    MP_CHECK(!proc.keyDownOnKeyboard(702, 40), "and goes dark when let go");

    // #804: a key held on manual I lights manual II while II to I is drawn.
    // Worked out every 33 ms of the block clock, which runs on the block size.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    const auto lookedAt = [&block] {
      for (int i = 0; i < 40; ++i) block({});
    };
    proc.pushMidi(5, juce::MidiMessage::noteOn(1, 43, 0.8f));
    lookedAt();
    MP_CHECK(proc.keyDownOnKeyboard(701, 43) && !proc.keyCoupledOnKeyboard(702, 43),
             "with the coupler in, the key lights its own manual only");
    proc.setSwitchEngaged(1103, true);
    lookedAt();
    MP_CHECK(proc.keyCoupledOnKeyboard(702, 43), "drawing the coupler lights the key on the coupled manual");
    MP_CHECK(!proc.keyCoupledOnKeyboard(701, 43), "and the manual played counts as played");
    proc.setShowPlayedKeys(false);
    proc.pushMidi(5, juce::MidiMessage::noteOff(1, 43));
    lookedAt();
    MP_CHECK(proc.keyCoupledOnKeyboard(702, 43), "with the keys not shown, nothing is worked out");
    proc.setShowPlayedKeys(true);
    lookedAt();
    MP_CHECK(!proc.keyCoupledOnKeyboard(702, 43), "and the coupled key goes dark with the key let go");
    proc.setSwitchEngaged(1103, false);
    proc.pushMidi(5, juce::MidiMessage::noteOn(1, 41, 0.8f));
    block({});
    MP_CHECK(proc.keyDownOnKeyboard(701, 41) && !proc.keyDownOnKeyboard(702, 41),
             "the other console lights manual I only");
    proc.pushMidi(5, juce::MidiMessage::noteOff(1, 41));
    block({});

    proc.releaseResources();
    settings.deleteFile();
    root.deleteRecursively();
  }
};
static AllNotesOffChannelTest g_allNotesOffChannel;

// Recording a real console. Its keys come through the processor's device
// queue, not the host's buffer, and the recorder only saw the latter: a
// recording made at a console held nothing but the on-screen keys.
class RecordConsoleTest final : public mp::test::Test {
public:
  RecordConsoleTest() : Test("functional.midi.record-console", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    proc.prepareToPlay(48000.0, 256);
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer none;
    proc.recorder().startRecording();
    buf.clear();
    proc.processBlock(buf, none);
    proc.pushMidi(1, juce::MidiMessage::noteOn(2, 60, 0.8f));
    buf.clear();
    proc.processBlock(buf, none);
    proc.pushMidi(1, juce::MidiMessage::noteOff(2, 60));
    buf.clear();
    proc.processBlock(buf, none);
    proc.recorder().stopRecording();
    MP_CHECK(proc.recorder().eventCount() == 2,
             "a console's note on and note off are recorded, got " +
                 std::to_string(proc.recorder().eventCount()));
    proc.releaseResources();
  }
};
static RecordConsoleTest g_recordConsole;

// Playback that ends with keys down lets them go (#325). A pipe has no decay:
// stopped part-way, the chord of that instant sounded until Panic.
class PlaybackStopReleasesTest final : public mp::test::Test {
public:
  PlaybackStopReleasesTest()
      : Test("functional.midi.playback-stop-releases", Category::Functional) {}
  void run() override {
    mp::MidiRecorder rec;
    rec.prepare(48000.0);
    // The events of the block being played back: the recorder hands them
    // back, each with the console it came from.
    std::vector<mp::MidiRecorder::Playback> out;
    auto noteOffs = [](const std::vector<mp::MidiRecorder::Playback>& v) {
      std::vector<std::pair<int, int>> offs;
      for (const auto& e : v)
        if (e.message.isNoteOff())
          offs.emplace_back(e.message.getChannel(), e.message.getNoteNumber());
      return offs;
    };
    // A take of three blocks: a key down in the first, another in the second,
    // both let go in the third.
    rec.startRecording();
    juce::MidiBuffer b;
    b.addEvent(juce::MidiMessage::noteOn(2, 60, 0.8f), 0);
    rec.process(b, 256, out);
    b.clear();
    b.addEvent(juce::MidiMessage::noteOn(3, 64, 0.8f), 0);
    rec.process(b, 256, out);
    b.clear();
    b.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
    b.addEvent(juce::MidiMessage::noteOff(3, 64), 0);
    rec.process(b, 256, out);
    rec.stopRecording();

    // Stopped after the first block: its key is let go, and only that one.
    rec.startPlayback();
    b.clear();
    rec.process(b, 256, out);
    rec.stopPlayback();
    b.clear();
    b.addEvent(juce::MidiMessage::noteOn(1, 40, 0.8f), 0);  // the player's own key
    rec.process(b, 256, out);
    const auto stopped = noteOffs(out);
    MP_CHECK(stopped.size() == 1 && stopped[0] == std::make_pair(2, 60),
             "stopping playback lets go of the key it was holding, got " +
                 std::to_string(stopped.size()) + " note-offs");
    b.clear();
    rec.process(b, 256, out);
    MP_CHECK(noteOffs(out).empty(), "and says so once");

    // Played to the end: the take lets go of its own keys, nothing is added.
    rec.startPlayback();
    for (int i = 0; i < 3; ++i) {
      b.clear();
      rec.process(b, 256, out);
    }
    MP_CHECK(!rec.isPlaying(), "the take ends after its last event");
    b.clear();
    rec.process(b, 256, out);
    MP_CHECK(noteOffs(out).empty(), "a take that lets go of its keys adds no note-offs");

    // Begun again from the top while a key is down: let go before it restarts.
    rec.startPlayback();
    b.clear();
    rec.process(b, 256, out);
    rec.startPlayback();
    b.clear();
    rec.process(b, 256, out);
    bool offFirst = false;
    for (const auto& e : out) {
      const auto& m = e.message;
      if (m.isNoteOff() && m.getNoteNumber() == 60) offFirst = true;
      if (m.isNoteOn() && m.getNoteNumber() == 60) {
        MP_CHECK(offFirst, "a restart lets the key go before it plays it again");
        break;
      }
    }
    MP_CHECK(offFirst, "a restart lets go of the key that was down");
  }
};
static PlaybackStopReleasesTest g_playbackStopReleases;
#endif // MP_TEST_HAS_AUDIO

class VoiceEngineRenderTest final : public mp::test::Test {
public:
  VoiceEngineRenderTest()
    : Test("functional.voice.render", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 64, 1);
    eng.setSampleProvider(fx.provider());

    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};

    // Silence before anything is played: an engine that hums at rest is broken.
    eng.render(out, 1, 512);
    MP_CHECK(voicetest::rms(buf) == 0.0, "an idle engine renders exact silence");
    MP_CHECK(eng.activeVoiceCount() == 0, "no voices active at rest");

    mp::VoiceStart start;
    start.pipe = &fx.pipe;
    start.layer = &fx.pipe.layers[0];
    start.attackIndex = 0;
    start.velocity = 100;
    start.ratio = 1.0;
    start.gain = 1.0f;

    const int slot = eng.startVoice(start, 1);
    MP_CHECK(slot >= 0, "a voice starts when its sample is resident");
    MP_CHECK(eng.activeVoiceCount() == 1, "exactly one voice is sounding");

    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512);
    const double sounding = voicetest::rms(buf);
    MP_CHECK(sounding > 0.1, "a sounding voice actually produces audio");

    // Gain is honoured, and the engine mixes additively.
    mp::VoiceEngine quiet;
    quiet.prepare(48000.0, 64, 1);
    quiet.setSampleProvider(fx.provider());
    start.gain = 0.5f;
    quiet.startVoice(start, 1);
    std::vector<float> qbuf(512, 0.0f);
    float* qout[1] = {qbuf.data()};
    quiet.render(qout, 1, 512);
    MP_CHECK(std::fabs(voicetest::rms(qbuf) / sounding - 0.5) < 0.05,
             "voice gain scales the rendered level");

    // A start whose sample is not resident must stay silent, not fault.
    mp::VoiceEngine none;
    none.prepare(48000.0, 8, 1);
    none.setSampleProvider([](mp::Id) -> const mp::SampleBuffer* { return nullptr; });
    start.gain = 1.0f;
    MP_CHECK(none.startVoice(start, 1) < 0,
             "a voice whose audio is missing does not start");
    MP_CHECK(none.stats().samplesMissing == 1, "the missing sample is counted");
    std::fill(buf.begin(), buf.end(), 0.0f);
    none.render(out, 1, 512);
    MP_CHECK(voicetest::rms(buf) == 0.0, "a missing sample renders silence");
  }
};
static VoiceEngineRenderTest g_voiceRender;

class VoiceEngineLifecycleTest final : public mp::test::Test {
public:
  VoiceEngineLifecycleTest()
    : Test("functional.voice.lifecycle", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 16, 1);
    eng.setSampleProvider(fx.provider());

    mp::VoiceStart start;
    start.pipe = &fx.pipe;
    start.layer = &fx.pipe.layers[0];
    start.velocity = 90;
    const int slot = eng.startVoice(start, 7);
    MP_CHECK(slot >= 0, "voice started");

    std::vector<float> buf(4096, 0.0f);
    float* out[1] = {buf.data()};

    // Hold well past the end of the attack: the loop must keep it speaking.
    // Without looping the sample would run out after 4800 frames.
    for (int i = 0; i < 20; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 4096);
    }
    MP_CHECK(eng.activeVoiceCount() == 1,
             "a held note keeps sounding via its sustain loop");
    MP_CHECK(voicetest::rms(buf) > 0.1, "the looped note is still audible");
    MP_CHECK(eng.voice(slot).phase == mp::VoicePhase::Loop,
             "the voice reached its loop phase");

    // Key off: the voice must switch to the release sample, then decay away.
    mp::NoteRelease rel;
    rel.velocity = 64;
    rel.holdTimeMs = 1700;
    eng.setReleaseLogging(true);
    eng.noteOff(7, rel);
    MP_CHECK(eng.voice(slot).phase == mp::VoicePhase::Release,
             "note-off puts the voice into release");
    MP_CHECK(eng.voice(slot).sampleId == 2,
             "the release sample replaces the attack");
    MP_CHECK(eng.voice(slot).cursor == 0.0,
             "the release plays from its head");
    // --log-releases: the key-off is recorded as it happened.
    std::vector<mp::VoiceEngine::ReleaseEvent> events;
    MP_CHECK(eng.takeReleaseEvents(events) == 0 && events.size() == 1,
             "one release recorded, none dropped");
    MP_CHECK(events[0].attackSampleId == 1 && events[0].releaseSampleId == 2 &&
                 events[0].chosen == 0 && events[0].releaseCount == 1 &&
                 events[0].heldMs == 1700 && events[0].attackLooping &&
                 events[0].startFrame == 0 && events[0].releaseFrames > 0,
             "the release log names the attack, the release, its length and start");
    events.clear();
    MP_CHECK(eng.takeReleaseEvents(events) == 0 && events.empty(),
             "an event is taken once");

    bool decayed = false;
    for (int i = 0; i < 40 && !decayed; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 4096);
      decayed = eng.activeVoiceCount() == 0;
    }
    MP_CHECK(decayed, "a released voice eventually frees its slot");

    // A layer may override the file's own loop: the same sample can be shared
    // by layers that loop it differently, so the loop belongs to the voice.
    {
      voicetest::Fixture ov;
      // The synthesised attack loops over its second half (2400..4800).
      mp::VoiceEngine e;
      e.prepare(48000.0, 4, 1);
      e.setSampleProvider(ov.provider());
      mp::VoiceStart s3;
      s3.pipe = &ov.pipe;
      s3.layer = &ov.pipe.layers[0];
      s3.loopStartOverride = 100;
      s3.loopEndOverride = 300;
      const int i3 = e.startVoice(s3, 5);
      MP_CHECK(i3 >= 0, "voice with a loop override started");
      MP_CHECK(e.voice(i3).loopStart == 100 && e.voice(i3).loopEnd == 300,
               "the declared loop overrides the file's own");

      // An override that does not fit the audio must be ignored, not clamped:
      // a clamped loop invents a pitch.
      mp::VoiceStart s4 = s3;
      s4.loopStartOverride = 10;
      s4.loopEndOverride = 999999;
      const int i4 = e.startVoice(s4, 6);
      MP_CHECK(i4 >= 0, "voice with an impossible override still starts");
      MP_CHECK(e.voice(i4).loopStart == ov.attack.loopStart,
               "an out-of-range override falls back to the file's loop");
    }

    // A one-shot must ignore the file's loop entirely. "-1 means use the
    // file's loop" cannot express "do not loop", which is exactly what a
    // noise, a percussive rank and a release all need.
    {
      voicetest::Fixture os;
      mp::VoiceEngine e;
      e.prepare(48000.0, 4, 1);
      e.setSampleProvider(os.provider());
      mp::VoiceStart s6;
      s6.pipe = &os.pipe;
      s6.layer = &os.pipe.layers[0];
      s6.oneShot = true;
      const int i6 = e.startVoice(s6, 9);
      MP_CHECK(i6 >= 0, "one-shot voice started");
      MP_CHECK(!e.voice(i6).loops(),
               "a one-shot ignores the sample's own loop");

      // A one-shot must also override an explicit loop request: the flag is
      // the stronger statement.
      mp::VoiceStart s7 = s6;
      s7.loopStartOverride = 100;
      s7.loopEndOverride = 300;
      const int i7 = e.startVoice(s7, 10);
      MP_CHECK(i7 >= 0 && !e.voice(i7).loops(),
               "one-shot beats an explicit loop override");

      // And it must actually stop: run past the sample length and the slot
      // has to come back.
      std::vector<float> ob(4096, 0.0f);
      float* op[1] = {ob.data()};
      bool freed = false;
      for (int i = 0; i < 8 && !freed; ++i) {
        e.render(op, 1, 4096);
        freed = e.activeVoiceCount() == 0;
      }
      MP_CHECK(freed, "a one-shot ends and frees its voice");
    }

    // A release must never inherit the attack's loop, or it would sustain
    // forever instead of decaying.
    {
      voicetest::Fixture rf;
      mp::VoiceEngine e;
      e.prepare(48000.0, 4, 1);
      e.setSampleProvider(rf.provider());
      mp::VoiceStart s5;
      s5.pipe = &rf.pipe;
      s5.layer = &rf.pipe.layers[0];
      const int i5 = e.startVoice(s5, 8);
      MP_CHECK(i5 >= 0 && e.voice(i5).loops(), "attack is looping");
      mp::NoteRelease r5;
      e.noteOff(8, r5);
      MP_CHECK(!e.voice(i5).loops(), "a release does not loop");
    }

    // A rank with no release sample must fade, not click off.
    voicetest::Fixture bare;
    bare.pipe.layers[0].releases.clear();
    mp::VoiceEngine e2;
    e2.prepare(48000.0, 8, 1);
    e2.setSampleProvider(bare.provider());
    mp::VoiceStart s2;
    s2.pipe = &bare.pipe;
    s2.layer = &bare.pipe.layers[0];
    const int slot2 = e2.startVoice(s2, 3);
    MP_CHECK(slot2 >= 0, "voice started on a rank without releases");
    e2.noteOff(3, rel);
    MP_CHECK(e2.voice(slot2).phase == mp::VoicePhase::Release,
             "a rank without releases still enters release");
    MP_CHECK(e2.activeVoiceCount() == 1,
             "it fades rather than vanishing on the same sample");
  }
};
static VoiceEngineLifecycleTest g_voiceLifecycle;

class VoiceReleaseTailTest final : public mp::test::Test {
 public:
  VoiceReleaseTailTest()
      : Test("functional.voice.release-tail", Category::Functional) {}
  void run() override {
    // A one-second release tail: the room, not the pipe. The old code faded
    // every release to silence in 120 ms, so a tail this long never survived
    // note-off on any real sample set.
    mp::SampleBuffer attack = voicetest::makeTone(440.0, 48000.0, 4800);
    mp::SampleBuffer tail = voicetest::makeTone(440.0, 48000.0, 48000, 1, false);
    mp::Pipe pipe;
    pipe.pipeId = 100;
    pipe.midiNote = 69;
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    mp::ReleaseSample r;
    r.id = 21;
    r.sample.sampleId = 2;
    layer.releases.push_back(r);
    pipe.layers.push_back(std::move(layer));
    auto provider = [&](mp::Id id) -> const mp::SampleBuffer* {
      if (id == 1) return &attack;
      if (id == 2) return &tail;
      return nullptr;
    };

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1);
    eng.setSampleProvider(provider);
    mp::VoiceStart start;
    start.pipe = &pipe;
    start.layer = &pipe.layers[0];
    start.velocity = 90;
    start.ratio = 1.0;
    start.gain = 1.0f;
    const int slot = eng.startVoice(start, 7);
    MP_CHECK(slot >= 0, "voice started");

    std::vector<float> buf(4096, 0.0f);
    float* out[1] = {buf.data()};
    for (int i = 0; i < 4; ++i) eng.render(out, 1, 4096);

    mp::NoteRelease rel;
    rel.velocity = 64;
    eng.noteOff(7, rel);
    MP_CHECK(eng.voice(slot).phase == mp::VoicePhase::Release,
             "note-off puts the voice into release");
    MP_CHECK(eng.voice(slot).sampleId == 2,
             "the release sample replaces the attack");

    // 0.3 s after note-off: the old 120 ms fade would have silenced this.
    for (int i = 0; i < 3; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 4096);
    }
    MP_CHECK(voicetest::rms(buf) > 0.1,
             "a real release tail still speaks past the old 120 ms fade");

    // The tail must still end: play to the end of the one-second file and the
    // slot has to come back.
    bool freed = false;
    for (int i = 0; i < 40 && !freed; ++i) {
      eng.render(out, 1, 4096);
      freed = eng.activeVoiceCount() == 0;
    }
    MP_CHECK(freed, "a finished tail frees its voice");
  }
};
static VoiceReleaseTailTest g_voiceReleaseTail;

class VoiceReleaseCrossfadeTest final : public mp::test::Test {
 public:
  VoiceReleaseCrossfadeTest()
      : Test("functional.voice.release-crossfade", Category::Functional) {}
  void run() override {
    // Opposed DC levels: attack holds +0.5, the tail is recorded at -0.5. A
    // hard swap steps a full 1.0 in one frame (the click); the overlap
    // crossfade must walk it linearly over the authored 28 ms instead, and
    // the tail must then speak at its full recorded level.
    mp::SampleBuffer attack = voicetest::makeTone(440.0, 48000.0, 4800);
    for (auto& s : attack.frames) s = 0.5f;
    mp::SampleBuffer tail = voicetest::makeTone(440.0, 48000.0, 48000, 1, false);
    for (auto& s : tail.frames) s = -0.5f;
    mp::Pipe pipe;
    pipe.pipeId = 100;
    pipe.midiNote = 69;
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    mp::ReleaseSample r;
    r.id = 21;
    r.sample.sampleId = 2;
    r.releaseCrossfadeMs = 28.0; // what Nancy authors on its releases
    layer.releases.push_back(r);
    pipe.layers.push_back(std::move(layer));
    auto provider = [&](mp::Id id) -> const mp::SampleBuffer* {
      if (id == 1) return &attack;
      if (id == 2) return &tail;
      return nullptr;
    };

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1);
    eng.setSampleProvider(provider);
    mp::VoiceStart start;
    start.pipe = &pipe;
    start.layer = &pipe.layers[0];
    start.velocity = 90;
    start.ratio = 1.0;
    start.gain = 1.0f;
    MP_CHECK(eng.startVoice(start, 7) >= 0, "voice started");

    std::vector<float> buf(4096, 0.0f);
    float* out[1] = {buf.data()};
    for (int i = 0; i < 4; ++i) eng.render(out, 1, 4096);

    mp::NoteRelease rel;
    rel.velocity = 64;
    eng.noteOff(7, rel);

    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 4096);
    double worst = 0.0;
    for (size_t i = 1; i < 1408; ++i)
      worst = std::max(
          worst, static_cast<double>(std::fabs(buf[i] - buf[i - 1])));
    MP_CHECK(worst < 0.05,
             "the 28 ms crossfade walks the 1.0 level step instead of jumping "
             "it");
    double mean = 0.0;
    for (size_t i = 2048; i < buf.size(); ++i) mean += buf[i];
    mean /= static_cast<double>(buf.size() - 2048);
    MP_CHECK(std::fabs(mean + 0.5) < 0.05,
             "past the crossfade the tail speaks at its recorded level");
  }
};
static VoiceReleaseCrossfadeTest g_voiceReleaseCrossfade;

// A release that starts in phase with the attack it follows (#525).
//
// Through the crossfade the attack's loop and the release's head sound
// together. Started at its first frame, the release meets the loop wherever
// the key let go: in phase the two add, out of phase they cancel, and the
// level dips by the timing of the key. Aligned, the dip is the same at every
// note-off point.
class VoiceReleasePhaseAlignTest final : public mp::test::Test {
 public:
  VoiceReleasePhaseAlignTest()
      : Test("functional.voice.release-phase-align", Category::Functional) {}

  struct Result {
    double lowest = 0.0;  // the quietest period through the crossfade
    bool aligned = false;
    double alignFrames = 0.0;
    int64_t startFrame = -1;
  };

  // 200 Hz at 48 kHz: 240 frames a period. The attack loops seamlessly over
  // its second half; the release is the same pipe decaying from phase 0.
  static Result play(int offsetFrames, bool engineAligns, bool rowAsks,
                     bool silentAttack) {
    constexpr double kHz = 200.0;
    mp::SampleBuffer attack = voicetest::makeTone(kHz, 48000.0, 9600);
    if (silentAttack)
      for (auto& s : attack.frames) s = 0.0f;
    mp::SampleBuffer tail = voicetest::makeTone(kHz, 48000.0, 48000, 1, false);
    for (int i = 0; i < tail.numFrames; ++i)
      tail.frames[static_cast<size_t>(i)] *=
          static_cast<float>(std::exp(-i / (48000.0 * 0.2)));
    mp::Pipe pipe;
    pipe.pipeId = 100;
    pipe.midiNote = 55;
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    a.sample.resolvedPitchHz = kHz;
    layer.attacks.push_back(a);
    mp::ReleaseSample r;
    r.id = 21;
    r.sample.sampleId = 2;
    r.sample.resolvedPitchHz = kHz;
    r.releaseCrossfadeMs = 50.0;
    r.phaseAlign = rowAsks;
    layer.releases.push_back(r);
    pipe.layers.push_back(std::move(layer));
    auto provider = [&](mp::Id id) -> const mp::SampleBuffer* {
      if (id == 1) return &attack;
      if (id == 2) return &tail;
      return nullptr;
    };

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1);
    eng.setSampleProvider(provider);
    eng.setReleasePhaseAlign(engineAligns);
    eng.setReleaseLogging(true);
    mp::VoiceStart start;
    start.pipe = &pipe;
    start.layer = &pipe.layers[0];
    start.velocity = 90;
    start.ratio = 1.0;
    start.gain = 1.0f;
    Result res;
    if (eng.startVoice(start, 7) < 0) return res;

    // Well into the loop, then a fraction of a period more.
    std::vector<float> buf(4096, 0.0f);
    float* out[1] = {buf.data()};
    for (int i = 0; i < 2; ++i) eng.render(out, 1, 4096);
    if (offsetFrames > 0) eng.render(out, 1, offsetFrames);

    mp::NoteRelease rel;
    rel.velocity = 64;
    eng.noteOff(7, rel);
    std::vector<mp::VoiceEngine::ReleaseEvent> events;
    eng.takeReleaseEvents(events);
    if (!events.empty()) {
      res.aligned = events.back().aligned;
      res.alignFrames = static_cast<double>(events.back().alignFrames);
      res.startFrame = events.back().startFrame;
    }

    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 4096);
    // Through the 2400-frame crossfade, one period at a time.
    res.lowest = 1e9;
    for (int at = 0; at + 240 <= 2400; at += 60) {
      double acc = 0.0;
      for (int i = at; i < at + 240; ++i)
        acc += static_cast<double>(buf[static_cast<size_t>(i)]) *
               buf[static_cast<size_t>(i)];
      res.lowest = std::min(res.lowest, std::sqrt(acc / 240.0));
    }
    return res;
  }

  // The spread of the quietest point across twelve note-off times one period
  // apart, in dB.
  static double spreadDb(bool engineAligns, bool* allAligned,
                         double* largestShift) {
    double lo = 1e9, hi = 0.0;
    bool all = true;
    double shift = 0.0;
    for (int k = 0; k < 12; ++k) {
      const Result r = play(k * 20, engineAligns, true, false);
      lo = std::min(lo, r.lowest);
      hi = std::max(hi, r.lowest);
      all = all && r.aligned;
      shift = std::max(shift, r.alignFrames);
    }
    if (allAligned != nullptr) *allAligned = all;
    if (largestShift != nullptr) *largestShift = shift;
    return 20.0 * std::log10(hi / std::max(lo, 1e-9));
  }

  void run() override {
    bool alignedAll = false;
    double shift = 0.0;
    const double aligned = spreadDb(true, &alignedAll, &shift);
    const double asRecorded = spreadDb(false, nullptr, nullptr);
    const std::string figures = " (aligned " + std::to_string(aligned) + " dB, as recorded " +
                                std::to_string(asRecorded) + " dB)";
    MP_CHECK(asRecorded > 6.0,
             "sanity: started at its first frame, the release dips by the "
             "timing of the key" + figures);
    MP_CHECK(aligned < 1.0,
             "in phase, the dip is the same whenever the key lets go" + figures);
    MP_CHECK(alignedAll, "every release that asks is aligned");
    MP_CHECK(shift >= 0.0 && shift < 240.0,
             "the start moves forward by less than one period");

    // Every release, as GrandOrgue aligns every release (#565).
    const Result notAsked = play(100, true, false, false);
    MP_CHECK(notAsked.aligned && notAsked.startFrame > 0,
             "a release whose definition does not ask is put in phase all the same");
    const Result switchedOff = play(100, false, true, false);
    MP_CHECK(!switchedOff.aligned && switchedOff.startFrame == 0,
             "with alignment switched off, a release starts at its first frame");
    const Result silent = play(100, true, true, true);
    MP_CHECK(!silent.aligned && silent.startFrame == 0,
             "after a silent attack the release starts at its first frame");
    const Result asked = play(100, true, true, false);
    MP_CHECK(asked.aligned && asked.startFrame > 0,
             "sanity: the same release after a sounding attack is moved");
  }
};
static VoiceReleasePhaseAlignTest g_voiceReleasePhaseAlign;

// A key struck again while it is still down.
//
// The processor keeps one note id per key and hands it to the voice engine.
// Striking the same key twice without a release used to overwrite that id,
// which orphaned the first note's voices: nothing held their handle any more,
// so no note-off could ever reach them, and an organ pipe has no decay to hide
// it. A piece full of repeated notes silted up as it played.
//
// Tested at the voice engine, because that is the JUCE-free half and the
// invariant belongs there: releasing a note id must stop every voice started
// under it, and a second note id must not strand the first.
class VoiceRetriggerTest final : public mp::test::Test {
public:
  VoiceRetriggerTest()
      : Test("functional.voice.retrigger", Category::Functional) {}

  void run() override {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 16, 4);
    eng.setSampleProvider(fx.provider());

    mp::VoiceStart start;
    start.pipe = &fx.pipe;
    start.layer = &fx.pipe.layers[0];
    start.velocity = 90;

    MP_CHECK(eng.startVoice(start, 100) >= 0, "first strike sounds");
    MP_CHECK(eng.startVoice(start, 101) >= 0, "second strike sounds");
    MP_CHECK(eng.activeVoiceCount() == 2, "both are running");

    std::vector<float> buf(4096, 0.0f);
    float* out[1] = {buf.data()};
    eng.render(out, 1, 4096);

    // Release only the SECOND id, which is what the old code could still
    // reach. The first must still be running -- that is the orphan.
    eng.noteOff(101, mp::NoteRelease{});
    for (int i = 0; i < 40; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 4096);
    }
    MP_CHECK(eng.activeVoiceCount() >= 1,
             "releasing one id leaves the other sounding -- an orphan, if "
             "nothing holds its id");

    // Releasing the first id must stop it. If this fails the engine has lost
    // track of the note, and no amount of care in the caller can recover it.
    eng.noteOff(100, mp::NoteRelease{});
    for (int i = 0; i < 200; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 4096);
    }
    MP_CHECK(eng.activeVoiceCount() == 0,
             "every voice stops once its own id is released");
  }
};
static VoiceRetriggerTest g_voiceRetrigger;

// A voice started part-way into a block begins there (MIDI files and hosts
// give each note its place in the block). The frames before stay silent, and
// from its place on the voice is the same one started at a block's start,
// moved along by that many frames.
class VoiceStartOffsetTest final : public mp::test::Test {
public:
  VoiceStartOffsetTest() : Test("functional.voice.start-offset", Category::Functional) {}
  static std::vector<float> render(int offset, int blocks) {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, 256);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.startOffset = offset;
    eng.startVoice(st, 1);
    std::vector<float> all, buf(256);
    float* out[1] = {buf.data()};
    for (int b = 0; b < blocks; ++b) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 256);
      all.insert(all.end(), buf.begin(), buf.end());
    }
    return all;
  }
  void run() override {
    const auto plain = render(0, 4);
    const auto later = render(100, 4);
    double before = 0.0;
    for (int i = 0; i < 100; ++i) before += std::fabs(later[static_cast<size_t>(i)]);
    MP_CHECK(before == 0.0, "nothing sounds before the voice's place in the block");
    double worst = 0.0;
    for (size_t i = 100; i < later.size(); ++i)
      worst = std::max(worst, static_cast<double>(std::fabs(later[i] - plain[i - 100])));
    MP_CHECK(worst < 1e-6, "from there it is the same voice, a hundred frames later (worst " +
                               std::to_string(worst) + ")");
    double level = 0.0;
    for (float v : later) level = std::max(level, static_cast<double>(std::fabs(v)));
    MP_CHECK(level > 0.1, "and it sounds");
    // A place past the block carries into the next one.
    const auto next = render(300, 4);
    double first = 0.0;
    for (int i = 0; i < 300; ++i) first += std::fabs(next[static_cast<size_t>(i)]);
    MP_CHECK(first == 0.0 && std::fabs(next[310]) > 0.0f, "a place past the block falls in the next");
  }
};
static VoiceStartOffsetTest g_voiceStartOffset;

// A virtuoso passage through the engine: two hundred notes, a new one every
// 37 frames (about 1300 a second, far past any hand), in blocks of 256, so
// that most land part-way into a block and many in the block after the one
// they were given in. Each note is a constant level, so the output at every
// frame is the count of notes begun by then, and a note that started a frame
// early or late, or not at all, shows as a wrong step. None may be dropped or
// stolen: the pool holds them all.
class VirtuosoPassageTest final : public mp::test::Test {
public:
  VirtuosoPassageTest() : Test("functional.voice.virtuoso-passage", Category::Functional) {}
  void run() override {
    constexpr int kBlock = 256;
    constexpr int kNotes = 200;
    constexpr int kGap = 37;
    voicetest::Fixture fx;
    // A level of one, held: every frame of the sample is 1, looped.
    fx.attack.numChannels = 1;
    fx.attack.sampleRate = 48000.0;
    fx.attack.numFrames = 4800;
    fx.attack.frames.assign(4800, 1.0f);
    fx.attack.loopStart = 2400;
    fx.attack.loopEnd = 4800;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 256, 1, kBlock);
    eng.setSampleProvider(fx.provider());

    std::vector<float> all, buf(kBlock);
    float* out[1] = {buf.data()};
    int next = 0;
    const int blocks = (kNotes * kGap) / kBlock + 4;
    for (int b = 0; b < blocks; ++b) {
      const int blockStart = b * kBlock;
      // The notes whose frame falls in this block, started at their place.
      while (next < kNotes && next * kGap < blockStart + kBlock) {
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.ratio = 1.0;
        st.gain = 1.0f;
        st.startOffset = next * kGap - blockStart;
        MP_CHECK(eng.startVoice(st, static_cast<uint64_t>(next + 1)) >= 0, "every note finds a voice");
        ++next;
      }
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, kBlock);
      all.insert(all.end(), buf.begin(), buf.end());
    }
    int wrong = 0, firstWrong = -1;
    for (size_t f = 0; f < all.size(); ++f) {
      const int expected = std::min(kNotes, static_cast<int>(f) / kGap + 1);
      if (std::fabs(all[f] - static_cast<float>(expected)) > 1e-3f) {
        if (firstWrong < 0) firstWrong = static_cast<int>(f);
        ++wrong;
      }
    }
    MP_CHECK(wrong == 0, "every note begins on its own frame (" + std::to_string(wrong) +
                             " frames wrong, the first at " + std::to_string(firstWrong) + ")");
    MP_CHECK(eng.stats().startsDropped == 0 && eng.stats().stolenVoices == 0,
             "and none is dropped or stolen");
    MP_CHECK(eng.activeVoiceCount() == kNotes, "all two hundred are sounding at the end");
  }
};
static VirtuosoPassageTest g_virtuosoPassage;

class VoiceEngineStealingTest final : public mp::test::Test {
public:
  VoiceEngineStealingTest()
    : Test("functional.voice.stealing", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1); // deliberately tiny pool
    eng.setSampleProvider(fx.provider());

    mp::VoiceStart start;
    start.pipe = &fx.pipe;
    start.layer = &fx.pipe.layers[0];

    std::vector<float> buf(64, 0.0f);
    float* out[1] = {buf.data()};

    // Fill the pool, advancing a block between each so ages differ.
    for (int i = 0; i < 4; ++i) {
      MP_CHECK(eng.startVoice(start, static_cast<uint64_t>(i + 1)) >= 0,
               "the pool fills without stealing");
      eng.render(out, 1, 64);
    }
    MP_CHECK(eng.activeVoiceCount() == 4, "pool is full");
    MP_CHECK(eng.stats().stolenVoices == 0, "nothing was stolen while free");

    // Release the oldest, then demand another voice: a decaying voice is the
    // cheapest thing to cut, so that is what must go.
    mp::NoteRelease rel;
    eng.noteOff(1, rel);
    const int reused = eng.startVoice(start, 99);
    MP_CHECK(reused >= 0, "a new note still sounds when the pool is full");
    MP_CHECK(eng.stats().stolenVoices == 1, "exactly one voice was stolen");
    MP_CHECK(eng.voice(reused).noteId == 99,
             "the stolen slot now carries the new note");

    // Every remaining voice must still be one of the notes we started; the
    // engine must never leave a slot half-initialised.
    for (int i = 0; i < eng.poolSize(); ++i) {
      const auto& v = eng.voice(i);
      if (!v.active()) continue;
      MP_CHECK(v.buffer != nullptr, "an active voice always has a backing store");
      MP_CHECK(v.noteId != 0, "an active voice always belongs to a note");
    }

    // A pedal note held under a passage, then let go (#320). Its note began
    // first, but its release began last: the release let go earlier has
    // decayed longer, and that is the one a new note takes.
    {
      mp::VoiceEngine ped;
      ped.prepare(48000.0, 4, 1);
      ped.setSampleProvider(fx.provider());
      for (int i = 0; i < 4; ++i) {
        MP_CHECK(ped.startVoice(start, static_cast<uint64_t>(i + 1)) >= 0, "the pool fills");
        ped.render(out, 1, 64);
      }
      ped.noteOff(2, rel); // a manual note, released first
      ped.render(out, 1, 64);
      ped.render(out, 1, 64);
      ped.noteOff(1, rel); // the pedal note, held from the start
      ped.render(out, 1, 64);
      const int taken = ped.startVoice(start, 50);
      MP_CHECK(taken >= 0, "the new note sounds");
      bool pedalSounds = false;
      for (int i = 0; i < ped.poolSize(); ++i)
        if (ped.voice(i).active() && ped.voice(i).noteId == 1) pedalSounds = true;
      MP_CHECK(pedalSounds, "the pedal note's release keeps sounding");
      bool manualGone = true;
      for (int i = 0; i < ped.poolSize(); ++i)
        if (ped.voice(i).active() && ped.voice(i).noteId == 2) manualGone = false;
      MP_CHECK(manualGone, "the release let go earlier is the one taken");
    }

    // A pool of one, all voices brand new this block: the engine must refuse
    // rather than steal the note the player just pressed.
    mp::VoiceEngine tiny;
    tiny.prepare(48000.0, 1, 1);
    tiny.setSampleProvider(fx.provider());
    MP_CHECK(tiny.startVoice(start, 1) >= 0, "first note fits");
    MP_CHECK(tiny.startVoice(start, 2) < 0,
             "a voice started this block is never stolen");
    MP_CHECK(tiny.stats().startsDropped == 1, "the dropped start is counted");

    // The player's own limit, below the pool's size: a voice started at the
    // limit takes another's place though free slots remain.
    {
      mp::VoiceEngine lim;
      lim.prepare(48000.0, 8, 1);
      lim.setSampleProvider(fx.provider());
      lim.setPolyphony(3);
      for (int i = 0; i < 3; ++i) {
        MP_CHECK(lim.startVoice(start, static_cast<uint64_t>(i + 1)) >= 0, "under the limit, a voice starts");
        lim.render(out, 1, 64);
      }
      MP_CHECK(lim.startVoice(start, 50) >= 0, "at the limit a new note still sounds");
      MP_CHECK(lim.activeVoiceCount() == 3 && lim.stats().stolenVoices == 1,
               "by taking a voice's place, with the pool not full");
      lim.setPolyphony(0);
      MP_CHECK(lim.startVoice(start, 51) >= 0 && lim.activeVoiceCount() == 4 &&
                   lim.stats().stolenVoices == 1,
               "and with the limit lifted the next one takes a free slot");
    }

    // Several taken in one block, with nothing dying away: the quietest go
    // first, in order, and the loudest of the old ones is still there.
    {
      mp::VoiceEngine many;
      many.prepare(48000.0, 4, 1);
      many.setSampleProvider(fx.provider());
      const float gains[4] = {0.4f, 0.1f, 0.3f, 0.2f};
      for (int i = 0; i < 4; ++i) {
        mp::VoiceStart s = start;
        s.gain = gains[i];
        many.startVoice(s, static_cast<uint64_t>(i + 1));
      }
      many.render(out, 1, 64);
      for (int i = 0; i < 3; ++i) many.startVoice(start, static_cast<uint64_t>(100 + i));
      MP_CHECK(many.stats().stolenVoices == 3, "three voices were taken in the one block");
      int oldLeft = 0;
      float oldGain = 0.0f;
      for (int i = 0; i < many.poolSize(); ++i)
        if (many.voice(i).active() && many.voice(i).noteId < 100) {
          ++oldLeft;
          oldGain = many.voice(i).gain;
        }
      MP_CHECK(oldLeft == 1 && oldGain == 0.4f, "the loudest of the old voices is the one left");
      MP_CHECK(many.startVoice(start, 200) >= 0 && many.stats().stolenVoices == 4,
               "and it goes last");
      MP_CHECK(many.startVoice(start, 201) < 0, "with only this block's voices left, none is taken");
    }

    // A free slot is found wherever it is: the search starts past the voices
    // known to be in use and comes round to the start.
    {
      mp::VoiceEngine hole;
      hole.prepare(48000.0, 6, 1);
      hole.setSampleProvider(fx.provider());
      for (int i = 0; i < 6; ++i) hole.startVoice(start, static_cast<uint64_t>(i + 1));
      hole.render(out, 1, 64);
      hole.reset();
      for (int i = 0; i < 6; ++i)
        MP_CHECK(hole.startVoice(start, static_cast<uint64_t>(10 + i)) >= 0, "every slot is found again");
      MP_CHECK(hole.stats().stolenVoices == 0 && hole.activeVoiceCount() == 6,
               "without taking a voice");
    }
  }
};
static VoiceEngineStealingTest g_voiceStealing;

// Expression must be per rank, not per organ: the whole point of a swell box
// is that it covers SOME pipework. A voice carries the bus of the enclosure
// that encloses its pipe, and the engine can render one bus at a time.
// Multi-threaded rendering must be an optimisation, not a behaviour change.
// Note what that can and cannot mean: parallel partial sums group float
// additions differently from a sequential pass, so the threaded path is NOT
// bit-identical to the inline one and asserting that would be wrong. The two
// real guarantees are that it is numerically equivalent (differences at the
// noise floor, not audible), and that it is DETERMINISTIC — the same voices
// give the same samples every run, whatever order the workers finish in.
// The renderer has two interpolation paths: a checked one for the first and
// last few frames of a buffer, and an unchecked interior one that skips the
// per-tap bounds tests (worth ~1.7x single-threaded, since the inner loop is
// check-bound rather than compute-bound). They must agree, or a voice would
// glitch exactly at the seam between them — a defect that would be inaudible
// in a benchmark and obvious in a chord.
// The resample ratio for a pipe is target pitch over the pitch the FILE holds,
// not over the organ's reference A. Getting that wrong is catastrophic and
// silent in every unit test that looks at one note: each pipe of a real rank
// is recorded from its own pipe, so every ratio should sit near 1.0. Using the
// reference pitch instead gives 0.59 at middle C and 1.0 only at A — the rank
// collapses toward a single pitch. This test pins the whole rank.
// A loop point where the two ends do not match phase clicks on every wrap.
// LoopCrossfadeLengthInSrcSampleMs is Hauptwerk's answer, and this checks that
// applying it actually removes the discontinuity rather than merely running.
class LoopCrossfadeTest final : public mp::test::Test {
public:
  LoopCrossfadeTest()
    : Test("functional.voice.loop-crossfade", Category::Functional) {}

  // Largest sample-to-sample jump in a rendered block: a click shows up here
  // as a spike far above what the waveform itself ever does.
  static double maxStep(const std::vector<float>& v) {
    double worst = 0.0;
    for (size_t i = 1; i < v.size(); ++i)
      worst = std::max(worst, std::fabs(static_cast<double>(v[i] - v[i - 1])));
    return worst;
  }

  // A buffer whose loop deliberately does NOT join cleanly: the loop end sits
  // at a peak and the loop start at a trough, so a hard wrap steps hard.
  static mp::SampleBuffer discontinuous() {
    constexpr int kFrames = 4000;
    mp::SampleBuffer b;
    b.numChannels = 1;
    b.sampleRate = 48000.0;
    b.numFrames = kFrames;
    b.frames.resize(kFrames);
    for (int i = 0; i < kFrames; ++i)
      b.frames[static_cast<size_t>(i)] =
          static_cast<float>(std::sin(2.0 * 3.141592653589793 * i / 400.0));
    // 400-frame period; start at a zero-crossing going up, end a quarter
    // period later, at the peak. Wrapping there is a full-amplitude jump.
    b.loopStart = 800;   // sin = 0, rising
    b.loopEnd = 1900;    // sin = +1, peak
    return b;
  }

  void run() override {
    voicetest::Fixture fx;
    fx.attack = discontinuous();

    auto renderWith = [&](int crossfadeFrames) {
      mp::VoiceEngine eng;
      eng.prepare(48000.0, 4, 1, 4096);
      eng.setSampleProvider(fx.provider());
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.loopCrossfadeMs = crossfadeFrames / 48.0;
      MP_CHECK(eng.startVoice(st, 1) >= 0, "voice started");
      // Long enough to wrap several times.
      std::vector<float> buf(4096, 0.0f);
      float* out[1] = {buf.data()};
      std::vector<float> all;
      for (int b = 0; b < 3; ++b) {
        std::fill(buf.begin(), buf.end(), 0.0f);
        eng.render(out, 1, 4096);
        all.insert(all.end(), buf.begin(), buf.end());
      }
      return all;
    };

    const auto hard = renderWith(0);
    const auto faded = renderWith(256);

    // The sine itself steps by at most ~2*pi/400 per frame; a hard wrap at a
    // peak steps by ~1.0. So the hard render must show a big jump...
    MP_CHECK(maxStep(hard) > 0.3, "a mismatched loop clicks without crossfade");
    // ...and the crossfaded one must not.
    MP_CHECK(maxStep(faded) < 0.1,
             "the loop crossfade removes the discontinuity");
    MP_CHECK(maxStep(faded) < maxStep(hard) * 0.5,
             "crossfading is a large improvement, not a rounding difference");

    // The blend must not dip or bulge the level: an equal-gain fade between
    // two correlated streams should hold amplitude across the wrap.
    double peak = 0.0;
    for (float x : faded) peak = std::max(peak, std::fabs((double)x));
    MP_CHECK(peak > 0.8 && peak < 1.3,
             "the crossfade holds level rather than dipping or bulging");
    for (float x : faded) MP_CHECK(std::isfinite(x), "crossfade stays finite");

    // A file that stops on its loop's last frame has nothing after the loop:
    // the fade runs on the frames before the start, and arrives all the same.
    fx.attack.numFrames = 1900;
    fx.attack.frames.resize(1900);
    MP_CHECK(maxStep(renderWith(256)) < 0.1,
             "a file that stops on its loop's end fades like any other");

    // A few frames after the loop's end are no reason to stop half way.
    fx.attack = discontinuous();
    fx.attack.numFrames = 1910;
    fx.attack.frames.resize(1910);
    MP_CHECK(maxStep(renderWith(256)) < 0.1,
             "a fade longer than what follows the loop has no step where that runs out");

    // A crossfade longer than the loop, or than the frames before it, runs as
    // far as they go, and never reads past the buffer.
    fx.attack = discontinuous();
    const auto huge = renderWith(100000);
    for (float x : huge)
      MP_CHECK(std::isfinite(x) && std::fabs(x) < 4.0,
               "an oversized crossfade never reads past the sample");

    // A one-shot must ignore the crossfade setting entirely.
    mp::VoiceEngine os;
    os.prepare(48000.0, 4, 1, 512);
    os.setSampleProvider(fx.provider());
    mp::VoiceStart s2;
    s2.pipe = &fx.pipe;
    s2.layer = &fx.pipe.layers[0];
    s2.oneShot = true;
    s2.loopCrossfadeMs = 5.0;
    const int idx = os.startVoice(s2, 1);
    MP_CHECK(idx >= 0 && !os.voice(idx).loops(),
             "a one-shot with a crossfade set still does not loop");
  }
};
static LoopCrossfadeTest g_loopCrossfade;

// A compact tremulant row leaves out a disengaged rate of 9 Hz, and an engaged
// rate of 6.5 Hz (#822).
class CompactTremulantRateTest final : public mp::test::Test {
public:
  CompactTremulantRateTest()
    : Test("functional.odf.compact-tremulant-rate", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
                 "<ObjectList ObjectType=\"Tremulant\">"
                 "<o><a>1</a><b>left out</b><d>5.5e+0</d></o>"
                 "<o><a>2</a><b>written</b><d>6.5e+0</d><e>4.5e+0</e></o>"
                 "<Tremulant><TremulantID>3</TremulantID><Name>long</Name>"
                 "<FrequencyWhenEngagedHz>6.5</FrequencyWhenEngagedHz></Tremulant>"
                 "<o><a>4</a><b>no engaged rate</b><e>6.5e+0</e></o>"
                 "<Tremulant><TremulantID>5</TremulantID><Name>long, no rate</Name></Tremulant>"
                 "</ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "the definition loads");
    MP_CHECK(m.tremulants.size() == 5, "all five tremulants are read");
    MP_CHECK(m.tremulants.at(1).disengagedHz == 9.0, "no rate written means 9 Hz");
    MP_CHECK(m.tremulants.at(2).disengagedHz == 4.5, "a written rate is kept");
    MP_CHECK(m.tremulants.at(3).disengagedHz == 5.0, "a long-form row keeps its own default");
    MP_CHECK(m.tremulants.at(4).engagedHz == 6.5 && m.tremulants.at(4).disengagedHz == 6.5,
             "no engaged rate written means 6.5 Hz, one speed with the rate written");
    MP_CHECK(m.tremulants.at(1).engagedHz == 5.5, "a written engaged rate is kept");
    MP_CHECK(m.tremulants.at(5).engagedHz == 6.0, "a long-form row keeps its own engaged default");
  }
};
static CompactTremulantRateTest g_compactTremulantRate;

// The format's own version decides what a layer's tag p holds: decibels up to
// version 4, a percentage from version 5, where 100 leaves the depth alone.
class FormatVersionLayerDepthTest final : public mp::test::Test {
public:
  FormatVersionLayerDepthTest()
    : Test("functional.odf.format-version-layer-depth", Category::Functional) {}

  static std::map<mp::Id, mp::PipeLayer> layers(const std::string& rootAttributes) {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\"" + rootAttributes + ">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><o><a>7</a><b>flute</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><o><a>71</a><b>7</b></o>"
        "<o><a>72</a><b>7</b></o><o><a>73</a><b>7</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><o><a>711</a><b>71</b></o>"
        "<o><a>721</a><b>72</b><n>4e+1</n><p>5e+1</p><x>2.5e+1</x></o>"
        "<Pipe_SoundEngine01_Layer><LayerID>731</LayerID><PipeID>73</PipeID>"
        "<AmpLvl_TremulantModDepthAdjustPercent>25</AmpLvl_TremulantModDepthAdjustPercent>"
        "<AmpLvl_WindModelModDepthAdjustPercent>60</AmpLvl_WindModelModDepthAdjustPercent>"
        "<AudioOut_OptimalMemoryChannelFormatCode>1</AudioOut_OptimalMemoryChannelFormatCode>"
        "</Pipe_SoundEngine01_Layer></ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    std::map<mp::Id, mp::PipeLayer> out;
    if (l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d) && m.ranks.count(7))
      for (const auto& pipe : m.ranks.at(7).pipes)
        for (const auto& layer : pipe.layers) out[layer.layerId] = layer;
    return out;
  }

  void run() override {
    auto v5 = layers(" FileFormatVersion=\"5.00\"");
    MP_CHECK(v5.size() == 3, "the version 5 definition loads");
    MP_CHECK(v5[711].tremAmpDepthAdjustPct == 100.0 && v5[711].tremAmpDepthAdjustDb == 0.0,
             "a version 5 layer with no depth written leaves the depth alone");
    MP_CHECK(v5[721].tremAmpDepthAdjustPct == 50.0 && v5[721].tremAmpDepthAdjustDb == 0.0,
             "tag p of a version 5 layer is a percentage");
    MP_CHECK(v5[731].tremAmpDepthAdjustPct == 25.0 && v5[731].optimalChannel == 1,
             "the long spellings of version 5 are read");
    auto v7 = layers(" FileFormatVersion=\"7.00\"");
    MP_CHECK(v7[721].tremAmpDepthAdjustPct == 50.0, "and so is it from version 7");

    auto v4 = layers(" FileFormatVersion=\"4.20014\"");
    MP_CHECK(v4[721].tremAmpDepthAdjustDb == 50.0 && v4[721].tremAmpDepthAdjustPct == 100.0,
             "tag p of a version 4 layer stays in decibels");

    // The wind model's trims (#821) change unit at the same version.
    MP_CHECK(v5[711].windAmpDepthAdjustPct == 100.0 && v5[711].windAmpDepthAdjustDb == 0.0 &&
                 v5[711].windPitchDepthAdjustPct == 100.0,
             "a layer with no wind trim written takes all of the wind");
    MP_CHECK(v5[721].windAmpDepthAdjustPct == 40.0 && v5[721].windAmpDepthAdjustDb == 0.0,
             "tag n of a version 5 layer is a percentage");
    MP_CHECK(v5[731].windAmpDepthAdjustPct == 60.0, "and so is its long spelling");
    MP_CHECK(v4[721].windAmpDepthAdjustDb == 40.0 && v4[721].windAmpDepthAdjustPct == 100.0,
             "tag n of a version 4 layer stays in decibels");
    MP_CHECK(v5[721].windPitchDepthAdjustPct == 25.0 && v4[721].windPitchDepthAdjustPct == 25.0,
             "tag x is a percentage of the wind's pitch in every version");
    auto none = layers("");
    MP_CHECK(none[721].tremAmpDepthAdjustDb == 50.0 && none[721].tremAmpDepthAdjustPct == 100.0,
             "with no version stated, decibels");
  }
};
static FormatVersionLayerDepthTest g_formatVersionLayerDepth;

// A key let go inside a loop's fade: the sustain goes on under the release,
// through the rest of its fade and over the seam, with no step on the way.
class LoopCrossfadeReleaseTest final : public mp::test::Test {
public:
  LoopCrossfadeReleaseTest()
    : Test("functional.voice.loop-crossfade-release", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    fx.attack = LoopCrossfadeTest::discontinuous();
    fx.pipe.layers[0].releases[0].releaseCrossfadeMs = 100.0;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, 4096);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.loopCrossfadeMs = 256 / 48.0;
    MP_CHECK(eng.startVoice(st, 1) >= 0, "voice started");
    // A hundred frames before the wrap, and so inside the last 256.
    std::vector<float> all(1800, 0.0f);
    float* out[1] = {all.data()};
    eng.render(out, 1, 1800);
    eng.noteOff(1, mp::NoteRelease{});
    std::vector<float> rest(2400, 0.0f);
    out[0] = rest.data();
    eng.render(out, 1, 2400);
    all.insert(all.end(), rest.begin(), rest.end());
    MP_CHECK(LoopCrossfadeTest::maxStep(all) < 0.1,
             "the sustain crosses its seam under the release with no step");
  }
};
static LoopCrossfadeReleaseTest g_loopCrossfadeRelease;

// A compact attack row leaves out a crossfade of 80 ms.
class CompactLoopCrossfadeTest final : public mp::test::Test {
public:
  CompactLoopCrossfadeTest()
    : Test("functional.odf.compact-loop-crossfade", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
                 "<ObjectList ObjectType=\"Sample\"><o><a>1</a><c>R/036-c.wav</c></o></ObjectList>"
                 "<ObjectList ObjectType=\"Rank\"><o><a>7</a><b>flute</b></o></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><o><a>71</a><b>7</b></o>"
                 "<o><a>72</a><b>7</b></o></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><o><a>711</a><b>71</b></o>"
                 "<o><a>721</a><b>72</b></o></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
                 "<o><a>1</a><b>711</b><c>1</c></o>"
                 "<o><a>2</a><b>721</b><c>1</c><k>5</k></o></ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "the definition loads");
    std::map<mp::Id, double> fade;
    if (m.ranks.count(7))
      for (const auto& pipe : m.ranks.at(7).pipes)
        for (const auto& layer : pipe.layers) fade[layer.layerId] = layer.loopCrossfadeMs;
    MP_CHECK(fade.size() == 2 && fade[711] == 80.0 && fade[721] == 5.0,
             "no crossfade written means 80 ms, and a written one is kept");
  }
};
static CompactLoopCrossfadeTest g_compactLoopCrossfade;

// A file with several loops plays them all (#824): a held voice picks one at
// random at each wrap, as GrandOrgue does, and the same notes pick the same
// loops on every run. The buffer is a ramp, so a sample's value is its frame.
class EveryLoopTest final : public mp::test::Test {
public:
  EveryLoopTest() : Test("functional.voice.every-loop", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    constexpr int kFrames = 4000;
    fx.attack.numChannels = 1;
    fx.attack.sampleRate = 48000.0;
    fx.attack.numFrames = kFrames;
    fx.attack.frames.resize(kFrames);
    for (int i = 0; i < kFrames; ++i)
      fx.attack.frames[static_cast<size_t>(i)] = static_cast<float>(i) / 10000.0f;
    fx.attack.loopStart = 1000;
    fx.attack.loopEnd = 3000;
    fx.attack.allLoops = {{1000, 3000}, {1500, 2200}, {1200, 2600}};

    auto render = [&]() {
      mp::VoiceEngine eng;
      eng.prepare(48000.0, 4, 1, 4096);
      eng.setSampleProvider(fx.provider());
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      MP_CHECK(eng.startVoice(st, 1) >= 0, "voice started");
      std::vector<float> buf(4096, 0.0f);
      float* out[1] = {buf.data()};
      std::vector<float> all;
      for (int b = 0; b < 40; ++b) {
        std::fill(buf.begin(), buf.end(), 0.0f);
        eng.render(out, 1, 4096);
        all.insert(all.end(), buf.begin(), buf.end());
      }
      return all;
    };
    const auto a = render();
    // Where each pass ends and where the next begins, read off the ramp.
    std::set<int> ends, starts;
    for (size_t i = 1; i < a.size(); ++i)
      if (a[i] < a[i - 1] - 0.01f) {
        ends.insert(static_cast<int>(std::lround(a[i - 1] * 10000.0f)) / 100);
        starts.insert(static_cast<int>(std::lround(a[i] * 10000.0f)) / 100);
      }
    MP_CHECK(ends.count(29) && ends.count(21) && ends.count(25),
             "the voice reaches the end of every loop");
    MP_CHECK(starts.count(10) && starts.count(15) && starts.count(12),
             "the voice returns to the start of every loop");
    for (float x : a)
      MP_CHECK(x >= 0.0f && x < 0.31f, "the voice never reads past the longest loop");
    MP_CHECK(render() == a, "the same notes pick the same loops on every run");

    // One loop: the list is empty and the voice keeps its loop.
    fx.attack.allLoops.clear();
    const auto one = render();
    std::set<int> oneStarts;
    for (size_t i = 1; i < one.size(); ++i)
      if (one[i] < one[i - 1] - 0.01f)
        oneStarts.insert(static_cast<int>(std::lround(one[i] * 10000.0f)) / 100);
    MP_CHECK(oneStarts.size() == 1 && oneStarts.count(10), "a single loop plays as before");
  }
};
static EveryLoopTest g_everyLoop;

// Detuning: an organ drifting out of tune, pipe by pipe. A set declares a
// control per division and zone and a sensitivity per pipe, so the same
// request moves every pipe by a slightly different amount — which is the
// point, and is why it cannot be a single global offset.
class DetuningTest final : public mp::test::Test {
public:
  DetuningTest() : Test("functional.voice.detuning", Category::Functional) {}

  void run() override {
    const double a440 = 440.0;
    // A 0..127 control: the middle of its travel is where "in tune" sits.
    const double mid = 63.5;

    // At rest the organ must be exactly in tune. This is the assertion that
    // matters most: a real set declares every sensitivity POSITIVE and then
    // points half its layers at a "DetPos" control and half at a "DetNeg"
    // one, so reading the offset from zero rather than from centre leaves
    // every pipe sharp together — a whole organ about ten cents high while
    // its own settings page reports no detuning at all.
    MP_CHECK(mp::detunedTargetHz(a440, 63, mid, 0.795) < a440,
             "below centre goes flat, however large the sensitivity");
    MP_CHECK(mp::detunedTargetHz(a440, 64, mid, 0.795) > a440,
             "and above centre goes sharp");
    MP_CHECK(std::abs(mp::detunedTargetHz(a440, 63, mid, 0.795) - a440) < 0.5,
             "and a control resting at centre is within half a hertz of true");
    MP_CHECK(mp::detunedTargetHz(a440, 64, mid, 0.0) == a440,
             "a layer with no sensitivity is untouched wherever the control is");

    // offsetHz = (value - centre) * sensitivity, symmetric about the middle.
    // A 0..127 control has a half-integer centre, so the reachable values
    // either side of it are 49.5 units out, not 50.
    MP_CHECK(std::abs(mp::detunedTargetHz(a440, 113, mid, 0.02) - 440.99) < 1e-9,
             "above centre the pitch rises by the distance times sensitivity");
    MP_CHECK(std::abs(mp::detunedTargetHz(a440, 14, mid, 0.02) - 439.01) < 1e-9,
             "and the same distance below lowers it by the same amount");

    // The Pos/Neg pair is what makes a chorus: one control up and its partner
    // down spreads pipes either side of true pitch rather than moving them
    // all the same way.
    const double sharp = mp::detunedTargetHz(a440, 127, mid, 0.04);
    const double flat = mp::detunedTargetHz(a440, 0, mid, 0.04);
    MP_CHECK(sharp > a440 && flat < a440,
             "a Pos/Neg pair at opposite ends straddles true pitch");
    MP_CHECK(std::abs((sharp - a440) - (a440 - flat)) < 1e-6,
             "and straddles it evenly");

    // The audible size of it: single-figure cents, which is drift, not a
    // transposition.
    const double cents = 1200.0 * std::log2(sharp / a440);
    MP_CHECK(cents > 1.0 && cents < 25.0,
             "full detuning is a handful of cents, the size of real drift");

    // Per-pipe sensitivity is the whole mechanism: the same control must move
    // two pipes by different amounts, or a rank detunes as a block and sounds
    // transposed rather than untuned.
    MP_CHECK(mp::detunedTargetHz(a440, 127, mid, 0.0035) !=
                 mp::detunedTargetHz(a440, 127, mid, 0.0219),
             "one control moves two pipes differently, per their own rates");

    // A pathological sensitivity must not invert or octave-drop a rank.
    MP_CHECK(mp::detunedTargetHz(a440, 0, mid, 90.0) >= a440 * 0.5,
             "an absurd sensitivity is clamped rather than obeyed");
    MP_CHECK(mp::detunedTargetHz(a440, 0, mid, 90.0) > 0.0,
             "and can never reach zero or go negative");

    // It has to survive the ratio: a detuned target against an undetuned
    // recording is exactly what resampling has to express.
    const double ratio = mp::playbackRatio(sharp, a440);
    MP_CHECK(ratio > 1.0 && ratio < 1.02,
             "and reaches the resample ratio as a slight sharpening");
  }
};
static DetuningTest g_detuning;

class RankPitchRatioTest final : public mp::test::Test {
public:
  RankPitchRatioTest()
    : Test("functional.voice.rank-pitch", Category::Functional) {}

  // Concert pitch of a MIDI note.
  static double noteHz(int midi) {
    return 440.0 * std::pow(2.0, (midi - 69) / 12.0);
  }

  void run() override {
    const mp::Temperament equal{"Equal", std::vector<double>(12, 0.0)};

    // A 61-note 8' rank, each pipe recorded at its own pitch, as a real
    // sample set is. Every ratio must be ~1.0.
    for (int note = 36; note <= 96; ++note) {
      const double target = mp::pipeTargetHz(note, 8, 440.0, 0.0, equal, 0);
      const double recorded = noteHz(note); // sampled from that very pipe
      const double ratio = mp::playbackRatio(target, recorded);
      MP_CHECK(std::fabs(ratio - 1.0) < 1e-9,
               "a pipe recorded at its own pitch plays at unity");
    }

    // The old bug, stated explicitly so it cannot come back: target over the
    // organ's reference pitch is NOT the resample ratio, and differs wildly
    // from 1.0 away from A.
    const double wrong = mp::temperedPlaybackRatio(60, 8, 440.0, 0.0, equal, 0);
    MP_CHECK(std::fabs(wrong - 1.0) > 0.3,
             "target-over-reference is not a resample ratio (this is the trap)");

    // A transposed rank: a 4' rank (64ft harmonic 16) sounds an octave above
    // its key, so a pipe recorded at its written pitch plays at ratio 2.
    for (int note = 48; note <= 72; ++note) {
      const double target = mp::pipeTargetHz(note, 16, 440.0, 0.0, equal, 0);
      const double ratio = mp::playbackRatio(target, noteHz(note));
      MP_CHECK(std::fabs(ratio - 2.0) < 1e-9,
               "a 4' rank sounds an octave above the key it is played from");
    }

    // Temperament trims the ratio slightly, and only slightly: a well
    // temperament must never move a pipe by more than a few cents.
    const auto* vallotti = mp::findTemperament("Vallotti");
    MP_CHECK(vallotti != nullptr, "Vallotti available");
    for (int note = 60; note < 72; ++note) {
      const double target = mp::pipeTargetHz(note, 8, 440.0, 0.0, *vallotti, 0);
      const double ratio = mp::playbackRatio(target, noteHz(note));
      const double cents = 1200.0 * std::log2(ratio);
      MP_CHECK(std::fabs(cents) < 15.0,
               "a well temperament retunes a pipe by cents, not semitones");
    }

    // A sample tagged with a MIDI note rather than an exact pitch must give
    // the same answer, since that tag is written at concert pitch.
    const double taggedRatio =
        mp::playbackRatio(mp::pipeTargetHz(60, 8, 440.0, 0.0, equal, 0),
                          noteHz(60));
    MP_CHECK(std::fabs(taggedRatio - 1.0) < 1e-9,
             "a MIDI-note tag resolves to the same pitch as an exact one");

    // An organ tuned sharp of concert pitch shifts the whole rank together.
    const double sharpTarget = mp::pipeTargetHz(60, 8, 465.0, 0.0, equal, 0);
    const double sharpRatio = mp::playbackRatio(sharpTarget, noteHz(60));
    MP_CHECK(std::fabs(sharpRatio - 465.0 / 440.0) < 1e-9,
             "a sharp-tuned organ raises every pipe by the same ratio");
  }
};
static RankPitchRatioTest g_rankPitch;

// The tremulant, at the voice. The LFO itself has its own test; this is about
// whether a voice actually wobbles — the LFOs were being built at load and
// then never asked for a sample, so every tremulant in the program was inert.
//
// A tremulant swings the level AND the pitch, by an amount the organ states
// per pipe, and it has to be smooth: the modulation is delivered as a ramp
// across each block rather than one value per block, because at six hertz and
// a 256-frame block one value a block is thirty steps a cycle and steps.
class TremulantVoiceTest final : public mp::test::Test {
public:
  TremulantVoiceTest()
    : Test("functional.voice.tremulant", Category::Functional) {}

  static std::vector<float> render(const mp::VoiceEngine::TremMod* mods,
                                   int count, float ampDepth,
                                   double pitchDepth, int frames) {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, frames);
    eng.setSampleProvider(fx.provider());
    eng.setTremMods(mods, count);
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    if (mods != nullptr) {
      st.tremIndex = 0;
      st.tremAmpDepth = ampDepth;
      st.tremPitchDepth = pitchDepth;
    }
    eng.startVoice(st, 1);
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, frames);
    return out;
  }

  static double rms(const std::vector<float>& v) {
    double acc = 0.0;
    for (float x : v) acc += static_cast<double>(x) * x;
    return std::sqrt(acc / static_cast<double>(v.size()));
  }

  void run() override {
    constexpr int kFrames = 480;

    // --- no tremulant ------------------------------------------------------
    const auto dry = render(nullptr, 0, 0.0f, 0.0, kFrames);
    MP_CHECK(rms(dry) > 0.1, "the voice sounds at all");

    // --- a tremulant at full swing, held ----------------------------------
    // A steady +1 is the top of the swing: a 30% depth must make it audibly
    // louder, not merely different.
    // The top of the swing, held. Both fields are the same signed value: the
    // voice is what turns it into a gain and a pitch.
    mp::VoiceEngine::TremMod top;
    top.ampStart = 1.0f;
    top.pitchStart = 1.0;
    const auto loud = render(&top, 1, 0.3f, 0.0, kFrames);
    MP_CHECK(rms(loud) > rms(dry) * 1.25,
             "at the top of its swing a tremulant makes the pipe louder");

    mp::VoiceEngine::TremMod bottom;
    bottom.ampStart = -1.0f;
    bottom.pitchStart = -1.0;
    const auto quiet = render(&bottom, 1, 0.3f, 0.0, kFrames);
    MP_CHECK(rms(quiet) < rms(dry) * 0.8,
             "and at the bottom, quieter");

    // --- a tremulant with no depth does nothing ---------------------------
    const auto flat = render(&top, 1, 0.0f, 0.0, kFrames);
    MP_CHECK(std::fabs(rms(flat) - rms(dry)) < 1e-6,
             "a pipe the tremulant does not reach is untouched, which is how "
             "one chest can wobble while another does not");

    // --- and an unset index is the same as no tremulant --------------------
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, kFrames);
    eng.setSampleProvider(fx.provider());
    eng.setTremMods(&top, 1);
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.tremIndex = -1; // this pipe has no tremulant
    eng.startVoice(st, 1);
    std::vector<float> untouched(kFrames, 0.0f);
    float* p2[1] = {untouched.data()};
    eng.render(p2, 1, kFrames);
    MP_CHECK(std::fabs(rms(untouched) - rms(dry)) < 1e-6,
             "and a voice with no tremulant index ignores the table entirely");

    // --- the ramp is smooth ------------------------------------------------
    // Swing right across the block. Delivered as one value a block this would
    // be a step; delivered as a ramp the output has no discontinuity in it.
    mp::VoiceEngine::TremMod sweep;
    sweep.ampStart = -1.0f;
    sweep.ampStep = 2.0f / static_cast<float>(kFrames - 1);
    sweep.pitchStart = -1.0;
    sweep.pitchStep = 2.0 / static_cast<double>(kFrames - 1);
    const auto ramped = render(&sweep, 1, 0.5f, 0.0, kFrames);
    // Compare against the same voice with no tremulant: the ratio of the two
    // must climb monotonically from about 0.5 to about 1.5, with no jump.
    double worstJump = 0.0, prev = -1.0;
    for (size_t i = 0; i < ramped.size(); ++i) {
      if (std::fabs(dry[i]) < 0.05) continue; // ratios are noise near a zero
      const double r = static_cast<double>(ramped[i]) / dry[i];
      if (prev >= 0.0) worstJump = std::max(worstJump, std::fabs(r - prev));
      prev = r;
    }
    MP_CHECK(worstJump < 0.02,
             "the modulation moves smoothly across the block rather than "
             "stepping, which is the whole reason it is a ramp");

    // --- pitch -------------------------------------------------------------
    // A pitch swing moves the cursor, so the same number of frames covers a
    // different amount of the sample. Read at the top and the bottom of the
    // swing and the two must differ.
    const auto sharp = render(&top, 1, 0.0f, 1.0, kFrames);    // +1 semitone
    const auto flatP = render(&bottom, 1, 0.0f, 1.0, kFrames); // -1 semitone
    double diff = 0.0;
    for (size_t i = 0; i < sharp.size(); ++i)
      diff = std::max(diff, static_cast<double>(std::fabs(sharp[i] - flatP[i])));
    MP_CHECK(diff > 0.05,
             "a tremulant moves the pitch as well as the level - a wobble that "
             "is only amplitude sounds like a volume pedal, not like wind");
  }
};
static TremulantVoiceTest g_tremVoice;

// Streaming. Only the head of a release is held; the rest arrives from a
// background thread while the voice is playing the part that is resident.
//
// The thing worth proving is not that it plays something — it is that it plays
// EXACTLY what the preloaded path plays. Per ADR-004 there is one voice path,
// and streaming differs only in where the frames came from, so a streamed
// render that is anything other than identical means the seam is audible.
class StreamingTest final : public mp::test::Test {
public:
  StreamingTest() : Test("functional.samples.streaming", Category::Functional) {}

  // A "disk": the whole sample, served on request. Counts its reads, so the
  // test can tell a streamer that works from one that never ran.
  struct FakeDisk {
    std::vector<float> all;
    int channels = 1;
    std::atomic<int> reads{0};
  };

  static mp::SampleBuffer headOf(const mp::SampleBuffer& whole, int64_t head,
                                 std::shared_ptr<FakeDisk> disk) {
    mp::SampleBuffer out;
    out.numChannels = whole.numChannels;
    out.sampleRate = whole.sampleRate;
    out.numFrames = std::min(head, whole.numFrames);
    out.frames.assign(whole.frames.begin(),
                      whole.frames.begin() + static_cast<size_t>(out.numFrames) *
                                                 static_cast<size_t>(out.numChannels));
    auto tail = std::make_shared<mp::SampleTail>();
    tail->totalFrames = whole.numFrames;
    tail->read = [disk](int64_t start, int n, float* dest, int ch) -> int64_t {
      disk->reads.fetch_add(1, std::memory_order_relaxed);
      int64_t written = 0;
      for (int f = 0; f < n; ++f) {
        const int64_t src = start + f;
        for (int c = 0; c < ch; ++c) {
          const size_t idx = static_cast<size_t>(src) *
                                 static_cast<size_t>(disk->channels) +
                             static_cast<size_t>(std::min(c, disk->channels - 1));
          dest[static_cast<size_t>(f) * static_cast<size_t>(ch) +
               static_cast<size_t>(c)] =
              idx < disk->all.size() ? disk->all[idx] : 0.0f;
        }
        ++written;
      }
      return written;
    };
    out.tail = std::move(tail);
    return out;
  }

  // Render one voice of `buf` for `frames` output samples.
  static std::vector<float> render(const mp::SampleBuffer& buf, int frames,
                                   double settleMs, int64_t* underruns = nullptr) {
    voicetest::Fixture fx;
    fx.attack = buf;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, frames);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.oneShot = true; // a release: straight through, no loop
    eng.startVoice(st, 1);
    // Give the streamer a moment to run ahead, exactly as it has in the
    // seconds between a note-on and the voice reaching the end of the head.
    if (settleMs > 0.0)
      std::this_thread::sleep_for(
          std::chrono::milliseconds(static_cast<int>(settleMs)));
    std::vector<float> out(static_cast<size_t>(frames), 0.0f);
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, frames);
    if (underruns != nullptr) *underruns = eng.streamUnderruns();
    return out;
  }

  void run() override {
    constexpr int kFrames = 8000;
    // A one-shot: no loop, so the voice walks straight off the end of the head
    // and into the streamed part.
    auto whole = voicetest::makeTone(220.0, 48000.0, kFrames, 1, false);

    auto disk = std::make_shared<FakeDisk>();
    disk->all.assign(whole.frames.begin(), whole.frames.end());
    disk->channels = 1;

    // A head far shorter than the sample: most of what is played is streamed.
    const auto streamed = headOf(whole, 1000, disk);
    MP_CHECK(streamed.streams() && streamed.numFrames == 1000,
             "only the head is resident");
    MP_CHECK(streamed.totalFrames() == kFrames,
             "but the buffer knows how long the whole sample is");
    MP_CHECK(!whole.streams(), "and a fully loaded sample streams nothing");

    const auto plain = render(whole, kFrames - 8, 0.0);
    const auto viaDisk = render(streamed, kFrames - 8, 120.0);

    MP_CHECK(disk->reads.load() > 0, "the streamer actually read something");

    // Played to its end and beyond, with the streamer well ahead: no
    // shortfall. The interpolation's last taps reach past the final frame,
    // and those were counted as underruns, once per frame and tap.
    int64_t underruns = -1;
    render(streamed, kFrames + 400, 120.0, &underruns);
    MP_CHECK(underruns == 0, "a release streamed in time and played out reports no "
                             "underrun, got " + std::to_string(underruns));

    // The whole point: identical, not merely similar.
    double worst = 0.0;
    for (size_t i = 0; i < plain.size(); ++i)
      worst = std::max(worst, static_cast<double>(std::fabs(plain[i] - viaDisk[i])));
    MP_CHECK(worst < 1e-6,
             "a streamed render is the same render - one voice path, and the "
             "frames only came from somewhere else");

    // And the resident part alone is not enough to produce it, or the test
    // above would pass without the streamer doing anything at all.
    auto truncated = whole;
    truncated.numFrames = 1000;
    truncated.frames.resize(1000);
    const auto headOnly = render(truncated, kFrames - 8, 0.0);
    double energyAfterHead = 0.0;
    for (size_t i = 2000; i < headOnly.size(); ++i)
      energyAfterHead += static_cast<double>(headOnly[i]) * headOnly[i];
    MP_CHECK(energyAfterHead < 1e-9,
             "the head on its own goes silent past its end, so the match above "
             "could only have come from the streamed frames");

    // A streamed release tail on the vector path: a key held and let go, its
    // release streamed past a resident head of 1000 frames. Rendered on the
    // per-frame path and on every vector unit, after giving the streamer time
    // to fill the ring: the same samples, and the vector code does the tail.
    {
      // `shortNote`: its level turned down for the short note, and falling to
      // silence over a shortened tail. `falls`: falling faster than recorded.
      auto releaseVoice = [&](mp::simd::Isa isa, uint64_t* simdFrames, const mp::SampleBuffer& release, bool shortNote,
                              bool falls = false) {
        voicetest::Fixture fx;
        fx.release = release;
        fx.pipe.layers[0].releaseDecayDbPerSec = falls ? 60.0 : 0.0;
        mp::VoiceEngine eng;
        eng.setReleaseShortNoteGain(shortNote);
        eng.setReleaseTailMs(shortNote ? 300 : 0);
        eng.prepare(48000.0, 4, 2, 256);
        eng.setSimdIsa(isa);
        eng.setSampleProvider(fx.provider());
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.ratio = 1.0;
        st.gain = 0.5f;
        eng.startVoice(st, 1);
        std::vector<float> all, l(256), r(256);
        float* out[2] = {l.data(), r.data()};
        for (int b = 0; b < 40; ++b) {
          if (b == 4) {
            eng.noteOff(1, mp::NoteRelease{});
            // Time for the streamer to read the whole tail into the ring: at
            // least 150 ms, then until two of its passes in a row read
            // nothing more. Up to two seconds: a busy build machine can keep
            // the thread waiting.
            if (release.streams()) std::this_thread::sleep_for(std::chrono::milliseconds(150));
            int64_t pass = eng.streamerPasses();
            int64_t reads = eng.streamReads();
            int quiet = 0;
            for (int i = 0; release.streams() && i < 400 && quiet < 2; ++i) {
              std::this_thread::sleep_for(std::chrono::milliseconds(5));
              if (eng.streamerPasses() == pass) continue;
              pass = eng.streamerPasses();
              const int64_t now = eng.streamReads();
              quiet = now == reads ? quiet + 1 : 0;
              reads = now;
            }
          }
          std::fill(l.begin(), l.end(), 0.0f);
          std::fill(r.begin(), r.end(), 0.0f);
          eng.render(out, 2, 256);
          all.insert(all.end(), l.begin(), l.end());
          all.insert(all.end(), r.begin(), r.end());
        }
        if (simdFrames != nullptr) *simdFrames = eng.simdFrames();
        MP_CHECK(eng.streamUnderruns() == 0, "the streamer kept ahead of the release");
        return all;
      };
      const auto plain = releaseVoice(mp::simd::Isa::None, nullptr, streamed, false);
      double level = 0.0;
      for (size_t i = 8 * 512; i < plain.size(); ++i)
        level = std::max(level, static_cast<double>(std::fabs(plain[i])));
      MP_CHECK(level > 0.05, "the streamed release sounds");
      for (const auto isa : mp::simd::available()) {
        uint64_t frames = 0;
        const auto fast = releaseVoice(isa, &frames, streamed, false);
        double worst = 0.0;
        for (size_t i = 0; i < plain.size() && i < fast.size(); ++i)
          worst = std::max(worst, static_cast<double>(std::fabs(plain[i] - fast[i])));
        const std::string what = mp::simd::isaName(isa);
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
        MP_CHECK(worst < 1e-6, what + ": the streamed tail the same within rounding");
#else
        MP_CHECK(worst == 0.0, what + ": the streamed tail the same, sample for sample (worst " +
                                   std::to_string(worst) + ")");
#endif
        // 7000 frames of tail past the head; most of them in runs.
        MP_CHECK(frames > 5000, what + ": the streamed tail goes to the vector code (" +
                                    std::to_string(frames) + " frames)");
      }
      // Turned down and falling, it is as quiet past its head as one held
      // whole.
      auto units = mp::simd::available();
      units.insert(units.begin(), mp::simd::Isa::None);
      for (const auto isa : units) {
        for (const bool falls : {false, true}) {
          const auto held = releaseVoice(isa, nullptr, whole, !falls, falls), part = releaseVoice(isa, nullptr, streamed, !falls, falls);
          double most = 0.0, apart = 0.0;
          for (size_t i = 24 * 512; i < held.size(); ++i) {
            most = std::max(most, static_cast<double>(std::fabs(held[i])));
            apart = std::max(apart, static_cast<double>(std::fabs(held[i] - part[i])));
          }
          const std::string what = mp::simd::isaName(isa);
          MP_CHECK(most > 0.005 && most < (falls ? 0.5 : 0.8) * level, what + ": the release is turned down: " + std::to_string(most));
          MP_CHECK(apart < 1e-6, what + ": the streamed one as well, apart " + std::to_string(apart));
        }
      }
    }

    // The streamer sleeps while nothing streams, and wakes for a voice that
    // does. It used to go over every voice a hundred times a second.
    {
      voicetest::Fixture fx;
      fx.attack = streamed;
      mp::VoiceEngine eng;
      eng.prepare(48000.0, 1, 1, 256);
      eng.setSampleProvider(fx.provider());
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      MP_CHECK(eng.streamerPasses() == 0,
               "with nothing streaming the streamer makes no pass, made " +
                   std::to_string(eng.streamerPasses()));
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.ratio = 1.0;
      st.gain = 1.0f;
      st.oneShot = true;
      const int before = disk->reads.load();
      eng.startVoice(st, 1);
      // Up to two seconds: a busy build machine can keep the thread waiting.
      for (int i = 0; i < 200 && !(eng.streamerPasses() > 0 && disk->reads.load() > before); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      MP_CHECK(eng.streamerPasses() > 0 && disk->reads.load() > before,
               "a streaming voice wakes it");
      // The one slot taken over by another streaming voice is one stream.
      eng.startVoice(st, 2);
      MP_CHECK(eng.streamingVoices() == 1,
               "a slot taken over while streaming counts once, counted " +
                   std::to_string(eng.streamingVoices()));
      eng.reset();
      MP_CHECK(eng.streamingVoices() == 0, "and none once the voices are gone");
      std::this_thread::sleep_for(std::chrono::milliseconds(40));
      const int64_t rested = eng.streamerPasses();
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
      MP_CHECK(eng.streamerPasses() == rested,
               "it sleeps again when the last streaming voice ends");
    }

    // A pool made without rings, as for an organ loaded whole: a voice of a
    // streaming sample plays what is resident and goes quiet, and nothing is
    // read from the disk. A voice without its ring costs a few hundred bytes;
    // with one, at 48 kHz, three quarters of a megabyte.
    {
      MP_CHECK(mp::VoiceEngine::bytesPerVoice(48000.0, 2.0, false) < 4096,
               "a voice without a ring is small (" +
                   std::to_string(mp::VoiceEngine::bytesPerVoice(48000.0, 2.0, false)) + " bytes)");
      MP_CHECK(mp::VoiceEngine::bytesPerVoice(48000.0, 2.0, true) > 700000,
               "and a ring is the bulk of a streaming one");
      // Decode windows are held by the voices that sound: 5,800 voices count
      // the windows of 2,048, and the pool is the size it is held at.
      {
        const int64_t base = mp::VoiceEngine::bytesPerVoice(48000.0, 2.0, false, false);
        const int64_t win = mp::VoiceEngine::bytesPerVoice(48000.0, 2.0, false, true) - base;
        MP_CHECK(win > 40000, "two windows a voice, about 50 KB");
        MP_CHECK(mp::VoiceEngine::poolBytes(5800, 48000.0, 2.0, false, true) ==
                     5800 * base + mp::VoiceEngine::kWindowedVoicesCounted * win,
                 "a large pool counts the windows of the voices that sound");
        MP_CHECK(mp::VoiceEngine::poolBytes(1000, 48000.0, 2.0, false, true) == 1000 * (base + win),
                 "a small one counts them all");
        mp::ZeroPages pages;
        MP_CHECK(pages.assign(size_t{64} << 20), "64 MB of zero pages");
        bool zero = true;
        for (size_t i = 0; i < pages.size(); i += 4096) zero = zero && pages.data()[i] == 0;
        MP_CHECK(zero, "and they read zero");
      }
      // A desktop keeps what its system needs free, the same on 16 GB as on
      // 128 GB, a tenth of a small device's memory at most (#1628); the
      // default limit is 95% of the memory.
      {
        constexpr int64_t gb = int64_t{1} << 30;
        MP_CHECK(mp::kSystemReserveBytes == 300 * (int64_t{1} << 20), "300 MB kept");
        MP_CHECK(mp::desktopReserveBytes(16 * gb) == mp::kSystemReserveBytes, "the reserve kept on 16 GB");
        MP_CHECK(mp::desktopReserveBytes(128 * gb) == mp::kSystemReserveBytes, "and the same on 128 GB");
        MP_CHECK(mp::desktopReserveBytes(gb) == gb / 10, "100 MB kept on a 1 GB tablet");
      }
      if (mp::processMemoryCeilingBytes() <= 0) {
        const int64_t total = int64_t{juce::SystemStats::getMemorySizeInMegabytes()} * 1024 * 1024;
        MP_CHECK(mp::memoryReserveBytes() == mp::desktopReserveBytes(total), "the reserve of this computer");
        mp::setMemoryReserveMB(500);
        MP_CHECK(mp::memoryReserveBytes() == int64_t{500} * 1024 * 1024, "the player's choice of 500 MB kept");
        mp::setMemoryReserveMB(0);
        MP_CHECK(mp::memoryReserveBytes() == mp::desktopReserveBytes(total), "and the default again");
        constexpr int64_t gb = int64_t{1} << 30;
        MP_CHECK(mp::clampReserveMB(300, 16 * gb) == 300, "300 MB typed is kept");
        MP_CHECK(mp::clampReserveMB(0, 16 * gb) == 50 && mp::clampReserveMB(10, 16 * gb) == 50, "50 MB at least");
        MP_CHECK(mp::clampReserveMB(9999999, 16 * gb) == 8192, "half of 16 GB at most");
        MP_CHECK(mp::MasterpieceProcessor::defaultMemoryLimitMB() ==
                     juce::SystemStats::getMemorySizeInMegabytes() * 95 / 100,
                 "the default limit is 95% of the memory");
      }
      // The load's estimate: the mean sample without its outliers, times the
      // samples left, beside what is in.
      {
        mp::LoadProgress lp;
        lp.resetBudget(0);
        lp.total.store(1000);
        for (int i = 0; i < 100; ++i) {
          const int64_t bytes = i % 50 == 49 ? 50'000'000 : 1'000'000;  // a long release now and then
          lp.charge(bytes);
          lp.done.store(i + 1);
        }
        const int64_t projected = lp.projectedBytes();
        const int64_t expect = lp.usedBytes.load() + int64_t{1'000'000} * 900;
        MP_CHECK(projected > expect - 2'000'000 && projected < expect + 2'000'000,
                 "projected " + std::to_string(projected) + ", expected about " + std::to_string(expect));
      }
      voicetest::Fixture fx;
      fx.attack = streamed;
      mp::VoiceEngine eng;
      eng.setStreamRings(false);
      eng.prepare(48000.0, 4, 1, 256);
      eng.setSampleProvider(fx.provider());
      const int readsBefore = disk->reads.load();
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.ratio = 1.0;
      st.gain = 1.0f;
      st.oneShot = true;
      eng.startVoice(st, 1);
      std::vector<float> out(4000, 0.0f);
      float* ptr[1] = {out.data()};
      eng.render(ptr, 1, 4000);
      double head = 0.0, after = 0.0;
      for (size_t i = 0; i < out.size(); ++i)
        if (i < 900) head += static_cast<double>(out[i]) * out[i];
        else if (i >= 1010) after += static_cast<double>(out[i]) * out[i];  // past the head of 1000 frames
      MP_CHECK(head > 1.0, "without rings the resident head still sounds");
      MP_CHECK(after < 1e-9, "and the voice is quiet past it");
      MP_CHECK(eng.streamingVoices() == 0 && disk->reads.load() == readsBefore,
               "with nothing read from the disk");
    }

    // A release longer than the head and the ring together, as most releases
    // of a reverberant set are (#548: four to seven seconds, past a head of
    // one and a ring of two). The ring is refilled behind the voice as it
    // reads, so the whole tail plays, the same as the release held whole.
    {
      constexpr int kLong = 48000;  // a second; the ring holds a quarter of one
      auto longWhole = voicetest::makeTone(220.0, 48000.0, kLong, 2, false);
      auto longDisk = std::make_shared<FakeDisk>();
      longDisk->all.assign(longWhole.frames.begin(), longWhole.frames.end());
      longDisk->channels = 2;
      const auto longStreamed = headOf(longWhole, 1000, longDisk);
      auto releaseVoice = [&](const mp::SampleBuffer& rel, mp::simd::Isa isa, double ratio,
                              int64_t* underruns) {
        voicetest::Fixture fx;
        fx.release = rel;
        mp::VoiceEngine eng;
        eng.setStreamSeconds(0.25);
        eng.prepare(48000.0, 4, 2, 256);
        eng.setSimdIsa(isa);
        eng.setSampleProvider(fx.provider());
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.ratio = ratio;
        st.gain = 0.5f;
        eng.startVoice(st, 1);
        std::vector<float> all, l(256), r(256);
        float* out[2] = {l.data(), r.data()};
        // Past the end of the release at either speed.
        const int blocks = static_cast<int>(kLong / ratio / 256.0) + 12;
        for (int b = 0; b < blocks; ++b) {
          if (b == 4) eng.noteOff(1, mp::NoteRelease{});
          // Live, the streamer has the 5 ms of each block to refill the ring.
          // Here it is given one full pass over the voices at the release and
          // every four blocks after, however long a pass takes: the ring holds
          // more than thirty blocks and is due once half of it is free. A fixed
          // sleep measured the machine, and a loaded test runner missed a
          // refill now and then.
          if (b >= 4 && (b - 4) % 4 == 0 && eng.streamingVoices() > 0) {
            const int64_t from = eng.streamerPasses();
            const auto giveUp = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
            while (eng.streamerPasses() < from + 2 && std::chrono::steady_clock::now() < giveUp)
              std::this_thread::sleep_for(std::chrono::microseconds(100));
          }
          std::fill(l.begin(), l.end(), 0.0f);
          std::fill(r.begin(), r.end(), 0.0f);
          eng.render(out, 2, 256);
          all.insert(all.end(), l.begin(), l.end());
          all.insert(all.end(), r.begin(), r.end());
        }
        if (underruns != nullptr) *underruns = eng.streamUnderruns();
        return all;
      };
      for (const double ratio : {1.0, 1.37}) {
        std::vector<mp::simd::Isa> isas{mp::simd::Isa::None};
        for (const auto isa : mp::simd::available()) isas.push_back(isa);
        for (const auto isa : isas) {
          const std::string what = std::string(mp::simd::isaName(isa)) + " at ratio " + std::to_string(ratio);
          const auto plain = releaseVoice(longWhole, isa, ratio, nullptr);
          int64_t underruns = -1;
          const auto viaDisk = releaseVoice(longStreamed, isa, ratio, &underruns);
          MP_CHECK(underruns == 0, what + ": a release longer than its ring streams with no underrun, got " +
                                       std::to_string(underruns));
          // The last quarter second, well past head and ring: it sounds.
          const size_t lateFrom = static_cast<size_t>((4 * 256 + (kLong - 12000) / ratio) * 2);
          double late = 0.0;
          for (size_t i = lateFrom; i < viaDisk.size() && i < lateFrom + 4000; ++i)
            late = std::max(late, static_cast<double>(std::fabs(viaDisk[i])));
          MP_CHECK(late > 0.05, what + ": the end of a long streamed release sounds (peak " +
                                    std::to_string(late) + ")");
          double worst = 0.0;
          for (size_t i = 0; i < plain.size() && i < viaDisk.size(); ++i)
            worst = std::max(worst, static_cast<double>(std::fabs(plain[i] - viaDisk[i])));
          // Off its own pitch, the few frames a vector run leaves at the seam
          // and at each turn of the ring are worked out one at a time, and the
          // two ways round round differently in the last place.
          bool exact = ratio == 1.0 || isa == mp::simd::Isa::None;
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          exact = false;
#endif
          if (exact)
            MP_CHECK(worst == 0.0, what + ": the long streamed release the same as the release held whole (worst " +
                                       std::to_string(worst) + ")");
          else
            MP_CHECK(worst < 1e-6, what + ": the long streamed release the same within rounding (worst " +
                                       std::to_string(worst) + ")");
        }
      }
    }
  }
};
static StreamingTest g_streaming;

// Holding samples as 16-bit halves what an organ costs to keep resident, and
// it is the difference between a large set fitting in a machine and not. The
// engine must render the compact form through the same voice path, at the same
// pitch and level, differing only by the quantisation itself.
class CompactStorageTest final : public mp::test::Test {
public:
  CompactStorageTest()
    : Test("functional.samples.compact-storage", Category::Functional) {}

  // The same audio, quantised the way SampleLibrary quantises it: scaled by
  // the file's own peak first, so a quiet sample still uses all sixteen bits.
  static mp::SampleBuffer toInt16(const mp::SampleBuffer& src) {
    mp::SampleBuffer out;
    out.numChannels = src.numChannels;
    out.sampleRate = src.sampleRate;
    out.numFrames = src.numFrames;
    out.loopStart = src.loopStart;
    out.loopEnd = src.loopEnd;
    float peak = 0.0f;
    for (float v : src.frames) peak = std::max(peak, std::fabs(v));
    out.pcmScale = peak > 0.0f ? peak / 32767.0f : 1.0f;
    const float toCounts = peak > 0.0f ? 32767.0f / peak : 0.0f;
    out.pcm16.reserve(src.frames.size());
    for (float v : src.frames)
      out.pcm16.push_back(static_cast<int16_t>(
          std::clamp(std::round(v * toCounts), -32767.0f, 32767.0f)));
    return out;
  }

  static double renderOne(const mp::SampleBuffer& buf, double ratio,
                          std::vector<float>& out) {
    constexpr double kSr = 48000.0;
    voicetest::Fixture fx;
    fx.attack = buf;
    mp::VoiceEngine eng;
    eng.prepare(kSr, 4, 1, static_cast<int>(out.size()));
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = ratio;
    st.gain = 1.0f;
    const bool started = eng.startVoice(st, 1) >= 0;
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, static_cast<int>(out.size()));
    return started ? 1.0 : 0.0;
  }

  void run() override {
    constexpr double kSr = 48000.0;
    constexpr int kFrames = 2000;
    const auto tone = voicetest::makeTone(440.0, kSr, kFrames, 1, false);
    const auto compact = toInt16(tone);

    MP_CHECK(!tone.compact() && compact.compact(),
             "the two buffers report which format they hold");
    MP_CHECK(compact.residentBytes() * 2 == tone.residentBytes(),
             "sixteen bits is exactly half of thirty-two");

    // The accessor has to return the true value, not the raw count: anything
    // outside the render path reads through it.
    double worstAccessor = 0.0;
    for (int64_t f = 0; f < kFrames; ++f)
      worstAccessor = std::max(
          worstAccessor,
          std::fabs(static_cast<double>(tone.sample(f, 0) - compact.sample(f, 0))));
    MP_CHECK(worstAccessor < 4e-5,
             "reading a compact buffer gives back the sample, not the count");

    // Out of range must still be silence rather than a scaled garbage read.
    MP_CHECK(compact.sample(-1, 0) == 0.0f && compact.sample(kFrames, 0) == 0.0f,
             "a compact buffer is silent outside its own length");

    // The render is what actually matters. Both formats go through the same
    // voice path; only the quantisation may differ, and a 16-bit quantisation
    // of a full-scale sine sits around -96 dBFS.
    for (double ratio : {1.0, 0.5, 1.5}) {
      std::vector<float> a(kFrames, 0.0f), b(kFrames, 0.0f);
      renderOne(tone, ratio, a);
      renderOne(compact, ratio, b);

      double worst = 0.0, energyA = 0.0, energyB = 0.0;
      for (int i = 0; i < kFrames; ++i) {
        worst = std::max(worst, std::fabs(static_cast<double>(a[i] - b[i])));
        energyA += static_cast<double>(a[i]) * a[i];
        energyB += static_cast<double>(b[i]) * b[i];
      }
      MP_CHECK(worst < 1e-3,
               "the compact render tracks the float render sample for sample");
      MP_CHECK(energyA > 1.0 && std::fabs(energyA - energyB) / energyA < 1e-3,
               "and carries the same level, so the peak scaling is undone "
               "exactly where it was applied");
    }

    // A quiet sample is the case peak scaling exists for: truncating it
    // straight to int16 would throw away the bits it most needs.
    auto quiet = voicetest::makeTone(440.0, kSr, kFrames, 1, false);
    for (auto& v : quiet.frames) v *= 0.001f; // -60 dBFS
    const auto quietCompact = toInt16(quiet);
    double worstQuiet = 0.0, peakQuiet = 0.0;
    for (int64_t f = 0; f < kFrames; ++f) {
      worstQuiet = std::max(worstQuiet, std::fabs(static_cast<double>(
                                            quiet.sample(f, 0) -
                                            quietCompact.sample(f, 0))));
      peakQuiet = std::max(peakQuiet, std::fabs(static_cast<double>(quiet.sample(f, 0))));
    }
    MP_CHECK(peakQuiet > 0.0 && worstQuiet / peakQuiet < 1e-4,
             "a quiet sample keeps its full resolution, because it is scaled "
             "by its own peak and not by full scale");

    // Silence must not divide by a zero peak.
    mp::SampleBuffer silent;
    silent.numChannels = 1;
    silent.sampleRate = kSr;
    silent.numFrames = 8;
    silent.frames.assign(8, 0.0f);
    const auto silentCompact = toInt16(silent);
    for (int64_t f = 0; f < 8; ++f)
      MP_CHECK(silentCompact.sample(f, 0) == 0.0f,
               "a silent sample quantises to silence, not to a NaN");
  }
};
static CompactStorageTest g_compactStorage;

class VoiceEngineInterpolationTest final : public mp::test::Test {
public:
  VoiceEngineInterpolationTest()
    : Test("functional.voice.interpolation", Category::Functional) {}
  void run() override {
    constexpr double kSr = 48000.0;
    constexpr double kHz = 440.0;
    constexpr int kFrames = 2000;

    // A pure tone with no loop: the voice runs from frame 0 straight off the
    // end, crossing BOTH seams (leading edge, then trailing edge).
    voicetest::Fixture fx;
    fx.attack = voicetest::makeTone(kHz, kSr, kFrames, 1, false);

    mp::VoiceEngine eng;
    eng.prepare(kSr, 4, 1, kFrames);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;  // exact frame alignment: output must equal the source
    st.gain = 1.0f;
    MP_CHECK(eng.startVoice(st, 1) >= 0, "voice started");

    std::vector<float> out(kFrames, 0.0f);
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, kFrames);

    // At ratio 1.0 with integral cursors, Hermite reduces to the sample
    // itself, so the render must reproduce the source frame for frame —
    // through both seams. An off-by-one in the interior path shows up here
    // immediately as a one-frame shift.
    int mismatches = 0;
    for (int i = 0; i < kFrames - 1; ++i)
      if (std::fabs(out[i] - fx.attack.frames[static_cast<size_t>(i)]) > 1e-5f)
        ++mismatches;
    MP_CHECK(mismatches == 0,
             "interior and edge interpolation reproduce the source exactly");

    // Fractional cursor: the interpolated signal must stay a clean sine, with
    // no step at the seam where the fast path takes over (frame 1) or hands
    // back (frame numFrames-3).
    voicetest::Fixture fx2;
    fx2.attack = voicetest::makeTone(kHz, kSr, kFrames, 1, false);
    mp::VoiceEngine e2;
    e2.prepare(kSr, 4, 1, kFrames);
    e2.setSampleProvider(fx2.provider());
    mp::VoiceStart s2 = st;
    s2.pipe = &fx2.pipe;
    s2.layer = &fx2.pipe.layers[0];
    s2.ratio = 0.5; // lands halfway between frames, worst case for the taps
    MP_CHECK(e2.startVoice(s2, 1) >= 0, "fractional voice started");

    std::vector<float> frac(kFrames, 0.0f);
    float* fptr[1] = {frac.data()};
    e2.render(fptr, 1, kFrames);

    // Compare against the analytic sine the source was built from. Hermite on
    // an oversampled sine is accurate to well under a percent; a seam bug
    // would blow past this on exactly one or two frames.
    double worst = 0.0;
    for (int i = 2; i < kFrames - 2; ++i) {
      const double t = 0.5 * i; // source position for ratio 0.5
      const double want =
          std::sin(2.0 * 3.141592653589793 * kHz * t / kSr);
      worst = std::max(worst, std::fabs(want - static_cast<double>(frac[i])));
    }
    MP_CHECK(worst < 0.02,
             "fractional interpolation tracks the source across both seams");

    // A one-frame buffer exercises the edge path exclusively: every tap is out
    // of range, and it must not read past the allocation.
    mp::SampleBuffer tiny;
    tiny.numChannels = 1;
    tiny.sampleRate = kSr;
    tiny.numFrames = 1;
    tiny.frames = {0.5f};
    voicetest::Fixture fx3;
    fx3.attack = tiny;
    mp::VoiceEngine e3;
    e3.prepare(kSr, 4, 1, 64);
    e3.setSampleProvider(fx3.provider());
    mp::VoiceStart s3 = st;
    s3.pipe = &fx3.pipe;
    s3.layer = &fx3.pipe.layers[0];
    e3.startVoice(s3, 1);
    std::vector<float> t3(64, 0.0f);
    float* tp[1] = {t3.data()};
    e3.render(tp, 1, 64);
    for (float x : t3)
      MP_CHECK(std::isfinite(x), "a one-frame sample never reads out of bounds");

    // Stereo source into a mono render, and mono source into stereo: the
    // channel clamp lives in both paths and must behave the same either way.
    voicetest::Fixture fx4;
    fx4.attack = voicetest::makeTone(kHz, kSr, 500, 2, false);
    mp::VoiceEngine e4;
    e4.prepare(kSr, 4, 2, 256);
    e4.setSampleProvider(fx4.provider());
    mp::VoiceStart s4 = st;
    s4.pipe = &fx4.pipe;
    s4.layer = &fx4.pipe.layers[0];
    e4.startVoice(s4, 1);
    std::vector<float> L(256, 0.0f), R(256, 0.0f);
    float* st4[2] = {L.data(), R.data()};
    e4.render(st4, 2, 256);
    for (int i = 0; i < 256; ++i)
      MP_CHECK(std::fabs(L[i] - R[i]) < 1e-6f,
               "both channels of a stereo source render identically here");
  }
};
static VoiceEngineInterpolationTest g_voiceInterp;

// A helper thread the system holds back: the block takes its work and ends
// without it, with the same samples, and the thread joins again when it can.
class VoiceEngineLateHelperTest final : public mp::test::Test {
public:
  VoiceEngineLateHelperTest() : Test("functional.voice.late-helper", Category::Functional) {}

  void run() override {
    for (const bool lockFree : {false, true}) {
      rounds(lockFree, false);
      rounds(lockFree, true);
    }
  }

private:
  void rounds(bool lockFree, bool buses) {
    constexpr int kVoices = 256;
    constexpr int kFrames = 256;
    const std::string how = std::string(lockFree ? "lock-free" : "lock") + (buses ? ", buses" : ", one bus") + ": ";
    voicetest::Fixture fx;
    mp::VoiceEngine held, free;
    for (auto* e : {&held, &free}) {
      mp::VoiceEngine::ParallelTuning t;
      t.atomicWait = lockFree;
      e->setParallelTuning(t);
      e->setBusCount(2);
      e->prepare(48000.0, kVoices, 2, kFrames);
      e->setSampleProvider(fx.provider());
      e->setShareFrom(0.0);
      e->setRenderThreads(4, 8);
      for (int i = 0; i < kVoices; ++i) {
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.gain = 0.01f * static_cast<float>(1 + i % 7);
        st.busIndex = i % 2;
        e->startVoice(st, static_cast<uint64_t>(i + 1));
      }
    }
    // Every helper of one engine stands still until let go, after two
    // seconds at most.
    std::atomic<bool> go{false};
    std::atomic<int> standing{0};
    held.setWorkerHook([&] {
      standing.fetch_add(1);
      const auto t0 = std::chrono::steady_clock::now();
      while (!go.load() && std::chrono::steady_clock::now() - t0 < std::chrono::seconds(2))
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    });
    for (int k = 0; k < 2000 && standing.load() < 3; ++k) std::this_thread::sleep_for(std::chrono::milliseconds(1));
    MP_CHECK(standing.load() == 3, how + "three helpers stand still");

    const auto block = [&](mp::VoiceEngine& e, std::vector<float>& out) {
      out.assign(4 * kFrames, 0.0f);
      float* a[2] = {out.data(), out.data() + kFrames};
      float* b[2] = {out.data() + 2 * kFrames, out.data() + 3 * kFrames};
      float* const* both[2] = {a, b};
      if (buses)
        e.renderBuses(both, 2, 2, kFrames);
      else
        e.render(a, 2, kFrames);
    };
    std::vector<float> x, y;
    double worstMs = 0.0;
    bool same = true;
    for (int n = 0; n < 8; ++n) {
      const auto t0 = std::chrono::steady_clock::now();
      block(held, x);
      worstMs = std::max(worstMs, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
      block(free, y);
      same = same && x == y;
    }
    MP_CHECK(worstMs < 1000.0, how + "no block waits for a helper standing still, worst " + std::to_string(worstMs) +
                                   " ms");
    MP_CHECK(same, how + "the same samples");
    bool heard = false;
    for (const float v : x) heard = heard || v != 0.0f;
    MP_CHECK(heard, how + "voices sound");

    // Let go, they look for the jobs they missed, find them closed, and take
    // part in the next ones.
    go.store(true);
    same = true;
    for (int n = 0; n < 400; ++n) {
      block(held, x);
      block(free, y);
      same = same && x == y;
      if (n % 50 == 0) std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    MP_CHECK(same, how + "the same samples with the helpers back");

    // Tasks: each one runs once, helpers early, late or asleep.
    std::vector<std::atomic<int>> ran(9);
    bool once = true;
    for (int n = 0; n < 2000; ++n) {
      for (auto& r : ran) r.store(0);
      held.runTasks(
          static_cast<int>(ran.size()),
          [](void* ctx, int k) { (*static_cast<std::vector<std::atomic<int>>*>(ctx))[static_cast<size_t>(k)].fetch_add(1); },
          &ran);
      for (auto& r : ran) once = once && r.load() == 1;
    }
    MP_CHECK(once, how + "every task runs once");

    // Jobs of every size one right after the other, between blocks too: each
    // task runs once, and none after its job is over.
    struct Job {
      std::array<std::atomic<int>, 200> ran{};
      std::atomic<bool> open{false};
      std::atomic<int> late{0};
    } job;
    once = true;
    same = true;
    for (int n = 0; n < 6000; ++n) {
      const int count = n % 3 == 0 ? 2 + n % 5 : 1 + (n * 7919) % 200;
      for (int k = 0; k < count; ++k) job.ran[static_cast<size_t>(k)].store(0);
      job.open.store(true);
      held.runTasks(
          count,
          [](void* ctx, int k) {
            auto& j = *static_cast<Job*>(ctx);
            if (!j.open.load()) j.late.fetch_add(1);
            j.ran[static_cast<size_t>(k)].fetch_add(1);
          },
          &job, 1 + n % 3);
      job.open.store(false);
      for (int k = 0; k < count; ++k) once = once && job.ran[static_cast<size_t>(k)].load() == 1;
      if (n % 40 != 0) continue;
      block(held, x);
      block(free, y);
      same = same && x == y;
    }
    MP_CHECK(once, how + "every task of every job runs once");
    MP_CHECK(job.late.load() == 0, how + "no task runs after its job");
    MP_CHECK(same, how + "the same samples between jobs");
    held.setWorkerHook({});
  }
};
static VoiceEngineLateHelperTest g_voiceLateHelper;

// Is holding samples as 16-bit a good trade, or does converting on every tap
// eat what halving the bytes buys?
//
// The answer depends entirely on the working set, so this measures the case
// that actually matters. A benchmark that plays 512 voices out of ONE small
// buffer answers the wrong question: that buffer lives in cache, the loads
// never miss, and the conversion is pure added cost — measured that way 16-bit
// came out 30% SLOWER. A real organ holds gigabytes and every tap is a miss.
// So each voice here reads its own multi-second sample, and the pool is sized
// past any last-level cache.
class CompactStoragePerfTest final : public mp::test::Test {
public:
  CompactStoragePerfTest()
    : Test("perf.voice.polyphony-compact", Category::Perf) {}

  static constexpr int kVoices = 512;
  static constexpr int kFramesPerSample = 120000; // 2.5 s at 48k
  static constexpr int kBlock = 256;
  static constexpr int kBlocks = 200;

  // One pipe per voice, each with its own sample, so no two voices share a
  // cache line and the gather is as scattered as a real tutti's.
  struct Bank {
    std::vector<mp::Pipe> pipes;
    std::vector<mp::SampleBuffer> buffers;

    mp::SampleProvider provider() {
      return [this](mp::Id id) -> const mp::SampleBuffer* {
        const auto i = static_cast<size_t>(id) - 1;
        return i < buffers.size() ? &buffers[i] : nullptr;
      };
    }
    int64_t bytes() const {
      int64_t n = 0;
      for (const auto& b : buffers) n += b.residentBytes();
      return n;
    }
  };

  static Bank makeBank(bool compact) {
    Bank bank;
    bank.buffers.reserve(kVoices);
    bank.pipes.reserve(kVoices);
    for (int i = 0; i < kVoices; ++i) {
      // Detuned per voice: a real chord is never one pitch, and identical
      // buffers would let the allocator or the prefetcher flatter the result.
      auto b = voicetest::makeTone(220.0 + i * 0.37, 48000.0, kFramesPerSample);
      bank.buffers.push_back(compact ? CompactStorageTest::toInt16(b)
                                     : std::move(b));

      mp::Pipe pipe;
      pipe.pipeId = static_cast<mp::Id>(200 + i);
      pipe.midiNote = 36 + (i % 61);
      mp::PipeLayer layer;
      layer.layerId = 1;
      mp::AttackSample a;
      a.id = 11;
      a.sample.sampleId = static_cast<mp::Id>(i + 1);
      layer.attacks.push_back(a);
      pipe.layers.push_back(std::move(layer));
      bank.pipes.push_back(std::move(pipe));
    }
    return bank;
  }

  static double runPool(Bank& bank) {
    mp::VoiceEngine eng;
    eng.prepare(48000.0, kVoices, 2);
    eng.setSampleProvider(bank.provider());
    for (int i = 0; i < kVoices; ++i) {
      mp::VoiceStart st;
      st.pipe = &bank.pipes[static_cast<size_t>(i)];
      st.layer = &bank.pipes[static_cast<size_t>(i)].layers[0];
      st.velocity = 64;
      st.ratio = 1.0 + 0.0005 * (i % 97);
      st.gain = 0.02f;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }

    std::vector<float> l(kBlock, 0.0f), r(kBlock, 0.0f);
    float* out[2] = {l.data(), r.data()};

    // Wall time, not std::clock: the engine may hand work to its pool, and CPU
    // time sums across threads, so it could never show a speedup.
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < kBlocks; ++b) {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, kBlock);
    }
    const auto t1 = std::chrono::steady_clock::now();
    const double sec = std::chrono::duration<double>(t1 - t0).count();
    const double audioSec = (kBlocks * kBlock) / 48000.0;
    return sec > 0.0 ? audioSec / sec : 9999.0;
  }

  void run() override {
    Bank wide = makeBank(false);
    Bank compact = makeBank(true);
    MP_CHECK(compact.bytes() * 2 == wide.bytes(),
             "the compact bank is exactly half the size");
    MP_CHECK(compact.buffers[0].loops() && wide.buffers[0].loops(),
             "both banks loop, or the pool would drain mid-run");

    const double wideRt = runPool(wide);
    const double compactRt = runPool(compact);

    std::printf("        %d voices over %.0f MB / %.0f MB working set:"
                " 32-bit float %.2fx rt, 16-bit %.2fx rt\n",
                kVoices, wide.bytes() / (1024.0 * 1024.0),
                compact.bytes() / (1024.0 * 1024.0), wideRt, compactRt);

    MP_CHECK(wideRt > 1.0 && compactRt > 1.0,
             "both resident formats render faster than real time");
  }
};
static CompactStoragePerfTest g_compactPerf;

// Offline render (#1466): a bounce runs faster than real time, so a disk
// that keeps up with live playing falls behind it. With the engine told it
// renders offline, a voice waits for its streamed frames: the bounce plays
// what a fully loaded sample plays, sample for sample, with no underrun.
class OfflineStreamingTest final : public mp::test::Test {
public:
  OfflineStreamingTest() : Test("functional.samples.streaming-offline", Category::Functional) {}

  struct Result {
    std::vector<float> out;
    int64_t underruns = 0;
  };
  // One voice of `buf`, as blocks of 256 rendered back to back with no
  // pause between them: a bounce.
  static Result bounce(const mp::SampleBuffer& buf, int frames, bool offline) {
    voicetest::Fixture fx;
    fx.attack = buf;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, 256);
    eng.setWaitForStreams(offline);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.oneShot = true;
    eng.startVoice(st, 1);
    Result r;
    std::vector<float> block(256);
    float* ptr[1] = {block.data()};
    for (int done = 0; done < frames; done += 256) {
      std::fill(block.begin(), block.end(), 0.0f);
      eng.render(ptr, 1, 256);
      r.out.insert(r.out.end(), block.begin(), block.end());
    }
    r.out.resize(static_cast<size_t>(frames));
    r.underruns = eng.streamUnderruns();
    return r;
  }

  void run() override {
    constexpr int kFrames = 12000;
    const auto whole = voicetest::makeTone(220.0, 48000.0, kFrames, 1, false);
    auto disk = std::make_shared<StreamingTest::FakeDisk>();
    disk->all.assign(whole.frames.begin(), whole.frames.end());
    // A head of 1000 frames, and a disk that takes 30 ms a read: the voice
    // reaches the end of the head in four blocks, long before the first read
    // is back.
    auto slow = StreamingTest::headOf(whole, 1000, disk);
    auto tail = std::make_shared<mp::SampleTail>(*slow.tail);
    const auto fast = tail->read;
    tail->read = [fast](int64_t start, int n, float* dest, int ch) -> int64_t {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      return fast(start, n, dest, ch);
    };
    slow.tail = tail;

    const auto plain = bounce(whole, kFrames - 8, false);
    const auto live = bounce(slow, kFrames - 8, false);
    MP_CHECK(live.underruns > 0, "live, the slow disk falls behind a bounce: " +
                                     std::to_string(live.underruns) + " underrun(s)");
    const auto offline = bounce(slow, kFrames - 8, true);
    MP_CHECK(offline.underruns == 0, "offline, no underrun: " + std::to_string(offline.underruns));
    double worst = 0.0;
    for (size_t i = 0; i < plain.out.size(); ++i)
      worst = std::max(worst, static_cast<double>(std::fabs(plain.out[i] - offline.out[i])));
    MP_CHECK(worst == 0.0, "offline, the streamed sample bit for bit the loaded one: worst " + std::to_string(worst));
    MP_CHECK(disk->reads.load() > 0, "and the frames came from the disk");
  }
};
static OfflineStreamingTest g_offlineStreaming;
