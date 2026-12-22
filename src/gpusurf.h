// The GPU copies of render targets and Z buffers (GpuSurf), and what is done with them:
// gpusurf.cpp, gpudepth.cpp for Z buffers. Private to the Direct3D 9 side.
#pragma once
#include "gpures.h"

#include "gpuformat.h"
#include "objects.h"

#include <d3d9.h>

#include <vector>

namespace dd2d9 {

// Counts what Direct3D drew, on every render target (gpucontext.cpp).
extern unsigned g_drawSerial;
// drawtrace=on (gpucontext.cpp).
extern unsigned g_traceScene;
inline bool TracingFrame() { return g_config.drawTrace && g_traceScene % 600 == 300; }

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

}  // namespace dd2d9
