// losstest: what Wine alone doesn't put dd2d9 through, and what a game's threads do to it.
//
//   losstest loss      lost Direct3D 9 devices. Needs dfshim.dll beside it as d3d9.dll (with
//                      d3d9=game in dd2d9.ini and Wine's d3d9=n,b): it loses the devices when
//                      told to and refuses a Reset on any thread but the device's own, as
//                      Windows does (tests/dfshim.cpp). The cases are the games' ways with
//                      their threads: everything on the thread that draws; DirectDraw and the
//                      device set up on a thread that never draws (Need for Speed III); that
//                      thread changing the display mode later; a game that only blits; and,
//                      with 9Ex, no device to be had for a while (a driver restarting).
//   losstest threads   several threads at DirectDraw at once (each with surfaces of its own,
//                      filling, locking, blitting into parts of the back buffer) while
//                      another draws with Direct3D and flips; and the same with the device
//                      lost twice on the way (with dfshim.dll).
//   losstest threads3d Direct3D from two threads: a device for each (the second on a render
//                      target of its own); the game's one device from two threads in turn
//                      (a state one sets drawn with by the other); textures made and filled
//                      on one thread while the other draws with them. Then each again with
//                      the device lost twice on the way (with dfshim.dll).
//   losstest stall     a game that flips without vsync, on a Direct3D 9 whose presents wait for
//                      the refresh all the same (dfshim.dll with DFSHIM=fifo): its frames
//                      don't wait for them.
//   losstest cpus N    cpus=N in dd2d9.ini (0: all): the processors the program is told of,
//                      where its own threads really run, and that the threads of Direct3D,
//                      of the sound and of dd2d9 itself are left on every processor.
//
// Results in losstest.txt (PASS, FAIL and SKIP lines); tools/runtests.sh runs all three.
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <tlhelp32.h>
#include <ddraw.h>
#include <d3d.h>
#include <mmsystem.h>
#include <dsound.h>

#include <initializer_list>
#include <cstdio>
#include <cstring>

#include "testutil_dd.h"

