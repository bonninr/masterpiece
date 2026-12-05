// Duplicate for presets (#1390): a voicing EQ preset, the program's or the
// player's, copied as a new one of the player's under a free name; a split
// keyboard preset copied to the first free slot. Presets are the program's,
// shared by every organ, so a copy is on every organ at once.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/VoicingEqPresets.h"

#include <cmath>

using mp::test::Category;

namespace {

class PresetDuplicateTest final : public mp::test::Test {
public:
  PresetDuplicateTest() : Test("functional.presets.duplicate", Category::Functional) {}
  void run() override {
    // The bank on its own.
    mp::VoicingEqPresets bank;
    const int warm = bank.duplicate(4);
    const auto* w = bank.find(warm);
    MP_CHECK(w != nullptr && !w->factory() && w->name == "Warm copy", "Warm duplicated as Warm copy, the player's");
    MP_CHECK(w != nullptr && std::fabs(w->eq.bandsDb[0] - 1.0) < 0.01 && std::fabs(w->eq.gainDb + 1.0) < 0.01,
             "with Warm's curve");
    const int again = bank.duplicate(4);
    MP_CHECK(bank.find(again) != nullptr && bank.find(again)->name == "Warm copy 2", "a second copy takes a free name");
    MP_CHECK(bank.duplicate(9999) == 0, "no preset, no copy");

    // Through the processor: kept in the general settings file.
    const juce::File global = mp::dataFolder().getChildFile("settings.mpglobal");
    const bool had = global.existsAsFile();
    const juce::String before = had ? global.loadFileAsString() : juce::String();
    const juce::File split = mp::SplitKeyboardHost::sharedFile();
    const bool hadSplit = split.existsAsFile();
    const juce::String splitBefore = hadSplit ? split.loadFileAsString() : juce::String();
    int copy = 0;
    {
      mp::MasterpieceProcessor proc;
      proc.loadGlobalDefaults();
      copy = proc.duplicateVoicingEqPreset(3);
      MP_CHECK(copy >= mp::VoicingEqPresets::kFirstOwn && proc.lastVoicingEqPreset() == copy,
               "Chiff duplicated, the copy the one last chosen, ready to rename");
      MP_CHECK(proc.renameVoicingEqPreset(copy, "Chiff, mine"), "and renamed");

      // A split preset of the player's, then its copy.
      auto& host = proc.splitKeyboard();
      host.saveAsPreset(mp::split::kFactoryPresets, "Two hands");
      const int slot = host.duplicatePreset(mp::split::kFactoryPresets);
      MP_CHECK(slot > mp::split::kFactoryPresets && slot < mp::split::kPresetCount, "the split preset copied to a free slot");
      MP_CHECK(host.presetName(slot) == "Two hands copy", "under its name and copy");
      MP_CHECK(host.duplicatePreset(-1) < 0, "no preset, no copy");
    }
    {
      mp::MasterpieceProcessor proc;  // the next start
      proc.loadGlobalDefaults();
      const auto* p = proc.voicingEqPresets().find(copy);
      MP_CHECK(p != nullptr && p->name == "Chiff, mine", "the copy is kept");
    }
    if (had) global.replaceWithText(before);
    else global.deleteFile();
    if (hadSplit) split.replaceWithText(splitBefore);
    else split.deleteFile();
  }
};
static PresetDuplicateTest g_presetDuplicate;

}  // namespace

#endif
