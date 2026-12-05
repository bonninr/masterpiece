// Disk streaming and latency diagnostics (#1455): the counters Settings >
// Diagnostics shows live, and the .zip its Export button writes.
#include "MpTest.h"

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_sampler/VoiceEngine.h"

#include <chrono>
#include <cmath>
#include <memory>
#include <thread>

namespace {

// A one-shot of `frames` frames whose head is resident and whose rest comes
// from a "disk" that takes `readMs` for every read.
mp::SampleBuffer slowStreamed(int frames, int head, int readMs) {
  auto all = std::make_shared<std::vector<float>>(static_cast<size_t>(frames));
  for (int i = 0; i < frames; ++i)
    (*all)[static_cast<size_t>(i)] = static_cast<float>(std::sin(2.0 * 3.141592653589793 * 220.0 * i / 48000.0));
  mp::SampleBuffer out;
  out.numChannels = 1;
  out.sampleRate = 48000.0;
  out.numFrames = head;
  out.frames.assign(all->begin(), all->begin() + head);
  auto tail = std::make_shared<mp::SampleTail>();
  tail->totalFrames = frames;
  tail->read = [all, readMs](int64_t start, int n, float* dest, int ch) -> int64_t {
    std::this_thread::sleep_for(std::chrono::milliseconds(readMs));
    for (int f = 0; f < n; ++f)
      for (int c = 0; c < ch; ++c) {
        const auto src = static_cast<size_t>(start + f);
        dest[static_cast<size_t>(f) * static_cast<size_t>(ch) + static_cast<size_t>(c)] =
            src < all->size() ? (*all)[src] : 0.0f;
      }
    return n;
  };
  out.tail = std::move(tail);
  return out;
}

}  // namespace

class StreamDiagnosticsTest final : public mp::test::Test {
public:
  StreamDiagnosticsTest() : Test("functional.diagnostics.stream-underruns", mp::test::Category::Functional) {}

  void run() override {
    auto sample = slowStreamed(48000, 1000, 40);
    mp::Pipe pipe;
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    pipe.pipeId = 100;
    pipe.midiNote = 57;
    pipe.layers.push_back(std::move(layer));

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4, 1, 8000);
    eng.setSampleProvider([&sample](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &sample : nullptr; });
    auto d = eng.streamDiagnostics();
    MP_CHECK(d.underruns == 0 && d.lastUnderrunMs < 0.0 && d.reads == 0, "a prepared engine has counted nothing");

    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.oneShot = true;
    eng.startVoice(st, 1);
    // Straight past the head: the disk, 40 ms a read, cannot have kept up.
    std::vector<float> out(8000, 0.0f);
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, 8000);
    std::this_thread::sleep_for(std::chrono::milliseconds(300));

    d = eng.streamDiagnostics();
    MP_CHECK(d.underruns >= 1, "the late reader shows as an underrun: " + std::to_string(d.underruns));
    MP_CHECK(d.lastUnderrunMs >= d.sinceMs, "with the time it happened");
    MP_CHECK(d.reads >= 1 && d.samplesRead > 0, "the reads are counted: " + std::to_string(d.reads));
    MP_CHECK(d.readMicros.worst >= 35000, "the slowest read took the disk's 40 ms: " +
                                             std::to_string(d.readMicros.worst) + " us");
    MP_CHECK(d.readMicros.p99 >= 35000 && d.readMicros.average >= 35000.0,
             "and so did the average and the 99th percentile");
    MP_CHECK(d.streamingPeak >= 1, "one voice streamed at most: " + std::to_string(d.streamingPeak));
    MP_CHECK(d.queuePeak >= 1, "and waited for a read");

    eng.prepare(48000.0, 4, 1, 8000);
    d = eng.streamDiagnostics();
    MP_CHECK(d.underruns == 0 && d.reads == 0 && d.readMicros.count == 0 && d.streamingPeak == 0,
             "prepare() starts the counts again");
  }
};
static StreamDiagnosticsTest g_streamDiagnostics;

class BlockTimingTest final : public mp::test::Test {
public:
  BlockTimingTest() : Test("functional.diagnostics.block-timing", mp::test::Category::Functional) {}

