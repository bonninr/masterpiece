// The console's pictures come from their files on several threads and stay
// while the player turns pages. Each has to be in its place, in its size and
// its colours, whatever its format and its mask; and another organ, or the
// same one loaded again, reads its own.
#include "MpTest.h"

#ifdef MP_TEST_HAS_AUDIO

#include "../src/mp_audio/DataFolder.h"
#include "../src/mp_audio/MasterpieceProcessor.h"
#include "../src/mp_ui/BmpImage.h"
#include "../src/mp_ui/Console.h"

#include <algorithm>
#include <cstdint>
#include <random>
#include <string>
#include <vector>

namespace {

using mp::test::Category;
using Data = juce::Image::BitmapData;

struct Folder {
  explicit Folder(const juce::String& name)
      : dir(juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile(name)), before(mp::dataFolder()) {
    dir.deleteRecursively();
    dir.getChildFile("data").createDirectory();
    mp::setDataFolder(dir.getChildFile("data"));
  }
  ~Folder() {
    mp::setDataFolder(before);
    dir.deleteRecursively();
  }
  juce::File dir, before;
};

// A BMP of `height` rows from the bottom up, or from the top down when it is
// negative; `index` gives a pixel's place in the palette, or its colour.
template <class At>
juce::MemoryBlock bmp(int width, int height, int bpp, const std::vector<juce::Colour>& palette, int rowsKept, const At& at) {
  const int rows = std::abs(height), rowBytes = (width * bpp + 31) / 32 * 4, head = 54 + 4 * static_cast<int>(palette.size());
  juce::MemoryOutputStream out;
  out.writeShort(0x4d42);
  for (const int v : {head + rowBytes * rows, 0, head, 40, width, height}) out.writeInt(v);
  out.writeShort(1);
  out.writeShort(static_cast<short>(bpp));
  for (const int v : {0, rowBytes * rows, 2835, 2835, static_cast<int>(palette.size()), 0}) out.writeInt(v);
  for (const auto& c : palette)
    for (const int v : {static_cast<int>(c.getBlue()), static_cast<int>(c.getGreen()), static_cast<int>(c.getRed()), 0})
      out.writeByte(static_cast<char>(v));
  for (int r = 0; r < std::min(rows, rowsKept); ++r) {
    std::vector<uint8_t> row(static_cast<size_t>(rowBytes), 0);
    for (int x = 0; x < width; ++x) {
      const uint32_t v = at(x, height < 0 ? r : rows - 1 - r);
      if (bpp == 24)
        for (int k = 0; k < 3; ++k) row[static_cast<size_t>(3 * x + k)] = static_cast<uint8_t>(v >> (8 * k));
      else
        row[static_cast<size_t>(x * bpp / 8)] |= static_cast<uint8_t>(v << (8 - bpp - x * bpp % 8));
    }
    out.write(row.data(), row.size());
  }
  return out.getMemoryBlock();
}

juce::MemoryBlock png(const juce::Image& image) {
  juce::MemoryOutputStream out;
  juce::PNGImageFormat().writeImageToStream(image, out);
  return out.getMemoryBlock();
}

juce::Image filled(juce::Image::PixelFormat format, int width, int height, juce::Colour colour) {
  juce::Image image(format, width, height, true);
  const Data to(image, Data::writeOnly);
  for (int y = 0; y < height; ++y)
    for (int x = 0; x < width; ++x) to.setPixelColour(x, y, colour);
  return image;
}

juce::Image picture(const mp::ui::ConsoleView& console) {
  return const_cast<mp::ui::ConsoleView&>(console).createComponentSnapshot(console.getLocalBounds(), true, 1.0f);
}

std::string of(juce::Colour c) { return c.toString().toStdString(); }

// ---------------------------------------------------------------------------
class BmpKindsTest final : public mp::test::Test {
public:
  BmpKindsTest() : Test("functional.artwork.bmp-kinds", Category::Functional) {}
  void run() override {
    Folder box("mp-bmp-kinds");
    std::mt19937 dice(5);
    const juce::File file = box.dir.getChildFile("a.bmp");
    for (const int bpp : {1, 4, 8, 24})
      for (const int width : {1, 7, 8, 33})
        for (const int height : {1, 5, -5}) {
          // Every colour of the palette but the last one or two: those give black.
          std::vector<juce::Colour> palette;
          if (bpp < 24)
            for (int i = 0; i < std::max(1, (1 << bpp) - (width > 7 ? 2 : 0)); ++i) palette.push_back(juce::Colour(0xff000000u | dice()));
          const int rows = std::abs(height), kept = width == 33 ? std::max(1, rows - 2) : rows;
          std::vector<uint32_t> pixels(static_cast<size_t>(width * rows));
          for (auto& p : pixels) p = dice() & (bpp == 24 ? 0xffffffu : (1u << bpp) - 1);
          const auto at = [&](int x, int y) { return pixels[static_cast<size_t>(y * width + x)]; };
          const auto data = bmp(width, height, bpp, palette, kept, at);
          file.replaceWithData(data.getData(), data.getSize());
          const std::string what = std::to_string(bpp) + " bits, " + std::to_string(width) + " x " + std::to_string(height);
          const juce::Image got = mp::loadConsoleImage(file);
          MP_CHECK(got.isValid() && got.getWidth() == width && got.getHeight() == rows, what + ": it has its size");
          MP_CHECK(got.getFormat() == juce::Image::ARGB, what + ": and can take a mask");
          const Data from(got, Data::readOnly);
          for (int y = 0; y < rows; ++y)
            for (int x = 0; x < width; ++x) {
              const uint32_t v = at(x, y);
              const bool lost = height < 0 ? y >= kept : rows - 1 - y >= kept;
              const juce::Colour want = lost         ? juce::Colours::black
                                        : bpp == 24  ? juce::Colour(0xff000000u | v)
                                        : v < palette.size() ? palette[v]
                                                             : juce::Colours::black;
              MP_CHECK(from.getPixelColour(x, y) == want, what + ": pixel " + std::to_string(x) + ", " + std::to_string(y) + " is " +
                                                              of(from.getPixelColour(x, y)) + " in place of " + of(want));
            }
        }
  }
};
BmpKindsTest g_bmpKinds;

// ---------------------------------------------------------------------------
class MaskTest final : public mp::test::Test {
public:
  MaskTest() : Test("functional.artwork.mask", Category::Functional) {}
  void run() override {
    std::mt19937 dice(7);
    const auto noise = [&dice](juce::Image::PixelFormat format, int width, int height, bool clear) {
      juce::Image image(format, width, height, true);
      const Data to(image, Data::writeOnly);
      for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x) to.setPixelColour(x, y, juce::Colour((clear ? 0u : 0xff000000u) | dice()));
      return image;
    };
    for (const auto kind : {juce::Image::RGB, juce::Image::ARGB})
      for (const bool clear : {false, true})
        for (const auto maskKind : {juce::Image::RGB, juce::Image::ARGB})
          for (const int wider : {-9, 0, 9}) {
            const juce::Image plain = noise(kind, 61, 40, clear);
            const juce::Image mask = noise(maskKind, 61 + wider, 40 - wider, clear);
            const juce::Image got = mp::maskedImage(plain.createCopy(), mask);
            const std::string what = std::string(kind == juce::Image::RGB ? "RGB" : "ARGB") + (clear ? ", see-through" : "") +
                                     ", mask " + (maskKind == juce::Image::RGB ? "RGB " : "ARGB ") + std::to_string(wider) + ": ";
            MP_CHECK(got.getFormat() == juce::Image::ARGB && got.getBounds() == plain.getBounds(), "the picture keeps its size");
            for (int y = 0; y < 40; ++y)
              for (int x = 0; x < 61; ++x) {
                juce::Colour want = plain.getPixelAt(x, y);
                // Beyond the mask's edge the picture is as it was.
                if (x < mask.getWidth() && y < mask.getHeight()) {
                  juce::Image one(juce::Image::ARGB, 1, 1, true);
                  one.setPixelAt(0, 0, want.withMultipliedAlpha(1.0f - mask.getPixelAt(x, y).getBrightness()));
                  want = one.getPixelAt(0, 0);
                }
                MP_CHECK(got.getPixelAt(x, y) == want, what + "pixel " + std::to_string(x) + ", " + std::to_string(y) + " of " +
                                                           of(plain.getPixelAt(x, y)) + " is " + of(got.getPixelAt(x, y)) + " in place of " +
                                                           of(want));
              }
          }
    MP_CHECK(!mp::maskedImage({}, noise(juce::Image::RGB, 4, 4, false)).isValid(), "no picture stays none");
    const juce::Image alone = noise(juce::Image::RGB, 4, 4, false);
    MP_CHECK(mp::maskedImage(alone, {}).getPixelAt(1, 1) == alone.getPixelAt(1, 1), "a picture without its mask stays whole");
  }
};
MaskTest g_mask;

