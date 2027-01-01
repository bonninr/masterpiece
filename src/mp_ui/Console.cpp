#include "Mobile.h"
#include "Console.h"
#include "LockUi.h"
#include "../mp_core/InParallel.h"
#include "../mp_core/Utf8Path.h"
#include "ManualDialog.h"
#include "MidiEventDialog.h"
#include "PathCase.h"
#include "StopVoicing.h"

#include "BmpImage.h"
#include "MpAssets.h"

#include "../mp_core/KeyboardLayout.h"
#include "../mp_core/GrandOrgueStockImages.h"
#include "../mp_core/OrganEdits.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>

namespace mp::ui {
namespace {

// Hauptwerk installs artwork exactly like audio: under
// OrganInstallationPackages/<id zero-padded to six digits>. Bitmap filenames
// are frequently written with a leading slash ("/Images/Numbers/Number0.png"),
// which is relative to the package, not to the filesystem root.
std::filesystem::path resolveBitmap(const std::string& rootDir,
                                    const std::string& fileName, Id packageId) {
  std::string rel = fileName;
  std::replace(rel.begin(), rel.end(), '\\', '/');
  while (!rel.empty() && rel.front() == '/') rel.erase(rel.begin());

  std::filesystem::path base = mp::pathOf(rootDir);
  if (packageId > 0) {
    std::string digits = std::to_string(packageId);
    if (digits.size() < 6) digits.insert(0, 6 - digits.size(), '0');
    base /= "OrganInstallationPackages";
    base /= digits;
  }
  return base / mp::pathOf(rel);
}

// One of Masterpiece's own wood tiles, for a texture from "Hauptwerk Standard
// Components" that is not here, and for GrandOrgue's own wood. Those are
// named like "SeamlessWoodBkgnds - VGrain011": the grain direction is in the
// name, and the number picks one of eight tones so neighbouring panels are
// not all the same wood. The tiles are photographs of wood (CC0, from
// ambientCG), prepared by tools/gen-wood.py with the grain across and
// embedded in the build; vertical grain is the same tile turned a quarter.
juce::Image woodTileFor(const std::string& name) {
  const juce::String n(name);
  const bool vertical = n.containsIgnoreCase("VGrain") || n.containsIgnoreCase("VerticalGrain");
  const int number = n.retainCharacters("0123456789").getTrailingIntValue();
  const int tone = ((number > 0 ? number - 1 : 0) % 8) + 1;
  const juce::String resource = "woodh" + juce::String(tone).paddedLeft('0', 2) + "_jpg";
  int size = 0;
  const char* data = MpAssets::getNamedResource(resource.toRawUTF8(), size);
  if (data == nullptr) return {};
  juce::Image across = juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size));
  if (!vertical || !across.isValid()) return across;
  juce::Image down(juce::Image::RGB, across.getHeight(), across.getWidth(), false);
  juce::Graphics g(down);
  g.drawImageTransformed(across, juce::AffineTransform::rotation(juce::MathConstants<float>::halfPi)
                                     .translated(static_cast<float>(across.getHeight()), 0.0f));
  return down;
}

// The face a label is drawn in: the one the set names, or the default face
// where this machine does not have it. On Android, JUCE looks for a missing
// face again at every draw and logs three assertions each time, six thousand
// on one load of the GrandOrgue demo; the default face is what it falls back
// to in any case. Elsewhere the system's own matching finds a close face
// (fontconfig on Linux), so the name is left as the set gives it.
juce::String installedFace(const juce::String& face) {
#if JUCE_ANDROID
  static const juce::StringArray installed = juce::Font::findAllTypefaceNames();
  if (!installed.contains(face)) return juce::Font::getDefaultSansSerifFontName();
#endif
  return face;
}

// A stand-in for one of the standard components by its file name, without
// directory or extension and ignoring case: "HauptwerkStandardImages/
// WindDialNeedle07.25.bmp" is resources/standard/WindDialNeedle07.25.png.
juce::Image standardStandIn(const std::string& bitmapFile) {
  const juce::String wanted = juce::String(bitmapFile)
                                  .replaceCharacter('\\', '/')
                                  .fromLastOccurrenceOf("/", false, false)
                                  .upToLastOccurrenceOf(".", false, false);
  if (wanted.isEmpty()) return {};
  for (int i = 0; i < MpAssets::namedResourceListSize; ++i) {
    const juce::String original(MpAssets::originalFilenames[i]);
    if (!original.upToLastOccurrenceOf(".", false, false).equalsIgnoreCase(wanted))
      continue;
    int size = 0;
    if (const char* data = MpAssets::getNamedResource(MpAssets::namedResourceList[i], size))
      return juce::ImageFileFormat::loadFrom(data, static_cast<size_t>(size));
  }
  return {};
}

// Windows-authored sets record whatever case the author used; Linux does not
// forgive it. Same fallback the sample loader needs, for the same reason.
std::filesystem::path resolveIgnoringCase(const std::filesystem::path& wanted) {
  // Every folder of the path, not only the file name (#90).
  return mp::resolvePathIgnoringCase(wanted);
}

constexpr int64_t cacheKey(Id setId, int index) {
  return (static_cast<int64_t>(setId) << 20) ^ static_cast<int64_t>(index);
}

// "Hauptwerk Standard Components", which ship with Hauptwerk.
constexpr bool isStandardPackage(Id packageId) { return packageId > 0 && packageId <= 10; }

// The element of a frame. Some sets declare a single one with no index, which
// serves rather than none.
const ImageSetElement* elementFor(const ImageSet& set, int index) {
  for (const auto& el : set.elements)
    if (el.index == index) return &el;
  return !set.elements.empty() && index <= 1 ? &set.elements.front() : nullptr;
}

} // namespace

void ConsoleControl::accessibleToggle() {
  if (onToggle) onToggle();
}

ConsoleView::ConsoleView(MasterpieceProcessor& p) : proc_(p) {
  // paint() covers every pixel, so nothing behind the console is drawn for
  // it. And the console is kept as a picture at the size it is shown: it is
  // drawn scaled, through the software renderer, and without the picture
  // every repaint that reaches it from outside -- a window uncovered, a
  // neighbour redrawn -- scaled the whole of the artwork again. With it,
  // only the rectangles the console itself marks are drawn anew.
  setOpaque(true);
  setBufferedToImage(true);
  rebuild();
}

void ConsoleView::freeze() {
  if (frozen_.isValid()) return;
  stopTimer();
  heldKey_ = -1;
  heldButton_ = 0;
  heldControl_ = 0;
  // The model is about to be replaced: the controls that named its stops
  // would say the wrong thing.
  controls_.clear();
  // Painted now, while the model is still the one these items came from.
  frozen_ = getWidth() > 0 && getHeight() > 0
                ? createComponentSnapshot(getLocalBounds(), false)
                : juce::Image(juce::Image::RGB, 1, 1, true);
  forgetPictures();
}

void ConsoleView::rebuild() {
  // While the organ is edited its pictures stay: forgetPicture() drops the one
  // that changed.
  if (look_ == nullptr) forgetPictures();
  layOutPage();
}

void ConsoleView::forgetPictures() {
  cache_.clear();
  scaled_.clear();
  glows_.clear();
  generatedWood_.clear();
}

void ConsoleView::keepPictures() {
  size_t bytes = 0;
  for (const auto& [key, image] : cache_)
    bytes += 4 * static_cast<size_t>(image.getWidth()) * static_cast<size_t>(image.getHeight());
  // 128 MB, or 1/64 of a small computer's memory; a phone keeps none.
  const size_t most = kMobile ? 0
                              : std::min<size_t>(size_t{128} << 20,
                                                 static_cast<size_t>(juce::SystemStats::getMemorySizeInMegabytes()) << 14);
  if (bytes > most || picturesOf_ != proc_.loadedOrganFile()) forgetPictures();
}

void ConsoleView::layOutPage() {
  build();
  if (onRebuilt) onRebuilt();
}

