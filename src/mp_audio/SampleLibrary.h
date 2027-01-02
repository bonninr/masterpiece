// Sample backing store — the bridge between an OrganModel's Sample rows and
// the JUCE-free VoiceEngine, which only knows about resident SampleBuffers.
//
// This is where JUCE belongs (ADR-010/011): reading audio off a disk is a
// backing-store concern, so the decoders live here rather than in mp_sampler,
// and the voice path stays testable without an audio stack. Per ADR-004 the
// preloaded and streaming modes differ only in how much of a file is resident
// — the engine reads the same SampleBuffer either way.
//
// Loading runs on a background thread. The audio thread reads the sample set
// through a single atomic raw pointer — no mutex, no shared_ptr refcount, no
// allocation — so a note-on during a reload sees either the whole old
// generation or the whole new one, never a torn map. Retired generations are
// kept alive until retireOldGenerations() is called from the message thread
// with audio stopped, because a voice may still hold a pointer into one.
#pragma once
#include "../mp_core/FlatIdMap.h"
#include "../mp_core/OrganModel.h"
#include "../mp_core/LoadProgress.h"
#include "../mp_core/SparseLoading.h"
#include "../mp_sampler/VoiceEngine.h"
#include "../mp_sampler/DiskProbe.h"
#include "../mp_archive/OrganArchive.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <atomic>
#include <filesystem>
#include <functional>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <array>
#include <vector>

namespace mp {

// Which sustain loop to use when a sample carries several, as organ samples
// routinely do. Hauptwerk stores loops in the WAV `smpl` chunk, never in the
// ODF (verified against the GrandOrgue Hauptwerk loader: the only loop-related
// ODF field is LoopCrossfadeLengthInSrcSampleMs, which is a crossfade length,
// not a loop point). The choice among them is a listening preference, so it is
// a load option rather than something baked in.
enum class LoopSelection {
  Longest,      // most sustain material, fewest wraps per second — the default
  Conservative, // shortest loop: least memory when streaming, more wraps
  First,        // the file's own first loop, whatever the author intended
};

// A .wav in another program's own compressed format (#1522): format tag
// 0xFFFF and a chunk named HWc..., which Masterpiece cannot decode.
bool isOtherCompressedWav(const std::filesystem::path& path);
// The same for a file read from an archive: its first bytes are enough.
bool isOtherCompressedWav(const void* data, size_t size);

// Why a sample that is there did not read, for the log (#1487): the system's
// reason when the file does not open, else what its header holds.
std::string whyUnreadable(const std::filesystem::path& path);

// The samples a load would read and how many of them are encrypted
// (.hbw/.hbx), with the ranks that play one (#1775). Read from the
// definition alone, before a file is opened; the ranks left out of the load
// do not count. A set can mix them: free demo ranks beside paid ranks
// encrypted for another program.
struct EncryptedShare {
  int wanted = 0;
  int encrypted = 0;
  std::vector<std::string> ranks;  // by rank number
};
EncryptedShare encryptedShare(const OrganModel& model, const std::unordered_set<Id>* onlyRanks);
std::string whyUnreadable(const void* data, size_t size);

struct SampleLoadReport {
  int loaded = 0;
  int missing = 0;    // referenced but not on disk
  int missingFileCount = 0;  // the files behind `missing`: one file can serve several samples
  int encrypted = 0;  // .hbw/.hbx — ADR-003, we do not decode these
  // .wav files in another program's own compressed format (format tag
  // 0xFFFF with an HWc chunk, #1522): a closed codec, not decoded.
  int otherCompressed = 0;
  int wanted = 0;     // what the pipework asked for, of which `loaded` arrived
  int licensed = 0;   // left out: the publisher's licence is not confirmed
  int failed = 0;     // present but unreadable
  int standIns = 0;   // standard-component noises that were missing, played as generated ones
  std::vector<std::string> missingFiles;
  std::vector<std::string> failedFiles;
  std::unordered_map<std::string, std::string> failedWhy;  // by name in failedFiles
};

// A compression level as the organ's settings file and the sample cache
// number it: 1 medium, which is what compression was before there were
// levels, 2 light, 3 high, 4 max, 5 ultra light (#1343), 6 lossy light and
// 7 lossy max (#1477), each over kLossyCodecLevel, 8 adaptive.
inline int compressSetting(SplitRiceLevel level, LossyLevel lossy = LossyLevel::None) {
  if (lossy == LossyLevel::Light) return 6;
  if (lossy == LossyLevel::Max) return 7;
  switch (level) {
    case SplitRiceLevel::Light: return 2;
    case SplitRiceLevel::High: return 3;
    case SplitRiceLevel::Max: return 4;
    case SplitRiceLevel::UltraLight: return 5;
    case SplitRiceLevel::Adaptive: return 8;
    default: return 1;
  }
}
// The presets the player chooses from (#1343): adaptive 2.4x to 3.3x on the
// sets measured, medium about 2x, maximum about 3x; then the lossy ones
// (#1477), which round away the bits under the recording's noise first.
enum class CompressPreset { Adaptive, Medium, Maximum, LossyLight, LossyMax };
inline SplitRiceLevel presetLevel(CompressPreset p) {
  switch (p) {
    case CompressPreset::Adaptive: return SplitRiceLevel::Adaptive;
    case CompressPreset::Medium: return SplitRiceLevel::Light;
    case CompressPreset::LossyLight:
    case CompressPreset::LossyMax: return kLossyCodecLevel;
    default: return SplitRiceLevel::Medium;
  }
}
inline LossyLevel presetLossy(CompressPreset p) {
  return p == CompressPreset::LossyLight ? LossyLevel::Light
         : p == CompressPreset::LossyMax ? LossyLevel::Max
                                         : LossyLevel::None;
}
inline CompressPreset compressPreset(SplitRiceLevel level, LossyLevel lossy = LossyLevel::None) {
  // Lossy max is no longer offered: an organ saved at it keeps it, shown as lossy.
  if (lossy != LossyLevel::None) return CompressPreset::LossyLight;
  switch (level) {
    case SplitRiceLevel::Adaptive: return CompressPreset::Adaptive;
    case SplitRiceLevel::Light: return CompressPreset::Medium;
    default: return CompressPreset::Maximum;
  }
}
// A settings file's number to a level, as it was saved. High and max are no
// longer offered but still decode: an organ saved at one keeps it, and with it
// the sample cache written at it, until the player chooses another. Ultra
// light, the Light of 0.11, opens as adaptive, which took its place: the same
// sound in about 40 % less memory, its cache written again once.
inline SplitRiceLevel levelFromCompressSetting(int setting) {
  switch (setting) {
    case 5:
    case 8: return SplitRiceLevel::Adaptive;
    case 2: return SplitRiceLevel::Light;
    case 3: return SplitRiceLevel::High;
    case 4: return SplitRiceLevel::Max;
    case 6:
    case 7: return kLossyCodecLevel;
    default: return SplitRiceLevel::Medium;
  }
}
inline LossyLevel lossyFromCompressSetting(int setting) {
  return setting == 6 ? LossyLevel::Light : setting == 7 ? LossyLevel::Max : LossyLevel::None;
}

class SampleLibrary {
public:
  // Raise the process's limit on open files as far as the system allows, and
  // size the pool of streamed tails that may stay open to it. Once, at start.
  // Returns how many tails may be open at a time.
  static size_t raiseOpenFileLimit();
  // How many streamed tails hold their file open right now.
  static size_t openTailFiles();
  static void setOpenTailLimitForTesting(size_t limit);