// ---------------------------------------------------------------------------
// A GrandOrgue organ of 90 pictures on two panels, each of a size and a
// colour of its own, one file damaged and one missing.
class PicturesTogetherTest final : public mp::test::Test {
public:
  PicturesTogetherTest() : Test("functional.artwork.pictures-together", Category::Functional) {}

  static constexpr int kPictures = 90, kDamaged = 18, kMissing = 23;
  static juce::Rectangle<int> place(int i) { return {10 + 50 * (i % 12), 10 + 40 * (i / 12), 20 + i % 23, 15 + i % 19}; }
  static juce::Colour colour(int i, int turn) {
    return juce::Colour::fromRGB(static_cast<juce::uint8>(40 + 2 * i), static_cast<juce::uint8>(turn != 0 ? 200 : 60),
                                 static_cast<juce::uint8>(250 - 2 * i));
  }
  static juce::String name(int i) { return "p" + juce::String(i) + (i % 3 == 0 ? ".png" : i % 3 == 1 ? ".bmp" : ".jpg"); }

  static void write(const juce::File& dir, int turn) {
    for (int i = 0; i < kPictures; ++i) {
      if (i == kMissing) continue;
      const auto size = place(i);
      const juce::File file = dir.getChildFile(name(i));
      if (i % 3 == 1) {
        const uint32_t c = colour(i, turn).getARGB() & 0xffffffu;
        const auto data = bmp(size.getWidth(), size.getHeight(), 24, {}, 1000, [c](int, int) { return c; });
        file.replaceWithData(data.getData(), data.getSize());
      } else {
        const auto image = filled(juce::Image::RGB, size.getWidth(), size.getHeight(), colour(i, turn));
        juce::MemoryOutputStream out;
        if (i % 3 == 0) {
          juce::PNGImageFormat().writeImageToStream(image, out);
        } else {
          juce::JPEGImageFormat jpeg;
          jpeg.setQuality(1.0f);
          jpeg.writeImageToStream(image, out);
        }
        const auto data = out.getMemoryBlock();
        file.replaceWithData(data.getData(), i == kDamaged ? std::min<size_t>(data.getSize(), 60) : data.getSize());
      }
    }
  }

