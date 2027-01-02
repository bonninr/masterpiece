#include "test_core.h"

// ---------------------------------------------------------------- functional

class DetectTypeTest final : public mp::test::Test {
public:
  DetectTypeTest() : Test("functional.odf.detect-type", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::OdfLoader::detectType(
                 "<Hauptwerk><Organ_Hauptwerk", "test.Organ_Hauptwerk_xml") ==
                 mp::OdfType::Full,
             "full ODF not detected");
    MP_CHECK(mp::OdfLoader::detectType("<CustomOrgan_Hauptwerk",
                                       "x.CustomOrgan_Hauptwerk_xml") ==
                 mp::OdfType::Codm,
             "CODM not detected");
    MP_CHECK(mp::OdfLoader::detectType("<foo", "x.xml") ==
                 mp::OdfType::Unknown,
             "garbage should be Unknown");
  }
};
static DetectTypeTest g_detect;

// touchPages keeps the content of the memory it touches.
class TouchPagesTest final : public mp::test::Test {
public:
  TouchPagesTest() : Test("functional.memory.touch-pages", Category::Functional) {}
  void run() override {
    constexpr size_t kPage = 4096;
    std::vector<unsigned char> raw(5 * kPage);
    // A start that is not on a page boundary, and three pages of pattern.
    unsigned char* p = raw.data();
    while (reinterpret_cast<uintptr_t>(p) % kPage != 0) ++p;
    p += 100;
    const size_t n = 3 * kPage;
    for (size_t i = 0; i < n; ++i) p[i] = static_cast<unsigned char>((i * 7 + 3) & 0xFF);
    mp::touchPages(p, n);
    bool same = true;
    for (size_t i = 0; i < n; ++i) same = same && p[i] == static_cast<unsigned char>((i * 7 + 3) & 0xFF);
    MP_CHECK(same, "three pages keep their pattern");

    std::vector<unsigned char> small(10, 0xAB);
    mp::touchPages(small.data() + 3, 5);
    bool kept = true;
    for (unsigned char c : small) kept = kept && c == 0xAB;
    MP_CHECK(kept, "a few bytes inside a page keep their value");

    mp::touchPages(small.data(), 0);
    mp::touchPages(nullptr, 100);
    MP_CHECK(small[0] == 0xAB, "zero bytes and a null start touch nothing");

    std::vector<int> reserved;
    reserved.reserve(5000);
    reserved.push_back(42);
    mp::touchReserved(reserved);
    MP_CHECK(reserved.size() == 1 && reserved[0] == 42, "a reserved vector keeps its elements");
  }
};
static TouchPagesTest g_touchPages;

class LoaderRejectsUnknownTest final : public mp::test::Test {
public:
  LoaderRejectsUnknownTest()
    : Test("functional.odf.reject-unknown", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(!l.loadFromXmlString("<foo/>", "x.xml", o, m, d),
             "unknown ODF must be rejected");
    MP_CHECK(!d.errors.empty(), "errors must explain the rejection");
  }
};
static LoaderRejectsUnknownTest g_rejectUnknown;

class LoaderToleranceTest final : public mp::test::Test {
public:
  LoaderToleranceTest()
    : Test("functional.odf.unknown-table-tolerance", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"UnknownTable\"><UnknownTable/></ObjectList>"
                 "</Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "known-type ODF with unknown table must load (ADR-002)");
    MP_CHECK(!d.warnings.empty(),
             "unknown table must produce a warning, not silence");
  }
};
static LoaderToleranceTest g_tolerance;

// SwitchExclusiveSelectGroupElement rows become the model's groups (#814).
class LoaderExclusiveGroupsTest final : public mp::test::Test {
public:
  LoaderExclusiveGroupsTest()
    : Test("functional.odf.exclusive-switch-groups", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"Switch\">"
                 "<o><a>1</a><b>A</b></o><o><a>2</a><b>B</b></o><o><a>3</a><b>C</b></o>"
                 "<o><a>4</a><b>D</b></o></ObjectList>"
                 "<ObjectList ObjectType=\"SwitchExclusiveSelectGroup\">"
                 "<o><a>5</a><b>Group 5</b></o><o><a>6</a><b>Group 6</b></o></ObjectList>"
                 "<ObjectList ObjectType=\"SwitchExclusiveSelectGroupElement\">"
                 "<o><a>3</a><b>5</b></o><o><a>1</a><b>5</b></o><o><a>2</a><b>5</b></o>"
                 "<o><a>4</a><b>6</b></o></ObjectList>"
                 "</Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "loads");
    MP_CHECK(m.exclusiveGroups.size() == 1, "a group of one switch is no group");
    MP_CHECK((m.exclusiveGroups[0] == std::vector<mp::Id>{3, 1, 2}), "members in file order");
    for (const auto& w : d.warnings)
      MP_CHECK(w.find("SwitchExclusiveSelectGroup") == std::string::npos, "the tables are read now");
  }
};
static LoaderExclusiveGroupsTest g_exclusiveGroups;

// An EMPTY unknown table is a placeholder, not a feature the set uses.
// Hauptwerk writes several object lists with nothing in them -- every one of
// the 22 sets on hand carries six such -- and warning about each sent an
// implementation plan after features no set here uses. It is still recorded,
// so nothing is lost; it just is not announced. A table with rows still warns.
class LoaderEmptyTableTest final : public mp::test::Test {
public:
  LoaderEmptyTableTest()
    : Test("functional.odf.empty-unknown-table-quiet", Category::Functional) {}
  void run() override {
    auto load = [](const char* tableXml, mp::OrganModel& m, mp::OdfDiagnostics& d) {
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      return l.loadFromXmlString(
          std::string("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                      "<ObjectList ObjectType=\"_General\"><_General>"
                      "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                      "</_General></ObjectList>") +
              tableXml + "</Hauptwerk>",
          "a.Organ_Hauptwerk_xml", o, m, d);
    };
    auto mentions = [](const mp::OdfDiagnostics& d, const std::string& what) {
      for (const auto& w : d.warnings)
        if (w.find(what) != std::string::npos) return true;
      return false;
    };

    mp::OrganModel m1; mp::OdfDiagnostics d1;
    MP_CHECK(load("<ObjectList ObjectType=\"ReversiblePiston\"></ObjectList>", m1, d1),
             "a set with an empty unknown table loads");
    MP_CHECK(!mentions(d1, "ReversiblePiston"),
             "an empty table is not announced as an unsupported feature");
    MP_CHECK(m1.unknownTables.size() == 1,
             "but it is still recorded, so nothing is lost");

    mp::OrganModel m2; mp::OdfDiagnostics d2;
    MP_CHECK(load("<ObjectList ObjectType=\"ReversiblePiston\">"
                  "<ReversiblePiston/><ReversiblePiston/></ObjectList>", m2, d2),
             "a set with a populated unknown table loads");
    MP_CHECK(mentions(d2, "ReversiblePiston") && mentions(d2, "2 row(s)"),
             "a table with rows warns, and says how many it ignored");
  }
};
static LoaderEmptyTableTest g_emptyTable;

// A field the loader never asks for is a feature some organ uses and this
// player ignores. Asked for, the loader lists each one with the values it
// holds; a field it reads, and an empty one, are left out.
class LoaderUnreadFieldsTest final : public mp::test::Test {
public:
  LoaderUnreadFieldsTest()
    : Test("functional.odf.unread-fields", Category::Functional) {}
  void run() override {
    const std::string xml =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "<Identification_Name>Test</Identification_Name>"
        "<Future_Feature>7</Future_Feature><Future_Empty></Future_Empty>"
        "</_General></ObjectList></Hauptwerk>";
    auto load = [&xml](bool report, mp::OdfDiagnostics& d) {
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      o.reportUnreadFields = report;
      mp::OrganModel m;
      return l.loadFromXmlString(xml, "a.Organ_Hauptwerk_xml", o, m, d);
    };
    mp::OdfDiagnostics quiet;
    MP_CHECK(load(false, quiet) && quiet.unreadFields.empty(),
             "an ordinary load does not walk the definition for unread fields");
    mp::OdfDiagnostics d;
    MP_CHECK(load(true, d), "the definition loads");
    MP_CHECK(d.unreadFields.size() == 1,
             "exactly one field holds a value nothing read");
    MP_CHECK(!d.unreadFields.empty() &&
                 d.unreadFields.front() == "_General.Future_Feature (1 row(s): 7)",
             "it is named with its table, its row count and its value");
  }
};
static LoaderUnreadFieldsTest g_unreadFields;

// An organ can declare no StopRank at all and reach every pipe through its
// switch wiring: the key is a switch, it is wired through the stop's switch to
// a pallet switch, and each pipe names its pallet. Alessandria, Erfurt and
// Swieta Lipka are built this way and were silent. The loader has to keep the
// pallet, and the network has to open it only while the key AND the stop are
// down, and close it when either lets go.
class PalletSwitchTest final : public mp::test::Test {
public:
  PalletSwitchTest()
    : Test("functional.odf.pallet-switch", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>9001</SwitchID><Name>Key 36</Name><Latching>N</Latching></Switch>"
        "<Switch><SwitchID>20002</SwitchID><Name>Stop</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>327999</SwitchID><Name>Pallet</Name><Latching>N</Latching></Switch>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"KeyboardKey\"><KeyboardKey><KeyboardID>1</KeyboardID>"
        "<SwitchID>9001</SwitchID><NormalMIDINoteNumber>36</NormalMIDINoteNumber>"
        "</KeyboardKey></ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\"><SwitchLinkage>"
        "<SourceSwitchID>9001</SourceSwitchID><DestSwitchID>327999</DestSwitchID>"
        "<ConditionSwitchID>20002</ConditionSwitchID>"
        "<SourceSwitchLinkIfEngaged>Y</SourceSwitchLinkIfEngaged>"
        "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode>"
        "</SwitchLinkage></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>1</RankID><Name>Principal</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><Pipe_SoundEngine01>"
        "<PipeID>101</PipeID><RankID>1</RankID>"
        "<ControllingPalletSwitchID>327999</ControllingPalletSwitchID>"
        "<NormalMIDINoteNumber>36</NormalMIDINoteNumber>"
        "</Pipe_SoundEngine01></ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
             "a pallet-wired organ loads");
    const auto rank = m.ranks.find(1);
    MP_CHECK(rank != m.ranks.end() && rank->second.pipes.size() == 1 &&
                 rank->second.pipes[0].palletSwitchId == 327999,
             "the pipe keeps the switch that opens its pallet");
    MP_CHECK(m.keyboardKeys.count(9001) == 1, "the key is a switch");

    mp::SwitchNetwork net;
    net.reset(m);
    net.set(9001, true);
    MP_CHECK(!net.engaged(327999), "a key with the stop in opens no pallet");
    net.set(20002, true);
    MP_CHECK(net.engaged(327999),
             "drawing the stop under a held key opens the pallet at once");
    net.set(9001, false);
    MP_CHECK(!net.engaged(327999), "letting go of the key closes it");
    net.set(9001, true);
    MP_CHECK(net.engaged(327999), "key and stop together open it");
    net.set(20002, false);
    MP_CHECK(!net.engaged(327999), "pushing the stop in under the key closes it");
  }
};
static PalletSwitchTest g_palletSwitch;

// Elements the corpus fills that the loader left unread (2026-09-20):
// Stop -> Rank through the hint, the swell box's per-pipe filter, the
// per-layer velocity response, and the per-layer tremulant trims. Each was
// verified present in shipped sets before it was parsed — see the field
// survey in the gap register's method — and each is silent when unread: the
// stop plays nothing, the box loses its real tone, every note is one level,
// every stop on a chest wobbles alike.
class LoaderMissingElementsTest final : public mp::test::Test {
public:
  LoaderMissingElementsTest()
    : Test("functional.odf.loader-missing-elements", Category::Functional) {}

  static std::string palletOrgan(bool pipeHasPallet) {
    std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>1</KeyboardID><Name>Manual</Name>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
        "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID>"
        "</Keyboard></ObjectList>"
        "<ObjectList ObjectType=\"Division\">"
        "<Division><DivisionID>1</DivisionID><Name>Great</Name></Division>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1</StopID><Name>Principal 8</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>101</ControllingSwitchID>"
        "<Hint_PrimaryAssociatedRankID>7</Hint_PrimaryAssociatedRankID></Stop>"
        "<Stop><StopID>2</StopID><Name>Octave 4</Name><DivisionID>1</DivisionID>"
        "<Hint_PrimaryAssociatedRankID>8</Hint_PrimaryAssociatedRankID></Stop>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"StopRank\">"
        "<StopRank><StopID>2</StopID><RankID>8</RankID>"
        "<MIDINoteNumOfFirstMappedDivisionInputNode>36</MIDINoteNumOfFirstMappedDivisionInputNode>"
        "<NumberOfMappedDivisionInputNodes>61</NumberOfMappedDivisionInputNodes>"
        "</StopRank></ObjectList>"
        "<ObjectList ObjectType=\"Rank\">"
        "<Rank><RankID>7</RankID><Name>Principal</Name></Rank>"
        "<Rank><RankID>8</RankID><Name>Octave</Name></Rank>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>71</PipeID><RankID>7</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>";
    if (pipeHasPallet)
      odf += "<ControllingPalletSwitchID>555</ControllingPalletSwitchID>";
    odf +=
        "</Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>81</PipeID><RankID>8</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>"
        "</ObjectList></Hauptwerk>";
    return odf;
  }

  void run() override {
    // --- the hint reaches a rank StopRank never named ------------------
    {
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(palletOrgan(false), "a.Organ_Hauptwerk_xml",
                                   o, m, d),
               "an organ whose stop names its rank by hint loads");
      const auto s1 = m.stops.find(1);
      MP_CHECK(s1 != m.stops.end() && s1->second.ranks.size() == 1,
               "the hintless stop gains a rank entry");
      MP_CHECK(s1 != m.stops.end() && s1->second.ranks[0].rankId == 7,
               "and it names the hinted rank");
      MP_CHECK(s1 != m.stops.end() &&
                   s1->second.ranks[0].firstMappedDivisionNote == 36 &&
                   s1->second.ranks[0].numMappedNotes == 61,
               "mapped over the division keyboard's own compass, not a guess");
      // A stop that DID declare StopRank rows keeps exactly those.
      const auto s2 = m.stops.find(2);
      MP_CHECK(s2 != m.stops.end() && s2->second.ranks.size() == 1 &&
                   s2->second.ranks[0].rankId == 8,
               "a stop with StopRank rows is untouched by the hint");
    }

    // --- the hint must not bypass pallet wiring ------------------------
    // On a pallet organ the switch network decides when the pipe speaks
    // (key AND stop AND routing). A synthesized direct path would sound the
    // rank whenever the key reached the division, whether the box's own
    // wiring agrees or not.
    {
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(palletOrgan(true), "a.Organ_Hauptwerk_xml",
                                   o, m, d),
               "a pallet-wired organ with a hint loads");
      const auto s1 = m.stops.find(1);
      MP_CHECK(s1 != m.stops.end() && s1->second.ranks.empty(),
               "a hinted rank reached by pallets keeps its wiring: no entry");
    }

    // --- the swell box's filter, from its pipes ------------------------
    {
      const std::string odf =
          "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
          "<ObjectList ObjectType=\"_General\"><_General>"
          "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
          "</_General></ObjectList>"
          "<ObjectList ObjectType=\"Enclosure\">"
          "<Enclosure><EnclosureID>1</EnclosureID><Name>Swell</Name>"
          "<ShutterPositionContinuousControlID>9</ShutterPositionContinuousControlID>"
          "</Enclosure></ObjectList>"
          "<ObjectList ObjectType=\"ContinuousControl\">"
          "<ContinuousControl><ControlID>9</ControlID><Name>Swell shoe</Name>"
          "</ContinuousControl></ObjectList>"
          "<ObjectList ObjectType=\"EnclosurePipe\">"
          "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>11</PipeID>"
          "<FiltParamWhenClsd_OverallAttnDb>10</FiltParamWhenClsd_OverallAttnDb>"
          "<FiltParamWhenClsd_MaxFreqHz>400</FiltParamWhenClsd_MaxFreqHz>"
          "<FiltParamWhenClsd_ExtraAttnAtMinDb>0</FiltParamWhenClsd_ExtraAttnAtMinDb>"
          "<FiltParamWhenOpen_MaxFreqHz>4000</FiltParamWhenOpen_MaxFreqHz>"
          "</EnclosurePipe>"
          "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>12</PipeID>"
          "<FiltParamWhenClsd_OverallAttnDb>10</FiltParamWhenClsd_OverallAttnDb>"
          "<FiltParamWhenClsd_MaxFreqHz>800</FiltParamWhenClsd_MaxFreqHz>"
          "<FiltParamWhenClsd_ExtraAttnAtMinDb>0</FiltParamWhenClsd_ExtraAttnAtMinDb>"
          "<FiltParamWhenOpen_MaxFreqHz>8000</FiltParamWhenOpen_MaxFreqHz>"
          "</EnclosurePipe>"
          "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>13</PipeID>"
          "<FiltParamWhenClsd_OverallAttnDb>10</FiltParamWhenClsd_OverallAttnDb>"
          "<FiltParamWhenClsd_MaxFreqHz>1200</FiltParamWhenClsd_MaxFreqHz>"
          "<FiltParamWhenClsd_ExtraAttnAtMinDb>0</FiltParamWhenClsd_ExtraAttnAtMinDb>"
          "<FiltParamWhenOpen_MaxFreqHz>12000</FiltParamWhenOpen_MaxFreqHz>"
          "</EnclosurePipe></ObjectList></Hauptwerk>";
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
               "an enclosure whose filter is stated on its pipes loads");
      const auto e = m.enclosures.find(1);
      MP_CHECK(e != m.enclosures.end() && e->second.filterParamsFromPipes,
               "the box knows its filter came from the pipes");
      // The figures are stated against each pipe's own pitch, so the box takes
      // the upper quartile: the median would describe a pipe lower than most
      // of what is heard, and an "open" box would sound permanently closed.
      MP_CHECK(e != m.enclosures.end() && e->second.closedMaxHz == 1200.0,
               "the closed loudest frequency is the upper quartile of the pipes'");
      MP_CHECK(e != m.enclosures.end() && e->second.openMaxHz == 12000.0,
               "and the open one is the same figure from the open column");
      MP_CHECK(e != m.enclosures.end() && e->second.closedAttnDb == -10.0,
               "the closed level is the overall figure");
      MP_CHECK(e != m.enclosures.end() && e->second.closedShelfDb == 0.0,
               "a box that states no extra filters nothing");
      MP_CHECK(e != m.enclosures.end() && e->second.openAttnDb == 0.0,
               "an open box takes the insertion loss off");
      // A row that names one frequency and not the other still places the
      // shelf: it has nothing to span, so the box moves its level alone.
      MP_CHECK(e != m.enclosures.end() && e->second.closedMinHz == 1200.0,
               "a missing quiet frequency falls back to the loud one");
    }

    // --- a swell box whose pipes state a level and no frequency --------
    {
      const std::string odf =
          "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
          "<ObjectList ObjectType=\"_General\"><_General>"
          "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
          "</_General></ObjectList>"
          "<ObjectList ObjectType=\"Enclosure\">"
          "<Enclosure><EnclosureID>1</EnclosureID><Name>Swell</Name></Enclosure></ObjectList>"
          "<ObjectList ObjectType=\"EnclosurePipe\">"
          "<EnclosurePipe><EnclosureID>1</EnclosureID><PipeID>11</PipeID>"
          "<FiltParamWhenClsd_OverallAttnDb>10</FiltParamWhenClsd_OverallAttnDb>"
          "</EnclosurePipe></ObjectList></Hauptwerk>";
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d), "a swell with a level alone loads");
      const auto e = m.enclosures.find(1);
      MP_CHECK(e != m.enclosures.end() && e->second.closedAttnDb == -10.0 && e->second.closedShelfDb == 0.0,
               "the box closes to its pipes' level, and filters nothing");
    }

    // --- the per-layer velocity response and tremulant trims -----------
    {
      const std::string odf =
          "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
          "<ObjectList ObjectType=\"_General\"><_General>"
          "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
          "</_General></ObjectList>"
          "<ObjectList ObjectType=\"Rank\"><Rank><RankID>1</RankID>"
          "<Name>R</Name></Rank></ObjectList>"
          "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
          "<Pipe_SoundEngine01><PipeID>10</PipeID><RankID>1</RankID>"
          "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>"
          "</ObjectList>"
          "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
          "<Pipe_SoundEngine01_Layer><LayerID>100</LayerID><PipeID>10</PipeID>"
          "<AmpLvl_VelocitySensitivityMaxAttenuationDecibels>-12.5"
          "</AmpLvl_VelocitySensitivityMaxAttenuationDecibels>"
          "<AmpLvl_InvertVelocitySensitivity>Y</AmpLvl_InvertVelocitySensitivity>"
          "<AmpLvl_TremulantModDepthAdjustDecibels>-3"
          "</AmpLvl_TremulantModDepthAdjustDecibels>"
          "<PitchLvl_TremulantModDepthAdjustPercent>50"
          "</PitchLvl_TremulantModDepthAdjustPercent>"
          "</Pipe_SoundEngine01_Layer></ObjectList></Hauptwerk>";
      mp::OdfLoader l;
      mp::OdfLoader::Options o;
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
               "a layer with a velocity response loads");
      const auto r = m.ranks.find(1);
      MP_CHECK(r != m.ranks.end() && r->second.pipes.size() == 1 &&
                   r->second.pipes[0].layers.size() == 1,
               "the layer is there");
      const mp::PipeLayer& lay = r->second.pipes[0].layers[0];
      MP_CHECK(lay.velSensMaxAttenDb == -12.5,
               "the velocity ceiling is read raw — the sign is the file's");
      MP_CHECK(lay.invertVelocitySens, "the inversion flag is read");
      MP_CHECK(lay.tremAmpDepthAdjustDb == -3.0, "the tremulant amp trim is read");
      MP_CHECK(lay.tremPitchDepthAdjustPct == 50.0, "the tremulant pitch trim is read");
    }
  }
};
static LoaderMissingElementsTest g_loaderMissing;