void ConsoleView::build() {
  frozen_ = juce::Image();
  items_.clear();
  texts_.clear();
  keys_.clear();
  drawnKeys_.clear();
  heldKey_ = -1;
  routingTick_ = kRoutingEvery;  // the new keys are routed on the next look
  pageIds_.clear();
  picturesOf_ = proc_.loadedOrganFile();
  picturesRead_ = false;
  shifted_ = {};
  if (look_ == nullptr) {
    scaled_.clear();
    glows_.clear();
  }
  hasArtwork_ = false;
  extent_ = {};
  organRoot_ = proc_.organRootDir();

  const auto& model = this->model();

  // Which switch owns which drawn instance. Built once here rather than
  // searched per item: Nancy has 7983 switches.
  std::unordered_map<Id, const Switch*> switchByInstance;
  for (const auto& [id, sw] : model.switches) {
    (void)id;
    if (sw.dispInstanceId != 0) switchByInstance[sw.dispInstanceId] = &sw;
    for (const auto& also : sw.otherDrawings) switchByInstance[also.instanceId] = &sw;
  }

  // And which continuous control owns which. An organ declares a control for
  // every level and every detuning parameter and draws only the handful it
  // means you to touch: Nancy has 1420 and draws 55.
  std::unordered_map<Id, const ContinuousControl*> controlByInstance;
  for (const auto& [id, c] : model.continuousControls) {
    (void)id;
    if (c.imageSetInstanceId != 0) controlByInstance[c.imageSetInstanceId] = &c;
    for (const Id other : c.otherInstanceIds) controlByInstance[other] = &c;
  }

  for (const auto& [pageId, page] : model.displayPages) {
    (void)page;
    pageIds_.push_back(pageId);
  }
  // The organ editor numbers the pages; the others go by their ids, after them.
  const auto place = [&model](Id page) {
    const int order = model.displayPages.at(page).order;
    return std::make_pair(order > 0 ? order : std::numeric_limits<int>::max(), page);
  };
  std::sort(pageIds_.begin(), pageIds_.end(), [&place](Id a, Id b) { return place(a) < place(b); });
  if (pageIndex_ >= static_cast<int>(pageIds_.size())) pageIndex_ = 0;
  if (pageIds_.empty()) return;

  const Id showing = pageIds_[static_cast<size_t>(pageIndex_)];
  const auto pageIt = model.displayPages.find(showing);
  if (pageIt == model.displayPages.end()) return;

  // A page that declares nothing for the layout chosen is drawn in the
  // primary one, whole. St Davids redraws its jamb pages for a portrait
  // screen and leaves the console page alone: drawn at its own positions and
  // then cut to the portrait screen, that page lost its right-hand jambs and
  // its pedalboard.
  drawLayout_ = layout_;
  if (layout_ > 0) {
    bool declared = false;
    for (const auto& inst : pageIt->second.instances)
      if (inst.hasLayout(layout_)) declared = true;
    for (const auto& [kid, kb] : model.keyboards) {
      (void)kid;
      if (kb.displayPageId == showing && kb.keyImageSetFor(layout_) != 0) declared = true;
    }
    for (const auto& t : pageIt->second.texts)
      if (t.hasLayout(layout_)) declared = true;
    if (!declared) drawLayout_ = 0;
  }

  // Where a set declares no sizes, its pictures say them: read together.
  std::vector<std::pair<Id, int>> unsized;
  for (const auto& inst : pageIt->second.instances)
    if (const auto set = model.imageSets.find(inst.imageSetFor(drawLayout_));
        set != model.imageSets.end() && (set->second.widthPx <= 0 || set->second.heightPx <= 0) &&
        !inst.tilesFor(drawLayout_))
      unsized.emplace_back(set->first, inst.defaultImageIndex > 0 ? inst.defaultImageIndex : 1);
  readPictures(unsized);

  for (const auto& inst : pageIt->second.instances) {
    const auto setIt = model.imageSets.find(inst.imageSetFor(drawLayout_));
    if (setIt == model.imageSets.end()) continue;

    Item item;
    item.instanceId = inst.instanceId;
    item.imageSetId = inst.imageSetFor(drawLayout_);
    item.defaultIndex = inst.defaultImageIndex > 0 ? inst.defaultImageIndex : 1;
    item.layer = inst.layer;
    item.ownPlace = drawLayout_ == 0 || inst.hasLayout(drawLayout_);

    const auto sit = switchByInstance.find(inst.instanceId);

    // A drawn switch that the organ declares to be a KEY is not a drawstop.
    // Sets whose manuals are part of a photographed backdrop draw every key
    // this way; treating them as drawstops makes a manual that toggles
    // pictures and sounds nothing.
    if (sit != switchByInstance.end()) {
      const auto kk = model.keyboardKeys.find(sit->second->switchId);
      if (kk != model.keyboardKeys.end()) {
        KeyItem key;
        key.midiNote = kk->second.midiNote;
        key.keyboardId = kk->second.keyboardId;
        key.channel = clickTarget(key.keyboardId);
        key.litChannel = proc_.litChannelForKeyboard(key.keyboardId);
        key.imageSetId = inst.imageSetFor(drawLayout_);
        key.stock = setIt->second.name.find(MP_GRANDORGUE_STOCK_PREFIX) != std::string::npos;
        const auto also = sit->second->drawingAt(inst.instanceId);
        key.engagedIndex = also.indexEngaged;
        key.disengagedIndex = also.indexDisengaged;
        const int kw = setIt->second.widthPx;
        const int kh = setIt->second.heightPx;
        key.bounds = {inst.leftFor(drawLayout_), inst.topFor(drawLayout_),
                      kw > 0 ? kw : 12, kh > 0 ? kh : 60};
        if (kw <= 0 || kh <= 0)
          if (const juce::Image* img =
                  imageFor(key.imageSetId, key.disengagedIndex)) {
            key.bounds.setWidth(img->getWidth());
            key.bounds.setHeight(img->getHeight());
          }
        // Sharps are drawn over naturals and are the narrower of the two, so
        // the narrow ones have to be hit-tested first.
        key.sharp = isSharpPitchClass(pitchClassOf(key.midiNote));
        extent_ = extent_.getUnion(key.bounds);
        drawnKeys_.push_back(key);
        continue;
      }
    }

    if (sit != switchByInstance.end()) {
      item.switchId = sit->second->switchId;
      item.shownSwitchId =
          sit->second->dispShownSwitchId != 0 ? sit->second->dispShownSwitchId : item.switchId;
      const auto drawing = sit->second->drawingAt(inst.instanceId);
      item.engagedIndex = drawing.indexEngaged;
      item.disengagedIndex = drawing.indexDisengaged;
      item.clickable = sit->second->clickable;
      item.glows = item.clickable && sit->second->latching;
    }

    if (const auto cit = controlByInstance.find(inst.instanceId);
        cit != controlByInstance.end()) {
      item.controlId = cit->second->controlId;
      item.clickable = cit->second->clickable;
      item.controlHigherIsMore = cit->second->clickingHigherIncreasesValue;
    }

    // The set knows the frame size; the instance knows where it goes, and
    // whether it repeats to fill a larger rectangle.
    int w = setIt->second.widthPx;
    int h = setIt->second.heightPx;
    const int left = inst.leftFor(drawLayout_);
    const int top = inst.topFor(drawLayout_);
    // Most sets declare no size at all and let the bitmap say. Falling back to
    // a fixed box instead made a drawstop clickable only in its top-left
    // corner, so clicking the knob did nothing — which looked exactly like a
    // coupler that was not wired up.
    if ((w <= 0 || h <= 0) && !inst.tilesFor(drawLayout_)) {
      if (const juce::Image* img = imageFor(item.imageSetId, item.defaultIndex)) {
        w = img->getWidth();
        h = img->getHeight();
      } else if (setIt->second.clickRightPx > 0 && setIt->second.clickBottomPx > 0) {
        // No size declared and no picture to measure -- the images live in a
        // package that is not installed. The clickable area is the next best
        // measure of the control: a list item on Hajós is a 152x14 strip, and
        // the fixed box below made every one of them a 32x32 square piled on
        // its neighbours.
        w = setIt->second.clickRightPx;
        h = setIt->second.clickBottomPx;
      }
    }
    if (const int own = inst.widthFor(drawLayout_), high = inst.heightFor(drawLayout_);
        own > 0 && high > 0 && !inst.tilesFor(drawLayout_)) {
      item.scaled = own != w || high != h;
      item.bounds = {left, top, own, high};
    } else if (inst.tilesFor(drawLayout_)) {
      item.tiled = true;
      item.bounds = {left, top, inst.tileRightFor(drawLayout_) - left,
                     inst.tileBottomFor(drawLayout_) - top};
    } else {
      item.bounds = {left, top, w > 0 ? w : 32, h > 0 ? h : 32};
    }

    // The organ may name a smaller live area inside the picture.
    item.hitBounds = item.bounds;
    if (setIt->second.hasClickArea() && !item.tiled && (!item.scaled || isEditId(setIt->first))) {
      const auto& set = setIt->second;
      item.hitBounds = juce::Rectangle<int>(
          left + set.clickLeftPx, top + set.clickTopPx,
          set.clickRightPx - set.clickLeftPx,
          set.clickBottomPx - set.clickTopPx);
      // Of a picture of the organ file drawn at another size, the same part.
      if (item.scaled) {
        item.hitBounds = item.bounds;
        if (w > 0 && h > 0)
          item.hitBounds = juce::Rectangle<int>::leftTopRightBottom(
              left + set.clickLeftPx * item.bounds.getWidth() / w, top + set.clickTopPx * item.bounds.getHeight() / h,
              left + set.clickRightPx * item.bounds.getWidth() / w, top + set.clickBottomPx * item.bounds.getHeight() / h);
      }
    }

    extent_ = extent_.getUnion(item.bounds);
    items_.push_back(item);
  }

  // ScreenLayerNumber is paint order: low layers are the backdrop, high layers
  // the controls sitting on top of it. stable_sort so instances that share a
  // layer keep their file order, which is how overlapping artwork is authored.
  std::stable_sort(items_.begin(), items_.end(),
                   [](const Item& a, const Item& b) { return a.layer < b.layer; });
  for (auto& item : items_)
    if (item.switchId != 0) {
      item.loadedIndex = frameIndexFor(item);
      if (item.tiled || item.bounds.getWidth() * 3 > extent_.getWidth() || item.bounds.getHeight() * 3 > extent_.getHeight())
        item.glows = false;
    }

  // Keys that came from drawn switches go in front of the assembled ones, and
  // the sharps in front of those, so a click lands on the narrowest thing
  // under it.
  for (const auto& k : drawnKeys_)
    if (!k.sharp) keys_.push_back(k);
  for (const auto& k : drawnKeys_)
    if (k.sharp) keys_.push_back(k);
  drawnKeys_.clear();

  buildKeyboards(model, showing);
  buildTexts(model, showing);
  for (const auto& k : keys_) extent_ = extent_.getUnion(k.bounds);

  // How many layouts this organ offers. A set with one console size declares
  // no alternates at all, which is most of them.
  layoutCount_ = 1;
  for (const auto& [pid, page] : model.displayPages) {
    (void)pid;
    for (const auto& inst : page.instances)
      for (int a = 3; a >= 1; --a)
        if (inst.hasLayout(a)) layoutCount_ = std::max(layoutCount_, a + 1);
  }
  if (layout_ >= layoutCount_) layout_ = 0;

  // Whatever lies wholly outside the console screen the set was drawn for is
  // not part of the console. Template sets park their unused labels there --
  // Vasvar keeps five at x=1230 on a 1016-wide page -- and widening the
  // canvas to take them in showed them floating beside the organ. Only what
  // misses the screen entirely goes: a piece that overlaps its edge stays.
  // A page with a screen of its own (a GrandOrgue panel) is that size, and
  // what its images reach past it is cut, as GrandOrgue shows it: Alkmaar's
  // 700 x 400 panels lie on a far larger BackgroundBlack.png, and the page
  // took the image's size, the panel small in a corner of black (#1220).
  const bool ownScreen = pageIt->second.widthPx > 0 && pageIt->second.heightPx > 0;
  const int screenW = ownScreen ? pageIt->second.widthPx : model.consoleWidthPx[drawLayout_];
  const int screenH = ownScreen ? pageIt->second.heightPx : model.consoleHeightPx[drawLayout_];
  if (screenW > 0 && screenH > 0) {
    const juce::Rectangle<int> screen(0, 0, screenW, screenH);
    auto off = [&screen](const juce::Rectangle<int>& b) { return !b.intersects(screen); };
    items_.erase(std::remove_if(items_.begin(), items_.end(),
                                [&](const Item& i) { return off(i.bounds); }),
                 items_.end());
    texts_.erase(std::remove_if(texts_.begin(), texts_.end(),
                                [&](const TextItem& t) { return off(t.bounds); }),
                 texts_.end());
    keys_.erase(std::remove_if(keys_.begin(), keys_.end(),
                               [&](const KeyItem& k) { return off(k.bounds); }),
                keys_.end());
    extent_ = {};
    for (const auto& i : items_) extent_ = extent_.getUnion(i.bounds);
    for (const auto& t : texts_) extent_ = extent_.getUnion(t.bounds);
    for (const auto& k : keys_) extent_ = extent_.getUnion(k.bounds);
    if (ownScreen) extent_ = extent_.getIntersection(screen);
  }

  // What can be drawn: a GrandOrgue panel laid out for a screen smaller than
  // its rows puts its top rows above the origin, as GrandOrgue's own layout
  // does, and nothing is painted there. The page is measured from the origin
  // at the least, so no band of nothing is kept for them.
  extent_ = extent_.getIntersection({0, 0, 1 << 24, 1 << 24});
  hasArtwork_ = !items_.empty() || !keys_.empty() || !texts_.empty();
  const std::string firstOf = organRoot_ + "#" + std::to_string(layout_);
  if (pageIndex_ == 0) {
    firstExtent_ = extent_;
    firstOf_ = firstOf;
  } else if (firstOf_ != firstOf) {
    firstExtent_ = {};
    firstOf_.clear();
  }
  setSize(std::max(extent_.getRight(), 320), std::max(extent_.getBottom(), 240));

  // Only poll while there is something on screen whose picture can change
  // under the player's hands -- or by itself: a wind gauge moves with the
  // pressure, and a page of them has no keys.
  const bool anyControl = std::any_of(items_.begin(), items_.end(), [](const Item& i) {
    return i.switchId != 0 || i.controlId != 0;
  });
  quietTicks_ = 0;
  if (!keys_.empty() || anyControl)
    startTimer(kPlayingMs);
  else
    stopTimer();

  labelControls(model);
  buildControls(model);
}

// A set whose stop labels are pictures -- porcelain plates, engraved knobs --
// shows a row of blank buttons when its artwork package is missing (#826).
// Each control gets its stop's name, or its own, for that case. A control the
// set already writes a text over keeps that text alone: the pages built from
// standard components write black labels meant for these buttons.
void ConsoleView::labelControls(const OrganModel& model) {
  std::unordered_map<Id, juce::String> stopNames;
  for (const auto& [stopId, stop] : model.stops) {
    (void)stopId;
    const Id knob = proc_.playerSwitchFor(stop.controllingSwitchId);
    if (knob != 0 && !stop.name.empty()) stopNames[knob] = juce::String::fromUTF8(stop.name.c_str());
  }
  for (auto& item : items_) {
    item.fallbackLabel = {};
    if (item.switchId == 0 || item.tiled) continue;
    const bool written = std::any_of(texts_.begin(), texts_.end(), [&item](const TextItem& t) {
      return item.bounds.contains(t.bounds.getCentre());
    });
    if (written) continue;
    if (const auto it = stopNames.find(item.switchId); it != stopNames.end()) {
      item.fallbackLabel = it->second;
    } else if (const auto sw = model.switches.find(item.switchId); sw != model.switches.end()) {
      item.fallbackLabel = juce::String::fromUTF8(sw->second.name.c_str());
    }
  }
}

