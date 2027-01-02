#include "Temperament.h"
#include "PlainNumber.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <iomanip>
#include <locale>
#include <sstream>
#include <pugixml.hpp>

namespace mp {

// Historical temperaments, as cents of deviation from 12-TET, index 0 = C.
// Each table is DERIVED from the temperament's fifth-chain definition (how
// much each fifth along Eb-Bb-F-C-G-D-A-E-B-F#-C#-G# is narrowed, in
// fractions of the Pythagorean or syntonic comma) rather than transcribed
// from a printed table, so the numbers follow from the tuning rule itself.
// New ones go at the end: MIDI controllers and the control API count them.
static const std::vector<Temperament> kTemperamentLib{
    // The 12-TET reference: every offset is zero by definition.
    {"Equal",
     {0.000, 0.000, 0.000, 0.000, 0.000, 0.000, 0.000, 0.000, 0.000,
      0.000, 0.000, 0.000}},

    // Werckmeister 1691 "correct temperament no. 1": the fifths C-G, G-D, D-A
    // and B-F# each narrowed by a quarter Pythagorean comma.
    {"Werckmeister III",
     {0.000, -9.775, -7.820, -5.865, -9.775, -1.955, -11.730, -3.910,
      -7.820, -11.730, -3.910, -7.820}},

    // Kirnberger 1779: C-G, G-D, D-A and A-E each narrowed by a quarter syntonic
    // comma, leaving the schisma on F#-C#.
    {"Kirnberger III",
     {0.000, -9.775, -6.843, -5.865, -13.686, -1.955, -9.776, -3.422,
      -7.820, -10.265, -3.910, -11.731}},

    // Vallotti 1754: the six natural fifths F-C-G-D-A-E-B each narrowed by a
    // sixth of a Pythagorean comma; the remaining six stay pure.
    {"Vallotti",
     {0.000, -5.865, -3.910, -1.955, -7.820, 1.955, -7.820, -1.955,
      -3.910, -5.865, 0.000, -9.775}},

    // Young 1799 second temperament: Vallotti shifted one fifth sharp, so C-G
    // through B-F# carry the sixth-comma tempering.
    {"Young II",
     {0.000, -9.775, -3.910, -5.865, -7.820, -1.955, -11.730, -1.955,
      -7.820, -5.865, -3.910, -9.775}},

    // Quarter-comma meantone: every fifth in the chain narrowed by a quarter
    // syntonic comma, giving pure major thirds and the wolf on G#-Eb.
    {"Meantone 1/4 comma",
     {0.000, -23.951, -6.843, 10.265, -13.686, 3.422, -20.529,
      -3.422, -27.373, -10.265, 6.843, -17.108}},

    // Pure fifths throughout the chain; the Pythagorean comma piles up as the
    // wolf between G# and Eb.
    {"Pythagorean",
     {0.000, 13.685, 3.910, -5.865, 7.820, -1.955, 11.730, 1.955,
      15.640, 5.865, -3.910, 9.775}},

    // Silbermann sixth-comma meantone: every fifth narrowed by a sixth of a
    // syntonic comma, a milder meantone than the quarter-comma tuning.
    {"Silbermann 1/6 comma",
     {0.000, -11.406, -3.259, 4.888, -6.518, 1.629, -9.776, -1.629,
      -13.035, -4.888, 3.259, -8.147}},

    // Fifth-comma meantone: every fifth in the chain narrowed by a fifth of a
    // syntonic comma, the wolf on G#-Eb.
    {"Meantone 1/5 comma",
     {0.000, -16.424, -4.693, 7.039, -9.385, 2.346, -14.078,
      -2.346, -18.770, -7.039, 4.693, -11.731}},

    // Werckmeister 1691 "correct temperament no. 2": C-G, D-A, E-B, F#-C# and
    // Bb-F narrowed by a third of a Pythagorean comma, G#-Eb and Eb-Bb widened by
    // as much.
    {"Werckmeister IV",
     {0.000, -17.595, -3.910, -5.865, -7.820, -1.955, -11.730,
      -5.865, -15.640, -9.775, 3.910, -13.685}},

    // Werckmeister 1691 "correct temperament no. 3": D-A, A-E, F#-C#, C#-G# and
    // F-C narrowed by a quarter of a Pythagorean comma, G#-Eb widened by as much.
    {"Werckmeister V",
     {0.000, -3.910, 3.910, 0.000, -3.910, 3.910, 0.000,
      1.955, -7.820, 0.000, 1.955, -1.955}},

    // Young 1799 first temperament: C-G-D-A-E each narrowed by three sixteenths of
    // a syntonic comma, F#-C#-G#-Eb-Bb pure, and the four fifths left share the rest.
    {"Young I",
     {0.000, -6.110, -4.155, -2.200, -8.310, -0.122, -8.065,
      -2.077, -4.155, -6.232, -0.245, -8.187}},

    // The modified meantones, each one reading of instructions that leave room
    // for several. The values are from a working tuner's own tables (D#1787), in
    // tenths of a cent.
    {"Schlick 1/5 comma",
     {0.000, -12.700, -4.800, 3.100, -9.600, 2.400, -12.300,
      -2.400, -2.700, -7.200, 2.700, -12.000}},
    {"Schlick 1/6 comma",
     {0.000, -8.600, -3.400, 1.700, -6.800, 1.700, -8.600,
      -1.700, -3.400, -5.100, 1.700, -8.600}},
    {"Werckmeister Continuo 1/5 comma",
     {0.000, -16.800, -4.800, -11.300, -9.600, 0.300, -14.400,
      -2.400, -17.100, -7.200, -5.500, -12.000}},
    {"Werckmeister Continuo 1/6 comma",
     {0.000, -12.000, -3.400, -6.800, -6.800, 1.700, -10.300,
      -1.700, -12.000, -5.100, -1.700, -8.600}},
    {"Werckmeister Continuo 1/7 comma",
     {0.000, -8.600, -2.400, -5.100, -4.900, 1.200, -7.300,
      -1.200, -8.300, -3.700, -2.000, -6.100}},
    {"Rameau",
     {0.000, -18.800, -6.800, -5.100, -13.700, 3.400, -18.800,
      -3.400, -17.100, -10.300, 6.800, -17.100}},
    {"D'Alembert 1/5 comma",
     {0.000, -20.900, -6.800, -17.500, -13.700, -5.800, -18.500,
      -3.400, -23.300, -10.300, -11.600, -16.100}},
    {"D'Alembert 1/3 comma",
     {0.000, -18.800, -6.800, -15.400, -13.700, -5.100, -17.100,
      -3.400, -20.500, -10.300, -10.300, -15.400}},
    {"Rousseau",
     {0.000, -20.500, -6.800, -13.700, -13.700, 1.700, -18.800,
      -3.400, -22.200, -10.300, -5.100, -17.100}},
    {"Cavallo 1",
     {0.000, -5.100, -3.400, 1.700, -6.800, 1.700, -6.800,
      -1.700, -3.400, -5.100, 1.700, -6.800}},
    {"Cavallo 2",
     {0.000, -6.800, -3.400, 1.700, -6.800, 1.700, -8.600,
      -1.700, -3.400, -5.100, 3.400, -8.600}},

    // Neidhardt's circulating temperaments, in twelfths of a Pythagorean comma.
    // The village of 1724 is the small city of 1732, and so on up.
    {"Neidhardt 1724 Village",
     {0.000, -5.865, -3.910, -3.910, -7.820, -1.955, -7.820,
      -1.955, -3.910, -5.865, -3.910, -7.820}},
    {"Neidhardt 1724 Small City",
     {0.000, -3.910, -3.910, -1.955, -5.865, 0.000, -3.910,
      -1.955, -3.910, -5.865, 0.000, -3.910}},
    {"Neidhardt 1724 Big City",
     {0.000, -3.910, -3.910, -1.955, -5.865, -1.955, -3.910,
      -1.955, -3.910, -5.865, -1.955, -3.910}},
    {"Neidhardt 1732 Village",
     {0.000, -5.865, -1.955, -3.910, -9.775, -1.955, -7.820,
      0.000, -5.865, -5.865, -1.955, -7.820}},
};

const std::vector<Temperament>& temperamentLibrary() {
  return kTemperamentLib;
}

std::string formatCents(const std::string& name, const std::array<double, 12>& cents) {
  std::string out;
  for (const char c : name) out += c == '|' || static_cast<unsigned char>(c) < 32 ? ' ' : c;
  out += '|';
  std::ostringstream numbers;
  numbers.imbue(std::locale::classic());
  numbers << std::fixed << std::setprecision(2);
  for (size_t i = 0; i < cents.size(); ++i) numbers << (i > 0 ? "," : "") << cents[i];
  out += numbers.str();
  return out;
}

bool parseCents(const std::string& text, std::string& name, std::array<double, 12>& cents) {
  const auto bar = text.find('|');
  if (bar == std::string::npos) return false;
  size_t at = bar + 1;
  for (size_t i = 0; i < cents.size(); ++i) {
    size_t end = text.find(',', at);
    if ((end == std::string::npos) != (i + 1 == cents.size())) return false;
    if (end == std::string::npos) end = text.size();
    std::istringstream in(text.substr(at, end - at));
    in.imbue(std::locale::classic());
    double v = 0.0;
    if (!(in >> v) || !std::isfinite(v) || std::fabs(v) > 100.0) return false;
    cents[i] = v;
    at = end + 1;
  }
  name = text.substr(0, bar);
  return true;
}

const Temperament* findTemperament(const std::string& name) {
  // Case-insensitive search
  auto lowerName = name;
  std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(),
                 [](unsigned char c) { return std::tolower(c); });