  void run() override {
    // The distribution: 99 quick blocks and one that took twice its time.
    mp::Spread<10, 400> spread;
    for (int i = 0; i < 99; ++i) spread.record(100);
    spread.record(2000);
    const auto s = spread.summary();
    MP_CHECK(s.count == 100 && s.worst == 2000, "the slow block is the worst");
    MP_CHECK(s.p99 <= 110, "but not the 99th percentile: " + std::to_string(s.p99));
    MP_CHECK(std::abs(s.average - 119.0) < 0.01, "the average counts it: " + std::to_string(s.average));
    spread.record(100000);
    MP_CHECK(spread.summary().worst == 100000, "a value past the last bucket keeps its worst");

    // A block of one frame lasts 21 microseconds at 48 kHz: some of a
    // thousand of them overrun it, and each late one is counted.
    const juce::File minimal(juce::String(MP_TEST_FIXTURES_DIR) + "/minimal.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor proc;
    proc.setRateAndBufferSizeDetails(48000.0, 1);
    proc.prepareToPlay(48000.0, 1);
    MP_CHECK(proc.loadOrgan(minimal, 0, false).ok, "an organ loads");
    proc.resetCounters();
    juce::AudioBuffer<float> buffer(2, 1);
    juce::MidiBuffer none;
    for (int i = 0; i < 1000; ++i) {
      buffer.clear();
      proc.processBlock(buffer, none);
    }
    const auto t = proc.blockTiming();
    MP_CHECK(t.count == 1000, "every block is timed: " + std::to_string(t.count));
    MP_CHECK(t.worst > 0 && t.average > 0.0, "with its render time");
    MP_CHECK((proc.lateBlocksTotal() > 0) == (t.worst >= 1000),
             "a block over its time is late: " + std::to_string(proc.lateBlocksTotal()) + ", worst " +
                 std::to_string(t.worst));
    const auto report = proc.streamLatencyReport(256).joinIntoString("\n");
    MP_CHECK(report.contains("Underruns: 0") && report.contains("Block: 1 samples at 48000 Hz"),
             "the report names the counters: " + report.toStdString());
    MP_CHECK(report.contains("Device output latency: 5.3 ms") && report.contains("Late blocks:"),
             "the device's latency and the late blocks");
    proc.releaseResources();
  }
};
static BlockTimingTest g_blockTiming;

class DiagnosticsZipTest final : public mp::test::Test {
public:
  DiagnosticsZipTest() : Test("functional.diagnostics.export-zip", mp::test::Category::Functional) {}

  void run() override {
    const auto dir = juce::File::createTempFile("mp-diag");
    dir.createDirectory();
    const auto log = dir.getChildFile("masterpiece.log");
    log.replaceWithText("a log line\n");
    const auto settings = dir.getChildFile("settings.xml");
    settings.replaceWithText("<settings/>\n");
    const auto big = dir.getChildFile("huge.json");
    {
      juce::FileOutputStream out(big);
      juce::MemoryBlock chunk(1024 * 1024, true);
      for (int i = 0; i < 9; ++i) out.write(chunk.getData(), chunk.getSize());
    }
    const auto zip = dir.getChildFile("out.zip");
    juce::Array<juce::File> files{log, settings, big, dir.getChildFile("missing.log"), log};
    MP_CHECK(mp::MasterpieceProcessor::writeDiagnosticsZip(zip, "the report\nUnderruns: 3", files),
             "the .zip is written");
    const auto nested = dir.getChildFile("no-such-folder").getChildFile("Documents").getChildFile("out.zip");
    MP_CHECK(mp::MasterpieceProcessor::writeDiagnosticsZip(nested, "the report", files) && nested.existsAsFile(),
             "the .zip is written into a folder that did not exist");

    juce::ZipFile read(zip);
    juce::StringArray names;
    for (int i = 0; i < read.getNumEntries(); ++i) names.add(read.getEntry(i)->filename);
    MP_CHECK(names.joinIntoString(",") == "report.txt,masterpiece.log,settings.xml",
             "the report, the log and the settings, each once, nothing too big or missing: " +
                 names.joinIntoString(",").toStdString());
    std::unique_ptr<juce::InputStream> in(read.createStreamForEntry(0));
    MP_CHECK(in != nullptr && in->readEntireStreamAsString() == "the report\nUnderruns: 3",
             "the report as given");
    std::unique_ptr<juce::InputStream> second(read.createStreamForEntry(1));
    MP_CHECK(second != nullptr && second->readEntireStreamAsString() == log.loadFileAsString(), "the log as on disk");
    dir.deleteRecursively();
  }
};
static DiagnosticsZipTest g_diagnosticsZip;

// A burst of releases (#1443): a chord let go on a large registration arms a
// few hundred streamed releases in one block, and each has only its resident
// head, 0.3 s here, before it plays from its ring. The "disk" takes 1 ms a
// read plus 3 ms a second of sound, what a converted tail cost on the
// reporter's computer. Read whole, one after another, the last ring of 200
// was filled 0.8 s after the chord.
class StreamBurstTest final : public mp::test::Test {
public:
  StreamBurstTest() : Test("functional.sampler.stream-burst", mp::test::Category::Functional) {}

