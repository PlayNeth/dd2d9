// dfshim.dll: a Direct3D 9 without INTZ but with AMD's DF24 and DF16 depth textures, as older
// Radeons and Intel's GPUs have them, to run dd2d9's path for those (Wine's Direct3D has INTZ
// alone). Copied as d3d9.dll beside the program, with d3d9=game in dd2d9.ini (and Wine's
// d3d9=n,b), it loads the system's d3d9.dll and patches its objects: INTZ and RESZ aren't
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
constexpr int kDeviceGetDeviceCaps = 7, kCreatePixelShader = 106;
constexpr int kDrawPrimitiveUP = 83, kDrawIndexedPrimitiveUP = 84, kSetVertexDeclaration = 87;
constexpr int kRelease = 2, kTestCooperativeLevel = 3, kCreateAdditionalSwapChain = 13, kReset = 16, kPresent = 17;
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
using CreateShaderFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
CheckFn g_check;
CreateDeviceFn g_createDevice;
CreateDeviceExFn g_createDeviceEx;
CreateTextureFn g_createTexture;
CapsFn g_caps;
DeviceCapsFn g_deviceCaps;
CreateShaderFn g_createShader;

void NoShaders(D3DCAPS9* caps) {
    caps->PixelShaderVersion = D3DPS_VERSION(0, 0);
    caps->PixelShader1xMaxValue = 0;
}

HRESULT WINAPI GetDeviceCaps(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, D3DCAPS9* caps) {
    const HRESULT hr = g_caps(d, adapter, type, caps);
    if (SUCCEEDED(hr) && caps) NoShaders(caps);
    return hr;
}

HRESULT WINAPI DeviceGetDeviceCaps(IDirect3DDevice9* d, D3DCAPS9* caps) {
    const HRESULT hr = g_deviceCaps(d, caps);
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
    return g_check(d, adapter, type, display, usage, rtype, f);
}

HRESULT WINAPI CreateTexture(IDirect3DDevice9* d, UINT w, UINT h, UINT levels, DWORD usage, D3DFORMAT f, D3DPOOL pool,
                             IDirect3DTexture9** out, HANDLE* shared) {
    if (f == kIntz) return D3DERR_INVALIDCALL;
    if (f == kDf24 || f == kDf16) {
        if (g_noDepth || !(usage & D3DUSAGE_DEPTHSTENCIL)) return D3DERR_INVALIDCALL;
        InterlockedIncrement(f == kDf24 ? &g_made24 : &g_made16);
        f = kIntz;
    }
    return g_createTexture(d, w, h, levels, usage, f, pool, out, shared);
}

// ---- lost devices (see the top). The devices alive, each with the thread that made it and
// where it stands: 0 working, 1 lost, 2 to be reset.
struct Device {
    IDirect3DDevice9* dev;
    DWORD thread;
    int state;
    bool ex;
};
CRITICAL_SECTION g_cs;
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
using ReleaseFn = ULONG(WINAPI*)(IUnknown*);
using CreateSwapFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**);
using SwapPresentFn = HRESULT(WINAPI*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
TestFn g_test;
ResetFn g_reset;
PresentFn g_present;
ReleaseFn g_release;
CreateSwapFn g_createSwap;
SwapPresentFn g_swapPresent;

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
    if (IsEx(d)) return g_test(d);
    const int state = StateOf(d);
    return state == 1 ? D3DERR_DEVICELOST : state == 2 ? D3DERR_DEVICENOTRESET : g_test(d);
}

HRESULT WINAPI Reset(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp) {
    EnterCriticalSection(&g_cs);
    Device* e = Find(d);
    const bool wrongThread = e && e->thread != GetCurrentThreadId();
    if (wrongThread) InterlockedIncrement(&g_counts.resetsRefused);
    else Waited();
    LeaveCriticalSection(&g_cs);
    if (wrongThread) return D3DERR_INVALIDCALL;
    const HRESULT hr = g_reset(d, pp);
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
    return FAILED(hr) ? hr : g_present(d, src, dst, h, dirty);
}

