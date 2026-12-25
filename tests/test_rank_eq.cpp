// EQ per rank and per division (RankEq.h): the groups on their own, then on a
// two-manual organ with a rank in each division. With no EQ set, or an EQ set
// and taken away again, the organ sounds to the last bit as one never given
// one; a rank's EQ reaches that rank and no other, a division's its ranks;
// and both are saved with the voicing.
#ifdef MP_TEST_HAS_AUDIO

#include "MpTest.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_audio/RankEq.h"
#if MP_ENABLE_API
#include "../src/mp_api/ControlModel.h"
#endif

#include <cmath>
#include <cstdint>
#include <string>
#include <vector>

namespace {

using mp::test::Category;

class RankEqGroupsTest final : public mp::test::Test {
public:
  RankEqGroupsTest() : Test("functional.rank-eq.groups", Category::Functional) {}
  void run() override {
    using mp::RankEq;
    using mp::ShelfEq;
    RankEq eq;
    // Three ranks: 0 in division 0, 1 in division 1, 2 in none; three enclosure buses.
    eq.configure({0, 1, -1}, 2, 3, 48000.0);
    MP_CHECK(!eq.wanted() && eq.groupBuses() == 0 && eq.busCount() == 3, "nothing set: no group");
    MP_CHECK(eq.busFor(0, 1) == 1, "a rank with no EQ plays into its enclosure bus");

    eq.setParams({ShelfEq::tone(6.0f, 0.0f)}, {});
    MP_CHECK(eq.wanted(), "a rank with an EQ");
    const int b = eq.busFor(0, 1);
    MP_CHECK(b == 3 && eq.parentOf(0) == 1 && eq.groupBuses() == 1, "its group's bus, after the enclosure buses");
    MP_CHECK(eq.busFor(0, 1) == b, "the same group for its next pipe");
    MP_CHECK(eq.busFor(0, 2) == 4 && eq.parentOf(1) == 2, "a group of its own behind another enclosure");
    MP_CHECK(eq.busFor(1, 0) == 0 && eq.busFor(2, 0) == 0, "ranks with no EQ play as before");

    eq.setParams({ShelfEq::tone(6.0f, 0.0f)}, {ShelfEq{}, ShelfEq::tone(0.0f, 3.0f)});
    MP_CHECK(eq.busFor(1, 0) == 5, "a division's EQ makes a group for its ranks");
    MP_CHECK(eq.busFor(2, 0) == 0, "a rank in no division is left alone");

    // Taken away: the groups go once their pipes have stopped.
    eq.setParams({}, {ShelfEq{}, ShelfEq::tone(0.0f, 3.0f)});
    eq.beginBlock([](int) { return 1; });
    MP_CHECK(eq.groupBuses() == 3, "kept while a pipe still sounds through it");
    eq.beginBlock([](int) { return 0; });
    MP_CHECK(eq.groupBuses() == 3, "the division's group is still wanted, so the count stays");
    MP_CHECK(eq.busFor(0, 1) == 1, "and rank 0 plays as before");
    eq.setParams({}, {});
    eq.beginBlock([](int) { return 0; });
    MP_CHECK(eq.groupBuses() == 0 && !eq.wanted(), "every EQ gone: no group at all");

    // The filters: a flat group leaves a signal alone; a bass shelf lifts a
    // low tone and leaves a high one nearly as it was.
    const auto level = [&](ShelfEq e, double hz) {
      RankEq f;
      f.configure({-1}, 0, 1, 48000.0);
      f.setParams({e}, {});
      const int bus = f.busFor(0, 0);
      std::vector<float> x(48000);
      for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * hz * i / 48000.0));
      float* planes[1] = {x.data()};
      if (bus > 0) f.process(bus - 1, 0, planes, 1, static_cast<int>(x.size()));
      double s = 0.0;
      for (size_t i = 24000; i < x.size(); ++i) s += x[i] * x[i];
      return std::sqrt(s / 24000.0);
    };
    const double flatLow = level({}, 60.0);
    MP_CHECK(level(ShelfEq::tone(12.0f, 0.0f), 60.0) > flatLow * 3.0, "+12 dB of bass lifts 60 Hz");
    MP_CHECK(std::fabs(level(ShelfEq::tone(12.0f, 0.0f), 8000.0) - level({}, 8000.0)) < level({}, 8000.0) * 0.05,
             "and leaves 8 kHz alone");
    MP_CHECK(level(ShelfEq::tone(0.0f, 12.0f), 8000.0) > level({}, 8000.0) * 3.0, "+12 dB of brightness lifts 8 kHz");

