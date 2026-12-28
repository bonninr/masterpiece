#include "LoadingDialog.h"
#include "Styles.h"

namespace mp::ui {

LoadingDialog::LoadingDialog(MasterpieceProcessor& proc,
                             const juce::String& organName)
    : proc_(proc), bar_(barValue_) {
  addAndMakeVisible(title_);
  title_.setText(organName, juce::dontSendNotification);
  title_.setFont(juce::Font(juce::FontOptions(18.0f)));
  title_.setColour(juce::Label::textColourId, juce::Colours::white);

  addAndMakeVisible(phase_);
  phase_.setColour(juce::Label::textColourId, juce::Colours::lightgrey);

  addAndMakeVisible(detail_);
  detail_.setFont(juce::Font(juce::FontOptions(12.0f)));
  detail_.setColour(juce::Label::textColourId, juce::Colours::grey);

  addAndMakeVisible(bar_);
  // JUCE draws a moving barber-pole for a negative value, which is the honest
  // display while a phase has nothing countable to report.
  barValue_ = -1.0;

  addChildComponent(background_);
  background_.onClick = [this] {
    if (onDone) onDone();
  };

  addAndMakeVisible(cancel_);
  cancel_.onClick = [this] {
    if (cancelling_) return;
    if (filling_) {
      cancelling_ = true;
      proc_.stopLoadingSamples();
      if (onDone) onDone();
      return;
    }
    // While the cache is saved, the organ is loaded: the button opens it
    // without the cache.
    if (proc_.loadProgress().phase.load() == LoadProgress::Phase::SavingCache) {
      cancelling_ = true;
      cancel_.setEnabled(false);
      detail_.setText(TRANS("The organ opens without its cache"), juce::dontSendNotification);
      proc_.skipCacheSave();
      return;
    }
    cancelling_ = true;
    // The button stays visible but stops responding: pressing Cancel twice
    // cannot make the load stop sooner, and a dead-looking button invites a
    // second press.
    cancel_.setEnabled(false);
    cancel_.setButtonText(TRANS("Cancelling..."));
    detail_.setText(TRANS("Finishing the file it is reading"),
                    juce::dontSendNotification);
    if (onCancel) onCancel();
  };

  timerCallback();
  startTimerHz(10);
}

LoadingDialog::~LoadingDialog() {
  stopTimer();
  if (onClosed) onClosed();
}

// LoadProgress is below the interface and has no translations of its own, so
// the words for each phase are given here.
static juce::String phaseText(LoadProgress::Phase p) {
  switch (p) {
    case LoadProgress::Phase::OpeningArchive:    return TRANS("Opening the archive");
    case LoadProgress::Phase::ReadingArchive:    return TRANS("Reading the archive");
    case LoadProgress::Phase::ExtractingArchive: return TRANS("Extracting definitions and artwork");
    case LoadProgress::Phase::ReadingDefinition: return TRANS("Reading the organ definition");
    case LoadProgress::Phase::BuildingWind:      return TRANS("Building the wind model");
    case LoadProgress::Phase::WiringConsole:     return TRANS("Wiring the console");
    case LoadProgress::Phase::FindingSamples:    return TRANS("Finding the samples");
    case LoadProgress::Phase::ReadingCache:      return TRANS("Loading samples from the cache");
    case LoadProgress::Phase::LoadingSamples:    return TRANS("Loading samples");
    case LoadProgress::Phase::SavingCache:       return TRANS("Creating the sample cache");
    case LoadProgress::Phase::Preparing:         return TRANS("Preparing to play");
    case LoadProgress::Phase::BuildingConsole:   return TRANS("Building the console");
    case LoadProgress::Phase::Done:              return TRANS("Ready");
    case LoadProgress::Phase::Cancelled:         return TRANS("Cancelled");
    case LoadProgress::Phase::Failed:            return TRANS("Failed");
    case LoadProgress::Phase::Idle:              break;
  }
  return {};
}

// Whole seconds are noise on a multi-minute estimate; "about 4 minutes" is
// both truer and easier to read than "4:07 remaining" that is wrong by a
// minute either way.
static juce::String humanise(double secs) {
  if (secs < 45.0) return TRANS("less than a minute");
  const int mins = static_cast<int>(secs / 60.0 + 0.5);
  if (mins <= 1) return TRANS("about a minute");
  return TRANS("about %1 minutes").replace("%1", juce::String(mins));
}

juce::String LoadingDialog::estimateRemaining() {
  const auto& p = proc_.loadProgress();
  const int done = p.done.load(std::memory_order_relaxed);
  const int total = p.total.load(std::memory_order_relaxed);
  if (total <= 0 || done <= 0) return {};

  const double elapsed =
      (juce::Time::getMillisecondCounterHiRes() - phaseStartMs_) / 1000.0;
  // Below a couple of percent the rate is dominated by whatever the OS had
  // cached, and the estimate swings by minutes. Saying nothing is better than
  // saying something that will be contradicted in five seconds.
  if (elapsed < 3.0 || done < total / 50) return {};

  const double perItem = elapsed / static_cast<double>(done);
  const double raw = perItem * static_cast<double>(total - done);

  // Exponential smoothing, and only ever toward the new value: a load that
  // hits a slow patch should let the estimate rise rather than pretend.
  etaSeconds_ = etaSeconds_ < 0.0 ? raw : etaSeconds_ * 0.85 + raw * 0.15;
  return humanise(etaSeconds_);
}

void LoadingDialog::showFilling() {
  filling_ = true;
  phase_.setText(proc_.migratesCache() ? TRANS("You can play now with low polyphony. The sample cache is migrating.")
                                       : TRANS("You can play now with low polyphony. The other pipes are still loading."),
                 juce::dontSendNotification);
  phase_.setColour(juce::Label::textColourId, juce::Colours::white);
  cancel_.setButtonText(TRANS("Cancel"));
  cancel_.setEnabled(true);
  background_.setVisible(true);
  resized();
  timerCallback();
}

void LoadingDialog::timerCallback() {
  if (filling_) {
    const auto coming = proc_.samplesFilling();
    if (coming.samples == 0) {
      // The callback deletes this window: nothing of it is touched after.
      if (const auto done = onDone) juce::MessageManager::callAsync(done);
      stopTimer();
      return;
    }
    barValue_ = 1.0 - static_cast<double>(coming.bytes) / static_cast<double>(std::max<int64_t>(1, coming.bytesTotal));
    detail_.setColour(juce::Label::textColourId, juce::Colours::grey);
    detail_.setText(TRANS("%1 of %2 samples")
                        .replace("%1", juce::String(coming.samplesTotal - coming.samples))
                        .replace("%2", juce::String(coming.samplesTotal)),
                    juce::dontSendNotification);
    return;
  }
  const auto& p = proc_.loadProgress();
  const auto phase = p.phase.load(std::memory_order_acquire);

  // Each phase is timed from when it starts, because the rate of one says
  // nothing about the rate of the next.
  if (phase != lastPhase_) {
    lastPhase_ = phase;
    phaseStartMs_ = juce::Time::getMillisecondCounterHiRes();
    etaSeconds_ = -1.0;
  }
  // A cancel holds its own words while the reading winds down. Past the
  // samples, the steps that follow are named again: they run whether or not
  // the load was cancelled, and on a large organ they take seconds.
  const bool afterSamples =
      phase == LoadProgress::Phase::Preparing || phase == LoadProgress::Phase::BuildingConsole;
  if (!cancelling_ || afterSamples)
    phase_.setText(proc_.migratesCache() && (phase == LoadProgress::Phase::LoadingSamples || phase == LoadProgress::Phase::SavingCache)
                       ? TRANS("Migrating the sample cache")
                       : phaseText(phase),
                   juce::dontSendNotification);

  const double f = p.fraction();
  barValue_ = f;  // negative keeps the bar indeterminate rather than faking 0%

  // Amber only while the samples load and will not fit.
  if (phase != LoadProgress::Phase::LoadingSamples)
    detail_.setColour(juce::Label::textColourId, juce::Colours::grey);
  if (phase == LoadProgress::Phase::LoadingSamples || phase == LoadProgress::Phase::ReadingCache) {
    const int done = p.done.load(std::memory_order_relaxed);
    const int total = p.total.load(std::memory_order_relaxed);
    if (!cancelling_ && total > 0) {
      juce::String text = TRANS("%1 of %2 samples")
                              .replace("%1", juce::String(done))
                              .replace("%2", juce::String(total));
      const auto eta = estimateRemaining();
      if (eta.isNotEmpty()) text += "   -   " + TRANS("%1 left").replace("%1", eta);
      // The whole load at the mean sample so far, against the memory it may
      // take, all through the load; in amber while it does not fit, with time
      // to cancel and choose 16-bit samples, streamed releases or compression
      // rather than meet the stop.
      bool short_ = false;
      if (phase == LoadProgress::Phase::LoadingSamples) {
        const int64_t need = p.projectedBytes(), room = p.roomBytes();
        if (need > 0 && room > 0) {
          const double gb = 1024.0 * 1024.0 * 1024.0;
          text += "   -   " + TRANS("projected memory %1 GB, available %2 GB")
                                    .replace("%1", juce::String(static_cast<double>(need) / gb, 1))
                                    .replace("%2", juce::String(static_cast<double>(room) / gb, 1));
          short_ = need > room;
        }
      }
      detail_.setColour(juce::Label::textColourId, short_ ? juce::Colour(0xffe8a33d) : juce::Colours::grey);
      detail_.setText(text, juce::dontSendNotification);
    }
  } else if (phase == LoadProgress::Phase::SavingCache) {
    if (cancel_.getButtonText() != TRANS("Skip cache")) cancel_.setButtonText(TRANS("Skip cache"));
    if (!cancelling_) {
      const double mb = 1024.0 * 1024.0;
      const auto done = static_cast<double>(proc_.cacheBytesDone());
      const auto total = static_cast<double>(proc_.cacheBytesTotal());
      const double elapsed = (juce::Time::getMillisecondCounterHiRes() - phaseStartMs_) / 1000.0;
      juce::String text = TRANS("%1 of %2 MB written")
                              .replace("%1", juce::String(static_cast<int>(done / mb)))
                              .replace("%2", juce::String(static_cast<int>(total / mb)));
      if (elapsed > 1.5 && done > 0.0) {
        const double rate = done / elapsed;
        text += "   -   " + TRANS("%1 MB/s").replace("%1", juce::String(static_cast<int>(rate / mb)));
        if (elapsed > 3.0 && total > done) {
          const double raw = (total - done) / rate;
          etaSeconds_ = etaSeconds_ < 0.0 ? raw : etaSeconds_ * 0.85 + raw * 0.15;
          text += "   -   " + TRANS("%1 left").replace("%1", humanise(etaSeconds_));
        }
      }
      detail_.setText(text, juce::dontSendNotification);
    }
  } else if (!cancelling_ && (phase == LoadProgress::Phase::ReadingArchive ||
                              phase == LoadProgress::Phase::ExtractingArchive)) {
    const juce::String percent = juce::String(static_cast<int>(f * 100.0));
    detail_.setText(f >= 0.0 ? (phase == LoadProgress::Phase::ReadingArchive
                                    ? TRANS("%1% of archive scanned")
                                    : TRANS("%1% of files processed")).replace("%1", percent)
                            : juce::String(TRANS("This may take a few minutes")),
                    juce::dontSendNotification);
  } else if (phase == LoadProgress::Phase::Preparing) {
    // Seconds of work on a large set, after the last sample: named step by
    // step, with the time it has taken so far, so the window never sits
    // still looking stuck.
    const int count = p.stepCount.load(std::memory_order_relaxed);
    juce::String text;
    switch (p.step.load(std::memory_order_acquire)) {
      case LoadProgress::Step::LettingGo:    text = TRANS("Letting the previous organ go"); break;
      case LoadProgress::Step::Voices:
      case LoadProgress::Step::Audio:
        text = count > 0 ? TRANS("Setting up %1 voices").replace("%1", juce::String(count))
                         : TRANS("Setting up the voices");
        break;
      case LoadProgress::Step::Releases:     text = TRANS("Checking the releases"); break;
      case LoadProgress::Step::Ranks:        text = TRANS("Checking which stops have samples"); break;
      case LoadProgress::Step::Combinations: text = TRANS("Restoring the combinations"); break;
      case LoadProgress::Step::None:         break;
    }
    const double elapsed = (juce::Time::getMillisecondCounterHiRes() - phaseStartMs_) / 1000.0;
    if (elapsed >= 2.0)
      text += (text.isEmpty() ? juce::String() : juce::String("   -   ")) +
              TRANS("%1 s").replace("%1", juce::String(static_cast<int>(elapsed)));
    detail_.setText(text, juce::dontSendNotification);
  } else if (!cancelling_ || afterSamples) {
    // Every other phase counts nothing, and inventing a number would be a lie
    // the next phase immediately contradicts. The phase line carries the
    // meaning; this one stays empty rather than holding the last phase's
    // sample count while something else entirely is happening.
    detail_.setText("", juce::dontSendNotification);
  }
}

void LoadingDialog::refreshNow() {
  timerCallback();
  repaint();
  if (auto* peer = getPeer()) peer->performAnyPendingRepaintsNow();
}

void LoadingDialog::paint(juce::Graphics& g) {
  g.fillAll(windowBackground());
}

void LoadingDialog::resized() {
  auto r = getLocalBounds().reduced(18);
  title_.setBounds(r.removeFromTop(28));
  r.removeFromTop(2);
  phase_.setBounds(r.removeFromTop(22));
  r.removeFromTop(8);
  bar_.setBounds(r.removeFromTop(22));
  r.removeFromTop(6);
  detail_.setBounds(r.removeFromTop(20));
  auto foot = r.removeFromBottom(30);
  cancel_.setBounds(foot.removeFromRight(120).reduced(2, 2));
  background_.setBounds(foot.removeFromRight(190).reduced(2, 2));
}

}  // namespace mp::ui
