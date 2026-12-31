// The Direct3D 9 side of a Direct3D 7 device: its states, targets and textures (see gpures.h,
// gpucontextimpl.h; its draws: gpudraw.cpp).
#include "gpucontextimpl.h"
#include "gpusurf.h"
#include "gputex.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace dd2d9 {

// Counts drawing on every render target: a copy made at serial n is of that drawing alone.
unsigned g_drawSerial = 0;
// drawtrace=on: one whole frame's draws logged every 600 scenes (about 10 s).
unsigned g_traceScene = 0;

GpuContext::GpuContext(Gpu& gpu) : p_(new Impl(gpu)) {}
GpuContext::~GpuContext() { delete p_; }

bool GpuContext::Begin(bool* fresh) {
    *fresh = false;
    p_->dev = p_->gpu.Ensure();
    if (!p_->dev) return false;
    if (p_->generation != p_->gpu.Generation() || p_->gpu.stateOwner != p_) {
        p_->generation = p_->gpu.Generation();
        p_->gpu.stateOwner = p_;
        p_->boundRt = p_->boundZ = nullptr;
        p_->rebind = true;
        // The device's own copies of what dd2d9 sets beside the game's states (which the
        // caller sends all again): unknown now, sent at the next draw.
        p_->biasSet = p_->slopeSet = -2.0f;
        p_->clippingSet = 2;
        p_->psEpoch = -1;  // (another context's shader may be bound: UsePs)
        p_->palEpoch = -1;  // (and its palettes, BindPalette)
        p_->fogOffSent = p_->testOffSent = false;
        p_->fogWSet = -1;
        p_->fogStandIn = false;
        for (DWORD i = 0; i < p_->gpu.lightsTop; i++) p_->dev->LightEnable(i, FALSE);
        p_->gpu.lightsTop = 0;
        *fresh = true;
    }
    return true;
}

void GpuContext::SetRenderState(DWORD state, DWORD value) {
    const bool changed = state >= 256 || p_->rsMirror[state] != value;
    const bool alphaState = changed && (state == D3DRS_ALPHATESTENABLE || state == D3DRS_ALPHAREF || state == D3DRS_ALPHAFUNC);
    const bool compared = alphaState && p_->AlphaCompared();
    if (state < 256) p_->rsMirror[state] = value;  // as the game set it (drawtrace)
    // (The colour key's test goes on and off between draws: only a change UsePs would see.)
    if (alphaState && (compared || p_->AlphaCompared())) p_->psSerial++;
    if (state == D3DRS_ALPHATESTENABLE) p_->testOffSent = false;  // (as FOGENABLE, below)
    if (state == D3DRS_FOGENABLE) p_->fogOffSent = false;  // (D3D9 has the game's now, see UsePs)
    if (changed) switch (state) {  // what UsePs reads
        case D3DRS_FOGENABLE: case D3DRS_SPECULARENABLE: case D3DRS_FOGCOLOR: case D3DRS_FOGTABLEMODE:
        case D3DRS_FOGSTART: case D3DRS_FOGEND: case D3DRS_FOGDENSITY: case D3DRS_TEXTUREFACTOR:
        case D3DRS_FOGVERTEXMODE: p_->psSerial++; break;
        default: break;
        }
    if (state >= D3DRS_WRAP0 && state <= D3DRS_WRAP7) {
        const uint8_t bit = uint8_t(1u << (state - D3DRS_WRAP0));
        p_->wraps = uint8_t(value & (D3DWRAP_U | D3DWRAP_V) ? p_->wraps | bit : p_->wraps & ~bit);
        return;  // (WrapCoords does it, not D3D9)
    }
    if (state == D3DRS_CLIPPING) {  // sent per draw (Draw)
        p_->gameClipping = value;
        return;
    }
    if (state == D3DRS_ZENABLE) {
        // W buffering: D3D9's own where the GPU has it, else emulated for transformed
        // vertices (Draw); the depth test itself is an ordinary Z buffer's.
        p_->wEmulate = p_->wAsked = false;
        if (value == D3DZB_USEW && p_->dev) {
            static bool logged;
            if (p_->nativeW < 0) {  // asked once (the game sets ZENABLE per draw, some of them)
                D3DCAPS9 caps = {};
                p_->nativeW = SUCCEEDED(p_->dev->GetDeviceCaps(&caps)) && (caps.RasterCaps & D3DPRASTERCAPS_WBUFFER);
            }
            const bool native = p_->nativeW > 0;
            if (!native) {
                p_->wEmulate = p_->wAsked = true;
                value = D3DZB_TRUE;
            }
            if (!logged) {
                logged = true;
                DD2D9_LOG("Direct3D: the game draws with W buffering (%s)", native ? "the GPU's" : "emulated");
            }
        } else if (value == D3DZB_TRUE && g_config.wbuffer == 2) {
            p_->wEmulate = true;  // wbuffer=force: Z buffering taken as W buffering too
            static bool logged;
            if (!logged) {
                logged = true;
                DD2D9_LOG("Direct3D: the game draws with Z buffering (wbuffer=force: emulated W buffering instead)");
            }
        }
    }
    if (state == D3DRS_ZWRITEENABLE) p_->zWrite = p_->zWriteSet = value != 0;
    if (state == D3DRS_ALPHABLENDENABLE) p_->alphaBlend = value != 0;
    if (state == D3DRS_DEPTHBIAS) {  // (from ZBIAS): the game's, before the overlay tolerance
        memcpy(&p_->gameBias, &value, 4);
        p_->biasSet = -1.0f;  // re-sent at the next draw
        p_->slopeSet = -2.0f;
    }
    if (state == D3DRS_DEPTHBIAS && (value & 0x7FFFFFFF)) {  // (not -0: ZBIAS 0)
        static bool logged;
        if (!logged) {
            logged = true;
            float f;
            memcpy(&f, &value, 4);
            DD2D9_LOG("Direct3D: the game uses ZBIAS (depth bias %g)", f);
        }
    }
    if (p_->dev) p_->dev->SetRenderState(D3DRENDERSTATETYPE(state), value);
}

