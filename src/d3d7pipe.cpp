// dd2d9's Direct3D 7: the CPU vertex pipeline: the clip status draws leave,
// ComputeSphereVisibility, and the vertex buffers' Optimize and ProcessVertices (V §8.5;
// d3d7int.h).
#include "d3d7int.h"

#include <cmath>
#include <emmintrin.h>

namespace dd2d9 {
namespace d7 {

// Vertex blending (V §9): the point p's (homogeneous) results through the world matrices,
// weighted: weights[k] for the first `blend` of them, the last 1 - their sum.
void BlendPoint(const float* p, const float* weights, DWORD blend, const D3DMATRIX* const* worlds, float out[4]) {
    __m128 acc = _mm_setzero_ps();
    const __m128 px = _mm_set1_ps(p[0]), py = _mm_set1_ps(p[1]), pz = _mm_set1_ps(p[2]);
    float sum = 0;
    for (DWORD k = 0; k <= blend; k++) {
        const float w = k < blend ? weights[k] : 1.0f - sum;
        if (k < blend) sum += w;
        const float* m = &worlds[k]->_11;
        const __m128 r = _mm_add_ps(_mm_add_ps(_mm_mul_ps(px, _mm_loadu_ps(m)),
                                               _mm_mul_ps(py, _mm_loadu_ps(m + 4))),
                                    _mm_add_ps(_mm_mul_ps(pz, _mm_loadu_ps(m + 8)),
                                               _mm_loadu_ps(m + 12)));
        acc = _mm_add_ps(acc, _mm_mul_ps(r, _mm_set1_ps(w)));
    }
    _mm_storeu_ps(out, acc);
}

// m's inverse, row by row as a D3DMATRIX; false when it has none.
bool Invert(const D3DMATRIX& m, float out[16]) { return InvertMat4(m, out); }

// The normal matrix: the transpose of m's inverse (all of it, 4x4), its upper 3x3 used; all
// zero when m has no inverse.
D3DMATRIX NormalMatrix(const D3DMATRIX& m) {
    D3DMATRIX r = {};
    float inv[16];
    if (!Invert(m, inv)) return r;
    float* o = &r._11;
    for (int i = 0; i < 4; i++)  // transposed: row i of the result = column i of the inverse
        for (int j = 0; j < 4; j++) o[i * 4 + j] = inv[j * 4 + i];
    return r;
}

// The clip status a draw leaves (§5.1, §5.2, D3DFE_UpdateClipStatus): with CLIPPING on, the
// vertices' clip codes merged into it (MergeClipStatus) and, with D3DRENDERSTATE_EXTENTS, the
// extents grown by the vertices inside and by the drawn part of the primitives the viewport
// cuts, untransformed ones a pixel wider (WidenExtents); with it off, transformed vertices
// still grow the extents, all of them, and untransformed ones leave both alone. Not for a T&L
// HAL device's draws, nor for a transformed vertex buffer's (§4 step 3a; the caller sees to those).
void Device7::TrackClipStatus(const GpuContext::DrawCall& c) {
    const bool clip = rs_[D3DRENDERSTATE_CLIPPING] == TRUE, extents = rs_[D3DRENDERSTATE_EXTENTS] == TRUE;
    const auto type = D3DPRIMITIVETYPE(c.primType);
    const DWORD n = c.vertexCount;
    const uint8_t* const v = c.Vertex(0);
    DWORD orCodes, andCodes;
    if ((c.fvf & 0x0E) == D3DFVF_XYZRHW) {
        if (!clip) {
            for (DWORD i = 0; i < n && extents; i++) {
                const float* f = reinterpret_cast<const float*>(v + size_t(i) * c.stride);
                GrowExtents(ext_, f[0], f[1]);
            }
            return;
        }
        clipCodes_.resize(n);
        orCodes = TlCodes(v, c.stride, n, extents, clipCodes_.data(), &andCodes);
        if (extents && (orCodes & (GuardBand() ? D3DCLIP_FRONT | D3DCLIP_BACK : ~0u)))
            TlCutExtents(type, v, c.stride, n, c.indices, c.indexCount, View(), clipCodes_.data(), ext_);
    } else {
        if (!clip) return;
        orCodes = ClipCodes(c.fvf, v, c.stride, n, extents, &andCodes);
        float planes[6][4];
        const bool cut = extents && (orCodes >> 6) && CodedPlanes(rs_[D3DRENDERSTATE_CLIPPLANEENABLE] & 0x3F, planes);
        if (extents && orCodes)
            CutExtents(View(), ext_, cut ? planes : nullptr).Primitives(
                type, c.indices, c.indices ? c.indexCount : n, n, [&](DWORD i) { return clipCodes_[i]; },
                [&](DWORD i) { return clipPoints_[i]; });
    }
    clipStatus_ = MergeClipStatus(clipStatus_, orCodes, andCodes);
}

ViewRect Device7::View() const { return {float(vp_.dwX), float(vp_.dwY), float(vp_.dwWidth), float(vp_.dwHeight)}; }

// The driver draws past the viewport's sides itself: vertices there needn't be clipped (§7.1).
bool Device7::GuardBand() const {
    return caps_.dvGuardBandLeft != 0 || caps_.dvGuardBandTop != 0 || caps_.dvGuardBandRight != 0 || caps_.dvGuardBandBottom != 0;
}

bool Device7::InGuardBand(float x, float y) const {
    return x >= caps_.dvGuardBandLeft && x <= caps_.dvGuardBandRight && y >= caps_.dvGuardBandTop && y <= caps_.dvGuardBandBottom;
}

// The user clip planes in `on` (CLIPPLANEENABLE's bits) a world-space point (homogeneous: a
// world matrix may have a w column) is behind: D3DCLIP_GEN0-5, the first one on GEN0, whichever
// plane it is (XP, 98 and Windows 11). A plane (a, b, c, d) clips where a x + b y + c z + d w < 0.
DWORD Device7::PlaneCodes(const float* wp, DWORD on) const {
    DWORD code = 0, bit = D3DCLIP_GEN0;
    for (; on; on &= on - 1, bit <<= 1) {
        const float* p = planes_[__builtin_ctz(on)];
        if (p[0] * wp[0] + p[1] * wp[1] + p[2] * wp[2] + p[3] * wp[3] < 0) code |= bit;
    }
    return code;
}

// The clip codes of untransformed vertices (§7.3): each one's in the front end's 0..w volume
// and against the user clip planes (world space); with `extents`, those grown by the
// vertices inside and widened, and each one's code and place in that volume kept (clipCodes_,
// clipPoints_), for the caller to add what the viewport cuts. Vertex blending as
// the draw does it: min(the FVF's weights, VERTEXBLEND, 3) weights after the position, the last
// world matrix weighted 1 - their sum. Returns the codes' union, *andCodes their intersection.
DWORD Device7::ClipCodes(DWORD fvf, const void* v, UINT stride, DWORD n, bool extents, DWORD* andCodes) {
    const DWORD posType = fvf & 0x0E, betas = posType >= 0x06 ? (posType - 0x04) / 2 : 0;
    const DWORD blend = std::min<DWORD>(std::min<DWORD>(rs_[D3DRENDERSTATE_VERTEXBLEND], betas), 3);
    *andCodes = 0xFFF;
    if (stride < 12 + 4 * blend) return 0;
    const D3DMATRIX* worlds[4] = {&world_, &world1_, &world2_, &world3_};
    D3DMATRIX vpm;
    MatMul(&vpm, view_, proj_);
    const DWORD planesOn = rs_[D3DRENDERSTATE_CLIPPLANEENABLE] & 0x3F;
    const D3DVIEWPORT7& vp = vp_;
    DWORD orCodes = 0, andC = 0xFFF;
    if (extents) clipPoints_.resize(n), clipCodes_.resize(n);
    bool grew = false;
    const __m128 vp0 = _mm_loadu_ps(&vpm._11), vp1 = _mm_loadu_ps(&vpm._21);
    const __m128 vp2 = _mm_loadu_ps(&vpm._31), vp3 = _mm_loadu_ps(&vpm._41);
    for (DWORD i = 0; i < n; i++) {
        const float* p = reinterpret_cast<const float*>(static_cast<const uint8_t*>(v) + size_t(i) * stride);
        // The world-space point (homogeneous: a world matrix may have a w column).
        float wp[4];
        BlendPoint(p, p + 3, blend, worlds, wp);
        alignas(16) float clip[4];
        const __m128 c = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(wp[0]), vp0),
                                               _mm_mul_ps(_mm_set1_ps(wp[1]), vp1)),
                                    _mm_add_ps(_mm_mul_ps(_mm_set1_ps(wp[2]), vp2),
                                               _mm_mul_ps(_mm_set1_ps(wp[3]), vp3)));
        _mm_store_ps(clip, c);
        const float cx = clip[0], cy = clip[1], cz = clip[2], cw = clip[3];
        const float fx = (cx + cw) * 0.5f, fy = (cy + cw) * 0.5f;
        const DWORD code = ClipCode01(fx, fy, cz, cw) | PlaneCodes(wp, planesOn);
        orCodes |= code;
        andC &= code;
        if (extents) clipPoints_[i] = {fx, fy, cz, cw}, clipCodes_[i] = WORD(code);
        if (!code && extents && cw != 0) {
            const float rhw = 1.0f / cw;
            GrowExtents(ext_, cx * rhw * (vp.dwWidth * 0.5f) + vp.dwX + vp.dwWidth * 0.5f,
                        -cy * rhw * (vp.dwHeight * 0.5f) + vp.dwY + vp.dwHeight * 0.5f);
            grew = true;
        }
    }
    if (grew) WidenExtents(ext_, View(), ExtentsWider());
    *andCodes = andC;
    return orCodes;
}

