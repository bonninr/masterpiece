// A synthetic rank as an organ file has it: the keys and values of its section
// ("StopType", "Footage", "TiltDb", …), and what the organ editor shows of
// them.
#pragma once

#include "Presets.h"
#include "SynthSource.h"

#include "../mp_audio/OrganExtension.h"

#include <vector>

namespace mp::synth {

struct RecipeRank {
  RankSpec rank;
  std::string style;    // of StopTypes::styleNames(); empty for none
  float reverb = 0.0f;  // how much of what is heard is the room: 0 to 1
};

RecipeRank rankOf(const Recipe& recipe);
Recipe recipeOf(const RecipeRank& rank);
// One pipe of it, voiced for the source.
VoicedPipe voicedPipe(const RecipeRank& rank, int key);

std::vector<RecipeField> recipeFields();
// The stops the program comes with, as recipes.
std::vector<ReadyPanel> recipePanels();

}  // namespace mp::synth
