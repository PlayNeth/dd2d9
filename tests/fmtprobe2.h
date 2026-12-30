// fmtprobe's second part: what its files share (fmtprobe2.cpp has the helpers, the first
// sections and the list of them all).
#pragma once
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <d3d.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>

#include "fmtprobe.h"

extern FILE* g_out;
extern const char* g_path;
extern CreateExFn g_createEx;
extern char g_messages[256][96];
extern int g_messageCount;
extern bool g_logMessages;
#define P(...) fprintf(g_out, __VA_ARGS__)

struct Rgb {
    const char* name;
    DWORD bits, r, g, b, a;
};
static const Rgb kX888 = {"8-8-8 in 32 bits", 32, 0xFF0000, 0xFF00, 0xFF, 0};
static const Rgb k565 = {"5-6-5", 16, 0xF800, 0x07E0, 0x001F, 0};

// Up to 64 pixel values; Count(n): 1 to n; Zero(n): n zeros.
struct Pixels {
    DWORD v[64];
    int n;
};

template <class T> static ULONG Refs(T* p) {
    if (!p) return 0;
    p->AddRef();
    return p->Release();
}

void Hex(const char* what, const void* p, size_t bytes);
void GuidText(const GUID* g, char* out, size_t n);
IDirectDraw7* NewDD7(GUID* which = nullptr);
void SetFormat(DDPIXELFORMAT* pf, const Rgb& f);
IDirectDrawSurface7* Make(IDirectDraw7* dd, DWORD caps, int w, int h, const Rgb* f = nullptr, HRESULT* hrOut = nullptr, DWORD caps2 = 0);
Pixels Count(int n);
Pixels Zero(int n);
void Put(IDirectDrawSurface7* s, const Pixels& p, int w);
const char* Row(IDirectDrawSurface7* s, int w, int h);
HRESULT CALLBACK DeviceCb7(char* description, char* name, D3DDEVICEDESC7* d, void*);
HRESULT CALLBACK ZCb(DDPIXELFORMAT* f, void*);
void Entries(const char* what, IDirectDrawPalette* pal);
void FillEntries(PALETTEENTRY* e);
LRESULT CALLBACK ProbeProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
RECT WindowRect(HWND hwnd);
void Pump(int ms);
void Exclusive(IDirectDraw7* dd);
void States(IDirectDraw7* dd7);
void BadArguments();
void EmulationOnly();
void MoreBlits(IDirectDraw7* dd);
void ExpectedMode();
void MoreSurfaces(IDirectDraw7* dd7, IDirectDraw* dd1);
void StencilZCreation(IDirectDraw7* dd);
void StencilZDevice(IDirectDraw7* dd, const char* name, const GUID& guid, bool hardware);
void DepthWords(IDirectDraw7* dd, const char* name, const GUID& guid, bool hardware);
void LargeSurfaces(IDirectDraw7* dd);
void KeyRanges(IDirectDraw7* dd);
void OverlayMore(IDirectDraw7* dd);
void VideoPorts(IDirectDraw7* dd7, IDirectDraw* dd1);
void SharedZMasks(IDirectDraw7* dd);
void DeviceWindowMouse(IDirectDraw7* dd);
void OwnDc(IDirectDraw7* dd);
void Activation(IDirectDraw7* dd);
void YuvFills(IDirectDraw7* dd);
void Calibrator();
void CalibratorRegistered();
void PrintScreenCopy();
void WindowedPictures(IDirectDraw7* dd);
void ScreenPalette();
void PaletteFlags();
void DrawnColours(IDirectDraw7* dd);
void DrawnPixels(IDirectDraw7* dd);
void OldLights();
void ExecuteBuffers();
void Extents();
int SectionIndex(void (*run)());