  for (const auto& t : kTemperamentLib) {
    auto lowerLib = t.name;
    std::transform(lowerLib.begin(), lowerLib.end(), lowerLib.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    if (lowerLib == lowerName) {
      return &t;
    }
  }
  return nullptr;
}

bool parseScala(const std::string& text, Temperament& out, std::string& error) {
  std::vector<std::string> lines;
  {
    std::string line;
    for (size_t i = 0; i <= text.size(); ++i) {
      if (i == text.size() || text[i] == '\n') {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.empty() || line[0] != '!') lines.push_back(line);
        line.clear();
      } else {
        line += text[i];
      }
    }
  }
  // Blank lines count as content only for the description, which may be empty.
  if (lines.empty()) {
    error = "the file is empty";
    return false;
  }
  auto trim = [](std::string s) {
    const auto b = s.find_first_not_of(" \t");
    if (b == std::string::npos) return std::string();
    const auto e = s.find_last_not_of(" \t");
    return s.substr(b, e - b + 1);
  };
  const std::string description = trim(lines[0]);
  std::vector<std::string> rest;
  for (size_t i = 1; i < lines.size(); ++i)
    if (!trim(lines[i]).empty()) rest.push_back(trim(lines[i]));
  if (rest.empty()) {
    error = "no note count";
    return false;
  }
  const int count = std::atoi(rest[0].c_str());
  if (count != 12) {
    error = "a keyboard temperament has 12 notes; this scale has " + rest[0];
    return false;
  }
  if (static_cast<int>(rest.size()) < 1 + count) {
    error = "the scale lists fewer than 12 notes";
    return false;
  }
  std::vector<double> cents;
  for (int i = 1; i <= count; ++i) {
    // Only the first token counts: anything after it is a comment.
    std::string tok = rest[static_cast<size_t>(i)];
    const auto space = tok.find_first_of(" \t");
    if (space != std::string::npos) tok = tok.substr(0, space);
    double c = 0.0;
    if (tok.find('.') != std::string::npos) {
      c = readNumber(tok);
    } else {
      const auto slash = tok.find('/');
      const double num = readNumber(tok.substr(0, slash));
      const double den = slash == std::string::npos ? 1.0 : readNumber(tok.substr(slash + 1));
      if (num <= 0.0 || den <= 0.0) {
        error = "cannot read the note \"" + tok + "\"";
        return false;
      }
      c = 1200.0 * std::log2(num / den);
    }
    cents.push_back(c);
  }
  if (std::abs(cents.back() - 1200.0) > 0.5) {
    error = "the scale does not repeat at the octave";
    return false;
  }
  out.name = description.empty() ? "Scala" : description;
  out.centsOffset12.assign(12, 0.0);
  for (int i = 1; i < 12; ++i)
    out.centsOffset12[static_cast<size_t>(i)] = cents[static_cast<size_t>(i - 1)] - 100.0 * i;
  return true;
}

