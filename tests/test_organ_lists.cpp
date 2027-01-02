// The Open window's lists (#1259): versions of one organ in a Hauptwerk
// organs folder, and no organ listed as installed from Masterpiece's own
// folder.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_archive/OrganArchive.h"

#include <algorithm>
#include <string>

namespace {

using mp::test::Category;

void writeDefinition(const juce::File& f, const std::string& packages) {
  f.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                    "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>" +
                    f.getFileNameWithoutExtension() +
                    "</Identification_Name></_General></ObjectList>"
                    "<ObjectList ObjectType=\"RequiredInstallationPackage\">" +
                    juce::String(packages) + "</ObjectList></Hauptwerk>");
}

std::string full(int id) {
  return "<RequiredInstallationPackage><InstallationPackageID>" + std::to_string(id) +
         "</InstallationPackageID></RequiredInstallationPackage>";
}

class OrganListsTest final : public mp::test::Test {
public:
  OrganListsTest() : Test("functional.ui.organ-lists", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-organ-lists");
    root.deleteRecursively();
    const juce::File defs = root.getChildFile("OrganDefinitions");
    defs.createDirectory();
    const auto surround = defs.getChildFile("Rotterdam Hoofdorgel Surround.Organ_Hauptwerk_xml");
    const auto wet = defs.getChildFile("Rotterdam Hoofdorgel Wet.Organ_Hauptwerk_xml");
    const auto caen = defs.getChildFile("Caen St. Etienne.Organ_Hauptwerk_xml");
    const auto compact = defs.getChildFile("Rotterdam Hoofdorgel Dry.Organ_Hauptwerk_xml");
    writeDefinition(surround, full(10) + full(11));
    writeDefinition(wet, full(11));
    writeDefinition(caen, full(20));
    writeDefinition(compact, "<o><a>10</a><b>P</b></o>");

    const auto v = mp::MasterpieceProcessor::organVersions(surround);
    MP_CHECK(v.contains(surround) && v.contains(wet) && v.contains(compact),
             "the perspectives of the same packages are versions: " + std::to_string(v.size()));
    MP_CHECK(!v.contains(caen), "another organ in the same OrganDefinitions is not");
    const auto c = mp::MasterpieceProcessor::organVersions(caen);
    MP_CHECK(c.size() == 1 && c.contains(caen), "an organ with no other perspective has itself only");

    // An organ played from its RAR packages: unpacked by Masterpiece, listed
    // while its RAR is there, with the RAR's path; never a library.
    mp::MasterpieceProcessor proc;
    const juce::File rar = root.getChildFile("Lemmer.CompPkg.Hauptwerk.rar");
    rar.replaceWithText("not really a RAR");
    const juce::File unpacked = proc.packagedRoot().getChildFile("mp-test-1259");
    unpacked.deleteRecursively();
    unpacked.getChildFile("OrganDefinitions").createDirectory();
    unpacked.getChildFile("OrganInstallationPackages").createDirectory();
    const juce::File lemmer = unpacked.getChildFile("OrganDefinitions/Lemmer.Organ_Hauptwerk_xml");
    writeDefinition(lemmer, full(30));
    MP_CHECK(mp::writeArchiveMarker(unpacked.getFullPathName().toStdString(), rar.getFullPathName().toStdString()),
             "the unpacked folder names its RAR");
    MP_CHECK(mp::MasterpieceProcessor::isUnpackedPackage(unpacked), "and is known as unpacked");
    MP_CHECK(!mp::MasterpieceProcessor::isUnpackedPackage(root), "an organs folder is not");
    MP_CHECK(proc.installedOrgans().contains(lemmer), "with its RAR there, the organ is listed");
    MP_CHECK(mp::MasterpieceProcessor::packagedArchiveOf(lemmer) == rar, "with the RAR's path");
    proc.rememberSampleLibrary(unpacked);
    rar.deleteFile();
    MP_CHECK(!proc.installedOrgans().contains(lemmer),
             "its RAR removed, it is not listed, though it was offered as a library");
    unpacked.deleteRecursively();
    root.deleteRecursively();
  }
};
static OrganListsTest g_organLists;

// Another organs folder is chosen: the organs in the one before stay where
// they are and stay listed, GrandOrgue organs too.
class OrgansFolderBeforeTest final : public mp::test::Test {
public:
  OrgansFolderBeforeTest() : Test("functional.ui.organs-folder-before", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-organs-folder-before");
    root.deleteRecursively();
    const auto first = root.getChildFile("First"), second = root.getChildFile("Second"), third = root.getChildFile("Third");
    for (const auto& dir : {first, second, third}) dir.createDirectory();
    const auto small = first.getChildFile("GrandOrgue/Small/Small.organ");
    small.getParentDirectory().createDirectory();
    small.replaceWithText("[Organ]\nChurchName=Small\n");
    {
      mp::MasterpieceProcessor proc;
      proc.setOrgansFolder(first);
      MP_CHECK(proc.installedOrgans().contains(small), "the organ in the organs folder is listed");
      proc.setOrgansFolder(second);
      MP_CHECK(proc.installedOrgans().contains(small), "another folder chosen, it is still listed");
      proc.setOrgansFolder(third);
      const auto known = proc.sampleLibraries();
      MP_CHECK(std::find(known.begin(), known.end(), second) == known.end(), "an empty folder left again is not kept");
      proc.setOrgansFolder(first);
      MP_CHECK(proc.installedOrgans().size() == 1, "back in the first folder, the organ is listed once");
      proc.setOrgansFolder(second);
    }
    mp::MasterpieceProcessor next;
    next.loadGlobalDefaults();
    MP_CHECK(next.installedOrgans().contains(small), "and it is there after a new start");
    root.deleteRecursively();
  }
};
static OrgansFolderBeforeTest g_organsFolderBefore;

}  // namespace

#endif
