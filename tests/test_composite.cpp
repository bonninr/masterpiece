// The composite organ window: its own checks, its entry in the program, and a
// stop listened to, which must leave no trace among the player's organs.
#include "MpTest.h"

#if defined(MP_TEST_HAS_AUDIO) && defined(MP_TEST_HAS_COMPOSITE)

#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_composite/compile/Compiler.h"
#include "../src/mp_composite/compile/Shelf.h"
#include "../src/mp_composite/console/RenderedArt.h"
#include "../src/mp_composite/window/InstallComposite.h"
#include "../src/mp_ui/Ui.h"
#include "composite/CompositeChecks.h"

#include <cmath>
#include <map>

using mp::test::Category;

class CompositeChecksTest final : public mp::test::Test {
public:
  CompositeChecksTest() : Test("functional.composite.checks", Category::Functional) {}
  void run() override {
    allCompositeChecks();
    MP_CHECK(compositechecks::checks > 1000, "the checks ran: " + std::to_string(compositechecks::checks));
    for (const std::string& what : compositechecks::failed) MP_CHECK(false, what);
  }
};
static CompositeChecksTest g_compositeChecks;

class CompositePassingOrganTest final : public mp::test::Test {
public:
  CompositePassingOrganTest() : Test("functional.composite.passing-organ", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const juce::File fixtures(juce::String::fromUTF8(MP_TEST_FIXTURES_DIR));
    const juce::File own = fixtures.getChildFile("minimal.Organ_Hauptwerk_xml");
    const juce::File heard = fixtures.getChildFile("m24.expression.Organ_Hauptwerk_xml");
    mp::MasterpieceProcessor p;
    p.prepareToPlay(48000.0, 256);
    MP_CHECK(p.loadOrgan(own, 0, false).ok, "the player's organ opens");
    MP_CHECK(p.lastOrgan() == own, "and is the last one");
    p.setPassingOrgan(heard);
    MP_CHECK(p.loadOrgan(heard, 0, false).ok && p.loadedOrganFile() == heard, "the stop listened to opens");
    MP_CHECK(p.lastOrgan() == own, "the last organ is still the player's");
    p.setPassingOrgan({});
    MP_CHECK(p.loadOrgan(heard, 0, false).ok && p.lastOrgan() == heard, "opened as an organ, it is the last one");
  }
};
static CompositePassingOrganTest g_compositePassingOrgan;

class CompositeWindowTest final : public mp::test::Test {
public:
  CompositeWindowTest() : Test("functional.composite.window", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    const auto kept = std::exchange(mp::ui::compositeMaker(), nullptr);
    composite::install();
    {
      mp::MasterpieceProcessor p;
      p.prepareToPlay(48000.0, 256);
      mp::ui::MasterpieceEditor editor(p);
      const auto tool = mp::ui::compositeMaker()(editor, p);
      MP_CHECK(tool != nullptr && !tool->isShown(), "the window is made, hidden");
      tool->organLoaded();
      tool->show(false);
      MP_CHECK(!tool->isShown(), "a load and a close with nothing listened to change nothing");
    }
    mp::ui::compositeMaker() = kept;
  }
};
static CompositeWindowTest g_compositeWindow;

// Two stops from each of four organs: put together, saved, read back, written
// as an organ, opened and played. Each organ sounds an octave above the one
// before it, 8' to 1', so each stop tells whose samples it plays.
class CompositeFourOrgansTest final : public mp::test::Test {
public:
  CompositeFourOrgansTest() : Test("functional.composite.four-organs", Category::Functional) {}

  static constexpr int kOrgans = 4, kFirst = 48, kNotes = 4;
  static int octave(int n) { return 1 << (n - 1); }
  static double hz(int note) { return 440.0 * std::pow(2.0, (note - 69) / 12.0); }

