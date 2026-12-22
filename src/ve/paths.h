// ViceEditor - folders and settings file.
//
// Everything ViceEditor writes lives next to ViceEditor.asi, in a ViceEditor
// folder ("clips can be saved in the location of the mod"):
//   <mods>\ViceEditor\Clips\*.veclip       recorded clips
//   <mods>\ViceEditor\Projects\*.veproj    editor projects
//   <mods>\ViceEditor\Fonts\*.ttf          the UI's fonts (see README: Fonts)
//   <mods>\ViceEditor\Temp\                export frames (deleted after encoding)
//   <mods>\ViceEditor\ViceEditor.ini       keys and options
#pragma once
#include <string>

namespace ve::paths {

std::string root();                        // <mods>\ViceEditor (created on first use)
std::string sub(const char *name);         // root()\name (created on first use)
std::string safeFileName(const std::string &s); // strips characters Windows refuses
bool exists(const std::string &path);

// ViceEditor.ini: [ViceEditor] key=value
int iniInt(const char *key, int def);
float iniFloat(const char *key, float def);
std::string iniString(const char *key, const char *def);
void iniSet(const char *key, const std::string &value);

} // namespace ve::paths
