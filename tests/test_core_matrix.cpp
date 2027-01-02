#include "test_core.h"

// Engraved console text: the stop names a set writes over its artwork rather
// than painting into it. Issue #1 was that these were parsed and then never
// drawn, which left such an organ with blank drawstops.
// A set that states no concert pitch. Hauptwerk reads a zero as "unstated"
// and tunes to 440; taking it literally tuned every pipe to 0 Hz, which is an
// organ that loads and draws and makes no sound.
class BasePitchZeroTest final : public mp::test::Test {
public:
  BasePitchZeroTest()
    : Test("functional.loader.base-pitch-zero", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_Name>X</Identification_Name>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "<AudioEngine_BasePitchHz>0</AudioEngine_BasePitchHz>"
                 "</_General></ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "an organ that states no pitch must load");
    MP_CHECK(m.basePitchHz == 440.0, "a stated zero means 440, not silence");
  }
};

// Which pitch source a Sample row DECLARES, and what happens when the
// declared one is empty. Friesach declares code 1 on 11400 of its 12146
// samples and leaves every pitch field blank; reading the fields and not the
// code resolved nothing, so every pipe served by a recording made for a
// different note played at that other note. In a mixture, where one recording
// commonly serves two or three pipes, the stop drifts into a chord.
class SamplePitchRouteTest final : public mp::test::Test {
public:
  SamplePitchRouteTest()
    : Test("functional.pitch.sample-route", Category::Functional) {}
  void run() override {
    const double a4 = 440.0;

    // Code 4: the exact frequency, believed as stated.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 4;
      in.exactHz = 261.3;
      in.fileMidiNote = 69.0; // present, and must NOT win over the declaration
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::ExactHz, "code 4 is the exact Hz");
      MP_CHECK(std::abs(r.hz - 261.3) < 1e-9, "stated Hz, unaltered");
    }

    // Code 1: the file's own metadata, fraction and all.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 1;
      in.fileMidiNote = 69.5; // half a semitone above concert A
      in.exactHz = 100.0;     // a stale neighbour that must not be used
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::FileMetadata, "code 1 is the file");
      const double want = 440.0 * std::pow(2.0, 0.5 / 12.0);
      MP_CHECK(std::abs(r.hz - want) < 1e-6, "the fraction is kept, not rounded");
    }

    // Code 3: the note AND the harmonic number. A 1 1/3' rank (harmonic 48)
    // sounds 31 semitones above the note its pipes are keyed at; dropping the
    // harmonic puts the rank two and a half octaves flat.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 3;
      in.normalMidiNote = 69;
      in.rankBasePitch64ftHarmonicNum = 48;
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::Tempered, "code 3 is the fields");
      const double want = 440.0 * (48.0 / 8.0);
      MP_CHECK(std::abs(r.hz - want) < 1e-6, "harmonic 48 is six times 8 foot");
    }

    // A note of 0 is the format's "no note": both spellings of a row write it,
    // and read as a pitch it puts the sample at 8 Hz.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 1;
      in.normalMidiNote = 0;
      in.fileName = "R/069-A.wav";
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::Filename, "a note of 0 is no note: the name is next");
      MP_CHECK(std::abs(r.hz - 440.0) < 1e-6, "and the name gives the pitch");
      in.methodCode = 3;
      in.fileName = "";
      MP_CHECK(mp::resolveSamplePitch(in, a4).route == mp::PitchRoute::Unresolved,
               "code 3 with a note of 0 has nothing to go on");
    }

    // Code 0 says apply nothing, and codes 2 and 5 are tremulant waveforms.
    // All three must resolve to "no pitch", which the caller plays as it is --
    // NOT fall through to a neighbouring field.
    for (int code : {0, 2, 5}) {
      mp::SamplePitchInputs in;
      in.methodCode = code;
      in.exactHz = 261.6;
      in.fileMidiNote = 60.0;
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.hz == 0.0, "a declared no-tuning code applies no tuning");
      MP_CHECK(r.route != mp::PitchRoute::ExactHz, "and does not fall through");
    }

    // No code at all: take the most precise field actually present.
    {
      mp::SamplePitchInputs in;
      in.fileMidiNote = 72.0;
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::FileMetadata,
               "with no code, metadata beats nothing");
    }

    // Nothing declared anywhere: the file name is the last resort, and it is
    // reported as such so a caller can say the pitch was guessed.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 1;          // says "the file knows"...
      in.fileMidiNote = -1.0;     // ...and the file does not
      in.fileName = "far/09_Subbas16/036-c.wav";
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::Filename, "the name is last");
      const double want = 440.0 * std::pow(2.0, (36.0 - 69.0) / 12.0);
      MP_CHECK(std::abs(r.hz - want) < 1e-6, "036 means MIDI note 36");
    }

    // A noise sample's placeholder frequency is not a pitch. Friesach ships
    // no Noise table, so its key- and stop-action ranks are ordinary ranks
    // keyed 1..88 against a declared 100 Hz; believing it transposed a
    // tracker click down by as much as forty semitones.
    {
      mp::SamplePitchInputs in;
      in.methodCode = 4;
      in.exactHz = 100.0;
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::NoisePlaceholder,
               "100 Hz exactly is the documented stand-in");
      MP_CHECK(r.hz == 0.0, "so the click plays as recorded");
    }
    {
      // The other spelling of the same placeholder: the organ's base pitch.
      mp::SamplePitchInputs in;
      in.methodCode = 4;
      in.exactHz = 465.0;
      const auto r = mp::resolveSamplePitch(in, a4, 465.0);
      MP_CHECK(r.route == mp::PitchRoute::NoisePlaceholder,
               "the base pitch is the other stand-in");
      // ...unless the pipe that plays it is keyed at that pitch: the
      // GrandOrgue demo's A4 Bourdon, a G recording declared at 440 Hz (#154).
      mp::SamplePitchInputs pipe = in;
      pipe.exactHz = 440.0;
      pipe.pipeNominalHz = 440.0;
      const auto rp = mp::resolveSamplePitch(pipe, a4, 440.0);
      MP_CHECK(rp.route == mp::PitchRoute::ExactHz && rp.hz == 440.0,
               "a pipe at the base pitch declares a real pitch");
      pipe.pipeNominalHz = 130.81;  // a key-action noise keyed an octave and more away
      MP_CHECK(mp::resolveSamplePitch(pipe, a4, 440.0).route == mp::PitchRoute::NoisePlaceholder,
               "a sample far from its pipe's pitch is still a placeholder");
    }
    {
      // ...but a real pipe that happens to sit near it is still a pipe: the
      // rule is exact equality, and a file that declares its own note is
      // evidence the sample is pitched after all.
      mp::SamplePitchInputs in;
      in.methodCode = 4;
      in.exactHz = 100.5;
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::ExactHz, "100.5 Hz is a pitch");
      // The declaration beats the file, though: Friesach's key-action
      // releases share one silent BlankLoop.wav whose metadata claims note
      // 98.3, and obeying that transposed a blank by six semitones.
      mp::SamplePitchInputs in2;
      in2.methodCode = 4;
      in2.exactHz = 100.0;
      in2.fileMidiNote = 98.336;
      const auto r2 = mp::resolveSamplePitch(in2, a4);
      MP_CHECK(r2.route == mp::PitchRoute::NoisePlaceholder,
               "the set saying 'unpitched' beats the file's own metadata");
    }

    // And when even that says nothing, say so rather than inventing a pitch.
    {
      mp::SamplePitchInputs in;
      in.fileName = "Noises/Blower.wav";
      const auto r = mp::resolveSamplePitch(in, a4);
      MP_CHECK(r.route == mp::PitchRoute::Unresolved, "no pitch is not 440");
      MP_CHECK(r.hz == 0.0, "zero, which the caller plays unaltered");
    }
  }
};

// The leading digits of a file name, which are a MIDI note by convention in
// every set that ships one -- and are not a note when they are part of a
// longer number.
class SampleFileNameNoteTest final : public mp::test::Test {
public:
  SampleFileNameNoteTest()
    : Test("functional.pitch.filename-note", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::midiNoteFromFileName("036-c.wav") == 36, "036 is 36");
    MP_CHECK(mp::midiNoteFromFileName("091-g.wav") == 91, "091 is 91");
    MP_CHECK(mp::midiNoteFromFileName("far/A0/037-c#.wav") == 37, "after a slash");
    MP_CHECK(mp::midiNoteFromFileName("far\\A0\\037-c#.wav") == 37, "after a backslash");
    MP_CHECK(mp::midiNoteFromFileName("Blower.wav") == -1, "no digits, no note");
    MP_CHECK(mp::midiNoteFromFileName("1234-c.wav") == -1,
             "four digits are a serial number, not note 123");
    MP_CHECK(mp::midiNoteFromFileName("") == -1, "an empty name is not a note");
  }
};

// The ODF must carry the method code into the model. Before this it was
// parsed nowhere, so the one field that says which pitch to believe was the
// one field the loader ignored.
class SamplePitchCodeParsedTest final : public mp::test::Test {
public:
  SamplePitchCodeParsedTest()
    : Test("functional.loader.sample-pitch-code", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_Name>X</Identification_Name>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"Sample\"><Sample>"
                 "<SampleID>7</SampleID>"
                 "<SampleFilename>R/036-c.wav</SampleFilename>"
                 "<Pitch_SpecificationMethodCode>1</Pitch_SpecificationMethodCode>"
                 "<Pitch_ExactSamplePitch></Pitch_ExactSamplePitch>"
                 "</Sample></ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "a set that names its pitch method must load");
    const auto it = m.samples.find(7);
    MP_CHECK(it != m.samples.end(), "the sample row is in the registry");
    MP_CHECK(it->second.pitchMethodCode == 1, "code 1 is carried into the model");
    MP_CHECK(it->second.pitchHz == 0.0, "an empty pitch field stays empty");

    // The compact v7 spelling of the same field.
    mp::OrganModel m2;
    mp::OdfDiagnostics d2;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<c>X</c><b>1</b></_General></ObjectList>"
                 "<ObjectList ObjectType=\"Sample\">"
                 "<o><a>7</a><c>R/036-c.wav</c><d>4</d><g>261.3</g></o>"
                 "<o><a>8</a><c>R/037-c.wav</c></o>"
                 "<o><a>9</a><c>R/038-d.wav</c><d>3</d><e>4</e><f>62</f></o>"
                 "</ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m2, d2),
             "the compact spelling must load too");
    const auto it2 = m2.samples.find(7);
    MP_CHECK(it2 != m2.samples.end(), "the compact sample row is registered");
    MP_CHECK(it2->second.pitchMethodCode == 4, "short code d is the method");
    MP_CHECK(std::abs(it2->second.pitchHz - 261.3) < 1e-9, "short code g is the Hz");
    const auto bare = m2.samples.find(8);
    MP_CHECK(bare != m2.samples.end() && bare->second.pitchMethodCode == 1 &&
                 bare->second.midiNote == 0 && bare->second.rankBasePitch64ftHarmonicNum == 0,
             "a compact row with no pitch fields says the pitch is in the file");
    const auto full = m2.samples.find(9);
    MP_CHECK(full != m2.samples.end() && full->second.pitchMethodCode == 3 &&
                 full->second.midiNote == 62 && full->second.rankBasePitch64ftHarmonicNum == 4,
             "the written pitch fields are kept");
  }
};

// One manual per channel. A saved mapping on a real machine had three manuals
// all claiming channel 1: two of them became unplayable, the on-screen manual
// selector ticked three entries at once, and every manual sounded the pedal.
// setKeyboardForChannel's own comment always said a channel is taken rather
// than shared; it only removed the previous claim of the same KEYBOARD.
class MidiChannelExclusiveTest final : public mp::test::Test {
public:
  MidiChannelExclusiveTest()
    : Test("functional.midi.channel-is-exclusive", Category::Functional) {}
  void run() override {
    mp::MidiMap map;

    auto claim = [&map](int channel, mp::Id keyboardId, int deviceId) {
      map.removeKeyboardBindingsFor(keyboardId);
      map.releaseChannel(channel, deviceId, keyboardId);
      mp::MidiMap::KeyboardBinding b;
      b.channel = channel;
      b.deviceId = deviceId;
      b.keyboardId = keyboardId;
      map.addKeyboardBinding(b);
    };

    // Three manuals, each in turn told to play channel 1.
    claim(1, 1, 0);
    claim(1, 2, 0);
    claim(1, 3, 0);
    MP_CHECK(map.keyboardBindings().size() == 1,
             "a channel is taken, not shared: one binding survives");
    MP_CHECK(map.keyboardBindings().front().keyboardId == 3,
             "the last claim wins");

    // Distinct channels coexist, which is the ordinary case.
    claim(2, 2, 0);
    claim(3, 1, 0);
    MP_CHECK(map.keyboardBindings().size() == 3, "distinct channels coexist");

    // Every keyboard answers to exactly one channel, so a menu keyed by
    // channel cannot collapse two manuals onto one entry.
    std::set<int> channels;
    std::set<mp::Id> keyboards;
    for (const auto& b : map.keyboardBindings()) {
      MP_CHECK(channels.insert(b.channel).second, "no channel claimed twice");
      MP_CHECK(keyboards.insert(b.keyboardId).second, "no keyboard bound twice");
    }

    // A named console and "any console" collide: they can both receive the
    // same channel, so one must still give way.
    mp::MidiMap named;
    auto claimOn = [&named](int channel, mp::Id kb, int dev) {
      named.removeKeyboardBindingsFor(kb);
      named.releaseChannel(channel, dev, kb);
      mp::MidiMap::KeyboardBinding b;
      b.channel = channel;
      b.deviceId = dev;
      b.keyboardId = kb;
      named.addKeyboardBinding(b);
    };
    claimOn(1, 1, 0);   // any console
    claimOn(1, 2, 7);   // console 7 takes channel 1
    MP_CHECK(named.keyboardBindings().size() == 1,
             "any-console and a named console cannot share a channel");
  }
};

// The saved MIDI map reads as a table: each kind of line has a heading that
// names its fields, one name per field (#565, where a send line did not match
// the binding heading above it). The headings are comments, so the file
// still reads back to the same text.
class MidiMapHeadingsTest final : public mp::test::Test {
public:
  MidiMapHeadingsTest() : Test("functional.midi.map-file-headings", Category::Functional) {}
  void run() override {
    mp::MidiMap map;
    MP_CHECK(map.fromText("cc 1 11 control 1 0 0\n"
                          "manual 2 1 36 96 0 1 127 0 0 0 any\n"
                          "send switch 5 cc 1 20 0 127\n"
                          "shortcut switch 5 1 F5\n"),
             "a map with one line of each kind parses");
    const std::string text = map.toText();

    std::istringstream in(text);
    std::string line, heading;
    int rows = 0;
    while (std::getline(in, line)) {
      if (line.rfind("# <", 0) == 0 || line.rfind("# manual ", 0) == 0 ||
          line.rfind("# send ", 0) == 0 || line.rfind("# shortcut ", 0) == 0) {
        heading = line.substr(2);
        continue;
      }
      if (line.empty() || line[0] == '#') continue;
      ++rows;
      std::istringstream fl(line);
      std::vector<std::string> fields;
      for (std::string f; fl >> f;) fields.push_back(f);
      // Each <name> in a heading is one field, and one inside [ ] may be left
      // out. A heading that starts with a word names its lines' tag, itself a
      // field; the binding heading has none.
      const bool tagged = !heading.empty() && heading[0] != '<';
      size_t required = tagged ? 1 : 0, optional = 0;
      int depth = 0;
      for (char c : heading) {
        if (c == '[') ++depth;
        if (c == ']') --depth;
        if (c == '<') (depth > 0 ? optional : required) += 1;
      }
      const std::string tag = tagged ? heading.substr(0, heading.find(' ')) : std::string();
      MP_CHECK(!heading.empty() && !fields.empty() &&
                   (tagged ? fields[0] == tag
                           : fields[0] != "manual" && fields[0] != "send" && fields[0] != "shortcut"),
               "line \"" + line + "\" sits under the heading of its own kind");
      MP_CHECK(fields.size() >= required && fields.size() <= required + optional,
               "line \"" + line + "\" has " + std::to_string(fields.size()) +
                   " fields, its heading names " + std::to_string(required) + " to " +
                   std::to_string(required + optional));
    }
    MP_CHECK(rows == 4, "four lines written, got " + std::to_string(rows));

    mp::MidiMap again;
    MP_CHECK(again.fromText(text) && again.toText() == text,
             "the headed file reads back to the same text");
  }
};