  SampleLibrary();
  ~SampleLibrary();

  // Load the samples the model's PIPES actually reference, beneath
  // `organRootDir`. Not every Sample row is reachable: a demo set lists the
  // whole instrument in its Sample table but ships only some ranks, so Nancy
  // has 61927 sample rows and roughly 13000 files on disk. Walking the table
  // instead of the pipework spent minutes failing to stat files belonging to
  // ranks that have no pipes.
  // `maxFramesPerSample` is the MINIMUM preload head, not a cap: the read is
  // always extended to cover the sustain loop, because a head that stops short
  // of the loop makes the note die rather than merely preloading less.
  // 0 means the whole file (Preloaded mode).
  // `progress`, when given, is updated as files are decoded and is polled for
  // cancellation between them. A cancelled load returns whatever it had
  // managed so far; the caller decides that this is not an organ.
  // `onlyRanks`, when given, loads ONLY those ranks. This is not a smaller
  // organ, it is an incomplete one: every stop outside the set is silent, and
  // nothing in the engine will say so. It exists because a load is the slow
  // part of trying anything -- minutes for a large set -- and a test that
  // needs four stops should not pay for four hundred. Callers say so
  // explicitly; nothing turns it on by itself.
  SampleLoadReport loadAll(const OrganModel& model, const std::string& organRootDir,
                           int64_t maxFramesPerSample = 0,
                           LoopSelection loopSelection = LoopSelection::Longest,
                           LoadProgress* progress = nullptr,
                           const std::unordered_set<Id>* onlyRanks = nullptr);

  // How resident audio is stored. An organ IS its sample data, so this is the
  // largest single lever on how big a set a machine can hold: Int16 halves the
  // footprint against the decoder's native float. Takes effect on the next
  // load — converting a live set would have to be done underneath sounding
  // voices, and there is no reason to.
  // Fold a stereo set down to one channel as it is read. Halves everything
  // that follows and costs the recording's stereo image, which is a real
  // loss on a set recorded in a building -- and the difference between
  // loading and not loading on a small machine. The streamed tail is folded
  // the same way, or the splice from head to tail would step from a downmix
  // to a bare left channel.
  void setLoadMono(bool on) { loadMono_ = on; }
  bool loadMono() const { return loadMono_; }
  // Single ranks held in mono (#1807), when the whole organ is not. A file
  // that a rank outside `ranks` plays too stays stereo for both, so no rank
  // loses its stereo to another's choice. Takes effect at the next load.
  void setMonoRanks(std::set<Id> ranks) { monoRanks_ = std::move(ranks); }
  const std::set<Id>& monoRanks() const { return monoRanks_; }
  // Ranks held in mono on top of those: the pedal's and the noises', when the
  // sound choice asks for them. Kept apart, so the player's own list stays.
  void setMoreMonoRanks(std::set<Id> ranks) { moreMonoRanks_ = std::move(ranks); }
  // The samples those ranks hold in mono.
  static std::unordered_set<Id> monoSamplesOf(const OrganModel& model, const std::set<Id>& ranks);

  // Which of each pipe's releases are loaded. Many sets record a short and a
  // long release per pipe, chosen by how long the key was held; one of them
  // loads faster and holds less. None: a note fades from where it is.
  enum class ReleaseChoice { All = 0, Longest = 1, Shortest = 2, None = 3 };
  void setReleaseChoice(ReleaseChoice c) { releaseChoice_ = c; }
  ReleaseChoice releaseChoice() const { return releaseChoice_; }
  // Leaves in each layer only the releases `choice` keeps. The one kept
  // answers a key held for any time, since the others are gone.
  static void pruneReleases(OrganModel& model, ReleaseChoice choice);
  // Each release kept up to this length after its start, in milliseconds,
  // fading out over its whole length; 0 keeps it whole. Read only that far:
  // a shortened release is held in memory, never streamed.
  void setReleaseMaxMs(int ms) { releaseMaxMs_ = std::max(0, ms); }
  int releaseMaxMs() const { return releaseMaxMs_; }
  // Short releases: of each pipe's releases the one for the shortest key
  // press, cut where it has fallen far below its start (shortReleaseEnd) and
  // held in memory. A noise keeps its own.
  static constexpr int kShortReleaseMs = 2000;
  void setShortReleases(bool on) { shortReleases_ = on; }
  bool shortReleases() const { return shortReleases_; }
  // The releases loaded: what the player chose, unless short ones are asked for.
  ReleaseChoice releasesLoaded() const {
    return shortReleases_ && releaseChoice_ != ReleaseChoice::None ? ReleaseChoice::Shortest : releaseChoice_;
  }
  // Where a release, `frames` long from its start, has fallen 40 dB below the
  // loudest of its first 200 ms and stays there; `frames` when it never does.
  static int64_t shortReleaseEnd(const juce::AudioBuffer<float>& audio, int64_t start, int64_t frames, double rate);
  // A struck stop, a bell or chimes, still rings loud where a shortened release
  // ends. It rings to that length as recorded and dies away over this long
  // after it, softly at both ends: a straight line to silence, heard under a
  // pipe as its room, cut a bell off.
  static constexpr int kStruckFadeMs = 1000;
  // The releases of the struck stops: those whose sample has no loop, as one
  // pipe of each rank tells. Not a noise's. A rank whose files are still inside
  // a package is taken for pipes.
  std::unordered_set<Id> struckReleasesOf(const OrganModel& model, const std::string& organRootDir) const;
  // The samples with a release that short releases cut: not a noise's.
  static std::unordered_set<Id> shortReleaseSamplesOf(const OrganModel& model);

