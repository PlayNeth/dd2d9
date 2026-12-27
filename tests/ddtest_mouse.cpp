// ddtest mouse: the mouse translation and video windows.
#include "ddtest.h"

// Through the import table each time (gcc would keep the function's address in a
// register across the whole test, from before dd2d9 translated the import).
__attribute__((noinline)) static int ScreenMetric(int i) { return GetSystemMetrics(i); }

// The mouse with the display mode shown scaled (run with display=borderless): the game
// sees its own mode's coordinates, its window as its screen.
// A one-frame, 32x24, 24-bit uncompressed AVI (for the MCI video checks).
static bool WriteTinyAvi(const char* path) {
    const DWORD w = 32, h = 24, frame = w * 3 * h;
    std::vector<uint8_t> f;
    auto u32 = [&](DWORD v) { for (int i = 0; i < 4; i++) f.push_back(uint8_t(v >> (8 * i))); };
    auto u16 = [&](WORD v) { f.push_back(uint8_t(v)); f.push_back(uint8_t(v >> 8)); };
    auto tag = [&](const char* t) { f.insert(f.end(), t, t + 4); };
    auto patch = [&](size_t at, DWORD v) { for (int i = 0; i < 4; i++) f[at + i] = uint8_t(v >> (8 * i)); };
    tag("RIFF"); const size_t riff = f.size(); u32(0); tag("AVI ");
    tag("LIST"); const size_t hdrl = f.size(); u32(0); tag("hdrl");
    tag("avih"); u32(56);
    u32(100000); u32(0); u32(0); u32(0x10); u32(1); u32(0); u32(1); u32(frame); u32(w); u32(h); u32(0); u32(0); u32(0); u32(0);
    tag("LIST"); const size_t strl = f.size(); u32(0); tag("strl");
    tag("strh"); u32(56);
    tag("vids"); u32(0); u32(0); u16(0); u16(0); u32(0); u32(1); u32(10); u32(0); u32(1); u32(frame); u32(DWORD(-1)); u32(0);
    u16(0); u16(0); u16(WORD(w)); u16(WORD(h));
    tag("strf"); u32(40);
    u32(40); u32(w); u32(h); u16(1); u16(24); u32(0); u32(frame); u32(0); u32(0); u32(0); u32(0);
    patch(strl, DWORD(f.size() - strl - 4));
    patch(hdrl, DWORD(f.size() - hdrl - 4));
    tag("LIST"); const size_t movi = f.size(); u32(0); tag("movi");
    const DWORD chunkAt = DWORD(f.size() - movi - 4);
    tag("00db"); u32(frame);
    for (DWORD i = 0; i < frame; i++) f.push_back(uint8_t(i * 7));
    patch(movi, DWORD(f.size() - movi - 4));
    tag("idx1"); u32(16); tag("00db"); u32(0x10); u32(chunkAt); u32(frame);
    patch(riff, DWORD(f.size() - 8));
    FILE* out = fopen(path, "wb");
    if (!out) return false;
    const bool ok = fwrite(f.data(), 1, f.size(), out) == f.size();
    fclose(out);
    return ok;
}

// A popup's procedure that paints its background (blue) and returns 0, as many do.
static LRESULT CALLBACK OwnErasePopupProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_ERASEBKGND) {
        RECT rc = {0, 0, 4, 4};
        HBRUSH blue = CreateSolidBrush(RGB(0, 0, 255));
        FillRect(reinterpret_cast<HDC>(wp), &rc, blue);
        DeleteObject(blue);
        return 0;
    }
    return DefWindowProcA(h, msg, wp, lp);
}

// MCI commands from a second thread, which Windows refuses (a device answers only the thread
// that opened it): the commands' answers.
struct OtherThreadMci {
    MCIDEVICEID id;      // MCI_STOP and MCI_CLOSE for this device, or
    const char* string;  // this command string
    MCIERROR stop, close;
};

static DWORD WINAPI OtherThreadMciProc(void* p) {
    auto* m = static_cast<OtherThreadMci*>(p);
    if (m->string) {
        m->close = mciSendStringA(m->string, nullptr, 0, nullptr);
    } else {
        m->stop = mciSendCommandA(m->id, MCI_STOP, 0, 0);
        m->close = mciSendCommandA(m->id, MCI_CLOSE, 0, 0);
    }
    return 0;
}

static void RunOnOtherThread(OtherThreadMci* m) {
    if (HANDLE t = CreateThread(nullptr, 0, OtherThreadMciProc, m, 0, nullptr)) {
        WaitForSingleObject(t, 5000);
        CloseHandle(t);
    }
}

