// The authentic console: the organ's own artwork, drawn and clickable.
//
// A Hauptwerk set ships its console as bitmaps. A DisplayPage places
// ImageSetInstances at pixel positions in ScreenLayerNumber order; each
// instance shows one frame of an ImageSet; and a Switch binds to an instance,
// naming which frame means engaged and which means disengaged. Clicking a
// drawstop therefore does two things at once — it flips the switch and it
// changes the picture — and that is the whole mechanism.
//
// Images are loaded lazily and cached: Nancy declares 622 image sets, and
// decoding all of them up front would cost seconds for artwork that is mostly
// off-screen or never used.
#pragma once
#include <juce_audio_basics/juce_audio_basics.h>
#include <juce_gui_basics/juce_gui_basics.h>

#include "../mp_audio/MasterpieceProcessor.h"
#include "AccessibleToggle.h"
#include "Mobile.h"

#include <array>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <unordered_map>
#include <utility>
#include <vector>

namespace mp::ui {

// The right-click menu on a continuous control -- a drawn shoe, slider or
// knob, or a slider in the swell strip: what drives it now, and learning a
// pedal or knob for it. `area` is in screen coordinates. `after` runs once a
// choice is made, for the caller to repaint. `rename`, when given, puts
// Rename... on the menu.
void showControlMidiMenu(MasterpieceProcessor& proc, Id controlId,
                         juce::Rectangle<int> area, std::function<void()> after,
                         std::function<void()> rename = {});

// The right-click menu on a stop, a coupler or a piston, wherever it is shown:
// the console, a panel page, the stop list. What drives it now, the ways to
// learn it, the MIDI window, and clearing the mapping. `area` is in screen
// coordinates; `after` runs once a choice is made, for the caller to repaint.
// `rename`, when given, puts Rename... on the menu: a panel names its stops.
void showSwitchMidiMenu(MasterpieceProcessor& proc, Id switchId,
                        juce::Rectangle<int> area, std::function<void()> after,
                        std::function<void()> rename = {});
// What that menu holds now, on its own.
juce::PopupMenu switchMidiMenu(MasterpieceProcessor& proc, Id switchId, bool renames = false);

// One drawn control, with an invisible component over it. The console paints
// its controls and takes their clicks as it always did; this is there for the
// screen reader, which finds the stop, the coupler or the piston there and
// reads whether it is drawn.
class ConsoleControl : public juce::Component, public AccessibleToggle {
public:
  ConsoleControl(juce::String name, Id switchId)
      : name_(std::move(name)), switchId_(switchId) {}

  // What the screen reader reads, and whether the control is drawn.
  juce::String accessibleName() const override { return name_; }
  bool accessibleDrawn() const override { return drawn_; }
  void accessibleToggle() override;

  // The switch the control draws.
  Id switchId() const { return switchId_; }
  // The state as it is now. `tell` is false when the control is made: the
  // screen reader is told of a change, not of the state a control starts in.
  void setDrawn(bool drawn, bool tell = true) {
    if (drawn == drawn_) return;
    drawn_ = drawn;
    if (!tell) return;
    // The screen reader is told that the control moved.
    if (auto* handler = getAccessibilityHandler())
      handler->notifyAccessibilityEvent(juce::AccessibilityEvent::valueChanged);
  }
  // A piston is pressed and let go, not drawn and retired: the screen reader
  // is told of a button, not of a toggle.
  void setMomentary(bool momentary) { momentary_ = momentary; }
  // What happens when the control is drawn, retired or pressed.
  std::function<void()> onToggle;