DWORD Device7::TlCodes(const uint8_t* v, UINT stride, DWORD n, bool extents, WORD* codes, DWORD* andCodes) {
    return TlClipCodes(v, stride, n, View(), rs_[D3DRENDERSTATE_ZENABLE] != 0, extents ? &ext_ : nullptr, GuardBand(), codes, andCodes);
}

// The game asks for the clip status, or sets it to read it after a draw: drawing keeps it from now on.
void Device7::StartClipStatus() {
    if (!csTracking_) DD2D9_LOG("Direct3D: the game uses the clip status: drawing updates it from now on");
    csTracking_ = true;
}

HRESULT Device7::SetClipStatus(D3DCLIPSTATUS* cs) {
    if (!cs) return DDERR_INVALIDPARAMS;
    if (cs->dwFlags & D3DCLIPSTATUS_EXTENTS3) return DDERR_INVALIDPARAMS;
    Guard g;
    StartClipStatus();
    if (cs->dwFlags & D3DCLIPSTATUS_STATUS) clipStatus_ = cs->dwStatus;
    if (cs->dwFlags & D3DCLIPSTATUS_EXTENTS2) {
        ext_[0] = cs->minx;
        ext_[1] = cs->miny;
        ext_[2] = cs->maxx;
        ext_[3] = cs->maxy;
    }
    return D3D_OK;
}

HRESULT Device7::GetClipStatus(D3DCLIPSTATUS* cs) {
    if (!cs) return DDERR_INVALIDPARAMS;
    Guard g;
    StartClipStatus();
    cs->dwFlags = D3DCLIPSTATUS_EXTENTS2;
    cs->dwStatus = clipStatus_;
    cs->minx = ext_[0];
    cs->miny = ext_[1];
    cs->maxx = ext_[2];
    cs->maxy = ext_[3];  // minz/maxz left alone
    return D3D_OK;
}

// ComputeSphereVisibility: the box test of S §ComputeSphereVisibility, on world x view x
// projection with the viewport's 0..w clip volume.
HRESULT Device7::ComputeSphereVisibility(D3DVECTOR* centers, D3DVALUE* radii, DWORD n, DWORD, DWORD* ret) {
    if (!centers || !radii || !ret) return DDERR_INVALIDPARAMS;
    Guard l;
    D3DMATRIX wv, wvp;
    MatMul(&wv, world_, view_);
    MatMul(&wvp, wv, proj_);
    const DWORD planesOn = rs_[D3DRENDERSTATE_CLIPPLANEENABLE] & 0x3F;
    const __m128 m0 = _mm_loadu_ps(&wvp._11), m1 = _mm_loadu_ps(&wvp._21);
    const __m128 m2 = _mm_loadu_ps(&wvp._31), m3 = _mm_loadu_ps(&wvp._41);
    const __m128 w0 = _mm_loadu_ps(&world_._11), w1 = _mm_loadu_ps(&world_._21);
    const __m128 w2 = _mm_loadu_ps(&world_._31), w3 = _mm_loadu_ps(&world_._41);
    for (DWORD s = 0; s < n; s++) {
        DWORD uni = 0, inter = 0xFFF;
        for (int k = 0; k < 8; k++) {
            const float x = centers[s].x + ((k & 1) ? radii[s] : -radii[s]);
            const float y = centers[s].y + ((k & 2) ? radii[s] : -radii[s]);
            const float z = centers[s].z + ((k & 4) ? radii[s] : -radii[s]);
            const __m128 vx = _mm_set1_ps(x), vy = _mm_set1_ps(y), vz = _mm_set1_ps(z);
            alignas(16) float clip[4];
            _mm_store_ps(clip, _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, m0), _mm_mul_ps(vy, m1)),
                                          _mm_add_ps(_mm_mul_ps(vz, m2), m3)));
            const float cx = clip[0], cy = clip[1], cz = clip[2], cw = clip[3];
            DWORD code = ClipCode01((cx + cw) * 0.5f, (cy + cw) * 0.5f, cz, cw);
            if (planesOn) {
                alignas(16) float wp[4];
                _mm_store_ps(wp, _mm_add_ps(_mm_add_ps(_mm_mul_ps(vx, w0), _mm_mul_ps(vy, w1)),
                                            _mm_add_ps(_mm_mul_ps(vz, w2), w3)));
                wp[3] = 1.0f;
                code |= PlaneCodes(wp, planesOn);
            }
            uni |= code;
            inter &= code;
        }
        ret[s] = uni | (inter << 12);
    }
    return D3D_OK;
}

