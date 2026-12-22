// ViceEditor - recording gameplay into clips.
//
// One key (keyboard) or a held button combo (controller) starts recording; the
// same input stops it. While recording, a "Stop Recording" prompt sits with the
// game's other control prompts in the bottom right (gameui.h), with the take's
// running time. Each take becomes <mods>\ViceEditor\Clips\Clip_YYYYMMDD_HHMMSS.veclip.
//
// Recorded per sample (30 per second of game time by default):
//   the player (transform, velocity, vehicle seat, full skeleton pose)
//   every vehicle the player uses (transform, velocity, lights, engine)
//   nearby peds and vehicles (GET_PED_NEARBY_* around the player, up to the
//   [ViceEditor] RecordPeds / RecordVehicles caps), with ped poses
//   the time of day and weather at the start
#pragma once
#include <string>

namespace ve::recorder {

void init();           // reads keys from ViceEditor.ini
void tick();           // every script tick while the editor is closed
bool recording();
void start();
void stop();           // finishes and saves the clip
float elapsed();       // seconds of the current take
std::string lastSaved(); // path of the last saved clip

// Input that toggles recording (shown in the prompt and the editor's help).
std::string keyName();         // both
std::string keyName(bool pad); // the key, or the controller buttons to hold

} // namespace ve::recorder
