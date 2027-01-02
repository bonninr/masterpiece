#include "test_core.h"

// What reaches a manual. A channel number is nowhere near enough for a real
// rig, so this follows GrandOrgue's manual receiver: device, channel, key
// range, transpose, velocity window, tracker action, short octave, debounce.
// Every one of those exists because some console does that.
class KeyboardBindingTest final : public mp::test::Test {
public:
  KeyboardBindingTest()
    : Test("functional.midi.manual-assign", Category::Functional) {}

  static mp::MidiMap::KeyboardBinding whole(mp::Id kb, int channel = 0) {
    mp::MidiMap::KeyboardBinding b;
    b.keyboardId = kb;
    b.channel = channel;
    return b;
  }

  static bool hit(const std::vector<mp::MidiMap::KeyHit>& v, mp::Id kb,
                  int note, bool on = true) {
    for (const auto& h : v)
      if (h.keyboardId == kb && h.midiNote == note && h.on == on) return true;
    return false;
  }

  void run() override {
    std::vector<mp::MidiMap::KeyHit> out;

    // --- splitting one keyboard across two manuals ------------------------
    // The reason a key RANGE exists. One physical board, bottom half to the
    // pedal, top half to the Great, each landing on its own compass.
    {
      mp::MidiMap m;
      auto lower = whole(1);
      lower.lowKey = 36;
      lower.highKey = 59;
      lower.transpose = 0;
      m.addKeyboardBinding(lower);

      auto upper = whole(2);
      upper.lowKey = 60;
      upper.highKey = 96;
      upper.transpose = -24; // back down onto the manual's own compass
      m.addKeyboardBinding(upper);

      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 40, 100, 0.0, out) == 1 &&
                   hit(out, 1, 40),
               "a key in the lower half plays the lower manual");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 72, 100, 0.0, out) == 1 &&
                   hit(out, 2, 48),
               "and one in the upper half plays the other, transposed onto it");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 120, 100, 0.0, out) == 0,
               "a key above both ranges reaches nothing");
    }

    // --- one key, two manuals ---------------------------------------------
    // Legitimate and deliberate: the same press can be sent to two manuals.
    {
      mp::MidiMap m;
      m.addKeyboardBinding(whole(1));
      m.addKeyboardBinding(whole(2));
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 60, 100, 0.0, out) == 2,
               "a key mapped to two manuals reaches both");
    }

    // --- devices -----------------------------------------------------------
    {
      mp::MidiMap m;
      auto a = whole(1, 1);
      a.deviceId = 7;
      auto b = whole(2, 1);
      b.deviceId = 9;
      m.addKeyboardBinding(a);
      m.addKeyboardBinding(b);

      out.clear();
      MP_CHECK(m.matchKeyboards(7, 1, 60, 100, 0.0, out) == 1 && hit(out, 1, 60),
               "two consoles on the same channel play different manuals - "
               "which is the whole reason a message carries its device");
      out.clear();
      MP_CHECK(m.matchKeyboards(9, 1, 60, 100, 0.0, out) == 1 && hit(out, 2, 60),
               "and the other one plays the other");
      out.clear();
      MP_CHECK(m.matchKeyboards(3, 1, 60, 100, 0.0, out) == 0,
               "a third console that is not mapped plays nothing");
    }

    // --- channels no binding claims ---------------------------------------
    // Friesach's saved map bound three of four manuals (pedal ch1, third ch3,
    // fourth ch4) and left the main manual's channel unclaimed. Every note
    // there was dropped once ANY binding existed, silencing the manual, the
    // on-screen keys on it and any file playing through it. Unclaimed
    // channels keep the default assignment instead.
    {
      mp::MidiMap m;
      m.addKeyboardBinding(whole(1, 1));
      m.addKeyboardBinding(whole(3, 3));
      m.addKeyboardBinding(whole(4, 4));
      MP_CHECK(m.hasChannelBinding(0, 1) && m.hasChannelBinding(0, 3) &&
                   m.hasChannelBinding(0, 4),
               "claimed channels are claimed");
      MP_CHECK(!m.hasChannelBinding(0, 2),
               "the unmapped main manual's channel is not claimed");
      // The on-screen keys arrive with no device: a device-specific binding
      // must not claim them.
      mp::MidiMap d;
      auto pinned = whole(1, 1);
      pinned.deviceId = 7;
      d.addKeyboardBinding(pinned);
      MP_CHECK(d.hasChannelBinding(7, 1), "the pinned console is claimed");
      MP_CHECK(!d.hasChannelBinding(0, 1),
               "the on-screen keys are not claimed by a device-specific binding");
      // A fresh any-channel binding claims everything.
      mp::MidiMap a;
      a.addKeyboardBinding(whole(1));
      MP_CHECK(a.hasChannelBinding(0, 9) && a.hasChannelBinding(5, 16),
               "an any-channel binding claims every channel");
      // Nothing mapped claims nothing.
      mp::MidiMap e;
      MP_CHECK(!e.hasChannelBinding(0, 1), "an empty map claims nothing");
    }

    // --- velocity ----------------------------------------------------------
    {
      mp::MidiMap m;
      auto b = whole(1);
      b.lowVelocity = 20;
      b.highVelocity = 100;
      m.addKeyboardBinding(b);

      out.clear();
      m.matchKeyboards(0, 1, 60, 10, 0.0, out);
      MP_CHECK(!out.empty() && !out.front().on,
               "below the window the key is not down");
      out.clear();
      m.matchKeyboards(0, 1, 60, 100, 0.0, out);
      MP_CHECK(!out.empty() && out.front().on && out.front().velocity == 127,
               "at the top of the window it is full velocity - a console that "
               "never sends more than 100 still reaches the loudest layer");

      // Tracker action: down or not down, and nothing in between. A new
      // manual starts that way.
      mp::MidiMap t;
      auto tb = whole(1);
      MP_CHECK(tb.ignoreVelocity, "a new manual ignores velocity");
      t.addKeyboardBinding(tb);
      out.clear();
      t.matchKeyboards(0, 1, 60, 3, 0.0, out);
      MP_CHECK(!out.empty() && out.front().velocity == 127,
               "ignoring velocity reports full, not what the console sent");

      // Turned off, the console's velocity comes through.
      mp::MidiMap s;
      auto sb = whole(1);
      sb.ignoreVelocity = false;
      s.addKeyboardBinding(sb);
      out.clear();
      s.matchKeyboards(0, 1, 60, 64, 0.0, out);
      MP_CHECK(!out.empty() && out.front().velocity == 63,
               "with velocity on, a half-way key reports half, scaled across 1 to 127");
      mp::MidiMap sl;
      MP_CHECK(sl.fromText(s.toText()) && sl.keyboardBindings().size() == 1 &&
                   !sl.keyboardBindings().front().ignoreVelocity,
               "a manual saved with velocity on stays on when read back");

      // An inverted window reverses the sense, which is how a
      // normally-closed key contact is read.
      mp::MidiMap inv;
      auto ib = whole(1);
      ib.lowVelocity = 127;
      ib.highVelocity = 1;
      inv.addKeyboardBinding(ib);
      out.clear();
      inv.matchKeyboards(0, 1, 60, 100, 0.0, out);
      MP_CHECK(!out.empty() && !out.front().on,
               "an inverted velocity window reads a press as a release");
    }

    // --- short octave ------------------------------------------------------
    // Historic keyboards whose bottom octave has no accidentals and puts other
    // notes on those keys.
    {
      mp::MidiMap m;
      auto b = whole(1);
      b.lowKey = 36;
      b.shortOctave = true;
      m.addKeyboardBinding(b);

      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 36, 100, 0.0, out) == 0,
               "the first four keys of a short octave are dead");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 40, 100, 0.0, out) == 1 &&
                   hit(out, 1, 36),
               "and the fifth sounds four semitones below where it looks");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 41, 100, 0.0, out) == 1 &&
                   hit(out, 1, 41),
               "while its neighbour is where it looks");
    }

    // --- debounce ----------------------------------------------------------
    // Old contacts chatter. Without this one press retriggers the pipe.
    {
      mp::MidiMap m;
      auto b = whole(1);
      b.debounceMs = 50;
      m.addKeyboardBinding(b);

      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 60, 100, 1000.0, out) == 1,
               "the first press sounds");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 60, 100, 1010.0, out) == 0,
               "a bounce ten milliseconds later does not");
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 60, 100, 1100.0, out) == 1,
               "and a real second press, later, does");
    }

    // --- transposed off the end --------------------------------------------
    {
      mp::MidiMap m;
      auto b = whole(1);
      b.transpose = 60;
      m.addKeyboardBinding(b);
      out.clear();
      MP_CHECK(m.matchKeyboards(0, 1, 120, 100, 0.0, out) == 0,
               "a note transposed past the top of MIDI simply does not sound");
    }

    // --- saved and reloaded ------------------------------------------------
    {
      mp::MidiMap m;
      auto b = whole(3, 2);
      b.lowKey = 48;
      b.highKey = 84;
      b.transpose = -12;
      b.lowVelocity = 10;
      b.highVelocity = 110;
      b.ignoreVelocity = true;
      b.shortOctave = true;
      b.debounceMs = 25;
      b.deviceId = m.devices().idFor("My Console 61");
      m.addKeyboardBinding(b);

      mp::MidiMap loaded;
      MP_CHECK(loaded.fromText(m.toText()),
               "a manual assignment survives being written and read back");
      MP_CHECK(loaded.keyboardBindings().size() == 1, "one binding came back");
      const auto& r = loaded.keyboardBindings().front();
      MP_CHECK(r.keyboardId == 3 && r.channel == 2 && r.lowKey == 48 &&
                   r.highKey == 84 && r.transpose == -12 &&
                   r.lowVelocity == 10 && r.highVelocity == 110 &&
                   r.ignoreVelocity && r.shortOctave && r.debounceMs == 25,
               "with every field intact");
      MP_CHECK(loaded.devices().nameFor(r.deviceId) == "My Console 61",
               "and the console named rather than numbered, so replugging it "
               "into another port does not scramble the mapping");
    }
  }
};
static KeyboardBindingTest g_keyboardBinding;

class MidiMapTest final : public mp::test::Test {
public:
  MidiMapTest() : Test("functional.midi.map", Category::Functional) {}

  static mp::MidiSource cc(int number, int channel = 0) {
    return {mp::MidiSourceKind::ControlChange, channel, number};
  }
  static mp::MidiSource note(int number, int channel = 0) {
    return {mp::MidiSourceKind::Note, channel, number};
  }

  void run() override {
    mp::MidiMap map;
    MP_CHECK(map.size() == 0, "a new map is empty");
    MP_CHECK(!map.actionFor(cc(11), 64).valid(),
             "an unmapped message does nothing");

    // --- a shoe ---------------------------------------------------------
    mp::MidiBinding shoe;
    shoe.source = cc(11);
    shoe.targetKind = mp::MidiTargetKind::ContinuousControl;
    shoe.targetId = 1;
    map.bind(shoe);

    auto a = map.actionFor(cc(11), 100);
    MP_CHECK(a.kind == mp::MidiTargetKind::ContinuousControl && a.targetId == 1,
             "a CC drives the control it is bound to");
    MP_CHECK(a.value == 100, "the controller value passes through");
    MP_CHECK(map.actionFor(cc(11), 999).value == 127,
             "an out-of-range value is clamped, not wrapped");

    // A shoe wired backwards is common; inverting beats rewiring.
    shoe.invert = true;
    map.bind(shoe);
    MP_CHECK(map.actionFor(cc(11), 0).value == 127,
             "an inverted shoe reads open when the pedal is up");

    // --- a plugin's host, which names no device (#1600) -----------------
    {
      mp::MidiMap m;
      mp::MidiBinding pinned;
      pinned.source = cc(20, 1);
      pinned.source.deviceId = m.devices().idFor("Console Stops");
      pinned.targetKind = mp::MidiTargetKind::ContinuousControl;
      pinned.targetId = 5;
      m.bind(pinned);
      auto kb = mp::MidiMap::KeyboardBinding{};
      kb.keyboardId = 2;
      kb.channel = 2;
      kb.lowKey = 0;
      kb.highKey = 127;
      kb.deviceId = pinned.source.deviceId;
      m.addKeyboardBinding(kb);
      std::vector<mp::MidiMap::KeyHit> hits;
      MP_CHECK(!m.actionFor(cc(20, 1), 64).valid() && m.matchKeyboards(0, 2, 60, 100, 0.0, hits) == 0,
               "in the program, a message with no device leaves a console's mappings alone");
      m.setHostOnly(true);
      const auto hosted = m.actionFor(cc(20, 1), 64);
      MP_CHECK(hosted.kind == mp::MidiTargetKind::ContinuousControl && hosted.targetId == 5,
               "in a plugin, the host's message moves what the console's controller was learned for");
      hits.clear();
      MP_CHECK(m.matchKeyboards(0, 2, 60, 100, 0.0, hits) == 1,
               "and the host's notes play the manual the console was assigned");
      MP_CHECK(!m.actionFor(cc(20, 3), 64).valid(), "another channel still moves nothing");
      mp::MidiBinding loose;
      loose.source = cc(20, 1);
      loose.targetKind = mp::MidiTargetKind::ContinuousControl;
      loose.targetId = 6;
      m.bind(loose);
      MP_CHECK(m.actionFor(cc(20, 1), 64).targetId == 6, "a mapping with no device comes first");
    }

    // --- a latching drawstop -------------------------------------------
    mp::MidiBinding stop;
    stop.source = note(36, 3);
    stop.targetKind = mp::MidiTargetKind::Switch;
    stop.targetId = 42;
    stop.latching = true;
    map.bind(stop);

    auto on = map.actionFor(note(36, 3), 100);
    MP_CHECK(on.kind == mp::MidiTargetKind::Switch && on.engage,
             "the first press engages a latching stop");
    MP_CHECK(!map.actionFor(note(36, 3), 0).valid(),
             "a latching stop ignores the release");
    MP_CHECK(!map.actionFor(note(36, 3), 100).engage,
             "the second press disengages it");

    // --- a momentary piston ---------------------------------------------
    mp::MidiBinding piston;
    piston.source = note(40, 3);
    piston.targetKind = mp::MidiTargetKind::Switch;
    piston.targetId = 43;
    piston.latching = false;
    map.bind(piston);
    MP_CHECK(map.actionFor(note(40, 3), 127).engage, "a piston is on while held");
    MP_CHECK(!map.actionFor(note(40, 3), 0).engage, "and off when released");

    // --- channels --------------------------------------------------------
    MP_CHECK(!map.actionFor(note(36, 5), 100).valid(),
             "a binding on channel 3 does not fire on channel 5");
    mp::MidiBinding anyChannel;
    anyChannel.source = cc(7); // channel 0 means any
    anyChannel.targetKind = mp::MidiTargetKind::ContinuousControl;
    anyChannel.targetId = 9;
    map.bind(anyChannel);
    MP_CHECK(map.actionFor(cc(7, 12), 50).targetId == 9,
             "a wildcard-channel binding fires on any channel");

    // --- learning --------------------------------------------------------
    MP_CHECK(!map.learning(), "not learning by default");
    map.beginLearn(mp::MidiTargetKind::Switch, 77, true);
    MP_CHECK(map.learning() && map.learningTarget() == 77, "learn armed");
    MP_CHECK(map.learnFrom(cc(64)), "the next message completes the binding");
    MP_CHECK(!map.learning(), "learning ends after one message");
    MP_CHECK(map.actionFor(cc(64), 127).targetId == 77,
             "the learned control now drives its target");

    // Re-learning a target MOVES it rather than stacking a second meaning.
    map.beginLearn(mp::MidiTargetKind::Switch, 77, true);
    map.learnFrom(cc(65));
    MP_CHECK(!map.actionFor(cc(64), 127).valid(),
             "the old binding is gone after re-learning");
    MP_CHECK(map.actionFor(cc(65), 127).targetId == 77, "the new one works");

    map.beginLearn(mp::MidiTargetKind::Switch, 88, true);
    map.cancelLearn();
    MP_CHECK(!map.learning(), "learning can be cancelled");

    // Pistons sent as system exclusive, one message per piston (#138: a
    // Johannus console's General Cancel and pp, F0 00 4A 4F 48 41 53 00 10 nn F7).
    {
      auto sysex = [](uint8_t piston) {
        const uint8_t bytes[] = {0x00, 0x4A, 0x4F, 0x48, 0x41, 0x53, 0x00, 0x10, piston};
        mp::MidiSource s;
        s.kind = mp::MidiSourceKind::SysEx;
        s.number = mp::sysExId(bytes, static_cast<int>(sizeof bytes));
        return s;
      };
      MP_CHECK(sysex(0x06).number != sysex(0x00).number && sysex(0x06).number >= 0,
               "two pistons' messages are two sources");
      map.beginLearn(mp::MidiTargetKind::Switch, 90, true);
      MP_CHECK(map.learnFrom(sysex(0x06)), "a system exclusive message is learned");
      MP_CHECK(map.actionFor(sysex(0x06), 127).targetId == 90,
               "and from then on presses its target");
      MP_CHECK(!map.actionFor(sysex(0x00), 127).valid(), "another piston's message does not");
      mp::MidiMap reread;
      MP_CHECK(reread.fromText(map.toText()) && reread.actionFor(sysex(0x06), 127).targetId == 90,
               "the mapping survives saving");
    }

    // A swell shoe or a level is learned from a controller (#53). A key played
    // while one is armed is not taken for it: the learn waits for the pedal.
    {
      mp::MidiSource key;
      key.kind = mp::MidiSourceKind::Note;
      key.channel = 1;
      key.number = 60;
      map.beginLearn(mp::MidiTargetKind::ContinuousControl, 12, false);
      MP_CHECK(!map.learnFrom(key) && map.learning(),
               "a key does not complete a continuous control's learn");
      MP_CHECK(map.learnFrom(cc(22)), "a controller does");
      const auto a = map.actionFor(cc(22), 90);
      MP_CHECK(a.kind == mp::MidiTargetKind::ContinuousControl && a.targetId == 12 &&
                   a.value == 90,
               "and then moves the control to the value it sends");
      map.unbindTarget(mp::MidiTargetKind::ContinuousControl, 12);
    }

    // One source drives one target: re-using a button reassigns it.
    mp::MidiBinding reuse;
    reuse.source = cc(65);
    reuse.targetKind = mp::MidiTargetKind::ContinuousControl;
    reuse.targetId = 5;
    map.bind(reuse);
    MP_CHECK(map.actionFor(cc(65), 60).kind == mp::MidiTargetKind::ContinuousControl,
             "binding a used source replaces its meaning");

    // --- persistence -----------------------------------------------------
    const std::string saved = map.toText();
    MP_CHECK(!saved.empty(), "the map serialises");
    mp::MidiMap loaded;
    MP_CHECK(loaded.fromText(saved), "and loads back without complaint");
    MP_CHECK(loaded.size() == map.size(), "with the same number of bindings");
    MP_CHECK(loaded.actionFor(cc(11), 0).value == 127,
             "including the inverted shoe");
    MP_CHECK(loaded.actionFor(note(40, 3), 127).engage,
             "and the momentary piston");

    // A damaged line loses one binding, not the whole map.
    mp::MidiMap partial;
    MP_CHECK(!partial.fromText("cc 0 11 control 1 1 0\nthis is not a binding\n"),
             "a malformed line is reported");
    MP_CHECK(partial.size() == 1, "but the good bindings survive");

    map.clear();
    MP_CHECK(map.size() == 0 && !map.actionFor(cc(11), 64).valid(),
             "clearing removes everything");
  }
};
static MidiMapTest g_midiMap;

class ContinuousControlBankTest final : public mp::test::Test {
public:
  ContinuousControlBankTest()
    : Test("functional.expression.control-bank", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("m24.expression.Organ_Hauptwerk_xml", m, d),
             "expression fixture must load");

    mp::ContinuousControlBank bank;
    bank.reset(m);
    MP_CHECK(bank.size() == m.continuousControls.size(),
             "every control gets a runtime slot");

    // Defaults come from the ODF, and a shoe reads 0 when closed.
    MP_CHECK(bank.value(1) == 0, "shoe starts at its declared default");
    MP_CHECK(std::fabs(bank.normalised(1)) < 1e-9, "a closed shoe reads 0.0");

    bank.setValue(1, 127);
    MP_CHECK(std::fabs(bank.normalised(1) - 1.0) < 1e-9, "an open shoe reads 1.0");
    bank.setValue(1, 64);
    MP_CHECK(std::fabs(bank.normalised(1) - 64.0 / 127.0) < 1e-9,
             "a half-open shoe reads halfway");

    // Out-of-range input is clamped, never wrapped: a stray MIDI value must not
    // slam a shoe from open to shut.
    bank.setValue(1, 9999);
    MP_CHECK(bank.value(1) == 127, "above-range input clamps to the maximum");
    bank.setValue(1, -50);
    MP_CHECK(bank.value(1) == 0, "below-range input clamps to the minimum");

    // Unknown controls are inert rather than fatal.
    bank.setValue(4242, 100);
    MP_CHECK(bank.value(4242) == 0, "writing an unknown control is ignored");
    MP_CHECK(std::fabs(bank.normalised(4242)) < 1e-9,
             "an unknown control reads 0.0");

    // Linkage: control 1 drives control 2 at half scale.
    bank.setValue(1, 100);
    bank.propagate();
    MP_CHECK(bank.value(2) == 50,
             "a linkage carries the scaled value to its destination");
    bank.setValue(1, 0);
    bank.propagate();
    MP_CHECK(bank.value(2) == 0, "the linkage follows the source back down");

    // A cyclic linkage pair must settle rather than spin: the loader already
    // flagged 4<->5, and the bank must still terminate.
    bank.setValue(4, 77);
    bank.propagate();
    MP_CHECK(bank.value(4) >= 0 && bank.value(4) <= 127,
             "a cyclic linkage settles inside the control range");

    // Enclosure shutter lookup is what the audio graph actually calls.
    bank.setValue(1, 127);
    bank.propagate();
    MP_CHECK(std::fabs(bank.shutterFor(m.enclosures.at(1)) - 1.0) < 1e-9,
             "an open shoe opens the box it drives");
    bank.setValue(1, 0);
    bank.propagate();
    MP_CHECK(std::fabs(bank.shutterFor(m.enclosures.at(1))) < 1e-9,
             "a closed shoe closes the box it drives");

    // An enclosure with no control must read fully OPEN: an unexpressive rank
    // is a far smaller fault than a silent one.
    mp::Enclosure unbound;
    unbound.enclosureId = 99;
    MP_CHECK(std::fabs(bank.shutterFor(unbound) - 1.0) < 1e-9,
             "an enclosure with no shoe is treated as open, never as silent");

    // An inverted control reports position, not raw value, so a reversed shoe
    // still reads 1.0 when it is open.
    mp::OrganModel inv;
    mp::ContinuousControl c;
    c.controlId = 1;
    c.maxValue = 127;
    c.inverted = true;
    inv.continuousControls[c.controlId] = c;
    mp::ContinuousControlBank invBank;
    invBank.reset(inv);
    invBank.setValue(1, 0);
    MP_CHECK(std::fabs(invBank.normalised(1) - 1.0) < 1e-9,
             "an inverted control at 0 reads fully open");
    invBank.setValue(1, 127);
    MP_CHECK(std::fabs(invBank.normalised(1)) < 1e-9,
             "an inverted control at 127 reads fully closed");
  }
};
static ContinuousControlBankTest g_ccBank;

class ExpressionTablesTest final : public mp::test::Test {
public:
  ExpressionTablesTest()
    : Test("functional.expression.tables", Category::Functional) {}