#ifdef MP_TEST_HAS_AUDIO

// A Hauptwerk impulse-response package ships one room at several sample
// rates. Picking the file recorded at the device's rate avoids resampling the
// room, which is audible as a change of its size.
class IrRateTest final : public mp::test::Test {
public:
  IrRateTest() : Test("functional.dsp.ir-rate-sibling", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_ir_rate_test_3b9d";
    if (ec) return;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    if (ec) return;
    struct Cleanup { fs::path p; ~Cleanup(){ std::error_code e; std::filesystem::remove_all(p,e);} } cleanup{dir};
    for (const char* rate : {"44100", "48000", "96000"}) {
      std::ofstream f(dir / ("Room, omni {id}-" + std::string(rate) + "Hz.wav"));
      f << "x";
    }
    const juce::File given((dir / "Room, omni {id}-44100Hz.wav").string());
    MP_CHECK(mp::Convolver::fileForRate(given, 48000.0).getFileName() ==
                 "Room, omni {id}-48000Hz.wav",
             "the sibling at the device's rate is chosen");
    MP_CHECK(mp::Convolver::fileForRate(given, 96000.0).getFileName() ==
                 "Room, omni {id}-96000Hz.wav",
             "and at 96 kHz");
    MP_CHECK(mp::Convolver::fileForRate(given, 88200.0) == given,
             "with no file at that rate, the one chosen is kept");

    const juce::File plain((dir / "plain.wav").string());
    MP_CHECK(mp::Convolver::fileForRate(plain, 48000.0) == plain,
             "a file not named by rate is used as it is");
  }
};
static IrRateTest g_irRate;

// A room file with NaN or infinity among its samples, or one over a minute
// long, is refused: the first would silence the organ, the second took over
// a gigabyte. A good room after them still loads.
class RoomRefusedTest final : public mp::test::Test {
public:
  RoomRefusedTest() : Test("functional.dsp.room-refused", Category::Functional) {}
  void run() override {
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-room-refused");
    dir.deleteRecursively();
    dir.createDirectory();
    struct Cleanup { juce::File d; ~Cleanup() { d.deleteRecursively(); } } cleanup{dir};
    const auto write = [](const juce::File& f, const juce::AudioBuffer<float>& b, double rate) {
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(
          f.createOutputStream().release(), rate, static_cast<unsigned>(b.getNumChannels()), 32, {}, 0));
      w->writeFromAudioSampleBuffer(b, 0, b.getNumSamples());
    };
    juce::AudioBuffer<float> ir(2, 4800);
    ir.clear();
    ir.setSample(0, 0, 1.0f);
    ir.setSample(1, 0, 1.0f);
    for (const float bad : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
      auto b = ir;
      b.setSample(1, 100, bad);
      const auto f = dir.getChildFile(std::isnan(bad) ? "nan.wav" : "inf.wav");
      write(f, b, 48000.0);
      mp::Convolver room;
      room.prepare({48000.0, 512u, 2});
      MP_CHECK(!room.loadImpulseResponse(f), (f.getFileName() + " is refused").toStdString());
    }
    // 61 s at 96 kHz is refused.
    {
      juce::AudioBuffer<float> longer(1, 61 * 96000 + 1);
      longer.clear();
      longer.setSample(0, 0, 1.0f);
      const auto f = dir.getChildFile("long.wav");
      write(f, longer, 96000.0);
      mp::Convolver room;
      room.prepare({48000.0, 512u, 2});
      MP_CHECK(!room.loadImpulseResponse(f), "a room over a minute long is refused");
    }
    const auto good = dir.getChildFile("good.wav");
    write(good, ir, 48000.0);
    mp::Convolver room;
    room.prepare({48000.0, 512u, 2});
    MP_CHECK(room.loadImpulseResponse(good), "a good room loads");
  }
};
static RoomRefusedTest g_roomRefused;

// A room loaded as an impulse response is heard (#494). Its level comes from
// its power octave by octave, whatever the file's own scale or how dark the
// room is: at full wet, sound with equal power in each octave comes out of
// the room at the level it went in.
class RoomLevelTest final : public mp::test::Test {
public:
  RoomLevelTest() : Test("functional.dsp.room-level", Category::Functional) {}

  void run() override {
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-room-level");
    dir.deleteRecursively();
    dir.createDirectory();
    struct Cleanup { juce::File d; ~Cleanup() { d.deleteRecursively(); } } cleanup{dir};

    struct Room { float peak; bool dark; };
    for (const Room r : {Room{0.9f, false}, Room{0.05f, false}, Room{0.9f, true}}) {
      const float peak = r.peak;
      const auto file = dir.getChildFile("room-" + juce::String(peak, 2) + (r.dark ? "-dark" : "") + ".wav");
      writeRoom(file, peak, r.dark);
      for (const float wet : {1.0f, 0.5f, 0.25f}) {
        mp::Convolver room;
        room.prepare({kRate, static_cast<juce::uint32>(kBlock), 2});
        MP_CHECK(room.loadImpulseResponse(file), "the room loads");
        room.setMix(wet);
        room.setEnabled(true);
        MP_CHECK(waitReady(room), "the room is in place");
        if (!room.ready()) return;

        // Two seconds of pink noise, then one of silence.
        juce::Random rnd(494);
        const int sound = static_cast<int>(2 * kRate), total = static_cast<int>(3 * kRate);
        juce::AudioBuffer<float> in(2, total), out(2, total);
        in.clear();
        for (int ch = 0; ch < 2; ++ch) {
          double b0 = 0.0, b1 = 0.0, b2 = 0.0;  // the economy pinking filter
          for (int i = 0; i < sound; ++i) {
            const double white = rnd.nextFloat() * 2.0 - 1.0;
            b0 = 0.99765 * b0 + white * 0.0990460;
            b1 = 0.96300 * b1 + white * 0.2965164;
            b2 = 0.57000 * b2 + white * 1.0526913;
            in.setSample(ch, i, static_cast<float>(0.05 * (b0 + b1 + b2 + white * 0.1848)));
          }
        }
        out.makeCopyOf(in);
        for (int at = 0; at < total; at += kBlock) {
          juce::AudioBuffer<float> view(out.getArrayOfWritePointers(), 2, at, juce::jmin(kBlock, total - at));
          room.process(view);
        }
        // The second second of the sound: the room is full by then.
        const double level = rms(out, sound / 2, sound) / rms(in, sound / 2, sound);
        const double tail = rms(out, sound + static_cast<int>(0.05 * kRate), sound + static_cast<int>(0.15 * kRate)) /
                            rms(in, sound / 2, sound);
        const auto at = " (peak " + std::to_string(peak) + (r.dark ? ", dark" : "") + ", wet " +
                        std::to_string(wet) + ")";
        if (wet == 1.0f) {
          const double db = 20.0 * std::log10(level);
          MP_CHECK(db > -2.0 && db < 2.0, "at full wet the room plays at the level of the sound: " +
                                              std::to_string(db) + " dB" + at);
        } else {
          // Between dry and room the level holds: the room comes in as the
          // dry goes out (#1053).
          const double db = 20.0 * std::log10(level);
          MP_CHECK(db > -1.0 && db < 1.0, "the level holds with the room mixed in: " + std::to_string(db) + " dB" + at);
        }
        if (wet == 0.25f) {
          // The default wet: from 50 to 150 ms after the sound stops, the
          // room is still sounding, within 24 dB of it.
          const double db = 20.0 * std::log10(tail);
          MP_CHECK(db > -24.0, "the room's tail is heard at the default wet: " + std::to_string(db) + " dB" + at);
        }
      }
    }
  }

private:
  static constexpr double kRate = 48000.0;
  static constexpr int kBlock = 256;

  // A one-second room: noise falling 60 dB over the second, in stereo. A
  // dark one is that noise through a 300 Hz low-pass, as a room's response
  // falls away above its lowest octaves.
  static void writeRoom(const juce::File& f, float peak, bool dark) {
    juce::Random rnd(1494);
    const int n = static_cast<int>(kRate);
    juce::AudioBuffer<float> ir(2, n);
    const double a = std::exp(-2.0 * juce::MathConstants<double>::pi * 300.0 / kRate);
    float top = 0.0f;
    for (int ch = 0; ch < 2; ++ch) {
      double lp = 0.0;
      for (int i = 0; i < n; ++i) {
        double v = rnd.nextFloat() * 2.0 - 1.0;
        if (dark) v = lp = (1.0 - a) * v + a * lp;
        const float s = static_cast<float>(std::pow(10.0, -3.0 * i / n) * v);
        ir.setSample(ch, i, s);
        top = juce::jmax(top, std::abs(s));
      }
    }
    ir.applyGain(peak / top);
    f.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
    std::unique_ptr<juce::AudioFormatWriter> w(fmt.createWriterFor(os.release(), kRate, 2, 24, {}, 0));
    w->writeFromAudioSampleBuffer(ir, 0, n);
  }

  // JUCE swaps the room in from process(), after building it on a thread of
  // its own; then it crossfades from its placeholder over 50 ms.
  static bool waitReady(mp::Convolver& room) {
    juce::AudioBuffer<float> silence(2, kBlock);
    const auto start = juce::Time::getMillisecondCounter();
    while (!room.ready() && juce::Time::getMillisecondCounter() - start < 10000) {
      silence.clear();
      room.process(silence);
      juce::Thread::sleep(1);
    }
    for (int i = 0; i < 40; ++i) {
      silence.clear();
      room.process(silence);
    }
    room.reset();
    return room.ready();
  }

  static double rms(const juce::AudioBuffer<float>& b, int from, int to) {
    double e = 0.0;
    for (int ch = 0; ch < b.getNumChannels(); ++ch)
      for (int i = from; i < to; ++i) e += static_cast<double>(b.getSample(ch, i)) * b.getSample(ch, i);
    return std::sqrt(e / (b.getNumChannels() * static_cast<double>(to - from)));
  }
};
static RoomLevelTest g_roomLevel;

// Console artwork in BMP. JUCE reads PNG, JPEG and GIF; the older Hauptwerk
// sets paint their consoles in BMP, and those came out black (issue #24).
// The depths and layouts checked here are the ones such a set uses.
// Organ artwork in JPEG passes a header check before the JPEG decoder sees
// it: the decoder carries on after a fatal error, and a garbled header
// divided by zero and ended the program. A good JPEG still decodes.
class JpegCheckTest final : public mp::test::Test {
public:
  JpegCheckTest() : Test("functional.ui.jpeg-check", Category::Functional) {}
  void run() override {
    juce::Image img(juce::Image::RGB, 48, 32, true);
    img.clear(img.getBounds(), juce::Colours::orange);
    juce::MemoryOutputStream out;
    MP_CHECK(juce::JPEGImageFormat().writeImageToStream(img, out), "JUCE writes a JPEG");
    const auto* good = static_cast<const uint8_t*>(out.getData());
    const size_t size = out.getDataSize();
    MP_CHECK(mp::jpegLooksSafe(good, size), "a JPEG JUCE wrote passes the check");
    const juce::Image back = mp::decodeImage(good, size);
    MP_CHECK(back.isValid() && back.getWidth() == 48 && back.getHeight() == 32, "a good JPEG decodes at 48 x 32");

    std::vector<uint8_t> bytes(good, good + size);
    // The frame header's first component: sampling factors of zero.
    for (size_t i = 2; i + 12 < bytes.size(); ++i)
      if (bytes[i] == 0xff && bytes[i + 1] == 0xc0) { bytes[i + 11] = 0x00; break; }
    MP_CHECK(!mp::jpegLooksSafe(bytes.data(), bytes.size()), "sampling factors of zero fail the check");
    MP_CHECK(!mp::decodeImage(bytes.data(), bytes.size()).isValid(), "a JPEG that fails the check gives an invalid image");

    // Random bytes behind a JPEG start, as a damaged download leaves them.
    std::vector<uint8_t> junk = {0xff, 0xd8, 0xff, 0xe0};
    uint32_t x = 12345;
    for (int i = 0; i < 20000; ++i) {
      x = x * 1664525u + 1013904223u;
      junk.push_back(static_cast<uint8_t>(x >> 24));
    }
    MP_CHECK(!mp::decodeImage(junk.data(), junk.size()).isValid(), "random bytes after a JPEG start give an invalid image");
    MP_CHECK(!mp::jpegLooksSafe(good, 3), "a JPEG cut after three bytes fails the check");
  }
};
static JpegCheckTest g_jpegCheck;

class BmpImageTest final : public mp::test::Test {
public:
  BmpImageTest() : Test("functional.ui.bmp-artwork", Category::Functional) {}

  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_bmp_test_51c7";
    if (ec) return;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    if (ec) return;
    struct Cleanup { fs::path p; ~Cleanup(){ std::error_code e; std::filesystem::remove_all(p,e);} } cleanup{dir};

    // Red, green, blue and white across a four-pixel row.
    const std::vector<std::array<int, 3>> want = {
        {255, 0, 0}, {0, 255, 0}, {0, 0, 255}, {255, 255, 255}};

    check(dir / "b24.bmp", write24(dir / "b24.bmp"), want, 24);
    check(dir / "b32.bmp", write32(dir / "b32.bmp", 255), want, 32);
    // Alpha bytes left at zero: the image must still be visible.
    check(dir / "b32z.bmp", write32(dir / "b32z.bmp", 0), want, 32);
    // Reserved bytes holding leftovers, some zero and some not: still opaque.
    check(dir / "b32m.bmp", write32(dir / "b32m.bmp", 0, 255), want, 32);
    check(dir / "b8.bmp", write8(dir / "b8.bmp"), want, 8);
    check(dir / "btd.bmp", writeTopDown(dir / "btd.bmp"), want, -24);

    // Not a BMP at all: an invalid image, not a crash and not a guess.
    const auto junk = dir / "junk.bmp";
    { std::ofstream f(junk, std::ios::binary); f << "not a bitmap at all"; }
    MP_CHECK(!mp::loadBmpImage(juce::File(junk.string())).isValid(),
             "a file that is not a BMP gives an invalid image");

    // A top-down BMP whose height is -2^31: refused, with no exception.
    {
      std::ifstream in(dir / "btd.bmp", std::ios::binary);
      std::vector<char> bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
      MP_CHECK(bytes.size() > 26, "the top-down BMP exists");
      if (bytes.size() > 26) {
        bytes[22] = 0; bytes[23] = 0; bytes[24] = 0; bytes[25] = (char)0x80;
        const auto tall = dir / "tall.bmp";
        { std::ofstream f(tall, std::ios::binary); f.write(bytes.data(), (std::streamsize)bytes.size()); }
        bool threw = false, valid = false;
        try { valid = mp::loadBmpImage(juce::File(tall.string())).isValid(); } catch (...) { threw = true; }
        MP_CHECK(!threw && !valid, "a BMP of height -2^31 gives an invalid image");
      }
    }
  }

