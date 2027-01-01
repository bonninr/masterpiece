#include "Library.h"

#include "../mp_composite/console/RenderedArt.h"

#include "MpAssets.h"

#include <algorithm>
#include <cstdio>

namespace mp::editor {

namespace {

using Control = composite::Control;

juce::String str(const std::string& s) { return juce::String::fromUTF8(s.c_str(), static_cast<int>(s.size())); }

bool isWood(const std::string& style) { return style.rfind("wood", 0) == 0; }
bool isPart(const std::string& style) { return composite::RenderedArt::isPart(style); }

Control controlOf(const Art& a) {
  Control c;
  const auto* s = Library::style(a.style);
  c.what = s != nullptr && s->what == Library::For::Control ? Control::What::Shoe : Control::What::Stop;
  c.style = a.style;
  c.box = {0, 0, std::clamp(a.width, 8, 2000), std::clamp(a.height, 8, 2000)};
  const std::string all = a.text.value_or(a.name);
  c.footage = composite::footageIn(all);
  c.label = c.footage.empty() ? all : composite::nameWithoutFootage(all);
  if (c.label == all) c.footage.clear();
  // So does any number at the end: "Stop 2" and "Stop 3" look alike.
  if (const auto at = all.rfind(' '); c.footage.empty() && at != std::string::npos && at > 0 && all.size() - at <= 3 && at + 1 < all.size() &&
                                      std::all_of(all.begin() + static_cast<std::ptrdiff_t>(at) + 1, all.end(), [](char ch) { return ch >= '0' && ch <= '9'; })) {
    c.footage = all.substr(at + 1);
    c.label = all.substr(0, at);
  }
  c.reed = composite::familyOf(all) == "reed";
  char hex[8];
  std::snprintf(hex, sizeof hex, "#%06x", static_cast<unsigned>(a.colour.value_or(Art::kWood)) & 0xffffffu);
  c.colour = hex;
  return c;
}

// One of the program's woods, which a page repeats: wood1 to wood8.
std::pair<const char*, size_t> woodOf(const std::string& style) {
  int size = 0;
  const char* data = MpAssets::getNamedResource(("woodh0" + style.substr(4) + "_jpg").c_str(), size);
  return {data, data != nullptr ? static_cast<size_t>(size) : 0};
}

}  // namespace

std::optional<Art> Art::of(const std::map<std::string, std::string>& keys) {
  const auto get = [&](const char* key) {
    const auto it = keys.find(key);
    return it != keys.end() ? it->second : std::string();
  };
  Art a;
  a.style = get("LibraryStyle");
  const auto* style = Library::style(a.style);
  if (style == nullptr) return std::nullopt;
  const auto number = [&](const char* key, int none) {
    const int n = juce::String(get(key)).getIntValue();
    return n > 0 ? std::min(n, 2000) : none;
  };
  a.width = number("LibraryWidth", style->width);
  a.height = number("LibraryHeight", style->height);
  if (const auto c = get("LibraryColour"); c.size() == 7 && c[0] == '#') a.colour = juce::String(c.substr(1)).getHexValue32() & 0xffffff;
  if (keys.count("LibraryText") != 0) a.text = get("LibraryText");
  a.name = get("LibraryName");
  return a;
}

std::map<std::string, std::string> Art::keys() const {
  std::map<std::string, std::string> out{{"LibraryStyle", style}};
  if (isWood(style)) return out;
  out["LibraryWidth"] = std::to_string(width);
  out["LibraryHeight"] = std::to_string(height);
  if (colour) {
    char hex[8];
    std::snprintf(hex, sizeof hex, "#%06X", static_cast<unsigned>(*colour) & 0xffffffu);
    out["LibraryColour"] = hex;
  }
  if (text) out["LibraryText"] = *text;
  if (!name.empty()) out["LibraryName"] = name;
  return out;
}

std::vector<Library::Style> Library::styles() {
  std::vector<Style> all{{"ivory", TRANS("Ivory"), For::Switch, 72, 72, true, true},
                         {"ringed", TRANS("Ringed"), For::Switch, 72, 72, true, true},
                         {"round", TRANS("Round"), For::Switch, 65, 65, true, true},
                         {"tab", TRANS("Tab"), For::Switch, 64, 64, true, true},
                         {"tablet", TRANS("Tablet"), For::Switch, 72, 44, true, true},
                         {"piston", TRANS("Piston"), For::Switch, 30, 30, false, true},
                         {"shoe", TRANS("Shoe"), For::Control, 60, 80},
                         {"oak", TRANS("Oak"), For::Plain, 480, 270},
                         {"panel", TRANS("Panel"), For::Plain, 400, 300},
                         {"desk", TRANS("Desk"), For::Plain, 480, 240},
                         {"plate", TRANS("Plate"), For::Plain, 160, 28},
                         {"keybed", TRANS("Keybed"), For::Plain, 600, 70},
                         {"boards", TRANS("Boards"), For::Plain, 480, 160}};
  for (int i = 1; i <= 8; ++i) all.push_back({"wood" + std::to_string(i), TRANS("Wood") + " " + juce::String(i), For::Plain, 256, 256, false, false, false});
  return all;
}

std::vector<Library::Style> Library::styles(For what) {
  auto all = styles();
  std::erase_if(all, [what](const Style& s) { return s.what != what; });
  return all;
}

const Library::Style* Library::style(const std::string& id) {
  static const auto all = styles();
  const auto it = std::find_if(all.begin(), all.end(), [&](const Style& s) { return s.id == id; });
  return it != all.end() ? &*it : nullptr;
}

Library::Library() : art_(std::make_unique<composite::RenderedArt>()) {}
Library::~Library() = default;

OrganEdits::Image Library::image(const Art& art) {
  OrganEdits::Image out;
  out.library = art.keys();
  if (isWood(art.style)) {
    out.files = {"console/" + art.style + ".jpg"};
    return out;
  }
  const auto made = isPart(art.style) ? art_->part(art.style, art.width, art.height) : art_->control(controlOf(art));
  out.files = made.files;
  out.touch.x = made.beyondX;
  out.touch.y = made.beyondY;
  out.touch.width = made.width - 2 * made.beyondX;
  out.touch.height = made.height - 2 * made.beyondY;
  return out;
}

juce::Point<int> Library::sizeOf(const Art& art) {
  // An ivory knob is seen with its shadow.
  if (art.style != "ivory" && art.style != "ringed") return {art.width, art.height};
  return {art.width + 2 * (art.width / 4), art.height + 2 * (art.height / 4)};
}

Art Library::sizedTo(Art art, int width, int height) {
  const auto now = sizeOf(art);
  if (now.x == width && now.y == height) return art;
  art.width = std::clamp(juce::roundToInt(static_cast<double>(width) * art.width / now.x), 8, 2000);
  art.height = std::clamp(juce::roundToInt(static_cast<double>(height) * art.height / now.y), 8, 2000);
  return art;
}

juce::Result Library::write(const std::vector<Art>& all, const juce::File& folder) {
  art_->begin(folder.getFullPathName().toStdString(), 0);
  for (const Art& a : all) {
    if (isPart(a.style)) {
      art_->part(a.style, a.width, a.height);
      continue;
    }
    if (!isWood(a.style)) {
      art_->control(controlOf(a));
      continue;
    }
    const auto file = folder.getChildFile("console").getChildFile(str(a.style) + ".jpg");
    if (file.existsAsFile()) continue;
    const auto [data, size] = woodOf(a.style);
    if (!file.getParentDirectory().createDirectory() || !file.replaceWithData(data, size)) return juce::Result::fail(file.getFullPathName());
  }
  std::string error;
  return art_->write(error) ? juce::Result::ok() : juce::Result::fail(str(error));
}

juce::Result Library::write(const std::vector<composite::ConsoleKey>& keys, const juce::File& folder, std::vector<std::vector<std::string>>& files) {
  art_->begin(folder.getFullPathName().toStdString(), 0);
  files.clear();
  for (const auto& k : keys) files.push_back(art_->key(k).files);
  std::string error;
  return art_->write(error) ? juce::Result::ok() : juce::Result::fail(str(error));
}

juce::Image Library::preview(const Art& art, bool on) {
  if (isPart(art.style)) return art_->partImage(art.style, art.width, art.height);
  if (isWood(art.style)) {
    const auto [data, size] = woodOf(art.style);
    return juce::ImageFileFormat::loadFrom(data, size);
  }
  return art_->picture(controlOf(art), on);
}

}  // namespace mp::editor
