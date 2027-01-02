// Organ settings: what belongs to the organ loaded now, as against the
// program and the player's console (General settings, SettingsWindow).
//
//   Loading  how the organ's samples are held -- format, mono, streaming,
//            cache. The Engine page, unchanged.
//   Stops    which stops to load at all. A stop left out costs no memory and
//            makes no sound; everything else about it -- its drawstop, its
//            place in pistons -- stays, dimmed, so it is not taken for broken.
//
// It opens by itself before an organ's first load, once the console is up
// without its audio, because this is the moment those choices decide whether
// the organ fits.
#pragma once
#include <juce_gui_basics/juce_gui_basics.h>
#include "../mp_audio/MasterpieceProcessor.h"
#include "Mobile.h"
#include "Settings.h"
#include "EqBandStrip.h"
#include "TuningPanel.h"
#include "../mp_audio/EqCorrections.h"

#include <functional>
#include <atomic>
#include <memory>
#include <set>
#include <unordered_map>
#include <vector>

namespace mp::ui {

class StopsLoadPanel : public juce::Component, private juce::Timer, private juce::KeyListener {
public:
  // `reload` loads the organ again with the choice made here.
  StopsLoadPanel(MasterpieceProcessor& p, std::function<void()> reload);
  ~StopsLoadPanel() override;
  // The choice here differs from what is loaded.
  bool choicePending() const;
  // A change on another tab that the next load applies: the button is marked
  // for it too, so every tab shows one answer (#637).
  std::function<bool()> alsoPending;
  void resized() override;
  void paint(juce::Graphics& g) override;

private:
  struct Row {
    Id stopId = 0;
    bool effect = false;  // no drawstop: a noise or an effect the set keeps in a stop
    std::unique_ptr<juce::ToggleButton> toggle;
    std::unique_ptr<juce::Label> size;
    std::vector<Id> samples;
  };
  struct Heading {
    int beforeRow = 0;
    std::unique_ptr<juce::Label> label;
  };
  // A microphone position the set was recorded from, with the ranks that
  // carry it: leaving one out takes its whole share of the organ.
  struct PerspectiveRow {
    std::string name;
    std::vector<Id> ranks;
    std::unique_ptr<juce::ToggleButton> toggle;
    std::unique_ptr<juce::Label> size;
    std::vector<Id> samples;
  };

  // One rank, the finest choice (#53): what neither a stop nor a perspective
  // can say, such as the rear ranks of a few stops, or every "tremmed" copy.
  struct RankRow {
    Id rankId = 0;
    // The player's own choice for this rank. What its tick shows can differ:
    // a rank whose perspective is left out, or whose every stop is, does not
    // load whatever its own choice, and shows so (#53).
    bool own = true;
    std::vector<Id> stops;        // the stops that play it
    juce::StringArray divisions;  // and their divisions, for the filter
    std::unique_ptr<juce::ToggleButton> toggle, mono;
    std::unique_ptr<juce::Label> size;
    std::vector<Id> samples;
  };

  void build();
  void showRankStates();
  // The stop ticks, as the processor's choice of stops to leave out.
  void applyStopTicks();
  // Bulk selection (#136): a division heading clicked selects or clears its
  // stops; a press on a stop or a rank dragged across others gives them its
  // new state; shift-click sets every row from the one clicked before.
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  juce::SharedResourcePointer<FingerScroll> scroll_;
  bool dragging_ = false;
  // The keyboard (#136): space ticks the focused stop, the arrows move to the
  // next or previous one shown, and with shift they carry the focused stop's
  // state onto each stop they reach.
  bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override;
  using juce::Component::keyPressed;
  bool dragState_ = true;
  // The row clicked last, for a shift-click that sets every row between.
  int lastStop_ = -1, lastRank_ = -1;
  void choose(std::set<Id> excluded);
  // The filter: rows whose name holds the text stay, the rest are hidden.
  bool shown(const juce::String& name) const;
  void applyFilter();
  // The ranks in the filtered list are loaded or left out; with onlyThese,
  // every rank the filter hides is left out as well (#1207).
  void setShownRanks(bool load, bool onlyThese = false);
  std::set<Id> ranksOut() const;
  // The ranks in the filtered list held in mono, or in stereo (#1807).
  void setShownMono(bool mono);
  std::set<Id> ranksMono() const;
  void applyMono();
  // The samples the ticks hold in mono, worked out as a tick changes.
  std::unordered_set<Id> monoSamples_;
  void findMonoSamples(std::set<Id> ranks);
  bool estimatedPedal_ = false;  // the pedal counted in mono, as the sound choice has it
  void refreshFigures();
  void startEstimate();
  // The Loading tab changes the figures (16-bit, mono, streaming) without a
  // word to this one; a slow tick follows it. Notes loaded changes which
  // samples are read at all, so a new choice there starts a new estimate.
  void timerCallback() override;
  int estimatedSparse_ = 1;