HRESULT VertexBuffer7::Optimize(IDirect3DDevice7* device, DWORD flags) {
    if (!device) return DDERR_INVALIDOBJECT;
    if (flags) return DDERR_INVALIDPARAMS;
    Guard l;
    // ValidateFVF (V §8.8).
    const DWORD tex = (fvf_ >> 8) & 0xF;
    const DWORD pos = fvf_ & 0x0E;
    const DWORD sizeBits = fvf_ >> 16;
    const bool sizeOk = tex >= 8 || !(sizeBits >> (2 * tex));
    if (!sizeOk || (fvf_ & 0xF001) || pos == 0 || (pos == D3DFVF_XYZRHW && (fvf_ & D3DFVF_NORMAL)))
        return DDERR_INVALIDPARAMS;
    if (optimized_) return D3DERR_VERTEXBUFFEROPTIMIZED;
    if (locks_) return D3DERR_VERTEXBUFFERLOCKED;
    optimized_ = true;
    if (!gpuVb_ && count_ && stride_) gpuVb_ = NewGpuVb(d3d_->dd_->GetGpu());
    return D3D_OK;
}

// ---------------------------------------------------------------- ProcessVertices (V §8.5)

// Vertex fog (V §9): on with FOGENABLE and a FOGVERTEXMODE; its factor at the eye-space point
// P, from its z or its distance.
static bool VertexFogOn(const DWORD* rs) {
    const DWORD fogMode = rs[D3DRENDERSTATE_FOGVERTEXMODE];
    return rs[D3DRENDERSTATE_FOGENABLE] == TRUE && fogMode != D3DFOG_NONE && fogMode != 0xFFFFFFFF;
}

static float VertexFog(const DWORD* rs, Vec3 P) {
    const DWORD fogMode = rs[D3DRENDERSTATE_FOGVERTEXMODE];
    const float dist = rs[D3DRENDERSTATE_RANGEFOGENABLE] == TRUE ? sqrtf(Dot(P, P)) : P.z;
    auto rsf = [&](DWORD st) {
        float f;
        memcpy(&f, &rs[st], 4);
        return f;
    };
    float f = 1.0f;
    if (fogMode == D3DFOG_LINEAR) {
        const float st = rsf(D3DRENDERSTATE_FOGSTART), en = rsf(D3DRENDERSTATE_FOGEND);
        f = dist < st ? 1.0f : dist >= en ? 0.0f : (en - dist) / (en - st);
    } else if (fogMode == D3DFOG_EXP) {
        f = expf(-dist * rsf(D3DRENDERSTATE_FOGDENSITY));
    } else if (fogMode == D3DFOG_EXP2) {
        const float k = dist * rsf(D3DRENDERSTATE_FOGDENSITY);
        f = expf(-k * k);
    }
    return f;
}

// Direct3D 7's lighting of a vertex on the CPU, as XP's front end does it for a HAL or software
// device (V §8.5, §9): for ProcessVertices, and for the draws of a device with more lights
// enabled than the GPU lights at once, or a spot light with a falloff (Device7::LightOnCpu).
struct Lighter {
    struct L {
        const D3DLIGHT7* l;
        Vec3 pos, dir;           // camera space
        float cosTheta, cosPhi;  // a spot light's cones' half angles
    };
    std::vector<L> lights;
    const Device7* dev = nullptr;
    Color ambient = {};
    bool draw = false, colorVertex = false, normalize = false, local = false, specular = false;
    float power = 0.0f;

    // The enabled lights in camera space, the material and the states. draw: for a draw
    // (specular only with SPECULARENABLE, ShinePower's power); else ProcessVertices
    // (specular always, a power of 0 the last one above 0). May throw std::bad_alloc.
    void Setup(const Device7* d, bool forDraw) {
        dev = d;
        draw = forDraw;
        lights.clear();
        for (const Device7::Light& s : d->lights_)
            if (s.set && s.enabled)
                lights.push_back({&s.l, XformPoint({s.l.dvPosition.x, s.l.dvPosition.y, s.l.dvPosition.z}, d->view_),
                                  Norm(XformDir({s.l.dvDirection.x, s.l.dvDirection.y, s.l.dvDirection.z}, d->view_)),
                                  cosf(s.l.dvTheta * 0.5f), cosf(s.l.dvPhi * 0.5f)});
        ambient = FromArgb(d->rs_[D3DRENDERSTATE_AMBIENT]);
        colorVertex = d->rs_[D3DRENDERSTATE_COLORVERTEX] == TRUE;
        // Normalized only with NORMALIZENORMALS: a world or view that shrinks makes the normal
        // longer and the light stronger, saturating (Wine's test_fog_process_vertices on
        // Windows: z scaled by 0.375 gives full specular where a unit normal gives 57%).
        normalize = d->rs_[D3DRENDERSTATE_NORMALIZENORMALS] == TRUE;
        local = d->rs_[D3DRENDERSTATE_LOCALVIEWER] == TRUE;
        // Power 0: ProcessVertices keeps the last power above 0, on every device (Wine's
        // test_specular_lighting on Windows); drawing, ShinePower's.
        power = draw ? d->ShinePower() : d->mat_.dvPower > 0 ? d->mat_.dvPower : d->pvPower_;
        specular = draw ? d->rs_[D3DRENDERSTATE_SPECULARENABLE] == TRUE && d->Shines() : power > 0;
    }

