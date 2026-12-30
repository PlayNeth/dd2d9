// dfshim.dll: a Direct3D 9 without INTZ but with AMD's DF24 and DF16 depth textures, as older
// Radeons and Intel's GPUs have them, to run dd2d9's path for those (Wine's Direct3D has INTZ
// alone). Copied as d3d9.dll beside the program, with d3d9=game in dd2d9.ini (and Wine's
// d3d9=n,b), it loads the system's d3d9.dll and stands before its objects: INTZ and RESZ aren't
// there, and a DF24 or DF16 depth texture is made as INTZ. It writes a line to dfshim.txt
// beside it as it is loaded, and at the end the depth textures it made.
//
// The DFSHIM environment variable makes it other GPUs, for dd2d9's other paths (words
// separated by commas): "nodepth", no DF24 or DF16 either (no Z buffer DirectDraw can read
// back); "nops", no pixel shaders (the caps say version 0.0 and CreatePixelShader fails);
// "clip", a Direct3D 9 that clips transformed vertices' depth to 0 to 1 whatever
// D3DRS_CLIPPING says, as DXVK does on most Vulkan drivers (Wine's own Direct3D, and DXVK on
// Mesa's lavapipe, clamp it): a draw of transformed vertices (POSITIONT) with a depth outside
// that range isn't drawn at all here, a cruder cut than the GPU's that no check can miss.
// dfshim.txt says how many; "noex", a 9Ex that makes no device (d3d9ex=on goes on with Direct3D
// 9); "fifo", presents that queue for the refresh (60 a second, one
// waiting its turn at most) whatever the interval asked for, as DXVK's do on a display whose
// Vulkan driver has no immediate mode.
//
// It also loses devices, as Windows does at a mode change or Alt+Tab and Wine never does:
// DfshimLose(1) makes every device lost (TestCooperativeLevel and Present answer
// D3DERR_DEVICELOST), DfshimLose(2) makes them ready for a reset (D3DERR_DEVICENOTRESET)
// until Reset, and Reset is refused with D3DERR_INVALIDCALL on any thread but the one that
// made the device, as Windows refuses it. A 9Ex device (d3d9ex=on) isn't lost so on Windows:
// either call has it hung (Present answers D3DERR_DEVICEHUNG, the rest goes on) until it is
// made anew. DfshimGone(1) takes the adapter away, as a driver that restarts does: no Direct3D 9
// object makes a device, and one made before DfshimGone(0) brings it back never will again.
// DfshimCounts gives what happened since the last DfshimLose(0): tests/losstest.cpp.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <d3d9.h>

#include <cstdio>
#include <cstring>

namespace {
char g_dir[MAX_PATH];
LONG g_made24, g_made16;

constexpr D3DFORMAT kIntz = D3DFORMAT(MAKEFOURCC('I', 'N', 'T', 'Z'));
constexpr D3DFORMAT kResz = D3DFORMAT(MAKEFOURCC('R', 'E', 'S', 'Z'));
constexpr D3DFORMAT kDf24 = D3DFORMAT(MAKEFOURCC('D', 'F', '2', '4'));
constexpr D3DFORMAT kDf16 = D3DFORMAT(MAKEFOURCC('D', 'F', '1', '6'));
// The methods' places in the vtables: IDirect3D9's CheckDeviceFormat and CreateDevice,
// IDirect3D9Ex's CreateDeviceEx, IDirect3DDevice9's CreateTexture.
constexpr int kCheckDeviceFormat = 10, kGetDeviceCaps = 14, kCreateDevice = 16, kCreateDeviceEx = 20, kCreateTexture = 23;
constexpr int kGetDirect3D = 6, kDeviceGetDeviceCaps = 7, kClear = 43, kCreateVertexShader = 91, kCreatePixelShader = 106;
constexpr int kDrawPrimitiveUP = 83, kDrawIndexedPrimitiveUP = 84, kSetVertexDeclaration = 87;
constexpr int kTestCooperativeLevel = 3, kCreateAdditionalSwapChain = 13, kReset = 16, kPresent = 17;
constexpr int kSwapChainPresent = 3;
bool g_noDepth, g_noShaders, g_clip, g_fifo, g_noEx;  // DFSHIM

using CheckFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT);
using CreateDeviceFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                        IDirect3DDevice9**);
using CreateDeviceExFn = HRESULT(WINAPI*)(IDirect3D9Ex*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*, D3DDISPLAYMODEEX*,
                                          IDirect3DDevice9Ex**);
using CreateTextureFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                         IDirect3DTexture9**, HANDLE*);
using CapsFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, D3DCAPS9*);
using DeviceCapsFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DCAPS9*);
using CreateVsFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const DWORD*, IDirect3DVertexShader9**);
using ClearFn = HRESULT(WINAPI*)(IDirect3DDevice9*, DWORD, const D3DRECT*, DWORD, D3DCOLOR, float, DWORD);

CRITICAL_SECTION g_cs;

// Direct3D 9's objects are given out as these, which stand before them: each has a method table
// of its own, whose methods are the ones here, or pass the call on to the object. Nothing of
// the object itself is changed. Patching the table all objects of a class share failed on
// Windows (others patch it too, each time an object is made, and took ours for the real
// method: the two called each other until the stack ran out), and so did giving the object
// another table (Windows' Direct3D 9 then crashed).
struct Proxy {
    void** vtbl;
    void* real;
    Proxy* owner;  // a device's Direct3D 9 object; a swap chain's device
};
constexpr int kObjectSlots = 22, kDeviceSlots = 134, kSwapChainSlots = 13;  // (the 9Ex interfaces')

template <typename T>
T* RealOf(T* proxy) {
    return static_cast<T*>(reinterpret_cast<Proxy*>(proxy)->real);
}
// The object's own method, called with RealOf the proxy.
template <typename Fn>
Fn Real(void* proxy, int slot) {
    return reinterpret_cast<Fn>((*static_cast<void***>(RealOf(proxy)))[slot]);
}

