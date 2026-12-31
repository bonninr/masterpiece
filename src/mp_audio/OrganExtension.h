// A part of the program that adds stops of its own to the organs it opens.
//
// The processor knows one by this interface alone, and works the same with
// none. OrganExtension.cpp says which one a build has.
#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

#include <functional>
#include <memory>
#include <string>

namespace mp {

class MasterpieceProcessor;
class PipeSource;
struct OrganModel;

class OrganExtension {
public:
  virtual ~OrganExtension() = default;

  // An organ opens: its definition has been read, and nothing is made from it
  // yet. What is added to the model here is part of the organ from then on.
  // `own` is this extension's file for the organ; there may be none. The
  // engine stands still meanwhile.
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
};

// The folder of the settings its files for the organs are in, and their ending.
inline constexpr const char* kExtensionFolder = "synth";
inline constexpr const char* kExtensionEnding = ".mpsynth";

// The one this build has, or null.
std::unique_ptr<OrganExtension> makeOrganExtension();

}  // namespace mp