bool parseHauptwerkTemperament(const std::string& text, Temperament& out, std::string& error) {
  pugi::xml_document doc;
  if (!doc.load_string(text.c_str())) {
    error = "the file is not XML";
    return false;
  }
  const pugi::xml_node root = doc.child("Hauptwerk");
  if (!root || std::string(root.attribute("FileFormat").as_string()) != "Temperament") {
    error = "the file is not a Hauptwerk temperament";
    return false;
  }
  std::string name;
  double sum[12] = {};
  int count[12] = {};
  for (pugi::xml_node list : root.children("ObjectList")) {
    const std::string type = list.attribute("ObjectType").as_string();
    if (type == "_General") {
      name = list.child("_General").child_value("Name");
    } else if (type == "note") {
      for (pugi::xml_node n : list.children("note")) {
        const pugi::xml_node key = n.child("MIDINoteNumberOnEightFootStop");
        const pugi::xml_node hz = n.child("PitchHz");
        if (!key || !hz) continue;
        const int note = key.text().as_int(-1);
        const double f = readNumber(hz.child_value());
        // The middle of the keyboard: the ends of the MIDI range carry only
        // rounding there, and some files stretch the outer octaves.
        if (note < 36 || note > 96 || f <= 0.0) continue;
        const double equalHz = 440.0 * std::pow(2.0, (note - 69) / 12.0);
        sum[note % 12] += 1200.0 * std::log2(f / equalHz);
        ++count[note % 12];
      }
    }
  }
  for (int i = 0; i < 12; ++i)
    if (count[i] == 0) {
      error = "the file gives no pitch for every note of the octave";
      return false;
    }
  // Offsets from C, as the library's are: the pitch of A stays the player's.
  const double c = sum[0] / count[0];
  out.name = name.empty() ? "Hauptwerk" : name;
  out.centsOffset12.assign(12, 0.0);
  for (int i = 1; i < 12; ++i) out.centsOffset12[static_cast<size_t>(i)] = sum[i] / count[i] - c;
  return true;
}

