// ViceEditor on Linux - the few parts of <windows.h> the shared sources use.
// Not Wine, and not a general replacement: see src/linux/win32.cpp for what each
// function does. Paths inside the plugin keep backslashes, as the shared code
// takes them apart by those; they are turned round where a file is touched.
#pragma once
#include <climits>
#include <cstdarg>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <strings.h>
#include <string>

typedef int BOOL;
typedef uint8_t BYTE;
typedef uint16_t WORD;
typedef uint32_t DWORD, UINT, ULONG, UINT32;
typedef int32_t LONG;
typedef int16_t SHORT;
typedef int64_t LONGLONG, INT64;
typedef uint64_t ULONGLONG, UINT64, SIZE_T;
typedef void *HANDLE, *HMODULE, *HWND, *LPVOID;
typedef const char *LPCSTR;
typedef const wchar_t *LPCWSTR;
typedef uintptr_t WPARAM;
typedef intptr_t LPARAM, LRESULT;
#define TRUE 1
#define FALSE 0
#define WINAPI
#define CALLBACK
#define APIENTRY
#define MAX_PATH 4096
#define INVALID_HANDLE_VALUE (reinterpret_cast<HANDLE>(intptr_t(-1)))
#define INFINITE 0xFFFFFFFFu
#define WAIT_OBJECT_0 0u
#define WAIT_TIMEOUT 258u
#define DLL_PROCESS_ATTACH 1
#define DLL_PROCESS_DETACH 0
#define EXCEPTION_EXECUTE_HANDLER 1

union LARGE_INTEGER { struct { DWORD LowPart; LONG HighPart; }; LONGLONG QuadPart; };
typedef LARGE_INTEGER ULARGE_INTEGER; // only ever put together from its halves
struct RECT { LONG left, top, right, bottom; };
struct POINT { LONG x, y; };
struct FILETIME { DWORD dwLowDateTime, dwHighDateTime; };
struct SYSTEMTIME { WORD wYear, wMonth, wDayOfWeek, wDay, wHour, wMinute, wSecond, wMilliseconds; };

struct _GUID { uint32_t a; uint16_t b, c; uint8_t d[8]; };
typedef _GUID GUID;
typedef int32_t HRESULT;
#define SUCCEEDED(hr) ((hr) >= 0)
#define FAILED(hr) ((hr) < 0)
#define COINIT_MULTITHREADED 0
inline HRESULT CoInitializeEx(void *, DWORD) { return 0; }
inline void CoUninitialize() {}
#pragma pack(push, 2)
struct WAVEFORMATEX { WORD wFormatTag, nChannels; DWORD nSamplesPerSec, nAvgBytesPerSec; WORD nBlockAlign, wBitsPerSample, cbSize; };
#pragma pack(pop)
#define WAVE_FORMAT_PCM 1

// ---- Time and threads
DWORD GetTickCount();
ULONGLONG GetTickCount64();
BOOL QueryPerformanceFrequency(LARGE_INTEGER *f);
BOOL QueryPerformanceCounter(LARGE_INTEGER *t);
void GetLocalTime(SYSTEMTIME *t);
void Sleep(DWORD ms);
inline int timeBeginPeriod(UINT) { return 0; }
inline int timeEndPeriod(UINT) { return 0; }
typedef DWORD (*LPTHREAD_START_ROUTINE)(LPVOID);
HANDLE CreateThread(void *, SIZE_T, LPTHREAD_START_ROUTINE fn, LPVOID arg, DWORD, DWORD *);
HANDLE CreateEventW(void *, BOOL manual, BOOL set, LPCWSTR);
BOOL SetEvent(HANDLE h);
BOOL ResetEvent(HANDLE h);
DWORD WaitForSingleObject(HANDLE h, DWORD ms);
BOOL CloseHandle(HANDLE h);
DWORD GetCurrentProcessId();
DWORD GetCurrentThreadId();
inline HANDLE GetCurrentProcess() { return reinterpret_cast<HANDLE>(intptr_t(-1)); }
BOOL ReadProcessMemory(HANDLE, const void *at, void *out, SIZE_T n, SIZE_T *got);

