// DD2D9 test program.
//   ddtest unit     - pixel-exact checks of blits, keys, conversion, GDI, flipping, surface lifetimes
//   ddtest fs8      - exclusive 640x480x8 flip-chain animation with palette and GDI text
//   ddtest pattern  - a still test image in exclusive 640x480x8 (or "pattern <w> <h>") for comparing filters
//   ddtest overlay  - overlay surfaces laid over an exclusive-mode primary (read back from the screen)
//   ddtest win      - windowed (DDSCL_NORMAL) 32-bit desktop, blits to the primary through a clipper
//   ddtest fuzz     - random same-format blits (keys, ranges where taken, mirroring, stretching, overlap)
//                     compared with a reference implementation, for 8/16/32-bit formats
// Results are printed to ddtest.txt next to the executable.
#include "ddtest.h"

// A timer callback that keeps none of the registers it must (ESI, EDI, EBX, EBP), sets the
// direction flag and returns as cdecl (its arguments left on the stack).
extern "C" {
volatile LONG g_badTicks = 0;
void CALLBACK BadTimeProc(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
}
asm(R"(
    .text
    .globl _BadTimeProc@20
_BadTimeProc@20:
    lock incl _g_badTicks
    movl $0x10, %esi
    movl $0x11, %edi
    movl $0x12, %ebx
    movl $0x14, %ebp
    std
    ret
)");

int g_userMsgs, g_screensaverMsgs;

LPARAM g_lastMouseMove = -1;
LPARAM g_lastSize = -1;  // WM_SIZE (restored or maximized)
RECT g_lastPaint = {-1, -1, -1, -1};  // WM_PAINT's rectangle (BeginPaint, as Road Rash asks)

// A game that keeps its window the mode's size from its own window procedure: any other size
// is set back, at once, from WM_SIZE (Hydro Thunder, as its logs show it: 0 = off).
int g_keepW, g_keepH;
// What the game's window procedure reads of its screen while handling WM_SIZE (restored), and
// of the screen's width: Heroes of the Three Kingdoms 3 centres its movie by them.
RECT g_sizeClient = {-1, -1, -1, -1};
int g_sizeScreenW = -1;

// WM_ACTIVATEAPP (TRUE) heard, and whether the window was in front and not minimized then, as
// Mega Man X checks.
int g_activateTrue;
bool g_activeSeen;
LONG g_styleChanges;
int g_mouseMsgs;  // mouse messages the window got
// Every WM_ACTIVATEAPP the window got: how many, and the last one's wParam and lParam.
int g_appMsgs;
WPARAM g_appWp;
LPARAM g_appLp;
int g_powerAt = -1;  // how many WM_ACTIVATEAPP had come when WM_POWER came

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_ACTIVATEAPP && w) {
        g_activateTrue++;
        g_activeSeen = GetForegroundWindow() == h && !IsIconic(h);
    }
    if (m == WM_ACTIVATEAPP) {
        g_appMsgs++;
        g_appWp = w;
        g_appLp = l;
    }
    if (m == WM_POWER) g_powerAt = g_appMsgs;
    if (m == WM_SIZE && g_keepW && (LOWORD(l) != g_keepW || HIWORD(l) != g_keepH))
        SetWindowPos(h, nullptr, 0, 0, g_keepW, g_keepH, SWP_NOZORDER | SWP_NOACTIVATE);
    if (m == WM_USER + 1) g_userMsgs++;
    if (m == WM_STYLECHANGED) g_styleChanges++;
    if (m == WM_MOUSEMOVE) g_lastMouseMove = l;
    if (m >= WM_MOUSEFIRST && m <= WM_MOUSELAST) g_mouseMsgs++;
    if (m == WM_SIZE && (w == SIZE_RESTORED || w == SIZE_MAXIMIZED)) {
        g_lastSize = l;
        GetClientRect(h, &g_sizeClient);
        g_sizeScreenW = GetSystemMetrics(SM_CXSCREEN);
    }
    if (m == WM_SYSCOMMAND && (w & 0xFFF0) == SC_SCREENSAVE) {
        g_screensaverMsgs++;
        return 0;
    }
    if (m == WM_PAINT) {
        PAINTSTRUCT ps;
        BeginPaint(h, &ps);
        g_lastPaint = ps.rcPaint;
        EndPaint(h, &ps);
        return 0;
    }
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}