  // Convert sample data to this rate as it is read. 0 keeps whatever rate
  // each file already has, which is what every set did before this existed.
  //
  // A 96 kHz set played through a 48 kHz device is held at twice the size it
  // needs and resampled once per voice per note; converting at load pays for
  // it once. It is a real conversion, so it is also a real decision: nothing
  // above the target's Nyquist survives it.
  // Outside 8 to 192 kHz, as in a damaged settings file, the files keep their
  // own: a rate of 1 GHz takes the memory of the whole computer.
  void setLoadSampleRate(double hz) { loadRate_ = hz >= 8000.0 && hz <= 192000.0 ? hz : 0.0; }
  // Samples retuned at load (BakeResampler.h): each sample held whole is
  // resampled to the pitch it will play at and to the device's rate, and a
  // voice then plays its frames with no interpolation. `ratio` gives the
  // pitch ratio for a sample, from its id and the note its file declares
  // (negative for none), 1 for a sample that only takes the device's rate
  // and zero or less for one to keep exactly as recorded; it is
  // called on the loading threads. `stamp` names everything the ratios
  // depend on, for the sample cache. An empty `ratio` turns it off.
  void setBake(double deviceRate, std::function<double(Id, double)> ratio, std::string stamp) {
    bakeRate_ = ratio ? deviceRate : 0.0;
    bakeRatio_ = std::move(ratio);
    bakeStamp_ = bakeRatio_ ? std::move(stamp) : std::string();
  }
  // The fade each retuned sample's loop is given in its frames, in
  // milliseconds, from its id: what its pipe's layer asks of a voice, so the
  // voice has none to render. 0 keeps the loop as recorded.
  void setBakeLoopFade(std::function<double(Id)> ms) { bakeFadeMs_ = std::move(ms); }
  // The fade a voice makes at the wrap of each sample's loop, in
  // milliseconds, from its id: what a loop is judged by as its file is read
  // (alignLoops in SampleLibrary.cpp). 0 leaves the loop where the file has it.
  void setLoopFade(std::function<double(Id)> ms) { loopFadeMs_ = std::move(ms); }
  // The shelves each retuned sample's pipe layer runs, from its id and its
  // file's note, to filter into its frames at load (SampleBuffer::shelfBaked).
  // None keeps the frames unfiltered and leaves the shelves to the voices.
  // Applied to a sample retuned to its pipe's pitch, at the rate the frames
  // have.
  // `stamp` names every sample's shelves, for the sample cache; an empty
  // function turns it off.
  // `sharedStamp` is the stamp at sharedRate(), for a cache that serves two
  // device rates.
  void setBakeShelves(std::function<std::vector<std::array<double, 3>>(Id, double)> shelves, std::string stamp,
                      std::string sharedStamp = {}) {
    bakeShelves_ = std::move(shelves);
    sharedShelfStamp_ = !bakeShelves_ ? std::string() : sharedStamp.empty() ? stamp : std::move(sharedStamp);
    shelfStamp_ = bakeShelves_ ? std::move(stamp) : std::string();
  }
  bool bakes() const { return static_cast<bool>(bakeRatio_); }
  // A file recorded at half the device's rate keeps that rate when it is
  // retuned at load, and one recorded lower is brought to that rate, so the voices can render at the samples' rate and the
  // processor raise each bus once (#1591). The pitch is baked as before.
  void setBakeKeepsHalfRate(bool on) { bakeHalfRate_ = on; }
  // The rate a file is held at when it is retuned at load: the device's, or
  // half of it for a file no higher (setBakeKeepsHalfRate).
  static double retunedRate(double fileRate, double deviceRate, bool keepHalfRate) {
    return !keepHalfRate || fileRate > 0.5 * deviceRate + 1.0 ? deviceRate
           : std::abs(deviceRate - 2.0 * fileRate) <= 2.0     ? fileRate
                                                              : 0.5 * deviceRate;
  }
  // A device at 48 kHz and one at 96 kHz hold a 48 kHz file in the same
  // frames, with the half rate kept: at 48 kHz. That rate, for either device.
  static double sharedRate(double deviceRate) { return deviceRate > 80000.0 ? 0.5 * deviceRate : deviceRate; }
  // Whether a file is held in the same frames at both.
  static bool sameAtBothRates(double fileRate, double deviceRate) {
    const double shared = sharedRate(deviceRate);
    return retunedRate(fileRate, shared, true) == retunedRate(fileRate, 2.0 * shared, true);
  }
  // The rate the samples held have, the rate the voices can render at. A few
  // at a lower rate, up to one in ten, do not count: many sets have noises at
  // 44.1 kHz among thousands of files at 48, and the voices read those
  // between their frames at any rate. False for none loaded, for a
  // wider mix, and for any sample at a higher rate, whose top would be lost.
  bool uniformRate(double& hz) const;
  // How many samples the last load retuned.
  size_t bakedCount() const;
  // How many samples hold their pipe's shelves in their frames (#1749).
  size_t shelvedCount() const;
  // What readInto takes for one sample.
  struct Bake {
    double rate = 0.0;                     // the device's, 0 to keep the file's
    std::function<double(double)> ratio;   // from the file's note
    double loopFadeMs = 0.0;               // the loop's fade to write into the frames, 0 for none
    bool keepHalfRate = false;             // a file at half the device's rate or lower is held at half
    std::atomic<bool>* bothRates = nullptr;  // cleared by a file that is not sameAtBothRates()
    // The pipe's own shelves to filter into the frames, from the file's note:
    // transition kHz, width in percent of it, and dB, each a high shelf
    // (layerShelfFigures).
    std::function<std::vector<std::array<double, 3>>(double)> shelves;
  };
  double loadSampleRate() const { return loadRate_; }

  void setStorage(SampleStorage s) { storage_ = s; }
  SampleStorage storage() const { return storage_; }

  // Hold the samples compressed (#447): every 16- and 24-bit sample of one
  // or two channels is coded split Rice once read, and the voices decode it
  // as they play. Lossless: what plays is what plain storage plays, to the
  // bit. The sample cache holds them coded too. Takes effect on the next load.
  void setCodeSamples(bool on) { codeSamples_ = on; }
  bool codeSamples() const { return codeSamples_; }
  // The size of the cache this load would open when an earlier version wrote
  // it with the samples not compressed; 0 for any other, or none. Every cache
  // written or read since has an index at its end, and those had none.
  int64_t earlierPlainCacheBytes() const;
  // How hard the samples are packed: Light decodes with the least work and
  // takes a little more memory, High and Max take less memory and more work.
  // Read only while the samples are coded.
  void setCodeLevel(mp::SplitRiceLevel level) { codeLevel_ = level; }
  mp::SplitRiceLevel codeLevel() const { return codeLevel_; }
  // The lossy level (#1477): None keeps every count; Light and Max round
  // away the bits under each block's noise floor, then code at
  // kLossyCodecLevel whatever the level above. Read only while the samples
  // are coded; the cache keeps it and is written again when it changes.
  void setCodeLossy(mp::LossyLevel lossy) { codeLossy_ = lossy; }
  mp::LossyLevel codeLossy() const { return codeLossy_; }
  // The samples loaded that are held coded.
  size_t codedCount() const;

