// One output limit for the whole program (#1396): every table sized by
// outputs takes its size from OutputLimits.h, and no header keeps a number of
// its own, as six did before, at 32 or 64.
#ifdef MP_TEST_HAS_AUDIO
#include "MpTest.h"
#include "../src/mp_audio/LiveLevels.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/OutputCompressor.h"
#include "../src/mp_audio/OutputLimiter.h"
#include "../src/mp_audio/RankEq.h"
#include "../src/mp_audio/VoicingEq.h"

#include <regex>

namespace {

class OutputLimitsTest final : public mp::test::Test {
public:
  OutputLimitsTest() : Test("unit.mixer.output-limits", mp::test::Category::Functional) {}
  void run() override {
    MP_CHECK(mp::OutputLimiter::kMaxPairs == mp::kMaxOutputPairs, "the limiter: every pair");
    MP_CHECK(mp::OutputCompressor::kMaxPairs == mp::kMaxOutputPairs, "the compressor: every pair");
    MP_CHECK(mp::LiveLevels::kMaxPairs == mp::kMaxOutputs, "the live levels: every output");
    MP_CHECK(mp::RankEq::kMaxPairs == mp::kMaxOutputs, "the rank EQ: every output");
    MP_CHECK(mp::VoicingEq::kMaxChannels == mp::kMaxOutputChannels, "the voicing EQ: every channel");
    MP_CHECK(mp::MasterpieceProcessor::kMaxOutputChannels == mp::kMaxOutputChannels &&
                 mp::MasterpieceProcessor::kMaxOutputPairs == mp::kMaxOutputPairs &&
                 mp::MasterpieceProcessor::kMaxOutputs == mp::kMaxOutputs,
             "the processor's names are the same limits");
    MP_CHECK(mp::kMaxOutputChannels == 1024 && mp::kMaxOutputPairs == 512, "1024 channels, 512 pairs");
    // Memory for the outputs in use, not for 1024.
    mp::RankEq eq;
    eq.configure({0}, 1, 1, 48000.0);
    eq.setPairs(4);
    MP_CHECK(eq.pairs() == 4, "the rank EQ keeps memory for the 4 outputs in use");
    eq.setPairs(100000);
    MP_CHECK(eq.pairs() == mp::RankEq::kMaxPairs, "and never past the limit");
    MP_CHECK(mp::VoicingEq(2).channels() == 2, "an output's EQ: two channels of memory");
    MP_CHECK(mp::VoicingEq().channels() == mp::kMaxOutputChannels, "the organ's EQ: every channel");
    // No header sizes outputs with a number of its own.
    const std::regex local(R"(kMax(Output\w*|Pairs)\s*=\s*[0-9])");
    const juce::File src = juce::File(juce::String(MP_TEST_SOURCE_DIR)).getChildFile("src");
    for (const auto& f : src.findChildFiles(juce::File::findFiles, true, "*.h")) {
      if (f.getFileName() == "OutputLimits.h") continue;
      const std::string text = f.loadFileAsString().toStdString();
      MP_CHECK(!std::regex_search(text, local), f.getFileName().toStdString() + " sizes outputs with a number of its own");
    }
  }
};
static OutputLimitsTest g_outputLimits;

}  // namespace
#endif
