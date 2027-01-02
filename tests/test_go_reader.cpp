// How the lines of a GrandOrgue definition are read: names without regard to
// case, a later line before an earlier one, comments and odd lines passed over.
// And the two ways the converted definition is handed on, printed or as the
// document it was built in, which the loader reads at every load.
#include "MpTest.h"

#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/OrganModel.h"

#include <pugixml.hpp>

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

const char* const kOrgan =
    "[Organ]\n"
    "ChurchName=Dorfkirche\n"
    "HasPedals=N\n"
    "NumberOfManuals=1\n"
    "NumberOfWindchestGroups=1\n"
    "NumberOfRanks=1\n"
    "AmplitudeLevel=87.5\n"
    "[WindchestGroup001]\n"
    "Name=Main\n"
    "[Rank001]\n"
    "Name=Principal 8\n"
    "FirstMidiNoteNumber=36\n"
    "WindchestGroup=1\n"
    "NumberOfLogicalPipes=3\n"
    "Pipe001=Principal/036-C.wav\n"
    "Pipe001PitchTuning=-3.25\n"
    "Pipe002=Principal/037-C#.wav\n"
    "Pipe003=Principal/038-D.wav\n"
    "[Manual001]\n"
    "Name=Great\n"
    "NumberOfLogicalKeys=3\n"
    "NumberOfAccessibleKeys=3\n"
    "FirstAccessibleKeyMIDINoteNumber=36\n"
    "NumberOfStops=1\n"
    "Stop001=1\n"
    "[Stop001]\n"
    "Name=Principal 8\n"
    "NumberOfRanks=1\n"
    "Rank001=1\n"
    "NumberOfAccessiblePipes=3\n"
    "FirstAccessiblePipeLogicalKeyNumber=1\n";

std::string replaced(std::string text, const std::string& from, const std::string& to) {
  for (size_t at = 0; (at = text.find(from, at)) != std::string::npos; at += to.size()) text.replace(at, from.size(), to);
  return text;
}