void GpuContext::SetTextureStageState(DWORD stage, DWORD type, DWORD value) {
    if (type == D3DTSS_TEXCOORDINDEX && stage < 8) p_->tci[stage] = value;
    if (stage < 8 && type < 33 && p_->tss[stage][type] != value) {
        p_->tss[stage][type] = value;
        if (type == D3DTSS_TEXTURETRANSFORMFLAGS) {
            const uint8_t bit = uint8_t(1u << stage);
            p_->projected = uint8_t(value & D3DTTFF_PROJECTED ? p_->projected | bit : p_->projected & ~bit);
        }
        p_->psSerial++;  // (UsePs: only a change; SendKeyAlpha sends the same ones again often)
    }
    if (p_->dev) p_->dev->SetTextureStageState(stage, D3DTEXTURESTAGESTATETYPE(type), value);
}

void GpuContext::SetSamplerState(DWORD stage, DWORD type, DWORD value) {
    if (stage < 8) {
        if (type == D3DSAMP_MIPFILTER) p_->mipFilter[stage] = p_->mipFilterSet[stage] = value;
        if (type == D3DSAMP_MINFILTER) p_->minFilter[stage] = p_->minFilterSet[stage] = value;
        if (type == D3DSAMP_MAGFILTER) p_->magFilter[stage] = p_->magFilterSet[stage] = value;
        if (type == D3DSAMP_ADDRESSU) p_->addr[stage][0] = p_->addrSet[stage][0] = value;
        if (type == D3DSAMP_ADDRESSV) p_->addr[stage][1] = p_->addrSet[stage][1] = value;
        if (type == D3DSAMP_MAXMIPLEVEL) p_->maxLevel[stage] = p_->maxLevelSet[stage] = value;
        if (type == D3DSAMP_MAXANISOTROPY) p_->maxAniso[stage] = p_->maxAnisoSet[stage] = value;
    }
    if (p_->dev) p_->dev->SetSamplerState(stage, D3DSAMPLERSTATETYPE(type), value);
}

void GpuContext::SetWProj(const float* m16) {
    Impl* p = p_;
    // The depth this projection gives a point at a given w (emulated W buffering of
    // transformed vertices drawn among untransformed ones, Draw): with w = z * _34 + _44
    // it is (z * _33 + _43) / w = far + perRhw / w. A perspective projection only (w grows
    // with z), nearer points getting the smaller depth.
    const float m33 = m16[10], m34 = m16[11], m43 = m16[14], m44 = m16[15];
    const float wFar = m34 != 0.0f ? m33 / m34 : 0.0f, perRhw = m43 - m44 * wFar;
    p->wProj = m34 > 0.0f && std::isfinite(wFar) && std::isfinite(perRhw) && wFar > 0.0f && perRhw < 0.0f;
    p->wDepthFar = wFar;
    p->wDepthPerRhw = perRhw;
    // Its near plane: where that depth is 0 (w = -perRhw / far).
    p->wNear = p->wProj ? -perRhw / wFar : 0.0f;
    if (!std::isfinite(p->wNear) || p->wNear <= 0.0f) p->wProj = false, p->wNear = 0.0f;
}

void GpuContext::SetTransform(DWORD type, const float* m16) {
    if (type == D3DTS_PROJECTION) {
        memcpy(&p_->proj, m16, sizeof(p_->proj));
        p_->psSerial++;  // (table fog's depth: UsePs)
        p_->projDirty = p_->PixelShift() != 0.0f || p_->fold[0] != 1.0f || p_->fold[1] != 0.0f || p_->fold[2] != 1.0f ||
                        p_->fold[3] != 0.0f;
        SetWProj(m16);
        p_->fogWSet = -1;  // (the stand-in, if there was one, is gone)
        p_->fogStandIn = false;
    }
    if (p_->dev) p_->dev->SetTransform(D3DTRANSFORMSTATETYPE(type), reinterpret_cast<const D3DMATRIX*>(m16));
}

void GpuContext::Impl::NoteFogPastZ() {
    static bool logged[4];
    const DWORD mode = rsMirror[D3DRS_FOGTABLEMODE];
    if (mode > 3 || logged[mode]) return;
    logged[mode] = true;
    float start, end, density;
    memcpy(&start, &rsMirror[D3DRS_FOGSTART], 4);
    memcpy(&end, &rsMirror[D3DRS_FOGEND], 4);
    memcpy(&density, &rsMirror[D3DRS_FOGDENSITY], 4);
    if (mode == D3DFOG_LINEAR)
        DD2D9_LOG("Direct3D: linear table fog from %g to %g through a projection that says z: from w (z, at most 1, "
                  "doesn't reach it)",
                  start, end);
    else
        DD2D9_LOG("Direct3D: %s table fog of density %g through a projection that says z: from w (from z, at most 1, "
                  "under a tenth of it)",
                  mode == D3DFOG_EXP ? "EXP" : "EXP2", density);
}

GpuContext::Impl::FogText GpuContext::Impl::FogTrace() const {
    FogText t;
    t.s[0] = 0;
    if (rsMirror[D3DRS_FOGENABLE] != TRUE) return t;
    float start, end, density;
    memcpy(&start, &rsMirror[D3DRS_FOGSTART], 4);
    memcpy(&end, &rsMirror[D3DRS_FOGEND], 4);
    memcpy(&density, &rsMirror[D3DRS_FOGDENSITY], 4);
    const int depth = TableFogDepth();
    snprintf(t.s, sizeof t.s, " start %g end %g density %g colour %06lx%s", start, end, density,
             rsMirror[D3DRS_FOGCOLOR] & 0xffffff, depth < 0 ? "" : depth ? " table from w" : " table from z");
    return t;
}

