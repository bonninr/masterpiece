#include <atomic>
#include "MidiMap.h"
#include "LcdPanel.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <cstdio>
#include <set>
#include <sstream>

namespace mp {
namespace {

const char* triggerName(MidiTrigger t) {
  switch (t) {
    case MidiTrigger::Momentary: return "momentary";
    case MidiTrigger::EngageOnly: return "on";
    case MidiTrigger::DisengageOnly: return "off";
    case MidiTrigger::ToggleBoth: return "toggle-both";
    case MidiTrigger::Relative: return "relative";
    case MidiTrigger::Toggle: break;
  }
  return "toggle";
}

// Device names have spaces in them and the file is whitespace-separated, so
// they travel with underscores. A name that genuinely contains an underscore
// round-trips because the escape is doubled.
std::string encodeName(const std::string& in) {
  std::string out;
  for (char c : in) {
    if (c == '_') out += "__";
    else if (c == ' ') out += '_';
    else out += c;
  }
  return out.empty() ? "any" : out;
}

std::string decodeName(const std::string& in) {
  std::string out;
  for (size_t i = 0; i < in.size(); ++i) {
    if (in[i] != '_') { out += in[i]; continue; }
    if (i + 1 < in.size() && in[i + 1] == '_') { out += '_'; ++i; }
    else out += ' ';
  }
  return out;
}

MidiTrigger triggerFrom(const std::string& s) {
  if (s == "momentary") return MidiTrigger::Momentary;
  if (s == "on") return MidiTrigger::EngageOnly;
  if (s == "off") return MidiTrigger::DisengageOnly;
  if (s == "toggle-both") return MidiTrigger::ToggleBoth;
  if (s == "relative") return MidiTrigger::Relative;
  return MidiTrigger::Toggle;
}

} // namespace

namespace {

int hexDigit(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

// A send's SysEx in the map file: unbroken hex, "-" for none.
std::string sysExField(const std::vector<uint8_t>& bytes) {
  if (bytes.empty()) return "-";
  static const char* kHex = "0123456789ABCDEF";
  std::string s;
  for (uint8_t b : bytes) {
    s += kHex[b >> 4];
    s += kHex[b & 15];
  }
  return s;
}

std::string sysExFields(const MidiSend& s) {
  if (s.kind != MidiSourceKind::SysEx || s.display != MidiDisplay::None) return {};
  return " " + sysExField(s.sysExOn) + " " + sysExField(s.sysExOff);
}

// The options after a send's bar: its output, and a display's place on its
// line when it has one (#1012).
std::string sendOptions(const MidiSend& s) {
  std::string o;
  if (!s.device.empty()) o += " device=" + encodeName(s.device);
  if (s.display != MidiDisplay::None && s.placed())
    o += " start=" + std::to_string(s.start) + " length=" + std::to_string(s.length);
  return o.empty() ? o : " |" + o;
}

bool readSysExField(const std::string& field, std::vector<uint8_t>& out) {
  if (field == "-") {
    out.clear();
    return true;
  }
  return parseMidiText(field, out);
}

const char* kindName(MidiSourceKind k) {
  switch (k) {
    case MidiSourceKind::Note: return "note";
    case MidiSourceKind::ControlChange: return "cc";
    case MidiSourceKind::ProgramChange: return "pgm";
    case MidiSourceKind::SysEx: return "sysex";
    case MidiSourceKind::Rpn: return "rpn";
    case MidiSourceKind::Nrpn: return "nrpn";
    case MidiSourceKind::None: break;
  }
  return "none";
}

MidiSourceKind sourceKindFrom(const std::string& s) {
  if (s == "note") return MidiSourceKind::Note;
  if (s == "cc") return MidiSourceKind::ControlChange;
  if (s == "pgm") return MidiSourceKind::ProgramChange;
  if (s == "sysex") return MidiSourceKind::SysEx;
  if (s == "rpn") return MidiSourceKind::Rpn;
  if (s == "nrpn") return MidiSourceKind::Nrpn;
  return MidiSourceKind::None;
}

// A send's message word: the four a binding uses, and three of its own for a
// note that goes off with a Note Off and the two parameter controllers.
const char* sendKindName(const MidiSend& s) {
  if (s.kind == MidiSourceKind::Note && s.noteOff) return "noteoff";
  if (s.kind == MidiSourceKind::ControlChange && s.parameter == MidiParameter::Registered) return "rpn";
  if (s.kind == MidiSourceKind::ControlChange && s.parameter == MidiParameter::NonRegistered) return "nrpn";
  if (s.display == MidiDisplay::Lcd) return "lcd";
  if (s.display == MidiDisplay::Text) return "lcdtext";
  return kindName(s.kind);
}

void readSendKind(const std::string& word, MidiSend& s) {
  s.display = word == "lcd"       ? MidiDisplay::Lcd
              : word == "lcdtext" ? MidiDisplay::Text
                                  : MidiDisplay::None;
  if (s.display != MidiDisplay::None) {
    s.kind = MidiSourceKind::SysEx;
    return;
  }
  s.noteOff = word == "noteoff";
  s.parameter = word == "rpn"    ? MidiParameter::Registered
                : word == "nrpn" ? MidiParameter::NonRegistered
                                 : MidiParameter::None;
  s.kind = s.noteOff                              ? MidiSourceKind::Note
           : s.parameter != MidiParameter::None ? MidiSourceKind::ControlChange
                                                : sourceKindFrom(word);
}

const char* targetName(MidiTargetKind k) {
  switch (k) {
    case MidiTargetKind::Switch: return "switch";
    case MidiTargetKind::ContinuousControl: return "control";
    case MidiTargetKind::Keyboard: return "keyboard";
    case MidiTargetKind::StepperNext: return "stepper-next";
    case MidiTargetKind::StepperPrev: return "stepper-prev";
    case MidiTargetKind::StepperFirst: return "stepper-first";
    case MidiTargetKind::StepperOff: return "stepper-off";
    case MidiTargetKind::StepperLast: return "stepper-last";
    case MidiTargetKind::DivisionalLevelUp: return "divisional-level-up";
    case MidiTargetKind::DivisionalLevelDown: return "divisional-level-down";
    case MidiTargetKind::StepperForward10: return "stepper-forward-10";
    case MidiTargetKind::StepperBack10: return "stepper-back-10";
    case MidiTargetKind::StepperDigit: return "stepper-digit";
    case MidiTargetKind::StepperHundred: return "stepper-hundred";
    case MidiTargetKind::StepperForward100: return "stepper-forward-100";
    case MidiTargetKind::StepperBack100: return "stepper-back-100";
    case MidiTargetKind::ConsoleNextPage: return "console-next-page";
    case MidiTargetKind::ConsolePrevPage: return "console-prev-page";
    case MidiTargetKind::ConsoleNextLayout: return "console-next-layout";
    case MidiTargetKind::ConsoleToggleStopList: return "console-stop-list";
    case MidiTargetKind::ConsoleToggleKeyboard: return "console-keyboard";
    case MidiTargetKind::ConsoleToggleCombinations: return "console-combinations";
    case MidiTargetKind::TransposeUp: return "transpose-up";
    case MidiTargetKind::TransposeDown: return "transpose-down";
    case MidiTargetKind::TemperamentNext: return "temperament-next";
    case MidiTargetKind::TemperamentPrev: return "temperament-prev";
    case MidiTargetKind::PlayerGeneral: return "general";
    case MidiTargetKind::PlayerReversible: return "reversible";
    case MidiTargetKind::PlayerScoped: return "scoped";
    case MidiTargetKind::ScopeShow: return "scope-show";
    case MidiTargetKind::ScopeSet: return "scope-set";
    case MidiTargetKind::PlayerGeneralCancel: return "general-cancel";
    case MidiTargetKind::PlayerDivisional: return "divisional";
    case MidiTargetKind::PlayerDivisionalCancel: return "divisional-cancel";
    case MidiTargetKind::Setter: return "setter";
    case MidiTargetKind::PedalCombinationsCoupled: return "pedal-combinations-coupled";
    case MidiTargetKind::RouteKeyboard: return "route-keyboard";
    case MidiTargetKind::VoicingEqPreset: return "eq-preset";
    case MidiTargetKind::VoicingEqPresetNext: return "eq-preset-next";
    case MidiTargetKind::VoicingEqPresetPrev: return "eq-preset-prev";
    case MidiTargetKind::QuitProgram: return "quit";
    case MidiTargetKind::PowerOffComputer: return "power-off";
    case MidiTargetKind::Temperament: return "temperament";
    case MidiTargetKind::ScorePageForward: return "score-page-forward";
    case MidiTargetKind::ScorePageBack: return "score-page-back";
    case MidiTargetKind::ScoreCommand: return "score-command";
    case MidiTargetKind::RecorderRecord: return "recorder-record";
    case MidiTargetKind::RecorderPlay: return "recorder-play";
    case MidiTargetKind::VoicingLevelDown: return "voicing-level-down";
    case MidiTargetKind::VoicingLevelUp: return "voicing-level-up";
    case MidiTargetKind::VoicingTuneDown: return "voicing-tune-down";
    case MidiTargetKind::VoicingTuneUp: return "voicing-tune-up";
    case MidiTargetKind::RankLevel: return "rank-level";
    case MidiTargetKind::DivisionLevel: return "division-level";
    case MidiTargetKind::PairLevel: return "pair-level";
    case MidiTargetKind::GroupLevel: return "group-level";
    case MidiTargetKind::MixLevel: return "mix-level";
    case MidiTargetKind::ReverbWet: return "reverb-wet";
    case MidiTargetKind::StripMute: return "strip-mute";
    case MidiTargetKind::StripSolo: return "strip-solo";
    case MidiTargetKind::MasterVolume: return "master-volume";
    case MidiTargetKind::MetronomeOn: return "metronome";
    case MidiTargetKind::MetronomeTempo: return "metronome-tempo";
    case MidiTargetKind::MetronomeBeats: return "metronome-beats";
    case MidiTargetKind::PitchStep: return "pitch-step";
    case MidiTargetKind::Panic: return "panic";
    case MidiTargetKind::ConsoleDisplay: return "console-display";
    case MidiTargetKind::StepperCurrent: return "stepper-current";
    case MidiTargetKind::StepperFrame: return "stepper-frame";
    case MidiTargetKind::CrescendoUp: return "crescendo-up";
    case MidiTargetKind::CrescendoDown: return "crescendo-down";
    case MidiTargetKind::VolumeUp: return "volume-up";
    case MidiTargetKind::VolumeDown: return "volume-down";
    case MidiTargetKind::None: break;
  }
  return "none";
}

MidiTargetKind targetKindFrom(const std::string& s) {
  if (s == "switch") return MidiTargetKind::Switch;
  if (s == "route-keyboard") return MidiTargetKind::RouteKeyboard;
  if (s == "control") return MidiTargetKind::ContinuousControl;
  if (s == "keyboard") return MidiTargetKind::Keyboard;
  if (s == "stepper-next") return MidiTargetKind::StepperNext;
  if (s == "stepper-prev") return MidiTargetKind::StepperPrev;
  if (s == "stepper-first") return MidiTargetKind::StepperFirst;
  if (s == "stepper-off") return MidiTargetKind::StepperOff;
  if (s == "stepper-last") return MidiTargetKind::StepperLast;
  if (s == "divisional-level-up") return MidiTargetKind::DivisionalLevelUp;
  if (s == "divisional-level-down") return MidiTargetKind::DivisionalLevelDown;
  if (s == "stepper-forward-10") return MidiTargetKind::StepperForward10;
  if (s == "stepper-back-10") return MidiTargetKind::StepperBack10;
  if (s == "stepper-digit") return MidiTargetKind::StepperDigit;
  if (s == "stepper-hundred") return MidiTargetKind::StepperHundred;
  if (s == "stepper-forward-100") return MidiTargetKind::StepperForward100;
  if (s == "stepper-back-100") return MidiTargetKind::StepperBack100;
  if (s == "console-next-page") return MidiTargetKind::ConsoleNextPage;
  if (s == "console-prev-page") return MidiTargetKind::ConsolePrevPage;
  if (s == "console-next-layout") return MidiTargetKind::ConsoleNextLayout;
  if (s == "console-stop-list") return MidiTargetKind::ConsoleToggleStopList;
  if (s == "console-keyboard") return MidiTargetKind::ConsoleToggleKeyboard;
  if (s == "console-combinations") return MidiTargetKind::ConsoleToggleCombinations;
  if (s == "transpose-up") return MidiTargetKind::TransposeUp;
  if (s == "transpose-down") return MidiTargetKind::TransposeDown;
  if (s == "temperament-next") return MidiTargetKind::TemperamentNext;
  if (s == "temperament-prev") return MidiTargetKind::TemperamentPrev;
  if (s == "general") return MidiTargetKind::PlayerGeneral;
  if (s == "reversible") return MidiTargetKind::PlayerReversible;
  if (s == "scoped") return MidiTargetKind::PlayerScoped;
  if (s == "scope-show") return MidiTargetKind::ScopeShow;
  if (s == "scope-set") return MidiTargetKind::ScopeSet;
  if (s == "general-cancel") return MidiTargetKind::PlayerGeneralCancel;
  if (s == "divisional") return MidiTargetKind::PlayerDivisional;
  if (s == "divisional-cancel") return MidiTargetKind::PlayerDivisionalCancel;
  if (s == "setter") return MidiTargetKind::Setter;
  if (s == "pedal-combinations-coupled") return MidiTargetKind::PedalCombinationsCoupled;
  if (s == "eq-preset") return MidiTargetKind::VoicingEqPreset;
  if (s == "eq-preset-next") return MidiTargetKind::VoicingEqPresetNext;
  if (s == "eq-preset-prev") return MidiTargetKind::VoicingEqPresetPrev;
  if (s == "quit") return MidiTargetKind::QuitProgram;
  if (s == "power-off") return MidiTargetKind::PowerOffComputer;
  if (s == "temperament") return MidiTargetKind::Temperament;
  if (s == "score-page-forward") return MidiTargetKind::ScorePageForward;
  if (s == "score-page-back") return MidiTargetKind::ScorePageBack;
  if (s == "score-command") return MidiTargetKind::ScoreCommand;
  if (s == "recorder-record") return MidiTargetKind::RecorderRecord;
  if (s == "recorder-play") return MidiTargetKind::RecorderPlay;
  if (s == "voicing-level-down") return MidiTargetKind::VoicingLevelDown;
  if (s == "voicing-level-up") return MidiTargetKind::VoicingLevelUp;
  if (s == "voicing-tune-down") return MidiTargetKind::VoicingTuneDown;
  if (s == "voicing-tune-up") return MidiTargetKind::VoicingTuneUp;
  if (s == "rank-level") return MidiTargetKind::RankLevel;
  if (s == "division-level") return MidiTargetKind::DivisionLevel;
  if (s == "pair-level") return MidiTargetKind::PairLevel;
  if (s == "group-level") return MidiTargetKind::GroupLevel;
  if (s == "mix-level") return MidiTargetKind::MixLevel;
  if (s == "reverb-wet") return MidiTargetKind::ReverbWet;
  if (s == "strip-mute") return MidiTargetKind::StripMute;
  if (s == "strip-solo") return MidiTargetKind::StripSolo;
  if (s == "master-volume") return MidiTargetKind::MasterVolume;
  if (s == "metronome") return MidiTargetKind::MetronomeOn;
  if (s == "metronome-tempo") return MidiTargetKind::MetronomeTempo;
  if (s == "metronome-beats") return MidiTargetKind::MetronomeBeats;
  if (s == "pitch-step") return MidiTargetKind::PitchStep;
  if (s == "panic") return MidiTargetKind::Panic;
  if (s == "console-display") return MidiTargetKind::ConsoleDisplay;
  if (s == "stepper-current") return MidiTargetKind::StepperCurrent;
  if (s == "stepper-frame") return MidiTargetKind::StepperFrame;
  if (s == "crescendo-up") return MidiTargetKind::CrescendoUp;
  if (s == "crescendo-down") return MidiTargetKind::CrescendoDown;
  if (s == "volume-up") return MidiTargetKind::VolumeUp;
  if (s == "volume-down") return MidiTargetKind::VolumeDown;
  return MidiTargetKind::None;
}

} // namespace

void MidiMap::changed() {
  static std::atomic<uint32_t> last{0};
  changes_ = last.fetch_add(1, std::memory_order_relaxed) + 1;
}

void MidiMap::clear() {
  changed();
  bySource_.clear();
  byAnyDevice_.clear();
  alsoDrives_.clear();
  crossDrives_.clear();
  ordered_.clear();
  latchState_.clear();
  sends_.clear();
  shortcuts_.clear();
  cancelLearn();
}

void MidiMap::rebuildOrdered() {
  changed();
  byAnyDevice_.clear();
  for (const auto& [src, b] : bySource_) {
    (void)b;
    if (src.deviceId == MidiDeviceMap::kAnyDevice) continue;
    MidiSource loose = src;
    loose.deviceId = MidiDeviceMap::kAnyDevice;
    byAnyDevice_.emplace(loose, src);
  }
  ordered_.clear();
  ordered_.reserve(bySource_.size());
  for (const auto& [src, b] : bySource_) {
    (void)src;
    ordered_.push_back(b);
  }
  for (const auto& [src, more] : alsoDrives_) {
    (void)src;
    ordered_.insert(ordered_.end(), more.begin(), more.end());
  }
  for (const auto& [src, more] : crossDrives_) {
    (void)src;
    ordered_.insert(ordered_.end(), more.begin(), more.end());
  }
  // The divisional pistons that answer one value of one controller together:
  // the ones after the first, which the dispatch names beside it.
  valueShares_.clear();
  for (const auto& [src, primary] : bySource_) {
    if (!primary.exactValues || !isDivisionalPiston(primary.targetKind)) continue;
    std::vector<MidiBinding> all{primary};
    if (const auto more = alsoDrives_.find(src); more != alsoDrives_.end())
      all.insert(all.end(), more->second.begin(), more->second.end());
    for (size_t i = 0; i < all.size(); ++i) {
      if (!all[i].exactValues) continue;
      auto& rest = valueShares_[src][all[i].highValue];
      if (!rest.empty() || all[i].targetKind != primary.targetKind) continue;
      bool first = true;
      for (size_t j = 0; j < i; ++j)
        if (all[j].exactValues && all[j].highValue == all[i].highValue && all[j].targetKind == primary.targetKind) first = false;
      if (!first) continue;
      for (size_t j = i + 1; j < all.size(); ++j)
        if (all[j].exactValues && all[j].highValue == all[i].highValue && all[j].targetKind == primary.targetKind)
          rest.push_back(all[j]);
    }
  }
  // Stable presentation: by target, then by what triggers it.
  std::sort(ordered_.begin(), ordered_.end(),
            [](const MidiBinding& a, const MidiBinding& b) {
              if (a.targetKind != b.targetKind)
                return static_cast<int>(a.targetKind) < static_cast<int>(b.targetKind);
              if (a.targetId != b.targetId) return a.targetId < b.targetId;
              if (a.source.kind != b.source.kind)
                return static_cast<int>(a.source.kind) < static_cast<int>(b.source.kind);
              if (a.source.channel != b.source.channel)
                return a.source.channel < b.source.channel;
              if (a.source.number != b.source.number) return a.source.number < b.source.number;
              if (a.source.deviceId != b.source.deviceId) return a.source.deviceId < b.source.deviceId;
              if (a.highValue != b.highValue) return a.highValue < b.highValue;
              return a.bit < b.bit;
            });
}

void MidiMap::bindFrom(const MidiMap& other, MidiBinding binding) {
  if (binding.source.deviceId != MidiDeviceMap::kAnyDevice)
    binding.source.deviceId = devices_.idFor(other.devices().nameFor(binding.source.deviceId),
                                             other.devices().identifierFor(binding.source.deviceId));
  if (binding.alongside)
    bindAlongside(binding);
  else
    addRow(binding);
}

bool MidiMap::isCross(const MidiBinding& binding) const {
  const auto cross = crossDrives_.find(binding.source);
  if (cross == crossDrives_.end()) return false;
  for (const auto& b : cross->second)
    if (b.targetKind == binding.targetKind && b.targetId == binding.targetId) return true;
  return false;
}

void MidiMap::bind(const MidiBinding& binding) {
  // On another value of a controller it answers already, it moves there.
  if (binding.exactValues)
    removeBindings([&](const MidiBinding& b) {
      return b.source == binding.source && b.targetKind == binding.targetKind && b.targetId == binding.targetId &&
             !sameMessage(b, binding);
    });
  addRow(binding);
}

void MidiMap::addRow(const MidiBinding& binding) {
  if (binding.source.kind == MidiSourceKind::None) return;
  if (binding.targetKind == MidiTargetKind::None) return;
  // One source drives one target: re-learning a control moves it rather than
  // stacking a second meaning onto the same button. Except a controller
  // learned for another continuous control: it drives both (#90, one pedal
  // for two swell boxes). Clear mapping on either one to part them.
  //
  // And a control learned for a second manual on a keyboard: one spare stop
  // that steps the keyboard through several manuals (#90, a Johannus whose
  // spare tab moves the lower keyboard between Great and Choir).
  //
  // And a button learned for a second stop or coupler: one tab that draws
  // two stops together (#551).
  //
  // And a piston learned for a second divisional, or a second division's
  // cancel: one console piston that sets several manuals at once (#637).
  const bool shares = joinsKind(binding.targetKind);
  // On a controller with a value for each control (#923), only the control on
  // the same value gives way: a piston on value 50 leaves the forty tabs on
  // values 1 to 40 where they are.
  if (binding.exactValues)
    removeBindings([&](const MidiBinding& b) {
      return b.source == binding.source && sameMessage(b, binding) &&
             !(b.targetKind == binding.targetKind && (shares || b.targetId == binding.targetId));
    });
  const auto existing = bySource_.find(binding.source);
  // The same target learned again: its binding changes, and whatever else
  // the message works keeps working. On another value of the controller it is
  // a second button for it.
  const auto same = [&](const MidiBinding& b) {
    return b.targetKind == binding.targetKind && b.targetId == binding.targetId && sameMessage(b, binding);
  };
  if (existing != bySource_.end() && same(existing->second)) {
    existing->second = binding;
    rebuildOrdered();
    return;
  }
  // And pistons on one controller, a value each: value 1 the first general,
  // value 2 the second, as a notation program sends them (#1214).
  const bool byValue = binding.exactValues && isValuePiston(binding.targetKind) && existing != bySource_.end() &&
                       existing->second.exactValues && isValuePiston(existing->second.targetKind);
  const auto joinIn = [&](std::vector<MidiBinding>& more) {
    more.erase(std::remove_if(more.begin(), more.end(), same), more.end());
    more.push_back(binding);
    rebuildOrdered();
  };
  // A divisional piston on a value another division's piston has joins it:
  // the one message presses both, as a piston on a plain message does (#637).
  // Any other piston has taken the value over above.
  if (byValue) return joinIn(alsoDrives_[binding.source]);
  if (shares && existing != bySource_.end() && existing->second.targetKind == binding.targetKind)
    return joinIn(alsoDrives_[binding.source]);
  // Beside controls of other kinds, each on values of its own.
  if (binding.exactValues && existing != bySource_.end()) return joinIn(crossDrives_[binding.source]);
  alsoDrives_.erase(binding.source);
  crossDrives_.erase(binding.source);
  bySource_[binding.source] = binding;
  rebuildOrdered();
}

bool MidiMap::sameMessage(const MidiBinding& a, const MidiBinding& b) {
  return !a.exactValues || !b.exactValues || a.highValue == b.highValue;
}

bool MidiMap::joinsKind(MidiTargetKind k) {
  return isContinuousTarget(k) || k == MidiTargetKind::RouteKeyboard || k == MidiTargetKind::Switch ||
         k == MidiTargetKind::PlayerDivisional || k == MidiTargetKind::PlayerDivisionalCancel;
}

std::vector<MidiBinding> MidiMap::displacedBy(const MidiBinding& binding) const {
  std::vector<MidiBinding> out;
  const auto existing = bySource_.find(binding.source);
  if (existing == bySource_.end()) return out;
  const MidiBinding& first = existing->second;
  const auto same = [&](const MidiBinding& b) {
    return b.targetKind == binding.targetKind && b.targetId == binding.targetId;
  };
  if (!binding.exactValues && same(first)) return out;
  // Already beside it (#1654).
  if (const auto cross = crossDrives_.find(binding.source); cross != crossDrives_.end() && !binding.exactValues)
    if (std::any_of(cross->second.begin(), cross->second.end(), same)) return out;
  // Joined, as bind() joins them: two stops, two shoes, two divisionals.
  if (joinsKind(binding.targetKind) && first.targetKind == binding.targetKind && !binding.exactValues) return out;
  const auto gives = [&](const MidiBinding& b) {
    if (same(b) || !sameMessage(b, binding)) return false;
    if (!binding.exactValues) return true;
    // On a value of its own it joins those of its kind, and a piston takes the
    // value from a piston with no question.
    if (b.targetKind == binding.targetKind && joinsKind(b.targetKind)) return false;
    return !(b.exactValues && isValuePiston(b.targetKind) && isValuePiston(binding.targetKind));
  };
  if (gives(first)) out.push_back(first);
  for (const auto* list : {&alsoDrives_, &crossDrives_})
    if (const auto more = list->find(binding.source); more != list->end())
      for (const auto& b : more->second)
        if (gives(b)) out.push_back(b);
  return out;
}

void MidiMap::bindAlongside(const MidiBinding& learned) {
  if (learned.source.kind == MidiSourceKind::None || learned.targetKind == MidiTargetKind::None) return;
  MidiBinding binding = learned;
  binding.alongside = true;
  if (displacedBy(binding).empty()) {
    addRow(binding);
    return;
  }
  auto& list = crossDrives_[binding.source];
  if (std::count_if(list.begin(), list.end(), [&](const MidiBinding& b) { return sameMessage(b, binding); }) >=
      kMaxCross)
    return;
  list.erase(std::remove_if(list.begin(), list.end(),
                            [&](const MidiBinding& b) {
                              return b.targetKind == binding.targetKind && b.targetId == binding.targetId;
                            }),
             list.end());
  list.push_back(binding);
  rebuildOrdered();
}

void MidiMap::promoteCross(const MidiSource& source) {
  if (bySource_.count(source) != 0) return;
  const auto cross = crossDrives_.find(source);
  if (cross == crossDrives_.end() || cross->second.empty()) return;
  bySource_[source] = cross->second.front();
  // The message's first control now: saved without "also".
  bySource_[source].alongside = false;
  cross->second.erase(cross->second.begin());
  if (cross->second.empty()) crossDrives_.erase(cross);
}

void MidiMap::removeBindings(const std::function<bool(const MidiBinding&)>& pick) {
  for (auto it = bySource_.begin(); it != bySource_.end();)
    it = pick(it->second) ? bySource_.erase(it) : std::next(it);
  for (auto it = alsoDrives_.begin(); it != alsoDrives_.end();) {
    auto& more = it->second;
    more.erase(std::remove_if(more.begin(), more.end(), pick), more.end());
    // The first binding of a shared message gone, the next takes its place:
    // the others it shared with are found through it.
    if (!more.empty() && bySource_.find(it->first) == bySource_.end()) {
      bySource_[it->first] = more.front();
      more.erase(more.begin());
    }
    it = more.empty() ? alsoDrives_.erase(it) : std::next(it);
  }
  std::vector<MidiSource> sources;
  for (auto it = crossDrives_.begin(); it != crossDrives_.end();) {
    auto& more = it->second;
    more.erase(std::remove_if(more.begin(), more.end(), pick), more.end());
    sources.push_back(it->first);
    it = more.empty() ? crossDrives_.erase(it) : std::next(it);
  }
  for (const auto& src : sources) promoteCross(src);
  rebuildOrdered();
}

bool MidiMap::replace(const MidiBinding& binding) {
  const auto it = bySource_.find(binding.source);
  if (it != bySource_.end() && it->second.targetKind == binding.targetKind &&
      it->second.targetId == binding.targetId) {
    it->second = binding;
    rebuildOrdered();
    return true;
  }
  const auto more = alsoDrives_.find(binding.source);
  if (more != alsoDrives_.end())
    for (auto& b : more->second)
      if (b.targetKind == binding.targetKind && b.targetId == binding.targetId) {
        b = binding;
        rebuildOrdered();
        return true;
      }
  if (const auto cross = crossDrives_.find(binding.source); cross != crossDrives_.end())
    for (auto& b : cross->second)
      if (b.targetKind == binding.targetKind && b.targetId == binding.targetId) {
        b = binding;
        rebuildOrdered();
        return true;
      }
  return false;
}

void MidiMap::unbindOne(const MidiSource& source, MidiTargetKind kind, Id targetId) {
  // A control of another kind on the same message (#1654).
  if (const auto cross = crossDrives_.find(source); cross != crossDrives_.end()) {
    auto& list = cross->second;
    const auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const MidiBinding& b) { return b.targetKind == kind && b.targetId == targetId; }),
               list.end());
    const bool changed = list.size() != before;
    if (list.empty()) crossDrives_.erase(cross);
    if (changed) {
      rebuildOrdered();
      return;
    }
  }
  const auto it = bySource_.find(source);
  if (it == bySource_.end()) return;
  auto more = alsoDrives_.find(source);
  if (it->second.targetKind == kind && it->second.targetId == targetId) {
    // The next one on the same message takes its place.
    if (more != alsoDrives_.end() && !more->second.empty()) {
      it->second = more->second.front();
      more->second.erase(more->second.begin());
      if (more->second.empty()) alsoDrives_.erase(more);
    } else {
      bySource_.erase(it);
      promoteCross(source);
    }
    rebuildOrdered();
    return;
  }
  if (more == alsoDrives_.end()) return;
  auto& list = more->second;
  const auto before = list.size();
  list.erase(std::remove_if(list.begin(), list.end(),
                            [&](const MidiBinding& b) { return b.targetKind == kind && b.targetId == targetId; }),
             list.end());
  const bool changed = list.size() != before;
  if (list.empty()) alsoDrives_.erase(more);
  if (changed) rebuildOrdered();
}

