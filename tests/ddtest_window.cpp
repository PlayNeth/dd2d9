// ddtest: the device window, gamma, the screen read back, activation, leaving, the fullscreen audit.
#include "ddtest.h"

// DDSCL_CREATEDEVICEWINDOW with DDSCL_NOWINDOWCHANGES: the focus window stays small, the
// device window covers the screen and shows the picture.
int RunDeviceWindow() {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    HWND focus = MakeWindow(WS_POPUP, 100, 100);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    HRESULT hr = dd->SetCooperativeLevel(focus, DDSCL_SETFOCUSWINDOW);
    HRESULT hr2 = dd->SetCooperativeLevel(nullptr, DDSCL_CREATEDEVICEWINDOW | DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN | DDSCL_NOWINDOWCHANGES);
    CHECK(SUCCEEDED(hr) && SUCCEEDED(hr2), "device window: focus window set (0x%08lx), device window made (0x%08lx)", hr, hr2);
    dd->SetDisplayMode(sw, sh, 32, 0, 0);
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&d, &prim, nullptr);
    if (prim) {
        DDBLTFX fx = {};
        fx.dwSize = sizeof(fx);
        fx.dwFillColor = 0x00FF00;
        prim->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    }
    for (int i = 0; i < 10; i++) {
        Pump();
        Sleep(100);
    }
    HWND dev = FindWindowA("DirectDrawDeviceWnd", nullptr);
    HDC sdc = GetDC(nullptr);
    WaitShown([&] { return (GetPixel(sdc, sw - 10, sh - 10) & 0xFFFFFF) == RGB(0, 255, 0); });
    const COLORREF far_ = GetPixel(sdc, sw - 10, sh - 10) & 0xFFFFFF;
    ReleaseDC(nullptr, sdc);
    RECT fr = {};
    GetWindowRect(focus, &fr);
    CHECK(dev && IsWindowVisible(dev) && far_ == RGB(0, 255, 0) && fr.right - fr.left == 100,
          "device window: shown, the picture on it over the screen (%06lx), the focus window left alone (%ld wide)", far_,
          fr.right - fr.left);
    // Mouse messages stay with the device window, as ddraw.dll's procedure leaves them to
    // DefWindowProc (XP SP3: the focus window gets none).
    g_mouseMsgs = 0;
    if (dev) {
        PostMessageA(dev, WM_MOUSEMOVE, 0, MAKELPARAM(20, 30));
        PostMessageA(dev, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(20, 30));
        PostMessageA(dev, WM_LBUTTONUP, 0, MAKELPARAM(20, 30));
        PostMessageA(dev, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(20, 30));
    }
    for (int i = 0; i < 3; i++) {
        Pump();
        Sleep(50);
    }
    CHECK(dev && g_mouseMsgs == 0, "device window: mouse messages posted to it stay with it (the focus window got %d)", g_mouseMsgs);
    if (prim) prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(focus, DDSCL_NORMAL);
    CHECK(!IsWindow(dev), "device window: gone with normal mode");
    dd->Release();
    DestroyWindow(focus);
    return 0;
}

// Gamma ramps on the primary in exclusive mode, as measured on XP (fmtprobe's exclusive-mode
// section; the Voodoo3): XP's identity to begin with (its display's, i << 8: dd2d9's where the
// display gives none), each ramp set read back as it was, NULL taken, DDSGR_CALIBRATE
// unsupported with no calibrator, a plain surface's control refusing. Then, where fmtcal.dll
// is beside the test and the key can be written, the calibrator (fmtprobe section 34, in a
// process of its own: the key is read as the DLL loads).
int RunGamma() {
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, 640, 480);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump();
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&pd, &prim, nullptr);
    IDirectDrawGammaControl* gamma = nullptr;
    if (prim) prim->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&gamma));
    if (!gamma) return 1;
    // The display's own ramp where it gives one (then dd2d9's too), XP's identity otherwise.
    DDGAMMARAMP display = {};
    HDC sdc = GetDC(nullptr);
    if (!sdc || !GetDeviceGammaRamp(sdc, &display))
        for (int i = 0; i < 256; i++) display.red[i] = display.green[i] = display.blue[i] = WORD(i << 8);
    if (sdc) ReleaseDC(nullptr, sdc);
    DDGAMMARAMP first = {}, ramp = {}, got = {};
    const HRESULT gh = gamma->GetGammaRamp(0, &first);
    CHECK((drv.dwCaps2 & DDCAPS2_PRIMARYGAMMA) && !(hel.dwCaps2 & DDCAPS2_PRIMARYGAMMA) && !(drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) &&
              gh == DD_OK && !memcmp(&first, &display, sizeof(first)),
          "gamma: primary gamma (driver %d, emulation %d), no calibration (%d); GetGammaRamp 0x%08lx, red[128] 0x%04x, red[255] "
          "0x%04x (the display's %d)",
          (drv.dwCaps2 & DDCAPS2_PRIMARYGAMMA) != 0, (hel.dwCaps2 & DDCAPS2_PRIMARYGAMMA) != 0,
          (drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) != 0, gh, first.red[128], first.red[255], !memcmp(&first, &display, sizeof(first)));
    struct Ramp {
        const char* name;
        int kind;
        WORD at0, at128, at255;  // XP's, read back
    };
    static const Ramp kRamps[] = {{"all zero", 0, 0, 0, 0},
                                  {"half brightness", 1, 0, 0x4000, 0x7f80},
                                  {"inverted", 2, 0xffff, 0x7f7f, 0},
                                  {"all 0xffff", 3, 0xffff, 0xffff, 0xffff},
                                  {"a step at 128", 4, 0, 0xffff, 0xffff}};
    for (const Ramp& k : kRamps) {
        for (int i = 0; i < 256; i++) {
            const WORD v = k.kind == 0   ? 0
                           : k.kind == 1 ? WORD(i * 128)
                           : k.kind == 2 ? WORD((255 - i) * 257)
                           : k.kind == 3 ? 0xFFFF
                           : i < 128     ? 0
                                         : 0xFFFF;
            ramp.red[i] = ramp.green[i] = ramp.blue[i] = v;
        }
        const HRESULT sh = gamma->SetGammaRamp(0, &ramp);
        memset(&got, 0xEE, sizeof(got));
        const HRESULT rh = gamma->GetGammaRamp(0, &got);
        CHECK(sh == DD_OK && rh == DD_OK && got.red[0] == k.at0 && got.red[128] == k.at128 && got.red[255] == k.at255 &&
                  !memcmp(&got, &ramp, sizeof(got)),
              "SetGammaRamp, %s: 0x%08lx; GetGammaRamp then 0x%08lx, red[0] 0x%04x, red[128] 0x%04x, red[255] 0x%04x", k.name, sh,
              rh, got.red[0], got.red[128], got.red[255]);
    }
    const HRESULT nh = gamma->SetGammaRamp(0, nullptr);
    const HRESULT ch = gamma->SetGammaRamp(1 /* DDSGR_CALIBRATE */, &first);
    memset(&got, 0xEE, sizeof(got));
    gamma->GetGammaRamp(0, &got);
    CHECK(nh == DD_OK && ch == DDERR_UNSUPPORTED && !memcmp(&got, &display, sizeof(got)),
          "SetGammaRamp with a null ramp: 0x%08lx (the display's again %d); with DDSGR_CALIBRATE: 0x%08lx", nh,
          !memcmp(&got, &display, sizeof(got)), ch);
    gamma->Release();
    DDSURFACEDESC2 od = {};
    od.dwSize = sizeof(od);
    od.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    od.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY;
    od.dwWidth = od.dwHeight = 16;
    IDirectDrawSurface7* off = nullptr;
    dd->CreateSurface(&od, &off, nullptr);
    IDirectDrawGammaControl* og = nullptr;
    const HRESULT oq = off ? off->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&og)) : E_FAIL;
    const HRESULT ogh = og ? og->GetGammaRamp(0, &got) : E_FAIL;
    CHECK(oq == DD_OK && ogh == DDERR_INVALIDPARAMS,
          "IDirectDrawGammaControl from a plain surface: 0x%08lx; its GetGammaRamp: 0x%08lx", oq, ogh);
    if (og) og->Release();
    if (off) off->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    // The calibrator, registered for a process of its own ("ddtest calibrator", RunCalibrator).
    char exe[MAX_PATH], dll[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    strcpy(dll, exe);
    strcpy(strrchr(dll, '\\') + 1, "fmtcal.dll");
    HKEY key = nullptr;
    DWORD made = 0;
    if (GetFileAttributesA(dll) == INVALID_FILE_ATTRIBUTES ||
        RegCreateKeyExA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw\\GammaCalibrator", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr,
                        &key, &made) != ERROR_SUCCESS) {
        fprintf(g_out, "SKIP the gamma calibrator: fmtcal.dll isn't beside the test, or the key can't be written\n");
        return 0;
    }
    char old[MAX_PATH] = "";
    DWORD type = 0, size = sizeof(old);
    const bool hadPath = RegQueryValueExA(key, "Path", nullptr, &type, reinterpret_cast<BYTE*>(old), &size) == ERROR_SUCCESS;
    RegSetValueExA(key, "Path", 0, REG_SZ, reinterpret_cast<const BYTE*>(dll), DWORD(strlen(dll) + 1));
    const DWORD code = RunChild("calibrator");
    if (hadPath) RegSetValueExA(key, "Path", 0, type, reinterpret_cast<const BYTE*>(old), size);
    else RegDeleteValueA(key, "Path");
    RegCloseKey(key);
    if (made == REG_CREATED_NEW_KEY) RegDeleteKeyA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw\\GammaCalibrator");
    CHECK(code == 0, "the gamma calibrator, in a process of its own: exit %lu (its checks above)", code);
    return 0;
}

