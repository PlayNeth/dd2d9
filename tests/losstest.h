// What losstest's files share (losstest.cpp; losstest_soak.cpp): dfshim.dll's calls, and a
// game's DirectDraw and Direct3D 7.
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include <cstdio>
#include <cstring>

#include "testutil_dd.h"

// "losstest soak [seconds [case]]" (losstest_soak.cpp).
int RunSoak(const char* arguments);

// dfshim.dll's (tests/dfshim.cpp).
struct Counts {
    LONG devicesMade, resets, resetsRefused, resetsFailed, waitMs, devicesRefused, devicesEx;
};
inline void(WINAPI* g_shimLose)(int);
inline bool g_ex;  // d3d9ex=on: the shim's losses are devices hung, and what they ask for is a new one
inline void Lose(int stage) {
    // (A 9Ex device is hung from the first on: at the second it is, or will be, made anew.)
    static int last;
    const bool done = g_ex && stage == 2 && last == 1;
    last = stage;
    if (done) return;
    g_shimLose(stage);
}
inline void(WINAPI* g_counts)(void*);
inline void(WINAPI* g_gone)(int);
inline LONG(WINAPI* g_live)();

inline bool Shim() {
    const HMODULE m = GetModuleHandleA("d3d9.dll");
    if (!m) return false;
    g_shimLose = reinterpret_cast<void(WINAPI*)(int)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimLose")));
    g_counts = reinterpret_cast<void(WINAPI*)(void*)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimCounts")));
    g_gone = reinterpret_cast<void(WINAPI*)(int)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimGone")));
    g_live = reinterpret_cast<LONG(WINAPI*)()>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimLive")));
    char ex[8];
    GetPrivateProfileStringA("dd2d9", "d3d9ex", "on", ex, sizeof(ex), ".\\dd2d9.ini");
    g_ex = !strcmp(ex, "on");
    return g_shimLose && g_counts && g_gone && g_live;
}

inline Counts Count() {
    Counts c = {};
    g_counts(&c);
    return c;
}

// A lost device came back once, as it should: reset, or a 9Ex one made anew.
inline bool BackOnce(const Counts& c) {
    return c.resetsRefused == 0 && c.resetsFailed == 0 && c.resets == (g_ex ? 0 : 1) && c.devicesMade == (g_ex ? 1 : 0);
}

inline HWND MakeWindow() {
    const HWND h = CreateTestWindow("losstest", "losstest", PlainWndProc, nullptr, WS_POPUP | WS_VISIBLE, 0, 0, 640, 480);
    SetForegroundWindow(h);
    Pump();
    return h;
}

// A game's DirectDraw and Direct3D 7: an exclusive 32-bit mode, a flip chain to draw into
// with a Z buffer, a HAL device (or none: `d3d` false, a game that only blits).
struct Game {
    HWND hwnd = nullptr;
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr, *z = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    int w = 640, h = 480;