  void run() override {
    constexpr int kVoices = 200;
    constexpr int kHead = 14400;  // 0.3 s
    constexpr int kFrames = 48000 * 3;
    auto all = std::make_shared<std::vector<float>>(static_cast<size_t>(kFrames));
    for (int i = 0; i < kFrames; ++i)
      (*all)[static_cast<size_t>(i)] = static_cast<float>(0.5 * std::sin(2.0 * 3.141592653589793 * 110.0 * i / 48000.0));
    mp::SampleBuffer sample;
    sample.numChannels = 1;
    sample.sampleRate = 48000.0;
    sample.numFrames = kHead;
    sample.frames.assign(all->begin(), all->begin() + kHead);
    auto tail = std::make_shared<mp::SampleTail>();
    tail->totalFrames = kFrames;
    tail->read = [all](int64_t start, int n, float* dest, int ch) -> int64_t {
      std::this_thread::sleep_for(std::chrono::microseconds(1000 + static_cast<int64_t>(n) * 3000 / 48000));
      for (int f = 0; f < n; ++f)
        for (int c = 0; c < ch; ++c) {
          const auto src = static_cast<size_t>(start + f);
          dest[static_cast<size_t>(f) * static_cast<size_t>(ch) + static_cast<size_t>(c)] =
              src < all->size() ? (*all)[src] : 0.0f;
        }
      return n;
    };
    sample.tail = std::move(tail);

    mp::Pipe pipe;
    mp::PipeLayer layer;
    layer.layerId = 1;
    mp::AttackSample a;
    a.id = 11;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    pipe.pipeId = 100;
    pipe.midiNote = 45;
    pipe.layers.push_back(std::move(layer));

    mp::VoiceEngine eng;
    eng.setStreamSeconds(1.0);
    eng.prepare(48000.0, 256, 1, kHead + 256);
    eng.setSampleProvider([&sample](mp::Id id) -> const mp::SampleBuffer* { return id == 1 ? &sample : nullptr; });
    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    st.ratio = 1.0;
    st.gain = 1.0f / kVoices;
    st.oneShot = true;
    const auto chord = std::chrono::steady_clock::now();
    for (int i = 0; i < kVoices; ++i) eng.startVoice(st, static_cast<uint64_t>(i + 1));
    MP_CHECK(eng.streamingVoices() == kVoices, "every release streams: " + std::to_string(eng.streamingVoices()));
    // The head plays for 0.3 s; then every voice reads its ring.
    std::this_thread::sleep_until(chord + std::chrono::milliseconds(300));
    std::vector<float> out(static_cast<size_t>(kHead + 256), 0.0f);
    float* ptr[1] = {out.data()};
    eng.render(ptr, 1, kHead + 256);
    MP_CHECK(eng.streamUnderruns() == 0,
             "every ring had its first frames when its head ran out; short: " +
                 std::to_string(eng.streamUnderruns()) + " of " + std::to_string(kVoices));

    // Played on at the pace of the audio, the 200 voices sum to the tone
    // itself, frame for frame: the rings hold the file as it is.
    double worst = 0.0;
    int64_t frame = kHead + 256;
    std::vector<float> block(256);
    float* bp[1] = {block.data()};
    auto next = std::chrono::steady_clock::now();
    for (int b = 0; b < 120; ++b) {
      next += std::chrono::microseconds(5333);
      std::this_thread::sleep_until(next);
      std::fill(block.begin(), block.end(), 0.0f);
      eng.render(bp, 1, 256);
      for (int f = 0; f < 256; ++f, ++frame)
        worst = std::max(worst, static_cast<double>(std::fabs(block[static_cast<size_t>(f)] -
                                                               (*all)[static_cast<size_t>(frame)])));
    }
    MP_CHECK(eng.streamUnderruns() == 0, "and none ran short after: " + std::to_string(eng.streamUnderruns()));
    MP_CHECK(worst < 1e-4, "the releases play the file: worst difference " + std::to_string(worst));
  }
};
static StreamBurstTest g_streamBurst;
