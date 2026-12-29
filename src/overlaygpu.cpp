// Overlays drawn on the GPU (OverlayGpu, PrepareOverlays, DrawOverlaysGpu; see overlay.h).
#include "overlayint.h"

#include "blitint.h"
#include "convert.h"
#include "fourcc.h"
#include "gpu.h"
#include "gpups.h"
#include "quadpass.h"

#include <algorithm>
#include <cstring>
#include <vector>

namespace dd2d9 {

// What an overlay's texels' alpha holds beyond its pixels' (OverlayLayer::TexelWeights): the
// decoding is current while it's the same.
struct TexelAlpha {
    const Buffer* surf = nullptr;
    unsigned serial = 0;
    float scale = 0, bias = 0, edge = -1;
    DWORD keyLo = 0, keyHi = 0;
    bool operator==(const TexelAlpha& o) const {
        return surf == o.surf && serial == o.serial && scale == o.scale && bias == o.bias && edge == o.edge &&
               keyLo == o.keyLo && keyHi == o.keyHi;
    }
};

static TexelAlpha TexelAlphaOf(const OverlayLayer* l) {
    TexelAlpha t;
    if (l->TexelWeights())
        t = {l->alphaSrcBuf, l->alphaSrcSerial, l->alphaScale, l->alphaBias, l->edgeAlpha, l->srcKey.dwColorSpaceLowValue,
             l->srcKey.dwColorSpaceHighValue};
    return t;
}

class OverlayGpu {
public:
    // Each overlay's pixels as prepared: the presenter thread's alone (PrepareOverlays, no lock;
    // DrawOverlaysGpu reads them). Plain YUV overlays keep raw L8 planes (Y, U, V) for the YUV
    // shader instead of decoding to A8R8G8B8 on the CPU.
    struct Layer {
        const Buffer* buf = nullptr;
        unsigned serial = 0;
        int w = 0, h = 0, cw = 0, ch = 0;
        bool yuv = false;
        PALETTEENTRY pal[256];       // (a palettized overlay's colours when decoded)
        int rows = -1;               // bob: the field of an interleaving surface decoded alone (-1: all)
        TexelAlpha texelAlpha;       // (the weights in argb's alpha: see TexelWeights)
        std::vector<uint32_t> argb;
        std::vector<uint8_t> plane[3];
        unsigned decoded = 0;        // which decoding argb / plane holds (0: none)
        // The destination alpha surface's alpha (in the texels' alpha), at its own size.
        const Buffer* destBuf = nullptr;
        unsigned destSerial = 0;
        int destW = 0, destH = 0;
        std::vector<uint32_t> destArgb;
        unsigned destDecoded = 0;
    };
    std::vector<Layer> layers;
    // Their textures: Gpu lock only (Release can come from the game's thread on a device reset).
    struct Tex {
        IDirect3DTexture9* tex = nullptr;
        IDirect3DTexture9* uv[2] = {};
        int w = 0, h = 0, cw = 0, ch = 0;
        bool yuv = false;
        unsigned uploaded = 0;  // the decoding it holds
        static bool AllocTex(IDirect3DDevice9* d, int tw, int th, D3DFORMAT fmt, IDirect3DTexture9** out) {
            if (SUCCEEDED(d->CreateTexture(tw, th, 1, D3DUSAGE_DYNAMIC, fmt, D3DPOOL_DEFAULT, out, nullptr))) return true;
            if (SUCCEEDED(d->CreateTexture(tw, th, 1, 0, fmt, D3DPOOL_MANAGED, out, nullptr))) return true;
            *out = nullptr;
            return false;
        }
        static bool UploadRows(IDirect3DTexture9* t, const void* src, int rowBytes, int rows) {
            D3DSURFACE_DESC sd;
            const DWORD lockFlag = (SUCCEEDED(t->GetLevelDesc(0, &sd)) && sd.Pool == D3DPOOL_DEFAULT) ? D3DLOCK_DISCARD : 0;
            D3DLOCKED_RECT lr;
            if (FAILED(t->LockRect(0, &lr, nullptr, lockFlag))) return false;
            for (int y = 0; y < rows; y++)
                memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch,
                       static_cast<const uint8_t*>(src) + size_t(y) * rowBytes, size_t(rowBytes));
            t->UnlockRect(0);
            return true;
        }
        bool HoldArgb(IDirect3DDevice9* d, const std::vector<uint32_t>& px, int pw, int ph, unsigned decoding) {
            if (yuv || !tex || w != pw || h != ph) {
                Release();
                if (!AllocTex(d, pw, ph, D3DFMT_A8R8G8B8, &tex)) return false;
                w = pw;
                h = ph;
                yuv = false;
            }
            if (uploaded != decoding && UploadRows(tex, px.data(), w * 4, h)) uploaded = decoding;
            return uploaded != 0;
        }
        bool HoldYuv(IDirect3DDevice9* d, const std::vector<uint8_t> (&planes)[3], int pw, int ph, int pcw, int pch,
                     unsigned decoding) {
            if (!yuv || !tex || !uv[0] || !uv[1] || w != pw || h != ph || cw != pcw || ch != pch) {
                Release();
                if (!AllocTex(d, pw, ph, D3DFMT_L8, &tex) || !AllocTex(d, pcw, pch, D3DFMT_L8, &uv[0]) ||
                    !AllocTex(d, pcw, pch, D3DFMT_L8, &uv[1])) {
                    Release();
                    return false;
                }
                w = pw;
                h = ph;
                cw = pcw;
                ch = pch;
                yuv = true;
            }
            if (uploaded != decoding) {
                if (UploadRows(tex, planes[0].data(), w, h) && UploadRows(uv[0], planes[1].data(), cw, ch) &&
                    UploadRows(uv[1], planes[2].data(), cw, ch))
                    uploaded = decoding;
            }
            return uploaded != 0;
        }
        void Release() {
            if (tex) tex->Release();
            for (IDirect3DTexture9*& t : uv)
                if (t) t->Release();
            *this = Tex();
        }
    };
    std::vector<Tex> texs, destTexs;  // each overlay's, and its destination alpha surface's
    unsigned decodings = 0;
    IDirect3DPixelShader9* ps = nullptr;
    IDirect3DPixelShader9* psYuv = nullptr;
    IDirect3DTexture9* frameTex = nullptr;
    UINT frameW = 0, frameH = 0;
    IDirect3DTexture9* gdiTex = nullptr;
    LONG gdiW = 0, gdiH = 0;
    unsigned gdiSeq = 0;
    bool failed = false;     // no pixel shaders: the CPU path from now on
    bool yuvFailed = false;  // L8 / YUV shader unavailable: fall back to CPU YUV decode