  MasterpieceProcessor& proc_;
  std::function<void()> reload_;
  juce::Viewport viewport_;
  juce::Component list_;
  std::vector<Row> rows_;
  std::vector<Heading> headings_;
  std::vector<PerspectiveRow> perspectives_;
  std::unique_ptr<juce::Label> perspectivesHeading_;
  std::vector<RankRow> ranks_;
  std::unique_ptr<juce::Label> ranksHeading_;
  juce::TextEditor filter_;
  juce::TextButton onlyShown_{TRANS("Load only shown ranks")}, loadShown_{TRANS("Load shown ranks")},
      leaveShown_{TRANS("Leave out shown ranks")}, monoShown_{TRANS("Shown ranks mono")},
      stereoShown_{TRANS("Shown ranks stereo")};
  std::set<std::string> perspectivesOut() const;

  // About stops only: perspectives and ranks keep their own choices (#53).
  juce::TextButton all_{TRANS("All stops")}, none_{TRANS("No stops")}, drawn_{TRANS("Only the stops drawn now")};
  juce::TextButton reloadNow_{TRANS("Load the organ")};
  juce::Label total_;

  // Each sample's shape, read off the message thread from its file header;
  // turned into bytes at whatever the Loading tab says now.
  std::unordered_map<Id, SampleLibrary::SampleShape> shapes_;
  bool ready_ = false;
  // Tells the worker to stop when the panel goes before it finishes.
  std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
};

// A voicing EQ preset's name as shown: the program's translated, the
// player's as they typed it.
juce::String voicingEqPresetName(const VoicingEqPreset& p);

// The organ's voicing EQ: ten bands and an output gain, off by default,
// applied as the sliders move and saved with the organ. Over each band's fader
// two small knobs, its frequency and its width. Above them, the presets: the
// program's ten and the player's own.
class VoicingEqPanel : public juce::Component, private juce::Timer {
public:
  // `forAll` edits the EQ of every organ with none of its own (Settings >
  // Audio > EQ for all organs) instead of this organ's.
  explicit VoicingEqPanel(MasterpieceProcessor& p, bool forAll = false);
  ~VoicingEqPanel() override;
  void resized() override;
  // Under these the bands' faders grow too short to set: the page scrolls.
  static constexpr int kLeastHeight = 500, kLeastHeightForAll = 440;
  void paint(juce::Graphics& g) override;

private:
  void apply();
  const VoicingEqSettings& eqNow() const { return forAll_ ? proc_.defaultVoicingEq() : proc_.voicingEq(); }
  void setEq(const VoicingEqSettings& eq);
  int presetNow() const;
  int changesNow() const { return forAll_ ? ownChanges_ : proc_.voicingEqChanges(); }
  void showValues();
  void fillPresets();
  void presetMidiMenu();
  // Asks for a name, then calls back with it; nothing when cancelled.
  void askName(const juce::String& title, const juce::String& initial,
               std::function<void(const juce::String&)> then);
  void timerCallback() override;
  MasterpieceProcessor& proc_;
  const bool forAll_;
  int ownChanges_ = 0;
  int seenChanges_ = -1;
  juce::ToggleButton on_{TRANS("On")};
  juce::TextButton reset_{TRANS("Reset")};
  juce::Label presetLabel_;
  juce::ComboBox presets_;
  // The headphone corrections (#1440): typing filters them into the list,
  // after the presets. Their ids from kCorrectionId, by place in the bundle.
  static constexpr int kCorrectionId = 1000000;
  static constexpr int kCorrectionNote = kCorrectionId - 1;  // a greyed-out line in the list
  static constexpr size_t kShownCorrections = 200;
  juce::TextEditor search_;
  int correction_ = -1;         // the one last chosen
  int correctionChanges_ = -1;  // the EQ's change count it left
  juce::String correctionName(int index) const;
  void chooseCorrection(int index);
  juce::TextButton savePreset_{TRANS("Save as preset...")}, updatePreset_{TRANS("Update")},
      renamePreset_{TRANS("Rename...")}, deletePreset_{TRANS("Delete")}, midiPreset_{TRANS("MIDI...")},
      duplicatePreset_{TRANS("Duplicate")};
  // The bands: each its type, frequency and width over its fader.
  EqBandStrip strip_{fader::evenTicks(-VoicingEqSettings::kMaxDb, VoicingEqSettings::kMaxDb), fader::kChannel};
  // The EQ the sliders and knobs show now.
  VoicingEqSettings shown() const;
  juce::Slider gain_;
  juce::Label gainName_;
  juce::Rectangle<int> curveArea_;
  // The live spectrum drawn under the curve, in dBFS per FFT bin, falling
  // back slowly from its peaks. The tap is open while the tab is on screen.
  void followSpectrum();
  std::vector<float> spectrum_;
  bool tapOpen_ = false;
  // The attack's emphasis: how much louder, or softer, each pipe begins,
  // and over how long it comes to its own level.
  juce::Label attackName_, attackOver_;
  juce::Slider attack_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Slider attackMs_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
};

// Settings > Audio > EQ for all organs.
std::unique_ptr<juce::Component> makeEqForAllOrgans(MasterpieceProcessor& p);

// Organ settings > Realism: the temperament, the pitch, the unevenness and the
// wind of this organ, as the top bar's Tuning button shows them, and what a
// GrandOrgue set can have added to its tremulants and swell boxes (#833).
class RealismPanel : public juce::Component, private juce::Timer {
public:
  explicit RealismPanel(MasterpieceProcessor& p);
  ~RealismPanel() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  // The tuning's rows, and under them the two boxes of a GrandOrgue set.
  int contentHeight() const { return kTuningHeight + (goSwellFilter_.isVisible() ? 64 : 0); }

private:
  static constexpr int kTuningHeight = 452;
  void timerCallback() override;
  MasterpieceProcessor& proc_;
  TuningPanel tuning_;
  juce::ToggleButton goTremulantPitch_{TRANS("Tremulant pitch")};
  juce::ToggleButton goSwellFilter_{TRANS("Swell filter")};
};

class OrganSettingsWindow : public juce::Component {
public:
  // `devices` gives the Keyboards page its inputs; without it (a plugin host
  // owns the devices) the page is left out.
  OrganSettingsWindow(MasterpieceProcessor& p, std::function<void()> reload,
                      juce::AudioDeviceManager* devices = nullptr);
  ~OrganSettingsWindow() override;
  void resized() override;
  void paint(juce::Graphics& g) override;
  // Organ > Reverb opens the window on its tab.
  void showTab(const juce::String& name);
  juce::String currentTab() const { return tabs_.currentTab(); }
  juce::StringArray pages() const { return tabs_.pages(); }