double pipeTargetHz(int midiNote, int rankBasePitch64ftHarmonicNum, double basePitchHz,
                    double deviationCents, const Temperament& t, int transposeSemitones) {
  // MIDI 69 (A4) is the anchor: with harmonic 8 and basePitchHz, yields basePitchHz.
  // harmonic N scales frequency by N/8 relative to 8' reference pitch.
  // Sounding note is midiNote + transposeSemitones; its pitch class selects temperament offset.

  const double refNote = 69.0;  // A4, concert A
  double soundingNote = static_cast<double>(midiNote + transposeSemitones);
  double semisFromRef =
      soundingNote - refNote + 12.0 * std::log2(static_cast<double>(rankBasePitch64ftHarmonicNum) / 8.0);
  double cents = 100.0 * semisFromRef + deviationCents;

  // Apply temperament offset for the sounding pitch class (mod 12, always non-negative).
  if (t.centsOffset12.size() == 12) {
    int pitchClass = static_cast<int>(soundingNote) % 12;
    if (pitchClass < 0) pitchClass += 12;
    cents += t.centsOffset12[static_cast<size_t>(pitchClass)];
  }

  return basePitchHz * std::pow(2.0, cents / 1200.0);
}

TemperedNote nearestTemperedNote(double hz, double aHz, const Temperament& t) {
  TemperedNote best;
  if (hz <= 0.0 || aHz <= 0.0) return best;
  // A temperament moves a note by less than a semitone, so the nearest note
  // is the equal-tempered one or a neighbour.
  const int equal = static_cast<int>(std::lround(69.0 + 12.0 * std::log2(hz / aHz)));
  bool first = true;
  for (int n = equal - 1; n <= equal + 1; ++n) {
    const double target = pipeTargetHz(n, 8, aHz, 0.0, t, 0);
    const double cents = 1200.0 * std::log2(hz / target);
    if (first || std::fabs(cents) < std::fabs(best.cents)) best = {n, target, cents};
    first = false;
  }
  return best;
}

double playbackRatio(double targetHz, double recordedHz) {
  if (recordedHz <= 0.0) return 1.0;
  return targetHz / recordedHz;
}

