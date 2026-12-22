// ViceEditor - the editor's screens.
//
//   Main menu (fullscreen, Rockstar Editor's layout in GTA VI's pause-menu look):
//     Create New Project / Load Project / Clip Management / Exit ViceEditor
//   Create New Project: name it, then pick clips.
//   Project: the clip staged in the world, a Photo Studio panel (Camera,
//     Effects, Lighting, Clip, Export tabs), a timeline with keyframes, and
//     control hints bottom right.
//
// While the menus show, the world is "parked" to make them quick: time scale
// 0, no ambient population, and the camera looks at the empty sky above the
// player behind the opaque menu, so the game draws next to nothing.
#pragma once

namespace ve::editor {

void init();
bool isOpen();
void open();
void close();
void tick(); // every script tick while open

} // namespace ve::editor