// Manuals sharing a MIDI channel. Up to 0.5.3 every binding in such a
// mapping was dropped on load, which is what a rig with one keyboard and
// three manuals looks like -- and reported as #29: only two manuals could be
// mapped to one channel because the third undid them. Sharing is now kept:
// one keyboard playing several divisions is a coupler a player can build.
class MidiMapRepairTest final : public mp::test::Test {
public:
  MidiMapRepairTest() : Test("functional.midi.repair-saved-map", Category::Functional) {}
  void run() override {
    const std::string shared =
        "# Masterpiece MIDI map\n"
        "# <source> <channel> <number> <target> <id> <latching> <invert>\n"
        "manual 3 1 0 127 0 1 127 0 0 0 any\n"
        "manual 2 1 0 127 0 1 127 0 0 0 any\n"
        "manual 1 1 0 127 0 1 127 0 0 0 any\n";
    const std::vector<mp::Id> playable{1, 2, 3, 4};

    mp::MidiMap map;
    MP_CHECK(map.fromText(shared), "the file parses");
    MP_CHECK(map.keyboardBindings().size() == 3, "all three claims were read");
    MP_CHECK(map.dropRepeatedKeyboardBindings() == 0 && map.unknownKeyboardBindings(playable) == 0,
             "three manuals on one channel is a choice, not a fault");
    MP_CHECK(map.keyboardBindings().size() == 3, "all three survive the load");

    // And they all sound: one note on channel 1 reaches every one of them.
    std::vector<mp::MidiMap::KeyHit> hits;
    map.matchKeyboards(0, 1, 60, 100, 0.0, hits);
    MP_CHECK(hits.size() == 3, "one key press plays all three manuals");

    // A sound mapping is left exactly alone.
    mp::MidiMap good;
    good.fromText("manual 2 1 0 127 0 1 127 0 0 0 any\n"
                  "manual 3 2 0 127 0 1 127 0 0 0 any\n");
    MP_CHECK(good.dropRepeatedKeyboardBindings() == 0 && good.unknownKeyboardBindings(playable) == 0,
             "a good mapping is kept");
    MP_CHECK(good.keyboardBindings().size() == 2, "both assignments survive");

    // A split keyboard -- one manual bound twice over two halves.
    mp::MidiMap split;
    split.fromText("manual 2 1 36 60 0 1 127 0 0 0 any\n"
                   "manual 2 1 61 96 0 1 127 0 0 0 any\n");
    MP_CHECK(split.dropRepeatedKeyboardBindings() == 0,
             "one manual bound over two halves is kept");

    // The same binding listed twice only doubles the work of every note.
    mp::MidiMap twice;
    twice.fromText("manual 2 1 0 127 0 1 127 0 0 0 any\n"
                   "manual 2 1 0 127 0 1 127 0 0 0 any\n");
    MP_CHECK(twice.dropRepeatedKeyboardBindings() == 1,
             "an identical duplicate is played once");
    MP_CHECK(twice.keyboardBindings().size() == 1, "one copy stays");

    // A manual this organ does not have is counted for the player and kept:
    // the file is the player's (#1640).
    mp::MidiMap stale;
    stale.fromText("manual 9 5 0 127 0 1 127 0 0 0 any\n"
                   "manual 2 2 0 127 0 1 127 0 0 0 any\n");
    MP_CHECK(stale.dropRepeatedKeyboardBindings() == 0 && stale.unknownKeyboardBindings(playable) == 1,
             "the unknown manual is counted");
    MP_CHECK(stale.keyboardBindings().size() == 2, "and both assignments stay");
    std::vector<mp::MidiMap::KeyHit> one;
    stale.matchKeyboards(0, 2, 60, 100, 0.0, one);
    MP_CHECK(one.size() == 1 && one[0].keyboardId == 2, "the known manual still plays");

    // Round trip: what was loaded is what is written back.
    mp::MidiMap again;
    again.fromText(map.toText());
    MP_CHECK(again.dropRepeatedKeyboardBindings() == 0,
             "a shared mapping survives being saved and read again");
    MP_CHECK(again.keyboardBindings().size() == 3, "all three come back");
  }
};

class DisplayTextTest final : public mp::test::Test {
public:
  DisplayTextTest()
    : Test("functional.display.text-instances", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_Name>X</Identification_Name>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"DisplayPage\">"
                 "<DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"TextStyle\">"
                 "<TextStyle><StyleID>5</StyleID><Name>Engraved</Name>"
                 "<Face_WindowsName>Times New Roman</Face_WindowsName>"
                 "<Font_SizePixels>14</Font_SizePixels>"
                 "<Font_WeightCode>3</Font_WeightCode>"
                 "<Colour_Red>200</Colour_Red><Colour_Green>180</Colour_Green>"
                 "<Colour_Blue>120</Colour_Blue>"
                 "<HorizontalAlignmentCode>1</HorizontalAlignmentCode>"
                 "<VerticalAlignmentCode>2</VerticalAlignmentCode>"
                 "</TextStyle>"
                 "<TextStyle><StyleID>6</StyleID><Name>Tab11Black/WhtTxt</Name>"
                 "<Colour_Red>254</Colour_Red></TextStyle></ObjectList>"
                 "<ObjectList ObjectType=\"TextInstance\">"
                 "<TextInstance><TextInstanceID>7</TextInstanceID>"
                 "<TextStyleID>5</TextStyleID><Text>Tibia Clausa 8</Text>"
                 "<DisplayPageID>1</DisplayPageID>"
                 "<XPosPixels>40</XPosPixels><YPosPixels>60</YPosPixels>"
                 "<AttachedToAnImageSetInstance>Y</AttachedToAnImageSetInstance>"
                 "<AttachedToImageSetInstanceID>20</AttachedToImageSetInstanceID>"
                 "<PosRelativeToTopLeftOfImageSetInstance>Y"
                 "</PosRelativeToTopLeftOfImageSetInstance>"
                 "</TextInstance>"
                 "<TextInstance><TextInstanceID>8</TextInstanceID>"
                 "<Text>Vox Humana</Text><DisplayPageID>1</DisplayPageID>"
                 "</TextInstance></ObjectList>"
                 "</Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "an organ whose labels are text must load");

    const auto page = m.displayPages.find(1);
    MP_CHECK(page != m.displayPages.end() && page->second.texts.size() == 2,
             "both labels reach the page");
    const auto& t = page->second.texts.front();
    MP_CHECK(t.text == "Tibia Clausa 8", "the label keeps its text");
    MP_CHECK(t.styleId == 5 && t.xPx == 40 && t.yPx == 60, "style and anchor read");
    MP_CHECK(t.attachedInstanceId == 20 && t.posRelativeToInstance,
             "a label attached to a knob is positioned from that knob");

    const auto st = m.textStyles.find(5);
    MP_CHECK(st != m.textStyles.end(), "the style is loaded");
    MP_CHECK(st->second.faceWindows == "Times New Roman" && st->second.sizePx == 14,
             "face and size read");
    MP_CHECK(st->second.weightCode == 3, "bold read");
    MP_CHECK(st->second.red == 200 && st->second.green == 180 && st->second.blue == 120,
             "colour read");
    MP_CHECK(st->second.hAlignCode == 1 && st->second.vAlignCode == 2,
             "alignment codes read");

    // What a style leaves out is at its default: white, centred both ways.
    // A file writes zeros when it means them, so an absent channel is full.
    const auto sparse = m.textStyles.find(6);
    MP_CHECK(sparse != m.textStyles.end() && sparse->second.red == 254 &&
                 sparse->second.green == 255 && sparse->second.blue == 255,
             "an absent colour channel is at full, not zero");
    MP_CHECK(sparse->second.hAlignCode == 0 && sparse->second.vAlignCode == 0,
             "an absent alignment is centred");

    // A label with no style of its own is still drawn, with those defaults.
    const auto& plain = page->second.texts.back();
    MP_CHECK(plain.styleId == 0 && plain.attachedInstanceId == 0,
             "an unattached, unstyled label is loaded as such");
    mp::TextStyle dflt;
    MP_CHECK(dflt.sizePx == 10 && dflt.weightCode == 2 && dflt.hAlignCode == 0 &&
                 dflt.vAlignCode == 0 && dflt.red == 255,
             "the defaults are Hauptwerk's own");
  }
};

// A label on the set's other console layouts (#817): each layout gives its own
// position and box, and may give its own text and style. A layout that gives
// nothing leaves the label as the primary layout draws it.
class DisplayTextLayoutsTest final : public mp::test::Test {
public:
  DisplayTextLayoutsTest()
    : Test("functional.display.text-layouts", Category::Functional) {}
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
                 "<ObjectList ObjectType=\"DisplayPage\">"
                 "<DisplayPage><PageID>1</PageID><Name>Console</Name></DisplayPage>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"TextInstance\">"
                 // Long form: layout 1 moves the label and renames it.
                 "<TextInstance><TextInstanceID>7</TextInstanceID>"
                 "<Text>Bourdon 8</Text><TextStyleID>5</TextStyleID>"
                 "<DisplayPageID>1</DisplayPageID>"
                 "<XPosPixels>40</XPosPixels><YPosPixels>60</YPosPixels>"
                 "<AlternateScreenLayout1_Text>Bdn 8</AlternateScreenLayout1_Text>"
                 "<AlternateScreenLayout1_XPosPixels>400</AlternateScreenLayout1_XPosPixels>"
                 "<AlternateScreenLayout1_YPosPixels>30</AlternateScreenLayout1_YPosPixels>"
                 "</TextInstance></ObjectList>"
                 // Compact form: layout 2 gives a style and a box, layout 3 a position.
                 "<ObjectList ObjectType=\"TextInstance\">"
                 "<o><a>8</a><d>Flute 4</d><e>1</e><f>10</f><g>20</g><c>5</c>"
                 "<u>6</u><v>100</v><w>200</w><x>80</x><y>24</y>"
                 "<b1>11</b1><c1>22</c1></o></ObjectList>"
                 "</Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "an organ with labels on other layouts loads");

    const auto page = m.displayPages.find(1);
    MP_CHECK(page != m.displayPages.end() && page->second.texts.size() == 2, "both labels reach the page");
    if (page == m.displayPages.end() || page->second.texts.size() != 2) return;
    const auto& bourdon = page->second.texts[0];
    MP_CHECK(bourdon.textFor(0) == "Bourdon 8" && bourdon.xFor(0) == 40 && bourdon.yFor(0) == 60,
             "the primary layout keeps the primary text and place");
    MP_CHECK(bourdon.hasLayout(1) && bourdon.textFor(1) == "Bdn 8" && bourdon.xFor(1) == 400 &&
                 bourdon.yFor(1) == 30,
             "layout 1 has its own text and place");
    MP_CHECK(bourdon.styleFor(1) == 5, "a layout that names no style keeps the primary one");
    MP_CHECK(!bourdon.hasLayout(2) && bourdon.textFor(2) == "Bourdon 8" && bourdon.xFor(2) == 40,
             "a layout that gives nothing draws the label as the primary one does");

    const auto& flute = page->second.texts[1];
    MP_CHECK(flute.textFor(0) == "Flute 4" && flute.xFor(0) == 10 && flute.styleFor(0) == 5,
             "the compact row reads its primary fields");
    MP_CHECK(flute.hasLayout(2) && flute.styleFor(2) == 6 && flute.xFor(2) == 100 &&
                 flute.yFor(2) == 200 && flute.boxWidthFor(2) == 80 && flute.boxHeightFor(2) == 24,
             "compact layout 2: style, place and box");
    MP_CHECK(flute.textFor(2) == "Flute 4", "a layout with no text of its own keeps the primary text");
    MP_CHECK(flute.hasLayout(3) && flute.xFor(3) == 11 && flute.yFor(3) == 22,
             "compact layout 3: place");
  }
};
static DisplayTextLayoutsTest g_displayTextLayouts;

class DisplayEmptyTest final : public mp::test::Test {
public:
  DisplayEmptyTest()
    : Test("functional.display.empty-and-orphan", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_Name>X</Identification_Name>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"DisplayPage\">"
                 "<DisplayPage><PageID>1</PageID><Name>Empty</Name></DisplayPage>"
                 "<DisplayPage><PageID>2</PageID><Name>Full</Name></DisplayPage>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"ImageSet\">"
                 "<ImageSet><ImageSetID>10</ImageSetID><Name>Used</Name></ImageSet>"
                 "<ImageSet><ImageSetID>11</ImageSetID><Name>Orphan</Name></ImageSet>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"ImageSetElement\">"
                 "<ImageSetElement><ImageSetID>10</ImageSetID>"
                 "<ImageIndexWithinSet>1</ImageIndexWithinSet><Name>A</Name>"
                 "<BitmapFilename>a.bmp</BitmapFilename></ImageSetElement>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"ImageSetInstance\">"
                 "<ImageSetInstance><ImageSetInstanceID>20</ImageSetInstanceID>"
                 "<ImageSetID>10</ImageSetID><DisplayPageID>2</DisplayPageID>"
                 "</ImageSetInstance></ObjectList>"
                 "</Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "display edge case must load");
    MP_CHECK(d.emptyDisplayPages.size() == 1 && d.emptyDisplayPages.front() == 1,
             "empty page 1 flagged, page 2 not");
    MP_CHECK(d.unreferencedImageSets.size() == 1 && d.unreferencedImageSets.front() == 11,
             "orphan set 11 flagged, used set 10 not");
  }
};

class FixtureCombinationsTest final : public mp::test::Test {
public:
  FixtureCombinationsTest()
    : Test("functional.fixtures.combinations", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
             "minimal fixture must load");
    MP_CHECK(d.errors.empty(), "minimal fixture must load error-free");
    const auto comboIt = m.combinations.find(1201);
    MP_CHECK(comboIt != m.combinations.end(), "combination 1201 present");
    MP_CHECK(comboIt->second.name == "General 1", "combination name parsed");
    MP_CHECK(comboIt->second.type == 2, "combination type code parsed");
    MP_CHECK(comboIt->second.elements.size() == 1, "one element linked");
    const mp::CombinationElement& el = comboIt->second.elements.front();
    MP_CHECK(el.controlledSwitchId == 1101, "controlled switch parsed");
    MP_CHECK(el.capturedSwitchId == 1101, "captured switch parsed");
    MP_CHECK(!el.storedEngaged,
             "the stored state defaults to out - an organ ships its pistons "
             "empty and the player fills them");
    MP_CHECK(!el.invertWhenActivating, "and nothing is inverted on the way out");
    MP_CHECK(d.danglingIds.empty(), "no dangling combination refs");
  }
};