void GpuContext::SetFogProjection(const float* m16) {
    const bool projW = Impl::ProjSaysW(m16);
    const int w = projW || p_->FogPastZ();
    if (!projW && w && p_->rsMirror[D3DRS_FOGENABLE] == TRUE) p_->NoteFogPastZ();
    if (!p_->dev || (w == p_->fogWSet && p_->fogWEpoch == g_deviceStateEpoch)) return;
    D3DMATRIX m = {};
    m._11 = m._22 = m._33 = 1.0f;
    if (w) m._34 = 1.0f;  // (x, y, z, z): a perspective
    else m._44 = 1.0f;    // identity
    p_->dev->SetTransform(D3DTS_PROJECTION, &m);
    p_->projDirty = true;  // (Draw's own projection, untransformed vertices: sent again)
    p_->fogWSet = w;
    p_->fogWEpoch = g_deviceStateEpoch;
}

void GpuContext::SetViewport(DWORD x, DWORD y, DWORD w, DWORD h, float minZ, float maxZ) {
    p_->vp = {x, y, w, h, minZ, maxZ};
    if (p_->PixelShift() != 0.0f) p_->projDirty = true;
    p_->vpDirty = true;  // sent with the targets (BindTargets), which it is checked against
}

void GpuContext::SetMaterial(const void* m) {
    if (p_->dev) p_->dev->SetMaterial(static_cast<const D3DMATERIAL9*>(m));
}

void GpuContext::SetLight(DWORD i, const void* l) {
    if (p_->dev) p_->dev->SetLight(i, static_cast<const D3DLIGHT9*>(l));
}

void GpuContext::LightEnable(DWORD i, bool on) {
    if (!p_->dev) return;
    if (on) p_->gpu.lightsTop = std::max(p_->gpu.lightsTop, i + 1);
    p_->dev->LightEnable(i, on);
}

void GpuContext::SetClipPlane(DWORD i, const float* plane) {
    if (i >= 6) return;
    memcpy(p_->planes[i], plane, sizeof p_->planes[i]);
    p_->planesSent &= ~(1u << i);
    if (p_->dev) p_->dev->SetClipPlane(i, plane);
}

void GpuContext::SetTexture(DWORD stage, Surface* top) {
    if (stage < 8) p_->tex[stage] = top;
}

void GpuContext::SetColorKeyEnable(bool on) { p_->colorKey = on; }

void GpuContext::SetTargets(Surface* rt, Surface* z) {
    p_->rt = rt;
    p_->z = z;
}

void GpuContext::SetSoftware(bool software) { p_->software = software; }

// The viewport covers the whole render target (a clear of it replaces every pixel).
bool GpuContext::Impl::CoversTarget() const {
    return rt && vp.X == 0 && vp.Y == 0 && vp.Width >= DWORD(rt->buf->w) && vp.Height >= DWORD(rt->buf->h);
}

void GpuContext::Impl::SetViewport9() {
    const DWORD n = DWORD(k);
    const D3DVIEWPORT9 v = {vpSent.X * n, vpSent.Y * n, vpSent.Width * n, vpSent.Height * n, vpSent.MinZ, vpSent.MaxZ};
    dev->SetViewport(&v);
}

// D3D9 refuses a viewport reaching past the render target, or a Z range outside [0, 1]
// (and keeps the one before). Direct3D 7 takes them: XP's driver drew with the game's
// mapping and the target's edges cut what fell outside. So D3D9 gets the part within the
// target, and the projection (Draw) maps onto it as the game's viewport would: the same
// pixels. The Z range is only clamped.
void GpuContext::Impl::SendViewport() {
    const int64_t w = rt->buf->w, h = rt->buf->h;
    const int64_t x0 = std::min<int64_t>(vp.X, w - 1), y0 = std::min<int64_t>(vp.Y, h - 1);
    const int64_t x1 = std::clamp<int64_t>(int64_t(vp.X) + vp.Width, x0 + 1, w);
    const int64_t y1 = std::clamp<int64_t>(int64_t(vp.Y) + vp.Height, y0 + 1, h);
    auto unit = [](float z) { return !(z > 0.0f) ? 0.0f : z > 1.0f ? 1.0f : z; };
    vpSent = {DWORD(x0), DWORD(y0), DWORD(x1 - x0), DWORD(y1 - y0), unit(vp.MinZ), unit(vp.MaxZ)};
    // (D3D9 gets the target's last column or row then, which Draw and Clear leave alone: the
    // fold keeps untransformed vertices off it, but not transformed ones nor a clear.)
    vpEmpty = vp.X >= w || vp.Y >= h;
    float f[4] = {1.0f, 0.0f, 1.0f, 0.0f};
    if (vpSent.X != vp.X || vpSent.Y != vp.Y || vpSent.Width != vp.Width || vpSent.Height != vp.Height) {
        // Screen x = X + (x / w + 1) W / 2 for both viewports, solved for D3D9's x; y alike,
        // downwards.
        const double gw = std::max<DWORD>(vp.Width, 1), gh = std::max<DWORD>(vp.Height, 1);
        const double sw = vpSent.Width, sh = vpSent.Height;
        const double dx = double(vp.X) - double(vpSent.X), dy = double(vp.Y) - double(vpSent.Y);
        f[0] = float(gw / sw);
        f[1] = float((2.0 * dx + gw - sw) / sw);
        f[2] = float(gh / sh);
        f[3] = float((sh - gh - 2.0 * dy) / sh);
    }
    if (memcmp(f, fold, sizeof(f)) != 0) {
        memcpy(fold, f, sizeof(f));
        projDirty = true;
    }
    SetViewport9();
    vpDirty = false;
}