  static juce::File organ(const juce::File& dir) {
    juce::String text =
        "[Organ]\nChurchName=Pictures\nHasPedals=N\nNumberOfManuals=1\nNumberOfWindchestGroups=1\nNumberOfPanels=1\n"
        "[WindchestGroup001]\nName=Main\n"
        "[Manual001]\nName=Great\nNumberOfLogicalKeys=12\nFirstAccessibleKeyMIDINoteNumber=36\n"
        "NumberOfAccessibleKeys=12\nNumberOfStops=0\n";
    for (int panel = 0; panel < 2; ++panel) {
      const auto at = "Panel00" + juce::String(panel);
      text += "[" + at + "]\nName=Panel\nHasPedals=N\nNumberOfGUIElements=0\nNumberOfImages=" + juce::String(kPictures / 2) +
              "\nDispScreenSizeHoriz=700\nDispScreenSizeVert=400\n";
      for (int k = 0; k < kPictures / 2; ++k) {
        const int i = 2 * k + panel;
        text += "[" + at + "Image" + juce::String(k + 1).paddedLeft('0', 3) + "]\nImage=" + name(i) + "\nPositionX=" +
                juce::String(place(i).getX()) + "\nPositionY=" + juce::String(place(i).getY()) + "\n";
      }
    }
    const juce::File file = dir.getChildFile("pictures.organ");
    file.replaceWithText(text, false, false, "\n");
    return file;
  }

