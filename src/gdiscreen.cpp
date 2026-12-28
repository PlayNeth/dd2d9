// GDI fullscreen (gdifullscreen=): a game that draws with GDI alone and goes fullscreen by
// switching the display with ChangeDisplaySettings (Pajama Sam 2: 640x480, its window over all
// of it) gets a display mode of dd2d9's own instead. The switch is made with a DirectDraw object
// of dd2d9's in exclusive mode on the game's window, as a DirectDraw game's would be, and the
// game's blits to that window (compatgdi.cpp's kWindowHooks) are drawn into its primary, which
// dd2d9 shows as any primary: scaled to the screen (display=, stretch=, filter=), its focus and
// mouse handled. Without it such a game asked for a mode the screen (or Wine) refused, and
// stayed a 640x480 window in the middle of the desktop, unless the desktop itself was set to
// 640x480. Such a game loads no ddraw.dll: dd2d9 comes in with the loader (loader/winmm.cpp, a
// winmm.dll in the game's folder that passes every call on to Windows' own), which switches
// this on (gdifullscreen=auto).
#include "ddint.h"
#include "hooks.h"

#include <tlhelp32.h>

#include <atomic>
#include <string>

namespace dd2d9 {
HRESULT CreateDDraw(REFIID riid, void** out, bool initialized, const GUID* guid, bool ownUse);  // (main.cpp)
}

namespace dd2d9 {

namespace {

// The loader (or another wrapper) asked for it (auto: on then).
volatile LONG g_loaderAsked;

// The display mode of dd2d9's own, made for the game. Under g_screenLock, which is taken
// before g_displayLock and g_lock and never while holding either: making and releasing the
// DirectDraw object takes both (SetCooperativeLevel, SetDisplayMode), and its release stops
// the presenter thread, which takes g_lock. GdiFullscreenDraw only tries it (TryEnter): a
// blit from the window procedure while the mode changes (messages sent to it) goes to the
// window as it would.
CRITICAL_SECTION g_screenLock;
struct GdiScreen {
    IDirectDraw* dd = nullptr;
    DDraw* object = nullptr;  // the object behind dd (to tell it from the game's)
    IDirectDrawSurface* primary = nullptr;
    HWND hwnd = nullptr;
    DWORD w = 0, h = 0;
};
GdiScreen g_screen;
bool g_changing;  // (g_screenLock) a change under way: one made from inside it is answered at once
// The game draws with OpenGL, Glide, Direct3D 8 or later, or Vulkan: its picture isn't GDI's,
// and a mode of dd2d9's would cover it. Its display changes are left to Windows then. Told by
// the game's own modules importing one of them, or looking a function of one up
// (GetProcAddress: Quake II loads opengl32 itself) before it asks for a mode; not by the DLL
// being loaded, which Wine loads opengl32 for itself (and dd2d9 d3d9: its own module isn't the
// game's). Decided when the game first asks for a mode. Direct3D 9 and later: another wrapper
// (reAL) brings dd2d9 into games of any kind, and one of those that switches the display with
// ChangeDisplaySettings for its own fullscreen would have had dd2d9's mode over its picture.
const char* const kOtherApis[] = {"opengl32.dll", "glide.dll",  "glide2x.dll", "glide3x.dll",  "d3d8.dll",    "d3d9.dll",
                                  "d3d10.dll",    "d3d10_1.dll", "d3d11.dll",  "d3d12.dll",    "vulkan-1.dll"};
volatile LONG g_otherApi = -1;     // -1 not decided yet, 0 GDI, 1 another API (written under g_screenLock)
volatile LONG g_otherApiLookedUp;  // the game's GetProcAddress on one (GdiFullscreenProcLookup)
// Modules the game looked functions up in that are none of them (GdiFullscreenProcLookup):
// the last few, so each lookup doesn't ask Windows for all of kOtherApis' handles again.
// Racing writers only cost a slot. (A handle one of them is loaded at later, after the module
// seen there was unloaded, is missed while it is among the last few: its imports still tell.)
HMODULE g_notOtherApi[8];
volatile LONG g_notOtherApiNext;

// A module of the game's importing one of kOtherApis (its import directory, read in memory).
bool ImportsOtherApi(HMODULE m) {
    const auto* base = reinterpret_cast<const BYTE*>(m);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->OptionalHeader.NumberOfRvaAndSizes <= IMAGE_DIRECTORY_ENTRY_IMPORT)
        return false;
    const IMAGE_DATA_DIRECTORY& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return false;
    for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; d++) {
        const char* name = reinterpret_cast<const char*>(base + d->Name);
        for (const char* api : kOtherApis)
            if (lstrcmpiA(name, api) == 0) return true;
    }
    return false;
}

