// ViceEditor - Photo Studio's effects, applied the way the game applies them.
//
// Photo Studio's sliders blend PhotoMode_*Min/Max timecycle modifiers
// (common.rpf TC_mods_APFX.xml, docs/camera-replay/photo-mode.md). ViceEditor
// sets the same timecycle variables to the same blended values through
// VISE::_SET_TIMECYCLE_VAR_OVERRIDE (VISE core, as keiranross/nofilter does),
// so a look made here matches one made in Photo Studio. Filters are the
// PhotoMode_FilterSpecial05..10 modifiers (and their _Dark variants), blended
// from the game's own value by the filter intensity.
//
// Camera-side settings (focus, aperture, shutter, shake) go to the script
// camera: _SET_CAM_FOCUS_DISTANCE / _SET_CAM_DOF_PARAMS, SET_CAM_MOTION_BLUR_STRENGTH. Shake: shake.h.
#pragma once
#include "project.h"

namespace ve::effects {

int filterCount();                 // including "None"
const char *filterName(int i);

void apply(const Settings &s, int cam); // every frame while the editor shows a clip
void clear();                           // give every variable back to the game

} // namespace ve::effects