// The invisible components over the drawn controls: what a screen reader
// finds. The console paints its controls and takes their clicks as it always
// did; these carry the name, the state and the action only.
void ConsoleView::buildControls(const OrganModel& model) {
  controls_.clear();

  // The stops' drawstops, and the division each is in: the name a screen
  // reader reads.
  std::unordered_map<Id, juce::String> stopNames;
  for (const auto& [stopId, stop] : model.stops) {
    (void)stopId;
    const Id knob = proc_.playerSwitchFor(stop.controllingSwitchId);
    if (knob == 0) continue;
    const auto div = model.divisions.find(stop.divisionId);
    const juce::String division =
        div != model.divisions.end() ? juce::String(div->second.name) : juce::String();
    stopNames[knob] = juce::String(stop.name) +
                      (division.isNotEmpty() ? ", " + division : juce::String());
  }

  for (const auto& item : items_) {
    if (item.switchId == 0) continue;
    const auto sit = model.switches.find(item.switchId);
    if (sit == model.switches.end()) continue;

    juce::String name = stopNames.count(item.switchId) != 0
                             ? stopNames[item.switchId]
                             : juce::String(sit->second.name);
    if (name.isEmpty()) continue;

    auto control = std::make_unique<ConsoleControl>(name, item.switchId);
    control->setBounds(item.bounds);
    // The console takes the clicks; this is only there to be read.
    control->setInterceptsMouseClicks(false, false);
    control->setMomentary(!sit->second.latching);
    control->setDrawn(proc_.shownSwitchEngaged(item.switchId), false);
    // A stop with no pipes in this set cannot be drawn: say so, as the
    // tooltip over the knob does.
    if (const auto* why = proc_.unavailableFor(item.switchId);
        why != nullptr && why->noPipes)
      control->setDescription(TRANS("Not available"));
    const Id switchId = item.switchId;
    control->onToggle = [this, switchId] { toggleDrawnSwitch(switchId); };
    addAndMakeVisible(*control);
    controls_.push_back(std::move(control));
  }
}

// Keeps the drawn controls in step with the engine: a piston, a combination
// or MIDI moves a switch, and the screen reader is told.
void ConsoleView::refreshControlStates() {
  for (auto& control : controls_) {
    const bool drawn = proc_.shownSwitchEngaged(control->switchId());
    if (drawn != control->accessibleDrawn()) control->setDrawn(drawn);
  }
}

// The screen reader is offered the console's controls only while the console
// is on the screen: the plain stop list under it would otherwise be read
// twice.
void ConsoleView::setControlsAccessible(bool accessible) {
  if (controlsAccessible_ == accessible) return;
  controlsAccessible_ = accessible;
  for (auto& control : controls_) control->setAccessible(accessible);
}

// Draw the control or retire it, as a click on it does.
void ConsoleView::toggleDrawnSwitch(Id switchId) {
  // A stop with no pipes in this set is not drawn from the console: the
  // click is refused, and its tooltip says it is not available.
  if (const auto* why = proc_.unavailableFor(switchId);
      why != nullptr && why->noPipes && !proc_.shownSwitchEngaged(switchId))
    return;

  // A button the organ marks momentary -- Load, Save, Reset, a piston -- is
  // pressed and let go at once.
  const auto sw = proc_.organModel().switches.find(switchId);
  const bool momentary = sw != proc_.organModel().switches.end() && !sw->second.latching;
  if (momentary) {
    proc_.setSwitchEngaged(switchId, true);
    proc_.setSwitchEngaged(switchId, false);
  } else {
    proc_.setSwitchEngaged(switchId, !proc_.shownSwitchEngaged(switchId));
  }
}

void ConsoleView::buildTexts(const OrganModel& model, Id pageId) {
  const auto pageIt = model.displayPages.find(pageId);
  if (pageIt == model.displayPages.end()) return;

  // Text can be positioned relative to a drawn thing, so the instances of
  // this page have to be reachable by id.
  std::unordered_map<Id, const ImageSetInstance*> byId;
  for (const auto& inst : pageIt->second.instances)
    byId[inst.instanceId] = &inst;

#if JUCE_LINUX
  // What stands in for a face this machine does not have, found once. JUCE
  // searches the whole list of fonts for it at each label and each draw: with
  // 2,900 fonts a page of 250 labels in Arial took a second to draw.
  std::map<std::pair<juce::String, int>, std::optional<juce::Font>> standIns;
  const auto present = [&standIns](const juce::Font& font, const juce::String& text) {
    const auto [it, fresh] = standIns.try_emplace({font.getTypefaceName(), font.getStyleFlags()});
    if (fresh && font.getTypefacePtr() == nullptr) it->second = font.findSuitableFontForText("A");
    return it->second ? it->second->withHeight(font.getHeight()).findSuitableFontForText(text) : font;
  };
#endif

  for (const auto& t : pageIt->second.texts) {
    const std::string& text = t.textFor(drawLayout_);
    if (text.empty()) continue;

    // A missing style is not a missing label: the defaults are Arial 10,
    // normal weight, white, centred.
    TextStyle style;
    if (const auto sit = model.textStyles.find(t.styleFor(drawLayout_));
        sit != model.textStyles.end())
      style = sit->second;

    TextItem item;
    item.textId = t.textInstanceId;
    item.text = juce::String::fromUTF8(text.c_str());
    // The set names a Windows, a Mac and a Linux face for the same style.
    // Whichever this machine has is the one the engraver meant; JUCE falls
    // back to the default face when none of them is installed.
    juce::String face = juce::String::fromUTF8(style.faceWindows.c_str());
   #if JUCE_MAC
    if (!style.faceMac.empty()) face = juce::String::fromUTF8(style.faceMac.c_str());
   #elif JUCE_LINUX
    if (!style.faceLinux.empty()) face = juce::String::fromUTF8(style.faceLinux.c_str());
   #endif
    if (face.isEmpty()) face = "Arial";
    face = installedFace(face);
    // Font_SizePixels is a height in pixels, which is what JUCE wants.
    const float height = static_cast<float>(style.sizePx > 0 ? style.sizePx : 10);
    int flags = juce::Font::plain;
    if (style.weightCode >= 3) flags |= juce::Font::bold;
    if (style.italic) flags |= juce::Font::italic;
    if (style.underline) flags |= juce::Font::underlined;
    item.font = juce::Font(juce::FontOptions(face, height, flags));
#if JUCE_LINUX
    item.font = present(item.font, item.text);
#endif
    item.colour = juce::Colour(static_cast<juce::uint8>(style.red),
                               static_cast<juce::uint8>(style.green),
                               static_cast<juce::uint8>(style.blue));

    // The position is an anchor, and the alignment codes say which part of
    // the text sits on it.
    int x = t.xFor(drawLayout_);
    int y = t.yFor(drawLayout_);
    if (t.attachedInstanceId != 0 && t.posRelativeToInstance) {
      const auto ait = byId.find(t.attachedInstanceId);
      if (ait != byId.end()) {
        x += ait->second->leftFor(drawLayout_);
        y += ait->second->topFor(drawLayout_);
      }
    }

    const bool centred = style.hAlignCode == 0 || style.hAlignCode == 3;
    const bool rightAligned = style.hAlignCode == 2;
    const bool middle = textInMiddle(style.vAlignCode);
    // With a box, XPosPixels and YPosPixels are its top-left corner and the
    // alignment codes place the string INSIDE it. Treating that position as a
    // centre anchor pulled every boxed label half its own width to the left,
    // which is how this was first written.
    //
    // Without a box the position is the anchor itself: centred text sits
    // astride it, right-aligned text ends on it. Hajós centres "GREAT" on
    // x=508, the middle of its 252..764 manual, and "Exp.1" on the middle of
    // its shoe; hung from their left edge they sat half a word to the right.
    int w = t.boxWidthFor(drawLayout_);
    int h = t.boxHeightFor(drawLayout_);
    item.wrap = w > 0 && h > 0;
    if (!item.wrap) {
      w = juce::GlyphArrangement::getStringWidthInt(item.font, item.text) + 2;
      h = static_cast<int>(std::ceil(item.font.getHeight()));
      if (centred) x -= w / 2;
      else if (rightAligned) x -= w;
      if (middle) y -= h / 2;
      else if (style.vAlignCode == 2) y -= h;
    }

    const int horizontal = centred ? juce::Justification::horizontallyCentred
                           : rightAligned ? juce::Justification::right
                                          : juce::Justification::left;
    const int vertical = middle ? juce::Justification::verticallyCentred
                         : style.vAlignCode == 2 ? juce::Justification::bottom
                                                 : juce::Justification::top;
    item.justification = juce::Justification(horizontal | vertical);
    item.bounds = {x, y, w, h};
    extent_ = extent_.getUnion(item.bounds);
    texts_.push_back(std::move(item));
  }
}

void ConsoleView::buildKeyboards(const OrganModel& model, Id pageId) {
  // Sharps are collected separately and appended, so they paint over the
  // naturals they overlap and are hit-tested before them.
  std::vector<KeyItem> sharps;

  // Hauptwerk models the player's keys and the organ's keys as two separate
  // Keyboard rows drawn in exactly the same place: one accessible for input,
  // one for output. Drawing both would stack two identical manuals and make
  // every click ambiguous, so the second one is dropped. Identity is the
  // drawn geometry, not the name, which is set-specific.
  std::set<std::tuple<Id, int, int, int, int>> alreadyDrawn;

  // A keyboard is laid out in a stable order so which of a duplicated pair
  // wins does not depend on the hash table's iteration order.
  std::vector<const Keyboard*> ordered;
  ordered.reserve(model.keyboards.size());
  for (const auto& [kbId, kb] : model.keyboards) {
    (void)kbId;
    ordered.push_back(&kb);
  }
  std::sort(ordered.begin(), ordered.end(),
            [](const Keyboard* a, const Keyboard* b) {
              return a->keyboardId < b->keyboardId;
            });

  for (const Keyboard* kbp : ordered) {
    const Keyboard& kb = *kbp;
    // A keyboard with no image set is not drawn at all: an input-only manual
    // and most pedalboards are like this, and Hauptwerk does not draw them
    // either.
    const Id keySetId = kb.keyImageSetFor(drawLayout_);
    if (keySetId == 0 || kb.numKeys <= 0) continue;
    if (kb.displayPageId != pageId) continue;
    const auto ksIt = model.keyImageSets.find(keySetId);
    if (ksIt == model.keyImageSets.end()) continue;
    if (!alreadyDrawn
             .insert({keySetId, kb.dispLeftFor(drawLayout_), kb.dispTopFor(drawLayout_),
                      kb.numKeys, kb.firstMidiNote})
             .second)
      continue;
    const KeyImageSet& ks = ksIt->second;
    // A drawn manual belongs to one of the organ's keyboards, so its keys must
    // arrive on that keyboard's channel rather than on a fixed one.
    const int channel = clickTarget(kb.keyboardId);
    const int litChannel = proc_.litChannelForKeyboard(kb.keyboardId);

    int x = kb.dispLeftFor(drawLayout_);
    const int keyTop = kb.dispTopFor(drawLayout_);
    for (int i = 0; i < kb.numKeys; ++i) {
      const int note = kb.firstMidiNote + i;
      const int pc = pitchClassOf(note);
      const Id shape = keyShapeFor(ks, pc, i == 0, i == kb.numKeys - 1);

      if (shape != 0) {
        const auto setIt = model.imageSets.find(shape);
        if (setIt != model.imageSets.end()) {
          KeyItem item;
          item.midiNote = note;
          item.channel = channel;
          item.litChannel = litChannel;
          item.keyboardId = kb.keyboardId;
          item.imageSetId = shape;
          item.engagedIndex = ks.indexEngaged;
          item.disengagedIndex = ks.indexDisengaged;
          item.sharp = isSharpPitchClass(pc);
          item.stock = setIt->second.name.find(MP_GRANDORGUE_STOCK_PREFIX) != std::string::npos;
          // Key image sets normally declare no dimensions and let the bitmap
          // say. The images are tiny and cached, so asking is cheap, and the
          // answer is what makes a click land on the right key.
          int w = setIt->second.widthPx;
          int h = setIt->second.heightPx;
          if (w <= 0 || h <= 0) {
            if (const juce::Image* img = imageFor(shape, item.disengagedIndex)) {
              w = img->getWidth();
              h = img->getHeight();
            }
          }
          // No picture at all: the set names one of Hauptwerk's standard key
          // images, which that application ships and a sample set does not.
          // The manual is still fully described -- the spacings say how wide
          // a key is -- so draw it from those numbers rather than leaving a
          // hole where the keyboard should be.
          // The shape's clickable area, when it has one, is the key itself:
          // 12x52 for a standard manual natural, 6x28 for its sharp, 9x42 for
          // the harmonium's small pedals. Guessing from the spacing drew
          // those pedals 90 pixels tall, over the pistons beneath them.
          if ((w <= 0 || h <= 0) && setIt->second.clickRightPx > 0 &&
              setIt->second.clickBottomPx > 0) {
            item.synthetic = true;
            w = setIt->second.clickRightPx;
            h = setIt->second.clickBottomPx;
            // Pedal sets give a sharp the natural's whole length to click, but
            // it stands only on the back of the board; drawn full length the
            // pedalboard reads as a row of black and white stripes.
            if (item.sharp) {
              const auto nat = model.imageSets.find(keyShapeFor(ks, 0, false, false));
              if (nat != model.imageSets.end() && nat->second.clickBottomPx == h)
                h = (h * 3) / 5;
            }
          }
          if (w <= 0 || h <= 0) {
            item.synthetic = true;
            const int unit = ks.spacingNaturalToNatural > 0
                                 ? ks.spacingNaturalToNatural
                                 : 12;
            if (item.sharp) {
              w = std::max(3, (unit * 11) / 20);
              h = unit * 3;
            } else {
              w = std::max(4, unit - 1);
              h = unit * 5;
            }
          }
          // Every key hangs from the same top edge; a sharp is simply a
          // shorter image, so it needs no vertical offset of its own.
          item.bounds = {x, keyTop, w > 0 ? w : 12, h > 0 ? h : 60};
          (item.sharp ? sharps : keys_).push_back(item);
        }
      }
      x += keyAdvance(ks, pc);
    }
  }

  keys_.insert(keys_.end(), sharps.begin(), sharps.end());
}

