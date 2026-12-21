#include "ProfileTraining.h"

#include <iostream>

#include "../../src/mp_audio/ProfileSession.h"

namespace mp::app {

int trainProfile() {
  const auto root = juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("mp-profile-training");
  int failures = 0;
  double audio = 0.0, render = 0.0;
  training::runSession(root, training::Scale{}, [&](const training::PassResult& p) {
    std::cout << "train-profile " << p.name << ": " << (p.loaded ? "loaded" : p.error) << " in " << p.loadSeconds
              << " s, " << p.audioSeconds << " s of music in " << p.renderSeconds << " s, " << p.mostVoices
              << " voices at most, " << p.stopsSounding << "/" << p.stops << " stops sound, peak " << p.peak
              << std::endl;
    if (!p.ok()) ++failures;
    audio += p.audioSeconds;
    render += p.renderSeconds;
  });
  std::cout << "train-profile: " << audio << " s of music in " << render << " s" << std::endl;
  root.deleteRecursively();
  return failures == 0 ? 0 : 1;
}

} // namespace mp::app
