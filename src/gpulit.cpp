// Untransformed vertices transformed, lit and fogged by a vertex
// shader with XP's lighting models (Direct3D 3/5, 6 and 7), and transformed vertices' fix-ups
// in another; for the fixed pixel pipeline.
#include "gpuint.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace dd2d9 {

// vs_2_0, assembled from tools/gpulit/lit.vsa by tools/gpulit/vsasm.cpp.
static const DWORD kLitVs[] = {
#include "gpulit_lit.inc"
};
// vs_2_0, assembled from tools/gpulit/tl.vsa the same way.
static const DWORD kTlVs[] = {
#include "gpulit_tl.inc"
};

void GpuContext::Impl::SetVs(const DWORD* code, IDirect3DVertexShader9** vs) {
    if (*vs) return;
    if (FAILED(dev->CreateVertexShader(code, vs))) {
        *vs = nullptr;
        static bool logged;
        if (!logged) {
            logged = true;
            DD2D9_LOG("Direct3D: CreateVertexShader failed: vertices transformed and lit on the CPU");
        }
    }
}

// What the device was last given (UseVs, VsConst*): valid for `dev` while the epoch holds.
// (Every caller holds g_lock and the Gpu lock.)
namespace {
struct VsCache {
    IDirect3DDevice9* dev = nullptr;
    LONG epoch = -1;
    bool known = false;  // vs, c, b, i0 below are the device's
    IDirect3DVertexShader9* vs = nullptr;
    float c[256][4] = {};
    bool cSet[256] = {};
    BOOL b[16] = {};
    bool bSet = false;
    int i0[4] = {};
    bool iSet = false;
};
VsCache g_vsCache;

VsCache& CacheFor(IDirect3DDevice9* dev) {
    VsCache& k = g_vsCache;
    if (k.dev != dev || k.epoch != g_deviceStateEpoch || !k.known) {
        k.dev = dev;
        k.epoch = g_deviceStateEpoch;
        k.known = true;
        k.vs = reinterpret_cast<IDirect3DVertexShader9*>(-1);  // (unknown: set the first time)
        memset(k.cSet, 0, sizeof k.cSet);
        k.bSet = k.iSet = false;
    }
    return k;
}
}  // namespace

void GpuContext::Impl::UseVs(IDirect3DVertexShader9* vs) {
    VsCache& k = CacheFor(dev);
    if (k.vs == vs) return;
    dev->SetVertexShader(vs);
    k.vs = vs;
}

void GpuContext::Impl::VsConstF(UINT start, const float* data, UINT count) {
    VsCache& k = CacheFor(dev);
    if (start + count > 256) return;
    bool same = true;
    for (UINT i = 0; i < count && same; i++) same = k.cSet[start + i] && !memcmp(k.c[start + i], data + i * 4, 16);
    if (same) return;
    dev->SetVertexShaderConstantF(start, data, count);
    memcpy(k.c[start], data, size_t(count) * 16);
    for (UINT i = 0; i < count; i++) k.cSet[start + i] = true;
}

void GpuContext::Impl::VsConstB(const BOOL* data) {
    VsCache& k = CacheFor(dev);
    if (k.bSet && !memcmp(k.b, data, sizeof k.b)) return;
    dev->SetVertexShaderConstantB(0, data, 16);
    memcpy(k.b, data, sizeof k.b);
    k.bSet = true;
}

void GpuContext::Impl::VsConstI0(const int* data) {
    VsCache& k = CacheFor(dev);
    if (k.iSet && !memcmp(k.i0, data, sizeof k.i0)) return;
    dev->SetVertexShaderConstantI(0, data, 1);
    memcpy(k.i0, data, sizeof k.i0);
    k.iSet = true;
}

bool GpuContext::Impl::TlVs() {
    SetVs(kTlVs, &tlVs);
    return tlVs != nullptr;
}

// The clip space a viewport rectangle r (x, y, width, height) maps, made the D3D9 viewport's
// (vpSent: the part of it within the target), alternatepixelcenter's half pixel in it:
// screen x = r.x + (x / w + 1) r.w / 2 for both, solved for D3D9's; y alike, downwards.
static void ToSentClip(const float* m, const float* r, const D3DVIEWPORT9& s, bool shift, float* out) {
    const double sw = std::max<DWORD>(s.Width, 1), sh = std::max<DWORD>(s.Height, 1);
    const double ax = r[2] / sw, bx = (2.0 * (r[0] - double(s.X)) + r[2]) / sw - 1.0 - (shift ? 1.0 / sw : 0.0);
    const double ay = r[3] / sh, by = 1.0 - (2.0 * (r[1] - double(s.Y)) + r[3]) / sh + (shift ? 1.0 / sh : 0.0);
    for (int i = 0; i < 4; i++) {
        const float* row = m + i * 4;
        out[i * 4 + 0] = float(row[0] * ax + row[3] * bx);
        out[i * 4 + 1] = float(row[1] * ay + row[3] * by);
        out[i * 4 + 2] = row[2];
        out[i * 4 + 3] = row[3];
    }
}