  // How many notes of a rank are loaded: 1 for every note, 2 for every
  // second, 3 for every third. A note that is not loaded plays its nearest
  // loaded neighbour's samples, retuned to its own pitch, so the samples it
  // would have played are never read.
  //
  // It is part of the cache fingerprint: a cache of a full load and a cache of
  // a sparse one hold different samples and must never be mistaken for each
  // other.
  void setSparseEvery(int every) { sparseEvery_ = every < 1 ? 1 : every; }
  int sparseEvery() const { return sparseEvery_; }

  // Stream the tails of RELEASE samples from disk instead of holding them.
  //
  // Releases are the samples worth streaming and the only ones worth it. They
  // run several seconds, are played once from the start, straight through, and
  // are never looped — so a ring that runs ahead of the voice is exactly the
  // right structure. An attack cannot be treated the same way: its sustain
  // loop has to be resident or the note does not sustain at all, and the loop
  // is most of the file.
  //
  // Off by default. It changes the audio path, and nobody has listened to it
  // yet; the preloaded path is the one the measurements in docs/ were taken on.
  void setStreamReleases(bool on) { streamReleases_ = on; }
  // Whether samples whose publisher requires a licence are loaded: only once
  // the player has confirmed holding it, for this organ.
  void setLicenceConfirmed(bool on) { licenceConfirmed_ = on; }
  bool streamReleases() const { return streamReleases_; }
  // How much of a streamed release stays resident. It has to cover the time
  // between a note-off and the streamer's first fill, with room to spare.
  void setStreamHeadFrames(int64_t frames) { streamHead_ = std::max<int64_t>(4096, frames); }
  int64_t streamHeadFrames() const { return streamHead_; }
  // Or a share of each release, in percent of its length (#120: a disk that
  // cannot keep up is given more of every release before it has to). The
  // fixed head is the floor either way; 0 holds only that.
  void setStreamHeadPercent(int percent) { streamHeadPercent_ = std::clamp(percent, 0, 99); }
  int streamHeadPercent() const { return streamHeadPercent_; }
  int64_t streamHeadFor(int64_t frames) const {
    return std::max(streamHead_, frames * streamHeadPercent_ / 100);
  }
  // How many samples are held only in part, and how many frames that saved.
  size_t streamedCount() const;
  int64_t streamedBytesSaved() const;
  // The streamed samples' tails, to time reads of: valid while this library
  // holds the samples it holds now.
  std::vector<TailToTime> streamedTails() const;


  // ---- the sample cache ------------------------------------------------
  //
  // Loading decodes every file and converts it; the result depends only on
  // the files and the settings, so it is worth keeping. A cache turns the
  // second load of the same organ into a sequential read.
  enum class CacheMode { Off, Single, PerOrgan };

  // Where cache files live. Empty disables caching however CacheMode is set.
  // Under the lock: a cache still being written notes its end in this folder.
  void setCacheDir(const std::string& dir) {
    const std::lock_guard<std::mutex> lock(historyMutex_);
    cacheDir_ = dir;
  }
  const std::string& cacheDir() const { return cacheDir_; }

  // Off, one cache replaced as organs change, or one per organ. Single is the
  // default: these files are gigabytes, and a cache per organ per settings
  // combination fills a disk without ever being asked to.
  void setCacheMode(CacheMode m) { cacheMode_ = m; }
  // Stand-ins for every sample: one silent looped buffer, nothing read from
  // disk. For traces of the organ network (ProcessorTrace), never for play.
  void setStandIns(bool on) { standIns_ = on; }
  bool standIns() const { return standIns_; }
  CacheMode cacheMode() const { return cacheMode_; }

  // Identifies WHICH organ, for the filename, and whether the definition has
  // changed since the cache was written. Both come from the caller because the
  // library is handed a model, not a path.
  void setCacheIdentity(const std::string& organId, const std::string& odfStamp) {
    cacheOrganId_ = organId;
    cacheOdfStamp_ = odfStamp;
  }

  // Bytes read from a cache on the last load, and written to one. Zero for
  // both means the load did it the long way.
  int64_t cacheBytesRead() const { return cacheRead_; }
  int64_t cacheBytesWritten() const { return cacheWritten_.load(); }
  // The cache is written after the organ goes live, on a thread of its own:
  // writing it first kept a loaded organ silent for as long as a disk takes
  // to write gigabytes, which looked like a hang (#120). True while it runs.
  bool cacheWriting() const { return cacheWriting_.load(); }
  // How far the write has got, 0..1, or -1 before it knows its size.
  double cacheWriteFraction() const {
    const int64_t total = cacheTotal_.load();
    return total > 0 ? static_cast<double>(cacheDone_.load()) / static_cast<double>(total) : -1.0;
  }
  // The bytes of samples the cache write has written, and has to write.
  int64_t cacheBytesDone() const { return cacheDone_.load(); }
  int64_t cacheBytesTotal() const { return cacheTotal_.load(); }
  // How the last cache write of this load ended, for the status line: a
  // write that fails removes its part file, and the next load reads the
  // samples again (#519).
  enum class CacheFailure { None, Failed, DiskFull };
  CacheFailure cacheWriteFailure() const { return cacheFailure_.load(); }
  // Whether the next cache write runs while the organ plays: then at the
  // system's lowest priority, and only while `busy` says nothing sounds. Off,
  // the load waits for it at full speed, with the organ not yet playable.
  void setCacheWhilePlaying(bool on) { cacheWhilePlaying_ = on; }
  void setCacheBusy(std::function<bool()> busy) { cacheBusy_ = std::move(busy); }
  // Whether the organ is being played: the cache write gives way to it. Not to
  // every voice: a blower sounds as long as the organ is on, and the write
  // waited for it to stop (#1861). Unset, `busy`.
  void setPlaying(std::function<bool()> playing) { playing_ = std::move(playing); }
  // Waits for a cache write still running, so a load never reads one half
  // written. Asks it to stop first when `abandon` (quitting, or another
  // load starting); the old cache, if any, is then left as it was.
  void finishCacheWrite(bool abandon);

  // When a cache is written beside the load that fills it: for an organ of so
  // many bytes, asked once so many samples are in and they came this fast, in
  // bytes a second. And when every thread reads one at once: the first bytes,
  // read one thread at a time, came this fast. A hard disk does neither.
  // Tests set them low.
  struct CachePace {
    int64_t besideFrom = int64_t{512} << 20;
    int besideAfter = 64;
    double besideRate = 200e6;
    int64_t readTrial = int64_t{64} << 20;
    double fastDisk = 400e6;
  };
  void setCachePace(const CachePace& pace) { cachePace_ = pace; }