  static bool contains(const std::vector<mp::Id>& v, mp::Id id) {
    return std::find(v.begin(), v.end(), id) != v.end();
  }

  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("m24.expression.Organ_Hauptwerk_xml", m, d),
             "expression fixture must load");
    MP_CHECK(d.errors.empty(), "expression fixture has no fatal errors");

    // --- enclosures ---
    MP_CHECK(m.enclosures.size() == 2, "both enclosures parsed");
    const auto& swell = m.enclosures.at(1);
    MP_CHECK(swell.name == "Swell Box", "enclosure name parsed");
    MP_CHECK(swell.continuousControlId == 1, "enclosure bound to its shoe");
    MP_CHECK(std::fabs(swell.closedMaxHz - 700.0) < 1e-9,
             "the closed response's loudest frequency parsed");
    MP_CHECK(std::fabs(swell.closedMinHz - 7000.0) < 1e-9,
             "and its quietest, which is above it: a low-pass");
    MP_CHECK(swell.openMaxHz == 14000.0 && swell.openMinHz == 20000.0,
             "the open response's own frequencies parsed; its depth is not applied (#205)");
    MP_CHECK(std::fabs(swell.closedAttnDb + 20.0) < 1e-9,
             "closed attenuation parsed");
    MP_CHECK(swell.numShades == 2, "EnclosurePipe rows counted");

    // Per-rank expression: the pipe->enclosure map is what stops a swell box
    // filtering the whole organ.
    MP_CHECK(m.pipeEnclosure.count(9101) == 1, "an enclosed pipe is mapped");
    MP_CHECK(m.pipeEnclosure.at(9101) == 1, "mapped to the right box");
    MP_CHECK(m.pipeEnclosure.count(9102) == 0,
             "a pipe no box encloses stays unenclosed");
    // 9103 is named by an EnclosurePipe row but no such pipe exists; the map
    // records the intent rather than dropping the row silently.
    MP_CHECK(m.pipeEnclosure.count(9103) == 1,
             "an EnclosurePipe row is honoured even before its pipe parses");
    MP_CHECK(contains(d.enclosuresWithoutShades, 2),
             "an enclosure that encloses nothing is reported");
    MP_CHECK(!contains(d.enclosuresWithoutShades, 1),
             "a populated enclosure is not reported");

    // --- tremulants ---
    MP_CHECK(m.tremulants.size() == 2, "both tremulants parsed");
    const auto& trem = m.tremulants.at(1);
    MP_CHECK(std::fabs(trem.engagedHz - 6.4) < 1e-9, "engaged rate parsed");
    MP_CHECK(std::fabs(trem.disengagedHz - 5.0) < 1e-9, "disengaged rate parsed");
    MP_CHECK(std::fabs(trem.startPercent - 60.0) < 1e-9, "engaging ramp parsed");
    MP_CHECK(std::fabs(trem.stopPercent - 40.0) < 1e-9, "disengaging ramp parsed");
    // Depth is NOT a field on the Tremulant row — Hauptwerk puts an
    // adjustment to the waveform's own depth on TremulantWaveformPipe, per
    // pipe. We take the strongest as the tremulant's nominal depth so "drawn
    // but does nothing" stays checkable: -3.5 dB of the waveform's 15%.
    MP_CHECK(std::fabs(trem.depthPercent - 100.0 * 0.15 * std::pow(10.0, -3.5 / 20.0)) < 1e-9,
             "depth comes from TremulantWaveformPipe, not the Tremulant row");
    // The adjustment scales the waveform's depth, calibrated on Friesach: the
    // GrandOrgue edition's author set 6% and 8% by ear where the Hauptwerk
    // edition adjusts by -7 and -6 dB. 0 dB, a row that states nothing, is the
    // waveform's own depth, not no tremulant at all (#90).
    MP_CHECK(std::fabs(mp::tremulantAmpSwing(-7.0) - 0.067) < 0.001 &&
                 std::fabs(mp::tremulantAmpSwing(-6.0) - 0.075) < 0.001 &&
                 std::fabs(mp::tremulantAmpSwing(0.0) - 0.15) < 1e-12,
             "Friesach's -7 and -6 dB swing by about 7% and 7.5%, and 0 dB by 15%");
    const double goDepth = 6.0;  // GrandOrgue's AmpModDepth, in percent
    MP_CHECK(std::fabs(mp::tremulantAmpSwing(20.0 * std::log10((goDepth / 100.0) / mp::kTremulantWaveformAmpDepth)) -
                       0.06) < 1e-12,
             "a GrandOrgue depth converted by the importer swings by exactly that depth");
    // The pitch adjustment is a percentage of the waveform's own swing, 8.4
    // cents, measured on Ashton's files. Ashton's pipes state 80 to 99 %, and
    // swung by 80 to 99 cents when it was read as a percentage of a semitone (#523).
    MP_CHECK(std::fabs(mp::tremulantPitchSwingSemitones(100.0) * 100.0 - 8.4) < 1e-9 &&
                 std::fabs(mp::tremulantPitchSwingSemitones(90.0) * 100.0 - 7.56) < 1e-9 &&
                 mp::tremulantPitchSwingSemitones(0.0) == 0.0,
             "100 % swings by the waveform's 8.4 cents, Ashton's 90 % by 7.6, 0 % not at all");
    MP_CHECK(trem.controllingSwitchId == 1, "tremulant bound to its drawstop");
    MP_CHECK(trem.hasWaveform && trem.waveformId == 500,
             "TremulantWaveform links the waveform to its tremulant");
    MP_CHECK(contains(d.tremulantsDepthZero, 2),
             "a drawn tremulant with no depth is reported");
    MP_CHECK(!contains(d.tremulantsDepthZero, 1),
             "a working tremulant is not reported");

    // --- continuous controls ---
    MP_CHECK(m.continuousControls.size() == 5, "all continuous controls parsed");
    const auto& shoe = m.continuousControls.at(1);
    MP_CHECK(shoe.name == "Swell Shoe", "control name parsed");
    MP_CHECK(shoe.typeCode == 1, "the default assignment code is parsed");
    // An ABSENT assignment code is normal (the control simply is not mapped to
    // a console input by default); a PRESENT one we have no behaviour for is
    // what deserves reporting. Flagging the absent case fired on all 1420
    // controls of a real organ.
    MP_CHECK(!contains(d.unmappedContinuousControls, 3),
             "a control with no assignment code is not a fault");
    MP_CHECK(contains(d.unmappedContinuousControls, 1),
             "a control carrying a code we cannot map is reported");

    // Hauptwerk continuous controls carry no declared range: they are plain
    // 0..127. The fixture no longer contains a reversed-range row because a
    // real file cannot express one.
    MP_CHECK(shoe.minValue == 0 && shoe.maxValue == 127,
             "a continuous control is 0..127 by definition");

    // --- linkages ---
    MP_CHECK(m.controlLinkages.size() == 3, "all linkages parsed");
    MP_CHECK(std::fabs(m.controlLinkages[0].coefficient - 0.5) < 1e-9,
             "linkage scaling parsed");
    // Mutually-referencing linkages are ordinary in Hauptwerk and are NOT a
    // fault; only a control wired directly to itself is.
    MP_CHECK(d.controlLinkageCycles.empty(),
             "a mutual linkage pair is not reported as a loop");

    // --- noise ranks ---
    MP_CHECK(m.ranks.at(91).isNoise, "a rank named by Noise is flagged");
    MP_CHECK(m.ranks.at(91).noiseTriggerSwitchId == 3,
             "noise trigger switch linked");
    MP_CHECK(contains(d.noiseRanksWithoutSample, 92),
             "a noise rank with no attacks is reported");
    MP_CHECK(!contains(d.noiseRanksWithoutSample, 91),
             "a noise rank that has audio is not reported");

    // Nothing above may leave a dangling reference behind.
    MP_CHECK(d.danglingIds.empty(),
             "the expression fixture resolves every reference");
  }
};
static ExpressionTablesTest g_expressionTables;

// Players who do not want mechanical sound switch the noises off at load; the
// ranks must actually leave the model rather than merely be muted later.
class NoiseOptOutTest final : public mp::test::Test {
public:
  NoiseOptOutTest()
    : Test("functional.expression.noise-opt-out", Category::Functional) {}
  void run() override {
    const std::string xml = readFixture("m24.expression.Organ_Hauptwerk_xml");
    MP_CHECK(!xml.empty(), "fixture readable");

    mp::OdfLoader loader;
    mp::OdfLoader::Options opts;
    opts.includeKeyNoises = false;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loader.loadFromXmlString(xml, "m24.expression.Organ_Hauptwerk_xml",
                                      opts, m, d),
             "fixture loads with noises disabled");
    MP_CHECK(m.ranks.count(91) == 0 && m.ranks.count(92) == 0,
             "noise ranks are dropped when the player opts out");
    MP_CHECK(d.noiseRanksWithoutSample.empty(),
             "dropped noise ranks are not then reported as silent");
  }
};
static NoiseOptOutTest g_noiseOptOut;

class TemperamentRatioTest final : public mp::test::Test {
public:
  TemperamentRatioTest()
    : Test("functional.temperament.ratio", Category::Functional) {}
  void run() override {
    mp::Temperament t{"Equal", std::vector<double>(12, 0.0)};

    // A4 (MIDI 69) on an 8' rank is the anchor: it sounds at the base pitch.
    MP_CHECK(std::fabs(mp::pipeTargetHz(69, 8, 440.0, 0.0, t, 0) - 440.0) < 1e-9,
             "A4 on an 8' rank sounds at the organ base pitch");
    const double r0 = mp::temperedPlaybackRatio(69, 8, 440.0, 0.0, t, 0);
    MP_CHECK(std::fabs(r0 - 1.0) < 1e-9, "8' A4 at base pitch = ratio 1");
    const double rOct = mp::temperedPlaybackRatio(81, 8, 440.0, 0.0, t, 0);
    MP_CHECK(std::fabs(rOct - 2.0) < 1e-9, "one octave up = ratio 2");

    // 64' harmonic numbering: 16 is a 4' rank (an octave up), 4 is 16' (down).
    const double r4ft = mp::temperedPlaybackRatio(69, 16, 440.0, 0.0, t, 0);
    MP_CHECK(std::fabs(r4ft - 2.0) < 1e-9, "harmonic 16 = 4' rank, one octave up");
    const double r16ft = mp::temperedPlaybackRatio(69, 4, 440.0, 0.0, t, 0);
    MP_CHECK(std::fabs(r16ft - 0.5) < 1e-9, "harmonic 4 = 16' rank, one octave down");

    // Transposer and per-pipe tuning deviation.
    MP_CHECK(std::fabs(mp::pipeTargetHz(69, 8, 440.0, 0.0, t, 12) - 880.0) < 1e-9,
             "transposing up an octave doubles the sounding pitch");
    const double sharp = mp::pipeTargetHz(69, 8, 440.0, 100.0, t, 0);
    MP_CHECK(std::fabs(mp::centsBetween(sharp, 440.0) - 100.0) < 1e-6,
             "a 100-cent deviation raises the pipe by a semitone");

    const double rOrig = mp::originalPitchRatio(440.0, 465.0);
    MP_CHECK(std::fabs(rOrig - 465.0 / 440.0) < 1e-9,
             "original-pitch ratio = target/sample");
    MP_CHECK(std::fabs(mp::playbackRatio(880.0, 440.0) - 2.0) < 1e-9,
             "playback ratio = target/recorded");
    MP_CHECK(std::fabs(mp::playbackRatio(880.0, 0.0) - 1.0) < 1e-9,
             "a zero recorded pitch falls back to unity, never divides by zero");

    // Range guard (validator query pipe-pitch-out-of-range).
    MP_CHECK(mp::pipeHzInRange(440.0), "A4 is in range");
    MP_CHECK(!mp::pipeHzInRange(2.0), "sub-64' infrasound is out of range");
    // 30 kHz is IN range on purpose: the top of a 1 3/5' Tierce reaches it.
    MP_CHECK(mp::pipeHzInRange(30000.0),
             "a real mutation rank can exceed hearing and is still valid");
    MP_CHECK(!mp::pipeHzInRange(1.0e6),
             "a mis-declared footage lands in the megahertz and is caught");

    // Degenerate temperament vectors must never index out of bounds.
    mp::Temperament empty{"Empty", {}};
    mp::Temperament wrongSize{"Wrong", std::vector<double>(7, 5.0)};
    MP_CHECK(std::fabs(mp::pipeTargetHz(69, 8, 440.0, 0.0, empty, 0) - 440.0) < 1e-9,
             "an empty temperament behaves as equal");
    MP_CHECK(std::fabs(mp::pipeTargetHz(69, 8, 440.0, 0.0, wrongSize, 0) - 440.0) < 1e-9,
             "a wrong-size temperament behaves as equal");
  }
};
static TemperamentRatioTest g_tempRatio;

#ifdef MP_TEST_HAS_SAMPLER
// The rings of streamed releases sized from what reading the organ's own
// files costs (#548): short on a solid-state disk, long on a hard disk, and
// long enough, by the reckoning, for the releases they are sized for.
class RingFromDiskTest final : public mp::test::Test {
public:
  RingFromDiskTest() : Test("functional.sampler.ring-from-disk", Category::Functional) {}

  // A tail whose read moves `clock` on by `latencyMs` plus a frame's worth per
  // `framesPerMs`. The system's clock would count what a busy computer adds.
  static std::shared_ptr<mp::SampleTail> slowTail(double& clock, double latencyMs, double framesPerMs) {
    auto tail = std::make_shared<mp::SampleTail>();
    tail->totalFrames = 48000 * 5;
    tail->read = [&clock, latencyMs, framesPerMs](int64_t, int n, float* dest, int ch) -> int64_t {
      clock += latencyMs + n / framesPerMs;
      std::fill(dest, dest + static_cast<size_t>(n) * static_cast<size_t>(ch), 0.0f);
      return n;
    };
    return tail;
  }

  void run() override {
    constexpr double kRate = 48000.0;
    mp::TailReadCost nvme;
    nvme.files = 16;
    nvme.latencyMs = 0.1;
    nvme.framesPerMs = 300000.0;  // about 1.7 GB/s of 24-bit stereo
    MP_CHECK(mp::ringSecondsFor(nvme, kRate, 256) == 0.25,
             "a solid-state disk gets the shortest ring, got " +
                 std::to_string(mp::ringSecondsFor(nvme, kRate, 256)));
    mp::TailReadCost hdd;
    hdd.files = 16;
    hdd.latencyMs = 13.0;
    hdd.framesPerMs = 15000.0;  // about 90 MB/s
    MP_CHECK(mp::ringSecondsFor(hdd, kRate, 256) == 2.0, "a hard disk gets the longest");
    MP_CHECK(mp::ringSecondsFor(mp::TailReadCost{}, kRate, 256) == 2.0,
             "with nothing measured, the longest");
    // The two measured: the box's NVMe and this computer's hard disk.
    mp::TailReadCost boxNvme;
    boxNvme.files = 16;
    boxNvme.latencyMs = 0.13;
    boxNvme.framesPerMs = 73000.0;
    MP_CHECK(mp::ringSecondsFor(boxNvme, kRate, 256) == 0.25, "the box's NVMe: the shortest");
    mp::TailReadCost hdd5400;
    hdd5400.files = 16;
    hdd5400.latencyMs = 10.8;
    hdd5400.framesPerMs = 5300.0;
    MP_CHECK(mp::ringSecondsFor(hdd5400, kRate, 256) == 2.0, "a 5400 rpm disk: the longest");

    // Between the two: the ring the reckoning gives, to the next twentieth.
    // 256 voices at 0.48 ms of transfer a second each leave 0.377 of the
    // disk's time; 2 x 256 x 0.5 ms / 0.377 is 0.68 s.
    mp::TailReadCost middle;
    middle.files = 16;
    middle.latencyMs = 0.5;
    middle.framesPerMs = 100000.0;
    const double ring = mp::ringSecondsFor(middle, kRate, 256);
    MP_CHECK(std::fabs(ring - 0.7) < 1e-9, "between the two, 0.7 s, got " + std::to_string(ring));
    MP_CHECK(mp::ringSecondsFor(middle, kRate, 64) < ring, "fewer releases, a shorter ring");

    // Measured: a disk of a known cost is read as that cost.
    double clock = 0.0;
    std::vector<std::shared_ptr<mp::SampleTail>> keep;
    std::vector<mp::TailToTime> tails;
    for (int i = 0; i < 20; ++i) {
      keep.push_back(slowTail(clock, 2.0, 20000.0));
      tails.push_back({keep.back().get(), 48000, 2});
    }
    // One too short to time, left out.
    auto shortTail = slowTail(clock, 2.0, 20000.0);
    shortTail->totalFrames = 60000;
    tails.push_back({shortTail.get(), 48000, 2});
    const auto cost = mp::measureTailReads(tails, 16, [&clock] { return clock; });
    MP_CHECK(cost.files == 16, "sixteen files timed, " + std::to_string(cost.files));
    MP_CHECK(std::fabs(cost.latencyMs - 2.0) < 1.0e-6,
             "the fixed part of a read, 2 ms, measured as " + std::to_string(cost.latencyMs));
    MP_CHECK(std::fabs(cost.framesPerMs - 20000.0) < 0.1,
             "and its rate, 20000 frames a millisecond, as " + std::to_string(cost.framesPerMs));
    // By the system's clock, where a read takes what the computer makes of it.
    const auto real = mp::measureTailReads(tails, 4);
    MP_CHECK(real.files == 4 && real.latencyMs >= 0.0 && real.framesPerMs >= 0.0, "four files timed by the system's clock");
    MP_CHECK(mp::measureTailReads({}, 16).files == 0, "no tails, nothing measured");
  }
};
static RingFromDiskTest g_ringFromDisk;

#endif

#ifdef MP_TEST_HAS_AUDIO
// The backing store reads real audio files and hands the voice engine resident
// buffers. This test writes actual WAVs to a temp directory and loads them, so
// it covers the decode path, the Windows-backslash path translation that every
// Hauptwerk ODF depends on, and the preload-head cap.
class SampleLibraryTest final : public mp::test::Test {
public:
  SampleLibraryTest()
    : Test("functional.samples.library", Category::Functional) {}