private:
  static void put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xff)); v.push_back((uint8_t)((x >> 8) & 0xff));
    v.push_back((uint8_t)((x >> 16) & 0xff)); v.push_back((uint8_t)((x >> 24) & 0xff));
  }
  static void put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)(x & 0xff)); v.push_back((uint8_t)((x >> 8) & 0xff));
  }
  static void writeFile(const std::filesystem::path& p, const std::vector<uint8_t>& v) {
    std::ofstream f(p, std::ios::binary);
    f.write(reinterpret_cast<const char*>(v.data()), (std::streamsize) v.size());
  }
  // One row of four pixels, so padding is exercised only where it matters.
  static std::vector<uint8_t> header(int w, int h, int bpp, size_t dataSize, int palette = 0) {
    std::vector<uint8_t> v;
    const uint32_t off = 14 + 40 + (uint32_t)(palette * 4);
    v.push_back('B'); v.push_back('M');
    put32(v, (uint32_t)(off + dataSize)); put16(v, 0); put16(v, 0); put32(v, off);
    put32(v, 40); put32(v, (uint32_t) w); put32(v, (uint32_t) h);
    put16(v, 1); put16(v, (uint16_t) bpp); put32(v, 0); put32(v, (uint32_t) dataSize);
    put32(v, 2835); put32(v, 2835); put32(v, (uint32_t) palette); put32(v, 0);
    return v;
  }
  static bool write24(const std::filesystem::path& p) {
    std::vector<uint8_t> rows{0,0,255, 0,255,0, 255,0,0, 255,255,255};
    auto v = header(4, 1, 24, rows.size());
    v.insert(v.end(), rows.begin(), rows.end());
    writeFile(p, v); return true;
  }
  static bool write32(const std::filesystem::path& p, int alpha, int lastAlpha = -1) {
    if (lastAlpha < 0) lastAlpha = alpha;
    std::vector<uint8_t> rows{0,0,255,(uint8_t)alpha, 0,255,0,(uint8_t)alpha,
                              255,0,0,(uint8_t)alpha, 255,255,255,(uint8_t)lastAlpha};
    auto v = header(4, 1, 32, rows.size());
    v.insert(v.end(), rows.begin(), rows.end());
    writeFile(p, v); return true;
  }
  static bool write8(const std::filesystem::path& p) {
    auto v = header(4, 1, 8, 4, 4);
    const uint8_t pal[16] = {0,0,255,0, 0,255,0,0, 255,0,0,0, 255,255,255,0};
    v.insert(v.end(), pal, pal + 16);
    const uint8_t rows[4] = {0, 1, 2, 3};
    v.insert(v.end(), rows, rows + 4);
    writeFile(p, v); return true;
  }
  static bool writeTopDown(const std::filesystem::path& p) {
    std::vector<uint8_t> rows{0,0,255, 0,255,0, 255,0,0, 255,255,255};
    auto v = header(4, -1, 24, rows.size());
    v.insert(v.end(), rows.begin(), rows.end());
    writeFile(p, v); return true;
  }
  void check(const std::filesystem::path& p, bool written,
             const std::vector<std::array<int, 3>>& want, int what) {
    if (!written) return;
    const juce::Image img = mp::loadBmpImage(juce::File(p.string()));
    const std::string tag = std::to_string(what) + "-bit";
    MP_CHECK(img.isValid() && img.getWidth() == 4,
             tag + ": the bitmap loads at its stated size");
    if (!img.isValid()) return;
    for (int x = 0; x < 4; ++x) {
      const juce::Colour c = img.getPixelAt(x, 0);
      MP_CHECK(c.getRed() == want[(size_t) x][0] && c.getGreen() == want[(size_t) x][1] &&
                   c.getBlue() == want[(size_t) x][2] && c.getAlpha() == 255,
               tag + ": pixel " + std::to_string(x) + " keeps its colour, opaque");
    }
  }
};
static BmpImageTest g_bmpImage;

#endif // MP_TEST_HAS_AUDIO

// Reported in #12 after 0.5.3: both standard Hauptwerk folders linked to
// two unrelated drives -- OrganDefinitions into Dropbox, the packages onto
// an external disk. The definition's real path leads nowhere near its audio,
// and no walk up from it can, so the organ is matched to a library this
// machine already knows by the package ids it names.
class LibraryMatchTest final : public mp::test::Test {
public:
  LibraryMatchTest() : Test("functional.loader.library-match", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::temp_directory_path(ec) / "mp_library_test_7e21";
    if (ec) return;
    fs::remove_all(base, ec);
    struct Cleanup { fs::path p; ~Cleanup(){ std::error_code e; std::filesystem::remove_all(p,e);} } cleanup{base};

    // Two libraries: one holds this organ's package, the other someone else's.
    const fs::path other = base / "SomeOtherDrive";
    const fs::path mine = base / "SanDisk";
    fs::create_directories(other / "OrganInstallationPackages" / "000009", ec);
    fs::create_directories(mine / "OrganInstallationPackages" / "002213", ec);
    // And the definition somewhere unrelated to both.
    const fs::path defs = base / "Dropbox" / "Hauptwerk" / "OrganDefinitions";
    fs::create_directories(defs, ec);
    MP_CHECK(!ec, "the layout can be built");

    mp::OrganModel m;
    mp::SampleRef s;
    s.sampleId = 1;
    s.installationPackageId = 2213;
    s.fileName = "Pipe/036-C.wav";
    m.samples[1] = s;

    // Nothing in the definition's own path leads to the audio.
    const std::string derived =
        mp::deriveOrganRoot((defs / "Friesach.Organ_Hauptwerk_xml").string());
    MP_CHECK(!fs::is_directory(fs::path(derived) / "OrganInstallationPackages", ec),
             "the definition's path genuinely leads to no packages");

    // The library that holds its package is found; the other is passed over,
    // whichever order they are listed in.
    const std::string a = mp::findLibraryHolding({other.string(), mine.string()}, m);
    const std::string b = mp::findLibraryHolding({mine.string(), other.string()}, m);
    MP_CHECK(fs::equivalent(a, mine, ec) && fs::equivalent(b, mine, ec),
             "the library holding the named package is the one chosen");

    // A library that holds other organs only is never chosen.
    MP_CHECK(mp::findLibraryHolding({other.string()}, m).empty(),
             "no library is chosen when none holds the package");

    // A definition that names no package cannot be matched by guesswork.
    mp::OrganModel bare;
    MP_CHECK(mp::findLibraryHolding({mine.string()}, bare).empty(),
             "a definition naming no package matches nothing");

    // A GrandOrgue file written over the unpacked set names the package in
    // its sample paths only, kept apart from the set (krasnit, D#1214).
    mp::OrganModel go;
    mp::SampleRef gs;
    gs.sampleId = 1;
    gs.fileName = "OrganInstallationPackages\\002213\\Pipe\\036-C.wav";
    go.samples[1] = gs;
    const std::string c = mp::findLibraryHolding({other.string(), mine.string()}, go);
    MP_CHECK(!c.empty() && fs::equivalent(c, mine, ec), "a GrandOrgue file's package path finds its library");
  }
};
static LibraryMatchTest g_libraryMatch;

// A tremulant sampled pipe by pipe has a waveform per pipe, not one. Found on
// Angster Hajós: 352 waveforms for one tremulant. Keeping only the last per
// tremulant left the other pipes without any tremulant at all, each reported
// as a dangling id.
class TremulantWaveformsTest final : public mp::test::Test {
public:
  TremulantWaveformsTest()
    : Test("functional.odf.tremulant-many-waveforms", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Tremulant\"><Tremulant>"
        "<TremulantID>1710</TremulantID><Name>Tremulant</Name>"
        "</Tremulant></ObjectList>"
        "<ObjectList ObjectType=\"TremulantWaveform\">"
        "<TremulantWaveform><TremulantWaveformID>1</TremulantWaveformID>"
        "<TremulantID>1710</TremulantID></TremulantWaveform>"
        "<TremulantWaveform><TremulantWaveformID>2</TremulantWaveformID>"
        "<TremulantID>1710</TremulantID></TremulantWaveform>"
        "<TremulantWaveform><TremulantWaveformID>3</TremulantWaveformID>"
        "<TremulantID>1710</TremulantID></TremulantWaveform>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"TremulantWaveformPipe\">"
        "<TremulantWaveformPipe><PipeID>101</PipeID><TremulantWaveformID>1</TremulantWaveformID></TremulantWaveformPipe>"
        "<TremulantWaveformPipe><PipeID>102</PipeID><TremulantWaveformID>2</TremulantWaveformID></TremulantWaveformPipe>"
        "<TremulantWaveformPipe><PipeID>103</PipeID><TremulantWaveformID>3</TremulantWaveformID></TremulantWaveformPipe>"
        "</ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
             "the definition loads");
    MP_CHECK(m.tremulantPipes.size() == 3,
             "every pipe reaches the tremulant through its own waveform");
    for (mp::Id pipe : {101, 102, 103})
      MP_CHECK(m.tremulantPipes.count(pipe) == 1 &&
                   m.tremulantPipes.at(pipe).tremulantId == 1710,
               "pipe " + std::to_string(pipe) + " is moved by tremulant 1710");
    MP_CHECK(d.danglingIds.empty(), "no waveform is reported as dangling");
  }
};
static TremulantWaveformsTest g_tremulantWaveforms;

// Compact linkage rows, as the custom-organ template writes them: a wind
// gauge reads its compartment's pressure control through (value - 63.5) * 8,
// a reservoir's regulator valve is its extension inverted, and a detune link
// is (value + 126) / 2. Letters past h are not OdfEdit's, and the increment
// is added before the coefficient multiplies; either mistake sends every one
// of these out of range.
// A compact definition leaves out every field that holds its default, and
// several of those defaults differ from what a missing long-form field is read
// as. Each value here is what the format's own program writes when it rewrites
// Nancy's compact definition in full (#53).
class CompactDefaultsTest final : public mp::test::Test {
public:
  CompactDefaultsTest()
    : Test("functional.odf.compact-defaults", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>1</a><b>hidden</b></o><o><a>2</a><b>drawn</b><i>Y</i></o>"
        "<o><a>3</a><b>cond</b></o></ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\"><o><a>1</a><b>2</b><c>3</c></o></ObjectList>"
        "<ObjectList ObjectType=\"KeyAction\"><o><a>1</a><c>2</c></o>"
        "<o><a>1</a><c>3</c><f>3</f></o><o><a>1</a><c>4</c><f>3</f><g>Y</g></o></ObjectList>"
        "<ObjectList ObjectType=\"WindCompartment\"><o><a>1</a><c>Y</c><b>blower</b></o>"
        "<o><a>2</a><b>chest</b></o></ObjectList>"
        "<ObjectList ObjectType=\"WindCompartmentLinkage\"><o><a>1</a><b>2</b><e>3</e></o>"
        "<o><a>2</a><b>1</b><e>3</e><f>Y</f></o></ObjectList>"
        "<ObjectList ObjectType=\"KeyboardKey\"><o><a>1</a><b>1</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><o><a>1</a><b>Great</b></o>"
        "<o><a>2</a><b>Swell</b></o><o><a>3</a><b>Pedal</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\"><o><a>7</a><b>Pedal</b><x>3</x><y>1</y></o>"
        "<o><a>8</a><b>Swell</b><x>2</x><z>3</z></o></ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\"><o><a>5</a><b>35059</b><c>59</c></o>"
        "<o><a>5</a><b>35060</b></o><o><a>5</a><b>35061</b><c>61</c></o></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\">"
        "<o><a>10</a><b>x</b></o><o><a>11</a><b>y</b></o><o><a>12</a><b>z</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlDoubleLinkage\">"
        "<o><i>12</i><c>10</c><f>11</f></o></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlStageSwitch\">"
        "<o><b>10</b><d>1</d><c>6.4e+1</c></o></ObjectList>"
        "<ObjectList ObjectType=\"ImageSet\"><o><a>1</a><b>knob</b><g>40</g><i>50</i></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Combination\">"
        "<o><a>1000</a><g>4</g><c>2</c><f>N</f><b>__Crescendo 0</b></o>"
        "<o><a>1537</a><c>100</c><f>N</f><b>General cancel</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><o><a>5</a><b>voix celestes 8</b></o></ObjectList>"
        "<ObjectList ObjectType=\"StopRank\">"
        "<o><a>5</a><d>50</d><m>2</m><p>56</p><n>Y</n></o></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><o><a>7</a><b>flute</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><o><a>71</a><b>7</b></o>"
        "<o><a>72</a><b>7</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\"><o><a>711</a><b>71</b></o>"
        "<o><a>721</a><b>72</b><y>0</y></o></ObjectList>"
        "<ObjectList ObjectType=\"Tremulant\"><o><a>9</a><b>trem</b></o></ObjectList>"
        "<ObjectList ObjectType=\"TremulantWaveform\"><o><a>90</a><c>9</c></o></ObjectList>"
        "<ObjectList ObjectType=\"TremulantWaveformPipe\"><o><a>71</a><b>90</b></o>"
        "<o><a>72</a><b>90</b><d>4.5e+1</d></o></ObjectList>"
        "<ObjectList ObjectType=\"Enclosure\"><o><a>4</a><b>swell</b></o>"
        "<o><a>6</a><b>level only</b></o></ObjectList>"
        "<ObjectList ObjectType=\"EnclosurePipe\"><o><a>4</a><b>71</b></o>"
        "<o><a>6</a><b>72</b><f>0</f></o></ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
             "the definition loads");
    MP_CHECK(m.stops.count(5) && m.stops.at(5).ranks.size() == 1 &&
                 m.stops.at(5).ranks[0].alternateRankId == 56 &&
                 m.stops.at(5).ranks[0].alternateSwitchId == 2 &&
                 m.stops.at(5).ranks[0].retriggerOnAlternate,
             "a compact stop rank names the switch to its alternate rank (#319)");
    MP_CHECK(m.switches.count(1) && !m.switches.at(1).clickable &&
                 m.switches.count(2) && m.switches.at(2).clickable,
             "a compact switch is clickable only when it says so");
    MP_CHECK(m.switchLinkages.size() == 1 && m.switchLinkages[0].conditionSwitchId == 3 &&
                 !m.switchLinkages[0].conditionWhenEngaged,
             "an absent condition sense is 'while disengaged'");
    MP_CHECK(m.keyActions.size() == 3 && m.keyActions[0].conditionSwitchId == 0 &&
                 m.keyActions[1].conditionSwitchId == 3 &&
                 !m.keyActions[1].conditionWhenEngaged &&
                 m.keyActions[2].conditionWhenEngaged,
             "a key action with no sense written is live while its switch is off");
    MP_CHECK(m.windLinks.size() == 2 && !m.windLinks[0].valveOpenWhenEngaged &&
                 m.windLinks[1].valveOpenWhenEngaged,
             "a wind valve with no sense written is open while its switch is off");
    MP_CHECK(m.keyboardKeys.count(1) && m.keyboardKeys.at(1).midiNote == 60,
             "a key with no note written is middle C, not dropped");
    MP_CHECK(m.divisions.at(1).keyboardIds.empty(),
             "a keyboard's master coupler code (y) names no division");
    MP_CHECK(m.divisions.at(3).keyboardIds == std::vector<mp::Id>({7, 8}),
             "a compact keyboard's second division hint is z");
    {
      std::map<mp::Id, int> inputNote;
      for (const auto& in : m.divisionInputs) inputNote[in.switchId] = in.midiNote;
      MP_CHECK(inputNote.size() == 3 && inputNote[35059] == 59 && inputNote[35060] == 60 &&
                   inputNote[35061] == 61,
               "a division input with no note written is middle C, as Ashton writes it (#517, #521)");
    }
    MP_CHECK(m.controlDoubleLinkages.size() == 1 &&
                 m.controlDoubleLinkages[0].operationCode == 3,
             "a double linkage with no operation written multiplies, not dropped");
    MP_CHECK(m.controlStageSwitches.size() == 1 &&
                 m.controlStageSwitches[0].value == 64 &&
                 m.controlStageSwitches[0].engageWhenIncreasing &&
                 m.controlStageSwitches[0].engageWhenDecreasing &&
                 m.controlStageSwitches[0].disengageWhenIncreasing &&
                 m.controlStageSwitches[0].disengageWhenDecreasing,
             "a compact stage switch writes its four flags only when they are N");
    MP_CHECK(m.imageSets.count(1) && m.imageSets.at(1).clickLeftPx == 0 &&
                 m.imageSets.at(1).clickTopPx == 0 && m.imageSets.at(1).hasClickArea(),
             "a click area with no left or top edge written starts at 0");
    MP_CHECK(m.combinations.count(1000) && m.combinations.at(1000).activatingSwitchId == 2 &&
                 m.combinations.at(1000).type == 4 && !m.combinations.at(1000).allowsCapture,
             "a compact combination: c fires it, g is its type, f allows capture");
    MP_CHECK(m.combinations.count(1537) && m.combinations.at(1537).activatingSwitchId == 100 &&
                 m.combinations.at(1537).isCancel(),
             "with no type written, the switch number stays the type, so a cancel cancels");
    MP_CHECK(m.tremulantPipes.count(71) && m.tremulantPipes.at(71).pitchDepthPct == 100.0,
             "a tremulant pipe with no pitch depth written moves at 100 percent");
    MP_CHECK(m.tremulantPipes.count(72) && m.tremulantPipes.at(72).pitchDepthPct == 45.0,
             "a pipe's written pitch depth is kept");
    std::map<mp::Id, double> layerPitch;
    if (m.ranks.count(7))
      for (const auto& pipe : m.ranks.at(7).pipes)
        for (const auto& layer : pipe.layers) layerPitch[layer.layerId] = layer.tremPitchDepthAdjustPct;
    MP_CHECK(layerPitch.size() == 2 && layerPitch[711] == 100.0 && layerPitch[721] == 0.0,
             "a layer's pitch depth is y, and leaving it out means 100 percent");
    MP_CHECK(m.enclosures.count(4) && m.enclosures.at(4).filterParamsFromPipes &&
                 m.enclosures.at(4).closedAttnDb == -6.0 &&
                 m.enclosures.at(4).closedMaxHz == 1000.0 &&
                 m.enclosures.at(4).closedMinHz == 5500.0 &&
                 m.enclosures.at(4).closedShelfDb == 12.0 &&
                 m.enclosures.at(4).openMaxHz == 200.0 &&
                 m.enclosures.at(4).openMinHz == 15000.0,
             "a swell row with no figures written takes the format's default filter");
    MP_CHECK(m.enclosures.count(6) && m.enclosures.at(6).closedShelfDb == 0.0,
             "a written shelf of 0 stays a box that moves only its level");
  }
};
static CompactDefaultsTest g_compactDefaults;