void MidiMap::unbindTarget(MidiTargetKind kind, Id targetId) {
  bool changed = false;
  for (auto& [src, more] : alsoDrives_) {
    (void)src;
    const auto before = more.size();
    more.erase(std::remove_if(more.begin(), more.end(),
                              [&](const MidiBinding& b) { return b.targetKind == kind && b.targetId == targetId; }),
               more.end());
    changed = changed || more.size() != before;
  }
  for (auto it = bySource_.begin(); it != bySource_.end();) {
    if (it->second.targetKind == kind && it->second.targetId == targetId) {
      // A controller that also drives other controls keeps driving them.
      const auto more = alsoDrives_.find(it->first);
      if (more != alsoDrives_.end() && !more->second.empty()) {
        it->second = more->second.front();
        more->second.erase(more->second.begin());
        ++it;
      } else {
        it = bySource_.erase(it);
      }
      changed = true;
    } else {
      ++it;
    }
  }
  for (auto it = alsoDrives_.begin(); it != alsoDrives_.end();)
    it = it->second.empty() ? alsoDrives_.erase(it) : std::next(it);
  // The controls of other kinds on the same messages (#1654): the target
  // leaves them, and a message it left with nothing passes to the next.
  std::vector<MidiSource> crossSources;
  for (auto& [src, list] : crossDrives_) {
    const auto before = list.size();
    list.erase(std::remove_if(list.begin(), list.end(),
                              [&](const MidiBinding& b) { return b.targetKind == kind && b.targetId == targetId; }),
               list.end());
    changed = changed || list.size() != before;
    crossSources.push_back(src);
  }
  for (const auto& src : crossSources) promoteCross(src);
  for (auto it = crossDrives_.begin(); it != crossDrives_.end();)
    it = it->second.empty() ? crossDrives_.erase(it) : std::next(it);
  if (changed) rebuildOrdered();
}

