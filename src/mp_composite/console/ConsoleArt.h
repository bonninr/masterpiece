// The images of the console. The compiler asks for each control's, and gets
// the files' names in the composite's own package, or the names of
// Masterpiece's built-in images.
#pragma once

#include "Layout.h"

#include <string>
#include <vector>

namespace composite {

struct ArtImage {
  int package = 0;                 // the package its files belong to
  int width = 0, height = 0;
  std::vector<std::string> files;  // off then on; a shoe's stages from closed to open
  // How far the picture goes beyond the control on every side, for its stem
  // and shadow. A click counts on the control alone.
  int beyondX = 0, beyondY = 0;
};

class ConsoleArt {
 public:
  virtual ~ConsoleArt() = default;
  // `folder` is the package's folder; empty when nothing is to be written.
  virtual void begin(const std::string& folder, int package) = 0;
  virtual ArtImage control(const Control& c) = 0;
  virtual ArtImage key(const ConsoleKey& k) = 0;
  // The page behind the controls, with its panels and their titles. No file:
  // the compiler tiles built-in wood and writes the titles as text.
  virtual ArtImage background(const ConsoleLayout& page) = 0;
  // Whether the images carry their own lettering.
  virtual bool lettered() const = 0;
  // Everything asked for is on disk; false with `error` filled when not.
  virtual bool finish(std::string& error) = 0;
};

// Masterpiece's built-in images, by name. Writes no file.
class StockArt : public ConsoleArt {
 public:
  void begin(const std::string&, int) override {}
  ArtImage control(const Control& c) override;
  ArtImage key(const ConsoleKey& k) override;
  ArtImage background(const ConsoleLayout&) override { return {}; }
  bool lettered() const override { return false; }
  bool finish(std::string&) override { return true; }
};

}  // namespace composite