class CombinationDanglingTest final : public mp::test::Test {
public:
  CombinationDanglingTest()
    : Test("functional.combinations.dangling", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                 "<ObjectList ObjectType=\"_General\"><_General>"
                 "<Identification_Name>X</Identification_Name>"
                 "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
                 "</_General></ObjectList>"
                 "<ObjectList ObjectType=\"Switch\">"
                 "<Switch><SwitchID>5</SwitchID><Name>S</Name></Switch>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Combination\">"
                 "<Combination><CombinationID>9</CombinationID><Name>G</Name>"
                 "<CombinationTypeCode>2</CombinationTypeCode></Combination>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"CombinationElement\">"
                 "<CombinationElement><CombinationElementID>1</CombinationElementID>"
                 "<CombinationID>9</CombinationID>"
                 "<ControlledSwitchID>5</ControlledSwitchID>"
                 "<CapturedSwitchID>777</CapturedSwitchID></CombinationElement>"
                 "<CombinationElement><CombinationElementID>2</CombinationElementID>"
                 "<CombinationID>888</CombinationID>"
                 "<ControlledSwitchID>5</ControlledSwitchID>"
                 "<CapturedSwitchID>5</CapturedSwitchID></CombinationElement>"
                 "</ObjectList></Hauptwerk>",
                 "a.Organ_Hauptwerk_xml", o, m, d),
             "dangling combination refs report, never fail");
    bool cap777 = false, combo888 = false;
    for (mp::Id id : d.danglingIds) {
      if (id == 777) cap777 = true;
      if (id == 888) combo888 = true;
    }
    MP_CHECK(cap777, "captured switch 777 reported dangling");
    MP_CHECK(combo888, "combination 888 reported dangling");
    MP_CHECK(m.combinations.find(9) != m.combinations.end() &&
                 m.combinations.find(9)->second.elements.size() == 1,
             "valid element still linked");
  }
};

class CodmStructuralTest final : public mp::test::Test {
public:
  CodmStructuralTest()
    : Test("functional.codm.structure", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.CustomOrgan_Hauptwerk_xml", m, d),
             "CODM fixture must load");
    MP_CHECK(m.odfType == mp::OdfType::Codm, "CODM type detected");
    MP_CHECK(m.uniqueOrganId == 90002, "CODM UniqueOrganID parsed");
    MP_CHECK(m.organName == "Masterpiece CODM Test Church", "CODM name parsed");
    const auto pageIt = m.displayPages.find(1);
    MP_CHECK(pageIt != m.displayPages.end(), "CODM display page compiled");
    MP_CHECK(pageIt->second.name == "Console", "CODM page name parsed");
    // M1.5: the division table now compiles into a Division + its keyboard.
    MP_CHECK(m.divisions.size() == 1, "CODM division compiled");
    MP_CHECK(m.keyboards.size() == 1, "each CODM division gets one keyboard");
    for (const auto& t : d.codmUnmappedElements)
      MP_CHECK(t != "division", "division must no longer be unmapped");
    bool futureWarned = false;
    for (const auto& w : d.warnings)
      if (w.find("somefuturetable") != std::string::npos) futureWarned = true;
    MP_CHECK(futureWarned, "unknown ObjectType warns (forward-compat)");
    bool fieldListed = false;
    for (const auto& f : d.codmUnhandledFields)
      if (f == "customdisplaypage.BackgroundImageFilename") fieldListed = true;
    MP_CHECK(fieldListed, "ignored CODM fields listed for verification");
    MP_CHECK(!m.combinations.empty(), "CODM defaults applied (setter)");
  }
};

class CodmExample2Test final : public mp::test::Test {
public:
  CodmExample2Test()
    : Test("functional.codm.example2", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("example2-equivalent.CustomOrgan_Hauptwerk_xml", m, d),
             "Example2-equivalent must load");
    MP_CHECK(m.odfType == mp::OdfType::Codm, "CODM type detected");
    MP_CHECK(m.uniqueOrganId == 90003, "Example2 organ ID parsed");
    MP_CHECK(d.errors.empty(), "no errors on rich CODM file");
    // M1.5: every attested CODM table compiles into real model objects.
    MP_CHECK(m.divisions.size() == 3, "3 divisions compiled");
    MP_CHECK(m.keyboards.size() == 3, "one keyboard per division");
    MP_CHECK(m.ranks.size() == 2, "2 ranks compiled");
    MP_CHECK(m.stops.size() == 2, "2 stops compiled");
    MP_CHECK(m.tremulants.size() == 1, "1 tremulant compiled");
    MP_CHECK(m.enclosures.size() == 1, "1 enclosure compiled");
    MP_CHECK(m.keyActions.size() == 1, "coupler compiled into a key action");
    for (const auto& t : d.codmUnmappedElements)
      MP_CHECK(t != "division" && t != "rank" && t != "stop" && t != "coupler" &&
                   t != "tremulant" && t != "enclosure",
               "attested CODM tables must no longer be unmapped");

    // Division order fixes ids and manual numbers: Great, Swell, Pedal.
    const auto great = m.divisions.find(1000);
    const auto pedal = m.divisions.find(1002);
    MP_CHECK(great != m.divisions.end() && great->second.name == "Great",
             "first division keeps file order id 1000");
    MP_CHECK(great->second.manualNumber == 1, "Great is manual 1");
    MP_CHECK(pedal != m.divisions.end() && pedal->second.manualNumber == 0,
             "a division named Pedal becomes manual 0");
    MP_CHECK(m.keyboards.at(1102).numKeys == 32, "pedalboard is 32 notes");
    MP_CHECK(m.keyboards.at(1100).numKeys == 61, "manuals are 61 notes");

    // Windchest pressure drop declared -> a modelled (non-infinite) compartment.
    MP_CHECK(m.wind.size() == 2, "two divisions declare a pressure drop");
    MP_CHECK(!m.wind.at(8000).infiniteVolume,
             "a non-zero pressure drop means the chest is modelled");

    // Rank pitch contract is carried on the per-rank template SampleRef.
    MP_CHECK(m.samples.at(2000).rankBasePitch64ftHarmonicNum == 8,
             "rank sample-assumed footage compiled");

    // Stops get a drawstop switch and land on a division.
    const auto& stop0 = m.stops.at(3000);
    MP_CHECK(stop0.controllingSwitchId == 4000, "stop gets its drawstop switch");
    MP_CHECK(m.switches.count(stop0.controllingSwitchId) == 1,
             "drawstop switch exists in the model");
    MP_CHECK(stop0.divisionId != 0, "stop is attached to a division");
    MP_CHECK(d.stopsWithoutRanks.size() == 2,
             "CODM stops have no StopRank rows until the sample set installs");

    // Coupler and tremulant switches are typed, never orphaned.
    MP_CHECK(m.switches.at(5000).isCoupler, "coupler switch flagged");
    MP_CHECK(m.switches.at(6500).isTremulant, "tremulant switch flagged");
    MP_CHECK(m.keyActions.front().conditionSwitchId == 5000,
             "key action is gated by the coupler switch");

    // Enclosure keeps the raw HW shoe code (mapping verified at M2).
    MP_CHECK(m.enclosures.at(7000).continuousControlId == 211,
             "Encl_EnclosureCode preserved as the continuous-control id");

    // Ids are deterministic: a second load must produce the same model.
    mp::OrganModel m2;
    mp::OdfDiagnostics d2;
    MP_CHECK(loadFixture("example2-equivalent.CustomOrgan_Hauptwerk_xml", m2, d2),
             "second load succeeds");
    MP_CHECK(m2.divisions.count(1000) == 1 && m2.stops.count(3000) == 1 &&
                 m2.enclosures.count(7000) == 1,
             "CODM id allocation is deterministic across loads");
  }
};

class CodmFileFormatTest final : public mp::test::Test {
public:
  CodmFileFormatTest()
    : Test("functional.codm.fileformat", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(!l.loadFromXmlString(
                 "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\"><Foo/></Hauptwerk>",
                 "a.CustomOrgan_Hauptwerk_xml", o, m, d),
             "non-CustomOrgan root must be rejected");
    MP_CHECK(!d.errors.empty(), "rejection must explain itself");
  }
};

class PipeReserveStressTest final : public mp::test::Test {
public:
  PipeReserveStressTest()
    : Test("functional.odf.pipe-reserve-stress", Category::Functional) {}
  void run() override {
    // Nancy-class row counts in miniature: enough pipes/layers/attacks to
    // force vector reallocations. Guards the reserve passes in the loader
    // (dangling pipeById/layerById pointers corrupted the heap on Nancy).
    const int nPipes = 300;
    std::string xml =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Sample\"><Sample>"
        "<SampleID>1</SampleID><SampleFilename>036-C.wav</SampleFilename>"
        "</Sample></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>R</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">";
    for (int i = 0; i < nPipes; ++i)
      xml += "<Pipe_SoundEngine01><PipeID>" + std::to_string(1000 + i) +
             "</PipeID><RankID>7</RankID><NormalMIDINoteNumber>" +
             std::to_string(36 + (i % 61)) + "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    xml += "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">";
    for (int i = 0; i < nPipes; ++i)
      xml += "<Pipe_SoundEngine01_Layer><LayerID>" + std::to_string(2000 + i) +
             "</LayerID><PipeID>" + std::to_string(1000 + i) + "</PipeID></Pipe_SoundEngine01_Layer>";
    xml += "</ObjectList><ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">";
    for (int i = 0; i < nPipes; ++i)
      xml += "<Pipe_SoundEngine01_AttackSample><UniqueID>" + std::to_string(3000 + i) +
             "</UniqueID><LayerID>" + std::to_string(2000 + i) +
             "</LayerID><SampleID>1</SampleID></Pipe_SoundEngine01_AttackSample>";
    xml += "</ObjectList></Hauptwerk>";

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.loadFromXmlString(xml, "stress.Organ_Hauptwerk_xml", o, m, d),
             "stress organ must load");
    MP_CHECK(d.errors.empty(), "stress organ must load error-free");
    const auto rankIt = m.ranks.find(7);
    MP_CHECK(rankIt != m.ranks.end(), "rank present");
    MP_CHECK(static_cast<int>(rankIt->second.pipes.size()) == nPipes,
             "all pipes linked");
    const mp::Pipe& mid = rankIt->second.pipes[150];
    MP_CHECK(mid.pipeId == 1150, "pipe identity stable across reallocations");
    MP_CHECK(mid.layers.size() == 1, "layer linked to mid pipe");
    MP_CHECK(mid.layers.front().layerId == 2150, "layer identity stable");
    MP_CHECK(mid.layers.front().attacks.size() == 1, "attack linked to mid layer");
    MP_CHECK(mid.layers.front().attacks.front().sample.fileName == "036-C.wav",
             "attack sample resolved after reallocations");
  }
};

class MatrixSelectionTest final : public mp::test::Test {
public:
  MatrixSelectionTest()
    : Test("functional.matrix.selection", Category::Functional) {}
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
                 "<ObjectList ObjectType=\"Sample\">"
                 "<Sample><SampleID>1</SampleID><SampleFilename>a.wav</SampleFilename></Sample>"
                 "<Sample><SampleID>2</SampleID><SampleFilename>b.wav</SampleFilename></Sample>"
                 "<Sample><SampleID>3</SampleID><SampleFilename>c.wav</SampleFilename></Sample>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Rank\">"
                 "<Rank><RankID>7</RankID><Name>R</Name></Rank>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
                 "<Pipe_SoundEngine01><PipeID>70</PipeID><RankID>7</RankID>"
                 "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
                 "<Pipe_SoundEngine01_Layer><LayerID>70</LayerID><PipeID>70</PipeID>"
                 "<AudioOut_OptimalChannelFormatCode>2</AudioOut_OptimalChannelFormatCode>"
                 "</Pipe_SoundEngine01_Layer>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
                 "<Pipe_SoundEngine01_AttackSample><UniqueID>71</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>1</SampleID>"
                 "<AttackSelCriteria_HighestVelocity>60</AttackSelCriteria_HighestVelocity>"
                 "</Pipe_SoundEngine01_AttackSample>"
                 "<Pipe_SoundEngine01_AttackSample><UniqueID>72</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>2</SampleID>"
                 "<AttackSelCriteria_HighestVelocity>127</AttackSelCriteria_HighestVelocity>"
                 "<AttackSelCriteria_MinTimeSincePrevPipeCloseMs>50</AttackSelCriteria_MinTimeSincePrevPipeCloseMs>"
                 "<AttackSelCriteria_HighestCtsCtrlValue>100</AttackSelCriteria_HighestCtsCtrlValue>"
                 "</Pipe_SoundEngine01_AttackSample>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_ReleaseSample\">"
                 "<Pipe_SoundEngine01_ReleaseSample><UniqueID>73</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>3</SampleID>"
                 "<ReleaseSelCriteria_HighestVelocity>127</ReleaseSelCriteria_HighestVelocity>"
                 "</Pipe_SoundEngine01_ReleaseSample>"
                 "<Pipe_SoundEngine01_ReleaseSample><UniqueID>74</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>3</SampleID>"
                 "<ReleaseSelCriteria_HighestVelocity>127</ReleaseSelCriteria_HighestVelocity>"
                 "<ReleaseSelCriteria_PreferThisRelForAttackID>72</ReleaseSelCriteria_PreferThisRelForAttackID>"
                 "</Pipe_SoundEngine01_ReleaseSample>"
                 "<Pipe_SoundEngine01_ReleaseSample><UniqueID>75</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>3</SampleID>"
                 "<ReleaseSelCriteria_HighestVelocity>127</ReleaseSelCriteria_HighestVelocity>"
                 "<ReleaseSelCriteria_PreferThisRelForAttackID>999</ReleaseSelCriteria_PreferThisRelForAttackID>"
                 "</Pipe_SoundEngine01_ReleaseSample>"
                 "</ObjectList></Hauptwerk>",
                 "matrix.Organ_Hauptwerk_xml", o, m, d),
             "matrix organ must load");
    MP_CHECK(d.errors.empty(), "matrix organ loads error-free");
    const mp::PipeLayer& layer = m.ranks.find(7)->second.pipes.front().layers.front();
    MP_CHECK(layer.attacks.size() == 2, "two attacks parsed");
    MP_CHECK(layer.attacks[1].minTimeSinceCloseMs == 50, "min-time parsed");
    MP_CHECK(layer.attacks[1].ctsHigh == 100, "cts ceiling parsed");
    MP_CHECK(layer.optimalChannel == 2, "optimal channel parsed");
    MP_CHECK(layer.releases[1].preferLinkedAttackId == 72, "prefer-link parsed");

    mp::NoteStrike soft{40, 1000, 127};
    mp::NoteStrike loud{100, 1000, 90};
    mp::NoteStrike fast{100, 10, 90}; // retriggered inside min-time window
    mp::NoteStrike loudCts{100, 1000, 120}; // cts above loud attack's ceiling
    MP_CHECK(mp::selectAttack(layer, soft) == 0, "soft velocity takes attack 0");
    MP_CHECK(mp::selectAttack(layer, loud) == 1, "loud velocity takes attack 1");
    MP_CHECK(mp::selectAttack(layer, fast) == -1, "retrigger inside window is silent");
    MP_CHECK(mp::selectAttack(layer, loudCts) == -1, "cts above ceilings is silent");

    mp::NoteRelease playedLoud{1, 72, 100, 90, 100, 200, 90};
    mp::NoteRelease playedSoft{0, 71, 40, 127, 40, 200, 127};
    MP_CHECK(mp::selectRelease(layer, playedLoud) == 1,
             "prefer-linked release wins for its attack");
    MP_CHECK(mp::selectRelease(layer, playedSoft) == 0,
             "unlinked attack falls back to file order");
    MP_CHECK(d.deadReleaseBranches.size() == 1 && d.deadReleaseBranches.front() == 75,
             "dead prefer-link (attack 999) reported");
    MP_CHECK(d.layersUncoveredVelocity.empty(), "ceilings 60+127 cover all velocities");
  }
};