// "ddtest calibrator", started by RunGamma with fmtcal.dll registered: the calibrator as
// measured on XP (fmtprobe section 34). fmtcal.dll writes what it was called with to
// fmtcal.txt beside it, inverts the ramp, or fails (DDERR_GENERIC) while fmtcal-fail.txt is there.
int RunCalibrator() {
    char log[MAX_PATH], fail[MAX_PATH];
    GetModuleFileNameA(nullptr, log, MAX_PATH);
    strcpy(fail, log);
    strcpy(strrchr(log, '\\') + 1, "fmtcal.txt");
    strcpy(strrchr(fail, '\\') + 1, "fmtcal-fail.txt");
    DeleteFileA(log);
    DeleteFileA(fail);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    DDCAPS drv = {}, hel = {};
    drv.dwSize = hel.dwSize = sizeof(DDCAPS);
    dd->GetCaps(&drv, &hel);
    CHECK((drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) && !(hel.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA),
          "a calibrator registered: CANCALIBRATEGAMMA, driver %d, emulation %d", (drv.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) != 0,
          (hel.dwCaps2 & DDCAPS2_CANCALIBRATEGAMMA) != 0);
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, 640, 480);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump();
    DDSURFACEDESC2 pd = {};
    pd.dwSize = sizeof(pd);
    pd.dwFlags = DDSD_CAPS;
    pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    IDirectDrawSurface7* prim = nullptr;
    dd->CreateSurface(&pd, &prim, nullptr);
    IDirectDrawGammaControl* g = nullptr;
    if (prim) prim->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&g));
    if (!g) return 1;
    DDGAMMARAMP half = {}, inverted = {}, display = {}, got = {};
    for (int i = 0; i < 256; i++) {
        half.red[i] = half.green[i] = half.blue[i] = WORD(i * 0x80);
        inverted.red[i] = inverted.green[i] = inverted.blue[i] = WORD(0xFFFF - i * 0x80);
    }
    HDC sdc = GetDC(nullptr);
    if (!sdc || !GetDeviceGammaRamp(sdc, &display))
        for (int i = 0; i < 256; i++) display.red[i] = display.green[i] = display.blue[i] = WORD(i << 8);
    if (sdc) ReleaseDC(nullptr, sdc);
    auto is = [&](const DDGAMMARAMP& r) {
        got = {};
        return SUCCEEDED(g->GetGammaRamp(0, &got)) && !memcmp(&got, &r, sizeof(r));
    };
    const HRESULT h0 = g->SetGammaRamp(0, &half);
    const bool r0 = is(half);
    const HRESULT h1 = g->SetGammaRamp(1, &half);
    const bool r1 = is(inverted);
    if (FILE* f = fopen(fail, "w")) fclose(f);
    const HRESULT h2 = g->SetGammaRamp(1, &half);
    DeleteFileA(fail);
    const bool r2 = is(inverted);
    const HRESULT h3 = g->SetGammaRamp(1, nullptr);
    const bool r3 = is(display);
    const HRESULT h4 = g->SetGammaRamp(0, nullptr);
    const bool r4 = is(display);
    CHECK(h0 == DD_OK && r0 && h1 == DD_OK && r1 && h2 == DDERR_GENERIC && r2 && h3 == DD_OK && r3 && h4 == DD_OK && r4,
          "SetGammaRamp: half the identity 0x%08lx (read back %d); calibrated 0x%08lx (inverted by it %d); the calibrator "
          "failing 0x%08lx (left as it was %d); CALIBRATE with NULL 0x%08lx (the display's %d); NULL 0x%08lx (%d)",
          h0, r0, h1, r1, h2, r2, h3, r3, h4, r4);
    // What it was called with: the display driver's name and the ramp given, twice (NULL: not
    // called).
    char lines[2][128] = {}, extra[128] = "";
    int n = 0;
    if (FILE* f = fopen(log, "r")) {
        while (n < 2 && fgets(lines[n], sizeof(lines[n]), f)) n++;
        if (!fgets(extra, sizeof(extra), f)) extra[0] = 0;
        fclose(f);
    }
    CHECK(n == 2 && !strcmp(lines[0], "driver \"display\", red 0000 0080 0100 .. 7f80, green 7f80, blue 7f80\n") &&
              !strcmp(lines[1], "driver \"display\", red 0000 0080 0100 .. 7f80, green 7f80, blue 7f80 (failing)\n") && !extra[0],
          "the calibrator called %d times (more: %d): \"%.60s\", \"%.70s\"", n, extra[0] != 0, lines[0], lines[1]);
    g->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    DeleteFileA(log);
    return 0;
}

// PrintScreen with EnablePrintScreen under HKLM\Software\Microsoft\DirectDraw, as measured on
// XP (fmtprobe section 36): the key let go in the exclusive window (WM_KEYUP VK_SNAPSHOT, sent
// as fmtprobe sends it) puts the primary on the clipboard as a bottom-up DIB, its corners
// filled apart, at 16 bits (5-6-5, its masks), at 8 with a palette and without (the screen's
// colours), at 32 (its masks), and the front of a flip chain after a flip. Without the value,
// and in normal mode, the clipboard is left as it was.
// (XP's colours of an 8-bit screen: GetSystemPaletteEntries there, and the DIB's table.)
static const DWORD kXpScreenPalette[256] = {
    0x000000, 0x800000, 0x008000, 0x808000, 0x000080, 0x800080, 0x008080, 0xc0c0c0, 0xaca899, 0xece9d8, 0x993300, 0xcc3300,
    0xff3300, 0x006600, 0x336600, 0x666600, 0x996600, 0xcc6600, 0xff6600, 0x009900, 0x339900, 0x669900, 0x999900, 0xcc9900,
    0xff9900, 0x00cc00, 0x33cc00, 0x66cc00, 0x99cc00, 0xcccc00, 0xffcc00, 0x66ff00, 0x99ff00, 0xccff00, 0x00ff33, 0x3300ff,
    0x660033, 0x990033, 0xcc0033, 0xff0033, 0x0033ff, 0x333333, 0x663333, 0x993333, 0xcc3333, 0xff3333, 0x006633, 0x336633,
    0x666633, 0x996633, 0xcc6633, 0xff6633, 0x009933, 0x339933, 0x669933, 0x999933, 0xcc9933, 0xff9933, 0x00cc33, 0x33cc33,
    0x66cc33, 0x99cc33, 0xcccc33, 0xffcc33, 0x33ff33, 0x66ff33, 0x99ff33, 0xccff33, 0xffff33, 0x000066, 0x330066, 0x660066,
    0x990066, 0xcc0066, 0xff0066, 0x003366, 0x333366, 0x663366, 0x993366, 0xcc3366, 0xff3366, 0x006666, 0x336666, 0x666666,
    0x996666, 0xcc6666, 0x009966, 0x339966, 0x669966, 0x999966, 0xcc9966, 0xff9966, 0x00cc66, 0x33cc66, 0x99cc66, 0xcccc66,
    0xffcc66, 0x00ff66, 0x33ff66, 0x99ff66, 0xccff66, 0xff00cc, 0xcc00ff, 0x009999, 0x993399, 0x990099, 0xcc0099, 0x000099,
    0x333399, 0x660099, 0xcc3399, 0xff0099, 0x006699, 0x336699, 0x663399, 0x996699, 0xcc6699, 0xff3399, 0x339999, 0x669999,
    0x999999, 0xcc9999, 0xff9999, 0x00cc99, 0x33cc99, 0x66cc66, 0x99cc99, 0xcccc99, 0xffcc99, 0x00ff99, 0x33ff99, 0x66cc99,
    0x99ff99, 0xccff99, 0xffff99, 0x0000cc, 0x330099, 0x6600cc, 0x9900cc, 0xcc00cc, 0x003399, 0x3333cc, 0x6633cc, 0x9933cc,
    0xcc33cc, 0xff33cc, 0x0066cc, 0x3366cc, 0x666699, 0x9966cc, 0xcc66cc, 0xff6699, 0x0099cc, 0x3399cc, 0x6699cc, 0x9999cc,
    0xcc99cc, 0xff99cc, 0x00cccc, 0x33cccc, 0x66cccc, 0x99cccc, 0xcccccc, 0xffcccc, 0x00ffcc, 0x33ffcc, 0x66ff99, 0x99ffcc,
    0xccffcc, 0xffffcc, 0x3300cc, 0x6600ff, 0x9900ff, 0x0033cc, 0x3333ff, 0x6633ff, 0x9933ff, 0xcc33ff, 0xff33ff, 0x0066ff,
    0x3366ff, 0x6666cc, 0x9966ff, 0xcc66ff, 0xff66cc, 0x0099ff, 0x3399ff, 0x6699ff, 0x9999ff, 0xcc99ff, 0xff99ff, 0x00ccff,
    0x33ccff, 0x66ccff, 0x99ccff, 0xccccff, 0xffccff, 0x33ffff, 0x66ffcc, 0x99ffff, 0xccffff, 0xff6666, 0x66ff66, 0xffff66,
    0x6666ff, 0xff66ff, 0x66ffff, 0xa50021, 0x5f5f5f, 0x777777, 0x868686, 0x969696, 0xcbcbcb, 0xb2b2b2, 0xd7d7d7, 0xdddddd,
    0xe3e3e3, 0xeaeaea, 0xc0dcc0, 0xa6caf0, 0x000033, 0x330000, 0x330033, 0x003333, 0x161616, 0x1c1c1c, 0x222222, 0x292929,
    0x555555, 0x4d4d4d, 0x424242, 0x393939, 0xff7c80, 0xff5050, 0xd60093, 0xccecff, 0xefd6c6, 0xe7e7d6, 0xada990, 0x33ff00,
    0x660000, 0x990000, 0xcc0000, 0x003300, 0x333300, 0x663300, 0xfffbf0, 0x004e98, 0x808080, 0xff0000, 0x00ff00, 0xffff00,
    0x0000ff, 0xff00ff, 0x00ffff, 0xffffff};

static DWORD WINAPI HoldClipboard(void* has) {
    for (int i = 0; i < 100 && !OpenClipboard(nullptr); i++) Sleep(20);
    SetEvent(has);
    Sleep(40);
    CloseClipboard();
    return 0;
}

