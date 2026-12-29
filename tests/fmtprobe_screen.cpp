// fmtprobe: the device window, own DCs, activation, YUV fills, the gamma calibrator,
// PrintScreen, the screen's palette.
#include "fmtprobe2.h"

// The device window (DDSCL_CREATEDEVICEWINDOW) and mouse messages: posted to it, and real
// clicks over it. Where they go: the focus window's procedure, or the device window's only.
static int g_focusMouse;
static char g_focusLog[512];
static LRESULT CALLBACK FocusProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST) {
        g_focusMouse++;
        const size_t used = strlen(g_focusLog);
        if (used < sizeof(g_focusLog) - 24) snprintf(g_focusLog + used, sizeof(g_focusLog) - used, " 0x%x(%ld,%ld)", msg,
                                                     long(short(LOWORD(lp))), long(short(HIWORD(lp))));
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}
static HWND g_deviceWnd;
static int g_deviceMouse;
static LRESULT CALLBACK SeeDeviceMessages(int code, WPARAM wp, LPARAM lp) {
    const MSG* m = reinterpret_cast<const MSG*>(lp);
    if (code >= 0 && m && m->hwnd == g_deviceWnd && m->message >= WM_MOUSEFIRST && m->message <= WM_MOUSELAST && wp == PM_REMOVE)
        g_deviceMouse++;
    return CallNextHookEx(nullptr, code, wp, lp);
}

void DeviceWindowMouse(IDirectDraw7* dd) {
    P("\nThe device window (DDSCL_CREATEDEVICEWINDOW) and the mouse:\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = FocusProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe focus window";
    wc.style = CS_DBLCLKS;
    RegisterClassA(&wc);
    HWND focus = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance,
                                 nullptr);
    Pump(200);
    HRESULT hr = dd->SetCooperativeLevel(focus, DDSCL_SETFOCUSWINDOW);
    const HRESULT hr2 = dd->SetCooperativeLevel(nullptr, DDSCL_CREATEDEVICEWINDOW | DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT hm = dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump(400);
    g_deviceWnd = FindWindowA("DirectDrawDeviceWnd", nullptr);
    P("  SETFOCUSWINDOW 0x%08lx, CREATEDEVICEWINDOW | EXCLUSIVE | FULLSCREEN 0x%08lx, SetDisplayMode(640, 480, 16) 0x%08lx; "
      "the device window %s\n",
      hr, hr2, hm, g_deviceWnd ? "found" : "not found");
    if (g_deviceWnd) {
        const RECT r = WindowRect(g_deviceWnd);
        P("    at %ld,%ld %ldx%ld, style 0x%lx, ex style 0x%lx, owner %s, %s, class style 0x%lx\n", r.left, r.top, r.right - r.left,
          r.bottom - r.top, DWORD(GetWindowLongA(g_deviceWnd, GWL_STYLE)), DWORD(GetWindowLongA(g_deviceWnd, GWL_EXSTYLE)),
          GetWindow(g_deviceWnd, GW_OWNER) == focus ? "the focus window" : "another",
          IsWindowVisible(g_deviceWnd) ? "visible" : "hidden", DWORD(GetClassLongA(g_deviceWnd, GCL_STYLE)));
        HHOOK hook = SetWindowsHookExA(WH_GETMESSAGE, SeeDeviceMessages, nullptr, GetCurrentThreadId());
        struct Post {
            UINT msg;
            WPARAM wp;
        };
        static const Post kPosts[] = {{WM_MOUSEMOVE, 0},          {WM_LBUTTONDOWN, MK_LBUTTON}, {WM_LBUTTONUP, 0},
                                      {WM_LBUTTONDBLCLK, MK_LBUTTON}, {WM_RBUTTONDOWN, MK_RBUTTON}, {WM_RBUTTONUP, 0},
                                      {WM_MOUSEWHEEL, WPARAM(120 << 16)}};
        g_focusMouse = g_deviceMouse = 0;
        g_focusLog[0] = 0;
        for (const Post& p : kPosts) PostMessageA(g_deviceWnd, p.msg, p.wp, MAKELPARAM(20, 30));
        Pump(300);
        P("    7 mouse messages posted to it: the device window took %d, the focus window got %d:%s\n", g_deviceMouse, g_focusMouse,
          g_focusLog);
        g_focusMouse = 0;
        g_focusLog[0] = 0;
        const LRESULT sent = SendMessageA(g_deviceWnd, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 30));
        Pump(200);
        P("    WM_LBUTTONDOWN sent to it: returned %ld, the focus window got %d:%s\n", long(sent), g_focusMouse, g_focusLog);
        // A real click over it (the screen's middle): input goes to the window under the pointer.
        g_focusMouse = g_deviceMouse = 0;
        g_focusLog[0] = 0;
        const int cx = GetSystemMetrics(SM_CXSCREEN) / 2, cy = GetSystemMetrics(SM_CYSCREEN) / 2;
        SetCursorPos(cx, cy);
        Pump(100);
        INPUT in[2] = {};
        in[0].type = in[1].type = INPUT_MOUSE;
        in[0].mi.dwFlags = MOUSEEVENTF_LEFTDOWN;
        in[1].mi.dwFlags = MOUSEEVENTF_LEFTUP;
        SendInput(2, in, sizeof(INPUT));
        Pump(300);
        POINT pt = {cx, cy};
        P("    a real click at %d,%d (the window there: %s): the device window took %d, the focus window got %d:%s\n", cx, cy,
          WindowFromPoint(pt) == g_deviceWnd ? "the device window" : WindowFromPoint(pt) == focus ? "the focus window" : "another",
          g_deviceMouse, g_focusMouse, g_focusLog);
        if (hook) UnhookWindowsHookEx(hook);
    }
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    DestroyWindow(focus);
    Pump(200);
}