const MidiBinding* MidiMap::bindingFor(MidiTargetKind kind, Id targetId) const {
  for (const auto& b : ordered_)
    if (b.targetKind == kind && b.targetId == targetId) return &b;
  return nullptr;
}

MidiMap::SourceIt MidiMap::findBinding(const MidiSource& source) const {
  // Most specific first. A mapping that names a device and a channel beats one
  // that names only a device, which beats one that names neither — so a player
  // can map their whole rig loosely and then pin one keyboard exactly, without
  // the loose mapping swallowing it.
  auto it = bySource_.end();
  // A plugin's host names no device: a mapping that names one answers it
  // too.
  const bool loose = hostOnly_ && source.deviceId == MidiDeviceMap::kAnyDevice;
  const auto find = [&](const MidiSource& probe) {
    auto found = bySource_.find(probe);
    if (found == bySource_.end() && loose)
      if (const auto named = byAnyDevice_.find(probe); named != byAnyDevice_.end())
        found = bySource_.find(named->second);
    return found;
  };
  // The exclusive input is matched only by mappings that name it.
  const int steps = exclusiveDevice_ != 0 && source.deviceId == exclusiveDevice_ ? 2 : 4;
  for (int step = 0; step < steps && it == bySource_.end(); ++step) {
    MidiSource probe = source;
    if (step & 1) probe.channel = 0;
    if (step & 2) probe.deviceId = MidiDeviceMap::kAnyDevice;
    it = find(probe);
  }
  // Then any note, last: a mapping for one note beats one for every note.
  if (it == bySource_.end() && source.kind == MidiSourceKind::Note)
    for (int step = 0; step < steps && it == bySource_.end(); ++step) {
      MidiSource probe = source;
      probe.number = kAnyNote;
      if (step & 1) probe.channel = 0;
      if (step & 2) probe.deviceId = MidiDeviceMap::kAnyDevice;
      it = find(probe);
    }
  // A program in a bank, by its number alone, when nothing names its bank: a
  // piston learned on a program before banks were read still answers it.
  if (it == bySource_.end() && source.kind == MidiSourceKind::ProgramChange && source.number > 127)
    for (int step = 0; step < steps && it == bySource_.end(); ++step) {
      MidiSource probe = source;
      probe.number = programPart(source.number);
      if (step & 1) probe.channel = 0;
      if (step & 2) probe.deviceId = MidiDeviceMap::kAnyDevice;
      it = find(probe);
    }
  // And a program range, last: a piston on one program beats a shoe moved by
  // all of them (#925).
  if (it == bySource_.end() && source.kind == MidiSourceKind::ProgramChange)
    for (int step = 0; step < steps && it == bySource_.end(); ++step) {
      MidiSource probe = source;
      probe.number = kProgramRange;
      if (step & 1) probe.channel = 0;
      if (step & 2) probe.deviceId = MidiDeviceMap::kAnyDevice;
      it = find(probe);
    }
  return it;
}

namespace {

// Switches, and what is drawn and cancelled as a switch is.
bool worksAsSwitch(MidiTargetKind k) {
  return k == MidiTargetKind::Switch || k == MidiTargetKind::Setter ||
         k == MidiTargetKind::PedalCombinationsCoupled || k == MidiTargetKind::MetronomeOn ||
         k == MidiTargetKind::ScopeShow || k == MidiTargetKind::ScopeSet;
}

// A control that goes where its contact goes, on the press and the release
// both: no message of it is chatter, or it could end up the other way round.
bool followsContact(const MidiBinding& b) {
  return (b.trigger == MidiTrigger::Momentary && worksAsSwitch(b.targetKind)) || b.bit >= 0 ||
         b.targetKind == MidiTargetKind::QuitProgram || b.targetKind == MidiTargetKind::PowerOffComputer ||
         b.targetKind == MidiTargetKind::Keyboard || MidiMap::isContinuousTarget(b.targetKind);
}

// A tab whose message going off counts as its message going on does.
bool countsBothWays(const MidiBinding& b) {
  return b.trigger == MidiTrigger::ToggleBoth ||
         (b.trigger == MidiTrigger::Toggle && b.targetKind == MidiTargetKind::RouteKeyboard);
}

// Whether the value is a press of this control.
bool presses(const MidiBinding& b, int value) {
  if (b.exactValues) return value == b.highValue;
  return countsBothWays(b) || (worksAsSwitch(b.targetKind) ? b.isOn(value) : b.fires(value));
}

} // namespace