namespace {

// dfshim.dll's (tests/dfshim.cpp).
struct Counts {
    LONG devicesMade, resets, resetsRefused, resetsFailed, waitMs, devicesRefused, devicesEx;
};
void(WINAPI* g_shimLose)(int);
bool g_ex;  // d3d9ex=on: the shim's losses are devices hung, and what they ask for is a new one
void Lose(int stage) {
    // (A 9Ex device is hung from the first on: at the second it is, or will be, made anew.)
    static int last;
    const bool done = g_ex && stage == 2 && last == 1;
    last = stage;
    if (done) return;
    g_shimLose(stage);
}
void(WINAPI* g_counts)(void*);
void(WINAPI* g_gone)(int);

bool Shim() {
    const HMODULE m = GetModuleHandleA("d3d9.dll");
    if (!m) return false;
    g_shimLose = reinterpret_cast<void(WINAPI*)(int)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimLose")));
    g_counts = reinterpret_cast<void(WINAPI*)(void*)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimCounts")));
    g_gone = reinterpret_cast<void(WINAPI*)(int)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimGone")));
    char ex[8];
    GetPrivateProfileStringA("dd2d9", "d3d9ex", "on", ex, sizeof(ex), ".\\dd2d9.ini");
    g_ex = !strcmp(ex, "on");
    return g_shimLose && g_counts && g_gone;
}

Counts Count() {
    Counts c = {};
    g_counts(&c);
    return c;
}

// A lost device came back once, as it should: reset, or a 9Ex one made anew.
bool BackOnce(const Counts& c) {
    return c.resetsRefused == 0 && c.resetsFailed == 0 && c.resets == (g_ex ? 0 : 1) && c.devicesMade == (g_ex ? 1 : 0);
}

HWND MakeWindow() {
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

const DWORD kColors[] = {0x00FF0000, 0x0000FF00, 0x000000FF, 0x00FFFF00, 0x00FF00FF, 0x0000FFFF};

// Frames drawn until one shows its triangle's colour (each of another colour): how many it
// took, or -1 after `most`. *ms: how long.
int FramesUntilGood(Game& g, int most, DWORD* ms) {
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
void AwaitNewDevice(Game& g) {
    for (int i = 0; g_ex && i < 240 && !Count().devicesMade; i++) {
        Pump();
        g.Frame(0x00202020, kColors[i % 6]);
    }
}

// The device lost for 5 frames, then ready for its reset: frames until the picture is right
// again, and what Direct3D 9 was asked for meanwhile.
struct Loss {
    int frames;
    DWORD ms;
    Counts c;
};
Loss LoseAndRecover(Game& g) {
    Loss r = {};
    Lose(0);
    Lose(1);
    for (int i = 0; i < 5; i++) {
        Pump();
        g.Frame(0x00202020, kColors[i % 6]);
    }
    Lose(2);
    AwaitNewDevice(g);
    r.frames = FramesUntilGood(g, 240, &r.ms);
    r.c = Count();
    return r;
}

// ---- losstest loss

Game g_setup;
HANDLE g_setupDone, g_setupGo, g_setupQuit;
HRESULT g_setupResult;
bool g_setup3d;
void LoseBeforeSurfaces() {
    Lose(0);
    Lose(2);
}
// The setup thread: DirectDraw and the device made, then parked; woken, it changes the mode
// (the device lost by it, as on Windows) and makes everything again.
DWORD WINAPI SetupThread(void* window) {
    g_setupResult = g_setup.Open(static_cast<HWND>(window), 640, 480, g_setup3d);
    SetEvent(g_setupDone);
    const HANDLE both[2] = {g_setupGo, g_setupQuit};
    while (WaitForMultipleObjects(2, both, FALSE, INFINITE) == WAIT_OBJECT_0) {
        g_setupResult = g_setup.Mode(800, 600, g_setup3d, LoseBeforeSurfaces);
        SetEvent(g_setupDone);
    }
    return 0;
}

int RunLoss() {
    // (The drawing thread's own DirectDraw first, which loads the Direct3D 9 dd2d9 uses.)
    HWND hwnd = MakeWindow();
    {
        Game g;
        HRESULT hr = g.Open(hwnd, 640, 480, true);
        DWORD ms = 0;
        const int first = SUCCEEDED(hr) ? FramesUntilGood(g, 60, &ms) : -1;
        CHECK(SUCCEEDED(hr) && first > 0, "a game on one thread: opened (0x%08lx), its triangle read back at frame %d", hr, first);
        if (!Shim()) {
            fprintf(g_out, "SKIP lost devices: dfshim.dll isn't the d3d9.dll in use (beside the program as d3d9.dll, d3d9=game)\n");
            g.Close();
            DestroyWindow(hwnd);
            return g_fail;
        }
        if (first > 0) {
            for (int i = 0; i < 20; i++) g.Frame(0x00202020, kColors[i % 6]);
            // Everything on the thread that draws: whichever thread made the Direct3D 9 device
            // (this one or dd2d9's presenter) resets it; nobody is refused and no device is made.
            for (int n = 1; n <= 2; n++) {
                const Loss l = LoseAndRecover(g);
                CHECK(l.frames > 0 && BackOnce(l.c),
                      "a game on one thread, loss %d: the picture back after %d frames (%lu ms); %ld reset(s), %ld refused on "
                      "another thread, %ld failed, %ld device(s) made anew (1 reset, nothing else; 9Ex: 1 made anew)",
                      n, l.frames, l.ms, l.c.resets, l.c.resetsRefused, l.c.resetsFailed, l.c.devicesMade);
                for (int i = 0; i < 20; i++) g.Frame(0x00202020, kColors[i % 6]);
            }
            // The device hung and the adapter gone for 3 s, in which no device can be made, 9Ex
            // or not. dd2d9 tries again every 2 s: a new object, 9Ex first, finds it once back.
            if (g_ex) {
                Lose(0);
                g_gone(1);
                Lose(1);
                for (const DWORD start = GetTickCount(); GetTickCount() - start < 3000;) {
                    Pump();
                    g.Frame(0x00202020, kColors[0]);
                    Sleep(10);
                }
                const Counts gone = Count();
                g_gone(0);
                const DWORD start = GetTickCount();
                while (!Count().devicesMade && GetTickCount() - start < 10000) {
                    Pump();
                    g.Frame(0x00202020, kColors[0]);
                    Sleep(10);
                }
                const int frames = FramesUntilGood(g, 240, &ms);
                const Counts c = Count();
                CHECK(gone.devicesRefused > 0 && !gone.devicesMade && frames > 0 && c.devicesMade == 1 && c.devicesEx == 1,
                      "the adapter gone for 3 s: %ld device(s) refused and %ld made meanwhile (some, none); then %ld made anew, %ld "
                      "of them 9Ex (1, 1), the picture back after %d frames",
                      gone.devicesRefused, gone.devicesMade, c.devicesMade, c.devicesEx, frames);
            }
        }
        g.Close();
        DestroyWindow(hwnd);
    }

    // Set up on a thread that never draws, drawn on this one (Need for Speed III).
    hwnd = MakeWindow();
    g_setupDone = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_setupGo = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_setupQuit = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    g_setup3d = true;
    DWORD id;
    HANDLE t = CreateThread(nullptr, 0, SetupThread, hwnd, 0, &id);
    while (MsgWaitForMultipleObjects(1, &g_setupDone, FALSE, 20000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) Pump();
    CHECK(SUCCEEDED(g_setupResult), "set up on a thread of its own: 0x%08lx", g_setupResult);
    if (SUCCEEDED(g_setupResult)) {
        // Lost at once, before a frame is drawn (a mode change's loss comes that soon): the
        // thread that made the device isn't one that draws, so nobody waits for it.
        Lose(0);
        Lose(2);
        DWORD ms = 0;
        AwaitNewDevice(g_setup);
        int frames = FramesUntilGood(g_setup, 240, &ms);
        Counts c = Count();
        CHECK(frames > 0 && c.resetsRefused == 0 && c.resetsFailed == 0 && c.resets + c.devicesMade == 1 && c.waitMs >= 0 && c.waitMs < 150,
              "set up on a thread that never draws, lost at the start: the picture after %d frames (%lu ms); %ld reset(s), %ld "
              "refused, %ld failed, %ld device(s) made anew (one of the two, once); %ld ms from the device asking for its reset "
              "to that (under 150: the setup thread isn't waited for)",
              frames, ms, c.resets, c.resetsRefused, c.resetsFailed, c.devicesMade, c.waitMs);
        for (int i = 0; i < 20; i++) g_setup.Frame(0x00202020, kColors[i % 6]);
        // Lost again while both threads live: reset by the thread that has it now.
        Loss l = LoseAndRecover(g_setup);
        CHECK(l.frames > 0 && BackOnce(l.c),
              "set up on a thread that never draws, lost later: the picture after %d frames (%lu ms); %ld reset(s), %ld refused, %ld "
              "failed, %ld device(s) made anew (1 reset, nothing else; 9Ex: 1 made anew)",
              l.frames, l.ms, l.c.resets, l.c.resetsRefused, l.c.resetsFailed, l.c.devicesMade);
        for (int i = 0; i < 20; i++) g_setup.Frame(0x00202020, kColors[i % 6]);
        // The setup thread changes the resolution, this one waiting (the game's options
        // screen): the device is lost by the mode change, and the setup thread, which finds
        // it so as it makes its surfaces, leaves the reset to the thread that has it.
        SetEvent(g_setupGo);
        while (MsgWaitForMultipleObjects(1, &g_setupDone, FALSE, 20000, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) Pump();
        if (SUCCEEDED(g_setupResult)) AwaitNewDevice(g_setup);
        frames = SUCCEEDED(g_setupResult) ? FramesUntilGood(g_setup, 240, &ms) : -1;
        c = Count();
        // (Windows takes longer over it than the thread that made the device is waited for: made anew then.)
        CHECK(SUCCEEDED(g_setupResult) && frames > 0 && c.resetsRefused == 0 && c.resetsFailed == 0 && c.resets + c.devicesMade == 1,
              "the setup thread changes the mode to 800x600 (0x%08lx): the picture after %d frames (%lu ms); %ld reset(s), %ld "
              "refused, %ld failed, %ld device(s) made anew (one of the two, once)",
              g_setupResult, frames, ms, c.resets, c.resetsRefused, c.resetsFailed, c.devicesMade);
    }
    SetEvent(g_setupQuit);
    WaitForSingleObject(t, 5000);
    CloseHandle(t);
    g_setup.Close();
    DestroyWindow(hwnd);

    // A game that only blits and flips: the device is the presenter's to reset, or (its thread was
    // the first to want one, for the flip chain's buffers) the game's, and made anew.
    hwnd = MakeWindow();
    {
        Game g;
        const HRESULT hr = g.Open(hwnd, 640, 480, false);
        DWORD ms = 0;
        const int first = SUCCEEDED(hr) ? FramesUntilGood(g, 60, &ms) : -1;
        CHECK(first > 0, "a game that only blits: opened (0x%08lx), its square read back at frame %d", hr, first);
        if (first > 0) {
            for (int i = 0; i < 20; i++) g.Frame(0x00202020, kColors[i % 6]);
            Lose(0);
            Lose(1);
            for (int i = 0; i < 5; i++) g.Frame(0x00202020, kColors[i % 6]);
            Lose(2);
            // (The blits never ask for the device: frames go on until the presenter has reset it.)
            Counts c = {};
            int frames = 0;
            for (; frames < 240 && !(c.resets + c.devicesMade); frames++) {
                Pump();
                g.Frame(0x00202020, kColors[frames % 6]);
                c = Count();
            }
            for (int i = 0; i < 10; i++) g.Frame(0x00202020, kColors[i % 6]);
            c = Count();
            CHECK(c.resetsRefused == 0 && c.resetsFailed == 0 && c.resets + c.devicesMade == 1 && !(g_ex && c.resets),
                  "a game that only blits, its device lost: after %d frames %ld reset(s), %ld refused, %ld failed, %ld device(s) "
                  "made anew (one of the two, once; 9Ex: made anew)",
                  frames, c.resets, c.resetsRefused, c.resetsFailed, c.devicesMade);
        }
        g.Close();
    }
    DestroyWindow(hwnd);
    return g_fail;
}

// ---- losstest threads

struct Worker {
    Game* g;
    int index;
    volatile LONG stop;
    LONG rounds, wrong, busy, failed;
    HRESULT lastError;
};

// A worker: surfaces of its own made and released, filled, locked and checked, and blitted
// into its own quarter of a shared surface, which is locked and checked too. (The shared
// surface answers DDERR_SURFACEBUSY while another thread has it locked, as DirectDraw's does:
// counted apart, and the round's values aren't looked at.)
IDirectDrawSurface7* g_shared;

DWORD WINAPI WorkerThread(void* param) {
    Worker* k = static_cast<Worker*>(param);
    IDirectDraw7* dd = k->g->dd;
    const RECT mine = {k->index * 64, 0, k->index * 64 + 64, 64};
    while (!k->stop) {
        const DWORD color = (0x00010101u * DWORD(k->rounds % 250 + 1)) ^ (0x00400000u >> (k->index * 8 % 24));
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | (k->rounds & 1 ? DDSCAPS_SYSTEMMEMORY : DDSCAPS_VIDEOMEMORY);
        d.dwWidth = d.dwHeight = 64;
        IDirectDrawSurface7* s = nullptr;
        HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
        if (FAILED(hr) || !s) {
            k->failed++;
            k->lastError = hr;
            continue;
        }
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = color;
        hr = s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (SUCCEEDED(hr) && SUCCEEDED(hr = s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
            const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + 31 * l.lPitch);
            if ((row[0] & 0xFFFFFF) != color || (row[63] & 0xFFFFFF) != color) k->wrong++;
            s->Unlock(nullptr);
        }
        RECT all = {0, 0, 64, 64}, r = mine;
        if (SUCCEEDED(hr)) hr = g_shared->Blt(&r, s, &all, DDBLT_WAIT, nullptr);
        if (SUCCEEDED(hr) && SUCCEEDED(hr = g_shared->Lock(&r, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + 31 * l.lPitch);
            if ((row[0] & 0xFFFFFF) != color || (row[63] & 0xFFFFFF) != color) k->wrong++;
            g_shared->Unlock(&r);
        }
        if (hr == DDERR_SURFACEBUSY) {
            k->busy++;
        } else if (FAILED(hr)) {
            k->failed++;
            k->lastError = hr;
        }
        s->Release();
        k->rounds++;
    }
    return 0;
}

// `losses`: the device lost that many times on the way (needs the shim).
void Threads(int losses) {
    HWND hwnd = MakeWindow();
    Game g;
    HRESULT hr = g.Open(hwnd, 640, 480, true);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = 256;
    d.dwHeight = 64;
    if (SUCCEEDED(hr)) hr = g.dd->CreateSurface(&d, &g_shared, nullptr);
    if (FAILED(hr)) {
        CHECK(false, "threads: the game opened (0x%08lx)", hr);
        g.Close();
        DestroyWindow(hwnd);
        return;
    }
    Worker workers[4] = {};
    HANDLE threads[4];
    for (int i = 0; i < 4; i++) {
        workers[i].g = &g;
        workers[i].index = i;
        DWORD id;
        threads[i] = CreateThread(nullptr, 0, WorkerThread, &workers[i], 0, &id);
    }
    if (losses) Lose(0);
    // This thread draws and flips for 3 seconds, the sprites' surface blitted into the frame
    // too; the last 30 frames must each show their triangle.
    const DWORD start = GetTickCount();
    int frames = 0, lost = 0, goodAtEnd = 0;
    DWORD last[30] = {};
    while (GetTickCount() - start < 3000) {
        Pump();
        const DWORD at = GetTickCount() - start;
        if (lost < losses && at > DWORD(700 + lost * 900)) {
            Lose(1);
            for (int i = 0; i < 3; i++) g.Frame(0x00202020, kColors[i % 6]);
            Lose(2);
            lost++;
        }
        RECT src = {0, 0, 256, 64};
        g.back->BltFast(8, 8, g_shared, &src, DDBLTFAST_WAIT);
        const DWORD color = kColors[frames % 6];
        last[frames % 30] = g.Frame(0x00202020, color) == color;
        frames++;
    }
    for (DWORD ok : last) goodAtEnd += int(ok);
    // (On one processor Windows' time slices give this thread fewer than 30 in the 3 seconds.)
    const int lastFrames = frames < 30 ? frames : 30;
    for (Worker& k : workers) InterlockedExchange(&k.stop, 1);
    const DWORD ended = WaitForMultipleObjects(4, threads, TRUE, 10000);
    LONG rounds = 0, wrong = 0, busy = 0, failed = 0;
    HRESULT error = 0;
    for (int i = 0; i < 4; i++) {
        rounds += workers[i].rounds;
        wrong += workers[i].wrong;
        busy += workers[i].busy;
        failed += workers[i].failed;
        if (workers[i].lastError) error = workers[i].lastError;
        CloseHandle(threads[i]);
    }
    const bool everyoneWorked = workers[0].rounds > 10 && workers[1].rounds > 10 && workers[2].rounds > 10 && workers[3].rounds > 10;
    if (losses) {
        const Counts c = Count();
        // (While the device is lost a video-memory surface may refuse a call, as a lost
        // surface does on Windows: counted, not wrong. What is read must be right.)
        CHECK(ended == WAIT_OBJECT_0 && wrong == 0 && everyoneWorked && frames >= 10 && goodAtEnd >= lastFrames - 5 && c.resetsRefused == 0 && c.resetsFailed == 0,
              "4 threads at DirectDraw, one drawing and flipping, the device lost %d times: they ended (0x%lx) after %ld rounds "
              "(%ld, %ld, %ld, %ld), %ld values read wrong, %ld calls found the shared surface busy, %ld failed (last 0x%08lx); %d "
              "frames, %d of the last 30 right; "
              "%ld reset(s), %ld refused, %ld failed, %ld device(s) made anew",
              lost, ended, rounds, workers[0].rounds, workers[1].rounds, workers[2].rounds, workers[3].rounds, wrong, busy, failed, error,
              frames, goodAtEnd, c.resets, c.resetsRefused, c.resetsFailed, c.devicesMade);
    } else {
        CHECK(ended == WAIT_OBJECT_0 && wrong == 0 && failed == 0 && everyoneWorked && frames >= 10 && goodAtEnd == lastFrames,
              "4 threads at DirectDraw, one drawing and flipping: they ended (0x%lx) after %ld rounds (%ld, %ld, %ld, %ld), %ld "
              "values read wrong, %ld calls found the shared surface busy, %ld failed (last 0x%08lx); %d frames, %d of the last 30 "
              "right",
              ended, rounds, workers[0].rounds, workers[1].rounds, workers[2].rounds, workers[3].rounds, wrong, busy, failed, error,
              frames, goodAtEnd);
    }
    g_shared->Release();
    g_shared = nullptr;
    g.Close();
    DestroyWindow(hwnd);
}

int RunThreads() {
    Threads(0);
    if (Shim()) Threads(2);
    else fprintf(g_out, "SKIP threads with the device lost: dfshim.dll isn't the d3d9.dll in use\n");
    return g_fail;
}

// ---- losstest stall

// Frames of a cleared target, a triangle and a Lock, flipped with DDFLIP_NOVSYNC for `ms`:
// how many.
int RunFrames(Game& g, DWORD ms) {
    int n = 0;
    for (const DWORD start = GetTickCount(); GetTickCount() - start < ms; n++) {
        Pump();
        g.Frame(0x00202020, kColors[n % 6], DDFLIP_NOVSYNC);
    }
    return n;
}

int RunStall() {
    void(WINAPI * queued)(LONG*, LONG*) = nullptr;
    HWND hwnd = MakeWindow();
    Game g;
    const HRESULT hr = g.Open(hwnd, 640, 480, true);
    if (const HMODULE m = GetModuleHandleA("d3d9.dll"))
        queued = reinterpret_cast<void(WINAPI*)(LONG*, LONG*)>(reinterpret_cast<void*>(GetProcAddress(m, "DfshimQueued")));
    if (FAILED(hr) || !queued) {
        CHECK(false, "stall: the game opened (0x%08lx), dfshim.dll %s", hr, queued ? "in use" : "isn't the d3d9.dll in use");
        g.Close();
        DestroyWindow(hwnd);
        return g_fail;
    }
    RunFrames(g, 2000);  // (dd2d9 notices that the game flips without vsync, and that presents wait)
    LONG presents = 0, ms = 0;
    const auto missed = reinterpret_cast<LONG(WINAPI*)()>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("d3d9.dll"), "DfshimMissed")));
    queued(&presents, &ms);
    missed();
    const int frames = RunFrames(g, 3000);
    queued(&presents, &ms);
    const LONG again = missed();
    // (Each present waits inside the lock the game's Direct3D calls take: two a refresh waited
    // half of one each, about half of the time in all.)
    // (Under Wine: Windows' compositor paces dd2d9 on its own clock, and has no such queue.)
    const bool wine = GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != nullptr;
    CHECK((ms < 300 || !wine) && presents > 90,
          "flips without vsync, presents that queue for a 60 Hz refresh: %d frames in 3 s, %ld presents, which waited %ld ms in "
          "all (under 300); %ld refreshes without a new frame",
          frames, presents, ms, again);
    // A 2D game that fills the GPU's queue with frames few of which are shown (as wrapbench's
    // 2d-fill): the ones shown don't wait behind all of them (about 15 in 3 s when they did, on
    // a software Direct3D 9; about 100 when not).
    g.Close();
    Game flat;
    const HRESULT hf = flat.Open(hwnd, 640, 480, false);
    int fills = 0;
    queued(&presents, &ms);
    for (const DWORD start = GetTickCount(); SUCCEEDED(hf) && GetTickCount() - start < 3000; fills++) {
        Pump();
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        flat.back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        for (int i = 0; i < 500; i++) {
            RECT r = {(i * 37 + fills) % 570, (i * 53) % 410, 0, 0};
            r.right = r.left + 64, r.bottom = r.top + 64;
            fx.dwFillColor = DWORD(i * 0x1357);
            flat.back->Blt(&r, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        }
        flat.front->Flip(nullptr, DDFLIP_NOVSYNC);
    }
    queued(&presents, &ms);
    CHECK(presents >= 40, "frames of 501 fills flipped without vsync: %d in 3 s, %ld shown (at least 40)", fills, presents);
    flat.Close();
    // A windowed game: a Direct3D frame drawn off the screen, Blt to the primary through a
    // clipper. DirectDraw doesn't hold it to the refresh.
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7 *primary = nullptr, *target = nullptr;
    IDirectDrawClipper* clip = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    HWND window = CreateWindowExA(0, "static", "losstest", WS_POPUP | WS_VISIBLE, 40, 40, 320, 240, nullptr, nullptr, nullptr, nullptr);
    HRESULT hw = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (SUCCEEDED(hw)) hw = dd->SetCooperativeLevel(window, DDSCL_NORMAL);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    if (SUCCEEDED(hw)) hw = dd->CreateSurface(&d, &primary, nullptr);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = 320, d.dwHeight = 240;
    if (SUCCEEDED(hw)) hw = dd->CreateSurface(&d, &target, nullptr);
    if (SUCCEEDED(hw)) hw = dd->CreateClipper(0, &clip, nullptr);
    if (SUCCEEDED(hw)) hw = clip->SetHWnd(0, window);
    if (SUCCEEDED(hw)) hw = primary->SetClipper(clip);
    if (SUCCEEDED(hw)) hw = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hw)) hw = d3d->CreateDevice(IID_IDirect3DHALDevice, target, &dev);
    int drawn = 0;
    const auto run = [&](DWORD ms) {
        for (const DWORD start = GetTickCount(); SUCCEEDED(hw) && GetTickCount() - start < ms; drawn++) {
            Pump();
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000 | DWORD(drawn * 0x010307), 1.0f, 0);
            RECT to = {40, 40, 360, 280};
            hw = primary->Blt(&to, target, nullptr, DDBLT_WAIT, nullptr);
        }
    };
    run(1000);
    drawn = 0;
    queued(&presents, &ms);
    run(3000);
    queued(&presents, &ms);
    CHECK(SUCCEEDED(hw) && presents >= 90 && (ms < 300 || !wine),
          "a windowed game's Direct3D frames, Blt to the primary (0x%08lx): %d in 3 s, %ld shown, which waited %ld ms in all "
          "(under 300)",
          hw, drawn, presents, ms);
    for (IUnknown* u : {static_cast<IUnknown*>(dev), static_cast<IUnknown*>(d3d), static_cast<IUnknown*>(target),
                        static_cast<IUnknown*>(primary), static_cast<IUnknown*>(clip), static_cast<IUnknown*>(dd)})
        if (u) u->Release();
    if (window) DestroyWindow(window);
    DestroyWindow(hwnd);
    return g_fail;
}

// ---- losstest threads3d

// Checks made from here on count (0: all of them). With the device lost on the way, what is
// drawn and read while it is lost isn't the picture: the checks start once it is back.
volatile DWORD g_countFrom;
bool Counted() { return !g_countFrom || LONG(GetTickCount() - g_countFrom) >= 0; }

struct TVertex {
    float x, y, z, rhw;
    DWORD color;
    float u, v;
};

// A triangle of `color` around (cx, cy), `r` pixels to each side (its texture's middle at its own).
void Triangle(IDirect3DDevice7* dev, float cx, float cy, float r, DWORD color) {
    if (FAILED(dev->BeginScene())) return;
    TVertex v[3] = {{cx - r, cy + r, 0.5f, 1.0f, color, 0.25f, 0.75f},
                    {cx, cy - r, 0.5f, 1.0f, color, 0.5f, 0.25f},
                    {cx + r, cy + r, 0.5f, 1.0f, color, 0.75f, 0.75f}};
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZRHW | D3DFVF_DIFFUSE | D3DFVF_TEX1, v, 3, 0);
    dev->EndScene();
}