HRESULT WINAPI SwapPresent(IDirect3DSwapChain9* s, const RECT* src, const RECT* dst, HWND h, const RGNDATA* dirty, DWORD flags) {
    Queue();
    IDirect3DDevice9* d = nullptr;
    HRESULT hr = S_OK;
    if (SUCCEEDED(s->GetDevice(&d)) && d) {
        hr = Presents(d);
        g_release(d);
    }
    return FAILED(hr) ? hr : g_swapPresent(s, src, dst, h, dirty, flags);
}

ULONG WINAPI DeviceRelease(IUnknown* d) {
    const ULONG left = g_release(d);
    if (!left) {
        EnterCriticalSection(&g_cs);
        if (Device* e = Find(reinterpret_cast<IDirect3DDevice9*>(d))) *e = Device{};
        LeaveCriticalSection(&g_cs);
    }
    return left;
}

// A vtable entry replaced (once: the vtable is shared by the objects of its kind).
template <typename Fn>
void Patch(void* object, int slot, Fn fn, Fn* old) {
    void** entry = *static_cast<void***>(object) + slot;
    if (*entry == reinterpret_cast<void*>(fn)) return;
    DWORD prot;
    if (!VirtualProtect(entry, sizeof(void*), PAGE_READWRITE, &prot)) return;
    *old = reinterpret_cast<Fn>(*entry);
    *entry = reinterpret_cast<void*>(fn);
    VirtualProtect(entry, sizeof(void*), prot, &prot);
}

// clip: where the vertex declaration set last has its POSITIONT (stream 0), or -1.
int g_positionT = -1;
LONG g_clipped;  // draws not drawn
using SetDeclFn = HRESULT(WINAPI*)(IDirect3DDevice9*, IDirect3DVertexDeclaration9*);
using DrawUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, const void*, UINT);
using DrawIndexedUpFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DPRIMITIVETYPE, UINT, UINT, UINT, const void*, D3DFORMAT,
                                         const void*, UINT);
SetDeclFn g_setDecl;
DrawUpFn g_drawUp;
DrawIndexedUpFn g_drawIndexedUp;
HRESULT WINAPI SetVertexDeclaration(IDirect3DDevice9* d, IDirect3DVertexDeclaration9* decl) {
    g_positionT = -1;
    D3DVERTEXELEMENT9 e[MAXD3DDECLLENGTH + 1];
    UINT n = MAXD3DDECLLENGTH + 1;
    if (decl && SUCCEEDED(decl->GetDeclaration(e, &n)))
        for (UINT i = 0; i < n && e[i].Stream != 0xFF; i++)
            if (e[i].Stream == 0 && e[i].Usage == D3DDECLUSAGE_POSITIONT) g_positionT = e[i].Offset;
    return g_setDecl(d, decl);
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
    return g_drawUp(d, type, prims, verts, stride);
}
HRESULT WINAPI DrawIndexedUp(IDirect3DDevice9* d, D3DPRIMITIVETYPE type, UINT minIndex, UINT vertices, UINT prims,
                             const void* indices, D3DFORMAT format, const void* verts, UINT stride) {
    if (DepthOut(verts, minIndex, vertices, stride)) return D3D_OK;
    return g_drawIndexedUp(d, type, minIndex, vertices, prims, indices, format, verts, stride);
}

HRESULT WINAPI CreateSwapChain(IDirect3DDevice9* d, D3DPRESENT_PARAMETERS* pp, IDirect3DSwapChain9** out) {
    const HRESULT hr = g_createSwap(d, pp, out);
    if (SUCCEEDED(hr) && out && *out) Patch(*out, kSwapChainPresent, &SwapPresent, &g_swapPresent);
    return hr;
}

