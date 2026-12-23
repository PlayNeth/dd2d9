// Minimal Win32 stub header for compiling dd2d9's pure CPU pixel/blit/FourCC code natively on Linux
// under AddressSanitizer + UndefinedBehaviorSanitizer.
#pragma once
#include <cstdint>
#include <cstddef>

using BYTE = uint8_t;
using WORD = uint16_t;
using DWORD = uint32_t;
using LONG = int32_t;
using ULONG = uint32_t;
using UINT = unsigned int;
using BOOL = int;
using HRESULT = int32_t;
using ULONG_PTR = uintptr_t;
using HANDLE = void*;
using HWND = void*;
using HDC = void*;
using HRGN = void*;
using HMODULE = void*;
using DWORD_PTR = uintptr_t;
struct IMAGE_NT_HEADERS;
using FARPROC = void (*)();
inline FARPROC GetProcAddress(HMODULE, const char*) { return nullptr; }
using HBITMAP = void*;

#ifndef TRUE
#define TRUE 1
#endif
#ifndef FALSE
#define FALSE 0
#endif
#ifndef FAILED
#define FAILED(hr) (((HRESULT)(hr)) < 0)
#endif
#ifndef MAKEFOURCC
#define MAKEFOURCC(a, b, c, d) \
    ((DWORD)(BYTE)(a) | ((DWORD)(BYTE)(b) << 8) | ((DWORD)(BYTE)(c) << 16) | ((DWORD)(BYTE)(d) << 24))
#endif

struct GUID { DWORD Data1; WORD Data2; WORD Data3; BYTE Data4[8]; };
using REFIID = const GUID&;
struct POINT { LONG x, y; };
struct SIZE { LONG cx, cy; };
struct RECT { LONG left, top, right, bottom; };
struct PALETTEENTRY { BYTE peRed, peGreen, peBlue, peFlags; };
struct CRITICAL_SECTION { LONG RecursionCount; HANDLE OwningThread; };
struct _TEB;

inline void EnterCriticalSection(CRITICAL_SECTION*) {}
inline void LeaveCriticalSection(CRITICAL_SECTION*) {}
inline BOOL TryEnterCriticalSection(CRITICAL_SECTION*) { return TRUE; }
inline DWORD GetCurrentThreadId() { return 1; }

inline BOOL IntersectRect(RECT* out, const RECT* a, const RECT* b) {
    LONG l = a->left > b->left ? a->left : b->left;
    LONG t = a->top > b->top ? a->top : b->top;
    LONG r = a->right < b->right ? a->right : b->right;
    LONG bt = a->bottom < b->bottom ? a->bottom : b->bottom;
    if (l >= r || t >= bt) {
        if (out) *out = {0, 0, 0, 0};
        return FALSE;
    }
    if (out) *out = {l, t, r, bt};
    return TRUE;
}
