// Settings and session tools: everything that is not the organ itself.
//
// One panel with tabs rather than a menu tree, because on a touch console the
// player is standing at a keyboard, not sitting at a mouse. The engine owns
// all the state; this only reads and writes it.
#pragma once
#include <juce_audio_devices/juce_audio_devices.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"
#include "DisplayLevels.h"
#include "MixerStrip.h"
#include "Scopes.h"
#include "ScrollHost.h"
#include "SettingsPages.h"
#include "LockUi.h"
#include "ReleaseTailSlider.h"
#include "StyleParts.h"

#include <array>
#include <functional>
#include <initializer_list>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace mp::ui {

// A scrolling tab with a row of buttons pinned under it, always in sight
// (#1394): Revert, Keep and Load stayed at the end of a long page.
class FooterHost : public juce::Component {
public:
  FooterHost(juce::Viewport& scroll, juce::Component& footer, int footerHeight)
      : scroll_(scroll), footer_(footer), footerHeight_(footerHeight) {
    addAndMakeVisible(scroll_);
    addAndMakeVisible(footer_);
  }
  void resized() override {
    auto r = getLocalBounds();
    footer_.setBounds(r.removeFromBottom(footerHeight_));
    scroll_.setBounds(r);
  }

private:
  juce::Viewport& scroll_;
  juce::Component& footer_;
  int footerHeight_;
};

// Engine: DSP switches and how much of each sample is preloaded.
class EnginePanel : public juce::Component, private juce::Timer {
public:
  // Which rows the panel shows. Loading: how samples are held and what they
  // play through, for every organ or as the organ's own copy (Settings >
  // Sample loading). Organ: loading this organ, and what is its alone (Organ
  // settings > Loading). Performance: the audio engine, the same for every
  // organ. General: start, folders and the sample cache, the same for every
  // organ.
  enum class Part { Loading, Organ, Performance, General };
  explicit EnginePanel(MasterpieceProcessor& p, Part part = Part::Loading);
  // The height its rows need, for the scrolling tab around it.
  int contentHeight() const;
  // Revert, or Load the organ, in a row of its own that the tab pins under
  // its scrolling rows (#1394). On the Loading and the Organ parts; the
  // window around the panel places it.
  juce::Component& footer() { return footer_; }
  static constexpr int kFooterHeight = 40;
  ~EnginePanel() override;
  // Loads the organ again with what this panel now says. Given by a window
  // that can do that; without it, no button is offered.
  std::function<void()> onReload;
  // A change on another tab that the next load applies: the button is marked
  // for it too, so every tab shows one answer (#637).
  std::function<bool()> alsoPending;
  bool changesPending() const { return loadingChanged(); }
  // The controls read again from the settings in force, which Revert then
  // goes back to: after the organ's own copy is deleted.
  void showCurrent();
  // Opens Settings > Sample loading, from the Organ part.
  std::function<void()> onSampleLoading;
  void resized() override;
  void paint(juce::Graphics& g) override;

private:
  void timerCallback() override;
  void pushSwitches();
  void enableSwitches();
  // Apply one of the quality presets to the memory settings at once.
  void applyProfile(int id);
  // The performance presets: the engine, the threads and the polyphony.
  void applyPerformance(int id);
  void syncPerformance();
  // Move the profile box to whichever profile the current settings match, or
  // to Custom when they match none.
  void syncProfile();
  // Put the engine, and the controls, back to the state captured when this
  // panel was built.
  void revert();
  void capture();
  void showFasterUnit();
  void showRealtimeUnit();
  void layoutFooter(juce::Rectangle<int> footer);
  struct Footer : juce::Component {
    std::function<void()> onResize;
    void resized() override {
      if (onResize) onResize();
    }
  } footer_;
  // Shows the rows of this part that the display mode has (General > Display
  // mode), and the next one's after More.
  void applyPart();

  MasterpieceProcessor& proc_;
  const Part part_;
  MoreButton more_{proc_};
  DisplayMode shownMode_ = DisplayMode::Simple;
  int fittedHeight_ = 0;

  // Settings here apply live, so leaving is not by itself a decision: the
  // player needs a way back that does not depend on remembering what was
  // there. Captured once, on open.
  EngineSwitch openSwitch_;
  int64_t openPreload_ = 0;
  SampleStorage openStorage_ = SampleStorage::Float32;
  bool openStream_ = false;
  int openStreamPercent_ = 0;
  double openReleaseBuffer_ = 0.0;
  bool openMono_ = false, openMonoPedal_ = false, openShortReleases_ = false;
  bool openCompress_ = false;
  mp::SplitRiceLevel openLevel_ = mp::SplitRiceLevel::Medium;
  mp::LossyLevel openLossy_ = mp::LossyLevel::None;
  // Whether the program couplers are offered. Off by default.
  bool openProgramCouplers_ = false;
  juce::ToggleButton programCouplers_{TRANS("Extra couplers")};
  // A GrandOrgue set's tremulant pitch and swell filter (#833), shown for
  // a GrandOrgue set only.
  bool openGoTremulantPitch_ = false, openGoSwellFilter_ = false;
  juce::ToggleButton goTremulantPitch_{TRANS("Tremulant pitch")};
  juce::ToggleButton goSwellFilter_{TRANS("Swell filter")};
  double openRate_ = 0.0;
  SampleLibrary::ReleaseChoice openReleases_ = SampleLibrary::ReleaseChoice::All;
  int openReleaseMs_ = 0;
  int openSparse_ = 1;
  int openCutoff_ = 0, openTail_ = 0, openXfade_ = 0, openCurve_ = 0;
  MasterpieceProcessor::ShortNoteRelease openShort_ = MasterpieceProcessor::ShortNoteRelease::Recorded;
  int openPolyphony_ = 0;
  // Set while a profile is writing the individual controls, so their
  // onChange handlers do not bounce the profile straight back to Custom.
  bool applyingProfile_ = false;