// #59: -1 is the format's "no limit" for a selection ceiling (OdfEdit reads
// -1 and 99999 alike), and some sets write it out. Read literally, a release
// for "any hold time" matched no key release at all and the recorded tail was
// replaced by a short fade.
class ReleaseDefaultLimitTest final : public mp::test::Test {
public:
  ReleaseDefaultLimitTest() : Test("functional.matrix.release-default-limit", Category::Functional) {}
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
                 "<ObjectList ObjectType=\"Sample\">"
                 "<Sample><SampleID>1</SampleID><SampleFilename>a.wav</SampleFilename></Sample>"
                 "<Sample><SampleID>2</SampleID><SampleFilename>short.wav</SampleFilename></Sample>"
                 "<Sample><SampleID>3</SampleID><SampleFilename>long.wav</SampleFilename></Sample>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>R</Name></Rank></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
                 "<Pipe_SoundEngine01><PipeID>70</PipeID><RankID>7</RankID>"
                 "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
                 "<Pipe_SoundEngine01_Layer><LayerID>70</LayerID><PipeID>70</PipeID></Pipe_SoundEngine01_Layer>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
                 "<Pipe_SoundEngine01_AttackSample><UniqueID>71</UniqueID><LayerID>70</LayerID>"
                 "<SampleID>1</SampleID><AttackSelCriteria_HighestVelocity>-1</AttackSelCriteria_HighestVelocity>"
                 "</Pipe_SoundEngine01_AttackSample></ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_ReleaseSample\">"
                 "<Pipe_SoundEngine01_ReleaseSample><UniqueID>72</UniqueID><LayerID>70</LayerID>"
                 "<SampleID>2</SampleID>"
                 "<ReleaseSelCriteria_LatestKeyReleaseTimeMs>150</ReleaseSelCriteria_LatestKeyReleaseTimeMs>"
                 "</Pipe_SoundEngine01_ReleaseSample>"
                 "<Pipe_SoundEngine01_ReleaseSample><UniqueID>73</UniqueID><LayerID>70</LayerID>"
                 "<SampleID>3</SampleID>"
                 "<ReleaseSelCriteria_LatestKeyReleaseTimeMs>-1</ReleaseSelCriteria_LatestKeyReleaseTimeMs>"
                 "<ReleaseSelCriteria_HighestVelocity>-1</ReleaseSelCriteria_HighestVelocity>"
                 "<ReleaseSelCriteria_HighestCtsCtrlValue>-1</ReleaseSelCriteria_HighestCtsCtrlValue>"
                 "</Pipe_SoundEngine01_ReleaseSample></ObjectList></Hauptwerk>",
                 "limits.Organ_Hauptwerk_xml", o, m, d),
             "the organ loads");
    const mp::PipeLayer& layer = m.ranks.find(7)->second.pipes.front().layers.front();
    MP_CHECK(layer.attacks.front().velHigh == 127, "an attack's -1 velocity ceiling means any velocity");
    MP_CHECK(mp::selectAttack(layer, mp::NoteStrike{100, 1000, 64}) == 0, "so a loud key finds it");

    mp::NoteRelease staccato{0, 71, 64, 127, 64, 100, 127};
    mp::NoteRelease held{0, 71, 64, 127, 64, 4000, 127};
    MP_CHECK(mp::selectRelease(layer, staccato) == 0, "a short press takes the short release");
    MP_CHECK(mp::selectRelease(layer, held) == 1,
             "a held note takes the release written for any hold time (-1), not none at all");

    // Nancy's order: medium (602 ms), short (284 ms), long. Each note takes
    // the release written for its length, not the first that would do.
    mp::PipeLayer nancy;
    for (int64_t ceiling : {int64_t(602), int64_t(284), int64_t(99999)}) {
      mp::ReleaseSample r;
      r.holdTimeMsHigh = ceiling;
      nancy.releases.push_back(r);
    }
    auto heldFor = [](int64_t ms) { return mp::NoteRelease{0, 71, 64, 127, 64, ms, 127}; };
    MP_CHECK(mp::selectRelease(nancy, heldFor(150)) == 1, "a 150 ms note takes the short release");
    MP_CHECK(mp::selectRelease(nancy, heldFor(400)) == 0, "a 400 ms note takes the medium one");
    MP_CHECK(mp::selectRelease(nancy, heldFor(3000)) == 2, "a held note takes the long one");
  }
};
static ReleaseDefaultLimitTest g_releaseDefaultLimit;

// Rows chosen by a control are bands by ceiling. St. Maximin lists the two
// tunings of a pipe in either order, so the first row that fits would miss the
// low band on a pipe that lists the default first. A layer with no control
// keeps file order.
class ControlBandsTest final : public mp::test::Test {
public:
  ControlBandsTest() : Test("functional.matrix.control-bands", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    const std::string odf =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><o><a>1</a></o></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><o><a>1</a><b>Mixture</b></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\"><o><a>10</a><b>1</b><c>60</c></o>"
        "<o><a>11</a><b>1</b><c>61</c></o></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
        "<o><a>20</a><b>10</b><e>14</e><f>15</f></o>"
        "<Pipe_SoundEngine01_Layer><LayerID>21</LayerID><PipeID>11</PipeID>"
        "<Main_AttackSelCriteria_ContinuousControlID>16</Main_AttackSelCriteria_ContinuousControlID>"
        "<Main_ReleaseSelCriteria_ContinuousControlID>17</Main_ReleaseSelCriteria_ContinuousControlID>"
        "</Pipe_SoundEngine01_Layer></ObjectList></Hauptwerk>";
    MP_CHECK(l.loadFromXmlString(odf, "c.Organ_Hauptwerk_xml", o, m, d), "the definition loads");
    const auto& pipes = m.ranks[1].pipes;
    MP_CHECK(pipes.size() == 2 && pipes[0].layers.size() == 1 && pipes[1].layers.size() == 1,
             "both pipes keep their layer");
    MP_CHECK(pipes[0].layers[0].attackSelectControlId == 14 &&
                 pipes[0].layers[0].releaseSelectControlId == 15,
             "a compact layer names its controls in e and f");
    MP_CHECK(pipes[1].layers[0].attackSelectControlId == 16 &&
                 pipes[1].layers[0].releaseSelectControlId == 17,
             "a long layer names them in full");

    mp::PipeLayer tuning;
    tuning.attacks.resize(2);
    tuning.attacks[1].ctsHigh = 50;
    const auto attackAt = [](const mp::PipeLayer& layer, int value) {
      return mp::selectAttack(layer, mp::NoteStrike{64, 1000, value});
    };
    MP_CHECK(attackAt(tuning, 126) == 0, "above the band sounds the default row");
    MP_CHECK(attackAt(tuning, 1) == 1, "inside it sounds the low row, though listed second");
    MP_CHECK(attackAt(tuning, 50) == 1, "a ceiling is inclusive");

    mp::PipeLayer takes;
    takes.attacks.resize(3);
    takes.attacks[1].ctsHigh = 43;
    takes.attacks[2].ctsHigh = 85;
    MP_CHECK(attackAt(takes, 20) == 1 && attackAt(takes, 60) == 2 && attackAt(takes, 100) == 0,
             "three takes, one for each band, as Nowa Ruda writes its noises");

    mp::PipeLayer plain;
    plain.attacks.resize(2);
    MP_CHECK(mp::selectAttack(plain, mp::NoteStrike{}) == 0,
             "with no control the first row that fits sounds");

    mp::PipeLayer releases;
    releases.releases.resize(2);
    releases.releases[1].ctsHigh = 64;
    mp::NoteRelease up;
    up.ctsValue = 100;
    MP_CHECK(mp::selectRelease(releases, up) == 0, "a release above the band takes the default");
    up.ctsValue = 30;
    MP_CHECK(mp::selectRelease(releases, up) == 1, "and inside it the low row");
    releases.releases[0].holdTimeMsHigh = 300;
    up.holdTimeMs = 100;
    MP_CHECK(mp::selectRelease(releases, up) == 0, "the tighter hold time still comes first");
    up.holdTimeMs = 500;
    MP_CHECK(mp::selectRelease(releases, up) == 1, "and a long note leaves it behind");
  }
};
static ControlBandsTest g_controlBands;

class MatrixCoverageQueryTest final : public mp::test::Test {
public:
  MatrixCoverageQueryTest()
    : Test("functional.matrix.coverage-query", Category::Functional) {}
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
                 "<ObjectList ObjectType=\"Sample\">"
                 "<Sample><SampleID>1</SampleID><SampleFilename>a.wav</SampleFilename></Sample>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Rank\">"
                 "<Rank><RankID>7</RankID><Name>R</Name></Rank>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01\">"
                 "<Pipe_SoundEngine01><PipeID>70</PipeID><RankID>7</RankID>"
                 "<NormalMIDINoteNumber>60</NormalMIDINoteNumber></Pipe_SoundEngine01>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_Layer\">"
                 "<Pipe_SoundEngine01_Layer><LayerID>70</LayerID><PipeID>70</PipeID>"
                 "</Pipe_SoundEngine01_Layer>"
                 "</ObjectList>"
                 "<ObjectList ObjectType=\"Pipe_SoundEngine01_AttackSample\">"
                 "<Pipe_SoundEngine01_AttackSample><UniqueID>71</UniqueID>"
                 "<LayerID>70</LayerID><SampleID>1</SampleID>"
                 "<AttackSelCriteria_HighestVelocity>60</AttackSelCriteria_HighestVelocity>"
                 "</Pipe_SoundEngine01_AttackSample>"
                 "</ObjectList></Hauptwerk>",
                 "gap.Organ_Hauptwerk_xml", o, m, d),
             "gapped organ must load (queries report, never fail)");
    MP_CHECK(d.layersUncoveredVelocity.size() == 1 &&
                 d.layersUncoveredVelocity.front() == 70,
             "velocity gap above 60 reported for layer 70");
  }
};

static MatrixSelectionTest g_matrix;
static MatrixCoverageQueryTest g_matrixCoverage;
static PipeReserveStressTest g_reserveStress;
static DisplayEmptyTest g_displayEmpty;
static DisplayTextTest g_displayText;
static MidiChannelExclusiveTest g_midiChannelExclusive;
static MidiMapRepairTest g_midiMapRepair;
static MidiMapHeadingsTest g_midiMapHeadings;
static BasePitchZeroTest g_basePitchZero;
static SamplePitchRouteTest g_samplePitchRoute;
static SampleFileNameNoteTest g_sampleFileNameNote;
static SamplePitchCodeParsedTest g_samplePitchCodeParsed;
static FixtureCombinationsTest g_combinations;
static CombinationDanglingTest g_combDangling;
static CodmStructuralTest g_codmStruct;
static CodmExample2Test g_codmEx2;
static CodmFileFormatTest g_codmFormat;
// The producer's output trim. Every set on disk declares one and they span a
// far wider range than a spot check suggests: Friesach -13 dB to Lipiny +12,
// with Melcer writing its +12 as "1.2e+1". Ignoring the field leaves a 25 dB
// step between sets that the producers put it there to remove.
class AudioOutTrimTest final : public mp::test::Test {
public:
  AudioOutTrimTest()
    : Test("functional.odf.audio-out-trim", Category::Functional) {}

  static double trimFrom(const char* generalBody) {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    const std::string xml =
        std::string("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
                    "<ObjectList ObjectType=\"_General\"><_General>") +
        generalBody + "</_General></ObjectList></Hauptwerk>";
    l.loadFromXmlString(xml.c_str(), "a.Organ_Hauptwerk_xml", o, m, d);
    return m.audioOutputTrimDb;
  }

  void run() override {
    MP_CHECK(trimFrom("<Identification_Name>X</Identification_Name>") == 0.0,
             "a set that declares no trim is not trimmed");
    MP_CHECK(trimFrom("<AudioOut_AmplitudeLevelAdjustDecibels>2"
                      "</AudioOut_AmplitudeLevelAdjustDecibels>") == 2.0,
             "a positive trim is read (Azzio declares +2)");
    MP_CHECK(trimFrom("<AudioOut_AmplitudeLevelAdjustDecibels>-4"
                      "</AudioOut_AmplitudeLevelAdjustDecibels>") == -4.0,
             "a negative trim is read (Raszczyce declares -4)");
    MP_CHECK(trimFrom("<AudioOut_AmplitudeLevelAdjustDecibels>-1.5"
                      "</AudioOut_AmplitudeLevelAdjustDecibels>") == -1.5,
             "a fractional trim keeps its fraction");
    // Melcer writes its +12 dB as "1.2e+1". A parser that stopped at the 'e'
    // would read 1.2 and be quietly 11 dB wrong -- the kind of defect that
    // sounds like a mastering choice rather than a bug.
    MP_CHECK(trimFrom("<AudioOut_AmplitudeLevelAdjustDecibels>1.2e+1"
                      "</AudioOut_AmplitudeLevelAdjustDecibels>") == 12.0,
             "scientific notation is read as the number it is");
  }
};

// The mixer's two roadmap queries. Neither can be answered from the organ
// file: not one set on disk declares an audio-routing object, so what is being
// checked is whether the PLAYER's routing covers the organ they loaded.
// The engine side of the mixer: a voice must render into exactly one bus.
// Both axes are filtered independently, so the test that matters is that they
// AND rather than override each other — a rank in the Swell is enclosed by the
// Swell shades whichever output pair it is sent to.
class MixBusRenderTest final : public mp::test::Test {
public:
  MixBusRenderTest()
    : Test("functional.mixer.bus-render", Category::Functional) {}

  // Four voices across two enclosures and two mixer buses, one per corner, so
  // every combination is distinguishable.
  struct Corner { int enclosure, mix; };

  // A FRESH engine per measurement. Rendering advances every voice's cursor,
  // so two renders of "the same" thing read different parts of the sample and
  // any comparison between them is meaningless.
  static double energy(voicetest::Fixture& f, int enclosure, int mix) {
    static const Corner corners[] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};
    mp::VoiceEngine e;
    e.prepare(48000.0, 64, 1);
    e.setSampleProvider(f.provider());
    uint64_t noteId = 1;
    for (const auto& c : corners) {
      mp::VoiceStart s;
      s.pipe = &f.pipe;
      s.layer = &f.pipe.layers[0];
      s.busIndex = c.enclosure;
      s.mixBus = c.mix;
      e.startVoice(s, noteId++);
    }

    const int frames = 64;
    std::vector<float> buf(static_cast<size_t>(frames), 0.0f);
    float* planes[1] = {buf.data()};
    e.beginBlock();
    e.render(planes, 1, frames, enclosure, mix);
    double sum = 0.0;
    for (float v : buf) sum += std::abs(v);
    return sum;
  }

  void run() override {
    voicetest::Fixture f;
    static const Corner corners[] = {{0, 0}, {0, 1}, {1, 0}, {1, 1}};

    // Each corner on its own carries signal ...
    const double one = energy(f, 0, 0);
    MP_CHECK(one > 0.0, "one enclosure and one mix bus renders something");
    for (const auto& c : corners)
      MP_CHECK(energy(f, c.enclosure, c.mix) > 0.0,
               "every corner renders on its own filter pair");

    // ... and the two filters AND rather than either one winning. If mixBus
    // were ignored, asking for enclosure 0 would return both of its voices —
    // which is exactly what a routing axis that silently does nothing looks
    // like.
    const double bothOfEnclosure0 = energy(f, 0, -1);
    MP_CHECK(bothOfEnclosure0 > one * 1.5,
             "enclosure 0 unfiltered by mix bus carries both its voices");

    // The four corners must partition the whole: no voice rendered twice,
    // none missed.
    double parts = 0.0;
    for (const auto& c : corners) parts += energy(f, c.enclosure, c.mix);
    const double whole = energy(f, -1, -1);
    MP_CHECK(std::abs(parts - whole) < whole * 1e-6,
             "the corners sum to the unfiltered render");

    // A bus nobody is on is silent rather than a fallback to everything — the
    // mistake that would make routing look like it works while every voice
    // played out of every output.
    MP_CHECK(energy(f, 0, 7) == 0.0, "an unused mix bus renders silence");
  }
};

