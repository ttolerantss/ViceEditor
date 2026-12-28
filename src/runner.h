// ViceEditor - the program that runs the game.
#pragma once
#include <windows.h>

// VODKA and Tequila are the process's own exe. Tequila's native version is a DLL
// that a small exe starts, so its imports and its calls are the DLL's.
inline HMODULE nativeRunner() { return GetModuleHandleW(L"tequila_native.dll"); }
inline HMODULE runnerModule() {
  HMODULE m = nativeRunner();
  return m ? m : GetModuleHandleW(nullptr);
}
