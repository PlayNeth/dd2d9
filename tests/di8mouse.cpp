// di8mouse: a game's mouse reading through DirectInput 8, for mousemerge. It opens a
// DirectDraw window (so that the ddraw.dll beside it is loaded), makes the system mouse with
// DirectInput8Create and a buffer of 16 entries, and reads it once a frame, 60 times a
// second, 16 entries at most: what a game of the time does. A mouse that reports 1000 times a
// second or more fills that buffer between two frames; the moves that didn't fit are lost
// (DI_BUFFEROVERFLOW) and the pointer falls behind the hand.
//
//   di8mouse           10 seconds of the real mouse: move it in circles, fast. Each second's
//                      line in di8mouse.txt (and the window's title) says how many entries
//                      the reads returned, the distance they add up to and the overflows.
//                      With mousemerge=on: a few entries a frame, no overflow. With
//                      mousemerge=off and a fast mouse: 16 entries a frame, overflows.
//   di8mouse auto      no hand needed: 3000 moves of a pixel sent in 3 seconds (SendInput),
//                      and PASS or FAIL in di8mouse.txt: merged, they come as 4 entries a
//                      frame at most, with no overflow, and add up to what was sent (9 in 10
//                      at least: Wine's DirectInput 8 itself delivers 96 in 100, see "big").
//                      tools/runtests.sh runs this, and with "7" and "com".
//   di8mouse ... 7     the same through DirectInput 7 (DirectInputCreateEx), to compare.
//   di8mouse ... big   a buffer of 4096 entries, all read each frame: nothing can overflow,
//                      so the run shows what DirectInput itself delivers of what was sent.
//   di8mouse ... abs   absolute axes (DIPROPAXISMODE_ABS): X's coordinate followed instead.
//   di8mouse ... com   DirectInput made through COM (CoCreateInstance and Initialize)
//                      instead of DirectInput8Create or DirectInputCreateEx.
#define WIN32_LEAN_AND_MEAN
#define INITGUID
#include <windows.h>
#include <mmsystem.h>
#include <objbase.h>
#include <ddraw.h>
#define DIRECTINPUT_VERSION 0x0800
#include <dinput.h>

#include <cstdio>
#include <cstring>

#include "testutil.h"

extern "C" HRESULT WINAPI DirectInputCreateEx(HINSTANCE, DWORD, REFIID, void**, IUnknown*);  // (dinput.dll)

namespace {

volatile LONG g_sent;  // pixels sent so far (auto)
volatile LONG g_sending;

DWORD WINAPI Sender(void*) {
    // A 1000 Hz mouse: a move of a pixel to the right each millisecond.
    timeBeginPeriod(1);
    const DWORD start = GetTickCount();
    for (int i = 0; i < 3000; i++) {
        INPUT in = {};
        in.type = INPUT_MOUSE;
        in.mi.dx = 1;
        in.mi.dwFlags = MOUSEEVENTF_MOVE;
        if (SendInput(1, &in, sizeof(in)) == 1) InterlockedIncrement(&g_sent);
        while (GetTickCount() - start < DWORD(i + 1)) Sleep(1);
    }
    timeEndPeriod(1);
    InterlockedExchange(&g_sending, 0);
    return 0;
}

}  // namespace

// di8mouse list [7] [com] [km]: DirectInput's EnumDevices as a game calls it, with dd2d9's
// inputdevices= at work or off (the same checks hold either way): every device
// listed twice running, the same ones in the same order; a callback that stops after the first
// is called once, both times; each device asked for by kind is of that kind; `km` (run with
// inputdevices=keyboardmouse): nothing but keyboards and mice listed.
struct Listed {
    GUID guid[64];
    DWORD type[64];
    int n;
    bool stopAtFirst;
};

BOOL CALLBACK ListDevice(const DIDEVICEINSTANCEA* d, void* ref) {
    auto* l = static_cast<Listed*>(ref);
    if (l->n < 64) l->guid[l->n] = d->guidInstance, l->type[l->n] = d->dwDevType;
    l->n++;
    return l->stopAtFirst ? DIENUM_STOP : DIENUM_CONTINUE;
}