// A DLL's own function, read from its export table: Windows' real one, where the test
// compares with it (GetProcAddress hands a game dd2d9's hook for a hooked function).
void* RealExport(HMODULE m, const char* name) {
    auto* b = reinterpret_cast<BYTE*>(m);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS*>(b + reinterpret_cast<IMAGE_DOS_HEADER*>(b)->e_lfanew);
    const DWORD dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT].VirtualAddress;
    if (!dir) return nullptr;
    auto* ed = reinterpret_cast<IMAGE_EXPORT_DIRECTORY*>(b + dir);
    auto* names = reinterpret_cast<DWORD*>(b + ed->AddressOfNames);
    auto* ords = reinterpret_cast<WORD*>(b + ed->AddressOfNameOrdinals);
    auto* funcs = reinterpret_cast<DWORD*>(b + ed->AddressOfFunctions);
    for (DWORD i = 0; i < ed->NumberOfNames; i++)
        if (strcmp(reinterpret_cast<char*>(b + names[i]), name) == 0) return b + funcs[ords[i]];
    return nullptr;
}

HWND MakeWindow(DWORD style, int w, int h) {
    HWND hwnd = CreateTestWindow("ddtest", "DD2D9 test", WndProc, LoadCursor(nullptr, IDC_ARROW), style, 0, 0, w, h);
    ShowWindow(hwnd, SW_SHOW);
    UpdateWindow(hwnd);
    return hwnd;
}

