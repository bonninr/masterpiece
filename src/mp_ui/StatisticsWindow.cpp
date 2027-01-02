// SPDX-License-Identifier: GPL-3.0-only
#include "StatisticsWindow.h"

#include <algorithm>
#include <cmath>

#include "Mobile.h"
#include "Styles.h"

namespace mp::ui {

namespace {

const juce::Colour kBackground(0xff15171c);
const juce::Colour kTrack(0xff2a2f3a);
const juce::Colour kDim(0xff8a93a3);
const juce::Colour kText(0xffe6e8ec);
const juce::Colour kLow(0xff5cc77a);
const juce::Colour kMid(0xffe0a050);
const juce::Colour kHigh(0xffe06050);

constexpr int kWidth = 560;
constexpr int kPad = 14;
constexpr int kRow = 20;

juce::Colour colourFor(float share) { return share < 0.6f ? kLow : (share < 0.85f ? kMid : kHigh); }

juce::String percent(double x) { return juce::String(juce::roundToInt(x)) + "%"; }

juce::String megabytes(uint64_t bytes) {
  const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
  return mb >= 10240.0 ? juce::String(mb / 1024.0, 1) + " GB" : juce::String(juce::roundToInt(mb)) + " MB";
}

// A labelled bar across the row: the label, the bar, the figure.
void bar(juce::Graphics& g, juce::Rectangle<int> row, const juce::String& label, float share,
         const juce::String& figure) {
  g.setColour(tone(kDim));
  g.drawText(label, row.removeFromLeft(130), juce::Justification::centredLeft);
  g.setColour(tone(kText));
  g.drawText(figure, row.removeFromRight(110), juce::Justification::centredRight);
  const auto track = row.reduced(4, 5).toFloat();
  g.setColour(tone(kTrack));
  g.fillRoundedRectangle(track, 2.0f);
  g.setColour(tone(colourFor(share)));
  g.fillRoundedRectangle(track.withWidth(track.getWidth() * juce::jlimit(0.0f, 1.0f, share)), 2.0f);
}

void heading(juce::Graphics& g, juce::Rectangle<int>& area, const juce::String& text) {
  area.removeFromTop(6);
  g.setColour(tone(kText));
  g.setFont(juce::FontOptions(15.0f, juce::Font::bold));
  g.drawText(text, area.removeFromTop(kRow + 2), juce::Justification::centredLeft);
  g.setFont(juce::FontOptions(13.0f));
}

}  // namespace

StatisticsPanel::StatisticsPanel(MasterpieceProcessor& p) : proc_(p) {
  setOpaque(true);
  setSize(kWidth, 560);
  startTimerHz(4);
}

StatisticsPanel::~StatisticsPanel() { follow(false); }

void StatisticsPanel::follow(bool on) {
  if (on == on_) return;
  on_ = on;
  proc_.setLiveStats(on);
  if (!on) return;
  // Opened: the counts start from here.
  system_ = readSystemStats();
  engine_ = proc_.liveReading();
  base_ = engine_.blocks;
  sinceOpen_ = {};
  at_ = juce::Time::getHighResolutionTicks();
}

void StatisticsPanel::timerCallback() {
  follow(isShowing());
  if (!on_) return;
  const auto system = readSystemStats();
  const bool loading = proc_.organLoading();
  auto engine = proc_.liveReading();
  if (loading) engine.workerBusyNs = engine_.workerBusyNs;  // made anew: their bars stand still
  const juce::int64 now = juce::Time::getHighResolutionTicks();
  const double wallNs = juce::Time::highResolutionTicksToSeconds(now - at_) * 1e9;

  cores_ = coreLoads(system_, system);
  workers_.clear();
  if (engine.workerBusyNs.size() == engine_.workerBusyNs.size() && wallNs > 0.0)
    for (size_t w = 0; w < engine.workerBusyNs.size(); ++w)
      workers_.push_back(static_cast<float>(
          juce::jlimit(0.0, 1.0, static_cast<double>(engine.workerBusyNs[w] - engine_.workerBusyNs[w]) / wallNs)));
  for (size_t b = 0; b < recent_.size(); ++b) {
    recent_[b] = engine.blocks[b] - engine_.blocks[b];
    sinceOpen_[b] = engine.blocks[b] - base_[b];
  }
  shown_ = engine;
  memory_ = system;
  system_ = system;
  engine_ = engine;
  at_ = now;

  // As tall as what it shows: one row a core and a render thread.
  // A phone window fills the screen instead: a desktop size would carry the
  // close cross off its right edge.
  const int cores = static_cast<int>(cores_.size());
  const int coreRows = (cores + 1) / 2;
  // Five headings; then the rows: all cores and the cores, four for the
  // blocks, the workers and a note, three for the voices, three for memory.
  const int rows = 1 + coreRows + 4 + static_cast<int>(workers_.size()) + 1 + 3 + 3;
  const int want = kPad * 2 + 5 * (6 + kRow + 2) + rows * kRow;
  if (!kMobile && std::abs(getHeight() - want) > 4) setSize(kWidth, want);
  repaint();
}

void StatisticsPanel::paint(juce::Graphics& g) {
  g.fillAll(tone(kBackground));
  auto area = getLocalBounds().reduced(kPad);
  g.setFont(juce::FontOptions(13.0f));

  // The processor: every logical core, two to a row.
  heading(g, area, TRANS("Processor"));
  float sum = 0.0f;
  for (const float c : cores_) sum += c;
  bar(g, area.removeFromTop(kRow), TRANS("All cores"), cores_.empty() ? 0.0f : sum / static_cast<float>(cores_.size()),
      cores_.empty() ? juce::String("-") : percent(100.0 * sum / static_cast<double>(cores_.size())));
  for (size_t c = 0; c < cores_.size(); c += 2) {
    auto row = area.removeFromTop(kRow);
    auto left = row.removeFromLeft(row.getWidth() / 2).withTrimmedRight(8);
    bar(g, left, TRANS("Core %1").replace("%1", juce::String(static_cast<int>(c) + 1)), cores_[c],
        percent(100.0 * cores_[c]));
    if (c + 1 < cores_.size())
      bar(g, row.withTrimmedLeft(8), TRANS("Core %1").replace("%1", juce::String(static_cast<int>(c) + 2)),
          cores_[c + 1], percent(100.0 * cores_[c + 1]));
  }

  // The audio blocks: the share of its time a block took, since the last
  // reading, and the late ones since the window opened.
  heading(g, area, TRANS("Audio blocks"));
  const double median = loadPercentile(recent_, 0.5);
  const double slowest = loadPercentile(recent_, 0.99);
  const double worst = loadPercentile(recent_, 1.0);
  bar(g, area.removeFromTop(kRow), TRANS("Median"), static_cast<float>(median / 100.0),
      median > 100.0 ? TRANS("late") : percent(median));
  bar(g, area.removeFromTop(kRow), TRANS("Slowest 1 in 100"), static_cast<float>(slowest / 100.0),
      slowest > 100.0 ? TRANS("late") : percent(slowest));
  bar(g, area.removeFromTop(kRow), TRANS("Slowest"), static_cast<float>(worst / 100.0),
      worst > 100.0 ? TRANS("late") : percent(worst));
  {
    int64_t blocks = 0;
    for (const auto n : sinceOpen_) blocks += n;
    auto row = area.removeFromTop(kRow);
    g.setColour(tone(kDim));
    g.drawText(TRANS("Late since opened"), row.removeFromLeft(130), juce::Justification::centredLeft);
    g.setColour(tone(sinceOpen_.back() > 0 ? kHigh : kText));
    g.drawText(TRANS("%1 of %2 blocks (%3 ms each)")
                   .replace("%1", juce::String(sinceOpen_.back()))
                   .replace("%2", juce::String(blocks))
                   .replace("%3", juce::String(shown_.blockSeconds * 1000.0, 1)),
               row, juce::Justification::centredLeft);
  }

  // The render threads: the audio thread is the blocks above; each worker's
  // busy share of the time.
  heading(g, area, TRANS("Render threads"));
  for (size_t w = 0; w < workers_.size(); ++w)
    bar(g, area.removeFromTop(kRow), TRANS("Thread %1").replace("%1", juce::String(static_cast<int>(w) + 2)),
        workers_[w], percent(100.0 * workers_[w]));
  {
    auto row = area.removeFromTop(kRow);
    g.setColour(tone(kDim));
    g.drawText(workers_.empty() ? TRANS("The audio thread renders alone")
                                : TRANS("Thread 1 is the audio thread: its share is the blocks above"),
               row, juce::Justification::centredLeft);
  }

  // The voices by phase.
  heading(g, area, TRANS("Voices"));
  const int sounding = shown_.phases.attack + shown_.phases.loop + shown_.phases.release;
  auto line = [&](const juce::String& label, const juce::String& value) {
    auto row = area.removeFromTop(kRow);
    g.setColour(tone(kDim));
    g.drawText(label, row.removeFromLeft(130), juce::Justification::centredLeft);
    g.setColour(tone(kText));
    g.drawText(value, row, juce::Justification::centredLeft);
  };
  line(TRANS("Sounding"), juce::String(sounding));
  line(TRANS("By phase"), TRANS("%1 attack, %2 loop, %3 release")
                              .replace("%1", juce::String(shown_.phases.attack))
                              .replace("%2", juce::String(shown_.phases.loop))
                              .replace("%3", juce::String(shown_.phases.release)));
  line(TRANS("Highest"), juce::String(proc_.highestVoices()));

  // Memory.
  heading(g, area, TRANS("Memory"));
  line(TRANS("Samples"), megabytes(static_cast<uint64_t>(std::max<int64_t>(0, proc_.sampleLibrary().residentBytes()))));
  line(TRANS("Program"), memory_.programBytes > 0 ? megabytes(memory_.programBytes) : juce::String("-"));
  if (memory_.totalBytes > 0) {
    const float used = 1.0f - static_cast<float>(static_cast<double>(memory_.freeBytes) /
                                                 static_cast<double>(memory_.totalBytes));
    bar(g, area.removeFromTop(kRow), TRANS("Computer"), used,
        TRANS("%1 free").replace("%1", megabytes(memory_.freeBytes)));
  }
}

StatisticsWindow::StatisticsWindow(MasterpieceProcessor& p)
    : juce::DocumentWindow(TRANS("Statistics"), kBackground, juce::DocumentWindow::closeButton) {
  setUsingNativeTitleBar(true);
  setContentOwned(new StatisticsPanel(p), true);
  setResizable(false, false);
  fitToScreen(*this);
}

void StatisticsWindow::closeButtonPressed() { showFloating(*this, false, false); }

}  // namespace mp::ui