    unsigned NextDecoding() {
        if (++decodings == 0) decodings = 1;  // (0: none)
        return decodings;
    }
    void Release() {
        for (Tex& t : texs) t.Release();
        for (Tex& t : destTexs) t.Release();
        if (ps) ps->Release();
        if (psYuv) psYuv->Release();
        if (frameTex) frameTex->Release();
        if (gdiTex) gdiTex->Release();
        ps = psYuv = nullptr;
        frameTex = gdiTex = nullptr;
        frameW = frameH = 0;
        gdiW = gdiH = 0;
        gdiSeq = 0;
    }
};

OverlayGpu* NewOverlayGpu() { return new OverlayGpu; }
void DeleteOverlayGpu(OverlayGpu* g) { delete g; }
void ReleaseOverlayGpu(OverlayGpu* g) { g->Release(); }
bool OverlayGpuUsable(const OverlayGpu* g) { return !g->failed; }

// SourceWeight (overlay.cpp) of each pixel of the overlay's rows `first`, first + step ..., in the
// alpha of `argb`, its pixels as decoded.
static void WeighTexels(const OverlayLayer* l, uint32_t* argb, int first, int step) {
    const Buffer* const b = l->buf;
    const int w = b->w, h = b->h;
    // Edge blending: which pixels are the source key's, of the row above, this one and the one
    // below (none past the surface's edges).
    const bool edges = l->edgeAlpha >= 0;
    std::vector<uint8_t> keys(edges ? 3 * (size_t(w) + 2) : 0);
    uint8_t* keyed[3] = {};
    BlitKey key;
    if (edges) {
        for (int k = 0; k < 3; k++) keyed[k] = keys.data() + size_t(k) * (size_t(w) + 2) + 1;
        if (b->fmt.fourcc) {  // (compared as the colour they decode to; the keys don't see the alpha)
            key.on = true;
            key.mask = 0xFFFFFF;
            key.lo = key.hi = l->srcKeyArgb & 0xFFFFFF;
        } else {
            key = Masked({true, l->srcKey.dwColorSpaceLowValue, l->srcKey.dwColorSpaceHighValue}, b->fmt);
        }
    }
    const auto keyRow = [&](int y, uint8_t* out) {
        if (y >= h) memset(out, 0, size_t(w));
        else if (b->fmt.fourcc) KeyRow(key, reinterpret_cast<const uint8_t*>(argb + size_t(y) * w), 4, w, out);
        else KeyRow(key, b->Row(y), b->fmt.Bytes(), w, out);
    };
    if (edges) keyRow(first, keyed[1]);
    // The alpha surface's row and column for each of the overlay's, its whole area over the
    // overlay's (AlphaAt); a row of it read once.
    const Buffer* const a = l->alphaSrcBuf;
    std::vector<uint32_t> alpha(a ? w : 0), alphaRow(a && a->w != w ? a->w : 0);
    std::vector<int> columns(alphaRow.empty() ? 0 : w);
    for (int x = 0; x < int(columns.size()); x++) columns[x] = std::min(int(int64_t(2 * x + 1) * a->w / (2 * w)), a->w - 1);
    int read = -1;
    for (int y = first; y < h; y += step) {
        if (a) {
            const int ay = std::min(int(int64_t(2 * y + 1) * a->h / (2 * h)), a->h - 1);
            if (ay != read) {
                read = ay;
                AlphaRow(a->fmt, a->Row(ay), columns.empty() ? alpha.data() : alphaRow.data(), a->w);
                for (size_t x = 0; x < columns.size(); x++) alpha[x] = alphaRow[columns[x]];
            }
        }
        if (edges) keyRow(y + step, keyed[2]);
        WeightRow(argb + size_t(y) * w, w, a ? alpha.data() : nullptr, l->alphaScale, l->alphaBias, edges ? keyed : nullptr,
                  l->edgeAlpha);
        std::rotate(keyed, keyed + 1, keyed + 3);  // (this row is above the next, the one below the next itself)
    }
}