// DDSCAPS_OWNDC: the DC kept, a second GetDC, Lock and Blt while it is out, ReleaseDC's checks.
void OwnDc(IDirectDraw7* dd) {
    P("\nDDSCAPS_OWNDC (a 64x64 5-6-5 surface):\n");
    for (DWORD memory : {DWORD(DDSCAPS_SYSTEMMEMORY), DWORD(DDSCAPS_VIDEOMEMORY), DWORD(0)}) {
        HRESULT hr;
        IDirectDrawSurface7* s = Make(dd, DDSCAPS_OFFSCREENPLAIN | DDSCAPS_OWNDC | memory, 64, 64, &k565, &hr);
        P("  %s: 0x%08lx\n", memory == DDSCAPS_SYSTEMMEMORY ? "system memory" : memory ? "video memory" : "no memory named", hr);
        if (!s) continue;
        DWORD u = 0;
        auto uniq = [&]() {
            u = 0;
            s->GetUniquenessValue(&u);
            return u;
        };
        P("    uniqueness at first %lu\n", uniq());
        HDC dc1 = nullptr, dc2 = nullptr;
        hr = s->GetDC(&dc1);
        P("    GetDC 0x%08lx (uniqueness %lu); ", hr, uniq());
        HRESULT hr2 = s->GetDC(&dc2);
        P("again 0x%08lx, %s\n", hr2, !dc2 ? "no DC" : dc2 == dc1 ? "the same DC" : "another DC");
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        hr = s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr);
        P("    Lock with the DC out 0x%08lx", hr);
        if (SUCCEEDED(hr)) P(", Unlock 0x%08lx", s->Unlock(nullptr));
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x1234;
        hr = s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        P("; a colour fill 0x%08lx (uniqueness %lu)\n", hr, uniq());
        if (dc1) {
            // The DC and the memory, both ways, with the DC still out (no GdiFlush).
            P("    with the DC out: the fill on the DC 0x%06lx", DWORD(GetPixel(dc1, 0, 0)));
            SetPixelV(dc1, 3, 2, RGB(255, 0, 0));
            l = {};
            l.dwSize = sizeof(l);
            if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                const WORD* row = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(l.lpSurface) + 2 * l.lPitch);
                P("; GDI's red pixel at the next lock 0x%04x", row[3]);
                s->Unlock(nullptr);
            }
            l = {};
            l.dwSize = sizeof(l);
            if (SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
                static_cast<WORD*>(l.lpSurface)[5] = 0x001F;
                s->Unlock(nullptr);
                P("; the lock's blue (0x001f) on the DC 0x%06lx", DWORD(GetPixel(dc1, 5, 0)));
            }
            P("\n");
        }
        HDC other = CreateCompatibleDC(nullptr);
        P("    ReleaseDC of another DC 0x%08lx; ", s->ReleaseDC(other));
        DeleteDC(other);
        hr = s->ReleaseDC(dc1);
        P("of its own 0x%08lx (uniqueness %lu); ", hr, uniq());
        P("again 0x%08lx\n", s->ReleaseDC(dc1));
        HDC dc3 = nullptr;
        hr = s->GetDC(&dc3);
        P("    GetDC after 0x%08lx, %s; ReleaseDC 0x%08lx\n", hr, !dc3 ? "no DC" : dc3 == dc1 ? "the same DC as before" : "another DC",
          s->ReleaseDC(dc3));
        IDirectDrawSurface* s1 = nullptr;
        s->QueryInterface(IID_IDirectDrawSurface, reinterpret_cast<void**>(&s1));
        if (s1) {
            HDC dc4 = nullptr;
            hr = s1->GetDC(&dc4);
            P("    through IDirectDrawSurface: GetDC 0x%08lx, ReleaseDC(NULL) 0x%08lx\n", hr, s1->ReleaseDC(nullptr));
            s1->Release();
        }
        s->Release();
    }
    HRESULT hr;
    IDirectDrawSurface7* t = Make(dd, DDSCAPS_TEXTURE | DDSCAPS_OWNDC | DDSCAPS_SYSTEMMEMORY, 64, 64, &k565, &hr);
    P("  a system-memory texture with OWNDC: 0x%08lx\n", hr);
    if (t) t->Release();
    // 8 bits with a palette (entry i = i, 255 - i, i * 7), in system memory: with OWNDC and
    // without, the DC and the memory both ways, and a palette change while the DC is out.
    PALETTEENTRY e[256] = {};
    for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i * 7), 0};
    for (const bool own : {true, false}) {
        DDSURFACEDESC2 d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY | (own ? DWORD(DDSCAPS_OWNDC) : 0);
        d.dwWidth = d.dwHeight = 16;
        d.ddpfPixelFormat.dwSize = sizeof(d.ddpfPixelFormat);
        d.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        d.ddpfPixelFormat.dwRGBBitCount = 8;
        IDirectDrawSurface7* p8 = nullptr;
        hr = dd->CreateSurface(&d, &p8, nullptr);
        IDirectDrawPalette* pal = nullptr;
        const HRESULT hp = dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
        const HRESULT hs = p8 && pal ? p8->SetPalette(pal) : E_FAIL;
        P("  8 bits%s: CreateSurface 0x%08lx, CreatePalette 0x%08lx, SetPalette 0x%08lx\n", own ? " with OWNDC" : "", hr, hp, hs);
        auto at = [&](int x, int y) {  // an index through a lock, -1 where it fails
            DDSURFACEDESC2 pl = {};
            pl.dwSize = sizeof(pl);
            if (FAILED(p8->Lock(nullptr, &pl, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return -1;
            const int v = static_cast<const BYTE*>(pl.lpSurface)[y * pl.lPitch + x];
            p8->Unlock(nullptr);
            return v;
        };
        auto put = [&](int x, BYTE v) {  // an index written through a lock, on row 0
            DDSURFACEDESC2 pl = {};
            pl.dwSize = sizeof(pl);
            const HRESULT h = p8->Lock(nullptr, &pl, DDLOCK_WAIT, nullptr);
            if (SUCCEEDED(h)) {
                static_cast<BYTE*>(pl.lpSurface)[x] = v;
                p8->Unlock(nullptr);
            }
            return h;
        };
        auto colour = [&](HDC dc, int x) {
            const COLORREF c = GetPixel(dc, x, 0);
            static char t[48];
            snprintf(t, sizeof(t), "0x%06lx%s", DWORD(c), c == RGB(e[9].peRed, e[9].peGreen, e[9].peBlue) ? " (entry 9's colour)" : "");
            return t;
        };
        if (p8 && SUCCEEDED(hs)) {
            put(2, 9);
            HDC pdc = nullptr;
            hr = p8->GetDC(&pdc);
            P("    index 9 written, then GetDC 0x%08lx", hr);
            if (SUCCEEDED(hr)) {
                P(": on the DC %s", colour(pdc, 2));
                SetPixelV(pdc, 1, 1, RGB(e[5].peRed, e[5].peGreen, e[5].peBlue));
                hr = put(3, 9);
                P("; with the DC out: Lock 0x%08lx", hr);
                if (SUCCEEDED(hr))
                    P(", GDI's pixel of entry 5's colour index %d, index 9 written through it on the DC %s", at(1, 1),
                      colour(pdc, 3));
                PALETTEENTRY n = {1, 2, 3, 0};
                hr = pal->SetEntries(0, 9, 1, &n);
                P("\n    entry 9 set to 1, 2, 3 (0x%08lx) with the DC out: on the DC 0x%06lx", hr, DWORD(GetPixel(pdc, 2, 0)));
                hr = p8->ReleaseDC(pdc);
                P("; ReleaseDC 0x%08lx, GDI's pixel index %d", hr, at(1, 1));
                HDC again = nullptr;
                const HRESULT hg = p8->GetDC(&again);
                P("; GetDC 0x%08lx: on the DC 0x%06lx", hg, again ? DWORD(GetPixel(again, 2, 0)) : 0);
                if (again) p8->ReleaseDC(again);
                pal->SetEntries(0, 9, 1, &e[9]);
            }
            P("\n");
        }
        if (pal) pal->Release();
        if (p8) p8->Release();
    }
}

// Activation: the system settings while exclusive, the flip chain at a focus loss, Alt+Tab's
// key-up, WM_ACTIVATEAPP(TRUE) to a minimized window and while another of the program's
// windows is in front. Messages are sent here (the system's own switching isn't used).
static void Settings(const char* when) {
    BOOL shadow = FALSE, hot = FALSE, saver = FALSE, ime = FALSE;
    SystemParametersInfoA(SPI_GETCURSORSHADOW, 0, &shadow, 0);
    SystemParametersInfoA(SPI_GETHOTTRACKING, 0, &hot, 0);
    SystemParametersInfoA(SPI_GETSCREENSAVERRUNNING, 0, &saver, 0);
    SystemParametersInfoA(SPI_GETSHOWIMEUI, 0, &ime, 0);
    const UINT mode = SetErrorMode(0);
    SetErrorMode(mode);
    // The semaphore: there or not, and held (count 0) or free (taken here and given back).
    const char* semaphore = "not there";
    if (HANDLE sem = OpenSemaphoreA(SYNCHRONIZE | SEMAPHORE_MODIFY_STATE, FALSE, "DDrawCheckFullscreenSemaphore")) {
        semaphore = "there, held";
        if (WaitForSingleObject(sem, 0) == WAIT_OBJECT_0) {
            semaphore = "there, free";
            ReleaseSemaphore(sem, 1, nullptr);
        }
        CloseHandle(sem);
    }
    P("    %s: cursor shadow %d, hot tracking %d, screen saver running %d, IME shown %d, error mode 0x%x, the fullscreen semaphore "
      "%s\n",
      when, shadow, hot, saver, ime, mode, semaphore);
}
static void Messages() {
    P("    messages:");
    for (int i = 0; i < g_messageCount; i++) P(" %s", g_messages[i]);
    P("\n");
    g_messageCount = 0;
}

void Activation(IDirectDraw7* dd) {
    P("\nActivation and focus loss (messages sent to the window; the system's switching isn't used):\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = ProbeProc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe activation";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassA(&wc);
    const UINT keep = SetErrorMode(SEM_NOGPFAULTERRORBOX);  // (a mode of the section's own, so that ddraw's shows)
    Settings("before");
    // ddraw's CheckFullscreen export (what Windows asks to find a program holding the screen).
    typedef BOOL(WINAPI * CheckFn)();
    const FARPROC checkFn = GetProcAddress(GetModuleHandleA("ddraw.dll"), "CheckFullscreen");
    const auto check = reinterpret_cast<CheckFn>(reinterpret_cast<void*>(checkFn));
    if (check) P("  CheckFullscreen before: %d\n", check());
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance,
                                nullptr);
    Pump(200);
    g_logMessages = true;
    g_messageCount = 0;
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT hm = dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump(400);
    P("  SetCooperativeLevel(EXCLUSIVE | FULLSCREEN) 0x%08lx, SetDisplayMode(640, 480, 16) 0x%08lx\n", hr, hm);
    Settings("exclusive, in front");
    Messages();
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    fd.dwBackBufferCount = 1;
    IDirectDrawSurface7* front = nullptr;
    const HRESULT made = dd->CreateSurface(&fd, &front, nullptr);
    IDirectDrawSurface7* backBuf = nullptr;
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (front) front->GetAttachedSurface(&bc, &backBuf);
    auto gdiIs = [&]() {
        IDirectDrawSurface7* g = nullptr;
        dd->GetGDISurface(&g);
        const char* r = !g            ? "none"
                        : g == front   ? "the front buffer's interface"
                        : g == backBuf ? "the back buffer's interface"
                                       : "another";
        if (g) g->Release();
        return r;
    };
    // (Lock reads the first word: the buffers are filled with 0x1111 and 0x2222 to tell them apart.)
    auto word = [](IDirectDrawSurface7* s) {
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (!s || FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return DWORD(0xDEAD);
        const DWORD v = *static_cast<const WORD*>(l.lpSurface);
        s->Unlock(nullptr);
        return v;
    };
    if (front && backBuf) {
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x1111;
        front->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        fx.dwFillColor = 0x2222;
        backBuf->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        hr = front->Flip(nullptr, DDFLIP_WAIT);
        const DWORD f = word(front), b = word(backBuf);
        P("  a flipping primary 0x%08lx; after one Flip (0x%08lx): the front holds 0x%lx, the back 0x%lx, the GDI surface is %s\n", made,
          hr, f, b, gdiIs());
    } else {
        P("  no flipping primary: 0x%08lx\n", made);
    }
    g_messageCount = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
    Pump(400);
    P("  WM_ACTIVATEAPP(FALSE) sent: %s, %s; TestCooperativeLevel 0x%08lx\n", IsIconic(hwnd) ? "minimized" : "not minimized",
      GetForegroundWindow() == hwnd ? "foreground" : "not foreground", dd->TestCooperativeLevel());
    Settings("after the focus loss");
    Messages();
    if (front) {
        const HRESULT rf = front->Restore(), rb = backBuf ? backBuf->Restore() : E_FAIL;
        const DWORD f = word(front), b = word(backBuf);
        P("    after Restore (0x%08lx, 0x%08lx): the front holds 0x%lx, the back 0x%lx, the GDI surface is %s\n", rf, rb, f, b, gdiIs());
    }
    // A minimized window told it's active, then shown again.
    P("  the window minimized (ShowWindow SW_MINIMIZE):\n");
    ShowWindow(hwnd, SW_MINIMIZE);
    Pump(300);
    Messages();
    g_messageCount = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump(300);
    P("  WM_ACTIVATEAPP(TRUE) sent to the minimized window: %s, mode %s\n", IsIconic(hwnd) ? "still minimized" : "restored",
      dd->TestCooperativeLevel() == DD_OK ? "the game's" : "not the game's");
    Messages();
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    Pump(600);
    P("  restored (SW_RESTORE, SetForegroundWindow): %s; TestCooperativeLevel 0x%08lx\n",
      GetForegroundWindow() == hwnd ? "foreground" : "not foreground", dd->TestCooperativeLevel());
    Settings("restored");
    Messages();
    // Another of the program's windows in front.
    HWND other = CreateWindowExA(0, wc.lpszClassName, "fmtprobe other", WS_POPUP | WS_VISIBLE, 100, 100, 100, 100, nullptr, nullptr,
                                 wc.hInstance, nullptr);
    SetForegroundWindow(other);
    Pump(300);
    g_messageCount = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump(300);
    P("  another window of the program in front (%s), WM_ACTIVATEAPP(TRUE) sent to the game's: TestCooperativeLevel 0x%08lx\n",
      GetForegroundWindow() == other ? "foreground" : "not foreground", dd->TestCooperativeLevel());
    Messages();
    DestroyWindow(other);
    SetForegroundWindow(hwnd);
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump(400);
    // Alt+Tab's and Alt+Esc's key-up.
    struct Key {
        const char* name;
        WPARAM vk;
        LPARAM lp;
    };
    static const Key kKeys[] = {{"Tab with Alt (bit 29)", VK_TAB, LPARAM(0xE00F0001)},
                                {"Tab without Alt", VK_TAB, LPARAM(0xC00F0001)},
                                {"Esc with Alt", VK_ESCAPE, LPARAM(0xE0010001)},
                                {"Esc without Alt", VK_ESCAPE, LPARAM(0xC0010001)},
                                {"F4 with Alt", VK_F4, LPARAM(0xE03E0001)}};
    for (const Key& k : kKeys) {
        SetForegroundWindow(hwnd);
        SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
        Pump(300);
        g_messageCount = 0;
        SendMessageA(hwnd, WM_SYSKEYUP, k.vk, k.lp);
        Pump(300);
        P("  WM_SYSKEYUP, %s: %s; TestCooperativeLevel 0x%08lx\n", k.name, IsIconic(hwnd) ? "minimized" : "not minimized",
          dd->TestCooperativeLevel());
        Messages();
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    }
    auto inFront = [&]() {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
        Pump(400);
    };
    // The Tab key-up of the Alt+Tab that switched to the game (Alt down as it activates): the
    // window loses the focus, Alt is pressed (SendInput), the window is restored and brought
    // in front, then two Tab key-ups.
    inFront();
    SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
    Pump(400);
    INPUT alt = {};
    alt.type = INPUT_KEYBOARD;
    alt.ki.wVk = VK_MENU;
    SendInput(1, &alt, sizeof(alt));
    Pump(100);
    const bool altDown = GetAsyncKeyState(VK_MENU) < 0;
    g_messageCount = 0;
    ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    Pump(600);
    P("  Alt held (%s), the window restored and in front: %s; TestCooperativeLevel 0x%08lx\n", altDown ? "down" : "not down",
      GetForegroundWindow() == hwnd ? "foreground" : "not foreground", dd->TestCooperativeLevel());
    Messages();
    for (int i = 0; i < 2 && !IsIconic(hwnd); i++) {
        g_messageCount = 0;
        SendMessageA(hwnd, WM_SYSKEYUP, VK_TAB, LPARAM(0xE00F0001));
        Pump(300);
        P("    WM_SYSKEYUP, Tab with Alt, %s: %s; TestCooperativeLevel 0x%08lx\n", i ? "the second" : "the first",
          IsIconic(hwnd) ? "minimized" : "not minimized", dd->TestCooperativeLevel());
        Messages();
    }
    alt.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &alt, sizeof(alt));
    Pump(300);
    // WM_POWER(PWR_SUSPENDREQUEST), in front.
    inFront();
    g_messageCount = 0;
    const LRESULT pr = SendMessageA(hwnd, WM_POWER, PWR_SUSPENDREQUEST, 0);
    Pump(400);
    P("  WM_POWER(PWR_SUSPENDREQUEST) sent (returned %ld): %s; TestCooperativeLevel 0x%08lx\n", long(pr),
      IsIconic(hwnd) ? "minimized" : "not minimized", dd->TestCooperativeLevel());
    Settings("after WM_POWER");
    Messages();
    // ddraw's CheckFullscreen again, last (where the screen is held, it resets the mode).
    if (check) {
        inFront();
        Settings("in front again");
        g_messageCount = 0;
        const BOOL c1 = check();
        Pump(600);
        DEVMODEA m = {};
        m.dmSize = sizeof(m);
        EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &m);
        P("  CheckFullscreen, exclusive and in front: %d; the display mode after it %lux%lux%lu; TestCooperativeLevel 0x%08lx\n", c1,
          m.dmPelsWidth, m.dmPelsHeight, m.dmBitsPerPel, dd->TestCooperativeLevel());
        Settings("after CheckFullscreen");
        Messages();
        P("    again: %d\n", check());
    } else {
        P("  CheckFullscreen: not exported\n");
    }
    g_logMessages = false;
    if (backBuf) backBuf->Release();
    if (front) front->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    Pump(200);
    Settings("normal again");
    if (check) P("  CheckFullscreen, normal again: %d\n", check());
    DestroyWindow(hwnd);
    SetErrorMode(keep);
}

// YUV colour fills (what dwFillColor becomes in the memory) and planar surfaces (YV12, I420):
// where they are made, and filled.
void YuvFills(IDirectDraw7* dd) {
    P("\nYUV surfaces: colour fills, and planar ones:\n");
    static const DWORD kCodes[] = {MAKEFOURCC('Y', 'U', 'Y', '2'), MAKEFOURCC('U', 'Y', 'V', 'Y'), MAKEFOURCC('Y', 'V', '1', '2'),
                                   MAKEFOURCC('I', '4', '2', '0'), MAKEFOURCC('I', 'Y', 'U', 'V')};
    struct Kind {
        const char* name;
        DWORD caps;
    };
    static const Kind kKinds[] = {{"offscreen, video memory", DDSCAPS_OFFSCREENPLAIN | DDSCAPS_VIDEOMEMORY},
                                  {"offscreen, system memory", DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY},
                                  {"overlay, video memory", DDSCAPS_OVERLAY | DDSCAPS_VIDEOMEMORY},
                                  {"texture, video memory", DDSCAPS_TEXTURE | DDSCAPS_VIDEOMEMORY},
                                  {"texture, system memory", DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY},
                                  {"texture, no memory named", DDSCAPS_TEXTURE}};
    for (DWORD code : kCodes)
        for (const Kind& k : kKinds) {
            DDSURFACEDESC2 d = {};
            d.dwSize = sizeof(d);
            d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
            d.ddsCaps.dwCaps = k.caps;
            d.dwWidth = 8;
            d.dwHeight = 4;
            d.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
            d.ddpfPixelFormat.dwFlags = DDPF_FOURCC;
            d.ddpfPixelFormat.dwFourCC = code;
            IDirectDrawSurface7* s = nullptr;
            HRESULT hr = dd->CreateSurface(&d, &s, nullptr);
            P("  %.4s, %s: 0x%08lx", reinterpret_cast<const char*>(&code), k.name, hr);
            if (s) {
                for (DWORD fill : {DWORD(0x12345678), DWORD(0x00000000), DWORD(0xFFFFFFFF)}) {
                    DDBLTFX fx = {};
                    fx.dwSize = sizeof(fx);
                    fx.dwFillColor = fill;
                    hr = s->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
                    P("; fill %08lx: 0x%08lx", fill, hr);
                    DDSURFACEDESC2 l = {};
                    l.dwSize = sizeof(l);
                    if (SUCCEEDED(hr) && SUCCEEDED(s->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                        const BYTE* p = static_cast<const BYTE*>(l.lpSurface);
                        P(", pitch %ld, row 0:", l.lPitch);
                        for (int i = 0; i < 16; i++) P(" %02x", p[i]);
                        // Planar: the bytes after the 4 rows of Y (the next plane, as laid out).
                        if (code != MAKEFOURCC('Y', 'U', 'Y', '2') && code != MAKEFOURCC('U', 'Y', 'V', 'Y')) {
                            P(", after Y:");
                            for (int i = 0; i < 8; i++) P(" %02x", p[4 * l.lPitch + i]);
                        }
                        s->Unlock(nullptr);
                    }
                }
                s->Release();
            }
            P("\n");
        }
}

// The gamma calibrator: fmtcal.dll beside the program, registered under
// HKLM\Software\Microsoft\DirectDraw\GammaCalibrator ("Path") while the next section runs in
// a process of its own (ddraw.dll reads the key as it loads), then the key as it was.
void Calibrator() {
    P("\nThe gamma calibrator (fmtcal.dll beside the program, registered while the next section runs):\n");
    char dll[MAX_PATH], exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    strcpy(dll, exe);
    strcpy(strrchr(dll, '\\') + 1, "fmtcal.dll");
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES) {
        P("  fmtcal.dll isn't there\n");
        return;
    }
    HKEY key = nullptr;
    DWORD made = 0;
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw\\GammaCalibrator", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                        &key, &made) != ERROR_SUCCESS) {
        P("  the key couldn't be opened (not an administrator?)\n");
        return;
    }
    char old[MAX_PATH] = "";
    DWORD type = 0, size = sizeof(old);
    const bool hadPath = RegQueryValueExA(key, "Path", nullptr, &type, reinterpret_cast<BYTE*>(old), &size) == ERROR_SUCCESS;
    RegSetValueExA(key, "Path", 0, REG_SZ, reinterpret_cast<const BYTE*>(dll), DWORD(strlen(dll) + 1));
    fflush(g_out);
    fclose(g_out);
    g_out = nullptr;
    char cmd[MAX_PATH + 64];
    snprintf(cmd, sizeof(cmd), "\"%s\" section %d", exe, SectionIndex(CalibratorRegistered));
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    const bool started = CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi) != FALSE;
    if (started) {
        if (WaitForSingleObject(pi.hProcess, 120000) != WAIT_OBJECT_0) TerminateProcess(pi.hProcess, 1);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    if (hadPath) RegSetValueExA(key, "Path", 0, type, reinterpret_cast<const BYTE*>(old), size);
    else RegDeleteValueA(key, "Path");
    RegCloseKey(key);
    if (made == REG_CREATED_NEW_KEY) RegDeleteKeyA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw\\GammaCalibrator");
    ChangeDisplaySettingsA(nullptr, 0);
    g_out = fopen(g_path, "a");  // (the section's file again; FmtprobeSection closes it)
    if (g_out) setvbuf(g_out, nullptr, _IONBF, 0);
    if (!started && g_out) P("  the next section couldn't be started (%lu)\n", GetLastError());
}