  static void look(const mp::ui::ConsoleView& console, int panel, int turn, const std::string& when) {
    const juce::Image shot = picture(console);
    for (int i = panel; i < kPictures; i += 2) {
      const auto r = place(i);
      const auto got = shot.getPixelAt(r.getCentreX(), r.getCentreY()), want = colour(i, turn);
      const int off = std::max({std::abs(got.getRed() - want.getRed()), std::abs(got.getGreen() - want.getGreen()),
                                std::abs(got.getBlue() - want.getBlue())});
      const std::string which = when + ", picture " + std::to_string(i);
      if (i == kMissing || i == kDamaged) {
        MP_CHECK(off > 20, which + " cannot be read, and nothing is drawn for it");
      } else {
        MP_CHECK(off <= (i % 3 == 2 ? 4 : 0), which + " is " + of(got) + " in place of " + of(want));
        const auto corner = shot.getPixelAt(r.getRight() - 1, r.getBottom() - 1), past = shot.getPixelAt(r.getRight(), r.getBottom());
        MP_CHECK(std::abs(corner.getRed() - want.getRed()) <= 8 && past != corner, which + " ends where its file says");
      }
    }
  }

  void run() override {
    juce::MessageManager::getInstance();
    Folder box("mp-pictures-together");
    write(box.dir, 0);
    const juce::File odf = organ(box.dir);
    mp::MasterpieceProcessor proc;
    MP_CHECK(proc.loadOrgan(odf, 0, true).ok, "the organ loads");
    int sized = 0;
    for (const auto& [id, set] : proc.organModel().imageSets)
      for (int i = 0; i < kPictures; ++i)
        if (!set.elements.empty() && set.elements.front().bitmapFile == name(i).toStdString()) {
          const bool there = i != kMissing;
          MP_CHECK(set.widthPx == (there ? place(i).getWidth() : 0) && set.heightPx == (there ? place(i).getHeight() : 0),
                   "picture " + std::to_string(i) + " has its file's size: " + std::to_string(set.widthPx) + " x " +
                       std::to_string(set.heightPx));
          ++sized;
        }
    MP_CHECK(sized == kPictures, "every picture is in the organ: " + std::to_string(sized));

    mp::ui::ConsoleView console(proc);
    look(console, 0, 0, "the first panel");
    console.setPage(1);
    look(console, 1, 0, "the second");
    // The files change under the organ: a page seen before comes from memory.
    write(box.dir, 1);
    console.setPage(0);
    look(console, 0, 0, "the first again");
    console.rebuild();
    look(console, 0, 1, "the first of the organ loaded again");
    console.setPage(1);
    look(console, 1, 1, "and its second");
  }
};
PicturesTogetherTest g_picturesTogether;