  static void writeWav(const juce::File& file, int frames, int channels,
                       double sr, int loopStart = -1, int loopEnd = -1) {
    file.getParentDirectory().createDirectory();
    file.deleteFile();
    juce::WavAudioFormat fmt;
    std::unique_ptr<juce::FileOutputStream> os(file.createOutputStream());
    MP_CHECK(os != nullptr, "temp wav is writable");
    // JUCE writes an smpl chunk from these flat metadata keys; see
    // juce_WavAudioFormat.cpp SMPLChunk.
    juce::StringPairArray meta;
    if (loopStart >= 0 && loopEnd > loopStart) {
      meta.set("NumSampleLoops", "1");
      meta.set("Loop0Start", juce::String(loopStart));
      meta.set("Loop0End", juce::String(loopEnd));
      meta.set("Loop0Type", "0");
    }
    std::unique_ptr<juce::AudioFormatWriter> w(
        fmt.createWriterFor(os.release(), sr, static_cast<unsigned>(channels),
                            16, meta, 0));
    MP_CHECK(w != nullptr, "wav writer created");
    juce::AudioBuffer<float> buf(channels, frames);
    for (int c = 0; c < channels; ++c)
      for (int i = 0; i < frames; ++i)
        buf.setSample(c, i, static_cast<float>(
            0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / sr)));
    w->writeFromAudioSampleBuffer(buf, 0, frames);
  }

  void run() override {
    const auto root = juce::File::getSpecialLocation(
        juce::File::tempDirectory).getChildFile("mp_sample_library_test");
    root.deleteRecursively();
    root.createDirectory();

    writeWav(root.getChildFile("sub").getChildFile("a.wav"), 2400, 1, 48000.0);
    writeWav(root.getChildFile("stereo.wav"), 1200, 2, 44100.0);

    mp::OrganModel model;
    // Deliberately Windows-style: this is how every real ODF spells a path.
    mp::SampleRef mono;
    mono.sampleId = 1;
    mono.fileName = "sub\\a.wav";
    model.samples[1] = mono;

    mp::SampleRef stereo;
    stereo.sampleId = 2;
    stereo.fileName = "stereo.wav";
    model.samples[2] = stereo;

    mp::SampleRef missing;
    missing.sampleId = 3;
    missing.fileName = "nope.wav";
    model.samples[3] = missing;

    mp::SampleRef locked;
    locked.sampleId = 4;
    locked.fileName = "secret.hbw"; // ADR-003: never decoded
    model.samples[4] = locked;

    mp::SampleLibrary lib;
    const auto report = lib.loadAll(model, root.getFullPathName().toStdString());

    MP_CHECK(report.loaded == 2, "both readable samples loaded");
    MP_CHECK(report.missing == 1, "the absent file is reported, not fatal");
    MP_CHECK(report.encrypted == 1, "an encrypted sample is skipped and counted");
    MP_CHECK(report.failed == 0, "nothing failed to decode");
    MP_CHECK(lib.residentCount() == 2, "two buffers are resident");
    MP_CHECK(lib.residentBytes() > 0, "resident bytes are accounted");

    auto provider = lib.provider();
    const mp::SampleBuffer* a = provider(1);
    MP_CHECK(a != nullptr, "a Windows-style relative path resolves");
    MP_CHECK(a->numFrames == 2400, "all frames loaded");
    MP_CHECK(a->numChannels == 1, "mono stays mono");
    MP_CHECK(std::fabs(a->sampleRate - 48000.0) < 1e-6, "sample rate read");

    const mp::SampleBuffer* st = provider(2);
    MP_CHECK(st != nullptr, "the stereo file loaded");
    MP_CHECK(st->numChannels == 2, "stereo stays stereo");
    MP_CHECK(std::fabs(st->sampleRate - 44100.0) < 1e-6,
             "a differing sample rate is preserved, not resampled at load");
    // Whichever container holds the audio, it holds one value per channel per
    // frame. Asserting against `frames` alone pinned the test to 32-bit float
    // residency, which stopped being the default when 24-bit arrived.
    const size_t held = st->frames.size() + st->pcm16.size() + st->pcm24.size();
    MP_CHECK(held == static_cast<size_t>(st->numFrames) * 2,
             "stereo frames are interleaved");

    MP_CHECK(provider(3) == nullptr, "a missing sample has no buffer");
    MP_CHECK(provider(4) == nullptr, "an encrypted sample has no buffer");
    MP_CHECK(provider(999) == nullptr, "an unknown id yields nullptr, not a crash");

    // The buffer must actually contain the tone, not zeros. Read it through
    // sample(), which returns the true value whatever the resident format is;
    // walking `frames` directly only worked while 32-bit float was the
    // default and reported silence the day that changed.
    double peak = 0.0;
    for (int64_t i = 0; i < a->numFrames; ++i)
      peak = std::max(peak, std::fabs(static_cast<double>(a->sample(i, 0))));
    MP_CHECK(peak > 0.3, "the decoded buffer holds real audio");

    // A sustain loop in the file's smpl chunk must reach the voice engine:
    // without it a held note plays once and stops, which is the difference
    // between an instrument and a demo.
    writeWav(root.getChildFile("looped.wav"), 2000, 1, 48000.0, 400, 1600);
    mp::SampleRef looped;
    looped.sampleId = 5;
    looped.fileName = "looped.wav";
    model.samples[5] = looped;

    mp::SampleLibrary loopLib;
    loopLib.loadAll(model, root.getFullPathName().toStdString());
    const mp::SampleBuffer* lb = loopLib.provider()(5);
    MP_CHECK(lb != nullptr, "the looped file loaded");
    MP_CHECK(lb->loops(), "the smpl chunk loop was read");
    // dwEnd is the last sample IN the loop; SampleBuffer wants a half-open
    // end, so 1600 in the file means 1601 here. GrandOrgue does the same.
    MP_CHECK(lb->loopStart == 400 && lb->loopEnd == 1601,
             "an inclusive dwEnd becomes a half-open end");

    // A file with no smpl chunk must report no loop rather than inventing one.
    MP_CHECK(!loopLib.provider()(1)->loops(),
             "a file without a loop chunk is not looped");

    // A head shorter than the loop does NOT drop the loop: it is extended to
    // cover it. Dropping it would mean the note stops when the sample runs
    // out, which is not "less preloaded" — it is a broken instrument. Real
    // organ samples run 6-7 s with the loop ending at 3-6 s, so the loop is
    // what dictates how much has to be resident.
    mp::SampleLibrary shortHead;
    shortHead.loadAll(model, root.getFullPathName().toStdString(), 800);
    const mp::SampleBuffer* extended = shortHead.provider()(5);
    MP_CHECK(extended != nullptr, "the short-head load succeeded");
    MP_CHECK(extended->loops(),
             "a head shorter than the loop is extended, not truncated");
    MP_CHECK(extended->numFrames >= extended->loopEnd,
             "the loop end is resident so the note can sustain");
    MP_CHECK(extended->numFrames > 800,
             "the head grew past the requested minimum to reach the loop");

    // And the engine must actually sustain on it.
    {
      mp::VoiceEngine le;
      le.prepare(48000.0, 4, 1);
      le.setSampleProvider(loopLib.provider());
      mp::Pipe lp;
      lp.pipeId = 5;
      mp::PipeLayer ll;
      mp::AttackSample la;
      la.id = 5;
      la.sample.sampleId = 5;
      ll.attacks.push_back(la);
      lp.layers.push_back(ll);
      mp::VoiceStart lvs;
      lvs.pipe = &lp;
      lvs.layer = &lp.layers[0];
      MP_CHECK(le.startVoice(lvs, 1) >= 0, "looped voice started");
      std::vector<float> lo(4096, 0.0f);
      float* lptr[1] = {lo.data()};
      // Well past the 2000-frame file: only a working loop keeps this alive.
      for (int i = 0; i < 6; ++i) le.render(lptr, 1, 4096);
      MP_CHECK(le.activeVoiceCount() == 1,
               "a looped sample sustains past its own length");
    }

    // Several loops in one file is the normal case for an organ sample, and
    // which one to use is a listening preference. Cross-checked against two
    // working players: GrandOrgue reads every loop and selects among them,
    // rusty-pipes takes only the first. Both treat the smpl chunk's end as
    // EXCLUSIVE (wrap when position >= end), which is what the engine does.
    {
      const auto multi = root.getChildFile("multi.wav");
      multi.deleteFile();
      juce::WavAudioFormat fmt;
      std::unique_ptr<juce::FileOutputStream> os(multi.createOutputStream());
      MP_CHECK(os != nullptr, "multi-loop wav is writable");
      juce::StringPairArray meta;
      // Some organ samples use inconsistent loop/cue identifiers, so release
      // selection must depend on cue position rather than identifier matching.
      meta.set("NumSampleLoops", "3");
      meta.set("Loop0Identifier", "1");
      meta.set("Loop0Start", "100"); meta.set("Loop0End", "200");  // len 100
      meta.set("Loop1Identifier", "3");
      meta.set("Loop1Start", "300"); meta.set("Loop1End", "900");  // len 600
      meta.set("Loop2Identifier", "4");
      meta.set("Loop2Start", "950"); meta.set("Loop2End", "1000"); // len  50
      meta.set("NumCuePoints", "4");
      meta.set("Cue0Identifier", "2"); meta.set("Cue0Offset", "100");
      meta.set("Cue1Identifier", "3"); meta.set("Cue1Offset", "300");
      meta.set("Cue2Identifier", "4"); meta.set("Cue2Offset", "950");
      meta.set("Cue3Identifier", "1"); meta.set("Cue3Offset", "1500");
      std::unique_ptr<juce::AudioFormatWriter> w(
          fmt.createWriterFor(os.release(), 48000.0, 1, 16, meta, 0));
      MP_CHECK(w != nullptr, "multi-loop writer created");
      juce::AudioBuffer<float> tone(1, 2000);
      for (int i = 0; i < 2000; ++i)
        tone.setSample(0, i, static_cast<float>(
            0.5 * std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0)));
      w->writeFromAudioSampleBuffer(tone, 0, 2000);
      w.reset();

      mp::SampleRef mref;
      mref.sampleId = 6;
      mref.fileName = "multi.wav";
      mp::OrganModel mm;
      mm.samples[6] = mref;
      const auto rootPath = root.getFullPathName().toStdString();

      mp::SampleLibrary lng, con, fst;
      lng.loadAll(mm, rootPath, 0, mp::LoopSelection::Longest);
      con.loadAll(mm, rootPath, 0, mp::LoopSelection::Conservative);
      fst.loadAll(mm, rootPath, 0, mp::LoopSelection::First);

      const mp::SampleBuffer* bl = lng.provider()(6);
      const mp::SampleBuffer* bc = con.provider()(6);
      const mp::SampleBuffer* bf = fst.provider()(6);
      MP_CHECK(bl && bc && bf, "all three selections loaded the file");
      MP_CHECK(bl->loopStart == 300 && bl->loopEnd == 901,
               "Longest picks the widest loop");
      MP_CHECK(bc->loopStart == 950 && bc->loopEnd == 1001,
               "Conservative picks the narrowest loop");
      MP_CHECK(bf->loopStart == 100 && bf->loopEnd == 201,
               "First picks the file's own first loop");
      MP_CHECK(bl->releaseCue == 1500 && bc->releaseCue == 1500 &&
                   bf->releaseCue == 1500,
               "release cue is the last valid cue point in the file");

      // A malformed file that plays elsewhere (#53, a note that stuck): two
      // overlapping loops, a third overlapping neither, and a fourth running
      // past the last cue into the release tail. Only the first two may be
      // chosen, whatever the selection, and the release still starts at the
      // last cue.
      {
        const auto bad = root.getChildFile("malformed.wav");
        bad.deleteFile();
        std::unique_ptr<juce::FileOutputStream> bos(bad.createOutputStream());
        juce::StringPairArray bm;
        bm.set("NumSampleLoops", "4");
        bm.set("Loop0Start", "100"); bm.set("Loop0End", "199");    // len 100
        bm.set("Loop1Start", "150"); bm.set("Loop1End", "399");    // len 250, overlaps 0
        bm.set("Loop2Start", "600"); bm.set("Loop2End", "649");    // len 50, alone
        bm.set("Loop3Start", "1200"); bm.set("Loop3End", "1799");  // past the last cue
        bm.set("NumCuePoints", "2");
        bm.set("Cue0Identifier", "1"); bm.set("Cue0Offset", "100");
        bm.set("Cue1Identifier", "2"); bm.set("Cue1Offset", "1500");
        std::unique_ptr<juce::AudioFormatWriter> bw(
            fmt.createWriterFor(bos.release(), 48000.0, 1, 16, bm, 0));
        juce::AudioBuffer<float> btone(1, 2000);
        for (int i = 0; i < 2000; ++i)
          btone.setSample(0, i, static_cast<float>(0.5 * std::sin(0.05 * i)));
        bw->writeFromAudioSampleBuffer(btone, 0, 2000);
        bw.reset();
        mp::SampleRef bref;
        bref.sampleId = 7;
        bref.fileName = "malformed.wav";
        mp::OrganModel bmm;
        bmm.samples[7] = bref;
        mp::SampleLibrary blng, bcon, bfst;
        blng.loadAll(bmm, rootPath, 0, mp::LoopSelection::Longest);
        bcon.loadAll(bmm, rootPath, 0, mp::LoopSelection::Conservative);
        bfst.loadAll(bmm, rootPath, 0, mp::LoopSelection::First);
        const mp::SampleBuffer* xl = blng.provider()(7);
        const mp::SampleBuffer* xc = bcon.provider()(7);
        const mp::SampleBuffer* xf = bfst.provider()(7);
        MP_CHECK(xl && xc && xf, "the malformed file loads");
        MP_CHECK(xl->loopStart == 150 && xl->loopEnd == 400,
                 "Longest does not take the loop that runs into the release");
        MP_CHECK(xc->loopStart == 100 && xc->loopEnd == 200,
                 "Conservative does not take the loop that overlaps no other");
        MP_CHECK(xf->loopStart == 100 && xf->releaseCue == 1500 && xl->releaseCue == 1500,
                 "and the release starts at the last cue");
      }

      // St David's rear samples (#189): one loop ending on the file's last
      // frame, and a single cue on the loop's start. That cue marks no
      // release inside the loop, so the loop stays and there is no release.
      {
        const auto f = root.getChildFile("cue-at-loop.wav");
        f.deleteFile();
        std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
        juce::StringPairArray m;
        m.set("NumSampleLoops", "1");
        m.set("Loop0Start", "500"); m.set("Loop0End", "1999");
        m.set("NumCuePoints", "1");
        m.set("Cue0Identifier", "1"); m.set("Cue0Offset", "500");
        std::unique_ptr<juce::AudioFormatWriter> w(
            fmt.createWriterFor(os.release(), 48000.0, 1, 16, m, 0));
        juce::AudioBuffer<float> tone(1, 2000);
        for (int i = 0; i < 2000; ++i)
          tone.setSample(0, i, static_cast<float>(0.5 * std::sin(0.05 * i)));
        w->writeFromAudioSampleBuffer(tone, 0, 2000);
        w.reset();
        mp::SampleRef r;
        r.sampleId = 8;
        r.fileName = "cue-at-loop.wav";
        mp::OrganModel om;
        om.samples[8] = r;
        mp::SampleLibrary lib;
        lib.loadAll(om, rootPath, 0, mp::LoopSelection::Longest);
        const mp::SampleBuffer* b = lib.provider()(8);
        MP_CHECK(b && b->loopStart == 500 && b->loopEnd == 2000,
                 "a cue on the loop start keeps the loop that ends on the last frame");
        MP_CHECK(b && b->releaseCue < 0, "and marks no release");
      }

      // Held notes that stopped after about 5 s (#1461): a cue on the loop's
      // own last frame, and a loop end one past the file's last frame. Both
      // keep the loop; the first still starts the release at that cue.
      for (const int variant : {0, 1}) {
        const auto f = root.getChildFile(variant == 0 ? "cue-on-loop-end.wav" : "end-past-file.wav");
        f.deleteFile();
        std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
        juce::StringPairArray m;
        m.set("NumSampleLoops", "1");
        m.set("Loop0Start", "500");
        m.set("Loop0End", variant == 0 ? "1499" : "2000");
        if (variant == 0) {
          m.set("NumCuePoints", "1");
          m.set("Cue0Identifier", "1"); m.set("Cue0Offset", "1499");
        }
        std::unique_ptr<juce::AudioFormatWriter> w(
            fmt.createWriterFor(os.release(), 48000.0, 1, 16, m, 0));
        juce::AudioBuffer<float> tone(1, 2000);
        for (int i = 0; i < 2000; ++i)
          tone.setSample(0, i, static_cast<float>(0.5 * std::sin(0.05 * i)));
        w->writeFromAudioSampleBuffer(tone, 0, 2000);
        w.reset();
        mp::SampleRef r;
        r.sampleId = 9 + variant;
        r.fileName = f.getFileName().toStdString();
        mp::OrganModel om;
        om.samples[r.sampleId] = r;
        mp::SampleLibrary lib;
        lib.loadAll(om, rootPath, 0, mp::LoopSelection::Longest);
        const mp::SampleBuffer* b = lib.provider()(r.sampleId);
        MP_CHECK(b && b->loops() && b->loopStart == 500,
                 variant == 0 ? "a cue on the loop's last frame keeps the loop"
                              : "a loop end one past the last frame keeps the loop");
        MP_CHECK(b && b->loopEnd == (variant == 0 ? 1500 : 2000),
                 "and the loop ends where the file says");
      }

      // A bell that chimed once (#1548): one loop over the whole file and a
      // cue inside it. An organ defined in GrandOrgue's format keeps the loop,
      // as GrandOrgue does, and the cue marks the file's own release. Any
      // other does the same when the file has no other loop (#1659, Oloron's
      // pedal, whose held notes stopped); with others, the rule of #53 above.
      {
        const auto f = root.getChildFile("bell.wav");
        f.deleteFile();
        std::unique_ptr<juce::FileOutputStream> os(f.createOutputStream());
        juce::StringPairArray m;
        m.set("NumSampleLoops", "1");
        m.set("Loop0Start", "1"); m.set("Loop0End", "1999");
        m.set("NumCuePoints", "1");
        m.set("Cue0Identifier", "1"); m.set("Cue0Offset", "500");
        std::unique_ptr<juce::AudioFormatWriter> w(
            fmt.createWriterFor(os.release(), 48000.0, 1, 16, m, 0));
        juce::AudioBuffer<float> tone(1, 2000);
        for (int i = 0; i < 2000; ++i)
          tone.setSample(0, i, static_cast<float>(0.5 * std::sin(0.05 * i)));
        w->writeFromAudioSampleBuffer(tone, 0, 2000);
        w.reset();
        for (const bool go : {false, true}) {
          mp::SampleRef r;
          r.sampleId = 11;
          r.fileName = "bell.wav";
          mp::OrganModel om;
          om.samples[11] = r;
          if (go) om.grandOrgueRanks["Stop009"] = {};
          mp::SampleLibrary lib;
          lib.loadAll(om, rootPath, 0, mp::LoopSelection::Longest);
          const mp::SampleBuffer* b = lib.provider()(11);
          MP_CHECK(b != nullptr, "the bell loads");
          if (b == nullptr) continue;
          MP_CHECK(b->loops() && b->loopStart == 1 && b->loopEnd == 2000,
                   go ? "a GrandOrgue organ keeps the loop with a cue inside it"
                      : "any other organ keeps it too, the only loop of the file (#1659)");
          MP_CHECK(b->releaseCue == 500, "and its release starts at the cue");
        }
      }

      // The preload head is a MINIMUM, not a cap. A head of 500 frames would
      // cut off every loop in this file, and a sample whose loop is missing
      // does not sustain — the note simply dies. So the read is extended to
      // cover the loop that was chosen, and the head only decides how much
      // MORE than that is resident.
      mp::SampleLibrary capped;
      capped.loadAll(mm, rootPath, 500, mp::LoopSelection::Longest);
      const mp::SampleBuffer* bcap = capped.provider()(6);
      MP_CHECK(bcap != nullptr, "the capped load succeeded");
      MP_CHECK(bcap->loops(),
               "a short head is extended to cover the loop, not truncated");
      MP_CHECK(bcap->loopStart == 300 && bcap->loopEnd == 901,
               "the chosen loop is still the longest one");
      MP_CHECK(bcap->numFrames >= bcap->loopEnd,
               "enough audio is resident to reach the loop end");
      // The read also takes a margin past the loop so the crossfade has
      // material to fade out of. On a file this short that margin covers the
      // rest of it, which is why this checks the bound rather than a size.
      MP_CHECK(bcap->numFrames <= 2000,
               "never reads past the end of the file");
    }

    // Nor is a sample with no loop cut to the head: nothing repeats in a bell,
    // a drum or a noise, so what is not read is not heard.
    mp::SampleLibrary head;
    head.loadAll(model, root.getFullPathName().toStdString(), 500);
    const mp::SampleBuffer* unlooped = head.provider()(1);
    MP_CHECK(unlooped != nullptr && unlooped->numFrames == 2400,
             "a sample with no loop is read whole, whatever the preload head");

    // ...and neither is a release that lives in a file of its own and is not
    // streamed. It has no loop to extend the read to and no marker inside an
    // attack, so the head used to cut it off, and the release stopped dead
    // after the preloaded length: Nancy's R1/R2/RT0 files with "Loop + 1 s"
    // (#120). Without streaming, a release is read whole.
    {
      mp::OrganModel piped = model;
      mp::Rank rank;
      rank.rankId = 40;
      mp::Pipe pipe;
      pipe.pipeId = 41;
      mp::PipeLayer layer;
      mp::AttackSample atk;
      atk.sample.sampleId = 5;  // looped.wav, 2000 frames, loop 400..1600
      layer.attacks.push_back(atk);
      mp::ReleaseSample rel;
      rel.sample.sampleId = 1;  // a.wav, 2400 frames, a release of its own
      layer.releases.push_back(rel);
      pipe.layers.push_back(layer);
      rank.pipes.push_back(pipe);
      piped.ranks[40] = rank;
      mp::SampleLibrary short_;
      short_.loadAll(piped, root.getFullPathName().toStdString(), 500);
      const mp::SampleBuffer* release = short_.provider()(1);
      MP_CHECK(release != nullptr && release->numFrames == 2400,
               "a release in its own file is read whole, whatever the preload head (" +
                   std::to_string(release ? release->numFrames : 0) + " of 2400 frames)");
    }

    // Reloading publishes a new generation; the old provider keeps working,
    // which is what lets a sounding voice survive a reload.
    const mp::SampleBuffer* before = provider(1);
    lib.loadAll(model, root.getFullPathName().toStdString());
    MP_CHECK(before != nullptr, "the retired generation is still readable");
    MP_CHECK(provider(1) != nullptr, "the provider follows the new generation");
    MP_CHECK(provider(1) != before, "a reload really did swap generations");
    lib.retireOldGenerations();
    MP_CHECK(provider(1) != nullptr, "the live generation survives retirement");

    // Feed it straight into the voice engine: the two halves must fit.
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 8, 1);
    eng.setSampleProvider(lib.provider());
    mp::Pipe pipe;
    pipe.pipeId = 1;
    mp::PipeLayer layer;
    mp::AttackSample atk;
    atk.id = 1;
    atk.sample.sampleId = 1;
    layer.attacks.push_back(atk);
    pipe.layers.push_back(layer);
    mp::VoiceStart vs;
    vs.pipe = &pipe;
    vs.layer = &pipe.layers[0];
    MP_CHECK(eng.startVoice(vs, 1) >= 0,
             "the voice engine plays a buffer the library loaded");
    std::vector<float> out(256, 0.0f);
    float* ptrs[1] = {out.data()};
    eng.render(ptrs, 1, 256);
    double rms = 0.0;
    for (float x : out) rms += (double)x * x;
    MP_CHECK(std::sqrt(rms / out.size()) > 0.05,
             "a library-loaded sample actually sounds");

    root.deleteRecursively();
  }
};
static SampleLibraryTest g_sampleLibrary;

// The recorder writes from a background thread, so "it compiled" says very
// little: what matters is that the file is finalised, has the right length,
// and holds the samples that were handed over rather than silence.
class AudioRecorderTest final : public mp::test::Test {
 public:
  AudioRecorderTest()
      : Test("functional.audio.recorder", Category::Functional) {}
  void run() override {
    const auto dir =
        juce::File::getSpecialLocation(juce::File::tempDirectory)
            .getChildFile("mp_rec_test");
    dir.createDirectory();
    const auto wav = dir.getChildFile("take.wav");

    constexpr double kRate = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kBlocks = 40; // 10240 frames
    {
      mp::AudioRecorder rec;
      MP_CHECK(rec.start(wav, kRate, 2), "the recorder opens its file");
      MP_CHECK(rec.isRecording(), "and reports that it is running");

      // A full-scale tone, so silence in the file cannot be mistaken for a
      // quiet-but-present signal.
      juce::AudioBuffer<float> buf(2, kBlock);
      double phase = 0.0;
      for (int b = 0; b < kBlocks; ++b) {
        for (int i = 0; i < kBlock; ++i) {
          const float s = 0.5f * std::sin(phase);
          phase += 2.0 * juce::MathConstants<double>::pi * 440.0 / kRate;
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        rec.write(buf);
      }
      rec.stop();
      MP_CHECK(!rec.isRecording(), "and stops when told to");
    }
    // The destructor has run: whatever the background thread still held must
    // be on disk by now, or a player who quits loses the take.

    MP_CHECK(wav.existsAsFile(), "the file survives the recorder");

    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(
        fm.createReaderFor(wav));
    MP_CHECK(reader != nullptr, "and reads back as a valid WAV");
    if (reader == nullptr) {
      dir.deleteRecursively();
      return;
    }

    MP_CHECK(reader->numChannels == 2, "with both channels");
    MP_CHECK(static_cast<int>(reader->sampleRate) == 48000,
             "at the rate it was given");
    // Nothing dropped: the FIFO has to have carried every block.
    MP_CHECK(reader->lengthInSamples == kBlocks * kBlock,
             "and every frame that was written");

    juce::AudioBuffer<float> back(2, static_cast<int>(reader->lengthInSamples));
    reader->read(&back, 0, static_cast<int>(reader->lengthInSamples), 0, true, true);
    const float mag = back.getMagnitude(0, 0, back.getNumSamples());
    MP_CHECK(mag > 0.4f && mag <= 1.0f,
             "holding the signal, not silence");

    dir.deleteRecursively();
  }
};
static AudioRecorderTest g_audioRecorder;

// #1128: a recording held clicks the organ never played. The writer thread
// had 0.68 s of room; when the disk or the scheduler held it up for longer,
// the block in hand was dropped without a word, and the file jumped. Here the
// writer's thread is held for a few seconds, the way a slow disk holds it,
// while the audio keeps coming: every frame has to reach the file. Past the
// room, what is lost is counted, so the file plus the count is always what
// was handed over.
class AudioRecorderStallTest final : public mp::test::Test {
 public:
  AudioRecorderStallTest()
      : Test("functional.audio.recorder-rides-a-stall", Category::Functional) {}

  // Sleeps once on the writer's thread, and says when it has begun.
  struct Stall final : juce::TimeSliceClient {
    int ms;
    juce::WaitableEvent begun;
    bool done = false;
    explicit Stall(int m) : ms(m) {}
    int useTimeSlice() override {
      if (done) return 1000;
      done = true;
      begun.signal();
      juce::Thread::sleep(ms);
      return 1000;
    }
  };

  static int64_t take(const juce::File& wav, int seconds, int stallMs, int64_t& lost) {
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 480;
    juce::AudioBuffer<float> buf(2, kBlock);
    double phase = 0.0;
    int64_t handed = 0;
    {
      mp::AudioRecorder rec;
      if (!rec.start(wav, kRate, 2)) return -1;
      Stall stall(stallMs);
      rec.writerThread().addTimeSliceClient(&stall);
      rec.writerThread().notify();
      if (!stall.begun.wait(5000)) return -1;
      for (int b = 0; b < seconds * 100; ++b) {
        for (int i = 0; i < kBlock; ++i) {
          const float s = 0.5f * static_cast<float>(std::sin(phase));
          phase += 2.0 * juce::MathConstants<double>::pi * 440.0 / kRate;
          buf.setSample(0, i, s);
          buf.setSample(1, i, s);
        }
        rec.write(buf);
        handed += kBlock;
      }
      rec.stop();
      rec.writerThread().removeTimeSliceClient(&stall);
      lost = rec.framesLost();
    }
    return handed;
  }

  static int64_t lengthOf(const juce::File& wav) {
    juce::AudioFormatManager fm;
    fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(fm.createReaderFor(wav));
    return reader != nullptr ? reader->lengthInSamples : -1;
  }

  void run() override {
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory)
                         .getChildFile("mp_rec_stall_test");
    dir.createDirectory();
    const auto wav = dir.getChildFile("take.wav");

    int64_t lost = -1;
    const int64_t handed = take(wav, 3, 3000, lost);
    const int64_t got = lengthOf(wav);
    MP_CHECK(got == handed,
             "three seconds played while the writer is held all reach the file (" +
                 std::to_string(got) + " of " + std::to_string(handed) + " frames)");
    MP_CHECK(lost == 0, "and none is counted lost");

    const int64_t handed2 = take(wav, 20, 3000, lost);
    const int64_t got2 = lengthOf(wav);
    MP_CHECK(got2 >= 0 && got2 + lost == handed2,
             "past the room, the file and the frames counted lost add up to what was handed over (" +
                 std::to_string(got2) + " + " + std::to_string(lost) + " of " +
                 std::to_string(handed2) + ")");
    MP_CHECK(lost > 0, "and twenty seconds against a held writer do lose some, counted");
    dir.deleteRecursively();
  }
};
static AudioRecorderStallTest g_audioRecorderStall;

// Issue #13: the master fader lived only for the running session. Nothing
// wrote it down, and switching organs (or restarting the app, which is the
// same load path with a colder cache) always found it back at unity.
//
// This exercises the processor's real per-organ files under the player's
// own AppData, the way the app actually saves and loads — graphics-only, per
// the note on loadOrgan(), is exactly the path meant for a headless check
// like this one. A small RAII guard puts every touched file back exactly as
// it was found (including the GLOBAL defaults file, which a real profile on
// this machine may already have), so the test leaves no trace either way.
class MasterGainPersistenceTest final : public mp::test::Test {
public:
  MasterGainPersistenceTest()
    : Test("functional.settings.master-gain", Category::Functional) {}

  struct RestoreFile {
    juce::File file;
    bool existed = false;
    juce::String content;
    explicit RestoreFile(juce::File f) : file(std::move(f)) {
      existed = file.existsAsFile();
      if (existed) content = file.loadFileAsString();
    }
    ~RestoreFile() {
      if (existed) file.replaceWithText(content);
      else file.deleteFile();
    }
  };

  void run() override {
    const juce::File odfA(juce::String(MP_TEST_FIXTURES_DIR) +
                          "/minimal.Organ_Hauptwerk_xml");
    const juce::File odfB(juce::String(MP_TEST_FIXTURES_DIR) +
                          "/minimal.CustomOrgan_Hauptwerk_xml");
    MP_CHECK(odfA.existsAsFile() && odfB.existsAsFile(),
             "both fixtures are present on disk");

    mp::MasterpieceProcessor proc;

    // Guards constructed before anything runs, so whatever state each file
    // is in right now — including "does not exist" — is what comes back.
    RestoreFile keepGlobal(proc.globalSettingsFile());
    RestoreFile keepA(proc.settingsFileFor(odfA));
    RestoreFile keepB(proc.settingsFileFor(odfB));
    // And start from none of them. A real profile's global defaults can carry
    // a saved level, which every organ without settings of its own starts
    // at; read here, it made "starts at unity" fail on a player's machine and
    // pass on a clean CI runner. The guards above put the files back.
    keepGlobal.file.deleteFile();
    keepA.file.deleteFile();
    keepB.file.deleteFile();

    auto gain = [&] {
      const auto* g = proc.apvts().getRawParameterValue("masterGain");
      return g != nullptr ? g->load() : -1.0f;
    };
    auto setGain = [&](float v) {
      if (auto* p = proc.apvts().getParameter("masterGain"))
        p->setValueNotifyingHost(p->convertTo0to1(v));
    };

    // A synthetic organ that has never had anything saved for it starts at
    // unity (0 dB) — whatever the previous processor state happened to be.
    auto r1 = proc.loadOrgan(odfA, 0, /*graphicsOnly=*/true);
    MP_CHECK(r1.ok, "the first fixture loads graphics-only");
    MP_CHECK(std::abs(gain() - 1.0f) < 1e-4f,
             "an organ with nothing saved starts at unity");

    // Move the fader the way the volume slider does, and flush it the way
    // the editor's timer does.
    setGain(0.5f);
    proc.markMasterGainDirty();
    MP_CHECK(proc.saveMasterGainIfDirty(), "the dirty flag causes a write");
    MP_CHECK(!proc.saveMasterGainIfDirty(),
             "and only once — the flag clears itself");
    MP_CHECK(proc.settingsFileFor(odfA).existsAsFile(),
             "a per-organ settings file now holds the level");

    // A different organ, never touched, starts at the level in force when
    // that is below unity (#1342): the player turned down stays turned down.
    auto r2 = proc.loadOrgan(odfB, 0, true);
    MP_CHECK(r2.ok, "the second fixture loads graphics-only");
    MP_CHECK(std::abs(gain() - 0.5f) < 1e-4f,
             "an untouched organ starts at the level in force, below unity");

    // Coming back to the first organ restores exactly what was saved for it,
    // unprompted — no Settings dialog, no explicit save.
    auto r3 = proc.loadOrgan(odfA, 0, true);
    MP_CHECK(r3.ok, "the first fixture reloads");
    MP_CHECK(std::abs(gain() - 0.5f) < 1e-4f,
             "and its own saved level comes back on its own");

    // The write itself has to leave everything else in the file alone: a
    // Settings-dialog change the player only "kept" for the session must
    // never ride along on the next tick of the volume slider.
    const auto fileA = proc.settingsFileFor(odfA);
    fileA.replaceWithText(
        juce::String("# Masterpiece per-organ settings\n") +
        "mono 1\ngain 1.0000\nwind 1\n");
    setGain(0.75f);
    proc.markMasterGainDirty();
    proc.saveMasterGainIfDirty();
    const auto lines = juce::StringArray::fromLines(fileA.loadFileAsString());
    MP_CHECK(lines.contains("mono 1") && lines.contains("wind 1"),
             "lines the gain save did not own survive it untouched");
    MP_CHECK(lines.contains("gain 0.7500"),
             "and the gain line carries the new value");
    // Counted without blank entries: fromLines reports one for the file's
    // closing newline, and that is formatting, not content.
    int contentLines = 0;
    for (const auto& l : lines)
      if (l.trim().isNotEmpty()) ++contentLines;
    MP_CHECK(contentLines == 4,
             "the gain-only save neither duplicated nor dropped a line");

    // And saving again must not grow the file. Before the writer dropped the
    // trailing blank entry, every save added a blank line.
    const auto sizeAfterOne = fileA.getSize();
    setGain(0.6f);
    proc.markMasterGainDirty();
    proc.saveMasterGainIfDirty();
    setGain(0.75f);
    proc.markMasterGainDirty();
    proc.saveMasterGainIfDirty();
    MP_CHECK(fileA.getSize() == sizeAfterOne,
             "repeated saves leave the file the same size");
  }
};
static MasterGainPersistenceTest g_masterGainPersistence;
#endif // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_DSP
// Measures what the swell shades actually do to a signal, rather than only
// checking that the code runs: RMS of a sine through the filter at a given
// shutter position. Every assertion below is a property of a swell box.
class EnclosureResponseTest final : public mp::test::Test {
public:
  EnclosureResponseTest()
    : Test("functional.dsp.enclosure-response", Category::Functional) {}