// Voicing. The two levels ADD, which is the decision worth pinning: if a pipe
// override replaced its rank's trim, retuning one sour note would silently
// throw away "this whole Mixture is 3 dB too loud".
class VoicingTest final : public mp::test::Test {
public:
  VoicingTest() : Test("functional.voicing.set", Category::Functional) {}

  void run() override {
    mp::VoicingSet v;
    MP_CHECK(v.empty(), "an unvoiced organ is empty, so note-on skips the lookup");

    mp::PipeVoicing rank;
    rank.gainDb = -3.0f;
    v.setRank(201, rank);
    mp::PipeVoicing one;
    one.tuningCents = -8.0f;
    v.setPipe(301, one);
    MP_CHECK(!v.empty(), "and stops being empty once something is set");

    // --- the two levels add ----------------------------------------------
    const auto eff = v.effective(201, 301);
    MP_CHECK(eff.gainDb == -3.0f, "the rank trim reaches the pipe");
    MP_CHECK(eff.tuningCents == -8.0f, "as does the pipe's own tuning");

    mp::PipeVoicing both;
    both.gainDb = -2.0f;
    v.setPipe(302, both);
    MP_CHECK(v.effective(201, 302).gainDb == -5.0f,
             "a pipe adjustment ADDS to its rank's, it does not replace it");

    // A pipe in a rank with no trim is just itself.
    MP_CHECK(v.effective(999, 302).gainDb == -2.0f,
             "a pipe under an unvoiced rank carries only its own");
    MP_CHECK(v.effective(999, 999).isNeutral(),
             "and an untouched pipe under an untouched rank is neutral");

    // --- putting it back removes it, rather than storing a zero -----------
    // Otherwise a file fills with zero rows and a forgotten experiment looks
    // exactly like a deliberate neutral setting.
    v.setPipe(301, mp::PipeVoicing{});
    MP_CHECK(v.pipes().count(301) == 0, "a neutral setting erases its entry");
    MP_CHECK(v.effective(201, 301).tuningCents == 0.0f, "and stops applying");

    // --- cents are a ratio -----------------------------------------------
    MP_CHECK(mp::centsRatio(0.0) == 1.0, "no detune is exactly unity");
    MP_CHECK(std::abs(mp::centsRatio(1200.0) - 2.0) < 1e-12,
             "an octave up doubles the ratio");
    MP_CHECK(std::abs(mp::centsRatio(-1200.0) - 0.5) < 1e-12,
             "an octave down halves it");
    // The number a player actually types. 10 cents flat is a slow beat, not a
    // wrong note, and the ratio has to be close to 1 for that to be true.
    MP_CHECK(std::abs(mp::centsRatio(-10.0) - 0.9942404) < 1e-6,
             "ten cents flat is 0.9942404");

    // --- A/B ---------------------------------------------------------------
    mp::VoicingAB ab;
    mp::PipeVoicing loud;
    loud.gainDb = 6.0f;
    ab.live().setRank(201, loud);
    MP_CHECK(ab.live().rank(201).gainDb == 6.0f, "A holds what was set");
    ab.swap();
    MP_CHECK(ab.live().empty(), "B starts empty, so the swap is audible");
    ab.swap();
    MP_CHECK(ab.live().rank(201).gainDb == 6.0f, "and swapping back restores A");

    // Copying across is what makes B a variation rather than a comparison
    // against silence.
    ab.copyToOther();
    ab.swap();
    MP_CHECK(ab.live().rank(201).gainDb == 6.0f,
             "the other slot starts from this one");
    mp::PipeVoicing louder;
    louder.gainDb = 9.0f;
    ab.live().setRank(201, louder);
    ab.swap();
    MP_CHECK(ab.live().rank(201).gainDb == 6.0f,
             "and editing B leaves A alone");
  }
};

// The view of every pipe of a rank (#849): a drag draws a straight stroke
// across the columns, and every pipe it passes takes its place on the line.
class VoicingPipeStrokeTest final : public mp::test::Test {
public:
  VoicingPipeStrokeTest() : Test("functional.voicing.pipe-stroke", Category::Functional) {}

  void run() override {
    const std::vector<mp::Id> pipes{301, 302, 303, 304, 305};
    mp::VoicingSet v;
    mp::PipeVoicing tuned;
    tuned.tuningCents = 4.0f;
    v.setPipe(302, tuned);

    // From the first pipe at -4 dB to the last at 0: the three between are
    // on the line, though the mouse only reported the ends.
    mp::drawPipeStroke(v, pipes, 0, -4.0f, 4, 0.0f, mp::VoicingField::Level);
    MP_CHECK(v.pipe(301).gainDb == -4.0f && v.pipe(302).gainDb == -3.0f && v.pipe(303).gainDb == -2.0f &&
                 v.pipe(304).gainDb == -1.0f,
             "every pipe the stroke passes takes its place on the line");
    MP_CHECK(v.pipes().count(305) == 0, "a pipe drawn to 0 stays unvoiced");
    MP_CHECK(v.pipe(302).tuningCents == 4.0f, "the level drawn leaves the pipe's tuning alone");

    // Right to left, as a drag back across the rank goes.
    mp::drawPipeStroke(v, pipes, 3, 10.0f, 1, 0.0f, mp::VoicingField::Tuning);
    MP_CHECK(v.pipe(304).tuningCents == 10.0f && v.pipe(303).tuningCents == 5.0f && v.pipe(302).tuningCents == 0.0f,
             "a stroke drawn leftwards fills the same way");
    MP_CHECK(v.pipe(301).tuningCents == 0.0f && v.pipe(305).tuningCents == 0.0f,
             "the pipes beyond its ends are left as they were");
    MP_CHECK(v.pipe(304).gainDb == -1.0f, "and the tuning drawn leaves the level alone");

    // Tenths, the steps the sliders show.
    mp::drawPipeStroke(v, pipes, 0, 0.0f, 2, 1.0f, mp::VoicingField::Level);
    MP_CHECK(v.pipe(302).gainDb == 0.5f, "a value between lands on a tenth");
    mp::drawPipeStroke(v, pipes, 0, 0.0f, 2, 0.22f, mp::VoicingField::Level);
    MP_CHECK(std::abs(v.pipe(302).gainDb - 0.1f) < 1e-6f && std::abs(v.pipe(303).gainDb - 0.2f) < 1e-6f,
             "a place between lands on its nearest tenth");

    // One pipe, and the ends past the rank, as a drag off its edge reports.
    mp::drawPipeStroke(v, pipes, 9, -2.0f, 9, -2.0f, mp::VoicingField::Level);
    MP_CHECK(v.pipe(305).gainDb == -2.0f, "a place past the last pipe is the last pipe");
    mp::drawPipeStroke(v, {}, 0, 1.0f, 3, 1.0f, mp::VoicingField::Level);
    MP_CHECK(true, "a rank with no pipes takes no stroke");
  }
};

// What a voicing change reaches (#848): a stop's, a division's or a chest's
// ranks, and in them the whole rank, one pipe, or one side of the chest.
class VoicingSelectionTest final : public mp::test::Test {
public:
  VoicingSelectionTest() : Test("functional.voicing.selection", Category::Functional) {}

  void run() override {
    mp::OrganModel m;
    // Two ranks of four pipes, C to D#, on two chests; a third rank on the
    // second chest alone.
    for (const mp::Id r : {201, 202, 203}) {
      mp::Rank rank;
      rank.rankId = r;
      for (int k = 0; k < 4; ++k) {
        mp::Pipe p;
        p.pipeId = r * 10 + k;
        p.midiNote = 36 + k;
        p.windSourceCompartmentId = r == 201 ? 1 : 2;
        rank.pipes.push_back(p);
      }
      m.ranks[r] = rank;
    }
    m.wind[1].name = "Hoofdwerk";
    m.wind[2].name = "Rugwerk";
    m.divisions[801].name = "G";
    m.divisions[802].name = "P";
    auto stop = [&](mp::Id id, mp::Id division, std::vector<mp::Id> ranks) {
      mp::Stop s;
      s.stopId = id;
      s.divisionId = division;
      for (const mp::Id r : ranks) {
        mp::StopRankEntry e;
        e.rankId = r;
        s.ranks.push_back(e);
      }
      m.stops[id] = s;
    };
    stop(901, 801, {202, 201, 202});
    stop(902, 801, {203});
    stop(903, 802, {999});

    MP_CHECK((mp::ranksOfStop(m, 901) == std::vector<mp::Id>{202, 201}),
             "a stop's ranks in its own order, each once");
    MP_CHECK(mp::ranksOfStop(m, 903).empty(), "a rank the organ does not have is left out");
    MP_CHECK((mp::ranksOfDivision(m, 801) == std::vector<mp::Id>{201, 202, 203}), "a division's ranks by id");
    {
      // What its tremulant swaps in, then the ranks behind its pallets.
      auto more = m;
      auto& flute = more.stops[902];
      flute.ranks.front().alternateRankId = 202;
      flute.palletRanks = {201, 203};
      MP_CHECK((mp::ranksOfStop(more, 902) == std::vector<mp::Id>{203, 202, 201}), "a stop's ranks, every one it sounds");
    }
    const auto chests = mp::windchestRanks(m);
    MP_CHECK(chests.size() == 2 && (chests.at("Hoofdwerk") == std::vector<mp::Id>{201}) &&
                 (chests.at("Rugwerk") == std::vector<mp::Id>{202, 203}),
             "the chests by the compartments the pipes draw from");

    mp::VoicingTarget t;
    t.ranks = {201, 202};
    t.scope = mp::VoicingScope::CSide;
    MP_CHECK((mp::pipesOf(m, t) == std::vector<std::pair<mp::Id, mp::Id>>{{201, 2010}, {201, 2012}, {202, 2020}, {202, 2022}}),
             "the C side is C and D of each rank");
    t.scope = mp::VoicingScope::CSharpSide;
    MP_CHECK(mp::pipesOf(m, t).size() == 4 && mp::pipesOf(m, t).front().second == 2011, "the C# side the others");
    t.scope = mp::VoicingScope::Pipe;
    t.note = 38;
    MP_CHECK((mp::pipesOf(m, t) == std::vector<std::pair<mp::Id, mp::Id>>{{201, 2012}, {202, 2022}}),
             "one pipe is the pipe at that note of each rank");

    // A level for both ranks leaves their different tunings alone.
    mp::VoicingSet v;
    mp::PipeVoicing tuned;
    tuned.tuningCents = 5.0f;
    v.setRank(202, tuned);
    t.scope = mp::VoicingScope::Rank;
    mp::PipeVoicing level;
    level.gainDb = -2.0f;
    mp::setVoicing(v, m, t, level, mp::kVoicingLevel);
    MP_CHECK(v.rank(201).gainDb == -2.0f && v.rank(202).gainDb == -2.0f, "every rank takes the level");
    MP_CHECK(v.rank(201).tuningCents == 0.0f && v.rank(202).tuningCents == 5.0f, "and keeps its own tuning");
    MP_CHECK(mp::shownVoicing(v, m, t).gainDb == -2.0f, "the sliders show the first rank");

    // One side: every pipe on it, its level and its shelves (#1188); no pan.
    t.scope = mp::VoicingScope::CSharpSide;
    mp::PipeVoicing side;
    side.gainDb = 1.5f;
    side.brightnessDb = 6.0f;
    side.balance = 0.5f;
    mp::setVoicing(v, m, t, side, mp::kVoicingLevel | mp::kVoicingBrightness | mp::kVoicingPan);
    MP_CHECK(v.pipe(2011).gainDb == 1.5f && v.pipe(2023).gainDb == 1.5f, "the C# pipes take the level");
    MP_CHECK(v.pipe(2011).brightnessDb == 6.0f, "and a treble shelf of their own");
    MP_CHECK(v.pipe(2011).balance == 0.0f, "a pipe takes no pan of its own");
    MP_CHECK(v.pipes().count(2010) == 0 && v.pipes().count(2030) == 0, "the C pipes and the rank not chosen stay");

    // A step keeps the group's shape.
    MP_CHECK(mp::stepVoicing(v, m, t, mp::VoicingField::Level, -0.5f, 12.0f), "a step is taken");
    MP_CHECK(v.pipe(2011).gainDb == 1.0f, "each pipe moves from where it stands");
    t.scope = mp::VoicingScope::Rank;
    MP_CHECK(mp::stepVoicing(v, m, t, mp::VoicingField::Tuning, 1.0f, 50.0f), "a step on the ranks");
    MP_CHECK(v.rank(201).tuningCents == 1.0f && v.rank(202).tuningCents == 6.0f, "each rank from its own tuning");
    t.ranks.clear();
    MP_CHECK(!mp::stepVoicing(v, m, t, mp::VoicingField::Level, 0.5f, 12.0f), "nothing chosen takes no step");
  }
};

// Favourites. A slot number is something a thumb piston can be mapped to; a
// path is not. So the numbering is the feature, and the tests are about the
// numbering holding still.
class FavouritesTest final : public mp::test::Test {
public:
  FavouritesTest() : Test("functional.favourites.bank", Category::Functional) {}