void CalibratorRegistered() {
    char log[MAX_PATH], fail[MAX_PATH];
    GetModuleFileNameA(nullptr, log, MAX_PATH);
    strcpy(fail, log);
    strcpy(strrchr(log, '\\') + 1, "fmtcal.txt");
    strcpy(strrchr(fail, '\\') + 1, "fmtcal-fail.txt");
    DeleteFileA(log);
    DeleteFileA(fail);
    IDirectDraw7* dd = NewDD7();
    if (!dd) return;
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    P("  (a process of its own) CANCALIBRATEGAMMA: driver %s, emulation %s\n", drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA ? "yes" : "no",
      hel.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA ? "yes" : "no");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe calibrator";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance,
                                nullptr);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump(300);
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&pd, &prim, nullptr);
    IDirectDrawGammaControl* g = nullptr;
    if (prim) prim->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&g));
    if (g) {
        DDGAMMARAMP ramp = {}, got = {};
        for (int i = 0; i < 256; i++) ramp.red[i] = ramp.green[i] = ramp.blue[i] = WORD(i * 0x80);  // (half of the identity)
        auto show = [&](const char* what, HRESULT hr) {
            got = {};
            const HRESULT gh = g->GetGammaRamp(0, &got);
            P("  %s: 0x%08lx; GetGammaRamp 0x%08lx: red %04x %04x %04x .. %04x, green %04x, blue %04x\n", what, hr, gh, got.red[0],
              got.red[1], got.red[2], got.red[255], got.green[255], got.blue[255]);
        };
        show("SetGammaRamp(0, half the identity)", g->SetGammaRamp(0, &ramp));
        show("SetGammaRamp(CALIBRATE, half the identity)", g->SetGammaRamp(1, &ramp));
        if (FILE* f = fopen(fail, "w")) fclose(f);
        show("SetGammaRamp(CALIBRATE, half the identity), the calibrator failing", g->SetGammaRamp(1, &ramp));
        DeleteFileA(fail);
        show("SetGammaRamp(CALIBRATE, NULL)", g->SetGammaRamp(1, nullptr));
        show("SetGammaRamp(0, NULL)", g->SetGammaRamp(0, nullptr));
        g->Release();
    } else {
        P("  no gamma control on the primary\n");
    }
    if (FILE* f = fopen(log, "r")) {
        char line[256];
        P("  what the calibrator was called with:\n");
        while (fgets(line, sizeof(line), f)) P("    %s", line);
        fclose(f);
    } else {
        P("  the calibrator wasn't called\n");
    }
    if (prim) prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DestroyWindow(hwnd);
    dd->Release();
}