  // The organ played while its samples load, from a cache or from their own
  // files: which come in first. `tiers` names samples, the most wanted first; those in none come
  // last. The load returns once the first `beforePlaying` tiers are in, and
  // the rest follow while the organ plays. A sample a key asks for before
  // its turn goes ahead of them all. The tiers also order a cache as it is
  // written, so the next load reads its file straight on.
  struct LoadOrder {
    bool playWhileLoading = false;
    std::vector<std::vector<Id>> tiers;
    size_t beforePlaying = 1;
    // The memory full before all are in: the samples in so far stay, and one
    // still on the disk is read when a key asks for it. Off, the load stops.
    bool keepMostUsed = false;
  };
  void setLoadOrder(LoadOrder order) { loadOrder_ = std::move(order); }
  // The samples still on their way in, and their bytes; none once all are in.
  struct Filling {
    int samples = 0, samplesTotal = 0;
    int64_t bytes = 0, bytesTotal = 0;
  };
  Filling filling() const;
  // With the memory full (LoadOrder::keepMostUsed): the samples left on the
  // disk, and how much of all the samples' bytes is in memory. None before.
  Filling leftOnDisk() const;
  // Whether a sample not in memory may still come: on its way, or on the
  // disk for a key to ask for.
  bool mayStillCome() const;
  // The audio's blocks so far, counted as each begins. Memory is given back
  // only once two have passed in silence, so no voice reads what goes.
  void setBlockCount(std::function<uint64_t()> count) { blockCount_ = std::move(count); }
  // Called in silence, before memory is given back: nothing decoding ahead
  // may still hold a sample that goes.
  void setBeforeFree(std::function<void()> drop) { beforeFree_ = std::move(drop); }
  // The memory ran out with LoadOrder::keepMostUsed off: some pipes are silent.
  bool fillOutOfMemory() const;
  // How the last such load ended: false when a sample was damaged on the
  // disk, or the memory ran out. The pipes of those samples stay silent.
  bool fillFailed() const { return fillFailed_.load(); }
  // Waits for the samples on their way in, or with `abandon` stops them
  // where they are, for another load or at quit.
  void finishFill(bool abandon);
  // A render faster than real time: it reads the samples it plays itself
  // (bring), and a cache being written does not wait for silence. Called once
  // finishFill(false) is through. Any thread.
  void setRendering(bool on) { rendering_.store(on); }
  // Such a render, on its own thread: reads a sample left on the disk. The
  // least used ones make room for it, those `reading` does not name. False
  // when that is not enough, or the sample is damaged.
  using Readers = std::function<void(std::unordered_set<const SampleBuffer*>&)>;
  bool bring(Id sampleId, const Readers& reading);
  // Nothing more is read while `on`: the program is in the background on a
  // phone that ends an app busy there.
  void holdFill(bool on) { fillHeld_.store(on); }
  // How far the thread that brings in what keys ask for stands behind the
  // normal priority (LoadPriority.h); -1 before the memory is full. For tests.
  int keysServedBehindForTests() const { return keysServedBehind_.load(); }

  // The archives an organ is played from, when it is not unpacked. A sample
  // that is not on disk under the organ's root is read from them instead:
  // decompressed into memory in one pass per archive, never written out.
  // Such samples are always resident -- there is no file to stream a tail
  // from. Null for an ordinary organ.
  //
  // `prefix` is where the organ's root sits inside the package, with a
  // trailing slash: empty when the definition's root is the package's own, and
  // "OrganInstallationPackages/002759/" for a GrandOrgue definition kept in
  // a Hauptwerk package's sample folder, whose paths start from there.
  void setArchive(std::shared_ptr<const OrganArchive> archive, std::string prefix = {}) {
    archive_ = std::move(archive);
    archivePrefix_ = std::move(prefix);
  }
  // A sample's name in the organ's archives.
  std::string archiveKey(const std::string& fileName, Id installationPackageId) const;
  // Packages installed somewhere else: their samples are read from that
  // folder's OrganInstallationPackages (a composite definition, #289). The
  // others stay under the organ's own root.
  void setPackageRoots(std::unordered_map<Id, std::string> roots) { packageRoots_ = std::move(roots); }
  // The packages found with other organs, in their archives or folders: part
  // of what a cache of this organ holds.
  void setPackagesFromElsewhere(std::set<std::string> packages) { packagesFromElsewhere_ = std::move(packages); }

  // Where the generated stand-ins for the standard components' noises are
  // kept. Empty: a folder in the program's data folder.
  void setStandardNoiseDir(const std::string& dir) { standardNoiseDir_ = dir; }

  // Memory figures BEFORE a load, from file sizes and WAV headers, without
  // decoding anything. In three steps so the slow one -- reading thousands of
  // headers, perhaps off a hard disk -- runs on a worker without touching the
  // organ model, and the last one follows the engine settings as they change:
  //
  //   shapeJobs()     what to look at, from the model (message thread, quick)
  //   readShape()     one file's channels, bits, length and rate (any thread)
  //   residentBytes() what that sample holds resident at the current settings
  //
  // A file only in a package has no header to read, so it is taken to be
  // 24-bit stereo; a WavPack file, about 55% of its PCM size.
  // Which of the release choices Longest and Shortest keep a release-only
  // sample: the one written for the longest or the shortest hold of its layer.
  static constexpr uint8_t kKeptByLongest = 1;
  static constexpr uint8_t kKeptByShortest = 2;
  static constexpr uint8_t kKeptByBoth = kKeptByLongest | kKeptByShortest;
  // A noise effect's release: kept by every choice, None included (#1161).
  static constexpr uint8_t kKeptAlways = 4;
  struct ShapeJob {
    Id sampleId = 0;
    std::string path;          // on disk, when it is there
    int64_t packageBytes = 0;  // the entry's size, when it is only in a package
    bool wavpack = false;
    bool releaseOnly = false;  // played only as a release: may stream
    uint8_t keptBy = kKeptByBoth;  // the release choices that keep it
    // The sample whose file this one shares, read the same way: the load
    // reads that file once for both (#639). Its own id when it is the first.
    Id readAs = 0;
  };
  struct SampleShape {
    int64_t frames = 0;
    int channels = 0;
    double rate = 0.0;
    int bits = 0;  // the file's own width, 0 when no header was read
    bool releaseOnly = false;
    // Only in the package the organ was opened from: read out of the archive
    // whole, a release included, with no file to stream from (#594).
    bool fromPackage = false;
    uint8_t keptBy = kKeptByBoth;
    Id readAs = 0;  // as in ShapeJob: a file shared with that sample counts once
  };
  // The samples the pipework plays, and where each is. `wanted` names them
  // instead of the pipework when given: a sparse load reads fewer samples
  // than the model names, and the estimate has to show that.
  std::vector<ShapeJob> shapeJobs(const OrganModel& model, const std::string& organRootDir,
                                  const OrganArchive* archive,
                                  const SparseSamples* wanted = nullptr) const;
  static SampleShape readShape(const ShapeJob& job);
  int64_t residentBytes(const SampleShape& shape, bool mono = false) const;
  const std::shared_ptr<const OrganArchive>& archive() const { return archive_; }

