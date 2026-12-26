// ViceEditor - the words on screen, in other languages (see lang.h).
#include "lang.h"
#include "game.h"
#include "paths.h"

#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <set>
#include <unordered_map>

namespace ve::lang {
namespace {

const Entry kTable[] = {
#include "strings.inc"
};

std::string g_name = "en-US";
std::unordered_map<std::string, std::string> g_texts; // by key; empty: English
std::unordered_map<std::string, std::vector<const Entry *>> g_byText;

std::string trim(const std::string &s) {
  const size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
  return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// Line breaks in a text are written \n in the file.
std::string escape(const std::string &s) {
  std::string o;
  for (char c : s) {
    if (c == '\n') o += "\\n";
    else if (c == '\\') o += "\\\\";
    else o.push_back(c);
  }
  return o;
}
std::string unescape(const std::string &s) {
  std::string o;
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size() && (s[i + 1] == 'n' || s[i + 1] == '\\')) o.push_back(s[++i] == 'n' ? '\n' : '\\');
    else o.push_back(s[i]);
  }
  return o;
}

// The {names} in a text.
std::set<std::string> places(const std::string &s) {
  std::set<std::string> out;
  for (size_t a = s.find('{'); a != std::string::npos; a = s.find('{', a + 1)) {
    const size_t b = s.find('}', a);
    if (b == std::string::npos) break;
    out.insert(s.substr(a + 1, b - a - 1));
  }
  return out;
}

bool utf8(const std::string &s) {
  return s.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), int(s.size()), nullptr, 0) > 0;
}

std::string narrow(const wchar_t *w) {
  char b[128] = "";
  WideCharToMultiByte(CP_UTF8, 0, w, -1, b, sizeof(b), nullptr, nullptr);
  return b;
}

bool readAll(const std::string &path, std::string &out) {
  FILE *f = fopen(path.c_str(), "rb");
  if (!f) return false;
  char b[4096];
  size_t n;
  while (out.size() < (1u << 20) && (n = fread(b, 1, sizeof(b), f)) > 0) out.append(b, n);
  fclose(f);
  return true;
}

// The file for a language: its own, else another of the same tongue (de-AT -> de-DE).
std::string fileFor(const std::string &want, std::string &found) {
  const std::string dir = paths::sub("Locales") + "\\";
  if (paths::exists(dir + want + ".ini")) {
    found = want;
    return dir + want + ".ini";
  }
  const std::string tongue = want.substr(0, want.find('-'));
  WIN32_FIND_DATAA d{};
  HANDLE h = FindFirstFileA((dir + tongue + "*.ini").c_str(), &d);
  if (h == INVALID_HANDLE_VALUE) return "";
  std::vector<std::string> all;
  do {
    std::string n = d.cFileName;
    n.resize(n.size() - 4);
    if (n == tongue || n.compare(0, tongue.size() + 1, tongue + "-") == 0) all.push_back(n);
  } while (FindNextFileA(h, &d));
  FindClose(h);
  if (all.empty()) return "";
  found = *std::min_element(all.begin(), all.end());
  return dir + found + ".ini";
}

void writeReference() {
  const std::string path = paths::sub("Locales") + "\\en-US.ini", now = reference();
  std::string old;
  if (readAll(path, old) && old == now) return;
  FILE *f = fopen(path.c_str(), "wb");
  if (!f) return;
  fwrite(now.data(), 1, now.size(), f);
  fclose(f);
}

} // namespace

const std::vector<Entry> &table() {
  static const std::vector<Entry> all(std::begin(kTable), std::end(kTable));
  return all;
}

std::string reference() {
  std::string out = "; Vice Editor's words, in English. This file is written again by every version: don't change it.\r\n"
                    "; To translate, copy it to a file named after your language (de-DE.ini, pt-BR.ini), change the text\r\n"
                    "; after each =, and save it as UTF-8. Leave the part before the = and anything in {braces} as it is;\r\n"
                    "; \\n is a line break. A line you leave out shows in English.\r\n";
  std::string group;
  for (const Entry &e : table()) {
    const std::string g(e.key, strcspn(e.key, "."));
    if (g != group) out += "\r\n";
    group = g;
    out += std::string(e.key) + "=" + escape(e.text) + "\r\n";
  }
  return out;
}