  void run() override {
    mp::FavouriteBank bank;
    MP_CHECK(bank.count() == 0, "a new bank is empty");
    MP_CHECK(bank.firstFree() == 1, "and the first free slot is 1, not 0");
    MP_CHECK(bank.at(1).empty(), "an unset slot reads as empty");

    // --- bounds are answered, never crashed through -----------------------
    MP_CHECK(!bank.valid(0) && !bank.valid(65), "slots run 1..64");
    MP_CHECK(bank.at(0).empty() && bank.at(65).empty() && bank.at(-3).empty(),
             "an out-of-range slot reads empty rather than reading memory");
    bank.set(0, {"nowhere", "x"});
    bank.set(99, {"nowhere", "x"});
    MP_CHECK(bank.count() == 0, "and writing out of range stores nothing");

    // --- gaps are part of the layout --------------------------------------
    // Renumbering to close a gap would move every slot a player had learned,
    // which is the one thing a numbered bank must never do.
    bank.set(1, {"Raszczyce", "D:/organs/Raszczyce/x.xml"});
    bank.set(5, {"Cracow", "D:/organs/Cracow/y.xml"});
    MP_CHECK(bank.count() == 2, "two slots used");
    MP_CHECK((bank.used() == std::vector<int>{1, 5}), "reported in slot order");
    MP_CHECK(bank.firstFree() == 2, "the first free slot is the gap");
    bank.clear(1);
    MP_CHECK(bank.at(5).name == "Cracow",
             "clearing slot 1 does not move slot 5");
    MP_CHECK(bank.firstFree() == 1, "and frees slot 1 for reuse");

    // --- the same thing twice is the same thing ---------------------------
    MP_CHECK(bank.slotOf("D:/organs/Cracow/y.xml") == 5,
             "an entry is found by its target");
    MP_CHECK(bank.slotOf("D:/organs/nothing.xml") == 0,
             "and an absent one reports 0, which is not a slot");
    bank.set(9, {"A different name", "D:/organs/Cracow/y.xml"});
    MP_CHECK(bank.slotOf("D:/organs/Cracow/y.xml") == 5,
             "a duplicate target still resolves to the FIRST slot holding it");

    // --- dragged into place, and sorted by use (#843) -------------------------
    mp::FavouriteBank order;
    order.set(1, {"a", "ta"});
    order.set(3, {"b", "tb"});
    order.set(9, {"c", "tc"});
    MP_CHECK(order.moveToPlace(1, 2) && order.at(1).name == "b" && order.at(3).name == "c" && order.at(9).name == "a",
             "dragged to the end, the first goes last and the others close up");
    MP_CHECK(order.at(2).empty() && order.count() == 3, "and the gaps stay where they are");
    MP_CHECK(order.moveToPlace(9, 0) && order.at(1).name == "a" && order.at(3).name == "b",
             "dragged to the top, it comes back");
    MP_CHECK(!order.moveToPlace(1, 0) && !order.moveToPlace(2, 0), "its own place or an empty slot moves nothing");
    MP_CHECK(order.moveToPlace(3, 99) && order.at(9).name == "b", "a place past the end is the end");
    order.markUsed("tc", 100);
    order.markUsed("ta", 200);
    order.markUsed("ta", 300);
    order.markUsed("not here", 400);
    MP_CHECK(order.ordered(mp::FavouriteSort::LastUsed) == std::vector<int>({1, 3, 9}),
             "last used shows the latest first");
    order.markUsed("tc", 500);
    order.markUsed("tc", 600);
    MP_CHECK(order.ordered(mp::FavouriteSort::LastUsed).front() == 3, "and follows a later opening");
    MP_CHECK(order.ordered(mp::FavouriteSort::MostUsed).front() == 3 && order.at(3).uses == 3,
             "most used counts the openings");
    MP_CHECK(order.ordered(mp::FavouriteSort::Slot) == order.used(), "slot order is the slots");

    // --- full ---------------------------------------------------------------
    mp::FavouriteBank full;
    for (int i = 1; i <= mp::kFavouriteSlots; ++i)
      full.set(i, {"x", "t" + std::to_string(i)});
    MP_CHECK(full.count() == mp::kFavouriteSlots, "64 slots fill");
    MP_CHECK(full.firstFree() == 0,
             "a full bank reports 0 rather than overwriting slot 1");

    // --- the three banks are separate -------------------------------------
    mp::Favourites f;
    f.bank(mp::FavouriteKind::Organ).set(1, {"organ", "o"});
    f.bank(mp::FavouriteKind::Temperament).set(1, {"temp", "t"});
    MP_CHECK(f.organs.at(1).name == "organ" && f.temperaments.at(1).name == "temp",
             "slot 1 of one bank is not slot 1 of another");
    MP_CHECK(f.combinationSets.at(1).empty(), "and the third is untouched");

    // A key from a newer build must cost one favourite, not the whole file.
    MP_CHECK(mp::Favourites::kindFromKey("temperament") ==
                 mp::FavouriteKind::Temperament, "known keys round-trip");
    MP_CHECK(mp::Favourites::kindFromKey("something-new") ==
                 mp::FavouriteKind::Organ, "an unknown key falls back");
  }
};

class MixerRoutingTest final : public mp::test::Test {
public:
  MixerRoutingTest()
    : Test("functional.mixer.routing", Category::Functional) {}

  static mp::OrganModel threeRanks() {
    mp::OrganModel m;
    for (mp::Id id : {201u, 202u, 203u}) {
      mp::Rank r;
      r.rankId = id;
      m.ranks[id] = r;
    }
    return m;
  }

  void run() override {
    const auto model = threeRanks();

    // --- an unconfigured organ is audible ---------------------------------
    // The point of falling back to simple routing. A rank nobody has routed
    // yet must still speak, or a fresh organ is indistinguishable from a
    // broken engine.
    {
      auto c = mp::MixerConfig::stereoDefault();
      const auto r = c.routingFor(201);
      MP_CHECK(std::holds_alternative<mp::BusId>(r.perspectives[0].dest),
               "an unrouted rank falls back to a direct bus");
      MP_CHECK(std::get<mp::BusId>(r.perspectives[0].dest) == mp::BusId{1},
               "and that bus is the first one");
      const auto d = mp::validateMixer(model, c);
      MP_CHECK(d.unroutedRanks.empty(), "so nothing reports as unrouted");
      MP_CHECK(d.busesWithoutOutput.empty(),
               "and the default bus has device channels");
      MP_CHECK(d.clean(), "a default config is clean");
    }

    // --- bus-unrouted-rank ------------------------------------------------
    {
      auto c = mp::MixerConfig::stereoDefault();
      mp::RankRouting silent;
      silent.rankId = 202;
      silent.perspectives[0].dest = mp::BusId{0}; // deliberately nowhere
      c.rankRoutings[202] = silent;

      const auto d = mp::validateMixer(model, c);
      MP_CHECK(d.unroutedRanks.size() == 1 && d.unroutedRanks[0] == 202,
               "a rank routed to no bus is reported, and only that rank");
      MP_CHECK(!d.clean(), "and the config is not clean");
    }

    // An empty group is the same silence by a different route, and the more
    // likely one: the player made a group and never filled it.
    {
      auto c = mp::MixerConfig::stereoDefault();
      c.groups.push_back(mp::BusGroup{5, {}});
      mp::RankRouting grouped;
      grouped.rankId = 203;
      grouped.perspectives[0].dest = 5;
      c.rankRoutings[203] = grouped;
      MP_CHECK(mp::validateMixer(model, c).unroutedRanks ==
                   std::vector<mp::Id>{203},
               "a rank routed to an empty group is unrouted");
    }

    // --- a stale reference is not the same as no reference ----------------
    // A bus deleted under a routing. Falling back silently would hide the
    // deletion, which is how a rank goes quiet for a reason nobody can see.
    {
      auto c = mp::MixerConfig::stereoDefault();
      mp::RankRouting stale;
      stale.rankId = 201;
      stale.perspectives[0].dest = mp::BusId{97}; // never defined
      c.rankRoutings[201] = stale;

      const auto d = mp::validateMixer(model, c);
      MP_CHECK(d.ranksRoutedToMissingBus == std::vector<mp::Id>{201},
               "a routing to a missing bus is reported as stale");
      MP_CHECK(d.unroutedRanks.empty(),
               "and NOT as unrouted -- they are different faults");
    }

    // --- a bus that reaches no device -------------------------------------
    {
      auto c = mp::MixerConfig::stereoDefault();
      mp::MixerBus orphan;
      orphan.id = mp::BusId{9};
      c.buses.push_back(orphan); // no device channels
      const auto d = mp::validateMixer(model, c);
      MP_CHECK(d.busesWithoutOutput == std::vector<int>{9},
               "a bus with no output is reported");
    }

    // --- reports are stable -----------------------------------------------
    // Ranks live in an unordered_map, whose order is not stable across builds.
    // A diagnostic that reshuffles between runs cannot be diffed.
    {
      auto c = mp::MixerConfig::stereoDefault();
      for (mp::Id id : {201u, 202u, 203u}) {
        mp::RankRouting r;
        r.rankId = id;
        r.perspectives[0].dest = mp::BusId{0};
        c.rankRoutings[id] = r;
      }
      const auto d = mp::validateMixer(model, c);
      MP_CHECK(d.unroutedRanks == (std::vector<mp::Id>{201, 202, 203}),
               "unrouted ranks come back in id order");
    }

    // --- allocation still spreads a chord ---------------------------------
    // Why groups exist: adjacent keys must not pile onto one bus, or a chord
    // loses the separation the multiple outputs were for.
    {
      mp::BusGroup g{5, {mp::BusId{1}, mp::BusId{2}, mp::BusId{3}}};
      const auto a = mp::allocateBus(g, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0);
      const auto b = mp::allocateBus(g, 61, 201, mp::AllocationAlgorithm::StaticChromatic, 0);
      MP_CHECK(a != b, "adjacent keys land on different buses");
      MP_CHECK(mp::allocateBus(g, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0) == a,
               "and the same key always lands on the same one");
      MP_CHECK(mp::allocateBus(mp::BusGroup{6, {}}, 60, 201,
                               mp::AllocationAlgorithm::StaticChromatic, 0) == mp::BusId{0},
               "an empty group allocates nothing rather than crashing");
    }
  }
};

class MissingGeneralTest final : public mp::test::Test {
public:
  MissingGeneralTest()
    : Test("functional.odf.missing-general", Category::Functional) {}
  void run() override {
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    const bool ok = l.loadFromXmlString(
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>1</RankID><Name>X</Name></Rank></ObjectList>"
        "</Hauptwerk>",
        "a.Organ_Hauptwerk_xml", o, m, d);
    MP_CHECK(!ok, "full ODF without _General must fail (M1.1 required table)");
    bool found = false;
    for (const auto& e : d.errors)
      if (e.find("_General") != std::string::npos) found = true;
    MP_CHECK(found, "error must name the missing _General table");
  }
};

class FixturePipeworkTest final : public mp::test::Test {
public:
  FixturePipeworkTest()
    : Test("functional.fixtures.pipework", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
             "minimal fixture must load");
    MP_CHECK(d.errors.empty(), "minimal fixture must load error-free");
    MP_CHECK(m.organName == "Masterpiece Test Church", "organ name parsed");
    MP_CHECK(m.uniqueOrganId == 90001, "unique organ ID parsed");
    MP_CHECK(m.basePitchHz > 439.9 && m.basePitchHz < 440.1, "base pitch parsed");
    MP_CHECK(m.samples.size() == 2, "two samples registered");
    MP_CHECK(m.ranks.size() == 1, "one rank registered");
    const auto rankIt = m.ranks.find(201);
    MP_CHECK(rankIt != m.ranks.end(), "rank 201 present");
    MP_CHECK(rankIt->second.name == "Test Principal 8", "rank name parsed");
    MP_CHECK(rankIt->second.pipes.size() == 1, "one pipe linked into rank");
    const mp::Pipe& pipe = rankIt->second.pipes.front();
    MP_CHECK(pipe.pipeId == 301, "pipe ID parsed");
    MP_CHECK(pipe.midiNote == 36, "pipe MIDI note parsed");
    MP_CHECK(pipe.layers.size() == 1, "one layer linked into pipe");
    const mp::PipeLayer& layer = pipe.layers.front();
    MP_CHECK(layer.layerId == 401, "layer ID parsed");
    MP_CHECK(layer.attacks.size() == 1, "one attack linked into layer");
    MP_CHECK(layer.attacks.front().sample.fileName == "001-C.wav",
             "attack sample resolved to registry filename");
    MP_CHECK(layer.attacks.front().velHigh == 127, "attack velocity ceiling parsed");
    MP_CHECK(layer.releases.size() == 1, "one release linked into layer");
    MP_CHECK(layer.releases.front().sample.fileName == "001-C_Trem.wav",
             "release sample resolved to registry filename");
  }
};

// Choosing stops on an organ nobody wrote a preset for.
//
// The names here are not invented: they are the vocabulary actually observed
// across the libraries on hand -- Dutch (Prestant/Holpijp/Mixtuur), French
// (Montre/Bourdon/Plein Jeu), German (Principal/Gedackt/Krummhorn). A
// classifier that only works in the language it was written in does not work.
class RegistrationTest final : public mp::test::Test {
public:
  RegistrationTest() : Test("functional.registration.choose", Category::Functional) {}

  // divisionId 1 = Great, 2 = Swell, 3 = Pedal.
  static void addStop(mp::OrganModel& m, mp::Id id, mp::Id div, const char* name) {
    mp::Stop s;
    s.stopId = id;
    s.divisionId = div;
    s.name = name;
    m.stops[id] = s;
  }

