// A part of the program that adds stops of its own to the organs it opens.
//
// The processor knows one by this interface alone, and works the same with
// none. OrganExtension.cpp says which one a build has.
#pragma once

#include "../mp_core/OrganModel.h"

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace mp {

class MasterpieceProcessor;
class PipeSource;

// ---- for the organ editor ----

// What a rank it sounds is made from: "StopType", "Footage", …. They stand in
// the organ's file as they are (OrganEdits::Rank::recipe, Rank::recipe).
using Recipe = std::map<std::string, std::string>;

struct ReadyStop {
  std::string name;
  int from = 0;  // its lowest MIDI key; 0: the whole keyboard
  std::vector<Recipe> ranks;
};

// The stops of one division of an organ of some kind; or a choice of stops for
// any organ, which is no division of one.
struct ReadyPanel {
  std::string organ, name;
  bool pedal = false, division = true;
  std::vector<ReadyStop> stops;
};

// One key of a recipe, for a form to show.
struct RecipeField {
  struct Choice {
    std::string value;
    juce::String name, group;
  };
  enum class Kind { Choice, Text, Number };
  std::string key;
  Kind kind = Kind::Number;
  juce::String name, tip;
  std::vector<Choice> choices;
  double lowest = 0.0, highest = 0.0, step = 1.0;
  double neutral = 0.0;  // as good as not said
  juce::String unit;
};

// One pipe of a recipe, for a picture of its sound.
struct PipeTone {
  double hz = 0.0;  // 0: there is no such pipe
  std::vector<float> harmonicsDb;
};

// What a rank starts from to stand among an organ's own stops.
struct RecipeGround {
  double gainDb = 0.0;
  Recipe keys;
  // The church, for the whole organ.
  std::optional<double> reverbSeconds, width;
};

// How stops sound, for those of one organ to be matched to another's.
struct StopsSound {
  int pipes = 0;  // heard; 0: there was nothing to go by
  // Above synthetic stops of their kinds: so a flute compares with a reed.
  double levelDb = 0.0;
  int releases = 0;      // pipes whose end tells if there is a church
  double seconds = 0.0;  // in which it falls 60 dB; 0: there is none
};

class OrganExtension {
public:
  virtual ~OrganExtension() = default;

  // An organ opens: its definition has been read, and nothing is made from it
  // yet. What is added to the model here is part of the organ from then on.
  // `own` is this extension's file for the organ; there may be none. The
  // engine stands still meanwhile. The ranks with a recipe are this
  // extension's to sound as well.
  virtual void organOpening(OrganModel& model, const juce::File& own) = 0;

  // What sounds the pipes it added that have no recording.
  virtual PipeSource& pipes() = 0;

  // A picture that a console page of its own names: the bitmap of an image set
  // of the program's own (packageId 1). Null for a name it does not know.
  virtual juce::Image picture(const std::string& name) = 0;

  // Its entry in the menus, and what its window shows. `reopen` opens the
  // organ again, for a change that adds or takes away stops.
  virtual juce::String title() const = 0;
  virtual std::unique_ptr<juce::Component> makeView(MasterpieceProcessor& processor, std::function<void()> reopen) = 0;

  // ---- for the organ editor ----
  virtual std::vector<ReadyPanel> readyPanels() const { return {}; }
  virtual std::vector<RecipeField> fields() const { return {}; }
  virtual PipeTone toneOf(const Recipe&, int /*key*/) const { return {}; }
  // Listens to the samples of the open organ's stops in that division.
  virtual RecipeGround groundIn(const MasterpieceProcessor&, Id /*division*/) const { return {}; }
  // Listens to these recorded ranks of the open organ; or to all its stops but
  // these, those of the division before the others.
  virtual StopsSound soundOf(const MasterpieceProcessor&, const std::set<Id>& /*ranks*/) const { return {}; }
  virtual StopsSound soundBeside(const MasterpieceProcessor&, const std::set<Id>& /*ranks*/, Id /*division*/) const { return {}; }
  // Other recipes for ranks of the open organ, heard at once, on the keys held
  // too.
  virtual void hear(const std::vector<std::pair<Id, Recipe>>& /*ranks*/) {}
  virtual void hearRoom(std::optional<double> /*reverbSeconds*/, std::optional<double> /*width*/) {}
};

// The folder of the settings its files for the organs are in, and their ending.
inline constexpr const char* kExtensionFolder = "synth";
inline constexpr const char* kExtensionEnding = ".mpsynth";

// The one this build has, or null.
std::unique_ptr<OrganExtension> makeOrganExtension();

}  // namespace mp
