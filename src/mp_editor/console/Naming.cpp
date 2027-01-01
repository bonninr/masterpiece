// What a stop's name says: its family and its pitch. The word lists cover
// the languages of the sample sets at hand: English, German, French, Dutch,
// Italian, Spanish, Polish, Czech, Hungarian.
#include "Naming.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdlib>
#include <vector>

namespace mp::editor::console {

namespace {

// Lower case, accents folded to their letter, so one word serves "Flûte",
// "Flöte" and "FLUTE".
std::string folded(const std::string& s) {
  std::string out;
  for (size_t i = 0; i < s.size(); ++i) {
    const auto c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      out += static_cast<char>(std::tolower(c));
      continue;
    }
    const auto d = i + 1 < s.size() ? static_cast<unsigned char>(s[i + 1]) : 0;
    if (c == 0xC3 && d != 0) {
      ++i;
      const unsigned char low = d >= 0x80 && d < 0xA0 ? static_cast<unsigned char>(d + 0x20) : d;  // capitals
      if (low >= 0xA0 && low <= 0xA5) out += 'a';
      else if (low == 0xA7) out += 'c';
      else if (low >= 0xA8 && low <= 0xAB) out += 'e';
      else if (low >= 0xAC && low <= 0xAF) out += 'i';
      else if (low == 0xB1) out += 'n';
      else if (low >= 0xB2 && low <= 0xB8) out += 'o';
      else if (low >= 0xB9 && low <= 0xBC) out += 'u';
      else if (low == 0xBF) out += "ss";
      continue;
    }
    if (c == 0xC5 && d != 0) {
      ++i;
      if (d == 0x91 || d == 0x90) out += 'o';
      else if (d == 0xB1 || d == 0xB0) out += 'u';
      else if (d == 0x82 || d == 0x81) out += 'l';
      else if (d == 0x9B || d == 0x9A || d == 0xA1 || d == 0xA0) out += 's';
      continue;
    }
  }
  return out;
}

struct Words {
  const char* family;
  std::vector<const char*> words;
};

// In this order: a "Mixture" of reeds is a mixture, a "Flute harmonique" is
// a flute, a "Trompete" a reed before "Principal" is looked for.
const std::vector<Words>& families() {
  static const std::vector<Words> list = {
      {"mixture", {"mixt", "mixtur", "zimbel", "cymb", "cimb", "scharf", "scharff", "acuta", "fournit", "plein jeu",
                   "plein-jeu", "plein", "ripieno", "rauschpf", "rausch", "sesquialt", "terzian", "tertian", "kornett",
                   "cornet", "carillon", "locatio", "hintersatz", "progressio", "compensationsmix", "lleno",
                   "compuesta", "corneta", "sexquialt", "szeszkvi", "mikstura", "akuta", "tercian", "grave mix",
                   "furniture", "harmonia aeth", "harmonics", "rauschquint", "buzzzimbel"}},
      {"reed", {"tromp", "trump", "trom", "posaun", "bombard", "fagot", "faggot", "basson", "bassoon", "oboe", "hautb",
                "hobo", "clairon", "clarion", "clarin", "klarin", "clarinet", "krumm", "cromorn", "cremona", "schalmei",
                "schalmey", "chalumeau", "regal", "dulcian", "dulzian", "dulciaan", "vox hum", "voix hum",
                "rankett", "sordun", "tuba", "ophicl", "tromb", "horn 8", "corno ingl", "english horn", "cor angl",
                "trechter", "zink", "cornopean", "waldhorn", "euphon", "saxoph", "puzon", "trabka", "szalamaj",
                "harsona", "trombita", "contra tr", "helikon", "orlo", "tenoroon", "kromhoorn", "bazuin", "schalmeij",
                "bajoncillo", "chirimia", "viejos", "musette", "bassethorn", "french horn", "cor d'", "corno di bass"}},
      {"string", {"gamb", "salic", "viol", "cello", "aeolin", "eolin", "celest", "dulciana", "string", "fugara", "geigen",
                  "unda maris", "vox ang", "voix cel", "voix eol", "viola", "contrabass", "kontrabass", "violon", "keraul",
                  "cel ", "spitzgamb", "harfenprinzipal", "vox coel", "dolce", "salet", "wiolon", "skrzyp", "vonos",
                  "erzahler", "gems ce"}},
      {"flute", {"flut", "flot", "fluit", "flaut", "flet", "fuvola", "gedack", "gedact", "gedeckt", "gedakt", "bourd",
                 "burdon", "bordun", "holpij", "holp", "holpfeif", "roer", "rohr", "nason", "nasard", "nazard", "nasat",
                 "sifflet", "sifflot", "siffloet", "piccolo", "flageol", "hohl", "gemsh", "blockf", "quintad",
                 "quintat", "quintadeen", "subbas", "sub bas", "soubas", "sous-bas", "clarabel", "melodia", "doppel",
                 "stopped", "stop diap", "stopp", "spitzfl", "waldfl", "tibia", "koppel", "larigot", "tierce", "terz",
                 "terts", "tercia", "bachfl", "untersatz", "lieblich", "portunal", "copula", "copl", "fedett", "fodott",
                 "kryty", "kryt", "rurk", "nachth", "tapad", "tapadillo", "corni", "cor de nuit", "nachthoorn",
                 "piffaro", "sedecima fl", "concert fl", "suabe", "hohlfl", "kwinta fl", "zartfl", "jubal"}},
      {"principal", {"voce uman", "princ", "prinz", "praest", "prest", "octav", "oktav", "octaaf", "ottava", "montre", "diapas",
                     "superoct", "super oct", "fifteenth", "twelfth", "doublette", "quint", "kwint", "duodecima",
                     "decima", "quinta", "choralb", "prestant", "flautado", "docena", "quincena", "pryncyp", "oktaw",
                     "oktava", "kvint", "tenori", "gravissima", "resultant", "vicesima", "seventeenth", "nineteenth",
                     "twenty", "septi", "none", "open wood", "open metal", "akustik", "violonprinz"}},
  };
  return list;
}

bool digit(char c) { return std::isdigit(static_cast<unsigned char>(c)) != 0; }

// The length in a name and where it stands: "8", "2 2/3", "1 1/3".
bool findFootage(const std::string& s, std::string& footage, size_t& at, size_t& end) {
  static const std::array<int, 7> kWhole = {64, 32, 16, 8, 4, 2, 1};
  // From the right: a rank count or a manual's number stands before a length.
  for (size_t stop = s.size(); stop > 0;) {
    size_t e = stop;
    while (e > 0 && !digit(s[e - 1])) --e;
    if (e == 0) return false;
    size_t b = e;
    while (b > 0 && digit(s[b - 1])) --b;
    stop = b;
    // "2/3": the whole part before it, if there is one.
    if (b > 0 && s[b - 1] == '/') {
      const size_t num1 = b - 1;
      size_t num0 = num1;
      while (num0 > 0 && digit(s[num0 - 1])) --num0;
      if (num0 == num1) continue;
      std::string part = s.substr(num0, e - num0);
      size_t w1 = num0;
      while (w1 > 0 && (s[w1 - 1] == ' ' || s[w1 - 1] == '-' || s[w1 - 1] == '+')) --w1;
      size_t w0 = w1;
      while (w0 > 0 && digit(s[w0 - 1])) --w0;
      if (w1 == num0 && num1 - num0 == 2) {  // "22/3" written without its space
        part = s.substr(num0 + 1, e - num0 - 1);
        footage = s.substr(num0, 1) + " " + part;
      } else if (w0 < w1) {
        footage = s.substr(w0, w1 - w0) + " " + part;
        num0 = w0;
      } else {
        footage = part;
      }
      at = num0;
      end = e;
      while (end < s.size() && (s[end] == '\'' || s[end] == 'f' || s[end] == 't' || s[end] == '`')) ++end;
      if (s.compare(end, 3, "\xE2\x80\x99") == 0 || s.compare(end, 3, "\xE2\x80\xB2") == 0) end += 3;
      return true;
    }
    if (e < s.size() && s[e] == '/') continue;
    const int whole = e - b <= 3 ? std::atoi(s.substr(b, e - b).c_str()) : 0;
    const bool length = std::find(kWhole.begin(), kWhole.end(), whole) != kWhole.end() || whole == 5 || whole == 10 ||
                        whole == 3 || whole == 6;
    const bool feetMark = e < s.size() && (s[e] == '\'' || s[e] == '`' || s.compare(e, 3, "\xE2\x80\x99") == 0 ||
                                           s.compare(e, 3, "\xE2\x80\xB2") == 0 || s.compare(e, 2, "ft") == 0 ||
                                           s.compare(e, 3, " ft") == 0);
    if (!length || (!feetMark && std::find(kWhole.begin(), kWhole.end(), whole) == kWhole.end())) continue;
    if (!feetMark && whole == 1 && b > 0 && s[b - 1] != ' ') continue;  // "Trompete1"
    footage = std::to_string(whole);
    at = b;
    end = e;
    if (feetMark) {
      if (s[end] == ' ') end += 3;
      else if (s.compare(end, 2, "ft") == 0) end += 2;
      else end += static_cast<unsigned char>(s[end]) == 0xE2 ? 3 : 1;
    }
    return true;
  }
  return false;
}

}  // namespace