// This program run again as "ddtest <mode>", a process of its own, and waited for: its exit
// code, or -1 if it couldn't be started (1 if it had to be ended after two minutes).
DWORD RunChild(const char* mode) {
    char exe[MAX_PATH], cmd[MAX_PATH + 32];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    snprintf(cmd, sizeof(cmd), "\"%s\" %s", exe, mode);
    fflush(g_out);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    DWORD code = DWORD(-1);
    if (CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 120000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return code;
}

// The modules dd2d9's hooks reach: a DLL the game loads is answered as the game is
// (hooktool.dll's reading of the machine's memory is dd2d9's ram=, as this program's own);
// the same DLL under the name of an overlay tool's hook, RTSSHooks.dll, is left alone and
// reads the machine's own.
int RunHookedModules() {
    char dll[MAX_PATH], tool[MAX_PATH];
    GetModuleFileNameA(nullptr, dll, MAX_PATH);
    strcpy(tool, dll);
    strcpy(strrchr(dll, '\\') + 1, "hooktool.dll");
    strcpy(strrchr(tool, '\\') + 1, "RTSSHooks.dll");
    using RamFn = DWORD(WINAPI*)();
    auto ram = [](const char* path) {
        DWORD mb = 0;
        if (HMODULE m = LoadLibraryA(path)) {
            if (auto fn = reinterpret_cast<RamFn>(reinterpret_cast<void*>(GetProcAddress(m, "ToolTotalRamMB")))) mb = fn();
            FreeLibrary(m);
        }
        return mb;
    };
    MEMORYSTATUS ms = {};
    ms.dwLength = sizeof(ms);
    GlobalMemoryStatus(&ms);
    const DWORD own = DWORD(ms.dwTotalPhys >> 20), asGame = ram(dll);
    const bool copied = CopyFileA(dll, tool, FALSE) != 0;
    const DWORD asTool = copied ? ram(tool) : 0;
    DeleteFileA(tool);
    // (The machine's own, by a function dd2d9 doesn't answer.)
    using InstalledFn = BOOL(WINAPI*)(ULONGLONG*);
    ULONGLONG kb = 0;
    if (auto fn = reinterpret_cast<InstalledFn>(reinterpret_cast<void*>(
            GetProcAddress(GetModuleHandleA("kernel32.dll"), "GetPhysicallyInstalledSystemMemory"))))
        fn(&kb);
    if (!asGame || !copied || !asTool || (kb >> 10) <= own) {
        fprintf(g_out, "SKIP the modules hooked: hooktool.dll isn't beside the test, or the machine has no more memory than "
                       "dd2d9's ram= (%lu MB; the machine: %lu)\n", own, DWORD(kb >> 10));
        return 0;
    }
    CHECK(asGame == own, "a DLL the game loads: answered as the game, %lu MB of memory (the game: %lu)", asGame, own);
    CHECK(asTool > own, "the same DLL as RTSSHooks.dll, an overlay tool's hook: left alone, the machine's %lu MB (the game: %lu)",
          asTool, own);
    return 0;
}

// How a process ended, in the log (log=1 and above): "ddtest endlog exit" and "ddtest endlog
// terminate", processes of their own logging to a file of their own (DD2D9_LOG), terminate a
// thread they started, then end by ExitProcess(5) or TerminateProcess(6). The log names each,
// and who called it; "the process exits" only after ExitProcess (TerminateProcess runs no
// detach). dd2d9's own, as all of its log.
DWORD WINAPI EndLogIdle(void*) {
    for (;;) Sleep(1);
}

int RunEndLogChild(bool terminate) {
    HANDLE th = CreateThread(nullptr, 0, EndLogIdle, nullptr, 0, nullptr);
    Sleep(20);
    TerminateThread(th, 0);
    WaitForSingleObject(th, 1000);
    CloseHandle(th);
    if (terminate) TerminateProcess(GetCurrentProcess(), 6);
    ExitProcess(5);
}

int RunEndLog() {
    char path[MAX_PATH], was[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    strcpy(strrchr(path, '\\') + 1, "endlog.txt");
    const bool had = GetEnvironmentVariableA("DD2D9_LOG", was, MAX_PATH) - 1 < MAX_PATH - 1;
    static char text[16384];
    auto run = [&](const char* mode) {
        DeleteFileA(path);
        SetEnvironmentVariableA("DD2D9_LOG", path);
        const DWORD code = RunChild(mode);
        SetEnvironmentVariableA("DD2D9_LOG", had ? was : nullptr);
        text[0] = 0;
        if (FILE* f = fopen(path, "rb")) {
            text[fread(text, 1, sizeof(text) - 1, f)] = 0;
            fclose(f);
        }
        DeleteFileA(path);
        return code;
    };
    DWORD code = run("endlog exit");
    const bool thread = strstr(text, "(it starts in ddtest.exe+") && strstr(text, "terminated from ddtest.exe+");
    CHECK(code == 5 && strstr(text, "ExitProcess(0x5) from ddtest.exe+") && strstr(text, "the process exits") && thread,
          "a process ended by ExitProcess(5) (exit %lu): its log names the call and its caller (%d), the end (%d), and "
          "the thread it terminated, where it starts and who ended it (%d)",
          code, strstr(text, "ExitProcess(0x5) from ddtest.exe+") != nullptr,
          strstr(text, "the process exits") != nullptr, thread);
    code = run("endlog terminate");
    CHECK(code == 6 && strstr(text, "TerminateProcess(this process, 0x6) from ddtest.exe+") &&
              !strstr(text, "the process exits"),
          "a process ended by TerminateProcess(6) (exit %lu): its log names the call and its caller (%d), and no end "
          "(%d: none runs)",
          code, strstr(text, "TerminateProcess(this process, 0x6) from ddtest.exe+") != nullptr,
          strstr(text, "the process exits") != nullptr);
    return 0;
}

// dpiaware= and mousemerge= (dd2d9's own). By default the process handles the display's
// scaling (per monitor where Windows has it), and a DirectInput mouse's buffered moves come
// merged: 64 moves of a pixel to the right, sent as a 1000 Hz mouse sends them, read through
// a buffer of 16 entries, come as one entry of 64 pixels, with no overflow. "ddtest settings",
// a process of its own run with dpiaware=off and mousemerge=off (a file named by DD2D9_INI),
// is left to Windows' scaling, and gets the moves as DirectInput has them: an entry for each
// (Wine's DirectInput already joins some of them: more than one, not 64).

MouseRead ReadMouseMoves(HWND hwnd) {
    MouseRead r;
    IDirectInputA* di = nullptr;
    IDirectInputDeviceA* dev = nullptr;
    if (FAILED(DirectInputCreateA(GetModuleHandleA(nullptr), 0x0700, &di, nullptr))) return r;
    if (SUCCEEDED(di->CreateDevice(GUID_SysMouse, &dev, nullptr))) {
        dev->SetDataFormat(&c_dfDIMouse);
        dev->SetCooperativeLevel(hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND);
        DIPROPDWORD p = {};
        p.diph.dwSize = sizeof(p);
        p.diph.dwHeaderSize = sizeof(DIPROPHEADER);
        p.diph.dwHow = DIPH_DEVICE;
        p.dwData = 16;
        dev->SetProperty(DIPROP_BUFFERSIZE, &p.diph);
        SetForegroundWindow(hwnd);
        Pump();
        dev->Acquire();
        DWORD flush = INFINITE;
        dev->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), nullptr, &flush, 0);
        for (int i = 0; i < 64; i++) {
            INPUT in = {};
            in.type = INPUT_MOUSE;
            in.mi.dx = 1;
            in.mi.dwFlags = MOUSEEVENTF_MOVE;
            SendInput(1, &in, sizeof(in));
            Sleep(1);
        }
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(20);
        }
        DIDEVICEOBJECTDATA d[16];
        DWORD n = 16;
        r.hr = dev->GetDeviceData(sizeof(DIDEVICEOBJECTDATA), d, &n, 0);
        for (DWORD i = 0; SUCCEEDED(r.hr) && i < n; i++)
            if (d[i].dwOfs == DIMOFS_X) {
                r.entries++;
                r.x += LONG(d[i].dwData);
            }
        dev->Unacquire();
        dev->Release();
    }
    di->Release();
    return r;
}

