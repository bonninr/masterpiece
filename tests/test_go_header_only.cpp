// Who a GrandOrgue organ is, read without its console. The settings files are
// named by the organ's name and id, and finding them loaded the definition a
// second time in full, measuring every bitmap on disk: a loose .organ beside
// none of its images spent minutes on it. The header-only read stops after
// the _General row and must name the organ exactly as the full load does, or
// a player's settings are left behind under the old name.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganModel.h"

#include <filesystem>
#include <fstream>
#include <string>

namespace {

using mp::test::Category;

class GrandOrgueHeaderOnlyTest final : public mp::test::Test {
public:
  GrandOrgueHeaderOnlyTest() : Test("functional.grandorgue.header-only", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-go-header-only";
    fs::create_directories(dir);
    const fs::path file = dir / "Header.organ";
    {
      // A Latin-1 name (the e acute is one byte), and a panel whose images are
      // in a folder that is not there.
      std::ofstream f(file, std::ios::binary);
      f << "[Organ]\nChurchName=Saint-Andr\xe9\nHasPedals=N\nNumberOfManuals=1\n"
           "NumberOfWindchestGroups=1\nNumberOfPanels=0\nAmplitudeLevel=50\n"
           "[WindchestGroup001]\nName=Main\n"
           "[Manual001]\nName=Great\nNumberOfLogicalKeys=12\nFirstAccessibleKeyMIDINoteNumber=36\n"
           "NumberOfAccessibleKeys=12\nNumberOfStops=1\nStop001=1\n"
           "[Stop001]\nName=Principal 8\nDisplayed=Y\nNumberOfLogicalPipes=1\nNumberOfAccessiblePipes=1\n"
           "FirstAccessiblePipeLogicalKeyNumber=1\nWindchestGroup=1\nPipe001=Missing\\P\\036.wav\n"
           "ImageOn=Missing\\Images\\on.png\nImageOff=Missing\\Images\\off.png\n";
    }
    const std::string path = file.string();

    mp::OdfLoader loader;
    mp::OdfLoader::Options full;
    mp::OrganModel whole;
    mp::OdfDiagnostics wholeDiag;
    MP_CHECK(loader.load(path, full, whole, wholeDiag), "the full definition loads");

    mp::OdfLoader::Options header;
    header.headerOnly = true;
    mp::OrganModel head;
    mp::OdfDiagnostics headDiag;
    MP_CHECK(loader.load(path, header, head, headDiag), "the header alone loads");

    MP_CHECK(!whole.organName.empty() && head.organName == whole.organName,
             "the same name either way: \"" + head.organName + "\" and \"" + whole.organName + "\"");
    MP_CHECK(whole.uniqueOrganId != 0 && head.uniqueOrganId == whole.uniqueOrganId,
             "the same organ id either way: " + std::to_string(head.uniqueOrganId) + " and " +
                 std::to_string(whole.uniqueOrganId));

    const mp::GrandOrgueImportReport rep = mp::convertGrandOrgue(path, true);
    MP_CHECK(rep.ok && rep.xml.find("_General") != std::string::npos, "the header holds the _General row");
    MP_CHECK(rep.xml.find("Principal 8") == std::string::npos, "and nothing past it: no stop");

    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
static GrandOrgueHeaderOnlyTest g_grandOrgueHeaderOnly;

}  // namespace