bool MidiMap::chatters(const MidiSource& key, const MidiBinding& first, int value, double timeMs) const {
  // The longest time among the controls the message works: the contact is one.
  int ms = 0;
  bool press = false, byValue = false;
  const auto look = [&](const MidiBinding& b) {
    if (followsContact(b) || (b.exactValues && b.highValue != value)) return;
    ms = std::max(ms, b.debounceMs);
    press = press || presses(b, value);
    byValue = byValue || b.exactValues;
  };
  look(first);
  for (const auto* list : {&alsoDrives_, &crossDrives_})
    if (const auto more = list->find(key); more != list->end())
      for (const auto& b : more->second) look(b);
  if (ms <= 0 || !press) return false;
  // Its clock, or the one that has stood longest.
  const int clockValue = byValue ? value : -1;
  PressClock* clock = &pressClocks_.front();
  for (auto& c : pressClocks_) {
    if (c.source == key && c.value == clockValue) {
      if (const double since = timeMs - c.lastMs; since >= 0.0 && since < ms) return true;
      c.lastMs = timeMs;
      return false;
    }
    if (c.source.kind == MidiSourceKind::None) c.lastMs = -1.0;
    if (c.lastMs < clock->lastMs) clock = &c;
  }
  *clock = {key, clockValue, timeMs};
  return false;
}

MidiAction MidiMap::actionFor(const MidiSource& source, int value, double timeMs, int from) const {
  const auto it = findBinding(source);
  if (it == bySource_.end()) return {};
  const MidiBinding& first = it->second;
  const bool chatter = timeMs >= 0.0 && chatters(it->first, first, value, timeMs);
  MidiAction action = bindingAction(it->first, first, source, value, true, from, chatter);
  action.chatter = chatter;
  // The message is its mapping's whether or not it asks for something now. A
  // value no control of the controller has is not.
  action.taken = !first.exactValues && first.targetKind != MidiTargetKind::Keyboard &&
                 first.targetKind != MidiTargetKind::ConsoleDisplay;
  return action;
}

bool MidiMap::movesControl(const MidiSource& source) const {
  const auto it = findBinding(source);
  return it != bySource_.end() && isContinuousTarget(it->second.targetKind);
}

int MidiMap::crossActions(const MidiSource& source, int value, MidiAction* out, int max, int from,
                          bool chatter) const {
  if (crossDrives_.empty() || max <= 0) return 0;
  const auto it = findBinding(source);
  if (it == bySource_.end()) return 0;
  const auto cross = crossDrives_.find(it->first);
  if (cross == crossDrives_.end()) return 0;
  int n = 0;
  for (const auto& b : cross->second) {
    if (n >= max) break;
    if (const MidiAction action = bindingAction(it->first, b, source, value, false, from, chatter); action.valid())
      out[n++] = action;
  }
  return n;
}

MidiAction MidiMap::bindingAction(const MidiSource& key, const MidiBinding& b, const MidiSource& source, int value,
                                  bool primary, int from, bool chatter) const {
  // The further controls of the same kind ride on the message's first one;
  // a control of another kind beside it (#1654) acts alone.
  const auto noMore = alsoDrives_.end();

  // Contact chatter: a second press within the message's debounce time is
  // dropped, with everything the message works. A held switch and a shoe
  // follow every message, so they are left alone.
  if (chatter && !followsContact(b)) return {};
  // Past its press already, a pedal on its way is the same press.
  const bool pressed = b.fires(value) && !(from >= 0 && b.fires(from));

  // Pistons on one controller, a value each: the piston whose value arrived
  // fires, once, and every other value is nothing to them.
  if (b.exactValues && isValuePiston(b.targetKind)) {
    const MidiBinding* fired = b.highValue == value ? &b : nullptr;
    if (fired == nullptr)
      if (const auto more = (primary ? alsoDrives_.find(key) : noMore); more != noMore)
        for (const auto& other : more->second)
          if (other.exactValues && other.highValue == value) {
            fired = &other;
            break;
          }
    if (fired == nullptr) return {};
    MidiAction action;
    action.kind = fired->targetKind;
    action.targetId = fired->targetId;
    // The divisions that share this value press with it.
    if (isDivisionalPiston(fired->targetKind))
      if (const auto shared = valueShares_.find(key); shared != valueShares_.end())
        if (const auto rest = shared->second.find(value); rest != shared->second.end() && !rest->second.empty())
          action.alsoDrives = &rest->second;
    return action;
  }

  MidiAction action;
  action.kind = b.targetKind;
  action.targetId = b.targetId;

  switch (b.targetKind) {
    // The setter is held or toggled exactly like a drawstop. Its latch is
    // kept under an id no switch can have.
    case MidiTargetKind::Setter:
    case MidiTargetKind::PedalCombinationsCoupled:
    case MidiTargetKind::MetronomeOn:
    case MidiTargetKind::ScopeShow:
    case MidiTargetKind::ScopeSet:
      return switchAction(b, value, from);
    case MidiTargetKind::Switch: {
      // Each further switch on this message has its own trigger, so a
      // release this one ignores may still be one another acts on.
      MidiAction own = switchAction(b, value, from);
      const auto more = (primary ? alsoDrives_.find(key) : noMore);
      if (more == noMore) return own;
      own.alsoDrives = &more->second;
      if (!own.valid()) {
        own.kind = b.targetKind;
        own.targetId = b.targetId;
        own.idle = true;
      }
      return own;
    }
    case MidiTargetKind::RankLevel:
    case MidiTargetKind::DivisionLevel:
    case MidiTargetKind::PairLevel:
    case MidiTargetKind::GroupLevel:
    case MidiTargetKind::MixLevel:
    case MidiTargetKind::ReverbWet:
    case MidiTargetKind::MasterVolume:
    case MidiTargetKind::ContinuousControl: {
      // A note sets a control by its velocity as it is struck (#199: the
      // swell written into a sequencer's part as note velocities). Its
      // note-off carries velocity 0 and would shut the swell after every
      // note, so it does nothing.
      if (b.source.kind == MidiSourceKind::Note && value <= 0) {
        action.kind = MidiTargetKind::None;
        return action;
      }
      // Across the binding's own window, so a shoe that only travels 20..100
      // still reaches both ends of the swell.
      // A program range gives -1 for a program outside it, and the control
      // stays where it is; another control on the same programs may still
      // take it.
      if (b.trigger == MidiTrigger::Relative) {
        action.relative = true;
        action.delta = value < 64 ? value : value - 128;
        action.value = 0;
        return action;
      }
      action.value = controlValue(b, source, value);
      if (const auto more = (primary ? alsoDrives_.find(key) : noMore); more != noMore)
        action.alsoDrives = &more->second;
      if (action.value < 0 && action.alsoDrives == nullptr) return {};
      break;
    }
    case MidiTargetKind::Keyboard:
      action.value = value;
      break;
    case MidiTargetKind::RouteKeyboard:
      // Every manual this control is learned for, to step through.
      if (const auto more = (primary ? alsoDrives_.find(key) : noMore); more != noMore)
        action.alsoDrives = &more->second;
      // A piston fires on the press. A drawstop or tab used for this sends
      // one message going on and another going off, and each is a press.
      if (countsBothWays(b) ? from >= 0 && b.fires(from) == b.fires(value) : !pressed)
        action.kind = MidiTargetKind::None;
      break;
    case MidiTargetKind::StepperNext:
    case MidiTargetKind::StepperPrev:
    case MidiTargetKind::StepperFirst:
    case MidiTargetKind::StepperOff:
    case MidiTargetKind::StepperLast:
    case MidiTargetKind::DivisionalLevelUp:
    case MidiTargetKind::DivisionalLevelDown:
    case MidiTargetKind::StepperForward10:
    case MidiTargetKind::StepperBack10:
    case MidiTargetKind::StepperDigit:
    case MidiTargetKind::StepperHundred:
    case MidiTargetKind::StepperForward100:
    case MidiTargetKind::StepperBack100:
    case MidiTargetKind::StepperCurrent:
    case MidiTargetKind::CrescendoUp:
    case MidiTargetKind::CrescendoDown:
    case MidiTargetKind::ConsoleNextPage:
    case MidiTargetKind::ConsolePrevPage:
    case MidiTargetKind::ConsoleNextLayout:
    case MidiTargetKind::ConsoleToggleStopList:
    case MidiTargetKind::ConsoleToggleKeyboard:
    case MidiTargetKind::ConsoleToggleCombinations:
    case MidiTargetKind::TransposeUp:
    case MidiTargetKind::TransposeDown:
    case MidiTargetKind::TemperamentNext:
    case MidiTargetKind::TemperamentPrev:
    case MidiTargetKind::PlayerGeneral:
    case MidiTargetKind::PlayerReversible:
    case MidiTargetKind::PlayerScoped:
    case MidiTargetKind::PlayerGeneralCancel:
    case MidiTargetKind::VoicingEqPreset:
    case MidiTargetKind::VoicingEqPresetNext:
    case MidiTargetKind::VoicingEqPresetPrev:
    case MidiTargetKind::Temperament:
    case MidiTargetKind::ScorePageForward:
    case MidiTargetKind::ScorePageBack:
    case MidiTargetKind::ScoreCommand:
    case MidiTargetKind::RecorderRecord:
    case MidiTargetKind::RecorderPlay:
    case MidiTargetKind::VoicingLevelDown:
    case MidiTargetKind::VoicingLevelUp:
    case MidiTargetKind::VoicingTuneDown:
    case MidiTargetKind::VoicingTuneUp:
    case MidiTargetKind::StripMute:
    case MidiTargetKind::StripSolo:
    case MidiTargetKind::MetronomeTempo:
    case MidiTargetKind::MetronomeBeats:
    case MidiTargetKind::PitchStep:
    case MidiTargetKind::Panic:
    case MidiTargetKind::VolumeUp:
    case MidiTargetKind::VolumeDown:
      // These fire on the press. Acting on the release too would move two
      // frames, or turn a page and turn it straight back -- exactly the
      // failure an organist would notice mid-piece and could not explain.
      if (!pressed) action.kind = MidiTargetKind::None;
      break;
    case MidiTargetKind::StepperFrame:
      if (!pressed) action.kind = MidiTargetKind::None;
      // The program's number is the frame's as shown, from 000; the ones past
      // the last frame are nothing to it.
      if (isFrameByProgram(b.targetKind, b.targetId)) {
        if (source.number < 0 || source.number > kLastShownFrame) return {};
        action.targetId = source.number + 1;
      }
      break;
    case MidiTargetKind::PlayerDivisional:
    case MidiTargetKind::PlayerDivisionalCancel:
      // On the press, with every other division's piston it is learned for.
      if (const auto more = (primary ? alsoDrives_.find(key) : noMore); more != noMore)
        action.alsoDrives = &more->second;
      if (!pressed) action.kind = MidiTargetKind::None;
      break;
    case MidiTargetKind::QuitProgram:
    case MidiTargetKind::PowerOffComputer:
      // The press and the release both: how long it is held is the point.
      action.engage = b.isOn(value);
      if (from >= 0 && b.isOn(from) == action.engage) action.kind = MidiTargetKind::None;
      break;
    case MidiTargetKind::ConsoleDisplay:  // sent only; nothing is received for it
    case MidiTargetKind::None:
      break;
  }
  return action;
}

std::vector<MidiBinding> MidiMap::bindingsForButton(const MidiBinding& base, const MidiSource& press) {
  MidiBinding b = base;
  b.source = press;
  b.trigger = MidiTrigger::Toggle;
  b.latching = true;
  return {b};
}

std::vector<MidiBinding> MidiMap::bindingsForOnOff(const MidiBinding& base, const MidiSource& on,
                                                   int onValue, const MidiSource& off, int offValue) {
  MidiBinding b = base;
  b.source = on;
  if (on == off) {
    // A controller at two values: on at the one, off at the other, in
    // whichever direction the console sends them (#922).
    if (on.kind == MidiSourceKind::ControlChange) {
      b.lowValue = offValue;
      b.highValue = onValue;
      b.trigger = MidiTrigger::Momentary;
    } else if (on.kind == MidiSourceKind::Note) {
      // A key pressed for on and let go for off.
      b.trigger = MidiTrigger::Momentary;
    } else {
      // A program or a system exclusive message sent for on and again for off.
      b.trigger = MidiTrigger::Toggle;
    }
    return {b};
  }
  // A controller whose press is a low value counts it as on the other way
  // round, so a cancel sent as 0 still cancels.
  const auto pressAt = [](MidiBinding& row, int v) {
    if (row.source.kind == MidiSourceKind::ControlChange && v < 64) {
      row.lowValue = 127;
      row.highValue = 0;
    }
  };
  b.trigger = MidiTrigger::EngageOnly;
  pressAt(b, onValue);
  MidiBinding cancel = base;
  cancel.source = off;
  cancel.trigger = MidiTrigger::DisengageOnly;
  pressAt(cancel, offValue);
  return {b, cancel};
}