  static juce::File writeOrgan(const juce::File& root, int n) {
    const juce::File defs = root.getChildFile("OrganDefinitions");
    const juce::String package = "00180" + juce::String(n);
    const juce::File pkg = root.getChildFile("OrganInstallationPackages").getChildFile(package);
    defs.createDirectory();
    pkg.createDirectory();
    juce::String stops, stopRanks, ranks, pipes, layers, attacks, samples;
    int id = 0;
    for (int s = 1; s <= 2; ++s) {
      const juce::String name = s == 1 ? "Principal 8" : "Flute 8";
      stops << "<Stop><StopID>" << s << "</StopID><Name>" << name << "</Name><DivisionID>2</DivisionID></Stop>";
      stopRanks << "<StopRank><StopID>" << s << "</StopID><RankID>" << s << "</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>" << kFirst
                << "</MIDINoteNumOfFirstMappedDivisionInputNode><NumberOfMappedDivisionInputNodes>" << kNotes
                << "</NumberOfMappedDivisionInputNodes></StopRank>";
      ranks << "<Rank><RankID>" << s << "</RankID><Name>" << name << "</Name></Rank>";
      for (int k = 0; k < kNotes; ++k) {
        ++id;
        const juce::String file = juce::String(s) + "-" + juce::String(kFirst + k) + ".wav";
        writeTone(pkg.getChildFile(file), kFirst + k + 12 * (n - 1));
        pipes << "<Pipe_SoundEngine01><PipeID>" << id << "</PipeID><RankID>" << s << "</RankID><NormalMIDINoteNumber>" << kFirst + k
              << "</NormalMIDINoteNumber><Pitch_Tempered_RankBasePitch64ftHarmonicNum>" << 8 * octave(n)
              << "</Pitch_Tempered_RankBasePitch64ftHarmonicNum></Pipe_SoundEngine01>";
        layers << "<Pipe_SoundEngine01_Layer><LayerID>" << id << "</LayerID><PipeID>" << id << "</PipeID></Pipe_SoundEngine01_Layer>";
        attacks << "<Pipe_SoundEngine01_AttackSample><UniqueID>" << id << "</UniqueID><LayerID>" << id << "</LayerID><SampleID>" << id
                << "</SampleID></Pipe_SoundEngine01_AttackSample>";
        samples << "<Sample><SampleID>" << id << "</SampleID><InstallationPackageID>180" << n << "</InstallationPackageID><SampleFilename>" << file
                << "</SampleFilename></Sample>";
      }
    }
    const auto table = [](const char* type, const juce::String& rows) {
      return "<ObjectList ObjectType=\"" + juce::String(type) + "\">" + rows + "</ObjectList>";
    };
    const juce::File odf = defs.getChildFile("Organ " + juce::String(n) + ".Organ_Hauptwerk_xml");
    odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"4.00\">" +
                        table("_General", "<_General><Identification_Name>Organ " + juce::String(n) + "</Identification_Name><Identification_UniqueOrganID>180" +
                                              juce::String(n) + "</Identification_UniqueOrganID></_General>") +
                        table("RequiredInstallationPackage", "<RequiredInstallationPackage><InstallationPackageID>180" + juce::String(n) +
                                                                 "</InstallationPackageID><Name>Organ</Name></RequiredInstallationPackage>") +
                        table("Division", "<Division><DivisionID>2</DivisionID><Name>Great</Name></Division>") +
                        table("Keyboard", "<Keyboard><KeyboardID>2</KeyboardID><Name>Great</Name><Hint_PrimaryAssociatedDivisionID>2</Hint_PrimaryAssociatedDivisionID>"
                                          "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode><KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
                                          "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>") +
                        table("Stop", stops) + table("StopRank", stopRanks) + table("Rank", ranks) + table("Pipe_SoundEngine01", pipes) +
                        table("Pipe_SoundEngine01_Layer", layers) + table("Pipe_SoundEngine01_AttackSample", attacks) + table("Sample", samples) +
                        "</Hauptwerk>",
                        false, false, "\n");
    return odf;
  }

  static void writeTone(const juce::File& f, int note) {
    constexpr int kFrames = 48000;
    juce::StringPairArray meta;
    meta.set("MidiUnityNote", juce::String(note));
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "16000");
    meta.set("Loop0End", "47900");
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(wav.createWriterFor(os.release(), 48000.0, 1, 24, meta, 0));
    juce::AudioBuffer<float> tone(1, kFrames);
    for (int i = 0; i < kFrames; ++i) tone.setSample(0, i, 0.3f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * hz(note) * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, kFrames);
  }

  static std::vector<float> sound(mp::MasterpieceProcessor& p, int blocks) {
    std::vector<float> out;
    juce::AudioBuffer<float> buffer(p.getTotalNumOutputChannels(), 256);
    for (int b = 0; b < blocks; ++b) {
      buffer.clear();
      juce::MidiBuffer midi;
      p.processBlock(buffer, midi);
      out.insert(out.end(), buffer.getReadPointer(0), buffer.getReadPointer(0) + 256);
    }
    return out;
  }

  static double level(const std::vector<float>& x, double at) {
    double re = 0.0, im = 0.0;
    for (size_t i = 0; i < x.size(); ++i) {
      const double w = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * static_cast<double>(i) / static_cast<double>(x.size()));
      const double a = juce::MathConstants<double>::twoPi * at * static_cast<double>(i) / 48000.0;
      re += w * x[i] * std::cos(a);
      im += w * x[i] * std::sin(a);
    }
    return std::sqrt(re * re + im * im) * 4.0 / static_cast<double>(x.size());
  }

  void run() override {
    using namespace composite;
    juce::MessageManager::getInstance();
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_composite_four");
    dir.deleteRecursively();
    const auto plain = [](const juce::File& f) { return f.getFullPathName().toStdString(); };
    std::string error;
    const juce::File home = dir.getChildFile("Four organs");
    const juce::File saved = home.getChildFile("Four organs.mpcomposite");
    std::map<int, int> organOf;  // a stop of the composite -> the organ it came from
    {
      SourceShelf shelf;
      Composite c = Composite::make("Four organs", 2);
      for (int n = 1; n <= kOrgans; ++n) {
        auto organ = std::make_shared<SourceOrgan>();
        const bool open = SourceOrgan::open(plain(writeOrgan(dir.getChildFile("organ" + juce::String(n)), n)), *organ, error);
        MP_CHECK(open && organ->stops.size() == 2, "organ " + std::to_string(n) + " opens with two stops: " + error);
        if (!open) return;
        const int source = c.addSource(*organ);
        shelf[source] = organ;
        for (const SourceStop& s : organ->stops) {
          const int made = c.addStop(shelf, source, s.id, 2, error);
          MP_CHECK(made != 0, "its " + s.name + " joins: " + error);
          organOf[made] = n;
        }
      }
      home.createDirectory();
      MP_CHECK(c.save(plain(saved), error), "the composite is saved: " + error);
    }

    Composite c;
    MP_CHECK(Composite::load(plain(saved), c, error) && c.stops.size() == 8 && c.sources.size() == kOrgans, "and read back, eight stops: " + error);
    SourceShelf shelf;
    std::vector<std::string> errors;
    MP_CHECK(openShelf(c, plain(dir.getChildFile("cache")), shelf, errors) && errors.empty(), "its four organs are found again");
    CompileOptions options;
    options.folder = plain(home);
    options.cache = plain(dir.getChildFile("cache"));
    HwDocument written;
    CompileReport report;
    RenderedArt art;
    const bool made = compile(c, shelf, art, options, written, report);
    MP_CHECK(made && report.stops == 8 && report.leftOut == 0, "the organ is written: " + (report.errors.empty() ? std::string("no error") : report.errors.front()));
    if (!made) return;

    mp::MasterpieceProcessor p;
    p.setCacheDirectory(dir.getChildFile("cache"));
    p.prepareToPlay(48000.0, 256);
    const auto loaded = p.loadOrgan(juce::File(juce::String::fromUTF8(report.definition.c_str())), 0, false);
    MP_CHECK(loaded.ok, "Masterpiece opens it: " + loaded.error);
    if (!loaded.ok) return;
    std::map<int, mp::Id> rankOf;
    for (const auto& part : report.parts) rankOf[part.stop] = part.rank;
    constexpr int kKey = kFirst + 1;
    std::vector<mp::Id> all;
    for (const auto& [stop, organ] : organOf) {
      mp::Id id = 0;
      for (const auto& [candidate, s] : p.organModel().stops)
        for (const auto& e : s.ranks)
          if (e.rankId == rankOf[stop]) id = candidate;
      MP_CHECK(id != 0, "stop " + std::to_string(stop) + " is on the console");
      all.push_back(id);
      p.setStopEngaged(id, true);
      sound(p, 4);
      p.pressKeyDirect(2, kKey, true);
      sound(p, 40);
      const auto x = sound(p, 32);
      int loudest = 0;
      double best = 0.0;
      for (int n = 1; n <= kOrgans; ++n)
        if (const double l = level(x, hz(kKey) * octave(n)); l > best) best = l, loudest = n;
      MP_CHECK(best > 0.005, "stop " + std::to_string(stop) + " sounds: " + std::to_string(best));
      MP_CHECK(loudest == organ, "with the samples of organ " + std::to_string(organ) + ", heard " + std::to_string(loudest));
      p.pressKeyDirect(2, kKey, false);
      p.setStopEngaged(id, false);
      sound(p, 200);
    }
    // The eight together: every organ in one chord.
    for (const mp::Id id : all) p.setStopEngaged(id, true);
    sound(p, 4);
    p.pressKeyDirect(2, kKey, true);
    sound(p, 40);
    const auto x = sound(p, 32);
    for (int n = 1; n <= kOrgans; ++n) MP_CHECK(level(x, hz(kKey) * octave(n)) > 0.005, "organ " + std::to_string(n) + " sounds in the full registration");
    p.pressKeyDirect(2, kKey, false);
    p.releaseResources();
    dir.deleteRecursively();
  }
};
static CompositeFourOrgansTest g_compositeFourOrgans;

#endif
