// ViceEditor - ViceEditor.ini, written in full so every setting can be found in it.
//
// The mod is one .asi: on the first start it writes the file itself. A file from
// an older version gets the settings it lacks; the values in it are kept, and the
// file as it was is left beside it as ViceEditor.ini.bak.
#pragma once
#include <string>

namespace ve::inifile {

void ensure(); // before anything reads a setting

// The full file, with the values `old` (a file's text, or empty) already has.
// True when old lacks a setting; only then does it need writing.
bool merge(const std::string &old, std::string &out);

} // namespace ve::inifile