MidiAction MidiMap::switchAction(const MidiBinding& b, int value, int from, bool chatter) const {
  MidiAction action;
  if (chatter && !followsContact(b)) return action;
  action.kind = b.targetKind;
  action.targetId = b.targetId;
  // A console that sends 64 for a press, or whose button only travels part
  // of the range, still has to register.
  // A bitfield's switch follows its bit, whatever the other bits do.
  if (b.bit >= 0 && b.bit < 7) {
    action.engage = ((value >> b.bit) & 1) != 0;
    latchState_[b.targetId] = action.engage;
    return action;
  }
  const bool pressed = b.exactValues ? value == b.highValue : b.isOn(value);
  // On exact values, any value other than its own two is another switch's.
  if (b.exactValues && !pressed && value != b.lowValue) return {};
  // A pedal on its way that has not passed the middle: nothing has changed.
  const bool onItsWay = from >= 0 && !b.exactValues && b.isOn(from) == pressed;
  // A message that only ever engages, or only ever disengages. This is how
  // a console with separate "draw" and "cancel" messages per stop is
  // mapped, and it cannot be expressed by toggling.
  if (b.trigger == MidiTrigger::EngageOnly || b.trigger == MidiTrigger::DisengageOnly) {
    if (!pressed) return {};  // nothing to do on release
    action.engage = b.trigger == MidiTrigger::EngageOnly;
    latchState_[b.targetId] = action.engage;
    return action;
  }
  // Both values a change: the on value, and the off value too.
  if (b.trigger == MidiTrigger::ToggleBoth) {
    // On the whole range a press is any value past the middle, as for the
    // other triggers: a key struck at 100 flipped it only coming up.
    const int lo = std::min(b.lowValue, b.highValue), hi = std::max(b.lowValue, b.highValue);
    const bool whole = b.lowValue == 0 && b.highValue == 127;
    const bool edge = b.exactValues ? value == b.highValue || value == b.lowValue
                                    : value >= hi || value <= lo || (whole && pressed);
    if (!edge || onItsWay) return {};
    bool& state = latchState_[b.targetId];
    state = !state;
    action.engage = state;
    action.toggled = true;
    return action;
  }
  if (b.trigger == MidiTrigger::Toggle) {
    // A latching control toggles on the press and ignores the release,
    // which is what a drawstop button on a console does.
    if (!pressed || onItsWay) return {};  // nothing to do on release
    bool& state = latchState_[b.targetId];
    state = !state;
    action.engage = state;
    action.toggled = true;
    return action;
  }
  // Momentary: held is on, released is off. This is a piston.
  action.engage = pressed;
  latchState_[b.targetId] = action.engage;
  return action;
}

// ------------------------------------------------------------------ learn

void MidiMap::beginLearnAs(MidiTargetKind kind, Id targetId,
                          MidiTrigger trigger) {
  beginLearn(kind, targetId, trigger == MidiTrigger::Toggle);
  learnTrigger_ = trigger;
}

std::vector<const MidiBinding*> MidiMap::bindingsFor(MidiTargetKind kind,
                                                     Id targetId) const {
  std::vector<const MidiBinding*> out;
  for (const auto& b : ordered_)
    if (b.targetKind == kind && b.targetId == targetId) out.push_back(&b);
  return out;
}

void MidiMap::beginLearn(MidiTargetKind kind, Id targetId, bool latching) {
  learnTrigger_ = latching ? MidiTrigger::Toggle : MidiTrigger::Momentary;
  learnKind_ = kind;
  learnTarget_ = targetId;
  learnLatching_ = latching;
}

void MidiMap::cancelLearn() {
  learnKind_ = MidiTargetKind::None;
  learnTarget_ = 0;
}

bool MidiMap::learnTakes(const MidiSource& source) const {
  if (learnKind_ == MidiTargetKind::None) return false;
  if (source.kind == MidiSourceKind::None) return false;
  // Program changes that name their frame: only one of those teaches it.
  if (isFrameByProgram(learnKind_, learnTarget_)) return source.kind == MidiSourceKind::ProgramChange;
  // A shoe or a level is moved by a controller. A key pressed while one is
  // armed is the player playing, not teaching: it plays, and the learn waits
  // for the pedal.
  return !isContinuousTarget(learnKind_) || source.kind == MidiSourceKind::ControlChange ||
         source.kind == MidiSourceKind::Rpn || source.kind == MidiSourceKind::Nrpn;
}

bool MidiMap::learnFrom(const MidiSource& source, bool alongside) {
  if (!learnTakes(source)) return false;

  // Learning normally replaces whatever that target had: a player re-touching
  // a stop and moving a different control means "use this one instead".
  //
  // Except for the one-directional behaviours. A console that sends one
  // message to draw a stop and a different one to cancel it needs BOTH
  // bindings on the same stop, so learning an "on only" leaves an existing
  // "off only" alone and vice versa — otherwise the second one you teach
  // erases the first and the stop can only ever move one way.
  const bool directional = learnTrigger_ == MidiTrigger::EngageOnly ||
                           learnTrigger_ == MidiTrigger::DisengageOnly;
  // A program button can have several: consoles carry two or more + and -
  // thumb pistons. Learning one more adds it; Clear removes them all.
  if (isConsoleTarget(learnKind_)) {
    // nothing to replace
  } else if (!directional) {
    unbindTarget(learnKind_, learnTarget_);
  } else {
    for (const MidiBinding* existing : bindingsFor(learnKind_, learnTarget_))
      if (existing->trigger == learnTrigger_ ||
          (existing->trigger != MidiTrigger::EngageOnly &&
           existing->trigger != MidiTrigger::DisengageOnly)) {
        const MidiSource was = existing->source;
        unbindOne(was, learnKind_, learnTarget_);
        break;
      }
  }

  MidiBinding b;
  b.source = source;
  b.targetKind = learnKind_;
  b.targetId = learnTarget_;
  b.trigger = learnTrigger_;
  b.latching = learnTrigger_ == MidiTrigger::Toggle;
  takeEveryProgram(b);
  if (alongside)
    bindAlongside(b);
  else
    bind(b);
  cancelLearn();
  return true;
}

std::vector<MidiBinding> MidiMap::learnDisplaces(const MidiSource& source) const {
  if (!learnTakes(source)) return {};
  MidiBinding b;
  b.source = source;
  b.targetKind = learnKind_;
  b.targetId = learnTarget_;
  b.trigger = learnTrigger_;
  takeEveryProgram(b);
  auto out = displacedBy(b);
  out.erase(std::remove_if(out.begin(), out.end(),
                           [&](const MidiBinding& o) { return o.targetKind == learnKind_ && o.targetId == learnTarget_; }),
            out.end());
  return out;
}

std::vector<MidiBinding> MidiMap::conflictsFor(MidiTargetKind kind, Id targetId,
                                               const std::vector<MidiBinding>& bindings) const {
  std::vector<MidiBinding> out;
  for (MidiBinding b : bindings) {
    if (b.source.kind == MidiSourceKind::None || b.alongside) continue;
    b.targetKind = kind;
    b.targetId = targetId;
    for (const auto& o : displacedBy(b)) {
      if (o.targetKind == kind && o.targetId == targetId) continue;
      const bool listed = std::any_of(out.begin(), out.end(), [&](const MidiBinding& x) {
        return x.source == o.source && x.targetKind == o.targetKind && x.targetId == o.targetId;
      });
      if (!listed) out.push_back(o);
    }
  }
  return out;
}

// ------------------------------------------------------- the MIDI window

void MidiMap::setBindingsFor(MidiTargetKind kind, Id targetId,
                             const std::vector<MidiBinding>& bindings) {
  unbindTarget(kind, targetId);
  for (MidiBinding b : bindings) {
    if (b.source.kind == MidiSourceKind::None) continue;
    b.targetKind = kind;
    b.targetId = targetId;
    b.latching = b.trigger == MidiTrigger::Toggle;
    if (b.alongside)
      bindAlongside(b);
    else
      addRow(b);
  }
}

std::vector<MidiSend> MidiMap::sendsFor(MidiTargetKind kind, Id targetId) const {
  std::vector<MidiSend> out;
  for (const auto& s : sends_)
    if (s.targetKind == kind && s.targetId == targetId) out.push_back(s);
  return out;
}

bool MidiMap::hasSends(MidiTargetKind kind, Id targetId) const {
  for (const auto& s : sends_)
    if (s.targetKind == kind && s.targetId == targetId) return true;
  return false;
}

void MidiMap::setSendsFor(MidiTargetKind kind, Id targetId,
                          const std::vector<MidiSend>& sends) {
  changed();
  sends_.erase(std::remove_if(sends_.begin(), sends_.end(),
                              [&](const MidiSend& s) {
                                return s.targetKind == kind && s.targetId == targetId;
                              }),
               sends_.end());
  for (MidiSend s : sends) {
    if (s.kind == MidiSourceKind::None) continue;
    s.targetKind = kind;
    s.targetId = targetId;
    sends_.push_back(s);
  }
}

namespace {

uint8_t clamp7(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 127 ? 127 : v)); }
uint8_t channelBits(int channel) {
  return static_cast<uint8_t>((channel < 1 ? 1 : (channel > 16 ? 16 : channel)) - 1);
}

bool message(MidiSourceKind kind, int channel, int number, int value, RawMidi& out) {
  const uint8_t ch = channelBits(channel);
  switch (kind) {
    case MidiSourceKind::Note:
      // A note-on at velocity 0 is the usual "lamp off": consoles that use
      // the velocity for a colour or a brightness read it the same way.
      out = {{static_cast<uint8_t>(0x90 | ch), clamp7(number), clamp7(value)}, 3};
      return true;
    case MidiSourceKind::ControlChange:
      out = {{static_cast<uint8_t>(0xB0 | ch), clamp7(number), clamp7(value)}, 3};
      return true;
    case MidiSourceKind::ProgramChange:
      out = {{static_cast<uint8_t>(0xC0 | ch), clamp7(value), 0}, 2};
      return true;
    case MidiSourceKind::SysEx:  // received only; nothing is sent this way
    case MidiSourceKind::Rpn:    // a send sets these through its parameter
    case MidiSourceKind::Nrpn:
    case MidiSourceKind::None:
      break;
  }
  return false;
}

} // namespace

MidiSend MidiMap::sendForOnOff(MidiTargetKind kind, Id targetId, const MidiSource& on, int onValue,
                               const MidiSource& off, int offValue) {
  MidiSend s;
  s.targetKind = kind;
  s.targetId = targetId;
  // A message heard on any channel goes back on channel 1.
  const auto channelOf = [](const MidiSource& m) { return m.channel >= 1 && m.channel <= 16 ? m.channel : 1; };
  const bool oneMessage = on.kind == off.kind && channelOf(on) == channelOf(off) && on.number == off.number &&
                          on.kind != MidiSourceKind::ProgramChange;
  if (oneMessage && (on.kind == MidiSourceKind::Note || on.kind == MidiSourceKind::ControlChange)) {
    s.kind = on.kind;
    s.channel = channelOf(on);
    s.number = on.number;
    s.high = onValue;
    s.low = offValue;
    return s;
  }
  // Two messages, or a program change: each sent whole, as a hex send.
  const auto bytes = [&](const MidiSource& m, int value) {
    std::vector<uint8_t> out;
    RawMidi raw;
    const int v = m.kind == MidiSourceKind::ProgramChange ? m.number : value;
    if (message(m.kind, channelOf(m), m.number, v, raw))
      for (int i = 0; i < raw.size; ++i) out.push_back(raw.bytes[i]);
    return out;
  };
  s.kind = MidiSourceKind::SysEx;
  s.channel = channelOf(on);
  s.sysExOn = bytes(on, onValue);
  s.sysExOff = bytes(off, offValue);
  return s;
}

size_t midiMessageLength(const std::vector<uint8_t>& bytes, size_t at) {
  if (at >= bytes.size() || bytes[at] < 0x80) return 0;
  const uint8_t status = bytes[at];
  size_t data;
  if (status == 0xF0) {
    for (size_t i = at + 1; i < bytes.size(); ++i) {
      if (bytes[i] == 0xF7) return i - at + 1;
      if (bytes[i] >= 0x80) return 0;
    }
    return 0;
  } else if (status >= 0xF0) {
    return 0;  // the system common and real-time messages are not sent from here
  } else if ((status & 0xF0) == 0xC0 || (status & 0xF0) == 0xD0) {
    data = 1;
  } else {
    data = 2;
  }
  if (at + data >= bytes.size()) return 0;
  for (size_t i = 1; i <= data; ++i)
    if (bytes[at + i] >= 0x80) return 0;
  return data + 1;
}

