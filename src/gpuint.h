// The parts of Direct3D's use of the shared device (gpures.h) that its files share: the
// surfaces' GPU copies (GpuSurf), the textures' (GpuTex) and the Direct3D 7 drawing context
// (GpuContext::Impl), and the functions between them. gpuformat.cpp: formats and pixel
// conversion; gpusurf.cpp: render targets; gpudepth.cpp: Z buffers; gputex.cpp: textures;
// gpucontext.cpp and gpudraw.cpp: the drawing context. Private to those files.
#pragma once
#include "gpures.h"

#include "convert.h"

#include "gpu.h"
#include "gpups.h"
#include "objects.h"

#include <d3d9.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <unordered_map>
#include <vector>

namespace dd2d9 {

// ---------------------------------------------------------------- formats (gpuformat.cpp)

D3DFORMAT NativeFormat(const Format& f);
bool IsRenderTargetFormat(D3DFORMAT f);
void RowToGpu(const Buffer* b, int y, uint8_t* dst, const RowConverter* conv);
// A palettized render target: Direct3D 9 draws in X8R8G8B8, and each pixel read back
// becomes the palette's entry for its colour: the exact one when the palette has it (the
// lowest), else the nearest (by RGB distance, cached per 15-bit colour). Every pixel of the
// frame is looked up (under g_lock, by the presenter, for an 8-bit primary Direct3D drew
// into): the exact colours are an open-addressed table, a few times faster than a
// std::unordered_map (640x480: 0.7 ms rather than 5.5).
struct PaletteMap {
    PALETTEENTRY pal[256] = {};
    bool valid = false;
    unsigned version = 0;  // counts the palettes it has had (a GPU copy made through it is current while equal)
    static constexpr uint32_t kSlots = 1024, kEmpty = 0xFFFFFFFF;  // (no colour is: 24 bits)
    uint32_t slotRgb[kSlots];
    uint8_t slotIndex[kSlots];
    int16_t rg[512], bz[512];      // each entry's red and green, and its blue and 0 (Nearest's pairs)
    std::vector<int16_t> nearest;  // 32768 entries, -1 until computed
    static uint32_t Slot(uint32_t rgb) { return (rgb * 0x9E3779B1u) >> 22; }
    // The 15-bit colour a 24-bit one is in (its channels' top five bits).
    static uint32_t Bucket(uint32_t rgb) { return ((rgb >> 9) & 0x7C00) | ((rgb >> 6) & 0x3E0) | ((rgb >> 3) & 0x1F); }
    void Set(const PALETTEENTRY* p) {
        if (valid && !memcmp(pal, p, sizeof(pal))) return;
        memcpy(pal, p, sizeof(pal));
        valid = true;
        version++;
        std::fill(slotRgb, slotRgb + kSlots, kEmpty);
        for (int i = 255; i >= 0; i--) {  // (from the top: the lowest entry of a colour stays)
            const uint32_t rgb = (uint32_t(p[i].peRed) << 16) | (uint32_t(p[i].peGreen) << 8) | p[i].peBlue;
            uint32_t k = Slot(rgb);
            while (slotRgb[k] != kEmpty && slotRgb[k] != rgb) k = (k + 1) % kSlots;
            slotRgb[k] = rgb;
            slotIndex[k] = uint8_t(i);
        }
        BuildPaletteSearch(p, rg, bz);
        nearest.assign(32768, -1);
    }
    uint8_t Index(uint32_t argb) {
        const uint32_t rgb = argb & 0xFFFFFF;
        for (uint32_t k = Slot(rgb); slotRgb[k] != kEmpty; k = (k + 1) % kSlots)
            if (slotRgb[k] == rgb) return slotIndex[k];
        const uint32_t key = Bucket(rgb);
        if (nearest[key] < 0) nearest[key] = Nearest(key);
        return uint8_t(nearest[key]);
    }
    // The entry nearest the centre of 15-bit colour `key` (squared RGB distance, the lowest
    // entry on a tie): the same answer whatever colour of it comes first (gpuformat.cpp).
    int16_t Nearest(uint32_t key) const;
    // Every 15-bit colour's, for a GPU copy of the mapping (gputex.cpp).
    void FillNearest() {
        for (uint32_t k = 0; k < 32768; k++)
            if (nearest[k] < 0) nearest[k] = Nearest(k);
    }
};

void RowFromGpu(Buffer* b, int y, const uint8_t* src, bool convert, PaletteMap* pal, const RowPacker* packer);
void ZBits(const Format& f, DWORD* mask, DWORD* shift, DWORD* maxv);
float ZToFloat(const Format& f, DWORD v);
D3DFORMAT DepthFormat(const Format& f);
void WriteLevel(const Buffer* b, const D3DLOCKED_RECT& lr, const PALETTEENTRY* entries, bool convert, bool keyed,
                DWORD key, bool palAlpha = false);

// ---------------------------------------------------------------- render targets and Z

// Defined in gpucontext.cpp.
extern unsigned g_drawSerial;
extern unsigned g_traceScene;
inline bool TracingFrame() { return g_config.drawTrace && g_traceScene % 600 == 300; }

// A new owner of GPU resources, registered with its Gpu: both or (std::bad_alloc) neither.
template <class T, class... A> T* NewOwner(Gpu& gpu, A&&... a) {
    T* o = new T(&gpu, static_cast<A&&>(a)...);
    try {
        gpu.AddOwner(o);
    } catch (...) {
        delete o;
        throw;
    }
    return o;
}

struct GpuSurf final : Gpu::Owner {
    Gpu* gpu;
    Buffer* buf;
    bool depth;
    D3DFORMAT fmt = D3DFMT_UNKNOWN;
    bool convert = false;
    IDirect3DSurface9* surf = nullptr;     // the render target or depth-stencil surface (antialiasing:
                                           // a Z buffer's is multisampled; a render target's is the resolved image)
    // antialiasing=N, render targets: the multisampled surface Direct3D draws into, resolved
    // into `surf` before anything reads that; and the CPU's changes on their way into it.
    // resolution=: `ms` is `k` times as wide and tall as `surf` too (multisampled or not; made by
    // EnsureLarge once Direct3D draws there), and a Z buffer's `surf` as its targets' `ms`.
    // Multisampled and larger: `big`, `ms` resolved at its own size (what is shown).
    IDirect3DSurface9* ms = nullptr;
    IDirect3DSurface9* big = nullptr;
    IDirect3DTexture9* msCopy = nullptr;
    int k = 1;
    bool msNewer = false;  // `ms` has drawing `surf` lacks
    bool msStale = false;  // `surf` has the CPU's changes `ms` lacks, in msDirty
    bool bigStale = false;  // `big` lacks what `ms` has
    bool drawn3d = false;  // larger: Direct3D's drawing is in the image (not all of it the CPU's since)
    std::vector<RECT> msDirty;
    IDirect3DSurface9* sysmem = nullptr;   // read-back staging
    // gpureadback=on: a 16-bit target drawn in 32 bits converted to its own
    // layout by the GPU (StretchRect) before it is read back; rb16Failed: it can't be.
    IDirect3DSurface9* rb16 = nullptr;
    IDirect3DSurface9* rb16Sys = nullptr;
    bool rb16Failed = false;
    // The read-back staging (`sysmem` or `rb16Sys`) whose rows are the GPU copy's as the CPU
    // copy got them (RowFromGpu without conversion), while `serial` is still mirrorSerial: the
    // upload then sends only the rows the CPU changed since (UploadSurf). Null: none.
    IDirect3DSurface9* mirror = nullptr;
    unsigned mirrorSerial = 0;
    // Upload staging (D3DPOOL_DEFAULT, lockable), up to kUploads used in turn: locked while
    // the GPU still copies from it, a surface waits for that copy, and a game writing into
    // its back buffer between draws (HUD text through Lock or GetDC, every frame) would drain
    // the GPU at each write. Another is made only when every one there is still busy.
    static constexpr int kUploads = 3;
    IDirect3DSurface9* upload[kUploads] = {};
    int uploadNext = 0;  // the one to try first (the least recently used)
    // Z buffers DirectDraw can read and write (where the GPU has depth textures it samples,
    // ReadableDepth): `surf` is the depth texture's level, read by drawing it into the R32F
    // target `zrt` (read back through `zsys`), written by drawing `zup` (filled through
    // `zupSys`) with a shader writing depth. With antialiasing, `surf` is multisampled
    // (msDepth): read from `zres`, the INTZ texture it is resolved into first (RESZ, where the
    // GPU has that), written with the multisampled colour target `zrtMs` bound. Without
    // either, as before: only DDBLT_DEPTHFILL reaches the GPU.
    IDirect3DTexture9* ztex = nullptr;
    IDirect3DTexture9* zres = nullptr;
    IDirect3DSurface9* zrtMs = nullptr;
    bool msDepth = false;
    bool Readable() const { return ztex || zres; }
    IDirect3DTexture9* ZRead() const { return ztex ? ztex : zres; }
    IDirect3DSurface9* zrt = nullptr;
    IDirect3DSurface9* zsys = nullptr;
    IDirect3DTexture9* zup = nullptr;
    IDirect3DTexture9* zupSys = nullptr;
    IDirect3DPixelShader9* zreadPs = nullptr;
    IDirect3DPixelShader9* zwritePs = nullptr;
    // A small lock's read back (a lens flare's occlusion test, every frame): only its
    // rectangle, drawn into this tile and read through `ztileSys` (kZTile pixels square).
    IDirect3DSurface9* ztile = nullptr;
    IDirect3DSurface9* ztileSys = nullptr;
    // DDBLT_DEPTHFILLs waiting for the Z buffer's next use (it can't be written directly),
    // in order: a second one before a draw (a split screen's two halves) doesn't replace
    // the first. A new Z buffer starts with one over it all, from the surface's memory.
    struct Fill {
        RECT r;
        float z;
    };
    std::vector<Fill> fills;
    // Emulated W buffering's scale for this Z buffer (the depths in it were taken with it):
    // 1/w times it is at most 1 for every vertex drawn so far. It only shrinks, when a nearer
    // vertex comes, and only while no depth has been written with it (wWritten); a whole
    // clear or depth fill starts it again (WStart).
    float wScale = 1.0f;
    bool wWritten = false;
    void WStart() { wScale = 1.0f, wWritten = false; }
    unsigned failedGen = 0;  // creation failed on the device of generation failedGen - 1
    // A palettized render target's palette (its surface's when last bound or read back).
    PaletteMap* pal = nullptr;
    RowPacker* packer = nullptr;  // a converted RGB render target's way back from A8R8G8B8
    unsigned serial = 0;  // counts what Direct3D drew into it (a texture copy of it is current while equal)
    bool lost = false;    // the device was reset since: see ReleaseGpuResources