// The render target and Z buffer on the device, uploaded where the CPU copy is newer
// (unless about to be overwritten whole). false: no render target.
bool GpuContext::Impl::BindTargets(bool overwriteColor, bool overwriteZ) {
    if (!rt) return false;
    GpuSurf* r = EnsureSurf(gpu, dev, rt->buf, false);
    if (!r) return false;
    rt->buf->softDrawn = software;
    rt->buf->gpu2d = false;  // (Direct3D's from here: its unused bits as a device leaves them)
    if (g_config.scale != 1 && !EnsureLarge(gpu, dev, r)) return false;
    r->SetPalette(rt);
    if (rt->buf->gpuStale) {
        if (overwriteColor) rt->buf->gpuStale = false;
        else UploadSurf(gpu, dev, r);
    }
    const bool single = flat2d && r->ms;  // into `surf`: the 3D drawn so far resolved into it first
    // (`surf` already the newest image for a 2D draw: nothing to copy into the multisampled one yet)
    if (r->ms && r->msStale && !(single && !r->msNewer)) {
        if (overwriteColor) r->msStale = false;
        else CopyToMs(gpu, dev, r);
        rebind = true;  // CopyToMs drew into it with no Z buffer
    }
    if (single) Resolve(gpu, dev, r);
    IDirect3DSurface9* target = r->ms && !single ? r->ms : r->surf;
    if (rebind || boundRt != target) {
        dev->SetRenderTarget(0, target);
        boundRt = target;
        vpDirty = true;  // D3D9 resets it to the whole target; Direct3D 7 keeps its own
        if (g_config.scale != 1) {  // (a point: the pixel it was)
            const float size = float(r->k);
            DWORD bits;
            memcpy(&bits, &size, 4);
            dev->SetRenderState(D3DRS_POINTSIZE, bits);
        }
    }
    if (k != r->k) {
        k = r->k;
        vpDirty = projDirty = true;
    }
    if (vpDirty) SendViewport();
    GpuSurf* zs = z ? EnsureSurf(gpu, dev, z->buf, true, k) : nullptr;
    if (zs && z->buf->gpuStale) {  // DirectDraw wrote into a writable Z buffer
        if (overwriteZ) z->buf->gpuStale = false;
        else UploadSurf(gpu, dev, zs);
        rebind = true;  // (drawn with its own targets, the device's put back)
    }
    IDirect3DSurface9* zsurf = zs && !single ? zs->surf : nullptr;  // (multisampled: not with `surf`)
    if (rebind || boundZ != zsurf) {  // also null: another context may have left its Z bound
        dev->SetDepthStencilSurface(zsurf);
        boundZ = zsurf;
    }
    rebind = false;
    if (zs && !single && !zs->fills.empty()) {  // (with `surf`: at the next 3D draw)
        if (overwriteZ) zs->fills.clear();
        else SendFills(zs);
    }
    return true;
}

// The depth fills waiting for the bound Z buffer, as far as the bound target reaches: D3D9
// clears no further. What lies past a smaller target waits for a larger one.
void GpuContext::Impl::SendFills(GpuSurf* zs) {
    const Buffer* const zb = z->buf;
    const LONG w = std::min(rt->buf->w, zb->w), h = std::min(rt->buf->h, zb->h);
    if (std::none_of(zs->fills.begin(), zs->fills.end(), [&](const GpuSurf::Fill& f) { return f.r.left < w && f.r.top < h; })) return;
    // Clear works inside the viewport only: the whole surface's for the fills.
    const D3DVIEWPORT9 whole = {0, 0, DWORD(w * k), DWORD(h * k), 0.0f, 1.0f};
    dev->SetViewport(&whole);
    std::vector<GpuSurf::Fill> past;
    for (const GpuSurf::Fill& f : zs->fills) {
        const RECT& r = f.r;
        if (r.left < w && r.top < h) {
            D3DRECT rect = {r.left * k, r.top * k, r.right * k, r.bottom * k};
            // (A fill of the whole buffer starts emulated W buffering's scale again, as Clear: a new
            // Z buffer's first one here, the game's in GpuDepthFill too.)
            if (r.left <= 0 && r.top <= 0 && r.right >= w && r.bottom >= h) zs->WStart();
            dev->Clear(1, &rect, D3DCLEAR_ZBUFFER | ((zs->fmt == D3DFMT_D24S8 || zs->fmt == kIntz) ? D3DCLEAR_STENCIL : 0), 0, f.z, 0);
        }
        // To the right of the target, and below it.
        const RECT right = {std::max(r.left, w), r.top, std::min<LONG>(r.right, zb->w), r.bottom};
        const RECT below = {r.left, std::max(r.top, h), std::min(r.right, w), std::min<LONG>(r.bottom, zb->h)};
        for (const RECT& p : {right, below})
            if (p.left < p.right && p.top < p.bottom) past.push_back({p, f.z});
    }
    zs->fills = std::move(past);
    SetViewport9();
}

// The indices read one by one (the shader filters what they look up).
void GpuContext::Impl::PointFilters(DWORD i) {
    const DWORD fs[][2] = {{D3DSAMP_MINFILTER, D3DTEXF_POINT}, {D3DSAMP_MAGFILTER, D3DTEXF_POINT},
                           {D3DSAMP_MIPFILTER, D3DTEXF_NONE}, {D3DSAMP_MAXMIPLEVEL, 0}};
    DWORD* set[] = {&minFilterSet[i], &magFilterSet[i], &mipFilterSet[i], &maxLevelSet[i]};
    for (int j = 0; j < 4; j++)
        if (*set[j] != fs[j][1]) {
            dev->SetSamplerState(i, D3DSAMPLERSTATETYPE(fs[j][0]), fs[j][1]);
            *set[j] = fs[j][1];
        }
}

