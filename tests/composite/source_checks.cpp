// Definitions read, catalogued and written back; then the composite and what
// is compiled from it (Stage2Tests.cpp).
//
//   mm-tests [--shims <folder>] [--go <folder>] [--engine <n>]
//
// --shims: a folder of organs, each with OrganDefinitions/*.Organ_Hauptwerk_xml.
// --go:    a folder of GrandOrgue composites, each in a folder of its own.
// --engine: how many of the shim definitions also go through Masterpiece's
//           loader, read as written back and compared with the original
//           (default 12, spread over the list; -1 for all).
#include "../../src/mp_composite/blend/Composite.h"
#include "../../src/mp_composite/doc/HwDocument.h"
#include "../../src/mp_composite/source/SourceOrgan.h"

#include "CompositeChecks.h"
#include "../../src/mp_core/OdfLoader.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using compositechecks::check;
using composite::HwDocument;
using composite::SourceOrgan;

namespace {

std::string readAll(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  std::ostringstream all;
  all << in.rdbuf();
  return all.str();
}

const char* kFull = R"(<?xml version="1.0" encoding="UTF-8"?>
<Hauptwerk FileFormat="Organ" FileFormatVersion="4.00">
<ObjectList ObjectType="_General">
  <_General>
    <Identification_UniqueOrganID>800123</Identification_UniqueOrganID>
    <Identification_Name>Two ranks &amp; a stop</Identification_Name>
  </_General>
</ObjectList>
<ObjectList ObjectType="RequiredInstallationPackage">
  <RequiredInstallationPackage><InstallationPackageID>1704</InstallationPackageID><Name>Caen</Name><SupplierName>SP</SupplierName></RequiredInstallationPackage>
</ObjectList>
<ObjectList ObjectType="Division"><Division><DivisionID>1</DivisionID><Name>Great</Name></Division></ObjectList>
<ObjectList ObjectType="Rank">
  <Rank><RankID>10</RankID><Name>Montre 8</Name></Rank>
  <Rank><RankID>11</RankID><Name>Unknown thing</Name><SomethingNew>kept</SomethingNew></Rank>
</ObjectList>
<ObjectList ObjectType="Stop"><Stop><StopID>5</StopID><Name>Montre 8</Name><DivisionID>1</DivisionID></Stop></ObjectList>
<ObjectList ObjectType="StopRank"><StopRank><StopID>5</StopID><RankID>10</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode><NumberOfMappedDivisionInputNodes>2</NumberOfMappedDivisionInputNodes></StopRank></ObjectList>
<ObjectList ObjectType="Sample">
  <Sample><SampleID>100</SampleID><InstallationPackageID>1704</InstallationPackageID><SampleFilename>pipe/036-C.wav</SampleFilename></Sample>
  <Sample><SampleID>101</SampleID><InstallationPackageID>1704</InstallationPackageID><SampleFilename>pipe/037-C#.wav</SampleFilename></Sample>
  <Sample><SampleID>102</SampleID><InstallationPackageID>1704</InstallationPackageID><SampleFilename>pipe/rel/036-C.wav</SampleFilename></Sample>
</ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01">
  <Pipe_SoundEngine01><PipeID>1</PipeID><RankID>10</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber><Pitch_Tempered_RankBasePitch64ftHarmonicNum>8</Pitch_Tempered_RankBasePitch64ftHarmonicNum></Pipe_SoundEngine01>
  <Pipe_SoundEngine01><PipeID>2</PipeID><RankID>10</RankID><NormalMIDINoteNumber>37</NormalMIDINoteNumber><Pitch_Tempered_RankBasePitch64ftHarmonicNum>8</Pitch_Tempered_RankBasePitch64ftHarmonicNum></Pipe_SoundEngine01>
</ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01_Layer">
  <Pipe_SoundEngine01_Layer><LayerID>1</LayerID><PipeID>1</PipeID></Pipe_SoundEngine01_Layer>
  <Pipe_SoundEngine01_Layer><LayerID>2</LayerID><PipeID>2</PipeID></Pipe_SoundEngine01_Layer>
</ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01_AttackSample">
  <Pipe_SoundEngine01_AttackSample><UniqueID>1</UniqueID><LayerID>1</LayerID><SampleID>100</SampleID></Pipe_SoundEngine01_AttackSample>
  <Pipe_SoundEngine01_AttackSample><UniqueID>2</UniqueID><LayerID>2</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>
</ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01_ReleaseSample">
  <Pipe_SoundEngine01_ReleaseSample><UniqueID>1</UniqueID><LayerID>1</LayerID><SampleID>102</SampleID></Pipe_SoundEngine01_ReleaseSample>
</ObjectList>
<ObjectList ObjectType="TableOfTheFuture"><TableOfTheFuture><X>1</X></TableOfTheFuture></ObjectList>
</Hauptwerk>
)";