// A player's window over a frame the GPU drew (Rockman X3's intro: a colour fill flipped to, then
// the movie): nothing new to show, dd2d9 presents nothing over it, as with a frame the CPU wrote.
// Seen by what is painted into the game's window past dd2d9 staying there; a new frame shows.
static void VideoOverGpuFrame(IDirectDraw7* dd, HWND hwnd) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    d.dwBackBufferCount = 1;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr;
    DDSCAPS2 caps = {};
    caps.dwCaps = DDSCAPS_BACKBUFFER;
    if (FAILED(dd->CreateSurface(&d, &front, nullptr)) || FAILED(front->GetAttachedSurface(&caps, &back))) {
        CHECK(false, "a flip chain for a video over it");
        if (front) front->Release();
        return;
    }
    using GetDCFn = HDC(WINAPI*)(HWND);
    using FillFn = int(WINAPI*)(HDC, const RECT*, HBRUSH);
    using PixelFn = COLORREF(WINAPI*)(HDC, int, int);
    using RectFn = BOOL(WINAPI*)(HWND, RECT*);
    const HMODULE u32 = GetModuleHandleA("user32.dll");
    const auto getDC = reinterpret_cast<GetDCFn>(RealExport(u32, "GetDC"));
    const auto fill = reinterpret_cast<FillFn>(RealExport(u32, "FillRect"));
    const auto client = reinterpret_cast<RectFn>(RealExport(u32, "GetClientRect"));
    const auto pixel = reinterpret_cast<PixelFn>(RealExport(GetModuleHandleA("gdi32.dll"), "GetPixel"));
    RECT c = {};
    client(hwnd, &c);
    const int x = c.right / 2, y = c.bottom / 2;
    auto seen = [&] {
        HDC dc = getDC(hwnd);
        const COLORREF p = pixel(dc, x, y) & 0xFFFFFF;
        ReleaseDC(hwnd, dc);
        return p;
    };
    auto show = [&](DWORD color, COLORREF want) {  // (awaited, 5 s at most: a device is made for the first)
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = color;
        back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        front->Flip(nullptr, DDFLIP_WAIT);
        COLORREF p = seen();
        for (int i = 0; i < 250 && p != want; i++, p = seen()) Pump(), Sleep(20);
        return p;
    };
    const COLORREF before = show(0x0000FF, RGB(0, 0, 255));
    if (HWND mw = MCIWndCreateA(hwnd, GetModuleHandleA(nullptr),
                                WS_CHILD | WS_VISIBLE | MCIWNDF_NOPLAYBAR | MCIWNDF_NOMENU | MCIWNDF_NOAUTOSIZEWINDOW,
                                "dd2d9test.avi")) {
        MoveWindow(mw, 0, 0, 32, 24, FALSE);
        for (int i = 0; i < 20; i++) Pump(), Sleep(20);
        HDC dc = getDC(hwnd);
        const RECT r = {x - 20, y - 20, x + 20, y + 20};
        HBRUSH red = CreateSolidBrush(RGB(255, 0, 0));
        fill(dc, &r, red);
        DeleteObject(red);
        ReleaseDC(hwnd, dc);
        GdiFlush();
        int kept = 0;
        for (int i = 0; i < 50; i++) {  // (a second: four of the presenter's refreshes)
            Pump();
            Sleep(20);
            kept += seen() == RGB(255, 0, 0);
        }
        const COLORREF after = show(0x00FF00, RGB(0, 255, 0));
        CHECK(before == RGB(0, 0, 255) && kept == 50 && after == RGB(0, 255, 0),
              "a video's window over a frame the GPU drew (0x%06lx): nothing presented over it (%d of 50 reads), the "
              "game's next frame shown (0x%06lx)", before, kept, after);
        MCIWndDestroy(mw);
    } else {
        printf("SKIP a video over a frame the GPU drew: no MCIWnd window\n");
    }
    back->Release();
    front->Release();
}