// Code that calls the object's method `slot` in place of the proxy's, made once for all of them.
void* Forward(int slot) {
    static BYTE* const code = [] {
        BYTE* const m = static_cast<BYTE*>(VirtualAlloc(nullptr, kDeviceSlots * 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
        for (int i = 0; m && i < kDeviceSlots; i++) {
            const BYTE op[] = {0x8B, 0x44, 0x24, 0x04,   // mov eax, [esp+4]  (the proxy)
                               0x8B, 0x40, 0x04,         // mov eax, [eax+4]  (real)
                               0x89, 0x44, 0x24, 0x04,   // mov [esp+4], eax
                               0x8B, 0x00,               // mov eax, [eax]
                               0xFF, 0xA0};              // jmp [eax + slot * 4]
            const DWORD at = DWORD(i) * 4;
            memcpy(m + i * 32, op, sizeof(op));
            memcpy(m + i * 32 + sizeof(op), &at, 4);
        }
        return m;
    }();
    return code + slot * 32;
}

struct Method {
    int slot;
    void* fn;
};
template <typename Fn>
Method Ours(int slot, Fn* fn) {
    return {slot, reinterpret_cast<void*>(fn)};
}

void Forget(IUnknown* o);  // (a device let go: below)
HRESULT WINAPI ProxyQueryInterface(IUnknown* o, REFIID iid, void** out) {
    const HRESULT hr = Real<HRESULT(WINAPI*)(void*, REFIID, void**)>(o, 0)(RealOf(o), iid, out);
    if (SUCCEEDED(hr) && out && *out == RealOf(o)) *out = o;
    return hr;
}
ULONG WINAPI ProxyRelease(IUnknown* o) {
    const ULONG left = Real<ULONG(WINAPI*)(void*)>(o, 2)(RealOf(o));
    if (!left) {
        Forget(o);
        delete[] reinterpret_cast<Proxy*>(o)->vtbl;
        delete reinterpret_cast<Proxy*>(o);
    }
    return left;
}

// *object replaced by a proxy of it, with these methods of ours.
template <typename T, size_t N>
void Stand(T** object, int slots, void* owner, const Method (&methods)[N]) {
    void** const vtbl = new void*[size_t(slots)];
    for (int i = 0; i < slots; i++) vtbl[i] = Forward(i);
    vtbl[0] = reinterpret_cast<void*>(ProxyQueryInterface);
    vtbl[2] = reinterpret_cast<void*>(ProxyRelease);
    for (const Method& m : methods)
        if (m.fn) vtbl[m.slot] = m.fn;
    *object = reinterpret_cast<T*>(new Proxy{vtbl, *object, static_cast<Proxy*>(owner)});
}

void NoShaders(D3DCAPS9* caps) {
    caps->PixelShaderVersion = D3DPS_VERSION(0, 0);
    caps->PixelShader1xMaxValue = 0;
}

HRESULT WINAPI GetDeviceCaps(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, D3DCAPS9* caps) {
    const HRESULT hr = Real<CapsFn>(d, kGetDeviceCaps)(RealOf(d), adapter, type, caps);
    if (SUCCEEDED(hr) && caps) NoShaders(caps);
    return hr;
}

HRESULT WINAPI DeviceGetDeviceCaps(IDirect3DDevice9* d, D3DCAPS9* caps) {
    const HRESULT hr = Real<DeviceCapsFn>(d, kDeviceGetDeviceCaps)(RealOf(d), caps);
    if (SUCCEEDED(hr) && caps) NoShaders(caps);
    return hr;
}

HRESULT WINAPI CreatePixelShader(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9** out) {
    if (out) *out = nullptr;
    return D3DERR_INVALIDCALL;
}

HRESULT WINAPI CheckDeviceFormat(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, D3DFORMAT display, DWORD usage,
                                 D3DRESOURCETYPE rtype, D3DFORMAT f) {
    if (f == kIntz || f == kResz) return D3DERR_NOTAVAILABLE;
    if (f == kDf24 || f == kDf16) {
        if (g_noDepth || !(usage & D3DUSAGE_DEPTHSTENCIL) || rtype != D3DRTYPE_TEXTURE) return D3DERR_NOTAVAILABLE;
        f = kIntz;
    }
    return Real<CheckFn>(d, kCheckDeviceFormat)(RealOf(d), adapter, type, display, usage, rtype, f);
}

HRESULT WINAPI CreateTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool,
                             IDirect3DTexture9** out, HANDLE* shared) {
    if (f == kIntz) return D3DERR_INVALIDCALL;
    if (f == kDf24 || f == kDf16) {
        if (g_noDepth || !(usage & D3DUSAGE_DEPTHSTENCIL)) return D3DERR_INVALIDCALL;
        InterlockedIncrement(f == kDf24 ? &g_made24 : &g_made16);
        f = kIntz;
    }
    return Real<CreateTextureFn>(d, kCreateTexture)(RealOf(d), w, h, levels, usage, f, pool, out, shared);
}

// A DF24 or DF16 Z buffer has no stencil, and dd2d9 clears its depth alone. INTZ, which stands in
// for it here, has one: cleared with it, as a real one would be all there is of it.
HRESULT WINAPI Clear(IDirect3DDevice9* d, DWORD n, const D3DRECT* rects, DWORD flags, D3DCOLOR color, float z, DWORD stencil) {
    IDirect3DSurface9* depth = nullptr;
    if ((flags & (D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL)) == D3DCLEAR_ZBUFFER && SUCCEEDED(d->GetDepthStencilSurface(&depth)) && depth) {
        D3DSURFACE_DESC desc;
        if (SUCCEEDED(depth->GetDesc(&desc)) && desc.Format == kIntz) flags |= D3DCLEAR_STENCIL, stencil = 0;
        depth->Release();
    }
    return Real<ClearFn>(d, kClear)(RealOf(d), n, rects, flags, color, z, stencil);
}

// Windows' Direct3D 9 checks a vertex shader as it is made, and refuses one that breaks vs_2_0's
// rules; Wine's and DXVK take it. The rules dd2d9's shaders could break (what is wrong, or null):
// no modifier on a result (_sat), 256 instruction slots, 16 static flow instructions (if, loop), one constant and one input register
// read by an instruction, nothing read from a temporary register before it is written.
const char* Vs20Wrong(const DWORD* t) {
    if (*t++ != D3DVS_VERSION(2, 0)) return nullptr;
    DWORD written[12] = {}, slots = 0, flows = 0;
    for (; (*t & D3DSI_OPCODE_MASK) != D3DSIO_END; t += 1 + ((*t >> 24) & 0xF)) {
        const DWORD op = *t & D3DSI_OPCODE_MASK, n = (*t >> 24) & 0xF;
        if (op == D3DSIO_DEF || op == D3DSIO_DCL || op == D3DSIO_COMMENT) {
            if (op == D3DSIO_COMMENT) t += *t >> 16;  // (its length is there, not in bits 24 to 27)
            continue;
        }
        const bool flow = op == D3DSIO_IF || op == D3DSIO_LOOP || op == D3DSIO_ENDIF || op == D3DSIO_ENDLOOP;
        slots += op == D3DSIO_IF || op == D3DSIO_LOOP || op == D3DSIO_POW ? 3 : op == D3DSIO_ENDLOOP ? 2 : 1;
        flows += op == D3DSIO_IF || op == D3DSIO_LOOP;
        if (flow) continue;
        const DWORD dst = t[1], mask = (dst >> 16) & 0xF;
        if (dst & D3DSP_DSTMOD_MASK) return "a modifier on a result (_sat)";
        DWORD constant = ~0u, input = ~0u;
        const DWORD read = op == D3DSIO_DP3 ? 7 : op == D3DSIO_DP4 ? 15 : mask;
        for (DWORD i = 2; i <= n; i++) {
            const DWORD src = t[i], reg = src & D3DSP_REGNUM_MASK;
            const DWORD type = ((src & D3DSP_REGTYPE_MASK) >> 28) | ((src & D3DSP_REGTYPE_MASK2) >> 8);
            if (type == D3DSPR_CONST) {
                const DWORD which = src & (D3DSP_REGNUM_MASK | D3DVS_ADDRESSMODE_MASK);
                if (constant != ~0u && constant != which) return "two constant registers read by one instruction";
                constant = which;
            } else if (type == D3DSPR_INPUT) {
                if (input != ~0u && input != reg) return "two input registers read by one instruction";
                input = reg;
            } else if (type == D3DSPR_TEMP) {
                if (reg >= 12) return "a temporary register past r11";
                for (DWORD c = 0; c < 4; c++)
                    if ((read & (1u << c)) && !(written[reg] & (1u << ((src >> (16 + 2 * c)) & 3)))) return "a temporary register read before it is written";
            }
            if (src & D3DVS_ADDRMODE_RELATIVE) i++;  // (the address register's own word)
        }
        const DWORD type = ((dst & D3DSP_REGTYPE_MASK) >> 28) | ((dst & D3DSP_REGTYPE_MASK2) >> 8);
        if (type == D3DSPR_TEMP) {
            if ((dst & D3DSP_REGNUM_MASK) >= 12) return "a temporary register past r11";
            written[dst & D3DSP_REGNUM_MASK] |= mask;
        }
    }
    return slots > 256 ? "more than 256 instruction slots" : flows > 16 ? "more than 16 static flow instructions" : nullptr;
}
HRESULT WINAPI CreateVertexShader(IDirect3DDevice9* d, const DWORD* code, IDirect3DVertexShader9** out) {
    if (const char* wrong = Vs20Wrong(code)) {
        char path[MAX_PATH + 16];
        snprintf(path, sizeof(path), "%sdfshim.txt", g_dir);
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "FAIL a vertex shader Windows would refuse: %s\n", wrong);
            fclose(f);
        }
        if (out) *out = nullptr;
        return D3DERR_INVALIDCALL;
    }
    return Real<CreateVsFn>(d, kCreateVertexShader)(RealOf(d), code, out);
}