    // The lit colours of a vertex at P (camera space) with normal n (the model's; null: none),
    // through the normal matrices nms (one per world matrix with vertex blending: `blend`
    // weights, the last matrix weighted 1 - their sum). vd, vs: the vertex's own colours
    // (null: none). *spec: the specular colour, its alpha the material's.
    void Light(Vec3 P, const float* n, const D3DMATRIX* nms, const float* weights, DWORD blend, const DWORD* vd,
               const DWORD* vs, DWORD* diffuse, Color* spec) const {
        const D3DMATERIAL7& m = dev->mat_;
        auto source = [&](DWORD state, const D3DCOLORVALUE& mc) {
            const DWORD s = dev->rs_[state];
            if (colorVertex && s == D3DMCS_COLOR1 && vd) return FromArgb(*vd);
            if (colorVertex && s == D3DMCS_COLOR2 && vs) return FromArgb(*vs);
            return FromCv(mc);
        };
        const Color md = source(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, m.dcvDiffuse);
        const Color ma = source(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, m.dcvAmbient);
        const Color ms = source(D3DRENDERSTATE_SPECULARMATERIALSOURCE, m.dcvSpecular);
        const Color me = source(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, m.dcvEmissive);
        // Blended: the matrices' normals weighted, the sum as it comes (test_lighting: weights
        // 0.2 and 0.8 of normals at right angles light 0.8), normalized as one normal is (each
        // light's function does it, V §9; D3D9 too).
        auto xn = [&](const D3DMATRIX& nm) { return XformDir({n[0], n[1], n[2]}, nm); };
        Vec3 N = {0, 0, 0};
        if (n && !blend) {
            N = xn(nms[0]);
        } else if (n) {
            float sum = 0;
            for (DWORD k = 0; k <= blend; k++) {
                const float w = k < blend ? weights[k] : 1.0f - sum;
                sum += k < blend ? w : 0;
                const Vec3 t = xn(nms[k]);
                N = {N.x + t.x * w, N.y + t.y * w, N.z + t.z * w};
            }
        }
        if (n && normalize) N = Norm(N);
        Color d = {ambient.r * ma.r + me.r, ambient.g * ma.g + me.g, ambient.b * ma.b + me.b, md.a};
        Color s = {0, 0, 0, 0};
        for (const L& l : lights) {
            Vec3 Ld;
            float att = 1.0f;
            if (l.l->dltType == D3DLIGHT_DIRECTIONAL) {
                Ld = {-l.dir.x, -l.dir.y, -l.dir.z};
            } else {
                const Vec3 toL = Sub(l.pos, P);
                const float dist = sqrtf(Dot(toL, toL));
                if (dist > l.l->dvRange) continue;
                Ld = dist > 0 ? Vec3{toL.x / dist, toL.y / dist, toL.z / dist} : Vec3{0, 0, 1};
                const float a = l.l->dvAttenuation0 + l.l->dvAttenuation1 * dist + l.l->dvAttenuation2 * dist * dist;
                att = a > 0 ? 1.0f / a : 1.0f;
                if (l.l->dltType == D3DLIGHT_SPOT) {
                    const float rho = -Dot(Ld, l.dir);
                    const float ct = l.cosTheta, cp = l.cosPhi;
                    if (rho <= cp) continue;
                    if (rho < ct && ct > cp) {
                        const float k = (rho - cp) / (ct - cp);
                        att *= l.l->dvFalloff == 1.0f ? k : powf(k, l.l->dvFalloff);
                    }
                }
            }
            const Color la = FromCv(l.l->dcvAmbient), ld = FromCv(l.l->dcvDiffuse), ls = FromCv(l.l->dcvSpecular);
            d.r += la.r * ma.r * att;
            d.g += la.g * ma.g * att;
            d.b += la.b * ma.b * att;
            const float nl = Dot(N, Ld);
            if (nl <= 0) continue;
            d.r += ld.r * md.r * nl * att;
            d.g += ld.g * md.g * nl * att;
            d.b += ld.b * md.b * nl * att;
            if (specular) {
                const Vec3 eye = local ? Norm(Vec3{-P.x, -P.y, -P.z}) : Vec3{0, 0, -1};  // toward the viewer
                const Vec3 H = Norm({Ld.x + eye.x, Ld.y + eye.y, Ld.z + eye.z});
                const float nh = Dot(N, H);
                if (nh > 0) {
                    const float k = powf(nh, power) * att;
                    s.r += ls.r * ms.r * k;
                    s.g += ls.g * ms.g * k;
                    s.b += ls.b * ms.b * k;
                }
            }
        }
        *diffuse = ToArgb(d);
        s.a = ms.a;  // (Wine's test on Windows)
        *spec = s;
    }
};

// The vertices of a draw lit here (Lighter; when: DrawCommon): copied into lit_ with the lit
// diffuse and specular colours in place of (or added to) their own, the rest as it is. D3D9 then draws them with its lighting off: it
// takes the colours from the vertices, transforms, fogs and textures as before. Only the
// vertices the indices reach are lit (a vertex buffer's draw often names the whole buffer for
// a few triangles): the count becomes the highest one's index + 1, the ones below the lowest
// stay zero, never read. The call's vertices, their format and stride become the lit ones'.
// False without the memory for them.
bool Device7::LightOnCpu(GpuContext::DrawCall* c) {
    const DWORD inFvf = c->fvf, outFvf = inFvf | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;
    const Layout in(inFvf);
    // Where the colours go: after the position, the normal and the reserved DWORD.
    UINT colours = FvfSize(inFvf & 0x0E);
    if (inFvf & D3DFVF_NORMAL) colours += 12;
    if (inFvf & D3DFVF_RESERVED1) colours += 4;
    const UINT inRest = colours + (in.diffuse >= 0 ? 4 : 0) + (in.specular >= 0 ? 4 : 0);  // the texture coordinates
    const UINT inStride = c->stride, outStride = inStride - inRest + colours + 8;
    DWORD lo = 0;
    if (c->indices) {
        WORD l, h;
        IndexRangeOf(c->indices, c->indexCount, &l, &h);
        if (l <= h) lo = l, c->vertexCount = DWORD(h) + 1;  // (all below the count: SafeIndices)
    }
    const DWORD count = c->vertexCount;
    static Lighter lighter;  // (its list of lights kept from draw to draw: g_lock held)
    try {
        lighter.Setup(this, true);
        lit_.resize(size_t(outStride) * count);
    } catch (const std::exception&) {
        return false;
    }
    memset(lit_.data(), 0, size_t(outStride) * lo);
    // Vertex blending as the draw does it: min(the FVF's weights, VERTEXBLEND, 3) weights after
    // the position, a normal matrix per world matrix (see Process).
    const DWORD posType = inFvf & 0x0E, betas = posType >= 0x06 ? (posType - 0x04) / 2 : 0;
    const DWORD blend = std::min<DWORD>(std::min<DWORD>(rs_[D3DRENDERSTATE_VERTEXBLEND], betas), 3);
    const D3DMATRIX* worlds[4] = {&world_, &world1_, &world2_, &world3_};
    D3DMATRIX wv, nms[4];
    MatMul(&wv, world_, view_);
    for (DWORD k = 0; k <= blend; k++) {
        D3DMATRIX m;
        if (blend) MatMul(&m, *worlds[k], view_);
        else m = wv;
        nms[k] = NormalMatrix(m);
    }
    const uint8_t* src = c->Vertex(0);
    for (DWORD i = lo; i < count; i++) {
        const uint8_t* s = src + size_t(i) * inStride;
        uint8_t* o = lit_.data() + size_t(i) * outStride;
        const float* p = reinterpret_cast<const float*>(s);
        Vec3 P;
        if (blend) {  // the blended world-space point, through the view
            float acc[4];
            BlendPoint(p, p + 3, blend, worlds, acc);
            const float aw = acc[3] != 0.0f ? 1.0f / acc[3] : 1.0f;
            P = XformPoint({acc[0] * aw, acc[1] * aw, acc[2] * aw}, view_);
        } else {
            P = XformPoint({p[0], p[1], p[2]}, wv);
        }
        DWORD vd = 0, vs = 0, diffuse;
        if (in.diffuse >= 0) memcpy(&vd, s + in.diffuse, 4);
        if (in.specular >= 0) memcpy(&vs, s + in.specular, 4);
        Color spec;
        lighter.Light(P, in.normal >= 0 ? reinterpret_cast<const float*>(s + in.normal) : nullptr, nms, p + 3, blend,
                      in.diffuse >= 0 ? &vd : nullptr, in.specular >= 0 ? &vs : nullptr, &diffuse, &spec);
        const DWORD specular = ToArgb(spec);
        memcpy(o, s, colours);
        memcpy(o + colours, &diffuse, 4);
        memcpy(o + colours + 4, &specular, 4);
        memcpy(o + colours + 8, s + inRest, inStride - inRest);
    }
    c->fvf = outFvf;
    c->Replace(lit_.data(), outStride);
    return true;
}