// Of an interleaving surface's pixels `w` wide, the lines of the field `rows` (`h` of them) alone.
static void KeepField(std::vector<uint32_t>* px, int w, int h, int rows) {
    for (int y = 0; y < h; y++) memmove(px->data() + size_t(y) * w, px->data() + size_t(2 * y + rows) * w, size_t(w) * 4);
    px->resize(size_t(w) * h);
}

void PrepareOverlays(OverlayGpu* g, const std::vector<OverlayLayer*>& layers, const Buffer* keyPrimary, const RECT& area,
                     const OverlayGdi* gdi) {
    if (g->layers.size() < layers.size()) g->layers.resize(layers.size());
    for (size_t i = 0; i < layers.size(); i++) {
        OverlayLayer* l = layers[i];
        OverlayGpu::Layer& c = g->layers[i];
        if (gdi && keyPrimary && (l->flags & DDOVER_KEYDESTOVERRIDE))
            l->unkeyed = !OverlayKeyShows(l, keyPrimary, area, gdi);
        // The destination alpha surface's alpha, as AlphaAt reads it, when it changed.
        const Buffer* a = l->alphaDestBuf;
        if (a && !(c.destDecoded && c.destBuf == a && c.destSerial == l->alphaDestSerial && c.destW == a->w &&
                   c.destH == a->h)) {
            c.destBuf = a;
            c.destSerial = l->alphaDestSerial;
            c.destW = a->w;
            c.destH = a->h;
            c.destArgb.resize(size_t(a->w) * a->h);
            for (int y = 0; y < a->h; y++) AlphaRow(a->fmt, a->Row(y), c.destArgb.data() + size_t(y) * a->w, a->w);
            c.destDecoded = g->NextDecoding();
        }
        const Buffer* b = l->buf;
        const bool pal8 = b->fmt.pal8;
        // (Bob's field of an interleaving surface: its lines alone, as the source rectangle has them.)
        const int rows = l->interleaved ? l->field : -1;
        const int h = rows >= 0 ? (b->h - rows + 1) / 2 : b->h;
        const bool wantYuv = (b->fmt.Yuv() || b->fmt.Planar()) && !(b->w & 1) && (!b->fmt.Planar() || !(b->h & 1)) &&
                             !l->TexelWeights() && !g->yuvFailed;
        const TexelAlpha texelAlpha = TexelAlphaOf(l);
        if (c.decoded && c.buf == b && c.serial == l->serial && c.w == b->w && c.h == h && c.rows == rows &&
            c.yuv == wantYuv && c.texelAlpha == texelAlpha && (!pal8 || memcmp(c.pal, l->pal, sizeof(c.pal)) == 0))
            continue;
        c.buf = b;
        c.serial = l->serial;
        c.w = b->w;
        c.h = h;
        c.rows = rows;
        c.yuv = wantYuv;
        c.texelAlpha = texelAlpha;
        if (pal8) memcpy(c.pal, l->pal, sizeof(c.pal));
        if (wantYuv) {
            c.cw = (b->w + 1) / 2;
            c.ch = (b->fmt.Planar() && rows < 0) ? (b->h + 1) / 2 : h;
            c.plane[0].resize(size_t(c.w) * c.h);
            c.plane[1].resize(size_t(c.cw) * c.ch);
            c.plane[2].resize(size_t(c.cw) * c.ch);
            ExtractYuvPlanes(b, rows, c.plane[0].data(), c.w, c.plane[1].data(), c.cw, c.plane[2].data(), c.cw);
        } else {
            c.argb.resize(size_t(b->w) * b->h);
            if (b->fmt.fourcc) {
                DecodeFourCC(b, reinterpret_cast<uint8_t*>(c.argb.data()), LONG(b->w) * 4);
            } else {
                const RowConverter conv(b->fmt, l->pal);
                for (int y = 0; y < b->h; y++) conv.Run(b->Row(y), c.argb.data() + size_t(y) * b->w, b->w);
            }
            // The weights in the texels' alpha (the shader takes them as they are), the field's lines alone.
            if (l->TexelWeights()) WeighTexels(l, c.argb.data(), std::max(rows, 0), rows >= 0 ? 2 : 1);
            if (rows >= 0) KeepField(&c.argb, b->w, h, rows);
        }
        c.decoded = g->NextDecoding();
    }
}