  // RMS of `hz` fed through the enclosure held at `shutter`, after letting the
  // shutter smoother and the filter settle.
  static double rmsAt(double hz, double shutter, const mp::Enclosure& e,
                      const mp::EngineSwitch& sw, double sr = 48000.0) {
    mp::dsp::EnclosureFilter enc;
    enc.reset(sr);
    enc.snapTo(shutter);
    const double w = 2.0 * 3.141592653589793 * hz / sr;
    // Settle: one full shutter ramp plus filter ring-down.
    for (int i = 0; i < 12000; ++i)
      enc.process(static_cast<float>(std::sin(w * i)), e, shutter, sw);
    double acc = 0.0;
    const int n = 24000;
    for (int i = 0; i < n; ++i) {
      const double y = enc.process(static_cast<float>(std::sin(w * (12000 + i))),
                                   e, shutter, sw);
      acc += y * y;
    }
    return std::sqrt(acc / n);
  }

  // A box stated the way the format states one: loudest at one frequency,
  // quieter towards another, plus an overall loss.
  static mp::Enclosure box(double closedMax, double closedMin, double shelfDb,
                           double openMax, double openMin, double attnDb) {
    mp::Enclosure e;
    e.enclosureId = 1;
    e.name = "Swell";
    e.closedMaxHz = closedMax;
    e.closedMinHz = closedMin;
    e.closedShelfDb = shelfDb;
    e.openMaxHz = openMax;
    e.openMinHz = openMin;
    e.closedAttnDb = attnDb;
    e.openAttnDb = 0.0;
    e.filterParamsFromPipes = true;
    return e;
  }

  static double db(double ratio) { return 20.0 * std::log10(ratio); }

  void run() override {
    mp::EngineSwitch full;

    // A swell that dulls the treble: Nancy's shape, loudest at 880 Hz and
    // 7 dB quieter by 6 kHz when closed, 8 dB down overall.
    const mp::Enclosure lowpass = box(880.0, 6160.0, 7.0, 3519.0, 8800.0, -8.0);
    const double bassOpen = rmsAt(200.0, 1.0, lowpass, full);
    const double bassShut = rmsAt(200.0, 0.0, lowpass, full);
    const double trebleOpen = rmsAt(6000.0, 1.0, lowpass, full);
    const double trebleShut = rmsAt(6000.0, 0.0, lowpass, full);
    MP_CHECK(bassShut < bassOpen, "closing the box attenuates the bass");
    MP_CHECK(trebleShut < trebleOpen, "closing the box attenuates the treble");
    MP_CHECK((trebleShut / trebleOpen) < (bassShut / bassOpen),
             "a closed box dulls the treble more than the bass");
    MP_CHECK(std::fabs(db(bassShut / bassOpen) + 8.0) < 1.5,
             "the bass of a closed box loses its overall figure: " +
                 std::to_string(db(bassShut / bassOpen)) + " dB");
    MP_CHECK(std::fabs(db(trebleShut / trebleOpen) + 15.0) < 2.0,
             "and the treble loses that and the shelf's depth: " +
                 std::to_string(db(trebleShut / trebleOpen)) + " dB");

    // An open box is out of the way whatever its figures say: the depth falls
    // to nothing with the shades open (#205).
    MP_CHECK(std::fabs(db(rmsAt(200.0, 1.0, lowpass, full) / std::sqrt(0.5))) < 1.0,
             "an open box leaves the bass alone");
    MP_CHECK(std::fabs(db(rmsAt(6000.0, 1.0, lowpass, full) / std::sqrt(0.5))) < 1.0,
             "and the treble");

    // A box that states no shelf filters nothing and moves its level alone.
    {
      const mp::Enclosure flat = box(880.0, 6160.0, 0.0, 3519.0, 8800.0, -8.0);
      const double bass = db(rmsAt(200.0, 0.0, flat, full) / rmsAt(200.0, 1.0, flat, full));
      const double treble = db(rmsAt(6000.0, 0.0, flat, full) / rmsAt(6000.0, 1.0, flat, full));
      MP_CHECK(std::fabs(bass + 8.0) < 1.0,
               "a box with no shelf lowers the bass by its level alone: " + std::to_string(bass));
      MP_CHECK(std::fabs(treble - bass) < 1.0,
               "and the treble by the same amount: " + std::to_string(treble));
    }

    // Bethesda Redeemer's own figures, and the report behind them: closed 3 dB
    // down with the quietest point at 175 Hz and the loudest at 12 kHz, which
    // is the format's high-pass. Read as a low-pass corner, the engine moved a
    // level over 12 kHz and the shades did nearly nothing (#591).
    {
      const mp::Enclosure hp = box(12075.0, 175.0, 9.33, 16250.0, 175.0, -3.0);
      const double bass = db(rmsAt(100.0, 0.0, hp, full) / rmsAt(100.0, 1.0, hp, full));
      const double treble = db(rmsAt(8000.0, 0.0, hp, full) / rmsAt(8000.0, 1.0, hp, full));
      MP_CHECK(bass < -10.0 && bass > -14.0,
               "these shades take the bass down by the level and the shelf: " +
                   std::to_string(bass) + " dB");
      MP_CHECK(treble < -1.5 && treble > -4.5,
               "and leave the treble at the level alone: " + std::to_string(treble) + " dB");
      MP_CHECK(bass < treble - 6.0,
               "so closing the box is audible: " + std::to_string(treble - bass) + " dB between them");

      // The shoe swept from shut to open in a quarter of a second, in the
      // blocks the engine renders: the shelf is placed once a block, and the
      // tone must move no further from one sample to the next than a steady
      // tone of its loudness does. A click is a jump many times that.
      const double sr = 48000.0, hz = 220.0;
      const int blockLen = 256, blocks = static_cast<int>(0.25 * sr) / blockLen;
      mp::dsp::EnclosureFilter enc;
      enc.prepare({sr, static_cast<juce::uint32>(blockLen), 2u});
      enc.snapTo(0.0);
      juce::AudioBuffer<float> buf(2, blockLen);
      const double w = 2.0 * 3.141592653589793 * hz / sr;
      int64_t t = 0;
      float last = 0.0f, worstStep = 0.0f, loudest = 0.0f, apart = 0.0f;
      for (int b = -40; b < blocks + 40; ++b) {
        for (int i = 0; i < blockLen; ++i, ++t)
          for (int ch = 0; ch < 2; ++ch) buf.setSample(ch, i, static_cast<float>(std::sin(w * t)));
        const double shoe = std::clamp(static_cast<double>(b) / blocks, 0.0, 1.0);
        enc.processBlock(juce::dsp::AudioBlock<float>(buf), hp, shoe, full);
        for (int i = 0; i < blockLen; ++i) {
          const float y = buf.getSample(0, i);
          apart = std::max(apart, std::fabs(y - buf.getSample(1, i)));
          if (b > -40 || i > 0) worstStep = std::max(worstStep, std::fabs(y - last));
          loudest = std::max(loudest, std::fabs(y));
          last = y;
        }
      }
      MP_CHECK(apart < 1e-6f, "both channels filtered alike: " + std::to_string(apart));
      // A steady sine of peak A moves at most A * w per sample.
      const float steady = loudest * static_cast<float>(w);
      MP_CHECK(worstStep < steady * 1.5f,
               "the sweep is smooth: worst step " + std::to_string(worstStep) + " against " +
                   std::to_string(steady) + " for a steady tone");
    }

    // Loudness must rise monotonically as the shoe opens - no dead spots or
    // reversals anywhere in the shoe's travel.
    double prev = -1.0;
    for (int step = 0; step <= 10; ++step) {
      const double r = rmsAt(440.0, step / 10.0, lowpass, full);
      MP_CHECK(r > prev, "loudness rises monotonically as the shoe opens");
      prev = r;
    }

    // Out-of-range shutter values must be clamped, not extrapolated.
    MP_CHECK(std::fabs(rmsAt(440.0, 2.0, lowpass, full) - rmsAt(440.0, 1.0, lowpass, full)) < 1e-6,
             "a shutter above 1 clamps to fully open");
    MP_CHECK(std::fabs(rmsAt(440.0, -1.0, lowpass, full) - rmsAt(440.0, 0.0, lowpass, full)) < 1e-6,
             "a shutter below 0 clamps to fully closed");
  }
};
static EnclosureResponseTest g_encResponse;

// A swell shoe is swept constantly while notes sound; the filter must stay
// well-behaved under that modulation and must never emit a non-finite sample.
class EnclosureModulationTest final : public mp::test::Test {
public:
  EnclosureModulationTest()
    : Test("functional.dsp.enclosure-modulation", Category::Functional) {}
  void run() override {
    mp::EngineSwitch full;
    mp::Enclosure e;
    e.enclosureId = 1;
    e.name = "Swell";
    e.closedMaxHz = 800.0;
    e.closedMinHz = 12000.0;
    e.closedShelfDb = 24.0;
    e.closedAttnDb = -24.0;
    mp::dsp::EnclosureFilter enc;
    enc.reset(48000.0);

    // Sweep the shoe as fast as a player can kick it, for ten seconds.
    double peak = 0.0;
    for (int i = 0; i < 480000; ++i) {
      const double shutter = 0.5 + 0.5 * std::sin(2.0 * 3.141592653589793 * 4.0 * i / 48000.0);
      const float x = static_cast<float>(std::sin(2.0 * 3.141592653589793 * 440.0 * i / 48000.0));
      const float y = enc.process(x, e, shutter, full);
      MP_CHECK(std::isfinite(y), "a swept enclosure never emits NaN or inf");
      peak = std::max(peak, std::fabs(static_cast<double>(y)));
    }
    MP_CHECK(peak < 2.0, "a swept enclosure does not blow up");

    // A degenerate enclosure (zero/negative frequencies from a broken ODF)
    // must be survivable, not a crash or a NaN factory.
    mp::Enclosure bad;
    bad.enclosureId = 2;
    bad.name = "Broken";
    bad.closedMaxHz = 0.0;
    bad.closedMinHz = -5.0;
    bad.closedShelfDb = 24.0;
    bad.closedAttnDb = -24.0;
    mp::dsp::EnclosureFilter badEnc;
    badEnc.reset(48000.0);
    for (int i = 0; i < 4800; ++i) {
      const float y = badEnc.process(0.5f, bad, 0.5, full);
      MP_CHECK(std::isfinite(y), "a malformed enclosure still produces finite audio");
    }

    // The filter must stay stable at any sample rate the host might hand us.
    for (double sr : {44100.0, 48000.0, 96000.0, 192000.0}) {
      mp::dsp::EnclosureFilter r;
      r.reset(sr);
      for (int i = 0; i < 4800; ++i)
        MP_CHECK(std::isfinite(r.process(0.5f, e, 0.7, full)),
                 "the enclosure is stable at every supported sample rate");
      MP_CHECK(r.cutoffHz() < sr * 0.5,
               "cutoff stays below Nyquist at every sample rate");
    }
  }
};
static EnclosureModulationTest g_encModulation;

// The tremulant ramps its rate and depth rather than switching instantly, and
// both must stay bounded and monotonic whatever the ODF asks for.
class TremulantRampTest final : public mp::test::Test {
public:
  TremulantRampTest()
    : Test("functional.dsp.tremulant-ramp", Category::Functional) {}
  void run() override {
    mp::EngineSwitch full;
    const mp::Tremulant t{1, "Trem", 6.0, 5.0, 50.0, 50.0, false, 0};

    mp::dsp::TremulantLfo trem;
    trem.reset(48000.0);
    MP_CHECK(trem.currentDepth() == 0.0f, "a tremulant starts at zero depth");

    // Engaging ramps depth up monotonically and reaches full depth.
    //
    // "Monotonically" needs a tolerance, and the honest way to set one is to
    // measure the dip rather than guess at it. A linear ramp of ~25k steps
    // accumulates float error as it climbs, and JUCE snaps exactly to the
    // target on the last step, so that step can correct DOWNWARD by whatever
    // the accumulation had drifted upward. That artifact is a fraction of a
    // percent over one sample and inaudible; a real dip in a tremulant
    // envelope — a re-armed ramp, a reset mid-flight — would be orders of
    // magnitude larger and would be heard as a stutter.
    float prev = -1.0f;
    float worstDip = 0.0f;
    for (int i = 0; i < 48000; ++i) {
      trem.nextSample(t, true, full);
      const float now = trem.currentDepth();
      if (prev >= 0.0f) worstDip = std::max(worstDip, prev - now);
      prev = now;
    }
    MP_CHECK(worstDip < 0.01f,
             "engaging never dips the depth envelope audibly");
    MP_CHECK(trem.currentDepth() > 0.99f, "depth reaches full within a second");
    MP_CHECK(std::fabs(trem.currentRateHz() - t.engagedHz) < 0.05,
             "the rate glides to the engaged rate");

    // Cancelling ramps back down to silence.
    for (int i = 0; i < 96000; ++i) trem.nextSample(t, false, full);
    MP_CHECK(trem.currentDepth() < 0.01f, "cancelling returns the depth to zero");
    MP_CHECK(std::fabs(trem.currentRateHz() - t.disengagedHz) < 0.05,
             "the rate glides back to the disengaged rate");

    // snapTo skips the ramp for registration recall.
    mp::dsp::TremulantLfo snap;
    snap.reset(48000.0);
    snap.snapTo(t, true);
    MP_CHECK(snap.currentDepth() > 0.99f, "snapTo reaches full depth at once");

    // A faster start percentage must reach depth sooner than a slow one.
    auto samplesToFullDepth = [&](double startPercent) {
      mp::Tremulant tt = t;
      tt.startPercent = startPercent;
      mp::dsp::TremulantLfo lfo;
      lfo.reset(48000.0);
      for (int i = 0; i < 480000; ++i) {
        lfo.nextSample(tt, true, full);
        if (lfo.currentDepth() > 0.99f) return i;
      }
      return 480000;
    };
    MP_CHECK(samplesToFullDepth(100.0) < samplesToFullDepth(0.0),
             "a higher start percentage engages the tremulant sooner");

    // Output stays in [-1, 1] and finite even with a nonsense rate.
    mp::Tremulant wild = t;
    wild.engagedHz = 1.0e6;
    mp::dsp::TremulantLfo wildLfo;
    wildLfo.reset(48000.0);
    for (int i = 0; i < 48000; ++i) {
      const float y = wildLfo.nextSample(wild, true, full);
      MP_CHECK(std::isfinite(y) && std::fabs(y) <= 1.0001f,
               "a nonsense tremulant rate stays bounded and finite");
    }
  }
};
static TremulantRampTest g_tremRamp;

class DspFastPathTest final : public mp::test::Test {
public:
  DspFastPathTest()
    : Test("functional.dsp.simple-wav-fast-path", Category::Functional) {}
  void run() override {
    // ADR-005: simpleWavOnly must bypass every DSP block identity-wise.
    const mp::EngineSwitch simple;
    MP_CHECK(!simple.simpleWavOnly, "default EngineSwitch is full DSP");
    mp::EngineSwitch bypass = simple;
    bypass.simpleWavOnly = true; // ADR-005 bypass mode under test

    mp::EngineSwitch full; // full DSP path
    full.simpleWavOnly = false;

    // The wind solver has its own test now; here it only has to prove it obeys
    // the bypass, like every other DSP block.
    mp::OrganModel model;
    mp::WindSolver wind;
    wind.reset(model);
    const std::unordered_set<mp::Id> nothingEngaged;
    MP_CHECK(!wind.advance(0.001, bypass, nothingEngaged),
             "wind solver must no-op in simple mode");
    const auto mod = wind.modFor(1);
    MP_CHECK(mod.ampMul == 1.0 && mod.pitchRatio == 1.0,
             "and modulate nothing while it is off");

    mp::dsp::TremulantLfo trem;
    trem.reset(48000.0);
    const mp::Tremulant t{1, "Trem", 6.0, 5.0, 0.0, 100.0, false, 0};
    MP_CHECK(trem.nextSample(t, true, bypass) == 0.0f,
             "tremulant must output 0 in simple mode");
    for (int i = 0; i < 1000; ++i) {
      const float s = trem.nextSample(t, true, full);
      MP_CHECK(std::fabs(s) <= 1.0001f, "tremulant output bounded");
    }

    mp::dsp::EnclosureFilter enc;
    enc.reset(48000.0);
    mp::Enclosure e;
    e.enclosureId = 1;
    e.name = "Sw";
    e.closedMaxHz = 800.0;
    e.closedMinHz = 12000.0;
    e.closedShelfDb = 24.0;
    e.closedAttnDb = -24.0;
    MP_CHECK(enc.process(0.5f, e, 0.0, bypass) == 0.5f,
             "enclosure must pass through in simple mode");
    float out = 0.0f;
    for (int i = 0; i < 2000; ++i)
      out = enc.process(0.5f, e, 1.0, full);
    MP_CHECK(std::fabs(out - 0.5f) < 1e-3f,
             "open enclosure converges to identity (inertia smoothing)");
  }
};
static DspFastPathTest g_dspFastPath;
#endif

// ---------------------------------------------------------------- perf
// CPU-time based (rusage / GetProcessTimes), floors relaxed in Debug builds
// (GO runs perf in Debug+Release; our CI perf job is Release-only, ADR-009).
// Engine render/stress benches join this category with M1.5/M2.2 (ROADMAP).

class OdfScanThroughputTest final : public mp::test::Test {
public:
  OdfScanThroughputTest()
    : Test("perf.odf.scan-throughput", Category::Perf) {}
  void run() override {
    std::string xml =
        "<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\">"
        "<ObjectList ObjectType=\"_General\"><_General>"
        "<Identification_UniqueOrganID>1</Identification_UniqueOrganID>"
        "</_General></ObjectList>"
        "<ObjectList ObjectType=\"Rank\"><Rank><RankID>7</RankID><Name>P</Name></Rank></ObjectList>"
        "<ObjectList ObjectType=\"Pipe_SoundEngine01\">";
    const int n = 60000;
    xml.reserve(static_cast<size_t>(n) * 220 + xml.size());
    for (int i = 0; i < n; ++i)
      xml += "<Pipe_SoundEngine01><PipeID>" + std::to_string(1000 + i) +
             "</PipeID><RankID>7</RankID><NormalMIDINoteNumber>" +
             std::to_string(36 + (i % 61)) +
             "</NormalMIDINoteNumber></Pipe_SoundEngine01>";
    xml += "</ObjectList></Hauptwerk>";

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    mp::test::Timing t = mp::test::measure([&] {
      l.loadFromXmlString(xml, "perf.Organ_Hauptwerk_xml", o, m, d);
    });
    const double mbPerSec = (static_cast<double>(xml.size()) / 1e6) / t.wallSeconds;
#ifdef NDEBUG
    const double floorMbPerSec = 5.0;
#else
    const double floorMbPerSec = 1.0;
#endif
    std::printf("        %zu bytes in %.3fs wall / %.3fs cpu -> %.1f MB/s (floor %.1f)\n",
                xml.size(), t.wallSeconds, t.cpuSeconds, mbPerSec, floorMbPerSec);
    MP_CHECK(mbPerSec > floorMbPerSec,
             "ODF scan slower than floor (was " + std::to_string(mbPerSec) + ")");
  }
};
static OdfScanThroughputTest g_odfScan;

// Polyphony benchmark against the perf budget (ROADMAP: 500 voices on a
// laptop, 2000 on a console, underrun-free at 256-1024 frames). Reports the
// real-time ratio: how much faster than real time the render runs. Anything
// at or below 1.0 means the engine cannot keep up at this polyphony.
// The console target is 2000 voices, which one thread does not reach. This
// measures the same workload across the worker pool and reports the speedup,
// so a regression in the threading shows up as a number rather than a stall.
class VoicePolyphonyThreadedPerfTest final : public mp::test::Test {
public:
  VoicePolyphonyThreadedPerfTest()
    : Test("perf.voice.polyphony-threaded", Category::Perf) {}
  void run() override {
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kVoices = 2000; // the console target
    constexpr int kBlocks = 200;

    auto measure = [&](int threads) {
      voicetest::Fixture fx;
      mp::VoiceEngine eng;
      eng.prepare(kSampleRate, kVoices, 2, kBlock);
      eng.setSampleProvider(fx.provider());
      // The vector paths, as the faster engine (on by default) gives them.
      eng.setSimd(true);
      if (threads > 1) eng.setRenderThreads(threads, 8);
      for (int i = 0; i < kVoices; ++i) {
        mp::VoiceStart st;
        st.pipe = &fx.pipe;
        st.layer = &fx.pipe.layers[0];
        st.ratio = 1.0 + 0.0005 * (i % 97);
        st.gain = 0.01f;
        eng.startVoice(st, static_cast<uint64_t>(i + 1));
      }
      std::vector<float> l(kBlock, 0.0f), r(kBlock, 0.0f);
      float* out[2] = {l.data(), r.data()};
      // WALL time, not CPU time: std::clock() sums across threads, so it can
      // never show a speedup — it would rise with thread count even when the
      // render finishes sooner. What an audio callback cares about is elapsed
      // time against the block deadline.
      const auto t0 = std::chrono::steady_clock::now();
      for (int b = 0; b < kBlocks; ++b) {
        std::fill(l.begin(), l.end(), 0.0f);
        std::fill(r.begin(), r.end(), 0.0f);
        eng.render(out, 2, kBlock);
      }
      const auto t1 = std::chrono::steady_clock::now();
      return std::chrono::duration<double>(t1 - t0).count();
    };

    const double audioSec = (kBlocks * kBlock) / kSampleRate;
    const double oneThread = measure(1);
    const unsigned hw = std::thread::hardware_concurrency();
    const int threads = static_cast<int>(hw > 1 ? std::min(hw, 8u) : 2u);
    const double manyThreads = measure(threads);

    const double rtOne = audioSec / oneThread;
    const double rtMany = audioSec / manyThreads;
    std::printf("        %d voices @ %d frames: 1 thread %.3fs wall (%.2fx rt), "
                "%d threads %.3fs wall (%.2fx rt) -> %.2fx speedup\n",
                kVoices, kBlock, oneThread, rtOne, threads, manyThreads, rtMany,
                oneThread / manyThreads);

    MP_CHECK(oneThread > 0.0 && manyThreads > 0.0, "both runs were measurable");
    // The pool must actually help. A modest floor, because CI machines are
    // shared and a strict speedup target would be flaky — but a pool that
    // makes things SLOWER is a real regression and must fail here.
    MP_CHECK(manyThreads < oneThread,
             "the worker pool renders 2000 voices faster than one thread");
  }
};
static VoicePolyphonyThreadedPerfTest g_voicePerfThreaded;