// The pixel at (x, y) of a 32-bit surface (its 24 bits of colour), or 0xDEAD0000 | error bits.
DWORD Pixel(IDirectDrawSurface7* s, int x, int y) {
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    const HRESULT hr = s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr);
    if (FAILED(hr)) return 0xDEAD0000 | (DWORD(hr) & 0xFFFF);
    const DWORD c = *reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + y * l.lPitch + x * 4) & 0xFFFFFF;
    s->Unlock(nullptr);
    return c;
}

struct Tally {
    LONG rounds, right, wrong;
    DWORD got, wanted;  // (the last wrong one)
    void Note(DWORD seen, DWORD want) {
        rounds++;
        if (!Counted()) return;
        if (seen == want) {
            right++;
        } else {
            wrong++;
            got = seen;
            wanted = want;
        }
    }
};

struct Other {
    Game* g;
    volatile LONG stop;
    Tally tally;
    HRESULT setup;
    // In turn (one device, two threads):
    HANDLE go, done;
    volatile LONG job;  // 1: set the texture factor to `color`; 2: draw with the one set, and look
    volatile LONG color;
    // Textures handed over:
    IDirectDrawSurface7* volatile ready;
    LONG made;
};

// A device of its own on a render target of its own, drawn into and read back, over and over.
DWORD WINAPI OwnDeviceThread(void* param) {
    Other* o = static_cast<Other*>(param);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    d.dwWidth = d.dwHeight = 256;
    IDirectDrawSurface7* target = nullptr;
    IDirect3DDevice7* dev = nullptr;
    o->setup = o->g->dd->CreateSurface(&d, &target, nullptr);
    if (SUCCEEDED(o->setup)) o->setup = o->g->d3d->CreateDevice(IID_IDirect3DHALDevice, target, &dev);
    if (SUCCEEDED(o->setup)) {
        D3DVIEWPORT7 vp = {0, 0, 256, 256, 0.0f, 1.0f};
        dev->SetViewport(&vp);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, D3DZB_FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        while (!o->stop) {
            if (target->IsLost() == DDERR_SURFACELOST) target->Restore();
            const DWORD color = kColors[o->tally.rounds % 6], around = color ^ 0x00FFFFFF;
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, around, 1.0f, 0);
            Triangle(dev, 128, 128, 60, color);
            const DWORD middle = Pixel(target, 128, 140), corner = Pixel(target, 4, 4);
            o->tally.Note(middle == color && corner == around ? color : middle == color ? corner : middle, color);
            if (!Counted()) Sleep(1);  // (the device may be lost: not a loop of calls that fail at once)
        }
    }
    if (dev) dev->Release();
    if (target) target->Release();
    return 0;
}