// anisoLimit asked of the GPU.
void GpuContext::Impl::AskAnisoLimit() {
    D3DCAPS9 caps = {};
    anisoLimit = 1;
    if (SUCCEEDED(dev->GetDeviceCaps(&caps)) && (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC))
        anisoLimit = std::max<DWORD>(1, std::min<DWORD>(DWORD(g_config.anisotropy), caps.MaxAnisotropy));
    DD2D9_LOG("anisotropy: %lu (the GPU: up to %lu, %s)", static_cast<unsigned long>(anisoLimit),
              static_cast<unsigned long>(caps.MaxAnisotropy),
              (caps.TextureFilterCaps & D3DPTFILTERCAPS_MINFANISOTROPIC) ? "anisotropic minification" : "none");
}

// anisotropy= and texfilter=linear: a stage's filtering, made smoother than the game's.
void GpuContext::Impl::SmoothFilters(DWORD i, bool hasTex) {
    if (g_config.anisotropy > 1 && !anisoLimit) AskAnisoLimit();
    // Cut-outs (colour-keyed or with alpha: trees, fences, sprites) keep the game's
    // filtering: made linear, their transparent texels blend into the edges (dark
    // fringes); made anisotropic, the longer footprint reaches past their edges, wraps
    // to the other side of the texture and draws a line of it into the transparent part
    // (NFS III's trees), and they are mostly seen face-on, where it changes nothing.
    const bool cutout = cutoutStage[i];
    DWORD wantMin = minFilter[i], wantMag = magFilter[i];
    // texfilter=linear: point-filtered textures drawn linear.
    if (g_config.texLinear && hasTex && !cutout) {
        if (wantMin == D3DTEXF_POINT) wantMin = D3DTEXF_LINEAR;
        if (wantMag == D3DTEXF_POINT) wantMag = D3DTEXF_LINEAR;
    }
    // anisotropy=N: only where the filtering is smooth: point (pixel art, sharp on
    // purpose) stays.
    const bool smooth = hasTex && anisoLimit > 1 && !cutout &&
                        (wantMin == D3DTEXF_LINEAR || wantMin == D3DTEXF_ANISOTROPIC);
    if (smooth) wantMin = D3DTEXF_ANISOTROPIC;
    const DWORD wantAniso = smooth ? std::max(anisoLimit, maxAniso[i]) : maxAniso[i];
    if (wantMin != minFilterSet[i]) {
        dev->SetSamplerState(i, D3DSAMP_MINFILTER, wantMin);
        minFilterSet[i] = wantMin;
    }
    if (wantMag != magFilterSet[i]) {
        dev->SetSamplerState(i, D3DSAMP_MAGFILTER, wantMag);
        magFilterSet[i] = wantMag;
    }
    if (wantAniso != maxAnisoSet[i]) {
        dev->SetSamplerState(i, D3DSAMP_MAXANISOTROPY, wantAniso);
        maxAnisoSet[i] = wantAniso;
    }
}

// A stage's filters for its texture (null: none).
void GpuContext::Impl::StageFilters(DWORD i, const IDirect3DBaseTexture9* t) {
    // (The game's filtering back where an 8-bit texture had it made point.)
    if (minFilterSet[i] != minFilter[i] && !(g_config.anisotropy > 1 || g_config.texLinear)) {
        dev->SetSamplerState(i, D3DSAMP_MINFILTER, minFilter[i]);
        minFilterSet[i] = minFilter[i];
    }
    if (magFilterSet[i] != magFilter[i] && !(g_config.anisotropy > 1 || g_config.texLinear)) {
        dev->SetSamplerState(i, D3DSAMP_MAGFILTER, magFilter[i]);
        magFilterSet[i] = magFilter[i];
    }
    if (mipFilterSet[i] != mipFilter[i] && !g_config.mipmaps) {
        dev->SetSamplerState(i, D3DSAMP_MIPFILTER, mipFilter[i]);
        mipFilterSet[i] = mipFilter[i];
    }
    const DWORD level = t && !software ? std::max(maxLevel[i], tex[i]->lod) : maxLevel[i];
    if (level != maxLevelSet[i]) {
        dev->SetSamplerState(i, D3DSAMP_MAXMIPLEVEL, level);
        maxLevelSet[i] = level;
    }
    if (g_config.anisotropy > 1 || g_config.texLinear) SmoothFilters(i, t != nullptr);
    if (!g_config.mipmaps) return;
    const bool autogen = t && tex[i]->gpuTex && tex[i]->gpuTex->autogen && t == tex[i]->gpuTex->tex.tex;
    const DWORD want = autogen && mipFilter[i] == D3DTEXF_NONE ? DWORD(D3DTEXF_LINEAR) : mipFilter[i];
    if (want != mipFilterSet[i]) {
        dev->SetSamplerState(i, D3DSAMP_MIPFILTER, want);
        mipFilterSet[i] = want;
    }
}

void GpuContext::Impl::BindTextures() {
    // Each stage's texture as this function set it last (Gpu::lastTex): set again only when
    // it changes (all 8 every draw before, most of them null).
    auto known = [this] {
        if (gpu.lastTexEpoch == g_deviceStateEpoch) return;
        gpu.lastTexEpoch = g_deviceStateEpoch;
        for (auto& e : gpu.lastTex) e = reinterpret_cast<IDirect3DBaseTexture9*>(~uintptr_t(0));  // (unknown)
    };
    known();
    bool off = false;
    for (DWORD i = 0; i < 8; i++) {
        // From the first stage that is off on, nothing is sampled (UsePs stops there too): a
        // texture left set there isn't made, uploaded, or copied from a render target.
        off = off || tss[i][D3DTSS_COLOROP] == D3DTOP_DISABLE;
        if (off) {
            texBound[i] = cutoutStage[i] = palStage[i] = false;
            continue;
        }
        // gpups: an 8-bit texture as indices and palette, looked up by the pixel shader
        // (UsePs; palAllowed off where it can't make one).
        IDirect3DTexture9* palette = nullptr;
        IDirect3DBaseTexture9* t = tex[i] && g_config.gpuPs && palAllowed && i < kMaxTexStages
                                       ? EnsurePalIndex(gpu, dev, tex[i], colorKey, &palette)
                                       : nullptr;
        const bool pal = t != nullptr;
        if (!t && tex[i]) t = EnsureTex(gpu, dev, tex[i], colorKey);
        known();  // (EnsureTex may draw on the GPU itself, RtTexture's copy: its SetTexture9 bumps the epoch)
        if (t != gpu.lastTex[i]) {
            dev->SetTexture(i, t);
            gpu.lastTex[i] = t;
        }
        texBound[i] = t != nullptr;
        cutoutStage[i] = t && (TextureHasAlpha(tex[i]) || (tex[i]->gpuTex && tex[i]->gpuTex->shownKeyed));
        palStage[i] = pal;
        if (pal) {
            palW[i] = UINT(tex[i]->buf->w), palH[i] = UINT(tex[i]->buf->h);
            BindPalette(i, palette);
            PointFilters(i);
            continue;
        }
        StageFilters(i, t);
    }
}

