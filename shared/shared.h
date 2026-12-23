// What dd2d9 and gl2d9 have in common, neither DirectDraw's nor Glide's: the settings files, the
// log, the crash log, cpus=, dpiaware=, the clock. This folder is the same in both repositories
// (see README.md here); each project's own code uses it through `using namespace shared`.
// SHARED_NAME, from meson.build: the project's name, "dd2d9" or "gl2d9". "The wrapper" in these
// files is either.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace shared {

// ---------------------------------------------------------------- system.cpp
// Paths are handled as UTF-16 throughout: the ANSI APIs mangle folder names with characters
// outside the current code page (accents, CJK, ...).
constexpr size_t kPathMax = 32768;
std::wstring ModulePath(HMODULE m);
std::wstring DirOf(const std::wstring& path);  // with its last slash
std::wstring BaseName(const std::wstring& path);
std::wstring Env(const wchar_t* name);
std::wstring FromUtf8(const std::string& s);
std::string Utf8(const std::wstring& w);
// Windows' own DLL of that name, loaded by its path in the system folder. Null: not there.
HMODULE LoadSystemDll(const wchar_t* name);
// Running under Wine (ntdll's wine_get_version), asked once.
bool OnWine();
_TEB* CurrentTeb();  // NtCurrentTeb without the compiler's warning
// A function of a module's (which may be null), null if it has none of that name.
template <class Fn>
Fn Proc(HMODULE m, const char* name) {
    return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, name))) : nullptr;
}

// ---------------------------------------------------------------- settings.cpp
extern std::wstring g_dllPath;                 // where this DLL was loaded from
extern std::vector<std::wstring> g_iniLoaded;  // settings files that were read
extern std::vector<std::wstring> g_iniErrors;  // unknown keys, bad values: for the log
std::string Lower(std::string s);
std::string Trim(const std::string& s);
bool ParseBool(const std::string& v, int* out);  // on, off and their other spellings (in lower case)
// Every key of the files that applies to this game, in order (later ones override): the key in
// lower case, its value as written, and "file:line" for SettingIgnored.
using ApplySetting = void (*)(const std::string& key, const std::string& value, const std::wstring& where);
void ReadSettings(HMODULE self, ApplySetting apply);
void SettingIgnored(const std::wstring& where, const std::string& key, const std::string& value);
void LogSettingFromEnv(int* level, std::wstring* file);  // <NAME>_LOG over log= and logfile=

// ---------------------------------------------------------------- logfile.cpp
// Opens the log (level 1 or 2; file: logfile=, empty for <name>.log beside the game) and writes
// `title`, the process, the DLL and the settings files. False: no log. Once, in DllMain.
bool OpenLog(int level, const std::wstring& file, const char* title);
bool LogIsOpen();
void Log(int level, const char* fmt, ...) __attribute__((format(printf, 2, 3)));
void LogRaw(const char* line);  // for a crash with no stack left: no lock, no formatting
void LogFlush(bool processExit);
extern int g_logLevel;  // read at every log and trace site: inline
inline int LogLevel() { return g_logLevel; }
#define SHARED_LOG(...)                                               \
    do {                                                              \
        if (::shared::LogLevel() >= 1) ::shared::Log(1, __VA_ARGS__); \
    } while (0)
#define SHARED_TRACE(...)                                             \
    do {                                                              \
        if (::shared::LogLevel() >= 2) ::shared::Log(2, __VA_ARGS__); \
    } while (0)

// ---------------------------------------------------------------- crashlog.cpp
void CrashLoggerInstall();
void CrashLoggerRemove();  // before the DLL is unloaded (FreeLibrary)
// "module+0xoffset" for an address in a module (else the address).
void DescribeAddress(const void* addr, char* out, size_t size);
void LogStack(const void* from);  // the modules found on a stack from an address in it
void LogCaller(const char* call, const void* from, const void* frame);  // "<call> from module+0x1234", and that
std::vector<HMODULE> LoadedModules();
bool Readable(const void* p, size_t n);
const IMAGE_NT_HEADERS* NtHeaders(const BYTE* base, bool check);

// ---------------------------------------------------------------- threads.cpp
struct Processors {
    DWORD_PTR mask;     // those chosen
    DWORD_PTR process;  // all the process may run on
    int count;          // of `mask`'s
};
bool ChooseProcessors(int wanted, Processors* out);
// The process's threads on `mask`'s processors, but the sound's, Direct3D's and the wrapper's own;
// a thread starting (DllMain's DLL_THREAD_ATTACH), likewise; and every one on `mask`'s again.
void PinThreads(DWORD_PTR mask);
void PinThisThread(DWORD_PTR mask);
void UnpinThreads(DWORD_PTR mask);

// ---------------------------------------------------------------- dpi.cpp
// MakeDpiAware: dpiaware=, once, as the DLL is loaded, before the game makes a window (after
// OpenLog: logged). WindowDpi: the scaling of the window's monitor, 96 where Windows scales the
// process. AdjustWindowRectForDpi: a window's frame for a client area at a DPI.
void MakeDpiAware(bool wanted);
UINT WindowDpi(HWND h);
void AdjustWindowRectForDpi(RECT* r, DWORD style, bool menu, DWORD exStyle, UINT dpi);

// ---------------------------------------------------------------- clock.cpp
// QueryPerformanceCounter now, and how many of it make a second (asked for once), through the
// DLL's own imports. Any thread, no lock taken.
int64_t QpcNow();
int64_t QpcFreq();
void SleepUntilQpc(int64_t target);
void LimitFrame(int perSecond);  // fpslimit=: waits until the next frame is due (0: not at all)
// Windows' desktop compositor: whether it shows the frames (asked each time, a change logged;
// never under Wine), and its clock.
bool CompositorOn();
bool CompositorClock(int64_t* vblank, int64_t* period);

}  // namespace shared
