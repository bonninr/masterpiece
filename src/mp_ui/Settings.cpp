#include "Settings.h"
#include "FineCents.h"
#include "LaunchJob.h"
#include "Styles.h"
#include "PerformanceCheckWindow.h"
#include "CalloutGrip.h"
#include "../mp_audio/DataFolder.h"
#include "../mp_audio/MidiPorts.h"
#include "../mp_audio/SystemMemory.h"
#include "../mp_core/OrganStructure.h"

#include <array>
#include <cmath>
#include <map>
#include <set>
#include <iterator>
#include <limits>

#include "EqBandStrip.h"
#include "ControllersWindow.h"
#include "ManualDialog.h"
#include "MidiEventDialog.h"
#include "OrganSettings.h"
#include "../mp_control/GrandOrgueMidi.h"
#include "../mp_core/Perspectives.h"
#include "../mp_core/RankMatrix.h"
#include "Ui.h"
#include "UpdateCheck.h"
#include "Mobile.h"
#include "TextRoom.h"
#include "../mp_audio/Translations.h"
#include "../mp_audio/EqText.h"
#include "../mp_audio/SpeakerCorrections.h"

namespace mp::ui {
namespace {

// A compression level's item in the list: light, medium, maximum, lossy
// light, lossy max.
// The memory box's item for settings that match none of its presets.
constexpr int kCustomMemory = 5;
int levelItem(SplitRiceLevel level, LossyLevel lossy = LossyLevel::None) { return static_cast<int>(compressPreset(level, lossy)) + 1; }

// The sample cache's files in a folder: one per organ or a single one, and
// the part file of a write that stopped.
juce::Array<juce::File> sampleCacheFiles(const juce::File& dir) {
  juce::Array<juce::File> files;
  if (!dir.isDirectory()) return files;
  dir.findChildFiles(files, juce::File::findFiles, false, "samples*.mpcache");
  dir.findChildFiles(files, juce::File::findFiles, false, "samples*.mpcache.part");
  return files;
}

void styleLabel(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
}

// A rank as the Outputs and Voicing tabs name it (#634): its name, with its
// number in the definition only where another rank has the same name, and
// the number alone where it has none.
juce::String rankTitle(const OrganModel& m, Id rankId) {
  const auto it = m.ranks.find(rankId);
  const juce::String number(static_cast<int>(rankId));
  if (it == m.ranks.end() || it->second.name.empty()) return number;
  int same = 0;
  for (const auto& [id, r] : m.ranks)
    if (r.name == it->second.name) ++same;
  const juce::String name(it->second.name);
  return same > 1 ? name + " (" + number + ")" : name;
}

void styleNote(juce::Label& l, const juce::String& text) {
  l.setText(text, juce::dontSendNotification);
  l.setColour(juce::Label::textColourId, juce::Colours::grey);
  l.setJustificationType(juce::Justification::topLeft);
  l.setFont(juce::Font(juce::FontOptions(12.0f)));
}

// The height a label's text takes wrapped to this width, with a line spare.
int wrappedHeight(const juce::Label& l, int width) {
  juce::AttributedString s(l.getText());
  s.setFont(l.getFont());
  juce::TextLayout layout;
  const auto border = l.getBorderSize();
  layout.createLayout(s, static_cast<float>(width - border.getLeftAndRight()));
  return static_cast<int>(std::ceil(layout.getHeight() + l.getFont().getHeight())) +
         border.getTopAndBottom();
}

constexpr int kRow = 28;
// The Release length choices, in milliseconds; 0 keeps each release whole.
// The two shortest are a tracker action's quick release.
constexpr int kReleaseLengthsMs[] = {0, 150, 300, 500, 1000, 1500, 2000, 3000, 4000};
constexpr int kReleaseLengthCount = static_cast<int>(std::size(kReleaseLengthsMs));
constexpr int kGap = 6;

// The recorder's buttons are sized from their own text (#429): a fixed width
// that fits the English label squeezed the French one, whose words are
// longer.
constexpr int kMargin = 12;         // the panel's own margin
constexpr int kMinButtonWidth = 70; // narrower than this and it stops looking like a button
constexpr int kButtonPadding = 12;  // the room the text has inside the button

// The font a text button of this height is drawn with: the look and feel's
// own choice, which is the font the button will draw its text in.
juce::Font buttonFont(juce::TextButton& button, int height) {
  return button.getLookAndFeel().getTextButtonFont(button, height);
}

// The width a button needs for its text: the text measured in the button's
// font, with the padding around it, and never below the minimum.
int buttonWidth(const juce::TextButton& button, const juce::Font& font) {
  const int text = juce::GlyphArrangement::getStringWidthInt(font, button.getButtonText());
  return juce::jmax(kMinButtonWidth, text + 2 * kButtonPadding);
}

// The width a row of buttons takes.
int rowWidth(std::initializer_list<juce::TextButton*> buttons, const juce::Font& font) {
  int total = 0;
  for (auto* b : buttons) total += buttonWidth(*b, font) + kGap;
  return total > 0 ? total - kGap : 0; // no gap after the last button
}

// The combo box's ids for the resident formats. Twenty bits sits at 4: the
// other three keep the ids they had, so a saved choice still means the same
// thing.
int storageItemId(SampleStorage s) {
  switch (s) {
    case SampleStorage::Int16: return 2;
    case SampleStorage::Int20: return 4;
    case SampleStorage::Float32: return 3;
    case SampleStorage::Int24: break;
  }
  return 1;
}

SampleStorage storageOfItem(int id) {
  switch (id) {
    case 2: return SampleStorage::Int16;
    case 4: return SampleStorage::Int20;
    case 3: return SampleStorage::Float32;
    default: break;
  }
  return SampleStorage::Int24;
}

} // namespace

// ---------------------------------------------------------------- engine

EnginePanel::EnginePanel(MasterpieceProcessor& p, Part part) : proc_(p), part_(part) {
  // Before a single control is wired: what Revert goes back to.
  capture();
  addChildComponent(more_);
  more_.onShow = [this] {
    applyPart();
    resized();
    timerCallback();  // the tab around it takes the new height
  };
  addAndMakeVisible(programCouplers_);
  programCouplers_.setToggleState(openProgramCouplers_, juce::dontSendNotification);
  programCouplers_.onClick = [this] {
    proc_.setProgramCouplers(programCouplers_.getToggleState());
  };
  for (auto* b : {&simpleWav_, &wind_, &bellows_, &tremulant_, &enclosure_, &voicing_,
                  &originalPitch_}) {
    addAndMakeVisible(*b);
    b->onClick = [this] { pushSwitches(); };
  }

  const auto sw = proc_.engineSwitch();
  simpleWav_.setToggleState(sw.simpleWavOnly, juce::dontSendNotification);
  wind_.setToggleState(sw.enableWindModel, juce::dontSendNotification);
  bellows_.setToggleState(sw.enableBellowsBoard, juce::dontSendNotification);
  tremulant_.setToggleState(sw.enableTremulant, juce::dontSendNotification);
  enclosure_.setToggleState(sw.enableEnclosure, juce::dontSendNotification);
  voicing_.setToggleState(sw.enableVoicing, juce::dontSendNotification);
  originalPitch_.setToggleState(sw.playAtOriginalOrganPitch,
                               juce::dontSendNotification);
  enableSwitches();

  // The profile is the control most players should ever need. It is first on
  // the panel and it moves all four settings below it; those stay visible
  // because someone who knows their machine should not have to accept a
  // profile to get at them.
  addAndMakeVisible(profileLabel_);
  styleLabel(profileLabel_, TRANS("Memory"));
  addAndMakeVisible(profile_);
  // From the most memory to the least. The first three hold every sample as
  // it was recorded; what else shapes the size has a choice of its own below.
  profile_.addItem(TRANS("Uncompressed"), 1);
  profile_.addItem(TRANS("Adaptive compression"), 2);
  profile_.addItem(TRANS("Full compression"), 3);
  profile_.addItem(TRANS("Lossy compression"), 4);
  profile_.addItem(TRANS("Custom"), kCustomMemory);
  profile_.onChange = [this] {
    if (applyingProfile_) return;
    if (profile_.getSelectedId() != kCustomMemory) applyProfile(profile_.getSelectedId());
  };

  addAndMakeVisible(preloadLabel_);
  styleLabel(preloadLabel_, TRANS("Preload"));
  addAndMakeVisible(preload_);
  // Two real choices. An attack's head is always extended to the end of its
  // sustain loop, and in an organ sample the loop runs nearly to the end of
  // the file, so a second or two past it, or a share of the file, came to
  // the same thing as the loop alone. The seconds an earlier version
  // offered are still shown while they are in force.
  preload_.addItem(TRANS("Whole samples"), 1);
  preload_.addItem(TRANS("First loop"), 4);
  showPreload(proc_.preloadHeadFrames());
  preload_.onChange = [this] {
    const int id = preload_.getSelectedId();
    if (id == 2 || id == 3) return;  // an earlier version's choice, left as it is
    proc_.setPreloadHeadFrames(id == 4 ? 1 : 0);
    syncProfile();
  };

  addAndMakeVisible(storageLabel_);
  styleLabel(storageLabel_, TRANS("Bits per sample"));
  addAndMakeVisible(storage_);
  storage_.addItem(TRANS("As recorded"), 1);
  storage_.addItem(TRANS("20-bit"), 4);
  storage_.addItem(TRANS("16-bit"), 2);
  storage_.addItem(TRANS("32-bit float"), 3);
  storage_.setSelectedId(storageItemId(proc_.sampleStorage()), juce::dontSendNotification);
  storage_.onChange = [this] {
    proc_.setSampleStorage(storageOfItem(storage_.getSelectedId()));
    enableCompress();
    syncProfile();
  };

  // Converting on the way in, rather than once per voice on the way out. A
  // set recorded at 96 kHz and played through a 48 kHz device is otherwise
  // held at twice the size it needs. Converting up is never offered: it
  // invents nothing and costs the memory anyway.
  addAndMakeVisible(rateLabel_);
  styleLabel(rateLabel_, TRANS("Sample rate"));
  addAndMakeVisible(rate_);
  rate_.addItem(TRANS("As recorded"), 1);
  rate_.addItem(TRANS("48 kHz"), 2);
  rate_.addItem(TRANS("44.1 kHz"), 3);
  const auto hz = proc_.loadSampleRate();
  rate_.setSelectedId(hz >= 47000.0 && hz <= 49000.0   ? 2
                      : hz >= 43000.0 && hz <= 45000.0 ? 3
                                                       : 1,
                      juce::dontSendNotification);
  rate_.onChange = [this] {
    const int id = rate_.getSelectedId();
    proc_.setLoadSampleRate(id == 2 ? 48000.0 : id == 3 ? 44100.0 : 0.0);
  };

  // Which releases, and how much of each: for a set played in a room with
  // its own reverberation, under an impulse response, or on a small machine.
  addAndMakeVisible(releasesLabel_);
  styleLabel(releasesLabel_, TRANS("Releases"));
  addAndMakeVisible(releases_);
  releases_.addItem(TRANS("Organ default"), 1);
  releases_.addItem(TRANS("Longest only"), 2);
  releases_.addItem(TRANS("Shortest only"), 3);
  releases_.addItem(TRANS("None"), 4);
  releases_.setSelectedId(static_cast<int>(proc_.releaseChoice()) + 1, juce::dontSendNotification);
  releases_.setTooltip(TRANS("Which of each pipe's releases are loaded. Many organs record a short "
                             "and a long release for each pipe; one of them uses less memory and "
                             "loads faster."));
  releases_.setTooltip(releases_.getTooltip() + "\n\n" + TRANS("None: notes fade when let go."));
  releases_.onChange = [this] {
    proc_.setReleaseChoice(static_cast<SampleLibrary::ReleaseChoice>(releases_.getSelectedId() - 1));
    syncProfile();
  };
  addAndMakeVisible(releaseLengthLabel_);
  styleLabel(releaseLengthLabel_, TRANS("Release length"));
  addAndMakeVisible(releaseLength_);
  showReleaseLength(proc_.releaseMaxMs());
  releaseLength_.setTooltip(TRANS("Each release is kept up to this length and fades out over its "
                                  "whole length. Shorter releases use less memory: for an organ "
                                  "played in a room with its own reverberation, or under an "
                                  "impulse response.") +
                            " " +
                            TRANS("The two shortest end a note quickly, as a tracker action does: for "
                                  "fast repeated notes."));
  // Where a tail stops: below what can be heard, it costs what a note costs.
  addAndMakeVisible(releaseCutoffLabel_);
  styleLabel(releaseCutoffLabel_, TRANS("Tail cutoff"));
  addAndMakeVisible(releaseCutoff_);
  {
    static const int kDb[] = {0, -80, -90, -100};
    releaseCutoff_.addItem(TRANS("Never"), 1);
    for (int i = 1; i < 4; ++i)
      releaseCutoff_.addItem(TRANS("%1 dB").replace("%1", juce::String(kDb[i])), i + 1);
    int id = 3;
    for (int i = 0; i < 4; ++i)
      if (kDb[i] == proc_.releaseCutoffDb()) id = i + 1;
    releaseCutoff_.setSelectedId(id, juce::dontSendNotification);
    releaseCutoff_.setTooltip(TRANS("A release tail stops once it has stayed below this level for a "
                                    "twentieth of a second. Tails only fade, and a fast passage on "
                                    "many stops leaves hundreds of them sounding far below hearing, "
                                    "each costing as much as a note. Each tail is judged on its "
                                    "own: with many stops drawn, -80 dB can end the last decay of a "
                                    "full chord audibly early, which is why -90 dB is the default."));
    releaseCutoff_.setTooltip(releaseCutoff_.getTooltip() + "\n\n" + TRANS("Never: every tail plays out."));
    releaseCutoff_.onChange = [this] {
      static const int kDbs[] = {0, -80, -90, -100};
      const int i = releaseCutoff_.getSelectedId() - 1;
      if (i >= 0 && i < 4) proc_.setReleaseCutoffDb(kDbs[i]);
      proc_.markSettingsDirty();
    };
  }
  // The live release tail (#1747): applied while the organ plays, any length
  // from 50 ms to 5 s (#1783).
  addAndMakeVisible(releaseTailLabel_);
  styleLabel(releaseTailLabel_, TRANS("Release tail"));
  addAndMakeVisible(releaseTail_);
  styleFader(releaseTail_, {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, ReleaseTailSlider::kWhole},
             fader::kNoUnity);
  releaseTail_.setMs(proc_.releaseTailMs());
  releaseTail_.setTooltip(TRANS("Each release fades to silence over this length while the organ "
                                "plays. A change sounds on the next note, with no reload.") +
                          "\n\n" + TRANS("Max: every release plays to its end.") + "\n\n" +
                          TRANS("Any length from 50 ms to 5 s can be typed, such as 800 ms or 2.5 s."));
  releaseTail_.onValueChange = [this] {
    proc_.setReleaseTailMs(releaseTail_.ms());
    proc_.markSettingsDirty();
  };
  addAndMakeVisible(releaseShortLabel_);
  styleLabel(releaseShortLabel_, TRANS("Short note release"));
  addAndMakeVisible(releaseShort_);
  releaseShort_.addItem(TRANS("Recorded"), 1);
  releaseShort_.addItem(TRANS("Scaled"), 2);
  releaseShort_.addItem(TRANS("Scaled and faded"), 3);
  releaseShort_.setSelectedId(static_cast<int>(proc_.shortNoteRelease()) + 1, juce::dontSendNotification);
  releaseShort_.setTooltip(TRANS("A note let go during its attack has not reached the level its "
                                 "release was recorded from. Scaled, the release starts lower, up "
                                 "to the recorded level at the end of the attack."));
  releaseShort_.setTooltip(releaseShort_.getTooltip() + "\n\n" + TRANS("Recorded: at the recorded level. Scaled: to the time the note was held.") +
                           "\n\n" +
                           TRANS("Scaled and faded: it dies away sooner too, for so short a note had no time to fill "
                                 "the room."));
  releaseShort_.onChange = [this] {
    proc_.setShortNoteRelease(static_cast<MasterpieceProcessor::ShortNoteRelease>(releaseShort_.getSelectedId() - 1));
    proc_.markSettingsDirty();
  };
  // The crossfade into a release (#1411): a definition that gives none, or
  // a very short one, swaps to the release at once and clicks.
  {
    static const int kMs[] = {0, 10, 25, 50, 100, 200};
    addAndMakeVisible(releaseXfadeLabel_);
    styleLabel(releaseXfadeLabel_, TRANS("Release crossfade"));
    addAndMakeVisible(releaseXfade_);
    releaseXfade_.addItem(TRANS("Organ default"), 1);
    for (int i = 1; i < 6; ++i) releaseXfade_.addItem(TRANS("%1 ms").replace("%1", juce::String(kMs[i])), i + 1);
    int id = 1;
    for (int i = 0; i < 6; ++i)
      if (kMs[i] == proc_.releaseCrossfadeMinMs()) id = i + 1;
    releaseXfade_.setSelectedId(id, juce::dontSendNotification);
    releaseXfade_.setTooltip(TRANS("How long the held sound and its release overlap when a key is let go. "
                                   "A definition that gives no overlap, or a very short one, can click "
                                   "or cut the sound off abruptly."));
    releaseXfade_.onChange = [this] {
      static const int kMss[] = {0, 10, 25, 50, 100, 200};
      const int i = releaseXfade_.getSelectedId() - 1;
      if (i >= 0 && i < 6) proc_.setReleaseCrossfade(kMss[i], proc_.releaseCrossfadeCurve());
      proc_.markSettingsDirty();
    };
    addAndMakeVisible(releaseCurveLabel_);
    styleLabel(releaseCurveLabel_, TRANS("Crossfade curve"));
    addAndMakeVisible(releaseCurve_);
    releaseCurve_.addItem(TRANS("Straight"), 1);
    releaseCurve_.addItem(TRANS("Equal power"), 2);
    releaseCurve_.addItem(TRANS("Exponential"), 3);
    releaseCurve_.setSelectedId(proc_.releaseCrossfadeCurve() + 1, juce::dontSendNotification);
    releaseCurve_.setTooltip(TRANS("Straight: each side's level moves evenly. Equal power: the loudness "
                                   "stays even through the overlap. Exponential: the held sound dies "
                                   "away as a pipe does, and the release takes over."));
    releaseCurve_.onChange = [this] {
      proc_.setReleaseCrossfade(proc_.releaseCrossfadeMinMs(), releaseCurve_.getSelectedId() - 1);
      proc_.markSettingsDirty();
    };
  }
  releaseLength_.onChange = [this] {
    const int id = releaseLength_.getSelectedId();
    if (id >= 1 && id <= kReleaseLengthCount) proc_.setReleaseMaxMs(kReleaseLengthsMs[id - 1]);
  };

  // How many notes of a rank are loaded. A note that is not loaded plays its
  // nearest loaded neighbour's samples, retuned to its own pitch, so the
  // samples it would have played are never read.
  addAndMakeVisible(sparseLabel_);
  styleLabel(sparseLabel_, TRANS("Notes loaded"));
  addAndMakeVisible(sparse_);
  sparse_.addItem(TRANS("All"), 1);
  sparse_.addItem(TRANS("Every 2nd"), 2);
  sparse_.addItem(TRANS("Every 3rd"), 3);
  sparse_.addItem(TRANS("Half"), 4);
  sparse_.setSelectedId(proc_.sparseEvery(), juce::dontSendNotification);
  sparse_.setTooltip(TRANS("Saves memory: a note that is not loaded plays its nearest loaded "
                            "neighbour's samples, retuned to its own pitch. Applies when the "
                            "organ is loaded again."));
  sparse_.setTooltip(sparse_.getTooltip() + "\n\n" + TRANS("Half: the notes on one side of the organ, C and C#, E and F, G# and A, which keeps the stereo image."));
  sparse_.onChange = [this] { proc_.setSparseEvery(sparse_.getSelectedId()); };

  // Keeping the decoded samples, so the next load of the same organ is a read
  // rather than twelve thousand decodes. One file per organ (#1033), replaced
  // when the organ's settings change: each organ played loads quickly the
  // second time, and an organ can opt out in its own settings.
  addAndMakeVisible(cacheLabel_);
  styleLabel(cacheLabel_, TRANS("Sample cache"));
  addAndMakeVisible(cache_);
  cache_.addItem(TRANS("On"), 2);
  cache_.addItem(TRANS("Off"), 3);
  cache_.setSelectedId(proc_.cacheMode() == SampleLibrary::CacheMode::Off ? 3 : 2, juce::dontSendNotification);
  cache_.setTooltip(TRANS("On: each organ keeps one sample cache, so its next load is quick. A change to its "
                          "loading settings rebuilds that cache in place. An organ's own settings can turn "
                          "its cache on or off."));
  cache_.onChange = [this] {
    proc_.setCacheMode(cache_.getSelectedId() == 3 ? SampleLibrary::CacheMode::Off
                                                   : SampleLibrary::CacheMode::PerOrgan);
  };

  // When the cache of a new load is written: before the organ plays, as
  // GrandOrgue does, or while it plays, in its silences.
  addAndMakeVisible(cacheWhenLabel_);
  styleLabel(cacheWhenLabel_, TRANS("Cache saving"));
  addAndMakeVisible(cacheWhen_);
  cacheWhen_.addItem(TRANS("Before playing"), 1);
  cacheWhen_.addItem(TRANS("During silences"), 2);
  cacheWhen_.setSelectedId(proc_.cacheWhilePlaying() ? 2 : 1, juce::dontSendNotification);
  cacheWhen_.setTooltip(TRANS("Before the organ plays: the first load of an organ takes longer, and "
                              "nothing competes with its sound. In silence: the organ plays at once, "
                              "and the samples are saved whenever nothing sounds; until they are, the "
                              "next load reads them again."));
  cacheWhen_.onChange = [this] { proc_.setCacheWhilePlaying(cacheWhen_.getSelectedId() == 2); };

  // The organ played while its samples come in from the cache, and which of
  // them come first.
  addAndMakeVisible(playWhileLoading_);
  playWhileLoading_.setToggleState(proc_.playWhileLoading(), juce::dontSendNotification);
  playWhileLoading_.setTooltip(TRANS("On: an organ opens after its first pipes, and the others "
                                     "come in while it plays. Off: the organ opens with every pipe loaded."));
  playWhileLoading_.onClick = [this] {
    proc_.setPlayWhileLoading(playWhileLoading_.getToggleState());
    showLoadFirst();
  };
  addAndMakeVisible(playTradeoff_);
  styleLabel(playTradeoff_, TRANS("You can play sooner. Until every pipe is loaded, notes may start late, the sound may have "
                                  "gaps and fewer voices may play. The full load takes longer."));
  playTradeoff_.setFont(juce::Font(juce::FontOptions(12.0f)));
  playTradeoff_.setColour(juce::Label::textColourId, juce::Colour(0xffe0b050));
  playTradeoff_.setJustificationType(juce::Justification::topLeft);
  playTradeoff_.setMinimumHorizontalScale(0.8f);
  addAndMakeVisible(memoryFullLabel_);
  styleLabel(memoryFullLabel_, TRANS("When memory is full"));
  addAndMakeVisible(memoryFull_);
  memoryFull_.addItem(TRANS("Load the most used"), 1);
  memoryFull_.addItem(TRANS("Stop loading"), 2);
  memoryFull_.setSelectedId(proc_.keepMostUsed() ? 1 : 2, juce::dontSendNotification);
  memoryFull_.setTooltip(TRANS("Load the most used: the pipes played most stay in memory, and another one is read "
                               "from the disk when a key asks for it. Stop loading: the pipes not loaded stay silent."));
  memoryFull_.onChange = [this] { proc_.setKeepMostUsed(memoryFull_.getSelectedId() == 1); };
  addAndMakeVisible(loadFirstLabel_);
  styleLabel(loadFirstLabel_, TRANS("Load first"));
  addAndMakeVisible(loadFirst_);
  loadFirst_.addItem(TRANS("Last session"), static_cast<int>(LoadFirst::LastSession));
  loadFirst_.addItem(TRANS("Most played"), static_cast<int>(LoadFirst::MostPlayed));
  loadFirst_.addItem(TRANS("Main manual"), static_cast<int>(LoadFirst::MainManual));
  loadFirst_.addItem(TRANS("Whole ranks"), static_cast<int>(LoadFirst::WholeRanks));
  loadFirst_.setSelectedId(static_cast<int>(proc_.loadFirst()), juce::dontSendNotification);
  loadFirst_.setTooltip(TRANS("Last session: the pipes played the last time. Most played: the pipes played most "
                              "over the last sessions. Main manual: the main manual and the pedal, then the other "
                              "manuals. Whole ranks: one rank after another, for a mechanical disk."));
  loadFirst_.onChange = [this] { proc_.setLoadFirst(static_cast<LoadFirst>(loadFirst_.getSelectedId())); };
  addAndMakeVisible(forgetPlayed_);
  forgetPlayed_.setTooltip(TRANS("Deletes the record of the pipes played, for every organ"));
  forgetPlayed_.onClick = [this] { proc_.forgetPlayedPipes(); };
  addAndMakeVisible(countPlayed_);
  countPlayed_.setToggleState(proc_.countPlayed(), juce::dontSendNotification);
  countPlayed_.setTooltip(TRANS("Counts how often each pipe is played, for Load first. The count stays on this computer."));
  countPlayed_.onClick = [this] { proc_.setCountPlayed(countPlayed_.getToggleState()); };
  addAndMakeVisible(showLoaded_);
  showLoaded_.setToggleState(proc_.showLoadedStops(), juce::dontSendNotification);
  showLoaded_.setTooltip(TRANS("While an organ loads, a blue-green glow on the console shows how much of each stop is ready."));
  showLoaded_.onClick = [this] { proc_.setShowLoadedStops(showLoaded_.getToggleState()); };
  showLoadFirst();

  // Said beside the choices while one of them will rebuild the cache: the
  // question comes when the window closes, and the wait after it.
  addChildComponent(rebuildNote_);
  styleLabel(rebuildNote_, TRANS("The cache is rebuilt when this window closes. It can take several minutes."));
  rebuildNote_.setColour(juce::Label::textColourId, juce::Colour(0xffe0b050));

  // Where that cache is written. It is as large as the organs played through
  // it, so a machine with a small fast disk and a large slow one needs to be
  // able to say which holds it.
  addAndMakeVisible(cacheDirLabel_);
  styleLabel(cacheDirLabel_, TRANS("Cache folder"));
  addAndMakeVisible(cacheDirValue_);
  cacheDirValue_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  showCacheDir();
  addAndMakeVisible(cacheDirChoose_);
  cacheDirChoose_.onClick = [this] {
    cacheDirChooser_ = std::make_unique<juce::FileChooser>(
        TRANS("Where should the sample cache be written?"), proc_.cacheDirectory());
    cacheDirChooser_->launchAsync(
        juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc) {
          const auto dir = pickedFile(fc);
          if (dir.getFullPathName().isEmpty()) return;
          proc_.setCacheDirectory(dir);
          showCacheDir();
        });
  };
  addAndMakeVisible(cacheDirDefault_);
  cacheDirDefault_.onClick = [this] {
    proc_.setCacheDirectory(juce::File());
    showCacheDir();
  };
  // The cache files in that folder, removed in one click: they run to
  // gigabytes, and a disk they filled needs them gone without a load (#519).
  addAndMakeVisible(cacheDelete_);
  cacheDelete_.onClick = [this] {
    if (proc_.cacheWriting()) return;
    for (const auto& f : sampleCacheFiles(proc_.cacheDirectory())) f.deleteFile();
    showCacheDir();
  };

  // Where the player keeps packages: a composite looks here, and in the
  // folders directly in it, for the organs it plays (#289).
  addAndMakeVisible(packageDirLabel_);
  styleLabel(packageDirLabel_, TRANS("Package folder"));
  packageDirLabel_.setTooltip(TRANS("A composite organ looks here, and in the folders directly in it, for the "
                                    "organs it plays."));
  addAndMakeVisible(packageDirValue_);
  packageDirValue_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  showPackageDir();
  addAndMakeVisible(packageDirChoose_);
  packageDirChoose_.onClick = [this] {
    packageDirChooser_ = std::make_unique<juce::FileChooser>(
        TRANS("Where are packages kept?"),
        proc_.packageDirectory().getFullPathName().isNotEmpty()
            ? proc_.packageDirectory()
            : juce::File::getSpecialLocation(juce::File::userHomeDirectory));
    packageDirChooser_->launchAsync(
        juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc) {
          const auto dir = pickedFile(fc);
          if (dir.getFullPathName().isEmpty()) return;
          proc_.setPackageDirectory(dir);
          showPackageDir();
        });
  };
  addAndMakeVisible(packageDirClear_);
  packageDirClear_.onClick = [this] {
    proc_.setPackageDirectory(juce::File());
    showPackageDir();
  };

  // Where this organ's OrganInstallationPackages is. Normally worked out
  // from the definition's path; a set whose folders are linked in from
  // another tree can leave that path pointing nowhere near the audio, and
  // then only the player knows. Takes effect the next time it loads.
  addAndMakeVisible(displayModeLabel_);
  styleLabel(displayModeLabel_, TRANS("Display mode"));
  addAndMakeVisible(displayMode_);
  displayMode_.addItem(TRANS("Simple"), 1 + static_cast<int>(DisplayMode::Simple));
  displayMode_.addItem(TRANS("Standard"), 1 + static_cast<int>(DisplayMode::Standard));
  displayMode_.addItem(TRANS("Advanced"), 1 + static_cast<int>(DisplayMode::Advanced));
  displayMode_.setTooltip(TRANS("Simple: the main settings, with presets. Standard: also the ones players change "
                                "most. Advanced: every setting."));
  displayMode_.onChange = [this] {
    const auto mode = static_cast<DisplayMode>(displayMode_.getSelectedId() - 1);
    if (mode != proc_.displayMode()) proc_.setDisplayMode(mode);
  };

  addAndMakeVisible(organRootLabel_);
  styleLabel(organRootLabel_, TRANS("Organ folder"));
  organRootLabel_.setTooltip(TRANS("Folder holding this organ's OrganInstallationPackages"));
  addAndMakeVisible(organRootValue_);
  organRootValue_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  showOrganRoot();
  addAndMakeVisible(organRootChoose_);
  organRootChoose_.onClick = [this] {
    organRootChooser_ = std::make_unique<juce::FileChooser>(
        TRANS("Which folder holds OrganInstallationPackages?"),
        juce::File(proc_.organRootDir()));
    organRootChooser_->launchAsync(
        juce::FileBrowserComponent::openMode |
            juce::FileBrowserComponent::canSelectDirectories,
        [this](const juce::FileChooser& fc) {
          const auto dir = pickedFile(fc);
          if (dir.getFullPathName().isEmpty()) return;
          proc_.setOrganRootOverride(dir);
          proc_.markSettingsDirty();
          showOrganRoot();
        });
  };
  addAndMakeVisible(organRootDefault_);
  organRootDefault_.onClick = [this] {
    proc_.setOrganRootOverride(juce::File());
    proc_.markSettingsDirty();
    showOrganRoot();
  };

  addAndMakeVisible(stream_);
  stream_.setToggleState(proc_.streamReleases(), juce::dontSendNotification);
  stream_.onClick = [this] {
    proc_.setStreamReleases(stream_.getToggleState());
    enableStreamControls(stream_.getToggleState());
    syncProfile();
  };
  // How much of each release stays in memory while streaming. More gives a
  // slow disk longer to catch up before a release goes quiet (#120).
  addAndMakeVisible(streamHead_);
  streamHead_.addItem(TRANS("First second"), 1);
  streamHead_.addItem(TRANS("First 25%"), 2);
  streamHead_.addItem(TRANS("First 50%"), 3);
  streamHead_.addItem(TRANS("First 75%"), 4);
  streamHead_.setTooltip(TRANS("How much of each streamed release stays in memory: its first second, or its first 25%, 50% or 75%."));
  showStreamPercent(proc_.streamHeadPercent());
  streamHead_.onChange = [this] {
    const int id = streamHead_.getSelectedId();
    proc_.setStreamHeadPercent(id == 2 ? 25 : id == 3 ? 50 : id == 4 ? 75 : 0);
  };
  // The release buffer (#548): Automatic times reads of the organ's own
  // files at each load and picks the length that disk needs.
  addAndMakeVisible(releaseBufferLabel_);
  styleLabel(releaseBufferLabel_, TRANS("Release buffer"));
  addAndMakeVisible(releaseBuffer_);
  releaseBuffer_.setTitle(TRANS("Release buffer"));
  showReleaseBuffer(proc_.releaseBufferSeconds());
  releaseBuffer_.setTooltip(
      TRANS("How much of each streamed release a voice reads ahead of where it plays. Automatic "
            "times reads of the organ's own files at each load: a quarter of a second on an SSD, "
            "up to 2 s on a hard disk. A longer buffer gives a busy disk more time and uses more "
            "memory per voice."));
  releaseBuffer_.onChange = [this] {
    static const double kSeconds[] = {0.0, 0.25, 0.5, 1.0, 2.0};
    const int i = releaseBuffer_.getSelectedId() - 1;
    if (i >= 0 && i < 5) proc_.setReleaseBufferSeconds(kSeconds[i]);
    fillPolyphony();
  };
  enableStreamControls(proc_.streamReleases());

  addAndMakeVisible(shortReleases_);
  shortReleases_.setToggleState(proc_.shortReleases(), juce::dontSendNotification);
  shortReleases_.setTooltip(TRANS("Each pipe keeps one release, the one for the shortest key press, cut where it has "
                                  "died away and 2 s at most. For a dry room, or an organ that does not fit in memory. "
                                  "Applies at the next load."));
  shortReleases_.onClick = [this] {
    proc_.setShortReleases(shortReleases_.getToggleState());
    enableStreamControls(stream_.getToggleState());
  };
  addAndMakeVisible(soundLabel_);
  styleLabel(soundLabel_, TRANS("Sound"));
  addAndMakeVisible(sound_);
  sound_.addItem(TRANS("Full stereo"), 1);
  sound_.addItem(TRANS("Mono pedal"), 2);
  sound_.addItem(TRANS("All mono"), 3);
  showSound();
  sound_.setTooltip(TRANS("Mono halves the memory of a stereo sample. Mono pedal: the pedal and the noises in mono, the "
                          "manuals in stereo. Single ranks in mono: Organ settings, Stops and ranks. Applies at the "
                          "next load."));
  sound_.onChange = [this] {
    proc_.setLoadMono(sound_.getSelectedId() == 3);
    proc_.setMonoPedal(sound_.getSelectedId() == 2);
  };

  // Compression of the resident samples (#447): less memory, more work per
  // voice. The three levels are lossless; the two lossy entries are not, so
  // the tick no longer promises it (#1277).
  addAndMakeVisible(compress_);
  compress_.setToggleState(proc_.codeSamples(), juce::dontSendNotification);
  compress_.setTooltip(
      TRANS("16- and 24-bit samples are held compressed and decoded as they play: less memory, more "
            "processor time per voice. Adaptive, Medium and Full compression are lossless: the sound is "
            "identical. Greyed for 20-bit and 32-bit float samples, which are held as they are. Applies "
            "at the next load."));
  compress_.onClick = [this] {
    proc_.setCodeSamples(compress_.getToggleState());
    enableCompress();
    syncProfile();
  };
  // Every level codes 16- and 24-bit samples alike, so none is greyed for the
  // width.
  addAndMakeVisible(compressLevel_);
  compressLevel_.addItem(TRANS("Adaptive compression"), levelItem(mp::presetLevel(mp::CompressPreset::Adaptive)));
  compressLevel_.addItem(TRANS("Medium compression"), levelItem(mp::presetLevel(mp::CompressPreset::Medium)));
  compressLevel_.addItem(TRANS("Full compression"), levelItem(mp::presetLevel(mp::CompressPreset::Maximum)));
  // The lossy level (#1477): the bits under the recording's own noise rounded
  // away, then coded as full compression is.
  compressLevel_.addItem(TRANS("Lossy compression"),
                         levelItem(mp::presetLevel(mp::CompressPreset::LossyLight), mp::presetLossy(mp::CompressPreset::LossyLight)));
  compressLevel_.setSelectedId(levelItem(proc_.codeLevel(), proc_.codeLossy()), juce::dontSendNotification);
  compressLevel_.setTooltip(
      TRANS("Adaptive compression holds the samples in a third to a half of their memory, Medium in about half, Full "
            "in about a third, Lossy in less still. The first three are lossless. Lossy removes detail under the "
            "recording's own noise. Applies at the next load."));
  compressLevel_.onChange = [this] {
    const auto preset = static_cast<mp::CompressPreset>(compressLevel_.getSelectedId() - 1);
    proc_.setCodeLevel(mp::presetLevel(preset));
    proc_.setCodeLossy(mp::presetLossy(preset));
  };
  enableCompress();

  // Audible load progress for large organs. General config: written to the
  // global file at once rather than kept for an organ, and off unless asked.
  addAndMakeVisible(loadTicks_);
  loadTicks_.setToggleState(proc_.loadTicks(), juce::dontSendNotification);
  loadTicks_.setTooltip(
      TRANS("Play a short tap at each 10% of an organ load, so a large set can be "
            "followed by ear."));
  loadTicks_.onClick = [this] { proc_.setLoadTicks(loadTicks_.getToggleState()); };

  // Startup and memory: general config, written to the global file at once.
  addAndMakeVisible(reopen_);
  reopen_.setToggleState(proc_.reopenLastOrgan(), juce::dontSendNotification);
  reopen_.setTooltip(
      TRANS("Off by default. On, the organ last loaded completely opens at start, "
            "after an unexpected close too."));
  reopen_.onClick = [this] { proc_.setReopenLastOrgan(reopen_.getToggleState()); };
  // A desktop's window only: a phone or tablet shows the console on the
  // whole screen already.
  if (!kMobile) addAndMakeVisible(fullScreenStart_);
  fullScreenStart_.setToggleState(proc_.startFullScreen(), juce::dontSendNotification);
  fullScreenStart_.setTooltip(
      TRANS("Off by default. On, the window opens in full screen: a console that starts by itself "
            "comes up ready to play. F11 or Escape leaves full screen."));
  fullScreenStart_.onClick = [this] { proc_.setStartFullScreen(fullScreenStart_.getToggleState()); };
  addAndMakeVisible(openOnLabel_);
  styleLabel(openOnLabel_, TRANS("Open organs on"));
  addAndMakeVisible(openOn_);
  openOn_.addItem(TRANS("Console"), 1 + static_cast<int>(OrgansOpenOn::Console));
  openOn_.addItem(TRANS("Panel"), 1 + static_cast<int>(OrgansOpenOn::Panel));
  // A phone or a tablet has one window.
  if (!kMobile) openOn_.addItem(TRANS("Two panels"), 1 + static_cast<int>(OrgansOpenOn::TwoPanels));
  openOn_.setSelectedId(1 + static_cast<int>(proc_.organsOpenOn()), juce::dontSendNotification);
  openOn_.setTooltip(TRANS("What the window shows when an organ has loaded. Panel: every stop, in a column for each "
                           "division. Two panels: half of the columns here and half on the next screen."));
  openOn_.onChange = [this] { proc_.setOrgansOpenOn(static_cast<OrgansOpenOn>(openOn_.getSelectedId() - 1)); };
  addAndMakeVisible(stopGlow_);
  stopGlow_.setToggleState(proc_.stopGlow(), juce::dontSendNotification);
  stopGlow_.setTooltip(TRANS("A bright outline round every stop, coupler and tremulant that is on, in the shape of its "
                             "knob or tab, for players who find the pictures hard to tell apart."));
  stopGlow_.onClick = [this] { proc_.setStopGlow(stopGlow_.getToggleState()); };
  // The vector engine, on unless the player turns it off. It changes at
  // once, so the same chord can be heard both ways.
  addAndMakeVisible(faster_);
  faster_.setToggleState(proc_.fasterEngine(), juce::dontSendNotification);
  faster_.setTooltip(TRANS("Renders several samples at a time with the processor's vector unit (AVX2 on "
                           "a PC, NEON on ARM): the same sound, with more polyphony to spare. On by default. "
                           "If anything sounds wrong with it on, turn it off and please report it."));
  faster_.onClick = [this] {
    proc_.setFasterEngine(faster_.getToggleState());
    showFasterUnit();
    syncPerformance();
  };
  showFasterUnit();
  // Real-time render threads, on by default.
  if (MasterpieceProcessor::realtimeThreadsSupported())
    addAndMakeVisible(realtime_);
  else
    addChildComponent(realtime_);
  realtime_.setToggleState(proc_.realtimeThreads(), juce::dontSendNotification);
  realtime_.setTooltip(TRANS("Makes the threads that render the organ real-time threads, so the system runs "
                             "them first, on the fastest cores: MMCSS on Windows, SCHED_FIFO or rtkit on Linux, "
                             "the audio workgroup on macOS, audio priority on Android."));
  realtime_.onClick = [this] {
    proc_.setRealtimeThreads(realtime_.getToggleState());
    showRealtimeUnit();
    syncPerformance();
  };
  showRealtimeUnit();
  addAndMakeVisible(everyProcessor_);
  everyProcessor_.setToggleState(proc_.everyProcessor(), juce::dontSendNotification);
  everyProcessor_.setTooltip(TRANS("Renders the organ on every logical processor, with none kept for the "
                                   "interface, disk streaming and the system: more polyphony on a machine "
                                   "doing nothing else. Off: every processor but one, eight at most."));
  everyProcessor_.onClick = [this] {
    proc_.setEveryProcessor(everyProcessor_.getToggleState());
    fillRenderThreads();
    syncPerformance();
  };
  // Apart from the priority: the system places the threads, or each keeps
  // to a processor of its own (#1483). Windows and Linux.
  if (MasterpieceProcessor::bindThreadsSupported())
    addAndMakeVisible(bindThreads_);
  else
    addChildComponent(bindThreads_);
  bindThreads_.setToggleState(proc_.bindThreads(), juce::dontSendNotification);
  bindThreads_.setTooltip(TRANS("Keeps each render thread on a processor of its own: one on each core first, the "
                                "fastest cores first. Can help an older computer. Off: the system places the "
                                "threads, on any core, efficiency cores included."));
  bindThreads_.onClick = [this] { proc_.setBindThreads(bindThreads_.getToggleState()); };
  addAndMakeVisible(quickSleep_);
  quickSleep_.setToggleState(proc_.quickSleep(), juce::dontSendNotification);
  quickSleep_.setTooltip(TRANS("Render threads with no work left sleep at once and wake on a signal. Gives far more "
                               "voices on some Macs, where the performance check tries it."));
  quickSleep_.onClick = [this] { proc_.setQuickSleep(quickSleep_.getToggleState()); };
  if (MasterpieceProcessor::fullClockSupported())
    addAndMakeVisible(fullClock_);
  else
    addChildComponent(fullClock_);
  fullClock_.setToggleState(proc_.fullClock(), juce::dontSendNotification);
#if JUCE_ANDROID
  fullClock_.setTooltip(TRANS("Tells Android how long each audio block takes, so the processor goes faster while the "
                              "organ needs it. Uses more battery during heavy playing."));
#else
  fullClock_.setTooltip(TRANS("Keeps the processor at full speed while the organ needs much of it. Linux leaves many "
                              "Intel processors at their lowest speed between two audio blocks. Uses more power "
                              "during heavy playing."));
#endif
  fullClock_.onClick = [this] { proc_.setFullClock(fullClock_.getToggleState()); };
  addAndMakeVisible(renderThreadsLabel_);
  styleLabel(renderThreadsLabel_, TRANS("Render threads"));
  addAndMakeVisible(renderThreads_);
  renderThreads_.setTooltip(TRANS("How many threads render the organ, the audio thread included. Automatic follows "
                                  "Render on every logical processor."));
  fillRenderThreads();
  renderThreads_.onChange = [this] {
    const int id = renderThreads_.getSelectedId();
    proc_.setRenderThreadsChosen(id <= 1 ? 0 : id - 1);
    everyProcessor_.setEnabled(proc_.renderThreadsChosen() == 0);
    syncPerformance();
  };
  addAndMakeVisible(portable_);
  portable_.setToggleState(proc_.keepsPortableCopy(), juce::dontSendNotification);
  portable_.setTooltip(TRANS("Keeps this organ's own sample cache, whatever the Sample cache setting says, "
                             "and a copy of its definition and console pictures, so it opens with the drive "
                             "holding its installation files unplugged. Made at the next complete load; costs "
                             "the cache's size on this disk. Streamed release tails still come from the "
                             "installation files: turn streaming off for an organ that must play without them."));
  portable_.onClick = [this] { proc_.setKeepPortableCopy(portable_.getToggleState()); };

  // A cache for the organs played most, none for one that is rarely played
  // or very large (#1033).
  addAndMakeVisible(organCacheLabel_);
  styleLabel(organCacheLabel_, TRANS("Organ cache"));
  addAndMakeVisible(organCache_);
  organCache_.addItem(TRANS("As in Settings"), 1);
  organCache_.addItem(TRANS("Own cache"), 2);
  organCache_.addItem(TRANS("No cache"), 3);
  using OrganCache = MasterpieceProcessor::OrganCache;
  organCache_.setSelectedId(proc_.organCache() == OrganCache::Own    ? 2
                            : proc_.organCache() == OrganCache::None ? 3
                                                                     : 1,
                            juce::dontSendNotification);
  organCache_.setTooltip(TRANS("Its own cache: this organ keeps a sample cache whatever the Sample cache "
                               "setting says, so its next load is quick. No cache: this organ loads from its "
                               "files every time and uses no disk for a cache. Takes effect at the next load."));
  organCache_.onChange = [this] {
    const int id = organCache_.getSelectedId();
    proc_.setOrganCache(id == 2   ? MasterpieceProcessor::OrganCache::Own
                        : id == 3 ? MasterpieceProcessor::OrganCache::None
                                  : MasterpieceProcessor::OrganCache::AsProgram);
  };
  addAndMakeVisible(organCacheDelete_);
  organCacheDelete_.onClick = [this] {
    proc_.deleteOrganCache();
    showOrganCache();
    showCacheDir();
  };
  showOrganCache();

  addAndMakeVisible(memLimitLabel_);
  styleLabel(memLimitLabel_, TRANS("Memory limit"));
  addAndMakeVisible(memLimit_);
  memLimit_.setTooltip(
      TRANS("A load that would take more than this stops and says so, instead of "
            "running the computer out of memory."));
  fillMemLimit();
  memLimit_.onChange = [this] {
    const int id = memLimit_.getSelectedId();
    // Ids above 1000 are a size in megabytes plus 1000; 1 is the default.
    proc_.setMemoryLimitMB(id == 1 ? 0 : id - 1000);
  };

  addAndMakeVisible(memReserveLabel_);
  styleLabel(memReserveLabel_, TRANS("Memory kept free (MB)"));
  addAndMakeVisible(memReserve_);
  memReserve_.setTooltip(
      TRANS("A load stops when the memory free on this computer falls to this many megabytes, so the "
            "system and other programs keep room to run. Less loads more of a large organ; too little "
            "lets the system move samples to disk, and the sound breaks up. Empty is the default. "
            "Takes effect at the next load."));
  memReserve_.setInputRestrictions(7, "0123456789");
  memReserve_.setJustification(juce::Justification::centredLeft);
  fillMemReserve();
  memReserve_.onReturnKey = [this] { commitMemReserve(); };
  memReserve_.onFocusLost = [this] { commitMemReserve(); };

  addAndMakeVisible(autoVoices_);
  autoVoices_.setToggleState(proc_.autoVoiceLimit(), juce::dontSendNotification);
  autoVoices_.setTooltip(TRANS("When playing takes nearly all the time an audio block lasts, fewer pipes sound at "
                               "once, release tails first, so the sound does not break up. The limit goes back up "
                               "as the computer catches up. The status bar shows it while it is lowered."));
  autoVoices_.onClick = [this] { proc_.setAutoVoiceLimit(autoVoices_.getToggleState()); };

  addAndMakeVisible(polyphonyLabel_);
  styleLabel(polyphonyLabel_, TRANS("Polyphony limit"));
  addAndMakeVisible(polyphony_);
  polyphony_.setTooltip(TRANS("The most pipes that sound at once, applied as soon as it is chosen. Past it, a new pipe takes the place of one that is dying away, or of the quietest. Each choice shows the memory the voices take, more with release streaming on; a lower number keeps a small computer from falling behind on full organ."));
  fillPolyphony();
  // Any number can be typed over the list, for a limit between its steps
  // (#422).
  polyphony_.setEditableText(true);
  polyphony_.onChange = [this] {
    const int id = polyphony_.getSelectedId();
    if (id == 0) {
      // Typed: the first number in the text, kept within what the engine
      // takes; anything else puts the list back as it was.
      const int typed = polyphony_.getText().retainCharacters("0123456789").getIntValue();
      if (typed > 0) proc_.setPolyphonyLimit(typed);
      fillPolyphony();
    } else {
      // Ids above 1000 are a number of voices plus 1000; 1 is every voice.
      proc_.setPolyphonyLimit(id == 1 ? 0 : id - 1000);
    }
    syncPerformance();
  };

  addAndMakeVisible(performanceLabel_);
  styleLabel(performanceLabel_, TRANS("Performance"));
  addAndMakeVisible(performance_);
  // Named by what the player gets, and chosen by ear (#634).
  performance_.addItem(TRANS("Most voices"), 1);
  performance_.addItem(TRANS("Balanced (default)"), 2);
  performance_.addItem(TRANS("Steady"), 3);
  performance_.addItem(TRANS("Fewer voices"), 4);
  performance_.addItem(TRANS("Fewest voices"), 5);
  performance_.addItem(TRANS("Custom"), 6);
  performance_.setTooltip(TRANS("Sets the audio engine's threads and the number of voices together, and applies "
                                "at once. Start with Balanced. If the sound crackles in a full chord, move down "
                                "the list until it plays clean. Steady helps when other programs run beside the "
                                "organ."));
  performance_.setTooltip(performance_.getTooltip() + "\n\n" + TRANS("Most voices: every processor core, twice the default number of voices. Balanced: every core, the default number of voices. Steady: one core left free for the system and other programs. Fewer voices: 1024. Fewest voices: 512."));
  performance_.onChange = [this] {
    if (performance_.getSelectedId() <= 5) applyPerformance(performance_.getSelectedId());
  };
  syncPerformance();

  syncProfile();

  // Changes are live the moment they are made. The Save buttons over the page
  // say who keeps them; the footer takes them back.
  footer_.addChildComponent(revert_);
  footer_.onResize = [this] { layoutFooter(footer_.getLocalBounds().reduced(12, 0)); };
  revert_.setVisible(part_ == Part::Loading);
  revert_.setTooltip(TRANS("Every setting here back to what it was when this page opened"));
  revert_.onClick = [this] { revert(); };
  footer_.addChildComponent(reload_);
  reload_.setColour(juce::TextButton::buttonColourId, juce::Colour(0xff8a5a12));
  reload_.setTooltip(TRANS("These settings take effect when the organ is loaded; this loads it again now"));
  reload_.onClick = [this] {
    if (onReload) onReload();
  };
  addChildComponent(sampleLoading_);
  sampleLoading_.setTooltip(TRANS("How samples are held: quality, compression, streaming and releases, for every organ "
                                  "or for this one alone"));
  sampleLoading_.onClick = [this] {
    if (onSampleLoading) onSampleLoading();
  };
  addChildComponent(sampleLoadingNow_);
  styleLabel(sampleLoadingNow_, "");
  addChildComponent(appliesNote_);
  styleLabel(appliesNote_, TRANS("Takes effect the next time an organ is loaded: Organ > Loading > Load the organ."));
  appliesNote_.setColour(juce::Label::textColourId, juce::Colours::grey);

  addAndMakeVisible(memory_);
  styleLabel(memory_, "");
  stream_.setTooltip(TRANS("Holds only the start of each release in memory and reads the rest from disk as it "
                           "plays. Needs a disk that keeps up: the readout below counts any underrun."));
  storage_.setTooltip(TRANS("What a held sample costs. 16-bit halves the memory of 24-bit; each sample is "
                            "scaled by its own peak first."));
  preload_.setTooltip(TRANS("\"First loop\" keeps each attack to the end of its sustain loop, all a held "
                            "note plays."));
  profile_.setTooltip(TRANS("How the samples are held in memory. Uncompressed, Adaptive and Full compression play the "
                            "original sound. Lossy compression removes detail under the recording's own noise. "
                            "Applies at the next load."));
  applyPart();
  startTimerHz(2);
}

void EnginePanel::capture() {
  openSwitch_ = proc_.engineSwitch();
  openPreload_ = proc_.preloadHeadFrames();
  openStorage_ = proc_.sampleStorage();
  openStream_ = proc_.streamReleases();
  openStreamPercent_ = proc_.streamHeadPercent();
  openReleaseBuffer_ = proc_.releaseBufferSeconds();
  openMono_ = proc_.loadMono();
  openMonoPedal_ = proc_.monoPedal();
  openShortReleases_ = proc_.shortReleases();
  openCompress_ = proc_.codeSamples();
  openLevel_ = proc_.codeLevel();
  openLossy_ = proc_.codeLossy();
  openProgramCouplers_ = proc_.programCouplers();
  openGoTremulantPitch_ = proc_.grandOrgueTremulantPitch();
  openGoSwellFilter_ = proc_.grandOrgueSwellFilter();
  openRate_ = proc_.loadSampleRate();
  openReleases_ = proc_.releaseChoice();
  openReleaseMs_ = proc_.releaseMaxMs();
  openCutoff_ = proc_.releaseCutoffDb();
  openTail_ = proc_.releaseTailMs();
  openShort_ = proc_.shortNoteRelease();
  openXfade_ = proc_.releaseCrossfadeMinMs();
  openCurve_ = proc_.releaseCrossfadeCurve();
  openSparse_ = proc_.sparseEvery();
  openPolyphony_ = proc_.polyphonyLimit();
}

void EnginePanel::showCurrent() {
  capture();
  revert();
}

EnginePanel::~EnginePanel() {
  stopTimer();
  // Whatever the window leaves -- saved, kept, reverted or just closed -- is
  // what the next load of this organ uses (#90).
  proc_.keepLoadingChoiceForSession();
}

void EnginePanel::fillMemReserve() {
  const int64_t total = int64_t{juce::SystemStats::getMemorySizeInMegabytes()} * 1024 * 1024;
  memReserve_.setTextToShowWhenEmpty(
      TRANS("Default: %1").replace("%1", juce::String(mp::desktopReserveBytes(total) / (1024 * 1024))),
      juce::Colours::grey);
  const int current = proc_.memoryReserveSettingMB();
  memReserve_.setText(current > 0 ? juce::String(current) : juce::String(), juce::dontSendNotification);
}

void EnginePanel::commitMemReserve() {
  const auto text = memReserve_.getText().trim();
  const int64_t total = int64_t{juce::SystemStats::getMemorySizeInMegabytes()} * 1024 * 1024;
  // Empty is the default; a number is kept within what a load can use.
  proc_.setMemoryReserveMB(text.isEmpty() ? 0 : mp::clampReserveMB(text.getIntValue(), total));
  fillMemReserve();
}

void EnginePanel::fillMemLimit() {
  memLimit_.clear(juce::dontSendNotification);
  const int ram = juce::SystemStats::getMemorySizeInMegabytes();
  auto gb = [](int mb) { return juce::String(mb / 1024.0, 1) + " GB"; };
  memLimit_.addItem(TRANS("Default: 95% (%1)")
                        .replace("%1", gb(MasterpieceProcessor::defaultMemoryLimitMB())), 1);
  const int current = proc_.memoryLimitSettingMB();
  bool listed = current == 0;
  for (int pct : {50, 60, 70, 90}) {
    const int mb = ram * pct / 100;
    memLimit_.addItem(TRANS("%1% of memory (%2)").replace("%1", juce::String(pct)).replace("%2", gb(mb)),
                      1000 + mb);
    if (mb == current) listed = true;
  }
  // A size set in the file that is none of the above is still shown as itself.
  if (!listed) memLimit_.addItem(gb(current), 1000 + current);
  memLimit_.setSelectedId(current == 0 ? 1 : 1000 + current, juce::dontSendNotification);
}

// Automatic, with the count it gives here, then every number up to the
// logical processors, and a number from the file beyond them as itself.
void EnginePanel::fillRenderThreads() {
  renderThreads_.clear(juce::dontSendNotification);
  renderThreads_.addItem(
      TRANS("Automatic: %1").replace("%1", juce::String(proc_.automaticRenderThreads())), 1);
  const int chosen = proc_.renderThreadsChosen();
  const int most = juce::jmax(1, MasterpieceProcessor::usableProcessors(), chosen);
  for (int n = 1; n <= most; ++n) renderThreads_.addItem(juce::String(n), 1 + n);
  renderThreads_.setSelectedId(chosen <= 0 ? 1 : 1 + chosen, juce::dontSendNotification);
  everyProcessor_.setEnabled(chosen == 0);
}

void EnginePanel::fillPolyphony() {
  polyphony_.clear(juce::dontSendNotification);
  const auto mb = [this](int voices) {
    return juce::String(juce::jmax<int64_t>(1, proc_.voicePoolBytes(voices) / (1024 * 1024)));
  };
  const int def = proc_.defaultPolyphony();
  polyphony_.addItem(TRANS("Default: %1 voices (%2 MB)").replace("%1", juce::String(def)).replace("%2", mb(def)), 1);
  const int current = proc_.polyphonyLimit();
  bool listed = current == 0;
  for (int voices : {256, 512, 768, 1024, 2048, 3072, 4096, 6144, 8192, 10240, 16384, 32768, 65536, 131072, 262144}) {
    polyphony_.addItem(TRANS("%1 voices (%2 MB)").replace("%1", juce::String(voices)).replace("%2", mb(voices)),
                       1000 + voices);
    if (voices == current) listed = true;
  }
  // A number set in the file that is none of the above is still shown as itself.
  if (!listed)
    polyphony_.addItem(TRANS("%1 voices (%2 MB)").replace("%1", juce::String(current)).replace("%2", mb(current)),
                       1000 + current);
  polyphony_.setSelectedId(current == 0 ? 1 : 1000 + current, juce::dontSendNotification);
}

bool EnginePanel::cacheRebuildPending() const {
  // With an organ loaded, a cache in use, and a setting that changes what it
  // holds differing from what the organ was loaded with.
  return proc_.loadedOrganFile().getFullPathName().isNotEmpty() &&
         proc_.cacheMode() != SampleLibrary::CacheMode::Off && proc_.cacheChoicesChangedSinceLoad();
}

void EnginePanel::revert() {
  proc_.setEngineSwitch(openSwitch_);
  proc_.setPreloadHeadFrames(openPreload_);
  proc_.setSampleStorage(openStorage_);
  proc_.setStreamReleases(openStream_);
  proc_.setStreamHeadPercent(openStreamPercent_);
  proc_.setReleaseBufferSeconds(openReleaseBuffer_);
  proc_.setLoadMono(openMono_);
  proc_.setMonoPedal(openMonoPedal_);
  showSound();
  proc_.setShortReleases(openShortReleases_);
  shortReleases_.setToggleState(openShortReleases_, juce::dontSendNotification);
  proc_.setCodeSamples(openCompress_);
  compress_.setToggleState(openCompress_, juce::dontSendNotification);
  proc_.setCodeLevel(openLevel_);
  proc_.setCodeLossy(openLossy_);
  compressLevel_.setSelectedId(levelItem(openLevel_, openLossy_), juce::dontSendNotification);
  proc_.setLoadSampleRate(openRate_);
  proc_.setReleaseChoice(openReleases_);
  releases_.setSelectedId(static_cast<int>(openReleases_) + 1, juce::dontSendNotification);
  proc_.setReleaseMaxMs(openReleaseMs_);
  showReleaseLength(openReleaseMs_);
  proc_.setReleaseCutoffDb(openCutoff_);
  releaseCutoff_.setSelectedId(openCutoff_ == 0 ? 1 : openCutoff_ == -80 ? 2 : openCutoff_ == -100 ? 4 : 3,
                               juce::dontSendNotification);
  proc_.setReleaseTailMs(openTail_);
  releaseTail_.setMs(openTail_);
  proc_.setShortNoteRelease(openShort_);
  releaseShort_.setSelectedId(static_cast<int>(openShort_) + 1, juce::dontSendNotification);
  proc_.setReleaseCrossfade(openXfade_, openCurve_);
  {
    static const int kMs[] = {0, 10, 25, 50, 100, 200};
    for (int k = 0; k < 6; ++k)
      if (kMs[k] == openXfade_) releaseXfade_.setSelectedId(k + 1, juce::dontSendNotification);
  }
  releaseCurve_.setSelectedId(openCurve_ + 1, juce::dontSendNotification);
  rate_.setSelectedId(openRate_ >= 47000.0 && openRate_ <= 49000.0   ? 2
                      : openRate_ >= 43000.0 && openRate_ <= 45000.0 ? 3
                                                                     : 1,
                      juce::dontSendNotification);
  syncProfile();

  simpleWav_.setToggleState(openSwitch_.simpleWavOnly, juce::dontSendNotification);
  wind_.setToggleState(openSwitch_.enableWindModel, juce::dontSendNotification);
  bellows_.setToggleState(openSwitch_.enableBellowsBoard, juce::dontSendNotification);
  tremulant_.setToggleState(openSwitch_.enableTremulant, juce::dontSendNotification);
  enclosure_.setToggleState(openSwitch_.enableEnclosure, juce::dontSendNotification);
  voicing_.setToggleState(openSwitch_.enableVoicing, juce::dontSendNotification);
  originalPitch_.setToggleState(openSwitch_.playAtOriginalOrganPitch,
                                juce::dontSendNotification);
  storage_.setSelectedId(storageItemId(openStorage_), juce::dontSendNotification);
  enableCompress();
  stream_.setToggleState(openStream_, juce::dontSendNotification);
  showStreamPercent(openStreamPercent_);
  showReleaseBuffer(openReleaseBuffer_);
  enableStreamControls(openStream_);
  showPreload(openPreload_);

  enableSwitches();
}

// Says what the faster engine found on this machine, so a report can say it.
void EnginePanel::showFasterUnit() {
  const juce::String base = TRANS("Faster audio engine");
  const juce::String unit = proc_.fasterEngineUnit();
  faster_.setButtonText(!proc_.fasterEngine() ? base
                        : unit.isNotEmpty()   ? TRANS("Faster audio engine: using %1").replace("%1", unit)
                                              : TRANS("Faster audio engine: not available on this "
                                                      "processor"));
}

// Says how real-time threads are had here, or that the system gives none, so a
// player on Linux without the rights sees it where the box is.
void EnginePanel::showRealtimeUnit() {
  const juce::String base = TRANS("Real-time render threads");
  const juce::String how = MasterpieceProcessor::realtimeMethod();
  realtime_.setButtonText(!proc_.realtimeThreads() ? base
                          : how.isNotEmpty()       ? TRANS("Real-time render threads: using %1").replace("%1", how)
                                                   : TRANS("Real-time render threads: no real-time rights "
                                                           "on this system"));
}

void EnginePanel::pushSwitches() {
  auto sw = proc_.engineSwitch();
  sw.simpleWavOnly = simpleWav_.getToggleState();
  sw.enableWindModel = wind_.getToggleState();
  sw.enableBellowsBoard = bellows_.getToggleState();
  sw.enableTremulant = tremulant_.getToggleState();
  sw.enableEnclosure = enclosure_.getToggleState();
  sw.enableVoicing = voicing_.getToggleState();
  sw.playAtOriginalOrganPitch = originalPitch_.getToggleState();
  proc_.setEngineSwitch(sw);
  enableSwitches();
}

// Bypass all effects bypasses everything; the switches under it are greyed
// while it is ticked, as the panel opens too (#1012), or the panel shows
// them as reachable when they are not.
void EnginePanel::enableSwitches() {
  const bool detailed = !simpleWav_.getToggleState();
  for (auto* b : {&wind_, &tremulant_, &enclosure_, &voicing_})
    b->setEnabled(detailed);
  bellows_.setEnabled(detailed && wind_.getToggleState());
}

void EnginePanel::showReleaseLength(int ms) {
  const auto seconds = [](int v) { return juce::String(v / 1000.0, v % 100 ? 2 : v % 1000 ? 1 : 0); };
  releaseLength_.clear(juce::dontSendNotification);
  releaseLength_.addItem(TRANS("Whole"), 1);
  for (int i = 1; i < kReleaseLengthCount; ++i)
    releaseLength_.addItem(TRANS("Up to %1 s").replace("%1", seconds(kReleaseLengthsMs[i])), i + 1);
  int id = 1;
  for (int i = 0; i < kReleaseLengthCount; ++i)
    if (kReleaseLengthsMs[i] == ms) id = i + 1;
  // A length set in the file and not in the list is shown as it is.
  if (ms > 0 && id == 1) {
    releaseLength_.addItem(TRANS("Up to %1 s").replace("%1", juce::String(ms / 1000.0, 2)), kReleaseLengthCount + 1);
    id = kReleaseLengthCount + 1;
  }
  releaseLength_.setSelectedId(id, juce::dontSendNotification);
}

bool EnginePanel::loadingChanged() const {
  const auto sw = proc_.engineSwitch();
  return proc_.sampleStorage() != openStorage_ || proc_.streamReleases() != openStream_ ||
         proc_.releaseChoice() != openReleases_ || proc_.releaseMaxMs() != openReleaseMs_ ||
         proc_.sparseEvery() != openSparse_ ||
         proc_.streamHeadPercent() != openStreamPercent_ ||
         proc_.releaseBufferSeconds() != openReleaseBuffer_ ||
         proc_.loadMono() != openMono_ || proc_.monoPedal() != openMonoPedal_ ||
         proc_.shortReleases() != openShortReleases_ || proc_.loadSampleRate() != openRate_ ||
         proc_.codeSamples() != openCompress_ || proc_.codeLevel() != openLevel_ ||
         proc_.codeLossy() != openLossy_ ||
         proc_.programCouplers() != openProgramCouplers_ ||
         proc_.grandOrgueTremulantPitch() != openGoTremulantPitch_ ||
         proc_.grandOrgueSwellFilter() != openGoSwellFilter_ ||
         proc_.preloadHeadFrames() != openPreload_ ||
         proc_.polyphonyLimit() != openPolyphony_ ||
         // The other engine switches apply while the organ plays (#1147): the
         // wind model and the tremulants are read every block, the enclosures
         // and the voicing in the mix, the original pitch at each note. The
         // bellows board is set up when the wind system is built, at load.
         sw.enableBellowsBoard != openSwitch_.enableBellowsBoard;
}

void EnginePanel::timerCallback() {
  // Always there while an organ is loaded (#134), and marked when a change
  // here is waiting for it.
  if (shownMode_ != proc_.displayMode()) {
    applyPart();
    resized();
  }
  // The scrolling tab around it follows the rows it shows.
  if (const int h = contentHeight(); h != fittedHeight_) {
    fittedHeight_ = h;
    if (auto* host = findParentComponentOfClass<ScrollHost>()) host->fit();
  }
  const bool offer = onReload != nullptr &&
                     proc_.loadedOrganFile().getFullPathName().isNotEmpty();
  if (reload_.isVisible() != offer) reload_.setVisible(offer);
  // Beside the button that loads, the note about the next load says nothing new.
  if (offer && appliesNote_.isVisible()) {
    appliesNote_.setVisible(false);
    resized();
  }
  // A change made in Settings since the organ loaded waits for it as well.
  const bool pending = offer && (loadingChanged() || proc_.cacheChoicesChangedSinceLoad() || (alsoPending && alsoPending()));
  const bool rebuild = (part_ == Part::Loading || part_ == Part::Organ) && more_.shown() != DisplayMode::Simple &&
                       cacheRebuildPending();
  if (part_ == Part::Organ) {
    syncProfile();
    sampleLoadingNow_.setText(
        profile_.getText() + "  -  " +
            (proc_.organHasOwnLoading() ? scopeName(SettingScope::OrganCopy) : scopeName(SettingScope::AllOrgans)),
        juce::dontSendNotification);
  }
  if (rebuildNote_.isVisible() != rebuild) rebuildNote_.setVisible(rebuild);
  const juce::String reloadText = pending ? TRANS("Load the organ to apply") : TRANS("Load the organ");
  if (reload_.getButtonText() != reloadText) {
    reload_.setButtonText(reloadText);
    reload_.setColour(juce::TextButton::buttonColourId,
                      pending ? juce::Colour(0xff8a5a12) : juce::Colour(0xff2a2f38));
  }

  const auto bytes = proc_.sampleLibrary().residentBytes();
  const auto fmt = proc_.sampleStorage();
  const juce::String format = fmt == SampleStorage::Int16     ? juce::String("16-bit")
                              : fmt == SampleStorage::Int20   ? juce::String("20-bit")
                              : fmt == SampleStorage::Float32 ? TRANS("32-bit float")
                                                              : TRANS("as recorded");
  juce::String text = TRANS("Resident samples: %1 MB (%2 samples, %3, %4%5)")
                          .replace("%1", juce::String(bytes / (1024 * 1024)))
                          .replace("%2", juce::String(proc_.sampleLibrary().residentCount()))
                          .replace("%3", format)
                          .replace("%4", proc_.loadMono()    ? TRANS("mono")
                                         : proc_.monoPedal() ? TRANS("mono pedal")
                                                             : TRANS("stereo"))
                          .replace("%5", proc_.loadSampleRate() > 0.0
                                             ? ", " + juce::String(proc_.loadSampleRate() / 1000.0, 1) + " kHz"
                                             : juce::String());
  if (const auto coded = proc_.sampleLibrary().codedCount(); coded > 0)
    text += "  -  " + TRANS("%1 held compressed").replace("%1", juce::String(static_cast<int>(coded)));
  const auto streamed = proc_.sampleLibrary().streamedCount();
  if (streamed > 0)
    text += "  -  " + TRANS("%1 streamed, %2 MB left on disk")
                              .replace("%1", juce::String(static_cast<int>(streamed)))
                              .replace("%2", juce::String(proc_.sampleLibrary().streamedBytesSaved() /
                                                          (1024 * 1024)));
  if (const auto under = proc_.streamUnderruns(); under > 0)
    text += "  -  " + TRANS("DISK TOO SLOW: %1 underrun(s)").replace("%1", juce::String(static_cast<int>(under)));
  text += "  -  " + TRANS("Voice pool: %1 voices, %2 MB")
                        .replace("%1", juce::String(proc_.voicePool()))
                        .replace("%2", juce::String(proc_.voicePoolBytes(proc_.voicePool()) / (1024 * 1024)));
  memory_.setText(text, juce::dontSendNotification);
}

void EnginePanel::paint(juce::Graphics& g) { g.fillAll(tone(juce::Colour(0xff1b1e24))); }

// The memory settings as combinations worth having, rather than as four
// independent questions. Measured on a 44-stop, 17 GB set these span 21.6 GB
// down to 2.3 GB; the individual controls below can still reach anything.
namespace {
// The memory presets, in the order the box lists them.
struct MemoryPreset {
  bool compress;
  CompressPreset level;
};
constexpr MemoryPreset kMemory[] = {
    {false, CompressPreset::Maximum},
    {true, CompressPreset::Adaptive},
    {true, CompressPreset::Maximum},
    {true, CompressPreset::LossyLight},
};

// The performance presets: from the most the computer can give to what a
// small one keeps up with. Polyphony 0 is the computer's own default, and
// kMostVoices is what the program gives this computer at most.
constexpr int kMostVoices = -1;
struct PerformancePreset {
  bool faster, realtime, everyProcessor;
  int polyphony;
};
constexpr PerformancePreset kPerformance[] = {
    {true, true, true, kMostVoices},
    {true, true, true, 0},
    {true, true, false, 0},
    {true, true, false, 1024},
    {true, true, false, 512},
};
}  // namespace

void EnginePanel::applyProfile(int id) {
  if (id < 1 || id > static_cast<int>(std::size(kMemory))) return;
  applyingProfile_ = true;
  const auto& p = kMemory[id - 1];
  proc_.setSampleStorage(SampleStorage::Int24);
  proc_.setCodeSamples(p.compress);
  if (p.compress) {
    proc_.setCodeLevel(presetLevel(p.level));
    proc_.setCodeLossy(presetLossy(p.level));
    compressLevel_.setSelectedId(levelItem(proc_.codeLevel(), proc_.codeLossy()), juce::dontSendNotification);
  }
  proc_.setPreloadHeadFrames(0);

  storage_.setSelectedId(storageItemId(SampleStorage::Int24), juce::dontSendNotification);
  compress_.setToggleState(p.compress, juce::dontSendNotification);
  enableCompress();
  preload_.setSelectedId(1, juce::dontSendNotification);
  applyingProfile_ = false;
}

void EnginePanel::showSound() {
  sound_.setSelectedId(proc_.loadMono() ? 3 : proc_.monoPedal() ? 2 : 1, juce::dontSendNotification);
}

void EnginePanel::applyPerformance(int id) {
  if (id < 1 || id > static_cast<int>(std::size(kPerformance))) return;
  const auto& p = kPerformance[id - 1];
  proc_.setFasterEngine(p.faster);
  faster_.setToggleState(p.faster, juce::dontSendNotification);
  showFasterUnit();
  if (MasterpieceProcessor::realtimeThreadsSupported()) {
    proc_.setRealtimeThreads(p.realtime);
    realtime_.setToggleState(p.realtime, juce::dontSendNotification);
    showRealtimeUnit();
  }
  proc_.setEveryProcessor(p.everyProcessor);
  everyProcessor_.setToggleState(p.everyProcessor, juce::dontSendNotification);
  // A preset's processors are the automatic count's.
  proc_.setRenderThreadsChosen(0);
  fillRenderThreads();
  proc_.setPolyphonyLimit(p.polyphony == kMostVoices ? proc_.mostVoices() : p.polyphony);
  fillPolyphony();
}

void EnginePanel::syncPerformance() {
  int id = static_cast<int>(std::size(kPerformance)) + 1;  // Custom
  for (size_t i = 0; i < std::size(kPerformance); ++i) {
    const auto& p = kPerformance[i];
    const bool realtime = !MasterpieceProcessor::realtimeThreadsSupported() || proc_.realtimeThreads() == p.realtime;
    if (proc_.fasterEngine() == p.faster && realtime && proc_.everyProcessor() == p.everyProcessor &&
        proc_.renderThreadsChosen() == 0 &&
        proc_.polyphonyLimit() == (p.polyphony == kMostVoices ? proc_.mostVoices() : p.polyphony)) {
      id = static_cast<int>(i) + 1;
      break;
    }
  }
  performance_.setSelectedId(id, juce::dontSendNotification);
}

// Compression codes 16- and 24-bit samples; 20-bit and 32-bit float are held as
// they are. The box keeps its tick, so going back to 16 or 24 bits finds the
// player's choice where it was.
void EnginePanel::enableCompress() {
  const auto st = proc_.sampleStorage();
  const bool coded = st == SampleStorage::Int16 || st == SampleStorage::Int24;
  compress_.setEnabled(coded);
  compressLevel_.setEnabled(coded && proc_.codeSamples());
}

void EnginePanel::syncProfile() {
  int id = kCustomMemory;  // until the settings match a preset
  if (proc_.preloadHeadFrames() == 0 && proc_.sampleStorage() == SampleStorage::Int24)
    for (size_t i = 0; i < std::size(kMemory); ++i) {
      const auto& p = kMemory[i];
      if (proc_.codeSamples() == p.compress &&
          (!p.compress || compressPreset(proc_.codeLevel(), proc_.codeLossy()) == p.level)) {
        id = static_cast<int>(i) + 1;
        break;
      }
    }
  applyingProfile_ = true;
  profile_.setSelectedId(id, juce::dontSendNotification);
  applyingProfile_ = false;
}

// The folder as the player sees it: the chosen one, or the default place
// named as such, since an empty field would look like a missing setting.
void EnginePanel::showCacheDir() {
  const auto chosen = proc_.cacheDirectorySetting();
  cacheDirValue_.setText(chosen.getFullPathName().isEmpty()
                             ? TRANS("Default (%1)").replace("%1", proc_.cacheDirectory().getFullPathName())
                             : chosen.getFullPathName(),
                         juce::dontSendNotification);
  cacheDirValue_.setTooltip(proc_.cacheDirectory().getFullPathName());
  juce::int64 bytes = 0;
  for (const auto& f : sampleCacheFiles(proc_.cacheDirectory())) bytes += f.getSize();
  cacheDelete_.setEnabled(bytes > 0 && !proc_.cacheWriting());
  cacheDelete_.setTooltip(
      bytes > 0 ? TRANS("The sample cache in this folder: %1. Each organ reads its samples again on its next load.")
                      .replace("%1", juce::File::descriptionOfSizeInBytes(bytes))
                : TRANS("No sample cache in this folder"));
}

void EnginePanel::showOrganCache() {
  const auto file = proc_.organCacheFile();
  juce::int64 bytes = 0;
  if (file != juce::File())
    bytes = file.getSize() + file.getSiblingFile(file.getFileName() + ".part").getSize();
  organCacheDelete_.setEnabled(bytes > 0 && !proc_.cacheWriting());
  organCacheDelete_.setTooltip(
      bytes > 0 ? TRANS("This organ's sample cache: %1. The organ reads its samples again on its next load.")
                      .replace("%1", juce::File::descriptionOfSizeInBytes(bytes))
                : TRANS("No sample cache for this organ"));
}

void EnginePanel::showPackageDir() {
  const auto dir = proc_.packageDirectory();
  packageDirValue_.setText(dir.getFullPathName().isEmpty() ? TRANS("None") : dir.getFullPathName(),
                           juce::dontSendNotification);
  packageDirValue_.setTooltip(dir.getFullPathName());
  packageDirClear_.setEnabled(dir.getFullPathName().isNotEmpty());
}

// The folder as the player sees it: the one they named, or the one derived
// from the definition's path, marked as derived so the two cannot be
// confused.
void EnginePanel::showOrganRoot() {
  const auto chosen = proc_.organRootOverride();
  organRootValue_.setText(chosen.getFullPathName().isEmpty()
                              ? TRANS("From the definition (%1)").replace("%1", juce::String(proc_.organRootDir()))
                              : TRANS("%1  -- loads next time").replace("%1", chosen.getFullPathName()),
                          juce::dontSendNotification);
}

void EnginePanel::showPreload(int64_t frames) {
  const int64_t rate = 48000;
  const int id = frames == 0 ? 1 : frames == 1 ? 4 : frames >= 2 * rate ? 2 : 3;
  if ((id == 2 || id == 3) && preload_.indexOfItemId(id) < 0)
    preload_.addItem(id == 2 ? TRANS("Loop + 2 s (earlier choice)") : TRANS("Loop + 1 s (earlier choice)"), id);
  preload_.setSelectedId(id, juce::dontSendNotification);
}

void EnginePanel::showStreamPercent(int percent) {
  streamHead_.setSelectedId(percent >= 75 ? 4 : percent >= 50 ? 3 : percent >= 25 ? 2 : 1,
                             juce::dontSendNotification);
}

void EnginePanel::showReleaseBuffer(double seconds) {
  releaseBuffer_.clear(juce::dontSendNotification);
  // 0.25, 0.5, 1, 2: as few digits as the length needs.
  const auto secs = [](double s) {
    auto t = juce::String(s, 2);
    while (t.endsWithChar('0')) t = t.dropLastCharacters(1);
    if (t.endsWithChar('.')) t = t.dropLastCharacters(1);
    return TRANS("%1 s").replace("%1", t);
  };
  // Automatic names the length the loaded organ's disk was given.
  releaseBuffer_.addItem(proc_.loadedOrganFile().getFullPathName().isNotEmpty() &&
                                 proc_.releaseBufferSeconds() <= 0.0
                             ? TRANS("Automatic (%1)").replace("%1", secs(proc_.streamSeconds()))
                             : TRANS("Automatic"),
                         1);
  static const double kSeconds[] = {0.25, 0.5, 1.0, 2.0};
  int id = 1;
  for (int i = 0; i < 4; ++i) {
    releaseBuffer_.addItem(secs(kSeconds[i]), i + 2);
    if (seconds > 0.0 && std::abs(seconds - kSeconds[i]) < 0.001) id = i + 2;
  }
  // A length set in the file and not in the list is shown as it is.
  if (seconds > 0.0 && id == 1) {
    releaseBuffer_.addItem(secs(seconds), 6);
    id = 6;
  }
  releaseBuffer_.setSelectedId(id, juce::dontSendNotification);
}

void EnginePanel::enableStreamControls(bool on) {
  releases_.setEnabled(!proc_.shortReleases());  // short releases choose for themselves
  streamHead_.setEnabled(on);
  releaseBuffer_.setEnabled(on);
  releaseBufferLabel_.setEnabled(on);
}

// The buttons at their full height, whatever the rows above need (#149).
// Read left to right they go from discarding to committing hardest. "Load
// the organ" is laid out even while it is hidden, so the others do not jump
// when it appears.
void EnginePanel::layoutFooter(juce::Rectangle<int> footer) {
  for (auto& [b, w] : std::initializer_list<std::pair<juce::TextButton*, int>>{{&revert_, 160}, {&reload_, 260}}) {
    if (b == &reload_ ? onReload == nullptr : !b->isVisible()) continue;
    b->setBounds(footer.removeFromLeft(juce::jmin(w, footer.getWidth())).reduced(0, 2));
    footer.removeFromLeft(kGap);
  }
}

void EnginePanel::applyPart() {
  shownMode_ = proc_.displayMode();
  // What each display mode adds to the one before it: Simple has the presets,
  // Standard what most players change, Advanced the rest.
  const DisplayLevels loading{{
      {&profileLabel_, &profile_, &soundLabel_, &sound_, &stream_, &shortReleases_, &appliesNote_},
      {&wind_, &tremulant_, &originalPitch_, &preloadLabel_, &preload_, &storageLabel_, &storage_, &releasesLabel_,
       &releases_, &releaseLengthLabel_, &releaseLength_},
      {&simpleWav_, &bellows_, &enclosure_, &voicing_, &compress_, &compressLevel_, &streamHead_, &rateLabel_, &rate_,
       &releaseCutoffLabel_, &releaseCutoff_, &releaseTailLabel_, &releaseTail_, &releaseShortLabel_, &releaseShort_,
       &releaseXfadeLabel_, &releaseXfade_, &releaseCurveLabel_, &releaseCurve_, &releaseBufferLabel_,
       &releaseBuffer_},
  }};
  const DisplayLevels organ{{
      {&sampleLoading_, &sampleLoadingNow_, &memory_},
      {&sparseLabel_, &sparse_, &programCouplers_, &organCacheLabel_, &organCache_, &organCacheDelete_},
      {&portable_, &organRootLabel_, &organRootValue_, &organRootChoose_, &organRootDefault_},
  }};
  const DisplayLevels performance{{
      {&performanceLabel_, &performance_},
      {&polyphonyLabel_, &polyphony_, &autoVoices_},
      {&faster_, &realtime_, &everyProcessor_, &bindThreads_, &quickSleep_, &fullClock_, &renderThreadsLabel_,
       &renderThreads_, &memLimitLabel_, &memLimit_, &memReserveLabel_, &memReserve_},
  }};
  // The cache's choices from Simple on: the first load of a large organ waits
  // on it (#565).
  const DisplayLevels general{{
      {&displayModeLabel_, &displayMode_, &reopen_, &fullScreenStart_, &stopGlow_, &cacheLabel_, &cache_,
       &cacheWhenLabel_, &cacheWhen_},
      {&openOnLabel_, &openOn_, &cacheDirLabel_, &cacheDirValue_, &cacheDirChoose_, &cacheDirDefault_, &cacheDelete_,
       &playWhileLoading_, &playTradeoff_, &memoryFullLabel_, &memoryFull_},
      {&loadTicks_, &packageDirLabel_, &packageDirValue_, &packageDirChoose_, &packageDirClear_, &loadFirstLabel_,
       &loadFirst_, &forgetPlayed_, &countPlayed_, &showLoaded_},
  }};
  displayMode_.setSelectedId(1 + static_cast<int>(shownMode_), juce::dontSendNotification);
  const DisplayLevels& mine = part_ == Part::Loading       ? loading
                              : part_ == Part::Organ       ? organ
                              : part_ == Part::Performance ? performance
                                                           : general;
  const auto here = [&mine](const juce::Component* c) {
    return std::any_of(mine.begin(), mine.end(), [c](const auto& l) { return std::find(l.begin(), l.end(), c) != l.end(); });
  };
  // The timer shows the button that loads and the note on the cache when they
  // apply.
  for (auto* c : getChildren())
    if (c != &reload_ && c != &rebuildNote_ && !here(c)) c->setVisible(false);
  more_.apply(mine, [this](const juce::Component* c) {
    if (c == &realtime_) return MasterpieceProcessor::realtimeThreadsSupported();
    if (c == &bindThreads_) return MasterpieceProcessor::bindThreadsSupported();
    if (c == &fullClock_) return MasterpieceProcessor::fullClockSupported();
    return true;
  });
  // Simple hides the controls that Custom stands for, so there Custom names
  // settings that match no preset and cannot be chosen.
  const bool custom = more_.shown() != DisplayMode::Simple;
  profile_.setItemEnabled(kCustomMemory, custom);
  performance_.setItemEnabled(6, custom);
}

int EnginePanel::contentHeight() const {
  // The lowest row's bottom, as resized() last placed them. The buttons are
  // in the footer, outside the scrolling rows (#1394).
  int bottom = 0;
  for (auto* c : getChildren())
    if (c->isVisible()) bottom = juce::jmax(bottom, c->getBottom());
  return bottom + 12;
}

void EnginePanel::resized() {
  auto r = getLocalBounds().reduced(12);
  // Every row at its full height however little room is left, so that
  // contentHeight() can say what the rows need and the tab around them scroll
  // to all of them. Cut to the room, the last rows came out with no height
  // and were measured that way (the Loading tab on a Mac, D565).
  r.setHeight(1 << 20);
  // A setting a preset above it sets is indented under it (#634); its box
  // stays in line with the others.
  constexpr int kIndent = 20;
  const auto line = [&r](juce::Component& c, int indent = 0) {
    if (!c.isVisible()) return;
    c.setBounds(r.removeFromTop(kRow).withTrimmedLeft(indent));
    r.removeFromTop(2);
  };
  const auto pair = [&r](juce::Component& label, juce::Component& box, int w, int indent = 0) {
    if (!box.isVisible()) return;
    auto row = r.removeFromTop(kRow);
    label.setBounds(row.removeFromLeft(180).withTrimmedLeft(indent));
    box.setBounds(row.removeFromLeft(w));
    r.removeFromTop(6);
  };
  const auto folder = [&r](juce::Label& label, juce::Label& value,
                           std::initializer_list<std::pair<juce::TextButton*, int>> buttons) {
    if (!value.isVisible()) return;
    auto row = r.removeFromTop(kRow);
    label.setBounds(row.removeFromLeft(180));
    for (const auto& [b, w] : buttons) {
      b->setBounds(row.removeFromRight(roomFor(*b, w, kRow - 4)).reduced(0, 2));
      row.removeFromRight(6);
    }
    value.setBounds(row);
    r.removeFromTop(6);
  };

  // The organ: how its samples are held, a step away.
  if (sampleLoading_.isVisible()) {
    auto row = r.removeFromTop(kRow);
    sampleLoading_.setBounds(row.removeFromLeft(180).reduced(0, 1));
    row.removeFromLeft(8);
    sampleLoadingNow_.setBounds(row);
    r.removeFromTop(kGap);
  }
  // Every organ, or its own copy: what it plays through, then how it is loaded.
  {
    std::vector<juce::Component*> boxes;
    for (auto* b : std::initializer_list<juce::Component*>{&simpleWav_, &wind_, &bellows_, &tremulant_, &enclosure_, &voicing_,
                                                           &originalPitch_})
      if (b->isVisible()) boxes.push_back(b);
    // Two columns where the longest label fits in half the width.
    const size_t columns = r.getWidth() >= 600 ? 2 : 1;
    for (size_t i = 0; i < boxes.size(); i += columns) {
      auto row = r.removeFromTop(kRow);
      const int w = row.getWidth() / static_cast<int>(columns);
      for (size_t c = 0; c < columns && i + c < boxes.size(); ++c) boxes[i + c]->setBounds(row.removeFromLeft(w));
      r.removeFromTop(2);
    }
  }
  if (wind_.isVisible()) r.removeFromTop(kGap);
  pair(profileLabel_, profile_, 380);
  if (profile_.isVisible()) r.removeFromTop(4);
  // What the memory preset sets, under it.
  pair(preloadLabel_, preload_, 260, kIndent);
  pair(storageLabel_, storage_, 260, kIndent);
  // A box and its choices side by side, the choices just past the box's
  // text: at the far right of a wide window they sat out of sight (#1580).
  const auto boxWithChoices = [&r](juce::ToggleButton& box, juce::ComboBox& choices, int indent = 0) {
    if (!box.isVisible()) return;
    auto row = r.removeFromTop(kRow).withTrimmedLeft(indent);
    // The tick and the text as the look and feel draws them.
    const float fontSize = juce::jmin(15.0f, static_cast<float>(kRow) * 0.75f);
    const int text = juce::roundToInt(fontSize * 1.1f) + 10 + 2 +
                     juce::GlyphArrangement::getStringWidthInt(juce::Font(juce::FontOptions(fontSize)),
                                                               box.getButtonText());
    box.setBounds(row.removeFromLeft(juce::jmin(text + 8, juce::jmax(0, row.getWidth() - 230))));
    choices.setBounds(row.removeFromLeft(230).reduced(0, 2));
    r.removeFromTop(2);
  };
  boxWithChoices(compress_, compressLevel_, kIndent);
  if (compress_.isVisible()) r.removeFromTop(4);
  pair(soundLabel_, sound_, 380);
  boxWithChoices(stream_, streamHead_);
  line(shortReleases_);
  if (profile_.isVisible()) r.removeFromTop(kGap);
  pair(releasesLabel_, releases_, 300);
  pair(rateLabel_, rate_, 260);
  pair(sparseLabel_, sparse_, 300);
  pair(releaseLengthLabel_, releaseLength_, 300);
  pair(releaseCutoffLabel_, releaseCutoff_, 300);
  pair(releaseTailLabel_, releaseTail_, 380);
  pair(releaseShortLabel_, releaseShort_, 300);
  pair(releaseXfadeLabel_, releaseXfade_, 300);
  pair(releaseCurveLabel_, releaseCurve_, 300);
  pair(releaseBufferLabel_, releaseBuffer_, 300);
  line(programCouplers_);
  line(portable_);
  if (organCache_.isVisible()) {
    auto row = r.removeFromTop(kRow);
    organCacheLabel_.setBounds(row.removeFromLeft(180));
    organCache_.setBounds(row.removeFromLeft(200));
    row.removeFromLeft(8);
    organCacheDelete_.setBounds(row.removeFromLeft(roomFor(organCacheDelete_, 200, kRow)));
    r.removeFromTop(6);
  }
  folder(organRootLabel_, organRootValue_, {{&organRootChoose_, 90}, {&organRootDefault_, 80}});
  // The cache note's row is kept while the organ's rows show, so nothing
  // jumps when it appears.
  if (appliesNote_.isVisible()) appliesNote_.setBounds(r.removeFromTop(kRow));
  if ((part_ == Part::Loading || part_ == Part::Organ) && more_.shown() != DisplayMode::Simple)
    rebuildNote_.setBounds(r.removeFromTop(kRow));
  if (memory_.isVisible()) {
    r.removeFromTop(kGap);
    memory_.setBounds(r.removeFromTop(kRow * 2));
  }

  // Performance: the engine, for every organ.
  pair(performanceLabel_, performance_, 380);
  if (performance_.isVisible()) r.removeFromTop(4);
  // What the performance preset sets, under it.
  line(faster_, kIndent);
  line(realtime_, kIndent);
  line(everyProcessor_, kIndent);
  line(bindThreads_, kIndent);
  line(quickSleep_, kIndent);
  line(fullClock_, kIndent);
  if (faster_.isVisible()) r.removeFromTop(4);
  pair(renderThreadsLabel_, renderThreads_, 300, kIndent);
  pair(polyphonyLabel_, polyphony_, 300, kIndent);
  line(autoVoices_, kIndent);
  if (performance_.isVisible()) r.removeFromTop(kGap);
  pair(memLimitLabel_, memLimit_, 300);
  pair(memReserveLabel_, memReserve_, 300);
  if (memLimit_.isVisible()) r.removeFromTop(4);

  // General: the display mode, start, folders and the cache, for every organ.
  pair(displayModeLabel_, displayMode_, 300);
  if (displayMode_.isVisible()) r.removeFromTop(kGap);
  line(reopen_);
  line(fullScreenStart_);
  line(stopGlow_);
  line(loadTicks_);
  if (reopen_.isVisible()) r.removeFromTop(4);
  pair(openOnLabel_, openOn_, 300);
  folder(cacheDirLabel_, cacheDirValue_, {{&cacheDirChoose_, 90}, {&cacheDirDefault_, 80}, {&cacheDelete_, 130}});
  folder(packageDirLabel_, packageDirValue_, {{&packageDirChoose_, 90}, {&packageDirClear_, 80}});
  pair(cacheLabel_, cache_, 300);
  pair(cacheWhenLabel_, cacheWhen_, 300);
  if (playWhileLoading_.isVisible()) r.removeFromTop(4);
  line(playWhileLoading_);
  if (playTradeoff_.isVisible()) {
    playTradeoff_.setBounds(r.removeFromTop(48).withTrimmedLeft(kIndent));
    r.removeFromTop(4);
  }
  pair(memoryFullLabel_, memoryFull_, 300);
  if (loadFirst_.isVisible()) {
    auto row = r.removeFromTop(kRow);
    loadFirstLabel_.setBounds(row.removeFromLeft(180));
    loadFirst_.setBounds(row.removeFromLeft(juce::jmin(200, row.getWidth() - 98)));
    row.removeFromLeft(8);
    forgetPlayed_.setBounds(row.removeFromLeft(90).reduced(0, 1));
  }
  line(countPlayed_);
  line(showLoaded_);
  more_.place(r, kRow);
}

void EnginePanel::showLoadFirst() {
  // When memory is full holds either way.
  const bool on = playWhileLoading_.getToggleState();
  loadFirst_.setEnabled(on);
  loadFirstLabel_.setEnabled(on);
  forgetPlayed_.setEnabled(on);
  countPlayed_.setEnabled(on);
  showLoaded_.setEnabled(on);
}

// ---------------------------------------------------------------- reverb

ReverbPanel::ReverbPanel(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(enabled_);
  enabled_.setToggleState(proc_.convolver().enabled(), juce::dontSendNotification);
  enabled_.onClick = [this] {
    proc_.convolver().setEnabled(enabled_.getToggleState());
    proc_.markSettingsDirty();
  };

  addAndMakeVisible(load_);
  load_.onClick = [this] {
    chooser_ = std::make_unique<juce::FileChooser>(
        TRANS("Choose an impulse response"), proc_.dialogFolder("ir"), "*.wav;*.aiff;*.aif;*.flac");
    chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                              juce::FileBrowserComponent::canSelectFiles,
                          [this](const juce::FileChooser& fc) {
                            if (fc.getURLResults().isEmpty()) return;  // cancelled
                            const auto f = pickedFile(fc);
                            proc_.rememberDialogFolder("ir", f);
                            juce::String why;
                            if (!f.existsAsFile())
                              why = TRANS("The file could not be read where it is.");
                            else if (!proc_.convolver().loadImpulseResponse(f))
                              why = TRANS("%1 is not an impulse response Masterpiece can read (WAV, AIFF or FLAC).")
                                        .replace("%1", f.getFileName());
                            if (why.isNotEmpty()) {
                              juce::Logger::writeToLog("impulse response not loaded: " +
                                                       f.getFullPathName() + ": " + why);
                              juce::AlertWindow::showMessageBoxAsync(
                                  juce::MessageBoxIconType::WarningIcon,
                                  TRANS("The impulse response was not loaded"), why);
                              return;
                            }
                            irName_.setText(TRANS("IR: %1").replace("%1", f.getFileName()), juce::dontSendNotification);
                            irName_.setTooltip({});
                            enabled_.setToggleState(true, juce::sendNotification);
                            proc_.markSettingsDirty();
                          });
  };

  addAndMakeVisible(clear_);
  clear_.onClick = [this] {
    proc_.clearRoom();
    irName_.setText(TRANS("No IR loaded"), juce::dontSendNotification);
    irName_.setTooltip({});
  };

  addAndMakeVisible(irName_);
  const auto away = proc_.roomAway();
  styleLabel(irName_, proc_.convolver().hasImpulseResponse()
                          ? TRANS("IR: %1").replace("%1", proc_.convolver().impulseResponseName())
                      : away.isNotEmpty()
                          ? TRANS("IR: %1").replace("%1", away.fromLastOccurrenceOf("/", false, false)
                                                              .fromLastOccurrenceOf("\\", false, false)) +
                                ". " + TRANS("The file could not be read where it is.")
                          : TRANS("No IR loaded"));
  irName_.setTooltip(away);

  addAndMakeVisible(mixLabel_);
  styleLabel(mixLabel_, TRANS("Wet"));
  addAndMakeVisible(mix_);
  mix_.setRange(0.0, 1.0, 0.01);
  styleFader(mix_, fader::evenTicks(0.0, 1.0), fader::kNoUnity);
  mix_.setValue(proc_.convolver().mix(), juce::dontSendNotification);
  mix_.onValueChange = [this] {
    proc_.convolver().setMix(static_cast<float>(mix_.getValue()));
    proc_.markSettingsDirty();
  };

  addAndMakeVisible(midi_);
  midi_.setTooltip(TRANS("Learn a knob or a pedal for the wet level"));
  midi_.onClick = [this] { midiMenu(); };

  addChildComponent(pairsHeading_);
  addChildComponent(pairsScope_);
  styleLabel(pairsHeading_, TRANS("Other output pairs"));
  buildPairRooms();
  startTimerHz(10);
}

ReverbPanel::~ReverbPanel() { stopTimer(); }

void ReverbPanel::buildPairRooms() {
  pairRooms_.clear();
  for (const auto& b : proc_.mixer().buses) {
    if (b.id.value <= 1) continue;
    PairRoom row;
    row.busId = b.id.value;
    const int id = row.busId;
    const BusReverb* now = proc_.mixer().reverbFor(b.id);
    row.on = std::make_unique<juce::ToggleButton>(TRANS("Pair %1").replace("%1", juce::String(id)));
    row.on->setToggleState(now != nullptr && now->active(), juce::dontSendNotification);
    row.on->onClick = [this, id] {
      for (auto& r : pairRooms_) {
        if (r.busId != id) continue;
        const BusReverb* has = proc_.mixer().reverbFor(BusId{id});
        const bool on = r.on->getToggleState();
        // A pair turned on with no file of its own takes the first pair's
        // room; with none there either, the player picks one.
        std::string file = has != nullptr ? has->irFile : std::string();
        if (on && file.empty() && proc_.convolver().hasImpulseResponse())
          file = proc_.convolver().impulseResponseFile().getFullPathName().toStdString();
        if (on && file.empty()) {
          r.on->setToggleState(false, juce::dontSendNotification);
          choosePairRoom(id);
          return;
        }
        const float mix = has != nullptr ? has->mix : proc_.convolver().mix();
        if (!file.empty()) proc_.setBusReverb(id, file, mix, on);
        r.mix->setValue(mix, juce::dontSendNotification);
        showPairRoom(r);
        return;
      }
    };
    row.load = std::make_unique<juce::TextButton>(TRANS("Load impulse response..."));
    row.load->onClick = [this, id] { choosePairRoom(id); };
    row.name = std::make_unique<juce::Label>();
    row.mix = std::make_unique<juce::Slider>(juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight);
    row.mix->setRange(0.0, 1.0, 0.01);
    styleFader(*row.mix, fader::evenTicks(0.0, 1.0), fader::kNoUnity);
    row.mix->setValue(now != nullptr ? now->mix : proc_.convolver().mix(), juce::dontSendNotification);
    row.mix->setTooltip(TRANS("Wet"));
    auto* mix = row.mix.get();
    row.mix->onValueChange = [this, id, mix] { proc_.setBusReverbMix(id, static_cast<float>(mix->getValue())); };
    addAndMakeVisible(*row.on);
    addAndMakeVisible(*row.load);
    addAndMakeVisible(*row.name);
    addAndMakeVisible(*row.mix);
    pairRooms_.push_back(std::move(row));
    showPairRoom(pairRooms_.back());
  }
  pairsShown_ = static_cast<int>(proc_.mixer().buses.size());
  pairsHeading_.setVisible(!pairRooms_.empty());
  pairsScope_.setVisible(!pairRooms_.empty());
}

void ReverbPanel::showPairRoom(PairRoom& row) {
  const BusReverb* r = proc_.mixer().reverbFor(BusId{row.busId});
  const juce::String file = r != nullptr ? juce::String(r->irFile) : juce::String();
  styleLabel(*row.name, file.isEmpty() ? TRANS("No IR loaded")
                                       : TRANS("IR: %1").replace("%1", juce::File(file).getFileName()));
  row.mix->setEnabled(r != nullptr && r->active());
}

void ReverbPanel::choosePairRoom(int busId) {
  chooser_ = std::make_unique<juce::FileChooser>(TRANS("Choose an impulse response"), proc_.dialogFolder("ir"),
                                                 "*.wav;*.aiff;*.aif;*.flac");
  juce::Component::SafePointer<ReverbPanel> self(this);
  chooser_->launchAsync(
      juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
      [self, busId](const juce::FileChooser& fc) {
        if (self == nullptr || fc.getURLResults().isEmpty()) return;  // closed, or cancelled
        const auto f = pickedFile(fc);
        self->proc_.rememberDialogFolder("ir", f);
        // Read once here, so a file that is no room is said at once.
        Convolver probe;
        if (!f.existsAsFile() || !probe.loadImpulseResponse(f)) {
          const auto why = !f.existsAsFile()
                               ? TRANS("The file could not be read where it is.")
                               : TRANS("%1 is not an impulse response Masterpiece can read (WAV, AIFF or FLAC).")
                                     .replace("%1", f.getFileName());
          juce::Logger::writeToLog("impulse response not loaded: " + f.getFullPathName() + ": " + why);
          juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                 TRANS("The impulse response was not loaded"), why);
          return;
        }
        const BusReverb* has = self->proc_.mixer().reverbFor(BusId{busId});
        const float mix = has != nullptr ? has->mix : self->proc_.convolver().mix();
        self->proc_.setBusReverb(busId, f.getFullPathName().toStdString(), mix, true);
        for (auto& r : self->pairRooms_)
          if (r.busId == busId) {
            r.on->setToggleState(true, juce::dontSendNotification);
            r.mix->setValue(mix, juce::dontSendNotification);
            self->showPairRoom(r);
          }
      });
}

void ReverbPanel::midiMenu() {
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  juce::PopupMenu menu;
  const bool mapped = MidiEventDialog::addMappings(menu, map, MidiTargetKind::ReverbWet, 0);
  menu.addItem(1, TRANS("Learn: move the knob or pedal"));
  menu.addItem(2, TRANS("Clear mapping"), mapped);
  juce::Component::SafePointer<ReverbPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&midi_), [self](int choice) {
    if (self == nullptr) return;
    if (choice == 1) self->proc_.beginLearn(MidiTargetKind::ReverbWet, 0, false);
    if (choice == 2) self->proc_.clearObjectMapping(MidiTargetKind::ReverbWet, 0);
  });
}

void ReverbPanel::timerCallback() {
  if (!mix_.isMouseButtonDown()) {
    const double now = proc_.convolver().mix();
    if (std::abs(mix_.getValue() - now) > 0.004) mix_.setValue(now, juce::dontSendNotification);
  }
  // A remote can switch it, too.
  enabled_.setToggleState(proc_.convolver().enabled(), juce::dontSendNotification);
  const auto& map = proc_.midiMap();
  const bool learning = map.learning() && map.learningKind() == MidiTargetKind::ReverbWet;
  midi_.setButtonText(learning ? TRANS("Move it...") : TRANS("MIDI"));
  // The Mixer tab can change the number of pairs while this tab is open.
  if (static_cast<int>(proc_.mixer().buses.size()) != pairsShown_) {
    buildPairRooms();
    resized();
  }
}

void ReverbPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  enabled_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(kGap);
  auto row = r.removeFromTop(kRow);
  // As wide as its words, in any language.
  load_.setBounds(row.removeFromLeft(juce::jmax(110, load_.getBestWidthForHeight(kRow))));
  row.removeFromLeft(kGap);
  clear_.setBounds(row.removeFromLeft(roomFor(clear_, 80, kRow)));
  row.removeFromLeft(kGap);
  irName_.setBounds(row);
  r.removeFromTop(kGap);
  row = r.removeFromTop(kRow);
  mixLabel_.setBounds(row.removeFromLeft(roomFor(mixLabel_, 60)));
  mix_.setBounds(row.removeFromLeft(320));
  row.removeFromLeft(kGap);
  midi_.setBounds(row.removeFromLeft(70));
  r.removeFromTop(kGap);

  if (pairRooms_.empty()) return;
  r.removeFromTop(kGap);
  row = r.removeFromTop(kRow);
  pairsScope_.place(row);
  pairsHeading_.setBounds(row);
  r.removeFromTop(4);
  const int loadW = juce::jmax(110, pairRooms_.front().load->getBestWidthForHeight(kRow));
  for (auto& p : pairRooms_) {
    row = r.removeFromTop(kRow);
    r.removeFromTop(4);
    p.on->setBounds(row.removeFromLeft(90));
    p.load->setBounds(row.removeFromLeft(loadW).reduced(0, 1));
    row.removeFromLeft(kGap);
    p.mix->setBounds(row.removeFromRight(juce::jmin(240, row.getWidth() / 2)).reduced(0, 2));
    row.removeFromRight(kGap);
    p.name->setBounds(row);
  }
}

// ------------------------------------------------------------- metronome

MetronomePanel::MetronomePanel(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(enabled_);
  enabled_.setClickingTogglesState(true);
  enabled_.setColour(juce::TextButton::buttonOnColourId, juce::Colour(0xff2e7d32));
  showRunning(proc_.metronome().enabled());
  enabled_.onClick = [this] {
    proc_.metronome().setEnabled(enabled_.getToggleState());
    showRunning(enabled_.getToggleState());
  };
  for (auto [b, step] : {std::pair{&minus5_, -5}, {&minus1_, -1}, {&plus1_, 1}, {&plus5_, 5}}) {
    addAndMakeVisible(*b);
    b->onClick = [this, step = step] {
      tempo_.setValue(tempo_.getValue() + step, juce::sendNotificationSync);
    };
  }
  minus5_.setTooltip(TRANS("5 beats a minute slower"));
  minus1_.setTooltip(TRANS("1 beat a minute slower"));
  plus1_.setTooltip(TRANS("1 beat a minute faster"));
  plus5_.setTooltip(TRANS("5 beats a minute faster"));

  addAndMakeVisible(tempoLabel_);
  styleLabel(tempoLabel_, TRANS("Tempo"));
  addAndMakeVisible(tempo_);
  tempo_.setRange(20.0, 300.0, 1.0);
  tempo_.setValue(proc_.metronome().tempo(), juce::dontSendNotification);
  tempo_.setTextValueSuffix(" bpm");
  tempo_.onValueChange = [this] { proc_.metronome().setTempo(tempo_.getValue()); };

  addAndMakeVisible(beatsLabel_);
  styleLabel(beatsLabel_, TRANS("Beats per bar"));
  addAndMakeVisible(beats_);
  beats_.setRange(0.0, 12.0, 1.0);
  beats_.setValue(proc_.metronome().beatsPerBar(), juce::dontSendNotification);
  beats_.onValueChange = [this] {
    proc_.metronome().setBeatsPerBar(static_cast<int>(beats_.getValue()));
  };

  addAndMakeVisible(levelLabel_);
  styleLabel(levelLabel_, TRANS("Level"));
  addAndMakeVisible(level_);
  level_.setRange(0.0, 1.0, 0.01);
  styleFader(level_, fader::evenTicks(0.0, 1.0), fader::kNoUnity);
  level_.setValue(proc_.metronome().level(), juce::dontSendNotification);
  level_.onValueChange = [this] {
    proc_.metronome().setLevel(static_cast<float>(level_.getValue()));
  };

  // The click's sound (#1181), in the order of Metronome::Sound.
  addAndMakeVisible(soundLabel_);
  styleLabel(soundLabel_, TRANS("Sound"));
  addAndMakeVisible(sound_);
  sound_.addItem(TRANS("Electronic beep"), 1);
  sound_.addItem(TRANS("Wood block"), 2);
  sound_.addItem(TRANS("Pendulum"), 3);
  sound_.setTooltip(TRANS("Pendulum: a tick, with a bell on the first beat."));
  sound_.setSelectedId(static_cast<int>(proc_.metronome().sound()) + 1, juce::dontSendNotification);
  sound_.onChange = [this] {
    if (sound_.getSelectedId() > 0)
      proc_.metronome().setSound(static_cast<Metronome::Sound>(sound_.getSelectedId() - 1));
  };

  // The pair the click goes to (#1415): headphones on another pair hear it,
  // and the speakers on the main pair do not.
  addAndMakeVisible(outputLabel_);
  styleLabel(outputLabel_, TRANS("Output"));
  addAndMakeVisible(output_);
  output_.addItem(TRANS("Main"), 1);
  const int outs = proc_.getTotalNumOutputChannels();
  for (int pair = 1; 2 * pair + 1 < outs; ++pair)
    output_.addItem(TRANS("Outputs %1-%2").replace("%1", juce::String(2 * pair + 1)).replace("%2", juce::String(2 * pair + 2)),
                    pair + 1);
  if (proc_.metronomePair() > 0 && output_.indexOfItemId(proc_.metronomePair() + 1) < 0)
    output_.addItem(TRANS("Outputs %1-%2").replace("%1", juce::String(2 * proc_.metronomePair() + 1))
                        .replace("%2", juce::String(2 * proc_.metronomePair() + 2)),
                    proc_.metronomePair() + 1);
  output_.setSelectedId(proc_.metronomePair() + 1, juce::dontSendNotification);
  output_.setTooltip(TRANS("The pair the click plays on. Headphones on another pair let the player hear it "
                           "while the organ plays on the speakers. A pair the device does not have plays on "
                           "the main pair."));
  output_.onChange = [this] {
    if (output_.getSelectedId() > 0) proc_.setMetronomePair(output_.getSelectedId() - 1);
  };

  addAndMakeVisible(beat_);
  styleLabel(beat_, "");
  startTimerHz(12);
}

void MetronomePanel::showRunning(bool on) {
  enabled_.setToggleState(on, juce::dontSendNotification);
  enabled_.setButtonText(on ? TRANS("Stop") : TRANS("Start"));
}

MetronomePanel::~MetronomePanel() {
  stopTimer();
  proc_.rememberMetronome();
}

void MetronomePanel::timerCallback() {
  // A tab of the settings window that is not the one on show.
  if (!isShowing()) return;
  // The metronome can be changed elsewhere while this is on show: over MIDI,
  // or in the Metronome window and the Settings tab, which are two panels.
  auto& m = proc_.metronome();
  if (enabled_.getToggleState() != m.enabled()) showRunning(m.enabled());
  if (!tempo_.isMouseButtonDown() && tempo_.getValue() != m.tempo())
    tempo_.setValue(m.tempo(), juce::dontSendNotification);
  if (!beats_.isMouseButtonDown() && static_cast<int>(beats_.getValue()) != m.beatsPerBar())
    beats_.setValue(m.beatsPerBar(), juce::dontSendNotification);
  if (!level_.isMouseButtonDown() && std::abs(level_.getValue() - m.level()) > 0.001)
    level_.setValue(m.level(), juce::dontSendNotification);
  if (!sound_.isPopupActive() && sound_.getSelectedId() != static_cast<int>(m.sound()) + 1)
    sound_.setSelectedId(static_cast<int>(m.sound()) + 1, juce::dontSendNotification);
  const int b = m.currentBeat();
  beat_.setText(b > 0 ? TRANS("Beat %1").replace("%1", juce::String(b)) : juce::String(), juce::dontSendNotification);
}

void MetronomePanel::resized() {
  auto r = getLocalBounds().reduced(12);
  enabled_.setBounds(r.removeFromTop(2 * kRow).withWidth(juce::jmin(r.getWidth(), 440)));
  r.removeFromTop(kGap);
  auto row = [&r]() { auto x = r.removeFromTop(kRow); r.removeFromTop(4); return x; };
  auto a = row();
  tempoLabel_.setBounds(a.removeFromLeft(120));
  tempo_.setBounds(a.removeFromLeft(320));
  // The steps under the slider, each as wide as a finger.
  auto steps = row().withTrimmedLeft(120).withWidth(320);
  const int w = steps.getWidth() / 4;
  for (auto* b : {&minus5_, &minus1_, &plus1_, &plus5_}) b->setBounds(steps.removeFromLeft(w).reduced(2, 0));
  auto b = row();
  beatsLabel_.setBounds(b.removeFromLeft(120));
  beats_.setBounds(b.removeFromLeft(320));
  auto c = row();
  levelLabel_.setBounds(c.removeFromLeft(120));
  level_.setBounds(c.removeFromLeft(320));
  auto d = row();
  soundLabel_.setBounds(d.removeFromLeft(120));
  sound_.setBounds(d.removeFromLeft(320));
  auto e = row();
  outputLabel_.setBounds(e.removeFromLeft(120));
  output_.setBounds(e.removeFromLeft(320));
  beat_.setBounds(row());
}

// -------------------------------------------------------------- recorder

static void sayFileFailed(const juce::String& title, const juce::String& what) {
  juce::Logger::writeToLog("recorder: " + title + ": " + what);
  juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, what);
}

RecorderPanel::RecorderPanel(MasterpieceProcessor& p) : proc_(p) {
  for (auto* b : {&record_, &play_, &stop_, &save_, &load_, &clear_, &midi_})
    addAndMakeVisible(*b);
  midi_.setTooltip(TRANS("A button on the console for Record and one for Play"));
  midi_.onClick = [this] { showMidiMenu(); };
  addAndMakeVisible(saveForSequencer_);
  addAndMakeVisible(markers_);
  markers_.setToggleState(true, juce::dontSendNotification);
  saveForSequencer_.setTooltip(TRANS("A file for other programs: a track per keyboard, the notes in pairs, the console's "
                                     "own buttons left out. Save MIDI keeps what Masterpiece plays back."));
  // The name a save starts from. Android adds no ending to the name typed, and
  // a file without one is not offered again by its chooser.
  const auto newTake = [this] {
    const auto& name = proc_.organModel().organName;
    auto folder = proc_.dialogFolder("midi");
    if (folder == juce::File()) folder = juce::File::getSpecialLocation(juce::File::userDocumentsDirectory);
    return folder.getChildFile(
        juce::File::createLegalFileName(name.empty() ? juce::String("Masterpiece") : juce::String::fromUTF8(name.c_str())) +
        juce::Time::getCurrentTime().formatted(" %Y-%m-%d %H-%M-%S") + ".mid");
  };
  saveForSequencer_.onClick = [this, newTake] {
    chooser_ = std::make_unique<juce::FileChooser>(TRANS("Save for a sequencer"), newTake(), "*.mid");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [this](const juce::FileChooser& fc) {
                            juce::File f;
                            const bool ok = savePicked(fc, ".mid", [this](const juce::File& to) {
                              return proc_.saveTakeForSequencer(to, markers_.getToggleState());
                            }, &f);
                            proc_.rememberDialogFolder("midi", f);
                            if (!ok) sayFileFailed(TRANS("Save for a sequencer"), TRANS("Could not write that file"));
                          });
  };

  record_.onClick = [this] { askBeforeRecording(); };
  play_.onClick = [this] { proc_.editRecorder([](MidiRecorder& r) { r.startPlayback(); }); };
  stop_.onClick = [this] {
    proc_.editRecorder([](MidiRecorder& r) {
      r.stopRecording();
      r.stopPlayback();
    });
  };
  clear_.onClick = [this] {
    askBeforeLosingTake(TRANS("Clear the recording?"), TRANS("Clear"),
                        [this] { proc_.editRecorder([](MidiRecorder& r) { r.clear(); }); });
  };

  save_.onClick = [this, newTake] {
    chooser_ = std::make_unique<juce::FileChooser>(TRANS("Save the performance"), newTake(), "*.mid");
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode |
                              juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [this](const juce::FileChooser& fc) {
                            juce::File f;
                            const bool ok = savePicked(
                                fc, ".mid", [this](const juce::File& to) { return proc_.saveTake(to); }, &f);
                            proc_.rememberDialogFolder("midi", f);
                            if (!ok) sayFileFailed(TRANS("Save the performance"), TRANS("Could not write that file"));
                          });
  };
  load_.onClick = [this] {
    askBeforeLosingTake(TRANS("Replace the recording?"), TRANS("Replace"), [this] {
      chooser_ = std::make_unique<juce::FileChooser>(
          TRANS("Load a performance"), proc_.dialogFolder("midi"), openFilter("*.mid;*.midi"));
      chooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                juce::FileBrowserComponent::canSelectFiles,
                            [this](const juce::FileChooser& fc) {
                              if (fc.getURLResults().isEmpty()) return;  // cancelled
                              const auto f = pickedFile(fc);
                              proc_.rememberDialogFolder("midi", f);
                              if (!f.existsAsFile() || !proc_.loadTake(f))
                                sayFileFailed(TRANS("Load a performance"), TRANS("The file could not be read."));
                            });
    });
  };

  addAndMakeVisible(status_);
  styleLabel(status_, "");

  addAndMakeVisible(audioHeading_);
  styleLabel(audioHeading_, TRANS("Audio"));
  for (auto* b : {&audioRecord_, &audioStop_, &audioFolder_}) addAndMakeVisible(*b);
  // A phone or tablet has no file manager to open (#1392).
  if (!kMobile) addAndMakeVisible(audioShow_);
  audioShow_.onClick = [this] {
    const juce::File f = MasterpieceProcessor::recordingToShow(proc_.audioRecorder().file(),
                                                               proc_.audioRecordingFolder());
    if (f.existsAsFile()) f.revealToUser();
    else if (f.createDirectory()) f.startAsProcess();
  };
  addAndMakeVisible(audioStatus_);
  styleLabel(audioStatus_, "");
  addAndMakeVisible(audioNote_);
  styleNote(audioNote_,
            TRANS("Captures the organ's output after the master fader and before "
                  "the metronome, so the click stays out of the file. Written on a "
                  "background thread at 24-bit; the audio callback only hands over "
                  "the block it has already finished."));
  audioNote_.setMinimumHorizontalScale(1.0f);

  audioRecord_.onClick = [this] {
    audioFailed_ = proc_.startAudioRecording() == juce::File();
    timerCallback();
  };
  audioStop_.onClick = [this] { proc_.audioRecorder().stop(); };
  audioFolder_.onClick = [this] {
    audioChooser_ = std::make_unique<juce::FileChooser>(TRANS("Keep the recordings in"),
                                                        proc_.audioRecordingFolder());
    audioChooser_->launchAsync(juce::FileBrowserComponent::openMode |
                                   juce::FileBrowserComponent::canSelectDirectories,
                               [this](const juce::FileChooser& fc) {
                                 const auto f = fc.getResult();
                                 if (f.isDirectory()) proc_.rememberDialogFolder("recording", f);
                                 audioFailed_ = false;
                                 timerCallback();
                               });
  };

  startTimerHz(8);
}

RecorderPanel::~RecorderPanel() { stopTimer(); }

// Clear and Load MIDI throw the take away: one that no file holds is asked
// about first, as Record asks.
void RecorderPanel::askBeforeLosingTake(const juce::String& title, const juce::String& yes,
                                        std::function<void()> then) {
  if (!proc_.recorder().hasUnsavedTake()) {
    then();
    return;
  }
  auto* box = new juce::AlertWindow(title, TRANS("This recording has not been saved."),
                                    juce::MessageBoxIconType::QuestionIcon, this);
  box->addButton(yes, 1);
  box->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<RecorderPanel> self(this);
  box->enterModalState(true, juce::ModalCallbackFunction::create([self, then = std::move(then)](int result) {
                         if (self != nullptr && result == 1) then();
                       }),
                       true);
}

void RecorderPanel::askBeforeRecording() {
  auto& rec = proc_.recorder();
  // Nothing to lose: there is no take, or the take is on disk and the file
  // still holds it.
  if (!rec.hasUnsavedTake()) {
    proc_.editRecorder([](MidiRecorder& r) { r.startRecording(); });
    return;
  }
  // The take is not on disk yet. The box is built by hand: the stock box has
  // two buttons, and this question has three answers.
  auto* box = new juce::AlertWindow(
      TRANS("Replace the recording?"),
      TRANS("This recording has not been saved. Replace it, or append to it and "
            "carry on from where it stopped."),
      juce::MessageBoxIconType::QuestionIcon, this);
  box->addButton(TRANS("Replace"), 1);
  box->addButton(TRANS("Append"), 2);
  box->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<RecorderPanel> self(this);
  // The box is deleted when it is dismissed and the answer comes after that.
  // Nothing waits here: the organ keeps playing while the player decides.
  box->enterModalState(
      true, juce::ModalCallbackFunction::create([self](int result) {
        if (self == nullptr) return;
        if (result != 1 && result != 2) return;
        self->proc_.editRecorder([result](MidiRecorder& r) {
          r.startRecording(result == 1 ? MidiRecorder::Take::Replace : MidiRecorder::Take::Append);
        });
      }),
      true);
}

// Learn or clear the console's Record and Play buttons; the mapping is the
// console's, the same on every organ.
void RecorderPanel::showMidiMenu() {
  if (settingsHeld(proc_)) return;
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  juce::PopupMenu menu;
  const std::pair<MidiTargetKind, juce::String> targets[] = {{MidiTargetKind::RecorderRecord, TRANS("Record")},
                                                             {MidiTargetKind::RecorderPlay, TRANS("Play")}};
  int item = 1;
  for (const auto& [kind, name] : targets) {
    juce::PopupMenu sub;
    const bool mapped = MidiEventDialog::addMappings(sub, map, kind, 0);
    sub.addItem(item, TRANS("Learn"));
    sub.addItem(item + 1, TRANS("Clear"), mapped);
    sub.addItem(item + 2, TRANS("MIDI window, and its lamp..."));
    menu.addSubMenu(name, sub);
    item += 3;
  }
  juce::Component::SafePointer<RecorderPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&midi_), [self](int chosen) {
    if (self == nullptr || chosen <= 0) return;
    const bool record = chosen <= 3;
    const auto kind = record ? MidiTargetKind::RecorderRecord : MidiTargetKind::RecorderPlay;
    switch ((chosen - 1) % 3) {
      case 0: self->proc_.beginLearn(kind, 0, false); break;
      case 1: self->proc_.clearObjectMapping(kind, 0); break;
      default: MidiEventDialog::show(self->proc_, kind, 0, record ? TRANS("Record") : TRANS("Play")); break;
    }
  });
}

void RecorderPanel::timerCallback() {
  // A tab of the settings window that is not the one on show.
  if (!isShowing()) return;
  const auto& r = proc_.recorder();
  juce::String s;
  switch (r.state()) {
    case MidiRecorder::State::Recording:
      s = TRANS("Recording - %1 s, %2 events")
              .replace("%1", juce::String(r.positionSeconds(), 1))
              .replace("%2", juce::String(r.eventCount()));
      break;
    case MidiRecorder::State::Playing:
      s = TRANS("Playing - %1 / %2 s")
              .replace("%1", juce::String(r.positionSeconds(), 1))
              .replace("%2", juce::String(r.lengthSeconds(), 1));
      break;
    case MidiRecorder::State::Idle:
      s = r.empty() ? TRANS("Nothing recorded")
                    : TRANS("%1 events, %2 s")
                          .replace("%1", juce::String(r.eventCount()))
                          .replace("%2", juce::String(r.lengthSeconds(), 1));
      break;
  }
  if (const auto kept = proc_.lastButtonSave(); kept != juce::File() && r.state() == MidiRecorder::State::Recording)
    s += "  -  " + TRANS("the last take was saved as %1").replace("%1", kept.getFileName());
  status_.setText(s, juce::dontSendNotification);
  record_.setToggleState(r.isRecording(), juce::dontSendNotification);
  play_.setEnabled(!r.empty());
  save_.setEnabled(!r.empty());
  saveForSequencer_.setEnabled(!r.empty());

  auto& a = proc_.audioRecorder();
  const bool on = a.isRecording();
  if (on) audioFailed_ = false;
  const juce::String folder = proc_.audioRecordingFolder().getFullPathName();
  juce::String audio =
      on ? TRANS("Recording %1 - %2 s")
               .replace("%1", a.file().getFileName())
               .replace("%2", juce::String(a.secondsRecorded(), 1))
      : audioFailed_ ? TRANS("Could not write a file in %1").replace("%1", folder)
                     : TRANS("Recordings go to %1").replace("%1", folder);
  // A disk that holds the writer up past its room leaves gaps in the take
  // (#1128). The player hears them as clicks, so the panel says so, during
  // the take and after it until the next one starts.
  if (a.framesLost() > 0 && !audioFailed_)
    audio += "  -  " + TRANS("%1 s missing: the disk was too slow")
                           .replace("%1", juce::String(a.secondsLost(), 1));
  audioStatus_.setText(audio, juce::dontSendNotification);
  audioStatus_.setTooltip(on ? a.file().getFullPathName() : folder);
  audioRecord_.setEnabled(!on);
  audioStop_.setEnabled(on);
  audioFolder_.setEnabled(!on);
  audioShow_.setEnabled(!on);
}

// Places a row of buttons, each as wide as its own text. A row that is
// wider than the panel wraps to a second line. Returns the height the row
// took.
int RecorderPanel::placeRow(juce::Rectangle<int> row,
                             std::initializer_list<juce::TextButton*> buttons) {
  auto* first = *buttons.begin();
  const auto font = buttonFont(*first, row.getHeight());
  int x = row.getX();
  int y = row.getY();
  int lines = 1;
  for (auto* b : buttons) {
    const int w = buttonWidth(*b, font);
    if (x > row.getX() && x + w > row.getRight()) {
      x = row.getX();
      y += row.getHeight() + kGap;
      ++lines;
    }
    b->setBounds(x, y, w, row.getHeight());
    x += w + kGap;
  }
  return lines * row.getHeight() + (lines - 1) * kGap;
}

int RecorderPanel::preferredWidth() {
  const auto font = buttonFont(record_, kRow);
  int widest = 0;
  for (auto row : {std::initializer_list<juce::TextButton*>{&record_, &play_, &stop_},
                   std::initializer_list<juce::TextButton*>{&save_, &load_, &clear_, &midi_},
                   std::initializer_list<juce::TextButton*>{&saveForSequencer_},
                   std::initializer_list<juce::TextButton*>{&audioRecord_, &audioStop_, &audioFolder_, &audioShow_}})
    widest = juce::jmax(widest, rowWidth(row, font));
  return widest + 2 * kMargin;
}

void RecorderPanel::resized() {
  auto r = getLocalBounds().reduced(kMargin);
  // A row that had to wrap takes a line more, and everything below it moves
  // down: a panel narrower than the buttons needs (a phone in portrait) keeps
  // every button on the screen.
  int h = placeRow(r.removeFromTop(kRow), {&record_, &play_, &stop_});
  r.removeFromTop(h - kRow + kGap);
  h = placeRow(r.removeFromTop(kRow), {&save_, &load_, &clear_, &midi_});
  r.removeFromTop(h - kRow + kGap);
  // The option goes on a line of its own, so it never runs off a narrow panel.
  h = placeRow(r.removeFromTop(kRow), {&saveForSequencer_});
  r.removeFromTop(h - kRow + kGap);
  markers_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(kGap);
  status_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(kGap);

  // Audio capture below the MIDI half, with its own heading: they are two
  // recordings of the same performance and mixing the controls would suggest
  // one set of transport buttons drives both.
  r.removeFromTop(kGap * 2);
  audioHeading_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(2);
  h = kMobile ? placeRow(r.removeFromTop(kRow), {&audioRecord_, &audioStop_, &audioFolder_})
              : placeRow(r.removeFromTop(kRow), {&audioRecord_, &audioStop_, &audioFolder_, &audioShow_});
  r.removeFromTop(h - kRow + kGap);
  audioStatus_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(kGap);
  audioNote_.setBounds(r);
}

// ------------------------------------------------------------------ midi

MidiPanel::MidiPanel(MasterpieceProcessor& p, juce::AudioDeviceManager& devices, Part part)
    : proc_(p), devices_(devices), part_(part) {
  addChildComponent(more_);
  more_.onShow = [this] {
    applyPart();
    resized();
  };
  addAndMakeVisible(inputsLabel_);
  styleLabel(inputsLabel_, TRANS("MIDI inputs"));
  addAndMakeVisible(outputsLabel_);
  styleLabel(outputsLabel_, TRANS("MIDI outputs"));
  addChildComponent(noOutputs_);
  styleLabel(noOutputs_, TRANS("None"));
  noOutputs_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(sharedNote_);
  sharedNote_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(useAsDefault_);
  useAsDefault_.setTooltip(TRANS("The channels of the organ loaded, as the default for every organ with none saved for it"));
  useAsDefault_.onClick = [this] {
    proc_.useChannelsAsDefaultConsole();
    showDefaultConsole();
    showDefaultChannels();
  };
  addAndMakeVisible(clearDefault_);
  clearDefault_.onClick = [this] {
    proc_.clearDefaultConsole();
    showDefaultConsole();
    showDefaultChannels();
  };
  addAndMakeVisible(defaultNote_);
  defaultNote_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  showDefaultConsole();
  addAndMakeVisible(newIgnoreVelocity_);
  newIgnoreVelocity_.setToggleState(proc_.newKeyboardsIgnoreVelocity(), juce::dontSendNotification);
  newIgnoreVelocity_.setTooltip(TRANS("For every organ: a manual mapped from now on plays every key at the same "
                                      "strength. Off for velocity-sensitive keyboards. Manuals already mapped keep "
                                      "their own setting, in their MIDI window."));
  newIgnoreVelocity_.onClick = [this] {
    proc_.setNewKeyboardsIgnoreVelocity(newIgnoreVelocity_.getToggleState());
  };
  addAndMakeVisible(defaultChannelsLabel_);
  styleLabel(defaultChannelsLabel_, TRANS("Default channels"));
  defaultChannelsLabel_.setTooltip(TRANS("The channel each keyboard of an organ comes in on, for organs with "
                                         "no channels saved for them. An organ's own choice keeps it."));
  addAndMakeVisible(ownChannels_);
  ownChannels_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(channelsFrom_);
  channelsFrom_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(useDefault_);
  useDefault_.setTooltip(TRANS("This organ's keyboards go back to the default channels, and follow them from then on"));
  useDefault_.onClick = [this] {
    proc_.followDefaultChannels();
    refresh();
  };
  for (int role = 0; role < kDefaultRoles; ++role) {
    auto& label = defaultRoleLabels_[static_cast<size_t>(role)];
    auto& box = defaultRoleChannels_[static_cast<size_t>(role)];
    label.setText(role == 0 ? TRANS("Pedal") : TRANS("Manual %1").replace("%1", juce::String(role)),
                  juce::dontSendNotification);
    label.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(label);
    box.addItem("-", 1);
    for (int c = 1; c <= 16; ++c) box.addItem(juce::String(c), c + 1);
    addAndMakeVisible(box);
    box.onChange = [this, role, &box] {
      proc_.setDefaultConsoleChannel(role, box.getSelectedId() - 1);
      showDefaultConsole();
      showDefaultChannels();
    };
    auto& device = defaultRoleDevices_[static_cast<size_t>(role)];
    device.setTooltip(TRANS("The MIDI device this keyboard comes from. Any device: every device sending on "
                            "the channel plays it."));
    addAndMakeVisible(device);
    device.onChange = [this, role, &device] {
      proc_.setDefaultConsoleDevice(role, ManualDialog::deviceInBox(device, proc_));
      showDefaultConsole();
    };
  }
  showDefaultChannels();
  addAndMakeVisible(pedalsLabel_);
  styleLabel(pedalsLabel_, TRANS("Expression pedals"));
  pedalsLabel_.setTooltip(TRANS("Each pedal of your console, learned once: on every organ the first pedal works "
                                "the first swell box, the second the next, unless the organ maps that box itself."));
  addAndMakeVisible(playersCrescendo_);
  playersCrescendo_.setToggleState(proc_.playersCrescendoAlways(), juce::dontSendNotification);
  playersCrescendo_.setTooltip(TRANS("The player's 32 steps, set in Combinations, also on an organ with a crescendo of "
                                     "its own. An organ already open takes it at its next load."));
  playersCrescendo_.onClick = [this] { proc_.setPlayersCrescendoAlways(playersCrescendo_.getToggleState()); };
  for (int i = 0; i < kPedalRows; ++i) {
    const int n = pedalNumber(i);
    auto& name = pedalNames_[static_cast<size_t>(i)];
    name.setText(consolePedalName(n), juce::dontSendNotification);
    if (n == kConsoleCrescendo)
      name.setTooltip(TRANS("The organ's own crescendo, or the player's: on an organ without one, or on every "
                            "organ with the box below ticked"));
    name.setJustificationType(juce::Justification::centredRight);
    addAndMakeVisible(name);
    auto& source = pedalSources_[static_cast<size_t>(i)];
    source.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible(source);
    auto& learn = pedalLearn_[static_cast<size_t>(i)];
    addAndMakeVisible(learn);
    learn.onClick = [this, n] {
      if (pedalLearning_ == n) {
        proc_.cancelMidiListen(pedalListen_);
        pedalLearning_ = 0;
      } else {
        pedalLearning_ = n;
        pedalListen_ = proc_.beginMidiListen();
      }
      showPedals();
    };
    // Its two ends, on every organ, each where the pedal stands (#1872).
    for (const bool open : {false, true}) {
      auto& end = (open ? pedalOpen_ : pedalClosed_)[static_cast<size_t>(i)];
      end.setButtonText(open ? TRANS("Open") : TRANS("Closed"));
      end.setTooltip(open ? TRANS("Open position: where the pedal is now") : TRANS("Closed position: where the pedal is now"));
      addAndMakeVisible(end);
      end.onClick = [this, n, open] {
        if (proc_.setConsolePedalEnd(n, open) < 0)
          juce::AlertWindow::showMessageBoxAsync(
              juce::MessageBoxIconType::InfoIcon, TRANS("Move the pedal first"),
              TRANS("Masterpiece has not heard from this pedal yet, or both ends would be "
                    "the same. Move it to the position you want, then choose this again."));
        showPedals();
      };
    }
    auto& clear = pedalClear_[static_cast<size_t>(i)];
    clear.setButtonText(TRANS("Clear"));
    addAndMakeVisible(clear);
    clear.onClick = [this, n] {
      proc_.setConsolePedal(n, std::nullopt);
      showPedals();
    };
  }
  showPedals();
  addAndMakeVisible(keyboardsLabel_);
  styleLabel(keyboardsLabel_, TRANS("Keyboards"));

  addAndMakeVisible(feedback_);
  feedback_.setToggleState(proc_.midiFeedbackEnabled(), juce::dontSendNotification);
  feedback_.onClick = [this] {
    proc_.setMidiFeedbackEnabled(feedback_.getToggleState());
  };
  // Lit 1..127 as ids 1..127; dark "Note Off" as id 1, then 0..127 as 2..129.
  addAndMakeVisible(echoLitLabel_);
  echoLitLabel_.setText(TRANS("Lit"), juce::dontSendNotification);
  echoLitLabel_.setJustificationType(juce::Justification::centredRight);
  addAndMakeVisible(echoDarkLabel_);
  echoDarkLabel_.setText(TRANS("Unlit"), juce::dontSendNotification);
  echoDarkLabel_.setJustificationType(juce::Justification::centredRight);
  for (int v = 1; v <= 127; ++v) echoLit_.addItem(juce::String(v), v);
  echoDark_.addItem(TRANS("Note Off"), 1);
  for (int v = 0; v <= 127; ++v) echoDark_.addItem(juce::String(v), v + 2);
  echoLit_.setTitle(TRANS("Lit"));
  echoDark_.setTitle(TRANS("Unlit"));
  echoLit_.setSelectedId(proc_.midiFeedbackLit(), juce::dontSendNotification);
  echoDark_.setSelectedId(proc_.midiFeedbackDark() + 2, juce::dontSendNotification);
  echoLit_.setTooltip(TRANS("The velocity sent to a button when its stop comes on. On a pad grid it picks "
                            "the colour"));
  echoDark_.setTooltip(TRANS("What a button is sent when its stop goes off: a Note Off, or a velocity for a "
                             "dimmer colour on a pad grid"));
  for (auto* c : {&echoLit_, &echoDark_}) {
    addAndMakeVisible(*c);
    c->onChange = [this] { pushEchoValues(); };
  }
  addAndMakeVisible(holdEcho_);
  holdEcho_.setToggleState(proc_.midiSendsHoldEcho(), juce::dontSendNotification);
  holdEcho_.setTooltip(TRANS("For a console that lights its own lamps: a stop moved from the console leaves out "
                             "the Send event that repeats the same message"));
  holdEcho_.onClick = [this] { proc_.setMidiSendsHoldEcho(holdEcho_.getToggleState()); };
  addAndMakeVisible(cancelResets_);
  cancelResets_.setToggleState(proc_.cancelResetsKeyboards(), juce::dontSendNotification);
  cancelResets_.onClick = [this] {
    proc_.setCancelResetsKeyboards(cancelResets_.getToggleState());
  };
  addAndMakeVisible(leaveHeld_);
  leaveHeld_.setToggleState(proc_.stopsLeaveHeldNotes(), juce::dontSendNotification);
  leaveHeld_.setTooltip(TRANS("Off, a stop or coupler moved while keys are held sounds or stops on those "
                              "notes at once, as on a console with electric action. On, the held notes keep "
                              "what they started with, and only the keys pressed afterwards play the new "
                              "registration."));
  leaveHeld_.onClick = [this] { proc_.setStopsLeaveHeldNotes(leaveHeld_.getToggleState()); };
  addAndMakeVisible(sustain_);
  sustain_.setToggleState(proc_.sustainPedal(), juce::dontSendNotification);
  sustain_.setTooltip(TRANS("For directing a choir: while a sustain pedal is down, the keys let go keep "
                            "sounding until it is lifted. Controller 64 on any channel. A controller 64 "
                            "learned for something else keeps doing that."));
  sustain_.onClick = [this] { proc_.setSustainPedal(sustain_.getToggleState()); };
  addAndMakeVisible(noiseFilter_);
  noiseFilter_.setToggleState(proc_.learnNoiseFilter(), juce::dontSendNotification);
  noiseFilter_.setTooltip(TRANS("For a console whose contacts send stray notes: a shorter note is not learned. "
                                "Controllers and program changes are learned at once. Leave it off for pistons "
                                "that send only a short note."));
  noiseFilter_.onClick = [this] { proc_.setLearnNoiseFilter(noiseFilter_.getToggleState()); };

  // Everything played, kept: a take a file, in Recordings/Archive.
  {
    const auto a = proc_.archiveSettings();
    addAndMakeVisible(archive_);
    archive_.setToggleState(a.on, juce::dontSendNotification);
    archive_.setTooltip(TRANS("Records all the time: a take begins with the first note and ends after the silence "
                              "chosen, each in its own file in Documents/Masterpiece/Recordings/Archive, by date. "
                              "The oldest files go first when the folder passes its size or age."));
    archive_.onClick = [this] { applyArchive(); };
    const auto fill = [](juce::ComboBox& box, std::initializer_list<int> values, int current,
                         const std::function<juce::String(int)>& text) {
      for (const int v : values) box.addItem(text(v), v);
      if (box.indexOfItemId(current) < 0) box.addItem(text(current), current);
      box.setSelectedId(current, juce::dontSendNotification);
    };
    fill(archiveSilence_, {10, 30, 60, 120, 300, 600}, a.silenceSeconds, [](int s) {
      return s < 60 ? TRANS("ends after %1 s of silence").replace("%1", juce::String(s))
                    : TRANS("ends after %1 min of silence").replace("%1", juce::String(s / 60));
    });
    fill(archiveSize_, {100, 250, 500, 1000, 2000, 5000}, a.maxMegabytes, [](int mb) {
      return mb < 1000 ? TRANS("up to %1 MB").replace("%1", juce::String(mb))
                       : TRANS("up to %1 GB").replace("%1", juce::String(mb / 1000));
    });
    fill(archiveAge_, {7, 30, 90, 365}, a.maxDays,
         [](int d) { return TRANS("kept %1 days").replace("%1", juce::String(d)); });
    for (auto* box : {&archiveSilence_, &archiveSize_, &archiveAge_}) {
      addAndMakeVisible(*box);
      box->onChange = [this] { applyArchive(); };
    }
  }

  // A console with fewer keyboards than the organ has manuals: a piston makes
  // a keyboard play another manual (#90). Listed here as the manual's Controls
  // tab lists them, and learned there, the one way (#850): choose the manual,
  // play a key on the keyboard, press the piston.
  addAndMakeVisible(keyboardsHeading_);
  styleLabel(keyboardsHeading_, TRANS("Manual buttons"));
  addAndMakeVisible(noPistons_);
  styleLabel(noPistons_, TRANS("No controls yet."));
  addAndMakeVisible(learnManuals_);
  learnManuals_.setTooltip(TRANS("Choose the manual: its MIDI window opens at the Controls tab"));
  learnManuals_.onClick = [this] {
    juce::PopupMenu menu;
    for (Id kb : proc_.playableKeyboards())
      menu.addItem(static_cast<int>(kb), juce::String(proc_.keyboardName(kb)));
    showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&learnManuals_),
                       [this](int kb) {
                         if (kb > 0) ManualDialog::show(proc_, static_cast<Id>(kb), ManualDialog::Tab::Pistons);
                       });
  };

  addAndMakeVisible(clearMap_);
  clearMap_.setTooltip(part_ == Part::Organ
                           ? TRANS("Clears this organ's own mapping; what the console does on every organ stays")
                           : TRANS("Clears the console's mapping and the mapping of the organ loaded"));
  clearMap_.onClick = [this] {
    if (part_ != Part::Organ) {
      proc_.editMidiMap([](MidiMap& map) { map.clear(); });
      return;
    }
    proc_.clearOrganMidi();
  };
  addChildComponent(fromGrandOrgue_);
  fromGrandOrgue_.setTooltip(
      TRANS("What GrandOrgue keeps for this organ in its settings file (.cmb): MIDI, registrations, voicing, the swells and the temperament"));
  fromGrandOrgue_.onClick = [this] { importFromGrandOrgue(); };

  addAndMakeVisible(mapStatus_);
  styleLabel(mapStatus_, "");

  // Shown only where the system can pair one; the Audio tab's device list
  // carried it before (#680).
  addChildComponent(bluetooth_);
  bluetooth_.setTooltip(TRANS("Pairs a Bluetooth MIDI device"));
  bluetooth_.onClick = [] { openBluetoothMidiPairing(); };

  addAndMakeVisible(consoleHeading_);
  styleLabel(consoleHeading_, TRANS("Console"));
  // Every one momentary: a piston is a button, and a latching mapping would
  // act only every other press.
  learnButtons_ = {
      {&learnPagePrev_, MidiTargetKind::ConsolePrevPage, TRANS("Page -")},
      {&learnPageNext_, MidiTargetKind::ConsoleNextPage, TRANS("Page +")},
      {&learnLayout_, MidiTargetKind::ConsoleNextLayout, TRANS("Console size")},
      {&learnStopList_, MidiTargetKind::ConsoleToggleStopList, TRANS("Panel")},
      {&learnKeyboard_, MidiTargetKind::ConsoleToggleKeyboard, TRANS("Keyboard")},
      {&learnCombinations_, MidiTargetKind::ConsoleToggleCombinations, TRANS("Combinations")},
      {&learnQuit_, MidiTargetKind::QuitProgram, TRANS("Quit")},
      {&learnPowerOff_, MidiTargetKind::PowerOffComputer, TRANS("Power off")},
      {&learnScoreBack_, MidiTargetKind::ScorePageBack, TRANS("Score page -")},
      {&learnScoreForward_, MidiTargetKind::ScorePageForward, TRANS("Score page +")},
  };
  for (size_t i = 0; i < learnButtons_.size(); ++i) {
    addAndMakeVisible(*learnButtons_[i].button);
    learnButtons_[i].button->onClick = [this, i] { learnMenu(learnButtons_[i]); };
  }

  addAndMakeVisible(powerHeading_);
  styleLabel(powerHeading_, TRANS("Power"));
  for (auto* b : {&learnQuit_, &learnPowerOff_})
    b->setTooltip(TRANS("For a console with no screen. Obeyed once Masterpiece has run two minutes, and "
                        "only when the button is held three seconds; a button whose message has no "
                        "release is pressed twice within two seconds. Masterpiece saves before it quits."));
  addChildComponent(powerOffNeeds_);
  powerOffNeeds_.setText(TRANS("To shut the computer down with this button, turn on \"Allow quitting Masterpiece "
                               "and shutting the computer down\" in Remote control."),
                         juce::dontSendNotification);
  powerOffNeeds_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  powerOffNeeds_.setMinimumHorizontalScale(0.7f);

  addAndMakeVisible(lampLabel_);
  styleLabel(lampLabel_, TRANS("Ready lamp"));
  lampKind_.addItem(TRANS("Off"), 1);
  lampKind_.addItem(TRANS("Note"), 2);
  lampKind_.addItem(TRANS("Controller"), 3);
  for (int ch = 1; ch <= 16; ++ch) lampChannel_.addItem(TRANS("Channel %1").replace("%1", juce::String(ch)), ch);
  for (int n = 0; n < 128; ++n) lampNumber_.addItem(juce::String(n), n + 1);
  {
    const auto lamp = proc_.readyLamp();
    lampKind_.setSelectedId(lamp.kind == MidiSourceKind::Note             ? 2
                            : lamp.kind == MidiSourceKind::ControlChange ? 3
                                                                          : 1,
                            juce::dontSendNotification);
    lampChannel_.setSelectedId(lamp.channel, juce::dontSendNotification);
    lampNumber_.setSelectedId(lamp.number + 1, juce::dontSendNotification);
  }
  for (auto* box : {&lampKind_, &lampChannel_, &lampNumber_}) {
    addAndMakeVisible(*box);
    box->onChange = [this] { pushReadyLamp(); };
  }
  lampKind_.setTooltip(TRANS("A message on the MIDI output that lights a lamp once the organ is ready, blinks "
                             "while one loads and while a quit or power-off button is held, and goes out "
                             "with no organ"));
  for (auto* e : {&lampLit_, &lampDark_}) {
    addAndMakeVisible(*e);
    e->onReturnKey = e->onFocusLost = [this] { pushLampMessages(); };
  }
  lampLit_.setText(proc_.readyLampLitMessages(), juce::dontSendNotification);
  lampDark_.setText(proc_.readyLampDarkMessages(), juce::dontSendNotification);
  lampLit_.setTextToShowWhenEmpty(TRANS("Lit: hex messages"), juce::Colours::grey);
  lampDark_.setTextToShowWhenEmpty(TRANS("Dark: hex messages"), juce::Colours::grey);
  lampLit_.setTooltip(TRANS("MIDI messages in hex sent when the ready lamp lights, as well as the one above. "
                            "Several are separated by commas: 90 3C 7F, B0 14 7F"));
  lampDark_.setTooltip(TRANS("MIDI messages in hex sent when the ready lamp goes dark. Several are separated "
                             "by commas: 80 3C 00, B0 14 00"));
  addAndMakeVisible(loadMessageLabel_);
  styleLabel(loadMessageLabel_, TRANS("On organ load"));
  addAndMakeVisible(loadMessage_);
  loadMessage_.setText(proc_.loadMessage(), juce::dontSendNotification);
  loadMessage_.setTextToShowWhenEmpty(TRANS("Hex messages, F0 ... F7, B0 07 7F"), juce::Colours::grey);
  loadMessage_.setTooltip(TRANS("MIDI messages in hex, sent on the MIDI output each time an organ loads, before "
                                "any stop moves or lamp lights: for a controller that needs a mode set first, "
                                "such as a pad grid's programmer layout. Several are separated by commas. Empty "
                                "sends nothing."));
  loadMessage_.onReturnKey = loadMessage_.onFocusLost = [this] { pushLoadMessage(); };
  addAndMakeVisible(unloadMessageLabel_);
  styleLabel(unloadMessageLabel_, TRANS("On organ unload"));
  addAndMakeVisible(unloadMessage_);
  unloadMessage_.setText(proc_.unloadMessage(), juce::dontSendNotification);
  unloadMessage_.setTextToShowWhenEmpty(TRANS("Hex messages, F0 ... F7, B0 07 7F"), juce::Colours::grey);
  unloadMessage_.setTooltip(TRANS("MIDI messages in hex, sent on the MIDI output when an organ unloads: before "
                                  "the next organ loads, and when the program quits. For a relay that turns the "
                                  "speakers off. Several are separated by commas. Empty sends nothing."));
  unloadMessage_.onReturnKey = unloadMessage_.onFocusLost = [this] {
    if (proc_.setUnloadMessage(unloadMessage_.getText())) {
      unloadMessage_.removeColour(juce::TextEditor::outlineColourId);
      unloadMessage_.setText(proc_.unloadMessage(), juce::dontSendNotification);
    } else {
      unloadMessage_.setColour(juce::TextEditor::outlineColourId, juce::Colours::red);
    }
    unloadMessage_.repaint();
  };
  for (auto* b : {&sendLoadMessage_, &sendUnloadMessage_}) {
    addAndMakeVisible(*b);
    b->setButtonText(TRANS("Send now"));
    b->setTooltip(TRANS("Sends the messages on the MIDI output now, to try them"));
  }
  sendLoadMessage_.onClick = [this] { sendNow(loadMessage_, sendLoadMessage_); };
  sendUnloadMessage_.onClick = [this] { sendNow(unloadMessage_, sendUnloadMessage_); };
  addAndMakeVisible(scoreHeading_);
  styleLabel(scoreHeading_, TRANS("Score app"));
  addAndMakeVisible(scoreSendsLabel_);
  styleLabel(scoreSendsLabel_, TRANS("Sends"));
  for (auto* b : {&learnScoreBack_, &learnScoreForward_})
    b->setTooltip(TRANS("Turns the page of a score app: sends the message below on the MIDI output"));
  const ScorePageMessage page = proc_.scorePageMessage();
  addAndMakeVisible(scoreKind_);
  scoreKind_.addItem(TRANS("Note"), 1);
  scoreKind_.addItem(TRANS("Controller"), 2);
  scoreKind_.addItem(TRANS("Program change"), 3);
  scoreKind_.setSelectedId(page.kind + 1, juce::dontSendNotification);
  scoreKind_.setTooltip(TRANS("The message a page turn sends on the MIDI output; teach it to the score app"));
  addAndMakeVisible(scoreChannel_);
  for (int ch = 1; ch <= 16; ++ch) scoreChannel_.addItem(TRANS("ch %1").replace("%1", juce::String(ch)), ch);
  scoreChannel_.setSelectedId(page.channel, juce::dontSendNotification);
  for (auto* e : {&scoreForward_, &scoreBack_}) {
    addAndMakeVisible(*e);
    e->setInputRestrictions(3, "0123456789");
    e->onReturnKey = e->onFocusLost = [this] { pushScorePage(); };
  }
  scoreForward_.setText(juce::String(page.forward), juce::dontSendNotification);
  scoreBack_.setText(juce::String(page.back), juce::dontSendNotification);
  scoreForward_.setTooltip(TRANS("The number sent for the next page"));
  scoreBack_.setTooltip(TRANS("The number sent for the page before"));
  scoreKind_.onChange = scoreChannel_.onChange = [this] { pushScorePage(); };

  for (auto& l : learnButtons_) l.tip = l.button->getTooltip();
  refresh();
  startTimerHz(2);
}

void MidiPanel::applyPart() {
  std::vector<juce::Component*> console{&inputsLabel_, &outputsLabel_, &feedback_, &echoLitLabel_,
                                        &echoLit_, &echoDarkLabel_, &echoDark_, &holdEcho_, &cancelResets_,
                                        &leaveHeld_, &sustain_, &noiseFilter_, &archive_, &archiveSilence_,
                                        &archiveSize_, &archiveAge_};
  // The tab's whole purpose, so Simple mode shows these too. The console's
  // own buttons learned here (page, size, panel, keyboard, combinations) sit
  // with the rest of what ties a console to the program; Simple mode leaves
  // them out, as it did on the MIDI tab.
  const std::vector<juce::Component*> events{
      &powerHeading_, &learnQuit_, &learnPowerOff_, &lampLabel_, &lampKind_, &lampChannel_, &lampNumber_,
      &lampLit_, &lampDark_, &loadMessageLabel_, &loadMessage_, &unloadMessageLabel_, &unloadMessage_,
      &sendLoadMessage_, &sendUnloadMessage_, &consoleHeading_, &learnPagePrev_, &learnPageNext_,
      &learnLayout_, &learnStopList_, &learnKeyboard_, &learnCombinations_, &scoreHeading_,
      &learnScoreBack_, &learnScoreForward_, &scoreSendsLabel_, &scoreKind_, &scoreChannel_,
      &scoreForward_, &scoreBack_};
  for (auto& b : inputs_) console.push_back(b.get());
  for (auto& b : outputs_) console.push_back(b.get());
  if (outputs_.empty()) console.push_back(&noOutputs_);
  else noOutputs_.setVisible(false);
  console.push_back(&defaultChannelsLabel_);
  console.push_back(&ownChannels_);
  console.push_back(&newIgnoreVelocity_);
  console.push_back(&useAsDefault_);
  console.push_back(&clearDefault_);
  console.push_back(&defaultNote_);
  for (auto& c : defaultRoleLabels_) console.push_back(&c);
  for (auto& c : defaultRoleChannels_) console.push_back(&c);
  for (auto& c : defaultRoleDevices_) console.push_back(&c);
  std::vector<juce::Component*> pedals{&pedalsLabel_, &playersCrescendo_};
  for (int i = 0; i < kPedalRows; ++i)
    for (juce::Component* c : std::initializer_list<juce::Component*>{
             &pedalNames_[static_cast<size_t>(i)], &pedalSources_[static_cast<size_t>(i)],
             &pedalLearn_[static_cast<size_t>(i)], &pedalClosed_[static_cast<size_t>(i)],
             &pedalOpen_[static_cast<size_t>(i)], &pedalClear_[static_cast<size_t>(i)]})
      pedals.push_back(c);
  std::vector<juce::Component*> organ{&keyboardsLabel_,   &sharedNote_,   &channelsFrom_, &useDefault_,
                                      &keyboardsHeading_, &learnManuals_, &noPistons_};
  for (auto& v : keyboardLabels_) organ.push_back(v.get());
  for (auto& v : keyboardSummaries_) organ.push_back(v.get());
  for (auto& v : keyboardMore_) organ.push_back(v.get());
  for (auto& v : pistonLines_) organ.push_back(v.get());
  if (part_ == Part::Console) console.push_back(&clearMap_);
  if (part_ == Part::Organ) organ.push_back(&clearMap_);
  // Standard adds the console taken from an organ and what General Cancel
  // does; Advanced the console builder's settings.
  const std::vector<juce::Component*> standard{&cancelResets_, &useAsDefault_, &clearDefault_, &defaultNote_};
  std::vector<juce::Component*> advanced{
      &leaveHeld_, &noiseFilter_, &archive_, &archiveSilence_, &archiveSize_, &archiveAge_, &consoleHeading_,
      &learnPagePrev_, &learnPageNext_, &learnLayout_, &learnStopList_, &learnKeyboard_, &learnCombinations_,
      &keyboardsHeading_, &learnManuals_, &noPistons_, &clearMap_};
  for (auto& v : pistonLines_) advanced.push_back(v.get());
  shownMode_ = proc_.displayMode();
  const auto& mine = part_ == Part::Console  ? console
                     : part_ == Part::Pedals ? pedals
                     : part_ == Part::Organ  ? organ
                                             : events;
  for (const auto* list :
       std::initializer_list<const std::vector<juce::Component*>*>{&console, &pedals, &organ, &events})
    if (list != &mine)
      for (auto* c : *list) c->setVisible(false);
  const auto in = [](const std::vector<juce::Component*>& l, const juce::Component* c) {
    return std::find(l.begin(), l.end(), c) != l.end();
  };
  DisplayLevels levels;
  for (auto* c : mine) levels[in(advanced, c) ? 2 : in(standard, c) ? 1 : 0].push_back(c);
  if (part_ != Part::Console && part_ != Part::Organ) clearMap_.setVisible(false);
  // "None yet" under the manual buttons only when there is none.
  more_.apply(levels, [this](const juce::Component* c) { return c != &noPistons_ || pistonLines_.empty(); });
  useAsDefault_.setEnabled(proc_.loadedOrganFile() != juce::File());
  powerOffNeeds_.setVisible(part_ == Part::Events && !powerOffAllowed());
  fromGrandOrgue_.setVisible(part_ == Part::Organ);
  bluetooth_.setVisible(part_ == Part::Console && juce::BluetoothMidiDevicePairingDialogue::isAvailable());
}

// The same menu as a console control's: what it is mapped to, then Learn,
// Clear and the MIDI window. Pressed while learning, it stops learning.
void MidiPanel::learnMenu(const LearnButton& l) {
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    showLearnState();
    return;
  }
  const MidiTargetKind kind = l.kind;
  constexpr Id id = 0;
  const juce::String name = l.name;
  juce::PopupMenu menu;
  const bool mapped = MidiEventDialog::addMappings(menu, map, kind, id);
  menu.addItem(1, TRANS("Learn"));
  menu.addItem(2, TRANS("Clear"), mapped);
  menu.addItem(3, TRANS("MIDI window..."));
  juce::Component::SafePointer<MidiPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(l.button),
                     [self, kind, id, name](int choice) {
                       if (self == nullptr) return;
                       switch (choice) {
                         case 1: self->proc_.beginLearn(kind, id, false); break;
                         case 2: self->proc_.clearObjectMapping(kind, id); break;
                         case 3: MidiEventDialog::show(self->proc_, kind, id, name); break;
                         default: return;
                       }
                       self->showLearnState();
                     });
}

// Orange while a button learns, green once it is mapped, its tooltip naming
// the message.
void MidiPanel::showLearnState() {
  const auto& map = proc_.midiMap();
  for (const auto& l : learnButtons_) {
    constexpr Id id = 0;
    const bool learning = map.learning() && map.learningKind() == l.kind && map.learningTarget() == id;
    const auto existing = map.bindingsFor(l.kind, id);
    auto* b = l.button;
    if (learning)
      b->setColour(juce::TextButton::buttonColourId, juce::Colours::darkorange);
    else if (!existing.empty())
      b->setColour(juce::TextButton::buttonColourId, juce::Colour(0xff2f6b3f));
    else
      b->removeColour(juce::TextButton::buttonColourId);
    juce::String tip = l.tip;
    for (const MidiBinding* m : existing)
      tip += (tip.isEmpty() ? "" : "\n") + TRANS("Mapped: %1").replace("%1", MidiEventDialog::describeBinding(*m));
    if (b->getTooltip() != tip) b->setTooltip(tip);
  }
}

void MidiPanel::pushReadyLamp() {
  MasterpieceProcessor::ReadyLamp lamp;
  const int k = lampKind_.getSelectedId();
  lamp.kind = k == 2 ? MidiSourceKind::Note : k == 3 ? MidiSourceKind::ControlChange : MidiSourceKind::None;
  lamp.channel = juce::jmax(1, lampChannel_.getSelectedId());
  lamp.number = juce::jmax(0, lampNumber_.getSelectedId() - 1);
  proc_.setReadyLamp(lamp);
}

// Messages that do not read are outlined in red; the ones before are kept.
void MidiPanel::pushEchoValues() {
  const int lit = echoLit_.getSelectedId();
  const int dark = echoDark_.getSelectedId();
  if (lit > 0 && dark > 0) proc_.setMidiFeedbackValues(lit, dark - 2);
}

void MidiPanel::pushLampMessages() {
  const bool ok = proc_.setReadyLampMessages(lampLit_.getText(), lampDark_.getText());
  for (auto* e : {&lampLit_, &lampDark_}) {
    if (ok) e->removeColour(juce::TextEditor::outlineColourId);
    else e->setColour(juce::TextEditor::outlineColourId, juce::Colours::red);
    e->repaint();
  }
  if (ok) {
    lampLit_.setText(proc_.readyLampLitMessages(), juce::dontSendNotification);
    lampDark_.setText(proc_.readyLampDarkMessages(), juce::dontSendNotification);
  }
}

void MidiPanel::pushLoadMessage() {
  if (proc_.setLoadMessage(loadMessage_.getText())) {
    loadMessage_.removeColour(juce::TextEditor::outlineColourId);
    loadMessage_.setText(proc_.loadMessage(), juce::dontSendNotification);
  } else {
    loadMessage_.setColour(juce::TextEditor::outlineColourId, juce::Colours::red);
  }
  loadMessage_.repaint();
}

void MidiPanel::sendNow(juce::TextEditor& field, juce::TextButton& button) {
  if (field.isEmpty()) return;
  if (proc_.sendMidiNow(field.getText())) {
    button.setButtonText(TRANS("Sent"));
  } else {
    // Either the text is not whole messages (the field turns red) or there is
    // no output to send on.
    std::vector<uint8_t> bytes;
    const bool whole = parseMidiText(field.getText().toStdString(), bytes);
    if (!whole) {
      field.setColour(juce::TextEditor::outlineColourId, juce::Colours::red);
      field.repaint();
    }
    button.setButtonText(whole ? TRANS("No MIDI output") : TRANS("Not sent"));
  }
  juce::Component::SafePointer<juce::TextButton> safe(&button);
  juce::Timer::callAfterDelay(1500, [safe] {
    if (safe != nullptr) safe->setButtonText(TRANS("Send now"));
  });
}

MidiPanel::~MidiPanel() {
  stopTimer();
  // A pedal still waited for: the next message from the console plays again.
  if (pedalLearning_ != 0) proc_.cancelMidiListen(pedalListen_);
}

// GrandOrgue keeps a set's MIDI settings in its settings file for that set,
// <hash>-0.cmb in its Data folder, compressed or plain (#865). The events this
// program has a binding for replace the mappings of the objects they name;
// the window then says what was taken and what was left out.
// What came over from a GrandOrgue settings file beside its MIDI, and what
// was left out, one line each; nothing for what the file did not hold.
static void appendGrandOrgueSettingsLines(const GrandOrgueSettingsReport& g, juce::StringArray& lines) {
  const auto n = [](int v) { return juce::String(v); };
  if (g.organPistons + g.generals + g.frames + g.divisionals > 0)
    lines.add(TRANS("Registrations: %1 of the organ's pistons, %2 generals, %3 sequencer steps, %4 divisionals")
                  .replace("%1", n(g.organPistons))
                  .replace("%2", n(g.generals))
                  .replace("%3", n(g.frames))
                  .replace("%4", n(g.divisionals)));
  if (g.generalsLeftOut + g.framesLeftOut + g.divisionalsLeftOut > 0)
    lines.add(TRANS("Beyond Masterpiece's pistons, left out: %1 generals, %2 sequencer steps, %3 divisionals")
                  .replace("%1", n(g.generalsLeftOut))
                  .replace("%2", n(g.framesLeftOut))
                  .replace("%3", n(g.divisionalsLeftOut)));
  if (g.crescendoSteps > 0)
    lines.add(TRANS("Crescendo: %1 steps of bank A").replace("%1", n(g.crescendoSteps)));
  if (g.crescendoStages > 0)
    lines.add(TRANS("Crescendo steps of banks B to D, left out: %1").replace("%1", n(g.crescendoStages)));
  if (g.unknownElements + g.divisionalCouplers > 0)
    lines.add(TRANS("Registration entries with nothing to work here, left out: %1")
                  .replace("%1", n(g.unknownElements + g.divisionalCouplers)));
  if (g.voicedRanks + g.voicedPipes > 0)
    lines.add(TRANS("Voicing: %1 ranks, %2 pipes").replace("%1", n(g.voicedRanks)).replace("%2", n(g.voicedPipes)));
  if (g.voicingClamped > 0)
    lines.add(TRANS("Voicing values beyond Masterpiece's range, taken to its edge: %1").replace("%1", n(g.voicingClamped)));
  if (g.delays + g.releaseTails > 0)
    lines.add(TRANS("Delays and release tails, left out: %1").replace("%1", n(g.delays + g.releaseTails)));
  if (g.routedRanks > 0)
    lines.add(TRANS("Ranks routed to the output named as their audio group: %1").replace("%1", n(g.routedRanks)));
  if (!g.groupsWithoutOutput.empty()) {
    juce::StringArray names;
    for (const auto& s : g.groupsWithoutOutput) names.add(juce::String::fromUTF8(s.c_str()));
    lines.add(TRANS("Audio groups with no output of that name: %1").replace("%1", names.joinIntoString(", ")));
  }
  if (!g.temperament.empty())
    lines.add((g.temperamentTaken ? TRANS("Temperament: %1") : TRANS("Temperament %1, not in Masterpiece, left out"))
                  .replace("%1", juce::String::fromUTF8(g.temperament.c_str())));
  if (g.volume) lines.add(TRANS("Organ volume"));
  if (g.swells > 0) lines.add(TRANS("Swell positions: %1").replace("%1", n(g.swells)));
  if (g.drawn > 0) lines.add(TRANS("Stops drawn as GrandOrgue left them: %1").replace("%1", n(g.drawn)));
  if (g.metronome) lines.add(TRANS("Metronome tempo and bar"));
}

void MidiPanel::importFromGrandOrgue() {
  if (proc_.organModel().grandOrgueObjects.empty()) {
    juce::AlertWindow::showAsync(
        juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::InfoIcon)
            .withTitle(TRANS("From GrandOrgue"))
            .withMessage(TRANS("Load this organ from its GrandOrgue .organ file to bring its MIDI settings over."))
            .withButton(TRANS("OK"), 0)
            .withAssociatedComponent(this),
        nullptr);
    return;
  }
  grandOrgueChooser_ = std::make_unique<juce::FileChooser>(TRANS("GrandOrgue's settings for this organ"),
                                                           proc_.dialogFolder("grandorgue"), "*.cmb");
  juce::Component::SafePointer<MidiPanel> self(this);
  grandOrgueChooser_->launchAsync(
      juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
      [self](const juce::FileChooser& fc) {
        if (self == nullptr) return;
        const juce::File f = pickedFile(fc);
        if (!f.existsAsFile()) return;
        self->proc_.rememberDialogFolder("grandorgue", f);
        juce::MemoryBlock bytes;
        f.loadFileAsData(bytes);
        const auto* b = static_cast<const uint8_t*>(bytes.getData());
        if (bytes.getSize() > 2 && b[0] == 0x1f && b[1] == 0x8b) {
          juce::MemoryInputStream packed(bytes, false);
          juce::GZIPDecompressorInputStream unpacked(&packed, false,
                                                     juce::GZIPDecompressorInputStream::gzipFormat);
          juce::MemoryBlock plain;
          unpacked.readIntoMemoryBlock(plain);
          bytes = std::move(plain);
        }
        const std::string text(static_cast<const char*>(bytes.getData()), bytes.getSize());
        GrandOrgueMidiReport r;
        self->proc_.editMidiMap(
            [&](MidiMap& map) { r = importGrandOrgueMidi(text, self->proc_.organModel(), map); });
        // And the rest of the file: registrations, voicing, the organ (#1012).
        GrandOrgueSettingsReport g;
        const auto settings = readGrandOrgueSettings(text, self->proc_.organModel(), g);
        if (g.ok) self->proc_.applyGrandOrgueSettings(settings, g);
        juce::StringArray lines;
        if (!r.ok) {
          lines.add(TRANS("This file holds no MIDI settings from GrandOrgue."));
        } else {
          self->proc_.saveMidiMap();
          // GrandOrgue's On lamp lights the console's ready lamp here.
          const bool lamp = (!r.readyLampLit.empty() || !r.readyLampDark.empty()) &&
                            self->proc_.setReadyLampMessages(juce::String(r.readyLampLit),
                                                             juce::String(r.readyLampDark));
          if (!r.organName.empty())
            lines.add(TRANS("Saved by GrandOrgue for %1.").replace("%1", juce::String::fromUTF8(r.organName.c_str())));
          lines.add(TRANS("Stops, pistons and swells: %1 events").replace("%1", juce::String(r.bindings)));
          lines.add(TRANS("Manuals: %1 events").replace("%1", juce::String(r.keyboards)));
          lines.add(TRANS("Lamps and messages sent: %1").replace("%1", juce::String(r.sends)));
          if (r.leftOut > 0)
            lines.add(TRANS("Events of other kinds, left out: %1").replace("%1", juce::String(r.leftOut)));
          if (r.otherObjects > 0)
            lines.add(TRANS("Objects of another organ, left out: %1").replace("%1", juce::String(r.otherObjects)));
          if (r.shortcuts > 0)
            lines.add(TRANS("Computer key shortcuts: %1").replace("%1", juce::String(r.shortcuts)));
          if (lamp) lines.add(TRANS("Ready lamp: GrandOrgue's On lamp"));
          if (r.anyDevice > 0)
            lines.add(TRANS("Devices not connected now, taken as any console: %1").replace("%1", juce::String(r.anyDevice)));
        }
        if (g.ok) appendGrandOrgueSettingsLines(g, lines);
        self->refresh();
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                         .withIconType(juce::MessageBoxIconType::InfoIcon)
                                         .withTitle(TRANS("From GrandOrgue"))
                                         .withMessage(lines.joinIntoString("\n"))
                                         .withButton(TRANS("OK"), 0)
                                         .withAssociatedComponent(self.getComponent()),
                                     nullptr);
      });
}

// Manuals that answer the same channel, named. Sharing one is a way of
// playing two divisions from one keyboard; doing it unawares is how a manual
// ends up sounding the wrong division, which is what this line prevents.
void MidiPanel::applyArchive() {
  MasterpieceProcessor::ArchiveSettings a;
  a.on = archive_.getToggleState();
  a.silenceSeconds = archiveSilence_.getSelectedId();
  a.maxMegabytes = archiveSize_.getSelectedId();
  a.maxDays = archiveAge_.getSelectedId();
  proc_.setArchiveSettings(a);
}

void MidiPanel::showDefaultConsole() {
  const auto& def = proc_.defaultConsole();
  if (def.empty()) {
    defaultNote_.setText(TRANS("No default: each organ starts from its own channels"),
                         juce::dontSendNotification);
    return;
  }
  juce::String text = TRANS("Default for organs with no channels saved:");
  const auto& devices = proc_.defaultConsoleDevices();
  for (const auto& [role, channel] : def) {
    juce::String item =
        role == 0 ? TRANS("Pedal %1").replace("%1", juce::String(channel))
                  : TRANS("Manual %1 %2").replace("%1", juce::String(role)).replace("%2", juce::String(channel));
    if (const auto dev = devices.find(role); dev != devices.end()) item << " (" << juce::String(dev->second) << ")";
    text << " " << item << ";";
  }
  defaultNote_.setText(text.dropLastCharacters(1), juce::dontSendNotification);
}

void MidiPanel::showChannelsFrom() {
  const bool open = proc_.loadedOrganFile() != juce::File(), byDefault = !proc_.defaultConsole().empty();
  const bool own = open && !proc_.keyboardsFollowDefault();
  ownChannels_.setText(own && byDefault ? TRANS("The organ loaded has channels of its own: Organ > MIDI > Keyboards")
                                        : juce::String(),
                       juce::dontSendNotification);
  channelsFrom_.setText(own                 ? TRANS("Channels of its own, saved with this organ")
                        : open && byDefault ? TRANS("The default channels: Settings > MIDI > Keyboards")
                                            : juce::String(),
                        juce::dontSendNotification);
  useDefault_.setEnabled(own && byDefault);
}

void MidiPanel::showDefaultChannels() {
  const auto& def = proc_.defaultConsole();
  const auto& devices = proc_.defaultConsoleDevices();
  for (int role = 0; role < kDefaultRoles; ++role) {
    const auto it = def.find(role);
    defaultRoleChannels_[static_cast<size_t>(role)].setSelectedId(it == def.end() ? 1 : it->second + 1,
                                                                  juce::dontSendNotification);
    auto& device = defaultRoleDevices_[static_cast<size_t>(role)];
    const auto dev = devices.find(role);
    ManualDialog::fillDeviceBox(device, proc_, dev == devices.end() ? std::string() : dev->second);
    // A device for a keyboard with no channel plays nothing: the box opens
    // once a channel is chosen.
    device.setEnabled(it != def.end());
  }
}

int MidiPanel::pedalNameWidth() const {
  int w = 90;
  for (const auto& name : pedalNames_)
    w = juce::jmax(w, juce::GlyphArrangement::getStringWidthInt(name.getFont(), name.getText()) + 12);
  return w;
}

void MidiPanel::showPedals() {
  for (int i = 0; i < kPedalRows; ++i) {
    const int n = pedalNumber(i);
    const auto b = proc_.consolePedal(n);
    juce::String text = b ? MidiEventDialog::describeBinding(*b) : TRANS("Not mapped");
    // The values it sends closed and open, once either was set.
    if (b)
      if (const auto [closed, open] = pedalEnds(*b); closed != 0 || open != 127) text << "  (" << closed << " - " << open << ")";
    // What it moves on the organ open, so two boxes on one pedal are seen (#1887).
    juce::StringArray boxes;
    for (const Id shoe : proc_.consolePedalShoes(n))
      boxes.add(MidiEventDialog::targetName(proc_, MidiTargetKind::ContinuousControl, shoe));
    if (!boxes.isEmpty()) text << "  -  " << boxes.joinIntoString(", ");
    if (pedalLearning_ == n) text = TRANS("Move the pedal now");
    pedalSources_[static_cast<size_t>(i)].setTooltip(boxes.joinIntoString("\n"));
    pedalSources_[static_cast<size_t>(i)].setText(text, juce::dontSendNotification);
    pedalLearn_[static_cast<size_t>(i)].setButtonText(pedalLearning_ == n ? TRANS("Cancel") : TRANS("Learn"));
    for (auto* row : {&pedalClosed_, &pedalOpen_, &pedalClear_}) (*row)[static_cast<size_t>(i)].setEnabled(b.has_value());
  }
}

void MidiPanel::followPedalLearn() {
  if (pedalLearning_ == 0) return;
  MidiSource heard;
  int value = 0;
  if (proc_.takeHeardMidi(heard, value, pedalListen_)) {
    // A pedal sends a controller: anything else is heard again.
    if (heard.kind != MidiSourceKind::ControlChange) {
      pedalListen_ = proc_.beginMidiListen();
      return;
    }
    proc_.setConsolePedal(pedalLearning_, heard);
    pedalLearning_ = 0;
    showPedals();
  } else if (!proc_.midiListening(pedalListen_)) {
    pedalLearning_ = 0;
    showPedals();
  }
}

void MidiPanel::showSharedChannels() {
  std::map<int, juce::StringArray> byChannel;
  for (const auto& b : proc_.channelAssignments()) {
    if (b.channel <= 0) continue;
    const auto it = proc_.organModel().keyboards.find(b.keyboardId);
    byChannel[b.channel].add(it != proc_.organModel().keyboards.end() &&
                                     !it->second.name.empty()
                                 ? juce::String(it->second.name)
                                 : TRANS("keyboard %1").replace("%1", juce::String((int) b.keyboardId)));
  }
  juce::String text;
  for (const auto& [channel, names] : byChannel) {
    if (names.size() < 2) continue;
    text << (text.isEmpty() ? "" : "   ")
         << TRANS("Channel %1: %2").replace("%1", juce::String(channel)).replace("%2", names.joinIntoString(", "));
  }
  if (text.isNotEmpty()) text = TRANS("Shared -- %1").replace("%1", text);
  // A manual left on its default channel after another was put there: the
  // channel plays the other one now, and the row still reads "Default" (#637).
  auto nameOf = [this](Id kb) { return juce::String(proc_.keyboardName(kb)); };
  for (Id kb : proc_.playableKeyboards())
    if (const Id other = proc_.defaultChannelTakenBy(kb); other != 0)
      text << (text.isEmpty() ? "" : "   ")
           << TRANS("Channel %1 plays %2; choose Channel %1 for %3 to play both.")
                  .replace("%1", juce::String(proc_.channelForKeyboard(kb)))
                  .replace("%2", nameOf(other))
                  .replace("%3", nameOf(kb));
  sharedNote_.setText(text, juce::dontSendNotification);
}

void MidiPanel::refresh() {
  inputs_.clear();
  for (const auto& in : juce::MidiInput::getAvailableDevices()) {
    // Ticked is what the player wants. A device another program holds cannot
    // be opened (Windows gives a MIDI port to one program at a time): it stays
    // ticked, says so, and is opened when it is free (#305).
    const bool wanted = proc_.midiInputEnabled(in.name);
    const bool open = devices_.isMidiInputDeviceEnabled(in.identifier);
    auto b = std::make_unique<juce::ToggleButton>(
        wanted && !open ? TRANS("%1  -  in use by another program; opened when it is free").replace("%1", in.name)
                        : in.name);
    b->setToggleState(wanted, juce::dontSendNotification);
    const auto id = in.identifier;
    auto* raw = b.get();
    const auto name = in.name;
    b->onClick = [this, id, name, raw] {
      const bool on = raw->getToggleState();
      devices_.setMidiInputDeviceEnabled(id, on);
      proc_.setMidiInputEnabled(name, on);
      const bool failed = on && !devices_.isMidiInputDeviceEnabled(id);
      raw->setButtonText(failed ? TRANS("%1  -  in use by another program; opened when it is free").replace("%1", name)
                                : name);
      if (failed) {
        juce::Logger::writeToLog("midi: " + name + " could not be opened");
        juce::AlertWindow::showMessageBoxAsync(
            juce::MessageBoxIconType::WarningIcon, TRANS("%1 could not be opened").replace("%1", name),
            TRANS("Another program is probably using this MIDI device. Masterpiece keeps it ticked "
                  "and opens it as soon as the other program lets it go."));
      }
    };
    addAndMakeVisible(*b);
    inputs_.push_back(std::move(b));
  }
  // And the inputs Masterpiece opens itself, such as its JACK MIDI port,
  // which the system's list above does not hold (#225).
  for (const auto& name : proc_.ownMidiInputs()) {
    auto b = std::make_unique<juce::ToggleButton>(name);
    b->setToggleState(proc_.midiInputEnabled(name), juce::dontSendNotification);
    auto* raw = b.get();
    b->onClick = [this, name, raw] { proc_.setMidiInputEnabled(name, raw->getToggleState()); };
    addAndMakeVisible(*b);
    inputs_.push_back(std::move(b));
  }
  // The default console's device boxes list the devices there are now.
  showDefaultChannels();

  // Which channel plays which manual. The organ ships a default assignment
  // (Hauptwerk's own: the pedal is channel 1, the manuals follow), and the
  // manual's window is where a player whose console disagrees says so.
  keyboardIds_ = proc_.playableKeyboards();
  keyboardLabels_.clear();
  keyboardSummaries_.clear();
  keyboardMore_.clear();
  for (Id kb : keyboardIds_) {
    auto label = std::make_unique<juce::Label>();
    styleLabel(*label, juce::String(proc_.keyboardName(kb)));
    addAndMakeVisible(*label);
    keyboardLabels_.push_back(std::move(label));

    auto summary = std::make_unique<juce::Label>();
    styleLabel(*summary, {});
    summary->setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(*summary);
    keyboardSummaries_.push_back(std::move(summary));

    auto more = std::make_unique<juce::TextButton>(TRANS("MIDI window..."));
    more->onClick = [this, kb] { ManualDialog::show(proc_, kb); };
    addAndMakeVisible(*more);
    keyboardMore_.push_back(std::move(more));
  }
  pistonLines_.clear();
  showManuals();
  showSharedChannels();
  showChannelsFrom();

  showOutputs();
  applyPart();
  resized();
}

bool MidiPanel::showManuals() {
  if (part_ != Part::Organ) return false;
  bool relayout = false;
  for (size_t i = 0; i < keyboardIds_.size() && i < keyboardSummaries_.size(); ++i) {
    const auto text = ManualDialog::describeManual(proc_, keyboardIds_[i]).joinIntoString("\n");
    auto& label = *keyboardSummaries_[i];
    if (label.getText() == text) continue;
    // A row grows a line per entry.
    if (label.getText().isEmpty() ||
        juce::StringArray::fromLines(label.getText()).size() != juce::StringArray::fromLines(text).size())
      relayout = true;
    label.setText(text, juce::dontSendNotification);
  }
  juce::StringArray pistons;
  for (Id kb : keyboardIds_) pistons.addArray(ManualDialog::describePistons(proc_, kb));
  if (pistons != pistonRows()) {
    pistonLines_.clear();
    for (const auto& line : pistons) {
      auto label = std::make_unique<juce::Label>();
      styleLabel(*label, line);
      addChildComponent(*label);
      pistonLines_.push_back(std::move(label));
    }
    relayout = true;
  }
  return relayout;
}

juce::StringArray MidiPanel::pistonRows() const {
  juce::StringArray out;
  for (const auto& l : pistonLines_) out.add(l->getText());
  return out;
}

void MidiPanel::showOutputs() {
  // Connected ports, then ticked ports that are disconnected:
  // the choice is kept, and shown as it is. Two ports of one name are two
  // rows, each with its own label (#980).
  auto ports = midiPortLabels(juce::MidiOutput::getAvailableDevices());
  for (const auto& name : proc_.midiOutputNames()) ports.addIfNotAlreadyThere(name);
  outputs_.clear();
  for (const auto& port : ports) {
    auto b = std::make_unique<juce::ToggleButton>(port);
    b->setToggleState(proc_.midiOutputNames().contains(port), juce::dontSendNotification);
    auto* raw = b.get();
    b->onClick = [this, port, raw] {
      // The processor holds the ports and keeps the choice: the console's
      // lamps and displays follow it, and at the next start.
      auto next = proc_.midiOutputNames();
      if (raw->getToggleState()) next.addIfNotAlreadyThere(port);
      else next.removeString(port);
      proc_.openMidiOutputs(next);
    };
    addChildComponent(*b);
    outputs_.push_back(std::move(b));
  }
}

int MidiPanel::outputColumnX() const {
  // Beside the inputs when both columns fit, as the inputs and outputs of a
  // MIDI setup are read side by side; under them on a narrow window.
  const int width = getWidth() - 24;
  return width >= 2 * kPortColumn ? 12 + width / 2 : -1;
}

void MidiPanel::timerCallback() {
  // A tab of the settings window that is not the one on show.
  if (!isShowing()) return;
  // The manual windows edit what the rows show: they follow, so the tab never
  // says less than the window holds.
  if (showManuals()) {
    showSharedChannels();
    applyPart();
    resized();
  } else if (part_ == Part::Organ) {
    showSharedChannels();
  }
  if (part_ == Part::Organ || part_ == Part::Console) showChannelsFrom();
  // The permission is set in another tab: the line follows it.
  if (proc_.displayMode() != shownMode_ ||
      (part_ == Part::Events && powerOffNeeds_.isVisible() == powerOffAllowed())) {
    applyPart();
    resized();
  }
  const auto& map = proc_.midiMap();
  juce::String s = TRANS("MIDI mappings: %1").replace("%1", juce::String(static_cast<int>(map.size())));
  if (map.learning()) s += "  -  " + TRANS("LEARNING: move a control now");
  mapStatus_.setText(s, juce::dontSendNotification);
  showLearnState();
  followPedalLearn();
}

bool MidiPanel::powerOffAllowed() const { return proc_.remoteSettings().allowPowerOff; }

void MidiPanel::pushScorePage() {
  ScorePageMessage m;
  m.kind = juce::jmax(0, scoreKind_.getSelectedId() - 1);
  m.channel = juce::jlimit(1, 16, scoreChannel_.getSelectedId());
  m.forward = juce::jlimit(0, 127, scoreForward_.getText().getIntValue());
  m.back = juce::jlimit(0, 127, scoreBack_.getText().getIntValue());
  scoreForward_.setText(juce::String(m.forward), juce::dontSendNotification);
  scoreBack_.setText(juce::String(m.back), juce::dontSendNotification);
  if (!(m == proc_.scorePageMessage())) proc_.setScorePageMessage(m);
}

void MidiPanel::resized() {
  // Every row at its full height from the top: the tab scrolls when the
  // window is shorter than the panel.
  auto r = getLocalBounds().reduced(12).withHeight(1 << 20);
  juce::Rectangle<int> row;
  if (part_ == Part::Console) {
    const int columnX = outputColumnX();
    auto ins = columnX < 0 ? r : r.withRight(columnX - 12);
    const int top = ins.getY();
    inputsLabel_.setBounds(ins.removeFromTop(kRow));
    for (auto& b : inputs_) {
      b->setBounds(ins.removeFromTop(kRow).reduced(12, 0));
      ins.removeFromTop(2);
    }
    if (inputs_.empty()) {
      ins.removeFromTop(kRow); // leaves room for the "none found" case
    }
    if (bluetooth_.isVisible()) bluetooth_.setBounds(ins.removeFromTop(kRow).reduced(12, 0).withWidth(180));
    // The outputs: their own column beside the inputs, or under them.
    auto outs = columnX < 0 ? ins.withTrimmedTop(kGap) : r.withLeft(columnX).withY(top);
    outputsLabel_.setBounds(outs.removeFromTop(kRow));
    for (auto& b : outputs_) {
      b->setBounds(outs.removeFromTop(kRow).reduced(12, 0));
      outs.removeFromTop(2);
    }
    if (outputs_.empty()) noOutputs_.setBounds(outs.removeFromTop(kRow).reduced(12, 0));
    r.setTop(juce::jmax(ins.getY(), outs.getY()));
    // The default channels, each with its device, as many to a row as fit.
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    defaultChannelsLabel_.setBounds(row.removeFromLeft(roomFor(defaultChannelsLabel_, 120)));
    ownChannels_.setBounds(row.withTrimmedLeft(12));
    newIgnoreVelocity_.setBounds(r.removeFromTop(kRow).reduced(12, 0));
    const int lineWidth = r.getWidth() - 24;
    const int perRow = juce::jlimit(1, 3, lineWidth / 420);
    const int deviceWidth = juce::jlimit(120, 260, lineWidth / perRow - 90 - 6 - 70 - 6 - 24);
    for (int role = 0; role < kDefaultRoles; role += perRow) {
      auto line = r.removeFromTop(kRow).reduced(12, 0);
      for (int k = role; k < role + perRow && k < kDefaultRoles; ++k) {
        defaultRoleLabels_[static_cast<size_t>(k)].setBounds(line.removeFromLeft(90));
        line.removeFromLeft(6);
        defaultRoleChannels_[static_cast<size_t>(k)].setBounds(line.removeFromLeft(70).reduced(0, 1));
        line.removeFromLeft(6);
        defaultRoleDevices_[static_cast<size_t>(k)].setBounds(line.removeFromLeft(deviceWidth).reduced(0, 1));
        line.removeFromLeft(24);
      }
      r.removeFromTop(2);
    }
    if (useAsDefault_.isVisible()) {
      auto defRow = r.removeFromTop(kRow).reduced(12, 0);
      useAsDefault_.setBounds(defRow.removeFromLeft(juce::jmax(170, useAsDefault_.getBestWidthForHeight(kRow))).reduced(0, 1));
      defRow.removeFromLeft(6);
      clearDefault_.setBounds(defRow.removeFromLeft(110).reduced(0, 1));
      defRow.removeFromLeft(10);
      defaultNote_.setBounds(defRow);
    }
  } else if (part_ == Part::Pedals) {
    // The pedals, a row each: what it sends, Learn, Clear.
    pedalsLabel_.setBounds(r.removeFromTop(kRow));
    for (size_t i = 0; i < pedalNames_.size(); ++i) {
      auto line = r.removeFromTop(kRow).reduced(12, 0);
      // As wide as the longest name, so a language's longer word is not squeezed.
      pedalNames_[i].setBounds(line.removeFromLeft(pedalNameWidth()));
      line.removeFromLeft(6);
      pedalClear_[i].setBounds(line.removeFromRight(70).reduced(0, 1));
      line.removeFromRight(6);
      for (auto* end : {&pedalOpen_[i], &pedalClosed_[i]}) {
        end->setBounds(line.removeFromRight(roomFor(*end, 70, kRow)).reduced(0, 1));
        line.removeFromRight(6);
      }
      pedalLearn_[i].setBounds(line.removeFromRight(80).reduced(0, 1));
      line.removeFromRight(6);
      pedalSources_[i].setBounds(line);
      r.removeFromTop(2);
    }
    r.removeFromTop(kGap);
    playersCrescendo_.setBounds(r.removeFromTop(kRow).reduced(12, 0));
  } else if (part_ == Part::Organ) {
    keyboardsLabel_.setBounds(r.removeFromTop(kRow));
    // Name, what plays it (a line per row of its window), and the window.
    constexpr int kLine = 20;
    for (size_t i = 0; i < keyboardSummaries_.size(); ++i) {
      const int lines = juce::jmax(1, juce::StringArray::fromLines(keyboardSummaries_[i]->getText()).size());
      auto kbRow = r.removeFromTop(juce::jmax(kRow, lines * kLine + 6)).reduced(12, 0);
      if (i < keyboardMore_.size())
        keyboardMore_[i]->setBounds(kbRow.removeFromRight(140).withHeight(kRow).reduced(0, 1));
      kbRow.removeFromRight(6);
      keyboardLabels_[i]->setBounds(kbRow.removeFromLeft(150).withHeight(kRow));
      keyboardSummaries_[i]->setBounds(kbRow.withTrimmedTop(3));
      r.removeFromTop(2);
    }

    row = r.removeFromTop(kRow).reduced(12, 0);
    useDefault_.setBounds(row.removeFromRight(roomFor(useDefault_, 140, kRow)).reduced(0, 1));
    row.removeFromRight(6);
    channelsFrom_.setBounds(row);
    sharedNote_.setBounds(r.removeFromTop(kRow).reduced(12, 0));
    // The pistons that move a keyboard to another manual (#90).
    if (keyboardsHeading_.isVisible()) {
      r.removeFromTop(4);
      row = r.removeFromTop(kRow);
      keyboardsHeading_.setBounds(row.removeFromLeft(120));
      learnManuals_.setBounds(row.removeFromLeft(roomFor(learnManuals_, 186, kRow) + 4).reduced(2, 0));
      for (auto& l : pistonLines_) l->setBounds(r.removeFromTop(kRow).reduced(12, 0));
      if (pistonLines_.empty()) noPistons_.setBounds(r.removeFromTop(kRow).reduced(12, 0));
    }
  }

  if (part_ == Part::Console) {
    r.removeFromTop(kGap);
    row = r.removeFromTop(kRow);
    feedback_.setBounds(row.removeFromLeft(roomFor(feedback_, 320, kRow)));
    echoLitLabel_.setBounds(row.removeFromLeft(roomFor(echoLitLabel_, 44)));
    echoLit_.setBounds(row.removeFromLeft(70).reduced(2, 1));
    echoDarkLabel_.setBounds(row.removeFromLeft(roomFor(echoDarkLabel_, 54)));
    echoDark_.setBounds(row.removeFromLeft(100).reduced(2, 1));
    holdEcho_.setBounds(r.removeFromTop(kRow));
    sustain_.setBounds(r.removeFromTop(kRow));
  }
  if (part_ == Part::Console && cancelResets_.isVisible()) cancelResets_.setBounds(r.removeFromTop(kRow));
  if (part_ == Part::Console && leaveHeld_.isVisible()) {
    leaveHeld_.setBounds(r.removeFromTop(kRow));
    noiseFilter_.setBounds(r.removeFromTop(kRow));
    layAcross(r.removeFromTop(kRow).reduced(0, 1), 4,
              {{&archive_, roomFor(archive_, 198, kRow)},
               {&archiveSilence_, roomFor(archiveSilence_, 196, kRow - 2)},
               {&archiveSize_, roomFor(archiveSize_, 106, kRow - 2)},
               {&archiveAge_, roomFor(archiveAge_, 116, kRow - 2)}});
  }
  if (part_ == Part::Events) {
    const int names = columnFor({&powerHeading_, &lampLabel_, &loadMessageLabel_, &unloadMessageLabel_, &consoleHeading_,
                                 &scoreHeading_, &scoreSendsLabel_},
                                120, juce::jmax(120, r.getWidth() - 640));
    // The buttons that learn stand in columns, three to a row.
    int column = 146;
    for (const auto& l : learnButtons_) column = roomFor(*l.button, column, kRow);
    column = juce::jmin(column + 4, juce::jmax(150, (r.getWidth() - names - 2 * 6) / 3));
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    powerHeading_.setBounds(row.removeFromLeft(names));
    learnQuit_.setBounds(row.removeFromLeft(column).reduced(2, 0));
    row.removeFromLeft(6);
    learnPowerOff_.setBounds(row.removeFromLeft(column).reduced(2, 0));
    if (powerOffNeeds_.isVisible()) {
      row = r.removeFromTop(kRow);
      row.removeFromLeft(names);
      powerOffNeeds_.setBounds(row);
    }
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    lampLabel_.setBounds(row.removeFromLeft(names));
    lampKind_.setBounds(row.removeFromLeft(150).reduced(2, 0));
    row.removeFromLeft(6);
    lampChannel_.setBounds(row.removeFromLeft(150).reduced(2, 0));
    row.removeFromLeft(6);
    lampNumber_.setBounds(row.removeFromLeft(90).reduced(2, 0));
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    row.removeFromLeft(names);
    lampLit_.setBounds(row.removeFromLeft(228).reduced(2, 2));
    row.removeFromLeft(6);
    lampDark_.setBounds(row.removeFromLeft(228).reduced(2, 2));
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    loadMessageLabel_.setBounds(row.removeFromLeft(names));
    loadMessage_.setBounds(row.removeFromLeft(306).reduced(2, 2));
    row.removeFromLeft(6);
    sendLoadMessage_.setBounds(row.removeFromLeft(150).reduced(2, 0));
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    unloadMessageLabel_.setBounds(row.removeFromLeft(names));
    unloadMessage_.setBounds(row.removeFromLeft(306).reduced(2, 2));
    row.removeFromLeft(6);
    sendUnloadMessage_.setBounds(row.removeFromLeft(150).reduced(2, 0));

    // Console actions: things a physical console's thumb pistons do that the
    // organ file never mentions. Advanced mode only, as they were on the MIDI
    // tab.
    if (consoleHeading_.isVisible()) {
      r.removeFromTop(4);
      row = r.removeFromTop(kRow);
      consoleHeading_.setBounds(row.removeFromLeft(names));
      for (auto* b : {&learnPagePrev_, &learnPageNext_, &learnLayout_}) {
        b->setBounds(row.removeFromLeft(column).reduced(2, 0));
        row.removeFromLeft(6);
      }
      r.removeFromTop(4);
      row = r.removeFromTop(kRow);
      row.removeFromLeft(names);
      for (auto* b : {&learnStopList_, &learnKeyboard_, &learnCombinations_}) {
        b->setBounds(row.removeFromLeft(column).reduced(2, 0));
        row.removeFromLeft(6);
      }
    }

    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    scoreHeading_.setBounds(row.removeFromLeft(names));
    for (auto* b : {&learnScoreBack_, &learnScoreForward_}) {
      b->setBounds(row.removeFromLeft(column).reduced(2, 0));
      row.removeFromLeft(6);
    }
    // The message sent, on a row of its own, as the ready lamp's.
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    scoreSendsLabel_.setBounds(row.removeFromLeft(names));
    scoreKind_.setBounds(row.removeFromLeft(column).reduced(2, 0));
    row.removeFromLeft(6);
    scoreChannel_.setBounds(row.removeFromLeft(column).reduced(2, 0));
    row.removeFromLeft(6);
    scoreForward_.setBounds(row.removeFromLeft(60).reduced(2, 2));
    row.removeFromLeft(6);
    scoreBack_.setBounds(row.removeFromLeft(60).reduced(2, 2));
  }

  r.removeFromTop(kGap);
  row = r.removeFromTop(kRow);
  if (clearMap_.isVisible()) {
    clearMap_.setBounds(row.removeFromLeft(roomFor(clearMap_, 150, kRow)));
    row.removeFromLeft(kGap);
  }
  if (part_ == Part::Organ) {
    fromGrandOrgue_.setBounds(row.removeFromLeft(roomFor(fromGrandOrgue_, 150, kRow)));
    row.removeFromLeft(kGap);
  }
  mapStatus_.setBounds(row);
  more_.place(r, kRow);
  r.removeFromTop(kGap);
  const int needed = r.getY() + 12;
  if (needed != contentHeight_) {
    contentHeight_ = needed;
    if (auto* host = findParentComponentOfClass<ScrollHost>()) host->fit();
  }
}

// --------------------------------------------------------------- voicing

namespace {

juce::String noteName(int midiNote) {
  return juce::MidiMessage::getMidiNoteName(midiNote, true, true, 4);
}

// The Voicing tab's faders: one width and one height, whatever the window.
constexpr int kVoicingFaderW = 72, kVoicingFaderH = 170;

}  // namespace

// A fader per pipe, lowest note on the left, a gap before each C (#1188).
// The panel reads and writes the values; the desk lays the faders out, marks
// the pipe chosen and says which one was touched.
// A pipe's own parametric EQ (#1453): the bands of the pipes the Voicing tab
// has chosen, the first one's shown, every one of them set. Heard at once on
// the pipes sounding.
// The parametric EQ of the pipes chosen (#1453), of the ranks chosen or of a
// division (#1771), in a box beside the button that opened it. Each change is
// heard at once; `changed` lets the window behind show it.
class PipeEqPanel final : public juce::Component {
public:
  enum class Of { Pipes, Ranks, Division };
  // The pipes a target reaches.
  PipeEqPanel(MasterpieceProcessor& p, const VoicingTarget& t) : PipeEqPanel(p, Of::Pipes, pipeIdsOf(p, t), {}) {}
  // `ids` the pipes, the ranks or the one division.
  PipeEqPanel(MasterpieceProcessor& p, Of of, std::vector<Id> ids, std::function<void()> changed)
      : proc_(p), of_(of), ids_(std::move(ids)), changed_(std::move(changed)) {
    addAndMakeVisible(heading_);
    const juce::String name = of_ == Of::Pipes ? TRANS("Pipe EQ") : of_ == Of::Ranks ? TRANS("Rank EQ") : TRANS("Division EQ");
    heading_.setText(ids_.size() <= 1 ? name : name + " (" + juce::String(static_cast<int>(ids_.size())) + ")",
                     juce::dontSendNotification);
    addAndMakeVisible(on_);
    on_.setTooltip(of_ == Of::Pipes   ? TRANS("The pipe's own EQ, on its attack, sustain and release")
                   : of_ == Of::Ranks ? TRANS("The rank's EQ, on every pipe of it. Its two shelves are the Bass and "
                                              "the Brightness of the rank.")
                                      : TRANS("The division's EQ, which each of its ranks hears before its own"));
    on_.onClick = [this] { apply(); };
    addAndMakeVisible(flat_);
    flat_.setTooltip(of_ == Of::Pipes ? TRANS("Two bands at 0 dB, as the pipe's EQ comes")
                                      : TRANS("A bass shelf and a brightness shelf at 0 dB, as the EQ comes"));
    flat_.onClick = [this] {
      auto eq = asComes();
      eq.on = on_.getToggleState();
      strip_.show(eq);
      apply();
    };
    strip_.onEdit = [this] {
      on_.setToggleState(true, juce::dontSendNotification);
      apply();
    };
    addAndMakeVisible(strip_);
    const auto eq = current();
    on_.setToggleState(eq.on, juce::dontSendNotification);
    strip_.show(eq);
    setSize(640, 420);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(kRow);
    heading_.setBounds(top.removeFromLeft(roomFor(heading_, 160)));
    on_.setBounds(top.removeFromLeft(roomFor(on_, 70, kRow)));
    flat_.setBounds(top.removeFromRight(roomFor(flat_, 80, kRow - 2)).reduced(0, 1));
    r.removeFromTop(kGap);
    curveArea_ = r.removeFromTop(110);
    r.removeFromTop(kGap);
    strip_.setBounds(r);
  }

  // The curve on +-24 dB, 20 Hz to 20 kHz on a log scale; grey while off.
  void paint(juce::Graphics& g) override {
    g.fillAll(windowBackground());
    const auto a = curveArea_.toFloat();
    g.setColour(tone(juce::Colour(0xff1f232b)));
    g.fillRoundedRectangle(a, 4.0f);
    const auto yOf = [&](double db) {
      return a.getBottom() - static_cast<float>(juce::jlimit(0.0, 1.0, (db + 24.0) / 48.0)) * a.getHeight();
    };
    g.setColour(tone(juce::Colour(0xff3a4150)));
    g.drawHorizontalLine(juce::roundToInt(yOf(0.0)), a.getX(), a.getRight());
    VoicingEqSettings eq = shown();
    const bool on = eq.on;
    eq.on = true;
    const int columns = juce::jmax(2, juce::roundToInt(a.getWidth()));
    juce::Path curve;
    for (int c = 0; c < columns; ++c) {
      const double hz = 20.0 * std::pow(1000.0, static_cast<double>(c) / (columns - 1));
      const float x = a.getX() + a.getWidth() * static_cast<float>(c) / (columns - 1);
      const float y = yOf(VoicingEq::responseDb(eq, hz));
      if (c == 0) curve.startNewSubPath(x, y);
      else curve.lineTo(x, y);
    }
    g.setColour(tone(on ? juce::Colour(0xffe8eaee) : juce::Colour(0xff8a91a0)));
    g.strokePath(curve, juce::PathStrokeType(1.5f));
  }

private:
  VoicingEqSettings shown() const {
    VoicingEqSettings eq;
    strip_.read(eq);
    eq.on = on_.getToggleState();
    return eq;
  }
  static std::vector<Id> pipeIdsOf(MasterpieceProcessor& p, const VoicingTarget& t) {
    std::vector<Id> out;
    for (const auto& [rank, pipe] : pipesOf(p.organModel(), t)) out.push_back(pipe);
    return out;
  }
  VoicingEqSettings asComes() const {
    return of_ == Of::Pipes ? VoicingSet::pipeEqAsComes() : VoicingSet::toneEqAsComes();
  }
  VoicingEqSettings current() const {
    if (ids_.empty()) return asComes();
    const VoicingSet& v = proc_.voicing().live();
    return of_ == Of::Pipes ? v.pipeEq(ids_.front()) : of_ == Of::Ranks ? v.rankEq(ids_.front()) : v.divisionEq(ids_.front());
  }
  void apply() {
    const auto eq = shown();
    {
      const MasterpieceProcessor::AudioLock audio(proc_);
      VoicingSet& v = proc_.voicing().live();
      for (const Id id : ids_) {
        if (of_ == Of::Pipes) v.setPipeEq(id, eq);
        else if (of_ == Of::Ranks) v.setRankEq(id, eq);
        else v.setDivisionEq(id, eq);
      }
    }
    proc_.applyVoicingEq();
    repaint(curveArea_);
    if (changed_) changed_();
  }

  MasterpieceProcessor& proc_;
  Of of_ = Of::Pipes;
  std::vector<Id> ids_;
  std::function<void()> changed_;
  juce::Label heading_;
  juce::ToggleButton on_{TRANS("On")};
  juce::TextButton flat_{TRANS("Flat")};
  EqBandStrip strip_{fader::evenTicks(-VoicingEqSettings::kMaxDb, VoicingEqSettings::kMaxDb), fader::kChannel};
  juce::Rectangle<int> curveArea_;
};

// The rate of each modelled tremulant (D#1780): one chosen, its rate on a
// slider and as a number, and the definition's own a button away.
class TremulantRatePanel final : public juce::Component {
public:
  explicit TremulantRatePanel(MasterpieceProcessor& p) : proc_(p), ids_(p.modelledTremulants()) {
    addAndMakeVisible(which_);
    which_.setTitle(TRANS("Tremulants"));
    for (size_t i = 0; i < ids_.size(); ++i) {
      const auto it = proc_.organModel().tremulants.find(ids_[i]);
      const juce::String name = it != proc_.organModel().tremulants.end() ? juce::String::fromUTF8(it->second.name.c_str()) : juce::String();
      which_.addItem(name.isNotEmpty() ? name : TRANS("Tremulant") + " " + juce::String(static_cast<int>(i) + 1), static_cast<int>(i) + 1);
      // The one heard now comes first to hand.
      if (it != proc_.organModel().tremulants.end() && !found_ && it->second.controllingSwitchId != 0 &&
          proc_.shownSwitchEngaged(it->second.controllingSwitchId))
        found_ = true, chosen_ = i;
    }
    which_.setSelectedId(static_cast<int>(chosen_) + 1, juce::dontSendNotification);
    which_.onChange = [this] {
      chosen_ = static_cast<size_t>(std::max(0, which_.getSelectedId() - 1));
      show();
    };
    addAndMakeVisible(rate_);
    rate_.setTitle(TRANS("Tremulant rate"));
    rate_.setRange(MasterpieceProcessor::kMinTremulantHz, MasterpieceProcessor::kMaxTremulantHz, 0.1);
    rate_.setNumDecimalPlacesToDisplay(1);
    rate_.setTextValueSuffix(" Hz");
    rate_.setTooltip(TRANS("How fast the tremulant beats while it is drawn: heard at once, on the notes sounding too"));
    rate_.onValueChange = [this] {
      if (chosen_ >= ids_.size()) return;
      proc_.setTremulantRate(ids_[chosen_], rate_.getValue());
      reset_.setEnabled(true);
    };
    addAndMakeVisible(original_);
    original_.setColour(juce::Label::textColourId, juce::Colour(0xff9aa0ac));
    addAndMakeVisible(reset_);
    reset_.setTooltip(TRANS("Back to the rate the organ's definition states"));
    reset_.onClick = [this] {
      if (chosen_ < ids_.size()) proc_.resetTremulantRate(ids_[chosen_]);
      show();
    };
    show();
    setSize(420, 3 * kRow + 2 * kGap + 24);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    which_.setBounds(r.removeFromTop(kRow).reduced(0, 1));
    r.removeFromTop(kGap);
    rate_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(kGap);
    auto row = r.removeFromTop(kRow);
    reset_.setBounds(row.removeFromRight(110).reduced(0, 1));
    original_.setBounds(row);
  }
  void paint(juce::Graphics& g) override { g.fillAll(windowBackground()); }

private:
  void show() {
    const bool any = chosen_ < ids_.size();
    rate_.setEnabled(any);
    reset_.setEnabled(any && proc_.tremulantRateSet(ids_[chosen_]));
    if (!any) return;
    rate_.setValue(proc_.tremulantRate(ids_[chosen_]), juce::dontSendNotification);
    original_.setText(TRANS("Original rate: %1 Hz").replace("%1", juce::String(proc_.originalTremulantRate(ids_[chosen_]), 1)),
                      juce::dontSendNotification);
  }

  MasterpieceProcessor& proc_;
  std::vector<Id> ids_;
  size_t chosen_ = 0;
  bool found_ = false;
  juce::ComboBox which_;
  juce::Slider rate_{juce::Slider::LinearHorizontal, juce::Slider::TextBoxRight};
  juce::Label original_;
  juce::TextButton reset_{TRANS("Reset")};
};

class VoicingPipeDesk final : public juce::Component, public juce::SettableTooltipClient {
public:
  // kNameH matches the value box under the rank's fader beside the desk.
  static constexpr int kFaderW = 24, kOctaveGap = 12, kNameH = 20;

  std::function<void(int note)> onChoose;  // a pipe's fader was pressed
  // A stroke across the pipes: each between the two notes, in the desk's
  // order, takes its place on the straight line between the two values.
  std::function<void(int fromNote, float fromValue, int toNote, float toValue)> onStroke;
  std::function<void()> onSetEnd;  // the drag ended
  std::function<void()> onMarks;   // the marked pipes changed

  // The pipes set one at a time are marked: Fill between draws the others
  // from them (#1821). A right-click marks a pipe or takes its mark away. The
  // marks belong to one rank and one value, which `of` names.
  void setMarksOf(const juce::String& of) {
    if (of == marksOf_) return;
    marksOf_ = of;
    clearMarks();
  }
  void clearMarks() {
    if (marks_.empty()) return;
    marks_.clear();
    marksChanged();
  }
  std::map<int, float> marked() const {
    std::map<int, float> out;
    for (size_t i = 0; i < notes_.size(); ++i)
      if (marks_.count(notes_[i]) != 0) out[notes_[i]] = static_cast<float>(faders_[i]->getValue());
    return out;
  }

  void setTooltip(const juce::String& text) {
    tooltip_ = text;
    juce::SettableTooltipClient::setTooltip(text);
  }

  // The notes of the rank's pipes, sorted. The faders are rebuilt only when
  // the notes change. They show the values; the desk takes the mouse, so a
  // drag can cross from one pipe to the next.
  void setNotes(const std::vector<int>& notes) {
    if (notes == notes_) return;
    notes_ = notes;
    faders_.clear();
    for (const int note : notes_) {
      auto s = std::make_unique<juce::Slider>(juce::Slider::LinearVertical, juce::Slider::NoTextBox);
      s->setTitle(TRANS("Pipe %1").replace("%1", noteName(note)));
      s->setInterceptsMouseClicks(false, false);
      addAndMakeVisible(*s);
      faders_.push_back(std::move(s));
    }
    applyRange();
    setSize(widthNeeded(), getHeight());
    resized();
  }

  void setField(VoicingField f) {
    field_ = f;
    applyRange();
  }

  // Each pipe's value, without calling back.
  void setValues(const std::function<float(int note)>& valueOf) {
    for (size_t i = 0; i < notes_.size(); ++i) {
      const double v = valueOf(notes_[i]);
      if (faders_[i]->getValue() != v) faders_[i]->setValue(v, juce::dontSendNotification);
    }
  }

  void setChosen(int note) {
    if (note == chosen_) return;
    chosen_ = note;
    repaint();
  }

  // The position of a note's fader, to bring it into view.
  juce::Rectangle<int> faderBounds(int note) const {
    for (size_t i = 0; i < notes_.size(); ++i)
      if (notes_[i] == note) return faders_[i]->getBounds();
    return {};
  }

  int widthNeeded() const {
    int x = 0;
    for (size_t i = 0; i < notes_.size(); ++i) x += kFaderW + (i > 0 && notes_[i] % 12 == 0 ? kOctaveGap : 0);
    return x + 2;
  }

  void resized() override {
    int x = 0;
    const int h = getHeight() - kNameH;
    for (size_t i = 0; i < notes_.size(); ++i) {
      if (i > 0 && notes_[i] % 12 == 0) x += kOctaveGap;
      faders_[i]->setBounds(x, 0, kFaderW, h);
      x += kFaderW;
    }
  }

  // A press chooses the pipe under it and sets it where the mouse is; a drag
  // draws across every pipe it passes; a double-click puts the pipe back; the
  // wheel moves it a step.
  void mouseDown(const juce::MouseEvent& e) override {
    const int i = indexAt(e.x);
    if (i < 0) return;
    const int note = notes_[static_cast<size_t>(i)];
    if (e.mods.isPopupMenu()) {
      if (marks_.erase(note) == 0) marks_.insert(note);
      marksChanged();
      return;
    }
    if (!finger_.down(e)) return;
    crossed_ = false;
    if (onChoose) onChoose(notes_[static_cast<size_t>(i)]);
    lastIndex_ = i;
    lastValue_ = valueAt(i, e.y);
    stroke(i, lastValue_, i, lastValue_);
  }
  void mouseDrag(const juce::MouseEvent& e) override {
    if (!finger_.has(e) || lastIndex_ < 0 || notes_.empty()) return;
    const int i = juce::jlimit(0, static_cast<int>(notes_.size()) - 1, indexAt(e.x, true));
    const float v = valueAt(i, e.y);
    crossed_ = crossed_ || i != lastIndex_;
    stroke(lastIndex_, lastValue_, i, v);
    lastIndex_ = i;
    lastValue_ = v;
  }
  void mouseUp(const juce::MouseEvent& e) override {
    if (!finger_.up(e)) return;
    if (lastIndex_ >= 0 && !crossed_) mark(lastIndex_);
    if (lastIndex_ >= 0 && onSetEnd) onSetEnd();
    lastIndex_ = -1;
  }
  void mouseDoubleClick(const juce::MouseEvent& e) override {
    const int i = indexAt(e.x);
    if (i >= 0) stroke(i, 0.0f, i, 0.0f);
  }
  void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override {
    const int i = indexAt(e.x);
    if (i < 0 || wheel.deltaY == 0.0f) {
      juce::Component::mouseWheelMove(e, wheel);  // the view scrolls
      return;
    }
    if (onChoose) onChoose(notes_[static_cast<size_t>(i)]);
    const float step = field_ == VoicingField::Tuning ? 1.0f : 0.5f;
    const float r = voicingRange(field_);
    const float v = juce::jlimit(-r, r, static_cast<float>(faders_[static_cast<size_t>(i)]->getValue()) +
                                            (wheel.deltaY > 0 ? step : -step));
    stroke(i, v, i, v);
    mark(i);
    if (onSetEnd) onSetEnd();
  }

  void paint(juce::Graphics& g) override {
    g.setFont(juce::FontOptions(11.0f));
    for (size_t i = 0; i < notes_.size(); ++i) {
      const auto b = faders_[i]->getBounds();
      // The sharps a shade darker, as on the keyboard.
      if (juce::MidiMessage::isMidiNoteBlack(notes_[i])) {
        g.setColour(tone(juce::Colour(0xff111317)));
        g.fillRect(b);
      }
      if (notes_[i] == chosen_) {
        g.setColour(tone(juce::Colour(0xff2e4a3a)));
        g.fillRect(b);
        g.setColour(tone(juce::Colours::white));
        g.drawRect(b, 1);
      }
      // Every pipe named under its fader (#1259): the C's and the chosen
      // pipe brighter, the sharps dimmer.
      const bool strong = notes_[i] % 12 == 0 || notes_[i] == chosen_;
      g.setColour(tone(notes_[i] == chosen_ ? juce::Colours::white
                  : strong           ? juce::Colours::lightgrey
                  : juce::MidiMessage::isMidiNoteBlack(notes_[i]) ? juce::Colour(0xff7d8594)
                                                                  : juce::Colour(0xffa9b1bf)));
      g.setFont(juce::FontOptions(strong ? 10.5f : 9.0f));
      g.drawText(noteName(notes_[i]), b.getX(), b.getBottom() + 1, kFaderW, kNameH - 2,
                 juce::Justification::centred);
    }
  }
  // A marked pipe has a dot at the foot of its fader.
  void paintOverChildren(juce::Graphics& g) override {
    g.setColour(tone(juce::Colour(0xffffd24a)));
    for (size_t i = 0; i < notes_.size(); ++i)
      if (marks_.count(notes_[i]) != 0) {
        const auto b = faders_[i]->getBounds().toFloat();
        g.fillEllipse(b.getCentreX() - 3.0f, b.getBottom() - 7.0f, 6.0f, 6.0f);
      }
  }

private:
  void mark(int i) {
    if (marks_.insert(notes_[static_cast<size_t>(i)]).second) marksChanged();
  }
  void marksChanged() {
    repaint();
    if (onMarks) onMarks();
  }
  void applyRange() {
    const double r = voicingRange(field_);
    const bool tuning = field_ == VoicingField::Tuning;
    for (auto& s : faders_) {
      if (tuning) setFineCents(*s, r);
      else s->setRange(-r, r, 0.1);
      styleFader(*s, tuning ? std::vector<double>{-r, -25.0, 0.0, 25.0, r} : std::vector<double>{-r, -r / 2, 0.0, r / 2, r},
                 0.0);
    }
  }
  // The pipe whose column holds x: its fader, or the gap before it. Off the
  // ends, none, unless asked to take the nearest.
  int indexAt(int x, bool nearest = false) const {
    if (faders_.empty()) return -1;
    for (size_t i = 0; i < faders_.size(); ++i)
      if (x < faders_[i]->getRight()) return x < faders_[i]->getX() - kOctaveGap && !nearest ? -1 : static_cast<int>(i);
    return nearest ? static_cast<int>(faders_.size()) - 1 : -1;
  }
  // The value at height y on a pipe's fader, in tenths; near the middle is
  // the middle, the commonest stroke being a pipe put back.
  float valueAt(int i, int y) const {
    const auto& s = *faders_[static_cast<size_t>(i)];
    const double top = s.getY() + s.getPositionOfValue(s.getMaximum());
    const double bottom = s.getY() + s.getPositionOfValue(s.getMinimum());
    const double p = bottom > top ? juce::jlimit(0.0, 1.0, (bottom - y) / (bottom - top)) : 0.5;
    float v = static_cast<float>(faders_[static_cast<size_t>(i)]->proportionOfLengthToValue(p));
    if (std::abs(v) < (field_ == VoicingField::Tuning ? 0.5f : voicingRange(field_) * 0.03f)) v = 0.0f;
    return std::round(v * 10.0f) / 10.0f;
  }
  void stroke(int from, float fromValue, int to, float toValue) {
    if (onStroke) onStroke(notes_[static_cast<size_t>(from)], fromValue, notes_[static_cast<size_t>(to)], toValue);
  }

  std::vector<int> notes_;
  std::vector<std::unique_ptr<juce::Slider>> faders_;
  VoicingField field_ = VoicingField::Level;
  int chosen_ = -1;
  OneFinger finger_;
  int lastIndex_ = -1;
  float lastValue_ = 0.0f;
  bool crossed_ = false;  // the drag left the pipe it began on
  std::set<int> marks_;   // notes
  juce::String marksOf_;
  juce::String tooltip_;
};

VoicingPanel::VoicingPanel(MasterpieceProcessor& p) : proc_(p), desk_(std::make_unique<VoicingPipeDesk>()) {
  addAndMakeVisible(heading_);
  styleLabel(heading_, TRANS("Voicing"));

  addAndMakeVisible(chooseBy_);
  chooseBy_.setTitle(TRANS("Choose by"));
  // What a group does, said plainly (#1055).
  chooseBy_.setTooltip(TRANS("Choose one rank, or every rank of a stop, a division, a windchest, a perspective or the whole organ at once") + ". " +
                       TRANS("A change reaches each rank chosen. With One pipe it reaches the pipe at that note in "
                             "each, so the perspectives of a stop are voiced together."));
  chooseBy_.onChange = [this] {
    fillChoices();
    loadCurrentIntoSliders();
  };
  addAndMakeVisible(rank_);
  rank_.onChange = [this] { loadCurrentIntoSliders(); };
  addAndMakeVisible(testNote_);
  testNote_.setTooltip(TRANS("A key plays what is chosen here alone; another key moves it there, and the same key "
                             "again stops it. Changes are heard at once."));
  testNote_.onClick = [this] { proc_.setTestNote(testNote_.getToggleState()); };
  addAndMakeVisible(midi_);
  midi_.setTooltip(TRANS("Buttons on the console for level and tuning, acting on the rank or pipe chosen here"));
  midi_.onClick = [this] { midiMenu(); };
  addChildComponent(tremulants_);
  tremulants_.setTooltip(TRANS("The rate of each tremulant Masterpiece makes itself, saved with the organ"));
  tremulants_.onClick = [this] {
    popUp(std::make_unique<TremulantRatePanel>(proc_), tremulants_.getScreenBounds(), &proc_);
  };

  addAndMakeVisible(scopeLabel_);
  styleLabel(scopeLabel_, TRANS("Applies to"));
  addAndMakeVisible(scope_);
  scope_.addItem(TRANS("Whole rank"), 1);
  scope_.addItem(TRANS("One pipe"), 2);
  scope_.addItem(TRANS("C side"), 3);
  scope_.addItem(TRANS("C# side"), 4);
  scope_.setTooltip(TRANS("C side: C, D, E, F#, G#, A#. C# side: C#, D#, F, G, A, B."));
  scope_.setSelectedId(1, juce::dontSendNotification);
  scope_.onChange = [this] {
    const bool perPipe = scope_.getSelectedId() == 2;
    note_.setEnabled(perPipe);
    noteLabel_.setEnabled(perPipe);
    // Choosing pipes by key belongs to one pipe at a time.
    if (!perPipe) keysChoose_.setToggleState(false, juce::dontSendNotification);
    loadCurrentIntoSliders();
  };
  addAndMakeVisible(keysChoose_);
  keysChoose_.setToggleState(false, juce::dontSendNotification);
  keysChoose_.setTooltip(TRANS("A key played chooses its pipe, with the test note or without it. Off, the pipe "
                               "chosen stays, and the test note plays its neighbours beside it."));
  keysChoose_.onClick = [this] {
    shownKeys_ = proc_.keysPressed();
    if (keysChoose_.getToggleState() && scope_.getSelectedId() != 2) scope_.setSelectedId(2, juce::sendNotificationSync);
  };

  addAndMakeVisible(noteLabel_);
  styleLabel(noteLabel_, TRANS("MIDI note"));
  addAndMakeVisible(note_);
  note_.setRange(0, 127, 1);
  // The note's name beside its number; either can be typed as a number.
  note_.textFromValueFunction = [](double v) {
    const int n = static_cast<int>(v);
    return juce::MidiMessage::getMidiNoteName(n, true, true, 4) + " (" + juce::String(n) + ")";
  };
  note_.valueFromTextFunction = [](const juce::String& text) {
    return (text.containsChar('(') ? text.fromFirstOccurrenceOf("(", false, false) : text).getDoubleValue();
  };
  note_.setValue(60, juce::dontSendNotification);
  note_.updateText();
  note_.setEnabled(false);
  note_.onValueChange = [this] { loadCurrentIntoSliders(); };
  // The key played with the test note reaches the note here however the
  // window was opened (#1068); the timer does nothing while the tab is hidden.
  startTimerHz(10);

  addAndMakeVisible(gainLabel_);
  styleLabel(gainLabel_, TRANS("Level"));
  addAndMakeVisible(gain_);
  // +/-12 dB is the range a voicer works in. Wider would mostly offer new
  // ways to make an organ wrong.
  gain_.setRange(-12.0, 12.0, 0.1);
  gain_.setTooltip(TRANS("The voiced level, saved with the organ: the whole rank, or the pipes chosen in Applies to"));
  gain_.setTextValueSuffix(" dB");
  gain_.setValue(0.0, juce::dontSendNotification);
  styleFader(gain_, {-12.0, -6.0, 0.0, 6.0, 12.0}, 0.0);
  gain_.onValueChange = [this] { pushCurrent(kVoicingLevel); };

  addAndMakeVisible(tuneLabel_);
  styleLabel(tuneLabel_, TRANS("Tuning"));
  // Fine around the middle, where a pipe is tuned, and a semitone at the ends.
  const double tuneLimit = voicingRange(VoicingField::Tuning);
  setFineCents(tune_, tuneLimit);
  tune_.setTextValueSuffix(" cents");
  tune_.setValue(0.0, juce::dontSendNotification);
  styleFader(tune_, {-tuneLimit, -25.0, -10.0, 0.0, 10.0, 25.0, tuneLimit}, 0.0);
  tune_.onValueChange = [this] { pushCurrent(kVoicingTuning); };
  addAndMakeVisible(tune_);
  // A test note is struck again when a drag ends; during it, it would stutter.
  gain_.onDragEnd = tune_.onDragEnd = [this] { proc_.restartTestNote(); };

  // The EQ: shelves of +/-12 dB, the brightness above 3 kHz and the bass
  // below 200 Hz. A rank's and its division's add.
  for (auto* s : {&bright_, &bass_}) {
    addAndMakeVisible(*s);
    s->setRange(-12.0, 12.0, 0.5);
    s->setTextValueSuffix(" dB");
    s->setValue(0.0, juce::dontSendNotification);
    styleFader(*s, {-12.0, -6.0, 0.0, 6.0, 12.0}, 0.0);
  }
  addAndMakeVisible(brightLabel_);
  styleLabel(brightLabel_, TRANS("Brightness"));
  addAndMakeVisible(bassLabel_);
  styleLabel(bassLabel_, TRANS("Bass"));
  bright_.setTooltip(TRANS("The rank's treble, above 3 kHz: heard at once, on the pipes sounding too"));
  bass_.setTooltip(TRANS("The rank's bass, below 200 Hz: heard at once, on the pipes sounding too"));
  bright_.onValueChange = [this] { pushCurrent(kVoicingBrightness); };
  bass_.onValueChange = [this] { pushCurrent(kVoicingBass); };
  // Pan from full left to full right, width from mono to twice as wide.
  for (auto* s : {&pan_, &spread_}) {
    addAndMakeVisible(*s);
    s->setRange(-100.0, 100.0, 1.0);
    s->setValue(0.0, juce::dontSendNotification);
    styleFader(*s, fader::evenTicks(-100.0, 100.0), 0.0);
  }
  for (auto* s : {&width_}) {
    addAndMakeVisible(*s);
    s->setRange(0.0, 200.0, 1.0);
    s->setTextValueSuffix(" %");
    s->setValue(100.0, juce::dontSendNotification);
    styleFader(*s, fader::evenTicks(0.0, 200.0), 100.0);
  }
  addAndMakeVisible(panLabel_);
  styleLabel(panLabel_, TRANS("Pan"));
  addAndMakeVisible(widthLabel_);
  styleLabel(widthLabel_, TRANS("Width"));
  pan_.setTooltip(TRANS("Where the rank stands, from full left to full right: heard at once"));
  width_.setTooltip(TRANS("The rank's stereo width: 0% mono, 100% as recorded, 200% twice as wide"));
  pan_.onValueChange = [this] { pushCurrent(kVoicingPan); };
  addAndMakeVisible(spreadLabel_);
  styleLabel(spreadLabel_, TRANS("C / C#"));
  spread_.setTooltip(TRANS("The two sides of the chest apart: the C side to the left and the C# side to the right. "
                           "Below 0, the other way round. Opens up a mono rank; heard from the next note."));
  spread_.onValueChange = [this] { pushCurrent(kVoicingSpread); };
  width_.onValueChange = [this] { pushCurrent(kVoicingWidth); };
  addAndMakeVisible(release_);
  release_.setSliderStyle(juce::Slider::LinearVertical);
  release_.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 60, 20);
  release_.setMs(0);
  styleFader(release_, {50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, ReleaseTailSlider::kWhole}, fader::kNoUnity);
  addAndMakeVisible(releaseLabel_);
  styleLabel(releaseLabel_, TRANS("Release"));
  release_.setTooltip(TRANS("The longest these ranks sound after the key is let go. The shorter of this and the "
                            "organ's own Release tail counts. Max leaves the organ's."));
  release_.onValueChange = [this] { pushCurrent(kVoicingRelease); };
  // Upright, the value under each fader and the name over it.
  for (juce::Slider* s : std::initializer_list<juce::Slider*>{&gain_, &tune_, &bright_, &bass_, &pan_, &spread_, &width_, &release_,
                                                           &rankFader_})
    s->setTextBoxStyle(juce::Slider::TextBoxBelow, false, kVoicingFaderW - 4, 20);
  for (auto* l : {&gainLabel_, &tuneLabel_, &brightLabel_, &bassLabel_, &panLabel_, &spreadLabel_, &widthLabel_, &releaseLabel_, &rankFaderLabel_})
    l->setJustificationType(juce::Justification::centred);
  // A screen reader names each fader as its label does.
  gain_.setTitle(gainLabel_.getText());
  tune_.setTitle(tuneLabel_.getText());
  bright_.setTitle(brightLabel_.getText());
  bass_.setTitle(bassLabel_.getText());
  pan_.setTitle(panLabel_.getText());
  spread_.setTitle(spreadLabel_.getText());
  width_.setTitle(widthLabel_.getText());
  release_.setTitle(releaseLabel_.getText());

  // Every pipe of the rank, on the page (#1188).
  addAndMakeVisible(pipesLabel_);
  styleLabel(pipesLabel_, TRANS("All pipes"));
  addAndMakeVisible(deskFieldLabel_);
  styleLabel(deskFieldLabel_, TRANS("Shows"));
  addAndMakeVisible(deskField_);
  deskField_.addItem(TRANS("Level"), 1);
  deskField_.addItem(TRANS("Tuning"), 2);
  deskField_.addItem(TRANS("Brightness"), 3);
  deskField_.addItem(TRANS("Bass"), 4);
  deskField_.setSelectedId(1, juce::dontSendNotification);
  addAndMakeVisible(rankEq_);
  rankEq_.setTooltip(TRANS("The parametric EQ of each rank chosen. Its two shelves are the Bass and the Brightness "
                           "beside the level."));
  rankEq_.onClick = [this] {
    const VoicingTarget t = target();
    if (t.ranks.empty()) return;
    juce::Component::SafePointer<VoicingPanel> self(this);
    popUp(std::make_unique<PipeEqPanel>(proc_, PipeEqPanel::Of::Ranks, t.ranks,
                                        [self] {
                                          if (self == nullptr) return;
                                          self->loadCurrentIntoSliders();
                                          self->updateStatus();
                                        }),
          rankEq_.getScreenBounds(), &proc_);
  };
  addAndMakeVisible(pipeEq_);
  pipeEq_.setTooltip(TRANS("A parametric EQ of the chosen pipe's own"));
  pipeEq_.onClick = [this] {
    VoicingTarget t = target();
    if (t.ranks.empty()) return;
    if (t.scope == VoicingScope::Rank) t.scope = VoicingScope::Pipe, t.note = static_cast<int>(note_.getValue());
    popUp(std::make_unique<PipeEqPanel>(proc_, t), pipeEq_.getScreenBounds(), &proc_);
  };
  deskField_.onChange = [this] {
    setDeskRange();
    refreshDesk();
  };
  addAndMakeVisible(rankFaderLabel_);
  styleLabel(rankFaderLabel_, TRANS("Rank"));
  rankFaderLabel_.setJustificationType(juce::Justification::centred);
  addAndMakeVisible(rankFader_);
  rankFader_.setTitle(TRANS("Whole rank"));
  rankFader_.setTooltip(TRANS("The rank's own value of what the desk shows, which each pipe adds to its own"));
  rankFader_.setDoubleClickReturnValue(true, 0.0);
  rankFader_.onValueChange = [this] {
    VoicingTarget t = target();
    if (t.ranks.empty()) return;
    t.scope = VoicingScope::Rank;
    PipeVoicing v;
    setVoicingValue(v, deskField(), static_cast<float>(rankFader_.getValue()));
    {
      const MasterpieceProcessor::AudioLock audio(proc_);
      setVoicing(proc_.voicing().live(), proc_.organModel(), t, v, voicingValuesOf(deskField()));
    }
    // A rank's shelves are its group's filters, heard at once.
    if (deskField() == VoicingField::Brightness || deskField() == VoicingField::Bass) proc_.applyVoicingEq();
    proc_.voicingChanged();
    loadCurrentIntoSliders();
  };
  rankFader_.onDragEnd = [this] { proc_.restartTestNote(); };
  desk_->setTooltip(TRANS("Each pipe's own value of what the desk shows, lowest note on the left. A click chooses "
                          "the pipe for the faders above and sets it; a drag across the pipes draws them; a "
                          "double-click puts one back; the wheel moves one a step."));
  desk_->onChoose = [this](int note) {
    if (scope_.getSelectedId() != 2) scope_.setSelectedId(2, juce::sendNotificationSync);
    if (static_cast<int>(note_.getValue()) != note) note_.setValue(note, juce::dontSendNotification);
    loadCurrentIntoSliders();
  };
  // A stroke reaches the pipe at each note in every rank chosen, each note
  // on the straight line between the two values, in tenths.
  desk_->onStroke = [this](int fromNote, float fromValue, int toNote, float toValue) {
    VoicingTarget t = target();
    if (t.ranks.empty()) return;
    t.scope = VoicingScope::Pipe;
    std::vector<int> notes;
    if (const auto it = proc_.organModel().ranks.find(t.ranks.front()); it != proc_.organModel().ranks.end())
      for (const auto& pipe : it->second.pipes) notes.push_back(pipe.midiNote);
    std::sort(notes.begin(), notes.end());
    notes.erase(std::unique(notes.begin(), notes.end()), notes.end());
    const auto at = [&notes](int note) {
      return static_cast<int>(std::lower_bound(notes.begin(), notes.end(), note) - notes.begin());
    };
    const int from = at(fromNote), to = at(toNote);
    const int span = std::abs(to - from);
    const unsigned which = voicingValuesOf(deskField());
    {
      const MasterpieceProcessor::AudioLock audio(proc_);
      for (int i = std::min(from, to); i <= std::max(from, to) && i < static_cast<int>(notes.size()); ++i) {
        const float u = span == 0 ? 1.0f : static_cast<float>(std::abs(i - from)) / static_cast<float>(span);
        PipeVoicing v;
        setVoicingValue(v, deskField(), std::round((fromValue + (toValue - fromValue) * u) * 10.0f) / 10.0f);
        t.note = notes[static_cast<size_t>(i)];
        setVoicing(proc_.voicing().live(), proc_.organModel(), t, v, which);
      }
    }
    proc_.voicingChanged();
    loadCurrentIntoSliders();
  };
  desk_->onSetEnd = [this] { proc_.restartTestNote(); };
  desk_->onMarks = [this] { fill_.setEnabled(desk_->marked().size() >= 2); };
  addAndMakeVisible(fill_);
  fill_.setTooltip(TRANS("Sets every other pipe from the marked ones: on a smooth curve through them, and "
                         "level beyond the first and the last. A pipe set by itself is marked with a dot; a "
                         "right-click marks it or takes the mark away."));
  fill_.onClick = [this] { fillPipes(); };
  fill_.setEnabled(false);
  deskView_.setViewedComponent(desk_.get(), false);
  deskView_.setScrollBarsShown(false, true);
  deskView_.setScrollBarThickness(CalloutGrip::kScrollBar);
  deskView_.setViewportIgnoreDragFlag(true);  // a finger on a pipe's fader leaves the page still
  addAndMakeVisible(deskView_);
  setDeskRange();

  addAndMakeVisible(abSwap_);
  abSwap_.onClick = [this] {
    proc_.editVoicing([](VoicingAB& v) { v.swap(); });
    proc_.applyVoicingEq();
    loadCurrentIntoSliders();
    updateStatus();
  };
  addAndMakeVisible(copyTo_);
  copyTo_.setTooltip(TRANS("Gives the rank shown, with each of its pipes, to the ranks you choose"));
  copyTo_.onClick = [this] { copyToMenu(); };
  addAndMakeVisible(abCopy_);
  abCopy_.onClick = [this] {
    proc_.editVoicing([](VoicingAB& v) { v.copyToOther(); });
    proc_.voicingChanged();  // the organ's file holds both
    updateStatus();
  };
  addAndMakeVisible(resetOne_);
  resetOne_.onClick = [this] {
    // A rank's whole EQ, beyond the two shelves on the faders.
    if (const auto t = target(); t.scope == VoicingScope::Rank) {
      const MasterpieceProcessor::AudioLock audio(proc_);
      for (const Id id : t.ranks) proc_.voicing().live().setRankEq(id, VoicingSet::toneEqAsComes());
    }
    for (auto* s : {&gain_, &tune_, &bright_, &bass_, &pan_, &spread_}) s->setValue(0.0, juce::dontSendNotification);
    width_.setValue(100.0, juce::dontSendNotification);
    release_.setMs(0);
    pushCurrent(kVoicingLevel | kVoicingTuning | kVoicingBrightness | kVoicingBass | kVoicingPan | kVoicingWidth |
                kVoicingRelease | kVoicingSpread);
  };
  addAndMakeVisible(resetAll_);
  resetAll_.onClick = [this] {
    proc_.editVoicing([](VoicingAB& v) { v.live().clear(); });
    proc_.applyVoicingEq();
    loadCurrentIntoSliders();
    updateStatus();
  };

  addAndMakeVisible(status_);
  styleLabel(status_, "");
  addAndMakeVisible(note2_);
  styleNote(note2_,
            TRANS("A rank adjustment and a pipe adjustment ADD. Pulling one sour "
                  "pipe into tune does not throw away the trim you put on the rank "
                  "it belongs to.\n\n"
                  "A and B are two complete sets. Make a change, swap, and hear it "
                  "against what was there before - from memory the comparison "
                  "always flatters whichever you heard last. Copy to other starts "
                  "the far slot from this one, so B is a variation rather than a "
                  "comparison against an unvoiced organ.\n\n"
                  "Level and tuning are a multiply and a ratio taken once when a "
                  "note starts, so they cost nothing while it sounds and work with "
                  "the DSP switched off. Notes already sounding keep what they "
                  "began with, exactly as a pipe does.\n\n"
                  "Saved per organ: a rank number means nothing in a different "
                  "instrument."));
  refresh();
}

void VoicingPanel::refresh() {
  rankIds_.clear();
  for (const auto& [id, r] : proc_.organModel().ranks) rankIds_.push_back(id);
  std::sort(rankIds_.begin(), rankIds_.end());
  // A windchest is offered on an organ that has two or more.
  const int by = chooseBy_.getSelectedId();
  chooseBy_.clear(juce::dontSendNotification);
  chooseBy_.addItem(TRANS("One rank"), 1);
  chooseBy_.addItem(TRANS("By stop"), 2);
  chooseBy_.addItem(TRANS("By division"), 3);
  if (!windchestRanks(proc_.organModel()).empty()) chooseBy_.addItem(TRANS("By windchest"), 4);
  // The microphone positions, on a set recorded from several.
  const bool perspectives = !perspectivesOf(proc_.organModel()).empty() && !groupedByWindchest(proc_.organModel());
  if (perspectives) chooseBy_.addItem(TRANS("By perspective"), 5);
  chooseBy_.addItem(TRANS("All ranks"), 6);
  chooseBy_.setSelectedId(chooseBy_.indexOfItemId(by) >= 0 ? by : 1, juce::dontSendNotification);
  tremulants_.setVisible(!proc_.modelledTremulants().empty());
  fillChoices();
  loadCurrentIntoSliders();
  updateStatus();
}

// The items of the second box for what the first has chosen: every rank,
// every stop with its division's name, every division, or every windchest,
// each with the ranks it reaches. An item that reaches no rank is left out.
void VoicingPanel::fillChoices() {
  const auto& m = proc_.organModel();
  rank_.clear(juce::dontSendNotification);
  choiceRanks_.clear();
  const auto add = [this](const juce::String& name, std::vector<Id> ranks) {
    ranks = loadedRanks(std::move(ranks), proc_.ranksLeftOut());
    if (ranks.empty()) return;
    choiceRanks_.push_back(std::move(ranks));
    rank_.addItem(name, static_cast<int>(choiceRanks_.size()));
  };
  const auto divisionName = [&m](Id id) {
    const auto it = m.divisions.find(id);
    return it == m.divisions.end() ? juce::String() : juce::String(it->second.name);
  };
  switch (chooseBy_.getSelectedId()) {
    case 2: {
      std::vector<Id> stops;
      for (const auto& [id, s] : m.stops) stops.push_back(id);
      std::sort(stops.begin(), stops.end());
      for (const Id id : stops) {
        const auto& s = m.stops.at(id);
        const auto division = divisionName(s.divisionId);
        add((division.isNotEmpty() ? division + ": " : juce::String()) + juce::String(s.name), ranksOfStop(m, id));
      }
      break;
    }
    case 3: {
      std::vector<Id> divisions;
      for (const auto& [id, d] : m.divisions) divisions.push_back(id);
      std::sort(divisions.begin(), divisions.end());
      for (const Id id : divisions) {
        const auto name = divisionName(id);
        add(name.isNotEmpty() ? name : juce::String(static_cast<int>(id)), ranksOfDivision(m, id));
      }
      break;
    }
    case 4:
      for (auto& [name, ranks] : windchestRanks(m)) add(juce::String(name), ranks);
      break;
    case 5:
      for (auto& [name, ranks] : perspectivesOf(m)) add(juce::String(name), ranks);
      break;
    case 6:
      add(TRANS("Whole organ"), rankIds_);
      break;
    default:
      for (const Id id : rankIds_) add(rankTitle(m, id), {id});
      break;
  }
  if (!choiceRanks_.empty()) rank_.setSelectedId(1, juce::dontSendNotification);
}

void VoicingPanel::copyToMenu() {
  const VoicingTarget t = target();
  if (t.ranks.size() != 1) {
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::InfoIcon, TRANS("Copy to ranks"),
                                           TRANS("Choose one rank to copy from."), {}, this);
    return;
  }
  const Id from = t.ranks.front();
  // Every other rank, by name, and all of them at once.
  std::vector<std::pair<std::string, Id>> ranks;
  for (const auto& [id, r] : proc_.organModel().ranks)
    if (id != from && !r.pipes.empty()) ranks.emplace_back(r.name, id);
  std::sort(ranks.begin(), ranks.end());
  std::vector<Id> all;
  for (const auto& r : ranks) all.push_back(r.second);
  juce::Component::SafePointer<VoicingPanel> self(this);
  const auto copy = [self, from](std::vector<Id> to) {
    if (self == nullptr) return;
    self->proc_.copyRankVoicingTo(from, to);
    self->updateStatus();
  };
  juce::PopupMenu menu;
  menu.addSectionHeader(TRANS("Copy to"));
  menu.addItem(TRANS("Every other rank"), [copy, all] { copy(all); });
  menu.addSeparator();
  for (const auto& entry : ranks) {
    const Id to = entry.second;
    // Ranks of one name told apart as in the rank lists.
    menu.addItem(rankTitle(proc_.organModel(), to), [copy, to] { copy({to}); });
  }
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&copyTo_));
}

VoicingTarget VoicingPanel::target() const {
  VoicingTarget t;
  const int idx = rank_.getSelectedId() - 1;
  if (idx >= 0 && idx < static_cast<int>(choiceRanks_.size())) t.ranks = choiceRanks_[static_cast<size_t>(idx)];
  switch (scope_.getSelectedId()) {
    case 2: t.scope = VoicingScope::Pipe; break;
    case 3: t.scope = VoicingScope::CSide; break;
    case 4: t.scope = VoicingScope::CSharpSide; break;
    default: t.scope = VoicingScope::Rank; break;
  }
  t.note = static_cast<int>(note_.getValue());
  return t;
}

// A rank chosen elsewhere, in the view of every pipe: kept as it is when it
// is one of the ranks chosen here, or else chosen alone.
void VoicingPanel::chooseRank(Id rankId) {
  const int idx = rank_.getSelectedId() - 1;
  if (idx >= 0 && idx < static_cast<int>(choiceRanks_.size())) {
    const auto& ranks = choiceRanks_[static_cast<size_t>(idx)];
    if (std::find(ranks.begin(), ranks.end(), rankId) != ranks.end()) return;
  }
  if (chooseBy_.getSelectedId() != 1) {
    chooseBy_.setSelectedId(1, juce::dontSendNotification);
    fillChoices();
  }
  for (size_t i = 0; i < choiceRanks_.size(); ++i)
    if (choiceRanks_[i].size() == 1 && choiceRanks_[i].front() == rankId)
      rank_.setSelectedId(static_cast<int>(i) + 1, juce::dontSendNotification);
}

void VoicingPanel::loadCurrentIntoSliders() {
  const auto t = target();
  if (t.ranks.empty()) return;
  const PipeVoicing pv = shownVoicing(proc_.voicing().live(), proc_.organModel(), t);
  pushTarget();
  // dontSendNotification: these are being loaded FROM the model, and letting
  // them call back would write them straight back again, turning a read into
  // a write and a swap into a wipe.
  gain_.setValue(pv.gainDb, juce::dontSendNotification);
  tune_.setValue(pv.tuningCents, juce::dontSendNotification);
  // The shelves are a rank's or a pipe's own (#1188); the pan and the width
  // are a rank's.
  const bool rankScope = t.scope == VoicingScope::Rank;
  bright_.setValue(pv.brightnessDb, juce::dontSendNotification);
  bass_.setValue(pv.bassDb, juce::dontSendNotification);
  bright_.setTooltip(rankScope ? TRANS("The rank's treble, above 3 kHz: heard at once, on the pipes sounding too")
                               : TRANS("The pipe's own treble, above 3 kHz, on top of its rank's: heard from its next note"));
  bass_.setTooltip(rankScope ? TRANS("The rank's bass, below 200 Hz: heard at once, on the pipes sounding too")
                             : TRANS("The pipe's own bass, below 200 Hz, on top of its rank's: heard from its next note"));
  pan_.setValue(rankScope ? pv.balance * 100.0 : 0.0, juce::dontSendNotification);
  spread_.setValue(rankScope ? pv.spread * 100.0 : 0.0, juce::dontSendNotification);
  width_.setValue(rankScope ? pv.width * 100.0 : 100.0, juce::dontSendNotification);
  release_.setMs(rankScope ? pv.releaseMs : 0);
  for (auto* c : std::initializer_list<juce::Component*>{&pan_, &spread_, &width_, &release_, &panLabel_, &spreadLabel_,
                                                           &widthLabel_, &releaseLabel_})
    c->setEnabled(rankScope);
  refreshDesk();
  updateStatus();
}

void VoicingPanel::pushCurrent(unsigned which) {
  const auto t = target();
  if (t.ranks.empty()) return;
  const auto& model = proc_.organModel();
  if (t.scope != VoicingScope::Rank && pipesOf(model, t).empty()) {
    status_.setText(t.scope == VoicingScope::Pipe ? TRANS("This rank has no pipe at that note")
                                                  : TRANS("No pipe is chosen"),
                    juce::dontSendNotification);
    return;
  }
  PipeVoicing v;
  v.gainDb = static_cast<float>(gain_.getValue());
  v.tuningCents = static_cast<float>(tune_.getValue());
  v.brightnessDb = static_cast<float>(bright_.getValue());
  v.bassDb = static_cast<float>(bass_.getValue());
  v.balance = static_cast<float>(pan_.getValue() / 100.0);
  v.spread = static_cast<float>(spread_.getValue() / 100.0);
  v.width = static_cast<float>(width_.getValue() / 100.0);
  v.releaseMs = release_.ms();
  {
    const MasterpieceProcessor::AudioLock audio(proc_);
    setVoicing(proc_.voicing().live(), model, t, v, which);
  }
  if (t.scope == VoicingScope::Rank && (which & (kVoicingBrightness | kVoicingBass | kVoicingPan | kVoicingWidth | kVoicingSpread)))
    proc_.applyVoicingEq();
  proc_.voicingChanged();
  if (!juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown()) proc_.restartTestNote();
  refreshDesk();
  updateStatus();
}

void VoicingPanel::pushTarget() {
  const auto t = target();
  if (t == proc_.voicingTarget()) return;
  proc_.setVoicingTarget(t);
  // Another rank chosen: the test note sounds it at the same key.
  proc_.restartTestNote();
}

VoicingField VoicingPanel::deskField() const {
  switch (deskField_.getSelectedId()) {
    case 2: return VoicingField::Tuning;
    case 3: return VoicingField::Brightness;
    case 4: return VoicingField::Bass;
    default: return VoicingField::Level;
  }
}

void VoicingPanel::fillPipes() {
  VoicingTarget t = target();
  const auto marked = desk_->marked();
  if (t.ranks.empty() || marked.size() < 2) return;
  t.scope = VoicingScope::Pipe;
  const unsigned which = voicingValuesOf(deskField());
  {
    const MasterpieceProcessor::AudioLock audio(proc_);
    // Each rank by its own notes: one may reach further than the first.
    const auto ranks = t.ranks;
    for (const Id rankId : ranks) {
      const auto it = proc_.organModel().ranks.find(rankId);
      if (it == proc_.organModel().ranks.end()) continue;
      std::vector<int> notes;
      for (const auto& pipe : it->second.pipes) notes.push_back(pipe.midiNote);
      t.ranks = {rankId};
      for (const auto& [note, value] : fillBetween(marked, notes)) {
        PipeVoicing v;
        setVoicingValue(v, deskField(), value);
        t.note = note;
        setVoicing(proc_.voicing().live(), proc_.organModel(), t, v, which);
      }
    }
  }
  proc_.voicingChanged();
  loadCurrentIntoSliders();
  proc_.restartTestNote();
}

void VoicingPanel::setDeskRange() {
  const double r = voicingRange(deskField());
  const bool tuning = deskField() == VoicingField::Tuning;
  if (tuning) setFineCents(rankFader_, r);
  else rankFader_.setRange(-r, r, 0.1);
  rankFader_.setTextValueSuffix(tuning ? " cents" : " dB");
  styleFader(rankFader_, tuning ? std::vector<double>{-r, -25.0, 0.0, 25.0, r} : std::vector<double>{-r, -r / 2, 0.0, r / 2, r},
             0.0, fader::kDivision);
  desk_->setField(deskField());
}

// The pipes of the first rank chosen, as the faders above show the first; a
// pipe's fader moves the pipe at that note in every rank chosen.
void VoicingPanel::refreshDesk() {
  const auto t = target();
  const auto& model = proc_.organModel();
  const auto& set = proc_.voicing().live();
  const VoicingField field = deskField();
  std::vector<int> notes;
  std::map<int, Id> pipeAt;
  if (!t.ranks.empty())
    if (const auto it = model.ranks.find(t.ranks.front()); it != model.ranks.end())
      for (const auto& pipe : it->second.pipes)
        if (pipeAt.emplace(pipe.midiNote, pipe.pipeId).second) notes.push_back(pipe.midiNote);
  std::sort(notes.begin(), notes.end());
  juce::String of(static_cast<int>(field));
  for (const Id id : t.ranks) of << " " << juce::String(static_cast<juce::int64>(id));
  desk_->setMarksOf(of);
  desk_->setNotes(notes);
  desk_->setValues([&](int note) { return voicingValue(set.pipe(pipeAt.at(note)), field); });
  const float rankValue = t.ranks.empty() ? 0.0f : voicingValue(set.rank(t.ranks.front()), field);
  if (rankFader_.getValue() != rankValue) rankFader_.setValue(rankValue, juce::dontSendNotification);
  rankFader_.setEnabled(!t.ranks.empty());
  const int chosen = t.scope == VoicingScope::Pipe ? t.note : -1;
  desk_->setChosen(chosen);
  // The pipe chosen with a key or the note box is brought into view.
  if (chosen >= 0) {
    const auto b = desk_->faderBounds(chosen);
    const int x = deskView_.getViewPositionX();
    if (!b.isEmpty() && (b.getX() < x || b.getRight() > x + deskView_.getViewWidth()))
      deskView_.setViewPosition(std::max(0, b.getCentreX() - deskView_.getViewWidth() / 2), 0);
  }
}

// The four steps as console buttons; the mapping is the console's, the same
// on every organ, and acts on whatever this tab has chosen.
void VoicingPanel::midiMenu() {
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  struct Target {
    MidiTargetKind kind;
    juce::String name;
  };
  const std::vector<Target> targets{{MidiTargetKind::VoicingLevelDown, TRANS("Voicing: level -")},
                                    {MidiTargetKind::VoicingLevelUp, TRANS("Voicing: level +")},
                                    {MidiTargetKind::VoicingTuneDown, TRANS("Voicing: tuning -")},
                                    {MidiTargetKind::VoicingTuneUp, TRANS("Voicing: tuning +")}};
  juce::PopupMenu menu;
  int item = 1;
  for (const auto& t : targets) {
    juce::PopupMenu sub;
    const bool mapped = MidiEventDialog::addMappings(sub, map, t.kind, 0);
    sub.addItem(item, TRANS("Learn"));
    sub.addItem(item + 1, TRANS("MIDI window..."));
    sub.addItem(item + 2, TRANS("Clear mapping"), mapped);
    menu.addSubMenu(t.name, sub);
    item += 10;
  }
  juce::Component::SafePointer<VoicingPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&midi_), [self, targets](int choice) {
    if (self == nullptr || choice <= 0) return;
    const auto& t = targets[static_cast<size_t>((choice - 1) / 10)];
    switch ((choice - 1) % 10) {
      case 0:
        self->proc_.beginLearnAs(t.kind, 0, MidiTrigger::Momentary);
        break;
      case 1:
        MidiEventDialog::show(self->proc_, t.kind, 0, t.name);
        break;
      case 2:
        self->proc_.clearObjectMapping(t.kind, 0);
        break;
      default:
        break;
    }
  });
}

// A step from the console shows on the sliders; a test note played in one
// pipe's scope moves the note to the key played, unless the keys are left to
// play its neighbours.
void VoicingPanel::timerCallback() {
  // Runs from construction: a window opened straight on this tab shows the
  // panel before the window reaches the screen, and no visibilityChanged
  // follows when it does (#1068).
  if (!isShowing()) return;
  if (const uint32_t steps = proc_.voicingSteps(); steps != shownSteps_) {
    shownSteps_ = steps;
    loadCurrentIntoSliders();
  }
  // Any key played, with the test note or without it (#1188).
  if (const uint32_t keys = proc_.keysPressed(); keys != shownKeys_) {
    shownKeys_ = keys;
    const int key = proc_.lastKeyPressed();
    if (key >= 0 && scope_.getSelectedId() == 2 && keysChoose_.getToggleState() &&
        static_cast<int>(note_.getValue()) != key)
      note_.setValue(key, juce::sendNotificationSync);
  }
}

void VoicingPanel::shownChanged() {
  if (isShowing()) {
    shownSteps_ = proc_.voicingSteps();
    return;
  }
  // Away from the tab, the keys play the organ again.
  if (testNote_.getToggleState()) {
    testNote_.setToggleState(false, juce::dontSendNotification);
    proc_.setTestNote(false);
  }
}

VoicingPanel::~VoicingPanel() {
  stopTimer();
  proc_.setTestNote(false);
}

void VoicingPanel::updateStatus() {
  const auto& v = proc_.voicing().live();
  juce::String s;
  // What a change here reaches, when it is more than one rank or one pipe.
  const auto t = target();
  if (t.scope == VoicingScope::Rank && t.ranks.size() > 1)
    s << TRANS("Changes %1 ranks").replace("%1", juce::String(static_cast<int>(t.ranks.size()))) << "  -  ";
  else if (t.scope == VoicingScope::CSide || t.scope == VoicingScope::CSharpSide)
    s << TRANS("Changes %1 pipes")
             .replace("%1", juce::String(static_cast<int>(pipesOf(proc_.organModel(), t).size())))
      << "  -  ";
  // One pipe: the file it plays, which names the sound of a noise rank's
  // pipes, a shutter or the blower, where the note number says nothing (#1160).
  if (t.scope == VoicingScope::Pipe) {
    const auto& model = proc_.organModel();
    juce::StringArray files;
    for (const auto& [rankId, pipeId] : pipesOf(model, t)) {
      const auto& rank = model.ranks.at(rankId);
      for (const auto& pipe : rank.pipes) {
        if (pipe.pipeId != pipeId) continue;
        for (const auto& layer : pipe.layers)
          for (const auto& a : layer.attacks) {
            const auto ref = model.samples.find(a.sample.sampleId);
            if (ref == model.samples.end() || ref->second.fileName.empty()) continue;
            const auto name = juce::String(juce::CharPointer_UTF8(ref->second.fileName.c_str()))
                                  .replaceCharacter('\\', '/')
                                  .fromLastOccurrenceOf("/", false, false);
            files.addIfNotAlreadyThere(name);
          }
      }
    }
    if (!files.isEmpty()) {
      if (files.size() > 3) {
        const int more = files.size() - 3;
        files.removeRange(3, more);
        files.add(TRANS("%1 more").replace("%1", juce::String(more)));
      }
      s << TRANS("Plays %1").replace("%1", files.joinIntoString(", ")) << "  -  ";
    }
  }
  s << TRANS("Slot %1  -  %2 rank(s), %3 pipe(s) adjusted")
           .replace("%1", proc_.voicing().usingB ? "B" : "A")
           .replace("%2", juce::String(static_cast<int>(v.ranksAdjusted())))
           .replace("%3", juce::String(static_cast<int>(v.pipes().size())));
  // Voicing is heard on the NEXT note, like a real pipe being touched while
  // another is sounding. Saying so stops it looking broken.
  s << "  -  " << TRANS("takes effect on the next note");
  status_.setText(s, juce::dontSendNotification);
}

void VoicingPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  const int labelW = 110;
  heading_.setBounds(r.removeFromTop(kRow));

  auto row = r.removeFromTop(kRow);
  chooseBy_.setBounds(row.removeFromLeft(170).reduced(0, 1));
  row.removeFromLeft(kGap);
  rank_.setBounds(row.removeFromLeft(280).reduced(0, 1));
  midi_.setBounds(row.removeFromRight(70).reduced(2, 1));
  row.removeFromLeft(kGap);
  testNote_.setBounds(row.removeFromLeft(120));
  r.removeFromTop(4);

  row = r.removeFromTop(kRow);
  scopeLabel_.setBounds(row.removeFromLeft(labelW));
  scope_.setBounds(row.removeFromLeft(180).reduced(0, 1));
  row.removeFromLeft(kGap);
  noteLabel_.setBounds(row.removeFromLeft(roomFor(noteLabel_, 80)));
  note_.setBounds(row.removeFromLeft(110).reduced(0, 1));
  row.removeFromLeft(kGap);
  keysChoose_.setBounds(row.removeFromLeft(190));
  tremulants_.setBounds(row.removeFromRight(150).reduced(2, 1));
  r.removeFromTop(kGap);

  // The desk: the faders for what is chosen above, then the division's, then
  // the buttons in a column. Each fader one size, left to right (#1188).
  const int fw = kVoicingFaderW;
  auto desk = r.removeFromTop(kRow + 18 + kVoicingFaderH);
  const auto place = [&](juce::Rectangle<int>& area, juce::Label& label, juce::Slider& s) {
    auto col = area.removeFromLeft(fw);
    label.setBounds(col.removeFromTop(18));
    s.setBounds(col.reduced(4, 0));
  };
  {
    auto group = desk.removeFromLeft(fw * 8);
    group.removeFromTop(kRow);
    for (auto [label, s] : std::initializer_list<std::pair<juce::Label*, juce::Slider*>>{
             {&gainLabel_, &gain_}, {&tuneLabel_, &tune_}, {&brightLabel_, &bright_},
             {&bassLabel_, &bass_}, {&panLabel_, &pan_}, {&spreadLabel_, &spread_}, {&widthLabel_, &width_},
             {&releaseLabel_, &release_}})
      place(group, *label, *s);
  }
  desk.removeFromLeft(kGap * 4);
  {
    auto buttons = desk.removeFromLeft(170);
    buttons.removeFromTop(kRow);
    for (auto* b : {&abSwap_, &abCopy_, &copyTo_, &resetOne_, &resetAll_}) {
      b->setBounds(buttons.removeFromTop(kRow + 4).reduced(2, 2));
    }
  }
  r.removeFromTop(kGap);

  // Every pipe: the rank's fader, then the pipes, scrolled when they outgrow
  // the width.
  row = r.removeFromTop(kRow);
  layAcross(row.reduced(0, 1), kGap,
            {{&pipesLabel_, 212},
             {&deskFieldLabel_, roomFor(deskFieldLabel_, 48)},
             {&deskField_, 120},
             {&rankEq_, roomFor(rankEq_, 110, kRow - 2)},
             {&pipeEq_, roomFor(pipeEq_, 110, kRow - 2)},
             {&fill_, roomFor(fill_, 130, kRow - 2)}});
  status_.setBounds(r.removeFromBottom(kRow));
  auto pipes = r.removeFromTop(std::min(r.getHeight(), 190));
  // The rank's track and the pipes' tracks level with each other: the
  // rank's value box stands where the pipes' names do.
  const int scrollBar = deskView_.getScrollBarThickness();
  {
    auto col = pipes.removeFromLeft(fw);
    rankFaderLabel_.setBounds(col.removeFromTop(18));
    rankFader_.setBounds(col.withTrimmedBottom(scrollBar).reduced(4, 0));
  }
  pipes.removeFromLeft(kGap);
  deskView_.setBounds(pipes.withTrimmedTop(18));
  desk_->setSize(desk_->widthNeeded(), std::max(60, deskView_.getHeight() - scrollBar));
  r.removeFromTop(kGap);
  note2_.setBounds(r);
  note2_.setVisible(!r.isEmpty());
}

// ----------------------------------------------------------------- mixer

juce::String outputTickText(const MixerConfig& mixer, int busId) {
  for (const auto& b : mixer.buses)
    if (b.id.value == busId && !b.name.empty())
      return juce::String(busId) + " " + juce::String::charToString(0x00B7) + " " +
             juce::String::fromUTF8(b.name.c_str());
  return juce::String(busId);
}

namespace {
// An output as the player names it, or by its number.
juce::String outputName(const MixerConfig& mixer, int busId) {
  for (const auto& b : mixer.buses)
    if (b.id.value == busId && !b.name.empty()) return juce::String::fromUTF8(b.name.c_str());
  return TRANS("Output %1").replace("%1", juce::String(busId));
}

// A speaker group as the player names it, or by its number (#1363).
juce::String groupName(const MixerConfig& mixer, int groupId, bool compact = false) {
  for (const auto& g : mixer.groups)
    if (g.groupId == groupId && !g.name.empty()) return juce::String::fromUTF8(g.name.c_str());
  return (compact ? TRANS("Group %1") : TRANS("Speaker group %1")).replace("%1", juce::String(groupId));
}

// The live divisions with pipes: a strip on the mixer and a row in Division
// EQ each. A division of noises alone has none, its noises' levels being
// their ranks', on the Voicing tab (#1023, #1188, #1245).
std::set<int> divisionsWithPipes(const MasterpieceProcessor& p) {
  const auto noises = noiseRanks(p.organModel());
  std::set<int> out;
  for (const auto& [rankId, rank] : p.organModel().ranks)
    if (noises.count(rankId) == 0) out.insert(p.liveDivisionOfRank(p.liveRankIndexOf(rankId)));
  return out;
}

// Each division's EQ, pan and width (#1188): the two shelves of its EQ, a
// high shelf above 3 kHz and a low shelf below 200 Hz, and the whole EQ by
// its button (#1771), which every rank of the division hears before its own;
// where the division stands and how wide. On the mixer, beside the
// division's strip, rather than among one rank's voicing. Heard at once,
// kept with the organ's voicing.
class DivisionEqPanel final : public juce::Component {
public:
  explicit DivisionEqPanel(MasterpieceProcessor& p) : proc_(p) {
    addAndMakeVisible(heading_);
    styleLabel(heading_, TRANS("Division EQ"));
    for (auto* l : {&brightHead_, &bassHead_, &panHead_, &widthHead_}) {
      addAndMakeVisible(*l);
      l->setJustificationType(juce::Justification::centred);
    }
    styleLabel(brightHead_, TRANS("Brightness"));
    styleLabel(bassHead_, TRANS("Bass"));
    styleLabel(panHead_, TRANS("Pan"));
    styleLabel(widthHead_, TRANS("Width"));
    std::vector<Id> ids;
    const auto withPipes = divisionsWithPipes(proc_);
    for (const auto& [id, d] : proc_.organModel().divisions)
      if (withPipes.count(proc_.liveDivisionIndexOf(id)) != 0) ids.push_back(id);
    std::sort(ids.begin(), ids.end());
    for (Id id : ids) addRow(id);
    setSize(kName + 4 * (kSlider + kGap) + eqButton() + 24,
            12 + 2 * kRow + kGap + static_cast<int>(rows_.size()) * (kRow + 4) + 12);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12, 6);
    heading_.setBounds(r.removeFromTop(kRow));
    auto head = r.removeFromTop(kRow);
    head.removeFromLeft(kName);
    for (auto* l : {&brightHead_, &bassHead_, &panHead_, &widthHead_}) {
      l->setBounds(head.removeFromLeft(kSlider));
      head.removeFromLeft(kGap);
    }
    r.removeFromTop(kGap);
    for (auto& row : rows_) {
      auto line = r.removeFromTop(kRow);
      r.removeFromTop(4);
      row->name.setBounds(line.removeFromLeft(kName));
      for (auto* s : {&row->bright, &row->bass, &row->pan, &row->width}) {
        s->setBounds(line.removeFromLeft(kSlider));
        line.removeFromLeft(kGap);
      }
      row->eq.setBounds(line.removeFromLeft(eqButton()).reduced(0, 1));
    }
  }

private:
  static constexpr int kName = 130, kSlider = 150;
  int eqButton() const { return rows_.empty() ? 60 : roomFor(rows_.front()->eq, 60, kRow - 2); }
  struct Row {
    Id id = 0;
    juce::Label name;
    juce::Slider bright, bass, pan, width;
    juce::TextButton eq{TRANS("EQ...")};
  };

  void addRow(Id id) {
    auto row = std::make_unique<Row>();
    row->id = id;
    const auto& d = proc_.organModel().divisions.at(id);
    styleLabel(row->name, d.name.empty() ? juce::String(static_cast<int>(id)) : juce::String(d.name));
    const PipeVoicing pv = proc_.voicing().live().division(id);
    const auto style = [](juce::Slider& s, double lo, double hi, double step, double home, const juce::String& suffix) {
      s.setSliderStyle(juce::Slider::LinearHorizontal);
      s.setTextBoxStyle(juce::Slider::TextBoxRight, false, 52, kRow - 6);
      s.setRange(lo, hi, step);
      s.setTextValueSuffix(suffix);
      s.setDoubleClickReturnValue(true, home);
      styleFader(s, fader::evenTicks(lo, hi), home);
    };
    style(row->bright, -12.0, 12.0, 0.5, 0.0, " dB");
    style(row->bass, -12.0, 12.0, 0.5, 0.0, " dB");
    style(row->pan, -100.0, 100.0, 1.0, 0.0, {});
    style(row->width, 0.0, 200.0, 1.0, 100.0, " %");
    row->bright.setValue(pv.brightnessDb, juce::dontSendNotification);
    row->bass.setValue(pv.bassDb, juce::dontSendNotification);
    row->pan.setValue(pv.balance * 100.0, juce::dontSendNotification);
    row->width.setValue(pv.width * 100.0, juce::dontSendNotification);
    row->bright.setTooltip(TRANS("The division's treble, above 3 kHz, added to each rank's: heard at once"));
    row->bass.setTooltip(TRANS("The division's bass, below 200 Hz, added to each rank's: heard at once"));
    row->pan.setTooltip(TRANS("Where the division stands, from full left to full right: heard at once"));
    row->width.setTooltip(TRANS("The division's stereo width: 0% mono, 100% as recorded, 200% twice as wide"));
    Row* r = row.get();
    const auto apply = [this, r] {
      PipeVoicing v = proc_.voicing().live().division(r->id);
      v.brightnessDb = static_cast<float>(r->bright.getValue());
      v.bassDb = static_cast<float>(r->bass.getValue());
      v.balance = static_cast<float>(r->pan.getValue() / 100.0);
      v.width = static_cast<float>(r->width.getValue() / 100.0);
      {
        const MasterpieceProcessor::AudioLock audio(proc_);
        proc_.voicing().live().setDivision(r->id, v);
      }
      proc_.applyVoicingEq();
    };
    for (auto* s : {&r->bright, &r->bass, &r->pan, &r->width}) {
      s->onValueChange = apply;
      addAndMakeVisible(*s);
    }
    r->eq.setTooltip(TRANS("The division's whole EQ. Its two shelves are the Brightness and the Bass of this row."));
    r->eq.onClick = [this, r] {
      juce::Component::SafePointer<DivisionEqPanel> self(this);
      popUp(std::make_unique<PipeEqPanel>(proc_, PipeEqPanel::Of::Division, std::vector<Id>{r->id},
                                          [self, r] {
                                            if (self == nullptr) return;
                                            const PipeVoicing pv = self->proc_.voicing().live().division(r->id);
                                            r->bright.setValue(pv.brightnessDb, juce::dontSendNotification);
                                            r->bass.setValue(pv.bassDb, juce::dontSendNotification);
                                          }),
            r->eq.getScreenBounds(), &proc_);
    };
    addAndMakeVisible(r->eq);
    addAndMakeVisible(r->name);
    rows_.push_back(std::move(row));
  }

  MasterpieceProcessor& proc_;
  juce::Label heading_, brightHead_, bassHead_, panHead_, widthHead_;
  std::vector<std::unique_ptr<Row>> rows_;
};

// One output's EQ (#1188): the ten bands of the organ's voicing EQ, with
// their frequencies and widths, and a gain, for the speaker on that output.
// The curve over the faders is the EQ's, with the output's crossover filters
// in it.
// A fader moved is heard at once and turns the EQ on; off or flat, the
// output is not filtered.
class OutputEqPanel final : public juce::Component {
public:
  OutputEqPanel(MasterpieceProcessor& p, int busId) : proc_(p) {
    addAndMakeVisible(heading_);
    styleLabel(heading_, TRANS("Output EQ"));
    addAndMakeVisible(output_);
    output_.setTooltip(TRANS("The output whose EQ is shown"));
    for (const auto& b : proc_.mixer().buses) output_.addItem(outputName(proc_.mixer(), b.id.value), b.id.value);
    output_.setSelectedId(busId > 0 ? busId : 1, juce::dontSendNotification);
    output_.onChange = [this] { showValues(); };
    addAndMakeVisible(on_);
    on_.setTooltip(TRANS("A correction for the speaker on this output, after what it sends to the other outputs"));
    on_.onClick = [this] { apply(); };
    addAndMakeVisible(flat_);
    flat_.setTooltip(TRANS("Every band back to 0 dB, at the frequency and width it came with"));
    flat_.onClick = [this] {
      const bool on = on_.getToggleState();
      VoicingEqSettings eq;
      eq.on = on;
      show(eq);
      apply();
    };
    auto style = [this](juce::Slider& sl, juce::Colour colour) {
      sl.setSliderStyle(juce::Slider::LinearVertical);
      sl.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 18);
      sl.setRange(-VoicingEqSettings::kMaxDb, VoicingEqSettings::kMaxDb, 0.5);
      sl.setDoubleClickReturnValue(true, 0.0);
      sl.setTextValueSuffix(" dB");
      const double m = VoicingEqSettings::kMaxDb;
      styleFader(sl, {-m, -m * 0.5, 0.0, m * 0.5, m}, 0.0, colour);
      sl.onValueChange = [this] {
        on_.setToggleState(true, juce::dontSendNotification);
        apply();
      };
      addAndMakeVisible(sl);
    };
    auto knob = [this](juce::Slider& k, double lo, double hi, double mid, double home, const juce::String& tip) {
      k.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
      k.setTextBoxStyle(juce::Slider::TextBoxBelow, false, 52, 16);
      k.setLookAndFeel(&FaderLook::shared());
      k.setColour(juce::Slider::thumbColourId, fader::kGroup);
      k.setRange(lo, hi, 0.0);
      k.setSkewFactorFromMidPoint(mid);
      k.setDoubleClickReturnValue(true, home);
      k.setTooltip(tip);
      k.onValueChange = [this] {
        on_.setToggleState(true, juce::dontSendNotification);
        apply();
      };
      addAndMakeVisible(k);
    };
    strip_.onEdit = [this] {
      on_.setToggleState(true, juce::dontSendNotification);
      apply();
    };
    addAndMakeVisible(strip_);
    style(gain_, fader::kMaster);
    addAndMakeVisible(gainName_);
    styleLabel(gainName_, TRANS("Gain"));
    gainName_.setJustificationType(juce::Justification::centred);
    // The speaker's profile (#1463): a named EQ, the same on every organ.
    addAndMakeVisible(profileName_);
    styleLabel(profileName_, TRANS("Profile"));
    addAndMakeVisible(profile_);
    profile_.setTooltip(TRANS("A named EQ for the speaker on this pair, the same on every organ. Each change to the "
                              "EQ changes the profile, on every pair that follows it."));
    profile_.onChange = [this] {
      const int id = profile_.getSelectedId();
      const auto names = proc_.eqProfileNames();
      const std::string name =
          id >= 2 && id - 2 < static_cast<int>(names.size()) ? names[static_cast<size_t>(id - 2)] : std::string();
      proc_.setBusEqProfile(this->busId(), name);
      showValues();
    };
    addAndMakeVisible(saveProfile_);
    saveProfile_.setTooltip(TRANS("Keep this EQ as a profile, by name, for this pair and any other"));
    saveProfile_.onClick = [this] { nameProfile(); };
    addAndMakeVisible(deleteProfile_);
    deleteProfile_.setTooltip(TRANS("Delete the profile; the pairs that follow it keep its EQ as their own"));
    deleteProfile_.onClick = [this] {
      proc_.removeEqProfile(proc_.busEqProfile(this->busId()));
      showValues();
    };
    // A correction from a room measurement program (#1433), and back out.
    addAndMakeVisible(import_);
    import_.setTooltip(TRANS("Read a room correction into a profile for this pair: Equalizer APO text, as Room EQ "
                             "Wizard and AutoEQ write it"));
    import_.onClick = [this] { importText(); };
    addAndMakeVisible(export_);
    export_.setTooltip(TRANS("Write this EQ as Equalizer APO text, for another program or a backup"));
    export_.onClick = [this] { exportText(); };
    // The pair's FIR room correction (#1434).
    addAndMakeVisible(corrName_);
    styleLabel(corrName_, TRANS("Room correction"));
    addAndMakeVisible(corrLoad_);
    corrLoad_.setTooltip(TRANS("A correction filter for this output pair: an impulse response in WAV, AIFF or FLAC, "
                               "mono, or left and right"));
    corrLoad_.onClick = [this] { loadCorrection(); };
    addAndMakeVisible(corrFile_);
    styleLabel(corrFile_, "");
    corrFile_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
    addAndMakeVisible(corrOn_);
    corrOn_.setTooltip(TRANS("The correction filter heard on this pair, after its EQ"));
    corrOn_.onClick = [this] { proc_.setRoomCorrectionOn(this->busId(), corrOn_.getToggleState()); };
    addAndMakeVisible(corrLevel_);
    corrLevel_.setSliderStyle(juce::Slider::LinearHorizontal);
    corrLevel_.setTextBoxStyle(juce::Slider::TextBoxRight, false, 64, 20);
    corrLevel_.setRange(RoomCorrectionSettings::kMinDb, RoomCorrectionSettings::kMaxDb, 0.1);
    corrLevel_.setTextValueSuffix(" dB");
    corrLevel_.setDoubleClickReturnValue(true, 0.0);
    corrLevel_.setTooltip(TRANS("The correction's level, on top of the file's own"));
    corrLevel_.onValueChange = [this] {
      proc_.setRoomCorrectionLevelDb(this->busId(), static_cast<float>(corrLevel_.getValue()));
    };
    addAndMakeVisible(corrClear_);
    corrClear_.setTooltip(TRANS("Take the correction filter away from this pair"));
    corrClear_.onClick = [this] {
      proc_.clearRoomCorrection(this->busId());
      showCorrection();
    };
    addAndMakeVisible(corrHelp_);
    corrHelp_.setTooltip(TRANS("Help: room correction in the manual"));
    corrHelp_.setTitle(TRANS("Help"));
    corrHelp_.onClick = [] {
      juce::URL(juce::String(kDocumentationUrl) + "guide/room-correction.html").launchInDefaultBrowser();
    };
    // Speaker corrections from Spinorama (#1650): type a name, then Enter.
    addAndMakeVisible(speakerName_);
    styleLabel(speakerName_, TRANS("Speaker"));
    addAndMakeVisible(speakerSearch_);
    speakerSearch_.setTextToShowWhenEmpty(TRANS("Brand or model, then Enter"), juce::Colours::grey);
    speakerSearch_.setTooltip(TRANS("A correction for your speaker, measured and published by Spinorama: any words "
                                    "of the brand or model, in any order"));
    speakerSearch_.onReturnKey = [this] { findSpeakers(); };
    addAndMakeVisible(credit_);
    credit_.setURL(juce::URL(SpeakerCorrections::kSiteUrl));
    credit_.setJustificationType(juce::Justification::centredLeft);
    credit_.setFont(juce::Font(juce::FontOptions(13.0f)), false, juce::Justification::centredLeft);
    showValues();
    setSize(760, 470 + 3 * (kRow + kGap));
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12);
    auto top = r.removeFromTop(kRow);
    const int names = columnFor({&heading_, &profileName_, &speakerName_}, 100, juce::jmax(100, r.getWidth() / 4));
    heading_.setBounds(top.removeFromLeft(names));
    output_.setBounds(top.removeFromLeft(200).reduced(0, 1));
    top.removeFromLeft(kGap);
    on_.setBounds(top.removeFromLeft(roomFor(on_, 70, kRow)));
    flat_.setBounds(top.removeFromRight(roomFor(flat_, 80, kRow - 2)).reduced(0, 1));
    top.removeFromRight(kGap);
    export_.setBounds(top.removeFromRight(roomFor(export_, 90, kRow - 2)).reduced(0, 1));
    top.removeFromRight(kGap);
    import_.setBounds(top.removeFromRight(roomFor(import_, 90, kRow - 2)).reduced(0, 1));
    r.removeFromTop(kGap);
    auto prof = r.removeFromTop(kRow);
    profileName_.setBounds(prof.removeFromLeft(names));
    profile_.setBounds(prof.removeFromLeft(200).reduced(0, 1));
    prof.removeFromLeft(kGap);
    saveProfile_.setBounds(prof.removeFromLeft(roomFor(saveProfile_, 140, kRow - 2)).reduced(0, 1));
    prof.removeFromLeft(kGap);
    deleteProfile_.setBounds(prof.removeFromLeft(roomFor(deleteProfile_, 120, kRow - 2)).reduced(0, 1));
    r.removeFromTop(kGap);
    auto spk = r.removeFromTop(kRow);
    speakerName_.setBounds(spk.removeFromLeft(names));
    speakerSearch_.setBounds(spk.removeFromLeft(260).reduced(0, 1));
    spk.removeFromLeft(kGap);
    credit_.setBounds(spk);
    auto corr = r.removeFromBottom(kRow);
    r.removeFromBottom(kGap);
    corrName_.setBounds(corr.removeFromLeft(roomFor(corrName_, 120)));
    corrLoad_.setBounds(corr.removeFromLeft(roomFor(corrLoad_, 80, kRow - 2)).reduced(0, 1));
    corr.removeFromLeft(kGap);
    corrHelp_.setBounds(corr.removeFromRight(kRow).reduced(3));
    corr.removeFromRight(kGap);
    corrClear_.setBounds(corr.removeFromRight(roomFor(corrClear_, 70, kRow - 2)).reduced(0, 1));
    corr.removeFromRight(kGap);
    corrLevel_.setBounds(corr.removeFromRight(170).reduced(0, 3));
    corr.removeFromRight(kGap);
    corrOn_.setBounds(corr.removeFromRight(roomFor(corrOn_, 60, kRow)));
    corr.removeFromRight(kGap);
    corrFile_.setBounds(corr);
    r.removeFromTop(kGap);
    curveArea_ = r.removeFromTop(120);
    r.removeFromTop(kGap);
    auto gainCol = r.removeFromRight(juce::jmax(48, r.getWidth() / (VoicingEqSettings::kBands + 1)));
    gainName_.setBounds(gainCol.removeFromTop(EqBandStrip::kHeadHeight).removeFromBottom(20));
    gain_.setBounds(gainCol.reduced(2, 0));
    strip_.setBounds(r);
  }

  // The EQ's curve on +-18 dB, 20 Hz to 20 kHz on a log scale, with the
  // output's crossover filters; grey while the EQ is off, the filters still
  // drawn.
  void paint(juce::Graphics& g) override {
    g.fillAll(windowBackground());
    const auto a = curveArea_.toFloat();
    g.setColour(tone(juce::Colour(0xff1f232b)));
    g.fillRoundedRectangle(a, 4.0f);
    const auto xOfHz = [&](double hz) { return a.getX() + a.getWidth() * static_cast<float>(std::log10(hz / 20.0) / 3.0); };
    const auto yOf = [&](double db) {
      return a.getBottom() - static_cast<float>(juce::jlimit(0.0, 1.0, (db + 18.0) / 36.0)) * a.getHeight();
    };
    g.setColour(tone(juce::Colour(0xff2c313b)));
    for (double hz : {100.0, 1000.0, 10000.0}) g.drawVerticalLine(juce::roundToInt(xOfHz(hz)), a.getY(), a.getBottom());
    for (double db : {-12.0, 12.0}) g.drawHorizontalLine(juce::roundToInt(yOf(db)), a.getX(), a.getRight());
    g.setColour(tone(juce::Colour(0xff3a4150)));
    g.drawHorizontalLine(juce::roundToInt(yOf(0.0)), a.getX(), a.getRight());
    g.setColour(tone(juce::Colour(0xff6a7180)));
    g.setFont(juce::FontOptions(11.0f));
    static const std::pair<double, const char*> kMarks[] = {{100.0, "100"}, {1000.0, "1k"}, {10000.0, "10k"}};
    for (const auto& [hz, text] : kMarks)
      g.drawText(text, juce::Rectangle<float>(xOfHz(hz) + 2.0f, a.getBottom() - 14.0f, 30.0f, 12.0f),
                 juce::Justification::left);
    VoicingEqSettings eq = shown();
    const bool on = eq.on;
    eq.on = true;
    const BusFilters* crossover = proc_.mixer().filtersFor(BusId{busId()});
    const int columns = juce::jmax(2, juce::roundToInt(a.getWidth()));
    juce::Path curve;
    for (int c = 0; c < columns; ++c) {
      const double hz = 20.0 * std::pow(1000.0, static_cast<double>(c) / (columns - 1));
      double db = on ? VoicingEq::responseDb(eq, hz) : 0.0;
      if (crossover != nullptr) db += OutputFilters::responseDb(*crossover, hz);
      const float x = a.getX() + a.getWidth() * static_cast<float>(c) / (columns - 1);
      if (c == 0) curve.startNewSubPath(x, yOf(db));
      else curve.lineTo(x, yOf(db));
    }
    g.setColour(tone(on ? juce::Colour(0xffe8eaee) : juce::Colour(0xff8a91a0)));
    g.strokePath(curve, juce::PathStrokeType(1.5f));
  }

private:
  int busId() const { return output_.getSelectedId() > 0 ? output_.getSelectedId() : 1; }
  VoicingEqSettings shown() const {
    VoicingEqSettings eq;
    eq.on = on_.getToggleState();
    strip_.read(eq);
    eq.gainDb = gain_.getValue();
    return eq;
  }
  void show(const VoicingEqSettings& eq) {
    on_.setToggleState(eq.on, juce::dontSendNotification);
    strip_.show(eq);
    gain_.setValue(eq.gainDb, juce::dontSendNotification);
    repaint();
  }
  void showValues() {
    show(proc_.busEq(busId()));
    showProfiles();
    showCorrection();
    showCredit();
  }
  // The credit line under a profile made from a Spinorama file.
  void showCredit() {
    const auto speaker = SpeakerCorrections::speakerOf(proc_.busEqProfile(busId()));
    if (speaker.empty()) {
      credit_.setVisible(false);
      return;
    }
    const auto source = SpeakerCorrections::sourceOf(speakers().file(speaker, false));
    credit_.setButtonText(SpeakerCorrections::credit(source));
    credit_.setTooltip(TRANS("The correction's source and its licence: for non-commercial use, shared alike"));
    credit_.setVisible(true);
  }
  SpeakerCorrections& speakers() {
    if (speakers_ == nullptr) speakers_ = std::make_shared<SpeakerCorrections>(speakerFolder());
    return *speakers_;
  }
  juce::File speakerFolder() const { return proc_.globalSettingsFile().getParentDirectory().getChildFile("spinorama"); }
  void findSpeakers() {
    const auto query = speakerSearch_.getText().trim();
    if (query.isEmpty() || fetching_) return;
    if (speakers().names().empty()) {
      // The list once, from the network; the cache after.
      fetching_ = true;
      speakerSearch_.setEnabled(false);
      juce::Component::SafePointer<OutputEqPanel> self(this);
      const auto folder = speakerFolder();
      launchJob([self, folder] {
        auto fresh = std::make_shared<SpeakerCorrections>(folder);
        juce::String why;
        const bool ok = fresh->fetchList(&why);
        juce::MessageManager::callAsync([self, fresh, ok, why] {
          if (self == nullptr) return;
          self->fetching_ = false;
          self->speakerSearch_.setEnabled(true);
          if (!ok) {
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   TRANS("The speaker list was not fetched"), why);
            return;
          }
          self->speakers_ = fresh;
          self->findSpeakers();
        });
      });
      return;
    }
    size_t total = 0;
    const auto found = speakers().search(query.toStdString(), kShownSpeakers, &total);
    juce::PopupMenu menu;
    menu.addSectionHeader(TRANS("Speaker corrections"));
    for (size_t i = 0; i < found.size(); ++i) menu.addItem(static_cast<int>(i) + 1, juce::String::fromUTF8(found[i].c_str()));
    if (found.empty()) menu.addItem(-1, TRANS("No speakers match %1").replace("%1", query), false);
    else if (total > found.size())
      menu.addItem(-1, TRANS("%1 more: type more of the name").replace("%1", juce::String(total - found.size())), false);
    menu.addSeparator();
    menu.addItem(-2, TRANS("Fetch the speaker list again"));
    juce::Component::SafePointer<OutputEqPanel> self(this);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&speakerSearch_), [self, found](int chosen) {
      if (self == nullptr) return;
      if (chosen == -2) {
        self->speakers().forget();  // fetched again
        self->findSpeakers();
        return;
      }
      if (chosen >= 1 && static_cast<size_t>(chosen) <= found.size()) self->chooseSpeaker(found[static_cast<size_t>(chosen) - 1]);
    });
  }
  // The speaker's file from the cache or the network, read as an imported
  // profile for this pair.
  void chooseSpeaker(const std::string& speaker) {
    fetching_ = true;
    speakerSearch_.setEnabled(false);
    juce::Component::SafePointer<OutputEqPanel> self(this);
    auto list = speakers_;
    launchJob([self, list, speaker] {
      juce::String why;
      const auto text = list->file(speaker, true, &why);
      juce::MessageManager::callAsync([self, speaker, text, why] {
        if (self == nullptr) return;
        self->fetching_ = false;
        self->speakerSearch_.setEnabled(true);
        std::vector<std::string> left;
        const auto name = SpeakerCorrections::profileName(speaker);
        if (text.empty() || !self->proc_.importEqProfile(name, text, left)) {
          juce::AlertWindow::showMessageBoxAsync(
              juce::MessageBoxIconType::WarningIcon, TRANS("The speaker correction was not read"),
              why.isNotEmpty() ? why : TRANS("%1 holds no filter in Equalizer APO text.").replace("%1", juce::String::fromUTF8(speaker.c_str())));
          return;
        }
        self->proc_.setBusEqProfile(self->busId(), name);
        juce::Logger::writeToLog("output EQ: speaker correction " + juce::String::fromUTF8(speaker.c_str()));
        self->showValues();
      });
    });
  }
  void showProfiles() {
    profile_.clear(juce::dontSendNotification);
    profile_.addItem(TRANS("No profile"), 1);
    const auto names = proc_.eqProfileNames();
    const auto own = proc_.busEqProfile(busId());
    int chosen = 1;
    for (size_t i = 0; i < names.size(); ++i) {
      profile_.addItem(juce::String::fromUTF8(names[i].c_str()), static_cast<int>(i) + 2);
      if (names[i] == own) chosen = static_cast<int>(i) + 2;
    }
    profile_.setSelectedId(chosen, juce::dontSendNotification);
    deleteProfile_.setEnabled(chosen > 1);
  }
  void nameProfile() {
    const auto own = proc_.busEqProfile(busId());
    prompt_ = std::make_unique<juce::AlertWindow>(TRANS("Save as profile"),
                                                  TRANS("A name for this EQ, such as the speaker's."),
                                                  juce::MessageBoxIconType::NoIcon);
    prompt_->addTextEditor("name",
                           own.empty() ? outputName(proc_.mixer(), busId()) : juce::String::fromUTF8(own.c_str()),
                           TRANS("Name"));
    prompt_->addButton(TRANS("Save"), 1);
    prompt_->addButton(TRANS("Cancel"), 0);
    juce::Component::SafePointer<OutputEqPanel> self(this);
    prompt_->enterModalState(true, juce::ModalCallbackFunction::create([self](int result) {
      if (self == nullptr) return;
      const bool save = result == 1 && self->prompt_ != nullptr;
      const auto name = save ? self->prompt_->getTextEditorContents("name").trim().toStdString() : std::string();
      self->prompt_.reset();
      if (save) self->saveProfileAs(name, false);
    }));
  }
  void saveProfileAs(const std::string& name, bool replace) {
    // Another profile of that name is the EQ of other outputs, on every organ.
    const auto names = proc_.eqProfileNames();
    if (!replace && name != proc_.busEqProfile(busId()) &&
        std::find(names.begin(), names.end(), name) != names.end()) {
      juce::AlertWindow::showOkCancelBox(
          juce::MessageBoxIconType::QuestionIcon, TRANS("Save as profile"),
          TRANS("There is a profile %1 already. Replace its EQ with this one? It changes on every output that "
                "follows it.")
              .replace("%1", juce::String(name)),
          TRANS("Replace"), TRANS("Cancel"), this,
          juce::ModalCallbackFunction::create(
              [self = juce::Component::SafePointer<OutputEqPanel>(this), name](int result) {
                if (result == 1 && self != nullptr) self->saveProfileAs(name, true);
              }));
      return;
    }
    if (proc_.saveEqProfile(name, shown())) proc_.setBusEqProfile(busId(), name);
    showValues();
  }
  void apply() {
    proc_.setBusEq(busId(), shown());
    repaint(curveArea_);
  }
  void showCorrection() {
    const auto c = proc_.roomCorrection(busId());
    const bool has = !c.file.empty();
    const juce::File f(juce::String::fromUTF8(c.file.c_str()));
    juce::String text = has ? f.getFileName() : TRANS("No correction filter");
    if (has && c.on && !proc_.roomCorrectionHeard(busId())) text = TRANS("%1 (not read)").replace("%1", f.getFileName());
    corrFile_.setText(text, juce::dontSendNotification);
    corrFile_.setTooltip(has ? f.getFullPathName() : juce::String());
    corrOn_.setToggleState(has && c.on, juce::dontSendNotification);
    corrOn_.setEnabled(has);
    corrLevel_.setValue(c.levelDb, juce::dontSendNotification);
    corrLevel_.setEnabled(has);
    corrClear_.setEnabled(has);
  }
  void loadCorrection() {
    chooser_ = std::make_unique<juce::FileChooser>(TRANS("Choose a correction filter"),
                                                   proc_.dialogFolder("roomcorrection"), "*.wav;*.aiff;*.aif;*.flac");
    juce::Component::SafePointer<OutputEqPanel> self(this);
    const int bus = busId();
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [self, bus](const juce::FileChooser& fc) {
                            if (self == nullptr || fc.getURLResults().isEmpty()) return;
                            const auto f = pickedFile(fc);
                            self->proc_.rememberDialogFolder("roomcorrection", f);
                            juce::String why;
                            if (!self->proc_.setRoomCorrection(bus, f, &why))
                              juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                     TRANS("The correction filter was not loaded"), why);
                            self->showCorrection();
                          });
  }
  void importText() {
    chooser_ = std::make_unique<juce::FileChooser>(TRANS("Choose a room correction"),
                                                   proc_.dialogFolder("roomcorrection"), "*.txt");
    juce::Component::SafePointer<OutputEqPanel> self(this);
    chooser_->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                          [self](const juce::FileChooser& fc) {
                            if (self == nullptr || fc.getURLResults().isEmpty()) return;
                            const auto f = pickedFile(fc);
                            self->proc_.rememberDialogFolder("roomcorrection", f);
                            // A profile named after the file, for this pair.
                            std::vector<std::string> left;
                            const auto name = f.getFileNameWithoutExtension().toStdString();
                            if (!self->proc_.importEqProfile(name, f.loadFileAsString().toStdString(), left)) {
                              juce::AlertWindow::showMessageBoxAsync(
                                  juce::MessageBoxIconType::WarningIcon, TRANS("The room correction was not read"),
                                  TRANS("%1 holds no filter in Equalizer APO text.").replace("%1", f.getFileName()));
                              return;
                            }
                            self->proc_.setBusEqProfile(self->busId(), name);
                            self->showValues();
                            if (left.empty()) return;
                            juce::String lines;
                            for (const auto& l : left) lines << juce::String::fromUTF8(l.c_str()) << "\n";
                            juce::AlertWindow::showMessageBoxAsync(
                                juce::MessageBoxIconType::InfoIcon, TRANS("Room correction read"),
                                TRANS("These lines were left out or changed:") + "\n\n" + lines);
                          });
  }
  void exportText() {
    chooser_ = std::make_unique<juce::FileChooser>(
        TRANS("Save the EQ as Equalizer APO text"),
        proc_.dialogFolder("roomcorrection").getChildFile(juce::File::createLegalFileName(outputName(proc_.mixer(), busId()) + " EQ.txt")), "*.txt");
    juce::Component::SafePointer<OutputEqPanel> self(this);
    chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                              juce::FileBrowserComponent::warnAboutOverwriting,
                          [self](const juce::FileChooser& fc) {
                            if (self == nullptr || fc.getURLResults().isEmpty()) return;
                            // A Spinorama correction keeps its credit and licence (share-alike).
                            std::string text = EqText::fromEq(self->shown());
                            const auto speaker = SpeakerCorrections::speakerOf(self->proc_.busEqProfile(self->busId()));
                            if (!speaker.empty())
                              text = SpeakerCorrections::exportHeader(
                                         speaker, SpeakerCorrections::sourceOf(self->speakers().file(speaker, false))) +
                                     text;
                            juce::File f;
                            const bool ok = savePicked(fc, ".txt", [&text](const juce::File& to) {
                              return to.replaceWithText(juce::String::fromUTF8(text.c_str()));
                            }, &f);
                            self->proc_.rememberDialogFolder("roomcorrection", f);
                            if (!ok)
                              juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                     TRANS("The EQ was not saved"),
                                                                     TRANS("The file could not be written."));
                          });
  }

  MasterpieceProcessor& proc_;
  juce::Label heading_, gainName_;
  juce::ComboBox output_;
  juce::ToggleButton on_{TRANS("On")};
  juce::TextButton flat_{TRANS("Flat")};
  EqBandStrip strip_{{-VoicingEqSettings::kMaxDb, -VoicingEqSettings::kMaxDb * 0.5, 0.0,
                      VoicingEqSettings::kMaxDb * 0.5, VoicingEqSettings::kMaxDb},
                     fader::kChannel};
  juce::Slider gain_;
  juce::Rectangle<int> curveArea_;
  juce::TextButton import_{TRANS("Import...")}, export_{TRANS("Export...")};
  juce::Label profileName_;
  juce::ComboBox profile_;
  juce::TextButton saveProfile_{TRANS("Save as profile...")}, deleteProfile_{TRANS("Delete profile")};
  std::unique_ptr<juce::AlertWindow> prompt_;
  juce::Label corrName_, corrFile_;
  juce::TextButton corrLoad_{TRANS("Load...")}, corrClear_{TRANS("Clear")}, corrHelp_{"?"};
  juce::ToggleButton corrOn_{TRANS("On")};
  juce::Slider corrLevel_;
  std::unique_ptr<juce::FileChooser> chooser_;
  static constexpr size_t kShownSpeakers = 14;
  juce::Label speakerName_;
  juce::TextEditor speakerSearch_;
  juce::HyperlinkButton credit_;
  std::shared_ptr<SpeakerCorrections> speakers_;
  bool fetching_ = false;
};

// The rows of a box that grows with the pairs, in a viewport that scrolls
// once they pass the height the screen allows.
constexpr int kPanelRowsMax = 470;

// The digital crossover (#1188): per output, a high-pass and a low-pass,
// each Butterworth or Linkwitz-Riley of 12 or 24 dB an octave, a delay and
// a polarity. Nothing decides the bands: the designer gives each output what
// its driver needs, and feeds the outputs of one speaker from the same
// output through its sends (Outputs...). Each change is heard at once.
class CrossoverPanel final : public juce::Component {
public:
  CrossoverPanel(MasterpieceProcessor& p, std::function<void()> changed) : onChanged_(std::move(changed)), proc_(p) {
    for (auto* l : {&heading_, &highHead_, &lowHead_, &delayHead_, &polarityHead_}) addAndMakeVisible(*l);
    styleLabel(heading_, TRANS("Crossover"));
    styleLabel(highHead_, TRANS("High-pass"));
    styleLabel(lowHead_, TRANS("Low-pass"));
    styleLabel(delayHead_, TRANS("Delay"));
    styleLabel(polarityHead_, TRANS("Polarity"));
    addAndMakeVisible(note_);
    styleLabel(note_, TRANS("A high-pass and a low-pass on one output make a band. Feed a speaker's outputs from one "
                            "output through its sends (Outputs...): with Linkwitz-Riley filters that meet at the same "
                            "frequency, the bands add up flat; at 12 dB an octave, invert one of the two."));
    note_.setColour(juce::Label::textColourId, juce::Colours::grey);
    note_.setJustificationType(juce::Justification::topLeft);
    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(&holder_, false);
    viewport_.setScrollBarsShown(true, false);
    for (const auto& b : proc_.mixer().buses) addRow(b.id.value);
    const int rows = static_cast<int>(rows_.size()) * (kRow + 4);
    holder_.setSize(kWidth - 24, rows);
    setSize(kWidth, 12 + kRow + kGap + kRow + 4 + juce::jmin(kPanelRowsMax, juce::jmax(kRow, rows)) + kGap + 48);
  }

  void resized() override {
    auto r = getLocalBounds().reduced(12, 6);
    heading_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(kGap);
    note_.setBounds(r.removeFromBottom(48));
    r.removeFromBottom(kGap);
    auto head = r.removeFromTop(kRow);
    head.removeFromLeft(kName + kGap);
    highHead_.setBounds(head.removeFromLeft(kHz + kType + kGap));
    head.removeFromLeft(kGap * 2);
    lowHead_.setBounds(head.removeFromLeft(kHz + kType + kGap));
    head.removeFromLeft(kGap * 2);
    delayHead_.setBounds(head.removeFromLeft(kDelay));
    head.removeFromLeft(kGap);
    polarityHead_.setBounds(head);
    r.removeFromTop(4);
    viewport_.setBounds(r);
    holder_.setSize(juce::jmax(10, r.getWidth() - viewport_.getScrollBarThickness()), holder_.getHeight());
    int y = 0;
    for (auto& row : rows_) {
      auto line = juce::Rectangle<int>(0, y, holder_.getWidth(), kRow);
      y += kRow + 4;
      row->name.setBounds(line.removeFromLeft(kName));
      line.removeFromLeft(kGap);
      row->highHz.setBounds(line.removeFromLeft(kHz).reduced(0, 1));
      line.removeFromLeft(kGap);
      row->highType.setBounds(line.removeFromLeft(kType).reduced(0, 1));
      line.removeFromLeft(kGap * 2);
      row->lowHz.setBounds(line.removeFromLeft(kHz).reduced(0, 1));
      line.removeFromLeft(kGap);
      row->lowType.setBounds(line.removeFromLeft(kType).reduced(0, 1));
      line.removeFromLeft(kGap * 2);
      row->delay.setBounds(line.removeFromLeft(kDelay).reduced(0, 2));
      line.removeFromLeft(kGap);
      row->invert.setBounds(line.removeFromLeft(90));
    }
  }

private:
  static constexpr int kName = 120, kHz = 104, kType = 150, kDelay = 90;
  static constexpr int kWidth = 12 + kName + kGap + 2 * (kHz + kGap + kType + 2 * kGap) + kDelay + kGap + 90 + 24;
  struct Row {
    int busId = 0;
    juce::Label name;
    juce::ComboBox highHz, lowHz;
    juce::Slider delay;
    juce::ComboBox highType, lowType;
    juce::ToggleButton invert{TRANS("Invert")};
  };

  // A frequency as the box shows it: Off, 80 Hz, 1.2 kHz.
  static juce::String hzText(float hz) {
    if (hz < BusFilters::kMinHz) return TRANS("Off");
    if (hz < 1000.0f) return juce::String(juce::roundToInt(hz)) + " Hz";
    juce::String k(hz / 1000.0, 2);
    while (k.endsWithChar('0')) k = k.dropLastCharacters(1);
    if (k.endsWithChar('.')) k = k.dropLastCharacters(1);
    return k + " kHz";
  }
  // What was typed or picked, in Hz, 0 for off: "80", "80 Hz", "1.2k",
  // "1,2 kHz". Text without a figure ("Off", "on") is off.
  static float hzOf(const juce::ComboBox& c) {
    const auto v = c.getText().trim().toLowerCase().replaceCharacter(',', '.');
    if (!v.containsAnyOf("0123456789")) return 0.0f;
    const double hz = v.getDoubleValue() * (v.containsChar('k') ? 1000.0 : 1.0);
    return hz < BusFilters::kMinHz ? 0.0f : static_cast<float>(std::min<double>(hz, BusFilters::kMaxHz));
  }
  // The frequency box (#1241): Off and the usual crossover points to pick
  // from, or any frequency typed in, so it shows from the start that it can
  // be changed. A bar at its left end said only "Off".
  static void styleHz(juce::ComboBox& c, float now) {
    c.setEditableText(true);
    c.addItem(TRANS("Off"), 1);
    int id = 2;
    for (float hz : {30.0f, 40.0f, 50.0f, 60.0f, 70.0f, 80.0f, 90.0f, 100.0f, 120.0f, 150.0f, 200.0f, 250.0f, 300.0f,
                     400.0f, 500.0f, 600.0f, 800.0f, 1000.0f, 1200.0f, 1500.0f, 2000.0f, 2500.0f, 3000.0f, 4000.0f,
                     5000.0f, 6000.0f, 8000.0f, 10000.0f, 12000.0f, 16000.0f})
      c.addItem(hzText(hz), id++);
    c.setText(hzText(now), juce::dontSendNotification);
    c.setTooltip(TRANS("The filter's frequency: pick one, or type it in Hz or kHz. Off leaves the output unfiltered."));
  }
  static void styleType(juce::ComboBox& c, int now) {
    c.addItem(TRANS("Butterworth 12 dB"), BusFilters::Butterworth12 + 1);
    c.addItem(TRANS("Butterworth 24 dB"), BusFilters::Butterworth24 + 1);
    c.addItem(TRANS("Linkwitz-Riley 12 dB"), BusFilters::LinkwitzRiley12 + 1);
    c.addItem(TRANS("Linkwitz-Riley 24 dB"), BusFilters::LinkwitzRiley24 + 1);
    c.setSelectedId(now + 1, juce::dontSendNotification);
    c.setTooltip(TRANS("Butterworth: 3 dB down at the frequency, to keep the lowest or highest notes from a speaker. "
                       "Linkwitz-Riley: 6 dB down, so a low-pass and a high-pass at the same frequency add up flat. "
                       "12 or 24 dB less an octave."));
  }

  void addRow(int busId) {
    auto row = std::make_unique<Row>();
    row->busId = busId;
    const BusFilters now = proc_.busFilters(busId);
    styleLabel(row->name, outputName(proc_.mixer(), busId));
    styleHz(row->highHz, now.highPassHz);
    styleHz(row->lowHz, now.lowPassHz);
    styleType(row->highType, now.highPassType);
    styleType(row->lowType, now.lowPassType);
    row->delay.setSliderStyle(juce::Slider::LinearBar);
    row->delay.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 80, kRow - 4);
    row->delay.setRange(0.0, BusFilters::kMaxDelayMs, 0.01);
    row->delay.setSkewFactorFromMidPoint(10.0);
    row->delay.setTextValueSuffix(" ms");
    row->delay.setDoubleClickReturnValue(true, 0.0);
    row->delay.setValue(now.delayMs, juce::dontSendNotification);
    row->delay.updateText();
    row->delay.setChangeNotificationOnlyOnRelease(true);
    row->delay.setTooltip(TRANS("Holds the output back, to set drivers at different depths in time: 1 ms is 34 cm"));
    row->invert.setToggleState(now.invert, juce::dontSendNotification);
    row->invert.setTooltip(TRANS("Turns the output's polarity over"));
    Row* r = row.get();
    const auto apply = [this, r] {
      BusFilters f;
      f.highPassHz = hzOf(r->highHz);
      f.highPassType = r->highType.getSelectedId() - 1;
      f.lowPassHz = hzOf(r->lowHz);
      f.lowPassType = r->lowType.getSelectedId() - 1;
      f.delayMs = static_cast<float>(r->delay.getValue());
      f.invert = r->invert.getToggleState();
      // What was typed, as the list writes it.
      r->highHz.setText(hzText(f.highPassHz), juce::dontSendNotification);
      r->lowHz.setText(hzText(f.lowPassHz), juce::dontSendNotification);
      proc_.setBusFilters(r->busId, f);
      if (onChanged_) onChanged_();
    };
    // The kind of each filter can be chosen before its frequency: both boxes
    // stay open while it is off (#1241).
    r->delay.onValueChange = apply;
    for (auto* c : {&r->highHz, &r->lowHz, &r->highType, &r->lowType}) c->onChange = apply;
    r->invert.onClick = apply;
    for (juce::Component* c : std::initializer_list<juce::Component*>{&r->name, &r->highHz, &r->highType, &r->lowHz,
                                                                      &r->lowType, &r->delay, &r->invert})
      holder_.addAndMakeVisible(c);
    rows_.push_back(std::move(row));
  }

  std::function<void()> onChanged_;
  MasterpieceProcessor& proc_;
  juce::Label heading_, highHead_, lowHead_, delayHead_, polarityHead_, note_;
  juce::Viewport viewport_;
  juce::Component holder_;
  std::vector<std::unique_ptr<Row>> rows_;
};

// One block per speaker group: its outputs, ticked, and how its notes are
// spread over them. A group with no output ticked is silent.
class SpeakerGroupsPanel final : public juce::Component {
public:
  SpeakerGroupsPanel(MasterpieceProcessor& p, std::function<void()> changed)
      : onChanged(std::move(changed)), proc_(p) {
    addAndMakeVisible(heading_);
    styleLabel(heading_, TRANS("Speaker groups"));
    addAndMakeVisible(note_);
    styleLabel(note_, TRANS("A rank sent to a speaker group sounds on its outputs, note by note."));
    note_.setColour(juce::Label::textColourId, juce::Colours::grey);
    addAndMakeVisible(add_);
    add_.onClick = [this] {
      auto groups = proc_.mixer().groups;
      BusGroup g;
      g.groupId = proc_.nextSpeakerGroupId();
      groups.push_back(g);
      proc_.setSpeakerGroups(groups);
      rebuild();
      if (onChanged) onChanged();
    };
    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(&holder_, false);
    viewport_.setScrollBarsShown(true, false);
    viewport_.setScrollBarThickness(CalloutGrip::kScrollBar);
    rebuild();
  }

  void resized() override {
    grip_.placed();
    auto r = getLocalBounds().reduced(12, 6);
    heading_.setBounds(r.removeFromTop(kRow));
    note_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(4);
    add_.setBounds(r.removeFromBottom(kRow).removeFromLeft(200).reduced(0, 1));
    r.removeFromBottom(kGap);
    viewport_.setBounds(r);
    const int w = r.getWidth() - (holderHeight() > r.getHeight() ? viewport_.getScrollBarThickness() : 0);
    holder_.setSize(w, holderHeight());
    int y = 0;
    for (auto& g : groups_) {
      auto line = juce::Rectangle<int>(0, y, w, kRow);
      g.name->setBounds(line.removeFromLeft(130));
      g.title->setBounds(line.removeFromLeft(200).reduced(0, 1));
      line.removeFromLeft(kGap);
      g.method->setBounds(line.removeFromLeft(180).reduced(0, 1));
      line.removeFromLeft(kGap);
      g.remove->setBounds(line.removeFromLeft(90).reduced(0, 1));
      y += kRow + 2;
      for (size_t i = 0; i < g.pairs.size(); ++i) {
        const int col = static_cast<int>(i) % perLine();
        if (i > 0 && col == 0) y += kRow;
        g.pairs[i]->setBounds(col * tick(), y, tick(), kRow);
      }
      y += kRow + kGap + 6;
    }
  }

  std::function<void()> onChanged;

private:
  static constexpr int kPerLine = 12;
  static constexpr int kTick = 46;
  // A group's first line: number, name, method and Remove, with the gaps.
  static constexpr int kHeadLine = 130 + 200 + kGap + 180 + kGap + 90;
  // With names, four to a line, each as wide as three numbers (#1364).
  bool named() const {
    for (const auto& b : proc_.mixer().buses)
      if (!b.name.empty()) return true;
    return false;
  }
  int perLine() const { return named() ? kPerLine / 3 : kPerLine; }
  int tick() const { return named() ? kTick * 3 : kTick; }
  struct Group {
    int id = 0;
    std::unique_ptr<juce::Label> name;
    std::unique_ptr<juce::TextEditor> title;
    std::unique_ptr<juce::ComboBox> method;
    std::unique_ptr<juce::TextButton> remove;
    std::vector<std::unique_ptr<juce::ToggleButton>> pairs;
  };

  int pairCount() const { return juce::jmax(1, static_cast<int>(proc_.mixer().buses.size())); }
  int linesPerGroup() const { return 1 + (pairCount() + perLine() - 1) / perLine(); }
  int holderHeight() const {
    return static_cast<int>(groups_.size()) * (linesPerGroup() * kRow + kGap + 8);
  }

  void rebuild() {
    groups_.clear();
    holder_.removeAllChildren();
    for (const auto& bg : proc_.mixer().groups) {
      Group g;
      g.id = bg.groupId;
      g.name = std::make_unique<juce::Label>();
      styleLabel(*g.name, TRANS("Speaker group %1").replace("%1", juce::String(bg.groupId)));
      g.method = std::make_unique<juce::ComboBox>();
      g.method->addItem(TRANS("Across the octave"), 1);
      g.method->addItem(TRANS("Chromatic"), 2);
      g.method->addItem(TRANS("By stop"), 4);
      g.method->setSelectedId(bg.algorithm == AllocationAlgorithm::StaticChromatic ? 2
                              : bg.algorithm == AllocationAlgorithm::StaticByRank ? 4
                                                                                 : 1,
                              juce::dontSendNotification);
      g.method->setTooltip(TRANS("Across the octave: each note of an octave on the next output, each octave and each "
                                 "stop starting one further on. Chromatic: each note on the next output. By stop: each "
                                 "stop whole on one output, the stops taking the outputs in turn. A stop's perspectives, "
                                 "tremulant ranks and mixture ranks sound together on one output."));
      g.method->onChange = [this] { apply(); };
      g.remove = std::make_unique<juce::TextButton>(TRANS("Remove"));
      const int id = bg.groupId;
      g.title = std::make_unique<juce::TextEditor>();
      g.title->setText(juce::String::fromUTF8(bg.name.c_str()), false);
      g.title->setTextToShowWhenEmpty(TRANS("Name, for example: Swell box"), juce::Colours::grey);
      g.title->setTooltip(TRANS("The group's name, in every list of where ranks play"));
      auto* title = g.title.get();
      auto rename = [this, id, title] {
        proc_.setSpeakerGroupName(id, title->getText().trim().toStdString());
        if (onChanged) onChanged();
      };
      g.title->onReturnKey = rename;
      g.title->onFocusLost = rename;
      g.remove->onClick = [this, id] {
        auto groups = proc_.mixer().groups;
        groups.erase(std::remove_if(groups.begin(), groups.end(), [id](const BusGroup& x) { return x.groupId == id; }),
                     groups.end());
        proc_.setSpeakerGroups(groups);
        // Later: the box holding this button goes in rebuild.
        juce::Component::SafePointer<SpeakerGroupsPanel> self(this);
        juce::MessageManager::callAsync([self] {
          if (self == nullptr) return;
          self->rebuild();
          if (self->onChanged) self->onChanged();
        });
      };
      for (int p = 1; p <= pairCount(); ++p) {
        auto t = std::make_unique<juce::ToggleButton>(outputTickText(proc_.mixer(), p));
        t->setTooltip(outputName(proc_.mixer(), p));
        t->setToggleState(std::find(bg.members.begin(), bg.members.end(), BusId{p}) != bg.members.end(),
                          juce::dontSendNotification);
        t->onClick = [this] { apply(); };
        holder_.addAndMakeVisible(*t);
        g.pairs.push_back(std::move(t));
      }
      for (juce::Component* c : {static_cast<juce::Component*>(g.name.get()), static_cast<juce::Component*>(g.title.get()),
                                 static_cast<juce::Component*>(g.method.get()), static_cast<juce::Component*>(g.remove.get())})
        holder_.addAndMakeVisible(*c);
      groups_.push_back(std::move(g));
    }
    const int rows = juce::jmin(kPanelRowsMax, juce::jmax(kRow, holderHeight()));
    // As wide as the ticks or the first line, whichever is wider: the name
    // field must not push Remove out of sight.
    grip_.setNaturalSize(std::max(kPerLine * kTick, kHeadLine) + 24 + 16, 12 + 2 * kRow + 4 + rows + kGap + kRow + 12);
    resized();
  }

  void apply() {
    std::vector<BusGroup> groups;
    for (const auto& g : groups_) {
      BusGroup bg;
      bg.groupId = g.id;
      for (const auto& old : proc_.mixer().groups)
        if (old.groupId == g.id) bg.name = old.name;
      const int m = g.method->getSelectedId();
      bg.algorithm = m == 2   ? AllocationAlgorithm::StaticChromatic
                     : m == 4 ? AllocationAlgorithm::StaticByRank
                              : AllocationAlgorithm::StaticOctaveCycled;
      for (size_t i = 0; i < g.pairs.size(); ++i)
        if (g.pairs[i]->getToggleState()) bg.members.push_back(BusId{static_cast<int>(i) + 1});
      // Outputs of the group that are away stay in it, for when they are
      // back. The last tick taken out silences the group, they go with it.
      for (const auto& old : proc_.mixer().groups)
        if (old.groupId == g.id) {
          const auto away = [&g](BusId m) { return m.value > static_cast<int>(g.pairs.size()); };
          const bool hadTicks = !std::all_of(old.members.begin(), old.members.end(), away);
          if (bg.members.empty() && hadTicks) break;
          std::copy_if(old.members.begin(), old.members.end(), std::back_inserter(bg.members), away);
        }
      groups.push_back(std::move(bg));
    }
    proc_.setSpeakerGroups(groups);
    if (onChanged) onChanged();
  }

  MasterpieceProcessor& proc_;
  juce::Label heading_, note_;
  juce::TextButton add_{TRANS("Add a speaker group")};
  juce::Viewport viewport_;
  juce::Component holder_;
  std::vector<Group> groups_;
  CalloutGrip grip_{*this};
};

// Device channels counted from 1, "1-2, 7-8" or "3, 4".
juce::String channelsText(const std::vector<int>& ch, bool mono) {
  juce::StringArray parts;
  for (size_t i = 0; i < ch.size(); ++i) {
    if (!mono && i + 1 < ch.size()) {
      parts.add(juce::String(ch[i] + 1) + (ch[i + 1] == ch[i] + 1 ? "-" : ", ") + juce::String(ch[i + 1] + 1));
      ++i;
    } else {
      parts.add(juce::String(ch[i] + 1));
    }
  }
  return parts.joinIntoString(", ");
}

// A destination box's items: the default, the outputs, then the speaker
// groups.
constexpr int kDestDefault = 900;
constexpr int kDestGroup = 1000;

juce::String destinationName(const MixerConfig& mixer, const std::variant<BusId, int>& dest) {
  if (const int* g = std::get_if<int>(&dest)) return groupName(mixer, *g);
  return outputName(mixer, std::get<BusId>(dest).value);
}

// compact: the short words a strip's narrow box can show.
void fillDestinationBox(juce::ComboBox& box, const MixerConfig& mixer, bool withDefault, bool compact = false) {
  box.clear(juce::dontSendNotification);
  if (withDefault)
    box.addItem(compact ? TRANS("Default")
                        : TRANS("The default: %1").replace("%1", destinationName(mixer, mixer.defaultDest)),
                kDestDefault);
  const int outputs = juce::jmax(1, static_cast<int>(mixer.buses.size()));
  for (int i = 1; i <= outputs; ++i) box.addItem(outputName(mixer, i), i);
  if (mixer.groups.empty()) return;
  box.addSectionHeading(TRANS("Speaker groups"));
  for (const auto& g : mixer.groups)
    box.addItem(groupName(mixer, g.groupId, compact), kDestGroup + g.groupId);
}

int destinationItemOf(const std::variant<BusId, int>& dest) {
  if (const int* g = std::get_if<int>(&dest)) return kDestGroup + *g;
  return juce::jmax(1, std::get<BusId>(dest).value);
}

// One row per output: its name, stereo or mono, its device channels and
// the outputs it also plays into. The output picked shows its channels and
// the other outputs as boxes to tick, under the list.
class OutputsPanel final : public juce::Component {
public:
  OutputsPanel(MasterpieceProcessor& p, std::function<void()> changed)
      : onChanged(std::move(changed)), proc_(p) {
    addAndMakeVisible(note_);
    styleLabel(note_, TRANS("Pick an output, then tick its device channels and the outputs it also plays into. "
                            "Stereo takes the channels two at a time: the first two are the output, the rest copies."));
    note_.setColour(juce::Label::textColourId, juce::Colours::grey);
    note_.setMinimumHorizontalScale(1.0f);
    addAndMakeVisible(allStereo_);
    allStereo_.onClick = [this] { layOut(false); };
    addAndMakeVisible(allMono_);
    allMono_.onClick = [this] { layOut(true); };
    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(&holder_, false);
    viewport_.setScrollBarsShown(true, false);
    viewport_.setScrollBarThickness(CalloutGrip::kScrollBar);
    addAndMakeVisible(channelsHeading_);
    addAndMakeVisible(sendsHeading_);
    for (auto* h : {&channelsHeading_, &sendsHeading_}) h->setFont(juce::Font(juce::FontOptions(13.0f, juce::Font::bold)));

    for (const auto& b : proc_.mixer().buses) {
      Row row;
      row.busId = b.id.value;
      row.pick = std::make_unique<juce::ToggleButton>(TRANS("Output %1").replace("%1", juce::String(b.id.value)));
      row.pick->setRadioGroupId(1);
      row.pick->setClickingTogglesState(true);
      const int id = b.id.value;
      row.pick->onClick = [this, id] {
        if (selected_ != id) pick(id);
      };
      row.name = std::make_unique<juce::TextEditor>();
      row.name->setText(juce::String::fromUTF8(b.name.c_str()), false);
      row.name->setTextToShowWhenEmpty(TRANS("Name, for example: Gallery left"), juce::Colours::grey);
      row.name->setTooltip(TRANS("The output's name, on its strip and in every list"));
      auto* text = row.name.get();
      auto rename = [this, id, text] {
        proc_.setOutputName(id, text->getText().trim().toStdString());
        showSummaries();
        if (onChanged) onChanged();
      };
      row.name->onReturnKey = rename;
      row.name->onFocusLost = rename;
      row.mode = std::make_unique<juce::ComboBox>();
      row.mode->addItem(TRANS("Stereo"), 1);
      row.mode->addItem(TRANS("Mono"), 2);
      row.mode->setSelectedId(b.mono ? 2 : 1, juce::dontSendNotification);
      auto* mode = row.mode.get();
      row.mode->onChange = [this, id, mode] {
        if (const MixerBus* bus = busOf(id)) proc_.setPairLayout(id, mode->getSelectedId() == 2, bus->deviceChannels);
        showSummaries();
        if (onChanged) onChanged();
      };
      row.summary = std::make_unique<juce::Label>();
      styleLabel(*row.summary, "");
      row.summary->setColour(juce::Label::textColourId, juce::Colours::grey);
      for (juce::Component* c : {static_cast<juce::Component*>(row.pick.get()), static_cast<juce::Component*>(row.name.get()),
                                 static_cast<juce::Component*>(row.mode.get()),
                                 static_cast<juce::Component*>(row.summary.get())})
        holder_.addAndMakeVisible(*c);
      rows_.push_back(std::move(row));
    }

    // Every channel the device gives, and every one in use.
    channelCount_ = juce::jmax(2, proc_.getTotalNumOutputChannels());
    for (const auto& b : proc_.mixer().buses)
      for (int ch : b.deviceChannels) channelCount_ = juce::jmax(channelCount_, ch + 1);
    channelCount_ = juce::jmin(channelCount_, MasterpieceProcessor::kMaxOutputChannels);
    for (int ch = 0; ch < channelCount_; ++ch) {
      auto t = std::make_unique<juce::ToggleButton>(juce::String(ch + 1));
      t->setTooltip(TRANS("Device channel %1").replace("%1", juce::String(ch + 1)));
      t->onClick = [this] { applyChannels(); };
      addAndMakeVisible(*t);
      channels_.push_back(std::move(t));
    }
    for (const auto& b : proc_.mixer().buses) {
      auto t = std::make_unique<juce::ToggleButton>(outputName(proc_.mixer(), b.id.value));
      t->onClick = [this] { applySends(); };
      addAndMakeVisible(*t);
      sends_.push_back(std::move(t));
      // The send's own level, set apart from both outputs' faders (#1023).
      auto level = std::make_unique<juce::Slider>(juce::Slider::LinearBar, juce::Slider::TextBoxLeft);
      level->setRange(MasterpieceProcessor::kSendFloorDb, MasterpieceProcessor::kSendTopDb, 0.5);
      level->setDoubleClickReturnValue(true, 0.0);
      level->textFromValueFunction = [](double v) {
        return v <= MasterpieceProcessor::kSendFloorDb ? juce::String("-inf dB") : juce::String(v, 1) + " dB";
      };
      level->valueFromTextFunction = [](const juce::String& text) {
        return text.retainCharacters("-+.0123456789").getDoubleValue();
      };
      level->setTooltip(TRANS("The level it plays into this output at, in dB; a double-click sets 0 dB"));
      const int target = b.id.value;
      auto* slider = level.get();
      level->onValueChange = [this, target, slider] {
        proc_.setOutputSendLevel(selected_, target, static_cast<float>(slider->getValue()));
        if (onChanged) onChanged();
      };
      addAndMakeVisible(*level);
      sendLevels_.push_back(std::move(level));
    }

    const int list = juce::jmin(kListMax, static_cast<int>(rows_.size()) * (kRow + 4));
    grip_.setNaturalSize(kWidth, 12 + 2 * kRow + 4 + list + kGap + kRow + kGap + kRow + linesOf(channelCount_, kChannelsPerLine) * kRow +
                        kGap + kRow + linesOf(static_cast<int>(sends_.size()), kSendsPerLine) * kRow + 12);
    pick(rows_.empty() ? 0 : rows_.front().busId);
  }

  void resized() override {
    grip_.placed();
    auto r = getLocalBounds().reduced(12, 6);
    note_.setBounds(r.removeFromTop(2 * kRow));
    r.removeFromTop(4);
    // From the bottom: the sends, the channels, the buttons.
    const auto grid = [&r](std::vector<std::unique_ptr<juce::ToggleButton>>& ticks, int perLine, juce::Label& heading) {
      const int lines = linesOf(static_cast<int>(ticks.size()), perLine);
      auto area = r.removeFromBottom(kRow + lines * kRow);
      r.removeFromBottom(kGap);
      heading.setBounds(area.removeFromTop(kRow));
      const int w = area.getWidth() / perLine;
      for (size_t i = 0; i < ticks.size(); ++i)
        ticks[i]->setBounds(area.getX() + static_cast<int>(i) % perLine * w,
                            area.getY() + static_cast<int>(i) / perLine * kRow, w, kRow);
    };
    grid(sends_, kSendsPerLine, sendsHeading_);
    // Each send's level at the right of its box.
    for (size_t i = 0; i < sends_.size() && i < sendLevels_.size(); ++i) {
      auto cell = sends_[i]->getBounds();
      sendLevels_[i]->setBounds(cell.removeFromRight(kSendLevelW).reduced(2, 3));
      sends_[i]->setBounds(cell);
    }
    grid(channels_, kChannelsPerLine, channelsHeading_);
    auto buttons = r.removeFromBottom(kRow);
    allStereo_.setBounds(buttons.removeFromLeft(200).reduced(0, 1));
    buttons.removeFromLeft(kGap);
    allMono_.setBounds(buttons.removeFromLeft(200).reduced(0, 1));
    r.removeFromBottom(kGap);
    viewport_.setBounds(r);
    const int h = static_cast<int>(rows_.size()) * (kRow + 4);
    const int w = r.getWidth() - (h > r.getHeight() ? viewport_.getScrollBarThickness() : 0);
    holder_.setSize(w, h);
    int y = 0;
    for (auto& row : rows_) {
      auto line = juce::Rectangle<int>(0, y, w, kRow);
      row.pick->setBounds(line.removeFromLeft(100));
      const int example = textWidth(row.name->getFont(), row.name->getTextToShowWhenEmpty()) + 12;
      row.name->setBounds(line.removeFromLeft(juce::jlimit(190, juce::jmax(190, w * 2 / 5), example)).reduced(0, 1));
      line.removeFromLeft(kGap);
      row.mode->setBounds(line.removeFromLeft(90).reduced(0, 1));
      line.removeFromLeft(kGap);
      row.summary->setBounds(line);
      y += kRow + 4;
    }
  }

  std::function<void()> onChanged;

private:
  static constexpr int kWidth = 680;
  static constexpr int kListMax = 230;
  static constexpr int kChannelsPerLine = 16;
  static constexpr int kSendsPerLine = 4;
  static constexpr int kSendLevelW = 66;
  static int linesOf(int n, int perLine) { return juce::jmax(1, (n + perLine - 1) / perLine); }

  const MixerBus* busOf(int id) const {
    for (const auto& b : proc_.mixer().buses)
      if (b.id.value == id) return &b;
    return nullptr;
  }

  void pick(int id) {
    selected_ = id;
    const MixerBus* bus = busOf(id);
    for (auto& row : rows_) row.pick->setToggleState(row.busId == id, juce::dontSendNotification);
    const auto name = outputName(proc_.mixer(), id);
    channelsHeading_.setText(TRANS("%1 plays on the device channels").replace("%1", name), juce::dontSendNotification);
    sendsHeading_.setText(TRANS("%1 also plays into").replace("%1", name), juce::dontSendNotification);
    for (int ch = 0; ch < static_cast<int>(channels_.size()); ++ch)
      channels_[static_cast<size_t>(ch)]->setToggleState(
          bus != nullptr && std::find(bus->deviceChannels.begin(), bus->deviceChannels.end(), ch) != bus->deviceChannels.end(),
          juce::dontSendNotification);
    const auto& buses = proc_.mixer().buses;
    for (size_t i = 0; i < sends_.size() && i < buses.size(); ++i) {
      const int other = buses[i].id.value;
      // An output that already plays into this one, itself or through
      // others, takes no send back: it would close a loop (#1245).
      const bool loops = other != id && proc_.mixer().reaches(other, id);
      sends_[i]->setEnabled(other != id && !loops);
      sends_[i]->setTooltip(loops ? TRANS("%1 already plays into %2: a send back would make a loop")
                                        .replace("%1", outputName(proc_.mixer(), other))
                                        .replace("%2", name)
                                  : juce::String());
      sends_[i]->setToggleState(bus != nullptr && std::find(bus->sends.begin(), bus->sends.end(), other) != bus->sends.end(),
                                juce::dontSendNotification);
    }
    showSendLevels();
    showSummaries();
  }

  // A level for each output ticked, at the level the send has.
  void showSendLevels() {
    const MixerBus* bus = busOf(selected_);
    for (size_t i = 0; i < sends_.size() && i < sendLevels_.size(); ++i) {
      const bool on = sends_[i]->getToggleState() && sends_[i]->isEnabled();
      const int other = i < proc_.mixer().buses.size() ? proc_.mixer().buses[i].id.value : 0;
      sendLevels_[i]->setEnabled(on);
      sendLevels_[i]->setValue(bus != nullptr ? bus->sendLevelDb(other) : 0.0, juce::dontSendNotification);
      sendLevels_[i]->setAlpha(on ? 1.0f : 0.35f);
    }
  }

  void applyChannels() {
    const MixerBus* bus = busOf(selected_);
    if (bus == nullptr) return;
    std::vector<int> ch;
    for (int i = 0; i < static_cast<int>(channels_.size()); ++i)
      if (channels_[static_cast<size_t>(i)]->getToggleState()) ch.push_back(i);
    // A channel past the device's ticks stays as it was.
    for (int c : bus->deviceChannels)
      if (c >= static_cast<int>(channels_.size())) ch.push_back(c);
    proc_.setPairLayout(selected_, bus->mono, ch);
    showSummaries();
    if (onChanged) onChanged();
  }

  void applySends() {
    std::vector<int> sends;
    const auto& buses = proc_.mixer().buses;
    for (size_t i = 0; i < sends_.size() && i < buses.size(); ++i)
      if (sends_[i]->getToggleState() && buses[i].id.value != selected_) sends.push_back(buses[i].id.value);
    proc_.setOutputSends(selected_, sends);
    showSendLevels();
    showSummaries();
    if (onChanged) onChanged();
  }

  // Each row says its channels and where it also plays; the send boxes take
  // the outputs' names.
  void showSummaries() {
    for (auto& row : rows_) {
      const MixerBus* bus = busOf(row.busId);
      if (bus == nullptr) continue;
      // A send to an output that was removed waits for it, unheard.
      juce::StringArray into;
      for (int s : bus->sends)
        if (busOf(s) != nullptr) into.add(outputName(proc_.mixer(), s));
      // With no channel ticked it is heard through those outputs alone, or
      // where there are none on the first two channels.
      juce::String text = !bus->deviceChannels.empty() ? channelsText(bus->deviceChannels, bus->mono)
                          : into.isEmpty()             ? channelsText({0, 1}, false)
                                                       : TRANS("no channel");
      if (!into.isEmpty()) text += "  " + TRANS("into %1").replace("%1", into.joinIntoString(", "));
      row.summary->setText(text, juce::dontSendNotification);
    }
    const auto& buses = proc_.mixer().buses;
    for (size_t i = 0; i < sends_.size() && i < buses.size(); ++i)
      sends_[i]->setButtonText(outputName(proc_.mixer(), buses[i].id.value));
  }

  // Every output in turn from channel 1: two channels each in stereo, one in
  // mono, without copies.
  void layOut(bool mono) {
    int next = 0;
    for (auto& row : rows_) {
      std::vector<int> ch{next};
      if (!mono) ch.push_back(next + 1);
      next += mono ? 1 : 2;
      proc_.setPairLayout(row.busId, mono, ch);
      row.mode->setSelectedId(mono ? 2 : 1, juce::dontSendNotification);
    }
    pick(selected_);
    if (onChanged) onChanged();
  }

  struct Row {
    int busId = 0;
    std::unique_ptr<juce::ToggleButton> pick;
    std::unique_ptr<juce::TextEditor> name;
    std::unique_ptr<juce::ComboBox> mode;
    std::unique_ptr<juce::Label> summary;
  };
  MasterpieceProcessor& proc_;
  juce::Label note_, channelsHeading_, sendsHeading_;
  juce::TextButton allStereo_{TRANS("All stereo, in order")};
  juce::TextButton allMono_{TRANS("All mono, in order")};
  juce::Viewport viewport_;
  juce::Component holder_;
  std::vector<Row> rows_;
  std::vector<std::unique_ptr<juce::ToggleButton>> channels_, sends_;
  std::vector<std::unique_ptr<juce::Slider>> sendLevels_;
  int channelCount_ = 2;
  int selected_ = 0;
  CalloutGrip grip_{*this};
};

// The ranks, each with a box to tick and where it plays. The ticked ranks go
// to one destination in one move. A division and a text narrow the list.
class RankRoutingPanel final : public juce::Component {
public:
  RankRoutingPanel(MasterpieceProcessor& p, std::function<void()> changed)
      : onChanged(std::move(changed)), proc_(p) {
    addAndMakeVisible(heading_);
    styleLabel(heading_, TRANS("Rank routing"));
    addAndMakeVisible(note_);
    styleLabel(note_, TRANS("A rank with no route of its own plays through the default destination."));
    note_.setColour(juce::Label::textColourId, juce::Colours::grey);

    const auto& model = proc_.organModel();
    std::vector<Id> divisions;
    for (const auto& [id, d] : model.divisions) divisions.push_back(id);
    std::sort(divisions.begin(), divisions.end());
    std::map<int, juce::String> divisionName;
    for (Id id : divisions) {
      const auto& d = model.divisions.at(id);
      divisionName[proc_.liveDivisionIndexOf(id)] = d.name.empty() ? juce::String(static_cast<int>(id)) : juce::String(d.name);
    }
    const auto perspectiveOfRank = perspectiveByRank(model);
    const auto noises = noiseRanks(model);
    for (const auto& [id, rank] : model.ranks) {
      Row row;
      row.rankId = id;
      row.noise = noises.count(id) != 0;
      row.division = proc_.liveDivisionOfRank(proc_.liveRankIndexOf(id));
      if (const auto p = perspectiveOfRank.find(id); p != perspectiveOfRank.end()) row.perspective = p->second;
      row.tick = std::make_unique<juce::ToggleButton>(rankTitle(model, id));
      row.tick->setTooltip(TRANS("Rank %1").replace("%1", juce::String(static_cast<int>(id))));
      row.divisionLabel = std::make_unique<juce::Label>();
      const auto name = divisionName.find(row.division);
      styleLabel(*row.divisionLabel, name != divisionName.end() ? name->second : TRANS("Other"));
      row.divisionLabel->setColour(juce::Label::textColourId, juce::Colours::grey);
      row.dest = std::make_unique<juce::Label>();
      styleLabel(*row.dest, "");
      for (juce::Component* c : {static_cast<juce::Component*>(row.tick.get()),
                                 static_cast<juce::Component*>(row.divisionLabel.get()),
                                 static_cast<juce::Component*>(row.dest.get())})
        holder_.addAndMakeVisible(*c);
      rows_.push_back(std::move(row));
    }
    std::stable_sort(rows_.begin(), rows_.end(), [](const Row& a, const Row& b) {
      const int da = a.division < 0 ? std::numeric_limits<int>::max() : a.division;
      const int db = b.division < 0 ? std::numeric_limits<int>::max() : b.division;
      return da != db ? da < db : a.rankId < b.rankId;
    });

    addAndMakeVisible(division_);
    division_.addItem(TRANS("Every division"), 1);
    // The stop clicks, the blower and the noises of the keys stand in any
    // division or in none: together here, for a speaker of their own.
    if (!noises.empty()) division_.addItem(TRANS("Noises"), kNoisesItem);
    // A perspective in every division, and in each one (#1341): a surround
    // organ's rear in the Swell goes to its speakers in one move.
    std::set<std::string> perspectives;
    for (const auto& row : rows_)
      if (!row.perspective.empty()) perspectives.insert(row.perspective);
    const auto addCombination = [this](int division, const std::string& perspective, const juce::String& text) {
      if (!std::any_of(rows_.begin(), rows_.end(), [&](const Row& r) {
            return r.perspective == perspective && (division < 0 || r.division == division);
          }))
        return;
      combinations_.emplace_back(division, perspective);
      division_.addItem(text, kCombinationItem + static_cast<int>(combinations_.size()) - 1);
    };
    for (const auto& p : perspectives)
      addCombination(-1, p, TRANS("Every division") + ", " + juce::String::fromUTF8(p.c_str()));
    for (const auto& [index, name] : divisionName) {
      if (!std::any_of(rows_.begin(), rows_.end(), [i = index](const Row& r) { return r.division == i; })) continue;
      division_.addItem(name, kDivisionItem + index);
      for (const auto& p : perspectives) addCombination(index, p, name + ", " + juce::String::fromUTF8(p.c_str()));
    }
    division_.setSelectedId(1, juce::dontSendNotification);
    division_.onChange = [this] { resized(); };
    buildMatrix(divisionName);
    for (auto& row : rows_) {
      row.tick->onClick = [this] { refreshMatrix(); };
      row.tick->addMouseListener(this, false);
    }
    addAndMakeVisible(filter_);
    filter_.setTextToShowWhenEmpty(TRANS("Filter, for example: Rear, tremmed"), juce::Colours::grey);
    filter_.onTextChange = [this] { resized(); };
    addAndMakeVisible(tickShown_);
    tickShown_.onClick = [this] {
      for (auto& row : rows_)
        if (shown(row)) row.tick->setToggleState(true, juce::dontSendNotification);
      refreshMatrix();
    };
    addAndMakeVisible(untick_);
    untick_.onClick = [this] {
      for (auto& row : rows_) row.tick->setToggleState(false, juce::dontSendNotification);
      refreshMatrix();
    };
    addAndMakeVisible(sendTo_);
    sendTo_.setTextWhenNothingSelected(TRANS("Send selected ranks to..."));
    sendTo_.setTitle(TRANS("Send selected ranks to..."));  // a screen reader's name for it
    sendTo_.onChange = [this] { send(sendTo_.getSelectedId()); };
    addAndMakeVisible(mixTo_);
    mixTo_.setTitle(TRANS("Add selected ranks to mix..."));
    mixTo_.setTooltip(TRANS("A mix is a set of ranks with a fader of its own on the mixer"));
    mixTo_.onChange = [this] { putInMix(mixTo_.getSelectedId()); };
    addAndMakeVisible(viewport_);
    viewport_.setViewedComponent(&holder_, false);
    viewport_.setScrollBarsShown(true, false);
    viewport_.setScrollBarThickness(CalloutGrip::kScrollBar);
    showDestinations();
    // The size the player gave it last time, kept between openings (#1723).
    grip_.setExtra(savedCalloutExtra("rank-routing"));
    grip_.setNaturalSize(660, 590);
  }
  ~RankRoutingPanel() override { saveCalloutExtra("rank-routing", grip_.extra()); }

  // A solid ground: the call-out's own is see-through, and the windows
  // behind showed between the rows (JPIL04, #1722).
  void paint(juce::Graphics& g) override {
    // As a page of Organ settings, the pages' own ground.
    if (getProperties().contains(CalloutGrip::kPage)) {
      g.fillAll(tone(juce::Colour(0xff1b1e24)));
      return;
    }
    g.setColour(getLookAndFeel().findColour(juce::ResizableWindow::backgroundColourId));
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
  }

  void resized() override {
    grip_.placed();
    auto r = getLocalBounds().reduced(12, 6);
    heading_.setBounds(r.removeFromTop(kRow));
    note_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(4);
    auto line = r.removeFromTop(kRow);
    division_.setBounds(line.removeFromLeft(200).reduced(0, 1));
    line.removeFromLeft(kGap);
    filter_.setBounds(line.reduced(0, 1));
    r.removeFromTop(4);
    if (matrix_.useful()) {
      // The grid: a column of division names, a column for each position.
      const int cols = static_cast<int>(matrix_.perspectives.size());
      const int colW = std::min(110, (r.getWidth() - kMatrixNameW) / std::max(1, cols));
      auto head = r.removeFromTop(kRow);
      head.removeFromLeft(kMatrixNameW);
      for (auto& l : matrixColumns_) l->setBounds(head.removeFromLeft(colW));
      for (size_t d = 0; d < matrix_.divisions.size(); ++d) {
        auto line2 = r.removeFromTop(kRow);
        matrixRows_[d]->setBounds(line2.removeFromLeft(kMatrixNameW));
        for (auto& c : cells_)
          if (c.row == d) c.box->setBounds(line2.getX() + c.column * colW, line2.getY(), colW, kRow);
      }
      r.removeFromTop(4);
    }
    auto boxes = r.removeFromBottom(kRow);
    sendTo_.setBounds(boxes.removeFromLeft((boxes.getWidth() - kGap) / 2).reduced(0, 1));
    boxes.removeFromLeft(kGap);
    mixTo_.setBounds(boxes.reduced(0, 1));
    r.removeFromBottom(4);
    auto buttons = r.removeFromBottom(kRow);
    tickShown_.setBounds(buttons.removeFromLeft(roomFor(tickShown_, 170, kRow - 2)).reduced(0, 1));
    buttons.removeFromLeft(6);
    untick_.setBounds(buttons.removeFromLeft(roomFor(untick_, 110, kRow - 2)).reduced(0, 1));
    r.removeFromBottom(kGap);
    viewport_.setBounds(r);
    int count = 0;
    for (auto& row : rows_) count += shown(row) ? 1 : 0;
    const int h = count * (kRow + 2);
    const int w = r.getWidth() - (h > r.getHeight() ? viewport_.getScrollBarThickness() : 0);
    holder_.setSize(w, h);
    int y = 0;
    for (auto& row : rows_) {
      const bool on = shown(row);
      for (juce::Component* c : {static_cast<juce::Component*>(row.tick.get()),
                                 static_cast<juce::Component*>(row.divisionLabel.get()),
                                 static_cast<juce::Component*>(row.dest.get())})
        c->setVisible(on);
      if (!on) continue;
      auto at = juce::Rectangle<int>(0, y, w, kRow);
      row.tick->setBounds(at.removeFromLeft(w / 2));
      row.divisionLabel->setBounds(at.removeFromLeft(110));
      row.dest->setBounds(at);
      y += kRow + 2;
    }
  }

  std::function<void()> onChanged;

  // Ticked ranks in the routing panel, for the test.
  std::vector<Id> tickedForTest() const {
    std::vector<Id> out;
    for (const auto& row : rows_)
      if (row.tick->getToggleState()) out.push_back(row.rankId);
    return out;
  }

private:
  // The grid of divisions and mic positions (#1387): a cell ticks or unticks
  // its ranks, and shows ticked while all of them are.
  void buildMatrix(const std::map<int, juce::String>& divisionName) {
    std::vector<RankMatrixRow> in;
    for (const auto& row : rows_) in.push_back({row.rankId, row.division, row.perspective});
    matrix_ = rankMatrix(std::move(in));
    if (!matrix_.useful()) return;
    for (const auto& p : matrix_.perspectives) {
      auto l = std::make_unique<juce::Label>();
      auto text = juce::String::fromUTF8(p.c_str());
      styleLabel(*l, text.substring(0, 1).toUpperCase() + text.substring(1));
      l->setColour(juce::Label::textColourId, juce::Colours::grey);
      addAndMakeVisible(*l);
      matrixColumns_.push_back(std::move(l));
    }
    for (size_t d = 0; d < matrix_.divisions.size(); ++d) {
      const int division = matrix_.divisions[d];
      auto l = std::make_unique<juce::Label>();
      const auto name = divisionName.find(division);
      styleLabel(*l, name != divisionName.end() ? name->second : TRANS("Other"));
      addAndMakeVisible(*l);
      matrixRows_.push_back(std::move(l));
      for (size_t c = 0; c < matrix_.perspectives.size(); ++c) {
        const auto ranks = matrix_.ranks(division, matrix_.perspectives[c]);
        if (ranks.empty()) continue;
        Cell cell;
        cell.row = d;
        cell.column = static_cast<int>(c);
        cell.ranks = ranks;
        cell.box = std::make_unique<juce::ToggleButton>(juce::String(static_cast<int>(ranks.size())));
        cell.box->setTooltip(TRANS("Select or deselect the %1 ranks of this division and position")
                                 .replace("%1", juce::String(static_cast<int>(ranks.size()))));
        auto* box = cell.box.get();
        cell.box->onClick = [this, box, ranks] {
          for (auto& row : rows_)
            if (std::find(ranks.begin(), ranks.end(), row.rankId) != ranks.end())
              row.tick->setToggleState(box->getToggleState(), juce::dontSendNotification);
          refreshMatrix();
        };
        addAndMakeVisible(*cell.box);
        cells_.push_back(std::move(cell));
      }
    }
  }

  void refreshMatrix() {
    for (auto& c : cells_) {
      bool all = true;
      for (const auto& row : rows_)
        if (std::find(c.ranks.begin(), c.ranks.end(), row.rankId) != c.ranks.end() && !row.tick->getToggleState())
          all = false;
      c.box->setToggleState(all, juce::dontSendNotification);
    }
  }

  // A rank's right-click: every mic position of its stop in one click.
  void mouseDown(const juce::MouseEvent& e) override {
    if (!e.mods.isPopupMenu()) return;
    for (const auto& row : rows_) {
      if (row.tick.get() != e.eventComponent) continue;
      const Id rank = row.rankId;
      juce::PopupMenu menu;
      menu.addItem(TRANS("Select whole stop"), [this, rank] { tickStop(rank, true); });
      menu.addItem(TRANS("Deselect whole stop"), [this, rank] { tickStop(rank, false); });
      showMenu(menu, juce::PopupMenu::Options().withTargetComponent(row.tick.get()));
      return;
    }
  }

public:
  void tickStop(Id rank, bool on) {
    const auto ranks = stopSiblings(proc_.organModel(), rank);
    for (auto& row : rows_)
      if (std::find(ranks.begin(), ranks.end(), row.rankId) != ranks.end())
        row.tick->setToggleState(on, juce::dontSendNotification);
    refreshMatrix();
  }
  // The grid's cell of a division and position, for the test: null when none.
  juce::ToggleButton* cellForTest(int division, const std::string& perspective) {
    for (auto& c : cells_)
      if (matrix_.divisions[c.row] == division && matrix_.perspectives[static_cast<size_t>(c.column)] == perspective)
        return c.box.get();
    return nullptr;
  }

private:
  static constexpr int kMatrixNameW = 140;
  struct Cell {
    size_t row = 0;
    int column = 0;
    std::vector<Id> ranks;
    std::unique_ptr<juce::ToggleButton> box;
  };
  RankMatrix matrix_;
  std::vector<std::unique_ptr<juce::Label>> matrixColumns_, matrixRows_;
  std::vector<Cell> cells_;

  static constexpr int kNoisesItem = 2, kDivisionItem = 100;
  // A division and a perspective, or every division (-1) and a perspective.
  static constexpr int kCombinationItem = 100000;
  std::vector<std::pair<int, std::string>> combinations_;
  static constexpr int kNewMix = 1, kNoMix = 2, kMixItem = 100;
  struct Row {
    Id rankId = 0;
    int division = -1;
    bool noise = false;
    std::string perspective;  // empty when the organ has none
    std::unique_ptr<juce::ToggleButton> tick;
    std::unique_ptr<juce::Label> divisionLabel, dest;
  };

  bool shown(const Row& row) const {
    const int d = division_.getSelectedId();
    if (d >= kCombinationItem) {
      const auto& [division, perspective] = combinations_[static_cast<size_t>(d - kCombinationItem)];
      if (row.perspective != perspective || (division >= 0 && row.division != division)) return false;
    } else if (d == kNoisesItem ? !row.noise : d >= kDivisionItem && row.division != d - kDivisionItem) {
      return false;
    }
    const auto text = filter_.getText().trim();
    return text.isEmpty() || row.tick->getButtonText().containsIgnoreCase(text) ||
           row.divisionLabel->getText().containsIgnoreCase(text);
  }

  void showDestinations() {
    const auto& mixer = proc_.mixer();
    const auto mixes = proc_.rankMixes();
    for (auto& row : rows_) {
      const auto* const routed = mixer.routeOf(row.rankId);
      juce::String text = routed != nullptr
                              ? destinationName(mixer, routed->perspectives[0].dest)
                              : TRANS("The default: %1").replace("%1", destinationName(mixer, mixer.defaultDest));
      for (const auto& m : mixes)
        if (std::find(m.ranks.begin(), m.ranks.end(), row.rankId) != m.ranks.end())
          text += ", " + mixName(m);
      row.dest->setText(text, juce::dontSendNotification);
      row.dest->setColour(juce::Label::textColourId,
                          routed != nullptr ? juce::Colours::white : juce::Colours::grey);
    }
    fillDestinationBox(sendTo_, mixer, true);
    sendTo_.setSelectedId(0, juce::dontSendNotification);
    mixTo_.clear(juce::dontSendNotification);
    mixTo_.setTextWhenNothingSelected(TRANS("Add selected ranks to mix..."));
    mixTo_.addItem(TRANS("New mix"), kNewMix);
    mixTo_.setItemEnabled(kNewMix, static_cast<int>(mixes.size()) < LiveLevels::kMaxMixes);
    for (const auto& m : mixes) mixTo_.addItem(mixName(m), kMixItem + m.id);
    mixTo_.addItem(TRANS("No mix"), kNoMix);
  }

  static juce::String mixName(const MasterpieceProcessor::RankMix& m) {
    const auto name = juce::String::fromUTF8(m.name.c_str());
    return name.isEmpty() ? TRANS("Mix %1").replace("%1", juce::String(m.id)) : name;
  }

  // A rank is in one mix at most: the ticked ranks leave the others.
  void putInMix(int item) {
    if (item <= 0) return;
    std::vector<Id> ticked;
    for (auto& row : rows_)
      if (row.tick->getToggleState()) ticked.push_back(row.rankId);
    auto mixes = proc_.rankMixes();
    int target = item >= kMixItem ? item - kMixItem : 0;
    if (item == kNewMix) {
      target = 1;
      while (target <= LiveLevels::kMaxMixes &&
             std::any_of(mixes.begin(), mixes.end(), [target](const auto& m) { return m.id == target; }))
        ++target;
      if (target > LiveLevels::kMaxMixes) return;
      MasterpieceProcessor::RankMix m;
      m.id = target;
      m.name = TRANS("Mix %1").replace("%1", juce::String(target)).toStdString();
      mixes.push_back(std::move(m));
    }
    for (auto& m : mixes) {
      m.ranks.erase(std::remove_if(m.ranks.begin(), m.ranks.end(),
                                   [&ticked](Id r) { return std::find(ticked.begin(), ticked.end(), r) != ticked.end(); }),
                    m.ranks.end());
      if (m.id == target) m.ranks.insert(m.ranks.end(), ticked.begin(), ticked.end());
    }
    proc_.setRankMixes(mixes);
    juce::Component::SafePointer<RankRoutingPanel> self(this);
    juce::MessageManager::callAsync([self] {
      if (self == nullptr) return;
      self->showDestinations();
      if (self->onChanged) self->onChanged();
    });
  }

  void send(int item) {
    if (item <= 0) return;
    std::vector<Id> ticked;
    for (auto& row : rows_)
      if (row.tick->getToggleState()) ticked.push_back(row.rankId);
    if (item == kDestDefault) {
      proc_.followDefault(ticked);
    } else {
      std::vector<std::pair<Id, std::variant<BusId, int>>> routes;
      for (Id id : ticked) {
        if (item >= kDestGroup) routes.emplace_back(id, item - kDestGroup);
        else routes.emplace_back(id, BusId{item});
      }
      proc_.setRankRoutes(routes);
    }
    // Later: the box that asked is filled again.
    juce::Component::SafePointer<RankRoutingPanel> self(this);
    juce::MessageManager::callAsync([self] {
      if (self == nullptr) return;
      self->showDestinations();
      if (self->onChanged) self->onChanged();
    });
  }

  MasterpieceProcessor& proc_;
  juce::Label heading_, note_;
  juce::ComboBox division_;
  juce::TextEditor filter_;
  juce::TextButton tickShown_{TRANS("Select shown ranks")};
  juce::TextButton untick_{TRANS("Deselect all")};
  juce::ComboBox sendTo_;
  juce::ComboBox mixTo_;
  juce::Viewport viewport_;
  juce::Component holder_;
  std::vector<Row> rows_;
  CalloutGrip grip_{*this};
};
}  // namespace

std::unique_ptr<juce::Component> makeOutputEqPanel(MasterpieceProcessor& p, int busId) {
  return std::make_unique<OutputEqPanel>(p, busId);
}

std::unique_ptr<juce::Component> makeRankEqPanel(MasterpieceProcessor& p, std::vector<Id> ranks) {
  return std::make_unique<PipeEqPanel>(p, PipeEqPanel::Of::Ranks, std::move(ranks), std::function<void()>{});
}

std::unique_ptr<juce::Component> makeRankRoutingPanel(MasterpieceProcessor& p) {
  return std::make_unique<RankRoutingPanel>(p, [] {});
}

std::unique_ptr<juce::Component> makeDivisionEqPanel(MasterpieceProcessor& p) {
  return std::make_unique<DivisionEqPanel>(p);
}

std::unique_ptr<juce::Component> makeCrossoverPanel(MasterpieceProcessor& p) {
  return std::make_unique<CrossoverPanel>(p, [] {});
}

std::unique_ptr<juce::Component> makeSpeakerGroupsPanel(MasterpieceProcessor& p) {
  return std::make_unique<SpeakerGroupsPanel>(p, [] {});
}

std::unique_ptr<juce::Component> makeSpeakerChannelsPanel(MasterpieceProcessor& p) {
  return std::make_unique<OutputsPanel>(p, [] {});
}

// A mixer tab in a window of its own: the strips side by side, scrolling
// when they outgrow it. Closing it puts the tab back. It floats above the
// Organ settings window it comes from, which stays above the console: opened
// as an ordinary window, it went behind that one, out of sight (#1188).
class MixerPanel::StripWindow final : public juce::DocumentWindow, private juce::Timer {
public:
  StripWindow(const juce::String& title, std::function<void()> closed, std::function<void()> laidOut)
      : juce::DocumentWindow(title, juce::Colour(0xff15171c),
                             juce::DocumentWindow::closeButton | juce::DocumentWindow::minimiseButton),
        closed_(std::move(closed)),
        laidOut_(std::move(laidOut)) {
    setUsingNativeTitleBar(true);
    setResizable(true, false);
    view.setViewedComponent(&holder, false);
    view.setScrollBarsShown(false, true);
    setContentNonOwned(&view, false);
    // Above the others while this program is in front, as the console's
    // floating windows are; not above anyone else's.
    getProperties().set(kFollowsFront, true);
    if (kLiveOnTop) startTimer(250);
  }
  ~StripWindow() override { stopTimer(); }
  void timerCallback() override {
    const bool front = floatsNow();
    if (isVisible() && isAlwaysOnTop() != front) setAlwaysOnTop(front);
  }
  void closeButtonPressed() override {
    // After this call returns: closing takes this window away.
    juce::MessageManager::callAsync([fn = closed_] { fn(); });
  }
  void resized() override {
    juce::DocumentWindow::resized();
    if (laidOut_) laidOut_();
  }
  juce::Viewport view;
  juce::Component holder;

private:
  std::function<void()> closed_, laidOut_;
};

MixerPanel::Source MixerPanel::sourceOfKind(MidiTargetKind kind) {
  switch (kind) {
    case MidiTargetKind::DivisionLevel: return Source::Divisions;
    case MidiTargetKind::GroupLevel: return Source::Groups;
    case MidiTargetKind::MixLevel: return Source::Mixes;
    default: return Source::Outputs;
  }
}

juce::String MixerPanel::sourceName(Source s) const {
  switch (s) {
    case Source::Divisions: return TRANS("Divisions");
    case Source::Groups: return groupedByWindchest(proc_.organModel()) ? TRANS("Windchest groups") : TRANS("Perspectives");
    case Source::Mixes: return TRANS("Mixes");
    case Source::Outputs: break;
  }
  return part_ == Part::Outputs ? TRANS("Outputs") : TRANS("Master");
}

bool MixerPanel::isDetached(Source s) const { return stripWindows_[static_cast<size_t>(s)] != nullptr; }

juce::Component& MixerPanel::holderFor(Source s) {
  auto& w = stripWindows_[static_cast<size_t>(s)];
  return w != nullptr ? w->holder : busHolder_;
}

void MixerPanel::setDetached(Source s, bool on) {
  auto& w = stripWindows_[static_cast<size_t>(s)];
  if (on == (w != nullptr) || kMobile) return;
  if (on) {
    juce::Component::SafePointer<MixerPanel> self(this);
    w = std::make_unique<StripWindow>(
        juce::String(proc_.organModel().organName) + " - " + sourceName(s),
        [self, s] {
          if (self != nullptr) self->setDetached(s, false);
        },
        [self, s] {
          if (self == nullptr) return;
          if (auto& win = self->stripWindows_[static_cast<size_t>(s)]; win != nullptr)
            self->layOutStrips(s, win->view, win->holder);
        });
    for (auto& f : sourceFaders(s)) w->holder.addAndMakeVisible(*f.strip);
    // Wide enough for every strip up to most of the screen, as tall as the
    // tab shows them.
    const int stripW = ChannelStrip::widthFor(proc_.narrowStrips());
    const auto area = juce::Desktop::getInstance().getDisplays().getPrimaryDisplay() != nullptr
                          ? juce::Desktop::getInstance().getDisplays().getPrimaryDisplay()->userArea
                          : juce::Rectangle<int>(0, 0, 1280, 720);
    const int wide = juce::jlimit(2 * stripW, area.getWidth() * 9 / 10,
                                  juce::jmax(1, static_cast<int>(sourceFaders(s).size())) * stripW + 4);
    const int high = juce::jlimit(ChannelStrip::kMinHeight + 40, area.getHeight() * 9 / 10,
                                  juce::jmax(busViewport_.getHeight(), ChannelStrip::kMinHeight) + 40);
    w->centreWithSize(wide, high);
    keepOnScreen(*w);
    showFloating(*w, true, true);
  } else {
    for (auto& f : sourceFaders(s)) busHolder_.addChildComponent(*f.strip);
    w.reset();
  }
  fillSourceTabs();
  resized();
}

// The kinds with strips on this page: those with none, and those in a window
// of their own, are left out.
std::vector<MixerPanel::Source> MixerPanel::sectionsWithStrips() const {
  std::vector<Source> out;
  for (Source s : {Source::Divisions, Source::Groups, Source::Mixes, Source::Outputs})
    if (!sourceFaders(s).empty() && !isDetached(s)) out.push_back(s);
  return out;
}

namespace {
constexpr int kSectionGap = 14;    // between the kinds, side by side
constexpr int kSectionTitle = 18;  // a kind's title above its strips
}  // namespace

int MixerPanel::stripsWidth(const std::vector<Source>& sections) const {
  const int stripW = ChannelStrip::widthFor(proc_.narrowStrips());
  int w = 0;
  for (Source s : sections) {
    if (w > 0) w += kSectionGap;
    w += static_cast<int>(sourceFaders(s).size()) * stripW;
  }
  return w;
}

// Every kind side by side on the page, each under its title (#1188).
void MixerPanel::layOutAll() {
  const int stripW = ChannelStrip::widthFor(proc_.narrowStrips());
  const auto sections = sectionsWithStrips();
  const int h = juce::jmax(ChannelStrip::kMinHeight + kSectionTitle, busViewport_.getHeight());
  busHolder_.setSize(juce::jmax(1, stripsWidth(sections)), h);
  int x = 0;
  for (Source s : sections) {
    auto& faders = sourceFaders(s);
    const int w = static_cast<int>(faders.size()) * stripW;
    auto& title = sectionTitles_[static_cast<size_t>(s)];
    title.setText(sourceName(s), juce::dontSendNotification);
    title.setBounds(x, 0, w, kSectionTitle);
    title.setVisible(true);
    int at = x;
    for (auto& f : faders) {
      f.strip->setBounds(at, kSectionTitle, stripW, h - kSectionTitle);
      at += stripW;
    }
    x += w + kSectionGap;
  }
}

void MixerPanel::layOutStrips(Source s, juce::Viewport& view, juce::Component& holder) {
  const int stripW = ChannelStrip::widthFor(proc_.narrowStrips());
  auto& faders = sourceFaders(s);
  const int needed = static_cast<int>(faders.size()) * stripW;
  const int h = juce::jmax(ChannelStrip::kMinHeight,
                           view.getHeight() - (needed > view.getWidth() ? view.getScrollBarThickness() : 0));
  holder.setSize(juce::jmax(needed, 1), h);
  int x = 0;
  for (auto& f : faders) {
    f.strip->setBounds(x, 0, stripW, h);
    x += stripW;
  }
}

MixerPanel::MixerPanel(MasterpieceProcessor& p, Part part) : proc_(p), part_(part) {
  shownSource_ = part_ == Part::Outputs ? Source::Outputs : Source::Divisions;
  addAndMakeVisible(busesLabel_);
  styleLabel(busesLabel_, TRANS("Outputs"));
  addAndMakeVisible(busCount_);
  for (int i = 1; i <= MasterpieceProcessor::kMaxOutputs; ++i)
    busCount_.addItem(i == 1 ? TRANS("1 output") : TRANS("%1 outputs").replace("%1", juce::String(i)), i);
  busCount_.setSelectedId(juce::jmax(1, proc_.mixBusCount()),
                          juce::dontSendNotification);
  busCount_.onChange = [this] { setBusCount(busCount_.getSelectedId()); };
  addAndMakeVisible(defaultLabel_);
  styleLabel(defaultLabel_, TRANS("Ranks play through"));
  defaultLabel_.setJustificationType(juce::Justification::centredRight);
  addAndMakeVisible(defaultDest_);
  defaultDest_.setTooltip(TRANS("Every rank without a route of its own plays here, on every organ"));
  defaultDest_.onChange = [this] {
    const int item = defaultDest_.getSelectedId();
    if (item <= 0) return;
    if (item > kGroupItem) proc_.setDefaultDestination(item - kGroupItem);
    else proc_.setDefaultDestination(BusId{item});
    outputsChanged();
  };

  // No "Spread over the outputs": speaker groups spread the pipes note by
  // note, and the rank routing list sends ranks where they belong (#1245).
  addAndMakeVisible(reset_);
  reset_.setTooltip(TRANS("Every rank loses its own route and plays through the default"));
  reset_.onClick = [this] { sendRanks([](size_t) { return true; }, kDefaultItem); };
  addAndMakeVisible(narrow_);
  narrow_.setToggleState(proc_.narrowStrips(), juce::dontSendNotification);
  narrow_.setTooltip(TRANS("More strips in view: the scales keep their ticks, without numbers"));
  narrow_.onClick = [this] {
    proc_.setNarrowStrips(narrow_.getToggleState());
    for (auto* list : {&pairFaders_, &divisionFaders_, &groupFaders_, &mixFaders_})
      for (auto& f : *list) f.strip->setNarrow(narrow_.getToggleState());
    resized();
  };
  addAndMakeVisible(sources_);
  sources_.onChange = [this](int index) {
    if (index >= 0 && index < static_cast<int>(sourceOfTab_.size())) shownSource_ = sourceOfTab_[static_cast<size_t>(index)];
    resized();
  };
  // A tab to a window of its own: the button for the open tab, or a
  // right-click on any tab. Not on phones and tablets, where every panel is
  // a window already.
  sources_.onPopup = [this](int index) {
    if (kMobile || index < 0 || index >= static_cast<int>(sourceOfTab_.size())) return;
    const Source s = sourceOfTab_[static_cast<size_t>(index)];
    juce::PopupMenu m;
    m.addItem(TRANS("Detach %1").replace("%1", sourceName(s)), [this, s] { setDetached(s, true); });
    showMenu(m, juce::PopupMenu::Options().withMousePosition());
  };
  if (!kMobile) addAndMakeVisible(detach_);
  detach_.setTooltip(TRANS("Opens this tab's strips in a window of their own, to keep beside the console; closing it "
                           "puts them back"));
  detach_.onClick = [this] {
    if (!allInView_) {
      if (!sourceOfTab_.empty()) setDetached(shownSource_, true);
      return;
    }
    // Every kind in view: the player picks which one.
    juce::PopupMenu m;
    for (Source s : sectionsWithStrips())
      m.addItem(TRANS("Detach %1").replace("%1", sourceName(s)), [this, s] { setDetached(s, true); });
    showMenu(m, juce::PopupMenu::Options().withTargetComponent(&detach_));
  };
  addAndMakeVisible(emptySource_);
  styleLabel(emptySource_, "");
  emptySource_.setColour(juce::Label::textColourId, juce::Colours::grey);
  emptySource_.setJustificationType(juce::Justification::topLeft);
  for (auto& title : sectionTitles_) {
    styleLabel(title, "");
    title.setColour(juce::Label::textColourId, juce::Colours::grey);
    title.setMinimumHorizontalScale(0.6f);
    busHolder_.addChildComponent(title);
  }

  addAndMakeVisible(status_);
  styleLabel(status_, "");
  addAndMakeVisible(outputs_);
  styleLabel(outputs_, "");
  addAndMakeVisible(busViewport_);
  busViewport_.setViewedComponent(&busHolder_, false);
  busViewport_.setScrollBarsShown(true, true);  // down too, where the page is shorter than a strip

  for (juce::Component* c : std::initializer_list<juce::Component*>{&busesLabel_, &busCount_, &defaultLabel_, &defaultDest_,
                                                                    &status_, &outputs_})
    c->setVisible(part_ == Part::Outputs);
  reset_.setVisible(part_ == Part::Organ);
  refresh();
  // Four looks a second, as often as the engine measures.
  startTimerHz(4);
}

MixerPanel::~MixerPanel() { proc_.setStripMeters(false); }

LiveLevels::Strip MixerPanel::stripOf(MidiTargetKind kind) {
  switch (kind) {
    case MidiTargetKind::PairLevel: return LiveLevels::Strip::Pair;
    case MidiTargetKind::DivisionLevel: return LiveLevels::Strip::Division;
    case MidiTargetKind::GroupLevel: return LiveLevels::Strip::Group;
    case MidiTargetKind::MixLevel: return LiveLevels::Strip::Mix;
    default: return LiveLevels::Strip::Rank;
  }
}

void MixerPanel::addFader(std::vector<Fader>& into, MidiTargetKind kind, Id id, int index,
                          const juce::String& name, const juce::String& tooltip) {
  Fader f;
  f.kind = kind;
  f.id = id;
  f.index = index;
  const auto stripKind = kind == MidiTargetKind::PairLevel       ? ChannelStrip::Kind::Pair
                         : kind == MidiTargetKind::DivisionLevel ? ChannelStrip::Kind::Division
                         : kind == MidiTargetKind::GroupLevel || kind == MidiTargetKind::MixLevel
                             ? ChannelStrip::Kind::Group
                             : ChannelStrip::Kind::Rank;
  f.strip = std::make_unique<ChannelStrip>(stripKind, name, tooltip);
  f.strip->setNarrow(proc_.narrowStrips());
  f.strip->setLevel(faderLevel(f));
  const auto s = stripOf(kind);
  if (isMaster(f)) {
    f.strip->setMaster();
  } else {
    f.strip->setMuted(proc_.liveMuted(s, index));
    f.strip->setSoloed(proc_.liveSoloed(s, index));
  }
  // Shown when its tab is open, or in its tab's own window.
  holderFor(sourceOfKind(kind)).addChildComponent(*f.strip);
  into.push_back(std::move(f));
  Fader& made = into.back();
  ChannelStrip& strip = *made.strip;
  strip.onLevel = [this, &into, i = into.size() - 1](int value) { setFaderLevel(into[i], value); };
  strip.onMute = [this, s, &into, i = into.size() - 1](bool on) {
    proc_.setLiveMuted(s, into[i].index, on);
    for (int m : into[i].more) proc_.setLiveMuted(s, m, on);
  };
  strip.onSolo = [this, s, &into, i = into.size() - 1](bool on) {
    proc_.setLiveSoloed(s, into[i].index, on);
    for (int m : into[i].more) proc_.setLiveSoloed(s, m, on);
  };
  strip.midi.onClick = [this, &into, i = into.size() - 1] { faderMidiMenu(into[i]); };
}

int MixerPanel::faderLevel(const Fader& f) const {
  switch (f.kind) {
    case MidiTargetKind::PairLevel: return proc_.livePairLevel(f.index);
    case MidiTargetKind::DivisionLevel: return proc_.liveDivisionLevel(f.index);
    case MidiTargetKind::GroupLevel: return proc_.liveGroupLevel(f.index);
    case MidiTargetKind::MixLevel: return proc_.liveMixLevel(f.index);
    case MidiTargetKind::RankLevel: return proc_.liveRankLevel(f.index);
    case MidiTargetKind::MasterVolume: {
      // The top bar's law and range: -40 to +24 dB, the bottom silence.
      const auto* gain = proc_.apvts().getRawParameterValue("masterGain");
      const float g = gain != nullptr ? gain->load(std::memory_order_relaxed) : 1.0f;
      return g <= 0.0f ? 0 : LiveLevels::valueOf(juce::Decibels::gainToDecibels(g, -100.0f));
    }
    default: return LiveLevels::kFull;
  }
}

void MixerPanel::addMasterFader() {
  addFader(pairFaders_, MidiTargetKind::MasterVolume, 0, 0,
           TRANS("Master"),
           TRANS("The master volume, the same as the top bar's"));
}

void MixerPanel::setFaderLevel(const Fader& f, int value) {
  switch (f.kind) {
    case MidiTargetKind::PairLevel: proc_.setLivePairLevel(f.index, value); break;
    case MidiTargetKind::DivisionLevel:
      proc_.setLiveDivisionLevel(f.index, value);
      for (int m : f.more) proc_.setLiveDivisionLevel(m, value);
      break;
    case MidiTargetKind::GroupLevel: proc_.setLiveGroupLevel(f.index, value); break;
    case MidiTargetKind::MixLevel: proc_.setLiveMixLevel(f.index, value); break;
    case MidiTargetKind::RankLevel: proc_.setLiveRankLevel(f.index, value); break;
    case MidiTargetKind::MasterVolume:
      if (auto* p = proc_.apvts().getParameter("masterGain")) {
        p->setValueNotifyingHost(p->convertTo0to1(LiveLevels::gainOf(value)));
        // Written alone, as the top bar's fader is.
        proc_.markMasterGainDirty();
      }
      break;
    default: break;
  }
}

// What the knob or pedal for this level is, and Learn and Clear. Learning
// waits for a controller: a key pressed meanwhile plays.
void MixerPanel::askPedalRange(MidiTargetKind kind, Id id) {
  const MidiBinding* b = proc_.midiMap().bindingFor(kind, id);
  if (b == nullptr) return;
  const int lo = std::min(b->lowValue, b->highValue), hi = std::max(b->lowValue, b->highValue);
  auto* box = new juce::AlertWindow(TRANS("Range"), TRANS("The values the pedal sends at its two ends, 0 to 127."),
                                    juce::MessageBoxIconType::NoIcon, this);
  box->addTextEditor("closed", juce::String(b->invert ? hi : lo), TRANS("Closed"));
  box->addTextEditor("open", juce::String(b->invert ? lo : hi), TRANS("Open"));
  for (const char* name : {"closed", "open"}) box->getTextEditor(name)->setInputRestrictions(3, "0123456789");
  box->addButton(TRANS("OK"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  box->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  juce::Component::SafePointer<MixerPanel> self(this);
  juce::Component::SafePointer<juce::AlertWindow> safeBox(box);
  box->enterModalState(true, juce::ModalCallbackFunction::create([self, safeBox, kind, id](int result) {
                         if (self == nullptr || safeBox == nullptr || result != 1) return;
                         const auto closed = safeBox->getTextEditorContents("closed");
                         const auto open = safeBox->getTextEditorContents("open");
                         if (closed.isEmpty() || open.isEmpty()) return;
                         self->proc_.setPedalRange(kind, id, closed.getIntValue(), open.getIntValue());
                       }),
                       true);
}

namespace {
// The fader menu's items past the learn and clear of its three targets.
constexpr int kPedalClosed = 20, kPedalOpen = 21, kPedalRange = 22, kPedalWhole = 23;
}  // namespace

void MixerPanel::faderMidiMenu(Fader& f) {
  auto& map = proc_.midiMap();
  if (map.learning()) {
    proc_.cancelLearn();
    return;
  }
  // The level from a knob or a pedal; mute and solo from a button each.
  const Id buttonId = stripTarget(static_cast<int>(stripOf(f.kind)), f.id);
  const std::array<std::pair<MidiTargetKind, Id>, 3> targets{
      {{f.kind, f.id}, {MidiTargetKind::StripMute, buttonId}, {MidiTargetKind::StripSolo, buttonId}}};
  const juce::String names[] = {TRANS("Level"), TRANS("Mute"), TRANS("Solo")};
  juce::PopupMenu menu;
  // The master has its level alone.
  for (size_t t = 0; t < (isMaster(f) ? size_t{1} : targets.size()); ++t) {
    menu.addSectionHeader(names[t]);
    const auto existing = map.bindingsFor(targets[t].first, targets[t].second);
    const auto sendsAndKeys = MidiEventDialog::sendAndKeyLines(map, targets[t].first, targets[t].second);
    const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
    if (!mapped) menu.addItem(-1, TRANS("Not mapped"), false);
    for (const MidiBinding* b : existing) {
      juce::String what = MidiEventDialog::describeBinding(*b);
      const int lo = std::min(b->lowValue, b->highValue), hi = std::max(b->lowValue, b->highValue);
      if (t == 0 && (lo != 0 || hi != 127 || b->invert))
        what << "  " << TRANS("(closed at %1, open at %2)")
                            .replace("%1", juce::String(b->invert ? hi : lo))
                            .replace("%2", juce::String(b->invert ? lo : hi));
      menu.addItem(-1, what, false);
    }
    for (const auto& line : sendsAndKeys) menu.addItem(-1, line, false);
    const int base = 1 + static_cast<int>(t) * 2;
    menu.addItem(base, t == 0 ? TRANS("Learn: move the knob or pedal") : TRANS("Learn: press the button"));
    // The pedal's travel, as on a swell shoe: from where it stands, or typed.
    if (t == 0) {
      menu.addItem(kPedalClosed, TRANS("Closed position: where the pedal is now"), !existing.empty());
      menu.addItem(kPedalOpen, TRANS("Open position: where the pedal is now"), !existing.empty());
      menu.addItem(kPedalRange, TRANS("Range..."), !existing.empty());
      menu.addItem(kPedalWhole, TRANS("Use the pedal's whole travel"), !existing.empty());
    }
    menu.addItem(base + 1, TRANS("Clear mapping"), mapped);
  }
  juce::Component::SafePointer<MixerPanel> self(this);
  showMenu(menu, juce::PopupMenu::Options().withTargetComponent(&f.strip->midi),
                     [self, targets](int choice) {
                       if (self == nullptr || choice <= 0) return;
                       const auto& [levelKind, levelId] = targets[0];
                       if (choice == kPedalClosed || choice == kPedalOpen) {
                         if (self->proc_.setPedalEnd(levelKind, levelId, choice == kPedalOpen) < 0)
                           juce::AlertWindow::showMessageBoxAsync(
                               juce::MessageBoxIconType::InfoIcon, TRANS("Move the pedal first"),
                               TRANS("Masterpiece has not heard from this pedal yet, or both ends would be "
                                     "the same. Move it to the position you want, then choose this again."));
                         return;
                       }
                       if (choice == kPedalRange) {
                         self->askPedalRange(levelKind, levelId);
                         return;
                       }
                       if (choice == kPedalWhole) {
                         self->proc_.setPedalRange(levelKind, levelId, 0, 127);
                         return;
                       }
                       const auto& [kind, id] = targets[static_cast<size_t>((choice - 1) / 2)];
                       if ((choice - 1) % 2 == 0) {
                         self->proc_.beginLearn(kind, id, false);
                       } else {
                         self->proc_.clearObjectMapping(kind, id);
                       }
                     });
}

void MixerPanel::timerCallback() {
  // The engine measures only while the strips are on screen: here, or in a
  // tab's own window, which stays up while Organ settings is minimised.
  bool showing = isShowing();
  for (const auto& w : stripWindows_)
    if (w != nullptr && w->isShowing()) showing = true;
  proc_.setStripMeters(showing);
  if (!showing || proc_.organLoading()) return;
  // Never under a button held down: a fader being moved stays the same one.
  if (isShowing() && !settled() && !isMouseButtonDownAnywhere()) refresh();
  for (auto* list : {&pairFaders_, &divisionFaders_, &groupFaders_, &mixFaders_})
    for (auto& f : *list) {
      ChannelStrip& strip = *f.strip;
      if (!strip.isVisible()) continue;
      if (isMaster(f)) {
        // The loudest output, whose lamp is after the master volume already
        // (#1047), and the top bar's fader where it stands.
        float loudest = 0.0f;
        for (int o = 0; o < juce::jmin(juce::jmax(1, proc_.mixBusCount()), LiveLevels::kMaxPairs); ++o)
          loudest = std::max(loudest, proc_.stripLevel(LiveLevels::Strip::Pair, o));
        strip.setMeter(loudest);
        if (!strip.fader.isMouseButtonDown()) strip.setLevel(faderLevel(f));
        const auto& map = proc_.midiMap();
        const bool learning = map.learning() && map.learningKind() == f.kind;
        const auto text = learning ? TRANS("Move it...") : TRANS("MIDI");
        if (strip.midi.getButtonText() != text) strip.midi.setButtonText(text);
        continue;
      }
      const auto s = stripOf(f.kind);
      // A strip over several: its first leads, so a knob learnt on it moves
      // them all; the meter shows the loudest.
      float meter = proc_.stripLevel(s, f.index);
      for (int m : f.more) {
        meter = std::max(meter, proc_.stripLevel(s, m));
        if (f.kind == MidiTargetKind::DivisionLevel && proc_.liveDivisionLevel(m) != proc_.liveDivisionLevel(f.index))
          proc_.setLiveDivisionLevel(m, proc_.liveDivisionLevel(f.index));
        if (proc_.liveMuted(s, m) != proc_.liveMuted(s, f.index)) proc_.setLiveMuted(s, m, proc_.liveMuted(s, f.index));
        if (proc_.liveSoloed(s, m) != proc_.liveSoloed(s, f.index))
          proc_.setLiveSoloed(s, m, proc_.liveSoloed(s, f.index));
      }
      strip.setMeter(meter);
      if (!strip.fader.isMouseButtonDown()) strip.setLevel(faderLevel(f));
      strip.setMuted(proc_.liveMuted(s, f.index));
      strip.setSoloed(proc_.liveSoloed(s, f.index));
      // A learning button says so, as the console's controls do.
      const auto& map = proc_.midiMap();
      const Id buttonId = stripTarget(static_cast<int>(s), f.id);
      const bool learningLevel = map.learning() && map.learningKind() == f.kind && map.learningTarget() == f.id;
      const bool learningButton = map.learning() && map.learningTarget() == buttonId &&
                                  (map.learningKind() == MidiTargetKind::StripMute ||
                                   map.learningKind() == MidiTargetKind::StripSolo);
      const auto text = learningLevel ? TRANS("Move it...") : learningButton ? TRANS("Press it...") : TRANS("MIDI");
      if (strip.midi.getButtonText() != text) strip.midi.setButtonText(text);
    }
}

juce::String MixerPanel::signature() const {
  juce::String s = outputsSignature(proc_);
  if (part_ == Part::Outputs) return s;
  s << "|" << organSignature(proc_) << "|";
  for (const auto& m : proc_.rankMixes())
    s << m.id << "=" << juce::String::fromUTF8(m.name.c_str()) << "*" << static_cast<int>(m.ranks.size()) << ";";
  for (Id id : rankIds_) s << destinationItem(id) << ",";
  return s;
}

void MixerPanel::setBusCount(int buses) {
  // A rank sent to a pair that no longer exists would go quiet for a reason
  // nowhere on screen: the processor folds it back to the first one.
  proc_.setPairCount(buses);
  outputsChanged();
}

void MixerPanel::outputsChanged() {
  const int buses = juce::jmax(1, proc_.mixBusCount());
  busCount_.setSelectedId(buses, juce::dontSendNotification);
  // The output faders follow the count and the names.
  pairFaders_.clear();
  for (int i = 0; i < juce::jmin(buses, LiveLevels::kMaxPairs); ++i)
    addFader(pairFaders_, MidiTargetKind::PairLevel, i + 1, i, outputName(proc_.mixer(), i + 1));
  fillDestinationBox(defaultDest_, proc_.mixer(), false);
  defaultDest_.setSelectedId(destinationItemOf(proc_.mixer().defaultDest), juce::dontSendNotification);
  made_ = signature();
  routesChanged();
  resized();
}

void MixerPanel::routesChanged() {
  rankDest_.resize(rankIds_.size());
  for (size_t i = 0; i < rankIds_.size(); ++i) rankDest_[i] = destinationItem(rankIds_[i]);
  fillGroupPairs();
  showRouting();
}

void MixerPanel::fillDestinations(juce::ComboBox& box) const {
  static_assert(kDefaultItem == kDestDefault && kGroupItem == kDestGroup);
  fillDestinationBox(box, proc_.mixer(), true, true);
  box.setTooltip(box.getTooltip().upToFirstOccurrenceOf("\n", false, false) + "\n" + TRANS("Default: %1").replace(
                     "%1", destinationName(proc_.mixer(), proc_.mixer().defaultDest)));
}

int MixerPanel::destinationItem(Id rankId) const {
  const auto* const routed = proc_.mixer().routeOf(rankId);
  if (routed == nullptr) return kDefaultItem;
  const auto& dest = routed->perspectives[0].dest;
  if (const int* g = std::get_if<int>(&dest)) return kGroupItem + *g;
  return std::get<BusId>(dest).value;
}

void MixerPanel::sendRanks(const std::function<bool(size_t)>& which, int item) {
  if (item <= 0) return;
  // These ranks alone: the others keep what the organ has for them, also a
  // route to an output that is not there today (D#1909).
  std::vector<std::pair<Id, std::variant<BusId, int>>> routes;
  std::vector<Id> toDefault;
  for (size_t i = 0; i < rankIds_.size() && i < rankDest_.size(); ++i) {
    if (!which(i)) continue;
    rankDest_[i] = item;
    if (item == kDefaultItem) toDefault.push_back(rankIds_[i]);
    else if (item > kGroupItem) routes.emplace_back(rankIds_[i], item - kGroupItem);
    else routes.emplace_back(rankIds_[i], BusId{item});
  }
  proc_.setRankRoutes(routes);
  proc_.followDefault(toDefault);
  showRouting();
}

void MixerPanel::fillGroupPairs() {
  for (auto* list : {&groupPairs_, &divisionDests_, &mixDests_})
    for (auto& box : *list) fillDestinations(*box);
  showGroupPairs();
}

bool MixerPanel::rankInMix(size_t row, int mixId) const {
  if (row >= rankIds_.size()) return false;
  for (const auto& m : proc_.rankMixes())
    if (m.id == mixId) return std::find(m.ranks.begin(), m.ranks.end(), rankIds_[row]) != m.ranks.end();
  return false;
}

void MixerPanel::mixesChanged() {
  mixFaders_.clear();
  mixDests_.clear();
  mixIdOf_.clear();
  for (const auto& m : proc_.rankMixes()) {
    const auto name = juce::String::fromUTF8(m.name.c_str());
    addFader(mixFaders_, MidiTargetKind::MixLevel, m.id, m.id - 1,
             name.isEmpty() ? TRANS("Mix %1").replace("%1", juce::String(m.id)) : name,
             TRANS("%1 ranks").replace("%1", juce::String(static_cast<int>(m.ranks.size()))) + ". " +
                 TRANS("To rename the mix, double-click its name; to remove it, right-click its strip."));
    // Named and removed here, on its strip: one place for mixes (#1188).
    const int mixId = m.id;
    mixFaders_.back().strip->setRenamable([this, mixId](const juce::String& text) {
      auto mixes = proc_.rankMixes();
      for (auto& x : mixes)
        if (x.id == mixId) x.name = text.toStdString();
      proc_.setRankMixes(mixes);
    });
    mixFaders_.back().strip->onMenu = [this, mixId] { mixMenu(mixId); };
    auto box = std::make_unique<juce::ComboBox>();
    box->setTextWhenNothingSelected(TRANS("Several"));
    box->setTooltip(TRANS("Sends every rank of this mix to one output or speaker group"));
    const size_t at = mixDests_.size();
    box->onChange = [this, at] {
      const int id = mixIdOf_[at];
      sendRanks([this, id](size_t i) { return rankInMix(i, id); }, mixDests_[at]->getSelectedId());
    };
    mixFaders_.back().strip->setTopControl(box.get());
    mixDests_.push_back(std::move(box));
    mixIdOf_.push_back(m.id);
  }
  fillGroupPairs();
  resized();
}

void MixerPanel::mixMenu(int mixId) {
  juce::PopupMenu m;
  juce::Component::SafePointer<MixerPanel> self(this);
  m.addItem(TRANS("Rename"), [self, mixId] {
    if (self == nullptr) return;
    for (size_t i = 0; i < self->mixIdOf_.size() && i < self->mixFaders_.size(); ++i)
      if (self->mixIdOf_[i] == mixId) self->mixFaders_[i].strip->editName();
  });
  m.addItem(TRANS("Remove mix"), [self, mixId] {
    if (self == nullptr) return;
    auto mixes = self->proc_.rankMixes();
    mixes.erase(std::remove_if(mixes.begin(), mixes.end(), [mixId](const auto& x) { return x.id == mixId; }),
                mixes.end());
    self->proc_.setRankMixes(mixes);
    // After the menu's own call returns: the strip it came from goes.
    juce::MessageManager::callAsync([self] {
      if (self != nullptr) self->mixesChanged();
    });
  });
  showMenu(m, juce::PopupMenu::Options().withMousePosition());
}

// Each perspective's and division's box shows the destination its ranks
// share, or nothing while they play through several.
void MixerPanel::showGroupPairs() {
  const auto show = [this](juce::ComboBox& box, const std::function<bool(size_t)>& member) {
    int shared = 0;
    bool mixed = false;
    for (size_t i = 0; i < rankIds_.size() && i < rankDest_.size() && !mixed; ++i) {
      if (!member(i)) continue;
      const int item = rankDest_[i];
      if (shared == 0) shared = item;
      else if (item != shared) mixed = true;
    }
    box.setSelectedId(mixed ? 0 : shared, juce::dontSendNotification);
  };
  for (size_t g = 0; g < groupPairs_.size(); ++g)
    show(*groupPairs_[g], [this, g](size_t i) {
      return proc_.liveGroupOfRank(proc_.liveRankIndexOf(rankIds_[i])) == static_cast<int>(g);
    });
  for (size_t d = 0; d < divisionDests_.size(); ++d)
    show(*divisionDests_[d], [this, d](size_t i) {
      const int division = proc_.liveDivisionOfRank(proc_.liveRankIndexOf(rankIds_[i]));
      const auto& of = divisionIndexOf_[d];
      return std::find(of.begin(), of.end(), division) != of.end();
    });
  for (size_t m = 0; m < mixDests_.size(); ++m)
    show(*mixDests_[m], [this, m](size_t i) { return rankInMix(i, mixIdOf_[m]); });
}

void MixerPanel::showRouting() {
  const auto routed = std::count_if(rankDest_.begin(), rankDest_.end(), [](int item) { return item != kDefaultItem; });
  const auto& mixer = proc_.mixer();
  const auto d = validateMixer(proc_.organModel(), mixer);
  juce::String text = TRANS("%1 ranks, %2 routed by hand")
                          .replace("%1", juce::String(static_cast<int>(rankIds_.size())))
                          .replace("%2", juce::String(static_cast<int>(routed)));
  if (!d.ranksRoutedToMissingBus.empty())
    text += "  -  " + TRANS("%1 stale").replace("%1", juce::String((int)d.ranksRoutedToMissingBus.size()));
  status_.setText(text, juce::dontSendNotification);
  showOutputs();
  showGroupPairs();
}

void MixerPanel::showOutputs() {
  // Each pair's device channels, counted from 1 as a device's own panel
  // counts them, and what the device gives the program.
  // A run of pairs on consecutive channels is one entry, "Pairs 1-24: 1-48",
  // so that a 24-pair interface fits on the line (#1007).
  const int outs = proc_.getTotalNumOutputChannels();
  juce::StringArray pairs;
  bool beyond = false;
  int runFirst = 0, runLast = 0, runFrom = 0, runTo = 0;
  const auto endRun = [&] {
    if (runFirst == 0) return;
    pairs.add(runLast == runFirst ? TRANS("Output %1: %2-%3")
                                        .replace("%1", juce::String(runFirst))
                                        .replace("%2", juce::String(runFrom + 1))
                                        .replace("%3", juce::String(runTo + 1))
                                  : TRANS("Outputs %1-%2: %3-%4")
                                        .replace("%1", juce::String(runFirst))
                                        .replace("%2", juce::String(runLast))
                                        .replace("%3", juce::String(runFrom + 1))
                                        .replace("%4", juce::String(runTo + 1)));
    runFirst = 0;
  };
  for (const auto& b : proc_.mixer().buses) {
    if (b.deviceChannels.empty()) continue;
    const int left = b.deviceChannels[0];
    const int right = b.deviceChannels.size() > 1 ? b.deviceChannels[1] : left;
    if (left >= outs || right >= outs) beyond = true;
    // A named output, a mono one or one with copies says all its channels.
    if (b.mono || b.deviceChannels.size() > 2 || !b.name.empty()) {
      endRun();
      pairs.add(outputName(proc_.mixer(), b.id.value) + ": " + channelsText(b.deviceChannels, b.mono) +
                (b.mono ? " (" + TRANS("mono") + ")" : juce::String()));
      continue;
    }
    if (runFirst != 0 && b.id.value == runLast + 1 && left == runTo + 1 && right == left + 1 &&
        runTo - runFrom == 2 * (runLast - runFirst) + 1) {
      runLast = b.id.value;
      runTo = right;
      continue;
    }
    endRun();
    runFirst = runLast = b.id.value;
    runFrom = left;
    runTo = right;
  }
  endRun();
  juce::String text = pairs.joinIntoString(", ");
  if (beyond)
    text += "  -  " + TRANS("the device gives %1 channels: the outputs past them play on 1-2")
                          .replace("%1", juce::String(outs));
  outputs_.setText(text, juce::dontSendNotification);
}

void MixerPanel::refresh() {
  rankIds_.clear();
  rankDest_.clear();
  pairFaders_.clear();
  divisionFaders_.clear();
  groupFaders_.clear();
  groupPairs_.clear();
  divisionDests_.clear();
  divisionIndexOf_.clear();
  busHolder_.removeAllChildren();
  for (auto& title : sectionTitles_) busHolder_.addChildComponent(title);
  mixFaders_.clear();
  mixDests_.clear();
  mixIdOf_.clear();

  // The outputs' strips here, or this organ's: its own master volume, and
  // below its divisions, perspectives and mixes.
  if (part_ == Part::Outputs) {
    for (int i = 0; i < juce::jmin(juce::jmax(1, proc_.mixBusCount()), LiveLevels::kMaxPairs); ++i)
      addFader(pairFaders_, MidiTargetKind::PairLevel, i + 1, i, outputName(proc_.mixer(), i + 1));
  } else {
    addMasterFader();
  }
  fillDestinationBox(defaultDest_, proc_.mixer(), false);
  defaultDest_.setSelectedId(destinationItemOf(proc_.mixer().defaultDest), juce::dontSendNotification);
  std::vector<juce::String> divisionNames;
  if (part_ == Part::Organ) {
    std::vector<Id> divisions;
    for (const auto& [id, d] : proc_.organModel().divisions) divisions.push_back(id);
    std::sort(divisions.begin(), divisions.end());
    // A strip for each division with pipes. A division of noises alone has
    // none: a noise's level is its rank's, on the Voicing tab (#1023). A noise
    // is a rank of the Noise table, a noise effect (key and stop actions, the
    // blower, the shutters, ranks that take no tuning), or a rank only the
    // action sounds (#1162, #1188, #1245).
    const auto withPipes = divisionsWithPipes(proc_);
    const auto addDivision = [this](Id id, int index, const juce::String& name, std::vector<int> more) {
      addFader(divisionFaders_, MidiTargetKind::DivisionLevel, id, index, name);
      divisionFaders_.back().more = more;
      // The division's destination: every rank of it to one output or group.
      auto box = std::make_unique<juce::ComboBox>();
      box->setTextWhenNothingSelected(TRANS("Several"));
      box->setTooltip(TRANS("Sends every rank of this division to one output or speaker group"));
      const size_t at = divisionDests_.size();
      box->onChange = [this, at] {
        sendRanks(
            [this, at](size_t i) {
              const int division = proc_.liveDivisionOfRank(proc_.liveRankIndexOf(rankIds_[i]));
              const auto& of = divisionIndexOf_[at];
              return std::find(of.begin(), of.end(), division) != of.end();
            },
            divisionDests_[at]->getSelectedId());
      };
      divisionFaders_.back().strip->setTopControl(box.get());
      divisionDests_.push_back(std::move(box));
      more.insert(more.begin(), index);
      divisionIndexOf_.push_back(std::move(more));
    };
    for (Id id : divisions) {
      const auto& d = proc_.organModel().divisions.at(id);
      divisionNames.push_back(d.name.empty() ? juce::String(static_cast<int>(id)) : juce::String(d.name));
      const int index = proc_.liveDivisionIndexOf(id);
      if (withPipes.count(index) == 0) continue;
      addDivision(id, index, divisionNames.back(), {});
    }
  }
  // The perspectives, front against rear in one move (#930), or a
  // GrandOrgue set's windchest groups, named as the set names them.
  if (part_ == Part::Organ) {
    const auto& names = proc_.liveGroupNames();
    for (size_t g = 0; g < names.size(); ++g) {
      juce::String name(juce::CharPointer_UTF8(names[g].c_str()));
      name = name.substring(0, 1).toUpperCase() + name.substring(1);
      addFader(groupFaders_, MidiTargetKind::GroupLevel, static_cast<Id>(g + 1), static_cast<int>(g), name);
      auto box = std::make_unique<juce::ComboBox>();
      box->setTextWhenNothingSelected(TRANS("Several"));
      box->setTooltip(TRANS("Sends every rank of this group to one output or speaker group"));
      box->onChange = [this, g] {
        sendRanks(
            [this, g](size_t i) {
              return proc_.liveGroupOfRank(proc_.liveRankIndexOf(rankIds_[i])) == static_cast<int>(g);
            },
            groupPairs_[g]->getSelectedId());
      };
      groupFaders_.back().strip->setTopControl(box.get());
      groupPairs_.push_back(std::move(box));
    }
    fillGroupPairs();
  }

  // By division, a stop's tremmed ranks with its others, then by id.
  const auto divisionOf = [this](Id rankId) {
    const int d = proc_.liveDivisionOfRank(proc_.liveRankIndexOf(rankId));
    return d < 0 ? std::numeric_limits<int>::max() : d;
  };
  for (const auto& [id, rank] : proc_.organModel().ranks) rankIds_.push_back(id);
  std::sort(rankIds_.begin(), rankIds_.end(), [&divisionOf](Id a, Id b) {
    const int da = divisionOf(a), db = divisionOf(b);
    return da != db ? da < db : a < b;
  });
  for (Id rankId : rankIds_) rankDest_.push_back(destinationItem(rankId));

  const int buses = juce::jmax(1, proc_.mixBusCount());
  busCount_.setSelectedId(buses, juce::dontSendNotification);

  mixesChanged();
  showRouting();
  fillSourceTabs();
  resized();
  // Last: it names the ranks too, listed only now. Taken before them it never
  // matched, and the strips were built again at every tick, under the hand
  // that moved them (#1859).
  made_ = signature();
}

std::vector<MixerPanel::Fader>& MixerPanel::sourceFaders(Source s) {
  switch (s) {
    case Source::Divisions: return divisionFaders_;
    case Source::Groups: return groupFaders_;
    case Source::Mixes: return mixFaders_;
    case Source::Outputs: break;
  }
  return pairFaders_;
}

void MixerPanel::fillSourceTabs() {
  // A tab for each kind the organ has; Mixes always, where mixes are made;
  // the outputs last, as the desk's masters.
  const Source was = shownSource_;
  sources_.clearTabs();
  sourceOfTab_.clear();
  // A tab in a window of its own is left out until the window closes.
  const auto colour = findColour(juce::ResizableWindow::backgroundColourId);
  const auto add = [&](Source s, bool has) {
    if (!has || isDetached(s)) return;
    sources_.addTab(sourceName(s), colour, -1);
    sourceOfTab_.push_back(s);
  };
  add(Source::Divisions, !divisionFaders_.empty());
  add(Source::Groups, !groupFaders_.empty());
  add(Source::Mixes, part_ == Part::Organ);
  add(Source::Outputs, true);
  detach_.setEnabled(!sourceOfTab_.empty());
  if (sourceOfTab_.empty()) return;
  int index = 0;
  for (size_t t = 0; t < sourceOfTab_.size(); ++t)
    if (sourceOfTab_[t] == was) index = static_cast<int>(t);
  shownSource_ = sourceOfTab_[static_cast<size_t>(index)];
  sources_.setCurrentTabIndex(index, false);
}

void MixerPanel::setMiddle(juce::Component& c, std::function<int()> height) {
  middle_ = &c;
  middleHeight_ = std::move(height);
  addAndMakeVisible(c);
}

int MixerPanel::contentHeight() const {
  return 24 + 2 * kRow + 4 + kGap + (middle_ != nullptr ? middleHeight_() + kGap : 0) + kTabRow +
         ChannelStrip::kMinHeight + busViewport_.getScrollBarThickness();
}

void MixerPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  if (part_ == Part::Outputs) {
    auto row = r.removeFromTop(kRow);
    busesLabel_.setBounds(row.removeFromLeft(110));
    busCount_.setBounds(row.removeFromLeft(130).reduced(0, 1));
    row.removeFromLeft(kGap);
    defaultLabel_.setBounds(row.removeFromLeft(140));
    row.removeFromLeft(6);
    defaultDest_.setBounds(row.removeFromLeft(220).reduced(0, 1));
    row.removeFromLeft(kGap);
    status_.setBounds(row);
    r.removeFromTop(4);
    outputs_.setBounds(r.removeFromTop(kRow));
    r.removeFromTop(kGap);
    if (middle_ != nullptr) {
      // The full width: the page inside has margins of its own.
      middle_->setBounds(r.removeFromTop(middleHeight_()).expanded(12, 0));
      r.removeFromTop(kGap);
    }
  }

  // The strips of the open tab, the full width.
  auto tabRow = r.removeFromTop(kTabRow);
  narrow_.setBounds(tabRow.removeFromRight(130));
  tabRow.removeFromRight(6);
  if (!kMobile) detach_.setBounds(tabRow.removeFromRight(110).reduced(0, 2));
  tabRow.removeFromRight(kGap);
  if (part_ == Part::Organ) {
    reset_.setBounds(tabRow.removeFromRight(150).reduced(0, 2));
    tabRow.removeFromRight(kGap);
  }
  sources_.setBounds(tabRow);
  busViewport_.setBounds(r);

  // Every kind side by side while they all fit the width, and more than one
  // is here; the tabs otherwise.
  {
    const auto sections = sectionsWithStrips();
    allInView_ = sections.size() > 1 && stripsWidth(sections) <= r.getWidth();
    sources_.setVisible(!allInView_ && part_ == Part::Organ);
  }

  // The open tab's strips, or all of them, and each tab's in its own window;
  // the others hidden.
  {
    const bool anyTab = !sourceOfTab_.empty();
    for (Source s : {Source::Divisions, Source::Groups, Source::Mixes, Source::Outputs}) {
      const bool detached = isDetached(s);
      for (auto& f : sourceFaders(s)) f.strip->setVisible(detached || allInView_ || (anyTab && s == shownSource_));
      if (detached) {
        auto& w = *stripWindows_[static_cast<size_t>(s)];
        layOutStrips(s, w.view, w.holder);
      }
    }
    for (auto& title : sectionTitles_) title.setVisible(false);
    if (allInView_) {
      emptySource_.setVisible(false);
      layOutAll();
      return;
    }
    if (!anyTab) {
      busHolder_.setSize(1, 1);
      emptySource_.setVisible(true);
      emptySource_.setText(TRANS("Every tab is open in a window of its own."), juce::dontSendNotification);
      emptySource_.setBounds(r.withHeight(3 * kRow));
      emptySource_.toFront(false);
      return;
    }
    layOutStrips(shownSource_, busViewport_, busHolder_);
    auto& faders = sourceFaders(shownSource_);
    emptySource_.setVisible(faders.empty());
    emptySource_.setText(shownSource_ == Source::Mixes
                             ? TRANS("A mix is a set of ranks with a fader of its own. To make one, open Rank "
                                     "routing, tick the ranks and choose a mix for them.")
                             : juce::String(),
                         juce::dontSendNotification);
    emptySource_.setBounds(r.withHeight(3 * kRow));
    if (faders.empty()) emptySource_.toFront(false);
  }
}

// ------------------------------------------------------- console display

namespace {
juce::File logFile() {
  if (auto* logger = dynamic_cast<juce::FileLogger*>(juce::Logger::getCurrentLogger()))
    return logger->getLogFile();
  return {};
}
}  // namespace

juce::String diagnosticsReport(MasterpieceProcessor& p) {
  juce::StringArray out;
  // 1 passed, -1 failed, 0 a fact with nothing to pass.
  const auto row = [&out](int state, const juce::String& what) {
    out.add(juce::String(state > 0 ? "ok      " : state < 0 ? "FAILED  " : "        ") + what);
  };
  // A folder Masterpiece has to be able to write to.
  const auto folder = [&row](const juce::String& name, const juce::File& dir) {
    if (dir == juce::File()) {
      row(-1, name + ": none");
      return;
    }
    dir.createDirectory();
    const auto probe = dir.getChildFile(".masterpiece-check");
    const bool wrote = probe.replaceWithText("check") && probe.loadFileAsString() == "check";
    probe.deleteFile();
    const double freeGb = static_cast<double>(dir.getBytesFreeOnVolume()) / (1024.0 * 1024.0 * 1024.0);
    row(wrote ? 1 : -1, name + ": " + dir.getFullPathName() +
                            (wrote ? ", can be written, " : ", CANNOT be written, ") +
                            juce::String(freeGb, 1) + " GB free");
  };
  const auto readable = [](const juce::File& f) {
    if (f.isDirectory()) return true;
    juce::FileInputStream in(f);
    return in.openedOk();
  };

  juce::String version = "plug-in";
  if (juce::JUCEApplicationBase::getInstance() != nullptr) version = buildLabel();
  out.add("Masterpiece " + version + ", " + juce::SystemStats::getOperatingSystemName() + ", " +
          juce::SystemStats::getDeviceDescription());
  out.add(juce::String(juce::SystemStats::getNumCpus()) + " processors, " +
          juce::String(juce::SystemStats::getMemorySizeInMegabytes()) + " MB of memory");
  {
    const auto onOff = [](bool on) { return juce::String(on ? "on" : "off"); };
    out.add("Render threads " + juce::String(p.renderThreadCount()) + ", faster engine " + onOff(p.fasterEngine()) +
            ", real-time threads " + onOff(p.realtimeThreads()) + ", every processor " + onOff(p.everyProcessor()) +
            ", quick sleep " + onOff(p.quickSleep()) +
            (MasterpieceProcessor::fullClockSupported() ? ", full processor speed " + onOff(p.fullClock()) : juce::String()) +
            ", bound " + onOff(p.bindThreads()) + ", audio thread " + p.audioThreadState());
    const juce::String check = p.lastPerformanceCheck();
    out.add("Performance check: " + (check.isEmpty() ? juce::String("none since start") : "best " + check));
  }
  out.add("Checked " + juce::Time::getCurrentTime().toISO8601(true));
  out.add({});

  const auto data = mp::dataFolder();
  folder("Settings folder", data);
  folder("Sample cache", p.cacheDirectory());
  if (p.cacheDirectorySetting() != juce::File() && p.cacheDirectorySetting() != p.cacheDirectory())
    row(-1, "The cache folder chosen in Loading cannot be used, so the usual one is: " +
                p.cacheDirectorySetting().getFullPathName());
  folder("Temporary folder", juce::File::getSpecialLocation(juce::File::tempDirectory));
  {
    juce::int64 bytes = 0;
    const auto caches = p.cacheDirectory().findChildFiles(juce::File::findFiles, false, "*.mpcache");
    for (const auto& f : caches) bytes += f.getSize();
    row(0, "Cache files: " + juce::String(caches.size()) + ", " +
               juce::String(static_cast<double>(bytes) / (1024.0 * 1024.0), 0) + " MB");
    int unpacked = 0;
    for (const auto& root : p.packagedRoots()) unpacked += root.getNumberOfChildFiles(juce::File::findDirectories);
    row(0, "Organs unpacked from their archives: " + juce::String(unpacked) + ", in " +
               p.packagedRoot().getFullPathName());
  }
  {
    const auto log = logFile();
    if (log == juce::File()) row(-1, "No log is being written");
    else row(log.existsAsFile() ? 1 : -1, "Log: " + log.getFullPathName() + ", " +
                                             juce::String(log.getSize() / 1024) + " KB");
  }

  const double rate = p.getSampleRate();
  row(rate > 0.0 ? 1 : -1,
      rate > 0.0 ? "Audio: " + juce::String(rate, 0) + " Hz, blocks of " + juce::String(p.getBlockSize()) + " frames"
                 : juce::String("Audio: not running"));
  {
    juce::StringArray names;
    for (const auto& d : juce::MidiInput::getAvailableDevices()) names.add(d.name);
    row(0, "MIDI inputs: " + (names.isEmpty() ? juce::String("none") : names.joinIntoString(", ")));
  }

  const auto odf = p.loadedOrganFile();
  if (odf == juce::File()) {
    row(0, "No organ is loaded");
  } else {
    row(odf.existsAsFile() ? 1 : -1, "Organ: " + odf.getFullPathName() +
                                         (odf.existsAsFile() ? "" : " (the file is no longer there)"));
    row(readable(odf) ? 1 : -1, readable(odf) ? "The organ's definition can be read"
                                              : "The organ's definition CANNOT be read");
    const juce::File organRoot(p.organRootDir());
    row(organRoot.isDirectory() ? 1 : -1, "Organ folder: " + organRoot.getFullPathName());
    const auto& model = p.organModel();
    row(0, juce::String(static_cast<int>(model.ranks.size())) + " ranks, " +
               juce::String(static_cast<int>(model.stops.size())) + " stops, " +
               juce::String(static_cast<int>(model.displayPages.size())) + " console pages");
    for (const auto& line : p.keyboardRouting()) row(0, juce::String::fromUTF8(line.c_str()));
  }
  const auto storage = p.sampleStorage();
  row(0, juce::String("Samples kept as ") +
             (storage == SampleStorage::Int16   ? "16-bit"
              : storage == SampleStorage::Int20 ? "20-bit"
              : storage == SampleStorage::Int24 ? "as recorded (16 or 24-bit)"
                                                : "32-bit float") +
             ", memory limit " +
             (p.memoryLimitSettingMB() > 0 ? juce::String(p.memoryLimitSettingMB()) + " MB" : juce::String("not set")) +
             ", " + juce::String(p.streamUnderruns()) + " stream underruns");
  // Where the system ends a program at a share of its own (iOS), that share:
  // what a report from a device needs first (#650).
  if (const int64_t ceiling = processMemoryCeilingBytes(); ceiling > 0)
    row(0, "The system allows this program " + juce::String(ceiling / (1024 * 1024)) + " MB; loads stop at " +
               juce::String(p.memoryLimitBytes() / (1024 * 1024)) + " MB");
  row(0, "Impulse response: " + (p.convolver().hasImpulseResponse() ? p.convolver().impulseResponseName()
                                                                    : juce::String("none")));
 #if JUCE_IOS
  const auto held = heldDocuments();
  row(0, "Documents lent by the Files app: " + juce::String(held.size()));
  for (const auto& path : held) {
    const juce::File f(path);
    const bool there = f.exists() && readable(f);
    row(there ? 1 : -1, "  " + path + (there ? "" : " (cannot be read now)"));
  }
  // How each loan went at this start: which step a document that cannot be
  // read stopped at.
  for (const auto& line : heldDocumentReport()) row(0, "  at start: " + line);
 #endif
  // The organ's wind system and tremulants as the program read them: what a
  // report of a set that sounds wrong with the wind model on needs, by id and
  // name, with nothing of the definition's own file.
  if (odf != juce::File()) {
    const auto& sw = p.engineSwitch();
    out.add({});
    out.add(juce::String("Wind model ") + (sw.enableWindModel && !sw.simpleWavOnly ? "on" : "off") +
            ", moving reservoir boards " + (sw.enableBellowsBoard ? "on" : "off") + ", tremulants " +
            (sw.enableTremulant && !sw.simpleWavOnly ? "on" : "off") + ", wind depth " +
            juce::String(p.windDepth(), 2));
    const auto& wind = p.wind();
    const auto pressures = [&wind](mp::Id id) { return std::make_pair(wind.nominalFor(id), wind.pressureFor(id)); };
    out.addLines(juce::String::fromUTF8(mp::windAndTremulantReport(p.organModel(), pressures).c_str()).trimEnd());
  }
  // Every log type, on or off, with its figures now (#1423).
  out.add({});
  using T = MasterpieceProcessor::LogType;
  for (int i = 0; i < static_cast<int>(T::Count); ++i) {
    const auto t = static_cast<T>(i);
    out.add(juce::String("Log ") + MasterpieceProcessor::logTypeName(t) + ": " + (p.logType(t) ? "on" : "off") +
            "; " + p.logTypeLine(t));
  }
  return out.joinIntoString("\n");
}

void LogPanel::runChecks() { report_.setText(diagnosticsReport(proc_), false); }

juce::String LogPanel::reportWithLog() {
  if (report_.isEmpty()) runChecks();
  juce::StringArray lines;
  lines.addLines(logFile().loadFileAsString());
  const int from = juce::jmax(0, lines.size() - 200);
  lines.removeRange(0, from);
  return report_.getText() + "\n\n---- the end of the log ----\n" + lines.joinIntoString("\n");
}

LogPanel::LogPanel(MasterpieceProcessor& p, juce::AudioDeviceManager* devices) : proc_(p), devices_(devices) {
  live_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
  live_.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(live_);
  export_.setTooltip(TRANS("A .zip with the report, the logs, the settings and these counters, to attach to a bug report"));
  export_.onClick = [this] { exportDiagnostics(); };
  addAndMakeVisible(export_);
  const juce::File file = logFile();
  check_.setTooltip(TRANS("The folders Masterpiece writes to, the audio, the organ and its files"));
  check_.onClick = [this] {
    runChecks();
    // Under the logs and the figures: the page goes to it.
    if (auto* page = findParentComponentOfClass<ScrollHost>()) page->setViewPosition(0, report_.getY() - 8);
  };
  addAndMakeVisible(check_);
  copy_.setTooltip(TRANS("The checks and the last 200 lines of the log, to paste into a bug report"));
  copy_.onClick = [this] { juce::SystemClipboard::copyTextToClipboard(reportWithLog()); };
  addAndMakeVisible(copy_);
  send_.onClick = [this] {
    const auto report = juce::File::getSpecialLocation(juce::File::tempDirectory)
                            .getChildFile("masterpiece-report.txt");
    mp::writeTextFile(report, reportWithLog());
    juce::Array<juce::URL> files;
    files.add(juce::URL(report));
    const auto log = logFile();
    if (log.existsAsFile()) files.add(juce::URL(log));
    const auto previous = log.getSiblingFile("masterpiece.previous.log");
    if (previous.existsAsFile()) files.add(juce::URL(previous));
    sending_ = juce::ContentSharer::shareFilesScoped(files, [](bool, const juce::String&) {}, this);
  };
  silentCheck_.setTooltip(TRANS("Measures this computer on a generated organ, silently, and sets the engine settings "
                                "that give the most voices. Your audio settings stay as they are. Close web "
                                "browsers and other heavy programs first."));
  silentCheck_.onClick = [this] {
    if (benchWindow_ == nullptr) benchWindow_ = std::make_unique<BenchCheckWindow>(proc_);
    auto* w = static_cast<BenchCheckWindow*>(benchWindow_.get());
    showFloating(*w, true, juce::Process::isForegroundProcess());
    if (!w->running()) w->start();
  };
  addChildComponent(silentCheck_);
  silentCheck_.setVisible(automaticSetupOffered());
  // Only a phone or a tablet has a share sheet; a desktop opens the folder.
  addChildComponent(send_);
  send_.setVisible(kMobile);
  report_.setMultiLine(true);
  report_.setReadOnly(true);
  report_.setScrollbarsShown(true);
  report_.setFont(juce::Font(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(), 13.0f, juce::Font::plain)));
  report_.setTextToShowWhenEmpty(TRANS("Run the checks to see what Masterpiece finds on this device."),
                                 juce::Colours::grey);
  addAndMakeVisible(report_);
  about_.setText(TRANS("Masterpiece always keeps a log of this session, and the previous one beside "
                       "it. Attach it to a bug report.") +
                     "\n\n" +
                     (file == juce::File() ? TRANS("No log is being written.")
                                           : file.getFullPathName()),
                 juce::dontSendNotification);
  about_.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(about_);
  open_.setEnabled(file != juce::File());
  open_.onClick = [file] { file.revealToUser(); };
  addChildComponent(open_);
  open_.setVisible(!kMobile);
  midi_.setToggleState(proc_.midiLogging(), juce::dontSendNotification);
  midi_.setTooltip(TRANS("For keys or pedals that do nothing, or the wrong thing. Until Masterpiece is closed."));
  midi_.onClick = [this] { proc_.setMidiLogging(midi_.getToggleState()); };
  addAndMakeVisible(midi_);
  using T = MasterpieceProcessor::LogType;
  const std::pair<T, juce::String> types[] = {
      {T::AudioBlocks, TRANS("Log audio blocks: late ones and the slowest, once a second")},
      {T::RenderThreads, TRANS("Log render threads, once a second")},
      {T::Voices, TRANS("Log voices: sounding, the most at once, the pool, once a second")},
      {T::Compression, TRANS("Log compression, once a second")},
      {T::DiskStreaming, TRANS("Log disk streaming: reads and underruns, once a second")},
      {T::Memory, TRANS("Log memory: the samples resident, once a second")}};
  for (const auto& [type, text] : types) {
    auto& b = logTypes_.emplace_back(std::make_unique<juce::ToggleButton>(text));
    b->setToggleState(proc_.logType(type), juce::dontSendNotification);
    b->setTooltip(TRANS("Off by default. Until Masterpiece is closed; in Copy the report too."));
    b->onClick = [this, type = type, btn = b.get()] { proc_.setLogType(type, btn->getToggleState()); };
    addAndMakeVisible(*b);
  }
  releases_.setToggleState(proc_.releaseLogging(), juce::dontSendNotification);
  releases_.setTooltip(TRANS("For a click, a noise or a note that goes on sounding when keys are let go. "
                             "Until Masterpiece is closed."));
  releases_.onClick = [this] { proc_.setReleaseLogging(releases_.getToggleState()); };
  addAndMakeVisible(releases_);
  updates_.setToggleState(proc_.updateCheckEnabled(), juce::dontSendNotification);
  updates_.setTooltip(TRANS("Reads the newest version's number from GitHub and offers its download page "
                            "when it is newer. Nothing about you is sent."));
  updates_.onClick = [this] { proc_.setUpdateCheckEnabled(updates_.getToggleState()); };
  addAndMakeVisible(updates_);
}

int LogPanel::contentHeight() const { return report_.getY() + kReportHeight + 16; }

void LogPanel::resized() {
  auto r = getLocalBounds().reduced(16);
  r.setHeight(1 << 20);  // each row whole: the page scrolls to the last ones
  about_.setBounds(r.removeFromTop(80));
  auto buttons = r.removeFromTop(kMobile ? 40 : 30);
  if (open_.isVisible()) open_.setBounds(buttons.removeFromLeft(180).reduced(0, 1));
  buttons.removeFromLeft(open_.isVisible() ? 8 : 0);
  check_.setBounds(buttons.removeFromLeft(roomFor(check_, 130, buttons.getHeight() - 2)).reduced(0, 1));
  buttons.removeFromLeft(8);
  copy_.setBounds(buttons.removeFromLeft(roomFor(copy_, 140, buttons.getHeight() - 2)).reduced(0, 1));
  buttons.removeFromLeft(8);
  export_.setBounds(buttons.removeFromLeft(roomFor(export_, 170, buttons.getHeight() - 2)).reduced(0, 1));
  buttons.removeFromLeft(8);
  if (send_.isVisible()) send_.setBounds(buttons.removeFromLeft(220).reduced(0, 1));
  if (silentCheck_.isVisible()) silentCheck_.setBounds(buttons.removeFromLeft(190).reduced(0, 1));
  r.removeFromTop(12);
  midi_.setBounds(r.removeFromTop(28));
  for (auto& b : logTypes_) b->setBounds(r.removeFromTop(28));
  releases_.setBounds(r.removeFromTop(28));
  updates_.setBounds(r.removeFromTop(28));
  r.removeFromTop(8);
  live_.setBounds(r.removeFromTop(13 * 16));
  r.removeFromTop(8);
  report_.setBounds(r.withBottom(juce::jmax(r.getY() + kReportHeight, getHeight() - 16)));
}

juce::String LogPanel::streamLatency() const {
  int output = -1;
  if (devices_ != nullptr)
    if (auto* dev = devices_->getCurrentAudioDevice()) output = juce::jmax(0, dev->getOutputLatencyInSamples());
  return proc_.streamLatencyReport(output).joinIntoString("\n");
}

void LogPanel::timerCallback() { live_.setText(streamLatency(), juce::dontSendNotification); }

void LogPanel::shownChanged() {
  if (isShowing()) {
    timerCallback();
    startTimer(500);
  } else {
    stopTimer();
  }
}

void LogPanel::exportDiagnostics() {
  const auto name = "masterpiece-diagnostics-" + juce::Time::getCurrentTime().formatted("%Y-%m-%d-%H%M") + ".zip";
  chooser_ = std::make_unique<juce::FileChooser>(
      TRANS("Export the diagnostics"),
      juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile(name), "*.zip");
  chooser_->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles |
                            juce::FileBrowserComponent::warnAboutOverwriting,
                        [this](const juce::FileChooser& fc) {
                          if (fc.getURLResults().isEmpty()) return;
                          // Only Masterpiece's own files: the logs, and the
                          // settings at the top of its folder.
                          juce::Array<juce::File> files;
                          const auto log = logFile();
                          files.add(log, log.getSiblingFile("masterpiece.previous.log"));
                          for (const auto& f : mp::dataFolder().findChildFiles(juce::File::findFiles, false, "*.xml;*.json"))
                            files.add(f);
                          // Why caches were read, passed over and written,
                          // over more sessions than the two logs hold.
                          if (const auto history = proc_.cacheDirectory().getChildFile("cache-history.txt");
                              history.existsAsFile())
                            files.add(history);
                          const auto report = reportWithLog() + "\n\n" + streamLatency() + "\n";
                          juce::File zip;
                          if (savePicked(fc, ".zip", [&](const juce::File& to) {
                                return MasterpieceProcessor::writeDiagnosticsZip(to, report, files);
                              }, &zip)) {
                            if (zip != juce::File()) zip.revealToUser();
                          } else
                            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                                   TRANS("Export the diagnostics"),
                                                                   TRANS("The file could not be written."));
                        });
}

RemotePanel::RemotePanel(MasterpieceProcessor& p) : proc_(p) {
  const auto& s = proc_.remoteSettings();
  addChildComponent(more_);
  more_.onShow = [this] {
    resized();
    if (auto* page = findParentComponentOfClass<ScrollHost>()) page->fit();
  };
  addAndMakeVisible(heading_);
  styleLabel(heading_, TRANS("Remote control"));
  addAndMakeVisible(enable_);
  enable_.setToggleState(s.enabled, juce::dontSendNotification);
  enable_.setTooltip(TRANS("A page any browser on this network can open to draw stops, press pistons and move "
                           "the shoes, and the API that consoles and scripts use (HTTP, JSON). Off by default. "
                           "While it is on, anyone on this network can open the page; without a token, "
                           "anyone can also change the registration from it."));
  enable_.onClick = [this] { apply(); };
  addAndMakeVisible(write_);
  write_.setToggleState(s.allowChanges, juce::dontSendNotification);
  write_.setTooltip(TRANS("Off, the network can only read: the stops drawn, the levels, the organ loaded."));
  write_.onClick = [this] { apply(); };
  addAndMakeVisible(power_);
  power_.setToggleState(s.allowPowerOff, juce::dontSendNotification);
  power_.setTooltip(TRANS("The quit and power-off commands, for a console with no screen. Refused in the first "
                          "two minutes after Masterpiece starts, so a faulty button cannot shut the computer down "
                          "at every start. Masterpiece saves before it quits."));
  power_.onClick = [this] { apply(); };
  addAndMakeVisible(local_);
  local_.setToggleState(s.thisComputerOnly, juce::dontSendNotification);
  local_.setTooltip(TRANS("The page, the API and OSC answer on this computer only, at 127.0.0.1. No other "
                          "device on the network reaches them, and Windows asks for no firewall rule."));
  local_.onClick = [this] { apply(); };
  addAndMakeVisible(sysex_);
  sysex_.setToggleState(s.sysex, juce::dontSendNotification);
  sysex_.setTooltip(TRANS("For a console with a MIDI cable and no network: requests read on the MIDI inputs, "
                          "replies and changes sent on the console's MIDI output."));
  sysex_.onClick = [this] { apply(); };
  addAndMakeVisible(osc_);
  osc_.setToggleState(s.osc, juce::dontSendNotification);
  osc_.setTooltip(TRANS("For control surfaces and apps that speak OSC, such as TouchOSC, on the UDP port "
                        "beside it."));
  osc_.onClick = [this] { apply(); };
  addAndMakeVisible(oscPortLabel_);
  oscPortLabel_.setText(TRANS("Port"), juce::dontSendNotification);
  addAndMakeVisible(oscPort_);
  oscPort_.setInputRestrictions(5, "0123456789");
  oscPort_.setText(juce::String(s.oscPort), juce::dontSendNotification);
  oscPort_.onReturnKey = oscPort_.onFocusLost = [this] { apply(); };
  addAndMakeVisible(portLabel_);
  portLabel_.setText(TRANS("Port"), juce::dontSendNotification);
  addAndMakeVisible(port_);
  port_.setInputRestrictions(5, "0123456789");
  port_.setText(juce::String(s.port), juce::dontSendNotification);
  port_.onReturnKey = port_.onFocusLost = [this] { apply(); };
  addAndMakeVisible(tokenLabel_);
  tokenLabel_.setText(TRANS("Token"), juce::dontSendNotification);
  addAndMakeVisible(token_);
  token_.setPasswordCharacter(0x2022);
  token_.setText(juce::String::fromUTF8(s.token.c_str()), juce::dontSendNotification);
  token_.setTooltip(TRANS("When set, a change needs it: the web page asks for it under Access, a console "
                          "sends it as Authorization: Bearer and the token. Reading needs none."));
  token_.onReturnKey = token_.onFocusLost = [this] { apply(); };
  addAndMakeVisible(status_);
  status_.setJustificationType(juce::Justification::topLeft);
  addAndMakeVisible(open_);
  open_.onClick = [this] {
    juce::URL("http://localhost:" + juce::String(proc_.remoteSettings().port) + "/").launchInDefaultBrowser();
  };
  timerCallback();
  startTimerHz(1);
}

void RemotePanel::apply() {
  MasterpieceProcessor::RemoteSettings s;
  s.enabled = enable_.getToggleState();
  s.allowChanges = write_.getToggleState();
  s.allowPowerOff = power_.getToggleState();
  s.thisComputerOnly = local_.getToggleState();
  s.port = juce::jlimit(1, 65535, port_.getText().getIntValue() > 0 ? port_.getText().getIntValue() : 8080);
  port_.setText(juce::String(s.port), juce::dontSendNotification);
  s.token = token_.getText().trim().toStdString();
  const auto& now = proc_.remoteSettings();
  s.sysex = sysex_.getToggleState();
  s.sysexUnit = now.sysexUnit;
  s.osc = osc_.getToggleState();
  s.oscPort = juce::jlimit(1, 65535, oscPort_.getText().getIntValue() > 0 ? oscPort_.getText().getIntValue() : 9000);
  oscPort_.setText(juce::String(s.oscPort), juce::dontSendNotification);
  if (s.enabled == now.enabled && s.allowChanges == now.allowChanges && s.port == now.port && s.token == now.token &&
      s.allowPowerOff == now.allowPowerOff && s.thisComputerOnly == now.thisComputerOnly && s.sysex == now.sysex &&
      s.osc == now.osc && s.oscPort == now.oscPort)
    return;
  proc_.setRemoteSettings(s);
  timerCallback();
}

void RemotePanel::timerCallback() {
  status_.setText(proc_.remoteStatus ? proc_.remoteStatus() : juce::String(), juce::dontSendNotification);
  open_.setEnabled(proc_.remoteSettings().enabled);
  if (proc_.displayMode() != shownMode_) more_.onShow();
}

int RemotePanel::contentHeight() const { return (more_.isVisible() ? more_ : open_).getBottom() + 16; }

void RemotePanel::resized() {
  // Simple mode keeps the web console in the browser; MIDI and OSC are for
  // Advanced (#634). Quitting and shutting down stay: Simple mode learns the
  // console's power buttons, and their notice sends the player here (#1368).
  shownMode_ = proc_.displayMode();
  more_.apply({{{}, {}, {&local_, &sysex_, &osc_, &oscPort_, &oscPortLabel_}}});
  auto r = getLocalBounds().reduced(16);
  r.setHeight(1 << 20);
  heading_.setBounds(r.removeFromTop(28));
  r.removeFromTop(6);
  enable_.setBounds(r.removeFromTop(28));
  write_.setBounds(r.removeFromTop(28));
  power_.setBounds(r.removeFromTop(28));
  if (local_.isVisible()) {
    local_.setBounds(r.removeFromTop(28));
    sysex_.setBounds(r.removeFromTop(28));
    auto oscRow = r.removeFromTop(28);
    oscPort_.setBounds(oscRow.removeFromRight(90).reduced(0, 2));
    oscPortLabel_.setBounds(oscRow.removeFromRight(50));
    osc_.setBounds(oscRow);
  }
  r.removeFromTop(6);
  auto row = r.removeFromTop(28);
  portLabel_.setBounds(row.removeFromLeft(60));
  port_.setBounds(row.removeFromLeft(90).reduced(0, 2));
  row.removeFromLeft(20);
  tokenLabel_.setBounds(row.removeFromLeft(60));
  token_.setBounds(row.removeFromLeft(220).reduced(0, 2));
  r.removeFromTop(10);
  status_.setBounds(r.removeFromTop(70));
  open_.setBounds(r.removeFromTop(30).removeFromLeft(200).reduced(0, 1));
  more_.place(r, 28);
  r.removeFromTop(12);
}

DisplayPanel::DisplayPanel(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(heading_);
  styleLabel(heading_, TRANS("Console display"));
  addAndMakeVisible(note_);
  styleNote(note_, TRANS("For a text display fitted to the console: it shows the lines chosen below, sent as "
                         "system exclusive messages to the MIDI output. Prefix 7D sends the Hauptwerk LCD "
                         "message: lines 1 and 2 on the display number, lines 3 and 4 on the next one. "
                         "Another prefix sends one message per line for other hardware."));
  // Wrapped at full size: a Label squeezes a long line before it wraps.
  note_.setMinimumHorizontalScale(1.0f);
  addAndMakeVisible(enable_);
  enable_.onClick = [this] { rebuild(); };

  addAndMakeVisible(idLabel_);
  styleLabel(idLabel_, TRANS("Display number"));
  addAndMakeVisible(id_);
  id_.setRange(0, 16383, 1);
  id_.setValue(0, juce::dontSendNotification);
  id_.onValueChange = [this] { rebuild(); };

  addAndMakeVisible(widthLabel_);
  styleLabel(widthLabel_, TRANS("Characters per line"));
  addAndMakeVisible(width_);
  int wid = 1;
  for (int w : {16, 20, 32, 40}) width_.addItem(juce::String(w), wid++);
  width_.setSelectedId(3, juce::dontSendNotification); // 32, the usual one
  width_.onChange = [this] { rebuild(); };

  // The backlight colour the Hauptwerk message carries (#1656).
  addAndMakeVisible(colourLabel_);
  styleLabel(colourLabel_, TRANS("Colour"));
  addAndMakeVisible(colour_);
  {
    int cid = 1;
    for (const auto& c : {TRANS("Off"), TRANS("White"), TRANS("Red"), TRANS("Green"), TRANS("Yellow"), TRANS("Blue"),
                          TRANS("Magenta"), TRANS("Cyan")})
      colour_.addItem(c, cid++);
  }
  colour_.onChange = [this] { rebuild(); };

  addAndMakeVisible(headerLabel_);
  styleLabel(headerLabel_, TRANS("Sys-ex prefix (hex)"));
  addAndMakeVisible(header_);
  header_.setText("7D", juce::dontSendNotification);
  header_.setInputRestrictions(23, "0123456789abcdefABCDEF ");
  header_.onReturnKey = [this] { rebuild(); };
  header_.onFocusLost = [this] { rebuild(); };

  addAndMakeVisible(linesLabel_);
  styleLabel(linesLabel_, TRANS("Lines"));
  // The fields a jamb display is worth having for. Deliberately short: a
  // player reads this at a glance between pieces, not as a report.
  const juce::String fields[] = {TRANS("(blank)"),   TRANS("Organ"),     TRANS("Temperament"),
                                 TRANS("Pitch"),     TRANS("Transpose"), TRANS("Stops drawn"),
                                 TRANS("Crescendo"), TRANS("Combination set"), TRANS("Combination"),
                                 TRANS("Level"),     TRANS("General")};
  for (size_t i = 0; i < lines_.size(); ++i) {
    lines_[i] = std::make_unique<juce::ComboBox>();
    addAndMakeVisible(*lines_[i]);
    int id = 1;
    for (const auto& f : fields) lines_[i]->addItem(f, id++);
    lines_[i]->onChange = [this] { rebuild(); };
  }
  // The setup as it was left, kept by the processor; out of the box the organ,
  // temperament, pitch and crescendo, so the first send shows it working.
  const auto& setup = proc_.lcdSetup();
  enable_.setToggleState(setup.on, juce::dontSendNotification);
  id_.setValue(setup.displayNumber, juce::dontSendNotification);
  for (int w = 0, item = 1; w < 4; ++w, ++item)
    if (const int widths[] = {16, 20, 32, 40}; widths[w] == setup.width)
      width_.setSelectedId(item, juce::dontSendNotification);
  header_.setText(setup.prefix, juce::dontSendNotification);
  colour_.setSelectedId(juce::jlimit(0, 7, setup.colour) + 1, juce::dontSendNotification);
  showWidth();
  for (size_t i = 0; i < lines_.size(); ++i)
    lines_[i]->setSelectedId(setup.lines[i], juce::dontSendNotification);

  addAndMakeVisible(previewLabel_);
  styleLabel(previewLabel_, TRANS("Display text"));
  addAndMakeVisible(preview_);
  // Monospaced and top-left: the preview is fixed-width lines, and the whole
  // point is that the columns line up the way the glass does. The bars mark
  // where the panel ends, which is what makes a truncation visible.
  preview_.setFont(juce::FontOptions(juce::Font::getDefaultMonospacedFontName(),
                                     13.0f, juce::Font::plain));
  preview_.setJustificationType(juce::Justification::topLeft);

  addAndMakeVisible(send_);
  send_.onClick = [this] { proc_.refreshLcdPanels(); };


  startTimerHz(2);
}

DisplayPanel::~DisplayPanel() { stopTimer(); }

// The Hauptwerk message, prefix 7D, has its own width: two lines of 16.
void DisplayPanel::showWidth() {
  const auto prefix = header_.getText().trim();
  width_.setEnabled(prefix.isNotEmpty() && !prefix.equalsIgnoreCase("7D"));
  colour_.setEnabled(prefix.isEmpty() || prefix.equalsIgnoreCase("7D"));
}

// The setup belongs to the processor, which owns the state a line shows and
// keeps the setup; this only reads it off the boxes.
void DisplayPanel::rebuild() {
  MasterpieceProcessor::LcdSetup s;
  s.on = enable_.getToggleState();
  s.displayNumber = static_cast<int>(id_.getValue());
  const int widths[] = {16, 20, 32, 40};
  s.width = widths[juce::jlimit(0, 3, width_.getSelectedId() - 1)];
  s.prefix = header_.getText().trim();
  s.colour = juce::jlimit(0, 7, colour_.getSelectedId() - 1);
  for (size_t i = 0; i < lines_.size(); ++i) s.lines[i] = juce::jlimit(1, 11, lines_[i]->getSelectedId());
  proc_.setLcdSetup(s);
  showWidth();
}

void DisplayPanel::timerCallback() {
  // The preview. The display itself is sent from the main window, four times
  // a second, whether or not this tab is open.
  if (!enable_.getToggleState()) {
    preview_.setText("", juce::dontSendNotification);
    return;
  }
  juce::String text;
  const LcdState st = proc_.lcdState();
  for (const auto& panel : proc_.lcdPanels().panels())
    for (const auto& line : panel.lines)
      text << "|" << LcdPanels::renderLine(line, st, panel.lineWidth) << "|\n";
  preview_.setText(text, juce::dontSendNotification);
}

int DisplayPanel::contentHeight() const { return preview_.getBottom() + 12; }

void DisplayPanel::resized() {
  auto r = getLocalBounds().reduced(12);
  r.setHeight(1 << 20);
  const int labelW = 170;

  heading_.setBounds(r.removeFromTop(kRow));
  note_.setBounds(r.removeFromTop(wrappedHeight(note_, r.getWidth())));
  enable_.setBounds(r.removeFromTop(kRow).withTrimmedLeft(12));
  r.removeFromTop(kGap);

  auto row = r.removeFromTop(kRow);
  idLabel_.setBounds(row.removeFromLeft(labelW));
  id_.setBounds(row.removeFromLeft(110).reduced(0, 1));
  r.removeFromTop(4);
  row = r.removeFromTop(kRow);
  widthLabel_.setBounds(row.removeFromLeft(labelW));
  width_.setBounds(row.removeFromLeft(110).reduced(0, 1));
  r.removeFromTop(4);
  row = r.removeFromTop(kRow);
  colourLabel_.setBounds(row.removeFromLeft(labelW));
  colour_.setBounds(row.removeFromLeft(110).reduced(0, 1));
  r.removeFromTop(4);
  row = r.removeFromTop(kRow);
  headerLabel_.setBounds(row.removeFromLeft(labelW));
  header_.setBounds(row.removeFromLeft(160).reduced(0, 2));
  row.removeFromLeft(kGap);
  send_.setBounds(row.removeFromLeft(150).reduced(0, 1));

  // Four line pickers, two to a row: four across does not fit the dialog and
  // wrapping them is better than clipping the last one.
  r.removeFromTop(kGap);
  linesLabel_.setBounds(r.removeFromTop(kRow));
  for (size_t i = 0; i < lines_.size(); i += 2) {
    row = r.removeFromTop(kRow).withTrimmedLeft(12);
    lines_[i]->setBounds(row.removeFromLeft(200).reduced(0, 1));
    row.removeFromLeft(kGap);
    lines_[i + 1]->setBounds(row.removeFromLeft(200).reduced(0, 1));
    r.removeFromTop(2);
  }

  r.removeFromTop(kGap);
  previewLabel_.setBounds(r.removeFromTop(kRow));
  preview_.setBounds(r.removeFromTop(kRow * 3).withTrimmedLeft(12));
  r.removeFromTop(kGap);
}

// -------------------------------------------------------------- language

LanguagePanel::LanguagePanel(MasterpieceProcessor& p) : proc_(p) {
  addAndMakeVisible(heading_);
  styleLabel(heading_, TRANS("Language"));
  addAndMakeVisible(language_);
  language_.setTooltip(TRANS("The language changes the next time Masterpiece starts. Names of "
                              "organs, stops and pages stay as the organ gives them."));
  addAndMakeVisible(note_);
  note_.setText(TRANS("Language and font apply at the next start."), juce::dontSendNotification);
  note_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);
  addAndMakeVisible(sizeLabel_);
  styleLabel(sizeLabel_, TRANS("Text size"));
  addAndMakeVisible(size_);
  for (int percent : {100, 115, 130, 150, 175, 200}) size_.addItem(juce::String(percent) + " %", percent);
  size_.setSelectedId(proc_.textSizeSetting(), juce::dontSendNotification);
  size_.setTooltip(TRANS("Scales the text and the controls of every window"));
  size_.onChange = [this] {
    proc_.setTextSizeSetting(size_.getSelectedId());
#if !JUCE_IOS && !JUCE_ANDROID
    juce::Desktop::getInstance().setGlobalScaleFactor(static_cast<float>(size_.getSelectedId()) / 100.0f);
#endif
  };
  addAndMakeVisible(fontLabel_);
  styleLabel(fontLabel_, TRANS("Font"));
  addAndMakeVisible(font_);
  font_.addItem(TRANS("Default"), 1);
  const auto fonts = juce::Font::findAllTypefaceNames();
  for (int i = 0; i < fonts.size(); ++i) font_.addItem(fonts[i], i + 2);
  font_.setSelectedId(fonts.indexOf(proc_.textFontSetting()) + 2, juce::dontSendNotification);
  font_.onChange = [this] { proc_.setTextFontSetting(font_.getSelectedId() == 1 ? juce::String() : font_.getText()); };
  addAndMakeVisible(presetLabel_);
  styleLabel(presetLabel_, TRANS("Style"));
  addAndMakeVisible(preset_);
  preset_.setTooltip(TRANS("A whole style. Change any part below, and keep the result as a style of your own"));
  preset_.onChange = [this] {
    const int id = preset_.getSelectedId();
    if (const auto parts = presetParts(id)) applyParts(*parts, id);
  };
  const auto part = [this](juce::Label& label, const juce::String& text, juce::ComboBox& box,
                           const std::vector<StyleName>& names, const juce::String& tip) {
    addAndMakeVisible(label);
    styleLabel(label, text);
    addAndMakeVisible(box);
    for (size_t i = 0; i < names.size(); ++i) box.addItem(names[i].name, static_cast<int>(i) + 1);
    box.setTooltip(tip);
    box.onChange = [this] { applyParts(chosenParts()); };
  };
  part(coloursLabel_, TRANS("Colours"), colours_, windowColourChoices(),
       TRANS("The colours of every window. High contrast suits low vision"));
  part(controlsLabel_, TRANS("Lists and sliders"), controls_, controlChoices(),
       TRANS("How lists, boxes, sliders and scroll bars draw"));
  part(shapeLabel_, TRANS("Buttons"), shape_, buttonShapeChoices(), TRANS("The shape of the buttons and pistons"));
  part(buttonColoursLabel_, TRANS("Button colours"), buttonColours_, buttonColourChoices(),
       TRANS("The colours of the buttons and pistons"));
  addAndMakeVisible(roundPistons_);
  roundPistons_.setButtonText(TRANS("Round pistons"));
  roundPistons_.setTooltip(TRANS("Generals and divisionals as round pistons"));
  roundPistons_.onClick = [this] { applyParts(chosenParts()); };
  addAndMakeVisible(saveStyle_);
  saveStyle_.setButtonText(TRANS("Save style..."));
  saveStyle_.setTooltip(TRANS("Keeps these parts as a style of your own, in the list of styles"));
  saveStyle_.onClick = [this] { saveStyleAs(); };
  addAndMakeVisible(deleteStyle_);
  deleteStyle_.setButtonText(TRANS("Delete style"));
  deleteStyle_.setTooltip(TRANS("Removes this style of your own from the list"));
  deleteStyle_.onClick = [this] {
    const auto& saved = proc_.savedStyles();
    const auto at = static_cast<size_t>(preset_.getSelectedId() - kSavedStyle);
    if (preset_.getSelectedId() >= kSavedStyle && at < saved.size()) proc_.deleteSavedStyle(saved[at].first);
    showParts(chosenParts());
  };
  showParts(StyleParts::fromString(proc_.styleSetting()));
  language_.addItem(TRANS("System default"), 1);
  language_.addItem("English", 2);
  // Each language is named in itself, so a player who cannot read the current
  // one can still find theirs.
  int id = 3;
  for (const auto& l : availableLanguages()) {
    codes_.push_back(l.code);
    language_.addItem(l.name, id++);
  }
  const auto chosen = proc_.languageSetting();
  int selected = chosen.isEmpty() ? 1 : chosen == "en" ? 2 : 0;
  for (size_t i = 0; i < codes_.size(); ++i)
    if (codes_[i] == chosen) selected = static_cast<int>(i) + 3;
  language_.setSelectedId(selected != 0 ? selected : 1, juce::dontSendNotification);
  language_.onChange = [this] {
    const int sel = language_.getSelectedId();
    proc_.setLanguageSetting(sel == 1 ? juce::String() : sel == 2 ? juce::String("en")
                                                                  : codes_[static_cast<size_t>(sel - 3)]);
  };
}

StyleParts LanguagePanel::chosenParts() const {
  const auto key = [](const juce::ComboBox& box, const std::vector<StyleName>& names) {
    const int i = juce::jlimit(0, static_cast<int>(names.size()) - 1, box.getSelectedId() - 1);
    return juce::String(names[static_cast<size_t>(i)].key);
  };
  StyleParts p;
  p.colours = key(colours_, windowColourChoices());
  p.controls = key(controls_, controlChoices());
  p.buttons = key(shape_, buttonShapeChoices());
  p.buttonColours = key(buttonColours_, buttonColourChoices());
  p.roundPistons = roundPistons_.getToggleState();
  return p;
}

std::optional<StyleParts> LanguagePanel::presetParts(int id) const {
  const auto presets = stylePresets();
  if (id >= 1 && id <= static_cast<int>(presets.size())) return presets[static_cast<size_t>(id - 1)].parts;
  const auto& saved = proc_.savedStyles();
  if (id >= kSavedStyle && static_cast<size_t>(id - kSavedStyle) < saved.size())
    return StyleParts::fromString(saved[static_cast<size_t>(id - kSavedStyle)].second);
  return std::nullopt;
}

void LanguagePanel::showParts(const StyleParts& parts, int prefer) {
  const int before = preset_.getSelectedId();
  preset_.clear(juce::dontSendNotification);
  const auto presets = stylePresets();
  for (size_t i = 0; i < presets.size(); ++i) preset_.addItem(presets[i].name, static_cast<int>(i) + 1);
  const auto& saved = proc_.savedStyles();
  if (!saved.empty()) preset_.addSeparator();
  for (size_t i = 0; i < saved.size(); ++i) preset_.addItem(saved[i].first, kSavedStyle + static_cast<int>(i));
  int shown = 0;
  for (const int id : {prefer, before})
    if (shown == 0 && presetParts(id) == parts) shown = id;
  for (int i = 0; i < preset_.getNumItems() && shown == 0; ++i)
    if (presetParts(preset_.getItemId(i)) == parts) shown = preset_.getItemId(i);
  if (shown != 0) preset_.setSelectedId(shown, juce::dontSendNotification);
  else preset_.setText(TRANS("Custom"), juce::dontSendNotification);
  const auto select = [](juce::ComboBox& box, const std::vector<StyleName>& names, const juce::String& key) {
    box.setSelectedId(1, juce::dontSendNotification);
    for (size_t i = 0; i < names.size(); ++i)
      if (key == names[i].key) box.setSelectedId(static_cast<int>(i) + 1, juce::dontSendNotification);
  };
  select(colours_, windowColourChoices(), parts.colours);
  select(controls_, controlChoices(), parts.controls);
  select(shape_, buttonShapeChoices(), parts.buttons);
  select(buttonColours_, buttonColourChoices(), parts.buttonColours);
  roundPistons_.setToggleState(parts.roundPistons, juce::dontSendNotification);
  deleteStyle_.setEnabled(shown >= kSavedStyle);
}

void LanguagePanel::applyParts(const StyleParts& parts, int prefer) {
  proc_.setStyleSetting(parts.toString());
  applyStyle(parts, proc_.textFontSetting());
  showParts(parts, prefer);
}

void LanguagePanel::saveStyleAs() {
  namePrompt_ = std::make_unique<juce::AlertWindow>(
      TRANS("Save style"), TRANS("A name for these colours and buttons. A style of the same name gives way to them."),
      juce::MessageBoxIconType::NoIcon);
  namePrompt_->addTextEditor("name", preset_.getSelectedId() >= kSavedStyle ? preset_.getText() : juce::String(),
                             TRANS("Name"));
  namePrompt_->addButton(TRANS("Save"), 1, juce::KeyPress(juce::KeyPress::returnKey));
  namePrompt_->addButton(TRANS("Cancel"), 0, juce::KeyPress(juce::KeyPress::escapeKey));
  // The window can close under the question: a load closes it.
  juce::Component::SafePointer<LanguagePanel> self(this);
  namePrompt_->enterModalState(true, juce::ModalCallbackFunction::create([self](int result) {
    if (self == nullptr) return;
    if (result == 1 && self->namePrompt_ != nullptr) self->saveStyle(self->namePrompt_->getTextEditorContents("name").trim());
    self->namePrompt_.reset();
  }));
}

void LanguagePanel::saveStyle(const juce::String& name) {
  if (name.isEmpty()) return;
  const auto parts = chosenParts();
  proc_.saveStyle(name, parts.fullString());
  const auto& saved = proc_.savedStyles();
  int id = 0;
  for (size_t i = 0; i < saved.size(); ++i)
    if (saved[i].first == name) id = kSavedStyle + static_cast<int>(i);
  showParts(parts, id);
}

void LanguagePanel::resized() {
  auto r = getLocalBounds().reduced(16);
  heading_.setBounds(r.removeFromTop(kRow));
  language_.setBounds(r.removeFromTop(kRow).removeFromLeft(260).reduced(0, 1));
  r.removeFromTop(kGap);
  // The four parts' names stand 16 px in.
  const int labelW =
      juce::jmax(columnFor({&sizeLabel_, &fontLabel_, &presetLabel_}, 130, 226),
                 columnFor({&coloursLabel_, &controlsLabel_, &shapeLabel_, &buttonColoursLabel_}, 114, 210) + 16);
  auto row = r.removeFromTop(kRow);
  sizeLabel_.setBounds(row.removeFromLeft(labelW));
  size_.setBounds(row.removeFromLeft(160).reduced(0, 1));
  r.removeFromTop(4);
  row = r.removeFromTop(kRow);
  fontLabel_.setBounds(row.removeFromLeft(labelW));
  font_.setBounds(row.removeFromLeft(260).reduced(0, 1));
  r.removeFromTop(4);
  row = r.removeFromTop(kRow);
  presetLabel_.setBounds(row.removeFromLeft(labelW));
  preset_.setBounds(row.removeFromLeft(260).reduced(0, 1));
  row.removeFromLeft(8);
  saveStyle_.setBounds(row.removeFromLeft(roomFor(saveStyle_, 130, kRow - 2)).reduced(0, 1));
  row.removeFromLeft(4);
  deleteStyle_.setBounds(row.removeFromLeft(roomFor(deleteStyle_, 130, kRow - 2)).reduced(0, 1));
  // The parts, under the style they change.
  for (auto [label, box] : {std::pair{&coloursLabel_, &colours_}, std::pair{&controlsLabel_, &controls_},
                            std::pair{&shapeLabel_, &shape_}, std::pair{&buttonColoursLabel_, &buttonColours_}}) {
    r.removeFromTop(4);
    row = r.removeFromTop(kRow);
    label->setBounds(row.removeFromLeft(labelW).withTrimmedLeft(16));
    box->setBounds(row.removeFromLeft(260).reduced(0, 1));
  }
  r.removeFromTop(4);
  roundPistons_.setBounds(r.removeFromTop(kRow).withTrimmedLeft(labelW).withWidth(260));
  r.removeFromTop(kGap);
  note_.setBounds(r.removeFromTop(kRow));
  r.removeFromTop(kGap);
}

int LanguagePanel::contentHeight() {
  // As resized() lays the rows out: the margin, the heading, the list, text
  // size, font, the style, its four parts and round pistons, the note, and
  // the margin again.
  return 16 + kRow + kRow + kGap + kRow + 4 + kRow + 4 + kRow + 4 * (4 + kRow) + 4 + kRow + kGap + kRow + kGap + 16;
}

// --------------------------------------------------------------- general

GeneralTab::GeneralTab(EnginePanel& general, LanguagePanel& language, LockPanel& lock)
    : general_(general), language_(language), lock_(lock) {
  addAndMakeVisible(lock_);
  addAndMakeVisible(general_);
  addAndMakeVisible(language_);
}

int GeneralTab::place() {
  const int w = getWidth();
  // General lays its rows out from its top whatever its height: at a new
  // width it is laid out tall first, and the height its rows took is then
  // its height. The language rows go under it.
  if (general_.getWidth() != w || general_.getHeight() <= 0) general_.setBounds(0, 0, w, 1 << 15);
  const int h = general_.contentHeight();
  general_.setBounds(0, 0, w, h);
  language_.setBounds(0, h, w, LanguagePanel::contentHeight());
  lock_.setBounds(0, language_.getBottom(), w, LockPanel::contentHeight());
  return h;
}

int GeneralTab::contentHeight() { return place() + LanguagePanel::contentHeight() + LockPanel::contentHeight(); }

void GeneralTab::resized() { place(); }

// --------------------------------------------------------------- window

namespace {
// The tab General settings was last closed on: it opens there again (#591).
juce::String& lastSettingsTab() {
  static juce::String tab;
  return tab;
}
}  // namespace

int TabNamesLook::longestWordWidth(juce::TabBarButton& button, int tabDepth) {
  // The font the tab draws its name in (LookAndFeel_V3::createTabTextLayout).
  const juce::Font font{button.withDefaultMetrics(juce::FontOptions(static_cast<float>(tabDepth) * 0.5f))};
  int longest = 0;
  for (const auto& word : juce::StringArray::fromTokens(button.getButtonText().trim(), " ", ""))
    longest = std::max(longest, juce::GlyphArrangement::getStringWidthInt(font, word));
  return longest + 8;
}

int TabNamesLook::getTabButtonBestWidth(juce::TabBarButton& button, int tabDepth) {
  const int own = FollowingLook::getTabButtonBestWidth(button, tabDepth);
  auto& bar = button.getTabbedButtonBar();
  // As TabbedButtonBar::updateTabPositions counts the bar's length.
  const int overlap = getTabButtonOverlap(tabDepth) + getTabButtonSpaceAroundImage() * 2;
  int wanted = std::max(0, overlap), least = wanted, room = bar.isVertical() ? bar.getHeight() : bar.getWidth();
  for (int i = 0; i < bar.getNumTabs(); ++i)
    if (auto* tab = bar.getTabButton(i)) {
      const int w = FollowingLook::getTabButtonBestWidth(*tab, tabDepth);
      wanted += w - overlap;
      least += std::min(w, longestWordWidth(*tab, tabDepth)) - overlap;
    }
  if (wanted <= room) return own;
  const int floor = std::min(own, longestWordWidth(button, tabDepth));
  if (least >= room || wanted == least) return floor;
  // The bar's length past the words, shared as each name wants more.
  return floor + (own - floor) * (room - least) / (wanted - least);
}

TabHelpButton::TabHelpButton(juce::TabbedComponent& tabs, std::map<juce::String, juce::String> pages,
                             juce::String fallback)
    : juce::TextButton("?"), tabs_(tabs), pages_(std::move(pages)), fallback_(std::move(fallback)) {
  setTooltip(TRANS("Help: this tab in the manual"));
  setTitle(TRANS("Help"));
  onClick = [this] {
    const auto* sections = dynamic_cast<const SectionTabs*>(&tabs_);
    const auto it = pages_.find(sections != nullptr ? sections->currentTab() : tabs_.getCurrentTabName());
    juce::URL(juce::String(kDocumentationUrl) + (it != pages_.end() ? it->second : fallback_))
        .launchInDefaultBrowser();
  };
}

void TabHelpButton::place() {
  auto& bar = tabs_.getTabbedButtonBar();
  const auto area = bar.getBounds();
  const int side = area.getHeight();
  bar.setBounds(area.withTrimmedRight(side));
  setBounds(tabs_.getBounds().getX() + area.getRight() - side + 3, tabs_.getBounds().getY() + area.getY() + 3,
            side - 6, side - 6);
  toFront(false);
}

// --------------------------------------------------------- sample loading

SampleLoadingPage::SampleLoadingPage(MasterpieceProcessor& p)
    : proc_(p), panel_(p, EnginePanel::Part::Loading), frame_(body_, SettingScope::AllOrgans) {
  addAndMakeVisible(frame_);
  const auto organ = [this] { return proc_.loadedOrganFile() != juce::File(); };
  frame_.addAction(TRANS("Save for all organs"),
                   TRANS("Every organ with no copy of its own loads with these settings from now on, new organs included"),
                   [this] {
                     saveForAll();
                     return true;
                   });
  frame_.addAction(TRANS("Save for this organ"), TRANS("The organ loaded keeps these settings as a copy of its own"),
                   [this] { return proc_.saveLoadingForOrgan(); }, organ);
  frame_.addAction(
      TRANS("Delete this organ's copy"), TRANS("The organ loaded goes back to the settings every organ shares"),
      [this] {
        if (!proc_.deleteOwnLoading()) return false;
        panel_.showCurrent();
        return true;
      },
      [this] { return proc_.organHasOwnLoading(); }, TRANS("Deleted"));
  frame_.followCopy([this] { return proc_.organHasOwnLoading(); });
}

SampleLoadingPage::~SampleLoadingPage() {
  // Changes left without a Save are kept, not lost: as the copy of the organ
  // loaded, or with none loaded for every organ.
  if (proc_.loadedOrganFile() != juce::File()) proc_.markSettingsDirty();
  else if (proc_.loadingDiffersFromShared()) proc_.saveLoadingForAll();
}

void SampleLoadingPage::saveForAll() {
  proc_.saveLoadingForAll();
  // Organs with a copy of their own keep it, unless the player says otherwise
  // here (#1774).
  const int own = proc_.organsWithOwnLoading();
  if (own == 0) return;
  juce::Component::SafePointer<SampleLoadingPage> self(this);
  juce::AlertWindow::showAsync(
      juce::MessageBoxOptions()
          .withIconType(juce::MessageBoxIconType::QuestionIcon)
          .withTitle(TRANS("Save for all organs"))
          .withMessage(TRANS("Organs with their own copy of these settings: %1.\n\nKeep copies: these organs do not change.\n"
                             "Delete copies: these organs load with the settings for all organs from now on.\n\n"
                             "MIDI, combinations and voicing do not change.")
                           .replace("%1", juce::String(own)))
          .withButton(TRANS("Keep copies"), 0)
          .withButton(TRANS("Delete copies"), 1)
          .withAssociatedComponent(this),
      [self](int button) {
        // Escape answers 0, as Keep copies does.
        if (self != nullptr && button == 1) self->proc_.useDefaultLoadingForEveryOrgan();
      });
}

void askCacheRebuild(std::function<void()> reload, std::function<void()> reopen) {
  juce::AlertWindow::showAsync(
      juce::MessageBoxOptions()
          .withIconType(juce::MessageBoxIconType::QuestionIcon)
          .withTitle(TRANS("Rebuild the sample cache?"))
          .withMessage(TRANS("This changes the samples the cache holds. The organ is loaded again "
                             "now, and its cache is built anew."))
          .withButton(juce::MessageBoxButtonOptions(TRANS("Rebuild and load again"), 1).withPreferredAction())
          .withButton(juce::MessageBoxButtonOptions(TRANS("Back to settings"), 0)
                          .withRole(juce::MessageBoxButtonRole::cancel)),
      [reload = std::move(reload), reopen = std::move(reopen)](int result) {
        if (result == 1) {
          if (reload) reload();
        } else if (reopen) {
          reopen();
        }
      });
}

// ------------------------------------------------------- the Settings window

std::vector<std::pair<juce::String, juce::StringArray>> SettingsWindow::sections(bool standalone) {
  std::vector<std::pair<juce::String, juce::StringArray>> out;
  out.push_back({TRANS("General"), {}});
  juce::StringArray audio;
  if (standalone) audio.add(TRANS("Device"));
  audio.addArray({TRANS("Outputs"), TRANS("Speaker groups"), TRANS("Output EQ"),
                  TRANS("Crossovers"), TRANS("EQ for all organs")});
  out.push_back({TRANS("Audio"), audio});
  out.push_back({TRANS("Performance"), {}});
  juce::StringArray midi;
  if (standalone) midi.addArray({TRANS("Keyboards"), TRANS("Pedals")});
  midi.addArray({TRANS("Program buttons"), TRANS("Combination buttons")});
  if (standalone) midi.add(TRANS("Console MIDI"));
  midi.addArray({TRANS("Console display"), TRANS("Controllers")});
  out.push_back({TRANS("MIDI"), midi});
  out.push_back({TRANS("Sample loading"), {}});
  if (standalone) out.push_back({TRANS("Remote control"), {}});
  out.push_back({TRANS("Diagnostics"), {}});
  return out;
}

SettingsWindow::SettingsWindow(MasterpieceProcessor& p, juce::AudioDeviceManager* devices)
    : proc_(p),
      speakerChannels_([&p] { return makeSpeakerChannelsPanel(p); },
                       [&p] { return juce::String(static_cast<int>(p.mixer().buses.size())); }),
      outputs_(p, MixerPanel::Part::Outputs),
      speakerGroups_([&p] { return makeSpeakerGroupsPanel(p); },
                     [&p] {
                       juce::String s;
                       for (const auto& b : p.mixer().buses) s << b.id.value << juce::String(b.name) << ";";
                       return s;
                     }),
      outputEq_([&p] { return makeOutputEqPanel(p, 1); }, [&p] { return outputsSignature(p); }),
      crossover_([&p] { return makeCrossoverPanel(p); }, [&p] { return outputsSignature(p); }, 0, true),
      programButtons_(p, MidiListPanel::Of::ProgramButtons),
      combinationButtons_(p, MidiListPanel::Of::CombinationButtons),
      sharedButtons_(p.sharedCombinationButtons()),
      controllers_([&p]() -> std::unique_ptr<juce::Component> { return std::make_unique<ControllersPanel>(p); },
                   [&p] { return organSignature(p); }),
      performance_(p, EnginePanel::Part::Performance),
      general_(p, EnginePanel::Part::General),
      language_(p),
      lock_(p),
      loading_(p),
      display_(p),
      log_(p, devices) {
  proc_.readConsoleMidi();
  addAndMakeVisible(tabs_);
  tabs_.setNamesLook(&tabNamesLook_);
  // Every page here reaches all organs, says so, and has its Save (D#1214).
  const auto framed = [this](juce::Component& content) -> ScopedTab& {
    scoped_.push_back(std::make_unique<ScopedTab>(content, SettingScope::AllOrgans));
    return *scoped_.back();
  };
  const auto saved = [this, framed](juce::Component& content) -> juce::Component& {
    auto& frame = framed(content);
    frame.addAction(TRANS("Save"), TRANS("Keeps these settings now, for every organ"),
                    [this] { return proc_.saveProgramSettings(); });
    return frame;
  };
  // General first: its display mode decides what every other tab shows. The
  // language, text size and font are part of it (they were Preferences).
  tabs_.addPage(TRANS("General"), saved(generalScroll_));
  // Then the sound: the device, and the outputs every organ plays through.
  const auto audio = TRANS("Audio");
  if (devices != nullptr) {
    auto panel = std::make_unique<AudioSettingsPanel>(*devices, p);
    auto* device = panel.get();
    audio_ = std::move(panel);
    // The compressor and the limiter make the tab taller than the window.
    audioScroll_ = std::make_unique<ScrollHost>(*audio_, 0, [device] { return device->contentHeight(); });
    tabs_.addPage(audio, TRANS("Device"), saved(*audioScroll_));
  }
  // One page: how many outputs, each one's channels, and their faders.
  outputs_.setMiddle(speakerChannels_, [this] { return speakerChannels_.naturalHeight(); });
  speakerChannels_.onBuilt = [this] { outputsScroll_.fit(); };
  tabs_.addPage(audio, TRANS("Outputs"), saved(outputsScroll_));
  tabs_.addPage(audio, TRANS("Speaker groups"), saved(speakerGroups_));
  tabs_.addPage(audio, TRANS("Output EQ"), saved(outputEq_));
  tabs_.addPage(audio, TRANS("Crossovers"), saved(crossover_));
  defaultEq_ = makeEqForAllOrgans(p);
  defaultEqScroll_ = std::make_unique<ScrollHost>(*defaultEq_, VoicingEqPanel::kLeastHeightForAll);
  tabs_.addPage(audio, TRANS("EQ for all organs"), saved(*defaultEqScroll_));
  tabs_.addPage(TRANS("Performance"), saved(performanceScroll_));
  // Then MIDI: what the console has, then what each part of it does.
  const auto midi = TRANS("MIDI");
  if (devices != nullptr) {
    midi_ = std::make_unique<MidiPanel>(p, *devices, MidiPanel::Part::Console);
    midiScroll_ = std::make_unique<ScrollHost>(*midi_, 0, [this] { return midi_->contentHeight(); });
    tabs_.addPage(midi, TRANS("Keyboards"), saved(*midiScroll_));
    pedals_ = std::make_unique<MidiPanel>(p, *devices, MidiPanel::Part::Pedals);
    pedalsScroll_ = std::make_unique<ScrollHost>(*pedals_, 0, [this] { return pedals_->contentHeight(); });
    tabs_.addPage(midi, TRANS("Pedals"), saved(*pedalsScroll_));
  }
  tabs_.addPage(midi, TRANS("Program buttons"), saved(programButtons_));
  {
    // The console's, or a copy of the organ's own.
    auto& frame = framed(combinationButtons_);
    frame.addAction(TRANS("Save for all organs"),
                    TRANS("Every organ with no copy of its own answers these buttons, new organs included"), [this] {
                      if (!proc_.saveCombinationButtonsForAll()) return false;
                      sharedButtons_ = proc_.sharedCombinationButtons();
                      return true;
                    });
    frame.addAction(
        TRANS("Save for this organ"), TRANS("The organ loaded keeps these buttons as a copy of its own"),
        [this] { return proc_.saveCombinationButtonsForOrgan(sharedButtons_); },
        [this] { return proc_.loadedOrganFile() != juce::File(); });
    frame.addAction(
        TRANS("Delete this organ's copy"), TRANS("The organ loaded goes back to the buttons every organ shares"),
        [this] {
          if (!proc_.deleteOwnCombinationButtons()) return false;
          sharedButtons_ = proc_.sharedCombinationButtons();
          return true;
        },
        [this] { return proc_.organHasOwnCombinationButtons(); }, TRANS("Deleted"));
    frame.followCopy([this] { return proc_.organHasOwnCombinationButtons(); });
    tabs_.addPage(midi, TRANS("Combination buttons"), frame);
  }
  if (devices != nullptr) {
    events_ = std::make_unique<MidiPanel>(p, *devices, MidiPanel::Part::Events);
    eventsScroll_ = std::make_unique<ScrollHost>(*events_, 0, [this] { return events_->contentHeight(); });
    tabs_.addPage(midi, TRANS("Console MIDI"), saved(*eventsScroll_));
  }
  tabs_.addPage(midi, TRANS("Console display"), saved(displayScroll_));
  {
    // A pad works this organ's stops as well as the program's buttons.
    scoped_.push_back(std::make_unique<ScopedTab>(
        controllers_, SettingScope::AllOrgans,
        TRANS("The device is the same on every organ; the stops on its pads are saved for the organ loaded")));
    scoped_.back()->addAction(TRANS("Save"), TRANS("Keeps these settings now"),
                              [this] { return proc_.saveProgramSettings(); });
    tabs_.addPage(midi, TRANS("Controllers"), *scoped_.back());
  }
  tabs_.addPage(TRANS("Sample loading"), loading_);
  // Only where the program runs the server: the standalone program sets
  // remoteStatus; a plugin does not.
  if (p.remoteStatus) {
    remote_ = std::make_unique<RemotePanel>(p);
    remoteScroll_ = std::make_unique<ScrollHost>(*remote_, 0, [this] { return remote_->contentHeight(); });
    tabs_.addPage(TRANS("Remote control"), saved(*remoteScroll_));
  }
  tabs_.addPage(TRANS("Diagnostics"), saved(logScroll_));
  const juce::String page = "guide/general-settings.html#";
  help_ = std::make_unique<TabHelpButton>(
      tabs_,
      std::map<juce::String, juce::String>{{TRANS("General"), page + "general"},
                                           {TRANS("Device"), page + "audio"},
                                           {TRANS("Outputs"), page + "outputs"},
                                           {TRANS("Speaker groups"), page + "speaker-groups"},
                                           {TRANS("Output EQ"), page + "output-eq"},
                                           {TRANS("Crossovers"), page + "crossovers"},
                                           {TRANS("EQ for all organs"), page + "eq-for-all-organs"},
                                           {TRANS("Performance"), page + "performance"},
                                           {TRANS("Keyboards"), page + "keyboards"},
                                           {TRANS("Pedals"), page + "pedals"},
                                           {TRANS("Program buttons"), page + "program-buttons"},
                                           {TRANS("Combination buttons"), page + "combination-buttons"},
                                           {TRANS("Console MIDI"), page + "messages-to-the-console"},
                                           {TRANS("Console display"), page + "console-display"},
                                           {TRANS("Controllers"), page + "controllers"},
                                           {TRANS("Sample loading"), page + "sample-loading"},
                                           {TRANS("Remote control"), page + "remote-control"},
                                           {TRANS("Diagnostics"), page + "diagnostics"}},
      "guide/general-settings.html");
  addAndMakeVisible(*help_);
  if (lastSettingsTab().isNotEmpty()) showTab(lastSettingsTab());
  // Wide enough for every tab's name in full; the tabs scroll when taller.
  setSize(960, 600);
}

SettingsWindow::~SettingsWindow() {
  lastSettingsTab() = tabs_.currentTab();
  // A slider moved writes nothing by itself: what was set here is kept.
  proc_.saveProgramSettings();
  // Posted, not called: the window is still being torn down here.
  if (onClosed) {
    juce::MessageManager::callAsync(std::move(onClosed));
  } else if (onReload && !closingForLoad() && loading_.panel().cacheRebuildPending()) {
    // A change that rebuilds the cache: asked now, once, for all of them.
    juce::MessageManager::callAsync(
        [reload = std::move(onReload), reopen = std::move(onReopen)] { askCacheRebuild(reload, reopen); });
  }
}

void SettingsWindow::showTab(const juce::String& name) { tabs_.showTab(name); }

void SettingsWindow::paint(juce::Graphics& g) { g.fillAll(windowBackground()); }
void SettingsWindow::resized() {
  tabs_.setBounds(getLocalBounds());
  if (help_ != nullptr) help_->place();
}

} // namespace mp::ui
