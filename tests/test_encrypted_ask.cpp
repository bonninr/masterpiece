// A set with part of its samples encrypted (.hbw/.hbx) asks before a sample
// is read whether to load the rest (#1775): free demo ranks beside paid ranks
// encrypted for another program. A no stops the load; a yes is kept with the
// organ, and the question comes back only when more encrypted samples join.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/SampleLibrary.h"

#include <cmath>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

namespace {

using mp::test::Category;

// Two stops: a Principal of plain files, a Trumpet of encrypted ones; with
// `allLocked`, the Principal's files are encrypted too.
std::string organText(bool allLocked) {
  const std::string plain = allLocked ? "hbw" : "wav";
  std::string s =
      "[Organ]\r\nChurchName=Part locked\r\nHasPedals=N\r\nNumberOfManuals=1\r\n"
      "NumberOfWindchestGroups=1\r\n[WindchestGroup001]\r\nName=G\r\n"
      "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=3\r\nNumberOfStops=2\r\nStop001=001\r\nStop002=002\r\n";
  const auto stop = [&s](int n, const char* name, const std::string& dir, const std::string& ext) {
    const std::string id = "00" + std::to_string(n);
    s += "[Stop" + id + "]\r\nName=" + name +
         "\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
         "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\n";
    for (int p = 1; p <= 3; ++p)
      s += "Pipe00" + std::to_string(p) + "=" + dir + "\\03" + std::to_string(5 + p) + "." + ext + "\r\n";
  };
  stop(1, "Principal 8", "P8", plain);
  stop(2, "Trumpet 8", "T8", "hbw");
  return s;
}

void writeTone(const juce::File& wav) {
  wav.getParentDirectory().createDirectory();
  juce::WavAudioFormat fmt;
  std::unique_ptr<juce::FileOutputStream> os(wav.createOutputStream());
  std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, {}, 0));
  juce::AudioBuffer<float> tone(1, 4800);
  for (int i = 0; i < 4800; ++i)
    tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 220.0 * i / 48000.0)));
  w->writeFromAudioSampleBuffer(tone, 0, 4800);
}

class EncryptedAskTest final : public mp::test::Test {
public:
  EncryptedAskTest() : Test("functional.samples.encrypted-part-asks", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-encrypted-part-asks");
    dir.deleteRecursively();
    dir.createDirectory();
    for (int p = 1; p <= 3; ++p) {
      writeTone(dir.getChildFile("P8").getChildFile("03" + juce::String(5 + p) + ".wav"));
      // The locked files are there, as an installed set has them: never opened.
      dir.getChildFile("T8").createDirectory();
      dir.getChildFile("T8").getChildFile("03" + juce::String(5 + p) + ".hbw").replaceWithText("locked");
    }
    const juce::File odf = dir.getChildFile("part-locked.organ");
    odf.replaceWithText(juce::String::fromUTF8(organText(false).c_str()));

    struct Asked {
      int times = 0;
      int encrypted = 0, wanted = 0;
      std::vector<std::string> ranks;
    };
    Asked asked;
    const auto asker = [&asked](bool answer) {
      return [&asked, answer](const std::string&, int encrypted, int wanted, const std::vector<std::string>& ranks) {
        ++asked.times;
        asked.encrypted = encrypted;
        asked.wanted = wanted;
        asked.ranks = ranks;
        return answer;
      };
    };
    {
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      settings.deleteFile();

      // The count, from the definition alone.
      {
        const auto r = proc.loadOrgan(odf, 0, true);
        MP_CHECK(r.ok, "the console loads: " + r.error);
        const auto share = mp::encryptedShare(proc.organModel(), nullptr);
        MP_CHECK(share.wanted == 6 && share.encrypted == 3 && share.ranks.size() == 1,
                 "6 samples wanted, 3 of them encrypted, in one rank: " + std::to_string(share.wanted) + ", " +
                     std::to_string(share.encrypted) + ", " + std::to_string(share.ranks.size()));
        std::unordered_set<mp::Id> principal;
        for (const auto& [rankId, rank] : proc.organModel().ranks)
          if (rank.name.find("Principal") != std::string::npos) principal.insert(rankId);
        const auto without = mp::encryptedShare(proc.organModel(), &principal);
        MP_CHECK(principal.size() == 1 && without.wanted == 3 && without.encrypted == 0,
                 "with the encrypted rank left out, none of the samples wanted is encrypted");
      }

      // A no: the load stops before a sample is read.
      proc.encryptedAsker = asker(false);
      auto r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(!r.ok && r.error == "cancelled" && r.encryptedAsked && r.encryptedRefused,
               "a no stops the load as Cancel does");
      MP_CHECK(asked.times == 1 && asked.encrypted == 3 && asked.wanted == 6 && asked.ranks.size() == 1 &&
                   asked.ranks[0].find("Trumpet") != std::string::npos,
               "the question names 3 of 6 samples and the Trumpet's rank: " + std::to_string(asked.encrypted) +
                   " of " + std::to_string(asked.wanted) + ", " +
                   (asked.ranks.empty() ? std::string("no rank") : asked.ranks[0]));
      MP_CHECK(r.samples.loaded == 0, "and no sample is read");

      // A yes: the rest loads, and the answer stays with the organ.
      proc.encryptedAsker = asker(true);
      r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && r.encryptedAsked && !r.encryptedRefused && asked.times == 2,
               "a yes loads the organ: " + r.error);
      MP_CHECK(r.samples.loaded == 3 && r.samples.encrypted == 3,
               "the Principal's 3 samples load, the Trumpet's 3 are counted encrypted: " +
                   std::to_string(r.samples.loaded) + ", " + std::to_string(r.samples.encrypted));
      proc.saveSettingsIfDirty();
      MP_CHECK(settings.loadFileAsString().contains("encryptedok 3"), "the organ's file keeps the answer");
      r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && !r.encryptedAsked && asked.times == 2, "the next load does not ask again");
      settings.deleteFile();
    }
    {
      // A program started again reads the answer from the organ's file.
      mp::MasterpieceProcessor first;
      first.encryptedAsker = asker(true);
      first.settingsFileFor(odf).deleteFile();
      MP_CHECK(first.loadOrgan(odf, 0, false).ok, "the organ loads");
      first.saveSettingsIfDirty();
      mp::MasterpieceProcessor second;
      second.encryptedAsker = asker(false);
      const int before = asked.times;
      const auto r = second.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && asked.times == before, "a new start does not ask again either");
      second.settingsFileFor(odf).deleteFile();
    }
    {
      // Every sample encrypted: nothing to load the rest of, so no question;
      // the load says so when it ends, as before.
      odf.replaceWithText(juce::String::fromUTF8(organText(true).c_str()));
      mp::MasterpieceProcessor proc;
      proc.settingsFileFor(odf).deleteFile();
      proc.encryptedAsker = asker(false);
      const int before = asked.times;
      const auto r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && asked.times == before && r.samples.loaded == 0 && r.samples.encrypted == 6,
               "an organ encrypted whole is not asked about: " + std::to_string(r.samples.encrypted));
      proc.settingsFileFor(odf).deleteFile();
    }
    {
      // Unset, as in the renderer: the rest loads without a question.
      odf.replaceWithText(juce::String::fromUTF8(organText(false).c_str()));
      mp::MasterpieceProcessor proc;
      proc.settingsFileFor(odf).deleteFile();
      const auto r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && !r.encryptedAsked && r.samples.loaded == 3, "with no one to ask, the rest loads");
      proc.settingsFileFor(odf).deleteFile();
    }
    dir.deleteRecursively();
  }
};
static EncryptedAskTest g_encryptedAsk;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
