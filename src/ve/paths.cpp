// ViceEditor - folders and settings file (see paths.h).
#include "paths.h"
#include "game.h"

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace ve::paths {

std::string root() {
  // game::pluginDir() ends with a backslash: the folder ViceEditor.asi is in.
  std::string r = std::string(game::pluginDir()) + "ViceEditor";
  CreateDirectoryA(r.c_str(), nullptr);
  return r;
}

std::string sub(const char *name) {
  std::string s = root() + "\\" + name;
  CreateDirectoryA(s.c_str(), nullptr);
  return s;
}

std::string safeFileName(const std::string &s) {
  std::string out;
  for (char c : s) {
    if ((unsigned char)c < 32 || strchr("<>:\"/\\|?*", c)) continue;
    out.push_back(c);
  }
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  if (out.empty()) out = "Untitled";
  if (out.size() > 64) out.resize(64);
  return out;
}

bool exists(const std::string &path) { return GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES; }

static std::string iniPath() { return root() + "\\ViceEditor.ini"; }

std::string iniString(const char *key, const char *def) {
  char buf[512];
  GetPrivateProfileStringA("ViceEditor", key, def, buf, sizeof(buf), iniPath().c_str());
  return buf;
}
int iniInt(const char *key, int def) {
  std::string s = iniString(key, "");
  if (s.empty()) return def;
  if (!_stricmp(s.c_str(), "on") || !_stricmp(s.c_str(), "yes") || !_stricmp(s.c_str(), "true")) return 1;
  return int(strtol(s.c_str(), nullptr, 0)); // 0x.. hex for virtual-key codes
}
float iniFloat(const char *key, float def) {
  std::string s = iniString(key, "");
  return s.empty() ? def : float(atof(s.c_str()));
}
void iniSet(const char *key, const std::string &value) {
  WritePrivateProfileStringA("ViceEditor", key, value.c_str(), iniPath().c_str());
}

} // namespace ve::paths