bool parseMidiText(const std::string& text, std::vector<uint8_t>& out) {
  std::vector<uint8_t> bytes;
  int high = -1;  // the first digit of a byte, waiting for its second
  for (char c : text) {
    if (c == ' ' || c == ',' || c == '\t') {
      if (high >= 0) return false;  // a byte is two digits
      continue;
    }
    const int d = hexDigit(c);
    if (d < 0) return false;
    if (high < 0) {
      high = d;
    } else {
      bytes.push_back(static_cast<uint8_t>(high * 16 + d));
      high = -1;
    }
  }
  if (high >= 0) return false;
  for (size_t at = 0; at < bytes.size();) {
    const size_t n = midiMessageLength(bytes, at);
    if (n == 0) return false;
    at += n;
  }
  out = std::move(bytes);
  return true;
}

std::string midiText(const std::vector<uint8_t>& bytes) {
  static const char* kHex = "0123456789ABCDEF";
  std::string s;
  size_t next = 0;  // where the next message starts
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i == next && i > 0) s += ", ";
    else if (i > 0) s += ' ';
    if (i == next) {
      const size_t n = midiMessageLength(bytes, i);
      next = i + (n > 0 ? n : bytes.size());
    }
    s += kHex[bytes[i] >> 4];
    s += kHex[bytes[i] & 15];
  }
  return s;
}

std::string programText(int number) {
  std::string text = std::to_string(programPart(number) + 1);
  if (number > 127) text += " bank " + std::to_string(programBank(number));
  return text;
}

namespace {
std::atomic<bool> g_newKeyboardsIgnoreVelocity{true};
}  // namespace

bool newKeyboardsIgnoreVelocity() { return g_newKeyboardsIgnoreVelocity.load(std::memory_order_relaxed); }

void setNewKeyboardsIgnoreVelocity(bool on) { g_newKeyboardsIgnoreVelocity.store(on, std::memory_order_relaxed); }

int parseProgramText(const std::string& text) {
  int program = 0, bank = 0;
  char rest = 0;
  const int n = std::sscanf(text.c_str(), " %d bank %d %c", &program, &bank, &rest);
  if (n < 1 || n > 2 || program < 1 || program > 128 || bank < 0 || bank > 16383) return -1;
  if (n == 1) {
    // A program alone, or text after it that is not a bank.
    char after = 0;
    if (std::sscanf(text.c_str(), " %d %c", &program, &after) == 2) return -1;
  }
  return bankedProgram(bank / 128, bank % 128, program - 1);
}

bool MidiMap::switchMessage(const MidiSend& s, bool on, RawMidi& out) {
  // A program change is a button that says which program: one when on, and
  // another when off if one is set (#485).
  if (s.kind == MidiSourceKind::ProgramChange) {
    if (on) return message(s.kind, s.channel, 0, s.number, out);
    return s.offProgram >= 0 && message(s.kind, s.channel, 0, s.offProgram, out);
  }
  const int value = on ? s.high : s.low;
  if (value < 0) return false;
  if (s.kind == MidiSourceKind::Note && s.noteOff && !on) {
    out = {{static_cast<uint8_t>(0x80 | channelBits(s.channel)), clamp7(s.number), clamp7(value)}, 3};
    return true;
  }
  return message(s.kind, s.channel, s.number, value, out);
}

bool MidiMap::sendsOnOff(MidiTargetKind k) {
  switch (k) {
    case MidiTargetKind::Switch:
    case MidiTargetKind::RecorderRecord:
    case MidiTargetKind::RecorderPlay:
    case MidiTargetKind::PlayerGeneral:
    case MidiTargetKind::PlayerReversible:
    case MidiTargetKind::PlayerScoped:
    case MidiTargetKind::ScopeShow:
    case MidiTargetKind::ScopeSet:
    case MidiTargetKind::PlayerDivisional:
    case MidiTargetKind::PlayerGeneralCancel:  // lit briefly at each press (#1058)
    case MidiTargetKind::Setter:
    case MidiTargetKind::PedalCombinationsCoupled:
    case MidiTargetKind::MetronomeOn:
    // The sequencer's digit whose frame is shown, as GrandOrgue lights it:
    // 4 while frame 004, 014 or 024 is the current one (#1172).
    case MidiTargetKind::StepperDigit:
    case MidiTargetKind::StepperHundred:
      return true;
    default:
      return false;
  }
}

std::vector<uint8_t> MidiMap::sendBytes(const MidiSend& s, int state) {
  std::vector<uint8_t> out;
  const bool onOff = !isContinuousTarget(s.targetKind);
  // A display takes its text from the object: displayBytes().
  if (s.display != MidiDisplay::None) return out;
  // A hex send holds a whole message for each state; a control has none.
  if (s.kind == MidiSourceKind::SysEx) {
    if (onOff) out = state != 0 ? s.sysExOn : s.sysExOff;
    return out;
  }
  if (s.kind == MidiSourceKind::ControlChange && s.parameter != MidiParameter::None) {
    int value;
    if (onOff) {
      value = state != 0 ? s.high : s.low;
      if (value < 0) return out;
    } else {
      value = s.low + ((s.high - s.low) * clamp7(state)) / 127;
    }
    const auto cc = static_cast<uint8_t>(0xB0 | channelBits(s.channel));
    const bool registered = s.parameter == MidiParameter::Registered;
    const int p = std::clamp(s.number, 0, 16383);
    out = {cc, static_cast<uint8_t>(registered ? 101 : 99), static_cast<uint8_t>((p >> 7) & 127),
           cc, static_cast<uint8_t>(registered ? 100 : 98), static_cast<uint8_t>(p & 127),
           cc, 6, clamp7(value)};
    return out;
  }
  // A program: one when on, another when off if one is set (#485), or one
  // across the send's window for a control. A program in a bank goes out
  // after its bank select, as GrandOrgue sends it (#1012).
  if (s.kind == MidiSourceKind::ProgramChange) {
    const int p = onOff ? (state != 0 ? s.number : s.offProgram) : s.low + ((s.high - s.low) * clamp7(state)) / 127;
    if (p < 0) return out;
    const auto ch = channelBits(s.channel);
    if (p > 127)
      out = {static_cast<uint8_t>(0xB0 | ch), 0, static_cast<uint8_t>(bankMsbPart(p)),
             static_cast<uint8_t>(0xB0 | ch), 32, static_cast<uint8_t>(bankLsbPart(p))};
    out.push_back(static_cast<uint8_t>(0xC0 | ch));
    out.push_back(static_cast<uint8_t>(programPart(p)));
    return out;
  }
  RawMidi raw;
  const bool made = onOff ? switchMessage(s, state != 0, raw) : controlMessage(s, state, raw);
  if (made) out.assign(raw.bytes, raw.bytes + raw.size);
  return out;
}

std::vector<uint8_t> MidiMap::displayBytes(const MidiSend& s, const std::string& utf8) {
  std::string text = LcdPanels::toDisplayAscii(utf8);
  const bool lcd = s.display == MidiDisplay::Lcd;
  const size_t width = lcd ? 32 : 16;
  text.resize(width, ' ');
  std::vector<uint8_t> out{0xF0, 0x7D};
  if (lcd) {
    const int id = std::clamp(s.number, 0, 16383);
    // The Hauptwerk LCD message: the id's low 7 bits first, then the high ones.
    out.insert(out.end(), {0x01, static_cast<uint8_t>(id & 127), static_cast<uint8_t>(id >> 7), clamp7(s.low)});
  } else {
    out.insert(out.end(), {0x19, clamp7(s.number)});
  }
  for (char ch : text) out.push_back(static_cast<uint8_t>(ch & 0x7F));
  out.push_back(0xF7);
  return out;
}

std::string MidiMap::placeOnLine(const MidiSend& s, const std::string& utf8, std::string& line) {
  const size_t width = s.display == MidiDisplay::Lcd ? 32 : 16;
  line.resize(width, ' ');
  const size_t start = static_cast<size_t>(std::clamp(s.start, 0, static_cast<int>(width) - 1));
  const size_t room = width - start;
  const size_t length = s.length > 0 ? std::min(static_cast<size_t>(s.length), room) : room;
  std::string text = LcdPanels::toDisplayAscii(utf8);
  text.resize(length, ' ');
  line.replace(start, length, text);
  return line;
}

std::string MidiMap::displayText(const MidiSend& s, const std::string& name, int value) {
  if (!s.showsValue()) return name;
  return std::to_string(clamp7(value) * 100 / 127) + " %";
}

bool MidiMap::controlMessage(const MidiSend& s, int value, RawMidi& out) {
  const int v = clamp7(value);
  const int scaled = s.low + ((s.high - s.low) * v) / 127;
  if (s.kind == MidiSourceKind::ProgramChange)
    return message(s.kind, s.channel, 0, scaled, out);
  return message(s.kind, s.channel, s.number, scaled, out);
}

bool MidiMap::keyMessage(const MidiSend& s, int note, int velocity, bool on, RawMidi& out) {
  const int n = note + s.number;
  if (n < 0 || n > 127) return false;
  if (s.low > 0) velocity = s.low;
  if (on) return message(MidiSourceKind::Note, s.channel, n, velocity < 1 ? 1 : velocity, out);
  out = {{static_cast<uint8_t>(0x80 | channelBits(s.channel)), clamp7(n), 0}, 3};
  return true;
}

std::vector<KeyShortcut> MidiMap::shortcutsFor(MidiTargetKind kind, Id targetId) const {
  std::vector<KeyShortcut> out;
  for (const auto& k : shortcuts_)
    if (k.targetKind == kind && k.targetId == targetId) out.push_back(k);
  return out;
}

void MidiMap::setShortcutsFor(MidiTargetKind kind, Id targetId,
                              const std::vector<KeyShortcut>& shortcuts) {
  shortcuts_.erase(std::remove_if(shortcuts_.begin(), shortcuts_.end(),
                                  [&](const KeyShortcut& k) {
                                    return k.targetKind == kind && k.targetId == targetId;
                                  }),
                   shortcuts_.end());
  for (KeyShortcut k : shortcuts) {
    if (k.key.empty()) continue;
    k.targetKind = kind;
    k.targetId = targetId;
    shortcuts_.push_back(k);
  }
}

std::vector<KeyShortcut> MidiMap::shortcutsForKey(const std::string& key) const {
  std::vector<KeyShortcut> out;
  for (const auto& k : shortcuts_)
    if (k.key == key) out.push_back(k);
  return out;
}

void MidiMap::keepOnlyConsoleSendsAndShortcuts() {
  changed();
  sends_.erase(std::remove_if(sends_.begin(), sends_.end(),
                              [](const MidiSend& s) { return !isConsoleTarget(s.targetKind); }),
               sends_.end());
  shortcuts_.erase(std::remove_if(shortcuts_.begin(), shortcuts_.end(),
                                  [](const KeyShortcut& k) {
                                    return !isConsoleTarget(k.targetKind);
                                  }),
                   shortcuts_.end());
}

// ------------------------------------------------------------ persistence

// The device's identifier as a last field, when the system gave one that lasts
// (MidiDevices.h). A reader from before it stops at the name.
std::string MidiMap::deviceIdentifierField(int deviceId) const {
  const std::string id = devices_.identifierFor(deviceId);
  return id.empty() ? std::string() : " " + encodeName(id);
}

int MidiMap::readDevice(const std::string& name, std::istream& rest) {
  std::string identifier;
  rest >> identifier;
  return devices_.idFor(decodeName(name), identifier.empty() ? std::string() : decodeName(identifier));
}