  void run() override {
    using mp::StopFamily;

    // --- the same rank in four languages ----------------------------------
    MP_CHECK(mp::classifyStop("Prestant 8") == StopFamily::Principal, "Dutch principal");
    MP_CHECK(mp::classifyStop("Montre 8") == StopFamily::Principal, "French principal");
    MP_CHECK(mp::classifyStop("Principal 8") == StopFamily::Principal, "German principal");
    MP_CHECK(mp::classifyStop("Open Diapason 8") == StopFamily::Principal, "English principal");
    MP_CHECK(mp::classifyStop("Octaaf 4") == StopFamily::Principal, "an octave is principal-scaled");

    MP_CHECK(mp::classifyStop("Holpijp 8") == StopFamily::Flute, "Dutch stopped flute");
    MP_CHECK(mp::classifyStop("Bourdon 16") == StopFamily::Flute, "French stopped flute");
    MP_CHECK(mp::classifyStop("Gedackt 8") == StopFamily::Flute, "German stopped flute");

    MP_CHECK(mp::classifyStop("Mixtuur IV") == StopFamily::Mixture, "Dutch mixture");
    MP_CHECK(mp::classifyStop("Plein Jeu V") == StopFamily::Mixture, "French mixture");
    MP_CHECK(mp::classifyStop("Scherp III") == StopFamily::Mixture, "and a sharp mixture");

    MP_CHECK(mp::classifyStop("Trompet 8") == StopFamily::Reed, "Dutch reed");
    MP_CHECK(mp::classifyStop("Krummhorn 8") == StopFamily::Reed, "German reed");
    MP_CHECK(mp::classifyStop("Hautbois 8") == StopFamily::Reed, "French reed");
    MP_CHECK(mp::classifyStop("Gamba 8") == StopFamily::String, "a string");

    // --- the ones that look like something they are not -------------------
    // A Cornet is a compound stop, not a reed, however much it sounds like
    // one; a Quintaton is a flute, not a quint.
    MP_CHECK(mp::classifyStop("Cornet V") == StopFamily::Mixture, "a cornet is compound");
    MP_CHECK(mp::classifyStop("Quintaton 16") == StopFamily::Flute, "a quintaton is a flute");
    // A tremulant is a switch that must never be counted as a voice --
    // including in Tutti, which draws literally everything else.
    MP_CHECK(mp::classifyStop("Tremulant") == StopFamily::Effect, "a tremulant is not a voice");
    MP_CHECK(mp::classifyStop("Zimbelstern") == StopFamily::Effect, "nor is a cymbal star");

    // --- accents fold, because builders write them and lists often do not --
    MP_CHECK(mp::classifyStop("Rohrfl\xc3\xb6te 8") == StopFamily::Flute, "accented name");
    MP_CHECK(mp::classifyStop("Rohrfloete 8") == StopFamily::Flute, "and its transliteration");
    MP_CHECK(mp::classifyStop("FL\xc3\x9b" "TE 8") == StopFamily::Flute, "and in capitals");

    // --- pitch ------------------------------------------------------------
    MP_CHECK(mp::stopFootage("Prestant 8") == 8.0, "plain footage");
    MP_CHECK(mp::stopFootage("Subbas 16") == 16.0, "two digits are not read as one");
    MP_CHECK(std::abs(mp::stopFootage("Nasard 2 2/3") - 2.667) < 0.01,
             "a compound pitch is not read as its leading digit");
    MP_CHECK(std::abs(mp::stopFootage("Larigot 1 1/3") - 1.333) < 0.01, "and a larigot");
    MP_CHECK(mp::stopFootage("Mixtuur IV") == 0.0, "a mixture states no pitch");

    // --- a whole organ ----------------------------------------------------
    mp::OrganModel m;
    addStop(m, 10, 1, "Prestant 8");
    addStop(m, 11, 1, "Holpijp 8");
    addStop(m, 12, 1, "Octaaf 4");
    addStop(m, 13, 1, "Octaaf 2");
    addStop(m, 14, 1, "Mixtuur IV");
    addStop(m, 15, 1, "Trompet 8");
    addStop(m, 20, 2, "Gedackt 8");
    addStop(m, 21, 2, "Fluit 4");
    addStop(m, 30, 3, "Subbas 16");
    addStop(m, 31, 3, "Octaafbas 8");
    addStop(m, 40, 1, "Tremulant");

    const auto stops = mp::classifyStops(m);
    MP_CHECK(stops.size() == 11, "every stop is classified, tremulant included");
    // The pedal is found by pitch, not by name: division names are absent
    // here and in several real libraries, and are in the local language when
    // they are present at all.
    MP_CHECK(mp::guessPedalDivision(stops) == 3, "the pedal is the division built lowest");

    auto has = [](const std::vector<mp::Id>& v, mp::Id id) {
      return std::find(v.begin(), v.end(), id) != v.end();
    };

    const auto tutti = mp::chooseRegistration(m, mp::Registration::Tutti);
    MP_CHECK(tutti.size() == 10, "tutti draws everything except the tremulant");
    MP_CHECK(!has(tutti, 40), "and specifically not the tremulant");

    const auto plenum = mp::chooseRegistration(m, mp::Registration::Plenum);
    MP_CHECK(has(plenum, 10) && has(plenum, 12) && has(plenum, 13) && has(plenum, 14),
             "the plenum is the principal chorus 8-4-2 crowned by the mixture");
    MP_CHECK(!has(plenum, 15), "a chorus reed is not part of this plenum");
    MP_CHECK(has(plenum, 30), "with a 16 foot pedal under it");

    const auto chorale = mp::chooseRegistration(m, mp::Registration::Chorale);
    MP_CHECK(chorale.size() == 2, "a chorale prelude is one flute and one pedal stop");
    MP_CHECK(has(chorale, 11) && has(chorale, 30), "the 8 foot flute and the 16 foot pedal");

    const auto trio = mp::chooseRegistration(m, mp::Registration::Trio);
    MP_CHECK(has(trio, 10) && has(trio, 20),
             "a trio contrasts a principal on one manual against a flute on the other");

    const auto solo = mp::chooseRegistration(m, mp::Registration::Solo);
    MP_CHECK(has(solo, 15), "the solo voice is the reed when the organ has one");
    MP_CHECK(has(solo, 20), "accompanied from the second manual");

    // --- an organ that gives the recipes nothing to work with -------------
    // One manual, no reed, no mixture, no pedal. Every recipe must still
    // produce a playable registration: a silent organ and a broken one look
    // exactly alike from the console.
    mp::OrganModel tiny;
    addStop(tiny, 1, 1, "Gedackt 8");
    addStop(tiny, 2, 1, "Tremulant");
    MP_CHECK(mp::guessPedalDivision(mp::classifyStops(tiny)) == 0,
             "an organ with no low division has no pedal to find");
    for (auto style : {mp::Registration::Tutti, mp::Registration::Plenum,
                       mp::Registration::Chorale, mp::Registration::Trio,
                       mp::Registration::Solo}) {
      const auto r = mp::chooseRegistration(tiny, style);
      MP_CHECK(!r.empty(), std::string("a one-stop organ still sounds in ") +
                               mp::registrationName(style));
      MP_CHECK(!has(r, 2), std::string("and never draws the tremulant in ") +
                               mp::registrationName(style));
    }

    // --- the organ that has no 8 foot flute --------------------------------
    // Observed on two of the libraries on hand. Choosing by family first put a
    // Nasard 2 2/3 alone on one and a 4 foot flute alone on the other -- one
    // sour, one an octave high -- when both had an 8 foot principal sitting
    // unused. Pitch is the requirement; family is only the preference.
    MP_CHECK(mp::isMutation(2.667) && mp::isMutation(1.333),
             "a fifth-sounding rank is a mutation");
    MP_CHECK(!mp::isMutation(8.0) && !mp::isMutation(4.0) && !mp::isMutation(16.0),
             "unisons and octaves are not");

    mp::OrganModel odd;
    addStop(odd, 1, 1, "Principal 8");
    addStop(odd, 2, 1, "Nasard 2 2/3");
    addStop(odd, 3, 1, "Flute 4");
    addStop(odd, 4, 3, "Subbass 16");
    const auto ch = mp::chooseRegistration(odd, mp::Registration::Chorale);
    MP_CHECK(has(ch, 1), "with no 8 foot flute, the 8 foot principal carries it");
    MP_CHECK(!has(ch, 2), "and never the mutation");
    MP_CHECK(!has(ch, 3), "nor the 4 foot, which would sound an octave high");

    // --- a stop is never drawn twice --------------------------------------
    // pick() skips what is already chosen; without that, an organ whose only
    // principal is 8 foot would have it selected as the 8, the 4 and the 2.
    mp::OrganModel thin;
    addStop(thin, 1, 1, "Principal 8");
    addStop(thin, 2, 3, "Subbas 16");
    const auto p = mp::chooseRegistration(thin, mp::Registration::Plenum);
    std::vector<mp::Id> uniq = p;
    std::sort(uniq.begin(), uniq.end());
    uniq.erase(std::unique(uniq.begin(), uniq.end()), uniq.end());
    MP_CHECK(uniq.size() == p.size(), "no stop appears twice in a registration");
  }
};

#ifdef MP_TEST_HAS_AUDIO

// A page far smaller than the organ's first page is a panel of its own: the
// GrandOrgue demo's Noises panel, 300 by 160 beside a console of 1007 by 663,
// filled the window at six times its size (#299).
class SmallPageScaleTest final : public mp::test::Test {
public:
  SmallPageScaleTest() : Test("functional.ui.small-page-scale", Category::Functional) {}
  void run() override {
    using R = juce::Rectangle<int>;
    const R area(0, 0, 2014, 1326), first(0, 0, 1007, 663);
    const auto near = [](float a, float b) { return std::abs(a - b) < 0.001f; };
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(first, first, area), 2.0f),
             "the first page fills the area");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 300, 160), first, area), 2.0f),
             "a small panel is magnified as the first page is");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 900, 600), first, area), 1326.0f / 600.0f),
             "a page near the first page's size fills the area as before");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 300, 600), first, area), 1326.0f / 600.0f),
             "a page small one way only fills the area as before");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 300, 160), R(), area), 2014.0f / 300.0f),
             "with no first page measured, the page fills the area");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 300, 160), first, R(0, 0, 150, 80)), 80.0f / 663.0f),
             "in a small area the panel keeps the first page's scale");
    MP_CHECK(near(mp::ui::ConsoleView::fitScale(R(0, 0, 300, 160), R(), R(0, 0, 150, 80)), 0.5f),
             "and a window of its own fits it whole");
  }
};
static SmallPageScaleTest g_smallPageScale;

// A text style's vertical alignment: 1 top, 2 bottom, 3 middle. A style that
// writes 3 hung its text from the top of the box.
class TextVerticalCodesTest final : public mp::test::Test {
public:
  TextVerticalCodesTest() : Test("functional.ui.text-vertical-codes", Category::Functional) {}
  void run() override {
    MP_CHECK(mp::ui::ConsoleView::textInMiddle(3), "3 is the middle");
    MP_CHECK(mp::ui::ConsoleView::textInMiddle(0), "a style that writes none sits in the middle");
    MP_CHECK(!mp::ui::ConsoleView::textInMiddle(1), "1 is the top");
    MP_CHECK(!mp::ui::ConsoleView::textInMiddle(2), "2 is the bottom");
  }
};
static TextVerticalCodesTest g_textVerticalCodes;

// A saved take keeps its length. The file had no tempo event, every reader
// took 120 bpm, and a key held for a second came back held for half of one
// (#394).
class RecordingKeepsLengthTest final : public mp::test::Test {
public:
  RecordingKeepsLengthTest() : Test("functional.midi.recording-keeps-length", Category::Functional) {}
  void run() override {
    mp::MidiRecorder rec;
    rec.prepare(48000.0);
    std::vector<mp::MidiRecorder::Playback> out;
    rec.startRecording();
    juce::MidiBuffer b;
    b.addEvent(juce::MidiMessage::noteOn(1, 60, 0.8f), 0);
    rec.process(b, 480, out);
    for (int i = 1; i < 100; ++i) {  // a second at 48 kHz, in blocks of 480
      b.clear();
      rec.process(b, 480, out);
    }
    b.clear();
    b.addEvent(juce::MidiMessage::noteOff(1, 60), 0);
    rec.process(b, 480, out);
    rec.stopRecording();

    const juce::File file = juce::File::getSpecialLocation(juce::File::tempDirectory)
                                .getChildFile("mp-recording-length.mid");
    MP_CHECK(rec.saveToFile(file), "the take is saved");
    juce::FileInputStream in(file);
    juce::MidiFile mf;
    MP_CHECK(in.openedOk() && mf.readFrom(in), "and reads back as a MIDI file");
    mf.convertTimestampTicksToSeconds();
    double on = -1.0, off = -1.0;
    for (int t = 0; t < mf.getNumTracks(); ++t)
      for (const auto* e : *mf.getTrack(t)) {
        if (e->message.isNoteOn()) on = e->message.getTimeStamp();
        if (e->message.isNoteOff()) off = e->message.getTimeStamp();
      }
    MP_CHECK(on >= 0.0 && std::abs((off - on) - 1.0) < 0.01,
             "a key held for a second is held for a second in the file, got " + std::to_string(off - on));

    mp::MidiRecorder back;
    back.prepare(48000.0);
    MP_CHECK(back.loadFromFile(file) && back.eventCount() == 2, "and loads back into the recorder");
    file.deleteFile();
  }
};
static RecordingKeepsLengthTest g_recordingKeepsLength;
#endif

// A release is its own recording: played at the attack's speed, one recorded
// (or measured) at another pitch or rate sounded off by the difference (#90).
class ReleasePitchTest final : public mp::test::Test {
public:
  ReleasePitchTest() : Test("functional.voice.release-pitch", Category::Functional) {}
  void run() override {
    voicetest::Fixture fx;
    fx.pipe.layers[0].attacks[0].sample.resolvedPitchHz = 440.0;
    fx.pipe.layers[0].releases[0].sample.resolvedPitchHz = 445.5;
    fx.release.sampleRate = 44100.0;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 16, 1);
    eng.setSampleProvider(fx.provider());
    mp::VoiceStart start;
    start.pipe = &fx.pipe;
    start.layer = &fx.pipe.layers[0];
    start.velocity = 90;
    start.ratio = 1.01;
    const int slot = eng.startVoice(start, 7);
    const double before = eng.voice(slot).ratio;
    eng.noteOff(7, mp::NoteRelease{});
    const double expected = before * (440.0 / 445.5) * (44100.0 / 48000.0);
    MP_CHECK(std::abs(eng.voice(slot).ratio - expected) < 1e-9,
             "the release plays at its own recorded pitch and rate");
    MP_CHECK(std::abs(eng.voice(slot).xfadeRatioScale * eng.voice(slot).ratio - before) < 1e-9,
             "and the attack fading out under it keeps its own speed");
  }
};
static ReleasePitchTest g_releasePitch;

#ifdef MP_TEST_HAS_AUDIO
// A larger polyphony is built when it is chosen (#320): the player who raised
// it and played on heard the old pool, with no word that a reload was due.
class PolyphonyAppliesAtOnceTest final : public mp::test::Test {
public:
  PolyphonyAppliesAtOnceTest()
    : Test("functional.voice.polyphony-at-once", Category::Functional) {}
  void run() override {
    mp::MasterpieceProcessor proc;
    const int saved = proc.polyphonyLimit();
    proc.setPolyphonyLimit(256);
    proc.prepareToPlay(48000.0, 256);
    MP_CHECK(proc.voicePoolSize() == 256, "the pool is built at the size chosen");
    proc.setPolyphonyLimit(4096);
    MP_CHECK(proc.voicePoolSize() == 4096, "a larger choice builds a larger pool at once, got " +
                                               std::to_string(proc.voicePoolSize()));
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer midi;
    proc.processBlock(buf, midi);
    proc.setPolyphonyLimit(512);
    MP_CHECK(proc.voicePoolSize() == 4096, "a smaller choice limits the pool it has");
    // The largest choice: 262,144 voices, and nothing above it.
    proc.setPolyphonyLimit(mp::MasterpieceProcessor::maxPolyphonySetting() + 4096);
    MP_CHECK(proc.polyphonyLimit() == 262144 && proc.voicePoolSize() == 262144,
             "the largest pool is 262,144 voices, got " + std::to_string(proc.voicePoolSize()));
    // Nobody is given that many unasked, whatever the processor.
    MP_CHECK(proc.defaultPolyphony() <= 65536 && mp::MasterpieceProcessor::checkPolyphony() >= 65536,
             "the default stays at 65,536 voices at most, and the check plays with that many at least");
    proc.setPolyphonyLimit(saved);
  }
};
static PolyphonyAppliesAtOnceTest g_polyphonyAtOnce;
#endif  // MP_TEST_HAS_AUDIO


// The player's bass and melody couplers (#722): program couplers that pass
// only the lowest or the highest key held on the manual played, for an
// organ whose definition has none.
// The bass coupler's range (#1242): the lowest key held passes it only at
// or below the chosen key; above it, a melody has no pedal.
class BassRangeTest final : public mp::test::Test {
public:
  BassRangeTest() : Test("functional.control.bass-coupler-range", Category::Functional) {}
  void run() override {
    using M = mp::CouplerMatrix;
    MP_CHECK(M::extremeOf(48, 48, 67, 0) == M::kLowestHeld, "whole keyboard: the lowest key is the bass");
    MP_CHECK(M::extremeOf(48, 48, 67, 54) == M::kLowestHeld, "C3 held, range to F#3: the bass");
    MP_CHECK(M::extremeOf(60, 60, 72, 54) == 0, "C4 the lowest held, range to F#3: no bass");
    MP_CHECK(M::extremeOf(72, 60, 72, 54) == M::kHighestHeld, "the melody coupler is not limited");
    MP_CHECK(M::extremeOf(54, 54, 54, 54) == (M::kLowestHeld | M::kHighestHeld), "the top key itself passes it");
    mp::MasterpieceProcessor proc;
    proc.setBassCouplerTop(55);
    MP_CHECK(proc.bassCouplerTop() == 55, "the range is kept: " + std::to_string(proc.bassCouplerTop()));
    proc.setBassCouplerTop(200);
    MP_CHECK(proc.bassCouplerTop() == 127, "and held to a MIDI note");
  }
};
static BassRangeTest g_bassRange;


// A switch's off and on values (#922): a console button that sends 1 for off
// and 2 for on, and one that sends 127 for off and 0 for on.
class MidiSwitchValuesTest final : public mp::test::Test {
public:
  MidiSwitchValuesTest() : Test("functional.midi.switch-on-off-values", Category::Functional) {}

  void run() override {
    mp::MidiMap map;
    mp::MidiBinding small;
    small.source = {mp::MidiSourceKind::ControlChange, 1, 20};
    small.targetKind = mp::MidiTargetKind::Switch;
    small.targetId = 5;
    small.trigger = mp::MidiTrigger::Momentary;
    small.latching = false;
    small.lowValue = 1;
    small.highValue = 2;
    map.bind(small);
    MP_CHECK(map.actionFor(small.source, 2).engage, "2 is on");
    MP_CHECK(!map.actionFor(small.source, 1).engage, "1 is off");

    mp::MidiBinding reversed = small;
    reversed.source.number = 21;
    reversed.targetId = 6;
    reversed.lowValue = 127;
    reversed.highValue = 0;
    map.bind(reversed);
    MP_CHECK(map.actionFor(reversed.source, 0).engage, "0 is on when on is the lower value");
    MP_CHECK(!map.actionFor(reversed.source, 127).engage, "127 is off when off is the higher value");

    mp::MidiBinding plain = small;
    plain.source.number = 22;
    plain.targetId = 7;
    plain.lowValue = 0;
    plain.highValue = 127;
    map.bind(plain);
    MP_CHECK(map.actionFor(plain.source, 64).engage && !map.actionFor(plain.source, 63).engage,
             "the whole range still presses from half-way");

    // The values are kept with the mapping.
    mp::MidiMap back;
    back.fromText(map.toText());
    const auto rows = back.bindingsFor(mp::MidiTargetKind::Switch, 6);
    MP_CHECK(rows.size() == 1 && rows.front()->lowValue == 127 && rows.front()->highValue == 0,
             "the reversed pair survives saving");
  }
};
static MidiSwitchValuesTest g_midiSwitchValues;
// A stop's or a piston's debounce time (#926): a press that bounces within it
// counts once, a press after it counts, and a held switch's release is never
// dropped.
class MidiEventDebounceTest final : public mp::test::Test {
public:
  MidiEventDebounceTest() : Test("functional.midi.event-debounce", Category::Functional) {}