// gpups: an 8-bit texture's palette at sampler 8 + stage (point, clamped).
void GpuContext::Impl::BindPalette(DWORD stage, IDirect3DTexture9* palette) {
    if (palEpoch != g_deviceStateEpoch) {
        palEpoch = g_deviceStateEpoch;
        for (auto& p : palBound) p = reinterpret_cast<IDirect3DTexture9*>(~uintptr_t(0));
        for (DWORD s = 0; s < kMaxTexStages; s++) {
            const DWORD ss[][2] = {{D3DSAMP_MINFILTER, D3DTEXF_POINT}, {D3DSAMP_MAGFILTER, D3DTEXF_POINT},
                                   {D3DSAMP_MIPFILTER, D3DTEXF_NONE},  {D3DSAMP_ADDRESSU, D3DTADDRESS_CLAMP},
                                   {D3DSAMP_ADDRESSV, D3DTADDRESS_CLAMP}, {D3DSAMP_SRGBTEXTURE, FALSE}};
            for (const auto& e : ss) dev->SetSamplerState(8 + s, D3DSAMPLERSTATETYPE(e[0]), e[1]);
        }
    }
    if (palBound[stage] != palette) {
        dev->SetTexture(8 + stage, palette);
        palBound[stage] = palette;
    }
}

// antialiasing: a cut-out texture (trees, sprites) drawn within its own coordinates (0 to 1,
// not tiled) is addressed clamped for that draw. Multisampling takes a pixel's texture
// coordinate at its centre even where the polygon only covers part of it: past the
// sprite's edge, a little outside 0..1, where wrapping reaches the other side of the
// texture and draws a line of it at the edge (NFS III's trees and corn). Clamped, it reads
// the edge's own transparent texels; inside, nothing changes. Tiled ones keep the game's.
void GpuContext::Impl::CutoutAddr(DWORD fvf, const void* verts, UINT stride, UINT count, DWORD (&out)[8][2]) const {
    const TexSets sets(fvf);
    for (DWORD i = 0; i < 8; i++) {
        DWORD want[2] = {addr[i][0], addr[i][1]};
        const DWORD set = tci[i];  // generated coordinates (high bits) and missing sets: the game's
        if (cutoutStage[i] && set < sets.count && sets.floats[set] == 2 && sets.offset[set] + 8 <= stride && verts && count) {
            float lo[2] = {1e30f, 1e30f}, hi[2] = {-1e30f, -1e30f};
            const auto* base = static_cast<const uint8_t*>(verts) + sets.offset[set];
            for (UINT v = 0; v < count; v++) {
                const float* uv = reinterpret_cast<const float*>(base + size_t(v) * stride);
                for (int a = 0; a < 2; a++) {
                    lo[a] = std::min(lo[a], uv[a]);
                    hi[a] = std::max(hi[a], uv[a]);
                }
            }
            for (int a = 0; a < 2; a++)
                if ((want[a] == D3DTADDRESS_WRAP || want[a] == D3DTADDRESS_MIRROR) && lo[a] >= -0.001f && hi[a] <= 1.001f)
                    want[a] = D3DTADDRESS_CLAMP;
        }
        out[i][0] = want[0], out[i][1] = want[1];
    }
}

void GpuContext::Impl::ClampCutouts(DWORD fvf, const void* verts, UINT stride, UINT count) {
    DWORD want[8][2];
    CutoutAddr(fvf, verts, stride, count, want);
    SetAddr(want);
}

void GpuContext::Impl::SetAddr(const DWORD (&want)[8][2]) {
    for (DWORD i = 0; i < 8; i++)
        for (int a = 0; a < 2; a++)
            if (want[i][a] != addrSet[i][a]) {
                dev->SetSamplerState(i, a ? D3DSAMP_ADDRESSV : D3DSAMP_ADDRESSU, want[i][a]);
                addrSet[i][a] = want[i][a];
            }
}

// `color` as a 16-bit target of format f takes it on XP SP3, written as the 8-bit value that
// rounding brings to exactly that (the GPU alone would round red 0xC0 to 23 of 31).
// A software device (XP's RGB device): a channel of 5 or 6 bits keeps its high bits (red 0xC0
// is 24 of 31), a narrower one (4-4-4-4's, 1-5-5-5's alpha) is scaled down and cut (0xC0 is
// 11 of 15; alpha is set by 0xFF alone).
// A hardware device: a format without alpha keeps the high bits as well (a Voodoo3 and
// VMware's adapter on 5-6-5, the latter on 5-5-5); one with alpha is rounded (VMware's on
// 1-5-5-5 and 4-4-4-4, the one driver measured).
static DWORD ClearColor16(const Format& f, DWORD color, bool software) {
    static const int kShift[4] = {16, 8, 0, 24};
    const DWORD masks[4] = {f.r, f.g, f.b, f.a};
    DWORD out = color;
    for (int c = 0; c < 4; c++) {
        const int bits = __builtin_popcount(masks[c]);
        if (!bits || bits >= 8) continue;
        const DWORD top = (1u << bits) - 1, v = (color >> kShift[c]) & 0xFF;
        DWORD q;
        if (software) q = bits >= 5 ? v >> (8 - bits) : v * top / 255;
        else q = f.a ? (v * top + 127) / 255 : v >> (8 - bits);
        out = (out & ~(0xFFu << kShift[c])) | ((q * 255 + top / 2) / top) << kShift[c];
    }
    return out;
}