double detunedTargetHz(double targetHz, int controlValue, double centre,
                       double sensitivityHzPerUnit) {
  if (targetHz <= 0.0 || sensitivityHzPerUnit == 0.0) return targetHz;
  const double fromCentre = controlValue - centre;
  if (fromCentre == 0.0) return targetHz;
  const double moved = targetHz + fromCentre * sensitivityHzPerUnit;
  // Half the target is far beyond any detuning an organ builder means, and
  // stops a bad sensitivity from dropping a rank an octave or through zero.
  return moved < targetHz * 0.5 ? targetHz * 0.5 : moved;
}

double temperedPlaybackRatio(int midiNote, int harmonicNum64ft, double basePitchHz,
                             double deviationCents, const Temperament& t, int transposeSemi) {
  // Return pipeTargetHz / basePitchHz; the pitch ratio relative to base reference.
  double target = pipeTargetHz(midiNote, harmonicNum64ft, basePitchHz, deviationCents, t, transposeSemi);
  return target / basePitchHz;
}

double originalPitchRatio(double samplePitchHz, double targetPitchHz) {
  // Original-organ-pitch mode: directly return the ratio of target to recorded frequency.
  if (samplePitchHz <= 0.0) return 1.0;
  return targetPitchHz / samplePitchHz;
}

double centsBetween(double aHz, double bHz) {
  // Cents between two frequencies: 1200 * log2(aHz / bHz).
  // Returns 0.0 if either frequency is <= 0.
  if (aHz <= 0.0 || bHz <= 0.0) return 0.0;
  return 1200.0 * std::log2(aHz / bHz);
}

bool pipeHzInRange(double hz) {
  return hz >= kMinPipeHz && hz <= kMaxPipeHz;
}

const char* pitchRouteName(PitchRoute r) {
  switch (r) {
    case PitchRoute::NoTuning:     return "declared-none";
    case PitchRoute::FileMetadata: return "file-metadata";
    case PitchRoute::Tempered:     return "tempered-fields";
    case PitchRoute::ExactHz:      return "exact-hz";
    case PitchRoute::Tremulant:    return "tremulant";
    case PitchRoute::Filename:     return "filename";
    case PitchRoute::NoisePlaceholder: return "noise-placeholder";
    case PitchRoute::Unresolved:   break;
  }
  return "unresolved";
}

int midiNoteFromFileName(const std::string& fileName) {
  // The bare name, after either separator: sets are written on Windows and
  // read here, and a set that says "Rank\036-c.wav" means the same file as
  // one that says "Rank/036-c.wav".
  const size_t cut = fileName.find_last_of("/\\");
  const std::string base =
      (cut == std::string::npos) ? fileName : fileName.substr(cut + 1);

  size_t n = 0;
  while (n < base.size() && n < 3 &&
         std::isdigit(static_cast<unsigned char>(base[n])))
    ++n;
  if (n == 0) return -1;
  // A digit immediately after the run means the leading digits are part of a
  // longer number and not a note: "1234-c.wav" is not note 123.
  if (n < base.size() && std::isdigit(static_cast<unsigned char>(base[n])))
    return -1;

  const int note = std::stoi(base.substr(0, n));
  return (note >= 0 && note <= 127) ? note : -1;
}

namespace {
double noteToHz(double midiNote, double concertAHz) {
  return concertAHz * std::pow(2.0, (midiNote - 69.0) / 12.0);
}
} // namespace

