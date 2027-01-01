// ViceEditor - the program that runs the game.
#pragma once
#include <windows.h>
#include <cwchar>
#include <string>

// VODKA and Tequila are the process's own exe. Tequila's native version is a DLL
// that a small exe starts, so its imports and its calls are the DLL's.
inline HMODULE nativeRunner() { return GetModuleHandleW(L"tequila_native.dll"); }
inline HMODULE runnerModule() {
  HMODULE m = nativeRunner();
  return m ? m : GetModuleHandleW(nullptr);
}

// PengVIn / WingVIn: runs Xbox title code on guest threads with guest TLS and renders through Vulkan.
inline bool isPengvin() {
  static const bool s_yes = [] {
    wchar_t buf[MAX_PATH * 2] = L"";
    DWORD n = GetModuleFileNameW(nullptr, buf, DWORD(sizeof(buf) / sizeof(buf[0])));
    if (n && n < sizeof(buf) / sizeof(buf[0])) {
      const wchar_t *slash = wcsrchr(buf, L'\\');
      const wchar_t *exe = slash ? slash + 1 : buf;
      if (_wcsicmp(exe, L"WingVIn.exe") == 0 || _wcsicmp(exe, L"PengVIn.exe") == 0) return true;
    }
    HMODULE self = nullptr;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(&nativeRunner), &self) &&
        GetModuleFileNameW(self, buf, DWORD(sizeof(buf) / sizeof(buf[0])))) {
      if (wchar_t *slash = wcsrchr(buf, L'\\')) {
        *slash = 0;
        std::wstring dot = std::wstring(buf) + L"\\.pengvin";
        if (GetFileAttributesW(dot.c_str()) != INVALID_FILE_ATTRIBUTES) return true;
      }
    }
    return false;
  }();
  return s_yes;
}