const char* kCompact = R"(<?xml version="1.0" encoding="UTF-8"?>
<Hauptwerk FileFormat="Organ" FileFormatVersion="5.00">
<ObjectList ObjectType="_General"><o><a>1</a><b>8.00123e+5</b><c>Compact one</c></o></ObjectList>
<ObjectList ObjectType="Rank"><o><a>1e+1</a><b>Bourdon 16</b></o></ObjectList>
<ObjectList ObjectType="Sample"><o><a>1</a><b>2.514e+3</b><c>x/036-C.wav</c></o></ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01"><o><a>1</a><b>1e+1</b><f>4</f></o><o><a>2</a><b>1e+1</b><d>6.1e+1</d><f>4</f></o></ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01_Layer"><o><a>1</a><b>1</b></o></ObjectList>
<ObjectList ObjectType="Pipe_SoundEngine01_AttackSample"><o><a>1</a><b>1</b><c>1</c></o></ObjectList>
</Hauptwerk>
)";

void unitTests() {
  std::string error;
  HwDocument doc;
  check(HwDocument::readText(kFull, doc, error), "a full definition reads: " + error);
  check(doc.tables.size() == 12 && doc.rowCount("Rank") == 2 && doc.rowCount("TableOfTheFuture") == 1,
        "every table is kept, an unknown one included");
  const composite::Table* ranks = doc.table("Rank");
  check(ranks != nullptr && ranks->rows[1].find(composite::nameId("SomethingNew")) != nullptr &&
            *ranks->rows[1].find(composite::nameId("SomethingNew")) == "kept",
        "an unknown field is kept");
  check(composite::column("_General", "Identification_Name").text(doc.table("_General")->rows[0]) ==
            "Two ranks & a stop",
        "text comes unescaped");
  HwDocument again;
  check(HwDocument::readText(doc.toText(), again, error), "the written text reads: " + error);
  std::string difference;
  check(doc.sameAs(again, &difference), "a document written and read back is the same: " + difference);
  check(doc.toText().find("Two ranks &amp; a stop") != std::string::npos, "text is written escaped");

  HwDocument compact;
  check(HwDocument::readText(kCompact, compact, error), "a compact definition reads: " + error);
  const composite::Row& general = compact.table("_General")->rows[0];
  check(general.compact && composite::column("_General", "Identification_UniqueOrganID").integer(general) == 800123,
        "a compact row gives its field by letter, a whole number in scientific notation included");
  HwDocument compactAgain;
  check(HwDocument::readText(compact.toText(), compactAgain, error) && compact.sameAs(compactAgain, &difference),
        "a compact document keeps its form through a write: " + difference);
  check(compact.toText().find("<o><a>1e+1</a><b>Bourdon 16</b></o>") != std::string::npos,
        "a compact row is written as it was read");

  // Setting a field takes the name of the row's form.
  composite::Row row = compact.table("Rank")->rows[0];
  composite::column("Rank", "Name").set(row, "Soubasse 16");
  check(row.fields.size() == 2 && *row.find(composite::nameId("b")) == "Soubasse 16",
        "a field set in a compact row goes under its letter");

  // The catalogue of both.
  SourceOrgan full;
  full.doc = doc;
  full.catalogue();
  check(full.name == "Two ranks & a stop" && full.organId == 800123, "the organ's name and number");
  check(full.ranks.size() == 2 && full.stops.size() == 1 && full.divisions.size() == 1 && full.samples == 3,
        "2 ranks, 1 stop, 1 division, 3 samples");
  const composite::SourceRank* montre = full.rank(10);
  check(montre != nullptr && montre->pipes == 2 && montre->lowestNote == 36 && montre->highestNote == 37 &&
            montre->attacks == 2 && montre->releases == 1 && montre->layers == 1 && montre->footage() == "8" &&
            montre->packages.count(1704) == 1,
        "a rank's pipes, compass, samples, footage and package");
  check(full.stops[0].ranks.size() == 1 && full.stops[0].ranks[0].rankId == 10 && full.stops[0].ranks[0].firstNote == 36,
        "a stop names its rank and key range");
  check(full.packages.size() == 1 && full.packages[0].id == 1704 && full.packages[0].samples == 3 &&
            full.packages[0].name == "Caen",
        "the package with its name and sample count");
  check(full.asJson().find("\"footage\":\"8\"") != std::string::npos, "the catalogue as JSON");

  SourceOrgan small;
  small.doc = compact;
  small.catalogue();
  const composite::SourceRank* bourdon = small.rank(10);
  check(bourdon != nullptr && bourdon->pipes == 2 && bourdon->lowestNote == 60 && bourdon->highestNote == 61 &&
            bourdon->footage() == "16" && bourdon->packages.count(2514) == 1,
        "a compact rank: the default note 60, footage 16, package 2514");

  // Footages.
  composite::SourceRank k;
  k.harmonicNumber = 24;
  check(k.footage() == "2 2/3", "harmonic 24 is 2 2/3: " + k.footage());
  k.harmonicNumber = 40;
  check(k.footage() == "1 3/5", "harmonic 40 is 1 3/5: " + k.footage());
  k.harmonicNumber = 2;
  check(k.footage() == "32", "harmonic 2 is 32");

  // Packages in the paths of GrandOrgue composites.
  std::string rest;
  check(composite::packageInPath("..\\OrganInstallationPackages\\001704\\pipe\\posRear\\036-C.wav", &rest) == 1704 &&
            rest == "pipe\\posRear\\036-C.wav",
        "a path through the packages folder gives the package and the rest: " + rest);
  check(composite::packageInPath("../002221/pipe/036-C.wav", &rest) == 2221 && rest == "pipe/036-C.wav",
        "a path from inside the packages folder");
  check(composite::packageInPath("002440/a.wav") == 2440, "a path that starts at the package");
  check(composite::packageInPath("pipe\\123456\\a.wav") == 0, "six digits below a folder of the set's own are no package");
  check(composite::packageInPath("go-odf\\dummy.wav") == 0, "a file of the composite's own has no package");

  HwDocument bad;
  check(!HwDocument::readText("<Other/>", bad, error) && !error.empty(), "another document is refused, with the reason");
}

}  // namespace