// One of the game's modules imports one of kOtherApis: which (its path), or empty.
std::wstring ImporterOfOtherApi() {
    // (Tool help, not K32EnumProcessModules: Vista's kernel32 has none.)
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, 0);
    if (snap == INVALID_HANDLE_VALUE) return {};
    std::wstring found;
    MODULEENTRY32W me = {};
    me.dwSize = sizeof(me);
    for (BOOL more = Module32FirstW(snap, &me); more; more = Module32NextW(snap, &me)) {
        // (Windows' modules and dd2d9's own aren't the game's.)
        if (CalledFromWindows(me.modBaseAddr) || !ImportsOtherApi(me.hModule)) continue;
        found = me.szExePath;
        break;
    }
    CloseHandle(snap);
    return found;
}

bool OtherApi() {
    if (g_otherApi >= 0) return g_otherApi == 1;
    g_otherApi = 0;
    if (g_otherApiLookedUp) {
        DD2D9_LOG("gdifullscreen: the game looked up functions of another graphics API (OpenGL, Glide, Direct3D 8 or "
                  "later, Vulkan): its display changes left to Windows");
        g_otherApi = 1;
    } else if (const std::wstring module = ImporterOfOtherApi(); !module.empty()) {
        DD2D9_LOG("gdifullscreen: %ls imports another graphics API (OpenGL, Glide, Direct3D 8 or later, Vulkan): the "
                  "game's display changes left to Windows",
                  module.c_str());
        g_otherApi = 1;
    }
    return g_otherApi == 1;
}

struct ScreenLock {
    ScreenLock() { EnterCriticalSection(&g_screenLock); }
    ~ScreenLock() { LeaveCriticalSection(&g_screenLock); }
    ScreenLock(const ScreenLock&) = delete;
    ScreenLock& operator=(const ScreenLock&) = delete;
};

bool Enabled() {
    return g_config.gdiFullscreen == kMinimizeOn || (g_config.gdiFullscreen == kMinimizeAuto && g_loaderAsked);
}

// The window the game goes fullscreen in: its active one, else the largest visible top-level
// window of this thread, else of the process.
struct FindWindowCtx {
    HWND best;
    long area;
};
BOOL CALLBACK Consider(HWND w, LPARAM p) {
    auto* c = reinterpret_cast<FindWindowCtx*>(p);
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    if (pid != GetCurrentProcessId() || !IsWindowVisible(w) || (GetWindowLongW(w, GWL_STYLE) & WS_CHILD)) return TRUE;
    RECT r;
    if (!GetWindowRect(w, &r)) return TRUE;
    const long area = long(r.right - r.left) * long(r.bottom - r.top);
    if (area > c->area) {
        c->best = w;
        c->area = area;
    }
    return TRUE;
}

HWND GameWindow() {
    if (HWND a = GetActiveWindow()) return GetAncestor(a, GA_ROOT);
    FindWindowCtx c = {nullptr, -1};
    EnumThreadWindows(GetCurrentThreadId(), Consider, reinterpret_cast<LPARAM>(&c));
    if (!c.best) EnumWindows(Consider, reinterpret_cast<LPARAM>(&c));
    return c.best;
}

// The display mode left (g_screenLock): the object released, as a game's would be, which puts
// the desktop's mode back.
// (Forgotten first: the release pumps messages, and a blit from the window procedure
// meanwhile goes to the window.)
void Leave() {
    if (!g_screen.dd) return;
    const GdiScreen was = g_screen;
    g_screen = GdiScreen{};
    DD2D9_LOG("gdifullscreen: %lux%lu left", was.w, was.h);
    if (was.primary) was.primary->Release();
    // (DirectDraw 1 leaves a mode set as it is when exclusive mode ends: put back by hand.)
    was.dd->RestoreDisplayMode();
    was.dd->SetCooperativeLevel(was.hwnd, DDSCL_NORMAL);
    was.dd->Release();
}

