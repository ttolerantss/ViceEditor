// ViceEditor - the words on screen, in other languages.
//
// The code keeps its English: a prompt's English label is also what a click on it is
// known by. The words are looked up as they are drawn. strings.inc gives each one a key,
// and ViceEditor\Locales\<language>.ini gives the key another text:
//
//   prompt.back=Zurück
//   say.clips_added={count} Clips hinzugefügt.
//
// What a file lacks shows in English. {names} in braces are filled in here, never by
// printf: a slip in a translation can't crash the game. en-US.ini is written as the
// reference and never read. Which language: Language in ViceEditor.ini (auto = Windows').
#pragma once
#include <initializer_list>
#include <string>
#include <vector>

namespace ve::lang {

void init();                 // script thread, once
const std::string &name();   // "en-US"
bool english();              // nothing is translated

// The text in the language on screen. group: the first part of its key, for a word
// that is in the table more than once ("Roll" the prompt and "Roll" the row). Text
// that isn't in the table (a clip's name, a number) comes back as it is.
std::string tr(const std::string &text, const char *group = "");

struct Arg { const char *name; std::string value; };
// The same, then {name} is replaced by its value.
std::string trf(const char *text, std::initializer_list<Arg> args, const char *group = "");

std::string upper(const std::string &s); // capitals, in any script

// The parts, for testing.
struct Entry { const char *key, *text; };
const std::vector<Entry> &table();
std::string reference();                                  // en-US.ini
int load(const std::string &file, const std::string &language, std::string &report); // texts taken from a file's contents
std::string fill(const std::string &text, std::initializer_list<Arg> args);

} // namespace ve::lang