int ConsoleView::keyAt(juce::Point<int> p, int* outChannel) const {
  // Back to front: the sharps are last in the list and sit on top.
  for (auto it = keys_.rbegin(); it != keys_.rend(); ++it)
    if (it->bounds.contains(p)) {
      // A manual no channel reaches cannot be played from its picture either.
      if (it->channel == 0) return -1;
      if (outChannel != nullptr) *outChannel = it->channel;
      return it->midiNote;
    }
  return -1;
}

juce::Rectangle<int> ConsoleView::keysBounds() const {
  juce::Rectangle<int> r;
  for (const auto& k : keys_) r = r.getUnion(k.bounds);
  return r;
}

void ConsoleView::timerCallback() {
  if (frozen_.isValid()) return;
  // The engine marks each key down on the manual it played, every block, so a
  // key lights up whether it was pressed on screen or on the player's own
  // console, and only on the manual it reached.
  // A window nobody can see has nothing to keep up to date; what moved while
  // it was hidden is found on the first look after it is shown again. Four
  // looks a second until then: every look of a timer wakes two threads.
  if (!isShowing()) {
    // The console is off the screen: its controls are not offered to a screen
    // reader either, or the plain stop list under it would be read twice.
    setControlsAccessible(false);
    if (getTimerInterval() != kHiddenMs) startTimer(kHiddenMs);
    return;
  }
  setControlsAccessible(true);
  lookAtLoading();

  // Thirty looks a second while the organ is being played, ten once nothing
  // has moved for two seconds. The first key after a pause lights up to a
  // tenth of a second late, and the organ at rest is woken a third as often.
  if (lookForChanges()) {
    quietTicks_ = 0;
    if (getTimerInterval() != kPlayingMs) startTimer(kPlayingMs);
  } else if (getTimerInterval() != kRestingMs && ++quietTicks_ >= kQuietTicks) {
    startTimer(kRestingMs);
  }
}

void ConsoleView::lookAtLoading() {
  const bool coming = proc_.showLoadedStops() && proc_.samplesFilling().samples > 0;
  if (!coming && loadedGlow_ <= 0.0f) return;
  // Three looks a second: the shares move slowly, and a load has the
  // processor's work to do.
  const int every = juce::jmax(1, 330 / juce::jmax(1, getTimerInterval()));
  if (coming && ++loadedTick_ % every != 0) return;
  const auto before = loadedShare_;
  if (coming) {
    loadedShare_ = proc_.loadedShareOfStops();
    loadedGlow_ = 1.0f;
  } else {
    loadedGlow_ = juce::jmax(0.0f, loadedGlow_ - 0.07f);
    if (loadedGlow_ <= 0.0f) loadedShare_.clear();
  }
  for (const auto& item : items_) {
    if (item.switchId == 0) continue;
    const auto was = before.find(item.switchId);
    if (was == before.end() && loadedShare_.count(item.switchId) == 0) continue;
    const auto now = loadedShare_.find(item.switchId);
    if (coming && was != before.end() && now != loadedShare_.end() && std::abs(now->second - was->second) < 0.02f) continue;
    repaint(item.bounds.expanded(1));
  }
}

bool ConsoleView::lookForChanges() {
  if (frozen_.isValid()) return false;
  // The player may have moved a manual to another channel in Settings since
  // the console was built; the drawn keys follow without a reload. Routing is
  // worked out once per manual and a few times a second: it walks the MIDI
  // map, and asking for every key on every tick was most of this timer's cost.
  if (++routingTick_ >= kRoutingEvery) {
    routingTick_ = 0;
    Id seen = 0;
    int click = 0, lit = 0;
    bool have = false;
    for (auto& k : keys_) {
      if (!have || k.keyboardId != seen) {
        seen = k.keyboardId;
        click = clickTarget(seen);
        lit = proc_.litChannelForKeyboard(seen);
        have = true;
      }
      k.channel = click;
      k.litChannel = lit;
    }
  }

  // Only what changed is repainted, each thing in its own rectangle. A key
  // going down used to repaint every manual and whatever lay between them,
  // and a stop the whole console.
  int changed = 0;
  juce::Rectangle<int> first;
  auto mark = [&](juce::Rectangle<int> r) {
    // One pixel more: the console may be drawn scaled, and an edge then
    // shares a pixel with its neighbour.
    r = r.expanded(1);
    if (changed == 0) first = r;
    else if (changed < kRepaintWhole) {
      if (changed == 1) repaint(first);
      repaint(r);
    }
    ++changed;
  };

  // The engine marks each key down on the manual it played, every block, so a
  // key lights up whether it was pressed on screen or on the player's own
  // console, on the manual it reached and on those its couplers carry it to.
  //
  // Every other look, fifteen times a second: a key lit a fifteenth of a
  // second late reads as played, and drawing keys was the window's largest
  // cost in a fast passage. With the keys not shown (View menu) they are not
  // looked at, and any still lit go dark once.
  //
  // The key held with the mouse or a finger shows down whatever the View
  // menu says: a click on a manual answers the hand that made it (#1012).
  const bool showKeys = proc_.showPlayedKeys();
  if (!showKeys || (++keyTick_ & 1) == 0) {
    // A key struck between two looks lights all the same, and any lit key
    // stays lit a moment: a fast passage's notes last less than a look apart,
    // and the hands are seen playing rather than a still keyboard.
    const double now = juce::Time::getMillisecondCounterHiRes();
    for (auto& k : keys_) {
      const bool held = heldKey_ >= 0 && k.midiNote == heldKey_ && k.channel == heldChannel_;
      bool down = held || (showKeys && (proc_.keyStruckOnKeyboard(k.keyboardId, k.midiNote) ||
                                        proc_.keyDownOnKeyboard(k.keyboardId, k.midiNote) ||
                                        proc_.keyCoupledOnKeyboard(k.keyboardId, k.midiNote)));
      if (down) k.litUntilMs = now + kMinLitMs;
      else if (showKeys && now < k.litUntilMs) down = true;
      if (down == k.shownDown) continue;
      k.shownDown = down;
      mark(k.bounds);
    }
  }

  // The drawstops are watched the same way, and for the same reason: a stop
  // can change without anyone clicking it. A piston, a combination, the
  // sequencer or the command line all move the switch in the engine, and
  // repainting only on a mouse click leaves the jamb showing the registration
  // the player last set by hand rather than the one that is actually drawn.
  for (auto& item : items_) {
    if (item.switchId == 0 && item.controlId == 0) continue;
    const int frame = frameIndexFor(item);
    const bool on = shownGlow_ && item.glows && switchedOn(item);
    if (frame == item.shownIndex && on == item.shownOn) continue;
    item.shownIndex = frame;
    item.shownOn = on;
    mark(shownGlow_ && item.glows ? item.bounds.expanded(glowReach(item)) : item.bounds);
  }

  // The screen reader is told the state of the drawn controls as well: the
  // control it is reading changes when a piston, a combination or MIDI moves
  // it.
  refreshControlStates();

  // The frame round the control being learned, which comes and goes without
  // any control changing its picture.
  const auto& map = proc_.midiMap();
  const int64_t learning = map.learning()
                               ? (static_cast<int64_t>(map.learningKind()) << 40) ^
                                     static_cast<int64_t>(map.learningTarget())
                               : -1;
  const bool learningMoved = learning != shownLearning_ || shownGlow_ != proc_.stopGlow();
  shownGlow_ = proc_.stopGlow();
  shownLearning_ = learning;

  // Many at once -- a general piston, a cancel, the first tick of a page --
  // is one repaint of the lot.
  if (learningMoved || changed >= kRepaintWhole) repaint();
  else if (changed == 1) repaint(first);
  return changed > 0 || learningMoved;
}

juce::String ConsoleView::pageName(int index) const {
  if (index < 0 || index >= static_cast<int>(pageIds_.size())) return {};
  const auto& pages = model().displayPages;
  const auto it = pages.find(pageIds_[static_cast<size_t>(index)]);
  if (it == pages.end() || it->second.name.empty())
    return TRANS("Page %1").replace("%1", juce::String(index + 1));
  return juce::String::fromUTF8(it->second.name.c_str());
}

Id ConsoleView::currentPageId() const {
  return pageIndex_ >= 0 && pageIndex_ < static_cast<int>(pageIds_.size()) ? pageIds_[static_cast<size_t>(pageIndex_)] : 0;
}

void ConsoleView::showLook(std::shared_ptr<const OrganModel> look) {
  const bool same = (look_ != nullptr) == (look != nullptr);
  if (!same) forgetPictures();
  look_ = std::move(look);
  if (frozen_.isValid()) return;
  rebuild();
  repaint();
}

void ConsoleView::forgetPicture(Id imageSet) {
  std::erase_if(cache_, [&](const auto& one) { return static_cast<Id>(one.first >> 20) == imageSet; });
  std::erase_if(scaled_, [&](const auto& one) { return one.first[0] == imageSet; });
  std::erase_if(glows_, [&](const auto& one) { return one.first[0] == imageSet; });
}

std::vector<ConsoleView::Drawn> ConsoleView::drawn() const {
  std::vector<Drawn> out;
  for (const auto& item : items_) {
    Drawn d;
    d.id = item.instanceId;
    d.switchId = item.switchId;
    d.controlId = item.controlId;
    d.layer = item.layer;
    d.bounds = d.touch = item.bounds;
    // A part too small to be the thing itself is one a set gives up on.
    if (item.hitBounds.getWidth() * 4 > item.bounds.getWidth() && item.hitBounds.getHeight() * 4 > item.bounds.getHeight()) d.touch = item.hitBounds;
    const bool wide = item.bounds.getWidth() * 3 > extent_.getWidth(), high = item.bounds.getHeight() * 3 > extent_.getHeight();
    d.background = item.switchId == 0 && item.controlId == 0 && (item.tiled || (wide && high));
    out.push_back(d);
  }
  for (const auto& t : texts_) {
    Drawn d;
    d.kind = Drawn::Kind::Text;
    d.id = t.textId;
    d.bounds = d.touch = t.bounds;
    out.push_back(d);
  }
  std::map<Id, juce::Rectangle<int>> manuals;
  for (const auto& k : keys_) manuals[k.keyboardId] = manuals[k.keyboardId].getUnion(k.bounds);
  for (const auto& [keyboard, bounds] : manuals) {
    Drawn d;
    d.kind = Drawn::Kind::Keyboard;
    d.id = keyboard;
    d.bounds = d.touch = bounds;
    out.push_back(d);
  }
  return out;
}