  // A loading setting changed since the panel opened: none of them reach the
  // organ already loaded, and nothing said so (#120: streaming switched off,
  // and the glitches went on until Masterpiece was restarted).
  bool loadingChanged() const;
  juce::TextButton reload_{TRANS("Load the organ to apply")};
  juce::TextButton revert_{TRANS("Revert changes")};
  // The way from the organ's Loading page to how its samples are held, and
  // which settings those are.
  juce::TextButton sampleLoading_{TRANS("Sample loading")};
  juce::Label sampleLoadingNow_;
  // The changes take effect at the next load: said where they are made.
  juce::Label appliesNote_;
  juce::ToggleButton simpleWav_{TRANS("Bypass all effects")};
  juce::ToggleButton wind_{TRANS("Wind model")};
  juce::ToggleButton bellows_{TRANS("Moving reservoir boards")};
  juce::ToggleButton tremulant_{TRANS("Tremulants")};
  juce::ToggleButton enclosure_{TRANS("Enclosures (swell shades)")};
  juce::ToggleButton voicing_{TRANS("Voicing")};
  juce::ToggleButton originalPitch_{TRANS("Play at the original organ's pitch")};
  juce::Label preloadLabel_;
  juce::ComboBox preload_;
  juce::Label storageLabel_;
  juce::ComboBox storage_;
  juce::Label rateLabel_;
  juce::ComboBox rate_;
  juce::Label releasesLabel_;
  juce::ComboBox releases_;
  juce::Label releaseLengthLabel_;
  juce::ComboBox releaseLength_;
  juce::Label releaseCutoffLabel_;
  juce::ComboBox releaseCutoff_;
  juce::Label releaseTailLabel_;
  ReleaseTailSlider releaseTail_;
  juce::Label releaseShortLabel_;
  juce::ComboBox releaseShort_;
  juce::Label releaseXfadeLabel_, releaseCurveLabel_;
  juce::ComboBox releaseXfade_, releaseCurve_;
  void showReleaseLength(int ms);
  // How many notes of a rank are loaded.
  juce::Label sparseLabel_;
  juce::ComboBox sparse_;
  juce::Label cacheLabel_;
  juce::ComboBox cache_;
  juce::Label cacheWhenLabel_;
  juce::ComboBox cacheWhen_;
  juce::ToggleButton playWhileLoading_{TRANS("Play while loading")};
  juce::Label playTradeoff_;
  juce::Label memoryFullLabel_;
  juce::ComboBox memoryFull_;
  juce::Label loadFirstLabel_;
  juce::ComboBox loadFirst_;
  juce::TextButton forgetPlayed_{TRANS("Forget")};
  juce::ToggleButton countPlayed_{TRANS("Count played notes")};
  juce::ToggleButton showLoaded_{TRANS("Show loaded stops")};
  juce::Label rebuildNote_;
public:
  // Whether closing now should rebuild the loaded organ's cache: a setting
  // that changes what it holds differs from what the organ was loaded with.
  bool cacheRebuildPending() const;
private:
  juce::Label cacheDirLabel_;
  juce::Label cacheDirValue_;
  juce::TextButton cacheDirChoose_{TRANS("Choose...")};
  juce::TextButton cacheDirDefault_{TRANS("Default")};
  juce::TextButton cacheDelete_{TRANS("Delete all caches")};
  std::unique_ptr<juce::FileChooser> cacheDirChooser_;
  void showCacheDir();
  void showLoadFirst();
  juce::Label packageDirLabel_;
  juce::Label packageDirValue_;
  juce::TextButton packageDirChoose_{TRANS("Choose...")};
  juce::TextButton packageDirClear_{TRANS("Clear")};
  std::unique_ptr<juce::FileChooser> packageDirChooser_;
  void showPackageDir();
  // Simple, Standard or Advanced, first on the General tab: it decides what
  // every settings tab shows (#634).
  juce::Label displayModeLabel_;
  juce::ComboBox displayMode_;
  juce::Label organRootLabel_;
  juce::Label organRootValue_;
  juce::TextButton organRootChoose_{TRANS("Choose...")};
  juce::TextButton organRootDefault_{TRANS("Default")};
  std::unique_ptr<juce::FileChooser> organRootChooser_;
  void showOrganRoot();
  juce::Label profileLabel_;
  juce::ComboBox profile_;
  // Stereo or mono: the whole organ, or its pedal and noises alone.
  juce::Label soundLabel_;
  juce::ComboBox sound_;
  juce::ToggleButton shortReleases_{TRANS("Short releases")};
  juce::Label performanceLabel_;
  juce::ComboBox performance_;
  juce::ToggleButton stream_{TRANS("Releases from disk")};
  juce::ComboBox streamHead_;
  void showStreamPercent(int percent);
  // How far ahead of each streamed release its voice reads.
  juce::Label releaseBufferLabel_;
  juce::ComboBox releaseBuffer_;
  void showReleaseBuffer(double seconds);
  // Greys out the controls that only mean something while releases stream.
  void enableStreamControls(bool on);
  void showPreload(int64_t frames);
  void showSound();
  juce::ToggleButton compress_{TRANS("Compression in memory")};
  // How hard the samples are compressed, beside the box.
  juce::ComboBox compressLevel_;
  // Greys out compression for the resident formats it does not code (#591),
  // and the level while compression is off.
  void enableCompress();
  juce::ToggleButton loadTicks_{TRANS("Click at each 10% while loading")};
  juce::ToggleButton reopen_{TRANS("Reopen the last organ when Masterpiece starts")};
  juce::ToggleButton fullScreenStart_{TRANS("Start Masterpiece in full screen")};
  juce::Label openOnLabel_;
  juce::ComboBox openOn_;
  juce::ToggleButton stopGlow_{TRANS("Glow on drawn stops")};
  juce::ToggleButton faster_{TRANS("Faster audio engine")};
  juce::ToggleButton realtime_{TRANS("Real-time render threads")};
  juce::ToggleButton everyProcessor_{TRANS("Render on every logical processor")};
  // Bound to processors or placed by the system, and how many (#1483).
  juce::ToggleButton bindThreads_{TRANS("Bind render threads to processors")};
  juce::ToggleButton quickSleep_{TRANS("Quick sleep")};
  juce::ToggleButton fullClock_{TRANS("Full processor speed")};
  juce::Label renderThreadsLabel_;
  juce::ComboBox renderThreads_;
  void fillRenderThreads();
  // The limit lowered while the computer falls behind (#1388).
  juce::ToggleButton autoVoices_{TRANS("Automatic limit")};
  // How the organ's wiring is followed: the event network or the classic one.
  juce::ToggleButton portable_{TRANS("Keep a portable copy of this organ")};
  // This organ's own sample cache choice (#1033).
  juce::Label organCacheLabel_;
  juce::ComboBox organCache_;
  juce::TextButton organCacheDelete_{TRANS("Delete this organ's cache")};
  void showOrganCache();
  juce::Label memLimitLabel_;
  juce::ComboBox memLimit_;
  juce::Label memReserveLabel_;
  juce::TextEditor memReserve_;
  void commitMemReserve();
  void fillMemReserve();
  // Fill the memory-limit choices around the current setting.
  void fillMemLimit();
  juce::Label polyphonyLabel_;
  juce::ComboBox polyphony_;
  void fillPolyphony();
  juce::Label memory_;
};

// Room: impulse-response convolution.
class ReverbPanel : public juce::Component, private juce::Timer {
public:
  explicit ReverbPanel(MasterpieceProcessor& p);
  ~ReverbPanel() override;
  void resized() override;

private:
  // The slider follows a knob learned for it; the MIDI button says while it learns.
  void timerCallback() override;
  // What the knob or pedal for the wet level is, and Learn and Clear.
  void midiMenu();

