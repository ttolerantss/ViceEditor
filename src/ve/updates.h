// ViceEditor - is there a newer release? Asks GitHub once per game session, when
// the editor is first opened, for the latest release's tag. Nothing is
// downloaded or sent; offline, or with no release out, it stays quiet.
// CheckForUpdates=0 in ViceEditor.ini turns it off.
#pragma once
#include <string>

namespace ve::updates {

void start();         // the first call asks, on a thread of its own
std::string newer();  // the newer version ("1.1.0"), or "" for none known

// The parts, for testing.
bool isNewer(const std::string &tag, const std::string &current); // "v1.2.3" or "1.2.3"; anything else is no
std::string tagIn(const std::string &json);
std::string fetchLatest(const wchar_t *path); // the reply, or ""

} // namespace ve::updates