int load(const std::string &file, const std::string &language, std::string &report) {
  g_texts.clear();
  g_name = language;
  size_t at = file.compare(0, 3, "\xEF\xBB\xBF") == 0 ? 3 : 0;
  std::unordered_map<std::string, const Entry *> keys;
  for (const Entry &e : table()) keys[e.key] = &e;
  int unknown = 0, broken = 0, taken = 0;
  std::string first;
  while (at < file.size()) {
    const size_t nl = file.find('\n', at);
    const std::string line = trim(file.substr(at, nl == std::string::npos ? std::string::npos : nl - at));
    at = nl == std::string::npos ? file.size() : nl + 1;
    if (line.empty() || line[0] == ';' || line[0] == '#' || line[0] == '[') continue;
    const size_t eq = line.find('=');
    const std::string key = trim(line.substr(0, eq));
    const auto it = keys.find(key);
    if (eq == std::string::npos || it == keys.end()) { ++unknown; continue; }
    const std::string text = unescape(trim(line.substr(eq + 1)));
    if (text.empty()) continue;
    if (!utf8(text) || places(text) != places(it->second->text)) {
      if (first.empty()) first = key;
      ++broken;
      continue;
    }
    g_texts[key] = text;
    ++taken;
  }
  report = std::to_string(taken) + " of " + std::to_string(table().size()) + " texts";
  if (unknown) report += ", " + std::to_string(unknown) + " lines with a key this version doesn't have";
  if (broken) report += ", " + std::to_string(broken) + " left in English: not UTF-8, or their {places} differ (first " + first + ")";
  return taken;
}

void init() {
  writeReference();
  std::string want = trim(paths::iniString("Language", "auto"));
  want.erase(std::remove_if(want.begin(), want.end(), [](unsigned char c) { return c != '-' && !isalnum(c); }), want.end()); // it names a file
  if (want.empty() || _stricmp(want.c_str(), "auto") == 0) {
    wchar_t w[LOCALE_NAME_MAX_LENGTH] = L"";
    LCIDToLocaleName(MAKELCID(GetUserDefaultUILanguage(), SORT_DEFAULT), w, LOCALE_NAME_MAX_LENGTH, 0);
    want = narrow(w);
  }
  if (want.empty() || _strnicmp(want.c_str(), "en", 2) == 0) return;
  std::string found, file, report;
  const std::string path = fileFor(want, found);
  if (path.empty() || !readAll(path, file)) {
    game::log("language: no file for %s in ViceEditor\\Locales; English", want.c_str());
    return;
  }
  load(file, found, report);
  game::log("language: %s, %s", found.c_str(), report.c_str());
}

const std::string &name() { return g_name; }
bool english() { return g_texts.empty(); }

std::string tr(const std::string &text, const char *group) {
  if (g_texts.empty() || text.empty()) return text;
  if (g_byText.empty())
    for (const Entry &e : table()) g_byText[e.text].push_back(&e);
  const auto it = g_byText.find(text);
  if (it == g_byText.end()) return text;
  const Entry *use = it->second.front();
  const size_t n = strlen(group);
  if (n)
    for (const Entry *e : it->second)
      if (strncmp(e->key, group, n) == 0 && e->key[n] == '.') { use = e; break; }
  const auto t = g_texts.find(use->key);
  return t == g_texts.end() ? text : t->second;
}

std::string fill(const std::string &text, std::initializer_list<Arg> args) {
  std::string out;
  for (size_t i = 0; i < text.size();) {
    const size_t end = text[i] == '{' ? text.find('}', i) : std::string::npos;
    if (end != std::string::npos) {
      const std::string name = text.substr(i + 1, end - i - 1);
      const Arg *a = std::find_if(args.begin(), args.end(), [&](const Arg &x) { return name == x.name; });
      if (a != args.end()) {
        out += a->value;
        i = end + 1;
        continue;
      }
    }
    out.push_back(text[i++]);
  }
  return out;
}

std::string trf(const char *text, std::initializer_list<Arg> args, const char *group) { return fill(tr(text, group), args); }

std::string upper(const std::string &s) {
  std::string o;
  bool plain = english();
  if (!plain) plain = _strnicmp(g_name.c_str(), "tr", 2) && _strnicmp(g_name.c_str(), "az", 2); // i becomes a dotted I there
  for (char c : s) plain = plain && uint8_t(c) < 0x80;
  if (plain) {
    for (char c : s) o.push_back(c >= 'a' && c <= 'z' ? char(c - 32) : c);
    return o;
  }
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), nullptr, 0);
  std::wstring w(size_t(n), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), int(s.size()), &w[0], n);
  wchar_t locale[LOCALE_NAME_MAX_LENGTH] = L"";
  MultiByteToWideChar(CP_UTF8, 0, g_name.c_str(), -1, locale, LOCALE_NAME_MAX_LENGTH);
  std::wstring up(w.size() * 2 + 1, L'\0');
  int m = LCMapStringEx(locale, LCMAP_UPPERCASE | LCMAP_LINGUISTIC_CASING, w.data(), n, &up[0], int(up.size()), nullptr, nullptr, 0);
  if (m <= 0) m = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE, w.data(), n, &up[0], int(up.size()), nullptr, nullptr, 0);
  if (m <= 0) return s;
  o.resize(size_t(WideCharToMultiByte(CP_UTF8, 0, up.data(), m, nullptr, 0, nullptr, nullptr)));
  WideCharToMultiByte(CP_UTF8, 0, up.data(), m, &o[0], int(o.size()), nullptr, nullptr);
  return o;
}

} // namespace ve::lang