  MasterpieceProcessor& proc_;
  juce::TextButton midi_{TRANS("MIDI")};
  juce::ToggleButton enabled_{TRANS("Impulse-response reverb")};
  juce::TextButton load_{TRANS("Load impulse response...")};
  juce::TextButton clear_{TRANS("Clear")};
  juce::Label irName_;
  juce::Label mixLabel_;
  juce::Slider mix_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  std::unique_ptr<juce::FileChooser> chooser_;

  // The rooms of the output pairs after the first, one row each, shown with
  // two pairs or more (#1140). The room above plays on the first pair.
  struct PairRoom {
    int busId = 0;
    std::unique_ptr<juce::ToggleButton> on;
    std::unique_ptr<juce::TextButton> load;
    std::unique_ptr<juce::Label> name;
    std::unique_ptr<juce::Slider> mix;
  };
  // Rows for the pairs the mixer has now.
  void buildPairRooms();
  // Shows a pair's file, or that it has none.
  void showPairRoom(PairRoom& row);
  // Chooses a file for a pair and turns its room on.
  void choosePairRoom(int busId);
  juce::Label pairsHeading_;
  ScopeTag pairsScope_{SettingScope::AllOrgans};
  std::vector<PairRoom> pairRooms_;
  int pairsShown_ = -1;
};

// Practice: metronome.
class MetronomePanel : public juce::Component, private juce::Timer {
public:
  explicit MetronomePanel(MasterpieceProcessor& p);
  ~MetronomePanel() override;
  void resized() override;

private:
  void timerCallback() override;

  MasterpieceProcessor& proc_;
  // Start and stop, large enough for a quick tap (#1415).
  juce::TextButton enabled_;
  // The tempo a step at a time, beside its slider.
  juce::TextButton minus5_{"-5"}, minus1_{"-1"}, plus1_{"+1"}, plus5_{"+5"};
  juce::Label tempoLabel_, beatsLabel_, levelLabel_, soundLabel_, outputLabel_;
  juce::ComboBox output_;
  void showRunning(bool on);
  juce::Slider tempo_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Slider beats_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Slider level_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::ComboBox sound_;
  juce::Label beat_;
};


// Session: MIDI recorder and player.
class RecorderPanel : public juce::Component, private juce::Timer {
public:
  explicit RecorderPanel(MasterpieceProcessor& p);
  ~RecorderPanel() override;
  void resized() override;

  // The width the panel needs for its widest row of buttons. The window
  // around it is that wide, so a label is never squeezed.
  int preferredWidth();

private:
  void timerCallback() override;
  // The Record button. A take that was never saved is worth keeping, so the
  // player is asked what to do with it before it is thrown away.
  void askBeforeRecording();
  void askBeforeLosingTake(const juce::String& title, const juce::String& yes, std::function<void()> then);

  // One row of buttons, each as wide as its own text. A row that is wider
  // than the panel wraps to a second line; the height it took is returned.
  int placeRow(juce::Rectangle<int> row, std::initializer_list<juce::TextButton*> buttons);

  MasterpieceProcessor& proc_;
  juce::TextButton record_{TRANS("Record")};
  juce::TextButton play_{TRANS("Play")};
  juce::TextButton stop_{TRANS("Stop")};
  juce::TextButton save_{TRANS("Save MIDI...")};
  juce::TextButton load_{TRANS("Load MIDI...")};
  juce::TextButton clear_{TRANS("Clear")};
  // Learn and Clear for the console's Record and Play buttons.
  juce::TextButton midi_{TRANS("MIDI...")};
  // The take as a file for a sequencer or a notation program.
  juce::TextButton saveForSequencer_{TRANS("Save for a sequencer...")};
  juce::ToggleButton markers_{TRANS("Write the registration as markers")};
  void showMidiMenu();
  juce::Label status_;
  std::unique_ptr<juce::FileChooser> chooser_;

  // Audio capture is a separate recording from the MIDI one and they are
  // useful together: the MIDI file is the performance and can be replayed
  // through a different registration, the WAV is what it sounded like.
  juce::Label audioHeading_;
  // Starts at once, in a dated file in the recordings folder (#1080).
  juce::TextButton audioRecord_{TRANS("Record audio")};
  juce::TextButton audioStop_{TRANS("Stop")};
  juce::TextButton audioFolder_{TRANS("Folder...")};
  // Opens the folder with the last take selected, to hear it at once (#1392).
  juce::TextButton audioShow_{TRANS("Show recordings")};
  juce::Label audioStatus_;
  juce::Label audioNote_;
  std::unique_ptr<juce::FileChooser> audioChooser_;
  // The last Record could not open its file; shown until the next try.
  bool audioFailed_ = false;
};

// MIDI: what the console sends and what comes back, plus the learned mapping.
class MidiPanel : public juce::Component, private juce::Timer {
public:
  // Console: the devices, the keyboards' channels and what the console does on
  // every organ, for Settings. Pedals: the console's expression pedals and its
  // crescendo. Organ: this organ's keyboards, for Organ settings. Events: what
  // the console does around playing, its power, lamp, messages and page turns.
  enum class Part { Console, Pedals, Organ, Events };
  MidiPanel(MasterpieceProcessor& p, juce::AudioDeviceManager& devices, Part part);
  ~MidiPanel() override;
  void resized() override;
  void refresh();
  // The height the panel's rows and note need at its present width.
  int contentHeight() const { return contentHeight_; }
  // What the Organ part shows for each manual button, as the player reads it.
  juce::StringArray pistonRows() const;

private:
  void timerCallback() override;