std::string familyOf(const std::string& stopName) {
  const std::string name = folded(stopName);
  for (const Words& w : families())
    for (const char* word : w.words)
      if (name.find(word) != std::string::npos) return w.family;
  return "other";
}

std::string footageIn(const std::string& stopName) {
  std::string footage;
  size_t at = 0, end = 0;
  return findFootage(stopName, footage, at, end) ? footage : std::string{};
}

std::string nameWithoutFootage(const std::string& stopName) {
  std::string footage, out = stopName;
  size_t at = 0, end = 0;
  if (findFootage(stopName, footage, at, end)) out = stopName.substr(0, at) + stopName.substr(end);
  // What the cut leaves: doubled spaces, a comma or a dash at an end.
  std::string clean;
  for (const char c : out)
    if (!(c == ' ' && (clean.empty() || clean.back() == ' '))) clean += c;
  while (!clean.empty() && (clean.back() == ' ' || clean.back() == ',' || clean.back() == '-')) clean.pop_back();
  // "Flûte 8 + 4" is of two lengths: whole, or neither is said.
  return clean.empty() || clean.back() == '+' ? stopName : clean;
}

std::string plainLetters(const std::string& text) {
  // C3 80 to C3 BF, two letters where one is not enough.
  static const char* const kLatin[64] = {"a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
                                         "d", "n", "o", "o", "o", "o", "o", "x", "o", "u", "u", "u", "u", "y", "th", "ss",
                                         "a", "a", "a", "a", "a", "a", "ae", "c", "e", "e", "e", "e", "i", "i", "i", "i",
                                         "d", "n", "o", "o", "o", "o", "o", "/", "o", "u", "u", "u", "u", "y", "th", "y"};
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    const auto next = static_cast<unsigned char>(i + 1 < text.size() ? text[i + 1] : 0);
    if (c == 0xC3 && next >= 0x80 && next <= 0xBF) out += kLatin[next - 0x80], ++i;
    else out += c >= 'A' && c <= 'Z' ? static_cast<char>(c + 32) : text[i];
  }
  return out;
}

double feet(const std::string& footage) {
  if (footage.empty() || !digit(footage.front())) return 0.0;
  double total = 0.0;
  size_t at = 0;
  while (at < footage.size()) {
    if (!digit(footage[at])) {
      ++at;
      continue;
    }
    size_t used = 0;
    const double n = std::stod(footage.substr(at), &used);
    at += used;
    if (at < footage.size() && footage[at] == '/') {
      size_t under = 0;
      const std::string rest = footage.substr(at + 1);
      if (rest.empty() || !digit(rest.front())) return total;
      const double d = std::stod(rest, &under);
      total += d > 0 ? n / d : 0.0;
      at += 1 + under;
    } else {
      total += n;
    }
  }
  return total;
}

const char* roman(int n) {
  static const char* const kRoman[] = {"0", "I", "II", "III", "IV", "V", "VI", "VII", "VIII"};
  return n >= 0 && n <= 8 ? kRoman[n] : "?";
}

}  // namespace mp::editor::console