int RunPrintScreen() {
    HKEY key = nullptr;
    if (RegCreateKeyExA(HKEY_LOCAL_MACHINE, "Software\\Microsoft\\DirectDraw", 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key,
                        nullptr) != ERROR_SUCCESS) {
        CHECK(false, "PrintScreen: HKLM\\Software\\Microsoft\\DirectDraw can't be opened");
        return 1;
    }
    BYTE old[64];
    DWORD oldType = 0, oldSize = sizeof(old);
    const bool had = RegQueryValueExA(key, "EnablePrintScreen", nullptr, &oldType, old, &oldSize) == ERROR_SUCCESS;
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    // (Another program may have it open for a moment: a clipboard manager reads what is put there.)
    auto open = [&] {
        for (int i = 0; i < 100; i++, Sleep(20))
            if (OpenClipboard(hwnd)) return true;
        return false;
    };
    // The clipboard given a text of its own (to tell whether it was replaced), then the key:
    // `held`, as another program has the clipboard open, for 40 ms.
    auto press = [&](bool held = false) {
        if (open()) {
            EmptyClipboard();
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, 7)) {
                if (char* t = static_cast<char*>(GlobalLock(g))) {
                    memcpy(t, "ddtest", 7);
                    GlobalUnlock(g);
                }
                if (!SetClipboardData(CF_TEXT, g)) GlobalFree(g);
            }
            CloseClipboard();
        }
        HANDLE holder = nullptr, has = nullptr;
        if (held) {
            has = CreateEventA(nullptr, TRUE, FALSE, nullptr);
            holder = CreateThread(nullptr, 0, HoldClipboard, has, 0, nullptr);
            WaitForSingleObject(has, 3000);
        }
        SendMessageA(hwnd, WM_KEYUP, VK_SNAPSHOT, 0xC1370001);
        if (holder) {
            WaitForSingleObject(holder, 3000);
            CloseHandle(holder);
        }
        if (has) CloseHandle(has);
        Pump();
    };
    // What the clipboard holds: `text` (the text left), or the DIB's header, its size, its table
    // (masks or colours), its corners and pixel (1, 1).
    struct Dib {
        bool text = false, dib = false;
        BITMAPINFOHEADER bi = {};
        size_t size = 0;
        DWORD table[256] = {};
        DWORD tl = 0, tr = 0, bl = 0, br = 0, inner = 0;
    };
    auto clipboard = [&] {
        Dib r;
        if (!open()) return r;
        if (HANDLE t = GetClipboardData(CF_TEXT)) {
            const char* s = static_cast<const char*>(GlobalLock(t));
            r.text = s && !strcmp(s, "ddtest");
            GlobalUnlock(t);
        }
        HANDLE hd = r.text ? nullptr : GetClipboardData(CF_DIB);
        if (const auto* bi = hd ? static_cast<const BITMAPINFOHEADER*>(GlobalLock(hd)) : nullptr) {
            r.bi = *bi;
            r.size = GlobalSize(hd);
            const DWORD entries = bi->biCompression == BI_BITFIELDS ? 3 : bi->biClrUsed;
            const size_t stride = (size_t(bi->biWidth) * bi->biBitCount + 31) / 32 * 4, rows = size_t(abs(bi->biHeight));
            if (bi->biSize == sizeof(BITMAPINFOHEADER) && entries <= 256 && bi->biBitCount >= 8 && bi->biWidth == 640 &&
                rows == 480 && r.size >= bi->biSize + entries * 4 + stride * rows) {
                const auto* table = reinterpret_cast<const DWORD*>(bi + 1);
                memcpy(r.table, table, entries * 4);
                const BYTE* bits = reinterpret_cast<const BYTE*>(table + entries);
                auto px = [&](int x, int y) {
                    DWORD v = 0;
                    memcpy(&v, bits + stride * (rows - 1 - y) + size_t(x) * (bi->biBitCount / 8), bi->biBitCount / 8);
                    return v;
                };
                r.dib = true;
                r.tl = px(0, 0), r.tr = px(639, 0), r.bl = px(0, 479), r.br = px(639, 479), r.inner = px(1, 1);
            }
            GlobalUnlock(hd);
        }
        CloseClipboard();
        return r;
    };
    auto fillCorners = [](IDirectDrawSurface7* s, DWORD bytes, DWORD other, DWORD tl, DWORD tr, DWORD bl, DWORD br) {
        DDSURFACEDESC2 l = {};
        l.dwSize = sizeof(l);
        if (FAILED(s->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) return;
        for (DWORD y = 0; y < l.dwHeight; y++)
            for (DWORD x = 0; x < l.dwWidth; x++) {
                const bool top = y == 0, bottom = y == l.dwHeight - 1, left = x == 0, right = x == l.dwWidth - 1;
                const DWORD v = top && left ? tl : top && right ? tr : bottom && left ? bl : bottom && right ? br : other;
                memcpy(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch + x * bytes, &v, bytes);
            }
        s->Unlock(nullptr);
    };
    for (const bool on : {false, true}) {
        const DWORD one = 1;
        if (on) RegSetValueExA(key, "EnablePrintScreen", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&one), sizeof(one));
        else RegDeleteValueA(key, "EnablePrintScreen");
        IDirectDraw7* dd = nullptr;
        DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);  // (the value read now)
        if (!dd) continue;
        dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        // 16 bits, 8 with a palette (red i, green 255 - i, blue i / 2) and without (the screen's
        // colours), 32.
        static const DWORD kDepths[] = {16, 8, 8, 32};
        for (int m = 0; m < 4 && (on || m == 0); m++) {
            const DWORD bpp = kDepths[m];
            const HRESULT mode = dd->SetDisplayMode(640, 480, bpp, 0, 0);
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS;
            pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            IDirectDrawSurface7* prim = nullptr;
            dd->CreateSurface(&pd, &prim, nullptr);
            IDirectDrawPalette* pal = nullptr;
            PALETTEENTRY e[256];
            for (int i = 0; i < 256; i++) e[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
            if (prim && m == 1) {
                dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, e, &pal, nullptr);
                if (pal) prim->SetPalette(pal);
            }
            if (prim) {
                if (bpp == 8) fillCorners(prim, 1, 0, 1, 2, 3, 255);
                else if (bpp == 16) fillCorners(prim, 2, 0x0841, 0xF800, 0x07E0, 0x001F, 0xFFFF);
                else fillCorners(prim, 4, 0x102030, 0xFF0000, 0x00FF00, 0x0000FF, 0xFFFFFF);
            }
            // (Another program may have the clipboard open as dd2d9 wants it, or put something there
            // itself: up to three tries.)
            Dib got;
            const BITMAPINFOHEADER& bi = got.bi;
            bool ok = false;
            for (int i = 0; i < 3 && !ok; i++) {
                press();
                got = clipboard();
                const bool header = bi.biSize == 40 && bi.biWidth == 640 && bi.biHeight == 480 && bi.biPlanes == 1 &&
                                    bi.biBitCount == bpp && bi.biSizeImage == 0 && bi.biXPelsPerMeter == 1 && bi.biYPelsPerMeter == 1;
                if (!on) {
                    ok = got.text;
                } else if (bpp == 8) {
                    bool colours = true;
                    for (int i = 0; i < 256; i++)
                        colours &= got.table[i] ==
                                   (pal ? DWORD(e[i].peRed) << 16 | DWORD(e[i].peGreen) << 8 | e[i].peBlue : kXpScreenPalette[i]);
                    ok = got.dib && header && bi.biCompression == BI_RGB && bi.biClrUsed == 256 && bi.biClrImportant == 256 &&
                         got.size == 308264 && colours && got.tl == 1 && got.tr == 2 && got.bl == 3 && got.br == 255 && got.inner == 0;
                } else {
                    const bool masks = bpp == 16 ? got.table[0] == 0xF800 && got.table[1] == 0x07E0 && got.table[2] == 0x001F
                                                 : got.table[0] == 0xFF0000 && got.table[1] == 0xFF00 && got.table[2] == 0xFF;
                    const bool corners =
                        bpp == 16 ? got.tl == 0xF800 && got.tr == 0x07E0 && got.bl == 0x001F && got.br == 0xFFFF && got.inner == 0x0841
                                  : got.tl == 0xFF0000 && got.tr == 0xFF00 && got.bl == 0xFF && got.br == 0xFFFFFF && got.inner == 0x102030;
                    ok = got.dib && header && bi.biCompression == BI_BITFIELDS && bi.biClrUsed == 0 && bi.biClrImportant == 0 &&
                         got.size == (bpp == 16 ? 614452u : 1228852u) && masks && corners;
                }
            }
            CHECK(ok,
                  "PrintScreen%s, 640x480x%lu%s (0x%08lx): %s; %lu bytes, %ldx%ld, %u bits, compression %lu, %lu colours (%lu "
                  "important); the table %06lx %06lx %06lx .. %06lx; corners %lx %lx %lx %lx, (1, 1) %lx",
                  on ? "" : " without EnablePrintScreen", bpp, bpp != 8 ? "" : pal ? " with a palette" : " without a palette", mode,
                  got.text ? "the clipboard as it was" : got.dib ? "a DIB" : "nothing", static_cast<unsigned long>(got.size), bi.biWidth,
                  bi.biHeight, bi.biBitCount, bi.biCompression, bi.biClrUsed, bi.biClrImportant, got.table[0], got.table[1],
                  got.table[2], got.table[255], got.tl, got.tr, got.bl, got.br, got.inner);
            if (on && !m) {
                bool copied = false;
                for (int i = 0; i < 3 && !copied; i++) {
                    press(true);
                    copied = clipboard().dib;
                }
                CHECK(copied, "PrintScreen as another program has the clipboard open for 40 ms: %s", copied ? "copied" : "not copied");
            }
            if (pal) pal->Release();
            if (prim) prim->Release();
        }
        if (on) {
            // A flip chain: the front shown after the flip (the back's 2222).
            dd->SetDisplayMode(640, 480, 16, 0, 0);
            DDSURFACEDESC2 cd = {};
            cd.dwSize = sizeof(cd);
            cd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
            cd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
            cd.dwBackBufferCount = 1;
            IDirectDrawSurface7* front = nullptr;
            dd->CreateSurface(&cd, &front, nullptr);
            IDirectDrawSurface7* back = nullptr;
            DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
            if (front) front->GetAttachedSurface(&bc, &back);
            HRESULT flip = E_FAIL;
            if (back) {
                DDBLTFX fx = {};
                fx.dwSize = sizeof(fx);
                fx.dwFillColor = 0x1111;
                front->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
                fx.dwFillColor = 0x2222;
                back->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
                flip = front->Flip(nullptr, DDFLIP_WAIT);
                back->Release();
            }
            press();
            const Dib got = clipboard();
            CHECK(flip == DD_OK && got.dib && got.tl == 0x2222 && got.br == 0x2222 && got.inner == 0x2222,
                  "PrintScreen, a flip chain flipped (0x%08lx): %s, corners %lx %lx, (1, 1) %lx (the back's 2222)", flip,
                  got.dib ? "a DIB" : "no DIB", got.tl, got.br, got.inner);
            if (front) front->Release();
        }
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        if (on) {
            DDSURFACEDESC2 pd = {};
            pd.dwSize = sizeof(pd);
            pd.dwFlags = DDSD_CAPS;
            pd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
            IDirectDrawSurface7* prim = nullptr;
            dd->CreateSurface(&pd, &prim, nullptr);
            press();
            const Dib got = clipboard();
            CHECK(got.text, "PrintScreen in normal mode, a primary made: %s", got.text ? "the clipboard as it was" : "replaced");
            if (prim) prim->Release();
        }
        dd->Release();
    }
    if (had) RegSetValueExA(key, "EnablePrintScreen", 0, oldType, old, oldSize);
    else RegDeleteValueA(key, "EnablePrintScreen");
    RegCloseKey(key);
    DestroyWindow(hwnd);
    return 0;
}