// gpulights=on: a draw of a device with more lights enabled than D3D9 lights at once, lit
// by the lighting vertex shader (gpulit.cpp) with Lighter's model, every enabled light; and
// with gpups, any untransformed draw with table fog (lit or not). Vertex blending, and
// texture coordinates generated or transformed, by a variant of the shader (gpulitx.cpp).
// False: more lights or instructions than the shader takes, or stages the fixed pixel
// pipeline can't be given coordinates for; drawn the usual way.
bool Device7::LitOnGpu(const GpuContext::DrawCall& c) {
    const DWORD fvf = c.fvf;
    // (The stages up to the first disabled one: those D3D9 draws with. Direct3D 7's default
    // index is 0 at every stage; with gpups the shader routes each stage to its set.)
    LitKey key;
    memset(&key, 0, sizeof key);  // (compared as bytes)
    float texture[32][4];
    bool made = false, transformed = false;
    const DWORD sets = std::min<DWORD>((fvf >> 8) & 0xF, 8);
    for (DWORD s = 0; s < 8 && tss_[s][D3DTSS_COLOROP] != D3DTOP_DISABLE; s++) {
        const DWORD tci = TexCoordIndex(s), set = tci & 7, gen = tci >> 16;
        if (tci != s && !g_config.gpuPs) return false;
        key.stages = uint8_t(s + 1);
        if (gen > 3) return false;  // (past D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR)
        key.source[s] = uint8_t(gen ? LitKey::kNormal + gen - 1 : set);
        static const uint8_t kSize[4] = {2, 3, 4, 1};  // (D3DFVF_TEXCOORDSIZEn)
        key.size[s] = !gen && set < sets ? kSize[(fvf >> (16 + 2 * set)) & 3] : 4;
        key.transform[s] = (tss_[s][D3DTSS_TEXTURETRANSFORMFLAGS] & 0xFF) != D3DTTFF_DISABLE;
        const D3DMATRIX tm = TextureMatrix(s);
        memcpy(texture[s * 4], &tm._11, sizeof(D3DMATRIX));
        transformed |= key.transform[s] != 0;
        made |= gen || key.transform[s];
    }
    key.blend = uint8_t(blendSent_);
    key.normalize = rs_[D3DRENDERSTATE_NORMALIZENORMALS] == TRUE;
    const bool variant = made || key.blend;
    const Layout in(fvf);
    D3DMATRIX wv, wvp;
    MatMul(&wv, world_, view_);
    MatMul(&wvp, wv, proj_);
    const D3DMATRIX nmat = NormalMatrix(wv);
    GpuContext::LitParams lp = {};
    memcpy(lp.toClip, &wvp._11, sizeof lp.toClip);
    lp.rectFromVp = true;
    float worlds[16][4], normals[12][4];
    if (variant) {
        lp.variant = &key;
        if (transformed) lp.texture = texture;
    }
    if (key.blend) {  // (the blended point is the world's: the view and projection only)
        D3DMATRIX vp, m;
        MatMul(&vp, view_, proj_);
        memcpy(lp.toClip, &vp._11, sizeof lp.toClip);
        const D3DMATRIX* const w[4] = {&world_, &world1_, &world2_, &world3_};
        for (DWORD k = 0; k <= key.blend; k++) {
            memcpy(worlds[k * 4], &w[k]->_11, sizeof(D3DMATRIX));
            MatMul(&m, *w[k], view_);
            m = NormalMatrix(m);
            memcpy(normals[k * 3], &m._11, sizeof(float) * 12);
        }
        lp.worlds = worlds, lp.normals = normals;
    }
    lp.planes = rs_[D3DRENDERSTATE_CLIPPLANEENABLE] & 0x3F;
    if (lp.planes && !ClipSpacePlanes(lp.plane)) return false;
    auto set = [&](int reg, float a, float b, float c, float e) {
        float* f = lp.c[reg - 4];
        f[0] = a, f[1] = b, f[2] = c, f[3] = e;
    };
    const float(*Wv)[4] = reinterpret_cast<const float(*)[4]>(key.blend ? &view_._11 : &wv._11);
    const float(*Nm)[4] = reinterpret_cast<const float(*)[4]>(&nmat._11);
    for (int r = 0; r < 4; r++) set(4 + r, Wv[r][0], Wv[r][1], Wv[r][2], Wv[r][3]);
    for (int r = 0; r < 3; r++) set(8 + r, Nm[r][0], Nm[r][1], Nm[r][2], 0);
    const D3DMATERIAL7& m = mat_;
    set(11, ShinePower(), 0, 0, 0);
    // Each material colour's source (Lighter::Light's `source`): the vertex's diffuse or
    // specular where COLORVERTEX asks for one it has, else the material's.
    const bool colorVertex = rs_[D3DRENDERSTATE_COLORVERTEX] == TRUE;
    const DWORD states[4] = {D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, D3DRENDERSTATE_AMBIENTMATERIALSOURCE,
                             D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DRENDERSTATE_EMISSIVEMATERIALSOURCE};
    const D3DCOLORVALUE* own[4] = {&m.dcvDiffuse, &m.dcvAmbient, &m.dcvSpecular, &m.dcvEmissive};
    for (int k = 0; k < 4; k++) {
        const DWORD s = rs_[states[k]];
        const bool fromD = colorVertex && s == D3DMCS_COLOR1 && in.diffuse >= 0;
        const bool fromS = colorVertex && s == D3DMCS_COLOR2 && in.specular >= 0;
        const float km = fromD || fromS ? 0.0f : 1.0f;
        set(12 + k, 0, fromD ? 1.0f : 0.0f, fromS ? 1.0f : 0.0f, 0);
        set(16 + k, own[k]->r * km, own[k]->g * km, own[k]->b * km, own[k]->a * km);
    }
    const Color amb = FromArgb(rs_[D3DRENDERSTATE_AMBIENT]);
    set(20, amb.r, amb.g, amb.b, 0);
    // Vertex fog as SendFog sends it to D3D9 (its exp rule, its start equal to end), where
    // no table fog is on (that one D3D9 takes from the position).
    DWORD mode = rs_[140];
    if ((mode == D3DFOG_EXP || mode == D3DFOG_EXP2) && rs_[137] != TRUE && (fvf & D3DFVF_SPECULAR)) mode = D3DFOG_NONE;
    float st, en;
    memcpy(&st, &rs_[36], 4);
    memcpy(&en, &rs_[37], 4);
    if (st == en && std::isfinite(st) && rs_[35] == D3DFOG_NONE && mode == D3DFOG_LINEAR) st = 2e9f, en = 1e9f;
    float dens;
    memcpy(&dens, &rs_[38], 4);
    set(22, st, en, dens, en != st ? 1.0f / (en - st) : 1e30f);  // (start = end: a step, lit.vsa)
    const bool fog = rs_[28] == TRUE && rs_[35] == D3DFOG_NONE && mode != D3DFOG_NONE && mode != 0xFFFFFFFF;
    BOOL* b = lp.b;
    b[0] = rs_[D3DRENDERSTATE_LIGHTING] == TRUE, b[1] = rs_[D3DRENDERSTATE_SPECULARENABLE] == TRUE && Shines(), b[2] = FALSE;
    b[3] = key.normalize, b[4] = rs_[D3DRENDERSTATE_LOCALVIEWER] == TRUE;
    b[5] = fog, b[6] = mode == D3DFOG_LINEAR, b[7] = mode == D3DFOG_EXP, b[8] = mode == D3DFOG_EXP2;
    b[9] = rs_[D3DRENDERSTATE_RANGEFOGENABLE] == TRUE, b[10] = in.diffuse >= 0, b[11] = in.specular >= 0;
    b[12] = TRUE, b[13] = FALSE;  // (specular alpha: the material's, Lighter; b13 any spot light, below)
    static float L[kLitMaxLights * 8][4];  // (g_lock held)
    UINT nl = 0;
    for (const Light& s : lights_) {
        if (!b[0]) break;  // (LIGHTING off: here for the table fog alone)
        if (!s.set || !s.enabled) continue;
        if (nl == (variant ? kLitVariantLights : kLitMaxLights)) return false;
        const D3DLIGHT7& l = s.l;
        const Vec3 pos = XformPoint({l.dvPosition.x, l.dvPosition.y, l.dvPosition.z}, view_);
        const Vec3 dir = Norm(XformDir({l.dvDirection.x, l.dvDirection.y, l.dvDirection.z}, view_));
        const bool directional = l.dltType == D3DLIGHT_DIRECTIONAL, spot = l.dltType == D3DLIGHT_SPOT;
        if (spot) b[13] = TRUE;
        float ct = cosf(l.dvTheta * 0.5f), cp = cosf(l.dvPhi * 0.5f), k = 0.0f;
        if (spot && ct > cp) k = 1.0f / (ct - cp);
        else ct = -2.0f;  // (no falloff between the cones: Lighter's rho < ct && ct > cp)
        if (!spot) cp = -2.0f;
        const float row[8][4] = {{l.dcvDiffuse.r, l.dcvDiffuse.g, l.dcvDiffuse.b, directional ? 1.0f : 0.0f},
                                 {pos.x, pos.y, pos.z, l.dvRange},
                                 {-dir.x, -dir.y, -dir.z, 0},
                                 {dir.x, dir.y, dir.z, 1},
                                 {l.dvAttenuation0, l.dvAttenuation1, l.dvAttenuation2, 0},
                                 {ct, cp, k, l.dvFalloff},
                                 {l.dcvSpecular.r, l.dcvSpecular.g, l.dcvSpecular.b, 0},
                                 {l.dcvAmbient.r, l.dcvAmbient.g, l.dcvAmbient.b, 0}};
        memcpy(&L[nl * 8], row, sizeof row);
        nl++;
    }
    lp.lights = L;
    lp.nLights = nl;
    return ctx_.DrawLit(lp, c);
}