void ConsoleView::shift(const std::vector<Drawn>& things, juce::Point<int> by) {
  const auto step = by - shifted_;
  if (step == juce::Point<int>()) return;
  shifted_ = by;
  std::set<Id> pictures, texts, keyboards;
  for (const auto& d : things) (d.kind == Drawn::Kind::Picture ? pictures : d.kind == Drawn::Kind::Text ? texts : keyboards).insert(d.id);
  const auto move = [&](juce::Rectangle<int>& bounds) {
    repaint(bounds.expanded(1));
    bounds += step;
    repaint(bounds.expanded(1));
  };
  for (auto& item : items_)
    if (pictures.count(item.instanceId) != 0) {
      move(item.bounds);
      item.hitBounds += step;
    }
  for (auto& t : texts_)
    if (texts.count(t.textId) != 0) move(t.bounds);
  for (auto& k : keys_)
    if (keyboards.count(k.keyboardId) != 0) move(k.bounds);
}

bool ConsoleView::isPortrait(int layout) const {
  const auto& m = model();
  return layout >= 0 && layout < 4 && m.consoleWidthPx[layout] > 0 &&
         m.consoleHeightPx[layout] > m.consoleWidthPx[layout];
}

int ConsoleView::layoutForShape(bool tall) const {
  if (isPortrait(layout_) == tall) return layout_;
  for (int l = 0; l < layoutCount_; ++l)
    if (isPortrait(l) == tall) return l;
  return layout_;
}

void ConsoleView::setLayout(int layout) {
  if (layout < 0 || layout == layout_) return;
  layout_ = layout;
  if (frozen_.isValid()) return;  // drawn so by the rebuild that ends the load
  keepPictures();
  layOutPage();
  repaint();
}

float ConsoleView::fitScale(juce::Rectangle<int> art, juce::Rectangle<int> first,
                            juce::Rectangle<int> area, bool fillSmall) {
  // The artwork's own bounds: a page whose drawing does not start at the
  // origin is measured from where it starts, and keeps no band of nothing
  // beside it.
  if (art.getWidth() <= 0 || art.getHeight() <= 0) return 1.0f;
  const auto fit = [&area](juce::Rectangle<int> r) {
    return juce::jmin(static_cast<float>(area.getWidth()) / static_cast<float>(r.getWidth()),
                      static_cast<float>(area.getHeight()) / static_cast<float>(r.getHeight()));
  };
  float scale = fit(art);
  // Half the first page or less, both ways: a small panel of its own. It is
  // magnified as the console is, and no further, unless the player asks for
  // the small pages to fill the window.
  if (!fillSmall && first.getWidth() >= art.getWidth() * 2 && first.getHeight() >= art.getHeight() * 2)
    scale = juce::jmin(scale, fit(first));
  return scale;
}

void ConsoleView::setPage(int index) {
  if (index < 0 || index >= static_cast<int>(pageIds_.size())) return;
  pageIndex_ = index;
  if (frozen_.isValid()) return;
  keepPictures();
  layOutPage();
  repaint();
}

int ConsoleView::frameIndexFor(const Item& item) const {
  // A dragged control picks its frame from its position, off the staircase
  // the organ declares for its image set.
  if (item.controlId != 0) {
    const auto& stages = model().continuousControlStages;
    const auto it = stages.find(item.imageSetId);
    if (it == stages.end() || it->second.empty()) return item.defaultIndex;
    const int v = proc_.continuousControlValue(item.controlId);
    // First band whose top is at or above the value. Sorted ascending at
    // load, so this is the lowest band that still contains it.
    for (const auto& s : it->second)
      if (v <= s.highestValue) return s.imageIndex;
    // Above every declared band: the organ drew the top of the travel.
    return it->second.back().imageIndex;
  }

  if (item.switchId == 0) return item.defaultIndex;
  const bool on = proc_.shownSwitchEngaged(item.shownSwitchId != 0 ? item.shownSwitchId : item.switchId);
  const int chosen = on ? item.engagedIndex : item.disengagedIndex;
  // A set that names no frame for a state falls back to what the instance
  // declares, rather than drawing nothing.
  return chosen > 0 ? chosen : item.defaultIndex;
}

bool ConsoleView::switchedOn(const Item& item) const {
  return item.switchId != 0 &&
         proc_.shownSwitchEngaged(item.shownSwitchId != 0 ? item.shownSwitchId : item.switchId);
}

juce::Image ConsoleView::glowFor(const juce::Image& picture, juce::Rectangle<int> size, juce::Rectangle<int> area,
                                 int reach) {
  const int w = size.getWidth(), h = size.getHeight(), W = w + 2 * reach, H = h + 2 * reach;
  // The shape, a byte a pixel.
  std::vector<uint8_t> shape(static_cast<size_t>(W) * static_cast<size_t>(H), 0);
  const auto at = [W](int x, int y) { return static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x); };
  bool cut = false, any = false;
  if (picture.isValid() && picture.hasAlphaChannel()) {
    const juce::Image::BitmapData px(picture, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < juce::jmin(h, px.height); ++y)
      for (int x = 0; x < juce::jmin(w, px.width); ++x) {
        const bool in = px.getPixelColour(x, y).getAlpha() >= 128;
        shape[at(x + reach, y + reach)] = in ? 1 : 0;
        any = any || in;
        cut = cut || !in;
      }
  }
  if (!cut || !any) {
    juce::Image mask(juce::Image::ARGB, W, H, true);
    {
      juce::Graphics g(mask);
      g.setColour(juce::Colours::white);
      const auto r = area.translated(reach, reach).toFloat();
      g.fillRoundedRectangle(r, juce::jmin(r.getWidth(), r.getHeight()) * 0.15f);
    }
    const juce::Image::BitmapData px(mask, juce::Image::BitmapData::readOnly);
    for (int y = 0; y < H; ++y)
      for (int x = 0; x < W; ++x) shape[at(x, y)] = px.getPixelColour(x, y).getAlpha() >= 128 ? 1 : 0;
  }
  // How far each pixel is from the shape along its row, then over the rows.
  const int far = reach + 1;
  std::vector<int> along(shape.size(), far);
  for (int y = 0; y < H; ++y) {
    for (int x = 0, d = far; x < W; ++x) along[at(x, y)] = d = shape[at(x, y)] ? 0 : juce::jmin(far, d + 1);
    for (int x = W - 1, d = far; x >= 0; --x) {
      d = juce::jmin(along[at(x, y)], d + 1);
      along[at(x, y)] = d;
    }
  }
  juce::Image out(juce::Image::ARGB, W, H, true);
  juce::Image::BitmapData to(out, juce::Image::BitmapData::writeOnly);
  const juce::Colour bright(0xffffd400), dark(0xff000000);
  const float rim = juce::jmax(1.0f, static_cast<float>(reach) * 0.25f);  // the dark edge
  for (int y = 0; y < H; ++y)
    for (int x = 0; x < W; ++x) {
      if (shape[at(x, y)]) {
        to.setPixelColour(x, y, bright.withAlpha(0.18f));
        continue;
      }
      int best = far * far;
      for (int dy = -reach; dy <= reach; ++dy)
        if (y + dy >= 0 && y + dy < H) {
          const int dx = along[at(x, y + dy)];
          best = juce::jmin(best, dx * dx + dy * dy);
        }
      const float d = std::sqrt(static_cast<float>(best)), left = static_cast<float>(reach) + 0.5f - d;
      if (left <= 0.0f) continue;
      to.setPixelColour(x, y, left > rim ? bright : dark.withAlpha(0.8f * juce::jmin(1.0f, left)));
    }
  return out;
}

void ConsoleView::paintGlows(juce::Graphics& g) {
  for (const auto& item : items_) {
    if (!item.glows || !switchedOn(item)) continue;
    const int reach = glowReach(item);
    if (!g.clipRegionIntersects(item.bounds.expanded(reach))) continue;
    const int frame = frameIndexFor(item);
    const auto area = item.hitBounds.translated(-item.bounds.getX(), -item.bounds.getY());
    auto& glow = glows_[{static_cast<int64_t>(item.imageSetId), frame, item.bounds.getWidth(), item.bounds.getHeight(),
                         area.getX(), area.getY(), (static_cast<int64_t>(area.getWidth()) << 32) | area.getHeight()}];
    if (glow.isNull()) {
      const juce::Image* img = pictureFor(item, frame);
      glow = glowFor(img != nullptr ? *img : juce::Image(), item.bounds.withZeroOrigin(), area, reach);
    }
    g.setOpacity(1.0f);
    g.drawImageAt(glow, item.bounds.getX() - reach, item.bounds.getY() - reach);
  }
}

const juce::Image* ConsoleView::imageFor(Id imageSetId, int index) {
  const int64_t key = cacheKey(imageSetId, index);
  const auto it = cache_.find(key);
  if (it != cache_.end())
    return it->second.isValid() ? &it->second : nullptr;

  const auto& model = this->model();
  const auto setIt = model.imageSets.find(imageSetId);
  if (setIt == model.imageSets.end()) {
    cache_[key] = juce::Image();
    return nullptr;
  }

  const ImageSet& set = setIt->second;
  const ImageSetElement* element = elementFor(set, index);
  if (element == nullptr || element->bitmapFile.empty()) {
    cache_[key] = juce::Image();
    return nullptr;
  }

  juce::Image img = readPicture(set, element->bitmapFile);

  // Anything else from those components -- dials, needles, expression shoes,
  // list items -- has a stand-in of the same name, drawn by
  // tools/gen-standard.py, so the controls the set wired to them can be seen
  // moving and the labels written for them have something to sit on.
  if (!img.isValid() && isStandardPackage(set.packageId))
    img = standardStandIn(element->bitmapFile);

  // Wood the set expected from Hauptwerk's own components and could not find:
  // one of ours instead, drawn as a repeating fill, so the page keeps its
  // panels rather than showing black.
  if (!img.isValid() && isStandardPackage(set.packageId)) {
    const std::string& name =
        element->bitmapFile.find_first_of("0123456789") != std::string::npos
            ? element->bitmapFile
            : set.name;
    // Only the seamless backgrounds. "Button06-Wood-Large-Off" is a wooden
    // stop button, and tiling wood in its place buried the harmonium's
    // console under 256-pixel planks.
    if (juce::String(name).containsIgnoreCase("seamless")) {
      img = woodTileFor(name);
      if (img.isValid()) generatedWood_.insert(imageSetId);
    }
  }

  cache_[key] = img; // a failed load is cached too, so it is not retried
  return img.isValid() ? &cache_[key] : nullptr;
}

void ConsoleView::readPictures(const std::vector<std::pair<Id, int>>& frames) {
  struct Picture {
    int64_t key = 0;
    const ImageSet* set = nullptr;
    const ImageSetElement* element = nullptr;
    juce::Image image;
  };
  std::vector<Picture> wanted;
  std::set<int64_t> seen;
  const auto& sets = model().imageSets;
  for (const auto& [setId, index] : frames) {
    const int64_t key = cacheKey(setId, index);
    const auto set = sets.find(setId);
    if (set == sets.end() || cache_.count(key) != 0 || !seen.insert(key).second) continue;
    // The standard components have stand-ins, which imageFor draws.
    const ImageSetElement* element = elementFor(set->second, index);
    if (element != nullptr && !element->bitmapFile.empty() && !isStandardPackage(set->second.packageId))
      wanted.push_back({key, &set->second, element, {}});
  }
  // No more than eight: the organ may be playing.
  inParallel(wanted.size(), std::min(8, loadingThreads()),
             [&](size_t i) { wanted[i].image = readPicture(*wanted[i].set, wanted[i].element->bitmapFile); });
  for (auto& picture : wanted) cache_[picture.key] = std::move(picture.image);
}