int Awareness() {  // 0 unaware, 1 the system's, 2 per monitor (-1: not known)
    HMODULE u = GetModuleHandleA("user32.dll");
    using GetCtxFn = HANDLE(WINAPI*)();
    using FromCtxFn = int(WINAPI*)(HANDLE);
    using AwareFn = BOOL(WINAPI*)();
    auto get = reinterpret_cast<GetCtxFn>(reinterpret_cast<void*>(GetProcAddress(u, "GetThreadDpiAwarenessContext")));
    auto from = reinterpret_cast<FromCtxFn>(reinterpret_cast<void*>(GetProcAddress(u, "GetAwarenessFromDpiAwarenessContext")));
    if (get && from) return from(get());
    if (auto aware = reinterpret_cast<AwareFn>(reinterpret_cast<void*>(GetProcAddress(u, "IsProcessDPIAware"))))
        return aware() ? 1 : 0;
    return -1;
}

int RunSettingsChild() {
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    const MouseRead r = ReadMouseMoves(hwnd);
    DestroyWindow(hwnd);
    return std::min(r.entries, 99) * 100 + (r.hr == DI_BUFFEROVERFLOW ? 10 : 0) + (Awareness() == 0 ? 1 : 0);
}

int RunSettings() {
    // (A display may put the pointer back as the test moves it, which DirectInput then tells too:
    // the moves' sum is how far the pointer came.)
    POINT from = {}, to = {};
    auto putBack = [&](LONG x) { return x != 64 && x == to.x - from.x; };
    const int aware = Awareness();
    const bool perMonitor = GetProcAddress(GetModuleHandleA("user32.dll"), "SetProcessDpiAwarenessContext") != nullptr;
    CHECK(aware == (perMonitor ? 2 : 1), "dpiaware=on (default): the process handles the display's scaling, %d (%d: %s)",
          aware, perMonitor ? 2 : 1, perMonitor ? "per monitor" : "the system's");
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    // (All in one entry but not 64: something else moved the pointer or took the mouse meanwhile, as
    // it does on a desktop in use. Up to three tries.)
    MouseRead r;
    for (int i = 0; i < 3; i++) {
        GetCursorPos(&from);
        r = ReadMouseMoves(hwnd);
        GetCursorPos(&to);
        if (r.hr != DI_OK || r.entries != 1 || r.x == 64) break;
    }
    DestroyWindow(hwnd);
    if (r.hr == E_FAIL || (SUCCEEDED(r.hr) && !r.entries)) {
        fprintf(g_out, "SKIP mousemerge: no DirectInput mouse, or the moves sent didn't reach it (0x%08lx)\n", r.hr);
    } else if (r.hr == DI_OK && r.entries == 1 && putBack(r.x)) {
        fprintf(g_out, "SKIP mousemerge: the display moved the pointer too: %ld in all, in one entry\n", r.x);
    } else {
        CHECK(r.hr == DI_OK && r.entries == 1 && r.x == 64,
              "mousemerge=on (default): 64 moves of a pixel through a buffer of 16 come as one entry (%d) of 64 (%ld), "
              "no overflow (0x%08lx)",
              r.entries, r.x, r.hr);
    }
    // The same through DirectInput 8.
    hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    int entries8 = 0;
    LONG x8 = 0;
    HRESULT hr8 = E_FAIL;
    for (int i = 0; i < 3; i++) {
        entries8 = 0, x8 = 0;
        GetCursorPos(&from);
        hr8 = ReadMouseMoves8(hwnd, &entries8, &x8);
        GetCursorPos(&to);
        if (hr8 != DI_OK || entries8 != 1 || x8 == 64) break;
    }
    DestroyWindow(hwnd);
    if (hr8 == E_FAIL || (SUCCEEDED(hr8) && !entries8))
        fprintf(g_out, "SKIP mousemerge: no DirectInput 8 mouse, or the moves sent didn't reach it (0x%08lx)\n", hr8);
    else if (hr8 == DI_OK && entries8 == 1 && putBack(x8))
        fprintf(g_out, "SKIP mousemerge, DirectInput 8: the display moved the pointer too: %ld in all, in one entry\n", x8);
    else
        CHECK(hr8 == DI_OK && entries8 == 1 && x8 == 64,
              "mousemerge=on (default), DirectInput 8: 64 moves of a pixel through a buffer of 16 come as one entry (%d) of 64 "
              "(%ld), no overflow (0x%08lx)",
              entries8, x8, hr8);
    char ini[MAX_PATH], was[MAX_PATH] = "";
    GetModuleFileNameA(nullptr, ini, MAX_PATH);
    strcpy(strrchr(ini, '\\') + 1, "settings.ini");
    if (FILE* f = fopen(ini, "w")) {
        fputs("[dd2d9]\ndpiaware=off\nmousemerge=off\n", f);
        fclose(f);
    }
    const bool had = GetEnvironmentVariableA("DD2D9_INI", was, MAX_PATH) - 1 < MAX_PATH - 1;
    SetEnvironmentVariableA("DD2D9_INI", ini);
    const DWORD code = RunChild("settings");
    SetEnvironmentVariableA("DD2D9_INI", had ? was : nullptr);
    DeleteFileA(ini);
    // (Without the moves reaching DirectInput, the first check skipped: nothing to compare.)
    if (!(r.hr == E_FAIL || (SUCCEEDED(r.hr) && !r.entries)))
        CHECK(code / 100 > 1 && code % 10 == 1,
              "dpiaware=off and mousemerge=off, in a process of its own (%lu): the moves as DirectInput has them, an "
              "entry for each it got (%lu, of 16 at most; overflowed %lu); the process left to Windows' scaling (%lu)",
              code, code / 100, code / 10 % 10, code % 10);
    else
        CHECK(code % 10 == 1, "dpiaware=off, in a process of its own: the process left to Windows' scaling (%lu)", code % 10);
    return 0;
}

