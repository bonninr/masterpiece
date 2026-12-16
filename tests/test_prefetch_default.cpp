// Prefetch four voices ahead by default: 8-10% less mean render time on the
// test PC and the Linux box. Every settings file before wrote
// "prefetchvoices 0" whether or not the player chose it; only an earlier
// check's choice to turn it on carries over.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;

class PrefetchDefaultTest final : public mp::test::Test {
public:
  PrefetchDefaultTest() : Test("functional.settings.prefetch-default", Category::Functional) {}

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-prefetch-default");
    dir.deleteRecursively();
    dir.createDirectory();
    const auto previous = mp::dataFolder();
    mp::setDataFolder(dir);
    const auto global = dir.getChildFile("settings.mpglobal");
    const auto read = [&global](const char* text) {
      global.replaceWithText(text);
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      return p.prefetchVoices();
    };
    {
      mp::MasterpieceProcessor p;
      MP_CHECK(p.prefetchVoices() == 4, "four voices ahead on a first start");
    }
    MP_CHECK(read("prefetchvoices 0\n") == 4, "an older file's 0 keeps the default");
    MP_CHECK(read("prefetchvoices 4\n") == 4, "an older check's choice carries over");
    MP_CHECK(read("prefetchahead 0\n") == 0, "off, chosen since, stays off");
    {
      global.replaceWithText("");
      mp::MasterpieceProcessor p;
      p.loadGlobalDefaults();
      p.setPrefetchVoices(0);
      MP_CHECK(global.loadFileAsString().contains("prefetchahead 0"), "off is written under the new name");
    }
    MP_CHECK(read(global.loadFileAsString().toRawUTF8()) == 0, "and read back off");
    mp::setDataFolder(previous);
    dir.deleteRecursively();
  }
};
static PrefetchDefaultTest g_prefetchDefault;

#endif