// A divisional names its division by its piston code, 2xx for division 1 up
// to 8xx for division 7, whether the code is its type (Wildervank, which
// writes none and leaves the switch number) or its piston switch's code
// (Lemmer, whose type is the kind, 3) (#572).
class DivisionalDivisionTest final : public mp::test::Test {
public:
  DivisionalDivisionTest() : Test("functional.odf.divisional-division", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><o><a>1</a><b>PED</b></o><o><a>2</a><b>HW</b></o>"
        "<o><a>7</a><b>NOISES</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<o><a>201</a><b>Comb piston: PED 01</b><c>201</c></o>"
        "<o><a>9</a><b>Great 01</b><c>301</c></o>"
        "<o><a>10</a><b>General 01</b><c>101</c></o></ObjectList>"
        "<ObjectList ObjectType=\"Combination\">"
        "<o><a>55681</a><b>Div1 combination 01</b><c>201</c></o>"
        "<o><a>61825</a><b>Great 01</b><c>9</c><g>3</g></o>"
        "<o><a>3073</a><b>General 01</b><c>10</c><g>2</g></o>"
        "<o><a>67969</a><b>Div3 combination 01</b><c>401</c></o>"
        "<o><a>92545</a><b>Div7 combination 01</b><c>801</c></o>"
        "</ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d), "the definition loads");
    const auto divisionOf = [&](mp::Id c) {
      return m.combinations.count(c) != 0 ? static_cast<long long>(m.combinations.at(c).divisionId) : -1ll;
    };
    MP_CHECK(divisionOf(55681) == 1, "a 2xx divisional is division 1's: " + std::to_string(divisionOf(55681)));
    MP_CHECK(divisionOf(61825) == 2,
             "a divisional whose piston switch is 301 is division 2's: " + std::to_string(divisionOf(61825)));
    MP_CHECK(divisionOf(92545) == 7, "an 8xx divisional is division 7's: " + std::to_string(divisionOf(92545)));
    MP_CHECK(divisionOf(3073) == 0, "a general is no division's: " + std::to_string(divisionOf(3073)));
    MP_CHECK(divisionOf(67969) == 0,
             "a divisional of a division the organ lacks is no division's: " + std::to_string(divisionOf(67969)));
  }
};
static DivisionalDivisionTest g_divisionalDivision;

class CompactLinkageTest final : public mp::test::Test {
public:
  CompactLinkageTest()
    : Test("functional.odf.compact-linkage", Category::Functional) {}
  void run() override {
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o>"
        "<a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Switch\"><o><a>702</a><b>Trem</b></o></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\">"
        "<o><a>520</a><b>extn</b></o><o><a>522</a><b>valve</b></o>"
        "<o><a>523</a><b>prs</b></o><o><a>524</a><b>prs ind</b></o>"
        "<o><a>30</a><b>detune</b></o><o><a>31</a><b>detune s</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlLinkage\">"
        "<o><a>520</a><b>522</b><j>Y</j><c>regulator valve</c><k>-3.15e+1</k><l>2</l></o>"
        "<o><a>523</a><b>524</b><c>prs ind</c><k>-6.35e+1</k><l>8</l></o>"
        "<o><a>30</a><b>31</b><c>detune s</c><d>2</d><h>702</h><i>Y</i>"
        "<k>1.26e+2</k><l>5e-1</l></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"WindCompartment\">"
        "<o><a>1</a><c>Y</c><b>Open air</b></o>"
        "<o><a>5</a><f>523</f><k>1</k><l>1</l><e1>520</e1><g>Y</g><b>reservoir</b>"
        "<d>4.2e-1</d><h>1.3416407865</h><i>1.3416407865</i><j>7.259259259259e-1</j>"
        "<n>2.744081632653e+2</n><p>2.744081632653e+2</p><r>2.5e+1</r></o>"
        "</ObjectList></Hauptwerk>";
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(l.loadFromXmlString(odf, "a.Organ_Hauptwerk_xml", o, m, d),
             "the definition loads");
    // A compartment is finite unless it says Y: compact files write it only
    // for the room and the blower.
    MP_CHECK(m.wind.count(1) && m.wind.at(1).infiniteVolume, "the room is infinite");
    MP_CHECK(m.wind.count(5) && !m.wind.at(5).infiniteVolume, "a reservoir is not");
    if (m.wind.count(5)) {
      const auto& r = m.wind.at(5);
      MP_CHECK(r.pressureOutputControlId == 523, "f names the gauge control");
      MP_CHECK(std::fabs(r.bellowsWidthM - 1.3416407865) < 1e-9 &&
                   std::fabs(r.bellowsExtensionM - 0.7259259259259) < 1e-9 &&
                   std::fabs(r.bellowsMassKg - 274.4081632653) < 1e-6 &&
                   std::fabs(r.bellowsDamping - 25.0) < 1e-9,
               "the bellows are read from their compact letters");
    }
    MP_CHECK(m.controlLinkages.size() == 3, "every linkage is read");
    if (m.controlLinkages.size() != 3) return;
    const auto& valve = m.controlLinkages[0];
    MP_CHECK(valve.sourceControlId == 520 && valve.destControlId == 522,
             "a is the source and b the destination");
    MP_CHECK(valve.invert && valve.conditionSwitchId == 0, "j is the invert flag");
    MP_CHECK(std::fabs(valve.increment + 31.5) < 1e-9 &&
                 std::fabs(valve.coefficient - 2.0) < 1e-9,
             "k is the increment and l the coefficient");
    const auto& detune = m.controlLinkages[2];
    MP_CHECK(detune.conditionSwitchId == 702 && detune.conditionWhenEngaged,
             "h is the condition switch and i its sense");
    MP_CHECK(!m.controlLinkages[1].conditionWhenEngaged,
             "an absent sense is 'while disengaged'");
    MP_CHECK(d.danglingIds.empty(), "a link type is not read as a switch id");

    mp::ContinuousControlBank bank;
    bank.reset(m);
    bank.setValue(523, 73);  // 63.5 + 9.5 inches / 2 -> 9.5 inches, rounded
    bank.setValue(520, 127); // reservoir full
    bank.setValue(30, 0);
    bank.propagate();
    MP_CHECK(bank.value(524) == 76, "the gauge reads (73 - 63.5) * 8");
    MP_CHECK(bank.value(522) == 0, "a full reservoir shuts its regulator valve");
    bank.setValue(520, 0);
    bank.propagate();
    MP_CHECK(bank.value(522) == 127, "an empty one opens it");
    std::unordered_set<mp::Id> sw{702};
    bank.propagate(0, &sw);
    MP_CHECK(bank.value(31) == 63, "a detune link centres: (0 + 126) / 2");
  }
};
static CompactLinkageTest g_compactLinkage;

#ifdef MP_TEST_HAS_AUDIO  // the processor and JUCE: full build only
// The organ's own divisional holds a stop in through a switch no player
// reaches (Nowa Ruda: "Divisionals: 16" keeps "Bordun 16" drawn beside its
// knob), and its own divisional cancel lists that switch. General Cancel lets
// it go too.
class GeneralCancelHeldSwitchTest final : public mp::test::Test {
public:
  GeneralCancelHeldSwitchTest()
    : Test("functional.control.general-cancel-held-switch", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-gc-held");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf =
        dir.getChildFile("OrganDefinitions").getChildFile("gc.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General><Identification_Name>GC held</Identification_Name></_General></ObjectList>"
        "<ObjectList ObjectType=\"Division\"><Division><DivisionID>1</DivisionID><Name>HW</Name></Division></ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>16</SwitchID><Name>Bordun 16</Name><Latching>Y</Latching><Clickable>Y</Clickable></Switch>"
        "<Switch><SwitchID>21016</SwitchID><Name>Divisionals: 16</Name><Latching>Y</Latching>"
        "<Clickable>N</Clickable><AccessibleForInput>N</AccessibleForInput></Switch>"
        "<Switch><SwitchID>23016</SwitchID><Name>Wykonawcze: 16</Name><Latching>Y</Latching>"
        "<Clickable>N</Clickable><AccessibleForInput>N</AccessibleForInput></Switch>"
        "<Switch><SwitchID>61</SwitchID><Name>Divisional HW: Piano</Name><Latching>N</Latching><Clickable>Y</Clickable></Switch>"
        "<Switch><SwitchID>65</SwitchID><Name>Divisional HW: 0</Name><Latching>N</Latching><Clickable>Y</Clickable></Switch>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\">"
        "<SwitchLinkage><SourceSwitchID>16</SourceSwitchID><DestSwitchID>23016</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "<SwitchLinkage><SourceSwitchID>21016</SourceSwitchID><DestSwitchID>23016</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode><DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Stop\"><Stop><StopID>16</StopID><Name>Bordun 16</Name>"
        "<DivisionID>1</DivisionID><ControllingSwitchID>23016</ControllingSwitchID></Stop></ObjectList>"
        "<ObjectList ObjectType=\"Combination\"><Combination><CombinationID>61</CombinationID><Name>I P</Name>"
        "<CombinationTypeCode>3</CombinationTypeCode><ActivatingSwitchID>61</ActivatingSwitchID>"
        "<AllowsCapture>N</AllowsCapture></Combination>"
        "<Combination><CombinationID>65</CombinationID><Name>I 0</Name><CombinationTypeCode>7</CombinationTypeCode>"
        "<ActivatingSwitchID>65</ActivatingSwitchID><AllowsCapture>N</AllowsCapture></Combination></ObjectList>"
        "<ObjectList ObjectType=\"CombinationElement\"><CombinationElement><CombinationElementID>6116</CombinationElementID>"
        "<CombinationID>61</CombinationID><ControlledSwitchID>21016</ControlledSwitchID>"
        "<InitialStoredStateIsEngaged>Y</InitialStoredStateIsEngaged></CombinationElement>"
        "<CombinationElement><CombinationElementID>6516</CombinationElementID><CombinationID>65</CombinationID>"
        "<ControlledSwitchID>21016</ControlledSwitchID><InitialStoredStateIsEngaged>N</InitialStoredStateIsEngaged>"
        "</CombinationElement></ObjectList>"
        "</Hauptwerk>");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool hadSettings = settings.existsAsFile();
    MP_CHECK(proc.loadOrgan(odf, 0, /*graphicsOnly=*/true).ok, "the organ loads");
    proc.setSwitchEngaged(61, true);
    if (proc.switchEngaged(61)) proc.setSwitchEngaged(61, false);
    MP_CHECK(proc.switchEngaged(21016) && proc.stopEngaged(16),
             "the divisional draws Bordun 16 through its own switch");
    proc.pressGeneralCancel();
    MP_CHECK(!proc.switchEngaged(21016), "General Cancel lets the held switch go");
    MP_CHECK(!proc.stopEngaged(16), "and Bordun 16 goes in");
    if (!hadSettings) settings.deleteFile();
    dir.deleteRecursively();
  }
};
static GeneralCancelHeldSwitchTest g_generalCancelHeldSwitch;
#endif

#ifdef MP_TEST_HAS_AUDIO  // the processor and JUCE: full build only
// The Swell panel moves the control a player moves. On the custom-organ
// template an enclosure's shutters (541) follow its pedal (210), which follows
// the shoe drawn on the console (542); setting the shutters directly was
// undone on the next block, so the panel did nothing and no shoe moved.
class PlayerControlTest final : public mp::test::Test {
public:
  PlayerControlTest()
    : Test("functional.control.player-control", Category::Functional) {}
  void run() override {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile("mp-player-control");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf =
        dir.getChildFile("OrganDefinitions").getChildFile("pc.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControl\">"
        "<o><a>210</a><b>Exp.1</b><f>127</f><h>Y</h></o>"
        "<o><a>541</a><b>shutters</b></o>"
        "<o><a>542</a><b>shoe in</b><d>Y</d><f>1.27e+2</f><h>Y</h><i>Y</i><j>183</j></o>"
        "<o><a>543</a><b>shoe out</b><f>3e+1</f></o>"
        "<o><a>550</a><b>jamb copy</b></o>"
        "<o><a>551</a><b>pedal</b><h>Y</h><j>184</j></o>"
        "<o><a>552</a><b>shutters 2</b></o>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Enclosure\"><o><a>210</a><b>Exp.1</b><c>541</c></o></ObjectList>"
        "<ObjectList ObjectType=\"ContinuousControlLinkage\">"
        "<o><a>550</a><b>551</b><c>to pedal</c></o>"
        "<o><a>551</a><b>550</b><c>to copy</c></o>"
        "<o><a>551</a><b>552</b><c>shutters</c></o>"
        "<o><a>542</a><b>210</b><c>in</c></o>"
        "<o><a>210</a><b>543</b><c>out</c></o>"
        "<o><a>210</a><b>541</b><c>shutters</c><d>3</d></o>"
        "</ObjectList></Hauptwerk>");
    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool hadSettings = settings.existsAsFile();
    auto r = proc.loadOrgan(odf, 0, /*graphicsOnly=*/true);
    MP_CHECK(r.ok, "the organ loads");
    const auto& cc = proc.organModel().continuousControls;
    MP_CHECK(cc.count(542) && cc.at(542).defaultValue == 127 &&
                 cc.at(542).imageSetInstanceId == 183 && cc.at(542).clickable &&
                 cc.at(542).clickingHigherIncreasesValue,
             "a compact control reads its default (f), picture (j) and click flags (h, i)");
    MP_CHECK(cc.count(543) && !cc.at(543).clickable,
             "a compact control without h is not clickable");
    // Compact files write whole numbers in scientific notation (#53).
    MP_CHECK(cc.at(543).defaultValue == 30,
             "a default written as 3e+1 is 30, not 3");
    MP_CHECK(proc.playerControlFor(541) == 542,
             "the shutters are moved from the shoe drawn on the console");
    MP_CHECK(proc.playerControlFor(542) == 542, "the shoe is its own player control");
    // Two controls that feed each other: both name the one drawn (#864).
    MP_CHECK(proc.playerControlFor(551) == 551, "the drawn pedal of a two-way pair is its own player control");
    MP_CHECK(proc.playerControlFor(550) == 551, "and its copy names it");
    MP_CHECK(proc.playerControlFor(552) == 551, "and so do the shutters it drives");
    proc.setContinuousControl(551, 50);
    MP_CHECK(proc.continuousControlValue(550) == 50 && proc.continuousControlValue(552) == 50,
             "the pedal moves its copy and the shutters");
    proc.setContinuousControl(550, 60);
    MP_CHECK(proc.continuousControlValue(551) == 60 && proc.continuousControlValue(552) == 60,
             "the copy moves the pedal and the shutters");
    proc.setContinuousControl(542, 40);
    MP_CHECK(proc.continuousControlValue(541) == 40 &&
                 proc.continuousControlValue(543) == 40,
             "moving it moves the shutters and the other drawn shoe");
    if (!hadSettings) settings.deleteFile();
    dir.deleteRecursively();
  }
};
static PlayerControlTest g_playerControl;

// #446: a coupler drawn on the console must carry the note to the division it
// names. An organ whose pipework is wired through the switch graph reaches a
// pipe by pressing the key - the key's switch moves the division's input
// switch, the wiring carries that to the pallet, and the pipe speaks. A
// coupler presses no key there, so nothing opened the pipe and the coupler
// moved on the console and coupled nothing.
//
// The coupler closes the division's own input switch the way a key does, so
// the organ's wiring opens the pipe from there, as it does for a key.
//
// #565: the same for a coupler that names a keyboard, the way Pinerolo's
// couplers do: it reaches the division that keyboard plays, whose own keys
// are wired through the switches as well. And for a program coupler, which
// reaches a division the same way, the player's bass coupler among them: it
// closes the pedal's input for the lowest key held (#862).
class CoupledInputTest final : public mp::test::Test {
public:
  CoupledInputTest()
      : Test("functional.control.coupled-input", Category::Functional) {}

  void run() override {
    scenario(false, false);
    try {
      scenario(true, false);
    } catch (const mp::test::Failure& f) {
      throw mp::test::Failure("a coupler to a keyboard: " + f.what());
    }
    try {
      scenario(false, true);
    } catch (const mp::test::Failure& f) {
      throw mp::test::Failure("a program coupler: " + f.what());
    }
    try {
      scenario(false, true, true);
    } catch (const mp::test::Failure& f) {
      throw mp::test::Failure("the program's bass coupler: " + f.what());
    }
  }

