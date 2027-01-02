#pragma once

#include <iomanip>
#include <locale>
#include <sstream>
#include <string>

#include <locale.h>
#include <stdlib.h>
#if defined(__APPLE__)
 #include <xlocale.h>
#endif

namespace mp {

// A number in a file has a point, whatever the system's language. The C
// library reads and writes one by the program's locale, and that is not
// always the plain one: a plug-in's host sets the user's, and on Linux JUCE
// does for the length of each key press. Under a German one "1.5" reads as 1.

#if defined(_WIN32)
inline _locale_t plainLocale() {
  static const _locale_t l = _create_locale(LC_ALL, "C");
  return l;
}
#elif !defined(__ANDROID__)
inline locale_t plainLocale() {
  static const locale_t l = ::newlocale(LC_ALL_MASK, "C", locale_t{});
  return l;
}
#endif

// The number `text` begins with, as strtod() reads it under "C".
inline double readNumber(const char* text, char** end = nullptr) {
#if defined(_WIN32)
  return _strtod_l(text, end, plainLocale());
#elif defined(__ANDROID__)
  return ::strtod(text, end);  // Android reads a point under every locale
#else
  return ::strtod_l(text, end, plainLocale());
#endif
}
inline double readNumber(const std::string& text) { return readNumber(text.c_str()); }

// `value` with `decimals` places after a point, as "%.*f" writes it under "C".
inline std::string writeNumber(double value, int decimals) {
  std::ostringstream out;
  out.imbue(std::locale::classic());
  out << std::fixed << std::setprecision(decimals) << value;
  return out.str();
}

// The plain locale on this thread while it stands, for a library that reads
// and writes numbers itself. Nothing on Windows, where our programs carry a C
// library of their own that no host sets.
class PlainNumbers {
public:
#if defined(_WIN32) || defined(__ANDROID__)
  PlainNumbers() {}
  ~PlainNumbers() {}
#else
  PlainNumbers() : before_(::uselocale(plainLocale())) {}
  ~PlainNumbers() { ::uselocale(before_); }

private:
  locale_t before_;

public:
#endif
  PlainNumbers(const PlainNumbers&) = delete;
  PlainNumbers& operator=(const PlainNumbers&) = delete;
};

}  // namespace mp