    GpuSurf(Gpu* g, Buffer* b, bool d) : gpu(g), buf(b), depth(d) {}
    ~GpuSurf() {
        delete pal;
        delete packer;
    }
    // `surf` got what `ms` lacks over `r` (the CPU's changes, a GPU blit, a 2D draw): copied
    // into `ms` before Direct3D next draws there (CopyToMs).
    // (In parts where `ms` is larger: only those take `surf`'s pixels, blown up.)
    void MsStale(const RECT& r) {
        if (!msStale) msDirty.clear();
        msStale = true;
        for (const RECT& e : msDirty)
            if (r.left >= e.left && r.top >= e.top && r.right <= e.right && r.bottom <= e.bottom) return;
        if (!msDirty.empty() && (k == 1 || msDirty.size() >= 1024)) UnionRect(&msDirty.back(), &msDirty.back(), &r);
        else msDirty.push_back(r);
    }
    void SetPalette(const Surface* s) {
        if (!buf->fmt.pal8) return;
        const PALETTEENTRY* p = s->EffectivePalette();
        if (!p) return;
        if (!pal) pal = new PaletteMap;
        pal->Set(p);
    }
    void Drop() {
        if (surf) surf->Release();
        if (sysmem) sysmem->Release();
        if (rb16) rb16->Release();
        if (rb16Sys) rb16Sys->Release();
        rb16 = rb16Sys = mirror = nullptr;
        rb16Failed = false;
        for (IDirect3DSurface9*& u : upload) {
            if (u) u->Release();
            u = nullptr;
        }
        uploadNext = 0;
        if (ms) ms->Release();
        if (big) big->Release();
        if (msCopy) msCopy->Release();
        surf = sysmem = ms = big = nullptr;
        msCopy = nullptr;
        k = 1;
        bigStale = drawn3d = false;
        for (IUnknown** u : {reinterpret_cast<IUnknown**>(&ztex), reinterpret_cast<IUnknown**>(&zres),
                             reinterpret_cast<IUnknown**>(&zrtMs), reinterpret_cast<IUnknown**>(&zrt),
                             reinterpret_cast<IUnknown**>(&zsys), reinterpret_cast<IUnknown**>(&zup),
                             reinterpret_cast<IUnknown**>(&zupSys), reinterpret_cast<IUnknown**>(&zreadPs),
                             reinterpret_cast<IUnknown**>(&zwritePs), reinterpret_cast<IUnknown**>(&ztile),
                             reinterpret_cast<IUnknown**>(&ztileSys)}) {
            if (*u) (*u)->Release();
            *u = nullptr;
        }
        msNewer = msStale = msDepth = false;
    }
    // Antialiasing goes off on the device (gpusurf.cpp).
    void MultisamplingOff(IDirect3DDevice9* d) override;
    // Device reset: D3DPOOL_DEFAULT goes, and what only the GPU had with it. A reset may come
    // from the presenter thread, which holds the Gpu lock alone, while the Buffer's stale
    // flags are g_lock's (a game thread may be marking a write at that moment): only `lost`
    // is set here, and TakeLoss moves it into the Buffer where both locks are held.
    void ReleaseGpuResources() override {
        Drop();
        lost = true;
    }
    // The CPU copy is all there is now: nothing newer on the GPU, all of it to upload again.
    // g_lock and the Gpu lock held.
    void TakeLoss() {
        if (!lost) return;
        lost = false;
        buf->cpuStale = false;
        buf->gpuStale = true;
        buf->gpuDirty = Buffer::kAllRect;
    }
    // Only the DirectDraw object's destruction releases a device that still has surfaces
    // (Gpu::Release otherwise runs once it has no owners): no game thread uses its buffers.
    void GpuReleased() override {
        ReleaseGpuResources();
        TakeLoss();
        gpu = nullptr;  // an orphan now: GpuBufferGone only frees it
    }
};

// The depth texture formats of the Z buffers DirectDraw reads and writes (ReadableDepth): INTZ
// (24 bits of depth, 8 of stencil), AMD's DF24 and DF16 (no stencil); RESZ, the render state
// value that resolves the multisampled Z buffer bound into the INTZ texture at stage 0.
constexpr D3DFORMAT kIntz = D3DFORMAT(MAKEFOURCC('I', 'N', 'T', 'Z'));
constexpr D3DFORMAT kDf24 = D3DFORMAT(MAKEFOURCC('D', 'F', '2', '4'));
constexpr D3DFORMAT kDf16 = D3DFORMAT(MAKEFOURCC('D', 'F', '1', '6'));
constexpr D3DFORMAT kResz = D3DFORMAT(MAKEFOURCC('R', 'E', 'S', 'Z'));
constexpr DWORD kReszCode = 0x7FA05000;
inline bool HasStencil(D3DFORMAT f) { return f == D3DFMT_D24S8 || f == kIntz; }

// gpusurf.cpp
D3DMULTISAMPLE_TYPE MsaaType(const Gpu& gpu, IDirect3DDevice9* d);
D3DFORMAT ReadableDepth(IDirect3DDevice9* d, const Format& z);  // D3DFMT_UNKNOWN: none
bool ResolvableDepth(IDirect3DDevice9* d);
void MultisamplingOff(Gpu& gpu, IDirect3DDevice9* d);
// `k`: a Z buffer's size, as its target's (resolution=); one made at another is made again.
GpuSurf* EnsureSurf(Gpu& gpu, IDirect3DDevice9* d, Buffer* b, bool depth, int k = 1);
bool EnsureLarge(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);
void CopyToMs(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);
void Resolve(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);
void UploadSurf(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);
void ReadBack(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);
bool SyncGpuDirty(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g, const std::vector<RECT>& clips, bool forceUpload);
bool CanPresentFromGpu(const Surface* dst);
// gpudepth.cpp
bool ReadBackDepth(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g, const RECT* part = nullptr);
void UploadDepth(Gpu& gpu, IDirect3DDevice9* d, GpuSurf* g);

// ---------------------------------------------------------------- textures (gputex.cpp)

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

// Backing for optimized vertex buffers in D3DPOOL_DEFAULT (gpudraw.cpp).
struct GpuVb final : Gpu::Owner {
    Gpu* gpu;
    IDirect3DVertexBuffer9* buf = nullptr;
    UINT bytes = 0;
    bool failed = false;
    explicit GpuVb(Gpu* g) : gpu(g) {}
    void ReleaseGpuResources() override {
        if (buf) {
            if (gpu && gpu->lastVb == buf) gpu->lastVbEpoch = -1;
            buf->Release();
        }
        buf = nullptr;
        bytes = 0;
        failed = false;
    }
    void GpuReleased() override {
        ReleaseGpuResources();
        gpu = nullptr;
    }
};

// ---------------------------------------------------------------- drawing context (gpucontext.cpp, gpudraw.cpp)

struct GpuContext::Impl final : Gpu::Owner {
    Gpu& gpu;
    IDirect3DDevice9* dev = nullptr;  // valid between Begin and the end of the call
    unsigned generation = 0;
    Surface* rt = nullptr;
    Surface* z = nullptr;
    IDirect3DSurface9* boundRt = nullptr;  // what D3D9 has (compared only)
    IDirect3DSurface9* boundZ = nullptr;
    bool rebind = true;  // what D3D9 has bound is unknown (new device, or another context's)
    // antialias2d=off: this draw is 2D (Draw: screen-aligned, the depth test passing
    // always): drawn into the resolved, single-sampled image, not the multisampled one.
    bool flat2d = false;
    bool software = false;  // a software device's context (SetSoftware)
    Surface* tex[8] = {};
    bool colorKey = false;
    // Each stage's mip filter as the game set it, and as D3D9 has it: mipmaps=on turns it on
    // (linear) for textures whose levels the GPU made while the game asks for none.
    DWORD mipFilter[8] = {};
    DWORD mipFilterSet[8] = {};
    // anisotropy=N: each stage's minification filter and anisotropy as the game set them, and
    // as D3D9 has them (linear minification becomes anisotropic). D3D9's defaults: point, 1.
    DWORD minFilter[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD minFilterSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD magFilter[8] = {1, 1, 1, 1, 1, 1, 1, 1};  // texfilter=linear (D3D9's default: point)
    DWORD magFilterSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD maxAniso[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    // antialiasing: each stage's addressing as the game set it and as D3D9 has it, its
    // texture coordinate set, and whether its texture is a cut-out (see ClampCutouts).
    DWORD addr[8][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}};
    DWORD addrSet[8][2] = {{1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}, {1, 1}};
    DWORD tci[8] = {0, 1, 2, 3, 4, 5, 6, 7};
    // Texture stage states as last set through this context (gpups: the shader's key).
    DWORD tss[8][33] = {};

    // gpups (gpups.cpp): the shaders made, by key; what D3D9 has bound and the constants sent
    // (for `dev` while g_deviceStateEpoch holds); FOGENABLE sent off for the shader's fog.
    std::unordered_map<std::string, IDirect3DPixelShader9*> psCache;
    IDirect3DPixelShader9* psBound = nullptr;
    LONG psEpoch = -1;
    float psConst[32][4] = {};
    bool psConstKnown = false;
    bool fogOffSent = false;
    bool psFailedLogged = false;
    // What UsePs last worked from: unchanged (no state it reads set since, psSerial; the same
    // textures, vertex shader and fog projection), its answer stands without a look at the
    // state. psSerial moves with each texture stage state and the render states it reads.
    unsigned psSerial = 1, psSerialSeen = 0;
    uint8_t psTexSeen[8] = {};  // each stage's texture's kind (PsKey::Stage::texType's, 2 for any bound)
    bool psOurVsSeen = false, psDepthSeen = false, psOwnSeen = false;
    int psFogWSeen = -2;
    PsKey psLastKey = {};
    IDirect3DPixelShader9* psLast = nullptr;
    bool psLastFog = false;
    // Binds the shader for the state now (or none: gpups=off, past ps_2_0's limits), its
    // constants; `ourVs` dd2d9's vertex shader draws (texture coordinates as TCI names them,
    // t7 free for the depth where `depthT7`). Returns whether the shader does table fog (the
    // vertex shader is then to write t7).
    bool UsePs(bool ourVs, bool depthT7, bool ownCoords = false);  // ownCoords: stage s's in t#s
    void ReleasePs();
    // gpups' 8-bit textures (BindTextures): the stages drawn from indices and a palette,
    // their sizes; the palettes D3D9 has at samplers 8 + stage while palEpoch holds.
    bool palStage[8] = {};
    UINT palW[8] = {}, palH[8] = {};
    bool palAllowed = true;  // (off: a converted copy, UsePs had no shader for it)
    IDirect3DTexture9* palBound[kMaxTexStages] = {};
    LONG palEpoch = -1;
    void BindPalette(DWORD stage, IDirect3DTexture9* palette);
    bool cutoutStage[8] = {};
    bool wEmulate = false;  // ZENABLE = D3DZB_USEW on a GPU without W buffering
    int nativeW = -1;       // the GPU's own W buffering: -1 not asked yet
    // Emulated W buffering where the game also draws untransformed vertices (wMixed, set by
    // the first such draw): a transformed vertex's depth is wDepthFar + wDepthPerRhw * rhw,
    // what the projection matrix gives an untransformed one at the same w (wProj: it is a
    // perspective projection; see SetTransform).
    bool wProj = false, wMixed = false;
    float wDepthFar = 1.0f, wDepthPerRhw = 0.0f;
    // The projection's near plane (wProj), and whether the game asked for W buffering itself
    // (D3DZB_USEW, not wbuffer=force): the near end of the W buffer for transformed vertices
    // (Draw).
    float wNear = 0.0f;
    bool wAsked = false;
    DWORD rsMirror[256] = {};  // render states as last set through this context (drawtrace)
    bool zWrite = true;     // ZWRITEENABLE as the game set it; zWriteSet: as D3D9 has it
    bool zWriteSet = true;
    bool alphaBlend = false;  // ALPHABLENDENABLE
    float gameBias = 0.0f;  // the game's depth bias (ZBIAS); biasSet: as D3D9 has it
    float biasSet = 0.0f;
    float slopeSet = 0.0f;  // SLOPESCALEDEPTHBIAS as D3D9 has it (only the overlay slack sets it)
    // CLIPPING as the game set it, and as D3D9 has it (2: unknown): off for every draw of
    // transformed vertices (Draw).
    DWORD gameClipping = TRUE;
    DWORD clippingSet = 2;
    int fogWSet = -1;      // SetFogProjection's stand-in as D3D9 has it (1 w, 0 z, -1 unknown),
    LONG fogWEpoch = -1;   // while g_deviceStateEpoch holds this
    DWORD maxAnisoSet[8] = {1, 1, 1, 1, 1, 1, 1, 1};
    DWORD anisoLimit = 0;  // anisotropy= within what the GPU can (0: not known yet, or none)
    // The game's projection, sent changed at the next draw of untransformed vertices where
    // it has to be: alternatepixelcenter moves it half a pixel, and a viewport reaching past
    // the render target needs `fold` (both depend on the viewport).
    D3DMATRIX proj = {{{1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1}}};
    bool projDirty = g_config.pixelCenter;
    // The viewport as the game set it, kept as it is (Direct3D 7 keeps one larger than a
    // newer, smaller target, and doesn't check its Z range), and as D3D9 has it: within the
    // target and Z within [0, 1], which D3D9 demands (SendViewport).
    D3DVIEWPORT9 vp = {0, 0, 1, 1, 0.0f, 1.0f};
    D3DVIEWPORT9 vpSent = {0, 0, 1, 1, 0.0f, 1.0f};
    bool vpDirty = true;
    bool vpEmpty = false;  // the game's viewport wholly past the target: nothing drawn or cleared
    // What keeps the game's mapping with the viewport D3D9 has: clip x' = fold[0] x +
    // fold[1] w, clip y' = fold[2] y + fold[3] w. Identity unless the viewport was cut.
    float fold[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    int k = 1;  // resolution=: the bound target's GpuSurf::k
    // What moves everything drawn, in pixels of the game's: alternatepixelcenter's half, up and
    // left; and drawn larger, half of a pixel of the larger image's. The edges of a rectangle on
    // whole pixels (a HUD, a menu) are then the larger pixels' edges, for multisampling too: it
    // covers the k x k of each pixel it covered, and samples a texture drawn 1:1 k times evenly
    // across each texel.
    float PixelShift() const { return (g_config.pixelCenter ? -0.5f : 0.0f) - (k > 1 ? 0.5f / float(k) : 0.0f); }
    std::unordered_map<DWORD, IDirect3DVertexDeclaration9*> decls;
    DWORD lastFvf = 0xFFFFFFFF;  // Decl's last answer (most draws use the FVF of the one before)
    IDirect3DVertexDeclaration9* lastDecl = nullptr;
    std::vector<uint8_t> scratch;
    IDirect3DIndexBuffer9* dynIb = nullptr;
    UINT ibCap = 0, ibPos = 0;

    explicit Impl(Gpu& g) : gpu(g) {
        for (DWORD s = 0; s < 8; s++) {  // D3D9's defaults
            tss[s][D3DTSS_COLOROP] = s ? D3DTOP_DISABLE : D3DTOP_MODULATE;
            tss[s][D3DTSS_ALPHAOP] = s ? D3DTOP_DISABLE : D3DTOP_SELECTARG1;
            tss[s][D3DTSS_COLORARG1] = tss[s][D3DTSS_ALPHAARG1] = D3DTA_TEXTURE;
            tss[s][D3DTSS_COLORARG2] = tss[s][D3DTSS_ALPHAARG2] = D3DTA_CURRENT;
            tss[s][D3DTSS_TEXCOORDINDEX] = s;
        }
        GpuGuard l(gpu);  // the presenter thread walks the owners with only the Gpu lock
        gpu.AddOwner(this);
    }
    ~Impl() {
        GpuGuard l(gpu);
        if (gpu.stateOwner == this) gpu.stateOwner = nullptr;
        ReleaseGpuResources();
        gpu.RemoveOwner(this);
    }
    void ReleaseGpuResources() override {
        for (auto& e : decls)
            if (e.second) e.second->Release();  // a failed one is cached as nullptr
        decls.clear();
        lastFvf = 0xFFFFFFFF;
        lastDecl = nullptr;
        DeviceStateChanged();  // (a declaration Draw set may be gone)
        boundRt = boundZ = nullptr;
        if (litVs) litVs->Release();
        if (tlVs) tlVs->Release();
        litVs = tlVs = nullptr;
        for (auto& e : litVariants)
            if (e.second) e.second->Release();  // a failed one is cached as nullptr
        litVariants.clear();
        planesSent = 0;
        if (dynIb) dynIb->Release();
        dynIb = nullptr;
        ibCap = ibPos = 0;
        ReleasePs();
    }

    // pos4: transformed vertices' position as POSITION (for tlVs).
    IDirect3DVertexDeclaration9* Decl(DWORD fvf, bool pos4 = false);
    bool BindTargets(bool overwriteColor, bool overwriteZ);
    void SetViewport9();  // vpSent, in the bound target's pixels (k)
    void SendViewport();  // vp as D3D9 takes it, for the bound target
    void BindTextures();
    // The address modes ClampCutouts sets for these vertices (each stage's U and V).
    void CutoutAddr(DWORD fvf, const void* verts, UINT stride, UINT count, DWORD (&want)[8][2]) const;
    void ClampCutouts(DWORD fvf, const void* verts, UINT stride, UINT count);
    void SetAddr(const DWORD (&want)[8][2]);  // the sampler address modes, where they differ
    bool CoversTarget() const;
    bool OverlayPass(bool zEnabled) const;
    void DepthStates(bool zEnabled);
    void Drawn(bool zEnabled, bool flat2d, const RECT& flatRect);
    void ThickLines(GpuContext& ctx, bool strip, DWORD fvf, const uint8_t* verts, UINT stride, UINT vertexCount,
                    const WORD* indices, UINT indexCount, UINT primCount, bool zEnabled);
    void IssueDraw(DWORD primType, const void* verts, UINT stride, UINT vertexCount, const WORD* indices,
                   UINT indexCount, UINT primCount, const VbRef* vb);
    // dd2d9's vertex shaders (gpulit.cpp), released with the device.
    IDirect3DVertexShader9* litVs = nullptr;
    IDirect3DVertexShader9* tlVs = nullptr;
    std::unordered_map<std::string, IDirect3DVertexShader9*> litVariants;  // by LitKey (gpulitx.cpp)
    IDirect3DVertexShader9* LitVariant(const LitKey& key);  // null: can't be (kept so)
    // User clip planes: the game's (world space, for the fixed pipeline), and which of D3D9's
    // hold DrawLit's instead (clip space).
    float planes[6][4] = {};
    DWORD planesSent = 0;
    void GamePlanes();  // the game's again
    void SetVs(const DWORD* code, IDirect3DVertexShader9** vs);
    // The vertex shader bound and its constants, set only where they differ from what this
    // device was last given (gpulit.cpp: only dd2d9's draws set them; QuadPass's passes put
    // the shader back; anything else that may change them moves g_deviceStateEpoch).
    void UseVs(IDirect3DVertexShader9* vs);
    void VsConstF(UINT start, const float* data, UINT count);
    void VsConstB(const BOOL* data);  // b0-b15
    void VsConstI0(const int* data);
    bool TlVs();  // tlVs made (false: it can't be)
    // Table fog's depth by D3D9's projection (SetFogProjection's stand-in, or the game's own
    // as SetTransform sent it): -1 no table fog, 0 z, 1 w (a perspective projection).
    // - z: some D3D9s take it from a vertex shader's output position before the division by
    //   w (Wine's, NVIDIA's), which is the screen's z only where w is 1;
    // - w: Wine's takes z for transformed vertices drawn without a shader, where Windows'
    //   and DXVK take w (Wine's d3d9 test_fog, todo there), so those go through tlVs.
    // - w also where the projection says z but the fog is past what z's 0 to 1 can give
    //   (FogPastZ): the game's fog is in w's units.
    int TableFogDepth() const {
        if (rsMirror[D3DRS_FOGENABLE] != TRUE || rsMirror[D3DRS_FOGTABLEMODE] == D3DFOG_NONE) return -1;
        if (fogWSet >= 0) return fogWSet;
        return ProjSaysW(&proj._11) || FogPastZ();
    }
    // A projection that's a perspective one (table fog from w by Direct3D's rule).
    static bool ProjSaysW(const float* m16) {
        return m16[3] != 0.0f || m16[7] != 0.0f || m16[11] != 0.0f || m16[15] != 1.0f;
    }
    // Logs, once for each fog mode, that fog's depth is w by FogPastZ where the projection
    // said z (gpucontext.cpp): the log shows when a game relies on it.
    void NoteFogPastZ();
    // drawtrace: the fog's values and table fog's depth, empty with fog off.
    struct FogText {
        char s[112];
    };
    FogText FogTrace() const;
    // Table fog that z, at most 1, can't give: linear fog whose start or end lies past 1, or
    // exponential fog so thin that z's farthest gives less than a tenth of it (density under
    // 0.1): fog in w's units, whatever the projection. Need for Speed: High Stakes draws
    // transformed vertices only, with an identity projection (z), and fogs the night's
    // distance with EXP table fog of density 0.005 (from w): from z (gpups, wined3d), the far
    // background was never fogged and shone at night (Need for Speed III the same), where
    // DXVK's fixed pipeline, which takes w for every draw, fogged it.
    bool FogPastZ() const {
        const DWORD mode = rsMirror[D3DRS_FOGTABLEMODE];
        float start, end, density;
        memcpy(&start, &rsMirror[D3DRS_FOGSTART], 4);
        memcpy(&end, &rsMirror[D3DRS_FOGEND], 4);
        memcpy(&density, &rsMirror[D3DRS_FOGDENSITY], 4);
        if (mode == D3DFOG_LINEAR) return start > 1.0f || end > 1.0f;
        return (mode == D3DFOG_EXP || mode == D3DFOG_EXP2) && density > 0.0f && density < 0.1f;
    }
};

}  // namespace dd2d9