// A depth as the Z buffer's word: z * maxv rounded to nearest, a half to even (what
// ddraw.dll's Clear leaves in the buffer). In integers: exact whatever the FPU's precision.
static DWORD DepthWord(float z, DWORD maxv) {
    if (!(z > 0.0f)) return 0;
    if (z >= 1.0f) return maxv;
    int e;
    const uint64_t m = uint64_t(std::ldexp(std::frexp(z, &e), 24));  // z = m / 2^s
    const int s = 24 - e;
    if (s >= 64) return 0;
    const uint64_t p = m * maxv, half = uint64_t(1) << (s - 1), rest = p & (2 * half - 1);
    const uint64_t q = p >> s;
    return DWORD(q + (rest > half || (rest == half && (q & 1))));
}

void GpuContext::Clear(DWORD n, const RECT* rects, DWORD flags, DWORD color, float z, DWORD stencil) {
    Impl& p = *p_;
    if (!p.dev) return;
    // Whole: no rectangles with a viewport over the target, or one rectangle over all of it
    // (Direct3D 7 games often pass the viewport's rectangle).
    const bool whole = p.rt && (n == 0 ? p.CoversTarget()
                                       : n == 1 && rects[0].left <= 0 && rects[0].top <= 0 &&
                                             rects[0].right >= p.rt->buf->w && rects[0].bottom >= p.rt->buf->h);
    // All of the Z buffer too: one as large as the target, its stencil with it (what waits to
    // go into it, GpuSurf::fills or the game's writes, is dropped then).
    const bool wholeZ = whole && (flags & D3DCLEAR_ZBUFFER) &&
                        (!p.z || (p.rt->buf->w >= p.z->buf->w && p.rt->buf->h >= p.z->buf->h &&
                                  (!p.z->buf->fmt.a || (flags & D3DCLEAR_STENCIL))));
    if (!p.BindTargets(whole && (flags & D3DCLEAR_TARGET), wholeZ) || p.vpEmpty) return;
    if (!p.boundZ) flags &= ~DWORD(D3DCLEAR_ZBUFFER | D3DCLEAR_STENCIL);
    if (!flags) return;
    // A Z buffer that fell back to D16 has no stencil: D3D9 would refuse the whole clear.
    if (p.z && p.z->buf->gpu && p.z->buf->gpu->fmt != D3DFMT_D24S8 && p.z->buf->gpu->fmt != kIntz)
        flags &= ~DWORD(D3DCLEAR_STENCIL);
    if (!flags) return;
    // (Also for a 16-bit target drawn in 32 bits, render32 or antialiasing: the colour shown
    // and the one read back are the 16-bit target's.)
    const Format& tf = p.rt->buf->fmt;
    if ((flags & D3DCLEAR_TARGET) && tf.bpp == 16 && !tf.CopyOnly()) color = ClearColor16(tf, color, p.software);
    // What the clear leaves in the buffer's CPU copy (`bits`, in place of all but `keep`). The
    // stencil value in as many bits as the buffer has (ddraw.dll's Clear: 3 clears a buffer of
    // 1 stencil bit to 1, 2 to 0): the depth read back later leaves it alone, so locked after
    // a clear, the buffer shows its stencil.
    DWORD keep = ~DWORD(0), bits = 0;
    if ((flags & D3DCLEAR_STENCIL) && p.z->buf->fmt.a) {
        const Format& zf = p.z->buf->fmt;
        const DWORD shift = DWORD(__builtin_ctz(zf.a));
        stencil &= zf.a >> shift;
        keep &= ~zf.a;
        bits |= stencil << shift;
        stencil &= 0xFF;  // (the GPU's has 8 bits)
    }
    // The depth the buffer's own word holds, as ddraw.dll's buffer does after a clear (0.9
    // in 16 bits is 0xe665, less than 0.9): what the buffer shows locked, and what the
    // depths drawn next are compared with. (A buffer of fewer bits than the GPU's 24: the
    // GPU rounds a wider one's itself.) Into the CPU copy too where the GPU's can't be read
    // back (no depth texture for it: one with stencil without INTZ): locked after a clear, it
    // shows the clear at least.
    if (flags & D3DCLEAR_ZBUFFER) {
        DWORD mask, shift, maxv;
        ZBits(p.z->buf->fmt, &mask, &shift, &maxv);
        const DWORD word = maxv ? DepthWord(z, maxv) : 0;
        if (maxv && maxv < 0xFFFFFF) z = float(double(word) / maxv);
        if (maxv && !(p.z->buf->gpu && p.z->buf->gpu->Readable())) {
            keep &= ~mask;
            bits |= (word << shift) & mask;
        }
    }
    if (keep != ~DWORD(0)) {
        const RECT view = {LONG(p.vp.X), LONG(p.vp.Y), LONG(p.vp.X + p.vp.Width), LONG(p.vp.Y + p.vp.Height)};
        const RECT all = {0, 0, p.z->buf->w, p.z->buf->h};
        // The whole buffer (a frame's clear, usually): left for whoever looks at the CPU copy
        // next (Buffer::FlushClear), most often nobody before the next frame's clear replaces
        // it. Parts of it: now, after any such clear before them; and memory the game gave
        // the surface (which it may read without a lock) always now.
        RECT r;
        if (p.z->buf->ownsMemory && n <= 1 && IntersectRect(&r, n ? &rects[0] : &view, &all) && EqualRect(&r, &all)) {
            p.z->buf->QueueClear(keep, bits);
        } else {
            p.z->buf->FlushClear();
            for (DWORD i = 0; i < std::max<DWORD>(n, 1); i++)
                if (IntersectRect(&r, n ? &rects[i] : &view, &all)) p.z->buf->MaskFill(r, keep, bits);
        }
    }
    if (p.k > 1 && n) {
        std::vector<D3DRECT> larger;
        larger.reserve(n);
        for (DWORD i = 0; i < n; i++)
            larger.push_back({rects[i].left * p.k, rects[i].top * p.k, rects[i].right * p.k, rects[i].bottom * p.k});
        p.dev->Clear(n, larger.data(), flags, color, z, stencil);
    } else {
        p.dev->Clear(n, reinterpret_cast<const D3DRECT*>(rects), flags, color, z, stencil);
    }
    // Emulated W buffering's scale starts again with each whole depth clear (a frame): one
    // stray near vertex shrinks it for that frame only, not for good.
    if ((flags & D3DCLEAR_ZBUFFER) && whole && p.z && p.z->buf->gpu) p.z->buf->gpu->WStart();
    if (p.rt->isPrimary) {  // drawn into the front surface itself
        p.rt->dd->NoteDrawn(nullptr);
        p.rt->MarkDirtyIfVisible();
    }
    if (flags & D3DCLEAR_TARGET) {
        p.rt->buf->cpuStale = true;
        p.rt->buf->gpu->msNewer = p.rt->buf->gpu->ms != nullptr;
        p.rt->buf->gpu->drawn3d = p.k > 1;
        p.rt->buf->gpu->serial = ++g_drawSerial;
        p.rt->buf->gpuStale = false;
    }
    if ((flags & D3DCLEAR_ZBUFFER) && p.z && p.z->buf->gpu && p.z->buf->gpu->Readable()) {
        p.z->buf->cpuStale = true;  // a writable Z buffer: read back when DirectDraw reads it
        if (wholeZ) p.z->buf->gpuStale = false;
    }
}