  void scenario(bool toKeyboard, bool program, bool bass = false) {
    const juce::File dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                               .getChildFile(bass ? "mp-coupled-input-bass"
                                             : program ? "mp-coupled-input-pc"
                                             : toKeyboard ? "mp-coupled-input-kb" : "mp-coupled-input");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf =
        dir.getChildFile("OrganDefinitions").getChildFile("ci.Organ_Hauptwerk_xml");
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>1</KeyboardID><Name>1. Pedal</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>32</KeyGen_NumberOfKeys>"
        "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "<Keyboard><KeyboardID>2</KeyboardID><Name>2. Hauptwerk</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
        "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>2</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Division\">"
        "<Division><DivisionID>1</DivisionID><Name>1. Pedal</Name></Division>"
        "<Division><DivisionID>2</DivisionID><Name>2. Hauptwerk</Name></Division>"
        "</ObjectList>"
        // The stops name no rank of their own: the pipework is wired through
        // the switch graph, as it is in the sets that declare no StopRank rows.
        "<ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1</StopID><Name>Geigenprincipal 8</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>21001</ControllingSwitchID></Stop>"
        "<Stop><StopID>2</StopID><Name>Principal 8</Name><DivisionID>2</DivisionID>"
        "<ControllingSwitchID>21002</ControllingSwitchID></Stop>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Rank\">"
        "<Rank><RankID>11</RankID><Name>Geigenprincipal</Name></Rank>"
        "<Rank><RankID>12</RankID><Name>Principal</Name></Rank>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>101</PipeID><RankID>11</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>9001</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>102</PipeID><RankID>12</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>9002</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "</ObjectList>"
        // A key is a switch, and its switch drives its division's input.
        "<ObjectList ObjectType=\"KeyboardKey\">"
        "<KeyboardKey><KeyboardID>2</KeyboardID><SwitchID>5001</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
        "<KeyboardKey><KeyboardID>1</KeyboardID><SwitchID>5002</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\">"
        "<DivisionInput><DivisionID>1</DivisionID><SwitchID>900</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
        "<DivisionInput><DivisionID>2</DivisionID><SwitchID>800</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"SwitchLinkage\">"
        "<SwitchLinkage><SourceSwitchID>5001</SourceSwitchID><DestSwitchID>800</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "<SwitchLinkage><SourceSwitchID>5002</SourceSwitchID><DestSwitchID>900</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "<SwitchLinkage><SourceSwitchID>800</SourceSwitchID><DestSwitchID>9002</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "<SwitchLinkage><SourceSwitchID>900</SourceSwitchID><DestSwitchID>9001</DestSwitchID>"
        "<EngageLinkActionCode>1</EngageLinkActionCode>"
        "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>21001</SwitchID><Name>Geigenprincipal 8</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>21002</SwitchID><Name>Principal 8</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>300</SwitchID><Name>II-I</Name><Latching>Y</Latching></Switch>"
        "</ObjectList>"
        // The coupler: manual II also plays division I while its switch is
        // drawn, named as the division or as keyboard I.
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>2</SourceKeyboardID>" +
        juce::String(toKeyboard ? "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision>"
                                  "<DestKeyboardID>1</DestKeyboardID>"
                                : "<DestIsKeyboardNotDivision>N</DestIsKeyboardNotDivision>"
                                  "<DestDivisionID>1</DestDivisionID>") +
        "<ActionTypeCode>1</ActionTypeCode>"
        "<ConditionSwitchID>300</ConditionSwitchID>"
        "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
        "<NumberOfKeys>61</NumberOfKeys></KeyAction>"
        "</ObjectList></Hauptwerk>");

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool hadSettings = settings.existsAsFile();
    // The block size as a host reports it: the clock that settles a chord for
    // the bass coupler counts in blocks.
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    if (program) proc.setProgramCouplers(true);
    auto r = proc.loadOrgan(odf, 0, false);
    MP_CHECK(r.ok, "the two-manual organ loads");
    // The coupler under test: the organ's own, or the program's division I
    // to division II at 8', which a key on manual II plays division I through,
    // or its bass coupler from the pedal, division I, to division II.
    mp::Id coupler = 300;
    if (program) {
      const int extreme = bass ? mp::CouplerMatrix::kLowestHeld : 0;
      coupler = 0;
      for (const auto& c : proc.programCouplerList())
        if (c.srcDivision == 1 && c.destDivision == 2 && c.shift == 0 && c.extreme == extreme)
          coupler = c.switchId;
      MP_CHECK(coupler != 0, bass ? "the program offers the bass coupler from the pedal to division II"
                                  : "the program offers division I to division II at 8'");
    }
    // The stops are drawn: with nothing drawn there is no pipe to sound, and
    // the key flow is not consulted at all.
    proc.setStopEngaged(1, true);
    proc.setStopEngaged(2, true);

    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](juce::MidiBuffer m) {
      buf.clear();
      proc.processBlock(buf, m);
      // A bass coupler takes the lowest key once the chord has settled, a
      // few blocks on.
      for (int i = 0; bass && i < 10; ++i) {
        juce::MidiBuffer none;
        buf.clear();
        proc.processBlock(buf, none);
      }
    };
    juce::MidiBuffer on;
    on.addEvent(juce::MidiMessage::noteOn(2, 60, 0.8f), 0);

    // The coupler is not drawn: the note opens the manual's own division only.
    block(on);
    MP_CHECK(proc.switchEngaged(800), "the key opens its own division's input");
    MP_CHECK(!proc.switchEngaged(900),
             "and not the division the coupler names, while the coupler is off");
    MP_CHECK(!proc.switchEngaged(9001), "so the coupled pipe's pallet stays shut");

    // With it drawn, the note carries to the division it names.
    proc.setSwitchEngaged(coupler, true);
    juce::MidiBuffer off;
    off.addEvent(juce::MidiMessage::noteOff(2, 60), 0);
    block(off);
    block(on);
    MP_CHECK(proc.switchEngaged(900),
             "a coupler drawn closes the coupled division's input for the note");
    MP_CHECK(proc.switchEngaged(9001), "and the pipe's pallet with it");

    // And with the coupler pushed in, the pipe lets go.
    proc.setSwitchEngaged(coupler, false);
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(!proc.switchEngaged(900), "and lets it go again");

    // Drawn again with the key still down: the held note reaches the coupled
    // division, the way a key already held reaches a stop drawn under it.
    proc.setSwitchEngaged(coupler, true);
    block({});
    MP_CHECK(proc.switchEngaged(900), "drawn under a held key: the coupled input closes");
    block(off);
    MP_CHECK(!proc.switchEngaged(900), "the key let go: the coupled input opens");

    // A key struck twice with one release between: the second note-on lets go
    // of the first note, and what the couplers opened for it goes with it.
    block(on);
    block(on);
    block(off);
    MP_CHECK(!proc.switchEngaged(900), "struck twice, released once: nothing left held");
    MP_CHECK(!proc.switchEngaged(9001), "and the coupled pipe's pallet shut");

    // Every key released at once.
    block(on);
    MP_CHECK(proc.switchEngaged(900), "held again");
    if (bass) {
      // A lower key joins the chord: the bass moves to it, and the pedal's
      // input at the key above lets go; that key let go, it is the bass again.
      juce::MidiBuffer lowOn, lowOff;
      lowOn.addEvent(juce::MidiMessage::noteOn(2, 48, 0.8f), 0);
      lowOff.addEvent(juce::MidiMessage::noteOff(2, 48), 0);
      block(lowOn);
      MP_CHECK(!proc.switchEngaged(900), "a lower key held: the key above is no longer the bass");
      block(lowOff);
      MP_CHECK(proc.switchEngaged(900), "the lower key let go: the key above is the bass again");
    }
    proc.releaseResources();
    MP_CHECK(!proc.switchEngaged(900), "the audio stopping lets the coupled input go");

    if (!hadSettings) settings.deleteFile();
    dir.deleteRecursively();
  }
};
static CoupledInputTest g_coupledInput;

// #1199: a coupler to a keyboard plays every division that keyboard's keys
// play through the switches, not only the keyboard's own. Caen's G.O. keys
// feed the G.O. and, beside it, the division of its reeds; the tirasse G.O.
// brought the pedal the foundations and never the reeds. The reeds follow
// their appel d'anches as the keys' own wiring has it: here a G.O. key reaches
// the reeds only while the appel is drawn, and so does the tirasse.
class CoupledReedsTest final : public mp::test::Test {
public:
  CoupledReedsTest() : Test("functional.control.coupled-reeds", Category::Functional) {}

  void run() override {
    const juce::File dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-coupled-reeds");
    dir.getChildFile("OrganDefinitions").createDirectory();
    const juce::File odf =
        dir.getChildFile("OrganDefinitions").getChildFile("cr.Organ_Hauptwerk_xml");
    auto link = [](int from, int to, int condition = 0) {
      juce::String s = "<SwitchLinkage><SourceSwitchID>" + juce::String(from) +
                       "</SourceSwitchID><DestSwitchID>" + juce::String(to) + "</DestSwitchID>";
      if (condition != 0)
        s << "<ConditionSwitchID>" << condition
          << "</ConditionSwitchID><ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>";
      return s + "<EngageLinkActionCode>1</EngageLinkActionCode>"
                 "<DisengageLinkActionCode>2</DisengageLinkActionCode></SwitchLinkage>";
    };
    odf.replaceWithText(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Keyboard\">"
        "<Keyboard><KeyboardID>1</KeyboardID><Name>1. Pedale</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>1</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>32</KeyGen_NumberOfKeys>"
        "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>1</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "<Keyboard><KeyboardID>2</KeyboardID><Name>2. Grand-Orgue</Name>"
        "<DefaultInputOutputKeyboardAsgnCode>2</DefaultInputOutputKeyboardAsgnCode>"
        "<KeyGen_NumberOfKeys>61</KeyGen_NumberOfKeys>"
        "<KeyGen_MIDINoteNumberOfFirstKey>36</KeyGen_MIDINoteNumberOfFirstKey>"
        "<Hint_PrimaryAssociatedDivisionID>2</Hint_PrimaryAssociatedDivisionID></Keyboard>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Division\">"
        "<Division><DivisionID>1</DivisionID><Name>1. Pedale</Name></Division>"
        "<Division><DivisionID>2</DivisionID><Name>2. Grand-Orgue</Name></Division>"
        "<Division><DivisionID>3</DivisionID><Name>3. Grand-Orgue anches</Name></Division>"
        "</ObjectList>"
        // The stops name no rank: the pipework is wired through the switches.
        "<ObjectList ObjectType=\"Stop\">"
        "<Stop><StopID>1</StopID><Name>Soubasse 16</Name><DivisionID>1</DivisionID>"
        "<ControllingSwitchID>21001</ControllingSwitchID></Stop>"
        "<Stop><StopID>2</StopID><Name>Montre 8</Name><DivisionID>2</DivisionID>"
        "<ControllingSwitchID>21002</ControllingSwitchID></Stop>"
        "<Stop><StopID>3</StopID><Name>Bombarde 16</Name><DivisionID>3</DivisionID>"
        "<ControllingSwitchID>21003</ControllingSwitchID></Stop>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Rank\">"
        "<Rank><RankID>11</RankID><Name>Soubasse</Name></Rank>"
        "<Rank><RankID>12</RankID><Name>Montre</Name></Rank>"
        "<Rank><RankID>13</RankID><Name>Bombarde</Name></Rank>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
        "<Pipe_SoundEngine01><PipeID>101</PipeID><RankID>11</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>9001</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>102</PipeID><RankID>12</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>9002</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "<Pipe_SoundEngine01><PipeID>103</PipeID><RankID>13</RankID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber>"
        "<ControllingPalletSwitchID>9003</ControllingPalletSwitchID></Pipe_SoundEngine01>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"KeyboardKey\">"
        "<KeyboardKey><KeyboardID>2</KeyboardID><SwitchID>5001</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
        "<KeyboardKey><KeyboardID>1</KeyboardID><SwitchID>5002</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></KeyboardKey>"
        "</ObjectList>"
        "<ObjectList ObjectType=\"DivisionInput\">"
        "<DivisionInput><DivisionID>1</DivisionID><SwitchID>900</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
        "<DivisionInput><DivisionID>2</DivisionID><SwitchID>800</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
        "<DivisionInput><DivisionID>3</DivisionID><SwitchID>700</SwitchID>"
        "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></DivisionInput>"
        "</ObjectList>"
        // The G.O. key feeds the foundations, and the reeds behind the appel
        // d'anches (400); the pedal key feeds the pedal.
        "<ObjectList ObjectType=\"SwitchLinkage\">" +
        link(5001, 800) + link(5001, 700, 400) + link(5002, 900) + link(900, 9001) +
        link(800, 9002) + link(700, 9003) +
        "</ObjectList>"
        "<ObjectList ObjectType=\"Switch\">"
        "<Switch><SwitchID>21001</SwitchID><Name>Soubasse 16</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>21002</SwitchID><Name>Montre 8</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>21003</SwitchID><Name>Bombarde 16</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>300</SwitchID><Name>Tirasse G.O.</Name><Latching>Y</Latching></Switch>"
        "<Switch><SwitchID>400</SwitchID><Name>Anches G.O.</Name><Latching>Y</Latching></Switch>"
        "</ObjectList>"
        // The tirasse: the pedal plays the G.O. keyboard while it is drawn.
        "<ObjectList ObjectType=\"KeyAction\">"
        "<KeyAction><SourceKeyboardID>1</SourceKeyboardID>"
        "<DestIsKeyboardNotDivision>Y</DestIsKeyboardNotDivision><DestKeyboardID>2</DestKeyboardID>"
        "<ActionTypeCode>1</ActionTypeCode>"
        "<ConditionSwitchID>300</ConditionSwitchID>"
        "<ConditionSwitchLinkIfEngaged>Y</ConditionSwitchLinkIfEngaged>"
        "<MIDINoteNumOfFirstSourceKey>36</MIDINoteNumOfFirstSourceKey>"
        "<NumberOfKeys>32</NumberOfKeys></KeyAction>"
        "</ObjectList></Hauptwerk>");

    mp::MasterpieceProcessor proc;
    const juce::File settings = proc.settingsFileFor(odf);
    const bool hadSettings = settings.existsAsFile();
    proc.setRateAndBufferSizeDetails(48000.0, 256);
    proc.prepareToPlay(48000.0, 256);
    auto r = proc.loadOrgan(odf, 0, false);
    MP_CHECK(r.ok, "the organ with a reeds division loads");
    proc.setStopEngaged(1, true);
    proc.setStopEngaged(2, true);
    proc.setStopEngaged(3, true);

    juce::AudioBuffer<float> buf(2, 256);
    auto block = [&](juce::MidiBuffer m) {
      buf.clear();
      proc.processBlock(buf, m);
    };
    auto note = [](int channel, bool on) {
      juce::MidiBuffer m;
      m.addEvent(on ? juce::MidiMessage::noteOn(channel, 60, 0.8f)
                    : juce::MidiMessage::noteOff(channel, 60),
                 0);
      return m;
    };

    // The G.O.'s own key, the appel drawn: foundations and reeds.
    proc.setSwitchEngaged(400, true);
    block(note(2, true));
    MP_CHECK(proc.switchEngaged(800), "the G.O. key reaches its foundations");
    MP_CHECK(proc.switchEngaged(700), "and, with the appel drawn, its reeds");
    block(note(2, false));
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(!proc.switchEngaged(800) && !proc.switchEngaged(700), "and lets both go");

    // The tirasse drawn: the pedal key plays what a G.O. key plays.
    proc.setSwitchEngaged(300, true);
    block(note(1, true));
    MP_CHECK(proc.switchEngaged(900), "the pedal key plays the pedal");
    MP_CHECK(proc.switchEngaged(800), "the tirasse brings the G.O. foundations");
    MP_CHECK(proc.switchEngaged(700), "and the G.O. reeds behind their drawn appel (#1199)");
    MP_CHECK(proc.switchEngaged(9003), "so the reed's pallet opens");
    block(note(1, false));
    for (int i = 0; i < 4; ++i) block({});
    MP_CHECK(!proc.switchEngaged(800) && !proc.switchEngaged(700),
             "the pedal key let go: the coupled inputs open again");

    // The appel retired: the tirasse brings the foundations only, as a G.O.
    // key does.
    proc.setSwitchEngaged(400, false);
    block(note(1, true));
    MP_CHECK(proc.switchEngaged(800), "without the appel the foundations still come");
    MP_CHECK(!proc.switchEngaged(700), "and the reeds stay silent");
    block(note(1, false));
    for (int i = 0; i < 4; ++i) block({});

    // The tirasse pushed in: the pedal key leaves the G.O. alone.
    proc.setSwitchEngaged(400, true);
    proc.setSwitchEngaged(300, false);
    block(note(1, true));
    MP_CHECK(proc.switchEngaged(900), "the pedal still plays the pedal");
    MP_CHECK(!proc.switchEngaged(800) && !proc.switchEngaged(700),
             "and nothing of the G.O. without the tirasse");
    block(note(1, false));

    proc.releaseResources();
    if (!hadSettings) settings.deleteFile();
    dir.deleteRecursively();
  }
};
static CoupledReedsTest g_coupledReeds;

#endif // MP_TEST_HAS_AUDIO

class EncryptedDetectionTest final : public mp::test::Test {
public:
  EncryptedDetectionTest()
    : Test("functional.odf.encrypted-detection", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    // lowercase extension (the common case)
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(
                   "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                   "<ObjectList ObjectType=\"_General\"><_General>"
                   "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                   "</_General></ObjectList>"
                   "<ObjectList ObjectType=\"Sample\"><Sample>"
                   "<SampleID>1</SampleID><SampleFilename>x.hbw</SampleFilename>"
                   "</Sample></ObjectList></Hauptwerk>",
                   "a.Organ_Hauptwerk_xml", o, m, d),
               "encrypted sample must load the model with a report (ADR-003)");
      MP_CHECK(m.hasEncryptedSamples, "hasEncryptedSamples flag must be set");
      MP_CHECK(!d.encryptedSamples.empty(), "encrypted file must be listed");
    }
    // uppercase extension must be detected too (case-insensitive scan)
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(
                   "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                   "<ObjectList ObjectType=\"_General\"><_General>"
                   "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                   "</_General></ObjectList>"
                   "<ObjectList ObjectType=\"Sample\"><Sample>"
                   "<SampleID>1</SampleID><SampleFilename>X.HBX</SampleFilename>"
                   "</Sample></ObjectList></Hauptwerk>",
                   "a.Organ_Hauptwerk_xml", o, m, d),
               "uppercase HBX must be detected");
      MP_CHECK(m.hasEncryptedSamples, "uppercase extension must set flag");
    }
    // Named by another table, and below a row's own fields.
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(l.loadFromXmlString(
                   "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                   "<ObjectList ObjectType=\"_General\"><_General>"
                   "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                   "<OrganInfo_InfoFilename>About.hbx</OrganInfo_InfoFilename>"
                   "</_General></ObjectList>"
                   "<ObjectList ObjectType=\"ImageSetElement\"><ImageSetElement>"
                   "<ImageSetID>1</ImageSetID><BitmapFilename>Knob.hbw</BitmapFilename>"
                   "<Extra><MaskFilename> Mask.hbw </MaskFilename></Extra>"
                   "</ImageSetElement></ObjectList></Hauptwerk>",
                   "a.Organ_Hauptwerk_xml", o, m, d),
               "a definition with encrypted pictures loads");
      MP_CHECK(d.encryptedSamples == std::vector<std::string>({"About.hbx", "Knob.hbw", "Mask.hbw"}),
               "each encrypted file is listed once: " + std::to_string(d.encryptedSamples.size()));
    }
    // An encrypted definition, as a free evaluation set ships it: refused
    // with a plain reason, not a parse error.
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      const std::string blob = std::string("\xff\xff\xff\xffHPWFr,\nG\xcc]", 13) + std::string(64, '\x5f');
      MP_CHECK(!l.loadFromXmlString(blob, "Haverhill.Organ.Hauptwerk.hbx", o, m, d),
               "an encrypted definition does not load");
      MP_CHECK(!d.errors.empty() && d.errors.front().find("encrypted") != std::string::npos,
               "the reason names the encryption: " + (d.errors.empty() ? std::string("none") : d.errors.front()));
    }
  }
};
static EncryptedDetectionTest g_encrypted;

class FixtureCorpusTest final : public mp::test::Test {
public:
  FixtureCorpusTest()
    : Test("functional.fixtures.corpus", Category::Functional) {}
  void run() override {
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
               "minimal full ODF fixture must load");
      MP_CHECK(m.odfType == mp::OdfType::Full, "minimal fixture = Full type");
    }
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(loadFixture("minimal.CustomOrgan_Hauptwerk_xml", m, d),
               "minimal CODM fixture must load");
      MP_CHECK(m.odfType == mp::OdfType::Codm, "CODM fixture = Codm type");
    }
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(loadFixture("edge.unknown-tables.Organ_Hauptwerk_xml", m, d),
               "unknown tables must load with warnings (ADR-002)");
      MP_CHECK(m.odfType == mp::OdfType::Full, "edge fixture = Full type");
    }
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(loadFixture("edge.encrypted.Organ_Hauptwerk_xml", m, d),
               "encrypted fixture must load with report (ADR-003)");
      MP_CHECK(m.hasEncryptedSamples, "encrypted fixture sets flag");
    }
    {
      mp::OrganModel m;
      mp::OdfDiagnostics d;
      MP_CHECK(loadFixture("edge.dangling-ids.Organ_Hauptwerk_xml", m, d),
               "dangling IDs must load + report until link phase (M1.3)");
      MP_CHECK(m.odfType == mp::OdfType::Full, "dangling fixture = Full type");
    }
  }
};
static FixtureCorpusTest g_fixtures;