// ---------------------------------------------------------------- PrintScreen

// What the clipboard holds: its formats, and a DIB's header, its masks or colours, and the
// surface's four corners in it (a bottom-up DIB's last row is the surface's first).
static void ClipboardDib(HWND hwnd, int w, int h) {
    if (!OpenClipboard(hwnd)) {
        P("    the clipboard couldn't be opened\n");
        return;
    }
    P("    the clipboard's formats:");
    for (UINT f = EnumClipboardFormats(0); f; f = EnumClipboardFormats(f)) P(" %u", f);
    if (HANDLE ht = GetClipboardData(CF_TEXT)) {
        const char* t = static_cast<const char*>(GlobalLock(ht));
        P("; CF_TEXT \"%.16s\"", t ? t : "");
        GlobalUnlock(ht);
    }
    P("\n");
    HANDLE hd = GetClipboardData(CF_DIB);
    const auto* bi = hd ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(hd)) : nullptr;
    if (bi) {
        P("    CF_DIB, %lu bytes: biSize %lu, %ldx%ld, %u plane, %u bits, compression %lu, image size %lu, %ldx%ld a metre, "
          "%lu colours used, %lu important\n",
          static_cast<unsigned long>(GlobalSize(hd)), bi->biSize, bi->biWidth, bi->biHeight, bi->biPlanes, bi->biBitCount,
          bi->biCompression, bi->biSizeImage, bi->biXPelsPerMeter, bi->biYPelsPerMeter, bi->biClrUsed, bi->biClrImportant);
        const auto* extra = reinterpret_cast<const DWORD*>(reinterpret_cast<const BYTE*>(bi) + bi->biSize);
        const DWORD colours = bi->biCompression == BI_BITFIELDS ? 3 : bi->biClrUsed ? bi->biClrUsed
                                                                 : bi->biBitCount <= 8 ? 1u << bi->biBitCount
                                                                                       : 0;
        if (bi->biCompression == BI_BITFIELDS) {
            P("      masks %08lx %08lx %08lx\n", extra[0], extra[1], extra[2]);
        } else if (colours) {
            P("      colours [0] %08lx [1] %08lx [2] %08lx [255] %08lx; all of them:", extra[0], extra[1], extra[2], extra[colours - 1]);
            for (DWORD i = 0; i < colours; i++) P("%s%06lx", i % 16 ? " " : "\n       ", extra[i] & 0xFFFFFF);
            P("\n");
        }
        const BYTE* bits = reinterpret_cast<const BYTE*>(extra + colours);
        const LONG rows = bi->biHeight < 0 ? -bi->biHeight : bi->biHeight;
        const size_t stride = (size_t(bi->biWidth) * bi->biBitCount + 31) / 32 * 4;
        const size_t need = bi->biSize + colours * 4 + stride * size_t(rows);
        if (bi->biWidth >= w && rows >= h && bi->biBitCount >= 8 && GlobalSize(hd) >= need) {
            auto px = [&](int x, int y) {
                const BYTE* row = bits + stride * size_t(bi->biHeight < 0 ? y : rows - 1 - y);
                DWORD v = 0;
                memcpy(&v, row + size_t(x) * (bi->biBitCount / 8), bi->biBitCount / 8);
                return v;
            };
            P("      the corners: top left %lx, top right %lx, bottom left %lx, bottom right %lx; (1, 1) %lx\n", px(0, 0), px(w - 1, 0),
              px(0, h - 1), px(w - 1, h - 1), px(1, 1));
        }
        GlobalUnlock(hd);
    }
    CloseClipboard();
}

