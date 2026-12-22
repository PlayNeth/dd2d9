// The GPU copies of textures (GpuTex, gputex.cpp) and the pass that shows palettized ones
// drawn into (PalettePass). Private to the Direct3D 9 side.
#pragma once
#include "gpures.h"

#include "gpuformat.h"
#include "objects.h"

#include <d3d9.h>

#include <utility>
#include <vector>

namespace dd2d9 {

// The palette pass (kPalPs, gputex.cpp): each colour of a texture copy of what Direct3D drew
// made the palette entry ReadBack makes it (PaletteMap::Index, by `colors` and `exact`, made for
// the palette in `made`), shown as that entry's texel (`texels`). For a palettized texture
// Direct3D drew into (GpuTex) and a palettized primary (the presenter). Gpu lock held.
struct PalettePass {
    IDirect3DTexture9* colors = nullptr;  // 1024x32: a texel per 15-bit colour
    IDirect3DTexture9* exact = nullptr;   // 512x256 L8: the palette's own colours' entries
    IDirect3DTexture9* texels = nullptr;  // 256x1: each entry's texel
    IDirect3DPixelShader9* ps = nullptr;
    PALETTEENTRY made[256] = {};
    bool madeOk = false;
    bool Shader(IDirect3DDevice9* d);
    bool Tables(IDirect3DDevice9* d, PaletteMap& m);  // made again when the palette changed
    // Each entry's texel as WriteLevel makes it in `fmt` (keyed, key and palAlpha: RowConverter's).
    bool Texels(IDirect3DDevice9* d, const Format& fmt, const PALETTEENTRY* entries, bool keyed, DWORD key, bool palAlpha);
    // `src` (the colours, w x h) through it into `target` (its size).
    bool Draw(Gpu& gpu, IDirect3DDevice9* d, IDirect3DTexture9* src, IDirect3DSurface9* target, UINT w, UINT h);
    void Release() {
        for (IUnknown** u : {reinterpret_cast<IUnknown**>(&colors), reinterpret_cast<IUnknown**>(&exact),
                             reinterpret_cast<IUnknown**>(&texels), reinterpret_cast<IUnknown**>(&ps)}) {
            if (*u) (*u)->Release();
            *u = nullptr;
        }
        madeOk = false;
    }
};

// A texture's managed GPU copy and what it was made from.
struct GpuTexCopy {
    IDirect3DTexture9* tex = nullptr;
    UINT levels = 0;
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    bool convert = false;
    // What the GPU copy was made with: a change means uploading again.
    const Palette* pal = nullptr;
    DWORD palVersion = 0;
    bool keyed = false;
    DWORD key = 0;
    bool autogen = false;  // mipmaps=on: one level from the game, the rest made by the GPU
    int w = 0, h = 0;      // the top level's size and layout when made (SetSurfaceDesc may change them)
    Format made = {};
    std::vector<Buffer*> levelBufs;
    std::vector<unsigned> levelSerials;  // each level's Buffer::cpuSerial when uploaded
    // The format for `f`: its own where Direct3D 9 has it, else (or colour-keyed: the key
    // made alpha) converted to A8R8G8B8.
    void PickFormat(const Format& f, bool withKey) {
        const D3DFORMAT native = NativeFormat(f);
        convert = native == D3DFMT_UNKNOWN || withKey;
        fmt = convert ? D3DFMT_A8R8G8B8 : native;
    }
    // A layout the GPU lacks after all: converted, if it can be (not block-compressed or bump).
    bool FallBack(const Format& f) {
        if (convert || f.fourcc || f.bump) return false;
        convert = true;
        fmt = D3DFMT_A8R8G8B8;
        return true;
    }
};

struct GpuTex final : Gpu::Owner, GpuTexCopy {
    Gpu* gpu;
    Surface* top;
    IDirect3DCubeTexture9* cube = nullptr;  // a cube map: its six faces (levelBufs: face by face)
    bool shownKeyed = false;  // the texture last handed out (managed or rtTex) has the key as alpha
    // A texture whose levels Direct3D drew into (render targets used as textures) while the
    // GPU has their newest pixels: a copy made on the GPU (no read back through the CPU), each
    // level from its render target (`rtLevelSrc` the GpuSurf as its serial was) or, for one
    // the GPU doesn't have newer, its CPU copy (the Buffer as its cpuSerial was) through
    // `rtSys`. Colour-keyed: the key made transparent by a shader pass from `rtTmp`.
    // Palettized: from `rtTmp` through the palette pass (`palPass`), each entry's texel as
    // WriteLevel makes it.
    IDirect3DTexture9* rtTex = nullptr;
    IDirect3DTexture9* rtSys = nullptr;  // SYSTEMMEM, the CPU levels on their way up
    IDirect3DTexture9* rtTmp = nullptr;  // a level's render target as a texture (keyed or palettized)
    IDirect3DPixelShader9* keyPs = nullptr;
    PalettePass palPass;
    std::vector<const void*> rtLevelSrc;
    std::vector<unsigned> rtLevelSerial;
    std::vector<unsigned> rtLevelMap;  // a palettized level's: its PaletteMap's version then
    UINT rtW = 0, rtH = 0, rtLevels = 0, tmpW = 0, tmpH = 0;
    D3DFORMAT rtFmt = D3DFMT_UNKNOWN, tmpFmt = D3DFMT_UNKNOWN;
    // The look the copy was made with (TexLook).
    bool rtKeyed = false;
    DWORD rtKey = 0;
    const Palette* rtPal = nullptr;
    DWORD rtPalVersion = 0;
    void DropRt() {
        if (rtTex) rtTex->Release();
        if (rtSys) rtSys->Release();
        if (rtTmp) rtTmp->Release();
        rtTex = rtSys = rtTmp = nullptr;
        rtLevelSrc.clear();
        rtLevelSerial.clear();
        rtLevelMap.clear();
    }

