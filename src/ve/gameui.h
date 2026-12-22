// ViceEditor - hooks into the game's own UI.
//
//  * Prompt: the "Stop Recording" prompt is a real game prompt, made through
//    VISE's native Game UI table (vise_gameui_api_v1::prompt_show_for), so it
//    sits with the game's other control prompts in the bottom right, like
//    "Detach Trailer". Pressing its button also stops the take. When the table
//    is not there (older VISE, unverified build), a drawn prompt in the same
//    place and style stands in (recordingBadge).
//  * Pause entry: a "ViceEditor" row in the pause menu (VISE register_pause_entry,
//    ABI 1.5/1.9, Photo Studio's icon cloned when the host allows). VISE adds
//    custom rows after the stock ones; the game decides the exact place, so
//    "right under Photo Studio" can't be guaranteed. Selecting it closes the
//    pause menu and opens the editor.
#pragma once
#include <cstdint>
#include <string>

namespace ve::gameui {

void init();      // script thread, once
void shutdown();  // script thread: removes the prompt and the pause row

uint32_t promptShow(const char *text); // 0 when no native prompt (the badge stands in)
bool promptPressed(uint32_t id);
void promptHide(uint32_t id);

// Bottom-right recording indicator: the running time beside the prompt, or the
// whole drawn prompt when there is no native one. Call every tick while recording.
void recordingBadge(float seconds);

// The pause row was selected since the last call (the editor should open).
bool editorRequested();

} // namespace ve::gameui
