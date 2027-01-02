// A button pressed on a console page in a browser that goes away comes up by
// itself, though nobody asks for that page again.
#ifdef MP_TEST_HAS_API
#include "MpTest.h"

#include "../src/mp_api/ConsolePages.h"
#include "../src/mp_audio/MasterpieceProcessor.h"

namespace {

using mp::test::Category;
using namespace mp::api;

class PageLetsGoTest final : public mp::test::Test {
public:
  PageLetsGoTest() : Test("functional.api.page-lets-go", Category::Functional) {}
  void run() override {
    const juce::ScopedJuceInitialiser_GUI gui;
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-page-lets-go");
    root.deleteRecursively();
    const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
    const auto odf = root.getChildFile("OrganDefinitions").getChildFile("page.Organ_Hauptwerk_xml");
    pkg.createDirectory();
    odf.getParentDirectory().createDirectory();
    {
      const juce::Image img(juce::Image::RGB, 40, 60, true);
      juce::FileOutputStream out(pkg.getChildFile("knob.png"));
      juce::PNGImageFormat().writeImageToStream(img, out);
    }
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Page lets go</Identification_Name>"
        "<Identification_UniqueOrganID>7115</Identification_UniqueOrganID></_General></ObjectList>"
        "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
        "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><Switch><SwitchID>1200</SwitchID><Name>Bell</Name><Latching>N</Latching>"
        "<Clickable>Y</Clickable><Disp_ImageSetInstanceID>20</Disp_ImageSetInstanceID>"
        "<Disp_ImageSetIndexEngaged>1</Disp_ImageSetIndexEngaged>"
        "<Disp_ImageSetIndexDisengaged>1</Disp_ImageSetIndexDisengaged></Switch></ObjectList>"
        "<ObjectList ObjectType=\"DisplayPage\"><DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage></ObjectList>"
        "<ObjectList ObjectType=\"ImageSet\"><ImageSet><ImageSetID>10</ImageSetID><Name>Knob</Name>"
        "<InstallationPackageID>1</InstallationPackageID><ImageWidthPixels>40</ImageWidthPixels>"
        "<ImageHeightPixels>60</ImageHeightPixels></ImageSet></ObjectList>"
        "<ObjectList ObjectType=\"ImageSetElement\"><ImageSetElement><ImageSetID>10</ImageSetID>"
        "<ImageIndexWithinSet>1</ImageIndexWithinSet><BitmapFilename>knob.png</BitmapFilename></ImageSetElement></ObjectList>"
        "<ObjectList ObjectType=\"ImageSetInstance\"><ImageSetInstance><ImageSetInstanceID>20</ImageSetInstanceID>"
        "<Name>Knob</Name><ImageSetID>10</ImageSetID><DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet>"
        "<DisplayPageID>1</DisplayPageID><ScreenLayerNumber>5</ScreenLayerNumber>"
        "<LeftXPosPixels>0</LeftXPosPixels><TopYPosPixels>0</TopYPosPixels></ImageSetInstance></ObjectList></Hauptwerk>");
    {
      mp::MasterpieceProcessor proc;
      proc.prepareToPlay(48000.0, 256);
      MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
      ConsolePages pages(proc);
      MP_CHECK(pages.pointer(0, 0, ConsolePages::Phase::Down, {20, 30}) == Error::None, "the button is pressed");
      MP_CHECK(proc.switchEngaged(1200), "and is down");
      const juce::uint32 now = juce::Time::getMillisecondCounter();
      pages.releaseStale(now);
      MP_CHECK(proc.switchEngaged(1200), "it stays down while it is held");
      pages.releaseStale(now + ConsolePages::kHeldMs + 1);
      MP_CHECK(!proc.switchEngaged(1200), "and comes up once nobody lets go of it");
      MP_CHECK(pages.pointer(0, 0, ConsolePages::Phase::Up, {20, 30}) == Error::None && !proc.switchEngaged(1200),
               "a release that comes late changes nothing");
    }
    root.deleteRecursively();
  }
};
PageLetsGoTest g_pageLetsGo;

}  // namespace

#endif  // MP_TEST_HAS_API