    // The other managed copy of a texture drawn with the colour key on and off by turns: the
    // key made alpha in one and not in the other, both kept and switched (SwapAlt) instead of
    // made again at every change. N.I.C.E. 2 draws two of its race textures so, several
    // times a frame: a new texture and a whole upload each time cost it 4-8 ms a frame.
    GpuTexCopy alt;
    void SwapAlt() { std::swap(static_cast<GpuTexCopy&>(*this), alt); }
    void DropAlt() {
        if (alt.tex) alt.tex->Release();
        alt = GpuTexCopy();
    }

    // gpups: an 8-bit texture of one level as its indices (L8, `idx`) and its palette's 256
    // texels (`idxPal`, as WriteLevel makes each entry): a palette change sends 1 KB, not the
    // whole texture converted again; the pixel shader looks each index up (EnsurePalIndex).
    IDirect3DTexture9* idx = nullptr;
    IDirect3DTexture9* idxPal = nullptr;
    const Buffer* idxBuf = nullptr;
    unsigned idxSerial = 0;
    const Palette* idxPalOf = nullptr;
    DWORD idxPalVersion = 0, idxKey = 0;
    bool idxKeyed = false, idxPalMade = false;
    void DropIdx() {
        if (idx) idx->Release();
        if (idxPal) idxPal->Release();
        idx = idxPal = nullptr;
        idxBuf = nullptr;
        idxPalMade = false;
    }

    // Planar L8 textures (Y, U, V) for GPU FourCC YUV video blits (gpu2d.cpp / gputex.cpp).
    IDirect3DTexture9* yuv[3] = {};
    int yuvW = 0, yuvH = 0, yuvCw = 0, yuvCh = 0;
    const Buffer* yuvBuf = nullptr;
    unsigned yuvSerial = 0;
    void DropYuv() {
        for (IDirect3DTexture9*& t : yuv) {
            if (t) t->Release();
            t = nullptr;
        }
        yuvBuf = nullptr;
        yuvW = yuvH = yuvCw = yuvCh = 0;
        yuvSerial = 0;
    }

    GpuTex(Gpu* g, Surface* s) : gpu(g), top(s) {}
    void DropAll() {
        Drop();
        DropAlt();
        DropIdx();
        DropYuv();
    }
    void Drop() {
        if (tex) tex->Release();
        tex = nullptr;
        if (cube) cube->Release();
        cube = nullptr;
        levelBufs.clear();
        levelSerials.clear();
        DropRt();
        if (keyPs) keyPs->Release();
        keyPs = nullptr;
        palPass.Release();
    }
    void ReleaseGpuResources() override { DropAll(); }
    void GpuReleased() override {
        DropAll();
        gpu = nullptr;
    }
};

IDirect3DBaseTexture9* EnsureTex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, bool colorKey);
// gpups: an 8-bit texture of one level as indices and palette (GpuTex::idx); null where it
// isn't one (then EnsureTex's converted copy).
IDirect3DTexture9* EnsurePalIndex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, bool colorKey, IDirect3DTexture9** palette);
bool EnsureYuvTex(Gpu& gpu, IDirect3DDevice9* d, Surface* s, IDirect3DTexture9* out[3]);

}  // namespace dd2d9