// Direct3D 7 FVF to a Direct3D 9 vertex declaration: the same offsets, but D3DFVF_RESERVED1
// (D3DLVERTEX's spare DWORD, D3D9's PSIZE) skipped, and five blend weights cut to four.
IDirect3DVertexDeclaration9* GpuContext::Impl::Decl(DWORD fvf, bool pos4) {
    if (pos4) fvf |= 0x80000000u;  // (a key of its own; no FVF has the bit)
    DeclSeen& last = declSeen[pos4];
    if (fvf == last.fvf) return last.decl;
    auto it = decls.find(fvf);
    if (it != decls.end()) {
        last = {fvf, it->second};
        return it->second;
    }
    std::vector<D3DVERTEXELEMENT9> e;
    WORD off = 0;
    auto add = [&](BYTE type, BYTE usage, BYTE index, WORD size) {
        e.push_back({0, off, type, D3DDECLMETHOD_DEFAULT, usage, index});
        off += size;
    };
    const DWORD pos = fvf & 0x0E;
    if (pos == 0x04) {
        add(D3DDECLTYPE_FLOAT4, pos4 ? D3DDECLUSAGE_POSITION : D3DDECLUSAGE_POSITIONT, 0, 16);
    } else {
        add(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_POSITION, 0, 12);  // XYZ, the blends, and 0 (taken as XYZ)
        const int weights = pos >= 0x06 ? (pos - 0x04) / 2 : 0;
        if (weights) {
            static const BYTE kType[] = {0, D3DDECLTYPE_FLOAT1, D3DDECLTYPE_FLOAT2, D3DDECLTYPE_FLOAT3, D3DDECLTYPE_FLOAT4};
            const int used = std::min(weights, 4);
            add(kType[used], D3DDECLUSAGE_BLENDWEIGHT, 0, WORD(used * 4));
            off += WORD((weights - used) * 4);
        }
    }
    if (fvf & 0x10) add(D3DDECLTYPE_FLOAT3, D3DDECLUSAGE_NORMAL, 0, 12);
    if (fvf & 0x20) off += 4;  // D3DFVF_RESERVED1
    if (fvf & 0x40) add(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 0, 4);
    if (fvf & 0x80) add(D3DDECLTYPE_D3DCOLOR, D3DDECLUSAGE_COLOR, 1, 4);
    const DWORD texCount = std::min<DWORD>((fvf >> 8) & 0xF, 8);
    for (DWORD i = 0; i < texCount; i++) {
        static const BYTE kType[] = {D3DDECLTYPE_FLOAT2, D3DDECLTYPE_FLOAT3, D3DDECLTYPE_FLOAT4, D3DDECLTYPE_FLOAT1};
        static const WORD kSize[] = {8, 12, 16, 4};
        const DWORD fmt = (fvf >> (16 + 2 * i)) & 3;
        add(kType[fmt], D3DDECLUSAGE_TEXCOORD, BYTE(i), kSize[fmt]);
    }
    e.push_back(D3DDECL_END());
    IDirect3DVertexDeclaration9* decl = nullptr;
    if (FAILED(dev->CreateVertexDeclaration(e.data(), &decl))) {
        DD2D9_LOG("Direct3D: no vertex declaration for FVF 0x%lx", fvf);
        decl = nullptr;
    }
    try {
        decls[fvf] = decl;
    } catch (...) {  // (out of memory: not kept, so not held)
        if (decl) decl->Release();
        throw;
    }
    last = {fvf, decl};
    return decl;
}

void GpuContext::EndScene() {
    if (TracingFrame()) DD2D9_LOG("drawtrace: end of scene %u", g_traceScene);
    g_traceScene++;
    p_->gpu.CloseScene();
}

}  // namespace dd2d9