juce::Image ConsoleView::readPicture(const ImageSet& set, const std::string& bitmapFile) const {
  const auto read = [](const std::filesystem::path& path) {
    return loadConsoleImage(juce::File(juce::String::fromUTF8(mp::utf8Of(path).c_str())));
  };
  juce::Image picture = read(standardComponent(locate(bitmapFile, set.packageId), bitmapFile, set.packageId));
  // Without its mask a round drawstop is drawn as the square it is stored as.
  if (picture.isValid() && !set.transparencyMaskFile.empty())
    picture = maskedImage(picture, read(locate(set.transparencyMaskFile, set.packageId)));
  return picture;
}

// The organ's root first, then the places its other packages were found in.
std::filesystem::path ConsoleView::locate(const std::string& fileName, Id packageId) const {
  // Beside the organ file, for the pictures the organ editor adds.
  const auto& folders = model().packageFolders;
  if (const auto folder = folders.find(packageId); folder != folders.end())
    return resolveIgnoringCase(resolveBitmap(folder->second, fileName, packageId));
  const auto own = resolveIgnoringCase(resolveBitmap(organRoot_, fileName, packageId));
  std::error_code ec;
  if (proc_.artworkRoots().empty() || std::filesystem::exists(own, ec)) return own;
  for (const auto& root : proc_.artworkRoots()) {
    const auto there = resolveIgnoringCase(resolveBitmap(root, fileName, packageId));
    if (std::filesystem::exists(there, ec)) return there;
  }
  return own;
}

const juce::Image* ConsoleView::pictureFor(const Item& item, int index) {
  const juce::Image* own = imageFor(item.imageSetId, index);
  if (own == nullptr || !item.scaled) return own;
  auto& img = scaled_[{item.imageSetId, index, item.bounds.getWidth(), item.bounds.getHeight()}];
  if (img.isNull())
    img = own->rescaled(juce::jmax(1, item.bounds.getWidth()), juce::jmax(1, item.bounds.getHeight()), juce::Graphics::highResamplingQuality);
  return &img;
}

std::filesystem::path ConsoleView::standardComponent(const std::filesystem::path& found,
                                                     const std::string& fileName,
                                                     Id packageId) const {
  std::error_code ec;
  if (!isStandardPackage(packageId) || std::filesystem::exists(found, ec))
    return found;
  // A Hauptwerk installation keeps these packages beside its sample sets, and
  // the libraries the player has loaded from are remembered.
  for (const auto& lib : proc_.sampleLibraries()) {
    const auto candidate = resolveIgnoringCase(
        resolveBitmap(lib.getFullPathName().toStdString(), fileName, packageId));
    if (std::filesystem::exists(candidate, ec)) return candidate;
  }
  return found;
}

void ConsoleView::paint(juce::Graphics& g) {
  g.fillAll(juce::Colour(0xff0d0f12));
  if (frozen_.isValid()) {
    g.drawImageAt(frozen_, 0, 0);
    return;
  }

  if (!hasArtwork_) {
    g.setColour(juce::Colours::grey);
    g.drawText(TRANS("This organ ships no console artwork on this page."),
               getLocalBounds(), juce::Justification::centred);
    return;
  }

  // The page's pictures together, before the first of them is drawn: one
  // after another they kept a page of a hundred waiting.
  if (!picturesRead_) {
    picturesRead_ = true;
    std::vector<std::pair<Id, int>> frames;
    for (const auto& item : items_) frames.emplace_back(item.imageSetId, frameIndexFor(item));
    for (const auto& k : keys_)
      if (!k.synthetic) frames.emplace_back(k.imageSetId, k.shownDown ? k.engagedIndex : k.disengagedIndex);
    readPictures(frames);
  }

  int drawn = 0, missing = 0;
  // Two passes. GrandOrgue repaints a control only when its state changes,
  // over whatever was painted last, so a control that has moved since the
  // organ came up shows above the artwork laid over it: Aubigny covers its
  // drawstops and six full-page switches with one console picture, and a stop
  // drawn, or a page called up, appears on top of it (#155). Controls still as
  // they were at load keep their place in the order.
  for (int pass = 0; pass < 2; ++pass)
  for (const auto& item : items_) {
    // A stop drawn at its primary place in an alternate layout keeps its
    // place in the order: lifted, its primary picture showed through the
    // portrait jamb of St John Upper Norwood beside the portrait one (#308).
    const bool moved = item.switchId != 0 && item.ownPlace && item.loadedIndex >= 0 &&
                       frameIndexFor(item) != item.loadedIndex;
    if (moved != (pass == 1)) continue;
    const juce::Image* img = pictureFor(item, frameIndexFor(item));
    if (img == nullptr) {
      ++missing;
      // A control whose picture is not here still has to be seen and clicked.
      // Sets that build their control pages from "Hauptwerk Standard
      // Components" -- a package that ships with Hauptwerk, not with the set
      // -- write black labels meant to sit on light buttons. Without the
      // buttons that is black on black, and the page reads as empty. Draw a
      // plain one, lit when engaged, so the label and the state are legible.
      if (item.switchId != 0 && !item.tiled) {
        const bool on = frameIndexFor(item) == item.engagedIndex;
        const auto r = item.bounds.toFloat().reduced(1.0f);
        g.setColour(on ? juce::Colour(0xffe6cf7a) : juce::Colour(0xffc9c4b8));
        g.fillRoundedRectangle(r, 3.0f);
        g.setColour(juce::Colour(0xff5a5446));
        g.drawRoundedRectangle(r, 3.0f, 1.0f);
        if (item.fallbackLabel.isNotEmpty()) {
          // Sized to the button: up to three lines, as a stop plate writes
          // a long name.
          const auto box = item.bounds.reduced(4, 2);
          const float height = juce::jlimit(9.0f, 16.0f, static_cast<float>(item.bounds.getHeight()) * 0.3f);
          g.setFont(juce::FontOptions(height));
          g.setColour(juce::Colour(0xff2a261e));
          g.drawFittedText(item.fallbackLabel, box, juce::Justification::centred, 3, 0.7f);
        }
      }
      continue;
    }
    // Generated wood is a tile whatever the instance says, so it covers the
    // panel it stands in for rather than a 256-pixel square of it.
    if (item.tiled || generatedWood_.count(item.imageSetId) != 0) {
      // Repeat the tile across the declared rectangle. A backdrop authored as
      // an 85-pixel strip covers a 1536-wide page this way; drawing it once
      // leaves a sliver of artwork and bare background beside it.
      g.saveState();
      g.reduceClipRegion(item.bounds);
      g.setTiledImageFill(*img, item.bounds.getX(), item.bounds.getY(), 1.0f);
      g.fillRect(item.bounds);
      g.restoreState();
    } else {
      // An image is drawn with the alpha of the colour last set. The veil
      // below sets a translucent one, and every knob drawn after a veiled
      // stop came out at 55%, the wood showing through it (#573).
      g.setOpacity(1.0f);
      g.drawImageAt(*img, item.bounds.getX(), item.bounds.getY(), false);
    }
    // A stop left out of the load still draws and moves, and makes no sound:
    // veiled, so it is not taken for a broken one. In the picture's own
    // shape: a veil over its whole rectangle laid a dark square around every
    // round knob (#304). A tooltip says why (getTooltip).
    if (item.switchId != 0 && proc_.unloadedSwitches().count(item.switchId) != 0) {
      g.setColour(juce::Colours::black.withAlpha(0.55f));
      if (item.tiled || generatedWood_.count(item.imageSetId) != 0)
        g.fillRect(item.bounds);
      else
        g.drawImageAt(*img, item.bounds.getX(), item.bounds.getY(), true);
    }
    // Blue-green, far from the amber of a lit stop, in the picture's shape.
    if (loadedGlow_ > 0.0f && item.switchId != 0)
      if (const auto in = loadedShare_.find(item.switchId); in != loadedShare_.end() && in->second > 0.0f) {
        const auto light = juce::Colour(0xff2fd6c3).withAlpha(loadedGlow_ * (0.10f + 0.32f * in->second));
        const bool outlined = !item.tiled && generatedWood_.count(item.imageSetId) == 0 && img->hasAlphaChannel() &&
                              img->getPixelAt(0, 0).getAlpha() < 128;
        if (outlined) {
          g.setColour(light);
          g.drawImageAt(*img, item.bounds.getX(), item.bounds.getY(), true);
        } else {
          // A photograph with the wood round the knob in it: a round light
          // that has faded out before the picture ends.
          const auto area = item.bounds.toFloat();
          const float across = area.getWidth() * 0.5f;
          const auto middle = area.getCentre();
          juce::ColourGradient fades(light.withMultipliedAlpha(1.4f), middle.x, middle.y, light.withAlpha(0.0f),
                                     middle.x + across, middle.y, true);
          fades.addColour(0.62, light.withMultipliedAlpha(1.2f));
          const juce::Graphics::ScopedSaveState keep(g);
          g.addTransform(juce::AffineTransform::scale(1.0f, area.getHeight() / juce::jmax(1.0f, area.getWidth()), middle.x, middle.y));
          g.setGradientFill(fades);
          g.fillEllipse(juce::Rectangle<float>(2.0f * across, 2.0f * across).withCentre(middle));
        }
      }
    ++drawn;
  }

  if (proc_.stopGlow()) paintGlows(g);

  // Engraved text sits on the furniture it labels, so it is drawn after the
  // artwork and before the manuals.
  for (const auto& t : texts_) {
    g.setFont(t.font);
    g.setColour(t.colour);
    // Text with a box breaks at its spaces, as the set's own program breaks
    // it; it is never squeezed sideways onto one line first (#452). Only a
    // word wider than the box on its own is narrowed to fit.
    if (t.wrap)
      g.drawFittedText(t.text, t.bounds, t.justification, 8, 1.0f);
    else
      g.drawText(t.text, t.bounds, t.justification, false);
    ++drawn;
  }

  // The manuals go on top of the console furniture: a drawn manual is the one
  // thing on the page whose picture changes while the player is playing.
  for (const auto& k : keys_) {
    // Lit from the manual's own keys, which the engine sets where it plays
    // a note on this manual: a key lights on the manual it reached, and a
    // key from another device on the same channel does not light this one.
    const bool down = k.shownDown;
    const int frame = down ? k.engagedIndex : k.disengagedIndex;
    if (k.synthetic) {
      // Ivory and ebony, with the pressed key shaded rather than moved: the
      // set gives no travel, and a key that jumps would be a lie about it.
      const juce::Colour face =
          k.sharp ? juce::Colour(down ? 0xff454545 : 0xff1a1a1a)
                  : juce::Colour(down ? 0xffd8d2c2 : 0xfff2ece0);
      g.setColour(face);
      g.fillRect(k.bounds);
      g.setColour(juce::Colour(0xff2a2a2a));
      g.drawRect(k.bounds, 1);
      ++drawn;
      continue;
    }
    const juce::Image* img = imageFor(k.imageSetId, frame);
    // Fall back to the other frame rather than leaving a hole in the manual:
    // some sets ship only the released artwork.
    if (img == nullptr)
      img = imageFor(k.imageSetId, down ? k.disengagedIndex : k.engagedIndex);
    if (img == nullptr) continue;
    g.setOpacity(1.0f);  // whatever alpha the engraved text left set
    g.drawImageAt(*img, k.bounds.getX(), k.bounds.getY(), false);
    if (down && k.stock) {
      g.setColour(juce::Colour(0x8cc8a97e));
      g.fillRect(k.bounds.reduced(1, 0));
    }
    ++drawn;
  }

  // While learning, say which control is armed: an invisible mode is a trap.
  if (proc_.midiMap().learning()) {
    const bool control =
        proc_.midiMap().learningKind() == MidiTargetKind::ContinuousControl;
    for (const auto& item : items_) {
      if ((control ? item.controlId : item.switchId) != proc_.midiMap().learningTarget())
        continue;
      g.setColour(juce::Colours::orange);
      g.drawRect(item.bounds, 3);
      break;
    }
  }

  // Say so rather than showing a mysteriously empty console: a set whose
  // images did not resolve looks identical to one that has none.
  if (drawn == 0 && missing > 0) {
    // On a band of its own: across the plain buttons it could not be read.
    const auto band = getLocalBounds().reduced(20, 0).withSizeKeepingCentre(getWidth() - 40, 30);
    g.setColour(juce::Colour(0xe6101216));
    g.fillRoundedRectangle(band.toFloat(), 4.0f);
    g.setColour(juce::Colours::orangered);
    g.setFont(juce::FontOptions(14.0f));
    g.drawText(TRANS("Console artwork could not be loaded (%1 images). Check OrganInstallationPackages.")
                   .replace("%1", juce::String(missing)),
               band.reduced(8, 0), juce::Justification::centred);
  }
}