// The game's one device from a second thread, when told to: the texture factor set for the
// main thread's next triangle, or a small triangle of its own drawn with the factor the
// main thread set (into the target's corner, between the main thread's frames).
DWORD WINAPI InTurnThread(void* param) {
    Other* o = static_cast<Other*>(param);
    for (;;) {
        WaitForSingleObject(o->go, INFINITE);
        if (o->stop) break;
        IDirect3DDevice7* dev = o->g->dev;
        if (o->job == 1) {
            dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, DWORD(o->color));
        } else {
            D3DRECT corner = {0, 0, 64, 64};
            dev->Clear(1, &corner, D3DCLEAR_TARGET, 0, 1.0f, 0);
            Triangle(dev, 32, 32, 20, 0x00123456);  // (its own colour isn't the factor's: not what shows)
            o->tally.Note(Pixel(o->g->back, 32, 40), DWORD(o->color) & 0xFFFFFF);
        }
        SetEvent(o->done);
    }
    return 0;
}

// Textures made, filled and handed to the drawing thread, one after another, and one more
// locked and filled again all the while.
DWORD WINAPI TextureThread(void* param) {
    Other* o = static_cast<Other*>(param);
    const auto make = [o]() -> IDirectDrawSurface7* {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE;
        d.ddsCaps.dwCaps2 = DDSCAPS2_TEXTUREMANAGE;
        d.dwWidth = d.dwHeight = 64;
        SetFormat(&d.ddpfPixelFormat, 32);
        IDirectDrawSurface7* t = nullptr;
        o->setup = o->g->dd->CreateSurface(&d, &t, nullptr);
        return t;
    };
    const auto fill = [](IDirectDrawSurface7* t, DWORD color) {
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (FAILED(t->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return false;
        for (int y = 0; y < 64; y++) {
            DWORD* row = reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch);
            for (int x = 0; x < 64; x++) row[x] = color;
        }
        t->Unlock(nullptr);
        return true;
    };
    IDirectDrawSurface7* scratch = make();
    while (!o->stop && scratch) {
        if (IDirectDrawSurface7* t = make()) {
            if (fill(t, kColors[o->made % 6])) {
                o->made++;
                // (One the drawing thread didn't take is let go here.)
                t = static_cast<IDirectDrawSurface7*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&o->ready), t));
            }
            if (t) t->Release();
        }
        fill(scratch, 0x00777777 + DWORD(o->made));
        Sleep(1);
    }
    if (scratch) scratch->Release();
    return 0;
}

