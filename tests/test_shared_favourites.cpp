// Favourites shared between the program and the plugin (#1486): two
// instances on one computer read and write one list, and each picks up what
// the other saved without reloading its organ.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

using mp::test::Category;

namespace {
juce::File writeSharedOrgan(const juce::File& folder, const juce::String& name) {
  const juce::File file = folder.getChildFile(name + ".organ");
  file.replaceWithText(
      "[Organ]\r\nChurchName=" + name +
      "\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfWindchestGroups=1\r\n"
      "[WindchestGroup001]\r\nName=Main\r\n"
      "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=3\r\nFirstAccessibleKeyMIDINoteNumber=36\r\n"
      "NumberOfAccessibleKeys=3\r\nNumberOfStops=1\r\nStop001=001\r\n"
      "[Stop001]\r\nName=Principal 8\r\nNumberOfLogicalPipes=3\r\nNumberOfAccessiblePipes=3\r\n"
      "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=001\r\nPipe001=P\036.wav\r\n"
      "Pipe002=P\037.wav\r\nPipe003=P\038.wav\r\n");
  return file;
}
}  // namespace

class SharedFavouritesTest final : public mp::test::Test {
public:
  SharedFavouritesTest() : Test("functional.favourites.shared", Category::Functional) {}

  void run() override {
    juce::MessageManager::getInstance();
    const juce::File root =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-shared-favourites");
    root.deleteRecursively();
    root.createDirectory();
    const juce::File before = mp::dataFolder();
    mp::setDataFolder(root.getChildFile("data"));
    const juce::File first = writeSharedOrgan(root, "First");
    const juce::File second = writeSharedOrgan(root, "Second");
    const juce::File third = writeSharedOrgan(root, "Third");

    {
      // The program and the plugin, both running.
      mp::MasterpieceProcessor program, plugin;
      program.loadGlobalDefaults();
      plugin.loadGlobalDefaults();
      MP_CHECK(program.loadOrgan(first, 0, true).ok, "the program loads the first organ");
      MP_CHECK(plugin.loadOrgan(second, 0, true).ok, "the plugin loads the second organ");

      MP_CHECK(program.addCurrentOrganToFavourites() == 1, "the program saves the first organ on slot 1");
      MP_CHECK(plugin.refreshFavourites(), "the plugin sees the list changed");
      MP_CHECK(plugin.favourites().organs.slotOf(first.getFullPathName().toStdString()) == 1,
               "the plugin shows the program's favourite");
      MP_CHECK(!plugin.refreshFavourites(), "nothing new: nothing changes");

      MP_CHECK(plugin.addCurrentOrganToFavourites() == 2, "the plugin saves the second organ on slot 2");
      MP_CHECK(program.refreshFavourites(), "the program sees the list changed");
      MP_CHECK(program.favourites().organs.count() == 2, "the program shows both favourites");

      // A save for any other reason keeps what the other one added.
      MP_CHECK(program.loadOrgan(third, 0, true).ok, "the program loads the third organ");
      program.markFavouriteOffered();
      {
        mp::MasterpieceProcessor fresh;
        fresh.loadGlobalDefaults();
        MP_CHECK(fresh.favourites().organs.count() == 2,
                 "a save of something else keeps both: " + std::to_string(fresh.favourites().organs.count()));
      }

      // A favourite added by one while the other has not looked yet.
      MP_CHECK(program.addCurrentOrganToFavourites() == 3, "the program saves the third organ on slot 3");
      plugin.setLastTab("Panel 2");  // the plugin writes the file without looking first
      {
        mp::MasterpieceProcessor fresh;
        fresh.loadGlobalDefaults();
        MP_CHECK(fresh.favourites().organs.count() == 3,
                 "the plugin's save keeps the program's new one: " +
                     std::to_string(fresh.favourites().organs.count()));
      }

      // A removal reaches the other one too.
      plugin.refreshFavourites();
      plugin.favourites().organs.clear(1);
      plugin.saveFavourites();
      MP_CHECK(program.refreshFavourites(), "the program sees the removal");
      MP_CHECK(program.favourites().organs.at(1).empty() && program.favourites().organs.count() == 2,
               "the program shows the list without it");
    }
    mp::setDataFolder(before);
    root.deleteRecursively();
  }
};
static SharedFavouritesTest g_sharedFavourites;

#endif
