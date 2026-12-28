// ViceEditor - hiding the game's HUD without ReShade.
//
// The game has no working HUD switch on 1.0.2.1 (HUD::_SET_HUD_ENABLED and the
// minimap override leave the minimap, wanted stars and portrait on screen).
// Its interface reaches the screen through draws whose pixel shaders are
// known: CRC32 of the bytecode 0xEFE4FFFA and 0x72F3CBB3, found with the RenoDX
// devkit (12-11) for Simple Camera's ReShade add-on (addon/hud_addon.cpp).
// Skipping those draws hides the HUD, menus and subtitles.
//
// This does the same with our own hooks, so ReShade isn't needed. VISE loads
// ViceEditor at game start, before the game makes its pipelines, so at plugin
// init we patch the D3D12 vtables (found on throwaway objects, as capture.cpp
// does for Present):
//   ID3D12Device::CreateGraphicsPipelineState, ID3D12Device2::CreatePipelineState,
//   ID3D12PipelineLibrary::LoadGraphicsPipeline / LoadPipeline
//     hash the pixel shader; remember the pipelines that draw the interface
//   ID3D12GraphicsCommandList::SetPipelineState / Reset
//     note whether this thread's list now draws the interface
//   ID3D12GraphicsCommandList::DrawInstanced / DrawIndexedInstanced
//     dropped while hiding and the list's pipeline is an interface one
// Extra shader hashes can be listed in the ini (HudShaders=0x...,0x...).
//
// Those hashes stopped matching (12-21: 34391 pipelines, none): VODKA
// translates the Xbox shaders, so its updates can change the bytecode. So the
// HUD is also found by where it draws: blended draws into the swap chain's
// image (CreateRenderTargetView maps views to resources, OMSetRenderTargets
// tells which a list draws into, the Present hook names the swap chain's
// images).
//
// What works (12-21, from VODKA's source, crates/larp-gpu/src/planes.rs): on the
// Series S profile the game presents two planes, the scene and the whole
// interface (minimap, blips, stars, menus), and VODKA lays the second over the
// first with one small shader of its own, just before Present. Its bytecode
// keeps its variable names, so that pipeline is found by them and its blended
// draw is skipped: the scene is presented alone. With one plane (Series X
// profile) the game blends the interface itself and this finds nothing.
// HudHideMode bits: 1 hashes, 2 screen-image draws, 4 VODKA's plane,
// 8 the same plane by emptying the view it is read through (default 12).
// Tequila does the same with two views a draw (128 in all), and only bit 8 finds
// it there. With frame generation on an SDR display its scene and interface can't
// be told apart, and the interface stays.
#pragma once
#include <cstdint>
#include <string>

namespace ve::hudhide {

bool install();               // plugin init; false if D3D12 couldn't be hooked (status() says why)
void setHidden(bool hide);    // skip the interface draws from the next frame on
bool hidden();
void notePresent(void *swapChain); // from the Present hook: learns the swap chain's images
std::string status();         // a line for the log: what is hooked, pipelines found, draws skipped

} // namespace ve::hudhide