  void run() override {
    mp::MidiMap map;
    mp::MidiBinding tab;
    tab.source = {mp::MidiSourceKind::Note, 1, 40};
    tab.targetKind = mp::MidiTargetKind::Switch;
    tab.targetId = 5;
    tab.debounceMs = 30;
    map.bind(tab);
    MP_CHECK(map.actionFor(tab.source, 100, 1000.0).engage, "the first press draws the stop");
    MP_CHECK(!map.actionFor(tab.source, 0, 1005.0).valid(), "its release does nothing, as for any toggle");
    MP_CHECK(!map.actionFor(tab.source, 100, 1010.0).valid(), "a bounce 10 ms later is dropped");
    const auto later = map.actionFor(tab.source, 100, 1100.0);
    MP_CHECK(later.valid() && !later.engage, "a press 100 ms later cancels it");
    MP_CHECK(map.actionFor(tab.source, 100, 1200.0).engage, "and the next draws it again");

    mp::MidiBinding piston;
    piston.source = {mp::MidiSourceKind::Note, 1, 41};
    piston.targetKind = mp::MidiTargetKind::Switch;
    piston.targetId = 6;
    piston.trigger = mp::MidiTrigger::Momentary;
    piston.latching = false;
    piston.debounceMs = 30;
    map.bind(piston);
    MP_CHECK(map.actionFor(piston.source, 100, 2000.0).engage, "a held switch comes on");
    const auto off = map.actionFor(piston.source, 0, 2005.0);
    MP_CHECK(off.valid() && !off.engage, "and its quick release is kept");

    mp::MidiBinding plain = tab;
    plain.source.number = 42;
    plain.targetId = 7;
    plain.debounceMs = 0;
    map.bind(plain);
    MP_CHECK(map.actionFor(plain.source, 100, 3000.0).engage &&
                 !map.actionFor(plain.source, 100, 3001.0).engage,
             "without a debounce time every press counts");

    mp::MidiMap back;
    back.fromText(map.toText());
    const auto rows = back.bindingsFor(mp::MidiTargetKind::Switch, 5);
    MP_CHECK(rows.size() == 1 && rows.front()->debounceMs == 30, "the time survives saving");
    const auto none = back.bindingsFor(mp::MidiTargetKind::Switch, 7);
    MP_CHECK(none.size() == 1 && none.front()->debounceMs == 0, "and a row without one stays without");
    MP_CHECK(map.toText().find(" | debounce=30") != std::string::npos, "written as a named option");
  }
};
static MidiEventDebounceTest g_midiEventDebounce;

// Switches worked by one value of a controller (#923): a console that sends
// controller 20 with a value per tab.
class MidiExactValuesTest final : public mp::test::Test {
public:
  MidiExactValuesTest() : Test("functional.midi.switch-one-value", Category::Functional) {}

  static mp::MidiBinding tab(mp::Id id, int on) {
    mp::MidiBinding b;
    b.source = {mp::MidiSourceKind::ControlChange, 1, 20};
    b.targetKind = mp::MidiTargetKind::Switch;
    b.targetId = id;
    b.exactValues = true;
    b.lowValue = 0;
    b.highValue = on;
    return b;
  }

  void run() override {
    mp::MidiMap map;
    for (int v = 1; v <= 3; ++v) map.bind(tab(static_cast<mp::Id>(10 + v), v));
    const mp::MidiSource cc20{mp::MidiSourceKind::ControlChange, 1, 20};

    // Which switches a message engages: its own binding, then the others.
    auto engaged = [&](int value) {
      std::vector<mp::Id> out;
      const auto a = map.actionFor(cc20, value);
      if (a.valid() && !a.idle && a.engage) out.push_back(a.targetId);
      if (a.alsoDrives != nullptr)
        for (const auto& b : *a.alsoDrives) {
          const auto more = map.switchAction(b, value);
          if (more.valid() && more.engage) out.push_back(more.targetId);
        }
      return out;
    };
    MP_CHECK(engaged(2) == std::vector<mp::Id>{12}, "value 2 draws the second tab alone");
    MP_CHECK(engaged(3) == std::vector<mp::Id>{13}, "value 3 draws the third alone");
    MP_CHECK(engaged(7).empty(), "a value no tab has draws nothing");

    // A held switch at exact values: on at one value, off at another.
    mp::MidiMap held;
    auto b = tab(20, 5);
    b.lowValue = 6;
    b.trigger = mp::MidiTrigger::Momentary;
    b.latching = false;
    held.bind(b);
    MP_CHECK(held.actionFor(cc20, 5).engage, "5 draws it");
    const auto off = held.actionFor(cc20, 6);
    MP_CHECK(off.valid() && !off.engage, "6 cancels it");
    MP_CHECK(!held.actionFor(cc20, 64).valid(), "64 is not its value, though it is past half-way");

    mp::MidiMap back;
    back.fromText(map.toText());
    const auto rows = back.bindingsFor(mp::MidiTargetKind::Switch, 12);
    MP_CHECK(rows.size() == 1 && rows.front()->exactValues && rows.front()->highValue == 2,
             "a one-value row survives saving");
  }
};
static MidiExactValuesTest g_midiExactValues;

// Switches carried by the bits of one controller (#924).
class MidiControllerBitsTest final : public mp::test::Test {
public:
  MidiControllerBitsTest() : Test("functional.midi.controller-bitfield", Category::Functional) {}

  void run() override {
    mp::MidiMap map;
    const mp::MidiSource cc30{mp::MidiSourceKind::ControlChange, 2, 30};
    for (int bit = 0; bit < 3; ++bit) {
      mp::MidiBinding b;
      b.source = cc30;
      b.targetKind = mp::MidiTargetKind::Switch;
      b.targetId = static_cast<mp::Id>(40 + bit);
      b.bit = bit;
      map.bind(b);
    }
    // Each switch and whether the message leaves it drawn.
    auto states = [&](int value) {
      std::vector<std::pair<mp::Id, bool>> out;
      const auto a = map.actionFor(cc30, value);
      if (a.valid() && !a.idle) out.push_back({a.targetId, a.engage});
      if (a.alsoDrives != nullptr)
        for (const auto& b : *a.alsoDrives) {
          const auto more = map.switchAction(b, value);
          if (more.valid()) out.push_back({more.targetId, more.engage});
        }
      std::sort(out.begin(), out.end());
      return out;
    };
    using S = std::vector<std::pair<mp::Id, bool>>;
    MP_CHECK(states(0b101) == S({{40, true}, {41, false}, {42, true}}), "5 draws the first and third");
    MP_CHECK(states(0b010) == S({{40, false}, {41, true}, {42, false}}), "2 draws the second alone");
    MP_CHECK(states(0) == S({{40, false}, {41, false}, {42, false}}), "0 cancels all three");

    mp::MidiMap back;
    back.fromText(map.toText());
    const auto rows = back.bindingsFor(mp::MidiTargetKind::Switch, 42);
    MP_CHECK(rows.size() == 1 && rows.front()->bit == 2, "the bit survives saving");
    const auto plain = back.bindingsFor(mp::MidiTargetKind::Switch, 40);
    MP_CHECK(plain.size() == 1 && plain.front()->bit == 0, "bit 0 too");
  }
};
static MidiControllerBitsTest g_midiControllerBits;

// One expression pedal for two swell boxes, and a shoe that only sends
// 55..127 still closing its box (#90).
class PedalRangeTest final : public mp::test::Test {
public:
  PedalRangeTest() : Test("functional.midi.pedal-range", Category::Functional) {}
  void run() override {
    mp::MidiMap map;
    mp::MidiBinding b;
    b.source.kind = mp::MidiSourceKind::ControlChange;
    b.source.channel = 1;
    b.source.number = 11;
    b.targetKind = mp::MidiTargetKind::ContinuousControl;
    b.targetId = 1;
    map.bind(b);
    b.targetId = 2;
    map.bind(b);
    auto action = map.actionFor(b.source, 64);
    MP_CHECK(action.targetId == 1 && action.alsoDrives != nullptr && action.alsoDrives->size() == 1 &&
                 action.alsoDrives->front().targetId == 2,
             "a pedal learned for a second swell drives both");

    b.lowValue = 55;
    b.highValue = 127;
    MP_CHECK(map.replace(b), "the second mapping's window can be changed");
    action = map.actionFor(b.source, 55);
    MP_CHECK(action.value == 55 && mp::MidiMap::controlValue(action.alsoDrives->front(), 55) == 0 &&
                 mp::MidiMap::controlValue(action.alsoDrives->front(), 127) == 127,
             "its closed end is where the shoe stops, the first keeps the whole range");

    mp::MidiMap copy;
    MP_CHECK(copy.fromText(map.toText()), "saved and read back");
    action = copy.actionFor(b.source, 55);
    MP_CHECK(action.alsoDrives != nullptr && action.alsoDrives->size() == 1, "both still driven after a restart");

    map.unbindTarget(mp::MidiTargetKind::ContinuousControl, 1);
    action = map.actionFor(b.source, 127);
    MP_CHECK(action.targetId == 2 && action.alsoDrives == nullptr && action.value == 127,
             "clearing one leaves the other driven, with its own window");
  }
};
static PedalRangeTest g_pedalRange;

// One button for two stops (#551): a message learned for a second stop works
// both, each by its own trigger; clearing one leaves the other; anything
// other than a stop learned on it still takes it over.
class SharedSwitchMessageTest final : public mp::test::Test {
public:
  SharedSwitchMessageTest() : Test("functional.midi.one-message-several-stops", Category::Functional) {}
  void run() override {
    const mp::MidiSource tab{mp::MidiSourceKind::Note, 1, 36};
    mp::MidiMap map;
    map.beginLearnAs(mp::MidiTargetKind::Switch, 10, mp::MidiTrigger::Toggle);
    map.learnFrom(tab);
    map.beginLearnAs(mp::MidiTargetKind::Switch, 11, mp::MidiTrigger::Toggle);
    map.learnFrom(tab);
    MP_CHECK(map.bindingsFor(mp::MidiTargetKind::Switch, 10).size() == 1 &&
                 map.bindingsFor(mp::MidiTargetKind::Switch, 11).size() == 1,
             "learning a second stop on the same tab leaves the first one's mapping");
    auto action = map.actionFor(tab, 100);
    MP_CHECK(action.valid() && !action.idle && action.toggled && action.alsoDrives != nullptr &&
                 action.alsoDrives->size() == 1,
             "a press toggles the first stop and carries the second");
    const mp::Id first = action.targetId, second = action.alsoDrives->front().targetId;
    MP_CHECK((first == 10 && second == 11) || (first == 11 && second == 10), "the two stops, once each");
    MP_CHECK(map.switchAction(action.alsoDrives->front(), 100).toggled, "and the second one toggles too");
    action = map.actionFor(tab, 0);
    MP_CHECK(action.valid() && action.idle && action.alsoDrives != nullptr &&
                 !map.switchAction(action.alsoDrives->front(), 0).valid(),
             "the release does nothing to either");

    // A third on the same tab, held while pressed: its release is its own.
    map.beginLearnAs(mp::MidiTargetKind::Switch, 12, mp::MidiTrigger::Momentary);
    map.learnFrom(tab);
    action = map.actionFor(tab, 0);
    bool heldLetGo = false;
    for (const auto& b : *action.alsoDrives)
      if (b.targetId == 12) {
        const auto a = map.switchAction(b, 0);
        heldLetGo = a.valid() && !a.engage;
      }
    MP_CHECK(action.alsoDrives->size() == 2 && heldLetGo,
             "a held stop on the same tab is let go on the release, whatever the others do");

    mp::MidiMap copy;
    MP_CHECK(copy.fromText(map.toText()) && copy.bindings().size() == 3, "all three survive saving");
    action = copy.actionFor(tab, 100);
    MP_CHECK(action.alsoDrives != nullptr && action.alsoDrives->size() == 2, "and all three work after a restart");

    // The same stop learned again on the same tab: the others keep it.
    map.beginLearnAs(mp::MidiTargetKind::Switch, 10, mp::MidiTrigger::Toggle);
    map.learnFrom(tab);
    MP_CHECK(map.bindings().size() == 3, "learning a stop again on its own tab keeps the others");

    // A draw-only message for stop 11 on the same tab replaces its toggle and
    // nothing else.
    map.beginLearnAs(mp::MidiTargetKind::Switch, 11, mp::MidiTrigger::EngageOnly);
    map.learnFrom(tab);
    const auto eleven = map.bindingsFor(mp::MidiTargetKind::Switch, 11);
    MP_CHECK(eleven.size() == 1 && eleven.front()->trigger == mp::MidiTrigger::EngageOnly &&
                 map.bindingsFor(mp::MidiTargetKind::Switch, 10).size() == 1 &&
                 map.bindingsFor(mp::MidiTargetKind::Switch, 12).size() == 1,
             "a draw-only message for one stop leaves the other stops on the tab");

    map.unbindTarget(mp::MidiTargetKind::Switch, 10);
    action = map.actionFor(tab, 100);
    MP_CHECK(action.valid() && action.targetId != 10 && action.alsoDrives != nullptr &&
                 action.alsoDrives->size() == 1 && action.alsoDrives->front().targetId != 10,
             "clearing one stop leaves the tab working the other two");

    // A piston learned on the tab takes it from the stops.
    map.beginLearnAs(mp::MidiTargetKind::PlayerGeneral, 1, mp::MidiTrigger::Momentary);
    map.learnFrom(tab);
    action = map.actionFor(tab, 100);
    MP_CHECK(action.kind == mp::MidiTargetKind::PlayerGeneral && action.alsoDrives == nullptr &&
                 map.bindingsFor(mp::MidiTargetKind::Switch, 11).empty() &&
                 map.bindingsFor(mp::MidiTargetKind::Switch, 12).empty(),
             "a piston learned on the tab takes it over");
  }
};
static SharedSwitchMessageTest g_sharedSwitchMessage;
// Declared far above, next to the fixtures they exercise. FixturePipework
// and MissingGeneral were written and never instantiated, so neither had
// ever run.
static AudioOutTrimTest g_audioOutTrim;
static MixerRoutingTest g_mixerRouting;
static VoicingTest g_voicingSet;
static VoicingPipeStrokeTest g_voicingPipeStroke;
static VoicingSelectionTest g_voicingSelection;
static FavouritesTest g_favourites;
static RegistrationTest g_registration;
static MixBusRenderTest g_mixBusRender;
static FixturePipeworkTest g_fixturePipework;
static MissingGeneralTest g_missingGeneral;
#ifdef MP_TEST_HAS_SAMPLER
#endif
#ifdef MP_TEST_HAS_AUDIO
#endif  // MP_TEST_HAS_AUDIO