// The overlays' pixels that changed, and their destination alpha surfaces', into their textures.
static void UploadLayers(OverlayGpu* g, IDirect3DDevice9* d, const std::vector<OverlayLayer*>& layers) {
    for (size_t i = 0; i < layers.size(); i++) {
        OverlayGpu::Layer& c = g->layers[i];
        if (c.decoded) {
            if (c.yuv) {
                if (!g->yuvFailed && !g->texs[i].HoldYuv(d, c.plane, c.w, c.h, c.cw, c.ch, c.decoded)) g->yuvFailed = true;
                if (g->yuvFailed) {
                    // No L8 textures, or no shader for them (this layer's or one before it): decoded
                    // here for this frame, by PrepareOverlays from the next on.
                    c.yuv = false;
                    c.argb.resize(size_t(c.buf->w) * c.buf->h);
                    DecodeFourCC(c.buf, reinterpret_cast<uint8_t*>(c.argb.data()), LONG(c.buf->w) * 4);
                    if (c.rows >= 0) KeepField(&c.argb, c.w, c.h, c.rows);
                    c.decoded = g->NextDecoding();
                    g->texs[i].HoldArgb(d, c.argb, c.w, c.h, c.decoded);
                }
            } else {
                g->texs[i].HoldArgb(d, c.argb, c.w, c.h, c.decoded);
            }
        }
        if (layers[i]->alphaDestBuf && c.destDecoded) g->destTexs[i].HoldArgb(d, c.destArgb, c.destW, c.destH, c.destDecoded);
    }
}

// The frame as converted, for the destination key (point sampled, its own pixels).
static void HoldFrame(OverlayGpu* g, IDirect3DDevice9* d, IDirect3DSurface9* keySrc, const RECT& keyRect) {
    const UINT fw = UINT(keyRect.right - keyRect.left), fh = UINT(keyRect.bottom - keyRect.top);
    if (!g->frameTex || g->frameW != fw || g->frameH != fh) {
        if (g->frameTex) g->frameTex->Release();
        g->frameTex = nullptr;
        if (FAILED(d->CreateTexture(fw, fh, 1, D3DUSAGE_RENDERTARGET, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &g->frameTex, nullptr)))
            g->frameTex = nullptr;
        g->frameW = fw;
        g->frameH = fh;
    }
    IDirect3DSurface9* level = nullptr;
    if (g->frameTex && SUCCEEDED(g->frameTex->GetSurfaceLevel(0, &level))) {
        d->StretchRect(keySrc, &keyRect, level, nullptr, D3DTEXF_POINT);
        level->Release();
    }
}