  MasterpieceProcessor& proc_;
  juce::AudioDeviceManager& devices_;
  const Part part_;
  // Shows the rows of this part that the display mode has, and the next one's
  // after More.
  void applyPart();
  MoreButton more_{proc_};
  DisplayMode shownMode_ = DisplayMode::Simple;
  int contentHeight_ = 0;
  juce::Label inputsLabel_, outputsLabel_, keyboardsLabel_;
  std::vector<std::unique_ptr<juce::ToggleButton>> inputs_;
  // One row per playable keyboard: what plays it now, in the words of the
  // manual's own MIDI window, and the button that opens that window -- the
  // one place a manual's MIDI is set, as in GrandOrgue's list of MIDI objects
  // (#850). The row is read only, so it never stands for less than the
  // window holds: a split or a transpose shows here as it is.
  std::vector<Id> keyboardIds_;
  std::vector<std::unique_ptr<juce::Label>> keyboardLabels_;
  std::vector<std::unique_ptr<juce::Label>> keyboardSummaries_;
  std::vector<std::unique_ptr<juce::TextButton>> keyboardMore_;
  // The manual buttons (#90), each in its Controls tab's words.
  std::vector<std::unique_ptr<juce::Label>> pistonLines_;
  juce::Label noPistons_;
  // Fills the rows above from the mapping; true when any text changed
  // height, so the panel lays out again.
  bool showManuals();
  // Which manuals share a channel, said out loud. Sharing one is allowed --
  // it is how a single keyboard plays two divisions -- but a player who did
  // it by accident would otherwise hear two divisions and not know why.
  juce::Label sharedNote_;
  void showSharedChannels();
  // The player's own console: these channels for every organ that has none
  // saved for it.
  juce::TextButton useAsDefault_{TRANS("Copy from this organ")};
  juce::TextButton clearDefault_{TRANS("Clear default")};
  juce::Label defaultNote_;
  void showDefaultConsole();
  // Said on both pages: whether the organ loaded plays on the default channels
  // or on its own, which the default never reaches (D#1909).
  juce::Label ownChannels_, channelsFrom_;
  juce::TextButton useDefault_{TRANS("Use default")};
  void showChannelsFrom();
  // The same default, set here for every organ with none loaded (#634): the
  // pedal and the first manuals, each a channel or none.
  static constexpr int kDefaultRoles = 6;
  juce::Label defaultChannelsLabel_;
  // Whether a manual mapped from now on ignores velocity (#1426).
  juce::ToggleButton newIgnoreVelocity_{TRANS("Ignore velocity on newly mapped manuals")};
  std::array<juce::Label, kDefaultRoles> defaultRoleLabels_;
  std::array<juce::ComboBox, kDefaultRoles> defaultRoleChannels_;
  // The device each one comes from, or any device (#942).
  std::array<juce::ComboBox, kDefaultRoles> defaultRoleDevices_;
  void showDefaultChannels();
  // The console's expression pedals, learned once for every organ (#1389):
  // each organ's swell shoes take them in order.
  juce::Label pedalsLabel_;
  juce::ToggleButton playersCrescendo_{TRANS("Player's crescendo on every organ")};
  // The last row is the crescendo pedal.
  static constexpr int kPedalRows = kConsolePedals + 1;
  static int pedalNumber(int row) { return row < kConsolePedals ? row + 1 : kConsoleCrescendo; }
  std::array<juce::Label, kPedalRows> pedalNames_, pedalSources_;
  std::array<juce::TextButton, kPedalRows> pedalLearn_, pedalClosed_, pedalOpen_, pedalClear_;
  int pedalLearning_ = 0;  // the pedal a learn waits for, its number; 0 none
  int pedalListen_ = 0;
  void showPedals();
  int pedalNameWidth() const;
  void followPedalLearn();
  // The MIDI outputs, a tick box each beside the inputs (#942, #1020): the
  // connected ports, then ticked ports that are disconnected.
  std::vector<std::unique_ptr<juce::ToggleButton>> outputs_;
  juce::Label noOutputs_;
  void showOutputs();
  // The x of the outputs' column beside the inputs, or -1 when they go below.
  static constexpr int kPortColumn = 330;
  int outputColumnX() const;
  juce::ToggleButton feedback_{TRANS("Send stop changes on the MIDI output")};
  // The values the echo sends, lit and dark (#1185): a pad grid's colours.
  juce::Label echoLitLabel_, echoDarkLabel_;
  juce::ComboBox echoLit_, echoDark_;
  void pushEchoValues();
  juce::ToggleButton holdEcho_{TRANS("Send events leave out a console's own message")};
  juce::ToggleButton cancelResets_{
      TRANS("General Cancel also puts the keyboards back on their own manuals")};
  juce::ToggleButton leaveHeld_{TRANS("Stop changes leave the notes already held alone")};
  juce::ToggleButton sustain_{TRANS("Sustain pedal: controller 64 holds the notes let go")};
  juce::ToggleButton noiseFilter_{TRANS("Debounce: when learning, a key counts once held a quarter second")};
  juce::ToggleButton archive_{TRANS("Archive everything played")};
  juce::ComboBox archiveSilence_, archiveSize_, archiveAge_;
  void applyArchive();
  // A learned mapping saves itself; these are for the console builder, and
  // Simple mode leaves them out.
  juce::TextButton clearMap_{TRANS("Clear all mappings")};
  // A GrandOrgue set's MIDI settings, read from GrandOrgue's own settings file
  // for it (#865).
  juce::TextButton fromGrandOrgue_{TRANS("From GrandOrgue...")};
  std::unique_ptr<juce::FileChooser> grandOrgueChooser_;
  void importFromGrandOrgue();
  // Pairing a Bluetooth MIDI keyboard, where the system offers it (#680).
  juce::TextButton bluetooth_{TRANS("Bluetooth MIDI...")};
  // Every learn button on the page works as a console control's MIDI menu
  // does (#634): what it is mapped to, Learn, Clear, and the MIDI window. The
  // button is orange while it learns and green once mapped.
  struct LearnButton {
    juce::TextButton* button;
    MidiTargetKind kind;
    juce::String name;
    juce::String tip;  // the button's own tooltip, before what it is mapped to
  };
  std::vector<LearnButton> learnButtons_;
  void learnMenu(const LearnButton& l);
  void showLearnState();
  // The sequencer pistons have nothing on the console to right-click, because
  // the organ does not declare them — Hauptwerk provides the sequencer and the
  // player maps it. So they get their own learn buttons.
  // Pistons that switch which manual a keyboard plays (#90).
  juce::TextButton learnManuals_{TRANS("Learn manual buttons...")};
  // Console actions a real console's thumb pistons would do. A player whose
  // hands are on the keys cannot reach for a mouse to turn a page.
  juce::Label consoleHeading_;
  juce::Label keyboardsHeading_;
  juce::TextButton learnPageNext_{TRANS("Learn page +")};
  juce::TextButton learnPagePrev_{TRANS("Learn page -")};
  juce::TextButton learnLayout_{TRANS("Learn console size")};
  juce::TextButton learnStopList_{TRANS("Learn panel")};
  juce::TextButton learnKeyboard_{TRANS("Learn keyboard")};
  juce::TextButton learnCombinations_{TRANS("Learn combinations")};
  // A console with no screen: buttons that quit the program or shut the
  // computer down, and a lamp that lights when the organ is ready.
  juce::Label powerHeading_;
  juce::TextButton learnQuit_{TRANS("Learn quit")};
  juce::TextButton learnPowerOff_{TRANS("Learn power off")};
  // The power-off button needs the Remote control tab's permission (#1101):
  // said under the buttons while it is off.
  juce::Label powerOffNeeds_;
  bool powerOffAllowed() const;
  juce::Label lampLabel_;
  juce::ComboBox lampKind_, lampChannel_, lampNumber_;
  void pushReadyLamp();
  // The lamp's own messages, in hex, when it lights and when it goes dark.
  juce::TextEditor lampLit_, lampDark_;
  void pushLampMessages();
  // MIDI messages sent when an organ loads, before anything else.
  juce::Label loadMessageLabel_;
  juce::TextEditor loadMessage_;
  void pushLoadMessage();
  // And when it unloads: before the next loads, and as the program quits.
  juce::Label unloadMessageLabel_;
  juce::TextEditor unloadMessage_;
  juce::TextButton sendLoadMessage_, sendUnloadMessage_;
  void sendNow(juce::TextEditor& field, juce::TextButton& button);
  // Page turns for a score app on a tablet or another program: a piston
  // learned here sends the message chosen beside it on the MIDI output.
  juce::Label scoreHeading_, scoreSendsLabel_;
  juce::TextButton learnScoreBack_{TRANS("Learn score page -")};
  juce::TextButton learnScoreForward_{TRANS("Learn score page +")};
  juce::ComboBox scoreKind_, scoreChannel_;
  juce::TextEditor scoreForward_, scoreBack_;
  void pushScorePage();
  // The recorder's buttons each start and stop: Record a take, Play the last.
  juce::Label mapStatus_;
};