class CodmCodesTest final : public mp::test::Test {
public:
  CodmCodesTest() : Test("functional.codm.codes", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::codm::captureDivisionForStopCode(2001) == 0,
             "20xx stop code -> division 0 (Pedal)");
    MP_CHECK(mp::codm::captureDivisionForStopCode(2300) == 3,
             "23xx stop code -> division 3");
    MP_CHECK(mp::codm::captureDivisionForStopCode(9999) == -1,
             "unmapped code must return -1 for triage");
    MP_CHECK(mp::codm::captureDivisionForCouplerCode(10000) == -2,
             "custom coupler -> full-ODF path marker");
  }
};
static CodmCodesTest g_codm;

class CodmDefaultsTest final : public mp::test::Test {
public:
  CodmDefaultsTest() : Test("functional.codm.defaults", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (int i = 0; i < 8; ++i) {
      mp::Division div;
      div.divisionId = i;
      div.manualNumber = i;
      div.name = "Div" + std::to_string(i);
      m.divisions.emplace(i, std::move(div));
    }
    mp::OdfDiagnostics d;
    mp::codm::applyCodmDefaults(m, d);
    // Setter + General Cancel + 20 generals + 20 divisionals per division.
    const size_t expected =
        2 + static_cast<size_t>(mp::codm::kNumGenerals) +
        8 * static_cast<size_t>(mp::codm::kNumDivisionalsPerDivision);
    MP_CHECK(m.combinations.size() == expected,
             "CODM defaults build setter + cancel + generals + divisionals");
    MP_CHECK(!d.warnings.empty(),
             "more than 7 standard divisions must warn");

    // Re-running must be idempotent: author-declared combinations always win.
    const size_t before = m.combinations.size();
    mp::codm::applyCodmDefaults(m, d);
    MP_CHECK(m.combinations.size() == before,
             "applyCodmDefaults is idempotent");

    // Jamb cap: one stop past the per-division limit must be reported.
    mp::OrganModel jam;
    mp::Division only;
    only.divisionId = 1000;
    only.name = "Great";
    jam.divisions.emplace(only.divisionId, only);
    for (int i = 0; i < mp::codm::kMaxJambPerDivision + 1; ++i) {
      mp::Stop st;
      st.stopId = 3000 + i;
      st.divisionId = 1000;
      jam.stops.emplace(st.stopId, std::move(st));
    }
    mp::OdfDiagnostics jd;
    mp::codm::applyCodmDefaults(jam, jd);
    MP_CHECK(!jd.jambOverflows.empty(), "jamb cap overflow is reported");
  }
};
static CodmDefaultsTest g_codmDefaults;

// The temperament tables are derived from fifth-chain definitions
// (build-scripts/gen-temperaments.py), so this test checks the musical
// invariants those definitions imply rather than re-listing the numbers:
// a wrong table breaks an interval, not just a digit.
class TemperamentLibraryTest final : public mp::test::Test {
public:
  TemperamentLibraryTest()
    : Test("functional.temperament.library", Category::Functional) {}

  // Width in cents of an interval of `semitones` starting on pitch class
  // `root`. Intervals wrap the octave (F#-C# runs past C), so the upper note
  // is taken mod 12 and the nominal width is added back.
  static double interval(const mp::Temperament& t, int root, int semitones) {
    const size_t lo = static_cast<size_t>(((root % 12) + 12) % 12);
    const size_t hi = static_cast<size_t>(((root + semitones) % 12 + 12) % 12);
    return 100.0 * semitones + t.centsOffset12[hi] - t.centsOffset12[lo];
  }
  static double majorThird(const mp::Temperament& t, int root) {
    return interval(t, root, 4);
  }
  static double fifth(const mp::Temperament& t, int root) {
    return interval(t, root, 7);
  }

  void run() override {
    const auto& lib = mp::temperamentLibrary();
    MP_CHECK(lib.size() >= 8, "the built-in library carries the historical set");
    for (const auto& t : lib) {
      MP_CHECK(t.centsOffset12.size() == 12,
               "every temperament has 12 offsets");
      MP_CHECK(std::fabs(t.centsOffset12[0]) < 1e-9,
               "every temperament is anchored on C");
      for (double c : t.centsOffset12)
        MP_CHECK(std::fabs(c) < 60.0, "no offset exceeds half a semitone");
    }

    // Lookup is case-insensitive and rejects what it does not know.
    MP_CHECK(mp::findTemperament("equal") != nullptr, "lookup is case-insensitive");
    MP_CHECK(mp::findTemperament("VALLOTTI") != nullptr, "lookup ignores case");
    MP_CHECK(mp::findTemperament("Nonesuch 1723") == nullptr,
             "an unknown temperament name returns nullptr");

    const auto* equal = mp::findTemperament("Equal");
    MP_CHECK(equal != nullptr, "Equal is present");
    for (double c : equal->centsOffset12)
      MP_CHECK(std::fabs(c) < 1e-9, "Equal is 12-TET exactly");

    // Quarter-comma meantone is defined by its pure major thirds: C-E must be
    // the just 5:4 (386.31 cents), not the 400 cents of equal temperament.
    const auto* meantone = mp::findTemperament("Meantone 1/4 comma");
    MP_CHECK(meantone != nullptr, "quarter-comma meantone is present");
    MP_CHECK(std::fabs(majorThird(*meantone, 0) - 386.314) < 0.01,
             "quarter-comma meantone has a pure major third on C");
    MP_CHECK(std::fabs(majorThird(*meantone, 5) - 386.314) < 0.01,
             "quarter-comma meantone has a pure major third on F");
    MP_CHECK(std::fabs(majorThird(*meantone, 9) - 386.314) < 0.01,
             "quarter-comma meantone has a pure major third on A");

    // Pythagorean is defined by its pure fifths: C-G is the just 3:2.
    const auto* pyth = mp::findTemperament("Pythagorean");
    MP_CHECK(pyth != nullptr, "Pythagorean is present");
    int pureFifths = 0;
    for (int root = 0; root < 12; ++root)
      if (std::fabs(fifth(*pyth, root) - 701.955) < 0.01) ++pureFifths;
    MP_CHECK(pureFifths == 11,
             "Pythagorean has 11 pure fifths and one wolf");
    MP_CHECK(std::fabs(fifth(*pyth, 8) - 701.955) > 20.0,
             "the Pythagorean wolf sits on G#-Eb");

    // Werckmeister III and Vallotti are well temperaments: every key is
    // playable, so no major third may be worse than the Pythagorean ditone.
    for (const char* name : {"Werckmeister III", "Vallotti", "Young II",
                             "Kirnberger III"}) {
      const auto* wt = mp::findTemperament(name);
      MP_CHECK(wt != nullptr, "well temperament present in the library");
      for (int root = 0; root < 12; ++root) {
        MP_CHECK(majorThird(*wt, root) > 380.0 && majorThird(*wt, root) < 412.0,
                 "a well temperament keeps every major third usable");
        MP_CHECK(fifth(*wt, root) > 690.0 && fifth(*wt, root) < 706.0,
                 "a well temperament has no wolf fifth");
      }
    }

    // Vallotti tempers the six natural fifths and leaves the rest pure, so
    // C-G is narrow while its remote counterpart F#-C# is not.
    const auto* vallotti = mp::findTemperament("Vallotti");
    MP_CHECK(vallotti != nullptr, "Vallotti is present");
    MP_CHECK(std::fabs(fifth(*vallotti, 0) - (701.955 - 23.460 / 6.0)) < 0.01,
             "Vallotti narrows C-G by a sixth of a Pythagorean comma");
    MP_CHECK(std::fabs(fifth(*vallotti, 6) - 701.955) < 0.01,
             "Vallotti leaves the remote F#-C# fifth pure");
    int narrowed = 0;
    for (int root = 0; root < 12; ++root)
      if (fifth(*vallotti, root) < 700.0) ++narrowed;
    MP_CHECK(narrowed == 6, "Vallotti tempers exactly six fifths");

    // A library temperament must flow through the pitch solver unchanged.
    const double e = mp::pipeTargetHz(64, 8, 440.0, 0.0, *meantone, 0);
    const double eEqual = mp::pipeTargetHz(64, 8, 440.0, 0.0, *equal, 0);
    MP_CHECK(std::fabs(mp::centsBetween(e, eEqual) -
                       meantone->centsOffset12[4]) < 1e-6,
             "the solver applies the temperament offset of the sounding note");
  }
};
static TemperamentLibraryTest g_tempLibrary;

// M2.3/M2.4: expression hardware — swell boxes, tremulants, continuous
// controls and their linkages, plus noise ranks. The fixture deliberately
// carries one instance of each fault the roadmap's validator queries name, so
// this test checks both that the good rows parse and that the bad rows are
// caught rather than silently accepted.
// M2.4 runtime: continuous-control positions and the linkages between them.
// This is what a swell shoe actually does between MIDI and the enclosure DSP,
// so it is checked against the expression fixture rather than a toy model.
// M2.2: the ODF Temperament table. An organ that declares a tuning we cannot
// resolve must SAY so — falling back to equal temperament silently would
// retune the instrument behind the player's back, and it would sound fine,
// which is exactly why it needs catching at load.
// ------------------------------------------------- M2: the voice engine
//
// These tests render actual audio through the engine with a synthesised
// sample, so they check what comes out of the mixer rather than merely that
// the code runs. A silent engine is the failure mode that matters here.

// A file that ends on its loop's last frame, played a little off its own
// pitch, as most pipes are: the interpolation at each wrap reached past the
// end and read silence, and every wrap clicked (St David's rear samples, and
// the CI's test organ). And the engine's clock: blocks counted by the caller
// were counted again by render(), so every hold and rest time read double.
class LoopSeamAndClockTest final : public mp::test::Test {
public:
  LoopSeamAndClockTest() : Test("functional.voice.loop-seam-and-clock", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    // 480 Hz at 48 kHz: 100 frames a cycle, so a loop of 24 cycles from the
    // middle to the last frame is seamless in the file itself.
    fx.attack = voicetest::makeTone(480.0, 48000.0, 4800);
    MP_CHECK(fx.attack.loopEnd == fx.attack.numFrames, "the loop ends on the file's last frame");

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 256, 1);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart s;
    s.pipe = &fx.pipe;
    s.layer = &fx.pipe.layers[0];
    s.attackIndex = 0;
    s.velocity = 100;
    s.ratio = 1.0123;  // a fractional cursor at every wrap
    s.gain = 1.0f;
    MP_CHECK(eng.startVoice(s, 1) >= 0, "the pipe sounds");

    // A second and a half: about fifteen wraps after the first pass.
    std::vector<float> all;
    std::vector<float> buf(256, 0.0f);
    float* out[1] = {buf.data()};
    for (int b = 0; b < 48000 * 3 / 2 / 256; ++b) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.beginBlock(256);
      eng.render(out, 1, 256);
      all.insert(all.end(), buf.begin(), buf.end());
    }
    // A sine's second difference is bounded by (2 pi f / sr)^2 times its
    // level; a wrap that reads silence jumps by the whole level.
    const double bound = std::pow(2.0 * 3.141592653589793 * 480.0 * 1.0123 / 48000.0, 2);
    double worst = 0.0;
    for (size_t i = 2400; i + 2 < all.size(); ++i)
      worst = std::max(worst, std::abs(static_cast<double>(all[i + 2]) - 2.0 * all[i + 1] + all[i]));
    MP_CHECK(worst < 3.0 * bound, "no wrap reads past the loop's end");

    // One second after the key, counted by beginBlock alone.
    eng.noteOff(1, mp::NoteRelease{});
    for (int b = 0; b < 48000 / 256; ++b) {
      eng.beginBlock(256);
      eng.render(out, 1, 256);
    }
    const int64_t ms = eng.msSincePipeClosed(fx.pipe.pipeId);
    MP_CHECK(ms >= 990 && ms <= 1010, "a second of blocks is a second on the engine's clock");
  }
};

// The program couplers: the ones the player draws, between the manuals at
// 16', 8' and 4'. They do not chain, they do not reach past the end of the
// compass, and a pipe already sounding is not sounded twice.
class ProgramCouplerTest final : public mp::test::Test {
public:
  ProgramCouplerTest()
      : Test("functional.control.program-couplers", Category::Functional) {}
  void run() override {
    // Three manuals: the Pedal (1), the Great (2) and the Swell (3).
    mp::OrganModel m;
    for (int d = 1; d <= 3; ++d) {
      mp::Division div;
      div.divisionId = d;
      div.name = d == 1 ? "Pedal" : (d == 2 ? "Great" : "Swell");
      m.divisions[d] = div;
    }
    for (int k = 1; k <= 3; ++k) {
      mp::Keyboard kb;
      kb.keyboardId = k;
      kb.assignmentCode = k;
      kb.primaryDivisionHint = k;
      kb.numKeys = k == 1 ? 32 : 61;
      kb.firstMidiNote = 36;
      m.keyboards[k] = kb;
    }
    // Each manual sounds its own division.
    for (int k = 1; k <= 3; ++k) {
      mp::KeyAction a;
      a.sourceKeyboard = k;
      a.destIsKeyboard = false;
      a.destDivision = k;
      a.actionType = 1;
      m.keyActions.push_back(a);
    }
    // The organ's own couplers: the Swell to the Great, while switch 500 is
    // drawn, and the Swell to the Pedal, while switch 501 is.
    {
      mp::KeyAction a;
      a.sourceKeyboard = 2;
      a.destIsKeyboard = false;
      a.destDivision = 3;
      a.conditionSwitchId = 500;
      a.actionType = 1;
      m.keyActions.push_back(a);
    }
    {
      mp::KeyAction a;
      a.sourceKeyboard = 3;
      a.destIsKeyboard = false;
      a.destDivision = 1;
      a.conditionSwitchId = 501;
      a.actionType = 1;
      m.keyActions.push_back(a);
    }

    mp::CouplerMatrix flow;
    flow.reset(m);
    // The program couplers the player may draw: the Swell to the Great at
    // 8' and 4', and the Great to the Swell at 8'.
    std::vector<mp::CouplerMatrix::ProgramCoupler> program;
    program.push_back({600, 2, 3, 0});   // Swell to Great 8'
    program.push_back({601, 2, 3, 12});  // Swell to Great 4'
    program.push_back({602, 3, 2, 0});   // Great to Swell 8'
    flow.setProgramCouplers(program);

    const auto reaches = [](const std::vector<mp::ExpandedNote>& v, int div,
                            int note) {
      for (const auto& n : v)
        if (n.divisionId == div && n.midiNote == note) return true;
      return false;
    };

    const std::unordered_set<mp::Id> nothing;
    auto great = flow.expand(2, 60, 1.0f, nothing);
    MP_CHECK(great.size() == 1 && reaches(great, 2, 60),
             "with no program coupler drawn, a key sounds its own division only");

    // The Swell to the Great at 8': a Great key sounds the Swell as well.
    auto at8 = flow.expand(2, 60, 1.0f, {600});
    MP_CHECK(at8.size() == 2 && reaches(at8, 2, 60) && reaches(at8, 3, 60),
             "drawing the program coupler at 8' adds the other division");

    // The same at 4': the Swell an octave up.
    auto at4 = flow.expand(2, 60, 1.0f, {601});
    MP_CHECK(at4.size() == 2 && reaches(at4, 2, 60) && reaches(at4, 3, 72),
             "at 4' the other division sounds an octave up");

    // The other way round: a Swell key sounds the Great.
    auto back = flow.expand(3, 60, 1.0f, {602});
    MP_CHECK(back.size() == 2 && reaches(back, 3, 60) && reaches(back, 2, 60),
             "and the coupler works the other way round as well");

    // No chaining: a program coupler does not reach through the organ's own
    // couplers. The program coupler brings the Swell to the Great at 4', and
    // the Swell is coupled to the Pedal: the Pedal must stay silent.
    auto chained = flow.expand(2, 60, 1.0f, {501, 601});
    MP_CHECK(chained.size() == 2 && reaches(chained, 2, 60) && reaches(chained, 3, 72),
             "a program coupler brings the other division and nothing more");
    MP_CHECK(!reaches(chained, 1, 60),
             "and it does not chain through the organ's own couplers");

    // The organ's own couplers are untouched by the program ones.
    auto own = flow.expand(3, 60, 1.0f, {501});
    MP_CHECK(own.size() == 2 && reaches(own, 3, 60) && reaches(own, 1, 60),
             "the organ's own coupler still works as it did");

    // A pipe already sounding is not sounded twice: the program coupler and
    // the organ's own one, both at 8'.
    auto twice = flow.expand(2, 60, 1.0f, {500, 600});
    MP_CHECK(twice.size() == 2 && reaches(twice, 2, 60) && reaches(twice, 3, 60),
             "the organ's own coupler and the program one sound the pipe once");

    // The top of the compass: a 4' coupler has nowhere to go and the key
    // simply does not sound there.
    auto top = flow.expand(2, 127, 1.0f, {601});
    MP_CHECK(top.size() == 1 && reaches(top, 2, 127),
             "a coupler past the end of the compass sounds nothing, and no error");
  }
};
static ProgramCouplerTest g_programCoupler;

// Program couplers on an organ whose keyboards name no division and reach
// their own through a key action each, as Cracow's do (#1156).
class ProgramCouplerUnhintedTest final : public mp::test::Test {
public:
  ProgramCouplerUnhintedTest()
      : Test("functional.control.program-couplers-unhinted", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    for (int d = 1; d <= 3; ++d) {
      mp::Division div;
      div.divisionId = d;
      div.name = d == 1 ? "Ped" : (d == 2 ? "I Man" : "II Man");
      m.divisions[d] = div;
    }
    for (int k = 1; k <= 3; ++k) {
      mp::Keyboard kb;
      kb.keyboardId = k;
      kb.assignmentCode = k;
      kb.numKeys = k == 1 ? 32 : 61;
      kb.firstMidiNote = 36;
      m.keyboards[k] = kb;
      mp::KeyAction a;
      a.sourceKeyboard = k;
      a.destIsKeyboard = false;
      a.destDivision = k;
      a.actionType = 1;
      m.keyActions.push_back(a);
    }
    // The organ's own coupler: II Man onto I Man while switch 500 is drawn.
    {
      mp::KeyAction a;
      a.sourceKeyboard = 2;
      a.destIsKeyboard = false;
      a.destDivision = 3;
      a.conditionSwitchId = 500;
      a.actionType = 1;
      m.keyActions.push_back(a);
    }

    mp::CouplerMatrix flow;
    flow.reset(m);
    MP_CHECK(flow.primaryDivisionFor(2) == 2 && flow.primaryDivisionFor(1) == 1,
             "each keyboard's division is the one its key action reaches");
    flow.setProgramCouplers({{600, 2, 3, 0}, {601, 1, 2, 0}, {602, 2, 3, 12}});

    const auto reaches = [](const std::vector<mp::ExpandedNote>& v, int div, int note) {
      for (const auto& n : v)
        if (n.divisionId == div && n.midiNote == note) return true;
      return false;
    };
    const std::unordered_set<mp::Id> nothing;
    const auto alone = flow.expand(2, 60, 1.0f, nothing);
    MP_CHECK(alone.size() == 1 && reaches(alone, 2, 60),
             "with no program coupler drawn, a key sounds its own division only");
    const auto at8 = flow.expand(2, 60, 1.0f, {600});
    MP_CHECK(at8.size() == 2 && reaches(at8, 2, 60) && reaches(at8, 3, 60),
             "II Man to I Man 8' sounds II Man from an I Man key");
    const auto pedal = flow.expand(1, 48, 1.0f, {601});
    MP_CHECK(pedal.size() == 2 && reaches(pedal, 1, 48) && reaches(pedal, 2, 48),
             "I Man to Ped 8' sounds I Man from a pedal key");
    const auto at4 = flow.expand(2, 60, 1.0f, {602});
    MP_CHECK(at4.size() == 2 && reaches(at4, 3, 72), "at 4' an octave up");
    const auto own = flow.expand(2, 60, 1.0f, {500});
    MP_CHECK(own.size() == 2 && reaches(own, 3, 60), "the organ's own coupler works as it did");
  }
};
static ProgramCouplerUnhintedTest g_programCouplerUnhinted;

