// A Direct3D 9 game that also uses DirectDraw: to ask for the video memory, for a splash screen
// before its own device, or for a surface it keeps while Direct3D 9 draws. dd2d9 makes a device
// of its own (9Ex) only for what DirectDraw shows, and the game's must create, present, reset and
// go as if it were alone. Results go to dx9mix.txt.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d9.h>

#include <initializer_list>

#include "testutil.h"

static HWND g_hwnd;

static void PumpFor(DWORD ms) {
    const DWORD start = GetTickCount();
    do {
        Pump();
        Sleep(5);
    } while (GetTickCount() - start < ms);
}

static COLORREF OnScreen(int x, int y) {
    HDC dc = GetDC(nullptr);
    const COLORREF c = GetPixel(dc, x, y) & 0xFFFFFF;
    ReleaseDC(nullptr, dc);
    return c;
}

// The game window's own picture, wherever a window manager put it.
static COLORREF InGame() {
    POINT p = {100, 100};
    ClientToScreen(g_hwnd, &p);
    return OnScreen(p.x, p.y);
}

struct Game {
    IDirect3D9* d3d = nullptr;
    IDirect3DDevice9* dev = nullptr;
    D3DPRESENT_PARAMETERS pp = {};
    HRESULT made = E_FAIL, presented = D3D_OK, state = D3D_OK, reset = E_FAIL;
    COLORREF shown = 0;
    void Make(bool full) {
        d3d = Direct3DCreate9(D3D_SDK_VERSION);
        if (!d3d) return;
        pp.Windowed = !full;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferWidth = full ? UINT(GetSystemMetrics(SM_CXSCREEN)) : 640;
        pp.BackBufferHeight = full ? UINT(GetSystemMetrics(SM_CYSCREEN)) : 480;
        pp.hDeviceWindow = g_hwnd;
        made = d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, g_hwnd, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &dev);
    }
    void Frames(D3DCOLOR c) {
        for (int i = 0; dev && i < 30; i++) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, c, 1, 0);
            if (const HRESULT hr = dev->Present(nullptr, nullptr, nullptr, nullptr); hr != D3D_OK) presented = hr;
            if (const HRESULT hr = dev->TestCooperativeLevel(); hr != D3D_OK) state = hr;
            PumpFor(5);
        }
        shown = InGame();
    }
};

enum Use { kAsked, kAskedAfter, kSplash, kKept };

static void Mix(Use use, bool full, const char* what) {
    g_hwnd = CreateTestWindow("dx9mix", "dx9mix", DefWindowProcA, LoadCursor(nullptr, IDC_ARROW), WS_POPUP | WS_VISIBLE, 0, 0, 640, 480);
    SetWindowPos(g_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE);  // (over a desktop's other windows)
    SetForegroundWindow(g_hwnd);
    PumpFor(200);
    Game game;
    if (use == kAskedAfter) game.Make(full);
    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    DWORD total = 0, avail = 0;
    HRESULT asked = E_FAIL, drawn = DD_OK;
    IDirectDrawSurface7* prim = nullptr;
    COLORREF splash = RGB(255, 0, 0);
    if (dd) {
        DDSCAPS2 caps = {};
        caps.dwCaps = DDSCAPS_VIDEOMEMORY;
        asked = dd->GetAvailableVidMem(&caps, &total, &avail);
    }
    if (dd && (use == kSplash || use == kKept)) {
        dd->SetCooperativeLevel(g_hwnd, use == kSplash ? DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN : DDSCL_NORMAL);
        if (use == kSplash) dd->SetDisplayMode(640, 480, 32, 0, 0);
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        drawn = dd->CreateSurface(&d, &prim, nullptr);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0xFF0000;
        if (prim) drawn = prim->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        const DWORD start = GetTickCount();  // (dd2d9's device takes a moment)
        do {
            PumpFor(50);
            // (Full screen: the screen's middle, a 4:3 picture having bars on a wide one.)
            splash = use == kSplash ? OnScreen(GetSystemMetrics(SM_CXSCREEN) / 2, GetSystemMetrics(SM_CYSCREEN) / 2) : InGame();
        } while (splash != RGB(255, 0, 0) && GetTickCount() - start < 5000);
    }
    if (dd && use == kSplash) {
        if (prim) prim->Release();
        prim = nullptr;
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(g_hwnd, DDSCL_NORMAL);
    }
    if (dd && use != kKept) dd->Release(), dd = nullptr;
    CHECK(SUCCEEDED(hr) && SUCCEEDED(asked) && total && SUCCEEDED(drawn) && splash == RGB(255, 0, 0),
          "%s, %s: DirectDraw 0x%08lx, video memory 0x%08lx (%lu MB), drawn 0x%08lx, on the screen 0x%06lx", what,
          full ? "full screen" : "windowed", hr, asked, total >> 20, drawn, splash);
    if (use != kAskedAfter) game.Make(full);
    game.Frames(0xFF20C040);
    const COLORREF first = game.shown;
    if (game.dev) game.reset = game.dev->Reset(&game.pp);
    game.Frames(0xFFC04020);
    const COLORREF second = game.shown;
    if (prim) prim->Release();
    if (dd) dd->Release();
    game.Frames(0xFF4020C0);
    const ULONG dev = game.dev ? game.dev->Release() : 99, d3d = game.d3d ? game.d3d->Release() : 99;
    CHECK(game.made == D3D_OK && game.presented == D3D_OK && game.state == D3D_OK && game.reset == D3D_OK && !dev && !d3d,
          "%s, %s: the game's Direct3D 9 device made 0x%08lx, presents 0x%08lx, TestCooperativeLevel 0x%08lx, Reset 0x%08lx, "
          "references left %lu and %lu", what, full ? "full screen" : "windowed", game.made, game.presented, game.state, game.reset, dev, d3d);
    if (!full)  // (GDI needn't see an exclusive device's picture)
        CHECK(first == RGB(0x20, 0xC0, 0x40) && second == RGB(0xC0, 0x40, 0x20) && game.shown == RGB(0x40, 0x20, 0xC0),
              "%s, windowed: the game's own picture on the screen, 0x%06lx, after the reset 0x%06lx, DirectDraw gone 0x%06lx", what, first,
              second, game.shown);
    DestroyWindow(g_hwnd);
    PumpFor(100);
}

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    g_out = OpenResults("dx9mix.txt", "w");
    if (!g_out) return 1;
    setvbuf(g_out, nullptr, _IONBF, 0);
    for (const bool full : {false, true}) {
        Mix(kAsked, full, "asks for the video memory first");
        Mix(kAskedAfter, full, "asks with its device made");
        Mix(kSplash, full, "a splash screen first");
        Mix(kKept, full, "a windowed primary kept");
    }
    CloseResults(g_out, g_fail);
    return g_fail != 0;
}