// A mode of w x h shown for the game in its window (g_screenLock). The primary is cleared to
// black: what the game hasn't drawn yet.
bool Enter(DWORD w, DWORD h) {
    const HWND hwnd = GameWindow();
    if (!hwnd) {
        DD2D9_LOG("gdifullscreen: %lux%lu asked for with no window of the game's: passed on", w, h);
        return false;
    }
    if (g_screen.dd && g_screen.hwnd != hwnd) Leave();
    HRESULT hr = S_OK;
    if (!g_screen.dd) {
        hr = CreateDDraw(IID_IDirectDraw, reinterpret_cast<void**>(&g_screen.dd), true, nullptr, true);
        if (SUCCEEDED(hr)) {
            g_screen.hwnd = hwnd;
            hr = g_screen.dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        }
        if (SUCCEEDED(hr)) {
            Guard l;
            g_screen.object = g_exclusiveDD;
        }
    }
    // (The colour depth: 32 bits whatever the game asked. It draws with GDI, which converts
    // its bitmaps to the primary's colours; an 8-bit mode would make GDI match them against a
    // palette no one sets.)
    // (Another size asked for while one is shown: the primary made again for it, as a game's
    // own would be after SetDisplayMode, which leaves the old one lost.)
    if (SUCCEEDED(hr) && g_screen.primary && (g_screen.w != w || g_screen.h != h)) {
        g_screen.primary->Release();
        g_screen.primary = nullptr;
    }
    if (SUCCEEDED(hr)) hr = g_screen.dd->SetDisplayMode(w, h, 32);
    if (SUCCEEDED(hr) && !g_screen.primary) {
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS;
        sd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        hr = g_screen.dd->CreateSurface(&sd, &g_screen.primary, nullptr);
    }
    if (FAILED(hr)) {
        DD2D9_LOG("gdifullscreen: %lux%lu for window %p failed: 0x%08lx", w, h, static_cast<void*>(hwnd),
                  static_cast<unsigned long>(hr));
        Leave();
        return false;
    }
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    g_screen.primary->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    g_screen.w = w;
    g_screen.h = h;
    DD2D9_LOG("gdifullscreen: the game's %lux%lu shown by dd2d9 in window %p", w, h, static_cast<void*>(hwnd));
    return true;
}

}  // namespace

void WINAPI GdiFullscreenFromLoader() {
    if (InterlockedExchange(&g_loaderAsked, 1)) return;
    DD2D9_LOG("gdifullscreen: asked for as dd2d9 loaded (by its winmm.dll, or another wrapper) (%s)",
              g_config.gdiFullscreen == kMinimizeOff ? "off: nothing done" : "the game's display changes shown by dd2d9");
}

void GdiScreenInit() {
    InitializeCriticalSection(&g_screenLock);
}

bool GdiFullscreenChange(bool hasMode, bool sized, DWORD w, DWORD h, DWORD flags, LONG* result) {
    if (!Enabled()) return false;
    const ScreenLock sl;
    // Asked again from inside a change (the game's window procedure, told of the window's
    // activation or size): answered as done, as SetCooperativeLevel ignores such a call.
    if (g_changing) {
        *result = DISP_CHANGE_SUCCESSFUL;
        return true;
    }
    struct Changing {
        Changing() { g_changing = true; }
        ~Changing() { g_changing = false; }
    } changing;
    // The desktop's mode asked for (or none: the registry's), the way back.
    DEVMODEW desk = {};
    desk.dmSize = sizeof(desk);
    const bool home = (!sized && !hasMode) || (sized && EnumDisplaySettingsW(nullptr, ENUM_REGISTRY_SETTINGS, &desk) &&
                                               w == desk.dmPelsWidth && h == desk.dmPelsHeight);
    // A DirectDraw game's own objects decide (one may well switch the display with
    // ChangeDisplaySettings and draw windowed): left to them. A mode of dd2d9's shown still
    // ends when the game asks for the desktop's back.
    bool others;
    {
        Guard l;
        others = g_ddraws.size() > (g_screen.dd ? 1u : 0u);
    }
    if (others) {
        if (home && !(flags & CDS_TEST)) Leave();
        return false;
    }
    // A change of something else than the size (the depth alone) while dd2d9's mode is shown:
    // nothing to do, as the mode is 32-bit whatever was asked (see Enter).
    if (!sized && hasMode) {
        if (!g_screen.dd) return false;
        *result = DISP_CHANGE_SUCCESSFUL;
        return true;
    }
    if (home) {
        if (!g_screen.dd) return false;  // nothing of dd2d9's to undo: as it is
        if (!(flags & CDS_TEST)) Leave();
        *result = DISP_CHANGE_SUCCESSFUL;
        return true;
    }
    if (w < 320 || h < 200 || w > 4096 || h > 4096) return false;
    if (!g_screen.dd && OtherApi()) return false;
    if (flags & CDS_TEST) {
        *result = DISP_CHANGE_SUCCESSFUL;
        return true;
    }
    if (g_screen.dd && g_screen.w == w && g_screen.h == h) {
        *result = DISP_CHANGE_SUCCESSFUL;
        return true;
    }
    if (!Enter(w, h)) return false;
    *result = DISP_CHANGE_SUCCESSFUL;
    return true;
}

