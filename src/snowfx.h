#pragma once

// Snowfall FX (ported from gta6master-vodka's snow, MIT): rendered snow — soft flakes and a white
// cover on streets, roofs and cars — drawn into the game's own Direct3D 12 frame by snowfx_render.
// This file feeds the renderer the camera and the indoors state; weather.cpp decides when it's on
// and how much falls and lies.
namespace snowfx {

bool available();                 // the natives and d3d12.dll are there
bool enabled();                   // the menu's Snowfall FX
bool setEnabled(bool on);         // any thread; false when it can't be had
void setAmounts(float falling, float ground);  // 0..1 each; called every frame by weather::tick
void tick(double now);            // script thread, every frame (world::tick -> weather::tick)
void shutdown();                  // DLL_PROCESS_DETACH: the game's D3D12 code back (no natives)

} // namespace snowfx