class VoicePolyphonyPerfTest final : public mp::test::Test {
public:
  VoicePolyphonyPerfTest()
    : Test("perf.voice.polyphony", Category::Perf) {}
  void run() override {
    constexpr double kSampleRate = 48000.0;
    constexpr int kBlock = 256;
    constexpr int kVoices = 512;
    constexpr int kBlocks = 400; // ~2.1 s of audio

    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(kSampleRate, kVoices, 2);
    eng.setSampleProvider(fx.provider());

    // Fill the pool. Slightly detuned per voice so no two cursors march in
    // lockstep — that is what a real chord with temperament looks like, and it
    // defeats any accidental cache-friendliness a uniform ratio would give.
    for (int i = 0; i < kVoices; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.velocity = 64 + (i % 60);
      st.ratio = 1.0 + 0.0005 * (i % 97);
      st.gain = 0.02f;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    MP_CHECK(eng.activeVoiceCount() == kVoices, "the full pool is sounding");

    std::vector<float> l(kBlock, 0.0f), r(kBlock, 0.0f);
    float* out[2] = {l.data(), r.data()};

    const auto t0 = std::clock();
    for (int b = 0; b < kBlocks; ++b) {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, kBlock);
    }
    const auto t1 = std::clock();

    const double cpuSec = static_cast<double>(t1 - t0) / CLOCKS_PER_SEC;
    const double audioSec = (kBlocks * kBlock) / kSampleRate;
    const double realtimeRatio = cpuSec > 0.0 ? audioSec / cpuSec : 9999.0;

    std::printf("        %d voices, %d-frame blocks: %.3fs cpu for %.2fs audio"
                " -> %.1fx realtime (floor 1.0)\n",
                kVoices, kBlock, cpuSec, audioSec, realtimeRatio);

    MP_CHECK(eng.activeVoiceCount() == kVoices,
             "every voice survived the run (loops kept them sounding)");
    MP_CHECK(realtimeRatio > 1.0,
             "512 voices must render faster than real time");
  }
};
static VoicePolyphonyPerfTest g_voicePerf;

// A full chord on every stop, started in one block: 1000 different pipes,
// each start looking for the pipe already speaking (#521) and finding none,
// which is the dearest case for that search. Timed against the same starts
// without it.
class VoiceChordStartPerfTest final : public mp::test::Test {
public:
  VoiceChordStartPerfTest() : Test("perf.voice.chord-start", Category::Perf) {}
  void run() override {
    constexpr int kPipes = 1000;
    constexpr int kRounds = 20;
    voicetest::Fixture fx;
    std::vector<mp::Pipe> pipes(kPipes, fx.pipe);
    for (int i = 0; i < kPipes; ++i) pipes[static_cast<size_t>(i)].pipeId = 1000 + i;
    auto timeStarts = [&](bool join) {
      double best = 1e9;
      for (int round = 0; round < kRounds; ++round) {
        mp::VoiceEngine eng;
        eng.prepare(48000.0, 1024, 2);
        eng.setSampleProvider(fx.provider());
        const auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kPipes; ++i) {
          mp::VoiceStart st;
          st.pipe = &pipes[static_cast<size_t>(i)];
          st.layer = &pipes[static_cast<size_t>(i)].layers[0];
          st.joinSpeaking = join;
          eng.startVoice(st, static_cast<uint64_t>(i / 60 + 1));
        }
        const auto t1 = std::chrono::steady_clock::now();
        MP_CHECK(eng.activeVoiceCount() == kPipes, "every pipe of the chord speaks");
        best = std::min(best, std::chrono::duration<double, std::milli>(t1 - t0).count());
      }
      return best;
    };
    const double plain = timeStarts(false);
    const double joined = timeStarts(true);
    std::printf("        %d pipes started in one block: %.3f ms, %.3f ms looking for the pipe "
                "already speaking (a 256-frame block is 5.333 ms)\n",
                kPipes, plain, joined);
    MP_CHECK(joined < 5.333, "the chord starts within one block");
  }
};
static VoiceChordStartPerfTest g_voiceChordStartPerf;

// A key let go opens its own voices and no other key's (#1582): 3,000 held
// voices over 50 keys, a pipe two keys hold, and the time 16 keys take.
class KeyReleaseIndexTest final : public mp::test::Test {
public:
  KeyReleaseIndexTest() : Test("functional.voice.key-release-index", Category::Functional) {}
  void run() override {
    constexpr int kPipes = 3000;
    voicetest::Fixture fx;
    std::vector<mp::Pipe> pipes(kPipes, fx.pipe);
    for (int i = 0; i < kPipes; ++i) pipes[static_cast<size_t>(i)].pipeId = 1000 + i;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 4096, 2);
    eng.setSampleProvider(fx.provider());
    std::vector<int> slots(kPipes, -1);
    const auto key = [](int i) { return static_cast<uint64_t>(i / 60 + 1); };
    for (int i = 0; i < kPipes; ++i) {
      mp::VoiceStart st;
      st.pipe = &pipes[static_cast<size_t>(i)];
      st.layer = &pipes[static_cast<size_t>(i)].layers[0];
      st.joinSpeaking = true;
      slots[static_cast<size_t>(i)] = eng.startVoice(st, key(i));
    }
    // Key 99 holds key 1's first pipe too.
    {
      mp::VoiceStart st;
      st.pipe = &pipes[0];
      st.layer = &pipes[0].layers[0];
      st.joinSpeaking = true;
      MP_CHECK(eng.startVoice(st, 99) == slots[0], "a second key joins the speaking pipe");
    }
    const auto released = [&](int i) {
      return eng.voice(slots[static_cast<size_t>(i)]).phase == mp::VoicePhase::Release;
    };
    const auto count = [&](uint64_t k) {
      int n = 0;
      for (int i = 0; i < kPipes; ++i) n += key(i) == k && released(i) ? 1 : 0;
      return n;
    };
    eng.noteOff(7, mp::NoteRelease{});
    int others = 0;
    for (int i = 0; i < kPipes; ++i) others += key(i) != 7 && released(i) ? 1 : 0;
    MP_CHECK(count(7) == 60 && others == 0,
             "key 7 lets its 60 pipes go and no other: " + std::to_string(count(7)) + ", " + std::to_string(others));
    eng.noteOff(1, mp::NoteRelease{});
    MP_CHECK(count(1) == 59 && !released(0), "key 1 lets 59 go; the pipe key 99 holds speaks on");
    eng.noteOff(99, mp::NoteRelease{});
    MP_CHECK(released(0), "and goes with key 99");
    const auto t0 = std::chrono::steady_clock::now();
    for (uint64_t k = 10; k < 26; ++k) eng.noteOff(k, mp::NoteRelease{});
    const double us = std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count();
    int gone = 0;
    for (uint64_t k = 10; k < 26; ++k) gone += count(k);
    MP_CHECK(gone == 16 * 60, "16 keys let 960 pipes go: " + std::to_string(gone));
    std::printf("        16 keys let go over %d held voices: %.0f us\n", kPipes, us);
  }
};
static KeyReleaseIndexTest g_keyReleaseIndex;

// The whole engine with and without the vector runs: 512 looping voices, as
// perf.voice.polyphony, in two storage formats. The ratio is what an
// optimised build buys in polyphony on this machine.
class VoiceSimdPerfTest final : public mp::test::Test {
public:
  VoiceSimdPerfTest() : Test("perf.voice.polyphony-simd", Category::Perf) {}

  static double realtime(mp::simd::Isa isa, voicetest::Fixture& fx, int voices,
                         double loopFadeMs = 0.0, double spread = 0.0005, bool eight = false) {
    constexpr double kRate = 48000.0;
    constexpr int kBlock = 256, kBlocks = 400;
    mp::VoiceEngine eng;
    eng.prepare(kRate, voices, 2);
    eng.setSimdIsa(isa);
    eng.setEightTaps(eight);
    eng.setSampleProvider(fx.provider());
    for (int i = 0; i < voices; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.velocity = 64 + (i % 60);
      st.ratio = 1.0 + spread * (i % 97);
      st.gain = 0.02f;
      st.loopCrossfadeMs = loopFadeMs;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    std::vector<float> l(kBlock), r(kBlock);
    float* out[2] = {l.data(), r.data()};
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < kBlocks; ++b) {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, kBlock);
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return (kBlocks * kBlock / kRate) / s;
  }

  void run() override {
    // Every unit this machine has, each against the per-frame path.
    const auto units = mp::simd::available();
    for (int format = 0; format < 2; ++format) {
      voicetest::Fixture fx;
      if (format == 1) {
        // Stereo, 16-bit, a second long: a typical resident attack.
        fx.attack = voicetest::makeTone(440.0, 48000.0, 48000, 2);
        fx.attack.pcm16.resize(fx.attack.frames.size());
        for (size_t i = 0; i < fx.attack.frames.size(); ++i)
          fx.attack.pcm16[i] = static_cast<int16_t>(std::lround(fx.attack.frames[i] * 32767.0f));
        fx.attack.pcmScale = 1.0f / 32767.0f;
        fx.attack.frames.clear();
      }
      const double off = realtime(mp::simd::Isa::None, fx, 512);
      for (const auto isa : units) {
        const double on = realtime(isa, fx, 512);
        std::printf("        512 voices, %s: per-frame %.1fx realtime, %s runs %.1fx realtime (%.2fx)\n",
                    format == 0 ? "mono float  " : "stereo 16-bit", off, mp::simd::isaName(isa), on,
                    on / off);
        MP_CHECK(off > 0.0 && on > 0.0, "both ways rendered");
        // Every voice at the pitch it was recorded at: no interpolation.
        const double recorded = realtime(isa, fx, 512, 0.0, 0.0);
        std::printf("        512 voices, %s at the recorded pitch: %s runs %.1fx realtime (%.2fx of the runs above)\n",
                    format == 0 ? "mono float  " : "stereo 16-bit", mp::simd::isaName(isa), recorded,
                    recorded / on);
        MP_CHECK(recorded > 0.0, "the recorded pitch rendered");
        // Off that pitch, with the frames between made from eight.
        const double eight = realtime(isa, fx, 512, 0.0, 0.0005, true);
        std::printf("        512 voices, %s from eight taps: %s runs %.1fx realtime (%.2fx of the runs from four)\n",
                    format == 0 ? "mono float  " : "stereo 16-bit", mp::simd::isaName(isa), eight, eight / on);
        MP_CHECK(eight > 0.0, "the runs from eight taps rendered");
      }
    }

    // A loop's fade on every pass: 80 ms, which is what a compact definition
    // means by writing none, over a bass loop and two treble loops.
    if (units.empty()) return;
    for (const int loopFrames : {48000, 4800, 2400}) {
      voicetest::Fixture fx;
      fx.attack = voicetest::makeTone(440.0, 48000.0, 4000 + loopFrames, 2);
      fx.attack.loopStart = 4000;
      const double hard = realtime(mp::simd::detect(), fx, 512);
      const double faded = realtime(mp::simd::detect(), fx, 512, 80.0);
      std::printf("        512 voices, %5d frame loop: %.1fx realtime hard, %.1fx with a fade (%.2fx)\n",
                  loopFrames, hard, faded, faded / hard);
      MP_CHECK(hard > 0.0 && faded > 0.0, "both ways rendered");
    }
  }
};
static VoiceSimdPerfTest g_voiceSimdPerf;

// Buses nobody sounds on cost nothing and stay silent: renderBuses with helper
// threads, voices on two of sixteen buses, matches the same voices rendered by
// the audio thread alone, with equal shares and with dynamic chunks (#1588).
class VoiceSparseBusSumTest final : public mp::test::Test {
public:
  VoiceSparseBusSumTest() : Test("functional.voice.sparse-bus-sum", Category::Functional) {}

  static constexpr int kBuses = 16;
  static constexpr int kFrames = 64;
  static constexpr int kBlocks = 50;

  static std::vector<std::vector<float>> renderAll(bool dynamic, int threads) {
    voicetest::Fixture fx;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 128, 2, kFrames);
    eng.setSampleProvider(fx.provider());
    eng.setBusCount(kBuses);
    mp::VoiceEngine::ParallelTuning tuning;
    tuning.dynamic = dynamic;
    eng.setParallelTuning(tuning);
    if (threads > 1) eng.setRenderThreads(threads, 8);
    for (int i = 0; i < 80; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.ratio = 1.0 + 0.0005 * (i % 97);
      st.gain = 0.01f;
      st.busIndex = i % 2 == 0 ? 3 : 11;
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    // Planes: bus, channel, then the frames of every block in turn.
    std::vector<std::vector<float>> planes(static_cast<size_t>(kBuses) * 2,
                                           std::vector<float>(static_cast<size_t>(kBlocks) * kFrames, 0.0f));
    std::vector<std::vector<float>> block(static_cast<size_t>(kBuses) * 2,
                                          std::vector<float>(static_cast<size_t>(kFrames), 0.0f));
    std::vector<float*> chans(static_cast<size_t>(kBuses) * 2);
    std::vector<float* const*> busOut(static_cast<size_t>(kBuses));
    for (int b = 0; b < kBuses; ++b) {
      chans[static_cast<size_t>(b) * 2] = block[static_cast<size_t>(b) * 2].data();
      chans[static_cast<size_t>(b) * 2 + 1] = block[static_cast<size_t>(b) * 2 + 1].data();
      busOut[static_cast<size_t>(b)] = chans.data() + static_cast<size_t>(b) * 2;
    }
    for (int n = 0; n < kBlocks; ++n) {
      for (auto& p : block) std::fill(p.begin(), p.end(), 0.0f);
      eng.renderBuses(busOut.data(), kBuses, 2, kFrames);
      for (size_t p = 0; p < block.size(); ++p)
        std::copy(block[p].begin(), block[p].end(), planes[p].begin() + static_cast<size_t>(n) * kFrames);
    }
    return planes;
  }

  void run() override {
    for (const bool dynamic : {false, true}) {
      const char* mode = dynamic ? "dynamic chunks" : "equal shares";
      const auto alone = renderAll(dynamic, 1);
      const auto helped = renderAll(dynamic, 5);
      float loud = 0.0f;
      for (int b = 0; b < kBuses; ++b)
        for (int c = 0; c < 2; ++c) {
          const auto& a = alone[static_cast<size_t>(b) * 2 + static_cast<size_t>(c)];
          const auto& h = helped[static_cast<size_t>(b) * 2 + static_cast<size_t>(c)];
          float worst = 0.0f;
          bool silent = true;
          for (size_t i = 0; i < a.size(); ++i) {
            worst = std::max(worst, std::fabs(a[i] - h[i]));
            if (h[i] != 0.0f) silent = false;
            loud = std::max(loud, std::fabs(h[i]));
          }
          const std::string where = std::string(mode) + ", bus " + std::to_string(b) + " channel " + std::to_string(c);
          MP_CHECK(worst <= 1e-6f, where + ": helpers match the audio thread alone (worst " + std::to_string(worst) + ")");
          if (b != 3 && b != 11) MP_CHECK(silent, where + ": a bus without voices is exactly 0.0");
        }
      MP_CHECK(loud > 0.0f, std::string(mode) + ": the voiced buses sound");
    }
  }
};
static VoiceSparseBusSumTest g_voiceSparseBusSum;

// What each thing that moves a voice costs: 512 stereo 16-bit voices at the
// recorded pitch, one feature at a time, against the plain copy. The figures
// that say where the next voices are (#1596).
class VoiceCostPerfTest final : public mp::test::Test {
public:
  VoiceCostPerfTest() : Test("perf.voice.costs", Category::Perf) {}

  struct Case {
    const char* name;
    std::function<void(mp::VoiceStart&, int)> start;        // each voice's start
    std::function<void(mp::VoiceEngine&, int)> block;       // before each block
    std::function<void(voicetest::Fixture&)> fixture;       // the pipe's layer
  };

  static double realtime(const Case& c, int blockFrames) {
    constexpr double kRate = 48000.0;
    constexpr int kVoices = 512;
    const int blocks = 400 * 256 / blockFrames;
    voicetest::Fixture fx;
    fx.attack = voicetest::makeTone(440.0, 48000.0, 48000, 2);
    fx.attack.pcm16.resize(fx.attack.frames.size());
    for (size_t i = 0; i < fx.attack.frames.size(); ++i)
      fx.attack.pcm16[i] = static_cast<int16_t>(std::lround(fx.attack.frames[i] * 32767.0f));
    fx.attack.pcmScale = 1.0f / 32767.0f;
    fx.attack.frames.clear();
    if (c.fixture) c.fixture(fx);
    mp::VoiceEngine eng;
    eng.prepare(kRate, kVoices, 2);
    eng.setSampleProvider(fx.provider());
    for (int i = 0; i < kVoices; ++i) {
      mp::VoiceStart st;
      st.pipe = &fx.pipe;
      st.layer = &fx.pipe.layers[0];
      st.velocity = 64 + (i % 60);
      st.ratio = 1.0;
      st.gain = 0.02f;
      if (c.start) c.start(st, i);
      eng.startVoice(st, static_cast<uint64_t>(i + 1));
    }
    std::vector<float> l(static_cast<size_t>(blockFrames)), r(static_cast<size_t>(blockFrames));
    float* out[2] = {l.data(), r.data()};
    const auto t0 = std::chrono::steady_clock::now();
    for (int b = 0; b < blocks; ++b) {
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      if (c.block) c.block(eng, b);
      eng.render(out, 2, blockFrames);
    }
    const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    return (blocks * blockFrames / kRate) / s;
  }

  void run() override {
    static mp::VoiceEngine::TremMod trem;
    static mp::VoiceEngine::WindMod wind;
    const auto tremBlock = [](bool pitch) {
      return [pitch](mp::VoiceEngine& e, int b) {
        // A 6 Hz swing, as a straight line across each block.
        const double w = 2.0 * 3.141592653589793 * 6.0 / 48000.0;
        const double a = std::sin(w * 256.0 * b), a1 = std::sin(w * 256.0 * (b + 1));
        trem.ampStart = static_cast<float>(a);
        trem.ampStep = static_cast<float>((a1 - a) / 256.0);
        trem.pitchStart = pitch ? a : 0.0;
        trem.pitchStep = pitch ? (a1 - a) / 256.0 : 0.0;
        e.setTremMods(&trem, 1);
      };
    };
    const auto tremStart = [](mp::VoiceStart& st, int) {
      st.tremIndex = 0;
      st.tremAmpDepth = 0.2f;
      st.tremPitchDepth = 0.15;
    };
    const std::vector<Case> cases{
        {"plain copy", nullptr, nullptr, nullptr},
        {"interpolated (0.05% to 5% off pitch)", [](mp::VoiceStart& st, int i) { st.ratio = 1.0 + 0.0005 * (i % 97); },
         nullptr, nullptr},
        {"tremulant at rest", tremStart,
         [](mp::VoiceEngine& e, int) {
           trem = {};
           e.setTremMods(&trem, 1);
         },
         nullptr},
        {"tremulant, level only", tremStart, tremBlock(false), nullptr},
        {"tremulant, level and pitch", tremStart, tremBlock(true), nullptr},
        {"wind level moving", [](mp::VoiceStart& st, int) { st.windIndex = 0; },
         [](mp::VoiceEngine& e, int b) {
           wind.ampMul = 0.95f + 0.04f * static_cast<float>(std::sin(0.05 * b));
           wind.pitchRatio = 1.0;
           e.setWindMods(&wind, 1);
         },
         nullptr},
        {"wind level and pitch moving", [](mp::VoiceStart& st, int) { st.windIndex = 0; },
         [](mp::VoiceEngine& e, int b) {
           wind.ampMul = 0.95f + 0.04f * static_cast<float>(std::sin(0.05 * b));
           wind.pitchRatio = 1.0 - 0.002 * (1.0 + std::sin(0.05 * b));
           e.setWindMods(&wind, 1);
         },
         nullptr},
        {"wind tilt, per voice", [](mp::VoiceStart& st, int) { st.windIndex = 0; },
         [](mp::VoiceEngine& e, int b) {
           wind.ampMul = 0.95f + 0.04f * static_cast<float>(std::sin(0.05 * b));
           wind.pitchRatio = 1.0;
           e.setWindMods(&wind, 1);
           e.setWindBrightness(mp::VoiceEngine::kWindBrightnessOn);
           e.setChestTilt(false);
         },
         nullptr},
        {"wind tilt, per chest", [](mp::VoiceStart& st, int) { st.windIndex = 0; },
         [](mp::VoiceEngine& e, int b) {
           wind.ampMul = 0.95f + 0.04f * static_cast<float>(std::sin(0.05 * b));
           wind.pitchRatio = 1.0;
           e.setWindMods(&wind, 1);
           e.setWindBrightness(mp::VoiceEngine::kWindBrightnessOn);
           e.setChestTilt(true);
         },
         nullptr},
        {"pipe drift", [](mp::VoiceStart& st, int i) {
           st.driftCents = 3.0;
           st.driftSeed = static_cast<uint64_t>(i) * 7919u + 1;
         },
         nullptr, nullptr},
        {"one shelf (voicing)", nullptr, nullptr,
         [](voicetest::Fixture& fx) { fx.pipe.layers[0].voicingShelfDb = 3.0; }},
        {"two shelves (voicing, harmonics)", nullptr, nullptr,
         [](voicetest::Fixture& fx) {
           fx.pipe.layers[0].voicingShelfDb = 3.0;
           fx.pipe.layers[0].harmonicLevelDb = -2.0;
         }},
        {"four shelves (and pipe bass, bright)", [](mp::VoiceStart& st, int) {
           st.pipeBassDb = 2.0f;
           st.pipeBrightDb = -2.0f;
         },
         nullptr,
         [](voicetest::Fixture& fx) {
           fx.pipe.layers[0].voicingShelfDb = 3.0;
           fx.pipe.layers[0].harmonicLevelDb = -2.0;
         }},
    };
    for (const int frames : {256, 64, 1024}) {
      const double plain = realtime(cases.front(), frames);
      std::printf("        512 voices, stereo 16-bit, %d frames a block\n", frames);
      for (const auto& c : cases) {
        const double x = &c == &cases.front() ? plain : realtime(c, frames);
        std::printf("          %-40s %6.1fx realtime  %5.2fx of the copy\n", c.name, x, x / plain);
        MP_CHECK(x > 0.0, std::string(c.name) + " rendered");
      }
    }

    // Few voices on a few of many buses, many helpers: what the idle buses and
    // idle helpers cost on top of the voices (#1588).
    {
      constexpr double kRate = 48000.0;
      constexpr int kBuses = 32;
      for (const int frames : {64, 256}) {
        voicetest::Fixture fx;
        fx.attack = voicetest::makeTone(440.0, 48000.0, 48000, 2);
        mp::VoiceEngine eng;
        eng.prepare(kRate, 128, 2, frames);
        eng.setSampleProvider(fx.provider());
        eng.setBusCount(kBuses);
        eng.setRenderThreads(9, 8);
        for (int i = 0; i < 64; ++i) {
          mp::VoiceStart st;
          st.pipe = &fx.pipe;
          st.layer = &fx.pipe.layers[0];
          st.ratio = 1.0 + 0.0005 * (i % 97);
          st.gain = 0.01f;
          st.busIndex = i % 2 == 0 ? 5 : 20;
          eng.startVoice(st, static_cast<uint64_t>(i + 1));
        }
        std::vector<std::vector<float>> planes(static_cast<size_t>(kBuses) * 2,
                                               std::vector<float>(static_cast<size_t>(frames), 0.0f));
        std::vector<float*> chans(planes.size());
        std::vector<float* const*> busOut(static_cast<size_t>(kBuses));
        for (size_t p = 0; p < planes.size(); ++p) chans[p] = planes[p].data();
        for (int b = 0; b < kBuses; ++b) busOut[static_cast<size_t>(b)] = chans.data() + static_cast<size_t>(b) * 2;
        const int blocks = 400 * 256 / frames;
        const auto t0 = std::chrono::steady_clock::now();
        for (int n = 0; n < blocks; ++n) {
          for (auto& p : planes) std::fill(p.begin(), p.end(), 0.0f);
          eng.renderBuses(busOut.data(), kBuses, 2, frames);
        }
        const double s = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
        const double x = (blocks * frames / kRate) / s;
        std::printf("        64 voices on 2 of %d buses, 8 helper threads, %d frames a block: %.1fx realtime\n",
                    kBuses, frames, x);
        MP_CHECK(x > 0.0, "sparse buses rendered");
      }
    }

    // What the calling thread spends on 2000 starts and on their releases with
    // the setup run in the call and left for the render (#1583).
    {
      constexpr int kStarts = 2000;
      for (const bool lazy : {false, true}) {
        voicetest::Fixture fx;
        fx.attack = voicetest::makeTone(440.0, 48000.0, 48000, 2);
        mp::VoiceEngine eng;
        eng.prepare(48000.0, 2048, 2, 256);
        eng.setSampleProvider(fx.provider());
        eng.setLazyStarts(lazy);
        const auto since = [](std::chrono::steady_clock::time_point t) {
          return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t).count();
        };
        auto t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kStarts; ++i) {
          mp::VoiceStart st;
          st.pipe = &fx.pipe;
          st.layer = &fx.pipe.layers[0];
          st.ratio = 1.0 + 0.0005 * (i % 97);
          st.gain = 0.01f;
          eng.startVoice(st, static_cast<uint64_t>(i + 1));
        }
        const double startUs = since(t0);
        std::vector<float> l(256, 0.0f), r(256, 0.0f);
        float* out[2] = {l.data(), r.data()};
        t0 = std::chrono::steady_clock::now();
        eng.render(out, 2, 256);
        const double firstUs = since(t0);
        t0 = std::chrono::steady_clock::now();
        for (int i = 0; i < kStarts; ++i) eng.noteOff(static_cast<uint64_t>(i + 1), mp::NoteRelease{});
        const double releaseUs = since(t0);
        t0 = std::chrono::steady_clock::now();
        eng.render(out, 2, 256);
        const double lastUs = since(t0);
        std::printf("        %d voices, setup %-13s start %8.0f us, first render %8.0f us, release %8.0f us, next render %8.0f us\n",
                    kStarts, lazy ? "at the render" : "in the call", startUs, firstUs, releaseUs, lastUs);
        MP_CHECK(eng.activeVoiceCount() > 0, "the voices sound");
      }
    }
  }
};
static VoiceCostPerfTest g_voiceCostPerf;