  // The handler the accessibility layer talks to. The component hands this
  // out when the console is on screen, which needs a window; this asks for
  // it without one.
  std::unique_ptr<juce::AccessibilityHandler> makeAccessibilityHandler() {
    return createAccessibilityHandler();
  }

protected:
  std::unique_ptr<juce::AccessibilityHandler> createAccessibilityHandler() override {
    return std::make_unique<ToggleAccessibilityHandler>(*this, *this,
                                                         momentary_ ? juce::AccessibilityRole::button
                                                                    : juce::AccessibilityRole::toggleButton);
  }

private:
  juce::String name_;
  Id switchId_ = 0;
  bool drawn_ = false;
  bool momentary_ = false;
};

class ConsoleView : public juce::Component, public juce::TooltipClient, private juce::Timer {
public:
  explicit ConsoleView(MasterpieceProcessor& p);
  // How far a drag moves a control of that drawn size, in steps of 0..127.
  // dx is right of the press, dy above it.
  static double controlDragSteps(int dx, int dy, int width, int height);
  // Over a stop that makes no sound: its name, and why.
  juce::String getTooltip() override;

  // Rebuild from the current model. Safe to call on every organ load.
  void rebuild();
  // Held as a picture of itself until the next rebuild: an organ being loaded
  // replaces the model on the loader's thread, and a console still reading it
  // drew the organ being left with the new one's artwork and switches, a
  // general turned square, its neighbours gone (#228).
  void freeze();
  void paint(juce::Graphics& g) override;
  void mouseDown(const juce::MouseEvent& e) override;
  void mouseDrag(const juce::MouseEvent& e) override;
  void mouseUp(const juce::MouseEvent& e) override;
  // Touch: a finger held still opens what a right-click opens (LongPress),
  // and a stop is drawn as the finger lifts, so a held one opens its menu
  // and stays as it was. On where touchInput() says.
  // `menus` off: the hold opens no menu here, for a console drawn for a
  // browser that times the hold itself.
  void setTouchInput(bool on, bool menus = true) { touch_ = on; holdMenus_ = menus; }
  // Lets go of a press and changes nothing: a stop under a finger stays.
  void cancelPress();
  bool touchInputOn() const { return touch_; }
  // The long press under way, for a test to fire.
  LongPress& longPress() { return longPress_; }
  // Position a dragged control from a mouse point inside its image.
  void setControlFromMouse(juce::Point<int> p);
  // A press, a drag and a release at a point in the console's coordinates,
  // as the mouse makes them; the web console sends its taps here. `keys`: a
  // press on a drawn manual plays the key.
  void pressAt(juce::Point<int> where, bool keys);
  void dragTo(juce::Point<int> where);
  void releaseAt(juce::Point<int> where);
  // The switch drawn at a point, topmost first; 0 where there is none.
  Id switchAt(juce::Point<int> where) const;
  // Repaints what changed in the engine since the last look, each thing in
  // its own rectangle; true when anything did. The timer looks while the
  // console is on the screen; a console drawn for a browser looks when asked.
  // The glow over each stop whose pipes are in, while the others load: its
  // share by switch, and how strong it is, which fades once all are in.
  void lookAtLoading();
  std::unordered_map<Id, float> loadedShare_;
  float loadedGlow_ = 0.0f;
  int loadedTick_ = 0;
  bool lookForChanges();
  // Keeps the drawn controls in step with the engine: a piston, a
  // combination or MIDI moves a switch, and the screen reader is told.
  void refreshControlStates();
  void resized() override;

  // Which console layout to draw. A set that ships for more than one console
  // size gives every drawn thing up to three alternate positions, and often
  // different artwork with them: a stop knob drawn for a 1920-wide console is
  // not the one drawn for a 1024-wide one. 0 is the primary layout, which
  // every set has.
  void setLayout(int layout);
  int layout() const { return layout_; }
  // How many layouts this organ actually offers, counting the primary one.
  int layoutCount() const { return layoutCount_; }
  // A layout drawn for a screen taller than it is wide: a set's portrait
  // jambs. The definition names no layout; its size is all it says.
  bool isPortrait(int layout) const;
  // The layout for a view of this shape: the one shown when it suits,
  // else the first that does, else the one shown.
  int layoutForShape(bool tall) const;