class GrandOrgueLinesTest final : public mp::test::Test {
public:
  GrandOrgueLinesTest() : Test("functional.grandorgue.definition-lines", Category::Functional) {}
  void run() override {
    // The organ's id is a number over the file's bytes: left out to compare.
    const auto organOf = [](const std::string& text, bool headerOnly = false) {
      const auto rep = mp::convertGrandOrgueText(text, "", headerOnly);
      const std::string open = "<Identification_UniqueOrganID>";
      const size_t a = rep.xml.find(open);
      const size_t b = rep.xml.find("</Identification_UniqueOrganID>");
      if (!rep.ok || a == std::string::npos || b == std::string::npos) return "refused: " + rep.error;
      return rep.xml.substr(0, a) + rep.xml.substr(b);
    };
    const std::string plain = organOf(kOrgan);
    MP_CHECK(plain.find("Principal/037-C#.wav") != std::string::npos && plain.find("Dorfkirche") != std::string::npos,
             "the organ is converted: " + plain.substr(0, 200));

    std::string shouted = kOrgan;
    for (const char* name : {"[Organ]", "ChurchName", "[Rank001]", "Pipe002", "Pipe001PitchTuning", "[Manual001]", "NumberOfStops"}) {
      std::string upper = name;
      for (char& c : upper)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
      shouted = replaced(shouted, name, upper);
    }
    MP_CHECK(shouted.find("PIPE001PITCHTUNING=") != std::string::npos && organOf(shouted) == plain,
             "the same organ with its names in capitals");
    MP_CHECK(organOf(replaced(kOrgan, "\n", "\r\n")) == plain, "and with a carriage return at each line");
    MP_CHECK(organOf(std::string(kOrgan, std::string(kOrgan).size() - 1)) == plain, "and without the last line's end");
    MP_CHECK(organOf("\xef\xbb\xbf" + std::string(kOrgan)) == plain, "and after a byte order mark");
    MP_CHECK(organOf(replaced(replaced(kOrgan, "=", " \t= "), "\n", "  \n\n ")) == plain, "and with blanks around names and values");
    MP_CHECK(organOf(replaced(kOrgan, "Name=Main\n", "; Name=Out\n# Name=Out\nno value here\nName=Main\n")) == plain,
             "and with comments and a line that gives no value");
    MP_CHECK(organOf(replaced(kOrgan, "[Rank001]", "[ Rank001 ] the first")) == plain, "and with text after a section's name");
    MP_CHECK(organOf(replaced(kOrgan, "[Rank001]", "[Rank001")) == plain, "and with a section's bracket left open");

    // A later line wins, also from a second part of the section.
    MP_CHECK(organOf(replaced(kOrgan, "ChurchName=", "ChurchName=Out\nchurchname=Out\nChurchName=")) == plain,
             "of two lines with one name the later is taken");
    const std::string twice = replaced(kOrgan, "Dorfkirche", "Out") + "[Organ]\nChurchName=Dorfkirche\n";
    MP_CHECK(organOf(twice) == plain, "a section in two parts is one section");

    // The name alone reads no other section, and finds both parts of its own.
    const std::string head = organOf(kOrgan, true);
    MP_CHECK(head.find("Dorfkirche") != std::string::npos && head.find("Principal") == std::string::npos,
             "who the organ is, alone: " + head);
    MP_CHECK(organOf(twice, true) == head && organOf(shouted, true) == head, "the same from a section in two parts or in capitals");

    MP_CHECK(!mp::convertGrandOrgueText("[Organ]\n[Stop001]\nName=x\n").ok, "a section without a line is no section");
    MP_CHECK(!mp::convertGrandOrgueText("[Organ]\n[Stop001]\nName=x\n", "", true).ok, "nor when only the name is read");
    MP_CHECK(!mp::convertGrandOrgueText("").ok, "an empty file is no organ");

    // 999 is the format's most: a damaged count must not loop for hours.
    MP_CHECK(organOf(replaced(kOrgan, "NumberOfLogicalPipes=3", "NumberOfLogicalPipes=2000000000")) ==
                 organOf(replaced(kOrgan, "NumberOfLogicalPipes=3", "NumberOfLogicalPipes=999")),
             "a count of two billion is taken as 999");
  }
};
static GrandOrgueLinesTest g_grandOrgueLines;

// What moves a pipe's pitch at the organ's own tuning: PitchTuning, which adds
// up over the organ, the windchest, the rank and the pipe. PitchCorrection
// serves GrandOrgue's other temperaments alone. It names what the recording
// holds already, a celeste's beat or a whole organ's high pitch (#1893).
class GrandOrguePitchTest final : public mp::test::Test {
public:
  GrandOrguePitchTest() : Test("functional.grandorgue.pitch-correction", Category::Functional) {}
  void run() override {
    const auto centsOf = [](const std::string& text) {
      std::vector<double> cents;
      pugi::xml_document document;
      if (!mp::convertGrandOrgueText(text, "", false, &document).ok) return cents;
      for (const auto& list : document.child("Hauptwerk").children())
        for (const auto& pipe : list.children("Pipe_SoundEngine01"))
          cents.push_back(pipe.child("Pitch_Tempered_BaseTuningDeviation").text().as_double());
      return cents;
    };
    // The same four places take one name or the other.
    const auto at = [](const std::string& name, const char* organ, const char* chest, const char* rank, const char* pipe) {
      std::string text = replaced(kOrgan, "ChurchName=Dorfkirche\n", "ChurchName=Dorfkirche\n" + name + "=" + organ + "\n");
      text = replaced(text, "Name=Main\n", "Name=Main\n" + name + "=" + chest + "\n");
      text = replaced(text, "FirstMidiNoteNumber=36\n", "FirstMidiNoteNumber=36\n" + name + "=" + rank + "\n");
      return replaced(text, "Pipe002=", "Pipe002" + name + "=" + pipe + "\nPipe002=");
    };
    const std::vector<double> plain{-3.25, 0.0, 0.0};
    MP_CHECK(centsOf(kOrgan) == plain, "a pipe's own tuning is its pitch");
    MP_CHECK(centsOf(at("PitchCorrection", "102", "-7", "14", "15.5")) == plain, "a correction moves no pipe at the organ's own tuning");
    const std::vector<double> tuned{1.0 + 2.0 + 4.0 - 3.25, 1.0 + 2.0 + 4.0 + 8.5, 1.0 + 2.0 + 4.0};
    MP_CHECK(centsOf(at("PitchTuning", "1", "2", "4", "8.5")) == tuned, "a tuning counts at all four levels");
  }
};
static GrandOrguePitchTest g_grandOrguePitch;

