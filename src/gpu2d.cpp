// gpu2d: DirectDraw 2D blits, YUV video blits and colour fills batched on the GPU (see gpures.h, gpusurf.h, gputex.h).
#include "gpusurf.h"
#include "gputex.h"

#include "blitint.h"
#include "fourcc.h"
#include "gpups.h"
#include "quadpass.h"

#include <algorithm>
#include <cstring>

namespace dd2d9 {

namespace {

// gpu2d: the sprites queued (GpuSprite), all of one source texture onto one render target,
// drawn in one call (FlushSprites): when the next sprite differs in either, the source's
// pixels changed, or anything else uses the device (the outermost Gpu::Lock: a Direct3D
// draw, a read back, the presenter, ...). The texture and target are referenced meanwhile.
struct SpriteBatch {
    IDirect3DSurface9* rt = nullptr;
    // resolution=: the target's larger image (GpuSurf::ms, `k` times its size), drawn into as well,
    // so that what Direct3D drew around a sprite's pixels stays as it is there. Null: none.
    IDirect3DSurface9* large = nullptr;
    int k = 1;
    IDirect3DBaseTexture9* tex = nullptr;
    const Surface* src = nullptr;  // (compared only)
    unsigned srcSerial = 0;        // its Buffer's cpuSerial when queued
    unsigned srcGpuSerial = 0;     // its GpuSurf::serial when queued (for GPU render-target sources)
    bool keyed = false;
    bool fill = false;     // colour fills: XYZRHW + DIFFUSE (no texture), else XYZRHW + TEX1
    // Six vertices a quad, as the 32 bits of each float (a fill's colour among them: copied
    // as a float, a colour that reads as a signalling NaN could come out changed).
    std::vector<uint32_t> v;
    // Stretched blits (DrawStretched, GpuFourCC): column and row maps (R32F, dynamic, `mapW`
    // wide) and pixel shaders, kept until the device's resources go (DiscardSprites).
    IDirect3DTexture9* map[2] = {};
    UINT mapW[2] = {};
    IDirect3DPixelShader9* ps = nullptr;
    bool psFailed = false;  // (or a map couldn't be made: not tried again on this device)
    IDirect3DPixelShader9* yuvPs[2][2] = {};  // [stretched][keyed]
    bool yuvPsFailed = false;
    std::vector<int> xs, ys;
};

uint32_t Bits(float f) {
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

// GpuSprite on this thread: its own Gpu::Lock leaves the queue as it is.
thread_local bool t_spriteHold = false;

SpriteBatch& BatchOf(Gpu& g) {
    if (!g.sprites) g.sprites = new SpriteBatch;  // (std::bad_alloc: Blt's DDERR_OUTOFMEMORY)
    return *static_cast<SpriteBatch*>(g.sprites);
}

void DropBatch(Gpu& g) {
    SpriteBatch& b = BatchOf(g);
    if (b.rt) b.rt->Release();
    if (b.large) b.large->Release();
    if (b.tex) b.tex->Release();
    b.rt = b.large = nullptr;
    b.tex = nullptr;
    b.src = nullptr;
    b.srcSerial = b.srcGpuSerial = 0;
    b.fill = b.keyed = false;  // (a fill's own alpha isn't tested: 0 on an ARGB target is a colour)
    b.v.clear();
    g.spritesPending = false;
}

// The queue drawn (an alpha test away the key's texels, alpha 0). Lock held.
void FlushSprites(Gpu& g) {
    if (!g.spritesPending) return;
    SpriteBatch& b = BatchOf(g);
    IDirect3DDevice9* dev = g.CurrentDevice();
    g.spritesPending = false;  // (QuadPass itself takes no lock; nothing queues meanwhile)
    if (dev && !b.v.empty()) {
        DWORD ref = 0, func = 0;
        dev->GetRenderState(D3DRS_ALPHAREF, &ref);
        dev->GetRenderState(D3DRS_ALPHAFUNC, &func);
        {
            const UINT floats = b.fill ? 5 : 6;  // a vertex's
            QuadPass pass(g, dev, nullptr, D3DFVF_XYZRHW | (b.fill ? D3DFVF_DIFFUSE : D3DFVF_TEX1));
            pass.Target(b.rt);
            if (b.fill) {  // (stage 0's arguments: SavedDeviceState puts them back)
                dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
                dev->SetTextureStageState(0, D3DTSS_ALPHAARG1, D3DTA_DIFFUSE);
            } else {
                pass.Texture(0, b.tex);
            }
            if (b.keyed) {
                pass.State(D3DRS_ALPHATESTENABLE, TRUE);
                pass.State(D3DRS_ALPHAREF, 0);
                pass.State(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
            }
            pass.DrawUP(D3DPT_TRIANGLELIST, UINT(b.v.size() / (3 * floats)), b.v.data(), floats * sizeof(uint32_t));
            if (b.large) {
                pass.Target(b.large);
                for (size_t i = 0; i < b.v.size(); i += floats)
                    for (size_t c = i; c < i + 2; c++) {  // (x and y: half a pixel off a corner, see below)
                        float f;
                        memcpy(&f, &b.v[c], 4);
                        b.v[c] = Bits((f + 0.5f) * float(b.k) - 0.5f);
                    }
                pass.DrawUP(D3DPT_TRIANGLELIST, UINT(b.v.size() / (3 * floats)), b.v.data(), floats * sizeof(uint32_t));
            }
        }
        dev->SetRenderState(D3DRS_ALPHAREF, ref);
        dev->SetRenderState(D3DRS_ALPHAFUNC, func);
    }
    DropBatch(g);
}

// gpu2d: whether `dst` can be drawn into on the GPU by DirectDraw: a render target whose
// newest pixels are there, a primary target when source is GPU-resident (`gpuSrc`), or a
// flip chain's buffer in exclusive mode (video memory, not read back kGpu2dReads times yet).
bool Gpu2dCandidate(Surface* dst, bool gpuSrc = false) {
    const Buffer* db = dst->buf;
    if (!g_config.gpu2d) return false;
    if (db->gpu && !db->gpu->depth && db->gpu->surf && db->cpuStale) return true;
    if (gpuSrc && CanPresentFromGpu(dst)) return true;
    const DWORD caps = dst->desc.ddsCaps.dwCaps;
    if (!(caps & DDSCAPS_VIDEOMEMORY) || (caps & (DDSCAPS_TEXTURE | DDSCAPS_ZBUFFER | DDSCAPS_OVERLAY))) return false;
    // A flip chain's buffer in exclusive mode. (Not an offscreen surface, a windowed game's frame,
    // nor 8-bit ones as their indices: tried in 2.3.0's making, neither was faster than the CPU on
    // the user's machine.)
    return (caps & DDSCAPS_FLIP) && dst->dd->Exclusive() && (!db->gpu || db->gpu2d) && db->gpu2dReads < Buffer::kGpu2dReads;
}

// The target's GPU copy, its newest pixels there or the CPU's sent up (a flip chain's buffer
// made one first); null where it can't be had. Gpu lock held, device usable.
GpuSurf* Gpu2dTarget(Gpu& gpu, IDirect3DDevice9* dev, Surface* dst, bool allowPrimaryCopy = false) {
    Buffer* db = dst->buf;
    GpuSurf* dg = db->gpu;
    if (dg) dg->TakeLoss();
    if (!dg || !dg->surf || !db->cpuStale) {
        if (dg && !db->gpu2d && !(allowPrimaryCopy && dst->isPrimary)) return nullptr;
        if (!dg && MsaaType(gpu, dev)) return nullptr;  // (never drawn into multisampled: none made)
        dg = EnsureSurf(gpu, dev, db, false);
        if (!dg || !dg->surf || dg->depth) return nullptr;
        // (A flip chain's front buffer too: it is the back buffer after the next flip. Not the
        // primary given a GPU copy only for a blit from a render target.)
        if (!db->gpu2d && (dst->desc.ddsCaps.dwCaps & DDSCAPS_FLIP) && dst->dd->Exclusive()) {
            db->gpu2d = true;
            static bool logged;  // Gpu lock
            if (!logged) {
                logged = true;
                DD2D9_LOG("gpu2d: a flip chain drawn into on the GPU by Blt, presented from there");
            }
        }
        // The CPU's pixels up first: only then are the GPU's the newest (a false return after
        // this reads them back, which must find the CPU's).
        if (db->gpuStale) UploadSurf(gpu, dev, dg);
        if (db->gpuStale) return nullptr;
        db->cpuStale = true;
    }
    Resolve(gpu, dev, dg);
    return dg;
}

// A queue started for `dg`: its image, and the larger one where it holds what Direct3D drew.
void QueueTarget(Gpu& gpu, IDirect3DDevice9* dev, SpriteBatch& b, GpuSurf* dg) {
    b.rt = dg->surf;
    b.rt->AddRef();
    if (dg->k > 1 && dg->ms && !dg->big && dg->drawn3d) {
        if (dg->msStale) CopyToMs(gpu, dev, dg);
        if (!dg->msStale) {
            b.large = dg->ms;
            b.large->AddRef();
            b.k = dg->k;
        }
    }
    gpu.spritesPending = true;
}

// Ensures the dynamic R32F column and row lookup textures can fit the largest clip in `clips`.
bool EnsureStretchMaps(IDirect3DDevice9* dev, SpriteBatch& b, const std::vector<RECT>& clips) {
    UINT need[2] = {1, 1};
    for (const RECT& c : clips) {
        need[0] = std::max<UINT>(need[0], UINT(c.right - c.left));
        need[1] = std::max<UINT>(need[1], UINT(c.bottom - c.top));
    }
    for (int i = 0; i < 2; i++) {
        if (b.map[i] && b.mapW[i] >= need[i]) continue;
        if (b.map[i]) b.map[i]->Release();
        b.map[i] = nullptr;
        UINT w = 64;
        while (w < need[i]) w *= 2;
        if (FAILED(dev->CreateTexture(w, 1, 1, D3DUSAGE_DYNAMIC, D3DFMT_R32F, D3DPOOL_DEFAULT, &b.map[i], nullptr))) {
            b.map[i] = nullptr;
            b.mapW[i] = 0;
            return false;
        }
        b.mapW[i] = w;
    }
    return true;
}

// Computes StretchMaps for `c` and uploads the normalized texel-center coordinates into `b.map[0..1]`.
bool UploadStretchMaps(SpriteBatch& b, int sw, int sh, const RECT& d, const RECT& s, const RECT& c, bool mirrorX,
                       bool mirrorY) {
    StretchMaps(d, s, c, mirrorX, mirrorY, &b.xs, &b.ys);
    const std::vector<int>* maps[2] = {&b.xs, &b.ys};
    const float size[2] = {float(sw), float(sh)};
    for (int i = 0; i < 2; i++) {
        D3DLOCKED_RECT lr;
        if (FAILED(b.map[i]->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) return false;
        float* m = static_cast<float*>(lr.pBits);
        for (size_t k = 0; k < maps[i]->size(); k++) m[k] = (float((*maps[i])[k]) + 0.5f) / size[i];
        b.map[i]->UnlockRect(0);
    }
    return true;
}

bool DrawMappedQuad(QuadPass& pass, SpriteBatch& b, int sw, int sh, const RECT& d, const RECT& s, const RECT& c, bool mirrorX,
                    bool mirrorY, UINT mapSampler0) {
    if (!UploadStretchMaps(b, sw, sh, d, s, c, mirrorX, mirrorY)) return false;
    pass.Texture(mapSampler0, b.map[0]);  // (again each rectangle: Lock may not be bound)
    pass.Texture(mapSampler0 + 1, b.map[1]);
    const float x0 = float(c.left) - 0.5f, y0 = float(c.top) - 0.5f, x1 = float(c.right) - 0.5f,
                y1 = float(c.bottom) - 0.5f;
    const float u1 = float(c.right - c.left) / float(b.mapW[0]), v1 = float(c.bottom - c.top) / float(b.mapW[1]);
    const float q[4][8] = {{x0, y0, 0, 1, 0, 0.5f, 0, 0.5f},
                           {x1, y0, 0, 1, u1, 0.5f, 0, 0.5f},
                           {x0, y1, 0, 1, 0, 0.5f, v1, 0.5f},
                           {x1, y1, 0, 1, u1, 0.5f, v1, 0.5f}};
    return pass.DrawUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
}

// A stretched or mirrored blit's clip rectangles drawn at once from texture `t` (the source,
// sw x sh): each pixel's source column and row as DrawBlit picks them (StretchMaps), given to
// the pixel shader as two maps of texture coordinates.
bool DrawStretched(Gpu& gpu, IDirect3DDevice9* dev, GpuSurf* dg, IDirect3DBaseTexture9* t, bool keyed, int sw, int sh,
                   const RECT& d, const RECT& s, const std::vector<RECT>& clips, bool mirrorX, bool mirrorY) {
    SpriteBatch& b = BatchOf(gpu);
    if (!b.ps && !b.psFailed) {
        std::vector<DWORD> code;
        BuildStretchPs(&code);
        if (FAILED(dev->CreatePixelShader(code.data(), &b.ps))) b.ps = nullptr;
        b.psFailed = !b.ps;
    }
    if (!b.ps) return false;
    if (!EnsureStretchMaps(dev, b, clips)) {
        b.ps->Release();  // (no R32F textures here: every such blit the CPU's from now)
        b.ps = nullptr;
        b.psFailed = true;
        return false;
    }
    DWORD ref = 0, func = 0;
    dev->GetRenderState(D3DRS_ALPHAREF, &ref);
    dev->GetRenderState(D3DRS_ALPHAFUNC, &func);
    bool ok = true;
    {
        QuadPass pass(gpu, dev, b.ps, D3DFVF_XYZRHW | D3DFVF_TEX2);
        pass.Target(dg->surf);
        pass.Texture(0, t);
        if (keyed) {
            pass.State(D3DRS_ALPHATESTENABLE, TRUE);
            pass.State(D3DRS_ALPHAREF, 0);
            pass.State(D3DRS_ALPHAFUNC, D3DCMP_GREATER);
        }
        for (const RECT& c : clips) {
            ok = DrawMappedQuad(pass, b, sw, sh, d, s, c, mirrorX, mirrorY, 1);
            if (dg->ms) dg->MsStale(c);
            if (!ok) break;
        }
    }
    dev->SetRenderState(D3DRS_ALPHAREF, ref);
    dev->SetRenderState(D3DRS_ALPHAFUNC, func);
    return ok;
}

}  // namespace

void FlushSpritesOnLock(Gpu& g) {
    if (!t_spriteHold) FlushSprites(g);
}

void DiscardSprites(Gpu& g) {
    if (!g.sprites) return;
    DropBatch(g);
    SpriteBatch& b = BatchOf(g);
    for (IDirect3DTexture9* t : b.map)
        if (t) t->Release();
    if (b.ps) b.ps->Release();
    for (int i = 0; i < 2; i++)
        for (int j = 0; j < 2; j++)
            if (b.yuvPs[i][j]) b.yuvPs[i][j]->Release();
    delete static_cast<SpriteBatch*>(g.sprites);
    g.sprites = nullptr;
}

bool GpuSprite(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips, bool keyed,
               bool mirrorX, bool mirrorY) {
    Buffer* sb = src->buf;
    Buffer* db = dst->buf;
    const bool gpuSrc = sb->gpu && sb->cpuStale;
    if (!Gpu2dCandidate(dst, gpuSrc) || clips.empty()) return false;
    const bool mapped = mirrorX || mirrorY || d.right - d.left != s.right - s.left || d.bottom - d.top != s.bottom - s.top;
    // Stretched or mirrored CPU-source blits: only onto a render target Direct3D drew into
    // (2d-stretch benchmark: GPU map lookup on iGPU costs more than CPU stretch on flip chains).
    // When `src` is a GPU render target, always avoid a ReadBack by drawing on the GPU.
    if (mapped && !gpuSrc && !(db->gpu && db->cpuStale && !db->gpu2d)) return false;
    if (gpuSrc && (sb->gpuStale || sb->gpu->depth || !sb->gpu->surf || sb->gpu->gpu != &dst->dd->GetGpu())) return false;
    // The same layout (for a non-keyed GPU source, any compatible target when converted; for CPU
    // or keyed sources, matching format without alpha, not palettized or FourCC).
    const Format& f = sb->fmt;
    if (!(f == db->fmt) || f.Palettized() || f.fourcc || f.CopyOnly() || f.zbuf || f.a || f.bpp < 16) return false;
    if (src->NextMipLevel() || (src->desc.ddsCaps.dwCaps2 & DDSCAPS2_CUBEMAP)) return false;
    if (db->gpu && db->gpu->gpu != &dst->dd->GetGpu()) return false;
    if (keyed && (!src->hasCk[kCkSrcBlt] || ((dst->desc.ddsCaps.dwCaps & DDSCAPS_VIDEOMEMORY) &&
                                             src->ck[kCkSrcBlt].dwColorSpaceHighValue != src->ck[kCkSrcBlt].dwColorSpaceLowValue)))
        return false;
    Gpu& gpu = dst->dd->GetGpu();
    struct Hold {  // (this thread's own Gpu::Lock keeps the queue: it is added to below)
        Hold() { t_spriteHold = true; }
        ~Hold() { t_spriteHold = false; }
    } hold;
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    SpriteBatch& bt = BatchOf(gpu);
    if (gpu.spritesPending && (!db->gpu || bt.rt != db->gpu->surf)) FlushSprites(gpu);  // (another target's first)
    GpuSurf* dg = Gpu2dTarget(gpu, dev, dst, gpuSrc);
    if (!dg) return false;
    if (!SyncGpuDirty(gpu, dev, dg, clips, keyed)) return false;
    const unsigned curGpuSerial = gpuSrc ? sb->gpu->serial : 0;
    if (gpu.spritesPending && bt.src == src &&
        (bt.srcSerial != sb->cpuSerial || bt.srcGpuSerial != curGpuSerial || bt.keyed != keyed))
        FlushSprites(gpu);
    IDirect3DBaseTexture9* t = EnsureTex(gpu, dev, src, keyed);
    if (!t) return false;
    if (mapped) {  // drawn at once, after what is queued
        FlushSprites(gpu);
        if (!DrawStretched(gpu, dev, dg, t, keyed, sb->w, sb->h, d, s, clips, mirrorX, mirrorY)) return false;
        db->cpuStale = true;
        dg->serial = ++g_drawSerial;
        static bool logged;  // Gpu lock
        if (!logged) {
            logged = true;
            DD2D9_LOG("gpu2d: stretched and mirrored Blts drawn on the GPU (each pixel the CPU blitter's choice)");
        }
        return true;
    }
    if (gpu.spritesPending && (bt.fill || bt.rt != dg->surf || bt.tex != t || bt.keyed != keyed)) FlushSprites(gpu);
    if (!gpu.spritesPending) {
        QueueTarget(gpu, dev, bt, dg);
        bt.tex = t;
        bt.tex->AddRef();
        bt.src = src;
        bt.srcSerial = sb->cpuSerial;
        bt.srcGpuSerial = curGpuSerial;
        bt.keyed = keyed;
    }
    // Pixel centres on texel centres (D3D9's half-pixel offset, as QuadPass::Draw).
    const float iw = 1.0f / float(sb->w), ih = 1.0f / float(sb->h);
    for (const RECT& c : clips) {
        const float x0 = float(c.left) - 0.5f, y0 = float(c.top) - 0.5f, x1 = float(c.right) - 0.5f,
                    y1 = float(c.bottom) - 0.5f;
        const float u0 = float(s.left + (c.left - d.left)) * iw, v0 = float(s.top + (c.top - d.top)) * ih;
        const float u1 = float(s.left + (c.right - d.left)) * iw, v1 = float(s.top + (c.bottom - d.top)) * ih;
        const uint32_t X0 = Bits(x0), Y0 = Bits(y0), X1 = Bits(x1), Y1 = Bits(y1), Z = Bits(0.0f), W = Bits(1.0f);
        const uint32_t U0 = Bits(u0), V0 = Bits(v0), U1 = Bits(u1), V1 = Bits(v1);
        const uint32_t q[6][6] = {{X0, Y0, Z, W, U0, V0}, {X1, Y0, Z, W, U1, V0}, {X0, Y1, Z, W, U0, V1},
                                  {X0, Y1, Z, W, U0, V1}, {X1, Y0, Z, W, U1, V0}, {X1, Y1, Z, W, U1, V1}};
        bt.v.insert(bt.v.end(), &q[0][0], &q[0][0] + 36);
        if (dg->ms && !bt.large) dg->MsStale(c);
    }
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("gpu2d: Blts drawn on the GPU (copies and colour-keyed ones, queued and drawn together)");
    }
    return true;
}

bool GpuColorFill(Surface* dst, const std::vector<RECT>& clips, DWORD value) {
    Buffer* db = dst->buf;
    if (!Gpu2dCandidate(dst) || clips.empty()) return false;
    const Format& f = db->fmt;
    if (f.Palettized() || f.fourcc || f.CopyOnly() || f.zbuf || f.bpp < 16) return false;
    if (db->gpu && db->gpu->gpu != &dst->dd->GetGpu()) return false;
    Gpu& gpu = dst->dd->GetGpu();
    struct Hold {  // (queued with the sprites: see GpuSprite)
        Hold() { t_spriteHold = true; }
        ~Hold() { t_spriteHold = false; }
    } hold;
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    SpriteBatch& bt = BatchOf(gpu);
    if (gpu.spritesPending && (!bt.fill || !db->gpu || bt.rt != db->gpu->surf)) FlushSprites(gpu);
    GpuSurf* dg = Gpu2dTarget(gpu, dev, dst);
    if (!dg) return false;
    if (!SyncGpuDirty(gpu, dev, dg, clips, false)) return false;
    const D3DCOLOR c = PixelToARGB(f, value & f.ValueMask(), nullptr);
    if (!gpu.spritesPending) {
        QueueTarget(gpu, dev, bt, dg);
        bt.fill = true;
    }
    for (const RECT& r : clips) {
        const float x0 = float(r.left) - 0.5f, y0 = float(r.top) - 0.5f, x1 = float(r.right) - 0.5f,
                    y1 = float(r.bottom) - 0.5f;
        const uint32_t X0 = Bits(x0), Y0 = Bits(y0), X1 = Bits(x1), Y1 = Bits(y1), Z = Bits(0.0f), W = Bits(1.0f);
        const uint32_t q[6][5] = {{X0, Y0, Z, W, c}, {X1, Y0, Z, W, c}, {X0, Y1, Z, W, c},
                                  {X0, Y1, Z, W, c}, {X1, Y0, Z, W, c}, {X1, Y1, Z, W, c}};
        bt.v.insert(bt.v.end(), &q[0][0], &q[0][0] + 30);
        if (dg->ms && !bt.large) dg->MsStale(r);
    }
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("gpu2d: colour fills drawn on the GPU");
    }
    return true;
}

bool GpuFourCC(Surface* dst, const RECT& d, Surface* src, const RECT& s, const std::vector<RECT>& clips, bool keyed,
               DWORD keyLo, DWORD keyHi, bool mirrorX, bool mirrorY) {
    Buffer* sb = src->buf;
    Buffer* db = dst->buf;
    if (!Gpu2dCandidate(dst) || clips.empty()) return false;
    if (!sb->fmt.Yuv() && !sb->fmt.Planar()) return false;
    if ((sb->w & 1) || (sb->fmt.Planar() && (sb->h & 1))) return false;
    if (sb->gpu && sb->cpuStale) return false;
    const Format& df = db->fmt;
    if (df.fourcc || df.Palettized() || df.CopyOnly() || df.zbuf || df.bpp < 16) return false;
    if (db->gpu && db->gpu->gpu != &dst->dd->GetGpu()) return false;
    const bool mapped = mirrorX || mirrorY || d.right - d.left != s.right - s.left || d.bottom - d.top != s.bottom - s.top;
    Gpu& gpu = dst->dd->GetGpu();
    GpuGuard l(gpu);
    IDirect3DDevice9* dev = gpu.Ensure();
    if (!dev) return false;
    FlushSprites(gpu);
    SpriteBatch& bt = BatchOf(gpu);
    if (bt.yuvPsFailed) return false;
    IDirect3DPixelShader9*& ps = bt.yuvPs[mapped ? 1 : 0][keyed ? 1 : 0];
    if (!ps) {
        std::vector<DWORD> code;
        BuildYuvBlitPs(mapped, keyed, &code);
        if (FAILED(dev->CreatePixelShader(code.data(), &ps))) {
            ps = nullptr;
            bt.yuvPsFailed = true;
            return false;
        }
    }
    if (mapped && !EnsureStretchMaps(dev, bt, clips)) {
        bt.yuvPsFailed = true;
        return false;
    }
    GpuSurf* dg = Gpu2dTarget(gpu, dev, dst);
    if (!dg) return false;
    if (!SyncGpuDirty(gpu, dev, dg, clips, keyed)) return false;
    IDirect3DTexture9* yuv[3] = {};
    if (!EnsureYuvTex(gpu, dev, src, yuv)) return false;
    gpu.CloseScene();
    bool ok = true;
    {
        QuadPass pass(gpu, dev, ps, mapped ? (D3DFVF_XYZRHW | D3DFVF_TEX2) : (D3DFVF_XYZRHW | D3DFVF_TEX1));
        pass.Target(dg->surf);
        for (int i = 0; i < 3; i++) pass.Texture(UINT(i), yuv[i], D3DTEXF_POINT);
        if (keyed) {
            uint8_t lo[3], hi[3];
            ExtractYuvKey(sb->fmt.fourCC, keyLo, &lo[0], &lo[1], &lo[2]);
            ExtractYuvKey(sb->fmt.fourCC, keyHi, &hi[0], &hi[1], &hi[2]);
            float mid[4] = {}, half[4] = {};
            for (int c = 0; c < 3; c++) {
                const float a = float(lo[c]) / 255.0f, b = float(std::max(lo[c], hi[c])) / 255.0f;
                const float h = (b - a) * 0.5f;
                mid[c] = -(a + h);
                half[c] = -h;
            }
            dev->SetPixelShaderConstantF(0, mid, 1);
            dev->SetPixelShaderConstantF(1, half, 1);
        }
        const float iw = 1.0f / float(sb->w), ih = 1.0f / float(sb->h);
        for (const RECT& c : clips) {
            if (mapped) {
                ok = DrawMappedQuad(pass, bt, sb->w, sb->h, d, s, c, mirrorX, mirrorY, 3);
            } else {
                const float x0 = float(c.left) - 0.5f, y0 = float(c.top) - 0.5f, x1 = float(c.right) - 0.5f,
                            y1 = float(c.bottom) - 0.5f;
                const float u0 = float(s.left + (c.left - d.left)) * iw, v0 = float(s.top + (c.top - d.top)) * ih;
                const float u1 = float(s.left + (c.right - d.left)) * iw, v1 = float(s.top + (c.bottom - d.top)) * ih;
                const float q[4][6] = {
                    {x0, y0, 0, 1, u0, v0}, {x1, y0, 0, 1, u1, v0}, {x0, y1, 0, 1, u0, v1}, {x1, y1, 0, 1, u1, v1}};
                ok = pass.DrawUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
            }
            if (dg->ms) dg->MsStale(c);
            if (!ok) break;
        }
    }
    if (!ok) return false;
    db->cpuStale = true;
    dg->serial = ++g_drawSerial;
    static bool logged;  // Gpu lock
    if (!logged) {
        logged = true;
        DD2D9_LOG("gpu2d: YUV video Blts decoded and drawn on the GPU");
    }
    return true;
}

}  // namespace dd2d9