  // Which display page to show, and how many there are.
  void setPage(int index);
  // The next rebuild draws the first page: a newly opened organ starts on it.
  void startOnFirstPage() { pageIndex_ = 0; }
  int pageCount() const { return static_cast<int>(pageIds_.size()); }
  Id pageId(int index) const { return index >= 0 && index < pageCount() ? pageIds_[static_cast<size_t>(index)] : 0; }
  juce::String pageName(int index) const;
  int currentPage() const { return pageIndex_; }

  // The console draws at the artwork's own pixel size; the viewport scrolls it.
  // Returns false when the organ ships no usable console artwork, which is
  // when the caller should fall back to the plain jamb.
  bool hasArtwork() const { return hasArtwork_; }
  // The artwork's own pixel size, which is what the editor scales to fit.
  juce::Rectangle<int> artworkBounds() const { return extent_; }
  // The scale at which this page fits an area. A page far smaller than the
  // organ's first page (the GrandOrgue demo's Noises panel is 300 by 160) is
  // magnified as the first page is, and no further (#299).
  // The scale that fits the artwork in the area. `fillSmall` lets a page
  // smaller than half the first one fill the window, as it does in a
  // window of its own.
  float fitScale(juce::Rectangle<int> area, bool fillSmall = false) const {
    return fitScale(extent_, firstExtent_, area, fillSmall);
  }
  static float fitScale(juce::Rectangle<int> art, juce::Rectangle<int> first,
                       juce::Rectangle<int> area, bool fillSmall = false);
  // Whether a vertical alignment code puts text in the middle. 1 is the top,
  // 2 the bottom, 3 the middle, and 0 is what a style that writes none reads.
  static bool textInMiddle(int vAlignCode) { return vAlignCode == 0 || vAlignCode == 3; }
  // Where the console is drawn in its holder: moved so the artwork's top-left
  // is the holder's, then scaled. The console itself keeps the coordinates
  // the organ gives, so it reaches out to the artwork's far edge.
  // A right-click on nothing on the page: the window's own menu, when the
  // window that shows the page has one.
  std::function<void()> onBackgroundMenu;
  static juce::AffineTransform artworkTransform(juce::Rectangle<int> art, float scale) {
    return juce::AffineTransform::translation(static_cast<float>(-art.getX()), static_cast<float>(-art.getY()))
        .scaled(scale);
  }

  // ---- the organ editor ----

  // Draws `look` in place of the loaded organ: the organ as the editor's
  // changes make it, while the engine goes on reading the one it has. Null
  // goes back to that one. The pictures read are kept from one look to the
  // next.
  void showLook(std::shared_ptr<const OrganModel> look);
  // The picture is read again: its file is another one now.
  void forgetPicture(Id imageSet);
  // One frame of a picture of the organ, not valid when it cannot be read.
  juce::Image picture(Id imageSet, int frame) {
    const auto* img = imageFor(imageSet, frame);
    return img != nullptr ? *img : juce::Image();
  }
  // A thing drawn on the page on show, for the editor to take hold of.
  struct Drawn {
    enum class Kind { Picture, Text, Keyboard };
    Kind kind = Kind::Picture;
    Id id = 0;  // the instance, the text or the keyboard
    Id switchId = 0, controlId = 0;
    int layer = 0;
    juce::Rectangle<int> bounds;
    juce::Rectangle<int> touch;  // the part of it a click counts on
    // A picture that fills the page or a good part of it: wood, a case.
    bool background = false;
  };
  // In painter's order.
  std::vector<Drawn> drawn() const;
  // Shows these things so far from their places, while a drag lasts; the next
  // look takes them back.
  void shift(const std::vector<Drawn>& things, juce::Point<int> by);
  // The page is drawn anew: another one, another layout, another look.
  std::function<void()> onRebuilt;
  // The page on show, and the console layout it is drawn in.
  Id currentPageId() const;
  int drawnLayout() const { return drawLayout_; }