// ---- lost devices (see the top). The devices alive, each with the thread that made it and
// where it stands: 0 working, 1 lost, 2 to be reset.
struct Device {
    IDirect3DDevice9* dev;
    DWORD thread;
    int state;
    bool ex;
};
Device g_devices[8];
struct Counts {  // (DfshimCounts' answer, as tests/losstest.cpp declares it)
    LONG devicesMade, resets, resetsRefused, resetsFailed;
    LONG waitMs;  // from the first "to be reset" answer to the Reset or the next CreateDevice (-1: neither yet)
    LONG devicesRefused;  // devices not made for the adapter gone (DfshimGone)
    LONG devicesEx;       // of devicesMade, the 9Ex ones
} g_counts;
DWORD g_askedAt;  // (that first answer; 0: none since DfshimLose(2))

using TestFn = HRESULT(WINAPI*)(IDirect3DDevice9*);
using ResetFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*);
using PresentFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using CreateSwapFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
using SwapPresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);

Device* Find(IDirect3DDevice9* d) {  // (g_cs held)
    for (Device& e : g_devices)
        if (e.dev == d) return &e;
    return nullptr;
}

void Waited() {  // (g_cs held) the answer to "to be reset" has come: a Reset, or a new device
    if (g_askedAt && g_counts.waitMs < 0) g_counts.waitMs = LONG(GetTickCount() - g_askedAt);
}

int StateOf(IDirect3DDevice9* d) {
    EnterCriticalSection(&g_cs);
    Device* e = Find(d);
    const int state = e ? e->state : 0;
    if (state == 2 && !g_askedAt) g_askedAt = GetTickCount() | 1;
    LeaveCriticalSection(&g_cs);
    return state;
}

bool IsEx(IDirect3DDevice9* d) {
    EnterCriticalSection(&g_cs);
    const Device* e = Find(d);
    const bool ex = e && e->ex;
    LeaveCriticalSection(&g_cs);
    return ex;
}

// What Present answers on this device (S_OK: Direct3D 9's own answer).
HRESULT Presents(IDirect3DDevice9* d) { return !StateOf(d) ? S_OK : IsEx(d) ? D3DERR_DEVICEHUNG : D3DERR_DEVICELOST; }