class VoicingPipeDesk;  // Settings.cpp

// Voicing: the player's own adjustments to a rank or a single pipe, the way a
// voicer goes round an organ with a knife and a tuning cone. Rank level here;
// the per-pipe rows are reached by picking a rank and a note.
class VoicingPanel : public juce::Component, private juce::Timer {
public:
  explicit VoicingPanel(MasterpieceProcessor& p);
  ~VoicingPanel() override;
  void resized() override;
  // Under this the pipes' faders grow too short to set: the page scrolls.
  static constexpr int kLeastHeight = 500;
  void refresh();

private:
  void shownChanged();
  // The values named, as kVoicingLevel etc. (VoicingSelection.h), from the
  // sliders to every rank or pipe chosen.
  void pushCurrent(unsigned which);
  void loadCurrentIntoSliders();
  // What the sliders work (#848): the ranks chosen, by rank, stop, division
  // or windchest, and the whole of each, one pipe, or one side of the chest.
  VoicingTarget target() const;
  void fillChoices();
  void chooseRank(Id rankId);
  void updateStatus();
  // The rank or pipe shown, handed to the processor for the MIDI steps and
  // the test note (#637).
  void pushTarget();
  void midiMenu();
  void timerCallback() override;

  MasterpieceProcessor& proc_;
  juce::Label heading_;
  juce::ComboBox chooseBy_;  // rank, stop, division, windchest, perspective
  juce::ComboBox rank_;      // the rank, stop, division or windchest
  std::vector<std::vector<Id>> choiceRanks_;  // the ranks of each item in rank_
  // Off, the keys played with the test note leave the pipe chosen where it
  // is, so its neighbours can be heard beside it.
  juce::ToggleButton keysChoose_{TRANS("Keys choose the note")};
  // A key plays this rank alone, the next key stops it.
  juce::ToggleButton testNote_{TRANS("Test note")};
  juce::TextButton midi_{TRANS("MIDI")};
  juce::TextButton tremulants_{TRANS("Tremulant rate...")};  // D#1780
  uint32_t shownSteps_ = 0;
  uint32_t shownKeys_ = 0;  // the processor's key count, as last followed
  juce::Label scopeLabel_;
  juce::ComboBox scope_;   // the whole rank, one note of it, or one side of the chest
  juce::Label noteLabel_;
  juce::Slider note_{juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft};
  // Every pipe of the rank at once, in a window of its own (#849).
  // Every fader stands upright at a fixed size, so a wide window keeps them
  // together as on a desk (#1188).
  juce::Label gainLabel_, tuneLabel_;
  juce::Slider gain_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  juce::Slider tune_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  // The two shelves of the rank's EQ (RankEq.h), heard at once; a pipe's own
  // shelves with One pipe.
  juce::Label brightLabel_, bassLabel_;
  juce::Slider bright_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  juce::Slider bass_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  // Where the rank stands: pan and stereo width, heard at once. A division's
  // EQ, pan and width are on the mixer (#1188).
  juce::Label panLabel_, spreadLabel_, widthLabel_, releaseLabel_;
  // The C side to the left and the C# side to the right (#1820).
  juce::Slider spread_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  ReleaseTailSlider release_;  // the longest release of the ranks chosen (#1784)
  juce::Slider pan_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  juce::Slider width_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  // Every pipe of the rank on the page (#1188): the rank's own level or
  // tuning at the left, then a fader per pipe, lowest note first, a gap
  // between octaves. A click on a pipe's fader chooses that pipe above.
  juce::Label pipesLabel_, deskFieldLabel_;
  juce::ComboBox deskField_;  // level or tuning
  juce::TextButton rankEq_{TRANS("Rank EQ...")};  // the chosen ranks' EQ (#1771)
  juce::TextButton pipeEq_{TRANS("Pipe EQ...")};  // the chosen pipe's own EQ (#1453)
  juce::Label rankFaderLabel_;
  juce::Slider rankFader_{juce::Slider::LinearVertical, juce::Slider::TextBoxBelow};
  juce::TextButton fill_{TRANS("Fill between")};  // the pipes between the marked ones (#1821)
  void fillPipes();
  std::unique_ptr<VoicingPipeDesk> desk_;
  juce::Viewport deskView_;
  VoicingField deskField() const;
  void refreshDesk();
  void setDeskRange();
  juce::TextButton abSwap_{"A / B"};
  juce::TextButton abCopy_{TRANS("Copy to other")};
  // The rank shown, its voicing given to other ranks (#1390).
  juce::TextButton copyTo_{TRANS("Copy to ranks...")};
  void copyToMenu();
  juce::TextButton resetOne_{TRANS("Reset this")};
  juce::TextButton resetAll_{TRANS("Reset everything")};
  juce::Label status_;
  juce::Label note2_;
  std::vector<Id> rankIds_;
  ShownWatcher shown_{*this, [this] { shownChanged(); }};
};