// The clipboard emptied and given a text of its own, to tell whether ddraw.dll replaced it.
static void ClipboardSentinel(HWND hwnd) {
    if (!OpenClipboard(hwnd)) return;
    EmptyClipboard();
    if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 9)) {
        if (char* t = static_cast<char*>(GlobalLock(g))) {
            memcpy(t, "fmtprobe", 9);
            GlobalUnlock(g);
        }
        if (!SetClipboardData(CF_TEXT, g)) GlobalFree(g);
    }
    CloseClipboard();
}

// The primary filled with `other` but for its four corners (tl, tr, bl, br), through a lock.
static void FillCorners(IDirectDrawSurface7* s, DWORD bytes, DWORD other, DWORD tl, DWORD tr, DWORD bl, DWORD br) {
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return;
    for (DWORD y = 0; y < l.dwHeight; y++) {
        BYTE* row = static_cast<BYTE*>(l.lpSurface) + y * l.lPitch;
        for (DWORD x = 0; x < l.dwWidth; x++) {
            const bool top = y == 0, bottom = y == l.dwHeight - 1, left = x == 0, right = x == l.dwWidth - 1;
            const DWORD v = top && left ? tl : top && right ? tr : bottom && left ? bl : bottom && right ? br : other;
            memcpy(row + x * bytes, &v, bytes);
        }
    }
    s->Unlock(nullptr);
}

// PrintScreen with EnablePrintScreen under HKLM\Software\Microsoft\DirectDraw, which ddraw.dll
// reads as a DirectDraw object is made: its window procedure copies the primary to the
// clipboard at the key-up (WM_KEYUP VK_SNAPSHOT, sent here; the system's own PrintScreen at the
// end). Without the value, then with it.
void PrintScreenCopy() {
    P("\nPrintScreen (EnablePrintScreen under HKLM\\Software\\Microsoft\\DirectDraw; WM_KEYUP VK_SNAPSHOT sent):\n");
    HKEY key = nullptr;
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr) !=
        ERROR_SUCCESS) {
        P("  the key couldn't be opened (not an administrator?)\n");
        return;
    }
    BYTE old[64];
    DWORD oldType = 0, oldSize = sizeof(old);
    const bool had = RegQueryValueExA(key, "EnablePrintScreen", nullptr, &oldType, old, &oldSize) == ERROR_SUCCESS;
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe printscreen";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr, wc.hInstance,
                                nullptr);
    Pump(200);
    auto snapshot = [&](const char* what) {
        ClipboardSentinel(hwnd);
        SendMessageA(hwnd, WM_KEYUP, VK_SNAPSHOT, 0xC1370001);
        Pump(200);
        P("  %s:\n", what);
        ClipboardDib(hwnd, 640, 480);
    };
    for (int on = 0; on < 2; on++) {
        if (on) {
            const DWORD one = 1;
            RegSetValueExA(key, "EnablePrintScreen", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        } else {
            RegDeleteValueA(key, "EnablePrintScreen");
        }
        P(" %s:\n", on ? "EnablePrintScreen 1 (a DWORD)" : "no EnablePrintScreen");
        IDirectDraw7* dd = NewDD7();  // (the value read now)
        if (!dd) continue;
        HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        P("  SetCooperativeLevel(EXCLUSIVE | FULLSCREEN): 0x%08lx\n", hr);
        // 16 bits; 8 without a palette, with one, without one again; 32.
        static const DWORD kDepths[] = {16, 8, 8, 8, 32};
        for (int m = 0; m < 5 && (on || m == 0); m++) {
            const DWORD bpp = kDepths[m];
            hr = dd->SetDisplayMode(640, 480, bpp, 0, 0);
            Pump(300);
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS;
            pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            IDirectDrawSurface7* prim = nullptr;
            const HRESULT ch = dd->CreateSurface(&pd, &prim, nullptr);
            char what[160];
            DDPIXELFORMAT pf = {};
            pf.dwSize = sizeof(pf);
            if (prim) prim->GetPixelFormat(&pf);
            IDirectDrawPalette* pal = nullptr;
            if (prim && bpp == 8 && m == 2) {
                PALETTEENTRY e[256];
                for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
                dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
                if (pal) prim->SetPalette(pal);
            }
            snprintf(what, sizeof(what), "640x480x%lu (0x%08lx), the primary 0x%08lx (masks %lx %lx %lx)%s", bpp, hr, ch, pf.dwRBitMask,
                     pf.dwGBitMask, pf.dwBBitMask,
                     bpp != 8 ? "" : pal ? ", a palette of red i, green 255-i, blue i/2 on it" : ", no palette");
            if (prim) {
                if (bpp == 8) FillCorners(prim, 1, 0, 1, 2, 3, 255);
                else if (bpp == 16) FillCorners(prim, 2, pf.dwRBitMask == 0x7C00 ? 0x0421 : 0x0841, pf.dwRBitMask, pf.dwGBitMask,
                                                pf.dwBBitMask, 0xFFFF);
                else FillCorners(prim, bpp / 8, 0x102030, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF);
            }
            snapshot(what);
            if (bpp == 8 && !pal) {
                // What ddraw.dll's copy takes the colours from then: GDI's palette of the screen.
                PALETTEENTRY sys[256] = {};
                HDC sdc = GetDC(nullptr);
                const UINT got = GetSystemPaletteEntries(sdc, 0, 256, sys);
                ReleaseDC(nullptr, sdc);
                P("    GetSystemPaletteEntries: %u;", got);
                for (int i = 0; i < 256; i++) P("%s%02x%02x%02x", i % 16 ? " " : "\n       ", sys[i].peRed, sys[i].peGreen, sys[i].peBlue);
                P("\n");
            }
            if (pal) pal->Release();
            if (prim) prim->Release();
        }
        if (on) {
            // A flip chain: what the front shows after a flip.
            hr = dd->SetDisplayMode(640, 480, 16, 0, 0);
            Pump(300);
            DDSURFACEDESC2 fd = {};
            fd.dwSize = sizeof(fd);
            fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
            fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
            fd.dwBackBufferCount = 1;
            IDirectDrawSurface7* front = nullptr;
            const HRESULT ch = dd->CreateSurface(&fd, &front, nullptr);
            IDirectDrawSurface7* back = nullptr;
            DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
            if (front) front->GetAttachedSurface(&bc, &back);
            if (front && back) {
                FillCorners(front, 2, 0x1111, 0x1111, 0x1111, 0x1111, 0x1111);
                FillCorners(back, 2, 0x2222, 0x2222, 0x2222, 0x2222, 0x2222);
                const HRESULT fl = front->Flip(nullptr, DDFLIP_WAIT);
                char what[128];
                snprintf(what, sizeof(what), "a flip chain (0x%08lx), the front filled 1111 and the back 2222, then a flip (0x%08lx)",
                         ch, fl);
                snapshot(what);
            }
            if (back) back->Release();
            if (front) front->Release();
            // The system's own PrintScreen (the key pressed and let go), with the primary.
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS;
            pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            IDirectDrawSurface7* prim = nullptr;
            dd->CreateSurface(&pd, &prim, nullptr);
            if (prim) {
                FillCorners(prim, 2, 0x0841, 0xF800, 0x07E0, 0x001F, 0xFFFF);
                ClipboardSentinel(hwnd);
                SetForegroundWindow(hwnd);
                keybd_event(VK_SNAPSHOT, 0x37, 0, 0);
                keybd_event(VK_SNAPSHOT, 0x37, KEYEVENTF_KEYUP, 0);
                Pump(600);
                P("  the PrintScreen key pressed and let go (keybd_event), 640x480x16:\n");
                ClipboardDib(hwnd, 640, 480);
                prim->Release();
            }
        }
        // In normal mode (the window not hooked).
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        Pump(300);
        DDSURFACEDESC2 pd = {};
        pd.dwSize = sizeof(pd);
        pd.dwFlags = DDSD_CAPS;
        pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        IDirectDrawSurface7* prim = nullptr;
        dd->CreateSurface(&pd, &prim, nullptr);
        snapshot("normal mode, a primary made");
        if (prim) prim->Release();
        dd->Release();
    }
    if (had) RegSetValueExA(key, "EnablePrintScreen", 0, oldType, old, oldSize);
    else RegDeleteValueA(key, "EnablePrintScreen");
    RegCloseKey(key);
    DestroyWindow(hwnd);
    ChangeDisplaySettingsA(nullptr, 0);
}

