// SPDX-License-Identifier: GPL-3.0-only
// Speaker corrections for the output EQ (#1650): Spinorama's parametric EQ for
// about 1,100 speakers, fetched by the player's own request and never shipped
// with the program. The measurement data and the EQs carry the CC BY-NC-SA 4.0
// licence: each correction shows a credit line naming Spinorama, the
// measurement source the file states and the licence, and an exported EQ built
// from one keeps that credit.
//
// The list of speakers comes from one request (the folder names under
// datas/eq in the public repository) and stays in a cache; a chosen speaker's
// iir-autoeq.txt comes from a second request and stays in the cache too, so a
// correction once fetched works offline. The files use the Equalizer APO text
// the EQ import reads (#1433).
//
// Requests without an account are limited to 60 an hour per address; the list
// is fetched only when the cache is empty or the player asks.
#pragma once

#include <juce_core/juce_core.h>

#include <string>
#include <vector>

namespace mp {

class SpeakerCorrections {
public:
  static constexpr const char* kListUrl =
      "https://api.github.com/repos/spinorama-org/spinorama/git/trees/main:datas/eq";
  static constexpr const char* kFileBase = "https://raw.githubusercontent.com/spinorama-org/spinorama/main/datas/eq/";
  static constexpr const char* kSiteUrl = "https://www.spinorama.org/";
  static constexpr const char* kLicenceUrl = "https://creativecommons.org/licenses/by-nc-sa/4.0/";
  // The mark a profile made from a Spinorama file carries after the speaker's
  // name, so the credit follows the profile.
  static constexpr const char* kProfileMark = " (Spinorama)";

  explicit SpeakerCorrections(juce::File cacheFolder);

  // The speakers, from the cache; empty before the first fetch.
  const std::vector<std::string>& names() const { return names_; }
  // The list forgotten, for the next search to fetch it again; the cache
  // stays until then.
  void forget() { names_.clear(); }
  // Any words in any order, brand or model, case, accents, spaces and hyphens
  // ignored.
  std::vector<std::string> search(const std::string& query, size_t limit, size_t* total = nullptr) const;

  // The list from the network, into the cache. Blocks: call it off the
  // message thread. False, the cache kept, when the request fails.
  bool fetchList(juce::String* why = nullptr);
  // A speaker's file: from the cache, or with `fetch` from the network into
  // the cache. Empty when neither has it. Blocks with `fetch`.
  std::string file(const std::string& speaker, bool fetch, juce::String* why = nullptr);

  // The folder names in the tree listing's JSON, sorted.
  static std::vector<std::string> namesFromTree(const juce::String& json);
  // "Misc" from "EQ for ADS L520 computed from Misc data"; empty when the file
  // does not say.
  static std::string sourceOf(const std::string& fileText);
  // "Spinorama, ASR measurements, CC BY-NC-SA 4.0".
  static juce::String credit(const std::string& source);
  // The comment lines an exported EQ starts with.
  static std::string exportHeader(const std::string& speaker, const std::string& source);
  // The profile's name for a speaker, and the speaker back from a profile
  // name; empty when the profile is no Spinorama one.
  static std::string profileName(const std::string& speaker) { return speaker + kProfileMark; }
  static std::string speakerOf(const std::string& profile);

private:
  juce::File folder_;
  std::vector<std::string> names_;
  juce::File listFile() const { return folder_.getChildFile("speakers.txt"); }
  juce::File speakerFile(const std::string& speaker) const;
  static juce::String fetch(const juce::String& url, juce::String* why);
};

}  // namespace mp
