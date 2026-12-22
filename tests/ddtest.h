// ddtest: what its files share (ddtest.cpp has the window, the helpers and WinMain).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <mmsystem.h>
#include <digitalv.h>
#include <vfw.h>
#include <d3d.h>
#define DIRECTINPUT_VERSION 0x0700
#include <dinput.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

extern "C" {
extern volatile LONG g_badTicks;
void CALLBACK BadTimeProc(UINT, UINT, DWORD_PTR, DWORD_PTR, DWORD_PTR);
}

extern FILE* g_out;
extern int g_fail;
extern int g_userMsgs, g_screensaverMsgs;
extern LPARAM g_lastMouseMove;
extern LPARAM g_lastSize;
extern RECT g_lastPaint;
extern int g_keepW, g_keepH;
extern RECT g_sizeClient;
extern int g_sizeScreenW;
extern int g_activateTrue;
extern bool g_activeSeen;
extern LONG g_styleChanges;
extern int g_mouseMsgs;
extern int g_appMsgs;
extern WPARAM g_appWp;
extern LPARAM g_appLp;
extern int g_powerAt;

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

// What ReadMouseMoves read (ddtest.cpp).
struct MouseRead {
    HRESULT hr = E_FAIL;
    int entries = 0;  // X moves read
    LONG x = 0;       // their distance
};

struct EnumEntry {
    bool hasGuid;
    GUID guid;
    char name[64];
    HMONITOR monitor;
};

LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l);
void* RealExport(HMODULE m, const char* name);
HWND MakeWindow(DWORD style, int w, int h);
void Pump();
DWORD RunChild(const char* mode);
int RunHookedModules();
DWORD WINAPI EndLogIdle(void*);
int RunEndLogChild(bool terminate);
int RunEndLog();
MouseRead ReadMouseMoves(HWND hwnd);
HRESULT ReadMouseMoves8(HWND hwnd, int* entries, LONG* x);  // (ddtest_input8.cpp)
int Awareness();
int RunSettingsChild();
int RunSettings();
void BringBack(HWND h);
IDirectDrawSurface7* MakeSurface(IDirectDraw7* dd, int w, int h, DWORD bpp, DWORD r, DWORD g, DWORD b);
IDirectDrawSurface7* Make32(IDirectDraw7* dd, int w, int h);
void Put32(IDirectDrawSurface7* s, const DWORD* px, int n);
bool Expect32(IDirectDrawSurface7* s, const DWORD* px, int n, const char* what);
HRESULT WINAPI CountModes(LPDDSURFACEDESC2, LPVOID ctx);
BOOL WINAPI CollectDevice(GUID* guid, LPSTR, LPSTR name, LPVOID ctx, HMONITOR monitor);
DWORD WINAPI SeesProcessors(void* seen);
DWORD WINAPI WaitsForEver(void* h);
bool MinimizesOnFocusLoss();  // (ddtest_surfaces.cpp)

// Waits until `shown()`, a reading of the screen, holds, or `ms` have passed: what dd2d9 shows
// gets there a frame or two after the call, in a time that varies with the machine and the X
// server. The check that follows reads again and reports.
template <typename F>
static void WaitShown(F shown, int ms = 2000) {
    for (int t = 0; t < ms && !shown(); t += 50) {
        Pump();
        Sleep(50);
    }
}

// The runs (WinMain picks them by the command line).
int RunUnit();
int RunPattern(int modeW, int modeH);
int RunFullscreen8(int modeW, int modeH);
int RunWindowed();
int RunExecute();
int RunTargetGone();
int RunLargeTarget();
int RunMesh();
int RunTexOps();
int RunGpu2d();
int RunModes(const char* cmd);
int RunScale(const char* cmd);
int RunPalTarget();
int RunDrawnPrimary(DWORD bpp);
int RunComputeSphereVisibility();
int RunFormats();
int RunDesktop8();
int RunYuvSurfaces();
int RunOwnDc();
int RunKeyRanges();
int RunLifetime();
int RunCoopModes();
int RunFuzz();
int RunMouse();
int RunOverlayWindowed();
int RunColorControls();
int RunOverlayBob();
int RunVideoPorts();
int RunOverlayRanges();
int RunOverlayAlpha();
int RunDeviceWindow();
int RunGamma();
int RunCalibrator();
int RunPrintScreen();
int RunScreenPalette();
int RunActivation();
int RunLeave(bool after);
int RunNoWindowChanges();
int RunAudit(bool borderless);
int RunOverlay();
int RunMeasured();