// What GDI drew over the frame, for the destination key.
static void HoldGdi(OverlayGpu* g, IDirect3DDevice9* d, const OverlayGdi* gdi, unsigned gdiSeq) {
    if (g->gdiTex && g->gdiW == gdi->w && g->gdiH == gdi->h && g->gdiSeq == gdiSeq) return;
    if (!g->gdiTex || g->gdiW != gdi->w || g->gdiH != gdi->h) {
        if (g->gdiTex) g->gdiTex->Release();
        g->gdiTex = nullptr;
        if (FAILED(d->CreateTexture(gdi->w, gdi->h, 1, D3DUSAGE_DYNAMIC, D3DFMT_X8R8G8B8, D3DPOOL_DEFAULT, &g->gdiTex, nullptr)))
            g->gdiTex = nullptr;
        g->gdiW = gdi->w;
        g->gdiH = gdi->h;
    }
    D3DLOCKED_RECT lr;
    if (g->gdiTex && SUCCEEDED(g->gdiTex->LockRect(0, &lr, nullptr, D3DLOCK_DISCARD))) {
        for (LONG y = 0; y < gdi->h; y++)
            memcpy(static_cast<uint8_t*>(lr.pBits) + size_t(y) * lr.Pitch, gdi->px + size_t(y) * gdi->w, size_t(gdi->w) * 4);
        g->gdiTex->UnlockRect(0);
        g->gdiSeq = gdiSeq;
    }
}

// How a layer is drawn this frame.
struct LayerLook {
    bool srcKeyed, destKeyed;
    bool byGdi;      // (destKeyed: by what GDI drew too)
    bool destAlpha;  // weighted by its destination alpha surface's texture
};

// The shader's constants for a layer: its keys, colours and weight.
static void SendLayer(IDirect3DDevice9* d, const OverlayLayer* l, const LayerLook& look, const uint8_t (*keyGamma)[256]) {
    const auto [srcKeyed, destKeyed, byGdi, destAlpha] = look;
    // A key from lo to hi, as its middle (negated) and half its width (negated); a channel's
    // high end below its low one taken as the low one, as on the CPU (Masked).
    auto key = [](uint32_t lo, uint32_t hi, float* mid, float* half) {
        for (int ch = 0; ch < 3; ch++) {
            const float a = float((lo >> (16 - 8 * ch)) & 255) / 255.0f, b = float((hi >> (16 - 8 * ch)) & 255) / 255.0f;
            const float h = b > a ? (b - a) / 2 : 0.0f;
            mid[ch] = -(a + h);
            half[ch] = -h;
        }
        mid[3] = half[3] = 0;
    };
    auto gamma = [&](uint32_t v) {
        return keyGamma ? (uint32_t(keyGamma[0][(v >> 16) & 255]) << 16) | (uint32_t(keyGamma[1][(v >> 8) & 255]) << 8) |
                              keyGamma[2][v & 255]
                        : v;
    };
    float k[9][4] = {};  // (c4: the shader's own)
    key(l->srcKeyArgb, l->srcKeyHiArgb, k[0], k[6]);
    key(gamma(l->destKeyArgb), gamma(l->destKeyHiArgb), k[1], k[7]);
    key(l->destKeyArgb, l->destKeyHiArgb, k[5], k[8]);
    k[2][0] = byGdi ? 0.0f : 10.0f;
    k[2][1] = destKeyed ? 1.0f : 0.0f;
    k[2][2] = -l->destEps;
    k[3][1] = -0.5f / 255.0f;
    k[3][2] = srcKeyed ? 1.0f : 0.0f;
    d->SetPixelShaderConstantF(0, &k[0][0], 4);
    d->SetPixelShaderConstantF(5, k[5], 4);
    d->SetPixelShaderConstantF(9, &l->color.m[0][0], 3);
    // The weight: the texel's alpha by the layer's scale and bias (as it is where the decoding
    // put the weights there), times the destination's factor: 1 - s3's alpha (with NEG, s3's
    // alpha), or without a destination alpha surface the constant's.
    const bool texelWeights = l->TexelWeights();
    const float alpha[2][4] = {{texelWeights ? 1.0f : l->alphaScale, texelWeights ? 0.0f : l->alphaBias, 0, 0},
                               {destAlpha ? (l->alphaDestNeg ? 1.0f : -1.0f) : 0.0f,
                                destAlpha ? (l->alphaDestNeg ? 0.0f : 1.0f) : l->alphaDest, 0, 0}};
    d->SetPixelShaderConstantF(12, alpha[0], 2);
}