// Does the processing of V §8.5 on the CPU: transform (always), clip codes (D3DVOP_CLIP),
// lighting (D3DVOP_LIGHT, whatever D3DRENDERSTATE_LIGHTING says), extents (D3DVOP_EXTENTS).
static HRESULT Process(VertexBuffer7* dstVb, DWORD op, DWORD dstIndex, DWORD count, const uint8_t* src, UINT srcStride,
                       DWORD srcFvf, Device7* dev, DWORD flags, const uint8_t* srcEnd) {
    const Layout in(srcFvf), out(dstVb->fvf_);
    // V §8.5 step 6: lit with specular or fog needs a destination specular; the destination
    // has at least the source's texture coordinates, with their size bits.
    if ((op & D3DVOP_LIGHT) && (dev->rs_[D3DRENDERSTATE_SPECULARENABLE] || dev->rs_[D3DRENDERSTATE_FOGENABLE]) &&
        out.specular < 0)
        return D3DERR_INVALIDVERTEXFORMAT;
    if (out.texCount < in.texCount) return D3DERR_INVALIDVERTEXFORMAT;
    {
        const DWORD used = (1u << (2 * in.texCount)) - 1;  // (at most 8 sets)
        const DWORD srcBits = (srcFvf >> 16) & used, dstBits = (dstVb->fvf_ >> 16) & used;
        if ((dstBits & srcBits) != srcBits) return D3DERR_INVALIDVERTEXFORMAT;
    }
    if (dstIndex >= dstVb->count_) return D3D_OK;
    count = std::min(count, dstVb->count_ - dstIndex);
    const bool dstRhw = (dstVb->fvf_ & 0x0E) == D3DFVF_XYZRHW;
    D3DMATRIX wv, wvp, vp4;
    MatMul(&wv, dev->world_, dev->view_);
    MatMul(&wvp, wv, dev->proj_);
    MatMul(&vp4, dev->view_, dev->proj_);
    // Weights read: VERTEXBLEND's count (at most 3), the floats after the position whatever
    // the FVF says is there (Wine's test_process_vertices on Windows: an FVF without
    // weights blends with its next values as weights); past the source's end, 0.
    const DWORD blend = std::min<DWORD>(dev->rs_[D3DRENDERSTATE_VERTEXBLEND], 3);
    // Normals through the transpose of the inverse of the whole 4x4 world x view, its upper
    // 3x3 (right under non-uniform scale): XP's (Wine's test_lighting on Windows: a
    // non-affine world turns the normal to zero, a singular one, with no inverse, too:
    // both light black). With vertex blending, one per world matrix (below).
    const D3DMATRIX* worlds[4] = {&dev->world_, &dev->world1_, &dev->world2_, &dev->world3_};
    D3DMATRIX nms[4];
    for (DWORD k = 0; k <= blend; k++) {
        D3DMATRIX m;
        if (blend) MatMul(&m, *worlds[k], dev->view_);
        else m = wv;
        nms[k] = NormalMatrix(m);
    }
    const D3DVIEWPORT7& vp = dev->vp_;
    const ViewRect view = dev->View();
    const bool clip = (op & D3DVOP_CLIP) != 0, light = (op & D3DVOP_LIGHT) != 0;
    const bool extents = (op & D3DVOP_EXTENTS) != 0, noCopy = (flags & D3DPV_DONOTCOPYDATA) != 0;
    Lighter lighter;
    try {
        if (light) lighter.Setup(dev, false);
    } catch (const std::exception&) {
        return DDERR_OUTOFMEMORY;
    }
    // The user clip planes give clip codes too (GEN0-5, from the world-space point).
    const DWORD planesOn = clip ? dev->rs_[D3DRENDERSTATE_CLIPPLANEENABLE] & 0x3F : 0;
    const bool fog = VertexFogOn(dev->rs_);
    bool grew = false;
    DWORD orCodes = 0, andCodes = 0xFFFF;
    const __m128 m0 = _mm_loadu_ps(&wvp._11), m1 = _mm_loadu_ps(&wvp._21);
    const __m128 m2 = _mm_loadu_ps(&wvp._31), m3 = _mm_loadu_ps(&wvp._41);
    const __m128 v0 = _mm_loadu_ps(&vp4._11), v1 = _mm_loadu_ps(&vp4._21);
    const __m128 v2 = _mm_loadu_ps(&vp4._31), v3 = _mm_loadu_ps(&vp4._41);
    const __m128 wr0 = _mm_loadu_ps(&dev->world_._11), wr1 = _mm_loadu_ps(&dev->world_._21);
    const __m128 wr2 = _mm_loadu_ps(&dev->world_._31), wr3 = _mm_loadu_ps(&dev->world_._41);
    for (DWORD i = 0; i < count; i++) {
        const uint8_t* v = src + size_t(i) * srcStride;
        uint8_t* o = dstVb->mem_.data() + size_t(dstIndex + i) * dstVb->stride_;
        const float* p = reinterpret_cast<const float*>(v + in.pos);
        Vec3 pos = {p[0], p[1], p[2]};
        float cx, cy, cz, cw;
        float wp[4];  // the world-space point, for the user clip planes
        float weights[3] = {0, 0, 0};
        for (DWORD k = 0; k < blend; k++)
            if (reinterpret_cast<const uint8_t*>(p + 3 + k + 1) <= srcEnd) weights[k] = p[3 + k];
        if (blend) {
            // Vertex blending: the matrices' whole (4-component) results blended, then view
            // and projection (test_process_vertices: a world with a w column).
            float acc[4];
            BlendPoint(p, weights, blend, worlds, acc);
            memcpy(wp, acc, sizeof(wp));
            alignas(16) float point[4];
            const __m128 c = _mm_add_ps(_mm_add_ps(_mm_mul_ps(_mm_set1_ps(acc[0]), v0),
                                                   _mm_mul_ps(_mm_set1_ps(acc[1]), v1)),
                                        _mm_add_ps(_mm_mul_ps(_mm_set1_ps(acc[2]), v2),
                                                   _mm_mul_ps(_mm_set1_ps(acc[3]), v3)));
            _mm_store_ps(point, c);
            cx = point[0], cy = point[1], cz = point[2], cw = point[3];
            // Lighting below works in world space through view only (the blended point).
            const float aw = acc[3] != 0.0f ? 1.0f / acc[3] : 1.0f;
            pos = {acc[0] * aw, acc[1] * aw, acc[2] * aw};
        } else {
            const __m128 px = _mm_set1_ps(pos.x), py = _mm_set1_ps(pos.y), pz = _mm_set1_ps(pos.z);
            alignas(16) float point[4];
            _mm_store_ps(point, _mm_add_ps(_mm_add_ps(_mm_mul_ps(px, m0), _mm_mul_ps(py, m1)),
                                           _mm_add_ps(_mm_mul_ps(pz, m2), m3)));
            cx = point[0], cy = point[1], cz = point[2], cw = point[3];
            if (planesOn) {
                _mm_storeu_ps(wp, _mm_add_ps(_mm_add_ps(_mm_mul_ps(px, wr0), _mm_mul_ps(py, wr1)),
                                             _mm_add_ps(_mm_mul_ps(pz, wr2), wr3)));
            }
        }
        // The front end's 0..w clip volume (V §7.3).
        const float fx = (cx + cw) * 0.5f, fy = (cy + cw) * 0.5f;
        DWORD code = 0;
        if (clip) {
            code = ClipCode01(fx, fy, cz, cw);
            if (planesOn) code |= dev->PlaneCodes(wp, planesOn);
            orCodes |= code;
            andCodes &= code;
        }
        const float rhw = cw != 0 ? 1.0f / cw : 0.0f;
        const float sx = cx * rhw * (vp.dwWidth * 0.5f) + vp.dwX + vp.dwWidth * 0.5f;
        const float sy = -cy * rhw * (vp.dwHeight * 0.5f) + vp.dwY + vp.dwHeight * 0.5f;
        // Past the viewport's sides alone and within the guard band: projected like the ones inside
        // (XP, 98 and Windows 11), where it has a place on the screen.
        const bool clipSpace = code && ((code & ~DWORD(kSides)) || !(cw > 0) || !dev->InGuardBand(sx, sy));
        // kInClipSpace (no D3DCLIP_ flag): the vertex is stored in clip space.
        if (clip && !dstVb->clip_.empty()) dstVb->clip_[dstIndex + i] = WORD(code | (clipSpace ? kInClipSpace : 0));
        float* po = reinterpret_cast<float*>(o);
        if (clipSpace) {  // outside: clip space (V §8.5)
            po[0] = fx;
            po[1] = fy;
            po[2] = cz;
            if (dstRhw) po[3] = cw;
        } else {
            po[0] = sx;
            po[1] = sy;
            po[2] = cz * rhw * (vp.dvMaxZ - vp.dvMinZ) + vp.dvMinZ;
            // Without an rhw slot XP writes it anyway, into the next vertex (Wine's test).
            if (dstRhw || o + 16 <= dstVb->mem_.data() + dstVb->mem_.size()) po[3] = rhw;
            if (extents)  // (a vertex past a side: to its edge)
                GrowExtents(dev->ext_, std::clamp(sx, view.x, view.x + view.w), std::clamp(sy, view.y, view.y + view.h)), grew = true;
        }
        // Colours.
        const DWORD srcDiffuse = in.diffuse >= 0 ? *reinterpret_cast<const DWORD*>(v + in.diffuse) : 0xFFFFFFFF;
        const DWORD srcSpecular = in.specular >= 0 ? *reinterpret_cast<const DWORD*>(v + in.specular) : 0;
        DWORD diffuse = srcDiffuse, specular = srcSpecular;
        if (light) {
            const Vec3 P = XformPoint(pos, blend ? dev->view_ : wv);
            // No normal: lit with a zero one (ambient and emissive only), as XP does.
            const float* n = in.normal >= 0 ? reinterpret_cast<const float*>(v + in.normal) : nullptr;
            Color s;
            lighter.Light(P, n, nms, weights, blend, in.diffuse >= 0 ? &srcDiffuse : nullptr,
                          in.specular >= 0 ? &srcSpecular : nullptr, &diffuse, &s);
            // The highlight, its alpha the material's; without one the vertex's own specular (XP, 98
            // and Windows 11). Fogged: the factor in the alpha of either.
            if (lighter.specular) specular = ToArgb(s);
            if (fog) {
                s.a = VertexFog(dev->rs_, P);
                specular = (specular & 0x00FFFFFF) | (ToArgb(s) & 0xFF000000);
            }
        }
        // Vertex fog without lighting too (V §8.5 step 8): the factor in specular alpha.
        const bool fogged = !light && fog && out.specular >= 0;
        if (fogged) {
            const float f = VertexFog(dev->rs_, XformPoint(pos, blend ? dev->view_ : wv));
            specular = (specular & 0x00FFFFFF) | (TruncToDword(std::clamp(f, 0.0f, 1.0f) * 255.0f + 0.5f) << 24);
        }
        if (out.diffuse >= 0 && (light || !noCopy)) *reinterpret_cast<DWORD*>(o + out.diffuse) = diffuse;
        if (out.specular >= 0 && (light || fogged || !noCopy)) *reinterpret_cast<DWORD*>(o + out.specular) = specular;
        if (!noCopy)
            for (DWORD t = 0; t < in.texCount; t++)
                memcpy(o + out.tex[t], v + in.tex[t], std::min(in.texSize[t], out.texSize[t]));
    }
    if (grew) WidenExtents(dev->ext_, dev->View(), dev->ExtentsWider());
    if (clip) {
        if (count) dev->clipStatus_ = MergeClipStatus(dev->clipStatus_, orCodes, andCodes);
        dstVb->hasClipCodes_ = true;
        dstVb->clipPlanes_ = planesOn;
    } else if (dstVb->clip_.size() >= size_t(dstIndex) + count) {
        // Written in screen space now: not clipped (V §8.5 step 8), whatever an earlier
        // clipping ProcessVertices left there.
        std::fill_n(dstVb->clip_.begin() + dstIndex, count, WORD(0));
    }
    return D3D_OK;
}

