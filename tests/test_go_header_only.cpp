// Who an organ is, read without the rest of it.
//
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
#include <utility>
#include <vector>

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

// A full definition takes up to 86 MB, and one table of a few lines says whose
// organ it is. It stands first or last, and each load asks for it twice before
// it reads the organ: each time the whole file was read and parsed.
class OdfHeaderOnlyTest final : public mp::test::Test {
public:
  OdfHeaderOnlyTest() : Test("functional.odf.header-only", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-odf-header-only";
    fs::create_directories(dir);
    const std::string path = (dir / "Header.Organ_Hauptwerk_xml").string();

    const auto read = [&](const std::string& text, bool headerOnly) {
      std::ofstream(path, std::ios::binary) << text;
      mp::OdfLoader loader;
      mp::OdfLoader::Options o;
      o.headerOnly = headerOnly;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      if (!loader.load(path, o, m, d)) return std::string("not loaded");
      return m.organName + " " + std::to_string(m.uniqueOrganId);
    };
    const std::string wanted = "Nancy & S\xc3\xa3o 4711";
    const std::string open =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"4.0\">\n";
    const std::string general =
        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>4711</Identification_UniqueOrganID>"
        "<Identification_Name>Nancy &amp; S\xc3\xa3o</Identification_Name></_General></ObjectList>\n";
    std::string samples = "<ObjectList ObjectType=\"Sample\">";
    for (int i = 1; i <= 4000; ++i)
      samples += "<Sample><SampleID>" + std::to_string(i) + "</SampleID><SampleFilename>Pipes/036-C.wav</SampleFilename></Sample>";
    samples += "</ObjectList>\n";
    const std::string close = "</Hauptwerk>\n";

    for (const auto& [where, text] : std::vector<std::pair<std::string, std::string>>{
             {"first", open + general + samples + close},
             {"last", open + samples + general + close},
             {"between the others", open + samples + general + samples + close},
             {"first after a byte order mark", "\xef\xbb\xbf" + open + general + samples + close},
             {"first after a comment that names a table", open + "<!-- <ObjectList> -->" + general + samples + close},
             {"alone", open + general + close}}) {
      MP_CHECK(read(text, false) == wanted, "the whole file, the table " + where + ": " + read(text, false));
      MP_CHECK(read(text, true) == wanted, "the header alone, the table " + where + ": " + read(text, true));
    }
    // What stands beside the table is not read: here it is no XML at all.
    const std::string rest(300000, '<');
    MP_CHECK(read(open + general + rest, false) == "not loaded", "a file broken past the table does not load");
    MP_CHECK(read(open + general + rest, true) == wanted, "the table first: the rest stays unread");
    MP_CHECK(read(open + "<ObjectList>" + rest + general + close, true) == wanted, "the table last: the rest stays unread");
    MP_CHECK(read(open + samples + close, true) == "not loaded", "a definition without the table says so");

    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
static OdfHeaderOnlyTest g_odfHeaderOnly;

}  // namespace
