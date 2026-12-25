// ViceEditor - grabbing the game's finished frames (no ReShade needed).
//
// Hooks IDXGISwapChain::Present / Present1 and ID3D12CommandQueue::
// ExecuteCommandLists through their vtables (found on a throwaway device and
// swapchain). At Present the current back buffer is copied to a readback buffer, on
// the queue the swap chain presents on, and converted to 8-bit RGBA. A copy that
// stalls is left behind and tried again on another of the game's queues, which
// ExecuteCommandLists tells us. Written for ViceEditor; the approach is the usual
// one (ViceCam uses it too) but no code is taken from it.
//
// The grab happens before the call goes on to the rest of the Present chain,
// so overlays that draw in their own Present hook (VISE's ImGui overlay,
// ViceEditor's own UI) are normally not in the picture. The game's HUD is part
// of the frame: the exporter hides what it can (see exporter.h).
#pragma once
#include <cstdint>
#include <vector>

namespace ve::capture {

bool install();          // once; false when DX12/DXGI couldn't be hooked (log says why)
bool ready();            // a Present was seen and the game's queue is known

// Ask for the next presented frame. Script thread; poll done().
void request();
void cancel();           // no longer wanted (a grab already under way still finishes)
bool done();             // the requested frame arrived (or failed)
bool ok();               // ... and was captured
// The last captured frame, RGBA8, tightly packed.
const std::vector<uint8_t> &pixels();
uint32_t width();
uint32_t height();
const char *lastError();

} // namespace ve::capture