HRESULT VertexBuffer7::ProcessVertices(DWORD op, DWORD dst, DWORD count, IDirect3DVertexBuffer7* src, DWORD srcIndex,
                                       IDirect3DDevice7* device, DWORD flags) {
    if (!device) return DDERR_INVALIDPARAMS;  // XP faults
    Guard l;
    if (optimized_) return D3DERR_VERTEXBUFFEROPTIMIZED;
    Device7* dev = static_cast<Device7*>(device);
    if (!src) {
        // The destination's own vertices (V §8.5 step 3): transformed ones' clip codes and
        // extents, untransformed ones' clip status.
        if (dst >= count_) return D3D_OK;
        count = std::min(count, count_ - dst);
        const uint8_t* v = mem_.data() + size_t(dst) * stride_;
        DWORD andCodes;
        if ((fvf_ & 0x0E) != D3DFVF_XYZRHW) {
            if ((op & D3DVOP_CLIP) && (fvf_ & 0x0E) && count) {
                const DWORD orCodes = dev->ClipCodes(fvf_, v, stride_, count, false, &andCodes);
                dev->clipStatus_ = MergeClipStatus(dev->clipStatus_, orCodes, andCodes);
            }
            return D3D_OK;
        }
        WORD* codes = (op & D3DVOP_CLIP) && !clip_.empty() ? clip_.data() + dst : nullptr;
        const DWORD orCodes = dev->TlCodes(v, stride_, count, (op & D3DVOP_EXTENTS) != 0, codes, &andCodes);
        if ((op & D3DVOP_CLIP) && count) {
            dev->clipStatus_ = MergeClipStatus(dev->clipStatus_, orCodes, andCodes);
            hasClipCodes_ = true;
        }
        return D3D_OK;
    }
    VertexBuffer7* s = VB(src);
    if (srcIndex >= s->count_) return D3D_OK;
    count = std::min(count, s->count_ - srcIndex);
    return Process(this, op, dst, count, s->mem_.data() + size_t(srcIndex) * s->stride_, s->stride_, s->fvf_, dev, flags,
                   s->mem_.data() + s->mem_.size());
}

HRESULT VertexBuffer7::ProcessVerticesStrided(DWORD op, DWORD dst, DWORD count, D3DDRAWPRIMITIVESTRIDEDDATA* data,
                                              DWORD fvf, IDirect3DDevice7* device, DWORD flags) {
    if (!device || !data) return DDERR_INVALIDPARAMS;
    Guard l;
    if (optimized_) return D3DERR_VERTEXBUFFEROPTIMIZED;
    // The texture coordinate count is the destination's (V §8.5).
    const DWORD srcFvf = (fvf & ~DWORD(D3DFVF_TEXCOUNT_MASK)) | (fvf_ & D3DFVF_TEXCOUNT_MASK);
    if (dst >= count_) return D3D_OK;
    count = std::min(count, count_ - dst);  // what fits the destination: gathered no further
    std::vector<uint8_t> v;
    if (!Gather(srcFvf, *data, count, &v)) return DDERR_OUTOFMEMORY;
    return Process(this, op, dst, count, v.data(), FvfSize(srcFvf), srcFvf, static_cast<Device7*>(device), flags,
                   v.data() + v.size());
}

}  // namespace d7
}  // namespace dd2d9