// Under Wine, the test's window just minimized: whether another program's window has got the focus, as
// a window manager gives it to the next one (the foreground window is the desktop's then; with no other
// window it stays the test's). The game is deactivated for real there, and comes back when the window
// manager says so: checks that send the activation themselves, and read what comes of it at once, can't
// hold.
bool OtherTookFocus() {
    for (int i = 0; i < 25; i++) {
        if (GetForegroundWindow() == GetDesktopWindow()) return true;
        Pump();
        Sleep(20);
    }
    return false;
}

// The game's window back in front after a focus loss, as the user brings it back: minimized,
// restored (from its taskbar button) and activated, which ddraw.dll then tells the game (it
// posts WM_ACTIVATEAPP(TRUE): one sent to a minimized window it holds back, as measured on
// XP); otherwise told it's active, as Windows would.
void BringBack(HWND h) {
    if (IsIconic(h)) {
        ShowWindow(h, SW_RESTORE);
        SetForegroundWindow(h);
    } else {
        SendMessageA(h, WM_ACTIVATEAPP, TRUE, 0);
    }
    Pump();
}

IDirectDrawSurface7* MakeSurface(IDirectDraw7* dd, int w, int h, DWORD bpp, DWORD r, DWORD g, DWORD b) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    d.dwWidth = w;
    d.dwHeight = h;
    d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    // (8 bits without masks: palettized.)
    d.ddpfPixelFormat.dwFlags = DDPF_RGB | (bpp == 8 && !r ? DDPF_PALETTEINDEXED8 : 0);
    d.ddpfPixelFormat.dwRGBBitCount = bpp;
    d.ddpfPixelFormat.dwRBitMask = r;
    d.ddpfPixelFormat.dwGBitMask = g;
    d.ddpfPixelFormat.dwBBitMask = b;
    IDirectDrawSurface7* s = nullptr;
    HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
    CHECK(SUCCEEDED(hr), "CreateSurface %dx%d %lubpp -> 0x%08lx", w, h, bpp, hr);
    return s;
}