std::string MidiMap::toText() const {
  std::ostringstream out;
  out << "# Masterpiece MIDI map\n";
  // One heading per kind of line, naming every field, so the file reads as a
  // table. The reader skips them.
  out << "# <source> <channel> <number> <target> <id> <latching> <invert> <trigger> <low> "
         "<high> <device> [<device identifier>] [| debounce=<ms> exact bit=<0-6> also]\n";
  for (const auto& b : ordered_) {
    out << kindName(b.source.kind) << ' ' << b.source.channel << ' '
        << b.source.number << ' ' << targetName(b.targetKind) << ' '
        << b.targetId << ' ' << (b.latching ? 1 : 0) << ' '
        << (b.invert ? 1 : 0) << ' ' << triggerName(b.trigger) << ' '
        << b.lowValue << ' ' << b.highValue << ' '
        // The device by NAME, not by id: ids are assigned in first-seen order
        // and mean nothing across runs. Underscores stand in for spaces so the
        // line stays one whitespace-separated record.
        << (b.source.deviceId == MidiDeviceMap::kAnyDevice
                ? std::string("any")
                : encodeName(devices_.nameFor(b.source.deviceId)))
        << deviceIdentifierField(b.source.deviceId);
    std::string options;
    if (b.debounceMs > 0) options += " debounce=" + std::to_string(b.debounceMs);
    if (b.exactValues) options += " exact";
    if (b.bit >= 0) options += " bit=" + std::to_string(b.bit);
    if (b.alongside) options += " also";
    if (!options.empty()) out << " |" << options;
    out << '\n';
  }
  // Channel assignments last, so an older reader that does not know the line
  // still gets every binding before it hits one it skips.
  if (!keyboardBindings_.empty())
    out << "# manual <keyboard> <channel> <low key> <high key> <transpose> <low velocity> "
           "<high velocity> <ignore velocity> <short octave> <debounce ms> <device> "
           "[<device identifier>]\n";
  for (const auto& b : keyboardBindings_)
    out << "manual " << b.keyboardId << ' ' << b.channel << ' ' << b.lowKey
        << ' ' << b.highKey << ' ' << b.transpose << ' ' << b.lowVelocity << ' '
        << b.highVelocity << ' ' << (b.ignoreVelocity ? 1 : 0) << ' '
        << (b.shortOctave ? 1 : 0) << ' ' << b.debounceMs << ' '
        << (b.deviceId == MidiDeviceMap::kAnyDevice
                ? std::string("any")
                : encodeName(devices_.nameFor(b.deviceId)))
        << deviceIdentifierField(b.deviceId) << '\n';
  // What the console is sent, and the computer keys. Last for the same reason.
  if (!sends_.empty())
    out << "# send <target> <id> <message> <channel> <number> <low> <high> "
           "[<SysEx on> <SysEx off>] [<program when off>] [| device=<MIDI output>] "
           "[start=<character> length=<characters>]\n";
  for (const auto& s : sends_)
    out << "send " << targetName(s.targetKind) << ' ' << s.targetId << ' '
        << sendKindName(s) << ' ' << s.channel << ' ' << s.number << ' ' << s.low
        << ' ' << s.high << sysExFields(s)
        << (s.kind == MidiSourceKind::ProgramChange && s.offProgram >= 0
                ? " " + std::to_string(s.offProgram)
                : std::string())
        << sendOptions(s) << '\n';
  if (!shortcuts_.empty()) out << "# shortcut <target> <id> <step> <key>\n";
  for (const auto& k : shortcuts_)
    out << "shortcut " << targetName(k.targetKind) << ' ' << k.targetId << ' ' << k.step
        << ' ' << encodeName(k.key) << '\n';
  return out.str();
}

void MidiMap::addKeyboardBinding(const KeyboardBinding& b) {
  if (b.keyboardId == 0) return;
  keyboardBindings_.push_back(b);
}

const MidiMap::KeyboardBinding* MidiMap::keyboardBindingAt(Id keyboardId, int row) const {
  if (row < 0) return nullptr;
  for (const auto& b : keyboardBindings_)
    if (b.keyboardId == keyboardId && row-- == 0) return &b;
  return nullptr;
}

bool MidiMap::replaceKeyboardBinding(Id keyboardId, int row, const KeyboardBinding& b) {
  const auto* at = keyboardBindingAt(keyboardId, row);
  if (at == nullptr || b.keyboardId != keyboardId) return false;
  keyboardBindings_[static_cast<size_t>(at - keyboardBindings_.data())] = b;
  return true;
}

int MidiMap::channelForAddedKeyboard(int preferred) const {
  if (keyboardBindings_.empty()) return 0;
  const auto free = [this](int channel) {
    return std::none_of(keyboardBindings_.begin(), keyboardBindings_.end(),
                        [channel](const KeyboardBinding& b) { return b.channel == channel; });
  };
  if (preferred >= 1 && preferred <= 16 && free(preferred)) return preferred;
  for (int channel = 1; channel <= 16; ++channel)
    if (free(channel)) return channel;
  return 0;
}

bool MidiMap::hasChannelBinding(int deviceId, int channel) const {
  const bool exclusive = exclusiveDevice_ != 0 && deviceId == exclusiveDevice_;
  for (const auto& b : keyboardBindings_) {
    if (deviceMisses(b.deviceId, deviceId))
      continue;
    if (exclusive && b.deviceId != deviceId) continue;
    // Channel 0 means any channel, which is what a fresh binding claims.
    if (b.channel != 0 && b.channel != channel) continue;
    return true;
  }
  return false;
}

int MidiMap::moveKeyboardBindings(Id from, Id to) {
  int moved = 0;
  for (auto& b : keyboardBindings_)
    if (b.keyboardId == from) {
      b.keyboardId = to;
      ++moved;
    }
  return moved;
}

void MidiMap::removeKeyboardBindingsFor(Id keyboardId) {
  keyboardBindings_.erase(
      std::remove_if(keyboardBindings_.begin(), keyboardBindings_.end(),
                     [keyboardId](const KeyboardBinding& b) {
                       return b.keyboardId == keyboardId;
                     }),
      keyboardBindings_.end());
}

void MidiMap::releaseChannel(int channel, int deviceId, Id keepKeyboardId) {
  if (channel <= 0) return;
  keyboardBindings_.erase(
      std::remove_if(keyboardBindings_.begin(), keyboardBindings_.end(),
                     [channel, deviceId, keepKeyboardId](const KeyboardBinding& b) {
                       if (b.keyboardId == keepKeyboardId) return false;
                       if (b.channel != channel) return false;
                       // "Any console" overlaps every console, either way round.
                       return b.deviceId == deviceId || b.deviceId == 0 ||
                              deviceId == 0;
                     }),
      keyboardBindings_.end());
}

int MidiMap::unknownKeyboardBindings(const std::vector<Id>& organKeyboards) const {
  return static_cast<int>(std::count_if(keyboardBindings_.begin(), keyboardBindings_.end(), [&](const KeyboardBinding& b) {
    return std::find(organKeyboards.begin(), organKeyboards.end(), b.keyboardId) == organKeyboards.end();
  }));
}

int MidiMap::dropRepeatedKeyboardBindings() {
  const size_t before = keyboardBindings_.size();

  // The same binding twice over. Two manuals on one channel is a choice a
  // player can make -- one keyboard playing two divisions is a coupler of
  // their own making -- but the same manual, channel, console and compass
  // listed twice only doubles the work of every note.
  auto identical = [](const KeyboardBinding& x, const KeyboardBinding& y) {
    return x.keyboardId == y.keyboardId && x.channel == y.channel &&
           x.deviceId == y.deviceId && x.lowKey == y.lowKey &&
           x.highKey == y.highKey && x.transpose == y.transpose;
  };
  std::vector<bool> drop(keyboardBindings_.size(), false);
  for (size_t i = 0; i < keyboardBindings_.size(); ++i) {
    for (size_t j = i + 1; j < keyboardBindings_.size(); ++j)
      if (identical(keyboardBindings_[i], keyboardBindings_[j])) drop[j] = true;
  }
  std::vector<KeyboardBinding> kept;
  kept.reserve(keyboardBindings_.size());
  for (size_t i = 0; i < keyboardBindings_.size(); ++i)
    if (!drop[i]) kept.push_back(keyboardBindings_[i]);
  keyboardBindings_ = std::move(kept);
  return static_cast<int>(before - keyboardBindings_.size());
}

int MidiMap::matchKeyboards(int deviceId, int channel, int note, int velocity,
                            double timeMs, std::vector<KeyHit>& out) const {
  int added = 0;
  const bool exclusive = exclusiveDevice_ != 0 && deviceId == exclusiveDevice_;
  for (size_t i = 0; i < keyboardBindings_.size(); ++i) {
    const KeyboardBinding& b = keyboardBindings_[i];
    if (deviceMisses(b.deviceId, deviceId))
      continue;
    if (exclusive && b.deviceId != deviceId) continue;
    if (b.channel != 0 && b.channel != channel) continue;
    if (note < b.lowKey || note > b.highKey) continue;

    int key = note;
    if (b.shortOctave) {
      // The bottom octave of a historic keyboard has no accidentals, and the
      // notes that would have been there sit on the keys below. GrandOrgue's
      // mapping, which is the only written-down one: the first four keys are
      // dead, and three of the next five come down by a fourth.
      const int offset = note - b.lowKey;
      if (offset <= 3) continue;
      if (offset == 4 || offset == 6 || offset == 8) key -= 4;
    }
    key += b.transpose;
    if (key < 0 || key > 127) continue; // transposed off the end of MIDI

    // The velocity window. An inverted one (low above high) reverses the
    // sense, which is how a normally-closed key contact is handled: its
    // note-off, velocity 0 here, is the press.
    bool on;
    if (b.lowVelocity <= b.highVelocity)
      on = velocity > 0 && velocity >= b.lowVelocity && velocity <= b.highVelocity;
    else
      on = !(velocity >= b.highVelocity && velocity <= b.lowVelocity);

    // Contacts chatter. Without this one press retriggers the pipe. With no
    // time given the caller has seen to it.
    if (b.debounceMs > 0 && on && timeMs >= 0.0) {
      const int64_t slot = static_cast<int64_t>(i) * 256 + key;
      const auto [last, first] = keyLastMs_.try_emplace(slot, timeMs);
      if (const double since = timeMs - last->second; !first && since >= 0.0 && since < b.debounceMs) continue;
      last->second = timeMs;
    }

    KeyHit hit;
    hit.keyboardId = b.keyboardId;
    hit.midiNote = key;
    hit.on = on;
    hit.shortOctave = b.shortOctave;
    // Tracker action has no velocity to report; a sample set that switches on
    // it would pick the wrong layer from a number the console never sent.
    if (b.ignoreVelocity) {
      hit.velocity = on ? 127 : 0;
    } else if (b.lowVelocity < b.highVelocity) {
      // Scaled across the console's own travel, so a keyboard that bottoms
      // out at 100 still reaches full.
      const int lo = b.lowVelocity, hi = b.highVelocity;
      const int clamped = velocity < lo ? lo : (velocity > hi ? hi : velocity);
      hit.velocity = ((clamped - lo) * 127) / (hi - lo);
    } else {
      // A press that comes as a note-off carries no velocity to play at.
      hit.velocity = on && velocity <= 0 ? 127 : velocity;
    }
    out.push_back(hit);
    ++added;
  }
  return added;
}

void MidiMap::moveChannel(int channel, Id keyboardId) {
  if (channel <= 0 || keyboardId == 0) return;
  bool moved = false;
  for (size_t i = 0; i < keyboardBindings_.size(); ++i) {
    if (keyboardBindings_[i].channel != channel) continue;
    const auto sameConsole = [channel, device = keyboardBindings_[i].deviceId](const KeyboardBinding& b) {
      return b.channel == channel && b.deviceId == device;
    };
    const auto first = keyboardBindings_.begin() + static_cast<std::ptrdiff_t>(i);
    const auto rows = std::count_if(first, keyboardBindings_.end(), sameConsole);
    const auto had = std::find_if(first, keyboardBindings_.end(), [&](const KeyboardBinding& b) {
      return sameConsole(b) && b.keyboardId == keyboardId;
    });
    if (had != keyboardBindings_.end()) {
      *first = KeyboardBinding(*had);
    } else {
      first->keyboardId = keyboardId;
      if (rows > 1) {
        first->lowKey = 0;
        first->highKey = 127;
        first->transpose = 0;
        first->shortOctave = false;
      }
    }
    keyboardBindings_.erase(std::remove_if(first + 1, keyboardBindings_.end(), sameConsole), keyboardBindings_.end());
    moved = true;
  }
  if (moved) return;
  KeyboardBinding b;
  b.channel = channel;
  b.keyboardId = keyboardId;
  addKeyboardBinding(b);
}

int MidiMap::keyDebounce(int deviceId, int channel, int note) const {
  int ms = 0;
  for (const auto& b : keyboardBindings_)
    if (b.debounceMs > ms && !deviceMisses(b.deviceId, deviceId) && (b.channel == 0 || b.channel == channel) &&
        note >= b.lowKey && note <= b.highKey)
      ms = b.debounceMs;
  return ms;
}

