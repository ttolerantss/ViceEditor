// ViceEditor - tests for a session in the game, off unless ViceEditor.ini turns them
// on: TestBlast=1 (Ctrl+Shift+B) and TestFace=1 (Ctrl+Shift+N). What they find is in
// ViceEditor.log. (TestAnimalCoats is in replay.cpp.)
#pragma once

namespace ve::trials {

void init();
void tick(); // script thread, in the game and not in the editor, inside a drawn frame
void stop(); // before the editor opens

} // namespace ve::trials