void ConsoleView::mouseDown(const juce::MouseEvent& e) {
  if (frozen_.isValid()) return;
  if (e.mods.isPopupMenu()) {
    longPress_.end();
    tappedStop_ = 0;
    openMenuAt(e.getPosition(), true);
    return;
  }
  pressAt(e.getPosition(), true);
}

void ConsoleView::pressAt(juce::Point<int> where, bool keys) {
  if (frozen_.isValid()) return;
  // A second finger ends the first one's wait: Set held while a piston is
  // pressed is two presses, and neither is a long press.
  longPress_.end();
  tappedStop_ = 0;
  // A drawn manual is playable: clicking a key sounds it. The click goes
  // through MidiKeyboardState, which is the same path a physical console
  // takes, so stops and couplers apply to it identically. A key held is a
  // note held, on a touch screen too.
  int channel = 1;
  const int note = keys ? keyAt(where, &channel) : -1;
  if (note >= 0) {
    heldKey_ = note;
    heldChannel_ = channel;
    sendKey(channel, note, true);
    repaint(keysBounds());
    return;
  }

  // Touch: a finger held still opens the menu.
  if (touch_ && holdMenus_) {
    if (!longPress_.onHeld) longPress_.onHeld = [this] { onLongPress(); };
    longPress_.begin(where, this);
  }

  // Topmost first: the controls are painted last, so they are hit first.
  for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
    if (!it->clickable) continue;
    if (it->switchId == 0 && it->controlId == 0) continue;
    if (!it->hitBounds.contains(where)) continue;

    // A shoe or slider. The press only takes hold of it — the value does not
    // move until the mouse does, which is what "click it, hold, and drag"
    // means and what stops a stray click from throwing a setting across its
    // range.
    if (it->controlId != 0) {
      heldControl_ = it->controlId;
      heldControlBounds_ = it->hitBounds;
      heldControlHigherIsMore_ = it->controlHigherIsMore;
      heldControlStartY_ = where.getY();
      heldControlStartX_ = where.getX();
      heldControlStartValue_ = proc_.continuousControlValue(it->controlId);
      return;
    }

    // A button the organ marks momentary -- Load, Save, Reset, a piston --
    // is pressed while the mouse is down and let go with it (#53). It used to
    // toggle like a drawstop and stay in, looking pressed until clicked again.
    // A piston lets itself out as soon as it has fired, so its release is
    // already done by the time the mouse comes up.
    const auto sw = proc_.organModel().switches.find(it->switchId);
    const bool momentary = sw != proc_.organModel().switches.end() && !sw->second.latching;
    if (momentary) {
      if (const auto* why = proc_.unavailableFor(it->switchId);
          why != nullptr && why->noPipes && !proc_.shownSwitchEngaged(it->switchId))
        return;
      heldButton_ = it->switchId;
      heldButtonBounds_ = it->bounds;
      proc_.setSwitchEngaged(it->switchId, true);
      repaint(it->bounds);
    } else if (touch_) {
      // Drawn as the finger lifts, so a finger held on it opens its menu
      // and leaves it as it was.
      tappedStop_ = it->switchId;
      tappedStopBounds_ = it->bounds.getUnion(it->hitBounds);
    } else {
      dragStops_ = proc_.shownSwitchEngaged(it->switchId) ? 0 : 1;
      dragStop_ = it->switchId;
      toggleStop(it->switchId, it->bounds);
    }
    return;
  }
}

void ConsoleView::toggleStop(Id switchId, juce::Rectangle<int> bounds) {
  // A stop with no pipes in this set is not drawn from the console: the
  // click is refused, and its tooltip says it is not available. Nothing else
  // draws it either (SwitchNetwork::holdOff); one shown drawn can be pushed in.
  if (const auto* why = proc_.unavailableFor(switchId);
      why != nullptr && why->noPipes && !proc_.shownSwitchEngaged(switchId))
    return;
  proc_.setSwitchEngaged(switchId, !proc_.shownSwitchEngaged(switchId));
  repaint(bounds);
}

void ConsoleView::onLongPress() {
  // The finger stays where it pressed: what it holds is let go, a stop is
  // left as it was, and the menu opens.
  tappedStop_ = 0;
  heldControl_ = 0;
  if (heldButton_ != 0) {
    proc_.setSwitchEngaged(heldButton_, false);
    repaint(heldButtonBounds_);
    heldButton_ = 0;
  }
  openMenuAt(longPress_.where(), false);
}

Id ConsoleView::switchAt(juce::Point<int> where) const {
  for (auto it = items_.rbegin(); it != items_.rend(); ++it)
    if (it->clickable && it->switchId != 0 && it->hitBounds.contains(where)) return it->switchId;
  return 0;
}

void ConsoleView::openMenuAt(juce::Point<int> p, bool keys) {
  // Right-click a manual: its MIDI window, the way GrandOrgue opens one --
  // which keyboard plays it, and the pistons that bring it to a keyboard.
  if (keys)
    for (auto it = keys_.rbegin(); it != keys_.rend(); ++it)
      if (it->bounds.contains(p) && it->keyboardId != 0) {
        ManualDialog::show(proc_, it->keyboardId);
        return;
      }
  for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
    if (!it->clickable) continue;
    if (it->switchId == 0 && it->controlId == 0) continue;
    if (!it->hitBounds.contains(p)) continue;
    if (it->switchId != 0) {
      showMidiMenu(it->switchId, it->bounds);
    } else {
      const auto bounds = it->bounds;
      showControlMidiMenu(proc_, it->controlId, localAreaToGlobal(bounds),
                          [this, bounds] { repaint(bounds); });
    }
    return;
  }
  // A right-click on nothing cancels an armed learn, so an accidental arm is
  // easy to back out of.
  if (proc_.midiCapture() == MidiCapture::MapLearn) {
    proc_.cancelLearn();
    repaint();
    return;
  }
  // Otherwise it is the window's own menu, where the window has one: a page
  // window that the page fills has no other place to be right-clicked.
  if (onBackgroundMenu) onBackgroundMenu();
}

// What a stop that makes no sound is, said over its knob: on a demo set the
// locked stops are drawn and dimmed, and nothing else says why.
juce::String ConsoleView::getTooltip() {
  const auto p = getMouseXYRelative();
  // Over a drawn manual: the keyboard, the device and channel that play it
  // (#1285). Back to front, the sharps on top.
  // The tooltip window waits for the pointer to rest (0.7 s), so nothing pops
  // up while the mouse crosses the keys.
  for (auto it = keys_.rbegin(); it != keys_.rend(); ++it)
    if (it->bounds.contains(p)) return it->keyboardId != 0 ? proc_.keyboardSourceText(it->keyboardId) : juce::String();
  for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
    if (it->switchId == 0 || !it->hitBounds.contains(p)) continue;
    const auto* why = proc_.unavailableFor(it->switchId);
    if (why == nullptr) return {};
    juce::String name;
    for (const auto& e : proc_.stopList())
      if (e.stopId == why->stopId) name = juce::String::fromUTF8(e.name.c_str());
    if (name.isEmpty()) return {};
    return why->noPipes ? TRANS("%1 is not available").replace("%1", name)
                        : TRANS("%1 is not loaded: chosen in Organ settings, Stops").replace("%1", name);
  }
  return {};
}

void ConsoleView::showMidiMenu(Id switchId, juce::Rectangle<int> bounds) {
  // Not attached to this view: a popup takes its target component's scale,
  // and the console is drawn scaled down to fit, so the menu came out smaller
  // than every other one (#53).
  showSwitchMidiMenu(proc_, switchId, localAreaToGlobal(bounds),
                     [safe = juce::Component::SafePointer<ConsoleView>(this), bounds] {
                       if (safe != nullptr) safe->repaint(bounds);
                     });
}

namespace {
constexpr int kRenameItem = 11;

// Whether a switch latches, as the organ means it: a stop does, a piston doesn't.
bool latches(const MasterpieceProcessor& proc, Id switchId) {
  const auto sw = proc.organModel().switches.find(switchId);
  return sw == proc.organModel().switches.end() || sw->second.latching;
}
}  // namespace

juce::PopupMenu switchMidiMenu(MasterpieceProcessor& proc, Id switchId, bool renames) {
  // Right-click a drawstop to map it. One message that flips it is what most
  // consoles send, and a piston is held rather than latched, which the organ
  // itself says -- so Learn follows the organ. Plenty of consoles send a
  // separate message to draw and to cancel, so every way stays on offer. The
  // list is GrandOrgue's, which documents these properly.
  //
  // A stop's copy on another page shows and learns the stop's own events:
  // one stop, one set, from either page (#870).
  switchId = proc.midiSwitchFor(switchId);
  auto& map = proc.midiMap();
  juce::PopupMenu menu;
  // What was clicked, so a player can see it is the right one (#346).
  menu.addSectionHeader(MidiEventDialog::targetName(proc, MidiTargetKind::Switch, switchId));
  menu.addSeparator();

  const auto existing = map.bindingsFor(MidiTargetKind::Switch, switchId);
  const auto sendsAndKeys = MidiEventDialog::sendAndKeyLines(map, MidiTargetKind::Switch, switchId);
  const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
  if (!mapped) {
    menu.addSectionHeader(TRANS("Not mapped"));
  } else {
    for (const MidiBinding* b : existing) {
      juce::String what = MidiEventDialog::describeBinding(*b);
      switch (b->trigger) {
        case MidiTrigger::Momentary: what << "  " << TRANS("(while held)"); break;
        case MidiTrigger::EngageOnly: what << "  " << TRANS("(draw only)"); break;
        case MidiTrigger::DisengageOnly: what << "  " << TRANS("(cancel only)"); break;
        case MidiTrigger::Relative: what << "  " << TRANS("(encoder)"); break;
        case MidiTrigger::Toggle:
        case MidiTrigger::ToggleBoth: what << "  " << TRANS("(toggle)"); break;
      }
      menu.addSectionHeader(what);
    }
    for (const auto& line : sendsAndKeys) menu.addSectionHeader(line);
  }
  menu.addSeparator();
  // One Learn, as the organ means the switch: a drawstop or coupler latches,
  // a piston or Set button is held (#53). A tab's two messages and the other
  // behaviours live in the MIDI window's Listen and What it does (#1651).
  menu.addItem(6, latches(proc, switchId) ? TRANS("Learn") : TRANS("Learn (while held)"));
  menu.addSeparator();
  // Everything at once: several messages, what the console is sent, a key.
  menu.addItem(7, TRANS("MIDI window..."));
  // The stop's level, treble and bass, without Organ settings (#1391).
  const bool sounds = !ranksOfSwitch(proc.organModel(), switchId).empty();
  if (sounds) menu.addItem(9, TRANS("Voicing..."));
  // A Barker machine or a ventil no piston and no cancel should move (#1832).
  if (proc.canKeepOn(switchId)) menu.addItem(10, TRANS("Keep on"), true, proc.keptOn(switchId));
  if (renames) menu.addItem(kRenameItem, TRANS("Rename..."));
  menu.addSeparator();
  menu.addItem(5, TRANS("Clear mapping"), mapped);
  return menu;
}