// A voice's setup and release choice run at its first render on whichever
// thread renders it (VoiceEngine::setLazyStarts): a scripted passage of
// chords, keys let go in the block they went down, restrikes, joined pipes, a
// steal and one-shot, looped, shelved and release-less pipes sounds the same
// to the bit with the setup left for the render as with it run in the call.
class LazyStartIdentityTest final : public mp::test::Test {
public:
  LazyStartIdentityTest() : Test("functional.voice.lazy-start-identity", Category::Functional) {}

  struct Rig {
    mp::SampleBuffer looped = voicetest::makeTone(440.0, 48000.0, 4800, 2);
    mp::SampleBuffer tail = voicetest::makeTone(220.0, 48000.0, 2400, 2, false);
    mp::SampleBuffer strike = voicetest::makeTone(330.0, 48000.0, 3000, 2, false);
    std::vector<mp::Pipe> pipes;

    Rig() {
      for (int k = 0; k < 24; ++k) {
        mp::PipeLayer layer;
        layer.layerId = 1;
        mp::AttackSample a;
        a.id = 11;
        a.sample.sampleId = k % 4 == 2 ? 3 : 1;
        layer.attacks.push_back(a);
        if (k % 4 != 2) {
          mp::ReleaseSample r;
          r.id = 21;
          r.sample.sampleId = 2;
          r.releaseCrossfadeMs = k % 4 == 1 ? 0.0 : 20.0;
          layer.releases.push_back(r);
        }
        if (k % 4 == 3) layer.voicingShelfDb = 3.0;
        mp::Pipe pipe;
        pipe.pipeId = 100 + k;
        pipe.midiNote = 48 + k;
        pipe.layers.push_back(std::move(layer));
        pipes.push_back(std::move(pipe));
      }
    }
    mp::SampleProvider provider() {
      return [this](mp::Id id) -> const mp::SampleBuffer* {
        if (id == 1) return &looped;
        if (id == 2) return &tail;
        if (id == 3) return &strike;
        return nullptr;
      };
    }
  };

  // 300 blocks of 128 frames, both channels, in one vector.
  static std::vector<float> play(bool lazy, int threads) {
    constexpr int kBlocks = 300, kFrames = 128;
    Rig rig;
    mp::VoiceEngine eng;
    eng.prepare(48000.0, 96, 2, kFrames);
    eng.setSampleProvider(rig.provider());
    eng.setLazyStarts(lazy);
    if (threads > 1) eng.setRenderThreads(threads, 4);
    uint32_t seed = 12345u;
    const auto next = [&seed](uint32_t n) {
      seed = seed * 1664525u + 1013904223u;
      return (seed >> 8) % n;
    };
    std::vector<float> all;
    all.reserve(static_cast<size_t>(kBlocks) * kFrames * 2);
    std::vector<float> l(kFrames), r(kFrames);
    float* out[2] = {l.data(), r.data()};
    std::vector<uint64_t> sounding;
    uint64_t noteId = 1;
    for (int b = 0; b < kBlocks; ++b) {
      std::vector<uint64_t> thisBlock;
      // Every other block a chord; the tenth ones a burst that exceeds the pool.
      const int chord = b % 50 == 49 ? 100 : (b % 2 == 0 ? 3 + static_cast<int>(next(10)) : 0);
      for (int i = 0; i < chord; ++i) {
        mp::VoiceStart st;
        st.pipe = &rig.pipes[next(24)];
        st.layer = &st.pipe->layers[0];
        st.velocity = 40 + static_cast<int>(next(80));
        st.ratio = 0.9 + 0.002 * static_cast<double>(next(100));
        st.gain = 0.01f + 0.0005f * static_cast<float>(next(20));
        st.busIndex = 0;
        st.oneShot = next(7) == 0;
        st.joinSpeaking = next(3) == 0;
        st.loopCrossfadeMs = next(2) == 0 ? 0.0 : 4.0;
        st.startOffset = next(5) == 0 ? static_cast<int>(next(100)) : 0;
        if (next(4) == 0) {
          st.driftCents = 3.0;
          st.driftSeed = next(1000) + 1;
        }
        const uint64_t id = noteId++;
        if (eng.startVoice(st, id) >= 0) thisBlock.push_back(id);
        // A restrike: the same pipe again at once, as its own voice.
        if (next(9) == 0) {
          st.joinSpeaking = false;
          eng.startVoice(st, noteId++);
        }
      }
      // Some of this block's keys let go in the block they went down.
      for (const uint64_t id : thisBlock) {
        if (next(5) != 0) {
          sounding.push_back(id);
          continue;
        }
        mp::NoteRelease rel;
        rel.velocity = 40 + static_cast<int>(next(80));
        eng.noteOff(id, rel);
      }
      // And some earlier ones, a few blocks on.
      for (size_t i = 0; i < sounding.size();) {
        if (next(12) != 0) {
          ++i;
          continue;
        }
        mp::NoteRelease rel;
        rel.velocity = 40 + static_cast<int>(next(80));
        eng.noteOff(sounding[i], rel);
        sounding[i] = sounding.back();
        sounding.pop_back();
      }
      std::fill(l.begin(), l.end(), 0.0f);
      std::fill(r.begin(), r.end(), 0.0f);
      eng.render(out, 2, kFrames);
      all.insert(all.end(), l.begin(), l.end());
      all.insert(all.end(), r.begin(), r.end());
    }
    return all;
  }

  void run() override {
    for (const int threads : {1, 4}) {
      const std::vector<float> eager = play(false, threads);
      const std::vector<float> lazy = play(true, threads);
      const std::string name = std::to_string(threads) + (threads == 1 ? " thread: " : " threads: ");
      MP_CHECK(eager.size() == lazy.size() && !eager.empty(), name + "the passage rendered both ways");
      double peak = 0.0;
      for (const float x : eager) peak = std::max(peak, static_cast<double>(std::fabs(x)));
      MP_CHECK(peak > 0.01, name + "the passage sounds");
      MP_CHECK(eager.size() == lazy.size() &&
                   std::memcmp(eager.data(), lazy.data(), eager.size() * sizeof(float)) == 0,
               name + "setup left for the render matches setup in the call, bit for bit");
    }
  }
};
static LazyStartIdentityTest g_lazyStartIdentity;

class TemperamentThroughputTest final : public mp::test::Test {
public:
  TemperamentThroughputTest()
    : Test("perf.temperament.throughput", Category::Perf) {}
  void run() override {
    mp::Temperament t{"Equal", std::vector<double>(12, 0.0)};
    const int n = 1000000;
    volatile double sink = 0.0;
    mp::test::Timing tm = mp::test::measure([&] {
      double acc = 0.0;
      for (int i = 0; i < n; ++i)
        acc += mp::temperedPlaybackRatio(36 + (i % 61), 8, 440.0, 0.0, t, 0);
      sink = acc;
    });
    const double mops = static_cast<double>(n) / tm.wallSeconds / 1e6;
#ifdef NDEBUG
    const double floorMops = 5.0;
#else
    const double floorMops = 0.5;
#endif
    std::printf("        %d calls in %.3fs wall / %.3fs cpu -> %.2f M ops/s (floor %.2f)\n",
                n, tm.wallSeconds, tm.cpuSeconds, mops, floorMops);
    MP_CHECK(mops > floorMops,
             "temperament solver slower than floor (was " +
                 std::to_string(mops) + ")");
  }
};
static TemperamentThroughputTest g_tempThroughput;

class RoutingAllocationTest final : public mp::test::Test {
public:
  RoutingAllocationTest()
    : Test("functional.routing.allocation", Category::Functional) {}
  void run() override {
    mp::BusGroup g4{5, {mp::BusId{5}, mp::BusId{6}, mp::BusId{7}, mp::BusId{8}}}; // default group 0005
    // Deterministic: same pipe always lands on the same bus.
    MP_CHECK(mp::allocateBus(g4, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0) ==
                 mp::allocateBus(g4, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0),
             "allocation must be deterministic per (key, rank)");
    // Chromatic stepping spreads adjacent semitones across buses.
    const mp::BusId bC = mp::allocateBus(g4, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0);
    const mp::BusId bCs = mp::allocateBus(g4, 61, 201, mp::AllocationAlgorithm::StaticChromatic, 0);
    MP_CHECK(bC != bCs, "adjacent semitones must spread across buses");
    // Offset shifts the whole mapping (HW allocation-offset knob).
    MP_CHECK(mp::allocateBus(g4, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 1) != bC,
             "note offset must shift the mapping");
    // Rank salt spreads ranks: for some key in the octave, two ranks differ.
    bool saltMatters = false;
    for (int k = 36; k < 48; ++k)
      if (mp::allocateBus(g4, k, 201, mp::AllocationAlgorithm::StaticChromatic, 0) !=
          mp::allocateBus(g4, k, 202, mp::AllocationAlgorithm::StaticChromatic, 0))
        saltMatters = true;
    MP_CHECK(saltMatters, "rank salt must spread ranks across buses somewhere");
    // Octave-cycled differs musically from chromatic for wide intervals.
    const mp::BusId oct = mp::allocateBus(g4, 72, 201, mp::AllocationAlgorithm::StaticOctaveCycled, 0);
    MP_CHECK(oct.value >= 5 && oct.value <= 8, "octave-cycled result stays in group");
    // Empty group = silence, never a crash (validator flags it).
    const mp::BusGroup empty{9, {}};
    MP_CHECK(mp::allocateBus(empty, 60, 201, mp::AllocationAlgorithm::StaticChromatic, 0).value == 0,
             "empty group must yield bus 0 (silent)");
    // Single-member group always hits it.
    const mp::BusGroup one{1, {mp::BusId{3}}};
    MP_CHECK(mp::allocateBus(one, 99, 7, mp::AllocationAlgorithm::StaticOctaveCycled, 5).value == 3,
             "single-member group is a fixed route");
    // Simple-routing defaults: perspectives 1-4 straight to buses 1-4.
    const mp::RankRouting simple = mp::simpleRoutingForRank(201);
    MP_CHECK(std::get<mp::BusId>(simple.perspectives[0].dest).value == 1 &&
                 std::get<mp::BusId>(simple.perspectives[3].dest).value == 4,
             "simple routing maps perspectives to buses 1-4");
  }
};
static RoutingAllocationTest g_routing;

class FixtureStopsTest final : public mp::test::Test {
public:
  FixtureStopsTest()
    : Test("functional.fixtures.stops", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
             "minimal fixture must load");
    MP_CHECK(d.errors.empty(), "minimal fixture must load error-free");
    // Keyboards + divisions + link.
    MP_CHECK(m.keyboards.size() == 1, "one keyboard registered");
    MP_CHECK(m.divisions.size() == 1, "one division registered");
    const auto divIt = m.divisions.find(801);
    MP_CHECK(divIt != m.divisions.end(), "division 801 present");
    MP_CHECK(divIt->second.name == "Great", "division name parsed");
    MP_CHECK(divIt->second.keyboardIds.size() == 1 &&
                 divIt->second.keyboardIds.front() == 701,
             "keyboard 701 linked to division 801 via hint");
    // KeyAction flow.
    MP_CHECK(m.keyActions.size() == 1, "one key action registered");
    MP_CHECK(m.keyActions.front().destDivision == 801,
             "key action targets division 801");
    // Stop + mapping + switch.
    const auto stopIt = m.stops.find(901);
    MP_CHECK(stopIt != m.stops.end(), "stop 901 present");
    MP_CHECK(stopIt->second.divisionId == 801, "stop assigned to division 801");
    MP_CHECK(stopIt->second.controllingSwitchId == 1101,
             "stop controlling switch parsed");
    MP_CHECK(stopIt->second.defaultAsgnCode == 2100, "stop asgn code parsed");
    MP_CHECK(stopIt->second.ranks.size() == 1, "one stop-rank row linked");
    MP_CHECK(stopIt->second.ranks.front().rankId == 201,
             "stop-rank row points at rank 201");
    MP_CHECK(m.switches.size() == 1, "one switch registered");
    MP_CHECK(m.switches.find(1101) != m.switches.end(), "switch 1101 present");
    MP_CHECK(d.stopsWithoutRanks.empty(), "no stop lacks ranks");
  }
};
static FixtureStopsTest g_stops;

class ResolverTest final : public mp::test::Test {
public:
  ResolverTest() : Test("functional.resolve.key-on", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
             "minimal fixture must load");
    // Key 36 on Great with stop 901 drawn -> pipe 301.
    const std::unordered_set<mp::Id> drawn{901};
    const auto hit = mp::resolvePipes(m, 801, 36, drawn);
    MP_CHECK(hit.size() == 1, "drawn stop sounds exactly one pipe");
    MP_CHECK(hit.front().stopId == 901, "resolved stop 901");
    MP_CHECK(hit.front().rankId == 201, "resolved rank 201");
    MP_CHECK(hit.front().pipeId == 301, "resolved pipe 301");
    // Outside the 1-note mapping window -> silent.
    MP_CHECK(mp::resolvePipes(m, 801, 37, drawn).empty(),
             "unmapped key is silent");
    // Stop not drawn -> silent.
    MP_CHECK(mp::resolvePipes(m, 801, 36, {}).empty(),
             "undrawn stop is silent");
    // Wrong division -> silent.
    MP_CHECK(mp::resolvePipes(m, 999, 36, drawn).empty(),
             "other division is silent");
  }
};
static ResolverTest g_resolver;

class FixtureDisplayTest final : public mp::test::Test {
public:
  FixtureDisplayTest()
    : Test("functional.fixtures.display", Category::Functional) {}
  void run() override {
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loadFixture("minimal.Organ_Hauptwerk_xml", m, d),
             "minimal fixture must load");
    MP_CHECK(d.errors.empty(), "minimal fixture must load error-free");
    MP_CHECK(m.displayPages.size() == 1, "one display page registered");
    const auto pageIt = m.displayPages.find(1);
    MP_CHECK(pageIt != m.displayPages.end(), "page 1 present");
    MP_CHECK(pageIt->second.name == "Console", "page name parsed");
    MP_CHECK(pageIt->second.instances.size() == 1, "one instance on page");
    const mp::ImageSetInstance& inst = pageIt->second.instances.front();
    MP_CHECK(inst.imageSetId == 10, "instance links image set 10");
    MP_CHECK(inst.leftPx == 100 && inst.topPx == 200, "instance geometry parsed");
    MP_CHECK(inst.layer == 5, "instance layer parsed");
    MP_CHECK(pageIt->second.texts.size() == 1, "one text on page");
    MP_CHECK(pageIt->second.texts.front().text == "Masterpiece Test",
             "text content parsed");
    MP_CHECK(m.imageSets.size() == 1, "one image set registered");
    const auto setIt = m.imageSets.find(10);
    MP_CHECK(setIt != m.imageSets.end(), "image set 10 present");
    MP_CHECK(setIt->second.elements.size() == 2, "two frames in set");
    MP_CHECK(setIt->second.elements.front().bitmapFile == "knobs/knob_off.bmp",
             "element bitmap filename parsed");
    MP_CHECK(d.emptyDisplayPages.empty(), "console page is not empty");
    MP_CHECK(d.unreferencedImageSets.empty(), "set 10 is referenced");
    // With an organ root that has no images, all three bitmaps go missing.
    mp::OrganModel m2;
    mp::OdfDiagnostics d2;
    mp::OdfLoader l;
    mp::OdfLoader::Options o;
    o.organRootDir = "nonexistent-organ-root-xyz";
    MP_CHECK(l.loadFromXmlString(readFixture("minimal.Organ_Hauptwerk_xml"),
                                 "minimal.Organ_Hauptwerk_xml", o, m2, d2),
             "missing images warn, never fail (headless still plays)");
    MP_CHECK(d2.missingImageFiles.size() == 3, "mask + 2 frames reported missing");
  }
};
static FixtureDisplayTest g_display;

// Issue #12: a set reorganised with symbolic links -- OrganInstallationPackages
// itself, a single package folder inside it, or OrganDefinitions relocated
// onto another drive and linked back in -- has to resolve exactly like the
// same set laid out directly. std::filesystem already follows a symlink
// transparently in exists()/is_directory(), so what actually needed fixing
// was the M1.2 missing-sample check building the wrong path (it never looked
// under the sample's own installation package) and deriveOrganRoot needing to
// fall back to the ODF's resolved path when the one it was given does not
// have OrganInstallationPackages beside it.
//
// Windows refuses create_directory_symlink outright without Developer Mode
// enabled; each layout below is skipped (not failed) when that happens, so
// this test is a no-op verification stub on an unprivileged Windows machine
// and a real one everywhere CI runs it (Linux, macOS).
class SymlinkedOrganTest final : public mp::test::Test {
public:
  SymlinkedOrganTest()
    : Test("functional.loader.symlinked-organ", Category::Functional) {}

  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base =
        fs::temp_directory_path(ec) / "mp_symlink_test_9f3a1c2e";
    if (ec) return; // no temp directory available; nothing to test against
    fs::remove_all(base, ec);
    fs::create_directories(base, ec);
    if (ec) return; // read-only or otherwise unusable; skip cleanly

    struct Cleanup {
      fs::path p;
      ~Cleanup() { std::error_code e; std::filesystem::remove_all(p, e); }
    } cleanup{base};

    const std::string xml = readFixture("minimal.Organ_Hauptwerk_xml");
    MP_CHECK(!xml.empty(), "fixture must read");

    layoutPackagesFolderSymlinked(base, xml);
    layoutSinglePackageSymlinked(base, xml);
    layoutDefinitionsFolderSymlinked(base, xml);
    layoutDefinitionsLinkedOutOfTree(base, xml);
  }

private:
  static void writeFile(const std::filesystem::path& p, const std::string& content) {
    std::error_code ec;
    std::filesystem::create_directories(p.parent_path(), ec);
    std::ofstream f(p, std::ios::binary);
    f << content;
  }

  static bool trySymlinkDir(const std::filesystem::path& target,
                            const std::filesystem::path& link) {
    std::error_code ec;
    std::filesystem::create_directory_symlink(target, link, ec);
    // Said out loud when it happens. The layouts return early on a refusal,
    // and the test then reports PASS having checked nothing -- on a Windows
    // box without Developer Mode that is every layout. A skip that looks like
    // a pass is how a fix goes unexercised without anyone noticing.
    if (ec)
      std::cout << "        SKIPPED symlink layout (" << link.filename().string()
                << "): the OS refused to create a symlink -- " << ec.message()
                << "\n";
    return !ec;
  }

  // Layout A: OrganInstallationPackages itself is a symlink to a folder that
  // lives elsewhere (the common case: the audio is the bulk of a set, so it
  // is the folder actually worth relocating to another drive).
  void layoutPackagesFolderSymlinked(const std::filesystem::path& base,
                                     const std::string& xml) {
    namespace fs = std::filesystem;
    const fs::path root = base / "layoutA";
    const fs::path realPackages = base / "layoutA-real-packages";
    writeFile(root / "OrganDefinitions" / "test.Organ_Hauptwerk_xml", xml);
    writeFile(realPackages / "000001" / "001-C.wav", "x");
    writeFile(realPackages / "000001" / "001-C_Trem.wav", "x");
    if (!trySymlinkDir(realPackages, root / "OrganInstallationPackages")) return;

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    o.organRootDir = root.string();
    MP_CHECK(l.loadFromXmlString(xml, "test.Organ_Hauptwerk_xml", o, m, d),
             "layout A: set must load");
    MP_CHECK(d.missingSampleFiles.empty(),
             "layout A: samples reached through a symlinked "
             "OrganInstallationPackages must be found");
  }

  // Layout B: an individual package folder under OrganInstallationPackages is
  // the symlink; the rest of the tree is ordinary.
  void layoutSinglePackageSymlinked(const std::filesystem::path& base,
                                    const std::string& xml) {
    namespace fs = std::filesystem;
    const fs::path root = base / "layoutB";
    const fs::path realPackage = base / "layoutB-real-package";
    writeFile(root / "OrganDefinitions" / "test.Organ_Hauptwerk_xml", xml);
    writeFile(realPackage / "001-C.wav", "x");
    writeFile(realPackage / "001-C_Trem.wav", "x");
    std::error_code ec;
    fs::create_directories(root / "OrganInstallationPackages", ec);
    if (!trySymlinkDir(realPackage, root / "OrganInstallationPackages" / "000001"))
      return;

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    o.organRootDir = root.string();
    MP_CHECK(l.loadFromXmlString(xml, "test.Organ_Hauptwerk_xml", o, m, d),
             "layout B: set must load");
    MP_CHECK(d.missingSampleFiles.empty(),
             "layout B: samples reached through a symlinked package folder "
             "must be found");
  }

  // Layout C: the whole organ was found through a symlink whose own name (as
  // given to the loader) is not "OrganDefinitions" -- the closest a synthetic
  // test can get to what a macOS file dialog can hand back after resolving a
  // symlink partway through a path, where the component name the code goes
  // looking for is simply not there anymore. deriveOrganRoot has to notice
  // that the root implied by the given path has no OrganInstallationPackages
  // and fall back to the path's own resolved (canonical) form, which does.
  // Layout D, reported against 0.5.0: OrganDefinitions is a link whose TARGET
  // lives in a tree of its own, and the packages sit beside the link rather
  // than beside the target. Opened through the link the path leads to the
  // packages; opened through the resolved path -- which is what a file
  // chooser can hand back -- nothing in the path leads anywhere near them.
  // No search of the path can find them, so this is what the organ root
  // setting is for.
  void layoutDefinitionsLinkedOutOfTree(const std::filesystem::path& base,
                                        const std::string& xml) {
    namespace fs = std::filesystem;
    const fs::path setRoot = base / "layoutD-set";
    const fs::path defsElsewhere = base / "layoutD-defs";
    writeFile(defsElsewhere / "test.Organ_Hauptwerk_xml", xml);
    writeFile(setRoot / "OrganInstallationPackages" / "000001" / "001-C.wav", "x");
    writeFile(setRoot / "OrganInstallationPackages" / "000001" / "001-C_Trem.wav", "x");
    if (!trySymlinkDir(defsElsewhere, setRoot / "OrganDefinitions")) return;

    // Through the link, the plain parent walk already lands on the set.
    const fs::path throughLink =
        setRoot / "OrganDefinitions" / "test.Organ_Hauptwerk_xml";
    std::error_code ec;
    MP_CHECK(fs::equivalent(mp::deriveOrganRoot(throughLink.string()), setRoot, ec) && !ec,
             "layout D: the path as given leads to the packages");

    // Through the resolved path it cannot, and must not invent one.
    const fs::path resolved = defsElsewhere / "test.Organ_Hauptwerk_xml";
    const std::string restored =
        mp::restoreLogicalOdfPath(resolved.string(), {setRoot.string()});

    MP_CHECK(fs::path(restored).lexically_normal() ==
                 throughLink.lexically_normal(),
             "layout D: a resolved ODF path must be restored through the "
             "known OrganDefinitions symlink");
    const std::string derived = mp::deriveOrganRoot(resolved.string());
    MP_CHECK(!fs::is_directory(fs::path(derived) / "OrganInstallationPackages", ec),
             "layout D: a resolved path genuinely has no packages to find");

    // Naming the root is what loads it.
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    o.organRootDir = setRoot.string();
    MP_CHECK(l.loadFromXmlString(xml, "test.Organ_Hauptwerk_xml", o, m, d),
             "layout D: set must load with the root named");
    MP_CHECK(d.missingSampleFiles.empty(),
             "layout D: samples must be found under the named root");
  }

  void layoutDefinitionsFolderSymlinked(const std::filesystem::path& base,
                                        const std::string& xml) {
    namespace fs = std::filesystem;
    const fs::path realRoot = base / "layoutC-real";
    writeFile(realRoot / "OrganDefinitions" / "test.Organ_Hauptwerk_xml", xml);
    writeFile(realRoot / "OrganInstallationPackages" / "000001" / "001-C.wav", "x");
    writeFile(realRoot / "OrganInstallationPackages" / "000001" / "001-C_Trem.wav", "x");

    const fs::path localRoot = base / "layoutC-local";
    std::error_code ec;
    fs::create_directories(localRoot, ec);
    // Linked under a name that is deliberately NOT "OrganDefinitions", so the
    // logical parent walk cannot recognise it and has to fall back.
    if (!trySymlinkDir(realRoot / "OrganDefinitions", localRoot / "LinkedDefs"))
      return;

    const fs::path odfPath = localRoot / "LinkedDefs" / "test.Organ_Hauptwerk_xml";
    const std::string derivedRoot = mp::deriveOrganRoot(odfPath.string());
    const bool sameAsReal = fs::equivalent(derivedRoot, realRoot, ec) && !ec;
    MP_CHECK(sameAsReal,
             "layout C: deriveOrganRoot must resolve through the symlink to "
             "find OrganInstallationPackages when the given path's own "
             "parent does not have one");

    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    o.organRootDir = derivedRoot;
    MP_CHECK(l.loadFromXmlString(xml, "test.Organ_Hauptwerk_xml", o, m, d),
             "layout C: set must load");
    MP_CHECK(d.missingSampleFiles.empty(),
             "layout C: samples must be found once the root is derived "
             "through the symlink");
  }
};
static SymlinkedOrganTest g_symlinkedOrgan;

