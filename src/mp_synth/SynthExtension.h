// The synthetic stops as the program sees them (OrganExtension): the panels of
// the organ that is open, their file, and the source that sounds them.
//
// An organ opens on the loader's thread and is edited on the message thread:
// whoever wants the panels takes a copy, and gives an edited one back with the
// number of the organ it is for.
#pragma once

#include "SynthPanels.h"
#include "SynthSource.h"

#include "../mp_audio/OrganExtension.h"

#include <atomic>
#include <mutex>

namespace mp::synth {

class SynthExtension final : public OrganExtension {
public:
  void organOpening(OrganModel& model, const juce::File& own) override;
  PipeSource& pipes() override { return source_; }
  juce::Image picture(const std::string& name) override;
  juce::String title() const override;
  std::unique_ptr<juce::Component> makeView(MasterpieceProcessor& processor, std::function<void()> reopen) override;
  std::vector<ReadyPanel> readyPanels() const override;
  std::vector<RecipeField> fields() const override;
  PipeTone toneOf(const Recipe& recipe, int key) const override;
  RecipeGround groundIn(const MasterpieceProcessor& processor, Id division) const override;
  StopsSound soundOf(const MasterpieceProcessor& processor, const std::set<Id>& ranks) const override;
  StopsSound soundBeside(const MasterpieceProcessor& processor, const std::set<Id>& ranks, Id division) const override;
  void hear(const std::vector<std::pair<Id, Recipe>>& ranks) override;
  void hearRoom(std::optional<double> reverbSeconds, std::optional<double> width) override;

  // ---- the window ----
  // Counts the organs opened: another number, another organ or the same one
  // read again.
  uint32_t opening() const { return opening_.load(std::memory_order_acquire); }
  PanelSet panels() const;
  // The panels that found their keyboard in this organ.
  std::map<int, Placed> placed() const;
  // The panels as edited. What the open organ has of them sounds that way at
  // once, on the keys held too; stops added or taken away, and what the
  // console shows of them, wait for the organ to open again. Nothing happens
  // when another organ has been opened since.
  bool hear(uint32_t opening, const PanelSet& edited);
  // The rooms' length, which takes a tenth of a second to make: once the
  // slider rests.
  void setReverbSeconds(uint32_t opening, float seconds);
  // Written to the organ's file.
  bool save(uint32_t opening, const PanelSet& edited) const;
  // Whether these need the organ to open again to be there.
  bool needsOpening(const PanelSet& edited) const;
  juce::File file() const;

  const SynthSource& source() const { return source_; }

private:
  // A rank the organ's own file has a recipe for.
  struct FileRank {
    Recipe recipe;
    struct At {
      size_t rank, pipe;  // in voiced_
      int key;
    };
    std::vector<At> pipes;
  };
  void addFileRanks(const OrganModel& model);

  mutable std::mutex mutex_;  // everything below
  std::atomic<uint32_t> opening_{0};
  PanelSet set_;     // as edited
  PanelSet opened_;  // as the open organ has them, with the voicing of now
  std::map<int, Placed> placed_;
  std::vector<VoicedRank> voiced_;  // the panels' ranks, then those of the organ's file
  std::map<Id, FileRank> fileRanks_;
  juce::File file_;
  SynthSource source_;
};

}  // namespace mp::synth