// ---------------------------------------------------------------- GDI's palette of the screen

// GDI's palette of an 8-bit screen in exclusive mode (GetSystemPaletteEntries, GetSystemPaletteUse,
// the screen's caps): with no palette on the primary, with one (made with and without
// DDPCAPS_ALLOW256), after SetEntries, with one on the back buffer or on a plain surface alone,
// after the palette and the primary are released; parts of it asked for; and in normal mode.
void ScreenPalette() {
    P("\nGDI's palette of the screen (GetSystemPaletteEntries) with DirectDraw's palettes, 640x480x8 exclusive:\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe screen palette";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr,
                                wc.hInstance, nullptr);
    Pump(200);
    auto state = [](const char* what) {
        PALETTEENTRY sys[256];
        memset(sys, 0xEE, sizeof(sys));
        HDC sdc = GetDC(nullptr);
        const UINT got = GetSystemPaletteEntries(sdc, 0, 256, sys);
        P("  %s:\n    GetSystemPaletteEntries %u, GetSystemPaletteUse %u; caps: %d bits, raster 0x%x, palette of %d, %d reserved, %d colours, "
          "resolution %d; entries (with their flags where not 0):",
          what, got, GetSystemPaletteUse(sdc), GetDeviceCaps(sdc, BITSPIXEL), GetDeviceCaps(sdc, RASTERCAPS),
          GetDeviceCaps(sdc, SIZEPALETTE), GetDeviceCaps(sdc, NUMRESERVED), GetDeviceCaps(sdc, NUMCOLORS), GetDeviceCaps(sdc, COLORRES));
        ReleaseDC(nullptr, sdc);
        for (int i = 0; i < 256; i++) {
            P("%s%02x%02x%02x", i % 16 ? " " : "\n       ", sys[i].peRed, sys[i].peGreen, sys[i].peBlue);
            if (sys[i].peFlags) P("/%x", sys[i].peFlags);
        }
        P("\n");
    };
    state("before DirectDraw (the desktop)");
    IDirectDraw7* dd = NewDD7();
    if (!dd) return;
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT mode = dd->SetDisplayMode(640, 480, 8, 0, 0);
    Pump(300);
    P("  SetCooperativeLevel 0x%08lx, SetDisplayMode(640, 480, 8) 0x%08lx\n", hr, mode);
    state("the mode set, no primary");
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    fd.dwBackBufferCount = 1;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr, *plain = nullptr;
    hr = dd->CreateSurface(&fd, &front, nullptr);
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (front) front->GetAttachedSurface(&bc, &back);
    DDSURFACEDESC2 od = {};
    od.dwSize = sizeof(od);
    od.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    od.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    od.dwWidth = od.dwHeight = 16;
    dd->CreateSurface(&od, &plain, nullptr);
    P("  a flip chain 0x%08lx\n", hr);
    if (front && back && plain) {
        state("a primary without a palette");
        // Palettes: A red i, green 255 - i, blue i / 2; B the same turned round (red 255 - i, green i / 2, blue i).
        PALETTEENTRY a[256], b[256];
        for (int i = 0; i < 256; i++) {
            a[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
            b[i] = {BYTE(255 - i), BYTE(i / 2), BYTE(i), 0};
        }
        IDirectDrawPalette *pa = nullptr, *pb = nullptr, *pc = nullptr;
        dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, a, &pa, nullptr);
        dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, b, &pb, nullptr);
        dd->CreatePalette(DDPCAPS_8BIT, a, &pc, nullptr);
        if (pa && pb && pc) {
            hr = plain->SetPalette(pa);
            P("  palette A (red i, green 255-i, blue i/2; ALLOW256) on a plain surface 0x%08lx\n", hr);
            state("A on a plain surface alone");
            plain->SetPalette(nullptr);
            hr = back->SetPalette(pa);
            P("  A on the back buffer 0x%08lx\n", hr);
            state("A on the back buffer alone");
            back->SetPalette(nullptr);
            hr = front->SetPalette(pa);
            Pump(100);
            P("  A on the primary 0x%08lx\n", hr);
            state("A on the primary");
            PALETTEENTRY four[4] = {{1, 2, 3, 0}, {4, 5, 6, 0}, {7, 8, 9, 0}, {10, 11, 12, 0}};
            hr = pa->SetEntries(0, 0, 4, four);
            const HRESULT hr2 = pa->SetEntries(0, 100, 4, four);
            const HRESULT hr3 = pa->SetEntries(0, 252, 4, four);
            Pump(100);
            P("  SetEntries of 010203 040506 070809 0a0b0c at 0, 100 and 252: 0x%08lx 0x%08lx 0x%08lx\n", hr, hr2, hr3);
            state("A after SetEntries");
            // Parts of it.
            HDC sdc = GetDC(nullptr);
            PALETTEENTRY part[32];
            memset(part, 0xEE, sizeof(part));
            const UINT n1 = GetSystemPaletteEntries(sdc, 100, 4, part);
            P("  GetSystemPaletteEntries(100, 4): %u: %02x%02x%02x %02x%02x%02x %02x%02x%02x %02x%02x%02x, the next %02x%02x%02x\n", n1,
              part[0].peRed, part[0].peGreen, part[0].peBlue, part[1].peRed, part[1].peGreen, part[1].peBlue, part[2].peRed,
              part[2].peGreen, part[2].peBlue, part[3].peRed, part[3].peGreen, part[3].peBlue, part[4].peRed, part[4].peGreen,
              part[4].peBlue);
            memset(part, 0xEE, sizeof(part));
            const UINT n2 = GetSystemPaletteEntries(sdc, 250, 20, part);
            const UINT n3 = GetSystemPaletteEntries(sdc, 0, 256, nullptr), n4 = GetSystemPaletteEntries(sdc, 0, 0, part);
            const UINT n5 = GetSystemPaletteEntries(sdc, 256, 1, part), n6 = GetSystemPaletteEntries(sdc, 300, 4, part);
            P("  (250, 20): %u, entry 5 of them %02x%02x%02x, entry 6 %02x%02x%02x; (0, 256, NULL): %u; (0, 0): %u; (256, 1): %u; (300, 4): %u\n",
              n2, part[5].peRed, part[5].peGreen, part[5].peBlue, part[6].peRed, part[6].peGreen, part[6].peBlue, n3, n4, n5, n6);
            HDC wdc = GetDC(hwnd);
            HDC mdc = CreateCompatibleDC(wdc);
            memset(part, 0xEE, sizeof(part));
            const UINT n7 = GetSystemPaletteEntries(wdc, 0, 4, part);
            const UINT n8 = GetSystemPaletteEntries(mdc, 0, 4, part + 4);
            P("  on the window's DC (0, 4): %u: %02x%02x%02x %02x%02x%02x; on a memory DC: %u: %02x%02x%02x %02x%02x%02x; NULL DC: %u\n", n7,
              part[0].peRed, part[0].peGreen, part[0].peBlue, part[1].peRed, part[1].peGreen, part[1].peBlue, n8, part[4].peRed,
              part[4].peGreen, part[4].peBlue, part[5].peRed, part[5].peGreen, part[5].peBlue,
              GetSystemPaletteEntries(nullptr, 0, 4, part + 8));
            DeleteDC(mdc);
            ReleaseDC(hwnd, wdc);
            ReleaseDC(nullptr, sdc);
            hr = front->SetPalette(pb);
            Pump(100);
            P("  palette B (red 255-i, green i/2, blue i; ALLOW256) on the primary instead 0x%08lx\n", hr);
            state("B on the primary");
            hr = front->Flip(nullptr, DDFLIP_WAIT);
            Pump(100);
            P("  Flip 0x%08lx\n", hr);
            state("B on the primary, flipped");
            hr = front->SetPalette(pc);
            Pump(100);
            P("  palette C (A's colours, without ALLOW256) on the primary instead 0x%08lx\n", hr);
            state("C on the primary");
            PALETTEENTRY back4[256];
            memset(back4, 0xEE, sizeof(back4));
            hr = pc->GetEntries(0, 0, 256, back4);
            P("  C's GetEntries 0x%08lx: [0] %02x%02x%02x/%x [1] %02x%02x%02x/%x [254] %02x%02x%02x/%x [255] %02x%02x%02x/%x\n", hr,
              back4[0].peRed, back4[0].peGreen, back4[0].peBlue, back4[0].peFlags, back4[1].peRed, back4[1].peGreen, back4[1].peBlue,
              back4[1].peFlags, back4[254].peRed, back4[254].peGreen, back4[254].peBlue, back4[254].peFlags, back4[255].peRed,
              back4[255].peGreen, back4[255].peBlue, back4[255].peFlags);
            hr = front->SetPalette(nullptr);
            Pump(100);
            P("  SetPalette(NULL) on the primary 0x%08lx\n", hr);
            state("the palette taken off the primary");
            front->SetPalette(pb);
            Pump(100);
        }
        if (pa) pa->Release();
        if (pc) pc->Release();
        if (pb) {
            const ULONG left = pb->Release();
            Pump(100);
            P("  B on the primary again, then released (%lu left)\n", left);
            state("B released, still on the primary");
        }
    }
    if (plain) plain->Release();
    if (back) back->Release();
    if (front) front->Release();
    Pump(100);
    state("the primary released");
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    Pump(300);
    state("normal mode again (the desktop)");
    dd->Release();
    DestroyWindow(hwnd);
    ChangeDisplaySettingsA(nullptr, 0);
}