void showSwitchMidiMenu(MasterpieceProcessor& proc, Id switchId,
                        juce::Rectangle<int> area, std::function<void()> after,
                        std::function<void()> rename) {
  if (settingsHeld(proc)) return;
  switchId = proc.midiSwitchFor(switchId);
  auto menu = switchMidiMenu(proc, switchId, rename != nullptr);
  showMenu(menu,
      juce::PopupMenu::Options().withTargetScreenArea(area),
      [&proc, switchId, latching = latches(proc, switchId), area, after = std::move(after),
       rename = std::move(rename)](int choice) {
        if (choice == kRenameItem) {
          if (rename) rename();
          return;
        }
        if (choice == 6) choice = latching ? 1 : 2;
        if (choice == 7) {
          MidiEventDialog::show(proc, MidiTargetKind::Switch, switchId);
          return;
        }
        if (choice == 9) {
          StopVoicing::show(proc, switchId, MidiEventDialog::targetName(proc, MidiTargetKind::Switch, switchId), area);
          return;
        }
        switch (choice) {
          case 1:
            proc.beginLearnAs(MidiTargetKind::Switch, switchId, MidiTrigger::Toggle);
            break;
          case 2:
            proc.beginLearnAs(MidiTargetKind::Switch, switchId,
                              MidiTrigger::Momentary);
            break;
          case 5:
            proc.clearObjectMapping(MidiTargetKind::Switch, switchId);
            break;
          case 10:
            proc.setKeptOn(switchId, !proc.keptOn(switchId));
            break;
          default:
            return;
        }
        if (after) after();
      });
}

double ConsoleView::controlDragSteps(int dx, int dy, int width, int height) {
  const bool sideways = std::abs(dx) > std::abs(dy);
  const int along = sideways ? dx : dy;
  // A control drawn upright, a swell pedal among them, goes through its travel
  // over its drawn height, whichever way the hand moves.
  if (height > width) return along * juce::jlimit(0.3, 1.0, 127.0 / juce::jmax(40, height));
  if (sideways) return dx * juce::jlimit(0.3, 1.0, 127.0 / juce::jmax(40, width));
  return dy * 0.5;
}

void ConsoleView::setControlFromMouse(juce::Point<int> p) {
  if (heldControl_ == 0) return;

  // Vertical, always, and RELATIVE to where the value already was.
  //
  // Nancy prints the rule on its own settings page: "To change numeric value
  // click it with mouse, hold mouse buton and drag up and down." So the axis
  // is up/down even for a control drawn 208 wide and 61 tall — the image's
  // shape says nothing about it, and `ClickingHigherIncreasesValue` was the
  // clue, since "higher" is a vertical word.
  //
  // Relative matters as much as the axis. Mapping the pointer's absolute
  // position onto the image would jump the value the instant it was clicked,
  // and across a 61-pixel image with 101 frames it would move two steps per
  // pixel. Starting from the value in hand is both what the organ describes
  // and what can actually be aimed.
  //
  // Along whichever axis the hand is moving, though. A slider drawn lying
  // down -- Green Positiv's noise levels, "Original" to "Silent" -- is dragged
  // sideways, and reading only the vertical left it all but immovable (#54).
  // Sideways, right is more, scaled to the drawn width so the handle keeps
  // up with the hand across its length. A control drawn upright, a swell
  // pedal among them, goes by its height on both axes, so a drag across it
  // is no faster than a drag down it (#871).
  double delta = controlDragSteps(p.getX() - heldControlStartX_, heldControlStartY_ - p.getY(),
                                  heldControlBounds_.getWidth(), heldControlBounds_.getHeight());
  if (!heldControlHigherIsMore_) delta = -delta;
  const int v = juce::jlimit(0, 127, heldControlStartValue_ + juce::roundToInt(delta));

  if (v == proc_.continuousControlValue(heldControl_)) return;
  proc_.setContinuousControl(heldControl_, v);
  repaint(heldControlBounds_);
}

void ConsoleView::mouseDrag(const juce::MouseEvent& e) { dragTo(e.getPosition()); }

void ConsoleView::dragTo(juce::Point<int> where) {
  if (frozen_.isValid()) return;
  // A finger that moves is sliding or scrolling: no long press, and a stop
  // slid off is left alone.
  if (!longPress_.moved(where) && !tappedStopBounds_.contains(where))
    tappedStop_ = 0;
  if (heldControl_ != 0) {
    // Deliberately not clamped to the image: a hand that slides off the side
    // of a shoe while pushing it is still pushing it, and the position
    // saturates at the end of the travel rather than jumping.
    setControlFromMouse(where);
    return;
  }
  if (dragStops_ >= 0) {
    // One drag across a row of stops draws or retires them all (#637).
    for (auto it = items_.rbegin(); it != items_.rend(); ++it) {
      if (!it->clickable || it->switchId == 0 || it->controlId != 0) continue;
      if (!it->hitBounds.contains(where)) continue;
      const auto sw = proc_.organModel().switches.find(it->switchId);
      if (sw == proc_.organModel().switches.end() || !sw->second.latching) break;
      if (std::exchange(dragStop_, it->switchId) == it->switchId) break;
      if (proc_.shownSwitchEngaged(it->switchId) != (dragStops_ == 1)) toggleStop(it->switchId, it->bounds);
      break;
    }
    return;
  }
  if (heldKey_ < 0) return;
  // Sliding along the manual plays it, the way a hand does. Dragging from one
  // manual onto another switches channel with the key, which is what actually
  // happens when a hand crosses between them.
  int channel = heldChannel_;
  const int note = keyAt(where, &channel);
  if (note == heldKey_ && channel == heldChannel_) return;
  sendKey(heldChannel_, heldKey_, false);
  heldKey_ = note;
  heldChannel_ = channel;
  if (note >= 0) sendKey(channel, note, true);
  repaint(keysBounds());
}

void ConsoleView::mouseUp(const juce::MouseEvent& e) { releaseAt(e.getPosition()); }

// A drawn manual's channel, or minus its keyboard when no channel reaches it
// (a console without a pedal, #1319): its keys still play, directly.
int ConsoleView::clickTarget(Id keyboard) const {
  const int channel = proc_.clickChannelForKeyboard(keyboard);
  return channel > 0 ? channel : -static_cast<int>(keyboard);
}

void ConsoleView::sendKey(int channel, int note, bool on) {
  if (channel > 0) {
    if (on) proc_.keyboardState().noteOn(channel, note, 0.8f);
    else proc_.keyboardState().noteOff(channel, note, 0.0f);
  } else if (channel < 0) {
    proc_.pressKeyDirect(-channel, note, on);
  }
}

void ConsoleView::releaseAt(juce::Point<int> where) {
  if (frozen_.isValid()) return;
  longPress_.end();
  if (tappedStop_ != 0) {
    const Id stop = std::exchange(tappedStop_, 0);
    if (!longPress_.held() && tappedStopBounds_.contains(where))
      toggleStop(stop, tappedStopBounds_);
  }
  heldControl_ = 0;
  dragStops_ = -1;
  dragStop_ = 0;
  if (heldButton_ != 0) {
    proc_.setSwitchEngaged(heldButton_, false);
    repaint(heldButtonBounds_);
    heldButton_ = 0;
  }
  if (heldKey_ < 0) return;
  sendKey(heldChannel_, heldKey_, false);
  heldKey_ = -1;
  repaint(keysBounds());
}

void ConsoleView::cancelPress() {
  tappedStop_ = 0;
  releaseAt({});
}

void ConsoleView::resized() {}

void showControlMidiMenu(MasterpieceProcessor& proc, Id controlId,
                         juce::Rectangle<int> area, std::function<void()> after,
                         std::function<void()> rename) {
  if (settingsHeld(proc)) return;
  auto& map = proc.midiMap();
  juce::PopupMenu menu;
  menu.addSectionHeader(MidiEventDialog::targetName(proc, MidiTargetKind::ContinuousControl, controlId));
  menu.addSeparator();
  const auto existing = map.bindingsFor(MidiTargetKind::ContinuousControl, controlId);
  const auto sendsAndKeys =
      MidiEventDialog::sendAndKeyLines(map, MidiTargetKind::ContinuousControl, controlId);
  const bool mapped = !existing.empty() || !sendsAndKeys.isEmpty();
  if (!mapped) {
    menu.addSectionHeader(TRANS("Not mapped"));
  } else {
    for (const MidiBinding* b : existing) {
      const int lo = std::min(b->lowValue, b->highValue), hi = std::max(b->lowValue, b->highValue);
      const bool programs = b->source.kind == MidiSourceKind::ProgramChange;
      juce::String what =
          programs && b->source.number == kProgramRange
              ? TRANS("Programs %1 to %2").replace("%1", juce::String(lo + 1)).replace("%2", juce::String(hi + 1))
          : programs                             ? TRANS("Program %1").replace("%1", juce::String(programText(b->source.number)))
          : b->source.kind != MidiSourceKind::Note ? TRANS("CC %1").replace("%1", juce::String(b->source.number))
          : b->source.number == kAnyNote           ? juce::String(TRANS("Velocity of any note"))
                                                   : TRANS("Velocity of note %1").replace("%1", juce::String(b->source.number));
      if (b->source.channel > 0) what << " " << TRANS("ch %1").replace("%1", juce::String(b->source.channel));
      // The pedal's travel, when it is not the whole 0..127, closed to open.
      if (!programs && (lo != 0 || hi != 127 || b->invert))
        what << "  " << TRANS("(closed at %1, open at %2)")
                                .replace("%1", juce::String(b->invert ? hi : lo))
                                .replace("%2", juce::String(b->invert ? lo : hi));
      menu.addSectionHeader(what);
    }
    for (const auto& line : sendsAndKeys) menu.addSectionHeader(line);
  }
  menu.addSeparator();
  menu.addItem(6, TRANS("MIDI window..."));
  if (rename) menu.addItem(kRenameItem, TRANS("Rename..."));
  menu.addSeparator();
  // One way to teach it: move the pedal, knob or fader. A controller carries
  // its position in every message, so there is no behaviour to choose. A pedal
  // already mapped to another control drives both.
  menu.addItem(1, TRANS("Learn: move a pedal, knob or fader"));
  // A console's shoe rarely sends the whole 0..127 (#90: 55..127, so the box
  // only half closed). Put the pedal where it should be, then choose.
  menu.addItem(3, TRANS("Closed position: where the pedal is now"), !existing.empty());
  menu.addItem(4, TRANS("Open position: where the pedal is now"), !existing.empty());
  menu.addItem(5, TRANS("Use the pedal's whole travel"), !existing.empty());
  menu.addItem(2, TRANS("Clear mapping"), mapped);
  showMenu(menu, juce::PopupMenu::Options().withTargetScreenArea(area),
                     [&proc, controlId, after = std::move(after), rename = std::move(rename)](int choice) {
                       if (choice == kRenameItem) {
                         if (rename) rename();
                         return;
                       }
                       if (choice == 6) {
                         MidiEventDialog::show(proc, MidiTargetKind::ContinuousControl,
                                               controlId);
                         return;
                       }
                       if (choice == 1) {
                         proc.beginLearn(MidiTargetKind::ContinuousControl, controlId, false);
                       } else if (choice == 2) {
                         proc.clearObjectMapping(MidiTargetKind::ContinuousControl, controlId);
                       } else if (choice == 3 || choice == 4) {
                         if (proc.setControlPedalEnd(controlId, choice == 4) < 0)
                           juce::AlertWindow::showMessageBoxAsync(
                               juce::MessageBoxIconType::InfoIcon, TRANS("Move the pedal first"),
                               TRANS("Masterpiece has not heard from this pedal yet, or both ends would be "
                                     "the same. Move it to the position you want, then choose this again."));
                       } else if (choice == 5) {
                         proc.resetControlPedalRange(controlId);
                       } else {
                         return;
                       }
                       if (after) after();
                     });
}

} // namespace mp::ui
