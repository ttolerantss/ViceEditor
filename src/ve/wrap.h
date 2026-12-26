// ViceEditor - text into words, for wrapping lines. Chinese and Japanese are written
// without spaces and may break between any two characters; Korean has spaces.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ve::wrap {

struct Word {
  std::string text;
  bool space = false;   // a space before it
  bool newline = false; // a line break before it
  size_t end = 0;       // where it ends in the text
};

// The bytes of the character at s[i], and whether a line may break beside it.
inline size_t charAt(const std::string &s, size_t i, bool &alone, bool &closing) {
  const uint8_t c = uint8_t(s[i]);
  size_t n = c < 0x80 ? 1 : c < 0xE0 ? 2 : c < 0xF0 ? 3 : 4;
  if (i + n > s.size()) n = s.size() - i;
  uint32_t u = 0;
  if (n == 3) u = (c & 0x0Fu) << 12 | (uint32_t(uint8_t(s[i + 1])) & 0x3F) << 6 | (uint32_t(uint8_t(s[i + 2])) & 0x3F);
  alone = (u >= 0x2E80 && u < 0xA000) || (u >= 0xF900 && u < 0xFB00) || (u >= 0xFF00 && u < 0xFFEF);
  // Marks that never start a line: 、 。 〉 》 」 』 】 ー ！ ） ， ： ； ？
  closing = u == 0x3001 || u == 0x3002 || u == 0x3009 || u == 0x300B || u == 0x300D || u == 0x300F || u == 0x3011 ||
            u == 0x30FC || u == 0xFF01 || u == 0xFF09 || u == 0xFF0C || u == 0xFF1A || u == 0xFF1B || u == 0xFF1F;
  return n;
}

inline std::vector<Word> words(const std::string &s) {
  std::vector<Word> out;
  Word w;
  bool lastAlone = false;
  auto push = [&](size_t end) {
    if (w.text.empty()) return;
    w.end = end;
    out.push_back(w);
    w = Word{};
  };
  for (size_t i = 0; i < s.size();) {
    if (s[i] == ' ' || s[i] == '\n') {
      push(i);
      if (s[i] == '\n') { // two in a row leave an empty line
        if (w.newline) out.push_back(w);
        w = Word{};
        w.newline = true;
      } else {
        w.space = true;
      }
      lastAlone = false;
      ++i;
      continue;
    }
    bool alone = false, closing = false;
    const size_t n = charAt(s, i, alone, closing);
    if ((alone || lastAlone) && !closing) push(i);
    w.text.append(s, i, n);
    lastAlone = alone;
    i += n;
  }
  push(s.size());
  return out;
}

} // namespace ve::wrap