HRESULT WINAPI TestCooperativeLevel(IDirect3DDevice9* d) {
    if (IsEx(d)) return Real<TestFn>(d, kTestCooperativeLevel)(RealOf(d));
    const int state = StateOf(d);
    return state == 1 ? D3DERR_DEVICELOST : state == 2 ? D3DERR_DEVICENOTRESET
                                                                                : Real<TestFn>(d, kTestCooperativeLevel)(RealOf(d));
}

HRESULT WINAPI Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp) {
    EnterCriticalSection(&g_cs);
    Device* e = Find(d);
    const bool wrongThread = e && e->thread != GetCurrentThreadId();
    if (wrongThread) InterlockedIncrement(&g_counts.resetsRefused);
    else Waited();
    LeaveCriticalSection(&g_cs);
    if (wrongThread) return D3DERR_INVALIDCALL;
    const HRESULT hr = Real<ResetFn>(d, kReset)(RealOf(d), pp);
    EnterCriticalSection(&g_cs);
    e = Find(d);
    if (SUCCEEDED(hr)) {
        g_counts.resets++;
        if (e) e->state = 0;
    } else {
        g_counts.resetsFailed++;
    }
    LeaveCriticalSection(&g_cs);
    return hr;
}

// fifo: each present takes the next refresh, and returns once only one is left waiting.
LONG g_queued, g_queuedUs;  // presents, and what they waited (DfshimQueued)
LONG g_missed;              // refreshes that had no new frame to show, between two presents (DfshimMissed)
void Queue() {
    if (!g_fifo) return;
    static LONGLONG next;  // (dd2d9 presents under its device lock: one at a time)
    LARGE_INTEGER now, freq;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&now);
    const LONGLONG period = freq.QuadPart / 60;
    if (!next) next = now.QuadPart;
    const LONGLONG late = now.QuadPart > next + period ? (now.QuadPart - next - 1) / period : 0;
    if (late) InterlockedExchangeAdd(&g_missed, LONG(late));
    next += period * (late + 1);
    const LONGLONG from = now.QuadPart;
    while (now.QuadPart < next - period) {
        Sleep(1);
        QueryPerformanceCounter(&now);
    }
    InterlockedIncrement(&g_queued);
    InterlockedExchangeAdd(&g_queuedUs, LONG((now.QuadPart - from) * 1000000 / freq.QuadPart));
}

HRESULT WINAPI Present(IDirect3DDevice9* d, const RECT* src, const RECT* dst, HWND h, const RGNDATA* dirty) {
    Queue();
    const HRESULT hr = Presents(d);
    return FAILED(hr) ? hr : Real<PresentFn>(d, kPresent)(RealOf(d), src, dst, h, dirty);
}

HRESULT WINAPI SwapPresent(IDirect3DSwapChain9* s, const RECT* src, const RECT* dst, HWND h, const RGNDATA* dirty, DWORD flags) {
    Queue();
    const HRESULT hr = Presents(reinterpret_cast<IDirect3DDevice9*>(reinterpret_cast<Proxy*>(s)->owner));
    return FAILED(hr) ? hr : Real<SwapPresentFn>(s, kSwapChainPresent)(RealOf(s), src, dst, h, dirty, flags);
}

void Forget(IUnknown* o) {
    EnterCriticalSection(&g_cs);
    if (Device* e = Find(reinterpret_cast<IDirect3DDevice9*>(o))) *e = Device{};
    LeaveCriticalSection(&g_cs);
}

HRESULT WINAPI DeviceGetDirect3D(IDirect3DDevice9* d, IDirect3D9** out) {
    if (!out) return D3DERR_INVALIDCALL;
    *out = reinterpret_cast<IDirect3D9*>(reinterpret_cast<Proxy*>(d)->owner);
    (*out)->AddRef();
    return D3D_OK;
}

// clip: where the vertex declaration set last has its POSITIONT (stream 0), or -1.
int g_positionT = -1;
LONG g_clipped;  // draws not drawn
using SetDeclFn = HRESULT(WINAPI*)(IDirect3DDevice9*, IDirect3DVertexDeclaration9*);
using DrawUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT,
                                         const void*, UINT);