int RunList(IUnknown* di, bool seven, bool km) {
    // (IDirectInput7A and 8A: EnumDevices in the same place, called through 8's type.)
    auto* d8 = static_cast<IDirectInput8A*>(static_cast<void*>(di));
    const char* v = seven ? "7" : "8";
    const DWORD all = 0;  // DIDEVTYPE 0 / DI8DEVCLASS_ALL
    Listed a = {}, b = {};
    LARGE_INTEGER f, t0, t1, t2;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    const HRESULT h1 = d8->EnumDevices(all, ListDevice, &a, DIEDFL_ALLDEVICES);
    QueryPerformanceCounter(&t1);
    const HRESULT h2 = d8->EnumDevices(all, ListDevice, &b, DIEDFL_ALLDEVICES);
    QueryPerformanceCounter(&t2);
    bool same = a.n == b.n && a.n > 0;
    for (int i = 0; same && i < a.n && i < 64; i++) same = IsEqualGUID(a.guid[i], b.guid[i]) && a.type[i] == b.type[i];
    CHECK(SUCCEEDED(h1) && SUCCEEDED(h2) && same,
          "DirectInput %s EnumDevices twice: %d and %d devices, the same in the same order (0x%08lx 0x%08lx)", v, a.n, b.n, h1, h2);
    fprintf(g_out, "     the first call took %.3f ms, the second %.3f ms\n",
            double(t1.QuadPart - t0.QuadPart) * 1e3 / double(f.QuadPart), double(t2.QuadPart - t1.QuadPart) * 1e3 / double(f.QuadPart));
    Listed s1 = {}, s2 = {};
    s1.stopAtFirst = s2.stopAtFirst = true;
    d8->EnumDevices(all, ListDevice, &s1, DIEDFL_ALLDEVICES);
    d8->EnumDevices(all, ListDevice, &s2, DIEDFL_ALLDEVICES);
    CHECK(s1.n == 1 && s2.n == 1, "DirectInput %s EnumDevices, the callback stopping at the first: called %d and %d times", v, s1.n,
          s2.n);
    // By kind: mice, then keyboards (DirectInput 8's classes 2 and 3 are pointers and keyboards).
    const DWORD askMouse = seven ? DIDEVTYPE_MOUSE : 2, askKeys = seven ? DIDEVTYPE_KEYBOARD : 3;
    const DWORD isMouse = seven ? DIDEVTYPE_MOUSE : 0x12, isKeys = seven ? DIDEVTYPE_KEYBOARD : 0x13;
    Listed m = {}, k = {};
    d8->EnumDevices(askMouse, ListDevice, &m, DIEDFL_ALLDEVICES);
    d8->EnumDevices(askKeys, ListDevice, &k, DIEDFL_ALLDEVICES);
    bool kinds = m.n > 0 && k.n > 0;
    for (int i = 0; i < m.n && i < 64; i++) kinds &= (m.type[i] & 0xFF) == isMouse || (!seven && (m.type[i] & 0xFF) == 0x1A);
    for (int i = 0; i < k.n && i < 64; i++) kinds &= (k.type[i] & 0xFF) == isKeys;
    CHECK(kinds, "DirectInput %s EnumDevices by kind: %d mice and %d keyboards, each of its kind", v, m.n, k.n);
    if (km) {
        bool only = a.n > 0;
        for (int i = 0; i < a.n && i < 64; i++) only &= (a.type[i] & 0xFF) == isMouse || (a.type[i] & 0xFF) == isKeys;
        CHECK(only, "DirectInput %s EnumDevices with inputdevices=keyboardmouse: %d devices, keyboards and mice alone", v, a.n);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE inst, HINSTANCE, LPSTR cmd, int) {
    const bool autoRun = strstr(cmd, "auto") != nullptr, seven = strstr(cmd, "7") != nullptr, com = strstr(cmd, "com") != nullptr;
    const bool absolute = strstr(cmd, "abs") != nullptr;  // axes that give coordinates
    const DWORD room = strstr(cmd, "big") ? 4096 : 16;  // the buffer's entries, and a read's
    static BYTE buf[4096 * 20];
    g_out = OpenResults("di8mouse.txt", "w");
    if (!g_out) return 2;

    WNDCLASSA wc = {};  // (not CreateTestWindow: its background is painted black)
    wc.lpfnWndProc = QuitWndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorA(nullptr, MAKEINTRESOURCEA(32512));
    wc.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    wc.lpszClassName = "di8mouse";
    RegisterClassA(&wc);
    HWND hwnd = CreateWindowA("di8mouse", "di8mouse", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 100, 100, 640, 480, nullptr, nullptr,
                              inst, nullptr);
    IDirectDraw* dd = nullptr;  // (the ddraw.dll beside the program, as a game has it)
    if (SUCCEEDED(DirectDrawCreate(nullptr, &dd, nullptr))) dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);

    // The mouse: the same calls on IDirectInputDevice7 and 8 (the first entries of their
    // tables are the same), so DirectInput 7's is used through 8's type.
    IDirectInputDevice8A* dev = nullptr;
    HRESULT hr;
    IUnknown* di = nullptr;
    if (com) CoInitialize(nullptr);
    if (seven) {
        IDirectInput7A* di7 = nullptr;
        if (com) {
            hr = CoCreateInstance(CLSID_DirectInput, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectInput7A, reinterpret_cast<void**>(&di7));
            if (SUCCEEDED(hr)) hr = di7->Initialize(inst, 0x0700);
        } else {
            hr = DirectInputCreateEx(inst, 0x0700, IID_IDirectInput7A, reinterpret_cast<void**>(&di7), nullptr);
        }
        if (SUCCEEDED(hr)) hr = di7->CreateDeviceEx(GUID_SysMouse, IID_IDirectInputDevice7A, reinterpret_cast<void**>(&dev), nullptr);
        di = di7;
    } else {
        IDirectInput8A* di8 = nullptr;
        if (com) {
            hr = CoCreateInstance(CLSID_DirectInput8, nullptr, CLSCTX_INPROC_SERVER, IID_IDirectInput8A, reinterpret_cast<void**>(&di8));
            if (SUCCEEDED(hr)) hr = di8->Initialize(inst, 0x0800);
        } else {
            hr = DirectInput8Create(inst, 0x0800, IID_IDirectInput8A, reinterpret_cast<void**>(&di8), nullptr);
        }
        if (SUCCEEDED(hr)) hr = di8->CreateDevice(GUID_SysMouse, &dev, nullptr);
        di = di8;
    }
    if (strstr(cmd, "list") && di) {
        RunList(di, seven, strstr(cmd, "km") != nullptr);
        CloseResults(g_out, g_fail);
        if (dev) dev->Release();
        di->Release();
        if (dd) dd->Release();
        DestroyWindow(hwnd);
        return 0;
    }
    const DWORD entry = seven ? 16 : sizeof(DIDEVICEOBJECTDATA);  // (DirectInput 8's are 20 bytes)
    if (FAILED(hr) || !dev) {
        fprintf(g_out, "%s no DirectInput %s mouse (0x%08lx)\n", autoRun ? "SKIP" : "    ", seven ? "7" : "8", hr);
        CloseResults(g_out, g_fail);
        return 1;
    }
    dev->SetDataFormat(&c_dfDIMouse);
    dev->SetCooperativeLevel(hwnd, DISCL_NONEXCLUSIVE | DISCL_FOREGROUND);
    DIPROPDWORD p = {};
    p.diph.dwSize = sizeof(p);
    p.diph.dwHeaderSize = sizeof(DIPROPHEADER);
    p.diph.dwHow = DIPH_DEVICE;
    p.dwData = room;
    dev->SetProperty(DIPROP_BUFFERSIZE, &p.diph);
    if (absolute) {
        p.dwData = DIPROPAXISMODE_ABS;
        dev->SetProperty(DIPROP_AXISMODE, &p.diph);
    }
    SetForegroundWindow(hwnd);
    Pump();
    dev->Acquire();
    DWORD flush = INFINITE;
    dev->GetDeviceData(entry, nullptr, &flush, 0);
    DIMOUSESTATE origin = {};  // (absolute: X counts from where it was)
    if (absolute) dev->GetDeviceState(sizeof(origin), &origin);

    fprintf(g_out, "DirectInput %s%s, a buffer of %lu entries read once a frame at 60 frames a second%s\n", seven ? "7" : "8",
            com ? " made through COM" : "", room, autoRun ? "; 3000 moves of a pixel sent in 3 seconds" : "; 10 seconds of the mouse");
    if (autoRun) {
        InterlockedExchange(&g_sending, 1);
        CloseHandle(CreateThread(nullptr, 0, Sender, nullptr, 0, nullptr));
    }
    timeBeginPeriod(1);
    const DWORD start = GetTickCount(), length = autoRun ? 4000 : 10000;
    DWORD second = 0, frames = 0;
    LONG entries = 0, dx = 0, dy = 0, overflows = 0, mostAFrame = 0;         // this second's
    LONG allEntries = 0, allX = 0, allOverflows = 0, allMost = 0, failed = 0;  // the run's
    LONG farthest = 0;  // (absolute: the largest X read)
    auto moved = [&](LONG x) {
        allX = absolute ? x - origin.lX : allX + x;
        if (allX > farthest) farthest = allX;
    };
    for (;;) {
        const DWORD now = GetTickCount() - start;
        if (now >= length && !g_sending) break;
        Pump();
        DWORD n = room;
        hr = dev->GetDeviceData(entry, reinterpret_cast<DIDEVICEOBJECTDATA*>(buf), &n, 0);
        if (FAILED(hr)) {  // (the window lost the foreground: taken again)
            failed++;
            dev->Acquire();
            n = 0;
        }
        if (hr == DI_BUFFEROVERFLOW) overflows++, allOverflows++;
        for (DWORD i = 0; i < n; i++) {
            DIDEVICEOBJECTDATA d;
            memcpy(&d, buf + size_t(i) * entry, 16);
            if (d.dwOfs == DIMOFS_X) dx += LONG(d.dwData), moved(LONG(d.dwData));
            else if (d.dwOfs == DIMOFS_Y) dy += LONG(d.dwData);
        }
        entries += LONG(n);
        allEntries += LONG(n);
        if (LONG(n) > mostAFrame) mostAFrame = LONG(n);
        if (LONG(n) > allMost) allMost = LONG(n);
        frames++;
        if (now / 1000 != second) {
            char line[160];
            snprintf(line, sizeof(line), "second %2lu: %3lu frames, %4ld entries (%2ld at most in a frame), x %+6ld y %+6ld, %ld overflows",
                     second + 1, frames, entries, mostAFrame, dx, dy, overflows);
            fprintf(g_out, "     %s\n", line);
            fflush(g_out);
            SetWindowTextA(hwnd, line);
            second = now / 1000;
            frames = 0;
            entries = dx = dy = overflows = mostAFrame = 0;
        }
        Sleep(16);  // (a frame)
    }
    if (frames)  // (the last second, which the loop ends in)
        fprintf(g_out, "     second %2lu: %3lu frames, %4ld entries (%2ld at most in a frame), x %+6ld y %+6ld, %ld overflows\n",
                second + 1, frames, entries, mostAFrame, dx, dy, overflows);
    timeEndPeriod(1);
    // What is still in the buffer after the last frame counts as read (auto: nothing may be lost).
    for (int i = 0; i < 20; i++) {
        DWORD n = room;
        hr = dev->GetDeviceData(entry, reinterpret_cast<DIDEVICEOBJECTDATA*>(buf), &n, 0);
        if (FAILED(hr) || !n) break;
        if (hr == DI_BUFFEROVERFLOW) allOverflows++;
        for (DWORD k = 0; k < n; k++) {
            DIDEVICEOBJECTDATA d;
            memcpy(&d, buf + size_t(k) * entry, 16);
            if (d.dwOfs == DIMOFS_X) moved(LONG(d.dwData));
        }
        allEntries += LONG(n);
    }
    if (autoRun) {
        const LONG sent = g_sent;
        if (!sent || (!allEntries && !allOverflows))
            fprintf(g_out, "SKIP the moves sent didn't reach DirectInput (%ld sent, %ld entries, %ld reads failed)\n", sent, allEntries, failed);
        else if (absolute)
            CHECK(allX * 10 >= sent * 9 && farthest <= sent + 100, "DirectInput %s, absolute axes: %ld pixels sent, X %ld further in the end, "
                  "%ld at most", seven ? "7" : "8", sent, allX, farthest);
        else  // (not CHECK: with a big buffer nothing is checked, only told)
            fprintf(g_out, "%s DirectInput %s%s: %ld pixels sent at 1000 a second, %ld read back in %ld entries (%ld at most in a frame), "
                         "%ld overflows\n",
                    room > 16 ? "    " : allX * 10 >= sent * 9 && allOverflows == 0 && allMost <= 4 ? "PASS" : "FAIL", seven ? "7" : "8",
                    com ? " made through COM" : "", sent, allX, allEntries, allMost, allOverflows);
    } else {
        fprintf(g_out, "     in all: %ld entries (%ld at most in a frame), %ld overflows\n", allEntries, allMost, allOverflows);
    }
    CloseResults(g_out, g_fail);
    dev->Unacquire();
    dev->Release();
    di->Release();
    if (dd) dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