    // Each output pair keeps its own filter memory, up to the 24th (#1007):
    // the same tone through pairs 23 and 24, one after the other, comes out
    // the same from each.
    {
      RankEq f;
      f.configure({-1}, 0, 1, 48000.0);
      f.setPairs(24);
      f.setParams({ShelfEq::tone(12.0f, 0.0f)}, {});
      const int bus = f.busFor(0, 0);
      MP_CHECK(bus > 0, "the shelf makes a group");
      std::vector<float> a(4800);
      for (size_t i = 0; i < a.size(); ++i) a[i] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * 60.0 * i / 48000.0));
      std::vector<float> b = a;
      float* pa[1] = {a.data()};
      float* pb[1] = {b.data()};
      f.process(bus - 1, 22, pa, 1, static_cast<int>(a.size()));
      f.process(bus - 1, 23, pb, 1, static_cast<int>(b.size()));
      MP_CHECK(a == b, "pair 24 starts from its own filter memory");
    }
  }
};
static RankEqGroupsTest g_groups;

// Two manuals, a rank on each: A in division G on manual I (channel 1),
// B in division S on manual II (channel 2), sounding a 130.81 Hz tone.
juce::File writeOrgan(const juce::File& root) {
  root.deleteRecursively();
  const auto defs = root.getChildFile("OrganDefinitions");
  const auto pkg = root.getChildFile("OrganInstallationPackages").getChildFile("000001");
  defs.createDirectory();
  pkg.createDirectory();
  {
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(pkg.getChildFile("tone.wav").createOutputStream());
    juce::StringPairArray meta;
    meta.set("NumSampleLoops", "1");
    meta.set("Loop0Start", "1000");
    meta.set("Loop0End", "47000");
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
    juce::AudioBuffer<float> tone(1, 48000);
    for (int i = 0; i < 48000; ++i)
      tone.setSample(0, i, static_cast<float>(0.3 * std::sin(2.0 * 3.14159265 * 130.81 * i / 48000.0)));
    w->writeFromAudioSampleBuffer(tone, 0, 48000);
  }
  const auto odf = defs.getChildFile("rankeq.Organ_Hauptwerk_xml");
  odf.replaceWithText(
      "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
      "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>Rank EQ</Identification_Name>"
      "<Identification_UniqueOrganID>35</Identification_UniqueOrganID></_General></ObjectList>"
      "<ObjectList ObjectType=\"RequiredInstallationPackage\"><RequiredInstallationPackage>"
      "<InstallationPackageID>1</InstallationPackageID><Name>P</Name></RequiredInstallationPackage></ObjectList>"
      "<ObjectList ObjectType=\"Sample\"><Sample><SampleID>101</SampleID><InstallationPackageID>1</InstallationPackageID>"
      "<SampleFilename>tone.wav</SampleFilename><Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
      "<Pitch_ExactSamplePitch>130.81</Pitch_ExactSamplePitch></Sample></ObjectList>"
      "<ObjectList ObjectType=\"Rank\"><Rank><RankID>201</RankID><Name>A</Name></Rank><Rank><RankID>202</RankID><Name>B</Name></Rank></ObjectList>"
      "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
      "<Pipe_SoundEngine01><PipeID>301</PipeID><RankID>201</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "<Pipe_SoundEngine01><PipeID>302</PipeID><RankID>202</RankID><NormalMIDINoteNumber>36</NormalMIDINoteNumber></Pipe_SoundEngine01>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
      "<Pipe_SoundEngine01_Layer><LayerID>401</LayerID><PipeID>301</PipeID></Pipe_SoundEngine01_Layer>"
      "<Pipe_SoundEngine01_Layer><LayerID>402</LayerID><PipeID>302</PipeID></Pipe_SoundEngine01_Layer>"
      "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>501</UniqueID><LayerID>401</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "<Pipe_SoundEngine01_AttackSample><UniqueID>502</UniqueID><LayerID>402</LayerID><SampleID>101</SampleID></Pipe_SoundEngine01_AttackSample>"
      "</ObjectList><ObjectList ObjectType=\"Keyboard\">"
      "<Keyboard><KeyboardID>701</KeyboardID><Name>I</Name><DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "<Keyboard><KeyboardID>702</KeyboardID><Name>II</Name><DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
      "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys><KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey></Keyboard>"
      "</ObjectList><ObjectList ObjectType=\"Division\"><Division><DivisionID>801</DivisionID><Name>G</Name></Division>"
      "<Division><DivisionID>802</DivisionID><Name>S</Name></Division></ObjectList>"
      "<ObjectList ObjectType=\"KeyAction\">"
      "<KeyAction><SourceKeyboardID>701</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>801</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "<KeyAction><SourceKeyboardID>702</SourceKeyboardID><DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision><DestDivisionID>802</DestDivisionID>"
      "<ActionTypeCode>1</ActionTypeCode><ActionEffectCode>1</ActionEffectCode><MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey><NumberOfKeys>61</NumberOfKeys></KeyAction>"
      "</ObjectList><ObjectList ObjectType=\"Stop\">"
      "<Stop><StopID>901</StopID><Name>A</Name><DivisionID>801</DivisionID><ControllingSwitchID>1101</ControllingSwitchID></Stop>"
      "<Stop><StopID>902</StopID><Name>B</Name><DivisionID>802</DivisionID><ControllingSwitchID>1102</ControllingSwitchID></Stop>"
      "</ObjectList><ObjectList ObjectType=\"StopRank\">"
      "<StopRank><StopID>901</StopID><RankID>201</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
      "<StopRank><StopID>902</StopID><RankID>202</RankID><MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
      "<NumberOfMappedDivisionInputNodes>1</NumberOfMappedDivisionInputNodes></StopRank>"
      "</ObjectList><ObjectList ObjectType=\"Switch\">"
      "<Switch><SwitchID>1101</SwitchID><Name>A</Name><Latching>Y</Latching></Switch>"
      "<Switch><SwitchID>1102</SwitchID><Name>B</Name><Latching>Y</Latching></Switch>"
      "</ObjectList></Hauptwerk>");
  return odf;
}