SamplePitchResult resolveSamplePitch(const SamplePitchInputs& in,
                                     double concertAHz,
                                     double organBasePitchHz) {
  const double aHz = (concertAHz > 0.0) ? concertAHz : 440.0;


  // What "the exact frequency" means when the set reaches for it. An
  // unpitched sample declares a PLACEHOLDER here rather than a pitch -- "in
  // case of noise sample, Pitch_ExactSamplePitch can be 100 or the value of
  // AudioEngine_BasePitchHz" (OdfEdit.py:9759). Believing it turns a tracker
  // click into a 9 Hz thud on a rank keyed from 1, and the engine already
  // plays the noise ranks it can IDENTIFY at their recorded pitch; this is
  // the same rule for the sets that ship no Noise table at all, as Friesach
  // does. Exactly 100.000 Hz sits between G2 and G#2, where no real pipe is
  // declared to four decimal places.
  //
  // The declaration beats the file: Friesach's key-action releases share one
  // silent Noises/BlankLoop.wav whose smpl chunk claims note 98.3, an
  // artefact of whatever wrote it, and obeying that transposed a blank by six
  // semitones. It is only consulted where the set actually asks for the exact
  // frequency -- a set that says "the pitch is in the file" is not talking
  // about this field at all.
  auto useExactHz = [&]() -> SamplePitchResult {
    // A pipe of that very pitch declares it honestly: the GrandOrgue demo's
    // A4 Bourdon is a G recording declared at 440 Hz and retuned up a tone,
    // and taking that for a placeholder played it as G (#154).
    const bool pipeAtIt = in.pipeNominalHz > 0.0 && in.exactHz > 0.0 &&
                          std::abs(std::log2(in.exactHz / in.pipeNominalHz)) < 1.0 / 12.0;
    const bool placeholder =
        std::abs(in.exactHz - 100.0) < 1e-9 ||
        (organBasePitchHz > 0.0 && !pipeAtIt &&
         std::abs(in.exactHz - organBasePitchHz) < 1e-9);
    if (placeholder) return {0.0, PitchRoute::NoisePlaceholder};
    return {in.exactHz, PitchRoute::ExactHz};
  };

  // The declared route first, and only the declared route. Falling through to
  // another field because the declared one is empty would undo the point of
  // reading the code: a set that says "the pitch is in the file" and ships a
  // file without metadata is telling us it does not know, and guessing from a
  // stale neighbouring field is worse than admitting that.
  switch (in.methodCode) {
    case 0:
      return {0.0, PitchRoute::NoTuning};
    case 2:
    case 5:
      return {0.0, PitchRoute::Tremulant};
    case 1:
      if (in.fileMidiNote >= 0.0)
        return {noteToHz(in.fileMidiNote, aHz), PitchRoute::FileMetadata};
      break;
    case 3:
      // 0 is the format's default: a row with no note, in either spelling.
      if (in.normalMidiNote > 0) {
        // The harmonic number is half of this route, not decoration. A rank
        // declared at 1 1/3' (harmonic 48) sounds 31 semitones above the note
        // its pipes are keyed at, and reading the note without it puts the
        // whole rank two and a half octaves flat.
        const int harm = (in.rankBasePitch64ftHarmonicNum > 0)
                             ? in.rankBasePitch64ftHarmonicNum
                             : 8;
        const double note = static_cast<double>(in.normalMidiNote) +
                            12.0 * std::log2(static_cast<double>(harm) / 8.0);
        return {noteToHz(note, aHz), PitchRoute::Tempered};
      }
      break;
    case 4:
      if (in.exactHz > 0.0) return useExactHz();
      break;
    default:
      break;
  }

  // No code, or the declared route had nothing in it. Take whatever is
  // actually present, most precise first: an explicit frequency, then the
  // file's own metadata, then the tempered fields.
  if (in.exactHz > 0.0) {
    const auto r = useExactHz();
    if (r.route == PitchRoute::ExactHz) return r;
    // A placeholder with no code behind it says nothing either way; keep
    // looking rather than declaring the sample unpitched on its own.
  }
  if (in.fileMidiNote >= 0.0)
    return {noteToHz(in.fileMidiNote, aHz), PitchRoute::FileMetadata};
  if (in.normalMidiNote > 0) {
    const int harm = (in.rankBasePitch64ftHarmonicNum > 0)
                         ? in.rankBasePitch64ftHarmonicNum
                         : 8;
    const double note = static_cast<double>(in.normalMidiNote) +
                        12.0 * std::log2(static_cast<double>(harm) / 8.0);
    return {noteToHz(note, aHz), PitchRoute::Tempered};
  }

  // Nothing declared anywhere. The file name is the last thing left, and it
  // is a guess: it fixes the gross case (one recording serving several pipes)
  // and cannot know the pipe's own few cents of detuning.
  const int fromName = midiNoteFromFileName(in.fileName);
  if (fromName >= 0)
    return {noteToHz(static_cast<double>(fromName), aHz), PitchRoute::Filename};

  return {0.0, PitchRoute::Unresolved};
}

} // namespace mp