// ---- Files
#define GENERIC_READ 0x80000000u
#define GENERIC_WRITE 0x40000000u
#define FILE_APPEND_DATA 4u
#define FILE_SHARE_READ 1u
#define FILE_SHARE_WRITE 2u
#define FILE_SHARE_DELETE 4u
#define CREATE_ALWAYS 2u
#define OPEN_EXISTING 3u
#define OPEN_ALWAYS 4u
#define FILE_BEGIN 0u
#define FILE_CURRENT 1u
#define FILE_END 2u
#define FILE_ATTRIBUTE_DIRECTORY 0x10u
#define FILE_ATTRIBUTE_NORMAL 0x80u
#define FILE_ATTRIBUTE_TEMPORARY 0x100u
#define FILE_FLAG_DELETE_ON_CLOSE 0x04000000u
#define FILE_FLAG_SEQUENTIAL_SCAN 0x08000000u
#define INVALID_FILE_ATTRIBUTES 0xFFFFFFFFu
#define MOVEFILE_REPLACE_EXISTING 1u
HANDLE CreateFileA(LPCSTR path, DWORD access, DWORD share, void *, DWORD how, DWORD flags, HANDLE);
HANDLE CreateFileW(LPCWSTR path, DWORD access, DWORD share, void *, DWORD how, DWORD flags, HANDLE);
BOOL ReadFile(HANDLE h, void *out, DWORD n, DWORD *got, void *);
BOOL WriteFile(HANDLE h, const void *p, DWORD n, DWORD *put, void *);
BOOL SetFilePointerEx(HANDLE h, LARGE_INTEGER to, LARGE_INTEGER *at, DWORD from);
BOOL FlushFileBuffers(HANDLE h);
DWORD GetFileAttributesA(LPCSTR path);
DWORD GetFileAttributesW(LPCWSTR path);
BOOL CreateDirectoryA(LPCSTR path, void *);
BOOL DeleteFileA(LPCSTR path);
BOOL DeleteFileW(LPCWSTR path);
BOOL MoveFileExA(LPCSTR from, LPCSTR to, DWORD flags);
BOOL CopyFileA(LPCSTR from, LPCSTR to, BOOL failIfThere);
struct WIN32_FILE_ATTRIBUTE_DATA { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; };
enum GET_FILEEX_INFO_LEVELS { GetFileExInfoStandard };
BOOL GetFileAttributesExA(LPCSTR path, GET_FILEEX_INFO_LEVELS, void *out);
struct WIN32_FIND_DATAA { DWORD dwFileAttributes; FILETIME ftCreationTime, ftLastAccessTime, ftLastWriteTime; DWORD nFileSizeHigh, nFileSizeLow; char cFileName[260 * 4]; };
HANDLE FindFirstFileA(LPCSTR pattern, WIN32_FIND_DATAA *out);
BOOL FindNextFileA(HANDLE h, WIN32_FIND_DATAA *out);
BOOL FindClose(HANDLE h);
inline LONG CompareFileTime(const FILETIME *a, const FILETIME *b) {
  const uint64_t x = uint64_t(a->dwHighDateTime) << 32 | a->dwLowDateTime, y = uint64_t(b->dwHighDateTime) << 32 | b->dwLowDateTime;
  return x < y ? -1 : x > y;
}
// Deleting to the recycle bin (gio trash; kept in place when that isn't there).
struct SHFILEOPSTRUCTA { HWND hwnd; UINT wFunc; LPCSTR pFrom, pTo; WORD fFlags; BOOL fAnyOperationsAborted; void *hNameMappings; LPCSTR lpszProgressTitle; };
#define FO_DELETE 3
#define FOF_SILENT 4
#define FOF_NOCONFIRMATION 0x10
#define FOF_ALLOWUNDO 0x40
#define FOF_NOERRORUI 0x400
#define FOF_NO_UI 0x614
int SHFileOperationA(SHFILEOPSTRUCTA *op);

// ---- Settings files
DWORD GetPrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR def, char *out, DWORD size, LPCSTR file);
UINT GetPrivateProfileIntA(LPCSTR section, LPCSTR key, int def, LPCSTR file);
BOOL WritePrivateProfileStringA(LPCSTR section, LPCSTR key, LPCSTR value, LPCSTR file);

// ---- Text
#define CP_ACP 0u // UTF-8 too
#define MB_ERR_INVALID_CHARS 8u
#define CP_UTF8 65001u
int MultiByteToWideChar(UINT, DWORD, LPCSTR s, int n, wchar_t *out, int size);
int WideCharToMultiByte(UINT, DWORD, LPCWSTR s, int n, char *out, int size, LPCSTR, BOOL *);
#define LOCALE_NAME_MAX_LENGTH 85
#define LOCALE_NAME_INVARIANT L""
#define LCMAP_UPPERCASE 0x200u
#define LCMAP_LINGUISTIC_CASING 0x01000000u
#define SORT_DEFAULT 0
#define MAKELCID(lang, sort) (lang)
inline DWORD GetUserDefaultUILanguage() { return 0; }
int LCIDToLocaleName(DWORD, wchar_t *out, int size, DWORD); // the session's language, "pt-BR"
int LCMapStringEx(LPCWSTR, DWORD, LPCWSTR s, int n, wchar_t *out, int size, void *, void *, LPARAM);
void OutputDebugStringA(LPCSTR s);