struct Rig {
  mp::MasterpieceProcessor proc;
  juce::AudioBuffer<float> buf{2, 256};
  std::vector<float> heard;  // every block's samples, left then right
  bool loaded = false;
  explicit Rig(const juce::File& odf) {
    proc.prepareToPlay(48000.0, 256);
    loaded = proc.loadOrgan(odf, 0, false).ok;
    proc.setStopEngaged(901, true);
    proc.setStopEngaged(902, true);
  }
  float block(juce::MidiBuffer m = {}) {
    buf.clear();
    proc.processBlock(buf, m);
    for (int ch = 0; ch < 2; ++ch)
      for (int s = 0; s < 256; ++s) heard.push_back(buf.getSample(ch, s));
    return buf.getRMSLevel(0, 0, 256);
  }
  // A key on a channel held for `held` blocks, then let go, and `after`
  // more blocks. The loudest block's level.
  float play(int channel, int held = 30, int after = 0) {
    juce::MidiBuffer on, off;
    on.addEvent(juce::MidiMessage::noteOn(channel, 36, 0.8f), 0);
    off.addEvent(juce::MidiMessage::noteOff(channel, 36), 0);
    float loudest = block(on);
    for (int i = 1; i < held; ++i) loudest = std::max(loudest, block());
    block(off);
    for (int i = 0; i < after; ++i) block();
    return loudest;
  }
  // The level of the last `blocks` blocks, as the root mean square over
  // their left channel. One block is too short a window for a low tone: its
  // own phase decides how loud that block reads.
  float levelOver(int blocks) {
    const size_t perBlock = 512;  // two channels of 256 samples each
    const size_t have = heard.size() / perBlock;
    const size_t from = have > static_cast<size_t>(blocks) ? have - static_cast<size_t>(blocks) : 0;
    double sum = 0.0;
    size_t n = 0;
    for (size_t b = from; b < have; ++b)
      for (size_t i = b * perBlock; i < b * perBlock + 256; ++i) {
        sum += static_cast<double>(heard[i]) * heard[i];
        ++n;
      }
    return static_cast<float>(std::sqrt(sum / static_cast<double>(n > 0 ? n : 1)));
  }
  void setRankEq(mp::Id rank, float bass, float bright) {
    mp::PipeVoicing pv = proc.voicing().live().rank(rank);
    pv.bassDb = bass;
    pv.brightnessDb = bright;
    proc.voicing().live().setRank(rank, pv);
    proc.applyVoicingEq();
  }
  void setDivisionEq(mp::Id division, float bass, float bright) {
    mp::PipeVoicing pv;
    pv.bassDb = bass;
    pv.brightnessDb = bright;
    proc.voicing().live().setDivision(division, pv);
    proc.applyVoicingEq();
  }
};