    HRESULT Open(HWND window, int width, int height, bool with3d) {
        hwnd = window;
        HRESULT hr = dd ? DD_OK : DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
        if (FAILED(hr)) return hr;
        hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_FPUSETUP | DDSCL_MULTITHREADED);
        if (FAILED(hr)) return hr;
        return Mode(width, height, with3d, nullptr);
    }
    // The mode set and everything made for it (what was there released first). `afterMode`
    // runs between the two, where a mode change loses the device on Windows.
    HRESULT Mode(int width, int height, bool with3d, void (*afterMode)()) {
        CloseSurfaces();
        w = width;
        h = height;
        HRESULT hr = dd->SetDisplayMode(DWORD(w), DWORD(h), 32, 0, 0);
        if (FAILED(hr)) return hr;
        if (afterMode) afterMode();
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | (with3d ? DDSCAPS_3DDEVICE : 0);
        d.dwBackBufferCount = 1;
        hr = dd->CreateSurface(&d, &front, nullptr);
        if (FAILED(hr)) return hr;
        DDSCAPS2 caps = {};
        caps.dwCaps = DDSCAPS_BACKBUFFER;
        hr = front->GetAttachedSurface(&caps, &back);
        if (FAILED(hr) || !with3d) return hr;
        DDSURFACEDESC2 zd = {};
        zd.dwSize = sizeof(zd);
        zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_VIDEOMEMORY;
        zd.dwWidth = DWORD(w);
        zd.dwHeight = DWORD(h);
        zd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        zd.ddpfPixelFormat.dwFlags = DDPF_ZBUFFER;
        zd.ddpfPixelFormat.dwZBufferBitDepth = 16;
        zd.ddpfPixelFormat.dwZBitMask = 0xFFFF;
        hr = dd->CreateSurface(&zd, &z, nullptr);
        if (FAILED(hr)) return hr;
        hr = back->AddAttachedSurface(z);
        if (FAILED(hr)) return hr;
        hr = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        if (FAILED(hr)) return hr;
        hr = d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev);
        if (FAILED(hr)) return hr;
        D3DVIEWPORT7 vp = {0, 0, DWORD(w), DWORD(h), 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_TRUE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        return hr;
    }
    void CloseSurfaces() {
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (z) z->Release();
        if (back) back->Release();
        if (front) front->Release();
        dev = nullptr;
        d3d = nullptr;
        z = back = front = nullptr;
    }
    void Close() {
        CloseSurfaces();
        if (dd) {
            dd->RestoreDisplayMode();
            dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            dd->Release();
        }
        dd = nullptr;
    }

    // A frame: the target cleared to `clear`, a triangle of `color` over its middle, and what
    // the middle of the back buffer then holds; flipped. Lost surfaces are restored first, as
    // a game does. 0xDEAD0000 | error bits where a call failed.
    DWORD Frame(DWORD clear, DWORD color, DWORD flip = DDFLIP_WAIT) {
        if (front->IsLost() == DDERR_SURFACELOST) dd->RestoreAllSurfaces();
        DWORD seen = 0xDEAD0000;
        if (dev) {
            dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, clear, 1.0f, 0);
            if (SUCCEEDED(dev->BeginScene())) {
                const float cx = w * 0.5f, cy = h * 0.5f;
                Vertex v[3] = {{cx - 100, cy + 80, 0.5f, 1.0f, color},
                               {cx, cy - 100, 0.5f, 1.0f, color},
                               {cx + 100, cy + 80, 0.5f, 1.0f, color}};
                dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE, v, 3, 0);
                dev->EndScene();
            }
        } else {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = clear;
            back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
            RECT r = {w / 2 - 50, h / 2 - 50, w / 2 + 50, h / 2 + 50};
            fx.dwFillColor = color;
            back->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        }
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (SUCCEEDED(back->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            seen = *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + (h / 2) * l.lPitch + (w / 2) * 4) & 0xFFFFFF;
            back->Unlock(nullptr);
        }
        front->Flip(nullptr, flip);
        return seen;
    }
};

static const DWORD kColors[] = {0x00FF0000, 0x0000FF00, 0x000000FF, 0x00FFFF00, 0x00FF00FF, 0x0000FFFF};

// Frames drawn until one shows its triangle's colour (each of another colour): how many it
// took, or -1 after `most`. *ms: how long.
inline int FramesUntilGood(Game& g, int most, DWORD* ms) {
    const DWORD start = GetTickCount();
    for (int i = 0; i < most; i++) {
        Pump();
        const DWORD color = kColors[i % 6];
        if (g.Frame(0x00202020, color) == color) {
            *ms = GetTickCount() - start;
            return i + 1;
        }
    }
    *ms = GetTickCount() - start;
    return -1;
}

// A 9Ex device goes on drawing here while it hangs (only its Present says so): frames until
// the new one is made.
inline void AwaitNewDevice(Game& g) {
    for (int i = 0; g_ex && i < 240 && !Count().devicesMade; i++) {
        Pump();
        g.Frame(0x00202020, kColors[i % 6]);
    }
}
