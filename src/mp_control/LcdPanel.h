// Console LCD panels: the little text displays on a physical organ's jamb.
//
// A wired console often carries one or more 32-character displays that show
// what the player cannot see from the keys — which temperament is loaded, what
// the pitch is, how far the crescendo has stepped. They are driven by system
// exclusive messages sent to the console.
//
// Two things about that are worth stating plainly, because they shape the
// whole design:
//
// 1. **The framing is not in the organ file.** It belongs to the console
//    hardware. The default prefix 7D sends the Hauptwerk LCD message, the one
//    console display units are built for:
//      F0 7D 01 <id LSB> <id MSB> <colour> <32 characters> F7
//    two 16-character lines per message, the id in two 7-bit bytes, low byte
//    first (Hauptwerk user guide 7.0.0, "LCD panel system"). Any other prefix
//    is CONFIGURED for other hardware (ADR-002) and sends one message per line:
//      F0 <prefix> <display> <line> <text> F7
//
// 2. **System exclusive is seven-bit.** Every byte between F0 and F7 must be
//    0x00..0x7F. A stray high byte does not produce a wrong character, it ends
//    the message and corrupts whatever follows. Organ and temperament names
//    are full of accented letters — "Kraków", "Müller" — so transliteration is
//    not a nicety here, it is what keeps the stream valid.
//
// Deliberately JUCE-free, so the fast loop tests it: this is text formatting
// and byte assembly, not audio.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace mp {

// What a line shows. A line is one field, optionally behind a fixed label, so
// a panel reads "Temp: Valotti" rather than needing two lines for it.
enum class LcdField {
  Literal,       // the label alone: a title, or a blank spacer
  OrganName,
  Temperament,
  PitchHz,       // "A=440.0 Hz"
  Transpose,     // "+2" / "0" / "-3"
  StopsDrawn,    // how many stops are out
  CrescendoStep, // 0 when the shoe is closed
  CombinationSet,
  Combination,   // the stepper's place: "L3 G2" or "Frame 012"
  Level,         // "L3": the level alone, for a line of its own
  General,       // "G2" (a divisional "D4"): the general alone
};

struct LcdLine {
  LcdField field = LcdField::Literal;
  std::string label;  // printed before the value; may be empty
};

struct LcdPanel {
  int hardwareId = 0;   // which display: 0-16383 in the Hauptwerk message, one byte otherwise
  int lineWidth = 32;   // the classic panel; 16 and 20 also exist
  int colour = 1;       // Hauptwerk message: 0 off, 1 white, 2 red, 3 green, 4 yellow, 5 blue, 6 magenta, 7 cyan
  std::vector<LcdLine> lines;
};

// Everything a panel can show, gathered in one place so the caller assembles
// it once per update rather than the panels reaching into the engine.
struct LcdState {
  std::string organName;
  std::string temperament;
  std::string combinationSet;
  std::string combination;
  std::string combinationLevel, combinationGeneral;
  double pitchHz = 440.0;
  int transpose = 0;
  int stopsDrawn = 0;
  int crescendoStep = 0;
  // A notice that takes over every panel while it lasts (#1656): the organ
  // loading ("Loading 45%"), a quit or power-off button held. The first line
  // is the notice, the second its detail; further lines go blank.
  std::string notice, noticeDetail;

  bool operator==(const LcdState& o) const {
    return organName == o.organName && temperament == o.temperament &&
           combinationSet == o.combinationSet && combination == o.combination &&
           combinationLevel == o.combinationLevel && combinationGeneral == o.combinationGeneral && pitchHz == o.pitchHz &&
           transpose == o.transpose && stopsDrawn == o.stopsDrawn &&
           crescendoStep == o.crescendoStep && notice == o.notice && noticeDetail == o.noticeDetail;
  }
  bool operator!=(const LcdState& o) const { return !(*this == o); }
};

// One system exclusive message, F0 .. F7 inclusive.
using SysexMessage = std::vector<uint8_t>;

class LcdPanels {
 public:
  void addPanel(LcdPanel p) { panels_.push_back(std::move(p)); rendered_.clear(); }
  void clear() { panels_.clear(); rendered_.clear(); }
  bool empty() const { return panels_.empty(); }
  const std::vector<LcdPanel>& panels() const { return panels_; }

  // The bytes between F0 and the payload. Console-specific; see the header
  // comment. Values above 0x7F are rejected, because they would terminate the
  // message they are supposed to introduce.
  bool setHeader(const std::vector<uint8_t>& bytes);
  const std::vector<uint8_t>& header() const { return header_; }
  // The default prefix: one Hauptwerk LCD message per panel, its lines side
  // by side in the 32 characters.
  bool hauptwerkFrame() const { return header_.size() == 1 && header_[0] == 0x7D; }

  // The messages needed to bring the displays up to date. Only lines whose
  // text actually changed are returned, so a panel showing a steady
  // temperament costs nothing per block — which matters, since this runs off
  // the audio thread's state and a console's MIDI in is 31250 baud: a full
  // 32-character refresh is about 12 ms of wire time.
  std::vector<SysexMessage> update(const LcdState& state);

  // Everything, changed or not. For connecting a console mid-session, and for
  // the settings page's "send test" button.
  std::vector<SysexMessage> refreshAll(const LcdState& state);

  // Forget what the displays are believed to show, so the next update() sends
  // everything. For a console plugged in after the organ loaded.
  void forgetDisplayed() { rendered_.clear(); }

  // What a line would read. Exposed for the settings-page preview, so the
  // player sees the truncation before the hardware does.
  static std::string renderLine(const LcdLine& line, const LcdState& state,
                                int width);

  // The stepper's place written out when it fits (#1656): "L3" reads
  // "Level 3", "G2" "General 2", a divisional "D4" "Divisional 4".
  static std::string longPlace(const std::string& shortPlace);

  // Blank text for every line of every panel, for the program's last
  // message: a display keeps what it was sent after the program is gone.
  std::vector<SysexMessage> blankAll();

  // Seven-bit, printable ASCII. Accented Latin letters lose their accents
  // rather than the message losing its tail.
  static std::string toDisplayAscii(const std::string& utf8);

 private:
  SysexMessage encode(int hardwareId, int lineIndex, const std::string& text) const;
  static SysexMessage encodeHauptwerk(const LcdPanel& panel, const std::string& text);

  std::vector<LcdPanel> panels_;
  std::vector<uint8_t> header_{0x7D};
  // Last text sent, per panel and line, so update() can say what moved.
  std::vector<std::vector<std::string>> rendered_;
};

}  // namespace mp