HRESULT WINAPI SetVertexDeclaration(IDirect3DDevice9* d, IDirect3DVertexDeclaration9* decl) {
    g_positionT = -1;
    D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1];
    UINT n = MAXD3DDECLLENGTH + 1;
    if (decl && SUCCEEDED(decl->GetDeclaration(e, &n)))
        for (UINT i = 0; i < n && e[i].Stream != 0xFF; i++)
            if (e[i].Stream == 0 && e[i].Usage == D3DDECLUSAGE_POSITIONT) g_positionT = e[i].Offset;
    return Real<SetDeclFn>(d, kSetVertexDeclaration)(RealOf(d), decl);
}
UINT VertexCount(D3DPRIMITIVETYPE type, UINT prims) {
    switch (type) {
    case D3DPT_POINTLIST: return prims;
    case D3DPT_LINELIST: return prims * 2;
    case D3DPT_LINESTRIP: return prims + 1;
    case D3DPT_TRIANGLELIST: return prims * 3;
    default: return prims + 2;  // strips and fans
    }
}
// Whether a transformed vertex among these has a depth outside 0 to 1 (counted when so).
bool DepthOut(const void* verts, UINT first, UINT count, UINT stride) {
    if (g_positionT < 0 || !verts) return false;
    for (UINT i = first; i < first + count; i++) {
        float z;
        memcpy(&z, static_cast<const BYTE*>(verts) + size_t(i) * stride + g_positionT + 8, 4);
        if (!(z >= 0.0f && z <= 1.0f)) {
            InterlockedIncrement(&g_clipped);
            return true;
        }
    }
    return false;
}
HRESULT WINAPI DrawUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT prims, const void* verts, UINT stride) {
    if (DepthOut(verts, 0, VertexCount(type, prims), stride)) return D3D_OK;
    return Real<DrawUpFn>(d, kDrawPrimitiveUP)(RealOf(d), type, prims, verts, stride);
}
HRESULT WINAPI DrawIndexedUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices, UINT prims,
                             const void* indices, D3DFORMAT format, const void* verts, UINT stride) {
    if (DepthOut(verts, minIndex, vertices, stride)) return D3D_OK;
    return Real<DrawIndexedUpFn>(d, kDrawIndexedPrimitiveUP)(RealOf(d), type, minIndex, vertices, prims, indices, format, verts, stride);
}

HRESULT WINAPI CreateSwapChain(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp, IDirect3DSwapChain9** out) {
    const HRESULT hr = Real<CreateSwapFn>(d, kCreateAdditionalSwapChain)(RealOf(d), pp, out);
    if (SUCCEEDED(hr) && out && *out) Stand(out, kSwapChainSlots, d, {Ours(kSwapChainPresent, SwapPresent)});
    return hr;
}

// A device made: `made` its creation's result.
HRESULT NoteDevice(HRESULT made, void* d3d, IDirect3DDevice9** out, bool ex) {
    if (SUCCEEDED(made)) {
        Stand(out, kDeviceSlots, d3d,
              {Ours(kGetDirect3D, DeviceGetDirect3D),
              Ours(kTestCooperativeLevel, TestCooperativeLevel), Ours(kReset, Reset), Ours(kPresent, Present),
              Ours(kCreateAdditionalSwapChain, CreateSwapChain), Ours(kCreateTexture, CreateTexture),
              Ours(kClear, Clear), Ours(kCreateVertexShader, CreateVertexShader),
              Ours(kSetVertexDeclaration, g_clip ? SetVertexDeclaration : nullptr), Ours(kDrawPrimitiveUP, g_clip ? DrawUp : nullptr),
              Ours(kDrawIndexedPrimitiveUP, g_clip ? DrawIndexedUp : nullptr),
              Ours(kDeviceGetDeviceCaps, g_noShaders ? DeviceGetDeviceCaps : nullptr),
              Ours(kCreatePixelShader, g_noShaders ? CreatePixelShader : nullptr)});
        EnterCriticalSection(&g_cs);
        g_counts.devicesMade++;
        if (ex) g_counts.devicesEx++;
        for (Device& e : g_devices)
            if (!e.dev) {
                e = Device{*out, GetCurrentThreadId(), 0, ex};
                break;
            }
        LeaveCriticalSection(&g_cs);
    }
    return made;
}

// The adapter gone (DfshimGone): the last Direct3D 9 objects made (more than dd2d9 has at once),
// and whether they have seen it go.
struct Object {
    IDirect3D9* d3d;
    bool blind;
};
Object g_objects[16];
int g_nextObject;
bool g_gone;
void NoteObject(IDirect3D9* d) {
    EnterCriticalSection(&g_cs);
    for (Object& o : g_objects)
        if (o.d3d == d) o.d3d = nullptr;  // (one let go, its address used again)
    g_objects[g_nextObject++ % 16] = Object{d, g_gone};
    LeaveCriticalSection(&g_cs);
}

// A device is about to be made with `d`. false: the adapter is gone, for this object.
bool Making(IDirect3D9* d) {
    EnterCriticalSection(&g_cs);
    Waited();
    bool blind = false;
    for (const Object& o : g_objects) blind |= o.d3d == d && o.blind;
    if (blind) g_counts.devicesRefused++;
    LeaveCriticalSection(&g_cs);
    return !blind;
}

