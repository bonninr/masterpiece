// Masterpiece audio processor — JUCE AudioProcessor + APVTS.
// Standalone + VST3/AU/LV2 from ONE codebase (no Projucer, CMake only).
// ODF parse (background) -> immutable OrganModel -> AudioGraph (bus list, rank->bus, IR sends).
// User data (combinations/voicing/MIDI/favourites) as ValueTree + separate files per organ + global.
#pragma once
#include <functional>
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_utils/juce_audio_utils.h>
#include "DataFolder.h"
#include "SettingsLock.h"
#include "GainGlide.h"
#include "../mp_core/FlatIdSet.h"
#include "../mp_core/OrganModel.h"
#include "../mp_control/Control.h"
#include "../mp_control/DeviceProfile.h"
#include "../mp_control/MidiMap.h"
#include "../mp_control/MovingController.h"
#include "../mp_control/ConsolePedals.h"
#include "../mp_control/Combinations.h"
#include "../mp_control/GrandOrgueSettings.h"
#include "../mp_control/StageSwitches.h"
#include "../mp_control/PlayerCombinations.h"
#include "../mp_control/PedalCoupling.h"
#include "../mp_control/LoadingOrder.h"
#include "../mp_control/LcdPanel.h"
#include "../mp_control/WindSolver.h"
#include "../mp_control/EventNetwork.h"
#include "../mp_control/LegacyNetwork.h"
#include "../mp_control/SwitchNetwork.h"
#include "../mp_core/Temperament.h"
#include "../mp_core/Perspectives.h"
#include "../mp_core/TremulantShape.h"
#if MP_ENABLE_DSP
#include "../mp_dsp/Dsp.h"
#endif

#include "Convolver.h"
#include "RoomCorrection.h"
#include "Metronome.h"
#include "OutputCompressor.h"
#include "OutputDynamicsPresets.h"
#include "OutputLimiter.h"
#include "AutoVoiceLimit.h"
#include "BlockHints.h"
#include "ClockKeeper.h"
#include "SpectrumTap.h"
#include "LiveStats.h"
#include "AudioRecorder.h"
#include "MidiArchive.h"
#include "MidiRecorder.h"
#include "MidiWatch.h"
#include "ScorePlayer.h"
#include "SplitKeyboardHost.h"
#include "SampleLibrary.h"
#include "HalfBandUpsampler.h"
#include "MixerConfig.h"
#include "VoicingSet.h"
#include "VoicingSelection.h"
#include "RankEq.h"
#include "LiveLevels.h"
#include "VoicingEq.h"
#include "VoicingEqPresets.h"
#include "HostParameters.h"
#include "Favourites.h"
#include "../mp_core/OdfLoader.h"
#include "../mp_sampler/StreamingEngine.h" // ParallelConfig
#include "../mp_sampler/VoiceEngine.h"
#include "FixedKeyMap.h"

#include <array>
#include <atomic>
#include <bitset>
#include <deque>
#include <map>
#include <tuple>
#include <optional>
#include <mutex>
#include <set>
#include <string>
#include <utility>
#include <unordered_map>
#include <unordered_set>

namespace mp {

struct AudioGraphConfig {
  EngineSwitch engineSwitch; // runtime DSP toggle (ADR-005)
  SampleLoadMode loadMode = SampleLoadMode::Auto;
  int numBuses = 2; // simple routing default; full mixer expands (M4)
  // Voice ceiling. The perf budget is written against 500 (laptop) to 2000
  // (console); the pool is allocated once at prepareToPlay.
  int maxVoices = 1536;
  // Voice-render threading (ADR-012). renderThreads 0 = auto (cores - 1).
  ParallelConfig parallel;
};

// What the next MIDI message is taken for, in place of playing the organ or
// moving what it is mapped to. One waits at a time.
//   MapLearn       a stop, a piston or a control learns the next press
//                  (MidiMap::beginLearn); a continuous target takes only a
//                  controller
//   KeyboardLearn  a manual learns its range from two key presses
//   KeyPick        a manual piston learns which keyboard it moves, from one
//                  key on a console
//   Listen         the MIDI window takes one message for a row
//   ListenPair     the MIDI window takes a message on, then its off (#927)
enum class MidiCapture { None, MapLearn, KeyboardLearn, KeyPick, Listen, ListenPair };

// How much of the program shows (Settings > General > Display mode). Each
// shows what the one before it does, and more.
enum class DisplayMode : int { Simple, Standard, Advanced };

// What the window shows once an organ is loaded: the organ's own console, its
// stops in columns on a panel, or half of them there and half in a window on
// the next screen.
enum class OrgansOpenOn : int { Console, Panel, TwoPanels };

class MasterpieceProcessor : public juce::AudioProcessor {
public:
  // The playing state -- switches, controls, voices, pistons -- belongs to
  // the audio thread, which works on it inside processBlock. Everything that
  // changes it from elsewhere (the window, a MIDI-learn panel, a script)
  // takes the lock JUCE already holds around every audio block, so the two
  // never run at once: the window moving a shoe while a note engaged a
  // switch crashed on a 12-core Mac (#120). Re-entrant, so a method that
  // holds it may call another that takes it, and the audio thread may call
  // these from inside its own block. The window waits at most one block.
  struct AudioLock {
    explicit AudioLock(MasterpieceProcessor& p) : owner(p), lock(p.getCallbackLock()) {}
    // What was changed under the lock is handed to the window as the lock is
    // let go: see publishShown().
    ~AudioLock() { owner.publishShown(); }
    MasterpieceProcessor& owner;
    const juce::ScopedLock lock;
  };

  MasterpieceProcessor();
  ~MasterpieceProcessor() override {
    if (closeWindows && juce::MessageManager::existsAndIsCurrentThread()) closeWindows();
    // A load on another thread reads and writes this object to the end: it
    // stops before anything here goes.
    stopLoad(15000);
    // The engine's threads stop before the samples go: the samples are
    // destroyed first, and the streamer thread decoded coded blocks ahead
    // from them to the end.
    voices_.quiesce();
    serviceArchive(true);  // quitting saves the archive's take in progress
    alive_->store(false);
    savePlayedPipes(true);
    writeBlockLog();
  }

  // A device change while a load rebuilds the engine on another thread waits
  // for the load: the load then prepares once more, at the new rate and
  // block. The two rebuilds met in the same buffers and crashed.
  void prepareToPlay(double sampleRate, int samplesPerBlock) override;
  // The device is stopping, most often to change its buffer size: the engine
  // comes to rest before prepareToPlay rebuilds it. Left running, the workers,
  // the streaming thread and hundreds of sounding voices met the rebuild, and
  // on a loaded Linux machine the heap was corrupted (#267).
  void releaseResources() override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  // Any number of discrete outputs, and no input: a mixer pair with device
  // channels of its own plays on them when the output has them (#1007). The
  // limits are in OutputLimits.h.
  static constexpr int kMaxOutputChannels = mp::kMaxOutputChannels;
  static constexpr int kMaxOutputPairs = mp::kMaxOutputPairs;
  static constexpr int kMaxOutputs = mp::kMaxOutputs;
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  // In a plugin, one stereo bus per output pair (#1464): bus 1 the main
  // pair, the others off until the host turns them on. A pair whose bus is
  // off plays on the main bus. The standalone app keeps its one bus.
  static constexpr int kPluginPairBuses = 16;
  // The output channels the mixer asks for: one past the highest device
  // channel a bus names, and two at the least.
  int outputChannelsWanted() const;
  // An output's own EQ (#1188), the ten bands of the voicing EQ for the
  // speaker on it; a fader moved is heard at once. Kept with the outputs, the
  // machine's. Off or flat, the output is not filtered at all.
  // A pair that follows a profile (#1463) changes the profile with it, and
  // every other pair that follows it.
  void setBusEq(int busId, const VoicingEqSettings& eq);
  // EQ profiles for speakers (#1463): named EQs of up to 32 bands, kept with
  // the outputs in the global settings, each chosen per output pair, the same
  // on every organ. The organ EQ and its presets are apart from them.
  std::vector<std::string> eqProfileNames() const;
  bool eqProfile(const std::string& name, VoicingEqSettings& out) const;
  // Made, or replaced: every pair that follows it hears it at once. An empty
  // name is refused.
  bool saveEqProfile(const std::string& name, const VoicingEqSettings& eq);
  // Gone; the pairs that followed it keep its EQ as their own.
  void removeEqProfile(const std::string& name);
  // The pair follows the profile and takes its EQ; an empty name, none, and
  // the pair keeps the EQ it has. False for a profile there is not.
  bool setBusEqProfile(int busId, const std::string& name);
  std::string busEqProfile(int busId) const {
    const auto it = mixer_.busProfile.find(busId);
    return it == mixer_.busProfile.end() ? std::string() : it->second;
  }
  // Equalizer APO text (#1433) read into the profile `name`, made or
  // replaced; what the EQ cannot hold is named in `skipped`. False when the
  // text holds no filter.
  bool importEqProfile(const std::string& name, const std::string& text, std::vector<std::string>& skipped);
  VoicingEqSettings busEq(int busId) const {
    const auto* e = mixer_.eqFor(BusId{busId});
    return e != nullptr ? *e : VoicingEqSettings{};
  }
  // An output's high-pass, low-pass, delay and polarity (#1188): a crossover
  // in software, the bands the designer's. Kept with the outputs, the
  // machine's; all off, the output is not touched.
  void setBusFilters(int busId, const BusFilters& filters);
  BusFilters busFilters(int busId) const {
    const auto* f = mixer_.filtersFor(BusId{busId});
    return f != nullptr ? *f : BusFilters{};
  }
  // The output pairs, each change under the audio lock. The count keeps each
  // remaining pair's channels; a new pair takes the two after the highest in
  // use. A rank sent to a pair or a speaker group that is gone follows the
  // default destination; a pair that is back has its ranks again.
  void setPairCount(int pairs);
  // One pair's device channels, counted from 0, and whether it is mono.
  void setPairLayout(int busId, bool mono, std::vector<int> channels);
  void setSpeakerGroups(std::vector<BusGroup> groups);
  // The number for a new one: no group has it, and no organ's file sends a
  // rank to it. With the number of one removed it would take over the ranks
  // other organs had there (D#1909).
  int nextSpeakerGroupId() const;
  // A speaker group's name, shown in place of its number (#1363).
  void setSpeakerGroupName(int groupId, std::string name);
  // Each rank's destination: a pair, or a speaker group by its id.
  void setRankRoutes(const std::vector<std::pair<Id, std::variant<BusId, int>>>& routes);
  // These ranks lose their own routes and follow the default destination.
  void followDefault(const std::vector<Id>& ranks);
  // Where every rank with no route of its own plays, on every organ: an
  // output, or a speaker group by its id.
  void setDefaultDestination(std::variant<BusId, int> dest);
  // An output's name, and the other outputs it also plays into, by id. A
  // send into an output that already plays into this one is left out: it
  // would close a loop (#1245).
  void setOutputName(int busId, std::string name);
  void setOutputSends(int busId, std::vector<int> sends);
  // One send's level in dB, kSendFloorDb (silent) to kSendTopDb.
  static constexpr float kSendFloorDb = -60.0f, kSendTopDb = 12.0f;
  void setOutputSendLevel(int busId, int target, float db);
  // A pair's own room: an impulse response heard on that pair, with its wet
  // level, kept in the organ's settings (#1140). An empty file takes the room
  // away. Message thread; the file is read before the audio thread is held.
  void setBusReverb(int busId, const std::string& irFile, float mix, bool enabled);
  // Only the wet level, heard at once, without reading the file again.
  void setBusReverbMix(int busId, float mix);
  // An output pair's FIR room correction (#1434), by the pair's bus id (1 the
  // first pair, as Organ settings > Outputs numbers them). The file is a WAV,
  // AIFF or FLAC impulse response at any rate, resampled on load: mono for
  // both sides, or two channels, the first the pair's left and the second its
  // right. It runs after the pair's EQ, before its crossover filters and the
  // output limiter, with the file's own level and a trim on top. Kept with the
  // outputs, by path, with on/off and the trim; the room measurement (#1436)
  // writes its WAV and calls setRoomCorrection(). Message thread: the file is
  // read and the engine built before the audio thread is held.
  // False, with the reason in `why`, when the file holds no filter; the
  // setting is then left as it was.
  bool setRoomCorrection(int busId, const juce::File& ir, juce::String* why = nullptr);
  // The pair's correction taken away.
  void clearRoomCorrection(int busId);
  // The pair's correction; an empty file for none.
  RoomCorrectionSettings roomCorrection(int busId) const {
    const auto* c = mixer_.correctionFor(BusId{busId});
    return c != nullptr ? *c : RoomCorrectionSettings{};
  }
  void setRoomCorrectionOn(int busId, bool on);
  // The level trim in dB, RoomCorrectionSettings::kMinDb to kMaxDb, heard at once.
  void setRoomCorrectionLevelDb(int busId, float db);
  // The delay the corrections add to every pair, in frames at the device
  // rate: the latest filter's peak. 0 with none. Reported to a plugin's host
  // as the processor's latency, and in the note delay figures.
  int roomCorrectionLatency() const { return correctionLatency_; }
  // Whether a pair's correction is in effect: on, with a filter read.
  bool roomCorrectionHeard(int busId) const;
  // Told on the message thread's side when that number changes, so the
  // program that owns the device can open the channels.
  std::function<void()> onOutputChannelsWanted;

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return "Masterpiece"; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 5.0; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return "Default"; }
  void changeProgramName(int, const juce::String&) override {}
  // A plugin's project keeps the organ it played, and reopens it: through
  // the editor's load, with its dialog, while the plugin's window is open
  // (editorLoader), or on the message thread before the window exists.
  void getStateInformation(juce::MemoryBlock& destData) override;
  void setStateInformation(const void* data, int sizeInBytes) override;
  // Set by the plugin's editor. False when the editor is gone.
  std::function<bool(const juce::File&)> editorLoader;
  // Set by it too: the plugin's window open now, null with none; and what
  // closes the windows it opened, a settings window or a question. They can
  // outlast it, and they read this processor.
  std::function<juce::AudioProcessorEditor*()> openWindow;
  std::function<void()> closeWindows;

  // Organ loading. `loadOrgan` is synchronous: the headless renderer and the
  // tests call it directly, and the application calls it on its own loading
  // thread so the window stays responsive on a 19 GB set.
  struct LoadResult {
    bool ok = false;
    std::string error;
    OdfDiagnostics diagnostics;
    SampleLoadReport samples;
    int stopsEngaged = 0;
    // Stopped at the memory limit rather than failing on its own.
    bool outOfMemory = false;
    // Stopped at the memory limit or by Cancel, and kept: what was read
    // plays, the rest of the organ is silent. samples.loaded of
    // samples.wanted arrived.
    bool incomplete = false;
    // Stopped because the system had little memory left, before the limit.
    bool memoryLow = false;
    // At a stop for memory, the figures behind it (#1277): the limit and the
    // voices' share of it, what the samples had taken, and, when the system
    // ran low, what it had free and what is kept free for it. -1 unknown.
    int64_t limitBytes = -1, voicesBytes = -1, samplesBytes = -1, freeBytes = -1, reserveBytes = -1;
    // Stopped by the player's Cancel while the samples were being read.
    bool stoppedByPlayer = false;
    // The licence was asked about during this load (licenceAsker), so the
    // caller need not ask again whatever the answer was.
    bool licenceAsked = false;
    // The player was asked whether to load the rest of a set with some of
    // its samples encrypted (encryptedAsker); and said no.
    bool encryptedAsked = false;
    bool encryptedRefused = false;
  };
  // A question of the loading thread's: the window sets it and takes it back
  // on its own, also in the middle of a load. What now() gives is asked to
  // the end.
  template <typename F>
  class Asker {
  public:
    Asker& operator=(std::function<F> ask) {
      const std::lock_guard<std::mutex> lk(lock_);
      ask_ = std::move(ask);
      return *this;
    }
    std::function<F> now() const {
      const std::lock_guard<std::mutex> lk(lock_);
      return ask_;
    }

  private:
    mutable std::mutex lock_;
    std::function<F> ask_;
  };
  // Asked on the loading thread once the definition is read and before a
  // sample is, when the set needs a licence not yet confirmed: whether the
  // player holds it. Blocks until answered. Unset -- the renderer, the tests
  // -- the licensed samples are left out, as before (#164: asking after the
  // load and then loading again read the organ twice).
  Asker<bool(const std::string& organ, const std::string& publisher)> licenceAsker;
  // Asked on the loading thread before a sample is read, when some of the
  // samples this load would read are encrypted and the others are not
  // (#1775): whether to load the others. No ends the load as Cancel does. A
  // yes is saved with the organ, and the question comes back only when more
  // encrypted samples join the load. Unset -- the renderer, the tests --
  // the others load, as before.
  Asker<bool(const std::string& organ, int encrypted, int wanted, const std::vector<std::string>& ranks)>
      encryptedAsker;
  // Asked on the loading thread for a package a composite plays that is not
  // in the organ's folder, the folders in it or beside it (#289, #522): the
  // player may point to its archive, or the folder that holds it, and the
  // choice is kept for the organ. `start` is where a chooser opens: the folder
  // last picked for this organ, or the one that holds the organ's. Returns the
  // path, or nothing to play without it. Blocks until answered. Unset -- the
  // renderer, the tests -- nothing is asked.
  Asker<std::string(const std::string& package, const std::string& name, const std::string& start)> packageAsker;
  // `graphicsOnly` builds the whole model and console and reads not one byte
  // of audio: the artwork, the jamb, the drawn manuals and the switch network
  // all come from the ODF, and only `loadAll` touches the sample tree. It is
  // what lets a console be drawn — or screenshotted, or smoke-tested in CI —
  // in a second or two on a machine that has no sample set at all. The organ
  // is silent by construction; nothing is stubbed to make it so.
  LoadResult loadOrgan(const juce::File& odfFile,
                       int64_t maxFramesPerSample = 0,
                       bool graphicsOnly = false);
  // loadOrgan's body; loadOrgan turns anything it throws into a failed load.
  // `loading` is what a load sets while it runs and undoes at its end.
  struct Loading;
  LoadResult loadOrganUnguarded(const juce::File& odfFile, int64_t maxFramesPerSample,
                                bool graphicsOnly, Loading& loading);
  // After a load that failed or was stopped with nothing read: no organ, with
  // nothing left that points into the one before. The engine is suspended.
  void leaveNoOrgan();

  // An organ still in its RAR packages. Indexes them and unpacks the small
  // files -- definitions, artwork -- into a folder of its own, once; later
  // calls reuse it. Returns the organ definitions found there. Loading one of
  // them is an ordinary load whose samples come out of the archives.
  // --- versions of one organ -------------------------------------------
  // Producers ship one organ as several definitions: a perspective each
  // (Lemmer near, far, surround), or full and light. These are the
  // definitions beside this one -- in its package, or in its folder.
  static juce::Array<juce::File> organVersions(const juce::File& odf);
  // The installation packages a definition needs (RequiredInstallationPackage).
  static std::set<int> requiredPackagesOf(const juce::File& odf);
  // A folder Masterpiece unpacked an organ's RAR packages into (it carries
  // the archive marker): never a sample library.
  static bool isUnpackedPackage(const juce::File& dir);
  // The RAR an organ played from its packages comes from; none for an
  // installed one.
  static juce::File packagedArchiveOf(const juce::File& odf);
  // A package remembers which of its definitions was opened last, in the
  // folder Masterpiece unpacked it into -- never in an installed sample set,
  // which is not ours to write to. None: an empty File.
  static void rememberDefinition(const juce::File& odf);
  static juce::File rememberedDefinition(const juce::Array<juce::File>& definitions);

  juce::Array<juce::File> openPackagedOrgan(const juce::File& archive, juce::String& error);
  // Called on the message thread before showing the archive dialog, so a
  // Cancel click cannot be cleared later by the worker starting up, and the
  // end of the program waits for that worker (stopLoad).
  void beginPackageLoad(const juce::File& package = {}) {
    {
      const std::lock_guard<std::mutex> lk(organNameLock_);
      loadingName_ = package.getFileName().toStdString();
    }
    openingPackage_.store(true, std::memory_order_release);
    loadProgress_.cancelled.store(false, std::memory_order_release);
    loadProgress_.beginPhase(LoadProgress::Phase::OpeningArchive);
  }

  // Load only the ranks these stops need, on the NEXT load.
  //
  // Not a lighter organ, an incomplete one: every stop outside the list is
  // silent afterwards and nothing will warn you. It is here because loading is
  // what makes trying anything slow -- minutes on a large set -- and a test
  // that draws four stops should not read four hundred ranks. Empty (the
  // default) loads the whole instrument.
  void setPreloadStops(std::vector<Id> stops) { preloadStops_ = std::move(stops); }
  // Load exactly these ranks and no others. For testing one rank of a large
  // set in seconds; overrides setPreloadStops.
  void setPreloadRanks(std::vector<Id> ranks) { preloadRanks_ = std::move(ranks); }

