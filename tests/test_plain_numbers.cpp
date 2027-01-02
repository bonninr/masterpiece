// A number in a file has a point. A plug-in's host can set the user's locale
// for the whole program, and on Linux JUCE does for the length of a key press:
// under one with a decimal comma the C library reads "1.5" as 1.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_archive/OrganInstaller.h"
#include "../src/mp_audio/EqText.h"
#include "../src/mp_core/GrandOrgueImport.h"
#include "../src/mp_core/OdfLoader.h"
#include "../src/mp_core/Temperament.h"
#include "../src/mp_jorgan/JOrganDisposition.h"
#ifdef MP_TEST_HAS_SCORE
#include "../src/mp_score/ScoreEngraver.h"
#endif

#include <juce_core/juce_core.h>

#include <algorithm>
#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>

namespace {

using mp::test::Category;

// The program under a locale with a decimal comma while it stands, where the
// system has one or can make one.
class CommaLocale {
public:
  CommaLocale() : before_(std::setlocale(LC_ALL, nullptr)) {
    for (const char* name : {"de_DE.UTF-8", "fr_FR.UTF-8", "es_ES.UTF-8", "German_Germany.1252"})
      if (take(name)) return;
#if JUCE_LINUX
    folder_ = juce::File::getSpecialLocation(juce::File::tempDirectory).getNonexistentChildFile("mp-locale", "", false);
    folder_.createDirectory();
    juce::ChildProcess maker;
    if (!maker.start(juce::StringArray{"localedef", "-f", "UTF-8", "-i", "de_DE",
                                       folder_.getChildFile("de_DE.UTF-8").getFullPathName()}))
      return;
    maker.waitForProcessToFinish(30000);
    ::setenv("LOCPATH", folder_.getFullPathName().toRawUTF8(), 1);
    take("de_DE.UTF-8");
#endif
  }
  ~CommaLocale() {
    std::setlocale(LC_ALL, before_.c_str());
#if JUCE_LINUX
    if (folder_ != juce::File()) {
      ::unsetenv("LOCPATH");
      folder_.deleteRecursively();
    }
#endif
  }
  bool stands() const { return stands_; }

private:
  bool take(const char* name) {
    if (std::setlocale(LC_ALL, name) == nullptr) return false;
    stands_ = std::strtod("1.5", nullptr) == 1.0;
    if (!stands_) std::setlocale(LC_ALL, before_.c_str());
    return stands_;
  }
  std::string before_;
  juce::File folder_;
  bool stands_ = false;
};

const char* const kDefinition =
    "<Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"5.00\">"
    "<ObjectList ObjectType=\"_General\"><_General><Name>N</Name></_General></ObjectList>"
    "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>1</SampleID><InstallationPackageID>1</InstallationPackageID>"
    "<SampleFilename>a.wav</SampleFilename><Pitch_SpecificationMethodCode>4</Pitch_SpecificationMethodCode>"
    "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList></Hauptwerk>";

const char* const kGrandOrgue =
    "[Organ]\nChurchName=N\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfRanks=1\n"
    "AmplitudeLevel=87.5\n[WindchestGroup001]\nName=Main\n[Rank001]\nName=Principal 8\nFirstMidiNoteNumber=36\n"
    "WindchestGroup=1\nNumberOfLogicalPipes=1\nPipe001=a.wav\nPipe001PitchTuning=-3.25\n"
    "[Manual001]\nName=Manual\nNumberOfLogicalKeys=1\nFirstAccessibleKeyLogicalKeyNumber=1\n"
    "FirstAccessibleKeyMIDINoteNumber=36\nNumberOfAccessibleKeys=1\nNumberOfStops=1\nStop001=1\n"
    "[Stop001]\nName=Principal 8\nNumberOfRanks=1\nRank001=1\nNumberOfAccessiblePipes=1\n"
    "FirstAccessiblePipeLogicalKeyNumber=1\n";

std::string scala() {
  std::string s = "N\n 12\n 100.5\n";
  for (int i = 2; i < 12; ++i) s += " " + std::to_string(100 * i) + ".0\n";
  return s + " 2/1\n";
}

// The numbers with a point in a text, in order.
std::string decimalsOf(const std::string& text) {
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  std::string out;
  for (size_t i = 0; i < text.size();) {
    size_t k = i;
    while (k < text.size() && (digit(text[k]) || (k > i && text[k] == '.'))) ++k;
    if (const auto number = text.substr(i, k - i); number.find('.') != std::string::npos) out += number + ' ';
    i = std::max(k, i + 1);
  }
  return out;
}

double samplePitch() {
  mp::OdfLoader loader;
  mp::OrganModel model;
  mp::OdfDiagnostics said;
  if (!loader.loadFromXmlString(kDefinition, "a.Organ_Hauptwerk_xml", {}, model, said)) return -1.0;
  const auto it = model.samples.find(1);
  return it == model.samples.end() ? -1.0 : it->second.pitchHz;
}

class PlainNumbersTest final : public mp::test::Test {
public:
  PlainNumbersTest() : Test("functional.files.plain-numbers", Category::Functional) {}
  void run() override {
    const auto grandOrgue = mp::convertGrandOrgueText(kGrandOrgue);
    MP_CHECK(grandOrgue.ok && grandOrgue.xml.find("-3.25") != std::string::npos,
             "the GrandOrgue organ is converted: " + grandOrgue.error);
#ifdef MP_TEST_HAS_SCORE
    const auto music = juce::File(MP_TEST_FIXTURES_DIR).getChildFile("two-bars.musicxml").loadFileAsString().toStdString();
    const auto engraved = [&music](std::string& page, std::string& times) {
      mp::ScoreEngraver engraver(MP_TEST_SCORE_DATA_DIR);
      engraver.setPage(800, 600, 40);
      if (!engraver.load(music)) return false;
      page = engraver.renderPage(1);
      times = engraver.timemapJson();
      return true;
    };
    std::string page, times;
    MP_CHECK(engraved(page, times) && !decimalsOf(page).empty(), "the score is engraved");
#endif

    const CommaLocale comma;
    if (!comma.stands()) {
      std::printf("      no locale with a decimal comma here: nothing to compare\n");
      return;
    }
    const double pitch = samplePitch();
    MP_CHECK(std::abs(pitch - 130.81) < 1.0e-9, "a sample's pitch has its decimals: " + juce::String(pitch, 4).toStdString());
    MP_CHECK(mp::convertGrandOrgueText(kGrandOrgue).xml == grandOrgue.xml, "a GrandOrgue organ is converted the same");

    mp::Temperament t;
    std::string why;
    MP_CHECK(mp::parseScala(scala(), t, why), "a Scala file is read: " + why);
    MP_CHECK(std::abs(t.centsOffset12[1] - 0.5) < 1.0e-9, "with its cents whole");

    const auto eq = mp::EqText::parse("Preamp: -2.5 dB\nFilter 1: ON PK Fc 100.5 Hz Gain 3.5 dB Q 1.41\n");
    MP_CHECK(std::abs(eq.preampDb + 2.5) < 1.0e-9, "an EQ's gain has its decimals");

    mp::JOrganElement element;
    element.props["tuning"] = "1.5";
    MP_CHECK(std::abs(element.real("tuning", 0.0) - 1.5) < 1.0e-9, "a jOrgan number has its decimals");
    MP_CHECK(mp::compareVersions("1.02", "1.1") < 0, "a package 1.02 is older than one 1.1");

#if defined(MP_TEST_HAS_SCORE) && !JUCE_WINDOWS
    std::string pageThere, timesThere;
    MP_CHECK(engraved(pageThere, timesThere), "the score is engraved there too");
    MP_CHECK(decimalsOf(timesThere) == decimalsOf(times), "with the same times");
    MP_CHECK(decimalsOf(pageThere) == decimalsOf(page), "and every note in its place");
#endif
  }
};
static PlainNumbersTest g_plainNumbers;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