// The mixer: the player's outputs, where the ranks play, and a strip for each
// output and each source (division, perspective, mix). The ranks are routed
// in the Rank routing window and levelled on the Voicing tab (#1023).
class MixerPanel : public juce::Component, private juce::Timer {
public:
  // Outputs: the outputs every organ plays through, their count, levels and
  // the one ranks play through by default (Settings > Audio). Organ: the
  // strips of this organ's divisions, perspectives and mixes, and the master
  // volume (Organ settings > Audio).
  enum class Part { Outputs, Organ };
  explicit MixerPanel(MasterpieceProcessor& p, Part part = Part::Organ);
  ~MixerPanel() override;
  void resized() override;
  // The Outputs page shows each output's channels between the count and the
  // strips; it scrolls when the window is shorter than all of them.
  void setMiddle(juce::Component& c, std::function<int()> height);
  int contentHeight() const;
  // Rebuild the strips. The organ's lists only exist once it is loaded, so
  // this cannot happen in the constructor.
  void refresh();
  // The strips are those of the organ and the outputs as they are now.
  bool settled() const { return made_ == signature(); }

private:
  void showRouting();
  void setBusCount(int buses);
  // The live levels (LiveLevels.h): a channel strip for each output, division,
  // group and mix, with its fader, meter, mute and solo, and a MIDI button
  // to learn a knob or pedal for its level. They follow MIDI and the control
  // API on a timer.
  struct Fader {
    MidiTargetKind kind = MidiTargetKind::None;
    Id id = 0;     // the MIDI target's id
    int index = 0; // the place in the processor's list
    // Further places the strip moves with its own: the Noises strip holds
    // every division of noises alone.
    std::vector<int> more;
    std::unique_ptr<ChannelStrip> strip;
  };
  static LiveLevels::Strip stripOf(MidiTargetKind kind);
  void timerCallback() override;
  void addFader(std::vector<Fader>& into, MidiTargetKind kind, Id id, int index, const juce::String& name,
                const juce::String& tooltip = {});
  int faderLevel(const Fader& f) const;
  void setFaderLevel(const Fader& f, int value);
  void faderMidiMenu(Fader& f);
  // A box to type the values a level's pedal sends closed and open.
  void askPedalRange(MidiTargetKind kind, Id id);
  std::vector<Fader> pairFaders_, divisionFaders_, groupFaders_, mixFaders_;
  // The strips in tabs, one kind at a time: divisions, perspectives or
  // windchest groups, mixes, outputs. Each tab has the full width.
  enum class Source { Divisions, Groups, Mixes, Outputs };
  struct SourceTabs : juce::TabbedButtonBar {
    SourceTabs() : juce::TabbedButtonBar(juce::TabbedButtonBar::TabsAtTop) {}
    std::function<void(int)> onChange;
    std::function<void(int)> onPopup;
    void currentTabChanged(int index, const juce::String&) override {
      if (onChange) onChange(index);
    }
    void popupMenuClickOnTab(int index, const juce::String&) override {
      if (onPopup) onPopup(index);
    }
  };
  // Between the output count and the strips: each output's channels.
  juce::Component* middle_ = nullptr;
  std::function<int()> middleHeight_;
  static constexpr int kTabRow = 26;
  SourceTabs sources_;
  std::vector<Source> sourceOfTab_;
  Source shownSource_ = Source::Divisions;
  std::vector<Fader>& sourceFaders(Source s);
  const std::vector<Fader>& sourceFaders(Source s) const {
    return const_cast<MixerPanel*>(this)->sourceFaders(s);
  }
  static Source sourceOfKind(MidiTargetKind kind);
  juce::String sourceName(Source s) const;
  void fillSourceTabs();
  // A tab in a window of its own (#1023), as a console panel detaches: its
  // strips move into the window and come back to the tabs when it closes.
  // The windows last while this page does.
  class StripWindow;
  std::array<std::unique_ptr<StripWindow>, 4> stripWindows_;
  bool isDetached(Source s) const;
  void setDetached(Source s, bool on);
  juce::Component& holderFor(Source s);
  void layOutStrips(Source s, juce::Viewport& view, juce::Component& holder);
  juce::TextButton detach_{TRANS("Own window")};
  juce::Label emptySource_;  // a tab with no strips says how to make them
  // Every kind side by side, each under its title, while they all fit the
  // width; the tabs while they do not (#1188).
  bool allInView_ = false;
  std::array<juce::Label, 4> sectionTitles_;
  std::vector<Source> sectionsWithStrips() const;
  int stripsWidth(const std::vector<Source>& sections) const;
  void layOutAll();
  // A mix strip's menu: rename, remove.
  void mixMenu(int mixId);
  // The master volume's strip, the top bar's fader again, after the outputs.
  void addMasterFader();
  static bool isMaster(const Fader& f) { return f.kind == MidiTargetKind::MasterVolume; }
  // A mix's destination, as a division's: every rank of the mix at once.
  std::vector<std::unique_ptr<juce::ComboBox>> mixDests_;
  std::vector<int> mixIdOf_;  // per mix strip, the mix's id
  bool rankInMix(size_t row, int mixId) const;
  // The mixes were made, changed or removed: their strips are made again.
  void mixesChanged();
  // A perspective's, a windchest group's or a division's destination: chosen
  // here, it moves every rank of it; it shows the destination while they all
  // share one. A destination is a pair or a speaker group.
  std::vector<std::unique_ptr<juce::ComboBox>> groupPairs_;
  std::vector<std::unique_ptr<juce::ComboBox>> divisionDests_;
  // per division strip, the live division indices it moves
  std::vector<std::vector<int>> divisionIndexOf_;
  void fillGroupPairs();
  void showGroupPairs();
  // A destination box's items: the default, the outputs, then the speaker
  // groups, whose item ids start at kGroupItem.
  static constexpr int kDefaultItem = 900;
  static constexpr int kGroupItem = 1000;
  void fillDestinations(juce::ComboBox& box) const;
  int destinationItem(Id rankId) const;
  void sendRanks(const std::function<bool(size_t)>& which, int item);
  // The output count, the speaker groups, an output's channels or name, or
  // the default changed: every box and fader follows.
  void outputsChanged();
  // The routes changed in the Rank routing window.
  void routesChanged();

  MasterpieceProcessor& proc_;
  const Part part_;
  // What the strips were made from: another page can add an output, a speaker
  // group or a mix while this one is out of sight.
  juce::String made_;
  juce::String signature() const;
  juce::Label busesLabel_;
  juce::ComboBox busCount_;
  // Where every rank without a route of its own plays, on every organ.
  juce::Label defaultLabel_;
  juce::ComboBox defaultDest_;
  juce::Label status_;
  // Where each output plays: its device channels, and whether the device has them.
  juce::Label outputs_;
  void showOutputs();
  juce::ToggleButton narrow_{TRANS("Narrow strips")};
  juce::TextButton reset_{TRANS("All to the default")};
  // The open tab's strips, scrolling when they outgrow the window.
  juce::Viewport busViewport_;
  juce::Component busHolder_;
  // Every rank, and per rank its destination as a box item: kDefaultItem,
  // an output, or kGroupItem + a speaker group. The rank levels themselves
  // are on the Voicing tab.
  std::vector<Id> rankIds_;
  std::vector<int> rankDest_;
};

// The console's own text display: the little 32-character panel on the jamb
// that tells the player what the keys cannot. Its own tab rather than a corner
// of the MIDI page, because the framing bytes belong to the player's hardware
// and typing them in needs room to see what you are doing.
// Where the log is, and the two detailed logs a report may ask for, without
// the command line (#53: starting a program with flags is awkward on macOS).
// Both last until Masterpiece is closed.
// A phone or a tablet has no command line and no folder to open, so the tab
// also checks what a report needs and gives it as text to copy or send: the
// program and the device, each folder Masterpiece writes to, the audio, the
// organ, and every document the Files app has lent (#197). Then the organ's
// wind system and tremulants as the program read them.
juce::String diagnosticsReport(MasterpieceProcessor& p);