HRESULT WINAPI CreateDevice(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                            D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    if (!Making(d)) return D3DERR_NOTAVAILABLE;
    return NoteDevice(Real<CreateDeviceFn>(d, kCreateDevice)(RealOf(d), adapter, type, focus, flags, pp, out), d, out, false);
}

HRESULT WINAPI CreateDeviceEx(IDirect3D9Ex* d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                              D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** out) {
    if (g_noEx) return D3DERR_NOTAVAILABLE;
    if (!Making(d)) return D3DERR_NOTAVAILABLE;
    return NoteDevice(Real<CreateDeviceExFn>(d, kCreateDeviceEx)(RealOf(d), adapter, type, focus, flags, pp, mode, out), d,
                      reinterpret_cast<IDirect3DDevice9**>(out), true);
}
}  // namespace

// Where a crash was, for a test run on a machine elsewhere: the exception, and what on the stack
// lies in a module's code (dfshim.txt, the first two only).
static void Where(FILE* f, const void* p) {
    HMODULE m = nullptr;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCSTR>(p), &m))
        GetModuleFileNameA(m, name, sizeof(name));
    const char* const slash = strrchr(name, '\\');
    fprintf(f, " %s+0x%lx", slash ? slash + 1 : name, DWORD(reinterpret_cast<ULONG_PTR>(p) - reinterpret_cast<ULONG_PTR>(m)));
}
static LONG CALLBACK Crashed(EXCEPTION_POINTERS* e) {
    static LONG told;
    if (e->ExceptionRecord->ExceptionCode != EXCEPTION_ACCESS_VIOLATION || InterlockedIncrement(&told) > 2) return EXCEPTION_CONTINUE_SEARCH;
    char path[MAX_PATH + 16];
    snprintf(path, sizeof(path), "%sdfshim.txt", g_dir);
    if (FILE* f = fopen(path, "a")) {
        fprintf(f, "access violation at");
        Where(f, e->ExceptionRecord->ExceptionAddress);
        fprintf(f, " (%s 0x%lx); on the stack:", e->ExceptionRecord->ExceptionInformation[0] ? "writing" : "reading",
                DWORD(e->ExceptionRecord->ExceptionInformation[1]));
        const auto* sp = reinterpret_cast<void* const*>(e->ContextRecord->Esp);
        MEMORY_BASIC_INFORMATION mi;
        if (VirtualQuery(sp, &mi, sizeof(mi))) {
            const auto* const end = reinterpret_cast<void* const*>(static_cast<BYTE*>(mi.BaseAddress) + mi.RegionSize);
            for (int n = 0; sp < end && n < 24; sp++) {
                MEMORY_BASIC_INFORMATION at;
                if (!VirtualQuery(*sp, &at, sizeof(at)) || at.Type != MEM_IMAGE || !(at.Protect & (PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE))) continue;
                Where(f, *sp);
                n++;
            }
        }
        fprintf(f, "\n");
        fclose(f);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_cs);
        AddVectoredExceptionHandler(1, Crashed);
        g_counts.waitMs = -1;
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        if (char* slash = strrchr(g_dir, '\\')) slash[1] = 0;
        char mode[64] = "";
        GetEnvironmentVariableA("DFSHIM", mode, sizeof(mode));
        g_noDepth = strstr(mode, "nodepth") != nullptr;
        g_noShaders = strstr(mode, "nops") != nullptr;
        g_clip = strstr(mode, "clip") != nullptr;
        g_fifo = strstr(mode, "fifo") != nullptr;
        g_noEx = strstr(mode, "noex") != nullptr;
        // (Said at once that it is in use: the line at the end isn't written by a process
        // that ends inside another DLL's detach before this one's turn, as some do under
        // Wine with the game's threads on several processors.)
        char path[MAX_PATH + 16];
        snprintf(path, sizeof(path), "%sdfshim.txt", g_dir);
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "dfshim.dll loaded%s%s%s%s%s\n", g_noDepth ? " (nodepth)" : "", g_noShaders ? " (nops)" : "",
                    g_clip ? " (clip)" : "", g_fifo ? " (fifo)" : "", g_noEx ? " (noex)" : "");
            fclose(f);
        }
    } else if (reason == DLL_PROCESS_DETACH) {
        char path[MAX_PATH + 16];
        snprintf(path, sizeof(path), "%sdfshim.txt", g_dir);
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "depth textures made as INTZ: %ld DF24, %ld DF16%s%s\n", g_made24, g_made16,
                    g_noDepth ? " (nodepth)" : "", g_noShaders ? " (nops)" : "");
            if (g_fifo) fprintf(f, "refreshes that showed the frame before again: %ld (presents: %ld)\n", g_missed, g_queued);
            if (g_clip) fprintf(f, "draws not drawn for a transformed depth outside 0 to 1 (clip): %ld\n", g_clipped);
            fclose(f);
        }
    }
    return TRUE;
}