// Panic's last word (#276): every voice still sounding is released, whatever
// note it belongs to, a note whose note-off never came included.
class ReleaseAllTest final : public mp::test::Test {
public:
  ReleaseAllTest() : Test("functional.voice.release-all", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    fx.attack = voicetest::makeTone(480.0, 48000.0, 4800);
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 256, 1);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart s;
    s.pipe = &fx.pipe;
    s.layer = &fx.pipe.layers[0];
    s.attackIndex = 0;
    s.velocity = 100;
    s.ratio = 1.0;
    s.gain = 1.0f;
    MP_CHECK(eng.startVoice(s, 7) >= 0 && eng.startVoice(s, 8) >= 0, "two notes sound");
    // Note 9 is held by a drawn switch, as a motor noise is.
    MP_CHECK(eng.startVoice(s, 9) >= 0, "and a note a switch holds");
    std::vector<float> buf(256, 0.0f);
    float* out[1] = {buf.data()};
    auto level = [&]() {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.beginBlock(256);
      eng.render(out, 1, 256);
      float peak = 0.0f;
      for (float v : buf) peak = std::max(peak, std::abs(v));
      return peak;
    };
    for (int b = 0; b < 20; ++b) level();
    MP_CHECK(level() > 0.01f, "held, they sound");
    eng.releaseAll([](uint64_t id) { return id == 9; });
    for (int b = 0; b < 48000 * 2 / 256; ++b) level();
    MP_CHECK(eng.activeVoiceCount() == 1, "released, the two keys fall silent; the switch's note sounds on");
    eng.releaseAll();
    float last = 1.0f;
    for (int b = 0; b < 48000 * 2 / 256; ++b) last = level();
    MP_CHECK(last < 1e-4f, "with nothing kept, everything falls silent");
    MP_CHECK(eng.activeVoiceCount() == 0, "and no voice is left");
  }
};
static ReleaseAllTest g_releaseAll;
static LoopSeamAndClockTest g_loopSeamAndClock;

// The table of pipe closing times is fixed: the last 30000 of 100000 distinct
// pipes stay found with their own time, and an unknown pipe reads as never
// closed.
class PipeClosedTableTest final : public mp::test::Test {
public:
  PipeClosedTableTest() : Test("functional.voice.pipe-closed-table", Category::Functional) {}
  void run() override {
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 256, 1);
    constexpr int kPipes = 100000;
    for (int id = 1; id <= kPipes; ++id) eng.recordPipeClosed(id, id);
    int found = 0, wrong = 0;
    for (int id = kPipes - 29999; id <= kPipes; ++id) {
      int64_t at = -1;
      if (eng.findPipeClosed(id, at)) {
        ++found;
        if (at != id) ++wrong;
      }
    }
    MP_CHECK(found == 30000, "the last 30000 pipes are found");
    MP_CHECK(wrong == 0, "each keeps its own closing time");
    int64_t at = 0;
    MP_CHECK(!eng.findPipeClosed(kPipes + 5, at), "a pipe never released is not found");
    MP_CHECK(eng.msSincePipeClosed(kPipes + 5) == INT64_MAX, "and reads as never closed");
    eng.recordPipeClosed(kPipes, 7 + kPipes);
    MP_CHECK(eng.findPipeClosed(kPipes, at) && at == 7 + kPipes, "a pipe released again takes the later time");
    // The next organ has pipes of the same numbers.
    eng.reset();
    MP_CHECK(eng.msSincePipeClosed(kPipes) == INT64_MAX, "an organ loaded after it begins with none");
  }
};
static PipeClosedTableTest g_pipeClosedTable;

// FixedKeyMap: entries come and go in any order, and the lookups stay right.
class FixedKeyMapTest final : public mp::test::Test {
public:
  FixedKeyMapTest() : Test("functional.memory.fixed-key-map", Category::Functional) {}
  void run() override {
    mp::FixedKeyMap<int> m;
    m.reset(4096);
    MP_CHECK(m.empty() && m.find(5) == m.end(), "a new map is empty");
    // Keys that crowd the same places: multiples of a large power of two.
    for (int i = 0; i < 3000; ++i) MP_CHECK(m.set(i * 65536 + (i & 255), i), "a key is added");
    MP_CHECK(m.size() == 3000, "3000 keys held");
    for (int i = 0; i < 3000; i += 2) {
      const auto it = m.find(i * 65536 + (i & 255));
      MP_CHECK(it != m.end() && it->second == i, "the key is found");
      m.erase(it);
    }
    int wrong = 0;
    for (int i = 0; i < 3000; ++i) {
      const auto it = m.find(i * 65536 + (i & 255));
      const bool there = it != m.end();
      if (there != (i % 2 == 1) || (there && it->second != i)) ++wrong;
    }
    MP_CHECK(wrong == 0 && m.size() == 1500, "after taking out every other key the rest are found, the others gone");
    size_t walked = 0;
    for (const auto& [key, value] : m) {
      (void)key;
      walked += value % 2 == 1 ? 1 : 0;
    }
    MP_CHECK(walked == 1500, "a walk reaches every entry once");
    MP_CHECK(m.set(7, 70) && m.set(7, 71) && m.find(7)->second == 71 && m.size() == 1501,
             "a key set twice holds one entry");
    m.clear();
    MP_CHECK(m.empty() && m.find(7) == m.end(), "clear empties it");
    mp::FixedKeyMap<int> tiny;
    tiny.reset(2);
    MP_CHECK(tiny.set(1, 1) && tiny.set(2, 2) && !tiny.set(3, 3), "a full map refuses a new key");
  }
};
static FixedKeyMapTest g_fixedKeyMap;

// The vector runs (SimdRun) against the per-frame path: the same notes, held
// and released, in every storage format, mono and stereo, rendered both ways.
// The answer is the same to the last bit: the engine's files are built
// without fused multiply-adds (mp_sampler/CMakeLists.txt), which is what lets
// ARM match too.
class VoiceSimdRunTest final : public mp::test::Test {
public:
  VoiceSimdRunTest() : Test("functional.voice.simd-runs", Category::Functional) {}

  static void toInt16(mp::SampleBuffer& b) {
    b.pcm16.resize(b.frames.size());
    for (size_t i = 0; i < b.frames.size(); ++i)
      b.pcm16[i] = static_cast<int16_t>(std::lround(b.frames[i] * 32767.0f));
    b.pcmScale = 1.0f / 32767.0f;
    b.frames.clear();
  }
  static void toInt24(mp::SampleBuffer& b) {
    b.pcm24.resize(b.frames.size());
    for (size_t i = 0; i < b.frames.size(); ++i) {
      const int v = static_cast<int>(std::lround(b.frames[i] * 8388607.0f));
      b.pcm24[i].b[0] = static_cast<unsigned char>(v & 0xff);
      b.pcm24[i].b[1] = static_cast<unsigned char>((v >> 8) & 0xff);
      b.pcm24[i].b[2] = static_cast<unsigned char>((v >> 16) & 0xff);
    }
    b.pcmScale = 1.0f / 8388607.0f;
    b.frames.clear();
  }
  // Twenty bits a sample, packed two to five bytes. Quantised against the
  // buffer's own peak, as the loader does.
  static void toInt20(mp::SampleBuffer& b) {
    float peak = 0.0f;
    for (float v : b.frames) peak = std::max(peak, std::fabs(v));
    constexpr float full = 524287.0f;
    b.pcmScale = peak > 0.0f ? peak / full : 1.0f;
    const float toCounts = peak > 0.0f ? full / peak : 0.0f;
    b.pcm20.assign(mp::pcm20Bytes(b.frames.size()), mp::Pcm20{});
    for (size_t i = 0; i < b.frames.size(); ++i) {
      const int v = static_cast<int>(std::lround(b.frames[i] * toCounts));
      mp::pcm20Put(b.pcm20.data(), i, static_cast<int32_t>(
                                         std::clamp(v, -524288, 524287)));
    }
    b.frames.clear();
  }

  // Each channel at its own level, so a run that mixed them up would show.
  static void spreadChannels(mp::SampleBuffer& b) {
    for (int64_t i = 0; i < b.numFrames; ++i)
      for (int c = 1; c < b.numChannels; ++c)
        b.frames[static_cast<size_t>(i * b.numChannels + c)] *= 1.0f - 0.2f * static_cast<float>(c);
  }

  // Whether the frames between two of a sample's are made from eight of them.
  inline static bool eight_ = false;

  // Eight notes held, then released, rendered to stereo. The ratios run from
  // an octave down to an octave up, and the tone is short beside the render,
  // so every note goes round its loop many times.
  static std::vector<float> render(mp::VoiceEngine& eng, voicetest::Fixture& fx, mp::simd::Isa isa,
                                   const mp::VoiceEngine::TremMod* trem = nullptr,
                                   double loopFadeMs = 0.0) {
    eng.prepare(48000.0, 32, 2);
    eng.setSimdIsa(isa);
    eng.setEightTaps(eight_);
    eng.setSampleProvider(fx.provider());
    if (trem != nullptr) eng.setTremMods(trem, 1);
    const double ratios[8] = {0.5, 0.75, 0.97, 1.0, 1.003, 1.26, 1.5, 2.0};
    for (int n = 0; n < 8; ++n) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.velocity = 80;
      st.ratio = ratios[n];
      st.gain = 0.1f;
      st.loopCrossfadeMs = loopFadeMs;
      if (trem != nullptr) {
        st.tremIndex = 0;
        st.tremAmpDepth = 0.2f;
        st.tremPitchDepth = 0.3;
      }
      eng.startVoice(st, static_cast<uint64_t>(n + 1));
    }
    std::vector<float> all, l(256), r(256);
    float* out[2] = {l.data(), r.data()};
    for (int b = 0; b < 240; ++b) {
      if (b == 180)
        for (int n = 0; n < 8; ++n) eng.noteOff(static_cast<uint64_t>(n + 1), mp::NoteRelease{});
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, 256);
      all.insert(all.end(), l.begin(), l.end());
      all.insert(all.end(), r.begin(), r.end());
    }
    return all;
  }

  void run() override {
    const auto units = mp::simd::available();
    for (const auto isa : units) std::printf("        vector unit: %s\n", mp::simd::isaName(isa));
    if (units.empty()) return;  // nothing to compare against

    const char* formats[] = {"float", "16-bit", "24-bit", "20-bit"};
    for (const auto isa : units)
      for (int kind = 0; kind < 8; ++kind)
        for (int channels = 1; channels <= (kind < 4 ? 4 : 2); ++channels) {
          const int format = kind % 4;
          eight_ = kind >= 4;
          voicetest::Fixture fx;
          fx.attack = voicetest::makeTone(440.0, 48000.0, 6000, channels);
          fx.release = voicetest::makeTone(220.0, 48000.0, 12000, channels, false);
          spreadChannels(fx.attack);
          spreadChannels(fx.release);
          if (format == 1) { toInt16(fx.attack); toInt16(fx.release); }
          if (format == 2) { toInt24(fx.attack); toInt24(fx.release); }
          if (format == 3) { toInt20(fx.attack); toInt20(fx.release); }

          mp::VoiceEngine plain, fast;
          const std::vector<float> a = render(plain, fx, mp::simd::Isa::None);
          const std::vector<float> b = render(fast, fx, isa);

          // The same again with the crossfade a release names (28 ms is what
          // Nancy authors): the tail fading in over the attack fading out is
          // two straight runs, and gives the same samples as frame by frame.
          fx.pipe.layers[0].releases[0].releaseCrossfadeMs = 28.0;
          mp::VoiceEngine plainFade, fastFade;
          const std::vector<float> af = render(plainFade, fx, mp::simd::Isa::None);
          const std::vector<float> bf = render(fastFade, fx, isa);
          double worstFade = 0.0, apart = 0.0;
          for (size_t i = 0; i < af.size() && i < bf.size(); ++i) {
            worstFade = std::max(worstFade, static_cast<double>(std::abs(af[i] - bf[i])));
            apart = std::max(apart, static_cast<double>(std::abs(af[i] - a[i])));
          }

          // And under a tremulant in motion: its swing crosses every block,
          // level and pitch together, and the runs are given both frame by
          // frame.
          mp::VoiceEngine::TremMod swing;
          swing.ampStart = -0.5f;
          swing.ampStep = 1.0f / 256.0f;
          swing.pitchStart = -0.5;
          swing.pitchStep = 1.0 / 256.0;
          mp::VoiceEngine plainTrem, fastTrem;
          const std::vector<float> at = render(plainTrem, fx, mp::simd::Isa::None, &swing);
          const std::vector<float> bt = render(fastTrem, fx, isa, &swing);
          double worstTrem = 0.0, tremApart = 0.0;
          for (size_t i = 0; i < at.size() && i < bt.size(); ++i) {
            worstTrem = std::max(worstTrem, static_cast<double>(std::abs(at[i] - bt[i])));
            tremApart = std::max(tremApart, static_cast<double>(std::abs(at[i] - af[i])));
          }

          // And a loop's fade on every pass, steady and under the tremulant.
          // The side a loop earlier keeps a cursor of its own, whose rounding
          // can differ from the per-frame path's in the last bit of a position.
          mp::VoiceEngine plainLoop, fastLoop, plainLoopTrem, fastLoopTrem;
          const std::vector<float> al = render(plainLoop, fx, mp::simd::Isa::None, nullptr, 20.0);
          const std::vector<float> bl = render(fastLoop, fx, isa, nullptr, 20.0);
          const std::vector<float> alt = render(plainLoopTrem, fx, mp::simd::Isa::None, &swing, 20.0);
          const std::vector<float> blt = render(fastLoopTrem, fx, isa, &swing, 20.0);
          double worstLoop = 0.0, loopApart = 0.0;
          for (size_t i = 0; i < al.size() && i < bl.size(); ++i) {
            worstLoop = std::max(worstLoop, static_cast<double>(std::abs(al[i] - bl[i])));
            worstLoop = std::max(worstLoop, static_cast<double>(std::abs(alt[i] - blt[i])));
            loopApart = std::max(loopApart, static_cast<double>(std::abs(al[i] - af[i])));
          }

          double worst = 0.0, level = 0.0;
          for (size_t i = 0; i < a.size() && i < b.size(); ++i) {
            worst = std::max(worst, static_cast<double>(std::abs(a[i] - b[i])));
            level = std::max(level, static_cast<double>(std::abs(a[i])));
          }
          const std::string what = std::string(mp::simd::isaName(isa)) + " " + formats[format] +
                                   " " + std::to_string(channels) + "ch" + (eight_ ? ", eight taps" : "");
          MP_CHECK(loopApart > 0.01, what + ": the loop's fade changes the sound");
          MP_CHECK(worstLoop < 1e-5, what + ": the same loop fade either way (worst difference " +
                                         std::to_string(worstLoop) + ")");
          if (mp::simd::runSupports(isa, channels))
            MP_CHECK(fastLoop.simdFrames() + 8000 > fastFade.simdFrames() &&
                         fastLoopTrem.simdFrames() + 8000 > fastTrem.simdFrames(),
                     what + ": a loop's fade goes to the vector code (" +
                         std::to_string(fastLoop.simdFrames()) + " frames against " +
                         std::to_string(fastFade.simdFrames()) + " without one)");
          MP_CHECK(plain.simdFrames() == 0, what + ": switched off, the vector code never runs");
          if (mp::simd::runSupports(isa, channels))
            MP_CHECK(fast.simdFrames() > 100000,
                     what + ": held and released notes go to the vector code (" +
                         std::to_string(fast.simdFrames()) + " frames)");
          else
            MP_CHECK(fast.simdFrames() == 0, what + ": a layout this unit does not take stays per frame");
          MP_CHECK(level > 0.05, what + ": the notes sound");
          MP_CHECK(apart > 0.01, what + ": the crossfade changes the release");
          // Eight voices, 1344 frames of crossfade each: nearly all of them
          // now go to the vector code, as the frames without a crossfade do.
          if (mp::simd::runSupports(isa, channels) && channels <= 2)
            MP_CHECK(fastFade.simdFrames() + 2000 > fast.simdFrames(),
                     what + ": a release crossfade goes to the vector code (" +
                         std::to_string(fastFade.simdFrames()) + " frames against " +
                         std::to_string(fast.simdFrames()) + " without one)");
          MP_CHECK(tremApart > 0.01, what + ": the tremulant moves the sound");
          // The release crossfade as well: under the tremulant as many frames
          // go to the vector code as without it, near enough.
          if (mp::simd::runSupports(isa, channels) && channels <= 2)
            MP_CHECK(fastTrem.simdFrames() + 4000 > fastFade.simdFrames(),
                     what + ": a release crossfade under a moving tremulant goes to the vector code (" +
                         std::to_string(fastTrem.simdFrames()) + " frames against " +
                         std::to_string(fastFade.simdFrames()) + " without the tremulant)");
          if (mp::simd::runSupports(isa, channels))
            MP_CHECK(fastTrem.simdFrames() > 100000,
                     what + ": notes under a moving tremulant go to the vector code (" +
                         std::to_string(fastTrem.simdFrames()) + " frames)");
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          MP_CHECK(worstTrem < 1e-6, what + ": the same tremulant within rounding (worst " +
                                         std::to_string(worstTrem) + ")");
#else
          MP_CHECK(worstTrem == 0.0, what + ": the same tremulant either way (worst difference " +
                                         std::to_string(worstTrem) + ")");
#endif
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          MP_CHECK(worstFade < 1e-6, what + ": the same crossfade within rounding (worst " +
                                         std::to_string(worstFade) + ")");
#else
          MP_CHECK(worstFade == 0.0, what + ": the same crossfade either way (worst difference " +
                                         std::to_string(worstFade) + ")");
#endif
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          // GCC may fuse a multiply-add in the per-frame reader on ARM.
          MP_CHECK(worst < 1e-6, what + ": the same output within rounding (worst " +
                                     std::to_string(worst) + ")");
#else
          MP_CHECK(worst == 0.0,
                   what + ": the same output either way (worst difference " + std::to_string(worst) + ")");
#endif

          // A pipe with no release sample: at the note-off the attack fades
          // out over a tenth of a second where it is. That fade goes to the
          // vector code as well, with the same samples.
          fx.pipe.layers[0].releases.clear();
          mp::VoiceEngine plainNone, fastNone;
          const std::vector<float> an = render(plainNone, fx, mp::simd::Isa::None);
          const std::vector<float> bn = render(fastNone, fx, isa);
          double worstNone = 0.0;
          for (size_t i = 0; i < an.size() && i < bn.size(); ++i)
            worstNone = std::max(worstNone, static_cast<double>(std::abs(an[i] - bn[i])));
#if defined(__aarch64__) || defined(__arm__) || defined(_M_ARM64)
          MP_CHECK(worstNone < 1e-6, what + ": the same fade within rounding (worst " +
                                         std::to_string(worstNone) + ")");
#else
          MP_CHECK(worstNone == 0.0, what + ": the same fade either way (worst difference " +
                                         std::to_string(worstNone) + ")");
#endif
          // Eight voices held 180 blocks of 256 frames, less their loop seams,
          // then 5760 frames of fade each. With the fade frame by frame the
          // vector code saw about 333,000 of them; with it, past 368,640.
          if (mp::simd::runSupports(isa, channels))
            MP_CHECK(fastNone.simdFrames() > 8u * 180u * 256u,
                     what + ": the fade of a pipe without a release goes to the vector code (" +
                         std::to_string(fastNone.simdFrames()) + " frames)");
        }
  }
};
static VoiceSimdRunTest g_voiceSimdRuns;

