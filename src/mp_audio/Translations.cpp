#include "Translations.h"

#include "MpTranslations.h"

#include <algorithm>

namespace mp {

namespace {
juce::String textOfFile(int index) {
  int size = 0;
  const char* data = MpTranslations::getNamedResource(MpTranslations::namedResourceList[index], size);
  return juce::String::fromUTF8(data, size);
}

// The file that names a language, or -1. The list of files says which there
// are, and a file names its language above its first string: only the one in
// use is read whole. All of them took a third of a start.
int mainFileOf(const juce::String& code) {
  for (int i = 0; i < MpTranslations::namedResourceListSize; ++i)
    if (isMainLanguageFile(MpTranslations::originalFilenames[i]) &&
        languageOfFile(MpTranslations::originalFilenames[i]) == code)
      return i;
  return -1;
}

juce::String nameInFile(int index) {
  return juce::LocalisedStrings(textOfFile(index).upToFirstOccurrenceOf("\"", false, false), false).getLanguageName();
}
}  // namespace

// The name after the last folder separator, of either kind on every system:
// resource names carry '/', Windows paths '\'.
static juce::String baseName(const juce::String& fileName) {
  return fileName.substring(juce::jmax(fileName.lastIndexOfChar('/'), fileName.lastIndexOfChar('\\')) + 1);
}

juce::String languageOfFile(const juce::String& fileName) {
  return baseName(fileName).upToFirstOccurrenceOf(".", false, false);
}

bool isMainLanguageFile(const juce::String& fileName) {
  const auto name = baseName(fileName);
  return name == languageOfFile(name) + ".txt";
}

juce::String joinLanguageFiles(const juce::String& code,
                               std::vector<std::pair<juce::String, juce::String>> files) {
  files.erase(std::remove_if(files.begin(), files.end(),
                             [&](const auto& f) { return languageOfFile(f.first) != code; }),
              files.end());
  std::sort(files.begin(), files.end(), [](const auto& a, const auto& b) {
    const bool am = isMainLanguageFile(a.first), bm = isMainLanguageFile(b.first);
    if (am != bm) return am;
    return a.first < b.first;
  });
  juce::String out;
  for (const auto& f : files) {
    out << f.second;
    if (!out.endsWithChar('\n')) out << "\n";
  }
  return out;
}

juce::String translationText(const juce::String& code) {
  std::vector<std::pair<juce::String, juce::String>> files;
  for (int i = 0; i < MpTranslations::namedResourceListSize; ++i) {
    const juce::String name = MpTranslations::originalFilenames[i];
    if (languageOfFile(name) == code) files.emplace_back(name, textOfFile(i));
  }
  return joinLanguageFiles(code, std::move(files));
}

std::vector<Language> availableLanguages() {
  std::vector<Language> out;
  for (int i = 0; i < MpTranslations::namedResourceListSize; ++i) {
    if (!isMainLanguageFile(MpTranslations::originalFilenames[i])) continue;
    const auto code = languageOfFile(MpTranslations::originalFilenames[i]);
    const auto name = nameInFile(i);
    out.push_back({code, name.isNotEmpty() ? name : code});
  }
  std::sort(out.begin(), out.end(),
            [](const Language& a, const Language& b) { return a.code < b.code; });
  return out;
}

juce::String systemLanguageCode() {
  // "es" on most systems; "es-AR" or "es_AR" where the system adds the region.
  const auto system = juce::SystemStats::getUserLanguage()
                          .toLowerCase()
                          .upToFirstOccurrenceOf("-", false, false)
                          .upToFirstOccurrenceOf("_", false, false);
  return mainFileOf(system) >= 0 ? system : juce::String("en");
}

juce::String applyLanguage(const juce::String& choice) {
  const auto want = choice.isEmpty() ? systemLanguageCode() : choice.toLowerCase();
  const int file = want == "en" ? -1 : mainFileOf(want);
  if (file < 0) {
    juce::LocalisedStrings::setCurrentMappings(nullptr);
    return "en";
  }
  // The program chooses its language before the first window and again with
  // the rest of the settings.
  if (const auto* spoken = juce::LocalisedStrings::getCurrentMappings();
      spoken != nullptr && spoken->getLanguageName() == nameInFile(file))
    return want;
  juce::LocalisedStrings::setCurrentMappings(new juce::LocalisedStrings(translationText(want), false));
  return want;
}

}  // namespace mp