// A palette's entries as GetEntries gives them back, their peFlags above all: made with and
// without DDPCAPS_ALLOW256 from entries whose flags are 0 or set, before it is on a surface, on
// a plain surface, on the back buffer, on the primary, after SetEntries there, and taken off
// again; in an 8-bit exclusive mode, and on an 8-bit plain surface in normal mode.
void PaletteFlags() {
    P("\nA palette's entries read back (GetEntries: colour/peFlags), 640x480x8 exclusive:\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe palette flags";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowExA(0, wc.lpszClassName, "fmtprobe", WS_POPUP | WS_VISIBLE, 0, 0, 640, 480, nullptr, nullptr,
                                wc.hInstance, nullptr);
    Pump(200);
    IDirectDraw7* dd = NewDD7();
    if (!dd) return;
    auto show = [](const char* what, IDirectDrawPalette* pal) {
        PALETTEENTRY e[256];
        memset(e, 0xEE, sizeof(e));
        DWORD caps = 0;
        const HRESULT hc = pal->GetCaps(&caps), hr = pal->GetEntries(0, 0, 256, e);
        int count[256] = {};
        for (int i = 0; i < 256; i++) count[e[i].peFlags]++;
        P("    %s: caps 0x%lx (0x%08lx), GetEntries 0x%08lx:", what, caps, hc, hr);
        static const int kShown[] = {0, 1, 2, 9, 10, 100, 101, 245, 246, 253, 254, 255};
        for (int i : kShown) P(" [%d] %02x%02x%02x/%x", i, e[i].peRed, e[i].peGreen, e[i].peBlue, e[i].peFlags);
        P("; flags:");
        for (int f = 0; f < 256; f++)
            if (count[f]) P(" %d of %x", count[f], f);
        // (where the flags change along the palette)
        P("; runs:");
        for (int i = 0, from = 0; i <= 256; i++)
            if (i == 256 || e[i].peFlags != e[from].peFlags) {
                P(" %d-%d %x", from, i - 1, e[from].peFlags);
                from = i;
            }
        P("\n");
    };
    for (int pass = 0; pass < 2; pass++) {
        IDirectDrawSurface7 *front = nullptr, *back = nullptr, *plain = nullptr;
        HRESULT hr;
        if (pass == 0) {
            hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
            const HRESULT mode = dd->SetDisplayMode(640, 480, 8, 0, 0);
            Pump(300);
            DDSURFACEDESC2 fd = {};
            fd.dwSize = sizeof(fd);
            fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
            fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
            fd.dwBackBufferCount = 1;
            const HRESULT ch = dd->CreateSurface(&fd, &front, nullptr);
            DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
            if (front) front->GetAttachedSurface(&bc, &back);
            P("  SetCooperativeLevel 0x%08lx, SetDisplayMode(640, 480, 8) 0x%08lx, a flip chain 0x%08lx\n", hr, mode, ch);
        } else {
            dd->RestoreDisplayMode();
            hr = dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
            Pump(300);
            P("\n  normal mode (0x%08lx), the palettes on an 8-bit plain surface in system memory:\n", hr);
        }
        DDSURFACEDESC2 od = {};
        od.dwSize = sizeof(od);
        od.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        od.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
        od.dwWidth = od.dwHeight = 16;
        od.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
        od.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
        od.ddpfPixelFormat.dwRGBBitCount = 8;
        hr = dd->CreateSurface(&od, &plain, nullptr);
        if (!plain || (pass == 0 && (!front || !back))) {
            P("  surfaces not made (0x%08lx)\n", hr);
        } else {
            struct Kind {
                const char* name;
                DWORD caps;
                BYTE flags;  // the entries' peFlags as given
            };
            static const Kind kKinds[] = {{"8BIT, flags 0", DDPCAPS_8BIT, 0},
                                          {"8BIT | ALLOW256, flags 0", DDPCAPS_8BIT | DDPCAPS_ALLOW256, 0},
                                          {"8BIT, flags 0xff", DDPCAPS_8BIT, 0xFF},
                                          {"8BIT | ALLOW256, flags 0xff", DDPCAPS_8BIT | DDPCAPS_ALLOW256, 0xFF},
                                          {"8BIT, flags 0x02 (PC_EXPLICIT)", DDPCAPS_8BIT, 0x02},
                                          {"8BIT | INITIALIZE, flags 0", DDPCAPS_8BIT | DDPCAPS_INITIALIZE, 0}};
            for (const Kind& k : kKinds) {
                PALETTEENTRY e[256];
                for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), k.flags};
                IDirectDrawPalette* pal = nullptr;
                hr = dd->CreatePalette(k.caps, e, &pal, nullptr);
                P("  a palette of %s (red i, green 255-i, blue i/2): 0x%08lx\n", k.name, hr);
                if (!pal) continue;
                show("just made", pal);
                hr = plain->SetPalette(pal);
                P("    on the plain surface 0x%08lx\n", hr);
                show("on a plain surface", pal);
                PALETTEENTRY four[4] = {{1, 2, 3, 0}, {4, 5, 6, 0x01}, {7, 8, 9, 0x04}, {10, 11, 12, 0xFF}};
                hr = pal->SetEntries(0, 100, 4, four);
                P("    SetEntries at 100 of 010203/0 040506/1 070809/4 0a0b0c/ff: 0x%08lx\n", hr);
                show("after SetEntries on the plain surface", pal);
                plain->SetPalette(nullptr);
                show("off the plain surface", pal);
                if (pass == 0) {
                    hr = back->SetPalette(pal);
                    P("    on the back buffer 0x%08lx\n", hr);
                    show("on the back buffer", pal);
                    back->SetPalette(nullptr);
                    hr = front->SetPalette(pal);
                    Pump(100);
                    P("    on the primary 0x%08lx\n", hr);
                    show("on the primary", pal);
                    const HRESULT h0 = pal->SetEntries(0, 0, 4, four), h1 = pal->SetEntries(0, 104, 4, four);
                    const HRESULT h2 = pal->SetEntries(0, 252, 4, four);
                    P("    SetEntries of the same four at 0, 104 and 252: 0x%08lx 0x%08lx 0x%08lx\n", h0, h1, h2);
                    show("after SetEntries on the primary", pal);
                    PALETTEENTRY one[1];
                    memset(one, 0xEE, sizeof(one));
                    hr = pal->GetEntries(0, 105, 1, one);
                    P("    GetEntries(105, 1) 0x%08lx: %02x%02x%02x/%x\n", hr, one[0].peRed, one[0].peGreen, one[0].peBlue, one[0].peFlags);
                    front->Flip(nullptr, DDFLIP_WAIT);
                    show("after a flip", pal);
                    hr = front->SetPalette(nullptr);
                    Pump(100);
                    P("    SetPalette(NULL) on the primary 0x%08lx\n", hr);
                    show("off the primary", pal);
                    hr = pal->SetEntries(0, 108, 4, four);
                    P("    SetEntries at 108, on no surface: 0x%08lx\n", hr);
                    show("after SetEntries on no surface", pal);
                }
                pal->Release();
            }
        }
        if (plain) plain->Release();
        if (back) back->Release();
        if (front) front->Release();
    }
    dd->Release();
    DestroyWindow(hwnd);
    ChangeDisplaySettingsA(nullptr, 0);
}