#ifdef MP_TEST_HAS_AUDIO
// A streamed release tail opened its file the first time it played and kept it
// for the life of the organ. macOS allows a program 256 open files by default:
// a few minutes of playing a large set used them all, and after that every
// file the program opened failed -- further release tails went silent and the
// console's bitmaps vanished from the page (#53). The open tails are now a
// bounded pool: past the limit the one read longest ago is closed, and it
// opens again the next time it plays.
class OpenTailPoolTest final : public mp::test::Test {
public:
  OpenTailPoolTest() : Test("functional.samples.open-tail-pool", Category::Functional) {}
  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory)
                          .getChildFile("mp_open_tail_pool_test");
    root.deleteRecursively();
    root.createDirectory();

    constexpr int kPipes = 12;
    mp::OrganModel model;
    mp::Rank rank;
    rank.rankId = 1;
    for (int i = 0; i < kPipes; ++i) {
      const mp::Id attackId = 100 + i, releaseId = 200 + i;
      SampleLibraryTest::writeWav(root.getChildFile("a" + juce::String(i) + ".wav"), 2000, 1, 48000.0, 400, 1600);
      SampleLibraryTest::writeWav(root.getChildFile("r" + juce::String(i) + ".wav"), 20000, 1, 48000.0);
      mp::SampleRef a, r;
      a.sampleId = attackId;
      a.fileName = ("a" + juce::String(i) + ".wav").toStdString();
      r.sampleId = releaseId;
      r.fileName = ("r" + juce::String(i) + ".wav").toStdString();
      model.samples[attackId] = a;
      model.samples[releaseId] = r;
      mp::Pipe pipe;
      pipe.pipeId = 1000 + i;
      pipe.midiNote = 36 + i;
      mp::PipeLayer layer;
      mp::AttackSample as;
      as.sample = a;
      mp::ReleaseSample rs;
      rs.sample = r;
      layer.attacks.push_back(as);
      layer.releases.push_back(rs);
      pipe.layers.push_back(layer);
      rank.pipes.push_back(pipe);
    }
    model.ranks[1] = rank;

    mp::SampleLibrary::setOpenTailLimitForTesting(4);
    {
      mp::SampleLibrary lib;
      lib.setStreamReleases(true);
      lib.setStreamHeadFrames(4096);
      lib.loadAll(model, root.getFullPathName().toStdString());
      auto provider = lib.provider();
      MP_CHECK(mp::SampleLibrary::openTailFiles() == 0, "loading opens no tail");

      std::vector<float> dest(256);
      auto readTail = [&](int i) -> int64_t {
        const mp::SampleBuffer* b = provider(200 + i);
        if (b == nullptr || !b->streams()) return -1;
        return b->tail->read(b->numFrames, 256, dest.data(), 1);
      };
      for (int i = 0; i < kPipes; ++i)
        MP_CHECK(readTail(i) == 256, "every release tail streams");
      MP_CHECK(mp::SampleLibrary::openTailFiles() <= 4,
               "no more tails hold a file open than the pool allows");
      MP_CHECK(readTail(0) == 256, "a tail closed to make room opens again when played");
      MP_CHECK(mp::SampleLibrary::openTailFiles() <= 4, "and the pool stays within its limit");
    }
    MP_CHECK(mp::SampleLibrary::openTailFiles() == 0, "an organ that is gone holds no file open");
    mp::SampleLibrary::raiseOpenFileLimit();  // back to what the program uses
    root.deleteRecursively();
  }
};
static OpenTailPoolTest g_openTailPool;

// At the memory limit the samples read so far are kept and played -- the
// organ says it is incomplete -- rather than thrown away with the rest. And a
// load that stopped short never writes the sample cache: the cache is keyed
// to the whole organ, and the next load would take the part for the whole.
class PartialLoadTest final : public mp::test::Test {
public:
  PartialLoadTest() : Test("functional.samples.partial-at-limit", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_partial_load");
    root.deleteRecursively();
    root.createDirectory();
    const auto cacheDir = root.getChildFile("cache");
    cacheDir.createDirectory();
    mp::OrganModel model;
    for (int i = 1; i <= 8; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      SampleLibraryTest::writeWav(root.getChildFile(name), 48000, 1, 48000.0);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    auto cacheFiles = [&cacheDir] { return cacheDir.getNumberOfChildFiles(juce::File::findFiles, "*.mpcache"); };

    {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("partial", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(300 * 1024);  // two or so of the eight
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, &progress);
      MP_CHECK(progress.overBudget.load() && report.wanted == 8 && report.loaded > 0 && report.loaded < 8,
               "the load stops at the limit with part of the organ read (" +
                   std::to_string(report.loaded) + " of " + std::to_string(report.wanted) + ")");
      int present = 0;
      auto provider = lib.provider();
      for (int i = 1; i <= 8; ++i)
        if (provider(i) != nullptr) ++present;
      MP_CHECK(present == report.loaded, "what was read is there to play");
      MP_CHECK(cacheFiles() == 0, "and no cache is written for a load that stopped short");
    }
    {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("partial", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, &progress);
      // Written once the organ is live, in the background.
      lib.finishCacheWrite(false);
      MP_CHECK(report.loaded == 8 && cacheFiles() == 1, "a whole load still writes it");
      MP_CHECK(lib.cacheWriteFraction() == 1.0,
               "and its progress reaches the end, for the status line's percentage");
    }
    {
      // Written while the organ plays, the cache waits for silence: nothing
      // is written while a note sounds, and all of it once none does.
      for (const auto& f : cacheDir.findChildFiles(juce::File::findFiles, false)) f.deleteFile();
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("partial", "stamp");
      lib.setCacheWhilePlaying(true);
      std::atomic<bool> sounding{true};
      lib.setCacheBusy([&sounding] { return sounding.load(); });
      mp::LoadProgress progress;
      progress.resetBudget(0);
      lib.loadAll(model, root.getFullPathName().toStdString(), 0, mp::LoopSelection::Longest,
                  &progress);
      std::this_thread::sleep_for(std::chrono::milliseconds(400));
      MP_CHECK(lib.cacheWriting() && lib.cacheBytesDone() == 0,
               "while a note sounds the cache write waits");
      sounding.store(false);
      lib.finishCacheWrite(false);
      MP_CHECK(cacheFiles() == 1 && lib.cacheWriteFraction() == 1.0,
               "and in silence it is written whole");
    }
    {
      // One flipped bit in a sample's audio, as a failing disk leaves it: the
      // cache is refused and the organ read from its samples, every one.
      const auto cache = cacheDir.findChildFiles(juce::File::findFiles, false, "*.mpcache").getFirst();
      juce::MemoryBlock bytes;
      cache.loadFileAsData(bytes);
      auto* raw = static_cast<unsigned char*>(bytes.getData());
      raw[bytes.getSize() / 2] ^= 0x10;
      cache.replaceWithData(bytes.getData(), bytes.getSize());
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("partial", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, &progress);
      lib.finishCacheWrite(false);
      MP_CHECK(lib.cacheBytesRead() == 0 && report.loaded == 8,
               "a damaged cache is not used, and every sample is read from its file");
    }
    root.deleteRecursively();
  }
};
static PartialLoadTest g_partialLoad;

// A publisher's licence is not encryption (ADR-003). Sonus Paradisi's sets --
// Bückeburg, Valvasone, St. Maximin -- ship plain WAV files and mark every
// sample as needing the publisher's licence; they were refused as
// "encrypted", and played nothing. Now a plain file with that mark loads once
// the player confirms the licence, and an encrypted file never loads.
class PublisherLicenceTest final : public mp::test::Test {
public:
  PublisherLicenceTest() : Test("functional.samples.publisher-licence", Category::Functional) {}
  void run() override {
    // The definition: a plain file asking for a licence, an encrypted one.
    auto xml = juce::File(juce::String(MP_TEST_FIXTURES_DIR) + "/edge.encrypted.Organ_Hauptwerk_xml")
                   .loadFileAsString()
                   .replace("036-C.hbw", "036-C.wav");
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_publisher_licence");
    root.deleteRecursively();
    root.createDirectory();
    const auto odf = root.getChildFile("licensed.Organ_Hauptwerk_xml");
    odf.replaceWithText(xml);
    mp::OdfLoader loader;
    mp::OdfLoader::Options opts;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    MP_CHECK(loader.load(odf.getFullPathName().toStdString(), opts, m, d), "the definition loads");
    const mp::SampleRef* wav = nullptr;
    const mp::SampleRef* hbx = nullptr;
    for (const auto& [id, ref] : m.samples) {
      if (ref.fileName == "036-C.wav") wav = &ref;
      if (ref.fileName == "037-C#.hbx") hbx = &ref;
    }
    MP_CHECK(wav != nullptr && hbx != nullptr, "both samples are read");
    MP_CHECK(wav->licenceRequired && !wav->encrypted, "a plain file with the mark needs a licence, and is not encrypted");
    MP_CHECK(hbx->encrypted && !hbx->licenceRequired, "an encrypted file is encrypted, whatever it is marked");
    MP_CHECK(m.hasLicensedSamples, "the organ says it has licensed samples");

    // The library: a licensed sample waits for the confirmation.
    SampleLibraryTest::writeWav(root.getChildFile("a.wav"), 4800, 1, 48000.0);
    SampleLibraryTest::writeWav(root.getChildFile("b.wav"), 4800, 1, 48000.0);
    mp::OrganModel lm;
    mp::SampleRef open, licensed;
    open.sampleId = 1;
    open.fileName = "a.wav";
    licensed.sampleId = 2;
    licensed.fileName = "b.wav";
    licensed.licenceRequired = true;
    lm.samples[1] = open;
    lm.samples[2] = licensed;
    {
      mp::SampleLibrary lib;
      const auto report = lib.loadAll(lm, root.getFullPathName().toStdString());
      MP_CHECK(report.loaded == 1 && report.licensed == 1 && lib.provider()(2) == nullptr,
               "without the confirmation the licensed sample is left out, and counted");
    }
    {
      mp::SampleLibrary lib;
      lib.setLicenceConfirmed(true);
      const auto report = lib.loadAll(lm, root.getFullPathName().toStdString());
      MP_CHECK(report.loaded == 2 && report.licensed == 0 && lib.provider()(2) != nullptr,
               "with it, it loads");
    }
    {
      // Asked during the load, before any sample is read, so the organ loads
      // once (#164); a no is not asked again by the caller, a yes is kept.
      mp::MasterpieceProcessor proc;
      const juce::File settings = proc.settingsFileFor(odf);
      settings.deleteFile();
      int asked = 0;
      proc.licenceAsker = [&asked](const std::string&, const std::string&) { ++asked; return false; };
      auto r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && r.licenceAsked && asked == 1 && !proc.licenceConfirmed(),
               "the load asks once, and a no leaves the licence unconfirmed");
      proc.licenceAsker = [&asked](const std::string&, const std::string&) { ++asked; return true; };
      r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && asked == 2 && proc.licenceConfirmed(), "a yes confirms it, in the same load");
      proc.saveSettingsIfDirty();
      r = proc.loadOrgan(odf, 0, false);
      MP_CHECK(r.ok && asked == 2 && !r.licenceAsked && proc.licenceConfirmed(),
               "and the next load, a reload included, does not ask again");
      settings.deleteFile();
    }
    root.deleteRecursively();
  }
};
static PublisherLicenceTest g_publisherLicence;

// The releases a player chooses to load (#310): the longest, the shortest
// or none of each pipe's, and each kept up to a length, faded at its end.
class ReleaseChoiceTest final : public mp::test::Test {
public:
  ReleaseChoiceTest() : Test("functional.samples.release-choice", Category::Functional) {}
  static mp::OrganModel threeReleases() {
    mp::OrganModel m;
    mp::PipeLayer layer;
    const std::pair<mp::Id, int64_t> rel[] = {{1, 600}, {2, 300}, {3, INT32_MAX}};
    for (const auto& [id, hold] : rel) {
      mp::ReleaseSample r;
      r.sample.sampleId = id;
      r.holdTimeMsHigh = hold;
      layer.releases.push_back(r);
    }
    mp::Pipe pipe;
    pipe.layers.push_back(layer);
    mp::Rank rank;
    rank.pipes.push_back(pipe);
    m.ranks[1] = rank;
    return m;
  }
  static const std::vector<mp::ReleaseSample>& releasesOf(const mp::OrganModel& m) {
    return m.ranks.at(1).pipes[0].layers[0].releases;
  }
  void run() override {
    using C = mp::SampleLibrary::ReleaseChoice;
    {
      auto m = threeReleases();
      mp::SampleLibrary::pruneReleases(m, C::All);
      MP_CHECK(releasesOf(m).size() == 3, "all releases are kept by default");
    }
    {
      auto m = threeReleases();
      mp::SampleLibrary::pruneReleases(m, C::Longest);
      MP_CHECK(releasesOf(m).size() == 1 && releasesOf(m)[0].sample.sampleId == 3,
               "the longest only keeps the release for a held note");
    }
    {
      auto m = threeReleases();
      mp::SampleLibrary::pruneReleases(m, C::Shortest);
      MP_CHECK(releasesOf(m).size() == 1 && releasesOf(m)[0].sample.sampleId == 2,
               "the shortest only keeps the release for a short note");
      mp::NoteRelease held;
      held.holdTimeMs = 5000;
      MP_CHECK(mp::selectRelease(m.ranks.at(1).pipes[0].layers[0], held) == 0,
               "and it answers a key held for any time");
    }
    {
      auto m = threeReleases();
      mp::SampleLibrary::pruneReleases(m, C::None);
      MP_CHECK(releasesOf(m).empty(), "none keeps no release");
    }

    // A two-second release file, kept up to half a second.
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_release_length");
    root.deleteRecursively();
    root.createDirectory();
    SampleLibraryTest::writeWav(root.getChildFile("rel.wav"), 96000, 1, 48000.0);
    mp::OrganModel model;
    mp::SampleRef ref;
    ref.sampleId = 7;
    ref.fileName = "rel.wav";
    model.samples[7] = ref;
    {
      mp::PipeLayer layer;
      mp::ReleaseSample r;
      r.sample.sampleId = 7;
      layer.releases.push_back(r);
      mp::Pipe pipe;
      pipe.layers.push_back(layer);
      mp::Rank rank;
      rank.pipes.push_back(pipe);
      model.ranks[1] = rank;
    }
    for (const int ms : {0, 500, 150}) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      lib.setStreamReleases(true);
      lib.setReleaseMaxMs(ms);
      lib.loadAll(model, root.getFullPathName().toStdString(), 0);
      const mp::SampleBuffer* b = lib.provider()(7);
      MP_CHECK(b != nullptr, "the release is loaded");
      if (b == nullptr) continue;
      if (ms == 0) {
        MP_CHECK(b->totalFrames() == 96000, "whole, it is the whole file");
        continue;
      }
      MP_CHECK(b->numFrames == ms * 48 && !b->streams(),
               "kept to " + std::to_string(ms) + " ms, it is read that far and held in memory (" +
                   std::to_string(b->numFrames) + " frames)");
      float early = 0.0f, last = std::abs(b->sample(b->numFrames - 1, 0));
      for (int64_t f = 0; f < b->numFrames / 2; ++f) early = std::max(early, std::abs(b->sample(f, 0)));
      MP_CHECK(early > 0.4f && last < 1.0e-3f, "it starts as recorded and fades to silence at its end");
      // The fade runs the whole length, a straight line in gain (#1149): the
      // 0.5 tone is near 0.25 halfway, and near 0.375 a quarter in.
      auto peakAround = [&](double at) {
        const int64_t mid = static_cast<int64_t>(at * static_cast<double>(b->numFrames));
        float p = 0.0f;
        for (int64_t f = mid - 120; f < mid + 120; ++f) p = std::max(p, std::abs(b->sample(f, 0)));
        return p;
      };
      const float half = peakAround(0.5), quarter = peakAround(0.25);
      MP_CHECK(half > 0.22f && half < 0.28f && quarter > 0.34f && quarter < 0.41f,
               "kept to " + std::to_string(ms) + " ms, it fades from its start: " + std::to_string(quarter) +
                   " a quarter in, " + std::to_string(half) + " halfway");
    }

    // A bell: its sample has no loop, so it is struck, and it still rings loud
    // where its release is cut. It rings to the length asked for as recorded
    // and dies away softly after it.
    SampleLibraryTest::writeWav(root.getChildFile("bell.wav"), 96000, 1, 48000.0);
    SampleLibraryTest::writeWav(root.getChildFile("ring.wav"), 192000, 1, 48000.0);
    mp::OrganModel bells;
    {
      mp::SampleRef strike, ring;
      strike.sampleId = 8;
      strike.fileName = "bell.wav";
      ring.sampleId = 9;
      ring.fileName = "ring.wav";
      bells.samples[8] = strike;
      bells.samples[9] = ring;
      mp::PipeLayer layer;
      mp::AttackSample a;
      a.sample.sampleId = 8;
      layer.attacks.push_back(a);
      mp::ReleaseSample r;
      r.sample.sampleId = 9;
      layer.releases.push_back(r);
      mp::Pipe pipe;
      pipe.layers.push_back(layer);
      mp::Rank rank;
      rank.pipes.push_back(pipe);
      bells.ranks[1] = rank;
    }
    for (const bool shortOnes : {false, true}) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      if (shortOnes) lib.setShortReleases(true);
      else lib.setReleaseMaxMs(2000);
      lib.loadAll(bells, root.getFullPathName().toStdString(), 0);
      const mp::SampleBuffer* b = lib.provider()(9);
      const std::string how = shortOnes ? "with short releases" : "kept to 2 s";
      const int64_t frames = shortOnes ? 96000 : 144000;
      MP_CHECK(b != nullptr && b->numFrames == frames, how + ", a bell's release has its length");
      if (b == nullptr || b->numFrames != frames || shortOnes) continue;  // a short one ends at 2 s
      const auto peakAt = [&](int64_t at) {
        float p = 0.0f;
        for (int64_t f = std::max<int64_t>(0, at - 240); f < std::min(b->numFrames, at + 240); ++f)
          p = std::max(p, std::abs(b->sample(f, 0)));
        return p;
      };
      const float start = peakAt(240), end = peakAt(95000), half = peakAt(120000), last = std::abs(b->sample(143999, 0));
      MP_CHECK(start > 0.4f && std::abs(end - start) < 0.01f, how + ", it rings as recorded to that length");
      MP_CHECK(half > 0.4f * start && half < 0.6f * start && last < 1.0e-3f, how + ", and dies away over the next second");
    }
    root.deleteRecursively();

    // The memory estimate leaves out the releases the choice leaves out (#591).
    {
      auto m = threeReleases();
      for (mp::Id id = 1; id <= 3; ++id) {
        mp::SampleRef ref;
        ref.sampleId = id;
        ref.fileName = "rel" + std::to_string(id) + ".wav";
        m.samples[id] = ref;
      }
      mp::SampleLibrary lib;
      std::map<mp::Id, mp::SampleLibrary::SampleShape> shapes;
      for (const auto& job : lib.shapeJobs(m, "", nullptr)) {
        mp::SampleLibrary::SampleShape s;
        s.frames = 1000;
        s.channels = 1;
        s.releaseOnly = job.releaseOnly;
        s.keptBy = job.keptBy;
        shapes[job.sampleId] = s;
      }
      MP_CHECK(shapes.size() == 3, "each release is looked at");
      lib.setStorage(mp::SampleStorage::Float32);
      auto total = [&] {
        int64_t bytes = 0;
        for (const auto& [id, s] : shapes) bytes += lib.residentBytes(s);
        return bytes;
      };
      MP_CHECK(total() == 3 * 4000, "all releases: all three counted");
      lib.setReleaseChoice(C::Longest);
      MP_CHECK(total() == 4000 && lib.residentBytes(shapes[3]) == 4000,
               "the longest: only the release for the longest hold counted");
      lib.setReleaseChoice(C::Shortest);
      MP_CHECK(total() == 4000 && lib.residentBytes(shapes[2]) == 4000,
               "the shortest: only the release for the shortest hold counted");
      lib.setReleaseChoice(C::None);
      MP_CHECK(total() == 0, "no releases: none counted");
    }
  }
};
static ReleaseChoiceTest g_releaseChoice;

// The format's standard components (installation package 1) come with the
// program that plays it and with no sample set. A set that names them -- a
// composite borrows them for its key and stop noises and its blower -- finds
// every one missing; they are played as generated ones, picked by file name.
class StandardNoisesTest final : public mp::test::Test {
public:
  StandardNoisesTest() : Test("functional.samples.standard-noises", Category::Functional) {}
  void run() override {
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_standard_noises");
    root.deleteRecursively();
    const auto noises = root.getChildFile("noises");
    auto add = [](mp::OrganModel& model, mp::Id id, const std::string& file, mp::Id package) {
      mp::SampleRef ref;
      ref.sampleId = id;
      ref.fileName = file;
      ref.installationPackageId = package;
      model.samples[id] = ref;
    };
    auto peakOf = [](const mp::SampleBuffer& b) {
      double peak = 0.0;
      for (int64_t i = 0; i < b.numFrames; ++i)
        peak = std::max(peak, std::fabs(static_cast<double>(b.sample(i, 0))));
      return peak;
    };
    mp::OrganModel model;
    add(model, 1, "Standard\\Key action noise 1 on.wav", 1);
    add(model, 2, "Standard\\Key action noise 2 on.wav", 1);
    add(model, 3, "Standard\\StopActionNoise\\Stop on.wav", 1);
    add(model, 4, "Standard\\Blower.wav", 1);
    add(model, 5, "Standard\\Tremulant\\Wave.wav", 1);        // not a sound: stays missing
    add(model, 6, "Key action noise 1 on.wav", 2);            // another package's: stays missing
    add(model, 7, "Key action noise real.wav", 1);            // there on disk: used as it is
    SampleLibraryTest::writeWav(root.getChildFile("OrganInstallationPackages/000001/Key action noise real.wav"), 100, 1, 48000.0);
    const std::string rootPath = root.getFullPathName().toStdString();

    auto load = [&](mp::SampleLibrary& lib) {
      lib.setLoadThreads(1);
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Off);
      lib.setStandardNoiseDir(noises.getFullPathName().toStdString());
      return lib.loadAll(model, rootPath);
    };
    mp::SampleLibrary lib;
    const auto report = load(lib);
    MP_CHECK(report.standIns == 4, "the two keys, the stop and the blower are made (" +
                                       std::to_string(report.standIns) + ")");
    MP_CHECK(report.missing == 2, "the tremulant wave and the other package's file stay missing (" +
                                      std::to_string(report.missing) + ")");
    MP_CHECK(report.loaded == 5, "the four made and the real file are loaded");

    const auto provider = lib.provider();
    const mp::SampleBuffer* key1 = provider(1);
    const mp::SampleBuffer* key2 = provider(2);
    const mp::SampleBuffer* stop = provider(3);
    const mp::SampleBuffer* blower = provider(4);
    MP_CHECK(key1 && key2 && stop && blower, "each made sound has a buffer");
    MP_CHECK(provider(5) == nullptr && provider(6) == nullptr, "and the others have none");
    if (!(key1 && key2 && stop && blower)) {
      root.deleteRecursively();
      return;
    }
    MP_CHECK(key1->numFrames > 0 && key1->numFrames <= 4800 && !key1->loops(), "a key click is short and plays once");
    MP_CHECK(stop->numFrames > 0 && stop->numFrames <= 12000 && !stop->loops(), "a stop thump is short and plays once");
    MP_CHECK(blower->numFrames >= 24000 && blower->numFrames <= 96000 && blower->loops(),
             "the blower is a second or so, looped");
    MP_CHECK(blower->loopStart == 0 && blower->loopEnd == blower->numFrames, "and loops over the whole of it");
    MP_CHECK(peakOf(*key1) > 0.01 && peakOf(*stop) > 0.01 && peakOf(*blower) > 0.01, "none of them is silent");
    MP_CHECK(peakOf(*key1) <= 1.0 && peakOf(*stop) <= 1.0 && peakOf(*blower) <= 1.0, "and none clips");
    bool alike = true;
    for (int64_t i = 0; i < std::min(key1->numFrames, key2->numFrames); ++i)
      if (key1->sample(i, 0) != key2->sample(i, 0)) alike = false;
    MP_CHECK(!alike, "two keys do not click alike");
    const mp::SampleBuffer* real = provider(7);
    MP_CHECK(real != nullptr && real->numFrames == 100, "a file that is there is played, not replaced");