class GrandOrgueDocumentTest final : public mp::test::Test {
public:
  GrandOrgueDocumentTest() : Test("functional.grandorgue.definition-document", Category::Functional) {}
  void run() override {
    for (const bool headerOnly : {false, true}) {
      const auto printed = mp::convertGrandOrgueText(kOrgan, "", headerOnly);
      pugi::xml_document document;
      const auto built = mp::convertGrandOrgueText(kOrgan, "", headerOnly, &document);
      std::ostringstream text;
      document.save(text, "  ", pugi::format_indent, pugi::encoding_utf8);
      MP_CHECK(printed.ok && built.ok && built.xml.empty(), "converted either way, and printed only when asked");
      MP_CHECK(text.str() == printed.xml && !printed.xml.empty(), "the document is what the text says");
      MP_CHECK(built.notes == printed.notes, "with the same notes");
    }
    pugi::xml_document kept;
    kept.append_child("Hauptwerk").append_child("Kept");
    MP_CHECK(!mp::convertGrandOrgueText("no organ", "", false, &kept).ok && !kept.child("Hauptwerk").child("Kept").empty(),
             "a file that is no organ leaves the document alone");

    // The loader takes the document: the organ it makes of it is the text's.
    namespace fs = std::filesystem;
    const fs::path dir = fs::temp_directory_path() / "mp-go-document";
    fs::create_directories(dir);
    const std::string path = (dir / "Document.organ").string();
    std::ofstream(path, std::ios::binary) << kOrgan;
    mp::OdfLoader loader;
    mp::OdfLoader::Options options;
    mp::OrganModel fromFile, fromText;
    mp::OdfDiagnostics fileDiag, textDiag;
    MP_CHECK(loader.load(path, options, fromFile, fileDiag), "the file loads");
    MP_CHECK(loader.loadFromXmlString(mp::convertGrandOrgueText(kOrgan).xml, "Document.organ", options, fromText, textDiag),
             "its text loads");
    const auto facts = [](const mp::OrganModel& m) {
      std::ostringstream o;
      o << m.organName << ' ' << m.uniqueOrganId << ' ' << m.stops.size() << ' ' << m.switches.size() << ' ' << m.samples.size()
        << ' ' << m.keyActions.size() << ' ' << m.divisions.size();
      for (const auto& [id, rank] : m.ranks)
        for (const auto& pipe : rank.pipes)
          for (const auto& layer : pipe.layers)
            for (const auto& attack : layer.attacks)
              o << "; " << id << ' ' << pipe.midiNote << ' ' << m.samples.at(attack.sample.sampleId).fileName;
      return o.str();
    };
    MP_CHECK(facts(fromFile) == facts(fromText) && fromFile.samples.size() == 3,
             "the same organ: " + facts(fromFile) + " and " + facts(fromText));
    std::error_code ec;
    fs::remove_all(dir, ec);
  }
};
static GrandOrgueDocumentTest g_grandOrgueDocument;

}  // namespace
