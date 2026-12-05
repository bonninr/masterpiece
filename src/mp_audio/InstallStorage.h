// How installed samples are stored (#1470): as the package ships them, or
// re-encoded with WavPack, lossless or hybrid (lossy).
//
// Each sample is encoded to a file of its own beside the original, decoded
// back with the reader the loader uses, and set against the original: the
// same length, the same loops, cue points and recorded pitch, and the same
// audio -- identical for lossless, above a signal-to-noise floor for hybrid.
// Only then does the WavPack file take the original's place, by a rename: a
// cancel or a failure at any point leaves every sample either as shipped or
// fully converted.
//
// A converted file keeps its name, extension and all. The loader, like
// GrandOrgue's, recognises WavPack by its content, so the organ definitions
// stay as they are, and an upgrade of the package later writes its files over
// the same names.
#pragma once

#include <juce_core/juce_core.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace mp {

enum class InstallStorage { AsShipped, WavPackLossless, WavPackLight, WavPackMax };

// Provisional figures, to be settled against real sets.
constexpr double kWavPackLightBitsPerSample = 4.0;  // hybrid, per sample and channel
constexpr double kWavPackMaxBitsPerSample = 3.0;
// The least signal-to-noise ratio a hybrid sample keeps, over the whole file;
// a sample below it stays as shipped.
constexpr double kWavPackHybridSnrFloorDb = 40.0;

bool isHybrid(InstallStorage storage);
double bitsPerSampleOf(InstallStorage storage);  // 0 for lossless and as shipped

enum class StoreResult {
  Converted,
  AlreadyWavPack,
  NotPcm,          // not 16- or 24-bit integer PCM (8 or 32 bit, float, compressed WAV)
  NotWav,          // neither a WAV nor a WavPack file
  Damaged,         // a WAV whose chunks do not add up
  EncodeFailed,
  WriteFailed,
  Differs,         // lossless: the decoded copy is not identical
  BelowFloor,      // hybrid: the signal-to-noise ratio is under the floor
  LoopsDiffer,     // the length, loops, cue points or pitch came back changed
  Cancelled,
};

struct StoreOutcome {
  StoreResult result = StoreResult::NotWav;
  int64_t bytesBefore = 0;
  int64_t bytesAfter = 0;  // the bytes the sample takes afterwards
  double snrDb = 0.0;      // hybrid: the measured ratio; lossless: infinity
};

// Encode `wav` into `out` with WavPack, its other chunks kept in the wrapper.
// Converted, or the reason it was not.
StoreResult encodeWavPack(const juce::File& wav, const juce::File& out, InstallStorage storage,
                          const std::function<bool()>& keepGoing = {});

// Decode `wv` with the sample reader and set it against `wav`. `snrDb` gets
// the measured ratio. Converted when it passes.
StoreResult verifyWavPack(const juce::File& wav, const juce::File& wv, InstallStorage storage, double& snrDb);

// One sample, start to end: encode beside it, verify, replace.
StoreOutcome storeSample(const juce::File& file, InstallStorage storage, const std::function<bool()>& keepGoing = {});

struct StorageReport {
  int64_t bytesBefore = 0;  // every sample file found, as shipped
  int64_t bytesAfter = 0;   // the same files afterwards
  int converted = 0;
  int alreadyWavPack = 0;
  double seconds = 0.0;
  bool cancelled = false;
  double lowestSnrDb = 0.0;  // hybrid: the lowest ratio among the converted; 0 when none
  struct Kept {
    std::string path;
    StoreResult why;
    double snrDb = 0.0;
  };
  std::vector<Kept> kept;  // samples left as shipped, and why
};

// The sample files under `roots` (folders or single files): .wav, .wave and
// .wv, by name. Leftovers of an interrupted run are removed on the way.
std::vector<juce::File> sampleFilesUnder(const std::vector<juce::File>& roots);

// Store every sample under `roots`. `progress` gets 0..1 on the calling thread
// and returns false to cancel; samples are encoded on `threads` threads (0:
// one a core).
StorageReport storeSamples(const std::vector<juce::File>& roots, InstallStorage storage,
                           const std::function<bool(double)>& progress = {}, int threads = 0);

}  // namespace mp
