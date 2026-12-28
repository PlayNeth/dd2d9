// Untransformed vertices transformed, lit and fogged by a vertex
// shader with XP's lighting models (Direct3D 3/5, 6 and 7), and transformed vertices' fix-ups
// in another; for the fixed pixel pipeline.
#include "gpucontextimpl.h"
#include "gpusurf.h"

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

void GpuContext::Impl::SetVs(const DWORD* code, IDirect3DVertexShader9** vs, bool* refused) {
    if (*vs || (refused && *refused)) return;
    if (FAILED(dev->CreateVertexShader(code, vs))) {
        if (refused) *refused = true;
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
    VsCache& had = CacheFor(dev);
    if (had.vs == vs) return;
    dev->SetVertexShader(vs);
    had.vs = vs;
}

void GpuContext::Impl::VsConstF(UINT start, const float* data, UINT count) {
    VsCache& had = CacheFor(dev);
    if (start + count > 256) return;
    bool same = true;
    for (UINT i = 0; i < count && same; i++) same = had.cSet[start + i] && !memcmp(had.c[start + i], data + i * 4, 16);
    if (same) return;
    dev->SetVertexShaderConstantF(start, data, count);
    memcpy(had.c[start], data, size_t(count) * 16);
    for (UINT i = 0; i < count; i++) had.cSet[start + i] = true;
}

void GpuContext::Impl::VsConstB(const BOOL* data) {
    VsCache& had = CacheFor(dev);
    if (had.bSet && !memcmp(had.b, data, sizeof had.b)) return;
    dev->SetVertexShaderConstantB(0, data, 16);
    memcpy(had.b, data, sizeof had.b);
    had.bSet = true;
}

void GpuContext::Impl::VsConstI0(const int* data) {
    VsCache& had = CacheFor(dev);
    if (had.iSet && !memcmp(had.i0, data, sizeof had.i0)) return;
    dev->SetVertexShaderConstantI(0, data, 1);
    memcpy(had.i0, data, sizeof had.i0);
    had.iSet = true;
}

bool GpuContext::Impl::TlVs() {
    SetVs(kTlVs, &tlVs, &tlVsFailed);
    return tlVs != nullptr;
}

// The clip space a viewport rectangle r (x, y, width, height) maps, made the D3D9 viewport's
// (vpSent: the part of it within the target), PixelShift's pixels in it:
// screen x = r.x + (x / w + 1) r.w / 2 for both, solved for D3D9's (x' = ax x + bx w); y alike,
// downwards.
namespace {
struct SentClip {
    double ax, bx, ay, by;
    SentClip(const float* r, const D3DVIEWPORT9& s, double shift) {
        const double sw = std::max<DWORD>(s.Width, 1), sh = std::max<DWORD>(s.Height, 1);
        ax = r[2] / sw, bx = (2.0 * (r[0] - double(s.X)) + r[2]) / sw - 1.0 + 2.0 * shift / sw;
        ay = r[3] / sh, by = 1.0 - (2.0 * (r[1] - double(s.Y)) + r[3]) / sh - 2.0 * shift / sh;
    }
};
}  // namespace

static void ToSentClip(const float* m, const SentClip& k, float* out) {
    for (int i = 0; i < 4; i++) {
        const float* row = m + i * 4;
        out[i * 4 + 0] = float(row[0] * k.ax + row[3] * k.bx);
        out[i * 4 + 1] = float(row[1] * k.ay + row[3] * k.by);
        out[i * 4 + 2] = row[2];
        out[i * 4 + 3] = row[3];
    }
}

// A plane of that clip space in the sent one: the same dot product with the same points.
static void PlaneToSentClip(const float* p, const SentClip& k, float* out) {
    const double x = p[0] / k.ax, y = p[1] / k.ay;
    out[0] = float(x), out[1] = float(y), out[2] = p[2], out[3] = float(p[3] - x * k.bx - y * k.by);
}

IDirect3DVertexShader9* GpuContext::Impl::LitVariant(const LitKey& key) {
    if (IDirect3DVertexShader9* const* const known = litVariants.Find(key)) return *known;
    std::vector<DWORD> code;
    IDirect3DVertexShader9* vs = nullptr;
    IDirect3DVertexShader9*& slot = litVariants.Add(key, nullptr);
    if (BuildLitVariant(kLitVs, key, &code)) SetVs(code.data(), &vs);
    DD2D9_LOG("Direct3D: a lighting vertex shader for %d blended matrices and %d texture stages (0x%04x): %s",
              key.blend ? key.blend + 1 : 0, key.stages, key.on, vs ? "made" : "none, drawn without it");
    return slot = vs;
}

void GpuContext::Impl::GamePlanes() {
    for (DWORD i = 0; i < 6; i++)
        if (planesSent & (1u << i)) dev->SetClipPlane(i, planes[i]);
    planesSent = 0;
}

bool GpuContext::DrawLit(const LitParams& lp, DWORD primType, DWORD fvf, const void* verts, UINT stride,
                         UINT vertexCount, const WORD* indices, UINT indexCount, UINT primCount, bool zEnabled,
                         const VbRef* vb) {
    Impl& p = *p_;
    if (!p.dev || !primCount || !verts || !vertexCount) return true;
    LitKey* const variant = lp.variant;
    if (lp.nLights > (variant ? kLitVariantLights : kLitMaxLights)) return false;
    if (p.wEmulate && !p.wProj) return false;
    p.EndFogStandIn();
    // Table fog: D3D9 takes its depth from the projection it has (Direct3D 3-6: the stand-in,
    // SetFogProjection), w for a perspective one, the same w as the transformed vertices'
    // draw; z for the rest, where the shader's w is 1, so a D3D9 that takes z before the
    // division by w gets the same. Not Direct3D 7's z (DXVK takes w for every vertex shader,
    // z for its own pipeline): drawn the usual way.
    // (With gpups the pixel shader fogs, from the depth this shader gives it: any.)
    if (p.TableFogDepth() == 0 && p.fogWSet < 0 && !g_config.gpuPs) return false;
    if (variant) {
        variant->on = 0;
        for (int i = 0; i < 14; i++) variant->on = uint16_t(variant->on | (lp.b[i] ? 1 << i : 0));
    } else {
        p.SetVs(kLitVs, &p.litVs, &p.litVsFailed);
    }
    IDirect3DVertexShader9* const vs = variant ? p.LitVariant(*variant) : p.litVs;
    if (!vs) return false;
    p.flat2d = false;
    if (!p.BindTargets(false, false) || p.vpEmpty) return true;
    p.BindTextures();
    BOOL b[16];
    memcpy(b, lp.b, sizeof b);
    b[14] = lp.nLights != 0;
    b[15] = p.UsePs(true, true, variant != nullptr);  // (gpups: its table fog's depth, in oT7)
    if (!p.psBound) {
        if (p.TableFogDepth() == 0 && p.fogWSet < 0) return false;
        for (DWORD s = 0; s < 8 && p.tss[s][D3DTSS_COLOROP] != D3DTOP_DISABLE; s++)
            if (p.tss[s][D3DTSS_TEXCOORDINDEX] != s ||
                (p.tss[s][D3DTSS_TEXTURETRANSFORMFLAGS] & D3DTTFF_PROJECTED))
                return false;
    }
    if (p.wEmulate) p.wMixed = true;
    if (MsaaType(p.gpu, p.dev) != D3DMULTISAMPLE_NONE) p.ClampCutouts(fvf, verts, stride, vertexCount);
    IDirect3DVertexDeclaration9* decl = p.Decl(fvf);
    if (!decl) return true;
    p.UseDecl(decl);
    p.DepthStates(zEnabled);
    p.SetClipping(p.gameClipping);
    float c[23][4];
    const float vpRect[4] = {float(p.vp.X), float(p.vp.Y), float(p.vp.Width), float(p.vp.Height)};
    const SentClip sent(lp.rectFromVp ? vpRect : lp.rect, p.vpSent, p.PixelShift());
    ToSentClip(lp.toClip, sent, &c[0][0]);
    memcpy(&c[4][0], lp.c, sizeof lp.c);
    c[11][1] = lp.b[12] ? 1.0f : 0.0f;  // (the specular alpha the material's)
    if (!lp.b[6] && !lp.b[7] && !lp.b[8]) c[22][1] = 1e30f, c[22][3] = 1.0f;  // (no such fog: none, from lit.vsa's linear one)
    p.UseVs(vs);
    if (variant) {
        if (variant->blend) {
            p.VsConstF(kLitWorlds, &lp.worlds[0][0], (variant->blend + 1u) * 4);
            p.VsConstF(kLitNormals, &lp.normals[0][0], (variant->blend + 1u) * 3);
        }
        if (lp.texture) p.VsConstF(kLitTexture, &lp.texture[0][0], variant->stages * 4u);
    }
    p.VsConstF(0, &c[0][0], 23);
    if (lp.nLights) p.VsConstF(24, &lp.lights[0][0], lp.nLights * 8);
    const int count[4] = {int(lp.nLights), 0, 8, 0};
    p.VsConstI0(count);
    p.VsConstB(b);
    if (TracingFrame())
        DD2D9_LOG("drawtrace: prim %lu x%u v%u fvf 0x%lx LIT (vertex shader) lights %u lit %d spec %d fog %d%s", primType,
                  primCount, vertexCount, fvf, lp.nLights, lp.b[0], lp.b[1], lp.b[5], p.FogTrace().s);
    // With a vertex shader D3D9 takes the user clip planes in clip space: the sent one's.
    for (DWORD i = 0; i < 6; i++) {
        if (!(lp.planes & (1u << i))) continue;
        float plane[4];
        PlaneToSentClip(lp.plane[i], sent, plane);
        p.dev->SetClipPlane(i, plane);
        p.planesSent |= 1u << i;
    }
    static bool logged[2];  // (g_lock held)
    if (!logged[lp.rectFromVp]) {
        logged[lp.rectFromVp] = true;
        DD2D9_LOG("Direct3D: %s transformed and lit by a vertex shader (gpumesh, gpulights)",
                  lp.rectFromVp ? "Direct3D 7 draws with more than 8 lights (or with table fog, gpups)"
                                 : "Direct3D 3-6 untransformed vertices");
    }
    p.gpu.OpenScene();
    p.IssueDraw(primType, verts, stride, vertexCount, indices, indexCount, primCount, vb);
    p.Drawn(zEnabled, false, RECT{});  // (the shader stays bound: Draw takes it off, UseVs)
    return true;
}

}  // namespace dd2d9
