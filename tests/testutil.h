// What the test programs share: the results file and its PASS and FAIL lines (tools/runtests.sh
// counts them by their first word), the message loop, the window. Header only, as each program
// is built from its own files. testutil_dd.h adds DirectDraw's part.
//
// fmtprobe keeps its own: it is built without SSE for machines of the time, and its Pump and
// SetFormat take other things (how long to wait; the masks of a format).
#pragma once
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

inline FILE* g_out;  // the results file
inline int g_fail;   // checks failed so far

// A check: its line, PASS or FAIL and what was checked, in the file at once (a program that
// dies later leaves what it had found). The condition is read once, before the message's
// arguments are.
#define CHECK(cond, ...)                                    \
    do {                                                    \
        if (cond) {                                         \
            fprintf(g_out, "PASS ");                        \
        } else {                                            \
            fprintf(g_out, "FAIL ");                        \
            g_fail++;                                       \
        }                                                   \
        fprintf(g_out, __VA_ARGS__);                        \
        fputc('\n', g_out);                                 \
        fflush(g_out);                                      \
    } while (0)

// The results file `name`, beside the program (null if it can't be opened).
inline FILE* OpenResults(const char* name, const char* mode) {
    char path[MAX_PATH];
    GetModuleFileNameA(nullptr, path, MAX_PATH);
    strcpy(strrchr(path, '\\') + 1, name);
    return fopen(path, mode);
}

// The results' last line, which tools/runtests.sh looks for: without it the program stopped early.
inline void CloseResults(FILE* f, int fails) {
    fprintf(f, "== %d failure(s)\n", fails);
    fclose(f);
}

inline void Pump() {
    MSG msg;
    while (PeekMessageA(&msg, nullptr, 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
}

// Window procedures: one that does nothing of its own, and one that ends the message loop
// with its window.
inline LRESULT CALLBACK PlainWndProc(HWND h, UINT m, WPARAM w, LPARAM l) { return DefWindowProcA(h, m, w, l); }
inline LRESULT CALLBACK QuitWndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) PostQuitMessage(0);
    return DefWindowProcA(h, m, w, l);
}

// A window of the class `name` (registered by the first call for it). `cursor`: the class's,
// none if null.
inline HWND CreateTestWindow(const char* name, const char* title, WNDPROC proc, HCURSOR cursor, DWORD style, int x, int y, int w,
                             int h) {
    WNDCLASSA wc = {};
    wc.lpfnWndProc = proc;
    wc.hInstance = GetModuleHandleA(nullptr);
    wc.lpszClassName = name;
    wc.hCursor = cursor;
    RegisterClassA(&wc);
    return CreateWindowExA(0, name, title, style, x, y, w, h, nullptr, nullptr, wc.hInstance, nullptr);
}

// Seconds, by the performance counter.
inline double Now() {
    static const LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }();
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return double(c.QuadPart) / double(f.QuadPart);
}

// Whether two colours (0xRRGGBB) are alike, no channel more than `tolerance` apart.
inline bool NearRgb(DWORD a, DWORD b, int tolerance) {
    for (int sh = 0; sh < 24; sh += 8)
        if (abs(int((a >> sh) & 0xFF) - int((b >> sh) & 0xFF)) > tolerance) return false;
    return true;
}
