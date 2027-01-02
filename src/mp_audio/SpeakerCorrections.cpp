// SPDX-License-Identifier: GPL-3.0-only
#include "SpeakerCorrections.h"

#include "EqCorrections.h"
#include "EqText.h"

#include <algorithm>

namespace mp {

namespace {
// A network's sign-in page came in the file's place, or nothing of it did.
bool readsAsEq(const std::string& text) { return !EqText::parse(text).filters.empty(); }
}  // namespace

SpeakerCorrections::SpeakerCorrections(juce::File cacheFolder) : folder_(std::move(cacheFolder)) {
  juce::StringArray lines;
  listFile().readLines(lines);
  for (const auto& l : lines)
    if (l.trim().isNotEmpty()) names_.push_back(l.trim().toStdString());
}

std::vector<std::string> SpeakerCorrections::search(const std::string& query, size_t limit, size_t* total) const {
  std::vector<std::string> words;
  std::string w;
  for (char ch : EqCorrections::fold(query) + " ") {
    if (ch == ' ' || ch == '\t' || ch == ',') {
      if (!w.empty()) words.push_back(EqCorrections::squeeze(w));
      w.clear();
    } else {
      w += ch;
    }
  }
  std::vector<std::string> found;
  size_t all = 0;
  if (!words.empty())
    for (const auto& name : names_) {
      const std::string flat = EqCorrections::squeeze("speakers " + EqCorrections::fold(name));
      if (!std::all_of(words.begin(), words.end(), [&](const std::string& x) { return flat.find(x) != std::string::npos; }))
        continue;
      ++all;
      if (found.size() < limit) found.push_back(name);
    }
  if (total != nullptr) *total = all;
  return found;
}

juce::String SpeakerCorrections::fetch(const juce::String& url, juce::String* why) {
  juce::String text;
  int status = 0;
#if JUCE_LINUX
  // As the update check: curl, which every distribution carries.
  juce::ChildProcess curl;
  if (curl.start(juce::StringArray{"curl", "-fsSL", "--max-time", "15", "-H", "User-Agent: Masterpiece", url},
                 juce::ChildProcess::wantStdOut)) {
    text = curl.readAllProcessOutput();
    // A program still on its way out answers 0, as one that did well.
    status = curl.waitForProcessToFinish(2000) && curl.getExitCode() == 0 ? 200 : 0;
  }
#else
  const auto options = juce::URL::InputStreamOptions(juce::URL::ParameterHandling::inAddress)
                           .withConnectionTimeoutMs(15000)
                           .withNumRedirectsToFollow(3)
                           .withStatusCode(&status)
                           .withExtraHeaders("User-Agent: Masterpiece\r\n");
  if (auto in = juce::URL(url).createInputStream(options)) {
    juce::MemoryBlock got;
    in->readIntoMemoryBlock(got);
    // Shorter than announced, the connection was lost on the way.
    if (const auto all = in->getTotalLength(); all <= 0 || static_cast<juce::int64>(got.getSize()) >= all)
      text = got.toString();
  }
#endif
  if (status == 200 && text.isNotEmpty()) return text;
  if (why != nullptr)
    *why = status == 403 || status == 429 ? TRANS("Too many requests from this address: try again in an hour.")
                                          : TRANS("The network did not answer.");
  return {};
}

bool SpeakerCorrections::fetchList(juce::String* why) {
  const auto json = fetch(kListUrl, why);
  auto names = namesFromTree(json);
  if (names.empty()) {
    if (why != nullptr && why->isEmpty()) *why = TRANS("The speaker list did not read.");
    return false;
  }
  folder_.createDirectory();
  juce::String text;
  for (const auto& n : names) text << juce::String::fromUTF8(n.c_str()) << "\n";
  listFile().replaceWithText(text, false, false, "\n");
  names_ = std::move(names);
  return true;
}

juce::File SpeakerCorrections::speakerFile(const std::string& speaker) const {
  return folder_.getChildFile(juce::File::createLegalFileName(juce::String::fromUTF8(speaker.c_str())) + ".txt");
}

std::string SpeakerCorrections::file(const std::string& speaker, bool fetchIt, juce::String* why) {
  const auto cached = speakerFile(speaker);
  if (cached.existsAsFile())
    if (auto kept = cached.loadFileAsString().toStdString(); readsAsEq(kept)) return kept;
  if (!fetchIt) return {};
  const auto url = juce::String(kFileBase) +
                   juce::URL::addEscapeChars(juce::String::fromUTF8(speaker.c_str()), false) + "/iir-autoeq.txt";
  const auto text = fetch(url, why);
  if (!readsAsEq(text.toStdString())) return {};
  folder_.createDirectory();
  cached.replaceWithText(text, false, false, "\n");
  return text.toStdString();
}

std::vector<std::string> SpeakerCorrections::namesFromTree(const juce::String& json) {
  std::vector<std::string> names;
  const auto parsed = juce::JSON::parse(json);
  if (const auto* tree = parsed.getProperty("tree", {}).getArray())
    for (const auto& entry : *tree)
      if (entry.getProperty("type", {}).toString() == "tree") {
        const auto path = entry.getProperty("path", {}).toString().trim();
        if (path.isNotEmpty() && !path.containsChar('/')) names.push_back(path.toStdString());
      }
  std::sort(names.begin(), names.end(),
            [](const std::string& a, const std::string& b) { return EqCorrections::fold(a) < EqCorrections::fold(b); });
  return names;
}

std::string SpeakerCorrections::sourceOf(const std::string& fileText) {
  const auto first = juce::String(fileText).upToFirstOccurrenceOf("\n", false, false);
  if (!first.startsWith("EQ for ") || !first.contains(" computed from ")) return {};
  return first.fromLastOccurrenceOf(" computed from ", false, false)
      .upToLastOccurrenceOf(" data", false, false)
      .trim()
      .toStdString();
}

juce::String SpeakerCorrections::credit(const std::string& source) {
  const auto from = juce::String::fromUTF8(source.c_str());
  return from.isEmpty() ? TRANS("Spinorama, CC BY-NC-SA 4.0")
                        : TRANS("Spinorama, %1 measurements, CC BY-NC-SA 4.0").replace("%1", from);
}

std::string SpeakerCorrections::exportHeader(const std::string& speaker, const std::string& source) {
  std::string out = "# Speaker correction for " + speaker + " from Spinorama (" + kSiteUrl + ")";
  if (!source.empty()) out += ", measured by " + source;
  out += "\n# Licence: CC BY-NC-SA 4.0 (" + std::string(kLicenceUrl) + "), for non-commercial use, shared alike\n";
  return out;
}

std::string SpeakerCorrections::speakerOf(const std::string& profile) {
  const std::string mark = kProfileMark;
  if (profile.size() <= mark.size() || profile.compare(profile.size() - mark.size(), mark.size(), mark) != 0) return {};
  return profile.substr(0, profile.size() - mark.size());
}

}  // namespace mp