// GDI's palette of the screen in an 8-bit exclusive mode, as measured on XP (fmtprobe section
// 37): GetSystemPaletteEntries and GetSystemPaletteUse with no palette on the primary (the
// static colours at the ends), with one on a plain surface or the back buffer (the same), on
// the primary (its entries, all of them: see `state` below; no static colours), after
// SetEntries (as given, the ends too), with another and after a flip, with the palette taken
// off (the static colours back, the rest kept), released while the primary holds it (still
// it), and the primary gone; the call's bounds; the screen's colour resolution.
int RunScreenPalette() {
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT mode = dd->SetDisplayMode(640, 480, 8, 0, 0);
    Pump();
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    d.dwBackBufferCount = 1;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr, *plain = nullptr;
    dd->CreateSurface(&d, &front, nullptr);
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (front) front->GetAttachedSurface(&bc, &back);
    d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT;
    d.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN;
    d.dwWidth = d.dwHeight = 16;
    dd->CreateSurface(&d, &plain, nullptr);
    // Palettes: A red i, green 255 - i, blue i / 2; B red 255 - i, green i / 2, blue i.
    PALETTEENTRY a[256], b[256];
    for (int i = 0; i < 256; i++) {
        a[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), 0};
        b[i] = {BYTE(255 - i), BYTE(i / 2), BYTE(i), 0};
    }
    IDirectDrawPalette *pa = nullptr, *pb = nullptr;
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, a, &pa, nullptr);
    dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, b, &pb, nullptr);
    CHECK(SUCCEEDED(mode) && front && back && plain && pa && pb,
          "GDI's palette of the screen: 640x480x8 (0x%08lx), a flip chain, palettes", mode);
    if (FAILED(mode) || !front || !back || !plain || !pa || !pb) return 1;
    auto rgb = [](const PALETTEENTRY& e) { return DWORD(e.peRed) << 16 | DWORD(e.peGreen) << 8 | e.peBlue; };
    // The screen's palette now: `use`, the 256 entries, and whether they are `mid` (a palette's
    // colours, or null: any) from 10 to 245 with the static colours at the ends (statics) or
    // all the palette's own. (On XP the first and last were black and white for these
    // DDPCAPS_ALLOW256 palettes too, ddraw.dll testing the wrong flags: see Palette::Realized.)
    auto state = [&](const char* what, UINT use, const PALETTEENTRY* mid, bool statics) {
        static const DWORD kLow[10] = {0x000000, 0x800000, 0x008000, 0x808000, 0x000080,
                                       0x800080, 0x008080, 0xC0C0C0, 0xACA899, 0xECE9D8};
        static const DWORD kHigh[10] = {0xFFFBF0, 0x004E98, 0x808080, 0xFF0000, 0x00FF00,
                                        0xFFFF00, 0x0000FF, 0xFF00FF, 0x00FFFF, 0xFFFFFF};
        PALETTEENTRY sys[256];
        memset(sys, 0xEE, sizeof(sys));
        HDC sdc = GetDC(nullptr);
        const UINT got = GetSystemPaletteEntries(sdc, 0, 256, sys), gotUse = GetSystemPaletteUse(sdc);
        ReleaseDC(nullptr, sdc);
        int wrong = 0, first = -1;
        for (int i = 0; i < 256; i++) {
            const bool end = statics && (i < 10 || i >= 246);
            const DWORD want = end ? (i < 10 ? kLow[i] : kHigh[i - 246]) : mid ? rgb(mid[i]) : rgb(sys[i]);
            if ((rgb(sys[i]) != want || sys[i].peFlags) && !wrong++) first = i;
        }
        CHECK(got == 256 && gotUse == use && !wrong,
              "GDI's palette of the screen, %s: %u entries, use %u (%u); %d wrong (the first: %d, %06lx)", what, got, gotUse, use, wrong,
              first, first >= 0 ? rgb(sys[first]) : 0);
    };
    HDC sdc = GetDC(nullptr);
    const int res = GetDeviceCaps(sdc, COLORRES);
    ReleaseDC(nullptr, sdc);
    CHECK(res == 24, "the 8-bit screen's colour resolution: %d (24)", res);
    state("no palette on the primary", SYSPAL_STATIC, nullptr, true);
    plain->SetPalette(pa);
    state("a palette on a plain surface", SYSPAL_STATIC, nullptr, true);
    plain->SetPalette(nullptr);
    back->SetPalette(pa);
    state("a palette on the back buffer", SYSPAL_STATIC, nullptr, true);
    back->SetPalette(nullptr);
    front->SetPalette(pa);
    state("a palette on the primary", SYSPAL_NOSTATIC256, a, false);
    // SetEntries writes through as given, the first and last entries too.
    PALETTEENTRY four[4] = {{1, 2, 3, 0}, {4, 5, 6, 0}, {7, 8, 9, 0}, {10, 11, 12, 0}};
    pa->SetEntries(0, 0, 4, four);
    pa->SetEntries(0, 100, 4, four);
    pa->SetEntries(0, 252, 4, four);
    PALETTEENTRY part[32];
    memset(part, 0xEE, sizeof(part));
    sdc = GetDC(nullptr);
    HDC mdc = CreateCompatibleDC(sdc);
    const UINT n0 = GetSystemPaletteEntries(sdc, 0, 4, part), n1 = GetSystemPaletteEntries(sdc, 100, 4, part + 4);
    const UINT n2 = GetSystemPaletteEntries(sdc, 250, 20, part + 8), n3 = GetSystemPaletteEntries(sdc, 0, 256, nullptr);
    const UINT n4 = GetSystemPaletteEntries(sdc, 0, 0, part + 16), n5 = GetSystemPaletteEntries(sdc, 256, 1, part + 16);
    const UINT n6 = GetSystemPaletteEntries(mdc, 2, 2, part + 16);
    DeleteDC(mdc);
    ReleaseDC(nullptr, sdc);
    CHECK(n0 == 4 && rgb(part[0]) == 0x010203 && rgb(part[3]) == 0x0A0B0C && n1 == 4 && rgb(part[4]) == 0x010203 &&
              rgb(part[7]) == 0x0A0B0C && n2 == 6 && rgb(part[8]) == rgb(a[250]) && rgb(part[13]) == 0x0A0B0C &&
              rgb(part[14]) == 0xEEEEEE && n3 == 256 && n4 == 0 && n5 == 0 && n6 == 2 && rgb(part[16]) == 0x070809,
          "GDI's palette of the screen after SetEntries at 0, 100 and 252: (0, 4) %u: %06lx .. %06lx; (100, 4) %u: %06lx .. %06lx; "
          "(250, 20) %u: %06lx .. %06lx, then %06lx; (0, 256, NULL) %u; (0, 0) %u; (256, 1) %u; a memory DC's (2, 2) %u: %06lx",
          n0, rgb(part[0]), rgb(part[3]), n1, rgb(part[4]), rgb(part[7]), n2, rgb(part[8]), rgb(part[13]), rgb(part[14]), n3, n4, n5, n6,
          rgb(part[16]));
    // A palette's own entries, read back (XP SP3, fmtprobe's "palette entries read back"): as
    // given until it is on the primary; there, and from then on, the low four bits of each
    // peFlags are 5. The colours stay: black and white at the ends without DDPCAPS_ALLOW256,
    // the palette's own with it (on XP black and white on this primary, a flip chain's, until
    // SetEntries wrote them: ddraw.dll's mistake, see Palette::Realized).
    for (int kind = 0; kind < 4; kind++) {
        const bool all = kind & 1;
        const BYTE given = kind & 2 ? 0xFF : 0;
        PALETTEENTRY want[256], got[256];
        for (int i = 0; i < 256; i++) want[i] = {BYTE(i), BYTE(255 - i), BYTE(i / 2), given};
        IDirectDrawPalette* pc = nullptr;
        dd->CreatePalette(DDPCAPS_8BIT | (all ? DDPCAPS_ALLOW256 : 0), want, &pc, nullptr);
        if (!pc) {
            CHECK(false, "a palette's entries read back: the palette made");
            continue;
        }
        auto ends = [&](bool force) {  // (black and white at the ends, their flags kept)
            if (!force) return;
            want[0] = {0, 0, 0, want[0].peFlags};
            want[255] = {255, 255, 255, want[255].peFlags};
        };
        auto same = [&](const char* what) {
            memset(got, 0xEE, sizeof(got));
            const HRESULT hr = pc->GetEntries(0, 0, 256, got);
            int wrong = 0, first = -1;
            for (int i = 0; i < 256; i++)
                if (memcmp(&got[i], &want[i], sizeof(PALETTEENTRY)) && !wrong++) first = i;
            CHECK(hr == DD_OK && !wrong,
                  "a palette's entries read back (%s, flags 0x%02x), %s: 0x%08lx, %d wrong (the first: %d, %06lx/%02x for "
                  "%06lx/%02x)",
                  all ? "ALLOW256" : "8BIT", given, what, hr, wrong, first, first >= 0 ? rgb(got[first]) : 0,
                  first >= 0 ? got[first].peFlags : 0, first >= 0 ? rgb(want[first]) : 0, first >= 0 ? want[first].peFlags : 0);
        };
        const PALETTEENTRY mixed[4] = {{1, 2, 3, 0}, {4, 5, 6, 0x01}, {7, 8, 9, 0x04}, {10, 11, 12, 0xFF}};
        auto set = [&](DWORD at, bool realized) {
            pc->SetEntries(0, at, 4, const_cast<PALETTEENTRY*>(mixed));
            for (int i = 0; i < 4; i++) {
                want[at + i] = mixed[i];
                if (realized) want[at + i].peFlags = BYTE((mixed[i].peFlags & 0xF0) | 5);
            }
            ends(!all);
        };
        ends(!all);
        same("just made");
        set(100, false);
        back->SetPalette(pc);
        same("set at 100, on the back buffer");
        back->SetPalette(nullptr);
        front->SetPalette(pc);
        for (PALETTEENTRY& e : want) e.peFlags = BYTE((e.peFlags & 0xF0) | 5);
        same("on the primary");
        set(0, true);
        set(104, true);
        set(252, true);
        same("set at 0, 104 and 252 on the primary");
        front->Flip(nullptr, DDFLIP_WAIT);
        same("after a flip");
        front->SetPalette(nullptr);
        same("off the primary");
        set(108, false);
        same("set at 108 on no surface");
        pc->Release();
    }
    front->SetPalette(pb);
    state("another palette on the primary", SYSPAL_NOSTATIC256, b, false);
    front->Flip(nullptr, DDFLIP_WAIT);
    state("after a flip", SYSPAL_NOSTATIC256, b, false);
    front->SetPalette(nullptr);
    state("the palette taken off the primary", SYSPAL_STATIC, b, true);
    front->SetPalette(pb);
    pb->Release();
    state("the palette released, still on the primary", SYSPAL_NOSTATIC256, b, false);
    pa->Release();
    plain->Release();
    back->Release();
    front->Release();
    state("the primary released", SYSPAL_STATIC, b, true);
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// ddraw.dll's activation in exclusive mode, as measured on XP (fmtprobe section 32), the
// messages sent as fmtprobe sends them: the system settings while the game is in front, the
// flip chain at a focus loss, WM_ACTIVATEAPP(TRUE) sent to the minimized window and while
// another of the program's windows is in front, Alt+Tab's and Alt+Esc's key-up. (Where a focus
// loss leaves the window as it is, minimize=off or i3, it isn't run; where it gives another
// program's window the focus, only the start.)
int RunActivation() {
    if (!MinimizesOnFocusLoss()) {
        fprintf(g_out, "SKIP activation as XP's: the focus loss doesn't minimize the window here\n");
        return 0;
    }
    struct Sys {
        BOOL shadow = FALSE, hot = FALSE, ime = FALSE;
        UINT errorMode = 0;
        bool semaphore = false, held = false;  // the fullscreen semaphore there; held (taken), not free
    };
    auto sys = []() {
        Sys s;
        SystemParametersInfoA(SPI_GETCURSORSHADOW, 0, &s.shadow, 0);
        SystemParametersInfoA(SPI_GETHOTTRACKING, 0, &s.hot, 0);
        SystemParametersInfoA(SPI_GETSHOWIMEUI, 0, &s.ime, 0);
        s.errorMode = SetErrorMode(0);
        SetErrorMode(s.errorMode);
        if (HANDLE h = OpenSemaphoreA(SYNCHRONIZE | SEMAPHORE_MODIFY_STATE, FALSE, "DDrawCheckFullscreenSemaphore")) {
            s.semaphore = s.held = true;
            if (WaitForSingleObject(h, 0) == WAIT_OBJECT_0) {  // free: given back
                s.held = false;
                ReleaseSemaphore(h, 1, nullptr);
            }
            CloseHandle(h);
        }
        return s;
    };
    // ddraw.dll's CheckFullscreen: whether a program holds the screen (see the end).
    using CheckFn = BOOL(WINAPI*)();
    const FARPROC checkFn = GetProcAddress(GetModuleHandleA("ddraw.dll"), "CheckFullscreen");
    const auto check = reinterpret_cast<CheckFn>(reinterpret_cast<void*>(checkFn));
    if (!check) return 1;
    const BOOL checkBefore = check();
    // The settings on, so that their going off shows (as on XP before: cursor shadow, hot
    // tracking, IME status window), and an error mode of the test's own.
    const Sys was = sys();
    SystemParametersInfoA(SPI_SETCURSORSHADOW, 0, reinterpret_cast<PVOID>(TRUE), 0);
    SystemParametersInfoA(SPI_SETHOTTRACKING, 0, reinterpret_cast<PVOID>(TRUE), 0);
    SystemParametersInfoA(SPI_SETSHOWIMEUI, TRUE, nullptr, 0);
    const UINT keepMode = SetErrorMode(SEM_NOGPFAULTERRORBOX);
    const Sys before = sys();
    const auto settingsBack = [&]() {
        SetErrorMode(keepMode);
        SystemParametersInfoA(SPI_SETCURSORSHADOW, 0, reinterpret_cast<PVOID>(INT_PTR(was.shadow)), 0);
        SystemParametersInfoA(SPI_SETHOTTRACKING, 0, reinterpret_cast<PVOID>(INT_PTR(was.hot)), 0);
        SystemParametersInfoA(SPI_SETSHOWIMEUI, was.ime, nullptr, 0);
    };
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, 640, 480);
    SetForegroundWindow(hwnd);
    Pump();
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd) return 1;
    HRESULT hr = dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT hm = dd->SetDisplayMode(640, 480, 16, 0, 0);
    Pump();
    const Sys front = sys();
    CHECK(SUCCEEDED(hr) && SUCCEEDED(hm) && front.errorMode == (SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX) &&
                  !front.hot && !front.ime && (!before.shadow || !front.shadow) && front.semaphore && front.held,
          "exclusive, in front: no error boxes (mode 0x%x), no cursor shadow (%d), no hot tracking (%d), no IME status "
          "window (%d), the fullscreen semaphore there and held (%d, %d)",
          front.errorMode, front.shadow, front.hot, front.ime, front.semaphore, front.held);
    // A flipping primary, flipped once: the GDI surface is the back buffer then.
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX;
    fd.dwBackBufferCount = 1;
    IDirectDrawSurface7* prim = nullptr;
    IDirectDrawSurface7* back = nullptr;
    dd->CreateSurface(&fd, &prim, nullptr);
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (prim) prim->GetAttachedSurface(&bc, &back);
    if (!prim || !back) return 1;
    auto gdiIs = [&]() {
        IDirectDrawSurface7* g = nullptr;
        dd->GetGDISurface(&g);
        const int r = !g ? 0 : g == prim ? 1 : g == back ? 2 : 3;
        if (g) g->Release();
        return r;
    };
    prim->Flip(nullptr, DDFLIP_WAIT);
    const int flipped = gdiIs();
    // The focus lost, the window still in front: minimized, set aside (TestCooperativeLevel),
    // the settings back, the flip chain back to the GDI surface; the surfaces can't be
    // restored (the front: not the mode; the back buffer: through its front) until the game is
    // back.
    g_appMsgs = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
    Pump();
    const Sys lost = sys();
    hr = dd->TestCooperativeLevel();
    const HRESULT rf = prim->Restore(), rb = back->Restore();
    const int gdi = gdiIs(), told = g_appMsgs;
    if (OtherTookFocus()) {
        fprintf(g_out, "SKIP the rest of the activation as XP's: another program's window got the focus as the test's was "
                       "minimized (run with no other window open, or XVFB=1)\n");
        back->Release();
        prim->Release();
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        dd->Release();
        DestroyWindow(hwnd);
        settingsBack();
        return 0;
    }
    CHECK(flipped == 2 && IsIconic(hwnd) && hr == DDERR_NOEXCLUSIVEMODE && gdi == 1 && rf == DDERR_WRONGMODE &&
              rb == DDERR_IMPLICITLYCREATED && told == 1 && !g_appWp,
          "focus lost (WM_ACTIVATEAPP(FALSE) in front): minimized (%d), set aside (0x%08lx), the GDI surface the front "
          "buffer again (%d, after a flip %d), Restore 0x%08lx and 0x%08lx, the game told (%d)",
          IsIconic(hwnd) != FALSE, hr, gdi, flipped, rf, rb, told);
    CHECK(lost.errorMode == before.errorMode && lost.hot == before.hot && lost.ime == before.ime &&
              lost.shadow == before.shadow && !lost.semaphore,
          "...the settings back as they were (error mode 0x%x, cursor shadow %d, hot tracking %d, IME %d, semaphore %d)",
          lost.errorMode, lost.shadow, lost.hot, lost.ime, lost.semaphore);
    // WM_ACTIVATEAPP(TRUE) to the minimized window: held back, nothing changes.
    g_appMsgs = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump();
    hr = dd->TestCooperativeLevel();
    CHECK(IsIconic(hwnd) && g_appMsgs == 0 && hr == DDERR_NOEXCLUSIVEMODE,
          "WM_ACTIVATEAPP(TRUE) to the minimized window: still minimized (%d), the game not told (%d), still set aside "
          "(0x%08lx)",
          IsIconic(hwnd) != FALSE, g_appMsgs, hr);
    // Left minimized in front (Wine under a window manager that doesn't minimize, i3): dd2d9
    // restores the window a moment later. Elsewhere restored here. Either way: the game told by
    // a posted WM_ACTIVATEAPP(TRUE) naming its own thread, back in its mode, the settings off
    // again.
    const bool frontMinimized = GetForegroundWindow() == hwnd && IsIconic(hwnd);
    for (int i = 0; i < 50 && frontMinimized && IsIconic(hwnd); i++) {
        Pump();
        Sleep(20);
    }
    Pump();  // (the activation dd2d9 posts as the window is restored)
    if (frontMinimized)
        CHECK(!IsIconic(hwnd) && g_appMsgs == 1,
              "...still minimized in front a moment later: restored by dd2d9 (%d), the game told (%d)", !IsIconic(hwnd),
              g_appMsgs);
    else
        fprintf(g_out, "SKIP restored when left minimized in front: the test window isn't in front\n");
    if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
    SetForegroundWindow(hwnd);
    Pump();
    const Sys back2 = sys();
    hr = dd->TestCooperativeLevel();
    CHECK(GetForegroundWindow() == hwnd && hr == DD_OK && g_appMsgs == 1 && g_appWp &&
              g_appLp == LPARAM(GetCurrentThreadId()) && !back2.hot && back2.semaphore,
          "restored: in front (%d), back (0x%08lx), told by WM_ACTIVATEAPP(TRUE) with its own thread (%d: %d, 0x%lx), "
          "the settings off again (hot tracking %d, semaphore %d)",
          GetForegroundWindow() == hwnd, hr, g_appMsgs, int(g_appWp), static_cast<unsigned long>(g_appLp), back2.hot,
          back2.semaphore);
    // Another of the program's windows in front, WM_ACTIVATEAPP(TRUE) to the game's: passed on as
    // FALSE, the game set aside, its window minimized.
    HWND other = CreateWindowExA(0, "ddtest", "other", WS_POPUP | WS_VISIBLE, 100, 100, 100, 100, nullptr, nullptr,
                                 GetModuleHandleA(nullptr), nullptr);
    SetForegroundWindow(other);
    Pump();
    g_appMsgs = 0;
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump();
    hr = dd->TestCooperativeLevel();
    CHECK(GetForegroundWindow() == other && g_appMsgs == 1 && !g_appWp && !g_appLp && hr == DDERR_NOEXCLUSIVEMODE &&
              IsIconic(hwnd),
          "another of the program's windows in front, WM_ACTIVATEAPP(TRUE): the game told FALSE (%d: %d), set aside "
          "(0x%08lx), minimized (%d)",
          g_appMsgs, int(g_appWp), hr, IsIconic(hwnd) != FALSE);
    DestroyWindow(other);
    SetForegroundWindow(hwnd);
    SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
    Pump();
    // Alt+Tab's and Alt+Esc's key-up: set aside (a posted WM_ACTIVATEAPP(FALSE) with its own
    // thread); Tab without Alt and Alt+F4 change nothing. (Before the first the window is still
    // minimized, from above.)
    struct Key {
        const char* name;
        WPARAM vk;
        LPARAM lp;
        bool aside;
    };
    static const Key kKeys[] = {{"Tab with Alt", VK_TAB, LPARAM(0xE00F0001), true},
                                {"Tab without Alt", VK_TAB, LPARAM(0xC00F0001), false},
                                {"Esc with Alt", VK_ESCAPE, LPARAM(0xE0010001), true},
                                {"Esc without Alt", VK_ESCAPE, LPARAM(0xC0010001), true},
                                {"F4 with Alt", VK_F4, LPARAM(0xE03E0001), false}};
    for (const Key& k : kKeys) {
        SetForegroundWindow(hwnd);
        SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
        // Restored here: left minimized in front, dd2d9 restores it a quarter of a second later,
        // as the key comes.
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        for (int i = 0; i < 10; i++) Pump(), Sleep(20);  // (a window manager restores it in its own time)
        g_appMsgs = 0;
        SendMessageA(hwnd, WM_SYSKEYUP, k.vk, k.lp);
        Pump();
        hr = dd->TestCooperativeLevel();
        const bool min = IsIconic(hwnd) != FALSE;
        CHECK(k.aside ? min && hr == DDERR_NOEXCLUSIVEMODE && g_appMsgs == 1 && !g_appWp &&
                            g_appLp == LPARAM(GetCurrentThreadId())
                      : !min && hr == DD_OK && g_appMsgs == 0,
              "WM_SYSKEYUP, %s: %s (minimized %d, 0x%08lx, %d WM_ACTIVATEAPP: %d, 0x%lx)", k.name,
              k.aside ? "set aside" : "nothing", min, hr, g_appMsgs, int(g_appWp), static_cast<unsigned long>(g_appLp));
        if (min) ShowWindow(hwnd, SW_RESTORE);
    }
    auto inFront = [&]() {
        if (IsIconic(hwnd)) ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        SendMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
        Pump();
    };
    // The Tab let go of the Alt+Tab that brought the game back (Alt down as it came back):
    // nothing; the next one sets it aside. (Alt held with SendInput, as fmtprobe holds it.)
    inFront();
    SendMessageA(hwnd, WM_ACTIVATEAPP, FALSE, 0);
    Pump();
    INPUT alt = {};
    alt.type = INPUT_KEYBOARD;
    alt.ki.wVk = VK_MENU;
    SendInput(1, &alt, sizeof(alt));
    Pump();
    if (GetAsyncKeyState(VK_MENU) < 0) {
        ShowWindow(hwnd, SW_RESTORE);
        SetForegroundWindow(hwnd);
        Pump();
        const bool held = GetAsyncKeyState(VK_MENU) < 0;
        const HRESULT came = dd->TestCooperativeLevel();
        g_appMsgs = 0;
        SendMessageA(hwnd, WM_SYSKEYUP, VK_TAB, LPARAM(0xE00F0001));
        Pump();
        const bool firstMin = IsIconic(hwnd) != FALSE;
        const int firstMsgs = g_appMsgs;
        SendMessageA(hwnd, WM_SYSKEYUP, VK_TAB, LPARAM(0xE00F0001));
        Pump();
        hr = dd->TestCooperativeLevel();
        // (With a window manager Wine reads the keyboard again as the window gets the focus, and
        // SendInput's Alt, which the X server knows nothing of, is up.)
        if (!held) fprintf(g_out, "SKIP Alt held as the game came back: SendInput's Alt let go as the window got the focus\n");
        else CHECK(came == DD_OK && !firstMin && !firstMsgs && IsIconic(hwnd) && hr == DDERR_NOEXCLUSIVEMODE && g_appMsgs == 1 &&
                  !g_appWp && g_appLp == LPARAM(GetCurrentThreadId()),
              "Alt held as the game came back (0x%08lx): the first Tab let go changes nothing (minimized %d, %d "
              "WM_ACTIVATEAPP), the second sets it aside (minimized %d, 0x%08lx, %d: %d, 0x%lx)",
              came, firstMin, firstMsgs, IsIconic(hwnd) != FALSE, hr, g_appMsgs, int(g_appWp), static_cast<unsigned long>(g_appLp));
    } else {
        fprintf(g_out, "SKIP Alt held as the game came back: SendInput's Alt isn't down here\n");
    }
    alt.ki.dwFlags = KEYEVENTF_KEYUP;
    SendInput(1, &alt, sizeof(alt));
    Pump();
    // A suspend request in front (WM_POWER(PWR_SUSPENDREQUEST)): the game set aside first, by
    // a sent WM_ACTIVATEAPP(FALSE) with its own thread, then told of the request.
    inFront();
    g_appMsgs = 0;
    g_powerAt = -1;
    const LRESULT pr = SendMessageA(hwnd, WM_POWER, PWR_SUSPENDREQUEST, 0);
    Pump();
    hr = dd->TestCooperativeLevel();
    const Sys suspended = sys();
    CHECK(IsIconic(hwnd) && hr == DDERR_NOEXCLUSIVEMODE && g_appMsgs == 1 && !g_appWp && g_appLp == LPARAM(GetCurrentThreadId()) &&
              g_powerAt == 1 && pr == 0 && suspended.hot == before.hot && !suspended.semaphore,
          "WM_POWER(PWR_SUSPENDREQUEST) in front: set aside (minimized %d, 0x%08lx), told first (%d WM_ACTIVATEAPP: %d, "
          "0x%lx; the request after %d), the game's answer %ld, the settings back (hot tracking %d, semaphore %d)",
          IsIconic(hwnd) != FALSE, hr, g_appMsgs, int(g_appWp), static_cast<unsigned long>(g_appLp), g_powerAt, long(pr),
          suspended.hot, suspended.semaphore);
    // CheckFullscreen while the game holds the screen: yes (and the display reset to the
    // desktop's mode), the semaphore given back; so no the next time, the game left as it is.
    inFront();
    const BOOL checkFront = check();
    Pump();
    const Sys checked = sys();
    const BOOL checkAgain = check();
    hr = dd->TestCooperativeLevel();
    Pump();
    back->Release();
    prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    Pump();
    const Sys normal = sys();
    const BOOL checkNormal = check();
    CHECK(!checkBefore && checkFront == TRUE && checked.semaphore && !checked.held && !checkAgain && hr == DD_OK && !checkNormal,
          "CheckFullscreen: before %d; exclusive in front %d (the semaphore then there %d, held %d), again %d, the game still "
          "exclusive (0x%08lx); in normal mode %d",
          checkBefore, checkFront, checked.semaphore, checked.held, checkAgain, hr, checkNormal);
    CHECK(normal.errorMode == before.errorMode && normal.hot == before.hot && normal.ime == before.ime &&
              normal.shadow == before.shadow && !normal.semaphore,
          "normal mode again: the settings as they were (error mode 0x%x, cursor shadow %d, hot tracking %d, IME %d, "
          "semaphore %d)",
          normal.errorMode, normal.shadow, normal.hot, normal.ime, normal.semaphore);
    dd->Release();
    DestroyWindow(hwnd);
    // A program that ends in exclusive mode without releasing anything ("ddtest leave", a
    // process of its own): the settings are put back as it ends, the semaphore gone. Read by
    // another process ("ddtest leave after": this one may hold what it read before).
    const DWORD left = RunChild("leave"), after = RunChild("leave after");
    Pump();
    CHECK(left == 0 && after == DWORD(10 + (before.hot ? 1 : 0) + (before.shadow ? 2 : 0)) && !sys().semaphore,
          "a program ended in exclusive mode without releasing DirectDraw (exit %lu: 0, hot tracking off there): the settings "
          "as they were (%lu: 10 + hot tracking %d + 2 x cursor shadow %d), the semaphore gone (%d)",
          left, after, before.hot, before.shadow, !sys().semaphore);
    settingsBack();
    return 0;
}

