// dfshim.dll: a Direct3D 9 without INTZ but with AMD's DF24 and DF16 depth textures, as older
// Radeons and Intel's GPUs have them, to run dd2d9's path for those (Wine's Direct3D has INTZ
// alone). Copied as d3d9.dll beside the program, with d3d9=game in dd2d9.ini (and Wine's
// d3d9=n,b), it loads the system's d3d9.dll and patches its objects: INTZ and RESZ aren't
// there, and a DF24 or DF16 depth texture is made as INTZ. At the end it adds the depth
// textures it made to dfshim.txt beside it.
//
// The DFSHIM environment variable makes it other GPUs, for dd2d9's other paths (words
// separated by commas): "nodepth", no DF24 or DF16 either (no Z buffer DirectDraw can read
// back); "nops", no pixel shaders (the caps say version 0.0 and CreatePixelShader fails).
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
// IDirect3DDevice9's CreateTexture.
constexpr int kCheckDeviceFormat = 10, kGetDeviceCaps = 14, kCreateDevice = 16, kCreateTexture = 23;
constexpr int kDeviceGetDeviceCaps = 7, kCreatePixelShader = 106;
bool g_noDepth, g_noShaders;  // DFSHIM

using CheckFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, D3DFORMAT, DWORD, D3DRESOURCETYPE, D3DFORMAT);
using CreateDeviceFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, HWND, DWORD, D3DPRESENT_PARAMETERS*,
                                        IDirect3DDevice9**);
using CreateTextureFn = HRESULT(WINAPI*)(IDirect3DDevice9*, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL,
                                         IDirect3DTexture9**, HANDLE*);
using CapsFn = HRESULT(WINAPI*)(IDirect3D9*, UINT, D3DDEVTYPE, D3DCAPS9*);
using DeviceCapsFn = HRESULT(WINAPI*)(IDirect3DDevice9*, D3DCAPS9*);
using CreateShaderFn = HRESULT(WINAPI*)(IDirect3DDevice9*, const DWORD*, IDirect3DPixelShader9**);
CheckFn g_check;
CreateDeviceFn g_createDevice;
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

HRESULT WINAPI CreateDevice(IDirect3D9* d, UINT adapter, D3DDEVTYPE type, HWND focus, DWORD flags,
                            D3DPRESENT_PARAMETERS* pp, IDirect3DDevice9** out) {
    const HRESULT hr = g_createDevice(d, adapter, type, focus, flags, pp, out);
    if (SUCCEEDED(hr)) {
        Patch(*out, kCreateTexture, &CreateTexture, &g_createTexture);
        if (g_noShaders) {
            Patch(*out, kDeviceGetDeviceCaps, &DeviceGetDeviceCaps, &g_deviceCaps);
            Patch(*out, kCreatePixelShader, &CreatePixelShader, &g_createShader);
        }
    }
    return hr;
}
}  // namespace

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        GetModuleFileNameA(inst, g_dir, MAX_PATH);
        if (char* slash = strrchr(g_dir, '\\')) slash[1] = 0;
        char mode[64] = "";
        GetEnvironmentVariableA("DFSHIM", mode, sizeof(mode));
        g_noDepth = strstr(mode, "nodepth") != nullptr;
        g_noShaders = strstr(mode, "nops") != nullptr;
    } else if (reason == DLL_PROCESS_DETACH) {
        char path[MAX_PATH + 16];
        snprintf(path, sizeof(path), "%sdfshim.txt", g_dir);
        if (FILE* f = fopen(path, "a")) {
            fprintf(f, "depth textures made as INTZ: %ld DF24, %ld DF16%s%s\n", g_made24, g_made16,
                    g_noDepth ? " (nodepth)" : "", g_noShaders ? " (nops)" : "");
            fclose(f);
        }
    }
    return TRUE;
}

extern "C" __declspec(dllexport) IDirect3D9* WINAPI Direct3DCreate9(UINT sdk) {
    using Create = IDirect3D9*(WINAPI*)(UINT);
    static Create create = [] {
        char path[MAX_PATH + 16];
        const UINT n = GetSystemDirectoryA(path, MAX_PATH);
        if (!n || n >= MAX_PATH) return Create(nullptr);
        strcat(path, "\\d3d9.dll");
        HMODULE self = nullptr, sys = LoadLibraryA(path);
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCSTR>(&Direct3DCreate9), &self);
        return sys && sys != self ? reinterpret_cast<Create>(reinterpret_cast<void*>(GetProcAddress(sys, "Direct3DCreate9")))
                                  : Create(nullptr);
    }();
    IDirect3D9* d = create ? create(sdk) : nullptr;
    if (d) {
        Patch(d, kCheckDeviceFormat, &CheckDeviceFormat, &g_check);
        Patch(d, kCreateDevice, &CreateDevice, &g_createDevice);
        if (g_noShaders) Patch(d, kGetDeviceCaps, &GetDeviceCaps, &g_caps);
    }
    return d;
}