IDirectDrawSurface7* Make32(IDirectDraw7* dd, int w, int h) { return MakeSurface(dd, w, h, 32, 0xFF0000, 0xFF00, 0xFF); }

void Put32(IDirectDrawSurface7* s, const DWORD* px, int n) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    memcpy(d.lpSurface, px, n * 4);
    s->Unlock(nullptr);
}

bool Expect32(IDirectDrawSurface7* s, const DWORD* px, int n, const char* what) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    s->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    bool ok = memcmp(d.lpSurface, px, n * 4) == 0;
    char got[160] = "";
    for (int i = 0; i < n && i < 8; i++)
        sprintf(got + strlen(got), "%08lx ", static_cast<DWORD*>(d.lpSurface)[i]);
    s->Unlock(nullptr);
    CHECK(ok, "%s (got %s)", what, got);
    return ok;
}

HRESULT WINAPI CountModes(LPDDSURFACEDESC2, LPVOID ctx) {
    ++*static_cast<int*>(ctx);
    return DDENUMRET_OK;
}


BOOL WINAPI CollectDevice(GUID* guid, LPSTR, LPSTR name, LPVOID ctx, HMONITOR monitor) {
    EnumEntry e = {};
    e.hasGuid = guid != nullptr;
    if (guid) e.guid = *guid;
    lstrcpynA(e.name, name ? name : "", sizeof(e.name));
    e.monitor = monitor;
    static_cast<std::vector<EnumEntry>*>(ctx)->push_back(e);
    return TRUE;
}