// "ddtest leave", started by RunActivation: exclusive mode taken, in front, and the process
// ended there, nothing released. Its exit code: 0 if the settings were off (hot tracking, which
// RunActivation turned on), 2 if not, 1 if exclusive mode couldn't be taken. "ddtest leave
// after": the settings as a new process finds them, 10 + hot tracking + 2 x cursor shadow.
int RunLeave(bool after) {
    if (after) {
        BOOL hot = FALSE, shadow = FALSE;
        SystemParametersInfoA(SPI_GETHOTTRACKING, 0, &hot, 0);
        SystemParametersInfoA(SPI_GETCURSORSHADOW, 0, &shadow, 0);
        ExitProcess(UINT(10 + (hot ? 1 : 0) + (shadow ? 2 : 0)));
    }
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, 640, 480);
    SetForegroundWindow(hwnd);
    Pump();
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    if (!dd || FAILED(dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN)) ||
        FAILED(dd->SetDisplayMode(640, 480, 16, 0, 0)))
        ExitProcess(1);
    Pump();
    BOOL hot = TRUE;
    SystemParametersInfoA(SPI_GETHOTTRACKING, 0, &hot, 0);
    ExitProcess(hot ? 2 : 0);
}

// DDSCL_NOWINDOWCHANGES with the mode shown scaled (run with display=borderless): Hydro
// Thunder takes exclusive mode with 0x55 and its 640x480 window. ddraw.dll leaves the window
// alone, the switched 640x480 mode filling the screen with it; borderless switches nothing,
// so the window covers the screen instead. Back in normal mode (0xC) it isn't topmost.
int RunNoWindowChanges() {
    // The real functions: dd2d9 shows the game its mode's coordinates through the imports.
    HMODULE u32 = GetModuleHandleA("user32.dll");
    using MetricsFn = int(WINAPI*)(int);
    using RectFn = BOOL(WINAPI*)(HWND, RECT*);
    const auto realMetrics = reinterpret_cast<MetricsFn>(RealExport(u32, "GetSystemMetrics"));
    const auto realWindowRect = reinterpret_cast<RectFn>(RealExport(u32, "GetWindowRect"));
    const int sw = realMetrics(SM_CXSCREEN), sh = realMetrics(SM_CYSCREEN);
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    const DWORD coop = DDSCL_FULLSCREEN | DDSCL_NOWINDOWCHANGES | DDSCL_EXCLUSIVE | DDSCL_ALLOWMODEX;  // 0x55
    HRESULT hr = dd->SetCooperativeLevel(hwnd, coop);
    HRESULT hr2 = dd->SetDisplayMode(640, 480, 16, 0, 0);
    for (int i = 0; i < 10; i++) {
        Pump();
        Sleep(20);
    }
    RECT c = {};  // (a popup: its window rectangle is its client area)
    realWindowRect(hwnd, &c);
    CHECK(SUCCEEDED(hr) && SUCCEEDED(hr2) && c.left == 0 && c.top == 0 && c.right == sw && c.bottom == sh,
          "no window changes, borderless: the window covers the screen (0x%08lx, 0x%08lx; %ld,%ld-%ld,%ld)", hr, hr2,
          c.left, c.top, c.right, c.bottom);
    // Hydro Thunder then sizes its window to the mode at 0,0 and loads for two seconds
    // without reading its messages: still covering, without a message pumped.
    SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOACTIVATE);
    realWindowRect(hwnd, &c);
    CHECK(c.left == 0 && c.top == 0 && c.right == sw && c.bottom == sh,
          "borderless: the game sizing its window to the mode keeps it covering, messages unread (%ld,%ld-%ld,%ld)", c.left,
          c.top, c.right, c.bottom);
    // The same with its style set again and SWP_FRAMECHANGED, as games set their window up:
    // still covering, no message read.
    SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE);
    SetWindowPos(hwnd, nullptr, 0, 0, 640, 480, SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    realWindowRect(hwnd, &c);
    CHECK(c.left == 0 && c.top == 0 && c.right == sw && c.bottom == sh,
          "borderless: the same with a frame change (SWP_FRAMECHANGED) keeps it covering (%ld,%ld-%ld,%ld)", c.left, c.top,
          c.right, c.bottom);
    for (int i = 0; i < 5; i++) {  // (the check dd2d9 posts after a frame change, done)
        Pump();
        Sleep(20);
    }
    // A smaller window (the game going windowed) is the game's.
    SetWindowPos(hwnd, nullptr, 100, 100, 400, 300, SWP_NOZORDER | SWP_NOACTIVATE);
    for (int i = 0; i < 5; i++) {
        Pump();
        Sleep(20);
    }
    realWindowRect(hwnd, &c);
    CHECK(c.left == 100 && c.top == 100 && c.right == 500 && c.bottom == 400,
          "borderless: a smaller window stays as the game sized it (%ld,%ld-%ld,%ld)", c.left, c.top, c.right, c.bottom);
    // A game setting its window back to the mode's size from its window procedure, in the
    // middle of dd2d9's own covering (Hydro Thunder: the check above didn't catch it).
    g_keepW = 640, g_keepH = 480;
    dd->SetDisplayMode(800, 600, 16, 0, 0);  // (dd2d9 covers again, the game answers)
    dd->SetDisplayMode(640, 480, 16, 0, 0);
    realWindowRect(hwnd, &c);
    g_keepW = g_keepH = 0;
    CHECK(c.left == 0 && c.top == 0 && c.right == sw && c.bottom == sh,
          "borderless: a game sizing its window back from its window procedure keeps it covering (%ld,%ld-%ld,%ld)",
          c.left, c.top, c.right, c.bottom);
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL | DDSCL_NOWINDOWCHANGES);  // 0xC
    Pump();
    CHECK(!(GetWindowLongA(hwnd, GWL_EXSTYLE) & WS_EX_TOPMOST), "no window changes, borderless: not topmost in normal mode");
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// ---- audit: how the game's picture lands on the real screen, scenario by scenario, under
// the display setting the run has (borderless: covering the screen, scaled; window: a
// centered window of the mode's size). Each scenario fills the primary green and looks at
// the real screen (the real functions: dd2d9 shows the game its mode's coordinates).
namespace audit {
using MetricsFn = int(WINAPI*)(int);
using RectFn = BOOL(WINAPI*)(HWND, RECT*);
MetricsFn realMetrics;
RectFn realWindowRect, realClientRect;
int sw, sh;
bool borderless;

void Init(bool isBorderless) {
    HMODULE u32 = GetModuleHandleA("user32.dll");
    realMetrics = reinterpret_cast<MetricsFn>(RealExport(u32, "GetSystemMetrics"));
    realWindowRect = reinterpret_cast<RectFn>(RealExport(u32, "GetWindowRect"));
    realClientRect = reinterpret_cast<RectFn>(RealExport(u32, "GetClientRect"));
    sw = realMetrics(SM_CXSCREEN);
    sh = realMetrics(SM_CYSCREEN);
    borderless = isBorderless;
}
void Settle(int n = 10) {
    for (int i = 0; i < n; i++) {
        Pump();
        Sleep(30);
    }
}
COLORREF Screen(int x, int y) {
    HDC dc = GetDC(nullptr);
    const COLORREF c = GetPixel(dc, x, y) & 0xFFFFFF;
    ReleaseDC(nullptr, dc);
    return c;
}
void FillGreen(IDirectDraw7* dd, IDirectDrawSurface7** keep) {
    DDSURFACEDESC2 d = {};
    d.dwSize = sizeof(d);
    d.dwFlags = DDSD_CAPS;
    d.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE;
    *keep = nullptr;
    if (FAILED(dd->CreateSurface(&d, keep, nullptr)) || !*keep) return;
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    fx.dwFillColor = 0x07E0;  // green in 565, and enough of it in 8888 too
    (*keep)->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
}
// The picture where the setting puts it: borderless, the screen's middle and the middle of its
// bottom edge (scaled to the full height, not the mode's 480 lines in the corner); window, the
// middle of a centered window whose client area is the mode's size.
void Expect(HWND hwnd, int mw, int mh, const char* what, bool scaled = true) {
    Settle();
    if (borderless) {
        COLORREF mid = Screen(sw / 2, sh / 2), low = Screen(sw / 2, sh - 4);
        // (A new device's first frame can take longer on a busy machine: up to 3 s.)
        for (int i = 0; i < 100 && !(mid & 0xFF00 && low & 0xFF00); i++) {
            Settle(1);
            mid = Screen(sw / 2, sh / 2), low = Screen(sw / 2, sh - 4);
        }
        CHECK(mid & 0xFF00 && low & 0xFF00, "audit %s: the picture covers the screen (middle %06lx, bottom %06lx)", what,
              mid, low);
    } else {
        RECT c = {};
        realClientRect(hwnd, &c);
        RECT w = {};
        realWindowRect(hwnd, &w);
        // Scaled with the display's scaling (dpiaware=on, dd2d9's own), as far as the work
        // area takes it: at 96 DPI the mode's size.
        int ew = mw, eh = mh;
        HMODULE u32 = GetModuleHandleA("user32.dll");
        using DpiFn = UINT(WINAPI*)(HWND);
        using AdjustFn = BOOL(WINAPI*)(RECT*, DWORD, BOOL, DWORD, UINT);
        using MonitorFn = BOOL(WINAPI*)(HMONITOR, MONITORINFO*);
        auto dpiOf = reinterpret_cast<DpiFn>(reinterpret_cast<void*>(GetProcAddress(u32, "GetDpiForWindow")));
        auto adjust = reinterpret_cast<AdjustFn>(reinterpret_cast<void*>(GetProcAddress(u32, "AdjustWindowRectExForDpi")));
        auto monitor = reinterpret_cast<MonitorFn>(RealExport(u32, "GetMonitorInfoW"));
        const UINT dpi = dpiOf ? dpiOf(hwnd) : 96;
        double s = dpi / 96.0;
        if (scaled && s > 1.0 && adjust && monitor) {
            RECT f = {0, 0, 0, 0};
            adjust(&f, DWORD(GetWindowLongA(hwnd, GWL_STYLE)), GetMenu(hwnd) != nullptr,
                   DWORD(GetWindowLongA(hwnd, GWL_EXSTYLE)), dpi);
            MONITORINFO mi = {};
            mi.cbSize = sizeof(mi);
            monitor(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);
            const double fitW = double(mi.rcWork.right - mi.rcWork.left - (f.right - f.left)) / mw;
            const double fitH = double(mi.rcWork.bottom - mi.rcWork.top - (f.bottom - f.top)) / mh;
            s = std::max(1.0, std::min(s, std::min(fitW, fitH)));
            ew = int(mw * s + 0.5);
            eh = int(mh * s + 0.5);
        }
        CHECK(c.right == ew && c.bottom == eh, "audit %s: a window of the mode's size at %u DPI, %dx%d (%ldx%ld at %ld,%ld)",
              what, dpi, ew, eh, c.right, c.bottom, w.left, w.top);
        // The picture fills it: its middle and its bottom right corner green.
        using PointFn = BOOL(WINAPI*)(HWND, POINT*);
        auto toScreen = reinterpret_cast<PointFn>(RealExport(u32, "ClientToScreen"));
        POINT mid = {c.right / 2, c.bottom / 2}, corner = {c.right - 3, c.bottom - 3};
        toScreen(hwnd, &mid);
        toScreen(hwnd, &corner);
        const COLORREF pm = Screen(mid.x, mid.y), pc = Screen(corner.x, corner.y);
        CHECK(!scaled || (pm & 0xFF00 && pc & 0xFF00), "audit %s: the picture fills the window (middle %06lx, corner %06lx)",
              what, pm, pc);
    }
}
IDirectDraw7* Make() {
    IDirectDraw7* dd = nullptr;
    DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr);
    return dd;
}
void Done(IDirectDraw7* dd, IDirectDrawSurface7* prim, HWND hwnd, HWND coopWnd = nullptr) {
    if (prim) prim->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(coopWnd ? coopWnd : hwnd, DDSCL_NORMAL);
    dd->Release();
    if (hwnd) DestroyWindow(hwnd);
    Settle(3);
}
// (Audit L's dialog: after a few timer ticks, whether it's in front and topmost, and which
// window Wine finds at its middle; then, with `nested`, it opens a dialog of its own from
// `tmpl` that does the same, and ends.)
struct DialogResult {
    bool front = false, topmost = false;
    HWND at = nullptr, dialog = nullptr;
    int ticks = 0;
    const DLGTEMPLATE* tmpl = nullptr;
    struct DialogResult* nested = nullptr;
};
// (Audit M's splash window, on a thread of its own.)
struct Splash {
    HWND hwnd = nullptr;
    HANDLE up = CreateEventA(nullptr, TRUE, FALSE, nullptr);
};
DWORD WINAPI SplashThread(void* p) {
    auto* s = static_cast<Splash*>(p);
    s->hwnd = CreateWindowExA(0, "#32770", "splash", WS_POPUP | WS_VISIBLE, 100, 100, 200, 100, nullptr, nullptr,
                              GetModuleHandleA(nullptr), nullptr);
    SetForegroundWindow(s->hwnd);
    MSG msg;
    PeekMessageA(&msg, nullptr, 0, 0, PM_NOREMOVE);
    SetEvent(s->up);
    while (GetMessageA(&msg, nullptr, 0, 0) > 0) DispatchMessageA(&msg);
    DestroyWindow(s->hwnd);
    return 0;
}

