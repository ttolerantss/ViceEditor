// ViceEditor - record gameplay clips and edit them like Rockstar Editor.
// A VISE plugin, built on Simple Camera VI (crxhvrd, MIT): its free camera,
// camera driver, input and game helpers carry over; Simple Camera's own menu,
// sequences, phone and render paths are still compiled but not started.
//
// Script loop:
//   editor closed -> the recorder runs (key / pad combo toggles recording, the
//                    prompt and REC badge show bottom right)
//   pause-menu row "ViceEditor" (or EditorKey in ViceEditor.ini) -> editor opens
//   editor open   -> editor::tick() owns input, camera and drawing
#include "camdrive.h"
#include "camera.h"
#include "input.h"
#include "logfile.h"
#include "probe.h"
#include "ve/capture.h"
#include "ve/editor.h"
#include "ve/gameui.h"
#include "ve/paths.h"
#include "ve/posehook.h"
#include "ve/binds.h"
#include "ve/inifile.h"
#include "ve/lang.h"
#include "ve/recorder.h"
#include "ve/session.h"
#include "ve/sound.h"
#include "ve/music.h"
#include "ve/trials.h"
#include "ve/vui.h"
#include "version.h"

#include <cstdlib>

namespace settings {
void captureDefaults();
void load();
}

static void ScriptMain() {
  srand(GetTickCount());
  logfile::start(VICEEDITOR_VERSION, getHookVersion(), getGameVersion());
  logfile::watch();
  input::init();
  probe::init(); // finds the game's pause bytes (closing the pause menu from our row)
  settings::captureDefaults();
  settings::load();
  g_FreeCamActive = false;
  g_CameraMode = -1;
  g_HidePlayer = false;
  g_HideGameHud = 0; // ViceEditor hides the HUD itself (HUD::_SET_HUD_ENABLED)
  if (FreeCam_WasActiveLastRun()) {
    FreeCam_ForceRelease();
    RestoreGameHud();
    game::log("recovered the camera after an unload");
  }

  ve::inifile::ensure();
  ve::lang::init();
  ve::binds::init();
  ve::vui::init();
  ve::gameui::init();
  ve::recorder::init();
  ve::sound::recoverMute();
  ve::editor::init();
  if (!ve::pose::install()) game::log("pose hook not installed: clips record transforms only");
  ve::trials::init();
  if (ve::paths::iniInt("CaptureHookAtStart", 0)) ve::capture::install();

  while (true) {
    game::beginTick();
    input::beginFrame();
    ve::binds::newFrame();
    game::learnRotationUnits();

    if (ve::editor::isOpen()) {
      logfile::doing("in the editor");
      ve::editor::tick();
    } else {
      bool open = ve::gameui::editorRequested() || ve::binds::pressed(ve::binds::Act::OpenEditor);
      if (open) {
        logfile::doing("opening the editor");
        ve::trials::stop();
        ve::editor::open();
      } else {
        logfile::doing(ve::recorder::recording() ? "recording" : "playing normally");
        ve::vui::beginFrame();
        ve::recorder::tick();
        ve::trials::tick();
        ve::vui::endFrame();
      }
    }
    camdrive::endTick();
    scriptWait(0);
  }
}

#ifndef _WIN32
void pluginAttach() { // from VISE's call to start (vise/host_vise.cpp)
  scriptRegister(nullptr, ScriptMain);
}
void pluginDetach() { // the code stays: our threads are in it
  ve::sound::muteGame(false);
  ve::music::stop();
  ve::vui::beginFrame();
  ve::vui::endFrame();
  input::cursorFrame(false);
  input::setStandingBlock(0);
}
#else
BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID reserved) {
  switch (reason) {
  case DLL_PROCESS_ATTACH:
    scriptRegister(module, ScriptMain);
    keyboardHandlerRegister(input::onKeyboard);
    break;
  case DLL_PROCESS_DETACH:
    logfile::unwatch();
    // At process exit (reserved != null) VISE may already be gone: don't call into it.
    if (!reserved) ve::music::shutdown();
    if (!reserved) ve::sound::shutdown();
    if (!reserved) ve::vui::shutdown();
    camdrive::shutdown();
    input::shutdown();
    keyboardHandlerUnregister(input::onKeyboard);
    scriptUnregister(module);
    break;
  }
  return TRUE;
}
#endif