  // An outline `reach` wide round a shape, bright beside it and dark at its
  // edge so that it shows on any wood, with a light wash over the shape. The
  // shape is the picture's own; a picture with no transparent part, or none,
  // glows round `area`.
  static juce::Image glowFor(const juce::Image& picture, juce::Rectangle<int> size, juce::Rectangle<int> area, int reach);

private:
  // One drawn thing: an instance, the switch that owns it (if any), and where.
  struct Item {
    Id instanceId = 0;
    Id imageSetId = 0;
    Id switchId = 0;          // 0 = decoration, not a control
    // Whose state picks the frame: the switch itself, or the drawstop of a
    // GrandOrgue reversible piston (#587).
    Id shownSwitchId = 0;
    // A shoe, wheel or slider: dragged rather than toggled, and its frame is
    // chosen from its value instead of from an on/off pair. Mutually
    // exclusive with switchId in every set seen so far, but not assumed to be.
    Id controlId = 0;
    bool controlHigherIsMore = true;
    int defaultIndex = 1;
    int engagedIndex = 0;
    int disengagedIndex = 0;
    int layer = 0;
    juce::Rectangle<int> bounds;
    // Where a click counts. A drawstop's knob is not its whole rectangle, and
    // the organ says so; when it does not, the whole image is live.
    juce::Rectangle<int> hitBounds;
    bool clickable = false;
    // When set, the image repeats to fill `bounds` rather than being drawn
    // once at its own size. Backdrops are authored this way.
    bool tiled = false;
    // The frame shown when the organ came up. A control showing another one
    // is painted over everything else (see paint()); -1 before it is known.
    int loadedIndex = -1;
    // Drawn where the layout shown puts it. An instance a set gives no place
    // in an alternate layout is drawn at its primary place, under that
    // layout's own artwork, and must stay there when its stop moves (#308).
    bool ownPlace = true;
    // The frame last seen by the timer, which repaints this item alone when
    // it differs; -1 before the first look.
    int shownIndex = -1;
    // Whether it can glow while on: a stop, coupler or tremulant, not a
    // button that springs back nor a picture of half the page.
    bool glows = false;
    bool shownOn = false;
    // The organ file gives it a size of its own.
    bool scaled = false;
    // Written on the plain button drawn when the control's picture is not
    // here: its stop's name, or its own. Empty when the set writes a text of
    // its own over the control.
    juce::String fallbackLabel;
  };

  // One drawn key of a drawn manual. Assembled from the KeyImageSet's
  // per-shape artwork, because Hauptwerk ships no picture of a whole manual.
  struct KeyItem {
    int midiNote = 0;
    // Which MIDI channel this key speaks on, so a click on a drawn manual
    // arrives exactly as it would from the console wired to that manual —
    // couplers and all. Refreshed from the keyboard's current assignment on
    // every tick, so a change in Settings shows at once.
    int channel = 1;
    // Which channel's notes light it: 0 when no channel reaches its keyboard,
    // so a pedal whose default channel went to a manual stays still while
    // that manual is played.
    int litChannel = 1;
    Id keyboardId = 0;
    Id imageSetId = 0;
    int engagedIndex = 1;
    int disengagedIndex = 2;
    juce::Rectangle<int> bounds;
    bool sharp = false;
    // True when the key's artwork is one of Hauptwerk's own standard images,
    // which ship with that application rather than with the sample set. The
    // key is then drawn from its measurements instead of from a bitmap: a
    // theatre console whose manuals are standard keys is otherwise invisible
    // and unplayable.
    bool synthetic = false;
    // True when the key is one of the stock GrandOrgue key pictures. Their
    // pressed frame differs from the released one by a few shades, which no
    // one sees from a chair or on a film, so a pressed stock key is tinted.
    bool stock = false;
    // Whether the timer last saw it down, to repaint this key alone when
    // that changes.
    bool shownDown = false;
    double litUntilMs = 0;  // a short note's key stays lit this long
  };

  // A piece of engraved console text. Many sets paint the stop names into
  // the artwork; the rest write them as text over it, and a console that
  // ignores that draws blank knobs.
  struct TextItem {
    Id textId = 0;
    juce::String text;
    juce::Rectangle<int> bounds;
    juce::Font font{juce::FontOptions{}};
    juce::Colour colour;
    juce::Justification justification{juce::Justification::centred};
    bool wrap = false;
  };