// An output as a speaker group's tick shows it: its number, then its name
// when the player gave it one (#1364).
juce::String outputTickText(const MixerConfig& mixer, int busId);

class LogPanel : public juce::Component, private juce::Timer {
public:
  LogPanel(MasterpieceProcessor& p, juce::AudioDeviceManager* devices);
  void resized() override;
  // The height its rows and the report need.
  int contentHeight() const;

private:
  static constexpr int kReportHeight = 200;
  void timerCallback() override;
  void shownChanged();
  // Disk streaming and latency, as streamLatencyReport() gives them (#1455).
  juce::String streamLatency() const;
  // The report, the logs, the settings and the counters in one .zip.
  void exportDiagnostics();
  void runChecks();
  // The checks, then the end of the log.
  juce::String reportWithLog();

  MasterpieceProcessor& proc_;
  juce::AudioDeviceManager* devices_ = nullptr;
  juce::Label about_;
  juce::Label live_;
  juce::TextButton export_{TRANS("Export the diagnostics")};
  std::unique_ptr<juce::FileChooser> chooser_;
  juce::TextButton open_{TRANS("Open the log folder")};
  juce::TextButton check_{TRANS("Run the checks")};
  juce::TextButton copy_{TRANS("Copy the report")};
  juce::TextButton send_{TRANS("Send the report and the log")};
  // The performance check on the generated organ, silent.
  juce::TextButton silentCheck_{TRANS("Automatic setup")};
  std::unique_ptr<juce::DocumentWindow> benchWindow_;
  juce::TextEditor report_;
  juce::ScopedMessageBox sending_;
  juce::ToggleButton midi_{TRANS("Log every MIDI message and what became of it")};
  juce::ToggleButton releases_{TRANS("Log every key release: the release played, its length and start")};
  std::vector<std::unique_ptr<juce::ToggleButton>> logTypes_;  // one per log type but MIDI (#1423)
  juce::ToggleButton updates_{TRANS("Check for updates daily")};
  ShownWatcher shown_{*this, [this] { shownChanged(); }};
};

// The control API and the web console it serves (src/mp_api): on or off, the
// port, whether the network may change anything, and a token.
class RemotePanel : public juce::Component, private juce::Timer {
public:
  explicit RemotePanel(MasterpieceProcessor& p);
  void resized() override;
  int contentHeight() const;

private:
  void apply();
  void timerCallback() override;
  MasterpieceProcessor& proc_;
  juce::Label heading_, portLabel_, tokenLabel_, status_, oscPortLabel_;
  juce::ToggleButton enable_{TRANS("Serve the web console and the control API on this network")};
  juce::ToggleButton write_{TRANS("Allow changes from the network")};
  juce::ToggleButton power_{TRANS("Allow quitting Masterpiece and shutting the computer down")};
  juce::ToggleButton local_{TRANS("This computer only")};
  juce::ToggleButton sysex_{TRANS("Answer the same requests over MIDI (System Exclusive)")};
  juce::ToggleButton osc_{TRANS("Answer the same requests over OSC")};
  juce::TextEditor port_, token_, oscPort_;
  juce::TextButton open_{TRANS("Open in the browser")};
  MoreButton more_{proc_};
  DisplayMode shownMode_ = DisplayMode::Simple;
};

class DisplayPanel : public juce::Component, private juce::Timer {
public:
  explicit DisplayPanel(MasterpieceProcessor& p);
  ~DisplayPanel() override;
  void resized() override;
  int contentHeight() const;

private:
  void timerCallback() override;
  void rebuild();
  void showWidth();

  MasterpieceProcessor& proc_;
  juce::Label heading_;
  juce::Label note_;
  juce::ToggleButton enable_{TRANS("Drive a console display")};
  juce::Label idLabel_;
  juce::Slider id_{juce::Slider::IncDecButtons, juce::Slider::TextBoxLeft};
  juce::Label widthLabel_;
  juce::ComboBox width_;
  juce::Label colourLabel_;
  juce::ComboBox colour_;
  juce::Label headerLabel_;
  juce::TextEditor header_;
  juce::Label linesLabel_;
  std::array<std::unique_ptr<juce::ComboBox>, 4> lines_;
  // What the hardware would read, shown before it is sent: the truncation is
  // the part a player needs to see.
  juce::Label previewLabel_;
  juce::Label preview_;
  juce::TextButton send_{TRANS("Send to display")};
};

// The language the program speaks. Applies at the next start: every window is
// built with its words already in place, and rebuilding the open ones to
// follow a change would lose where the player was.
class LanguagePanel : public juce::Component {
public:
  explicit LanguagePanel(MasterpieceProcessor& p);
  void resized() override;
  // The height its rows take, laid out as resized() places them.
  static int contentHeight();

private:
  MasterpieceProcessor& proc_;
  juce::Label heading_;
  juce::ComboBox language_;
  // Said on the tab, as well as in the tooltip (#634).
  juce::Label note_;
  juce::Label sizeLabel_, fontLabel_;
  juce::ComboBox size_, font_;
  // The style (#1751) and its parts, applied at once, and styles of the
  // player's own, saved and deleted here. The list of styles holds the
  // built-in ones by id from 1, the saved ones by id from kSavedStyle.
  static constexpr int kSavedStyle = 1001;
  juce::Label presetLabel_, coloursLabel_, controlsLabel_, shapeLabel_, buttonColoursLabel_;
  juce::ComboBox preset_, colours_, controls_, shape_, buttonColours_;
  juce::ToggleButton roundPistons_;
  juce::TextButton saveStyle_, deleteStyle_;
  std::unique_ptr<juce::AlertWindow> namePrompt_;
  StyleParts chosenParts() const;
  // The parts of the list's entry `id`, or nothing for an unknown id.
  std::optional<StyleParts> presetParts(int id) const;
  // Shows `parts` in the boxes, and in the list the entry `prefer` when it
  // has them, else the one chosen before, else the first that has them, else
  // "Custom".
  void showParts(const StyleParts& parts, int prefer = 0);
  void applyParts(const StyleParts& parts, int prefer = 0);
  void saveStyleAs();
  void saveStyle(const juce::String& name);
  // The codes behind the list, by item id minus 3. Ids 1 and 2 are the system
  // default and English.
  std::vector<juce::String> codes_;
};

// The Settings tabs' names in a narrow window. JUCE narrows every tab by the
// same factor, and a word wider than its tab lost its last letters
// ("Performanc"). While the tabs do not fit, each gets its longest word, with
// a name of two words on two lines, and the rest of the bar is shared out as
// the names would like it.
class TabNamesLook : public FollowingLook {
public:
  int getTabButtonBestWidth(juce::TabBarButton& button, int tabDepth) override;
  // The narrowest the tab can be with every word of its name whole.
  static int longestWordWidth(juce::TabBarButton& button, int tabDepth);
};