class RankEqOrganTest final : public mp::test::Test {
public:
  RankEqOrganTest() : Test("functional.rank-eq.organ", Category::Functional) {}
  void run() override {
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-rank-eq");
    const juce::File odf = writeOrgan(root);

    // Bit-identical: the same performance on an organ never given an EQ,
    // and on one whose rank A was given one, played with it, then had it
    // taken away again.
    {
      Rig plain(odf), touched(odf);
      MP_CHECK(plain.loaded && touched.loaded, "the organ loads");
      touched.setRankEq(201, 12.0f, 6.0f);
      plain.play(1, 30, 400);
      touched.play(1, 30, 400);
      MP_CHECK(touched.proc.voiceStats().activeVoices == 0, "the note has ended");
      touched.setRankEq(201, 0.0f, 0.0f);
      plain.heard.clear();
      touched.heard.clear();
      for (int ch : {1, 2, 1}) {
        plain.play(ch, 20, 20);
        touched.play(ch, 20, 20);
      }
      MP_CHECK(plain.heard.size() == touched.heard.size() && plain.heard == touched.heard,
               "the EQ taken away: bit-identical to an organ never given one");
    }

    // A rank's EQ reaches that rank only.
    {
      Rig plain(odf), eq(odf);
      eq.setRankEq(201, 12.0f, 0.0f);
      const float plainB = plain.play(2, 30, 400);
      const float eqB = eq.play(2, 30, 400);
      MP_CHECK(plain.heard == eq.heard, "rank B, with no EQ of its own, sounds exactly as before");
      MP_CHECK(eqB == plainB, "the same level");
      const float plainA = plain.play(1);
      const float eqA = eq.play(1);
      MP_CHECK(eqA > plainA * 2.0f, "rank A's 130 Hz lifted by its bass: " + std::to_string(eqA) + " against " +
                                        std::to_string(plainA));
    }

    // A division's EQ reaches its ranks.
    {
      Rig plain(odf), eq(odf);
      eq.setDivisionEq(802, 12.0f, 0.0f);
      const float plainA = plain.play(1, 30, 400);
      const float eqA = eq.play(1, 30, 400);
      MP_CHECK(eqA == plainA && plain.heard == eq.heard, "division G's rank A untouched by division S's EQ");
      const float plainB = plain.play(2);
      const float eqB = eq.play(2);
      MP_CHECK(eqB > plainB * 2.0f, "division S's rank B lifted");
    }

    // Heard at once on a pipe already sounding.
    {
      Rig r(odf);
      juce::MidiBuffer on;
      on.addEvent(juce::MidiMessage::noteOn(1, 36, 0.8f), 0);
      r.setDivisionEq(801, 0.1f, 0.0f);  // the group exists before the note, nearly flat
      r.block(on);
      for (int i = 0; i < 30; ++i) r.block();
      const float before = r.levelOver(30);
      r.setDivisionEq(801, 12.0f, 0.0f);
      for (int i = 0; i < 30; ++i) r.block();
      const float after = r.levelOver(30);
      MP_CHECK(after > before * 2.0f, "a held note hears its division's EQ change: " + std::to_string(after) +
                                           " against " + std::to_string(before));
    }

    // Saved with the voicing, and read back.
    {
      Rig r(odf);
      r.setRankEq(202, -3.0f, 4.5f);
      r.setDivisionEq(801, 2.0f, -1.5f);
      MP_CHECK(r.proc.saveSettings(), "saved");
      Rig back(odf);
      const auto rank = back.proc.voicing().live().rank(202);
      const auto div = back.proc.voicing().live().division(801);
      MP_CHECK(rank.bassDb == -3.0f && rank.brightnessDb == 4.5f, "a rank's EQ read back");
      MP_CHECK(div.bassDb == 2.0f && div.brightnessDb == -1.5f, "a division's EQ read back");
#if MP_ENABLE_API
      // The control API: ranks first, then divisions.
      mp::api::ControlModel model(back.proc);
      mp::api::Error e;
      int v = 0;
      MP_CHECK(model.count(mp::api::Type::Brightness) == 4, "two ranks and two divisions");
      MP_CHECK(model.get(mp::api::Type::Brightness, 1, v, e) && v == 45, "rank B's brightness in tenths of a dB");
      MP_CHECK(model.get(mp::api::Type::Bass, 2, v, e) && v == 20, "division G's bass");
      v = 60;
      MP_CHECK(model.set(mp::api::Type::Bass, 0, v) == mp::api::Error::None &&
                   back.proc.voicing().live().rank(201).bassDb == 6.0f,
               "set through the API");
      v = 130;
      MP_CHECK(model.set(mp::api::Type::Bass, 0, v) == mp::api::Error::BadValue, "within 12 dB");
#endif
      back.proc.settingsFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static RankEqOrganTest g_organ;

// Pan and width (5.5): on the groups, then on the organ.
class RankPanWidthTest final : public mp::test::Test {
public:
  RankPanWidthTest() : Test("functional.rank-eq.pan-width", Category::Functional) {}

  // A stereo signal, the right a different tone from the left, through one
  // rank's group with the given setting; the two channels after it.
  static std::pair<std::vector<float>, std::vector<float>> through(mp::ShelfEq e) {
    mp::RankEq f;
    f.configure({-1}, 0, 1, 48000.0);
    f.setParams({e}, {});
    const int bus = f.busFor(0, 0);
    std::vector<float> l(4800), r(4800);
    for (size_t i = 0; i < l.size(); ++i) {
      l[i] = static_cast<float>(0.3 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0));
      r[i] = static_cast<float>(0.2 * std::sin(2.0 * 3.141592653589793 * 660.0 * i / 48000.0));
    }
    float* planes[2] = {l.data(), r.data()};
    if (bus > 0) f.process(bus - 1, 0, planes, 2, static_cast<int>(l.size()));
    return {l, r};
  }
  static double rms(const std::vector<float>& x) {
    double s = 0.0;
    for (float v : x) s += static_cast<double>(v) * v;
    return std::sqrt(s / static_cast<double>(x.size()));
  }

  void run() override {
    const auto plain = through({});
    MP_CHECK(through(mp::ShelfEq::tone(0.0f, 0.0f, 0.0f, 1.0f)) == plain, "pan in the middle and width 100%: the samples as they were");
    {
      mp::RankEq f;
      f.configure({-1}, 0, 1, 48000.0);
      f.setParams({mp::ShelfEq::tone(0.0f, 0.0f, 0.0f, 1.0f)}, {});
      MP_CHECK(!f.wanted() && f.busFor(0, 0) == 0, "and no group is made for them");
    }
    const auto left = through(mp::ShelfEq::tone(0.0f, 0.0f, -1.0f, 1.0f));
    MP_CHECK(left.first == plain.first, "pan full left: the left channel as it was");
    MP_CHECK(20.0 * std::log10(rms(left.second) / rms(plain.second) + 1e-12) < -60.0, "and the right below -60 dB");
    const auto mono = through(mp::ShelfEq::tone(0.0f, 0.0f, 0.0f, 0.0f));
    MP_CHECK(mono.first == mono.second, "width 0: the two channels the same, sample for sample");
    const auto wide = through(mp::ShelfEq::tone(0.0f, 0.0f, 0.0f, 2.0f));
    MP_CHECK(rms(wide.first) > rms(plain.first), "width 200%: the side doubled");

    // A rank's and its division's: pans add and are held, widths multiply.
    {
      mp::RankEq f;
      f.configure({0}, 1, 1, 48000.0);
      f.setParams({mp::ShelfEq::tone(0.0f, 0.0f, -0.6f, 0.5f)}, {mp::ShelfEq::tone(0.0f, 0.0f, -0.6f, 0.0f)});
      std::vector<float> l(64, 0.5f), r(64, -0.25f);
      float* planes[2] = {l.data(), r.data()};
      const int bus = f.busFor(0, 0);
      f.process(bus - 1, 0, planes, 2, 64);
      MP_CHECK(l == std::vector<float>(64, 0.125f) && r == std::vector<float>(64, 0.0f),
               "pans add and stop at full left, widths multiply to mono");
    }

    // A rank's two sides apart (#1820): a group for each, the C side left.
    {
      mp::RankEq f;
      f.configure({-1, -1}, 0, 1, 48000.0);
      mp::ShelfEq apart;
      apart.spread = 1.0f;
      f.setParams({apart, mp::ShelfEq::tone(0.0f, 0.0f, 0.5f, 1.0f)}, {});
      const int c = f.busFor(0, 0, -1, -1), sharp = f.busFor(0, 0, -1, 1);
      MP_CHECK(c > 0 && sharp > 0 && c != sharp && f.busFor(0, 0, -1, -1) == c, "a group for each side");
      MP_CHECK(f.busFor(1, 0, -1, -1) == f.busFor(1, 0, -1, 1), "one for a rank without a spread");
      const auto heard = [&f](int bus) {
        std::vector<float> l(64, 0.5f), r(64, 0.5f);
        float* planes[2] = {l.data(), r.data()};
        f.process(bus - 1, 0, planes, 2, 64);
        return std::pair<float, float>{l.back(), r.back()};
      };
      MP_CHECK(heard(c) == std::make_pair(0.5f, 0.0f), "the C side full left");
      MP_CHECK(heard(sharp) == std::make_pair(0.0f, 0.5f), "the C# side full right");
      apart.spread = -1.0f;
      f.setParams({apart}, {});
      MP_CHECK(heard(c) == std::make_pair(0.0f, 0.5f), "and the other way round below 0, on the pipes sounding");
      // Every group taken: a side without one shares the other's.
      mp::RankEq full;
      full.configure(std::vector<int>(40, -1), 0, 1, 48000.0);
      full.setParams(std::vector<mp::ShelfEq>(40, apart), {});
      for (int i = 0; i < mp::RankEq::kMaxGroups - 1; ++i) full.busFor(i, 0, -1, -1);
      const int last = full.busFor(35, 0, -1, -1);
      MP_CHECK(last > 0 && full.busFor(35, 0, -1, 1) == last, "with every group taken, the other side's");
    }

    // On the organ: rank A panned full left, division S full right.
    const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-pan-width");
    const juce::File odf = writeOrgan(root);
    auto channels = [](const Rig& r, int blocks) {
      const size_t perBlock = 512, have = r.heard.size() / perBlock;
      const size_t from = have > static_cast<size_t>(blocks) ? have - static_cast<size_t>(blocks) : 0;
      double ls = 0.0, rs = 0.0;
      for (size_t b = from; b < have; ++b)
        for (size_t i = 0; i < 256; ++i) {
          ls += static_cast<double>(r.heard[b * perBlock + i]) * r.heard[b * perBlock + i];
          rs += static_cast<double>(r.heard[b * perBlock + 256 + i]) * r.heard[b * perBlock + 256 + i];
        }
      return std::pair<double, double>{std::sqrt(ls), std::sqrt(rs)};
    };
    {
      Rig plain(odf), set(odf);
      mp::PipeVoicing pv;
      pv.balance = 0.0f;
      pv.width = 1.0f;
      set.proc.voicing().live().setRank(201, pv);
      set.proc.applyVoicingEq();
      plain.play(1, 30, 30);
      set.play(1, 30, 30);
      MP_CHECK(plain.heard == set.heard, "a rank set to the middle and 100%: bit-identical to one never set");
    }
    {
      Rig r(odf);
      mp::PipeVoicing pv;
      pv.balance = -1.0f;
      r.proc.voicing().live().setRank(201, pv);
      r.proc.applyVoicingEq();
      r.play(1, 30, 0);
      const auto [l, rr] = channels(r, 20);
      MP_CHECK(l > 0.0 && 20.0 * std::log10(rr / l + 1e-12) < -60.0,
               "rank A panned full left: its right channel below -60 dB");
    }
    {
      Rig r(odf);
      mp::PipeVoicing pv;
      pv.balance = 1.0f;
      r.proc.voicing().live().setDivision(802, pv);
      r.proc.applyVoicingEq();
      r.play(2, 30, 0);
      const auto [l, rr] = channels(r, 20);
      MP_CHECK(rr > 0.0 && 20.0 * std::log10(l / rr + 1e-12) < -60.0,
               "division S panned full right reaches its rank B: the left below -60 dB");
    }
    {
      Rig r(odf);
      mp::PipeVoicing pv;
      pv.spread = 1.0f;
      r.proc.voicing().live().setRank(201, pv);
      r.proc.applyVoicingEq();
      r.play(1, 30, 0);  // key 36, a C
      const auto [l, rr] = channels(r, 20);
      MP_CHECK(l > 0.0 && 20.0 * std::log10(rr / l + 1e-12) < -60.0, "rank A's sides apart: its C on the left");
    }
    {
      Rig r(odf);
      mp::PipeVoicing pv;
      pv.balance = -0.25f;
      pv.width = 0.5f;
      pv.spread = 0.4f;
      r.proc.voicing().live().setRank(202, pv);
      mp::PipeVoicing d;
      d.balance = 0.5f;
      d.width = 1.5f;
      r.proc.voicing().live().setDivision(801, d);
      MP_CHECK(r.proc.saveSettings(), "saved");
      Rig back(odf);
      const auto rank = back.proc.voicing().live().rank(202);
      const auto div = back.proc.voicing().live().division(801);
      MP_CHECK(rank.balance == -0.25f && rank.width == 0.5f && rank.spread == 0.4f && rank.releaseMs == 0,
               "a rank's pan, width and spread read back");
      MP_CHECK(div.balance == 0.5f && div.width == 1.5f, "a division's read back");
#if MP_ENABLE_API
      mp::api::ControlModel model(back.proc);
      mp::api::Error e;
      int v = 0;
      MP_CHECK(model.get(mp::api::Type::Pan, 1, v, e) && v == -25, "rank B's pan through the API");
      MP_CHECK(model.get(mp::api::Type::Width, 2, v, e) && v == 150, "division G's width");
      v = 100;
      MP_CHECK(model.set(mp::api::Type::Pan, 0, v) == mp::api::Error::None &&
                   back.proc.voicing().live().rank(201).balance == 1.0f,
               "set through the API");
      v = 250;
      MP_CHECK(model.set(mp::api::Type::Width, 0, v) == mp::api::Error::BadValue, "within 200%");
#endif
      back.proc.settingsFileFor(odf).deleteFile();
    }
    root.deleteRecursively();
  }
};
static RankPanWidthTest g_panWidth;

// A rank's and a division's parametric EQ (#1771): the Bass and the
// Brightness are its two shelves, to the coefficient those versions had; a
// band of its own is heard on the rank, after the division's; the whole EQ
// is saved, and a file of an earlier version reads as the two shelves.
class RankParametricEqTest final : public mp::test::Test {
public:
  RankParametricEqTest() : Test("functional.rank-eq.parametric", Category::Functional) {}

  // A shelf as the two-shelf EQ of earlier versions designed it.
  struct Ref {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
  };
  static Ref oldShelf(bool high, double hz, float db) {
    const double A = std::pow(10.0, db / 40.0);
    const double w0 = 2.0 * 3.14159265358979323846 * std::min(hz, 48000.0 * 0.45) / 48000.0;
    const double cw = std::cos(w0), sw = std::sin(w0);
    const double k = 2.0 * std::sqrt(A) * (sw / 2.0 * std::sqrt(2.0));
    double b0, b1, b2, a0, a1, a2;
    if (high) {
      b0 = A * ((A + 1) + (A - 1) * cw + k);
      b1 = -2 * A * ((A - 1) + (A + 1) * cw);
      b2 = A * ((A + 1) + (A - 1) * cw - k);
      a0 = (A + 1) - (A - 1) * cw + k;
      a1 = 2 * ((A - 1) - (A + 1) * cw);
      a2 = (A + 1) - (A - 1) * cw - k;
    } else {
      b0 = A * ((A + 1) - (A - 1) * cw + k);
      b1 = 2 * A * ((A - 1) - (A + 1) * cw);
      b2 = A * ((A + 1) - (A - 1) * cw - k);
      a0 = (A + 1) + (A - 1) * cw + k;
      a1 = -2 * ((A - 1) + (A + 1) * cw);
      a2 = (A + 1) + (A - 1) * cw - k;
    }
    return {b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
  }
  static std::vector<float> noise(size_t n) {
    std::vector<float> x(n);
    uint32_t r = 12345;
    for (auto& v : x) {
      r = r * 1664525u + 1013904223u;
      v = static_cast<float>(static_cast<int32_t>(r) / 2147483648.0 * 0.25);
    }
    return x;
  }
  // `x` through a rank's group with these EQs.
  static std::vector<float> through(const mp::ShelfEq& rank, const mp::ShelfEq& division, std::vector<float> x) {
    mp::RankEq f;
    f.configure({0}, 1, 1, 48000.0);
    f.setParams({rank}, {division});
    const int bus = f.busFor(0, 0);
    float* planes[1] = {x.data()};
    if (bus > 0) f.process(bus - 1, 0, planes, 1, static_cast<int>(x.size()));
    return x;
  }
  static double levelAt(const mp::ShelfEq& rank, const mp::ShelfEq& division, double hz) {
    std::vector<float> x(48000);
    for (size_t i = 0; i < x.size(); ++i)
      x[i] = static_cast<float>(0.25 * std::sin(2.0 * 3.141592653589793 * hz * static_cast<double>(i) / 48000.0));
    x = through(rank, division, std::move(x));
    double s = 0.0;
    for (size_t i = 24000; i < x.size(); ++i) s += static_cast<double>(x[i]) * x[i];
    return std::sqrt(s / 24000.0);
  }
  static mp::ShelfEq peak(double hz, double db) {
    mp::ShelfEq e;
    e.eq.on = true;
    e.eq.addBand();
    e.eq.hz[2] = hz;
    e.eq.bandsDb[2] = db;
    return e;
  }

  void run() override {
    using mp::ShelfEq;
    using mp::VoicingSet;

    // The shelves of earlier versions, sample for sample: the same float
    // coefficients, bass then brightness.
    {
      const auto x = noise(9600);
      const auto got = through(ShelfEq::tone(6.0f, -4.5f), ShelfEq{}, x);
      std::vector<float> want = x;
      for (const Ref& f : {oldShelf(false, 200.0, 6.0f), oldShelf(true, 3000.0, -4.5f)}) {
        const float b0 = static_cast<float>(f.b0), b1 = static_cast<float>(f.b1), b2 = static_cast<float>(f.b2),
                    a1 = static_cast<float>(f.a1), a2 = static_cast<float>(f.a2);
        float z1 = 0.0f, z2 = 0.0f;
        for (float& v : want) {
          const float in = v;
          const float out = b0 * in + z1;
          z1 = b1 * in - a1 * out + z2;
          z2 = b2 * in - a2 * out;
          v = out;
        }
      }
      MP_CHECK(got == want, "Bass and Brightness sound to the last bit as the two shelves did");
    }

    // A band of its own: a peak of 12 dB at 1 kHz lifts 1 kHz and leaves
    // 60 Hz; the division's peak and the rank's add.
    {
      const double flat1k = levelAt(ShelfEq{}, ShelfEq{}, 1000.0);
      const double one = levelAt(peak(1000.0, 12.0), ShelfEq{}, 1000.0);
      MP_CHECK(one > flat1k * 3.5 && one < flat1k * 4.5, "a rank's peak lifts 1 kHz by 12 dB");
      MP_CHECK(std::fabs(levelAt(peak(1000.0, 12.0), ShelfEq{}, 60.0) - levelAt(ShelfEq{}, ShelfEq{}, 60.0)) <
                   levelAt(ShelfEq{}, ShelfEq{}, 60.0) * 0.05,
               "and leaves 60 Hz alone");
      const double both = levelAt(peak(1000.0, 6.0), peak(1000.0, 6.0), 1000.0);
      MP_CHECK(std::fabs(both - one) < one * 0.02, "6 dB of the division's and 6 of the rank's make 12");
      ShelfEq off = peak(1000.0, 12.0);
      off.eq.on = false;
      MP_CHECK(std::fabs(levelAt(off, ShelfEq{}, 1000.0) - flat1k) < 1e-9, "an EQ off does nothing");
    }

    // One EQ kept: the Bass and the Brightness are its shelves both ways.
    {
      VoicingSet v;
      mp::PipeVoicing pv;
      pv.bassDb = 3.0f;
      pv.gainDb = -2.0f;
      v.setRank(5, pv);
      auto eq = v.rankEq(5);
      MP_CHECK(eq.on && eq.count == 2 && eq.bandsDb[0] == 3.0 && eq.bandsDb[1] == 0.0,
               "the bass reaches the EQ's low shelf");
      eq.addBand();
      eq.hz[2] = 800.0;
      eq.bandsDb[2] = -5.0;
      eq.bandsDb[1] = 2.5;
      v.setRankEq(5, eq);
      MP_CHECK(v.rank(5).brightnessDb == 2.5f && v.rank(5).bassDb == 3.0f && v.rank(5).gainDb == -2.0f,
               "the EQ's high shelf is the brightness; the level stays");
      pv = v.rank(5);
      pv.bassDb = 0.0f;
      pv.brightnessDb = 0.0f;
      v.setRank(5, pv);
      MP_CHECK(v.rankEq(5).count == 3 && v.rankEq(5).bandsDb[2] == -5.0, "the shelves at 0 keep the band");
      mp::copyRankVoicing(v, 5, {}, 7, {});
      MP_CHECK(v.rankEq(7).count == 3 && v.rankEq(7).bandsDb[2] == -5.0, "a rank's voicing given to another takes its EQ");
      v.setRankEq(5, VoicingSet::toneEqAsComes());
      pv = v.rank(5);
      pv.gainDb = 0.0f;
      v.setRank(5, pv);
      MP_CHECK(v.rankEqIds() == std::vector<mp::Id>{7} && v.rank(5).isNeutral(), "a rank back as it came keeps nothing");
      mp::PipeVoicing d;
      d.brightnessDb = -1.5f;
      v.setDivision(9, d);
      MP_CHECK(v.divisionEq(9).bandsDb[1] == -1.5 && v.divisionEqIds() == std::vector<mp::Id>{9},
               "a division's brightness is its EQ's high shelf");
      v.clear();
      MP_CHECK(v.empty() && v.rankEqIds().empty() && v.divisionEqIds().empty(), "cleared");
    }

    // Saved whole; an earlier version's file reads as the two shelves.
    {
      const juce::File root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-rank-peq");
      const juce::File odf = writeOrgan(root);
      Rig r(odf);
      auto eq = r.proc.voicing().live().rankEq(202);
      eq.on = true;
      eq.bandsDb[0] = -3.0;
      eq.bandsDb[1] = 4.5;
      eq.addBand();
      eq.hz[2] = 700.0;
      eq.bandsDb[2] = 6.0;
      r.proc.voicing().live().setRankEq(202, eq);
      auto div = mp::VoicingSet::toneEqAsComes();
      div.on = true;
      div.addBand();
      div.bandsDb[2] = -2.0;
      r.proc.voicing().live().setDivisionEq(801, div);
      r.proc.applyVoicingEq();
      MP_CHECK(r.proc.saveSettings(), "saved");
      const juce::File file = r.proc.settingsFileFor(odf);
      const juce::String text = file.loadFileAsString();
      MP_CHECK(text.contains("voicingadj a rank 202 0.000 0.000 4.500 0.000 -3.000"),
               "the two shelves where earlier versions read them");
      MP_CHECK(text.contains("voicingrankeq a 202 ") && text.contains("voicingdiveq a 801 "), "and the whole EQs");
      {
        Rig back(odf);
        const auto got = back.proc.voicing().live().rankEq(202);
        MP_CHECK(got.on && got.count == 3 && got.bandsDb[2] == 6.0 && got.hz[2] == 700.0 && got.bandsDb[0] == -3.0,
                 "a rank's EQ read back whole");
        MP_CHECK(back.proc.voicing().live().divisionEq(801).bandsDb[2] == -2.0, "a division's EQ read back whole");
      }
      juce::StringArray lines = juce::StringArray::fromLines(text);
      juce::StringArray older;
      for (const auto& l : lines)
        if (!l.startsWith("voicingrankeq ") && !l.startsWith("voicingdiveq ")) older.add(l);
      file.replaceWithText(older.joinIntoString("\n") + "\n");
      {
        Rig back(odf);
        const auto got = back.proc.voicing().live().rankEq(202);
        MP_CHECK(got.on && got.count == 2 && got.bandsDb[0] == -3.0 && got.bandsDb[1] == 4.5 &&
                     got.type[0] == mp::EqBandType::LowShelf && got.hz[0] == 200.0 &&
                     got.type[1] == mp::EqBandType::HighShelf && got.hz[1] == 3000.0,
                 "an earlier version's Bass and Brightness read as the EQ's two shelves");
      }
      file.deleteFile();
      root.deleteRecursively();
    }
  }
};
static RankParametricEqTest g_parametric;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