  // Run once the window has closed, on the message thread: an organ's first
  // load waits here for these choices.
  std::function<void()> onClosed;
  // Opens this window again: after it has closed with a change that rebuilds
  // the cache, the player is asked, and "Back to settings" comes here.
  std::function<void()> onReopen;

  // The sections with their pages, for the Organ menu.
  static std::vector<std::pair<juce::String, juce::StringArray>> sections(bool standalone);

private:
  // "Load the organ" closes the window; the load follows the close, so
  // on a first load -- where closing loads anyway -- it happens once.
  void reloadOnClose();
  MasterpieceProcessor& proc_;
  std::function<void()> reload_;
  bool reloadOnClose_ = false;
  // Each word of a tab's name kept whole, as in Settings.
  TabNamesLook tabNamesLook_;
  EnginePanel engine_;
  // Tall enough for every row, the buttons and the note above them; a smaller
  // window scrolls.
  ScrollHost engineScroll_{engine_, 0, [this] { return engine_.contentHeight(); }};
  FooterHost engineTab_{engineScroll_, engine_.footer(), EnginePanel::kFooterHeight};
  // How samples are held, the same page as in Settings (#1871).
  SampleLoadingPage loading_;
  StopsLoadPanel stops_;
  MixerPanel levels_;
  RebuiltPage routing_;
  VoicingEqPanel eq_;
  ScrollHost eqScroll_{eq_, VoicingEqPanel::kLeastHeight};
  RebuiltPage divisionEq_;
  VoicingPanel voicing_;
  ScrollHost voicingScroll_{voicing_, VoicingPanel::kLeastHeight};
  // Which channel plays which of this organ's manuals (#90).
  std::unique_ptr<MidiPanel> midi_;
  std::unique_ptr<ScrollHost> midiScroll_;  // after midi_: it goes first
  MidiListPanel pedals_, controls_;
  RealismPanel realism_;
  ScrollHost realismScroll_{realism_, 0, [this] { return realism_.contentHeight(); }};
  // The room: saved with this organ, so it is here with the rest of it
  // (#637). Its combination sets are in the Combinations window (#853).
  ReverbPanel reverb_;
  std::vector<std::unique_ptr<ScopedTab>> scoped_;
  SectionTabs tabs_;  // after its pages: it goes first
  std::unique_ptr<TabHelpButton> help_;  // last: it points at tabs_
};

}  // namespace mp::ui