int RunMouse() {
    // The address the program's GetWindowRect import holds before any DirectDraw object: a
    // function that read it this early and calls through it after the mode is set (a
    // compiler keeps it in a register over several calls) must get dd2d9's function too.
    BOOL(WINAPI* volatile earlyWindowRect)(HWND, LPRECT) = GetWindowRect;
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);  // the real screen, before
    HWND hwnd = MakeWindow(WS_POPUP, sw, sh);
    CHECK(hwnd != nullptr, "test window created");
    if (!hwnd) return 1;
    IDirectDraw7* dd = nullptr;
    HRESULT hr = DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    CHECK(SUCCEEDED(hr) && dd, "DirectDrawCreateEx");
    if (!dd) return 1;
    hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    CHECK(SUCCEEDED(hr), "exclusive mode (0x%08lx)", hr);
    g_lastSize = -1;
    hr = dd->SetDisplayMode(640, 480, 32, 0, 0);
    CHECK(SUCCEEDED(hr), "SetDisplayMode 640x480 (0x%08lx)", hr);
    Pump();
    // A window already covering the screen isn't resized: told the mode's size all the same, as
    // a window sized to the switched mode is (Sango 4 blitted to the size it was last told).
    CHECK(g_lastSize == MAKELPARAM(640, 480), "WM_SIZE: the window told the mode's size (%dx%d)", LOWORD(g_lastSize),
          HIWORD(g_lastSize));
    {
        // A second DirectDraw object of the process (DirectShow's, as KOF 99's intro starts): the
        // display is in the game's mode, as after a real switch.
        IDirectDraw7* other = nullptr;
        if (SUCCEEDED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&other), IID_IDirectDraw7, nullptr)) && other) {
            other->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
            DDSURFACEDESC2 md = {};
            md.dwSize = sizeof(md);
            other->GetDisplayMode(&md);
            CHECK(md.dwWidth == 640 && md.dwHeight == 480 && md.ddpfPixelFormat.dwRGBBitCount == 32,
                  "another object's GetDisplayMode: the game's mode (%lux%lu, %lu bpp)", md.dwWidth, md.dwHeight,
                  md.ddpfPixelFormat.dwRGBBitCount);
            other->Release();
        }
    }
    CHECK(ScreenMetric(SM_CXSCREEN) == 640 && ScreenMetric(SM_CYSCREEN) == 480, "the screen is the game's mode (%d x %d)",
          ScreenMetric(SM_CXSCREEN), ScreenMetric(SM_CYSCREEN));
    RECT cr = {};
    GetClientRect(hwnd, &cr);
    CHECK(cr.right == 640 && cr.bottom == 480, "the window's client area is the mode (%ld x %ld)", cr.right, cr.bottom);
    RECT wr = {};
    GetWindowRect(hwnd, &wr);
    CHECK(wr.left == 0 && wr.top == 0 && wr.right == 640 && wr.bottom == 480, "the window is the game's screen");
    RECT er = {};
    earlyWindowRect(hwnd, &er);
    CHECK(er.left == 0 && er.top == 0 && er.right == 640 && er.bottom == 480,
          "GetWindowRect through the import's address read before the first object: the game's screen too (%ld,%ld %ldx%ld)", er.left,
          er.top, er.right - er.left, er.bottom - er.top);
    POINT pt = {100, 50};
    ScreenToClient(hwnd, &pt);
    CHECK(pt.x == 100 && pt.y == 50, "client and screen coordinates are the same (%ld,%ld)", pt.x, pt.y);
    SetCursorPos(320, 240);
    POINT c = {};
    GetCursorPos(&c);
    CHECK(c.x == 320 && c.y == 240, "SetCursorPos/GetCursorPos in the mode's coordinates (%ld,%ld)", c.x, c.y);
    SetCursorPos(639, 479);
    GetCursorPos(&c);
    CHECK(c.x == 639 && c.y == 479, "the far corner (%ld,%ld)", c.x, c.y);
    RECT clip = {0, 0, 640, 480};
    ClipCursor(&clip);
    RECT got = {};
    GetClipCursor(&got);
    CHECK(got.left == 0 && got.top == 0 && got.right == 640 && got.bottom == 480, "ClipCursor/GetClipCursor (%ld,%ld-%ld,%ld)",
          got.left, got.top, got.right, got.bottom);
    ClipCursor(nullptr);
    {
        // One of Windows' own modules whose call reaches dd2d9's hook through another hooker's
        // patch (Windows' DirectInput 1-7 in Nerf Arena Blast and Unreal Tournament: its mouse
        // came back in the game's coordinates, the camera turning on its own) gets the real
        // screen's answer; the game still its mode's. wincaller.dll, copied into the Windows
        // folder, calls the hook ddtest's own import points at.
        char dir[MAX_PATH], src[MAX_PATH], dst[MAX_PATH];
        const UINT nd = GetWindowsDirectoryA(dir, MAX_PATH);
        const DWORD ns = GetModuleFileNameA(nullptr, src, MAX_PATH);
        char* slash = ns && ns < MAX_PATH ? strrchr(src, '\\') : nullptr;
        HMODULE wc = nullptr;
        bool copied = false;
        if (nd && nd < MAX_PATH - 32 && slash && size_t(slash - src) < MAX_PATH - 16) {
            strcpy(slash + 1, "wincaller.dll");
            snprintf(dst, sizeof(dst), "%s\\dd2d9test-wincaller.dll", dir);
            copied = CopyFileA(src, dst, FALSE) != 0;
            if (copied) wc = LoadLibraryA(dst);
        }
        using PointFn = BOOL(WINAPI*)(POINT*);
        using CallFn = BOOL(WINAPI*)(PointFn, POINT*);
        const auto call = wc ? reinterpret_cast<CallFn>(reinterpret_cast<void*>(GetProcAddress(wc, "CallPointFn"))) : nullptr;
        {
            // A game that looks a translated function up at run time (Windows 95 and NT code
            // paths picked by name) gets dd2d9's translation too, as through its imports.
            const HMODULE u = GetModuleHandleA("user32.dll");
            const void* looked = reinterpret_cast<void*>(GetProcAddress(u, "GetCursorPos"));
            const void* viaImport = reinterpret_cast<void*>(&GetCursorPos);
            const void* lookedMove = reinterpret_cast<void*>(GetProcAddress(u, "MoveWindow"));
            const void* untouched = reinterpret_cast<void*>(GetProcAddress(u, "GetDesktopWindow"));
            CHECK(looked == viaImport && looked != RealExport(u, "GetCursorPos") && lookedMove != RealExport(u, "MoveWindow") &&
                      untouched == RealExport(u, "GetDesktopWindow"),
                  "GetProcAddress: GetCursorPos and MoveWindow looked up at run time are dd2d9's (%d %d %d), another function Windows' (%d)",
                  looked == viaImport, looked != RealExport(u, "GetCursorPos"), lookedMove != RealExport(u, "MoveWindow"),
                  untouched == RealExport(u, "GetDesktopWindow"));
        }
        if (call) {
            const PointFn hook = &GetCursorPos;  // (read from ddtest's import: dd2d9's)
            const auto real =
                reinterpret_cast<PointFn>(RealExport(GetModuleHandleA("user32.dll"), "GetCursorPos"));
            SetCursorPos(320, 240);
            POINT game = {}, windows = {}, truth = {};
            GetCursorPos(&game);
            call(hook, &windows);
            real(&truth);
            CHECK(hook != real && game.x == 320 && game.y == 240 && windows.x == truth.x && windows.y == truth.y &&
                      (truth.x != 320 || truth.y != 240),
                  "a Windows module's call through dd2d9's hook: the real cursor (%ld,%ld; real %ld,%ld), the game's "
                  "translated (%ld,%ld)",
                  windows.x, windows.y, truth.x, truth.y, game.x, game.y);
        } else {
            fprintf(g_out, "SKIP a Windows module's call through dd2d9's hook: wincaller.dll not next to ddtest, or the "
                           "Windows folder not writable\n");
        }
        if (wc) FreeLibrary(wc);
        if (copied) DeleteFileA(dst);
    }
    // A mouse message at the real middle of the screen arrives at the mode's middle.
    g_lastMouseMove = -1;
    SendMessageA(hwnd, WM_MOUSEMOVE, 0, MAKELPARAM(sw / 2, sh / 2));
    CHECK(LOWORD(g_lastMouseMove) == 320 && HIWORD(g_lastMouseMove) == 240, "WM_MOUSEMOVE in the mode's coordinates (%d,%d)",
          LOWORD(g_lastMouseMove), HIWORD(g_lastMouseMove));
    {
        // Repainting the window: the area in the mode's coordinates (Road Rash blits it from
        // its 640x480 buffer), and an area the game invalidates mapped where the image is.
        Pump();
        g_lastPaint = RECT{-1, -1, -1, -1};
        InvalidateRect(hwnd, nullptr, FALSE);
        UpdateWindow(hwnd);
        CHECK(g_lastPaint.left == 0 && g_lastPaint.top == 0 && g_lastPaint.right == 640 && g_lastPaint.bottom == 480,
              "WM_PAINT: the whole window is the mode (%ld,%ld-%ld,%ld)", g_lastPaint.left, g_lastPaint.top, g_lastPaint.right,
              g_lastPaint.bottom);
        RECT part = {100, 50, 300, 150};
        InvalidateRect(hwnd, &part, FALSE);
        UpdateWindow(hwnd);
        CHECK(labs(g_lastPaint.left - 100) <= 1 && labs(g_lastPaint.top - 50) <= 1 && labs(g_lastPaint.right - 300) <= 1 &&
                  labs(g_lastPaint.bottom - 150) <= 1,
              "WM_PAINT: an invalidated part comes back as given (%ld,%ld-%ld,%ld)", g_lastPaint.left, g_lastPaint.top,
              g_lastPaint.right, g_lastPaint.bottom);
        // Validating the rectangle GetUpdateRect gave validates all there was, the parts
        // around the image too (else WM_PAINT comes again forever).
        InvalidateRect(hwnd, nullptr, FALSE);
        RECT upd = {}, left = {};
        GetUpdateRect(hwnd, &upd, FALSE);
        ValidateRect(hwnd, &upd);
        const BOOL still = GetUpdateRect(hwnd, &left, FALSE);
        CHECK(!still, "ValidateRect of the update rectangle (%ld,%ld-%ld,%ld) leaves nothing to repaint (left %ld,%ld-%ld,%ld)",
              upd.left, upd.top, upd.right, upd.bottom, left.left, left.top, left.right, left.bottom);
        // The same for a part of the window that isn't on the image's border, at odd real
        // coordinates the scale doesn't divide (Windows invalidated it: a dialog over it), and
        // for a strip beside the image where there is one. Rounded down both ways, the mode's
        // rectangle mapped back a pixel short and that pixel stayed to repaint.
        using InvalidateFn = BOOL(WINAPI*)(HWND, const RECT*, BOOL);
        const auto realInvalidate = reinterpret_cast<InvalidateFn>(
            RealExport(GetModuleHandleA("user32.dll"), "InvalidateRect"));
        const double scale = std::min(double(sw) / 640, double(sh) / 480);
        const long ix = long((sw - 640 * scale) / 2), iy = long((sh - 480 * scale) / 2);
        RECT parts[2] = {{ix + 141, iy + 77, ix + 244, iy + 151}, {0, iy + 77, ix / 2, iy + 151}};
        for (int i = 0; i < (ix >= 2 ? 2 : 1); i++) {
            realInvalidate(hwnd, &parts[i], FALSE);
            upd = left = RECT{};
            GetUpdateRect(hwnd, &upd, FALSE);
            ValidateRect(hwnd, &upd);
            const BOOL rest = GetUpdateRect(hwnd, &left, FALSE);
            CHECK(!rest && !IsRectEmpty(&upd),
                  "ValidateRect of the update rectangle of real %ld,%ld-%ld,%ld (%ld,%ld-%ld,%ld) leaves nothing to repaint "
                  "(left %ld,%ld-%ld,%ld)",
                  parts[i].left, parts[i].top, parts[i].right, parts[i].bottom, upd.left, upd.top, upd.right, upd.bottom,
                  left.left, left.top, left.right, left.bottom);
        }
    }
    if (WriteTinyAvi("dd2d9test.avi")) {
        VideoOverGpuFrame(dd, hwnd);
        // A video Windows' player draws into the window (Street Fighter Zero's movies): the
        // destination the game gives in its mode's coordinates is put where the image is, and
        // one shown without a destination gets its natural size there, scaled too.
        const double scale = std::min(double(sw) / 640, double(sh) / 480);
        const long ix = long((sw - 640 * scale) / 2), iy = long((sh - 480 * scale) / 2);
        char cmd[256], out[128] = {};
        long r[4] = {};
        snprintf(cmd, sizeof(cmd), "window v handle %lu", static_cast<unsigned long>(reinterpret_cast<uintptr_t>(hwnd)));
        MCIERROR e = mciSendStringA("open dd2d9test.avi type avivideo alias v", nullptr, 0, nullptr);
        if (e == 0) {
            mciSendStringA(cmd, nullptr, 0, nullptr);
            mciSendStringA("put v destination at 160 120 320 240", nullptr, 0, nullptr);
            mciSendStringA("where v destination", out, sizeof(out), nullptr);
            sscanf(out, "%ld %ld %ld %ld", &r[0], &r[1], &r[2], &r[3]);
            const long ex = ix + long(160 * scale), ey = iy + long(120 * scale), ew = long(320 * scale), eh = long(240 * scale);
            CHECK(labs(r[0] - ex) <= 1 && labs(r[1] - ey) <= 1 && labs(r[2] - ew) <= 1 && labs(r[3] - eh) <= 1,
                  "MCI video: destination where the image is (%s; want %ld %ld %ld %ld)", out, ex, ey, ew, eh);
            // A close that fails (from a second thread) leaves the device known: its next
            // destination is translated too.
            OtherThreadMci other = {0, "close v", 0, 0};
            RunOnOtherThread(&other);
            mciSendStringA("put v destination at 0 0 320 240", nullptr, 0, nullptr);
            out[0] = 0;
            mciSendStringA("where v destination", out, sizeof(out), nullptr);
            sscanf(out, "%ld %ld %ld %ld", &r[0], &r[1], &r[2], &r[3]);
            if (other.close != 0)
                CHECK(labs(r[0] - ix) <= 1 && labs(r[1] - iy) <= 1 && labs(r[2] - ew) <= 1 && labs(r[3] - eh) <= 1,
                      "MCI video after a close that failed (%lu): a destination still where the image is (%s)",
                      static_cast<unsigned long>(other.close), out);
            else
                printf("SKIP MCI video, a close from a second thread: not refused here\n");
            mciSendStringA("close v", nullptr, 0, nullptr);
            mciSendStringA("open dd2d9test.avi type avivideo alias w", nullptr, 0, nullptr);
            snprintf(cmd, sizeof(cmd), "window w handle %lu", static_cast<unsigned long>(reinterpret_cast<uintptr_t>(hwnd)));
            mciSendStringA(cmd, nullptr, 0, nullptr);
            mciSendStringA("play w window wait", nullptr, 0, nullptr);  // (Richman 4 plays with "window")
            out[0] = 0;
            mciSendStringA("where w destination", out, sizeof(out), nullptr);
            sscanf(out, "%ld %ld %ld %ld", &r[0], &r[1], &r[2], &r[3]);
            CHECK(labs(r[0] - ix) <= 1 && labs(r[1] - iy) <= 1 && labs(r[2] - long(32 * scale)) <= 1 &&
                      labs(r[3] - long(24 * scale)) <= 1,
                  "MCI video without a destination: its natural size, scaled, where the image is (%s)", out);
            mciSendStringA("close w", nullptr, 0, nullptr);
            // A device named by its quoted path, spaces in it (Street Fighter Zero's movies, from
            // a folder with spaces in its name): known all the same, its destination translated.
            char spaced[MAX_PATH];
            if (CopyFileA("dd2d9test.avi", "dd2d9 test.avi", FALSE) && GetFullPathNameA("dd2d9 test.avi", MAX_PATH, spaced, nullptr)) {
                char open[MAX_PATH + 32];
                snprintf(open, sizeof(open), "open \"%s\"", spaced);
                if (mciSendStringA(open, nullptr, 0, nullptr) == 0) {
                    snprintf(cmd, sizeof(cmd), "window \"%s\" handle %lu", spaced,
                             static_cast<unsigned long>(reinterpret_cast<uintptr_t>(hwnd)));
                    mciSendStringA(cmd, nullptr, 0, nullptr);
                    snprintf(cmd, sizeof(cmd), "put \"%s\" destination  at  160 120 320 240", spaced);
                    mciSendStringA(cmd, nullptr, 0, nullptr);
                    snprintf(cmd, sizeof(cmd), "where \"%s\" destination", spaced);
                    out[0] = 0;
                    mciSendStringA(cmd, out, sizeof(out), nullptr);
                    sscanf(out, "%ld %ld %ld %ld", &r[0], &r[1], &r[2], &r[3]);
                    const long qx = ix + long(160 * scale), qy = iy + long(120 * scale);
                    CHECK(labs(r[0] - qx) <= 1 && labs(r[1] - qy) <= 1 && labs(r[2] - ew) <= 1 && labs(r[3] - eh) <= 1,
                          "MCI video named by a quoted path with spaces: destination where the image is (%s; want %ld %ld %ld %ld)",
                          out, qx, qy, ew, eh);
                    snprintf(cmd, sizeof(cmd), "close \"%s\" wait", spaced);
                    mciSendStringA(cmd, nullptr, 0, nullptr);
                } else {
                    printf("SKIP MCI video named by a quoted path: not opened\n");
                }
                DeleteFileA("dd2d9 test.avi");
            }
            // The player's window control (Rockman X4): a child window the game moves and sizes,
            // and the picture it places in it, in the mode's coordinates: both scaled.
            if (HWND mw = MCIWndCreateA(hwnd, GetModuleHandleA(nullptr),
                                        WS_CHILD | WS_VISIBLE | MCIWNDF_NOPLAYBAR | MCIWNDF_NOMENU |
                                            MCIWNDF_NOAUTOSIZEWINDOW | MCIWNDF_NOAUTOSIZEMOVIE,
                                        "dd2d9test.avi")) {
                MoveWindow(mw, 160, 120, 320, 240, FALSE);
                RECT wr = {};
                GetWindowRect(mw, &wr);  // (a child's: not translated)
                // Into the game window's real client coordinates (its ClientToScreen is translated).
                using PointFn = BOOL(WINAPI*)(HWND, POINT*);
                const auto realClientToScreen = reinterpret_cast<PointFn>(
                    RealExport(GetModuleHandleA("user32.dll"), "ClientToScreen"));
                POINT o = {0, 0};
                realClientToScreen(hwnd, &o);
                OffsetRect(&wr, -o.x, -o.y);
                const long ex = ix + long(160 * scale), ey = iy + long(120 * scale);
                CHECK(labs(wr.left - ex) <= 1 && labs(wr.top - ey) <= 1 && labs(wr.right - wr.left - long(320 * scale)) <= 1 &&
                          labs(wr.bottom - wr.top - long(240 * scale)) <= 1,
                      "MCIWnd window: moved and sized where the image is (%ld,%ld-%ld,%ld)", wr.left, wr.top, wr.right,
                      wr.bottom);
                RECT d = {0, 30, 320, 210}, got = {};
                SendMessageA(mw, MCIWNDM_PUT_DEST, 0, reinterpret_cast<LPARAM>(&d));
                SendMessageA(mw, MCIWNDM_GET_DEST, 0, reinterpret_cast<LPARAM>(&got));
                CHECK(labs(got.top - long(30 * scale)) <= 1 && labs(got.right - long(320 * scale)) <= 1 &&
                          labs(got.bottom - long(210 * scale)) <= 1,
                      "MCIWnd picture placed in the window scaled (%ld,%ld-%ld,%ld)", got.left, got.top, got.right, got.bottom);
                MCIWndDestroy(mw);
            }
            // The command interface (Road Rash): the player's own child window of the game's
            // (opened with it as parent), the picture put in it in the mode's coordinates: the
            // window over the image, the picture scaled in it.
            MCI_DGV_OPEN_PARMSA op = {};
            char aviName[] = "dd2d9test.avi";
            op.lpstrElementName = aviName;
            op.dwStyle = WS_CHILD;
            op.hWndParent = hwnd;
            if (mciSendCommandA(0, MCI_OPEN, MCI_OPEN_ELEMENT | MCI_DGV_OPEN_PARENT | MCI_DGV_OPEN_WS,
                                reinterpret_cast<DWORD_PTR>(&op)) == 0) {
                const MCIDEVICEID id = op.wDeviceID;
                MCI_DGV_WINDOW_PARMSA wp = {};
                wp.nCmdShow = SW_SHOW;
                mciSendCommandA(id, MCI_WINDOW, MCI_DGV_WINDOW_STATE, reinterpret_cast<DWORD_PTR>(&wp));
                MCI_DGV_PUT_PARMS pp = {};
                pp.rc = RECT{0, 20, 640, 440};  // (x, y, width, height)
                mciSendCommandA(id, MCI_PUT, MCI_DGV_PUT_DESTINATION | MCI_DGV_RECT, reinterpret_cast<DWORD_PTR>(&pp));
                MCI_DGV_RECT_PARMS wr2 = {};
                mciSendCommandA(id, MCI_WHERE, MCI_DGV_WHERE_DESTINATION, reinterpret_cast<DWORD_PTR>(&wr2));
                CHECK(wr2.rc.left == 0 && wr2.rc.top == 0 && labs(wr2.rc.right - long(640 * scale)) <= 1 &&
                          labs(wr2.rc.bottom - long(440 * scale)) <= 1,
                      "MCI command: the picture fills the player's window, scaled (%ld,%ld %ldx%ld)", wr2.rc.left,
                      wr2.rc.top, wr2.rc.right, wr2.rc.bottom);
                MCI_DGV_STATUS_PARMSA sp = {};
                sp.dwItem = MCI_DGV_STATUS_HWND;
                mciSendCommandA(id, MCI_STATUS, MCI_STATUS_ITEM, reinterpret_cast<DWORD_PTR>(&sp));
                RECT cw = {};
                if (HWND child = reinterpret_cast<HWND>(sp.dwReturn)) {
                    using RectFn = BOOL(WINAPI*)(HWND, RECT*);
                    const auto realWindowRect = reinterpret_cast<RectFn>(
                        RealExport(GetModuleHandleA("user32.dll"), "GetWindowRect"));
                    realWindowRect(child, &cw);
                }
                // (Only where the picture goes: the rest of the game's window stays the game's.)
                CHECK(labs(cw.left - ix) <= 1 && labs(cw.top - (iy + long(20 * scale))) <= 1 &&
                          labs(cw.right - cw.left - long(640 * scale)) <= 1 && labs(cw.bottom - cw.top - long(440 * scale)) <= 1,
                      "MCI command: the player's window where the picture goes (%ld,%ld-%ld,%ld)", cw.left, cw.top, cw.right,
                      cw.bottom);
                mciSendCommandA(id, MCI_CLOSE, 0, 0);
            }
            // Road Rash's way: a topmost 640x480 popup at 0,0 of its screen, the player's window
            // in it: the popup over the image, the movie scaled in it.
            WNDCLASSA pc = {};  // (as Road Rash's: no background brush)
            pc.lpfnWndProc = DefWindowProcA;
            pc.hInstance = GetModuleHandleA(nullptr);
            pc.lpszClassName = "dd2d9popup";
            RegisterClassA(&pc);
            HWND popup = CreateWindowExA(WS_EX_TOPMOST, "dd2d9popup", "AVI Window", WS_POPUP, 0, 0, 640, 480, nullptr,
                                         nullptr, GetModuleHandleA(nullptr), nullptr);
            if (popup) {
                // (Its background erased black, the class left as it is: the game's other windows
                // may share it.)
                auto erasedPixel = [](HWND w) {  // a white DC's first pixel after the window's erase
                    BITMAPINFO bi = {};
                    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 4, -4, 1, 32, BI_RGB};
                    void* bits = nullptr;
                    HDC mdc = CreateCompatibleDC(nullptr);
                    HBITMAP bmp = CreateDIBSection(mdc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
                    DWORD erased = 1;
                    if (bmp && bits) {
                        HGDIOBJ old = SelectObject(mdc, bmp);
                        memset(bits, 0xFF, 4 * 4 * 4);
                        SendMessageA(w, WM_ERASEBKGND, reinterpret_cast<WPARAM>(mdc), 0);
                        GdiFlush();
                        erased = *static_cast<DWORD*>(bits) & 0xFFFFFF;
                        SelectObject(mdc, old);
                        DeleteObject(bmp);
                    }
                    DeleteDC(mdc);
                    return erased;
                };
                const DWORD erased = erasedPixel(popup);
                CHECK(!GetClassLongPtrA(popup, GCLP_HBRBACKGROUND) && erased == 0,
                      "the popup is black where nothing paints it (the menu showed around Road Rash's race intros): "
                      "erased 0x%06lx", erased);
                // One whose procedure paints its background itself and returns 0 keeps that.
                WNDCLASSA oc = pc;
                oc.lpfnWndProc = OwnErasePopupProc;
                oc.lpszClassName = "dd2d9popup2";
                RegisterClassA(&oc);
                if (HWND own = CreateWindowExA(WS_EX_TOPMOST, "dd2d9popup2", "", WS_POPUP, 0, 0, 64, 64, nullptr, nullptr,
                                               GetModuleHandleA(nullptr), nullptr)) {
                    const DWORD kept = erasedPixel(own);
                    CHECK(kept == 0x0000FF, "a popup painting its own background and returning 0 keeps it: 0x%06lx", kept);
                    DestroyWindow(own);
                }
                UnregisterClassA("dd2d9popup2", GetModuleHandleA(nullptr));
                ShowWindow(popup, SW_SHOW);
                using RectFn = BOOL(WINAPI*)(HWND, RECT*);
                const auto realWindowRect = reinterpret_cast<RectFn>(
                    RealExport(GetModuleHandleA("user32.dll"), "GetWindowRect"));
                RECT pr = {};
                realWindowRect(popup, &pr);
                CHECK(labs(pr.left - ix) <= 1 && labs(pr.top - iy) <= 1 && labs(pr.right - pr.left - long(640 * scale)) <= 1 &&
                          labs(pr.bottom - pr.top - long(480 * scale)) <= 1,
                      "a popup at the game's 0,0, the mode's size: over the image (%ld,%ld-%ld,%ld)", pr.left, pr.top,
                      pr.right, pr.bottom);
                MCI_DGV_OPEN_PARMSA po = {};
                char aviName2[] = "dd2d9test.avi";
                po.lpstrElementName = aviName2;
                po.dwStyle = WS_CHILD;
                po.hWndParent = popup;
                if (mciSendCommandA(0, MCI_OPEN, MCI_OPEN_ELEMENT | MCI_DGV_OPEN_PARENT | MCI_DGV_OPEN_WS,
                                    reinterpret_cast<DWORD_PTR>(&po)) == 0) {
                    MCI_DGV_PUT_PARMS pp2 = {};
                    pp2.rc = RECT{0, 20, 640, 440};
                    mciSendCommandA(po.wDeviceID, MCI_PUT, MCI_DGV_PUT_DESTINATION | MCI_DGV_RECT,
                                    reinterpret_cast<DWORD_PTR>(&pp2));
                    MCI_DGV_RECT_PARMS w3 = {};
                    mciSendCommandA(po.wDeviceID, MCI_WHERE, MCI_DGV_WHERE_DESTINATION, reinterpret_cast<DWORD_PTR>(&w3));
                    MCI_DGV_STATUS_PARMSA sp2 = {};
                    sp2.dwItem = MCI_DGV_STATUS_HWND;
                    mciSendCommandA(po.wDeviceID, MCI_STATUS, MCI_STATUS_ITEM, reinterpret_cast<DWORD_PTR>(&sp2));
                    RECT cw2 = {};
                    if (HWND child = reinterpret_cast<HWND>(sp2.dwReturn)) realWindowRect(child, &cw2);
                    // Race intros (Road Rash): the picture's window from 20 rows down, the rest of
                    // the popup its own (black), not the menu behind.
                    CHECK(w3.rc.left == 0 && w3.rc.top == 0 && labs(w3.rc.right - long(640 * scale)) <= 1 &&
                              labs(w3.rc.bottom - long(440 * scale)) <= 1 && labs(cw2.left - pr.left) <= 1 &&
                              labs(cw2.top - (pr.top + long(20 * scale))) <= 1,
                          "MCI command in the game's popup: the player's window where the picture goes (%ld,%ld; picture "
                          "%ld,%ld %ldx%ld)",
                          cw2.left, cw2.top, w3.rc.left, w3.rc.top, w3.rc.right, w3.rc.bottom);
                    mciSendCommandA(po.wDeviceID, MCI_CLOSE, 0, 0);
                }
                DestroyWindow(popup);
            }
            // Rockman X Math's way: opened by command string in a child window of the game's,
            // the player's window asked for and centred with MoveWindow in the mode's
            // coordinates, then played: the window over the image, the movie scaled in it.
            snprintf(cmd, sizeof(cmd), "open dd2d9test.avi type avivideo alias x parent %lu style child",
                     static_cast<unsigned long>(reinterpret_cast<uintptr_t>(hwnd)));
            if (mciSendStringA(cmd, nullptr, 0, nullptr) == 0) {
                out[0] = 0;
                mciSendStringA("status x window handle", out, sizeof(out), nullptr);
                const HWND child = reinterpret_cast<HWND>(uintptr_t(strtoul(out, nullptr, 10)));
                MoveWindow(child, 304, 228, 32, 24, FALSE);
                mciSendStringA("play x wait", nullptr, 0, nullptr);
                using RectFn = BOOL(WINAPI*)(HWND, RECT*);
                const auto realWindowRect = reinterpret_cast<RectFn>(
                    RealExport(GetModuleHandleA("user32.dll"), "GetWindowRect"));
                RECT cw = {};
                realWindowRect(child, &cw);
                out[0] = 0;
                mciSendStringA("where x destination", out, sizeof(out), nullptr);
                sscanf(out, "%ld %ld %ld %ld", &r[0], &r[1], &r[2], &r[3]);
                const long ex = ix + long(304 * scale), ey = iy + long(228 * scale);
                CHECK(child && labs(cw.left - ex) <= 1 && labs(cw.top - ey) <= 1 &&
                          labs(cw.right - cw.left - long(32 * scale)) <= 2 && labs(cw.bottom - cw.top - long(24 * scale)) <= 2 &&
                          r[0] == 0 && r[1] == 0 && labs(r[2] - long(32 * scale)) <= 1 && labs(r[3] - long(24 * scale)) <= 1,
                      "MCI string, child window moved by the game: over the image (%ld,%ld-%ld,%ld), the movie scaled in "
                      "it (%s)",
                      cw.left, cw.top, cw.right, cw.bottom, out);
                mciSendStringA("close x", nullptr, 0, nullptr);
            }
            // Harukaze's way: the same through the command interface, with the player's window
            // handle kept in 16 bits (Windows takes the low half for the window).
            MCI_DGV_OPEN_PARMSA ho = {};
            char aviName3[] = "dd2d9test.avi";
            ho.lpstrElementName = aviName3;
            ho.dwStyle = WS_CHILD;
            ho.hWndParent = hwnd;
            if (mciSendCommandA(0, MCI_OPEN, MCI_OPEN_ELEMENT | MCI_DGV_OPEN_PARENT | MCI_DGV_OPEN_WS,
                                reinterpret_cast<DWORD_PTR>(&ho)) == 0) {
                MCI_DGV_STATUS_PARMSA hs = {};
                hs.dwItem = MCI_DGV_STATUS_HWND;
                mciSendCommandA(ho.wDeviceID, MCI_STATUS, MCI_STATUS_ITEM, reinterpret_cast<DWORD_PTR>(&hs));
                const HWND whole = reinterpret_cast<HWND>(hs.dwReturn);
                const HWND half = reinterpret_cast<HWND>(uintptr_t(hs.dwReturn & 0xFFFF));
                if (IsWindow(half)) {
                    MoveWindow(half, 304, 228, 32, 24, FALSE);
                    MCI_PLAY_PARMS hp = {};
                    mciSendCommandA(ho.wDeviceID, MCI_PLAY, MCI_WAIT, reinterpret_cast<DWORD_PTR>(&hp));
                    using RectFn = BOOL(WINAPI*)(HWND, RECT*);
                    const auto realWindowRect = reinterpret_cast<RectFn>(
                        RealExport(GetModuleHandleA("user32.dll"), "GetWindowRect"));
                    RECT cw = {};
                    realWindowRect(whole, &cw);
                    MCI_DGV_RECT_PARMS hw = {};
                    mciSendCommandA(ho.wDeviceID, MCI_WHERE, MCI_DGV_WHERE_DESTINATION, reinterpret_cast<DWORD_PTR>(&hw));
                    const long ex = ix + long(304 * scale), ey = iy + long(228 * scale);
                    CHECK(labs(cw.left - ex) <= 1 && labs(cw.top - ey) <= 1 && labs(cw.right - cw.left - long(32 * scale)) <= 2 &&
                              labs(cw.bottom - cw.top - long(24 * scale)) <= 2 && hw.rc.left == 0 && hw.rc.top == 0 &&
                              labs(hw.rc.right - long(32 * scale)) <= 1 && labs(hw.rc.bottom - long(24 * scale)) <= 1,
                          "MCI command, child window moved by a handle of 16 bits: over the image (%ld,%ld-%ld,%ld), the "
                          "movie scaled in it (%ld,%ld %ldx%ld)",
                          cw.left, cw.top, cw.right, cw.bottom, hw.rc.left, hw.rc.top, hw.rc.right, hw.rc.bottom);
                    // And its second thread's way: the movie's ID, which had been its CD player's,
                    // closed from there as the movie plays. Windows refuses, and the movie is
                    // still dd2d9's to place: its window moved again is translated again.
                    OtherThreadMci other = {ho.wDeviceID, nullptr, 0, 0};
                    RunOnOtherThread(&other);
                    MoveWindow(half, 100, 60, 32, 24, FALSE);
                    realWindowRect(whole, &cw);
                    if (other.close != 0)
                        CHECK(labs(cw.left - (ix + long(100 * scale))) <= 1 && labs(cw.top - (iy + long(60 * scale))) <= 1,
                              "MCI command after a close that failed (stop %lu, close %lu): the window still moved over "
                              "the image (%ld,%ld)",
                              static_cast<unsigned long>(other.stop), static_cast<unsigned long>(other.close), cw.left, cw.top);
                    else
                        printf("SKIP MCI command, a close from a second thread: not refused here\n");
                } else {
                    printf("SKIP MCI command, a window handle of 16 bits: not taken here\n");
                }
                mciSendCommandA(ho.wDeviceID, MCI_CLOSE, 0, 0);
            }
        } else {
            printf("SKIP MCI video: no AVI player (%lu)\n", static_cast<unsigned long>(e));
        }
        DeleteFileA("dd2d9test.avi");
    }
    {
        // The game sizing its window to the mode at 0,0 (Xuan-Yuan Sword 3 EX back from
        // Alt+Tab), before dd2d9 covers the screen again: the cursor is still kept on the
        // game's screen (the game draws it there unclipped).
        using SetPosFn = BOOL(WINAPI*)(int, int);
        const auto realSetCursorPos =
            reinterpret_cast<SetPosFn>(RealExport(GetModuleHandleA("user32.dll"), "SetCursorPos"));
        SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOACTIVATE);  // (not pumped: not covered yet)
        realSetCursorPos(sw - 1, sh - 1);
        POINT p = {};
        GetCursorPos(&p);
        CHECK(p.x >= 0 && p.x < 640 && p.y >= 0 && p.y < 480, "window the mode's size: the cursor on the game's screen (%ld,%ld)",
              p.x, p.y);
        for (int i = 0; i < 10; i++) {
            Pump();
            Sleep(20);
        }
    }
    {
        // Borderless: back in front after Alt+Tab, the primary isn't lost (the display never
        // left the game's mode; NFS High Stakes never restores its flip chain).
        DDSURFACEDESC2 pd = {};
        pd.dwSize = sizeof(pd);
        pd.dwFlags = DDSD_CAPS;
        pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
        IDirectDrawSurface7* prim = nullptr;
        if (SUCCEEDED(dd->CreateSurface(&pd, &prim, nullptr))) {
            SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
            Pump();
            CHECK(prim->IsLost() == DDERR_SURFACELOST, "borderless: primary lost in the background");
            g_lastSize = -1;
            g_sizeClient = RECT{-1, -1, -1, -1};
            g_sizeScreenW = -1;
            BringBack(hwnd);
            // (In its own time where a window manager gave the focus to another window meanwhile.)
            WaitShown([&] { return GetForegroundWindow() == hwnd && prim->IsLost() == DD_OK; });
            // While its window is restored, the game asks of its screen already in the mode
            // (Heroes of the Three Kingdoms 3 blitted its movie centred in 1920x1080).
            CHECK(g_sizeScreenW == -1 || (g_sizeClient.right == 640 && g_sizeClient.bottom == 480 && g_sizeScreenW == 640),
                  "borderless: coming back, the window procedure sees the mode (client %ldx%ld, screen width %d)",
                  g_sizeClient.right, g_sizeClient.bottom, g_sizeScreenW);
            hr = prim->IsLost();
            CHECK(hr == DD_OK, "borderless: primary not lost back in front (0x%08lx)", hr);
            prim->Release();
            // The window covering the monitor again: the game is told the mode's size, as by
            // GetClientRect (Xuan-Yuan Sword 3 EX made its buffers the monitor's size).
            CHECK(g_lastSize == -1 || (LOWORD(g_lastSize) == 640 && HIWORD(g_lastSize) == 480),
                  "borderless: WM_SIZE back in front in the mode's size (%d,%d)", LOWORD(g_lastSize), HIWORD(g_lastSize));
            HDC screen = GetDC(nullptr);
            CHECK(GetDeviceCaps(screen, HORZRES) == 640 && GetDeviceCaps(screen, VERTRES) == 480,
                  "borderless: GDI's screen size the mode's (%dx%d)", GetDeviceCaps(screen, HORZRES),
                  GetDeviceCaps(screen, VERTRES));
            ReleaseDC(nullptr, screen);
        }
    }
    {
        // The game minimizing and maximizing its own window while in front (Mega Man X, once,
        // back from its first Alt+Tab, with SC_MINIMIZE and SC_MAXIMIZE): back, it's told it's
        // active, once. Minimized without giving up the activation, as Windows 11 left Mega
        // Man X (and Wine does with SC_MINIMIZE too). (Minimized, Mega Man X draws nothing
        // until then.)
        SetForegroundWindow(hwnd);
        Pump();
        const bool front = GetForegroundWindow() == hwnd;
        g_activateTrue = 0;
        g_activeSeen = false;
        ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        const bool frontMinimized = GetForegroundWindow() == hwnd;
        SendMessageA(hwnd, WM_SYSCOMMAND, SC_MAXIMIZE, 0);
        for (int i = 0; i < 5; i++) {
            Pump();
            Sleep(20);
        }
        if (!front) {
            fprintf(g_out, "SKIP minimized and maximized in front: the test window isn't in front\n");
        } else {
            CHECK(g_activateTrue == 1 && g_activeSeen,
                  "the game minimizing and maximizing its window: told it's active once back (%d WM_ACTIVATEAPP, in front "
                  "while minimized: %d)",
                  g_activateTrue, frontMinimized);
        }
        ShowWindow(hwnd, SW_RESTORE);
        Pump();
    }
    {
        // FlyingSB's Alt+Tab: out of exclusive mode while minimized, back into it (and its
        // mode) before Windows restores the window. Restored, the window shows the screen
        // (its region was once made from the icon's rectangle, hiding everything).
        ShowWindow(hwnd, SW_MINIMIZE);
        Pump();
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        dd->SetDisplayMode(640, 480, 32, 0, 0);
        ShowWindow(hwnd, SW_RESTORE);
        for (int i = 0; i < 10; i++) {
            Pump();
            Sleep(20);
        }
        using RectFn = BOOL(WINAPI*)(HWND, RECT*);
        const auto realWindowRect =
            reinterpret_cast<RectFn>(RealExport(GetModuleHandleA("user32.dll"), "GetWindowRect"));
        RECT w = {}, box = {};
        realWindowRect(hwnd, &w);
        const int region = GetWindowRgnBox(hwnd, &box);
        OffsetRect(&box, w.left, w.top);  // (relative to the window)
        CHECK(region == ERROR || (box.left <= 0 && box.top <= 0 && box.right >= sw && box.bottom >= sh),
              "restored after going exclusive while minimized: its region shows the screen (%d: %ld,%ld-%ld,%ld)", region,
              box.left, box.top, box.right, box.bottom);
        // One monitor: no region at all (the frame is off the screen; under Wine a region
        // became an X11 shape that cut into the picture once the game changed its frame).
        CHECK(GetSystemMetrics(SM_CMONITORS) > 1 || region == ERROR,
              "exclusive mode on the only monitor: the window has no region (%d, %d monitor(s))", region,
              GetSystemMetrics(SM_CMONITORS));
    }
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    CHECK(ScreenMetric(SM_CXSCREEN) == sw, "the real screen again out of exclusive mode");
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