// A mixture whose keys are in two sections of the file, under one drawstop.
void drawstopTests() {
  std::cout << "drawstops\n";
  const fs::path dir = fs::temp_directory_path() / "composite-drawstops";
  fs::create_directories(dir);
  std::string s = "[Organ]\nChurchName=Drawstops\nHasPedals=N\nNumberOfManuals=2\nNumberOfWindchestGroups=1\nNumberOfRanks=1\n"
                  "NumberOfSwitches=6\n[WindchestGroup001]\nName=Main\n"
                  "[Switch001]\nName=WIND\nDisplayed=Y\nDispLabelText=Wind\n[Switch002]\nName=I-1\nDisplayed=Y\nDispLabelText=Fl\xFBte 8\n"
                  "[Switch003]\nName=I-2\nDisplayed=Y\nDispLabelText=Plein Jeu II\n[Switch004]\nName=DUMMY\nDisplayed=N\n"
                  "[Switch005]\nName=I-3\nDisplayed=Y\nDispLabelText=Prestant 4\n[Switch006]\nName=I-4\nDisplayed=Y\nDispLabelText=Doublette 2\n"
                  "[Manual001]\nName=Great\nNumberOfLogicalKeys=61\nNumberOfAccessibleKeys=61\nFirstAccessibleKeyMIDINoteNumber=36\n"
                  "FirstAccessibleKeyLogicalKeyNumber=1\nNumberOfStops=6\nStop001=1\nStop002=2\nStop003=3\nStop004=4\nStop005=5\nStop006=6\n";
  const auto stop = [&](int n, int drawstop, int firstKey, int firstPipe, int keys) {
    s += "[Stop00" + std::to_string(n) + "]\nName=I-" + std::to_string(n) + "\nFunction=And\nSwitchCount=2\nSwitch001=" + std::to_string(drawstop) +
         "\nSwitch002=1\nNumberOfRanks=1\nRank001=1\nFirstAccessiblePipeLogicalKeyNumber=1\nNumberOfAccessiblePipes=61\n"
         "Rank001FirstAccessibleKeyNumber=" + std::to_string(firstKey) + "\nRank001FirstPipeNumber=" + std::to_string(firstPipe) +
         "\nRank001PipeCount=" + std::to_string(keys) + "\n";
  };
  s += "[Manual002]\nName=Swell\nNumberOfLogicalKeys=61\nNumberOfAccessibleKeys=61\nFirstAccessibleKeyMIDINoteNumber=36\n"
       "FirstAccessibleKeyLogicalKeyNumber=1\nNumberOfStops=1\nStop001=7\n";
  stop(1, 2, 1, 1, 61);
  stop(2, 3, 1, 25, 30);
  stop(3, 3, 31, 1, 31);
  stop(4, 4, 1, 1, 61);
  stop(5, 5, 1, 13, 49);
  stop(6, 6, 1, 25, 37);
  stop(7, 4, 1, 1, 61);
  s += "[Rank001]\nName=Flute 8\nFirstMidiNoteNumber=36\nWindchestGroup=1\nPercussive=N\nNumberOfLogicalPipes=61\n";
  for (int p = 1; p <= 61; ++p) s += "Pipe" + std::string(p < 10 ? "00" : "0") + std::to_string(p) + "=pipes\\" + std::to_string(p) + ".wav\n";
  const fs::path file = dir / "drawstops.organ";
  std::ofstream(file, std::ios::binary) << s;
  SourceOrgan organ;
  std::string error;
  check(SourceOrgan::open(file.string(), organ, error), "the file opens: " + error);
  const auto called = [&](const std::string& name) {
    const composite::SourceStop* found = nullptr;
    for (const auto& x : organ.stops)
      if (x.name == name) found = &x;
    return found;
  };
  check(organ.stops.size() == 6, "a drawstop is one stop: " + std::to_string(organ.stops.size()));
  check(called("Fl\xC3\xBBte 8") != nullptr, "a stop has the name on its drawstop");
  const auto* mixture = called("Plein Jeu II");
  check(mixture != nullptr && mixture->ranks.size() == 2 && mixture->ranks[0].firstNote == 36 && mixture->ranks[0].notes == 30 &&
            mixture->ranks[1].firstNote == 66 && mixture->ranks[1].notes == 31,
        "and all of its keys");
  const auto* dummy = called("I-4");
  check(dummy != nullptr && dummy->unused, "a stop no drawstop shows is not used");
  check(mixture != nullptr && !mixture->unused, "and the others are");
  composite::Composite c = composite::Composite::make("Drawstops", 1);
  const composite::SourceShelf shelf{{1, std::make_shared<SourceOrgan>(organ)}};
  c.addSource(organ);
  check(c.addOrgan(shelf, 1).size() == 4 && c.manuals() == 1, "a manual with none of them is left out: " + std::to_string(c.manuals()));
  std::error_code ec;
  fs::remove_all(dir, ec);
}

// The checks that need no organ of a player's: what test_composite.cpp runs.
void allCompositeChecks() {
  unitTests();
  drawstopTests();
  compositeTests();
  compileTests({}, {});
}
