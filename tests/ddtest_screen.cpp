// ddtest: the test image, the 8-bit flip chain and the windowed primary.
#include "ddtest.h"

// "pattern <w> <h>": a still test image in an exclusive 8-bit mode, held for a few seconds so a
// screenshot can compare the scaling filters (1-pixel lines, a checkerboard, a diagonal).
int RunPattern(int modeW, int modeH) {
    HWND hwnd = MakeWindow(WS_POPUP, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    if (!hwnd) return 1;
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    CHECK(SUCCEEDED(dd->SetDisplayMode(modeW, modeH, 8, 0, 0)), "pattern: SetDisplayMode %dx%dx8", modeW, modeH);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* front = nullptr;
    CHECK(SUCCEEDED(dd->CreateSurface(&d, &front, nullptr)), "pattern: primary");
    if (!front) return 1;
    PALETTEENTRY pe[256] = {};
    pe[1] = {255, 255, 255, 0};
    pe[2] = {255, 0, 0, 0};
    IDirectDrawPalette* pal = nullptr;
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    front->SetPalette(pal);
    d = {};
    d.dwSize = sizeof(d);
    if (SUCCEEDED(front->Lock(nullptr, &d, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < modeH; y++) {
            BYTE* row = static_cast<BYTE*>(d.lpSurface) + y * d.lPitch;
            for (int x = 0; x < modeW; x++) {
                BYTE c = 0;
                if (x < modeW / 2) c = ((x / 4 + y / 4) & 1) ? 1 : 0;      // 4-pixel checkerboard
                else if ((x & 7) == 0 || (y & 7) == 0) c = 1;                // 1-pixel grid
                if (x == y) c = 2;                                           // diagonal
                row[x] = c;
            }
        }
        front->Unlock(nullptr);
    }
    for (int i = 0; i < 40; i++) {  // ~4 s for the screenshot
        Pump();
        Sleep(100);
    }
    if (pal) pal->Release();
    front->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

int RunFullscreen8(int modeW, int modeH) {
    HWND hwnd = MakeWindow(WS_POPUP, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN));
    const DWORD createError = hwnd ? 0 : GetLastError();
    CHECK(hwnd != nullptr, "test window created (error %lu)", createError);
    if (!hwnd) return 1;  // no display: nothing below can work
    IDirectDraw* dd1 = nullptr;
    HRESULT hr = DirectDrawCreate(nullptr, &dd1, nullptr);
    CHECK(SUCCEEDED(hr), "DirectDrawCreate");
    IDirectDraw7* dd = nullptr;
    dd1->QueryInterface(IID_IDirectDraw7, reinterpret_cast<void**>(&dd));
    dd1->Release();
    hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    CHECK(SUCCEEDED(hr), "exclusive mode -> 0x%08lx (hwnd %p, style 0x%08lx)", hr, static_cast<void*>(hwnd),
          GetWindowLongA(hwnd, GWL_STYLE));
    // Exclusive mode subclasses the window (focus handling), forwarding everything else.
    CHECK(GetWindowLongPtrA(hwnd, GWLP_WNDPROC) != reinterpret_cast<LONG_PTR>(WndProc), "window subclassed in exclusive mode");
    SendMessageA(hwnd, WM_USER + 1, 0, 0);
    CHECK(g_userMsgs == 1, "subclassed window still forwards messages");
    SendMessageA(hwnd, WM_SYSCOMMAND, SC_SCREENSAVE, 0);
    CHECK(g_screensaverMsgs == 0, "screensaver blocked in exclusive mode");
    CHECK(SUCCEEDED(dd->SetDisplayMode(modeW, modeH, 8, 0, 0)), "SetDisplayMode %dx%dx8", modeW, modeH);
    {
        // An 8-bit mode makes the screen a palette device, as on XP (FlyingSB sets its palette
        // up only then).
        HDC screen = GetDC(nullptr);
        CHECK(GetDeviceCaps(screen, BITSPIXEL) == 8 && (GetDeviceCaps(screen, RASTERCAPS) & RC_PALETTE) &&
                  GetDeviceCaps(screen, SIZEPALETTE) == 256 && GetDeviceCaps(screen, NUMRESERVED) == 20,
              "GDI: an 8-bit palette device in the 8-bit mode (bits %d, raster caps 0x%x, palette %d)",
              GetDeviceCaps(screen, BITSPIXEL), GetDeviceCaps(screen, RASTERCAPS), GetDeviceCaps(screen, SIZEPALETTE));
        ReleaseDC(nullptr, screen);
    }
    // A game changing its window's frame in exclusive mode (JJ2+ while starting up): the
    // client area still covers the screen.
    // Then sizing it to its own idea of fullscreen (Unreal after a style change): still covering.
    for (LONG style : {LONG(WS_OVERLAPPEDWINDOW), LONG(WS_POPUP), LONG(WS_OVERLAPPEDWINDOW)}) {
        static int pass = 0;
        SetWindowLongA(hwnd, GWL_STYLE, style | WS_VISIBLE);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        if (pass++ == 2) SetWindowPos(hwnd, nullptr, 0, 0, modeW, modeH - 40, SWP_NOZORDER);
        Pump();
        // The real window (dd2d9 shows a scaled mode's window to the game as its screen).
        using RectFn = BOOL(WINAPI*)(HWND, RECT*);
        using MapFn = int(WINAPI*)(HWND, HWND, POINT*, UINT);
        HMODULE user32 = GetModuleHandleA("user32.dll");
        const auto realClientRect = reinterpret_cast<RectFn>(RealExport(user32, "GetClientRect"));
        const auto realMap = reinterpret_cast<MapFn>(RealExport(user32, "MapWindowPoints"));
        RECT cr;
        realClientRect(hwnd, &cr);
        realMap(hwnd, nullptr, reinterpret_cast<POINT*>(&cr), 2);
        // (The real monitor too: dd2d9 shows the game its mode as the monitor.)
        using MonFn = BOOL(WINAPI*)(HMONITOR, MONITORINFO*);
        const auto realMonitorInfo = reinterpret_cast<MonFn>(RealExport(user32, "GetMonitorInfoA"));
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        realMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        CHECK(EqualRect(&cr, &mi.rcMonitor), "client area covers the screen after a frame change (%ld,%ld-%ld,%ld)",
              cr.left, cr.top, cr.right, cr.bottom);
    }
    {
        // The frame taken away with SetWindowLong alone (Unreal Tournament, WS_VISIBLE with it):
        // the window covers the screen again for its new frame, which Windows then applies (under
        // Wine the old one left the image lower and to the right). Still without WS_VISIBLE.
        SetWindowLongA(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW & ~(WS_CAPTION | WS_THICKFRAME));
        Pump();
        using RectFn = BOOL(WINAPI*)(HWND, RECT*);
        using MonFn = BOOL(WINAPI*)(HMONITOR, MONITORINFO*);
        HMODULE user32 = GetModuleHandleA("user32.dll");
        const auto realWindowRect = reinterpret_cast<RectFn>(RealExport(user32, "GetWindowRect"));
        const auto realMonitorInfo = reinterpret_cast<MonFn>(RealExport(user32, "GetMonitorInfoA"));
        RECT wr = {};
        realWindowRect(hwnd, &wr);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        realMonitorInfo(MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
        CHECK(EqualRect(&wr, &mi.rcMonitor) && !IsWindowVisible(hwnd),
              "frame taken away with SetWindowLong alone: the window is the screen (%ld,%ld-%ld,%ld), still hidden (%d)",
              wr.left, wr.top, wr.right, wr.bottom, IsWindowVisible(hwnd));
        SetWindowLongA(hwnd, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        Pump();
    }

    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    d.dwBackBufferCount = 1;
    IDirectDrawSurface7* front = nullptr;
    hr = dd->CreateSurface(&d, &front, nullptr);
    CHECK(SUCCEEDED(hr), "flip chain -> 0x%08lx", hr);
    DDSCAPS2 caps = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    IDirectDrawSurface7* back = nullptr;
    hr = front->GetAttachedSurface(&caps, &back);
    CHECK(SUCCEEDED(hr) && back, "GetAttachedSurface(BACKBUFFER)");
    if (!front || !back) return 1;

    PALETTEENTRY pe[256];
    for (int i = 0; i < 256; i++) pe[i] = {BYTE(i), BYTE((i * 3) & 255), BYTE(255 - i), 0};
    pe[0] = {0, 0, 40, 0};
    pe[255] = {255, 255, 255, 0};
    IDirectDrawPalette* pal = nullptr;
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    front->SetPalette(pal);

    // Sprite: 64x64 disc on color-key 0
    d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    d.dwWidth = 64;
    d.dwHeight = 64;
    IDirectDrawSurface7* sprite = nullptr;
    dd->CreateSurface(&d, &sprite, nullptr);
    d = {};
    d.dwSize = sizeof(d);
    sprite->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) {
            int dx = x - 32, dy = y - 32;
            static_cast<BYTE*>(d.lpSurface)[y * d.lPitch + x] = dx * dx + dy * dy < 900 ? BYTE(160 + (x + y) / 4) : 0;
        }
    sprite->Unlock(nullptr);
    DDCOLORKEY key = {0, 0};
    sprite->SetColorKey(DDCKEY_SRCBLT, &key);
    {
        // A DC out on an 8-bit surface drawing with the display's palette follows a change to
        // it, as GDI on a palettized display did (Pal95: entry 1 made white, then its text
        // drawn white, with the DC out).
        IDirectDrawSurface7* strip = nullptr;
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
        sd.dwWidth = 8;
        sd.dwHeight = 2;
        dd->CreateSurface(&sd, &strip, nullptr);
        HDC dc = nullptr;
        if (strip && SUCCEEDED(strip->GetDC(&dc))) {
            PALETTEENTRY c = {10, 200, 30, 0}, old = pe[1];
            pal->SetEntries(0, 1, 1, &c);
            SetPixel(dc, 0, 0, RGB(10, 200, 30));
            strip->ReleaseDC(dc);
            pal->SetEntries(0, 1, 1, &old);
            sd = {};
            sd.dwSize = sizeof(sd);
            strip->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr);
            const BYTE got = static_cast<const BYTE*>(sd.lpSurface)[0];
            strip->Unlock(nullptr);
            CHECK(got == 1, "8-bit DC: a colour drawn after the palette set it is its index (%u, want 1)", got);
        }
        // A DC taken while the surface is locked: what the game writes through the lock
        // with the DC out stays after ReleaseDC (on XP the DC draws into the memory itself).
        sd = {};
        sd.dwSize = sizeof(sd);
        if (strip && SUCCEEDED(strip->Lock(nullptr, &sd, DDLOCK_WAIT, nullptr))) {
            BYTE* px = static_cast<BYTE*>(sd.lpSurface);
            px[2] = 7;
            dc = nullptr;
            if (SUCCEEDED(strip->GetDC(&dc))) {
                px[3] = 9;  // through the lock, with the DC out
                SetPixel(dc, 4, 0, RGB(pe[1].peRed, pe[1].peGreen, pe[1].peBlue));
                strip->ReleaseDC(dc);
            }
            const BYTE a = px[2], b = px[3], g = px[4];
            strip->Unlock(nullptr);
            CHECK(a == 7 && b == 9 && g == 1, "8-bit DC out on a locked surface: writes through the lock kept (%u %u, want 7 9), "
                  "GDI's too (%u, want 1)", a, b, g);
        }
        if (strip) strip->Release();
    }

    // Frame (1st Flip) is checked against the pacing target.
    const int frames = 180;
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    for (int i = 0; i < frames; i++) {
        Pump();
        // Background: vertical palette-index gradient
        d = {};
        d.dwSize = sizeof(d);
        back->Lock(nullptr, &d, DDLOCK_WAIT, nullptr);
        for (int y = 0; y < modeH; y++) memset(static_cast<BYTE*>(d.lpSurface) + y * d.lPitch, (y / 2) & 0x7F, modeW);
        back->Unlock(nullptr);
        for (int k = 0; k < 6; k++) {
            int x = (i * (3 + k) + k * 90) % (modeW - 64), y = (60 + k * 60 + ((i * 2) % 40)) % (modeH - 64);
            back->BltFast(x, y, sprite, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
        }
        HDC dc;
        if (SUCCEEDED(back->GetDC(&dc))) {
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(255, 255, 255));
            char text[64];
            sprintf(text, "DD2D9 640x480x8  frame %d", i);
            TextOutA(dc, 20, 20, text, int(strlen(text)));
            back->ReleaseDC(dc);
        }
        front->Flip(nullptr, DDFLIP_WAIT);
    }
    QueryPerformanceCounter(&t1);
    double secs = double(t1.QuadPart - t0.QuadPart) / f.QuadPart;
    DWORD hz = 60;
    dd->GetMonitorFrequency(&hz);
    CHECK(secs > frames / double(hz) * 0.8, "Flip paced to the refresh rate: %d frames in %.2fs (%.1f fps, %lu Hz)",
          frames, secs, frames / secs, hz);

    // Focus loss and return, as with Alt+Tab. When the display mode was really
    // switched, the game is minimized and the desktop mode restored; coming back
    // sets everything up again and presenting must resume.
    SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
    Pump();
    const bool minimized = IsIconic(hwnd) != FALSE;
    // In the background the primary is lost, but can still be locked (a deliberate
    // difference: Captain Claw writes through the pointer of a failed lock).
    {
        CHECK(front->IsLost() == DDERR_SURFACELOST, "primary lost in the background");
        DDSURFACEDESC2 ld = {};
        ld.dwSize = sizeof(ld);
        hr = front->Lock(nullptr, &ld, DDLOCK_WAIT, nullptr);
        CHECK(hr == DD_OK && ld.lpSurface, "primary still lockable in the background (0x%08lx)", hr);
        if (SUCCEEDED(hr)) front->Unlock(nullptr);
        // Its back buffer isn't, as with ddraw.dll (NFS Porsche Unleashed, finding it locked,
        // flipped without unlocking).
        DDSURFACEDESC2 bd = {};
        bd.dwSize = sizeof(bd);
        hr = back->Lock(nullptr, &bd, DDLOCK_WAIT, nullptr);
        CHECK(hr == DDERR_SURFACELOST && !bd.lpSurface, "back buffer not lockable in the background (0x%08lx)", hr);
        if (SUCCEEDED(hr)) back->Unlock(nullptr);
    }
    BringBack(hwnd);
    CHECK(!IsIconic(hwnd), "window restored after focus returns (was minimized: %d)", minimized);
    // The surfaces were lost meanwhile, as in ddraw.dll: the game restores them (display=switch,
    // even where the test display lacks the mode and dd2d9 shows it scaled).
    hr = front->Flip(nullptr, DDFLIP_WAIT);
    CHECK(hr == DDERR_SURFACELOST, "flip after focus returns: surface lost (0x%08lx)", hr);
    // Its other surfaces report lost too, as in ddraw.dll, but can still be drawn with (a
    // deliberate difference: dd2d9 keeps their pixels, and Captain Claw never restores some
    // of its sprites).
    hr = sprite->IsLost();
    CHECK(hr == DDERR_SURFACELOST, "offscreen sprite reported lost after the focus loss (0x%08lx)", hr);
    {
        IDirectDrawSurface7* tmp = nullptr;
        DDSURFACEDESC2 td = {};
        td.dwSize = sizeof(td);
        td.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
        td.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
        td.dwWidth = 64;
        td.dwHeight = 64;
        hr = dd->CreateSurface(&td, &tmp, nullptr);
        if (SUCCEEDED(hr)) {
            hr = tmp->BltFast(0, 0, sprite, nullptr, DDBLTFAST_SRCCOLORKEY | DDBLTFAST_WAIT);
            tmp->Release();
        }
    }
    CHECK(hr == DD_OK, "offscreen sprite still drawable after the focus loss (0x%08lx)", hr);
    hr = dd->TestCooperativeLevel();
    CHECK(hr == DD_OK, "cooperative level fine after focus returns (0x%08lx)", hr);
    hr = dd->RestoreAllSurfaces();
    CHECK(hr == DD_OK && front->IsLost() == DD_OK, "surfaces restored (0x%08lx)", hr);
    int flipErrors = 0;
    for (int i = 0; i < 60; i++) {
        Pump();
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = BYTE(i);
        back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        if (FAILED(front->Flip(nullptr, DDFLIP_WAIT))) flipErrors++;
    }
    CHECK(flipErrors == 0, "flipping after focus returns (%d errors)", flipErrors);

    // flipcopy=auto: a flip leaves the back buffer the frame before, as ddraw.dll's; with
    // Direct3D Retained Mode loaded it gets the frame just shown (Retained Mode redraws only
    // the squares that changed, into whatever the back buffer holds: Biko's mosaic of two
    // frames). Without d3drm.dll again (unloaded), a flip is a flip again.
    {
        auto fill = [&](BYTE c) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = c;
            back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        };
        auto backPixel = [&] {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            int c = -1;
            if (SUCCEEDED(back->Lock(nullptr, &d, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                c = static_cast<const BYTE*>(d.lpSurface)[(modeH / 2) * d.lPitch + modeW / 2];
                back->Unlock(nullptr);
            }
            return c;
        };
        fill(21);
        front->Flip(nullptr, DDFLIP_WAIT);
        fill(22);
        front->Flip(nullptr, DDFLIP_WAIT);
        const int plain = backPixel();  // the frame before the one shown: 21
        const HMODULE rm = LoadLibraryA("d3drm.dll");
        int copied = -1, after = -1;
        if (rm) {
            fill(23);
            front->Flip(nullptr, DDFLIP_WAIT);
            copied = backPixel();  // the frame just shown: 23
            FreeLibrary(rm);
            fill(24);
            front->Flip(nullptr, DDFLIP_WAIT);
            after = backPixel();  // 23 again, as the frame before
        }
        CHECK(plain == 21 && (!rm || (copied == 23 && after == 23)),
              "after a flip the back buffer holds the frame before (%d: 21); with d3drm.dll loaded the one just shown "
              "(%d: 23), and the one before again once it is unloaded (%d: 23)%s",
              plain, copied, after, rm ? "" : " [no d3drm.dll here: not tried]");
    }

    // Hold the last frame so it can be captured.
    for (int i = 0; i < 300; i++) {
        Pump();
        Sleep(10);
    }
    sprite->Release();
    pal->Release();
    back->Release();
    front->Release();
    dd->Release();
    CHECK(GetWindowLongPtrA(hwnd, GWLP_WNDPROC) == reinterpret_cast<LONG_PTR>(WndProc), "window procedure restored on release");
    DestroyWindow(hwnd);
    return 0;
}

int RunWindowed() {
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 400, 300);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL)), "normal mode");
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    IDirectDrawClipper* clip = nullptr;
    dd->CreateClipper(0, &clip, nullptr);
    clip->SetHWnd(0, hwnd);
    prim->SetClipper(clip);

    IDirectDrawSurface7* img = Make32(dd, 64, 64);
    d = {};
    d.dwSize = sizeof(d);
    img->Lock(nullptr, &d, 0, nullptr);
    for (int y = 0; y < 64; y++)
        for (int x = 0; x < 64; x++) static_cast<DWORD*>(d.lpSurface)[y * d.lPitch / 4 + x] = (x * 4) << 16 | (y * 4) << 8 | 0x80;
    img->Unlock(nullptr);

    for (int i = 0; i < 400; i++) {
        Pump();
        RECT cr;
        GetClientRect(hwnd, &cr);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&cr), 2);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x202040;
        prim->Blt(&cr, nullptr, nullptr, DDBLT_COLORFILL, &fx);
        RECT dst = {cr.left + 20 + (i % 200), cr.top + 40, cr.left + 20 + (i % 200) + 128, cr.top + 40 + 128};
        prim->Blt(&dst, img, nullptr, DDBLT_WAIT, nullptr);
        dd->WaitForVerticalBlank(DDWAITVB_BLOCKBEGIN, nullptr);
    }
    {
        // A second object in normal mode drawing into the same window, as a video renderer
        // does beside the game: its frame stays, the game's last one isn't shown again over
        // it (Romance of the Three Kingdoms VII's intro flickered).
        IDirectDraw7* dd2 = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd2), IID_IDirectDraw7, nullptr);
        dd2->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
        d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS;
        d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        IDirectDrawSurface7* prim2 = nullptr;
        dd2->CreateSurface(&d, &prim2, nullptr);
        IDirectDrawClipper* clip2 = nullptr;
        dd2->CreateClipper(0, &clip2, nullptr);
        clip2->SetHWnd(0, hwnd);
        prim2->SetClipper(clip2);
        d = {};
        d.dwSize = sizeof(d);
        prim2->GetSurfaceDesc(&d);
        RECT cr;
        GetClientRect(hwnd, &cr);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&cr), 2);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = d.ddpfPixelFormat.dwBBitMask;
        const HRESULT hr = prim2->Blt(&cr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        // (Shown once its presenter's device is made: awaited, 5 s at most. Then it stays.)
        int blue = 0, other = 0, waited = 0;
        while (blue + other < 50) {
            Pump();
            Sleep(25);
            HDC sdc = GetDC(nullptr);
            const COLORREF c = GetPixel(sdc, (cr.left + cr.right) / 2, (cr.top + cr.bottom) / 2) & 0xFFFFFF;
            ReleaseDC(nullptr, sdc);
            if (c != 0xFF0000 && !blue && ++waited < 200) continue;
            (c == 0xFF0000 ? blue : other)++;
        }
        CHECK(SUCCEEDED(hr) && blue == 50 && !other,
              "two objects' primaries in one window: the newer frame stays (blue %d, other %d; shown after %d ms)", blue, other,
              waited * 25);
        clip2->Release();
        prim2->Release();
        dd2->Release();
    }
    {
        // The program's own GDI drawing into the window its normal-mode primary is shown in
        // stays: drawn into that primary, not covered by its older picture at the next refresh
        // (Swordman's windowed versions: StretchDIBits after a Bink movie in the primary).
        RECT cr;
        GetClientRect(hwnd, &cr);
        MapWindowPoints(hwnd, nullptr, reinterpret_cast<POINT*>(&cr), 2);
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x400000;  // the "movie"
        prim->Blt(&cr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        for (int i = 0; i < 12; i++) {
            Pump();
            Sleep(25);
        }
        BITMAPINFO bi = {};
        bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
        bi.bmiHeader.biWidth = 2;
        bi.bmiHeader.biHeight = -2;
        bi.bmiHeader.biPlanes = 1;
        bi.bmiHeader.biBitCount = 32;
        bi.bmiHeader.biCompression = BI_RGB;
        const DWORD green[4] = {0xFF00, 0xFF00, 0xFF00, 0xFF00};
        void* bits = nullptr;
        HBITMAP bm = CreateDIBSection(nullptr, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        HDC mem = CreateCompatibleDC(nullptr);
        HGDIOBJ old = SelectObject(mem, bm);
        for (int y = 0; y < 2; y++)
            for (int x = 0; x < 2; x++) static_cast<DWORD*>(bits)[y * 2 + x] = 0xFF00FF;  // magenta
        const int w = cr.right - cr.left, h = cr.bottom - cr.top;
        const char* how[2] = {"StretchDIBits", "BitBlt"};
        for (int k = 0; k < 2; k++) {
            HDC wdc = GetDC(hwnd);
            BOOL drawn;
            if (k == 0) drawn = StretchDIBits(wdc, 0, 0, w, h, 0, 0, 2, 2, green, &bi, DIB_RGB_COLORS, SRCCOPY) == 2;
            else drawn = StretchBlt(wdc, 0, 0, w / 2, h, mem, 0, 0, 2, 2, SRCCOPY) && BitBlt(wdc, w / 2, 0, 2, 2, mem, 0, 0, SRCCOPY);
            ReleaseDC(hwnd, wdc);
            const COLORREF want = k == 0 ? 0x00FF00 : 0xFF00FF;
            int ok = 0, other = 0;
            COLORREF seen = 0;
            for (int i = 0; i < 40; i++) {  // a second: four refreshes
                Pump();
                Sleep(25);
                HDC sdc = GetDC(nullptr);
                const COLORREF c = GetPixel(sdc, cr.left + w / 4, cr.top + h / 2) & 0xFFFFFF;
                ReleaseDC(nullptr, sdc);
                if (c == want) ok++;
                else {
                    other++;
                    seen = c;
                }
            }
            CHECK(drawn && ok == 40, "the program's %s into its window stays over the primary (%d of 40; %d other, the last "
                  "0x%06lx)", how[k], ok, other, seen);
        }
        SelectObject(mem, old);
        DeleteDC(mem);
        DeleteObject(bm);
    }
    img->Release();
    clip->Release();
    prim->Release();
    dd->Release();
    DestroyWindow(hwnd);
    CHECK(true, "windowed run finished");
    return 0;
}