  // Whether any pipe of the rank has an attack sample that can be read: held
  // already (this load's, or the sample cache's), on disk under its package's
  // root, or in the organ's archive. A demo lists
  // pipes for stops it ships no samples of (#390). A rank whose pipes name no
  // sample file counts as there. Stops at the first file found, so a shipped
  // rank costs one look.
  bool rankShipped(const Rank& rank, const OrganModel& model, const std::string& organRootDir) const;

  // Whether one sample can be read: held already (this load's, or the sample
  // cache's), on disk under its package's root, or in the organ's archive.
  // The format's standard components are generated when they are missing, so
  // they count as there.
  //
  // Asked before the load, by the sparse loading: a pipe whose neighbour's
  // samples cannot be read keeps its own, so a demo's missing pipes stay
  // missing.
  bool samplePresent(Id sampleId, const OrganModel& model,
                      const std::string& organRootDir) const;

  // A tremulant waveform's file (#805), read whole: its first two channels as
  // floats and its longest loop, half-open. Not a sound, so it is never held
  // with the samples.
  struct WaveformFile {
    std::vector<float> ch0, ch1;
    int64_t loopStart = -1, loopEnd = -1;
  };
  // The waveform files of `sampleIds` that can be read, from the organ's
  // folders or its archive, one pass per archive. A file that is missing,
  // unreadable, without a loop, or waiting for the publisher's licence is left
  // out. `stopped`, when given, ends an archive's pass at the next file it
  // passes: in a solid set the waveform can lie at the far end, a walk of a
  // minute or more, and a cancelled load does not wait for it (#1139).
  // The note each of these samples' files states (readFileMidiNote), from the
  // organ's cache while it is of these files, otherwise from the file's
  // header. Files on disk; a sample with no note is left out.
  // `packed` adds up to that many of the files inside the organ's package,
  // spread over the list: each has to be unpacked whole.
  std::unordered_map<Id, double> readFileMidiNotes(const std::vector<Id>& sampleIds, const OrganModel& model,
                                                   const std::string& organRootDir, size_t packed = 0,
                                                   const OrganArchive::Stopped& stopped = {}) const;
  std::unordered_map<Id, WaveformFile> readWaveformFiles(const std::vector<Id>& sampleIds,
                                                         const OrganModel& model,
                                                         const std::string& organRootDir,
                                                         const OrganArchive::Stopped& stopped = {}) const;

  // A provider to hand VoiceEngine::setSampleProvider. Lock-free and
  // allocation-free: safe to call from the audio thread. Null for a sample
  // still on its way in, which it asks for.
  SampleProvider provider() const;
  // A chord's recordings fetched into the processor's cache before the
  // provider is asked for them: where each stands first, then the record.
  void prefetchPlace(Id sampleId) const {
    if (const Store* const store = live_.load(std::memory_order_acquire)) store->byId.prefetch(sampleId);
  }
  void prefetchSample(Id sampleId) const {
    const Store* const store = live_.load(std::memory_order_acquire);
    const SampleBuffer* const buf = store != nullptr ? store->byId.find(sampleId) : nullptr;
    if (buf != nullptr) prefetchLines(buf, size_t{4} * 64);  // down to its loop
  }
  // What a sample is, its frames in memory or still on their way.
  const SampleBuffer* describe(Id sampleId) const;

  // How many worker threads decode in parallel. Loading is I/O bound, so more
  // threads than cores still helps; 0 picks a sensible default.
  void setLoadThreads(int n) { loadThreads_ = n; }

  size_t residentCount() const;
  int64_t residentBytes() const;
  // The most the samples take in memory at once: all of them, or what the
  // load was given when some stay on the disk (LoadOrder::keepMostUsed).
  int64_t mostInMemory() const;

  // Drop every generation but the live one. Message thread only, and only with
  // audio stopped: sounding voices hold raw pointers into retired generations.
  void retireOldGenerations();
  void clear();
  // How many generations are held, the live one included. One after a load.
  size_t generationsHeld() const {
    std::lock_guard<std::mutex> lock(publishMutex_);
    return generations_.size();
  }

private:
  // One immutable generation of the sample set. Swapping the pointer is how a
  // reload becomes visible without ever mutating what the audio thread reads.
  struct Store : std::unordered_map<Id, std::shared_ptr<SampleBuffer>> {
    // The same for the audio thread, filled as the generation goes live.
    FlatIdMap<const SampleBuffer> byId;
  };

  void publish(std::shared_ptr<Store> next);