// ---------------------------------------------------------------------------
// A Hauptwerk page that states no sizes: each knob takes its picture's, with
// its mask, and is clicked over all of it.
class UnsizedPicturesTest final : public mp::test::Test {
public:
  UnsizedPicturesTest() : Test("functional.artwork.unsized-and-masked", Category::Functional) {}
  void run() override {
    juce::MessageManager::getInstance();
    Folder box("mp-unsized-pictures");
    const juce::File package = box.dir.getChildFile("OrganInstallationPackages/000077");
    package.createDirectory();
    box.dir.getChildFile("OrganDefinitions").createDirectory();
    juce::String sets, elements, instances;
    constexpr int kKnobs = 24;
    const auto size = [](int i) { return juce::Rectangle<int>(20 + 60 * (i % 8), 20 + 60 * (i / 8), 24 + i, 30 + i % 5); };
    const auto colour = [](int i) { return juce::Colour::fromRGB(static_cast<juce::uint8>(100 + 5 * i), 30, static_cast<juce::uint8>(220 - 5 * i)); };
    for (int i = 0; i < kKnobs; ++i) {
      const auto r = size(i);
      const uint32_t c = colour(i).getARGB() & 0xffffffu;
      const auto put = [&package](const juce::String& name, const juce::MemoryBlock& data) {
        package.getChildFile(name).replaceWithData(data.getData(), data.getSize());
      };
      put("k" + juce::String(i) + ".bmp", bmp(r.getWidth(), r.getHeight(), 24, {}, 1000, [c](int, int) { return c; }));
      // White in the left half: there the page shows through.
      put("m" + juce::String(i) + ".bmp", bmp(r.getWidth(), r.getHeight(), 1, {juce::Colours::black, juce::Colours::white}, 1000,
                                             [&r](int x, int) { return x < r.getWidth() / 2 ? 1u : 0u; }));
      const juce::String id(100 + i);
      sets << "<ImageSet><ImageSetID>" << id << "</ImageSetID><Name>Knob</Name><InstallationPackageID>77</InstallationPackageID>"
           << "<TransparencyMaskBitmapFilename>m" << i << ".bmp</TransparencyMaskBitmapFilename></ImageSet>";
      elements << "<ImageSetElement><ImageSetID>" << id << "</ImageSetID><ImageIndexWithinSet>1</ImageIndexWithinSet><Name>One</Name>"
               << "<BitmapFilename>k" << i << ".bmp</BitmapFilename></ImageSetElement>";
      instances << "<ImageSetInstance><ImageSetInstanceID>" << 500 + i << "</ImageSetInstanceID><Name>Knob</Name><DisplayPageID>1</DisplayPageID>"
                << "<ScreenLayerNumber>1</ScreenLayerNumber><ImageSetID>" << id << "</ImageSetID>"
                << "<DefaultImageIndexWithinSet>1</DefaultImageIndexWithinSet><LeftXPosPixels>" << r.getX() << "</LeftXPosPixels><TopYPosPixels>"
                << r.getY() << "</TopYPosPixels></ImageSetInstance>";
    }
    const juce::File odf = box.dir.getChildFile("OrganDefinitions/Unsized.Organ_Hauptwerk_xml");
    odf.replaceWithText("<?xml version=\"1.0\"?><Hauptwerk FileFormat=\"Organ\" FileFormatVersion=\"5.00\">"
                        "<ObjectList ObjectType=\"_General\"><_General><Identification_UniqueOrganID>77</Identification_UniqueOrganID>"
                        "<Identification_Name>Unsized</Identification_Name></_General></ObjectList>"
                        "<ObjectList ObjectType=\"DisplayPage\"><DisplayPage><PageID>1</PageID><Name>Page</Name></DisplayPage></ObjectList>"
                        "<ObjectList ObjectType=\"ImageSet\">" + sets + "</ObjectList><ObjectList ObjectType=\"ImageSetElement\">" + elements +
                        "</ObjectList><ObjectList ObjectType=\"ImageSetInstance\">" + instances + "</ObjectList></Hauptwerk>",
                        false, false, "\n");
    mp::MasterpieceProcessor proc;
    const auto loaded = proc.loadOrgan(odf, 0, true);
    MP_CHECK(loaded.ok, "the organ loads: " + loaded.error);
    mp::ui::ConsoleView console(proc);
    juce::Rectangle<int> all;
    for (int i = 0; i < kKnobs; ++i) all = all.getUnion(size(i));
    MP_CHECK(console.artworkBounds() == all, "the page is as large as its pictures: " + console.artworkBounds().toString().toStdString());
    const juce::Image shot = picture(console);
    const auto page = shot.getPixelAt(2, 2);
    for (int i = 0; i < kKnobs; ++i) {
      const auto r = size(i);
      const std::string which = "knob " + std::to_string(i);
      MP_CHECK(shot.getPixelAt(r.getRight() - 1, r.getBottom() - 1) == colour(i), which + " is drawn to its last pixel");
      if (r.getRight() < shot.getWidth()) MP_CHECK(shot.getPixelAt(r.getRight(), r.getY()) == page, which + " ends there");
      MP_CHECK(shot.getPixelAt(r.getX() + 2, r.getCentreY()) == page, which + " shows the page where its mask is white");
    }
  }
};
UnsizedPicturesTest g_unsizedPictures;

}  // namespace

#endif  // MP_TEST_HAS_AUDIO