// A release tail ends once it has stayed below the cutoff for a twentieth of
// a second: in a passage on every stop, hundreds of them sound far below
// hearing, each costing what a note costs. With no cutoff it plays out.
class ReleaseCutoffTest final : public mp::test::Test {
public:
  ReleaseCutoffTest() : Test("functional.voice.release-cutoff", Category::Functional) {}
  static mp::SampleBuffer tone(int frames, double decayPerSecond, bool loop) {
    mp::SampleBuffer b;
    b.numChannels = 1;
    b.sampleRate = 48000.0;
    b.numFrames = frames;
    b.frames.resize(static_cast<size_t>(frames));
    for (int i = 0; i < frames; ++i)
      b.frames[static_cast<size_t>(i)] = static_cast<float>(
          0.5 * std::sin(2.0 * 3.141592653589793 * 220.0 * i / 48000.0) *
          std::exp(-decayPerSecond * i / 48000.0));
    if (loop) {
      b.loopStart = 1000;
      b.loopEnd = frames - 1000;
    }
    return b;
  }
  // Frames from the note-off until the voice has ended.
  static int playedAfterRelease(float cutoff) {
    mp::SampleBuffer attack = tone(48000, 0.0, true);
    // Four seconds, falling 60 dB a second: past -80 dB after about 1.3 s.
    mp::SampleBuffer release = tone(192000, 6.9, false);
    mp::Pipe pipe;
    mp::PipeLayer layer;
    mp::AttackSample a;
    a.sample.sampleId = 1;
    layer.attacks.push_back(a);
    mp::ReleaseSample r;
    r.sample.sampleId = 2;
    r.releaseCrossfadeMs = 0.0;
    layer.releases.push_back(r);
    pipe.pipeId = 7;
    pipe.layers.push_back(layer);
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 8, 1, 256);
    eng.setReleaseCutoff(cutoff);
    eng.setSampleProvider([&](mp::Id id) -> const mp::SampleBuffer* {
      return id == 1 ? &attack : id == 2 ? &release : nullptr;
    });
    mp::VoiceStart st;
    st.pipe = &pipe;
    st.layer = &pipe.layers[0];
    eng.startVoice(st, 1);
    std::vector<float> out(256);
    float* planes[1] = {out.data()};
    for (int b = 0; b < 20; ++b) eng.render(planes, 1, 256);
    eng.noteOff(1, mp::NoteRelease{});
    int frames = 0;
    for (int b = 0; b < 2000 && eng.activeVoiceCount() > 0; ++b) {
      eng.render(planes, 1, 256);
      frames += 256;
    }
    return frames;
  }
  void run() override {
    const int never = playedAfterRelease(0.0f);
    const int at80 = playedAfterRelease(1.0e-4f);  // -80 dB
    MP_CHECK(never >= 191000, "with no cutoff the tail plays out (" + std::to_string(never) + " frames)");
    MP_CHECK(at80 > 48000 * 12 / 10 && at80 < 48000 * 16 / 10,
             "at -80 dB it ends a little after it passes -80 dB, about 1.3 s in (" +
                 std::to_string(at80) + " frames)");
  }
};
static ReleaseCutoffTest g_releaseCutoff;

// A stop drawn, or pushed in, while the key is still down.
//
// On a real organ the slider admits wind to a rank the key is already asking
// for: the pipe speaks at once, and stops at once when the stop goes in, with
// the key untouched. Reported by a player as two faults -- a stop drawn mid
// note stayed silent until the note was struck again, and a stop pushed in
// mid note kept sounding.
//
// The engine's half of that is here: a rank added under a note already
// sounding joins that note and is released with it, and one pipe can be let
// go on its own while the rest of the note plays on.
class VoiceStopWhileHeldTest final : public mp::test::Test {
public:
  VoiceStopWhileHeldTest()
    : Test("functional.voice.stop-drawn-while-held", Category::Functional) {}

  // Render until the engine falls quiet, or give up: a voice that never ends
  // must fail the test rather than hang it.
  static int renderUntilIdle(mp::VoiceEngine& eng, int maxBlocks = 200) {
    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};
    for (int i = 0; i < maxBlocks; ++i) {
      if (eng.activeVoiceCount() == 0) return i;
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 512);
    }
    return -1;
  }

  void run() override {
    voicetest::Fixture fx;
    // A second rank at the same key: the stop about to be drawn.
    mp::Pipe second = fx.pipe;
    second.pipeId = 200;

    mp::VoiceEngine eng;
    eng.prepare(48000.0, 64, 1);
    eng.setSampleProvider(fx.provider());

    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};

    mp::VoiceStart drawn;
    drawn.pipe = &fx.pipe;
    drawn.layer = &fx.pipe.layers[0];
    drawn.attackIndex = 0;
    drawn.velocity = 100;
    drawn.ratio = 1.0;
    drawn.gain = 1.0f;

    // A key goes down with one stop drawn.
    const uint64_t note = 7;
    MP_CHECK(eng.startVoice(drawn, note) >= 0, "the drawn stop sounds");
    eng.render(out, 1, 512);
    const double oneStop = voicetest::rms(buf);
    MP_CHECK(oneStop > 0.1, "one stop is audible");
    MP_CHECK(eng.activeVoiceCount() == 1, "one rank is speaking");

    // A second stop is drawn WITHOUT the key moving: same note id, so the
    // note-off still to come will release it with the rest of the note.
    mp::VoiceStart added = drawn;
    added.pipe = &second;
    added.layer = &second.layers[0];
    MP_CHECK(eng.startVoice(added, note) >= 0,
             "a stop drawn under a held key starts speaking at once");
    MP_CHECK(eng.activeVoiceCount() == 2, "both ranks are now speaking");

    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512);
    MP_CHECK(voicetest::rms(buf) > oneStop,
             "the organ is louder for the stop just drawn");

    // That stop is pushed in again, still without the key moving. Only its
    // pipe lets go; the other rank plays on, and the key is still down.
    eng.noteOffPipe(note, 200, mp::NoteRelease{});
    for (int i = 0; i < 40; ++i) {   // past the release sample's own length
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 512);
    }
    MP_CHECK(eng.activeVoiceCount() == 1,
             "the stop pushed in has stopped; the other rank has not");
    std::fill(buf.begin(), buf.end(), 0.0f);
    eng.render(out, 1, 512);
    MP_CHECK(voicetest::rms(buf) > 0.1, "the held note is still sounding");

    // Releasing a pipe the note is not sounding changes nothing.
    eng.noteOffPipe(note, 999, mp::NoteRelease{});
    MP_CHECK(eng.activeVoiceCount() == 1, "an unrelated pipe id is ignored");

    // And the key finally comes up: what is left releases and ends.
    eng.noteOff(note, mp::NoteRelease{});
    MP_CHECK(renderUntilIdle(eng) >= 0, "the note ends when the key is released");

    // One note's stop change must not reach another note holding the same
    // rank -- two keys down, one stop pushed in, the other key unaffected.
    mp::VoiceEngine two;
    two.prepare(48000.0, 64, 1);
    two.setSampleProvider(fx.provider());
    two.startVoice(added, 11);
    two.startVoice(added, 22);
    MP_CHECK(two.activeVoiceCount() == 2, "two keys hold the same rank");
    two.noteOffPipe(11, 200, mp::NoteRelease{});
    for (int i = 0; i < 40; ++i) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      two.render(out, 1, 512);
    }
    MP_CHECK(two.activeVoiceCount() == 1,
             "only the named note let go; the other key still sounds");
  }
};
static VoiceStopWhileHeldTest g_voiceStopWhileHeld;

// A pipe has one valve (#521). Two keys reaching the same pipe -- a coupler
// and the manual's own key, or two keys an octave coupler joins -- sound it
// once, at the level of one; it closes when the last of them lets go,
// whichever goes first.
class PipeSoundsOnceTest final : public mp::test::Test {
public:
  PipeSoundsOnceTest() : Test("functional.voice.pipe-sounds-once", Category::Functional) {}

  void run() override {
    voicetest::Fixture fx;
    std::vector<float> buf(512, 0.0f);
    float* out[1] = {buf.data()};
    auto level = [&](mp::VoiceEngine& eng) {
      std::fill(buf.begin(), buf.end(), 0.0f);
      eng.render(out, 1, 512);
      return voicetest::rms(buf);
    };
    auto settle = [&](mp::VoiceEngine& eng) {  // past the release's own length
      for (int i = 0; i < 40; ++i) level(eng);
    };
    // On the heap: each engine carries its release ring, and nine of them
    // are more than a Windows stack holds.
    auto fresh = [&] {
      auto eng = std::make_unique<mp::VoiceEngine>();
      eng->prepare(48000.0, 64, 1);
      eng->setSampleProvider(fx.provider());
      return eng;
    };
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.velocity = 100;
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.joinSpeaking = true;

    const auto oneEngine = fresh();
    auto& one = *oneEngine;
    one.startVoice(st, 1);
    for (int i = 0; i < 4; ++i) level(one);
    const double single = level(one);

    // The second key joins the voice the first opened.
    const auto engEngine = fresh();
    auto& eng = *engEngine;
    const int a = eng.startVoice(st, 11);
    const int b = eng.startVoice(st, 22);
    MP_CHECK(a >= 0 && b == a, "the second key joins the voice the first opened");
    MP_CHECK(eng.activeVoiceCount() == 1, "two keys on one pipe: one voice");
    for (int i = 0; i < 4; ++i) level(eng);
    const double both = level(eng);
    MP_CHECK(std::abs(both - single) < 1e-6, "at the level of one pipe");

    // The first key up: the pipe speaks on for the second.
    eng.noteOff(11, mp::NoteRelease{});
    settle(eng);
    MP_CHECK(eng.activeVoiceCount() == 1 && level(eng) > 0.1,
             "the key that opened it lets go; the other key holds it open");
    eng.noteOff(11, mp::NoteRelease{});
    settle(eng);
    MP_CHECK(eng.activeVoiceCount() == 1, "a second note-off of that key changes nothing");
    eng.noteOff(22, mp::NoteRelease{});
    settle(eng);
    MP_CHECK(eng.activeVoiceCount() == 0, "the last key up closes it");

    // The other order: the joining key lets go first.
    const auto revEngine = fresh();
    auto& rev = *revEngine;
    rev.startVoice(st, 11);
    rev.startVoice(st, 22);
    rev.noteOff(22, mp::NoteRelease{});
    settle(rev);
    MP_CHECK(rev.activeVoiceCount() == 1 && level(rev) > 0.1, "the joining key up first: it speaks on");
    rev.noteOff(11, mp::NoteRelease{});
    settle(rev);
    MP_CHECK(rev.activeVoiceCount() == 0, "and closes with the key that opened it");

    // A stop pushed in under one key: the other still holds the pipe.
    const auto stopEngine = fresh();
    auto& stop = *stopEngine;
    stop.startVoice(st, 11);
    stop.startVoice(st, 22);
    stop.noteOffPipe(11, fx.pipe.pipeId, mp::NoteRelease{});
    settle(stop);
    MP_CHECK(stop.activeVoiceCount() == 1, "one key's stop change leaves the other key's pipe speaking");

    // Panic keeps a pipe any of its keys is kept for, and closes the rest.
    const auto panicEngine = fresh();
    auto& panic = *panicEngine;
    panic.startVoice(st, 11);
    panic.startVoice(st, 22);
    panic.releaseAll([](uint64_t id) { return id == 22; });
    settle(panic);
    MP_CHECK(panic.activeVoiceCount() == 1, "a pipe held by a kept note sounds on");
    panic.releaseAll();
    settle(panic);
    MP_CHECK(panic.activeVoiceCount() == 0, "with nothing kept it closes");

    // Struck again in its release, the pipe speaks anew; a one-shot always
    // starts anew; and so does a start that does not ask to join.
    const auto againEngine = fresh();
    auto& again = *againEngine;
    again.startVoice(st, 11);
    again.noteOff(11, mp::NoteRelease{});
    MP_CHECK(again.startVoice(st, 22) >= 0 && again.activeVoiceCount() == 2,
             "a pipe in its release, struck again, speaks anew");
    const auto shotEngine = fresh();
    auto& shot = *shotEngine;
    mp::VoiceStart os = st;
    os.oneShot = true;
    shot.startVoice(os, 11);
    shot.startVoice(os, 22);
    MP_CHECK(shot.activeVoiceCount() == 2, "a one-shot starts for each key");
    const auto plainEngine = fresh();
    auto& plain = *plainEngine;
    mp::VoiceStart own = st;
    own.joinSpeaking = false;
    plain.startVoice(own, 11);
    plain.startVoice(own, 22);
    MP_CHECK(plain.activeVoiceCount() == 2, "a start that does not join gets a voice of its own");

    // Seven keys join one; the ninth gets a voice of its own, and every one
    // of them has to let go before the pipe closes.
    const auto manyEngine = fresh();
    auto& many = *manyEngine;
    for (uint64_t k = 1; k <= 8; ++k) many.startVoice(st, k);
    MP_CHECK(many.activeVoiceCount() == 1, "eight keys share the pipe");
    many.startVoice(st, 9);
    MP_CHECK(many.activeVoiceCount() == 2, "the ninth key gets a voice of its own");
    for (uint64_t k = 1; k <= 7; ++k) many.noteOff(k, mp::NoteRelease{});
    settle(many);
    MP_CHECK(many.activeVoiceCount() == 2, "seven of the eight up: the pipe still speaks");
    many.noteOff(8, mp::NoteRelease{});
    many.noteOff(9, mp::NoteRelease{});
    settle(many);
    MP_CHECK(many.activeVoiceCount() == 0, "all up: silence");
  }
};
static PipeSoundsOnceTest g_pipeSoundsOnce;

// A pipe on a sagging chest speaks darker, and brighter on a rise (#1322):
// its upper harmonics follow the pressure as its level does.
class WindBrightnessTest final : public mp::test::Test {
public:
  WindBrightnessTest() : Test("functional.voice.wind-brightness", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    // A fundamental and a high harmonic, so brightness can be told apart from level.
    for (int i = 0; i < fx.attack.numFrames; ++i)
      fx.attack.frames[static_cast<size_t>(i)] = static_cast<float>(
          0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0) +
          0.3 * std::sin(2.0 * 3.141592653589793 * 7040.0 * i / 48000.0));
    mp::VoiceStart st;
    st.pipe = &fx.pipe;
    st.layer = &fx.pipe.layers[0];
    st.velocity = 100;
    st.ratio = 1.0;
    st.gain = 1.0f;
    st.windIndex = 0;
    // High against whole: the share of the sound above the fundamental.
    const auto brightness = [](const std::vector<float>& v) {
      double hi = 0.0, all = 0.0;
      for (size_t i = 1; i < v.size(); ++i) {
        const double d = static_cast<double>(v[i]) - v[i - 1];
        hi += d * d;
        all += static_cast<double>(v[i]) * v[i];
      }
      return all > 0.0 ? std::sqrt(hi / all) : 0.0;
    };
    const auto play = [&](float amp, bool on = true) {
      mp::VoiceEngine::WindMod w;
      w.ampMul = amp;
      mp::VoiceEngine eng;
      eng.prepare(48000.0, 256, 1);
      if (on) eng.setWindBrightness(mp::VoiceEngine::kWindBrightnessOn);
      eng.setSampleProvider(fx.provider());
      eng.setWindMods(&w, 1);
      eng.startVoice(st, 1);
      std::vector<float> out(256);
      float* o[1] = {out.data()};
      for (int b = 0; b < 8; ++b) {
        std::fill(out.begin(), out.end(), 0.0f);
        eng.render(o, 1, 256);
      }
      return brightness(out);
    };
    const double steady = play(1.0f), sagged = play(0.9f), risen = play(1.1f);
    // Off as the engine starts: the tone holds whatever the wind does.
    const double off = play(0.9f, false);
    MP_CHECK(std::abs(off - steady) < steady * 0.001, "off unless turned on: " + std::to_string(off) + " against " +
                                                          std::to_string(steady));
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.windRealism() == 1 && !proc.windPitch() && !proc.windHarmonics(),
             "the program starts with the wind on the level alone, the fastest");
    MP_CHECK(!proc.voiceEngine().eightTaps(), "and its pitches read from four frames");
    proc.setWindRealism(2);
    MP_CHECK(proc.windPitch() && !proc.windHarmonics(), "the second step adds the pitch");
    MP_CHECK(proc.voiceEngine().eightTaps(), "and the finer reading of it, from eight");
    proc.setWindRealism(3);
    MP_CHECK(proc.windPitch() && proc.windHarmonics(), "the third the harmonics");
    MP_CHECK(proc.voiceEngine().eightTaps(), "with the finer reading too");
    MP_CHECK(sagged < steady * 0.97, "a sagging chest: darker, " + std::to_string(sagged) + " against " +
                                         std::to_string(steady));
    MP_CHECK(risen > steady * 1.03, "a rising chest: brighter, " + std::to_string(risen) + " against " +
                                        std::to_string(steady));
  }
};
static WindBrightnessTest g_windBrightness;