  // Everything that changes the resident bytes, in one string. If it differs,
  // the cache is not ours.
  std::string cacheFingerprint(const std::unordered_set<Id>* onlyRanks,
                               int64_t maxFramesPerSample,
                               LoopSelection loopSelection,
                               size_t licensedLeftOut, bool bothRates = false) const;
  std::string cachePath() const;
  bool writeCache(const Store& store, const std::string& fingerprint,
                  const std::string& path) const;
public:
  // What tells a cache's fingerprint from this load's, in words for the log:
  // another definition or another version of it, or the settings that differ
  // ("w2 -> w3").
  static std::string cacheDifference(const std::string& written, const std::string& wanted);
  // The sample files' sizes and times, part of a cache's fingerprint: the
  // files the definition names, or with namedOnly false every file in the
  // sample folders, as earlier releases stamped their caches.
  std::string sampleFilesStamp(const OrganModel& model, const std::string& organRootDir,
                               bool namedOnly = true) const;
  // None of the sample files the definition names is there: the drive that
  // holds them is unplugged, or they were deleted. False for an organ whose
  // samples are read from its archives.
  bool sampleFilesAway(const OrganModel& model, const std::string& organRootDir) const;

private:
  // `why`, when given, says why a cache was passed over before its samples
  // were read: none there, another program version, another organ or other
  // settings, or more than memory allows. Empty when it was read.
  // earlier: the fingerprint a cache of an earlier release would carry for
  // the same load, asked only when the cache holds another one.
  // recoded: set when the cache held the same samples in another lossless
  // compression, or in none, and they were compressed anew as they came in:
  // the cache is to be written again. Null asks for no such reading.
  bool readCache(Store& out, const std::string& fingerprint,
                 LoadProgress* progress = nullptr, std::string* why = nullptr,
                 const std::function<std::string()>& earlier = {}, bool filesAway = false,
                 bool* recoded = nullptr, const std::string& bothRates = {});
  // The samples read while the organ plays (SampleLibrary.cpp). Opens the
  // cache by its index: every sample described, the first ones read.
  struct Fill;
  bool openFill(Store& out, const std::string& index, uint64_t count, uint32_t version, const std::string& path,
                uint64_t fileBytes, LoadProgress* progress, bool counted);
  // The same from the sample files, on an organ's first load: their headers
  // read first, then the first samples. False when it cannot be played early.
  bool openFromFiles(Store& out, const std::vector<Id>& wanted,
                     const std::unordered_map<Id, std::vector<Id>>& sharers, const std::unordered_set<Id>& releaseIds,
                     const OrganModel& model, int64_t maxFrames, LoopSelection loops, int threads,
                     const std::function<bool(Id, const SampleRef&, std::filesystem::path&)>& locate,
                     SampleLoadReport& report, std::mutex& reportMutex, LoadProgress* progress);
  struct FileJob;
  // The settings a load reads its files with. Kept with the samples still to
  // be read: the player may change them for the next load meanwhile.
  struct Reading {
    SampleStorage storage = SampleStorage::Int24;
    bool codeSamples = false, loadMono = false, streamReleases = false, grandOrgueLoops = false;
    bool bakeHalfRate = false, retunes = false, shelves = false;
    mp::SplitRiceLevel codingLevel = mp::SplitRiceLevel::Medium;
    mp::LossyLevel codeLossy = mp::LossyLevel::None;
    double loadRate = 0.0;
    int releaseMaxMs = 0, streamHeadPercent = 0;
    int64_t streamHead = 0;
  };
  Reading reading() const {
    return {storage_, codeSamples_, loadMono_, streamReleases_, grandOrgueLoops_, bakeHalfRate_,
            static_cast<bool>(bakeRatio_), static_cast<bool>(bakeShelves_), codingLevel(), codeLossy_,
            loadRate_, releaseMaxMs_, streamHeadPercent_, streamHead_};
  }
  // What a thread reads samples with, kept from one to the next.
  struct LoadRoom;
  bool readFile(const FileJob& job, const Reading& as, const Bake& bake, int64_t maxFrames, LoopSelection loops,
                LoadRoom& room, std::shared_ptr<SampleBuffer>& out, bool factsOnly,
                int64_t* bytes) const;
  bool startFill(const std::shared_ptr<Fill>& fill, const Store& out, LoadProgress* progress, LoadProgress::Phase phase);
  // `spare`: a thread that works only while nothing sounds.
  void runFill(Fill& fill, bool first);
  void serveKeys(Fill& fill);
  // Writes the cache on a thread of its own, each sample once it is in.
  void startCacheWrite(std::shared_ptr<const Store> written, const std::string& fingerprint);
  // The write itself, on the cache's own thread, and what became of it in the
  // log and the cache's history. `saved`: it is written already.
  void runCacheWrite(const Store& written, const std::string& fingerprint, const std::string& path, bool saved);
  int decodingThreads() const;
  // Opens the files of `sampleIds`, all of them in `model`, and hands `each`
  // the place in the list and the reader, on several threads at once. Returns
  // those with no file on the disk.
  std::vector<Id> openEach(const std::vector<Id>& sampleIds, const OrganModel& model, const std::string& organRootDir,
                           const OrganArchive::Stopped& stopped,
                           const std::function<void(size_t, juce::AudioFormatReader&)>& each) const;
  std::unordered_map<Id, double> notesInCache(const OrganModel& model, const std::string& organRootDir) const;
  // The cache of the load running now, written while its samples are read.
  struct Beside;
  void startBeside(const Store& in, int64_t bytes, const std::string& fingerprint, LoadProgress* progress);
  bool writeBeside(Beside& from, const std::string& path) const;
  bool endBeside(std::shared_ptr<const Store> whole, const std::string& fingerprint);
  LoadOrder loadOrder_;
  // Held as the generations are, for the audio thread's requests.
  std::vector<std::shared_ptr<Fill>> fills_;
  std::atomic<Fill*> fill_{nullptr};
  // A sample's own file, read and made as this load makes them.
  bool readJob(const Fill& fill, size_t slot, LoadRoom& room, std::shared_ptr<SampleBuffer>& out) const;
  // The threads that stay with an organ larger than the memory.
  void keepMostUsed(Fill& fill, LoadRoom& work);
  bool makeRoom(Fill& fill, int64_t bytes);
  bool letGoUnread(Fill& fill, int64_t bytes, const Readers& reading);
  // One sample read and put in place, once `room` has let go of others for it.
  enum class Came { Yes, NoRoom, Damaged };
  Came bringIn(Fill& fill, size_t slot, LoadRoom& work, const std::function<bool(int64_t)>& room);
  std::atomic<bool> rendering_{false};
  std::function<uint64_t()> blockCount_;
  std::function<void()> beforeFree_;
  // The samples still on their way, for the cache being written.
  std::shared_ptr<Fill> cacheFill_;
  std::atomic<bool> fillFailed_{false};
  std::atomic<int> keysServedBehind_{-1};
  std::atomic<bool> fillHeld_{false};

  std::shared_ptr<const OrganArchive> archive_;
  std::string archivePrefix_;
  std::unordered_map<Id, std::string> packageRoots_;
  std::set<std::string> packagesFromElsewhere_;
  const std::string& rootFor(const std::string& organRoot, Id package) const {
    const auto it = packageRoots_.find(package);
    return it == packageRoots_.end() ? organRoot : it->second;
  }
  std::string cacheDir_;
  std::string standardNoiseDir_;
  std::string cacheOrganId_;
  std::string cacheOdfStamp_;
  // The sample files as the load found them (sampleFilesStamp), part of the
  // cache's fingerprint; empty when no cache is read or written.
  std::string samplesStamp_;
  // One line in cache-history.txt beside the caches: when, which cache, what
  // became of it. Read by the diagnostics export.
  // cacheFile: the cache the line is about, by default the current one.
  void noteCacheEvent(const std::string& what, const std::string& cacheFile = {}) const;
  mutable std::mutex historyMutex_;
  std::atomic<CacheMode> cacheMode_{CacheMode::Single};  // read as a cache write ends
  mutable int64_t cacheRead_ = 0;
  mutable std::atomic<int64_t> cacheWritten_{0};
  // Sample bytes the cache write has to do, and has done: its progress.
  mutable std::atomic<int64_t> cacheTotal_{0};
  mutable std::atomic<int64_t> cacheDone_{0};
  std::thread cacheThread_;
  std::atomic<bool> cacheWriting_{false};
  mutable std::atomic<bool> cacheStop_{false};
  mutable std::atomic<CacheFailure> cacheFailure_{CacheFailure::None};
  bool cacheWhilePlaying_ = false;
  CachePace cachePace_;
  std::shared_ptr<Beside> beside_;  // the load's own, while it runs
  std::function<bool()> cacheBusy_, playing_;
  // Somebody plays, and the cache write waits; not for a render.
  bool playing() const { return !rendering_.load() && (playing_ ? playing_() : cacheBusy_ && cacheBusy_()); }