// stage 1: every device lost; 2: to be reset; 0: the counts start again (the devices stay as
// they are).
extern "C" __declspec(dllexport) void WINAPI DfshimLose(int stage) {
    EnterCriticalSection(&g_cs);
    if (stage == 0) {
        g_counts = Counts{};
        g_counts.waitMs = -1;
        g_askedAt = 0;
    } else {
        if (stage == 2) g_askedAt = 0, g_counts.waitMs = -1;
        for (Device& e : g_devices)
            if (e.dev) e.state = stage;
    }
    LeaveCriticalSection(&g_cs);
}

// 1: the adapter gone, for every Direct3D 9 object there is; 0: back, for the ones made from now on.
extern "C" __declspec(dllexport) void WINAPI DfshimGone(int gone) {
    EnterCriticalSection(&g_cs);
    g_gone = gone != 0;
    if (g_gone)
        for (Object& o : g_objects) o.blind = true;
    LeaveCriticalSection(&g_cs);
}

// fifo: the presents since the last call, and the milliseconds they waited in all.
extern "C" __declspec(dllexport) void WINAPI DfshimQueued(LONG* presents, LONG* ms) {
    *presents = InterlockedExchange(&g_queued, 0);
    *ms = InterlockedExchange(&g_queuedUs, 0) / 1000;
}

// fifo: the refreshes since the last call that showed the frame before again.
extern "C" __declspec(dllexport) LONG WINAPI DfshimMissed() {
    return InterlockedExchange(&g_missed, 0);
}

extern "C" __declspec(dllexport) void WINAPI DfshimCounts(void* out) {
    EnterCriticalSection(&g_cs);
    memcpy(out, &g_counts, sizeof(g_counts));
    LeaveCriticalSection(&g_cs);
}

// The references to every device there is. (Each texture, surface, buffer, shader or state block
// of a device holds one: what is alive on the devices.)
extern "C" __declspec(dllexport) LONG WINAPI DfshimLive() {
    LONG n = 0;
    EnterCriticalSection(&g_cs);
    for (Device& e : g_devices)
        if (e.dev) {
            e.dev->AddRef();
            n += LONG(e.dev->Release());
        }
    LeaveCriticalSection(&g_cs);
    return n;
}

// The system's d3d9.dll's `name`; null where that is this one, or has none.
static FARPROC System(const char* name) {
    static const HMODULE sys = [] {
        char path[MAX_PATH + 16];
        const UINT n = GetSystemDirectoryA(path, MAX_PATH);
        if (!n || n >= MAX_PATH) return HMODULE(nullptr);
        strcat(path, "\\d3d9.dll");
        HMODULE self = nullptr;
        const HMODULE m = LoadLibraryA(path);
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&System), &self);
        return m != self ? m : HMODULE(nullptr);
    }();
    return sys ? GetProcAddress(sys, name) : nullptr;
}

template <typename T>
static void StandForObject(T** out) {
    Stand(out, kObjectSlots, nullptr,
          {Ours(kCheckDeviceFormat, CheckDeviceFormat), Ours(kCreateDevice, CreateDevice), Ours(kCreateDeviceEx, CreateDeviceEx),
           Ours(kGetDeviceCaps, g_noShaders ? static_cast<CapsFn>(GetDeviceCaps) : nullptr)});
    NoteObject(*out);
}

// (d3d9.h declares them without dllexport, which Clang warns of here: the same functions, exported.)
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdll-attribute-on-redeclaration"
#endif
extern "C" __declspec(dllexport) IDirect3D9* WINAPI Direct3DCreate9(UINT sdk) {
    static const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(reinterpret_cast<void*>(System("Direct3DCreate9")));
    IDirect3D9* d = create ? create(sdk) : nullptr;
    if (d) StandForObject(&d);
    return d;
}

extern "C" __declspec(dllexport) HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex** out) {
    static const auto create = reinterpret_cast<decltype(&Direct3DCreate9Ex)>(reinterpret_cast<void*>(System("Direct3DCreate9Ex")));
    const HRESULT hr = create ? create(sdk, out) : D3DERR_NOTAVAILABLE;
    if (FAILED(hr)) return hr;
    StandForObject(out);
    return hr;
}
#ifdef __clang__
#pragma clang diagnostic pop
#endif