  // Lay out the text written over the current page.
  void buildTexts(const OrganModel& model, Id pageId);
  // Name each control for the plain button drawn when its picture is missing.
  void labelControls(const OrganModel& model);
  // The invisible components over the drawn controls, so a screen reader
  // finds them.
  void buildControls(const OrganModel& model);
  // The screen reader is offered the console's controls only while the
  // console is on the screen.
  void setControlsAccessible(bool accessible);
  // Draw the control or retire it, as a click on it does.
  void toggleDrawnSwitch(Id switchId);

  // The right-click menu on a drawstop: what it is mapped to now, and the
  // behaviours it can be taught.
  void showMidiMenu(Id switchId, juce::Rectangle<int> bounds);
  void build();
  const juce::Image* imageFor(Id imageSetId, int index);
  // Lays out the page on show, as rebuild() does, with the pictures kept.
  void layOutPage();
  // Before another page of the same organ: the pictures stay, so that a page
  // seen before comes back at once, unless they fill too much memory.
  void keepPictures();
  void forgetPictures();
  // The pictures of these frames, by image set and index, read together on
  // several threads.
  void readPictures(const std::vector<std::pair<Id, int>>& frames);
  // A picture as it is drawn, with its mask; draws nothing, for any thread.
  juce::Image readPicture(const ImageSet& set, const std::string& bitmapFile) const;
  // Where the organ's packages have this file.
  std::filesystem::path locate(const std::string& fileName, Id packageId) const;
  // The picture of an item, at the size the item has.
  const juce::Image* pictureFor(const Item& item, int index);
  // What is drawn: the loaded organ, or the editor's look at it.
  const OrganModel& model() const { return look_ != nullptr ? *look_ : proc_.organModel(); }
  std::shared_ptr<const OrganModel> look_;
  juce::Point<int> shifted_;
  // A bitmap from "Hauptwerk Standard Components" (package ids 1 to 10),
  // which ships with Hauptwerk rather than with the set. When the set's own
  // root does not have it, a Hauptwerk installation among the known sample
  // libraries may; the path there, or `found` unchanged.
  std::filesystem::path standardComponent(const std::filesystem::path& found,
                                          const std::string& fileName, Id packageId) const;
  // Image sets drawn with generated wood because their pictures are missing.
  std::set<Id> generatedWood_;
  int frameIndexFor(const Item& item) const;
  // The glow round a control that is on (General > Glow on drawn stops): how
  // far it reaches, and its picture, which starts that far up and left of the
  // control's.
  static int glowReach(const Item& item) {
    return juce::jlimit(4, 12, juce::jmin(item.bounds.getWidth(), item.bounds.getHeight()) / 8);
  }
  bool switchedOn(const Item& item) const;
  void paintGlows(juce::Graphics& g);
  // By picture, frame, size and click area: the same knob is drawn at many
  // places, and one without a picture of its own has only its area.
  std::map<std::array<int64_t, 7>, juce::Image> glows_;
  bool shownGlow_ = false;
  // Lay out every drawn manual on the current page.
  void buildKeyboards(const OrganModel& model, Id pageId);
  // Which key is under this point, or -1. Sharps win, being on top.
  int keyAt(juce::Point<int> p, int* outChannel = nullptr) const;
  void timerCallback() override;
  // Repaint bounds covering every drawn key, so a note on or off does not
  // repaint the whole console picture.
  juce::Rectangle<int> keysBounds() const;