bool MidiMap::fromText(const std::string& text) {
  clear();
  keyboardBindings_.clear();
  keyLastMs_.clear();
  pressClocks_.fill({});
  std::istringstream in(text);
  std::string line;
  bool anyBad = false;
  unread_.clear();
  int lineNumber = 0;
  std::vector<MidiBinding> beside;
  while (std::getline(in, line)) {
    ++lineNumber;
    if (line.empty() || line[0] == '#') continue;
    std::istringstream ls(line);
    // A manual assignment, which has its own shape.
    if (line.rfind("manual ", 0) == 0) {
      std::istringstream kl(line);
      std::string tag, dev;
      long long keyboardId = 0;
      KeyboardBinding b;
      int ignoreVel = 0, shortOct = 0;
      if (kl >> tag >> keyboardId >> b.channel >> b.lowKey >> b.highKey >>
          b.transpose >> b.lowVelocity >> b.highVelocity >> ignoreVel >>
          shortOct >> b.debounceMs) {
        b.keyboardId = static_cast<Id>(keyboardId);
        b.ignoreVelocity = ignoreVel != 0;
        b.shortOctave = shortOct != 0;
        if ((kl >> dev) && dev != "any") b.deviceId = readDevice(dev, kl);
        addKeyboardBinding(b);
      } else {
        anyBad = true;
        unread_.push_back({lineNumber, line});
      }
      continue;
    }

    if (line.rfind("send ", 0) == 0) {
      // The options after a bar, the device among them: a reader from
      // before them reads the fields ahead of it and stops.
      const size_t bar = line.find(" | ");
      std::istringstream sl(line.substr(0, bar));
      std::string tag, tgt, kind;
      long long id = 0;
      MidiSend snd;
      if (bar != std::string::npos) {
        std::istringstream options(line.substr(bar + 3));
        for (std::string o; options >> o;) {
          if (o.rfind("device=", 0) == 0) snd.device = decodeName(o.substr(7));
          else if (o.rfind("start=", 0) == 0) snd.start = std::clamp(std::atoi(o.c_str() + 6), 0, 31);
          else if (o.rfind("length=", 0) == 0) snd.length = std::clamp(std::atoi(o.c_str() + 7), 0, 32);
        }
      }
      if (sl >> tag >> tgt >> id >> kind >> snd.channel >> snd.number >> snd.low >> snd.high) {
        snd.targetKind = targetKindFrom(tgt);
        snd.targetId = static_cast<Id>(id);
        readSendKind(kind, snd);
        // A system exclusive send carries its two messages after the
        // numbers, as unbroken hex, "-" for none.
        std::string on, off;
        bool sysExOk = true;
        if (snd.kind == MidiSourceKind::SysEx && snd.display == MidiDisplay::None) {
          sysExOk = static_cast<bool>(sl >> on >> off) && readSysExField(on, snd.sysExOn) &&
                    readSysExField(off, snd.sysExOff);
        }
        // A program change's program for "off", when it has one: a last
        // field, which a reader from before it passes over.
        int offProgram = -1;
        if (snd.kind == MidiSourceKind::ProgramChange && sl >> offProgram)
          snd.offProgram = offProgram < 0 ? -1 : std::min(offProgram, (1 << 21) - 1);  // a bank's too
        if (sysExOk && snd.targetKind != MidiTargetKind::None && snd.kind != MidiSourceKind::None) {
          sends_.push_back(snd);
          continue;
        }
      }
      anyBad = true;
      unread_.push_back({lineNumber, line});
      continue;
    }
    if (line.rfind("shortcut ", 0) == 0) {
      std::istringstream sl(line);
      std::string tag, tgt, key;
      long long id = 0;
      KeyShortcut k;
      if (sl >> tag >> tgt >> id >> k.step >> key) {
        k.targetKind = targetKindFrom(tgt);
        k.targetId = static_cast<Id>(id);
        k.key = decodeName(key);
        if (k.targetKind != MidiTargetKind::None && !k.key.empty()) {
          shortcuts_.push_back(k);
          continue;
        }
      }
      anyBad = true;
      unread_.push_back({lineNumber, line});
      continue;
    }

    // The old one-line channel form. Read so a mapping made before manuals
    // grew a shape of their own still opens; written back in the new form.
    if (line.rfind("keyboard ", 0) == 0) {
      std::istringstream kl(line);
      std::string tag, dev;
      int channel = 0;
      long long keyboardId = 0;
      if (kl >> tag >> channel >> keyboardId && channel > 0) {
        KeyboardBinding b;
        b.channel = channel;
        b.keyboardId = static_cast<Id>(keyboardId);
        b.ignoreVelocity = true;  // saved before the field existed
        if ((kl >> dev) && dev != "any") b.deviceId = readDevice(dev, kl);
        addKeyboardBinding(b);
      } else {
        anyBad = true;
        unread_.push_back({lineNumber, line});
      }
      continue;
    }

    std::string src, tgt;
    int channel = 0, number = 0, latching = 1, invert = 0;
    long long id = 0;
    std::string trig;
    // Options a binding has beyond the fixed fields follow a bar, by name, so
    // a reader skips the ones it does not know: " | debounce=30".
    std::string options;
    if (const auto bar = line.find(" | "); bar != std::string::npos) {
      options = line.substr(bar + 3);
      ls.str(line.substr(0, bar));
      ls.clear();
    }
    if (!(ls >> src >> channel >> number >> tgt >> id >> latching >> invert)) {
      // A malformed line is skipped rather than aborting the load: losing one
      // binding beats losing the whole map.
      anyBad = true;
      unread_.push_back({lineNumber, line});
      continue;
    }
    MidiBinding b;
    b.source.kind = sourceKindFrom(src);
    b.source.channel = channel;
    b.source.number = number;
    b.targetKind = targetKindFrom(tgt);
    b.targetId = static_cast<Id>(id);
    b.latching = latching != 0;
    b.invert = invert != 0;
    // The behaviour is the eighth field. A mapping saved before it existed has
    // seven, and falls back to what `latching` used to mean.
    b.trigger = (ls >> trig) ? triggerFrom(trig)
                             : (b.latching ? MidiTrigger::Toggle
                                           : MidiTrigger::Momentary);
    int lo = 0, hi = 127;
    if (ls >> lo >> hi) {
      b.lowValue = lo;
      b.highValue = hi;
    }
    std::string dev;
    if ((ls >> dev) && dev != "any")
      b.source.deviceId = readDevice(dev, ls);
    std::istringstream os(options);
    for (std::string opt; os >> opt;) {
      if (opt.rfind("debounce=", 0) == 0) b.debounceMs = std::max(0, std::atoi(opt.c_str() + 9));
      if (opt == "exact") b.exactValues = true;
      if (opt.rfind("bit=", 0) == 0) b.bit = std::clamp(std::atoi(opt.c_str() + 4), 0, 6);
      if (opt == "also") b.alongside = true;
    }
    if (b.source.kind == MidiSourceKind::None ||
        b.targetKind == MidiTargetKind::None) {
      anyBad = true;
      unread_.push_back({lineNumber, line});
      continue;
    }
    // The rows are in order of target: one beside another control can come
    // before it, and the other, bound after it, would replace it.
    if (b.alongside)
      beside.push_back(b);
    else
      addRow(b);
  }
  for (const auto& b : beside) bindAlongside(b);
  changed();  // the sends came after the last row
  return !anyBad;
}

std::unordered_map<Id, Id> switchMidiOwners(const OrganModel& model) {
  // A plain follow: unconditional, on the source's engaged state, engaging
  // and disengaging the destination with it (1/2 or 4/7).
  std::set<std::pair<Id, Id>> follows;
  std::unordered_map<Id, std::vector<Id>> followedBy;  // destination -> sources
  for (const auto& l : model.switchLinkages) {
    if (l.conditionSwitchId != 0 || !l.sourceWhenEngaged) continue;
    const bool engages = l.engageAction == 1 || l.engageAction == 4;
    const bool disengages = l.disengageAction == 2 || l.disengageAction == 7;
    if (engages && disengages && follows.insert({l.sourceSwitchId, l.destSwitchId}).second)
      followedBy[l.destSwitchId].push_back(l.sourceSwitchId);
  }
  std::unordered_map<Id, Id> owners;
  for (const auto& [copyId, copy] : model.switches) {
    if (copy.accessibleForInput) continue;
    const auto sources = followedBy.find(copyId);
    if (sources == followedBy.end()) continue;
    Id owner = 0;
    int found = 0;
    for (const Id from : sources->second) {
      if (follows.count({copyId, from}) == 0) continue;
      const auto stop = model.switches.find(from);
      if (stop == model.switches.end() || !stop->second.accessibleForInput) continue;
      owner = from;
      ++found;
    }
    if (found == 1) owners[copyId] = owner;
  }
  return owners;
}

std::unordered_map<Id, Id> switchesTogether(const OrganModel& model) {
  std::set<std::pair<Id, Id>> follows;
  for (const auto& l : model.switchLinkages) {
    if (l.conditionSwitchId != 0 || !l.sourceWhenEngaged || l.sourceSwitchId == l.destSwitchId) continue;
    if ((l.engageAction == 1 || l.engageAction == 4) && (l.disengageAction == 2 || l.disengageAction == 7))
      follows.insert({l.sourceSwitchId, l.destSwitchId});
  }
  std::map<Id, std::vector<Id>> beside;  // lowest first
  for (const auto& [from, to] : follows)
    if (follows.count({to, from}) != 0) beside[from].push_back(to);
  std::unordered_map<Id, Id> together;
  for (const auto& [first, others] : beside) {
    (void)others;
    if (together.count(first) != 0) continue;
    std::set<Id> group{first};
    std::vector<Id> next{first};
    while (!next.empty()) {
      const Id id = next.back();
      next.pop_back();
      for (const Id other : beside[id])
        if (group.insert(other).second) next.push_back(other);
    }
    Id one = first;
    for (const Id id : group) {
      const auto sw = model.switches.find(id);
      if (sw == model.switches.end() || !sw->second.latching || sw->second.computed) continue;
      one = id;
      break;
    }
    for (const Id id : group) together[id] = one;
  }
  return together;
}

namespace {
// One target's events, sends and computer keys, added to another's.
int moveTargetMidi(MidiMap& map, MidiTargetKind kind, Id from, Id to) {
  int moved = 0;
  const auto received = map.bindingsFor(kind, from);
  if (!received.empty()) {
    std::vector<MidiBinding> rows;
    for (const MidiBinding* b : map.bindingsFor(kind, to)) rows.push_back(*b);
    for (const MidiBinding* b : received) rows.push_back(*b);
    moved += static_cast<int>(received.size());
    map.unbindTarget(kind, from);
    map.setBindingsFor(kind, to, rows);
  }
  auto sent = map.sendsFor(kind, from);
  if (!sent.empty()) {
    auto rows = map.sendsFor(kind, to);
    moved += static_cast<int>(sent.size());
    rows.insert(rows.end(), sent.begin(), sent.end());
    map.setSendsFor(kind, from, {});
    map.setSendsFor(kind, to, rows);
  }
  auto keys = map.shortcutsFor(kind, from);
  if (!keys.empty()) {
    auto rows = map.shortcutsFor(kind, to);
    moved += static_cast<int>(keys.size());
    rows.insert(rows.end(), keys.begin(), keys.end());
    map.setShortcutsFor(kind, from, {});
    map.setShortcutsFor(kind, to, rows);
  }
  return moved;
}
} // namespace

int moveSwitchMidiToOwners(MidiMap& map, const std::unordered_map<Id, Id>& owners) {
  int moved = 0;
  for (const auto& [copyId, owner] : owners) moved += moveTargetMidi(map, MidiTargetKind::Switch, copyId, owner);
  return moved;
}

int moveKeyboardMidi(MidiMap& map, Id picture, Id manual) {
  int moved = map.moveKeyboardBindings(picture, manual) + moveTargetMidi(map, MidiTargetKind::Keyboard, picture, manual);
  for (int channel = 1; channel <= 16; ++channel)
    moved += moveTargetMidi(map, MidiTargetKind::RouteKeyboard, routeKeyboardTarget(picture, channel),
                            routeKeyboardTarget(manual, channel));
  return moved;
}

} // namespace mp