// The visible part of a layer (`vis`, of the frame's part `src`) where `dst` of the back buffer
// shows it. c: its texture.
static void DrawLayer(QuadPass& pass, const OverlayLayer* l, const OverlayGpu::Tex& c, const RECT& vis, const RECT& src,
                      const RECT& dst) {
    const LONG sw = src.right - src.left, sh = src.bottom - src.top;
    const float kx = float(dst.right - dst.left) / float(sw), ky = float(dst.bottom - dst.top) / float(sh);
    // Where the visible part goes in the back buffer, and the coordinates at its corners.
    const float x0 = float(dst.left) + float(vis.left - src.left) * kx - 0.5f;
    const float y0 = float(dst.top) + float(vis.top - src.top) * ky - 0.5f;
    const float x1 = float(dst.left) + float(vis.right - src.left) * kx - 0.5f;
    const float y1 = float(dst.top) + float(vis.bottom - src.top) * ky - 0.5f;
    const float osw = float(l->src.right - l->src.left), osh = float(l->src.bottom - l->src.top);
    const float odw = float(l->dst.right - l->dst.left), odh = float(l->dst.bottom - l->dst.top);
    auto ou = [&](LONG x) {
        const float t = float(x - l->dst.left) * osw / odw;
        return ((l->ddfx & DDOVERFX_MIRRORLEFTRIGHT) ? float(l->src.right) - t : float(l->src.left) + t) / float(c.w);
    };
    auto ov = [&](LONG y) {
        const float t = float(y - l->dst.top) * osh / odh - l->BobShift();
        return ((l->ddfx & DDOVERFX_MIRRORUPDOWN) ? float(l->src.bottom) - t : float(l->src.top) + t) / float(c.h);
    };
    const float u0 = ou(vis.left), u1 = ou(vis.right), v0 = ov(vis.top), v1 = ov(vis.bottom);
    const float f0 = float(vis.left - src.left) / float(sw), f1 = float(vis.right - src.left) / float(sw);
    const float g0 = float(vis.top - src.top) / float(sh), g1 = float(vis.bottom - src.top) / float(sh);
    // (The destination alpha surface: over the whole primary.)
    const float a0 = float(vis.left) / float(l->destW), a1 = float(vis.right) / float(l->destW);
    const float b0 = float(vis.top) / float(l->destH), b1 = float(vis.bottom) / float(l->destH);
    const float q[4][10] = {{x0, y0, 0, 1, u0, v0, f0, g0, a0, b0}, {x1, y0, 0, 1, u1, v0, f1, g0, a1, b0},
                            {x0, y1, 0, 1, u0, v1, f0, g1, a0, b1}, {x1, y1, 0, 1, u1, v1, f1, g1, a1, b1}};
    pass.DrawUP(D3DPT_TRIANGLESTRIP, 2, q, sizeof(q[0]));
}