// `how`: 0 a device for each thread, 1 one device from two threads in turn, 2 textures from
// another thread. `losses`: the devices lost that many times on the way (needs the shim).
void Threads3d(int how, int losses) {
    static const char* const kNames[] = {"a Direct3D device for each of two threads", "one Direct3D device from two threads in turn",
                                         "textures made and filled on one thread, drawn with on another"};
    HWND hwnd = MakeWindow();
    Game g;
    const HRESULT hr = g.Open(hwnd, 640, 480, true);
    if (FAILED(hr)) {
        CHECK(false, "%s: the game opened (0x%08lx)", kNames[how], hr);
        g.Close();
        DestroyWindow(hwnd);
        return;
    }
    Other o = {};
    o.g = &g;
    o.go = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    o.done = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    static const LPTHREAD_START_ROUTINE kThreads[] = {OwnDeviceThread, InTurnThread, TextureThread};
    DWORD id;
    const HANDLE thread = CreateThread(nullptr, 0, kThreads[how], &o, 0, &id);
    // The game's device: its colour from the texture factor (1) or the texture (2).
    if (how) {
        g.dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
        g.dev->SetTextureStageState(0, D3DTSS_COLORARG1, how == 1 ? D3DTA_TFACTOR : D3DTA_TEXTURE);
        g.dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
        g.dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
        g.dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
        g.dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
    }
    const DWORD start = GetTickCount(), length = losses ? 3600 : 2500;
    g_countFrom = losses ? start + 2500 : 0;
    if (losses) Lose(0);
    Tally mine = {};
    IDirectDrawSurface7* texture = nullptr;
    int lost = 0, frames = 0;
    bool hung = false;
    while (GetTickCount() - start < length && !hung) {
        Pump();
        if (lost < losses && GetTickCount() - start > DWORD(700 + lost * 900)) {
            Lose(1);
            for (int i = 0; i < 3; i++) g.Frame(0x00202020, kColors[i % 6]);
            Lose(2);
            lost++;
        }
        if (g.front->IsLost() == DDERR_SURFACELOST) g.dd->RestoreAllSurfaces();
        const DWORD color = kColors[frames % 6];
        if (how == 0) {
            mine.Note(g.Frame(0x00202020, color), color);
        } else if (how == 1) {
            // Even frames: the other thread sets the factor, this one draws with it. Odd ones:
            // this one sets it, the other draws.
            const bool otherSets = !(frames & 1);
            o.color = LONG(color);
            o.job = otherSets ? 1 : 2;
            if (otherSets) {
                SetEvent(o.go);
                hung = WaitForSingleObject(o.done, 5000) != WAIT_OBJECT_0;
                g.dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00202020, 1.0f, 0);
                Triangle(g.dev, 320, 240, 100, 0x00654321);
                mine.Note(Pixel(g.back, 320, 260), color);
            } else {
                g.dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00202020, 1.0f, 0);
                g.dev->SetRenderState(D3DRENDERSTATE_TEXTUREFACTOR, color);
                SetEvent(o.go);
                hung = WaitForSingleObject(o.done, 5000) != WAIT_OBJECT_0;
            }
            g.front->Flip(nullptr, DDFLIP_WAIT);
        } else {
            if (auto* fresh = static_cast<IDirectDrawSurface7*>(InterlockedExchangePointer(reinterpret_cast<void* volatile*>(&o.ready), nullptr))) {
                g.dev->SetTexture(0, nullptr);
                if (texture) texture->Release();
                texture = fresh;
            }
            if (texture) {
                // (What the texture holds, as its own lock shows it, is what the triangle must show.)
                const DWORD texel = Pixel(texture, 32, 32);
                g.dev->SetTexture(0, texture);
                g.dev->Clear(0, nullptr, D3DCLEAR_TARGET | D3DCLEAR_ZBUFFER, 0x00202020, 1.0f, 0);
                Triangle(g.dev, 320, 240, 100, 0x00654321);
                const DWORD seen = Pixel(g.back, 320, 260);
                bool known = false;
                for (DWORD k : kColors) known |= texel == k;
                mine.Note(known ? seen : texel, known ? texel : 0x00FACADE);
            }
            g.front->Flip(nullptr, DDFLIP_WAIT);
        }
        frames++;
    }
    InterlockedExchange(&o.stop, 1);
    SetEvent(o.go);
    const DWORD ended = WaitForSingleObject(thread, 10000);
    CloseHandle(thread);
    g.dev->SetTexture(0, nullptr);
    if (texture) texture->Release();
    if (o.ready) o.ready->Release();
    const Counts c = losses ? Count() : Counts{};
    // (Textures: the other thread checks nothing itself; what it made is in `made`.)
    const bool otherWorked = how == 2 ? o.made > 5 : o.tally.right > 5;
    CHECK(SUCCEEDED(o.setup) && !hung && ended == WAIT_OBJECT_0 && mine.wrong == 0 && o.tally.wrong == 0 && mine.right > 2 && otherWorked &&
              c.resetsRefused == 0 && c.resetsFailed == 0,
          "%s%s: %d frames; this thread %ld right, %ld wrong (last 0x%06lx for 0x%06lx); the other %ld rounds, %ld right, %ld wrong (last "
          "0x%06lx for 0x%06lx), %ld textures handed over; set up 0x%08lx, %s, ended 0x%lx; %ld reset(s), %ld refused, %ld failed, %ld "
          "device(s) made anew",
          kNames[how], losses ? ", the device lost twice on the way" : "", frames, mine.right, mine.wrong, mine.got, mine.wanted, o.tally.rounds,
          o.tally.right, o.tally.wrong, o.tally.got, o.tally.wanted, o.made, o.setup, hung ? "HUNG" : "no wait over 5 s", ended, c.resets,
          c.resetsRefused, c.resetsFailed, c.devicesMade);
    CloseHandle(o.go);
    CloseHandle(o.done);
    g_countFrom = 0;
    g.Close();
    DestroyWindow(hwnd);
}