void GdiFullscreenProcLookup(HMODULE m) {
    if (g_otherApiLookedUp || !m) return;  // (told already)
    for (HMODULE known : g_notOtherApi)
        if (known == m) return;
    for (const char* api : kOtherApis)
        if (GetModuleHandleA(api) == m) {
            InterlockedExchange(&g_otherApiLookedUp, 1);
            return;
        }
    g_notOtherApi[ULONG(InterlockedIncrement(&g_notOtherApiNext)) % 8] = m;
}

bool GameUsesOtherApi() {
    static std::atomic<int> uses{0};
    static std::atomic<ULONGLONG> asked{0};
    if (uses.load() || g_otherApiLookedUp) return true;
    // (A game may load its renderer later: asked again now and then.)
    const ULONGLONG now = GetTickCount64();
    if (asked.load() && now - asked.load() < 2000) return false;
    asked.store(now);
    if (ImporterOfOtherApi().empty()) return false;
    uses.store(1);
    return true;
}

bool GdiFullscreenYield(const DDraw* taker) {
    if (!g_screen.dd) return false;  // (read unlocked: the common case, no mode of dd2d9's)
    // (Only tried: a change under way on another thread finishes first, and this call fails as
    // it would with any other object in exclusive mode.)
    if (!TryEnterCriticalSection(&g_screenLock)) return false;
    bool left = false;
    if (!g_changing && g_screen.dd && g_screen.object != taker) {  // (dd2d9's own, from Enter: changing)
        DD2D9_LOG("gdifullscreen: the game uses a DirectDraw object of its own: dd2d9's mode left");
        g_changing = true;
        Leave();
        g_changing = false;
        left = true;
    }
    LeaveCriticalSection(&g_screenLock);
    return left;
}

bool GdiFullscreenDraw(HDC dc, void (*draw)(HDC, void*), void* ctx) {
    if (!g_screen.primary || !dc || GetObjectType(dc) != OBJ_DC) return false;  // (read unlocked: the common case)
    const HWND w = WindowFromDC(dc);
    if (!w) return false;
    const HWND root = GetAncestor(w, GA_ROOT);
    if (GetMapMode(dc) != MM_TEXT || GetGraphicsMode(dc) != GM_COMPATIBLE) return false;
    POINT org, view, win, client = {0, 0};
    if (!GetDCOrgEx(dc, &org) || !GetViewportOrgEx(dc, &view) || !GetWindowOrgEx(dc, &win) || !ClientToScreen(root, &client))
        return false;
    // The DC's origin from the window's client area: the mode's coordinates (the game's view
    // of its window is the mode, see input.cpp).
    const int ox = org.x - client.x, oy = org.y - client.y;
    HRGN clip = nullptr;
    if (HRGN r = CreateRectRgn(0, 0, 0, 0)) {
        if (GetClipRgn(dc, r) == 1) {
            OffsetRgn(r, ox, oy);
            clip = r;
        } else {
            DeleteObject(r);
        }
    }
    bool done = false;
    if (TryEnterCriticalSection(&g_screenLock)) {
        if (!g_changing && g_screen.primary && root == g_screen.hwnd) {
            HDC p = nullptr;
            HRESULT hr = g_screen.primary->GetDC(&p);
            if (hr == DDERR_SURFACELOST && SUCCEEDED(g_screen.primary->Restore())) {
                // Back from the background: the game is asked to paint all of it again.
                InvalidateRect(g_screen.hwnd, nullptr, FALSE);
                hr = g_screen.primary->GetDC(&p);
            }
            if (SUCCEEDED(hr)) {
                DrawAsWindowDC(p, dc, ox, oy, view, win, clip, draw, ctx);
                g_screen.primary->ReleaseDC(p);
                done = true;
                static bool logged;
                if (!logged) {
                    logged = true;
                    DD2D9_LOG("gdifullscreen: the game's blits to window %p drawn into dd2d9's primary", static_cast<void*>(w));
                }
            }
        }
        LeaveCriticalSection(&g_screenLock);
    }
    if (clip) DeleteObject(clip);
    return done;
}

}  // namespace dd2d9

extern "C" void WINAPI DD2D9_GdiFullscreen() {
    dd2d9::GdiFullscreenFromLoader();
}