// A "?" at the right end of a window's tab bar (#1287): the manual, at the
// section of the tab in front. Pages are paths under the documentation site,
// "guide/organ-settings.html#loading", by the tab's name as shown.
class TabHelpButton : public juce::TextButton {
public:
  TabHelpButton(juce::TabbedComponent& tabs, std::map<juce::String, juce::String> pages, juce::String fallback);
  // Call after the tabs are laid out: the bar is shortened by the button's
  // width and the button put in its place.
  void place();

private:
  juce::TabbedComponent& tabs_;
  std::map<juce::String, juce::String> pages_;
  juce::String fallback_;
};

// The General tab: the program's own settings, then its language, text size
// and font, which were a tab of their own (Preferences) with three controls.
// Every setting of both is here, as it was.
class GeneralTab : public juce::Component {
public:
  GeneralTab(EnginePanel& general, LanguagePanel& language, LockPanel& lock);
  // The height both need. Asked again whenever General's rows change (its
  // display mode shows more or fewer): the language rows follow it.
  int contentHeight();
  void resized() override;

private:
  // Lays both out at the tab's width; returns General's height.
  int place();
  EnginePanel& general_;
  LanguagePanel& language_;
  LockPanel& lock_;
};

// The pages of the two windows' Audio sections, and for pictures.
std::unique_ptr<juce::Component> makeOutputEqPanel(MasterpieceProcessor& p, int busId);
std::unique_ptr<juce::Component> makeRankRoutingPanel(MasterpieceProcessor& p);
std::unique_ptr<juce::Component> makeDivisionEqPanel(MasterpieceProcessor& p);
std::unique_ptr<juce::Component> makeCrossoverPanel(MasterpieceProcessor& p);
std::unique_ptr<juce::Component> makeSpeakerGroupsPanel(MasterpieceProcessor& p);
std::unique_ptr<juce::Component> makeSpeakerChannelsPanel(MasterpieceProcessor& p);
// The EQ of these ranks, as Rank EQ... on the Voicing tab opens it, for pictures.
std::unique_ptr<juce::Component> makeRankEqPanel(MasterpieceProcessor& p, std::vector<Id> ranks);

// Settings > Sample loading: how samples are held, for every organ or as this
// organ's own copy, with the three buttons that say which (D#1214).
class SampleLoadingPage : public juce::Component {
public:
  explicit SampleLoadingPage(MasterpieceProcessor& p);
  ~SampleLoadingPage() override;
  void resized() override { frame_.setBounds(getLocalBounds()); }
  EnginePanel& panel() { return panel_; }
  ScopedTab& frame() { return frame_; }

private:
  void saveForAll();
  MasterpieceProcessor& proc_;
  EnginePanel panel_;
  ScrollHost scroll_{panel_, 0, [this] { return panel_.contentHeight(); }};
  FooterHost body_{scroll_, panel_.footer(), EnginePanel::kFooterHeight};
  ScopedTab frame_;
};

// Asks to load the organ again when a change made rebuilds its cache; not
// accepted, `reopen` brings the settings back, where it can be undone.
void askCacheRebuild(std::function<void()> reload, std::function<void()> reopen);

class SettingsWindow : public juce::Component {
public:
  // Without a device manager (a plugin) there are no pages for the audio
  // device and the MIDI ports: the host owns them.
  SettingsWindow(MasterpieceProcessor& p, juce::AudioDeviceManager* devices);
  ~SettingsWindow() override;
  // Open on the page or the section of this name ("Audio"), when there is
  // one. Without one the window opens on the page it was last closed on
  // (#591).
  void showTab(const juce::String& name);
  juce::String currentTab() const { return tabs_.currentTab(); }
  juce::StringArray pages() const { return tabs_.pages(); }
  void resized() override;

  // Run once the window has closed, on the message thread: an organ's first
  // load waits here for its engine settings.
  std::function<void()> onClosed;
  // Loads the organ again, and opens this window again: asked for when it
  // closes with a change that rebuilds the cache.
  std::function<void()> onReload, onReopen;
  void paint(juce::Graphics& g) override;

  // The sections with their pages, for the Settings menu.
  static std::vector<std::pair<juce::String, juce::StringArray>> sections(bool standalone);

private:
  // Settings: the program, the computer and the player's console, the same
  // for every organ, and the two groups of settings an organ can keep a copy
  // of its own of: Sample loading and the combination buttons. What belongs
  // to one organ alone is OrganSettingsWindow (#637, D#1214).
  MasterpieceProcessor& proc_;
  TabNamesLook tabNamesLook_;
  // The output device and MIDI inputs: the toolbar's Audio window, which is
  // set up once and seldom visited again (#276).
  std::unique_ptr<juce::Component> audio_;
  std::unique_ptr<ScrollHost> audioScroll_;  // after audio_: it goes first
  RebuiltPage speakerChannels_;
  MixerPanel outputs_;  // after speakerChannels_, which it shows
  ScrollHost outputsScroll_{outputs_, 0, [this] { return outputs_.contentHeight(); }};
  RebuiltPage speakerGroups_, outputEq_, crossover_;
  std::unique_ptr<juce::Component> defaultEq_;
  std::unique_ptr<ScrollHost> defaultEqScroll_;  // after defaultEq_: it goes first
  std::unique_ptr<MidiPanel> midi_;
  std::unique_ptr<ScrollHost> midiScroll_;  // after midi_: it goes first
  std::unique_ptr<MidiPanel> pedals_;
  std::unique_ptr<ScrollHost> pedalsScroll_;
  std::unique_ptr<MidiPanel> events_;
  std::unique_ptr<ScrollHost> eventsScroll_;  // after events_: it goes first
  MidiListPanel programButtons_, combinationButtons_;
  juce::String sharedButtons_;  // the console's combination buttons as the window opened
  RebuiltPage controllers_;
  EnginePanel performance_;
  ScrollHost performanceScroll_{performance_, 0, [this] { return performance_.contentHeight(); }};
  EnginePanel general_;
  LanguagePanel language_;
  LockPanel lock_;
  GeneralTab generalTab_{general_, language_, lock_};  // after the three: it holds them
  ScrollHost generalScroll_{generalTab_, 0, [this] { return generalTab_.contentHeight(); }};
  SampleLoadingPage loading_;
  DisplayPanel display_;
  ScrollHost displayScroll_{display_, 0, [this] { return display_.contentHeight(); }};
  LogPanel log_;
  ScrollHost logScroll_{log_, 0, [this] { return log_.contentHeight(); }};
  std::unique_ptr<RemotePanel> remote_;
  std::unique_ptr<ScrollHost> remoteScroll_;  // after remote_: it goes first
  std::vector<std::unique_ptr<ScopedTab>> scoped_;
  SectionTabs tabs_{juce::Colour(0xff1b1e24)};  // after its pages: it goes first
  std::unique_ptr<TabHelpButton> help_;  // last: it points at tabs_
};

} // namespace mp::ui
