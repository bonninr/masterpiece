#pragma once
// What the test_core_*.cpp files share: the headers they need, the fixtures and
// a pipe for the voice engine.
//
// Add a test: a class based on mp::test::Test, and one static object of it
// below. The object puts the test in mp::test::registry(). Every fixture is a
// synthetic organ of our own, under tests/fixtures/.

#include "MpTest.h"

#include "../src/mp_core/CodmCompiler.h"
#include "../src/mp_sampler/TouchPages.h"
#include "../src/mp_audio/FixedKeyMap.h"
#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_archive/OrganArchive.h"
#include "../src/mp_core/Perspectives.h"
#include "../src/mp_core/ContainerPath.h"
#include "../src/mp_core/PathCase.h"
#include "../src/mp_core/Utf8Path.h"
#include "../src/mp_core/KeyboardLayout.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/Temperament.h"
#include "../src/mp_audio/AudioGraph.h"
#include "../src/mp_core/LoadProgress.h"
#include "../src/mp_audio/SystemMemory.h"
#include "../src/mp_audio/MixerConfig.h"
#include "../src/mp_audio/VoicingSet.h"
#include "../src/mp_audio/VoicingSelection.h"
#include "../src/mp_audio/Favourites.h"
#include "../src/mp_control/Control.h"
#include "../src/mp_control/Registration.h"
#include "../src/mp_control/DeviceProfile.h"
#include "../src/mp_control/MidiMap.h"
#include "../src/mp_control/GrandOrgueMidi.h"
#include "../src/mp_control/LcdPanel.h"
#include "../src/mp_control/Combinations.h"

#include <set>
#include "../src/mp_control/StageSwitches.h"
#include "../src/mp_control/EventNetwork.h"
#include "../src/mp_control/PlayerCombinations.h"
#include "../src/mp_control/WindSolver.h"
#include "../src/mp_control/SwitchNetwork.h"
#ifdef MP_TEST_HAS_SAMPLER
#include "../src/mp_sampler/StreamingEngine.h"
#include "../src/mp_sampler/DiskProbe.h"
#include "../src/mp_sampler/VoiceEngine.h"
#endif
#ifdef MP_TEST_HAS_DSP
#include "../src/mp_dsp/Dsp.h"
#endif
#ifdef MP_TEST_HAS_AUDIO
#include "../src/mp_audio/AudioRecorder.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MidiPorts.h"
#include "../src/mp_audio/SampleLibrary.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_core/JpegCheck.h"
#include "../src/mp_ui/VirtualDisplaysWindow.h"
#include "../src/mp_ui/BmpImage.h"
#include "../src/mp_ui/UpdateCheck.h"
#include "../src/mp_ui/Console.h"
#include "../src/mp_audio/Convolver.h"
#include "../src/mp_audio/VoicingEq.h"
#include "../src/mp_audio/VoicingEqPresets.h"
#include "../src/mp_ui/Panels.h"
#include "../src/mp_ui/Settings.h"
#include "../src/mp_ui/MidiEventDialog.h"
#include "../src/mp_audio/Translations.h"
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <chrono>
#include <limits>
#include <clocale>
#include <ctime>
#include <thread>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <unordered_set>
#ifndef _WIN32
#include <sys/stat.h>
#include <unistd.h>
#endif

using mp::test::Category;

#ifndef MP_TEST_FIXTURES_DIR
#define MP_TEST_FIXTURES_DIR "fixtures"
#endif

inline std::string readFixture(const char* name) {
  std::ifstream f(std::string(MP_TEST_FIXTURES_DIR) + "/" + name,
                  std::ios::binary);
  std::ostringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

inline bool loadFixture(const char* name, mp::OrganModel& m,
                         mp::OdfDiagnostics& d) {
  const std::string xml = readFixture(name);
  if (xml.empty())
    throw mp::test::Failure(std::string("fixture unreadable: ") + name);
  mp::OdfLoader l;
  mp::OdfLoader::Options o;
  return l.loadFromXmlString(xml, name, o, m, d);
}

#ifdef MP_TEST_HAS_SAMPLER
namespace voicetest {

// A pipe sample: `hz` at `sr`, with a sustain loop over its second half.
inline mp::SampleBuffer makeTone(double hz, double sr, int frames,
                                 int channels = 1, bool loop = true) {
  mp::SampleBuffer b;
  b.numChannels = channels;
  b.sampleRate = sr;
  b.numFrames = frames;
  b.frames.resize(static_cast<size_t>(frames) * static_cast<size_t>(channels));
  for (int i = 0; i < frames; ++i)
    for (int c = 0; c < channels; ++c)
      b.frames[static_cast<size_t>(i) * static_cast<size_t>(channels) +
               static_cast<size_t>(c)] =
          static_cast<float>(std::sin(2.0 * 3.141592653589793 * hz * i / sr));
  if (loop) {
    b.loopStart = frames / 2;
    b.loopEnd = frames;
  }
  return b;
}

inline double rms(const std::vector<float>& v) {
  if (v.empty()) return 0.0;
  double acc = 0.0;
  for (float x : v) acc += static_cast<double>(x) * x;
  return std::sqrt(acc / static_cast<double>(v.size()));
}

// A pipe with one layer, one attack (sample 1) and one release (sample 2).
struct Fixture {
  mp::Pipe pipe;
  mp::SampleBuffer attack;
  mp::SampleBuffer release;

  Fixture() {
    attack = makeTone(440.0, 48000.0, 4800);
    release = makeTone(220.0, 48000.0, 2400, 1, false);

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

    pipe.pipeId = 100;
    pipe.midiNote = 69;
    pipe.layers.push_back(std::move(layer));
  }

  mp::SampleProvider provider() {
    return [this](mp::Id id) -> const mp::SampleBuffer* {
      if (id == 1) return &attack;
      if (id == 2) return &release;
      return nullptr;
    };
  }
};

} // namespace voicetest
#endif  // MP_TEST_HAS_SAMPLER
