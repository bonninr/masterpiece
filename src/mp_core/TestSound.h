// Test Sound: a small organ Masterpiece generates on the player's machine in
// seconds (#882), so the program sounds before a sample set is installed. One
// manual, one stop, a swell pedal and a long stone room. Nothing of it ships
// but this code.
//
// Every recorded key is a sum of fifteen ranks of harmonics, each with its
// own uneven spectrum, slow drifts in pitch and level and a wind shared by
// all of them; flues speak with a chiff, reeds bloom, the basses hit and
// settle. The sustain repeats exactly over its loop, so the loop needs no
// crossfade, and the release follows a cue point in the same file.
#pragma once

#include <filesystem>
#include <functional>
#include <string>

namespace mp {

struct TestSoundOptions {
  int sampleRate = 44100;
  int firstKey = 36;  // C2
  int lastKey = 96;   // C7
  // One key in this many is generated; each serves its neighbours, retuned
  // in the definition.
  int keyStep = 3;
  int threads = 0;  // 0: every core
  double roomSeconds = 8.0;
};

struct TestSoundResult {
  bool ok = false;
  std::string error;
  std::filesystem::path organFile;  // <folder>/TestSound.organ
  std::filesystem::path roomFile;   // <folder>/TestSound/room.wav
  int samples = 0;                  // the files generated
};

// The organ's name, as its console and the organ list show it.
inline constexpr const char* kTestSoundName = "Test Sound";
// Its files' name: <folder>/TestSound.organ and the folder <folder>/TestSound.
inline constexpr const char* kTestSoundStem = "TestSound";

// Writes the organ into `folder`, a path in UTF-8: TestSound.organ, and
// TestSound/ with one 16-bit WAV per generated key and room.wav, the impulse
// response. `progress` is called from the worker threads with 0..1; returning
// false stops the work and leaves nothing behind.
TestSoundResult writeTestSound(const std::string& folder, const TestSoundOptions& options = {},
                                 const std::function<bool(double)>& progress = {});

// The bench organ: what the performance check plays at first start, silently,
// on a second engine (#1422). Two manuals of 61 keys with 12 stops each, a
// rank of 16 stereo samples behind each stop, every sample its own file with
// a loop and a 1.5 s release: about 150 MB, past any processor's cache, as a
// sample set is. Plain tones and noise: the check measures the work of a
// voice, which the timbre does not change.
struct BenchOrganOptions {
  int sampleRate = 48000;
  int manuals = 2;
  int stopsPerManual = 12;
  int threads = 0;  // 0: every core
};
// The bench organ for a computer: with 8 processor threads and 8 GB or more,
// 32 stops a manual, about 400 MB. The 24 stops of the small one end at about
// 10,000 voices with every key down, before a fast processor is late.
BenchOrganOptions benchOrganFor(int processorThreads, int memoryMb);
inline constexpr const char* kBenchStem = "PerformanceBench";
// Writes <folder>/PerformanceBench.organ and <folder>/PerformanceBench/, or
// keeps them when they are there already, whole. `folder` in UTF-8.
TestSoundResult writeBenchOrgan(const std::string& folder, const BenchOrganOptions& options = {},
                                const std::function<bool(double)>& progress = {});

// The generated key that sounds `key`, nearest first and the lower on a tie.
int testSoundSourceKey(int key, const TestSoundOptions& options);

}  // namespace mp