static void Issue(IDirect3DDevice9* dev, DWORD primType, const void* verts, UINT stride, UINT vertexCount,
                  const WORD* indices, UINT indexCount, UINT primCount) {
    if (indices) {
        WORD lo, hi;
        IndexRangeOf(indices, indexCount, &lo, &hi);
        if (lo > hi || hi >= vertexCount) return;
        dev->DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE(primType), lo, UINT(hi - lo) + 1, primCount, indices, D3DFMT_INDEX16,
                                    verts, stride);
    } else {
        dev->DrawPrimitiveUP(D3DPRIMITIVETYPE(primType), primCount, verts, stride);
    }
}

bool GpuContext::DrawLit(const LitParams& lp, DWORD primType, DWORD fvf, const void* verts, UINT stride,
                         UINT vertexCount, const WORD* indices, UINT indexCount, UINT primCount, bool zEnabled) {
    Impl& p = *p_;
    if (!p.dev || !primCount || !verts || !vertexCount) return true;
    if (p.wEmulate || lp.nLights > kLitMaxLights) return false;  // (the depth from rhw: Draw's)
    // Table fog: D3D9 takes its depth from the projection it has (Direct3D 3-6: the stand-in,
    // SetFogProjection), w for a perspective one, the same w as the transformed vertices'
    // draw; z for the rest, where the shader's w is 1, so a D3D9 that takes z before the
    // division by w gets the same. Not Direct3D 7's z (DXVK takes w for every vertex shader,
    // z for its own pipeline): drawn the usual way.
    // (With gpups the pixel shader fogs, from the depth this shader gives it: any.)
    if (p.TableFogDepth() == 0 && p.fogWSet < 0 && !g_config.gpuPs) return false;
    p.SetVs(kLitVs, &p.litVs);
    if (!p.litVs) return false;
    p.flat2d = false;
    if (!p.BindTargets(false, false) || p.vpEmpty) return true;
    p.BindTextures();
    if (MsaaType(p.gpu, p.dev) != D3DMULTISAMPLE_NONE) p.ClampCutouts(fvf, verts, stride, vertexCount);
    IDirect3DVertexDeclaration9* decl = p.Decl(fvf);
    if (!decl) return true;
    if (decl != p.gpu.lastDecl || p.gpu.lastDeclEpoch != g_deviceStateEpoch) {
        p.dev->SetVertexDeclaration(decl);
        p.gpu.lastDecl = decl;
        p.gpu.lastDeclEpoch = g_deviceStateEpoch;
    }
    p.DepthStates(zEnabled);
    if (p.gameClipping != p.clippingSet) {
        p.dev->SetRenderState(D3DRS_CLIPPING, p.gameClipping);
        p.clippingSet = p.gameClipping;
    }
    float c[23][4];
    const float vpRect[4] = {float(p.vp.X), float(p.vp.Y), float(p.vp.Width), float(p.vp.Height)};
    ToSentClip(lp.toClip, lp.rectFromVp ? vpRect : lp.rect, p.vpSent, g_config.pixelCenter, &c[0][0]);
    memcpy(&c[4][0], lp.c, sizeof lp.c);
    BOOL b[16];
    memcpy(b, lp.b, sizeof b);
    b[14] = lp.nLights != 0;
    b[15] = p.UsePs(true, true);  // (gpups: its table fog's depth, in oT7)
    p.UseVs(p.litVs);
    p.VsConstF(0, &c[0][0], 23);
    if (lp.nLights) p.VsConstF(24, &lp.lights[0][0], lp.nLights * 8);
    const int count[4] = {int(lp.nLights), 0, 8, 0};
    p.VsConstI0(count);
    p.VsConstB(b);
    if (TracingFrame())
        DD2D9_LOG("drawtrace: prim %lu x%u v%u fvf 0x%lx LIT (vertex shader) lights %u lit %d spec %d fog %d%s", primType,
                  primCount, vertexCount, fvf, lp.nLights, lp.b[0], lp.b[1], lp.b[5], p.FogTrace().s);
    static bool logged[2];  // (g_lock held)
    if (!logged[lp.rectFromVp]) {
        logged[lp.rectFromVp] = true;
        DD2D9_LOG("Direct3D: %s transformed and lit by a vertex shader (gpumesh, gpulights)",
                  lp.rectFromVp ? "Direct3D 7 draws with more than 8 lights (or with table fog, gpups)"
                                 : "Direct3D 3-6 untransformed vertices");
    }
    p.gpu.OpenScene();
    Issue(p.dev, primType, verts, stride, vertexCount, indices, indexCount, primCount);
    p.Drawn(zEnabled, false, RECT{});  // (the shader stays bound: Draw takes it off, UseVs)
    return true;
}

}  // namespace dd2d9
