// ViceEditor - the log: plugins\ViceEditor\ViceEditor.log, a new one each time
// the game starts, the last three kept as ViceEditor.1.log to .3.log. It is
// meant to be posted with a problem report, so Windows user names are left out.
#pragma once
#include <string>

namespace logfile {

// Opens the file (also done by the first line written) and writes the heading.
void start(const char *version, unsigned hook, unsigned game);
void write(const char *msg); // one line, with the time; from any thread

// Crashes. Errors in our own file or on our script thread are written as they
// happen, since VISE or our own checks may catch them; one that ends the game is
// written with the files it came through.
void watch();   // on the script thread
void unwatch(); // before the plugin goes
void doing(const char *what); // what the mod is busy with; a literal

std::string viseRelease(); // "0.9.8", or "unknown"
std::string withoutUser(const std::string &s); // C:\Users\<user>\... ; for testing

} // namespace logfile
