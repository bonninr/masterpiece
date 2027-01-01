// The synthetic stops as the program sees them (OrganExtension): the ranks an
// organ's file has a recipe for, and the source that sounds them.
//
// An organ opens on the loader's thread, and its recipes change on the message
// thread.
#pragma once

#include "SynthSource.h"

#include "../mp_audio/OrganExtension.h"

#include <mutex>

namespace mp::synth {

class SynthExtension final : public OrganExtension {
public:
  void organOpening(const OrganModel& model) override;
  PipeSource& pipes() override { return source_; }
  std::vector<ReadyPanel> readyPanels() const override;
  std::vector<RecipeField> fields() const override;
  PipeTone toneOf(const Recipe& recipe, int key) const override;
  RecipeGround groundIn(const MasterpieceProcessor& processor, Id division) const override;
  StopsSound soundOf(const MasterpieceProcessor& processor, const std::set<Id>& ranks) const override;
  StopsSound soundBeside(const MasterpieceProcessor& processor, const std::set<Id>& ranks, Id division) const override;
  void hear(const std::vector<std::pair<Id, Recipe>>& ranks) override;
  void hearRoom(std::optional<double> reverbSeconds, std::optional<double> width) override;

  const SynthSource& source() const { return source_; }

private:
  // The church of an organ whose file says nothing of it.
  static constexpr double kReverbSeconds = 3.0, kWidth = 0.5;

  struct FileRank {
    Recipe recipe;
    struct At {
      size_t rank, pipe;  // in voiced_
      int key;
    };
    std::vector<At> pipes;
  };
  void addRanks(const OrganModel& model);
  void setRoom(std::optional<double> reverbSeconds, std::optional<double> width);

  mutable std::mutex mutex_;  // everything below
  std::vector<VoicedRank> voiced_;
  std::map<Id, FileRank> fileRanks_;
  SynthSource source_;
};

}  // namespace mp::synth