// ---- This plugin's file
#define GET_MODULE_HANDLE_EX_FLAG_PIN 1u
#define GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT 2u
#define GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS 4u
BOOL GetModuleHandleExA(DWORD flags, LPCSTR address, HMODULE *out);
DWORD GetModuleFileNameA(HMODULE m, char *out, DWORD size);

// ---- The game's window (src/linux/x11.cpp)
HWND GetForegroundWindow(); // the game's when it is in front, else null
BOOL GetClientRect(HWND w, RECT *r);
DWORD GetWindowThreadProcessId(HWND w, DWORD *pid);

// ---- Keys
#define MAPVK_VK_TO_VSC 0u
inline UINT MapVirtualKeyA(UINT vk, UINT) { return vk; }
int GetKeyNameTextA(LONG code, char *out, int size);
#define WHEEL_DELTA 120
enum {
  VK_LBUTTON = 1, VK_RBUTTON, VK_CANCEL, VK_MBUTTON, VK_XBUTTON1, VK_XBUTTON2, VK_BACK = 8, VK_TAB, VK_CLEAR = 0x0C, VK_RETURN,
  VK_SHIFT = 0x10, VK_CONTROL, VK_MENU, VK_PAUSE, VK_CAPITAL, VK_ESCAPE = 0x1B, VK_SPACE = 0x20, VK_PRIOR, VK_NEXT, VK_END, VK_HOME,
  VK_LEFT, VK_UP, VK_RIGHT, VK_DOWN, VK_SELECT, VK_PRINT, VK_EXECUTE, VK_SNAPSHOT, VK_INSERT, VK_DELETE, VK_HELP,
  VK_LWIN = 0x5B, VK_RWIN, VK_APPS, VK_NUMPAD0 = 0x60, VK_NUMPAD1, VK_NUMPAD2, VK_NUMPAD3, VK_NUMPAD4, VK_NUMPAD5, VK_NUMPAD6,
  VK_NUMPAD7, VK_NUMPAD8, VK_NUMPAD9, VK_MULTIPLY, VK_ADD, VK_SEPARATOR, VK_SUBTRACT, VK_DECIMAL, VK_DIVIDE, VK_F1 = 0x70, VK_F2, VK_F3,
  VK_F4, VK_F5, VK_F6, VK_F7, VK_F8, VK_F9, VK_F10, VK_F11, VK_F12, VK_F24 = 0x87, VK_NUMLOCK = 0x90, VK_SCROLL, VK_LSHIFT = 0xA0,
  VK_RSHIFT, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU, VK_BROWSER_BACK = 0xA6, VK_VOLUME_MUTE = 0xAD, VK_LAUNCH_APP2 = 0xB7,
  VK_OEM_1 = 0xBA, VK_OEM_PLUS, VK_OEM_COMMA, VK_OEM_MINUS, VK_OEM_PERIOD, VK_OEM_2, VK_OEM_3, VK_OEM_4 = 0xDB, VK_OEM_5, VK_OEM_6,
  VK_OEM_7, VK_OEM_8, VK_OEM_102 = 0xE2
};

// ---- Microsoft's C library
#define _TRUNCATE (size_t(-1))
#define _stricmp strcasecmp
#define _strnicmp strncasecmp
#define _wcsicmp wcscasecmp
#define _wcsnicmp wcsncasecmp
#define _strdup strdup
#define _atoi64 atoll
#define _fseeki64 fseeko
#define _ftelli64 ftello
#define fscanf_s fscanf // no %s, %c or %[ where it is used
#define sscanf_s sscanf // likewise
#define YieldProcessor() __builtin_ia32_pause()
#define _ReturnAddress() __builtin_return_address(0)
namespace lnx {
std::string posix(const char *path); // backslashes the other way round
std::string posix(const wchar_t *path);
FILE *openFile(const char *path, const char *mode);
}
#define fopen(path, mode) ::lnx::openFile(path, mode)
inline int fopen_s(FILE **f, const char *path, const char *mode) { return (*f = ::lnx::openFile(path, mode)) ? 0 : 1; }
inline int sprintf_s(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
inline int sprintf_s(char *out, size_t n, const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  const int r = vsnprintf(out, n, fmt, ap);
  va_end(ap);
  return r;
}
template <size_t N> int sprintf_s(char (&out)[N], const char *fmt, ...) __attribute__((format(printf, 2, 3)));
template <size_t N> int sprintf_s(char (&out)[N], const char *fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  const int n = vsnprintf(out, N, fmt, ap);
  va_end(ap);
  return n;
}

#include <ctime>
inline int localtime_s(struct tm *out, const time_t *t) { return localtime_r(t, out) ? 0 : 1; }