// Which windows a windowed primary's blits show in: the cooperative level's, another of the
// program's, a child window, none (the desktop); with a clipper on the window and without one.
// The screen is read back with GetPixel, a moment after each blit.
namespace {
struct Windowed {
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7* prim = nullptr;
    IDirectDrawClipper* clip = nullptr;
    // A fill of the window's client area (or of `r`, on the screen) through the primary.
    HRESULT Fill(HWND h, bool clipper, COLORREF c, const RECT* r = nullptr) {
        if (clipper) clip->SetHWnd(0, h);
        prim->SetClipper(clipper ? clip : nullptr);
        RECT client;
        GetClientRect(h, &client);
        MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&client), 2);
        RECT to = r ? *r : client;
        DDPIXELFORMAT pf = {};
        pf.dwSize = sizeof(pf);
        prim->GetPixelFormat(&pf);
        // (Colours of full channels only: each mask whole or not at all.)
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = (GetRValue(c) ? pf.dwRBitMask : 0) | (GetGValue(c) ? pf.dwGBitMask : 0) | (GetBValue(c) ? pf.dwBBitMask : 0);
        return prim->Blt(&to, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    }
};
DWORD OnScreen(int x, int y) {
    HDC dc = GetDC(nullptr);
    const COLORREF c = GetPixel(dc, x, y);
    ReleaseDC(nullptr, dc);
    return c == CLR_INVALID ? 0xFFFFFFFF : RGB(GetBValue(c), GetGValue(c), GetRValue(c));  // 0xRRGGBB
}
DWORD InWindow(HWND h, int x, int y) {
    POINT p = {x, y};
    ClientToScreen(h, &p);
    return OnScreen(p.x, p.y);
}
HWND Shown(const char* cls, int x, int y, int w, int h, HWND parent, DWORD style) {
    HWND hwnd = CreateWindowExA(0, cls, "fmtprobe", style | WS_VISIBLE, x, y, w, h, parent, nullptr, GetModuleHandleA(nullptr), nullptr);
    UpdateWindow(hwnd);
    Pump(100);
    return hwnd;
}
}  // namespace

void WindowedPictures(IDirectDraw7* dd) {
    P("\nA windowed primary's blits, and the windows they show in (colours 0xrrggbb read from the screen; windows are painted grey):\n");
    WNDCLASSA wc = {};
    wc.lpfnWndProc = DefWindowProcA;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = "fmtprobe windowed";
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH));
    RegisterClassA(&wc);
    const char* cls = wc.lpszClassName;
    const COLORREF red = RGB(255, 0, 0), green = RGB(0, 255, 0), blue = RGB(0, 0, 255), yellow = RGB(255, 255, 0);
    const DWORD top = WS_POPUP | WS_BORDER;
    Windowed w;
    w.dd = dd;
    HWND a = Shown(cls, 20, 20, 240, 180, nullptr, top);
    HRESULT hr = dd->SetCooperativeLevel(a, DDSCL_NORMAL);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    const HRESULT hp = dd->CreateSurface(&d, &w.prim, nullptr), hc = dd->CreateClipper(0, &w.clip, nullptr);
    P("  SetCooperativeLevel(window A, NORMAL) 0x%08lx, the primary 0x%08lx, a clipper 0x%08lx\n", hr, hp, hc);
    if (w.prim && w.clip) {
        hr = w.Fill(a, true, red);
        Pump(2500);  // (dd2d9 and other wrappers make a device first)
        P("  A filled red, with a clipper on it: 0x%08lx, A 0x%06lx\n", hr, InWindow(a, 100, 100));
        HWND b = Shown(cls, 300, 20, 240, 180, nullptr, top);
        hr = w.Fill(b, true, green);
        Pump(600);
        P("  another window B filled green, with a clipper on it: 0x%08lx, B 0x%06lx, A 0x%06lx\n", hr, InWindow(b, 100, 100),
          InWindow(a, 100, 100));
        hr = w.Fill(b, false, blue);
        Pump(600);
        P("  B filled blue, with no clipper: 0x%08lx, B 0x%06lx, A 0x%06lx\n", hr, InWindow(b, 100, 100), InWindow(a, 100, 100));
        RECT over = {200, 60, 400, 100};
        const DWORD between = OnScreen(280, 80);
        hr = w.Fill(a, false, yellow, &over);
        Pump(600);
        P("  200,60-400,100 filled yellow with no clipper: 0x%08lx, A at its right 0x%06lx, between the windows 0x%06lx (0x%06lx "
          "before), B at its left 0x%06lx\n",
          hr, OnScreen(230, 80), OnScreen(280, 80), between, OnScreen(330, 80));
        hr = w.Fill(a, true, green, &over);
        Pump(600);
        P("  the same filled green with a clipper on A: 0x%08lx, A 0x%06lx, between 0x%06lx, B 0x%06lx\n", hr, OnScreen(230, 80),
          OnScreen(280, 80), OnScreen(330, 80));
        DestroyWindow(b);
        InvalidateRect(nullptr, nullptr, TRUE);
        Pump(300);
        w.Fill(a, true, red);
        Pump(300);
        InvalidateRect(a, nullptr, TRUE);
        Pump(20);
        const DWORD soon = InWindow(a, 100, 100);
        Pump(600);
        P("  A filled red, then repainted by its own window class: 0x%06lx, 0.6 s later 0x%06lx\n", soon, InWindow(a, 100, 100));
        w.Fill(a, true, red);
        Pump(300);
        SetWindowPos(a, nullptr, 60, 240, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        Pump(600);
        P("  A filled red, then moved: 0x%06lx at its new place, 0x%06lx at the old one\n", InWindow(a, 100, 100), OnScreen(100, 60));
        SetWindowPos(a, nullptr, 20, 20, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
        Pump(300);
        for (const DWORD style : {DWORD(0), DWORD(WS_CLIPCHILDREN)}) {
            HWND parent = Shown(cls, 300, 20, 240, 180, nullptr, top | style), child = Shown(cls, 20, 20, 160, 100, parent, WS_CHILD);
            hr = dd->SetCooperativeLevel(parent, DDSCL_NORMAL);
            const HRESULT hf = w.Fill(child, true, blue);
            Pump(600);
            P("  a child window filled blue, with a clipper on it, SetCooperativeLevel on its parent%s (0x%08lx): 0x%08lx, the child "
              "0x%06lx, the parent beside it 0x%06lx\n",
              style ? " with WS_CLIPCHILDREN" : "", hr, hf, InWindow(child, 60, 60), InWindow(parent, 8, 8));
            const HRESULT hg = w.Fill(parent, true, green);
            Pump(600);
            P("    the parent filled green, with a clipper on it: 0x%08lx, the child 0x%06lx, beside it 0x%06lx\n", hg,
              InWindow(child, 60, 60), InWindow(parent, 8, 8));
            dd->SetCooperativeLevel(a, DDSCL_NORMAL);
            DestroyWindow(parent);
            Pump(100);
        }
    }
    if (w.prim) w.prim->Release();
    if (w.clip) w.clip->Release();
    w.prim = nullptr, w.clip = nullptr;
    DestroyWindow(a);
    // No window given at all.
    IDirectDraw7* none = NewDD7();
    if (!none) return;
    hr = none->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    none->CreateSurface(&d, &w.prim, nullptr);
    none->CreateClipper(0, &w.clip, nullptr);
    if (w.prim && w.clip) {
        HWND e = Shown(cls, 20, 20, 240, 180, nullptr, top);
        const HRESULT h1 = w.Fill(e, true, red);
        Pump(2500);
        const DWORD c1 = InWindow(e, 100, 100);
        const HRESULT h2 = w.Fill(e, false, green);
        Pump(600);
        P("  SetCooperativeLevel(NULL, NORMAL) 0x%08lx: a window filled red with a clipper on it 0x%08lx, 0x%06lx; green with none "
          "0x%08lx, 0x%06lx\n",
          hr, h1, c1, h2, InWindow(e, 100, 100));
        DestroyWindow(e);
        HWND f = Shown(cls, 300, 20, 240, 180, nullptr, top);
        const HRESULT h3 = w.Fill(f, false, blue);
        Pump(1500);
        P("    a new window filled blue, none ever clipped to it: 0x%08lx, 0x%06lx\n", h3, InWindow(f, 100, 100));
        DestroyWindow(f);
    }
    if (w.clip) w.clip->Release();
    if (w.prim) w.prim->Release();
    none->Release();
    InvalidateRect(nullptr, nullptr, TRUE);
}