// Notes in *seen (a DWORD of bits) each processor it finds itself on over 40 ms, yielding
// between looks.
DWORD WINAPI SeesProcessors(void* seen) {
    using NumberFn = DWORD(WINAPI*)();
    const auto number =
        reinterpret_cast<NumberFn>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("kernel32"), "GetCurrentProcessorNumber")));
    const DWORD t0 = GetTickCount();
    while (number && GetTickCount() - t0 < 40) {
        *static_cast<DWORD*>(seen) |= 1u << (number() & 31);
        Sleep(0);
    }
    return 0;
}

// A thread that waits on the event given (one never set: for ever).
DWORD WINAPI WaitsForEver(void* h) { return WaitForSingleObject(h, 0xFFFFFFFF); }

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int) {
    g_out = OpenResults("ddtest.txt", "a");
    fprintf(g_out, "== ddtest %s\n", cmd);
    int r = 0;
    if (strstr(cmd, "desktop8")) r = RunDesktop8();
    else if (strstr(cmd, "pattern")) {
        int w = 640, h = 480;
        sscanf(strstr(cmd, "pattern") + 7, "%d %d", &w, &h);
        r = RunPattern(w, h);
    }
    else if (strstr(cmd, "fs8")) {
        // "fs8" runs at 640x480; "fs8 <w> <h>" uses another mode (a test display may only offer its own size)
        int w = 640, h = 480;
        sscanf(strstr(cmd, "fs8") + 3, "%d %d", &w, &h);
        r = RunFullscreen8(w, h);
    }
    else if (strstr(cmd, "mesh")) r = RunMesh() | RunDrawnLights() | RunAskedLights();
    else if (strstr(cmd, "texops")) r = RunTexOps() | RunDrawnPixels() | RunAskedTextures();
    else if (strstr(cmd, "gpu2d")) r = RunGpu2d();
    else if (strstr(cmd, "modes")) r = RunModes(cmd);
    else if (strstr(cmd, "scale")) r = RunScale(cmd);
    else if (strstr(cmd, "mouse")) r = RunMouse() | RunNoWindowChanges();
    else if (strstr(cmd, "audit")) r = RunAudit(strstr(cmd, "borderless") != nullptr);
    else if (strstr(cmd, "overlay"))
        r = RunOverlay() | RunOverlayWindowed() | RunOverlayRanges() | RunOverlayAlpha() | RunOverlayBob() | RunVideoPorts() |
            RunColorControls() | RunDeviceWindow();
    else if (strstr(cmd, "win")) r = RunWindowed();
    else if (strstr(cmd, "fuzz")) r = RunFuzz();
    else if (strstr(cmd, "calibrator")) r = RunCalibrator();
    else if (strstr(cmd, "leave")) r = RunLeave(strstr(cmd, "after") != nullptr);
    else if (strstr(cmd, "endlog")) r = RunEndLogChild(strstr(cmd, "terminate") != nullptr);
    else if (strstr(cmd, "settings")) r = RunSettingsChild();
    else
        r = RunUnit() | RunExecute() | RunTargetGone() | RunLargeTarget() | RunPalTarget() |
            RunComputeSphereVisibility() | RunDrawnPrimary(8) |
            RunDrawnPrimary(32) | RunFormats() | RunYuvSurfaces() | RunNewWindows() | RunWindowsDrawn() | RunOwnDc() | RunKeyRanges() | RunLifetime() |
            RunCoopModes() | RunHookedModules() | RunEndLog() | RunSettings() | RunActivation() | RunPrintScreen() |
            RunScreenPalette() | RunGamma() | RunMeasured();
    if (strstr(cmd, "leave") || strstr(cmd, "endlog") || strstr(cmd, "settings")) {
        fprintf(g_out, "== child: %d failure(s)\n", g_fail);  // (another ddtest's, which writes the last line)
        fclose(g_out);
    } else
        CloseResults(g_out, g_fail);
    return r | (g_fail ? 2 : 0);
}