int RunThreads3d() {
    for (int how = 0; how < 3; how++) Threads3d(how, 0);
    if (Shim()) {
        for (int how = 0; how < 3; how++) Threads3d(how, 2);
    } else {
        fprintf(g_out, "SKIP Direct3D from two threads with the device lost: dfshim.dll isn't the d3d9.dll in use\n");
    }
    return g_fail;
}

// ---- losstest cpus N

// A thread's real affinity and where it starts, asked of ntdll (dd2d9 translates what
// kernel32 tells the game).
using NtQueryInformationThreadFn = LONG(NTAPI*)(HANDLE, int infoClass, void* info, ULONG size, ULONG* returned);
NtQueryInformationThreadFn g_query;
struct ThreadBasic {  // THREAD_BASIC_INFORMATION (32-bit)
    LONG exitStatus;
    void* teb;
    HANDLE process, thread;
    ULONG_PTR affinity;
    LONG priority, basePriority;
};

int Bits(DWORD_PTR m) {
    int n = 0;
    for (; m; m &= m - 1) n++;
    return n;
}

DWORD WINAPI Parked(void* event) {
    WaitForSingleObject(static_cast<HANDLE>(event), INFINITE);
    return 0;
}

int RunCpus(int cpus) {
    g_query = reinterpret_cast<NtQueryInformationThreadFn>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQueryInformationThread")));
    // A game with a device and a presenter, and a thread of its own.
    HWND hwnd = MakeWindow();
    Game g;
    const HRESULT hr = g.Open(hwnd, 640, 480, true);
    DWORD ms = 0;
    const int first = SUCCEEDED(hr) ? FramesUntilGood(g, 60, &ms) : -1;
    for (int i = 0; i < 30 && first > 0; i++) g.Frame(0x00202020, kColors[i % 6]);
    // Sound, for its threads (where the machine has a sound device): a looping DirectSound buffer.
    IUnknown* sound = nullptr;
    IDirectSoundBuffer* buffer = nullptr;
    if (const HMODULE ds = LoadLibraryA("dsound.dll")) {
        using CreateFn = HRESULT(WINAPI*)(const GUID*, IDirectSound**, IUnknown*);
        const auto create = reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(ds, "DirectSoundCreate")));
        IDirectSound* s = nullptr;
        if (create && SUCCEEDED(create(nullptr, &s, nullptr)) && s) {
            sound = s;
            s->SetCooperativeLevel(hwnd, DSSCL_PRIORITY);
            WAVEFORMATEX f = {WAVE_FORMAT_PCM, 2, 22050, 22050 * 4, 4, 16, 0};
            DSBUFFERDESC bd = {};
            bd.dwSize = sizeof(bd);
            bd.dwFlags = DSBCAPS_GLOBALFOCUS;
            bd.dwBufferBytes = 22050 * 4;
            bd.lpwfxFormat = &f;
            if (SUCCEEDED(s->CreateSoundBuffer(&bd, &buffer, nullptr)) && buffer) buffer->Play(0, 0, DSBPLAY_LOOPING);
        }
    }
    const HANDLE park = CreateEventA(nullptr, TRUE, FALSE, nullptr);
    DWORD ownId = 0;
    const HANDLE own = CreateThread(nullptr, 0, Parked, park, 0, &ownId);
    Sleep(300);

    // What the machine has, asked past dd2d9: the system's processors.
    ThreadBasic self = {};
    ULONG_PTR systemMask = 0;
    {
        using NtQuerySystemInformationFn = LONG(NTAPI*)(int, void*, ULONG, ULONG*);
        const auto sys = reinterpret_cast<NtQuerySystemInformationFn>(
            reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("ntdll.dll"), "NtQuerySystemInformation")));
        struct {  // SYSTEM_BASIC_INFORMATION (32-bit)
            ULONG reserved, timerResolution, pageSize, physicalPages, lowestPage, highestPage, granularity;
            ULONG_PTR minAddress, maxAddress, activeProcessors;
            BYTE count;
        } basic = {};
        if (sys && sys(0, &basic, sizeof(basic), nullptr) >= 0) systemMask = basic.activeProcessors;
    }
    const int real = Bits(systemMask);
    const int want = cpus <= 0 || cpus > real ? real : cpus;
    if (!g_query || real < 1 || first <= 0) {
        CHECK(false, "cpus=%d: the game opened (0x%08lx, frame %d), %d processors found", cpus, hr, first, real);
        return g_fail;
    }
    g_query(GetCurrentThread(), 0, &self, sizeof(self), nullptr);

    // What the game is told.
    SYSTEM_INFO si = {};
    GetSystemInfo(&si);
    DWORD_PTR process = 0, system = 0;
    GetProcessAffinityMask(GetCurrentProcess(), &process, &system);
    const DWORD_PTR told = want >= int(sizeof(DWORD_PTR) * 8) ? ~DWORD_PTR(0) : (DWORD_PTR(1) << want) - 1;
    CHECK(int(si.dwNumberOfProcessors) == want && si.dwActiveProcessorMask == told && process == told && system == told,
          "cpus=%d on %d processor(s): the game is told of %lu (mask 0x%lx; its process 0x%lx of 0x%lx): %d, numbered from 0", cpus,
          real, si.dwNumberOfProcessors, static_cast<unsigned long>(si.dwActiveProcessorMask), static_cast<unsigned long>(process),
          static_cast<unsigned long>(system), want);

    // Where the threads really run: the game's own (this one, and one it made) on the same
    // `want` processors; those that start in Direct3D 9, in the sound's modules or in dd2d9 on
    // every processor.
    ThreadBasic made = {};
    g_query(own, 0, &made, sizeof(made), nullptr);
    CHECK(Bits(self.affinity) == want && made.affinity == self.affinity && !(self.affinity & ~systemMask),
          "cpus=%d: this thread really runs on 0x%lx, a thread it made on 0x%lx, of the machine's 0x%lx (%d processor(s), the same)",
          cpus, static_cast<unsigned long>(self.affinity), static_cast<unsigned long>(made.affinity),
          static_cast<unsigned long>(systemMask), want);

    int helpers = 0, helpersPinned = 0, others = 0, othersFree = 0, dd2d9s = 0;
    char names[512] = "";
    const HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    THREADENTRY32 te = {};
    te.dwSize = sizeof(te);
    for (BOOL more = Thread32First(snap, &te); more; more = Thread32Next(snap, &te)) {
        if (te.th32OwnerProcessID != GetCurrentProcessId()) continue;
        const HANDLE h = OpenThread(THREAD_QUERY_INFORMATION, FALSE, te.th32ThreadID);
        if (!h) continue;
        void* start = nullptr;
        ThreadBasic b = {};
        const bool known = g_query(h, 9, &start, sizeof(start), nullptr) >= 0 && start && g_query(h, 0, &b, sizeof(b), nullptr) >= 0;
        CloseHandle(h);
        if (!known) continue;
        HMODULE m = nullptr;
        char path[MAX_PATH] = "";
        if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCSTR>(start), &m) &&
            m)
            GetModuleFileNameA(m, path, MAX_PATH);
        const char* name = strrchr(path, '\\');
        name = name ? name + 1 : path;
        static const char* const kHelpers[] = {"ddraw.dll", "d3d9.dll",     "wined3d.dll", "winevulkan.dll", "dxgi.dll",
                                               "vulkan-1.dll", "opengl32.dll", "dsound.dll",  "mmdevapi.dll",   "audioses.dll"};
        bool helper = false;
        for (const char* k : kHelpers) helper |= !_stricmp(name, k);
        const bool everywhere = (b.affinity & systemMask) == systemMask;
        if (helper) {
            helpers++;
            if (!_stricmp(name, "ddraw.dll")) dd2d9s++;
            if (!everywhere && want < real) helpersPinned++;
            if (strlen(names) + strlen(name) + 16 < sizeof(names))
                sprintf(names + strlen(names), "%s%s 0x%lx", *names ? ", " : "", name, static_cast<unsigned long>(b.affinity));
        } else if (m == GetModuleHandleA(nullptr)) {
            others++;
            if (b.affinity != self.affinity) othersFree++;
        }
    }
    CloseHandle(snap);
    CHECK(dd2d9s >= 1 && helpersPinned == 0 && others >= 2 && othersFree == 0,
          "cpus=%d: %d thread(s) of Direct3D, the sound and dd2d9 (%d of dd2d9's), %d of them not on every processor; %d thread(s) "
          "started in the program, %d of them not on its processors (%s)",
          cpus, helpers, dd2d9s, helpersPinned, others, othersFree, names);

    // The game's own affinity calls, in its numbering: every processor it is told of is one it can ask for.
    const DWORD_PTR before = SetThreadAffinityMask(GetCurrentThread(), 1);
    ThreadBasic one = {};
    g_query(GetCurrentThread(), 0, &one, sizeof(one), nullptr);
    const DWORD_PTR back = SetThreadAffinityMask(GetCurrentThread(), told);
    ThreadBasic again = {};
    g_query(GetCurrentThread(), 0, &again, sizeof(again), nullptr);
    CHECK(before == told && back == 1 && Bits(one.affinity) == 1 && (one.affinity & self.affinity) == one.affinity &&
              again.affinity == self.affinity,
          "cpus=%d: the game asks for its processor 0 (was 0x%lx: 0x%lx): it really runs on 0x%lx; for all (was 0x%lx): on 0x%lx", cpus,
          static_cast<unsigned long>(before), static_cast<unsigned long>(told), static_cast<unsigned long>(one.affinity),
          static_cast<unsigned long>(back), static_cast<unsigned long>(again.affinity));

    if (buffer) buffer->Release();
    if (sound) sound->Release();
    SetEvent(park);
    WaitForSingleObject(own, 2000);
    CloseHandle(own);
    g.Close();
    DestroyWindow(hwnd);
    return g_fail;
}

}  // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR cmd, int) {
    g_out = OpenResults("losstest.txt", "w");
    if (!g_out) return 2;
    int failed;
    if (!strncmp(cmd, "loss", 4)) failed = RunLoss();
    else if (!strncmp(cmd, "threads3d", 9)) failed = RunThreads3d();
    else if (!strncmp(cmd, "threads", 7)) failed = RunThreads();
    else if (!strncmp(cmd, "stall", 5)) failed = RunStall();
    else if (!strncmp(cmd, "cpus", 4)) failed = RunCpus(atoi(cmd + 4));
    else {
        fprintf(g_out, "FAIL losstest loss | threads | threads3d | stall | cpus N\n");
        failed = 1;
    }
    CloseResults(g_out, failed);
    return failed ? 1 : 0;
}