    MP_CHECK(noises.getNumberOfChildFiles(juce::File::findFiles) == 4, "four files are kept");
    mp::SampleLibrary again;
    const auto second = load(again);
    MP_CHECK(second.standIns == 4 && noises.getNumberOfChildFiles(juce::File::findFiles) == 4,
             "a second load plays the same files rather than making more");
    const mp::SampleBuffer* key1Again = again.provider()(1);
    MP_CHECK(key1Again != nullptr && key1Again->numFrames == key1->numFrames &&
                 key1Again->sample(10, 0) == key1->sample(10, 0),
             "and they sound the same");
    root.deleteRecursively();
  }
};
static StandardNoisesTest g_standardNoises;
#endif  // MP_TEST_HAS_AUDIO

#ifdef MP_TEST_HAS_DSP
// A GrandOrgue swell box moves its level evenly in amplitude between
// AmpMinimumLevel and full (GOEnclosure::GetAttenuation), and its sets are
// voiced to that. Measured on a box loaded from a GrandOrgue file (#774).
class GrandOrgueSwellLawTest final : public mp::test::Test {
public:
  GrandOrgueSwellLawTest()
    : Test("functional.dsp.grandorgue-swell-law", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_go_swell_law_4c1e";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "swell.organ";
    {
      std::ofstream f(file, std::ios::binary);
      f << "[Organ]\r\nChurchName=Swell\r\nHasPedals=N\r\n"
           "NumberOfManuals=1\r\nNumberOfEnclosures=1\r\nNumberOfWindchestGroups=1\r\n"
           "[Enclosure001]\r\nName=Swell\r\nAmpMinimumLevel=20\r\n"
           "[WindchestGroup001]\r\nName=Main\r\nNumberOfEnclosures=1\r\nEnclosure001=1\r\n"
           "[Manual001]\r\nName=Swell\r\nNumberOfLogicalKeys=2\r\n"
           "FirstAccessibleKeyMIDINoteNumber=60\r\nNumberOfAccessibleKeys=2\r\nNumberOfStops=1\r\n"
           "Stop001=1\r\n"
           "[Stop001]\r\nName=Gedackt 8\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
           "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=1\r\n"
           "Pipe001=G\\060.wav\r\nPipe002=G\\061.wav\r\n";
    }
    mp::OdfLoader l;
    mp::OrganModel m;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options o;
    MP_CHECK(l.load(file.string(), o, m, d), "the GrandOrgue file loads");
    fs::remove_all(dir, ec);
    MP_CHECK(m.enclosures.size() == 1, "one swell box");
    if (m.enclosures.size() != 1) return;
    const mp::Enclosure& e = m.enclosures.begin()->second;
    MP_CHECK(e.linearAmplitude, "a GrandOrgue box follows GrandOrgue's law");

    mp::EngineSwitch full;
    const double open = EnclosureResponseTest::rmsAt(440.0, 1.0, e, full);
    for (const int shoe : {0, 32, 64, 96}) {
      const double want = 0.2 + 0.8 * shoe / 127.0;
      const double got = EnclosureResponseTest::rmsAt(440.0, shoe / 127.0, e, full) / open;
      MP_CHECK(std::fabs(got - want) < 0.01,
               "shoe " + std::to_string(shoe) + ": " + std::to_string(got * 100.0) +
                   " % of open, GrandOrgue gives " + std::to_string(want * 100.0) + " %");
    }

    // A box from the other format keeps its law, evenly in dB.
    mp::Enclosure hw = e;
    hw.linearAmplitude = false;
    const double half = EnclosureResponseTest::rmsAt(440.0, 0.5, hw, full) / open;
    MP_CHECK(std::fabs(20.0 * std::log10(half) - 0.5 * e.closedAttnDb) < 0.1,
             "a box of the other format moves evenly in dB");
  }
};
static GrandOrgueSwellLawTest g_grandOrgueSwellLaw;
#endif  // MP_TEST_HAS_DSP

#ifdef MP_TEST_HAS_DSP
// A GrandOrgue set's tremulant pitch and swell filter, chosen per organ
// (#833). Off, the set loads as GrandOrgue plays it: the tremulant moves the
// level only and the box the level only. On, each tremulated pipe swings in
// pitch in proportion to its level swing, and a closed box darkens the
// treble while its level law stays GrandOrgue's.
class GrandOrgueTremulantPitchSwellToneTest final : public mp::test::Test {
public:
  GrandOrgueTremulantPitchSwellToneTest()
    : Test("functional.odf.grandorgue-tremulant-pitch-swell-tone", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path dir = fs::temp_directory_path(ec) / "mp_go_trem_swell_8d2a";
    fs::create_directories(dir, ec);
    const fs::path file = dir / "effects.organ";
    {
      std::ofstream f(file, std::ios::binary);
      f << "[Organ]\r\nChurchName=Effects\r\nHasPedals=N\r\n"
           "NumberOfManuals=1\r\nNumberOfEnclosures=1\r\nNumberOfTremulants=2\r\n"
           "NumberOfWindchestGroups=2\r\n"
           "[Enclosure001]\r\nName=Swell\r\nAmpMinimumLevel=20\r\n"
           "[Tremulant001]\r\nName=Trem\r\nPeriod=200\r\nAmpModDepth=15\r\n"
           "[Tremulant002]\r\nName=Gentle\r\nPeriod=200\r\nAmpModDepth=6\r\n"
           "[WindchestGroup001]\r\nName=Swell\r\nNumberOfEnclosures=1\r\nEnclosure001=1\r\n"
           "NumberOfTremulants=1\r\nTremulant001=1\r\n"
           "[WindchestGroup002]\r\nName=Choir\r\nNumberOfTremulants=1\r\nTremulant001=2\r\n"
           "[Manual001]\r\nName=Swell\r\nNumberOfLogicalKeys=2\r\n"
           "FirstAccessibleKeyMIDINoteNumber=60\r\nNumberOfAccessibleKeys=2\r\nNumberOfStops=2\r\n"
           "Stop001=1\r\nStop002=2\r\n"
           "[Stop001]\r\nName=Gedackt 8\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
           "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=1\r\n"
           "Pipe001=G\\060.wav\r\nPipe002=G\\061.wav\r\n"
           "[Stop002]\r\nName=Flute 4\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
           "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=2\r\n"
           "Pipe001=F\\072.wav\r\nPipe002=F\\073.wav\r\n";
    }
    mp::OdfLoader l;
    mp::OdfDiagnostics d;
    mp::OdfLoader::Options off;
    mp::OrganModel plain;
    MP_CHECK(l.load(file.string(), off, plain, d), "the GrandOrgue file loads");
    mp::OdfLoader::Options on;
    on.grandOrgueTremulantPitch = true;
    on.grandOrgueSwellFilter = true;
    mp::OrganModel shaped;
    mp::OdfDiagnostics d2;
    MP_CHECK(l.load(file.string(), on, shaped, d2), "the GrandOrgue file loads with both options");
    fs::remove_all(dir, ec);
    MP_CHECK(plain.tremulantPipes.size() == 4 && shaped.tremulantPipes.size() == 4,
             "four tremulated pipes either way");
    MP_CHECK(plain.enclosures.size() == 1 && shaped.enclosures.size() == 1, "one swell box either way");
    if (plain.tremulantPipes.size() != 4 || shaped.enclosures.size() != 1 || plain.enclosures.size() != 1)
      return;

    for (const auto& [pipe, mod] : plain.tremulantPipes)
      MP_CHECK(mod.pitchDepthPct == 0.0, "off: pipe " + std::to_string(pipe) + " swings in level only");
    // Each stop's pipes, by their tremulant's depth: 15% is the recorded
    // waveform's own swing, 6% is 40 % of it.
    for (const auto& [pipe, mod] : shaped.tremulantPipes) {
      const auto& trem = shaped.tremulants.at(mod.tremulantId);
      const double want = trem.name == "Gentle" ? 40.0 : 100.0;
      MP_CHECK(std::fabs(mod.pitchDepthPct - want) < 1e-6,
               "on: " + trem.name + " pipe swings " + std::to_string(mod.pitchDepthPct) +
                   " % of the waveform's pitch, want " + std::to_string(want));
      MP_CHECK(mod.ampDepthDb == plain.tremulantPipes.at(pipe).ampDepthDb,
               "on: the level swing stays the definition's");
    }

    const mp::Enclosure& a = plain.enclosures.begin()->second;
    const mp::Enclosure& b = shaped.enclosures.begin()->second;
    MP_CHECK(a.closedShelfDb == 0.0, "off: the box moves the level only");
    MP_CHECK(b.closedShelfDb == 12.0 && b.closedMaxHz == 1000.0 && b.closedMinHz == 5500.0,
             "on: the closed box shades 12 dB from 1 kHz to 5.5 kHz");
    MP_CHECK(b.closedAttnDb == a.closedAttnDb && b.linearAmplitude,
             "on: the level law stays GrandOrgue's");

    // Measured through the box: closed, the treble falls further than the
    // level alone takes it; open, nothing changes.
    mp::EngineSwitch full;
    const auto drop = [&full](const mp::Enclosure& e, double hz) {
      return 20.0 * std::log10(EnclosureResponseTest::rmsAt(hz, 0.0, e, full) /
                               EnclosureResponseTest::rmsAt(hz, 1.0, e, full));
    };
    const double levelOnly = drop(a, 4000.0);
    const double shaded = drop(b, 4000.0);
    MP_CHECK(shaded < levelOnly - 6.0,
             "closed, 4 kHz falls " + std::to_string(-shaded) + " dB with the filter, " +
                 std::to_string(-levelOnly) + " dB without");
    const double openA = EnclosureResponseTest::rmsAt(4000.0, 1.0, a, full);
    const double openB = EnclosureResponseTest::rmsAt(4000.0, 1.0, b, full);
    MP_CHECK(std::fabs(20.0 * std::log10(openB / openA)) < 0.5,
             "open, the filter leaves 4 kHz within 0.5 dB");
  }
};
static GrandOrgueTremulantPitchSwellToneTest g_grandOrgueTremulantPitchSwellTone;
#endif  // MP_TEST_HAS_DSP

#ifdef MP_TEST_HAS_AUDIO
// A GrandOrgue windchest group under two enclosures: a division's level and
// a master level, as Alessandria's Sample set settings has one per
// perspective. GrandOrgue multiplies them. Masterpiece kept the first box
// and dropped the second, so the masters did nothing (#1214). A pipe under
// one box sounds exactly as before.
class StackedEnclosuresTest final : public mp::test::Test {
public:
  StackedEnclosuresTest() : Test("functional.dsp.stacked-enclosures", Category::Functional) {}

  static double levelDb(mp::MasterpieceProcessor& proc, int channel, int note) {
    juce::AudioBuffer<float> buf(2, 256);
    juce::MidiBuffer on, off, none;
    on.addEvent(juce::MidiMessage::noteOn(channel, note, 0.8f), 0);
    off.addEvent(juce::MidiMessage::noteOff(channel, note), 0);
    buf.clear();
    proc.processBlock(buf, on);
    double sum = 0.0;
    long n = 0;
    // Half a second for the shades' smoothing to settle, then a second measured.
    for (int b = 0; b < 300; ++b) {
      buf.clear();
      proc.processBlock(buf, none);
      if (b < 100) continue;
      for (int c = 0; c < 2; ++c)
        for (int i = 0; i < 256; ++i) {
          const double s = buf.getSample(c, i);
          sum += s * s;
          ++n;
        }
    }
    buf.clear();
    proc.processBlock(buf, off);
    for (int b = 0; b < 400; ++b) {
      buf.clear();
      proc.processBlock(buf, none);
    }
    return 10.0 * std::log10(sum / std::max(1L, n) + 1e-30);
  }

  void run() override {
    juce::MessageManager::getInstance();
    const auto dir = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-stacked-enclosures");
    dir.deleteRecursively();
    dir.createDirectory();
    // Two pipes a stop: GrandOrgue takes a stop of one pipe for an effect.
    for (const char* name : {"060", "061", "062", "063"})
      SampleLibraryTest::writeWav(dir.getChildFile("G").getChildFile(juce::String(name) + ".wav"), 48000, 1, 48000.0,
                                  0, 48000);
    const auto organ = dir.getChildFile("stacked.organ");
    organ.replaceWithText(
        "[Organ]\r\nChurchName=Stacked\r\nHasPedals=N\r\nNumberOfManuals=1\r\nNumberOfEnclosures=3\r\n"
        "NumberOfWindchestGroups=2\r\nNumberOfTremulants=0\r\nNumberOfGenerals=0\r\n"
        "[Enclosure001]\r\nName=Division\r\nAmpMinimumLevel=1\r\n"
        "[Enclosure002]\r\nName=Master\r\nAmpMinimumLevel=1\r\n"
        "[Enclosure003]\r\nName=Swell\r\nAmpMinimumLevel=1\r\n"
        "[WindchestGroup001]\r\nName=Stacked\r\nNumberOfEnclosures=2\r\nEnclosure001=1\r\nEnclosure002=2\r\n"
        "NumberOfTremulants=0\r\n"
        "[WindchestGroup002]\r\nName=Alone\r\nNumberOfEnclosures=1\r\nEnclosure001=3\r\nNumberOfTremulants=0\r\n"
        "[Manual001]\r\nName=Great\r\nNumberOfLogicalKeys=4\r\nFirstAccessibleKeyMIDINoteNumber=60\r\n"
        "NumberOfAccessibleKeys=4\r\nNumberOfStops=2\r\nStop001=1\r\nStop002=2\r\n"
        "[Stop001]\r\nName=Stacked\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=1\r\nWindchestGroup=1\r\nPipe001=G\\060.wav\r\nPipe002=G\\061.wav\r\n"
        "[Stop002]\r\nName=Alone\r\nNumberOfLogicalPipes=2\r\nNumberOfAccessiblePipes=2\r\n"
        "FirstAccessiblePipeLogicalKeyNumber=3\r\nWindchestGroup=2\r\nPipe001=G\\062.wav\r\nPipe002=G\\063.wav\r\n");

    mp::MasterpieceProcessor proc;
    proc.overrideCacheMode(mp::SampleLibrary::CacheMode::Off);
    proc.prepareToPlay(48000.0, 256);
    const auto r = proc.loadOrgan(organ, 0, false);
    MP_CHECK(r.ok && r.samples.loaded == 4, "the organ loads with its four pipes (" + std::to_string(r.samples.loaded) + ")");
    const auto& m = proc.organModel();
    MP_CHECK(m.pipeExtraEnclosures.size() == 2, "the stacked stop's two pipes stand in a second box, got " +
                                                    std::to_string(m.pipeExtraEnclosures.size()));

    mp::Id stacked = 0, alone = 0;
    for (const auto& s : proc.stopList()) {
      if (s.name == "Stacked") stacked = s.stopId;
      if (s.name == "Alone") alone = s.stopId;
    }
    MP_CHECK(stacked != 0 && alone != 0, "both stops are there");
    const int channel = proc.playableKeyboards().empty() ? 1 : proc.channelForKeyboard(proc.playableKeyboards().front());
    // The GrandOrgue import gives box n the control 700 + n.
    auto boxes = [&](int division, int master, int swell) {
      proc.setControlValue(701, division);
      proc.setControlValue(702, master);
      proc.setControlValue(703, swell);
    };
    auto stackedAt = [&](int division, int master) {
      boxes(division, master, 127);
      proc.setStopEngaged(alone, false);
      proc.setStopEngaged(stacked, true);
      return levelDb(proc, channel, 60);
    };
    auto aloneAt = [&](int division, int master, int swell) {
      boxes(division, master, swell);
      proc.setStopEngaged(stacked, false);
      proc.setStopEngaged(alone, true);
      return levelDb(proc, channel, 62);
    };
    // GrandOrgue's law: the level moves evenly in amplitude, from 1 % shut.
    auto law = [](int v) { return 20.0 * std::log10(0.01 + 0.99 * v / 127.0); };
    auto near = [](double got, double want, double tol) { return std::fabs(got - want) < tol; };

    const double open = stackedAt(127, 127);
    MP_CHECK(open > -60.0, "the stacked pipe sounds: " + std::to_string(open) + " dB");
    for (const int v : {96, 64, 32, 0}) {
      const double master = stackedAt(127, v) - open;
      MP_CHECK(near(master, law(v), 0.5), "the master at " + std::to_string(v) + ": " + std::to_string(master) +
                                              " dB, GrandOrgue " + std::to_string(law(v)));
      const double division = stackedAt(v, 127) - open;
      MP_CHECK(near(division, law(v), 0.5), "the division at " + std::to_string(v) + ": " +
                                                std::to_string(division) + " dB, GrandOrgue " +
                                                std::to_string(law(v)));
    }
    const double both = stackedAt(64, 64) - open;
    MP_CHECK(near(both, 2.0 * law(64), 0.7), "both at 64 multiply: " + std::to_string(both) + " dB, GrandOrgue " +
                                                 std::to_string(2.0 * law(64)));

    // The pipe under one box: the others leave it alone, its own still works.
    const double aloneOpen = aloneAt(127, 127, 127);
    MP_CHECK(aloneOpen > -60.0, "the other pipe sounds");
    MP_CHECK(near(aloneAt(0, 0, 127), aloneOpen, 0.1), "the stacked boxes do not touch the other pipe");
    MP_CHECK(near(aloneAt(127, 127, 0) - aloneOpen, law(0), 0.5), "its own box still shuts it");
    dir.deleteRecursively();
  }
};
static StackedEnclosuresTest g_stackedEnclosures;

// A sample cache the disk has no room for is not left half written: its part
// file goes, the disk has its space back, and the status line can say why
// (#519). On the small file system of MP_FULL_DISK_DIR, as above.
class FullDiskCacheTest final : public mp::test::Test {
public:
  FullDiskCacheTest() : Test("functional.cache.full-disk", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const juce::String dir = juce::SystemStats::getEnvironmentVariable("MP_FULL_DISK_DIR", {});
    if (dir.isEmpty()) return;
    const juce::File disk(dir);
    const juce::File cacheDir = disk.getChildFile("cache");
    const juce::File filler = disk.getChildFile("filler");
    cacheDir.deleteRecursively();
    filler.deleteFile();
    cacheDir.createDirectory();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_full_disk_cache");
    root.deleteRecursively();
    mp::OrganModel model;
    for (int i = 1; i <= 8; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      SampleLibraryTest::writeWav(root.getChildFile(name), 48000, 1, 48000.0);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    // All the room but a quarter of a megabyte taken: less than the cache.
    std::error_code ec;
    const auto room = fs::space(mp::pathOf(disk.getFullPathName().toStdString()), ec).available;
    if (std::FILE* fp = std::fopen(filler.getFullPathName().toRawUTF8(), "wb"); fp != nullptr) {
      std::vector<char> block(1 << 16, 'x');
      for (uint64_t left = room > (256u << 10) ? room - (256u << 10) : 0; left > 0;) {
        const size_t n = static_cast<size_t>(std::min<uint64_t>(left, block.size()));
        if (std::fwrite(block.data(), 1, n, fp) != n) break;
        left -= n;
      }
      std::fclose(fp);
    }
    {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("full", "stamp");
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, &progress);
      lib.finishCacheWrite(false);
      juce::Array<juce::File> left;
      cacheDir.findChildFiles(left, juce::File::findFiles, false, "*");
      juce::String names;
      for (const auto& f : left) names << " " << f.getFileName() << " (" << f.getSize() << " bytes)";
      MP_CHECK(report.loaded == 8, "the organ loads whole, cache or none");
      MP_CHECK(left.isEmpty(), "and a cache with no room leaves nothing behind:" + names.toStdString());
      MP_CHECK(lib.cacheWriteFailure() == mp::SampleLibrary::CacheFailure::DiskFull,
               "and says the disk is full");
    }
    filler.deleteFile();
    cacheDir.deleteRecursively();
    root.deleteRecursively();
  }
};
static FullDiskCacheTest g_fullDiskCache;

// A cache the disk holds only once the cache it replaces is gone: that one is
// removed first and the new one written. One the disk cannot hold even then
// is not started, and the old one stays. The cache is larger than the room
// the write leaves free, so the middle step has less room than the cache
// itself and passes only when the old one makes way. On MP_FULL_DISK_DIR, of
// 192 MB or more.
class FullDiskCacheReplaceTest final : public mp::test::Test {
public:
  FullDiskCacheReplaceTest() : Test("functional.cache.full-disk-replaces", Category::Functional) {}
  void run() override {
    namespace fs = std::filesystem;
    const juce::String dir = juce::SystemStats::getEnvironmentVariable("MP_FULL_DISK_DIR", {});
    if (dir.isEmpty()) return;
    const juce::File disk(dir);
    const auto diskPath = mp::pathOf(disk.getFullPathName().toStdString());
    std::error_code ec;
    constexpr uint64_t kMB = uint64_t{1} << 20;
    const auto capacity = fs::space(diskPath, ec).capacity;
    if (ec || capacity < 192 * kMB) return;
    const uint64_t spare = std::clamp<uint64_t>(capacity / 20, 64 * kMB, 512 * kMB);
    // The cache: the room left free and 32 MB more, in sixteen 16-bit samples.
    const uint64_t cacheTarget = spare + 32 * kMB;
    if (capacity < 2 * cacheTarget) return;
    const int frames = static_cast<int>(cacheTarget / 16 / 2);
    const juce::File cacheDir = disk.getChildFile("cache");
    const juce::File filler = disk.getChildFile("filler");
    const juce::File cacheFile = cacheDir.getChildFile("samples.mpcache");
    cacheDir.deleteRecursively();
    filler.deleteFile();
    cacheDir.createDirectory();
    const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp_full_disk_replace");
    root.deleteRecursively();
    mp::OrganModel model;
    for (int i = 1; i <= 16; ++i) {
      const auto name = "s" + std::to_string(i) + ".wav";
      SampleLibraryTest::writeWav(root.getChildFile(name), frames, 1, 48000.0);
      mp::SampleRef ref;
      ref.sampleId = i;
      ref.fileName = name;
      model.samples[i] = ref;
    }
    struct Result {
      int loaded = 0;
      mp::SampleLibrary::CacheFailure failure = mp::SampleLibrary::CacheFailure::None;
      int64_t read = 0;
    };
    // The organ loaded at the settings `stamp` names: each stamp is a cache of
    // its own, replacing the last.
    const auto load = [&](const std::string& stamp) {
      mp::SampleLibrary lib;
      lib.setLoadThreads(1);
      lib.setCacheDir(cacheDir.getFullPathName().toStdString());
      lib.setCacheMode(mp::SampleLibrary::CacheMode::Single);
      lib.setCacheIdentity("full", stamp);
      mp::LoadProgress progress;
      progress.resetBudget(0);
      const auto report = lib.loadAll(model, root.getFullPathName().toStdString(), 0,
                                      mp::LoopSelection::Longest, &progress);
      lib.finishCacheWrite(false);
      return Result{report.loaded, lib.cacheWriteFailure(), lib.cacheBytesRead()};
    };
    // The disk filled until `leave` bytes are free.
    const auto fillTo = [&](uint64_t leave) {
      const auto room = fs::space(diskPath, ec).available;
      if (room <= leave) return;
      if (std::FILE* fp = std::fopen(filler.getFullPathName().toRawUTF8(), "ab"); fp != nullptr) {
        std::vector<char> block(1 << 16, 'x');
        for (uint64_t left = room - leave; left > 0;) {
          const size_t n = static_cast<size_t>(std::min<uint64_t>(left, block.size()));
          if (std::fwrite(block.data(), 1, n, fp) != n) break;
          left -= n;
        }
        std::fclose(fp);
      }
    };
    const auto noPart = [&] { return !cacheDir.getChildFile("samples.mpcache.part").exists(); };
    using Failure = mp::SampleLibrary::CacheFailure;

    const auto one = load("one");
    MP_CHECK(one.loaded == 16 && one.failure == Failure::None && cacheFile.existsAsFile(),
             "the first cache is written");
    const auto first = static_cast<uint64_t>(cacheFile.getSize());
    MP_CHECK(first > spare + 16 * kMB, "the cache is larger than the room left free: " +
                                           std::to_string(first / kMB) + " MB");

    // Room for what is left over and 16 MB, less than the cache itself: the
    // new cache fits only with the old one gone.
    fillTo(spare + 16 * kMB);
    const auto two = load("two");
    MP_CHECK(two.loaded == 16, "the organ loads whole");
    MP_CHECK(two.failure == Failure::None, "the cache it replaces makes the room: the new one is written");
    MP_CHECK(noPart(), "and no part file is left");
    const auto again = load("two");
    MP_CHECK(again.read > 0, "and the next load at those settings reads it: " + std::to_string(again.read) +
                                 " bytes read");

    // No room even with the old one gone: nothing is started, the old one stays.
    fillTo(spare / 2);
    const auto three = load("three");
    MP_CHECK(three.loaded == 16, "the organ loads whole without a cache");
    MP_CHECK(three.failure == Failure::DiskFull, "and says the disk is full");
    MP_CHECK(cacheFile.existsAsFile() && static_cast<uint64_t>(cacheFile.getSize()) == first,
             "and the cache there is kept: " + std::to_string(cacheFile.getSize()) + " of " +
                 std::to_string(first) + " bytes");
    MP_CHECK(noPart(), "and no part file is left");

    filler.deleteFile();
    cacheDir.deleteRecursively();
    root.deleteRecursively();
  }
};
static FullDiskCacheReplaceTest g_fullDiskCacheReplace;
#endif  // MP_TEST_HAS_AUDIO