// (The game's window in audit M: Windows sends WM_ACTIVATEAPP while the window activated isn't
// the foreground window yet, Wine only once it is. Sent here as Windows does.)
struct Activated {
    WNDPROC orig = nullptr;
    int early = 0, away = 0;  // sent so; WM_ACTIVATEAPP(FALSE) the game got
} g_activated;
LRESULT CALLBACK ActivatedProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_WINDOWPOSCHANGING && !(reinterpret_cast<WINDOWPOS*>(lp)->flags & SWP_NOACTIVATE) &&
        GetForegroundWindow() != h) {
        g_activated.early++;
        SendMessageA(h, WM_ACTIVATEAPP, TRUE, 0);
    }
    if (msg == WM_ACTIVATEAPP && !wp) g_activated.away++;
    return CallWindowProcA(g_activated.orig, h, msg, wp, lp);
}

INT_PTR CALLBACK DialogProc(HWND d, UINT msg, WPARAM, LPARAM lp) {
    auto* r = reinterpret_cast<DialogResult*>(GetWindowLongPtrA(d, DWLP_USER));
    if (msg == WM_INITDIALOG) {
        SetWindowLongPtrA(d, DWLP_USER, lp);
        SetTimer(d, 1, 30, nullptr);
        return TRUE;
    }
    if (msg == WM_TIMER && r && ++r->ticks >= 10) {
        KillTimer(d, 1);
        RECT dr = {};
        GetWindowRect(d, &dr);
        const POINT mid = {(dr.left + dr.right) / 2, (dr.top + dr.bottom) / 2};
        r->dialog = d;
        r->front = GetForegroundWindow() == d;
        r->topmost = (GetWindowLongA(d, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        r->at = GetAncestor(WindowFromPoint(mid), GA_ROOT);
        if (r->nested) DialogBoxIndirectParamA(GetModuleHandleA(nullptr), r->tmpl, d, DialogProc, LPARAM(r->nested));
        EndDialog(d, 1);
        return TRUE;
    }
    return FALSE;
}
}  // namespace audit

int RunAudit(bool borderless) {
    using namespace audit;
    Init(borderless);
    const DWORD fs = DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN;
    IDirectDrawSurface7* prim = nullptr;
    {  // A. The usual: a popup the desktop's size.
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "A usual");
        Done(dd, prim, h);
    }
    {  // B. A popup the mode's size, NOWINDOWCHANGES (Hydro Thunder).
        HWND h = MakeWindow(WS_POPUP, 640, 480);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs | DDSCL_NOWINDOWCHANGES | DDSCL_ALLOWMODEX);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "B no window changes", false);
        Done(dd, prim, h);
    }
    {  // C. An overlapped window with its frame, small, exclusive.
        HWND h = MakeWindow(WS_OVERLAPPEDWINDOW, 400, 300);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "C framed window");
        Done(dd, prim, h);
    }
    {  // D. The mode changed while running: 640x480, 800x600, back.
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        dd->SetDisplayMode(800, 600, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 800, 600, "D mode change 800x600");
        if (prim) prim->Release();
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "D mode change back to 640x480");
        Done(dd, prim, h);
    }
    {  // E. The window hidden after the mode is set, shown again.
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        ShowWindow(h, SW_HIDE);
        Settle(3);
        ShowWindow(h, SW_SHOW);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "E hidden and shown");
        Done(dd, prim, h);
    }
    {  // F. The game's own window sized to the mode at the centre of the desktop.
        HWND h = MakeWindow(WS_POPUP, 640, 480);
        SetWindowPos(h, nullptr, (sw - 640) / 2, (sh - 480) / 2, 640, 480, SWP_NOZORDER);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Expect(h, 640, 480, "F centered mode-size window");
        Done(dd, prim, h);
    }
    {  // G. Focus and device windows (SETFOCUSWINDOW, then CREATEDEVICEWINDOW).
        HWND focus = MakeWindow(WS_POPUP, 100, 100);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(focus, DDSCL_SETFOCUSWINDOW);
        dd->SetCooperativeLevel(nullptr, DDSCL_CREATEDEVICEWINDOW | fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        // (Borderless: the device window covers the screen. Window: the game's focus window is
        // the centered window, the device window hidden.)
        Expect(focus, 640, 480, "G device window");
        if (prim) prim->Release();
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(focus, DDSCL_NORMAL);
        dd->Release();
        DestroyWindow(focus);
        Settle(3);
    }
    {  // H. Normal mode with SetDisplayMode, a mode-size popup at 0,0 drawn into (ddraw.dll
       //    changes the real mode in normal mode too: the window then fills the screen).
        HWND h = MakeWindow(WS_POPUP, 640, 480);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, DDSCL_NORMAL);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        // Known: borderless shows this in the corner (the window, normal mode, is the game's:
        // nothing covers). No game is known to do it; recorded, not checked.
        Settle();
        fprintf(g_out, "INFO audit H normal mode with a display mode (%s): screen middle %06lx\n",
                borderless ? "borderless" : "window", Screen(sw / 2, sh / 2));
        Done(dd, prim, h);
    }
    {  // I. What the game reads of the screen after SetDisplayMode, by the ways it may ask.
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        Settle(3);
        RECT desk = {};
        GetWindowRect(GetDesktopWindow(), &desk);
        MONITORINFO mi = {};
        mi.cbSize = sizeof(mi);
        GetMonitorInfoA(MonitorFromWindow(h, MONITOR_DEFAULTTOPRIMARY), &mi);
        DEVMODEA dm = {};
        dm.dmSize = sizeof(dm);
        EnumDisplaySettingsA(nullptr, ENUM_CURRENT_SETTINGS, &dm);
        HDC dc = GetDC(nullptr);
        const int hres = GetDeviceCaps(dc, HORZRES);
        ReleaseDC(nullptr, dc);
        const int cx = GetSystemMetrics(SM_CXSCREEN);
        CHECK(cx == 640 && hres == 640 && desk.right - desk.left == 640 && mi.rcMonitor.right - mi.rcMonitor.left == 640 &&
                  dm.dmPelsWidth == 640 && dm.dmPelsHeight == 480,
              "audit I: every way of asking says the mode's 640 (SM_CXSCREEN %d, HORZRES %d, desktop window %ld, monitor "
              "%ld, current mode %lux%lu)",
              cx, hres, desk.right - desk.left, mi.rcMonitor.right - mi.rcMonitor.left, dm.dmPelsWidth, dm.dmPelsHeight);
        // J. The game putting the "current" mode it read back with ChangeDisplaySettings: done,
        //    the real display untouched.
        const LONG cr = ChangeDisplaySettingsA(&dm, CDS_FULLSCREEN);
        Settle(3);
        CHECK(cr == DISP_CHANGE_SUCCESSFUL && realMetrics(SM_CXSCREEN) == sw,
              "audit J: ChangeDisplaySettings to the mode shown: succeeds, the real display stays (%ld, %d wide)", cr,
              realMetrics(SM_CXSCREEN));
        Done(dd, nullptr, h);
    }
    // K. A dialog of the game's in front, and the window manager sizing the game's window to
    //    make room for it (i3 tiled Claw's custom level menu beside the game): left so while
    //    the dialog is in front, the screen covered again once the game's window is.
    //    (Borderless under Wine: the window manager's doing, user32's own SetWindowPos.)
    const bool wine = GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") != nullptr;
    if (!borderless || !wine) {
        fprintf(g_out, "SKIP audit K: a window manager's doing, borderless under Wine only\n");
    } else {
        using PosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
        const auto realPos = reinterpret_cast<PosFn>(RealExport(GetModuleHandleA("user32.dll"), "SetWindowPos"));
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Settle(3);
        // (Owned by the game's window, as Claw's menu, a DialogBox of CrazyHook's.)
        HWND dialog = CreateWindowExA(0, "#32770", "level menu", WS_POPUP | WS_CAPTION | WS_VISIBLE, 0, 0, sw / 2, sh / 2,
                                      h, nullptr, GetModuleHandleA(nullptr), nullptr);
        SetForegroundWindow(dialog);
        Settle(3);
        const bool dialogFront = GetForegroundWindow() == dialog;
        realPos(h, nullptr, sw / 2, 0, sw / 2, sh, SWP_NOZORDER | SWP_NOACTIVATE);
        Settle();
        RECT w = {};
        realWindowRect(h, &w);
        if (!dialogFront) {
            fprintf(g_out, "SKIP audit K: the dialog didn't come in front\n");
        } else {
            CHECK(w.left == sw / 2 && w.right - w.left == sw / 2,
                  "audit K: sized by the window manager with a dialog of the game's in front: left so (%ld,%ld-%ld,%ld)",
                  w.left, w.top, w.right, w.bottom);
            // Moved through the game's own call (CrazyHook shows Claw's menu from inside one,
            // and i3 kept moving the window 12 rows up while it was up): left so too.
            SetWindowPos(h, nullptr, 0, -12, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
            Settle(3);
            realWindowRect(h, &w);
            CHECK(w.top == -12, "audit K: moved by the game's own call with a dialog of the game's in front: left so (%ld,%ld)",
                  w.left, w.top);
            SetForegroundWindow(h);
            Settle(3);
            DestroyWindow(dialog);
            dialog = nullptr;
            Expect(h, 640, 480, "K the game's window back in front");
        }
        if (dialog) DestroyWindow(dialog);
        Done(dd, prim, h);
    }
    // L. A modal dialog owned by the game's window (DialogBox, as CrazyHook's custom level menu
    //    for Claw): over the game's window in Wine's own stacking, where its clicks go. Under
    //    i3 and Openbox, Wine left it below the game's topmost window, and gave its clicks to
    //    the disabled game. (Without a window manager Wine makes it topmost itself: here the
    //    check only keeps it so.) Then a dialog opened from that one, owned by it: the same.
    if (!wine) {
        fprintf(g_out, "SKIP audit L: Wine's stacking, under Wine only\n");
    } else {
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        IDirectDraw7* dd = Make();
        dd->SetCooperativeLevel(h, fs);
        dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        Settle(3);
        struct Tmpl {
            DLGTEMPLATE t;
            WORD menu, cls, title;
        } tmpl = {};
        tmpl.t.style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME | DS_CENTER | WS_VISIBLE;
        tmpl.t.cx = 160;
        tmpl.t.cy = 120;
        DialogResult res, nested;
        res.tmpl = &tmpl.t;
        res.nested = &nested;
        DialogBoxIndirectParamA(GetModuleHandleA(nullptr), &tmpl.t, h, DialogProc, reinterpret_cast<LPARAM>(&res));
        if (!res.front)
            fprintf(g_out, "SKIP audit L: the dialog didn't come in front\n");
        else
            CHECK(res.topmost && res.at == res.dialog,
                  "audit L: a modal dialog owned by the game's window: topmost (%d), the window at its middle the dialog "
                  "(%p, the dialog %p, the game's %p)",
                  res.topmost, static_cast<void*>(res.at), static_cast<void*>(res.dialog), static_cast<void*>(h));
        // (And one opened from that dialog, owned by it.)
        if (!nested.front)
            fprintf(g_out, "SKIP audit L: the nested dialog didn't come in front\n");
        else
            CHECK(nested.topmost && nested.at == nested.dialog,
                  "audit L: a dialog opened from the game's dialog: topmost (%d), the window at its middle the dialog "
                  "(%p, the dialog %p)",
                  nested.topmost, static_cast<void*>(nested.at), static_cast<void*>(nested.dialog));
        SetForegroundWindow(h);
        Settle(3);
        Done(dd, prim, h);
    }
    // M. Exclusive mode taken with a splash window of another of the game's threads in front (Nerf
    //    ArenaBlast): the activation this brings the game's window isn't the user switching away.
    {
        HWND h = MakeWindow(WS_POPUP, sw, sh);
        Splash s;
        HANDLE thread = CreateThread(nullptr, 0, SplashThread, &s, 0, nullptr);
        WaitForSingleObject(s.up, 5000);
        Settle(3);
        const bool splashFront = GetForegroundWindow() == s.hwnd;
        g_activated = {};
        g_activated.orig = reinterpret_cast<WNDPROC>(SetWindowLongPtrA(h, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(ActivatedProc)));
        IDirectDraw7* dd = Make();
        const HRESULT coop = dd->SetCooperativeLevel(h, fs);
        const bool iconic = IsIconic(h) != FALSE, front = GetForegroundWindow() == h;
        const HRESULT level = dd->TestCooperativeLevel();
        const HRESULT mode = dd->SetDisplayMode(640, 480, 16, 0, 0);
        FillGreen(dd, &prim);
        if (!splashFront || !front || !g_activated.early)
            fprintf(g_out, "SKIP audit M: the splash window (%d) or the game's (%d) didn't come in front, or no activation (%d)\n",
                    splashFront, front, g_activated.early);
        else {
            CHECK(coop == DD_OK && !iconic && !g_activated.away && level == DD_OK && mode == DD_OK && prim && prim->IsLost() == DD_OK,
                  "audit M: exclusive mode taken from behind a splash window of the game's: minimized %d, told it's "
                  "away %d times, TestCooperativeLevel 0x%08lx, SetDisplayMode 0x%08lx, a primary %d", iconic, g_activated.away, level, mode, prim != nullptr);
            Expect(h, 640, 480, "M in front of the splash window");
        }
        PostThreadMessageA(GetThreadId(thread), WM_QUIT, 0, 0);
        WaitForSingleObject(thread, 5000);
        CloseHandle(thread);
        CloseHandle(s.up);
        Done(dd, prim, h);
    }
    return 0;
}