  // Where a load has got to, and how to stop it. The progress object is read
  // by a UI timer while the loader's worker threads write it, which is why
  // everything in it is atomic.
  const LoadProgress& loadProgress() const { return loadProgress_; }
  // The editor decodes the console's artwork after the load: the loading
  // window names it while that runs.
  void beginConsoleBuild() { loadProgress_.beginPhase(LoadProgress::Phase::BuildingConsole); }
  // And Done again after it, which the load's 100% tap waits for.
  void endConsoleBuild() { loadProgress_.beginPhase(LoadProgress::Phase::Done); }
  // Where a load reads the memory free, for the tests: unset, the system's
  // own figure (SystemMemory). Set, it is asked at every sample, with no
  // reserve, and a figure below what a sample takes stops the load there.
  std::function<int64_t()> memoryProbe;
  // True while loadOrgan() runs, on whatever thread; the model is the
  // loader's then. organLoads() moves on each time one ends.
  bool organLoading() const { return organLoading_.load(std::memory_order_acquire); }
  // The same, or a package is being opened for one.
  bool loadUnderWay() const { return organLoading() || openingPackage_.load(std::memory_order_acquire); }
  // The organ a load under way reads, or the last one read.
  std::string loadingName() const {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    return loadingName_;
  }
  // The organ the host's project names and no load has brought yet: it is on
  // its way, or its disk is away.
  juce::File awaitedOrgan() const {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    return projectOdf_;
  }
  int organLoads() const { return organLoads_.load(std::memory_order_acquire); }
  // Called on the message thread just before loadOrgan() is handed to a
  // thread of its own: the load counts as running from here, so no window
  // reads the model as that thread starts, the end of the program waits for
  // it, and a Cancel in between is its own.
  void announceLoad() {
    loadProgress_.cancelled.store(false, std::memory_order_release);
    organLoading_.store(true, std::memory_order_release);
  }
  // Late blocks since the program started, without taking the worst block
  // as takeAudioLoad() does.
  int64_t lateBlocksTotal() const { return lateBlocks_.load(std::memory_order_relaxed); }
  int soundingVoices() const { return soundingVoices_.load(std::memory_order_relaxed); }
  // A key is down, or was a moment ago. Any thread. Unlike soundingVoices() it
  // leaves out what sounds by itself, such as a blower.
  bool beingPlayed() const;
  static constexpr int64_t kPlayedForMs = 2000;
  // The most voices sounding at once since the organ was loaded or the
  // counters were reset (#1370).
  int highestVoices() const { return highestVoices_.load(std::memory_order_relaxed); }
  // Live statistics (#1421), counted only while the statistics window or the
  // top bar's processor figure shows, each of which says so once: block times
  // in 5% steps of the time a block may take, the render workers' busy time,
  // the voices by phase.
  void setLiveStats(bool on);
  bool liveStats() const { return liveStats_.load(std::memory_order_relaxed); }
  struct LiveReading {
    std::array<int64_t, kLoadBuckets> blocks{};  // so far, while on
    std::vector<int64_t> workerBusyNs;            // so far, while on
    VoiceEngine::PhaseCount phases;
    double blockSeconds = 0.0;
  };
  LiveReading liveReading() const;
  // The voice limit that follows the computer (#1388, AutoVoiceLimit.h):
  // whether it is on, for every organ; the limit it holds now, 0 while the
  // player's own is in force; and the most voices rendered in time since the
  // organ was loaded.
  bool autoVoiceLimit() const { return autoVoicesOn_.load(std::memory_order_relaxed); }
  void setAutoVoiceLimit(bool on) {
    autoVoicesOn_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  int autoVoiceCap() const { return autoVoiceCap_.load(std::memory_order_relaxed); }
  int voicesHeldInTime() const { return voicesInTime_.load(std::memory_order_relaxed); }
  // The highest voice count, the late blocks, the dropped notes and the
  // automatic limit back to zero, to measure a change of settings from here
  // (#1484). The engine's own counts clear at the next block. A load does it
  // too.
  void resetCounters();
  // The engine held to `voices` as the automatic limit would hold it, until
  // the next Reset or change of the limit. For tests.
  void capVoicesForTests(int voices) {
    const AudioLock lock(*this);
    voices_.setPolyphony(voices);
  }
  bool limitsVoicesForTests() const { return autoVoices_.on(); }
  // Voices of tone pipes sounding, noises and effects left out: what a
  // coupler or a stop is heard to add. Between blocks, for tests and probes.
  int soundingTonePipes() const;
  // A stop held off because a demo ships no pipework for it. Set at load.
  bool stopLocked(Id stopId) const { return lockedStops_.count(stopId) > 0; }
  // Ask the running load to stop. Returns immediately; the load ends at the
  // next file boundary and reports itself cancelled.
  void cancelLoad() {
    loadProgress_.cancelled.store(true, std::memory_order_release);
    juce::Logger::writeToLog("load: cancel requested");
  }
  // Holds a running load at its next item, or lets it go on. iOS ends an app
  // that keeps a processor busy in the background (#650), so the program
  // holds the load there and lets it go on in front again.
  void holdLoad(bool hold) {
    samples_.holdFill(hold);
    if (loadProgress_.held.exchange(hold, std::memory_order_acq_rel) == hold) return;
    juce::Logger::writeToLog(hold ? "load: held while in the background" : "load: free to run, in front again");
  }
  // Cancels a load running on another thread, or an archive being opened
  // there, and waits for it to end, for the program quitting in the middle of
  // one. False if it still ran after `timeoutMs`.
  bool stopLoad(int timeoutMs);
  const OrganModel& organModel() const { return model_; }
  // What a display send writes for its object: the stop or control's name.
  std::string displayNameOf(MidiTargetKind kind, Id id) const;
  // The stop a switch works, by name: of several the first by number that has
  // one, on every system. Empty for none.
  std::string stopNameOn(Id switchId) const;
  const SampleLibrary& sampleLibrary() const { return samples_; }

  // The on-screen keyboard plays through the same path as a MIDI device: its
  // events are merged into the incoming buffer at the top of processBlock, so
  // there is exactly one note path rather than a second one for the mouse.
  // Device input is mirrored back into this state (display only, never
  // re-injected), so the drawn manuals and the piano strip light up for an
  // external console too.
  juce::MidiKeyboardState& keyboardState() { return keyboardState_; }
  // Whether this key of this manual is down: played on it by a keyboard bound
  // to it, by its channel, or on the screen. Any thread.
  bool keyDownOnKeyboard(Id keyboard, int note) const {
    if (note < 0 || note > 127) return false;
    const auto slot = (static_cast<size_t>(keyboard) & 63u) * 2u + static_cast<size_t>(note >> 6);
    return (keysDown_[slot].load(std::memory_order_relaxed) >> (note & 63)) & 1u;
  }
  // Whether the key went down since the last call, even if it is up again: a
  // note shorter than the console's look still lights its key. Clears the mark.
  bool keyStruckOnKeyboard(Id keyboard, int note) {
    if (note < 0 || note > 127) return false;
    const auto slot = (static_cast<size_t>(keyboard) & 63u) * 2u + static_cast<size_t>(note >> 6);
    const uint64_t bit = uint64_t{1} << (note & 63);
    if ((keysStruck_[slot].load(std::memory_order_relaxed) & bit) == 0) return false;
    return (keysStruck_[slot].fetch_and(~bit, std::memory_order_relaxed) & bit) != 0;
  }
  // Whether a key held elsewhere reaches this key through a coupler. Worked out
  // while the keys are shown, so it follows a coupler drawn under held keys, a
  // little behind them. Any thread.
  bool keyCoupledOnKeyboard(Id keyboard, int note) const {
    if (note < 0 || note > 127) return false;
    const auto slot = (static_cast<size_t>(keyboard) & 63u) * 2u + static_cast<size_t>(note >> 6);
    return (keysCoupled_[slot].load(std::memory_order_relaxed) >> (note & 63)) & 1u;
  }

  // Let go of every key on every channel, the way a console's cancel does.
  //
  // A piece can stop with notes still down -- a file that ends on a held
  // chord, or playback halted part-way -- and an organ pipe has no decay to
  // hide it: it simply keeps speaking. That is a cipher, and it sounds
  // through the silence and into whatever plays next.
  //
  // Asked for here, done on the audio thread: the MIDI path must not be fed
  // from the message thread, so this raises a flag that the next block acts
  // on.
  void releaseAllKeys() {
    releaseAll_.store(true, std::memory_order_release);
    split_.panic();
    // A score being played would put the next chord straight back down.
    scorePlayer_.stop();
  }

  // Stops in a stable order for the console: by division, then by id, so the
  // jamb does not reshuffle between loads.
  // control: a coupler or a tremulant listed with the stops. It plays, and
  // holds no samples of its own to leave out of a load.
  struct StopEntry { Id stopId = 0; Id divisionId = 0; std::string name; bool playable = false; bool control = false; };
  std::vector<StopEntry> stopList() const;
  bool stopEngaged(Id stopId) const { return engagedStops_.count(stopId) != 0; }
  // The same two answers for the window, which asks from its own thread while
  // the audio thread plays: stopEngaged() and switchEngaged() read the sets
  // the audio thread rewrites when a stop or a piston arrives over MIDI, and
  // a set read while it is rewritten is a crash waiting for its moment. These
  // read a copy made for the window each time the sets change.
  bool shownStopEngaged(Id stopId) const {
    const std::lock_guard<std::mutex> lock(shownMutex_);
    return shownStops_.count(stopId) != 0;
  }
  bool shownSwitchEngaged(Id switchId) const {
    const std::lock_guard<std::mutex> lock(shownMutex_);
    return shownSwitches_.count(switchId) != 0;
  }
  // Out, as the player's hand left it: a stop that speaks, or one whose knob is
  // out while its call keeps it silent, as a reed waits for its division's
  // Appel d'anches. The second is for the window, from its own thread.
  bool stopOut(Id stopId) const;
  bool shownStopOut(Id stopId) const;

  // Draw every stop the organ has. Blunt, but it is what a "does this make
  // sound at all" check wants, and it is how the renderer gets a full organ.
  int engageAllStops();

  juce::AudioProcessorValueTreeState& apvts() { return apvts_; }
  // The pool of parameters a plugin host automates (#1465).
  HostParameters& hostParameters() { return *hostParams_; }

  // The organ's own level for a layer, as a linear gain factor.
  //
  // This is also how a set switches between its tremulant and non-tremulant
  // recordings. Every pipe of a tremmed set carries two layers, and the organ
  // mutes one of them: Nancy silences 488 that way, Azzio 537 of 996. A set
  // that ignored this would sound both variants at once.
  //
  // Not every linkage that feeds these controls is understood yet —
  // BinaryOperationCode 7 is rejected by the loader, InvertSourceControlValue
  // is unparsed, LinkTypeCode uninterpreted — but the crossfade itself is
  // built from plain conditional linkages, which are. mp-render --levels
  // reports what each control resolves to, so the remaining gaps stay
  // measurable.
  //
  // Followed a block at a time by the pipes that sound (advanceLayerLevels):
  // a level is a control-rate thing, and a mixer slider or a blower level
  // moves the notes already sounding, as the format's own player does (#765).
  // This is the level as it stands, for the diagnostics.
  float layerLevel(const PipeLayer& layer) const {
    if (layer.ampScalingControlId == 0) return 1.0f;
    if (model_.continuousControls.count(layer.ampScalingControlId) == 0)
      return 1.0f;
    return static_cast<float>(net().normalised(layer.ampScalingControlId));
  }

  // The value a layer's attack or release rows are chosen by. A layer naming no
  // control, or one the definition does not hold, asks for the top row.
  int selectionValue(Id controlId) const {
    if (controlId == 0 || model_.continuousControls.count(controlId) == 0) return 127;
    return net().value(controlId);
  }

  // The same answers the voice engine uses, for tools that want to report on
  // them without starting a note. Shared rather than reimplemented: a
  // diagnostic that computes the figure its own way will eventually disagree
  // with the engine, and then it is worse than having none.
  float layerLevelFor(const PipeLayer& layer) const { return layerLevel(layer); }

  // The organ's own output trim as a linear gain — the producer's calibration
  // so two sets recorded at different levels play at a comparable loudness.
  float organTrimGain() const { return organTrimGain_; }
  // Ignore that calibration. For measuring what it actually does: rendering
  // the same organ with and without it is the only way to show the figure
  // reaches the audio rather than merely being parsed. Set before loading.
  void setOrganTrimEnabled(bool on) { applyOrganTrim_ = on; }
  double detuneOffsetHzFor(const PipeLayer& layer, double targetHz) const {
    if (layer.pitchControlId == 0) return 0.0;
    return detunedTargetHz(targetHz, detuneControlValue(layer),
                           detuneCentre(layer),
                           layer.pitchSensitivityHzPerUnit) -
           targetHz;
  }

  // A console action a mapped piston asked for, or None if none is waiting.
  // Reading takes it: the editor collects on its timer and acts on the
  // message thread, which is the only thread allowed to touch a component.
  MidiTargetKind takeConsoleAction() {
    return static_cast<MidiTargetKind>(
        pendingConsoleAction_.exchange(0, std::memory_order_acq_rel));
  }
  // A recorder button pressed on the console: 1 Record, 2 Play, 0 none.
  // Reading takes it. The audio thread only raises it; the recorder is
  // started and stopped on the message thread (pressRecorderButton).
  int takeRecorderRequest() { return pendingRecorder_.exchange(0, std::memory_order_acq_rel); }
  // What a console's recorder button does, on the message thread. Record
  // stops a take being made; otherwise a take that was never saved is saved
  // into `folder` first -- a button cannot answer the question the window
  // asks -- and a new take begins. Play plays the take, or stops it. Returns
  // the file the take was saved to, or an empty file.
  juce::File pressRecorderButton(bool record, const juce::File& folder);
  // Where a console's Record button keeps the takes it saves:
  // Documents/Masterpiece/Recordings.
  static juce::File recordingsFolder();
  // The last take a console button saved, for the Recorder window.
  juce::File lastButtonSave() const { return lastButtonSave_; }
  // The take as a file for other programs, a sequencer or a notation
  // program: one track per keyboard, the console's own messages left out,
  // the notes in pairs, and the registration as markers when `markers`.
  // The plain save is the recorder's own and stays as it is.
  bool saveTakeForSequencer(const juce::File& file, bool markers) const;
  // The take as it stands between two blocks, also while it is being recorded.
  std::vector<MidiRecorder::TakeEvent> takeSoFar() const;

  // Output level, for a meter. The audio thread does the decay itself and
  // publishes a single value per channel: a reader that polled more slowly
  // than the blocks arrive would otherwise miss every peak between looks.
  // Post-fader and post-metronome — what the meter shows is what leaves.
  float outputPeak(int channel) const {
    return outPeak_[channel & 1].load(std::memory_order_relaxed);
  }
  // How many blocks left some output over full scale since the start: 0 for
  // the left channels, 1 for the right ones.
  uint32_t outputOvers(int channel) const {
    return outOvers_[channel & 1].load(std::memory_order_relaxed);
  }

  // Console input: move a swell shoe / crescendo wheel. Safe to call from the
  // message thread; the audio thread reads the resulting positions per block.
  void setContinuousControl(Id controlId, int value);
  // After a load: a console that starts with every box shut sounds broken. A
  // level the organ remembers, and draws on a page of its own, is no swell and
  // stays as the player left it.
  void openSwellBoxes();
  // The control a PLAYER moves to set this one: follow the unconditional
  // linkages that feed it upstream to one nothing feeds. An enclosure's
  // shutters are often driven from its pedal, and the pedal from the shoe
  // drawn on the console; setting the shutters directly is undone by the
  // next propagate, and leaves both drawn shoes where they were.
  Id playerControlFor(Id controlId) const;

  // Draw or retire a stop. Which stops are engaged decides which pipes a key
  // press sounds, so this is the other half of the console.
  // withoutCall: a stop whose knob is out sounds though its call is in, for the
  // performance check, which measures every pipe.
  void setStopEngaged(Id stopId, bool engaged, bool withoutCall = false);

  // Flip a switch (drawstop, coupler, tremulant, blower). Switches with noise
  // ranks attached fire them: that mechanical sound is most of what makes a
  // sampled organ feel like an instrument rather than a synthesiser.
  void setSwitchEngaged(Id switchId, bool engaged);
  // Switches latch, so there is one state and this is it. Moving one travels
  // through the organ's own wiring; see SwitchNetwork.
  bool switchEngaged(Id switchId) const;
  const OrganNetwork& switchNetwork() const { return *network_; }
  // The switch a PLAYER would move to change this one: the drawn knob at the
  // top of the wiring, or the switch itself when nothing feeds it. Engaging an
  // internal node directly leaves the knob out and the organ inconsistent —
  // and a general cancel, which works by turning the logical switch off, then
  // has nothing to push back.
  Id playerSwitchFor(Id switchId) const;
  // The drawstop a player pulls for this stop: the knob its wiring leads to,
  // or on a set that pairs them by name (Friesach) the knob of the same name.
  // 0 for a stop with no controlling switch.
  Id stopKnobFor(Id stopId) const;

  // --- controls kept on (#1832) -----------------------------------------
  // A control the player wants in for good, such as a Barker machine, a
  // ventil or a coupler: drawn at every load, and moved by no piston, cancel,
  // sequencer or crescendo step, the organ's own or the program's, and by no
  // score mark. A click, a key or a MIDI message still moves it. Saved with
  // the organ. Any copy of a control on another page stands for it.
  bool keptOn(Id switchId) const { return keptOn_.count(keepSwitchFor(switchId)) != 0; }
  // Whether it can be: a button springs back, and a switch the organ computes
  // follows its inputs. Message thread.
  bool canKeepOn(Id switchId) const;
  // Kept on, it is drawn at once. Message thread.
  void setKeptOn(Id switchId, bool on);

  // --- pistons ----------------------------------------------------------
  // Combinations are the player's own, not the organ builder's, so they are
  // saved beside the MIDI map in the user's data and never written back into
  // the sample set.
  CombinationSystem& combinations() { return combinations_; }
  const CombinationSystem& combinations() const { return combinations_; }
  juce::File combinationFileFor(const juce::File& odf) const;

  // --- combination sets -------------------------------------------------
  // Several named registrations for one organ: a set for a recital, another
  // for a service, a third someone else left. One file each, so copying a set
  // between organs is copying a file and deleting one cannot corrupt another.
  //
  // The empty name is the default set, and is what every organ has had until
  // now — so an organ with no sets keeps working and its file keeps its name.
  const std::string& combinationSetName() const { return combinationSet_; }
  // Saves the set now live before switching, then loads the new one. Returns
  // false if the switch happened but nothing was there to load.
  bool switchCombinationSet(const std::string& name);
  // The sets this organ already has, by name, in order. The default set is
  // reported as an empty string.
  std::vector<std::string> combinationSets() const;
  // Write the live registrations out under another name, leaving the current
  // set alone. How "save a copy before I change everything" is spelled.
  bool copyCombinationSetTo(const std::string& name) const;
  // "Save as": the registrations in use under another name, which is the set
  // in use from then on. False when the name is none (dots and spaces alone)
  // or the file could not be written: the set in use stays.
  bool saveCombinationSetAs(const std::string& name);
  // The set a name would write over, spelled as it is listed; nothing when the
  // name is free.
  std::optional<std::string> combinationSetCalled(const std::string& name) const;
  bool deleteCombinationSet(const std::string& name) const;
  bool saveCombinations() const;
  // Reads the player's file, then shows the stored states on the organ's
  // memory switches (a crescendo page's cells).
  bool loadCombinations();
  bool readCombinations();
  bool readCombinations(CombinationSystem& organs, PlayerCombinations& players) const;
  void showCombinationMemory();
  // Capture can happen on the audio thread — a piston is a MIDI message like
  // any other — and the audio thread must not write a file. So a capture only
  // raises a flag, and the message thread does the writing.
  bool combinationsNeedSaving() const {
    return combinationsDirty_.load(std::memory_order_acquire);
  }
  // Writes the file if anything was captured since the last call. Message
  // thread only.
  bool saveCombinationsIfDirty();
  // Setter mode: with this on, pressing a piston stores what is drawn instead
  // of recalling what was stored. An organ that has a setter switch of its own
  // drives this from the console; this is for one that has not, and for a UI
  // button.
  void setCaptureMode(bool on) {
    if (on && settingsLock_.combinationsClosed()) return;
    // The organ's own Set follows the player's (#248): its switch puts the
    // combinations into capture, so the console lights as the window does.
    if (setterSwitchId_ != 0 && switchEngaged(setterSwitchId_) != on) {
      setSwitchEngaged(setterSwitchId_, on);
      return;
    }
    const AudioLock audio(*this);
    combinations_.setCaptureMode(on);
  }

  // --- tuning: the player's, over the organ's own -----------------------
  // Temperament, pitch and transposer, per organ. Each applies to the notes
  // played after it changes: a held chord keeps the pitch it started with,
  // as it would on a real organ being retuned under the player's hands.
  //
  // The temperament: empty for the organ's own, a name from
  // temperamentLibrary(), "scala:<path>" for a Scala file, or
  // "hauptwerk:<path>" for a Hauptwerk temperament file, where the path may be
  // "<package>|<stored path>" for one inside a Hauptwerk package (#1718), or
  // "cents:<name>|<12 values>" for a list the player typed (see formatCents).
  bool setTemperament(const std::string& choice, std::string* error = nullptr,
                      bool remember = true);
  // The Hauptwerk temperaments a package holds, as stored paths.
  static std::vector<std::string> hauptwerkTemperamentsIn(const std::string& package, std::string& error);
  // The text of a Hauptwerk temperament: a file, or "<package>|<stored path>".
  static bool readHauptwerkTemperament(const std::string& where, std::string& text, std::string& error);
  const std::string& temperamentChoice() const { return temperamentChoice_; }
  // The name of the temperament that sounds, for display.
  std::string temperamentName() const;
  // The temperament that sounds, for the tuner: offsets from equal temperament
  // at masterPitchHz(), so with A as the fixed note A's is 0. Message thread.
  Temperament soundingTemperament() const;
  // The lists of cents the player saved, for every organ: as
  // setTemperament() takes them. Saving one of a name already there replaces it.
  const std::vector<std::string>& savedTemperaments() const { return savedTemperaments_; }
  void saveTemperament(const std::string& choice);
  void deleteTemperament(const std::string& choice);
  // What a MIDI button is learned on: a list of cents by its name alone, so
  // that editing its values keeps the button.
  static std::string temperamentKey(const std::string& choice);
  // The note that keeps its pitch in every temperament: C, as historical
  // instructions start from it, or A, as an ensemble tunes to it. With A the
  // pitch set is what A sounds at; with C it is what A would be in equal
  // temperament, a major sixth above that C. Saved for the organ.
  // What a pipe sounds at with no detune of its own, for the tests.
  double pipeTargetHzForTest(const Pipe& pipe) const { return pipeTargetHzFor(pipe, PipeLayer{}, false); }
  void setPitchFromA(bool on);
  bool pitchFromA() const { return pitchFromA_.load(std::memory_order_relaxed); }
  // The next or previous in the list: the organ's own, the library, then the
  // player's.
  void stepTemperament(int direction);
  // A in Hz; 0 is the organ's own pitch.
  void setMasterPitchHz(double hz);
  double masterPitchSetting() const { return masterPitchHz_.load(std::memory_order_relaxed); }
  // What A sounds at now, and what it would be at the organ's own pitch.
  double masterPitchHz() const;
  double nativePitchHz() const { return model_.basePitchHz > 0.0 ? model_.basePitchHz : 440.0; }
  // Keys, not samples: +2 plays the pipes two keys up. Clamped to an octave
  // either way.
  void setTranspose(int semitones);
  int transpose() const { return transpose_.load(std::memory_order_relaxed); }

  // Unevenness, saved for the organ and off by default. Pipe detune puts each
  // pipe up to this many cents off true, the same pipe by the same amount at
  // every note: heard from the next note, nothing done while it is 0. Wind
  // sway moves the pitch of each division slowly by up to this many cents,
  // as an organ's wind does: heard on the pipes started while it is on,
  // nothing done while it is 0. Pipe drift moves each pipe's own pitch
  // slowly while it sounds, up to this many cents either way, every pipe on
  // its own: heard on the notes started while it is on, nothing done while
  // it is 0. 0 to 10 cents each.
  static constexpr float kMaxUnevennessCents = 10.0f;
  void setPipeDetuneCents(float cents);
  float pipeDetuneCents() const { return pipeDetuneCents_.load(std::memory_order_relaxed); }
  void setWindSwayCents(float cents);
  float windSwayCents() const { return windSwayCents_.load(std::memory_order_relaxed); }
  void setPipeDriftCents(float cents);
  float pipeDriftCents() const { return pipeDriftCents_.load(std::memory_order_relaxed); }
  // The air every pipe draws, as a share of what the organ's definition
  // gives: 1 is the definition, 0 to 5. A set loaded with fewer perspectives
  // than it was recorded with draws less air; its producer's figure here
  // brings the wind's movement back (D#1616).
  static constexpr float kMaxPipeFlow = 5.0f;
  void setPipeFlow(float share);
  float pipeFlow() const { return pipeFlow_.load(std::memory_order_relaxed); }
  // How far the wind moves the pipes' upper harmonics, as a share of what the
  // organ's definition gives: 1 is the definition, 0 to 5. More of it softens
  // the high ranks while a full chord sags the wind. Heard where the sound
  // realism moves the harmonics at all, at 3.
  static constexpr float kMaxWindDarkening = 5.0f;
  void setWindDarkening(float share);
  float windDarkening() const { return windDarkening_.load(std::memory_order_relaxed); }
  // How far the wind of a pipe's chest moves it (#1322): 1 its level, 2 its
  // level and pitch, 3 also its harmonics, darker while the chest sags and
  // brighter while it rises. 1 unless the player chooses: the wizard offers
  // the three as the sound realism, and its choice is the default for every
  // organ without one of its own. A moving pitch reads every sample through
  // the resampler, and the harmonics take about twice the processor again
  // under a full organ.
  void setWindRealism(int tier);
  int windRealism() const { return windRealism_.load(std::memory_order_relaxed); }
  bool windPitch() const { return windRealism() >= 2; }
  bool windHarmonics() const { return windRealism() >= 3; }
  // How far, -1 to 1, a pipe stands off true under pipe detune.
  static double pipeDetuneOffset(Id pipeId);
  bool captureMode() const { return combinations_.captureMode(); }

  // --- the crescendo, and everything else a shoe position moves -----------
  // Move a continuous control and let it fire whatever thresholds it crosses.
  // This is the crescendo: one control, a step per row, each firing a
  // registration. Use it rather than setting the control directly whenever the
  // move comes from a player.
  void setControlValue(Id controlId, int value);
  const StageSwitchBank& stageSwitches() const { return stages_; }
  // The wind. Read-only from outside: what the pressure is doing is a result,
  // not a setting, and the only control over it is EngineSwitch::enableWindModel.
  const WindSolver& wind() const { return wind_; }
  // How far the wind model's deviation from nominal is scaled. 1 = the
  // physics as solved; higher exaggerates it so it can be HEARD and judged.
  // Not a tone control: leaving it above 1 makes the organ lie about its own
  // wind system.
  void setWindDepth(double d) { windDepth_ = d < 0.0 ? 0.0 : d; }
  double windDepth() const { return windDepth_; }

  // --- the player's own pistons ----------------------------------------
  // Generals, divisionals, cancels and a stepper on every organ, whatever its
  // file declares (see PlayerCombinations). The organ's own pistons keep
  // working beside them. Both answer the same setter: hold it, press a piston,
  // and the piston stores what is drawn.
  const PlayerCombinations& playerCombinations() const { return player_; }
  // The ready-made registrations, PP to Tutti, from the stop names.
  std::vector<PlayerCombinations::Suggestion> readyMadeSuggestions() const;
  // The piston or sequencer step the player chose last, whatever has been
  // drawn since: where a momentary Set stores (#276). Choose General 3, draw
  // the registration, press Set.
  struct StoreTarget {
    enum class Kind { None, General, Divisional, Step, Crescendo, Reversible, Scoped };
    Kind kind = Kind::None;
    Id divisionId = 0;
    int n = 0;
  };
  StoreTarget storeTarget() const;
  // "General 3", "Pedal divisional 2", "Step 12"; empty when none is chosen.
  std::string storeTargetName() const;
  // Store what is drawn into it. False when nothing has been chosen yet.
  bool storeIntoTarget();
  void pressGeneral(int n);
  // A name for a general ("Tutti", "Plenum"), saved with the combination set
  // in use. Empty clears it.
  void setGeneralName(int n, const juce::String& name);
  // Empty a general: unused again, its name gone (#1221).
  void clearGeneral(int n);
  // The same for a divisional (JPIL04, #1221): "Cornet", "Fonds 8' 4'".
  void setDivisionalName(Id divisionId, int n, const juce::String& name);
  void clearDivisional(Id divisionId, int n);
  void pressGeneralCancel();
  // A reversible piston (#1329): with Set, stores what is drawn as its scope;
  // otherwise draws what of its scope is off, or, all of it on, pushes in
  // what it drew.
  void pressReversible(int n);
  bool reversibleLit(int n) const;
  void setReversibleCount(int n);
  // The combination screen's button counts kept for every organ (#1509), so
  // a console's pistons are set up once: on, the counts in force now are
  // every organ's, and a change on one organ is every organ's.
  bool sharedPistonCounts() const { return sharedCounts_[0] > 0; }
  void setSharedPistonCounts(bool on);
  void clearReversible(int n);
  void setReversibleName(int n, const juce::String& name);
  // Scoped pistons (D#1653, PlayerCombinations). A press, in this order:
  // with Set scope armed, stores what is drawn as the scope; with Show scope
  // on, draws the scope and puts every other control off; with Set, stores
  // the registration of the scope's controls; otherwise recalls it.
  void pressScoped(int n);
  bool scopedLit(int n) const;
  void setScopedCount(int n);
  void clearScoped(int n);
  void setScopedRowName(int row, const juce::String& name);
  void setScopedName(int n, const juce::String& name);
  // Show scope: on, keeps the registration drawn now; off, draws it again.
  bool showScope() const { return showScope_; }
  void setShowScope(bool on);
  // The piston whose scope Show scope draws now, 0 for none.
  int shownScope() const { return shownScope_; }
  // Set scope: armed, the next scoped piston pressed takes what is drawn as
  // its scope.
  bool scopeArmed() const { return scopeArmed_; }
  void setScopeArmed(bool on) { scopeArmed_ = on && !settingsLock_.combinationsClosed(); }
  void pressDivisional(Id divisionId, int n);
  void pressDivisionalCancel(Id divisionId);
  // "Pedal combinations coupled" (PedalCoupling.h): while on, the coupled
  // manual's divisionals recall, store and cancel the Pedal's of the same
  // number with their own. The program's, kept for every organ; off by
  // default. The two divisions it ties are worked out at each load; both 0
  // when the organ has no pedal or no manual with divisionals. The player may
  // name another manual (#838), kept with the organ; 0 goes back to the
  // manual worked out.
  bool pedalCombinationsCoupled() const { return pedalCoupled_.load(); }
  void setPedalCombinationsCoupled(bool on) {
    pedalCoupled_.store(on);
    writeGlobalFile();
  }
  CoupledDivisions coupledDivisions() const {
    CoupledDivisions cd = coupledDivisions_;
    const Id chosen = pedalManual_.load();
    if (chosen != 0 && chosen != cd.pedal) cd.manual = chosen;
    return cd;
  }
  void setPedalManual(Id division) {
    pedalManual_.store(division);
    markSettingsDirty();
  }
  // Linked divisions (D#1214): two divisions whose divisionals of the same
  // number recall, store and cancel together, as the Pedal does with its
  // manual. A set may put a manual's reeds or a floating division in a
  // division of its own (St Edmundsbury's Great reeds), or the player plays
  // two divisions from one keyboard (Nancy's Grand Orgue and Bombarde).
  // Kept with the organ, at most kMaxDivisionLinks.
  static constexpr int kMaxDivisionLinks = 8;
  std::vector<std::pair<Id, Id>> divisionLinks() const;
  bool divisionsLinked(Id a, Id b) const;
  void setDivisionsLinked(Id a, Id b, bool on);
  // A change made on the audio thread (a MIDI button) raises a flag; the
  // window's save tick writes the global file.
  bool saveGlobalIfDirty() {
    if (!globalDirty_.exchange(false, std::memory_order_acq_rel)) return false;
    writeGlobalFile();
    return true;
  }
  // How many generals, and divisionals per division, the window shows.
  // Saved with the combination set.
  void setPlayerPistonCounts(int generals, int divisionals);

  // --- the registration sequencer ---------------------------------------
  // A long list of frames of its own -- a recital's worth -- walked by two
  // thumb pistons. Not in the organ file; the player maps it.
  //
  // With the setter held, stepping CAPTURES into the frame it lands on, which
  // is how a registration is built for a piece: hold the setter and walk
  // forwards, setting each frame as you go.
  bool stepperNext();
  bool stepperPrev();
  bool stepperGoto(int frame);
  // To before the first frame, with every stop left as it is (#1818): the
  // next step on recalls frame 000.
  bool stepperOff();
  // The longer moves (#298). First and last are the ends of the frames that
  // hold anything. A jump of several frames stops at those ends, as stepping
  // does; with the setter on it may run past the last one, as stepping may.
  // False when there is nowhere to go.
  bool stepperFirst();
  bool stepperLast();
  bool stepperJump(int frames);
  // A level up (+1) or down (-1) while the stepper works in levels (#1655).
  // It chooses the level only: no stop moves and Set stores nothing until a
  // general is pressed. False at either end.
  bool chooseGeneralLevel(int by);
  // Divisionals with a level of their own (#1640): their up and down move it,
  // and the generals' level leaves it alone. Kept in the general settings.
  bool ownDivisionalLevels() const { return player_.ownDivisionalLevels(); }
  void setOwnDivisionalLevels(bool on);
  int divisionalLevel() const { return player_.memoryLevel(); }
  // One level up (+1) or down (-1); false at either end or with the setting
  // off.
  bool stepDivisionalLevel(int by);
  // A digit button, 0 to 9, as on GrandOrgue's setter: the frame of the ten
  // the current one is among whose shown number (from 000) ends in it. Like
  // the frame prompt, it stops at the last frame that holds anything unless
  // capture is on; with capture on it stores, into the current frame too.
  // False when there is nowhere to go.
  bool stepperDigit(int digit);
  // The frame of the hundred shown whose number ends in 00 to 99 (#1795).
  bool stepperHundred(int number);
  // Copy the current frame into a new one after it, or take the current one
  // out; the frames after it move along. Set stores into the current frame.
  bool stepperInsertFrame();
  bool stepperDeleteFrame();
  int continuousControlValue(Id controlId) const {
    return net().value(controlId);
  }

  // MIDI mapping. The player's console is not the organ's, so this is edited by
  // learning and saved beside the organ rather than inside it. The audio thread
  // only ever reads it; edits come from the message thread while it is safe to
  // do so (a mapping change between blocks is not worth a lock-free structure).
  // --- keyboards and channels ------------------------------------------
  // The organ's playable keyboards, in a stable order.
  const std::vector<Id>& playableKeyboards() const {
    return couplers_.inputKeyboards();
  }
  // The manual a drawn keyboard's MIDI belongs to: see CouplerMatrix.
  Id midiKeyboardFor(Id keyboardId) const { return couplers_.midiKeyboardFor(keyboardId); }
  std::string keyboardName(Id keyboardId) const {
    return couplers_.keyboardName(keyboardId);
  }
  // The assignment code the key-flow walk RESOLVED for this keyboard, which is
  // not always the one the organ file states: exposed so a diagnostic can tell
  // the two apart.
  int assignmentCodeOf(Id keyboardId) const {
    return couplers_.assignmentCodeFor(keyboardId);
  }
  // Which keyboard a MIDI channel plays. Unset channels follow Hauptwerk's own
  // default assignment (code 1 is the pedal, 2 the first manual, ...), and
  // fall back to the preferred manual — the widest compass when declared,
  // else the unenclosed manual shipping the most pipework — so an unmapped
  // keyboard always speaks.
  // Learn a manual by PLAYING it: press the lowest key you want, then the
  // highest. Two presses give the device, the channel and the range in one
  // go, and the transpose falls out of where the organ's own compass starts —
  // which is the whole of what a player would otherwise type in by hand.
  // `row` is the manual's row the learn fills, counted among this manual's
  // rows; -1 sets the manual to the learned row alone.
  void beginKeyboardLearn(Id keyboardId, int row = -1);

  // --- MIDI capture ---------------------------------------------------------
  // The capture waiting, as a window sees it. Every begin below ends the
  // capture waiting before it, and a load ends any. The audio thread only
  // takes the message: a learn it has taken is written into the map by
  // serviceMidiRequests(), on the message thread, and waits until then.
  MidiCapture midiCapture() const {
    const MidiCapture c = capture_.load(std::memory_order_acquire);
    if (c != MidiCapture::None) return c;
    return midiMap_.learning() ? MidiCapture::MapLearn : MidiCapture::None;
  }
  // Ends whichever capture waits; a message already taken is kept.
  void cancelMidiCapture();
  // A map learn: the next press is learned for this target (MidiMap's
  // beginLearn and beginLearnAs). cancelLearn ends a map learn only.
  void beginLearn(MidiTargetKind kind, Id targetId, bool latching = true);
  void beginLearnAs(MidiTargetKind kind, Id targetId, MidiTrigger trigger);
  void cancelLearn();
  // A control of the split keyboard, learned from the next press; -1: none
  // waits. One learn waits at a time, whichever it is.
  void learnSplitControl(int control);
  // Map learns that took a message (#1508), counted on the message thread,
  // and the last one's binding: the editor shows each as it lands.
  uint32_t learnedCount() const { return learnedCount_; }
  const MidiBinding& lastLearned() const { return lastLearned_; }
  // A learn whose message already works controls of other kinds (#1654),
  // held on the message thread until the player chooses. Only while an
  // editor asks: without one, a learn moves the message as before.
  struct LearnConflict {
    MidiBinding learned;
    std::vector<MidiBinding> others;
  };
  enum class LearnChoice { KeepBoth, MoveHere, Cancel };
  void setAskOnLearnConflict(bool ask) { askOnLearnConflict_ = ask; }
  const LearnConflict* learnConflict() const { return learnConflict_ ? &*learnConflict_ : nullptr; }
  void resolveLearnConflict(LearnChoice choice);
  // The controls of other kinds the rows would take their message from.
  std::vector<MidiBinding> bindingConflicts(MidiTargetKind kind, Id id, const std::vector<MidiBinding>& rows) const;

  // Which of the player's keyboards is meant, found by playing it: the next
  // key pressed on a console (not on screen) is taken, not played, and its
  // channel is kept. How a manual piston is told which keyboard it moves
  // (#90), without a menu of channel numbers.
  void beginKeyPick();
  void cancelKeyPick();
  // The player has set which keyboard plays what, by hand: that is where the
  // keyboards start from now, and where General Cancel puts them back.
  void keepRouting() { pistonRouted_.store(false); }

  // --- the MIDI window ------------------------------------------------------
  // Listen: the next press from a console -- a note, a controller, a program
  // change -- is taken rather than acted on, and kept for the window to fill a
  // row with. GrandOrgue's "Listen for Event". Returns this listening's
  // number: a window that gives it below neither takes nor ends what another
  // one has begun since.
  int beginMidiListen();
  // Listen for two messages, a tab moved on and then off (#927), as
  // GrandOrgue's "Detect complex MIDI setup" does. The second may be a
  // release; the first sent again is passed over.
  int beginMidiListenPair();
  // How many of the pair have been heard so far, for the window to say
  // which one it waits for.
  int midiListenPairStep() const { return pairStep_.load(std::memory_order_acquire); }
  // The pair that answered, once.
  bool takeHeardMidiPair(MidiSource& on, int& onValue, MidiSource& off, int& offValue, int which = 0) {
    if (!listenIs(which) || !heardReady_.exchange(false, std::memory_order_acq_rel)) return false;
    on = heard_;
    onValue = heardValue_;
    off = heardOff_;
    offValue = heardOffValue_;
    return true;
  }
  void cancelMidiListen(int which = 0);
  bool midiListening(int which = 0) const {
    const MidiCapture c = capture_.load(std::memory_order_acquire);
    return listenIs(which) && (c == MidiCapture::Listen || c == MidiCapture::ListenPair);
  }
  // The message that answered, once. False while none has.
  bool takeHeardMidi(MidiSource& source, int& value, int which = 0) {
    if (!listenIs(which) || !heardReady_.exchange(false, std::memory_order_acq_rel)) return false;
    source = heard_;
    value = heardValue_;
    return true;
  }
  // Everything one object listens for, sends and answers to on the computer
  // keyboard, replaced at once and saved. Taken under the audio lock: the
  // audio thread reads all three every block.
  // Returns the bindings of other objects the rows took their message from:
  // one message works one control, so a message used elsewhere moves here,
  // and the dialog says so (#1012).
  std::vector<MidiBinding> setObjectBindings(MidiTargetKind kind, Id id, const std::vector<MidiBinding>& rows);
  // What a GrandOrgue settings file holds beside its MIDI (#1012), read by
  // readGrandOrgueSettings: registrations, voicing, the organ's settings.
  // Applied to the organ loaded, and saved with it. Message thread. The
  // report's routing and temperament lines are filled in here.
  void applyGrandOrgueSettings(const GrandOrgueSettings& settings, GrandOrgueSettingsReport& report);
  // Bindings taken from another map, a console profile's (#866): each one's
  // device named again in this map, all added at once and saved.
  void addBindingsFrom(const MidiMap& other, const std::vector<MidiBinding>& rows);
  // A row already sent stays sent; a changed row goes out with its object's
  // state. `quietNew` takes a new row's state without sending it: the
  // player has not set its message yet.
  // A pad of a controller profile (#1652) works this switch and lights with
  // it on the output named; switch 0 takes the pad off every switch. Saved
  // with the organ's map, the lamp sent at once.
  void assignDevicePad(const DeviceProfile& profile, const DevicePad& pad, Id switchId,
                       const std::string& output, int lamp = -1, int off = -1);
  // The same for a program button: a general, a divisional, Set, General
  // cancel, a sequencer step (#1763).
  void assignDevicePad(const DeviceProfile& profile, const DevicePad& pad, PadTarget target,
                       const std::string& output, int lamp = -1, int off = -1);
  // The colours a pad lights in, on and off; what it works stays.
  void colourDevicePad(const DeviceProfile& profile, const DevicePad& pad, const std::string& output, int lamp, int off);
  // Whether what a pad works is lit now: a stop drawn as the console shows
  // it, a general or divisional in use, Set on.
  bool targetLit(PadTarget target) const;
  // Adds the profile's mode messages to the messages on organ load, when
  // they are not there yet, and sends them now. False when there are none.
  bool setUpDevice(const DeviceProfile& profile, const std::string& output);
  // A device fader works a continuous control, its position shown back on
  // the device; 0 clears it.
  void assignDeviceFader(const DeviceProfile& profile, const DeviceFader& fader, Id controlId,
                         const std::string& output);
  // Every stop on the device's square pads, one division to a row, top row
  // first, in the organ's order; earlier pads of the device are cleared.
  // Returns how many stops found a pad.
  // How an automatic layout colours its pads (D#1653).
  enum class DeviceColouring { ByFamily, ByDivision, One };
  // `perRow`: each division starts a row; otherwise the stops fill the pads
  // in order. `off` is the value an off pad shows, the profile's when -1.
  int autoAssignDevice(const DeviceProfile& profile, const std::string& output,
                       DeviceColouring colouring = DeviceColouring::ByFamily, bool perRow = true, int off = -1);
  // Shows the device's faders (its fader layout) or hands its lights back.
  bool showDeviceFaders(const DeviceProfile& profile, const std::string& output);
  bool releaseDevice(const DeviceProfile& profile, const std::string& output);
  // The controller profiles a learn looks in: the built-in ones and the
  // player's own, set by the UI from the settings folder. Message thread.
  // The profiles that come with the program: the matrix controller files
  // (resources/controllers), then the built-in text profiles.
  static std::vector<DeviceProfile> standardDeviceProfiles();
  // Runs an edit of the MIDI map under the audio lock; rows kept keep what
  // they sent, new rows go out at the next block.
  void editMidiMapKeepingSent(const std::function<void(MidiMap&)>& edit);
  void setDeviceProfiles(std::vector<DeviceProfile> profiles) { deviceProfiles_ = std::move(profiles); }
  const std::vector<DeviceProfile>& deviceProfiles() const { return deviceProfiles_; }
  // A stop learned from a pad of a known grid lights that pad too, in the
  // profile's lamp colour, on the output of the pad's device (D#1653). False
  // when the message comes from no known pad or the pad lights already.
  // Message thread.
  bool lightLearnedPad(const MidiBinding& learned);
  void setObjectSends(MidiTargetKind kind, Id id, const std::vector<MidiSend>& rows,
                      bool quietNew = false);
  void setObjectShortcuts(MidiTargetKind kind, Id id, const std::vector<KeyShortcut>& rows);
  // Clear mapping on a right-click menu: every message received, every
  // message sent and every key, at once.
  void clearObjectMapping(MidiTargetKind kind, Id id);
  // A computer key pressed on the console. True when a shortcut used it.
  bool applyKeyShortcut(const std::string& key);
  bool keyPicking() const { return capture_.load(std::memory_order_acquire) == MidiCapture::KeyPick; }
  // The channel of the key that answered, or 0 while none has.
  int pickedChannel() const { return pickedChannel_.load(std::memory_order_acquire); }
  void cancelKeyboardLearn();
  // The manual a keyboard learn waits for, 0 while none does.
  Id keyboardLearning() const { return keyboardLearn_.load(std::memory_order_acquire); }
  // The lowest key has arrived and the highest is awaited, so the prompt can
  // say which of the two presses it wants next.
  bool keyboardLearnHasLowKey() const {
    return keyboardLearning() != 0 && keyboardLearnLow_.load(std::memory_order_acquire) >= 0;
  }
  // The first key pressed again ends the learn with the whole keyboard: its
  // device and channel, over the manual's compass (D#1757). Inside this time
  // after the first press the same note is that press arriving twice -- a
  // second port that carries the keyboard, a contact that bounced -- and is
  // left out (#1773).
  static constexpr double kKeyboardLearnAgainMs = 150.0;

  Id keyboardForChannel(int channel, int deviceId = 0) const;
  // For the diagnostic report: each keyboard a player can reach, the stops of
  // its own division and what plays it, a learned device channel or, with no
  // device, the organ's own channel. A keyboard that is played and has no
  // stops of its own is marked: a manual sent there sounds only through
  // couplers (#1535, the Positif of a demo set that ships without it).
  std::vector<std::string> keyboardRouting() const;
  // Whether the player has given this keyboard a channel, for this console.
  bool placedByPlayer(Id keyboardId, int deviceId) const;
  // A keyboard on its default channel that another keyboard has been put on:
  // that keyboard, which plays the channel now; 0 when the default stands.
  Id defaultChannelTakenBy(Id keyboardId) const;
  // The console that plays this keyboard, on the channel it has now. The
  // other keyboards sharing that channel keep it (#637).
  void setKeyboardDevice(Id keyboardId, int deviceId);
  // The keyboard the fallback piano plays, and the one an unassigned channel
  // falls back to. See mp_control::defaultKeyboard.
  Id preferredKeyboard() const { return defaultKeyboard(model_, couplers_); }
  // False when the organ draws no manual key-by-key (its manuals are backdrop
  // photos), and the fallback piano is then the only mouse-playable keys.
  bool hasDrawnManuals() const { return mp::hasDrawnManuals(model_); }
  // Assign a manual to a channel, and optionally to one console. The simple
  // case of the full manual receiver in MidiMap: whole compass, no transpose,
  // full velocity. Anything more is set through midiMap().addKeyboardBinding().
  // `exclusive` decides what happens to the manuals already on that channel.
  // Learning one from a pressed key takes it from them: a player teaching a
  // rig one keyboard at a time means this manual, not both. A channel chosen
  // by hand shares it, which is how one keyboard is made to play two
  // divisions at once.
  // The player's own console, for every organ: which channel the pedal and
  // each manual come in on, by role -- 0 the pedal, 1 the first manual and
  // so on, as each organ numbers its keyboards. An organ with no channels of
  // its own plays on these, the one loaded at once when they change; one with
  // its own keeps them. Empty means each organ uses its own default channels.
  const std::map<int, int>& defaultConsole() const { return defaultConsole_; }
  // Whether the organ loaded has no channels of its own. Its file holds none
  // then: a copy of the day it was first opened kept its manuals on channels
  // that Settings no longer named (D#1909).
  bool keyboardsFollowDefault() const;
  // Its own channels dropped: it plays on the default ones again. Message thread.
  void followDefaultChannels();
  // Whether the player has been asked for the default console's channels
  // since a MIDI device plays only what is set for it (#942): an
  // installation from before that never was, and its console went silent.
  bool consoleAsked() const { return consoleAsked_; }
  void setConsoleAsked() {
    consoleAsked_ = true;
    writeGlobalFile();
  }
  // Takes the loaded organ's current assignment as the default, and saves it.
  void useChannelsAsDefaultConsole();
  void clearDefaultConsole();
  // One role's default channel, set with no organ loaded (#634); 0 takes the
  // role out of the default.
  void setDefaultConsoleChannel(int role, int channel);
  // The device each role's channel comes from, by the name the MIDI map gives
  // it ("Launchpad Mini MK3-1" for the second of two); none means any device.
  // A console with controllers beside its keyboards names the keyboards'
  // interface here, so the controllers' notes play no manual (#942).
  const std::map<int, std::string>& defaultConsoleDevices() const { return defaultConsoleDevice_; }
  void setDefaultConsoleDevice(int role, const std::string& name);
  // The console's expression pedals, for every organ (#1389, ConsolePedals.h):
  // pedal n, 1-based, works each organ's n-th swell shoe unless the organ maps
  // that shoe itself. Kept in the console file. Message thread.
  std::optional<MidiBinding> consolePedal(int n) const;
  // A source sets the pedal, none clears it; the organ loaded follows at once.
  void setConsolePedal(int n, std::optional<MidiSource> source);
  // Its closed or open end, on every organ, where it stands now (#1872): the
  // value taken, -1 when it is not learned, not heard yet, or both ends would
  // be the same. A pedal learned again has its whole travel.
  int setConsolePedalEnd(int n, bool open);
  // The swell shoes pedal n works on the organ loaded, and the pedal that
  // works a shoe, 0 for none: a shoe the organ maps itself has none.
  std::vector<Id> consolePedalShoes(int n) const;
  int consolePedalOn(Id shoe) const;
  // The console's pedal chosen for a shoe of this organ (#1887): its number, 0
  // for none, or by order. Saved with the organ; what the organ had learned
  // for the shoe goes. Message thread.
  static constexpr int kPedalByOrder = -1;
  int consolePedalChoice(Id shoe) const;
  void setConsolePedalChoice(Id shoe, int n);
  // This organ's own mapping cleared: what the console does on every organ
  // stays, its pedals too.
  void clearOrganMidi();
  // The role a keyboard plays on a console: 0 the pedal, 1 the first manual,
  // -1 none.
  int consoleRoleOf(Id keyboardId) const;
  // A divisional piston or cancel named by the console's manual (#1259):
  // 0 for the Pedal, 1 for the first manual and so on, as the console
  // profiles number them. Kept in the console's file with negative ids, so
  // a console's divisional pistons work on every organ, on whatever division
  // that manual plays there. 0 when the division's manual is not known.
  Id divisionalByManual(MidiTargetKind kind, Id targetId) const;
  Id divisionalFromManual(MidiTargetKind kind, Id byManual) const;
  // The divisions the Combinations window has a row for, read from the model
  // once per organ.
  const std::vector<PlayerCombinations::Division>& playedRows() const;

  void setKeyboardForChannel(int channel, Id keyboardId, int deviceId = 0,
                             bool exclusive = true) {
    const AudioLock lock(*this);
    midiMap_.removeKeyboardBindingsFor(keyboardId);
    if (exclusive) midiMap_.releaseChannel(channel, deviceId, keyboardId);
    if (keyboardId != 0 && channel > 0) {
      MidiMap::KeyboardBinding b;
      b.channel = channel;
      b.deviceId = deviceId;
      b.keyboardId = keyboardId;
      midiMap_.addKeyboardBinding(b);
    }
    midiMapDirty_.store(true, std::memory_order_release);
  }
  void clearChannelAssignments() {
    const AudioLock lock(*this);
    midiMap_.clearKeyboardBindings();
  }
  const std::vector<MidiMap::KeyboardBinding>& channelAssignments() const {
    return midiMap_.keyboardBindings();
  }
  // The channel that reaches a given keyboard, for the console's own drawn
  // manuals: clicking a drawn key has to arrive as if played there.
  int channelForKeyboard(Id keyboardId) const;
  // What a DRAWN manual shows and sends, which is stricter than the above.
  // The organ's default channel for a keyboard no longer reaches it once the
  // player gives that channel to another keyboard -- a pedal left on its
  // default 1 after Manual I was mapped to 1 -- and a drawn key must then
  // neither light for notes that play the other manual nor send its clicks
  // to it. 0 means no channel reaches this keyboard.
  int litChannelForKeyboard(Id keyboardId) const;
  int clickChannelForKeyboard(Id keyboardId) const;

  // --- tagged MIDI input -------------------------------------------------
  // A message together with the console it came from. The host's merged MIDI
  // buffer has no device in it, so anything that needs to tell two keyboards
  // apart has to come in this way instead. Called from each device's own
  // callback thread; allocation-free and lock-free, because a MIDI callback is
  // as real-time as the audio one.
  void pushMidi(int deviceId, const juce::MidiMessage& msg);
  // A console that plays no more, switched off in Settings or unplugged: the
  // keys it holds and the sustain pedal it has down let go. Message thread.
  void releaseDevice(int deviceId);
  // Report every incoming MIDI message and what became of it, to the log.
  // For diagnosing "my console does not play it": the answer is always one of
  // a handful of things -- the message never arrived, it was swallowed by a
  // mapping, it reached a manual that no stop is drawn on, or it sounded --
  // and none of them can be told apart from outside. Writing to the log from
  // the audio thread is not real-time safe, so this is a diagnostic to turn
  // on deliberately (--log-midi), not something left running.
  void setMidiLogging(bool on) { logMidi_.store(on, std::memory_order_release); }
  // Log types (#1423), switched on one by one in Settings > Diagnostics, off
  // by default, until Masterpiece is closed. Each writes one line a second
  // to the log, built on the message thread from counters the audio thread
  // keeps anyway: nothing more is asked of it, on or off. MIDI is the MIDI
  // log above.
  enum class LogType { AudioBlocks, RenderThreads, Voices, Compression, DiskStreaming, Midi, Memory, Count };
  static const char* logTypeName(LogType t);
  void setLogType(LogType t, bool on);
  bool logType(LogType t) const;
  // The type's figures now, as its log line has them. Message thread.
  juce::String logTypeLine(LogType t) const;
  // One line to the log for each type on; how many. Message thread.
  int writeLogTypes();
  bool midiLogging() const { return logMidi_.load(std::memory_order_acquire); }
  void logSysexOut(const std::vector<uint8_t>& bytes) const;
  // Assignments in the loaded mapping to manuals this organ does not have.
  int midiMapUnknownManuals() const { return midiMapUnknownManuals_; }
  // The switch whose MIDI a drawn switch shows and learns: the stop itself
  // for its copy on another page (#870), else the switch. Message thread.
  Id midiSwitchFor(Id switchId) const {
    const auto it = switchMidiOwner_.find(switchId);
    return it == switchMidiOwner_.end() ? switchId : it->second;
  }
  // Register a console and get its id. Message thread, at device setup.
  // The identifier is the one the system gives the device (MidiDeviceInfo),
  // passed only where it lasts across runs (MidiDevices.h).
  int registerMidiDevice(const juce::String& name, const juce::String& identifier = {}) {
    const int id = midiMap_.devices().claim(name.toStdString(), identifier.toStdString());
    // The number the MIDI log calls it by ("midi: in dev=3"), next to its name
    // and the name its mappings know it by (#217).
    juce::Logger::writeToLog("midi: device " + juce::String(id) + " = " + name +
                             (juce::String(midiMap_.devices().nameFor(id)) != name
                                  ? " (mapped as " + juce::String(midiMap_.devices().nameFor(id)) + ")"
                                  : juce::String()) +
                             (identifier.isNotEmpty() ? " [" + identifier + "]" : juce::String()));
    routeEchoes();
    return id;
  }
  // The lasting identifiers of the inputs the system lists now, before a new
  // one is registered. Message thread.
  void setConnectedMidiInputs(const juce::StringArray& identifiers) {
    std::vector<std::string> ids;
    for (const auto& i : identifiers)
      if (i.isNotEmpty()) ids.push_back(i.toStdString());
    midiMap_.devices().setConnected(ids);
  }
  // An input that is no longer there: what it held is let go, and it takes its
  // number and its mappings again when it is back. Message thread.
  void midiInputGone(int deviceId) {
    releaseDevice(deviceId);
    midiMap_.devices().leave(deviceId);
  }
  const MidiDeviceMap& midiDevices() const { return midiMap_.devices(); }
  // Inside a host: its MIDI comes with no device, and plays by the organ's
  // own channels until the player sets others.
  bool inPlugin() const { return hostOwnsOutput_; }

  // An input the app opens itself, beside the system's own: its JACK MIDI
  // port and a virtual port. The system's inputs are switched on and off in
  // the MIDI settings through the audio device manager, which knows nothing
  // of these, so they are switched here, and remembered with the general
  // settings (#225). Message thread.
  int registerOwnMidiInput(const juce::String& name);
  juce::StringArray ownMidiInputs() const { return ownInputs_; }
  // Whether an input plays, by name: any input, the system's included. The
  // system's are opened by the audio device manager, whose saved state lists
  // only the inputs that are on, so a switched-off one could not be told from
  // a new one and every input came back on at the next start (#230). The
  // inputs switched off are kept here, with the general settings.
  bool midiInputEnabled(const juce::String& name) const { return !inputsOff_.contains(name); }
  void setMidiInputEnabled(const juce::String& name, bool on);
  // Only the inputs switched off, from the general settings: wanted before the
  // inputs are opened, which comes before the rest of those settings is read.
  void readMidiInputSwitches();

  MidiMap& midiMap() { return midiMap_; }
  const MidiMap& midiMap() const { return midiMap_; }
  // A change to the map from a window. The audio thread reads the map on
  // every message it handles (actionFor, matchKeyboards, hasChannelBinding),
  // so the change waits for the block in progress, under the audio lock. The
  // caller saves the map when the change is one to keep.
  template <class Edit>
  void editMidiMap(Edit&& edit) {
    const AudioLock lock(*this);
    edit(midiMap_);
    // The lamps are matched to the map's rows by place: they start over.
    pistonLamps_.clear();
  }
  // One keyboard playing the whole organ (#358). Message thread, apart from
  // the two calls in the MIDI handling.
  SplitKeyboardHost& splitKeyboard() { return split_; }
  const SplitKeyboardHost& splitKeyboard() const { return split_; }
  // Persisted next to the organ definition, per organ: a player's console
  // mapping is theirs, and must never be written into a licensed sample set.
  // --- which organ is this? ----------------------------------------------
  // Everything a player configures — the MIDI map, the combinations, the load
  // settings — is saved per organ, so the organ needs an identity that is
  // stable across the things a player actually does to their sample library.
  //
  // Hauptwerk already answers this: `Identification_UniqueOrganID` in the
  // _General table. It is part of the organ, so it survives moving the set to
  // another drive, renaming the folder, or reinstalling it — none of which a
  // path can survive. That is the primary key.
  //
  // GrandOrgue takes the other approach: it hashes the normalised absolute ODF
  // path and names the .cmb after that. Simple and needs nothing from the
  // file, but move the organ and the settings are orphaned. It is used here
  // only as the FALLBACK, for a set that declares no unique id — a CODM organ,
  // or one somebody wrote by hand.
  //
  // The name is carried alongside so the folder is readable rather than a
  // wall of hex.
  std::string organKey() const;
  // The same, for an organ that has not been loaded yet: reads only the
  // _General table, which is the first thing in the file. The organ's own
  // name goes to `name` when one is asked for.
  static std::string organKeyFor(const juce::File& odf, std::string* name = nullptr);

  // Where one of an organ's files lives, adopting the older filename-based
  // name when that is what is on disk.
  juce::File organFile(const juce::File& odf, const juce::String& folder,
                       const juce::String& extension) const;
  // Where it is WRITTEN, which is always the current naming.
  juce::File organFileForSaving(const juce::String& folder,
                                const juce::String& extension) const;
  juce::File midiMapFileFor(const juce::File& odf) const;

  // --- per-organ settings ------------------------------------------------
  // How this organ should be LOADED — resident format, streaming, preload
  // head — plus the DSP switches and the master volume. These belong to the
  // organ and not to the program: a 19 GB set wants streaming and 16-bit, a
  // one-manual village organ does not, and a player should not have to set
  // that again every time they open it.
  //
  // Read at the START of loadOrgan, because the load options decide how the
  // samples are read and cannot be applied afterwards. Saved to the player's
  // own data, never into the sample set.
  juce::File settingsFileFor(const juce::File& odf) const;
  bool saveSettings() const;
  // Record every stop, coupler and switch that is not at its default as this
  // organ's starting state, and save the organ's settings.
  bool saveCurrentState();
  // Applies whatever the file holds. Call before reading any audio.
  bool loadSettingsFor(const juce::File& odf);

  // The same keys one tier up: where a newly opened organ STARTS before its
  // own file, if it has one, is applied on top. Some of these settings are
  // really about the machine rather than the instrument — whether this disk
  // wants streaming, whether this much RAM wants 16-bit — and re-choosing
  // them per organ is answering the same question repeatedly.
  //
  // A floor, never an override: an organ that has been configured keeps what
  // it was given.
  juce::File globalSettingsFile() const;
  bool saveGlobalDefaults();
  // The organs whose own file loads them otherwise than the default (#1774),
  // and the Loading lines taken out of every organ's file, so that each
  // follows the default from its next load. All else in the files stays.
  // Returns the files changed.
  // The organ open now is left out: its own copy has buttons of its own.
  int organsWithOwnLoading() const;
  int useDefaultLoadingForEveryOrgan();
  // Settings > Sample loading (D#1214): an organ follows the values every
  // organ shares, or keeps a copy of its own. Values changed and not yet
  // saved count as its copy, so a save made for another reason keeps them.
  bool organHasOwnLoading() const { return organOwnsLoading_ || (loadedOdf_ != juce::File() && loadingDiffersFromShared()); }
  bool saveLoadingForOrgan();
  bool saveLoadingForAll();
  // Back to the values every organ shares.
  bool deleteOwnLoading();
  bool loadingDiffersFromShared() const;
  // Settings > MIDI > Combination buttons (D#1214): the console's generals,
  // divisionals, sequencer and the like, the same on every organ, or a copy
  // of this organ's own. `shared` is sharedCombinationButtons() as the page
  // opened: what was learned since then is this organ's alone.
  bool organHasOwnCombinationButtons() const { return organOwnsCombinationButtons_; }
  juce::String sharedCombinationButtons() const;
  bool saveCombinationButtonsForOrgan(const juce::String& shared);
  bool saveCombinationButtonsForAll();
  bool deleteOwnCombinationButtons();
  // The main window's Save (#1777): the program's settings, and everything
  // of the organ loaded.
  bool saveEverything();
  // A Settings tab's Save: the program's settings and the console's mapping.
  bool saveProgramSettings();
  // An Organ tab's Save: this organ's settings and its mapping.
  bool saveOrganSettings();
  bool loadGlobalDefaults();
  // The console's mapping with no organ loaded: its buttons work, and Settings
  // lists them, from the start. An organ reads it with its own as it loads.
  void readConsoleMidi();
  // The player's language, from the global file, before any window exists:
  // the labels a window is built with are translated when it is built.
  void applyChosenLanguage();

  // What to reopen when the program starts with no organ named. Held with the
  // global defaults because it belongs to the program, not to any one organ.
  juce::File lastOrgan() const;
  bool reopenLastOrgan() const { return reopenLastOrgan_; }
  // Whether the program window opens in full screen on a desktop (#1683):
  // a console that boots straight into the organ. Off by default.
  bool startFullScreen() const { return startFullScreen_; }
  void setStartFullScreen(bool on);
  // The console by default. Every organ alike, from the next one loaded.
  OrgansOpenOn organsOpenOn() const { return organsOpenOn_; }
  void setOrgansOpenOn(OrgansOpenOn view);
  // Whether General Cancel also puts every keyboard back on the manual it
  // started on, after pistons moved it (#90). Off by default, as in Hauptwerk
  // and GrandOrgue, whose General Cancel leaves the master couplers alone.
  bool cancelResetsKeyboards() const { return cancelResetsKeyboards_.load(); }
  // Whether a general, divisional or sequencer step never set cancels what it
  // could set, as a new organ's blank pistons do (#1536). Off by default: the
  // stops stay as they are (#1692).
  bool emptyCombinationsClear() const { return emptyCombinationsClear_.load(); }
  void setEmptyCombinationsClear(bool on) {
    emptyCombinationsClear_.store(on);
    writeGlobalFile();
  }
  // Whether the combinations window stays above every other program's
  // windows, not only above the console (#130). The program's, not an organ's.
  bool combinationsOnTop() const { return combinationsOnTop_; }
  void setCombinationsOnTop(bool on) {
    combinationsOnTop_ = on;
    writeGlobalFile();
  }
  // What the combinations window shows: 0 everything, 1 the combinations,
  // 2 the sequencer (#841).
  int combinationsView() const { return combinationsView_; }
  void setCombinationsView(int view) {
    combinationsView_ = view;
    writeGlobalFile();
  }
  // The combinations window's sections folded away, one bit each
  // (CombinationsPanel::Fold).
  int combinationsFolded() const { return combinationsFolded_; }
  void setCombinationsFolded(int bits) {
    combinationsFolded_ = bits;
    writeGlobalFile();
  }
  // The numbered frame buttons the Combinations window shows, 0 to 100 in
  // tens (#1795): one count for every organ, as the console's pistons are.
  int frameButtons() const { return frameButtons_; }
  void setFrameButtons(int n) {
    frameButtons_ = juce::jlimit(0, 100, n) / 10 * 10;
    writeGlobalFile();
  }
  // Whether Set lets go once a piston has stored, so the next press recalls
  // instead of overwriting a combination by mistake (#130, #591): pistons on
  // the console, over MIDI and in the combinations window alike. Off by
  // default: Set stays down until it is pressed again.
  bool setOffAfterStore() const { return setOffAfterStore_.load(std::memory_order_relaxed); }
  void setSetOffAfterStore(bool on) {
    setOffAfterStore_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // The network the loaded organ plays through.
  OrganNetwork::Kind networkKind() const { return network_->kind(); }
  // The network for the next loads, for the A/B harness: not saved, and it
  // wins over the environment until cleared (nullopt).
  void setNetworkOverride(std::optional<OrganNetwork::Kind> kind) { networkOverride_ = kind; }
  // Silent stand-ins for every sample on the next loads (SampleLibrary::
  // setStandIns): the A/B harness needs pipe events, not audio.
  void setSampleStandIns(bool on) { samples_.setStandIns(on); }
  // Whether the player's pistons and sequencer leave the bass and melody
  // couplers alone: not stored, not recalled (PlayerCombinations). Off by
  // default. The program's, for every organ.
  bool leaveBassAndMelody() const { return leaveBassAndMelody_; }
  void setLeaveBassAndMelody(bool on) {
    const AudioLock audio(*this);
    leaveBassAndMelody_ = on;
    player_.setLeaveBassAndMelody(on);
    writeGlobalFile();
  }
  // Whether a lit piston stays lit through hand-drawn changes until another
  // piston is pressed (PlayerCombinations::keepLit, #1117). Off by default.
  // The program's, for every organ.
  bool pistonsStayLit() const { return pistonsStayLit_; }
  void setPistonsStayLit(bool on) {
    const AudioLock audio(*this);
    pistonsStayLit_ = on;
    player_.setKeepLit(on);
    writeGlobalFile();
  }
  // Whether the organ loaded has a bass or melody coupler a player moves.
  bool hasBassOrMelodyCoupler() const;
  // Whether the drawn manuals show the keys being played. Drawing them is
  // the window's largest cost while the organ is played fast; off, the
  // console neither looks at the keys nor draws them.
  // The Mixer tab's strips drawn narrow, the scale's ticks without numbers:
  // more strips in view on a large organ.
  bool narrowStrips() const { return narrowStrips_.load(std::memory_order_relaxed); }
  void setNarrowStrips(bool on) {
    narrowStrips_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // The device that last sent a note on a channel (1..16), 0 when none has
  // since the program started. The on-screen keys carry no device and leave
  // it as it was.
  int lastDeviceOnChannel(int channel) const {
    return channel >= 1 && channel <= 16 ? channelDevice_[static_cast<size_t>(channel)].load(std::memory_order_relaxed)
                                         : 0;
  }
  // What plays a keyboard, said over its drawn manual (#1285): "Great:
  // Fatar, channel 2", the device bound to it or that last played its
  // channel; "Great: channel 2" while no device has.
  juce::String keyboardSourceText(Id keyboardId) const;
  // The last note from a MIDI device that reached no manual: no keyboard is
  // set for its device and channel, here or in the default console (#942).
  // Since 0.10 a device plays only what is set for it, and a console that
  // played by the organ's own channels before is silent until it is set.
  // `count` grows by one with each such note; 0 while none has come.
  struct UnplayedNote {
    int deviceId = 0;
    int channel = 0;
    uint32_t count = 0;
  };
  UnplayedNote lastUnplayedNote() const {
    const uint32_t packed = unplayedNote_.load(std::memory_order_acquire);
    return {static_cast<int>(packed >> 8), static_cast<int>(packed & 0xFF),
            unplayedCount_.load(std::memory_order_acquire)};
  }
  // "Keystation 61 plays no manual on channel 3: set its channel in Settings
  // > MIDI", for the status line.
  juce::String unplayedNoteText(const UnplayedNote& note) const;
  bool showPlayedKeys() const { return showPlayedKeys_.load(std::memory_order_relaxed); }
  void setShowPlayedKeys(bool on) {
    showPlayedKeys_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // Whether a page smaller than half the first one fills the window in the
  // main window, as it does in a window of its own. Off as it has always
  // been: a console drawn small sat at its own size beside the first page.
  bool smallPagesFill() const { return smallPagesFill_.load(std::memory_order_relaxed); }
  // Settings > General > Display mode. Simple shows presets in place of the technical
  // settings; Standard shows the ones most players change as well, Advanced
  // every setting. A first start opens Simple; a player who had settings
  // before keeps every one in view.
  DisplayMode displayMode() const { return displayMode_.load(std::memory_order_relaxed); }
  // save false changes the view alone, for a test that must leave the
  // player's settings file as it was.
  void setDisplayMode(DisplayMode mode, bool save = true) {
    displayMode_.store(mode, std::memory_order_relaxed);
    if (save) writeGlobalFile();
  }
  bool simpleMode() const { return displayMode() == DisplayMode::Simple; }
  void setSimpleMode(bool on, bool save = true) {
    setDisplayMode(on ? DisplayMode::Simple : DisplayMode::Advanced, save);
  }
  void setSmallPagesFill(bool on) {
    smallPagesFill_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // Whether the main window's console is worked with a finger (View > Touch
  // screen): a press held still opens what a right-click opens, and a stop
  // changes as the finger lifts. Each page window and panel has its own.
  bool touchScreen() const { return touchScreen_.load(std::memory_order_relaxed); }
  void setTouchScreen(bool on) {
    touchScreen_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // Whether dialogs and the windows beside the console reopen where they
  // were left (View > Remember window positions). Off, they open centred at
  // their last size.
  bool rememberWindowPlaces() const { return rememberWindowPlaces_.load(std::memory_order_relaxed); }
  void setRememberWindowPlaces(bool on) {
    rememberWindowPlaces_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // The faster audio engine: vector runs (AVX2 on a PC, NEON on ARM) where
  // the processor has them. On by default since 0.7.11; off, the per-frame
  // path of the earlier versions plays. Takes effect at once.
  // MASTERPIECE_SIMD=0 in the environment still forces it off.
  bool fasterEngine() const { return fasterEngine_.load(); }
  // What a program that has never been told starts with.
  static bool fasterEngineByDefault() { return true; }
  void setFasterEngine(bool on) {
    fasterEngine_.store(on);
    {
      const AudioLock lock(*this);
      voices_.setSimd(on);
    }
    juce::Logger::writeToLog(juce::String("audio engine: ") +
                             (voices_.simd() == simd::Isa::None
                                  ? "per-frame"
                                  : juce::String("faster (") + simd::isaName(voices_.simd()) + ")"));
    writeGlobalFile();
  }
  // What it found on this machine: "AVX2", "NEON", or empty when the faster
  // engine cannot run here (or is off).
  juce::String fasterEngineUnit() const {
    return voices_.simd() == simd::Isa::None ? juce::String() : juce::String(simd::isaName(voices_.simd()));
  }
  // Real-time render threads, off by default while it is tried. The render
  // workers that share each block with the audio thread are ordinary threads
  // otherwise; on, each becomes real-time the way its system offers it (see
  // RealtimeThread.h), and on macOS and iOS joins the audio device's
  // workgroup. On Linux the audio thread itself too, where JUCE's ALSA
  // thread is an ordinary one. Takes effect at each thread's next share.
  bool realtimeThreads() const { return realtimeThreads_.load(); }
  void setRealtimeThreads(bool on);
  // False on Android, which gives an app none.
  static bool realtimeThreadsSupported();
  // Render on every logical processor: the audio thread and a worker on each
  // of the others, with none kept for the interface, disk streaming and the
  // system, and no ceiling of eight. On by default since 0.9.0 (#422): fewer late blocks
  // on the 4- and 8-processor machines measured. Takes effect at
  // once.
  bool everyProcessor() const { return everyProcessor_.load(); }
  void setEveryProcessor(bool on);
  // Quick sleep: a render thread with no work left sleeps at once and wakes
  // on an atomic signal (futex, WaitOnAddress, __ulock), where by default it
  // looks for work 40 us (the audio thread 150 us) first. Measured 2-20x
  // more voices on the cloud Macs, about even on Windows (perf-os runs,
  // 2026-12-06). Off by default; the performance check tries it. Takes
  // effect at once.
  bool quickSleep() const { return quickSleep_.load(); }
  void setQuickSleep(bool on);
  // Full processor speed. Linux on x86: while blocks take long and the
  // processor stays at a low clock, idle-priority threads keep it busy
  // (ClockKeeper.h). Android 13 and later: the system hears how long each
  // block takes and gives the render threads what they need (BlockHints.h).
  // On by default, for every organ. Takes effect at once.
  static bool fullClockSupported() { return ClockKeeper::supported() || BlockHints::supported(); }
  bool fullClock() const { return fullClock_.load(); }
  void setFullClock(bool on);
  bool keepingClock() const { return clockKeeper_.keeping() || blockHints_.open(); }
  // How the voices are shared among the render threads (#1422): 0 chunks of
  // 16 voices taken in turn (the engine's default), 1 fixed shares, 2 chunks
  // of 32. Which wins depends on the computer and the block size (perf-os
  // runs, 2026-12-06); the performance check finds it. Saved; takes effect
  // at once. MP_PARALLEL in the environment overrides it.
  int renderSharing() const { return renderSharing_.load(); }
  void setRenderSharing(int sharing);
  // Software prefetch of the next voices' state and samples: 0 off, or how
  // many voices ahead, four cache lines of each. Saved; takes effect at once.
  // Four ahead by default: 8-10% less mean render time on the test PC and the
  // Linux box (2026-12-08).
  int prefetchVoices() const { return prefetchVoices_.load(); }
  void setPrefetchVoices(int ahead);
  // The automatic setup plays its generated organ through the sound card, at
  // zero volume (#1685): the card and its driver are measured with the
  // engine. On by default; saved.
  bool benchThroughCard() const { return benchThroughCard_.load(); }
  void setBenchThroughCard(bool on);
  // The last performance check's best setup and voices, for the
  // diagnostics report; empty before one.
  juce::String lastPerformanceCheck() const;
  void setLastPerformanceCheck(const juce::String& text);
  // Render threads bound to processors (#1483), apart from their priority:
  // off, the system places them, on any core; on, each worker keeps to a
  // processor of its own, one on each physical core first, the fastest
  // first. Off by default, as before the choice existed. Windows and Linux;
  // takes effect at each worker's next share.
  bool bindThreads() const { return bindThreads_.load(); }
  void setBindThreads(bool on);
  static bool bindThreadsSupported();
  // The number of render threads chosen, the audio thread included, or 0 for
  // the automatic count, which follows everyProcessor() (#1483). Takes
  // effect at once.
  static constexpr int kMaxRenderThreads = 256;
  int renderThreadsChosen() const { return renderThreadsChosen_.load(); }
  void setRenderThreadsChosen(int threads);
  // The automatic count on this computer, with everyProcessor() as it is.
  int automaticRenderThreads() const;
  // How many render workers are bound to a processor now.
  static int boundWorkers();
  // Render workers Windows was asked never to slow down to save power.
  static int fullSpeedWorkers();
  // The threads that render, the audio thread included.
  int renderThreadCount() const { return voices_.renderThreads(); }
  // The automatic count of render threads for this many logical processors.
  static int autoRenderThreads(int cores, bool everyProcessor);
  // The logical processors this program may run on.
  static int usableProcessors();
  // How it is done here: "MMCSS Pro Audio", "SCHED_FIFO", "rtkit", "the
  // realtime portal", "Mach time constraint"; empty where the system gives
  // this user no real-time rights (Linux without them).
  static juce::String realtimeMethod();
  // What the system answered when it refused real-time render threads, or
  // empty.
  static juce::String realtimeRefusal();
  // How many render workers are real-time now, and how many in a workgroup.
  static int realtimeWorkers();
  // What the audio thread itself runs as, for the diagnostic report.
  juce::String audioThreadState() const;
  static int workgroupWorkers();
  void audioWorkgroupContextChanged(const juce::AudioWorkgroup& workgroup) override;
  void setCancelResetsKeyboards(bool on) {
    cancelResetsKeyboards_.store(on);
    writeGlobalFile();
  }
  // Stops and couplers moved while keys are held leave those notes as they
  // are: only the keys pressed afterwards play the new registration. Off,
  // the default, a held note gains and loses pipes as on a console with
  // electric action. For a player who changes registration on a held chord
  // the way a key switch changes a sound (GrandOrgue #1833).
  bool stopsLeaveHeldNotes() const { return stopsLeaveHeldNotes_.load(std::memory_order_relaxed); }
  void setStopsLeaveHeldNotes(bool on) {
    stopsLeaveHeldNotes_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // A sustain pedal, controller 64 on any channel, for a player directing a
  // choir: while it is down, keys let go keep sounding until it is lifted.
  // Off by default; a controller 64 learned for something else keeps doing
  // that.
  bool sustainPedal() const { return sustainPedal_.load(std::memory_order_relaxed); }
  void setSustainPedal(bool on) {
    sustainPedal_.store(on, std::memory_order_relaxed);
    writeGlobalFile();
  }
  // The noise filter for learning. A console with a failing contact sends
  // notes of a few milliseconds that nobody played, and the first of them was
  // learned in place of the key the player pressed. With this on, a key
  // counts for a learn only once it has been held a quarter second; a shorter
  // note is dropped. Controllers, program changes and system exclusive have
  // no length and are taken at once. Off by default: some consoles' pistons
  // send a note that lasts only a few milliseconds.
  static constexpr double kLearnHoldMs = 250.0;
  bool learnNoiseFilter() const { return learnNoiseFilter_.load(std::memory_order_acquire); }
  void setLearnNoiseFilter(bool on) {
    learnNoiseFilter_.store(on, std::memory_order_release);
    writeGlobalFile();
  }
  // Keep portable speakers from going to sleep (#55). A battery speaker on a
  // 3.5 mm cable switches its amplifier off after a few seconds of silence and
  // takes a second or two to wake on the next note, swallowing it. With this
  // on, a 20 Hz tone too low and too quiet to hear runs under the organ, so
  // the line is never silent. The level is the player's: how much signal
  // wakes an amplifier differs from one model to the next.
  //
  // Program-wide, in the global file. 0 means off; otherwise dBFS, -80..-40.
  void setSpeakerKeepAlive(float levelDb);
  float speakerKeepAlive() const { return keepAliveDb_.load(std::memory_order_relaxed); }
  // The master volume at each start of the program, and the most a new organ
  // starts at (D#1774). An organ with a volume of its own loads at that.
  // Program-wide, in the global file: dB, -40..0, 0 by default; -40 is
  // silence, as at the bottom of the top bar's slider.
  void setStartVolume(float db);
  float startVolume() const { return startVolumeDb_; }
  float startGain() const { return startVolumeDb_ <= -40.0f ? 0.0f : juce::Decibels::decibelsToGain(startVolumeDb_); }
  // The application at its start: the master volume to the starting volume.
  void applyStartVolume();
  void setReopenLastOrgan(bool on);
  // Whether a manual mapped from now on ignores velocity, for every organ
  // (#1426). Mappings already made keep theirs.
  bool newKeyboardsIgnoreVelocity() const { return mp::newKeyboardsIgnoreVelocity(); }
  void setNewKeyboardsIgnoreVelocity(bool on);
  // Once a day the application reads the newest version's number from the
  // project's site and offers it when it is newer (ui::checkForUpdate). On
  // unless the player turns it off, here or in the offer itself.
  bool updateCheckEnabled() const { return updateCheck_; }
  void setUpdateCheckEnabled(bool on);

  // The control API and web console (src/mp_api, protocol/control.yaml),
  // run by the standalone program. Off by default; the settings live here so
  // they are kept with the others, and the program is told when they change.
  struct RemoteSettings {
    bool enabled = false;
    int port = 8080;
    bool allowChanges = true;
    std::string token;
    // The quit and power-off commands; off by default.
    bool allowPowerOff = false;
    // The page, the API and OSC on this computer only (127.0.0.1).
    bool thisComputerOnly = false;
    // The same protocol over MIDI System Exclusive, on the MIDI inputs and
    // the console's output, as this unit number (0-126).
    bool sysex = false;
    int sysexUnit = 0;
    // And over OSC, on this UDP port.
    bool osc = false;
    int oscPort = 9000;
  };
  const RemoteSettings& remoteSettings() const { return remote_; }
  void setRemoteSettings(const RemoteSettings& s) {
    remote_ = s;
    writeGlobalFile();
    if (onRemoteSettingsChanged) onRemoteSettingsChanged();
  }
  // Set by the program that runs the server: told of a change, and asked for
  // the server's state and its addresses for the settings.
  std::function<void()> onRemoteSettingsChanged;
  std::function<juce::String()> remoteStatus;
  // Set by the program: save and quit, and with true shut the computer down.
  std::function<void(bool powerOff)> onPowerRequest;
  // Set by the program: open this organ, as the Open window does, after the
  // caller has returned (#1097).
  std::function<void(const juce::File&)> onLoadOrganRequest;

  // The ready lamp: a message on the console's MIDI output that lights a lamp
  // once an organ is loaded and playable, blinks while one loads and while a
  // quit or power-off button is held, and goes out with no organ. For a
  // console with no screen. Off by default; kept with the global settings.
  struct ReadyLamp {
    MidiSourceKind kind = MidiSourceKind::None;  // Note or ControlChange
    int channel = 1;                             // 1..16
    int number = 0;                              // the note or the controller
  };
  ReadyLamp readyLamp() const;
  void setReadyLamp(const ReadyLamp& lamp);
  // The ready lamp's own messages besides the learned one, or in its place:
  // whole MIDI messages in hex, one or several, sent when the lamp lights and
  // when it goes dark. False, keeping the messages before, when a text is not
  // whole messages. Kept with the global settings.
  bool setReadyLampMessages(const juce::String& litHex, const juce::String& darkHex);
  juce::String readyLampLitMessages() const;
  juce::String readyLampDarkMessages() const;
  // MIDI messages sent on the output when an organ loads, first of all,
  // before any stop moves or lamp lights: for a controller that needs a mode
  // set, such as a pad grid's programmer layout. Hex, one message or
  // several, system exclusive or any other; empty sends nothing. False,
  // keeping the messages before, when the text is not whole messages. Kept
  // with the global settings.
  bool setLoadMessage(const juce::String& hex);
  juce::String loadMessage() const;
  // MIDI messages sent on the output when an organ unloads: before the next
  // organ loads, and when the program quits with an organ loaded. For a relay
  // that turns the speakers off. The same hex form; kept with the global
  // settings.
  bool setUnloadMessage(const juce::String& hex);
  juce::String unloadMessage() const;
  // Sends the unload message now, when an organ is loaded and the message is
  // set. The program calls it as it quits.
  void sendUnloadMessage();
  // Every lamp the program lit goes dark, as it quits. Called once the MIDI
  // inputs are closed: a console's tab that moves with its lamp would push in
  // its stop.
  void putOutLamps();
  // Sends hex MIDI messages, in the same form, on the output now, organ
  // loaded or not: the test buttons beside the load and unload messages.
  // False when the text is not whole messages or there is no output.
  bool sendMidiNow(const juce::String& hex);
  // What the lamp shows this block: 1 lit, 0 dark.
  int readyLampState() const { return lampState_.load(std::memory_order_relaxed); }
  // The message that sets it: a note on at velocity 127 or off, a controller
  // at 127 or 0. False when the lamp is off.
  static bool readyLampMessage(const ReadyLamp& lamp, bool lit, RawMidi& out);
  // How long the program must have run before a quit or power-off button is
  // obeyed, how long it is held, and the window for two presses of a button
  // whose message has no release.
  static constexpr double kPowerArmSeconds = 120.0;
  static constexpr double kPowerHoldSeconds = 3.0;
  static constexpr double kPowerTwiceSeconds = 2.0;
  // On the message thread, from the window's timer: carries out what a MIDI
  // button asked for on the audio thread -- a temperament, a quit or a power
  // off (through onPowerRequest) -- and logs a button pressed before it was
  // armed.
  void serviceMidiRequests();
  // Why a quit or power-off button did nothing, for the status line, once (#1368);
  // empty when nothing new.
  juce::String takePowerNotice();
  // Whether a day has passed since the last check, and its time noted.
  bool updateCheckDue() const;
  void markUpdateChecked();
  // Cleared when the processor goes: for work queued on the message thread.
  std::weak_ptr<std::atomic<bool>> aliveToken() const { return alive_; }

  // Crash guard. While the guard is on, a load writes the organ into the
  // global file as "running", and only a clean exit takes it out again. An
  // entry still there at the next start means the program died with that
  // organ loading or loaded -- and reopening it automatically would crash it
  // straight away again, before the player could do anything about it. The
  // application turns the guard on; tools and tests leave it off, since they
  // never exit the way the application does.
  void setCrashGuard(bool on) { crashGuard_ = on; }
  void clearRunningOrgan();
  // Marks the loaded organ as running again, after clearRunningOrgan: a phone
  // or tablet clears the mark when the app goes to the background, where the
  // system may end it without a word, and sets it again on the way back.
  void markRunningOrgan();
  // The organ the previous session died with, read by loadGlobalDefaults.
  juce::File crashedOrgan() const { return crashedOrgan_; }
  // Takes the last session's mark out of the settings once it has been read
  // and acted on. Otherwise a session that loads nothing and does not exit
  // cleanly either (a phone ending it in the background) left it there, and
  // every later start warned about the same crash and skipped the organ.
  void forgetCrash() {
    if (crashedOrgan_.getFullPathName().isNotEmpty()) writeGlobalFile();
  }

  // The most memory an organ's samples may take, in megabytes. 0 means the
  // default, 95% of this machine's memory. A load that would pass it stops
  // cleanly and says so, rather than running the machine out of memory.
  int memoryLimitSettingMB() const { return memoryLimitMB_; }
  void setMemoryLimitMB(int mb);
  // The memory a load keeps free for the system, in megabytes; 0 means the
  // default (memoryReserveBytes, #1628).
  int memoryReserveSettingMB() const;
  void setMemoryReserveMB(int mb);
  // The most voices that sound at once: the size of the voice pool, chosen
  // by the player; 0 means the default (defaultPolyphony()). Past it a new
  // pipe takes the place of one dying away, or of the quietest. Fewer voices
  // is a thinner tutti on a full organ, more than the machine can render is
  // a glitch. A larger pool is built at once, the organ staying loaded; a smaller
  // number applies at once.
  int polyphonyLimit() const { return polyphonyLifted_ ? liftedFrom_ : polyphony_; }
  // The voices built now, which a larger choice rebuilds at once.
  int voicePoolSize() const { return voices_.poolSize(); }
  // Where a release tail ends: decibels below full scale, 0 for never. Saved
  // with the organ; -90 unless the player chose: at -80 the tails of a
  // final chord, each below it alone, ended together audibly.
  int releaseCutoffDb() const { return releaseCutoffDb_; }
  // The crossfade into a release (#1411): at least this many milliseconds,
  // 0 as the organ has it, and its curve (VoiceEngine::ReleaseCurve). Saved
  // with the organ.
  int releaseCrossfadeMinMs() const { return releaseXfadeMinMs_; }
  int releaseCrossfadeCurve() const { return releaseCurve_; }
  void setReleaseCrossfade(int minMs, int curve) {
    releaseXfadeMinMs_ = std::clamp(minMs, 0, 1000);
    releaseCurve_ = std::clamp(curve, 0, 2);
    voices_.setReleaseCrossfade(static_cast<float>(releaseXfadeMinMs_),
                                static_cast<VoiceEngine::ReleaseCurve>(releaseCurve_));
  }
  void setReleaseCutoffDb(int db) {
    releaseCutoffDb_ = db < 0 ? db : 0;
    voices_.setReleaseCutoff(releaseCutoffDb_ < 0 ? std::pow(10.0f, releaseCutoffDb_ / 20.0f) : 0.0f);
  }
  void setPolyphonyLimit(int voices);
  // The performance check measures the computer, not the player's limit:
  // while it runs the pool is as large as the memory free allows (up to
  // checkPolyphony), and the general file keeps the player's settings,
  // whatever the check tries; lifted false puts the player's pool back,
  // gives the memory back and writes what the player changed meanwhile.
  void liftPolyphonyForCheck(bool lifted);
  bool polyphonyLifted() const { return polyphonyLifted_; }
  // What this computer is given when the player has chosen nothing:
  // kVoicesPerThread for each processor thread, at least 1,536; 1,536 when
  // releases stream. Never above kMostVoicesUnasked: a larger pool is the
  // player's choice.
  int defaultPolyphony() const;
  // Below what the performance check holds in time on every computer
  // measured: 2,400 voices a thread on a Raspberry Pi 5, 4,000 on a Core
  // i7-9700, 1,650 on a Ryzen 9 7950X, which runs two threads a core.
  static constexpr int kVoicesPerThread = 1450;
  static constexpr int kMostVoicesUnasked = 65536;
  // The voices of the preset Most voices: twice the default, at least 8,192.
  int mostVoices() const { return std::clamp(2 * defaultPolyphony(), 8192, maxPolyphonySetting()); }
  // The largest pool, 285 MB, for the player who chooses it. A 24-core
  // desktop held 44,000 voices at a third of its block time.
  static constexpr int maxPolyphonySetting() { return 262144; }
  // The pool the performance check plays with: 8,192 voices a processor
  // thread, so that it ends at a late block and not at the pool, and a small
  // computer sets aside no more than the 65,536 it always did.
  static int checkPolyphony();
  int voicePool() const { return polyphony_ > 0 ? polyphony_ : defaultPolyphony(); }
  // What a pool of this many voices holds in memory with the streaming
  // choice as it stands; part of the memory limit, with the samples. Rings
  // are counted whenever anything can stream, as buildVoicePool makes them,
  // at `ringSeconds`, or at the length the next load starts from when < 0.
  int64_t voicePoolBytes(int voices, double ringSeconds = -1.0) const;
  // The shortest ring a streamed voice is given, and what a load reserves
  // for one before the disk has been timed: more is given after the load
  // only from memory that is still free.
  static constexpr double kShortestRingSeconds = 0.25;
  // The same ceiling for this session only, saved nowhere: for tools that
  // must not rewrite the player's settings.
  void overrideMemoryLimitMB(int mb) { memoryLimitOverrideMB_ = mb > 0 ? mb : 0; }
  static int defaultMemoryLimitMB();
  int64_t memoryLimitBytes() const;
  // Audible load progress: a swift tap at each 10% of a load. Off unless
  // asked. Global, never per organ: it suits the room, not the instrument.
  bool loadTicks() const { return loadTicks_.load(std::memory_order_acquire); }

  // Where the sample cache is written. A cache is as large as the organs
  // played through it, so a machine with a small fast disk and a large slow
  // one has to be told which to use. An empty file means the default place,
  // beside the other settings; setting one saves the choice at once.
  juce::File cacheDirectory() const;
  void setCacheDirectory(const juce::File& dir);
  static juce::File defaultCacheDirectory();
  // The test suite's own cache folder, set before any processor is made. The
  // cache is one file per folder, replaced as organs change, so a test organ
  // loaded through the player's folder replaced the player's cache.
  static void setCacheDirectoryForTests(const juce::File& dir);
  juce::File cacheDirectorySetting() const { return cacheDir_; }
  // Where organs opened from their archives are unpacked (definitions,
  // artwork, the archives' index): beside the sample caches when the player
  // chose a folder for them, so the program's large files go to one drive of
  // the player's choice (#1166); otherwise in the program's own folder.
  juce::File packagedRoot() const;
  // The folder for one set of archives. A set already unpacked in either
  // place stays where it is: choosing a cache folder does not walk a solid
  // archive again.
  juce::File packagedFolderFor(const juce::String& identity) const;
  // Both places, the chosen one first, for counting what is unpacked.
  juce::Array<juce::File> packagedRoots() const;
  // The open organ's sample cache, one file per organ, replaced when it is
  // rebuilt for other settings; an empty File with no organ open.
  juce::File organCacheFile() const;
  // Deletes the open organ's cache and the part of a write that stopped.
  // False while a cache is being written, or with no organ open.
  bool deleteOrganCache();
  // A folder the player keeps packages in, for a composite that plays other
  // organs' packages (#289): searched, with the folders directly in it, after
  // the organ's own folder. Empty: none. Set is written at once; use is for
  // this session only, so the tests leave the machine's settings alone.
  juce::File packageDirectory() const { return packageDir_; }
  void setPackageDirectory(const juce::File& dir);
  void usePackageDirectory(const juce::File& dir) { packageDir_ = dir; }
  // The folder settings were last exported to or imported from, where the
  // next export or import opens (#1059). Empty: none yet. Written at once.
  juce::File settingsBackupDirectory() const { return backupDir_; }
  void setSettingsBackupDirectory(const juce::File& dir);
  void setLoadTicks(bool on);
  // The language the program speaks: "" follows the system, "en" is English,
  // anything else is a code from availableLanguages(). The windows are built
  // with their words already in place, so the choice is applied once, when the
  // global file is first read. A change is saved at once and is heard at the
  // next start.
  juce::String languageSetting() const { return language_; }
  void setLanguageSetting(const juce::String& code);
  // The size of the windows' text in percent, and the font; an empty name is
  // the program's own. Read with the language; the standalone program applies
  // them, and a plugin stays at its host's size.
  int textSizeSetting() const { return textSize_; }
  void setTextSizeSetting(int percent);
  juce::String textFontSetting() const { return textFont_; }
  // The style (#1751) as the line of mp::ui::StyleParts; empty for the
  // standard one.
  juce::String styleSetting() const { return style_; }
  void setStyleSetting(const juce::String& parts);
  // The player's own styles, by name, each with its line of parts.
  const std::vector<std::pair<juce::String, juce::String>>& savedStyles() const { return savedStyles_; }
  // Keeps `parts` under `name`, in place of a style of that name.
  void saveStyle(const juce::String& name, const juce::String& parts);
  void deleteSavedStyle(const juce::String& name);
  void setTextFontSetting(const juce::String& name);
  // Session-only form of the above: flips the switch without writing the
  // global file. Headless tools use this so a measurement render never
  // carries the progress taps, and without changing the player's preference
  // behind their back.
  void setLoadTicksSession(bool on) {
    loadTicks_.store(on, std::memory_order_release);
  }
  // Remembering which organ was open must not quietly promote that organ's
  // settings to everyone's defaults, so this rewrites the file around the
  // defaults already in it rather than around the live state.
  void setLastOrgan(const juce::File& odf);
  // The folder the last organ was chosen from in Open, where the next Open
  // starts (#251). Empty, or a folder that is gone: the system's default.
  juce::File openFolder() const { return openFolder_.isDirectory() ? openFolder_ : juce::File(); }
  void setOpenFolder(const juce::File& folder);
  // Where each kind of file dialog was last used -- "ir", "midi",
  // "recording", "scala" -- so the next one starts there (#323). Empty, or
  // a folder that is gone: the system's default.
  juce::File dialogFolder(const juce::String& kind) const {
    const auto it = dialogFolders_.find(kind);
    return it != dialogFolders_.end() && it->second.isDirectory() ? it->second : juce::File();
  }
  // The folder of `picked` (a file, or a folder chosen as one).
  void rememberDialogFolder(const juce::String& kind, const juce::File& picked);
  // Raised whenever something a settings file holds is changed, so the message
  // thread can write it without the audio thread touching a disk.
  void markSettingsDirty() { settingsDirty_.store(true, std::memory_order_release); }

  // --- which stops to load (Organ settings, Stops) -----------------------
  // The stops a player has chosen to leave out of this organ, saved with it.
  // Takes effect on the next load: everything is loaded except the ranks
  // that ONLY left-out stops use, so a rank a loaded stop shares, noises and
  // pallet-wired ranks always come.
  const std::set<Id>& excludedStops() const { return excludedStops_; }
  void setExcludedStops(std::set<Id> stops) {
    excludedStops_ = std::move(stops);
    markSettingsDirty();
  }
  // The perspectives -- microphone positions -- to leave out of this organ,
  // saved with it like the stops. A set recorded from three or four places
  // holds the whole organ that many times over; leaving one out saves its
  // share of the memory and loses nothing else, where leaving out stops
  // loses stops.
  std::map<std::string, std::vector<Id>> perspectives() const { return perspectivesOf(model_); }
  const std::set<std::string>& excludedPerspectives() const { return excludedPerspectives_; }
  void setExcludedPerspectives(std::set<std::string> names) {
    excludedPerspectives_ = std::move(names);
    markSettingsDirty();
  }
  // What the last load left out, so a change can be told from what is loaded.
  const std::set<std::string>& perspectivesLeftOut() const { return perspectivesLeftOut_; }
  // Single ranks to leave out, saved with the organ like the stops (#53): the
  // finest choice, for what neither a stop nor a perspective can say -- the
  // rear ranks of a few stops only, or a set's "tremmed" copies. A rank left
  // out is left out whichever stop plays it.
  // Keep this organ playable with its installation files unmounted: its own
  // sample cache, plus a copy of its definition and console pictures, which
  // the next open uses when the originals are not there (#90). Saved with the
  // organ.
  // This organ's own say on the sample cache (#1033): as the program's
  // setting, a cache of its own whatever that says, or none. Saved with the
  // organ; it takes effect at the next load.
  enum class OrganCache { AsProgram, Own, None };
  OrganCache organCache() const { return organCache_; }
  void setOrganCache(OrganCache c) {
    organCache_ = c;
    markSettingsDirty();
  }
  // The cache an organ loads with: a portable copy needs its own, and a
  // choice made on the command line holds for the session.
  SampleLibrary::CacheMode organCacheMode() const {
    if (keepPortable_) return SampleLibrary::CacheMode::PerOrgan;
    if (cacheOverride_) return *cacheOverride_;
    if (organCache_ == OrganCache::Own) return SampleLibrary::CacheMode::PerOrgan;
    if (organCache_ == OrganCache::None) return SampleLibrary::CacheMode::Off;
    return cacheMode_;
  }
  bool keepsPortableCopy() const { return keepPortable_; }
  void setKeepPortableCopy(bool on) {
    keepPortable_ = on;
    markSettingsDirty();
  }
  // Where the copy of an organ's definition is, when one was made; an empty
  // File otherwise.
  static juce::File portableCopyFor(const juce::File& originalOdf);
  const std::set<Id>& excludedRanks() const { return excludedRanks_; }
  void setExcludedRanks(std::set<Id> ranks) {
    excludedRanks_ = std::move(ranks);
    markSettingsDirty();
  }
  // What the last load left out of those, to tell a change from what is loaded.
  const std::set<Id>& ranksLeftOut() const { return ranksLeftOut_; }
  // Single ranks held in mono (#1807), saved with the organ; each takes about
  // half its memory. Takes effect at the next load.
  const std::set<Id>& monoRanks() const { return monoRanks_; }
  void setMonoRanks(std::set<Id> ranks) {
    monoRanks_ = std::move(ranks);
    markSettingsDirty();
  }
  // The mono ranks of the last load, to tell a change from what is loaded.
  const std::set<Id>& monoRanksLoaded() const { return samples_.monoRanks(); }
  // Whether the stops, perspectives and ranks chosen, or those held in mono,
  // differ from the choice the organ was loaded with.
  bool loadChoicePending() const { return loadChoice() != loadedChoice_; }
  // Whether a stop's audio came with the last load. A left-out stop still
  // draws and records in pistons -- it simply makes no sound -- and the
  // console dims it so it is not taken for a broken one.
  bool stopLoaded(Id stopId) const { return unloadedStops_.count(stopId) == 0; }
  const std::unordered_set<Id>& unloadedSwitches() const { return unloadedSwitches_; }
  // The stop a drawn switch stands for when that stop makes no sound, and
  // why: its ranks ship no pipes in this set (a demo's locked stops), or the
  // player left it out of the load. For the console to say so.
  struct Unavailable {
    Id stopId = 0;
    bool noPipes = false;
  };
  const Unavailable* unavailableFor(Id switchId) const {
    const auto it = unavailable_.find(switchId);
    return it == unavailable_.end() ? nullptr : &it->second;
  }
  // Memory figures before a load (SampleLibrary::shapeJobs and friends):
  // the jobs from the model on the message thread, readShape() on a worker,
  // and the bytes at whatever the engine settings are now.
  std::vector<SampleLibrary::ShapeJob> sampleShapeJobs() const;
  int64_t residentBytesFor(const SampleLibrary::SampleShape& shape, bool mono = false) const {
    return samples_.residentBytes(shape, mono);
  }
  // The organ file loaded now, for loading it again.
  juce::File loadedOrganFile() const {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    return loadedOdf_;
  }
  // Whether a player can reach this stop: it has a drawstop on the console,
  // or the organ draws no console at all and the stop list is the console.
  // Sets keep machinery in stops nobody draws -- key-action noises, coupler
  // and tremulant effects -- which Organ settings lists apart.
  bool stopDrawn(Id stopId) const;
  // The samples a stop's ranks play, for adding the estimate up per stop.
  std::vector<Id> samplesOfStop(Id stopId) const;
  std::vector<Id> samplesOfRanks(const std::vector<Id>& rankIds) const;
  // Where the player keeps the combinations window on this organ, and whether
  // it was open. Per organ, because a console with its own pistons drawn
  // wants it closed and one with none wants it open. w 0 means never placed.
  // Message thread only.
  struct WindowPlace {
    int x = 0, y = 0, w = 0, h = 0;
    bool open = false;
  };
  const WindowPlace& combinationsWindowPlace() const { return combWindow_; }
  // The console pages the player keeps in windows of their own, and where:
  // a second or third screen set up once comes back the same way with the
  // organ. Per organ, like the combinations window.
  struct PagePlace {
    int page = 0;
    int x = 0, y = 0, w = 0, h = 0;
    // The console layout the window shows -- a set's portrait jambs on a
    // portrait screen -- or -1 to follow the main window's.
    int layout = -1;
    // Whether the window was without a title bar.
    bool borderless = false;
    // Whether the window is worked with a finger, as touchScreen().
    bool touch = false;
    bool operator==(const PagePlace&) const = default;
  };
  const std::vector<PagePlace>& pageWindowPlaces() const { return pageWindows_; }
  void setPageWindowPlaces(std::vector<PagePlace> places) {
    if (places == pageWindows_) return;
    pageWindows_ = std::move(places);
    markSettingsDirty();
  }
  // Audio blocks answered with silence because an organ was being loaded
  // (see EngineSuspension). For tests and diagnostics.
  uint64_t blocksSkippedForLoad() const { return blocksSkippedForLoad_.load(); }
  void setCombinationsWindowPlace(const WindowPlace& p) {
    combWindow_ = p;
    markSettingsDirty();
  }
  bool saveSettingsIfDirty();
  // The fader alone, raised from the UI on every drag and flushed on the same
  // timer as the rest. Deliberately its own flag and its own writer rather
  // than routing through markSettingsDirty()/saveSettings(): that pair
  // rewrites the whole per-organ file from the LIVE engine state, which would
  // let a Settings-dialog change the player only "kept" for the session ride
  // along on the next tick of the volume slider. This one touches nothing but
  // the "gain" line.
  void markMasterGainDirty() { masterGainDirty_.store(true, std::memory_order_release); }
  bool saveMasterGainIfDirty();
  bool saveMasterGain() const;
  // What the ORGAN asks to keep from one session to the next -- its controls
  // and switches marked RememberStateFromLastLoad: Nancy's audio-group and
  // noise levels, its "start blower on load" switch. Moving one used to be
  // written only if something else saved the file afterwards, so a level set
  // on the organ's own settings page was back at its default after a restart
  // (#53).
  //
  // Raised on any thread when a control or switch moves; written on the
  // message thread once the player has stopped for a second, so dragging a
  // slider is not a file write per frame. Like the gain, it rewrites only its
  // own lines ("control", "switch"), never the rest of the file from the live
  // state.
  void markRememberedStateMoved() {
    if (hasRememberedState_)
      // Never 0, which means "nothing waiting"; never ahead of the clock
      // either, or the wait would wrap round and read as long over.
      rememberedMovedAtMs_.store(std::max(juce::Time::getMillisecondCounter(), 1u),
                                 std::memory_order_release);
  }
  bool saveRememberedStateIfSettled(uint32_t quietMs = 1000);
  // Now, whatever the wait: on closing, and before another organ replaces
  // this one.
  bool saveRememberedStateIfPending();
  // The publisher's licence, for a set whose samples ask for one (ADR-003).
  // Masterpiece cannot check it; the player says whether they hold one that
  // lets them play the set here, once per organ, and the answer is saved
  // with it. Takes effect on the next load. Encrypted files are another
  // matter and are never loaded, whatever this says.
  bool licenceConfirmed() const { return licenceConfirmed_; }
  void setLicenceConfirmed(bool on) {
    if (licenceConfirmed_ == on) return;
    licenceConfirmed_ = on;
    markSettingsDirty();
  }
  // Who licenses the set, as its packages name them; empty when they do not.
  std::string licencePublisher() const {
    const InstallationPackage* first = nullptr;  // the lowest by number
    for (const auto& [id, pkg] : model_.packages)
      if (!pkg.supplierName.empty() && (first == nullptr || id < first->packageId)) first = &pkg;
    return first != nullptr ? first->supplierName : std::string();
  }
  // A mapping learned on the audio thread, written here.
  bool saveMidiMapIfDirty();
  // Every save that is waiting, now: before an export, so the archive holds
  // what the player sees.
  void saveEverythingPending();
  // Settings were restored or copied into the settings folder
  // (SettingsArchive.h), and what is in memory is older. Nothing is saved
  // until the next organ load has read them; the saves waiting are dropped.
  void holdSavesUntilReload();
  void releaseSaves();
  bool savesHeld() const { return writesNothing_ || holdSaves_.load(std::memory_order_acquire); }
  // An engine of the program's own beside the player's, as the automatic
  // setup's: it reads the player's settings and writes none of them, nor a
  // file or a sample cache of the organ it plays. For good.
  void writeNothing() {
    writesNothing_ = true;
    overrideCacheMode(SampleLibrary::CacheMode::Off);
  }
  // The folder the player's settings live in.
  static juce::File settingsRoot();
  bool saveMidiMap() const;
  bool loadMidiMap();

  // --- practice and session tools -------------------------------------
  // All three run inside the audio callback, because anything that has to
  // stay in time with the organ cannot live outside it.
  Metronome& metronome() { return metronome_; }
  // The metronome's tempo, beats and level, kept in the general settings when
  // its tab closes. Whether it ticks is not kept: it starts silent.
  void rememberMetronome() { writeGlobalFile(); }
  // A tempo set from a remote or the API while the tab is closed raises the
  // flag; the window's save tick then writes the general settings.
  void noteMetronomeChanged() { globalDirty_.store(true, std::memory_order_release); }
  // The output pair the click goes to (#1415), 0 the main pair: a click only
  // the player hears, in headphones on another pair. A pair the device does
  // not have plays on the main pair. Kept in the general settings.
  int metronomePair() const { return metronomePair_.load(std::memory_order_relaxed); }
  void setMetronomePair(int pair) { metronomePair_.store(pair < 0 ? 0 : pair, std::memory_order_relaxed); }
  // Where the metronome window was last put, kept with the general
  // settings; w 0 means never placed. Message thread only.
  const WindowPlace& metronomeWindowPlace() const { return metronomeWindow_; }
  void setMetronomeWindowPlace(const WindowPlace& place) { metronomeWindow_ = place; }
  MidiRecorder& recorder() { return recorder_; }
  // What a window does to the recorder, between two blocks: the audio thread
  // plays and records through it.
  template <class Edit>
  void editRecorder(Edit&& edit) {
    const AudioLock audio(*this);
    edit(recorder_);
  }
  // The score panel's playing, merged in where the recorder's is.
  ScorePlayer& scorePlayer() { return scorePlayer_; }
  // A drawn key of a manual no channel reaches, pressed or let go on screen
  // (#1319): played on that manual directly, in the next block. Message thread.
  void pressKeyDirect(Id keyboard, int note, bool on);
  // The recorder's take saved and read with the consoles it was played on,
  // by their names.
  bool saveTake(const juce::File& file);
  bool loadTake(const juce::File& file);

  // Everything played, kept (E2): off by default. A take begins with the
  // first note and ends after `silenceSeconds` with no MIDI input; the
  // archive folder is kept under `maxMegabytes` and `maxDays`.
  struct ArchiveSettings {
    bool on = false;
    int silenceSeconds = 30;
    int maxMegabytes = 500;
    int maxDays = 90;
  };
  ArchiveSettings archiveSettings() const {
    return {archiveOn_.load(std::memory_order_acquire), archiveSilence_, archiveMegabytes_, archiveDays_};
  }
  void setArchiveSettings(const ArchiveSettings& s, bool save = true);
  // Documents/Masterpiece/Recordings/Archive, or the tests' own.
  juce::File archiveFolder() const;
  void setArchiveFolderForTests(const juce::File& folder) { archiveFolder_ = folder; }
  // Message thread, from the window's timer: writes a take that has ended,
  // or the take in progress when `now`, and prunes the folder. Returns the
  // file written.
  juce::File serviceArchive(bool now = false);
  // Captures what leaves, minus the metronome. See AudioRecorder.
  AudioRecorder& audioRecorder() { return audioRecorder_; }
  // Where an audio recording goes (#1080): the folder the player chose, or
  // Documents/Masterpiece/Recordings.
  juce::File audioRecordingFolder() const {
    const juce::File chosen = dialogFolder("recording");
    return chosen != juce::File() ? chosen : recordingsFolder();
  }
  // Message thread. Starts an audio recording at once, in a file named for
  // the organ, the date and the time. Returns the file, or none when it could
  // not be opened for writing; while one runs, the one running.
  juce::File startAudioRecording();
  // What Show recordings opens (#1392): the last take, selected in its
  // folder, while it is still there; the recordings folder otherwise.
  static juce::File recordingToShow(const juce::File& lastTake, const juce::File& folder) {
    return lastTake.existsAsFile() ? lastTake : folder;
  }
  Convolver& convolver() { return convolver_; }
  // The organ's room as its settings name it, when the file could not be read
  // there: it stays named, for a drive that is back at the next load. Empty
  // for none.
  juce::String roomAway() const { return convolver_.hasImpulseResponse() ? juce::String() : roomAway_; }
  void clearRoom() {
    convolver_.clear();
    roomAway_.clear();
    markSettingsDirty();
  }

  // The peak limiter on the final output: after the master fader, before
  // the device. Off by default, and while it is off the audio thread does
  // not call it at all, so the output is what the engine made. The three
  // settings are kept in the general settings.
  bool limiterEnabled() const { return limiter_.enabled(); }
  void setLimiterEnabled(bool on);
  float limiterCeilingDb() const { return limiter_.ceilingDb(); }
  void setLimiterCeilingDb(float db);
  float limiterReleaseMs() const { return limiter_.releaseMs(); }
  void setLimiterReleaseMs(float ms);
  // The limiter itself, for a test and for a readout.
  OutputLimiter& limiter() { return limiter_; }

  // The compressor on the final output, ahead of the limiter. Off by
  // default and not called while off; never run in a plugin. Its settings
  // are kept in the general settings, on one line.
  bool compressorEnabled() const { return compressor_.enabled(); }
  void setCompressorEnabled(bool on);
  // Writes the settings after a change made on compressor() directly.
  void compressorSettingsChanged() { writeGlobalFile(); }
  OutputCompressor& compressor() { return compressor_; }
  // Sets the compressor and the limiter from one of kOutputDynamicsPresets,
  // and writes the settings once.
  void applyOutputDynamicsPreset(int index);
  // The preset the compressor and limiter hold exactly, or -1 for none.
  int outputDynamicsPreset() const;

  // Page turns for a score app (ScorePageMessage): sent on the MIDI output
  // with the next audio block, from any thread. The message is kept in the
  // global settings.
  // The score panel turns its own page with it too.
  void turnScorePage(bool forward) {
    (forward ? scorePagesForward_ : scorePagesBack_).fetch_add(1, std::memory_order_acq_rel);
    queueScoreCommand(static_cast<int>(forward ? ScoreCommandId::PageForward : ScoreCommandId::PageBack));
  }
  // The score panel's commands from a console (ScoreCommandId), from any
  // thread; the panel takes them on the message thread. How many times each
  // was given since it was last taken.
  void queueScoreCommand(int id) {
    if (id >= 1 && id <= kScoreCommandCount)
      scoreCommands_[static_cast<size_t>(id - 1)].fetch_add(1, std::memory_order_acq_rel);
  }
  int takeScoreCommand(ScoreCommandId id) {
    return scoreCommands_[static_cast<size_t>(static_cast<int>(id) - 1)].exchange(0, std::memory_order_acq_rel);
  }
  ScorePageMessage scorePageMessage() const { return unpackScorePage(scorePage_.load(std::memory_order_acquire)); }
  void setScorePageMessage(const ScorePageMessage& m);
  // How many page turns have gone out since the program started; for tests,
  // which have no MIDI output to read.
  int scorePagesTurned() const { return scorePagesTurned_.load(std::memory_order_acquire); }
  juce::MidiOutput* midiOutput() const { return midiOut_; }
  // For tests, which have no MIDI port: called with each block's outgoing
  // messages, on the audio thread. While it is set, the lamps are made as if
  // a port were open.
  std::function<void(const juce::MidiBuffer&)> outgoingProbe;
  // The console's output port, opened by name and kept in the general
  // settings: lamps, displays and key echo reach the console with any window
  // open or none, and the port opens again at the next start (Main.cpp). An
  // empty name closes it. False when no port of that name is there; the name
  // is kept for when the console is plugged in.
  bool openMidiOutput(const juce::String& name) {
    return openMidiOutputs(name.isEmpty() ? juce::StringArray() : juce::StringArray(name));
  }
  // Several consoles at once, such as two pad controllers that each light
  // their own stops (#942). A send goes to the port it names, or to every
  // port when it names none; a lamp echoed from a binding goes to the port
  // of the binding's own device, where one can be told (#1001). False when
  // a port named is not there; its name is kept, as for one.
  bool openMidiOutputs(const juce::StringArray& names);
  const juce::StringArray& midiOutputNames() const { return midiOutputNames_; }
  // Every few seconds, and when the system's list of devices changes: a port
  // the player chose opens as soon as it is there, with its lamps, and one
  // whose device is gone closes until it is back. Message thread.
  void keepMidiOutputs() {
    if (!midiOutputNames_.isEmpty()) openMidiOutputs(midiOutputNames_);
  }
  // The labels of the ports open now, in order. Message thread.
  juce::StringArray openMidiOutputLabels() const {
    juce::StringArray labels;
    for (const auto& l : outPortLabels_) labels.add(juce::String::fromUTF8(l.c_str()));
    return labels;
  }
  // Whether the output a send names is open now (outputForSend). Message thread.
  bool midiOutputOpen(const std::string& device) const {
    return outputForSend(device, outPortLabels_, outPortNames_) >= 0;
  }
  // The label of the output port that belongs to input device `deviceId`,
  // among every port the system has, open or not: the device a new send to
  // its lamps names. Empty where none can be told. Message thread.
  juce::String outputLabelForInput(int deviceId) const;
  // The input console a device's pads come from (a small keyboard, D#1726):
  // among the consoles whose names the profile's ports match, the one whose
  // output is `output`, else the only one. 0 when none can be told.
  int inputIdForDevice(const DeviceProfile& profile, const std::string& output) const;
  // For tests, which have no MIDI port: output ports by label and name with
  // no port behind them. What each is sent goes to portProbe.
  void setMidiOutputPortsForTest(const std::vector<std::pair<std::string, std::string>>& labelsAndNames);
  std::function<void(const std::string& label, const juce::MidiBuffer&)> portProbe;
  // The ports chosen, joined for display.
  juce::String midiOutputName() const { return midiOutputNames_.joinIntoString(", "); }
  // Echo switch changes to the console. Off by default: a console that echoes
  // what it just sent can latch itself into a loop. Kept in the general
  // settings.
  void setMidiFeedbackEnabled(bool on);
  bool midiFeedbackEnabled() const { return midiFeedback_; }
  // A switch moved by a message leaves out the send that repeats that message:
  // a console that lights its own lamp would be turned off by it (#797). Off
  // by default, kept in the general settings.
  void setMidiSendsHoldEcho(bool on) {
    if (midiSendsHoldEcho_ == on) return;
    midiSendsHoldEcho_ = on;
    writeGlobalFile();
  }
  bool midiSendsHoldEcho() const { return midiSendsHoldEcho_; }
  // Learn on and off (#1245) also makes the send that gives the console back
  // what it sent for the tab, so its lamp or magnet follows. Off by default:
  // a console that echoes what it receives would loop. Kept in the general
  // settings.
  void setLearnAlsoSends(bool on) {
    if (learnAlsoSends_ == on) return;
    learnAlsoSends_ = on;
    writeGlobalFile();
  }
  bool learnAlsoSends() const { return learnAlsoSends_; }
  // The stepper as levels of generals (#1246), as English consoles have it:
  // the frames read N at a time, each N a level; - and + step through the
  // generals, level up and down move N, and the digits pick a general of the
  // level. Off, the frames are GrandOrgue's sequencer, ten to a level. The
  // simple view always shows levels. Both kept in the general settings.
  bool stepperLevels() const { return stepperLevels_; }
  void setStepperLevels(bool on) {
    if (stepperLevels_ == on) return;
    stepperLevels_ = on;
    writeGlobalFile();
  }
  static constexpr int kMaxLevelSize = 10;
  int levelSize() const { return levelSize_; }
  void setLevelSize(int n) {
    n = std::clamp(n, 1, kMaxLevelSize);
    if (levelSize_ == n) return;
    levelSize_ = n;
    writeGlobalFile();
  }
  // How many frames a level holds now: the level size with levels shown,
  // ten as the sequencer has them.
  int levelStep() const { return stepperLevels_ || simpleMode() ? levelSize_ : 10; }
  // The generals of a level numbered from 0 instead of 1 (#1259): consoles
  // built for Hauptwerk label their pistons 0 to 9. Only the labels change.
  bool levelsFromZero() const { return levelsFromZero_; }
  void setLevelsFromZero(bool on) {
    if (levelsFromZero_ == on) return;
    levelsFromZero_ = on;
    writeGlobalFile();
  }
  // Sizes for a touch screen or a glance from the bench, the program's own:
  // 0 as drawn, 1 large, 2 larger. The stop list's buttons (fabiomancini67,
  // #1271) and the Combinations window's pistons (mdehn38, #1221).
  static constexpr int kMaxViewSize = 2;
  int stopListSize() const { return stopListSize_; }
  void setStopListSize(int size) {
    size = std::clamp(size, 0, kMaxViewSize);
    if (stopListSize_ == size) return;
    stopListSize_ = size;
    writeGlobalFile();
  }
  int pistonSize() const { return pistonSize_; }
  void setPistonSize(int size) {
    size = std::clamp(size, 0, kMaxViewSize);
    if (pistonSize_ == size) return;
    pistonSize_ = size;
    writeGlobalFile();
  }
  // The sequencer's frame shown as its number alone, in large bright figures
  // (fabiomancini67, #1271).
  // The expression pedals beside the stops, shown from the View menu; kept
  // for the next start and every organ.
  bool showExpressionPedals() const { return showExpressionPedals_; }
  void setShowExpressionPedals(bool on) {
    if (showExpressionPedals_ == on) return;
    showExpressionPedals_ = on;
    writeGlobalFile();
  }
  // View > Player bar: Set, the digits, the steps, General Cancel, the
  // frame and Record in a strip under the console. On by default, and kept
  // as the player leaves it.
  bool showPlayerBar() const { return showPlayerBar_; }
  void setShowPlayerBar(bool on) {
    if (showPlayerBar_ == on) return;
    showPlayerBar_ = on;
    writeGlobalFile();
  }
  // The top bar's controls in the player's order, as writeTopBar() has them;
  // empty for the standard bar.
  // The settings lock (#1843), one for the program.
  SettingsLock& settingsLock() { return settingsLock_; }
  const SettingsLock& settingsLock() const { return settingsLock_; }
  const std::string& topBar() const { return topBar_; }
  void setTopBar(const std::string& text) {
    if (topBar_ == text) return;
    topBar_ = text;
    writeGlobalFile();
  }
  // MIDI messages in from every device since the start: the MIDI light looks
  // whether it moved.
  uint32_t midiInCount() const { return midiInCount_.load(std::memory_order_relaxed); }
  // The messages themselves, for the MIDI monitor while its window shows.
  MidiWatch& midiWatch() { return midiWatch_; }
  // The open output port `i`, by its name; empty past the last.
  juce::String midiOutLabel(int i) const {
    return i >= 0 && i < static_cast<int>(outPortLabels_.size()) ? juce::String::fromUTF8(outPortLabels_[static_cast<size_t>(i)].c_str())
                                                               : juce::String();
  }
  // MIDI messages sent to an open port so far, for the other light.
  uint32_t midiOutCount() const { return midiOutCount_.load(std::memory_order_relaxed); }
  bool bigFrameNumber() const { return bigFrameNumber_; }
  void setBigFrameNumber(bool on) {
    if (bigFrameNumber_ == on) return;
    bigFrameNumber_ = on;
    writeGlobalFile();
  }
  // Ready-made registrations (#1221): PP, P, MF, F, Plein jeu and Tutti,
  // built from this organ's stop names (PlayerCombinations::
  // suggestRegistrations), stored in the generals not yet set, from the
  // first of them, each named. A general already set is never touched.
  // Returns how many were stored. Message thread.
  int fillReadyMadeGenerals();

  // The player's crescendo (#1221), on an organ with no crescendo of its own:
  // a pedal under Expression, steps kept with the combinations
  // (PlayerCombinations::moveCrescendo). GrandOrgue sets count on
  // GrandOrgue's crescendo and declare none, so they get this one.
  // The pedal's control, or 0 when the organ has its own crescendo.
  static constexpr Id kPlayerCrescendoId = 2140000001;
  Id playerCrescendoControl() const { return playerCrescendo_; }
  int playerCrescendoStep() const { return player_.crescendoStep(); }
  bool playerCrescendoStepSet(int step) const { return player_.crescendoSet(step); }
  // Moves the pedal to a step, as a player would, firing the registration.
  void gotoCrescendoStep(int step);
  // What is drawn, into a step; and a step back to unused.
  bool storeCrescendoStep(int step);
  void clearCrescendoStep(int step);
  // The ready-made registrations spread over the 32 steps, from PP to Tutti,
  // when none is set yet. False when some step is set or the organ offers
  // nothing to grade. Message thread.
  bool fillCrescendoSteps();
  // The values the echo sends (#1185). A pad grid takes a Note On's velocity
  // as a colour: lit in one colour, dark in a dimmer one. `lit` 1..127, 127
  // by default; `dark` 0..127, or -1 for a Note Off, the default. A
  // controller sends the same values, a Note Off's as 0. Kept in the general
  // settings.
  void setMidiFeedbackValues(int lit, int dark);
  int midiFeedbackLit() const { return midiFeedbackOn_.load(std::memory_order_relaxed); }
  int midiFeedbackDark() const { return midiFeedbackOff_.load(std::memory_order_relaxed); }

  // Console LCD panels. Configured by the player, because the framing belongs
  // to their hardware and not to the organ — see LcdPanel.h.
  LcdPanels& lcdPanels() { return lcd_; }
  // The console display as the player set it up on the Display tab, kept in
  // the general settings: what a line shows is the box's item number, 1 for
  // blank to 8 for the combination set. The display follows the organ with
  // any window open or none (the main window pumps it).
  struct LcdSetup {
    bool on = false;
    int displayNumber = 0;
    int width = 32;
    juce::String prefix = "7D";
    std::array<int, 4> lines{2, 3, 4, 7};  // organ, temperament, pitch, crescendo
    // The Hauptwerk message's colour byte: 0 off, 1 white, 2 red, 3 green,
    // 4 yellow, 5 blue, 6 magenta, 7 cyan (#1656).
    int colour = 1;
  };
  const LcdSetup& lcdSetup() const { return lcdSetup_; }
  void setLcdSetup(const LcdSetup& setup);
  // What the panels are showing. Shared with the settings preview rather than
  // reassembled there: a preview that computes its own idea of the state will
  // eventually disagree with the hardware, and then it is worse than none.
  // The stepper's place, short: "L3 G2", "L3 -", "Frame 012".
  std::string combinationText() const;
  // The level and the general ("L3", "G2"; "-" for a level chosen with no
  // general pressed yet) while the stepper works in levels; both empty
  // otherwise. A divisional leaves them as they are (#1655).
  std::pair<std::string, std::string> combinationParts() const;
  LcdState lcdState() const;
  // Where the crescendo stands, 0 at rest: the organ's own, or the player's
  // on an organ without one. -1 when there is none to show (#1724).
  int crescendoStepShown() const;
  // The control the crescendo pedal moves: the organ's own, or the player's;
  // 0 with neither.
  Id crescendoPedalControl() const;
  // The organ's own crescendo, or 0; and the player's on organs that have
  // one too, from the next load (D#1812).
  Id organCrescendoControl() const { return organCrescendo_; }
  bool playersCrescendoAlways() const { return playersCrescendoAlways_; }
  void setPlayersCrescendoAlways(bool on);
  // A glow round every stop, coupler and tremulant that is on, on the
  // console's pictures.
  bool stopGlow() const { return stopGlow_; }
  void setStopGlow(bool on);
  // The master volume a step up (1) or down (-1), from a button (#1810): the
  // step and the levels it stops at, in dB. Any thread.
  void stepMasterVolume(int direction);
  float volumeStep() const { return volumeStepDb_.load(std::memory_order_relaxed); }
  float volumeLow() const { return volumeLowDb_.load(std::memory_order_relaxed); }
  float volumeHigh() const { return volumeHighDb_.load(std::memory_order_relaxed); }
  void setVolumeButtons(float stepDb, float lowDb, float highDb);

  // --- the mixer -------------------------------------------------------
  // Whose configuration this is: the player's, not the organ's. No sample set
  // declares a routing object at all (see MixerConfig.h).
  // --- voicing ---------------------------------------------------------
  // The player's per-rank and per-pipe adjustments. Two slots plus a live
  // flag, because voicing is done by comparing a change against what was
  // there before; from memory the comparison always flatters whichever was
  // heard last.
  // --- favourites ------------------------------------------------------
  // Numbered slots a player can reach without a file dialog. GLOBAL, not per
  // organ: the whole point is to get to a different organ, so storing them
  // inside the organ you are leaving would be useless.
  Favourites& favourites() { return favourites_; }
  const Favourites& favourites() const { return favourites_; }
  // One list for every instance on the computer, the program and each plugin
  // (#1486): the global file holds it. Read again when another instance has
  // written the file since this one last read or wrote it; true when the
  // file changed.
  bool refreshFavourites() const;
  // The favourites as they stand, written to the global file.
  bool saveFavourites() { return writeGlobalFile(); }
  // How the Open window shows the organs; kept in the global file.
  FavouriteSort favouriteSort() const { return favouriteSort_; }
  void setFavouriteSort(FavouriteSort sort) {
    favouriteSort_ = sort;
    writeGlobalFile();
  }
  // Put the organ now loaded on a slot, or on the first free one when slot is
  // 0. Returns the slot used, or 0 when the bank is full or nothing is loaded.
  int addCurrentOrganToFavourites(int slot = 0);
  // Quitting with an organ on no slot (#1286): offered once per organ, the
  // answer kept, so a player who said no is not asked again. False when it is
  // a favourite already, the bank is full, nothing is loaded, or it was
  // offered before.
  bool shouldOfferFavourite() const;
  void markFavouriteOffered();
  // The tab the player last chose for the organ loaded, by its name: a page,
  // a panel or the score. Opened again on the next load (#1271).
  juce::String lastTab() const {
    const auto it = lastTabs_.find(loadedOrganFile().getFullPathName().toStdString());
    return it == lastTabs_.end() ? juce::String() : juce::String::fromUTF8(it->second.c_str());
  }
  void setLastTab(const juce::String& name) {
    const auto organ = loadedOrganFile().getFullPathName().toStdString();
    if (organ.empty()) return;
    auto& kept = lastTabs_[organ];
    if (kept == name.toStdString()) return;
    kept = name.toStdString();
    writeGlobalFile();
  }
  // The organ's pages the player took off the tab strip, by name (#1293):
  // the View menu still lists them, and choosing one puts its tab back.
  bool tabHidden(const juce::String& name) const {
    const auto it = hiddenTabs_.find(loadedOrganFile().getFullPathName().toStdString());
    return it != hiddenTabs_.end() && it->second.count(name.toStdString()) != 0;
  }
  void setTabHidden(const juce::String& name, bool hidden) {
    const auto organ = loadedOrganFile().getFullPathName().toStdString();
    if (organ.empty()) return;
    auto& set = hiddenTabs_[organ];
    const bool changed = hidden ? set.insert(name.toStdString()).second : set.erase(name.toStdString()) != 0;
    if (changed) writeGlobalFile();
  }

  // The organ's voicing EQ (Organ settings, Voicing EQ): off unless the
  // player turns it on for this organ. Applied at once; saved with the organ.
  const VoicingEqSettings& voicingEq() const { return voicingEqSettings_; }
  void setVoicingEq(const VoicingEqSettings& s) {
    voicingEqSettings_ = s;
    voicingEq_.configure(s, sampleRate_);
    ++voicingEqChanges_;
  }
  // Moves on with every change, so a panel open on it can follow a preset
  // recalled from MIDI.
  int voicingEqChanges() const { return voicingEqChanges_; }
  // Edited on the Organ EQ tab (#1259): the organ's own EQ from then on,
  // saved as its other settings are. A score's registration recalling an EQ
  // does not call this.
  void voicingEqEdited() {
    organOwnsEq_ = true;
    markSettingsDirty();
  }
  // The organ's sound after the voicing EQ and before the room, for the
  // Equalizer tab's spectrum. Fed only while a window has it open.
  SpectrumTap& spectrum() { return spectrum_; }
  // Every organ starts from the default EQ -- the speakers and the room are
  // the same whatever is played -- until one is saved for it. Saved for the
  // organ, the EQ is its own, On box included, whatever it is.
  bool saveVoicingEqForOrgan();
  // The EQ as it is now, for every organ that has none of its own.
  bool saveVoicingEqAsDefault();
  // This organ back to the default EQ, its own one forgotten.
  bool resetVoicingEqToDefault();
  const VoicingEqSettings& defaultVoicingEq() const { return defaultEq_; }
  // The EQ of every organ with none of its own; heard at once on one of them.
  void setDefaultVoicingEq(const VoicingEqSettings& s) {
    defaultEq_ = s;
    if (!organOwnsEq_) setVoicingEq(s);
  }
  bool organHasOwnEq() const { return organOwnsEq_; }
  bool organHasOwnVoicingEq() const { return organOwnsEq_; }

  // The attack's emphasis (Organ settings, Voicing EQ): each pipe begins
  // `db` louder, or softer when negative, and comes to its own level in a
  // straight line over `ms`. 0 dB is off, and then no voice does anything
  // for it. Saved with the organ; heard from the next note.
  float attackDb() const { return attackDb_.load(std::memory_order_relaxed); }
  int attackMs() const { return attackMs_.load(std::memory_order_relaxed); }
  void setAttack(float db, int ms) {
    attackDb_.store(juce::jlimit(-12.0f, 12.0f, db), std::memory_order_relaxed);
    attackMs_.store(juce::jlimit(5, 300, ms), std::memory_order_relaxed);
    markSettingsDirty();
  }

  // The EQ's presets, program-wide: ten of the program's and the player's own
  // (VoicingEqPresets.h). Recalling one sets the EQ at once and turns it on,
  // as moving the sliders does; Save for this organ and Save for all organs
  // keep it as before. Each has an id that never changes, for MIDI and for any
  // control from outside.
  const VoicingEqPresets& voicingEqPresets() const { return eqPresets_; }

  // Live levels (LiveLevels.h): a fader for each rank and each division of
  // the organ loaded, both in id order as the control API lists them, and
  // one for each output pair. 0..127, 127 as voiced; all at full after a
  // load. Set from any thread; ignored while an organ loads.
  int liveRankLevel(int index) const { return liveLevels_.rank(index); }
  int liveDivisionLevel(int index) const { return liveLevels_.division(index); }
  int livePairLevel(int index) const { return liveLevels_.pair(index); }
  // Each fader moved is kept (#1197): an output's with the machine's
  // outputs, the others with the organ, saved on the next flush.
  void setLiveRankLevel(int index, int value) {
    if (organLoading()) return;
    liveLevels_.setRank(index, value);
    liveLevelsDirty_.store(true, std::memory_order_release);
  }
  void setLiveDivisionLevel(int index, int value) {
    if (organLoading()) return;
    liveLevels_.setDivision(index, value);
    liveLevelsDirty_.store(true, std::memory_order_release);
  }
  void setLivePairLevel(int index, int value) {
    if (organLoading()) return;
    liveLevels_.setPair(index, value);
    livePairsDirty_.store(true, std::memory_order_release);
  }
  int liveRankCount() const { return liveLevels_.rankCount(); }
  int liveDivisionCount() const { return liveLevels_.divisionCount(); }
  // A fader for each perspective, or each windchest group on a GrandOrgue
  // set, in perspectives() order; none on an organ recorded from one place.
  // MIDI names one by its place from 1.
  int liveGroupLevel(int index) const { return liveLevels_.group(index); }
  void setLiveGroupLevel(int index, int value) {
    if (organLoading()) return;
    liveLevels_.setGroup(index, value);
    liveLevelsDirty_.store(true, std::memory_order_release);
  }
  int liveGroupCount() const { return liveLevels_.groupCount(); }
  // Mixes: sets of ranks the player names, each with a fader on the mixer,
  // kept with the organ. A mix's id is its slot from 1 to
  // LiveLevels::kMaxMixes, so a knob learned for it stays on it when another
  // is removed. A rank is in one mix at most: the first that names it.
  struct RankMix {
    int id = 0;
    std::string name;
    std::vector<Id> ranks;
  };
  const std::vector<RankMix>& rankMixes() const { return rankMixes_; }
  void setRankMixes(std::vector<RankMix> mixes);
  int liveMixLevel(int index) const { return liveLevels_.mix(index); }
  void setLiveMixLevel(int index, int value) {
    if (organLoading()) return;
    liveLevels_.setMix(index, value);
    liveLevelsDirty_.store(true, std::memory_order_release);
  }
  int liveMixOfRank(int rankIndex) const { return liveLevels_.rankMix(rankIndex); }
  const std::vector<std::string>& liveGroupNames() const { return liveGroupNames_; }
  int liveGroupOfRank(int rankIndex) const { return liveLevels_.rankGroup(rankIndex); }
  // The division a rank's fader sits under, by those lists' indices; -1 for none.
  int liveDivisionOfRank(int rankIndex) const { return liveLevels_.rankDivision(rankIndex); }
  // Mute and solo on the mixer's strips (LiveLevels::setMuted). Not saved:
  // every organ starts with none, as its faders start at full.
  bool liveMuted(LiveLevels::Strip s, int index) const { return liveLevels_.muted(s, index); }
  bool liveSoloed(LiveLevels::Strip s, int index) const { return liveLevels_.soloed(s, index); }
  void setLiveMuted(LiveLevels::Strip s, int index, bool on) {
    if (!organLoading()) liveLevels_.setMuted(s, index, on);
  }
  void setLiveSoloed(LiveLevels::Strip s, int index, bool on) {
    if (!organLoading()) liveLevels_.setSoloed(s, index, on);
  }
  // The strips' meters, on while the mixer shows them. Off, the engine
  // measures nothing. A rank's, division's or group's level is the power sum
  // of the peaks of the pipes under it, after every fader, before the swell
  // boxes and the room; a pair's is the peak of its own signal, after its
  // swell boxes and its room, before the master volume. Linear, 1 is full
  // scale; a reading about four times a second.
  void setStripMeters(bool on) { stripMeters_.store(on, std::memory_order_relaxed); }
  float stripLevel(LiveLevels::Strip s, int index) const {
    if (organLoading() || index < 0 || index >= liveLevels_.count(s)) return 0.0f;
    const size_t at = stripOffset(s) + static_cast<size_t>(index);
    return at < stripLevelCount_ ? stripLevels_[at].load(std::memory_order_relaxed) : 0.0f;
  }
  // A rank's or a division's place in those lists; -1 for none.
  int liveRankIndexOf(Id rankId) const {
    const auto it = liveRankIndex_.find(rankId);
    return it == liveRankIndex_.end() ? -1 : it->second;
  }
  int liveDivisionIndexOf(Id divisionId) const {
    const auto it = liveDivisionIndex_.find(divisionId);
    return it == liveDivisionIndex_.end() ? -1 : it->second;
  }
  bool recallVoicingEqPreset(int id);
  bool recallVoicingEqPresetNamed(const juce::String& name);
  // The next (1) or the one before (-1); returns the id recalled, or 0.
  int stepVoicingEqPreset(int step);
  // The preset the EQ is now, or 0 when it is none of them or it is off.
  int currentVoicingEqPreset() const;
  // The last one recalled or saved, which Update, Rename and Delete act on.
  int lastVoicingEqPreset() const { return lastEqPreset_; }
  // The player's own: a new one from the EQ as it is now (returns its id),
  // the EQ as it is now stored into one, a new name, or gone. The program's
  // ten cannot be changed.
  int saveVoicingEqPreset(const juce::String& name);
  bool updateVoicingEqPreset(int id);
  bool renameVoicingEqPreset(int id, const juce::String& name);
  // A copy of any preset as one of the player's, the one last chosen after.
  // Returns its id, 0 when there is no such preset.
  int duplicateVoicingEqPreset(int id);
  bool deleteVoicingEqPreset(int id);
  // A preset a MIDI button asked for, collected on the message thread: an id,
  // -1 for the next, -2 for the one before, or 0 when none is waiting. Reading
  // takes it.
  int takeVoicingEqPresetRequest() { return pendingEqPreset_.exchange(0, std::memory_order_acq_rel); }

  // Voicing from the console (#637): what Organ settings > Voicing has
  // chosen, a rank or one pipe of it (pipe 0 for the whole rank). The MIDI
  // steps and the test note act on it. Message thread.
  void setVoicingTarget(Id rankId, Id pipeId);
  // The same for several ranks, a stop's or a chest's, and for one side of
  // the chest (#848): the steps move every rank or pipe it reaches, and the
  // test note sounds every rank of it. Message thread.
  void setVoicingTarget(const VoicingTarget& target);
  VoicingTarget voicingTarget() const {
    const juce::ScopedLock lock(getCallbackLock());
    return voicingTarget_;
  }
  // The first rank chosen, and the pipe when one pipe is chosen.
  Id voicingRank() const { return voicingRank_.load(std::memory_order_acquire); }
  Id voicingPipe() const { return voicingPipe_.load(std::memory_order_acquire); }
  // A step a MIDI button asked for, collected on the message thread: one of
  // the four Voicing kinds, or None. Reading takes it.
  MidiTargetKind takeVoicingStep() {
    return static_cast<MidiTargetKind>(pendingVoicingStep_.exchange(0, std::memory_order_acq_rel));
  }
  // One step of level (0.5 dB) or tuning (1 cent) on the voicing target,
  // within the Voicing tab's ranges; a test note sounding plays again with
  // it. False when no rank is chosen. Message thread.
  bool applyVoicingStep(MidiTargetKind kind);
  // Counts every change applyVoicingStep makes, so the Voicing tab can show
  // it.
  uint32_t voicingSteps() const { return voicingSteps_.load(std::memory_order_acquire); }
  // The test note: while on, a key on any channel sounds the voicing
  // target's ranks alone at that key. Another key moves it there, so the
  // neighbouring pipes can be compared one after another, and the same key
  // again stops it. The organ plays nothing else meanwhile. Turned off, a
  // test note sounding stops.
  void setTestNote(bool on) {
    testNoteOn_.store(on, std::memory_order_release);
    testNoteRestart_.store(true, std::memory_order_release);
  }
  // The key the test note sounds at, or -1.
  int testNoteKey() const { return testNoteKey_.load(std::memory_order_acquire); }
  // The last key pressed, on any keyboard, from MIDI or the screen, and a
  // count that moves with every press, so the same key twice is seen twice.
  // The Voicing tab's "Keys choose the note" follows it (#1188). -1 before
  // any key.
  int lastKeyPressed() const { return lastKey_.load(std::memory_order_acquire); }
  uint32_t keysPressed() const { return keysPressed_.load(std::memory_order_acquire); }
  // Plays the test note again, so a change to the voicing is heard.
  void restartTestNote() { testNoteRestart_.store(true, std::memory_order_release); }
  // After a pipe's or a rank's level in the voicing has changed: the pipes
  // sounding take the new level, in a short fade, without being played
  // again (#765). Message thread.
  // Also saved with the organ on the next flush, with no button to press
  // (#1188).
  void voicingChanged() {
    voicingChanged_.store(true, std::memory_order_release);
    markSettingsDirty();
  }

  VoicingAB& voicing() { return voicing_; }
  // Changes the voicing in use. Each pipe that starts reads it on the audio
  // thread, so the sound is held off meanwhile. Message thread.
  template <typename Edit>
  void editVoicing(Edit&& edit) {
    const AudioLock audio(*this);
    edit(voicing_);
  }
  // One rank's voicing given to others (#1390): its rank values, and each
  // pipe's to the pipe on the same key (copyRankVoicing). Message thread.
  void copyRankVoicingTo(Id from, const std::vector<Id>& to);
  // After the voicing's EQ has changed -- a rank's or a division's
  // brightness or bass, a swap of A and B, a reset: hands it to the audio
  // (RankEq.h). Message thread.
  void applyVoicingEq() {
    {
      const AudioLock audio(*this);
      pushVoicingEq();
    }
    // A swap or a reset moves the levels too.
    voicingChanged();
  }
  const VoicingAB& voicing() const { return voicing_; }

  MixerConfig& mixer() { return mixer_; }
  const MixerConfig& mixer() const { return mixer_; }
  // Rebuild the dense bus indexing after the config changes. Must be called
  // before the next block, and never from the audio thread.
  void refreshMixerBuses();
  // Load or drop each bus's impulse response to match the config. Slow (it
  // reads and re-plans), so it is called when the mixer changes, never per
  // block, and never from the audio thread.
  void refreshBusReverbs();
  int mixBusCount() const { return static_cast<int>(mixBusOrder_.size()); }
  BusId mixBusAt(int denseIndex) const {
    return denseIndex >= 0 && denseIndex < static_cast<int>(mixBusOrder_.size())
               ? mixBusOrder_[static_cast<size_t>(denseIndex)]
               : BusId{0};
  }
  // Capture each mixer bus separately as the normal callback runs.
  //
  // A hook rather than a second render path: the per-bus signal has to come
  // from the same voices, the same wind and the same shades as the audio
  // anyone actually hears, and a parallel path would drift from it. When set,
  // each bus is rendered into its own buffer AND summed into the output as
  // usual, so nothing about the callback changes.
  //
  // What lands here is PRE-convolver and pre-master-fader: it is the bus
  // signal, which is where a per-bus IR will eventually sit. Caller owns the
  // buffers and must size them to the block; pass nullptr to stop capturing.
  // Message thread only, and not while audio is running.
  void setMixBusCapture(std::vector<juce::AudioBuffer<float>>* perBus) {
    mixBusCapture_ = perBus;
  }
  // Gathers what the panels show and queues whatever changed. Call from the
  // MESSAGE thread, on a timer: it builds strings, which has no business on
  // the audio thread, and nothing a panel shows moves faster than a person
  // can read it anyway. Returns how many messages were queued.
  int pumpLcdPanels();
  // A System Exclusive message to the console's output, sent with the next
  // audio block as the LCD lines are. Dropped when no output is open.
  void sendSysexOut(std::vector<uint8_t> bytes);
  // Whole MIDI messages of any kind to the console's output, the same way: the
  // MIDI window's test buttons, which light a lamp to check its colour. With
  // a device, to that output alone, at once (MidiSend::device).
  void sendMidiNow(const std::vector<uint8_t>& bytes, const std::string& device = {});
  // Re-sends every line regardless, for a console plugged in mid-session and
  // for the settings page's test button.
  int refreshLcdPanels();
  // Blanks every display at once, for the program's way out (#1656): a
  // display keeps showing what it was sent after the program has gone.
  void clearLcdPanels();

  // Virtual LCD panels (#1649), for testing a console's displays without the
  // hardware. While the window shows, the display messages go out as if a
  // console were wired, and each Hauptwerk LCD message Masterpiece sends to
  // its MIDI output lands here too: the audio thread writes, the window takes.
  struct DisplayLine {
    int id = 0;
    int colour = 1;    // 0 off, 1 white, 2 red, 3 green, 4 yellow, 5 blue, 6 magenta, 7 cyan
    std::string text;  // 32 characters, two lines of 16
  };
  // On: every display line goes out again, for the panels to start full.
  void setVirtualDisplays(bool on);
  bool virtualDisplays() const { return virtualDisplays_.load(std::memory_order_relaxed); }
  // The LCD messages sent since the last call, oldest first. Message thread.
  std::vector<DisplayLine> takeDisplayLines();
  // The panels' display numbers, kept with the organ.
  const std::vector<int>& virtualPanels() const { return virtualPanels_; }
  void setVirtualPanels(std::vector<int> ids);
  // One Hauptwerk LCD message read back: any prefix, then 01, the id's low
  // and high 7 bits, the colour and 32 characters.
  static bool readLcdMessage(const uint8_t* data, int size, DisplayLine& out);

  // --- memory / streaming ----------------------------------------------
  // How much of each sample is preloaded. The head is a MINIMUM: it is always
  // extended to cover the sustain loop, because a sample whose loop is missing
  // does not sustain. 0 loads whole files.
  // Whether the program couplers are offered: the ones the player asks
  // for, between the manuals at 16', 8' and 4'. Off by default; when on,
  // they are real switches and everything else works with them.
  // A Loading choice kept for this session takes the new value too, or the
  // next load of this organ would put the old one back.
  void setProgramCouplers(bool on) {
    programCouplers_ = on;
    if (sessionLoading_) sessionLoading_->programCouplers = on;
  }
  bool programCouplers() const { return programCouplers_; }
  // The bass and melody couplers alone (#1242), without the pair and
  // octave couplers: off by default, saved with the organ, applied at its
  // load as the extras are.
  void setBassCouplers(bool on) {
    bassCouplers_ = on;
    if (sessionLoading_) sessionLoading_->bassCouplers = on;
  }
  bool bassCouplers() const { return bassCouplers_; }
  // The bass couplers' range (#1242): the lowest key held passes them only
  // at or below this note; 0 for the whole keyboard. Saved with the organ.
  int bassCouplerTop() const { return bassTop_.load(std::memory_order_relaxed); }
  void setBassCouplerTop(int midiNote) { bassTop_.store(juce::jlimit(0, 127, midiNote), std::memory_order_relaxed); }
  // A GrandOrgue set's tremulant pitch and swell filter (#833), chosen on
  // the same tab: off by default, saved with the organ, applied at its load
  // (OdfLoader::Options).
  void setGrandOrgueTremulantPitch(bool on) {
    goTremulantPitch_ = on;
    if (sessionLoading_) sessionLoading_->goTremulantPitch = on;
  }
  bool grandOrgueTremulantPitch() const { return goTremulantPitch_; }
  // The rate of a modelled tremulant (D#1780), one that Masterpiece makes
  // itself, set by the player and saved with the organ: heard at once, on
  // the notes sounding too. Message thread.
  static constexpr double kMinTremulantHz = 1.0, kMaxTremulantHz = 10.0;
  // Those that reach a pipe, in the order of their names.
  std::vector<Id> modelledTremulants() const;
  double tremulantRate(Id id) const;          // as it plays while drawn
  double originalTremulantRate(Id id) const;  // as the definition states it
  bool tremulantRateSet(Id id) const { return tremulantRates_.count(id) != 0; }
  void setTremulantRate(Id id, double hz);
  void resetTremulantRate(Id id);
  void setGrandOrgueSwellFilter(bool on) {
    goSwellFilter_ = on;
    if (sessionLoading_) sessionLoading_->goSwellFilter = on;
  }
  bool grandOrgueSwellFilter() const { return goSwellFilter_; }
  // The organ loaded is a GrandOrgue definition.
  bool grandOrgueSet() const { return grandOrgueSet_; }
  // The program couplers this organ has, in the order they were numbered.
  const std::vector<CouplerMatrix::ProgramCoupler>& programCouplerList() const {
    return programCouplersList_;
  }

  void setPreloadHeadFrames(int64_t frames) {
    preloadHead_ = frames;
  }
  int64_t preloadHeadFrames() const { return preloadHead_; }

  // The resident sample format, which is the other half of the memory
  // question and the larger half: the preload head decides how much of each
  // file is held, this decides what a held frame costs. Int16 halves it.
  // Applies to the next load, not the one already resident.
  void setSampleStorage(SampleStorage s) {
    samples_.setStorage(s);
  }
  SampleStorage sampleStorage() const { return samples_.storage(); }

  // Keys named here are ignored when a settings file is read, so a value the
  // player stated explicitly is not quietly replaced by a stored one.
  //
  // The order of a load makes this necessary rather than merely tidy: the
  // command line is applied at startup, and loadSettingsFor() runs inside
  // loadOrgan(), so without this the file always wins and the flag looks
  // broken rather than overridden.
  void overrideSetting(const juce::String& key) {
    overridden_.addIfNotAlreadyThere(key);
  }
  bool isOverridden(const juce::String& key) const {
    return overridden_.contains(key);
  }

  // Fold a stereo set to one channel while loading. Halves everything, and
  // gives up the recording's stereo image to do it. Applies to the next load.
  void setLoadMono(bool on) { samples_.setLoadMono(on); }
  // Which releases are loaded, and how long each is kept: at the next load.
  SampleLibrary::ReleaseChoice releaseChoice() const { return samples_.releaseChoice(); }
  void setReleaseChoice(SampleLibrary::ReleaseChoice c) { samples_.setReleaseChoice(c); }
  int releaseMaxMs() const { return samples_.releaseMaxMs(); }
  void setReleaseMaxMs(int ms) { samples_.setReleaseMaxMs(ms); }
  bool loadMono() const { return samples_.loadMono(); }
  // The pedal and the noises in mono, the manuals in stereo: at the next load.
  void setMonoPedal(bool on) { monoPedal_ = on; }
  bool monoPedal() const { return monoPedal_; }
  static std::set<Id> pedalAndNoiseRanks(const OrganModel& model);
  // The shortest release of each pipe, cut where it has died away.
  void setShortReleases(bool on) { samples_.setShortReleases(on); }
  bool shortReleases() const { return samples_.shortReleases(); }
  // Hold the samples compressed, losslessly: about half the memory, decoded
  // as they play. Applies to the next load.
  void setCodeSamples(bool on) { samples_.setCodeSamples(on); }
  bool codeSamples() const { return samples_.codeSamples(); }
  // How hard: Light is the least work at decode, Max the least memory.
  void setCodeLevel(SplitRiceLevel level) { samples_.setCodeLevel(level); }
  SplitRiceLevel codeLevel() const { return samples_.codeLevel(); }
  // The lossy level over it (#1477): None keeps every count.
  void setCodeLossy(LossyLevel lossy) { samples_.setCodeLossy(lossy); }
  LossyLevel codeLossy() const { return samples_.codeLossy(); }

  // --- sparse loading -----------------------------------------------------
  // How many notes of a rank are loaded: 1 for every note, 2 for every second
  // note, 3 for every third, 4 for half by the sides of the organ
  // (kSparseSides). A note that is not loaded plays its nearest
  // loaded neighbour's samples, retuned to its own pitch, so the samples it
  // would have played are never read.
  //
  // Saved with the organ, and it takes effect at the next load.
  void setSparseEvery(int every) {
    const int v = every < 1 ? 1 : (every > 4 ? 4 : every);
    if (v == sparseEvery_) return;
    sparseEvery_ = v;
    samples_.setSparseEvery(v);
    markSettingsDirty();
  }
  int sparseEvery() const { return sparseEvery_; }

  // The sample cache: a previous load of this organ at these settings, kept
  // so the next one is a read instead of twelve thousand decodes. One per
  // organ by default, so every organ played loads quickly the second time
  // (#1033); an organ can opt out in its own settings.
  //
  // One choice for the whole program, kept the moment it is made: it is
  // about the player's disk, and the same disk holds every organ's cache.
  void setCacheMode(SampleLibrary::CacheMode m) {
    cacheMode_ = m;
    cacheOverride_.reset();
    samples_.setCacheMode(m);
    writeGlobalFile();
  }
  // From the command line: this session only, and never written.
  void overrideCacheMode(SampleLibrary::CacheMode m) {
    cacheOverride_ = m;
    samples_.setCacheMode(m);
  }
  SampleLibrary::CacheMode cacheMode() const { return cacheOverride_.value_or(cacheMode_); }
  int64_t cacheBytesRead() const { return samples_.cacheBytesRead(); }
  int64_t cacheBytesWritten() const { return samples_.cacheBytesWritten(); }
  bool cacheWriting() const { return samples_.cacheWriting(); }
  double cacheWriteFraction() const { return samples_.cacheWriteFraction(); }
  int64_t cacheBytesDone() const { return samples_.cacheBytesDone(); }
  int64_t cacheBytesTotal() const { return samples_.cacheBytesTotal(); }
  SampleLibrary::CacheFailure cacheWriteFailure() const { return samples_.cacheWriteFailure(); }
  // When the sample cache of a new load is written. Off (the default): the
  // load writes it before the organ can be played, as GrandOrgue does, and
  // nothing competes with the sound. On: the organ plays at once and the
  // cache is written whenever nothing sounds.
  bool cacheWhilePlaying() const { return cacheWhilePlaying_.load(); }
  void setCacheWhilePlaying(bool on) {
    cacheWhilePlaying_.store(on);
    writeGlobalFile();
  }
  // The organ played while its samples load from the cache (LoadingOrder.h):
  // which pipes come in first, and how far the rest has got. Off, the organ
  // opens with every sample in memory: the default. On, the voices come
  // before the load, and the automatic limit is on until it is done.
  bool playWhileLoading() const { return playWhileLoading_.load(); }
  // Off for the tests, which play faster than the clock right after a load.
  void compressEarlierCache(const juce::File& odf);
  // The load moves the organ's cache from an earlier version to Adaptive
  // compression, and the new cache is being written.
  bool migratesCache() const { return loadProgress_.migratingCache.load(std::memory_order_relaxed); }
  static void setPlayWhileLoadingForTests(bool on) { playsWhileLoading_.store(on); }
  void setPlayWhileLoading(bool on) {
    playWhileLoading_.store(on);
    writeGlobalFile();
  }
  // The memory full before all are in: the most wanted stay, and a pipe left
  // on the disk is read when a key asks for it. Off, the load stops there.
  bool keepMostUsed() const { return keepMostUsed_.load(); }
  void setKeepMostUsed(bool on) {
    keepMostUsed_.store(on);
    writeGlobalFile();
  }
  LoadFirst loadFirst() const { return static_cast<LoadFirst>(loadFirst_.load()); }
  void setLoadFirst(LoadFirst first) {
    loadFirst_.store(static_cast<int>(first));
    writeGlobalFile();
  }
  // The pipes played are counted for Load first; off, nothing is written.
  bool countPlayed() const { return countPlayed_.load(); }
  void setCountPlayed(bool on) {
    countPlayed_.store(on);
    writeGlobalFile();
  }
  // The console glows over the stops whose pipes are in, while others load.
  bool showLoadedStops() const { return showLoadedStops_.load(); }
  void setShowLoadedStops(bool on) {
    showLoadedStops_.store(on);
    writeGlobalFile();
  }
  // How much of each stop is in memory, 0 to 1, by the switch that draws it.
  // Message thread, while samplesFilling() has some to come.
  std::unordered_map<Id, float> loadedShareOfStops() const;
  // The samples still to come are left out: their pipes stay silent.
  void stopLoadingSamples() { samples_.finishFill(true); }
  SampleLibrary::Filling samplesFilling() const { return samples_.filling(); }
  SampleLibrary::Filling samplesLeftOnDisk() const { return samples_.leftOnDisk(); }
  bool samplesOutOfMemory() const { return samples_.fillOutOfMemory(); }
  bool samplesFillFailed() const { return samples_.fillFailed(); }
  void finishLoadingSamples() { samples_.finishFill(false); }
  // What is still to come waits while `on`, for a test.
  void holdSampleFill(bool on) { samples_.holdFill(on); }
  // The record of the pipes played, one file an organ: written as the program
  // goes, at most once a minute unless `now`.
  void savePlayedPipes(bool now);
  // The records of every organ, this session's strikes included, deleted.
  void forgetPlayedPipes();
  int playedPipesKnown() const { return static_cast<int>(played_.pipes().size()); }
  // Samples retuned at load (BakeResampler.h): each sample is resampled once,
  // with a long filter, to the pitch its pipe plays at -- the temperament,
  // the organ's pitch, the pipe's own tuning -- and to the device's rate, and
  // a voice then plays its frames with no interpolation: cleaner than any
  // interpolation while it plays, and a third of its cost. A pitch that moves
  // while the pipe sounds is still interpolated, and so is every pipe after a
  // change of temperament or pitch until the organ is loaded again. Takes
  // effect at the next load. On unless the settings file turns it off.
  bool tuneAtLoad() const { return tuneAtLoad_.load(); }
  void setTuneAtLoad(bool on) {
    tuneAtLoad_.store(on);
    writeGlobalFile();
  }
  // How many samples the organ loaded holds retuned.
  size_t retunedSamples() const { return samples_.bakedCount(); }
  // How many hold their pipe's voicing shelf and harmonic level (#1749).
  size_t shelvedSamples() const { return samples_.shelvedCount(); }
  // The player chose, in the load window, to open the organ without waiting
  // for its cache: the write is stopped and the next load reads the samples.
  void skipCacheSave() { skipCacheSave_.store(true); }
  // Whether a choice that decides what the sample cache holds differs from
  // the one the loaded organ was loaded with: closing Organ settings then
  // asks to rebuild the cache and load the organ again.
  bool cacheChoicesChangedSinceLoad() const {
    return !cacheChoicesAtLoad_.empty() && cacheChoices() != cacheChoicesAtLoad_;
  }

  // Convert sample data to this rate while loading; 0 keeps each file's own.
  // A 96 kHz set on a 48 kHz device is otherwise held at twice the size and
  // resampled once per voice. Applies to the next load.
  void setLoadSampleRate(double hz) { samples_.setLoadSampleRate(hz); }
  double loadSampleRate() const { return samples_.loadSampleRate(); }

  // Voices rendered at the samples' rate when the device runs at twice that
  // rate, each bus raised once to the device's rate before its effects
  // (#1591). On by default; off keeps the voices at the device's rate. Takes
  // effect at the next prepareToPlay, and at the next load for samples
  // retuned at load. Active only while every sample held has half the
  // device's rate: a device whose rate changes after the load, to one the
  // samples no longer halve, plays the voices at the device's rate until the
  // next load.
  void setNativeRate(bool on) { nativeRate_ = on; }
  // Whether silent boxes and outputs are left out (kQuietSeconds). On; off
  // for tests, to compare the sound.
  void setSkipQuiet(bool on) { skipQuiet_.store(on); }
  // The outputs left out of the last block, for tests.
  int quietOutputs() const {
    return skipNow_ ? static_cast<int>(std::count(pairIdle_.begin(), pairIdle_.end(), uint8_t{1})) : 0;
  }
  bool nativeRate() const { return nativeRate_; }
  bool nativeRateActive() const { return nativeActive_; }
  // The rate the voices render at, and the output frames the path adds.
  double voiceRate() const { return engineRate_ > 0.0 ? engineRate_ : sampleRate_; }
  int nativeRateLatency() const { return nativeLatency_; }

  // Stream release tails from disk instead of holding them. Releases are
  // several seconds each, played once, straight through — the only samples in
  // an organ that stream well. Applies to the next load. See SampleLibrary.
  void setStreamReleases(bool on) {
    samples_.setStreamReleases(on);
  }
  bool streamReleases() const { return samples_.streamReleases(); }
  // Frames of a streamed release that stay resident, and how far ahead of each
  // voice the streamer runs.
  void setStreamHeadFrames(int64_t f) {
    samples_.setStreamHeadFrames(f);
  }
  // Or that share of each release, in percent; 0 is the fixed head alone.
  void setStreamHeadPercent(int percent) {
    samples_.setStreamHeadPercent(percent);
    markSettingsDirty();
  }
  int streamHeadPercent() const { return samples_.streamHeadPercent(); }
  // The release buffer: how much of each streamed release a voice holds
  // ahead of where it plays, in seconds, as chosen on the Loading tab and
  // kept with the organ. 0, Automatic, leaves it to each load, which sizes
  // it from timed reads of the organ's own files. Applied at the next load.
  void setReleaseBufferSeconds(double s) {
    releaseBufferSeconds_ = s > 0.0 ? s : 0.0;
    markSettingsDirty();
  }
  double releaseBufferSeconds() const { return releaseBufferSeconds_; }
  // A fixed length from now on, for measurements.
  void setStreamSeconds(double s) {
    releaseBufferSeconds_ = s > 0.0 ? s : 0.0;
    voices_.setStreamSeconds(s);
  }
  // The length the voice pool's rings have now.
  double streamSeconds() const { return voices_.streamSeconds(); }
  // Zero unless the disk could not keep up, in which case a release went
  // silent partway and the player deserves to know.
  int64_t streamUnderruns() const { return voices_.streamUnderruns(); }
  // Reads of streamed releases from the disk since the pool was made.
  int64_t streamReads() const { return voices_.streamReads(); }
  // Voices reading a streamed release right now.
  int64_t streamingVoices() const { return voices_.streamingVoices(); }
  // --log-releases: record every key release, and describe the ones recorded
  // since the last call, one line each. Message thread.
  // Also writes the lines to the log, a few times a second, while it is on;
  // from the command line or from General settings. Message thread.
  void setReleaseLogging(bool on);
  bool releaseLogging() const { return releaseLog_ != nullptr; }
  // Releases start in phase with their attack where the set asks for it.
  // Off only to measure against.
  void setReleasePhaseAlign(bool on) { voices_.setReleasePhaseAlign(on); }
  // GrandOrgue's release techniques (VoiceEngine): each off unless switched on.
  void setReleaseAlignTable(bool on) { voices_.setReleaseAlignTable(on); }
  // A note let go early: its release as recorded, scaled to the time the note
  // was held, or faded as well, the room not yet full.
  enum class ShortNoteRelease { Recorded, Scaled, Faded };
  void setShortNoteRelease(ShortNoteRelease r) {
    shortNoteRelease_ = r;
    voices_.setReleaseShortNoteGain(r != ShortNoteRelease::Recorded);
    voices_.setReleaseStaccatoFade(r == ShortNoteRelease::Faded);
  }
  ShortNoteRelease shortNoteRelease() const { return shortNoteRelease_; }
  // Release tail length (#1747): each release fades out over this many
  // milliseconds while the organ plays, 50 to 5000 (#1783); 0 plays it to its end.
  static constexpr int kReleaseTailMinMs = 50, kReleaseTailMaxMs = 5000;
  void setReleaseTailMs(int ms) {
    voices_.setReleaseTailMs(ms > 0 ? std::clamp(ms, kReleaseTailMinMs, kReleaseTailMaxMs) : 0);
  }
  int releaseTailMs() const { return voices_.releaseTailMs(); }

  // A learned pedal's ends, from where it is now: a console whose swell shoe
  // only sends 55..127 still has to close the box (#90). Returns the value
  // taken, or -1 when the control is not mapped or nothing has arrived yet.
  int setControlPedalEnd(Id controlId, bool open) {
    return setPedalEnd(MidiTargetKind::ContinuousControl, controlId, open);
  }
  bool resetControlPedalRange(Id controlId) {
    return setPedalRange(MidiTargetKind::ContinuousControl, controlId, 0, 127);
  }
  // The same for anything a pedal or a knob moves, a volume fader among them:
  // a pedal whose top sends 91 left the fader at -11.3 dB. A range typed in
  // runs from the value sent closed to the value sent open, the larger first
  // for a pedal that counts down. False when the two are the same or the
  // target is not mapped.
  int setPedalEnd(MidiTargetKind kind, Id targetId, bool open);
  bool setPedalRange(MidiTargetKind kind, Id targetId, int closedAt, int openAt);
  // The player's console mappings, kept for every organ (stepper, generals,
  // setter, page and tuning buttons).
  static juce::File consoleMidiFile();
  void applyConsoleMidi();
  // The value a controller last sent; -1 before it has sent any.
  int lastControllerValue(const MidiSource& source) const;
  std::vector<std::string> takeReleaseLog();

  // How the audio blocks keep time. A block that takes longer than the audio
  // it produces (its size over the sample rate) is late, and a late block is
  // a glitch the player hears. Counted on the audio thread, read anywhere;
  // reading takes the worst block since the last read.
  struct AudioLoad {
    int64_t blocks = 0;
    int64_t late = 0;
    double worstPercent = 0.0;  // the slowest block, as a share of its time
  };
  AudioLoad takeAudioLoad();

  // Settings > Diagnostics, disk streaming and latency (#1455): what the
  // streamer and the audio blocks have done since the engine was prepared,
  // as lines for the report. `outputLatency` is the device's, in samples;
  // -1 when there is no device.
  juce::StringArray streamLatencyReport(int outputLatency) const;
  // The render time of every block, in thousandths of the block's time.
  Spread<10, 400>::Summary blockTiming() const { return blockPermille_.summary(); }
  // A .zip for a bug report: the report, then every file in `files` under
  // its own name. Files over 8 MB are left out. True when it was written.
  static bool writeDiagnosticsZip(const juce::File& zip, const juce::String& report,
                                  const juce::Array<juce::File>& files);

  // Where the organ was loaded from — the console needs it to resolve artwork
  // out of the same installation packages the audio comes from.
  const std::string& organRootDir() const { return organRootDir_; }
  // More folders laid out as an organ's root is, for the console images the
  // root does not hold: a package found away from the organ brings its images
  // from there. In the order to look; empty for an organ kept in one place.
  const std::vector<std::string>& artworkRoots() const { return artworkRoots_; }

  // Where this organ's OrganInstallationPackages lives, when the definition's
  // own path does not lead there -- a folder linked in from another tree, for
  // instance. Empty means work it out from the path, which is the usual case.
  // Set before loading; saved with the organ's other settings.
  juce::File organRootOverride() const { return organRootOverride_; }

  // The folders this machine keeps sample libraries in: anything holding an
  // OrganInstallationPackages directory. A definition whose own path leads
  // nowhere near its audio -- both standard folders linked to unrelated
  // drives, which is what a Hauptwerk installation reorganised by hand looks
  // like -- is found by asking each of these whether it holds the packages
  // the definition names. Seeded with the standard location, added to by
  // every load that works, and saved with the other machine-wide settings.
  const std::vector<juce::File>& sampleLibraries() const { return libraries_; }
  void rememberSampleLibrary(const juce::File& root);

  // The organs folder (#1024): where File > Install organ puts organs, laid
  // out as a Hauptwerk installation is. The player's choice, on any drive;
  // by default Masterpiece/Organs in the Documents folder. Setting it saves
  // the choice at once.
  juce::File organsFolder() const;
  void setOrgansFolder(const juce::File& dir);
  static juce::File defaultOrgansFolder();
  // Whether the player has said where organs go: chosen a folder, or kept
  // the one offered at the first install. Until then the installer asks
  // before it writes anything (#1245). Kept with the global settings.
  bool organsFolderConfirmed() const { return organsFolderConfirmed_; }
  void confirmOrgansFolder() {
    organsFolderConfirmed_ = true;
    writeGlobalFile();
  }
  // The organs installed here and in every known library, as definition
  // files: what the Open window lists under Installed.
  juce::Array<juce::File> installedOrgans() const;
  // What to call an organ by its definition's file, where it gives no name of
  // its own. Never a key: those keep the file's name as it always was.
  static juce::String organTitle(const juce::File& odf);
  void setOrganRootOverride(const juce::File& dir) { organRootOverride_ = dir; }
  // The next loads list the definition's fields nothing read, in
  // LoadResult::diagnostics.unreadFields. For mp-render --check.
  void setReportUnreadFields(bool on) { reportUnreadFields_ = on; }

  // Where the engine gets sample audio. Injected rather than owned, so the
  // preloaded and streaming backing stores share one voice path (ADR-004) and
  // tests can hand it a synthesised tone.
  void setSampleProvider(SampleProvider provider) {
    voices_.setSampleProvider(std::move(provider));
  }
  const EngineStats& voiceStats() const { return voices_.stats(); }
  // The voice pool, read-only: the trace harness lists the pipes speaking.
  const VoiceEngine& voiceEngine() const { return voices_; }

  // Runtime DSP toggles (ADR-005). DSP always ships; this is how a slow
  // machine turns it off without a rebuild.
  void setEngineSwitch(const EngineSwitch& sw) {
    {
      const AudioLock audio(*this);
      graph_.engineSwitch = sw;
      pushVoicingEq();
    }
    mirrorSimpleWavParameter();
  }
  const EngineSwitch& engineSwitch() const { return graph_.engineSwitch; }

  // The Loading tab's choices, kept for this session and this organ when the
  // Organ settings window closes without saving them (#90). Every load reads
  // the organ's settings file first, so without this the load that follows
  // the window put the old choices back: "Smallest" chosen, window closed,
  // and the organ loaded at full size. Loading another organ drops them.
  void keepLoadingChoiceForSession();

private:
  // Render each enclosure bus, filter it with its own shades, and sum into
  // `buffer`. One filter per enclosure, prepared at prepareToPlay; nothing is
  // allocated here.
  void renderBuses(juce::AudioBuffer<float>& buffer);
  // One block of at most maxBlock_ frames, the meters' step around it.
  void renderMixBuses(juce::AudioBuffer<float>& output, int outCh, int numFrames);
  // Sound one load-progress tap when a 10% threshold passes and render any
  // tap in flight. Audio thread only, after the recorder: taps are a
  // monitoring aid, not the performance.
  void maybeLoadTick(juce::AudioBuffer<float>& buffer);
  void renderOneMixBus(juce::AudioBuffer<float>& dest, int mixBusFilter);
  // Which bus a pipe belongs to: its enclosure's index, or the unenclosed bus.
  int busForPipe(Id pipeId) const;
  // Which MIXER bus a pipe of this rank speaks through, as a dense index into
  // the per-bus buffers rather than a BusId (ids run to 1024; the buffers are
  // only as many as the player actually configured). Resolved at note-on
  // because a group allocation depends on the key. -1: a speaker group with
  // no outputs, whose ranks stay silent.
  int mixBusForPipe(Id rankId, int midiNote);
  // By rank: each rank's place among the ranks sent to its speaker group, in
  // id order, so the group's pairs take its ranks in turn. Worked out under
  // the audio lock whenever the routes or the groups change.
  std::unordered_map<Id, int> rankPlaceInGroup_;
  // Each rank's stop family (rankFamilies), the salt of every speaker group
  // method, so one key of one stop sounds from one member.
  std::unordered_map<Id, int> rankFamily_;
  // The speaker groups with only the outputs there are, as a note picks one:
  // an output that was removed keeps its place in the player's group.
  std::vector<BusGroup> groupsHere_;
  void placeRanksInGroups();
  // A default destination whose output or group is gone goes back to output 1.
  void keepDefaultDestination();
  // The machine's mixer: outputs, rooms, bass, speaker groups and the default
  // destination. Written to the global file on the next flush after a change;
  // an organ file's copy is read only while the machine has none.
  static bool isMixerKey(const juce::String& key);
  juce::String mixerLines() const;
  void markMixerDirty() {
    mixerInGlobal_ = true;
    mixerDirty_.store(true, std::memory_order_release);
    settingsDirty_.store(true, std::memory_order_release);
  }
  std::atomic<bool> mixerDirty_{false};
  // The general file's lines are the whole mixer. They only fill it in, and
  // one refresh follows them all.
  void readMixerLines(const std::vector<std::pair<juce::String, juce::String>>& lines);
  bool mixerReading_ = false;
  // The faders kept (#1197): the organ's by id, read from its file before
  // the faders are set up and put on them after; the outputs' by place, kept
  // across organs and in the machine's file. Only faders not at full.
  std::atomic<bool> liveLevelsDirty_{false}, livePairsDirty_{false};
  std::unordered_map<Id, int> savedRankLevels_, savedDivisionLevels_;
  std::unordered_map<int, int> savedGroupLevels_, savedMixLevels_, savedPairLevels_;
  void applySavedLiveLevels();
  bool mixerInGlobal_ = false;
  std::vector<RankMix> rankMixes_;
  // Each id once and each rank once, then into the live levels.
  void keepRankMixes(std::vector<RankMix> mixes);
  // The mixes into the live levels, by the ranks' places there.
  void applyRankMixes();
  // Turn incoming MIDI into voice starts and stops. Runs on the audio thread,
  // so it must not allocate: the pipe list it walks is preallocated scratch.
  void buildVoicePool(int blockFrames);
  void startRenderThreads(int blockFrames);
  void handleMidi(const juce::MidiBuffer& midi, int numSamples);
  // Resampling ratio for one pipe playing one recorded sample: the pitch we
  // want over the pitch the file actually holds.
  // `layer` is needed as well as the pipe because detuning is declared per
  // layer: the control that drives it and the Hz it moves per control unit
  // both live there.
  // Decide what each sample file holds, after loading and before playing.
  // Obeys the set's Pitch_SpecificationMethodCode; writes the answer into
  // both the sample registry and the pipework's own copies.
  void resolveSamplePitches();
  double playbackRatioFor(const Pipe& pipe, const SampleRef& sample,
                          const PipeLayer& layer) const;
  // What a pipe must sound at, in the mode the organ plays in: at the
  // original instrument's own pitch, or at a tempered pitch from the
  // keyboard. `originalPitch` says whether the original pitch may be used:
  // a pipe that plays a neighbour's samples needs both pipes measured the
  // same way, and the mode needs both of them to say what they sounded at.
  // `atRest`: with the detune knobs where the organ has them, for the samples
  // tuned at load, when no knob of this organ stands anywhere yet.
  double pipeTargetHzFor(const Pipe& pipe, const PipeLayer& layer, bool originalPitch, bool atRest = false) const;
  // The pipe whose samples this one plays, when it plays a neighbour's
  // because its own were left out of the load. Null when it plays its own.
  const Pipe* borrowedNeighbour(const Pipe& pipe) const;
  // The pipes by id, for the sparse loading. Built at load, read on the
  // audio thread.
  void buildPipeIndex();
  // The sparse loading, worked out and put into the model: the pipes that are
  // not kept take a neighbour's layers, and the samples they would have
  // played are then read by nobody.
  void applySparseLoadingToModel();

  // Where this layer's detuning currently stands. Zero unless the organ
  // declares detuning AND a player has asked for some — and zero flat out
  // under simpleWavOnly, which is the switch a slow machine relies on.
  // The arithmetic itself is detunedTargetHz(), which is JUCE-free and
  // therefore testable without an organ.
  int detuneControlValue(const PipeLayer& layer) const {
    if (graph_.engineSwitch.simpleWavOnly || layer.pitchControlId == 0)
      return 0;
    return net().value(layer.pitchControlId);
  }

  double detuneAtRest(const PipeLayer& layer) const {
    const auto it = model_.continuousControls.find(layer.pitchControlId);
    return it == model_.continuousControls.end() ? detuneCentre(layer) : it->second.defaultValue;
  }

  // The middle of that control's travel, which is where "no detuning" sits.
  double detuneCentre(const PipeLayer& layer) const {
    const auto it = model_.continuousControls.find(layer.pitchControlId);
    if (it == model_.continuousControls.end()) return 0.0;
    return (it->second.minValue + it->second.maxValue) / 2.0;
  }
  // A key press on one of the organ's playable keyboards. The channel decides
  // which keyboard, and the key-flow graph decides which divisions it reaches
  // — a coupler is nothing more than an edge of that graph.
  void startNote(int channel, int midiNote, int velocity);
  // One press of a key, as held until its release (noteKey, mappedNoteKey).
  using PressId = int64_t;
  // A key of a channel the player's rows claim, down or (velocity 0) up: it
  // plays on every manual whose row takes it, and lets go of what it played
  // on any other.
  void playMappedKey(int deviceId, int channel, int note, int velocity);
  // Every press this key of a console made lets go, whichever manual and note
  // it played, apart from the `keep` ones at `playing`. The rows, the channel
  // or the transposer may have changed since the press.
  void letGoOfKey(int deviceId, int channel, int note, int velocity, const PressId* playing = nullptr,
                  size_t keep = 0);
  // Nothing held any more, by a hand or by the pedal: Panic, a load, the
  // engine stopping. The drawn keys come up, and what the manuals send their
  // keys to hears the release.
  void forgetHeldKeys();
  // The keys' own switches open, in the network the processor plays itself.
  void releaseKeySwitches();
  // The manual a channel plays: the player's own row for it first, whichever
  // console the row names.
  Id keyboardOnChannel(int channel) const;
  // Debounce on a manual (#565). A contact's first message plays at once.
  // What it sends within the time after waits, and plays when the time is
  // over if the key then stands the other way. Whether this one plays now.
  bool contactPlays(int deviceId, int channel, int note, int velocity);
  void playSettledContacts();
  // The same, with the manual already decided. A mapped rig names it outright;
  // an unmapped one derives it from the channel.
  // `playedNote` is the key as played on that manual, before transposition;
  // -1 when it is `midiNote` itself. It is what the drawn manual lights.
  void startNoteOnKeyboard(Id keyboard, PressId noteKeyId, int midiNote,
                           int velocity, int playedNote = -1);
  void stopNoteByKey(PressId noteKeyId, int velocity);
  // A key let go: held over while the sustain pedal is down, released
  // otherwise. Audio thread.
  void keyUp(PressId noteKeyId, int velocity);
  // The pedal down or up; up releases every key it held over.
  void setSustainDown(bool down);
  // Notes are held per (device, channel, key): two manuals playing the same
  // key are two separate presses and one release must not silence both.
  static PressId noteKey(int device, int channel, int midiNote) {
    return onDevice(device, (channel << 8) | (midiNote & 0xff));
  }
  // A press the player's mapping sent to a manual: held per (device, channel,
  // manual, key), apart from the keys above. One channel can reach several manuals,
  // and one manual can hear several channels; a release lets go only of what
  // its own channel pressed. Keyed on the manual alone, a Grand Orgue still
  // bound to the channel the Positif took let go of its held key when the
  // same key was let go on the Positif (#1124). Keyed with no device, two
  // MIDI keyboards on one channel that both reach a manual let go of each
  // other's key there.
  static PressId mappedNoteKey(int device, int channel, Id keyboard, int midiNote) {
    return onDevice(device, (1 << 29) | ((channel & 0x1f) << 24) |
                                ((static_cast<int>(keyboard) & 0xffff) << 8) | (midiNote & 0xff));
  }
  static PressId onDevice(int device, int key) {
    return static_cast<PressId>((static_cast<uint64_t>(static_cast<uint32_t>(device)) << 32) |
                                static_cast<uint32_t>(key));
  }
  // Recall or capture the combination this switch fires, if it fires one.
  // Returns true when the switch was a piston, so the caller knows it has
  // already been dealt with.
  bool firePiston(Id switchId);
  // Turns Set off after a piston has stored, when the player asked for that.
  void afterPistonStore();
  // Recall a combination, or capture into it when the setter is held. Shared
  // by the pistons and the sequencer, so a frame the sequencer lands on
  // behaves exactly like the same piston pressed by hand.
  void fireCombination(Id combinationId);
  // Fire every noise rank wired to this switch. `engaged` picks the direction:
  // a drawstop makes one sound going in and a different one coming out.
  void triggerNoiseFor(Id switchId, bool engaged);

  OrganModel model_;
  CouplerMatrix couplers_;
  CombinationSystem combinations_;
  // Scratch for a recall, so pressing a piston on the audio thread does not
  // allocate. A general on a large organ moves a few hundred switches.
  std::vector<CombinationSystem::Change> recallScratch_;
  // The organ's own setter switch, if it has one, so holding it turns a
  // recall into a capture exactly as the console does.
  Id setterSwitchId_ = 0;
  // The console buttons wired to the player's own functions by their
  // assignment code alone, with their code.
  std::unordered_map<Id, int> consoleFunctions_;
  bool fireConsoleFunction(Id switchId);
  std::atomic<bool> combinationsDirty_{false};
  std::atomic<bool> settingsDirty_{false};
  std::atomic<bool> midiMapDirty_{false};
  std::atomic<bool> masterGainDirty_{false};
  std::atomic<bool> holdSaves_{false};
  bool writesNothing_ = false;
  void dropUnsaved();
  // The console file's buttons are in midiMap_: an organ load puts them there.
  std::atomic<bool> consoleMidiRead_{false};
  // Shoe positions that move switches: the crescendo, the blower, enclosure
  // noises. Needs the previous position, because each row is a crossing.
  PlayerCombinations player_;
  mutable std::vector<PlayerCombinations::Division> playedRows_;
  mutable bool playedRowsValid_ = false;
  Id organCrescendo_ = 0;
  bool playersCrescendoAlways_ = false;
  bool stopGlow_ = false;
  std::atomic<float> volumeStepDb_{1.0f}, volumeLowDb_{-40.0f}, volumeHighDb_{24.0f};
  GainGlide masterGlide_;
  Id playerCrescendo_ = 0;  // kPlayerCrescendoId when the organ has no crescendo
  // Sized at load, like recallScratch_: a piston pressed on the audio thread
  // must not allocate.
  std::vector<PlayerCombinations::Change> playerScratch_;
  // The switches and stops a player's registration is made of, each with its
  // division (PlayerCombinations::kEveryDivision for one in several). Moving
  // one by hand unlights the general and that division's divisional.
  std::unordered_map<Id, Id> registrationSwitches_;
  std::unordered_map<Id, Id> registrationStops_;
  // True while a piston applies its registration, so the switches it moves do
  // not count as the player moving them.
  bool applyingPistons_ = false;
  // Show scope and Set scope (D#1653), and the registration Show scope
  // keeps, one flag per player element.
  std::atomic<bool> showScope_{false};
  std::atomic<bool> scopeArmed_{false};
  std::atomic<int> shownScope_{0};
  std::vector<char> scopeKept_;
  std::atomic<bool> pedalCoupled_{false};
  // The general cancel's lamp: lit for this many samples more after a press,
  // so a console lamp or display can follow the button (#1058).
  std::atomic<int> cancelLampSamples_{0};
  // An empty piston that leaves the stops in place lights for a quarter of a
  // second, then the pistons lit before it light again (#1692).
  int emptyLampSamples_ = 0;
  PlayerCombinations::LitState litBeforeEmpty_;
  void flashEmptyPiston();
  std::atomic<bool> globalDirty_{false};
  CoupledDivisions coupledDivisions_;
  std::atomic<Id> pedalManual_{0};
  // The Pedal's divisional that goes with this one, while coupled; 0 for none.
  Id coupledPedalFor(Id divisionId) const {
    const CoupledDivisions cd = coupledDivisions();
    return pedalCoupled_.load() && cd.valid() && divisionId == cd.manual ? cd.pedal : 0;
  }
  // Read and written under the callback lock: the audio thread reads them
  // as a MIDI piston fires.
  std::array<std::pair<Id, Id>, kMaxDivisionLinks> divisionLinks_{};
  int divisionLinkCount_ = 0;
  // The divisions whose divisionals go with this one's: the coupled Pedal
  // and every linked division, each once. Fills `out`, returns the count.
  using DivisionFollowers = std::array<Id, kMaxDivisionLinks + 1>;
  int followersOf(Id divisionId, DivisionFollowers& out) const;
  void resetPlayerCombinations();
  void applyPlayerChanges();
  bool playerElementEngaged(const PlayerCombinations::Element& e) const;
  Id waitingKnobFor(Id stopId) const;
  std::string combinationFileText() const;
  // The wind system. Advanced once per block on the audio thread, so its
  // tables are sized at load and it never allocates here.
  WindSolver wind_;
  // One entry per modelled windchest, in the solver's own order, handed to the
  // voice engine each block. Voices carry an index into it.
  std::vector<VoiceEngine::WindMod> windMods_;
  std::vector<Id> windOrder_;
  // Compartments that report their pressure to a continuous control, and
  // which control: the console's wind gauges hang off these.
  std::vector<std::pair<Id, Id>> windGauges_;
  // Parallel to windGauges_: the reading change that wakes the control graph.
  std::vector<double> windGaugeWake_;
  // Moving reservoir boards and their extension output controls (#812).
  std::vector<std::pair<Id, Id>> windBoards_;
  std::unordered_map<Id, int> windIndexOf_;
  // Which windchest each pipe stands on, resolved at load so a note-on does
  // not search for it.
  std::unordered_map<Id, int> pipeWindIndex_;
  // What a note-on reads of a pipe's place, every table's answer together, by
  // Pipe::startIndex; empty while a table is being rebuilt. See
  // buildPipeStarts().
  struct PipeStart {
    int busIndex = 0;
    int windIndex = -1;
    int tremIndex = -1;
    double tremAmpDepthDb = 0.0;
    double tremPitchDepthPct = 0.0;
    Id pipeId = 0;
    // How often it was struck, for the order of the next load. Counted by
    // the audio thread, read by the message thread.
    struct Struck {
      std::atomic<uint32_t> n{0};
      Struck() = default;
      Struck(const Struck& o) : n(o.n.load(std::memory_order_relaxed)) {}
      Struck& operator=(const Struck& o) {
        n.store(o.n.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
      }
    } struck;
  };
  std::vector<PipeStart> pipeStarts_;
  void clearPipeStarts();
  PipeStart findPipeStart(const Pipe& pipe) const;
  void buildPipeStarts();
  // The pipes by id, resolved at load like the wind chests: a pipe that plays
  // a neighbour's samples has to find that neighbour when it sounds, and a
  // note-on must not search.
  std::unordered_map<Id, const Pipe*> pipeById_;
  // Each pipe's rank, for the voicing of a pipe already sounding.
  std::unordered_map<Id, Id> rankOfPipe_;
  // Set by a change to the voicing; the next block hands the new levels to
  // the pipes sounding (#765).
  std::atomic<bool> voicingChanged_{false};
  // The voicing's level for a pipe, as a gain; 1 for none.
  float voicingGainOf(Id rankId, Id pipeId) const;
  // How many notes of a rank are loaded: 1 for every note, 2 for every second
  // note, 3 for every third. Saved with the organ.
  int sparseEvery_ = 1;
  // Tremulants, in a stable order, and which one reaches each pipe. Both
  // resolved at load: a note-on must not search, and a voice started in one
  // block must still point at the right tremulant in the next.
  std::vector<Id> tremOrder_;
  std::unordered_map<Id, int> tremIndexOf_;
  std::vector<VoiceEngine::TremMod> tremMods_;
  // The recorded tremulant waveforms (#805): one shape per file read, and a
  // slot per tremulant and file, after the tremulants' own slots in
  // tremMods_. A pipe whose waveform has a slot plays its shape; every other
  // pipe plays its tremulant's sine, as before.
  struct TremWaveSlot {
    Id tremulantId = 0;
    int shape = 0;
    int tremIndex = -1; // into tremOrder_, set by prepareToPlay
  };
  std::vector<TremulantShape> tremShapes_;
  std::vector<TremWaveSlot> tremWaveSlots_;
  std::unordered_map<Id, int> tremWaveSlotOf_; // waveform id -> tremWaveSlots_ index
  // Each tremulant's phase and depth at both ends of the block.
  struct TremEnds {
    double phaseStart = 0.0, phaseEnd = 0.0;
    float depthStart = 0.0f, depthEnd = 0.0f;
  };
  std::vector<TremEnds> tremEnds_;
  // Counts the voices that start a tremulant drift (#806), so each one is
  // seeded apart; touched by the voice-start path only.
  uint64_t tremSeedCount_ = 0;
  // The same for the voices whose air draw drifts (#807).
  uint64_t windSeedCount_ = 0;
  // Read the waveform files and make their shapes, at load.
  void loadTremulantShapes(const std::string& organRootDir);
  // The live levels, and each rank's and division's place in them, resolved
  // at load like the wind.
  LiveLevels liveLevels_;
  std::unordered_map<Id, int> liveRankIndex_;
  std::unordered_map<Id, int> liveDivisionIndex_;
  std::vector<std::string> liveGroupNames_;
  // The organ's layer levels (#765): every continuous control a pipe layer
  // reads as its AmpLvl_ScalingContinuousControlID, each with its place in
  // the table the voices read, resolved at load. The gains follow their
  // controls a block at a time, as the live levels follow their faders; the
  // first block after a load takes them as they stand.
  std::unordered_map<Id, int> layerLevelIndex_;
  std::vector<Id> layerLevelControls_;
  std::vector<float> layerLevelGains_;
  bool layerLevelsSettled_ = false;
  int layerLevelIndexOf(const PipeLayer& layer) const {
    if (layer.ampScalingControlId == 0) return -1;
    const auto it = layerLevelIndex_.find(layer.ampScalingControlId);
    return it == layerLevelIndex_.end() ? -1 : it->second;
  }
  void advanceLayerLevels(int numFrames);
  // The organ's pitch controls (#828): every continuous control a pipe layer
  // reads as its PitchLvl_IncrementingContinuousControlID, with its place in
  // the table the voices read, resolved at load. Read whole each block, so a
  // pipe already sounding follows a detune slider, or a key's own pitch
  // control as it moves once the key is down.
  std::unordered_map<Id, int> pitchControlIndex_;
  std::vector<Id> pitchControlIds_;
  std::vector<int> pitchControlValues_;
  void advancePitchControls();
  // The harmonics knobs (#1626), the same way.
  void advanceHarmonicControls();
  void followHarmonicControl(const PipeLayer& layer, VoiceStart& vs) const;
  std::unordered_map<Id, int> harmonicControlIndex_;
  std::vector<Id> harmonicControlIds_;
  std::vector<int> harmonicControlValues_;
  // Fills `vs` so the voice follows its layer's pitch control from here on.
  void followPitchControl(const Pipe& pipe, const PipeLayer& layer, VoiceStart& vs) const;
  void retargetVoicing(int numFrames);
  // Sets a live level from a MIDI control: a rank or division by its id, a
  // pair by its number from 1.
  void setLiveLevelFromMidi(MidiTargetKind kind, Id targetId, int value);
  // A mute or solo target's strip, toggled; and a strip's live-level index
  // from the id its level target has.
  void toggleStripFromMidi(MidiTargetKind kind, Id targetId);
  int stripIndexForTarget(int strip, Id levelId) const;
  void advanceTremulants(int numFrames);
  // The level each enclosure bus's shades let through, for the tails, which
  // keep the level they were released at.
  void advanceEnclosureLevels();
  std::vector<float> enclosureLevels_;
  // The wind sway: one slow wave per division and one for ranks in none,
  // with each rank's place resolved at load; advanced once a block.
  void advanceSway(int numFrames);
  std::unordered_map<Id, int> rankSwayIndex_;
  int swayChannels_ = 0;
  std::vector<double> swayPhaseA_, swayPhaseB_, swayRatios_;
  std::vector<float> windDemand_;
  // Advance the wind by one block: ask the engine what is drawing air, solve,
  // and hand the result back for the voices to sound through.
  void advanceWind(int numFrames);
  // Hand each gauge-driving compartment's pressure to its control.
  void publishWindPressures();
  StageSwitchBank stages_;
  std::vector<StageSwitchBank::Change> stageScratch_;
  // Where every staged control was, so a move can be told from a rest. Only
  // the handful of controls that actually drive switches are tracked, and the
  // control a player moves is often not one of them — Nancy's crescendo pedal
  // drives an "extension" control through a linkage, and that is the one with
  // the steps behind it.
  std::vector<std::pair<Id, int>> stageValues_;
  // Resolved once at load: for each switch, the drawn one upstream of it.
  std::unordered_map<Id, Id> playerSwitch_;
  // Stop -> the drawn knob that stands for it, for sets whose Stop points at
  // a switch nothing draws and no linkage drives.
  std::unordered_map<Id, Id> stopKnob_;
  // Stops on a switch the organ holds itself (Alessandria's "GO Tuba 8'"):
  // out of the stop lists, so no player pushes them in.
  std::unordered_set<Id> organsOwnStops_;
  // Registration stops that share one knob with others (Alessandria's
  // GrandOrgue twins: a rank and its tremmed copy, one sounding at a time):
  // stop -> the other stops on its knob. Filled with the player's elements.
  std::unordered_map<Id, std::vector<Id>> knobTwins_;
  // The reverse, drawn switch -> the stops it stands for. Clicking a knob
  // moves that switch; the stops follow through the wiring — except on sets
  // (Friesach) whose knobs are a separate chain with no linkage into the
  // stop's own switch, where nothing downstream moves and the stop would
  // stay silent behind a drawn picture. Built at load; read on the audio
  // thread, never written there.
  std::unordered_map<Id, std::vector<Id>> stopsBySwitch_;
  // The continuous controls live in the network (network_ below).
  BlockHints blockHints_;  // before the voices, whose render threads name themselves to it
  VoiceEngine voices_;
  SampleLibrary samples_;
  std::vector<Id> preloadStops_;
  std::vector<Id> preloadRanks_;
  juce::StringArray overridden_;   // settings the command line has claimed
  juce::File clearedRunning_;      // the running mark, set aside in the background
  std::atomic<int64_t> audioBlocks_{0};
  Spread<10, 400> blockPermille_;
  std::atomic<int64_t> lateBlocks_{0};
  std::atomic<bool> liveStats_{false};
  int liveStatsUsers_ = 0;  // on the message thread
  std::array<std::atomic<int64_t>, kLoadBuckets> loadHist_{};
  std::atomic<int> phaseAttack_{0}, phaseLoop_{0}, phaseRelease_{0};
  std::atomic<int> worstBlockPermille_{0};
  juce::MidiKeyboardState keyboardState_;
  // Raised by releaseAllKeys(), consumed at the top of the next block.
  std::atomic<bool> releaseAll_{false};
  // The organ's tuning, resolved once at load. Held by value so the audio
  // thread never chases a pointer into the model while it is being swapped.
  Temperament organTuning_;
  // What the player chose instead, resolved: null means the organ's own. The
  // library's entries live for the program's lifetime and a Scala file is
  // kept in scalaTunings_, never erased while an organ is loaded, so a note
  // starting on the audio thread never reads a temperament being replaced.
  std::atomic<const Temperament*> playerTuning_{nullptr};
  std::deque<Temperament> scalaTunings_;
  std::string temperamentChoice_;
  std::atomic<double> masterPitchHz_{0.0};
  std::atomic<bool> pitchFromA_{false};
  std::vector<std::string> savedTemperaments_;
  std::atomic<int> transpose_{0};
  std::atomic<float> pipeDetuneCents_{0.0f};
  std::atomic<float> windSwayCents_{0.0f};
  std::atomic<float> pipeDriftCents_{0.0f};
  std::atomic<float> pipeFlow_{1.0f};
  std::atomic<float> windDarkening_{1.0f};
  std::atomic<int> windRealism_{1};
  // The sound realism of an organ with no choice of its own: the one saved
  // as the default (#1774).
  int defaultWindRealism_ = 1;
  void applyWindRealism(int tier);
  uint64_t driftSeedCount_ = 0;
  const Temperament& activeTuning() const {
    const Temperament* t = playerTuning_.load(std::memory_order_acquire);
    return t != nullptr ? *t : organTuning_;
  }
  // What moves every note so that A keeps the pitch set; 0 with C fixed.
  double fixedNoteCents(const Temperament& t) const {
    return pitchFromA() && t.centsOffset12.size() == 12 ? -t.centsOffset12[9] : 0.0;
  }
  double pitchFactor() const {
    const double hz = masterPitchHz_.load(std::memory_order_relaxed);
    return hz > 0.0 ? hz / nativePitchHz() : 1.0;
  }
  int transposed(int midiNote) const {
    const int n = midiNote + transpose_.load(std::memory_order_relaxed);
    return n < 0 ? 0 : (n > 127 ? 127 : n);
  }
  // The key a MIDI device's note plays on this manual: the note itself, or
  // where the definition's key map sends it; -1 for none.
  int mappedKey(Id keyboard, int note) const {
    const auto it = model_.keyboards.find(keyboard);
    return it == model_.keyboards.end() ? note : it->second.keyForMidiNote(note);
  }
  std::unordered_set<Id> engagedStops_;
  // The window's copy of engagedStops_ and engagedSwitches_, and whether
  // either has changed since it was made. The copy is made by whoever changed
  // them -- at the end of the audio block, or as the audio lock is let go --
  // and only if the window is not reading at that instant: the audio thread
  // does not wait for it, and tries again at the next block. A load makes it
  // once, at its end.
  mutable std::mutex shownMutex_;
  std::unordered_set<Id> shownStops_;
  std::unordered_set<Id> shownSwitches_;
  bool shownStale_ = true;
  bool shownStopsStale_ = true;
  // The switches moved since the window's copy was made; shownAllSwitches_
  // when they no longer say it all.
  std::vector<Id> shownMoved_;
  bool shownAllSwitches_ = true;
  // engagedSwitches_ follows the network's: only what moved, since a key is
  // a switch too and an organ has thousands engaged.
  void followEngaged();
  static constexpr size_t kMovesKept = 1024;
  std::vector<Id> engagedMoved_;
  void publishShown();
  void copyShown();  // with shownMutex_ held
  std::atomic<bool> logMidi_{false};
  int64_t loggedUnderruns_ = 0;
  // Each controller's last value plus one; 0 until it sends anything.
  std::array<std::atomic<int>, 128> lastController_{};
  std::array<std::atomic<int>, 16 * 128> lastControllerOnChannel_{};
  // The parameter each console's channel has chosen, for RPN and NRPN
  // received (#921). 127/127 is the null parameter, chosen by none. Consoles
  // past the sixteenth share the first row. Audio thread only.
  struct ParameterChoice {
    int msb = 127, lsb = 127;
    bool registered = false;
  };
  std::array<ParameterChoice, 17 * 16> parameterChoice_{};
  // The bank each console's channel last chose with controllers 0 and 32,
  // msb << 7 | lsb, for the program changes that follow (#1012). The same
  // rows. Audio thread only.
  std::array<int, 17 * 16> programBank_{};
  std::unique_ptr<juce::Timer> releaseLog_;
  std::atomic<uint32_t> logTypes_{0};
  std::unique_ptr<juce::Timer> logTypesTimer_;
  // How many manual assignments the last load had to discard from a saved
  // mapping. Shown to the player, because a mapping that changes under them
  // without a word would cost more trust than the fault it fixes.
  int midiMapUnknownManuals_ = 0;
  // Each copy of a stop drawn on another page, to the stop (#870). Built with
  // the MIDI map at load.
  std::unordered_map<Id, Id> switchMidiOwner_;
  std::unordered_map<Id, Id> switchTogether_;  // switchesTogether(model_)
  // The organ's switch wiring, and its resolved output. A drawstop rarely
  // drives anything directly: it drives an internal node, and everything else
  // reads that. `engagedSwitches_` is the network's answer, kept as a set
  // because the key-flow walk consults it on the audio thread.
  // Organs play through the event network (Hauptwerk's object model,
  // event-driven: EventNetwork). The legacy one stays for comparison only:
  // MP_EVENT_NETWORK=0 or the A/B harness's override chooses it at load. Both live as long as the processor, so the audio
  // thread never reads one that is gone.
  LegacyNetwork legacyNetwork_;
  EventNetwork eventNetwork_;
  OrganNetwork* network_ = &legacyNetwork_;
  OrganNetwork& net() { return *network_; }
  const OrganNetwork& net() const { return *network_; }
  bool eventMode() const { return network_ == &eventNetwork_; }
  // Event mode: what the event network tells the processor. A switch it moved
  // on its own is queued and followed (drainNetworkMoves); a pipe it opened or
  // shut starts or releases that pipe's voices, under a note id of its own.
  struct NetworkSink final : NetworkListener {
    MasterpieceProcessor* owner = nullptr;
    void switchMoved(Id switchId, bool engaged, double time) override;
    void pipeMoved(Id rankId, Id pipeId, bool on, double time, const Pipe* pipe) override;
    void pipesMoved(const NetworkPipe* pipes, const int32_t* which, size_t count, bool on, double time) override;
    // A division's note played or let go: its key action noises, the
    // StopRank rows that sound on the key's edges (#998), as the legacy key
    // walk plays them.
    void divisionNote(Id divisionId, int midiNote, bool on, double time) override;
  };
  NetworkSink networkSink_;
  static constexpr size_t kNetworkMoves = 8192;
  std::vector<std::pair<Id, bool>> networkMoves_;  // reserved at load, never grown
  size_t networkMovesDropped_ = 0;
  // Keys held in event mode, by press (noteKey / mappedNoteKey): keyboard, note.
  std::unordered_map<PressId, std::pair<Id, int>> eventKeys_;
  // "Stop changes leave the notes already held alone" in event mode. Pipe
  // moves the keys cause (keyMoves_) sound as the network says; a stop or
  // tremulant moved while keys are down leaves their keyed pipes as they
  // were. A pipe the network shut that way still sounds, and lets go once
  // every key held at the time has let go (heldOrphans_).
  bool keyMoves_ = false;
  // The keys of one MIDI block that move at one place in it, at one
  // velocity, settle once (EventNetwork::holdKeySettle): a 64-note chord
  // walked the whole organ 64 times.
  bool keyBatch_ = false;
  bool keysPending_ = false;
  int pendingOffset_ = 0;
  int pendingVelocity_ = 0;
  void flushKeys();
  FlatIdSet eventSounding_;  // the note ids of the network's pipes that sound
  std::unordered_map<uint64_t, std::pair<Id, std::vector<std::pair<Id, int>>>> heldOrphans_;
  void keyMoved(Id keyboard, int note, bool down);
  void releaseHeldOrphans(bool all);
  void followSwitch(Id movedId, bool nowEngaged);
  void drainNetworkMoves();
  static uint64_t networkNoteId(Id rankId, Id pipeId) {
    return (uint64_t{1} << 62) | (static_cast<uint64_t>(static_cast<uint32_t>(rankId)) << 31) |
           static_cast<uint32_t>(pipeId);
  }
  std::unordered_set<Id> engagedSwitches_;
  std::string organRootDir_;
  juce::File organRootOverride_;
  juce::String roomAway_;
  // The folder of its samples, its couplers and its room, which are the
  // organ's alone, back to where every organ starts.
  void startOrganLines();
  juce::String startOf(const juce::String& key) const;  // the whole line
  juce::File settingsOf_;  // the organ they were last read for
  bool reportUnreadFields_ = false;
  std::vector<juce::File> libraries_;
  // The root that holds the packages this model names, or an empty file.
  juce::File libraryHolding(const OrganModel& model) const;
  void seedSampleLibraries();
  // A drawstop on the console IS a switch; clicking it must draw the stop, not
  // merely animate the picture. Built at load so the audio thread never
  // searches for it. One switch can control several stops: Azzio's
  // Sesquialtera hangs both of its stops on one (#285).
  std::unordered_map<Id, std::vector<Id>> stopBySwitch_;
  // Every switch a stop answers to -- its own, the player's, its knob. The
  // stop is drawn while any of them is engaged; it used to follow whichever
  // moved last, and a knob let go pushed in a stop its own switch still held.
  std::unordered_map<Id, std::vector<Id>> stopSources_;
  bool stopSourcesEngaged(Id stopId) const;
  std::map<int, int> defaultConsole_;  // role -> channel
  // The console's pedals put on this organ's shoes (#1389): kept out of the
  // organ's own file, and taken back before they are put on again.
  std::vector<PlacedPedal> pedalsFromConsole_;
  bool isPedalFromConsole(const MidiBinding& b) const;
  PedalChoices pedalChoices_;
  uint32_t pedalsLearned_ = 0;  // learnedCount_ when the pedals were last placed
  // The console's pedals put on the shoes again, after this organ's own
  // mapping changed. Message thread.
  void settleConsolePedals();
  // The shoe's mapping is this organ's own from here on. Under the audio lock.
  void takePedalForOrgan(Id shoe);
  void applyConsolePedals(const MidiMap& console);
  void writeConsolePedals(const MidiMap& console, const MidiMap& previous);
  bool consoleAsked_ = false;          // see consoleAsked
  std::map<int, std::string> defaultConsoleDevice_;  // role -> device name
  // The rows the default gives this organ's keyboards, their devices numbered
  // by `devices`, and whether `rows` are those.
  std::vector<MidiMap::KeyboardBinding> defaultConsoleRows(MidiDeviceMap& devices) const;
  bool onDefaultChannels(const std::vector<MidiMap::KeyboardBinding>& rows, MidiDeviceMap devices) const;
  void changeDefaultConsole(const std::function<void()>& change);
  // These rows and no others. Under the audio lock.
  void placeKeyboards(const std::vector<MidiMap::KeyboardBinding>& rows);
  // Switches that swap a stop's rank for its alternate and re-sound held
  // notes when they do, with the stops concerned; and the switch state just
  // before the latest change, which says what was sounding.
  std::unordered_map<Id, std::vector<Id>> alternateStopsBySwitch_;
  std::unordered_set<Id> previousSwitches_;
  // The switches as they were before this change, and where each held key
  // reached under them and under the new ones: what a coupler moved (#131).
  std::unordered_set<Id> heldFlowBefore_;
  std::vector<ExpandedNote> reflowBefore_, reflowAfter_;
  // The stops held notes were last given and are still drawn: a stop moved
  // in the same piston press reaches the held notes at the next block, along
  // the couplers then drawn (#589).
  std::unordered_set<Id> reflowStops_;
  void reflowHeldNotes();
  MidiMap midiMap_;
  SplitKeyboardHost split_{midiMap_};
  Metronome metronome_;
  std::atomic<int> metronomePair_{0};
  WindowPlace metronomeWindow_;
  // The peak limiter on the final output. Off until the player turns it on;
  // while it is off the audio thread does not call it at all.
  OutputLimiter limiter_;
  // The compressor ahead of it, off in the same way.
  OutputCompressor compressor_;
  // In a plugin the host's own effects shape the output, so the limiter and
  // the compressor are never used there, whatever the program's settings
  // hold: one turned on in the program would otherwise work in a DAW with
  // no control for it.
  const bool hostOwnsOutput_ = wrapperType != juce::AudioProcessor::wrapperType_Undefined &&
                               wrapperType != juce::AudioProcessor::wrapperType_Standalone;
  MidiRecorder recorder_;
  // The switches a take's registration follows (#1360): the registration's
  // latching switches, in order, set at each load. Their states as last
  // recorded (2: not yet), and whether the last block recorded.
  std::vector<Id> takeSwitches_;
  std::vector<uint8_t> takeSwitchState_;
  bool takeWasRecording_ = false;
  // Audio thread, before the recorder's block: the full registration when a
  // recording begins, then each switch that moved since the block before.
  void recordRegistration();
  // A console message that works the registration (a stop, a coupler, a
  // piston, a step): a take with registration of its own leaves it out.
  bool worksRegistration(int deviceId, const juce::MidiMessage& msg) const;
  ScorePlayer scorePlayer_;
  // Clicks for pressKeyDirect(): written by the message thread, read by the audio one.
  juce::AbstractFifo directKeysFifo_{256};
  std::array<ScorePlayer::DirectNote, 256> directKeys_{};
  void playDirect(const ScorePlayer::DirectNote& d);
  void playDirectKeys();
  void wakeForBlockStarts();
  uint64_t startsWokenAt_ = ~uint64_t{0};  // the block it last woke them in
  MidiArchive archive_;
  std::atomic<bool> archiveOn_{false};
  int archiveSilence_ = 30, archiveMegabytes_ = 500, archiveDays_ = 90;
  juce::File archiveFolder_;
  AudioRecorder audioRecorder_;
  Convolver convolver_;
  // The organ's declared output trim as a linear gain, resolved once at
  // load. 1.0 for a set that declares none.
  float organTrimGain_ = 1.0f;
  double windDepth_ = 1.0;
  LoadProgress loadProgress_;
  std::atomic<bool> organLoading_{false};
  std::atomic<bool> openingPackage_{false};  // openPackagedOrgan() runs, or is about to
  std::atomic<int> organLoads_{0};
  bool applyOrganTrim_ = true;
  juce::MidiOutput* midiOut_ = nullptr; // the first of ownedMidiOuts_, or the application's
  // Every open output port, the first of them midiOut_, with its label in
  // Settings > MIDI output, the device's own name and its lasting identifier
  // (MidiPorts.h); a port a test declares is null. Changed under the
  // AudioLock.
  std::vector<juce::MidiOutput*> outPorts_;
  std::vector<std::string> outPortLabels_, outPortNames_, outPortLasting_;
  // What one port alone is sent in this block: the sends that name it, and
  // the lamps of its own device's bindings. One per port, sized with them.
  std::vector<juce::MidiBuffer> portOut_;
  // The port each input device's lamps go to, by device id; -1, or a device
  // past the end, for every port.
  std::vector<int> echoPort_;
  std::vector<std::unique_ptr<juce::MidiOutput>> ownedMidiOuts_;
  juce::StringArray midiOutputNames_;
  // Opens the ports `wanted` names and closes every other; true when all are
  // open. Each name becomes the label of its port.
  bool usePorts(juce::StringArray& wanted);
  // The load message, every lamp and the displays again, for a console that
  // has just been connected. Under the AudioLock.
  void tellConsolesAgain();
  // Every open port, the same messages.
  void sendOut(const juce::MidiBuffer& messages) {
    if (!outPorts_.empty()) midiOutCount_.fetch_add(static_cast<uint32_t>(messages.getNumEvents()), std::memory_order_relaxed);
    if (!outPorts_.empty() && midiWatch_.on())
      for (const auto meta : messages) midiWatch_.add(meta.getMessage(), 0, true);
    for (auto* out : outPorts_)
      if (out != nullptr) out->sendBlockOfMessagesNow(messages);
  }
  // Where a send naming `device` is put: outgoing_ for every port, the port's
  // own buffer, or null when its port is not open and it goes nowhere.
  juce::MidiBuffer* sendBuffer(const std::string& device) {
    if (device.empty()) return &outgoing_;
    const int i = outputForSend(device, outPortLabels_, outPortNames_);
    return i < 0 ? nullptr : &portOut_[static_cast<size_t>(i)];
  }
  // Where a lamp echoed from a binding on input device `deviceId` is put.
  juce::MidiBuffer& echoBuffer(int deviceId) {
    const int i = deviceId > 0 && deviceId < static_cast<int>(echoPort_.size())
                      ? echoPort_[static_cast<size_t>(deviceId)]
                      : -1;
    return i < 0 ? outgoing_ : portOut_[static_cast<size_t>(i)];
  }
  // Each port's own buffer out to it, and cleared. Audio thread, or under
  // the AudioLock.
  void sendPortBuffers();
  // All of it: what goes to every port, then each port's own.
  void sendGathered();
  // echoPort_ from the open ports and the devices known. Message thread.
  void routeEchoes();
  bool midiFeedback_ = false;
  bool midiSendsHoldEcho_ = false;
  bool learnAlsoSends_ = false;
  bool stepperLevels_ = false;
  bool levelsFromZero_ = false;
  int stopListSize_ = 0;
  int pistonSize_ = 0;
  bool showExpressionPedals_ = false;
  bool bigFrameNumber_ = false;
  bool showPlayerBar_ = true;
  std::string topBar_;
  SettingsLock settingsLock_{mp::dataFolder().getChildFile("settings-lock.txt")};
  std::atomic<uint32_t> midiInCount_{0};
  std::atomic<uint32_t> midiOutCount_{0};
  MidiWatch midiWatch_;
  int levelSize_ = 10;
  // The echo's values for a lit and a dark button (#1185): 1..127, and
  // 0..127 or -1 for a Note Off.
  std::atomic<int> midiFeedbackOn_{127};
  std::atomic<int> midiFeedbackOff_{-1};
  // A lamp echoed to the button `source` learned from, lit or dark.
  void addEcho(juce::MidiBuffer& echo, const MidiSource& source, bool lit) const;
  void echoLamp(const MidiSource& button, bool lit);
  // A mapping whose button the echo lights, and its target is on.
  bool echoedLit(const MidiBinding& b) const;
  // The lamps the consoles show lit: the sends that went out last as on, and
  // the buttons last echoed lit. When the row goes, with its mapping or its
  // organ, nothing else would put its lamp out.
  std::vector<MidiSend> litSends_;
  std::vector<MidiSource> litButtons_;
  uint32_t lampMap_ = 0;  // MidiMap::changes() they were last held against
  void rememberLamp(const MidiSend& s, bool lit);
  void darkenGoneLamps();
  std::vector<uint8_t> loadMessage_;  // changed under the AudioLock
  std::vector<uint8_t> unloadMessage_;  // changed under the AudioLock
  // The ready lamp's own messages, changed under the AudioLock; and the
  // block they go out in, sized once so the audio thread allocates nothing.
  std::vector<uint8_t> lampLit_, lampDark_;
  juce::MidiBuffer lampOut_;
  // Adds each whole message in `bytes` to `buffer`.
  static void addMessages(juce::MidiBuffer& buffer, const std::vector<uint8_t>& bytes);
  LcdPanels lcd_;
  LcdSetup lcdSetup_;
  // lcd_ built from lcdSetup_; the setter and the settings reader both use it.
  void applyLcdSetup();
  // The player's mixer. Defaults to one stereo bus, which makes the whole
  // routing path a no-op until someone configures something.
  MixerConfig mixer_ = MixerConfig::stereoDefault();
  VoicingAB voicing_;
  VoicingEqSettings voicingEqSettings_;
  VoicingEqSettings defaultEq_;  // the general settings' `defaulteq`
  VoicingEqPresets eqPresets_;   // the general settings' `eqpreset` lines
  int lastEqPreset_ = 0;         // the last recalled, where Next goes on from
  int voicingEqChanges_ = 0;     // message thread only
  std::atomic<int> pendingEqPreset_{0};
  bool organOwnsEq_ = false;     // the organ's file has an `eq` line
  std::atomic<float> attackDb_{0.0f};
  std::atomic<int> attackMs_{40};
  VoicingEq voicingEq_;
  SpectrumTap spectrum_;
  mutable Favourites favourites_;  // shared with every instance (#1486)
  // Empty means the organ's default set.
  std::vector<PagePlace> pageWindows_;
  std::string combinationSet_;
  WindowPlace combWindow_;
  std::set<Id> excludedStops_;
  std::set<std::string> excludedPerspectives_;
  std::set<std::string> perspectivesLeftOut_;
  std::set<Id> excludedRanks_;
  std::set<Id> monoRanks_;
  using LoadChoice = std::tuple<std::set<Id>, std::set<std::string>, std::set<Id>, std::set<Id>>;
  LoadChoice loadChoice() const { return {excludedStops_, excludedPerspectives_, excludedRanks_, monoRanks_}; }
  LoadChoice loadedChoice_;
  bool keepPortable_ = false;
  OrganCache organCache_ = OrganCache::AsProgram;
  // An organ's cache choice when its own file has none: the default saved.
  OrganCache defaultOrganCache_ = OrganCache::AsProgram;
  // "organcache" lines: 1 its own, 0 none, 2 as the program's setting. The
  // last is new with defaults (#1774); older files only held the first two.
  static OrganCache organCacheFromLine(const juce::String& v) {
    const int n = v.getIntValue();
    return n == 1 ? OrganCache::Own : n == 2 ? OrganCache::AsProgram : OrganCache::None;
  }
  static int organCacheLine(OrganCache c) { return c == OrganCache::Own ? 1 : c == OrganCache::None ? 0 : 2; }
  std::string loadedStamp_;  // what the sample cache is keyed to, for the copy
  static juce::File portableRoot();
  void writePortableCopy(const juce::File& odf);
  std::set<Id> ranksLeftOut_;
  std::unordered_set<Id> unloadedStops_;
  std::unordered_set<Id> unloadedSwitches_;
  std::unordered_map<Id, Unavailable> unavailable_;
  // The stops whose ranks have no pipes in this set: held in (holdOff).
  std::unordered_set<Id> lockedStops_;
  // Ranks that list pipes and ship none of their samples: a demo's, for the
  // stops it leaves out. They count as having no pipes.
  std::unordered_set<Id> unshippedRanks_;
  std::vector<BusId> mixBusOrder_;             // dense index -> BusId
  std::unordered_map<int, int> mixBusIndexOf_;  // BusId.value -> dense index
  std::vector<juce::AudioBuffer<float>>* mixBusCapture_ = nullptr;
  // One convolver per dense bus index, built only for buses that declare an
  // IR. unique_ptr because a Convolver holds an FFT plan and is neither cheap
  // nor movable, and most buses will never have one.
  std::vector<std::unique_ptr<Convolver>> busConvolvers_;
  // What each was made from: one that still fits stays, and the tail it is
  // playing with it.
  struct RoomMade {
    int id = 0;
    std::string file;
    int64_t changed = 0;  // the file's time; 0 for a file that is not there
    double rate = 0.0;
    int block = 0;
    bool fits(const RoomMade& wanted) const {
      return id == wanted.id && file == wanted.file && rate == wanted.rate && block == wanted.block &&
             (changed == wanted.changed || wanted.changed == 0);
    }
  };
  std::vector<RoomMade> busRoomsMade_;
  // Per-bus scratch, needed only when a bus has its own room: without one the
  // buses sum straight into the output and cost nothing.
  juce::AudioBuffer<float> mixScratch_;
  // The device channels of each dense bus, left and right; -1 for a bus that
  // names none, which plays on the first two as every bus did before. A mono
  // bus has one channel, both sides, and plays left and right summed at half
  // level on it. Copies are further channels the same signal goes to.
  struct BusOutput {
    int left = -1, right = -1;
    bool mono = false;
    std::vector<std::pair<int, int>> copies;
  };
  std::vector<BusOutput> busOutputs_;
  // The sends between outputs (#1023), by bus index: the order the buses
  // render in (each before the buses it plays into), each bus's incoming
  // sends with their gains, whether a bus plays into another, and the block
  // a sending bus leaves for its targets. Sized off the audio thread.
  std::vector<int> renderOrder_;
  std::vector<std::vector<std::pair<int, float>>> sendsInto_;
  std::vector<char> busSends_;
  std::vector<juce::AudioBuffer<float>> sendTap_;
  // The target's own fader on what the other outputs send into it, as it
  // stood last block, ramped from there to where it stands now (#1188).
  std::array<float, LiveLevels::kMaxPairs> sendIntoWas_ = [] {
    std::array<float, LiveLevels::kMaxPairs> a{};
    a.fill(1.0f);
    return a;
  }();
  // What a solo left of an output that plays into others, on its own
  // output, last block (#1368).
  std::array<float, LiveLevels::kMaxPairs> soloWas_ = [] {
    std::array<float, LiveLevels::kMaxPairs> a{};
    a.fill(1.0f);
    return a;
  }();
  void refreshSends();
  void sizeSendTaps();
  // Adds a rendered bus to its channels and to its copies' channels.
  void addBusToOutput(int index, const juce::AudioBuffer<float>& bus, juce::AudioBuffer<float>& output, int numFrames);
  // Where a bus with device channels of its own is rendered before it goes
  // there, and the stereo fold-down of a wider output for the recorder.
  juce::AudioBuffer<float> pairScratch_;
  juce::AudioBuffer<float> recordScratch_;
  juce::AudioBuffer<float> bothSides_;  // for a device of one channel
  int lastOutputChannelsWanted_ = 2;
  // The EQ and the filters per dense bus (#1188), built for the buses that
  // have them; null for the rest, which are then not touched.
  std::vector<std::unique_ptr<VoicingEq>> busEq_;
  std::vector<int> busEqIds_;  // the bus id each of busEq_ was made for
  std::vector<std::unique_ptr<OutputFilters>> busFilters_;
  std::vector<int> busFilterIds_;  // and each of busFilters_
  void refreshBusEq();
  void refreshBusFilters();
  // One pair's EQ, without its profile (#1463).
  void applyBusEq(int busId, const VoicingEqSettings& eq);
  // The pairs' room corrections (#1434) and the delays that keep the other
  // pairs in time with them; null where a pair has none. Built aside and
  // swapped in under the audio lock; a filter already made is kept while its
  // pair, file, rate and block size stay.
  std::vector<std::unique_ptr<RoomCorrection>> busCorrection_;
  std::vector<int> busCorrectionIds_;
  std::vector<juce::String> busCorrectionFiles_;
  std::vector<std::unique_ptr<AlignDelay>> busAlign_;
  int correctionLatency_ = 0;
  void refreshRoomCorrections();
  // A pair's correction and alignment, audio thread.
  void correctPair(int index, float* const* channels, int numChannels, int numFrames) {
    const size_t i = static_cast<size_t>(index);
    if (index < 0) return;
    if (i < busCorrection_.size() && busCorrection_[i] != nullptr)
      busCorrection_[i]->process(channels, numChannels, numFrames);
    if (i < busAlign_.size() && busAlign_[i] != nullptr) busAlign_[i]->process(channels, numChannels, numFrames);
  }
  bool anyBusFilter() const;
  // Whether any bus has its own channels, or an EQ or crossover of its own:
  // then the buses are rendered one by one to where they go.
  bool needsRoutedOutput(int numCh) const;
  // The channels of bus `index` on an output of `numCh` channels: its own
  // when the output has them, otherwise the first pair.
  std::pair<int, int> busOutputFor(int index, int numCh) const;
  bool anyBusOnItsOwnChannels(int numCh) const;
  // The plugin's extra buses: made in the constructor. A host may take them
  // away and add them back (an AU host switches a bus off by removing it),
  // between the main bus and {kPluginPairBuses} buses.
  bool canAddBus(bool isInput) const override {
    return !isInput && hostOwnsOutput_ && getBusCount(false) < kPluginPairBuses;
  }
  bool canRemoveBus(bool isInput) const override { return !isInput && hostOwnsOutput_ && getBusCount(false) > 1; }
  bool canApplyBusCountChange(bool isInput, bool isAdding, BusProperties& props) override;
  bool addingPairBuses_ = false;
  // Each plugin bus's first channel in the block's buffer, -1 while off;
  // read from the bus layout at the top of every block.
  std::array<int, kPluginPairBuses> pluginBusChannel_{};
  void readPluginBuses();
  // The pair's own plugin bus: its first channel, or -1 to fold into the main bus.
  int pluginBusFor(int index, int numCh) const;
  // The channels the device-channel routing sees: in a plugin, the main bus.
  int deviceChannels(int numCh) const { return hostOwnsOutput_ ? juce::jmin(2, numCh) : numCh; }
  // Built on the message thread, drained by the audio thread into outgoing_ so
  // there is one sender to the port. The audio thread takes this with
  // try_lock and simply waits a block if it is contended — an LCD line arriving
  // 10 ms late is invisible, and blocking for it would not be.
  std::mutex lcdQueueLock_;
  std::vector<SysexMessage> lcdQueue_;
  // The virtual panels' messages, from the audio thread to the window: one
  // writer at a time, as the output has one sender.
  struct RawDisplayLine {
    uint16_t id = 0;
    uint8_t colour = 1;
    char text[32] = {};
  };
  static constexpr int kDisplayRing = 256;
  std::atomic<bool> virtualDisplays_{false};
  juce::AbstractFifo displayFifo_{kDisplayRing};
  std::array<RawDisplayLine, kDisplayRing> displayRing_{};
  std::vector<int> virtualPanels_;
  void catchDisplays(const juce::MidiBuffer& out);
  // Written only by the audio thread, read only by the meter. `held_` is the
  // audio thread's own running value and needs no synchronisation; the atomic
  // is the copy the UI is allowed to see.
  std::atomic<int> pendingConsoleAction_{0};
  // Voicing from the console: the target, a step waiting, and the test note.
  std::atomic<Id> voicingRank_{0}, voicingPipe_{0};
  // Written under the audio lock, read by the audio thread.
  VoicingTarget voicingTarget_;
  std::atomic<int> pendingVoicingStep_{0};
  std::atomic<uint32_t> voicingSteps_{0};
  std::atomic<bool> testNoteOn_{false}, testNoteRestart_{false};
  std::atomic<int> testNoteKey_{-1};
  std::atomic<int> lastKey_{-1};
  std::atomic<uint32_t> keysPressed_{0};
  void keyPressed(int midiNote) {
    lastKey_.store(midiNote, std::memory_order_release);
    keysPressed_.fetch_add(1, std::memory_order_acq_rel);
  }
  // Audio thread: the test note's voices, one a rank, and the velocity it
  // was struck at. Room for every rank is kept when the target is set.
  std::vector<uint64_t> testNoteIds_;
  // The rows of the target's stops that swap one of its ranks for another.
  std::vector<StopRankEntry> testNoteSwaps_;
  int testNoteVelocity_ = 0;
  void stopTestNote();
  bool testNoteKeyDown(int midiNote, int velocity);
  void serviceTestNote();
  bool soundTestNote(int midiNote, int velocity);
  // The ready lamp's setting, as atomics the audio thread reads every block,
  // and what it sent last (-1 nothing yet).
  std::atomic<int> lampKind_{0}, lampChannel_{1}, lampNumber_{0};
  std::atomic<int> lampState_{0};
  int lampSent_ = -1;
  uint64_t lampFrames_ = 0;
  // Whether an organ is loaded and playable, for the lamp.
  std::atomic<bool> organReady_{false};
  // The quit and power-off buttons, audio thread only: frames since the
  // program started rendering, the button held now and for how long, and
  // the last press of a button with no release.
  uint64_t powerClockFrames_ = 0;
  MidiTargetKind powerHeld_ = MidiTargetKind::None;
  uint64_t powerHeldSince_ = 0;
  MidiTargetKind powerLastPress_ = MidiTargetKind::None;
  uint64_t powerLastPressAt_ = 0;
  // Handed to the message thread: 1 quit, 2 power off; a temperament target
  // + 1; seconds left before the buttons are armed, for the log.
  std::atomic<int> pendingPower_{0};
  std::atomic<int64_t> pendingTemperament_{0};
  std::atomic<int> powerNotArmedSeconds_{0};
  // What a held quit or power-off button shows on the displays (#1656), from
  // the audio thread: 0 nothing, kind * 10 + seconds left while held (kind 1
  // quit, 2 power off), 100 + kind once it fired.
  std::atomic<int> powerShown_{0};
  // The organ a load under way reads, for the displays; the one the host's
  // project names and no load has brought yet, for a project saved meanwhile.
  // loadedOdf_ is set under this lock too: a host saves from any thread, and a
  // window made in the middle of a load asks for it.
  mutable std::mutex organNameLock_;
  std::string loadingName_;
  juce::File projectOdf_;
  void setLoadedOdf(const juce::File& odf) {
    const std::lock_guard<std::mutex> lk(organNameLock_);
    loadedOdf_ = odf;
  }
  std::atomic<bool> powerTooShort_{false};
  juce::String powerNotice_;  // message thread only
  void powerButton(MidiTargetKind kind, bool pressed, bool hasRelease);
  void pumpReadyLamp(int numFrames);
  void addReadyLamp(juce::MidiBuffer& to, bool lit) const;
  std::atomic<int> pendingRecorder_{0};
  // GrandOrgue's panel buttons (#1012), carried out on the message thread:
  // the cents the pitch buttons asked for since, and a panic.
  std::atomic<int> pendingPitchCents_{0};
  std::atomic<bool> pendingPanic_{false};
  juce::File lastButtonSave_;
  std::atomic<float> outPeak_[2]{{0.0f}, {0.0f}};
  std::atomic<uint32_t> outOvers_[2]{{0}, {0}};
  float peakHeld_[2] = {0.0f, 0.0f};
  // The strips' meters: ranks, then divisions, groups and pairs, one table.
  // Sized at a load; the levels are the copy the UI reads, the sums and the
  // held values the audio thread's own.
  std::atomic<bool> stripMeters_{false};
  std::unique_ptr<std::atomic<float>[]> stripLevels_;
  size_t stripLevelCount_ = 0;
  std::vector<float> stripPower_, stripHeld_;
  bool stripMetersLit_ = false;
  // About this many readings a second, each watching every pipe once for at
  // least kStripMeterWatchSeconds (beginStripMeterBlock).
  static constexpr double kStripMetersPerSecond = 4.0;
  static constexpr double kStripMeterWatchSeconds = 0.02;
  bool stripMetersNow_ = false;
  int stripMeterBlock_ = 0, stripMeterWindow_ = 1, stripMeterSlices_ = 1;
  std::array<float, LiveLevels::kMaxPairs> pairPeak_{};
  size_t stripOffset(LiveLevels::Strip s) const {
    const auto ranks = static_cast<size_t>(liveLevels_.rankCount());
    const auto divisions = static_cast<size_t>(liveLevels_.divisionCount());
    const auto groups = static_cast<size_t>(liveLevels_.groupCount());
    switch (s) {
      case LiveLevels::Strip::Rank: return 0;
      case LiveLevels::Strip::Division: return ranks;
      case LiveLevels::Strip::Group: return ranks + divisions;
      case LiveLevels::Strip::Pair: return ranks + divisions + groups;
      case LiveLevels::Strip::Mix: return ranks + divisions + groups + LiveLevels::kMaxPairs;
    }
    return 0;
  }
  void sizeStripMeters();
  void beginStripMeterBlock(int numFrames);
  void meterPair(int bus, const juce::AudioBuffer<float>& b, int numFrames);
  void takeStripMeters();
  // Per-block decay, worked out once in prepareToPlay. A host that varies its
  // block size shifts the fall slightly; nobody can see that in a lamp, and
  // it is not worth an exp() per callback to correct.
  float meterFall_ = 0.5f;

  int64_t preloadHead_ = 0;
  // Whether the program couplers are offered. Off by default.
  bool programCouplers_ = false;
  bool bassCouplers_ = false;
  std::atomic<int> bassTop_{0};
  // A GrandOrgue set's tremulant pitch and swell filter (#833). Off by
  // default; grandOrgueSet_ is the loaded definition's kind.
  bool goTremulantPitch_ = false, goSwellFilter_ = false;
  bool grandOrgueSet_ = false;
  // The program couplers this organ has, in the order they were numbered.
  std::vector<CouplerMatrix::ProgramCoupler> programCouplersList_;
  // Off unless asked for: reopening at start is what turns one crash into a
  // loop of them.
  bool reopenLastOrgan_ = false;
  bool startFullScreen_ = false;
  OrgansOpenOn organsOpenOn_ = OrgansOpenOn::Console;
  bool updateCheck_ = true;
  RemoteSettings remote_;
  juce::int64 updateCheckedAt_ = 0;  // seconds since 1970, of the last check
  std::atomic<float> keepAliveDb_{0.0f};
  // setStartVolume(); message thread.
  float startVolumeDb_ = 0.0f;
  double keepAlivePhase_ = 0.0;  // audio thread only
  void addKeepAlive(juce::AudioBuffer<float>& buffer);
  bool crashGuard_ = false;
  juce::File runningOrgan_;
  juce::File crashedOrgan_;
  bool globalsReadOnce_ = false;
  int memoryLimitMB_ = 0;
  int polyphony_ = 0;
  // liftPolyphonyForCheck: the player's polyphony_ while the check runs, and
  // whether the general file waits for its end.
  bool polyphonyLifted_ = false;
  int liftedFrom_ = 0;
  mutable std::atomic<bool> writeAfterCheck_{false};
  int memoryLimitOverrideMB_ = 0;  // this session only; never written
  std::atomic<bool> loadTicks_{false};
  juce::String language_;  // empty: the system's
  int textSize_ = 100;
  juce::String textFont_;
  juce::String style_;
  std::vector<std::pair<juce::String, juce::String>> savedStyles_;
  // A line of the style in the global file: true when `key` is one.
  bool readStyleLine(const juce::String& key, const juce::String& val);
  FavouriteSort favouriteSort_ = FavouriteSort::Slot;
  mutable std::set<std::string> favouriteOffered_;  // organs offered on Quit (#1286)
  std::map<std::string, std::string> lastTabs_;  // organ path -> tab name (#1271)
  std::map<std::string, std::set<std::string>> hiddenTabs_;  // organ path -> hidden pages (#1293)
  juce::File cacheDir_; // empty: the default place
  juce::File organsDir_; // empty: the default place
  bool organsFolderConfirmed_ = false;
  juce::File packageDir_; // empty: none
  juce::File backupDir_;  // empty: none yet
  // Next 10% threshold to tap at, 10 through 100. Reset by whoever starts a
  // load and advanced by the audio thread, so both sides use an atomic and
  // neither waits on the other.
  std::atomic<int> loadTickNext_{10};
  // A tap in flight. Audio thread only: set when a threshold passes and
  // rendered into the buffer over the next blocks.
  int loadTickLeft_ = 0;
  double loadTickPhase_ = 0.0;
  double loadTickAmp_ = 0.0;
  // Seconds before another tap may start. A cached load crosses every
  // threshold in a few blocks; without this it machine-guns ten taps.
  double loadTickCooldown_ = 0.0;
  juce::File lastOrgan_;
  juce::File openFolder_;
  std::map<juce::String, juce::File> dialogFolders_;
  // One writer and one reader for the keys both settings tiers share, so the
  // global defaults and an organ's own file cannot drift apart.
  juce::String settingsBody() const;
  void applySettingsLine(const juce::String& key, const juce::String& val,
                         EngineSwitch& sw);
  // Control positions read from the organ's file, held until the bank exists.
  // loadSettingsFor runs at the top of loadOrgan, but net().resetControls() is
  // much further down and would wipe anything set before it — so these wait
  // and are applied on the far side of it.
  std::vector<std::pair<Id, int>> pendingControlValues_;
  // The same for remembered switches, applied once the switch network exists.
  std::vector<std::pair<Id, bool>> pendingSwitchStates_;
  // The "control" and "switch" lines for the organ's remembered state.
  juce::String rememberedStateLines() const;
  bool saveRememberedState() const;
  // The stops the player saved as this organ's starting state ("state" lines).
  // Written by saveCurrentState(), read back on load and applied with the other
  // remembered switches. An explicit snapshot, unlike the remembered switches,
  // which only the organ's own marks decide.
  std::vector<std::pair<Id, bool>> snapshotStates_;
  // The knobs an organ's start-up routine moves on its own, and where the
  // saved state has them (#1847). Audio thread, under the lock.
  struct StartHold {
    Id switchId = 0;
    bool on = false;
  };
  std::vector<StartHold> startHolds_;
  double startHoldLeft_ = 0.0;  // seconds of playing until the routine is over
  bool organMovesSwitch_ = false;
  void findStartHolds();
  void keepStartHolds(double seconds);
  // The stops drawn when the state was saved ("stopon" lines).
  std::vector<Id> snapshotStops_;
  // The controls the player keeps on ("keepon" lines), and every switch that
  // stands for one of them, for the pistons that move an inner switch. Both
  // are written under the audio lock, away from the audio thread.
  std::set<Id> keptOn_;
  std::unordered_set<Id> keptSwitches_;
  bool keptSwitch(Id switchId) const { return !keptSwitches_.empty() && keptSwitches_.count(switchId) != 0; }
  void followKeptOn();
  // The one switch that stands for a control and all its copies here.
  Id keepSwitchFor(Id switchId) const {
    const Id id = midiSwitchFor(switchId);
    const auto it = switchTogether_.find(id);
    return it == switchTogether_.end() ? id : it->second;
  }
  // Whether this organ remembers anything at all; most do not, and they never
  // pay for a write.
  bool hasRememberedState_ = false;
  bool licenceConfirmed_ = false;
  // The encrypted samples the player chose to load the rest without, for
  // this organ: asked again only when a load holds more (#1775).
  int encryptedAccepted_ = 0;
  // When remembered state last moved, 0 for "nothing waiting".
  std::atomic<uint32_t> rememberedMovedAtMs_{0};
  // The defaults as they stand on disk, kept verbatim so that writing the
  // file for any other reason cannot rewrite them from whatever is loaded.
  juce::String globalBody_;
  bool organOwnsCombinationButtons_ = false;
  bool organOwnsLoading_ = false;  // the organ's file has an "ownloading" line
  // The loading values of a program never set, for a file that lacks them.
  std::map<juce::String, juce::String> factoryLoading_;
  std::map<juce::String, juce::String> sharedLoading() const;
  // A line of the global settings, by its key; false for a key of another kind.
  bool readLoadingLine(const juce::String& key, const juce::String& val);
  bool readArchiveLine(const juce::String& key, const juce::String& val);
  void applySharedLoading();
  bool writeGlobalFile() const;
  // The global file as this instance last read or wrote it, to see when
  // another instance has written it (#1486). Unset until the first.
  mutable juce::String globalSeen_;
  mutable bool globalSeenSet_ = false;
  // A favourite line of the global file read into `favs` or `offered`;
  // false for any other key.
  static bool readFavouriteLine(const juce::String& key, const juce::String& val, Favourites& favs,
                                std::set<std::string>& offered);
  // Reused every block so the audio thread never allocates one.
  juce::MidiBuffer outgoing_;
  // Page turns asked for and not yet sent, and the message, packed so the
  // audio thread reads it in one load.
  std::atomic<int> scorePagesForward_{0}, scorePagesBack_{0}, scorePagesTurned_{0};
  std::array<std::atomic<int>, kScoreCommandCount> scoreCommands_{};
  std::atomic<uint32_t> scorePage_{packScorePage(ScorePageMessage{})};
  static uint32_t packScorePage(const ScorePageMessage& m) {
    return static_cast<uint32_t>(m.kind & 3) | static_cast<uint32_t>(m.channel & 31) << 2 |
           static_cast<uint32_t>(m.forward & 127) << 7 | static_cast<uint32_t>(m.back & 127) << 14;
  }
  static ScorePageMessage unpackScorePage(uint32_t v) {
    ScorePageMessage m;
    m.kind = static_cast<int>(v & 3);
    m.channel = static_cast<int>(v >> 2 & 31);
    m.forward = static_cast<int>(v >> 7 & 127);
    m.back = static_cast<int>(v >> 14 & 127);
    return m;
  }
  void emitScorePageTurns();
  // Tagged input, filled by the device callbacks and drained by the audio
  // thread. A fixed ring so neither side allocates; a single producer per slot
  // is not guaranteed (several devices push), so the write index is atomic and
  // the whole thing is sized to make an overflow implausible rather than
  // impossible — a dropped message beats a blocked MIDI thread.
  // Long enough for the system exclusive messages consoles send for their
  // pistons (Johannus: 11 bytes) and registrations (a Rodgers bitfield: about
  // 44), and fixed, so a MIDI thread never allocates to hand one over (#210).
  static constexpr int kTaggedMidiBytes = 256;
  struct TaggedMidi {
    int deviceId = 0;
    uint8_t bytes[kTaggedMidiBytes] = {};
    int size = 0;
    // Which write this slot holds, plus one, stored after the bytes: the
    // reader takes a slot only once this says it is complete. Several
    // consoles push from their own MIDI threads, and reading a slot between
    // a writer claiming it and filling it replayed whatever message had
    // been there a lap of the queue before.
    std::atomic<uint32_t> ready{0};
  };
  static constexpr int kMidiQueueSize = 2048;
  // Half a megabyte, so on the heap: a processor built on a thread's stack
  // (a 1 MB stack on Windows) would not have room for it.
  std::unique_ptr<TaggedMidi[]> midiQueue_ =
      std::make_unique<TaggedMidi[]>(kMidiQueueSize);
  std::atomic<uint32_t> midiWrite_{0};
  uint32_t midiRead_ = 0;
  // What came before this place in the queue came while nothing could play: a
  // load, or the sound card closed.
  std::atomic<uint32_t> midiStale_{0};
  // Drain the tagged queue into `midi` before it is handled, so device-aware
  // and host-delivered messages take exactly the same path afterwards.
  void drainTaggedMidi(std::vector<std::pair<int, juce::MidiMessage>>& out);
  // Keys pressed and let go while nothing could play are over: they do not
  // sound, all at once, in the first block after it.
  void dropPassedNotes(std::vector<std::pair<int, juce::MidiMessage>>& out, size_t first, size_t count) const;
  std::vector<std::pair<int, juce::MidiMessage>> midiScratch_;
  // Where in the block each of midiScratch_ falls: the host's and a MIDI
  // file's messages carry their place; a console's arrive between blocks and
  // take the block's start. Voices started while one is handled begin there.
  std::vector<int> midiOffsets_;
  int eventOffset_ = 0;
  // The console the message being handled came from. Set as each message is
  // dispatched rather than threaded through every call, because only the note
  // path cares and threading it would touch a dozen signatures.
  int noteDeviceId_ = 0;
  // The channel of the message being handled, for the same reason, and the
  // note as the console sent it.
  int noteChannel_ = 0;
  int noteSent_ = 0;
  std::atomic<int> pickedChannel_{0};
  // Keyboards moved by pistons, and where they were before (#90).
  std::atomic<bool> pistonRouted_{false};
  std::atomic<bool> cancelResetsKeyboards_{false};
  std::atomic<bool> emptyCombinationsClear_{false};
  std::atomic<bool> stopsLeaveHeldNotes_{false};
  std::atomic<bool> sustainPedal_{false};
  // Audio thread: whether the pedal is down, and the keys let go under it.
  bool sustainDown_ = false;
  int sustainDevice_ = 0;  // the console it is down on
  bool sustainFromTake_ = false;  // a take being played put it down
  std::vector<PressId> sustainedKeys_;
  // A press the pedal holds alone, its key let go.
  bool onPedalAlone(PressId key) const {
    return std::find(sustainedKeys_.begin(), sustainedKeys_.end(), key) != sustainedKeys_.end();
  }
  // The keys of manuals with a Debounce, as contactPlays() left them.
  struct Contact {
    int device = -1, channel = 0, note = 0;
    bool down = false;     // as the organ was told
    bool waiting = false;  // it stands the other way since
    int velocity = 0;
    int ms = 0;
    double playedMs = -1.0e9;
  };
  std::array<Contact, 128> contacts_{};
  bool contactsWait_ = false;
  std::atomic<bool> learnNoiseFilter_{false};
  // Keys held while learning with the noise filter on, until one has been
  // held long enough. Audio thread only.
  struct HeldForLearn {
    bool used = false;
    MidiSource source;
    int value = 0;
    double sinceMs = 0.0;
  };
  std::array<HeldForLearn, 16> heldForLearn_{};
  // When each recent message last arrived, by its source and value (#1029):
  // a message that comes kRepeatRun times in a row, each within kRepeatMs of
  // the last, is a console's own background traffic, a scan of its stops or
  // a status repeated, and a learn or Listen never takes it. A tab pressed
  // twice is still a player. Audio thread only.
  struct RecentMessage {
    uint64_t key = 0;  // 0 is an empty slot
    double atMs = 0.0;
    int run = 0;
  };
  std::array<RecentMessage, 64> recentMessages_{};
  static constexpr double kRepeatMs = 500.0;
  static constexpr int kRepeatRun = 3;
  // The slot of the message just recorded, so a capture that sees it can
  // start its count again.
  RecentMessage* lastRecent_ = nullptr;
  // Records the message and says whether it is in such a run.
  bool repeatsQuickly(const MidiSource& source, int value);
  // The keys whose press a capture took (a learn, Listen, a key pick), by
  // channel and note. Only their releases are the capture's; the release of
  // a key the organ received reaches the organ. Audio thread only; cleared
  // by Panic, and with the engine stopped by a load and releaseResources().
  std::bitset<16 * 128> takenNotes_;
  static size_t takenIndex(int channel, int note) {
    return static_cast<size_t>((channel - 1) & 15) * 128 + static_cast<size_t>(note & 127);
  }
  // The same for controllers, by channel and number: a button's 0 belongs to
  // the learn that took its press, and the sustain pedal let go during a
  // learn reaches the organ.
  std::bitset<16 * 128> takenControllers_;
  // Where each controller moved last, to tell a pedal on its way from a
  // button: a pedal goes through every value between its ends, and a control
  // that acts once a press is pressed once by it. Audio thread only.
  struct MovingPlace {
    uint32_t key = 0;  // 0 is an empty place
    MovingController way;
  };
  std::array<MovingPlace, 64> movingControllers_{};
  // The value the controller comes from while it is on its way, else -1.
  int controllerFrom(int deviceId, int channel, int number, int value);
  // The further controls one message works (MidiMap::crossActions).
  std::array<MidiAction, MidiMap::kMaxCrossActions> crossScratch_{};
  // The capture beside the map's learn: KeyboardLearn, KeyPick, Listen or
  // ListenPair, else None. Set on the message thread under the audio lock;
  // the audio thread ends a Listen or a KeyPick that has answered.
  std::atomic<MidiCapture> capture_{MidiCapture::None};
  // A learn the audio thread has taken and the message thread has still to
  // write into the map: the press for a map learn, the two keys for a
  // keyboard learn. The capture it ends still waits for the windows until
  // then; the MIDI handling plays on as if none waited.
  std::atomic<bool> takePending_{false};
  MidiCapture takenFor_ = MidiCapture::None;
  MidiSource takenSource_;
  uint32_t learnedCount_ = 0;
  uint32_t litLearned_ = 0;
  std::vector<DeviceProfile> deviceProfiles_ = standardDeviceProfiles();
  MidiBinding lastLearned_;
  bool askOnLearnConflict_ = false;
  std::optional<LearnConflict> learnConflict_;
  // Generals, divisionals and reversibles for every organ; 0 generals: each
  // organ keeps its own (#1509).
  // Generals, divisionals, reversibles and scoped pistons; the last is -1
  // until a count of them is kept.
  int sharedCounts_[4] = {0, 0, 0, -1};
  // The divisionals learned or cleared in Settings with no organ loaded, each
  // as its manual times 100 and its piston, 0 for the cancel. They are the
  // console's from then on, as the generals are: every organ follows it,
  // whatever button it was saved with (#1910).
  mutable std::set<int> consoleDivisionals_;
  void applySharedPistonCounts();
  void keepSharedPistonCounts();
  // The capture the MIDI handling acts on: none while a taken learn waits to
  // be written. One atomic load while nothing waits.
  MidiCapture liveCapture() const {
    const MidiCapture c = capture_.load(std::memory_order_acquire);
    if (c == MidiCapture::None && !midiMap_.learning()) return MidiCapture::None;
    if (takePending_.load(std::memory_order_acquire)) return MidiCapture::None;
    return c != MidiCapture::None ? c : MidiCapture::MapLearn;
  }
  // Whether a capture takes a press from this device: a key pick only from a
  // console.
  static bool capturesFrom(MidiCapture c, int deviceId) {
    return c != MidiCapture::None && (c != MidiCapture::KeyPick || deviceId > 0);
  }
  // Audio thread: keeps a press for the waiting map learn.
  void takeForMapLearn(const MidiSource& source);
  // Audio thread: a key for the waiting keyboard learn, the low one first.
  void takeKeyboardKey(int deviceId, int channel, int note);
  // Message thread, under the audio lock: writes a taken learn into the map.
  void applyTakenCapture();
  // Message thread, under the audio lock: a taken learn is written, and then
  // no capture waits.
  void endCaptureLocked();
  bool learningFrom(int deviceId) const { return capturesFrom(liveCapture(), deviceId); }
  void holdForLearn(const MidiSource& source, int value);
  void learnHeldKeys();
  void learnFromPress(const MidiSource& source, int value);
  bool combinationsOnTop_ = false;
  int combinationsView_ = 0;
  int combinationsFolded_ = 0;
  int frameButtons_ = 0;
  std::atomic<bool> cacheWhilePlaying_{false};
  static inline std::atomic<bool> playsWhileLoading_{false};
  std::atomic<bool> playWhileLoading_{playsWhileLoading_.load()};
  std::atomic<bool> keepMostUsed_{true};
  // Audio blocks begun, for the sample library to give memory back by.
  std::atomic<uint64_t> blocksBegun_{0};
  std::atomic<int> loadFirst_{static_cast<int>(LoadFirst::LastSession)};
  PlayedPipes played_;  // this organ's record as it was read at the load
  uint32_t playedSaved_ = 0;  // this session's strikes at the last save
  double playedSavedMs_ = 0.0;
  // This session's strikes of the pipes whose table was made again since.
  std::unordered_map<Id, uint32_t> struckBefore_;
  std::unordered_map<Id, uint32_t> struckPipes() const;
  void readPlayedPipes();
  // Samples still on their way in at the last block: the audio thread's own.
  std::atomic<bool> samplesComing_{false};
  std::atomic<bool> countPlayed_{true};
  std::atomic<bool> showLoadedStops_{true};
  std::atomic<bool> tuneAtLoad_{true};
  // The pipe each sample is retuned for: the first that plays it as its own.
  struct BakeOwner {
    const Pipe* pipe = nullptr;
    const PipeLayer* layer = nullptr;
    const SampleRef* ref = nullptr;
    double pipeHz = 0.0;
  };
  std::unordered_map<Id, BakeOwner> bakeOwners_;
  // The shelves filtered into each retuned sample at load (#1749): transition
  // kHz, width in percent, dB. 0 kHz for the harmonic level's, placed at the
  // recording's pitch once its file is read (bakeShelvesFor).
  std::unordered_map<Id, std::vector<std::array<double, 3>>> bakeShelves_;
  // Before the samples load: who each sample is retuned for, and the loader
  // told to ask bakeRatioFor. Nothing when the setting is off.
  void resolveTuning();
  void armBake();
  // The organ's own A where the definition states none, read from its A
  // pipes: `hzOf` gives what a sample holds, its pipe's nominal pitch in
  // hand. True when it moved the base pitch.
  bool findOwnPitch(const std::function<double(const SampleRef&, double)>& hzOf);
  // The same before the samples load, from the notes their files state: the
  // retuning at load then aims at the pitch the organ plays at. Without it
  // the samples were retuned for 440 Hz and every voice interpolated again.
  void findOwnPitchBeforeLoad(const std::string& organRootDir);
  bool ownPitchFromFiles_ = false;
  // The ratio a sample is retuned by, its file's note in hand: what its
  // pipe's note-on asks of it. 1 for a sample to leave as recorded. Read-only,
  // called on the loading threads while nothing else touches the model.
  double bakeRatioFor(Id sampleId, double fileMidiNote) const;
  // The pitch a sample's file holds, its note in hand, as the voices will
  // read it; 0 when it states none.
  double bakeFileHz(const BakeOwner& owner, double fileMidiNote) const;
  // The shelves to filter into a retuned sample, its file's note in hand
  // (#1749); none to leave them to the voices.
  std::vector<std::array<double, 3>> bakeShelvesFor(Id sampleId, double fileMidiNote) const;
  SampleLibrary::CacheMode cacheMode_ = SampleLibrary::CacheMode::PerOrgan;
  std::optional<SampleLibrary::CacheMode> cacheOverride_;
  int releaseCutoffDb_ = -90;
  int releaseXfadeMinMs_ = 0;
  int releaseCurve_ = 0;
  ShortNoteRelease shortNoteRelease_ = ShortNoteRelease::Recorded;
  // MASTERPIECE_BLOCKLOG=<file>: every block's stages timed, with its note-ons,
  // note-offs and voices, kept in memory made at start and written to the
  // file when the program closes. For finding what a late block spent its
  // time on; without the variable, a flag test per block.
  struct BlockRecord {
    float totalUs, preUs, midiUs, controlsUs, windUs, renderUs, dspUs, budgetUs;
    int noteOns, noteOffs, activeBefore, activeAfter, stolen;
    // The render threads (VoiceEngine::BlockTrace), the audio thread's own
    // processor time, and page faults in the block.
    float waitUs, lagUs, workerWallUs, workerCpuUs, stolenUs, audioCpuUs;
    int jobs, faults;
  };
  std::vector<BlockRecord> blockLog_;
  size_t blockLogCount_ = 0;
  std::string blockLogPath_;
  double blockWindUs_ = 0.0;
  void writeBlockLog();
  // The streamed releases' rings: sized at each load from timed reads of the
  // organ's files, or at the length the player chose (0: Automatic).
  double releaseBufferSeconds_ = 0.0;
  TailReadCost tailReadCost_;
  void sizeStreamRings();
  // Whether this load can stream: releases streamed, or samples held only in
  // part. Rings are made for every voice when it can.
  bool loadCanStream() const;
  // The pool this many voices make fitted to what the system has free: fewer
  // voices, never a pool the system cannot give.
  // What a new voice pool may take: the memory free, less the reserve, plus
  // what the pool in place holds, which goes when the new one is built. -1
  // when the system gives no figure. Through memoryProbe when one is set.
  int64_t roomForPool() const;
  int voicesThatFit(int voices, bool rings, bool codedWindows) const;
  double ringThatFits(double wanted) const;
  // The ceiling and the watchdog for the samples of this load, with the
  // organ's own loading choices in force.
  void armLoadBudget(bool graphicsOnly);
  std::atomic<bool> skipCacheSave_{false};
  // The cache-deciding choices, as one string to compare, and what the
  // loaded organ was loaded with.
  std::string cacheChoices() const;
  std::string cacheChoicesAtLoad_;
  // How many voices sounded in the last block, for the cache write that waits
  // for silence.
  std::atomic<int> soundingVoices_{0};
  mutable std::atomic<int64_t> lastPlayedMs_{-kPlayedForMs};  // beingPlayed()
  std::atomic<int> highestVoices_{0};
  // The voice limit that follows the computer (#1388): the controller is the
  // audio thread's; the rest is read by the window.
  void followBlockLoad(int permille);
  void applyFullClock();
  AutoVoiceLimit autoVoices_;
  bool limitedForLoad_ = false;  // the automatic limit on while samples come in; audio thread
  std::atomic<bool> autoVoicesOn_{false}, autoVoicesReset_{false}, blockRendered_{false};
  std::atomic<int> autoVoiceCap_{0}, voicesInTime_{0};
  // The engine's limit as the player set it (setPolyphonyLimit), 0 the pool.
  std::atomic<int> playerVoiceLimit_{0};
  // Read on the audio thread, where console and MIDI pistons are pressed.
  std::atomic<bool> setOffAfterStore_{false};
  // Classic by default; the event network, experimental, in Settings > Performance.
  std::optional<OrganNetwork::Kind> networkOverride_;
  bool leaveBassAndMelody_ = false;
  bool pistonsStayLit_ = false;
  std::atomic<bool> showPlayedKeys_{true};
  std::array<std::atomic<int>, 17> channelDevice_{};  // by channel 1..16, see lastDeviceOnChannel
  std::atomic<uint32_t> unplayedNote_{0};   // device << 8 | channel, see lastUnplayedNote
  std::atomic<uint32_t> unplayedCount_{0};
  std::atomic<bool> narrowStrips_{false};
  std::atomic<bool> smallPagesFill_{false};
  std::atomic<bool> touchScreen_{false};
  std::atomic<bool> rememberWindowPlaces_{true};
  std::atomic<DisplayMode> displayMode_{DisplayMode::Simple};
  // See storeTarget(). Written where a piston or step is chosen, under the
  // audio lock or on the audio thread; read under the lock.
  StoreTarget storeTarget_;
  std::atomic<bool> fasterEngine_{fasterEngineByDefault()};
  // setRealtimeThreads(): the switch, the device's workgroup, the length of a
  // block, which the scheduler is told a share may take, and a count moved on
  // each change, which the audio thread compares with the one it last saw.
  // On wherever the system has them, since 0.9.0.
  std::atomic<bool> realtimeThreads_{realtimeThreadsSupported()};
  std::atomic<bool> everyProcessor_{true};
  std::atomic<bool> quickSleep_{false};
  std::atomic<bool> fullClock_{true};
  ClockKeeper clockKeeper_;
  std::atomic<bool> benchThroughCard_{true};
  std::atomic<int> renderSharing_{0};
  std::atomic<int> prefetchVoices_{4};
  juce::String lastPerformanceCheck_;  // message thread
  // setBindThreads(), setRenderThreadsChosen().
  std::atomic<bool> bindThreads_{false};
  std::atomic<int> renderThreadsChosen_{0};
  std::mutex workgroupMutex_;
  juce::AudioWorkgroup workgroup_;
  std::atomic<double> blockSeconds_{0.0};
  std::atomic<uint32_t> realtimeGeneration_{0};
  uint32_t audioThreadGeneration_ = 0; // the audio thread's own
  std::atomic<int> audioThread_{0};    // a realtime::AudioThread
  void realtimeHere(); // on a render worker, from the engine's hook
  juce::StringArray ownInputs_, inputsOff_;
  // Per device id, whether its messages are dropped: read on MIDI threads.
  static constexpr int kMaxMutedDevices = 64;
  std::array<std::atomic<bool>, kMaxMutedDevices> deviceMuted_{};
  std::vector<MidiMap::KeyboardBinding> routingBeforePistons_;
  std::vector<Id> routeScratch_;
  void routeFromControl(const MidiAction& action);
  void restoreRouting();
  // Listen for the MIDI window. heard_ is written by the audio thread before
  // heardReady_ is released, and read by the window after it is acquired.
  std::atomic<bool> heardReady_{false};
  int midiListen_ = 0;  // the number of the last listening begun; message thread
  bool listenIs(int which) const { return which == 0 || which == midiListen_; }
  MidiSource heard_;
  int heardValue_ = 0;
  // Listening for an on and an off (#927): the off is kept beside the on.
  std::atomic<int> pairStep_{0};
  MidiSource heardOff_;
  int heardOffValue_ = 0;
  void hearForListen(const MidiSource& source, int value);
  // The value each send last went out with, by its place in the map's list;
  // -1 sends the current state on the next block; kTakeStateQuietly takes it
  // without sending. Kept for the rows a change leaves alone.
  static constexpr int kTakeStateQuietly = -2;
  std::vector<int> sentValues_;
  // Each console display's line as last sent, by its kind, number and output,
  // for the sends that write part of it (MidiSend::start, #1012).
  std::map<std::tuple<int, int, std::string>, std::string> displayLines_;
  // Keys played on a manual that sends them on, by key id, so the note-off
  // goes out on the note the note-on did.
  std::unordered_map<PressId, std::pair<Id, int>> keySends_;
  // sysExOnly: the system exclusive sends alone, which go first after a load:
  // a controller's mode message comes before the lamps it lights.
  void emitSends(bool sysExOnly = false);
  // The sends that repeat this message take the switches' state unsent.
  void holdEchoOf(const MidiSource& source);
  // A combination button's lamp: 1 lit, 0 dark, -1 for a target that has
  // none. A player's general or divisional is lit while it is the one
  // recalled or stored last, the setter while it is on, "pedal combinations
  // coupled" while it is on.
  int pistonLamp(MidiTargetKind kind, Id id) const;
  // The same for every target with a lamp: a switch and the recorder too.
  int lampOf(MidiTargetKind kind, Id id) const;
  // The master volume as a console's 0..127: full is 0 dB, nothing is
  // silence, even in dB over the lower 40 (#1012).
  void setMasterVolumeFromMidi(int value);
  int masterVolumeForMidi() const;
  // The stepper's place for a display: "Level 3, gen. 2" in levels of
  // generals, "Frame 012" in the sequencer, "-" before any.
  // A console display's text (#1012): the organ, the temperament, the
  // pitch, the transposer, the sequencer's frame (in levels, the level and
  // the general), the metronome.
  std::string consoleText(int which) const;
  // With stop changes sent on the output, the lamps of the combination
  // buttons learned on a note or a controller, as the stops' are: sent when
  // they change, and all of them after a load (#565). -1 sends on the next
  // block; by the place in the map's list of mappings.
  void emitPistonLamps();
  std::vector<int> pistonLamps_;
  void sendKey(Id keyboard, int midiNote, int velocity, bool on);
  // Where each held key switch came from: a key can be a switch with no note
  // sounding, on an organ played through its pallets.
  struct KeyOrigin {
    int channel = 0, device = 0, sentNote = 0;
  };
  std::unordered_map<PressId, KeyOrigin> heldKeySwitchOrigin_;
  // Release everything played from this channel of this device -- what All
  // Notes Off and its relatives mean, per the MIDI standard.
  void releaseChannel(int channel, int deviceId);
  // The manual being learned, and the first key pressed for it. 0 means not
  // learning; -1 for the note means the low key is still to come. The manual
  // and its row are set on the message thread; the keys by the audio thread.
  std::atomic<Id> keyboardLearn_{0};
  std::atomic<int> keyboardLearnLow_{-1};
  int keyboardLearnHigh_ = -1;
  int keyboardLearnRow_ = -1;
  int keyboardLearnDevice_ = 0;
  int keyboardLearnChannel_ = 0;
  // When the first key came, on the audio clock, and whether the same key
  // pressed again asked for the whole keyboard (D#1757).
  double keyboardLearnLowAtMs_ = 0.0;
  bool keyboardLearnWhole_ = false;
  // Reused every block: matching a key against the manual bindings must not
  // allocate on the audio thread.
  std::vector<MidiMap::KeyHit> keyHits_;
  // Wall clock for the current block, for debouncing chattering contacts.
  double blockTimeMs_ = 0.0;
  juce::File loadedOdf_;
  // Cleared on destruction: a project's organ load, queued on the message
  // thread, runs only while the processor is there.
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
  struct LoadingChoice {
    juce::File organ;
    SampleStorage storage = SampleStorage::Float32;
    bool mono = false, stream = false, code = false;
    SplitRiceLevel level = SplitRiceLevel::Medium;
    LossyLevel lossy = LossyLevel::None;
    int64_t streamHead = 0, preload = 0;
    int streamHeadPercent = 0;
    double releaseBuffer = 0.0;
    // How many notes of a rank are loaded: 1 for every note, 2 for every
    // second, 3 for every third.
    int sparse = 1;
    // The program couplers: chosen on the same tab, and lost with the rest
    // when the organ's own settings are read again at the load.
    bool programCouplers = false;
    bool bassCouplers = false;
    bool goTremulantPitch = false, goSwellFilter = false;
    EngineSwitch engine;
    // The rest of the tab's choices the organ's file also holds (#591): the
    // sample rate and the releases.
    double rate = 0.0;
    SampleLibrary::ReleaseChoice releases{};
    int releaseMs = 0, releaseCutoffDb = 0;
    bool monoPedal = false, shortReleases = false;
  };
  std::optional<LoadingChoice> sessionLoading_;
  bool monoPedal_ = false;
  // Noise ranks keyed by the switch that fires them, built once at
  // prepareToPlay so a switch flip never walks every rank on the audio thread.
  std::unordered_map<Id, std::vector<Id>> noiseRanksBySwitch_;
  // Scratch reused every note-on so the audio thread never allocates.
  std::vector<ResolvedPipe> resolveScratch_;
  // (channel, key) -> the note id its voices were started under, so note-off
  // can find them again.
  // A key that is down, and enough about it to work out again what it should
  // be sounding. Needed because the registration can change under a held note:
  // on a real organ, drawing a stop while a key is down makes that rank speak,
  // and pushing it in silences it, without touching the key.
  struct HeldNote {
    uint64_t id = 0;      // groups this key's voices
    Id keyboard = 0;
    int midiNote = 60;
    int velocity = 64;
    // Where the press came from, so a channel's All Notes Off can find the
    // notes that are that channel's and leave every other manual alone.
    int channel = 0;
    int device = 0;
    int playedNote = 60;  // the key as played, for the drawn manual
    // Where it stood among the keys held on its keyboard when its voices were
    // last worked out (CouplerMatrix::kLowestHeld / kHighestHeld): what a
    // bass or melody coupler carried for it.
    int extreme = 0;
    int sentNote = 60;  // as its console sent it, which the release names
  };
  // Where a key stands among those held on its keyboard, itself included.
  int extremeFor(Id keyboard, int midiNote) const;
  // A key went down or up on this keyboard: the keys still held there whose
  // standing changed gain or lose what the bass and melody couplers carry.
  void reflowExtremes(Id keyboard);
  // A chord's keys arrive a few milliseconds apart, and each in turn was the
  // top of it: a melody coupler played them one after the other, an arpeggio,
  // and again on the way up (#355). The top and the bottom are taken again
  // once a manual's keys have been still this long.
  static constexpr double kExtremeSettleMs = 25.0;
  void scheduleExtremes(Id keyboard);
  void settleExtremes();
  std::vector<std::pair<Id, double>> extremesDue_;  // keyboard, when
  // Fixed room made at prepareToPlay, so a press and a release on the audio
  // thread never allocate; kSoundingNotes keys held at once is far more than
  // hands, feet and a sustain pedal hold. The walks over it read no order.
  static constexpr size_t kSoundingNotes = 4096;
  FixedKeyMap<HeldNote> soundingNotes_;
  // Event mode's keys as pressed, channel and device included: All Notes Off
  // on one channel lets go of that channel's keys only (#33), and a manual
  // switch moves the keys held on its channel.
  std::unordered_map<PressId, HeldNote> eventKeyOrigin_;
  // Which keys are down on which manual, by manual id (low six bits) and key.
  // Written on the audio thread where a note starts or stops on a manual,
  // read by the drawn manuals, so a key lights on the manual it reached
  // whatever device or channel brought it (#240).
  std::array<std::atomic<uint64_t>, 64 * 2> keysDown_{};
  std::array<std::atomic<uint64_t>, 64 * 2> keysStruck_{};  // down since the console looked
  std::array<std::atomic<uint64_t>, 64 * 2> keysCoupled_{};
  // The keyboard played for each division, for showing what a coupler reaches.
  std::vector<std::pair<int, Id>> keyboardOfDivision_;
  double nextCoupledKeysMs_ = 0.0;
  void updateCoupledKeys();
  void setKeyDown(Id keyboard, int note, bool down);
  // The keys held on a channel whose manual a piston is switching, to strike
  // again on the new one. Reserved at prepare, so the switch does not allocate.
  std::vector<std::pair<PressId, HeldNote>> rerouteScratch_;
  // The registration the sounding notes were started with, owned by the audio
  // thread, so a change can be told from what is already playing.
  std::unordered_set<Id> appliedStops_;
  std::atomic<bool> stopsChanged_{false};
  std::vector<Id> stopDiffScratch_;
  std::unordered_set<Id> stopSetScratch_;

  // Start the voices one key press asks for, drawing only on `stops`. The
  // whole registration when a key is struck; only what just moved when a stop
  // changes under a key already down. Returns whether any pipe answered.
  // `extreme`: see HeldNote. `strike`: the key itself went down, so its key
  // noises sound too; a stop drawn under a held key moves no key.
  bool startVoicesForKey(Id keyboard, int midiNote, int velocity,
                         uint64_t noteId, const std::unordered_set<Id>& stops, int extreme = 0,
                         bool strike = false);
  // Bring the sounding notes into line with the registration.
  void applyStopChangeToHeldNotes();
  // Every layer of one pipe, under `noteId`. `once`: an action noise, which
  // plays its recording out as it was made and is never held or joined.
  bool startPipeLayers(const Pipe& pipe, Id rankId, int midiNote, int velocity,
                       uint64_t noteId, bool once = false);
  // The parts of it. Those that are const only read, so the render threads
  // share a chord's between them.
  int attackFor(const Pipe& pipe, const PipeLayer& layer, int velocity) const;
  int busForStart(const Pipe& pipe, Id rankId, int busIndex);
  const PipeStart& pipeStartOf(const Pipe& pipe, PipeStart& found) const;
  // The counts that seed a voice's random walks, 0 for a walk it has not.
  struct StartSeeds {
    static constexpr uint8_t kDrift = 1, kAir = 2, kTrem = 4;
    uint64_t drift = 0, air = 0, trem = 0;
  };
  uint8_t seedsWanted(const Pipe& pipe, const PipeStart& at) const;
  StartSeeds drawSeeds(uint8_t wanted);
  void describeStart(VoiceStart& vs, const Pipe& pipe, const PipeLayer& layer, Id rankId, int attackIndex,
                     int velocity, const PipeStart& at, int busIndex, int mixBus, const StartSeeds& seeds,
                     bool once) const;

  // The pipes one instant of the network starts or stops, a chord's worth at
  // a time, shared out among the render threads in parts of a few pipes
  // (VoiceEngine::chordsTogether). A part has room for so many voices; a pipe
  // past it, or with something of its own to see to, goes one by one.
  static constexpr size_t kChordPipes = 2048, kPartPipes = 16, kPartVoices = 64;
  static constexpr uint8_t kAlone = 255;
  struct ChordVoice {
    const Pipe* pipe = nullptr;
    const PipeLayer* layer = nullptr;
    const SampleBuffer* sample = nullptr;
    StartSeeds seeds;
    Id rank = 0;
    int attack = 0, bus = 0, mixBus = 0;
    int slot = -1;
    uint8_t wanted = 0;  // the seeds
  };
  struct Chord {
    MasterpieceProcessor* owner = nullptr;
    const NetworkPipe* pipes = nullptr;
    const int32_t* which = nullptr;
    size_t count = 0;
    const NetworkPipe& pipe(size_t k) const { return pipes[static_cast<size_t>(which[k])]; }
    // f(k, the first of its voices, how many or -1 for one that goes alone)
    // for each pipe of a part, or of every part.
    template <class F>
    void eachVoices(size_t part, F&& f) const {
      ChordVoice* v = owner->chordVoices_.data() + part * kPartVoices;
      for (size_t k = part * kPartPipes; k < std::min(count, (part + 1) * kPartPipes); ++k) {
        const int voices = owner->chordCounts_[k] == kAlone ? -1 : owner->chordCounts_[k];
        f(k, v, voices);
        v += std::max(0, voices);
      }
    }
    template <class F>
    void eachVoices(F&& f) const {
      for (size_t part = 0; part * kPartPipes < count; ++part) eachVoices(part, f);
    }
  };
  bool chordsTogether_ = true;
  std::vector<ChordVoice> chordVoices_;  // kPartVoices a part
  std::vector<uint8_t> chordCounts_;     // how many of them each pipe has, or kAlone
  std::vector<int32_t> chordSlots_;      // the voices a part lets go, kPartVoices a part
  void makeChordRoom();
  void startPipes(Chord& chord);
  void stopPipes(Chord& chord);
  // `before`: the tasks of `part` that come before those of the chord's parts,
  // each one thread's for the whole chord.
  void shareChord(Chord& chord, void (*part)(void*, int), int before = 0);
  void fetchPart(const Chord& chord, size_t first, size_t last) const;
  void describeChordVoice(const ChordVoice& v, VoiceStart& vs) const;

  // Key and stop action noises written as StopRank rows (#998); see
  // StopRankEntry::actionType. Each sounds as a voice of its own under a note
  // id nothing releases, so a key let go at once still sounds its whole
  // "in" noise.
  void buildActionNoises();
  // A key's noise rows for `effect` in this division note.
  void playKeyNoises(int divisionId, int midiNote, int effect, int velocity);
  // Whether a reached division note goes in through its input switch, where
  // divisionInputMoved sounds it, noises and all.
  bool reachesThroughInput(const ExpandedNote& reached) const;
  // The key going up: its "out" noises, in the divisions it reaches now.
  void keyUpNoises(const HeldNote& held);
  // The stops' own rows: a click as each is drawn or pushed in, and a sound
  // that runs while it is drawn (a blower).
  void followStopActionNoises();
  struct StopActionNoise {
    Id rankId = 0;
    int effect = 0;
    const Pipe* pipe = nullptr;
  };
  std::unordered_map<Id, std::vector<StopActionNoise>> stopActionNoises_;
  // The stops the action noises last saw drawn, and the running sound of
  // each drawn stop that has one. Unprimed after a load or a new device:
  // the first look starts the running sounds and clicks nothing.
  std::unordered_set<Id> noiseStops_;
  std::unordered_map<Id, uint64_t> stopNoiseNotes_;
  bool noiseStopsPrimed_ = false;
  bool hasKeyNoises_ = false;
  std::vector<ResolvedPipe> keyNoiseScratch_;
  std::vector<ExpandedNote> keyUpScratch_;
  // The key noises started at this moment, so a key reached twice at once
  // sounds once (playKeyNoises).
  struct KeyNoiseStart {
    Id pipeId = 0;
    int divisionId = 0;
    int midiNote = 0;
    bool operator==(const KeyNoiseStart& o) const {
      return pipeId == o.pipeId && divisionId == o.divisionId && midiNote == o.midiNote;
    }
  };
  std::vector<KeyNoiseStart> keyNoisesNow_;
  // The moment they started at: the block, counted by processBlock, and the
  // event's offset in it.
  uint64_t blockSerial_ = 0;
  uint64_t keyNoisesBlock_ = 0;
  int keyNoisesOffset_ = -1;

  // Pallet-driven pipework. Some organs reach their pipes through the switch
  // network instead of through StopRank: a key is a switch, the key switch is
  // wired through the stop's switch to a pallet switch, and the pipe speaks
  // while its pallet is engaged. Alessandria, Erfurt and Swieta Lipka declare
  // no StopRank at all, and every set we have tested sounds its key and stop
  // action this way. The network already follows the wiring, so the pipes only
  // have to answer the pallet switches it moves.
  //
  // Only ranks that no StopRank reaches are indexed. A pipe reached both ways
  // would otherwise speak twice.
  void buildPalletIndex();
  // A composite definition's packages that come with other organs (#289):
  // looked for among the archives beside the organ, joined to its archive,
  // and remembered beside its files. Returns the packages found this way.
  std::set<std::string> joinPackagesFromElsewhere(std::shared_ptr<OrganArchive>& archive,
                                                  const std::string& root,
                                                  const std::string& archivePath,
                                                  std::vector<OrganArchive>& joinedSets);
  // Fills artworkRoots_ with the places that hold the console images `root`
  // lacks: the definition's own root, the folders packages were found in, and
  // the archives joined to the organ, whose images are unpacked once into
  // Artwork/<identity> beside Packaged. `joinedSets` empty: the archives the
  // last load kept in joined-packages.txt, with nothing unpacked.
  void findConsoleImages(const std::string& root, const std::string& definitionRoot,
                         std::vector<OrganArchive> joinedSets);
  std::vector<std::string> artworkRoots_;
  // The stops whose switch leads, through the wiring, to the pallet of a
  // pipe the set ships (#304): Nowa Ruda names no rank under any stop, and
  // its stops reach their pipes only that way.
  void findPalletStops();
  std::unordered_set<Id> palletStops_;
  // The stops whose switch works a coupler or a tremulant: a GrandOrgue set
  // lists its couplers and tremulants with the stops, with no ranks (#490).
  // A tremulant stop with ranks of its own, a motor noise, is one too (#552).
  void findControlStops();
  std::unordered_set<Id> controlStops_;
  void fireMovedStages();
  // False while a load is rebuilding the stage table; see loadOrgan().
  std::atomic<bool> stagesReady_{false};
  // A load rebuilds the whole engine on the loading thread: the settings and
  // mixer routing, the model, the wind, the switches, the couplers, the
  // voices. The audio thread must touch none of it meanwhile -- a crash
  // report showed WindSolver::integrate() reading what WindSolver::reset()
  // was freeing. While suspended, processBlock outputs silence and returns at
  // once; the loader, having set the flag, waits for any block already
  // running to finish before it changes anything (EngineSuspension).
  //
  // Both are sequentially consistent: the audio thread counts itself in
  // BEFORE reading the flag, the loader sets the flag BEFORE reading the
  // count, so one of them always sees the other.
  std::atomic<bool> engineSuspended_{false};
  std::atomic<int> inAudioCallback_{0};
  std::atomic<uint64_t> blocksSkippedForLoad_{0};
  struct EngineSuspension {
    explicit EngineSuspension(MasterpieceProcessor& p);
    ~EngineSuspension();
    MasterpieceProcessor& proc;
  };
  // What prepareToPlay rebuilds, run by it and by a load.
  void prepareEngine(double sampleRate, int samplesPerBlock);
  // Held by prepareToPlay, releaseResources and a load as each rebuilds the
  // engine. While a load holds the engine, a device change is kept in
  // pendingRate_ and pendingBlock_ for the load to take.
  struct LoadHoldsEngine {
    explicit LoadHoldsEngine(MasterpieceProcessor& p);
    ~LoadHoldsEngine();
    MasterpieceProcessor& proc;
  };
  std::mutex prepareMutex_;
  int loadHoldsEngine_ = 0;  // loads holding it: an archive's load holds it inside its own
  bool preparePending_ = false;
  double pendingRate_ = 0.0;
  int pendingBlock_ = 0;
  // A device change that came during the load, taken at the load's own
  // prepare; prepareMutex_ is held.
  void takePendingPrepare();
  // False until a load has finished; pallets start no voices before then.
  std::atomic<bool> palletsLive_{false};
  // Set with palletsLive_: the first block after a load opens the pallets of
  // switches that came up engaged -- a blower that runs from the start.
  std::atomic<bool> palletsOpenEngaged_{false};
  // Set when a load has finished: the first block after it starts timing the
  // organ's Willis and inertia linkages (#811). The load itself settles them
  // at once, so the organ comes up ready to play.
  std::atomic<bool> timeLinkages_{false};
  // Set with palletsLive_: the first block after a load sends every lamp
  // learned on the console as the new organ stands.
  std::atomic<bool> lampsAfterLoad_{false};
  // Set with lampsAfterLoad_ when the samples were loaded: a load for the
  // console only (Organ settings on an organ's first opening) leaves the
  // load message for the load that follows it (#764).
  std::atomic<bool> loadMessageDue_{false};
  void sendLampsAfterLoad();
  void palletMoved(Id switchId, bool engaged);
  // Pallet switch -> the pipes it opens, with their rank.
  std::unordered_map<Id, std::vector<std::pair<Id, const Pipe*>>> palletPipes_;
  // (keyboard, note) -> the switch that key IS, for organs that declare one.
  std::unordered_map<int, Id> keySwitchByKey_;
  void indexKeySwitches();
  // The same switches as a set, for the noise path: a key-action noise fired
  // by a KEY switch belongs to the strike and takes its velocity, while one
  // fired by a stop switch is a mechanical event at a fixed touch.
  std::unordered_set<Id> keySwitchIds_;
  // The key switches held down, by the same key id soundingNotes_ uses, so a
  // note-off finds the switch its note-on engaged.
  std::unordered_map<PressId, Id> heldKeySwitches_;
  // Open pallets and the note id their voices sound under. Reserved at load
  // to the number of pallets, so opening one does not allocate.
  std::unordered_map<Id, uint64_t> palletNotes_;
  // The strike velocity of the key that is moving the network now.
  int palletVelocity_ = 100;
  // A coupler carries a note to a division (or a keyboard) whose own key was
  // never pressed, so nothing opens the pipe there: the organ reaches its
  // pipework by pressing the key, and no key was pressed. The organ's own
  // answer is the switch that carries that note in - the division's input
  // switch, or the destination keyboard's key - and the coupler closes it the
  // way a key does.
  //
  // It closes it through a switch of the engine's own, wired to the organ's
  // switch the way the key is. The wiring then decides what opens, as it
  // does for a key, and a key and a coupler can hold the same input at once:
  // the network releases a destination only when no other wire into it is
  // still holding it.
  struct CoupledInputKey {
    Id couplerSwitch = 0;
    Id destination = 0;
    int midiNote = 60;
    bool operator<(const CoupledInputKey& other) const {
      if (couplerSwitch != other.couplerSwitch) return couplerSwitch < other.couplerSwitch;
      if (destination != other.destination) return destination < other.destination;
      return midiNote < other.midiNote;
    }
  };
  struct CoupledInput {
    Id own = 0;             // the engine's own switch
    Id input = 0;           // the division's input switch it closes
    bool rankless = false;  // no stop of the division names a rank
  };
  std::map<CoupledInputKey, CoupledInput> coupledInput_;
  // Divisions played through their inputs alone (#1228): a key, a coupler
  // and a program coupler all close their inputs. Built by
  // buildCouplerInputs, read by buildProgramCouplers.
  std::unordered_set<Id> inputOnlyDivisions_;
  // Which note holds which of the engine's switches, so the last note out
  // closes what it opened. Reserved at load: the audio thread adds to it.
  std::vector<std::pair<uint64_t, Id>> coupledHeld_;
  // The moves the couplers asked for, made once the walk that asked for them
  // is over. Moving a switch while keys are held reflows every held note, and
  // that must never run inside a loop over the held notes or their scratch.
  struct CoupledMove {
    Id switchId = 0;
    bool engaged = false;
    int velocity = 100;
  };
  std::vector<CoupledMove> coupledPending_;
  int coupledDepth_ = 0;
  bool coupledFlushing_ = false;
  // Held by every entry point that can ask for a move; the outermost one
  // makes the moves as it goes out of scope.
  struct CoupledScope {
    explicit CoupledScope(MasterpieceProcessor& p) : owner(p) { ++owner.coupledDepth_; }
    ~CoupledScope() {
      if (--owner.coupledDepth_ == 0) owner.flushCoupledInputs();
    }
    MasterpieceProcessor& owner;
  };
  // The engine's own switches start well above the ids an organ uses.
  static constexpr Id kCoupledSwitchBase = 0x40000000ull;
  Id nextCoupledSwitch_ = kCoupledSwitchBase;
  void buildCouplerInputs();
  // The engine's switches that close `division`'s inputs for `coupler`, one
  // per note. `rankless`: no stop of the division names a rank.
  void addCoupledInputs(Id coupler, Id division, bool rankless);
  // True when a coupler carried the note and the engine's own switch closes
  // the division's input for it: the organ's wiring opens the pipe from
  // there, so the caller must not open it a second time.
  bool engageCoupledInput(const ExpandedNote& reached, uint64_t noteId, int velocity);
  void releaseCoupledInput(const ExpandedNote& reached, uint64_t noteId);
  void releaseCoupledInputs(uint64_t noteId);
  // Every coupled input let go at once: Panic, and the audio stopping.
  void releaseAllCoupledInputs();
  void flushCoupledInputs();
  void releaseCoupledSwitch(Id sw);
  // Division inputs (#345): the notes a division plays while a switch is
  // engaged, for the divisions the organ reaches that way from its keys.
  // Built after the key flow, which is told which keyboards those are.
  void buildDivisionInputs();
  // The program couplers: the switches, and what the matrix does with them.
  void buildProgramCouplers();
  void divisionInputMoved(Id switchId, bool engaged);
  std::unordered_map<Id, std::pair<int, int>> divisionInputBySwitch_;  // switch -> (division, note)
  // Inputs held and the note id their pipes sound under; reserved at load.
  std::unordered_map<Id, uint64_t> divisionInputNotes_;
  std::vector<ResolvedPipe> divisionInputScratch_;
  // For the MIDI log: the division inputs a key closed while it was pressed,
  // and whether a pipe answered through them. A count of -1 records nothing.
  struct TracedInput {
    int division = 0;
    int note = 0;
  };
  std::array<TracedInput, 32> tracedInputs_{};
  int tracedInputCount_ = -1;
  int tracedPallets_ = 0;
  bool tracedInputSounded_ = false;
  // A division the keys play directly still closes its own input switch for
  // each note, and pipes hung on that switch speak while it is closed: the
  // key-action noises of Friesach (#967). (division * 256 + note) -> switch,
  // for the inputs that carry pipes; the notes holding each one, reserved at
  // load.
  void openDirectInput(int division, int note, int velocity, uint64_t noteId);
  void releaseDirectInputs(uint64_t noteId);
  void releaseAllDirectInputs();
  std::unordered_map<int, Id> directInputs_;
  std::vector<std::pair<uint64_t, Id>> directInputHeld_;
  // The keyboard an unassigned channel falls back to when the organ declares
  // no assignment code. Resolved once at load.
  Id fallbackKeyboard_ = 0;
  // Reused every note-on: the key-flow walk must not allocate.
  KeyFlowScratch keyFlow_;
  std::vector<ExpandedNote> expandScratch_;
  uint64_t nextNoteId_ = 1;
  AudioGraphConfig graph_;
  juce::AudioProcessorValueTreeState apvts_;
  // The "simpleWavOnly" parameter as the audio thread last saw it. The
  // parameter is a host's handle on the no-DSP switch: when it moves, the
  // switch follows; when the switch is set here or read from an organ's file,
  // the parameter is brought in line (mirrorSimpleWavParameter).
  bool simpleParamSeen_ = false;
  bool roomsLeftOut_ = false;  // by "no DSP", as the last block found it
  void mirrorSimpleWavParameter();
#if MP_ENABLE_DSP
  // Keyed by enclosure id so a reload cannot mismatch filters and boxes. One
  // filter per mixer bus, as many as the rank EQ keeps memories for: the
  // buses are rendered one after another through the same box, and a filter
  // they shared carried one bus's signal into the next one's block, heard as
  // distortion with the box closed (#1007). One bus uses the first alone.
  static constexpr int kEnclosureFilterSlots = RankEq::kMaxPairs;
  // Bus layout, fixed at prepareToPlay: one bus per enclosure in a stable
  // order, then one per set of boxes a pipe stands in together (their levels
  // multiply: a division box and a perspective master), then one final bus
  // for everything unenclosed. Each bus lists its boxes, and keeps a filter
  // per box and per slot: a box in two buses filters each with its own memory.
  std::vector<std::vector<Id>> busEnclosures_;
  std::vector<std::vector<std::vector<dsp::EnclosureFilter>>> enclosureFilters_;  // [bus][box][slot]
  std::unordered_map<Id, int> enclosureBusIndex_;  // a box alone
  std::unordered_map<Id, int> pipeStackBus_;       // a pipe in several boxes
  int unenclosedBus_ = 0;
  // A bus's boxes, in the order a block goes through them.
  void applyEnclosures(int bus, size_t slot, juce::dsp::AudioBlock<float>& block);
  // Scratch for one bus. Preallocated: the audio thread must not allocate.
  juce::AudioBuffer<float> busScratch_;
  // Every enclosure bus of a block side by side, numCh channels each, for
  // VoiceEngine::renderBuses(); and where each bus's channels begin.
  juce::AudioBuffer<float> busScratchAll_;
  std::vector<float* const*> busOuts_;
  // Every output pair's voices in one job (prerenderPairs()): each pair's
  // buses and EQ groups, stereo, and what each pair finishes into before it
  // is added to the output. Sized in prepareToPlay for the pairs there were;
  // more pairs since go a job per pair, as before.
  juce::AudioBuffer<float> pairPlanes_;
  std::vector<float* const*> pairBusOuts_;
  std::vector<juce::AudioBuffer<float>> pairOut_;
  int pairsPrepared_ = 0;
  int prePairs_ = 0;   // nonzero while this block's pairs are rendered
  int prePerPair_ = 0; // buses and groups a pair
  bool prerenderPairs(int pairs, int numFrames);
  void finishPair(juce::AudioBuffer<float>& dest, int pair);
  // One pair finished on whichever thread takes it: renderMixBuses' tasks.
  struct PairJob {
    MasterpieceProcessor* self;
    const int* order;
    int numFrames;
    bool rooms;  // its room, EQ and filters, as a device's own output
    bool meter;
  };
  static void finishPairTask(void* job, int k);
  // EQ per rank and division (RankEq.h): its group buses, numCh channels
  // each, after the enclosure buses; each rank's place in its tables; and
  // the ranks and divisions in that order.
  RankEq rankEq_;
  juce::AudioBuffer<float> eqScratch_;
  std::unordered_map<Id, int> rankEqIndex_;
  std::vector<Id> rankEqRanks_, rankEqDivisions_;
  // The pipes with an EQ of their own heard (#1453), each its slot in
  // RankEq::setPipeEqs. Empty while no pipe has one: a note start looks no
  // further.
  std::unordered_map<Id, int> pipeEqSlot_;
  void configureRankEq();
  // Each rank's division, by its place in `places`: that of the first stop,
  // by id, that names it, a stop's tremmed rank with it, and for a rank no
  // stop names the first that reaches it through its pallets (#1054).
  std::unordered_map<Id, int> divisionOfRanks(const std::unordered_map<Id, int>& places) const;
  // The live voicing's EQ to the audio, flat while the voicing or the DSP is
  // switched off. Under the audio lock, or while no block renders.
  void pushVoicingEq();
  std::unordered_map<Id, dsp::TremulantLfo> tremulantLfos_;
  std::map<Id, double> tremulantRates_;  // the player's own (D#1780)

#endif
  double sampleRate_ = 48000.0;
  std::atomic<double> lampRate_{48000.0};  // the same, for the ready lamp, which blinks through a load
  // Remembered so a mixer change can re-plan a bus convolver without waiting
  // for the next prepareToPlay.
  int maxBlock_ = 512;

  // Voices at the samples' rate (setNativeRate). engineRate_ is the rate the
  // voice engine runs at: the device's, or half of it while nativeActive_.
  // Every use of sampleRate_ for the voices (frames of a voice, an attack's
  // length, a per-frame step) means engineRate_; every other use is the
  // device's. voiceFrames_ is this block's frames for the voices: the
  // device's, or those that raised to twice give the block's frames with the
  // one output frame a stream may carry over (nativePending_).
  bool nativeRate_ = true;
  bool nativeActive_ = false;
  double engineRate_ = 0.0;
  int nativeLatency_ = 0;
  int nativePending_ = 0;
  int voiceFrames_ = 0;
  int voiceSlotsPerPair_ = 0;  // slots a pair's streams are given, one more than its buses and groups
  int halfChannels_ = 2;
  HalfBandUpsampler halfBand_;
  // The voices' frames that finishPair() still has to raise for each pair, or
  // -1: each pair's planes are raised on the thread that finishes it.
  int raiseFrames_ = -1;
  // An output's bus with no pipe for two seconds holds nothing: its boxes,
  // EQ groups and raise are left out until its next note, and an output whose
  // buses are all silent is left out whole. By output and bus: the frames
  // since a pipe last played, and whether the bus's planes hold sound.
  static constexpr double kQuietSeconds = 2.0;
  std::vector<int> busQuiet_;
  std::vector<uint8_t> busDirty_;
  std::vector<uint8_t> pairIdle_;  // this block: nothing in this output
  std::atomic<bool> skipQuiet_{true};
  bool skipNow_ = false;           // this block
  int quietPerPair_ = 0, quietFrames_ = 0;
  bool boxesLed_ = false;          // this block: leadBoxes() moved the boxes
  size_t quietSlot(int s, int perPair) const {
    return static_cast<size_t>((s / perPair) * voiceSlotsPerPair_ + s % perPair);
  }
  bool clearAlready(int s, int perPair) const { return skipNow_ && busDirty_[quietSlot(s, perPair)] == 0; }
  void leadBoxes(int numFrames);
  juce::AudioBuffer<float> halfPlanes_;
  std::vector<float* const*> halfBusOuts_;
  void decideNativeRate();
  void reportLatency();
  int voiceOffset(int deviceOffset) const {
    return nativeActive_ ? std::max(0, (deviceOffset - nativePending_) / 2) : deviceOffset;
  }
  // The voices' output for this block added into device-rate planes: at
  // once for `slots` buses (`pairs` > 0: every pair's), or for one set of
  // voices into `dest` (renderVoicesInto).
  void renderVoiceBuses(float* const* const* outs, int slots, int numCh, int numFrames, int mixBusFilter,
                        int pairs, int stride, int basePair, int perPair);
  void renderVoicesInto(float* const* dest, int numCh, int numFrames, int bus, int mixBusFilter, int slot);

  // The events of the take being played back, for this block: each with the
  // console it came from. The recorder fills it, the MIDI handling routes it.
  std::vector<MidiRecorder::Playback> recordedPlayback_;
  // Panic's releases for this block, sent after everything else in it.
  std::vector<juce::MidiMessage> panicNotes_;

  // Last, so it goes first: its timer reads everything above.
  std::unique_ptr<HostParameters> hostParams_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MasterpieceProcessor)
};

} // namespace mp