// A device made: `made` its creation's result.
HRESULT NoteDevice(HRESULT made, IDirect3DDevice9** out, bool ex) {
    if (SUCCEEDED(made)) {
        Patch(*out, kTestCooperativeLevel, &TestCooperativeLevel, &g_test);
        Patch(*out, kReset, &Reset, &g_reset);
        Patch(*out, kPresent, &Present, &g_present);
        Patch(*out, kCreateAdditionalSwapChain, &CreateSwapChain, &g_createSwap);
        Patch(reinterpret_cast<IUnknown*>(*out), kRelease, &DeviceRelease, &g_release);
        EnterCriticalSection(&g_cs);
        g_counts.devicesMade++;
        if (ex) g_counts.devicesEx++;
        for (Device& e : g_devices)
            if (!e.dev) {
                e = Device{*out, GetCurrentThreadId(), 0, ex};
                break;
            }
        LeaveCriticalSection(&g_cs);
        Patch(*out, kCreateTexture, &CreateTexture, &g_createTexture);
        if (g_clip) {
            Patch(*out, kSetVertexDeclaration, &SetVertexDeclaration, &g_setDecl);
            Patch(*out, kDrawPrimitiveUP, &DrawUp, &g_drawUp);
            Patch(*out, kDrawIndexedPrimitiveUP, &DrawIndexedUp, &g_drawIndexedUp);
        }
        if (g_noShaders) {
            Patch(*out, kDeviceGetDeviceCaps, &DeviceGetDeviceCaps, &g_deviceCaps);
            Patch(*out, kCreatePixelShader, &CreatePixelShader, &g_createShader);
        }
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
    return NoteDevice(g_createDevice(d, adapter, type, focus, flags, pp, out), out, false);
}

HRESULT WINAPI CreateDeviceEx(IDirect3D9Ex* d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                              D3DPRESENT_PARAMETERS* pp, D3DDISPLAYMODEEX* mode, IDirect3DDevice9Ex** out) {
    if (g_noEx) return D3DERR_NOTAVAILABLE;
    if (!Making(d)) return D3DERR_NOTAVAILABLE;
    return NoteDevice(g_createDeviceEx(d, adapter, type, focus, flags, pp, mode, out), reinterpret_cast<IDirect3DDevice9**>(out), true);
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        InitializeCriticalSection(&g_cs);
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

static void PatchObject(IDirect3D9* d) {
    NoteObject(d);
    Patch(d, kCheckDeviceFormat, &CheckDeviceFormat, &g_check);
    Patch(d, kCreateDevice, &CreateDevice, &g_createDevice);
    if (g_noShaders) Patch(d, kGetDeviceCaps, &GetDeviceCaps, &g_caps);
}

// (d3d9.h declares them without dllexport, which Clang warns of here: the same functions, exported.)
#ifdef __clang__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdll-attribute-on-redeclaration"
#endif
extern "C" __declspec(dllexport) IDirect3D9* WINAPI Direct3DCreate9(UINT sdk) {
    static const auto create = reinterpret_cast<decltype(&Direct3DCreate9)>(reinterpret_cast<void*>(System("Direct3DCreate9")));
    IDirect3D9* d = create ? create(sdk) : nullptr;
    if (d) PatchObject(d);
    return d;
}

extern "C" __declspec(dllexport) HRESULT WINAPI Direct3DCreate9Ex(UINT sdk, IDirect3D9Ex** out) {
    static const auto create = reinterpret_cast<decltype(&Direct3DCreate9Ex)>(reinterpret_cast<void*>(System("Direct3DCreate9Ex")));
    const HRESULT hr = create ? create(sdk, out) : D3DERR_NOTAVAILABLE;
    if (FAILED(hr)) return hr;
    PatchObject(*out);
    Patch(*out, kCreateDeviceEx, &CreateDeviceEx, &g_createDeviceEx);
    return hr;
}
#ifdef __clang__
#pragma clang diagnostic pop
#endif