  // Static, so everything it depends on arrives as an argument: `loadMono`
  // is the member of the same name, passed rather than read.
  static bool readInto(juce::AudioFormatReader& reader, LoadRoom& room, SampleBuffer& out,
                       int64_t maxFrames, LoopSelection selection,
                       SampleStorage storage, bool loadMono,
                       double targetRate, bool releaseOnly = false,
                       int releaseMaxMs = 0, bool grandOrgueLoops = false,
                       const Bake* bake = nullptr, bool shortRelease = false,
                       double loopFadeMs = 0.0, bool factsOnly = false,
                       bool struck = false);
  // Attach a tail that reads the rest of `path` on demand. The reader is
  // opened lazily, on the streaming thread, and kept for the buffer's life.
  // `totalFrames` counts RESIDENT frames, not frames of the file: when the
  // head has been converted to another rate the tail is measured in the same
  // frames the voice engine asks for. srcRate/dstRate tell it how to get back
  // to the file.
  void attachTail(SampleBuffer& out, const std::string& path,
                  int64_t totalFrames, double srcRate, double dstRate, bool foldToMono) const;
  // The tails of samples read from a cache, which has the files where they
  // lay when it was written: each reads from its file where the organ is now.
  void findTails(const Store& cached, const OrganModel& model, const std::string& organRootDir) const;
  // Sustain loop from the WAV 'smpl' chunk, applied to what is resident.
  // Where the release begins inside a file that also holds the attack, in
  // FILE frames, or -1 when the file marks no such point.
  // The last cue point in the file, where a release begins; -1 for none.
  static int64_t lastCueInFile(const juce::AudioFormatReader& reader);
  // `grandOrgueLoops`: the rules of an organ defined in GrandOrgue's format
  // (usableLoops); `loopStart` is the chosen loop's, for those rules.
  static int64_t releaseCueInFile(const juce::AudioFormatReader& reader,
                                  int64_t totalFrames, int64_t loopEnd,
                                  bool grandOrgueLoops = false, int64_t loopStart = -1);
  // What the file's own smpl chunk says it sounds at, as a fractional
  // concert-pitch MIDI note. Left negative when the file declares none.
  static void readFileMidiNote(const juce::AudioFormatReader& reader,
                               SampleBuffer& out);
  static void readLoopPoints(const juce::AudioFormatReader& reader,
                             SampleBuffer& out, LoopSelection selection,
                             bool grandOrgueLoops = false);
  // Choose one loop from the metadata, judged against `limitFrames`.
  static void pickLoop(const juce::AudioFormatReader& reader,
                       int64_t limitFrames, LoopSelection selection,
                       int64_t& outStart, int64_t& outEnd, bool grandOrgueLoops = false);
  // Every loop of the file a voice may play: the smpl chunk's loops less those
  // reaching past the release cue and those that overlap no other. An organ
  // defined in GrandOrgue's format keeps a loop with a cue inside it, as
  // GrandOrgue does (#1548); any other keeps it when the file has no other
  // loop (#1659).
  static std::vector<SampleBuffer::LoopSpan> usableLoops(
      const juce::AudioFormatReader& reader, bool grandOrgueLoops = false);
  // Where the chosen loop ends in the FULL file — this is what decides how
  // much has to be preloaded for a note to sustain.
  static int64_t selectLoopEnd(const juce::AudioFormatReader& reader,
                               int64_t totalFrames, LoopSelection selection,
                               bool grandOrgueLoops = false);

  juce::AudioFormatManager formats_;
  int loadThreads_ = 0;
  // 24-bit: what the sample sets are. See SampleStorage.
  SampleStorage storage_ = SampleStorage::Int24;
  bool codeSamples_ = false;
  mp::SplitRiceLevel codeLevel_ = mp::SplitRiceLevel::Medium;
  mp::LossyLevel codeLossy_ = mp::LossyLevel::None;
  // The level samples are coded at: a lossy level's own, or the one chosen.
  mp::SplitRiceLevel codingLevel() const {
    return codeLossy_ != mp::LossyLevel::None ? mp::kLossyCodecLevel : codeLevel_;
  }
  bool loadMono_ = false;
  std::set<Id> monoRanks_;
  std::unordered_set<Id> monoSamples_;  // of monoRanks_, worked out as a load begins
  bool heldMono(Id sampleId) const { return loadMono_ || monoSamples_.count(sampleId) != 0; }
  // How many notes of a rank are loaded: 1 for every note, 2 for every
  // second, 3 for every third.
  int sparseEvery_ = 1;
  ReleaseChoice releaseChoice_ = ReleaseChoice::All;
  int releaseMaxMs_ = 0;
  bool shortReleases_ = false;
  std::unordered_set<Id> shortSamples_;  // this load's, empty when it is off
  std::unordered_set<Id> struckSamples_;  // this load's, empty when releases are whole
  std::set<Id> moreMonoRanks_;
  double loadRate_ = 0.0;   // 0 = keep each file's own rate
  double bakeRate_ = 0.0;
  bool bakeHalfRate_ = false;
  std::function<double(Id, double)> bakeRatio_;
  std::function<double(Id)> bakeFadeMs_;
  std::function<double(Id)> loopFadeMs_;
  std::function<std::vector<std::array<double, 3>>(Id, double)> bakeShelves_;
  std::string shelfStamp_, sharedShelfStamp_;
  // Whether every sample of this load is held in the same frames at both of
  // the device rates sharedRate() stands for, and the cache says so.
  mutable std::atomic<bool> servesBothRates_{true};
  // One sample's request, in `one`; null while nothing is retuned.
  const Bake* bakeFor(Id id, Bake& one) const {
    if (!bakeRatio_ && !bakeShelves_) return nullptr;
    one.rate = bakeRatio_ ? bakeRate_ : 0.0;
    one.keepHalfRate = bakeHalfRate_;
    one.bothRates = &servesBothRates_;
    one.loopFadeMs = bakeRatio_ && bakeFadeMs_ ? bakeFadeMs_(id) : 0.0;
    one.shelves = nullptr;
    if (bakeShelves_) one.shelves = [this, id](double note) { return bakeShelves_(id, note); };
    one.ratio = nullptr;
    if (bakeRatio_) one.ratio = [this, id](double note) { return bakeRatio_(id, note); };
    return &one;
  }
  std::string bakeStamp_;
  // The organ loading is defined in GrandOrgue's format: its files' loops
  // and cues are read by GrandOrgue's rules (usableLoops). Set by loadAll.
  bool grandOrgueLoops_ = false;
  std::string loopsStamp_;  // the loops the definition states itself, for the fingerprint; empty when it states none
  bool streamReleases_ = false;
  bool licenceConfirmed_ = false;
  bool standIns_ = false;
  int64_t streamHead_ = 48000; // one second
  int streamHeadPercent_ = 0;
  // What the audio thread reads. Always points at one of `generations_`.
  std::atomic<const Store*> live_{nullptr};
  // Ownership of every generation ever published, newest last. Only the
  // message thread touches this, under the mutex.
  mutable std::mutex publishMutex_;
  std::vector<std::shared_ptr<const Store>> generations_;
};

} // namespace mp