bool DrawOverlaysGpu(OverlayGpu* g, Gpu& gpu, IDirect3DDevice9* d, const std::vector<OverlayLayer*>& layers,
                     IDirect3DSurface9* bb, const RECT& src, const RECT& dst, IDirect3DSurface9* keySrc,
                     const RECT& keyRect, const OverlayGdi* gdi, unsigned gdiSeq, const uint8_t (*keyGamma)[256]) {
    if (g->failed) return false;
    if (!g->ps) {
        std::vector<DWORD> code;
        BuildOverlayPs(false, &code);
        if (FAILED(d->CreatePixelShader(code.data(), &g->ps))) g->ps = nullptr;
        if (!g->ps) {
            g->failed = true;
            DD2D9_LOG("overlays: no pixel shader for them: laid over the frame on the CPU");
            return false;
        }
    }
    const LONG sw = src.right - src.left, sh = src.bottom - src.top;
    if (sw <= 0 || sh <= 0 || g->layers.size() < layers.size()) return true;
    if (g->texs.size() < layers.size()) g->texs.resize(layers.size());
    if (g->destTexs.size() < layers.size()) g->destTexs.resize(layers.size());
    gpu.CloseScene();  // (StretchRect, uploads: outside a scene)
    bool anyYuv = false;
    for (size_t i = 0; i < layers.size(); i++) anyYuv |= g->layers[i].decoded && g->layers[i].yuv;
    if (anyYuv && !g->psYuv && !g->yuvFailed) {
        std::vector<DWORD> code;
        BuildOverlayPs(true, &code);
        if (FAILED(d->CreatePixelShader(code.data(), &g->psYuv))) g->psYuv = nullptr;
        g->yuvFailed = !g->psYuv;
    }
    UploadLayers(g, d, layers);
    bool anyDest = false;
    for (const OverlayLayer* l : layers) anyDest |= (l->flags & DDOVER_KEYDESTOVERRIDE) && !l->unkeyed;
    if (anyDest && keySrc) HoldFrame(g, d, keySrc, keyRect);
    const bool useGdi = anyDest && gdi && gdi->px && gdi->w == sw && gdi->h == sh;
    if (useGdi) HoldGdi(g, d, gdi, gdiSeq);
    QuadPass pass(gpu, d, g->ps, D3DFVF_XYZRHW | D3DFVF_TEX3);  // (t0, t1, t2: two coordinates each)
    pass.Target(bb);
    IDirect3DPixelShader9* boundPs = g->ps;
    for (size_t i = 0; i < layers.size(); i++) {
        const OverlayLayer* l = layers[i];
        const OverlayGpu::Tex& c = g->texs[i];
        RECT vis;
        if (!c.tex || !c.uploaded || !IntersectRect(&vis, &l->dst, &src)) continue;
        IDirect3DPixelShader9* needPs = (c.yuv && g->psYuv) ? g->psYuv : g->ps;
        if (needPs != boundPs) {
            d->SetPixelShader(needPs);
            boundPs = needPs;
        }
        const OverlayGpu::Tex& da = g->destTexs[i];
        LayerLook look;
        look.srcKeyed = (l->flags & DDOVER_KEYSRCOVERRIDE) != 0;
        look.destKeyed = (l->flags & DDOVER_KEYDESTOVERRIDE) && !l->unkeyed && g->frameTex;
        look.byGdi = look.destKeyed && useGdi && g->gdiTex;
        look.destAlpha = l->alphaDestBuf && da.tex && da.uploaded;
        // (Point sampled when source-keyed: a key blurred by filtering would fringe.)
        const D3DTEXTUREFILTERTYPE filt = look.srcKeyed ? D3DTEXF_POINT : D3DTEXF_LINEAR;
        pass.Texture(0, c.tex, filt);
        pass.Texture(1, look.destKeyed ? static_cast<IDirect3DBaseTexture9*>(g->frameTex) : c.tex);
        pass.Texture(2, look.byGdi ? static_cast<IDirect3DBaseTexture9*>(g->gdiTex) : c.tex);
        pass.Texture(3, look.destAlpha ? da.tex : c.tex);
        if (c.yuv) {
            pass.Texture(4, c.uv[0], filt);
            pass.Texture(5, c.uv[1], filt);
        }
        SendLayer(d, l, look, keyGamma);
        // (Blended by its weight, the shader's alpha, unless it has none.)
        pass.State(D3DRS_ALPHABLENDENABLE, !l->Opaque());
        if (!l->Opaque()) {
            pass.State(D3DRS_SRCBLEND, D3DBLEND_SRCALPHA);
            pass.State(D3DRS_DESTBLEND, D3DBLEND_INVSRCALPHA);
            pass.State(D3DRS_BLENDOP, D3DBLENDOP_ADD);
        }
        DrawLayer(pass, l, c, vis, src, dst);
    }
    gpu.CloseScene();
    return true;
}

}  // namespace dd2d9