  MasterpieceProcessor& proc_;
  std::vector<Item> items_;      // sorted by layer: painter's order
  std::vector<TextItem> texts_;  // drawn over the artwork, under the keys
  // The invisible components over the drawn controls, for the screen reader.
  std::vector<std::unique_ptr<ConsoleControl>> controls_;
  // Whether the screen reader is offered the controls: only while the console
  // is on the screen.
  bool controlsAccessible_ = true;
  std::vector<Id> pageIds_;
  int pageIndex_ = 0;
  int layout_ = 0;
  // The layout the page on show is drawn in: layout_, or the primary one
  // for a page that declares nothing for it.
  int drawLayout_ = 0;
  int layoutCount_ = 1;
  // Naturals first, then sharps: painter's order, since a sharp overlaps the
  // naturals on either side of it.
  std::vector<KeyItem> keys_;
  // Keys found while walking the page's instances, held until the assembled
  // manuals have been built so the paint order can be sorted out once.
  std::vector<KeyItem> drawnKeys_;
  // The key the mouse is currently holding down, so it can be released on
  // mouse-up even if the pointer has wandered off it.
  int clickTarget(Id keyboard) const;
  void sendKey(int channel, int note, bool on);
  int heldKey_ = -1;
  int heldChannel_ = 1;
  // The control under the mouse for the duration of a drag. Its geometry is
  // kept here so a drag that wanders outside the image still moves the right
  // thing along the right axis.
  Id heldControl_ = 0;
  // A momentary button held down with the mouse: released with it.
  Id heldButton_ = 0;
  // A drag that began on a stop: every stop it passes over is set the way
  // the first one went (1 drawn, 0 retired, -1 no drag).
  int dragStops_ = -1;
  // The stop the drag is on: set once as the pointer enters it, since the
  // state shown lags a moment behind a change.
  Id dragStop_ = 0;
  // Touch: the stop under the finger, drawn or retired as it lifts unless it
  // was held or slid off.
  bool touch_ = touchInput();
  bool holdMenus_ = true;
  Id tappedStop_ = 0;
  juce::Rectangle<int> tappedStopBounds_;
  LongPress longPress_;
  void onLongPress();
  // A stop clicked or tapped: drawn or retired, unless it has no pipes.
  void toggleStop(Id switchId, juce::Rectangle<int> bounds);
  // What a right-click opens at `p`: a manual's MIDI window when `keys`, a
  // control's MIDI menu, or the background's.
  void openMenuAt(juce::Point<int> p, bool keys);
  juce::Rectangle<int> heldButtonBounds_;
  juce::Rectangle<int> heldControlBounds_;
  bool heldControlHigherIsMore_ = true;
  // Where the drag began, and the value it began from: the gesture is
  // relative, so both are needed for its whole duration.
  int heldControlStartY_ = 0;
  int heldControlStartX_ = 0;
  int heldControlStartValue_ = 0;
  // The timer looks 30 times a second and asks where each manual's keys are
  // routed on every eighth look.
  static constexpr int kRoutingEvery = 8;
  int routingTick_ = kRoutingEvery;
  // How often the timer looks, in milliseconds: while the organ is played,
  // once nothing has moved for kQuietTicks looks, and while the console is
  // not on screen.
  static constexpr int kPlayingMs = 33;
  static constexpr int kRestingMs = 100;
  static constexpr int kHiddenMs = 250;
  static constexpr int kQuietTicks = 60;
  int quietTicks_ = 0;
  // Counts the timer's looks, for the keys' every other one.
  unsigned keyTick_ = 0;
  static constexpr double kMinLitMs = 120.0;
  // This many changes in one look are repainted as the whole console.
  static constexpr int kRepaintWhole = 24;
  // The control being learned when the timer last looked, -1 for none.
  int64_t shownLearning_ = -1;
  bool hasArtwork_ = false;
  // The picture shown while frozen; invalid otherwise.
  juce::Image frozen_;
  juce::Rectangle<int> extent_;
  // The first page's extent, and the organ and layout it was measured for.
  juce::Rectangle<int> firstExtent_;
  std::string firstOf_;
  std::string organRoot_;

  // Cache key is (imageSetId, frame index). A miss is remembered too, as a
  // null image, so a missing bitmap is not re-resolved on every repaint.
  std::unordered_map<int64_t, juce::Image> cache_;
  juce::File picturesOf_;      // the organ they are of
  bool picturesRead_ = false;  // those of the page on show, by its first paint
  // The same at another size: set, frame, width, height.
  std::map<std::array<int, 4>, juce::Image> scaled_;
};

} // namespace mp::ui
