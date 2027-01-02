#include "MasterpieceProcessor.h"
#include "EqText.h"
#include "../mp_ui/StyleParts.h"
#include "../mp_control/ConsoleProfile.h"
#include "MpControllers.h"
#include "../mp_core/Prefetch.h"
#include "DataFolder.h"
#include "MidiPorts.h"
#include "../mp_sampler/TouchPages.h"
#include "SystemMemory.h"
#include "../mp_archive/OrganArchive.h"
#include "../mp_archive/OrganInstaller.h"

#include "../mp_core/GrandOrgueImport.h"
#include "../mp_jorgan/JOrganImport.h"
#include "../mp_core/LoadPlan.h"
#include "../mp_core/ContainerPath.h"
#include "../mp_core/PathCase.h"
#include "../mp_core/PlainNumber.h"
#include "../mp_core/Utf8Path.h"
#include "../mp_core/SparseLoading.h"
#include "../mp_core/Temperament.h"
#include "RealtimeThread.h"
#include "../mp_core/Features.h"
#include "Translations.h"
#include <algorithm>
#include <map>
#include <set>
#include <tuple>
#include <cassert>
#include <cmath>
#include <cstring>
#include <limits>
#include <memory>
#include <sstream>
#include <thread>
#include <unordered_set>
#include <vector>

#if defined(__linux__)
#include <sched.h>
#endif

namespace mp {
// Every stage after the mixer holds a state per output pair: each covers them all.
static_assert(OutputLimiter::kMaxPairs >= MasterpieceProcessor::kMaxOutputPairs);
static_assert(OutputCompressor::kMaxPairs >= MasterpieceProcessor::kMaxOutputPairs);
static_assert(RankEq::kMaxPairs >= MasterpieceProcessor::kMaxOutputs);
static_assert(LiveLevels::kMaxPairs >= MasterpieceProcessor::kMaxOutputs);
static_assert(VoicingEq::kMaxChannels >= MasterpieceProcessor::kMaxOutputChannels);

namespace {
// The lines of a settings text, without those that hold a "nan" or an "inf"
// where a number goes, as a damaged file can: no limit catches the first.
juce::StringArray settingsLines(const juce::String& text) {
  auto lines = juce::StringArray::fromLines(text);
  for (int i = lines.size(); --i >= 0;) {
    if (!lines[i].containsIgnoreCase(" nan") && !lines[i].containsIgnoreCase("inf")) continue;
    const auto words = juce::StringArray::fromTokens(lines[i], " ", "");
    for (int w = 1; w < words.size(); ++w) {
      const auto word = words[w].trimCharactersAtStart("+-").trim();
      if (word.equalsIgnoreCase("nan") || word.equalsIgnoreCase("inf")) {
        lines.remove(i);
        break;
      }
    }
  }
  return lines;
}

// A switch's DefaultInputOutputSwitchAsgnCode for a function of the player's
// own, for a console button with no combination behind it.
constexpr int kAsgnSequencerNext = 900366, kAsgnSequencerPrevious = 900369, kAsgnGeneralCancel = 900581;

// The settings file's name for Real-time render threads. The older one holds a
// 0 from every phone: the program had no way for it on Android then.
#if JUCE_ANDROID
constexpr const char* kRealtimeKey = "audiopriority";
#else
constexpr const char* kRealtimeKey = "realtimethreads";
#endif

// Writes every channel of a buffer once, so the audio thread's first use of it
// is no page fault: setSize with a clear asks the system for zero pages, which
// come into memory at the first write.
void touchBuffer(juce::AudioBuffer<float>& buffer) {
  for (int c = 0; c < buffer.getNumChannels(); ++c)
    mp::touchPages(buffer.getWritePointer(c), static_cast<size_t>(buffer.getNumSamples()) * sizeof(float));
}
}  // namespace

// The cores this program may run on. The machine's count is the usual
// answer; on Linux a program can be held to fewer of them -- taskset, a
// container, a cgroup -- and render threads beyond those only wait on each
// other for the same core: a full organ held to one core of eight ran its
// audio thread behind seven workers it had started for the other seven.
static int usableCores() {
  int cores = static_cast<int>(std::thread::hardware_concurrency());
#if defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  if (sched_getaffinity(0, sizeof(set), &set) == 0) {
    const int allowed = CPU_COUNT(&set);
    if (allowed > 0 && (cores <= 0 || allowed < cores)) cores = allowed;
  }
#endif
  return cores;
}

int MasterpieceProcessor::defaultPolyphony() const {
  // Never below 0.7.11's 1,536: a full pool takes a sounding pipe's place,
  // and 768 on four threads took a pedal release on every note of a Widor
  // toccata (#320). Streamed releases hold a 2-second ring a voice, 768 KB,
  // so they keep 1,536.
  if (samples_.streamReleases()) return 1536;
  return std::clamp(kVoicesPerThread * usableCores(), 1536, kMostVoicesUnasked);
}

int MasterpieceProcessor::checkPolyphony() {
  return std::min(maxPolyphonySetting(), std::max(kMostVoicesUnasked, 8192 * usableCores()));
}

static juce::AudioProcessorValueTreeState::ParameterLayout makeLayout() {
  std::vector<std::unique_ptr<juce::RangedAudioParameter>> p;
  // Shoes/controls automatable (M3); M1: master gain + simple-wav toggle.
  // 0.9 clipped: a 15-stop tutti on a real set peaked at +0.3 dBFS. An organ
  // is meant to be quiet on one stop and overwhelming on full organ, so the
  // dynamic range is correct — what was missing is headroom for the top of it.
  // This is a provisional calibration: proper gain staging (per-rank levels
  // from the ODF, bus trims, a limiter on the master) is M4 mixer work.
  p.push_back(std::make_unique<juce::AudioParameterFloat>("masterGain", "Master Gain",
      // Up to +24 dB. A sample set is recorded at the level the recordist
      // chose, and a quiet one with a few stops drawn can sit 30 dB below a
      // tutti — so the fader has to be able to bring that up, not merely trim
      // a loud one down. The UI drives this in decibels, which is the only
      // scale on which a volume control feels linear.
      // Starts at unity rather than the 0.35 (-9 dB) it used to, which had
      // the organ sounding timid the first time anyone pressed a key. Unity
      // is what the recordist's own level gives, and the fader reaches +24 dB
      // above it for a quiet set.
      juce::NormalisableRange<float>(0.0f, 16.0f, 0.0001f), 1.0f));
  p.push_back(std::make_unique<juce::AudioParameterBool>("simpleWavOnly", "Simple WAV (no DSP)", false));
  return { p.begin(), p.end() };
}

// The loading lines of a settings text, by key (below).
static void readLoading(const juce::String& text, std::map<juce::String, juce::String>& into);

MasterpieceProcessor::MasterpieceProcessor()
  : juce::AudioProcessor(juce::AudioProcessor::BusesProperties()
      .withOutput("Out", juce::AudioChannelSet::stereo(), true)),
    apvts_(*this, nullptr, "MP", makeLayout()) {
  soundingNotes_.reset(kSoundingNotes);  // once: held notes stay across a prepareToPlay
  extremesDue_.reserve(16);  // a manual each, at most
  // The split keyboard's input, before any saved mapping names it (#358).
  split_.attach(registerMidiDevice(SplitKeyboardHost::kInputName),
                [this](const std::function<void(MidiMap&)>& edit) {
                  editMidiMap([this, &edit](MidiMap& map) {
                    edit(map);
                    keepRouting();
                  });
                  midiMapDirty_.store(true, std::memory_order_release);
                });
  // Before any organ is opened: a streamed set keeps many files open, and the
  // default allowance on macOS is 256.
  static const size_t tails = SampleLibrary::raiseOpenFileLimit();
  (void)tails;
  // A cache written while the organ plays waits for silence.
  samples_.setCacheBusy([this] { return soundingVoices_.load(std::memory_order_relaxed) > 0; });
  samples_.setPlaying([this] { return beingPlayed(); });
  // Memory given back with the organ playing (LoadOrder::keepMostUsed).
  samples_.setBlockCount([this] { return blocksBegun_.load(); });
  samples_.setBeforeFree([this] { voices_.dropWants(); });
  // A bounce of an organ larger than the memory (#1466).
  voices_.setSampleBringer([this](Id id) {
    return samples_.bring(id, [this](std::unordered_set<const SampleBuffer*>& read) { voices_.samplesRead(read); });
  });
  clockKeeper_.log = [](const std::string& line) { juce::Logger::writeToLog(juce::String(line)); };
  blockHints_.log = clockKeeper_.log;
  voices_.setControlReader([this](Id controlId) { return selectionValue(controlId); });
  // The divisionals share the generals' levels: one level for the console.
  player_.setEmptyCancels([this] { return emptyCombinationsClear_.load(); });
  player_.setLevelSource([this] { return stepperLevels_ || simpleMode() ? levelSize_ : 0; });
  setReleaseCutoffDb(releaseCutoffDb_);
  // After masterGain and simpleWavOnly, which keep their places.
  hostParams_ = std::make_unique<HostParameters>(*this);
  if (const char* path = std::getenv("MASTERPIECE_BLOCKLOG"); path != nullptr && *path != 0) {
    blockLogPath_ = path;
    blockLog_.resize(400000);
    voices_.setTracing(true);
  }
  // A plugin's further pairs, one stereo bus each, off by default (#1464).
  pluginBusChannel_.fill(-1);
  if (hostOwnsOutput_) {
    addingPairBuses_ = true;
    for (int k = 1; k < kPluginPairBuses; ++k) addBus(false);
    addingPairBuses_ = false;
  }
  readLoading(settingsBody(), factoryLoading_);
}

bool MasterpieceProcessor::canApplyBusCountChange(bool isInput, bool isAdding, BusProperties& props) {
  if (isInput || !hostOwnsOutput_) return false;
  if (!isAdding) return getBusCount(false) > 1;
  if (getBusCount(false) >= kPluginPairBuses) return false;
  props.busName = TRANS("Pair %1").replace("%1", juce::String(getBusCount(false) + 1));
  props.defaultLayout = juce::AudioChannelSet::stereo();
  props.isActivatedByDefault = false;
  return true;
}

void MasterpieceProcessor::readPluginBuses() {
  if (!hostOwnsOutput_) return;
  const int count = juce::jmin(kPluginPairBuses, getBusCount(false));
  for (int k = 0; k < kPluginPairBuses; ++k) {
    const Bus* bus = k < count ? getBus(false, k) : nullptr;
    pluginBusChannel_[static_cast<size_t>(k)] =
        bus != nullptr && bus->getNumberOfChannels() == 2 ? getChannelIndexInProcessBlockBuffer(false, k, 0) : -1;
  }
}

int MasterpieceProcessor::pluginBusFor(int index, int numCh) const {
  if (!hostOwnsOutput_ || index < 1 || index >= kPluginPairBuses) return -1;
  const int first = pluginBusChannel_[static_cast<size_t>(index)];
  return first >= 2 && first + 1 < numCh ? first : -1;
}

void MasterpieceProcessor::writeBlockLog() {
  if (blockLogPath_.empty() || blockLogCount_ == 0) return;
  std::FILE* f = std::fopen(blockLogPath_.c_str(), "w");
  if (f == nullptr) return;
  std::fprintf(f, "block total_us budget_us pre_us midi_us controls_us wind_us render_us dsp_us "
                  "note_ons note_offs active_before active_after stolen wait_us lag_us worker_wall_us "
                  "worker_cpu_us worker_stolen_us audio_cpu_us jobs faults\n");
  for (size_t i = 0; i < blockLogCount_; ++i) {
    const auto& r = blockLog_[i];
    std::fprintf(f, "%zu %.0f %.0f %.0f %.0f %.0f %.0f %.0f %.0f %d %d %d %d %d %.0f %.0f %.0f %.0f %.0f %.0f %d %d\n",
                 i, r.totalUs, r.budgetUs, r.preUs, r.midiUs, r.controlsUs, r.windUs, r.renderUs, r.dspUs,
                 r.noteOns, r.noteOffs, r.activeBefore, r.activeAfter, r.stolen, r.waitUs, r.lagUs,
                 r.workerWallUs, r.workerCpuUs, r.stolenUs, r.audioCpuUs, r.jobs, r.faults);
  }
  std::fclose(f);
}

static juce::String realtimeState(bool on);

// How many releases streaming at once the rings are sized for (#548). On an
// NVMe disk the reckoning gives the shortest ring, a quarter of a second,
// and thirty notes a second on one stop of four ranks, 899 releases
// streaming at once, played with no shortfall at that length on a two-core
// computer. On a hard disk it gives the longest.
static constexpr int kStreamsToFeed = 256;

// The ring a streamed voice can have, at most `wanted`, from the memory the
// ceiling and the system leave once the samples are in: the shortest ring is
// part of the load's own reckoning, and anything longer comes out of what is
// still free.
double MasterpieceProcessor::ringThatFits(double wanted) const {
  if (wanted <= kShortestRingSeconds) return wanted;
  const int voices = std::max(1, voicePool());
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  const double bytesPerSecond = static_cast<double>(voices) * rate * 2.0 * sizeof(float);
  int64_t room = memoryLimitBytes() - samples_.mostInMemory() -
                 voicePoolBytes(voicePool(), kShortestRingSeconds);
  if (const int64_t free = roomForPool(); free >= 0) room = std::min(room, free);
  if (room <= 0) return kShortestRingSeconds;
  return std::clamp(kShortestRingSeconds + static_cast<double>(room) / bytesPerSecond,
                    kShortestRingSeconds, wanted);
}

void MasterpieceProcessor::sizeStreamRings() {
  if (releaseBufferSeconds_ > 0.0) {
    const double ring = ringThatFits(releaseBufferSeconds_);
    voices_.setStreamSeconds(ring);
    if (ring < releaseBufferSeconds_)
      juce::Logger::writeToLog("streaming: rings of " + juce::String(ring, 2) +
                               " s, shorter than the release buffer chosen: the memory left allows no more");
    tailReadCost_ = {};
    if (samples_.streamedCount() > 0)
      juce::Logger::writeToLog("streaming: rings of " + juce::String(releaseBufferSeconds_, 2) +
                               " s, the release buffer chosen for this organ");
    return;
  }
  const auto tails = samples_.streamedTails();
  if (tails.empty()) {
    // Nothing streamed, and the pool still has rings while releases may
    // stream: the length kept from before has to fit what the load left. The
    // load counted the shortest; Giubiasco on an iPad (#650) got 2 s rings
    // for 1536 voices, 1125 MB past its limit, and iPadOS ended it.
    voices_.setStreamSeconds(ringThatFits(voices_.streamSeconds()));
    return;
  }
  const double t0 = juce::Time::getMillisecondCounterHiRes();
  tailReadCost_ = measureTailReads(tails);
  const double took = juce::Time::getMillisecondCounterHiRes() - t0;
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  // Nothing long enough to time is little to stream: the shortest ring
  // serves it. The longest was given before, 2 s a voice, to the sets with
  // the least to read.
  const double wanted = tailReadCost_.files > 0 ? ringSecondsFor(tailReadCost_, rate, kStreamsToFeed)
                                                : kShortestRingSeconds;
  const double ring = ringThatFits(wanted);
  voices_.setStreamSeconds(ring);
  if (ring < wanted)
    juce::Logger::writeToLog("streaming: rings of " + juce::String(ring, 2) + " s, where the disk asks " +
                             juce::String(wanted, 2) + " s: the memory left allows no more");
  if (tailReadCost_.files <= 0) {
    juce::Logger::writeToLog("streaming: no release long enough to time; rings of " +
                             juce::String(ring, 2) + " s");
    return;
  }
  const double perSecond =
      tailReadCost_.framesPerMs > 0.0 ? rate / tailReadCost_.framesPerMs : 0.0;
  juce::Logger::writeToLog(
      "streaming: reads of " + juce::String(tailReadCost_.files) + " release files, " +
      juce::String(tailReadCost_.latencyMs, 2) + " ms each plus " + juce::String(perSecond, 1) +
      " ms a second of sound, the first " + juce::String(tailReadCost_.openMs, 1) +
      " ms; rings of " + juce::String(ring, 2) + " s (measured in " + juce::String(took, 0) +
      " ms)");
}

// The voice pool and the threads that render it, at the pool size chosen.
// prepareToPlay builds it, and a larger polyphony builds it again with the
// organ loaded: the samples stay, only the voices are new.
void MasterpieceProcessor::buildVoicePool(int blockFrames) {
  // Voice pool is allocated once, here: render() must never allocate.
  voices_.setSimd(fasterEngine_.load());
  // The pool the player chose, with a ring per voice only when releases can
  // stream.
  // What is loaded may stream though the choice for the next load says
  // otherwise: either way, rings.
  const bool rings = samples_.streamReleases() || samples_.streamedCount() > 0;
  voices_.setStreamRings(rings);
  // Windows to read samples held compressed, when the organ loaded has any.
  const bool coded = samples_.codedCount() > 0;
  voices_.setCodedWindows(coded);
  // Release tails rendered for several blocks at one visit, ahead of the
  // blocks that strike a chord (TailsAhead.h).
  voices_.setTailStretches(featureOn("tails-ahead", true));
  // As many voices as the system can give: a pool past what is free would
  // have the system end the program as it is made.
  graph_.maxVoices = voicesThatFit(voicePool(), rings, coded);
  // At the samples' rate while the path is on: half the frames of a block,
  // and one more for the frame an odd block carries over.
  voices_.prepare(engineRate_ > 0.0 ? engineRate_ : sampleRate_, graph_.maxVoices,
                  juce::jmax(2, getTotalNumOutputChannels()),
                  nativeActive_ ? (juce::jmax(1, blockFrames) + 1) / 2 + 1 : juce::jmax(1, blockFrames));
  juce::Logger::writeToLog("voices: " + juce::String(graph_.maxVoices) + ", " +
                           juce::String(voicePoolBytes(graph_.maxVoices, voices_.streamSeconds()) / (1024 * 1024)) +
                           " MB" + (samples_.streamReleases() ? " with release streaming" : ""));
  // Which path renders, for any report about the sound: the new engine is
  // the first thing to rule in or out.
  juce::Logger::writeToLog(juce::String("audio engine: ") +
                           (voices_.simd() == simd::Isa::None
                                ? "per-frame"
                                : juce::String("faster (") + simd::isaName(voices_.simd()) + ")"));

  startRenderThreads(blockFrames);
}

int MasterpieceProcessor::usableProcessors() { return usableCores(); }

int MasterpieceProcessor::autoRenderThreads(int cores, bool everyProcessor) {
  // Every logical processor, when the player asks for it: the audio thread
  // and a worker on each of the others, with no ceiling.
  if (everyProcessor) return std::max(1, cores);
  // Otherwise cores - 1, leaving one for the rest of the system.
  int threads = cores > 2 ? cores - 1 : 1;
  // But not every core of a big machine: a block is shared out only above
  // minVoicesPerThread voices per thread, so 23 threads on a 24-thread Mac
  // Pro (#120) wait for over 700 voices before helping, and every worker
  // woken is one more the audio thread waits on. Eight carry any console.
  return std::min(threads, 8);
}

// How the voices are shared among the render threads, from MP_PARALLEL:
// comma-separated chunks=N (0: fixed shares), spin=W/B (microseconds a
// worker and the audio thread look before they sleep), atomic=1, early=1,
// prewake=N (microseconds). Unset: the engine's defaults.
static VoiceEngine::ParallelTuning parallelTuningFromEnv() {
  VoiceEngine::ParallelTuning t;
  const char* env = std::getenv("MP_PARALLEL");
  if (env == nullptr) return t;
  for (const auto& item : juce::StringArray::fromTokens(juce::String(env), ",", "")) {
    const juce::String key = item.upToFirstOccurrenceOf("=", false, false).trim();
    const juce::String value = item.fromFirstOccurrenceOf("=", false, false).trim();
    if (key == "chunks") {
      t.dynamic = value.getIntValue() > 0;
      if (t.dynamic) t.chunk = value.getIntValue();
    } else if (key == "spin") {
      t.workerSpinUs = value.upToFirstOccurrenceOf("/", false, false).getIntValue();
      t.barrierSpinUs = value.contains("/") ? value.fromFirstOccurrenceOf("/", false, false).getIntValue()
                                            : t.workerSpinUs;
    } else if (key == "atomic") {
      t.atomicWait = value.getIntValue() != 0;
    } else if (key == "early") {
      t.earlyWake = value.getIntValue() != 0;
    } else if (key == "prewake") {
      t.prewakeUs = value.getIntValue();
    }
  }
  return t;
}

void MasterpieceProcessor::startRenderThreads(int blockFrames) {
  // Worker pool (ADR-012). The audio thread renders a share itself, so the
  // total doing voice work is the count. Threads are started here, never in
  // the callback.
  // The player's number first (#1483), then the engine's own, then the
  // automatic count.
  int threads = renderThreadsChosen_.load();
  if (threads <= 0) threads = graph_.parallel.renderThreads;
  if (threads <= 0) threads = autoRenderThreads(usableCores(), everyProcessor_.load());
  static const VoiceEngine::ParallelTuning fromEnv = parallelTuningFromEnv();
  VoiceEngine::ParallelTuning tuning = fromEnv;
  if (std::getenv("MP_PARALLEL") == nullptr) {
    if (quickSleep_.load()) {
      tuning.workerSpinUs = 0;
      tuning.barrierSpinUs = 0;
      tuning.atomicWait = true;
    }
    const int sharing = renderSharing_.load();
    tuning.dynamic = sharing != 1;
    tuning.chunk = sharing == 2 ? 32 : 16;
    tuning.prefetch = prefetchVoices_.load();
  }
  voices_.setParallelTuning(tuning);
  // A few stops take a few percent of a block: the audio thread plays them
  // alone, and no other thread can make that block late.
  voices_.setShareFrom(0.15);
  voices_.setRenderThreads(threads, graph_.parallel.minVoicesPerThread);
  if (std::getenv("MP_PARALLEL") != nullptr || quickSleep_.load() || renderSharing_.load() != 0 ||
      prefetchVoices_.load() != 0)
    juce::Logger::writeToLog(juce::String("render sharing: ") +
                             (tuning.dynamic ? "chunks of " + juce::String(tuning.chunk) : juce::String("fixed shares")) +
                             ", spin " + juce::String(tuning.workerSpinUs) + "/" + juce::String(tuning.barrierSpinUs) +
                             " us, " + (tuning.atomicWait ? "atomic wait" : "lock wait") +
                             (tuning.earlyWake ? ", alerted early" : "") +
                             (tuning.prewakeUs > 0 ? ", up " + juce::String(tuning.prewakeUs) + " us ahead" : "") +
                             (tuning.prefetch > 0 ? ", prefetch " + juce::String(tuning.prefetch) + " voices" : ""));
  juce::Logger::writeToLog("render threads: " + juce::String(voices_.renderThreads()) + " of " +
                           juce::String(usableCores()) + " logical processors" +
                           (renderThreadsChosen_.load() > 0 ? juce::String(", the number chosen")
                            : everyProcessor_.load()        ? juce::String(", every processor chosen")
                                                            : juce::String()) +
                           (bindThreads_.load() ? ", each worker bound to a processor of its own" : ""));
  // New workers, and the length of a block may be new: each sets itself
  // again, and the audio thread with them.
  blockSeconds_.store(juce::jmax(1, blockFrames) / sampleRate_);
  realtimeGeneration_.fetch_add(1);
  blockHints_.setBlockTime(blockSeconds_.load());
  blockHints_.forgetThreads();
  // Always: a render thread keeps its full speed whatever the choices.
  voices_.setWorkerHook([this] { realtimeHere(); });
  if (realtimeThreads_.load()) juce::Logger::writeToLog("real-time render threads: " + realtimeState(true));
  applyFullClock();
}

void MasterpieceProcessor::applyFullClock() {
  const bool on = fullClock_.load() && featureOn("full-clock", true);
  clockKeeper_.setOn(on);
  blockHints_.setOn(on);
}

// For the log: how the switch works here, or that the system will not let it.
static juce::String realtimeState(bool on) {
  if (!on) return "off";
  const juce::String how = realtime::method();
  return how.isEmpty() ? juce::String("on, but this system gives the user no real-time rights (the manual's "
                                      "Real-time render threads says how to get them)")
                       : "on (" + how + ")";
}

juce::String MasterpieceProcessor::audioThreadState() const {
  switch (static_cast<realtime::AudioThread>(audioThread_.load(std::memory_order_relaxed))) {
    case realtime::AudioThread::Ordinary: return "ordinary";
    case realtime::AudioThread::FullSpeed: return "ordinary at full speed";
    case realtime::AudioThread::Raised: return "real-time";
    case realtime::AudioThread::Already: return "real-time from the driver";
    case realtime::AudioThread::Refused: return "refused real-time";
    case realtime::AudioThread::Unknown: break;
  }
  return "not known";
}

juce::String MasterpieceProcessor::realtimeMethod() { return realtime::method(); }
juce::String MasterpieceProcessor::realtimeRefusal() { return juce::String(realtime::refusal()); }

// Render workers real-time now, and of those in an audio workgroup: up when
// one is, down when it stops or its thread ends.
static std::atomic<int> realtimeWorkersNow{0};
static std::atomic<int> workgroupWorkersNow{0};
static std::atomic<int> boundWorkersNow{0};
static std::atomic<int> fullSpeedWorkersNow{0};

int MasterpieceProcessor::realtimeWorkers() { return realtimeWorkersNow.load(); }
int MasterpieceProcessor::workgroupWorkers() { return workgroupWorkersNow.load(); }
int MasterpieceProcessor::boundWorkers() { return boundWorkersNow.load(); }
int MasterpieceProcessor::fullSpeedWorkers() { return fullSpeedWorkersNow.load(); }

void MasterpieceProcessor::realtimeHere() {
  blockHints_.threadHere();
  // The thread's own: the workgroup token is left on the thread that joined,
  // and everything is undone when the thread ends.
  struct State {
    juce::WorkgroupToken token;
    bool inGroup = false;
    bool realtime = false;
    bool bound = false;
    bool fullSpeed = false;
    void unbind() {
      if (bound) {
        realtime::unbind();
        boundWorkersNow.fetch_sub(1);
      }
      bound = false;
    }
    void leaveGroup() {
      token.reset();
      if (inGroup) workgroupWorkersNow.fetch_sub(1);
      inGroup = false;
    }
    void normal() {
      leaveGroup();
      if (realtime) {
        realtime::makeNormal();
        realtimeWorkersNow.fetch_sub(1);
      }
      realtime = false;
    }
    ~State() {
      normal();
      unbind();
      if (fullSpeed) fullSpeedWorkersNow.fetch_sub(1);
    }
  };
  thread_local State here;

  // Never slowed down to save power, real-time or not: the block waits for
  // every render thread.
  if (!here.fullSpeed && realtime::keepFullSpeed()) {
    here.fullSpeed = true;
    fullSpeedWorkersNow.fetch_add(1);
  }

  // Bound or placed by the system (#1483), whatever the priority. The audio
  // thread is never bound, and the first processor in the order is left to
  // it: worker n takes the n-th.
  if (const int worker = VoiceEngine::currentRenderThread(); bindThreads_.load() && worker > 0) {
    const bool was = here.bound;
    here.bound = realtime::bindToSlot(worker);
    if (here.bound != was) boundWorkersNow.fetch_add(here.bound ? 1 : -1);
  } else {
    here.unbind();
  }

  if (!realtimeThreads_.load()) {
    here.normal();
    return;
  }
  here.leaveGroup();
  const bool was = here.realtime;
  here.realtime = realtime::makeRealtime(blockSeconds_.load());
  if (here.realtime != was) realtimeWorkersNow.fetch_add(here.realtime ? 1 : -1);
  if (!here.realtime) return;

  // macOS and iOS: with the audio thread, to its deadline.
  juce::AudioWorkgroup workgroup;
  {
    const std::lock_guard<std::mutex> lock(workgroupMutex_);
    workgroup = workgroup_;
  }
  if (!workgroup) return;
  workgroup.join(here.token);
  if (here.token) {
    workgroupWorkersNow.fetch_add(1);
    here.inGroup = true;
  }
}

void MasterpieceProcessor::setRealtimeThreads(bool on) {
  realtimeThreads_.store(on);
  // Run on every worker, to become real-time or to stop, and on the audio
  // thread at its next block.
  voices_.setWorkerHook([this] { realtimeHere(); });
  realtimeGeneration_.fetch_add(1);
  juce::Logger::writeToLog("real-time render threads: " + realtimeState(on));
  writeGlobalFile();
}

bool MasterpieceProcessor::realtimeThreadsSupported() { return realtime::supported(); }

bool MasterpieceProcessor::bindThreadsSupported() { return realtime::bindingSupported(); }

void MasterpieceProcessor::setBindThreads(bool on) {
  on = on && bindThreadsSupported();
  bindThreads_.store(on);
  // Run on every worker, to be bound or let go.
  voices_.setWorkerHook([this] { realtimeHere(); });
  juce::Logger::writeToLog(juce::String("render threads: ") +
                           (on ? "each worker bound to a processor of its own" : "placed by the system"));
  writeGlobalFile();
}

void MasterpieceProcessor::setQuickSleep(bool on) {
  if (quickSleep_.load() == on) return;
  quickSleep_.store(on);
  {
    const AudioLock lock(*this);
    startRenderThreads(maxBlock_);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::setFullClock(bool on) {
  if (fullClock_.exchange(on) == on) return;
  applyFullClock();
  writeGlobalFile();
}

void MasterpieceProcessor::setRenderSharing(int sharing) {
  sharing = std::clamp(sharing, 0, 2);
  if (renderSharing_.exchange(sharing) == sharing) return;
  {
    const AudioLock lock(*this);
    startRenderThreads(maxBlock_);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::setPrefetchVoices(int ahead) {
  ahead = std::clamp(ahead, 0, 16);
  if (prefetchVoices_.exchange(ahead) == ahead) return;
  {
    const AudioLock lock(*this);
    startRenderThreads(maxBlock_);
  }
  writeGlobalFile();
}

juce::String MasterpieceProcessor::lastPerformanceCheck() const { return lastPerformanceCheck_; }
void MasterpieceProcessor::setLastPerformanceCheck(const juce::String& text) { lastPerformanceCheck_ = text; }

int MasterpieceProcessor::automaticRenderThreads() const {
  return autoRenderThreads(usableCores(), everyProcessor_.load());
}

void MasterpieceProcessor::setRenderThreadsChosen(int threads) {
  threads = std::clamp(threads, 0, kMaxRenderThreads);
  if (renderThreadsChosen_.exchange(threads) == threads) return;
  {
    const AudioLock lock(*this);
    startRenderThreads(maxBlock_);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::setBenchThroughCard(bool on) {
  if (benchThroughCard_.exchange(on) == on) return;
  writeGlobalFile();
}

void MasterpieceProcessor::setEveryProcessor(bool on) {
  if (everyProcessor_.load() == on) return;
  everyProcessor_.store(on);
  // The workers start again under the audio lock, between two blocks; the
  // voice pool and what sounds stay as they are.
  {
    const AudioLock lock(*this);
    startRenderThreads(maxBlock_);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::audioWorkgroupContextChanged(const juce::AudioWorkgroup& workgroup) {
  {
    const std::lock_guard<std::mutex> lock(workgroupMutex_);
    workgroup_ = workgroup;
  }
  juce::Logger::writeToLog(
      workgroup ? "audio workgroup: the device has one, for up to " +
                      juce::String(static_cast<int>(workgroup.getMaxParallelThreadCount())) +
                      " threads"
                : juce::String("audio workgroup: the device has none"));
  if (realtimeThreads_.load()) voices_.setWorkerHook([this] { realtimeHere(); });
}

void MasterpieceProcessor::prepareToPlay(double sampleRate, int samplesPerBlock) {
  const std::lock_guard<std::mutex> lock(prepareMutex_);
  if (loadHoldsEngine_ > 0) {
    pendingRate_ = sampleRate;
    pendingBlock_ = samplesPerBlock;
    preparePending_ = true;
    return;
  }
  prepareEngine(sampleRate, samplesPerBlock);
}

void MasterpieceProcessor::takePendingPrepare() {
  if (!preparePending_) return;
  preparePending_ = false;
  sampleRate_ = pendingRate_ > 0.0 ? pendingRate_ : 48000.0;
  maxBlock_ = juce::jmax(1, pendingBlock_);
}

MasterpieceProcessor::LoadHoldsEngine::LoadHoldsEngine(MasterpieceProcessor& p) : proc(p) {
  const std::lock_guard<std::mutex> lock(proc.prepareMutex_);
  ++proc.loadHoldsEngine_;
}

MasterpieceProcessor::LoadHoldsEngine::~LoadHoldsEngine() {
  const std::lock_guard<std::mutex> lock(proc.prepareMutex_);
  // A device change after the load's own prepare: the engine still
  // suspended, it is rebuilt for the new device here.
  if (--proc.loadHoldsEngine_ > 0 || !proc.preparePending_) return;
  proc.takePendingPrepare();
  try {
    proc.prepareEngine(proc.sampleRate_, proc.maxBlock_);
  } catch (...) {
    juce::Logger::writeToLog("audio: the engine could not be prepared for the new device");
  }
}

void MasterpieceProcessor::prepareEngine(double sampleRate, int samplesPerBlock) {
  sampleRate_ = sampleRate > 0.0 ? sampleRate : 48000.0;
  lampRate_.store(sampleRate_, std::memory_order_relaxed);
  maxBlock_ = juce::jmax(1, samplesPerBlock);
  // A plugin hears only its host: the mappings learned on a console in the
  // program answer the host's messages, which name no device (#1600).
  midiMap_.setHostOnly(wrapperType != wrapperType_Undefined && wrapperType != wrapperType_Standalone);
  nativeRate_ = featureOn("native-rate", nativeRate_);
  decideNativeRate();
  pairScratch_.setSize(2, maxBlock_, false, true, false);
  touchBuffer(pairScratch_);
  // The mix buses' scratch at the prepared block size and the widest output,
  // so its first use is no allocation; a larger block still grows it.
  mixScratch_.setSize(juce::jmax(2, getTotalNumOutputChannels()), maxBlock_, false, true, false);
  touchBuffer(mixScratch_);
  sizeSendTaps();
  recordScratch_.setSize(2, maxBlock_, false, true, false);
  touchBuffer(recordScratch_);
  bothSides_.setSize(getTotalNumOutputChannels() == 1 ? 2 : 0, maxBlock_, false, true, false);
#if MP_ENABLE_DSP
  // One filter per enclosure and one LFO per tremulant, built here so the
  // audio thread never allocates. getTotalNumOutputChannels() is the widest
  // block we will be handed.
  const juce::dsp::ProcessSpec spec{
      sampleRate_, static_cast<juce::uint32>(juce::jmax(1, samplesPerBlock)),
      static_cast<juce::uint32>(juce::jmax(2, getTotalNumOutputChannels()))};

  busEnclosures_.clear();
  enclosureFilters_.clear();
  enclosureBusIndex_.clear();
  pipeStackBus_.clear();
  clearPipeStarts();
  // Stable bus order: enclosure ids ascending, so a reload of the same organ
  // produces the same layout and a saved registration still lines up.
  std::vector<Id> boxes;
  for (const auto& [id, e] : model_.enclosures) {
    (void)e;
    boxes.push_back(id);
  }
  std::sort(boxes.begin(), boxes.end());
  for (const Id id : boxes) {
    enclosureBusIndex_[id] = static_cast<int>(busEnclosures_.size());
    busEnclosures_.push_back({id});
  }
  // Then each set of boxes some pipes stand in together, in a stable order.
  std::map<std::vector<Id>, int> stacks;
  for (const auto& [pipeId, extra] : model_.pipeExtraEnclosures) {
    const auto first = model_.pipeEnclosure.find(pipeId);
    if (first == model_.pipeEnclosure.end() || model_.enclosures.count(first->second) == 0) continue;
    std::vector<Id> set{first->second};
    for (const Id id : extra)
      if (model_.enclosures.count(id) != 0) set.push_back(id);
    if (set.size() > 1) stacks.emplace(std::move(set), 0);
  }
  for (auto& [set, index] : stacks) {
    index = static_cast<int>(busEnclosures_.size());
    busEnclosures_.push_back(set);
  }
  for (const auto& [pipeId, extra] : model_.pipeExtraEnclosures) {
    const auto first = model_.pipeEnclosure.find(pipeId);
    if (first == model_.pipeEnclosure.end()) continue;
    std::vector<Id> set{first->second};
    for (const Id id : extra)
      if (model_.enclosures.count(id) != 0) set.push_back(id);
    if (const auto it = stacks.find(set); it != stacks.end()) pipeStackBus_[pipeId] = it->second;
  }
  enclosureFilters_.resize(busEnclosures_.size());
  enclosureLevels_.assign(busEnclosures_.size(), 1.0f);
  for (size_t bus = 0; bus < busEnclosures_.size(); ++bus) {
    auto& perBox = enclosureFilters_[bus];
    perBox.resize(busEnclosures_[bus].size());
    for (size_t m = 0; m < perBox.size(); ++m) {
      perBox[m].resize(static_cast<size_t>(kEnclosureFilterSlots));
      for (auto& f : perBox[m]) {
        f.prepare(spec);
        // Start where the shoe actually is, so loading an organ with the
        // swell open does not ramp audibly through the first block.
        f.snapTo(net().shutterFor(model_.enclosures.at(busEnclosures_[bus][m])));
      }
    }
  }
  // Everything no box encloses goes to one extra bus that no filter touches.
  unenclosedBus_ = static_cast<int>(busEnclosures_.size());

  busScratch_.setSize(juce::jmax(2, getTotalNumOutputChannels()),
                      juce::jmax(1, samplesPerBlock), false, true, false);
  touchBuffer(busScratch_);
  busScratchAll_.setSize(juce::jmax(2, getTotalNumOutputChannels()) * (unenclosedBus_ + 1),
                         juce::jmax(1, samplesPerBlock), false, true, false);
  touchBuffer(busScratchAll_);
  busOuts_.assign(static_cast<size_t>(unenclosedBus_ + 1 + RankEq::kMaxGroups), nullptr);
  voices_.setBusCount(unenclosedBus_ + 1 + RankEq::kMaxGroups);
  eqScratch_.setSize(juce::jmax(2, getTotalNumOutputChannels()) * RankEq::kMaxGroups,
                     juce::jmax(1, samplesPerBlock), false, true, false);
  touchBuffer(eqScratch_);
  configureRankEq();

  tremulantLfos_.clear();
  tremOrder_.clear();
  tremIndexOf_.clear();
  for (const auto& [id, t] : model_.tremulants) {
    (void)t;
    auto& lfo = tremulantLfos_[id];
    lfo.reset(sampleRate_);
    if (const auto own = tremulantRates_.find(id); own != tremulantRates_.end()) lfo.setPlayerRate(own->second);
    tremOrder_.push_back(id);
  }
  std::sort(tremOrder_.begin(), tremOrder_.end());
  for (size_t i = 0; i < tremOrder_.size(); ++i)
    tremIndexOf_[tremOrder_[i]] = static_cast<int>(i);
  for (TremWaveSlot& slot : tremWaveSlots_) {
    const auto ti = tremIndexOf_.find(slot.tremulantId);
    slot.tremIndex = ti != tremIndexOf_.end() ? ti->second : -1;
  }
  tremMods_.assign(tremOrder_.size() + tremWaveSlots_.size(), VoiceEngine::TremMod{});
  tremEnds_.assign(tremOrder_.size(), TremEnds{});

  wind_.setBellowsBoard(graph_.engineSwitch.enableBellowsBoard);
  wind_.reset(model_);
  // With the valves where the organ has them, as the load settled it: a reset
  // alone settles with every valve open, which filled the chests of an organ
  // whose blower is off (#1028).
  for (size_t i = 0; i < wind_.controlValves().size(); ++i)
    wind_.setControlValve(i, net().readingOf(wind_.controlValves()[i].controlId));
  wind_.settleWith(engagedSwitches_);
  convolver_.prepare(spec);
  voicingEq_.configure(voicingEqSettings_, sampleRate);
  voicingEq_.reset();
#else
  (void)samplesPerBlock;
#endif
  resolveTuning();

  // The producer's output trim, resolved once here rather than per block.
  // Clamped because this multiplies everything the organ makes and a corrupt
  // field should not be able to deafen anyone: +/-24 dB is far wider than any
  // real set declares (we have seen -4 to +2) and still finite.
  refreshMixerBuses();

  // Room for every pair's voices in one job, and for each pair's own result:
  // for at least eight pairs, so pairs added while the organ plays need no
  // new room. More than that go a job per pair.
  {
    const int pairs = juce::jlimit(8, RankEq::kMaxPairs, static_cast<int>(mixBusOrder_.size()));
    const int perPair = unenclosedBus_ + 1 + RankEq::kMaxGroups;
    pairsPrepared_ = pairs;
    {
      voices_.setBusCount(pairs * perPair);
      pairPlanes_.setSize(2 * pairs * perPair, juce::jmax(1, samplesPerBlock), false, true, false);
      touchBuffer(pairPlanes_);
      pairBusOuts_.assign(static_cast<size_t>(pairs * perPair), nullptr);
      // The voices' planes at the samples' rate, a slot each, and the memory
      // of the raise to the device's rate for every pair's slots.
      voiceSlotsPerPair_ = perPair + 1;
      // New planes: what they hold is not known until a block cleared them.
      busDirty_.assign(static_cast<size_t>(pairs * voiceSlotsPerPair_), uint8_t{1});
      busQuiet_.assign(static_cast<size_t>(pairs * voiceSlotsPerPair_), 0);
      pairIdle_.assign(static_cast<size_t>(pairs), uint8_t{0});
      skipNow_ = false;
      halfChannels_ = juce::jmax(2, getTotalNumOutputChannels());
      if (nativeActive_) {
        const int engineBlock = (maxBlock_ + 1) / 2 + 1;
        halfPlanes_.setSize(juce::jmax(2 * pairs * perPair, perPair * halfChannels_), engineBlock, false, true, false);
        touchBuffer(halfPlanes_);
        halfBusOuts_.assign(static_cast<size_t>(pairs * perPair), nullptr);
        halfBand_.prepare(pairs * voiceSlotsPerPair_ * halfChannels_, engineBlock);
      } else {
        halfPlanes_.setSize(1, 1);
        halfBusOuts_.clear();
        halfBand_.prepare(0, 1);
      }
      nativePending_ = 0;
      pairOut_.resize(static_cast<size_t>(pairs));
      for (auto& b : pairOut_) {
        b.setSize(2, juce::jmax(1, samplesPerBlock), false, true, false);
        touchBuffer(b);
      }
    }
  }

  organTrimGain_ =
      applyOrganTrim_
          ? static_cast<float>(juce::Decibels::decibelsToGain(
                juce::jlimit(-24.0, 24.0, model_.audioOutputTrimDb)))
          : 1.0f;

  // Index the noise ranks by their trigger switch. Doing this once here keeps
  // a switch flip O(number of noises on that switch) instead of O(all ranks).
  noiseRanksBySwitch_.clear();
  for (const auto& [rankId, rank] : model_.ranks) {
    if (!rank.isNoise || rank.noiseTriggerSwitchId == 0) continue;
    noiseRanksBySwitch_[rank.noiseTriggerSwitchId].push_back(rankId);
  }
  buildActionNoises();

  buildPipeStarts();
  buildVoicePool(samplesPerBlock);
  // Worst case one pipe per rank sounding on a single key.
  resolveScratch_.reserve(model_.ranks.empty() ? 64 : model_.ranks.size());
  // A block's MIDI, and the place of each message in it: the first block
  // after a load can find the whole queue waiting.
  midiScratch_.reserve(kMidiQueueSize + 1024);
  midiOffsets_.reserve(kMidiQueueSize + 1024);
  midiStale_.store(midiWrite_.load(std::memory_order_acquire), std::memory_order_release);
  // The key-flow walk runs on every note-on and must not allocate: one press
  // on a fully coupled console reaches every division at several pitches.
  keyFlow_.reserve(64);
  // std::max, not juce::jmax: on 64-bit macOS size_t is `unsigned long`,
  // and juce_dsp's jmax overload for SIMDRegister then instantiates
  // SIMDNativeOps<unsigned long>, which the SSE header does not define.
  expandScratch_.reserve(std::max<size_t>(16, model_.divisions.size() * 4));
  metronome_.prepare(sampleRate_);
  limiter_.prepare(sampleRate_);
  compressor_.prepare(sampleRate_);

  // Meter fall: 0.3 s to decay by 1/e. Computed here so the audio thread
  // never calls a transcendental function for the sake of a lamp.
  meterFall_ = sampleRate_ > 0.0
                   ? std::exp(-static_cast<float>(samplesPerBlock) /
                              static_cast<float>(sampleRate_ * 0.3))
                   : 0.5f;
  recorder_.prepare(sampleRate_);
  scorePlayer_.prepare(sampleRate_);
  archive_.prepare(sampleRate_);
  // A block of a take, and Panic's 2048 releases, without allocating on the
  // audio thread.
  recordedPlayback_.reserve(4096);
  panicNotes_.reserve(16 * 128);
  outgoing_.ensureSize(1024);
  lampOut_.ensureSize(512);
  sustainedKeys_.reserve(256);
  mp::touchReserved(resolveScratch_);
  mp::touchReserved(midiScratch_);
  mp::touchReserved(midiOffsets_);
  mp::touchReserved(expandScratch_);
  mp::touchReserved(recordedPlayback_);
  mp::touchReserved(panicNotes_);
  mp::touchReserved(sustainedKeys_);
}

void MasterpieceProcessor::releaseResources() {
  // A load rebuilds the engine and lets every key go itself.
  const std::lock_guard<std::mutex> lock(prepareMutex_);
  if (loadHoldsEngine_ > 0) return;
  const AudioLock audio(*this);
  voices_.quiesce();
  soundingNotes_.clear();
  takenNotes_.reset();
  takenControllers_.reset();
  releaseAllCoupledInputs();
  releaseAllDirectInputs();
  releaseKeySwitches();
  forgetHeldKeys();
  // In event mode the network lets the keys go too: a key still down there
  // took the next press of it for one already held, and nothing sounded.
  if (eventMode()) {
    eventKeys_.clear();
    eventKeyOrigin_.clear();
    keyMoves_ = true;
    net().releaseAllKeys();
    keyMoves_ = false;
    heldOrphans_.clear();
    eventSounding_.clear();
    drainNetworkMoves();
  }
}

void MasterpieceProcessor::maybeLoadTick(juce::AudioBuffer<float>& buffer) {
  if (!loadTicks_.load(std::memory_order_acquire)) {
    loadTickLeft_ = 0;
    return;
  }

  // Which percent the load has reached, when that question has an answer.
  // Only the sample phase counts items; earlier phases have no bar to tap
  // along with, and Done is the 100% tap.
  const auto phase = loadProgress_.phase.load(std::memory_order_acquire);
  int pct = -1;
  if (phase == LoadProgress::Phase::Done) {
    pct = 100;
  } else if (phase == LoadProgress::Phase::LoadingSamples ||
             phase == LoadProgress::Phase::ReadingCache) {
    const double f = loadProgress_.fraction();
    if (f >= 0.0) pct = static_cast<int>(f * 100.0);
  } else if (phase == LoadProgress::Phase::Idle) {
    loadTickNext_.store(10, std::memory_order_release);
  }

  const int next = loadTickNext_.load(std::memory_order_acquire);
  const double rate0 = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  const int numCh0 = buffer.getNumChannels();
  const int numFrames0 = buffer.getNumSamples();
  if (numFrames0 > 0) {
    loadTickCooldown_ -= static_cast<double>(numFrames0) / rate0;
    if (loadTickCooldown_ < 0.0) loadTickCooldown_ = 0.0;
  }
  if (pct >= next && next <= 100) {
    // At most one tap per block, and no faster than one every couple of
    // seconds: a cached load jumps several thresholds in one block and must
    // announce itself once rather than stuttering. Skipped thresholds are
    // still consumed, so they never fire late.
    if (loadTickCooldown_ <= 0.0 && numCh0 > 0) {
      loadTickLeft_ = static_cast<int>(rate0 * 0.03);
      loadTickPhase_ = 0.0;
      loadTickAmp_ = 0.2;
      loadTickCooldown_ = 2.0;
    }
    loadTickNext_.store(next + 10, std::memory_order_release);
  }

  if (loadTickLeft_ <= 0) return;
  if (numCh0 <= 0 || numFrames0 <= 0) return;
  const int n = std::min(loadTickLeft_, numFrames0);
  const double step = 2.0 * 3.141592653589793 * 1760.0 / rate0;
  // Exponential to near-silence across the tap: swift, with no click where it ends.
  const double decay = std::pow(0.001, 1.0 / (rate0 * 0.03));
  for (int i = 0; i < n; ++i) {
    const float s = static_cast<float>(loadTickAmp_ * std::sin(loadTickPhase_));
    for (int ch = 0; ch < numCh0; ++ch)
      buffer.addSample(ch, i, s);
    loadTickPhase_ += step;
    loadTickAmp_ *= decay;
  }
  loadTickLeft_ -= n;
}

void MasterpieceProcessor::refreshMixerBuses() {
  if (mixerReading_) return;
  mixBusOrder_.clear();
  mixBusIndexOf_.clear();
  for (const auto& b : mixer_.buses) {
    if (b.id.value == 0) continue;
    if (mixBusIndexOf_.count(b.id.value) != 0) continue;
    mixBusIndexOf_[b.id.value] = static_cast<int>(mixBusOrder_.size());
    mixBusOrder_.push_back(b.id);
  }
  // A config with no buses still has to render somewhere. One bus is what the
  // engine did before there was a mixer at all, so that is the fallback.
  if (mixBusOrder_.empty()) {
    mixBusOrder_.push_back(BusId{1});
    mixBusIndexOf_[1] = 0;
  }
  busOutputs_.assign(mixBusOrder_.size(), BusOutput{});
  liveLevels_.setPairsThere(static_cast<int>(mixBusOrder_.size()));
  groupsHere_ = mixer_.groups;
  for (auto& g : groupsHere_)
    g.members.erase(std::remove_if(g.members.begin(), g.members.end(),
                                   [this](BusId m) { return mixBusIndexOf_.count(m.value) == 0; }),
                    g.members.end());
  // The rank EQ's filter memory for the outputs there are (#1396).
  rankEq_.setPairs(static_cast<int>(mixBusOrder_.size()));
  placeRanksInGroups();
  const auto valid = [](int ch) { return ch >= 0 && ch < kMaxOutputChannels; };
  for (size_t i = 0; i < mixBusOrder_.size(); ++i)
    if (const MixerBus* b = mixer_.bus(mixBusOrder_[i]); b != nullptr && !b->deviceChannels.empty()) {
      const auto& ch = b->deviceChannels;
      BusOutput& out = busOutputs_[i];
      out.mono = b->mono;
      // Mono: every channel named is one place for the pair. Stereo: two at
      // a time, and a lone channel at the end takes both sides.
      const size_t step = b->mono ? 1 : 2;
      for (size_t c = 0; c < ch.size(); c += step) {
        const int left = ch[c];
        const int right = !b->mono && c + 1 < ch.size() ? ch[c + 1] : left;
        if (!valid(left) || !valid(right)) continue;
        if (out.left < 0) {
          out.left = left;
          out.right = right;
        } else {
          out.copies.emplace_back(left, right);
        }
      }
    }
  refreshSends();
  refreshBusReverbs();
  refreshBusEq();
  refreshBusFilters();
  refreshRoomCorrections();
  voices_.keepToOutputs(static_cast<int>(mixBusOrder_.size()), [this](Id pipeId) {
    const auto rank = rankOfPipe_.find(pipeId);
    const auto pipe = pipeById_.find(pipeId);
    if (rank == rankOfPipe_.end() || pipe == pipeById_.end()) return 0;
    return mixBusForPipe(rank->second, pipe->second->midiNote);
  });
  if (const int wanted = outputChannelsWanted(); wanted != lastOutputChannelsWanted_) {
    lastOutputChannelsWanted_ = wanted;
    if (onOutputChannelsWanted) onOutputChannelsWanted();
  }
}

// Sends (#1023): who plays into whom, at what gain, and an order that renders
// every output before the outputs it plays into. A send that would close a
// loop (A into B, B into A) is left out. Resolved here, so a block only walks
// the lists; with no sends the order is the buses' own and the lists empty.
void MasterpieceProcessor::refreshSends() {
  const size_t n = mixBusOrder_.size();
  std::vector<std::vector<std::pair<int, float>>> into(n);
  for (size_t i = 0; i < n; ++i)
    if (const MixerBus* b = mixer_.bus(mixBusOrder_[i]))
      for (int target : b->sends) {
        const auto t = mixBusIndexOf_.find(target);
        if (t == mixBusIndexOf_.end() || static_cast<size_t>(t->second) == i) continue;
        const float db = b->sendLevelDb(target);
        const float gain = db <= kSendFloorDb ? 0.0f : juce::Decibels::decibelsToGain(db);
        into[static_cast<size_t>(t->second)].emplace_back(static_cast<int>(i), gain);
      }
  sendsInto_.assign(n, {});
  busSends_.assign(n, 0);
  renderOrder_.clear();
  std::vector<int> state(n, 0);  // 0 not yet seen, 1 being placed, 2 placed
  std::function<void(int)> place = [&](int t) {
    state[static_cast<size_t>(t)] = 1;
    for (const auto& [from, gain] : into[static_cast<size_t>(t)]) {
      if (state[static_cast<size_t>(from)] == 1) continue;  // closes a loop
      if (state[static_cast<size_t>(from)] == 0) place(from);
      sendsInto_[static_cast<size_t>(t)].emplace_back(from, gain);
      busSends_[static_cast<size_t>(from)] = 1;
    }
    state[static_cast<size_t>(t)] = 2;
    renderOrder_.push_back(t);
  };
  for (size_t t = 0; t < n; ++t)
    if (state[t] == 0) place(static_cast<int>(t));
  sizeSendTaps();
}

void MasterpieceProcessor::sizeSendTaps() {
  // The outputs that play into others keep playing into them under another
  // output's solo (#1368).
  liveLevels_.setSendSources(busSends_);
  sendTap_.resize(busSends_.size());
  for (size_t i = 0; i < busSends_.size(); ++i)
    if (busSends_[i] != 0)
    {
      sendTap_[i].setSize(2, maxBlock_, false, true, false);
      touchBuffer(sendTap_[i]);
    } else
      sendTap_[i].setSize(0, 0);
}

std::pair<int, int> MasterpieceProcessor::busOutputFor(int index, int numCh) const {
  if (const int first = pluginBusFor(index, numCh); first >= 0) return {first, first + 1};
  numCh = deviceChannels(numCh);
  if (index >= 0 && index < static_cast<int>(busOutputs_.size())) {
    const auto& own = busOutputs_[static_cast<size_t>(index)];
    if (own.left >= 0 && own.left < numCh && own.right < numCh) return {own.left, own.right};
  }
  return {0, numCh > 1 ? 1 : 0};
}

void MasterpieceProcessor::addBusToOutput(int index, const juce::AudioBuffer<float>& bus,
                                          juce::AudioBuffer<float>& output, int numFrames) {
  const int numCh = output.getNumChannels();
  const int last = bus.getNumChannels() - 1;
  const auto add = [&](int left, int right, bool mono) {
    // Mono: half of each side, so a sound in the middle of the pair keeps
    // its level on the one channel.
    const float g = mono && last > 0 ? 0.5f : 1.0f;
    output.addFrom(left, 0, bus, 0, 0, numFrames, g);
    output.addFrom(right, 0, bus, juce::jmin(1, last), 0, numFrames, g);
  };
  // A plugin bus of its own: the pair as it is, in stereo (#1464).
  if (const int first = pluginBusFor(index, numCh); first >= 0) {
    add(first, first + 1, false);
    return;
  }
  const auto [left, right] = busOutputFor(index, numCh);
  const BusOutput* own = index >= 0 && index < static_cast<int>(busOutputs_.size())
                             ? &busOutputs_[static_cast<size_t>(index)]
                             : nullptr;
  const bool onOwn = own != nullptr && own->left == left && own->right == right && own->left >= 0;
  add(left, right, onOwn && own->mono);
  if (!onOwn) return;
  const int devCh = deviceChannels(numCh);
  for (const auto& [l, r] : own->copies)
    if (l < devCh && r < devCh) add(l, r, own->mono);
}

void MasterpieceProcessor::refreshBusEq() {
  // An output whose EQ was there before keeps its filter, and with it the
  // filter's memory: a change elsewhere in the mixer does not click.
  std::vector<std::unique_ptr<VoicingEq>> before = std::move(busEq_);
  const std::vector<int> beforeIds = std::move(busEqIds_);
  busEq_.clear();
  busEq_.resize(mixBusOrder_.size());
  busEqIds_.assign(mixBusOrder_.size(), 0);
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  for (size_t i = 0; i < mixBusOrder_.size(); ++i) {
    const VoicingEqSettings* e = mixer_.eqFor(mixBusOrder_[i]);
    if (e == nullptr || !busEqHeard(*e)) continue;
    const int id = mixBusOrder_[i].value;
    for (size_t j = 0; j < before.size() && j < beforeIds.size(); ++j)
      if (beforeIds[j] == id && before[j] != nullptr) {
        busEq_[i] = std::move(before[j]);
        break;
      }
    // An output is a pair, or mono: two channels of filter memory.
    if (busEq_[i] == nullptr) busEq_[i] = std::make_unique<VoicingEq>(2);
    busEq_[i]->configure(*e, rate);
    busEqIds_[i] = id;
  }
}

void MasterpieceProcessor::refreshBusFilters() {
  // As the EQs: an output's crossover stays, with its memory and what is in
  // its delay, so a change elsewhere in the mixer does not cut the sound.
  std::vector<std::unique_ptr<OutputFilters>> before = std::move(busFilters_);
  const std::vector<int> beforeIds = std::move(busFilterIds_);
  busFilters_.clear();
  busFilters_.resize(mixBusOrder_.size());
  busFilterIds_.assign(mixBusOrder_.size(), 0);
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  for (size_t i = 0; i < mixBusOrder_.size(); ++i) {
    const BusFilters* f = mixer_.filtersFor(mixBusOrder_[i]);
    if (f == nullptr || !f->active()) continue;
    const int id = mixBusOrder_[i].value;
    for (size_t j = 0; j < before.size() && j < beforeIds.size(); ++j)
      if (beforeIds[j] == id && before[j] != nullptr) {
        busFilters_[i] = std::move(before[j]);
        break;
      }
    if (busFilters_[i] == nullptr) busFilters_[i] = std::make_unique<OutputFilters>();
    if (!(busFilters_[i]->settings() == f->clamped()) || busFilters_[i]->rate() != rate)
      busFilters_[i]->prepare(*f, rate);
    busFilterIds_[i] = id;
  }
}

bool MasterpieceProcessor::anyBusFilter() const {
  for (const auto& e : busEq_)
    if (e != nullptr) return true;
  for (const auto& f : busFilters_)
    if (f != nullptr) return true;
  for (const auto& c : busCorrection_)
    if (c != nullptr) return true;
  for (const auto& a : busAlign_)
    if (a != nullptr) return true;
  return false;
}

void MasterpieceProcessor::refreshRoomCorrections() {
  if (mixerReading_) return;
  // Made aside, on this thread: reading a filter and building its engine
  // take a while. A filter already made for the same pair, file, rate and
  // block size is kept, and with it its memory: a change elsewhere in the
  // mixer does not click.
  const size_t n = mixBusOrder_.size();
  std::vector<std::unique_ptr<RoomCorrection>> next(n);
  std::vector<int> ids(n, 0), kept(n, -1);
  std::vector<juce::String> files(n);
  const double rate = sampleRate_;
  const int block = maxBlock_;
  for (size_t i = 0; i < n && rate > 0.0 && block > 0; ++i) {
    ids[i] = mixBusOrder_[i].value;
    const RoomCorrectionSettings* s = mixer_.correctionFor(mixBusOrder_[i]);
    if (s == nullptr || !s->active()) continue;
    files[i] = juce::String::fromUTF8(s->file.c_str());
    for (size_t j = 0; j < busCorrection_.size() && j < busCorrectionIds_.size() && j < busCorrectionFiles_.size(); ++j)
      if (const auto& c = busCorrection_[j]; c != nullptr && busCorrectionIds_[j] == ids[i] &&
                                             busCorrectionFiles_[j] == files[i] && c->rate() == rate &&
                                             c->maxBlock() == block) {
        kept[i] = static_cast<int>(j);
        c->setLevelDb(s->levelDb);
        break;
      }
    if (kept[i] >= 0) continue;
    RoomCorrection::Filter filter;
    juce::String why;
    if (!RoomCorrection::read(juce::File(files[i]), rate, filter, &why)) {
      juce::Logger::writeToLog("room correction not loaded: " + files[i] + ": " + why);
      continue;
    }
    auto c = std::make_unique<RoomCorrection>();
    c->setLevelDb(s->levelDb);
    if (!c->load(std::move(filter), rate, block)) continue;
    next[i] = std::move(c);
  }
  // Every pair in time with the latest filter's peak.
  int latest = 0;
  for (size_t i = 0; i < n; ++i) {
    if (kept[i] >= 0) latest = juce::jmax(latest, busCorrection_[static_cast<size_t>(kept[i])]->delay());
    if (next[i] != nullptr) latest = juce::jmax(latest, next[i]->delay());
  }
  std::vector<std::unique_ptr<AlignDelay>> align(n);
  std::vector<int> alignKept(n, -1);
  for (size_t i = 0; i < n && latest > 0; ++i) {
    const int own = kept[i] >= 0 ? busCorrection_[static_cast<size_t>(kept[i])]->delay()
                    : next[i] != nullptr ? next[i]->delay()
                                         : 0;
    const int need = latest - own;
    if (need <= 0) continue;
    for (size_t j = 0; j < busAlign_.size() && j < busCorrectionIds_.size(); ++j)
      if (busAlign_[j] != nullptr && busCorrectionIds_[j] == ids[i] && busAlign_[j]->frames() == need) {
        alignKept[i] = static_cast<int>(j);
        break;
      }
    if (alignKept[i] < 0) align[i] = std::make_unique<AlignDelay>(need);
  }
  {
    const AudioLock audio(*this);
    for (size_t i = 0; i < n; ++i) {
      if (kept[i] >= 0) next[i] = std::move(busCorrection_[static_cast<size_t>(kept[i])]);
      if (alignKept[i] >= 0) align[i] = std::move(busAlign_[static_cast<size_t>(alignKept[i])]);
    }
    busCorrection_.swap(next);
    busAlign_.swap(align);
  }
  // The old ones go here, after the lock is let go.
  busCorrectionIds_ = std::move(ids);
  busCorrectionFiles_ = std::move(files);
  if (latest != correctionLatency_) {
    correctionLatency_ = latest;
    reportLatency();
  }
}

bool MasterpieceProcessor::setRoomCorrection(int busId, const juce::File& ir, juce::String* why) {
  RoomCorrection::Filter probe;
  if (busId <= 0 || !RoomCorrection::read(ir, sampleRate_ > 0.0 ? sampleRate_ : 48000.0, probe, why)) return false;
  auto& s = mixer_.busCorrection[busId];
  s.file = ir.getFullPathName().toStdString();
  s.on = true;
  refreshRoomCorrections();
  markMixerDirty();
  return true;
}

void MasterpieceProcessor::clearRoomCorrection(int busId) {
  if (mixer_.busCorrection.erase(busId) == 0) return;
  refreshRoomCorrections();
  markMixerDirty();
}

void MasterpieceProcessor::setRoomCorrectionOn(int busId, bool on) {
  const auto it = mixer_.busCorrection.find(busId);
  if (it == mixer_.busCorrection.end() || it->second.on == on) return;
  it->second.on = on;
  refreshRoomCorrections();
  markMixerDirty();
}

void MasterpieceProcessor::setRoomCorrectionLevelDb(int busId, float db) {
  const auto it = mixer_.busCorrection.find(busId);
  if (it == mixer_.busCorrection.end()) return;
  it->second.levelDb = juce::jlimit(RoomCorrectionSettings::kMinDb, RoomCorrectionSettings::kMaxDb, db);
  const auto at = mixBusIndexOf_.find(busId);
  if (at != mixBusIndexOf_.end() && at->second < static_cast<int>(busCorrection_.size()))
    if (auto& c = busCorrection_[static_cast<size_t>(at->second)]; c != nullptr) c->setLevelDb(it->second.levelDb);
  markMixerDirty();
}

bool MasterpieceProcessor::roomCorrectionHeard(int busId) const {
  const auto at = mixBusIndexOf_.find(busId);
  return at != mixBusIndexOf_.end() && at->second < static_cast<int>(busCorrection_.size()) &&
         busCorrection_[static_cast<size_t>(at->second)] != nullptr;
}

void MasterpieceProcessor::setPairCount(int pairs) {
  pairs = juce::jlimit(1, kMaxOutputs, pairs);
  const AudioLock lock(*this);
  auto& buses = mixer_.buses;
  if (static_cast<int>(buses.size()) > pairs) buses.resize(static_cast<size_t>(pairs));
  int next = 0;
  for (const auto& b : buses)
    for (int ch : b.deviceChannels) next = juce::jmax(next, ch + 1);
  // Pairs after the first two channels start on an even one, as a device
  // numbers its pairs.
  next += next % 2;
  while (static_cast<int>(buses.size()) < pairs) {
    MixerBus b;
    b.id = BusId{static_cast<int>(buses.size()) + 1};
    b.deviceChannels = {next, next + 1};
    next += 2;
    buses.push_back(std::move(b));
  }
  keepDefaultDestination();
  refreshMixerBuses();
  markMixerDirty();
}

void MasterpieceProcessor::setPairLayout(int busId, bool mono, std::vector<int> channels) {
  const AudioLock lock(*this);
  for (auto& b : mixer_.buses)
    if (b.id.value == busId) {
      b.mono = mono;
      channels.erase(std::remove_if(channels.begin(), channels.end(),
                                    [](int ch) { return ch < 0 || ch >= kMaxOutputChannels; }),
                     channels.end());
      b.deviceChannels = std::move(channels);
    }
  refreshMixerBuses();
  markMixerDirty();
}

void MasterpieceProcessor::setSpeakerGroups(std::vector<BusGroup> groups) {
  // What the settings file can hold, as its reader takes it: a group has a
  // number, and its members are outputs, numbered from 1. Anything else
  // would be saved and then dropped on the next start.
  groups.erase(std::remove_if(groups.begin(), groups.end(), [](const BusGroup& g) { return g.groupId == 0; }),
               groups.end());
  for (auto& g : groups)
    g.members.erase(std::remove_if(g.members.begin(), g.members.end(), [](BusId m) { return m.value <= 0; }),
                    g.members.end());
  const AudioLock lock(*this);
  // A group sent without a name keeps the one it had.
  for (auto& g : groups)
    if (g.name.empty())
      for (const auto& old : mixer_.groups)
        if (old.groupId == g.groupId) g.name = old.name;
  mixer_.groups = std::move(groups);
  for (auto it = mixer_.rankRoutings.begin(); it != mixer_.rankRoutings.end();) {
    const int* const g = std::get_if<int>(&it->second.perspectives[0].dest);
    it = g != nullptr && mixer_.group(*g) == nullptr ? mixer_.rankRoutings.erase(it) : std::next(it);
  }
  keepDefaultDestination();
  refreshMixerBuses();
  markMixerDirty();
}

void MasterpieceProcessor::setRankRoutes(const std::vector<std::pair<Id, std::variant<BusId, int>>>& routes) {
  const AudioLock lock(*this);
  for (const auto& [rankId, dest] : routes) {
    RankRouting r = mixer_.routingFor(rankId);
    r.rankId = rankId;
    r.perspectives[0].dest = dest;
    mixer_.rankRoutings[rankId] = r;
  }
  placeRanksInGroups();
  // Saved on the next flush like every other change to the organ (#1756).
  markSettingsDirty();
}

void MasterpieceProcessor::followDefault(const std::vector<Id>& ranks) {
  const AudioLock lock(*this);
  for (Id rankId : ranks) mixer_.rankRoutings.erase(rankId);
  placeRanksInGroups();
  markSettingsDirty();
}

void MasterpieceProcessor::placeRanksInGroups() {
  rankFamily_ = rankFamilies(model_);
  rankPlaceInGroup_.clear();
  // By stop: each family's place among the families sent to the group, in
  // the order of their numbers, every rank of a family at its family's place.
  // The ranks with no route of their own count where the default sends them.
  std::map<int, std::map<int, std::vector<Id>>> byGroup;
  for (const auto& [rankId, rank] : model_.ranks) {
    (void)rank;
    const auto dest = mixer_.destinationOf(rankId);
    if (const int* g = std::get_if<int>(&dest))
      if (const BusGroup* group = mixer_.group(*g); group != nullptr && group->algorithm == AllocationAlgorithm::StaticByRank) {
        const auto f = rankFamily_.find(rankId);
        byGroup[*g][f == rankFamily_.end() ? 0 : f->second].push_back(rankId);
      }
  }
  for (auto& [g, families] : byGroup) {
    int place = 0;
    for (auto& [family, ranks] : families) {
      for (Id r : ranks) rankPlaceInGroup_[r] = place;
      ++place;
    }
  }
}

void MasterpieceProcessor::setDefaultDestination(std::variant<BusId, int> dest) {
  const AudioLock lock(*this);
  mixer_.defaultDest = dest;
  keepDefaultDestination();
  placeRanksInGroups();
  markMixerDirty();
}

void MasterpieceProcessor::keepDefaultDestination() {
  if (const int* g = std::get_if<int>(&mixer_.defaultDest); g != nullptr && mixer_.group(*g) == nullptr)
    mixer_.defaultDest = BusId{1};
  if (const BusId* b = std::get_if<BusId>(&mixer_.defaultDest); b != nullptr && b->value != 1 && mixer_.bus(*b) == nullptr)
    mixer_.defaultDest = BusId{1};
}

void MasterpieceProcessor::setOutputName(int busId, std::string name) {
  // One line in the settings file: a line break or a tab becomes a space,
  // and the ends are trimmed.
  for (char& c : name)
    if (static_cast<unsigned char>(c) < 0x20) c = ' ';
  name = juce::String::fromUTF8(name.c_str()).trim().toStdString();
  const AudioLock lock(*this);
  for (auto& b : mixer_.buses)
    if (b.id.value == busId) b.name = std::move(name);
  markMixerDirty();
}

void MasterpieceProcessor::setSpeakerGroupName(int groupId, std::string name) {
  // Same sanitising as an output's name: one line in the settings file.
  for (char& c : name)
    if (static_cast<unsigned char>(c) < 0x20) c = ' ';
  name = juce::String::fromUTF8(name.c_str()).trim().toStdString();
  const AudioLock lock(*this);
  for (auto& g : mixer_.groups)
    if (g.groupId == groupId) g.name = name;
  markMixerDirty();
}

void MasterpieceProcessor::setOutputSends(int busId, std::vector<int> sends) {
  const AudioLock lock(*this);
  sends.erase(std::remove(sends.begin(), sends.end(), busId), sends.end());
  sends.erase(std::remove_if(sends.begin(), sends.end(), [&](int to) { return mixer_.reaches(to, busId); }),
              sends.end());
  // Each output once: one named twice was heard twice as loud.
  for (size_t i = 0; i < sends.size(); ++i)
    sends.erase(std::remove(sends.begin() + static_cast<std::ptrdiff_t>(i) + 1, sends.end(), sends[i]), sends.end());
  for (auto& b : mixer_.buses)
    if (b.id.value == busId) {
      // A send kept keeps its level; a new one starts at 0 dB.
      std::vector<float> levels;
      for (int target : sends) levels.push_back(b.sendLevelDb(target));
      b.sends = std::move(sends);
      b.sendDb = std::move(levels);
    }
  refreshMixerBuses();
  markMixerDirty();
}

void MasterpieceProcessor::setOutputSendLevel(int busId, int target, float db) {
  const AudioLock lock(*this);
  for (auto& b : mixer_.buses)
    if (b.id.value == busId) {
      b.sendDb.resize(b.sends.size(), 0.0f);
      for (size_t i = 0; i < b.sends.size(); ++i)
        if (b.sends[i] == target) b.sendDb[i] = juce::jlimit(kSendFloorDb, kSendTopDb, db);
    }
  refreshMixerBuses();
  markMixerDirty();
}

void MasterpieceProcessor::setRankMixes(std::vector<RankMix> mixes) {
  keepRankMixes(std::move(mixes));
  markSettingsDirty();
}

void MasterpieceProcessor::keepRankMixes(std::vector<RankMix> mixes) {
  // Ids from 1 to the table's size, each once; a rank in the first mix that
  // names it.
  std::set<int> ids;
  std::set<Id> taken;
  std::vector<RankMix> kept;
  for (auto& m : mixes) {
    if (m.id < 1 || m.id > LiveLevels::kMaxMixes || !ids.insert(m.id).second) continue;
    m.ranks.erase(std::remove_if(m.ranks.begin(), m.ranks.end(), [&taken](Id r) { return !taken.insert(r).second; }),
                  m.ranks.end());
    kept.push_back(std::move(m));
  }
  std::sort(kept.begin(), kept.end(), [](const RankMix& a, const RankMix& b) { return a.id < b.id; });
  rankMixes_ = std::move(kept);
  uint32_t there = 0;
  for (const auto& m : rankMixes_) there |= uint32_t{1} << (m.id - 1);
  liveLevels_.setMixesThere(there);
  applyRankMixes();
}

void MasterpieceProcessor::applyRankMixes() {
  // Each rank set once to its new mix: cleared first, a rank staying in its
  // mix would leave it for a block.
  std::vector<int> mixOf(static_cast<size_t>(liveLevels_.rankCount()), -1);
  for (const auto& m : rankMixes_)
    for (Id r : m.ranks)
      if (const int i = liveRankIndexOf(r); i >= 0 && i < static_cast<int>(mixOf.size()))
        mixOf[static_cast<size_t>(i)] = m.id - 1;
  for (size_t i = 0; i < mixOf.size(); ++i) liveLevels_.setRankMix(static_cast<int>(i), mixOf[i]);
}

void MasterpieceProcessor::setBusEq(int busId, const VoicingEqSettings& eq) {
  const auto followed = mixer_.busProfile.find(busId);
  if (followed == mixer_.busProfile.end()) {
    applyBusEq(busId, eq);
    return;
  }
  const std::string name = followed->second;
  saveEqProfile(name, eq);
}

std::vector<std::string> MasterpieceProcessor::eqProfileNames() const {
  std::vector<std::string> names;
  for (const auto& [name, eq] : mixer_.eqProfiles) names.push_back(name);
  return names;
}

bool MasterpieceProcessor::eqProfile(const std::string& name, VoicingEqSettings& out) const {
  const auto it = mixer_.eqProfiles.find(name);
  if (it == mixer_.eqProfiles.end()) return false;
  out = it->second;
  return true;
}

bool MasterpieceProcessor::saveEqProfile(const std::string& name, const VoicingEqSettings& eq) {
  const auto clean = juce::String::fromUTF8(name.c_str()).trim().toStdString();
  if (clean.empty() || clean.find('\n') != std::string::npos || clean.find('\r') != std::string::npos) return false;
  mixer_.eqProfiles[clean] = eq;
  std::vector<int> pairs;
  for (const auto& [busId, p] : mixer_.busProfile)
    if (p == clean) pairs.push_back(busId);
  for (int busId : pairs) applyBusEq(busId, eq);
  markMixerDirty();
  return true;
}

void MasterpieceProcessor::removeEqProfile(const std::string& name) {
  if (mixer_.eqProfiles.erase(name) == 0) return;
  for (auto it = mixer_.busProfile.begin(); it != mixer_.busProfile.end();)
    it = it->second == name ? mixer_.busProfile.erase(it) : std::next(it);
  markMixerDirty();
}

bool MasterpieceProcessor::setBusEqProfile(int busId, const std::string& name) {
  if (name.empty()) {
    if (mixer_.busProfile.erase(busId) != 0) markMixerDirty();
    return true;
  }
  const auto it = mixer_.eqProfiles.find(name);
  if (it == mixer_.eqProfiles.end() || busId <= 0) return false;
  mixer_.busProfile[busId] = name;
  applyBusEq(busId, it->second);
  markMixerDirty();
  return true;
}

bool MasterpieceProcessor::importEqProfile(const std::string& name, const std::string& text,
                                           std::vector<std::string>& skipped) {
  const auto parsed = EqText::parse(text);
  if (parsed.filters.empty()) return false;
  return saveEqProfile(name, parsed.toEq(skipped));
}

void MasterpieceProcessor::applyBusEq(int busId, const VoicingEqSettings& eq) {
  // A fader moved on an output whose EQ is already heard: its figures are
  // handed to the audio thread as the organ's EQ's are, without the lock.
  // The audio thread reads busEq_, never the mixer's map.
  const auto at = mixBusIndexOf_.find(busId);
  const bool heard = busEqHeard(eq);
  if (heard && at != mixBusIndexOf_.end() && at->second < static_cast<int>(busEq_.size()) &&
      busEq_[static_cast<size_t>(at->second)] != nullptr) {
    mixer_.busEq[busId] = eq;
    busEq_[static_cast<size_t>(at->second)]->configure(eq, sampleRate_ > 0.0 ? sampleRate_ : 48000.0);
    markMixerDirty();
    return;
  }
  // Turned on or off: the filters are made again under the lock (#1159).
  const AudioLock lock(*this);
  if (busEqKept(eq))
    mixer_.busEq[busId] = eq;
  else
    mixer_.busEq.erase(busId);
  refreshBusEq();
  markMixerDirty();
}

void MasterpieceProcessor::setBusFilters(int busId, const BusFilters& filters) {
  const BusFilters f = filters.clamped();
  const AudioLock lock(*this);
  if (f.active())
    mixer_.busFilters[busId] = f;
  else
    mixer_.busFilters.erase(busId);
  refreshBusFilters();
  markMixerDirty();
}

bool MasterpieceProcessor::needsRoutedOutput(int numCh) const {
  if (anyBusOnItsOwnChannels(numCh)) return true;
  // An output with an EQ or filters of its own is rendered on its own, to be
  // filtered before it reaches its channels (#1188).
  if (anyBusFilter()) return true;
  // So is one that plays into others, at the level of each send: on a stereo
  // device it was heard at full level instead.
  return std::any_of(busSends_.begin(), busSends_.end(), [](char s) { return s != 0; });
}

bool MasterpieceProcessor::anyBusOnItsOwnChannels(int numCh) const {
  // A stereo device too: two mono pairs on a stereo interface are a speaker
  // on each of its channels.
  if (numCh < 2) return false;
  for (size_t i = 0; i < busOutputs_.size(); ++i) {
    const auto at = busOutputFor(static_cast<int>(i), numCh);
    if (at.first != 0 || at.second != 1) return true;
    for (const auto& [l, r] : busOutputs_[i].copies)
      if (l < deviceChannels(numCh) && r < deviceChannels(numCh)) return true;
  }
  return false;
}

int MasterpieceProcessor::outputChannelsWanted() const {
  int highest = 1;
  for (const auto& b : mixer_.buses)
    for (int ch : b.deviceChannels)
      if (ch >= 0 && ch < kMaxOutputChannels) highest = juce::jmax(highest, ch);
  return highest + 1;
}

bool MasterpieceProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  for (const auto& in : layouts.inputBuses)
    if (!in.isDisabled()) return false;
  if (hostOwnsOutput_) {
    // A plugin: the main bus stereo, each further pair's bus stereo or off.
    if (layouts.outputBuses.isEmpty() || layouts.outputBuses.size() > kPluginPairBuses) return false;
    if (layouts.outputBuses[0] != juce::AudioChannelSet::stereo()) return false;
    for (int k = 1; k < layouts.outputBuses.size(); ++k)
      if (!layouts.outputBuses[k].isDisabled() && layouts.outputBuses[k] != juce::AudioChannelSet::stereo())
        return false;
    return true;
  }
  if (layouts.outputBuses.size() != 1) return false;
  const int outs = layouts.outputBuses[0].size();
  return outs >= 1 && outs <= kMaxOutputChannels;
}

void MasterpieceProcessor::refreshBusReverbs() {
  if (mixerReading_) return;
#if MP_ENABLE_DSP
  // Built aside and swapped in under the audio lock: reading a room's file
  // takes a while, and the audio thread reads these every block. The old
  // rooms go after the lock is let go. A room that still fits is kept: a
  // change elsewhere in the mixer neither reads its file again nor cuts its
  // tail.
  // clear + resize, not assign: assign would copy the null unique_ptr.
  std::vector<std::unique_ptr<Convolver>> next;
  next.resize(mixBusOrder_.size());
  std::vector<RoomMade> made(mixBusOrder_.size());
  std::vector<int> kept(mixBusOrder_.size(), -1);
  if (sampleRate_ > 0.0) {  // not prepared yet: prepareToPlay redoes this
    juce::dsp::ProcessSpec spec;
    spec.sampleRate = sampleRate_;
    spec.maximumBlockSize = static_cast<juce::uint32>(juce::jmax(1, maxBlock_));
    spec.numChannels = 2;

    for (size_t i = 0; i < mixBusOrder_.size(); ++i) {
      const BusReverb* r = mixer_.reverbFor(mixBusOrder_[i]);
      if (r == nullptr || !r->active()) continue;
      const juce::File ir(juce::String(r->irFile));
      made[i] = {mixBusOrder_[i].value, r->irFile, ir.getLastModificationTime().toMilliseconds(), sampleRate_, maxBlock_};
      for (size_t j = 0; j < busRoomsMade_.size() && j < busConvolvers_.size() && kept[i] < 0; ++j)
        if (busConvolvers_[j] != nullptr && busRoomsMade_[j].fits(made[i])) kept[i] = static_cast<int>(j);
      if (kept[i] >= 0) {
        made[i].changed = busRoomsMade_[static_cast<size_t>(kept[i])].changed;
        busConvolvers_[static_cast<size_t>(kept[i])]->setMix(r->mix);
        continue;
      }
      if (!ir.existsAsFile()) continue;  // ReverbPanel reports; silence is not a fix
      auto c = std::make_unique<Convolver>();
      c->prepare(spec);
      if (!c->loadImpulseResponse(ir)) continue;
      c->setMix(r->mix);
      c->setEnabled(true);
      next[i] = std::move(c);
    }
  }
  {
    const AudioLock audio(*this);
    for (size_t i = 0; i < next.size(); ++i)
      if (kept[i] >= 0) next[i] = std::move(busConvolvers_[static_cast<size_t>(kept[i])]);
    busConvolvers_.swap(next);
  }
  busRoomsMade_ = std::move(made);
#endif
}

void MasterpieceProcessor::setBusReverb(int busId, const std::string& irFile, float mix, bool enabled) {
  if (irFile.empty()) {
    mixer_.busReverb.erase(busId);
  } else {
    BusReverb r;
    r.irFile = irFile;
    r.mix = juce::jlimit(0.0f, 1.0f, mix);
    r.enabled = enabled;
    mixer_.busReverb[busId] = std::move(r);
  }
  refreshBusReverbs();
  markMixerDirty();
}

void MasterpieceProcessor::setBusReverbMix(int busId, float mix) {
  const auto it = mixer_.busReverb.find(busId);
  if (it == mixer_.busReverb.end()) return;
  it->second.mix = juce::jlimit(0.0f, 1.0f, mix);
#if MP_ENABLE_DSP
  const auto at = mixBusIndexOf_.find(busId);
  if (at != mixBusIndexOf_.end() && at->second < static_cast<int>(busConvolvers_.size()))
    if (auto& c = busConvolvers_[static_cast<size_t>(at->second)]; c != nullptr) c->setMix(it->second.mix);
#endif
  markMixerDirty();
}

int MasterpieceProcessor::mixBusForPipe(Id rankId, int midiNote) {
  // One bus is the overwhelmingly common case and the default: skip the
  // routing lookup entirely rather than pay for it on every voice start,
  // unless a speaker group has no outputs and so silences its ranks.
  if (mixBusOrder_.size() <= 1 &&
      std::none_of(mixer_.groups.begin(), mixer_.groups.end(),
                   [](const BusGroup& g) { return g.members.empty(); }))
    return 0;

  const RankRouting* const routed = mixer_.routeOf(rankId);
  const PerspectiveRoute primary =
      routed != nullptr ? routed->perspectives[0] : PerspectiveRoute{mixer_.defaultDest};
  // The stop family: one key of one stop sounds from one member.
  const auto family = rankFamily_.find(rankId);
  const int salt = family == rankFamily_.end() ? 0 : family->second;
  const auto indexOf = [this](BusId id) {
    const auto it = mixBusIndexOf_.find(id.value);
    return it == mixBusIndexOf_.end() ? -1 : it->second;
  };
  BusId dest{0};
  if (std::holds_alternative<BusId>(primary.dest)) {
    dest = std::get<BusId>(primary.dest);
  } else if (const BusGroup* g = mixer_.group(std::get<int>(primary.dest))) {
    // A group with no outputs ticked is the player's way to silence ranks
    // without loading again (#1550).
    if (g->members.empty()) return -1;
    for (const BusGroup& here : groupsHere_) {
      if (here.groupId != g->groupId) continue;
      const auto place = rankPlaceInGroup_.find(rankId);
      const int at = here.algorithm != AllocationAlgorithm::StaticByRank ? salt
                     : place == rankPlaceInGroup_.end()                  ? 0
                                                                         : place->second;
      dest = allocateBus(here, midiNote, at, here.algorithm, primary.noteOffset);
      break;
    }
  }

  // A routing to a bus that no longer exists lands on the first one rather
  // than on silence. The validator reports it as stale; going quiet here
  // would make a deleted bus look like a broken engine.
  return juce::jmax(0, indexOf(dest));
}

#if MP_ENABLE_DSP
void MasterpieceProcessor::applyEnclosures(int bus, size_t slot, juce::dsp::AudioBlock<float>& block) {
  if (bus < 0 || bus >= static_cast<int>(busEnclosures_.size())) return;
  const auto& boxes = busEnclosures_[static_cast<size_t>(bus)];
  auto& filters = enclosureFilters_[static_cast<size_t>(bus)];
  for (size_t m = 0; m < boxes.size(); ++m) {
    const auto encIt = model_.enclosures.find(boxes[m]);
    if (encIt == model_.enclosures.end() || slot >= filters[m].size()) continue;
    if (boxesLed_) {
      filters[m][slot].follow(filters[m][0], block);
      continue;
    }
    filters[m][slot].processBlock(block, encIt->second, net().shutterFor(encIt->second),
                                  graph_.engineSwitch);
  }
}
#endif

int MasterpieceProcessor::busForPipe(Id pipeId) const {
  if (const auto stack = pipeStackBus_.find(pipeId); stack != pipeStackBus_.end()) return stack->second;
  const auto encIt = model_.pipeEnclosure.find(pipeId);
  if (encIt == model_.pipeEnclosure.end()) return unenclosedBus_;
  const auto busIt = enclosureBusIndex_.find(encIt->second);
  return busIt == enclosureBusIndex_.end() ? unenclosedBus_ : busIt->second;
}

void MasterpieceProcessor::advanceEnclosureLevels() {
#if MP_ENABLE_DSP
  // Off with the enclosures, and on an organ with none: tails as they were.
  if (graph_.engineSwitch.simpleWavOnly || enclosureFilters_.empty() || model_.enclosures.empty()) {
    voices_.setEnclosureLevels(nullptr, 0);
    return;
  }
  // Allocates only when the bus count grew, which happens off the audio
  // thread at a load; here it is the same size every block.
  if (enclosureLevels_.size() < enclosureFilters_.size()) enclosureLevels_.resize(enclosureFilters_.size());
  for (size_t bus = 0; bus < enclosureFilters_.size(); ++bus) {
    float level = 1.0f;
    // A pipe behind two boxes hears both; the first output pair's filters
    // stand for the rest, as the shades are the same for every pair.
    for (const auto& perBox : enclosureFilters_[bus])
      if (!perBox.empty()) level *= perBox[0].level();
    enclosureLevels_[bus] = level;
  }
  voices_.setEnclosureLevels(enclosureLevels_.data(), static_cast<int>(enclosureFilters_.size()));
#else
  voices_.setEnclosureLevels(nullptr, 0);
#endif
}

std::vector<Id> MasterpieceProcessor::modelledTremulants() const {
  std::set<Id> reached;
  for (const auto& [pipeId, mod] : model_.tremulantPipes)
    if (model_.tremulants.count(mod.tremulantId) != 0) reached.insert(mod.tremulantId);
  std::vector<Id> out(reached.begin(), reached.end());
  std::stable_sort(out.begin(), out.end(), [this](Id a, Id b) {
    return juce::String::fromUTF8(model_.tremulants.at(a).name.c_str())
               .compareNatural(juce::String::fromUTF8(model_.tremulants.at(b).name.c_str())) < 0;
  });
  return out;
}

double MasterpieceProcessor::originalTremulantRate(Id id) const {
  const auto it = model_.tremulants.find(id);
  return it != model_.tremulants.end() ? it->second.engagedHz : 0.0;
}

double MasterpieceProcessor::tremulantRate(Id id) const {
  const auto own = tremulantRates_.find(id);
  return own != tremulantRates_.end() ? own->second : originalTremulantRate(id);
}

void MasterpieceProcessor::setTremulantRate(Id id, double hz) {
  if (model_.tremulants.count(id) == 0) return;
  const double to = juce::jlimit(kMinTremulantHz, kMaxTremulantHz, hz);
  {
    const AudioLock audio(*this);
    tremulantRates_[id] = to;
    if (const auto lfo = tremulantLfos_.find(id); lfo != tremulantLfos_.end()) lfo->second.setPlayerRate(to);
  }
  markSettingsDirty();
}

void MasterpieceProcessor::resetTremulantRate(Id id) {
  {
    const AudioLock audio(*this);
    if (tremulantRates_.erase(id) == 0) return;
    if (const auto lfo = tremulantLfos_.find(id); lfo != tremulantLfos_.end()) lfo->second.setPlayerRate(0.0);
  }
  markSettingsDirty();
}

void MasterpieceProcessor::advanceTremulants(int numFrames) {
#if MP_ENABLE_DSP
  // Bypassed wholesale rather than per sample. The LFO already answers zero
  // under these switches, but it was still being asked once per frame per
  // tremulant — a few thousand calls a block to compute nothing, on exactly
  // the machines the switch exists to rescue.
  if (graph_.engineSwitch.simpleWavOnly || !graph_.engineSwitch.enableTremulant) {
    voices_.setTremMods(nullptr, 0);
    return;
  }
  if (tremOrder_.empty() || numFrames <= 0) {
    voices_.setTremMods(nullptr, 0);
    return;
  }

  for (size_t i = 0; i < tremOrder_.size(); ++i) {
    const Id id = tremOrder_[i];
    const auto tIt = model_.tremulants.find(id);
    auto& lfo = tremulantLfos_[id];
    if (tIt == model_.tremulants.end()) {
      tremMods_[i] = VoiceEngine::TremMod{};
      if (i < tremEnds_.size()) tremEnds_[i] = TremEnds{};
      continue;
    }
    const Tremulant& t = tIt->second;
    const bool engaged =
        t.controllingSwitchId != 0 && switchEngaged(t.controllingSwitchId);

    if (t.rateRandom.active() || t.depthRandom.active()) lfo.drift(t, numFrames);
    // Run the LFO across the block and take its value at each end. The voice
    // ramps between them, which is what keeps a six hertz wobble smooth at a
    // 256-frame block instead of stepping thirty times a cycle.
    const float start = lfo.nextSample(t, engaged, graph_.engineSwitch);
    TremEnds ends;
    ends.phaseStart = lfo.phase01();
    ends.depthStart = lfo.currentDepth();
    // The frames between move the phase and the ramps only: the sine is
    // worked out at the end alone.
    const float end = numFrames > 1 ? lfo.advance(t, engaged, graph_.engineSwitch, numFrames - 1) : start;
    ends.phaseEnd = lfo.phase01();
    ends.depthEnd = lfo.currentDepth();
    if (i < tremEnds_.size()) tremEnds_[i] = ends;

    // The voices step per frame of their own block.
    const float step = voiceFrames_ > 1
                           ? (end - start) / static_cast<float>(voiceFrames_ - 1)
                           : 0.0f;
    tremMods_[i].ampStart = start;
    tremMods_[i].ampStep = step;
    tremMods_[i].pitchStart = start;
    tremMods_[i].pitchStep = step;
  }
  // The recorded waveforms (#805): each file's shape read at its tremulant's
  // phase at both ends of the block, under the tremulant's depth, level and
  // pitch apart.
  const size_t base = tremOrder_.size();
  for (size_t s = 0; s < tremWaveSlots_.size() && base + s < tremMods_.size(); ++s) {
    const TremWaveSlot& slot = tremWaveSlots_[s];
    VoiceEngine::TremMod& m = tremMods_[base + s];
    if (slot.tremIndex < 0 || static_cast<size_t>(slot.tremIndex) >= tremEnds_.size()) {
      m = VoiceEngine::TremMod{};
      continue;
    }
    const TremEnds& e = tremEnds_[static_cast<size_t>(slot.tremIndex)];
    const TremulantShape& shape = tremShapes_[static_cast<size_t>(slot.shape)];
    const float a0 = e.depthStart * shape.ampAt(e.phaseStart);
    const float a1 = e.depthEnd * shape.ampAt(e.phaseEnd);
    const float p0 = e.depthStart * shape.pitchAt(e.phaseStart);
    const float p1 = e.depthEnd * shape.pitchAt(e.phaseEnd);
    const float frames = voiceFrames_ > 1 ? static_cast<float>(voiceFrames_ - 1) : 0.0f;
    m.ampStart = a0;
    m.ampStep = frames > 0.0f ? (a1 - a0) / frames : 0.0f;
    m.pitchStart = p0;
    m.pitchStep = frames > 0.0f ? static_cast<double>((p1 - p0) / frames) : 0.0;
  }
  voices_.setTremMods(tremMods_.data(), static_cast<int>(tremMods_.size()));
#else
  (void)numFrames;
  voices_.setTremMods(nullptr, 0);
#endif
}

void MasterpieceProcessor::advanceWind(int numFrames) {
  if (windOrder_.empty()) {
    voices_.setWindMods(nullptr, 0);
    publishWindPressures();
    return;
  }

  // What is drawing air. The engine knows which voices are speaking; the voices
  // carry what their pipes cost.
  windDemand_.assign(windOrder_.size(), 0.0f);
  voices_.gatherWindDemand(windDemand_.data(), static_cast<int>(windDemand_.size()),
                           static_cast<double>(numFrames) / sampleRate_);
  // The player's pipe flow: every pipe draws its share of the definition's
  // air, the pipes' ratios to each other unchanged (D#1616).
  if (const float flow = pipeFlow_.load(std::memory_order_relaxed); flow != 1.0f)
    for (float& d : windDemand_) d *= flow;

  wind_.clearDemand();
  wind_.addDemandDirect(windOrder_, windDemand_);
  // The valves the organ opens with a continuous control, such as a blower's
  // own (#1028).
  for (size_t i = 0; i < wind_.controlValves().size(); ++i)
    wind_.setControlValve(i, net().readingOf(wind_.controlValves()[i].controlId));
  // And the controls a switch-built regulator reads from outside it (#1121).
  for (size_t i = 0; i < wind_.relayInputs().size(); ++i)
    wind_.setRelayInput(i, net().value(wind_.relayInputs()[i]));
  wind_.advance(static_cast<double>(numFrames) / sampleRate_,
                graph_.engineSwitch, engagedSwitches_);
  // The switch-built regulator's switches as the solver moved them (#1121):
  // its chain is the one that runs, and the console's switches follow it.
  if (const size_t n = wind_.relaySwitchCount(); n != 0) {
    bool mirrored = false;
    for (int pass = 0; pass < 3; ++pass) {
      bool again = false;
      for (size_t i = 0; i < n; ++i) {
        const Id id = wind_.relaySwitchId(i);
        const bool on = wind_.relaySwitchOn(i);
        if (net().engaged(id) == on) continue;
        net().set(id, on);
        again = mirrored = true;
      }
      if (!again) break;
    }
    for (size_t i = 0; i < n; ++i) wind_.relaySwitchMirrored(i);
    if (mirrored) {
      followEngaged();
    }
  }

  for (size_t i = 0; i < windOrder_.size(); ++i) {
    const auto mod = wind_.modFor(windOrder_[i]);
    // The solver's answer is physical. This scales the DEVIATION from
    // nominal, so depth 1 is exactly what the physics said and nothing is
    // altered by the knob existing. Above 1 is deliberately unphysical: a
    // listening aid for judging whether the effect is there at all, because
    // a real chest sags a few percent and a few percent is hard to hear.
    const double d = windDepth_;
    windMods_[i].ampMul = static_cast<float>(1.0 + (mod.ampMul - 1.0) * d);
    // The pitch follows the wind only when the player turns it on: off, a
    // pipe keeps its pitch and plays its samples direct.
    windMods_[i].pitchRatio = windPitch() ? 1.0 + (mod.pitchRatio - 1.0) * d : 1.0;
    windMods_[i].supply = static_cast<float>(mod.supply);
  }
  voices_.setWindMods(windMods_.data(), static_cast<int>(windMods_.size()));
  publishWindPressures();
}

// Every compartment that says so reports its pressure to a continuous control,
// which is what a console's wind gauges are driven from. The scale is 63.5 at
// zero and half an inch of water per step: that is what the sets' own gauge
// linkages undo, (value - 63.5) * 8 across a needle whose 81 frames run 0 to
// 20 inches. The next block's propagate carries it to the needle.
//
// The control reports the nearest step with a half rounding down: no pressure
// is 63, below the 63.5 the sets' linkages subtract. Rounded up it read 64,
// and a delay ramp built on (value - 63.5) * 63.5 -- Azzio's Sesquialtera and
// tremulant -- sat a quarter open at rest (#285). The linkages read the
// pressure itself: the same ramp at its 4 inch working pressure is 65.5, which
// as the step 65 stopped it at 95 of 127 (#546).
void MasterpieceProcessor::publishWindPressures() {
  for (size_t i = 0; i < windGauges_.size(); ++i)
    net().setExact(windGauges_[i].second, 63.5 + wind_.pressureFor(windGauges_[i].first) * 0.5,
                   windGaugeWake_[i]);
  for (const auto& [compartment, control] : windBoards_)
    net().setExact(control, wind_.extensionFor(compartment));
}

std::unordered_map<Id, int> MasterpieceProcessor::divisionOfRanks(const std::unordered_map<Id, int>& places) const {
  std::vector<std::pair<const Stop*, int>> stops;
  for (const auto& [id, stop] : model_.stops)
    if (const auto d = places.find(stop.divisionId); d != places.end()) stops.emplace_back(&stop, d->second);
  std::sort(stops.begin(), stops.end(), [](const auto& a, const auto& b) { return a.first->stopId < b.first->stopId; });
  std::unordered_map<Id, int> out;
  for (const auto& [stop, place] : stops)
    for (const auto& e : stop->ranks) {
      out.emplace(e.rankId, place);
      if (e.alternateRankId != 0) out.emplace(e.alternateRankId, place);
    }
  for (const auto& [stop, place] : stops)
    for (const Id rankId : stop->palletRanks) out.emplace(rankId, place);
  return out;
}

// The ranks and divisions in id order, as the control API lists them.
void MasterpieceProcessor::configureRankEq() {
  rankEqIndex_.clear();
  rankEqRanks_.clear();
  rankEqDivisions_.clear();
  for (const auto& [id, r] : model_.ranks) rankEqRanks_.push_back(id);
  for (const auto& [id, d] : model_.divisions) rankEqDivisions_.push_back(id);
  std::sort(rankEqRanks_.begin(), rankEqRanks_.end());
  std::sort(rankEqDivisions_.begin(), rankEqDivisions_.end());
  std::unordered_map<Id, int> divisionIndex;
  for (size_t i = 0; i < rankEqDivisions_.size(); ++i) divisionIndex[rankEqDivisions_[i]] = static_cast<int>(i);
  const auto rankDivision = divisionOfRanks(divisionIndex);
  std::vector<int> divisionOfRank;
  for (size_t i = 0; i < rankEqRanks_.size(); ++i) {
    rankEqIndex_[rankEqRanks_[i]] = static_cast<int>(i);
    const auto d = rankDivision.find(rankEqRanks_[i]);
    divisionOfRank.push_back(d == rankDivision.end() ? -1 : d->second);
  }
  rankEq_.configure(std::move(divisionOfRank), static_cast<int>(rankEqDivisions_.size()), unenclosedBus_ + 1,
                    sampleRate_);
  pushVoicingEq();
}

void MasterpieceProcessor::pushVoicingEq() {
  std::vector<ShelfEq> ranks(rankEqRanks_.size()), divisions(rankEqDivisions_.size());
  if (graph_.engineSwitch.enableVoicing && !graph_.engineSwitch.simpleWavOnly) {
    const VoicingSet& v = voicing_.live();
    for (size_t i = 0; i < rankEqRanks_.size(); ++i) {
      const PipeVoicing pv = v.rank(rankEqRanks_[i]);
      ranks[i] = {v.rankEq(rankEqRanks_[i]), pv.balance, pv.width, pv.spread};
    }
    for (size_t i = 0; i < rankEqDivisions_.size(); ++i) {
      const PipeVoicing pv = v.division(rankEqDivisions_[i]);
      divisions[i] = {v.divisionEq(rankEqDivisions_[i]), pv.balance, pv.width};
    }
  }
  rankEq_.setParams(ranks, divisions);
  pipeEqSlot_.clear();
  std::vector<VoicingEqSettings> pipes;
  if (graph_.engineSwitch.enableVoicing && !graph_.engineSwitch.simpleWavOnly)
    for (const auto& [id, eq] : voicing_.live().pipeEqs())
      if (VoicingSet::pipeEqHeard(eq)) {
        pipeEqSlot_[id] = static_cast<int>(pipes.size());
        pipes.push_back(eq);
      }
  rankEq_.setPipeEqs(std::move(pipes));
}

// One mixer bus, summed ADDITIVELY into `dest`. Does not touch the block
// counter or the wind: the caller owns those, because they happen once per
// block however many buses there are.
//
// `mixBusFilter` < 0 means every voice, which is the single-bus default and
// costs nothing — the filter is not even consulted.
// Whether the voices render at the samples' rate: the switch is on, every
// sample held has the same rate, and the device runs at twice that rate. The
// rate of the samples is read here, after the load: a device whose rate
// changes later to one the samples no longer halve gets the voices at its own
// rate, and the samples are interpolated to it as before, until the next load.
void MasterpieceProcessor::decideNativeRate() {
  double hz = 0.0;
  nativeActive_ = nativeRate_ && sampleRate_ > 0.0 && samples_.uniformRate(hz) && hz >= 8000.0 &&
                  std::abs(sampleRate_ - 2.0 * hz) <= 2.0;
  engineRate_ = nativeActive_ ? hz : sampleRate_;
  nativeLatency_ = nativeActive_ ? HalfBandUpsampler::kDelay : 0;
  voiceFrames_ = 0;
  reportLatency();
}

void MasterpieceProcessor::reportLatency() {
  const int total = correctionLatency_ + nativeLatency_;
  if (total != getLatencySamples()) setLatencySamples(total);
}

// The voices of one block, rendered into planes at their own rate and raised
// to the device's before the buses' effects take them. With the path off
// this is the engine's call on the planes themselves.
void MasterpieceProcessor::renderVoiceBuses(float* const* const* outs, int slots, int numCh, int numFrames,
                                            int mixBusFilter, int pairs, int stride, int basePair, int perPair) {
  if (!nativeActive_) {
    if (pairs > 0)
      voices_.renderBuses(outs, slots, numCh, numFrames, -1, pairs);
    else
      voices_.renderBuses(outs, slots, numCh, numFrames, mixBusFilter);
    return;
  }
  const int frames = voiceFrames_;
  if (frames > halfPlanes_.getNumSamples() || slots * stride > halfPlanes_.getNumChannels() ||
      slots > static_cast<int>(halfBusOuts_.size()))
    return;
  float* const* half = halfPlanes_.getArrayOfWritePointers();
  if (pairs <= 0) skipNow_ = false;  // other voices go into the same planes
  for (int s = 0; s < slots; ++s) {
    halfBusOuts_[static_cast<size_t>(s)] = half + s * stride;
    if (pairs > 0 && clearAlready(s, perPair)) continue;
    for (int c = 0; c < numCh; ++c) juce::FloatVectorOperations::clear(half[s * stride + c], frames);
  }
  if (frames > 0) {
    if (pairs > 0)
      voices_.renderBuses(halfBusOuts_.data(), slots, numCh, frames, -1, pairs);
    else
      voices_.renderBuses(halfBusOuts_.data(), slots, numCh, frames, mixBusFilter);
  }
  // Every pair's voices at once: each pair raises its own in finishPair(),
  // which every pair reaches unless a capture leaves some out.
  if (pairs > 0 && mixBusCapture_ == nullptr) {
    raiseFrames_ = frames;
    return;
  }
  for (int s = 0; s < slots; ++s) {
    const int pair = basePair + s / perPair, slot = s % perPair;
    for (int c = 0; c < numCh; ++c)
      halfBand_.addInto((pair * voiceSlotsPerPair_ + slot) * halfChannels_ + c, half[s * stride + c], frames,
                        outs[s][c], numFrames, nativePending_);
  }
}

// One set of voices added into `dest`, through its own stream of the raise.
void MasterpieceProcessor::renderVoicesInto(float* const* dest, int numCh, int numFrames, int bus,
                                            int mixBusFilter, int slot) {
  const auto render = [&](float* const* into, int frames) {
    if (bus < 0)
      voices_.renderEvery(into, numCh, frames, mixBusFilter);
    else
      voices_.render(into, numCh, frames, bus, mixBusFilter);
  };
  if (!nativeActive_) {
    render(dest, numFrames);
    return;
  }
  const int frames = voiceFrames_;
  if (frames > halfPlanes_.getNumSamples() || numCh > halfPlanes_.getNumChannels()) return;
  float* const* half = halfPlanes_.getArrayOfWritePointers();
  skipNow_ = false;  // as in renderVoiceBuses()
  for (int c = 0; c < numCh; ++c) juce::FloatVectorOperations::clear(half[c], frames);
  if (frames > 0) render(half, frames);
  const int pair = mixBusFilter < 0 ? 0 : mixBusFilter;
  for (int c = 0; c < numCh; ++c)
    halfBand_.addInto((pair * voiceSlotsPerPair_ + slot) * halfChannels_ + c, half[c], frames, dest[c], numFrames,
                      nativePending_);
}

bool MasterpieceProcessor::prerenderPairs(int pairs, int numFrames) {
  prePairs_ = 0;
  raiseFrames_ = -1;
  const int perPair = unenclosedBus_ + 1 + rankEq_.groupBuses();
  if (pairs <= 1 || pairs > pairsPrepared_ || numFrames > pairPlanes_.getNumSamples() ||
      2 * pairs * perPair > pairPlanes_.getNumChannels())
    return false;
  leadBoxes(numFrames);
  // What the planes hold is known only while the layout stands.
  const bool skipped = skipNow_;
  skipNow_ = skipQuiet_ && mixBusCapture_ == nullptr;
  if (!skipped || !skipNow_ || quietPerPair_ != perPair || quietFrames_ != numFrames) {
    std::fill(busDirty_.begin(), busDirty_.end(), uint8_t{1});
    std::fill(busQuiet_.begin(), busQuiet_.end(), 0);
    std::fill(pairIdle_.begin(), pairIdle_.end(), uint8_t{0});
    quietPerPair_ = perPair;
    quietFrames_ = numFrames;
  }
  float* const* planes = pairPlanes_.getArrayOfWritePointers();
  for (int s = 0; s < pairs * perPair; ++s) {
    pairBusOuts_[static_cast<size_t>(s)] = planes + 2 * s;
    if (clearAlready(s, perPair)) continue;
    juce::FloatVectorOperations::clear(planes[2 * s], numFrames);
    juce::FloatVectorOperations::clear(planes[2 * s + 1], numFrames);
  }
  renderVoiceBuses(pairBusOuts_.data(), pairs * perPair, 2, numFrames, -1, pairs, 2, 0, perPair);
  prePairs_ = pairs;
  prePerPair_ = perPair;
  return true;
}

void MasterpieceProcessor::leadBoxes(int numFrames) {
  boxesLed_ = false;
#if MP_ENABLE_DSP
  if (numFrames <= 0 || numFrames > maxBlock_ || graph_.engineSwitch.simpleWavOnly ||
      !graph_.engineSwitch.enableEnclosure)
    return;
  for (size_t bus = 0; bus < busEnclosures_.size(); ++bus)
    for (size_t m = 0; m < busEnclosures_[bus].size(); ++m) {
      const auto it = model_.enclosures.find(busEnclosures_[bus][m]);
      if (it != model_.enclosures.end() && !enclosureFilters_[bus][m].empty())
        enclosureFilters_[bus][m][0].lead(it->second, net().shutterFor(it->second), numFrames);
    }
  boxesLed_ = true;
#endif
}

// A pair whose voices prerenderPairs() rendered: its EQ groups into their
// buses, its swell boxes on theirs, all added into dest. What
// renderOneMixBus() does after the voices, on this pair's planes alone, so
// pairs can be finished at once on different threads.
void MasterpieceProcessor::finishPair(juce::AudioBuffer<float>& dest, int pair) {
  const int numCh = juce::jmin(2, dest.getNumChannels());
  const int numFrames = dest.getNumSamples();
  const int numBuses = unenclosedBus_ + 1;
  const int groups = prePerPair_ - numBuses;
  const size_t first = static_cast<size_t>(pair) * static_cast<size_t>(prePerPair_);
  uint8_t* const dirty = busDirty_.data() + pair * voiceSlotsPerPair_;
  if (skipNow_) {
    int* const quiet = busQuiet_.data() + pair * voiceSlotsPerPair_;
    const int enough = static_cast<int>(kQuietSeconds * sampleRate_);
    for (int s = 0; s < prePerPair_; ++s)
      quiet[s] = voices_.voicesListed(pair * prePerPair_ + s) > 0 ? 0 : std::min(quiet[s], enough) + numFrames;
    // A group sounds through its bus.
    for (int g = 0; g < groups; ++g) {
      int& into = quiet[rankEq_.parentOf(g)];
      into = std::min(into, quiet[numBuses + g]);
    }
    bool sounding = false;
    for (int s = 0; s < prePerPair_; ++s) {
      dirty[s] = quiet[s] <= enough ? 1 : 0;
      sounding = sounding || dirty[s] != 0;
    }
    pairIdle_[static_cast<size_t>(pair)] = sounding ? 0 : 1;
    if (!sounding) return;
  }
  const auto idle = [&](int s) { return skipNow_ && dirty[s] == 0; };
  float* const* const* outs = pairBusOuts_.data() + first;
  if (raiseFrames_ >= 0)
    for (int s = 0; s < prePerPair_; ++s)
      for (int c = 0; c < 2 && !idle(s); ++c)
        halfBand_.addInto((pair * voiceSlotsPerPair_ + s) * halfChannels_ + c,
                          halfBusOuts_[first + static_cast<size_t>(s)][c], raiseFrames_, outs[s][c], numFrames,
                          nativePending_);
#if MP_ENABLE_DSP
  const bool enclosuresActive = !graph_.engineSwitch.simpleWavOnly && graph_.engineSwitch.enableEnclosure;
  const size_t enclosureSlot = static_cast<size_t>(std::clamp(pair, 0, kEnclosureFilterSlots - 1));
#endif
  for (int g = 0; g < groups; ++g) {
    if (idle(numBuses + g)) continue;
    float* const* planes = outs[numBuses + g];
    rankEq_.process(g, pair, planes, 2, numFrames);
    float* const* into = outs[rankEq_.parentOf(g)];
    for (int ch = 0; ch < 2; ++ch) juce::FloatVectorOperations::add(into[ch], planes[ch], numFrames);
  }
  for (int bus = 0; bus < numBuses; ++bus) {
    if (idle(bus)) continue;
    float* const* planes = outs[bus];
#if MP_ENABLE_DSP
    if (enclosuresActive && bus < static_cast<int>(busEnclosures_.size())) {
      juce::dsp::AudioBlock<float> block(planes, 2, static_cast<size_t>(numFrames));
      applyEnclosures(bus, enclosureSlot, block);
    }
#endif
    for (int ch = 0; ch < numCh; ++ch) dest.addFrom(ch, 0, planes[ch], numFrames);
  }
}

void MasterpieceProcessor::finishPairTask(void* job, int k) {
  juce::ScopedNoDenormals noDenormals;
  const auto& j = *static_cast<const PairJob*>(job);
  MasterpieceProcessor& p = *j.self;
  const int i = j.order != nullptr ? j.order[k] : k;
  juce::AudioBuffer<float>& dest = p.pairOut_[static_cast<size_t>(i)];
  juce::AudioBuffer<float> view(dest.getArrayOfWritePointers(), 2, j.numFrames);
  view.clear();
  p.finishPair(view, i);
  // Nothing in it, and no room, correction or filter of its own that could
  // still ring: nothing to add to the output either.
  const auto at = static_cast<size_t>(i);
  bool rings = at < p.busConvolvers_.size() && p.busConvolvers_[at] != nullptr;
  if (j.rooms)
    rings = rings || (at < p.busEq_.size() && p.busEq_[at] != nullptr) ||
            (at < p.busCorrection_.size() && p.busCorrection_[at] != nullptr) ||
            (at < p.busAlign_.size() && p.busAlign_[at] != nullptr) ||
            (at < p.busFilters_.size() && p.busFilters_[at] != nullptr);
  if (p.skipNow_ && p.pairIdle_[at] != 0) {
    if (!rings) return;
    p.pairIdle_[at] = 0;
  }
#if MP_ENABLE_DSP
  if (!p.graph_.engineSwitch.simpleWavOnly && i < static_cast<int>(p.busConvolvers_.size()) &&
      p.busConvolvers_[static_cast<size_t>(i)] != nullptr)
    p.busConvolvers_[static_cast<size_t>(i)]->process(view);
#endif
  if (j.rooms) {
    if (i < static_cast<int>(p.busEq_.size()) && p.busEq_[static_cast<size_t>(i)] != nullptr)
      p.busEq_[static_cast<size_t>(i)]->process(view.getArrayOfWritePointers(), 2, j.numFrames);
    p.correctPair(i, view.getArrayOfWritePointers(), 2, j.numFrames);
    if (i < static_cast<int>(p.busFilters_.size()) && p.busFilters_[static_cast<size_t>(i)] != nullptr)
      p.busFilters_[static_cast<size_t>(i)]->process(view.getArrayOfWritePointers(), 2, j.numFrames);
  }
  if (j.meter) p.meterPair(i, view, j.numFrames);
}

void MasterpieceProcessor::renderOneMixBus(juce::AudioBuffer<float>& dest,
                                           int mixBusFilter) {
  const int numCh = dest.getNumChannels();
  const int numFrames = dest.getNumSamples();
  if (numCh <= 0 || numFrames <= 0) return;
  // Rendered already, with every other pair's, in one job.
  if (prePairs_ > 0 && mixBusFilter >= 0 && mixBusFilter < prePairs_) {
    finishPair(dest, mixBusFilter);
    return;
  }

  const bool enclosuresActive =
#if MP_ENABLE_DSP
      !graph_.engineSwitch.simpleWavOnly && graph_.engineSwitch.enableEnclosure;
#else
      false;
#endif
#if MP_ENABLE_DSP
  // This bus's own swell-box filters (#1007).
  const size_t enclosureSlot =
      static_cast<size_t>(std::clamp(mixBusFilter, 0, kEnclosureFilterSlots - 1));
#endif

  // Without expression there is nothing to separate: render every voice at
  // once and skip the per-enclosure scratch entirely. The same for a block
  // bigger than the host prepared us for, which the scratch cannot hold: the
  // shades are not applied for that block rather than memory being overrun.
  // The ranks with an EQ play into group buses of their own (RankEq.h); with
  // none, there are none, and this is the engine as it was.
  const int groups = rankEq_.groupBuses();
  if (groups == 0 && (!enclosuresActive || busEnclosures_.empty() ||
                      numFrames > busScratch_.getNumSamples() || numCh > busScratch_.getNumChannels())) {
    renderVoicesInto(dest.getArrayOfWritePointers(), numCh, numFrames, -1, mixBusFilter, voiceSlotsPerPair_ - 1);
    return;
  }

  const int numBuses = unenclosedBus_ + 1;
  // Every bus in one go: one pass over the voices and one hand-off to the
  // render threads for the block, where each bus made its own (#356 follow-up).
  const int perBus = busScratchAll_.getNumChannels() / juce::jmax(1, numBuses);
  const int eqPer = eqScratch_.getNumChannels() / RankEq::kMaxGroups;
  const bool groupsFit = groups == 0 || (numCh <= eqPer && numFrames <= eqScratch_.getNumSamples());
  if (numCh <= perBus && numFrames <= busScratchAll_.getNumSamples() &&
      static_cast<int>(busOuts_.size()) >= numBuses + groups && groupsFit) {
    busScratchAll_.clear(0, numFrames);
    float* const* all = busScratchAll_.getArrayOfWritePointers();
    for (int bus = 0; bus < numBuses; ++bus) busOuts_[static_cast<size_t>(bus)] = all + bus * perBus;
    float* const* eq = eqScratch_.getArrayOfWritePointers();
    for (int g = 0; g < groups; ++g) {
      busOuts_[static_cast<size_t>(numBuses + g)] = eq + g * eqPer;
      for (int ch = 0; ch < numCh; ++ch) juce::FloatVectorOperations::clear(eq[g * eqPer + ch], numFrames);
    }
    renderVoiceBuses(busOuts_.data(), numBuses + groups, numCh, numFrames, mixBusFilter, 0, halfChannels_,
                     mixBusFilter < 0 ? 0 : mixBusFilter, numBuses + groups);
    // Each EQ group filtered, with this pair's filter memory, and added into
    // its enclosure bus before the shades act on it.
    for (int g = 0; g < groups; ++g) {
      float* const* planes = busOuts_[static_cast<size_t>(numBuses + g)];
      rankEq_.process(g, mixBusFilter < 0 ? 0 : mixBusFilter, planes, numCh, numFrames);
      float* const* into = busOuts_[static_cast<size_t>(rankEq_.parentOf(g))];
      for (int ch = 0; ch < numCh; ++ch) juce::FloatVectorOperations::add(into[ch], planes[ch], numFrames);
    }
    for (int bus = 0; bus < numBuses; ++bus) {
      float* const* planes = busOuts_[static_cast<size_t>(bus)];
#if MP_ENABLE_DSP
      if (enclosuresActive && bus < static_cast<int>(busEnclosures_.size())) {
        juce::dsp::AudioBlock<float> block(planes, static_cast<size_t>(numCh), static_cast<size_t>(numFrames));
        applyEnclosures(bus, enclosureSlot, block);
      }
#endif
      for (int ch = 0; ch < numCh; ++ch) dest.addFrom(ch, 0, planes[ch], numFrames);
    }
    return;
  }
  // A block bigger than the buses were made for: every voice at once, and the
  // EQ left out of this one block, as the shades are.
  if (groups > 0) {
    renderVoicesInto(dest.getArrayOfWritePointers(), numCh, numFrames, -1, mixBusFilter, voiceSlotsPerPair_ - 1);
    return;
  }
  for (int bus = 0; bus < numBuses; ++bus) {
    busScratch_.clear(0, numFrames);
    renderVoicesInto(busScratch_.getArrayOfWritePointers(), numCh, numFrames, bus, mixBusFilter, bus);

#if MP_ENABLE_DSP
    if (bus < static_cast<int>(busEnclosures_.size())) {
      juce::dsp::AudioBlock<float> block(busScratch_.getArrayOfWritePointers(), static_cast<size_t>(numCh),
                                         static_cast<size_t>(numFrames));
      applyEnclosures(bus, enclosureSlot, block);
    }
#endif

    for (int ch = 0; ch < numCh; ++ch)
      dest.addFrom(ch, 0, busScratch_, ch, 0, numFrames);
  }
}

void MasterpieceProcessor::renderBuses(juce::AudioBuffer<float>& output) {
  const int outCh = output.getNumChannels();
  const int numFrames = output.getNumSamples();
  if (outCh <= 0 || numFrames <= 0) return;

  // A block bigger than the one prepareToPlay was told of is played as blocks
  // of that size. A Jack or PipeWire server can raise its buffer size while
  // the player runs, with no new prepareToPlay, and the scratch the swell
  // boxes, the EQ groups and the rooms render through holds the prepared size
  // only: without this, a bigger block played every enclosed pipe as if the
  // box stood open (#554).
  if (numFrames > maxBlock_) {
    float* const* planes = output.getArrayOfWritePointers();
    for (int start = 0; start < numFrames; start += maxBlock_) {
      juce::AudioBuffer<float> part(planes, outCh, start, std::min(maxBlock_, numFrames - start));
      renderBuses(part);
    }
    return;
  }
  beginStripMeterBlock(numFrames);
  if (outCh == 1 && bothSides_.getNumChannels() == 2) {
    // A device of one channel plays both sides at half level each, as a mono
    // output does: rendered for one channel, a stereo sample is its left.
    juce::AudioBuffer<float> both(bothSides_.getArrayOfWritePointers(), 2, numFrames);
    both.clear();
    renderMixBuses(both, 2, numFrames);
    for (int ch = 0; ch < 2; ++ch) output.addFrom(0, 0, both, ch, 0, numFrames, 0.5f);
  } else {
    renderMixBuses(output, outCh, numFrames);
  }
  takeStripMeters();
}

void MasterpieceProcessor::renderMixBuses(juce::AudioBuffer<float>& output, int outCh, int numFrames) {

  // The voices' frames for this block: the device's, or those that raised to
  // twice the rate give this block's frames with what the last left over.
  // The leftover for the next block is settled at every way out.
  voiceFrames_ = nativeActive_ ? (numFrames - nativePending_ + 1) / 2 : numFrames;
  struct NativeBlock {
    MasterpieceProcessor& p;
    int frames;
    ~NativeBlock() {
      if (p.nativeActive_) p.nativePending_ = 2 * p.voiceFrames_ - (frames - p.nativePending_);
    }
  } nativeBlock{*this, numFrames};
  // One block for the whole callback, whatever the bus count. A render to a
  // file goes the same way as a performance, tails ahead of their blocks
  // included: the same sums in the same order, so the same sound to the bit.
  voices_.beginBlock(voiceFrames_);
  // EQ groups whose EQ was taken away go once their last pipe has stopped.
  if (rankEq_.groupBuses() > 0) rankEq_.beginBlock([this](int bus) { return voices_.voicesOnBus(bus); });
  const juce::int64 w0 = blockLog_.empty() ? 0 : juce::Time::getHighResolutionTicks();
  advanceWind(numFrames);
  advanceTremulants(numFrames);
  advanceEnclosureLevels();
  advanceSway(numFrames);
  // The live levels: handed to the voices only while a fader is down.
  if (liveLevels_.advance(numFrames, sampleRate_))
    voices_.setLiveGains(liveLevels_.rankGains(), liveLevels_.rankCount(), liveLevels_.pairGains(),
                         LiveLevels::kMaxPairs);
  else
    voices_.setLiveGains(nullptr, 0, nullptr, 0);
  advanceLayerLevels(numFrames);
  advancePitchControls();
  advanceHarmonicControls();
  retargetVoicing(numFrames);
  if (!blockLog_.empty())
    blockWindUs_ = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - w0) * 1.0e6;

  const int buses = static_cast<int>(mixBusOrder_.size());
  bool anyBusReverb = false;
#if MP_ENABLE_DSP
  if (!graph_.engineSwitch.simpleWavOnly)
    for (const auto& c : busConvolvers_)
      if (c != nullptr) anyBusReverb = true;
#endif

  // Every pair's voices in one job for the render threads, where a job per
  // pair woke and waited on them once a pair. renderOneMixBus() finishes
  // each pair from it.
  struct PairsDone {
    int& pairs;
    bool& led;
    ~PairsDone() {
      pairs = 0;
      led = false;
    }
  } pairsDone{prePairs_, boxesLed_};
  const bool prerendered = outCh >= 2 && buses > 1 && prerenderPairs(buses, numFrames);
  // And then the pairs themselves at once, each on a thread of its own, when
  // none plays into another and nothing captures them: each into its own
  // buffer, added to the output here, in order.
  const auto finishAtOnce = [&](bool rooms) {
    PairJob job{this, nullptr, numFrames, rooms, true};
    // With a few voices and no room the pairs take a few microseconds here.
    // Waking a thread for each, and waiting for it, made blocks late on a
    // busy computer with nothing playing. A room or a room correction is a
    // convolution for every pair, which the threads share at any time.
    bool convolves = anyBusReverb;
    for (const auto& c : busCorrection_) convolves = convolves || (rooms && c != nullptr);
    voices_.runTasks(buses, &finishPairTask, &job, convolves ? VoiceEngine::kEveryWorker : voices_.voiceHelpers());
  };
  bool pairsAtOnce = prerendered && mixBusCapture_ == nullptr &&
                     static_cast<int>(pairOut_.size()) >= buses && pairOut_.front().getNumSamples() >= numFrames;
  for (int i = 0; pairsAtOnce && i < buses; ++i)
    if ((i < static_cast<int>(sendsInto_.size()) && !sendsInto_[static_cast<size_t>(i)].empty()) ||
        (i < static_cast<int>(busSends_.size()) && busSends_[static_cast<size_t>(i)] != 0))
      pairsAtOnce = false;

  // An output wider than a pair, with buses that name device channels it
  // has: each of those buses is rendered on its own, with its own room, and
  // added to its channels; the others go to the first pair. Without them,
  // below, every bus is summed into the first pair, as on a stereo device.
  if (needsRoutedOutput(outCh) && pairsAtOnce) {
    finishAtOnce(true);
    const bool ordered = static_cast<int>(renderOrder_.size()) == buses;
    for (int k = 0; k < buses; ++k) {
      const int i = ordered ? renderOrder_[static_cast<size_t>(k)] : k;
      if (skipNow_ && pairIdle_[static_cast<size_t>(i)] != 0) continue;
      const juce::AudioBuffer<float> view(pairOut_[static_cast<size_t>(i)].getArrayOfWritePointers(), 2, numFrames);
      addBusToOutput(i, view, output, numFrames);
    }
    return;
  }
  if (needsRoutedOutput(outCh)) {
    if (pairScratch_.getNumSamples() < numFrames) pairScratch_.setSize(2, numFrames, false, false, true);
    const bool ordered = static_cast<int>(renderOrder_.size()) == buses &&
                         static_cast<int>(sendsInto_.size()) == buses && static_cast<int>(sendTap_.size()) == buses;
    // Outputs that play into others go one after the other from their sends
    // on. What comes before, each output's boxes and own EQ groups, needs no
    // other output, so the threads share it here.
    const bool finished = prerendered && mixBusCapture_ == nullptr && voices_.enoughVoicesToShare() &&
                          static_cast<int>(pairOut_.size()) >= buses &&
                          pairOut_.front().getNumSamples() >= numFrames;
    if (finished) {
      PairJob job{this, nullptr, numFrames, false, false};
      voices_.runTasks(
          buses,
          [](void* ctx, int k) {
            juce::ScopedNoDenormals noDenormals;
            const auto& j = *static_cast<const PairJob*>(ctx);
            juce::AudioBuffer<float> view(j.self->pairOut_[static_cast<size_t>(k)].getArrayOfWritePointers(), 2,
                                          j.numFrames);
            view.clear();
            j.self->finishPair(view, k);
          },
          &job, voices_.voiceHelpers());
    }
    for (int k = 0; k < buses; ++k) {
      const int i = ordered ? renderOrder_[static_cast<size_t>(k)] : k;
      const bool captured = mixBusCapture_ != nullptr && i < static_cast<int>(mixBusCapture_->size());
      juce::AudioBuffer<float> pair(pairScratch_.getArrayOfWritePointers(), 2, numFrames);
      juce::AudioBuffer<float>& dest = captured ? (*mixBusCapture_)[static_cast<size_t>(i)] : pair;
      if (finished) {
        for (int ch = 0; ch < 2; ++ch) dest.copyFrom(ch, 0, pairOut_[static_cast<size_t>(i)], ch, 0, numFrames);
      } else {
        dest.clear(0, numFrames);
        renderOneMixBus(dest, buses <= 1 ? -1 : i);
      }
      // What other outputs play into this one, before its room, through its
      // own fader, mute and solo: its own pipes already passed them, and an
      // output made only of what the others send has nothing else (#1188).
      if (ordered && !sendsInto_[static_cast<size_t>(i)].empty()) {
        const float into = liveLevels_.pairGain(i);
        float& was = sendIntoWas_[static_cast<size_t>(juce::jlimit(0, LiveLevels::kMaxPairs - 1, i))];
        for (const auto& [from, gain] : sendsInto_[static_cast<size_t>(i)]) {
          const auto& tap = sendTap_[static_cast<size_t>(from)];
          if (gain <= 0.0f || tap.getNumSamples() < numFrames) continue;
          for (int ch = 0; ch < juce::jmin(dest.getNumChannels(), tap.getNumChannels()); ++ch)
            dest.addFromWithRamp(ch, 0, tap.getReadPointer(ch), numFrames, gain * was, gain * into);
        }
        was = into;
      }
#if MP_ENABLE_DSP
      if (!graph_.engineSwitch.simpleWavOnly && i < static_cast<int>(busConvolvers_.size()) &&
          busConvolvers_[static_cast<size_t>(i)] != nullptr)
        busConvolvers_[static_cast<size_t>(i)]->process(dest);
#endif
      // Kept for the outputs this one plays into, before its own EQ and
      // crossover: each output it feeds filters its own copy.
      if (ordered && busSends_[static_cast<size_t>(i)] != 0) {
        auto& tap = sendTap_[static_cast<size_t>(i)];
        if (tap.getNumSamples() >= numFrames)
          for (int ch = 0; ch < juce::jmin(dest.getNumChannels(), tap.getNumChannels()); ++ch)
            tap.copyFrom(ch, 0, dest, ch, 0, numFrames);
        // Silent on its own output under another's solo, after its sends.
        const size_t k = static_cast<size_t>(juce::jlimit(0, LiveLevels::kMaxPairs - 1, i));
        const float solo = liveLevels_.pairSoloGain(i);
        if (solo != 1.0f || soloWas_[k] != 1.0f)
          for (int ch = 0; ch < dest.getNumChannels(); ++ch) dest.applyGainRamp(ch, 0, numFrames, soloWas_[k], solo);
        soloWas_[k] = solo;
      }
      // The output's own EQ (#1188): its speaker's correction, after what it
      // sends to the others, which have their own; before its meter, which
      // shows what the speaker is given. Null while it is off or flat.
      if (i < static_cast<int>(busEq_.size()) && busEq_[static_cast<size_t>(i)] != nullptr)
        busEq_[static_cast<size_t>(i)]->process(dest.getArrayOfWritePointers(), dest.getNumChannels(), numFrames);
      // Its room correction (#1434), after the EQ, and the delay that keeps
      // it in time with the other pairs' corrections. Null while none is on.
      correctPair(i, dest.getArrayOfWritePointers(), dest.getNumChannels(), numFrames);
      // Its high-pass, low-pass, polarity and delay (#1188): the band its
      // driver is given, so the meter shows that band.
      if (i < static_cast<int>(busFilters_.size()) && busFilters_[static_cast<size_t>(i)] != nullptr)
        busFilters_[static_cast<size_t>(i)]->process(dest.getArrayOfWritePointers(), dest.getNumChannels(),
                                                     numFrames);
      meterPair(i, dest, numFrames);
      // An output with no channels of its own that plays into others is
      // heard through them only.
      const bool sendsOnly = ordered && busSends_[static_cast<size_t>(i)] != 0 &&
                             i < static_cast<int>(busOutputs_.size()) && busOutputs_[static_cast<size_t>(i)].left < 0 &&
                             pluginBusFor(i, outCh) < 0;
      if (!sendsOnly) addBusToOutput(i, dest, output, numFrames);
    }
    return;
  }

  // The first pair of the output: the whole of it on a stereo device.
  juce::AudioBuffer<float> buffer(output.getArrayOfWritePointers(), juce::jmin(2, outCh), numFrames);
  const int numCh = buffer.getNumChannels();

  // The ordinary case, and the default: one mixer bus means no routing axis at
  // all, so nothing is filtered and this is exactly what the engine did before
  // there was a mixer.
  if (buses <= 1 && mixBusCapture_ == nullptr && !anyBusReverb) {
    renderOneMixBus(buffer, -1);
    meterPair(0, buffer, numFrames);
    return;
  }

  // A bus with its own room has to be convolved on its own, which means it
  // needs somewhere of its own to be rendered into. The point of several buses
  // is that they stand in different places — a Positiv on the gallery rail and
  // a Pedal at the back of the case do not share a tail — and one IR over the
  // sum cannot express that.
  if (pairsAtOnce) {
    finishAtOnce(false);
    for (int i = 0; i < buses; ++i)
      for (int ch = 0; ch < numCh; ++ch)
        buffer.addFrom(ch, 0, pairOut_[static_cast<size_t>(i)], ch, 0, numFrames);
    return;
  }

  if (anyBusReverb && mixBusCapture_ == nullptr) {
    if (mixScratch_.getNumChannels() < numCh ||
        mixScratch_.getNumSamples() < numFrames)
      mixScratch_.setSize(numCh, numFrames, false, false, true);

    for (int i = 0; i < buses; ++i) {
      mixScratch_.clear(0, numFrames);
      renderOneMixBus(mixScratch_, buses <= 1 ? -1 : i);
#if MP_ENABLE_DSP
      if (i < static_cast<int>(busConvolvers_.size()) &&
          busConvolvers_[static_cast<size_t>(i)] != nullptr) {
        juce::AudioBuffer<float> view(mixScratch_.getArrayOfWritePointers(),
                                      numCh, numFrames);
        busConvolvers_[static_cast<size_t>(i)]->process(view);
      }
#endif
      meterPair(i, mixScratch_, numFrames);
      for (int ch = 0; ch < numCh; ++ch)
        buffer.addFrom(ch, 0, mixScratch_, ch, 0, numFrames);
    }
    return;
  }

  // Several buses into one output pair. A player who has configured a mixer
  // but is listening in stereo must still hear the whole organ, so the buses
  // are summed rather than the extra ones dropped.
  for (int i = 0; i < buses; ++i) {
    if (mixBusCapture_ == nullptr) {
      // No capture: add straight into the output, which needs no per-bus
      // memory at all. While the strips' meters are on, each bus goes
      // through the pair scratch first, to be measured on its own.
      if (stripMetersNow_ && numCh <= pairScratch_.getNumChannels() && numFrames <= pairScratch_.getNumSamples()) {
        juce::AudioBuffer<float> pair(pairScratch_.getArrayOfWritePointers(), numCh, numFrames);
        pair.clear();
        renderOneMixBus(pair, buses <= 1 ? -1 : i);
        meterPair(i, pair, numFrames);
        for (int ch = 0; ch < numCh; ++ch) buffer.addFrom(ch, 0, pair, ch, 0, numFrames);
        continue;
      }
      renderOneMixBus(buffer, buses <= 1 ? -1 : i);
      continue;
    }
    if (i >= static_cast<int>(mixBusCapture_->size())) break;
    auto& dest = (*mixBusCapture_)[static_cast<size_t>(i)];
    dest.clear(0, numFrames);
    renderOneMixBus(dest, buses <= 1 ? -1 : i);
#if MP_ENABLE_DSP
    // The bus's own room belongs to the bus signal, so a captured bus carries
    // it. Only the MASTER convolver is downstream of this.
    if (!graph_.engineSwitch.simpleWavOnly &&
        i < static_cast<int>(busConvolvers_.size()) &&
        busConvolvers_[static_cast<size_t>(i)] != nullptr)
      busConvolvers_[static_cast<size_t>(i)]->process(dest);
#endif
    meterPair(i, dest, numFrames);
    // Summed into the output as well, so capturing does not change what the
    // callback produces.
    for (int ch = 0; ch < numCh && ch < dest.getNumChannels(); ++ch)
      buffer.addFrom(ch, 0, dest, ch, 0, numFrames);
  }
}


void MasterpieceProcessor::handleMidi(const juce::MidiBuffer& midi, int numSamples) {
  // Two sources, one path. The host hands us a merged buffer with no device in
  // it; the per-device callbacks hand us the same messages tagged. Whichever a
  // message arrives by, it is handled identically below — the tag is only ever
  // an extra thing the mapping is allowed to match on.
  // A clock for debouncing. Block-resolution is plenty: contacts chatter over
  // milliseconds and a block is a few.
  blockTimeMs_ += 1000.0 * static_cast<double>(numSamples) / (sampleRate_ > 0.0 ? sampleRate_ : 48000.0);
  // A chord that has settled: its top and bottom keys take the melody and
  // bass couplers now.
  if (!extremesDue_.empty()) settleExtremes();
  learnHeldKeys();
  if (blockTimeMs_ >= nextCoupledKeysMs_ && showPlayedKeys_.load(std::memory_order_relaxed)) updateCoupledKeys();
  midiScratch_.clear();
  midiOffsets_.clear();
  for (const auto meta : midi) {
    midiScratch_.emplace_back(MidiDeviceMap::kAnyDevice, meta.getMessage());
    midiOffsets_.push_back(meta.samplePosition);
  }
  drainTaggedMidi(midiScratch_);
  midiOffsets_.resize(midiScratch_.size(), 0);
  if (!midiScratch_.empty())
    midiInCount_.fetch_add(static_cast<uint32_t>(midiScratch_.size()), std::memory_order_relaxed);
  if (midiWatch_.on())
    for (const auto& [deviceId, msg] : midiScratch_) midiWatch_.add(msg, deviceId, false);
  // One keyboard playing the whole organ (#358): its notes become the split
  // keyboard's, which the mapping below sends to the manuals.
  split_.process(midiScratch_, midiOffsets_, blockTimeMs_);
  // Console input reaches the recorder here: it is not in the host's buffer,
  // which is all the recorder saw.
  // The console's own recorder buttons are not part of the performance: a
  // take that held its Record press would press it again when played. The
  // learned Quit and Power-off buttons stay out for the same reason: a take
  // played back would quit the program or turn the computer off.
  const auto consoleCommand = [this](int deviceId, const juce::MidiMessage& msg) {
    MidiSource source;
    if (msg.isNoteOn()) {
      source.kind = MidiSourceKind::Note;
      source.number = msg.getNoteNumber();
    } else if (msg.isController()) {
      source.kind = MidiSourceKind::ControlChange;
      source.number = msg.getControllerNumber();
    } else if (msg.isProgramChange()) {
      source.kind = MidiSourceKind::ProgramChange;
      source.number = msg.getProgramChangeNumber();
    } else {
      return false;
    }
    source.channel = msg.getChannel();
    source.deviceId = deviceId;
    const auto kind = midiMap_.actionFor(source, 127).kind;
    return kind == MidiTargetKind::RecorderRecord || kind == MidiTargetKind::RecorderPlay ||
           kind == MidiTargetKind::QuitProgram || kind == MidiTargetKind::PowerOffComputer;
  };
  if (recorder_.isRecording())
    for (const auto& [deviceId, msg] : midiScratch_)
      if (deviceId != MidiDeviceMap::kAnyDevice && !consoleCommand(deviceId, msg))
        recorder_.captureLive(msg, deviceId);
  // The archive takes all of it, the host's buffer and the on-screen keys
  // included; a take being played back is added below and stays out.
  if (archiveOn_.load(std::memory_order_relaxed)) {
    for (const auto& [deviceId, msg] : midiScratch_)
      if (!consoleCommand(deviceId, msg)) archive_.capture(msg, deviceId);
  }
  // A take being played back: each event with the console it came from, so it
  // is routed the way it was when it was played. They go in after the split
  // keyboard, which has already had its say over what was recorded.
  const size_t takeFrom = midiScratch_.size();
  // A take with registration of its own sets the switches from it: the
  // console messages that moved them would move them a second time, and a
  // toggling button would put a stop back in.
  const bool ownRegistration = recorder_.hasRegistration();
  for (const auto& e : recordedPlayback_) {
    if (ownRegistration && worksRegistration(e.deviceId, e.message)) continue;
    midiScratch_.emplace_back(e.deviceId, e.message);
    midiOffsets_.push_back(e.offset);
  }
  const size_t takeTo = midiScratch_.size();
  // And Panic's releases last of all, so a note a take puts down in this
  // block is released with the rest.
  for (const auto& m : panicNotes_) {
    midiScratch_.emplace_back(MidiDeviceMap::kAnyDevice, m);
    midiOffsets_.push_back(0);
  }
  split_.retagReplay(midiScratch_);

  // A take stopped with its pedal down: the pedal comes up before its keys do.
  if (recorder_.playbackLetGo() && sustainDown_ && sustainFromTake_) setSustainDown(false);

  keyBatch_ = true;
  net().holdKeySettle(true);
  playSettledContacts();
  for (size_t m = 0; m < midiScratch_.size(); ++m) {
    const int deviceId = midiScratch_[m].first;
    const juce::MidiMessage& msg = midiScratch_[m].second;
    // Keys waiting to settle sound at their own place, before anything else.
    if (keysPending_ && (!msg.isNoteOnOrOff() || midiOffsets_[m] != pendingOffset_)) flushKeys();
    // The voices this message starts begin at its place in the block. A
    // MIDI file played back, or a host's sequence, keeps its timing to the
    // sample this way; at the block's start, every note in a block of 2048
    // frames moved by up to 43 ms.
    eventOffset_ = midiOffsets_[m];

    // A registration move of a take (#1360): the organ's switch itself, at
    // its place among the take's notes.
    if (m >= takeFrom && m < takeTo) {
      uint32_t switchId = 0;
      bool engaged = false;
      if (MidiRecorder::readRegistration(msg, switchId, engaged)) {
        if (model_.switches.count(static_cast<Id>(switchId)) != 0)
          setSwitchEngaged(static_cast<Id>(switchId), engaged);
        continue;
      }
    }

    // Mirror device input in the keyboard state, so drawn manuals and the
    // piano strip light up for an external console exactly as they do for
    // file playback. processNextMidiEvent updates state WITHOUT queueing
    // for injection (unlike noteOn), so this cannot retrigger the note on
    // the next block; host-buffer messages already passed through the state
    // fold above and are skipped. A side benefit: Panic now releases
    // externally held notes too, instead of leaving them ciphering.
    // A note from a device that plays no keyboard lights none either: a
    // Launchpad's pads on channel 1 lit the drawn pedalboard (#942).
    if (deviceId != MidiDeviceMap::kAnyDevice &&
        (!msg.isNoteOnOrOff() || midiMap_.hasChannelBinding(deviceId, msg.getChannel()) ||
         keyboardForChannel(msg.getChannel(), deviceId) != 0))
      keyboardState_.processNextMidiEvent(msg);

    // What kind of message is this, in the terms the map matches on?
    MidiSource source;
    int value = 0;
    if (msg.isNoteOnOrOff()) {
      source.kind = MidiSourceKind::Note;
      source.number = msg.getNoteNumber();
      value = msg.isNoteOn() ? msg.getVelocity() : 0;
    } else if (msg.isController()) {
      source.kind = MidiSourceKind::ControlChange;
      source.number = msg.getControllerNumber();
      value = msg.getControllerValue();
    } else if (msg.isProgramChange()) {
      source.kind = MidiSourceKind::ProgramChange;
      source.number = msg.getProgramChangeNumber();
      value = 127;
    } else if (msg.isSysEx()) {
      // Universal Master Volume, F0 7F device 04 01 lsb msb F7: the volume
      // knob of a control surface such as the SubZero ControlPad (#138). Sets
      // the master fader: full scale is 0 dB, zero is silence, and the steps
      // between are even in dB over the fader's lower 40.
      const uint8_t* d = msg.getSysExData();
      if (msg.getSysExDataSize() == 6 && d[0] == 0x7F && d[2] == 0x04 && d[3] == 0x01) {
        const int v = (d[5] & 0x7F) << 7 | (d[4] & 0x7F);
        const float db = -40.0f * (1.0f - static_cast<float>(v) / 16383.0f);
        const float gain = v == 0 ? 0.0f : juce::Decibels::decibelsToGain(db);
        if (auto* p = apvts_.getParameter("masterGain")) {
          p->setValueNotifyingHost(p->convertTo0to1(gain));
          markMasterGainDirty();
        }
        if (logMidi_.load(std::memory_order_acquire))
          juce::Logger::writeToLog("midi: in  dev=" + juce::String(deviceId) + " master volume " +
                                   juce::String(v) + " -> " +
                                   (v == 0 ? juce::String("silence") : juce::String(db, 1) + " dB"));
        continue;
      }
      // A press each time it arrives: a console piston sent as system
      // exclusive has no release (#138).
      source.kind = MidiSourceKind::SysEx;
      source.number = sysExId(msg.getSysExData(), msg.getSysExDataSize());
      value = 127;
    }
    source.channel = source.kind == MidiSourceKind::SysEx ? 0 : msg.getChannel();
    source.deviceId = deviceId;
    // Where each controller last was, so a learned pedal's ends can be set
    // from its position (#90).
    if (source.kind == MidiSourceKind::ControlChange && source.number >= 0 && source.number < 128) {
      lastController_[static_cast<size_t>(source.number)].store(value + 1, std::memory_order_relaxed);
      if (source.channel >= 1 && source.channel <= 16)
        lastControllerOnChannel_[static_cast<size_t>((source.channel - 1) * 128 + source.number)].store(
            value + 1, std::memory_order_relaxed);
    }
    // RPN and NRPN received (#921): controllers 101/100 or 99/98 choose a
    // parameter on the channel, and Data Entry, controller 6, sets it. The
    // data entry is then the parameter's own message, its number with the
    // value; the controllers that choose it pass on as they are.
    if (source.kind == MidiSourceKind::ControlChange && source.channel >= 1 && source.channel <= 16) {
      auto& p = parameterChoice_[static_cast<size_t>((deviceId >= 0 && deviceId <= 16 ? deviceId : 0) * 16 +
                                                     source.channel - 1)];
      switch (source.number) {
        case 101: p.msb = value; p.registered = true; break;
        case 100: p.lsb = value; p.registered = true; break;
        case 99: p.msb = value; p.registered = false; break;
        case 98: p.lsb = value; p.registered = false; break;
        case 6:
          if (p.msb != 127 || p.lsb != 127) {
            source.kind = p.registered ? MidiSourceKind::Rpn : MidiSourceKind::Nrpn;
            source.number = p.msb << 7 | p.lsb;
          }
          break;
        default: break;
      }
    }
    // Bank Select, controllers 0 and 32, and the program change after it: the
    // program in its bank (#1012). Bank 0 leaves the program its own number.
    if ((source.kind == MidiSourceKind::ControlChange || source.kind == MidiSourceKind::ProgramChange) &&
        source.channel >= 1 && source.channel <= 16) {
      int& bank = programBank_[static_cast<size_t>((deviceId >= 0 && deviceId <= 16 ? deviceId : 0) * 16 +
                                                   source.channel - 1)];
      if (source.kind == MidiSourceKind::ProgramChange)
        source.number = bankedProgram(bank >> 7, bank & 127, source.number);
      else if (source.number == 0)
        bank = (value & 127) << 7 | (bank & 127);
      else if (source.number == 32)
        bank = (bank & ~127) | (value & 127);
    }

    const bool logging = logMidi_.load(std::memory_order_acquire);
    if (logging && source.kind != MidiSourceKind::None)
      juce::Logger::writeToLog(
          "midi: in  dev=" + juce::String(deviceId) + " ch=" +
          juce::String(source.channel) + " " +
          (source.kind == MidiSourceKind::SysEx
               ? "sysex=" + juce::String::toHexString(msg.getRawData(), msg.getRawDataSize()).toUpperCase() +
                     " id=" + juce::String(source.number)
               : juce::String(msg.isNoteOnOrOff()                      ? "note"
                              : source.kind == MidiSourceKind::Rpn  ? "rpn"
                              : source.kind == MidiSourceKind::Nrpn ? "nrpn"
                              : msg.isController()                  ? "cc"
                                                                    : "pc") +
                     "=" + juce::String(source.number) + " val=" + juce::String(value)));

    // A release belongs to whatever took its press. The release of a key the
    // organ received goes to the organ, whatever capture waits now: a key held
    // when a learn starts stops sounding when it is let go. The release of a
    // press a capture took stays the capture's. Every press starts its key
    // afresh, so a release lost on the way cannot hold back a later one.
    const bool isNote = source.kind == MidiSourceKind::Note;
    const size_t takenKey = isNote ? takenIndex(source.channel, source.number) : 0;
    const bool organsRelease = isNote && value <= 0 && !takenNotes_.test(takenKey);
    const bool takenRelease = isNote && value <= 0 && !organsRelease;
    if (isNote) takenNotes_.reset(takenKey);
    // The same for a button that sends a controller, and for the pedal held
    // since before the learn.
    const bool isControl = source.kind == MidiSourceKind::ControlChange;
    const size_t takenControl = isControl ? takenIndex(source.channel, source.number) : 0;
    const bool takenOff = isControl && value <= 0 && takenControllers_.test(takenControl);
    if (isControl) takenControllers_.reset(takenControl);
    const auto takePress = [&] {
      if (isNote && value > 0) takenNotes_.set(takenKey);
      if (isControl && value > 0) takenControllers_.set(takenControl);
    };
    const int from = isControl ? controllerFrom(deviceId, source.channel, source.number, value) : -1;

    // What a capture waiting takes this message for. One at a time; none
    // while a learn already taken waits to be written into the map.
    // A message that keeps coming back, three times or more with under half
    // a second between, is a console's background traffic (#1029): no capture
    // takes it, and it goes where it would with nothing waiting, so the learn
    // waits for the button the player presses.
    lastRecent_ = nullptr;
    const bool repeated = source.kind != MidiSourceKind::None && repeatsQuickly(source, value);
    MidiCapture capture = liveCapture();
    if (repeated && capture != MidiCapture::None) {
      if (logging) juce::Logger::writeToLog("midi:     repeated over and over, not learned");
      capture = MidiCapture::None;
    }
    // A message a capture sees is the player's: the same tab learned for one
    // stop after another starts its count again each time.
    if (capture != MidiCapture::None && lastRecent_ != nullptr) lastRecent_->run = 0;
    const bool listening = capture == MidiCapture::Listen || capture == MidiCapture::ListenPair;

    // The noise filter: while learning, a key is held back until it has been
    // down a quarter second, and one let go sooner is dropped. Listening for
    // an off (#927), a key let go is the off itself.
    const bool pairOff = value <= 0 && capture == MidiCapture::ListenPair &&
                         pairStep_.load(std::memory_order_acquire) == 1;
    if (isNote && !organsRelease && capturesFrom(capture, deviceId) &&
        learnNoiseFilter_.load(std::memory_order_acquire) && !pairOff) {
      holdForLearn(source, value);
      takePress();
      continue;
    }

    // Bank Select, controller 0 or 32, comes just ahead of a program change
    // from a console that sends banks: Listen and Learn take the program
    // change that follows it (#565).
    // So do the controllers that choose a parameter, 98 to 101: they take its
    // data entry (#921).
    const bool bankSelect = source.kind == MidiSourceKind::ControlChange &&
                            (source.number == 0 || source.number == 32 ||
                             (source.number >= 98 && source.number <= 101));

    // Listening for the MIDI window takes the press and keeps it; the
    // release that follows is swallowed too, while still listening. A
    // controller is taken at any value: a console that sends 0 for off sends
    // a real message (#565).
    if (listening && source.kind != MidiSourceKind::None && !organsRelease) {
      if (!bankSelect) hearForListen(source, value);
      takePress();
      continue;
    }

    // Learning consumes the message: a control being mapped must not also
    // fire whatever it used to do. The press is kept here and written into
    // the map on the message thread (serviceMidiRequests).
    if (capture == MidiCapture::MapLearn && source.kind != MidiSourceKind::None && !organsRelease) {
      // Only a press, never a release — otherwise letting go of the key
      // immediately re-learns it to the note-off.
      if (value > 0 && !bankSelect && midiMap_.learnTakes(source)) {
        takeForMapLearn(source);
        takePress();
        continue;
      }
      if (bankSelect || (value == 0 && (!isControl || takenOff))) continue;
    }

    // The release of a press a capture took is the capture's, whether or not
    // the capture still waits: it plays nothing and moves nothing. A pedal
    // learned on its way still reaches its end.
    if (takenRelease || (takenOff && !midiMap_.movesControl(source))) continue;

    const MidiAction mapped = midiMap_.actionFor(source, value, blockTimeMs_, from);
    // The controls of other kinds the same message works (#1654, Keep both).
    auto& cross = crossScratch_;
    const int crossCount =
        midiMap_.crossActions(source, value, cross.data(), static_cast<int>(cross.size()), from, mapped.chatter);
    if ((mapped.valid() || crossCount > 0) && logging)
      juce::Logger::writeToLog("midi:     consumed by a mapping, kind=" +
                               juce::String(static_cast<int>(mapped.kind)) +
                               (crossCount > 0 ? ", and " + juce::String(crossCount) + " more" : juce::String()));
    // Each action works its control. True when the message is spent; false
    // when it still plays a note, as a swell set by note velocities does.
    const auto perform = [&](const MidiAction& action) -> bool {
      switch (action.kind) {
        case MidiTargetKind::Switch: {
          // A button that toggles flips the switch as it is now: a stop a
          // cancel or a piston pushed in draws on the next press, where the
          // button's own memory said it was still out and took one press to
          // agree. A piston on such a button is pressed and let go each time,
          // so every press fires it (#366).
          auto apply = [this](const MidiAction& a) {
            if (a.toggled) {
              const auto sw = model_.switches.find(a.targetId);
              if (sw != model_.switches.end() && !sw->second.latching) {
                setSwitchEngaged(a.targetId, true);
                setSwitchEngaged(a.targetId, false);
              } else {
                setSwitchEngaged(a.targetId, !net().engaged(a.targetId));
              }
              return;
            }
            setSwitchEngaged(a.targetId, a.engage);
          };
          if (!action.idle) apply(action);
          // Every other stop the same button works, each by its own trigger
          // (#551).
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives)
              if (const MidiAction more = midiMap_.switchAction(b, value, from, mapped.chatter); more.valid())
                apply(more);
          if (midiSendsHoldEcho_) holdEchoOf(source);
          return true;
        }
        case MidiTargetKind::ContinuousControl:
          // A program outside a program range leaves its control alone
          // (#925).
          if (action.relative)
            setControlValue(action.targetId,
                            juce::jlimit(0, 127, continuousControlValue(action.targetId) + action.delta));
          else if (action.value >= 0)
            setControlValue(action.targetId, action.value);
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives)
              if (const int v = MidiMap::controlValue(b, source, value); v >= 0) setControlValue(b.targetId, v);
          // A note that sets a swell from its velocity is still a note: a
          // sequencer writes the expression into the notes it plays, and the
          // manual sounds them (#220).
          if (source.kind == MidiSourceKind::Note) return false;
          return true;
        case MidiTargetKind::StepperNext:
          stepperNext();
          return true;
        case MidiTargetKind::StepperPrev:
          stepperPrev();
          return true;
        case MidiTargetKind::StepperFirst:
          stepperFirst();
          return true;
        case MidiTargetKind::StepperOff:
          stepperOff();
          return true;
        case MidiTargetKind::StepperLast:
          stepperLast();
          return true;
        case MidiTargetKind::StepperForward10:
          stepperJump(10);
          return true;
        case MidiTargetKind::DivisionalLevelUp:
          stepDivisionalLevel(1);
          return true;
        case MidiTargetKind::DivisionalLevelDown:
          stepDivisionalLevel(-1);
          return true;
        case MidiTargetKind::StepperBack10:
          stepperJump(-10);
          return true;
        case MidiTargetKind::StepperDigit:
          stepperDigit(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::StepperHundred:
          stepperHundred(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::StepperForward100:
          stepperJump(100);
          return true;
        case MidiTargetKind::StepperBack100:
          stepperJump(-100);
          return true;
        case MidiTargetKind::StepperCurrent:
          stepperGoto(std::max(player_.frame(), 1));
          return true;
        case MidiTargetKind::StepperFrame:
          stepperGoto(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::CrescendoUp:
          gotoCrescendoStep(playerCrescendoStep() + 1);
          return true;
        case MidiTargetKind::CrescendoDown:
          gotoCrescendoStep(playerCrescendoStep() - 1);
          return true;
        case MidiTargetKind::PlayerGeneral:
          pressGeneral(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::PlayerGeneralCancel:
          pressGeneralCancel();
          return true;
        case MidiTargetKind::PlayerReversible:
          pressReversible(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::PlayerScoped:
          pressScoped(static_cast<int>(action.targetId));
          return true;
        case MidiTargetKind::ScopeShow:
          setShowScope(action.toggled ? !showScope() : action.engage);
          return true;
        case MidiTargetKind::ScopeSet:
          setScopeArmed(action.toggled ? !scopeArmed() : action.engage);
          return true;
        case MidiTargetKind::PlayerDivisional:
          // Named by its manual, with no organ loaded: nothing to press.
          if (action.targetId < 0) return true;
          pressDivisional(playerDivisionalDivision(action.targetId),
                          playerDivisionalPiston(action.targetId));
          // The same piston on the other manuals it is learned for (#637).
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives)
              pressDivisional(playerDivisionalDivision(b.targetId), playerDivisionalPiston(b.targetId));
          return true;
        case MidiTargetKind::PlayerDivisionalCancel:
          if (action.targetId < 0) return true;
          pressDivisionalCancel(action.targetId);
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives) pressDivisionalCancel(b.targetId);
          return true;
        case MidiTargetKind::Setter:
          setCaptureMode(action.toggled ? !captureMode() : action.engage);
          return true;
        // On the audio thread, so the file is written later, by the message
        // thread's next save of the global settings.
        case MidiTargetKind::PedalCombinationsCoupled:
          pedalCoupled_.store(action.toggled ? !pedalCoupled_.load() : action.engage);
          globalDirty_.store(true, std::memory_order_release);
          return true;
        case MidiTargetKind::RouteKeyboard:
          routeFromControl(action);
          return true;
        // The console belongs to the editor, and this is the audio thread, so
        // the action is left in a slot for the editor to collect. One slot is
        // enough: these are thumb pistons, pressed at human speed, and
        // dropping the earlier of two presses in the same tick is better than
        // a queue the audio thread has to manage.
        case MidiTargetKind::ConsoleNextPage:
        case MidiTargetKind::ConsolePrevPage:
        case MidiTargetKind::ConsoleNextLayout:
        case MidiTargetKind::ConsoleToggleStopList:
        case MidiTargetKind::ConsoleToggleKeyboard:
        case MidiTargetKind::ConsoleToggleCombinations:
        case MidiTargetKind::TransposeUp:
        case MidiTargetKind::TransposeDown:
        case MidiTargetKind::TemperamentNext:
        case MidiTargetKind::TemperamentPrev:
          pendingConsoleAction_.store(static_cast<int>(action.kind),
                                      std::memory_order_release);
          return true;
        // The EQ's filters are worked out on the message thread, so the
        // preset waits there too: its id, or -1 and -2 for the next and the
        // one before.
        case MidiTargetKind::VoicingEqPreset:
          pendingEqPreset_.store(static_cast<int>(action.targetId), std::memory_order_release);
          return true;
        case MidiTargetKind::VoicingEqPresetNext:
          pendingEqPreset_.store(-1, std::memory_order_release);
          return true;
        case MidiTargetKind::VoicingEqPresetPrev:
          pendingEqPreset_.store(-2, std::memory_order_release);
          return true;
        // A temperament waits for the message thread, as the EQ presets do.
        case MidiTargetKind::Temperament:
          pendingTemperament_.store(action.targetId + 1, std::memory_order_release);
          return true;
        case MidiTargetKind::QuitProgram:
        case MidiTargetKind::PowerOffComputer:
          // Never from a take being played, as the recorder's buttons below.
          if (m < takeFrom || m >= takeTo)
            powerButton(action.kind, action.engage,
                        source.kind == MidiSourceKind::Note || source.kind == MidiSourceKind::ControlChange);
          return true;
        case MidiTargetKind::ScorePageForward:
        case MidiTargetKind::ScorePageBack:
          turnScorePage(action.kind == MidiTargetKind::ScorePageForward);
          return true;
        case MidiTargetKind::ScoreCommand:
          queueScoreCommand(static_cast<int>(action.targetId));
          return true;
        // Raised here, carried out on the message thread. Never from a take
        // being played: a button's press in a take is not the player's.
        case MidiTargetKind::RecorderRecord:
          if (m < takeFrom || m >= takeTo) pendingRecorder_.store(1, std::memory_order_release);
          return true;
        case MidiTargetKind::RecorderPlay:
          if (m < takeFrom || m >= takeTo) pendingRecorder_.store(2, std::memory_order_release);
          return true;
        // A voicing step waits for the message thread, where the Voicing tab
        // changes the voicing too.
        case MidiTargetKind::VoicingLevelDown:
        case MidiTargetKind::VoicingLevelUp:
        case MidiTargetKind::VoicingTuneDown:
        case MidiTargetKind::VoicingTuneUp:
          pendingVoicingStep_.store(static_cast<int>(action.kind), std::memory_order_release);
          return true;
        case MidiTargetKind::RankLevel:
        case MidiTargetKind::DivisionLevel:
        case MidiTargetKind::GroupLevel:
        case MidiTargetKind::PairLevel:
        case MidiTargetKind::MixLevel:
        case MidiTargetKind::ReverbWet:
          if (action.value >= 0) setLiveLevelFromMidi(action.kind, action.targetId, action.value);
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives)
              if (const int v = MidiMap::controlValue(b, source, value); v >= 0)
                setLiveLevelFromMidi(b.targetKind, b.targetId, v);
          return true;
        // A strip's mute or solo, toggled on the press; the live levels'
        // switches are atomics, so the audio thread sets them itself.
        case MidiTargetKind::StripMute:
        case MidiTargetKind::StripSolo:
          toggleStripFromMidi(action.kind, action.targetId);
          return true;
        // GrandOrgue's own panel (#1012). The master volume as the system
        // exclusive master volume sets it: full is 0 dB, nothing is silence,
        // even in dB over the lower 40.
        case MidiTargetKind::MasterVolume:
          if (action.value >= 0) setMasterVolumeFromMidi(action.value);
          return true;
        case MidiTargetKind::VolumeUp:
        case MidiTargetKind::VolumeDown:
          stepMasterVolume(action.kind == MidiTargetKind::VolumeUp ? 1 : -1);
          return true;
        // The metronome runs in this callback, so it is set here; its tempo
        // and beats are kept with the general settings.
        case MidiTargetKind::MetronomeOn:
          metronome_.setEnabled(action.toggled ? !metronome_.enabled() : action.engage);
          return true;
        case MidiTargetKind::MetronomeTempo:
          metronome_.setTempo(juce::jlimit(20.0, 300.0, metronome_.tempo() + static_cast<double>(action.targetId)));
          globalDirty_.store(true, std::memory_order_release);
          return true;
        case MidiTargetKind::MetronomeBeats:
          metronome_.setBeatsPerBar(juce::jlimit(0, 16, metronome_.beatsPerBar() + static_cast<int>(action.targetId)));
          globalDirty_.store(true, std::memory_order_release);
          return true;
        // The pitch and the panic wait for the message thread.
        case MidiTargetKind::PitchStep:
          pendingPitchCents_.fetch_add(static_cast<int>(action.targetId), std::memory_order_acq_rel);
          return true;
        case MidiTargetKind::Panic:
          pendingPanic_.store(true, std::memory_order_release);
          return true;
        case MidiTargetKind::ConsoleDisplay:
        case MidiTargetKind::Keyboard:
        case MidiTargetKind::None:
          return false;
      }
      return false;
    };
    if (mapped.valid() || crossCount > 0) {
      bool spent = mapped.valid() && perform(mapped);
      for (int i = 0; i < crossCount; ++i) spent = perform(cross[static_cast<size_t>(i)]) || spent;
      if (spent) {
        // A key held since before its note was learned still lets go.
        if (isNote && value <= 0) letGoOfKey(deviceId, msg.getChannel(), msg.getNoteNumber(), 0);
        continue;
      }
    } else if (mapped.taken && !(isNote && value <= 0)) {
      // A key pressed too softly for the stop it was learned for, a pedal on
      // its way: the mapping's all the same, and no manual plays it.
      continue;
    }

    // Unmapped messages keep the default behaviour, so an organ is playable
    // the moment it loads rather than only after a mapping session.
    // Which console this key came from, so an assignment can name one.
    noteDeviceId_ = deviceId;
    noteChannel_ = msg.getChannel();
    noteSent_ = msg.isNoteOnOrOff() ? msg.getNoteNumber() : 0;

    // Picking a keyboard takes one key press from a console, and that note
    // does not sound either.
    if (msg.isNoteOn() && deviceId > 0 && capture == MidiCapture::KeyPick) {
      pickedChannel_.store(msg.getChannel(), std::memory_order_release);
      capture_.store(MidiCapture::None, std::memory_order_release);
      takePress();
      continue;
    }

    // Which console plays this channel, for the status line (#1285).
    if (msg.isNoteOn() && deviceId != 0 && msg.getChannel() >= 1 && msg.getChannel() <= 16)
      channelDevice_[static_cast<size_t>(msg.getChannel())].store(deviceId, std::memory_order_relaxed);
    // Learning a manual consumes the key press: the note being used to teach
    // the range must not also sound.
    if (msg.isNoteOn() && capture == MidiCapture::KeyboardLearn) {
      takeKeyboardKey(deviceId, msg.getChannel(), msg.getNoteNumber());
      takePress();
      continue;
    }
    // A mapped rig, for the channels it claims: the binding decides which
    // manual, which note and what velocity. One press can reach more than
    // one manual — a split keyboard does exactly that — so every match is
    // played. A channel no binding claims falls through to the default path
    // below instead: a rig with three of four manuals mapped still plays
    // the fourth, and so do the on-screen keys, which carry no device.
    //
    // Panic's releases let go of whatever the key holds: no row reads them as
    // the press of a contact that closes as its key comes up.
    if (m >= takeTo && msg.isNoteOff()) {
      letGoOfKey(deviceId, msg.getChannel(), msg.getNoteNumber(), msg.getVelocity());
      continue;
    }
    const bool claimed = msg.isNoteOnOrOff() &&
                         midiMap_.hasChannelBinding(deviceId, msg.getChannel());
    if (!claimed && logging && msg.isNoteOnOrOff() &&
        !midiMap_.keyboardBindingsEmpty())
      juce::Logger::writeToLog("midi:     no binding claims this device/channel"
                               " -- the organ's own default assignment");
    if (claimed) {
      const int velocity = msg.isNoteOn() ? msg.getVelocity() : 0;
      if (contactPlays(deviceId, msg.getChannel(), msg.getNoteNumber(), velocity))
        playMappedKey(deviceId, msg.getChannel(), msg.getNoteNumber(), velocity);
      continue;
    }
    if (logging && msg.isNoteOnOrOff())
      juce::Logger::writeToLog("midi:     unmapped default path, keyboard for ch=" +
                               juce::String(msg.getChannel()) + " is " +
                               juce::String(static_cast<int>(
                                   keyboardForChannel(msg.getChannel(), deviceId))));
    // The sustain pedal, when the player has turned it on and nothing is
    // learned for controller 64: a learned one was taken above.
    if (msg.isController() && msg.getControllerNumber() == 64 && sustainPedal()) {
      if (msg.getControllerValue() >= 64) {
        sustainDevice_ = deviceId;
        sustainFromTake_ = m >= takeFrom && m < takeTo;
      }
      setSustainDown(msg.getControllerValue() >= 64);
      continue;
    }
    if (msg.isNoteOn()) {
      const PressId key = noteKey(deviceId, msg.getChannel(), msg.getNoteNumber());
      letGoOfKey(deviceId, msg.getChannel(), msg.getNoteNumber(), 0, &key, 1);
      startNote(msg.getChannel(), msg.getNoteNumber(), msg.getVelocity());
    } else if (msg.isNoteOff()) {
      letGoOfKey(deviceId, msg.getChannel(), msg.getNoteNumber(), msg.getVelocity());
    }
    // All Sound Off, All Notes Off and the mode messages that imply it
    // (120, 123-127) are CHANNEL messages. Releasing every manual on any of
    // them silenced a whole console from one keyboard: some keyboards and
    // encoders send All Notes Off on their own channel as a matter of
    // course, and every other manual's held notes stopped with it (#33).
    //
    // Any other controller moves only what it was learned for, as in
    // GrandOrgue. A control's id is the organ's own number: taken as a CC
    // number, a MIDI file's breath controller swung the Ashton demo's Solo
    // swell and its RPN messages set Nancy's bellows pressure.
    else if (msg.isController() &&
             (msg.getControllerNumber() == 120 || msg.getControllerNumber() >= 123))
      releaseChannel(msg.getChannel(), deviceId);
  }
  flushKeys();
  keyBatch_ = false;
  net().holdKeySettle(false);
  // Voices started from anywhere else -- a stop drawn, a pallet -- begin at
  // the block's start.
  eventOffset_ = 0;
}

void MasterpieceProcessor::playMappedKey(int deviceId, int channel, int note, int velocity) {
  noteDeviceId_ = deviceId;
  noteChannel_ = channel;
  noteSent_ = note;
  keyHits_.clear();
  midiMap_.matchKeyboards(deviceId, channel, note, velocity, -1.0, keyHits_);
  // The test note takes a mapped key as it takes any other (#1057): once for
  // the press, however many manuals the binding sends it to.
  const auto press = std::find_if(keyHits_.begin(), keyHits_.end(), [](const auto& h) { return h.on; });
  if (press != keyHits_.end()) {
    keyPressed(press->midiNote);
    if (testNoteOn_.load(std::memory_order_acquire) && testNoteKeyDown(press->midiNote, press->velocity)) return;
  }
  if (logMidi_.load(std::memory_order_acquire))
    juce::Logger::writeToLog(
        "midi:     mapped rig: " + juce::String(static_cast<int>(keyHits_.size())) +
        " manual(s) matched" +
        (keyHits_.empty() ? " -- NOTHING PLAYS: no binding covers this"
                            " device/channel/note"
                          : ""));
  // Keyed on the manual and the channel: two bindings can send the same note
  // to different manuals and each has to be released on its own, and a manual
  // two channels reach lets go of each press apart.
  const auto pressOf = [&](const MidiMap::KeyHit& hit) {
    return mappedNoteKey(deviceId, channel, hit.keyboardId, hit.midiNote);
  };
  std::array<PressId, 32> playing{};
  size_t count = 0;
  for (const auto& hit : keyHits_)
    if (hit.on && count < playing.size()) playing[count++] = pressOf(hit);
  letGoOfKey(deviceId, channel, note, 0, playing.data(), count);
  for (const auto& hit : keyHits_) {
    if (!hit.on) continue;
    // A GrandOrgue manual's key map moves a device's note to the key it
    // plays, after the transposer, as GrandOrgue does. A short-octave binding
    // has done that already. The note-off finds the press by the key pressed,
    // so a moved note lets go like any other.
    int sounding = transposed(hit.midiNote), played = hit.midiNote;
    if (deviceId != MidiDeviceMap::kAnyDevice && !hit.shortOctave) {
      sounding = mappedKey(hit.keyboardId, sounding);
      played = mappedKey(hit.keyboardId, played);
      if (sounding < 0) continue;
    }
    startNoteOnKeyboard(hit.keyboardId, pressOf(hit), sounding, hit.velocity, played);
  }
}

void MasterpieceProcessor::letGoOfKey(int deviceId, int channel, int note, int velocity, const PressId* playing,
                                      size_t keep) {
  // Found first, let go after: that takes them out of the tables walked.
  std::array<PressId, 64> presses{};
  size_t count = 0;
  const auto find = [&](const auto& held) {
    for (const auto& [key, origin] : held)
      if (origin.device == deviceId && origin.channel == channel && origin.sentNote == note && count < presses.size() &&
          std::find(playing, playing + keep, key) == playing + keep)
        presses[count++] = key;
  };
  find(soundingNotes_);
  find(heldKeySwitchOrigin_);
  find(eventKeyOrigin_);
  for (size_t i = 0; i < count; ++i) keyUp(presses[i], velocity);
}

bool MasterpieceProcessor::contactPlays(int deviceId, int channel, int note, int velocity) {
  const int ms = midiMap_.keyDebounce(deviceId, channel, note);
  if (ms <= 0) return true;
  // The key's own place, or the one that has stood longest.
  Contact* at = contacts_.data();
  for (auto& c : contacts_) {
    if (c.device == deviceId && c.channel == channel && c.note == note) {
      at = &c;
      if (blockTimeMs_ - c.playedMs >= ms) break;
      c.velocity = velocity;
      c.ms = ms;
      c.waiting = (velocity > 0) != c.down;
      contactsWait_ = contactsWait_ || c.waiting;
      return false;
    }
    if (c.playedMs < at->playedMs) at = &c;
  }
  *at = {deviceId, channel, note, velocity > 0, false, velocity, ms, blockTimeMs_};
  return true;
}

void MasterpieceProcessor::playSettledContacts() {
  if (!contactsWait_) return;
  contactsWait_ = false;
  for (auto& c : contacts_) {
    if (!c.waiting) continue;
    if (blockTimeMs_ - c.playedMs < c.ms) {
      contactsWait_ = true;
      continue;
    }
    c.waiting = false;
    c.down = !c.down;
    c.playedMs = blockTimeMs_;
    playMappedKey(c.device, c.channel, c.note, c.velocity);
  }
}

int MasterpieceProcessor::controllerFrom(int deviceId, int channel, int number, int value) {
  const uint32_t key = 1u + (static_cast<uint32_t>(deviceId & 0xffff) << 11 | static_cast<uint32_t>((channel - 1) & 15) << 7 |
                             static_cast<uint32_t>(number & 127));
  // One of four places, the controller's own or the one unmoved longest.
  const size_t first = (key * 0x9E3779B1u) >> 26;
  MovingPlace* at = nullptr;
  for (size_t i = 0; i < 4; ++i) {
    MovingPlace& c = movingControllers_[(first + i) & (movingControllers_.size() - 1)];
    if (c.key == key) {
      at = &c;
      break;
    }
    if (at == nullptr || c.key == 0 || (at->key != 0 && c.way.movedAtMs() < at->way.movedAtMs())) at = &c;
  }
  if (at->key != key) *at = MovingPlace{key, {}};
  return at->way.next(value, blockTimeMs_);
}

void MasterpieceProcessor::releaseKeySwitches() {
  while (!heldKeySwitches_.empty()) {
    const Id switchId = heldKeySwitches_.begin()->second;
    heldKeySwitches_.erase(heldKeySwitches_.begin());
    setSwitchEngaged(switchId, false);
  }
  heldKeySwitchOrigin_.clear();
}

void MasterpieceProcessor::forgetHeldKeys() {
  for (const auto& [key, sent] : keySends_) {
    (void)key;
    sendKey(sent.first, sent.second, 0, false);
  }
  keySends_.clear();
  sustainedKeys_.clear();
  sustainDown_ = false;
  contacts_.fill({});
  contactsWait_ = false;
  for (auto& word : keysDown_) word.store(0, std::memory_order_relaxed);
}

void MasterpieceProcessor::flushKeys() {
  if (!keysPending_) return;
  const int offset = eventOffset_, velocity = palletVelocity_;
  eventOffset_ = pendingOffset_;
  palletVelocity_ = pendingVelocity_;
  keyMoves_ = true;
  net().settleKeys();
  keyMoves_ = false;
  keysPending_ = false;
  eventOffset_ = offset;
  palletVelocity_ = velocity;
  drainNetworkMoves();
}

namespace {

// A file name a person can read, from an organ's own name.
std::string sanitise(const std::string& in) {
  std::string out;
  for (char c : in) {
    if (std::isalnum(static_cast<unsigned char>(c))) out += c;
    else if (c == ' ' || c == '-' || c == '_') out += '-';
    if (out.size() >= 48) break;
  }
  while (!out.empty() && out.back() == '-') out.pop_back();
  return out.empty() ? "organ" : out;
}

// GrandOrgue's fallback, for an organ that declares no id of its own: hash the
// normalised absolute path. Stable while the set stays where it is, which is
// the best a path can do.
std::string pathHash(const juce::File& odf) {
  const auto full = odf.getFullPathName().toLowerCase().toStdString();
  uint64_t h = 1469598103934665603ull;
  for (unsigned char c : full) {
    h ^= c;
    h *= 1099511628211ull;
  }
  char buf[24];
  std::snprintf(buf, sizeof(buf), "p%016llx",
                static_cast<unsigned long long>(h));
  return buf;
}

// What the sample cache is keyed to: the definition's contents and size,
// wherever the file lies (#1106). The same organ opened from its installed
// folder, from another drive or from its packages shares one cache. Eight
// bytes a step, so a 100 MB definition costs a fraction of its parse.
std::string definitionStamp(const juce::File& odf) {
  juce::FileInputStream in(odf);
  // Unreadable here: its path is all that tells it apart.
  if (!in.openedOk()) return odf.getFullPathName().toStdString() + "|" + std::to_string(odf.getSize());
  uint64_t h = 1469598103934665603ull;
  {
    std::vector<char> block(1 << 20);
    for (;;) {
      const int got = in.read(block.data(), static_cast<int>(block.size()));
      if (got <= 0) break;
      int i = 0;
      for (; i + 8 <= got; i += 8) {
        uint64_t w;
        std::memcpy(&w, block.data() + i, 8);
        h = (h ^ w) * 1099511628211ull;
        h ^= h >> 29;
      }
      for (; i < got; ++i) h = (h ^ static_cast<unsigned char>(block[static_cast<size_t>(i)])) * 1099511628211ull;
    }
  }
  char buf[40];
  std::snprintf(buf, sizeof(buf), "definition %016llx", static_cast<unsigned long long>(h));
  return std::string(buf) + "|" + std::to_string(odf.getSize());
}

} // namespace

std::string MasterpieceProcessor::organKey() const {
  if (model_.uniqueOrganId != 0)
    return sanitise(model_.organName) + "-" +
           std::to_string(model_.uniqueOrganId);
  // The same fallback name as organKeyFor, or an organ that declares no name
  // is written under one file and read from another.
  return sanitise(model_.organName.empty()
                      ? loadedOdf_.getFileNameWithoutExtension().toStdString()
                      : model_.organName) +
         "-" + pathHash(loadedOdf_);
}

std::string MasterpieceProcessor::organKeyFor(const juce::File& odf, std::string* name) {
  // Only the header is needed: this does not pay for parsing a 60 000-row
  // Sample table just to find out where the settings live.
  OdfLoader loader;
  OdfLoader::Options opts;
  opts.headerOnly = true;
  OrganModel m;
  OdfDiagnostics d;
  const bool loaded = loader.load(odf.getFullPathName().toStdString(), opts, m, d);
  if (name != nullptr) *name = m.organName;
  if (loaded && m.uniqueOrganId != 0)
    return sanitise(m.organName) + "-" + std::to_string(m.uniqueOrganId);
  return sanitise(m.organName.empty()
                      ? odf.getFileNameWithoutExtension().toStdString()
                      : m.organName) +
         "-" + pathHash(odf);
}

juce::File MasterpieceProcessor::organFileForSaving(
    const juce::String& folder, const juce::String& extension) const {
  if (loadedOdf_.getFullPathName().isEmpty()) return {};
  // Always the organ's own identity, even when a legacy file was read: the
  // point of the migration is that it happens once.
  return mp::dataFolder()
      .getChildFile(folder)
      .getChildFile(juce::String(organKey()) + extension);
}

juce::File MasterpieceProcessor::organFile(const juce::File& odf,
                                          const juce::String& folder,
                                          const juce::String& extension) const {
  if (odf.getFullPathName().isEmpty()) return {};
  // Beside the player's own data, never inside the sample set: writing into a
  // licensed package is not ours to do.
  const auto dir =
      mp::dataFolder()
          .getChildFile(folder);

  // Named by the organ's own identity, so moving or renaming the sample set
  // does not orphan everything the player configured for it.
  const auto key = loadedOdf_ == odf ? organKey() : organKeyFor(odf);
  const auto wanted = dir.getChildFile(juce::String(key) + extension);
  if (wanted.existsAsFile()) return wanted;

  // Files were once named after the ODF's filename. Adopt one if it is there
  // and the new name is not: a player who configured an organ before this
  // should not lose it, and the next save writes the new name.
  const auto legacy =
      dir.getChildFile(odf.getFileNameWithoutExtension() + extension);
  if (legacy.existsAsFile()) return legacy;
  return wanted;
}

juce::File MasterpieceProcessor::midiMapFileFor(const juce::File& odf) const {
  return organFile(odf, "midi", ".mpmidi");
}

// --- MIDI capture -----------------------------------------------------------
// One capture waits at a time. Begun and ended here on the message thread,
// under the audio lock; the audio thread only takes the message, and a learn
// it takes is written into the map by applyTakenCapture().

void MasterpieceProcessor::endCaptureLocked() {
  applyTakenCapture();
  midiMap_.cancelLearn();
  capture_.store(MidiCapture::None, std::memory_order_release);
  keyboardLearn_.store(0, std::memory_order_release);
  keyboardLearnLow_.store(-1, std::memory_order_release);
  for (auto& h : heldForLearn_) h.used = false;
  split_.learn(-1);
}

void MasterpieceProcessor::cancelMidiCapture() {
  const AudioLock audio(*this);
  endCaptureLocked();
}

void MasterpieceProcessor::beginLearn(MidiTargetKind kind, Id targetId, bool latching) {
  if (settingsLock_.closed()) return;
  const AudioLock audio(*this);
  endCaptureLocked();
  midiMap_.beginLearn(kind, targetId, latching);
}

void MasterpieceProcessor::beginLearnAs(MidiTargetKind kind, Id targetId, MidiTrigger trigger) {
  if (settingsLock_.closed()) return;
  const AudioLock audio(*this);
  endCaptureLocked();
  midiMap_.beginLearnAs(kind, targetId, trigger);
}

void MasterpieceProcessor::cancelLearn() {
  const AudioLock audio(*this);
  applyTakenCapture();
  midiMap_.cancelLearn();
}

void MasterpieceProcessor::learnSplitControl(int control) {
  if (control >= 0 && settingsLock_.closed()) return;
  const AudioLock audio(*this);
  endCaptureLocked();
  split_.learn(control);
}

void MasterpieceProcessor::beginKeyboardLearn(Id keyboardId, int row) {
  if (settingsLock_.closed()) return;
  const AudioLock audio(*this);
  endCaptureLocked();
  if (keyboardId == 0) return;
  keyboardLearnRow_ = row;
  keyboardLearnWhole_ = false;
  keyboardLearn_.store(midiKeyboardFor(keyboardId), std::memory_order_release);
  capture_.store(MidiCapture::KeyboardLearn, std::memory_order_release);
}

void MasterpieceProcessor::cancelKeyboardLearn() {
  const AudioLock audio(*this);
  applyTakenCapture();
  if (capture_.load(std::memory_order_acquire) != MidiCapture::KeyboardLearn) return;
  capture_.store(MidiCapture::None, std::memory_order_release);
  keyboardLearn_.store(0, std::memory_order_release);
  keyboardLearnLow_.store(-1, std::memory_order_release);
}

void MasterpieceProcessor::beginKeyPick() {
  const AudioLock audio(*this);
  endCaptureLocked();
  pickedChannel_.store(0, std::memory_order_release);
  capture_.store(MidiCapture::KeyPick, std::memory_order_release);
}

void MasterpieceProcessor::cancelKeyPick() {
  const AudioLock audio(*this);
  if (capture_.load(std::memory_order_acquire) == MidiCapture::KeyPick)
    capture_.store(MidiCapture::None, std::memory_order_release);
}

int MasterpieceProcessor::beginMidiListen() {
  const AudioLock audio(*this);
  endCaptureLocked();
  heardReady_.store(false, std::memory_order_release);
  capture_.store(MidiCapture::Listen, std::memory_order_release);
  return ++midiListen_;
}

int MasterpieceProcessor::beginMidiListenPair() {
  const AudioLock audio(*this);
  endCaptureLocked();
  heardReady_.store(false, std::memory_order_release);
  pairStep_.store(0, std::memory_order_release);
  capture_.store(MidiCapture::ListenPair, std::memory_order_release);
  return ++midiListen_;
}

void MasterpieceProcessor::cancelMidiListen(int which) {
  if (!listenIs(which)) return;
  const AudioLock audio(*this);
  const MidiCapture c = capture_.load(std::memory_order_acquire);
  if (c == MidiCapture::Listen || c == MidiCapture::ListenPair)
    capture_.store(MidiCapture::None, std::memory_order_release);
}

void MasterpieceProcessor::takeForMapLearn(const MidiSource& source) {
  takenSource_ = source;
  takenFor_ = MidiCapture::MapLearn;
  takePending_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::takeKeyboardKey(int deviceId, int channel, int note) {
  if (keyboardLearnLow_.load(std::memory_order_acquire) < 0) {
    // First press: the bottom of the range, and the console and channel it
    // came from. Nothing is committed yet — a player who presses the wrong key
    // can press the right one after the second.
    keyboardLearnDevice_ = deviceId;
    keyboardLearnChannel_ = channel;
    keyboardLearnLowAtMs_ = blockTimeMs_;
    keyboardLearnWhole_ = false;
    keyboardLearnLow_.store(note, std::memory_order_release);
    return;
  }
  // The second key is a key of the same keyboard (#1773): a key of another
  // console made a range of two keyboards.
  if (deviceId != keyboardLearnDevice_ || channel != keyboardLearnChannel_) return;
  if (note == keyboardLearnLow_.load(std::memory_order_acquire)) {
    // The first key again. At once, it is the same press arriving twice, by
    // a second port that carries the keyboard or a key that bounced, which
    // used to end the learn with a one-key range. Pressed again after that,
    // it is the player's answer: the whole keyboard (D#1757).
    if (blockTimeMs_ - keyboardLearnLowAtMs_ < kKeyboardLearnAgainMs) return;
    keyboardLearnWhole_ = true;
  } else {
    keyboardLearnHigh_ = note;
    keyboardLearnWhole_ = false;
  }
  takenFor_ = MidiCapture::KeyboardLearn;
  takePending_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::applyTakenCapture() {
  if (!takePending_.load(std::memory_order_acquire)) return;
  if (takenFor_ == MidiCapture::MapLearn) {
    MidiBinding learned;
    learned.targetKind = midiMap_.learningKind();
    learned.targetId = midiMap_.learningTarget();
    learned.source = takenSource_;
    learned.trigger = midiMap_.learningTrigger();
    // A message that already works controls of other kinds waits for the
    // player: Keep both, Move here or Cancel (#1654).
    if (auto others = askOnLearnConflict_ ? midiMap_.learnDisplaces(takenSource_) : std::vector<MidiBinding>{};
        !others.empty()) {
      learnConflict_ = LearnConflict{learned, std::move(others)};
      midiMap_.cancelLearn();
    } else if (midiMap_.learnFrom(takenSource_)) {
      lastLearned_ = learned;
      ++learnedCount_;
    }
  } else if (const Id keyboard = keyboardLearn_.load(std::memory_order_acquire);
             takenFor_ == MidiCapture::KeyboardLearn && keyboard != 0) {
    const int low = keyboardLearnLow_.load(std::memory_order_acquire);
    MidiMap::KeyboardBinding b;
    b.keyboardId = keyboard;
    b.deviceId = keyboardLearnDevice_;
    b.channel = keyboardLearnChannel_;
    b.lowKey = std::min(low, keyboardLearnHigh_);
    b.highKey = std::max(low, keyboardLearnHigh_);

    // Line the pressed range up with the manual's own compass. A player taking
    // the top two octaves of one keyboard for a short manual wants those keys
    // to play that manual's bottom notes, not to fall off the end of it.
    const auto it = model_.keyboards.find(keyboard);
    const bool compass = it != model_.keyboards.end() && it->second.numKeys > 0;
    if (keyboardLearnWhole_) {
      // The whole keyboard: the manual's own compass, each key its own note,
      // or every key of the channel when the organ states no compass.
      b.lowKey = compass ? it->second.firstMidiNote : 0;
      b.highKey = compass ? it->second.firstMidiNote + it->second.numKeys - 1 : 127;
      b.transpose = 0;
    } else if (compass) {
      b.transpose = it->second.firstMidiNote - b.lowKey;
    }
    keyboardLearnWhole_ = false;

    // The row the player selected is filled, and keeps its velocity, debounce
    // and short octave (#565); with none, the learned row is the manual's only.
    if (const auto* old = midiMap_.keyboardBindingAt(keyboard, keyboardLearnRow_)) {
      b.lowVelocity = old->lowVelocity;
      b.highVelocity = old->highVelocity;
      b.ignoreVelocity = old->ignoreVelocity;
      b.shortOctave = old->shortOctave;
      b.debounceMs = old->debounceMs;
      midiMap_.replaceKeyboardBinding(keyboard, keyboardLearnRow_, b);
    } else {
      midiMap_.removeKeyboardBindingsFor(keyboard);
      midiMap_.addKeyboardBinding(b);
    }
    // The rows as they are now are the player's own, a manual a piston moved
    // included: saved, and not taken back by a cancel.
    keepRouting();
    keyboardLearn_.store(0, std::memory_order_release);
    keyboardLearnLow_.store(-1, std::memory_order_release);
    capture_.store(MidiCapture::None, std::memory_order_release);
  }
  takenFor_ = MidiCapture::None;
  // The lamps are matched to the map's rows by place: they start over.
  pistonLamps_.clear();
  midiMapDirty_.store(true, std::memory_order_release);
  takePending_.store(false, std::memory_order_release);
}

void MasterpieceProcessor::resolveLearnConflict(LearnChoice choice) {
  if (!learnConflict_) return;
  const LearnConflict conflict = std::move(*learnConflict_);
  learnConflict_.reset();
  if (choice == LearnChoice::Cancel) return;
  {
    const AudioLock audio(*this);
    const MidiBinding& b = conflict.learned;
    midiMap_.beginLearnAs(b.targetKind, b.targetId, b.trigger);
    if (midiMap_.learnFrom(b.source, choice == LearnChoice::KeepBoth)) {
      lastLearned_ = b;
      ++learnedCount_;
    }
    midiMap_.cancelLearn();
    pistonLamps_.clear();
    midiMapDirty_.store(true, std::memory_order_release);
  }
}

std::vector<MidiBinding> MasterpieceProcessor::bindingConflicts(MidiTargetKind kind, Id id,
                                                                const std::vector<MidiBinding>& rows) const {
  return midiMap_.conflictsFor(kind, id, rows);
}

bool MasterpieceProcessor::repeatsQuickly(const MidiSource& source, int value) {
  uint64_t key = static_cast<uint64_t>(source.kind) << 56 ^ static_cast<uint64_t>(source.channel & 31) << 48 ^
                 static_cast<uint64_t>(static_cast<uint32_t>(source.number)) << 16 ^
                 static_cast<uint64_t>(source.deviceId & 255) << 8 ^ static_cast<uint64_t>(value & 255);
  key = key * 0x9E3779B97F4A7C15ull;
  key ^= key >> 29;
  if (key == 0) key = 1;
  // Four slots from the hash; the one with the same key, or the oldest.
  const size_t first = static_cast<size_t>(key >> 58);
  RecentMessage* slot = nullptr;
  for (size_t i = 0; i < 4; ++i) {
    RecentMessage& r = recentMessages_[(first + i) & (recentMessages_.size() - 1)];
    if (r.key == key) {
      slot = &r;
      break;
    }
    if (slot == nullptr || r.key == 0 || (slot->key != 0 && r.atMs < slot->atMs)) slot = &r;
  }
  // How many times in a row it came, each under kRepeatMs after the last.
  const bool soon = slot->key == key && blockTimeMs_ - slot->atMs < kRepeatMs;
  const int run = soon ? slot->run + 1 : 1;
  *slot = {key, blockTimeMs_, run};
  lastRecent_ = slot;
  return run >= kRepeatRun;
}

void MasterpieceProcessor::holdForLearn(const MidiSource& source, int value) {
  const auto same = [&source](const HeldForLearn& h) {
    return h.used && h.source.deviceId == source.deviceId && h.source.channel == source.channel &&
           h.source.number == source.number;
  };
  if (value == 0) {
    for (auto& h : heldForLearn_)
      if (same(h)) h.used = false;
    return;
  }
  HeldForLearn* slot = nullptr;
  for (auto& h : heldForLearn_)
    if (same(h)) slot = &h;
  for (auto& h : heldForLearn_)
    if (slot == nullptr && !h.used) slot = &h;
  if (slot == nullptr) return;  // sixteen keys down at once is not a learn
  *slot = {true, source, value, blockTimeMs_};
}

void MasterpieceProcessor::learnHeldKeys() {
  const HeldForLearn* first = nullptr;
  for (const auto& h : heldForLearn_)
    if (h.used && blockTimeMs_ - h.sinceMs >= kLearnHoldMs && (first == nullptr || h.sinceMs < first->sinceMs))
      first = &h;
  if (first == nullptr) {
    // Nothing learning any more: what was held is forgotten.
    if (!learningFrom(1))
      for (auto& h : heldForLearn_) h.used = false;
    return;
  }
  const HeldForLearn chosen = *first;
  for (auto& h : heldForLearn_) h.used = false;
  if (learningFrom(chosen.source.deviceId)) learnFromPress(chosen.source, chosen.value);
}

// The MIDI window's Listen takes a message. A press, or a controller at any
// value; and listening for a pair (#927), the off that follows, which may be
// a release. The on sent again is passed over.
void MasterpieceProcessor::hearForListen(const MidiSource& source, int value) {
  const bool pair = capture_.load(std::memory_order_acquire) == MidiCapture::ListenPair;
  if (pair && pairStep_.load(std::memory_order_relaxed) == 1) {
    if (source == heard_ && value == heardValue_) return;
    heardOff_ = source;
    heardOffValue_ = value;
    pairStep_.store(2, std::memory_order_release);
  } else {
    if (value <= 0 && source.kind != MidiSourceKind::ControlChange &&
        source.kind != MidiSourceKind::Rpn && source.kind != MidiSourceKind::Nrpn)
      return;
    heard_ = source;
    heardValue_ = value;
    if (pair) {
      pairStep_.store(1, std::memory_order_release);
      return;
    }
  }
  capture_.store(MidiCapture::None, std::memory_order_release);
  heardReady_.store(true, std::memory_order_release);
}

// What a press held through the noise filter does to the capture waiting.
void MasterpieceProcessor::learnFromPress(const MidiSource& source, int value) {
  switch (liveCapture()) {
    case MidiCapture::Listen:
    case MidiCapture::ListenPair:
      hearForListen(source, value);
      return;
    case MidiCapture::MapLearn:
      if (midiMap_.learnTakes(source)) takeForMapLearn(source);
      return;
    case MidiCapture::KeyPick:
      if (source.deviceId > 0) {
        pickedChannel_.store(source.channel, std::memory_order_release);
        capture_.store(MidiCapture::None, std::memory_order_release);
      }
      return;
    case MidiCapture::KeyboardLearn:
      takeKeyboardKey(source.deviceId, source.channel, source.number);
      return;
    case MidiCapture::None:
      return;
  }
}

int MasterpieceProcessor::registerOwnMidiInput(const juce::String& name) {
  const int id = registerMidiDevice(name);
  ownInputs_.addIfNotAlreadyThere(name);
  if (id > 0 && id < kMaxMutedDevices)
    deviceMuted_[static_cast<size_t>(id)].store(inputsOff_.contains(name), std::memory_order_release);
  return id;
}

void MasterpieceProcessor::readMidiInputSwitches() {
  const auto f = globalSettingsFile();
  if (!f.existsAsFile()) return;
  for (const auto& line : juce::StringArray::fromLines(f.loadFileAsString()))
    if (line.startsWith("midiinputoff ")) {
      const auto name = line.fromFirstOccurrenceOf(" ", false, false).trim();
      if (name.isNotEmpty()) inputsOff_.addIfNotAlreadyThere(name);
    }
}

void MasterpieceProcessor::setMidiInputEnabled(const juce::String& name, bool on) {
  if (midiInputEnabled(name) == on) return;
  if (on) inputsOff_.removeString(name);
  else inputsOff_.add(name);
  const int id = midiMap_.devices().lookup(name.toStdString());
  if (id > 0 && id < kMaxMutedDevices)
    deviceMuted_[static_cast<size_t>(id)].store(!on, std::memory_order_release);
  // Its releases do not arrive any more.
  if (!on) releaseDevice(id);
  writeGlobalFile();
}

void MasterpieceProcessor::releaseDevice(int deviceId) {
  if (deviceId <= 0) return;
  const AudioLock audio(*this);
  // A press still in the queue would sound after this.
  const uint32_t write = midiWrite_.load(std::memory_order_acquire);
  if (write - midiRead_ > kMidiQueueSize) midiRead_ = write - kMidiQueueSize;
  for (uint32_t i = midiRead_; i != write; ++i) {
    TaggedMidi& t = midiQueue_[i % kMidiQueueSize];
    if (t.ready.load(std::memory_order_acquire) == i + 1 && t.deviceId == deviceId && t.size == 3 &&
        (t.bytes[0] & 0xf0) == 0x90 && t.bytes[2] != 0)
      t.size = 0;
  }
  // A load has let go of every key, and is building what would play them.
  if (engineSuspended_.load()) return;
  const auto lift = [&](const auto& held) {
    for (const auto& [key, h] : held) {
      (void)key;
      if (h.device == deviceId && h.channel >= 1 && h.channel <= 16)
        keyboardState_.processNextMidiEvent(juce::MidiMessage::noteOff(h.channel, h.sentNote));
    }
  };
  lift(soundingNotes_);
  lift(eventKeyOrigin_);
  for (int channel = 1; channel <= 16; ++channel) releaseChannel(channel, deviceId);
  if (sustainDown_ && sustainDevice_ == deviceId) setSustainDown(false);
}

void MasterpieceProcessor::pushMidi(int deviceId, const juce::MidiMessage& msg) {
  if (deviceId > 0 && deviceId < kMaxMutedDevices &&
      deviceMuted_[static_cast<size_t>(deviceId)].load(std::memory_order_acquire))
    return;
  // Up to the slot's fixed size, system exclusive included: consoles send
  // their pistons that way, and dropping it here left every SysEx mapping deaf
  // to a real console (#210). A longer message is no piston, and copying an
  // unbounded one would mean allocating on a MIDI thread.
  const int size = msg.getRawDataSize();
  if (size <= 0 || size > kTaggedMidiBytes) return;

  const uint32_t index = midiWrite_.fetch_add(1, std::memory_order_acq_rel);
  TaggedMidi& t = midiQueue_[index % kMidiQueueSize];
  t.deviceId = deviceId;
  t.size = size;
  const auto* raw = msg.getRawData();
  for (int i = 0; i < size; ++i) t.bytes[i] = raw[i];
  // Published last: until this store the reader leaves the slot alone.
  t.ready.store(index + 1, std::memory_order_release);
}

void MasterpieceProcessor::drainTaggedMidi(
    std::vector<std::pair<int, juce::MidiMessage>>& out) {
  const uint32_t write = midiWrite_.load(std::memory_order_acquire);
  // Overrun: the queue wrapped past the reader. Skip to what is still there
  // rather than replaying stale bytes — a lost message is recoverable, a note
  // that never ends is not.
  if (write - midiRead_ > kMidiQueueSize) midiRead_ = write - kMidiQueueSize;
  const uint32_t stale = midiStale_.load(std::memory_order_acquire);
  const size_t first = out.size();
  size_t old = 0;
  while (midiRead_ != write) {
    const TaggedMidi& t = midiQueue_[midiRead_ % kMidiQueueSize];
    // Claimed but not yet written: stop here and take it next block, in
    // order, rather than reading a half-filled slot.
    if (t.ready.load(std::memory_order_acquire) != midiRead_ + 1) break;
    const bool before = static_cast<int32_t>(stale - midiRead_) > 0;
    ++midiRead_;
    if (t.size <= 0) continue;
    out.emplace_back(t.deviceId, juce::MidiMessage(t.bytes, t.size));
    if (before) ++old;
  }
  if (old > 0) dropPassedNotes(out, first, old);
}

void MasterpieceProcessor::dropPassedNotes(std::vector<std::pair<int, juce::MidiMessage>>& out, size_t first,
                                           size_t count) const {
  // From the last back: a press with its release after it is over. A note
  // learned for a stop or a piston still works it, as a controller does, and
  // a key held down all the while plays.
  std::bitset<16 * 128> over;
  for (size_t i = first + count; i-- > first;) {
    auto& [deviceId, msg] = out[i];
    if (!msg.isNoteOnOrOff()) continue;
    const size_t key = takenIndex(msg.getChannel(), msg.getNoteNumber());
    if (!msg.isNoteOn()) {
      over.set(key);
      continue;
    }
    if (!over.test(key)) continue;
    MidiSource source;
    source.kind = MidiSourceKind::Note;
    source.channel = msg.getChannel();
    source.number = msg.getNoteNumber();
    source.deviceId = deviceId;
    const MidiAction mapped = midiMap_.actionFor(source, msg.getVelocity());
    if (!mapped.valid() && !mapped.taken) msg = juce::MidiMessage::noteOff(msg.getChannel(), msg.getNoteNumber());
  }
}

juce::File MasterpieceProcessor::settingsFileFor(const juce::File& odf) const {
  return organFile(odf, "organs", ".mporgan");
}

void MasterpieceProcessor::mirrorSimpleWavParameter() {
  auto* p = apvts_.getParameter("simpleWavOnly");
  if (p == nullptr) return;
  const float value = graph_.engineSwitch.simpleWavOnly ? 1.0f : 0.0f;
  if (p->getValue() != value) p->setValueNotifyingHost(value);
}

juce::String MasterpieceProcessor::settingsBody() const {
  const auto& sw = graph_.engineSwitch;
  juce::String text;
  // A bit width rather than an enum ordinal, so the file stays readable
  // and a width added later does not renumber the existing ones.
  text << "storage "
       << (samples_.storage() == SampleStorage::Int16   ? 16
           : samples_.storage() == SampleStorage::Int20 ? 20
           : samples_.storage() == SampleStorage::Int24 ? 24
                                                        : 32)
       << "\n";
  text << "mono " << (samples_.loadMono() ? 1 : 0) << "\n";
  text << "monopedal " << (monoPedal_ ? 1 : 0) << "\n";
  // 1 medium, 2 light, 3 high, 4 max: 1 is what compression was before
  // there were levels.
  text << "compress " << (!samples_.codeSamples() ? 0 : compressSetting(samples_.codeLevel(), samples_.codeLossy())) << "\n";
  text << "programcouplers " << (programCouplers_ ? 1 : 0) << "\n";
  text << "basscouplers " << (bassCouplers_ ? 1 : 0) << "\n";
  if (bassTop_.load() > 0) text << "bassrange " << bassTop_.load() << "\n";
  if (pedalManual_.load() != 0) text << "pedalmanual " << pedalManual_.load() << "\n";
  for (int i = 0; i < divisionLinkCount_; ++i)
    text << "linkeddivisions " << divisionLinks_[static_cast<size_t>(i)].first << " "
         << divisionLinks_[static_cast<size_t>(i)].second << "\n";
  text << "releases " << static_cast<int>(samples_.releaseChoice()) << "\n";
  text << "releaselength " << samples_.releaseMaxMs() << "\n";
  text << "shortreleases " << (samples_.shortReleases() ? 1 : 0) << "\n";
  text << "releasecutoff " << releaseCutoffDb_ << "\n";
  if (shortNoteRelease_ != ShortNoteRelease::Recorded)
    text << "releaseshortgain " << static_cast<int>(shortNoteRelease_) << "\n";
  if (releaseTailMs() > 0) text << "releasetail " << releaseTailMs() << "\n";
  if (releaseXfadeMinMs_ > 0) text << "releasexfademin " << releaseXfadeMinMs_ << "\n";
  if (releaseCurve_ > 0) text << "releasecurve " << releaseCurve_ << "\n";
  // The room this organ is played in: kept with the organ, the path last
  // because it can hold spaces.
  text << "reverb " << (convolver_.enabled() ? 1 : 0) << " " << juce::String(convolver_.mix(), 3) << " "
       << (roomAway().isNotEmpty() ? roomAway() : convolver_.impulseResponseFile().getFullPathName()) << "\n";
  text << "rate " << juce::String(samples_.loadSampleRate(), 0) << "\n";
  text << "stream " << (samples_.streamReleases() ? 1 : 0) << "\n";
  text << "streamhead " << juce::String(samples_.streamHeadFrames()) << "\n";
  text << "streamheadpct " << samples_.streamHeadPercent() << "\n";
  text << "releasebuffer " << juce::String(releaseBufferSeconds_, 2) << "\n";
  text << "preload " << juce::String(preloadHead_) << "\n";
  if (organRootOverride_.getFullPathName().isNotEmpty())
    text << "root " << organRootOverride_.getFullPathName() << "\n";
  text << "simple " << (sw.simpleWavOnly ? 1 : 0) << "\n";
  text << "wind " << (sw.enableWindModel ? 1 : 0) << "\n";
  text << "bellows " << (sw.enableBellowsBoard ? 1 : 0) << "\n";
  text << "tremulant " << (sw.enableTremulant ? 1 : 0) << "\n";
  text << "enclosure " << (sw.enableEnclosure ? 1 : 0) << "\n";
  text << "voicing " << (sw.enableVoicing ? 1 : 0) << "\n";
  text << "originalpitch " << (sw.playAtOriginalOrganPitch ? 1 : 0) << "\n";
  if (const auto* g = apvts_.getRawParameterValue("masterGain"))
    text << "gain " << juce::String(g->load(), 4) << "\n";

  return text;
}

bool MasterpieceProcessor::isMixerKey(const juce::String& key) {
  return key == "buses" || key == "busname" || key == "defaultroute" || key == "busir" || key == "buseq" || key == "busfilt" || key == "buscorr" || key == "eqprofile" || key == "busprofile" || key == "livepair" || key == "groups" || key == "groupname";
}

juce::String MasterpieceProcessor::mixerLines() const {
  juce::String text;
  // The machine's mixer: outputs, their rooms, EQ and crossovers, speaker groups and
  // the default destination, written to the global file whenever they change
  // and read from there alone. An output is the player's audio hardware, the
  // same whichever organ is loaded, so a new set plays through it with no
  // setup. Routes name rank ids, which mean nothing outside the organ that
  // declared them, and are written per organ in saveSettings.
  //
  // One line each, replacing wholesale rather than accumulating: a per-line
  // encoding has to define what a second `bus 1` means, and every answer to
  // that is a way to end up with duplicates.
  if (!mixer_.buses.empty()) {
    text << "buses";
    // "2m:4,5" is pair 2 in mono on channels 5 and 6. A file from before
    // reads "2m" as 2.
    // "2:2,3>1" also plays into output 1; "2:2,3>1@-6" at -6 dB.
    for (const auto& b : mixer_.buses) {
      text << " " << b.id.value << (b.mono ? "m" : "") << ":";
      for (size_t i = 0; i < b.deviceChannels.size(); ++i)
        text << (i ? "," : "") << b.deviceChannels[i];
      for (size_t i = 0; i < b.sends.size(); ++i) {
        text << (i ? "," : ">") << b.sends[i];
        if (const float db = b.sendLevelDb(b.sends[i]); db != 0.0f) text << "@" << juce::String(db, 1);
      }
    }
    text << "\n";
  }
  // An output's name, last on its line because it can hold spaces.
  for (const auto& b : mixer_.buses)
    if (!b.name.empty()) text << "busname " << b.id.value << " " << juce::String::fromUTF8(b.name.c_str()) << "\n";
  // Where the ranks with no route of their own play, on every organ.
  if (const int* g = std::get_if<int>(&mixer_.defaultDest))
    text << "defaultroute group " << *g << "\n";
  else if (const int bus = std::get<BusId>(mixer_.defaultDest).value; bus != 1)
    text << "defaultroute bus " << bus << "\n";
  // A bus's own room. One line per bus rather than a single packed line,
  // because a path can contain anything including spaces, so it has to be last
  // on its line.
  {
    std::vector<int> withReverb;
    for (const auto& [busId, r] : mixer_.busReverb)
      if (!r.irFile.empty()) withReverb.push_back(busId);
    std::sort(withReverb.begin(), withReverb.end());
    for (int busId : withReverb) {
      const auto& r = mixer_.busReverb.at(busId);
      text << "busir " << busId << " " << (r.enabled ? 1 : 0) << " "
           << juce::String(r.mix, 3) << " " << juce::String(r.irFile) << "\n";
    }
  }
  // EQ profiles (#1463): "eqprofile <the voicing EQ's line> | <name>", the
  // name last because it can hold anything; "busprofile <busId> <name>", the
  // profile a pair follows. The pair's own buseq line holds the same EQ.
  for (const auto& [name, eq] : mixer_.eqProfiles)
    text << "eqprofile " << eq.toLine() << " | " << juce::String::fromUTF8(name.c_str()) << "\n";
  {
    std::vector<int> ids;
    for (const auto& [busId, name] : mixer_.busProfile) ids.push_back(busId);
    std::sort(ids.begin(), ids.end());
    for (int busId : ids)
      text << "busprofile " << busId << " " << juce::String::fromUTF8(mixer_.busProfile.at(busId).c_str()) << "\n";
  }
  // A pair's room correction (#1434): "buscorr <busId> <on> <level dB>
  // <path...>", the path last because it can hold spaces.
  {
    std::vector<int> ids;
    for (const auto& [busId, c] : mixer_.busCorrection)
      if (!c.file.empty()) ids.push_back(busId);
    std::sort(ids.begin(), ids.end());
    for (int busId : ids) {
      const auto& c = mixer_.busCorrection.at(busId);
      text << "buscorr " << busId << " " << (c.on ? 1 : 0) << " " << juce::String(c.levelDb, 2) << " "
           << juce::String::fromUTF8(c.file.c_str()) << "\n";
    }
  }
  // The outputs' faders not at full (#1197): "livepair <place from 1> <value>".
  for (int i = 0; i < LiveLevels::kMaxPairs; ++i)
    if (const int v = liveLevels_.pair(i); v != LiveLevels::kFull) text << "livepair " << i + 1 << " " << v << "\n";
  // An output's EQ and filters (#1188): "buseq <busId> <the voicing EQ's
  // line>"; "busfilt <busId> <high-pass Hz> <type> <low-pass Hz> <type>
  // <delay ms> <invert>", a frequency of 0 off, the types 0-3 as
  // BusFilters::Type.
  {
    std::vector<int> ids;
    for (const auto& [busId, e] : mixer_.busEq)
      if (busEqKept(e)) ids.push_back(busId);
    std::sort(ids.begin(), ids.end());
    for (int busId : ids) text << "buseq " << busId << " " << mixer_.busEq.at(busId).toLine() << "\n";
    ids.clear();
    for (const auto& [busId, f] : mixer_.busFilters)
      if (f.active()) ids.push_back(busId);
    std::sort(ids.begin(), ids.end());
    for (int busId : ids) {
      const auto& f = mixer_.busFilters.at(busId);
      text << "busfilt " << busId << " " << juce::String(f.highPassHz, 1) << " " << f.highPassType << " "
           << juce::String(f.lowPassHz, 1) << " " << f.lowPassType << " " << juce::String(f.delayMs, 2) << " "
           << (f.invert ? 1 : 0) << "\n";
    }
  }
  if (!mixer_.groups.empty()) {
    text << "groups";
    // "1:1,2,3/rank": speaker group 1 of pairs 1-3, By stop. Across the
    // octave, the default, is written without its word.
    for (const auto& g : mixer_.groups) {
      text << " " << g.groupId << ":";
      for (size_t i = 0; i < g.members.size(); ++i)
        text << (i ? "," : "") << g.members[i].value;
      if (g.algorithm != AllocationAlgorithm::StaticOctaveCycled) text << "/" << allocationToken(g.algorithm);
    }
    text << "\n";
    // A group's name, last on its line because it can hold spaces (#1363).
    for (const auto& g : mixer_.groups)
      if (!g.name.empty()) text << "groupname " << g.groupId << " " << juce::String::fromUTF8(g.name.c_str()) << "\n";
  }
  return text;
}

void MasterpieceProcessor::applySettingsLine(const juce::String& key,
                                             const juce::String& val,
                                             EngineSwitch& sw) {
  const bool on = val.getIntValue() != 0;
  // A value given on the command line outranks the one in the file.
  if (isOverridden(key)) return;
  if (key == "storage")
    samples_.setStorage(val.getIntValue() == 16   ? SampleStorage::Int16
                        : val.getIntValue() == 20 ? SampleStorage::Int20
                        : val.getIntValue() == 32 ? SampleStorage::Float32
                                                  : SampleStorage::Int24);
  else if (key == "mono") samples_.setLoadMono(on);
  else if (key == "monopedal") monoPedal_ = on;
  else if (key == "shortreleases") samples_.setShortReleases(on);
  else if (key == "compress") {
    samples_.setCodeSamples(on);
    samples_.setCodeLevel(levelFromCompressSetting(val.getIntValue()));
    samples_.setCodeLossy(lossyFromCompressSetting(val.getIntValue()));
  }
  else if (key == "programcouplers") programCouplers_ = on;
  else if (key == "basscouplers") bassCouplers_ = on;
  else if (key == "bassrange") bassTop_.store(juce::jlimit(0, 127, val.getIntValue()));
  else if (key == "pedalmanual") pedalManual_.store(val.getIntValue());
  else if (key == "linkeddivisions") {
    const auto parts = juce::StringArray::fromTokens(val, " ", "");
    if (parts.size() == 2 && divisionLinkCount_ < kMaxDivisionLinks) {
      const Id a = parts[0].getIntValue(), b = parts[1].getIntValue();
      if (a != 0 && b != 0 && a != b) divisionLinks_[static_cast<size_t>(divisionLinkCount_++)] = {a, b};
    }
  }
  else if (key == "releases")
    samples_.setReleaseChoice(static_cast<SampleLibrary::ReleaseChoice>(juce::jlimit(0, 3, val.getIntValue())));
  else if (key == "releaselength") samples_.setReleaseMaxMs(val.getIntValue());
  else if (key == "releasecutoff") setReleaseCutoffDb(val.getIntValue());
  else if (key == "releasexfademin") setReleaseCrossfade(val.getIntValue(), releaseCurve_);
  else if (key == "releasecurve") setReleaseCrossfade(releaseXfadeMinMs_, val.getIntValue());
  else if (key == "releaseshortgain")
    setShortNoteRelease(static_cast<ShortNoteRelease>(juce::jlimit(0, 2, val.getIntValue())));
  else if (key == "releasetail") setReleaseTailMs(val.getIntValue());
  else if (key == "reverb") {
    // "reverb <enabled> <mix> <path...>"
    auto rest = val.trim();
    const bool wet = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue() != 0;
    rest = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    const float mix = rest.upToFirstOccurrenceOf(" ", false, false).getFloatValue();
    const juce::String path = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    roomAway_.clear();
    if (path.isEmpty()) {
      if (convolver_.hasImpulseResponse()) convolver_.clear();
    } else if (juce::File(path) != convolver_.impulseResponseFile()) {
      if (!convolver_.loadImpulseResponse(juce::File(path))) {
        // The room before it was another organ's.
        convolver_.clear();
        roomAway_ = path;
        juce::Logger::writeToLog("reverb: the impulse response saved with this organ was not found: " + path);
      }
    }
    convolver_.setMix(mix);
    convolver_.setEnabled(wet && path.isNotEmpty());
  }
  else if (key == "rate") samples_.setLoadSampleRate(val.getDoubleValue());
  // "cache" is a program setting now, read from the global file only. The
  // line every organ's file still carries from earlier versions is passed
  // over here, so it cannot undo the player's choice at each load.
  else if (key == "cache") {
  }
  else if (key == "stream") samples_.setStreamReleases(on);
  else if (key == "streamhead") samples_.setStreamHeadFrames(val.getLargeIntValue());
  else if (key == "streamheadpct") samples_.setStreamHeadPercent(val.getIntValue());
  else if (key == "releasebuffer") releaseBufferSeconds_ = std::max(0.0, val.getDoubleValue());
  else if (key == "preload") preloadHead_ = val.getLargeIntValue();
  // Where this organ's OrganInstallationPackages actually is, for a layout
  // the definition's path cannot reveal. Taken whole: a path may have spaces.
  else if (key == "root") organRootOverride_ = val.isEmpty() ? juce::File() : juce::File(val);
  else if (key == "simple") sw.simpleWavOnly = on;
  else if (key == "wind") sw.enableWindModel = on;
  else if (key == "bellows") sw.enableBellowsBoard = on;
  else if (key == "tremulant") sw.enableTremulant = on;
  else if (key == "enclosure") sw.enableEnclosure = on;
  else if (key == "voicing") sw.enableVoicing = on;
  else if (key == "originalpitch") sw.playAtOriginalOrganPitch = on;
  else if (key == "gain") {
    if (auto* p = apvts_.getParameter("masterGain"))
      p->setValueNotifyingHost(p->convertTo0to1(val.getFloatValue()));
  } else if (key == "buses") {
    mixer_.buses.clear();
    for (const auto& tok : juce::StringArray::fromTokens(val, " ", "")) {
      if (tok.isEmpty()) continue;
      MixerBus b;
      const auto head = tok.upToFirstOccurrenceOf(":", false, false);
      b.id = BusId{head.getIntValue()};
      b.mono = head.endsWithChar('m');
      if (b.id.value == 0) continue;
      const auto body = tok.fromFirstOccurrenceOf(":", false, false);
      for (const auto& ch : juce::StringArray::fromTokens(body.upToFirstOccurrenceOf(">", false, false), ",", ""))
        if (ch.isNotEmpty()) b.deviceChannels.push_back(ch.getIntValue());
      for (const auto& s : juce::StringArray::fromTokens(body.fromFirstOccurrenceOf(">", false, false), ",", ""))
        if (s.getIntValue() > 0 && s.getIntValue() != b.id.value &&
            std::find(b.sends.begin(), b.sends.end(), s.getIntValue()) == b.sends.end()) {
          b.sends.push_back(s.getIntValue());
          const float db = s.containsChar('@') ? s.fromFirstOccurrenceOf("@", false, false).getFloatValue() : 0.0f;
          b.sendDb.push_back(juce::jlimit(kSendFloorDb, kSendTopDb, db));
        }
      // The names come on their own lines after this one.
      for (const auto& old : mixer_.buses)
        if (old.id == b.id) b.name = old.name;
      mixer_.buses.push_back(std::move(b));
    }
    refreshMixerBuses();
  } else if (key == "busname") {
    const int busId = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    const auto name = val.fromFirstOccurrenceOf(" ", false, false).trim();
    for (auto& b : mixer_.buses)
      if (b.id.value == busId) b.name = name.toStdString();
  } else if (key == "groupname") {
    const int groupId = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    const auto name = val.fromFirstOccurrenceOf(" ", false, false).trim();
    for (auto& g : mixer_.groups)
      if (g.groupId == groupId) g.name = name.toStdString();
  } else if (key == "defaultroute") {
    const auto kind = val.upToFirstOccurrenceOf(" ", false, false).trim();
    const int id = val.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue();
    if (id > 0) mixer_.defaultDest = kind == "group" ? std::variant<BusId, int>{id} : std::variant<BusId, int>{BusId{id}};
    placeRanksInGroups();
  } else if (key == "buseq") {
    const int busId = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    VoicingEqSettings e;
    if (busId > 0 && e.fromLine(val.fromFirstOccurrenceOf(" ", false, false).trim().toStdString())) {
      mixer_.busEq[busId] = e;
      refreshMixerBuses();
    }
  } else if (key == "livepair") {
    const auto parts = juce::StringArray::fromTokens(val, " ", "");
    if (parts.size() >= 2 && parts[0].getIntValue() >= 1 && parts[0].getIntValue() <= LiveLevels::kMaxPairs) {
      const int i = parts[0].getIntValue() - 1;
      const int v = juce::jlimit(0, LiveLevels::kTop, parts[1].getIntValue());
      savedPairLevels_[i] = v;
      liveLevels_.setPair(i, v);
    }
  } else if (key == "busfilt") {
    const auto parts = juce::StringArray::fromTokens(val, " ", "");
    if (parts.size() >= 7 && parts[0].getIntValue() > 0) {
      BusFilters f;
      f.highPassHz = parts[1].getFloatValue();
      f.highPassType = parts[2].getIntValue();
      f.lowPassHz = parts[3].getFloatValue();
      f.lowPassType = parts[4].getIntValue();
      f.delayMs = parts[5].getFloatValue();
      f.invert = parts[6].getIntValue() != 0;
      f = f.clamped();
      if (f.active()) mixer_.busFilters[parts[0].getIntValue()] = f;
      refreshMixerBuses();
    }
  } else if (key == "eqprofile") {
    const auto eqLine = val.upToFirstOccurrenceOf(" | ", false, false).trim();
    const auto name = val.fromFirstOccurrenceOf(" | ", false, false).trim();
    VoicingEqSettings e;
    if (name.isNotEmpty() && e.fromLine(eqLine.toStdString())) mixer_.eqProfiles[name.toStdString()] = e;
  } else if (key == "busprofile") {
    const int busId = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    const auto name = val.fromFirstOccurrenceOf(" ", false, false).trim();
    if (busId > 0 && name.isNotEmpty()) mixer_.busProfile[busId] = name.toStdString();
  } else if (key == "buscorr") {
    auto rest = val.trim();
    const int busId = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    rest = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    const bool on = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue() != 0;
    rest = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    const float db = rest.upToFirstOccurrenceOf(" ", false, false).getFloatValue();
    const juce::String path = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    if (busId > 0 && path.isNotEmpty()) {
      RoomCorrectionSettings c;
      c.on = on;
      c.levelDb = juce::jlimit(RoomCorrectionSettings::kMinDb, RoomCorrectionSettings::kMaxDb, db);
      c.file = path.toStdString();
      mixer_.busCorrection[busId] = std::move(c);
      refreshRoomCorrections();
    }
  } else if (key == "busir") {
    // "busir <busId> <enabled> <mix> <path...>". The path is last because it
    // can contain spaces, and splitting it would quietly lose the file.
    auto rest = val.trim();
    const int busId = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    rest = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    const bool on = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue() != 0;
    rest = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    const float mix = rest.upToFirstOccurrenceOf(" ", false, false).getFloatValue();
    const juce::String path = rest.fromFirstOccurrenceOf(" ", false, false).trim();
    if (busId != 0 && path.isNotEmpty()) {
      BusReverb r;
      r.enabled = on;
      r.mix = juce::jlimit(0.0f, 1.0f, mix);
      r.irFile = path.toStdString();
      mixer_.busReverb[busId] = std::move(r);
      refreshBusReverbs();
    }
  } else if (key == "groups") {
    mixer_.groups.clear();
    for (const auto& tok : juce::StringArray::fromTokens(val, " ", "")) {
      if (tok.isEmpty()) continue;
      BusGroup g;
      g.groupId = tok.upToFirstOccurrenceOf(":", false, false).getIntValue();
      if (g.groupId == 0) continue;
      const auto body = tok.fromFirstOccurrenceOf(":", false, false);
      g.algorithm = allocationFromToken(body.fromFirstOccurrenceOf("/", false, false).toStdString());
      for (const auto& m : juce::StringArray::fromTokens(body.upToFirstOccurrenceOf("/", false, false), ",", ""))
        if (m.isNotEmpty() && m.getIntValue() > 0) g.members.push_back(BusId{m.getIntValue()});
      mixer_.groups.push_back(std::move(g));
    }
    refreshMixerBuses();
  }
}

juce::String MasterpieceProcessor::rememberedStateLines() const {
  juce::String text;
  // Where the player left the organ's own controls: noise levels, audio-group
  // balance, detuning. Only the ones the ORGAN says to remember — a swell shoe
  // and a crescendo are marked otherwise and must start where the organ puts
  // them, not where a previous session happened to stop.
  //
  // Per-organ only, never in the global defaults: a control id means nothing
  // outside the organ that declared it.
  //
  // And only controls that are SET rather than DERIVED. A control on the
  // receiving end of an unconditional linkage is computed from its source
  // every load, so writing it down records an answer that is about to be
  // recalculated -- Nancy has some 380 of them, all internal, and they turned
  // a settings file into a wall of noise. A control fed only by CONDITIONAL
  // linkages is different: those are preset buttons, they do not fire at
  // load, and the value really is the player's.
  std::unordered_set<Id> derived;
  for (const auto& l : model_.controlLinkages)
    if (l.destControlId != 0 && l.conditionSwitchId == 0)
      derived.insert(l.destControlId);

  for (const auto& [id, c] : model_.continuousControls) {
    if (!c.rememberState || derived.count(id) != 0) continue;
    const int v = net().value(id);
    if (v == c.defaultValue) continue;  // nothing to say
    text << "control " << juce::String(id) << " " << juce::String(v) << "\n";
  }

  // And its switches, the few it marks the same way: Nancy's "start blower on
  // organ load" and "enable anches on load". Only latching ones -- a button
  // that springs back has no state to keep -- and only where they differ from
  // what the organ starts with.
  std::vector<Id> kept;
  for (const auto& [id, s] : model_.switches)
    if (s.rememberState && s.latching && net().engaged(id) != s.defaultEngaged)
      kept.push_back(id);
  std::sort(kept.begin(), kept.end());
  for (Id id : kept)
    text << "switch " << juce::String(id) << " " << (net().engaged(id) ? 1 : 0) << "\n";
  return text;
}

bool MasterpieceProcessor::saveRememberedState() const {
  if (savesHeld()) return false;
  const auto f = organFileForSaving("organs", ".mporgan");
  if (f.getFullPathName().isEmpty()) return false;
  // Every line but these, exactly as it was; see markRememberedStateMoved.
  const juce::String before = f.existsAsFile() ? f.loadFileAsString() : juce::String();
  juce::StringArray lines;
  for (const auto& line : juce::StringArray::fromLines(before)) {
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    if (key == "control" || key == "switch") continue;
    lines.add(line);
  }
  while (!lines.isEmpty() && lines[lines.size() - 1].trim().isEmpty())
    lines.remove(lines.size() - 1);
  if (lines.isEmpty()) lines.add("# Masterpiece per-organ settings");
  const juce::String text = lines.joinIntoString("\n") + "\n" + rememberedStateLines();
  // A stop drawn and put back: nothing to write. What is on disk has the
  // CRLF endings writeTextFile writes.
  if (text == before.replace("\r\n", "\n")) return true;
  f.getParentDirectory().createDirectory();
  return mp::writeTextFile(f, text);
}

bool MasterpieceProcessor::saveRememberedStateIfSettled(uint32_t quietMs) {
  const uint32_t at = rememberedMovedAtMs_.load(std::memory_order_acquire);
  if (at == 0 || juce::Time::getMillisecondCounter() - at < quietMs) return false;
  // A move that lands between the load and the exchange is kept for the next
  // tick rather than lost.
  uint32_t expected = at;
  if (!rememberedMovedAtMs_.compare_exchange_strong(expected, 0u, std::memory_order_acq_rel))
    return false;
  return saveRememberedState();
}

bool MasterpieceProcessor::saveRememberedStateIfPending() {
  if (rememberedMovedAtMs_.exchange(0u, std::memory_order_acq_rel) == 0) return false;
  return saveRememberedState();
}

namespace {
// These name a part of one organ, so no other can start with them.
bool isOneOrgansLine(const juce::String& key) {
  return key == "root" || key == "pedalmanual" || key == "linkeddivisions" || key == "bassrange";
}

// What Settings > Sample loading sets: an organ follows the values for every
// organ, or keeps a copy of its own. The rest of settingsBody() is set
// elsewhere and is always the organ's: the couplers, the room, the samples'
// folder, the volume.
bool isLoadingKey(const juce::String& key) {
  static const juce::StringArray keys{
      "storage", "mono", "monopedal", "shortreleases", "compress", "releases", "releaselength", "releasecutoff",
      "releaseshortgain", "releasetail", "releasexfademin", "releasecurve", "rate", "stream", "streamhead",
      "streamheadpct", "releasebuffer", "preload", "simple", "wind", "bellows", "tremulant", "enclosure",
      "voicing", "originalpitch"};
  return keys.contains(key);
}

}  // namespace

// The loading lines of a settings text, by key. The keys written only when
// they are not 0 are there as 0, so that two texts compare whole.
static void readLoading(const juce::String& text, std::map<juce::String, juce::String>& into) {
  for (const auto& line : juce::StringArray::fromLines(text)) {
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    if (isLoadingKey(key)) into[key] = line.fromFirstOccurrenceOf(" ", false, false).trim();
  }
  for (const char* key : {"releaseshortgain", "releasetail", "releasexfademin", "releasecurve"})
    into.emplace(key, "0");
}

std::map<juce::String, juce::String> MasterpieceProcessor::sharedLoading() const {
  auto out = factoryLoading_;
  std::map<juce::String, juce::String> saved;
  readLoading(globalBody_, saved);
  if (globalBody_.isNotEmpty())
    for (const auto& [key, value] : saved) out[key] = value;
  return out;
}

bool MasterpieceProcessor::loadingDiffersFromShared() const {
  std::map<juce::String, juce::String> live;
  readLoading(settingsBody(), live);
  const auto shared = sharedLoading();
  for (const auto& [key, value] : live) {
    // A value given on the command line is this run's alone.
    if (isOverridden(key)) continue;
    const auto is = shared.find(key);
    if (is == shared.end() || is->second != value) return true;
  }
  return false;
}

void MasterpieceProcessor::applySharedLoading() {
  auto sw = graph_.engineSwitch;
  for (const auto& [key, value] : sharedLoading()) applySettingsLine(key, value, sw);
  setEngineSwitch(sw);
}

// An organ whose cache an earlier version wrote, its samples not compressed,
// moves to Adaptive compression: the same samples to the bit, in a third to a
// half of the memory. Once: the cache this load writes has an index, so a
// player who turns the compression off again keeps it off. For updates from
// 0.11 and earlier alone: nothing else depends on it.
void MasterpieceProcessor::compressEarlierCache(const juce::File& odf) {
  loadProgress_.migratingCache.store(false, std::memory_order_relaxed);
  // Only 16 and 24-bit samples are held compressed.
  const auto held = samples_.storage();
  if (samples_.codeSamples() || (held != SampleStorage::Int16 && held != SampleStorage::Int24)) return;
  // A choice for this run or this session, and a copy that plays without its
  // sample files, stay as they are.
  if (isOverridden("compress") || (sessionLoading_ && sessionLoading_->organ == odf) || keepPortable_) return;
  const int64_t bytes = samples_.earlierPlainCacheBytes();
  if (bytes <= 0) return;
  // The samples are read from their files for it. With those away the organ
  // plays from the cache it has, and moves at a load that finds them.
  if (samples_.sampleFilesAway(model_, organRootDir_)) return;
  // The new cache is written beside the old one, which goes afterwards.
  const auto folder = juce::File(juce::String::fromUTF8(samples_.cacheDir().c_str()));
  if (folder.getBytesFreeOnVolume() < bytes) {
    juce::Logger::writeToLog("cache: not moved to Adaptive compression: the disk has no room for the new one");
    return;
  }
  samples_.setCodeSamples(true);
  samples_.setCodeLevel(SplitRiceLevel::Adaptive);
  samples_.setCodeLossy(LossyLevel::None);
  loadProgress_.migratingCache.store(true, std::memory_order_relaxed);
  markSettingsDirty();
  juce::Logger::writeToLog("cache: written by an earlier version, " + juce::String(bytes / (1024 * 1024)) +
                           " MB; this load moves it to Adaptive compression");
}

bool MasterpieceProcessor::saveLoadingForOrgan() {
  if (loadedOdf_ == juce::File()) return false;
  organOwnsLoading_ = true;
  return saveSettings();
}

bool MasterpieceProcessor::deleteOwnLoading() {
  if (loadedOdf_ == juce::File()) return false;
  organOwnsLoading_ = false;
  sessionLoading_.reset();
  applySharedLoading();
  return saveSettings();
}

bool MasterpieceProcessor::saveLoadingForAll() {
  // Only the loading lines: what else the file gives every organ stays.
  juce::String body;
  for (const auto& line : juce::StringArray::fromLines(globalBody_))
    if (line.isNotEmpty() && !isLoadingKey(line.upToFirstOccurrenceOf(" ", false, false).trim())) body << line << "\n";
  for (const auto& line : juce::StringArray::fromLines(settingsBody()))
    if (isLoadingKey(line.upToFirstOccurrenceOf(" ", false, false).trim())) body << line << "\n";
  globalBody_ = body;
  const bool saved = writeGlobalFile();
  // This organ's file follows: a copy it keeps takes the same values, and
  // one it had only from changes not yet saved goes.
  if (loadedOdf_ != juce::File()) saveSettings();
  return saved;
}

bool MasterpieceProcessor::saveEverything() {
  if (savesHeld()) return false;
  saveEverythingPending();
  bool ok = writeGlobalFile();
  if (loadedOdf_ != juce::File()) {
    ok = saveSettings() && ok;
    ok = saveCombinations() && ok;
    ok = saveMasterGain() && ok;
    saveRememberedState();
  }
  saveMidiMap();
  return ok;
}

bool MasterpieceProcessor::saveProgramSettings() {
  if (savesHeld()) return false;
  saveMidiMap();
  return writeGlobalFile();
}

bool MasterpieceProcessor::saveOrganSettings() {
  if (savesHeld() || loadedOdf_ == juce::File()) return false;
  const bool ok = saveSettings();
  saveMasterGain();
  saveMidiMap();
  return ok;
}

bool MasterpieceProcessor::saveCurrentState() {
  // Every latching switch that is not where the organ starts is recorded, so
  // the organ comes up with the registration the player left it in. A switch
  // at its default is left out: it starts there anyway.
  snapshotStates_.clear();
  snapshotStops_.clear();
  // A switch the organ computes follows the ones saved (#1573).
  for (const auto& [id, s] : model_.switches)
    if (s.latching && !s.computed && net().engaged(id) != s.defaultEngaged)
      snapshotStates_.emplace_back(id, net().engaged(id));
  std::sort(snapshotStates_.begin(), snapshotStates_.end());
  // Only the stops no switch draws: the rest come back with their switches.
  for (Id id : engagedStops_)
    if (const auto st = model_.stops.find(id); st != model_.stops.end() && st->second.controllingSwitchId == 0)
      snapshotStops_.push_back(id);
  std::sort(snapshotStops_.begin(), snapshotStops_.end());
  return saveSettings();
}

bool MasterpieceProcessor::saveSettings() const {
  if (savesHeld()) return false;
  const auto f = organFileForSaving("organs", ".mporgan");
  if (f.getFullPathName().isEmpty()) return false;
  f.getParentDirectory().createDirectory();

  juce::String text = "# Masterpiece per-organ settings\n";
  // Which organ these are, for a list of organs to show it by its name and
  // definition file (Copy settings from another organ). Read by nothing else.
  text << "organname " << juce::String::fromUTF8(model_.organName.c_str()) << "\n";
  text << "definition " << loadedOdf_.getFullPathName() << "\n";
  // The loading lines only when this organ has a copy of its own: without
  // them it follows Settings > Sample loading. "ownloading" says the copy was
  // asked for, so it stays one when both read the same.
  if (organOwnsCombinationButtons_) text << "owncombinationbuttons 1\n";
  // The console's pedal chosen for a swell box, 0 for none (#1887).
  for (const auto& [shoe, n] : pedalChoices_)
    text << "consolepedal " << juce::String(shoe) << " " << n << "\n";
  if (organHasOwnLoading()) {
    text << "ownloading 1\n" << settingsBody();
  } else {
    for (const auto& line : juce::StringArray::fromLines(settingsBody()))
      if (line.isNotEmpty() && !isLoadingKey(line.upToFirstOccurrenceOf(" ", false, false).trim())) text << line << "\n";
  }
  text << rememberedStateLines();
  for (const auto& [id, on] : snapshotStates_)
    text << "state " << juce::String(id) << " " << (on ? 1 : 0) << "\n";
  for (Id id : snapshotStops_) text << "stopon " << juce::String(id) << "\n";
  for (Id id : keptOn_) text << "keepon " << juce::String(id) << "\n";

  // Where each rank speaks. Per organ because a rank id means nothing
  // elsewhere, and only the ranks the player actually routed: the rest fall
  // back to the simple default, and writing them down would record an answer
  // that is recomputed anyway.
  //
  // Sorted, so saving the same mixer twice produces the same file. Routings
  // live in an unordered_map and would otherwise reshuffle on every save,
  // which makes the file impossible to diff and noisy in a backup.
  std::vector<Id> routed;
  routed.reserve(mixer_.rankRoutings.size());
  for (const auto& [rankId, routing] : mixer_.rankRoutings)
    routed.push_back(rankId);
  std::sort(routed.begin(), routed.end());
  // Every route below was chosen by hand, output 1 too (see the reading).
  text << "routing 2\n";
  for (Id rankId : routed) {
    const auto& primary = mixer_.rankRoutings.at(rankId).perspectives[0];
    if (std::holds_alternative<BusId>(primary.dest))
      text << "route " << juce::String(rankId) << " bus "
           << juce::String(std::get<BusId>(primary.dest).value) << "\n";
    else
      text << "route " << juce::String(rankId) << " group "
           << juce::String(std::get<int>(primary.dest)) << "\n";
  }
  // The mixes: "mix <id> <rank,rank,...> <name>", the name last because it
  // can hold spaces; "-" for a mix with no ranks yet.
  for (const auto& m : rankMixes_) {
    text << "mix " << m.id << " ";
    if (m.ranks.empty()) text << "-";
    for (size_t i = 0; i < m.ranks.size(); ++i) text << (i ? "," : "") << juce::String(m.ranks[i]);
    text << " " << juce::String::fromUTF8(m.name.c_str()) << "\n";
  }

  // The faders of this organ not at full (#1197): "livelevel rank|division
  // <id> <value>" and "livelevel group|mix <place from 1> <value>".
  {
    std::vector<std::pair<Id, int>> ranks, divisions;
    for (const auto& [rankId, index] : liveRankIndex_)
      if (const int v = liveLevels_.rank(index); v != LiveLevels::kFull) ranks.emplace_back(rankId, v);
    for (const auto& [divisionId, division] : model_.divisions)
      if (const int index = liveDivisionIndexOf(divisionId); index >= 0)
        if (const int v = liveLevels_.division(index); v != LiveLevels::kFull) divisions.emplace_back(divisionId, v);
    std::sort(ranks.begin(), ranks.end());
    std::sort(divisions.begin(), divisions.end());
    for (const auto& [id, v] : ranks) text << "livelevel rank " << juce::String(id) << " " << v << "\n";
    for (const auto& [id, v] : divisions) text << "livelevel division " << juce::String(id) << " " << v << "\n";
    for (int g = 0; g < liveLevels_.groupCount(); ++g)
      if (const int v = liveLevels_.group(g); v != LiveLevels::kFull) text << "livelevel group " << g + 1 << " " << v << "\n";
    for (int m = 0; m < LiveLevels::kMaxMixes; ++m)
      if (const int v = liveLevels_.mix(m); v != LiveLevels::kFull) text << "livelevel mix " << m + 1 << " " << v << "\n";
  }

  // Voicing, per organ for the same reason as the routes: a rank or pipe id
  // means nothing in another instrument. BOTH slots are written, and which one
  // is live, so an A/B survives a reload — the comparison is the work, and
  // losing the other side of it on quit throws that work away.
  {
    auto writeSet = [&text](const char* slot, const VoicingSet& v) {
      auto line = [&](const char* what, Id id, const PipeVoicing& pv) {
        text << "voicingadj " << slot << " " << what << " " << juce::String(id)
             << " " << juce::String(pv.gainDb, 3) << " "
             << juce::String(pv.tuningCents, 3) << " "
             << juce::String(pv.brightnessDb, 3) << " "
             << juce::String(pv.balance, 3) << " "
             << juce::String(pv.bassDb, 3) << " "
             << juce::String(pv.width, 3);
        if (pv.releaseMs > 0 || pv.spread != 0.0f) text << " " << pv.releaseMs;
        if (pv.spread != 0.0f) text << " " << juce::String(pv.spread, 3);
        text << "\n";
      };
      for (Id id : v.rankIds()) line("rank", id, v.rank(id));
      for (Id id : v.pipeIds()) line("pipe", id, v.pipe(id));
      // A key of its own: a version that knows no division EQ skips it,
      // where a "division" kind on voicingadj would be read as a rank.
      // A pipe's own EQ (#1453): "voicingpipeeq a|b <pipeId> <eq line>".
      for (Id id : v.pipeEqIds())
        text << "voicingpipeeq " << slot << " " << juce::String(id) << " " << v.pipeEq(id).toLine() << "\n";
      for (Id id : v.divisionIds()) {
        const PipeVoicing pv = v.division(id);
        text << "voicingdiv " << slot << " " << juce::String(id) << " " << juce::String(pv.brightnessDb, 3)
             << " " << juce::String(pv.bassDb, 3) << " " << juce::String(pv.balance, 3) << " "
             << juce::String(pv.width, 3) << "\n";
      }
      // A rank's and a division's whole EQ (#1771), after the lines above:
      // their brightness and bass are its two shelves, there for a version
      // that knows only those, and this line puts back the rest.
      // "voicingrankeq a|b <rankId> <eq line>", "voicingdiveq a|b <divisionId> <eq line>".
      for (Id id : v.rankEqIds())
        text << "voicingrankeq " << slot << " " << juce::String(id) << " " << v.rankEq(id).toLine() << "\n";
      for (Id id : v.divisionEqIds())
        text << "voicingdiveq " << slot << " " << juce::String(id) << " " << v.divisionEq(id).toLine() << "\n";
    };
    writeSet("a", voicing_.a);
    writeSet("b", voicing_.b);
    if (voicing_.usingB) text << "voicingslot b\n";
    for (const auto& [id, hz] : tremulantRates_)
      text << "tremulantrate " << juce::String(id) << " " << juce::String(hz, 2) << "\n";
    // Which named set this organ was last using. Stored rather than assumed:
    // coming back and finding the recital registrations instead of the service
    // ones is a nasty surprise to meet mid-piece.
    if (licenceConfirmed_) text << "licenceconfirmed 1\n";
    if (encryptedAccepted_ > 0) text << "encryptedok " << juce::String(encryptedAccepted_) << "\n";
    // How many notes of a rank are loaded. Absent means every note.
    if (sparseEvery_ > 1) text << "sparse " << juce::String(sparseEvery_) << "\n";
    if (!combinationSet_.empty())
      text << "combset " << juce::String(combinationSet_) << "\n";
    for (Id stop : excludedStops_) text << "skipstop " << juce::String(stop) << "\n";
    for (const auto& p : excludedPerspectives_) text << "skipperspective " << juce::String(p) << "\n";
    for (Id rank : excludedRanks_) text << "skiprank " << juce::String(rank) << "\n";
    for (Id rank : monoRanks_) text << "monorank " << juce::String(rank) << "\n";
    if (keepPortable_) text << "portable 1\n";
    if (organCache_ != defaultOrganCache_) text << "organcache " << organCacheLine(organCache_) << "\n";
    if (combWindow_.w > 0)
      text << "combwindow " << combWindow_.x << " " << combWindow_.y << " "
           << combWindow_.w << " " << combWindow_.h << " "
           << (combWindow_.open ? 1 : 0) << "\n";
    for (const auto& p : pageWindows_)
      text << "pagewindow " << p.page << " " << p.x << " " << p.y << " " << p.w << " " << p.h << " "
           << p.layout << " " << (p.borderless ? 1 : 0) << " " << (p.touch ? 1 : 0) << "\n";
    if (!temperamentChoice_.empty())
      text << "temperament " << juce::String(temperamentChoice_) << "\n";
    if (masterPitchSetting() > 0.0)
      text << "pitchhz " << juce::String(masterPitchSetting(), 2) << "\n";
    if (pitchFromA()) text << "pitchnote A\n";
    if (transpose() != 0) text << "transpose " << transpose() << "\n";
    if (pipeDetuneCents() > 0.0f) text << "pipedetune " << juce::String(pipeDetuneCents(), 1) << "\n";
    if (windSwayCents() > 0.0f) text << "windsway " << juce::String(windSwayCents(), 1) << "\n";
    if (pipeDriftCents() > 0.0f) text << "pipedrift " << juce::String(pipeDriftCents(), 1) << "\n";
    if (pipeFlow() != 1.0f) text << "pipeflow " << juce::String(pipeFlow(), 2) << "\n";
    if (windDarkening() != 1.0f) text << "winddarkening " << juce::String(windDarkening(), 2) << "\n";
    if (!virtualPanels_.empty()) {
      text << "virtualpanels";
      for (int id : virtualPanels_) text << " " << id;
      text << "\n";
    }
    // Both written against the defaults: an organ that differs keeps its
    // own, and one that matches follows the defaults.
    if (windRealism() != defaultWindRealism_) text << "windrealism " << windRealism() << "\n";
    if (goTremulantPitch_) text << "gotremulantpitch 1\n";
    if (goSwellFilter_) text << "goswellfilter 1\n";
    // Written whatever it is, off and flat too: an organ with a line keeps
    // it, and one without plays the default EQ.
    if (organOwnsEq_) text << "eq " << juce::String(voicingEqSettings_.toLine()) << "\n";
    if (attackDb() != 0.0f) text << "attack " << juce::String(attackDb(), 1) << " " << attackMs() << "\n";
  }

  return mp::writeTextFile(f, text);
}

juce::String MasterpieceProcessor::startOf(const juce::String& key) const {
  for (const auto& line : juce::StringArray::fromLines(globalBody_))
    if (line.upToFirstOccurrenceOf(" ", false, false).trim() == key) return line;
  return key + (key == "reverb" ? " 0 0.250 " : " 0");
}

void MasterpieceProcessor::startOrganLines() {
  if (!isOverridden("root")) organRootOverride_ = juce::File();
  auto sw = graph_.engineSwitch;
  for (const char* const key : {"programcouplers", "basscouplers", "reverb"})
    applySettingsLine(key, startOf(key).fromFirstOccurrenceOf(" ", false, false).trim(), sw);
}

bool MasterpieceProcessor::loadSettingsFor(const juce::File& odf) {
  // Another organ starts with a folder, couplers and a room of its own, where
  // its file says nothing of them too: the folder of the one being left had
  // it look for its samples there. The same organ keeps what was just set.
  if (settingsOf_ != juce::File() && settingsOf_ != odf) startOrganLines();
  settingsOf_ = odf;
  pendingControlValues_.clear();
  pendingSwitchStates_.clear();
  snapshotStates_.clear();
  snapshotStops_.clear();
  keptOn_.clear();
  // Routes and voicing belong to the organ being left, not the one arriving.
  // Keeping either would point this organ's rank ids at the previous organ's
  // mix, or worse, at its tuning.
  mixer_.rankRoutings.clear();
  rankMixes_.clear();
  savedRankLevels_.clear();
  savedDivisionLevels_.clear();
  savedGroupLevels_.clear();
  savedMixLevels_.clear();
  voicing_.a.clear();
  voicing_.b.clear();
  voicing_.usingB = false;
  tremulantRates_.clear();
  for (auto& [id, lfo] : tremulantLfos_) lfo.setPlayerRate(0.0);
  pageWindows_.clear();
  pedalManual_.store(0);
  divisionLinkCount_ = 0;
  bassTop_.store(0);
  combinationSet_.clear();
  combWindow_ = {};
  voicingEqSettings_ = defaultEq_;
  organOwnsEq_ = false;
  voicingEq_.configure(voicingEqSettings_, sampleRate_);
  // Sparse loading belongs to the organ: another organ starts with every
  // note, and this one's own file says which notes it keeps.
  sparseEvery_ = 1;
  samples_.setSparseEvery(1);
  attackDb_.store(0.0f, std::memory_order_relaxed);
  attackMs_.store(40, std::memory_order_relaxed);
  excludedStops_.clear();
  excludedPerspectives_.clear();
  excludedRanks_.clear();
  monoRanks_.clear();
  keepPortable_ = false;
  organCache_ = defaultOrganCache_;
  // Tuning belongs to the organ it was chosen for.
  temperamentChoice_.clear();
  licenceConfirmed_ = false;
  encryptedAccepted_ = 0;
  playerTuning_.store(nullptr, std::memory_order_release);
  masterPitchHz_.store(0.0, std::memory_order_relaxed);
  pitchFromA_.store(false, std::memory_order_relaxed);
  transpose_.store(0, std::memory_order_relaxed);
  pipeDetuneCents_.store(0.0f, std::memory_order_relaxed);
  windSwayCents_.store(0.0f, std::memory_order_relaxed);
  pipeDriftCents_.store(0.0f, std::memory_order_relaxed);
  pipeFlow_.store(1.0f, std::memory_order_relaxed);
  windDarkening_.store(1.0f, std::memory_order_relaxed);
  virtualPanels_.clear();
  // An organ without a choice of its own plays at the one saved as the
  // default, the wizard's among them (#1774).
  applyWindRealism(defaultWindRealism_);
  goTremulantPitch_ = false;
  goSwellFilter_ = false;
  // The copy of the organ being left stays with it.
  if (organOwnsLoading_) applySharedLoading();
  organOwnsLoading_ = false;
  organOwnsCombinationButtons_ = false;
  pedalChoices_.clear();
  const auto f = settingsFileFor(odf);
  if (f.getFullPathName().isEmpty() || !f.existsAsFile()) return false;

  auto sw = graph_.engineSwitch;
  bool adoptMixer = false;
  // A file written before "routing 2" knew one default, output 1, and wrote
  // a route for every rank once the mixer had been opened. Its routes to
  // output 1 follow the default now: unchanged to the ear, and the ranks
  // move with the player's default destination (#1023).
  bool routesByHand = false;
  for (const auto& line : settingsLines(f.loadFileAsString())) {
    if (line.trim().isEmpty() || line.trimStart().startsWith("#")) continue;
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    const auto val = line.fromFirstOccurrenceOf(" ", false, false).trim();
    if (key == "control") {
      // "control <id> <value>". Held rather than applied: the bank does not
      // exist yet and reset() would discard anything set now.
      pendingControlValues_.emplace_back(
          static_cast<Id>(val.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue()),
          val.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue());
      continue;
    }
    if (key == "switch") {
      // "switch <id> <0|1>", held for the same reason as the controls.
      pendingSwitchStates_.emplace_back(
          static_cast<Id>(val.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue()),
          val.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue() != 0);
      continue;
    }
    if (key == "state") {
      // "state <id> <0|1>": the starting state saved with saveCurrentState().
      // Kept as the snapshot as well, so the next save keeps what was loaded.
      snapshotStates_.emplace_back(
          static_cast<Id>(val.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue()),
          val.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue() != 0);
      continue;
    }
    if (key == "stopon") {
      snapshotStops_.push_back(static_cast<Id>(val.getLargeIntValue()));
      continue;
    }
    if (key == "keepon") {
      keptOn_.insert(static_cast<Id>(val.getLargeIntValue()));
      continue;
    }
    if (key == "owncombinationbuttons") {
      organOwnsCombinationButtons_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "consolepedal") {
      const Id shoe = static_cast<Id>(val.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue());
      const int n = val.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue();
      if (shoe != 0 && n >= 0 && n <= kConsolePedals) pedalChoices_[shoe] = n;
      continue;
    }
    if (key == "ownloading") {
      organOwnsLoading_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "licenceconfirmed") {
      licenceConfirmed_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "encryptedok") {
      encryptedAccepted_ = std::max(0, val.getIntValue());
      continue;
    }
    if (key == "livelevel") {
      // "livelevel rank|division <id> <value>", "livelevel group|mix <n> <value>"
      auto tok = juce::StringArray::fromTokens(val, " ", "");
      tok.removeEmptyStrings();
      if (tok.size() < 3) continue;
      const int v = juce::jlimit(0, LiveLevels::kTop, tok[2].getIntValue());
      const auto id = tok[1].getLargeIntValue();
      if (tok[0] == "rank") savedRankLevels_[static_cast<Id>(id)] = v;
      else if (tok[0] == "division") savedDivisionLevels_[static_cast<Id>(id)] = v;
      else if (tok[0] == "group" && id >= 1) savedGroupLevels_[static_cast<int>(id) - 1] = v;
      else if (tok[0] == "mix" && id >= 1) savedMixLevels_[static_cast<int>(id) - 1] = v;
      continue;
    }
    if (key == "voicingadj") {
      // "voicingadj a|b rank|pipe <id> <gainDb> <cents> <brightness> <balance> [<bass> [<width> [<release ms> [<spread>]]]]"
      //
      // NOT "voicing": settingsBody already writes `voicing 0|1` for the DSP
      // engine switch, and this handler runs BEFORE applySettingsLine. Sharing
      // the key made this swallow the switch's line and silently stop
      // restoring it -- turn Voicing off, save, reload, and it was on again.
      auto tok = juce::StringArray::fromTokens(val, " ", "");
      tok.removeEmptyStrings();
      if (tok.size() < 7) continue;
      PipeVoicing pv;
      pv.gainDb = tok[3].getFloatValue();
      pv.tuningCents = tok[4].getFloatValue();
      pv.brightnessDb = tok[5].getFloatValue();
      pv.balance = tok[6].getFloatValue();
      if (tok.size() >= 8) pv.bassDb = tok[7].getFloatValue();
      if (tok.size() >= 9) pv.width = tok[8].getFloatValue();
      if (tok.size() >= 10 && tok[9].getIntValue() > 0)
        pv.releaseMs = juce::jlimit(kReleaseTailMinMs, kReleaseTailMaxMs, tok[9].getIntValue());
      if (tok.size() >= 11) pv.spread = juce::jlimit(-1.0f, 1.0f, tok[10].getFloatValue());
      VoicingSet& set = tok[0] == "b" ? voicing_.b : voicing_.a;
      const Id id = static_cast<Id>(tok[2].getLargeIntValue());
      if (tok[1] == "pipe") set.setPipe(id, pv);
      else set.setRank(id, pv);
      continue;
    }
    if (key == "voicingpipeeq" || key == "voicingrankeq" || key == "voicingdiveq") {
      const auto slot = val.upToFirstOccurrenceOf(" ", false, false);
      const auto rest = val.fromFirstOccurrenceOf(" ", false, false).trim();
      const Id id = static_cast<Id>(rest.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue());
      VoicingEqSettings eq;
      if (id != 0 && eq.fromLine(rest.fromFirstOccurrenceOf(" ", false, false).trim().toStdString())) {
        VoicingSet& set = slot == "b" ? voicing_.b : voicing_.a;
        if (key == "voicingpipeeq") set.setPipeEq(id, eq);
        else if (key == "voicingrankeq") set.setRankEq(id, eq);
        else set.setDivisionEq(id, eq);
      }
      continue;
    }
    if (key == "tremulantrate") {
      // "tremulantrate <tremulantId> <Hz>"
      const Id id = static_cast<Id>(val.upToFirstOccurrenceOf(" ", false, false).getLargeIntValue());
      const double hz = val.fromFirstOccurrenceOf(" ", false, false).trim().getDoubleValue();
      if (id == 0 || !(hz > 0.0)) continue;
      const double to = juce::jlimit(kMinTremulantHz, kMaxTremulantHz, hz);
      tremulantRates_[id] = to;
      if (const auto lfo = tremulantLfos_.find(id); lfo != tremulantLfos_.end()) lfo->second.setPlayerRate(to);
      continue;
    }
    if (key == "voicingdiv") {
      // "voicingdiv a|b <divisionId> <brightness> <bass> [<pan> <width>]"
      auto tok = juce::StringArray::fromTokens(val, " ", "");
      tok.removeEmptyStrings();
      if (tok.size() < 4) continue;
      PipeVoicing pv;
      pv.brightnessDb = tok[2].getFloatValue();
      pv.bassDb = tok[3].getFloatValue();
      if (tok.size() >= 6) {
        pv.balance = tok[4].getFloatValue();
        pv.width = tok[5].getFloatValue();
      }
      (tok[0] == "b" ? voicing_.b : voicing_.a).setDivision(static_cast<Id>(tok[1].getLargeIntValue()), pv);
      continue;
    }
    if (key == "combset") {
      combinationSet_ = val.trim().toStdString();
      continue;
    }
    if (key == "temperament") {
      // Resolved against the organ's own once the organ is prepared.
      temperamentChoice_ = val.trim().toStdString();
      continue;
    }
    if (key == "pitchhz") {
      // Read back as written; the setter's limits applied when it was set.
      // Past any organ's pitch, the file is damaged: the organ's own pitch.
      const double hz = val.getDoubleValue();
      masterPitchHz_.store(hz > 200.0 && hz < 900.0 ? hz : 0.0, std::memory_order_relaxed);
      continue;
    }
    if (key == "pitchnote") {
      pitchFromA_.store(val.trim().equalsIgnoreCase("A"), std::memory_order_relaxed);
      continue;
    }
    if (key == "pagewindow") {
      // "pagewindow <page> <x> <y> <w> <h> [<layout> [<borderless> [<touch>]]]"
      auto tok = juce::StringArray::fromTokens(val, " ", "");
      tok.removeEmptyStrings();
      if (tok.size() >= 5 && tok[3].getIntValue() > 0 && tok[4].getIntValue() > 0)
        pageWindows_.push_back({tok[0].getIntValue(), tok[1].getIntValue(), tok[2].getIntValue(),
                                tok[3].getIntValue(), tok[4].getIntValue(),
                                tok.size() >= 6 ? tok[5].getIntValue() : -1,
                                tok.size() >= 7 ? tok[6].getIntValue() != 0 : false,
                                tok.size() >= 8 ? tok[7].getIntValue() != 0 : false});
      continue;
    }
    if (key == "eq") {
      VoicingEqSettings eq;
      if (eq.fromLine(val.toStdString())) {
        voicingEqSettings_ = eq;
        organOwnsEq_ = true;
        voicingEq_.configure(eq, sampleRate_);
      }
      continue;
    }
    if (key == "transpose") {
      transpose_.store(juce::jlimit(-12, 12, val.getIntValue()), std::memory_order_relaxed);
      continue;
    }
    if (key == "pipedetune") {
      pipeDetuneCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, val.getFloatValue()), std::memory_order_relaxed);
      continue;
    }
    if (key == "windrealism") {
      applyWindRealism(val.getIntValue());
      continue;
    }
    if (key == "pipedrift") {
      pipeDriftCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, val.getFloatValue()), std::memory_order_relaxed);
      continue;
    }
    if (key == "virtualpanels") {
      virtualPanels_.clear();
      for (const auto& part : juce::StringArray::fromTokens(val, " ", ""))
        if (part.containsOnly("0123456789") && part.isNotEmpty())
          virtualPanels_.push_back(juce::jlimit(0, 16383, part.getIntValue()));
      continue;
    }
    if (key == "winddarkening") {
      windDarkening_.store(juce::jlimit(0.0f, kMaxWindDarkening, val.getFloatValue()), std::memory_order_relaxed);
      applyWindRealism(windRealism());
      continue;
    }
    if (key == "pipeflow") {
      pipeFlow_.store(juce::jlimit(0.0f, kMaxPipeFlow, val.getFloatValue()), std::memory_order_relaxed);
      continue;
    }
    if (key == "windsway") {
      windSwayCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, val.getFloatValue()), std::memory_order_relaxed);
      continue;
    }
    if (key == "gotremulantpitch") {
      goTremulantPitch_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "goswellfilter") {
      goSwellFilter_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "attack") {
      const auto tok = juce::StringArray::fromTokens(val, " ", "");
      if (tok.size() >= 2) {
        attackDb_.store(juce::jlimit(-12.0f, 12.0f, tok[0].getFloatValue()), std::memory_order_relaxed);
        attackMs_.store(juce::jlimit(5, 300, tok[1].getIntValue()), std::memory_order_relaxed);
      }
      continue;
    }
    if (key == "skipstop") {
      excludedStops_.insert(static_cast<Id>(val.getLargeIntValue()));
      continue;
    }
    if (key == "portable") {
      keepPortable_ = val.getIntValue() != 0;
      continue;
    }
    if (key == "organcache") {
      organCache_ = organCacheFromLine(val);
      continue;
    }
    if (key == "monorank") {
      monoRanks_.insert(static_cast<Id>(val.getLargeIntValue()));
      continue;
    }
    if (key == "skiprank") {
      excludedRanks_.insert(static_cast<Id>(val.getLargeIntValue()));
      continue;
    }
    if (key == "sparse") {
      // How many notes are loaded: 1 for every note, 2 for every second, 3 for
      // every third. Absent means every note.
      sparseEvery_ = juce::jlimit(1, 4, val.getIntValue());
      samples_.setSparseEvery(sparseEvery_);
      continue;
    }
    if (key == "skipperspective") {
      if (val.isNotEmpty()) excludedPerspectives_.insert(val.toStdString());
      continue;
    }
    if (key == "combwindow") {
      // "combwindow <x> <y> <w> <h> <open>"
      auto tok = juce::StringArray::fromTokens(val, " ", "");
      tok.removeEmptyStrings();
      if (tok.size() >= 5) {
        combWindow_.x = tok[0].getIntValue();
        combWindow_.y = tok[1].getIntValue();
        combWindow_.w = tok[2].getIntValue();
        combWindow_.h = tok[3].getIntValue();
        combWindow_.open = tok[4].getIntValue() != 0;
      }
      continue;
    }
    if (key == "voicingslot") {
      voicing_.usingB = val.trim() == "b";
      continue;
    }
    if (key == "routing") {
      routesByHand = val.getIntValue() >= 2;
      continue;
    }
    if (key == "route") {
      // "route <rankId> bus|group <id>". Applied straight away: unlike a
      // control value there is nothing downstream that resets it.
      const auto rankStr = val.upToFirstOccurrenceOf(" ", false, false).trim();
      const auto rest = val.fromFirstOccurrenceOf(" ", false, false).trim();
      const auto kind = rest.upToFirstOccurrenceOf(" ", false, false).trim();
      const int destId =
          rest.fromFirstOccurrenceOf(" ", false, false).trim().getIntValue();
      const Id rankId = static_cast<Id>(rankStr.getLargeIntValue());
      if (rankId == 0 || destId == 0) continue;
      if (!routesByHand && kind != "group" && destId == 1) continue;
      RankRouting r = mixer_.routingFor(rankId);
      r.rankId = rankId;
      if (kind == "group") r.perspectives[0].dest = destId;
      else r.perspectives[0].dest = BusId{destId};
      mixer_.rankRoutings[rankId] = r;
      continue;
    }
    if (key == "mix") {
      RankMix m;
      m.id = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
      const auto rest = val.fromFirstOccurrenceOf(" ", false, false).trim();
      for (const auto& r : juce::StringArray::fromTokens(rest.upToFirstOccurrenceOf(" ", false, false), ",", ""))
        if (r.getIntValue() > 0) m.ranks.push_back(static_cast<Id>(r.getIntValue()));
      m.name = rest.fromFirstOccurrenceOf(" ", false, false).trim().toStdString();
      if (m.id >= 1 && m.id <= LiveLevels::kMaxMixes) rankMixes_.push_back(std::move(m));
      continue;
    }
    if (isMixerKey(key)) {
      // From before the mixer was the machine's: the first organ file that
      // carries one gives it to the machine; after that they are left alone.
      if (!mixerInGlobal_) {
        applySettingsLine(key, val, sw);
        adoptMixer = true;
      }
      continue;
    }
    applySettingsLine(key, val, sw);
  }
  if (adoptMixer) markMixerDirty();
  placeRanksInGroups();
  keepRankMixes(std::move(rankMixes_));
  graph_.engineSwitch = sw;
  // A file from before "ownloading" held every loading line: one that differs
  // from the shared values is this organ's copy, and one that agrees follows them.
  if (loadingDiffersFromShared()) organOwnsLoading_ = true;
  return true;
}

juce::File MasterpieceProcessor::globalSettingsFile() const {
  return settingsRoot().getChildFile("settings.mpglobal");
}

juce::File MasterpieceProcessor::settingsRoot() {
  return mp::dataFolder();
}

void MasterpieceProcessor::saveEverythingPending() {
  // A layout of the split keyboard changed from the console, too.
  if (!savesHeld()) split_.service();
  if (takePending_.load(std::memory_order_acquire)) {
    const AudioLock audio(*this);
    applyTakenCapture();
  }
  saveCombinationsIfDirty();
  saveSettingsIfDirty();
  saveMidiMapIfDirty();
  saveMasterGainIfDirty();
  saveRememberedStateIfPending();
}

void MasterpieceProcessor::holdSavesUntilReload() {
  holdSaves_.store(true, std::memory_order_release);
  startOrganLines();
  dropUnsaved();
}

void MasterpieceProcessor::releaseSaves() {
  // What moved since the files were restored is older than they are, too.
  if (savesHeld()) dropUnsaved();
  holdSaves_.store(false, std::memory_order_release);
}

void MasterpieceProcessor::dropUnsaved() {
  for (auto* changed : {&combinationsDirty_, &settingsDirty_, &midiMapDirty_, &masterGainDirty_, &mixerDirty_,
                        &livePairsDirty_, &liveLevelsDirty_})
    changed->store(false, std::memory_order_release);
  rememberedMovedAtMs_.store(0u, std::memory_order_release);
}

bool MasterpieceProcessor::writeGlobalFile() const {
  if (savesHeld()) return false;
  // A performance check is trying settings of its own.
  if (polyphonyLifted_) {
    writeAfterCheck_.store(true);
    return true;
  }
  const auto f = globalSettingsFile();
  f.getParentDirectory().createDirectory();
  // Another instance may have saved a favourite since this one looked: its
  // list is the one written (#1486).
  refreshFavourites();
  juce::String text;
  text << "# Masterpiece defaults for organs that have no settings of their own\n";
  text << globalBody_;
  if (mixerInGlobal_) text << mixerLines();
  // A new key: the old one was written on every save, whether or not anyone
  // chose it, so it cannot tell a choice from a default. Only this one counts.
  text << "reopenlastorgan " << (reopenLastOrgan_ ? 1 : 0) << "\n";
  if (startFullScreen_) text << "startfullscreen 1\n";
  if (organsOpenOn_ != OrgansOpenOn::Console)
    text << "organsopenon " << (organsOpenOn_ == OrgansOpenOn::TwoPanels ? "twopanels" : "panel") << "\n";
  if (playersCrescendoAlways_) text << "playerscrescendo 1\n";
  if (stopGlow_) text << "stopglow 1\n";
  if (volumeStep() != 1.0f || volumeLow() != -40.0f || volumeHigh() != 24.0f)
    text << "volumebuttons " << juce::String(volumeStep(), 1) << " " << juce::String(volumeLow(), 1) << " "
         << juce::String(volumeHigh(), 1) << "\n";
  if (!mp::newKeyboardsIgnoreVelocity()) text << "newkeyboardsignorevelocity 0\n";
  if (sharedPistonCounts())
    text << "sharedpistoncounts " << sharedCounts_[0] << " " << sharedCounts_[1] << " " << sharedCounts_[2] << " "
         << sharedCounts_[3] << "\n";
  if (!consoleDivisionals_.empty()) {
    text << "consoledivisionals";
    for (const int n : consoleDivisionals_) text << " " << n;
    text << "\n";
  }
  for (const auto& t : savedTemperaments_) text << "savedtemperament " << juce::String::fromUTF8(t.c_str()) << "\n";
  if (!updateCheck_) text << "updatecheck 0\n";
  if (updateCheckedAt_ > 0) text << "updatecheckedat " << updateCheckedAt_ << "\n";
  if (remote_.enabled) text << "api 1\n";
  if (remote_.port != RemoteSettings{}.port) text << "apiport " << remote_.port << "\n";
  if (!remote_.allowChanges) text << "apiwrite 0\n";
  if (!remote_.token.empty()) text << "apitoken " << juce::String::fromUTF8(remote_.token.c_str()) << "\n";
  if (remote_.allowPowerOff) text << "apipoweroff 1\n";
  if (const auto lamp = readyLamp(); lamp.kind != MidiSourceKind::None)
    text << "readylamp " << (lamp.kind == MidiSourceKind::Note ? "note" : "cc") << " " << lamp.channel << " "
         << lamp.number << "\n";
  if (!loadMessage_.empty()) text << "loadmessage " << loadMessage() << "\n";
  if (!unloadMessage_.empty()) text << "unloadmessage " << unloadMessage() << "\n";
  if (!lampLit_.empty()) text << "readylamplit " << readyLampLitMessages() << "\n";
  if (!lampDark_.empty()) text << "readylampdark " << readyLampDarkMessages() << "\n";
  if (remote_.thisComputerOnly) text << "apilocal 1\n";
  if (remote_.sysex) text << "apisysex 1\n";
  if (remote_.sysexUnit != 0) text << "apisysexunit " << remote_.sysexUnit << "\n";
  if (remote_.osc) text << "apiosc 1\n";
  if (remote_.oscPort != RemoteSettings{}.oscPort) text << "apioscport " << remote_.oscPort << "\n";
  if (const float db = keepAliveDb_.load(std::memory_order_relaxed); db < 0.0f)
    text << "speakerkeepalive " << juce::String(db, 1) << "\n";
  if (startVolumeDb_ < 0.0f) text << "startvolume " << juce::String(startVolumeDb_, 1) << "\n";
  if (memoryLimitMB_ > 0) text << "memlimit " << memoryLimitMB_ << "\n";
  if (mp::memoryReserveMB() > 0) text << "memreserve " << mp::memoryReserveMB() << "\n";
  if (defaultEq_.on || !defaultEq_.flat()) text << "defaulteq " << juce::String(defaultEq_.toLine()) << "\n";
  for (const auto& line : eqPresets_.toLines()) text << juce::String::fromUTF8(line.c_str()) << "\n";
  if (polyphonyLimit() > 0) text << "polyphony " << polyphonyLimit() << "\n";
  if (autoVoicesOn_.load()) text << "autovoicelimit 1\n";
  if (runningOrgan_.getFullPathName().isNotEmpty())
    text << "running " << runningOrgan_.getFullPathName() << "\n";
  if (language_.isNotEmpty()) text << "language " << language_ << "\n";
  if (textSize_ != 100) text << "textsize " << textSize_ << "\n";
  if (textFont_.isNotEmpty()) text << "textfont " << textFont_ << "\n";
  if (style_.isNotEmpty()) text << "style " << style_ << "\n";
  for (const auto& [name, parts] : savedStyles_)
    text << "styleuser " << mp::ui::StyleParts::fromString(parts).fullString() << " " << name << "\n";
  text << "metronome " << juce::String(metronome_.tempo(), 1) << " " << metronome_.beatsPerBar() << " "
       << juce::String(metronome_.level(), 2) << " " << static_cast<int>(metronome_.sound()) << "\n";
  if (metronomePair_.load() > 0) text << "metronomeoutput " << metronomePair_.load() << "\n";
  if (metronomeWindow_.w > 0)
    text << "metronomewindow " << metronomeWindow_.x << " " << metronomeWindow_.y << "\n";
  // The limiter's three settings on one line: it is on or off, it holds the
  // output under a ceiling, and it lets the gain come back at a rate.
  text << "limiter " << (limiter_.enabled() ? 1 : 0) << " "
       << juce::String(limiter_.ceilingDb(), 1) << " "
       << juce::String(limiter_.releaseMs(), 0) << "\n";
  // The compressor's on one line too: on or off, threshold, ratio, attack,
  // release, make-up gain and the detector's high-pass.
  text << "compressor " << (compressor_.enabled() ? 1 : 0) << " "
       << juce::String(compressor_.thresholdDb(), 1) << " "
       << juce::String(compressor_.ratio(), 1) << " "
       << juce::String(compressor_.attackMs(), 0) << " "
       << juce::String(compressor_.releaseMs(), 0) << " "
       << juce::String(compressor_.makeupDb(), 1) << " "
       << compressor_.detectorHighPassHz() << "\n";
  text << "loadticks "
       << (loadTicks_.load(std::memory_order_acquire) ? 1 : 0) << "\n";
  if (cancelResetsKeyboards_.load()) text << "cancelresetskeyboards 1\n";
  if (emptyCombinationsClear_.load()) text << "emptycombinationsclear 1\n";
  if (stopsLeaveHeldNotes_.load()) text << "stopsleaveheldnotes 1\n";
  if (sustainPedal_.load()) text << "sustainpedal 1\n";
  if (pedalCoupled_.load()) text << "pedalcombinationscoupled 1\n";
  if (learnNoiseFilter_.load()) text << "learnnoisefilter 1\n";
  if (archiveOn_.load()) text << "archive 1\n";
  if (archiveSilence_ != 30) text << "archivesilence " << archiveSilence_ << "\n";
  if (archiveMegabytes_ != 500) text << "archivemb " << archiveMegabytes_ << "\n";
  if (archiveDays_ != 90) text << "archivedays " << archiveDays_ << "\n";
  if (combinationsOnTop_) text << "combinationsontop 1\n";
  if (combinationsView_ != 0) text << "combinationsview " << combinationsView_ << "\n";
  if (combinationsFolded_ != 0) text << "combinationsfolded " << combinationsFolded_ << "\n";
  if (frameButtons_ != 0) text << "framebuttons " << frameButtons_ << "\n";
  if (cacheWhilePlaying_.load()) text << "cachewhileplaying 1\n";
  if (playWhileLoading_.load() != playsWhileLoading_.load())
    text << "playwhileloading " << (playWhileLoading_.load() ? 1 : 0) << "\n";
  if (!keepMostUsed_.load()) text << "whenmemoryfull 0\n";
  if (loadFirst() != LoadFirst::LastSession) text << "loadfirst " << loadFirst_.load() << "\n";
  if (!countPlayed_.load()) text << "countplayed 0\n";
  if (!showLoadedStops_.load()) text << "showloadedstops 0\n";
  if (!tuneAtLoad_.load()) text << "tuneatload 0\n";
  text << "samplecache " << static_cast<int>(cacheMode_) << "\n";
  if (setOffAfterStore_.load()) text << "setoffafterstore 1\n";
  if (leaveBassAndMelody_) text << "pistonsleavebass 1\n";
  if (pistonsStayLit_) text << "pistonsstaylit 1\n";
  if (!showPlayedKeys_.load()) text << "showkeys 0\n";
  if (smallPagesFill_.load()) text << "smallpagesfill 1\n";
  if (touchScreen_.load()) text << "touchscreen 1\n";
  if (narrowStrips_.load()) text << "narrowstrips 1\n";
  if (!rememberWindowPlaces_.load()) text << "rememberwindows 0\n";
  // A program from before Standard reads it as Advanced.
  text << "displaymode "
       << (displayMode() == DisplayMode::Simple     ? "simple"
           : displayMode() == DisplayMode::Standard ? "standard"
                                                    : "professional")
       << "\n";
  // Written either way: on is the default since 0.7.11, and a player who
  // turned it off has to find it off.
  text << "fasterengine " << (fasterEngine_.load() ? 1 : 0) << "\n";
  // Written either way too: on is the default since 0.9.0.
  text << kRealtimeKey << " " << (realtimeThreads_.load() ? 1 : 0) << "\n";
  text << "everyprocessor " << (everyProcessor_.load() ? 1 : 0) << "\n";
  text << "quicksleep " << (quickSleep_.load() ? 1 : 0) << "\n";
  text << "fullclock " << (fullClock_.load() ? 1 : 0) << "\n";
  text << "rendersharing " << renderSharing_.load() << "\n";
  // "prefetchahead" since prefetch became the default: the older key wrote
  // its 0 for every player, and reads only when a check turned it on.
  text << "prefetchahead " << prefetchVoices_.load() << "\n";
  // #1483. A file from before has neither: unbound, the automatic count.
  text << "bindthreads " << (bindThreads_.load() ? 1 : 0) << "\n";
  text << "renderthreads " << renderThreadsChosen_.load() << "\n";
  if (!benchThroughCard_.load()) text << "benchcard 0\n";
  for (const auto& name : inputsOff_) text << "midiinputoff " << name << "\n";
  for (const auto& name : midiOutputNames_) text << "midioutput " << name << "\n";
  if (const auto page = scorePageMessage(); !(page == ScorePageMessage{}))
    text << "scorepage " << page.kind << " " << page.channel << " " << page.forward << " " << page.back << "\n";
  if (midiFeedback_) text << "midifeedback 1\n";
  if (midiSendsHoldEcho_) text << "midisendsholdecho 1\n";
  if (learnAlsoSends_) text << "learnalsosends 1\n";
  if (stepperLevels_) text << "stepperlevels 1\n";
  if (levelSize_ != 10) text << "levelsize " << levelSize_ << "\n";
  if (player_.ownDivisionalLevels()) text << "divisionallevels 1\n";
  if (levelsFromZero_) text << "levelsfromzero 1\n";
  if (stopListSize_ != 0) text << "stoplistsize " << stopListSize_ << "\n";
  if (pistonSize_ != 0) text << "pistonsize " << pistonSize_ << "\n";
  if (bigFrameNumber_) text << "bigframenumber 1\n";
  if (!showPlayerBar_) text << "playerbar 0\n";
  if (!topBar_.empty()) text << "topbar " << juce::String(topBar_) << "\n";
  if (showExpressionPedals_) text << "expressionpedals 1\n";
  if (midiFeedbackOn_.load() != 127 || midiFeedbackOff_.load() != -1)
    text << "midifeedbackvalues " << midiFeedbackOn_.load() << " " << midiFeedbackOff_.load() << "\n";
  if (consoleAsked_) text << "consoleasked 1\n";
  for (const auto& [role, channel] : defaultConsole_) {
    text << "consolechannel " << role << " " << channel;
    // The device last: its name can hold spaces.
    if (const auto dev = defaultConsoleDevice_.find(role); dev != defaultConsoleDevice_.end())
      text << " " << juce::String(dev->second);
    text << "\n";
  }
  for (const auto& lib : libraries_)
    text << "library " << lib.getFullPathName() << "\n";
  // The prefix last: it is hex bytes with spaces between them.
  text << "lcd " << (lcdSetup_.on ? 1 : 0) << " " << lcdSetup_.displayNumber << " " << lcdSetup_.width;
  for (int item : lcdSetup_.lines) text << " " << item;
  text << " " << lcdSetup_.prefix << "\n";
  if (lcdSetup_.colour != 1) text << "lcdcolour " << lcdSetup_.colour << "\n";
  if (cacheDir_.getFullPathName().isNotEmpty())
    text << "cachedir " << cacheDir_.getFullPathName() << "\n";
  if (organsDir_.getFullPathName().isNotEmpty())
    text << "organsfolder " << organsDir_.getFullPathName() << "\n";
  if (organsFolderConfirmed_) text << "organsfolderconfirmed 1\n";
  if (packageDir_.getFullPathName().isNotEmpty())
    text << "packagedir " << packageDir_.getFullPathName() << "\n";
  if (backupDir_.getFullPathName().isNotEmpty())
    text << "backupdir " << backupDir_.getFullPathName() << "\n";
  if (lastOrgan_.getFullPathName().isNotEmpty())
    text << "lastorgan " << lastOrgan_.getFullPathName() << "\n";
  if (openFolder_.getFullPathName().isNotEmpty())
    text << "openfolder " << openFolder_.getFullPathName() << "\n";
  for (const auto& [kind, folder] : dialogFolders_)
    if (folder.getFullPathName().isNotEmpty())
      text << "dialogfolder " << kind << " " << folder.getFullPathName() << "\n";

  // Favourites are global by nature: the point of one is to get to a
  // DIFFERENT organ, so storing them inside the organ being left would be
  // useless. The target goes last on the line because a path can contain
  // spaces, and a bar separates it from the name because both are free text.
  for (auto kind : {FavouriteKind::Organ, FavouriteKind::Temperament,
                    FavouriteKind::CombinationSet}) {
    const auto& bank = favourites_.bank(kind);
    for (int slot : bank.used()) {
      const auto& fav = bank.at(slot);
      text << "favourite " << Favourites::kindKey(kind) << " " << slot << " "
           << juce::String(fav.name).replaceCharacter('|', '/') << " | "
           << juce::String(fav.target) << "\n";
      if (fav.uses > 0)
        text << "favouriteuse " << Favourites::kindKey(kind) << " " << slot << " " << fav.uses << " "
             << juce::String(static_cast<juce::int64>(fav.lastUsed)) << "\n";
    }
  }
  if (favouriteSort_ != FavouriteSort::Slot) text << "favouritesort " << static_cast<int>(favouriteSort_) << "\n";
  for (const auto& path : favouriteOffered_) text << "favouriteoffered " << juce::String::fromUTF8(path.c_str()) << "\n";
  // "lasttab <tab> | <organ path>": the path last, it can hold spaces.
  for (const auto& [path, tab] : lastTabs_)
    if (!tab.empty())
      text << "lasttab " << juce::String::fromUTF8(tab.c_str()).replaceCharacter('|', '/') << " | "
           << juce::String::fromUTF8(path.c_str()) << "\n";
  // "hiddentab <page> | <organ path>", one line a page.
  for (const auto& [path, pages] : hiddenTabs_)
    for (const auto& page : pages)
      text << "hiddentab " << juce::String::fromUTF8(page.c_str()).replaceCharacter('|', '/') << " | "
           << juce::String::fromUTF8(path.c_str()) << "\n";
  const bool written = mp::writeTextFile(f, text);
  if (written) {
    globalSeen_ = f.loadFileAsString();
    globalSeenSet_ = true;
  }
  return written;
}

namespace {
// A saved path in an earlier iPhone or iPad app folder, as the same place in
// the current one (#1638); any other path as it is.
juce::String inThisAppFolder(const juce::String& path) {
  const auto home = juce::File::getSpecialLocation(juce::File::userHomeDirectory).getFullPathName();
  return juce::String::fromUTF8(
      mp::inCurrentAppFolder(path.toStdString(), home.toStdString()).c_str());
}
}  // namespace

bool MasterpieceProcessor::readFavouriteLine(const juce::String& key, const juce::String& val, Favourites& favs,
                                             std::set<std::string>& offered) {
  if (key == "favourite") {
    // "favourite <kind> <slot> <name> | <target>". The bar separates them
    // because both halves are free text and the target can contain spaces;
    // a bar inside a name is rewritten on the way out rather than escaped.
    auto rest = val.trim();
    const auto kindKey = rest.upToFirstOccurrenceOf(" ", false, false).trim();
    rest = rest.fromFirstOccurrenceOf(" ", false, false);
    const int slot = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue();
    rest = rest.fromFirstOccurrenceOf(" ", false, false);
    Favourite fav;
    fav.name = rest.upToFirstOccurrenceOf("|", false, false).trim().toStdString();
    fav.target = inThisAppFolder(rest.fromFirstOccurrenceOf("|", false, false).trim()).toStdString();
    if (slot > 0 && !fav.target.empty())
      favs.bank(Favourites::kindFromKey(kindKey.toStdString())).set(slot, std::move(fav));
    return true;
  }
  if (key == "favouriteuse") {
    // "favouriteuse <kind> <slot> <uses> <last used>", after its favourite.
    const auto parts = juce::StringArray::fromTokens(val, " ", "");
    if (parts.size() == 4) {
      auto& bank = favs.bank(Favourites::kindFromKey(parts[0].toStdString()));
      const int slot = parts[1].getIntValue();
      auto fav = bank.at(slot);
      fav.uses = parts[2].getIntValue();
      fav.lastUsed = parts[3].getLargeIntValue();
      if (!fav.empty()) bank.set(slot, std::move(fav));
    }
    return true;
  }
  if (key == "favouriteoffered") {
    if (val.isNotEmpty()) offered.insert(val.toStdString());
    return true;
  }
  return false;
}

bool MasterpieceProcessor::refreshFavourites() const {
  const auto f = globalSettingsFile();
  if (!f.existsAsFile()) return false;
  // A plugin reads the global file only with its first organ: until then
  // the list on disk is the list, unless favourites were set here already.
  if (!globalSeenSet_ && (favourites_.organs.count() > 0 || favourites_.temperaments.count() > 0 ||
                          favourites_.combinationSets.count() > 0 || !favouriteOffered_.empty()))
    return false;
  const auto now = f.loadFileAsString();
  if (globalSeenSet_ && now == globalSeen_) return false;
  globalSeenSet_ = true;
  globalSeen_ = now;
  Favourites favs;
  std::set<std::string> offered;
  for (const auto& line : juce::StringArray::fromLines(now)) {
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    const auto val = line.fromFirstOccurrenceOf(" ", false, false).trim();
    readFavouriteLine(key, val, favs, offered);
  }
  // This instance's openings since it last wrote stay counted.
  for (auto kind : {FavouriteKind::Organ, FavouriteKind::Temperament, FavouriteKind::CombinationSet}) {
    auto& bank = favs.bank(kind);
    const auto& mine = favourites_.bank(kind);
    for (int slot : bank.used()) {
      const int was = mine.slotOf(bank.at(slot).target);
      if (was == 0) continue;
      auto fav = bank.at(slot);
      fav.uses = std::max(fav.uses, mine.at(was).uses);
      fav.lastUsed = std::max(fav.lastUsed, mine.at(was).lastUsed);
      bank.set(slot, std::move(fav));
    }
  }
  favourites_ = std::move(favs);
  favouriteOffered_ = std::move(offered);
  return true;
}

bool MasterpieceProcessor::saveGlobalDefaults() {
  // The one place the live state becomes everyone's starting point, and it
  // happens only because a player asked for it.
  // Every setting but the master volume, which stays the organ's (#1526), and
  // what names a part of one organ: its samples' folder, its manuals, its
  // divisions. With an organ open, its couplers and its room are its own as
  // well, and the file keeps those it had.
  // The sound realism and the organ cache are written as they are now: the
  // organ's own file writes them only where they differ from the defaults.
  juce::String body;
  const bool organOpen = loadedOdf_ != juce::File();
  for (const auto& line : juce::StringArray::fromLines(settingsBody())) {
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    if (line.isNotEmpty() && key != "gain" && key != "windrealism" && key != "organcache" && !isOneOrgansLine(key))
      body << (organOpen && !isLoadingKey(key) ? startOf(key) : line) << "\n";
  }
  defaultWindRealism_ = windRealism();
  defaultOrganCache_ = organCache_;
  if (defaultWindRealism_ != 1) body << "windrealism " << defaultWindRealism_ << "\n";
  if (defaultOrganCache_ != OrganCache::AsProgram) body << "organcache " << organCacheLine(defaultOrganCache_) << "\n";
  globalBody_ = body;
  return writeGlobalFile();
}

namespace {
juce::Array<juce::File> organSettingsFiles() {
  return mp::dataFolder().getChildFile("organs").findChildFiles(juce::File::findFiles, false, "*.mporgan");
}
}  // namespace

int MasterpieceProcessor::nextSpeakerGroupId() const {
  int last = 0;
  for (const auto& g : mixer_.groups) last = juce::jmax(last, g.groupId);
  for (const auto& f : organSettingsFiles())
    for (const auto& line : juce::StringArray::fromLines(f.loadFileAsString()))
      if (line.startsWith("route ") && line.contains(" group ")) last = juce::jmax(last, line.getTrailingIntValue());
  return last + 1;
}

int MasterpieceProcessor::organsWithOwnLoading() const {
  const auto defaults = sharedLoading();
  int count = 0;
  const auto open = loadedOdf_ == juce::File() ? juce::File() : settingsFileFor(loadedOdf_);
  for (const auto& f : organSettingsFiles())
    for (const auto& line : juce::StringArray::fromLines(f.loadFileAsString())) {
      if (f == open) break;  // the organ open now has its own buttons
      const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
      if (key == "ownloading" && line.getTrailingIntValue() != 0) {
        ++count;
        break;
      }
      if (!isLoadingKey(key)) continue;
      const auto is = defaults.find(key);
      if (is != defaults.end() && is->second == line.fromFirstOccurrenceOf(" ", false, false).trim()) continue;
      ++count;
      break;
    }
  return count;
}

int MasterpieceProcessor::useDefaultLoadingForEveryOrgan() {
  int count = 0;
  const auto open = loadedOdf_ == juce::File() ? juce::File() : settingsFileFor(loadedOdf_);
  for (const auto& f : organSettingsFiles()) {
    if (f == open) continue;
    juce::String kept;
    bool any = false;
    for (const auto& line : juce::StringArray::fromLines(f.loadFileAsString())) {
      const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
      if (isLoadingKey(key) || key == "ownloading") any = true;
      else if (line.isNotEmpty()) kept << line << "\n";
    }
    if (any && mp::writeTextFile(f, kept)) ++count;
  }
  return count;
}

bool MasterpieceProcessor::readLoadingLine(const juce::String& key, const juce::String& val) {
  if (key == "playwhileloading") {
    playWhileLoading_.store(val.getIntValue() != 0);
  } else if (key == "whenmemoryfull") {
    keepMostUsed_.store(val.getIntValue() != 0);
  } else if (key == "loadfirst") {
    loadFirst_.store(juce::jlimit(1, 4, val.getIntValue()));
  } else if (key == "countplayed") {
    countPlayed_.store(val.getIntValue() != 0);
  } else if (key == "showloadedstops") {
    showLoadedStops_.store(val.getIntValue() != 0);
  } else {
    return false;
  }
  return true;
}

bool MasterpieceProcessor::readArchiveLine(const juce::String& key, const juce::String& val) {
  if (key == "archive") {
    archiveOn_.store(val.getIntValue() != 0);
  } else if (key == "archivesilence") {
    archiveSilence_ = juce::jlimit(10, 600, val.getIntValue());
  } else if (key == "archivemb") {
    archiveMegabytes_ = juce::jmax(1, val.getIntValue());
  } else if (key == "archivedays") {
    archiveDays_ = juce::jmax(1, val.getIntValue());
  } else {
    return false;
  }
  return true;
}

void MasterpieceProcessor::applyChosenLanguage() {
  const auto f = globalSettingsFile();
  if (f.existsAsFile())
    for (const auto& line : juce::StringArray::fromLines(f.loadFileAsString())) {
      const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
      const auto val = line.fromFirstOccurrenceOf(" ", false, false).trim();
      if (key == "language") language_ = val.toLowerCase();
      else if (key == "textsize") textSize_ = juce::jlimit(100, 200, val.getIntValue());
      else if (key == "textfont") textFont_ = val;
      else readStyleLine(key, val);
    }
  applyLanguage(language_);
}

void MasterpieceProcessor::readMixerLines(const std::vector<std::pair<juce::String, juce::String>>& lines) {
  const AudioLock audio(*this);
  // The organ's routes are not in this file, and stay.
  auto routes = std::move(mixer_.rankRoutings);
  mixer_ = MixerConfig::stereoDefault();
  mixer_.rankRoutings = std::move(routes);
  savedPairLevels_.clear();
  for (int i = 0; i < LiveLevels::kMaxPairs; ++i)
    if (liveLevels_.pair(i) != LiveLevels::kFull) liveLevels_.setPair(i, LiveLevels::kFull);
  mixerInGlobal_ = !lines.empty();
  auto sw = graph_.engineSwitch;
  mixerReading_ = true;
  for (const auto& [key, value] : lines) applySettingsLine(key, value, sw);
  mixerReading_ = false;
  refreshMixerBuses();
}

bool MasterpieceProcessor::loadGlobalDefaults() {
  const auto f = globalSettingsFile();
  if (!f.existsAsFile()) {
    globalsReadOnce_ = true;  // a first start: nothing can have crashed
    applyLanguage(language_);
    return false;
  }

  // The file is the whole mixer, and what it does not name is not there: a
  // change it does not hold yet goes into it first. Where it cannot, in a file
  // that was never read or on a full disk, the mixer in memory stays. A file
  // just restored is newer than what is in memory.
  bool readMixer = true;
  if (!savesHeld() &&
      (mixerDirty_.load(std::memory_order_acquire) || livePairsDirty_.load(std::memory_order_acquire))) {
    readMixer = globalsReadOnce_;
    if (readMixer) {
      mixerInGlobal_ = true;
      readMixer = writeGlobalFile();
    }
    if (readMixer) {
      mixerDirty_.store(false, std::memory_order_release);
      livePairsDirty_.store(false, std::memory_order_release);
    }
  }

  juce::String body;
  auto sw = graph_.engineSwitch;
  // Settings written before the display mode existed: every one stays shown.
  displayMode_.store(DisplayMode::Advanced);
  // Off unless the file keeps them (#1509).
  sharedCounts_[0] = sharedCounts_[1] = sharedCounts_[2] = 0;
  sharedCounts_[3] = -1;
  consoleDivisionals_.clear();
  defaultWindRealism_ = 1;
  defaultOrganCache_ = OrganCache::AsProgram;
  startVolumeDb_ = 0.0f;
  cacheMode_ = SampleLibrary::CacheMode::PerOrgan;
  // The file holds them all, so a second read must not add them twice.
  eqPresets_.clearOwn();
  savedTemperaments_.clear();
  midiOutputNames_.clear();
  // The favourites, shared with every instance (#1486): read when the file
  // changed since this instance last read or wrote it.
  refreshFavourites();
  const auto fileText = f.loadFileAsString();
  globalSeen_ = fileText;
  globalSeenSet_ = true;
  std::vector<std::pair<juce::String, juce::String>> mixerLinesRead;
  for (const auto& line : settingsLines(fileText)) {
    if (line.trim().isEmpty() || line.trimStart().startsWith("#")) continue;
    const auto key = line.upToFirstOccurrenceOf(" ", false, false).trim();
    // A path may contain spaces, so the value is taken whole, not tokenised.
    const auto val = line.fromFirstOccurrenceOf(" ", false, false).trim();
    if (key == "reopenlast") {
      // Superseded by reopenlastorgan: dropped, so everyone starts with the
      // reopen off and turns it on only by choosing to.
    } else if (key == "reopenlastorgan") {
      reopenLastOrgan_ = val.getIntValue() != 0;
    } else if (key == "stopglow") {
      stopGlow_ = val.getIntValue() != 0;
    } else if (key == "volumebuttons") {
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      if (parts.size() >= 3) {
        volumeStepDb_.store(juce::jlimit(0.1f, 12.0f, parts[0].getFloatValue()));
        volumeLowDb_.store(juce::jlimit(-40.0f, 24.0f, parts[1].getFloatValue()));
        volumeHighDb_.store(juce::jlimit(-40.0f, 24.0f, parts[2].getFloatValue()));
      }
    } else if (key == "playerscrescendo") {
      playersCrescendoAlways_ = val.getIntValue() != 0;
    } else if (key == "startfullscreen") {
      startFullScreen_ = val.getIntValue() != 0;
    } else if (key == "organsopenon") {
      organsOpenOn_ = val == "panel"       ? OrgansOpenOn::Panel
                      : val == "twopanels" ? OrgansOpenOn::TwoPanels
                                           : OrgansOpenOn::Console;
    } else if (key == "windrealism" || key == "organcache") {
      // Defaults for an organ's own settings (#1774): read here, kept with
      // the rest of the defaults, and given to each organ as it loads.
      if (key == "windrealism") defaultWindRealism_ = juce::jlimit(1, 3, val.getIntValue());
      else defaultOrganCache_ = organCacheFromLine(val);
      body << line << "\n";
    } else if (key == "newkeyboardsignorevelocity") {
      mp::setNewKeyboardsIgnoreVelocity(val.getIntValue() != 0);
    } else if (key == "sharedpistoncounts") {
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      for (int i = 0; i < 3; ++i) sharedCounts_[i] = i < parts.size() ? std::max(0, parts[i].getIntValue()) : 0;
      // The scoped pistons' count came later (#1774): a file without it
      // leaves each organ its own until the next change.
      sharedCounts_[3] = parts.size() > 3 ? std::max(0, parts[3].getIntValue()) : -1;
    } else if (key == "consoledivisionals") {
      for (const auto& n : juce::StringArray::fromTokens(val, " ", ""))
        if (n.isNotEmpty() && n.containsOnly("0123456789")) consoleDivisionals_.insert(n.getIntValue());
    } else if (key == "savedtemperament") {
      const std::string choice = val.trim().toStdString();
      std::string name;
      std::array<double, 12> cents{};
      if (choice.rfind("cents:", 0) == 0 && parseCents(choice.substr(6), name, cents))
        savedTemperaments_.push_back(choice);
    } else if (key == "updatecheck") {
      updateCheck_ = val.getIntValue() != 0;
    } else if (key == "api") {
      remote_.enabled = val.getIntValue() != 0;
    } else if (key == "apiport") {
      remote_.port = juce::jlimit(1, 65535, val.getIntValue());
    } else if (key == "apiwrite") {
      remote_.allowChanges = val.getIntValue() != 0;
    } else if (key == "apitoken") {
      remote_.token = val.toStdString();
    } else if (key == "apipoweroff") {
      remote_.allowPowerOff = val.getIntValue() != 0;
    } else if (key == "readylamp") {
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      ReadyLamp lamp;
      if (parts.size() >= 3 && (parts[0] == "note" || parts[0] == "cc")) {
        lamp.kind = parts[0] == "note" ? MidiSourceKind::Note : MidiSourceKind::ControlChange;
        lamp.channel = juce::jlimit(1, 16, parts[1].getIntValue());
        lamp.number = juce::jlimit(0, 127, parts[2].getIntValue());
      }
      lampKind_.store(static_cast<int>(lamp.kind), std::memory_order_relaxed);
      lampChannel_.store(lamp.channel, std::memory_order_relaxed);
      lampNumber_.store(lamp.number, std::memory_order_relaxed);
    } else if (key == "loadmessage") {
      std::vector<uint8_t> bytes;
      if (parseMidiText(val.toStdString(), bytes)) loadMessage_ = std::move(bytes);
    } else if (key == "unloadmessage") {
      std::vector<uint8_t> bytes;
      if (parseMidiText(val.toStdString(), bytes)) unloadMessage_ = std::move(bytes);
    } else if (key == "readylamplit" || key == "readylampdark") {
      std::vector<uint8_t> bytes;
      if (parseMidiText(val.toStdString(), bytes)) (key == "readylamplit" ? lampLit_ : lampDark_) = std::move(bytes);
    } else if (key == "apilocal") {
      remote_.thisComputerOnly = val.getIntValue() != 0;
    } else if (key == "apisysex") {
      remote_.sysex = val.getIntValue() != 0;
    } else if (key == "apisysexunit") {
      remote_.sysexUnit = juce::jlimit(0, 126, val.getIntValue());
    } else if (key == "apiosc") {
      remote_.osc = val.getIntValue() != 0;
    } else if (key == "apioscport") {
      remote_.oscPort = juce::jlimit(1, 65535, val.getIntValue());
    } else if (key == "updatecheckedat") {
      updateCheckedAt_ = val.getLargeIntValue();
    } else if (key == "startvolume") {
      startVolumeDb_ = juce::jlimit(-40.0f, 0.0f, val.getFloatValue());
    } else if (key == "speakerkeepalive") {
      const float db = val.getFloatValue();
      keepAliveDb_.store(db < 0.0f ? juce::jlimit(-80.0f, -40.0f, db) : 0.0f,
                         std::memory_order_relaxed);
    } else if (key == "memlimit") {
      memoryLimitMB_ = std::max(0, val.getIntValue());
    } else if (key == "memreserve") {
      mp::setMemoryReserveMB(val.getIntValue());
    } else if (key == "polyphony") {
      polyphony_ = std::max(0, val.getIntValue());
    } else if (key == "autovoicelimit") {
      autoVoicesOn_.store(val.getIntValue() != 0);
    } else if (key == "running") {
      // Still here at the first read of a session: the last one did not exit
      // cleanly. Every later read finds this session's own entry, which says
      // nothing about a crash.
      if (!globalsReadOnce_) crashedOrgan_ = juce::File(val);
    } else if (key == "consolechannel") {
      // "consolechannel <role> <channel> [<device>]": the player's own console.
      const int role = val.upToFirstOccurrenceOf(" ", false, false).getIntValue();
      const auto rest = val.fromFirstOccurrenceOf(" ", false, false);
      const int channel = rest.upToFirstOccurrenceOf(" ", false, false).getIntValue();
      const auto device = rest.containsChar(' ') ? rest.fromFirstOccurrenceOf(" ", false, false).trim() : juce::String();
      if (role >= 0 && role < 16 && channel >= 1 && channel <= 16) {
        defaultConsole_[role] = channel;
        if (device.isNotEmpty()) defaultConsoleDevice_[role] = device.toStdString();
        else defaultConsoleDevice_.erase(role);
      }
    } else if (key == "consoleasked") {
      consoleAsked_ = val.getIntValue() != 0;
    } else if (key == "language") {
      language_ = val.toLowerCase();
    } else if (key == "textsize") {
      textSize_ = juce::jlimit(100, 200, val.getIntValue());
    } else if (key == "textfont") {
      textFont_ = val;
    } else if (readStyleLine(key, val)) {
    } else if (key == "loadticks") {
      loadTicks_.store(val.getIntValue() != 0, std::memory_order_release);
    } else if (key == "cancelresetskeyboards") {
      cancelResetsKeyboards_.store(val.getIntValue() != 0);
    } else if (key == "emptycombinationsclear") {
      emptyCombinationsClear_.store(val.getIntValue() != 0);
    } else if (key == "stopsleaveheldnotes") {
      stopsLeaveHeldNotes_.store(val.getIntValue() != 0);
    } else if (key == "sustainpedal") {
      sustainPedal_.store(val.getIntValue() != 0);
    } else if (key == "pedalcombinationscoupled") {
      pedalCoupled_.store(val.getIntValue() != 0);
    } else if (key == "learnnoisefilter") {
      learnNoiseFilter_.store(val.getIntValue() != 0);
    } else if (readLoadingLine(key, val) || readArchiveLine(key, val)) {
      // Read there: one chain of these is as long as the compiler takes.
    } else if (key == "cachewhileplaying") {
      cacheWhilePlaying_.store(val.getIntValue() != 0);
    } else if (key == "tuneatload") {
      tuneAtLoad_.store(val.getIntValue() != 0);
    } else if (key == "samplecache" || key == "cache") {
      // "cache" is the line "Save as global defaults" wrote before the
      // choice was the program's; "samplecache" is written after the
      // defaults, so where both are present it is the one that holds.
      // The single shared cache is gone (#1033): an organ's cache was
      // replaced by the next organ's, so it is read as one per organ.
      cacheMode_ = val.getIntValue() == 0 ? SampleLibrary::CacheMode::Off : SampleLibrary::CacheMode::PerOrgan;
    } else if (key == "combinationsontop") {
      combinationsOnTop_ = val.getIntValue() != 0;
    } else if (key == "combinationsview") {
      combinationsView_ = juce::jlimit(0, 2, val.getIntValue());
    } else if (key == "combinationsfolded") {
      combinationsFolded_ = val.getIntValue();
    } else if (key == "framebuttons") {
      frameButtons_ = juce::jlimit(0, 100, val.getIntValue()) / 10 * 10;
    } else if (key == "setoffafterstore") {
      setOffAfterStore_.store(val.getIntValue() != 0);
    } else if (key == "pistonsleavebass") {
      leaveBassAndMelody_ = val.getIntValue() != 0;
      player_.setLeaveBassAndMelody(leaveBassAndMelody_);
    } else if (key == "pistonsstaylit") {
      pistonsStayLit_ = val.getIntValue() != 0;
      player_.setKeepLit(pistonsStayLit_);
    } else if (key == "showkeys") {
      showPlayedKeys_.store(val.getIntValue() != 0);
    } else if (key == "narrowstrips") {
      narrowStrips_.store(val.getIntValue() != 0);
    } else if (key == "displaymode") {
      const auto mode = val.trim();
      displayMode_.store(mode == "simple"     ? DisplayMode::Simple
                         : mode == "standard" ? DisplayMode::Standard
                                              : DisplayMode::Advanced);
    } else if (key == "smallpagesfill") {
      smallPagesFill_.store(val.getIntValue() != 0);
    } else if (key == "touchscreen") {
      touchScreen_.store(val.getIntValue() != 0);
    } else if (key == "rememberwindows") {
      rememberWindowPlaces_.store(val.getIntValue() != 0);
    } else if (key == "fasterengine") {
      fasterEngine_.store(val.getIntValue() != 0);
    } else if (key == kRealtimeKey) {
      realtimeThreads_.store(val.getIntValue() != 0 && realtime::supported());
      if (realtimeThreads_.load()) {
        voices_.setWorkerHook([this] { realtimeHere(); });
        realtimeGeneration_.fetch_add(1);
      }
    } else if (key == "everyprocessor") {
      // The audio is running by the time the file is read at start: the
      // workers it started are started again for the saved choice.
      const bool every = val.getIntValue() != 0;
      if (everyProcessor_.exchange(every) != every) {
        const AudioLock lock(*this);
        startRenderThreads(maxBlock_);
      }
    } else if (key == "quicksleep") {
      const bool quick = val.getIntValue() != 0;
      if (quickSleep_.exchange(quick) != quick) {
        const AudioLock lock(*this);
        startRenderThreads(maxBlock_);
      }
    } else if (key == "fullclock") {
      const bool full = val.getIntValue() != 0;
      if (fullClock_.exchange(full) != full) applyFullClock();
    } else if (key == "rendersharing" || key == "prefetchahead" ||
               (key == "prefetchvoices" && val.getIntValue() > 0)) {
      const int v = key == "rendersharing" ? std::clamp(val.getIntValue(), 0, 2) : std::clamp(val.getIntValue(), 0, 16);
      auto& to = key == "rendersharing" ? renderSharing_ : prefetchVoices_;
      if (to.exchange(v) != v) {
        const AudioLock lock(*this);
        startRenderThreads(maxBlock_);
      }
    } else if (key == "bindthreads") {
      bindThreads_.store(val.getIntValue() != 0 && bindThreadsSupported());
      voices_.setWorkerHook([this] { realtimeHere(); });
    } else if (key == "benchcard") {
      benchThroughCard_.store(val.getIntValue() != 0);
    } else if (key == "renderthreads") {
      const int threads = std::clamp(val.getIntValue(), 0, kMaxRenderThreads);
      if (renderThreadsChosen_.exchange(threads) != threads) {
        const AudioLock lock(*this);
        startRenderThreads(maxBlock_);
      }
    } else if (key == "midiinputoff") {
      if (val.isNotEmpty()) inputsOff_.addIfNotAlreadyThere(val);
    } else if (key == "scorepage") {
      const auto f = juce::StringArray::fromTokens(val, " ", "");
      if (f.size() == 4) {
        ScorePageMessage m;
        m.kind = juce::jlimit(0, 2, f[0].getIntValue());
        m.channel = juce::jlimit(1, 16, f[1].getIntValue());
        m.forward = juce::jlimit(0, 127, f[2].getIntValue());
        m.back = juce::jlimit(0, 127, f[3].getIntValue());
        scorePage_.store(packScorePage(m), std::memory_order_release);
      }
    } else if (key == "midioutput") {
      if (val.isNotEmpty()) midiOutputNames_.addIfNotAlreadyThere(val);  // opened by the application at start
    } else if (key == "midifeedback") {
      midiFeedback_ = val.getIntValue() != 0;
    } else if (key == "stepperlevels") {
      stepperLevels_ = val.getIntValue() != 0;
    } else if (key == "levelsfromzero") {
      levelsFromZero_ = val.getIntValue() != 0;
    } else if (key == "stoplistsize") {
      stopListSize_ = std::clamp(val.getIntValue(), 0, kMaxViewSize);
    } else if (key == "pistonsize") {
      pistonSize_ = std::clamp(val.getIntValue(), 0, kMaxViewSize);
    } else if (key == "expressionpedals") {
      showExpressionPedals_ = val.getIntValue() != 0;
    } else if (key == "bigframenumber") {
      bigFrameNumber_ = val.getIntValue() != 0;
    } else if (key == "playerbar") {
      showPlayerBar_ = val.getIntValue() != 0;
    } else if (key == "topbar") {
      topBar_ = val.trim().toStdString();
    } else if (key == "divisionallevels") {
      player_.setOwnDivisionalLevels(val.getIntValue() != 0);
    } else if (key == "levelsize") {
      levelSize_ = std::clamp(val.getIntValue(), 1, kMaxLevelSize);
    } else if (key == "learnalsosends") {
      learnAlsoSends_ = val.getIntValue() != 0;
    } else if (key == "midisendsholdecho") {
      midiSendsHoldEcho_ = val.getIntValue() != 0;
    } else if (key == "midifeedbackvalues") {
      const auto f = juce::StringArray::fromTokens(val, " ", "");
      if (f.size() >= 2) {
        midiFeedbackOn_.store(juce::jlimit(1, 127, f[0].getIntValue()));
        midiFeedbackOff_.store(juce::jlimit(-1, 127, f[1].getIntValue()));
      }
    } else if (key == "library") {
      const juce::File dir(inThisAppFolder(val));
      if (val.isNotEmpty() &&
          std::find(libraries_.begin(), libraries_.end(), dir) == libraries_.end())
        libraries_.push_back(dir);
    } else if (key == "lcdcolour") {
      lcdSetup_.colour = juce::jlimit(0, 7, val.getIntValue());
      applyLcdSetup();
    } else if (key == "lcd") {
      // "lcd <on> <display> <width> <line1..line4> <prefix bytes...>"
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      if (parts.size() >= 8) {
        LcdSetup s;
        s.on = parts[0].getIntValue() != 0;
        s.displayNumber = parts[1].getIntValue();
        s.width = parts[2].getIntValue();
        for (size_t i = 0; i < s.lines.size(); ++i) s.lines[i] = parts[3 + static_cast<int>(i)].getIntValue();
        juce::StringArray prefix;
        for (int i = 7; i < parts.size(); ++i) prefix.add(parts[i]);
        s.prefix = prefix.joinIntoString(" ");
        s.colour = lcdSetup_.colour;
        lcdSetup_ = s;
        applyLcdSetup();
      }
    } else if (key == "cachedir") {
      // A path, taken whole: the sample cache can be gigabytes, and a player
      // with a small fast disk and a large slow one wants to choose which of
      // them holds it.
      cacheDir_ = val.isEmpty() ? juce::File() : juce::File(inThisAppFolder(val));
    } else if (key == "organsfolder") {
      // A whole path only. Since JUCE 9.0.5, "/foo" counts as absolute on
      // Windows too, on the current drive: a folder from a Linux or Mac
      // settings file stays refused there, as before.
      bool whole = juce::File::isAbsolutePath(val);
 #if JUCE_WINDOWS
      whole = whole && !val.startsWithChar('/');
 #endif
      organsDir_ = val.isEmpty() || !whole ? juce::File() : juce::File(inThisAppFolder(val));
    } else if (key == "organsfolderconfirmed") {
      organsFolderConfirmed_ = val.getIntValue() != 0;
    } else if (key == "defaulteq") {
      VoicingEqSettings eq;
      if (eq.fromLine(val.toStdString())) defaultEq_ = eq;
    } else if (key == "eqpreset") {
      eqPresets_.readLine(val.toStdString());
    } else if (key == "eqpresetshape") {
      eqPresets_.readShapeLine(val.toStdString());
    } else if (key == "eqpresetnext") {
      eqPresets_.readNext(val.getIntValue());
    } else if (key == "packagedir") {
      packageDir_ = val.isEmpty() ? juce::File() : juce::File(inThisAppFolder(val));
    } else if (key == "backupdir") {
      backupDir_ = val.isEmpty() ? juce::File() : juce::File(inThisAppFolder(val));
    } else if (key == "lastorgan") {
      lastOrgan_ = juce::File(inThisAppFolder(val));
    } else if (key == "metronome") {
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      if (parts.size() >= 3) {
        metronome_.setTempo(parts[0].getDoubleValue());
        metronome_.setBeatsPerBar(parts[1].getIntValue());
        metronome_.setLevel(static_cast<float>(parts[2].getDoubleValue()));
        // The sound came later (#1181): a line without it is the beep.
        metronome_.setSound(static_cast<Metronome::Sound>(parts.size() >= 4 ? parts[3].getIntValue() : 0));
      }
    } else if (key == "metronomeoutput") {
      setMetronomePair(val.getIntValue());
    } else if (key == "metronomewindow") {
      const auto tok = juce::StringArray::fromTokens(val, " ", "");
      if (tok.size() >= 2) metronomeWindow_ = {tok[0].getIntValue(), tok[1].getIntValue(), 1, 1, false};
    } else if (key == "limiter") {
      // "limiter <on> <ceilingDb> <releaseMs>". The two settings are read
      // whatever the switch says, so a player who turned the limiter off
      // and on again finds the ceiling and the rate they had chosen.
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      if (parts.size() >= 3) {
        limiter_.setCeilingDb(static_cast<float>(parts[1].getDoubleValue()));
        limiter_.setReleaseMs(static_cast<float>(parts[2].getDoubleValue()));
        limiter_.setEnabled(parts[0].getIntValue() != 0);
      }
    } else if (key == "compressor") {
      // "compressor <on> <thresholdDb> <ratio> <attackMs> <releaseMs>
      // <makeupDb> <highPassHz>", the settings kept whatever the switch says.
      const auto parts = juce::StringArray::fromTokens(val, " ", "");
      if (parts.size() >= 7) {
        compressor_.setThresholdDb(static_cast<float>(parts[1].getDoubleValue()));
        compressor_.setRatio(static_cast<float>(parts[2].getDoubleValue()));
        compressor_.setAttackMs(static_cast<float>(parts[3].getDoubleValue()));
        compressor_.setReleaseMs(static_cast<float>(parts[4].getDoubleValue()));
        compressor_.setMakeupDb(static_cast<float>(parts[5].getDoubleValue()));
        compressor_.setDetectorHighPassHz(parts[6].getIntValue());
        compressor_.setEnabled(parts[0].getIntValue() != 0);
      }
    } else if (key == "openfolder") {
      openFolder_ = val.isEmpty() ? juce::File() : juce::File(val);
    } else if (key == "dialogfolder") {
      // "dialogfolder <kind> <path...>": the path last, it can hold spaces.
      const auto kind = val.upToFirstOccurrenceOf(" ", false, false).trim();
      const auto path = val.fromFirstOccurrenceOf(" ", false, false).trim();
      if (kind.isNotEmpty() && path.isNotEmpty()) dialogFolders_[kind] = juce::File(path);
    } else if (key == "favourite" || key == "favouriteuse" || key == "favouriteoffered") {
      // Read above.
    } else if (key == "lasttab") {
      const auto tab = val.upToFirstOccurrenceOf(" | ", false, false).trim();
      const auto path = val.fromFirstOccurrenceOf(" | ", false, false).trim();
      if (tab.isNotEmpty() && path.isNotEmpty()) lastTabs_[path.toStdString()] = tab.toStdString();
    } else if (key == "hiddentab") {
      const auto page = val.upToFirstOccurrenceOf(" | ", false, false).trim();
      const auto path = val.fromFirstOccurrenceOf(" | ", false, false).trim();
      if (page.isNotEmpty() && path.isNotEmpty()) hiddenTabs_[path.toStdString()].insert(page.toStdString());
    } else if (key == "favouritesort") {
      favouriteSort_ = static_cast<FavouriteSort>(juce::jlimit(0, 2, val.getIntValue()));
    } else if (isMixerKey(key)) {
      mixerLinesRead.emplace_back(key, val);
    } else if (key == "gain" || isOneOrgansLine(key)) {
      // The master volume is no default (#1526): a new organ starts at the
      // volume in force, never above 0 dB, and a line left by an older
      // version is dropped from the file. So is what names a part of one
      // organ, which a setup run with that organ open put there.
    } else {
      applySettingsLine(key, val, sw);
      body << line << "\n";
    }
  }
  if (readMixer) readMixerLines(mixerLinesRead);
  graph_.engineSwitch = sw;
  samples_.setCacheMode(cacheMode());
  globalBody_ = body;
  // Only the first read speaks the language: the windows already open were
  // built in the one that was chosen when they were made.
  if (!globalsReadOnce_) applyLanguage(language_);
  globalsReadOnce_ = true;
  return true;
}

bool MasterpieceProcessor::saveVoicingEqForOrgan() {
  organOwnsEq_ = true;
  return saveSettings();
}

bool MasterpieceProcessor::saveVoicingEqAsDefault() {
  defaultEq_ = voicingEqSettings_;
  return writeGlobalFile();
}

bool MasterpieceProcessor::recallVoicingEqPreset(int id) {
  const VoicingEqPreset* p = eqPresets_.find(id);
  if (p == nullptr) return false;
  setVoicingEq(p->eq);
  lastEqPreset_ = id;
  juce::Logger::writeToLog("voicing EQ: preset " + juce::String(id) + " (" +
                           juce::String::fromUTF8(p->name.c_str()) + ")");
  return true;
}

bool MasterpieceProcessor::recallVoicingEqPresetNamed(const juce::String& name) {
  const VoicingEqPreset* p = eqPresets_.findNamed(name.toStdString());
  return p != nullptr && recallVoicingEqPreset(p->id);
}

int MasterpieceProcessor::stepVoicingEqPreset(int step) {
  const int now = currentVoicingEqPreset();
  const int to = eqPresets_.step(now != 0 ? now : lastEqPreset_, step);
  return recallVoicingEqPreset(to) ? to : 0;
}

int MasterpieceProcessor::currentVoicingEqPreset() const {
  return voicingEqSettings_.on ? eqPresets_.matching(voicingEqSettings_) : 0;
}

int MasterpieceProcessor::saveVoicingEqPreset(const juce::String& name) {
  const int id = eqPresets_.add(name.trim().toStdString(), voicingEqSettings_);
  lastEqPreset_ = id;
  writeGlobalFile();
  return id;
}

bool MasterpieceProcessor::updateVoicingEqPreset(int id) {
  return eqPresets_.update(id, voicingEqSettings_) && writeGlobalFile();
}

int MasterpieceProcessor::duplicateVoicingEqPreset(int id) {
  const int copy = eqPresets_.duplicate(id);
  if (copy == 0) return 0;
  lastEqPreset_ = copy;
  writeGlobalFile();
  return copy;
}

bool MasterpieceProcessor::renameVoicingEqPreset(int id, const juce::String& name) {
  return eqPresets_.rename(id, name.trim().toStdString()) && writeGlobalFile();
}

bool MasterpieceProcessor::deleteVoicingEqPreset(int id) {
  if (!eqPresets_.remove(id)) return false;
  // A mapping to it would now do nothing, and its button says so: the
  // mapping goes with it.
  clearObjectMapping(MidiTargetKind::VoicingEqPreset, static_cast<Id>(id));
  return writeGlobalFile();
}

bool MasterpieceProcessor::resetVoicingEqToDefault() {
  setVoicingEq(defaultEq_);
  const bool owned = organOwnsEq_;
  organOwnsEq_ = false;
  // The organ's own line goes from its file, so the next load plays the
  // default too; an organ that had none has nothing to write.
  return !owned || saveSettings();
}

int MasterpieceProcessor::addCurrentOrganToFavourites(int slot) {
  if (loadedOdf_.getFullPathName().isEmpty()) return 0;
  const std::string target = loadedOdf_.getFullPathName().toStdString();
  // Added to the list as the other instances left it (#1486).
  refreshFavourites();

  // Already on a slot? Return that one rather than making a second copy: the
  // same organ under two names is a way to wonder later which is the real one.
  if (const int existing = favourites_.organs.slotOf(target)) return existing;

  const int use = slot > 0 ? slot : favourites_.organs.firstFree();
  if (use == 0) return 0;  // bank full; the caller says so

  Favourite fav;
  // The organ's own name, not the file's: a player calls it "Raszczyce", and
  // the file is called Raszczyce.Organ_Hauptwerk_xml.
  fav.name = model_.organName.empty()
                 ? organTitle(loadedOdf_).toStdString()
                 : model_.organName;
  fav.target = target;
  favourites_.organs.set(use, std::move(fav));
  writeGlobalFile();
  return use;
}

bool MasterpieceProcessor::shouldOfferFavourite() const {
  if (loadedOdf_.getFullPathName().isEmpty()) return false;
  refreshFavourites();
  const std::string target = loadedOdf_.getFullPathName().toStdString();
  return favourites_.organs.slotOf(target) == 0 && favourites_.organs.firstFree() != 0 &&
         favouriteOffered_.count(target) == 0;
}

void MasterpieceProcessor::markFavouriteOffered() {
  if (loadedOdf_.getFullPathName().isEmpty()) return;
  refreshFavourites();
  if (favouriteOffered_.insert(loadedOdf_.getFullPathName().toStdString()).second) writeGlobalFile();
}

void MasterpieceProcessor::rememberDialogFolder(const juce::String& kind, const juce::File& picked) {
  if (picked.getFullPathName().isEmpty()) return;
  const juce::File folder = picked.isDirectory() ? picked : picked.getParentDirectory();
  auto& kept = dialogFolders_[kind];
  if (kept == folder) return;
  kept = folder;
  writeGlobalFile();
}

void MasterpieceProcessor::getStateInformation(juce::MemoryBlock& destData) {
  juce::XmlElement state("MasterpieceState");
  state.setAttribute("version", 1);
  juce::File organ;
  bool awaited = false;
  {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    awaited = projectOdf_ != juce::File();
    organ = awaited ? projectOdf_ : loadedOdf_;
  }
  if (organ.getFullPathName().isNotEmpty()) state.setAttribute("organ", organ.getFullPathName());
  hostParams_->saveState(state, organ, awaited);
  copyXmlToBinary(state, destData);
}

void MasterpieceProcessor::setStateInformation(const void* data, int sizeInBytes) {
  const auto state = getXmlFromBinary(data, sizeInBytes);
  if (state == nullptr || !state->hasTagName("MasterpieceState")) return;
  const juce::File organ(state->getStringAttribute("organ"));
  hostParams_->restoreState(*state, organ);
  if (organ.getFullPathName().isEmpty()) return;
  {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    const bool here = organ == loadedOdf_ && !organLoading();
    projectOdf_ = here ? juce::File() : organ;
    if (here) return;
  }
  // Hosts call this from any thread; the load starts on the message thread.
  std::weak_ptr<std::atomic<bool>> alive = alive_;
  juce::MessageManager::callAsync([this, alive, organ] {
    const auto token = alive.lock();
    if (token == nullptr || !token->load()) return;
    if (editorLoader && editorLoader(organ)) return;
    // A load a window began, closed since, gives way: one at a time.
    if (!stopLoad(60000)) return;
    juce::Logger::writeToLog("state: the project's organ " + organ.getFullPathName() + " loads");
    if (loadOrgan(organ).ok) openSwellBoxes();
  });
}

void MasterpieceProcessor::setOpenFolder(const juce::File& folder) {
  if (openFolder_ == folder) return;
  openFolder_ = folder;
  writeGlobalFile();
}

bool MasterpieceProcessor::openMidiOutputs(const juce::StringArray& names) {
  juce::StringArray wanted;
  for (const auto& n : names)
    if (n.isNotEmpty()) wanted.addIfNotAlreadyThere(n);
  const bool all = usePorts(wanted);
  if (midiOutputNames_ != wanted) {
    midiOutputNames_ = wanted;
    writeGlobalFile();
  }
  return all;
}

bool MasterpieceProcessor::usePorts(juce::StringArray& wanted) {
  const auto devices = juce::MidiOutput::getAvailableDevices();
  const size_t had = ownedMidiOuts_.size();
  // Each open port's place in the system's list; -1 where its device is gone.
  std::vector<int> place(had, -1);
  for (size_t p = 0; p < had; ++p)
    for (int i = 0; i < devices.size(); ++i)
      if (devices[i].identifier == ownedMidiOuts_[p]->getIdentifier() &&
          devices[i].name.toStdString() == outPortNames_[p])
        place[p] = i;

  // A port that is open and wanted stays as it is, under its label: that of a
  // twin changes as the other one comes and goes. The rest are chosen among
  // the ports left, by label: two of one name are two choices (#980). A choice
  // saved as a bare name is kept from then on as the label of its port.
  std::vector<int> chosen(static_cast<size_t>(wanted.size()), -1);
  juce::StringArray others;
  for (int k = 0; k < wanted.size(); ++k) {
    for (size_t p = 0; p < had; ++p)
      if (place[p] >= 0 && wanted[k].toStdString() == outPortLabels_[p]) chosen[static_cast<size_t>(k)] = place[p];
    if (chosen[static_cast<size_t>(k)] < 0) others.add(wanted[k]);
  }
  if (!others.isEmpty()) {
    const auto labels = midiPortLabels(devices);
    juce::Array<juce::MidiDeviceInfo> left;
    juce::StringArray leftLabels;
    std::vector<int> leftPlace;
    for (int i = 0; i < devices.size(); ++i) {
      if (std::find(chosen.begin(), chosen.end(), i) != chosen.end()) continue;
      left.add(devices[i]);
      leftLabels.add(labels[i]);
      leftPlace.push_back(i);
    }
    const auto found = midiPortsForLabels(others, left, leftLabels);
    for (int o = 0, k = 0; k < wanted.size(); ++k) {
      if (chosen[static_cast<size_t>(k)] >= 0) continue;
      const int f = found[o++];
      if (f < 0) continue;
      chosen[static_cast<size_t>(k)] = leftPlace[static_cast<size_t>(f)];
      if (wanted[k] == left[f].name) wanted.set(k, leftLabels[f]);
    }
  }

  // Each port's own buffer is sized here, and the lists are made here, so the
  // audio thread waits for a swap alone.
  std::vector<std::unique_ptr<juce::MidiOutput>> ports;
  std::vector<int> from;  // its place among the open ones, or -1
  std::vector<std::string> labels, names, lasting;
  std::vector<bool> stays(had, false);
  bool opened = false;
  for (int k = 0; k < wanted.size(); ++k) {
    const int i = chosen[static_cast<size_t>(k)];
    if (i < 0) continue;
    const auto at = std::find(place.begin(), place.end(), i);
    const int p = at == place.end() ? -1 : static_cast<int>(at - place.begin());
    std::unique_ptr<juce::MidiOutput> port;
    if (p < 0) {
      port = juce::MidiOutput::openDevice(devices[i].identifier);
      if (port == nullptr) continue;
      opened = true;
      juce::Logger::writeToLog("midi: output " + wanted[k] + " opened");
    } else {
      stays[static_cast<size_t>(p)] = true;
    }
    ports.push_back(std::move(port));
    from.push_back(p);
    labels.push_back(wanted[k].toStdString());
    names.push_back(devices[i].name.toStdString());
    lasting.push_back(p < 0 ? lastingMidiIdentifier(devices[i]).toStdString() : outPortLasting_[static_cast<size_t>(p)]);
  }
  const bool all = ports.size() == static_cast<size_t>(wanted.size());
  if (!opened && ports.size() == outPorts_.size() && labels == outPortLabels_) return all;
  std::vector<juce::MidiBuffer> buffers(ports.size());
  for (auto& b : buffers) b.ensureSize(512);
  std::vector<juce::MidiOutput*> raw(ports.size(), nullptr);
  for (size_t p = 0; p < had; ++p)
    if (!stays[p])
      juce::Logger::writeToLog("midi: output " + juce::String::fromUTF8(outPortLabels_[p].c_str()) +
                               (place[p] < 0 ? " is no longer connected" : " closed"));
  {
    const AudioLock audio(*this);
    // A key held on a port that closes is let go there, or the module behind
    // it would sound on.
    for (size_t p = 0; p < had; ++p) {
      if (stays[p] || place[p] < 0) continue;
      juce::MidiBuffer off;
      RawMidi m;
      for (const auto& [key, sent] : keySends_) {
        (void)key;
        for (const auto& s : midiMap_.sends())
          if (s.targetKind == MidiTargetKind::Keyboard && s.targetId == sent.first &&
              (s.device.empty() || outputForSend(s.device, outPortLabels_, outPortNames_) == static_cast<int>(p)) &&
              MidiMap::keyMessage(s, sent.second, 0, false, m))
            off.addEvent(m.bytes, m.size, 0);
      }
      if (!off.isEmpty()) ownedMidiOuts_[p]->sendBlockOfMessagesNow(off);
    }
    for (size_t n = 0; n < ports.size(); ++n) {
      if (from[n] >= 0) ports[n] = std::move(ownedMidiOuts_[static_cast<size_t>(from[n])]);
      raw[n] = ports[n].get();
    }
    ownedMidiOuts_.swap(ports);
    outPorts_.swap(raw);
    outPortLabels_.swap(labels);
    outPortNames_.swap(names);
    outPortLasting_.swap(lasting);
    portOut_.swap(buffers);
    midiOut_ = outPorts_.empty() ? nullptr : outPorts_.front();
    if (opened) tellConsolesAgain();
  }
  ports.clear();  // those that close, outside the lock
  routeEchoes();
  if (opened) refreshLcdPanels();
  return all;
}

void MasterpieceProcessor::tellConsolesAgain() {
  lampSent_ = -1;
  if (organReady_.load(std::memory_order_acquire)) loadMessageDue_.store(true, std::memory_order_release);
  lampsAfterLoad_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setMidiOutputPortsForTest(
    const std::vector<std::pair<std::string, std::string>>& labelsAndNames) {
  {
    const AudioLock audio(*this);
    midiOut_ = nullptr;
    outPorts_.assign(labelsAndNames.size(), nullptr);
    outPortLabels_.clear();
    outPortNames_.clear();
    for (const auto& [label, name] : labelsAndNames) {
      outPortLabels_.push_back(label);
      outPortNames_.push_back(name);
    }
    outPortLasting_.assign(labelsAndNames.size(), std::string());
    portOut_.assign(labelsAndNames.size(), juce::MidiBuffer());
    tellConsolesAgain();
  }
  routeEchoes();
}

void MasterpieceProcessor::sendGathered() {
  if (!outgoing_.isEmpty()) {
    // The virtual panels read the same stream the console gets.
    if (virtualDisplays()) catchDisplays(outgoing_);
    if (midiOut_ != nullptr) sendOut(outgoing_);
    if (outgoingProbe) outgoingProbe(outgoing_);
    outgoing_.clear();
  }
  sendPortBuffers();
}

void MasterpieceProcessor::sendPortBuffers() {
  for (size_t i = 0; i < portOut_.size(); ++i) {
    auto& out = portOut_[i];
    if (out.isEmpty()) continue;
    midiOutCount_.fetch_add(static_cast<uint32_t>(out.getNumEvents()), std::memory_order_relaxed);
    if (midiWatch_.on())
      for (const auto meta : out) midiWatch_.add(meta.getMessage(), static_cast<int>(i) + 1, true);
    if (virtualDisplays()) catchDisplays(out);
    if (outPorts_[i] != nullptr) outPorts_[i]->sendBlockOfMessagesNow(out);
    if (portProbe) portProbe(outPortLabels_[i], out);
    out.clear();
  }
}

void MasterpieceProcessor::routeEchoes() {
  const auto& devices = midiMap_.devices();
  std::vector<int> ports(devices.size() + 1, -1);
  for (int id = 1; id <= static_cast<int>(devices.size()); ++id)
    ports[static_cast<size_t>(id)] =
        outputForInput(devices.nameFor(id), devices.identifierFor(id), outPortNames_, outPortLasting_);
  // A device past the end goes to every port as -1 does: the list keeps only
  // what routes somewhere, and with no port open is empty.
  while (!ports.empty() && ports.back() < 0) ports.pop_back();
  if (ports == echoPort_) return;
  const AudioLock audio(*this);
  echoPort_.swap(ports);
}

juce::String MasterpieceProcessor::outputLabelForInput(int deviceId) const {
  const auto& devices = midiMap_.devices();
  if (deviceId <= MidiDeviceMap::kAnyDevice || deviceId > static_cast<int>(devices.size())) return {};
  const auto ports = juce::MidiOutput::getAvailableDevices();
  const auto labels = midiPortLabels(ports);
  std::vector<std::string> names, lasting;
  for (const auto& p : ports) {
    names.push_back(p.name.toStdString());
    lasting.push_back(lastingMidiIdentifier(p).toStdString());
  }
  const int i = outputForInput(devices.nameFor(deviceId), devices.identifierFor(deviceId), names, lasting);
  return i < 0 ? juce::String() : labels[i];
}

int MasterpieceProcessor::inputIdForDevice(const DeviceProfile& profile, const std::string& output) const {
  const auto& devices = midiMap_.devices();
  std::vector<int> found;
  for (int id = 1; id <= static_cast<int>(devices.size()); ++id)
    if (profile.matchesPort(devices.nameFor(id))) found.push_back(id);
  if (!output.empty())
    for (int id : found)
      if (outputLabelForInput(id).toStdString() == output) return id;
  return found.size() == 1 ? found.front() : MidiDeviceMap::kAnyDevice;
}

void MasterpieceProcessor::setLastOrgan(const juce::File& odf) {
  if (lastOrgan_ == odf) return;
  lastOrgan_ = odf;
  writeGlobalFile();
}

void MasterpieceProcessor::setLimiterEnabled(bool on) {
  if (limiter_.enabled() == on) return;
  limiter_.setEnabled(on);
  writeGlobalFile();
}

void MasterpieceProcessor::setCompressorEnabled(bool on) {
  if (compressor_.enabled() == on) return;
  compressor_.setEnabled(on);
  writeGlobalFile();
}

void MasterpieceProcessor::applyOutputDynamicsPreset(int index) {
  if (index < 0 || index >= static_cast<int>(kOutputDynamicsPresets.size())) return;
  const auto& p = kOutputDynamicsPresets[static_cast<size_t>(index)];
  compressor_.setThresholdDb(p.thresholdDb);
  compressor_.setRatio(p.ratio);
  compressor_.setAttackMs(p.attackMs);
  compressor_.setReleaseMs(p.releaseMs);
  compressor_.setMakeupDb(p.makeupDb);
  compressor_.setDetectorHighPassHz(p.highPassHz);
  compressor_.setEnabled(p.compressorOn);
  limiter_.setCeilingDb(p.ceilingDb);
  limiter_.setReleaseMs(p.limiterReleaseMs);
  limiter_.setEnabled(p.limiterOn);
  writeGlobalFile();
}

int MasterpieceProcessor::outputDynamicsPreset() const {
  // Values off by less than a control's step still count as the preset,
  // since the settings file keeps them to one decimal.
  const auto near = [](float a, float b) { return std::abs(a - b) < 0.05f; };
  for (size_t i = 0; i < kOutputDynamicsPresets.size(); ++i) {
    const auto& p = kOutputDynamicsPresets[i];
    if (compressor_.enabled() != p.compressorOn || limiter_.enabled() != p.limiterOn) continue;
    // A setting that is off is not compared: it makes no sound.
    if (p.compressorOn &&
        !(near(compressor_.thresholdDb(), p.thresholdDb) && near(compressor_.ratio(), p.ratio) &&
          near(compressor_.attackMs(), p.attackMs) && near(compressor_.releaseMs(), p.releaseMs) &&
          near(compressor_.makeupDb(), p.makeupDb) &&
          compressor_.detectorHighPassHz() == p.highPassHz))
      continue;
    if (p.limiterOn &&
        !(near(limiter_.ceilingDb(), p.ceilingDb) && near(limiter_.releaseMs(), p.limiterReleaseMs)))
      continue;
    return static_cast<int>(i);
  }
  return -1;
}

void MasterpieceProcessor::setLimiterCeilingDb(float db) {
  if (limiter_.ceilingDb() == db) return;
  limiter_.setCeilingDb(db);
  writeGlobalFile();
}

void MasterpieceProcessor::setLimiterReleaseMs(float ms) {
  if (limiter_.releaseMs() == ms) return;
  limiter_.setReleaseMs(ms);
  writeGlobalFile();
}

juce::File MasterpieceProcessor::lastOrgan() const {
  // Answer only for a file that is still there: a set on a drive that is not
  // plugged in should open the file chooser, not an error.
  return lastOrgan_.existsAsFile() ? lastOrgan_ : juce::File();
}

void MasterpieceProcessor::markRunningOrgan() {
  // The same file the load marked, which is what the next start compares.
  if (clearedRunning_.getFullPathName().isEmpty()) return;
  runningOrgan_ = clearedRunning_;
  clearedRunning_ = juce::File();
  writeGlobalFile();
}

void MasterpieceProcessor::clearRunningOrgan() {
  if (runningOrgan_.getFullPathName().isEmpty()) return;
  clearedRunning_ = runningOrgan_;
  runningOrgan_ = juce::File();
  writeGlobalFile();
}

int MasterpieceProcessor::defaultMemoryLimitMB() {
  // 95% of the memory fitted: what else runs is in the free figure the load
  // watches as it goes, and that watch, with the reserve kept free, is what
  // stops a load short of the system's need. 80% kept 3.2 GB of 16 GB idle.
  int64_t mb = int64_t{juce::SystemStats::getMemorySizeInMegabytes()} * 95 / 100;
  // Where the system ends a program at a ceiling of its own (iOS), the limit
  // stays under it, with the reserve kept free.
  if (const int64_t ceiling = processMemoryCeilingBytes(); ceiling > 0)
    mb = std::min<int64_t>(mb, std::max<int64_t>(256, (ceiling - memoryReserveBytes()) / (1024 * 1024)));
  return static_cast<int>(mb);
}

int MasterpieceProcessor::memoryReserveSettingMB() const { return mp::memoryReserveMB(); }

void MasterpieceProcessor::setMemoryReserveMB(int mb) {
  mb = std::max(0, mb);
  if (mp::memoryReserveMB() == mb) return;
  mp::setMemoryReserveMB(mb);
  writeGlobalFile();
}

void MasterpieceProcessor::setMemoryLimitMB(int mb) {
  mb = std::max(0, mb);
  if (memoryLimitMB_ == mb) return;
  memoryLimitMB_ = mb;
  writeGlobalFile();
}

void MasterpieceProcessor::setPolyphonyLimit(int voices) {
  // Not below what one key of a large organ sounds.
  voices = voices <= 0 ? 0 : std::clamp(voices, 64, maxPolyphonySetting());
  if (voices == defaultPolyphony()) voices = 0;
  // Chosen while the check runs: the pool comes back to it when it ends.
  if (polyphonyLifted_) {
    liftedFrom_ = voices;
    writeGlobalFile();
    return;
  }
  if (polyphony_ == voices) return;
  polyphony_ = voices;
  // A smaller pool applies at once, as a limit on the one there is. A larger
  // one is built now, the organ staying loaded: the player who raised it
  // and played on heard the old pool, with no word that a reload was due
  // (#320). What sounds as it is built stops.
  {
    const AudioLock lock(*this);
    if (voicePool() > voices_.poolSize() && sampleRate_ > 0.0) {
      buildVoicePool(maxBlock_);
    }
    voices_.setPolyphony(voicePool() < voices_.poolSize() ? voicePool() : 0);
    playerVoiceLimit_.store(voices_.polyphony(), std::memory_order_relaxed);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::liftPolyphonyForCheck(bool lifted) {
  if (lifted == polyphonyLifted_) return;
  polyphonyLifted_ = lifted;
  if (lifted) {
    liftedFrom_ = polyphony_;
    polyphony_ = std::max(checkPolyphony(), voicePool());
  } else {
    polyphony_ = liftedFrom_;
  }
  // Larger: built now, as far as the memory free allows (voicesThatFit).
  // Smaller: built again, so the memory the check took is given back.
  const AudioLock lock(*this);
  if (sampleRate_ > 0.0 && (lifted ? voicePool() > voices_.poolSize() : voices_.poolSize() > voicePool()))
    buildVoicePool(maxBlock_);
  voices_.setPolyphony(voicePool() < voices_.poolSize() ? voicePool() : 0);
  playerVoiceLimit_.store(voices_.polyphony(), std::memory_order_relaxed);
  if (!lifted && writeAfterCheck_.exchange(false)) writeGlobalFile();
}

int64_t MasterpieceProcessor::voicePoolBytes(int voices, double ringSeconds) const {
  // A release buffer the player chose is the length the next load builds.
  const double ring = ringSeconds > 0.0 ? ringSeconds
                      : releaseBufferSeconds_ > 0.0 ? releaseBufferSeconds_
                                                    : voices_.streamSeconds();
  return VoiceEngine::poolBytes(voices, sampleRate_ > 0.0 ? sampleRate_ : 48000.0, ring, loadCanStream(),
                                samples_.codeSamples() || samples_.codedCount() > 0);
}

bool MasterpieceProcessor::loadCanStream() const {
  return samples_.streamReleases() || preloadHead_ > 0 || samples_.streamedCount() > 0;
}

int64_t MasterpieceProcessor::roomForPool() const {
  const int64_t free = memoryProbe ? memoryProbe() : availableMemoryBytes();
  if (free < 0) return -1;
  return free - (memoryProbe ? 0 : memoryReserveBytes()) + voices_.poolBytes();
}

int MasterpieceProcessor::voicesThatFit(int voices, bool rings, bool codedWindows) const {
  int64_t room = roomForPool();
  if (room < 0) return voices;
  // The pool is made under the memory limit too, beside the samples: the
  // load stopped at that limit with the pool counted in. Samples left on the
  // disk take none of it: an organ larger than the memory had 64 voices.
  room = std::min(room, memoryLimitBytes() - samples_.mostInMemory());
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  // The pool as it is held: the windows of the voices that sound at once.
  if (VoiceEngine::poolBytes(voices, rate, voices_.streamSeconds(), rings, codedWindows) <= room)
    return voices;
  int64_t fit = 0;
  for (int lo = 0, hi = voices; lo <= hi;) {
    const int mid = lo + (hi - lo) / 2;
    if (VoiceEngine::poolBytes(mid, rate, voices_.streamSeconds(), rings, codedWindows) <= room) {
      fit = mid;
      lo = mid + 1;
    } else {
      hi = mid - 1;
    }
  }
  if (fit >= voices) return voices;
  // Never below what one key of a large organ sounds: a pool that small is a
  // few megabytes.
  const int fitted = static_cast<int>(std::max<int64_t>(64, fit));
  juce::Logger::writeToLog("voices: " + juce::String(fitted) + " of the " + juce::String(voices) +
                           " asked for: the memory free allows no more");
  return fitted;
}

void MasterpieceProcessor::armLoadBudget(bool graphicsOnly) {
  // The system's own figure, asked as the samples come in, on every platform.
  loadProgress_.freeMemory = graphicsOnly ? std::function<int64_t()>{}
                             : memoryProbe ? memoryProbe
                                           : std::function<int64_t()>([] { return availableMemoryBytes(); });
  loadProgress_.reserveBytes = memoryProbe ? 0 : memoryReserveBytes();
  // A probe is asked at every sample, so a test can stop a load at one.
  loadProgress_.checkEveryBytes = memoryProbe ? 1 : LoadProgress::kCheckEveryBytes;
  // The samples of this load may take up to the memory ceiling, and no more.
  // The voices are made from the same memory: what the pool will hold, with
  // the shortest ring or the one the player chose, is taken off what the
  // samples may.
  const double ring = releaseBufferSeconds_ > 0.0 ? releaseBufferSeconds_ : kShortestRingSeconds;
  loadProgress_.resetBudget(
      graphicsOnly ? 0 : std::max<int64_t>(0, memoryLimitBytes() - voicePoolBytes(voicePool(), ring)));
}

int64_t MasterpieceProcessor::memoryLimitBytes() const {
  const int mb = memoryLimitOverrideMB_ > 0 ? memoryLimitOverrideMB_
                 : memoryLimitMB_ > 0 ? memoryLimitMB_ : defaultMemoryLimitMB();
  return static_cast<int64_t>(mb) * 1024 * 1024;
}

void MasterpieceProcessor::setStartVolume(float db) {
  db = juce::jlimit(-40.0f, 0.0f, db);
  if (db == startVolumeDb_) return;
  startVolumeDb_ = db;
  writeGlobalFile();
}

void MasterpieceProcessor::applyStartVolume() {
  if (auto* p = apvts_.getParameter("masterGain"))
    p->setValueNotifyingHost(p->convertTo0to1(startGain()));
}

void MasterpieceProcessor::setSpeakerKeepAlive(float levelDb) {
  const float db = levelDb < 0.0f ? juce::jlimit(-80.0f, -40.0f, levelDb) : 0.0f;
  if (keepAliveDb_.exchange(db, std::memory_order_relaxed) == db) return;
  // A preference about the audio hardware, like reopening: written alone.
  writeGlobalFile();
}

void MasterpieceProcessor::addKeepAlive(juce::AudioBuffer<float>& buffer) {
  const float db = keepAliveDb_.load(std::memory_order_relaxed);
  if (db >= 0.0f || sampleRate_ <= 0.0) return;
  const float amp = juce::Decibels::decibelsToGain(db);
  const double step = juce::MathConstants<double>::twoPi * 20.0 / sampleRate_;
  const int n = buffer.getNumSamples();
  for (int i = 0; i < n; ++i) {
    const float v = amp * static_cast<float>(std::sin(keepAlivePhase_));
    keepAlivePhase_ += step;
    if (keepAlivePhase_ >= juce::MathConstants<double>::twoPi)
      keepAlivePhase_ -= juce::MathConstants<double>::twoPi;
    for (int c = 0; c < buffer.getNumChannels(); ++c) buffer.addSample(c, i, v);
  }
}

void MasterpieceProcessor::setUpdateCheckEnabled(bool on) {
  if (updateCheck_ == on) return;
  updateCheck_ = on;
  writeGlobalFile();
}

bool MasterpieceProcessor::updateCheckDue() const {
  const juce::int64 now = juce::Time::currentTimeMillis() / 1000;
  // A clock set back makes the last check look in the future: due as well.
  return updateCheck_ && (now - updateCheckedAt_ >= 24 * 60 * 60 || now < updateCheckedAt_);
}

void MasterpieceProcessor::markUpdateChecked() {
  updateCheckedAt_ = juce::Time::currentTimeMillis() / 1000;
  writeGlobalFile();
}

void MasterpieceProcessor::setNewKeyboardsIgnoreVelocity(bool on) {
  if (mp::newKeyboardsIgnoreVelocity() == on) return;
  changeDefaultConsole([on] { mp::setNewKeyboardsIgnoreVelocity(on); });
}

void MasterpieceProcessor::setStartFullScreen(bool on) {
  if (startFullScreen_ == on) return;
  startFullScreen_ = on;
  writeGlobalFile();
}

void MasterpieceProcessor::setOrgansOpenOn(OrgansOpenOn view) {
  if (organsOpenOn_ == view) return;
  organsOpenOn_ = view;
  writeGlobalFile();
}

void MasterpieceProcessor::setReopenLastOrgan(bool on) {
  if (reopenLastOrgan_ == on) return;
  reopenLastOrgan_ = on;
  // Not saveGlobalDefaults(): a preference about startup is not a request to
  // adopt the open organ's settings as everyone's.
  writeGlobalFile();
}

// Does one of the known libraries hold the packages this organ names? The
// matching itself lives in the core, where it can be tested without a
// processor writing to anyone's settings.
juce::File MasterpieceProcessor::libraryHolding(const OrganModel& model) const {
  std::vector<std::string> roots;
  for (const auto& lib : libraries_) roots.push_back(lib.getFullPathName().toStdString());
  const std::string found = mp::findLibraryHolding(roots, model);
  return found.empty() ? juce::File() : juce::File(found);
}

// The place a Hauptwerk installation keeps its libraries, so the first load
// after installing Masterpiece already knows where to look. Added only if it
// is really there.
void MasterpieceProcessor::seedSampleLibraries() {
  const auto standard =
      juce::File::getSpecialLocation(juce::File::userHomeDirectory)
          .getChildFile("Hauptwerk")
          .getChildFile("HauptwerkSampleSetsAndComponents");
  if (standard.getChildFile("OrganInstallationPackages").isDirectory() &&
      std::find(libraries_.begin(), libraries_.end(), standard) == libraries_.end())
    libraries_.push_back(standard);
}

juce::File MasterpieceProcessor::defaultOrgansFolder() {
  return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
      .getChildFile("Masterpiece")
      .getChildFile("Organs");
}

juce::File MasterpieceProcessor::organsFolder() const {
  return organsDir_.getFullPathName().isNotEmpty() ? organsDir_ : defaultOrgansFolder();
}

void MasterpieceProcessor::setOrgansFolder(const juce::File& dir) {
  // The organs in the folder before stay listed, GrandOrgue's too: that
  // folder holds no packages a load would have known it by.
  const juce::File before = organsFolder();
  if (before != dir && !isUnpackedPackage(before) &&
      std::find(libraries_.begin(), libraries_.end(), before) == libraries_.end() &&
      !mp::installedOrganFiles(before.getFullPathName().toStdString()).empty())
    libraries_.push_back(before);
  organsDir_ = dir == defaultOrgansFolder() ? juce::File() : dir;
  organsFolderConfirmed_ = true;
  writeGlobalFile();
}

bool MasterpieceProcessor::isUnpackedPackage(const juce::File& dir) {
  return !readArchiveMarker(dir.getFullPathName().toStdString()).empty();
}

juce::String MasterpieceProcessor::organTitle(const juce::File& odf) {
  return juce::String::fromUTF8(mp::definitionTitle(odf.getFileName().toStdString()).c_str());
}

juce::Array<juce::File> MasterpieceProcessor::installedOrgans() const {
  juce::Array<juce::File> out;
  std::vector<juce::File> roots{organsFolder()};
  // A folder Masterpiece unpacked an organ's RAR packages into is not a
  // library (#1259): it was remembered as one, and its organs stayed listed
  // after the RARs were removed.
  for (const auto& lib : libraries_)
    if (!isUnpackedPackage(lib) && std::find(roots.begin(), roots.end(), lib) == roots.end()) roots.push_back(lib);
  for (const auto& root : roots)
    for (const auto& path : mp::installedOrganFiles(root.getFullPathName().toStdString()))
      out.addIfNotAlreadyThere(juce::File(juce::String::fromUTF8(path.c_str())));
  // The organs played from their RAR packages, listed while the RAR is there.
  for (const auto& packaged : packagedRoots()) {
    for (const auto& dir : packaged.findChildFiles(juce::File::findDirectories, false)) {
      const std::string archive = readArchiveMarker(dir.getFullPathName().toStdString());
      if (archive.empty() || !juce::File(juce::String::fromUTF8(archive.c_str())).existsAsFile()) continue;
      for (const auto& path : mp::installedOrganFiles(dir.getFullPathName().toStdString()))
        out.addIfNotAlreadyThere(juce::File(juce::String::fromUTF8(path.c_str())));
    }
  }
  return out;
}

void MasterpieceProcessor::rememberSampleLibrary(const juce::File& root) {
  if (!root.isDirectory() || isUnpackedPackage(root)) return;
  if (!root.getChildFile("OrganInstallationPackages").isDirectory()) return;
  if (std::find(libraries_.begin(), libraries_.end(), root) != libraries_.end())
    return;
  libraries_.push_back(root);
  writeGlobalFile();
}

namespace {
juce::File& testCacheDirectory() {
  static juce::File dir;
  return dir;
}
}  // namespace

void MasterpieceProcessor::setCacheDirectoryForTests(const juce::File& dir) { testCacheDirectory() = dir; }

juce::File MasterpieceProcessor::defaultCacheDirectory() {
  if (testCacheDirectory().getFullPathName().isNotEmpty()) return testCacheDirectory();
  return mp::dataFolder()
      .getChildFile("cache");
}

juce::File MasterpieceProcessor::cacheDirectory() const {
  // Under the test suite, its own folder, whatever folder the player chose.
  if (testCacheDirectory().getFullPathName().isNotEmpty()) {
    testCacheDirectory().createDirectory();
    return testCacheDirectory();
  }
  // The folder the player chose, as long as it can be created: a cache on a
  // drive that is not plugged in must not stop an organ from loading. It only
  // means this load is not cached.
  if (cacheDir_.getFullPathName().isNotEmpty()) {
    cacheDir_.createDirectory();
    if (cacheDir_.isDirectory()) return cacheDir_;
  }
  return defaultCacheDirectory();
}

juce::File MasterpieceProcessor::packagedRoot() const {
  if (cacheDir_.getFullPathName().isNotEmpty()) {
    cacheDir_.createDirectory();
    if (cacheDir_.isDirectory()) return cacheDir_.getChildFile("Packaged");
  }
  return mp::dataFolder().getChildFile("Packaged");
}

juce::Array<juce::File> MasterpieceProcessor::packagedRoots() const {
  juce::Array<juce::File> roots{packagedRoot()};
  roots.addIfNotAlreadyThere(mp::dataFolder().getChildFile("Packaged"));
  return roots;
}

juce::File MasterpieceProcessor::packagedFolderFor(const juce::String& identity) const {
  for (const auto& root : packagedRoots()) {
    const auto dir = root.getChildFile(identity);
    if (!readArchiveMarker(dir.getFullPathName().toStdString()).empty()) return dir;
  }
  return packagedRoot().getChildFile(identity);
}

juce::File MasterpieceProcessor::organCacheFile() const {
  if (loadedOdf_ == juce::File()) return {};
  // The name SampleLibrary::cachePath gives a cache per organ.
  return cacheDirectory().getChildFile("samples-" + juce::String::fromUTF8(organKey().c_str()) + ".mpcache");
}

bool MasterpieceProcessor::deleteOrganCache() {
  const auto file = organCacheFile();
  if (file == juce::File() || samples_.cacheWriting()) return false;
  const auto part = file.getSiblingFile(file.getFileName() + ".part");
  const bool gone = file.deleteFile();
  return part.deleteFile() && gone;
}

void MasterpieceProcessor::setCacheDirectory(const juce::File& dir) {
  if (dir == cacheDir_) return;
  cacheDir_ = dir;
  samples_.setCacheDir(cacheDirectory().getFullPathName().toStdString());
  // Written at once, like the other general preferences: where the cache
  // lives is a property of the machine, not of the organ that is open.
  writeGlobalFile();
}

void MasterpieceProcessor::setPackageDirectory(const juce::File& dir) {
  if (dir == packageDir_) return;
  packageDir_ = dir;
  writeGlobalFile();
}

void MasterpieceProcessor::setSettingsBackupDirectory(const juce::File& dir) {
  if (dir == backupDir_) return;
  backupDir_ = dir;
  writeGlobalFile();
}

void MasterpieceProcessor::setLoadTicks(bool on) {
  if (loadTicks_.load(std::memory_order_acquire) == on) return;
  loadTicks_.store(on, std::memory_order_release);
  // Written at once, like the startup preference above: a general config is
  // not something a player sets per organ.
  writeGlobalFile();
}

void MasterpieceProcessor::setTextSizeSetting(int percent) {
  if (textSize_ == percent) return;
  textSize_ = percent;
  writeGlobalFile();
}

void MasterpieceProcessor::setStyleSetting(const juce::String& parts) {
  const auto line = mp::ui::StyleParts::fromString(parts).toString();
  if (style_ == line) return;
  style_ = line;
  writeGlobalFile();
}

void MasterpieceProcessor::saveStyle(const juce::String& name, const juce::String& parts) {
  const auto n = name.trim();
  if (n.isEmpty()) return;
  const auto line = mp::ui::StyleParts::fromString(parts).fullString();
  auto at = std::find_if(savedStyles_.begin(), savedStyles_.end(), [&](const auto& s) { return s.first == n; });
  if (at != savedStyles_.end()) at->second = line;
  else savedStyles_.emplace_back(n, line);
  writeGlobalFile();
}

void MasterpieceProcessor::deleteSavedStyle(const juce::String& name) {
  const auto before = savedStyles_.size();
  savedStyles_.erase(std::remove_if(savedStyles_.begin(), savedStyles_.end(),
                                    [&](const auto& s) { return s.first == name; }),
                     savedStyles_.end());
  if (savedStyles_.size() != before) writeGlobalFile();
}

bool MasterpieceProcessor::readStyleLine(const juce::String& key, const juce::String& val) {
  using mp::ui::StyleParts;
  if (key == "style") {
    style_ = StyleParts::fromString(val).toString();
  } else if (key == "styleuser") {
    // Five words of parts, then the name.
    auto name = val;
    for (int i = 0; i < 5; ++i) name = name.fromFirstOccurrenceOf(" ", false, false).trimStart();
    name = name.trim();
    if (name.isEmpty()) return true;
    const auto parts = StyleParts::fromString(val).fullString();
    auto at = std::find_if(savedStyles_.begin(), savedStyles_.end(), [&](const auto& s) { return s.first == name; });
    if (at != savedStyles_.end()) at->second = parts;
    else savedStyles_.emplace_back(name, parts);
  } else if (key == "windowstyle" || key == "buttonstyle") {
    // The two styles of the first 0.12 dev builds, as parts.
    auto parts = StyleParts::fromString(style_);
    if (key == "windowstyle") {
      const auto from = StyleParts::fromStyles(val, {});
      parts.colours = from.colours;
      parts.controls = from.controls;
    } else {
      const auto from = StyleParts::fromStyles({}, val);
      parts.buttons = from.buttons;
      parts.buttonColours = from.buttonColours;
      parts.roundPistons = from.roundPistons;
    }
    style_ = parts.toString();
  } else {
    return false;
  }
  return true;
}

void MasterpieceProcessor::setTextFontSetting(const juce::String& name) {
  if (textFont_ == name) return;
  textFont_ = name;
  writeGlobalFile();
}

void MasterpieceProcessor::setLanguageSetting(const juce::String& code) {
  if (language_ == code) return;
  language_ = code;
  writeGlobalFile();
}

bool MasterpieceProcessor::saveMidiMapIfDirty() {
  if (!midiMapDirty_.exchange(false, std::memory_order_acq_rel)) return false;
  // A pedal learned here may be the console's for another box.
  settleConsolePedals();
  return saveMidiMap();
}

void MasterpieceProcessor::applySavedLiveLevels() {
  for (const auto& [rankId, v] : savedRankLevels_)
    if (const int i = liveRankIndexOf(rankId); i >= 0) liveLevels_.setRank(i, v);
  for (const auto& [divisionId, v] : savedDivisionLevels_)
    if (const int i = liveDivisionIndexOf(divisionId); i >= 0) liveLevels_.setDivision(i, v);
  for (const auto& [i, v] : savedGroupLevels_)
    if (i < liveLevels_.groupCount()) liveLevels_.setGroup(i, v);
  for (const auto& [i, v] : savedMixLevels_)
    if (i < LiveLevels::kMaxMixes) liveLevels_.setMix(i, v);
  for (const auto& [i, v] : savedPairLevels_)
    if (i < LiveLevels::kMaxPairs) liveLevels_.setPair(i, v);
}

bool MasterpieceProcessor::saveSettingsIfDirty() {
  savePlayedPipes(false);
  // A fader moved since the last flush, from the mixer, MIDI or the API.
  if (livePairsDirty_.exchange(false, std::memory_order_acq_rel)) mixerDirty_.store(true, std::memory_order_release);
  if (liveLevelsDirty_.exchange(false, std::memory_order_acq_rel)) settingsDirty_.store(true, std::memory_order_release);
  // The outputs, speaker groups and default destination are the machine's:
  // in the global file, for every organ.
  if (mixerDirty_.exchange(false, std::memory_order_acq_rel)) {
    mixerInGlobal_ = true;
    writeGlobalFile();
  }
  if (!settingsDirty_.exchange(false, std::memory_order_acq_rel)) return false;
  return saveSettings();
}

bool MasterpieceProcessor::saveMasterGain() const {
  if (savesHeld()) return false;
  const auto f = organFileForSaving("organs", ".mporgan");
  if (f.getFullPathName().isEmpty()) return false;
  f.getParentDirectory().createDirectory();

  const auto* g = apvts_.getRawParameterValue("masterGain");
  if (g == nullptr) return false;
  const juce::String gainLine = "gain " + juce::String(g->load(), 4);

  // Rewrite only the "gain" line, keeping every other line exactly as it
  // was. saveSettings() writes the whole file from the live engine state,
  // which is right when the player asks for it in the Settings dialog but
  // wrong here: a change made there and only "kept" for the session must
  // not get dragged onto disk just because the player also moved the
  // volume slider.
  juce::StringArray lines;
  if (f.existsAsFile())
    lines = juce::StringArray::fromLines(f.loadFileAsString());
  // fromLines returns an empty last entry for text that ends in a newline,
  // which every file written here does. Kept, it would be joined back with a
  // newline of its own and the file would gain a blank line on every save --
  // one per touch of the volume slider, for ever.
  while (!lines.isEmpty() && lines[lines.size() - 1].trim().isEmpty())
    lines.remove(lines.size() - 1);
  bool replaced = false;
  for (auto& line : lines) {
    if (line.upToFirstOccurrenceOf(" ", false, false).trim() == "gain") {
      line = gainLine;
      replaced = true;
      break;
    }
  }
  if (!replaced) {
    if (lines.isEmpty()) lines.add("# Masterpiece per-organ settings");
    lines.add(gainLine);
  }
  return mp::writeTextFile(f, lines.joinIntoString("\n") + "\n");
}

bool MasterpieceProcessor::saveMasterGainIfDirty() {
  if (!masterGainDirty_.exchange(false, std::memory_order_acq_rel)) return false;
  return saveMasterGain();
}

juce::File MasterpieceProcessor::consoleMidiFile() {
  return mp::dataFolder()
      .getChildFile("midi")
      .getChildFile("console.mpmidi");
}

// The lines of the console file this version cannot read, as a newer one wrote
// them: they go back into the file with every save (#1214).
static juce::String consoleFileText(const MidiMap& console, const MidiMap& previous) {
  juce::String text(console.toText());
  for (const auto& u : previous.unreadLines()) text << juce::String::fromUTF8(u.text.c_str()).trimEnd() << "\n";
  return text;
}

// A divisional by the console's manual as one number (consoleDivisionals_),
// -1 for anything else.
static int consoleDivisional(MidiTargetKind kind, Id byManual) {
  if (byManual >= 0 || !MidiMap::isDivisionalPiston(kind)) return -1;
  const Id code = -byManual - 1;
  return static_cast<int>(kind == MidiTargetKind::PlayerDivisional ? code : code * 100);
}

// True when a console button works one of the player's own pistons there.
static bool worksConsoleTarget(const MidiMap& map, const MidiSource& source) {
  const auto& rows = map.bindings();
  return std::any_of(rows.begin(), rows.end(), [&](const MidiBinding& b) {
    return b.source == source && MidiMap::isConsoleTarget(b.targetKind);
  });
}

// The combination buttons of `map` (Settings > MIDI > Combination buttons):
// their messages, lamps and computer keys.
static void dropCombinationButtons(MidiMap& map) {
  map.removeBindings([](const MidiBinding& b) { return MidiMap::isCombinationTarget(b.targetKind); });
  for (const auto& s : std::vector<MidiSend>(map.sends()))
    if (MidiMap::isCombinationTarget(s.targetKind)) map.setSendsFor(s.targetKind, s.targetId, {});
  for (const auto& k : std::vector<KeyShortcut>(map.shortcuts()))
    if (MidiMap::isCombinationTarget(k.targetKind)) map.setShortcutsFor(k.targetKind, k.targetId, {});
}
static void takeCombinationButtons(MidiMap& into, const MidiMap& from) {
  // One kept beside another after the other, which would replace it (#1214).
  for (const bool alongside : {false, true})
    for (const auto& b : from.bindings())
      if (MidiMap::isCombinationTarget(b.targetKind) && b.alongside == alongside) into.bindFrom(from, b);
  for (const auto& s : from.sends())
    if (MidiMap::isCombinationTarget(s.targetKind))
      into.setSendsFor(s.targetKind, s.targetId, from.sendsFor(s.targetKind, s.targetId));
  for (const auto& k : from.shortcuts())
    if (MidiMap::isCombinationTarget(k.targetKind))
      into.setShortcutsFor(k.targetKind, k.targetId, from.shortcutsFor(k.targetKind, k.targetId));
}

juce::String MasterpieceProcessor::sharedCombinationButtons() const {
  const auto f = consoleMidiFile();
  return f.existsAsFile() ? f.loadFileAsString() : juce::String();
}

bool MasterpieceProcessor::saveCombinationButtonsForOrgan(const juce::String& shared) {
  if (loadedOdf_ == juce::File() || savesHeld()) return false;
  if (!organOwnsCombinationButtons_) {
    // The buttons learned since the page opened went to every organ at once:
    // they are this organ's now, and the others get theirs back.
    saveMidiMap();
    MidiMap now, before;
    now.fromText(sharedCombinationButtons().toStdString());
    before.fromText(shared.toStdString());
    const MidiMap previous = now;
    dropCombinationButtons(now);
    takeCombinationButtons(now, before);
    const auto f = consoleMidiFile();
    f.getParentDirectory().createDirectory();
    mp::writeTextFile(f, consoleFileText(now, previous));
    organOwnsCombinationButtons_ = true;
  }
  const bool settings = saveSettings();
  return saveMidiMap() && settings;
}

bool MasterpieceProcessor::saveCombinationButtonsForAll() {
  if (savesHeld()) return false;
  const bool own = organOwnsCombinationButtons_;
  organOwnsCombinationButtons_ = false;
  bool ok = saveMidiMap() || loadedOdf_ == juce::File();
  organOwnsCombinationButtons_ = own;
  if (own) ok = saveMidiMap() && ok;
  return ok;
}

bool MasterpieceProcessor::deleteOwnCombinationButtons() {
  if (!organOwnsCombinationButtons_ || savesHeld()) return false;
  saveMidiMap();
  {
    const AudioLock audio(*this);
    organOwnsCombinationButtons_ = false;
    dropCombinationButtons(midiMap_);
    applyConsoleMidi();
  }
  const bool settings = saveSettings();
  return saveMidiMap() && settings;
}

bool MasterpieceProcessor::saveMidiMap() const {
  if (savesHeld()) return false;
  // Two files: what belongs to this organ -- its stops, shoes, manuals,
  // divisionals -- and what belongs to the player's console on every organ:
  // the stepper, the generals, the setter (a Buckeburg report asked for the
  // piston assignments to work for every organ).
  const std::string all = midiMap_.toText();
  MidiMap console;
  console.fromText(all);
  console.removeBindings([](const MidiBinding& b) { return !MidiMap::isConsoleTarget(b.targetKind); });
  console.clearKeyboardBindings();
  console.keepOnlyConsoleSendsAndShortcuts();
  const auto cf = consoleMidiFile();
  MidiMap previous;
  if (cf.existsAsFile()) previous.fromText(cf.loadFileAsString().toStdString());
  // This organ's own combination buttons stay in its file, and the console's
  // file keeps the ones of every organ.
  const bool ownButtons = organOwnsCombinationButtons_;
  if (ownButtons) {
    dropCombinationButtons(console);
    takeCombinationButtons(console, previous);
  }
  {
    using Key = std::pair<MidiTargetKind, Id>;
    std::map<Key, std::vector<MidiBinding>> byManual;
    for (const auto& b : midiMap_.bindings()) {
      const Id m = ownButtons ? 0 : divisionalByManual(b.targetKind, b.targetId);
      if (m == 0) continue;
      MidiBinding c = b;
      c.targetId = m;
      // Its device by name: the console map numbers its devices in its own
      // order (#1554).
      if (c.source.deviceId != MidiDeviceMap::kAnyDevice)
        c.source.deviceId = console.devices().idFor(midiMap_.devices().nameFor(b.source.deviceId),
                                                    midiMap_.devices().identifierFor(b.source.deviceId));
      byManual[{b.targetKind, m}].push_back(c);
    }
    // What the console file held by manual for pistons this organ has none
    // for: another organ's, kept. One of a piston it has, whose button works
    // nothing here any more, was cleared, and came back at the next load.
    {
      std::map<Key, std::vector<MidiBinding>> kept;
      const bool read = consoleMidiRead_.load(std::memory_order_acquire);
      MidiMap here;
      if (read && !ownButtons) here.fromText(all);
      const auto cleared = [&](const MidiBinding& b) {
        if (!read || (loadedOdf_ != juce::File() && divisionalFromManual(b.targetKind, b.targetId) == 0)) return false;
        if (b.alongside) return true;  // in use here whatever else its button works
        MidiSource source = b.source;
        if (source.deviceId != MidiDeviceMap::kAnyDevice)
          source.deviceId = here.devices().idFor(previous.devices().nameFor(b.source.deviceId),
                                                 previous.devices().identifierFor(b.source.deviceId));
        const auto& rows = here.bindings();
        return std::none_of(rows.begin(), rows.end(), [&](const MidiBinding& h) { return h.source == source; });
      };
      std::map<Key, std::vector<MidiSource>> was, is;
      for (const auto& b : previous.bindings())
        if (!ownButtons && MidiMap::isDivisionalPiston(b.targetKind) && b.targetId < 0) {
          // Its device by name: the old file numbers its devices in its own
          // order, and the number alone names another device here (#1554).
          MidiBinding c = b;
          if (c.source.deviceId != MidiDeviceMap::kAnyDevice)
            c.source.deviceId = console.devices().idFor(previous.devices().nameFor(b.source.deviceId),
                                                        previous.devices().identifierFor(b.source.deviceId));
          // Its button now works a scoped piston, a reversible or another of
          // the player's own: bound again here, it took the button back at
          // the next load (#1214).
          if (!c.alongside && worksConsoleTarget(console, c.source)) continue;
          const Key key{b.targetKind, b.targetId};
          was[key].push_back(c.source);
          if (byManual.count(key) == 0 && !cleared(b)) kept[key].push_back(c);
        }
      // Learned or cleared with no organ loaded, a divisional is the
      // console's from then on (consoleDivisionals_).
      if (read && loadedOdf_ == juce::File()) {
        for (const auto& [key, list] : byManual)
          for (const auto& c : list) is[key].push_back(c.source);
        const size_t before = consoleDivisionals_.size();
        for (const auto* side : {&was, &is})
          for (const auto& entry : *side) {
            const auto& a = was[entry.first];
            const auto& b = is[entry.first];
            if (!std::is_permutation(a.begin(), a.end(), b.begin(), b.end()))
              consoleDivisionals_.insert(consoleDivisional(entry.first.first, entry.first.second));
          }
        if (consoleDivisionals_.size() != before) writeGlobalFile();
      }
      for (auto& [key, list] : kept) byManual.emplace(key, std::move(list));
    }
    // A button kept for both works both: the divisional beside the other.
    for (auto& [key, list] : byManual) {
      for (auto& c : list) c.alongside = worksConsoleTarget(console, c.source);
      console.setBindingsFor(key.first, key.second, list);
    }
    // The expression pedals (#1389): set in Settings, kept as they are.
    for (const auto& b : previous.bindings())
      if (consolePedalOf(b) > 0) console.bindFrom(previous, b);
  }
  // Saved before an organ brought the console's buttons into memory, as a knob
  // learned with no organ open: the file's own stay beside it (#1214).
  if (!consoleMidiRead_.load(std::memory_order_acquire)) {
    const MidiMap learned = console;
    for (const auto& b : previous.bindings()) {
      if (!MidiMap::isConsoleTarget(b.targetKind) || !learned.bindingsFor(b.targetKind, b.targetId).empty()) continue;
      MidiSource source = b.source;
      if (source.deviceId != MidiDeviceMap::kAnyDevice)
        source.deviceId = console.devices().idFor(previous.devices().nameFor(b.source.deviceId),
                                                  previous.devices().identifierFor(b.source.deviceId));
      const auto& rows = learned.bindings();
      if (std::any_of(rows.begin(), rows.end(), [&](const MidiBinding& l) { return l.source == source; })) continue;
      console.bindFrom(previous, b);
    }
    for (const auto& s : previous.sends())
      if (MidiMap::isConsoleTarget(s.targetKind) && learned.sendsFor(s.targetKind, s.targetId).empty())
        console.setSendsFor(s.targetKind, s.targetId, previous.sendsFor(s.targetKind, s.targetId));
    for (const auto& k : previous.shortcuts())
      if (MidiMap::isConsoleTarget(k.targetKind) && learned.shortcutsFor(k.targetKind, k.targetId).empty())
        console.setShortcutsFor(k.targetKind, k.targetId, previous.shortcutsFor(k.targetKind, k.targetId));
  }
  cf.getParentDirectory().createDirectory();
  mp::writeTextFile(cf, consoleFileText(console, previous));

  const auto f = organFileForSaving("midi", ".mpmidi");
  if (f.getFullPathName().isEmpty()) return false;
  f.getParentDirectory().createDirectory();
  MidiMap organ;
  organ.fromText(all);
  // Keyboards moved by a piston are saved where they were before it.
  if (pistonRouted_.load()) {
    const AudioLock lock(const_cast<MasterpieceProcessor&>(*this));
    if (pistonRouted_.load()) {
      organ.clearKeyboardBindings();
      for (const auto& b : routingBeforePistons_) organ.addKeyboardBinding(b);
    }
  }
  // The default channels stay in Settings (D#1909).
  if (onDefaultChannels(organ.keyboardBindings(), organ.devices())) organ.clearKeyboardBindings();
  const auto fromConsole = [ownButtons](MidiTargetKind k) {
    return MidiMap::isConsoleTarget(k) && !(ownButtons && MidiMap::isCombinationTarget(k));
  };
  std::vector<MidiSource> shared;
  for (const auto& b : organ.bindings())
    if (fromConsole(b.targetKind)) shared.push_back(b.source);
  organ.removeBindings([&](const MidiBinding& b) { return fromConsole(b.targetKind); });
  // What a button works here beside one of the console's own says so: the
  // console's would replace it at the next load (#1214).
  for (MidiBinding b : std::vector<MidiBinding>(organ.bindings()))
    if (!b.alongside && !b.exactValues && std::find(shared.begin(), shared.end(), b.source) != shared.end()) {
      b.alongside = true;
      organ.replace(b);
    }
  // The console's pedals stay the console's: an organ that kept them would
  // count them as its own and not follow a pedal set again (#1389).
  organ.removeBindings([this](const MidiBinding& b) { return isPedalFromConsole(b); });
  return mp::writeTextFile(f, juce::String(organ.toText()));
}

void MasterpieceProcessor::applyConsoleMidi() {
  // Nothing saved for the console yet: whatever the organ's own file carried
  // stays, and moves to the console file with the next save.
  const auto cf = consoleMidiFile();
  if (!cf.existsAsFile()) {
    consoleMidiRead_.store(true, std::memory_order_release);
    return;
  }
  MidiMap console;
  console.fromText(cf.loadFileAsString().toStdString());
  // A line this version cannot read leaves the others in use (#1214).
  for (const auto& u : console.unreadLines())
    juce::Logger::writeToLog("midi: line " + juce::String(u.number) + " of " + cf.getFileName() +
                             " not read, kept in the file: " + juce::String::fromUTF8(u.text.c_str()));
  // An organ with combination buttons of its own takes none of the console's.
  const bool ownButtons = organOwnsCombinationButtons_, noOrgan = loadedOdf_ == juce::File();
  MidiMap ownCombinations;
  if (ownButtons) {
    dropCombinationButtons(console);
    takeCombinationButtons(ownCombinations, midiMap_);
  } else if (!noOrgan && !consoleDivisionals_.empty()) {
    midiMap_.removeBindings([this](const MidiBinding& b) {
      return consoleDivisionals_.count(consoleDivisional(b.targetKind, divisionalByManual(b.targetKind, b.targetId))) != 0;
    });
  }
  // An organ's own file can still hold the player's generals and the like,
  // saved before they had a file of their own (#103). They stay beside the
  // console's wherever the console does not use the same button: dropped,
  // the generals mapped on that organ went silent and their notes played
  // the keyboard, while its divisionals still worked (#366). The next save
  // moves them to the console file.
  MidiMap own;
  for (const auto& b : midiMap_.bindings())
    if (MidiMap::isConsoleTarget(b.targetKind) && !(ownButtons && MidiMap::isCombinationTarget(b.targetKind)))
      own.bindFrom(midiMap_, b);
  midiMap_.removeBindings([](const MidiBinding& b) { return MidiMap::isConsoleTarget(b.targetKind); });
  std::vector<MidiBinding> beside;
  for (const auto& b : midiMap_.bindings())
    if (b.alongside) beside.push_back(b);
  std::unordered_set<MidiSource, MidiSourceHash> taken;
  // The rows are in order of target: one kept beside another can come before
  // it, and the other, bound after it, would replace it (#1214).
  for (const bool alongside : {false, true})
    for (const auto& b : console.bindings())
      if (MidiMap::isConsoleTarget(b.targetKind) && b.alongside == alongside) {
        midiMap_.bindFrom(console, b);
        taken.insert(b.source);
      }
  // What this organ keeps on the same buttons beside them (#1214).
  for (const auto& b : beside) {
    const auto here = midiMap_.bindingsFor(b.targetKind, b.targetId);
    if (std::none_of(here.begin(), here.end(), [&](const MidiBinding* h) { return h->source == b.source; }))
      midiMap_.bindAlongside(b);
  }
  for (const auto& b : own.bindings())
    if (taken.count(b.source) == 0) midiMap_.bindFrom(own, b);
  // The console's divisional pistons by manual (#1259), on the division that
  // manual plays here, unless this organ maps that piston itself.
  // With no organ loaded they stay by their manual, as the page in Settings
  // lists them then (#1910).
  std::set<std::pair<MidiTargetKind, Id>> mappedHere;
  for (const auto& b : midiMap_.bindings())
    if (MidiMap::isDivisionalPiston(b.targetKind)) mappedHere.insert({b.targetKind, b.targetId});
  for (const auto& b : console.bindings()) {
    const Id id = noOrgan ? divisionalByManual(b.targetKind, std::min<Id>(b.targetId, 0))
                          : divisionalFromManual(b.targetKind, b.targetId);
    if (id == 0 || (taken.count(b.source) != 0 && !b.alongside) || mappedHere.count({b.targetKind, id}) != 0) continue;
    MidiBinding here = b;
    here.targetId = id;
    // A button this organ gives a stop of its own stays the stop's.
    if (!b.alongside) {
      MidiSource source = b.source;
      if (source.deviceId != MidiDeviceMap::kAnyDevice)
        source.deviceId = midiMap_.devices().idFor(console.devices().nameFor(b.source.deviceId),
                                                   console.devices().identifierFor(b.source.deviceId));
      const auto& rows = midiMap_.bindings();
      if (std::any_of(rows.begin(), rows.end(), [&](const MidiBinding& r) {
            return r.source == source && r.targetKind != b.targetKind;
          }))
        continue;
    }
    midiMap_.bindFrom(console, here);
  }
  // This organ's own buttons last: one that works a button of the console's
  // here takes it.
  if (ownButtons) takeCombinationButtons(midiMap_, ownCombinations);
  applyConsolePedals(console);
  // The console's lamps and computer keys come with it too. Only its buttons
  // came before: on an organ with no file of its own, or one saved before the
  // lamp was set, the recorder's lamps stayed dark. A target the console has
  // none for keeps what the organ's file gave it, as its buttons do.
  std::set<std::pair<MidiTargetKind, Id>> lit, keyed;
  for (const auto& s : console.sends())
    if (MidiMap::isConsoleTarget(s.targetKind)) lit.insert({s.targetKind, s.targetId});
  for (const auto& [kind, id] : lit) midiMap_.setSendsFor(kind, id, console.sendsFor(kind, id));
  for (const auto& k : console.shortcuts())
    if (MidiMap::isConsoleTarget(k.targetKind)) keyed.insert({k.targetKind, k.targetId});
  for (const auto& [kind, id] : keyed) midiMap_.setShortcutsFor(kind, id, console.shortcutsFor(kind, id));
  consoleMidiRead_.store(true, std::memory_order_release);
}

const std::vector<PlayerCombinations::Division>& MasterpieceProcessor::playedRows() const {
  if (!playedRowsValid_) {
    playedRows_ = PlayerCombinations::divisionsOf(model_, PlayerCombinations::collect(model_, nullptr));
    playedRowsValid_ = true;
  }
  return playedRows_;
}

Id MasterpieceProcessor::divisionalByManual(MidiTargetKind kind, Id targetId) const {
  if (targetId == 0 || !MidiMap::isDivisionalPiston(kind)) return 0;
  if (targetId < 0) return targetId;  // learned with no organ loaded
  const bool piston = kind == MidiTargetKind::PlayerDivisional;
  const Id division = piston ? playerDivisionalDivision(targetId) : targetId;
  const int slot = PlayerCombinations::manualSlot(model_, playedRows(), division);
  if (slot < 0) return 0;
  return piston ? divisionalOnManual(slot, playerDivisionalPiston(targetId)) : divisionalCancelOnManual(slot);
}

Id MasterpieceProcessor::divisionalFromManual(MidiTargetKind kind, Id byManual) const {
  if (byManual >= 0) return 0;
  const bool piston = kind == MidiTargetKind::PlayerDivisional;
  if (!piston && kind != MidiTargetKind::PlayerDivisionalCancel) return 0;
  const Id code = -byManual - 1;
  const int slot = piston ? static_cast<int>(code / 100) : static_cast<int>(code);
  // The division the Combinations window shows a row for on that manual, so
  // the piston reaches the combinations that row stores (#1558).
  const Id best = PlayerCombinations::divisionAtSlot(model_, playedRows(), slot);
  if (best == 0) return 0;
  return piston ? playerDivisionalTarget(best, static_cast<int>(code % 100)) : best;
}

int MasterpieceProcessor::consoleRoleOf(Id keyboardId) const {
  const int code = couplers_.assignmentCodeFor(keyboardId);
  return code >= 1 && code <= 16 ? code - 1 : -1;
}

std::vector<MidiMap::KeyboardBinding> MasterpieceProcessor::defaultConsoleRows(MidiDeviceMap& devices) const {
  // Shared, not exclusive: a default that puts two roles on one channel was
  // the player's choice, and the MIDI page says so.
  std::vector<MidiMap::KeyboardBinding> rows;
  for (Id kb : couplers_.inputKeyboards()) {
    const auto it = defaultConsole_.find(consoleRoleOf(kb));
    if (it == defaultConsole_.end()) continue;
    MidiMap::KeyboardBinding b;
    b.channel = it->second;
    b.keyboardId = kb;
    if (const auto dev = defaultConsoleDevice_.find(it->first); dev != defaultConsoleDevice_.end())
      b.deviceId = devices.idFor(dev->second);
    rows.push_back(b);
  }
  return rows;
}

bool MasterpieceProcessor::onDefaultChannels(const std::vector<MidiMap::KeyboardBinding>& rows,
                                             MidiDeviceMap devices) const {
  const auto byDefault = defaultConsoleRows(devices);
  return std::is_permutation(rows.begin(), rows.end(), byDefault.begin(), byDefault.end());
}

bool MasterpieceProcessor::keyboardsFollowDefault() const {
  const AudioLock audio(const_cast<MasterpieceProcessor&>(*this));
  return onDefaultChannels(pistonRouted_.load() ? routingBeforePistons_ : midiMap_.keyboardBindings(),
                           midiMap_.devices());
}

void MasterpieceProcessor::followDefaultChannels() {
  {
    const AudioLock audio(*this);
    pistonRouted_.store(false);
    placeKeyboards(defaultConsoleRows(midiMap_.devices()));
  }
  saveMidiMap();
}

void MasterpieceProcessor::changeDefaultConsole(const std::function<void()>& change) {
  {
    const AudioLock audio(*this);
    const bool follows = keyboardsFollowDefault();
    change();
    if (follows) {
      pistonRouted_.store(false);
      placeKeyboards(defaultConsoleRows(midiMap_.devices()));
    }
  }
  writeGlobalFile();
}

void MasterpieceProcessor::setDefaultConsoleChannel(int role, int channel) {
  if (role < 0 || role >= 16) return;
  changeDefaultConsole([this, role, channel] {
    if (channel >= 1 && channel <= 16) defaultConsole_[role] = channel;
    else defaultConsole_.erase(role);
  });
}

void MasterpieceProcessor::setDefaultConsoleDevice(int role, const std::string& name) {
  if (role < 0 || role >= 16) return;
  changeDefaultConsole([this, role, &name] {
    if (!name.empty()) defaultConsoleDevice_[role] = name;
    else defaultConsoleDevice_.erase(role);
  });
}

void MasterpieceProcessor::useChannelsAsDefaultConsole() {
  defaultConsole_.clear();
  defaultConsoleDevice_.clear();
  const auto& names = midiMap_.devices().names();
  for (Id kb : couplers_.inputKeyboards()) {
    const int role = consoleRoleOf(kb);
    if (role < 0) continue;
    defaultConsole_[role] = channelForKeyboard(kb);
    // The console the keyboard is set to, if one is: the default keeps it.
    for (const auto& b : midiMap_.keyboardBindings())
      if (b.keyboardId == kb && b.deviceId > 0 && b.deviceId <= static_cast<int>(names.size())) {
        defaultConsoleDevice_[role] = names[static_cast<size_t>(b.deviceId) - 1];
        break;
      }
  }
  writeGlobalFile();
}

bool MasterpieceProcessor::isPedalFromConsole(const MidiBinding& b) const {
  // With its ends: the console's own pedal learned here with other ends is
  // this organ's (#1887).
  return b.targetKind == MidiTargetKind::ContinuousControl &&
         std::any_of(pedalsFromConsole_.begin(), pedalsFromConsole_.end(), [&](const PlacedPedal& p) {
           const auto& c = p.binding;
           return c.targetId == b.targetId && c.source == b.source && c.lowValue == b.lowValue &&
                  c.highValue == b.highValue && c.invert == b.invert;
         });
}

void MasterpieceProcessor::applyConsolePedals(const MidiMap& console) {
  midiMap_.removeBindings([this](const MidiBinding& b) { return isPedalFromConsole(b); });
  pedalsFromConsole_.clear();
  for (const auto& p :
       consolePedalsOnOrgan(console, expressionShoes(model_), midiMap_, crescendoPedalControl(), pedalChoices_)) {
    midiMap_.bindFrom(console, p.binding);
    for (const auto* here : midiMap_.bindingsFor(MidiTargetKind::ContinuousControl, p.binding.targetId))
      pedalsFromConsole_.push_back({p.pedal, *here});
  }
}

void MasterpieceProcessor::settleConsolePedals() {
  const auto cf = consoleMidiFile();
  MidiMap console;
  if (cf.existsAsFile()) console.fromText(cf.loadFileAsString().toStdString());
  const AudioLock audio(*this);
  // A pedal learned for a box is this organ's, the console's own one too.
  if (learnedCount_ != pedalsLearned_) {
    pedalsLearned_ = learnedCount_;
    if (lastLearned_.targetKind == MidiTargetKind::ContinuousControl) takePedalForOrgan(lastLearned_.targetId);
  }
  applyConsolePedals(console);
}

void MasterpieceProcessor::takePedalForOrgan(Id shoe) {
  pedalsFromConsole_.erase(std::remove_if(pedalsFromConsole_.begin(), pedalsFromConsole_.end(),
                                          [&](const PlacedPedal& p) { return p.binding.targetId == shoe; }),
                           pedalsFromConsole_.end());
  if (pedalChoices_.erase(shoe) != 0) settingsDirty_.store(true, std::memory_order_release);
}

int MasterpieceProcessor::consolePedalChoice(Id shoe) const {
  const auto c = pedalChoices_.find(shoe);
  return c == pedalChoices_.end() ? kPedalByOrder : c->second;
}

void MasterpieceProcessor::setConsolePedalChoice(Id shoe, int n) {
  if (n < kPedalByOrder || n > kConsolePedals) return;
  {
    const AudioLock audio(*this);
    midiMap_.unbindTarget(MidiTargetKind::ContinuousControl, shoe);
    takePedalForOrgan(shoe);
    if (n != kPedalByOrder) pedalChoices_[shoe] = n;
    pistonLamps_.clear();
  }
  settleConsolePedals();
  saveSettings();
  saveMidiMap();
}

void MasterpieceProcessor::clearOrganMidi() {
  {
    const AudioLock audio(*this);
    // The divisionals are the console's too, by their manual.
    const auto organs = [this](const auto& row) {
      return !MidiMap::isConsoleTarget(row.targetKind) && divisionalByManual(row.targetKind, row.targetId) == 0;
    };
    midiMap_.removeBindings(organs);
    for (const auto& s : std::vector<MidiSend>(midiMap_.sends()))
      if (organs(s)) midiMap_.setSendsFor(s.targetKind, s.targetId, {});
    for (const auto& k : std::vector<KeyShortcut>(midiMap_.shortcuts()))
      if (organs(k)) midiMap_.setShortcutsFor(k.targetKind, k.targetId, {});
    sentValues_.clear();
    pedalsFromConsole_.clear();
    pedalChoices_.clear();
    pistonLamps_.clear();
    pistonRouted_.store(false);
    placeKeyboards(defaultConsoleRows(midiMap_.devices()));
  }
  settleConsolePedals();
  saveSettings();
  saveMidiMap();
}

int MasterpieceProcessor::consolePedalOn(Id shoe) const {
  for (const auto& p : pedalsFromConsole_)
    if (p.binding.targetId == shoe) return p.pedal;
  return 0;
}

std::vector<Id> MasterpieceProcessor::consolePedalShoes(int n) const {
  std::vector<Id> out;
  for (const auto& p : pedalsFromConsole_)
    if (p.pedal == n && std::find(out.begin(), out.end(), p.binding.targetId) == out.end())
      out.push_back(p.binding.targetId);
  return out;
}

std::optional<MidiBinding> MasterpieceProcessor::consolePedal(int n) const {
  MidiMap console;
  const auto cf = consoleMidiFile();
  if (!cf.existsAsFile()) return std::nullopt;
  console.fromText(cf.loadFileAsString().toStdString());
  const auto rows = console.bindingsFor(MidiTargetKind::ContinuousControl, consolePedalTarget(n));
  if (rows.empty()) return std::nullopt;
  // The device in this map's numbering, as the rows of the MIDI window name it.
  MidiMap here;
  here.bindFrom(console, *rows.front());
  return here.bindings().front();
}

void MasterpieceProcessor::setConsolePedal(int n, std::optional<MidiSource> source) {
  if ((n < 1 || n > kConsolePedals) && n != kConsoleCrescendo) return;
  MidiMap console;
  const auto cf = consoleMidiFile();
  if (cf.existsAsFile()) console.fromText(cf.loadFileAsString().toStdString());
  const MidiMap previous = console;
  console.setBindingsFor(MidiTargetKind::ContinuousControl, consolePedalTarget(n), {});
  if (source) {
    MidiBinding b;
    b.source = *source;
    b.targetKind = MidiTargetKind::ContinuousControl;
    b.targetId = consolePedalTarget(n);
    // The device named in the console file's own numbering.
    console.bindFrom(midiMap_, b);
  }
  writeConsolePedals(console, previous);
}

void MasterpieceProcessor::writeConsolePedals(const MidiMap& console, const MidiMap& previous) {
  const auto cf = consoleMidiFile();
  cf.getParentDirectory().createDirectory();
  mp::writeTextFile(cf, consoleFileText(console, previous));
  const AudioLock audio(*this);
  applyConsolePedals(console);
}

int MasterpieceProcessor::setConsolePedalEnd(int n, bool open) {
  const auto cf = consoleMidiFile();
  if (!cf.existsAsFile()) return -1;
  MidiMap console;
  console.fromText(cf.loadFileAsString().toStdString());
  const MidiMap previous = console;
  const auto rows = console.bindingsFor(MidiTargetKind::ContinuousControl, consolePedalTarget(n));
  if (rows.empty()) return -1;
  MidiBinding b = *rows.front();
  const int now = lastControllerValue(b.source);
  if (now < 0) return -1;
  if (!movePedalEnd(b, open, now) || !console.replace(b)) return -1;
  writeConsolePedals(console, previous);
  return now;
}

void MasterpieceProcessor::clearDefaultConsole() {
  changeDefaultConsole([this] {
    defaultConsole_.clear();
    defaultConsoleDevice_.clear();
  });
}

void MasterpieceProcessor::readConsoleMidi() {
  const AudioLock audio(*this);
  if (loadedOdf_ != juce::File()) return;
  applySharedPistonCounts();
  if (consoleMidiRead_.load(std::memory_order_acquire)) return;
  // What the last organ leaves when the next one does not load.
  midiMap_.removeBindings([](const MidiBinding& b) { return !MidiMap::isConsoleTarget(b.targetKind); });
  const bool dirty = midiMapDirty_.load(std::memory_order_acquire);
  applyConsoleMidi();
  midiMapDirty_.store(dirty, std::memory_order_release);
}

bool MasterpieceProcessor::loadMidiMap() {
  midiMapUnknownManuals_ = 0;
  playedRowsValid_ = false;
  consoleMidiRead_.store(false, std::memory_order_release);
  switchMidiOwner_ = switchMidiOwners(model_);
  switchTogether_ = switchesTogether(model_);
  // The last organ's stops and shoes go: their switch and control numbers
  // mean other things here. They lingered when this organ had no file.
  midiMap_.removeBindings([](const MidiBinding&) { return true; });
  pedalsFromConsole_.clear();
  pedalsLearned_ = learnedCount_;
  // Their lamps and computer keys as well.
  for (const auto s : std::vector<MidiSend>(midiMap_.sends())) midiMap_.setSendsFor(s.targetKind, s.targetId, {});
  for (const auto k : std::vector<KeyShortcut>(midiMap_.shortcuts()))
    midiMap_.setShortcutsFor(k.targetKind, k.targetId, {});
  const auto f = midiMapFileFor(loadedOdf_);
  // Nothing saved for this organ: the player's own console, when there is one.
  if (f.getFullPathName().isEmpty() || !f.existsAsFile()) {
    for (const auto& b : defaultConsoleRows(midiMap_.devices())) midiMap_.addKeyboardBinding(b);
    applyConsoleMidi();
    return false;
  }
  const auto text = f.loadFileAsString();
  const bool ok = midiMap_.fromText(text.toStdString());
  // A line the reader could not make sense of -- a file edited by hand -- is
  // named in the log with its number, rather than dropped unseen (#1012).
  for (const auto& u : midiMap_.unreadLines())
    juce::Logger::writeToLog("midi: line " + juce::String(u.number) + " of " + f.getFileName() +
                             " not read, skipped: " + juce::String::fromUTF8(u.text.c_str()));
  applyConsoleMidi();
  // Events learned on a stop's copy on another page, before the two shared
  // one set, join the stop's own; the next save writes them there.
  if (const int moved = moveSwitchMidiToOwners(midiMap_, switchMidiOwner_); moved > 0)
    juce::Logger::writeToLog("midi: " + juce::String(moved) +
                             " event(s) of a stop's copy on another page moved to the stop");
  // Keys taught to a manual's picture join the manual itself. A console drawn
  // key by key lays the picture on top, and a right-click there taught a
  // keyboard with no pipes behind it: the manual stayed silent.
  int toManuals = 0;
  for (const auto& [id, kb] : model_.keyboards)
    if (const Id manual = midiKeyboardFor(id); manual != id) toManuals += moveKeyboardMidi(midiMap_, id, manual);
  if (toManuals > 0)
    juce::Logger::writeToLog("midi: " + juce::String(toManuals) +
                             " event(s) of a manual's picture moved to the manual that plays");
  // A mapping saved for other things -- pistons, stops -- but no manuals.
  if (midiMap_.keyboardBindings().empty())
    for (const auto& b : defaultConsoleRows(midiMap_.devices())) midiMap_.addKeyboardBinding(b);

  // The player's file is left as it is (#1640). A line repeated word for word
  // would play each note twice, so the copy is skipped in memory; a manual
  // this organ does not have is kept and counted, and the window says so.
  if (const int repeated = midiMap_.dropRepeatedKeyboardBindings(); repeated > 0)
    juce::Logger::writeToLog("midi: " + juce::String(repeated) +
                             " repeated manual assignment(s) in the saved mapping played once");
  std::vector<Id> organKeyboards;
  organKeyboards.reserve(model_.keyboards.size());
  for (const auto& [id, kb] : model_.keyboards) organKeyboards.push_back(id);
  midiMapUnknownManuals_ = midiMap_.unknownKeyboardBindings(organKeyboards);
  if (!defaultConsole_.empty() && !onDefaultChannels(midiMap_.keyboardBindings(), midiMap_.devices()))
    juce::Logger::writeToLog("midi: this organ has channels of its own, saved with it; the default channels in "
                             "Settings do not reach its keyboards");
  if (midiMapUnknownManuals_ > 0)
    juce::Logger::writeToLog("midi: " + juce::String(midiMapUnknownManuals_) +
                             " manual assignment(s) in the saved mapping name a manual this organ does "
                             "not have; kept as they are");
  return ok;
}

void MasterpieceProcessor::resolveSamplePitches() {
  // What every sample actually holds, decided once per load rather than per
  // note-on, and written into the pipework where the ratio is computed.
  //
  // The registry and the pipework hold SEPARATE COPIES of each SampleRef
  // (OdfLoader assigns `attack.sample = sampleIt->second`), and it is the
  // pipework's copies that a sounding note reads. Resolving only the registry
  // would look entirely correct in a debugger and change nothing anybody can
  // hear.
  std::unordered_map<Id, std::pair<double, double>> resolved; // id -> {fileNote, hz}
  std::array<int, 8> tally{};
  // Samples decided to be noise placeholders without a pipe to judge by: a
  // pipe that plays one looks again with its own pitch in hand (#154).
  std::unordered_set<Id> placeholders;

  auto resolveOne = [&](SampleRef& ref, double pipeHz = 0.0) {
    const auto it = resolved.find(ref.sampleId);
    if (it != resolved.end() && !(pipeHz > 0.0 && placeholders.count(ref.sampleId) != 0)) {
      ref.fileMidiNote = it->second.first;
      ref.resolvedPitchHz = it->second.second;
      return;
    }
    SamplePitchInputs in;
    in.methodCode = ref.pitchMethodCode;
    in.exactHz = ref.pitchHz;
    in.normalMidiNote = ref.midiNote;
    in.rankBasePitch64ftHarmonicNum = ref.rankBasePitch64ftHarmonicNum;
    in.fileName = ref.fileName;
    in.pipeNominalHz = pipeHz;
    if (const SampleBuffer* buf = samples_.describe(ref.sampleId))
      in.fileMidiNote = buf->fileMidiNote;

    const SamplePitchResult r =
        resolveSamplePitch(in, 440.0, model_.basePitchHz);
    ref.fileMidiNote = in.fileMidiNote;
    ref.resolvedPitchHz = r.hz;
    // A pipe's own judgement stays with that pipe; the shared answer is the
    // one made without one.
    if (pipeHz > 0.0 && it != resolved.end()) return;
    resolved.emplace(ref.sampleId,
                     std::make_pair(in.fileMidiNote, r.hz));
    if (r.route == PitchRoute::NoisePlaceholder) placeholders.insert(ref.sampleId);
    const auto slot = static_cast<size_t>(r.route);
    if (slot < tally.size()) ++tally[slot];
  };

  for (auto& [id, ref] : model_.samples) resolveOne(ref);
  for (auto& [rankId, rank] : model_.ranks)
    for (auto& pipe : rank.pipes) {
      // A pipe that plays a neighbour's samples is judged by the pipe they
      // were recorded for: the shared sample is resolved as if it were
      // recorded for the wrong pipe otherwise.
      const Pipe* judge = &pipe;
      if (pipe.borrowedFromPipeId != 0) {
        const auto it = pipeById_.find(pipe.borrowedFromPipeId);
        if (it != pipeById_.end()) judge = it->second;
      }
      // The pitch the pipe is keyed to, untempered: enough to tell a real
      // declaration of the base pitch from a placeholder.
      const double base = model_.basePitchHz > 0.0 ? model_.basePitchHz : 440.0;
      const int harm = judge->basePitch64ftHarmonicNum > 0 ? judge->basePitch64ftHarmonicNum : 8;
      const double pipeHz = rank.isNoise || judge->midiNote < 0
                                ? 0.0
                                : base * std::pow(2.0, (judge->midiNote - 69) / 12.0) * harm / 8.0;
      for (auto& layer : pipe.layers) {
        for (auto& a : layer.attacks) resolveOne(a.sample, pipeHz);
        for (auto& rel : layer.releases) resolveOne(rel.sample, pipeHz);
      }
    }

  // Said out loud, because a set resolving entirely by file name or not at
  // all is a set whose pitch nobody has checked -- and it sounds plausible
  // right up to the first rank that reuses one recording across pipes.
  juce::String line = "pitch: samples resolved by";
  for (size_t i = 0; i < tally.size(); ++i) {
    if (tally[i] == 0) continue;
    line << " " << pitchRouteName(static_cast<PitchRoute>(i)) << "="
         << tally[i];
  }
  juce::Logger::writeToLog(line);

  // The organ's own pitch, where the definition does not state it (mattrixed,
  // #1271): Alessandria states none and its A pipes are recorded at 448 Hz.
  // Taken as 440, "the organ's own" was called 440 while it sounded at 448,
  // and choosing 440 changed nothing. Read from the A pipes of octave ranks
  // alone, so neither an unequal temperament nor a mutation leans it.
  // Found before the load from the files' notes, it stands: the samples were
  // retuned for it.
  if (!model_.basePitchDeclared && !ownPitchFromFiles_)
    findOwnPitch([](const SampleRef& ref, double) { return ref.resolvedPitchHz; });
}

bool MasterpieceProcessor::findOwnPitch(const std::function<double(const SampleRef&, double)>& hzOf) {
  std::vector<double> cents;
  // A GrandOrgue organ at 392 Hz is 200 cents down. Files that all say note 60,
  // an editor's default, stay out: that is 300 cents from any A.
  const double widest = grandOrgueSet_ ? 250.0 : 150.0;
  for (const auto& [rankId, rank] : model_.ranks) {
    (void)rankId;
    if (rank.isNoise || rank.noiseEffect) continue;
    for (const auto& pipe : rank.pipes) {
      if (pipe.midiNote < 0 || pipe.midiNote % 12 != 9 || pipe.borrowedFromPipeId != 0) continue;
      const int harm = pipe.basePitch64ftHarmonicNum > 0 ? pipe.basePitch64ftHarmonicNum : 8;
      if ((harm & (harm - 1)) != 0) continue;  // 16', 8', 4', 2'..., not a quint or a tierce
      const double nominal = 440.0 * std::pow(2.0, (pipe.midiNote - 69) / 12.0) * harm / 8.0;
      for (const auto& layer : pipe.layers)
        for (const auto& a : layer.attacks) {
          const double hz = hzOf(a.sample, nominal);
          if (!(hz > 0.0)) continue;
          // A GrandOrgue set plays each sample moved by the pipe's own tuning.
          const double c = 1200.0 * std::log2(hz / nominal) + (grandOrgueSet_ ? pipe.baseTuningDeviationCents : 0.0);
          if (std::abs(c) < widest) cents.push_back(c);
        }
    }
  }
  if (cents.size() < 3) return false;
  const auto mid = cents.begin() + static_cast<std::ptrdiff_t>(cents.size() / 2);
  std::nth_element(cents.begin(), mid, cents.end());
  const double median = *mid;
  if (std::abs(median) < 1.5) return false;
  model_.basePitchHz = std::round(4400.0 * std::pow(2.0, median / 1200.0)) / 10.0;
  juce::Logger::writeToLog("pitch: no base pitch stated; the organ's own A from " +
                           juce::String(static_cast<int>(cents.size())) + " A pipes: " +
                           juce::String(model_.basePitchHz, 1) + " Hz");
  return true;
}

void MasterpieceProcessor::findOwnPitchBeforeLoad(const std::string& organRootDir) {
  ownPitchFromFiles_ = false;
  if (!grandOrgueSet_ && (!tuneAtLoad_.load() || graph_.engineSwitch.simpleWavOnly || model_.basePitchDeclared)) return;
  // The attack samples of the A pipes findOwnPitch reads, each file once.
  std::vector<Id> ids;
  std::unordered_set<Id> seen;
  for (const auto& [rankId, rank] : model_.ranks) {
    (void)rankId;
    if (rank.isNoise || rank.noiseEffect) continue;
    for (const auto& pipe : rank.pipes) {
      if (pipe.midiNote < 0 || pipe.midiNote % 12 != 9 || pipe.borrowedFromPipeId != 0) continue;
      for (const auto& layer : pipe.layers)
        for (const auto& a : layer.attacks)
          if (seen.insert(a.sample.sampleId).second) ids.push_back(a.sample.sampleId);
    }
  }
  // A GrandOrgue organ in a package needs some of them unpacked: nothing after
  // the load looks again.
  const auto notes = samples_.readFileMidiNotes(ids, model_, organRootDir, grandOrgueSet_ ? 32 : 0,
                                                [this] { return loadProgress_.isCancelled(); });
  if (notes.empty()) return;
  const double stated = model_.basePitchHz;
  // A GrandOrgue definition has no pitch of its own to state: the import puts
  // 440 there and declares every sample to be in tune with it, so that each
  // plays as recorded. The organ's A is in the files (#1801). The samples move
  // with it, so the organ still plays as recorded at its own pitch.
  if (grandOrgueSet_) {
    ownPitchFromFiles_ = findOwnPitch([&](const SampleRef& ref, double) {
      const auto it = notes.find(ref.sampleId);
      return it == notes.end() || it->second <= 0.0 ? 0.0 : 440.0 * std::pow(2.0, (it->second - 69.0) / 12.0);
    });
    if (!ownPitchFromFiles_ || !(stated > 0.0)) return;
    const double moved = model_.basePitchHz / stated;
    const auto move = [moved](SampleRef& ref) {
      // 100 Hz is the mark of a noise, not a pitch.
      if (ref.pitchMethodCode == 4 && std::abs(ref.pitchHz - 100.0) > 1e-9) ref.pitchHz *= moved;
    };
    for (auto& [id, ref] : model_.samples) move(ref);
    for (auto& [id, rank] : model_.ranks)
      for (auto& pipe : rank.pipes)
        for (auto& layer : pipe.layers) {
          for (auto& a : layer.attacks) move(a.sample);
          for (auto& r : layer.releases) move(r.sample);
        }
    return;
  }
  ownPitchFromFiles_ = findOwnPitch([&](const SampleRef& ref, double nominal) {
    const auto it = notes.find(ref.sampleId);
    if (it == notes.end()) return 0.0;
    SamplePitchInputs in;
    in.methodCode = ref.pitchMethodCode;
    in.exactHz = ref.pitchHz;
    in.normalMidiNote = ref.midiNote;
    in.rankBasePitch64ftHarmonicNum = ref.rankBasePitch64ftHarmonicNum;
    in.fileName = ref.fileName;
    in.fileMidiNote = it->second;
    SamplePitchResult r = resolveSamplePitch(in, 440.0, stated);
    if (r.route == PitchRoute::NoisePlaceholder) {
      in.pipeNominalHz = nominal;
      r = resolveSamplePitch(in, 440.0, stated);
      if (r.route == PitchRoute::NoisePlaceholder) return 0.0;
    }
    return r.hz;
  });
}

void MasterpieceProcessor::loadTremulantShapes(const std::string& organRootDir) {
  clearPipeStarts();
  tremShapes_.clear();
  tremWaveSlots_.clear();
  tremWaveSlotOf_.clear();
  if (model_.tremulantWaveforms.empty() || model_.tremulantPipes.empty()) return;

  // The waveforms some pipe follows, and their files.
  std::unordered_set<Id> used;
  for (const auto& [pipeId, mod] : model_.tremulantPipes)
    if (mod.waveformId != 0) used.insert(mod.waveformId);
  std::vector<Id> files;
  std::unordered_set<Id> seen;
  for (const Id w : used) {
    const auto it = model_.tremulantWaveforms.find(w);
    if (it == model_.tremulantWaveforms.end()) continue;
    const Id sample = it->second.pitchAndFundamentalSampleId;
    if (sample != 0 && seen.insert(sample).second) files.push_back(sample);
  }
  if (files.empty()) return;
  std::sort(files.begin(), files.end());

  // A cancelled load leaves them unread, and its tremulants play their sine.
  const auto read = samples_.readWaveformFiles(files, model_, organRootDir,
                                               [this] { return loadProgress_.isCancelled(); });
  std::unordered_map<Id, int> shapeOf; // sample id -> tremShapes_ index
  int capped = 0;
  for (const Id sample : files) {
    const auto f = read.find(sample);
    if (f == read.end()) continue;
    const SampleLibrary::WaveformFile& file = f->second;
    TremulantShape shape;
    if (!buildTremulantShape(file.ch0.data(), file.ch1.empty() ? nullptr : file.ch1.data(),
                             file.ch0.size(), static_cast<size_t>(file.loopStart),
                             static_cast<size_t>(file.loopEnd), shape))
      continue;
    if (shape.pitchCapped) ++capped;
    shapeOf[sample] = static_cast<int>(tremShapes_.size());
    tremShapes_.push_back(shape);
  }
  normaliseTremulantShapes(tremShapes_);

  // A slot per tremulant and file, in a stable order.
  std::vector<Id> waves(used.begin(), used.end());
  std::sort(waves.begin(), waves.end());
  std::map<std::pair<Id, int>, int> slotOf;
  for (const Id w : waves) {
    const auto it = model_.tremulantWaveforms.find(w);
    if (it == model_.tremulantWaveforms.end()) continue;
    if (model_.tremulants.count(it->second.tremulantId) == 0) continue;
    const auto s = shapeOf.find(it->second.pitchAndFundamentalSampleId);
    if (s == shapeOf.end()) continue;
    const auto key = std::make_pair(it->second.tremulantId, s->second);
    auto slot = slotOf.find(key);
    if (slot == slotOf.end()) {
      slot = slotOf.emplace(key, static_cast<int>(tremWaveSlots_.size())).first;
      tremWaveSlots_.push_back({it->second.tremulantId, s->second, -1});
    }
    tremWaveSlotOf_[w] = slot->second;
  }
  juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(tremShapes_.size())) + " of " +
                           juce::String(static_cast<int>(files.size())) +
                           " tremulant waveform file(s) read; " +
                           juce::String(static_cast<int>(tremWaveSlotOf_.size())) + " of " +
                           juce::String(static_cast<int>(used.size())) +
                           " waveform(s) play their recorded shape, the rest their tremulant's sine" +
                           (capped > 0 ? "; " + juce::String(capped) +
                                             " file(s) swing past 50 cents and play at the standard depth"
                                       : juce::String()));
}

double MasterpieceProcessor::pipeTargetHzFor(const Pipe& pipe, const PipeLayer& layer,
                                              bool originalPitch, bool atRest) const {
  // What this pipe must sound at. Two modes: at the original instrument's own
  // pitch (which is why anyone samples a particular organ), or at a tempered
  // pitch derived from the keyboard. A pipe with no declared original pitch
  // falls back to the tempered path rather than going silent.
  double targetHz = 0.0;
  if (originalPitch && pipe.originalOrganPitchHz > 0.0) {
    targetHz = pipe.originalOrganPitchHz;
  } else {
    const Temperament& tuning = activeTuning();
    targetHz = pipeTargetHz(pipe.midiNote, pipe.basePitch64ftHarmonicNum,
                            model_.basePitchHz, pipe.baseTuningDeviationCents + fixedNoteCents(tuning),
                            tuning, 0);
    // The pipe's own tuning error, as the set states it (#808): a pipe tuned
    // to a temperament lands near its note, never exactly on it.
    if (pipe.tuningErrorUnit != 0.0)
      targetHz *= std::pow(2.0, tuningErrorCents(pipe.tuningErrorUnit, pipe.tuningErrorMaxCents,
                                                 pipe.tuningErrorMaxHz, targetHz) /
                                    1200.0);
  }
  // The player's pitch moves the whole organ, in either mode.
  targetHz *= pitchFactor();
  // The layer's own detune, a celeste's beat (#261).
  if (layer.detuneCents != 0.0) targetHz *= std::pow(2.0, layer.detuneCents / 1200.0);

  // Detuning rides on the target, not on the recorded pitch: it is a change
  // to what this pipe should sound, not a claim about what the file holds.
  // Applied to the original-organ path too — an instrument left out of tune
  // was out of tune at its own pitch as well. Zero under simpleWavOnly.
  if (layer.pitchControlId != 0)
    targetHz = detunedTargetHz(targetHz, atRest ? detuneAtRest(layer) : detuneControlValue(layer),
                               detuneCentre(layer),
                               layer.pitchSensitivityHzPerUnit);
  return targetHz;
}

// The temperament this organ sounds in: the player's choice for it, else the
// organ's own. An unresolved one leaves this empty, which the solver reads as
// equal; the loader has already warned.
void MasterpieceProcessor::resolveTuning() {
  organTuning_ = Temperament{};
  const auto it = model_.temperaments.find(model_.defaultTemperamentId);
  if (it != model_.temperaments.end() && it->second.resolved) {
    organTuning_.name = it->second.name;
    organTuning_.centsOffset12 = it->second.centsOffset12;
  }
  setTemperament(temperamentChoice_, nullptr, /*remember=*/false);
}

void MasterpieceProcessor::armBake() {
  bakeOwners_.clear();
  bakeShelves_.clear();
  // Retuning at load is the player's choice, and off with all effects
  // bypassed; the pipes' shelves go into the samples it retunes, the ones that
  // play at their pipe's own pitch (#1749). The loops are lined up in any
  // case: a voice fades at their join either way.
  const bool retune = tuneAtLoad_.load() && !graph_.engineSwitch.simpleWavOnly;
  // A file at half the device's rate keeps its rate, for the voices to
  // render at it (#1591).
  samples_.setBakeKeepsHalfRate(featureOn("native-rate", nativeRate_));
  // Ranks and pipes in the order of their ids, so the same organ gives the
  // same owners and the same stamp on every load.
  std::vector<Id> rankIds;
  for (const auto& [id, rank] : model_.ranks)
    if (!rank.isNoise) rankIds.push_back(id);
  std::sort(rankIds.begin(), rankIds.end());
  const double base = model_.basePitchHz > 0.0 ? model_.basePitchHz : 440.0;
  uint64_t hash = 1469598103934665603ull;
  std::unordered_set<Id> asRecorded;
  // The pipe's own shelves to filter into its samples (#1749): its voicing
  // shelf and its harmonic level, as the voices would run them (armShelf).
  // None for a layer whose harmonics a knob moves: the voices follow it. A
  // sample two layers share with different shelves, or at different pitches,
  // keeps them in the voices: a shelf in the frames moves with the pitch the
  // frames are played at. So does a sample a pipe borrows from a neighbour.
  std::unordered_set<Id> shelfClash;
  const bool shelvesOn = retune && featureOn("bake-shelves", true) && sampleRate_ > 0.0;
  for (Id rankId : rankIds)
    for (const auto& pipe : model_.ranks.at(rankId).pipes) {
      if (pipe.borrowedFromPipeId == 0) continue;
      for (const auto& layer : pipe.layers) {
        for (const auto& a : layer.attacks) shelfClash.insert(a.sample.sampleId);
        for (const auto& rel : layer.releases) shelfClash.insert(rel.sample.sampleId);
      }
    }
  const auto shelvesOf = [&](const PipeLayer& layer) {
    std::vector<std::array<double, 3>> sh;
    if (!shelvesOn || layer.harmonicControlId != 0) return sh;
    if (layer.voicingShelfDb != 0.0)
      sh.push_back({layer.voicingShelfKHz, layer.voicingShelfWidthPct, layer.voicingShelfDb});
    // At the pitch the recording holds, as the voice places it: its
    // frequency is found as the file loads (bakeShelvesFor).
    if (std::fabs(layer.harmonicLevelDb) > 1.0e-3) sh.push_back({0.0, 100.0, layer.harmonicLevelDb});
    return sh;
  };
  const auto mix = [&hash](double v) {
    uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    hash = (hash ^ bits) * 1099511628211ull;
  };
  for (Id rankId : rankIds)
    for (const auto& pipe : model_.ranks.at(rankId).pipes) {
      // A pipe that plays a neighbour's samples leaves them to the neighbour.
      if (pipe.borrowedFromPipeId != 0 || pipe.midiNote < 0) continue;
      const int harm = pipe.basePitch64ftHarmonicNum > 0 ? pipe.basePitch64ftHarmonicNum : 8;
      const double pipeHz = base * std::pow(2.0, (pipe.midiNote - 69) / 12.0) * harm / 8.0;
      for (const auto& layer : pipe.layers) {
        const bool original =
            graph_.engineSwitch.playAtOriginalOrganPitch && pipe.originalOrganPitchHz > 0.0;
        const double target = pipeTargetHzFor(pipe, layer, original, true);
        // A layer that states its loop in frames of the file counts them in
        // the file as recorded: its samples stay as they are.
        const bool framesStated = layer.loopStartFrames >= 0 && layer.loopEndFrames > layer.loopStartFrames;
        const auto own = [&](const SampleRef& ref) {
          if (framesStated) {
            asRecorded.insert(ref.sampleId);
            return;
          }
          auto sh = shelvesOf(layer);
          if (bakeOwners_.emplace(ref.sampleId, BakeOwner{&pipe, &layer, &ref, pipeHz}).second) {
            mix(static_cast<double>(ref.sampleId));
            mix(target);
            mix(layer.percussive ? 0.0 : layer.loopCrossfadeMs);
            if (!sh.empty()) bakeShelves_.emplace(ref.sampleId, std::move(sh));
          } else {
            const auto it = bakeShelves_.find(ref.sampleId);
            const double ownerHz = bakeOwners_.at(ref.sampleId).pipeHz;
            const bool same = (it == bakeShelves_.end() ? sh.empty() : it->second == sh) &&
                              std::fabs(pipeHz - ownerHz) <= 0.01 * ownerHz;
            if (!same) shelfClash.insert(ref.sampleId);
          }
        };
        for (const auto& a : layer.attacks) own(a.sample);
        for (const auto& rel : layer.releases) own(rel.sample);
      }
    }
  // Whichever pipe came first: one layer counting the file's frames keeps
  // the sample as recorded for all.
  for (Id id : asRecorded) bakeOwners_.erase(id);
  for (Id id : shelfClash) bakeShelves_.erase(id);
  for (auto it = bakeShelves_.begin(); it != bakeShelves_.end();)
    it = bakeOwners_.count(it->first) == 0 ? bakeShelves_.erase(it) : std::next(it);
  // Filtered samples are filtered for their shelves and the device's rate:
  // the stamp names them. Nothing to filter turns it off, and an organ with
  // none keeps the cache it had.
  if (bakeShelves_.empty()) {
    samples_.setBakeShelves({}, {});
  } else {
    std::vector<Id> ids;
    for (const auto& [id, sh] : bakeShelves_) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    uint64_t sh = 1469598103934665603ull;
    const auto put = [&sh](double v) {
      uint64_t bits = 0;
      std::memcpy(&bits, &v, sizeof(bits));
      sh = (sh ^ bits) * 1099511628211ull;
    };
    // Under the rate the samples share at the device's rate and at half of it
    // too, for a cache that serves both (SampleLibrary::sharedRate).
    const auto stampAt = [&](double rate) {
      sh = 1469598103934665603ull;
      put(rate);
      for (Id id : ids) {
        put(static_cast<double>(id));
        for (const auto& one : bakeShelves_.at(id))
          for (double v : one) put(v);
      }
      return juce::String::toHexString(static_cast<juce::int64>(sh)).toStdString();
    };
    samples_.setBakeShelves([this](Id id, double note) { return bakeShelvesFor(id, note); }, stampAt(sampleRate_),
                            stampAt(SampleLibrary::sharedRate(sampleRate_)));
  }
  // The loop's fade its pipe's layer asks of a voice; none for a pipe that is
  // struck, which plays through its file's loop. The stamp above does not
  // tell a layer that is struck without being percussive: most sets have
  // some, their keys' clicks, and every one of them would write its cache
  // again. Where a cache from before holds such a fade, the library reads
  // that sample from its file (SampleLibrary::loadAll).
  const auto fadeOf = [this](Id id) {
    const auto it = bakeOwners_.find(id);
    return it == bakeOwners_.end() || it->second.layer->struck() ? 0.0 : it->second.layer->loopCrossfadeMs;
  };
  samples_.setLoopFade(fadeOf);
  if (!retune) {
    samples_.setBake(0.0, {}, {});
    return;
  }
  samples_.setBakeLoopFade(fadeOf);
  samples_.setBake(sampleRate_ > 0.0 ? sampleRate_ : 0.0,
                   [this](Id id, double note) { return bakeRatioFor(id, note); },
                   juce::String::toHexString(static_cast<juce::int64>(hash)).toStdString());
}

std::vector<std::array<double, 3>> MasterpieceProcessor::bakeShelvesFor(Id sampleId, double fileMidiNote) const {
  const auto it = bakeShelves_.find(sampleId);
  const auto owner = bakeOwners_.find(sampleId);
  if (it == bakeShelves_.end() || owner == bakeOwners_.end()) return {};
  std::vector<std::array<double, 3>> out;
  for (auto sh : it->second) {
    // The harmonic level's shelf sits where the voice puts it: between the
    // second and third harmonic of the pitch the recording holds, else of
    // the key at its rank's footage (VoiceEngine's harmonicHz).
    if (sh[0] == 0.0) {
      const Pipe& p = *owner->second.pipe;
      double hz = bakeFileHz(owner->second, fileMidiNote);
      if (!(hz > 0.0))
        hz = 440.0 * std::pow(2.0, (p.midiNote - 69) / 12.0) *
             (p.basePitch64ftHarmonicNum > 0 ? p.basePitch64ftHarmonicNum : 8) / 8.0;
      if (!(hz > 0.0 && 3.0 * hz < 0.45 * sampleRate_)) continue;
      sh[0] = hz * std::sqrt(6.0) / 1000.0;
    }
    out.push_back(sh);
  }
  return out;
}

double MasterpieceProcessor::bakeRatioFor(Id sampleId, double fileMidiNote) const {
  // No pipe to retune it for -- a noise, a sample whose layer counts the
  // file's frames: kept exactly as recorded, its rate too.
  const auto it = bakeOwners_.find(sampleId);
  if (it == bakeOwners_.end()) return -1.0;
  const BakeOwner& o = it->second;
  const double hz = bakeFileHz(o, fileMidiNote);
  if (!(hz > 0.0)) return 1.0;
  const bool original =
      graph_.engineSwitch.playAtOriginalOrganPitch && o.pipe->originalOrganPitchHz > 0.0;
  const double target = pipeTargetHzFor(*o.pipe, *o.layer, original, true);
  return target > 0.0 ? playbackRatio(target, hz) : 1.0;
}

double MasterpieceProcessor::bakeFileHz(const BakeOwner& o, double fileMidiNote) const {
  // The pitch the file holds, as resolveSamplePitches will decide it once
  // the samples are in: the shared answer first, and the pipe's own look
  // where that one took the declaration for a placeholder.
  SamplePitchInputs in;
  in.methodCode = o.ref->pitchMethodCode;
  in.exactHz = o.ref->pitchHz;
  in.normalMidiNote = o.ref->midiNote;
  in.rankBasePitch64ftHarmonicNum = o.ref->rankBasePitch64ftHarmonicNum;
  in.fileName = o.ref->fileName;
  in.fileMidiNote = fileMidiNote;
  SamplePitchResult r = resolveSamplePitch(in, 440.0, model_.basePitchHz);
  if (r.route == PitchRoute::NoisePlaceholder) {
    in.pipeNominalHz = o.pipeHz;
    r = resolveSamplePitch(in, 440.0, model_.basePitchHz);
    if (r.route == PitchRoute::NoisePlaceholder) return 0.0;
  }
  return r.hz > 0.0 ? r.hz : 0.0;
}

const Pipe* MasterpieceProcessor::borrowedNeighbour(const Pipe& pipe) const {
  if (pipe.borrowedFromPipeId == 0) return nullptr;
  const auto it = pipeById_.find(pipe.borrowedFromPipeId);
  return it == pipeById_.end() ? nullptr : it->second;
}

double MasterpieceProcessor::playbackRatioFor(const Pipe& pipe,
                                             const SampleRef& sample,
                                             const PipeLayer& layer) const {
  // A pipe that plays a neighbour's samples, because its own were left out of
  // the load. The samples were recorded for the neighbour.
  const Pipe* neighbour = borrowedNeighbour(pipe);
  // In the original-pitch mode the two pipes are measured the same way: the
  // mode needs both of them to say what they sounded at.
  const bool originalPitch =
      graph_.engineSwitch.playAtOriginalOrganPitch && pipe.originalOrganPitchHz > 0.0 &&
      (neighbour == nullptr || neighbour->originalOrganPitchHz > 0.0);
  double targetHz = pipeTargetHzFor(pipe, layer, originalPitch);

  // What the file actually holds. An organ sample is recorded from its own
  // pipe, so this is normally close to targetHz and the ratio near 1.0 —
  // resampling only trims it into tune. Getting this wrong is not subtle: use
  // the organ's reference pitch instead of the sample's and every note but A
  // plays at the wrong speed, collapsing the rank toward one pitch.
  // Decided at load time by resolveSamplePitches(), which obeys the set's own
  // Pitch_SpecificationMethodCode instead of guessing from whichever field
  // happens to be filled in. Zero means the set declares no pitch at all.
  double recordedHz = sample.resolvedPitchHz;
  if (recordedHz <= 0.0) {
    // Nothing declares a pitch: assume the sample was recorded at the pipe's
    // own nominal pitch, which makes the ratio 1.0 and is what an untagged
    // organ sample set means.
    //
    // A pipe that plays a neighbour's samples is the exception: its recording
    // was made for the neighbour, at the neighbour's pitch, so the ratio is
    // the two pipes' targets.
    if (neighbour == nullptr) return 1.0;
    const double neighbourHz = pipeTargetHzFor(*neighbour, layer, originalPitch);
    if (neighbourHz <= 0.0) return 1.0;
    return targetHz / neighbourHz;
  }
  return playbackRatio(targetHz, recordedHz);
}

// A keyboard the player has given a channel of its own, for this console,
// leaves its default channel (#585): a Great moved to channel 12 still played
// from channel 2 as well.
bool MasterpieceProcessor::placedByPlayer(Id keyboardId, int deviceId) const {
  for (const auto& b : midiMap_.keyboardBindings()) {
    if (b.deviceId != MidiDeviceMap::kAnyDevice && b.deviceId != deviceId) continue;
    if (b.keyboardId == keyboardId || couplers_.inputKeyboardFor(b.keyboardId) == keyboardId) return true;
  }
  return false;
}

Id MasterpieceProcessor::defaultChannelTakenBy(Id keyboardId) const {
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.keyboardId == keyboardId) return 0;  // the player's own channel
  const int channel = channelForKeyboard(keyboardId);
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.channel == channel && b.keyboardId != keyboardId) return b.keyboardId;
  return 0;
}

void MasterpieceProcessor::setKeyboardDevice(Id keyboardId, int deviceId) {
  const int channel = channelForKeyboard(keyboardId);
  keepRouting();
  setKeyboardForChannel(channel, keyboardId, deviceId, false);
}

std::vector<std::string> MasterpieceProcessor::keyboardRouting() const {
  std::vector<std::string> lines;
  std::vector<Id> ids;
  for (const auto& [id, kb] : model_.keyboards)
    if (kb.accessibleForInput) ids.push_back(id);
  std::sort(ids.begin(), ids.end());
  for (Id id : ids) {
    const Keyboard& kb = model_.keyboards.at(id);
    const Id own = kb.primaryDivisionHint != 0 ? kb.primaryDivisionHint : couplers_.primaryDivisionFor(id);
    int stops = 0;
    for (const auto& [sid, stop] : model_.stops)
      if (own != 0 && stop.divisionId == own) ++stops;
    std::vector<std::string> by;
    for (const auto& b : midiMap_.keyboardBindings()) {
      if (b.keyboardId != id) continue;
      const std::string channel = b.channel == 0 ? "every channel" : "channel " + std::to_string(b.channel);
      const std::string device = b.deviceId == MidiDeviceMap::kAnyDevice
                                     ? std::string("any device")
                                     : midiMap_.devices().displayName(b.deviceId);
      by.push_back(channel + " of " + device);
    }
    if (by.empty() && kb.assignmentCode > 0)
      by.push_back("channel " + std::to_string(kb.assignmentCode) + " with no device");
    std::string line = "Keyboard " + std::to_string(id) + " \"" + kb.name + "\": ";
    line += stops == 0 ? std::string("no stops of its own") : std::to_string(stops) + (stops == 1 ? " stop" : " stops");
    line += "; played by ";
    for (size_t i = 0; i < by.size(); ++i) line += (i == 0 ? "" : ", ") + by[i];
    if (by.empty()) line += "nothing";
    if (stops == 0 && !by.empty()) line += "; it sounds only through couplers";
    lines.push_back(line);
  }
  return lines;
}

Id MasterpieceProcessor::keyboardForChannel(int channel, int deviceId) const {
  // A binding that names this console beats one that does not, so a rig can be
  // set up loosely and one keyboard pinned exactly.
  Id loose = 0;
  for (const auto& b : midiMap_.keyboardBindings()) {
    if (b.channel != 0 && b.channel != channel) continue;
    if (b.deviceId == deviceId && b.deviceId != MidiDeviceMap::kAnyDevice)
      return b.keyboardId;
    if (b.deviceId == MidiDeviceMap::kAnyDevice && loose == 0)
      loose = b.keyboardId;
  }
  if (loose != 0) return loose;

  // A MIDI device plays only what the player has chosen for it: a channel set
  // for a keyboard, on this organ or in the default console. Many controllers
  // send their pads as notes on channel 1, which is the pedal in the organ's
  // own numbering: two Launchpads used for stops played the pedals (#942). So
  // a device nobody has set up reaches its learned controls and no keyboard,
  // as in GrandOrgue and rusty-pipes.
  if (deviceId != MidiDeviceMap::kAnyDevice) return 0;

  // Hauptwerk's own default, for what comes with no device: the on-screen
  // keys, the web console and a plugin's host. The assignment code IS the
  // channel. Code 1 is the pedal, 2 the first manual, and so on, so an organ
  // plays the way its author expected before anyone maps anything.
  for (Id kb : couplers_.inputKeyboards())
    if (couplers_.assignmentCodeFor(kb) == channel && !placedByPlayer(kb, deviceId)) return kb;

  // A channel nothing claims plays the default manual only while nothing says
  // what the channels are: an organ that declares no channels, played before
  // any are set. Once the player has set some, or the organ declares its own,
  // a channel neither names is silent -- a console's piston buttons sending
  // notes on a channel of their own played the manual (a Buckeburg report).
  if (!midiMap_.keyboardBindings().empty()) return 0;
  for (Id kb : couplers_.inputKeyboards())
    if (couplers_.assignmentCodeFor(kb) > 0) return 0;
  return fallbackKeyboard_;
}

juce::String MasterpieceProcessor::keyboardSourceText(Id keyboardId) const {
  // A drawn manual stands for the keyboard a player plays: that one's name,
  // channel and device.
  const Id input = couplers_.inputKeyboardFor(keyboardId);
  const Id played = input != 0 ? input : keyboardId;
  const auto it = model_.keyboards.find(played);
  if (it == model_.keyboards.end()) return {};
  // Once the player has set channels, a keyboard left without one plays from
  // no MIDI device: the organ's own channel shown for it was taken by another
  // keyboard (Friesach: the Solowerk's own 4, the Pedal set to 4).
  if (!midiMap_.keyboardBindings().empty()) {
    bool set = false;
    for (const auto& b : midiMap_.keyboardBindings())
      set |= (b.keyboardId == played || b.keyboardId == keyboardId) && b.channel > 0;
    if (!set)
      return TRANS("%1: no channel set, set it in Settings > MIDI > Keyboards")
          .replace("%1", juce::String::fromUTF8(it->second.name.c_str()));
  }
  const int channel = channelForKeyboard(played);
  int device = 0;
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.keyboardId == played && b.deviceId != MidiDeviceMap::kAnyDevice) device = b.deviceId;
  if (device == 0) device = lastDeviceOnChannel(channel);
  const auto name = juce::String::fromUTF8(it->second.name.c_str());
  if (device != 0)
    if (const auto dev = midiMap_.devices().displayName(device); !dev.empty())
      return TRANS("%1: %2, channel %3")
          .replace("%1", name)
          .replace("%2", juce::String::fromUTF8(dev.c_str()))
          .replace("%3", juce::String(channel));
  return TRANS("%1: channel %2").replace("%1", name).replace("%2", juce::String(channel));
}

juce::String MasterpieceProcessor::unplayedNoteText(const UnplayedNote& note) const {
  if (note.count == 0) return {};
  const auto dev = midiMap_.devices().displayName(note.deviceId);
  const auto who = dev.empty() ? TRANS("A MIDI device") : juce::String::fromUTF8(dev.c_str());
  return TRANS("%1 plays no manual on channel %2: set its channel in Settings > MIDI > Keyboards")
      .replace("%1", who)
      .replace("%2", juce::String(note.channel));
}

int MasterpieceProcessor::channelForKeyboard(Id keyboardId) const {
  // A drawn manual answers to the channel of the keyboard it stands for: the
  // player assigns channels to the keyboards they play, not to the pictures
  // of them. Asked of the drawn one directly, a console whose Manual I was
  // moved to channel 1 lit its pedalboard, which kept the organ's default 1.
  const Id input = couplers_.inputKeyboardFor(keyboardId);
  const Id played = input != 0 ? input : keyboardId;
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.keyboardId == played && b.channel > 0) return b.channel;
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.keyboardId == keyboardId && b.channel > 0) return b.channel;
  int code = couplers_.assignmentCodeFor(played);
  if (code < 1) code = couplers_.assignmentCodeFor(keyboardId);
  if (code >= 1 && code <= 16) return code;
  return 1;
}

namespace {
// A drawn manual that leads to none of the keyboards a player can reach -- an
// organ whose wiring we could not follow -- keeps the plain channel lookup.
// Stricter rules would leave it dead to the mouse and never lit.
bool reachable(const CouplerMatrix& couplers, Id keyboardId) {
  if (couplers.inputKeyboardFor(keyboardId) != 0) return true;
  const auto& inputs = couplers.inputKeyboards();
  return std::find(inputs.begin(), inputs.end(), keyboardId) != inputs.end();
}
} // namespace

int MasterpieceProcessor::litChannelForKeyboard(Id keyboardId) const {
  if (!reachable(couplers_, keyboardId)) return channelForKeyboard(keyboardId);
  const Id input = couplers_.inputKeyboardFor(keyboardId);
  const Id played = input != 0 ? input : keyboardId;
  const int channel = channelForKeyboard(keyboardId);
  // Mapped to it by the player: its notes are this keyboard's, from whichever
  // console the binding names.
  bool claimed = false;
  for (const auto& b : midiMap_.keyboardBindings()) {
    if (b.channel != 0 && b.channel != channel) continue;
    if (b.keyboardId == played || b.keyboardId == keyboardId) return channel;
    claimed = true;
  }
  // The organ's own default, unless the player has given the channel away.
  // A mapped channel plays only what is mapped to it (keyboardForChannel), so
  // a keyboard sitting on it by default hears none of its notes.
  if (claimed) return 0;
  const Id reached = keyboardForChannel(channel, MidiDeviceMap::kAnyDevice);
  return reached == played || reached == keyboardId ? channel : 0;
}

int MasterpieceProcessor::clickChannelForKeyboard(Id keyboardId) const {
  if (!reachable(couplers_, keyboardId)) return channelForKeyboard(keyboardId);
  // A click arrives with no console attached, so it is routed the way
  // keyboardForChannel routes a message from no particular device.
  const Id input = couplers_.inputKeyboardFor(keyboardId);
  const Id played = input != 0 ? input : keyboardId;
  auto reaches = [&](int channel) {
    const Id k = keyboardForChannel(channel, MidiDeviceMap::kAnyDevice);
    return k == played || k == keyboardId;
  };
  const int preferred = channelForKeyboard(keyboardId);
  if (reaches(preferred)) return preferred;
  // A keyboard mapped only for one console, or left without a channel of its
  // own: any channel that does reach it, so its drawn keys still play it.
  for (int channel = 1; channel <= 16; ++channel)
    if (reaches(channel)) return channel;
  return 0;
}

void MasterpieceProcessor::startNote(int channel, int midiNote, int velocity) {
  if (velocity > 0) keyPressed(midiNote);
  if (testNoteOn_.load(std::memory_order_acquire) && testNoteKeyDown(midiNote, velocity)) return;
  // Keyed on the key the player pressed, sounded on the transposed one: the
  // release finds its note by the key, so changing the transposer while a
  // chord is held cannot leave any of it sounding.
  const Id keyboard = keyboardForChannel(channel, noteDeviceId_);
  if (keyboard == 0) {
    if (logMidi_.load(std::memory_order_acquire))
      juce::Logger::writeToLog("midi:     channel " + juce::String(channel) +
                               (noteDeviceId_ != MidiDeviceMap::kAnyDevice
                                    ? " plays no manual: no keyboard is set for this device and channel"
                                      " in Settings > MIDI > Keyboards or Organ > MIDI > Keyboards"
                                    : " plays no manual: not set in Settings > MIDI > Keyboards, nor by the organ"));
    // Said on the status line too: a console that played by the organ's own
    // channels up to 0.9 is silent until its channels are set, and nothing
    // on screen moved to say why.
    if (noteDeviceId_ > 0 && noteDeviceId_ < (1 << 23) && channel >= 1 && channel <= 16 &&
        !couplers_.inputKeyboards().empty()) {
      unplayedNote_.store(static_cast<uint32_t>(noteDeviceId_) << 8 | static_cast<uint32_t>(channel),
                          std::memory_order_release);
      unplayedCount_.fetch_add(1, std::memory_order_acq_rel);
    }
    return;
  }
  // A device's note moves through the manual's key map, as on the claimed
  // path above.
  int sounding = transposed(midiNote), played = midiNote;
  if (noteDeviceId_ != MidiDeviceMap::kAnyDevice) {
    sounding = mappedKey(keyboard, sounding);
    played = mappedKey(keyboard, played);
    if (sounding < 0) return;
  }
  startNoteOnKeyboard(keyboard, noteKey(noteDeviceId_, channel, midiNote), sounding, velocity, played);
}

// The render threads woken for a block that starts voices (#1676), once a
// block, before its first one: from the MIDI, a stop drawn under held keys, or
// a key played on the manual itself (the drawn keys, a score's pedal part).
void MasterpieceProcessor::wakeForBlockStarts() {
  if (startsWokenAt_ == blockSerial_ || voices_.renderThreads() <= 1 || isNonRealtime()) return;
  startsWokenAt_ = blockSerial_;
  voices_.wakeForStarts(static_cast<int>(blockSeconds_.load(std::memory_order_relaxed) * 1.0e6));
}

void MasterpieceProcessor::playDirect(const ScorePlayer::DirectNote& d) {
  const PressId key = mappedNoteKey(MidiDeviceMap::kAnyDevice, 0, d.keyboard, d.note);
  // No console's key: a channel's All Notes Off leaves it alone.
  noteDeviceId_ = MidiDeviceMap::kAnyDevice;
  noteChannel_ = 0;
  noteSent_ = d.note;
  if (d.on) {
    wakeForBlockStarts();
    keyPressed(d.note);
    // The test note takes a drawn key as it takes any other.
    if (testNoteOn_.load(std::memory_order_acquire) && testNoteKeyDown(d.note, 100)) return;
    startNoteOnKeyboard(d.keyboard, key, transposed(d.note), 100, d.note);
  } else {
    keyUp(key, 64);
  }
}

// The score's keys, then the drawn ones of a manual no channel reaches,
// clicked on screen: one instant's keys, so the network works out their pipes
// once, as it does for the keys of one MIDI instant.
void MasterpieceProcessor::playDirectKeys() {
  bool together = false;
  const auto play = [&](const ScorePlayer::DirectNote& d) {
    if (!together) {
      together = keyBatch_ = true;
      net().holdKeySettle(true);
    }
    playDirect(d);
  };
  scorePlayer_.takeDirect(play);
  if (const int ready = directKeysFifo_.getNumReady(); ready > 0) {
    const auto read = directKeysFifo_.read(ready);
    for (int i = 0; i < read.blockSize1; ++i) play(directKeys_[static_cast<size_t>(read.startIndex1 + i)]);
    for (int i = 0; i < read.blockSize2; ++i) play(directKeys_[static_cast<size_t>(read.startIndex2 + i)]);
  }
  if (!together) return;
  flushKeys();
  keyBatch_ = false;
  net().holdKeySettle(false);
}

void MasterpieceProcessor::pressKeyDirect(Id keyboard, int note, bool on) {
  if (keyboard == 0 || note < 0 || note > 127) return;
  const auto write = directKeysFifo_.write(1);
  if (write.blockSize1 > 0)
    directKeys_[static_cast<size_t>(write.startIndex1)] = {keyboard, static_cast<uint8_t>(note), on};
}

void MasterpieceProcessor::setVoicingTarget(Id rankId, Id pipeId) {
  VoicingTarget t;
  if (rankId != 0) t.ranks.push_back(rankId);
  if (pipeId != 0)
    if (const auto rank = model_.ranks.find(rankId); rank != model_.ranks.end())
      for (const auto& pipe : rank->second.pipes)
        if (pipe.pipeId == pipeId) {
          t.scope = VoicingScope::Pipe;
          t.note = pipe.midiNote;
        }
  setVoicingTarget(t);
}

void MasterpieceProcessor::setVoicingTarget(const VoicingTarget& target) {
  const auto chosen = [&target](Id rankId) {
    return std::find(target.ranks.begin(), target.ranks.end(), rankId) != target.ranks.end();
  };
  std::vector<StopRankEntry> swaps;
  for (const auto& [stopId, stop] : model_.stops)
    for (const StopRankEntry& e : stop.ranks)
      if (e.alternateRankId != 0 && e.alternateSwitchId != 0 && chosen(e.rankId) && chosen(e.alternateRankId))
        swaps.push_back(e);
  {
    const AudioLock audio(*this);
    voicingTarget_ = target;
    testNoteSwaps_ = std::move(swaps);
    // The audio thread keeps a voice a rank in here, and must never grow it.
    testNoteIds_.reserve(target.ranks.size());
  }
  Id pipeId = 0;
  if (target.scope == VoicingScope::Pipe)
    if (const auto pipes = pipesOf(model_, target); !pipes.empty()) pipeId = pipes.front().second;
  voicingRank_.store(target.ranks.empty() ? 0 : target.ranks.front(), std::memory_order_release);
  voicingPipe_.store(pipeId, std::memory_order_release);
}

// The test note (#637): with a rank chosen on the Voicing tab, a key sounds
// that rank's pipe alone, which leaves the hands free for the voicing. Any
// key, on any channel: the pipe is the one the key names. Another key moves
// the test note to its pipe, for comparing neighbours (#848); the same key
// again stops it. Audio thread.
bool MasterpieceProcessor::testNoteKeyDown(int midiNote, int velocity) {
  if (voicingTarget_.ranks.empty()) return false;
  if (!testNoteIds_.empty()) {
    const bool same = testNoteKey_.load(std::memory_order_acquire) == midiNote;
    stopTestNote();
    if (same) return true;
  }
  soundTestNote(midiNote, velocity);
  return true;
}

void MasterpieceProcessor::stopTestNote() {
  for (const uint64_t id : testNoteIds_) voices_.noteOff(id, NoteRelease{});
  testNoteIds_.clear();
  testNoteKey_.store(-1, std::memory_order_release);
}

// Every rank of the target at the key, each that has a pipe there. Of a rank
// and the recording a tremulant swaps in for it, the one that plays now.
bool MasterpieceProcessor::soundTestNote(int midiNote, int velocity) {
  const auto waits = [this](Id rankId) {
    bool swappedOut = false;
    for (const StopRankEntry& e : testNoteSwaps_) {
      const bool swapped = net().engaged(e.alternateSwitchId);
      if (rankId == (swapped ? e.alternateRankId : e.rankId)) return false;
      swappedOut = swappedOut || rankId == (swapped ? e.rankId : e.alternateRankId);
    }
    return swappedOut;
  };
  for (const Id rankId : voicingTarget_.ranks) {
    if (testNoteIds_.size() == testNoteIds_.capacity()) break;
    if (waits(rankId)) continue;
    const auto rank = model_.ranks.find(rankId);
    if (rank == model_.ranks.end()) continue;
    for (const auto& pipe : rank->second.pipes) {
      if (pipe.midiNote != midiNote) continue;
      const uint64_t noteId = nextNoteId_++;
      if (startPipeLayers(pipe, rank->first, midiNote, velocity, noteId)) testNoteIds_.push_back(noteId);
      break;
    }
  }
  if (testNoteIds_.empty()) return false;
  testNoteVelocity_ = velocity;
  testNoteKey_.store(midiNote, std::memory_order_release);
  return true;
}

// Voicing is read when a pipe starts, so a test note sounding is struck
// again to be heard with a change; turned off, it stops. Audio thread.
void MasterpieceProcessor::serviceTestNote() {
  if (!testNoteRestart_.exchange(false, std::memory_order_acq_rel) || testNoteIds_.empty()) return;
  const int key = testNoteKey_.load(std::memory_order_acquire);
  stopTestNote();
  if (testNoteOn_.load(std::memory_order_acquire)) soundTestNote(key, testNoteVelocity_);
}

bool MasterpieceProcessor::applyVoicingStep(MidiTargetKind kind) {
  {
    const AudioLock audio(*this);
    if (voicingTarget_.ranks.empty()) return false;
    // A step moves each rank or pipe reached from where it stands, so a
    // group keeps its shape; tenths, so a run of steps lands on the figures
    // the sliders show.
    VoicingField field = VoicingField::Level;
    float by = 0.0f;
    switch (kind) {
      case MidiTargetKind::VoicingLevelDown: by = -0.5f; break;
      case MidiTargetKind::VoicingLevelUp: by = 0.5f; break;
      case MidiTargetKind::VoicingTuneDown: field = VoicingField::Tuning; by = -1.0f; break;
      case MidiTargetKind::VoicingTuneUp: field = VoicingField::Tuning; by = 1.0f; break;
      default: return false;
    }
    if (!stepVoicing(voicing_.live(), model_, voicingTarget_, field, by, voicingRange(field)))
      return false;
  }
  voicingSteps_.fetch_add(1, std::memory_order_acq_rel);
  voicingChanged();
  restartTestNote();
  return true;
}

void MasterpieceProcessor::keyUp(PressId key, int velocity) {
  // The option turned off with the pedal down: let go of what it held.
  if (sustainDown_ && !sustainPedal()) setSustainDown(false);
  // The key's "out" noise, as the key comes up, whether or not the pedal
  // holds its pipes on.
  if (hasKeyNoises_)
    if (const auto held = soundingNotes_.find(key); held != soundingNotes_.end() && !onPedalAlone(key))
      keyUpNoises(held->second);
  if (sustainDown_ && (soundingNotes_.count(key) != 0 || heldKeySwitches_.count(key) != 0 || eventKeys_.count(key) != 0)) {
    if (!onPedalAlone(key)) sustainedKeys_.push_back(key);
    return;
  }
  stopNoteByKey(key, velocity);
}

void MasterpieceProcessor::setSustainDown(bool down) {
  sustainDown_ = down;
  if (down) return;
  // Released in the order they were let go; a copy, since releasing can
  // reach back here through the switch network.
  const std::vector<PressId> keys(sustainedKeys_.begin(), sustainedKeys_.end());
  sustainedKeys_.clear();
  for (PressId key : keys) stopNoteByKey(key, 0);
}

void MasterpieceProcessor::releaseChannel(int channel, int deviceId) {
  // A message from a device releases only what that device played; one that
  // came with no device (the host's merged buffer) speaks for the channel.
  auto fromHere = [channel, deviceId](int ch, int dev) {
    return ch == channel && (deviceId == MidiDeviceMap::kAnyDevice || dev == deviceId);
  };
  std::vector<PressId> keys;
  for (const auto& [key, held] : soundingNotes_)
    if (fromHere(held.channel, held.device)) keys.push_back(key);
  for (const auto& [key, origin] : heldKeySwitchOrigin_)
    if (fromHere(origin.channel, origin.device)) keys.push_back(key);
  for (const auto& [key, origin] : eventKeyOrigin_)
    if (fromHere(origin.channel, origin.device)) keys.push_back(key);
  for (auto& c : contacts_)
    if (fromHere(c.channel, c.device)) c.down = c.waiting = false;
  for (PressId key : keys) {
    sustainedKeys_.erase(std::remove(sustainedKeys_.begin(), sustainedKeys_.end(), key), sustainedKeys_.end());
    stopNoteByKey(key, 0);
  }
}

void MasterpieceProcessor::stopNoteByKey(PressId key, int velocity) {
  const CoupledScope coupled(*this);
  if (const auto sent = keySends_.find(key); sent != keySends_.end()) {
    sendKey(sent->second.first, sent->second.second, velocity, false);
    keySends_.erase(sent);
  }
  if (eventMode()) {
    const auto pressed = eventKeys_.find(key);
    if (pressed == eventKeys_.end()) return;
    const Id keyboard = pressed->second.first;
    const int note = pressed->second.second;
    // The drawn key is the one the hand played, marked down under it: the
    // note sounds elsewhere when the organ is transposed or the device's
    // key map moves it (#1761). Another press of that key keeps it down.
    const auto origin = eventKeyOrigin_.find(key);
    const int played = origin != eventKeyOrigin_.end() ? origin->second.playedNote : note;
    eventKeys_.erase(pressed);
    eventKeyOrigin_.erase(key);
    if (std::none_of(eventKeyOrigin_.begin(), eventKeyOrigin_.end(), [&](const auto& k) {
          return k.second.keyboard == keyboard && k.second.playedNote == played;
        }))
      setKeyDown(keyboard, played, false);
    const bool stillHeld = std::any_of(eventKeys_.begin(), eventKeys_.end(), [&](const auto& k) {
      return k.second.first == keyboard && k.second.second == note;
    });
    if (stillHeld) return;
    palletVelocity_ = velocity;
    keyMoved(keyboard, note, false);
    drainNetworkMoves();
    return;
  }
  heldKeySwitchOrigin_.erase(key);
  if (const auto ks = heldKeySwitches_.find(key); ks != heldKeySwitches_.end()) {
    const Id switchId = ks->second;
    heldKeySwitches_.erase(ks);
    // The key's switch opens while any press of it still holds it: two
    // channels can play one manual's key (#1124).
    const bool stillHeld = std::any_of(heldKeySwitches_.begin(), heldKeySwitches_.end(),
                                       [switchId](const auto& h) { return h.second == switchId; });
    if (!stillHeld) {
      palletVelocity_ = velocity;
      setSwitchEngaged(switchId, false);
    }
  }
  const auto it = soundingNotes_.find(key);
  if (it == soundingNotes_.end()) return;
  NoteRelease rel;
  rel.velocity = velocity;
  // What the couplers opened for this note goes with it.
  releaseCoupledInputs(it->second.id);
  releaseDirectInputs(it->second.id);
  voices_.noteOff(it->second.id, rel);
  const Id releasedOn = it->second.keyboard;
  const int releasedKey = it->second.playedNote;
  soundingNotes_.erase(it);
  // The key stays down while another channel's press of it on this manual
  // still holds it (#1124).
  const bool stillHeld = std::any_of(soundingNotes_.begin(), soundingNotes_.end(), [&](const auto& n) {
    return n.second.keyboard == releasedOn && n.second.playedNote == releasedKey;
  });
  if (!stillHeld) setKeyDown(releasedOn, releasedKey, false);
  scheduleExtremes(releasedOn);
}

void MasterpieceProcessor::scheduleExtremes(Id keyboard) {
  if (!couplers_.hasExtremeActions()) return;
  const double due = blockTimeMs_ + kExtremeSettleMs;
  for (auto& [kb, when] : extremesDue_)
    if (kb == keyboard) {
      when = due;
      return;
    }
  extremesDue_.emplace_back(keyboard, due);  // reserved at construction
}

void MasterpieceProcessor::settleExtremes() {
  const CoupledScope coupled(*this);
  for (size_t i = 0; i < extremesDue_.size();) {
    if (extremesDue_[i].second > blockTimeMs_) {
      ++i;
      continue;
    }
    const Id keyboard = extremesDue_[i].first;
    extremesDue_[i] = extremesDue_.back();
    extremesDue_.pop_back();
    reflowExtremes(keyboard);
  }
}

int MasterpieceProcessor::extremeFor(Id keyboard, int midiNote) const {
  if (!couplers_.hasExtremeActions()) return 0;
  int lowest = midiNote, highest = midiNote;
  for (const auto& [key, held] : soundingNotes_) {
    (void)key;
    if (held.keyboard != keyboard) continue;
    lowest = std::min(lowest, held.midiNote);
    highest = std::max(highest, held.midiNote);
  }
  return CouplerMatrix::extremeOf(midiNote, lowest, highest, bassTop_.load(std::memory_order_relaxed));
}

void MasterpieceProcessor::reflowExtremes(Id keyboard) {
  if (!couplers_.hasExtremeActions()) return;
  const auto same = [](const ExpandedNote& a, const ExpandedNote& b) {
    return a.divisionId == b.divisionId && a.midiNote == b.midiNote;
  };
  const auto contains = [&same](const std::vector<ExpandedNote>& v, const ExpandedNote& n) {
    return std::any_of(v.begin(), v.end(), [&](const ExpandedNote& x) { return same(x, n); });
  };
  for (auto& [key, held] : soundingNotes_) {
    (void)key;
    if (held.keyboard != keyboard) continue;
    const int now = extremeFor(keyboard, held.midiNote);
    if (now == held.extreme) continue;
    const float vel = static_cast<float>(held.velocity) / 127.0f;
    reflowBefore_.clear();
    couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote, vel, engagedSwitches_,
                         keyFlow_, reflowBefore_, held.extreme);
    reflowAfter_.clear();
    couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote, vel, engagedSwitches_,
                         keyFlow_, reflowAfter_, now);
    held.extreme = now;
    // Now the top or the bottom of the chord: what the coupler reaches
    // speaks, under the key's own note id.
    for (const ExpandedNote& reached : reflowAfter_) {
      if (contains(reflowBefore_, reached)) continue;
      if (engageCoupledInput(reached, held.id, held.velocity)) continue;
      for (const auto& rp : resolvePipes(model_, reached.divisionId, reached.midiNote,
                                         engagedStops_, &engagedSwitches_)) {
        const auto rankIt = model_.ranks.find(rp.rankId);
        if (rankIt == model_.ranks.end()) continue;
        for (const auto& pipe : rankIt->second.pipes)
          if (pipe.pipeId == rp.pipeId) {
            startPipeLayers(pipe, rp.rankId, reached.midiNote, held.velocity, held.id);
            break;
          }
      }
    }
    // No longer the top or the bottom: those pipes let go, the key stays down.
    for (const ExpandedNote& reached : reflowBefore_) {
      if (contains(reflowAfter_, reached)) continue;
      releaseCoupledInput(reached, held.id);
      for (const auto& rp : resolvePipes(model_, reached.divisionId, reached.midiNote,
                                         engagedStops_, &engagedSwitches_))
        voices_.noteOffPipe(held.id, rp.pipeId, NoteRelease{});
    }
  }
}

bool MasterpieceProcessor::startVoicesForKey(Id keyboard, int midiNote,
                                             int velocity, uint64_t noteId,
                                             const std::unordered_set<Id>& stops, int extreme,
                                             bool strike) {
  bool anyStarted = false;
  // Which divisions this key actually reaches, at which pitches. This is where
  // couplers live: a drawn "Great to Pedal" is an edge of the key-flow graph
  // that is only walkable while its switch is engaged.
  expandScratch_.clear();
  couplers_.expandInto(static_cast<int>(keyboard), midiNote,
                       static_cast<float>(velocity) / 127.0f, engagedSwitches_,
                       keyFlow_, expandScratch_, extreme);

  for (const ExpandedNote& reached : expandScratch_) {
    const int divisionId = reached.divisionId;
    // A division the note was carried to by a coupler: no key of that
    // division was pressed, so nothing opened its pipe. The coupler closes
    // the division's own input switch the way a key does, and the organ's
    // wiring opens the pipe from there.
    const bool coupled = engageCoupledInput(reached, noteId, velocity);
    // A plain key's input (couplerSwitch 0) opens the pipes through the
    // wiring; the stops still give the key's own noises.
    if (coupled && reached.couplerSwitch != 0) continue;
    // A division played straight from the keys whose input switch still
    // carries pipes (key-action noises): the key closes that switch too.
    if (strike && !directInputs_.empty())
      openDirectInput(divisionId, reached.midiNote, velocity, noteId);
    if (strike && hasKeyNoises_)
      playKeyNoises(divisionId, reached.midiNote, StopRankEntry::kOnEngage, velocity);
    resolveScratch_.clear();
    resolvePipesInto(model_, divisionId, reached.midiNote, stops, &engagedSwitches_,
                     resolveScratch_);
    for (const auto& rp : resolveScratch_)
      if (rp.pipe != nullptr &&
          startPipeLayers(*rp.pipe, rp.rankId, reached.midiNote, velocity, noteId))
        anyStarted = true;
  }

  return anyStarted;
}

// Where a pipe stands, from the tables the load and prepareEngine() build.
MasterpieceProcessor::PipeStart MasterpieceProcessor::findPipeStart(const Pipe& pipe) const {
  PipeStart at;
  at.busIndex = busForPipe(pipe.pipeId);
  if (const auto w = pipeWindIndex_.find(pipe.pipeId); w != pipeWindIndex_.end()) at.windIndex = w->second;
  // Which tremulant reaches this pipe.
  const auto tm = model_.tremulantPipes.find(pipe.pipeId);
  if (tm == model_.tremulantPipes.end()) return at;
  const auto ti = tremIndexOf_.find(tm->second.tremulantId);
  if (ti == tremIndexOf_.end()) return at;
  at.tremIndex = ti->second;
  // The pipe's recorded waveform, where its file was read (#805).
  if (tm->second.waveformId != 0 && !tremWaveSlotOf_.empty()) {
    const auto ws = tremWaveSlotOf_.find(tm->second.waveformId);
    if (ws != tremWaveSlotOf_.end()) at.tremIndex = static_cast<int>(tremOrder_.size()) + ws->second;
  }
  at.tremAmpDepthDb = tm->second.ampDepthDb;
  at.tremPitchDepthPct = tm->second.pitchDepthPct;
  return at;
}

// Every pipe's place, found once (#1676): a chord of a full registration
// starts two thousand pipes in one block, and each of these lookups waited on
// memory no cache held. Whatever rebuilds one of the tables clears the list,
// and a start looks in the tables themselves until it is made again.
// The strikes counted in the table are kept as it goes.
void MasterpieceProcessor::clearPipeStarts() {
  for (const PipeStart& at : pipeStarts_)
    if (const uint32_t n = at.struck.n.load(std::memory_order_relaxed); n > 0) struckBefore_[at.pipeId] += n;
  pipeStarts_.clear();
}

std::unordered_map<Id, uint32_t> MasterpieceProcessor::struckPipes() const {
  auto struck = struckBefore_;
  for (const PipeStart& at : pipeStarts_)
    if (const uint32_t n = at.struck.n.load(std::memory_order_relaxed); n > 0) struck[at.pipeId] += n;
  return struck;
}

void MasterpieceProcessor::readPlayedPipes() {
  played_.clear();
  struckBefore_.clear();
  playedSaved_ = 0;
  const auto f = organFile(loadedOdf_, "played", ".mpplayed");
  if (!f.existsAsFile()) return;
  std::istringstream is(f.loadFileAsString().toStdString());
  if (!played_.read(is)) juce::Logger::writeToLog("load: the record of played pipes could not be read: " + f.getFullPathName());
}

void MasterpieceProcessor::savePlayedPipes(bool now) {
  if (!countPlayed_.load() || savesHeld() || loadedOdf_ == juce::File() || (organLoading() && !now)) return;
  const double ms = juce::Time::getMillisecondCounterHiRes();
  if (!now && playedSavedMs_ > 0.0 && ms - playedSavedMs_ < 60000.0) return;
  playedSavedMs_ = ms;
  const auto struck = struckPipes();
  uint32_t strikes = 0;
  for (const auto& [id, n] : struck) {
    (void)id;
    strikes += n;
  }
  if (strikes == playedSaved_) return;
  // From the record as it was at the load, so a session counts once however
  // often it is saved.
  PlayedPipes record = played_;
  record.endSession(struck);
  std::ostringstream os;
  record.write(os);
  const auto f = organFileForSaving("played", ".mpplayed");
  if (f.getFullPathName().isEmpty()) return;
  f.getParentDirectory().createDirectory();
  if (f.replaceWithText(juce::String(os.str()), false, false, "\n")) playedSaved_ = strikes;
}

void MasterpieceProcessor::forgetPlayedPipes() {
  for (const auto& f : mp::dataFolder().getChildFile("played").findChildFiles(juce::File::findFiles, false, "*.mpplayed"))
    f.deleteFile();
  played_.clear();
  // This session's strikes so far count as saved: from here on it is new.
  struckBefore_.clear();
  for (PipeStart& at : pipeStarts_) at.struck.n.store(0, std::memory_order_relaxed);
  playedSaved_ = 0;
}

void MasterpieceProcessor::buildPipeStarts() {
  clearPipeStarts();
  if (!featureOn("pipe-starts", true)) return;
  size_t pipes = 0;
  for (const auto& [rankId, rank] : model_.ranks) pipes += rank.pipes.size();
  pipeStarts_.reserve(pipes);
  for (auto& [rankId, rank] : model_.ranks)
    for (Pipe& pipe : rank.pipes) {
      pipe.startIndex = static_cast<int32_t>(pipeStarts_.size());
      pipeStarts_.push_back(findPipeStart(pipe));
      pipeStarts_.back().pipeId = pipe.pipeId;
    }
}

// One pipe, every layer of it, under `noteId`. Shared by the key path, which
// reaches pipes through the stops, and the pallet path, which reaches them
// through the organ's own switch wiring: a pipe sounds the same whichever way
// it was asked for.
bool MasterpieceProcessor::startPipeLayers(const Pipe& pipe, Id rankId,
                                           int midiNote, int velocity,
                                           uint64_t noteId, bool once) {
  bool anyStarted = false;
  // A rank sent to a speaker group with no outputs stays silent.
  const int mixBus = mixBusForPipe(rankId, midiNote);
  if (mixBus < 0) return false;
  PipeStart found;
  const PipeStart& at = pipeStartOf(pipe, found);
  for (const auto& layer : pipe.layers) {
    const int attackIndex = attackFor(pipe, layer, velocity);
    if (attackIndex < 0) continue; // this layer stays silent, by design
    VoiceStart vs;
    describeStart(vs, pipe, layer, rankId, attackIndex, velocity, at, busForStart(pipe, rankId, at.busIndex), mixBus,
                  drawSeeds(seedsWanted(pipe, at)), once);
    if (voices_.startVoice(vs, noteId) >= 0) anyStarted = true;
  }
  if (anyStarted && !once && static_cast<size_t>(pipe.startIndex) < pipeStarts_.size()) {
    auto& n = pipeStarts_[static_cast<size_t>(pipe.startIndex)].struck.n;
    n.store(n.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed);  // counted on this thread alone
  }
  return anyStarted;
}

const MasterpieceProcessor::PipeStart& MasterpieceProcessor::pipeStartOf(const Pipe& pipe, PipeStart& found) const {
  if (static_cast<size_t>(pipe.startIndex) < pipeStarts_.size())
    return pipeStarts_[static_cast<size_t>(pipe.startIndex)];
  return found = findPipeStart(pipe);
}

// The recording a layer speaks with for this strike, -1 for none.
int MasterpieceProcessor::attackFor(const Pipe& pipe, const PipeLayer& layer, int velocity) const {
  NoteStrike strike;
  strike.velocity = velocity;
  strike.timeSinceCloseMs = voices_.msSincePipeClosed(pipe.pipeId);
  strike.ctsValue = selectionValue(layer.attackSelectControlId);
  return selectAttack(layer, strike);
}

// A rank with an EQ plays into its group's bus, which adds into this one. A
// pipe with an EQ of its own plays into its own group (#1453): one check
// while no pipe has one. Audio thread: a group is made here.
int MasterpieceProcessor::busForStart(const Pipe& pipe, Id rankId, int busIndex) {
  int pipeEq = -1;
  if (!pipeEqSlot_.empty()) {
    const auto slot = pipeEqSlot_.find(pipe.pipeId);
    if (slot != pipeEqSlot_.end()) pipeEq = slot->second;
  }
  if (!rankEq_.wanted() && pipeEq < 0) return busIndex;
  const auto eq = rankEqIndex_.find(rankId);
  return rankEq_.busFor(eq != rankEqIndex_.end() ? eq->second : -1, busIndex, pipeEq,
                        onCSide(pipe.midiNote) ? -1 : 1);
}

// The random walks a voice of this pipe starts, each seeded by a count of its
// own: drift, the air it draws, its share of the tremulant.
uint8_t MasterpieceProcessor::seedsWanted(const Pipe& pipe, const PipeStart& at) const {
  uint8_t wanted = 0;
  if (pipeDriftCents_.load(std::memory_order_relaxed) > 0.0f) wanted |= StartSeeds::kDrift;
  if (at.windIndex >= 0 && pipe.windFlowRandom.active()) wanted |= StartSeeds::kAir;
  if (at.tremIndex >= 0 && pipe.tremDepthRandom.active()) wanted |= StartSeeds::kTrem;
  return wanted;
}

MasterpieceProcessor::StartSeeds MasterpieceProcessor::drawSeeds(uint8_t wanted) {
  StartSeeds s;
  if ((wanted & StartSeeds::kDrift) != 0) s.drift = ++driftSeedCount_;
  if ((wanted & StartSeeds::kAir) != 0) s.air = ++windSeedCount_;
  if ((wanted & StartSeeds::kTrem) != 0) s.trem = ++tremSeedCount_;
  return s;
}

// What a voice of one layer starts with. It only reads, so the render threads
// make a chord's between them (startPipes).
void MasterpieceProcessor::describeStart(VoiceStart& vs, const Pipe& pipe, const PipeLayer& layer, Id rankId,
                                         int attackIndex, int velocity, const PipeStart& at, int busIndex, int mixBus,
                                         const StartSeeds& seeds, bool once) const {
  vs = VoiceStart{};
  vs.pipe = &pipe;
  vs.layer = &layer;
  vs.attackIndex = attackIndex;
  vs.attackId = layer.attacks[static_cast<size_t>(attackIndex)].id;
  vs.velocity = velocity;
  // Pitch comes from the solver, against the pitch the FILE holds —
  // not against the organ's reference A. See playbackRatioFor().
  vs.ratio = playbackRatioFor(
      pipe, layer.attacks[static_cast<size_t>(attackIndex)].sample,
      layer);
  // The layer's level is the organ's control, followed while the pipe
  // sounds (#765); a level that names no control stays at full.
  vs.gain = juce::Decibels::decibelsToGain(static_cast<float>(layer.gainDb), -100.0f);
  vs.levelIndex = layerLevelIndexOf(layer);
  // Its pitch control, the same way (#828).
  followPitchControl(pipe, layer, vs);
  // Its harmonics knob (#1626).
  followHarmonicControl(layer, vs);

  // How hard the key was struck. The organ states the attenuation at the
  // softest touch; full velocity is unattenuated. Inverted, the sense
  // swaps. Applied here and not per sample: a pipe keeps the level it
  // began with until the next strike, which is what an organ does.
  //
  // The MAGNITUDE is the attenuation: every set stores one constant for
  // its whole pipework, and while some write it +5 dB others write -5 or
  // -6 (Alessandria +5, Giubiasco -6, Cracow -10). Read as a signed gain
  // the negative sets would get LOUDER when played softly, which no
  // tracker organ does; the field's own name is MaxAttenuation.
  if (layer.velSensMaxAttenDb != 0.0) {
    const double v01 = juce::jlimit(0.0, 1.0, static_cast<double>(velocity) / 127.0);
    const double attn = layer.invertVelocitySens ? v01 : 1.0 - v01;
    vs.gain *= juce::Decibels::decibelsToGain(
        static_cast<float>(-std::fabs(layer.velSensMaxAttenDb) * attn), -100.0f);
  }

  // The player's own voicing, on top of what the organ declares.
  // Gain and tuning are a multiply and a ratio at note-on and cost
  // nothing per sample, so they apply even with the DSP switch off. The
  // EQ, the pan and the width of a rank and a division are applied to
  // its group's bus (RankEq.h), not here; a single pipe's bass and
  // treble shelves are its voice's own filters (#1188), filtered only
  // on a pipe that has them, and heard from its next note.
  //
  // The empty() guard is the point of the whole lookup: an organ
  // nobody has voiced must not pay two hash lookups for every pipe of
  // every chord. The Voicing box (Organ settings, Loading) turns it off,
  // to hear the set as recorded against the voicing (#399).
  if (graph_.engineSwitch.enableVoicing && !voicing_.live().empty()) {
    const PipeVoicing own = voicing_.live().pipe(pipe.pipeId);
    PipeVoicing pv = voicing_.live().rank(rankId);
    pv.add(own);
    // The level apart from the gain, so a change to it reaches the pipe
    // while it sounds (voicingChanged).
    if (pv.gainDb != 0.0f)
      vs.voicingGain = juce::Decibels::decibelsToGain(pv.gainDb, -100.0f);
    if (pv.tuningCents != 0.0f)
      vs.ratio *= centsRatio(pv.tuningCents);
    vs.releaseTailMs = pv.releaseMs;
    // The pipe's own shelves only: the rank's are on its group's bus.
    if (!graph_.engineSwitch.simpleWavOnly) {
      vs.pipeBassDb = juce::jlimit(-RankEq::kMaxDb, RankEq::kMaxDb, own.bassDb);
      vs.pipeBrightDb = juce::jlimit(-RankEq::kMaxDb, RankEq::kMaxDb, own.brightnessDb);
    }
  }

  // A layer may declare its own loop, overriding the audio file's.
  vs.loopStartOverride = layer.loopStartFrames;
  vs.loopEndOverride = layer.loopEndFrames;
  // Unevenness: each pipe a little off true, and the wind's slow sway.
  // Neither is looked at while it is off.
  if (const float d = pipeDetuneCents_.load(std::memory_order_relaxed); d > 0.0f)
    vs.ratio *= centsRatio(d * pipeDetuneOffset(pipe.pipeId));
  if (windSwayCents_.load(std::memory_order_relaxed) > 0.0f && swayChannels_ > 0) {
    const auto s = rankSwayIndex_.find(rankId);
    vs.swayIndex = s != rankSwayIndex_.end() ? s->second : swayChannels_ - 1;
  }
  if (seeds.drift != 0) {
    vs.driftCents = pipeDriftCents_.load(std::memory_order_relaxed);
    vs.driftSeed = (static_cast<uint64_t>(pipe.pipeId) << 24) ^ seeds.drift;
  }
  vs.busIndex = busIndex;
  vs.mixBus = mixBus;
  vs.rankIndex = liveRankIndexOf(rankId);
  // The attack's emphasis, for a pipe's own speech only: a noise and a
  // release start as they were recorded.
  if (const float db = attackDb(); db != 0.0f && !once) {
    vs.attackBoost = juce::Decibels::decibelsToGain(db) - 1.0f;
    vs.attackFrames = static_cast<int>(attackMs() * 0.001 * voiceRate());
  }
  {
    vs.windIndex = at.windIndex;
    // What this pipe costs its chest. An organ that declares nothing
    // still has to sag under a tutti, or the model is decorative.
    vs.windFlowKgPerSec =
        pipe.windMassFlowKgPerSec > 0.0
            ? static_cast<float>(pipe.windMassFlowKgPerSec)
            : 0.0005f;
    // How much of the chest's movement this layer takes (#821), read as
    // the tremulant's trims are: decibels on the level's swing, then a
    // percentage of it from version 5, and a percentage of the pitch's.
    if (vs.windIndex >= 0) {
      vs.windAmpDepth = static_cast<float>(
          juce::jlimit(0.0, 4.0, std::pow(10.0, layer.windAmpDepthAdjustDb / 20.0) *
                                     layer.windAmpDepthAdjustPct / 100.0));
      vs.windPitchDepth = juce::jlimit(0.0, 4.0, layer.windPitchDepthAdjustPct / 100.0);
    }
    // The drift of that draw (#807), seeded per voice as the tremulant's.
    if (seeds.air != 0) {
      vs.windFlowRandom = pipe.windFlowRandom;
      vs.windRandomSeed = (static_cast<uint64_t>(pipe.pipeId) << 24) ^ seeds.air;
    }

    // Which tremulant reaches this pipe, and how far it moves it. The
    // organ states the depth per pipe, so a flute and a reed on the
    // same chest wobble by different amounts — and the LAYER trims that
    // depth again, which is how one stop on a chest can be left nearly
    // steady while its neighbour shakes.
    if (at.tremIndex >= 0) {
      vs.tremIndex = at.tremIndex;
      // The pipe's and the layer's adjustments to the waveform's own
      // depth, as a linear swing about unity (tremulantAmpSwing); and
      // percentages of the waveform's pitch swing, in semitones
      // (tremulantPitchSwingSemitones).
      vs.tremAmpDepth = static_cast<float>(
          tremulantAmpSwing(at.tremAmpDepthDb + layer.tremAmpDepthAdjustDb) *
          juce::jlimit(0.0, 4.0, layer.tremAmpDepthAdjustPct / 100.0));
      vs.tremPitchDepth =
          tremulantPitchSwingSemitones(at.tremPitchDepthPct) *
          juce::jlimit(0.0, 4.0, layer.tremPitchDepthAdjustPct / 100.0);
      // The drift of the pipe's share (#806), seeded per voice so two
      // notes of one pipe drift apart, and the same way on every run.
      if (seeds.trem != 0) {
        vs.tremDepthRandom = pipe.tremDepthRandom;
        vs.tremRandomSeed = (static_cast<uint64_t>(pipe.pipeId) << 24) ^ seeds.trem;
      }
    }
  }
  // LoopCrossfadeLengthInSrcSampleMs is stated against the SOURCE
  // sample rate: the engine converts it with the file's rate.
  vs.loopCrossfadeMs = layer.loopCrossfadeMs;
  vs.startOffset = voiceOffset(eventOffset_);
  // Two keys reaching this pipe, through a coupler and directly, sound it
  // once (#521). An action noise sounds for every key that moves.
  vs.joinSpeaking = !once;
  vs.oneShot = once;
}

// The pipes one instant of the network moves. One by one where a pipe may be
// left as it is, or waits for its sample; else a chord's worth at a time.
void MasterpieceProcessor::NetworkSink::pipesMoved(const NetworkPipe* pipes, const int32_t* which, size_t count,
                                                   bool on, double time) {
  auto& p = *owner;
  if (!p.palletsLive_.load(std::memory_order_acquire)) return;
  const bool asPlayed = p.keyMoves_ || p.keysPending_ || !p.stopsLeaveHeldNotes() || p.eventKeys_.empty();
  if (!p.chordsTogether_ || !asPlayed || !p.heldOrphans_.empty() || !p.voices_.chordsTogether()) {
    NetworkListener::pipesMoved(pipes, which, count, on, time);
    return;
  }
  for (size_t from = 0; from < count; from += kChordPipes) {
    Chord chord{&p, pipes, which + from, std::min(count - from, kChordPipes)};
    if (on) p.startPipes(chord);
    else p.stopPipes(chord);
  }
}

// Written once here, so its first chord meets no page fault.
void MasterpieceProcessor::makeChordRoom() {
  chordsTogether_ = featureOn("chords-together", true);
  chordCounts_.assign(kChordPipes, 0);
  chordVoices_.assign(kChordPipes / kPartPipes * kPartVoices, ChordVoice{});
  chordSlots_.assign(kChordPipes / kPartPipes * kPartVoices, 0);
}

// Each of the chord's parts on whichever render thread is free. A thread more
// for every so many pipes, of those that are up: a few pipes are done sooner
// than a thread wakes.
void MasterpieceProcessor::shareChord(Chord& chord, void (*part)(void*, int), int before) {
  constexpr size_t kPipesAThread = 24;
  if (chord.count >= 4 * kPipesAThread) wakeForBlockStarts();
  const bool up = startsWokenAt_ == blockSerial_ || isNonRealtime();
  voices_.runTasks(before + static_cast<int>((chord.count + kPartPipes - 1) / kPartPipes), part, &chord,
                   up ? static_cast<int>(chord.count / kPipesAThread) : 0);
}

// What each pipe of a part reads, asked for together, so no pipe waits alone
// for memory: its name, the pipe, its place and its first layer, that layer's
// recordings, where the first of them stands and the recording itself.
void MasterpieceProcessor::fetchPart(const Chord& chord, size_t first, size_t last) const {
  for (size_t k = first; k < last; ++k) prefetchLines(&chord.pipe(k), sizeof(NetworkPipe));
  for (size_t k = first; k < last; ++k) prefetchLines(chord.pipe(k).pipe, sizeof(Pipe));
  for (size_t k = first; k < last; ++k) {
    const Pipe& pipe = *chord.pipe(k).pipe;
    if (static_cast<size_t>(pipe.startIndex) < pipeStarts_.size())
      prefetchLines(&pipeStarts_[static_cast<size_t>(pipe.startIndex)], sizeof(PipeStart));
    if (!pipe.layers.empty()) prefetchLines(pipe.layers.data(), sizeof(PipeLayer));
    voices_.prefetchStart(pipe.pipeId);
    eventSounding_.prefetch(networkNoteId(chord.pipe(k).rank, pipe.pipeId));
  }
  for (size_t k = first; k < last; ++k) {
    const Pipe& pipe = *chord.pipe(k).pipe;
    if (!pipe.layers.empty() && !pipe.layers.front().attacks.empty())
      prefetchLines(pipe.layers.front().attacks.data(), sizeof(AttackSample));
  }
  std::array<Id, kPartPipes> samples;
  size_t count = 0;
  for (size_t k = first; k < last; ++k) {
    const Pipe& pipe = *chord.pipe(k).pipe;
    if (pipe.layers.empty() || pipe.layers.front().attacks.empty()) continue;
    samples[count] = pipe.layers.front().attacks.front().sample.sampleId;
    samples_.prefetchPlace(samples[count++]);
  }
  for (size_t i = 0; i < count; ++i) samples_.prefetchSample(samples[i]);
}

// A chord's pipes started (VoiceEngine::chordsTogether): which voices they
// are, then the audio thread gives each its slot in the pipes' order, then
// the voices are written, while one thread chains the pipes held and another
// notes which sound.
void MasterpieceProcessor::startPipes(Chord& chord) {
  shareChord(chord, [](void* ctx, int part) {
    const Chord& c = *static_cast<const Chord*>(ctx);
    auto& p = *c.owner;
    const size_t first = static_cast<size_t>(part) * kPartPipes, last = std::min(first + kPartPipes, c.count);
    p.fetchPart(c, first, last);
    ChordVoice* v = p.chordVoices_.data() + static_cast<size_t>(part) * kPartVoices;
    ChordVoice* const end = v + kPartVoices;
    for (size_t k = first; k < last; ++k) {
      const Pipe& pipe = *c.pipe(k).pipe;
      const Id rankId = c.pipe(k).rank;
      uint8_t& voices = p.chordCounts_[k];
      voices = 0;
      const int mixBus = p.mixBusForPipe(rankId, pipe.midiNote);
      if (mixBus < 0) continue;
      PipeStart found;
      const PipeStart& at = p.pipeStartOf(pipe, found);
      const uint8_t seeds = p.seedsWanted(pipe, at);
      ChordVoice* const own = v;
      for (const PipeLayer& layer : pipe.layers) {
        const int attack = p.attackFor(pipe, layer, p.palletVelocity_);
        if (attack < 0) continue;
        const SampleBuffer* const sample = v < end ? p.voices_.chordSample(pipe.pipeId, layer, attack) : nullptr;
        if (sample == nullptr) {
          voices = kAlone;
          break;
        }
        *v++ = ChordVoice{&pipe, &layer, sample, {}, rankId, attack, at.busIndex, mixBus, -1, seeds};
      }
      if (voices == kAlone) {
        v = own;
        continue;
      }
      voices = static_cast<uint8_t>(v - own);
    }
  });

  bool full = false, left = false;
  chord.eachVoices([&](size_t k, ChordVoice* v, int voices) {
    const NetworkPipe& who = chord.pipe(k);
    const uint64_t noteId = networkNoteId(who.rank, who.id);
    if (voices < 0) left = true;
    for (; voices > 0; --voices, ++v) {
      v->seeds = drawSeeds(v->wanted);
      v->bus = busForStart(*v->pipe, v->rank, v->bus);
      if (full) continue;
      v->slot = voices_.takeStart(who.id, *v->layer, noteId, v->bus, v->mixBus);
      full = v->slot == VoiceEngine::kReadsVoices;
      left = left || v->slot < 0;
    }
  });

  constexpr int kLists = 2;
  shareChord(
      chord,
      [](void* ctx, int task) {
        const Chord& c = *static_cast<const Chord*>(ctx);
        auto& p = *c.owner;
        if (task == 0) {
          c.eachVoices([&](size_t k, const ChordVoice* v, int voices) {
            for (; voices > 0; --voices, ++v)
              if (v->slot >= 0) p.voices_.chainStart(c.pipe(k).id, v->slot);
          });
          return;
        }
        if (task == 1) {
          for (size_t k = 0; k < c.count; ++k) p.eventSounding_.insert(networkNoteId(c.pipe(k).rank, c.pipe(k).id));
          return;
        }
        c.eachVoices(static_cast<size_t>(task - kLists), [&](size_t, const ChordVoice* v, int voices) {
          for (; voices > 0; --voices, ++v)
            if (v->slot >= 0) {
              p.describeChordVoice(*v, p.voices_.chordStart(v->slot));
              p.voices_.writeChordStart(v->slot, *v->sample, networkNoteId(v->rank, v->pipe->pipeId));
            }
        });
      },
      kLists);

  // Those the pool had no slot for without a look at its voices, a pipe two
  // ranks sound, and the pipes with something of their own to see to.
  if (!left) return;
  chord.eachVoices([&](size_t k, const ChordVoice* v, int voices) {
    const NetworkPipe& who = chord.pipe(k);
    const uint64_t noteId = networkNoteId(who.rank, who.id);
    if (voices < 0) startPipeLayers(*who.pipe, who.rank, who.pipe->midiNote, palletVelocity_, noteId);
    for (; voices > 0; --voices, ++v)
      if (v->slot < 0) {
        VoiceStart vs;
        describeChordVoice(*v, vs);
        voices_.startVoice(vs, noteId);
      }
  });
}

void MasterpieceProcessor::describeChordVoice(const ChordVoice& v, VoiceStart& vs) const {
  PipeStart found;
  describeStart(vs, *v.pipe, *v.layer, v.rank, v.attack, palletVelocity_, pipeStartOf(*v.pipe, found), v.bus, v.mixBus,
                v.seeds, false);
}

// A chord's pipes let go: each voice into its release, then the lists follow
// in the pipes' order, each on a thread of its own.
void MasterpieceProcessor::stopPipes(Chord& chord) {
  shareChord(chord, [](void* ctx, int part) {
    const Chord& c = *static_cast<const Chord*>(ctx);
    auto& p = *c.owner;
    const size_t first = static_cast<size_t>(part) * kPartPipes, last = std::min(first + kPartPipes, c.count);
    for (size_t k = first; k < last; ++k) prefetchLines(&c.pipe(k), sizeof(NetworkPipe));
    for (size_t k = first; k < last; ++k) p.eventSounding_.prefetch(networkNoteId(c.pipe(k).rank, c.pipe(k).id));
    for (int stage = 0; stage < 3; ++stage)
      for (size_t k = first; k < last; ++k) p.voices_.prefetchStop(c.pipe(k).id, stage);
    NoteRelease rel;
    rel.velocity = p.palletVelocity_;
    int32_t* slot = p.chordSlots_.data() + static_cast<size_t>(part) * kPartVoices;
    int32_t* const end = slot + kPartVoices;
    for (size_t k = first; k < last; ++k) {
      const NetworkPipe& who = c.pipe(k);
      const uint64_t noteId = networkNoteId(who.rank, who.id);
      const int n = p.eventSounding_.contains(noteId)
                        ? p.voices_.writeChordRelease(noteId, who.id, rel, slot, static_cast<int>(end - slot))
                        : 0;
      p.chordCounts_[k] = n < 0 ? kAlone : static_cast<uint8_t>(n);
      if (n > 0) slot += n;
    }
  });
  // Where no pipe has to go alone, each list is one thread's for the whole
  // chord.
  const auto last = chordCounts_.begin() + static_cast<ptrdiff_t>(chord.count);
  if (std::find(chordCounts_.begin(), last, kAlone) == last) {
    constexpr size_t kPipesAThread = 64;
    voices_.runTasks(
        VoiceEngine::kReleaseLists + 1,
        [](void* ctx, int list) {
          const Chord& c = *static_cast<const Chord*>(ctx);
          auto& p = *c.owner;
          if (list == VoiceEngine::kReleaseLists) {
            for (size_t k = 0; k < c.count; ++k) p.eventSounding_.erase(networkNoteId(c.pipe(k).rank, c.pipe(k).id));
            return;
          }
          const int32_t* slots = nullptr;
          for (size_t k = 0; k < c.count; ++k) {
            if (k % kPartPipes == 0) slots = p.chordSlots_.data() + k / kPartPipes * kPartVoices;
            p.voices_.takeRelease(c.pipe(k).id, slots, p.chordCounts_[k], list);
            slots += p.chordCounts_[k];
          }
        },
        &chord, startsWokenAt_ == blockSerial_ || isNonRealtime() ? static_cast<int>(chord.count / kPipesAThread) : 0);
    return;
  }
  const int32_t* slots = nullptr;
  for (size_t k = 0; k < chord.count; ++k) {
    if (k % kPartPipes == 0) slots = chordSlots_.data() + k / kPartPipes * kPartVoices;
    const NetworkPipe& who = chord.pipe(k);
    const uint64_t noteId = networkNoteId(who.rank, who.id);
    if (!eventSounding_.erase(noteId)) continue;
    if (chordCounts_[k] == kAlone) {
      NoteRelease rel;
      rel.velocity = palletVelocity_;
      voices_.noteOffPipe(noteId, who.id, rel);
      continue;
    }
    for (int list = 0; list < VoiceEngine::kReleaseLists; ++list) voices_.takeRelease(who.id, slots, chordCounts_[k], list);
    slots += chordCounts_[k];
  }
}

void MasterpieceProcessor::setKeyDown(Id keyboard, int note, bool down) {
  if (note < 0 || note > 127) return;
  auto& word = keysDown_[(static_cast<size_t>(keyboard) & 63u) * 2u + static_cast<size_t>(note >> 6)];
  const uint64_t bit = uint64_t{1} << (note & 63);
  if (down) {
    word.fetch_or(bit, std::memory_order_relaxed);
    keysStruck_[(static_cast<size_t>(keyboard) & 63u) * 2u + static_cast<size_t>(note >> 6)].fetch_or(
        bit, std::memory_order_relaxed);
  } else {
    word.fetch_and(~bit, std::memory_order_relaxed);
  }
}

bool MasterpieceProcessor::beingPlayed() const {
  const auto now = static_cast<int64_t>(juce::Time::getMillisecondCounterHiRes());
  for (const auto& word : keysDown_)
    if (word.load(std::memory_order_relaxed) != 0) {
      lastPlayedMs_.store(now, std::memory_order_relaxed);
      return true;
    }
  return now - lastPlayedMs_.load(std::memory_order_relaxed) < kPlayedForMs;
}

void MasterpieceProcessor::updateCoupledKeys() {
  nextCoupledKeysMs_ = blockTimeMs_ + 33.0;
  std::array<uint64_t, 64 * 2> lit{};
  for (const auto& [key, held] : soundingNotes_) {
    expandScratch_.clear();
    couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote, 1.0f, engagedSwitches_, keyFlow_,
                         expandScratch_, held.extreme);
    for (const ExpandedNote& reached : expandScratch_) {
      if (reached.couplerSwitch == 0) continue;
      const auto kb = std::find_if(keyboardOfDivision_.begin(), keyboardOfDivision_.end(),
                                   [&reached](const auto& d) { return d.first == reached.divisionId; });
      const int note = reached.midiNote + held.playedNote - held.midiNote;
      if (kb == keyboardOfDivision_.end() || note < 0 || note > 127) continue;
      lit[(static_cast<size_t>(kb->second) & 63u) * 2u + static_cast<size_t>(note >> 6)] |= uint64_t{1} << (note & 63);
    }
  }
  // In event mode the keys held are the network's, not soundingNotes_.
  if (eventMode())
    for (const auto& [key, k] : eventKeys_) {
      // The keys under the hand's own, whatever the transposer makes of them.
      const auto origin = eventKeyOrigin_.find(key);
      const int shift = origin == eventKeyOrigin_.end() ? 0 : origin->second.playedNote - k.second;
      // What a bass or a melody coupler carries, too: the lowest or the
      // highest key held on the manual.
      int extreme = 0;
      if (couplers_.hasExtremeActions()) {
        int lowest = k.second, highest = k.second;
        for (const auto& [other, o] : eventKeys_)
          if (o.first == k.first) {
            lowest = std::min(lowest, o.second);
            highest = std::max(highest, o.second);
          }
        extreme = CouplerMatrix::extremeOf(k.second, lowest, highest, bassTop_.load(std::memory_order_relaxed));
      }
      expandScratch_.clear();
      couplers_.expandInto(static_cast<int>(k.first), k.second, 1.0f, engagedSwitches_, keyFlow_, expandScratch_,
                           extreme);
      for (const ExpandedNote& reached : expandScratch_) {
        if (reached.couplerSwitch == 0) continue;
        const auto kb = std::find_if(keyboardOfDivision_.begin(), keyboardOfDivision_.end(),
                                     [&reached](const auto& d) { return d.first == reached.divisionId; });
        const int note = reached.midiNote + shift;
        if (kb == keyboardOfDivision_.end() || note < 0 || note > 127) continue;
        lit[(static_cast<size_t>(kb->second) & 63u) * 2u + static_cast<size_t>(note >> 6)] |= uint64_t{1} << (note & 63);
      }
    }
  for (size_t i = 0; i < lit.size(); ++i) keysCoupled_[i].store(lit[i], std::memory_order_relaxed);
}

void MasterpieceProcessor::startNoteOnKeyboard(Id keyboard, PressId noteKeyId,
                                               int midiNote, int velocity,
                                               int playedNote) {
  const CoupledScope coupled(*this);
  if (playedNote < 0) playedNote = midiNote;
  // A second Note On for a key the hand still holds: the key is already
  // down, so nothing changes, as GrandOrgue does (#565). A merge of two
  // controllers or a contact that bounces sends one; striking the pipes
  // again for it sounded like a new key press.
  const auto pressedBefore = soundingNotes_.find(noteKeyId);
  const auto downBefore = eventKeys_.find(noteKeyId);
  if (pressedBefore != soundingNotes_.end() || downBefore != eventKeys_.end()) {
    if (!onPedalAlone(noteKeyId)) return;
    // Struck again under the pedal: the hand holds it now. Where it plays
    // another note than it did, the transposer moved or another manual on its
    // channel, the note the pedal held lets go: this press is filed in its
    // place, and no release would find it.
    sustainedKeys_.erase(std::remove(sustainedKeys_.begin(), sustainedKeys_.end(), noteKeyId), sustainedKeys_.end());
    const bool same = downBefore != eventKeys_.end()
                          ? downBefore->second == std::make_pair(keyboard, midiNote)
                          : pressedBefore->second.keyboard == keyboard && pressedBefore->second.midiNote == midiNote;
    if (!same) stopNoteByKey(noteKeyId, 0);
  }
  // A manual that sends its keys on: before anything else, so a key played
  // with no stop drawn still reaches the module it drives.
  if ((midiOut_ != nullptr || outgoingProbe) && midiMap_.hasSends(MidiTargetKind::Keyboard, keyboard)) {
    if (const auto held = keySends_.find(noteKeyId); held != keySends_.end())
      sendKey(held->second.first, held->second.second, 0, false);
    sendKey(keyboard, midiNote, velocity, true);
    keySends_[noteKeyId] = {keyboard, midiNote};
  }
  // The key is a switch, too, when the organ says so. Engaging it lets the
  // wiring open whatever pallets it reaches -- which is how an organ with no
  // StopRank plays at all, and how every organ's key action sounds. This comes
  // before the no-stops check: key action speaks with nothing drawn.
  // Logged, the division inputs this key closes are noted from here on.
  // In event mode the network plays the key: its key actions, key switches,
  // division inputs and pallets, and the pipes they open come back through
  // the sink. Two presses of one key (two channels) are one key down.
  if (eventMode()) {
    const bool already = std::any_of(eventKeys_.begin(), eventKeys_.end(), [&](const auto& k) {
      return k.second.first == keyboard && k.second.second == midiNote;
    });
    eventKeys_[noteKeyId] = {keyboard, midiNote};
    eventKeyOrigin_[noteKeyId] =
        HeldNote{0, keyboard, midiNote, velocity, noteChannel_, noteDeviceId_, playedNote, 0, noteSent_};
    setKeyDown(keyboard, playedNote, true);
    if (!already) {
      palletVelocity_ = velocity;
      keyMoved(keyboard, midiNote, true);
      drainNetworkMoves();
    }
    return;
  }
  const bool traceKey = logMidi_.load(std::memory_order_acquire);
  if (traceKey) {
    tracedInputCount_ = 0;
    tracedPallets_ = 0;
    tracedInputSounded_ = false;
  }
  if (!keySwitchByKey_.empty()) {
    const auto ks = keySwitchByKey_.find(static_cast<int>(keyboard) * 256 + midiNote);
    if (ks != keySwitchByKey_.end()) {
      palletVelocity_ = velocity;
      heldKeySwitches_[noteKeyId] = ks->second;
      heldKeySwitchOrigin_[noteKeyId] = {noteChannel_, noteDeviceId_, noteSent_};
      setSwitchEngaged(ks->second, true);
    }
  }

  // A key that is already down is being struck again. Let go of it first.
  //
  // soundingNotes_ holds ONE note id per key, and the last line of this
  // function overwrites it. Without this the previous id is simply lost: its
  // voices are still running, nothing holds their handle any more, and no
  // note-off will ever reach them. A pipe has no decay, so each orphan sounds
  // until the organ is unloaded.
  //
  // It went unnoticed because it needs a repeated note to happen at all. One
  // note is perfect; a piece full of them silts up as it plays, which is what
  // a toccata sounds like when its rests are louder than its chords.
  //
  // A real key cannot be pressed twice without being released, so releasing
  // the old note is also what the instrument would do.
  const auto already = soundingNotes_.find(noteKeyId);
  if (already != soundingNotes_.end()) {
    releaseCoupledInputs(already->second.id);
    releaseDirectInputs(already->second.id);
    voices_.noteOff(already->second.id, NoteRelease{});
    setKeyDown(already->second.keyboard, already->second.playedNote, false);
    soundingNotes_.erase(already);
  }

  const uint64_t noteId = nextNoteId_++;

  // Neither the top nor the bottom yet: that is decided once the chord has
  // settled (settleExtremes), so a melody coupler takes the top note only.
  const int extreme = 0;
  // With no stop drawn a key still closes its division's inputs, for an organ
  // whose key-action noises hang on them (#967).
  const bool anyStarted =
      (!engagedStops_.empty() || !directInputs_.empty()) &&
      startVoicesForKey(keyboard, midiNote, velocity, noteId, engagedStops_, extreme, true);

  // Held whether or not anything sounds yet. A key pressed before its stop is
  // drawn speaks the moment the stop is drawn, as on a real organ; recorded
  // only when a pipe had started, such a key was unknown to the code that
  // follows stops for held notes, so drawing the stop did nothing (#120: "it
  // isn't always possible to change stops while holding a note").
  if (!soundingNotes_.set(noteKeyId, HeldNote{noteId, keyboard, midiNote, velocity, noteChannel_,
                                              noteDeviceId_, playedNote, extreme, noteSent_})) {
    // The table is full: the press cannot be filed for its release, so it
    // lets go at once.
    releaseCoupledInputs(noteId);
    releaseDirectInputs(noteId);
    voices_.noteOff(noteId, NoteRelease{});
    return;
  }
  setKeyDown(keyboard, playedNote, true);
  // The keys already held on this manual: one of them was the top or the
  // bottom of the chord until now.
  scheduleExtremes(keyboard);

  // The inputs the couplers reach move when the outermost scope ends, which
  // is here when the key came on its own: moved now, they are noted too.
  if (traceKey && coupledDepth_ == 1) flushCoupledInputs();
  // What the key closed is all noted by now: the inputs answer as the key
  // switch moves.
  const int traced = traceKey ? tracedInputCount_ : 0;
  const bool tracedSounded = traceKey && tracedInputSounded_;
  tracedInputCount_ = -1;

  if (engagedStops_.empty()) {
    if (traceKey)
      juce::Logger::writeToLog(
          "midi:     NOTHING PLAYS: no stop is drawn, so no pipe can sound");
    return;
  }

  if (traceKey) {
    // Which divisions, and what is drawn on them: "no pipe answered" is either
    // nothing drawn on THIS division or a division whose stops resolve to no
    // pipe at this note, and those are different faults. A keyboard the organ
    // plays through its division inputs reaches them by its key switch: those
    // are listed as inputs, and their pipes count as answering.
    juce::String divs;
    for (const auto& r : expandScratch_)
      divs << (divs.isEmpty() ? "" : ",") << juce::String(r.divisionId) << "@"
           << juce::String(r.midiNote);
    for (int i = 0; i < traced; ++i) {
      const auto& t = tracedInputs_[static_cast<size_t>(i)];
      divs << (divs.isEmpty() ? "" : ",") << juce::String(t.division) << "@" << juce::String(t.note)
           << " (input)";
    }
    if (tracedPallets_ > 0)
      divs << (divs.isEmpty() ? "" : ",") << juce::String(tracedPallets_) << " pallet(s)";
    if (divs.isEmpty()) divs = "none";
    juce::String drawnOn;
    for (Id sid : engagedStops_) {
      const auto it = model_.stops.find(sid);
      if (it != model_.stops.end())
        drawnOn << (drawnOn.isEmpty() ? "" : ",") << juce::String(it->second.divisionId);
    }
    juce::Logger::writeToLog(
        "midi:     keyboard=" + juce::String(static_cast<int>(keyboard)) +
        " note=" + juce::String(midiNote) + " -> division(s) " + divs +
        "; " + juce::String(static_cast<int>(engagedStops_.size())) +
        " stop(s) drawn on division(s) " + drawnOn + "; " +
        (anyStarted || tracedSounded ? "SOUNDING" : "NOTHING PLAYS: no pipe answered"));
  }
}

void MasterpieceProcessor::reflowHeldNotes() {
  const auto same = [](const ExpandedNote& a, const ExpandedNote& b) {
    return a.divisionId == b.divisionId && a.midiNote == b.midiNote;
  };
  const auto contains = [&same](const std::vector<ExpandedNote>& v, const ExpandedNote& n) {
    return std::any_of(v.begin(), v.end(), [&](const ExpandedNote& x) { return same(x, n); });
  };
  // A coupler moves only the stops the held notes already sound. A stop moved
  // in the same piston press is started or let go at the next block, along
  // the couplers drawn then; a stop pushed in just before the coupler still
  // sounds on the notes the coupler reached, so the coupler lets it go (#589).
  reflowStops_.clear();
  for (Id s : appliedStops_)
    if (engagedStops_.count(s) != 0) reflowStops_.insert(s);
  for (const auto& [key, held] : soundingNotes_) {
    (void)key;
    const float vel = static_cast<float>(held.velocity) / 127.0f;
    reflowBefore_.clear();
    couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote, vel, heldFlowBefore_,
                         keyFlow_, reflowBefore_, held.extreme);
    reflowAfter_.clear();
    couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote, vel, engagedSwitches_,
                         keyFlow_, reflowAfter_, held.extreme);
    // Newly reached: its pipes speak, under the key's own note id so the
    // note-off still to come releases them with the rest.
    for (const ExpandedNote& reached : reflowAfter_) {
      if (contains(reflowBefore_, reached)) continue;
      if (engageCoupledInput(reached, held.id, held.velocity)) continue;
      for (const auto& rp : resolvePipes(model_, reached.divisionId, reached.midiNote,
                                         reflowStops_, &engagedSwitches_)) {
        const auto rankIt = model_.ranks.find(rp.rankId);
        if (rankIt == model_.ranks.end()) continue;
        for (const auto& pipe : rankIt->second.pipes)
          if (pipe.pipeId == rp.pipeId) {
            startPipeLayers(pipe, rp.rankId, reached.midiNote, held.velocity, held.id);
            break;
          }
      }
    }
    // No longer reached: those pipes let go; the key is still down.
    for (const ExpandedNote& reached : reflowBefore_) {
      if (contains(reflowAfter_, reached)) continue;
      releaseCoupledInput(reached, held.id);
      for (const auto& rp : resolvePipes(model_, reached.divisionId, reached.midiNote,
                                         appliedStops_, &heldFlowBefore_))
        voices_.noteOffPipe(held.id, rp.pipeId, NoteRelease{});
    }
  }
}

// A stop moved while keys are down. On a real organ the slider admits wind to
// a rank that is already being asked for, so the pipe speaks at once and stops
// at once when it is pushed in -- without the key moving. Reported by a player:
// "if I'm playing a note and turn on a stop the pipe doesn't play until I play
// the note again. The note doesn't stop when I turn the stop off."
void MasterpieceProcessor::applyStopChangeToHeldNotes() {
  // Left alone when the player asks: a held note keeps the pipes it started
  // with until its key is let go.
  if ((soundingNotes_.empty() && divisionInputNotes_.empty()) || stopsLeaveHeldNotes()) {
    appliedStops_ = engagedStops_;
    return;
  }

  // What was drawn, and what was pushed in, since the last block.
  stopDiffScratch_.clear();
  for (Id s : engagedStops_)
    if (appliedStops_.count(s) == 0) stopDiffScratch_.push_back(s);
  if (!stopDiffScratch_.empty()) {
    stopSetScratch_.clear();
    stopSetScratch_.insert(stopDiffScratch_.begin(), stopDiffScratch_.end());
    // Started under the key's own note id, so the note-off still to come
    // releases these along with the rest of the note.
    for (const auto& [key, held] : soundingNotes_) {
      (void)key;
      startVoicesForKey(held.keyboard, held.midiNote, held.velocity, held.id,
                        stopSetScratch_, held.extreme);
    }
    // And the division notes held through their inputs.
    for (const auto& [switchId, noteId] : divisionInputNotes_) {
      const auto [division, note] = divisionInputBySwitch_.at(switchId);
      divisionInputScratch_.clear();
      resolvePipesInto(model_, division, note, stopSetScratch_, &engagedSwitches_, divisionInputScratch_);
      for (const auto& rp : divisionInputScratch_)
        if (rp.pipe != nullptr) startPipeLayers(*rp.pipe, rp.rankId, note, palletVelocity_, noteId);
    }
  }

  stopDiffScratch_.clear();
  for (Id s : appliedStops_)
    if (engagedStops_.count(s) == 0) stopDiffScratch_.push_back(s);
  if (!stopDiffScratch_.empty()) {
    stopSetScratch_.clear();
    stopSetScratch_.insert(stopDiffScratch_.begin(), stopDiffScratch_.end());
    for (const auto& [key, held] : soundingNotes_) {
      (void)key;
      expandScratch_.clear();
      couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote,
                           static_cast<float>(held.velocity) / 127.0f,
                           engagedSwitches_, keyFlow_, expandScratch_, held.extreme);
      for (const ExpandedNote& reached : expandScratch_) {
        const auto pipes = resolvePipes(model_, reached.divisionId,
                                        reached.midiNote, stopSetScratch_, &engagedSwitches_);
        // Only this rank's pipes let go; the rest of the note plays on, and
        // the key is still down.
        for (const auto& rp : pipes)
          voices_.noteOffPipe(held.id, rp.pipeId, NoteRelease{});
      }
    }
    for (const auto& [switchId, noteId] : divisionInputNotes_) {
      const auto [division, note] = divisionInputBySwitch_.at(switchId);
      divisionInputScratch_.clear();
      resolvePipesInto(model_, division, note, stopSetScratch_, &engagedSwitches_, divisionInputScratch_);
      for (const auto& rp : divisionInputScratch_) voices_.noteOffPipe(noteId, rp.pipeId, NoteRelease{});
    }
  }

  appliedStops_ = engagedStops_;
}

void MasterpieceProcessor::setStopEngaged(Id stopId, bool engaged, bool withoutCall) {
  const AudioLock audio(*this);
  if (engaged && lockedStops_.count(stopId) != 0) return;  // held in: holdOff
  // Its knob is out already and its call keeps it silent. Drawn once more, no
  // switch moved below, and the stop spoke without its call.
  if (engaged && !withoutCall && !stopEngaged(stopId) && stopOut(stopId)) return;
  if (!applyingPistons_) {
    const auto own = registrationStops_.find(stopId);
    player_.registrationMoved(own != registrationStops_.end() ? own->second
                                                              : PlayerCombinations::kEveryDivision);
  }
  if (engaged) engagedStops_.insert(stopId);
  else engagedStops_.erase(stopId);
  shownStale_ = shownStopsStale_ = true;
  stopsChanged_.store(true, std::memory_order_release);

  // Drawing a stop is a physical act on a real console, and sample sets record
  // it. Move the knob a player would move, not the internal node it feeds:
  // the node has no wire back, so engaging it directly leaves the knob out and
  // a general cancel with nothing to push.
  const auto it = model_.stops.find(stopId);
  if (it != model_.stops.end() && it->second.controllingSwitchId != 0)
    setSwitchEngaged(playerSwitchFor(it->second.controllingSwitchId), engaged);

  // And the drawn knob, when the wiring did not lead to one. Without this the
  // stop speaks and the console shows nothing moving, which reads as a stop
  // that failed to engage.
  const auto knob = stopKnob_.find(stopId);
  if (knob != stopKnob_.end()) setSwitchEngaged(knob->second, engaged);
}

bool MasterpieceProcessor::switchEngaged(Id switchId) const {
  return engagedSwitches_.count(switchId) != 0;
}

namespace {
// The switches in `moved` as `from` has them, into `to`.
void copyMoved(const std::vector<Id>& moved, const std::unordered_set<Id>& from, std::unordered_set<Id>& to) {
  for (const Id id : moved)
    if (from.count(id) != 0) to.insert(id);
    else to.erase(id);
}
}  // namespace

void MasterpieceProcessor::publishShown() {
  // A load changes what is drawn from its own thread: a copy made meanwhile
  // read the sets as they were rebuilt.
  if (engineSuspended_.load() || !shownStale_) return;
  const std::unique_lock<std::mutex> lock(shownMutex_, std::try_to_lock);
  if (!lock.owns_lock()) return;  // the window is reading: the next block tries again
  copyShown();
}

void MasterpieceProcessor::copyShown() {
  if (shownStopsStale_) shownStops_ = engagedStops_;
  if (shownAllSwitches_) shownSwitches_ = engagedSwitches_;
  else copyMoved(shownMoved_, engagedSwitches_, shownSwitches_);
  assert(shownSwitches_ == engagedSwitches_ && shownStops_ == engagedStops_);
  shownMoved_.clear();
  shownStale_ = shownStopsStale_ = shownAllSwitches_ = false;
}

void MasterpieceProcessor::followEngaged() {
  shownStale_ = true;
  engagedMoved_.clear();
  engagedMoved_.reserve(kMovesKept);
  shownMoved_.reserve(kMovesKept);
  const auto& now = net().engagedSwitches();
  if (!net().takeMoved(engagedMoved_)) {
    engagedSwitches_ = now;
    shownAllSwitches_ = true;
    return;
  }
  copyMoved(engagedMoved_, now, engagedSwitches_);
  assert(engagedSwitches_ == now);
  if (shownMoved_.capacity() - shownMoved_.size() >= engagedMoved_.size())
    shownMoved_.insert(shownMoved_.end(), engagedMoved_.begin(), engagedMoved_.end());
  else
    shownAllSwitches_ = true;
}

// ------------------------------------------------------ load estimates

void MasterpieceProcessor::buildPipeIndex() {
  // The pipes by id, for the sparse loading: a pipe that plays a neighbour's
  // samples has to find that neighbour, both when the samples' pitch is
  // resolved and when the pipe sounds.
  pipeById_.clear();
  pipeById_.reserve(model_.ranks.size() * 8);
  rankOfPipe_.clear();
  rankOfPipe_.reserve(model_.ranks.size() * 8);
  for (const auto& [rankId, rank] : model_.ranks) {
    for (const auto& pipe : rank.pipes) {
      pipeById_[pipe.pipeId] = &pipe;
      rankOfPipe_[pipe.pipeId] = rankId;
    }
  }
}

void MasterpieceProcessor::applySparseLoadingToModel() {
  // The ranks left alone: the sampled tremulant ranks. A rank recorded with a
  // tremulant running is played against the switch that runs it, and its pipes
  // are the ones the tremulant reaches, so they keep their own samples.
  std::unordered_set<Id> protectedRanks;
  for (const auto& [stopId, stop] : model_.stops) {
    (void)stopId;
    for (const StopRankEntry& e : stop.ranks)
      if (e.alternateRankId != 0) protectedRanks.insert(e.alternateRankId);
  }
  // Whether a sample can be read: on disk, in the organ's archive, or already
  // held. Asked once per sample: a set asks about thousands of them.
  std::unordered_map<Id, bool> presence;
  const auto present = [&](Id id) {
    const auto it = presence.find(id);
    if (it != presence.end()) return it->second;
    const bool yes = samples_.samplePresent(id, model_, organRootDir_);
    presence.emplace(id, yes);
    return yes;
  };
  const auto plan = mp::planSparseLoading(model_, sparseEvery_, protectedRanks, present);
  const int borrowed = mp::applySparsePlan(model_, plan);
  if (borrowed > 0)
    juce::Logger::writeToLog(
        "load: notes loaded: every " + juce::String(sparseEvery_) + " - " +
        juce::String(borrowed) + " pipe(s) play a neighbour's samples, retuned to their own");
}

namespace {
// The folder an unpacked organ's archives are marked in, and where the organ's
// root sits inside it. Usually that is the root itself. A GrandOrgue
// definition kept in a Hauptwerk package's sample folder has its root there,
// two folders below the marker, and names its samples from that folder (#637).
struct PackagedRoot {
  std::string folder;       // holds the marker; empty for an organ not packaged
  std::string archivePath;  // the first archive, as the marker names it
  std::string prefix;       // the root inside the package, "a/b/"; empty at the top
};

PackagedRoot packagedRootOf(const std::string& organRoot) {
  PackagedRoot out;
  const juce::File root(juce::String::fromUTF8(organRoot.c_str()));
  juce::File dir = root;
  for (int up = 0; up < 3 && dir.isDirectory(); ++up) {
    const std::string marked = readArchiveMarker(dir.getFullPathName().toStdString());
    if (!marked.empty()) {
      out.folder = dir.getFullPathName().toStdString();
      out.archivePath = marked;
      if (dir != root)
        out.prefix = root.getRelativePathFrom(dir).replaceCharacter('\\', '/').toStdString() + "/";
      return out;
    }
    dir = dir.getParentDirectory();
  }
  return out;
}
} // namespace

std::vector<SampleLibrary::ShapeJob> MasterpieceProcessor::sampleShapeJobs() const {
  // A packaged organ's samples are in its archives; their saved index is
  // enough to know each file's size.
  std::unique_ptr<OrganArchive> archive;
  const PackagedRoot packaged = packagedRootOf(organRootDir_);
  if (!packaged.archivePath.empty()) {
    archive = std::make_unique<OrganArchive>();
    const std::string index = juce::File(juce::String::fromUTF8(packaged.folder.c_str()))
                                  .getChildFile("archive-index.txt")
                                  .getFullPathName()
                                  .toStdString();
    if (!archive->loadIndex(index)) archive.reset();
  }
  // A sparse load reads fewer samples than the model names: the pipes that
  // play a neighbour's samples do not read their own. The figure has to show
  // that, so the plan is worked out here as well as at the load.
  std::unique_ptr<mp::SparseSamples> wanted;
  if (sparseEvery_ > 1) {
    std::unordered_set<Id> protectedRanks;
    for (const auto& [stopId, stop] : model_.stops) {
      (void)stopId;
      for (const StopRankEntry& e : stop.ranks)
        if (e.alternateRankId != 0) protectedRanks.insert(e.alternateRankId);
    }
    std::unordered_map<Id, bool> presence;
    const auto present = [&](Id id) {
      const auto it = presence.find(id);
      if (it != presence.end()) return it->second;
      const bool yes = samples_.samplePresent(id, model_, organRootDir_);
      presence.emplace(id, yes);
      return yes;
    };
    const auto plan = mp::planSparseLoading(model_, sparseEvery_, protectedRanks, present);
    wanted = std::make_unique<mp::SparseSamples>(mp::sparseSampleIds(model_, plan));
  }
  return samples_.shapeJobs(model_, organRootDir_, archive.get(), wanted.get());
}

bool MasterpieceProcessor::stopDrawn(Id stopId) const {
  auto drawn = [this](Id sw) {
    const auto it = model_.switches.find(sw);
    return it != model_.switches.end() && it->second.dispInstanceId != 0 && it->second.clickable;
  };
  bool anyDrawn = false;
  for (const auto& [id, sw] : model_.switches) {
    (void)sw;
    if (drawn(id)) {
      anyDrawn = true;
      break;
    }
  }
  if (!anyDrawn) return true;
  if (stopKnob_.count(stopId) != 0) return true;
  const auto it = model_.stops.find(stopId);
  if (it == model_.stops.end() || it->second.controllingSwitchId == 0) return false;
  const Id knob = playerSwitchFor(it->second.controllingSwitchId);
  if (!drawn(knob)) return false;
  // A stop sounding from a coupler's or a tremulant's own knob is that
  // knob's noise -- Jak's CouplerEffect_1002 and TremulantEffect_1710 --
  // not a stop of its own.
  for (const auto& ka : model_.keyActions)
    if (ka.conditionSwitchId != 0 && playerSwitchFor(ka.conditionSwitchId) == knob) return false;
  for (const auto& [id, div] : model_.divisions) {
    (void)id;
    for (const auto& ka : div.keyActions)
      if (ka.conditionSwitchId != 0 && playerSwitchFor(ka.conditionSwitchId) == knob) return false;
  }
  for (const auto& [id, t] : model_.tremulants) {
    (void)id;
    if (t.controllingSwitchId != 0 && playerSwitchFor(t.controllingSwitchId) == knob) return false;
  }
  return true;
}

std::vector<Id> MasterpieceProcessor::samplesOfRanks(const std::vector<Id>& rankIds) const {
  std::vector<Id> out;
  for (Id rankId : rankIds) {
    const auto rit = model_.ranks.find(rankId);
    if (rit == model_.ranks.end()) continue;
    for (const auto& pipe : rit->second.pipes)
      for (const auto& layer : pipe.layers) {
        for (const auto& a : layer.attacks)
          if (a.sample.sampleId != 0) out.push_back(a.sample.sampleId);
        for (const auto& r : layer.releases)
          if (r.sample.sampleId != 0) out.push_back(r.sample.sampleId);
      }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

std::vector<Id> MasterpieceProcessor::samplesOfStop(Id stopId) const {
  std::vector<Id> out;
  const auto it = model_.stops.find(stopId);
  if (it == model_.stops.end()) return out;
  // All the load leaves out with it, the ranks behind its pallets among them
  // (#1061), or its memory read 0 MB, as Düren's pedal stops did (#1204).
  for (const Id rankId : it->second.everyRank()) {
    const auto rit = model_.ranks.find(rankId);
    if (rit == model_.ranks.end()) continue;
    for (const auto& pipe : rit->second.pipes)
      for (const auto& layer : pipe.layers) {
        for (const auto& a : layer.attacks)
          if (a.sample.sampleId != 0) out.push_back(a.sample.sampleId);
        for (const auto& r : layer.releases)
          if (r.sample.sampleId != 0) out.push_back(r.sample.sampleId);
      }
  }
  std::sort(out.begin(), out.end());
  out.erase(std::unique(out.begin(), out.end()), out.end());
  return out;
}

// ------------------------------------------------------------ tuning

namespace {
bool isHauptwerkTemperamentName(const std::string& path) {
  const std::string p = juce::String(path).toLowerCase().toStdString();
  const std::string tail = ".temperament_hauptwerk_xml";
  return p.size() >= tail.size() && p.compare(p.size() - tail.size(), tail.size(), tail) == 0;
}
}  // namespace

std::vector<std::string> MasterpieceProcessor::hauptwerkTemperamentsIn(const std::string& package,
                                                                       std::string& error) {
  std::vector<std::string> found;
  OrganArchive archive;
  if (!archive.open(package, error)) return found;
  for (const auto& e : archive.entries())
    if (isHauptwerkTemperamentName(e.path)) found.push_back(e.path);
  if (found.empty()) error = "the package holds no Hauptwerk temperament";
  return found;
}

bool MasterpieceProcessor::readHauptwerkTemperament(const std::string& where, std::string& text,
                                                    std::string& error) {
  // A file, or "<package>|<stored path>" for one inside a package.
  const auto bar = where.find('|');
  if (bar == std::string::npos) {
    const juce::File file(juce::String::fromUTF8(where.c_str()));
    if (!file.existsAsFile()) {
      error = "the temperament file is missing";
      return false;
    }
    text = file.loadFileAsString().toStdString();
    return true;
  }
  OrganArchive archive;
  if (!archive.open(where.substr(0, bar), error)) return false;
  const std::string wanted = OrganArchive::key(where.substr(bar + 1));
  for (size_t a = 0; a < archive.archives().size() && text.empty(); ++a)
    if (!archive.read(a, {wanted},
                      [&](const std::string&, std::vector<char>&& bytes) {
                        text.assign(bytes.begin(), bytes.end());
                        return false;
                      },
                      error))
      return false;
  if (text.empty() && error.empty()) error = "the package no longer holds that temperament";
  return !text.empty();
}

bool MasterpieceProcessor::setTemperament(const std::string& choice,
                                          std::string* error, bool remember) {
  // The file of a tuning is read first, and the audio thread waits for none
  // of it: a disk that has to wake up takes seconds.
  const Temperament* t = nullptr;
  std::string why;
  Temperament read;
  bool held = false;  // `read` is the tuning: kept in scalaTunings_
  if (choice.rfind("scala:", 0) == 0) {
    const juce::File file(juce::String(choice.substr(6)));
    if (!file.existsAsFile()) why = "the Scala file is missing";
    else held = parseScala(file.loadFileAsString().toStdString(), read, why);
  } else if (choice.rfind("hauptwerk:", 0) == 0) {
    std::string text;
    held = readHauptwerkTemperament(choice.substr(10), text, why) && parseHauptwerkTemperament(text, read, why);
  } else if (choice.rfind("cents:", 0) == 0) {
    std::array<double, 12> cents{};
    held = parseCents(choice.substr(6), read.name, cents);
    if (held) {
      // Measured from C, as every other: which note keeps its pitch is the
      // player's choice, not the list's.
      for (const double c : cents) read.centsOffset12.push_back(c - cents[0]);
    } else {
      why = "the list of cents cannot be read";
    }
  } else if (!choice.empty()) {
    t = findTemperament(choice);
    if (t == nullptr) why = "no temperament called " + choice;
  }
  if (!why.empty()) {
    if (error != nullptr) *error = why;
    juce::Logger::writeToLog("tuning: " + juce::String(why) + "; keeping the organ's own");
    return false;
  }
  const AudioLock audio(*this);
  if (held) {
    // Reuse a copy already held, so switching back and forth does not grow
    // the list for the life of the organ.
    for (const auto& had : scalaTunings_)
      if (had.name == read.name && had.centsOffset12 == read.centsOffset12) t = &had;
    if (t == nullptr) {
      scalaTunings_.push_back(std::move(read));
      t = &scalaTunings_.back();
    }
  }
  temperamentChoice_ = choice;
  playerTuning_.store(t, std::memory_order_release);
  if (remember) markSettingsDirty();
  return true;
}

std::string MasterpieceProcessor::temperamentKey(const std::string& choice) {
  return choice.rfind("cents:", 0) == 0 ? choice.substr(0, choice.find('|')) : choice;
}

void MasterpieceProcessor::saveTemperament(const std::string& choice) {
  const std::string key = temperamentKey(choice);
  const auto same = std::find_if(savedTemperaments_.begin(), savedTemperaments_.end(),
                                 [&](const std::string& s) { return temperamentKey(s) == key; });
  if (same != savedTemperaments_.end()) *same = choice;
  else savedTemperaments_.push_back(choice);
  writeGlobalFile();
}

void MasterpieceProcessor::deleteTemperament(const std::string& choice) {
  const std::string key = temperamentKey(choice);
  savedTemperaments_.erase(std::remove_if(savedTemperaments_.begin(), savedTemperaments_.end(),
                                          [&](const std::string& s) { return temperamentKey(s) == key; }),
                           savedTemperaments_.end());
  writeGlobalFile();
}

void MasterpieceProcessor::setPitchFromA(bool on) {
  pitchFromA_.store(on, std::memory_order_relaxed);
  markSettingsDirty();
}

Temperament MasterpieceProcessor::soundingTemperament() const {
  Temperament t = activeTuning();
  const double moved = fixedNoteCents(t);
  for (double& c : t.centsOffset12) c += moved;
  return t;
}

const char* MasterpieceProcessor::logTypeName(LogType t) {
  switch (t) {
    case LogType::AudioBlocks: return "Audio blocks";
    case LogType::RenderThreads: return "Render threads";
    case LogType::Voices: return "Voices";
    case LogType::Compression: return "Compression";
    case LogType::DiskStreaming: return "Disk streaming";
    case LogType::Midi: return "MIDI";
    case LogType::Memory: return "Memory";
    case LogType::Count: break;
  }
  return "";
}

bool MasterpieceProcessor::logType(LogType t) const {
  if (t == LogType::Midi) return midiLogging();
  return (logTypes_.load(std::memory_order_relaxed) >> static_cast<int>(t)) & 1u;
}

void MasterpieceProcessor::setLogType(LogType t, bool on) {
  if (t == LogType::Count) return;
  if (t == LogType::Midi) {
    setMidiLogging(on);
    return;
  }
  const uint32_t bit = 1u << static_cast<int>(t);
  const uint32_t now = on ? (logTypes_.fetch_or(bit) | bit) : (logTypes_.fetch_and(~bit) & ~bit);
  juce::Logger::writeToLog(juce::String("log: ") + logTypeName(t) + (on ? " on" : " off"));
  if (now == 0) {
    logTypesTimer_.reset();
    return;
  }
  if (logTypesTimer_ != nullptr) return;
  struct Every : juce::Timer {
    explicit Every(MasterpieceProcessor& p) : proc(p) {}
    void timerCallback() override { proc.writeLogTypes(); }
    MasterpieceProcessor& proc;
  };
  logTypesTimer_ = std::make_unique<Every>(*this);
  logTypesTimer_->startTimer(1000);
}

juce::String MasterpieceProcessor::logTypeLine(LogType t) const {
  const double rate = getSampleRate();
  const int block = getBlockSize();
  switch (t) {
    case LogType::AudioBlocks:
      return juce::String(audioBlocks_.load(std::memory_order_relaxed)) + " blocks of " + juce::String(block) +
             " at " + juce::String(rate, 0) + " Hz, " + juce::String(lateBlocksTotal()) + " late, slowest " +
             juce::String(worstBlockPermille_.load(std::memory_order_relaxed) / 10.0, 1) + "% of its time";
    case LogType::RenderThreads:
      return juce::String(renderThreadCount()) + " render threads";
    case LogType::Voices:
      return juce::String(soundingVoices()) + " sounding, " + juce::String(highestVoices()) + " at most, pool " +
             juce::String(voicePoolSize());
    case LogType::Compression:
      return juce::String(samples_.codeSamples() ? "on" : "off") + ", storage " +
             juce::String(static_cast<int>(samples_.storage()));
    case LogType::DiskStreaming:
      return juce::String(samples_.streamReleases() ? "on" : "off") + ", " + juce::String(streamingVoices()) +
             " voices reading, " + juce::String(streamReads()) + " reads, " + juce::String(streamUnderruns()) +
             " underruns, rings " + juce::String(streamSeconds(), 2) + " s";
    case LogType::Midi:
      return juce::String(midiLogging() ? "every message logged" : "off");
    case LogType::Memory:
      return juce::String(static_cast<double>(samples_.residentBytes()) / (1024.0 * 1024.0), 1) +
             " MB of samples resident";
    case LogType::Count: break;
  }
  return {};
}

int MasterpieceProcessor::writeLogTypes() {
  int lines = 0;
  for (int i = 0; i < static_cast<int>(LogType::Count); ++i) {
    const auto t = static_cast<LogType>(i);
    if (t == LogType::Midi || !logType(t)) continue;
    juce::Logger::writeToLog(juce::String("log: ") + logTypeName(t) + ": " + logTypeLine(t));
    ++lines;
  }
  return lines;
}

void MasterpieceProcessor::setReleaseLogging(bool on) {
  if (on == releaseLogging()) return;
  voices_.setReleaseLogging(on);
  if (!on) {
    releaseLog_.reset();
    juce::Logger::writeToLog("release: logging off");
    return;
  }
  struct Drain : juce::Timer {
    explicit Drain(MasterpieceProcessor& p) : proc(p) {}
    void timerCallback() override {
      if (proc.organLoading()) return;  // the pipes named are the model's
      for (const auto& line : proc.takeReleaseLog()) juce::Logger::writeToLog(line);
    }
    MasterpieceProcessor& proc;
  };
  releaseLog_ = std::make_unique<Drain>(*this);
  releaseLog_->startTimer(250);
  juce::Logger::writeToLog("release: logging on. Every key release follows.");
}

std::string MasterpieceProcessor::cacheChoices() const {
  return std::to_string(static_cast<int>(samples_.storage())) + "/" +
         (samples_.loadMono() ? "m" : monoPedal_ ? "p" : "s") + (samples_.shortReleases() ? "r" : "") + "/" + (samples_.streamReleases() ? "t" : "n") + "/" +
         std::to_string(samples_.streamHeadPercent()) + "/" +
         std::to_string(samples_.streamHeadFrames()) + "/" + std::to_string(preloadHead_) + "/" +
         std::to_string(static_cast<int64_t>(samples_.loadSampleRate())) + "/" +
         std::to_string(static_cast<int>(samples_.cacheMode())) + "/" +
         std::to_string(static_cast<int>(samples_.releaseChoice())) + "/" +
         std::to_string(samples_.releaseMaxMs()) + "/" +
         std::to_string(sparseEvery_) +
         (!samples_.codeSamples() ? "" : "/z" + std::to_string(compressSetting(samples_.codeLevel(), samples_.codeLossy())));
}

std::set<Id> MasterpieceProcessor::pedalAndNoiseRanks(const OrganModel& model) {
  // The ranks each stop plays, by whether its division is the pedal. One
  // that a manual's stop plays as well, on a unit organ, stays stereo.
  std::set<Id> pedals, pedal, manuals;
  for (const auto& [id, d] : model.divisions) {
    bool is = pedal_coupling::namedPedal(d.name);
    for (const auto& [kid, kb] : model.keyboards)
      if (kb.primaryDivisionHint == id || std::find(d.keyboardIds.begin(), d.keyboardIds.end(), kid) != d.keyboardIds.end())
        is = is || kb.assignmentCode == 1 || pedal_coupling::namedPedal(kb.name);
    if (is) pedals.insert(id);
  }
  for (const auto& [stopId, stop] : model.stops) {
    (void)stopId;
    const auto ranks = stop.everyRank();
    (pedals.count(stop.divisionId) != 0 ? pedal : manuals).insert(ranks.begin(), ranks.end());
  }
  for (const auto& [rankId, rank] : model.ranks)
    if (rank.noiseEffect || rank.isNoise) pedal.insert(rankId);
  for (const Id id : manuals) pedal.erase(id);
  return pedal;
}

void MasterpieceProcessor::keepLoadingChoiceForSession() {
  if (loadedOdf_ == juce::File()) return;
  LoadingChoice c;
  c.organ = loadedOdf_;
  c.storage = samples_.storage();
  c.mono = samples_.loadMono();
  c.monoPedal = monoPedal_;
  c.shortReleases = samples_.shortReleases();
  c.code = samples_.codeSamples();
  c.level = samples_.codeLevel();
  c.lossy = samples_.codeLossy();
  c.stream = samples_.streamReleases();
  c.streamHead = samples_.streamHeadFrames();
  c.streamHeadPercent = samples_.streamHeadPercent();
  c.releaseBuffer = releaseBufferSeconds_;
  c.preload = preloadHead_;
  c.sparse = sparseEvery_;
  c.programCouplers = programCouplers_;
  c.bassCouplers = bassCouplers_;
  c.goTremulantPitch = goTremulantPitch_;
  c.goSwellFilter = goSwellFilter_;
  c.engine = graph_.engineSwitch;
  c.rate = samples_.loadSampleRate();
  c.releases = samples_.releaseChoice();
  c.releaseMs = samples_.releaseMaxMs();
  c.releaseCutoffDb = releaseCutoffDb_;
  sessionLoading_ = c;
}

int MasterpieceProcessor::lastControllerValue(const MidiSource& source) const {
  if (source.kind != MidiSourceKind::ControlChange || source.number < 0 || source.number >= 128) return -1;
  if (source.channel >= 1 && source.channel <= 16)
    return lastControllerOnChannel_[static_cast<size_t>((source.channel - 1) * 128 + source.number)].load(
               std::memory_order_relaxed) - 1;
  return lastController_[static_cast<size_t>(source.number)].load(std::memory_order_relaxed) - 1;
}

int MasterpieceProcessor::setPedalEnd(MidiTargetKind kind, Id targetId, bool open) {
  const MidiBinding* found = midiMap_.bindingFor(kind, targetId);
  if (found == nullptr) return -1;
  const int raw = lastControllerValue(found->source);
  if (raw < 0) return -1;
  MidiBinding b = *found;
  if (!movePedalEnd(b, open, raw)) return -1;
  const auto [closedAt, openAt] = pedalEnds(b);
  return setPedalRange(kind, targetId, closedAt, openAt) ? raw : -1;
}

bool MasterpieceProcessor::setPedalRange(MidiTargetKind kind, Id targetId, int closedAt, int openAt) {
  const MidiBinding* found = midiMap_.bindingFor(kind, targetId);
  if (found == nullptr) return false;
  MidiBinding b = *found;
  if (!setPedalEnds(b, closedAt, openAt)) return false;
  bool changed = false;
  editMidiMap([&](MidiMap& map) { changed = map.replace(b); });
  if (changed) saveMidiMap();
  return changed;
}

void MasterpieceProcessor::resetCounters() {
  highestVoices_.store(0, std::memory_order_relaxed);
  voicesInTime_.store(0, std::memory_order_relaxed);
  autoVoicesReset_.store(true, std::memory_order_relaxed);
  lateBlocks_.store(0, std::memory_order_relaxed);
  blockPermille_.reset();
}

void MasterpieceProcessor::setLiveStats(bool on) {
  liveStatsUsers_ = std::max(0, liveStatsUsers_ + (on ? 1 : -1));
  liveStats_.store(liveStatsUsers_ > 0, std::memory_order_relaxed);
  voices_.setTiming(liveStatsUsers_ > 0);
}

MasterpieceProcessor::LiveReading MasterpieceProcessor::liveReading() const {
  LiveReading r;
  for (size_t b = 0; b < r.blocks.size(); ++b) r.blocks[b] = loadHist_[b].load(std::memory_order_relaxed);
  if (!organLoading()) r.workerBusyNs = voices_.threadBusyNs();  // a load makes the threads anew
  r.phases.attack = phaseAttack_.load(std::memory_order_relaxed);
  r.phases.loop = phaseLoop_.load(std::memory_order_relaxed);
  r.phases.release = phaseRelease_.load(std::memory_order_relaxed);
  const double rate = getSampleRate();
  r.blockSeconds = rate > 0.0 ? getBlockSize() / rate : 0.0;
  return r;
}

MasterpieceProcessor::AudioLoad MasterpieceProcessor::takeAudioLoad() {
  AudioLoad load;
  load.blocks = audioBlocks_.load(std::memory_order_relaxed);
  load.late = lateBlocks_.load(std::memory_order_relaxed);
  load.worstPercent = worstBlockPermille_.exchange(0, std::memory_order_relaxed) / 10.0;
  return load;
}

std::vector<std::string> MasterpieceProcessor::takeReleaseLog() {
  std::vector<VoiceEngine::ReleaseEvent> events;
  const int64_t dropped = voices_.takeReleaseEvents(events);
  std::vector<std::string> lines;
  auto fileOf = [this](Id id) -> std::string {
    const auto it = model_.samples.find(id);
    return it != model_.samples.end() ? it->second.fileName : "sample " + std::to_string(id);
  };
  auto seconds = [](int64_t frames, double rate) {
    char b[32];
    std::snprintf(b, sizeof b, "%.2f s", rate > 0.0 ? static_cast<double>(frames) / rate : 0.0);
    return std::string(b);
  };
  for (const auto& e : events) {
    std::string l = "release: pipe " + std::to_string(e.pipeId) + ", held " +
                    std::to_string(e.heldMs) + " ms, velocity " + std::to_string(e.velocity) +
                    " | attack " + fileOf(e.attackSampleId) + " at " +
                    seconds(e.attackFrame, e.attackRate) +
                    (e.attackLooping ? " (in its loop)" : " (before its loop)") + " | ";
    if (e.releaseSampleId == 0) {
      l += e.releaseCount == 0 ? "the pipe has no releases"
                               : "none of its " + std::to_string(e.releaseCount) + " releases matched";
      l += e.chosen >= 0 ? " (release sample not loaded)" : "";
      l += ": the attack fades out";
    } else {
      char xf[32];
      std::snprintf(xf, sizeof xf, "%.1f ms", e.crossfadeMs);
      l += "release " + std::to_string(e.chosen + 1) + " of " + std::to_string(e.releaseCount) +
           ": " + fileOf(e.releaseSampleId) + ", " + seconds(e.releaseFrames, e.releaseRate) +
           " at " + std::to_string(static_cast<int>(e.releaseRate)) + " Hz, from " +
           seconds(e.startFrame, e.releaseRate);
      if (e.cueWanted) l += e.cueFound ? " (its release marker)" : " (marker asked for, none in the file)";
      if (e.aligned && e.releaseRate > 0.0) {
        char al[48];
        std::snprintf(al, sizeof al, ", in phase +%.2f ms", static_cast<double>(e.alignFrames) * 1000.0 / e.releaseRate);
        l += al;
      }
      l += " | crossfade " + std::string(xf);
      l += e.streamed ? " | streamed, " + seconds(e.residentFrames, e.releaseRate) + " resident"
                      : " | resident";
    }
    lines.push_back(std::move(l));
  }
  if (dropped > 0)
    lines.push_back("release: " + std::to_string(dropped) + " more not recorded (too many at once)");
  const int64_t underruns = voices_.streamUnderruns();
  if (underruns > loggedUnderruns_)
    lines.push_back("release: " + std::to_string(underruns - loggedUnderruns_) +
                    " stream underrun(s): a streamed tail was not read from disk in time");
  loggedUnderruns_ = underruns;
  return lines;
}

std::string MasterpieceProcessor::temperamentName() const {
  const Temperament& t = activeTuning();
  if (!t.name.empty()) return t.name;
  // The set names no temperament: its pipes sound as they were recorded,
  // which is the organ's original tuning, whatever it was (#1719).
  return "Original";
}

void MasterpieceProcessor::stepTemperament(int direction) {
  // The next one can be a file: setTemperament() reads it before it takes the
  // audio lock. Message thread, as everything that changes the choice.
  // The organ's own first, then the library, and round again: a thumb
  // piston cycling temperaments has no end to stop at.
  std::vector<std::string> order{""};
  for (const auto& t : temperamentLibrary()) order.push_back(t.name);
  order.insert(order.end(), savedTemperaments_.begin(), savedTemperaments_.end());
  int at = 0;
  for (size_t i = 0; i < order.size(); ++i)
    if (order[i] == temperamentChoice_) at = static_cast<int>(i);
  const int n = static_cast<int>(order.size());
  setTemperament(order[static_cast<size_t>(((at + direction) % n + n) % n)]);
}

void MasterpieceProcessor::setMasterPitchHz(double hz) {
  const AudioLock audio(*this);
  // Beyond a fourth either way the samples are being stretched further than
  // any organ's pitch has ever differed from another's.
  if (hz > 0.0) hz = juce::jlimit(nativePitchHz() * 0.75, nativePitchHz() * 1.34, hz);
  masterPitchHz_.store(hz > 0.0 ? hz : 0.0, std::memory_order_relaxed);
  markSettingsDirty();
}

double MasterpieceProcessor::masterPitchHz() const {
  const double hz = masterPitchHz_.load(std::memory_order_relaxed);
  return hz > 0.0 ? hz : nativePitchHz();
}

void MasterpieceProcessor::setTranspose(int semitones) {
  const AudioLock audio(*this);
  transpose_.store(juce::jlimit(-12, 12, semitones), std::memory_order_relaxed);
  markSettingsDirty();
}

void MasterpieceProcessor::setPipeDetuneCents(float cents) {
  pipeDetuneCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, cents), std::memory_order_relaxed);
  markSettingsDirty();
}

void MasterpieceProcessor::applyWindRealism(int tier) {
  tier = std::clamp(tier, 1, 3);
  windRealism_.store(tier, std::memory_order_relaxed);
  voices_.setWindBrightness(tier >= 3 ? VoiceEngine::kWindBrightnessOn * windDarkening() : 0.0f);
  voices_.setEightTaps(tier >= 2);
}

void MasterpieceProcessor::setWindRealism(int tier) {
  applyWindRealism(tier);
  markSettingsDirty();
}

void MasterpieceProcessor::setPipeDriftCents(float cents) {
  pipeDriftCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, cents), std::memory_order_relaxed);
  markSettingsDirty();
}

void MasterpieceProcessor::setPipeFlow(float share) {
  pipeFlow_.store(juce::jlimit(0.0f, kMaxPipeFlow, share), std::memory_order_relaxed);
  markSettingsDirty();
}

void MasterpieceProcessor::setWindDarkening(float share) {
  windDarkening_.store(juce::jlimit(0.0f, kMaxWindDarkening, share), std::memory_order_relaxed);
  applyWindRealism(windRealism());
  markSettingsDirty();
}

void MasterpieceProcessor::setWindSwayCents(float cents) {
  windSwayCents_.store(juce::jlimit(0.0f, kMaxUnevennessCents, cents), std::memory_order_relaxed);
  markSettingsDirty();
}

// A pipe's place, -1 to 1, from its id alone: the same on every run and
// every computer, so a pipe that is sharp stays sharp.
double MasterpieceProcessor::pipeDetuneOffset(Id pipeId) {
  uint64_t x = static_cast<uint64_t>(pipeId) * 0x9E3779B97F4A7C15ull;
  x ^= x >> 31;
  x *= 0xBF58476D1CE4E5B9ull;
  x ^= x >> 29;
  x *= 0x94D049BB133111EBull;
  x ^= x >> 32;
  return static_cast<double>(x >> 11) / 9007199254740992.0 * 2.0 - 1.0;
}

void MasterpieceProcessor::advanceSway(int numFrames) {
  const float cents = windSwayCents_.load(std::memory_order_relaxed);
  if (cents <= 0.0f || swayChannels_ <= 0 || sampleRate_ <= 0.0) {
    voices_.setSwayRatios(nullptr, 0);
    return;
  }
  // Two slow waves per division at rates of their own, between about one in
  // ten seconds and one in three, so the divisions drift apart and the
  // movement never quite repeats.
  constexpr double kTwoPi = 6.283185307179586;
  const double dt = static_cast<double>(numFrames) / sampleRate_;
  for (int i = 0; i < swayChannels_; ++i) {
    const auto k = static_cast<size_t>(i);
    const double rate = 0.11 + 0.17 * (pipeDetuneOffset(Id(3000 + i)) * 0.5 + 0.5);
    swayPhaseA_[k] = std::fmod(swayPhaseA_[k] + kTwoPi * rate * dt, kTwoPi);
    swayPhaseB_[k] = std::fmod(swayPhaseB_[k] + kTwoPi * rate * 1.73 * dt, kTwoPi);
    const double wave = 0.65 * std::sin(swayPhaseA_[k]) + 0.35 * std::sin(swayPhaseB_[k]);
    swayRatios_[k] = centsRatio(static_cast<double>(cents) * wave);
  }
  voices_.setSwayRatios(swayRatios_.data(), swayChannels_);
}

// ------------------------------------------------ the player's own pistons

bool MasterpieceProcessor::playerElementEngaged(
    const PlayerCombinations::Element& e) const {
  if (e.kind != PlayerCombinations::ElementKind::Stop) return switchEngaged(e.id);
  // A stop silent behind a call while its knob is drawn -- a reed with its
  // division's Appel d'anches in -- is drawn as its knob is: Set stores what
  // the hands drew, and the call decides whether it speaks (Caen, #1366).
  if (stopOut(e.id)) return true;
  // A twin silent while its knob is in (the tremmed copy with the tremulant
  // off) is drawn as its knob is. Read as off, the crescendo took the knob
  // the hands drew for its own and pushed it in on the way back, with both
  // twins (JPIL04, #1294).
  const auto twins = knobTwins_.find(e.id);
  if (twins == knobTwins_.end()) return false;
  const Id knob = stopKnobFor(e.id);
  if (knob == 0 || !switchEngaged(knob)) return false;
  return std::any_of(twins->second.begin(), twins->second.end(), [this](Id s) { return stopEngaged(s); });
}

void MasterpieceProcessor::applyPlayerChanges() {
  // A stop drawn here can be wired to the organ's own General Cancel or Next,
  // which fills playerScratch_ for itself: the walk has the list to itself.
  std::vector<PlayerCombinations::Change> changes;
  changes.swap(playerScratch_);
  const bool inside = std::exchange(applyingPistons_, true);
  for (const auto& c : changes) {
    if (c.kind == PlayerCombinations::ElementKind::Stop) setStopEngaged(c.id, c.engage);
    else setSwitchEngaged(c.id, c.engage);
  }
  applyingPistons_ = inside;
  // Given back with its room, so the next piston allocates nothing.
  changes.clear();
  if (changes.capacity() > playerScratch_.capacity()) changes.swap(playerScratch_);
  playerScratch_.clear();
}

void MasterpieceProcessor::setGeneralName(int n, const juce::String& name) {
  if (juce::String(player_.generalName(n)) == name.trim()) return;
  player_.setGeneralName(n, name.toStdString());
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::clearGeneral(int n) {
  const AudioLock audio(*this);
  if (!player_.generalSet(n) && player_.generalName(n).empty()) return;
  player_.clearGeneral(n);
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setDivisionalName(Id divisionId, int n, const juce::String& name) {
  if (juce::String(juce::CharPointer_UTF8(player_.divisionalName(divisionId, n).c_str())) == name.trim()) return;
  player_.setDivisionalName(divisionId, n, name.toStdString());
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::clearDivisional(Id divisionId, int n) {
  const AudioLock audio(*this);
  if (!player_.divisionalSet(divisionId, n) && player_.divisionalName(divisionId, n).empty()) return;
  player_.clearDivisional(divisionId, n);
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::pressGeneral(int n) {
  const AudioLock audio(*this);
  const auto read = [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  };
  storeTarget_ = {StoreTarget::Kind::General, 0, n};
  if (captureMode()) {
    if (player_.captureGeneral(n, read))
      combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
    return;
  }
  // Never captured: nothing to recall, but it is chosen, for Set to fill,
  // and lit, so the press shows (#1532). It cancels the organ when the player
  // has it so (#1536).
  if (!player_.generalSet(n) && !emptyCombinationsClear_.load()) {
    flashEmptyPiston();
    player_.lightGeneral(n);
    player_.markLit(litBeforeEmpty_);
    return;
  }
  playerScratch_.clear();
  player_.recallGeneral(n, playerScratch_);
  applyPlayerChanges();
  player_.lightGeneral(n);
}

void MasterpieceProcessor::flashEmptyPiston() {
  // A second empty press inside the flash keeps the state from before the first.
  if (emptyLampSamples_ == 0) player_.saveLit(litBeforeEmpty_);
  emptyLampSamples_ = std::max(1, static_cast<int>(sampleRate_ * 0.25));
}

void MasterpieceProcessor::pressReversible(int n) {
  const AudioLock audio(*this);
  const auto read = [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  };
  storeTarget_ = {StoreTarget::Kind::Reversible, 0, n};
  if (captureMode()) {
    if (player_.captureReversible(n, read))
      combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
    return;
  }
  playerScratch_.clear();
  player_.fireReversible(n, read, playerScratch_);
  applyPlayerChanges();
}

bool MasterpieceProcessor::reversibleLit(int n) const {
  return player_.reversibleLit(n, [this](const PlayerCombinations::Element& e) { return playerElementEngaged(e); });
}

void MasterpieceProcessor::setReversibleCount(int n) {
  player_.setReversibleCount(n);
  combinationsDirty_.store(true, std::memory_order_release);
  keepSharedPistonCounts();
}

void MasterpieceProcessor::pressScoped(int n) {
  const AudioLock audio(*this);
  const auto read = [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  };
  storeTarget_ = {StoreTarget::Kind::Scoped, 0, n};
  if (scopeArmed_) {
    // Set scope lets go only as Set does (#1729): kept down, it gives one
    // scope to a series of scoped pistons, pressed one after another.
    if (setOffAfterStore_.load(std::memory_order_relaxed)) scopeArmed_ = false;
    if (player_.setScope(n, read)) combinationsDirty_.store(true, std::memory_order_release);
    if (showScope_) shownScope_ = n;
    return;
  }
  if (showScope_) {
    playerScratch_.clear();
    player_.drawScope(n, playerScratch_);
    applyPlayerChanges();
    shownScope_ = n;
    return;
  }
  if (captureMode()) {
    if (player_.captureScoped(n, read))
      combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
    return;
  }
  playerScratch_.clear();
  player_.recallScoped(n, playerScratch_);
  applyPlayerChanges();
  if (player_.scopeSet(n)) player_.lightScoped(n);
}

bool MasterpieceProcessor::scopedLit(int n) const {
  if (showScope_) return shownScope_ == n;
  return player_.scopedLit(n);
}

void MasterpieceProcessor::setScopedCount(int n) {
  player_.setScopedCount(n);
  combinationsDirty_.store(true, std::memory_order_release);
  keepSharedPistonCounts();
}

void MasterpieceProcessor::clearScoped(int n) {
  const AudioLock audio(*this);
  if (!player_.scopeSet(n) && player_.scopedName(n).empty()) return;
  player_.clearScoped(n);
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setScopedRowName(int row, const juce::String& name) {
  if (juce::String(juce::CharPointer_UTF8(player_.scopedRowName(row).c_str())) == name.trim()) return;
  player_.setScopedRowName(row, name.trim().toStdString());
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setShowScope(bool on) {
  const AudioLock audio(*this);
  if (on == showScope_) return;
  const auto& elements = player_.elements();
  if (on) {
    scopeKept_.assign(elements.size(), 0);
    for (size_t i = 0; i < elements.size(); ++i) scopeKept_[i] = playerElementEngaged(elements[i]) ? 1 : 0;
    showScope_ = true;
    shownScope_ = 0;
    return;
  }
  showScope_ = false;
  shownScope_ = 0;
  // The registration drawn before Show scope came on, back as it was.
  if (scopeKept_.size() != elements.size()) return;
  playerScratch_.clear();
  for (size_t i = 0; i < elements.size(); ++i)
    if (!elements[i].keptOn) playerScratch_.push_back({elements[i].kind, elements[i].id, scopeKept_[i] != 0});
  applyPlayerChanges();
}

void MasterpieceProcessor::setSharedPistonCounts(bool on) {
  if (on == sharedPistonCounts()) return;
  if (on) {
    sharedCounts_[0] = std::max(1, player_.generalCount());
    sharedCounts_[1] = player_.divisionalCount();
    sharedCounts_[2] = player_.reversibleCount();
    sharedCounts_[3] = player_.scopedCount();
  } else {
    sharedCounts_[0] = sharedCounts_[1] = sharedCounts_[2] = 0;
    sharedCounts_[3] = -1;
  }
  writeGlobalFile();
}

void MasterpieceProcessor::keepSharedPistonCounts() {
  if (!sharedPistonCounts()) return;
  const int now[4] = {std::max(1, player_.generalCount()), player_.divisionalCount(), player_.reversibleCount(),
                      player_.scopedCount()};
  if (std::equal(std::begin(now), std::end(now), std::begin(sharedCounts_))) return;
  std::copy(std::begin(now), std::end(now), std::begin(sharedCounts_));
  writeGlobalFile();
}

void MasterpieceProcessor::applySharedPistonCounts() {
  if (!sharedPistonCounts()) return;
  const bool scoped = sharedCounts_[3] >= 0;
  if (player_.generalCount() == sharedCounts_[0] && player_.divisionalCount() == sharedCounts_[1] &&
      player_.reversibleCount() == sharedCounts_[2] && (!scoped || player_.scopedCount() == sharedCounts_[3]))
    return;
  player_.setGeneralCount(sharedCounts_[0]);
  player_.setDivisionalCount(sharedCounts_[1]);
  player_.setReversibleCount(sharedCounts_[2]);
  if (scoped) player_.setScopedCount(sharedCounts_[3]);
  if (loadedOdf_ != juce::File()) combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::clearReversible(int n) {
  const AudioLock audio(*this);
  if (!player_.reversibleSet(n) && player_.reversibleName(n).empty()) return;
  player_.clearReversible(n);
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setReversibleName(int n, const juce::String& name) {
  if (juce::String(juce::CharPointer_UTF8(player_.reversibleName(n).c_str())) == name.trim()) return;
  player_.setReversibleName(n, name.trim().toStdString());
  combinationsDirty_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::setScopedName(int n, const juce::String& name) {
  if (juce::String(juce::CharPointer_UTF8(player_.scopedName(n).c_str())) == name.trim()) return;
  player_.setScopedName(n, name.trim().toStdString());
  combinationsDirty_.store(true, std::memory_order_release);
}

MasterpieceProcessor::StoreTarget MasterpieceProcessor::storeTarget() const {
  const AudioLock audio(const_cast<MasterpieceProcessor&>(*this));
  return storeTarget_;
}

std::string MasterpieceProcessor::storeTargetName() const {
  const StoreTarget t = storeTarget();
  switch (t.kind) {
    case StoreTarget::Kind::General: return "General " + std::to_string(t.n);
    case StoreTarget::Kind::Step: return "Step " + std::to_string(t.n);
    case StoreTarget::Kind::Crescendo: return "Crescendo step " + std::to_string(t.n);
    case StoreTarget::Kind::Reversible: return "Reversible " + std::to_string(t.n);
    case StoreTarget::Kind::Scoped: return "Scoped piston " + std::to_string(t.n);
    case StoreTarget::Kind::Divisional: {
      const auto d = model_.divisions.find(t.divisionId);
      const std::string div = d != model_.divisions.end() && !d->second.name.empty()
                                  ? d->second.name
                                  : "Division " + std::to_string(t.divisionId);
      return div + " divisional " + std::to_string(t.n);
    }
    case StoreTarget::Kind::None: break;
  }
  return {};
}

bool MasterpieceProcessor::storeIntoTarget() {
  if (settingsLock_.combinationsClosed()) return false;
  const AudioLock audio(*this);
  const auto read = [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  };
  bool stored = false;
  switch (storeTarget_.kind) {
    case StoreTarget::Kind::General:
      stored = player_.captureGeneral(storeTarget_.n, read);
      if (stored) player_.lightGeneral(storeTarget_.n);
      break;
    case StoreTarget::Kind::Reversible:
      stored = player_.captureReversible(storeTarget_.n, read);
      break;
    case StoreTarget::Kind::Scoped:
      stored = player_.captureScoped(storeTarget_.n, read);
      break;
    case StoreTarget::Kind::Divisional:
      stored = player_.captureDivisional(storeTarget_.divisionId, storeTarget_.n, read);
      if (stored) player_.lightDivisional(storeTarget_.divisionId, storeTarget_.n);
      if (stored) {
        DivisionFollowers with{};
        const int count = followersOf(storeTarget_.divisionId, with);
        for (int i = 0; i < count; ++i)
          if (player_.captureDivisional(with[static_cast<size_t>(i)], storeTarget_.n, read))
            player_.lightDivisional(with[static_cast<size_t>(i)], storeTarget_.n);
      }
      break;
    case StoreTarget::Kind::Step:
      // Into the step the sequencer is on; the frames after it stay as they are.
      playerScratch_.clear();
      stored = player_.gotoFrame(storeTarget_.n, true, read, playerScratch_);
      break;
    case StoreTarget::Kind::Crescendo:
      stored = player_.captureCrescendo(storeTarget_.n, read);
      break;
    case StoreTarget::Kind::None: break;
  }
  if (stored) combinationsDirty_.store(true, std::memory_order_release);
  return stored;
}

void MasterpieceProcessor::pressDivisional(Id divisionId, int n) {
  const AudioLock audio(*this);
  const auto read = [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  };
  storeTarget_ = {StoreTarget::Kind::Divisional, divisionId, n};
  // While the Pedal combinations are coupled, the Pedal's piston of the same
  // number goes with this one, stored and recalled together; so do the
  // pistons of every linked division (D#1214).
  DivisionFollowers with{};
  const int count = followersOf(divisionId, with);
  if (captureMode()) {
    bool stored = player_.captureDivisional(divisionId, n, read);
    for (int i = 0; i < count; ++i) stored = player_.captureDivisional(with[static_cast<size_t>(i)], n, read) || stored;
    if (stored) combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
    return;
  }
  // One never captured cancels its division when the player has it so (#1536).
  const bool clears = emptyCombinationsClear_.load();
  const bool own = clears || player_.divisionalSet(divisionId, n);
  std::array<bool, kMaxDivisionLinks + 1> recalls{};
  bool any = own;
  for (int i = 0; i < count; ++i) {
    recalls[static_cast<size_t>(i)] = clears || player_.divisionalSet(with[static_cast<size_t>(i)], n);
    any = any || recalls[static_cast<size_t>(i)];
  }
  if (!any) {
    // Nothing to recall: lit a moment, so the press shows (#1532, #1692).
    flashEmptyPiston();
    player_.lightDivisional(divisionId, n);
    for (int i = 0; i < count; ++i) player_.lightDivisional(with[static_cast<size_t>(i)], n);
    player_.markLit(litBeforeEmpty_);
    return;
  }
  playerScratch_.clear();
  if (own) player_.recallDivisional(divisionId, n, playerScratch_);
  for (int i = 0; i < count; ++i)
    if (recalls[static_cast<size_t>(i)]) player_.recallDivisional(with[static_cast<size_t>(i)], n, playerScratch_);
  applyPlayerChanges();
  if (own) player_.lightDivisional(divisionId, n);
  for (int i = 0; i < count; ++i)
    if (recalls[static_cast<size_t>(i)]) player_.lightDivisional(with[static_cast<size_t>(i)], n);
}

void MasterpieceProcessor::routeFromControl(const MidiAction& action) {
  // Every keyboard and manual this control was learned for. One manual is a
  // piston that brings it to the keyboard; several on one keyboard are a
  // control that steps the keyboard through them, in the organ's own order
  // (#90). Several keyboards can move at once, from one button.
  routeScratch_.clear();
  routeScratch_.push_back(action.targetId);
  if (action.alsoDrives != nullptr)
    for (const auto& b : *action.alsoDrives) routeScratch_.push_back(b.targetId);
  // A console draws its manuals as keyboards of their own and plays through
  // the organ's internal ones, so one manual can go by two ids: the drawn
  // keyboard the channel plays, and the internal keyboard a piston is learned
  // on. Both are settled to the keyboard a player plays before they are
  // compared, or the piston reads the manual it is already on as a different
  // one and takes two presses to move (#591).
  const auto played = [this](Id keyboard) {
    const Id input = couplers_.inputKeyboardFor(keyboard);
    return input != 0 ? input : keyboard;
  };
  const auto& order = couplers_.inputKeyboards();
  const auto rank = [&order, &played](Id target) {
    const auto it = std::find(order.begin(), order.end(), played(routedKeyboard(target)));
    return static_cast<int>(it - order.begin());
  };
  std::sort(routeScratch_.begin(), routeScratch_.end(), [&rank](Id a, Id b) {
    if (routedChannel(a) != routedChannel(b)) return routedChannel(a) < routedChannel(b);
    return rank(a) < rank(b);
  });
  for (size_t i = 0; i < routeScratch_.size();) {
    const int channel = routedChannel(routeScratch_[i]);
    size_t end = i;
    while (end < routeScratch_.size() && routedChannel(routeScratch_[end]) == channel) ++end;
    if (channel >= 1 && channel <= 16) {
      const Id now = played(keyboardOnChannel(channel));
      Id next = routedKeyboard(routeScratch_[i]);
      for (size_t k = i; k < end; ++k)
        if (played(routedKeyboard(routeScratch_[k])) == now) {
          next = routedKeyboard(routeScratch_[k + 1 < end ? k + 1 : i]);
          break;
        }
      if (next != 0 && played(next) != now) {
        // Where the keyboards were before any of this, for General Cancel
        // and for saving: a piston moves a keyboard for the piece, and the
        // next load starts from the player's own setup.
        if (!pistonRouted_.exchange(true)) routingBeforePistons_ = midiMap_.keyboardBindings();
        // Whatever the keyboard was holding lets go first, or those pipes
        // would sound on forever; then the keys still down speak on the
        // manual they now play, at once, as a coupler reaches held keys
        // (#190). A key the sustain pedal holds, its own key let go, sounds on
        // where it was played until the pedal comes up: struck again on the
        // new manual it had no release to come.
        rerouteScratch_.clear();
        const auto take = [&](const auto& held) {
          for (const auto& [key, h] : held)
            if (h.channel == channel && !onPedalAlone(key)) rerouteScratch_.emplace_back(key, h);
        };
        take(soundingNotes_);
        take(eventKeyOrigin_);
        for (const auto& [key, held] : rerouteScratch_) {
          (void)held;
          stopNoteByKey(key, 0);
        }
        // Only this channel changes manual. Another keyboard already on the
        // manual keeps it: two keyboards both switched to the Solo play it
        // together (#190).
        midiMap_.moveChannel(channel, next);
        midiMapDirty_.store(true, std::memory_order_release);
        // Each key struck again as the key that holds it, on its own channel
        // and device, filed where its note-off will look. A bound channel
        // files a note under its manual and note, so the key now plays `next`
        // and is filed there; filed under the old manual, its note-off found
        // nothing and it sounded on (#206). Under the button's own channel,
        // the next switch passed it by.
        const int savedChannel = noteChannel_, savedDevice = noteDeviceId_, savedNote = noteSent_;
        for (const auto& [key, held] : rerouteScratch_) {
          noteChannel_ = held.channel;
          noteDeviceId_ = held.device;
          noteSent_ = held.sentNote;
          const bool byManual = midiMap_.hasChannelBinding(held.device, held.channel);
          const PressId newKey =
              byManual ? mappedNoteKey(held.device, held.channel, next, static_cast<int>(key & 0xff)) : key;
          startNoteOnKeyboard(next, newKey, held.midiNote, held.velocity, held.playedNote);
        }
        noteChannel_ = savedChannel;
        noteDeviceId_ = savedDevice;
        noteSent_ = savedNote;
      }
    }
    i = end;
  }
}

void MasterpieceProcessor::restoreRouting() {
  if (pistonRouted_.exchange(false)) placeKeyboards(routingBeforePistons_);
}

void MasterpieceProcessor::placeKeyboards(const std::vector<MidiMap::KeyboardBinding>& rows) {
  Id before[17] = {};
  for (int ch = 1; ch <= 16; ++ch) before[ch] = keyboardOnChannel(ch);
  midiMap_.clearKeyboardBindings();
  for (const auto& b : rows) midiMap_.addKeyboardBinding(b);
  for (int ch = 1; ch <= 16; ++ch)
    if (keyboardOnChannel(ch) != before[ch]) releaseChannel(ch, MidiDeviceMap::kAnyDevice);
}

Id MasterpieceProcessor::keyboardOnChannel(int channel) const {
  for (const auto& b : midiMap_.keyboardBindings())
    if (b.channel == channel) return b.keyboardId;
  return keyboardForChannel(channel, MidiDeviceMap::kAnyDevice);
}

// A cancel has nothing to store, so the setter does not change it. When the
// player has asked for it, it puts every keyboard back where it started (#90).
void MasterpieceProcessor::pressGeneralCancel() {
  const AudioLock audio(*this);
  // General Cancel ends Set scope and Show scope too (#1779): left on by
  // accident, the next scoped piston would take a new scope, or draw its
  // scope over the registration. The stops Show scope kept are not drawn
  // again: the cancel is what the player asked for.
  scopeArmed_ = false;
  if (showScope_) {
    showScope_ = false;
    shownScope_ = 0;
    scopeKept_.clear();
  }
  if (cancelResetsKeyboards_.load()) restoreRouting();
  playerScratch_.clear();
  player_.generalCancel(playerScratch_);
  // The organ's own pistons can hold a stop in through a switch no player
  // control reaches: Nowa Ruda's divisionals engage "Divisionals: 16", which
  // keeps "Bordun 16" drawn beside its knob. The organ's own cancels list
  // such switches; General Cancel lets them go as well.
  for (const auto& [cid, combo] : model_.combinations) {
    (void)cid;
    if (!combo.isCancel()) continue;
    for (const auto& el : combo.elements) {
      const auto sw = model_.switches.find(el.controlledSwitchId);
      if (sw == model_.switches.end() || !net().engaged(sw->first)) continue;
      if (sw->second.clickable || sw->second.accessibleForInput || sw->second.dispInstanceId != 0) continue;
      if (keptSwitch(sw->first)) continue;
      playerScratch_.push_back({PlayerCombinations::ElementKind::Switch, sw->first, false});
    }
  }
  applyPlayerChanges();
  player_.unlight();
  // A quarter of a second lit, then dark again (#1058).
  cancelLampSamples_.store(std::max(1, static_cast<int>(sampleRate_ * 0.25)), std::memory_order_relaxed);
}

void MasterpieceProcessor::pressDivisionalCancel(Id divisionId) {
  const AudioLock audio(*this);
  DivisionFollowers with{};
  const int count = followersOf(divisionId, with);
  playerScratch_.clear();
  player_.divisionalCancel(divisionId, playerScratch_);
  for (int i = 0; i < count; ++i) player_.divisionalCancel(with[static_cast<size_t>(i)], playerScratch_);
  applyPlayerChanges();
  player_.lightDivisional(divisionId, 0);
  for (int i = 0; i < count; ++i) player_.lightDivisional(with[static_cast<size_t>(i)], 0);
}

void MasterpieceProcessor::setPlayerPistonCounts(int generals, int divisionals) {
  player_.setGeneralCount(generals);
  player_.setDivisionalCount(divisionals);
  combinationsDirty_.store(true, std::memory_order_release);
  keepSharedPistonCounts();
}

bool MasterpieceProcessor::stepperNext() {
  const AudioLock audio(*this);
  const bool capturing = captureMode();
  playerScratch_.clear();
  const bool moved = player_.stepNext(
      capturing, [this](const auto& e) { return playerElementEngaged(e); },
      playerScratch_);
  if (!moved) return false;
  storeTarget_ = {StoreTarget::Kind::Step, 0, player_.frame()};
  if (capturing) {
    combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
  } else {
    applyPlayerChanges();
  }
  return true;
}

bool MasterpieceProcessor::stepperPrev() {
  const AudioLock audio(*this);
  const bool capturing = captureMode();
  playerScratch_.clear();
  const bool moved = player_.stepPrev(
      capturing, [this](const auto& e) { return playerElementEngaged(e); },
      playerScratch_);
  if (!moved) return false;
  storeTarget_ = {StoreTarget::Kind::Step, 0, player_.frame()};
  if (capturing) {
    combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
  } else {
    applyPlayerChanges();
  }
  return true;
}

std::vector<PlayerCombinations::Suggestion> MasterpieceProcessor::readyMadeSuggestions() const {
  const auto tremulant = [this](Id sw) {
    const auto it = model_.switches.find(sw);
    if (it == model_.switches.end()) return false;
    if (it->second.isTremulant || (it->second.asgnCode >= 1700 && it->second.asgnCode < 1800)) return true;
    for (const auto& [tid, t] : model_.tremulants)
      if (t.controllingSwitchId == sw) return true;
    auto name = it->second.name;
    for (auto& c : name) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return name.find("trem") != std::string::npos;
  };
  return PlayerCombinations::suggestRegistrations(
      player_.elements(), [this](Id div) { return divisionKeyboard(model_, div); }, tremulant);
}

int MasterpieceProcessor::fillReadyMadeGenerals() {
  const auto suggestions = readyMadeSuggestions();
  if (suggestions.empty()) return 0;
  const AudioLock audio(*this);
  const auto& elements = player_.elements();
  int stored = 0, general = 1;
  for (const auto& s : suggestions) {
    while (general <= PlayerCombinations::kMaxGenerals && player_.generalSet(general)) ++general;
    if (general > PlayerCombinations::kMaxGenerals) break;
    player_.storeGeneral(general, [&](const PlayerCombinations::Element& e) {
      const auto i = static_cast<size_t>(&e - elements.data());
      // What the suggestion leaves alone keeps its state as it is now.
      if (i < s.kept.size() && s.kept[i] != 0) return playerElementEngaged(e);
      return i < s.drawn.size() && s.drawn[i] != 0;
    });
    player_.setGeneralName(general, s.name);
    ++stored;
    ++general;
  }
  if (stored > 0) combinationsDirty_.store(true, std::memory_order_release);
  return stored;
}

void MasterpieceProcessor::gotoCrescendoStep(int step) {
  if (playerCrescendo_ == 0) return;
  step = std::clamp(step, 0, PlayerCombinations::kCrescendoSteps);
  // The middle of the step's part of the travel.
  const int value = step == 0 ? 0
                              : std::min(127, ((2 * step - 1) * 127 + PlayerCombinations::kCrescendoSteps) /
                                                  (2 * PlayerCombinations::kCrescendoSteps));
  setControlValue(playerCrescendo_, std::max(value, step == 0 ? 0 : 1));
}

bool MasterpieceProcessor::storeCrescendoStep(int step) {
  if (playerCrescendo_ == 0) return false;
  const AudioLock audio(*this);
  const bool stored = player_.captureCrescendo(step, [this](const PlayerCombinations::Element& e) {
    return playerElementEngaged(e);
  });
  if (stored) combinationsDirty_.store(true, std::memory_order_release);
  return stored;
}

void MasterpieceProcessor::clearCrescendoStep(int step) {
  const AudioLock audio(*this);
  if (!player_.crescendoSet(step)) return;
  player_.clearCrescendo(step);
  combinationsDirty_.store(true, std::memory_order_release);
}

bool MasterpieceProcessor::fillCrescendoSteps() {
  if (playerCrescendo_ == 0) return false;
  const auto suggestions = readyMadeSuggestions();
  const AudioLock audio(*this);
  if (!player_.fillCrescendo(suggestions)) return false;
  combinationsDirty_.store(true, std::memory_order_release);
  return true;
}

// With Set on, the first and the last frame are stored into also when the
// sequencer stands on them already, as their digit stores (#692).
// Both recall their frame again when it is the one shown: a cancel or a stop
// drawn by hand may have come since.
bool MasterpieceProcessor::stepperFirst() { return stepperGoto(1); }

bool MasterpieceProcessor::stepperLast() {
  const int last = player_.lastUsedFrame();
  return last >= 1 && stepperGoto(last);
}

bool MasterpieceProcessor::stepperJump(int frames) {
  // Every frame is there, set or not (#1245). Ten on is a level on when
  // levels are shown (#1246), and a level only waits for its general.
  if (std::abs(frames) == 10 && (stepperLevels_ || simpleMode())) return chooseGeneralLevel(frames > 0 ? 1 : -1);
  const int to = std::clamp(player_.frame() + frames, 1, PlayerCombinations::kMaxFrames);
  if (to == player_.frame()) return false;
  return stepperGoto(to);
}

bool MasterpieceProcessor::chooseGeneralLevel(int by) {
  const AudioLock audio(*this);
  const int n = levelStep();
  const int level = (std::max(player_.frame(), 1) - 1) / n + by;
  if (level < 0) return false;
  return player_.chooseLevel(level * n + 1);
}

void MasterpieceProcessor::setOwnDivisionalLevels(bool on) {
  if (player_.ownDivisionalLevels() == on) return;
  {
    const AudioLock audio(*this);
    player_.setOwnDivisionalLevels(on);
  }
  writeGlobalFile();
}

bool MasterpieceProcessor::stepDivisionalLevel(int by) {
  if (!player_.ownDivisionalLevels()) return false;
  const AudioLock audio(*this);
  // A divisional's lamp belongs to its level: a new level lights none.
  return player_.stepOwnDivisionalLevel(by);
}

bool MasterpieceProcessor::stepperDigit(int digit) {
  if (digit < 0 || digit > 9) return false;
  // As GrandOrgue's setter: a digit picks one of the ten frames the current
  // one is among, by the last figure of its number as shown (from 000).
  // As levels (#1246): the general `digit` + 1 of the level shown, from a
  // level of levelStep() frames.
  const int n = levelStep();
  if (digit >= n) return false;
  const int shown = PlayerCombinations::shownNumber(std::max(player_.frame(), 1));
  const int to = shown - shown % n + digit + 1;
  if (to > PlayerCombinations::kMaxFrames) return false;
  // The digit of the frame shown fires it again, as any piston does and as
  // GrandOrgue's setter does: with Set off it recalls the frame, so General
  // Cancel then 0 brings frame 000 back (#692); with Set on it stores into
  // it, which is how an inserted frame is filled.
  return stepperGoto(to);
}

bool MasterpieceProcessor::stepperHundred(int number) {
  if (number < 0 || number > 99) return false;
  // As a digit among its ten: the frame of the hundred shown whose number
  // ends in these two figures (#1795).
  const int shown = PlayerCombinations::shownNumber(std::max(player_.frame(), 1));
  const int to = shown - shown % 100 + number + 1;
  if (to > PlayerCombinations::kMaxFrames) return false;
  return stepperGoto(to);
}

bool MasterpieceProcessor::stepperGoto(int frame) {
  const AudioLock audio(*this);
  const bool capturing = captureMode();
  playerScratch_.clear();
  const bool moved = player_.gotoFrame(
      frame, capturing, [this](const auto& e) { return playerElementEngaged(e); },
      playerScratch_);
  if (!moved) return false;
  storeTarget_ = {StoreTarget::Kind::Step, 0, player_.frame()};
  if (capturing) {
    combinationsDirty_.store(true, std::memory_order_release);
    afterPistonStore();
  } else {
    applyPlayerChanges();
  }
  return true;
}

bool MasterpieceProcessor::stepperOff() {
  const AudioLock audio(*this);
  return player_.leaveFrames();
}

bool MasterpieceProcessor::stepperInsertFrame() {
  const AudioLock audio(*this);
  if (!player_.insertFrame()) return false;
  storeTarget_ = {StoreTarget::Kind::Step, 0, player_.frame()};
  combinationsDirty_.store(true, std::memory_order_release);
  return true;
}

bool MasterpieceProcessor::stepperDeleteFrame() {
  const AudioLock audio(*this);
  if (!player_.deleteFrame()) return false;
  storeTarget_ = {StoreTarget::Kind::Step, 0, player_.frame()};
  combinationsDirty_.store(true, std::memory_order_release);
  return true;
}

// What the organ offers a player to register, worked out once the console's
// wiring is known: which switch a player moves is what gets captured.
bool MasterpieceProcessor::hasBassOrMelodyCoupler() const {
  for (const auto& e : player_.elements())
    if (e.bassOrMelody) return true;
  return false;
}

void MasterpieceProcessor::resetPlayerCombinations() {
  auto drawn = [this](Id sw) {
    const auto it = model_.switches.find(sw);
    return it != model_.switches.end() && it->second.dispInstanceId != 0 &&
           it->second.clickable;
  };
  bool drawnConsole = false;
  for (const auto& [id, sw] : model_.switches)
    if (drawn(id)) {
      drawnConsole = true;
      break;
    }
  // On a drawn console, what the player can reach is what has a knob: the
  // one the wiring leads to, or the one matched by name (stopKnob_). The
  // program couplers have their own buttons, in the stop list and on the
  // panels, and are stored and cancelled with the rest (#637).
  auto programCoupler = [this](Id sw) {
    const auto it = model_.switches.find(sw);
    return it != model_.switches.end() && it->second.programProvided;
  };
  std::function<bool(const PlayerCombinations::Element&)> onConsole;
  if (drawnConsole)
    onConsole = [this, drawn, programCoupler](const PlayerCombinations::Element& e) {
      if (e.kind == PlayerCombinations::ElementKind::Switch) return drawn(e.id) || programCoupler(e.id);
      if (stopKnob_.count(e.id) != 0) return true;
      const auto it = model_.stops.find(e.id);
      return it != model_.stops.end() && it->second.controllingSwitchId != 0 &&
             drawn(playerSwitchFor(it->second.controllingSwitchId));
    };
  // A stop whose wiring leads to no knob is moved by the knob matched to it
  // by name (stopKnob_). Friesach works every stop from an undrawn
  // "DelayedStop: N" switch, set by a delay control; asked for its wiring
  // alone, the registration took no stop at all, and no combination stored
  // one (#1295).
  std::unordered_map<Id, Id> knobOfStopSwitch;
  for (const auto& [stopId, knob] : stopKnob_) {
    const auto s = model_.stops.find(stopId);
    if (s == model_.stops.end() || s->second.controllingSwitchId == 0) continue;
    const Id sw = s->second.controllingSwitchId;
    if (playerSwitchFor(sw) == sw) knobOfStopSwitch.emplace(sw, knob);
  }
  auto elements = PlayerCombinations::collect(
      model_,
      [this, &knobOfStopSwitch](Id sw) {
        const Id player = playerSwitchFor(sw);
        if (player != sw) return player;
        const auto knob = knobOfStopSwitch.find(sw);
        return knob == knobOfStopSwitch.end() ? sw : knob->second;
      },
      onConsole);
  auto divisions = PlayerCombinations::divisionsOf(model_, elements);
  registrationSwitches_.clear();
  registrationStops_.clear();
  const auto belongs = [](std::unordered_map<Id, Id>& map, Id id, Id division) {
    const auto [it, fresh] = map.emplace(id, division);
    if (!fresh && it->second != division) it->second = PlayerCombinations::kEveryDivision;
  };
  for (const auto& e : elements) {
    if (e.kind == PlayerCombinations::ElementKind::Switch) {
      belongs(registrationSwitches_, e.id, e.divisionId);
      continue;
    }
    belongs(registrationStops_, e.id, e.divisionId);
    const auto it = model_.stops.find(e.id);
    if (it != model_.stops.end() && it->second.controllingSwitchId != 0)
      belongs(registrationSwitches_, playerSwitchFor(it->second.controllingSwitchId), e.divisionId);
    const auto knob = stopKnob_.find(e.id);
    if (knob != stopKnob_.end()) belongs(registrationSwitches_, knob->second, e.divisionId);
  }
  // A take's registration follows the latching ones (#1360): a piston's
  // press is not a state, and what it moves is followed instead.
  takeSwitches_.clear();
  for (const auto& [sw, division] : registrationSwitches_) {
    (void)division;
    const auto it = model_.switches.find(sw);
    if (it != model_.switches.end() && it->second.latching) takeSwitches_.push_back(sw);
  }
  std::sort(takeSwitches_.begin(), takeSwitches_.end());
  takeSwitchState_.assign(takeSwitches_.size(), 2);
  takeWasRecording_ = false;
  knobTwins_.clear();
  std::unordered_map<Id, std::vector<Id>> stopsOfKnob;
  for (const auto& e : elements)
    if (e.kind == PlayerCombinations::ElementKind::Stop)
      if (const Id knob = stopKnobFor(e.id); knob != 0) stopsOfKnob[knob].push_back(e.id);
  for (const auto& [knob, stops] : stopsOfKnob) {
    if (stops.size() < 2) continue;
    for (const Id s : stops)
      for (const Id o : stops)
        if (o != s) knobTwins_[s].push_back(o);
  }
  playerScratch_.clear();
  playerScratch_.reserve(elements.size() + 16);
  rerouteScratch_.reserve(128);
  coupledDivisions_ = mp::coupledDivisions(model_, divisions);
  if (std::none_of(divisions.begin(), divisions.end(),
                   [this](const auto& d) { return d.divisionId == pedalManual_.load(); }))
    pedalManual_.store(0);
  // A link to a division this organ has no row for is dropped.
  {
    const auto hasRow = [&divisions](Id id) {
      return std::any_of(divisions.begin(), divisions.end(), [id](const auto& d) { return d.divisionId == id; });
    };
    int kept = 0;
    for (int i = 0; i < divisionLinkCount_; ++i) {
      const auto link = divisionLinks_[static_cast<size_t>(i)];
      if (hasRow(link.first) && hasRow(link.second)) divisionLinks_[static_cast<size_t>(kept++)] = link;
    }
    divisionLinkCount_ = kept;
  }
  // Another organ: a kept registration belongs to the one before.
  showScope_ = scopeArmed_ = false;
  shownScope_ = 0;
  scopeKept_.clear();
  player_.reset(std::move(elements), std::move(divisions));
  // Sized here, off the audio thread: an empty piston's flash then copies
  // into it without allocating (#1692).
  emptyLampSamples_ = 0;
  player_.saveLit(litBeforeEmpty_);
}

std::vector<std::pair<Id, Id>> MasterpieceProcessor::divisionLinks() const {
  const juce::ScopedLock lock(getCallbackLock());
  return {divisionLinks_.begin(), divisionLinks_.begin() + divisionLinkCount_};
}

bool MasterpieceProcessor::divisionsLinked(Id a, Id b) const {
  const juce::ScopedLock lock(getCallbackLock());
  for (int i = 0; i < divisionLinkCount_; ++i) {
    const auto l = divisionLinks_[static_cast<size_t>(i)];
    if ((l.first == a && l.second == b) || (l.first == b && l.second == a)) return true;
  }
  return false;
}

void MasterpieceProcessor::setDivisionsLinked(Id a, Id b, bool on) {
  if (a == 0 || b == 0 || a == b) return;
  {
    const AudioLock audio(*this);
    int found = -1;
    for (int i = 0; i < divisionLinkCount_; ++i) {
      const auto l = divisionLinks_[static_cast<size_t>(i)];
      if ((l.first == a && l.second == b) || (l.first == b && l.second == a)) found = i;
    }
    if (on && found < 0 && divisionLinkCount_ < kMaxDivisionLinks)
      divisionLinks_[static_cast<size_t>(divisionLinkCount_++)] = {a, b};
    if (!on && found >= 0) {
      for (int i = found; i + 1 < divisionLinkCount_; ++i)
        divisionLinks_[static_cast<size_t>(i)] = divisionLinks_[static_cast<size_t>(i + 1)];
      --divisionLinkCount_;
    }
  }
  markSettingsDirty();
}

int MasterpieceProcessor::followersOf(Id divisionId, DivisionFollowers& out) const {
  int n = 0;
  const auto add = [&](Id id) {
    if (id == 0 || id == divisionId || n >= static_cast<int>(out.size())) return;
    for (int i = 0; i < n; ++i)
      if (out[static_cast<size_t>(i)] == id) return;
    out[static_cast<size_t>(n++)] = id;
  };
  add(coupledPedalFor(divisionId));
  for (int i = 0; i < divisionLinkCount_; ++i) {
    const auto l = divisionLinks_[static_cast<size_t>(i)];
    if (l.first == divisionId) add(l.second);
    if (l.second == divisionId) add(l.first);
  }
  return n;
}

void MasterpieceProcessor::fireCombination(Id comboId) {
  // A piston whose registration holds another piston fires that one from
  // inside its own walk: each has a list of its own, given back with its room.
  std::vector<CombinationSystem::Change> changes;
  changes.swap(recallScratch_);
  const auto giveBack = [&] {
    changes.clear();
    if (changes.capacity() > recallScratch_.capacity()) changes.swap(recallScratch_);
    recallScratch_.clear();
  };
  changes.clear();
  if (combinations_.captureMode()) {
    // Holding the setter and stepping SETS each frame as you pass it, which is
    // how an organist builds a sequence for a piece.
    combinations_.capture(comboId, [this](Id id) { return switchEngaged(id); });
    combinationsDirty_.store(true, std::memory_order_release);
    // The organ's own cells for it show what was stored.
    combinations_.memoryStatesOf(comboId, changes);
    for (const auto& change : changes) setSwitchEngaged(change.switchId, change.engage);
    giveBack();
    return;
  }
  // The organ's own General Cancel (type 100) does the same, when asked.
  if (const auto c = model_.combinations.find(comboId);
      c != model_.combinations.end() && c->second.type == 100)
    if (cancelResetsKeyboards_.load()) restoreRouting();
  combinations_.recall(comboId, changes);
  for (const auto& change : changes)
    if (!keptSwitch(change.switchId)) setSwitchEngaged(change.switchId, change.engage);
  giveBack();
}

void MasterpieceProcessor::setControlValue(Id controlId, int value) {
  const AudioLock audio(*this);
  markRememberedStateMoved();
  net().setValue(controlId, value);
  net().propagate(controlId, &engagedSwitches_);
  fireMovedStages();
  if (controlId == playerCrescendo_ && playerCrescendo_ != 0) {
    const int step = PlayerCombinations::crescendoStepOf(net().value(controlId));
    if (step == player_.crescendoStep()) return;
    playerScratch_.clear();
    player_.moveCrescendo(step, [this](const PlayerCombinations::Element& e) { return playerElementEngaged(e); },
                          playerScratch_);
    applyPlayerChanges();
    // Set stores into the step the pedal stands on, as GrandOrgue's does.
    if (step > 0) storeTarget_ = {StoreTarget::Kind::Crescendo, 0, step};
  }
}

// Every staged control whose value moved since it was last looked at fires
// the switches it sweeps past. Called after a player's move and after the
// per-block solve: a control the organ drives itself -- a pipe-delay ramp that
// opens a pallet once it reaches the top -- moves without anyone setting it.
void MasterpieceProcessor::fireMovedStages() {
  // The event network fires its own stage switches; what they moved is
  // followed here.
  if (eventMode()) {
    drainNetworkMoves();
    return;
  }
  // Fire on whatever MOVED, not on what was set. The control a player moves is
  // often not the one with the steps behind it: Nancy's visible crescendo
  // pedal drives control 51, "Crescendo pedal (extension)", through a linkage,
  // and setting 51 directly is undone by the next propagate.
  for (auto& [id, previous] : stageValues_) {
    const int now = net().value(id);
    if (now == previous) continue;
    // A switch-built regulator's own controls move its switches inside the
    // wind solver, which the console's switches mirror (#1121).
    if (wind_.relayOwnsControl(id)) {
      previous = now;
      continue;
    }

    // A shoe that drives switches fires every threshold it sweeps past, in the
    // order it passes them. For a crescendo that means each step's
    // registration lands in turn and the one belonging to where the shoe
    // stopped is the one that survives — which is what makes dragging it back
    // down work as well as dragging it up.
    stageScratch_.clear();
    stages_.moveControl(id, previous, now, stageScratch_);
    previous = now;
    organMovesSwitch_ = true;
    for (const auto& change : stageScratch_)
      setSwitchEngaged(change.switchId, change.engage);
    organMovesSwitch_ = false;
  }
}

// Caen's "Inicialize Stops" draws its four "Anches" and pushes them in again
// within the first second, on a control that climbs by itself after the load.
// The saved state is applied before that, and the routine undid it: the reeds
// were silent until the player drew the Anches again (#1847). Only knobs a
// player can move are kept, and only from controls no pedal or slider leads
// to: a crescendo's steps still draw what they draw.
void MasterpieceProcessor::findStartHolds() {
  startHolds_.clear();
  startHoldLeft_ = 0.0;
  if (snapshotStates_.empty()) return;
  std::unordered_set<Id> players;
  for (const auto& [id, c] : model_.continuousControls)
    if (c.imageSetInstanceId != 0 || c.accessibleForInput || id == playerCrescendo_) players.insert(id);
  for (bool grew = true; grew;) {
    grew = false;
    for (const auto& l : model_.controlLinkages)
      if (players.count(l.sourceControlId) != 0 && players.insert(l.destControlId).second) grew = true;
    for (const auto& l : model_.controlDoubleLinkages)
      if ((players.count(l.firstControlId) != 0 || players.count(l.secondControlId) != 0) &&
          players.insert(l.destControlId).second)
        grew = true;
  }
  std::unordered_set<Id> seen;
  for (const auto& stage : model_.controlStageSwitches) {
    if (players.count(stage.controlId) != 0 || !seen.insert(stage.controlledSwitchId).second) continue;
    const auto it = model_.switches.find(stage.controlledSwitchId);
    if (it == model_.switches.end()) continue;
    const Switch& s = it->second;
    if (!s.latching || s.computed || s.dispInstanceId == 0 || !(s.clickable || s.accessibleForInput)) continue;
    if (combinations_.combinationForSwitch(s.switchId) != 0) continue;
    StartHold hold{s.switchId, s.defaultEngaged};
    for (const auto& [id, on] : snapshotStates_)
      if (id == s.switchId) hold.on = on;
    if (keptOn_.count(s.switchId) != 0) hold.on = true;
    startHolds_.push_back(hold);
  }
  if (!startHolds_.empty()) startHoldLeft_ = 30.0;
}

void MasterpieceProcessor::keepStartHolds(double seconds) {
  if (startHolds_.empty()) return;
  organMovesSwitch_ = true;
  for (const auto& hold : startHolds_)
    if (net().engaged(hold.switchId) != hold.on) setSwitchEngaged(hold.switchId, hold.on);
  organMovesSwitch_ = false;
  startHoldLeft_ -= seconds;
  if (startHoldLeft_ <= 0.0) startHolds_.clear();
}

void MasterpieceProcessor::setPlayersCrescendoAlways(bool on) {
  if (playersCrescendoAlways_ == on) return;
  playersCrescendoAlways_ = on;
  writeGlobalFile();
}

Id MasterpieceProcessor::crescendoPedalControl() const {
  return playerCrescendo_ != 0 ? playerCrescendo_ : stages_.crescendoControl();
}

int MasterpieceProcessor::crescendoStepShown() const {
  if (playerCrescendo_ != 0) return player_.crescendoStep();
  if (const Id cres = stages_.crescendoControl()) return static_cast<int>(stages_.currentStep(cres));
  return -1;
}

// What the panels show, gathered from the engine in one place. Message thread
// only: it builds strings.
LcdState MasterpieceProcessor::lcdState() const {
  LcdState s;
  s.organName = model_.organName;
  s.temperament = temperamentName();
  s.pitchHz = masterPitchHz();
  s.transpose = transpose();
  s.stopsDrawn = static_cast<int>(engagedStops_.size());
  s.crescendoStep = std::max(0, crescendoStepShown());
  s.transpose = transpose();
  s.combinationSet = combinationSet_.empty() ? std::string("(default)") : combinationSet_;
  s.combination = combinationText();
  const auto [level, general] = combinationParts();
  s.combinationLevel = level;
  s.combinationGeneral = general;
  // Notices over every panel (#1656): a held quit or power-off button, then
  // a load under way.
  if (const int shown = powerShown_.load(std::memory_order_relaxed); shown >= 100) {
    s.notice = shown == 102 ? "Shutting down" : "Closing";
    s.noticeDetail = shown == 102 ? "Please wait" : "Goodbye";
  } else if (shown > 0) {
    s.notice = shown / 10 == 2 ? "Power off: hold" : "Quit: hold";
    s.noticeDetail = std::to_string(shown % 10) + (shown % 10 == 1 ? " second more" : " seconds more");
  } else if (organLoading()) {
    const int total = loadProgress_.total.load(std::memory_order_relaxed);
    const int done = loadProgress_.done.load(std::memory_order_relaxed);
    const auto phase = loadProgress_.phase.load(std::memory_order_relaxed);
    const bool samples = phase == LoadProgress::Phase::LoadingSamples || phase == LoadProgress::Phase::ReadingCache;
    s.notice = samples && total > 0 ? "Loading " + std::to_string(juce::jlimit(0, 100, done * 100 / total)) + "%"
                                    : std::string("Loading...");
    s.noticeDetail = loadingName();
  }
  return s;
}

void MasterpieceProcessor::applyLcdSetup() {
  lcd_.clear();
  if (!lcdSetup_.on) return;
  // The prefix, as hex bytes. Anything unparseable falls back to the reserved
  // non-commercial id: a typo leaves something on the wire to see.
  std::vector<uint8_t> header;
  for (const auto& tok : juce::StringArray::fromTokens(lcdSetup_.prefix, " ", ""))
    if (tok.isNotEmpty()) header.push_back(static_cast<uint8_t>(tok.getHexValue32() & 0xFF));
  if (!lcd_.setHeader(header)) lcd_.setHeader({0x7D});
  const auto lineFor = [](int item) {
    const LcdField byItem[] = {LcdField::Literal,     LcdField::OrganName,  LcdField::Temperament,
                               LcdField::PitchHz,     LcdField::Transpose,  LcdField::StopsDrawn,
                               LcdField::CrescendoStep, LcdField::CombinationSet, LcdField::Combination,
                               LcdField::Level,       LcdField::General};
    return LcdLine{byItem[juce::jlimit(1, static_cast<int>(std::size(byItem)), item) - 1], ""};
  };
  if (lcd_.hauptwerkFrame()) {
    // A Hauptwerk panel holds two lines of 16. Lines 1 and 2 go to the display
    // number, lines 3 and 4 to the next display, unless both are blank.
    for (int d = 0; d < 2; ++d) {
      const int a = lcdSetup_.lines[static_cast<size_t>(2 * d)], b = lcdSetup_.lines[static_cast<size_t>(2 * d + 1)];
      if (d == 1 && a <= 1 && b <= 1) break;
      LcdPanel p;
      p.hardwareId = juce::jlimit(0, 16383, lcdSetup_.displayNumber + d);
      p.lineWidth = 16;
      p.colour = juce::jlimit(0, 7, lcdSetup_.colour);
      p.lines = {lineFor(a), lineFor(b)};
      lcd_.addPanel(std::move(p));
    }
    return;
  }
  LcdPanel p;
  p.hardwareId = juce::jlimit(0, 127, lcdSetup_.displayNumber);
  p.lineWidth = lcdSetup_.width;
  for (int item : lcdSetup_.lines) p.lines.push_back(lineFor(item));
  lcd_.addPanel(std::move(p));
}

void MasterpieceProcessor::setLcdSetup(const LcdSetup& setup) {
  lcdSetup_ = setup;
  if (lcdSetup_.prefix.trim().isEmpty()) lcdSetup_.prefix = "7D";
  applyLcdSetup();
  refreshLcdPanels();
  writeGlobalFile();
}

void MasterpieceProcessor::clearLcdPanels() {
  if (lcd_.empty()) return;
  const auto blanks = lcd_.blankAll();
  const AudioLock audio(*this);
  if (midiOut_ == nullptr && !outgoingProbe) return;
  juce::MidiBuffer out;
  for (const auto& m : blanks) {
    logSysexOut(m);
    out.addEvent(m.data(), static_cast<int>(m.size()), 0);
  }
  sendOut(out);
  if (outgoingProbe) outgoingProbe(out);
}

int MasterpieceProcessor::pumpLcdPanels() {
  if (lcd_.empty() || (midiOut_ == nullptr && !virtualDisplays())) return 0;
  auto msgs = lcd_.update(lcdState());
  if (msgs.empty()) return 0;
  for (const auto& m : msgs) logSysexOut(m);
  {
    std::lock_guard<std::mutex> lk(lcdQueueLock_);
    for (auto& m : msgs) lcdQueue_.push_back(std::move(m));
  }
  return static_cast<int>(msgs.size());
}

// Each display message, in hex, while MIDI logging is on. Message thread.
void MasterpieceProcessor::logSysexOut(const std::vector<uint8_t>& bytes) const {
  if (!logMidi_.load(std::memory_order_acquire)) return;
  juce::String hex;
  for (uint8_t b : bytes) hex << juce::String::toHexString(b).paddedLeft('0', 2).toUpperCase() << " ";
  juce::Logger::writeToLog("midi: out sysex " + juce::String(static_cast<int>(bytes.size())) + " bytes: " + hex.trimEnd());
}

void MasterpieceProcessor::sendSysexOut(std::vector<uint8_t> bytes) {
  // A test's probe stands for an output (#1763).
  if (midiOut_ == nullptr && !virtualDisplays() && !outgoingProbe) return;
  logSysexOut(bytes);
  std::lock_guard<std::mutex> lk(lcdQueueLock_);
  lcdQueue_.push_back(std::move(bytes));
}

// The page turns asked for since the last block, into the outgoing stream:
// the one sender to the port, as the lamps and the LCD lines are.
void MasterpieceProcessor::emitScorePageTurns() {
  const int forward = scorePagesForward_.exchange(0, std::memory_order_acq_rel);
  const int back = scorePagesBack_.exchange(0, std::memory_order_acq_rel);
  if (forward == 0 && back == 0) return;
  scorePagesTurned_.fetch_add(forward + back, std::memory_order_acq_rel);
  if (midiOut_ == nullptr) return;
  const ScorePageMessage m = scorePageMessage();
  RawMidi raw[2];
  for (int i = 0; i < forward + back; ++i) {
    const int n = scorePageTurn(m, i < forward, raw);
    for (int k = 0; k < n; ++k) outgoing_.addEvent(raw[k].bytes, raw[k].size, 0);
  }
}

void MasterpieceProcessor::setScorePageMessage(const ScorePageMessage& m) {
  ScorePageMessage held = m;
  held.kind = juce::jlimit(0, 2, held.kind);
  held.channel = juce::jlimit(1, 16, held.channel);
  held.forward = juce::jlimit(0, 127, held.forward);
  held.back = juce::jlimit(0, 127, held.back);
  scorePage_.store(packScorePage(held), std::memory_order_release);
  writeGlobalFile();
}

int MasterpieceProcessor::stripIndexForTarget(int strip, Id levelId) const {
  switch (static_cast<LiveLevels::Strip>(strip)) {
    case LiveLevels::Strip::Rank: return liveRankIndexOf(levelId);
    case LiveLevels::Strip::Division: return liveDivisionIndexOf(levelId);
    case LiveLevels::Strip::Group:
    case LiveLevels::Strip::Pair:
    case LiveLevels::Strip::Mix: return static_cast<int>(levelId) - 1;
  }
  return -1;
}

void MasterpieceProcessor::toggleStripFromMidi(MidiTargetKind kind, Id targetId) {
  if (organLoading()) return;
  const int strip = stripTargetStrip(targetId);
  const auto s = static_cast<LiveLevels::Strip>(strip);
  const int index = stripIndexForTarget(strip, stripTargetLevelId(targetId));
  if (kind == MidiTargetKind::StripMute) liveLevels_.setMuted(s, index, !liveLevels_.muted(s, index));
  else liveLevels_.setSoloed(s, index, !liveLevels_.soloed(s, index));
}

void MasterpieceProcessor::setLiveLevelFromMidi(MidiTargetKind kind, Id targetId, int value) {
  switch (kind) {
    case MidiTargetKind::RankLevel: liveLevels_.setRank(liveRankIndexOf(targetId), value); break;
    case MidiTargetKind::DivisionLevel: liveLevels_.setDivision(liveDivisionIndexOf(targetId), value); break;
    case MidiTargetKind::GroupLevel: liveLevels_.setGroup(static_cast<int>(targetId) - 1, value); break;
    case MidiTargetKind::PairLevel: liveLevels_.setPair(static_cast<int>(targetId) - 1, value); break;
    case MidiTargetKind::MixLevel: liveLevels_.setMix(static_cast<int>(targetId) - 1, value); break;
    // Saved with the organ, as the Reverb tab's slider is.
    case MidiTargetKind::ReverbWet:
      convolver_.setMix(static_cast<float>(value) / 127.0f);
      markSettingsDirty();
      break;
    default: break;
  }
}

void MasterpieceProcessor::setVirtualDisplays(bool on) {
  if (virtualDisplays_.exchange(on, std::memory_order_acq_rel) == on || !on) return;
  // Every line again: the sends with the next block, the panels now.
  lampsAfterLoad_.store(true, std::memory_order_release);
  refreshLcdPanels();
}

void MasterpieceProcessor::setVirtualPanels(std::vector<int> ids) {
  for (int& id : ids) id = juce::jlimit(0, 16383, id);
  if (ids == virtualPanels_) return;
  virtualPanels_ = std::move(ids);
  markSettingsDirty();
}

bool MasterpieceProcessor::readLcdMessage(const uint8_t* data, int size, DisplayLine& out) {
  // F0 <prefix> 01 <id LSB> <id MSB> <colour> <32 characters> F7, read from
  // the end: the prefix is the player's, one byte or more.
  if (data == nullptr || size < 39 || data[0] != 0xF0 || data[size - 1] != 0xF7) return false;
  const int text = size - 33;
  if (data[text - 4] != 0x01) return false;
  for (int k = 1; k < size - 1; ++k)
    if (data[k] > 0x7F) return false;
  out.id = data[text - 3] | (data[text - 2] << 7);
  out.colour = data[text - 1];
  out.text.assign(reinterpret_cast<const char*>(data + text), 32);
  return true;
}

void MasterpieceProcessor::catchDisplays(const juce::MidiBuffer& out) {
  for (const auto meta : out) {
    DisplayLine line;
    if (!readLcdMessage(meta.data, meta.numBytes, line)) continue;
    const auto w = displayFifo_.write(1);
    if (w.blockSize1 + w.blockSize2 == 0) return;  // the window is behind: it takes the rest later
    auto& raw = displayRing_[static_cast<size_t>(w.blockSize1 > 0 ? w.startIndex1 : w.startIndex2)];
    raw.id = static_cast<uint16_t>(line.id);
    raw.colour = static_cast<uint8_t>(line.colour);
    std::memcpy(raw.text, line.text.data(), 32);
  }
}

std::vector<MasterpieceProcessor::DisplayLine> MasterpieceProcessor::takeDisplayLines() {
  std::vector<DisplayLine> lines;
  const auto r = displayFifo_.read(displayFifo_.getNumReady());
  auto take = [&](int start, int count) {
    for (int k = 0; k < count; ++k) {
      const auto& raw = displayRing_[static_cast<size_t>(start + k)];
      lines.push_back({raw.id, raw.colour, std::string(raw.text, 32)});
    }
  };
  take(r.startIndex1, r.blockSize1);
  take(r.startIndex2, r.blockSize2);
  return lines;
}

int MasterpieceProcessor::refreshLcdPanels() {
  // Drop what the displays are believed to show, then send the real state —
  // rather than rendering a blank state, which would make any line whose true
  // value matched the blank one look unchanged and stay unsent.
  lcd_.forgetDisplayed();
  return pumpLcdPanels();
}

Id MasterpieceProcessor::playerSwitchFor(Id switchId) const {
  const auto it = playerSwitch_.find(switchId);
  return it == playerSwitch_.end() ? switchId : it->second;
}

std::unordered_map<Id, float> MasterpieceProcessor::loadedShareOfStops() const {
  std::unordered_map<Id, float> shares;
  std::unordered_map<Id, std::pair<int, int>> ofRank;  // in, and all
  const auto count = [&](Id rankId) {
    const auto [it, isNew] = ofRank.try_emplace(rankId, 0, 0);
    if (!isNew) return it->second;
    const auto rank = model_.ranks.find(rankId);
    if (rank == model_.ranks.end()) return it->second;
    for (const Pipe& pipe : rank->second.pipes)
      for (const PipeLayer& layer : pipe.layers)
        for (const AttackSample& a : layer.attacks)
          if (const SampleBuffer* buf = samples_.describe(a.sample.sampleId)) {
            ++it->second.second;
            it->second.first += buf->here() ? 1 : 0;
          }
    return it->second;
  };
  for (const auto& [stopId, stop] : model_.stops) {
    const Id knob = stopKnobFor(stopId);
    if (knob == 0) continue;
    int in = 0, all = 0;
    const auto add = [&](Id rankId) {
      const auto n = count(rankId);
      in += n.first;
      all += n.second;
    };
    for (const Id rankId : stop.everyRank()) add(rankId);
    if (all > 0) shares[knob] = static_cast<float>(in) / static_cast<float>(all);
  }
  return shares;
}

Id MasterpieceProcessor::stopKnobFor(Id stopId) const {
  if (const auto knob = stopKnob_.find(stopId); knob != stopKnob_.end()) return knob->second;
  const auto s = model_.stops.find(stopId);
  if (s == model_.stops.end() || s->second.controllingSwitchId == 0) return 0;
  return playerSwitchFor(s->second.controllingSwitchId);
}

bool MasterpieceProcessor::canKeepOn(Id switchId) const {
  const auto it = model_.switches.find(midiSwitchFor(switchId));
  return it != model_.switches.end() && it->second.latching && !it->second.computed && it->first != setterSwitchId_ &&
         combinations_.combinationForSwitch(it->first) == 0 && consoleFunctions_.count(it->first) == 0;
}

void MasterpieceProcessor::setKeptOn(Id switchId, bool on) {
  const Id id = keepSwitchFor(switchId);
  if (on == (keptOn_.count(id) != 0) || (on && !canKeepOn(id))) return;
  if (on) keptOn_.insert(id);
  else keptOn_.erase(id);
  followKeptOn();
  if (on) setSwitchEngaged(id, true);
  markSettingsDirty();
}

// Which switches the pistons leave alone: the kept controls, their copies on
// other pages and the inner switches they work. Worked out before the lock.
void MasterpieceProcessor::followKeptOn() {
  std::unordered_set<Id> kept;
  if (!keptOn_.empty()) {
    // A file saved with a copy's number names the control all the same.
    std::set<Id> named;
    for (const Id id : keptOn_) named.insert(keepSwitchFor(id));
    keptOn_.swap(named);
    for (const auto& [id, sw] : model_.switches) {
      (void)sw;
      if (keptOn_.count(keepSwitchFor(playerSwitchFor(id))) != 0) kept.insert(id);
    }
    // A stop matched to its knob by name has a chain of its own (Friesach).
    for (const auto& [stopId, knob] : stopKnob_)
      if (keptOn_.count(keepSwitchFor(knob)) != 0)
        if (const auto s = model_.stops.find(stopId); s != model_.stops.end() && s->second.controllingSwitchId != 0)
          kept.insert(s->second.controllingSwitchId);
  }
  const AudioLock audio(*this);
  keptSwitches_.swap(kept);
  player_.setKeptOn([this](const PlayerCombinations::Element& e) {
    if (keptSwitches_.empty()) return false;
    return keptSwitches_.count(e.kind == PlayerCombinations::ElementKind::Stop ? stopKnobFor(e.id) : e.id) != 0;
  });
}

// The knob that shows a stop drawn while its call keeps it silent. 0 for a stop
// its own switch draws, and for one of two takes on the same knob: of those,
// the take that speaks is the drawn one.
Id MasterpieceProcessor::waitingKnobFor(Id stopId) const {
  const auto s = model_.stops.find(stopId);
  if (s == model_.stops.end() || s->second.controllingSwitchId == 0 || knobTwins_.count(stopId) != 0) return 0;
  const Id knob = stopKnobFor(stopId);
  return knob == s->second.controllingSwitchId ? 0 : knob;
}

bool MasterpieceProcessor::stopOut(Id stopId) const {
  if (stopEngaged(stopId)) return true;
  const Id knob = waitingKnobFor(stopId);
  return knob != 0 && switchEngaged(knob);
}

bool MasterpieceProcessor::shownStopOut(Id stopId) const {
  if (shownStopEngaged(stopId)) return true;
  const Id knob = waitingKnobFor(stopId);
  return knob != 0 && shownSwitchEngaged(knob);
}

bool MasterpieceProcessor::firePiston(Id switchId) {
  const Id comboId = combinations_.combinationForSwitch(switchId);
  if (comboId == 0) return false;
  // GrandOrgue's own General Cancel is its setter's, the same control as the
  // Combinations window's GC (#248): the same cancel, the keyboards put back
  // when that option is on. An organ that defines its own GC keeps it.
  if (switchId == static_cast<Id>(kGrandOrgueGeneralCancelSwitch))
    if (const auto c = model_.combinations.find(comboId);
        c != model_.combinations.end() && c->second.name == "General cancel") {
      pressGeneralCancel();
      return true;
    }
  // Capture reads the RESOLVED state, because that is what the player can see
  // and hear; the base state would miss a stop pulled by a coupler or by
  // another piston.
  const bool storing = combinations_.captureMode();
  fireCombination(comboId);
  if (storing) afterPistonStore();
  return true;
}

void MasterpieceProcessor::afterPistonStore() {
  // Set lets go after a piston has stored, when the player asked for it
  // (#130), wherever the piston was pressed: the console, MIDI, the control
  // API, the combinations window or the player's stepper (#591).
  if (setOffAfterStore_.load(std::memory_order_relaxed)) setCaptureMode(false);
}

void MasterpieceProcessor::setSwitchEngaged(Id switchId, bool engaged) {
  const AudioLock audio(*this);
  // The couplers' inputs this move reaches are moved after it, not inside it.
  const CoupledScope coupled(*this);
  if (net().engaged(switchId) == engaged) return; // no edge, no noise
  if (!applyingPistons_) {
    const auto own = registrationSwitches_.find(switchId);
    if (own != registrationSwitches_.end()) player_.registrationMoved(own->second);
  }

  // The organ's own setter. Holding it turns every piston press into a
  // capture, which is how a console works and how a player expects it to.
  if (switchId == setterSwitchId_ && setterSwitchId_ != 0)
    combinations_.setCaptureMode(engaged && !settingsLock_.combinationsClosed());

  // Set what the player set, then let the organ's own wiring decide what that
  // means. On a wired console the two are different switches: Lemmer's "Pedaal
  // koppel" is 1006 and every key action that reads it looks at 10101.
  // The event network reports these moves to the sink as well: they are
  // followed below from lastChanges(), so the sink's copies are dropped.
  const size_t movesBefore = networkMoves_.size();
  net().set(switchId, engaged);
  if (networkMoves_.size() > movesBefore) networkMoves_.resize(movesBefore);
  // A knob the player moves while the organ's start-up runs stays there.
  if (!organMovesSwitch_)
    for (auto& hold : startHolds_) hold.on = net().engaged(hold.switchId);
  markRememberedStateMoved();
  // The setter and the pistons the wiring moved. Klais Szikszo draws its own
  // Set, GC and cancels, each linked to the organ's real switch (Set 12, GC
  // 100, the cancels 200-500): pressing the drawn one moves the real one
  // through the network, and only the switch pressed was ever looked at, so
  // they did nothing (#248). Collected now, fired below: firing changes
  // switches, and the list is the network's own.
  std::array<Id, 8> wiredPistons{};
  size_t wiredCount = 0;
  for (const auto& [movedId, nowEngaged] : net().lastChanges()) {
    if (movedId == switchId) continue;
    if (movedId == setterSwitchId_ && setterSwitchId_ != 0)
      combinations_.setCaptureMode(nowEngaged && !settingsLock_.combinationsClosed());
    else if (nowEngaged && wiredCount < wiredPistons.size() &&
             (combinations_.combinationForSwitch(movedId) != 0 || consoleFunctions_.count(movedId) != 0))
      wiredPistons[wiredCount++] = movedId;
  }
  const bool swapsRanks = !alternateStopsBySwitch_.empty();
  if (swapsRanks) previousSwitches_ = engagedSwitches_;
  const bool keysHeld = !soundingNotes_.empty();
  if (keysHeld) heldFlowBefore_ = engagedSwitches_;
  followEngaged();
  // A coupler drawn or pushed in while keys are down reaches, or stops
  // reaching, the divisions it couples at once, as on a console with
  // electric action (#131). Only what the switch changed moves. Unless the
  // player has asked for held notes to be left alone.
  if (keysHeld && !stopsLeaveHeldNotes()) reflowHeldNotes();
  // A switch that swaps a stop's rank for its alternate -- a tremulant whose
  // pipes were also recorded with it running -- re-sounds the notes held on
  // those stops, when the organ asks for that: what was sounding lets go and
  // the other rank's pipes speak. Unless the player has asked for held notes
  // to be left alone: then only the keys pressed afterwards play the other
  // rank. The notes held through division inputs change too: on Ashton and
  // Buckeburg the keys play every division through them, and the tremulant
  // reached only the keys pressed after it (#1116).
  if (swapsRanks && (!soundingNotes_.empty() || !divisionInputNotes_.empty()) && !stopsLeaveHeldNotes())
    for (const auto& [movedId, nowEngaged] : net().lastChanges()) {
      (void)nowEngaged;
      const auto alt = alternateStopsBySwitch_.find(movedId);
      if (alt == alternateStopsBySwitch_.end()) continue;
      stopSetScratch_.clear();
      for (Id s : alt->second)
        if (engagedStops_.count(s) != 0) stopSetScratch_.insert(s);
      if (stopSetScratch_.empty()) continue;
      for (const auto& [key, held] : soundingNotes_) {
        (void)key;
        expandScratch_.clear();
        couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote,
                             static_cast<float>(held.velocity) / 127.0f,
                             previousSwitches_, keyFlow_, expandScratch_, held.extreme);
        for (const ExpandedNote& reached : expandScratch_)
          for (const auto& rp : resolvePipes(model_, reached.divisionId, reached.midiNote,
                                             stopSetScratch_, &previousSwitches_))
            voices_.noteOffPipe(held.id, rp.pipeId, NoteRelease{});
        startVoicesForKey(held.keyboard, held.midiNote, held.velocity, held.id,
                          stopSetScratch_, held.extreme);
      }
      for (const auto& [inputSwitch, noteId] : divisionInputNotes_) {
        const auto [division, note] = divisionInputBySwitch_.at(inputSwitch);
        divisionInputScratch_.clear();
        resolvePipesInto(model_, division, note, stopSetScratch_, &previousSwitches_, divisionInputScratch_);
        for (const auto& rp : divisionInputScratch_) voices_.noteOffPipe(noteId, rp.pipeId, NoteRelease{});
        divisionInputScratch_.clear();
        resolvePipesInto(model_, division, note, stopSetScratch_, &engagedSwitches_, divisionInputScratch_);
        for (const auto& rp : divisionInputScratch_)
          if (rp.pipe != nullptr) startPipeLayers(*rp.pipe, rp.rankId, note, palletVelocity_, noteId);
      }
    }

  // Every switch whose RESOLVED state moved — which on a wired console is
  // usually more than the one clicked.
  for (const auto& [movedId, nowEngaged] : net().lastChanges()) followSwitch(movedId, nowEngaged);

  // A piston fires on the way in, never on the way out, and then lets itself
  // out again: it is a button, not a drawstop, and leaving it latched would
  // make the second press do nothing.
  if (engaged && (firePiston(switchId) || fireConsoleFunction(switchId))) {
    const auto sw = model_.switches.find(switchId);
    const bool momentary = sw == model_.switches.end() || !sw->second.latching;
    if (momentary) setSwitchEngaged(switchId, false);
  }
  // A piston reached through the wiring fires as if pressed; the button that
  // drives it lets it out again when released.
  for (size_t i = 0; i < wiredCount; ++i)
    if (!firePiston(wiredPistons[i])) fireConsoleFunction(wiredPistons[i]);
}

// What follows a switch that moved, whoever moved it: the stops it draws, its
// lamp, its noise, and on the legacy network the pallets and division inputs
// it opens (the event network plays those itself).
void MasterpieceProcessor::followSwitch(Id movedId, bool nowEngaged) {
  // Every stop the moved switch controls, and every stop it STANDS for
  // whether or not the wiring reaches it: on Friesach the knob and the
  // stop's own switch are separate chains, so the knob moves alone and
  // this is the only thing that draws the stop with it. Each is drawn while
  // any of its switches is engaged.
  auto follow = [this](Id stopId) {
    if (stopSourcesEngaged(stopId)) engagedStops_.insert(stopId);
    else engagedStops_.erase(stopId);
    shownStale_ = shownStopsStale_ = true;
  };
  if (const auto stopIt = stopBySwitch_.find(movedId); stopIt != stopBySwitch_.end()) {
    for (Id stopId : stopIt->second) follow(stopId);
    stopsChanged_.store(true, std::memory_order_release);
  }
  if (const auto stoodFor = stopsBySwitch_.find(movedId);
      stoodFor != stopsBySwitch_.end())
    for (Id stopId : stoodFor->second) follow(stopId);

  // Reflect the change on the physical console, if the player wants that.
  // A switch with sends of its own is lit by those, every block.
  if (midiFeedback_ && (midiOut_ != nullptr || outgoingProbe) &&
      !midiMap_.hasSends(MidiTargetKind::Switch, movedId)) {
    // To every button it is learned on, each on its own console where the
    // port is known. Two rows of one button, one for on and one for off,
    // stand together in the list: its lamp is sent once.
    const MidiSource* last = nullptr;
    for (const auto& b : midiMap_.bindings()) {
      if (b.targetKind != MidiTargetKind::Switch || b.targetId != movedId) continue;
      if (last == nullptr || !(*last == b.source)) echoLamp(b.source, nowEngaged);
      last = &b.source;
    }
  }

  // The mechanical sound belongs to the switch that actually moved.
  triggerNoiseFor(movedId, nowEngaged);
  // A crescendo page's cell: what its step recalls from now on (#1171), on
  // either network.
  if (combinations_.memoryMoved(movedId, nowEngaged)) combinationsDirty_.store(true, std::memory_order_release);
  if (eventMode()) return;
  palletMoved(movedId, nowEngaged);
  divisionInputMoved(movedId, nowEngaged);
}

// The moves the event network made on its own -- a stage switch a control
// swept past, a key's or a division input's switch, a wire from either --
// followed as setSwitchEngaged() follows the moves a player makes, pistons
// reached through the wiring included.
void MasterpieceProcessor::drainNetworkMoves() {
  if (networkMoves_.empty()) return;
  followEngaged();
  for (size_t i = 0; i < networkMoves_.size(); ++i) {
    const auto [movedId, nowEngaged] = networkMoves_[i];
    followSwitch(movedId, nowEngaged);
    if (nowEngaged && (combinations_.combinationForSwitch(movedId) != 0 || consoleFunctions_.count(movedId) != 0))
      if (!firePiston(movedId)) fireConsoleFunction(movedId);
  }
  networkMoves_.clear();
  followEngaged();
}

void MasterpieceProcessor::NetworkSink::switchMoved(Id switchId, bool engaged, double) {
  if (owner->networkMoves_.size() < owner->networkMoves_.capacity())
    owner->networkMoves_.emplace_back(switchId, engaged);
  else
    ++owner->networkMovesDropped_;
}

void MasterpieceProcessor::NetworkSink::pipeMoved(Id rankId, Id pipeId, bool on, double, const Pipe* pipe) {
  // Nothing sounds while the organ loads; replaySounding() starts what is
  // speaking once it is live.
  if (pipe == nullptr || !owner->palletsLive_.load(std::memory_order_acquire)) return;
  const uint64_t noteId = networkNoteId(rankId, pipeId);
  // A keyed pipe a stop change moves while keys are down: left as it is when
  // stop changes leave the held notes alone. A pipe on a pallet -- a noise a
  // switch sounds -- follows its switch as ever.
  if (!owner->keyMoves_ && !owner->keysPending_ && pipe->palletSwitchId == 0 && owner->stopsLeaveHeldNotes() &&
      !owner->eventKeys_.empty()) {
    if (!on && owner->eventSounding_.contains(noteId) && owner->heldOrphans_.count(noteId) == 0) {
      std::vector<std::pair<Id, int>> held;
      for (const auto& [key, k] : owner->eventKeys_)
        if (std::find(held.begin(), held.end(), k) == held.end()) held.push_back(k);
      owner->heldOrphans_.emplace(noteId, std::make_pair(pipeId, std::move(held)));
    }
    return;
  }
  if (on) {
    // Sounding already, kept by a key that is still down: it goes on.
    if (owner->heldOrphans_.erase(noteId) != 0) return;
    owner->eventSounding_.insert(noteId);
    owner->startPipeLayers(*pipe, rankId, pipe->midiNote, owner->palletVelocity_, noteId);
  } else {
    if (owner->heldOrphans_.count(noteId) != 0) return;
    if (!owner->eventSounding_.erase(noteId)) return;
    NoteRelease rel;
    rel.velocity = owner->palletVelocity_;
    owner->voices_.noteOffPipe(noteId, pipeId, rel);
  }
}

void MasterpieceProcessor::keyMoved(Id keyboard, int note, bool down) {
  if (keysPending_ && (eventOffset_ != pendingOffset_ || palletVelocity_ != pendingVelocity_)) flushKeys();
  if (keyBatch_) {
    keysPending_ = true;
    pendingOffset_ = eventOffset_;
    pendingVelocity_ = palletVelocity_;
  }
  keyMoves_ = true;
  if (down)
    net().keyDown(keyboard, note, palletVelocity_);
  else
    net().keyUp(keyboard, note);
  keyMoves_ = false;
  if (down || heldOrphans_.empty()) return;
  for (auto& [id, orphan] : heldOrphans_) {
    auto& keys = orphan.second;
    keys.erase(std::remove(keys.begin(), keys.end(), std::make_pair(keyboard, note)), keys.end());
  }
  releaseHeldOrphans(false);
}

void MasterpieceProcessor::releaseHeldOrphans(bool all) {
  for (auto it = heldOrphans_.begin(); it != heldOrphans_.end();) {
    if (!all && !it->second.second.empty()) {
      ++it;
      continue;
    }
    const uint64_t noteId = it->first;
    const Id pipeId = it->second.first;
    it = heldOrphans_.erase(it);
    eventSounding_.erase(noteId);
    NoteRelease rel;
    rel.velocity = palletVelocity_;
    voices_.noteOffPipe(noteId, pipeId, rel);
  }
}

void MasterpieceProcessor::NetworkSink::divisionNote(Id divisionId, int midiNote, bool on, double) {
  if (!owner->hasKeyNoises_ || !owner->palletsLive_.load(std::memory_order_acquire)) return;
  owner->playKeyNoises(static_cast<int>(divisionId), midiNote,
                       on ? StopRankEntry::kOnEngage : StopRankEntry::kOnDisengage, owner->palletVelocity_);
}

bool MasterpieceProcessor::fireConsoleFunction(Id switchId) {
  const auto it = consoleFunctions_.find(switchId);
  if (it == consoleFunctions_.end()) return false;
  switch (it->second) {
    case kAsgnSequencerNext: stepperNext(); break;
    case kAsgnSequencerPrevious: stepperPrev(); break;
    case kAsgnGeneralCancel: pressGeneralCancel(); break;
    default: return false;
  }
  return true;
}

namespace {
// A set name becomes part of a file name, so it has to survive being one.
// Anything a filesystem might object to becomes an underscore rather than an
// error: the player is naming a registration, not a path, and "Bach: Advent"
// should not be a failure.
std::string sanitiseSetName(const std::string& name) {
  std::string out;
  out.reserve(name.size());
  for (char c : name) {
    const unsigned char u = static_cast<unsigned char>(c);
    out.push_back(u < 0x20 || c == '/' || c == '\\' || c == ':' || c == '*' ||
                          c == '?' || c == '"' || c == '<' || c == '>' ||
                          c == '|'
                      ? '_'
                      : c);
  }
  // Trailing dots and spaces are legal in the name a player types and illegal
  // at the end of a Windows file name.
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  return out;
}

// The default set keeps the plain extension it has always had, so an organ
// that never uses sets is untouched by this feature existing.
juce::String setExtension(const std::string& setName) {
  const std::string clean = sanitiseSetName(setName);
  return clean.empty() ? juce::String(".mpcomb")
                       : juce::String("." + clean + ".mpcomb");
}
}  // namespace

juce::File MasterpieceProcessor::combinationFileFor(const juce::File& odf) const {
  return organFile(odf, "combinations", setExtension(combinationSet_));
}

std::vector<std::string> MasterpieceProcessor::combinationSets() const {
  std::vector<std::string> out;
  const auto base = organFileForSaving("combinations", ".mpcomb");
  if (base.getFullPathName().isEmpty()) return out;

  const juce::String key = base.getFileNameWithoutExtension();
  for (const auto& f : base.getParentDirectory().findChildFiles(
           juce::File::findFiles, false, key + "*.mpcomb")) {
    // "<key>.mpcomb" is the default set; "<key>.<name>.mpcomb" is a named one.
    juce::String rest = f.getFileName().substring(key.length());
    rest = rest.dropLastCharacters(juce::String(".mpcomb").length());
    // Organ 1200's files begin as organ 12's do; they are no sets of it.
    if (rest.isNotEmpty() && !rest.startsWithChar('.')) continue;
    out.push_back(rest.substring(1).toStdString());
  }
  std::sort(out.begin(), out.end());
  return out;
}

bool MasterpieceProcessor::switchCombinationSet(const std::string& name) {
  // Set lets go, the organ's own drawn one with it: the next piston recalls
  // from the set just opened.
  if (captureMode()) setCaptureMode(false);
  // Save first. Switching away from unsaved registrations and silently losing
  // them is the one thing this must not do.
  combinationsDirty_.store(false, std::memory_order_release);
  saveCombinations();
  combinationSet_ = sanitiseSetName(name);
  // The new set is read beside the one in use and takes its place at once: a
  // piston pressed on the console meanwhile fires on the audio thread. It
  // starts from what the ORGAN declares, so a set that defines fewer
  // combinations than the last one leaves no stragglers from it.
  CombinationSystem organs;
  organs.reset(model_);
  PlayerCombinations players = player_.emptyTwin();
  const bool ok = readCombinations(organs, players);
  {
    const AudioLock audio(*this);
    players.replaces(player_);
    std::swap(combinations_, organs);
    std::swap(player_, players);
  }
  applySharedPistonCounts();
  showCombinationMemory();
  return ok;
}

std::optional<std::string> MasterpieceProcessor::combinationSetCalled(const std::string& name) const {
  const std::string clean = sanitiseSetName(name);
  if (clean.empty()) return {};
  const auto sets = combinationSets();
  if (std::find(sets.begin(), sets.end(), clean) != sets.end()) return clean;
  // "advent" opens the file of "Advent" on Windows and on a Mac.
  if (!juce::File::areFileNamesCaseSensitive())
    for (const auto& set : sets)
      if (juce::String(set).equalsIgnoreCase(juce::String(clean))) return set;
  return {};
}

bool MasterpieceProcessor::saveCombinationSetAs(const std::string& name) {
  const std::string clean = combinationSetCalled(name).value_or(sanitiseSetName(name));
  // Dots and spaces alone are no name: the empty one is the default set's.
  if (clean.empty()) return false;
  if (clean != combinationSet_ && !copyCombinationSetTo(clean)) return false;
  switchCombinationSet(clean);
  return true;
}

bool MasterpieceProcessor::copyCombinationSetTo(const std::string& name) const {
  if (savesHeld()) return false;
  const std::string clean = sanitiseSetName(name);
  if (clean.empty() || clean == sanitiseSetName(combinationSet_)) return false;  // no name, or itself
  const auto f = organFileForSaving("combinations", setExtension(clean));
  if (f.getFullPathName().isEmpty()) return false;
  f.getParentDirectory().createDirectory();
  return mp::writeTextFile(f, juce::String(combinationFileText()));
}

bool MasterpieceProcessor::deleteCombinationSet(const std::string& name) const {
  const std::string clean = sanitiseSetName(name);
  // The default set is the organ's registrations, not a set someone made, so
  // there is no "delete" that leaves the organ in a sane state.
  if (clean.empty()) return false;
  const auto f = organFileForSaving("combinations", setExtension(clean));
  return !f.getFullPathName().isEmpty() && f.existsAsFile() && f.deleteFile();
}

// One file per set holds both kinds of piston: the organ's own, in
// CombinationSystem's form, and the player's, each line prefixed "player ".
// Files written before the player's pistons existed have no such lines and
// read exactly as they did.
std::string MasterpieceProcessor::combinationFileText() const {
  std::string text = combinations_.toText();
  text += "# The player's own pistons\n";
  std::istringstream in(player_.toText());
  std::string line;
  while (std::getline(in, line))
    if (!line.empty()) text += "player " + line + "\n";
  return text;
}

bool MasterpieceProcessor::saveCombinations() const {
  if (savesHeld()) return false;
  const auto f = organFileForSaving("combinations", setExtension(combinationSet_));
  if (f.getFullPathName().isEmpty()) return false;
  f.getParentDirectory().createDirectory();
  return mp::writeTextFile(f, juce::String(combinationFileText()));
}

bool MasterpieceProcessor::saveCombinationsIfDirty() {
  if (!combinationsDirty_.exchange(false, std::memory_order_acq_rel))
    return false;
  return saveCombinations();
}

int MasterpieceProcessor::soundingTonePipes() const {
  int n = 0;
  voices_.forEachSounding([&](Id pipeId) {
    const auto r = rankOfPipe_.find(pipeId);
    if (r == rankOfPipe_.end()) return;
    const auto rank = model_.ranks.find(r->second);
    if (rank != model_.ranks.end() && !rank->second.isNoise && !rank->second.noiseEffect) ++n;
  });
  return n;
}

void MasterpieceProcessor::showCombinationMemory() {
  // The cells of a crescendo page show what its steps hold: the organ's own
  // program, or the player's saved one (#1171, #1274).
  std::vector<CombinationSystem::Change> cells;
  combinations_.memoryStates(cells);
  if (cells.empty()) return;
  const AudioLock audio(*this);
  for (const auto& c : cells) setSwitchEngaged(c.switchId, c.engage);
}

bool MasterpieceProcessor::loadCombinations() {
  const bool ok = readCombinations();
  // Counts kept for every organ win over the organ's own (#1509).
  applySharedPistonCounts();
  showCombinationMemory();
  return ok;
}

bool MasterpieceProcessor::readCombinations() { return readCombinations(combinations_, player_); }

bool MasterpieceProcessor::readCombinations(CombinationSystem& organs, PlayerCombinations& players) const {
  const auto f = combinationFileFor(loadedOdf_);
  if (f.getFullPathName().isEmpty() || !f.existsAsFile()) return false;
  std::istringstream in(f.loadFileAsString().toStdString());
  std::string organ, player, line;
  const std::string prefix = "player ";
  while (std::getline(in, line)) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
    if (line.compare(0, prefix.size(), prefix) == 0)
      player += line.substr(prefix.size()) + "\n";
    else
      organ += line + "\n";
  }
  const bool organOk = organs.fromText(organ);
  const bool playerOk = players.fromText(player);
  return organOk && playerOk;
}

void MasterpieceProcessor::buildPalletIndex() {
  palletPipes_.clear();
  keySwitchByKey_.clear();
  heldKeySwitches_.clear();
  heldKeySwitchOrigin_.clear();
  palletNotes_.clear();
  divisionInputNotes_.clear();
  // The last organ's numbers mean other switches here.
  keySwitchIds_.clear();

  std::unordered_set<Id> viaStops;
  for (const auto& [stopId, stop] : model_.stops) {
    (void)stopId;
    for (const StopRankEntry& e : stop.ranks) {
      viaStops.insert(e.rankId);
      if (e.alternateRankId != 0) viaStops.insert(e.alternateRankId);
    }
  }
  for (const auto& [rankId, rank] : model_.ranks) {
    if (viaStops.count(rankId) != 0) continue;
    // A noise the Noise table already triggers has its own path.
    if (rank.isNoise && rank.noiseTriggerSwitchId != 0) continue;
    for (const Pipe& pipe : rank.pipes)
      if (pipe.palletSwitchId != 0 && !pipe.layers.empty())
        palletPipes_[pipe.palletSwitchId].emplace_back(rankId, &pipe);
  }
  if (palletPipes_.empty()) return; // nothing to open: keys stay plain keys

  indexKeySwitches();
  palletNotes_.reserve(palletPipes_.size());
}

// The switch each key works. A manual drawn twice can give its keys two: the
// higher number counts, as in the event network.
void MasterpieceProcessor::indexKeySwitches() {
  keySwitchByKey_.clear();
  keySwitchIds_.clear();
  for (const auto& [switchId, key] : model_.keyboardKeys) {
    Id& at = keySwitchByKey_[static_cast<int>(key.keyboardId) * 256 + key.midiNote];
    at = std::max(at, switchId);
    keySwitchIds_.insert(switchId);
  }
  heldKeySwitches_.reserve(256);
}

void MasterpieceProcessor::buildCouplerInputs() {
  coupledInput_.clear();
  coupledHeld_.clear();
  coupledPending_.clear();
  coupledDepth_ = 0;
  coupledFlushing_ = false;
  // The engine's own switches, well above the ids an organ uses, so they
  // never clash with the organ's own.
  nextCoupledSwitch_ = kCoupledSwitchBase;
  if (model_.divisionInputs.empty()) return;

  // The divisions with a stop that names a rank: there the stop-to-rank walk
  // reaches the pipes, as it always has.
  std::unordered_set<Id> ranked;
  for (const auto& [stopId, stop] : model_.stops)
    if (!stop.ranks.empty()) ranked.insert(stop.divisionId);

  // What a key closes through the switches: the first division inputs it
  // reaches, and the conditions on the way. A coupler to a keyboard plays what
  // that keyboard's keys play (below).
  using Condition = std::pair<Id, bool>;  // a linkage's condition switch, and the sense it is live in
  struct KeyPath {
    Id input = 0;
    std::vector<Condition> conditions;
  };
  std::unordered_map<Id, std::vector<KeyPath>> pathsOfKey;
  {
    struct Hop {
      Id dest = 0;
      Condition condition{0, true};
    };
    std::unordered_map<Id, std::vector<Hop>> feeds;
    for (const auto& l : model_.switchLinkages)
      if (l.sourceSwitchId != l.destSwitchId)
        feeds[l.sourceSwitchId].push_back({l.destSwitchId, {l.conditionSwitchId, l.conditionWhenEngaged}});
    std::unordered_set<Id> inputs;
    for (const auto& in : model_.divisionInputs)
      if (in.switchId != 0) inputs.insert(in.switchId);
    for (const auto& [keySwitch, key] : model_.keyboardKeys) {
      (void)key;
      std::vector<std::pair<Id, std::vector<Condition>>> todo{{keySwitch, {}}};
      std::unordered_set<Id> seen{keySwitch};
      while (!todo.empty() && seen.size() < 4096) {
        auto [at, onWay] = std::move(todo.back());
        todo.pop_back();
        const auto next = feeds.find(at);
        if (next == feeds.end()) continue;
        for (const Hop& h : next->second) {
          if (!seen.insert(h.dest).second) continue;
          auto conditions = onWay;
          if (h.condition.first != 0) conditions.push_back(h.condition);
          // The first input reached closes the rest of the way itself.
          if (inputs.count(h.dest) != 0)
            pathsOfKey[keySwitch].push_back({h.dest, std::move(conditions)});
          else
            todo.emplace_back(h.dest, std::move(conditions));
        }
      }
    }
  }
  // A division played through its inputs alone (#1228): its keys come by a
  // plain key action, not by key switches, and its inputs lead through the
  // wiring to pallets. Barritt's Sherborne plays every pipe so: the key's
  // input, through the stop's node and a delay of its own, opens the pipe's
  // pallet; the stops name only their action noises. Nothing pressed those
  // inputs, and only the noises sounded. The key now closes the division's
  // input as a coupler does.
  std::unordered_set<Id>& inputOnly = inputOnlyDivisions_;
  inputOnly.clear();
  {
    // Only the pallets of pipes that sound the organ's tone. Friesach's inputs
    // lead to the pallets of its key noises (#967) while its stops name the
    // ranks: taken as played through its inputs, its couplers pressed those
    // inputs alone, and only the noises sounded (#1272).
    std::unordered_set<Id> pallets;
    for (const auto& [rankId, rank] : model_.ranks) {
      if (rank.isNoise || rank.noiseEffect) continue;
      for (const Pipe& pipe : rank.pipes)
        if (pipe.palletSwitchId != 0) pallets.insert(pipe.palletSwitchId);
    }
    if (!pallets.empty()) {
      std::unordered_map<Id, std::vector<Id>> next;
      for (const auto& l : model_.switchLinkages)
        if (l.sourceSwitchId != l.destSwitchId) next[l.sourceSwitchId].push_back(l.destSwitchId);
      std::unordered_map<Id, std::vector<Id>> inputsOf;
      for (const auto& in : model_.divisionInputs)
        if (in.switchId != 0) inputsOf[in.divisionId].push_back(in.switchId);
      for (const auto& [division, inputs] : inputsOf) {
        std::unordered_set<Id> seen(inputs.begin(), inputs.end());
        std::vector<Id> todo(inputs.begin(), inputs.end());
        bool reaches = false;
        while (!todo.empty() && !reaches && seen.size() < 8192) {
          const Id at = todo.back();
          todo.pop_back();
          if (pallets.count(at) != 0) {
            reaches = true;
            break;
          }
          if (const auto n = next.find(at); n != next.end())
            for (Id to : n->second)
              if (seen.insert(to).second) todo.push_back(to);
        }
        if (reaches) inputOnly.insert(division);
      }
    }
  }
  std::unordered_set<Id> keyedKeyboards;
  for (const auto& [switchId, key] : model_.keyboardKeys) keyedKeyboards.insert(key.keyboardId);

  struct ThroughKeyboard {
    Id coupler = 0;
    Id keyboard = 0;
    std::vector<Id> divisions;  // the divisions the coupler's own inputs open
  };
  std::vector<ThroughKeyboard> throughKeyboards;

  std::vector<Id> reached;
  for (const KeyAction& a : model_.keyActions) {
    if (a.conditionSwitchId == 0) {
      if (!a.destIsKeyboard && a.destDivision != 0 && inputOnly.count(static_cast<Id>(a.destDivision)) != 0 &&
          keyedKeyboards.count(static_cast<Id>(a.sourceKeyboard)) == 0)
        addCoupledInputs(0, static_cast<Id>(a.destDivision), true);
      continue;
    }
    // A division the coupler reaches: the division's own input switch for
    // that note is what carries the note into its pipework. A coupler to a
    // keyboard reaches the division that keyboard plays, and the ones its
    // plain key flow carries on to: on an organ wired through its switches
    // that keyboard's keys are not pressed, so its inputs are the way in
    // there as well (#565).
    reached.clear();
    if (a.destIsKeyboard) {
      if (a.destKeyboard != 0) reached = couplers_.divisionsThrough(static_cast<Id>(a.destKeyboard));
    } else if (a.destDivision != 0) {
      reached.push_back(static_cast<Id>(a.destDivision));
    }
    for (const Id division : reached)
      addCoupledInputs(static_cast<Id>(a.conditionSwitchId), division,
                       ranked.count(division) == 0 || inputOnly.count(division) != 0);
    if (a.destIsKeyboard && a.destKeyboard != 0)
      throughKeyboards.push_back(
          {static_cast<Id>(a.conditionSwitchId), static_cast<Id>(a.destKeyboard), reached});
  }

  // A coupler to a keyboard plays what that keyboard's keys play. On a set
  // wired through its switches they reach more than the keyboard's own
  // division: Caen's G.O. keys feed the G.O. and, beside it, the division of
  // its reeds (#1067). The inputs above open only the divisions
  // divisionsThrough() names, the keyboard's own, so the tirasse G.O. brought
  // the pedal the foundations and never the reeds (#1199). The coupled input
  // that opens the keyboard's own division for a key now opens the other
  // divisions that key reaches as well, behind the conditions that set them
  // apart from the keyboard's own: an appel d'anches on the way from the key
  // to the reeds still decides, and a condition all of the key's ways share is
  // the coupler's to pass, as it is for the keyboard's own division.
  if (!throughKeyboards.empty() && !pathsOfKey.empty()) {
    std::unordered_map<Id, std::pair<Id, int>> inputAt;  // input switch -> division, note
    for (const auto& in : model_.divisionInputs)
      if (in.switchId != 0)
        inputAt.emplace(in.switchId, std::make_pair(static_cast<Id>(in.divisionId), in.midiNote));
    std::set<std::pair<Id, Id>> wired;
    for (const ThroughKeyboard& t : throughKeyboards) {
      auto opened = [&t](Id division) {
        return std::find(t.divisions.begin(), t.divisions.end(), division) != t.divisions.end();
      };
      for (const auto& [keySwitch, key] : model_.keyboardKeys) {
        if (static_cast<Id>(key.keyboardId) != t.keyboard) continue;
        const auto paths = pathsOfKey.find(keySwitch);
        if (paths == pathsOfKey.end()) continue;
        // The coupled input this key's note closes already.
        const KeyPath* own = nullptr;
        Id ownSwitch = 0;
        for (const KeyPath& p : paths->second) {
          const auto at = inputAt.find(p.input);
          if (at == inputAt.end() || !opened(at->second.first)) continue;
          const auto ci =
              coupledInput_.find(CoupledInputKey{t.coupler, at->second.first, at->second.second});
          if (ci == coupledInput_.end() || ci->second.input != p.input) continue;
          own = &p;
          ownSwitch = ci->second.own;
          break;
        }
        if (own == nullptr) continue;
        for (const KeyPath& p : paths->second) {
          const auto at = inputAt.find(p.input);
          if (at == inputAt.end() || opened(at->second.first)) continue;
          if (!wired.insert({ownSwitch, p.input}).second) continue;
          std::vector<Condition> apart;
          for (const Condition& c : p.conditions)
            if (std::find(own->conditions.begin(), own->conditions.end(), c) == own->conditions.end())
              apart.push_back(c);
          // A linkage has room for one condition: more go through switches of
          // the engine's own, one linkage each.
          Id from = ownSwitch;
          const size_t hops = std::max<size_t>(apart.size(), 1);
          for (size_t i = 0; i < hops; ++i) {
            Id to = p.input;
            if (i + 1 < hops) {
              to = nextCoupledSwitch_++;
              Switch sw;
              sw.switchId = to;
              sw.name = "coupled input";
              sw.latching = false;
              sw.clickable = false;
              model_.switches[to] = sw;
            }
            SwitchLinkage l;
            l.sourceSwitchId = from;
            l.destSwitchId = to;
            if (i < apart.size()) {
              l.conditionSwitchId = apart[i].first;
              l.conditionWhenEngaged = apart[i].second;
            }
            l.sourceWhenEngaged = true;
            l.engageAction = 1;
            l.disengageAction = 2;
            model_.switchLinkages.push_back(l);
            from = to;
          }
        }
      }
    }
  }
  // Ten notes held on every coupled division at once is far beyond a player;
  // the audio thread adds to these and must not allocate.
  coupledHeld_.reserve(1024);
  coupledPending_.reserve(1024);
}

void MasterpieceProcessor::addCoupledInputs(Id coupler, Id division, bool rankless) {
  for (const DivisionInput& in : model_.divisionInputs) {
    if (in.switchId == 0 || in.divisionId != division) continue;
    const CoupledInputKey key{coupler, division, in.midiNote};
    // Several key actions on the same coupler and division (one per range of
    // notes) share one switch per note.
    if (coupledInput_.count(key) != 0) continue;
    const Id mine = nextCoupledSwitch_++;
    Switch sw;
    sw.switchId = mine;
    sw.name = "coupled input";
    sw.latching = false;
    sw.clickable = false;
    model_.switches[mine] = sw;
    // Wired the way a key is: engaged while it is held, released when it is
    // let go, and nothing else in the way.
    SwitchLinkage l;
    l.sourceSwitchId = mine;
    l.destSwitchId = in.switchId;
    l.sourceWhenEngaged = true;
    l.conditionWhenEngaged = true;
    l.engageAction = 1;
    l.disengageAction = 2;
    model_.switchLinkages.push_back(l);
    coupledInput_[key] = {mine, in.switchId, rankless};
  }
}

bool MasterpieceProcessor::engageCoupledInput(const ExpandedNote& reached, uint64_t noteId,
                                              int velocity) {
  if (coupledInput_.empty()) return false;
  const auto it = coupledInput_.find(
      CoupledInputKey{reached.couplerSwitch, static_cast<Id>(reached.divisionId),
                      reached.midiNote});
  if (it == coupledInput_.end()) return false;
  // Into a division its own keys play through these inputs
  // (buildDivisionInputs), where the input is the way in for the key and the
  // coupler alike; or into one whose stops name no rank, where the wiring is
  // the only way in. A division with ranked stops and no such keys keeps the
  // stop-to-rank walk, which has always reached it.
  if (!it->second.rankless && divisionInputBySwitch_.count(it->second.input) == 0) return false;
  const Id sw = it->second.own;
  bool held = false;
  for (const auto& [note, s] : coupledHeld_) {
    // The same note can reach the coupler twice - the note itself, and a
    // stop drawn while it is held - and it is released once.
    if (s == sw && note == noteId) return true;
    if (s == sw) held = true;
  }
  coupledHeld_.emplace_back(noteId, sw);
  if (!held) coupledPending_.push_back({sw, true, velocity});
  return true;
}

void MasterpieceProcessor::releaseCoupledSwitch(Id sw) {
  for (const auto& h : coupledHeld_)
    if (h.second == sw) return;  // another note still holds it
  coupledPending_.push_back({sw, false, palletVelocity_});
}

void MasterpieceProcessor::releaseCoupledInput(const ExpandedNote& reached, uint64_t noteId) {
  if (coupledHeld_.empty()) return;
  const auto it = coupledInput_.find(
      CoupledInputKey{reached.couplerSwitch, static_cast<Id>(reached.divisionId),
                      reached.midiNote});
  if (it == coupledInput_.end()) return;
  const Id sw = it->second.own;
  for (size_t i = 0; i < coupledHeld_.size(); ++i)
    if (coupledHeld_[i].first == noteId && coupledHeld_[i].second == sw) {
      coupledHeld_.erase(coupledHeld_.begin() + static_cast<std::ptrdiff_t>(i));
      releaseCoupledSwitch(sw);
      return;
    }
}

void MasterpieceProcessor::releaseCoupledInputs(uint64_t noteId) {
  for (size_t i = 0; i < coupledHeld_.size();) {
    if (coupledHeld_[i].first != noteId) {
      ++i;
      continue;
    }
    const Id sw = coupledHeld_[i].second;
    coupledHeld_.erase(coupledHeld_.begin() + static_cast<std::ptrdiff_t>(i));
    releaseCoupledSwitch(sw);
  }
}

void MasterpieceProcessor::releaseAllCoupledInputs() {
  if (coupledHeld_.empty()) return;
  const CoupledScope scope(*this);
  while (!coupledHeld_.empty()) {
    const Id sw = coupledHeld_.back().second;
    coupledHeld_.pop_back();
    releaseCoupledSwitch(sw);
  }
}

void MasterpieceProcessor::openDirectInput(int division, int note, int velocity, uint64_t noteId) {
  const auto it = directInputs_.find(division * 256 + note);
  if (it == directInputs_.end()) return;
  const Id sw = it->second;
  bool held = false;
  for (const auto& [id, s] : directInputHeld_) {
    if (s != sw) continue;
    if (id == noteId) return;  // the same key reaching it twice
    held = true;
  }
  if (directInputHeld_.size() == directInputHeld_.capacity()) return;  // never allocate here
  directInputHeld_.emplace_back(noteId, sw);
  if (held) return;  // another key holds it open already
  palletVelocity_ = velocity;
  palletMoved(sw, true);
}

void MasterpieceProcessor::releaseDirectInputs(uint64_t noteId) {
  for (size_t i = 0; i < directInputHeld_.size();) {
    if (directInputHeld_[i].first != noteId) {
      ++i;
      continue;
    }
    const Id sw = directInputHeld_[i].second;
    directInputHeld_.erase(directInputHeld_.begin() + static_cast<std::ptrdiff_t>(i));
    const bool stillHeld = std::any_of(directInputHeld_.begin(), directInputHeld_.end(),
                                       [sw](const auto& h) { return h.second == sw; });
    if (!stillHeld) palletMoved(sw, false);
  }
}

void MasterpieceProcessor::releaseAllDirectInputs() {
  while (!directInputHeld_.empty()) releaseDirectInputs(directInputHeld_.back().first);
}

void MasterpieceProcessor::flushCoupledInputs() {
  // A move made here reflows the held notes, which can ask for more moves:
  // they join the queue and this loop makes them.
  if (coupledFlushing_ || coupledPending_.empty()) return;
  coupledFlushing_ = true;
  for (size_t i = 0; i < coupledPending_.size(); ++i) {
    const CoupledMove move = coupledPending_[i];
    palletVelocity_ = move.velocity;
    setSwitchEngaged(move.switchId, move.engaged);
  }
  coupledPending_.clear();
  coupledFlushing_ = false;
}

void MasterpieceProcessor::findPalletStops() {
  palletStops_.clear();
  for (auto& [stopId, stop] : model_.stops) stop.palletRanks.clear();
  std::unordered_set<Id> pallets;
  for (const auto& [rankId, rank] : model_.ranks) {
    if (unshippedRanks_.count(rankId) != 0) continue;
    for (const Pipe& pipe : rank.pipes)
      if (pipe.palletSwitchId != 0) pallets.insert(pipe.palletSwitchId);
  }
  if (pallets.empty()) return;
  // Each wire both ways: what moves a switch, as the source of a linkage or
  // its condition, and what that switch moves in turn.
  std::unordered_map<Id, std::vector<Id>> feeders, fed;
  for (const auto& l : model_.switchLinkages)
    for (Id from : {l.sourceSwitchId, l.conditionSwitchId})
      if (from != 0 && from != l.destSwitchId) {
        feeders[l.destSwitchId].push_back(from);
        fed[from].push_back(l.destSwitchId);
      }
  // Only a pallet a key opens holds pipework. A demo keeps every stop's
  // action noise, a pipe on a pallet the stop's own switch opens with no key,
  // and counting those took Nowa Ruda's 35 locked stops for playing ones
  // (#390). An organ that names no key switches keeps every pallet.
  std::unordered_set<Id> keys;
  for (const auto& [switchId, key] : model_.keyboardKeys) keys.insert(switchId);
  for (const auto& input : model_.divisionInputs)
    if (input.switchId != 0) keys.insert(input.switchId);
  if (!keys.empty()) {
    std::unordered_set<Id> opened(keys.begin(), keys.end());
    std::vector<Id> down(keys.begin(), keys.end());
    while (!down.empty()) {
      const Id at = down.back();
      down.pop_back();
      if (const auto it = fed.find(at); it != fed.end())
        for (Id next : it->second)
          if (opened.insert(next).second) down.push_back(next);
    }
    for (auto it = pallets.begin(); it != pallets.end();)
      it = opened.count(*it) != 0 ? std::next(it) : pallets.erase(it);
  }
  std::unordered_set<Id> reached(pallets.begin(), pallets.end());
  std::vector<Id> todo(pallets.begin(), pallets.end());
  while (!todo.empty()) {
    const Id at = todo.back();
    todo.pop_back();
    const auto it = feeders.find(at);
    if (it == feeders.end()) continue;
    for (Id up : it->second)
      if (reached.insert(up).second) todo.push_back(up);
  }
  for (const auto& [stopId, stop] : model_.stops)
    if (stop.controllingSwitchId != 0 && reached.count(stop.controllingSwitchId) != 0)
      palletStops_.insert(stopId);

  // Each pallet stop's ranks (#1054, #1055): the pipework pallets its switch
  // moves, down the wiring. A key is not followed through: what a key moves
  // is the key's, and a stop that sets a key would claim a whole division.
  std::unordered_map<Id, std::vector<Id>> ranksOfPallet;
  for (const auto& [rankId, rank] : model_.ranks) {
    if (unshippedRanks_.count(rankId) != 0) continue;
    for (const Pipe& pipe : rank.pipes)
      if (pipe.palletSwitchId != 0 && pallets.count(pipe.palletSwitchId) != 0) {
        auto& r = ranksOfPallet[pipe.palletSwitchId];
        if (r.empty() || r.back() != rankId) r.push_back(rankId);
      }
  }
  for (const Id stopId : palletStops_) {
    Stop& stop = model_.stops.at(stopId);
    std::unordered_set<Id> seen{stop.controllingSwitchId};
    std::vector<Id> down{stop.controllingSwitchId};
    std::set<Id> ranks;
    while (!down.empty()) {
      const Id at = down.back();
      down.pop_back();
      if (const auto p = ranksOfPallet.find(at); p != ranksOfPallet.end()) ranks.insert(p->second.begin(), p->second.end());
      if (at != stop.controllingSwitchId && keys.count(at) != 0) continue;
      if (const auto it = fed.find(at); it != fed.end())
        for (Id next : it->second)
          if (seen.insert(next).second) down.push_back(next);
    }
    // A rank the stop names already is not named twice.
    for (const auto& e : stop.ranks) ranks.erase(e.rankId);
    stop.palletRanks.assign(ranks.begin(), ranks.end());
  }
}

void MasterpieceProcessor::findControlStops() {
  controlStops_.clear();
  // What a stop with no ranks of its own can work: a coupler or a tremulant.
  std::unordered_set<Id> works;
  // And what a tremulant stop works whatever ranks it has: a tremulant, or
  // tremmed ranks it swaps in that the set ships. St David's gives each
  // tremulant stop a rank of its own for the motor's noise, and with that
  // noise missing the stop was locked as not available while its tremmed
  // ranks were loaded (#552).
  std::unordered_set<Id> trems;
  for (const auto& ka : model_.keyActions)
    if (ka.conditionSwitchId != 0) works.insert(ka.conditionSwitchId);
  for (const auto& [tremulantId, tremulant] : model_.tremulants)
    if (tremulant.controllingSwitchId != 0) {
      works.insert(tremulant.controllingSwitchId);
      trems.insert(tremulant.controllingSwitchId);
    }
  for (const auto& [stopId, stop] : model_.stops)
    for (const auto& entry : stop.ranks) {
      if (entry.alternateSwitchId == 0) continue;
      works.insert(entry.alternateSwitchId);
      const auto alt = model_.ranks.find(entry.alternateRankId);
      if (alt != model_.ranks.end() && !alt->second.pipes.empty() && unshippedRanks_.count(alt->first) == 0)
        trems.insert(entry.alternateSwitchId);
    }
  // And a switch that gates the organ's own wiring: Upper Norwood's "Ped. to
  // Gt. Pistons" is a stop with no ranks whose switch (10208) lets each pedal
  // piston fire its Great piston (301 to 201, …). Locked as a stop with no
  // pipes, its knob was held in and the pistons never coupled. A stop played
  // through its pallets reads its switch the same way and plays already.
  std::unordered_set<Id> gates;
  for (const auto& l : model_.switchLinkages)
    if (l.conditionSwitchId != 0) gates.insert(l.conditionSwitchId);
  if (works.empty() && gates.empty()) return;
  // And what a coupler stop works whatever ranks it has: the switches that
  // gate the key flow, and every switch wired to drive one. Wildervank gives
  // Ped + I a rank for the coupler's noise, from a package of its own; with
  // that package missing the stop was locked, its knob held in, and the
  // coupler never engaged (#835).
  std::unordered_set<Id> couplers;
  {
    std::unordered_multimap<Id, Id> drivers;
    for (const auto& l : model_.switchLinkages) drivers.emplace(l.destSwitchId, l.sourceSwitchId);
    std::vector<Id> todo;
    for (const auto& ka : model_.keyActions)
      if (ka.conditionSwitchId != 0 && couplers.insert(ka.conditionSwitchId).second)
        todo.push_back(ka.conditionSwitchId);
    while (!todo.empty()) {
      const Id at = todo.back();
      todo.pop_back();
      const auto [first, last] = drivers.equal_range(at);
      for (auto it = first; it != last; ++it)
        if (couplers.insert(it->second).second) todo.push_back(it->second);
    }
  }
  for (const auto& [stopId, stop] : model_.stops)
    if (stop.ranks.empty() ? works.count(stop.controllingSwitchId) != 0 ||
                                 (stop.palletRanks.empty() && gates.count(stop.controllingSwitchId) != 0)
                           : trems.count(stop.controllingSwitchId) != 0 ||
                                 couplers.count(stop.controllingSwitchId) != 0)
      controlStops_.insert(stopId);
}

// A division the organ plays from its keys through switches: each key's
// switch drives the input for its note, and a unison off is the condition on
// that link (Hill, Burton-Berlin, #345). For each keyboard, the key switches
// are followed down the linkages; a keyboard whose keys reach its own
// division's inputs plays that division through them, and the key flow stops
// sounding it directly. A division whose inputs no key reaches is left as it
// was, so a set that declares inputs and plays its keys some other way is
// unchanged.
void MasterpieceProcessor::buildProgramCouplers() {
  programCouplersList_.clear();
  couplers_.setProgramCouplers({});
  // The bass and melody couplers (#1242) come with "Extra couplers" or on
  // their own; the pair and octave couplers only with "Extra couplers".
  // Their ids are counted either way, so a coupler keeps its id, and its
  // MIDI mapping, whichever is on.
  if (!programCouplers_ && !bassCouplers_) return;

  // The divisions a player can play: the ones the playable keyboards reach.
  std::vector<Id> divisions;
  for (Id kb : couplers_.inputKeyboards()) {
    const Id div = couplers_.primaryDivisionFor(kb);
    if (div == 0) continue;
    if (std::find(divisions.begin(), divisions.end(), div) == divisions.end())
      divisions.push_back(div);
  }
  if (divisions.empty()) return;

  // The ids: from the next multiple of 100000 above the organ's own, in a
  // fixed order, so that the same organ gives the same ids at every load and
  // a MIDI mapping saved for one keeps working.
  Id highest = 0;
  // The organ's own switches only: the engine numbers switches of its own
  // from 0x40000000, and counting those would move these ids.
  for (const auto& [id, s] : model_.switches)
    if (id < 0x40000000 && !s.programProvided) highest = std::max(highest, id);
  Id nextId = ((highest / 100000) + 1) * 100000;

  // The name a player knows a division by.
  const auto nameOf = [&](Id div) {
    const auto it = model_.divisions.find(div);
    return it != model_.divisions.end() ? it->second.name : std::string();
  };

  // For every ordered pair of different divisions: 16', 8' and 4'.
  for (Id dest : divisions)
    for (Id src : divisions) {
      if (dest == src) continue;
      for (const int shift : {-12, 0, 12}) {
        const char* pitch = shift == -12 ? "16'" : shift == 0 ? "8'" : "4'";
        const Id id = nextId++;
        if (!programCouplers_) continue;
        Switch sw;
        sw.switchId = id;
        sw.name = nameOf(src) + " to " + nameOf(dest) + " " + pitch;
        sw.isCoupler = true;
        sw.programProvided = true;
        model_.switches[sw.switchId] = sw;
        programCouplersList_.push_back({sw.switchId, dest, src, shift});
      }
    }

  // For every division with itself: 16' and 4'. A manual coupled to itself
  // an octave down or up, which is what a sub and a super coupler are.
  for (Id div : divisions)
    for (const int shift : {-12, 12}) {
      const char* pitch = shift == -12 ? "16'" : "4'";
      const Id id = nextId++;
      if (!programCouplers_) continue;
      Switch sw;
      sw.switchId = id;
      sw.name = nameOf(div) + " " + pitch;
      sw.isCoupler = true;
      sw.programProvided = true;
      model_.switches[sw.switchId] = sw;
      programCouplersList_.push_back({sw.switchId, div, div, shift});
    }

  // The player's bass and melody couplers, for playing on one keyboard (#722):
  // on each manual, a bass coupler sounds the pedal's division from the
  // lowest key held, and a melody coupler sounds another manual's division
  // from the highest. The pedal is the keyboard the organ assigns to the
  // pedal (assignment code 1). Numbered after the others, so their ids stay
  // as they were.
  Id pedal = 0;
  for (Id kb : couplers_.inputKeyboards())
    if (couplers_.assignmentCodeFor(kb) == 1) pedal = couplers_.primaryDivisionFor(kb);
  for (Id dest : divisions) {
    if (dest == pedal) continue;
    if (pedal != 0) {
      Switch sw;
      sw.switchId = nextId++;
      sw.name = "Bass " + nameOf(pedal) + " to " + nameOf(dest);
      sw.isCoupler = true;
      sw.programProvided = true;
      sw.bassOrMelody = true;
      model_.switches[sw.switchId] = sw;
      programCouplersList_.push_back({sw.switchId, dest, pedal, 0, CouplerMatrix::kLowestHeld});
    }
    for (Id src : divisions) {
      if (src == dest || src == pedal) continue;
      Switch sw;
      sw.switchId = nextId++;
      sw.name = "Melody " + nameOf(src) + " to " + nameOf(dest);
      sw.isCoupler = true;
      sw.programProvided = true;
      sw.bassOrMelody = true;
      model_.switches[sw.switchId] = sw;
      programCouplersList_.push_back({sw.switchId, dest, src, 0, CouplerMatrix::kHighestHeld});
    }
  }

  // A division whose stops name no rank is reached only through its inputs,
  // on an organ wired through its switches: a program coupler closes them the
  // way the organ's own couplers do (#565). A division with ranked stops keeps
  // the stop-to-rank walk.
  if (!model_.divisionInputs.empty()) {
    std::unordered_set<Id> ranked;
    for (const auto& [stopId, stop] : model_.stops)
      if (!stop.ranks.empty()) ranked.insert(stop.divisionId);
    // A bass or melody coupler too (#862): its input is closed note by note,
    // for the key the walk carries, and moves with the chord's lowest or
    // highest key (reflowExtremes).
    for (const auto& c : programCouplersList_)
      if (ranked.count(c.srcDivision) == 0 || inputOnlyDivisions_.count(c.srcDivision) != 0)
        addCoupledInputs(c.switchId, c.srcDivision, true);
  }

  // The organ's own generals store the program couplers, and its general
  // cancels clear them (#637). By the type code: 2 a general, 6 a general
  // cancel, 101 to 199 the numbered generals and 100 their cancel, and 1, which
  // a GrandOrgue set's generals carry. Divisionals and the crescendo's stages
  // are left as they are.
  auto general = [](const Combination& c) {
    return c.divisionId == 0 &&
           (c.type == 1 || c.type == 2 || c.type == 6 || (c.type >= 100 && c.type <= 199));
  };
  for (auto& [comboId, combo] : model_.combinations) {
    if (!general(combo) || combo.elements.empty()) continue;
    for (const auto& pc : programCouplersList_) {
      CombinationElement e;
      e.combinationId = comboId;
      e.controlledSwitchId = pc.switchId;
      e.capturedSwitchId = pc.switchId;
      combo.elements.push_back(e);
    }
  }

  couplers_.setProgramCouplers(programCouplersList_);
}

void MasterpieceProcessor::buildDivisionInputs() {
  divisionInputBySwitch_.clear();
  divisionInputNotes_.clear();
  std::unordered_set<Id> fedKeyboards;
  if (!model_.divisionInputs.empty() && !model_.keyboardKeys.empty()) {
    std::unordered_map<Id, std::unordered_set<Id>> inputsOf;
    for (const auto& in : model_.divisionInputs) inputsOf[in.divisionId].insert(in.switchId);
    std::unordered_map<Id, std::vector<Id>> feeds;
    for (const auto& l : model_.switchLinkages)
      if (l.sourceSwitchId != l.destSwitchId) feeds[l.sourceSwitchId].push_back(l.destSwitchId);
    std::unordered_map<Id, std::vector<Id>> keysOf;
    for (const auto& [switchId, key] : model_.keyboardKeys) keysOf[key.keyboardId].push_back(switchId);

    // The division each input switch belongs to, and the divisions some
    // keyboard plays as its own.
    std::unordered_map<Id, Id> divisionOfInput;
    for (const auto& in : model_.divisionInputs) divisionOfInput.emplace(in.switchId, in.divisionId);
    auto primaryOf = [&](Id keyboardId) {
      Id division = 0;
      if (const auto kb = model_.keyboards.find(keyboardId); kb != model_.keyboards.end())
        division = kb->second.primaryDivisionHint;
      if (division == 0) division = couplers_.primaryDivisionFor(keyboardId);
      return division;
    };
    std::unordered_set<Id> primaries;
    for (const auto& [keyboardId, keys] : keysOf) primaries.insert(primaryOf(keyboardId));

    std::unordered_set<Id> fedDivisions;
    for (const auto& [keyboardId, keys] : keysOf) {
      const Id division = primaryOf(keyboardId);
      if (division == 0 || inputsOf.count(division) == 0) continue;
      // Every division whose inputs the keys reach. A division no keyboard
      // plays as its own (a set of reeds behind a ventil, wired from the
      // manual's keys) is played through its inputs too (#1067).
      std::unordered_set<Id> reached;
      std::unordered_set<Id> seen(keys.begin(), keys.end());
      std::vector<Id> todo(keys.begin(), keys.end());
      while (!todo.empty() && seen.size() < 200000) {
        const Id at = todo.back();
        todo.pop_back();
        const auto next = feeds.find(at);
        if (next == feeds.end()) continue;
        for (Id to : next->second) {
          if (const auto in = divisionOfInput.find(to); in != divisionOfInput.end())
            reached.insert(in->second);
          if (seen.insert(to).second) todo.push_back(to);
        }
      }
      if (reached.count(division) == 0) continue;
      fedKeyboards.insert(keyboardId);
      fedDivisions.insert(division);
      for (Id d : reached)
        if (primaries.count(d) == 0) fedDivisions.insert(d);
    }
    for (const auto& in : model_.divisionInputs)
      if (fedDivisions.count(in.divisionId) != 0)
        divisionInputBySwitch_[in.switchId] = {static_cast<int>(in.divisionId), in.midiNote};
    if (!divisionInputBySwitch_.empty()) {
      divisionInputNotes_.reserve(divisionInputBySwitch_.size());
      divisionInputScratch_.reserve(64);
      // The keys have to move their switches for the inputs to hear them.
      if (keySwitchByKey_.empty()) indexKeySwitches();
      juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(fedDivisions.size())) +
                               " division(s) played from the keys through their division inputs");
    }
  }
  // The other divisions are played from the keys directly. Their inputs are
  // closed by the note itself, for the inputs that carry pipes.
  directInputs_.clear();
  directInputHeld_.clear();
  for (const auto& in : model_.divisionInputs)
    if (in.switchId != 0 && divisionInputBySwitch_.count(in.switchId) == 0 &&
        palletPipes_.count(in.switchId) != 0)
      directInputs_[static_cast<int>(in.divisionId) * 256 + in.midiNote] = in.switchId;
  if (!directInputs_.empty()) {
    directInputHeld_.reserve(1024);
    juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(directInputs_.size())) +
                             " division input(s) carry pipes of their own, opened by the keys");
  }
  couplers_.setSwitchFedKeyboards(std::move(fedKeyboards));
  keyboardOfDivision_.clear();
  for (Id keyboard : couplers_.inputKeyboards())
    if (const Id division = couplers_.primaryDivisionFor(keyboard); division != 0)
      keyboardOfDivision_.emplace_back(static_cast<int>(division), keyboard);
}

void MasterpieceProcessor::divisionInputMoved(Id switchId, bool engaged) {
  if (divisionInputBySwitch_.empty() || !palletsLive_.load(std::memory_order_acquire)) return;
  const auto it = divisionInputBySwitch_.find(switchId);
  if (it == divisionInputBySwitch_.end()) return;
  const auto open = divisionInputNotes_.find(switchId);
  if (!engaged) {
    if (open == divisionInputNotes_.end()) return;
    NoteRelease rel;
    rel.velocity = palletVelocity_;
    voices_.noteOff(open->second, rel);
    divisionInputNotes_.erase(open);
    if (hasKeyNoises_)
      playKeyNoises(it->second.first, it->second.second, StopRankEntry::kOnDisengage,
                    palletVelocity_);
    return;
  }
  if (open != divisionInputNotes_.end()) return;  // already sounding
  const auto [division, note] = it->second;
  if (hasKeyNoises_) playKeyNoises(division, note, StopRankEntry::kOnEngage, palletVelocity_);
  const uint64_t noteId = nextNoteId_++;
  divisionInputScratch_.clear();
  resolvePipesInto(model_, division, note, engagedStops_, &engagedSwitches_, divisionInputScratch_);
  bool sounded = false;
  for (const auto& rp : divisionInputScratch_)
    if (rp.pipe != nullptr && startPipeLayers(*rp.pipe, rp.rankId, note, palletVelocity_, noteId))
      sounded = true;
  if (tracedInputCount_ >= 0) {
    if (tracedInputCount_ < static_cast<int>(tracedInputs_.size()))
      tracedInputs_[static_cast<size_t>(tracedInputCount_++)] = {division, note};
    if (sounded) tracedInputSounded_ = true;
  }
  // Kept whether or not a pipe spoke: a stop drawn while the key is down
  // speaks under this id (applyStopChangeToHeldNotes).
  divisionInputNotes_[switchId] = noteId;
}

std::set<std::string> MasterpieceProcessor::joinPackagesFromElsewhere(
    std::shared_ptr<OrganArchive>& archive, const std::string& root, const std::string& archivePath,
    std::vector<OrganArchive>& joinedSets) {
  samples_.setPackageRoots({});
  samples_.setPackagesFromElsewhere({});
  auto dirName = [](Id id) {
    const std::string d = std::to_string(id);
    return std::string(d.size() < 6 ? 6 - d.size() : 0, '0') + d;
  };
  auto file = [](const std::string& path) { return juce::File(juce::String::fromUTF8(path.c_str())); };
  // A package is here when any of its samples is: under the organ's root, in
  // its archive, or in the folder it was found in. One sample is not enough:
  // a demo's definition names the whole organ's samples and ships a few
  // stops' worth, and the Nancy demo was asked for its own package.
  std::map<Id, std::vector<std::string>> samplesOf;
  for (const auto& [id, s] : model_.samples)
    if (s.installationPackageId > 0 && !s.fileName.empty() && !s.encrypted) {
      std::string rel = s.fileName;
      std::replace(rel.begin(), rel.end(), '\\', '/');
      samplesOf[s.installationPackageId].push_back(std::move(rel));
    }
  std::unordered_map<Id, std::string> roots;
  auto packageRel = [&](Id package) { return "OrganInstallationPackages/" + dirName(package) + "/"; };
  // Matched as the samples are read, ignoring case: a package unpacked on a
  // case-sensitive disk with "pipes/GO/04-Rea" for the definition's
  // "pipes/go/04-rea" plays, and was asked for at every load all the same,
  // the folder picked for it never kept (#591, Burton Berlin on Linux).
  auto installedIn = [&](const juce::File& dir, Id package) {
    const juce::File pkg = dir.getChildFile(juce::String::fromUTF8(packageRel(package).c_str()));
    if (!pkg.isDirectory()) return false;
    std::error_code ec;
    for (const auto& rel : samplesOf.at(package)) {
      const juce::File wanted = pkg.getChildFile(juce::String::fromUTF8(rel.c_str()));
      if (wanted.existsAsFile() ||
          std::filesystem::is_regular_file(
              mp::resolvePathIgnoringCase(mp::pathOf(wanted.getFullPathName().toStdString())), ec))
        return true;
    }
    return false;
  };
  auto inArchive = [&](Id package) {
    if (archive == nullptr) return false;
    for (const auto& rel : samplesOf.at(package))
      if (archive->find(packageRel(package) + rel) != nullptr) return true;
    return false;
  };
  // Found stays found: the roots and the archive only grow.
  std::set<Id> present;
  auto here = [&](Id package) {
    if (present.count(package) != 0) return true;
    const auto at = roots.find(package);
    if (!installedIn(file(at != roots.end() ? at->second : root), package) && !inArchive(package)) return false;
    present.insert(package);
    return true;
  };
  std::set<Id> missing;
  for (const auto& [package, samples] : samplesOf)
    if (!here(package)) missing.insert(package);
  std::set<std::string> found;
  if (missing.empty() || root.empty()) return found;

  const juce::File folder = file(root);
  const juce::File home = !archivePath.empty() ? file(archivePath).getParentDirectory() : folder;

  // What the player pointed to before, and what was found before, kept beside
  // the organ: a folder per package, and the archives found or chosen.
  const juce::File folderRecord = folder.getChildFile("package-folders.txt");
  const juce::File archiveRecord = folder.getChildFile("joined-packages.txt");
  // The packages the player chose to play without: not asked for again. The
  // search below still runs, so one put where it is looked for is found.
  const juce::File withoutRecord = folder.getChildFile("packages-played-without.txt");
  std::set<Id> playedWithout;
  for (const auto& line : juce::StringArray::fromLines(withoutRecord.loadFileAsString()))
    if (line.trim().isNotEmpty()) playedWithout.insert(static_cast<Id>(line.trim().getLargeIntValue()));
  juce::File lastPicked;
  for (const auto& line : juce::StringArray::fromLines(folderRecord.loadFileAsString())) {
    const Id package = static_cast<Id>(line.upToFirstOccurrenceOf("\t", false, false).getLargeIntValue());
    const juce::File dir(line.fromFirstOccurrenceOf("\t", false, false));
    if (dir.isDirectory()) lastPicked = dir;
    if (missing.count(package) != 0 && installedIn(dir, package)) roots[package] = dir.getFullPathName().toStdString();
  }
  auto keepFolder = [&](Id package, const juce::File& dir) {
    roots[package] = dir.getFullPathName().toStdString();
    folderRecord.appendText(juce::String(static_cast<juce::int64>(package)) + "\t" + dir.getFullPathName() + "\n");
  };
  auto needed = [&] {
    std::vector<Id> out;
    for (Id package : missing)
      if (!here(package)) out.push_back(package);
    return out;
  };

  // Where the player keeps the organ: the folder of its archive, or its own
  // folder. A set downloaded as several packages is often unpacked one
  // package to a folder, side by side, so the search takes in the organ's
  // folder and two levels below it, the folders beside it and the folders in
  // those, and the package folder and two levels below it. A folder of
  // packages or of definitions is not walked into: what it holds are
  // packages, not the folders that hold them. The walk stops at a few hundred
  // folders, which a folder of everything reaches.
  constexpr size_t kMostFolders = 600;
  auto walk = [](const juce::File& top, int depth, size_t most) {
    std::vector<juce::File> out{top};
    std::vector<juce::File> level{top};
    for (int i = 0; i < depth && !level.empty() && out.size() < most; ++i) {
      std::vector<juce::File> next;
      for (const auto& d : level)
        for (const auto& c : d.findChildFiles(juce::File::findDirectories, false)) {
          const juce::String name = c.getFileName();
          if (name.equalsIgnoreCase("OrganInstallationPackages") || name.equalsIgnoreCase("OrganDefinitions") ||
              name.startsWithChar('.'))
            continue;
          if (out.size() >= most) break;
          out.push_back(c);
          next.push_back(c);
        }
      level = std::move(next);
    }
    return out;
  };
  std::vector<juce::File> dirs;
  auto addTree = [&](const juce::File& top, int depth) {
    if (top.getFullPathName().isEmpty() || !top.isDirectory() || dirs.size() >= kMostFolders) return;
    for (const auto& d : walk(top, depth, kMostFolders - dirs.size()))
      if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(d);
  };
  const juce::File beside = home.getParentDirectory();
  const bool packageFolder = packageDir_.getFullPathName().isNotEmpty() && packageDir_.isDirectory();
  if (!needed().empty()) {
    addTree(home, 2);
    // Beside a drive's root folder are the drive's other folders: the ones
    // directly there, and no further.
    if (beside != home) addTree(beside, beside.getParentDirectory() == beside ? 1 : 2);
    if (packageFolder) addTree(packageDir_, 2);
    juce::Logger::writeToLog("load: " + juce::String((int)needed().size()) + " package(s) not with the organ; looking in " +
                             juce::String((int)dirs.size()) + " folders: " + home.getFullPathName() +
                             " and the folders in it, the folders beside it in " + beside.getFullPathName() +
                             (packageFolder ? ", and the package folder " + packageDir_.getFullPathName() : juce::String()));
  }

  // Installed folders: OrganInstallationPackages/<id> with the samples, in
  // those folders or in a Hauptwerk library. A folder found is kept, so the
  // next load goes to it first.
  auto lookIn = [&](const std::vector<juce::File>& where) {
    for (const auto& dir : where) {
      if (dir == folder || !dir.getChildFile("OrganInstallationPackages").isDirectory()) continue;
      for (Id package : needed())
        if (installedIn(dir, package)) keepFolder(package, dir);
    }
  };
  {
    std::vector<juce::File> installed = dirs;
    for (const auto& lib : libraries_) installed.push_back(lib);
    lookIn(installed);
  }

  // An archive joined to the organ's: its index kept beside the organ, or the
  // one kept when that organ was opened itself, so it is walked once.
  auto joinSource = [&](const std::string& source) {
    if (archive != nullptr)
      for (const auto& group : archive->archives())
        for (const auto& volume : group)
          if (volume == source) return;  // joined as a part of a set before it
    OrganArchive extra;
    std::string error;
    if (!extra.discover(source, error)) return;
    const std::string cache =
        folder.getChildFile("joined-" + juce::String(extra.identity()) + ".txt").getFullPathName().toStdString();
    const std::string itsOwn = packagedFolderFor(juce::String(extra.identity()))
                                   .getChildFile("archive-index.txt")
                                   .getFullPathName()
                                   .toStdString();
    const double openStart = juce::Time::getMillisecondCounterHiRes();
    if (!extra.loadIndexFor(cache) && !extra.loadIndexFor(itsOwn)) {
      if (!extra.inspect(error) || !extra.index(error)) {
        juce::Logger::writeToLog("load: " + juce::String(source) + " cannot be read: " + juce::String(error));
        return;
      }
      extra.saveIndex(cache);
    }
    if (archive == nullptr) archive = std::make_shared<OrganArchive>();
    archive->join(extra);
    joinedSets.push_back(extra);
    juce::Logger::writeToLog("load: samples from " + juce::String((int)extra.archives().size()) +
                             " archive(s) of another organ, beginning " + juce::String(source) + ", in " +
                             juce::String((juce::Time::getMillisecondCounterHiRes() - openStart) / 1000.0, 1) +
                             " s");
  };
  auto stillMissing = [&] {
    std::set<std::string> out;
    for (Id package : missing)
      if (!here(package)) out.insert(dirName(package));
    return out;
  };

  // Archives for what is still missing: where they were found last time, else
  // the folders above.
  if (const auto wanted = stillMissing(); !wanted.empty()) {
    std::vector<std::string> sources;
    for (const auto& line : juce::StringArray::fromLines(archiveRecord.loadFileAsString()))
      if (line.isNotEmpty() && juce::File(line).existsAsFile()) sources.push_back(line.toStdString());
    if (sources.empty()) {
      std::vector<std::string> folders;
      for (const auto& d : dirs) folders.push_back(d.getFullPathName().toStdString());
      sources = OrganArchive::carryingIn(folders, wanted);
      juce::String text;
      for (const auto& s : sources) text << juce::String::fromUTF8(s.c_str()) << "\n";
      if (text.isNotEmpty()) mp::writeTextFile(archiveRecord, text);
    }
    for (const auto& source : sources) joinSource(source);
  }

  // Anything not found: the player may point to its archive, or the folder
  // that holds it, and the answer is kept for the next load. Hauptwerk's own
  // standard components (package 1) come with no sample set and have
  // stand-ins of their own, so they are not asked for.
  //
  // The folder picked may hold OrganInstallationPackages, be that folder, be
  // the package's own folder or a folder in it, or be a folder above them:
  // three levels up and two down are looked at. The other packages still
  // missing are looked for there too.
  if (const auto ask = packageAsker.now())
    for (Id package : missing) {
      if (package == 1 || here(package) || playedWithout.count(package) != 0) continue;
      const auto named = model_.packages.find(package);
      // The chooser opens where the player last pointed for this organ, or
      // in the folder that holds the organ's.
      const juce::File start = lastPicked.isDirectory() ? lastPicked : beside;
      const std::string chosen =
          ask(dirName(package), named != model_.packages.end() ? named->second.name : std::string(),
              start.getFullPathName().toStdString());
      if (chosen.empty()) {
        // Played without, unless the load was cancelled while asking.
        if (!loadProgress().isCancelled()) {
          playedWithout.insert(package);
          withoutRecord.appendText(juce::String(static_cast<juce::int64>(package)) + "\n");
        }
        continue;
      }
      const juce::File pick = file(chosen);
      if (pick.isDirectory()) {
        lastPicked = pick;
        std::vector<juce::File> near;
        for (juce::File up = pick.getParentDirectory(); near.size() < 3 && up != up.getParentDirectory();
             up = up.getParentDirectory())
          near.push_back(up);
        for (const auto& d : walk(pick, 2, kMostFolders)) near.push_back(d);
        lookIn(near);
        if (!here(package)) {
          std::set<std::string> wanted;
          for (Id p : needed()) wanted.insert(dirName(p));
          std::vector<std::string> folders;
          for (const auto& d : walk(pick, 2, kMostFolders)) folders.push_back(d.getFullPathName().toStdString());
          for (const auto& s : OrganArchive::carryingIn(folders, wanted)) {
            joinSource(s);
            archiveRecord.appendText(juce::String::fromUTF8(s.c_str()) + "\n");
          }
        }
      } else if (pick.existsAsFile()) {
        joinSource(chosen);
        archiveRecord.appendText(pick.getFullPathName() + "\n");
      }
    }

  for (Id package : missing) {
    const auto named = model_.packages.find(package);
    const juce::String name = named != model_.packages.end() ? juce::String(named->second.name) : juce::String();
    const juce::String id(dirName(package));
    if (const auto at = roots.find(package); at != roots.end() && installedIn(file(at->second), package)) {
      found.insert(dirName(package));
      juce::Logger::writeToLog("load: package " + id + " (" + name + ") from " + juce::String(at->second));
    } else if (here(package)) {
      found.insert(dirName(package));
      juce::Logger::writeToLog("load: package " + id + " (" + name + ") from another organ's archives");
    } else {
      juce::Logger::writeToLog("load: package " + id + " (" + name + ") is not in " + home.getFullPathName() +
                               ", the folders in it or beside it, nor the package folder: its pipes are silent");
    }
  }
  samples_.setPackageRoots(std::move(roots));
  samples_.setPackagesFromElsewhere(found);
  return found;
}

void MasterpieceProcessor::findConsoleImages(const std::string& root, const std::string& definitionRoot,
                                             std::vector<OrganArchive> joinedSets) {
  artworkRoots_.clear();
  auto file = [](const std::string& path) { return juce::File(juce::String::fromUTF8(path.c_str())); };
  auto text = [](const juce::File& f) { return f.getFullPathName().toStdString(); };
  const juce::File folder = file(root);

  std::vector<juce::File> folders;
  if (file(definitionRoot) != folder) folders.push_back(file(definitionRoot));
  for (const auto& line : juce::StringArray::fromLines(folder.getChildFile("package-folders.txt").loadFileAsString()))
    if (const juce::File dir(line.fromFirstOccurrenceOf("\t", false, false)); dir.isDirectory()) folders.push_back(dir);
  const bool mayUnpack = !joinedSets.empty();
  if (!mayUnpack)
    for (const auto& line : juce::StringArray::fromLines(folder.getChildFile("joined-packages.txt").loadFileAsString())) {
      if (line.isEmpty() || !juce::File(line).existsAsFile()) continue;
      OrganArchive set;
      std::string error;
      if (set.discover(line.toStdString(), error)) joinedSets.push_back(std::move(set));
    }
  if (folders.empty() && joinedSets.empty()) return;

  // The images the console draws that the root does not hold. The packages up
  // to 10 are the format's standard components, which have stand-ins.
  auto holds = [](const std::string& dir, const std::string& rel) {
    std::error_code ec;
    const auto wanted = mp::pathOf(dir) / mp::pathOf(rel);
    return std::filesystem::is_regular_file(wanted, ec) ||
           std::filesystem::is_regular_file(mp::resolvePathIgnoringCase(wanted), ec);
  };
  std::set<std::string> wanted;
  auto want = [&](Id package, std::string rel) {
    std::replace(rel.begin(), rel.end(), '\\', '/');
    rel.erase(0, rel.find_first_not_of('/'));
    if (rel.empty()) return;
    const std::string d = std::to_string(package);
    wanted.insert("OrganInstallationPackages/" + std::string(d.size() < 6 ? 6 - d.size() : 0, '0') + d + "/" + rel);
  };
  for (const auto& [id, set] : model_.imageSets) {
    if (set.packageId <= 10) continue;
    want(set.packageId, set.transparencyMaskFile);
    for (const auto& element : set.elements) want(set.packageId, element.bitmapFile);
  }
  auto found = [&](const juce::File& dir) {
    const std::string at = text(dir);
    const size_t before = wanted.size();
    for (auto it = wanted.begin(); it != wanted.end();) it = holds(at, *it) ? wanted.erase(it) : std::next(it);
    return before - wanted.size();
  };
  auto take = [&](const juce::File& dir) {
    if (wanted.empty() || !dir.isDirectory()) return;
    if (const size_t n = found(dir); n > 0) {
      artworkRoots_.push_back(text(dir));
      juce::Logger::writeToLog("load: " + juce::String((int)n) + " console image(s) from " + dir.getFullPathName());
    }
  };
  found(folder);
  for (const auto& dir : folders) take(dir);

  for (const auto& set : joinedSets) {
    if (wanted.empty()) break;
    const juce::String identity(set.identity());
    // The set was opened as an organ of its own: its images are unpacked.
    if (const auto own = packagedFolderFor(identity); !readArchiveMarker(text(own)).empty()) {
      take(own);
      continue;
    }
    const juce::File dir = packagedRoot().getSiblingFile("Artwork").getChildFile(identity);
    // Written last: a folder without it is an unpack that did not finish.
    const juce::File complete = dir.getChildFile("complete.txt");
    if (!complete.existsAsFile()) {
      if (!mayUnpack || std::none_of(wanted.begin(), wanted.end(),
                                     [&](const std::string& rel) { return set.find(rel) != nullptr; }))
        continue;
      dir.deleteRecursively();
      dir.createDirectory();
      loadProgress_.beginPhase(LoadProgress::Phase::ExtractingArchive);
      std::string error;
      std::vector<std::string> damaged;
      const bool ok = set.unpackSmallFiles(text(dir), error, damaged, [this](double fraction) {
        loadProgress_.archiveFraction.store(fraction, std::memory_order_relaxed);
        loadProgress_.waitWhileHeld();
        return !loadProgress_.isCancelled();
      });
      loadProgress_.beginPhase(LoadProgress::Phase::FindingSamples);
      for (const auto& line : damaged) juce::Logger::writeToLog("load: " + juce::String::fromUTF8(line.c_str()));
      if (!ok) {
        dir.deleteRecursively();
        juce::Logger::writeToLog("load: the console images in " + juce::String::fromUTF8(set.archiveName(0).c_str()) +
                                 " were not unpacked: " + juce::String::fromUTF8(error.c_str()));
        if (loadProgress_.isCancelled()) return;
        continue;
      }
      if (damaged.empty()) complete.replaceWithText(juce::String::fromUTF8(set.archiveName(0).c_str()) + "\n");
    }
    take(dir);
  }
  if (!wanted.empty())
    juce::Logger::writeToLog("load: " + juce::String((int)wanted.size()) + " console image(s) not found, the first " +
                             juce::String::fromUTF8(wanted.begin()->c_str()));
}

void MasterpieceProcessor::palletMoved(Id switchId, bool engaged) {
  if (palletPipes_.empty() || !palletsLive_.load(std::memory_order_acquire))
    return;
  const auto it = palletPipes_.find(switchId);
  if (it == palletPipes_.end()) return;

  const auto open = palletNotes_.find(switchId);
  if (!engaged) {
    if (open == palletNotes_.end()) return;
    NoteRelease rel;
    rel.velocity = palletVelocity_;
    voices_.noteOff(open->second, rel);
    palletNotes_.erase(open);
    return;
  }
  if (open != palletNotes_.end()) return; // already speaking

  const uint64_t noteId = nextNoteId_++;
  bool any = false;
  for (const auto& [rankId, pipe] : it->second)
    if (startPipeLayers(*pipe, rankId, pipe->midiNote, palletVelocity_, noteId)) {
      any = true;
    }
  if (any) palletNotes_[switchId] = noteId;
  if (any && tracedInputCount_ >= 0) {
    ++tracedPallets_;
    tracedInputSounded_ = true;
  }
}

void MasterpieceProcessor::buildActionNoises() {
  stopActionNoises_.clear();
  hasKeyNoises_ = false;
  for (const auto& [stopId, stop] : model_.stops)
    for (const StopRankEntry& e : stop.ranks) {
      if (!e.isActionNoise()) continue;
      if (e.actionType != StopRankEntry::kStopSwitch) {
        hasKeyNoises_ = true;
        continue;
      }
      const auto rank = model_.ranks.find(e.rankId);
      if (rank == model_.ranks.end()) continue;
      for (const Pipe& pipe : rank->second.pipes)
        if (pipe.midiNote == e.midiIncrement && !pipe.layers.empty()) {
          stopActionNoises_[stopId].push_back({e.rankId, e.actionEffect, &pipe});
          break;
        }
    }
  noiseStops_.clear();
  noiseStops_.reserve(model_.stops.size());
  stopNoiseNotes_.clear();
  stopNoiseNotes_.reserve(stopActionNoises_.size());
  noiseStopsPrimed_ = false;
  keyNoiseScratch_.reserve(16);
  keyUpScratch_.reserve(16);
  keyNoisesNow_.clear();
  keyNoisesNow_.reserve(64);
  // The voices are new: what ran while a stop was drawn starts again.
  if (!stopActionNoises_.empty()) stopsChanged_.store(true, std::memory_order_release);
}

void MasterpieceProcessor::playKeyNoises(int divisionId, int midiNote, int effect, int velocity) {
  keyNoiseScratch_.clear();
  resolveKeyNoisesInto(model_, divisionId, midiNote, effect, engagedStops_, keyNoiseScratch_);
  if (keyNoiseScratch_.empty()) return;
  // A key whose division is reached twice at one moment -- its own key and
  // the input switch the key's wiring engages -- sounds its noise once.
  if (keyNoisesBlock_ != blockSerial_ || keyNoisesOffset_ != eventOffset_) {
    keyNoisesNow_.clear();
    keyNoisesBlock_ = blockSerial_;
    keyNoisesOffset_ = eventOffset_;
  }
  for (const auto& rp : keyNoiseScratch_) {
    if (rp.pipe == nullptr) continue;
    const KeyNoiseStart here{rp.pipeId, divisionId, midiNote};
    if (std::find(keyNoisesNow_.begin(), keyNoisesNow_.end(), here) != keyNoisesNow_.end()) continue;
    if (keyNoisesNow_.size() < keyNoisesNow_.capacity()) keyNoisesNow_.push_back(here);
    startPipeLayers(*rp.pipe, rp.rankId, midiNote, velocity, nextNoteId_++, true);
  }
}

bool MasterpieceProcessor::reachesThroughInput(const ExpandedNote& reached) const {
  if (reached.couplerSwitch == 0 || coupledInput_.empty()) return false;
  const auto it = coupledInput_.find(
      CoupledInputKey{reached.couplerSwitch, static_cast<Id>(reached.divisionId), reached.midiNote});
  if (it == coupledInput_.end()) return false;
  return it->second.rankless || divisionInputBySwitch_.count(it->second.input) != 0;
}

void MasterpieceProcessor::keyUpNoises(const HeldNote& held) {
  // The divisions the key reaches as it comes up, the way it went down
  // (startVoicesForKey); a coupled one sounds through its input instead.
  keyUpScratch_.clear();
  couplers_.expandInto(static_cast<int>(held.keyboard), held.midiNote,
                       static_cast<float>(held.velocity) / 127.0f, engagedSwitches_, keyFlow_,
                       keyUpScratch_, held.extreme);
  // The key's own touch: a release velocity is often 0, and a noise layer
  // with a velocity response would fall silent at it.
  for (const ExpandedNote& reached : keyUpScratch_)
    if (!reachesThroughInput(reached))
      playKeyNoises(reached.divisionId, reached.midiNote, StopRankEntry::kOnDisengage, held.velocity);
}

void MasterpieceProcessor::followStopActionNoises() {
  // A stop drawn: its click, and the sound that runs while it is drawn.
  for (const Id stopId : engagedStops_) {
    if (noiseStops_.count(stopId) != 0) continue;
    const auto it = stopActionNoises_.find(stopId);
    if (it == stopActionNoises_.end()) continue;
    for (const StopActionNoise& n : it->second) {
      if (n.effect == StopRankEntry::kWhileEngaged) {
        const uint64_t noteId = nextNoteId_++;
        if (startPipeLayers(*n.pipe, n.rankId, n.pipe->midiNote, 100, noteId))
          stopNoiseNotes_[stopId] = noteId;
      } else if (n.effect == StopRankEntry::kOnEngage && noiseStopsPrimed_) {
        startPipeLayers(*n.pipe, n.rankId, n.pipe->midiNote, 100, nextNoteId_++, true);
      }
    }
  }
  // A stop pushed in: its other click, and the running sound lets go.
  for (const Id stopId : noiseStops_) {
    if (engagedStops_.count(stopId) != 0) continue;
    const auto it = stopActionNoises_.find(stopId);
    if (it == stopActionNoises_.end()) continue;
    for (const StopActionNoise& n : it->second)
      if (n.effect == StopRankEntry::kOnDisengage && noiseStopsPrimed_)
        startPipeLayers(*n.pipe, n.rankId, n.pipe->midiNote, 100, nextNoteId_++, true);
    if (const auto running = stopNoiseNotes_.find(stopId); running != stopNoiseNotes_.end()) {
      voices_.noteOff(running->second, NoteRelease{});
      stopNoiseNotes_.erase(running);
    }
  }
  noiseStops_ = engagedStops_;
  noiseStopsPrimed_ = true;
}

void MasterpieceProcessor::triggerNoiseFor(Id switchId, bool engaged) {
  const auto it = noiseRanksBySwitch_.find(switchId);
  if (it == noiseRanksBySwitch_.end()) return;

  for (const Id rankId : it->second) {
    const auto rankIt = model_.ranks.find(rankId);
    if (rankIt == model_.ranks.end()) continue;
    const Rank& rank = rankIt->second;
    if (rank.pipes.empty()) continue;

    // A noise rank is not played by key: HW convention is that the pipes are
    // indexed by event rather than pitch, so pipe 0 is the "on" sound and
    // pipe 1, when present, the "off" one. A rank with only one pipe uses it
    // for both directions.
    size_t index = 0;
    if (!engaged && rank.pipes.size() > 1) index = 1;
    const Pipe& pipe = rank.pipes[index];

    // A key-action noise is the sound of the strike, so it takes the strike's
    // velocity; a stop or blower noise is a mechanical event at a medium
    // touch. The sets state a velocity response for the former and this is
    // the only place their figures can act — the noise is not played by a
    // key, so startPipeLayers never sees it.
    const int noiseVelocity =
        keySwitchIds_.count(switchId) != 0
            ? juce::jlimit(1, 127, palletVelocity_)
            : 100;

    const uint64_t noteId = nextNoteId_++;
    for (const auto& layer : pipe.layers) {
      NoteStrike strike;
      strike.velocity = noiseVelocity;
      strike.ctsValue = selectionValue(layer.attackSelectControlId);
      const int attackIndex = selectAttack(layer, strike);
      if (attackIndex < 0) continue;

      VoiceStart vs;
      vs.pipe = &pipe;
      vs.layer = &layer;
      vs.attackIndex = attackIndex;
      vs.attackId = layer.attacks[static_cast<size_t>(attackIndex)].id;
      vs.velocity = strike.velocity;
      // Noises play at their recorded pitch: they are mechanical sounds, not
      // pipe speech, so temperament must not touch them.
      vs.ratio = 1.0;
      vs.gain = juce::Decibels::decibelsToGain(static_cast<float>(layer.gainDb), -100.0f);
      vs.levelIndex = layerLevelIndexOf(layer);
      // The player's voicing of the noise rank: a swell shutter or a blower
      // set quieter in Voicing sounds quieter (#1160). Gain only; a noise
      // keeps its recorded pitch.
      vs.voicingGain = voicingGainOf(rankId, pipe.pipeId);
      // The organ's velocity response reaches noises too, and on every set
      // that declares one it is the NOISE layers that carry it.
      if (layer.velSensMaxAttenDb != 0.0) {
        const double v01 = static_cast<double>(noiseVelocity) / 127.0;
        const double attn = layer.invertVelocitySens ? v01 : 1.0 - v01;
        vs.gain *= juce::Decibels::decibelsToGain(
            static_cast<float>(-std::fabs(layer.velSensMaxAttenDb) * attn), -100.0f);
      }
      // A noise is a one-shot; looping it would leave the console rattling.
      vs.oneShot = true;
      vs.busIndex = busForPipe(pipe.pipeId);
      // A noise belongs to the console, not to a division, so it has no rank
      // routing of its own and stays on the first bus.
      vs.mixBus = 0;
      vs.startOffset = voiceOffset(eventOffset_);
      voices_.startVoice(vs, noteId);
    }
  }
}

MasterpieceProcessor::EngineSuspension::EngineSuspension(MasterpieceProcessor& p) : proc(p) {
  proc.engineSuspended_.store(true);
  // A block that started before the flag was set is still using the engine.
  // It is at most a few milliseconds of work; nothing is changed until it
  // has left.
  while (proc.inAudioCallback_.load() != 0) std::this_thread::yield();
}

MasterpieceProcessor::EngineSuspension::~EngineSuspension() {
  // What the load drew, handed to the window while the blocks still stand
  // aside. A copy the system has no memory for is made at the next block.
  try {
    const std::lock_guard<std::mutex> lock(proc.shownMutex_);
    proc.shownStopsStale_ = proc.shownAllSwitches_ = true;
    proc.copyShown();
  } catch (...) {
  }
  proc.midiStale_.store(proc.midiWrite_.load(std::memory_order_acquire), std::memory_order_release);
  proc.engineSuspended_.store(false);
}

bool MasterpieceProcessor::stopSourcesEngaged(Id stopId) const {
  const auto it = stopSources_.find(stopId);
  if (it == stopSources_.end()) return false;
  for (Id sw : it->second)
    if (net().engaged(sw)) return true;
  return false;
}

void MasterpieceProcessor::processBlock(juce::AudioBuffer<float>& buffer, juce::MidiBuffer& midi) {
  juce::ScopedNoDenormals noDenormals;
  // Counted in before looking at the flag, counted out on every way out.
  inAudioCallback_.fetch_add(1);
  struct Leave {
    std::atomic<int>& count;
    ~Leave() { count.fetch_sub(1); }
  } leave{inAudioCallback_};
  // An organ is being loaded: the render threads, the voices and what is
  // drawn are being rebuilt on the load's thread, and this block touches none
  // of them, down to its last line.
  const bool loading = engineSuspended_.load();
  // The render workers start waking now, while this thread reads MIDI and
  // moves the wind (MP_PARALLEL early=1).
  if (!loading) voices_.alertWorkers();
  buffer.clear();
  ++blockSerial_;
  blocksBegun_.fetch_add(1);
  // A bounce faster than real time (#1466): streamed samples waited for,
  // and the block's time no measure of the computer keeping up.
  const bool offline = isNonRealtime();
  voices_.setWaitForStreams(offline);
  // Samples still coming in: a bounce waits for all of them, and once the
  // last is in and no key waits for one, a start asks nothing more.
  if (!loading && samplesComing_.load(std::memory_order_relaxed)) {
    if (offline) samples_.finishFill(false);
    if (!samples_.mayStillCome() && voices_.awaitedCount() == 0) {
      samplesComing_.store(false, std::memory_order_relaxed);
      voices_.setFilling(false);
    }
  }
  samples_.setRendering(offline);
  hostParams_->onBlock();
  readPluginBuses();

  // Real-time render threads turned on or off, or a new device: the audio
  // thread follows, once. On Windows a plugin leaves its host's thread alone.
  if (const uint32_t g = realtimeGeneration_.load(std::memory_order_relaxed); g != audioThreadGeneration_) {
    audioThreadGeneration_ = g;
#if JUCE_WINDOWS
    const bool ours = wrapperType == wrapperType_Undefined || wrapperType == wrapperType_Standalone;
#else
    constexpr bool ours = true;
#endif
    if (ours)
      audioThread_.store(static_cast<int>(realtime::setAudioThread(realtimeThreads_.load(), blockSeconds_.load())),
                         std::memory_order_relaxed);
  }

  // What this block changed that the window draws, handed over on every way
  // out (a load hands it over itself).
  struct Publish {
    MasterpieceProcessor& p;
    ~Publish() { p.publishShown(); }
  } publish{*this};

  // Timed on every way out too: how long this block took against the time
  // the audio it makes lasts (#120).
  struct Timed {
    Timed(MasterpieceProcessor& owner, double seconds, bool load) : p(owner), budget(seconds), loading(load) {}
    MasterpieceProcessor& p;
    const juce::int64 start = juce::Time::getHighResolutionTicks();
    const double budget;
    const bool loading;
    ~Timed() {
      if (budget <= 0.0) return;
      const double took = juce::Time::highResolutionTicksToSeconds(
          juce::Time::getHighResolutionTicks() - start);
      const int permille = static_cast<int>(1000.0 * took / budget);
      p.audioBlocks_.fetch_add(1, std::memory_order_relaxed);
      p.blockPermille_.record(permille);
      if (permille >= 1000) p.lateBlocks_.fetch_add(1, std::memory_order_relaxed);
      if (!loading && p.liveStats_.load(std::memory_order_relaxed)) {
        p.loadHist_[static_cast<size_t>(loadBucket(permille))].fetch_add(1, std::memory_order_relaxed);
        const auto phases = p.voices_.countPhases();
        p.phaseAttack_.store(phases.attack, std::memory_order_relaxed);
        p.phaseLoop_.store(phases.loop, std::memory_order_relaxed);
        p.phaseRelease_.store(phases.release, std::memory_order_relaxed);
      }
      if (p.blockRendered_.exchange(false, std::memory_order_relaxed)) p.followBlockLoad(permille);
      int worst = p.worstBlockPermille_.load(std::memory_order_relaxed);
      while (permille > worst &&
             !p.worstBlockPermille_.compare_exchange_weak(worst, permille,
                                                          std::memory_order_relaxed)) {}
    }
  } timed(*this, getSampleRate() > 0.0 && !offline ? buffer.getNumSamples() / getSampleRate() : 0.0, loading);
  // The ready lamp, every block: it blinks through a load, when nothing
  // else runs.
  pumpReadyLamp(buffer.getNumSamples());
  // Silence through a load, and the notes that arrive meanwhile are dropped --
  // the organ they were played on is the one being replaced.
  if (loading) {
    midi.clear();
    blocksSkippedForLoad_.fetch_add(1, std::memory_order_relaxed);
    return;
  }
  // The first block of a new organ: the load message from Settings, then the
  // system exclusive sends, go before anything else, so a controller's mode message reaches it before any stop
  // moves and lights a lamp. The other sends follow with the lamps below.
  if (lampsAfterLoad_.load(std::memory_order_acquire)) {
    if (loadMessageDue_.exchange(false, std::memory_order_acq_rel) && !loadMessage_.empty() &&
        (midiOut_ != nullptr || outgoingProbe))
      addMessages(outgoing_, loadMessage_);
    sentValues_.clear();
    displayLines_.clear();  // the displays start over blank with each organ
    emitSends(true);
  }

  // Reset (#1484), at the top of every block, quiet ones too: what the
  // automatic limit learned, the notes it dropped or took, and the engine
  // back to the player's own limit, which the automatic limit lowered.
  if (autoVoicesReset_.exchange(false, std::memory_order_relaxed)) {
    autoVoices_.reset();
    voices_.clearCounters();
    voices_.setPolyphony(playerVoiceLimit_.load(std::memory_order_relaxed));
  }
  // Played while it loads, the organ shares every processor with the load,
  // whose threads stand behind the voices (LoadPriority.h). The automatic
  // limit is on meanwhile, for a computer that falls behind (#1861). Not in a
  // bounce, which waits for its samples.
  if (const bool filling = !offline && samples_.filling().samples > 0; filling != limitedForLoad_) {
    limitedForLoad_ = filling;
    // What the computer held beside a load says nothing of it without one.
    autoVoices_.reset();
    voices_.setPolyphony(playerVoiceLimit_.load(std::memory_order_relaxed));
  }

  // The runtime DSP switch is also a plain parameter, so a host can drop to
  // the simple-WAV path without a rebuild (ADR-005). The organ's own switch
  // is the one that is saved and loaded, so the parameter moves it only when
  // the parameter itself has moved. Copying it in on every block undid the
  // Organ settings tick within one block, and the next save wrote it as off.
  const bool simpleParam = *apvts_.getRawParameterValue("simpleWavOnly") > 0.5f;
  if (simpleParam != simpleParamSeen_) {
    simpleParamSeen_ = simpleParam;
    graph_.engineSwitch.simpleWavOnly = simpleParam;
  }
#if MP_ENABLE_DSP
  // No room plays without DSP: each begins empty when it is back.
  if (graph_.engineSwitch.simpleWavOnly != roomsLeftOut_) {
    roomsLeftOut_ = graph_.engineSwitch.simpleWavOnly;
    convolver_.reset();
    for (auto& room : busConvolvers_)
      if (room != nullptr) room->reset();
  }
#endif

  const bool logBlocks = !blockLog_.empty() && blockLogCount_ < blockLog_.size();
  const auto tick = [] { return juce::Time::getHighResolutionTicks(); };
  const auto us = [](juce::int64 a, juce::int64 b) {
    return static_cast<float>(juce::Time::highResolutionTicksToSeconds(b - a) * 1.0e6);
  };
  const juce::int64 t0 = logBlocks ? tick() : 0;
  const int activeBefore = logBlocks ? voices_.stats().activeVoices : 0;
  const int stolenBefore = logBlocks ? voices_.stats().stolenVoices : 0;
  const int64_t cpu0 = logBlocks ? VoiceEngine::threadCpuNs() : 0;
  const int64_t faults0 = logBlocks ? processPageFaults() : 0;
  int ons = 0, offs = 0;

  // Merge the on-screen keyboard into the same buffer a device would fill, so
  // mouse and MIDI take one identical path.
  keyboardState_.processNextMidiBuffer(midi, 0, buffer.getNumSamples(), true);

  // Recording captures what arrived; playback hands its events back, each with
  // the console it came from, so a take drives exactly the path a live console
  // does. The console is part of what says which manual a note plays, and a
  // take that lost it played on whatever the channel means in the organ's own
  // assignment -- the pedal, whose code there is 1.
  recordRegistration();
  recorder_.process(midi, buffer.getNumSamples(), recordedPlayback_);
  // The score panel's playing merges into the buffer. One atomic load while idle.
  scorePlayer_.process(midi, buffer.getNumSamples());
  // A staff whose manual no channel reaches plays it directly (#1319): the
  // player's console may leave the pedal without a channel, and the score
  // still has a pedal part. Held per manual and key on channel 0, which no
  // device sends.
  playDirectKeys();

  // Then fold the buffer's events, the score panel's among them, into the
  // keyboard state.
  //
  // The state was read above, BEFORE the recorder added anything, so a note
  // played from a file was never in it. Two things read that state and both
  // were quietly wrong because of it: the drawn manuals, which stayed still
  // through an entire recorded performance, and Panic, which had nothing to
  // release and so did nothing at all.
  //
  // injectIndirectEvents is false here: the on-screen keyboard's own events
  // were already merged by the call above, and adding them twice would play
  // every moused note twice.
  keyboardState_.processNextMidiBuffer(midi, 0, buffer.getNumSamples(), false);

  // The recorded events are not in the buffer the host handed us, so the
  // keyboard state is told about them here: the drawn manuals light up
  // through a recorded performance, and Panic has something to release.
  for (const auto& e : recordedPlayback_)
    keyboardState_.processNextMidiEvent(e.message);

  // Panic. Every key on every channel is released, as note-offs, so they take
  // the ordinary path: a voice stopped this way still gets its release sample
  // and the room's own decay, rather than being cut dead.
  //
  // The releases are kept apart from the buffer and sent after the recorded
  // events, so a note a take puts down in this block is released with the
  // rest. Done after the recorder so a stuck note cannot be re-triggered by
  // an event already queued this block.
  panicNotes_.clear();
  const bool panic = releaseAll_.exchange(false, std::memory_order_acq_rel);
  if (panic) {
    // Every key is let go, and the releases below are the organ's.
    takenNotes_.reset();
    takenControllers_.reset();
    for (int ch = 1; ch <= 16; ++ch) {
      for (int note = 0; note < 128; ++note)
        if (keyboardState_.isNoteOn(ch, note))
          panicNotes_.push_back(juce::MidiMessage::noteOff(ch, note));
      keyboardState_.allNotesOff(ch);
    }
  }

  // A block that starts voices wakes the render threads now (#1676): a key
  // of a full registration, or a stop drawn under held keys, starts a
  // thousand voices and more here, a millisecond and a half on a fast
  // computer, and threads woken only at the hand-out after it came up to
  // another millisecond and a half late. Woken now, they come up while the
  // voices start. A note-on is rare beside the blocks: the threads stay
  // asleep through a held chord.
  if (voices_.renderThreads() > 1 && !isNonRealtime()) {
    bool starts = stopsChanged_.load(std::memory_order_relaxed);
    for (const auto meta : midi) {
      if (starts) break;
      starts = meta.getMessage().isNoteOn();
    }
    for (const auto& e : recordedPlayback_) {
      if (starts) break;
      starts = e.message.isNoteOn();
    }
    if (starts) wakeForBlockStarts();
  }

  // A stop drawn or pushed in since the last block reaches the notes already
  // sounding, before this block's own keys are dealt with.
  if (stopsChanged_.exchange(false, std::memory_order_acq_rel)) {
    if (!stopActionNoises_.empty()) followStopActionNoises();
    applyStopChangeToHeldNotes();
  }

  // outgoing_ already holds what the window queued since the last block: a
  // stop clicked on screen or moved by the remote lights its lamp from here.
  juce::int64 t1 = 0, t2 = 0;
  if (logBlocks) {
    for (const auto meta : midi) {
      const auto m = meta.getMessage();
      if (m.isNoteOn()) ++ons;
      else if (m.isNoteOff()) ++offs;
    }
    t1 = tick();
  }
  serviceTestNote();
  handleMidi(midi, buffer.getNumSamples());
  emitScorePageTurns();
  if (archiveOn_.load(std::memory_order_relaxed)) archive_.advance(buffer.getNumSamples());
  if (logBlocks) t2 = tick();
  // And every voice still sounding, once the note-offs above have been dealt
  // with: a note stuck because its note-off was lost, or arrived where the
  // keyboard state did not have it, is in no keyboard state to release, and
  // Panic did nothing for it (#276).
  // A note a drawn switch holds -- a motor or blower noise -- is not stuck,
  // and sounds on.
  // In event mode the network lets the keys go, and their pipes with them;
  // a pipe a drawn switch holds sounds on.
  // The sustain pedal is up after it, whatever it sent last: a pedal whose
  // release was lost held every key played since.
  if (panic) forgetHeldKeys();
  if (panic && eventMode()) {
    eventKeys_.clear();
    eventKeyOrigin_.clear();
    keyMoves_ = true;
    net().releaseAllKeys();
    keyMoves_ = false;
    releaseHeldOrphans(true);
    drainNetworkMoves();
  } else if (panic) {
    voices_.releaseAll([this](uint64_t noteId) {
      for (const auto& [sw, id] : palletNotes_)
        if (id == noteId) return true;
      return false;
    });
    soundingNotes_.clear();
    releaseAllCoupledInputs();
    releaseAllDirectInputs();
    releaseKeySwitches();
  }
  // The organ's timed linkages move by the time this block covers: a stop's
  // action delay, a tremulant starting, a swell shutter catching up with its
  // shoe, a pipe's detune gliding as its key goes down (#811).
  if (timeLinkages_.exchange(false, std::memory_order_acq_rel)) net().setTimed(true);
  if (getSampleRate() > 0.0) net().advance(buffer.getNumSamples() / getSampleRate());
  net().propagate(0, &engagedSwitches_);
  if (eventMode()) drainNetworkMoves();
  if (stagesReady_.load(std::memory_order_acquire)) {
    fireMovedStages();
    if (getSampleRate() > 0.0) keepStartHolds(buffer.getNumSamples() / getSampleRate());
  }
  // A pallet switch that was engaged before the organ went live never moved
  // while pallets listened, so its pipes are opened here, once.
  if (palletsOpenEngaged_.exchange(false, std::memory_order_acq_rel)) {
    if (eventMode()) net().replaySounding();
    else
      for (const auto& [switchId, pipes] : palletPipes_)
        if (net().engaged(switchId)) palletMoved(switchId, true);
  }
  darkenGoneLamps();
  if (lampsAfterLoad_.exchange(false, std::memory_order_acq_rel)) sendLampsAfterLoad();
  emitSends();
  emitPistonLamps();
  // An empty piston's flash runs down the same way; then the pistons lit
  // before it light again (#1692).
  if (emptyLampSamples_ > 0) {
    emptyLampSamples_ = std::max(0, emptyLampSamples_ - buffer.getNumSamples());
    if (emptyLampSamples_ == 0) player_.restoreLit(litBeforeEmpty_);
  }
  // The general cancel's lamp runs down after the sends that showed it.
  if (const int left = cancelLampSamples_.load(std::memory_order_relaxed); left > 0)
    cancelLampSamples_.store(std::max(0, left - buffer.getNumSamples()), std::memory_order_relaxed);
  split_.lamps(outgoing_, midiFeedback_ && (midiOut_ != nullptr || outgoingProbe));

  // LCD text, built on the message thread, joins the same outgoing stream so
  // there is one sender to the port. try_lock rather than lock: a panel line
  // arriving a block late is invisible, and waiting on a message-thread lock
  // here would not be.
  if (midiOut_ != nullptr || virtualDisplays() || outgoingProbe) {
    std::unique_lock<std::mutex> lk(lcdQueueLock_, std::try_to_lock);
    if (lk.owns_lock() && !lcdQueue_.empty()) {
      for (const auto& m : lcdQueue_)
        outgoing_.addEvent(
            juce::MidiMessage(m.data(), static_cast<int>(m.size())), 0);
      lcdQueue_.clear();
    }
  }

  // Anything the console should reflect (lit drawstops, moved shoes).
  sendGathered();

  // Each enclosure renders its own voices and filters only those, so an
  // unenclosed Great stays unenclosed while the Swell shades move.
  const juce::int64 t3 = logBlocks ? tick() : 0;
  renderBuses(buffer);
  const juce::int64 t4 = logBlocks ? tick() : 0;

  // The player's voicing EQ for this organ, on the organ itself: before the
  // room and the master fader. Off, or under "no DSP", it does nothing.
  if (!graph_.engineSwitch.simpleWavOnly)
    voicingEq_.process(buffer.getArrayOfWritePointers(), buffer.getNumChannels(),
                       buffer.getNumSamples());
  // The Equalizer tab's spectrum, with the EQ heard and the room not yet.
  // One atomic load while no window shows it.
  spectrum_.push(buffer.getArrayOfReadPointers(), buffer.getNumChannels(), buffer.getNumSamples());

  // Room before level: the convolver is part of the instrument's sound, and
  // the master fader is the last thing in the chain.
  //
  // Skipped entirely under simpleWavOnly. An FFT convolution is the most
  // expensive thing in this callback by a wide margin, and the switch is
  // called "no DSP" — a machine that needs it needs this gone more than it
  // needs anything else gone.
  // The room of the whole organ, the metronome and the taps belong to the
  // first pair: the one a stereo device has, and the one the buses without
  // device channels of their own are summed into.
  juce::AudioBuffer<float> firstPair(buffer.getArrayOfWritePointers(),
                                     juce::jmin(2, buffer.getNumChannels()), buffer.getNumSamples());
  if (!graph_.engineSwitch.simpleWavOnly) {
    if (offline) convolver_.settleOffline(buffer.getNumSamples(), 5000);
    convolver_.process(firstPair);
  }
  if (logBlocks) {
    const juce::int64 t5 = tick();
    BlockRecord& r = blockLog_[blockLogCount_++];
    r.totalUs = us(t0, t5);
    r.budgetUs = getSampleRate() > 0.0
                     ? static_cast<float>(1.0e6 * buffer.getNumSamples() / getSampleRate())
                     : 0.0f;
    r.preUs = us(t0, t1);
    r.midiUs = us(t1, t2);
    r.controlsUs = us(t2, t3);
    r.windUs = static_cast<float>(blockWindUs_);
    r.renderUs = us(t3, t4) - r.windUs;
    r.dspUs = us(t4, t5);
    r.noteOns = ons;
    r.noteOffs = offs;
    r.activeBefore = activeBefore;
    r.activeAfter = voices_.stats().activeVoices;
    r.stolen = voices_.stats().stolenVoices - stolenBefore;
    const VoiceEngine::BlockTrace bt = voices_.takeBlockTrace();
    r.waitUs = bt.waitNs * 1.0e-3f;
    r.lagUs = bt.startLagNs * 1.0e-3f;
    r.workerWallUs = bt.workerWallNs * 1.0e-3f;
    r.workerCpuUs = bt.workerCpuNs * 1.0e-3f;
    r.stolenUs = bt.stolenNs * 1.0e-3f;
    r.jobs = bt.jobs;
    r.audioCpuUs = (VoiceEngine::threadCpuNs() - cpu0) * 1.0e-3f;
    r.faults = static_cast<int>(processPageFaults() - faults0);
  }

  // The organ's own output trim, before the player's fader: it is part of how
  // this set is meant to sound, not a setting. Folded into the same multiply
  // so it costs nothing, and deliberately NOT gated behind the DSP switch — a
  // constant gain is not an effect, and a slow machine should still hear the
  // set at the level its producer intended.
  masterGlide_.apply(buffer, organTrimGain_ * *apvts_.getRawParameterValue("masterGain"), getSampleRate());

  // The compressor, after the master fader and ahead of the limiter, so
  // its make-up gain is still held under the limiter's ceiling. Off by
  // default and not called while off; a plugin leaves it to the host.
  if (compressor_.enabled() && !hostOwnsOutput_)
    compressor_.process(buffer.getArrayOfWritePointers(), buffer.getNumChannels(),
                        buffer.getNumSamples());

  // The peak limiter, on the final output: after the master fader and
  // before everything that leaves the program. Off by default, and while it
  // is off the call is not made at all, so the output is bit for bit what
  // the engine made. A plugin leaves it to the host's effects.
  if (limiter_.enabled() && !hostOwnsOutput_)
    limiter_.process(buffer.getArrayOfWritePointers(), buffer.getNumChannels(),
                     buffer.getNumSamples());

  // Capture before the metronome. A click track belongs to the practice room,
  // not to the recording.
  // A wider output is folded down to a pair for the recording, each pair's
  // left into the left and its right into the right, so the take holds the
  // whole organ.
  if (buffer.getNumChannels() > 2 && audioRecorder_.isRecording()) {
    const int n = buffer.getNumSamples();
    if (recordScratch_.getNumSamples() < n) recordScratch_.setSize(2, n, false, false, true);
    juce::AudioBuffer<float> folded(recordScratch_.getArrayOfWritePointers(), 2, n);
    folded.clear();
    for (int ch = 0; ch < buffer.getNumChannels(); ++ch) folded.addFrom(ch & 1, 0, buffer, ch, 0, n);
    audioRecorder_.write(folded);
  } else {
    audioRecorder_.write(buffer);
  }

  // The metronome is a monitoring aid, not part of the instrument, so it sits
  // after the master fader and is not affected by it.
  // On its own pair when one is chosen and the device has it (#1415).
  {
    const int pair = metronomePair_.load(std::memory_order_relaxed);
    const int n = buffer.getNumChannels();
    const int first = pair <= 0 ? -1 : hostOwnsOutput_ ? pluginBusFor(pair, n) : (2 * pair + 1 < n ? 2 * pair : -1);
    if (first >= 0) {
      juce::AudioBuffer<float> own(buffer.getArrayOfWritePointers() + first, 2, buffer.getNumSamples());
      metronome_.process(own);
    } else {
      metronome_.process(firstPair);
    }
  }

  // Load-progress taps, if asked for. Audible, post-recording, beside the
  // metronome: the same kind of thing for the same reason.
  maybeLoadTick(firstPair);

  // Under everything and after the recorder, so a recording never carries it.
  addKeepAlive(firstPair);

  // Meter last, so it shows what actually leaves. The rise is instant — a
  // meter that eases upward under-reads exactly when it matters — and the
  // fall is slow, which is what makes a sustained tutti readable.
  //
  // getMagnitude is a SIMD scan and the coefficient was computed once in
  // prepareToPlay, so the whole meter costs one vectorised pass over a block
  // the engine has already touched. It adds no latency whatever: this runs
  // after the audio is finished and only reads it.
  // The loudest of the left outputs on the left and of the right ones on the
  // right: read from the first two channels alone, it stood still for an organ
  // that plays through the others.
  const int chans = buffer.getNumChannels();
  float loudest[2] = {0.0f, 0.0f};
  for (int c = 0; c < chans; ++c) {
    const float block = buffer.getMagnitude(c, 0, buffer.getNumSamples());
    loudest[c & 1] = juce::jmax(loudest[c & 1], block);
    // Any output over full scale, which the sound card cuts: counted, so a
    // reader that looks ten times a second misses none.
    if (block > 1.0f) outOvers_[c & 1].fetch_add(1, std::memory_order_relaxed);
  }
  for (int c = 0; c < 2; ++c) {
    // A mono device must not leave the right lamp lit at whatever it last was.
    peakHeld_[c] = c < chans ? juce::jmax(loudest[c], peakHeld_[c] * meterFall_) : 0.0f;
    outPeak_[c].store(peakHeld_[c], std::memory_order_relaxed);
  }
  soundingVoices_.store(voices_.stats().activeVoices, std::memory_order_relaxed);
  if (voices_.stats().activeVoices > highestVoices_.load(std::memory_order_relaxed))
    highestVoices_.store(voices_.stats().activeVoices, std::memory_order_relaxed);
  // The engine rendered this block: its time says how the computer keeps up.
  blockRendered_.store(true, std::memory_order_relaxed);
}

void MasterpieceProcessor::followBlockLoad(int permille) {
  if (!isNonRealtime()) {
    clockKeeper_.block(permille, voices_.stats().activeVoices);
    blockHints_.block(permille);
  }
  const int player = playerVoiceLimit_.load(std::memory_order_relaxed);
  // Read before the switch: turned off, the limit forgets what it held, and
  // the engine kept it.
  const int before = autoVoices_.cap();
  autoVoices_.setOn(limitedForLoad_ || autoVoicesOn_.load(std::memory_order_relaxed));
  const int cap = autoVoices_.onBlock(permille, voices_.stats().activeVoices, player > 0 ? player : voices_.poolSize());
  // Lowered, the engine's next notes take release tails first; lifted, the
  // player's own limit again.
  if (cap != before) voices_.setPolyphony(cap > 0 ? cap : player);
  autoVoiceCap_.store(cap, std::memory_order_relaxed);
  voicesInTime_.store(autoVoices_.safeVoices(), std::memory_order_relaxed);
}

// While no block renders: at a load, once the live levels know the organ.
void MasterpieceProcessor::sizeStripMeters() {
  const size_t n = stripOffset(LiveLevels::Strip::Mix) + LiveLevels::kMaxMixes;
  stripLevels_.reset(new std::atomic<float>[n]);
  for (size_t i = 0; i < n; ++i) stripLevels_[i].store(0.0f, std::memory_order_relaxed);
  stripPower_.assign(n, 0.0f);
  stripHeld_.assign(n, 0.0f);
  stripLevelCount_ = n;
  stripMeterBlock_ = 0;
  pairPeak_.fill(0.0f);
}

// Audio thread, before a block renders: which slice of the voices the meters
// watch. Each slice is watched for kStripMeterWatchSeconds, long enough for a
// 32' pipe's half period, and the slices are as many as fit in a quarter of a
// second, so every pipe is read once a reading and each block costs the same.
void MasterpieceProcessor::beginStripMeterBlock(int numFrames) {
  stripMetersNow_ = stripMeters_.load(std::memory_order_relaxed) && stripLevelCount_ > 0;
  if (!stripMetersNow_) {
    voices_.setMetering(0, 0);
    return;
  }
  if (stripMeterBlock_ == 0) {
    const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
    const double frames = static_cast<double>(juce::jmax(1, numFrames));
    stripMeterWindow_ = juce::jmax(1, static_cast<int>(std::ceil(kStripMeterWatchSeconds * rate / frames)));
    stripMeterSlices_ = juce::jlimit(
        1, 64, static_cast<int>(rate / kStripMetersPerSecond / (frames * static_cast<double>(stripMeterWindow_))));
  }
  voices_.setMetering(stripMeterBlock_ / stripMeterWindow_, stripMeterSlices_);
}

// A pair's own signal, after its swell boxes and its room: its peak this
// block, kept to the reading. One vectorised pass, only while the strips
// show.
void MasterpieceProcessor::meterPair(int bus, const juce::AudioBuffer<float>& b, int numFrames) {
  if (!stripMetersNow_ || bus < 0 || bus >= LiveLevels::kMaxPairs) return;
  float& peak = pairPeak_[static_cast<size_t>(bus)];
  for (int c = 0; c < juce::jmin(2, b.getNumChannels()); ++c) peak = juce::jmax(peak, b.getMagnitude(c, 0, numFrames));
}

// Audio thread, after a block: once every slice has been watched, each
// pipe's peak, squared, onto its rank, its division and its group. Pipes at
// different pitches add as powers, so a strip reads the square root of the
// sum. The pairs read their own signal's peak.
void MasterpieceProcessor::takeStripMeters() {
  if (stripLevelCount_ == 0) return;
  if (!stripMetersNow_) {
    // Off, the lamps go dark once, then nothing is done.
    if (!stripMetersLit_) return;
    for (size_t i = 0; i < stripLevelCount_; ++i) stripLevels_[i].store(0.0f, std::memory_order_relaxed);
    std::fill(stripHeld_.begin(), stripHeld_.end(), 0.0f);
    pairPeak_.fill(0.0f);
    voices_.takeMeterPeaks([](int, int, float) {});
    stripMeterBlock_ = 0;
    stripMetersLit_ = false;
    return;
  }
  stripMetersLit_ = true;
  if (++stripMeterBlock_ < stripMeterWindow_ * stripMeterSlices_) return;
  stripMeterBlock_ = 0;
  std::fill(stripPower_.begin(), stripPower_.end(), 0.0f);
  const int ranks = liveLevels_.rankCount();
  const size_t divisions = stripOffset(LiveLevels::Strip::Division);
  const size_t groups = stripOffset(LiveLevels::Strip::Group);
  const size_t pairs = stripOffset(LiveLevels::Strip::Pair);
  const size_t mixes = stripOffset(LiveLevels::Strip::Mix);
  voices_.takeMeterPeaks([&](int rank, int, float peak) {
    const float p = peak * peak;
    if (rank >= 0 && rank < ranks) {
      stripPower_[static_cast<size_t>(rank)] += p;
      const int d = liveLevels_.rankDivision(rank);
      if (d >= 0) stripPower_[divisions + static_cast<size_t>(d)] += p;
      const int g = liveLevels_.rankGroup(rank);
      if (g >= 0) stripPower_[groups + static_cast<size_t>(g)] += p;
      const int m = liveLevels_.rankMix(rank);
      if (m >= 0) stripPower_[mixes + static_cast<size_t>(m)] += p;
    }
  });
  // A pair is the end of the desk: it reads what leaves, after the organ's
  // own trim and the master volume (#1047). Measured before them, a master
  // at -15 dB left the pair lamps 15 dB above the output, lit red.
  const float out = organTrimGain_ * *apvts_.getRawParameterValue("masterGain");
  for (size_t b = 0; b < pairPeak_.size(); ++b) {
    const float peak = pairPeak_[b] * out;
    stripPower_[pairs + b] = peak * peak;
    pairPeak_[b] = 0.0f;
  }
  // Each reading stands until the next one: the lamps step, about four
  // times a second.
  for (size_t i = 0; i < stripLevelCount_; ++i) {
    stripHeld_[i] = std::sqrt(stripPower_[i]);
    if (stripHeld_[i] < 1.0e-6f) stripHeld_[i] = 0.0f;
    stripLevels_[i].store(stripHeld_[i], std::memory_order_relaxed);
  }
}

void MasterpieceProcessor::setContinuousControl(Id controlId, int value) {
  setControlValue(controlId, value);
}

void MasterpieceProcessor::openSwellBoxes() {
  for (const auto& [id, box] : model_.enclosures) {
    if (box.continuousControlId == 0) continue;
    const auto c = model_.continuousControls.find(box.continuousControlId);
    if (c != model_.continuousControls.end() && c->second.rememberState && c->second.imageSetInstanceId != 0) continue;
    setControlValue(playerControlFor(box.continuousControlId), 127);
  }
}

Id MasterpieceProcessor::playerControlFor(Id controlId) const {
  Id at = controlId;
  std::vector<Id> path{at};
  for (;;) {
    // Prefer a feeder the player can click, since that is the one drawn on
    // the console; otherwise any unconditional one will do.
    Id next = 0;
    for (const auto& l : model_.controlLinkages) {
      if (l.destControlId != at || l.conditionSwitchId != 0 || l.sourceControlId == 0)
        continue;
      const auto cit = model_.continuousControls.find(l.sourceControlId);
      const bool clickable = cit != model_.continuousControls.end() && cit->second.clickable;
      if (next == 0 || clickable) next = l.sourceControlId;
      if (clickable) break;
    }
    if (next == 0) return at;
    // Controls that feed each other, as a drawn pedal and a simple jamb's copy
    // of it do: every one of the ring gives the same answer, the one drawn,
    // else the lowest id.
    if (const auto ring = std::find(path.begin(), path.end(), next); ring != path.end()) {
      Id best = *ring;
      const auto drawn = [this](Id id) {
        const auto c = model_.continuousControls.find(id);
        return c != model_.continuousControls.end() && c->second.clickable && c->second.imageSetInstanceId != 0;
      };
      for (auto it = ring; it != path.end(); ++it)
        if ((drawn(*it) && !drawn(best)) || (drawn(*it) == drawn(best) && *it < best)) best = *it;
      return best;
    }
    path.push_back(next);
    at = next;
  }
}

namespace {
// Phase timing for a load. A load is the one operation a player actually
// waits on, and "it took a while" is not a diagnosis: on a slow disk the
// same organ can spend its time in the XML, in the artwork or in the audio,
// and only the split says which. juce::Logger is a no-op until the host
// installs one (Masterpiece --log), so this costs a clock read otherwise.
struct LoadPhases {
  void mark(const char* phase) {
    const double now = juce::Time::getMillisecondCounterHiRes();
    juce::Logger::writeToLog("load: " + juce::String(phase).paddedRight(' ', 14)
                             + juce::String(now - last_, 1) + " ms");
    last_ = now;
  }
  double started_ = juce::Time::getMillisecondCounterHiRes();
  double last_ = started_;
  double sinceStart() const {
    return juce::Time::getMillisecondCounterHiRes() - started_;
  }
};
}  // namespace

void MasterpieceProcessor::leaveNoOrgan() {
  voices_.reset();
  samples_.clear();
  model_ = OrganModel{};
  setVoicingTarget(VoicingTarget{});
  couplers_.reset(model_);  // it reads the organ's own key actions
  pipeById_.clear();
  // The noises of the stops name pipes of the model that went: the next block
  // would have played one for every stop that was drawn.
  engagedStops_.clear();
  buildActionNoises();
  // The organ is not loaded, so nothing may name its files after it: with
  // loadedOdf_ still set, organFile() took the name from this empty model,
  // the next load read its settings from a file that does not exist, and
  // the next save wrote that over the real one -- the stops left out came
  // back after a cancelled load (#129).
  setLoadedOdf({});
  // Nor does the last organ's MIDI map belong to anything: the console's own
  // buttons stay, as at a start with no organ.
  consoleMidiRead_.store(false, std::memory_order_release);
  readConsoleMidi();
}

// For anything that reads the model from another thread (the control API):
// hands off while this runs, and a new session once it has.
// The ready lamp lights for an organ that can be played: a load for the
// console only leaves it dark (#764).
struct MasterpieceProcessor::Loading {
  MasterpieceProcessor& p;
  const bool samples;
  const bool readyBefore;
  // The organ before: this load has not come to touch it.
  bool organStays;
  bool done = false;  // it brought an organ
  // The engine stands aside from the moment it does, and while what a load
  // that threw has left half built is cleared away.
  std::optional<EngineSuspension> still;

  Loading(MasterpieceProcessor& proc, bool withSamples)
      : p(proc), samples(withSamples), readyBefore(proc.organReady_.load(std::memory_order_acquire)),
        organStays(proc.loadedOdf_ != juce::File()) {
    // Whoever starts a load clears the cancel flag, so a Cancel that arrived
    // after the previous load already finished cannot kill this one. A load
    // announced beforehand cleared it then.
    if (!p.organLoading_.exchange(true, std::memory_order_acq_rel))
      p.loadProgress_.cancelled.store(false, std::memory_order_release);
  }
  ~Loading() {
    still.reset();
    // The organ loaded is the project's from now on. One that could not be
    // read, its disk away, leaves the project the organ it names.
    if (done) {
      const std::lock_guard<std::mutex> lk(p.organNameLock_);
      p.projectOdf_ = juce::File();
    }
    p.organReady_.store(organStays ? readyBefore : samples && p.loadedOdf_ != juce::File(),
                        std::memory_order_release);
    p.organLoads_.fetch_add(1, std::memory_order_acq_rel);
    p.organLoading_.store(false, std::memory_order_release);
  }
};

MasterpieceProcessor::LoadResult MasterpieceProcessor::loadOrgan(
    const juce::File& odfFile, int64_t maxFramesPerSample, bool graphicsOnly) {
  Loading loading(*this, !graphicsOnly);
  const juce::File runningBefore = runningOrgan_;
  // A load runs on a thread of its own, where an exception would end the
  // program. Whatever throws -- the system refusing memory, a definition the
  // parser chokes on -- the load fails and says so, and the program goes on.
  // The engine's suspension and the loading flags undo themselves on the way
  // out; the stage table and the pallets stay off from the load's start, so
  // nothing half-built sounds.
  auto failed = [&](const std::string& why) {
    juce::Logger::writeToLog("load: FAILED: " + juce::String(why));
    try {
      if (loading.organStays) {
        // Thrown while the next definition was read ahead: the organ on the
        // console plays on, and is the one a crash would name again.
        if (runningOrgan_ != runningBefore) {
          runningOrgan_ = runningBefore;
          writeGlobalFile();
        }
      } else {
        if (!loading.still) loading.still.emplace(*this);
        leaveNoOrgan();
      }
    } catch (...) {
    }
    LoadResult r;
    r.memoryLow = why.rfind("out of memory", 0) == 0;
    r.outOfMemory = r.memoryLow;
    r.error = why;
    return r;
  };
  try {
    auto r = loadOrganUnguarded(odfFile, maxFramesPerSample, graphicsOnly, loading);
    loading.done = r.ok;
    return r;
  } catch (const std::bad_alloc&) {
    return failed("out of memory: the system refused memory while loading this organ");
  } catch (const std::exception& e) {
    return failed(std::string("the organ could not be loaded: ") + e.what());
  } catch (...) {
    return failed("the organ could not be loaded");
  }
}

MasterpieceProcessor::LoadResult MasterpieceProcessor::loadOrganUnguarded(
    const juce::File& odfFile, int64_t maxFramesPerSample, bool graphicsOnly, Loading& loading) {
  {
    // The displays show which organ is loading (#1656).
    const std::lock_guard<std::mutex> lk(organNameLock_);
    loadingName_ = organTitle(odfFile).toStdString();
  }
  LoadResult result;
  LoadPhases phases;

  // The tap thresholds start over, so the first 10% of this load taps rather
  // than whatever the last one reached.
  loadTickNext_.store(10, std::memory_order_release);
  // An archive's stages, when there were any, came before this point and
  // keep their times; the rest start from nothing.
  for (auto p : {LoadProgress::Phase::ReadingDefinition, LoadProgress::Phase::BuildingWind,
                 LoadProgress::Phase::WiringConsole, LoadProgress::Phase::FindingSamples,
                 LoadProgress::Phase::ReadingCache, LoadProgress::Phase::LoadingSamples,
                 LoadProgress::Phase::Preparing})
    loadProgress_.phaseMs[static_cast<size_t>(p)].store(0, std::memory_order_relaxed);
  loadProgress_.beginPhase(LoadProgress::Phase::ReadingDefinition);

  // An organ on the console stays as it is, playing and with its settings,
  // until the next one's definition is read: a file that is gone, or one that
  // cannot be read, left it silent, and its settings with the other organ's,
  // which the next change saved over its own.
  if (!odfFile.existsAsFile()) {
    result.error = "no such file: " + odfFile.getFullPathName().toStdString();
    return result;
  }

  // The path the definition is known by. A native file chooser can hand back
  // a symlinked OrganDefinitions already resolved, which loses the folder its
  // packages sit beside; when the file lies under a known library's linked
  // OrganDefinitions, the path is rebuilt through that link. Everything below
  // -- the root, the settings, the cache and the organ to reopen -- uses it.
  const auto asKnown = [this](const juce::File& odf) {
    std::vector<std::string> libraryRoots;
    libraryRoots.reserve(libraries_.size());
    for (const auto& library : libraries_)
      libraryRoots.push_back(library.getFullPathName().toStdString());
    return juce::File(mp::restoreLogicalOdfPath(odf.getFullPathName().toStdString(), libraryRoots));
  };
  // A Hauptwerk set puts its definitions in <root>/OrganDefinitions and its
  // audio in <root>/OrganInstallationPackages, so the root is the definition's
  // grandparent. deriveOrganRoot (mp_core, shared with the loader so the two
  // never disagree) also copes with a set that has been reorganised with
  // symlinks -- OrganDefinitions or OrganInstallationPackages relocated onto
  // another drive -- where the plain parent walk can land somewhere that no
  // longer has OrganInstallationPackages beside it.
  const auto rootOf = [](const juce::File& odf) {
    return juce::File(mp::deriveOrganRoot(odf.getFullPathName().toStdString()));
  };
  // What a definition is read with: a folder the player named for this organ
  // wins over anything derived from the definition's own path. Some layouts
  // cannot be worked out from the path at all: a link followed on the way in
  // can leave the definition in a tree that holds no packages, and only the
  // player knows where they are.
  const auto readingWith = [&](const juce::File& odf, const juce::File& folder, bool pitch, bool filter) {
    OdfLoader::Options o;
    o.organRootDir = (folder.isDirectory() ? folder : rootOf(odf)).getFullPathName().toStdString();
    o.reportUnreadFields = reportUnreadFields_;
    o.grandOrgueTremulantPitch = pitch;
    o.grandOrgueSwellFilter = filter;
    return o;
  };
  OdfLoader::Options opts;
  OrganModel loaded;
  const auto readDefinition = [&](const juce::File& odf) {
    result.diagnostics = {};
    OdfLoader loader;
    if (loader.load(odf.getFullPathName().toStdString(), opts, loaded, result.diagnostics)) return true;
    result.error = result.diagnostics.errors.empty()
                       ? "the organ definition could not be parsed"
                       : result.diagnostics.errors.front();
    for (const auto& e : result.diagnostics.errors)
      juce::Logger::writeToLog("load: " + juce::String::fromUTF8(e.c_str()));
    return false;
  };
  // Written before the load can crash, cleared only by a clean exit.
  const auto markRunning = [&](const juce::File& organ) {
    if (!crashGuard_ || graphicsOnly || runningOrgan_ == organ) return;
    runningOrgan_ = organ;
    writeGlobalFile();
  };
  // Read ahead while that organ plays, with what this one would be read with
  // as far as is known yet.
  bool readAhead = false;
  if (loading.organStays) {
    const juce::File next = asKnown(odfFile), before = runningOrgan_;
    const bool again = next == loadedOdf_;
    opts = readingWith(next, again || isOverridden("root") ? organRootOverride_ : juce::File(),
                       again && goTremulantPitch_, again && goSwellFilter_);
    markRunning(odfFile);
    if (!readDefinition(next)) {
      markRunning(before);
      return result;
    }
    readAhead = true;
    loading.organStays = false;
  }

  // The organ being left keeps what the player just set on it: the file is
  // named after the organ that is loaded, which is about to change.
  saveRememberedStateIfPending();
  // The organ being left unloads: its message goes out first (#565).
  sendUnloadMessage();
  // Settings restored from an archive are what this load reads; from here
  // on the program saves again.
  releaseSaves();
  // The audio thread keeps running through a load; keep it off the stage
  // table until it has been rebuilt for the new organ.
  stagesReady_.store(false, std::memory_order_release);
  // Starting the organ moves switches -- the blower, the init controls -- and
  // those can open pallets. No pallet may start a voice before the new
  // organ's audio is in place.
  palletsLive_.store(false, std::memory_order_release);
  palletsOpenEngaged_.store(false, std::memory_order_release);
  timeLinkages_.store(false, std::memory_order_release);

  // From here to the end the engine is being replaced -- the settings and
  // routing first, then the model and everything built from it -- so the
  // audio thread stands aside until the load is over, however it ends.
  loading.still.emplace(*this);
  // A device change from here on waits for this load (see prepareToPlay).
  const LoadHoldsEngine holds(*this);
  // No key of the old organ is held for a capture any more, and no capture
  // waits: a learn begun for the old organ's stops and manuals must not be
  // written into this one's, nor one it has taken.
  takenNotes_.reset();
  takenControllers_.reset();
  forgetHeldKeys();
  takePending_.store(false, std::memory_order_release);
  takenFor_ = MidiCapture::None;
  endCaptureLocked();

  // What this organ was last set to. Has to happen before a byte of audio is
  // read: the resident format, streaming and the preload head all decide how
  // the samples are read and cannot be changed afterwards.
  //
  // `loadedOdf_` is deliberately NOT set yet. organFile() takes it matching
  // as licence to name the file from organKey(), which reads model_ — and the
  // model is parsed further down. Setting it here made the reader look for a
  // file under the previous organ's name (or none at all) while the writer
  // used this one's, so nothing ever loaded back. Leaving it unset sends the
  // lookup through organKeyFor(), which parses the header only and is what
  // that function exists for.
  loadGlobalDefaults();
  // The fader belongs to the organ about to load, not the one just left.
  // Neither file below is guaranteed to mention "gain" — an organ that was
  // never touched simply has no line for it. Such an organ starts at the
  // volume in force, never above the starting volume, 0 dB unless the player
  // set one (#1342, D#1774): a player who turned down to -40 dB before
  // opening an organ for the first time stays there, and one left boosted on
  // the last organ does not start the next one louder. After the defaults,
  // which hold the starting volume.
  if (auto* p = apvts_.getParameter("masterGain")) {
    const float now = *apvts_.getRawParameterValue("masterGain");
    p->setValueNotifyingHost(p->convertTo0to1(std::min(now, startGain())));
  }
  seedSampleLibraries();

  // After the defaults, which hold both: the ceiling a player set, and the
  // rest of the global file, which writing the marker rewrites around.
  // The samples of this load may take up to the memory ceiling, and no more.
  // The voices are made from the same memory: what the pool will hold is
  // taken off what the samples may.
  armLoadBudget(graphicsOnly);
  markRunning(odfFile);

  const juce::File effectiveOdf = asKnown(odfFile);
  const juce::File root = rootOf(effectiveOdf);
  loadSettingsFor(effectiveOdf);
  // The Loading tab's choices, kept for this session, win over the file for
  // the organ they were made for.
  if (sessionLoading_ && sessionLoading_->organ == effectiveOdf) {
    const auto& c = *sessionLoading_;
    samples_.setStorage(c.storage);
    samples_.setLoadMono(c.mono);
    samples_.setCodeSamples(c.code);
    samples_.setCodeLevel(c.level);
    samples_.setCodeLossy(c.lossy);
    monoPedal_ = c.monoPedal;
    samples_.setShortReleases(c.shortReleases);
    samples_.setStreamReleases(c.stream);
    samples_.setStreamHeadFrames(c.streamHead);
    samples_.setStreamHeadPercent(c.streamHeadPercent);
    releaseBufferSeconds_ = c.releaseBuffer;
    preloadHead_ = c.preload;
    sparseEvery_ = c.sparse;
    samples_.setSparseEvery(c.sparse);
    programCouplers_ = c.programCouplers;
    bassCouplers_ = c.bassCouplers;
    goTremulantPitch_ = c.goTremulantPitch;
    goSwellFilter_ = c.goSwellFilter;
    graph_.engineSwitch = c.engine;
    samples_.setLoadSampleRate(c.rate);
    samples_.setReleaseChoice(c.releases);
    samples_.setReleaseMaxMs(c.releaseMs);
    setReleaseCutoffDb(c.releaseCutoffDb);
    juce::Logger::writeToLog("load: using the Loading choices kept for this session");
  } else {
    sessionLoading_.reset();
  }
  // The switch is as this organ's files left it; a host sees the same.
  mirrorSimpleWavParameter();

  if (organRootOverride_.isDirectory())
    juce::Logger::writeToLog("load: organ root set by hand: " +
                             organRootOverride_.getFullPathName());
  // Read ahead it is at hand, unless this organ's own file says to read it in
  // another way.
  const OdfLoader::Options ahead = opts;
  opts = readingWith(effectiveOdf, organRootOverride_, goTremulantPitch_, goSwellFilter_);
  if (!readAhead || ahead.organRootDir != opts.organRootDir ||
      ahead.grandOrgueTremulantPitch != opts.grandOrgueTremulantPitch ||
      ahead.grandOrgueSwellFilter != opts.grandOrgueSwellFilter) {
    if (!readDefinition(effectiveOdf)) {
      if (readAhead) leaveNoOrgan();
      return result;
    }
  }

  // What the reader could not use in the definition -- a GrandOrgue .organ
  // edited by hand, a table it does not know -- goes to the log, at most 50
  // lines, so a player can see why something is missing (#1012). A package
  // not installed is the load's own business further down.
  {
    int logged = 0, more = 0;
    for (const auto& w : result.diagnostics.warnings) {
      if (w.find("from package ") != std::string::npos) continue;
      if (logged < 50) {
        juce::Logger::writeToLog("load: " + juce::String::fromUTF8(w.c_str()));
        ++logged;
      } else {
        ++more;
      }
    }
    if (more > 0) juce::Logger::writeToLog("load: and " + juce::String(more) + " more warning(s) of the same kind");
  }

  phases.mark("odf parse");
  grandOrgueSet_ = isGrandOrgueDefinition(effectiveOdf.getFullPathName().toStdString());
  if (!result.diagnostics.latchedDrawstops.empty())
    juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(result.diagnostics.latchedDrawstops.size())) +
                             " drawstop switch(es) the definition marks momentary latch");

  // Publish the model before the audio, so a note-on during loading resolves
  // pipes that simply have no sound yet rather than reading a half-built map.
  // The definition parsed, so its package ids are known. If the root worked
  // out from the path does not hold them -- both standard folders linked to
  // unrelated drives is the reported case, and no path can bridge that -- ask
  // the libraries this machine knows about.
  if (!organRootOverride_.isDirectory()) {
    const juce::File derived(opts.organRootDir);
    const auto packages = derived.getChildFile("OrganInstallationPackages");
    if (!packages.isDirectory()) {
      seedSampleLibraries();
      const juce::File lib = libraryHolding(loaded);
      if (lib.isDirectory()) {
        opts.organRootDir = lib.getFullPathName().toStdString();
        juce::Logger::writeToLog("load: packages found in a known library: " +
                                 lib.getFullPathName());
      }
    }
  }

  // The organ being left: what was played on it, while its name is known.
  savePlayedPipes(true);
  pipeStarts_.clear();
  model_ = std::move(loaded);
  // The rank chosen for voicing was the last organ's: a console's voicing
  // button would have moved whichever rank has its number here.
  setVoicingTarget(VoicingTarget{});
  // The pipes by id, for the sparse loading. Rebuilt here because the pipes
  // are new: the old ones belong to the organ being left.
  buildPipeIndex();
  // And the ranks behind the pallets, named for their stops: the faders and
  // the wind sway of their divisions, the stops left out and the order the
  // ranks load in go by them.
  unshippedRanks_.clear();
  findPalletStops();
  // The releases the player chose to load, before anything reads them.
  if (samples_.releasesLoaded() != SampleLibrary::ReleaseChoice::All) {
    SampleLibrary::pruneReleases(model_, samples_.releasesLoaded());
    juce::Logger::writeToLog(juce::String("load: releases: ") +
                             (samples_.releasesLoaded() == SampleLibrary::ReleaseChoice::Longest  ? "the longest only"
                              : samples_.releasesLoaded() == SampleLibrary::ReleaseChoice::Shortest ? "the shortest only"
                                                                                                    : "none"));
  }
  if (samples_.releaseMaxMs() > 0)
    juce::Logger::writeToLog("load: releases kept up to " + juce::String(samples_.releaseMaxMs()) + " ms");
  organRootDir_ = opts.organRootDir;
  artworkRoots_.clear();
  // A console-only load joins no packages: the images come from where the
  // last whole load found them.
  if (graphicsOnly) findConsoleImages(organRootDir_, root.getFullPathName().toStdString(), {});
  setLoadedOdf(effectiveOdf);
  readPlayedPipes();
  favourites_.organs.markUsed(loadedOdf_.getFullPathName().toStdString(), juce::Time::currentTimeMillis() / 1000);

  // Console click -> stop. Without this a drawstop would move on screen and
  // the organ would stay silent, which is the worst of both.
  stopBySwitch_.clear();
  alternateStopsBySwitch_.clear();
  for (const auto& [stopId, stop] : model_.stops)
    for (const StopRankEntry& e : stop.ranks)
      if (e.alternateRankId != 0 && e.alternateSwitchId != 0 && e.retriggerOnAlternate)
        alternateStopsBySwitch_[e.alternateSwitchId].push_back(stopId);
  for (const auto& [stopId, stop] : model_.stops)
    if (stop.controllingSwitchId != 0)
      stopBySwitch_[stop.controllingSwitchId].push_back(stopId);
  // By number, which the model's tables do not keep.
  for (auto* bySwitch : {&stopBySwitch_, &alternateStopsBySwitch_})
    for (auto& [switchId, stops] : *bySwitch) std::sort(stops.begin(), stops.end());

  // The organ's switch wiring, solved once from the declared defaults. An
  // organ that ships with its blower running or a unison coupler drawn comes
  // up that way rather than needing the player to find a switch nobody told
  // them about.
  phases.mark("model: stop map");
  // The key flow is walked before the switches are wired, because the
  // program couplers are switches of the organ's own, and the coupler
  // matrix has to know which divisions a player can play before it can
  // offer the couplers between them. The coupled inputs follow it: a coupler
  // to a keyboard reaches the divisions the matrix says that keyboard plays.
  couplers_.reset(model_);
  buildCouplerInputs();
  buildProgramCouplers();
  // The network the organ plays through, legacy or event, for this load.
  {
    const bool event = networkOverride_.has_value()
                           ? *networkOverride_ == OrganNetwork::Kind::Event
                           : networkFromEnvironment() != 0;
    network_ = event ? static_cast<OrganNetwork*>(&eventNetwork_) : static_cast<OrganNetwork*>(&legacyNetwork_);
    // In event mode the network plays the keys, pipes and stage switches,
    // and tells the processor what moved (NetworkSink).
    networkSink_.owner = this;
    eventNetwork_.setListener(&networkSink_);
    eventNetwork_.setDrivesStages(true);
    eventNetwork_.setRules(NetworkRules::fromEnvironment());
    networkMoves_.clear();
    networkMoves_.reserve(kNetworkMoves);
    eventKeys_.clear();
    eventKeyOrigin_.clear();
    eventKeys_.reserve(256);
    eventSounding_.clear();
    size_t pipes = 0;
    for (const auto& [rankId, rank] : model_.ranks) pipes += rank.pipes.size();
    eventSounding_.reserve(pipes);
    makeChordRoom();
    heldOrphans_.clear();
  }
  net().resetSwitches(model_);
  // The program's own couplers, in event mode: each a key action from every
  // keyboard whose own division it couples to (CouplerMatrix's depth-0 rule).
  if (eventMode()) {
    std::vector<ProgramCouplerSpec> specs;
    for (const auto& [kb, keyboard] : model_.keyboards) {
      (void)keyboard;
      const Id own = couplers_.primaryDivisionFor(kb);
      if (own == 0) continue;
      for (const auto& c : programCouplersList_)
        if (c.destDivision == own) specs.push_back({c.switchId, kb, c.srcDivision, c.shift, c.extreme});
    }
    net().setProgramCouplers(specs);
  }
  // Where the player left the switches the organ remembers, set as the player
  // would so their wiring follows: Nancy's "start blower on organ load" is
  // read by the controls that start the blower further down.
  hasRememberedState_ = false;
  for (const auto& [id, s] : model_.switches)
    if (s.rememberState) hasRememberedState_ = true;
  for (const auto& [id, c] : model_.continuousControls)
    if (c.rememberState) hasRememberedState_ = true;
  for (const auto& [id, on] : pendingSwitchStates_) {
    const auto it = model_.switches.find(id);
    if (it == model_.switches.end() || !it->second.rememberState || !it->second.latching)
      continue;
    net().set(id, on);
  }
  // The state the player saved with saveCurrentState(): applied whatever the
  // organ marks as remembered, since the player asked for exactly this.
  // A computed switch is left to its inputs: a Function gate set on by an
  // earlier save held its stop drawn with every input off (#1573).
  for (const auto& [id, on] : snapshotStates_) {
    const auto it = model_.switches.find(id);
    if (it != model_.switches.end() && it->second.latching && !it->second.computed) net().set(id, on);
  }
  // What the player keeps on is in from the start, whatever was saved (#1832).
  for (Id id : keptOn_) {
    const auto it = model_.switches.find(id);
    if (it != model_.switches.end() && it->second.latching && !it->second.computed) net().set(id, true);
  }
  // A saved stop that a switch draws follows its switch, restored above: on
  // its own it would sound with its knob in, and no cancel could take it off
  // (#1491, Alessandria's GrandOrgue stops, each drawn by a knob and the
  // blower). Only a stop no switch draws is set here.
  for (Id id : snapshotStops_)
    if (const auto st = model_.stops.find(id); st != model_.stops.end() && st->second.controllingSwitchId == 0)
      engagedStops_.insert(id);
  followEngaged();
  networkMoves_.clear();
  shownStale_ = shownStopsStale_ = true;
  buildPalletIndex();

  // Continuous controls. This was never reset, so the bank held no model and
  // no values: every shoe read as absent, shutterFor() answered "fully open"
  // for everything, and no swell pedal did anything. It looked healthy from
  // the outside because a stuck-open enclosure sounds like an organ.
  phases.mark("model: switches");
  phases.mark("model: switch solve");
  // A switch-built regulator's start-up runs in time once the organ is live
  // (#1121).
  const std::unordered_set<Id> windStart = WindSolver::relayStartControls(model_);
  // The player's crescendo pedal, on an organ with no crescendo of its own
  // (#1221): a GrandOrgue set leaves it to GrandOrgue's, and declares none.
  // On every organ when the player asks for it (D#1812).
  // An organ's own has three steps or more behind one control, as the
  // panel's Expression section reads it.
  {
    StageSwitchBank own;
    own.reset(model_);
    size_t steps = 0;
    for (Id id : own.stagedControls()) steps = std::max(steps, own.stepCount(id));
    playerCrescendo_ = 0;
    organCrescendo_ = steps >= 3 ? own.crescendoControl() : 0;
    if ((steps < 3 || playersCrescendoAlways_) && model_.continuousControls.count(kPlayerCrescendoId) == 0) {
      ContinuousControl c;
      c.controlId = kPlayerCrescendoId;
      c.name = "Crescendo";
      model_.continuousControls[c.controlId] = std::move(c);
      playerCrescendo_ = kPlayerCrescendoId;
    }
  }
  net().resetControls(model_, windStart.empty() ? nullptr : &windStart);

  // Now, and not before: reset() has just put every control at the organ's
  // default, so positions restored from the player's file go on top of it.
  // Only controls the organ marks as remembered are ever written, so this
  // cannot resurrect a swell shoe or a crescendo from a previous session.
  for (const auto& [id, v] : pendingControlValues_) {
    const auto it = model_.continuousControls.find(id);
    if (it == model_.continuousControls.end() || !it->second.rememberState)
      continue;
    net().setValue(id, v);
  }
  // Settle the whole graph once, WITH the switch states.
  //
  // ContinuousControlBank::reset() propagates too, but it knows no switches,
  // so every conditional linkage is skipped — and a set's tremulant crossfade
  // is built entirely out of those. Azzio pairs them: one linkage fires while
  // switch 49 is engaged and its partner while it is not, swapping two levels
  // between the normal and tremmed scaling controls. Without this call both
  // sit at their declared defaults and the crossfade never happens.
  net().propagate(0, &engagedSwitches_);
  // What the load moved is the starting state, not moves to follow.
  networkMoves_.clear();

  // Pistons. The organ's own setter is the switch Hauptwerk assigns code 12,
  // "Comb. Master Capture"; an organ without one leaves capture to the UI.
  phases.mark("model: controls");
  // Five seconds on a large set, and it used to report itself as
  // "reading the organ definition", which was finished long before.
  loadProgress_.beginPhase(LoadProgress::Phase::BuildingWind);
  combinations_.reset(model_);

  // The wind system. Indices are assigned once, in a stable order, so a voice
  // started in one block still points at the right chest in the next.
  wind_.setBellowsBoard(graph_.engineSwitch.enableBellowsBoard);
  wind_.reset(model_);
  windOrder_.clear();
  windIndexOf_.clear();
  pipeWindIndex_.clear();
  clearPipeStarts();
  for (const auto& [id, wc] : model_.wind) {
    if (wc.infiniteVolume) continue;
    windOrder_.push_back(id);
  }
  std::sort(windOrder_.begin(), windOrder_.end());
  windGauges_.clear();
  for (const auto& [id, wc] : model_.wind)
    if (wc.pressureOutputControlId != 0 &&
        model_.continuousControls.count(wc.pressureOutputControlId) != 0)
      windGauges_.emplace_back(id, wc.pressureOutputControlId);
  std::sort(windGauges_.begin(), windGauges_.end());
  // The gauges whose linkages reach a valve of the wind itself carry every
  // change along (#1121); the others wake the graph by the eighth of a step.
  {
    std::unordered_set<Id> feeds;
    for (const auto& v : wind_.controlValves()) feeds.insert(v.controlId);
    for (bool grew = !feeds.empty(); grew;) {
      grew = false;
      for (const ContinuousControlLinkage& l : model_.controlLinkages)
        if (feeds.count(l.destControlId) != 0 && feeds.insert(l.sourceControlId).second) grew = true;
      for (const ContinuousControlDoubleLinkage& l : model_.controlDoubleLinkages)
        if (feeds.count(l.destControlId) != 0) {
          if (feeds.insert(l.firstControlId).second) grew = true;
          if (feeds.insert(l.secondControlId).second) grew = true;
        }
    }
    windGaugeWake_.assign(windGauges_.size(), 1.0 / 8.0);
    for (size_t i = 0; i < windGauges_.size(); ++i)
      if (feeds.count(windGauges_[i].second) != 0) windGaugeWake_[i] = 0.0;
  }
  // Moving reservoir boards (#812) report their height; empty while off.
  windBoards_.clear();
  for (const auto& [compartment, control] : wind_.extensionOutputs())
    if (model_.continuousControls.count(control) != 0) windBoards_.emplace_back(compartment, control);
  for (size_t i = 0; i < windOrder_.size(); ++i)
    windIndexOf_[windOrder_[i]] = static_cast<int>(i);
  windMods_.assign(windOrder_.size(), VoiceEngine::WindMod{});
  // The wind sway's waves: one per division, in id order, and the last wave
  // for ranks in none. Each starts at a phase of its own.
  {
    std::vector<Id> divisions;
    for (const auto& [id, d] : model_.divisions) divisions.push_back(id);
    std::sort(divisions.begin(), divisions.end());
    std::unordered_map<Id, int> divisionIndex;
    for (size_t i = 0; i < divisions.size(); ++i) divisionIndex[divisions[i]] = static_cast<int>(i);
    rankSwayIndex_ = divisionOfRanks(divisionIndex);
    swayChannels_ = static_cast<int>(divisions.size()) + 1;
    swayPhaseA_.assign(static_cast<size_t>(swayChannels_), 0.0);
    swayPhaseB_.assign(static_cast<size_t>(swayChannels_), 0.0);
    for (int i = 0; i < swayChannels_; ++i) {
      swayPhaseA_[static_cast<size_t>(i)] = 6.283185307179586 * (pipeDetuneOffset(Id(1000 + i)) * 0.5 + 0.5);
      swayPhaseB_[static_cast<size_t>(i)] = 6.283185307179586 * (pipeDetuneOffset(Id(2000 + i)) * 0.5 + 0.5);
    }
    swayRatios_.assign(static_cast<size_t>(swayChannels_), 1.0);
  }
  for (const auto& [rankId, rank] : model_.ranks) {
    (void)rankId;
    for (const Pipe& pipe : rank.pipes) {
      const auto it = windIndexOf_.find(wind_.compartmentForPipe(pipe));
      if (it != windIndexOf_.end()) pipeWindIndex_[pipe.pipeId] = it->second;
    }
  }
  // The live levels: a fader per rank and per division, in id order as the
  // control API lists them. All at full.
  {
    liveRankIndex_.clear();
    liveDivisionIndex_.clear();
    std::vector<Id> divisions, ranks;
    for (const auto& [id, d] : model_.divisions) divisions.push_back(id);
    for (const auto& [id, r] : model_.ranks) ranks.push_back(id);
    std::sort(divisions.begin(), divisions.end());
    std::sort(ranks.begin(), ranks.end());
    for (size_t i = 0; i < divisions.size(); ++i) liveDivisionIndex_[divisions[i]] = static_cast<int>(i);
    const auto rankDivision = divisionOfRanks(liveDivisionIndex_);
    // The perspectives, or a GrandOrgue set's windchest groups, in the order
    // perspectives() lists them: a rank in more than one takes the first.
    liveGroupNames_.clear();
    std::unordered_map<Id, int> rankGroup;
    for (const auto& [name, groupRanks] : perspectivesOf(model_)) {
      for (Id rankId : groupRanks) rankGroup.emplace(rankId, static_cast<int>(liveGroupNames_.size()));
      liveGroupNames_.push_back(name);
    }
    std::vector<int> divisionOfRank, groupOfRank;
    for (size_t i = 0; i < ranks.size(); ++i) {
      liveRankIndex_[ranks[i]] = static_cast<int>(i);
      const auto d = rankDivision.find(ranks[i]);
      divisionOfRank.push_back(d == rankDivision.end() ? -1 : d->second);
      const auto g = rankGroup.find(ranks[i]);
      groupOfRank.push_back(g == rankGroup.end() ? -1 : g->second);
    }
    // The outputs' faders are the machine's: kept across the reset below.
    for (int i = 0; i < LiveLevels::kMaxPairs; ++i)
      if (const int v = liveLevels_.pair(i); v != LiveLevels::kFull) savedPairLevels_[i] = v;
      else savedPairLevels_.erase(i);
    liveLevels_.configure(std::move(divisionOfRank), static_cast<int>(divisions.size()), std::move(groupOfRank),
                          static_cast<int>(liveGroupNames_.size()));
    applyRankMixes();
    applySavedLiveLevels();
    sizeStripMeters();
  }
  // The stop families of this organ, and their places in the speaker groups.
  placeRanksInGroups();
  // The layer levels: each control that a pipe layer reads as its level,
  // in id order. An id with no control behind it stays at full, as before.
  {
    layerLevelIndex_.clear();
    std::vector<Id> ids;
    for (const auto& [rankId, rank] : model_.ranks)
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          if (layer.ampScalingControlId != 0 && model_.continuousControls.count(layer.ampScalingControlId) != 0)
            ids.push_back(layer.ampScalingControlId);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (size_t i = 0; i < ids.size(); ++i) layerLevelIndex_[ids[i]] = static_cast<int>(i);
    layerLevelControls_ = std::move(ids);
    layerLevelGains_.assign(layerLevelControls_.size(), 1.0f);
    layerLevelsSettled_ = false;
  }
  // The pitch controls, the same way (#828).
  {
    pitchControlIndex_.clear();
    std::vector<Id> ids;
    for (const auto& [rankId, rank] : model_.ranks)
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          if (layer.pitchControlId != 0 && layer.pitchSensitivityHzPerUnit != 0.0 &&
              model_.continuousControls.count(layer.pitchControlId) != 0)
            ids.push_back(layer.pitchControlId);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (size_t i = 0; i < ids.size(); ++i) pitchControlIndex_[ids[i]] = static_cast<int>(i);
    pitchControlIds_ = std::move(ids);
    pitchControlValues_.assign(pitchControlIds_.size(), 0);
  }
  // The harmonics knobs, the same way (#1626).
  {
    harmonicControlIndex_.clear();
    std::vector<Id> ids;
    for (const auto& [rankId, rank] : model_.ranks)
      for (const auto& pipe : rank.pipes)
        for (const auto& layer : pipe.layers)
          if (layer.harmonicControlId != 0 && model_.continuousControls.count(layer.harmonicControlId) != 0)
            ids.push_back(layer.harmonicControlId);
    std::sort(ids.begin(), ids.end());
    ids.erase(std::unique(ids.begin(), ids.end()), ids.end());
    for (size_t i = 0; i < ids.size(); ++i) harmonicControlIndex_[ids[i]] = static_cast<int>(i);
    harmonicControlIds_ = std::move(ids);
    harmonicControlValues_.assign(harmonicControlIds_.size(), 0);
  }
  phases.mark("model: wind");
  stages_.reset(model_);
  stageScratch_.reserve(64);
  stageValues_.clear();
  for (Id id : stages_.stagedControls())
    stageValues_.emplace_back(id, net().value(id));
  // In the order their delays end. At load the delays settle at once, and a
  // set's start-up can rely on which comes first: Alessandria's "Blower init
  // 1" (a 50 ms ramp) has to land before "Blower init 2" (100 ms), which
  // releases it; landing the other way round left the blower held on by
  // "Start blower on organ load" (#1183). Then by id, as before.
  {
    std::unordered_map<Id, double> rampMs;
    for (const auto& l : model_.controlLinkages)
      if (l.linkType == 2 && l.willisMsPerStep > 0.0)
        rampMs[l.destControlId] = std::max(rampMs[l.destControlId], l.willisMsPerStep);
    const auto rampOf = [&rampMs](Id id) {
      const auto it = rampMs.find(id);
      return it == rampMs.end() ? 0.0 : it->second;
    };
    std::stable_sort(stageValues_.begin(), stageValues_.end(),
                     [&rampOf](const auto& a, const auto& b) { return rampOf(a.first) < rampOf(b.first); });
  }

  // Start the organ. An organ does not come up running: it has controls whose
  // only job is to move once at load and fire the things that have to happen
  // then — Nancy's are called "__DelayBlower" and "__DelayInit", and the first
  // of them is what opens the valve between the blower and the rest of the
  // wind system. Leaving them at rest leaves the blower off, and then every
  // chest drains the moment a key goes down.
  //
  // Two kinds of control are NOT one of these, and both exclusions are load-
  // bearing:
  //
  //   - one that something else drives. Nancy's visible crescendo pedal is fed
  //     through a linkage, and sweeping it would register the organ for a
  //     fortissimo nobody asked for.
  //
  //   - one the player can see. A control with an image is drawn on the
  //     console: it is the player's, and an organ does not come up with its
  //     pedals pushed to the floor. Cracow's crescendo is control 2, declared
  //     default 0, drawn as image set instance 75, and driven by NOTHING — so
  //     the driven test alone let it through and the organ loaded with all 49
  //     crescendo steps engaged. A start-up control is internal by nature:
  //     Nancy's are "__DelayBlower" and "__DelayInit" and no one ever sees
  //     them.
  // On the event network the start signal is its own general rule
  // (NetworkRules::startPulse, timedStart), with no name match.
  if (eventMode()) {
    net().startUp();
    drainNetworkMoves();
  } else {
    std::unordered_set<Id> driven;
    for (const auto& l : model_.controlLinkages)
      if (l.destControlId != 0) driven.insert(l.destControlId);
    for (Id id : stages_.stagedControls()) {
      if (driven.count(id) != 0) continue;
      const auto cit = model_.continuousControls.find(id);
      if (cit == model_.continuousControls.end()) continue;
      if (cit->second.imageSetInstanceId != 0) continue;
      // A pedal the player can assign is the player's, drawn or not (#1386).
      if (cit->second.accessibleForInput) continue;
      setControlValue(id, std::max(cit->second.maxValue, cit->second.minValue));
    }
    // The organ's own start signal. Sets built on one template (Nancy,
    // Friesach, Oloron) declare a hidden pair, "Hidden OffToOn" at 0 and
    // "Hidden OnToOff" at 127, that moves once when the organ loads; every
    // start-up delay follows them, and at the top of its ramp fires what has
    // to happen then: Oloron's "Start blower on organ load" and "Enable
    // Appels d'anches on load" act through that pulse (#263). Moved at once:
    // the delays they feed are not timed here. Put at rest first: the delays
    // can come out of the settle already at the top, and a step fires only on
    // a move past it.
    for (const bool start : {false, true})
      for (const auto& [id, c] : model_.continuousControls) {
        if (c.imageSetInstanceId != 0) continue;
        const int low = std::min(c.maxValue, c.minValue), high = std::max(c.maxValue, c.minValue);
        if (c.name.rfind("Hidden OffToOn", 0) == 0) setControlValue(id, start ? high : low);
        else if (c.name.rfind("Hidden OnToOff", 0) == 0) setControlValue(id, start ? low : high);
      }
  }
  findStartHolds();
  keepStartHolds(0.0);

  // Now that the blower is on and every valve is where the organ puts it, work
  // out what "full wind" actually is. Doing this at reset() instead would
  // measure an organ that is switched off.
  phases.mark("model: stages");
  loadProgress_.beginPhase(LoadProgress::Phase::WiringConsole);
  for (size_t i = 0; i < wind_.controlValves().size(); ++i)
    wind_.setControlValve(i, net().readingOf(wind_.controlValves()[i].controlId));
  wind_.settleWith(engagedSwitches_);
  if (wind_.active())
    juce::Logger::writeToLog(
        wind_.lastSettleSteps() > 0
            ? "load: wind settled by integration, " + juce::String(wind_.lastSettleSteps()) + " steps"
            : "load: wind solved in " + juce::String(wind_.lastSettleSweeps()) + " sweeps");
  // A windchest left without wind once the organ has started plays nothing
  // with the wind model on: named in the log, with the valves a switch keeps
  // shut, so a silent organ shows why (#1174).
  if (wind_.active()) {
    juce::StringArray empty, shut;
    for (const auto& [id, c] : model_.wind) {
      if (c.infiniteVolume || c.defaultPressureInches <= 0.0) continue;
      if (wind_.pressureFor(id) < 0.05 * c.defaultPressureInches)
        empty.add(juce::String::fromUTF8(c.name.c_str()) + " (" + juce::String(static_cast<juce::int64>(id)) + ")");
    }
    for (const auto& l : model_.windLinks) {
      if (l.valveSwitchId == 0) continue;
      const bool engaged = engagedSwitches_.count(l.valveSwitchId) != 0;
      if (engaged == l.valveOpenWhenEngaged) continue;
      const auto sw = model_.switches.find(l.valveSwitchId);
      shut.addIfNotAlreadyThere(
          "'" + juce::String::fromUTF8(sw != model_.switches.end() ? sw->second.name.c_str() : "") + "' (switch " +
          juce::String(static_cast<juce::int64>(l.valveSwitchId)) + ")");
    }
    if (!empty.isEmpty()) {
      empty.sort(true);
      juce::Logger::writeToLog("load: wind: " + juce::String(empty.size()) +
                               " windchest(s) without wind after the start: " + empty.joinIntoString(", "));
      if (!shut.isEmpty())
        juce::Logger::writeToLog("load: wind: valves kept shut by switch: " + shut.joinIntoString(", "));
    }
  }
  setterSwitchId_ = 0;
  for (const auto& [id, sw] : model_.switches)
    if (sw.asgnCode == 12 && (setterSwitchId_ == 0 || id < setterSwitchId_)) setterSwitchId_ = id;
  consoleFunctions_.clear();
  for (const auto& [id, sw] : model_.switches)
    if (sw.asgnCode == kAsgnSequencerNext || sw.asgnCode == kAsgnSequencerPrevious ||
        sw.asgnCode == kAsgnGeneralCancel)
      consoleFunctions_[id] = sw.asgnCode;
  // Worst case a general moves every switch the organ has.
  recallScratch_.reserve(model_.switches.empty() ? 64 : model_.switches.size());

  // For every switch, the drawn one upstream of it. A stop on a wired console
  // is three switches deep — the knob, the logical stop and the node the
  // engine reads — and only the knob is a thing a player can move.
  // Reverse the linkages once. Walking the whole list per switch is O(n*m),
  // and a large organ has thousands of each.
  std::unordered_map<Id, std::vector<Id>> feeders;
  // The switches a linkage waits on, for the second look below.
  std::unordered_map<Id, std::vector<Id>> conditions;
  const std::vector<SwitchLinkage> readLinks = readableSwitchLinkages(model_.switchLinkages);
  for (const auto& l : readLinks) {
    if (l.sourceSwitchId != l.destSwitchId && l.sourceWhenEngaged)
      feeders[l.destSwitchId].push_back(l.sourceSwitchId);
    if (l.conditionSwitchId != 0 && l.conditionSwitchId != l.destSwitchId && l.conditionWhenEngaged)
      conditions[l.destSwitchId].push_back(l.conditionSwitchId);
  }

  // A switch wired straight into the nodes of several stops is a registration
  // aid -- a Tutti, a reversible, a general -- and the knob of none of them.
  // Coral Pipes' sets wire their Tutti into every stop node beside the stop's
  // own switch, one level closer than the stop's knob: taken for that knob,
  // drawing any stop pulled the Tutti (#211).
  // Each node counts once per switch: Portsea wires every knob into its
  // stop's node twice, engaged and disengaged, around its stop delay, and
  // counted per linkage every knob there passed for an aid (#366).
  std::unordered_map<Id, int> controlsOf;
  for (const auto& [sid, stop] : model_.stops)
    if (stop.controllingSwitchId != 0) ++controlsOf[stop.controllingSwitchId];
  std::unordered_map<Id, int> stopsFed;
  std::set<std::pair<Id, Id>> wired;
  // The wiring as it is, not as an And reads: Alessandria draws each stop
  // twice, an And of its drawstop, the Blower and one of two tremulant
  // switches, so read as the drawstop into both gates the drawstop passed for
  // an aid, and Principale 16' and Gamba 8' lost their knob (#1438).
  for (const auto& l : model_.switchLinkages)
    if (l.sourceSwitchId != l.destSwitchId && controlsOf.count(l.destSwitchId) != 0 &&
        wired.emplace(l.sourceSwitchId, l.destSwitchId).second)
      stopsFed[l.sourceSwitchId] += controlsOf[l.destSwitchId];
  auto isAid = [&stopsFed](Id id) {
    const auto it = stopsFed.find(id);
    return it != stopsFed.end() && it->second > 1;
  };

  auto isKnob = [this](Id id) {
    const auto it = model_.switches.find(id);
    return it != model_.switches.end() && it->second.dispInstanceId != 0 &&
           it->second.clickable;
  };

  // Breadth-first, not a single chain.
  //
  // This used to follow one unconditional edge at a time and give up if that
  // chain did not reach a drawn switch. On Friesach that is every stop: the
  // knob reaches the stop's switch through a branch, so the walk ended on an
  // undrawn node, and drawing a stop from a piston or the command line left
  // the console showing a registration it was in fact playing.
  //
  // Conditional edges are followed too. A conditional linkage is how a
  // console wires a knob that acts only when something else is set, and the
  // knob at the far end of one is still the thing a player pulls.
  //
  // The switches a linkage waits on come in only when the sources lead to no
  // knob. A GrandOrgue "And" of an undrawn switch (a blower, a ventil) and a
  // drawstop becomes a linkage from the first named into the stop's switch,
  // waiting on the second; named in that order, the walk ended on the undrawn
  // one and the stop had no knob, so the console listed the gate itself and a
  // piston drew the stop without its drawstop (#570). Last, so that a stop
  // whose own knob is upstream never takes a condition's knob for it.
  playerSwitch_.clear();
  std::vector<Id> queue;
  std::unordered_set<Id> seen;
  // The switches the condition walk passes over: the ones a stop with a knob
  // of its own waits on, filled in before that walk.
  std::unordered_set<Id> sharedConditions;
  // A reversible piston turns one stop on and off through the stop's own
  // switch, beside the knob, and springs back. With the piston for a knob, the
  // stop list and General cancel could not put Clarendon's Bourdon 32 and
  // Contra Posaune 32 in. It is the knob of a stop that has no other.
  std::set<std::pair<Id, Id>> turnsOver;
  for (const auto& l : model_.switchLinkages)
    if (l.engageAction == 3) turnsOver.emplace(l.sourceSwitchId, l.destSwitchId);
  auto isReversible = [&](Id from, Id to) {
    const auto it = model_.switches.find(from);
    return it != model_.switches.end() && !it->second.latching && turnsOver.count({from, to}) != 0;
  };
  auto walk = [&](Id id, bool withConditions) {
    Id reversible = 0;
    queue.clear();
    seen.clear();
    queue.push_back(id);
    seen.insert(id);
    for (size_t head = 0; head < queue.size() && head < 512; ++head) {
      for (const auto* edges : {&feeders, withConditions ? &conditions : nullptr}) {
        if (edges == nullptr) continue;
        const auto fit = edges->find(queue[head]);
        if (fit == edges->end()) continue;
        for (Id up : fit->second) {
          if (!seen.insert(up).second) continue;
          if (isAid(up)) continue;
          if (edges == &conditions && sharedConditions.count(up) != 0) continue;
          if (isKnob(up)) {
            if (!isReversible(up, queue[head])) return up;
            if (reversible == 0) reversible = up;
            continue;
          }
          queue.push_back(up);
        }
      }
    }
    return reversible != 0 ? reversible : id;
  };
  for (const auto& [id, sw] : model_.switches) {
    (void)sw;
    playerSwitch_[id] = isKnob(id) ? id : walk(id, false);
  }

  // The knob that belongs to each stop, for the cases where the wiring does
  // not lead to one.
  //
  // Friesach points every Stop at a switch named "DelayedStop: N" which no
  // linkage in the file drives and nothing draws -- the console's knobs are a
  // separate chain, paired to their shadow switch by assignment code rather
  // than by a linkage. Registering from a piston or the command line
  // therefore sounded correct and left every drawstop sitting in.
  //
  // Matched on the name, and only as a fallback, because that is what the set
  // actually gives us to go on: the knob is "01. P Untersatz 32'" where the
  // stop is "P Untersatz 32'". A set whose wiring reaches a real knob never
  // reaches this code.
  auto tidy = [](std::string s) {
    size_t i = 0;
    while (i < s.size() && (std::isdigit(static_cast<unsigned char>(s[i])) ||
                            s[i] == '.' || s[i] == '_' || s[i] == ' '))
      ++i;
    s.erase(0, i);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
  };
  std::unordered_map<std::string, Id> knobByName;
  for (const auto& [id, sw] : model_.switches) {
    if (sw.dispInstanceId == 0 || !sw.clickable || sw.name.empty()) continue;
    // The lowest number: the console page is listed before the shadow copies,
    // and either lights the same stop anyway. This table has an order of its
    // own on each system, and the first one found was another knob there.
    const auto [at, added] = knobByName.emplace(tidy(sw.name), id);
    if (!added) at->second = std::min(at->second, id);
  }

  // A knob wired into the nodes of several stops of one division, none of
  // which found a knob of its own, is their knob: a mixture drawn as one
  // drawstop over a stop per rank, as Hill's Great Mixture III is. Taken for
  // an aid, the drawstop was nobody's knob, and the console and the control
  // API offered the ranks without it (#832). A Tutti or a general feeds stops
  // that have knobs of their own, by wiring or by name, and stays an aid.
  // Before the conditions: Hill gates each rank's crescendo path on Crescendo
  // Plus, and the second walk took that knob for the first rank's own.
  {
    std::map<Id, std::vector<Id>> nodesOf;
    for (const auto& [src, dest] : wired)
      if (isAid(src) && isKnob(src)) nodesOf[src].push_back(dest);
    std::unordered_map<Id, Id> divisionOfNode;
    std::unordered_multimap<Id, const Stop*> stopsOfNode;
    for (const auto& [sid, stop] : model_.stops)
      if (stop.controllingSwitchId != 0) {
        divisionOfNode.emplace(stop.controllingSwitchId, stop.divisionId);
        stopsOfNode.emplace(stop.controllingSwitchId, &stop);
      }
    for (const auto& [knob, nodes] : nodesOf) {
      bool theirs = true;
      for (Id node : nodes) {
        if (isKnob(playerSwitchFor(node)) || divisionOfNode[node] != divisionOfNode[nodes.front()])
          theirs = false;
        const auto [from, to] = stopsOfNode.equal_range(node);
        for (auto it = from; it != to && theirs; ++it) {
          const auto named = knobByName.find(tidy(it->second->name));
          if (named != knobByName.end() && named->second != knob) theirs = false;
        }
        if (!theirs) break;
      }
      if (theirs)
        for (Id node : nodes) playerSwitch_[node] = knob;
    }
  }
  // A switch that stops with knobs of their own wait on is a shared input --
  // a blower, a ventil, a tremulant -- and the knob of no stop. Alessandria
  // waits every stop on its Blower, which is drawn on the simple jambs, and
  // gates its Tuba, which has no drawstop, on a hidden switch and the Blower:
  // the condition walk took the Blower for the Tuba's knob, so the stop list's
  // Tuba put the wind out and every stop fell silent (#1027, #1046).
  if (!conditions.empty()) {
    for (const auto& [sid, stop] : model_.stops) {
      if (stop.controllingSwitchId == 0 || !isKnob(playerSwitchFor(stop.controllingSwitchId)))
        continue;
      queue.clear();
      seen.clear();
      queue.push_back(stop.controllingSwitchId);
      seen.insert(stop.controllingSwitchId);
      for (size_t head = 0; head < queue.size() && head < 512; ++head) {
        if (const auto c = conditions.find(queue[head]); c != conditions.end())
          sharedConditions.insert(c->second.begin(), c->second.end());
        if (const auto f = feeders.find(queue[head]); f != feeders.end())
          for (Id up : f->second)
            if (!isKnob(up) && seen.insert(up).second) queue.push_back(up);
      }
    }
  }
  if (!conditions.empty())
    for (auto& [id, found] : playerSwitch_)
      if (found == id && !isKnob(id)) found = walk(id, true);

  // A stop's switch on from load that nothing drives and no player reaches
  // is the organ's own setting, not a stop waiting for its knob: Alessandria
  // keeps its Tuba division open through "GO Tuba 8'" on the hidden
  // "NoiseSwitch". Matched by name to the knob "25. GO Tuba 8'", it became
  // registration again (#1303), so the first General Cancel or general
  // pushed it in: the Tuba fell silent on every keyboard and the blower went
  // with it (#1240, #1218), and generals left the knob itself out. Friesach's
  // "DelayedStop: N" switches start off, a delay control's stages drive them.
  std::unordered_set<Id> driven;
  for (const auto& l : model_.switchLinkages)
    if (l.sourceSwitchId != l.destSwitchId) driven.insert(l.destSwitchId);
  for (const auto& st : model_.controlStageSwitches) driven.insert(st.controlledSwitchId);
  auto organsOwn = [&](Id sw) {
    const auto it = model_.switches.find(sw);
    return it != model_.switches.end() && it->second.defaultEngaged && driven.count(sw) == 0 && !it->second.clickable &&
           !it->second.accessibleForInput && it->second.dispInstanceId == 0;
  };
  stopKnob_.clear();
  organsOwnStops_.clear();
  for (const auto& [stopId, stop] : model_.stops) {
    if (stop.controllingSwitchId != 0 && organsOwn(stop.controllingSwitchId)) organsOwnStops_.insert(stopId);
    if (stop.controllingSwitchId == 0 || organsOwn(stop.controllingSwitchId)) continue;
    const Id ps = playerSwitchFor(stop.controllingSwitchId);
    if (isKnob(ps)) continue;                 // the wiring already found one
    const auto it = knobByName.find(tidy(stop.name));
    if (it != knobByName.end()) stopKnob_[stopId] = it->second;
  }
  // Drawn switch -> stops, for the console click path. The wiring carries a
  // knob to its stop through linkages on most sets; on the rest (Friesach)
  // there is no linkage and only the two maps built here know they belong
  // together. Without this a clicked knob animates and sounds nothing.
  //
  // A stop's switch that the wiring drives only on a condition is the
  // condition's to decide: Oloron hangs its reeds and mixtures on a hidden
  // switch the drawstop engages while the division's Appel d'anches is
  // drawn. Its knob still lights it, and draws nothing alone (#779).
  stopsBySwitch_.clear();
  stopSources_.clear();
  {
    std::unordered_map<Id, bool> onlyOnCondition;
    for (const auto& l : readLinks) {
      if (l.sourceSwitchId == l.destSwitchId) continue;
      const auto [it, added] = onlyOnCondition.emplace(l.destSwitchId, l.conditionSwitchId != 0);
      if (!added && l.conditionSwitchId == 0) it->second = false;
    }
    auto standsFor = [&](Id switchId, Id stopId, bool source = true) {
      if (switchId == 0) return;
      auto& v = stopsBySwitch_[switchId];
      if (std::find(v.begin(), v.end(), stopId) == v.end())
        v.push_back(stopId);
      if (!source) return;
      auto& sources = stopSources_[stopId];
      if (std::find(sources.begin(), sources.end(), switchId) == sources.end())
        sources.push_back(switchId);
    };
    // One stop recorded once per state of a switch: Alessandria's Principale
    // 16' is two stops of that name, one gated on its drawstop and Tremulant
    // 2, one on its drawstop and Not Tremulant 2. The drawstop, named as the
    // stop, draws the stop whichever take speaks; read as the condition's, a
    // click on the first with the tremulant off flashed and drew nothing
    // (#1438). A drawstop of another name leaves each take to its own gate,
    // as the player's crescendo keeps them apart (#1294).
    std::map<std::pair<Id, std::string>, std::set<Id>> takes;
    for (const auto& [stopId, stop] : model_.stops)
      if (const auto gate = onlyOnCondition.find(stop.controllingSwitchId);
          gate != onlyOnCondition.end() && gate->second)
        takes[{playerSwitchFor(stop.controllingSwitchId), stop.name}].insert(stop.controllingSwitchId);
    for (const auto& [stopId, stop] : model_.stops) {
      if (stop.controllingSwitchId == 0) continue;
      standsFor(stop.controllingSwitchId, stopId);
      const Id player = playerSwitchFor(stop.controllingSwitchId);
      const auto gate = onlyOnCondition.find(stop.controllingSwitchId);
      const auto twins = takes.find({player, stop.name});
      standsFor(player, stopId,
                gate == onlyOnCondition.end() || !gate->second ||
                    (twins != takes.end() && twins->second.size() > 1 && isKnob(player) &&
                     knobByName.count(tidy(stop.name)) != 0 && knobByName.at(tidy(stop.name)) == player));
      const auto knob = stopKnob_.find(stopId);
      if (knob != stopKnob_.end()) standsFor(knob->second, stopId);
    }
  }
  engagedStops_.clear();
  for (const auto& [stopId, sources] : stopSources_)
    if (stopSourcesEngaged(stopId)) engagedStops_.insert(stopId);
  shownStale_ = shownStopsStale_ = true;
  // A new organ starts a new registration, so what the audio thread believes
  // is drawn has to be replaced rather than compared with the last organ's.
  stopsChanged_.store(true, std::memory_order_release);

  // Key flow. This is what makes couplers work at all: without it every
  // division sounds on every key, and drawing "Great to Pedal" changes
  // nothing because everything is already coupled to everything.
  buildDivisionInputs();
  // Channel assignments belong to the organ they were made for; loadMidiMap()
  // below brings back the ones saved for this one.
  midiMap_.clearKeyboardBindings();

  // Where an unassigned channel goes when the organ declares no assignment
  // code. The widest compass when the organ declares one, else the unenclosed
  // manual shipping the most pipework: on a set that declares no compass at
  // all (Nancy) widest-of-nothing lands on the pedal, and the fallback piano
  // plays the one division nobody drew stops for.
  fallbackKeyboard_ = defaultKeyboard(model_, couplers_);
  // An explicit argument wins; otherwise use the configured preload head, so
  // the setting in the UI actually governs a load from the file chooser.
  //
  // Graphics-only stops here. Everything above this line is the console —
  // model, artwork, switch network, key flow — and everything below it is
  // audio. The provider is still set, to an empty library: the voice engine
  // then finds no audio for a pipe and stays silent, which is the same path a
  // set with a missing sample already takes.
  phases.mark("model");
  loadProgress_.beginPhase(LoadProgress::Phase::FindingSamples);
  unloadedStops_.clear();
  perspectivesLeftOut_.clear();
  ranksLeftOut_.clear();
  loadedChoice_ = loadChoice();

  // The library still holds the PREVIOUS organ's audio, and nothing else ever
  // let it go: every generation was kept for the voices that might be reading
  // it, so each reload added a whole organ -- 34 GB for a 20 GB one (#163).
  // The engine is suspended and the model those voices belonged to is gone, so
  // they are stopped, and the old audio freed before the new is read.
  // Graphics-only, it must go too: pipe indices from this model would read
  // into it.
  voices_.reset();
  samples_.clear();
  clearPipeStarts();
  tremShapes_.clear();
  tremWaveSlots_.clear();
  tremWaveSlotOf_.clear();
  if (!graphicsOnly) {
    const int64_t head =
        maxFramesPerSample > 0 ? maxFramesPerSample : preloadHead_;
    // The ranks the caller asked for, if it asked for any.
    std::unordered_set<Id> onlyRanks;
    for (Id stopId : preloadStops_) {
      const auto it = model_.stops.find(stopId);
      if (it == model_.stops.end()) continue;
      for (const auto& e : it->second.ranks) {
        onlyRanks.insert(e.rankId);
        if (e.alternateRankId != 0) onlyRanks.insert(e.alternateRankId);
      }
    }
    // Pallet-wired ranks belong to no stop the loader can name without
    // walking the wiring, so a partial load keeps all of them. On an organ
    // wired only this way that is the whole organ, which is also what an
    // empty list means.
    if (!onlyRanks.empty())
      for (const auto& [palletId, pipes] : palletPipes_) {
        (void)palletId;
        for (const auto& [rankId, pipe] : pipes) {
          (void)pipe;
          onlyRanks.insert(rankId);
        }
      }
    if (!preloadRanks_.empty())
      onlyRanks = std::unordered_set<Id>(preloadRanks_.begin(), preloadRanks_.end());
    // The player's own choice, when no test flag has made one: the
    // perspectives, stops and single ranks left out (LoadPlan.h), worked out
    // as the memory figure in Organ settings works it out.
    bool readsNothing = false;
    if (onlyRanks.empty()) {
      LoadPlan plan = planLoad(model_, excludedPerspectives_, excludedStops_, excludedRanks_);
      readsNothing = plan.readsNothing;
      onlyRanks = std::move(plan.onlyRanks);
      perspectivesLeftOut_ = std::move(plan.perspectivesLeftOut);
      ranksLeftOut_ = std::move(plan.ranksLeftOut);
      unloadedStops_ = std::move(plan.unloadedStops);
      if (ranksLeftOut_.empty() && std::any_of(excludedRanks_.begin(), excludedRanks_.end(),
                                               [this](Id r) { return model_.ranks.count(r) != 0; }))
        juce::Logger::writeToLog("load: the single ranks left out would leave out every rank; they load");
      if (readsNothing) juce::Logger::writeToLog("load: the stops left out take every rank; no rank is read");
    }
    if (!perspectivesLeftOut_.empty()) {
      juce::String names;
      for (const auto& p : perspectivesLeftOut_) names << (names.isEmpty() ? "" : ", ") << juce::String(p);
      juce::Logger::writeToLog("load: perspectives left out: " + names);
    }
    if (!onlyRanks.empty())
      juce::Logger::writeToLog("load: PARTIAL -- " +
                               juce::String((int)onlyRanks.size()) +
                               " rank(s) of " + juce::String((int)model_.ranks.size()) +
                               "; every other stop will be silent");
    // What the cache is keyed to: which organ, and whether its definition has
    // changed since the cache was written. The definition's contents, never
    // its folder: a cache written for a set on one drive serves the same set
    // opened from another (#1106).
    samples_.setCacheDir(cacheDirectory().getFullPathName().toStdString());
    std::string odfStamp = definitionStamp(effectiveOdf);
    // A converted organ's sample table is the importer's work, not the
    // file's: a newer importer can number the same samples differently
    // while the .organ file stays as it was. The stamp covers the table
    // itself, so a cache from another importer is never read against it.
    // A jOrgan organ's samples are files its translation wrote: its stamp
    // covers the translation's own stamp too.
    const std::string odfPath = effectiveOdf.getFullPathName().toStdString();
    if (isJOrganDisposition(odfPath))
      odfStamp += "|" + root.getChildFile("import.stamp").loadFileAsString().toStdString();
    if (isGrandOrgueDefinition(odfPath) || isJOrganDisposition(odfPath)) {
      std::vector<std::pair<Id, const SampleRef*>> rows;
      for (const auto& [id, ref] : model_.samples) rows.emplace_back(id, &ref);
      std::sort(rows.begin(), rows.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
      uint64_t h = 1469598103934665603ull;
      auto mix = [&h](const std::string& s) {
        for (unsigned char c : s) {
          h ^= c;
          h *= 1099511628211ull;
        }
      };
      for (const auto& [id, ref] : rows)
        mix(std::to_string(id) + "|" + ref->fileName + "|" + writeNumber(ref->pitchHz, 6) + ";");
      odfStamp += "|samples " + std::to_string(h);
    }
    // Opened from its copy: the cache was written against the original, so
    // the copy carries the original's stamp and is keyed to it.
    juce::File bundleRoot = effectiveOdf.getParentDirectory();
    while (bundleRoot.getParentDirectory() != portableRoot() &&
           bundleRoot.getParentDirectory() != bundleRoot)
      bundleRoot = bundleRoot.getParentDirectory();
    if (bundleRoot.getParentDirectory() == portableRoot()) {
      const auto kept = bundleRoot.getChildFile("stamp.txt").loadFileAsString().trim();
      if (kept.isNotEmpty()) odfStamp = kept.toStdString();
    }
    // An organ kept playable without its files needs a cache of its own: the
    // shared one is replaced by the next organ loaded. An organ's own choice
    // comes next (#1033), then the program's.
    samples_.setCacheMode(organCacheMode());
    samples_.setCacheIdentity(organKey(), odfStamp);
    loadedStamp_ = odfStamp;

    // An organ unpacked from its packages keeps its samples there: the
    // folder says which archives, and its saved index says where in them.
    {
      std::shared_ptr<OrganArchive> packaged;
      const PackagedRoot marked = packagedRootOf(opts.organRootDir);
      const std::string& archivePath = marked.archivePath;
      if (!archivePath.empty()) {
        auto archive = std::make_shared<OrganArchive>();
        std::string error;
        const std::string index = juce::File(juce::String::fromUTF8(marked.folder.c_str()))
                                      .getChildFile("archive-index.txt")
                                      .getFullPathName()
                                      .toStdString();
        if (archive->loadIndex(index) || archive->open(archivePath, error)) {
          packaged = archive;
          juce::Logger::writeToLog("load: samples from " + juce::String((int)archive->archives().size()) +
                                   " archive(s) beside " + juce::String(archivePath));
        } else {
          juce::Logger::writeToLog("load: the organ's archives cannot be read: " + juce::String(error));
        }
      }
      // A package found beside the organ is installed as far as the player is
      // concerned: the loader's warning that it is not goes.
      // A search that fails is logged, and the organ loads without them.
      std::set<std::string> joined;
      try {
        std::vector<OrganArchive> joinedSets;
        joined = joinPackagesFromElsewhere(packaged, opts.organRootDir, archivePath, joinedSets);
        findConsoleImages(opts.organRootDir, root.getFullPathName().toStdString(), std::move(joinedSets));
      } catch (const std::exception& e) {
        juce::Logger::writeToLog("load: the search for the packages the organ plays stopped: " +
                                 juce::String::fromUTF8(e.what()));
      }
      auto& warnings = result.diagnostics.warnings;
      for (const auto& package : joined)
        warnings.erase(std::remove_if(warnings.begin(), warnings.end(),
                                      [&package](const std::string& w) {
                                        return w.find("from package " + package + " (") != std::string::npos;
                                      }),
                       warnings.end());
      samples_.setArchive(packaged, marked.prefix);
    }
    if (const auto ask = licenceAsker.now(); ask && model_.hasLicensedSamples && !licenceConfirmed_) {
      result.licenceAsked = true;
      if (ask(model_.organName, licencePublisher())) {
        licenceConfirmed_ = true;
        markSettingsDirty();
        juce::Logger::writeToLog("licence: the player confirmed a licence for this organ");
      }
    }
    samples_.setLicenceConfirmed(licenceConfirmed_);
    if (model_.hasLicensedSamples) {
      const std::string who = licencePublisher();
      juce::Logger::writeToLog(
          licenceConfirmed_
              ? "load: the player confirmed a licence" +
                    juce::String(who.empty() ? "" : " from " + who) +
                    " to play this set here; its licensed samples load"
              : "load: this set's samples need a licence" +
                    juce::String(who.empty() ? "" : " from " + who) +
                    " that has not been confirmed; they are left out");
    }

    // The cache of the organ before, if it is still being written, is written
    // with the settings that change from here on. The load stops it anyway.
    samples_.finishCacheWrite(true);
    samples_.setCacheWhilePlaying(cacheWhilePlaying_.load());
    skipCacheSave_.store(false);
    // Sparse loading: the pipes that are not kept play a neighbour's samples,
    // so the samples they would have played are never read. The model is
    // changed first, and the load follows it.
    samples_.setSparseEvery(sparseEvery_);
    if (sparseEvery_ > 1 && !graphicsOnly) applySparseLoadingToModel();
    if (!graphicsOnly) compressEarlierCache(effectiveOdf);
    // Again, now that this organ's own loading choices are in force: whether
    // it streams and holds samples compressed decides what its pool takes.
    armLoadBudget(graphicsOnly);
    findOwnPitchBeforeLoad(opts.organRootDir);
    // The samples are tuned as they are read, so the temperament is known
    // first: else they were tuned to the organ opened before, and the cache
    // was made again with the order organs were opened in (#1896).
    resolveTuning();
    armBake();
    // Part of the set encrypted (#1775): said before a sample is read, so a
    // player who meant the full set, which plays only in the program it was
    // encrypted for, can stop here. All of it encrypted is said after the
    // load, as the organ makes no sound at all.
    if (!graphicsOnly) {
      const EncryptedShare share =
          encryptedShare(model_, onlyRanks.empty() && !readsNothing ? nullptr : &onlyRanks);
      if (share.encrypted > 0) {
        juce::String names;
        for (const auto& r : share.ranks) names << (names.isEmpty() ? "" : ", ") << juce::String(r);
        juce::Logger::writeToLog("load: " + juce::String(share.encrypted) + " of " + juce::String(share.wanted) +
                                 " samples are encrypted and do not play; ranks: " + names);
      }
      if (const auto ask = encryptedAsker.now();
          ask && share.encrypted > encryptedAccepted_ && share.encrypted < share.wanted) {
        result.encryptedAsked = true;
        if (ask(model_.organName, share.encrypted, share.wanted, share.ranks)) {
          encryptedAccepted_ = share.encrypted;
          markSettingsDirty();
        } else {
          juce::Logger::writeToLog("load: the player stopped the load at the encrypted samples");
          result.encryptedRefused = true;
          cancelLoad();
        }
      }
    }
    // The order the samples come in, and are written to a new cache in.
    if (!graphicsOnly)
      samples_.setLoadOrder({playWhileLoading_.load(), loadingTiers(model_, loadFirst(), played_), 1, keepMostUsed_.load()});
    samples_.setMonoRanks(monoRanks_);
    samples_.setMoreMonoRanks(monoPedal_ ? pedalAndNoiseRanks(model_) : std::set<Id>{});
    if (!result.encryptedRefused)
      result.samples = samples_.loadAll(model_, opts.organRootDir, head,
                                        LoopSelection::Longest, &loadProgress_,
                                        onlyRanks.empty() && !readsNothing ? nullptr : &onlyRanks);

    // Now that the files have been opened, and only now, each sample can be
    // asked what pitch it holds. This has to happen after loading because one
    // of the routes the format offers is "it is in the file".
    resolveSamplePitches();
    if (samples_.bakes())
      juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(samples_.bakedCount())) +
                               " samples retuned at load, played with no interpolation at their pitch");
    if (const size_t shelved = samples_.shelvedCount(); shelved > 0)
      juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(shelved)) +
                               " samples hold their pipe's voicing shelf and harmonic level");
    loadTremulantShapes(opts.organRootDir);
  }

  // A load stopped while its samples were being read keeps what was read:
  // at the memory limit, when the system ran low, and when the player
  // pressed Cancel. The stops whose samples arrived play; the rest are
  // silent, and the organ says it is incomplete, so the player can leave out
  // perspectives or stops until it fits, or load it again in full.
  //
  // A stop for memory says its figures, in the log and to the player
  // (#1277): the limit with the voices' share taken off it, what the samples
  // took, and what the system had free. A stop that varies from one load to
  // the next is the system's figure; one at the same place, the limit's.
  const auto memoryStopFigures = [&](LoadResult& r) {
    const double ring = releaseBufferSeconds_ > 0.0 ? releaseBufferSeconds_ : kShortestRingSeconds;
    r.limitBytes = memoryLimitBytes();
    r.voicesBytes = voicePoolBytes(voicePool(), ring);
    r.samplesBytes = std::max<int64_t>(0, loadProgress_.usedBytes.load(std::memory_order_relaxed) -
                                              loadProgress_.askedAtStop.load(std::memory_order_relaxed));
    r.freeBytes = loadProgress_.freeAtStop.load(std::memory_order_relaxed);
    r.reserveBytes = loadProgress_.reserveBytes;
    const auto mb = [](int64_t b) { return juce::String(b / (1024 * 1024)) + " MB"; };
    juce::String line = "load: memory at the stop: limit " + mb(r.limitBytes) + ", of it voices " +
                        mb(r.voicesBytes) + " (" + juce::String(voicePool()) + "), samples " +
                        mb(r.samplesBytes) + " read, " +
                        mb(loadProgress_.askedAtStop.load(std::memory_order_relaxed)) + " more asked";
    if (r.freeBytes >= 0) line << "; free " << mb(r.freeBytes) << ", reserve " << mb(r.reserveBytes);
    juce::Logger::writeToLog(line + "; system: " + juce::String(memoryFigures()));
  };
  if (loadProgress_.isCancelled() && result.samples.loaded > 0) {
    const bool overBudget = loadProgress_.overBudget.load(std::memory_order_acquire);
    const bool low = loadProgress_.memoryLow.load(std::memory_order_relaxed);
    if (overBudget) memoryStopFigures(result);
    juce::Logger::writeToLog(juce::String("load: ") +
                             (!overBudget ? "cancelled by the player"
                              : low       ? "stopped: the system has little memory left"
                                          : "stopped at the memory limit") +
                             "; keeping the " + juce::String(result.samples.loaded) + " of " +
                             juce::String(result.samples.wanted) +
                             " samples read -- the organ is INCOMPLETE");
    result.incomplete = true;
    result.outOfMemory = overBudget;
    result.memoryLow = low;
    result.stoppedByPlayer = !overBudget;
    loadProgress_.cancelled.store(false, std::memory_order_release);
  }
  if (loadProgress_.isCancelled()) {
    const bool outOfMemory = loadProgress_.overBudget.load(std::memory_order_acquire);
    juce::Logger::writeToLog(outOfMemory
                                 ? "load: stopped at the memory limit, discarding partial organ"
                                 : "load: cancelled, discarding partial organ");
    if (outOfMemory) memoryStopFigures(result);
    leaveNoOrgan();
    voices_.setSampleProvider(samples_.provider());
    loadProgress_.phase.store(outOfMemory ? LoadProgress::Phase::Failed
                                          : LoadProgress::Phase::Cancelled,
                              std::memory_order_release);
    result.ok = false;
    result.outOfMemory = outOfMemory;
    result.memoryLow = loadProgress_.memoryLow.load(std::memory_order_relaxed);
    result.error = result.memoryLow
                       ? std::string("out of memory: the system has too little memory free for this "
                                     "organ's samples")
                   : outOfMemory
                       ? "out of memory: this organ's samples need more than the " +
                             std::to_string(memoryLimitBytes() / (1024 * 1024)) +
                             " MB memory limit"
                       : "cancelled";
    return result;
  }
  // The samples are in; what follows takes seconds on a large set, and the
  // window says so, step by step, where it used to sit at the last sample.
  if (!graphicsOnly) {
    phases.mark("samples read");
    loadProgress_.beginPhase(LoadProgress::Phase::Preparing);
    loadProgress_.beginStep(LoadProgress::Step::LettingGo);
  }
  // Still suspended, with no voice sounding: nothing else needs keeping.
  samples_.retireOldGenerations();
  // Rings for streamed releases as long as the disk this organ is on needs.
  // prepareEngine below builds the voice pool with them, and with windows to
  // read samples held compressed when there are any now.
  loadProgress_.beginStep(LoadProgress::Step::Voices, voicePool());
  sizeStreamRings();
  if (const size_t coded = samples_.codedCount(); coded > 0)
    juce::Logger::writeToLog("load: " + juce::String(static_cast<int>(coded)) +
                             " samples held compressed, " +
                             juce::String(samples_.residentBytes() / (1024 * 1024)) + " MB");
  voices_.setSampleProvider(samples_.provider());
  voices_.setSampleArriving([this](Id id) {
    const SampleBuffer* buf = samples_.describe(id);
    return buf != nullptr && !buf->here() && samples_.mayStillCome();
  });
  samplesComing_.store(samples_.mayStillCome());
  voices_.setFilling(samplesComing_.load());
  if (!graphicsOnly) phases.mark("voices");
  loadProgress_.beginStep(LoadProgress::Step::Releases);
  // A release to be read from its file's marker, in a file with no marker
  // and nothing after its loop, holds nothing to play. A GrandOrgue pipe
  // offers its own file's release beside any separate ones; started at the
  // file's head, it replayed the whole attack at full level as the "release"
  // and every note sounded on for the length of its recording.
  {
    int empties = 0;
    for (auto& [rankId, rank] : model_.ranks)
      for (auto& pipe : rank.pipes)
        for (auto& layer : pipe.layers)
          for (auto& rel : layer.releases) {
            if (rel.loadStartValue <= 0 && rel.loadStartType <= 0) continue;
            const SampleBuffer* buf = samples_.describe(rel.sample.sampleId);
            if (buf == nullptr) continue;
            rel.empty = buf->releaseHoldsNothing();
            empties += rel.empty ? 1 : 0;
          }
    if (empties > 0)
      juce::Logger::writeToLog("load: " + juce::String(empties) +
                               " release(s) named in their attack files, which hold none, left out");
  }
  phases.mark(graphicsOnly ? "samples (skipped)" : "samples");

  // The cache for the next load, written now, before the organ can be played,
  // unless the player chose to have it written while the organ plays. The
  // engine is still suspended: nothing sounds, and nothing competes with the
  // write. The load window shows its progress, and can skip it.
  // Not while samples are still on their way in: the organ is played already,
  // and the cache takes each one as it comes.
  if (!graphicsOnly && !cacheWhilePlaying_.load() && !samplesComing_.load() && samples_.cacheWriting()) {
    loadProgress_.beginPhase(LoadProgress::Phase::SavingCache);
    while (samples_.cacheWriting()) {
      if (skipCacheSave_.load()) {
        samples_.finishCacheWrite(true);
        juce::Logger::writeToLog("cache: skipped by the player; the next load reads the samples");
        break;
      }
      loadProgress_.archiveFraction.store(samples_.cacheWriteFraction(), std::memory_order_relaxed);
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    phases.mark("cache");
  }
  cacheChoicesAtLoad_ = graphicsOnly ? std::string() : cacheChoices();

  // Nearly six seconds on a large set, after the sample counter has reached
  // its total and stopped moving. Without a phase of its own the dialog sat
  // at "12148 of 12148 samples" while it did something else entirely.
  loadProgress_.beginPhase(LoadProgress::Phase::Preparing);

  // Rebuild everything that is derived from the model. prepareToPlay may not
  // have run yet (headless), in which case it will pick this up when it does.
  //
  // At the block size it was last prepared for, not getBlockSize(): that is
  // only what a host has REPORTED, and with none reporting -- the render tool,
  // a test -- it is 0, which sized the scratch buffers to one frame for the
  // next 256-frame block to write past.
  loadProgress_.beginStep(LoadProgress::Step::Audio, voicePool());
  {
    const std::lock_guard<std::mutex> lock(prepareMutex_);
    takePendingPrepare();
    if (sampleRate_ > 0.0) prepareEngine(sampleRate_, juce::jmax(1, maxBlock_));
  }
  phases.mark("audio");
  // The highest voice count and the late blocks are this organ's own.
  resetCounters();

  // A mapping and a set of combinations saved for this organ come back with
  // it. Missing is normal: it means the player has not saved any yet.
  loadMidiMap();
  split_.organLoaded(organFile(loadedOdf_, "split", ".mpsplit"), &model_, couplers_.inputKeyboards());
  // A stop whose ranks ship no pipes (a demo set's locked stops) sounds no
  // more than one left out. It and its copies on other pages are drawn as
  // the set draws them, with no veil: a click on one is refused, and a
  // tooltip names it as not available.
  // Only a load that reads samples can tell: a graphics-only one has no
  // archive and holds nothing, and every rank would look unshipped.
  loadProgress_.beginStep(LoadProgress::Step::Ranks);
  unshippedRanks_.clear();
  if (!graphicsOnly)
    for (const auto& [rankId, rank] : model_.ranks)
      if (!rank.pipes.empty() && !samples_.rankShipped(rank, model_, organRootDir_)) unshippedRanks_.insert(rankId);
  if (!unshippedRanks_.empty())
    juce::Logger::writeToLog("load: " + juce::String((int)unshippedRanks_.size()) +
                             " rank(s) list pipes and ship no samples; their stops are not available");
  phases.mark("ranks");
  // Again, for what the set ships: a stop whose pallets hold none of it is locked.
  if (!unshippedRanks_.empty()) findPalletStops();
  findControlStops();
  // A coupler or a tremulant works with the noise of its motor left out.
  for (const Id stopId : controlStops_) unloadedStops_.erase(stopId);
  unloadedSwitches_.clear();
  unavailable_.clear();
  std::unordered_set<Id> silent;
  lockedStops_.clear();
  for (const auto& e : stopList()) {
    if (e.playable) continue;
    lockedStops_.insert(e.stopId);
    unloadedStops_.erase(e.stopId);
    const auto it = model_.stops.find(e.stopId);
    if (it != model_.stops.end() && it->second.controllingSwitchId != 0) {
      const Id sw = playerSwitchFor(it->second.controllingSwitchId);
      silent.insert(sw);
      unavailable_.emplace(sw, Unavailable{e.stopId, true});
    }
    if (const auto knob = stopKnob_.find(e.stopId); knob != stopKnob_.end()) {
      silent.insert(knob->second);
      unavailable_.emplace(knob->second, Unavailable{e.stopId, true});
    }
  }
  for (Id stopId : unloadedStops_) {
    const auto it = model_.stops.find(stopId);
    if (it != model_.stops.end() && it->second.controllingSwitchId != 0) {
      const Id sw = playerSwitchFor(it->second.controllingSwitchId);
      unloadedSwitches_.insert(sw);
      unavailable_.emplace(sw, Unavailable{stopId, false});
    }
    const auto knob = stopKnob_.find(stopId);
    if (knob != stopKnob_.end()) {
      unloadedSwitches_.insert(knob->second);
      unavailable_.emplace(knob->second, Unavailable{stopId, false});
    }
  }
  // And every copy of those knobs on other pages: a set that draws a stop on
  // its console and again on a simple jamb links the two both ways, so each
  // follows the other (#53: Nancy's Simple Jamb showed demo-locked stops
  // undimmed). Both ways, unconditionally, is what makes a copy; a piston or
  // a tutti that drives stops one way is not one, and stays as it is.
  if (!unloadedSwitches_.empty() || !silent.empty()) {
    std::set<std::pair<Id, Id>> links;
    for (const auto& l : model_.switchLinkages)
      if (l.conditionSwitchId == 0 && l.sourceWhenEngaged && l.engageAction == 1 &&
          l.disengageAction == 2)
        links.insert({l.sourceSwitchId, l.destSwitchId});
    std::unordered_set<Id> seen(unloadedSwitches_.begin(), unloadedSwitches_.end());
    seen.insert(silent.begin(), silent.end());
    std::vector<Id> todo(seen.begin(), seen.end());
    while (!todo.empty()) {
      const Id at = todo.back();
      todo.pop_back();
      for (auto it = links.lower_bound({at, 0}); it != links.end() && it->first == at; ++it)
        if (links.count({it->second, at}) != 0 && seen.insert(it->second).second) {
          todo.push_back(it->second);
          // A copy is veiled when the stop was left out of the load. A stop
          // with no pipes is left as drawn: a click on it is refused and a
          // tooltip says why (ConsoleView).
          const auto why = unavailable_.find(at);
          if (why == unavailable_.end()) continue;
          unavailable_.emplace(it->second, why->second);
          if (!why->second.noPipes) unloadedSwitches_.insert(it->second);
        }
    }
  }
  // And held in, whatever would draw them. Only the click was refused: a
  // general, the crescendo, a tutti, a MIDI message or the organ's own wiring
  // still drew a locked stop, which then showed drawn and sounded nothing,
  // where the set's own player keeps it in. A switch that also draws a stop
  // with pipes stays free, and an organ with no pipes at all is no demo:
  // its stops are left as they are.
  if (lockedStops_.size() == model_.stops.size()) lockedStops_.clear();
  if (!lockedStops_.empty()) {
    auto drawsPlayable = [&](Id sw) {
      for (const auto* map : {&stopBySwitch_, &stopsBySwitch_})
        if (const auto it = map->find(sw); it != map->end())
          for (Id stopId : it->second)
            if (lockedStops_.count(stopId) == 0) return true;
      return false;
    };
    // Nor a switch the organ starts engaged: the Alessandria demo controls its
    // locked Tuba with the switch that runs the organ's noises.
    std::unordered_set<Id> held;
    auto hold = [&](Id sw) {
      if (sw == 0 || drawsPlayable(sw)) return;
      if (const auto s = model_.switches.find(sw); s != model_.switches.end() && s->second.defaultEngaged) return;
      held.insert(sw);
    };
    for (const auto& [sw, why] : unavailable_)
      if (why.noPipes) hold(sw);
    for (Id stopId : lockedStops_)
      if (const auto it = model_.stops.find(stopId); it != model_.stops.end())
        hold(it->second.controllingSwitchId);
    net().holdOff(std::move(held));
    for (Id stopId : lockedStops_) engagedStops_.erase(stopId);
    followEngaged();
    shownStale_ = shownStopsStale_ = true;
    stopsChanged_.store(true, std::memory_order_release);
  }
  loadProgress_.beginStep(LoadProgress::Step::Combinations);
  resetPlayerCombinations();
  followKeptOn();
  loadCombinations();

  phases.mark("prepare");
  juce::Logger::writeToLog("load: TOTAL         " +
                           juce::String(phases.sinceStart(), 1) + " ms  (" +
                           odfFile.getFileName() + ")");
  // The same load as the dialog showed it: the time under each of its labels.
  {
    const int64_t now = LoadProgress::nowMs();
    const int64_t began = loadProgress_.phaseBeganMs.load(std::memory_order_acquire);
    for (auto p : {LoadProgress::Phase::OpeningArchive, LoadProgress::Phase::ReadingArchive,
                   LoadProgress::Phase::ExtractingArchive, LoadProgress::Phase::ReadingDefinition,
                   LoadProgress::Phase::BuildingWind, LoadProgress::Phase::WiringConsole,
                   LoadProgress::Phase::FindingSamples, LoadProgress::Phase::ReadingCache,
                   LoadProgress::Phase::LoadingSamples, LoadProgress::Phase::Preparing}) {
      int64_t ms = loadProgress_.timeIn(p);
      // The stage still running is the last one, charged up to now.
      if (p == loadProgress_.phase.load(std::memory_order_acquire) && began > 0) ms += now - began;
      if (ms > 0)
        juce::Logger::writeToLog("stage: " + juce::String(LoadProgress::phaseName(p)) + "  " +
                                 juce::String(static_cast<double>(ms) / 1000.0, 1) + " s");
    }
  }

  // What the organ costs to hold, in the library's own terms. The process
  // will always be larger than this -- artwork, JUCE, the heap it has not
  // returned -- but this is the part that the memory settings actually move,
  // and it is the number to compare between two configurations of the same
  // set.
  {
    const auto mb = [](int64_t b) {
      return juce::String(b / (1024.0 * 1024.0), 1);
    };
    if (samples_.cacheBytesRead() > 0)
      juce::Logger::writeToLog("cache: read " + mb(samples_.cacheBytesRead()) +
                               " MB, samples not decoded");
    else if (samples_.cacheWriting())
      juce::Logger::writeToLog("cache: creating the sample cache, in the background");
    juce::Logger::writeToLog(
        "memory: resident " + mb(samples_.residentBytes()) + " MB" +
        ", streamed " + mb(samples_.streamedBytesSaved()) + " MB not held" +
        ", storage=" +
        (samples_.storage() == SampleStorage::Int16   ? "int16"
         : samples_.storage() == SampleStorage::Int20 ? "int20"
         : samples_.storage() == SampleStorage::Int24 ? "int24"
                                                      : "float32") +
        ", mono=" + (samples_.loadMono() ? "on" : "off") +
        ", compressed=" +
        (!samples_.codeSamples()                             ? "off"
         : samples_.codeLossy() != LossyLevel::None ? lossyLevelName(samples_.codeLossy())
                                                             : splitRiceLevelName(samples_.codeLevel())) +
        ", rate=" + (samples_.loadSampleRate() > 0.0
                         ? juce::String(samples_.loadSampleRate(), 0)
                         : juce::String("as recorded")) +
        ", streamReleases=" + (samples_.streamReleases() ? "on" : "off"));
  }

  // Only now, having got this far: an organ that failed to load is not one
  // worth reopening on the next start.
  setLastOrgan(effectiveOdf);
  // And the library it came from, so a definition moved away from its audio
  // later can still be matched to it.
  if (!graphicsOnly) rememberSampleLibrary(juce::File(organRootDir_));

  result.stopsEngaged = 0;
  // Only now: starting the organ above moves switches on this thread, and
  // the audio thread's own stage check must not move them at the same time.
  stagesReady_.store(true, std::memory_order_release);
  buildPipeStarts();
  palletsLive_.store(true, std::memory_order_release);
  palletsOpenEngaged_.store(true, std::memory_order_release);
  timeLinkages_.store(true, std::memory_order_release);
  loadMessageDue_.store(!graphicsOnly, std::memory_order_release);
  lampsAfterLoad_.store(true, std::memory_order_release);
  loadProgress_.phase.store(LoadProgress::Phase::Done,
                            std::memory_order_release);
  // Starting the organ moved its controls and switches, and that is the
  // organ's doing, not the player's: nothing to write.
  rememberedMovedAtMs_.store(0, std::memory_order_release);
  if (keepPortable_ && !graphicsOnly && result.samples.loaded > 0 && result.samples.failed == 0 &&
      result.samples.missing == 0 && !result.incomplete)
    writePortableCopy(effectiveOdf);
  result.ok = true;
  return result;
}

juce::File MasterpieceProcessor::portableRoot() {
  return mp::dataFolder()
      .getChildFile("Portable");
}

juce::File MasterpieceProcessor::portableCopyFor(const juce::File& originalOdf) {
  // "<original definition>\t<its copy>", one per line.
  juce::StringArray lines;
  lines.addLines(portableRoot().getChildFile("index.txt").loadFileAsString());
  for (const auto& line : lines) {
    const auto original = line.upToFirstOccurrenceOf("\t", false, false);
    if (original == originalOdf.getFullPathName())
      return juce::File(line.fromFirstOccurrenceOf("\t", false, false));
  }
  return {};
}

void MasterpieceProcessor::writePortableCopy(const juce::File& odf) {
  const juce::File root = portableRoot();
  // Already a copy, or opened from its packages: those keep their definition
  // and pictures unpacked, and need only the cache.
  if (odf.isAChildOf(root) || !packagedRootOf(organRootDir_).folder.empty()) return;
  const juce::File bundle = root.getChildFile(juce::String(organKey()));
  const juce::File stamp = bundle.getChildFile("stamp.txt");
  if (stamp.loadFileAsString().trim() == juce::String(loadedStamp_)) return;  // up to date

  const double started = juce::Time::getMillisecondCounterHiRes();
  bundle.deleteRecursively();
  // Everything under the organ's root but its audio -- the definition, the
  // console's pictures, their masks -- in the same places, so the copy is an
  // organ root of its own for either format.
  const juce::File organRoot{juce::String(organRootDir_)};
  const juce::File copy = bundle.getChildFile(odf.getRelativePathFrom(organRoot));
  if (!odf.isAChildOf(organRoot)) return;
  int64_t bytes = 0;
  int files = 0;
  for (const auto& entry : juce::RangedDirectoryIterator(organRoot, true, "*", juce::File::findFiles)) {
    const auto ext = entry.getFile().getFileExtension().toLowerCase();
    if (ext == ".wav" || ext == ".wv" || ext == ".aif" || ext == ".aiff" || ext == ".flac" ||
        ext == ".hbw" || ext == ".hbx" || ext == ".rar" || ext == ".zip" || ext == ".orgue")
      continue;
    const juce::File to = bundle.getChildFile(entry.getFile().getRelativePathFrom(organRoot));
    to.getParentDirectory().createDirectory();
    if (entry.getFile().copyFileTo(to)) {
      bytes += entry.getFileSize();
      ++files;
    }
  }
  if (!copy.existsAsFile()) {
    juce::Logger::writeToLog("portable: could not copy the definition to " + copy.getFullPathName());
    return;
  }
  mp::writeTextFile(stamp, juce::String(loadedStamp_));

  // The index: this original now has a copy.
  juce::StringArray lines;
  lines.addLines(root.getChildFile("index.txt").loadFileAsString());
  lines.removeEmptyStrings();
  for (int i = lines.size(); --i >= 0;)
    if (lines[i].upToFirstOccurrenceOf("\t", false, false) == odf.getFullPathName()) lines.remove(i);
  lines.add(odf.getFullPathName() + "\t" + copy.getFullPathName());
  mp::writeTextFile(root.getChildFile("index.txt"), lines.joinIntoString("\n") + "\n");
  juce::Logger::writeToLog("portable: a copy of the definition and " + juce::String(files - 1) + " other files (" +
                           juce::String(bytes / (1024.0 * 1024.0), 1) + " MB) in " + bundle.getFullPathName() +
                           ", after " + juce::String((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) +
                           " s; with its cache, the organ opens without its installation files");
}

std::vector<MasterpieceProcessor::StopEntry> MasterpieceProcessor::stopList() const {
  std::vector<StopEntry> out;
  out.reserve(model_.stops.size());
  for (const auto& [id, stop] : model_.stops) {
    // The organ's own setting: with its samples loaded, Alessandria's hidden
    // "GO Tuba 8'" read as a stop, and pushed in from the list it silenced
    // the Tuba on every keyboard.
    if (organsOwnStops_.count(id) != 0) continue;
    StopEntry e;
    e.stopId = id;
    e.divisionId = stop.divisionId;
    e.name = stop.name;
    // A stop whose ranks have no pipes cannot sound. Demo sets are full of
    // them, and a console that shows no difference between a stop that works
    // and one that was never shipped is actively misleading. A stop wired to
    // its pipes' pallets plays them too, and one that works a coupler or a
    // tremulant is a control in its own right. A tremulant with ranks of its
    // own keeps them to leave out in Organ settings.
    e.control = controlStops_.count(id) != 0 && stop.ranks.empty();
    e.playable = palletStops_.count(id) != 0 || controlStops_.count(id) != 0;
    for (const auto& entry : stop.ranks) {
      const auto rit = model_.ranks.find(entry.rankId);
      if (rit != model_.ranks.end() && !rit->second.pipes.empty() && unshippedRanks_.count(entry.rankId) == 0) {
        e.playable = true;
        break;
      }
    }
    out.push_back(std::move(e));
  }
  std::sort(out.begin(), out.end(), [](const StopEntry& a, const StopEntry& b) {
    if (a.divisionId != b.divisionId) return a.divisionId < b.divisionId;
    return a.stopId < b.stopId;
  });
  return out;
}

int MasterpieceProcessor::engageAllStops() {
  const AudioLock audio(*this);
  // Through the console, not around it: drawing every stop by hand is what a
  // player does to hear a tutti, and doing it any other way leaves the switch
  // states disagreeing with the stop list.
  for (const auto& [id, stop] : model_.stops) {
    (void)stop;
    setStopEngaged(id, true);
  }
  return static_cast<int>(engagedStops_.size());
}

namespace {
// The folder Masterpiece unpacked a package into, if this definition came
// from one: the nearest folder up that carries the archive marker.
juce::File packageFolderOf(const juce::File& odf) {
  juce::File dir = odf.getParentDirectory();
  for (int up = 0; up < 3 && dir.isDirectory(); ++up) {
    if (!readArchiveMarker(dir.getFullPathName().toStdString()).empty()) return dir;
    dir = dir.getParentDirectory();
  }
  return {};
}
constexpr const char* kChosenDefinition = "chosen-definition.txt";
// The spellings a package carries: matching is case-sensitive on Linux, and
// GrandOrgue sets inside Hauptwerk packages are often "Name.Organ".
// The Hauptwerk.xml pair is version 3's spelling of the first two, dots for underscores.
constexpr const char* kDefinitionPatterns =
    "*.Organ_Hauptwerk_xml;*.CustomOrgan_Hauptwerk_xml;*.organ;*.Organ;*.ORGAN;"
    "*.Organ.Hauptwerk.xml;*.CustomOrgan.Hauptwerk.xml";
}  // namespace

std::set<int> MasterpieceProcessor::requiredPackagesOf(const juce::File& odf) {
  // Read once per file and size: the list sits at the end of a definition
  // that can run to tens of megabytes, and the File menu asks every time.
  struct Seen {
    juce::Time modified;
    juce::int64 size = 0;
    std::set<int> packages;
  };
  static std::map<juce::String, Seen> cache;
  const auto key = odf.getFullPathName();
  const auto modified = odf.getLastModificationTime();
  const auto size = odf.getSize();
  if (const auto it = cache.find(key); it != cache.end() && it->second.modified == modified && it->second.size == size)
    return it->second.packages;
  std::set<int> packages;
  const juce::String text = odf.loadFileAsString();
  const int start = text.indexOf("ObjectType=\"RequiredInstallationPackage\"");
  if (start >= 0) {
    const int end = text.indexOf(start, "</ObjectList>");
    const juce::String list = text.substring(start, end < 0 ? text.length() : end);
    // The full spelling and the compact one (<o><a>id</a>...).
    for (const juce::String open : {juce::String("<InstallationPackageID>"), juce::String("<o><a>")}) {
      for (int at = list.indexOf(open); at >= 0; at = list.indexOf(at + 1, open)) {
        const int id = list.substring(at + open.length()).getIntValue();
        if (id > 0) packages.insert(id);
      }
    }
  }
  cache[key] = {modified, size, packages};
  return packages;
}

juce::Array<juce::File> MasterpieceProcessor::organVersions(const juce::File& odf) {
  juce::Array<juce::File> out;
  if (!odf.existsAsFile()) return out;
  const juce::File package = packageFolderOf(odf);
  if (package != juce::File()) {
    package.findChildFiles(out, juce::File::findFiles, true, kDefinitionPatterns);
  } else {
    odf.getParentDirectory().findChildFiles(out, juce::File::findFiles, false, kDefinitionPatterns);
    // A Hauptwerk organs folder keeps every organ's definition in one
    // OrganDefinitions (#1259): there, a version is a definition of the same
    // packages, its perspectives or a full and a light one, not every organ.
    // A definition that names no packages cannot be told apart: all stay.
    const auto mine = odf.getParentDirectory().getFileName().equalsIgnoreCase("OrganDefinitions")
                          ? requiredPackagesOf(odf)
                          : std::set<int>{};
    if (!mine.empty()) {
      juce::Array<juce::File> same;
      for (const auto& f : out) {
        if (f == odf) {
          same.add(f);
          continue;
        }
        const auto theirs = requiredPackagesOf(f);
        if (std::any_of(theirs.begin(), theirs.end(), [&](int p) { return mine.count(p) != 0; })) same.add(f);
      }
      out = same;
    }
  }
  out.sort();
  return out;
}

juce::File MasterpieceProcessor::packagedArchiveOf(const juce::File& odf) {
  const juce::File package = packageFolderOf(odf);
  if (package == juce::File()) return {};
  const std::string archive = readArchiveMarker(package.getFullPathName().toStdString());
  return archive.empty() ? juce::File() : juce::File(juce::String::fromUTF8(archive.c_str()));
}

void MasterpieceProcessor::rememberDefinition(const juce::File& odf) {
  const juce::File package = packageFolderOf(odf);
  if (package == juce::File()) return;
  mp::writeTextFile(package.getChildFile(kChosenDefinition), odf.getRelativePathFrom(package));
}

juce::File MasterpieceProcessor::rememberedDefinition(const juce::Array<juce::File>& definitions) {
  if (definitions.isEmpty()) return {};
  const juce::File package = packageFolderOf(definitions.getFirst());
  if (package == juce::File()) return {};
  const juce::File marker = package.getChildFile(kChosenDefinition);
  if (!marker.existsAsFile()) return {};
  const juce::File chosen = package.getChildFile(marker.loadFileAsString().trim());
  return definitions.contains(chosen) ? chosen : juce::File();
}

juce::Array<juce::File> MasterpieceProcessor::openPackagedOrgan(const juce::File& archiveFile,
                                                               juce::String& error) {
  struct Opening {
    std::atomic<bool>& on;
    explicit Opening(std::atomic<bool>& flag) : on(flag) { on.store(true, std::memory_order_release); }
    ~Opening() { on.store(false, std::memory_order_release); }
  } const opening(openingPackage_);
  OrganArchive archive;
  std::string why;
  std::vector<std::string> damaged;
  const std::string archivePath = archiveFile.getFullPathName().toStdString();
  // Every step is written down, and every failure with the file it was in:
  // "it does not open" is all a player can say otherwise, and a report
  // from someone else's machine is only as good as its log (#53).
  const auto started = juce::Time::getMillisecondCounterHiRes();
  const auto seconds = [started] {
    return juce::String((juce::Time::getMillisecondCounterHiRes() - started) / 1000.0, 1) + " s";
  };
  const auto fail = [&](const std::string& message) {
    error = message;
    loadProgress_.beginPhase(message == "cancelled" ? LoadProgress::Phase::Cancelled
                                                    : LoadProgress::Phase::Failed);
    juce::Logger::writeToLog("archive: FAILED after " + seconds() + ": " + juce::String(message));
    return juce::Array<juce::File>();
  };
  juce::Logger::writeToLog("archive: opening " + archiveFile.getFullPathName());
  if (!archive.discover(archivePath, why)) return fail(why);
  const bool inspected = archive.inspect(why);
  juce::Logger::writeToLog("archive: " + juce::String(static_cast<int>(archive.archives().size())) +
                           " archive(s) for this organ:");
  for (const auto& line : archive.report()) juce::Logger::writeToLog("archive:   " + juce::String(line));
  if (!inspected) return fail(why);
  // Named by the archives themselves, so the same packages open the same
  // folder -- and the organ keeps its settings -- however they were reached.
  const juce::File dir = packagedFolderFor(juce::String(archive.identity()));
  const std::string index = dir.getChildFile("archive-index.txt").getFullPathName().toStdString();
  const std::string marked = readArchiveMarker(dir.getFullPathName().toStdString());
  const bool ready = !marked.empty() && archive.loadIndexFor(index);
  if (loadProgress_.isCancelled()) return fail("cancelled");
  if (ready) {
    juce::Logger::writeToLog("archive: already unpacked in " + dir.getFullPathName());
    // The same set opened from somewhere else -- copied to a faster disk, or
    // moved: its samples are read from here from now on, not from the first
    // place it was opened, which may be slower or gone.
    if (marked != archivePath) {
      archive.saveIndex(index);
      writeArchiveMarker(dir.getFullPathName().toStdString(), archivePath);
      juce::Logger::writeToLog("archive: now read from " + juce::String(archivePath) +
                               " (was " + juce::String(marked) + ")");
    }
  } else {
    dir.deleteRecursively();
    dir.createDirectory();
    juce::Logger::writeToLog("archive: reading the file lists");
    const auto progress = [this](double fraction) {
      loadProgress_.archiveFraction.store(fraction, std::memory_order_relaxed);
      loadProgress_.waitWhileHeld();
      return !loadProgress_.isCancelled();
    };
    loadProgress_.beginPhase(LoadProgress::Phase::ReadingArchive);
    if (!archive.index(why, progress, dir.getFullPathName().toStdString())) {
      dir.deleteRecursively();
      return fail(why);
    }
    for (const auto& line : archive.report())
      if (line.find(" files") != std::string::npos)
        juce::Logger::writeToLog("archive:   " + juce::String(line));
    juce::Logger::writeToLog("archive: " + juce::String(static_cast<int>(archive.entries().size())) +
                             " files indexed after " + seconds() + "; unpacking the definitions and artwork");
    loadProgress_.beginPhase(LoadProgress::Phase::ExtractingArchive);
    if (!archive.unpackSmallFiles(dir.getFullPathName().toStdString(), why, damaged, progress)) {
      dir.deleteRecursively();
      return fail(why);
    }
    for (const auto& line : damaged) juce::Logger::writeToLog("archive: " + juce::String(line));
    archive.saveIndex(index);
    // Written last: a folder without it is an unpack that did not finish. Not
    // written at all when something was damaged, so the same packages
    // downloaded again -- same names, same sizes, same folder -- are unpacked
    // afresh rather than left with the holes.
    if (damaged.empty()) writeArchiveMarker(dir.getFullPathName().toStdString(), archivePath);
  }
  juce::Array<juce::File> definitions;
  dir.findChildFiles(definitions, juce::File::findFiles, true,
                     kDefinitionPatterns);
  definitions.sort();
  if (loadProgress_.isCancelled()) return fail("cancelled");
  // A damaged archive is said in so many words, with what to do about it:
  // the path inside the archive alone reads like a file missing from disk.
  juce::String damage;
  if (!damaged.empty()) {
    for (size_t i = 0; i < damaged.size() && i < 3; ++i) damage << juce::String(damaged[i]) << "\n";
    if (damaged.size() > 3) damage << "and " << static_cast<int>(damaged.size() - 3) << " more\n";
    damage << "\nThe archive is damaged, usually by a download that was cut short or "
              "corrupted. Test it in 7-Zip or WinRAR, and download it again.";
  }
  if (definitions.isEmpty()) {
    // A set can carry its definition encrypted in the definitions folder
    // (.Organ.Hauptwerk.hbx, later .Organ_Hauptwerk_hbx): the definition is
    // there, in a form only the program it was made for reads (Haverhill).
    juce::String encryptedDefinition;
    for (const auto& e : archive.entries()) {
      const juce::String path = juce::String::fromUTF8(e.path.c_str());
      if (path.startsWithIgnoreCase("OrganDefinitions/") &&
          (path.endsWithIgnoreCase(".hbx") || path.endsWithIgnoreCase("_hbx") || path.endsWithIgnoreCase(".hbw"))) {
        encryptedDefinition = path.fromLastOccurrenceOf("/", false, false);
        break;
      }
    }
    error = damage.isNotEmpty()
                ? "the organ definition could not be read.\n\n" + damage
            : encryptedDefinition.isNotEmpty()
                ? "the organ definition in \"" + archiveFile.getFileName() + "\" is encrypted (" +
                      encryptedDefinition +
                      "). Encrypted sets can only be played by the program they were encrypted for."
                : "there is no organ definition file (.Organ_Hauptwerk_xml) in \"" +
                      archiveFile.getFileName() + "\" or the packages beside it.";
    juce::Logger::writeToLog("archive: FAILED after " + seconds() + ": " + error);
    loadProgress_.beginPhase(LoadProgress::Phase::Failed);
    return definitions;
  }
  juce::Logger::writeToLog("archive: ready after " + seconds() + ", " +
                           juce::String(definitions.size()) + " organ definition(s):");
  for (const auto& d : definitions) juce::Logger::writeToLog("archive:   " + d.getFileName());
  loadProgress_.beginPhase(LoadProgress::Phase::Done);
  // The organ opens, and the player is told what is missing from it.
  if (damage.isNotEmpty())
    error = "Some of its files could not be read, so parts of the console may be missing.\n\n" +
            damage;
  return definitions;
}

// ------------------------------------------------- ready lamp and power

MasterpieceProcessor::ReadyLamp MasterpieceProcessor::readyLamp() const {
  ReadyLamp lamp;
  lamp.kind = static_cast<MidiSourceKind>(lampKind_.load(std::memory_order_relaxed));
  lamp.channel = lampChannel_.load(std::memory_order_relaxed);
  lamp.number = lampNumber_.load(std::memory_order_relaxed);
  return lamp;
}

void MasterpieceProcessor::setReadyLamp(const ReadyLamp& lamp) {
  const bool usable = lamp.kind == MidiSourceKind::Note || lamp.kind == MidiSourceKind::ControlChange;
  lampKind_.store(static_cast<int>(usable ? lamp.kind : MidiSourceKind::None), std::memory_order_relaxed);
  lampChannel_.store(juce::jlimit(1, 16, lamp.channel), std::memory_order_relaxed);
  lampNumber_.store(juce::jlimit(0, 127, lamp.number), std::memory_order_relaxed);
  writeGlobalFile();
}

bool MasterpieceProcessor::setLoadMessage(const juce::String& hex) {
  std::vector<uint8_t> bytes;
  if (!parseMidiText(hex.toStdString(), bytes)) return false;
  if (bytes == loadMessage_) return true;
  {
    const AudioLock audio(*this);
    loadMessage_.swap(bytes);
  }
  writeGlobalFile();
  return true;
}

juce::String MasterpieceProcessor::loadMessage() const { return juce::String(midiText(loadMessage_)); }

bool MasterpieceProcessor::setUnloadMessage(const juce::String& hex) {
  std::vector<uint8_t> bytes;
  if (!parseMidiText(hex.toStdString(), bytes)) return false;
  if (bytes == unloadMessage_) return true;
  {
    const AudioLock audio(*this);
    unloadMessage_.swap(bytes);
  }
  writeGlobalFile();
  return true;
}

juce::String MasterpieceProcessor::unloadMessage() const { return juce::String(midiText(unloadMessage_)); }

void MasterpieceProcessor::sendUnloadMessage() {
  // An organ loaded for its console only had no load message: no unload
  // message either (#764).
  if (unloadMessage_.empty() || loadedOdf_ == juce::File() || !organReady_.load(std::memory_order_acquire))
    return;
  // Under the lock: the audio thread sends on the same output.
  const AudioLock audio(*this);
  if (midiOut_ == nullptr && !outgoingProbe) return;
  juce::MidiBuffer out;
  addMessages(out, unloadMessage_);
  sendOut(out);
  if (outgoingProbe) outgoingProbe(out);
}

bool MasterpieceProcessor::sendMidiNow(const juce::String& hex) {
  std::vector<uint8_t> bytes;
  if (!parseMidiText(hex.toStdString(), bytes) || bytes.empty()) return false;
  const AudioLock audio(*this);
  if (midiOut_ == nullptr && !outgoingProbe) return false;
  juce::MidiBuffer out;
  addMessages(out, bytes);
  sendOut(out);
  if (outgoingProbe) outgoingProbe(out);
  return true;
}

bool MasterpieceProcessor::setReadyLampMessages(const juce::String& litHex, const juce::String& darkHex) {
  std::vector<uint8_t> lit, dark;
  if (!parseMidiText(litHex.toStdString(), lit) || !parseMidiText(darkHex.toStdString(), dark)) return false;
  if (lit == lampLit_ && dark == lampDark_) return true;
  {
    const AudioLock audio(*this);
    lampLit_.swap(lit);
    lampDark_.swap(dark);
    // Sent again in the new form at the next block.
    lampSent_ = -1;
  }
  writeGlobalFile();
  return true;
}

juce::String MasterpieceProcessor::readyLampLitMessages() const { return juce::String(midiText(lampLit_)); }
juce::String MasterpieceProcessor::readyLampDarkMessages() const { return juce::String(midiText(lampDark_)); }

void MasterpieceProcessor::addMessages(juce::MidiBuffer& buffer, const std::vector<uint8_t>& bytes) {
  for (size_t at = 0; at < bytes.size();) {
    const size_t n = midiMessageLength(bytes, at);
    if (n == 0) break;
    buffer.addEvent(bytes.data() + at, static_cast<int>(n), 0);
    at += n;
  }
}

bool MasterpieceProcessor::readyLampMessage(const ReadyLamp& lamp, bool lit, RawMidi& out) {
  const int ch = juce::jlimit(1, 16, lamp.channel) - 1;
  const auto n = static_cast<uint8_t>(juce::jlimit(0, 127, lamp.number));
  if (lamp.kind == MidiSourceKind::Note) {
    out.bytes[0] = static_cast<uint8_t>((lit ? 0x90 : 0x80) | ch);
    out.bytes[1] = n;
    out.bytes[2] = lit ? 127 : 0;
  } else if (lamp.kind == MidiSourceKind::ControlChange) {
    out.bytes[0] = static_cast<uint8_t>(0xB0 | ch);
    out.bytes[1] = n;
    out.bytes[2] = lit ? 127 : 0;
  } else {
    return false;
  }
  out.size = 3;
  return true;
}

void MasterpieceProcessor::addReadyLamp(juce::MidiBuffer& to, bool lit) const {
  RawMidi raw;
  if (readyLampMessage(readyLamp(), lit, raw)) to.addEvent(raw.bytes, raw.size, 0);
  addMessages(to, lit ? lampLit_ : lampDark_);
}

// Lit with an organ ready, dark with none; blinking once a second while one
// loads, and four times a second while a quit or power-off button is held,
// so a player who lets go in time knows nothing will happen.
void MasterpieceProcessor::pumpReadyLamp(int numFrames) {
  const double rate = lampRate_.load(std::memory_order_relaxed);
  lampFrames_ += static_cast<uint64_t>(juce::jmax(0, numFrames));
  const double t = static_cast<double>(lampFrames_) / rate;
  int lit;
  if (powerHeld_ != MidiTargetKind::None)
    lit = static_cast<int>(t * 8.0) % 2 == 0 ? 1 : 0;
  else if (organLoading())
    lit = static_cast<int>(t * 2.0) % 2 == 0 ? 1 : 0;
  else
    lit = organReady_.load(std::memory_order_acquire) ? 1 : 0;
  lampState_.store(lit, std::memory_order_relaxed);

  // The quit and power-off buttons count their time here too, so a held one
  // fires even in a block with no MIDI.
  powerClockFrames_ += static_cast<uint64_t>(juce::jmax(0, numFrames));
  if (powerHeld_ != MidiTargetKind::None) {
    const int kind = powerHeld_ == MidiTargetKind::PowerOffComputer ? 2 : 1;
    const double held = static_cast<double>(powerClockFrames_ - powerHeldSince_) / rate;
    if (held >= kPowerHoldSeconds) {
      pendingPower_.store(kind, std::memory_order_release);
      powerShown_.store(100 + kind, std::memory_order_relaxed);
      powerHeld_ = MidiTargetKind::None;
    } else {
      powerShown_.store(kind * 10 + static_cast<int>(std::ceil(kPowerHoldSeconds - held)), std::memory_order_relaxed);
    }
  } else if (const int shown = powerShown_.load(std::memory_order_relaxed); shown > 0 && shown < 100) {
    powerShown_.store(0, std::memory_order_relaxed);  // let go in time
  }

  const ReadyLamp lamp = readyLamp();
  const bool own = !lampLit_.empty() || !lampDark_.empty();
  if ((lamp.kind == MidiSourceKind::None && !own) || (midiOut_ == nullptr && !outgoingProbe)) {
    lampSent_ = -1;
    return;
  }
  if (lit == lampSent_) return;
  // The block after a load opens with the load message; the lamp follows in
  // the next one.
  if (lampsAfterLoad_.load(std::memory_order_acquire)) return;
  lampSent_ = lit;
  // Into a block sized once, so a long message allocates nothing here.
  lampOut_.clear();
  addReadyLamp(lampOut_, lit == 1);
  if (lampOut_.isEmpty()) return;
  sendOut(lampOut_);
  if (outgoingProbe) outgoingProbe(lampOut_);
}

void MasterpieceProcessor::powerButton(MidiTargetKind kind, bool pressed, bool hasRelease) {
  const double rate = sampleRate_ > 0.0 ? sampleRate_ : 48000.0;
  const double ran = static_cast<double>(powerClockFrames_) / rate;
  if (ran < kPowerArmSeconds) {
    // Before it is armed nothing counts, not even the start of a hold.
    powerHeld_ = MidiTargetKind::None;
    powerLastPress_ = MidiTargetKind::None;
    if (pressed)
      powerNotArmedSeconds_.store(juce::jmax(1, static_cast<int>(kPowerArmSeconds - ran + 0.999)),
                                  std::memory_order_release);
    return;
  }
  if (!hasRelease) {
    // A program change or a system exclusive message says nothing when the
    // button is let go, so it is pressed twice.
    if (!pressed) return;
    if (powerLastPress_ == kind &&
        static_cast<double>(powerClockFrames_ - powerLastPressAt_) <= kPowerTwiceSeconds * rate) {
      pendingPower_.store(kind == MidiTargetKind::PowerOffComputer ? 2 : 1, std::memory_order_release);
      powerShown_.store(kind == MidiTargetKind::PowerOffComputer ? 102 : 101, std::memory_order_relaxed);
      powerLastPress_ = MidiTargetKind::None;
      return;
    }
    powerLastPress_ = kind;
    powerLastPressAt_ = powerClockFrames_;
    return;
  }
  if (pressed) {
    if (powerHeld_ != kind) {
      powerHeld_ = kind;
      powerHeldSince_ = powerClockFrames_;
    }
  } else if (powerHeld_ == kind) {
    powerHeld_ = MidiTargetKind::None;  // let go in time: nothing happens
    powerTooShort_.store(true, std::memory_order_release);
  }
}

void MasterpieceProcessor::serviceMidiRequests() {
  // A learn the audio thread has taken goes into the map here, between
  // blocks. Saved with the map's other changes (saveMidiMapIfDirty).
  if (takePending_.load(std::memory_order_acquire)) {
    const AudioLock audio(*this);
    applyTakenCapture();
  }
  if (learnedCount_ != litLearned_) {
    litLearned_ = learnedCount_;
    if (!lightLearnedPad(lastLearned_)) {
      // Without a lamp of its own, the button itself is told where its stop is.
      const AudioLock audio(*this);
      if (echoedLit(lastLearned_)) echoLamp(lastLearned_.source, true);
      sendGathered();
    }
  }
  if (const int left = powerNotArmedSeconds_.exchange(0, std::memory_order_acq_rel); left > 0) {
    juce::Logger::writeToLog("midi: quit/power-off button ignored, armed in " + juce::String(left) + " s");
    powerNotice_ = TRANS("Quit and power-off buttons work once Masterpiece has run two minutes: %1 s left")
                       .replace("%1", juce::String(left));
  }
  if (powerTooShort_.exchange(false, std::memory_order_acq_rel))
    powerNotice_ = TRANS("Hold the quit or power-off button three seconds");
  if (const int cents = pendingPitchCents_.exchange(0, std::memory_order_acq_rel); cents != 0)
    setMasterPitchHz(masterPitchHz() * std::pow(2.0, cents / 1200.0));
  if (pendingPanic_.exchange(false, std::memory_order_acq_rel)) releaseAllKeys();
  if (const int64_t t = pendingTemperament_.exchange(0, std::memory_order_acq_rel); t > 0) {
    const Id target = static_cast<Id>(t - 1);
    if (target == 0) {
      setTemperament("");
    } else {
      for (const auto& lib : temperamentLibrary())
        if (temperamentTarget(lib.name) == target) {
          setTemperament(lib.name);
          break;
        }
      for (const auto& saved : savedTemperaments_)
        if (temperamentTarget(temperamentKey(saved)) == target) {
          setTemperament(saved);
          break;
        }
    }
  }
  if (const int p = pendingPower_.exchange(0, std::memory_order_acq_rel); p != 0) {
    // Shutting the computer down needs the same permission the control API's
    // powerOff does (Settings, Remote control): a learned button alone is
    // not enough. Quitting saves first and is always allowed.
    if (p == 2 && !remote_.allowPowerOff) {
      juce::Logger::writeToLog("midi: power-off button held, refused: shutting the computer down is not "
                               "allowed (Settings, Remote control)");
      powerNotice_ = TRANS("Shutting the computer down is not allowed: turn it on in Settings, Remote control");
      return;
    }
    juce::Logger::writeToLog(p == 2 ? "midi: power-off button held, shutting down"
                                    : "midi: quit button held, quitting");
    if (onPowerRequest) onPowerRequest(p == 2);
  }
}

juce::String MasterpieceProcessor::takePowerNotice() { return std::exchange(powerNotice_, {}); }

bool MasterpieceProcessor::stopLoad(int timeoutMs) {
  const auto running = [this] { return loadUnderWay(); };
  if (!running()) return true;
  cancelLoad();
  const auto until = juce::Time::getMillisecondCounter() + static_cast<juce::uint32>(timeoutMs);
  while (running()) {
    if (juce::Time::getMillisecondCounter() > until) {
      juce::Logger::writeToLog("load: still running " + juce::String(timeoutMs) + " ms after the cancel");
      return false;
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  juce::Logger::writeToLog("load: stopped for the program to close");
  return true;
}

// ------------------------------------------------------- the MIDI window

void MasterpieceProcessor::sendKey(Id keyboard, int midiNote, int velocity, bool on) {
  RawMidi raw;
  for (const auto& s : midiMap_.sends())
    if (s.targetKind == MidiTargetKind::Keyboard && s.targetId == keyboard &&
        MidiMap::keyMessage(s, midiNote, velocity, on, raw))
      if (auto* into = sendBuffer(s.device)) into->addEvent(raw.bytes, raw.size, 0);
}

std::vector<MidiRecorder::TakeEvent> MasterpieceProcessor::takeSoFar() const {
  const AudioLock audio(const_cast<MasterpieceProcessor&>(*this));
  return recorder_.takeEvents();
}

bool MasterpieceProcessor::saveTakeForSequencer(const juce::File& file, bool markers) const {
  const auto events = takeSoFar();
  // A track per keyboard, in the organ's keyboard order, then "Other" for
  // notes that reach none and "Pedals" for the swell and crescendo pedals.
  std::vector<Id> keyboards;
  for (const auto& [id, k] : model_.keyboards) keyboards.push_back(id);
  std::sort(keyboards.begin(), keyboards.end());
  const size_t other = keyboards.size(), pedals = keyboards.size() + 1;
  std::vector<juce::MidiMessageSequence> tracks(keyboards.size() + 2);
  std::map<Id, size_t> trackOf;
  juce::MidiMessageSequence markerSeq;  // the first track's, with the tempo
  for (size_t i = 0; i < keyboards.size(); ++i) trackOf[keyboards[i]] = i;

  // What a switch is called: the stop it works, or the switch's own name.
  auto nameOf = [this](Id switchId) {
    if (const std::string stop = stopNameOn(switchId); !stop.empty()) return juce::String::fromUTF8(stop.c_str());
    const auto it = model_.switches.find(switchId);
    return it != model_.switches.end() && !it->second.name.empty() ? juce::String::fromUTF8(it->second.name.c_str())
                                                                     : juce::String(static_cast<int>(switchId));
  };

  // Times from the first event kept: 120 bpm at 960 ticks a quarter, so a
  // second is 1920 ticks.
  constexpr double kTicksPerSecond = 1920.0;
  double start = -1.0, last = 0.0;
  auto ticks = [&](double seconds) { return std::round((seconds - start) * kTicksPerSecond); };
  // Keys down, per track, channel and note: a second note-on gets a note-off
  // first, a note-off for a key not down is dropped, and every key still down
  // at the end is let go there.
  std::set<std::tuple<size_t, int, int>> down;

  for (const auto& e : events) {
    const juce::MidiMessage& m = e.message;
    if (m.isSysEx() || m.isActiveSense() || m.isMidiClock() || m.isMidiStart() || m.isMidiStop() ||
        m.isMidiContinue() || m.isMetaEvent())
      continue;
    MidiSource source;
    int value = 0;
    if (m.isNoteOnOrOff()) {
      source.kind = MidiSourceKind::Note;
      source.number = m.getNoteNumber();
      value = m.isNoteOn() ? m.getVelocity() : 0;
    } else if (m.isController()) {
      source.kind = MidiSourceKind::ControlChange;
      source.number = m.getControllerNumber();
      value = m.getControllerValue();
    } else if (m.isProgramChange()) {
      source.kind = MidiSourceKind::ProgramChange;
      source.number = m.getProgramChangeNumber();
      value = 127;
    }
    source.channel = m.getChannel();
    source.deviceId = e.deviceId;
    // What the message did on the console: the binding a press finds.
    const MidiAction action = source.kind == MidiSourceKind::None
                                  ? MidiAction{}
                                  : midiMap_.actionFor(source, value > 0 ? value : 127);
    if (action.valid() && action.kind != MidiTargetKind::Keyboard) {
      if (action.kind == MidiTargetKind::Switch) {
        // A stop or a coupler: a marker with its name, on the press.
        if (markers && value > 0) {
          if (start < 0.0) start = e.seconds;
          juce::String text = nameOf(action.targetId) + (action.toggled ? juce::String() : (action.engage ? " on" : " off"));
          // And every other stop the same button works.
          if (action.alsoDrives != nullptr)
            for (const auto& b : *action.alsoDrives)
              text << ", " << nameOf(b.targetId)
                   << (b.trigger == MidiTrigger::Toggle || b.trigger == MidiTrigger::ToggleBoth ? ""
                       : b.trigger == MidiTrigger::DisengageOnly ? " off"
                                                                 : " on");
          auto marker = juce::MidiMessage::textMetaEvent(6, text);
          marker.setTimeStamp(ticks(e.seconds));
          markerSeq.addEvent(marker);
          last = std::max(last, e.seconds);
        }
      } else if (action.kind == MidiTargetKind::ContinuousControl) {
        if (start < 0.0) start = e.seconds;
        auto cc = juce::MidiMessage::controllerEvent(1, 11, juce::jlimit(0, 127, value));
        cc.setTimeStamp(ticks(e.seconds));
        tracks[pedals].addEvent(cc);
        last = std::max(last, e.seconds);
      }
      // Every other mapped message works the program: left out.
      continue;
    }
    if (!m.isNoteOnOrOff()) continue;
    const Id keyboard = keyboardForChannel(m.getChannel(), e.deviceId);
    const auto at = trackOf.find(keyboard);
    const size_t track = at != trackOf.end() ? at->second : other;
    const auto key = std::make_tuple(track, m.getChannel(), m.getNoteNumber());
    if (start < 0.0) start = e.seconds;
    const double t = ticks(e.seconds);
    if (m.isNoteOn()) {
      if (down.count(key) != 0) {
        auto off = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
        off.setTimeStamp(t);
        tracks[track].addEvent(off);
      }
      auto on = juce::MidiMessage::noteOn(m.getChannel(), m.getNoteNumber(), m.getVelocity());
      on.setTimeStamp(t);
      tracks[track].addEvent(on);
      down.insert(key);
    } else {
      if (down.erase(key) == 0) continue;
      auto off = juce::MidiMessage::noteOff(m.getChannel(), m.getNoteNumber());
      off.setTimeStamp(t);
      tracks[track].addEvent(off);
    }
    last = std::max(last, e.seconds);
  }
  if (start < 0.0) start = 0.0;
  // Keys still down are let go where the take ends, so none is left with no
  // length.
  const double end = std::max(last, recorder_.endSeconds());
  for (const auto& [track, channel, note] : down) {
    auto off = juce::MidiMessage::noteOff(channel, note);
    off.setTimeStamp(ticks(end));
    tracks[track].addEvent(off);
  }

  juce::MidiFile out;
  out.setTicksPerQuarterNote(960);
  juce::MidiMessageSequence first;
  first.addEvent(juce::MidiMessage::tempoMetaEvent(500000), 0.0);
  first.addEvent(juce::MidiMessage::textMetaEvent(1, juce::String::fromUTF8(model_.organName.c_str())), 0.0);
  first.addSequence(markerSeq, 0.0);
  out.addTrack(first);
  auto named = [](const juce::String& name, juce::MidiMessageSequence& seq) {
    seq.addEvent(juce::MidiMessage::textMetaEvent(3, name), 0.0);
    seq.sort();
    seq.updateMatchedPairs();
    return seq;
  };
  for (size_t i = 0; i < keyboards.size(); ++i)
    out.addTrack(named(juce::String::fromUTF8(model_.keyboards.at(keyboards[i]).name.c_str()), tracks[i]));
  if (tracks[other].getNumEvents() > 0) out.addTrack(named("Other", tracks[other]));
  if (tracks[pedals].getNumEvents() > 0) out.addTrack(named("Pedals", tracks[pedals]));

  return MidiRecorder::writeMidi(file, out, 1);
}

void MasterpieceProcessor::recordRegistration() {
  const bool recording = recorder_.isRecording();
  if (recording) {
    // A recording begun: every switch, so the take opens on its registration.
    const bool whole = !takeWasRecording_;
    for (size_t i = 0; i < takeSwitches_.size(); ++i) {
      const uint8_t now = engagedSwitches_.count(takeSwitches_[i]) != 0 ? 1 : 0;
      if (!whole && now == takeSwitchState_[i]) continue;
      takeSwitchState_[i] = now;
      recorder_.captureRegistration(static_cast<uint32_t>(takeSwitches_[i]), now != 0);
    }
  }
  takeWasRecording_ = recording;
}

bool MasterpieceProcessor::worksRegistration(int deviceId, const juce::MidiMessage& msg) const {
  MidiSource source;
  if (msg.isNoteOnOrOff()) {
    source.kind = MidiSourceKind::Note;
    source.number = msg.getNoteNumber();
  } else if (msg.isController()) {
    source.kind = MidiSourceKind::ControlChange;
    source.number = msg.getControllerNumber();
  } else if (msg.isProgramChange()) {
    source.kind = MidiSourceKind::ProgramChange;
    source.number = msg.getProgramChangeNumber();
  } else if (msg.isSysEx()) {
    source.kind = MidiSourceKind::SysEx;
    source.number = sysExId(msg.getSysExData(), msg.getSysExDataSize());
  } else {
    return false;
  }
  source.channel = source.kind == MidiSourceKind::SysEx ? 0 : msg.getChannel();
  source.deviceId = deviceId;
  // The sequencer's buttons, the player's pistons and the setter as well:
  // played back, a piston would also store into the player's memory.
  const MidiTargetKind kind = midiMap_.actionFor(source, 127).kind;
  switch (kind) {
    case MidiTargetKind::Switch:
    case MidiTargetKind::StepperDigit:
    case MidiTargetKind::StepperHundred:
    case MidiTargetKind::StepperFrame:
    case MidiTargetKind::PlayerGeneral:
    case MidiTargetKind::PlayerGeneralCancel:
    case MidiTargetKind::PlayerDivisional:
    case MidiTargetKind::PlayerDivisionalCancel:
    case MidiTargetKind::Setter:
      return true;
    default:
      return showsFrame(kind);
  }
}

bool MasterpieceProcessor::saveTake(const juce::File& file) {
  editRecorder([this](MidiRecorder& r) { r.setOrganName(model_.organName); });
  const auto events = takeSoFar();
  if (!MidiRecorder::writeTake(file, events, [this](int id) { return midiMap_.devices().nameFor(id); },
                               model_.organName))
    return false;
  editRecorder([&events](MidiRecorder& r) { r.saved(events.size()); });
  return true;
}

bool MasterpieceProcessor::loadTake(const juce::File& file) {
  // Read beside the take that is there, which goes only once the file turns
  // out to hold one.
  MidiRecorder read;
  if (!read.loadFromFile(file, [this](const std::string& name) { return midiMap_.devices().idFor(name); }))
    return false;
  // Registration recorded on another organ names its switches: played here
  // it would draw whatever these numbers mean on this one. The notes stay.
  if (read.hasRegistration() && read.organName() != model_.organName) {
    read.dropRegistration();
    if (read.empty()) return false;
  }
  editRecorder([&read](MidiRecorder& r) { r.takeOver(read); });
  return true;
}

void MasterpieceProcessor::setArchiveSettings(const ArchiveSettings& s, bool save) {
  archiveSilence_ = juce::jlimit(10, 600, s.silenceSeconds);
  archiveMegabytes_ = juce::jmax(1, s.maxMegabytes);
  archiveDays_ = juce::jmax(1, s.maxDays);
  archiveOn_.store(s.on, std::memory_order_release);
  if (!s.on) serviceArchive(true);  // switched off: the take in progress is kept
  if (save) writeGlobalFile();
}

juce::File MasterpieceProcessor::archiveFolder() const {
  return archiveFolder_ != juce::File() ? archiveFolder_ : recordingsFolder().getChildFile("Archive");
}

juce::File MasterpieceProcessor::serviceArchive(bool now) {
  std::vector<MidiRecorder::TakeEvent> take;
  double startedAgo = 0.0;
  if (!archive_.takeEnded(static_cast<double>(archiveSilence_), now, take, startedAgo)) return {};
  const juce::File folder = archiveFolder();
  const juce::Time started = juce::Time::getCurrentTime() - juce::RelativeTime::seconds(startedAgo);
  const juce::File file = MidiArchive::save(folder, take, juce::String::fromUTF8(model_.organName.c_str()), started,
                                            [this](int id) { return midiMap_.devices().nameFor(id); });
  if (file == juce::File()) {
    juce::Logger::writeToLog("archive: the take could not be written in " + folder.getFullPathName());
    return {};
  }
  const int gone = MidiArchive::prune(folder, static_cast<int64_t>(archiveMegabytes_) * 1024 * 1024, archiveDays_,
                                      juce::Time::getCurrentTime());
  juce::Logger::writeToLog("archive: " + juce::String(static_cast<int>(take.size())) + " events saved as " +
                           file.getFullPathName() +
                           (gone > 0 ? "; " + juce::String(gone) + " older file(s) deleted" : juce::String()));
  return file;
}

juce::File MasterpieceProcessor::recordingsFolder() {
  return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
      .getChildFile("Masterpiece")
      .getChildFile("Recordings");
}

juce::File MasterpieceProcessor::pressRecorderButton(bool record, const juce::File& folder) {
  if (!record) {
    editRecorder([](MidiRecorder& r) {
      if (r.isPlaying()) r.stopPlayback();
      else if (!r.isRecording() && !r.empty()) r.startPlayback();
    });
    return {};
  }
  if (recorder_.isRecording()) {
    editRecorder([](MidiRecorder& r) { r.stopRecording(); });
    return {};
  }
  editRecorder([](MidiRecorder& r) { r.stopPlayback(); });
  juce::File saved;
  if (recorder_.hasUnsavedTake()) {
    // Named after the organ and the time, with what a file name cannot hold
    // taken out of the organ's name.
    const juce::String organ = juce::File::createLegalFileName(
        model_.organName.empty() ? juce::String("Masterpiece") : juce::String::fromUTF8(model_.organName.c_str()));
    folder.createDirectory();
    saved = folder.getChildFile(organ + " " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S") + ".mid")
                .getNonexistentSibling();
    if (!saveTake(saved)) {
      // Kept in memory and not replaced: a take is never thrown away.
      juce::Logger::writeToLog("recorder: the take could not be saved in " + folder.getFullPathName() +
                               "; it is kept and no new one begins");
      return {};
    }
    lastButtonSave_ = saved;
    juce::Logger::writeToLog("recorder: the take was saved as " + saved.getFullPathName());
  }
  editRecorder([](MidiRecorder& r) { r.startRecording(); });
  return saved;
}

juce::File MasterpieceProcessor::startAudioRecording() {
  if (audioRecorder_.isRecording()) return audioRecorder_.file();
  const juce::String organ = juce::File::createLegalFileName(
      model_.organName.empty() ? juce::String("Masterpiece") : juce::String::fromUTF8(model_.organName.c_str()));
  const juce::File folder = audioRecordingFolder();
  folder.createDirectory();
  const juce::File file =
      folder.getChildFile(organ + " " + juce::Time::getCurrentTime().formatted("%Y-%m-%d %H-%M-%S") + ".wav")
          .getNonexistentSibling();
  // The device's rate, not the organ's: this is what is leaving.
  if (!audioRecorder_.start(file, getSampleRate(), getTotalNumOutputChannels())) {
    juce::Logger::writeToLog("recorder: could not write an audio recording in " + folder.getFullPathName());
    return {};
  }
  juce::Logger::writeToLog("recorder: recording audio to " + file.getFullPathName());
  return file;
}

// A console's lamps after a load: the lamps of the organ before stayed as
// they were, and a stop the new organ starts with drawn was never lit, since
// a lamp was sent only when its switch moved (#565). Every lamp is sent once,
// as the new organ stands: the explicit sends start over, and with stop
// changes sent on the output, each stop learned on a note or a controller.
void MasterpieceProcessor::advanceLayerLevels(int numFrames) {
  if (layerLevelControls_.empty()) {
    voices_.setLayerLevels(nullptr, 0);
    return;
  }
  // As fast as the live levels follow their faders: a slider swept end to
  // end, or a tremulant's crossfade, settles in a tenth of a second in small
  // steps a block.
  constexpr double kSmoothSeconds = 0.03;
  const float step = layerLevelsSettled_ && sampleRate_ > 0.0
                         ? 1.0f - static_cast<float>(std::exp(-numFrames / (kSmoothSeconds * sampleRate_)))
                         : 1.0f;
  for (size_t i = 0; i < layerLevelControls_.size(); ++i) {
    const auto target = static_cast<float>(net().normalised(layerLevelControls_[i]));
    float g = layerLevelGains_[i] + (target - layerLevelGains_[i]) * step;
    if (std::fabs(target - g) < 1.0e-4f) g = target;
    layerLevelGains_[i] = g;
  }
  layerLevelsSettled_ = true;
  voices_.setLayerLevels(layerLevelGains_.data(), static_cast<int>(layerLevelGains_.size()));
}

void MasterpieceProcessor::advancePitchControls() {
  // simpleWavOnly plays every pipe at its plain pitch, detune included.
  if (pitchControlIds_.empty() || graph_.engineSwitch.simpleWavOnly) {
    voices_.setPitchControls(nullptr, 0);
    return;
  }
  for (size_t i = 0; i < pitchControlIds_.size(); ++i)
    pitchControlValues_[i] = net().value(pitchControlIds_[i]);
  voices_.setPitchControls(pitchControlValues_.data(), static_cast<int>(pitchControlValues_.size()));
}

void MasterpieceProcessor::advanceHarmonicControls() {
  if (harmonicControlIds_.empty() || graph_.engineSwitch.simpleWavOnly) {
    voices_.setHarmonicControls(nullptr, 0);
    return;
  }
  for (size_t i = 0; i < harmonicControlIds_.size(); ++i)
    harmonicControlValues_[i] = net().value(harmonicControlIds_[i]);
  voices_.setHarmonicControls(harmonicControlValues_.data(), static_cast<int>(harmonicControlValues_.size()));
}

void MasterpieceProcessor::followHarmonicControl(const PipeLayer& layer, VoiceStart& vs) const {
  if (layer.harmonicControlId == 0 || graph_.engineSwitch.simpleWavOnly) return;
  const auto it = harmonicControlIndex_.find(layer.harmonicControlId);
  const auto cc = model_.continuousControls.find(layer.harmonicControlId);
  if (it == harmonicControlIndex_.end() || cc == model_.continuousControls.end()) return;
  // The knob's own starting value is the layer as recorded: the level moves
  // by the steps away from it.
  vs.harmonicIndex = it->second;
  vs.harmonicFrom = net().value(layer.harmonicControlId);
  vs.harmonicCentre = cc->second.defaultValue;
}

void MasterpieceProcessor::followPitchControl(const Pipe& pipe, const PipeLayer& layer,
                                              VoiceStart& vs) const {
  if (layer.pitchControlId == 0 || graph_.engineSwitch.simpleWavOnly) return;
  const auto it = pitchControlIndex_.find(layer.pitchControlId);
  if (it == pitchControlIndex_.end()) return;
  // The pitch the pipe starts at, its control included, and the pitch it
  // would have with the control at the centre: detunedTargetHz() moves the
  // second by the sensitivity for each step, never below half of it.
  const bool originalPitch =
      graph_.engineSwitch.playAtOriginalOrganPitch && pipe.originalOrganPitchHz > 0.0;
  const double startHz = pipeTargetHzFor(pipe, layer, originalPitch);
  if (startHz <= 0.0) return;
  const int from = detuneControlValue(layer);
  const double centreHz = startHz - (from - detuneCentre(layer)) * layer.pitchSensitivityHzPerUnit;
  vs.pitchIndex = it->second;
  vs.pitchFrom = from;
  vs.pitchPerUnit = layer.pitchSensitivityHzPerUnit / startHz;
  vs.pitchFloor = centreHz > 0.0 ? 0.5 * centreHz / startHz : 0.5;
}

float MasterpieceProcessor::voicingGainOf(Id rankId, Id pipeId) const {
  if (!graph_.engineSwitch.enableVoicing || voicing_.live().empty()) return 1.0f;
  const float db = voicing_.live().effective(rankId, pipeId).gainDb;
  return db == 0.0f ? 1.0f : juce::Decibels::decibelsToGain(db, -100.0f);
}

void MasterpieceProcessor::retargetVoicing(int numFrames) {
  if (!voicingChanged_.exchange(false, std::memory_order_acq_rel)) return;
  // The same pace as the levels: a slider dragged, or a step of half a
  // decibel, is a short fade on the pipe sounding.
  constexpr double kSmoothSeconds = 0.03;
  const float step = sampleRate_ > 0.0
                         ? 1.0f - static_cast<float>(std::exp(-numFrames / (kSmoothSeconds * sampleRate_)))
                         : 1.0f;
  voices_.retargetVoicing(step, [this](Id pipeId) {
    const auto r = rankOfPipe_.find(pipeId);
    return r == rankOfPipe_.end() ? 1.0f : voicingGainOf(r->second, pipeId);
  });
}

void MasterpieceProcessor::sendLampsAfterLoad() {
  // The explicit sends start over: the system exclusive ones went at the top
  // of this block, and the others go in emitSends() after the lamps. The
  // combination buttons' lamps start over too, in emitPistonLamps().
  pistonLamps_.clear();
  split_.resendLamps();
  if (!midiFeedback_ || (midiOut_ == nullptr && !outgoingProbe)) return;
  for (const auto& b : midiMap_.bindings()) {
    if (b.targetKind != MidiTargetKind::Switch || midiMap_.hasSends(MidiTargetKind::Switch, b.targetId)) continue;
    echoLamp(b.source, net().engaged(b.targetId));
  }
}

void MasterpieceProcessor::echoLamp(const MidiSource& button, bool lit) {
  addEcho(echoBuffer(button.deviceId), button, lit);
  const auto at = std::find(litButtons_.begin(), litButtons_.end(), button);
  if (lit && at == litButtons_.end()) litButtons_.push_back(button);
  if (!lit && at != litButtons_.end()) litButtons_.erase(at);
}

void MasterpieceProcessor::rememberLamp(const MidiSend& s, bool lit) {
  if (!MidiMap::sendsOnOff(s.targetKind) || s.display != MidiDisplay::None) return;
  const auto at = std::find(litSends_.begin(), litSends_.end(), s);
  if (lit && at == litSends_.end()) litSends_.push_back(s);
  if (!lit && at != litSends_.end()) litSends_.erase(at);
}

bool MasterpieceProcessor::echoedLit(const MidiBinding& b) const {
  return midiFeedback_ && !midiMap_.hasSends(b.targetKind, b.targetId) &&
         (b.targetKind == MidiTargetKind::Switch ? net().engaged(b.targetId) : pistonLamp(b.targetKind, b.targetId) > 0);
}

// After a change of the map, the next organ's among them: the lamps of the
// rows that went.
void MasterpieceProcessor::darkenGoneLamps() {
  if (lampMap_ == midiMap_.changes()) return;
  lampMap_ = midiMap_.changes();
  const auto& sends = midiMap_.sends();
  const auto& rows = midiMap_.bindings();
  if (sentValues_.size() != sends.size()) sentValues_.assign(sends.size(), -1);
  // Room for every lamp there is, so that none asks for memory as it lights.
  litSends_.reserve(litSends_.size() + sends.size());
  litButtons_.reserve(litButtons_.size() + rows.size());
  const auto asSend = [](const MidiSource& button) {
    MidiSend s;
    s.kind = button.kind;
    s.channel = std::max(1, button.channel);
    s.number = button.number;
    return s;
  };
  const auto sameLamp = [](const MidiSend& a, const MidiSend& b) {
    return a.kind == b.kind && a.display == b.display &&
           (a.kind == MidiSourceKind::SysEx
                ? a.sysExOff == b.sysExOff
                : a.channel == b.channel && a.number == b.number && a.parameter == b.parameter);
  };
  std::vector<MidiSource> lightAgain;
  const auto light = [&lightAgain](const MidiSource& button) {
    if (std::find(lightAgain.begin(), lightAgain.end(), button) == lightAgain.end()) lightAgain.push_back(button);
  };
  // Whatever shows on that lamp now is sent again, after the dark ones. True
  // when it says all there is to say: dark first would flicker, and a tab
  // that moves with its lamp would push in the stop it stands for now.
  const auto takenOver = [&](const MidiSend& lamp, const juce::MidiBuffer* on) {
    bool taken = false;
    const auto reaches = [&](const juce::MidiBuffer* to) { return to == on || to == &outgoing_; };
    for (size_t i = 0; i < sends.size(); ++i) {
      if (!sameLamp(sends[i], lamp)) continue;
      const int state = lampOf(sends[i].targetKind, sends[i].targetId);
      if (state < 0) continue;
      sentValues_[i] = -1;
      if (reaches(sendBuffer(sends[i].device)) && !MidiMap::sendBytes(sends[i], state).empty()) taken = true;
    }
    for (const auto& b : rows)
      if (sameLamp(asSend(b.source), lamp) && echoedLit(b)) {
        light(b.source);
        if (reaches(&echoBuffer(b.source.deviceId))) taken = true;
      }
    return taken;
  };
  bool darkened = false;
  for (size_t n = 0; n < litSends_.size();) {
    if (std::find(sends.begin(), sends.end(), litSends_[n]) != sends.end()) {
      ++n;
      continue;
    }
    const MidiSend gone = std::move(litSends_[n]);
    litSends_.erase(litSends_.begin() + static_cast<std::ptrdiff_t>(n));
    const auto dark = MidiMap::sendBytes(gone, 0);
    if (auto* into = sendBuffer(gone.device); into != nullptr && !dark.empty() && !takenOver(gone, into)) {
      addMessages(*into, dark);
      darkened = true;
    }
    // With no send of its own left, its target shows where it is learned.
    for (const auto& b : rows)
      if (b.targetKind == gone.targetKind && b.targetId == gone.targetId && echoedLit(b)) light(b.source);
  }
  for (size_t n = 0; n < litButtons_.size();) {
    const MidiSource gone = litButtons_[n];
    if (std::any_of(rows.begin(), rows.end(), [&](const auto& b) { return b.source == gone && echoedLit(b); })) {
      ++n;
      continue;
    }
    litButtons_.erase(litButtons_.begin() + static_cast<std::ptrdiff_t>(n));
    auto& into = echoBuffer(gone.deviceId);
    if (takenOver(asSend(gone), &into)) continue;
    addEcho(into, gone, false);
    darkened = true;
  }
  // Out before the lit ones, whichever port each goes to.
  if (darkened) sendGathered();
  for (const auto& button : lightAgain) echoLamp(button, true);
}

void MasterpieceProcessor::putOutLamps() {
  const AudioLock audio(*this);
  for (const auto& s : litSends_)
    if (auto* into = sendBuffer(s.device)) addMessages(*into, MidiMap::sendBytes(s, 0));
  for (const auto& b : litButtons_) addEcho(echoBuffer(b.deviceId), b, false);
  litSends_.clear();
  litButtons_.clear();
  split_.putOutLamps(outgoing_);
  if (lampSent_ == 1) addReadyLamp(outgoing_, false);
  lampSent_ = -1;
  sendGathered();
}

void MasterpieceProcessor::setMidiFeedbackEnabled(bool on) {
  if (midiFeedback_ == on) return;
  {
    const AudioLock audio(*this);
    midiFeedback_ = on;
    // On, every lamp is sent as it stands. Off, nothing is sent any more: the
    // lamps stay as they are.
    litButtons_.clear();
    if (on) lampsAfterLoad_.store(true, std::memory_order_release);
  }
  writeGlobalFile();
}

void MasterpieceProcessor::addEcho(juce::MidiBuffer& echo, const MidiSource& source, bool lit) const {
  const int ch = source.channel > 0 ? source.channel : 1;
  const int on = midiFeedbackOn_.load(std::memory_order_relaxed);
  const int off = midiFeedbackOff_.load(std::memory_order_relaxed);
  if (source.kind == MidiSourceKind::Note) {
    if (lit) echo.addEvent(juce::MidiMessage::noteOn(ch, source.number, static_cast<juce::uint8>(on)), 0);
    else if (off < 0) echo.addEvent(juce::MidiMessage::noteOff(ch, source.number), 0);
    else echo.addEvent(juce::MidiMessage::noteOn(ch, source.number, static_cast<juce::uint8>(off)), 0);
  } else if (source.kind == MidiSourceKind::ControlChange) {
    echo.addEvent(juce::MidiMessage::controllerEvent(ch, source.number, lit ? on : std::max(0, off)), 0);
  }
}

void MasterpieceProcessor::setMidiFeedbackValues(int lit, int dark) {
  lit = juce::jlimit(1, 127, lit);
  dark = juce::jlimit(-1, 127, dark);
  if (lit == midiFeedbackOn_.load() && dark == midiFeedbackOff_.load()) return;
  midiFeedbackOn_.store(lit);
  midiFeedbackOff_.store(dark);
  lampsAfterLoad_.store(true, std::memory_order_release);  // every lamp again, with the new values
  writeGlobalFile();
}

void MasterpieceProcessor::holdEchoOf(const MidiSource& source) {
  const auto& sends = midiMap_.sends();
  if (sentValues_.size() != sends.size()) return;
  for (size_t i = 0; i < sends.size(); ++i) {
    const MidiSend& s = sends[i];
    if (s.targetKind == MidiTargetKind::Switch && s.kind == source.kind && s.number == source.number &&
        s.channel == source.channel) {
      sentValues_[i] = net().engaged(s.targetId) ? 1 : 0;
      rememberLamp(s, sentValues_[i] != 0);
    }
  }
}

void MasterpieceProcessor::emitSends(bool sysExOnly) {
  const auto& sends = midiMap_.sends();
  if ((midiOut_ == nullptr && !outgoingProbe && !virtualDisplays()) || sends.empty()) return;
  // Sized to the list; a list that changed shape starts over, which sends
  // every lamp's current state -- what a console needs when it is set up.
  if (sentValues_.size() != sends.size()) sentValues_.assign(sends.size(), -1);
  for (size_t i = 0; i < sends.size(); ++i) {
    const MidiSend& s = sends[i];
    if (sysExOnly && s.kind != MidiSourceKind::SysEx) continue;
    int now;
    const bool frameDisplay = s.display != MidiDisplay::None && showsFrame(s.targetKind);
    if (frameDisplay)
      now = 0;
    else if (s.targetKind == MidiTargetKind::ContinuousControl)
      now = net().value(s.targetId);
    else if (s.targetKind == MidiTargetKind::MasterVolume)
      now = masterVolumeForMidi();
    else if (const int lamp = lampOf(s.targetKind, s.targetId); lamp >= 0)
      now = lamp;
    // A button with nothing to show, brought over from GrandOrgue's panel
    // (#1012): its lamp sent dark, once, as GrandOrgue sends it.
    else if (s.targetKind != MidiTargetKind::ConsoleDisplay && MidiMap::isConsoleTarget(s.targetKind))
      now = 0;
    else if (s.targetKind != MidiTargetKind::ConsoleDisplay)
      continue;
    // A display showing the object's name is written once, as the console
    // starts over; one showing the program's state, whenever its text changes.
    std::string text;
    if (s.targetKind == MidiTargetKind::ConsoleDisplay || frameDisplay) {
      text = consoleText(frameDisplay ? kTextFrame : static_cast<int>(s.targetId));
      // A two-line display (32 characters, 16 to a line) shows the level on
      // one line and the general on the other.
      const bool showsPlace = frameDisplay || static_cast<int>(s.targetId) == kTextFrame;
      if (showsPlace && s.display == MidiDisplay::Lcd && !s.placed())
        if (const auto [level, general] = combinationParts(); !level.empty())
          text = (LcdPanels::longPlace(level) + std::string(16, ' ')).substr(0, 16) + LcdPanels::longPlace(general);
      now = static_cast<int>(std::hash<std::string>{}(text) & 0x3fffffffu);
    } else if (s.display != MidiDisplay::None && !s.showsValue()) {
      now = 0;
    }
    if (now == sentValues_[i]) continue;
    const bool quiet = sentValues_[i] == kTakeStateQuietly;
    sentValues_[i] = now;
    rememberLamp(s, now != 0);
    if (quiet) continue;
    // To the output it names, or to every one (#1001).
    juce::MidiBuffer* into = sendBuffer(s.device);
    if (into == nullptr) continue;
    if (s.targetKind == MidiTargetKind::ConsoleDisplay || s.display != MidiDisplay::None) {
      if (s.targetKind != MidiTargetKind::ConsoleDisplay && !frameDisplay)
        text = MidiMap::displayText(s, displayNameOf(s.targetKind, s.targetId), now);
      // A send that writes part of a display shares its line with the
      // others that write there: its part changes, and the whole line goes.
      if (s.placed()) {
        auto& line = displayLines_[{static_cast<int>(s.display), s.number, s.device}];
        text = MidiMap::placeOnLine(s, text, line);
      }
      const auto bytes = MidiMap::displayBytes(s, text);
      logSysexOut(bytes);
      addMessages(*into, bytes);
    } else
      addMessages(*into, MidiMap::sendBytes(s, now));
  }
}

std::string MasterpieceProcessor::stopNameOn(Id switchId) const {
  if (const auto on = stopBySwitch_.find(switchId); on != stopBySwitch_.end())
    for (const Id id : on->second)
      if (const auto stop = model_.stops.find(id); stop != model_.stops.end() && !stop->second.name.empty())
        return stop->second.name;
  return {};
}

std::string MasterpieceProcessor::displayNameOf(MidiTargetKind kind, Id id) const {
  if (kind == MidiTargetKind::Switch) {
    // The stop a switch works reads better than the switch's own name.
    if (std::string stop = stopNameOn(id); !stop.empty()) return stop;
    if (const auto it = model_.switches.find(id); it != model_.switches.end()) return it->second.name;
  } else if (kind == MidiTargetKind::ContinuousControl) {
    if (const auto it = model_.continuousControls.find(id); it != model_.continuousControls.end())
      return it->second.name;
  }
  return {};
}

void MasterpieceProcessor::sendMidiNow(const std::vector<uint8_t>& bytes, const std::string& device) {
  if (!device.empty()) {
    const AudioLock audio(*this);
    if (auto* into = sendBuffer(device)) {
      addMessages(*into, bytes);
      sendPortBuffers();
    }
    return;
  }
  for (size_t at = 0; at < bytes.size();) {
    const size_t n = midiMessageLength(bytes, at);
    if (n == 0) break;
    sendSysexOut(std::vector<uint8_t>(bytes.begin() + static_cast<long>(at),
                                      bytes.begin() + static_cast<long>(at + n)));
    at += n;
  }
}

void MasterpieceProcessor::stepMasterVolume(int direction) {
  const auto* g = apvts_.getRawParameterValue("masterGain");
  auto* p = apvts_.getParameter("masterGain");
  if (g == nullptr || p == nullptr) return;
  const float low = volumeLowDb_.load(std::memory_order_relaxed), high = volumeHighDb_.load(std::memory_order_relaxed);
  const float now = juce::jmax(-40.0f, juce::Decibels::gainToDecibels(g->load(std::memory_order_relaxed), -100.0f));
  // A fader the player left past a limit is not pulled back by a press
  // towards it.
  if (direction > 0 ? now >= high : now <= low) return;
  const float step = volumeStepDb_.load(std::memory_order_relaxed);
  const float to = direction > 0 ? juce::jmin(high, now + step) : juce::jmax(low, now - step);
  p->setValueNotifyingHost(p->convertTo0to1(juce::Decibels::decibelsToGain(to, -100.0f)));
  markMasterGainDirty();
}

void MasterpieceProcessor::setVolumeButtons(float stepDb, float lowDb, float highDb) {
  volumeStepDb_.store(juce::jlimit(0.1f, 12.0f, stepDb), std::memory_order_relaxed);
  volumeLowDb_.store(juce::jlimit(-40.0f, 24.0f, lowDb), std::memory_order_relaxed);
  volumeHighDb_.store(juce::jlimit(-40.0f, 24.0f, highDb), std::memory_order_relaxed);
  writeGlobalFile();
}

void MasterpieceProcessor::setStopGlow(bool on) {
  if (stopGlow_ == on) return;
  stopGlow_ = on;
  writeGlobalFile();
}

void MasterpieceProcessor::setMasterVolumeFromMidi(int value) {
  const int v = juce::jlimit(0, 127, value);
  const float gain = v == 0 ? 0.0f : juce::Decibels::decibelsToGain(-40.0f * (1.0f - static_cast<float>(v) / 127.0f));
  if (auto* p = apvts_.getParameter("masterGain")) {
    p->setValueNotifyingHost(p->convertTo0to1(gain));
    markMasterGainDirty();
  }
}

int MasterpieceProcessor::masterVolumeForMidi() const {
  const auto* p = apvts_.getRawParameterValue("masterGain");
  const float gain = p != nullptr ? p->load(std::memory_order_relaxed) : 1.0f;
  if (gain <= 0.0f) return 0;
  const float db = juce::Decibels::gainToDecibels(gain, -1000.0f);
  return juce::jlimit(0, 127, juce::roundToInt(127.0f * (1.0f + db / 40.0f)));
}

std::pair<std::string, std::string> MasterpieceProcessor::combinationParts() const {
  if (!simpleMode() && !stepperLevels()) return {};
  const int frame = player_.frame();
  if (frame < 1) return {};
  const int perLevel = std::max(1, levelStep());
  if (!player_.frameRecalled()) return {"L" + std::to_string((frame - 1) / perLevel + 1), "-"};
  return {"L" + std::to_string((frame - 1) / perLevel + 1), "G" + std::to_string((frame - 1) % perLevel + 1)};
}

std::string MasterpieceProcessor::combinationText() const {
  const int frame = player_.frame();
  // Short, to read from the bench: "L3 G2".
  if (const auto [level, general] = combinationParts(); !level.empty()) return level + " " + general;
  if (frame < 1) return "-";
  char b[16];
  std::snprintf(b, sizeof b, "Frame %03d", PlayerCombinations::shownNumber(frame));
  return b;
}

std::string MasterpieceProcessor::consoleText(int which) const {
  switch (which) {
    case kTextOrganName: return model_.organName;
    case kTextTemperament: {
      const std::string t = temperamentName();
      return t.empty() ? std::string("Organ's own") : t;
    }
    case kTextPitch: return juce::String(masterPitchHz(), 1).toStdString() + " Hz";
    case kTextTranspose: {
      const int t = transpose();
      return t > 0 ? "+" + std::to_string(t) : std::to_string(t);
    }
    case kTextFrame: {
      // Levels of generals show the level and the general (#1246), as the
      // main window does; the sequencer its frame.
      if ((simpleMode() || stepperLevels()) && player_.frame() >= 1) return combinationText();
      // Numbered as the window numbers it, from 000, and none before it.
      if (player_.frame() < 1) return "---";
      char b[8];
      std::snprintf(b, sizeof b, "%03d", PlayerCombinations::shownNumber(player_.frame()));
      return b;
    }
    case kTextMetronomeTempo: return std::to_string(juce::roundToInt(metronome_.tempo()));
    case kTextMetronomeBeats: return std::to_string(metronome_.beatsPerBar());
    default: return {};
  }
}

int MasterpieceProcessor::pistonLamp(MidiTargetKind kind, Id id) const {
  switch (kind) {
    case MidiTargetKind::PlayerGeneral: return player_.litGeneral() == static_cast<int>(id) ? 1 : 0;
    case MidiTargetKind::PlayerReversible: return reversibleLit(static_cast<int>(id)) ? 1 : 0;
    case MidiTargetKind::PlayerScoped: return scopedLit(static_cast<int>(id)) ? 1 : 0;
    case MidiTargetKind::ScopeShow: return showScope_ ? 1 : 0;
    case MidiTargetKind::ScopeSet: return scopeArmed_ ? 1 : 0;
    case MidiTargetKind::PlayerDivisional:
      return player_.litDivisional(playerDivisionalDivision(id)) == playerDivisionalPiston(id) ? 1 : 0;
    case MidiTargetKind::Setter: return captureMode() ? 1 : 0;
    case MidiTargetKind::PlayerGeneralCancel: return cancelLampSamples_.load(std::memory_order_relaxed) > 0 ? 1 : 0;
    case MidiTargetKind::PedalCombinationsCoupled: return pedalCoupled_.load() ? 1 : 0;
    case MidiTargetKind::MetronomeOn: return metronome_.enabled() ? 1 : 0;
    // The digit that ends the number of the frame shown (#1172); none before
    // the sequencer has been at a frame.
    case MidiTargetKind::StepperDigit: {
      return player_.frameRecalled() && PlayerCombinations::shownNumber(player_.frame()) % levelStep() == static_cast<int>(id) ? 1 : 0;
    }
    case MidiTargetKind::StepperHundred:
      return player_.frameRecalled() && PlayerCombinations::shownNumber(player_.frame()) % 100 == static_cast<int>(id) ? 1 : 0;
    case MidiTargetKind::StepperFrame: return player_.frameRecalled() && player_.frame() == static_cast<int>(id) ? 1 : 0;
    default: return -1;
  }
}

int MasterpieceProcessor::lampOf(MidiTargetKind kind, Id id) const {
  switch (kind) {
    case MidiTargetKind::Switch: return net().engaged(id) ? 1 : 0;
    // The recorder's lamps: lit while it records, and while it plays.
    case MidiTargetKind::RecorderRecord: return recorder_.isRecording() ? 1 : 0;
    case MidiTargetKind::RecorderPlay: return recorder_.isPlaying() ? 1 : 0;
    default: return pistonLamp(kind, id);
  }
}

void MasterpieceProcessor::emitPistonLamps() {
  if (!midiFeedback_ || (midiOut_ == nullptr && !outgoingProbe)) return;
  const auto& bindings = midiMap_.bindings();
  if (pistonLamps_.size() != bindings.size()) pistonLamps_.assign(bindings.size(), -1);
  for (size_t i = 0; i < bindings.size(); ++i) {
    const auto& b = bindings[i];
    const int lit = pistonLamp(b.targetKind, b.targetId);
    if (lit < 0 || lit == pistonLamps_[i]) continue;
    pistonLamps_[i] = lit;
    // A button with sends of its own is lit by those, in emitSends().
    if (midiMap_.hasSends(b.targetKind, b.targetId)) continue;
    echoLamp(b.source, lit != 0);
  }
}

std::vector<MidiBinding> MasterpieceProcessor::setObjectBindings(MidiTargetKind kind, Id id,
                                                                 const std::vector<MidiBinding>& rows) {
  std::vector<MidiBinding> displaced;
  bool had = false;
  {
    const AudioLock lock(*this);
    const std::vector<MidiBinding> before = midiMap_.bindings();
    had = !midiMap_.bindingsFor(kind, id).empty();
    if (kind == MidiTargetKind::ContinuousControl) {
      const bool same = !rows.empty() && std::all_of(rows.begin(), rows.end(), [&](MidiBinding b) {
        b.targetKind = kind;
        b.targetId = id;
        return isPedalFromConsole(b);
      });
      if (!same) takePedalForOrgan(id);
    }
    midiMap_.setBindingsFor(kind, id, rows);
    pistonLamps_.clear();
    const auto& after = midiMap_.bindings();
    for (const auto& b : before) {
      if (b.targetKind == kind && b.targetId == id) continue;
      const bool kept = std::any_of(after.begin(), after.end(), [&](const MidiBinding& a) {
        return a.source == b.source && a.targetKind == b.targetKind && a.targetId == b.targetId;
      });
      if (!kept) displaced.push_back(b);
    }
  }
  if (kind == MidiTargetKind::ContinuousControl) {
    settleConsolePedals();
    // A box cleared here has no pedal, on this organ alone: the console's came
    // back by order at the next load, or once another box let go of it (#1887).
    const auto shoes = expressionShoes(model_);
    const bool pedal = std::find(shoes.begin(), shoes.end(), id) != shoes.end() || id == crescendoPedalControl();
    if (rows.empty() && pedal && (had || consolePedalOn(id) != 0)) {
      setConsolePedalChoice(id, 0);
      return displaced;
    }
  }
  saveMidiMap();
  return displaced;
}

void MasterpieceProcessor::applyGrandOrgueSettings(const GrandOrgueSettings& s, GrandOrgueSettingsReport& report) {
  // ---- registrations: the organ's pistons, and the setter's memory in the
  // player's own. A player piston holds every element: what the file does not
  // name is stored as retired.
  const auto readerFor = [this](const GrandOrgueRegistration& reg) {
    std::unordered_map<Id, bool> drawn;
    for (const auto& [sw, on] : reg.switches) drawn[sw] = on;
    return [this, drawn = std::move(drawn)](const PlayerCombinations::Element& e) {
      Id sw = e.id;
      if (e.kind == PlayerCombinations::ElementKind::Stop) {
        const auto it = model_.stops.find(e.id);
        sw = it == model_.stops.end() ? 0 : it->second.controllingSwitchId;
      }
      const auto f = drawn.find(sw);
      return f != drawn.end() && f->second;
    };
  };
  bool registrations = false;
  {
    const AudioLock audio(*this);
    for (const auto& [piston, reg] : s.organPistons) {
      const Id combo = combinations_.combinationForSwitch(piston);
      registrations |= combo != 0 && combinations_.store(combo, reg.switches);
    }
    for (const auto& [n, reg] : s.generals) registrations |= player_.storeGeneral(n, readerFor(reg));
    for (const auto& [n, reg] : s.frames) registrations |= player_.storeFrame(n, readerFor(reg));
    for (const auto& [n, reg] : s.crescendo) registrations |= player_.storeCrescendo(n, readerFor(reg));
    for (const auto& [key, reg] : s.divisionals)
      registrations |= player_.storeDivisional(key.first, key.second, readerFor(reg));
  }
  if (registrations) combinationsDirty_.store(true, std::memory_order_release);

  // ---- voicing: each rank the file holds takes its level, tuning and
  // shelves; its pan and width stay. Its pipes start again from the rank.
  if (!s.ranks.empty() || !s.pipes.empty()) {
    const AudioLock audio(*this);
    auto& live = voicing_.live();
    const auto take = [](PipeVoicing v, const GrandOrgueVoice& g) {
      v.gainDb = static_cast<float>(g.gainDb);
      v.tuningCents = static_cast<float>(g.tuningCents);
      v.brightnessDb = static_cast<float>(g.brightnessDb);
      v.bassDb = static_cast<float>(g.bassDb);
      return v;
    };
    for (const auto& [rankId, g] : s.ranks) {
      live.setRank(rankId, take(live.rank(rankId), g));
      const auto it = model_.ranks.find(rankId);
      if (it == model_.ranks.end()) continue;
      for (const auto& pipe : it->second.pipes) {
        const auto own = s.pipes.find(pipe.pipeId);
        live.setPipe(pipe.pipeId, take(live.pipe(pipe.pipeId), own != s.pipes.end() ? own->second : GrandOrgueVoice{}));
      }
    }
    for (const auto& [pipeId, g] : s.pipes)
      live.setPipe(pipeId, take(live.pipe(pipeId), g));
    applyVoicingEq();
  }

  // ---- routing: a rank's audio group to the output of the same name.
  {
    std::vector<std::pair<Id, std::variant<BusId, int>>> routes;
    std::set<std::string> missing;
    for (const auto& [rankId, group] : s.audioGroups) {
      const juce::String wanted = juce::String::fromUTF8(group.c_str()).trim();
      const MixerBus* found = nullptr;
      for (const auto& b : mixer_.buses)
        if (juce::String::fromUTF8(b.name.c_str()).trim().equalsIgnoreCase(wanted)) found = &b;
      if (found != nullptr) routes.emplace_back(rankId, found->id);
      else missing.insert(group);
    }
    if (!routes.empty()) setRankRoutes(routes);
    report.routedRanks = static_cast<int>(routes.size());
    report.groupsWithoutOutput.assign(missing.begin(), missing.end());
  }

  // ---- the organ.
  if (!s.temperament.empty())
    if (const auto t = temperamentFromGrandOrgue(s.temperament))
      report.temperamentTaken = setTemperament(*t);
  if (s.volumeChangeDb)
    if (auto* p = apvts_.getParameter("masterGain"))
      p->setValueNotifyingHost(p->convertTo0to1(juce::Decibels::decibelsToGain(static_cast<float>(*s.volumeChangeDb))));
  for (const auto& [control, value] : s.swells) setControlValue(control, value);
  for (const auto& [sw, on] : s.drawn) setSwitchEngaged(sw, on);
  if (s.metronomeBpm) metronome_.setTempo(juce::jlimit(20.0, 300.0, static_cast<double>(*s.metronomeBpm)));
  if (s.metronomeBeats) metronome_.setBeatsPerBar(juce::jlimit(0, 12, *s.metronomeBeats));
  markSettingsDirty();
}

void MasterpieceProcessor::addBindingsFrom(const MidiMap& other, const std::vector<MidiBinding>& rows) {
  if (rows.empty()) return;
  {
    const AudioLock lock(*this);
    for (const auto& b : rows) midiMap_.bindFrom(other, b);
    pistonLamps_.clear();
  }
  saveMidiMap();
}

void MasterpieceProcessor::setObjectSends(MidiTargetKind kind, Id id,
                                          const std::vector<MidiSend>& rows, bool quietNew) {
  {
    const AudioLock lock(*this);
    const std::vector<MidiSend> before = midiMap_.sends();
    const std::vector<int> sentBefore = sentValues_;
    midiMap_.setSendsFor(kind, id, rows);
    const auto& after = midiMap_.sends();
    // Each row keeps what it last sent, matched by its whole message; a row
    // with no match is new or changed.
    sentValues_.assign(after.size(), quietNew ? kTakeStateQuietly : -1);
    std::vector<bool> used(before.size(), false);
    for (size_t i = 0; i < after.size(); ++i)
      for (size_t j = 0; j < before.size(); ++j)
        if (!used[j] && before[j] == after[i]) {
          used[j] = true;
          sentValues_[i] = j < sentBefore.size() ? sentBefore[j] : -1;
          break;
        }
  }
  saveMidiMap();
}

void MasterpieceProcessor::assignDevicePad(const DeviceProfile& profile, const DevicePad& pad, Id switchId,
                                           const std::string& output, int lamp, int off) {
  editMidiMapKeepingSent([&](MidiMap& map) {
    if (switchId == 0)
      profile.clear(map, pad);
    else
      profile.assign(map, pad, switchId, output, lamp, off);
  });
}

void MasterpieceProcessor::assignDevicePad(const DeviceProfile& profile, const DevicePad& pad, PadTarget target,
                                           const std::string& output, int lamp, int off) {
  editMidiMapKeepingSent([&](MidiMap& map) { profile.assign(map, pad, target, output, lamp, off); });
}

void MasterpieceProcessor::colourDevicePad(const DeviceProfile& profile, const DevicePad& pad,
                                           const std::string& output, int lamp, int off) {
  editMidiMapKeepingSent([&](MidiMap& map) { profile.setColours(map, pad, output, lamp, off); });
}

bool MasterpieceProcessor::targetLit(PadTarget target) const {
  if (target.kind == MidiTargetKind::Switch) return shownSwitchEngaged(target.id);
  return lampOf(target.kind, target.id) > 0;
}

bool MasterpieceProcessor::lightLearnedPad(const MidiBinding& learned) {
  // A stop, or a program button that has a lamp to show (#1763).
  if (learned.source.deviceId == 0) return false;
  if (learned.targetKind != MidiTargetKind::Switch && !MidiMap::sendsOnOff(learned.targetKind)) return false;
  const std::string output = outputLabelForInput(learned.source.deviceId).toStdString();
  if (output.empty()) return false;
  const int found = DeviceProfile::forPort(deviceProfiles_, output);
  if (found < 0) return false;
  const auto& profile = deviceProfiles_[static_cast<size_t>(found)];
  const DevicePad* pad = profile.padFor(learned.source.kind, learned.source.channel, learned.source.number);
  if (pad == nullptr) return false;
  {
    const AudioLock lock(*this);
    const std::vector<MidiSend> before = midiMap_.sends();
    const std::vector<int> sentBefore = sentValues_;
    if (!profile.addLamp(midiMap_, *pad, PadTarget{learned.targetKind, learned.targetId}, output)) return false;
    // As assignDevicePad: rows kept keep what they sent; the lamp goes out
    // at the next block.
    const auto& after = midiMap_.sends();
    sentValues_.assign(after.size(), -1);
    std::vector<bool> used(before.size(), false);
    for (size_t i = 0; i < after.size(); ++i)
      for (size_t j = 0; j < before.size(); ++j)
        if (!used[j] && before[j] == after[i]) {
          used[j] = true;
          sentValues_[i] = j < sentBefore.size() ? sentBefore[j] : -1;
          break;
        }
    pistonLamps_.clear();
  }
  saveMidiMap();
  return true;
}

void MasterpieceProcessor::editMidiMapKeepingSent(const std::function<void(MidiMap&)>& edit) {
  {
    const AudioLock lock(*this);
    const std::vector<MidiSend> before = midiMap_.sends();
    const std::vector<int> sentBefore = sentValues_;
    edit(midiMap_);
    const auto& after = midiMap_.sends();
    sentValues_.assign(after.size(), -1);
    std::vector<bool> used(before.size(), false);
    for (size_t i = 0; i < after.size(); ++i)
      for (size_t j = 0; j < before.size(); ++j)
        if (!used[j] && before[j] == after[i]) {
          used[j] = true;
          sentValues_[i] = j < sentBefore.size() ? sentBefore[j] : -1;
          break;
        }
    pistonLamps_.clear();
  }
  saveMidiMap();
}

void MasterpieceProcessor::assignDeviceFader(const DeviceProfile& profile, const DeviceFader& fader, Id controlId,
                                             const std::string& output) {
  editMidiMapKeepingSent([&](MidiMap& map) { profile.assignFader(map, fader, controlId, output); });
}

int MasterpieceProcessor::autoAssignDevice(const DeviceProfile& profile, const std::string& output,
                                           DeviceColouring colouring, bool perRow, int off) {
  // The stops by division, in the organ's order; a stop's MIDI switch is the
  // one its knob is learned on.
  std::vector<Id> order;
  std::map<Id, std::vector<Id>> byDivision;
  std::map<Id, std::string> nameOf;
  std::set<Id> seen;
  for (const auto& s : stopList()) {
    if (!s.playable || s.control) continue;
    const auto it = model_.stops.find(s.stopId);
    if (it == model_.stops.end() || it->second.controllingSwitchId == 0) continue;
    const Id sw = midiSwitchFor(playerSwitchFor(it->second.controllingSwitchId));
    if (sw == 0 || !seen.insert(sw).second) continue;
    if (byDivision.count(s.divisionId) == 0) order.push_back(s.divisionId);
    byDivision[s.divisionId].push_back(sw);
    nameOf[sw] = it->second.name;
  }
  std::vector<std::vector<Id>> groups;
  for (Id d : order) {
    if (perRow || groups.empty()) groups.emplace_back();
    auto& g = groups.back();
    g.insert(g.end(), byDivision[d].begin(), byDivision[d].end());
  }
  const auto plan = profile.autoLayout(groups);
  // The colour of a name in the profile, in any case.
  auto colourNamed = [&](const std::string& name) {
    const juce::String n(name);
    for (const auto& [cn, value] : profile.colours)
      if (n.equalsIgnoreCase(juce::String(cn))) return value;
    return -1;
  };
  std::map<Id, int> lampOfSwitch;
  for (size_t g = 0; g < groups.size(); ++g)
    for (Id sw : groups[g]) {
      int lamp = -1;
      if (!profile.colours.empty()) {
        if (colouring == DeviceColouring::ByDivision)
          lamp = profile.colours[g % profile.colours.size()].second;
        else if (colouring == DeviceColouring::ByFamily) {
          const PadFamily f = padFamily(nameOf[sw]);
          lamp = colourNamed(familyColourName(f));
          if (lamp < 0) lamp = profile.colours[static_cast<size_t>(f) % profile.colours.size()].second;
        }
      }
      lampOfSwitch[sw] = lamp;
    }
  editMidiMapKeepingSent([&](MidiMap& map) {
    for (const auto& pad : profile.pads) profile.clear(map, pad);
    for (const auto& [padIndex, sw] : plan)
      profile.assign(map, profile.pads[padIndex], sw, output, lampOfSwitch[sw], off);
  });
  return static_cast<int>(plan.size());
}

bool MasterpieceProcessor::showDeviceFaders(const DeviceProfile& profile, const std::string& output) {
  if (profile.faderSetup.empty()) return false;
  sendMidiNow(profile.faderSetup, output);
  return true;
}

bool MasterpieceProcessor::releaseDevice(const DeviceProfile& profile, const std::string& output) {
  if (profile.release.empty()) return false;
  sendMidiNow(profile.release, output);
  return true;
}

std::vector<DeviceProfile> MasterpieceProcessor::standardDeviceProfiles() {
  std::vector<DeviceProfile> out;
  std::vector<std::pair<std::string, std::string>> files;
  for (int i = 0; i < MpControllers::namedResourceListSize; ++i) {
    int size = 0;
    const char* data = MpControllers::getNamedResource(MpControllers::namedResourceList[i], size);
    if (data != nullptr && size > 0)
      files.emplace_back(MpControllers::getNamedResourceOriginalFilename(MpControllers::namedResourceList[i]),
                         std::string(data, static_cast<size_t>(size)));
  }
  // In file-name order, the same on every platform.
  std::sort(files.begin(), files.end());
  for (const auto& [name, text] : files) {
    DeviceProfile p;
    if (DeviceProfile::parseXml(text, p)) out.push_back(std::move(p));
  }
  // A built-in profile only where no device file has its name.
  for (const auto& p : DeviceProfile::builtIn())
    if (std::none_of(out.begin(), out.end(), [&](const DeviceProfile& d) { return d.name == p.name; }))
      out.push_back(p);
  return out;
}

bool MasterpieceProcessor::setUpDevice(const DeviceProfile& profile, const std::string& output) {
  if (profile.init.empty()) return false;
  std::vector<uint8_t> load = loadMessage_;
  if (std::search(load.begin(), load.end(), profile.init.begin(), profile.init.end()) == load.end()) {
    load.insert(load.end(), profile.init.begin(), profile.init.end());
    setLoadMessage(juce::String(midiText(load)));
  }
  sendMidiNow(profile.init, output);
  return true;
}

void MasterpieceProcessor::setObjectShortcuts(MidiTargetKind kind, Id id,
                                              const std::vector<KeyShortcut>& rows) {
  {
    const AudioLock lock(*this);
    midiMap_.setShortcutsFor(kind, id, rows);
  }
  saveMidiMap();
}

void MasterpieceProcessor::clearObjectMapping(MidiTargetKind kind, Id id) {
  editMidiMapKeepingSent([kind, id](MidiMap& map) {
    map.setSendsFor(kind, id, {});
    map.setShortcutsFor(kind, id, {});
  });
  // A swell box cleared keeps the console's own pedal off too.
  setObjectBindings(kind, id, {});
}

bool MasterpieceProcessor::applyKeyShortcut(const std::string& key) {
  const auto hits = midiMap_.shortcutsForKey(key);
  for (const auto& k : hits) {
    if (k.targetKind == MidiTargetKind::Switch) {
      const auto sw = model_.switches.find(k.targetId);
      const bool latching = sw == model_.switches.end() || sw->second.latching;
      if (latching) {
        setSwitchEngaged(k.targetId, !switchEngaged(k.targetId));
      } else {
        // A piston: pressed and let go, as one click of it would be.
        setSwitchEngaged(k.targetId, true);
        setSwitchEngaged(k.targetId, false);
      }
    } else if (k.targetKind == MidiTargetKind::ContinuousControl) {
      setContinuousControl(k.targetId,
                           juce::jlimit(0, 127, continuousControlValue(k.targetId) + k.step));
    } else {
      // The player's own pistons: the same press their MIDI message makes.
      switch (k.targetKind) {
        case MidiTargetKind::PlayerGeneral: pressGeneral(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::PlayerGeneralCancel: pressGeneralCancel(); break;
        case MidiTargetKind::PlayerReversible: pressReversible(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::PlayerScoped: pressScoped(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::ScopeShow: setShowScope(!showScope()); break;
        case MidiTargetKind::ScopeSet: setScopeArmed(!scopeArmed()); break;
        // Named by its manual, with no organ loaded: nothing to press.
        case MidiTargetKind::PlayerDivisional:
          if (k.targetId >= 0) pressDivisional(playerDivisionalDivision(k.targetId), playerDivisionalPiston(k.targetId));
          break;
        case MidiTargetKind::PlayerDivisionalCancel:
          if (k.targetId >= 0) pressDivisionalCancel(k.targetId);
          break;
        case MidiTargetKind::Setter: setCaptureMode(!captureMode()); break;
        case MidiTargetKind::StepperNext: stepperNext(); break;
        case MidiTargetKind::StepperPrev: stepperPrev(); break;
        case MidiTargetKind::StepperFirst: stepperFirst(); break;
        case MidiTargetKind::StepperOff: stepperOff(); break;
        case MidiTargetKind::StepperLast: stepperLast(); break;
        case MidiTargetKind::StepperForward10: stepperJump(10); break;
        case MidiTargetKind::DivisionalLevelUp: stepDivisionalLevel(1); break;
        case MidiTargetKind::DivisionalLevelDown: stepDivisionalLevel(-1); break;
        case MidiTargetKind::StepperBack10: stepperJump(-10); break;
        case MidiTargetKind::StepperDigit: stepperDigit(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::StepperHundred: stepperHundred(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::StepperForward100: stepperJump(100); break;
        case MidiTargetKind::StepperBack100: stepperJump(-100); break;
        case MidiTargetKind::StepperCurrent: stepperGoto(std::max(player_.frame(), 1)); break;
        case MidiTargetKind::StepperFrame: stepperGoto(static_cast<int>(k.targetId)); break;
        case MidiTargetKind::CrescendoUp: gotoCrescendoStep(playerCrescendoStep() + 1); break;
        case MidiTargetKind::CrescendoDown: gotoCrescendoStep(playerCrescendoStep() - 1); break;
        case MidiTargetKind::TransposeUp: setTranspose(juce::jlimit(-12, 12, transpose() + 1)); break;
        case MidiTargetKind::TransposeDown: setTranspose(juce::jlimit(-12, 12, transpose() - 1)); break;
        case MidiTargetKind::TemperamentNext: stepTemperament(1); break;
        case MidiTargetKind::TemperamentPrev: stepTemperament(-1); break;
        // GrandOrgue's panel (#1012).
        case MidiTargetKind::MasterVolume: setMasterVolumeFromMidi(masterVolumeForMidi() + k.step); break;
        case MidiTargetKind::VolumeUp: stepMasterVolume(1); break;
        case MidiTargetKind::VolumeDown: stepMasterVolume(-1); break;
        case MidiTargetKind::MetronomeOn: metronome_.setEnabled(!metronome_.enabled()); break;
        case MidiTargetKind::MetronomeTempo:
          metronome_.setTempo(metronome_.tempo() + static_cast<double>(k.targetId));
          globalDirty_.store(true, std::memory_order_release);
          break;
        case MidiTargetKind::MetronomeBeats:
          metronome_.setBeatsPerBar(juce::jlimit(0, 16, metronome_.beatsPerBar() + static_cast<int>(k.targetId)));
          globalDirty_.store(true, std::memory_order_release);
          break;
        case MidiTargetKind::PitchStep:
          setMasterPitchHz(masterPitchHz() * std::pow(2.0, static_cast<double>(k.targetId) / 1200.0));
          break;
        case MidiTargetKind::Panic: releaseAllKeys(); break;
        case MidiTargetKind::PedalCombinationsCoupled:
          setPedalCombinationsCoupled(!pedalCombinationsCoupled());
          break;
        case MidiTargetKind::StripMute:
        case MidiTargetKind::StripSolo: toggleStripFromMidi(k.targetKind, k.targetId); break;
        // What the window does for a console's button, left for it the same
        // way.
        case MidiTargetKind::ConsoleNextPage:
        case MidiTargetKind::ConsolePrevPage:
        case MidiTargetKind::ConsoleNextLayout:
        case MidiTargetKind::ConsoleToggleStopList:
        case MidiTargetKind::ConsoleToggleKeyboard:
        case MidiTargetKind::ConsoleToggleCombinations:
          pendingConsoleAction_.store(static_cast<int>(k.targetKind), std::memory_order_release);
          break;
        case MidiTargetKind::VoicingEqPreset:
          pendingEqPreset_.store(static_cast<int>(k.targetId), std::memory_order_release);
          break;
        case MidiTargetKind::VoicingEqPresetNext: pendingEqPreset_.store(-1, std::memory_order_release); break;
        case MidiTargetKind::VoicingEqPresetPrev: pendingEqPreset_.store(-2, std::memory_order_release); break;
        case MidiTargetKind::Temperament:
          pendingTemperament_.store(k.targetId + 1, std::memory_order_release);
          break;
        case MidiTargetKind::VoicingLevelDown:
        case MidiTargetKind::VoicingLevelUp:
        case MidiTargetKind::VoicingTuneDown:
        case MidiTargetKind::VoicingTuneUp:
          pendingVoicingStep_.store(static_cast<int>(k.targetKind), std::memory_order_release);
          break;
        case MidiTargetKind::RecorderRecord: pendingRecorder_.store(1, std::memory_order_release); break;
        case MidiTargetKind::RecorderPlay: pendingRecorder_.store(2, std::memory_order_release); break;
        case MidiTargetKind::ScorePageForward:
        case MidiTargetKind::ScorePageBack: turnScorePage(k.targetKind == MidiTargetKind::ScorePageForward); break;
        case MidiTargetKind::ScoreCommand: queueScoreCommand(static_cast<int>(k.targetId)); break;
        // No key quits the program or turns the computer off: something lying
        // on the computer's keyboard would.
        case MidiTargetKind::QuitProgram:
        case MidiTargetKind::PowerOffComputer:
        // Worked by a pedal, a fader or the keys, or only shown.
        case MidiTargetKind::None:
        case MidiTargetKind::Switch:
        case MidiTargetKind::ContinuousControl:
        case MidiTargetKind::Keyboard:
        case MidiTargetKind::RouteKeyboard:
        case MidiTargetKind::RankLevel:
        case MidiTargetKind::DivisionLevel:
        case MidiTargetKind::PairLevel:
        case MidiTargetKind::GroupLevel:
        case MidiTargetKind::MixLevel:
        case MidiTargetKind::ReverbWet:
        case MidiTargetKind::ConsoleDisplay: break;
      }
    }
  }
  return !hits.empty();
}

void MasterpieceProcessor::copyRankVoicingTo(Id from, const std::vector<Id>& to) {
  const auto keys = [this](Id rank) {
    std::vector<std::pair<int, Id>> pipes;
    if (const auto it = model_.ranks.find(rank); it != model_.ranks.end())
      for (const auto& p : it->second.pipes) pipes.emplace_back(p.midiNote, p.pipeId);
    return pipes;
  };
  {
    const AudioLock audio(*this);
    const auto source = keys(from);
    for (const Id t : to) copyRankVoicing(voicing_.live(), from, source, t, keys(t));
  }
  applyVoicingEq();
  voicingChanged();
}


juce::StringArray MasterpieceProcessor::streamLatencyReport(int outputLatency) const {
  juce::StringArray out;
  const auto d = voices_.streamDiagnostics();
  const double now = VoiceEngine::steadyMs();
  const double minutes = std::max(1.0 / 60.0, (now - d.sinceMs) / 60000.0);
  const auto ms = [](double v) { return juce::String(v, 1) + " ms"; };
  out.add(TRANS("Disk streaming"));
  juce::String underruns = "  " + TRANS("Underruns: %1 (%2 a minute)")
                                      .replace("%1", juce::String(d.underruns))
                                      .replace("%2", juce::String(d.underruns / minutes, 2));
  if (d.lastUnderrunMs >= 0.0)
    underruns << ", " << TRANS("the last %1 s ago").replace("%1", juce::String((now - d.lastUnderrunMs) / 1000.0, 1));
  out.add(underruns);
  const double readSeconds = d.readMicros.average * static_cast<double>(d.readMicros.count) / 1e6;
  out.add("  " + TRANS("Reads: %1, %2 MB a second while reading")
                     .replace("%1", juce::String(d.reads))
                     .replace("%2", readSeconds > 0.0
                                        ? juce::String(static_cast<double>(d.samplesRead) * 4.0 / 1e6 / readSeconds, 1)
                                        : juce::String("-")));
  out.add("  " + TRANS("One read: %1 on average, %2 at the 99th percentile, %3 at worst")
                     .replace("%1", ms(d.readMicros.average / 1000.0))
                     .replace("%2", ms(d.readMicros.p99 / 1000.0))
                     .replace("%3", ms(d.readMicros.worst / 1000.0)));
  out.add("  " + TRANS("Voices streaming: %1 now, %2 at most; waiting for a read: %3 now, %4 at most")
                     .replace("%1", juce::String(d.streamingNow))
                     .replace("%2", juce::String(d.streamingPeak))
                     .replace("%3", juce::String(d.queueNow))
                     .replace("%4", juce::String(d.queuePeak)));
  if (d.underruns > 0)
    out.add("  " + TRANS("Advice: keep more of every sample in memory, or move the organ to a faster disk."));

  out.add(TRANS("Latency"));
  const double rate = sampleRate_;
  const int block = maxBlock_;
  const double blockMs = rate > 0.0 ? 1000.0 * block / rate : 0.0;
  out.add("  " + TRANS("Block: %1 samples at %2 Hz, %3")
                     .replace("%1", juce::String(block))
                     .replace("%2", juce::String(juce::roundToInt(rate)))
                     .replace("%3", ms(blockMs)));
  if (outputLatency >= 0 && rate > 0.0)
    out.add("  " + TRANS("Device output latency: %1; key to sound: about %2")
                       .replace("%1", ms(1000.0 * outputLatency / rate))
                       .replace("%2", ms(1000.0 * (block + outputLatency) / rate)));
  const auto t = blockTiming();
  const auto pct = [](double permille) { return juce::String(permille / 10.0, 1) + "%"; };
  out.add("  " + TRANS("Render time per block: %1 on average, %2 at the 99th percentile, %3 at worst")
                     .replace("%1", pct(t.average))
                     .replace("%2", pct(t.p99))
                     .replace("%3", pct(t.worst)));
  const auto late = lateBlocksTotal();
  out.add("  " + TRANS("Late blocks: %1 of %2").replace("%1", juce::String(late)).replace("%2", juce::String(t.count)));
  if (late > 0) out.add("  " + TRANS("Advice: raise the buffer size, or use fewer voices."));
  return out;
}

bool MasterpieceProcessor::writeDiagnosticsZip(const juce::File& zip, const juce::String& report,
                                               const juce::Array<juce::File>& files) {
  constexpr juce::int64 kMaxFile = 8 * 1024 * 1024;
  juce::ZipFile::Builder builder;
  builder.addEntry(new juce::MemoryInputStream(report.toRawUTF8(), report.getNumBytesAsUTF8(), true), 9,
                   "report.txt", juce::Time::getCurrentTime());
  juce::StringArray names{"report.txt"};
  for (const auto& f : files) {
    if (!f.existsAsFile() || f.getSize() > kMaxFile || names.contains(f.getFileName())) continue;
    // One that cannot be read would stop the whole zip.
    if (juce::FileInputStream(f).failedToOpen()) continue;
    names.add(f.getFileName());
    builder.addFile(f, 9, f.getFileName());
  }
  // A missing folder (no Documents folder yet) is made.
  if (!zip.getParentDirectory().createDirectory()) return false;
  zip.deleteFile();
  juce::FileOutputStream stream(zip);
  if (!stream.openedOk()) return false;
  if (!builder.writeToStream(stream, nullptr)) return false;
  stream.flush();
  return stream.getStatus().wasOk();
}

} // namespace mp
