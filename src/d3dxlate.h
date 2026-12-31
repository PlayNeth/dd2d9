// Direct3D 3-7 state and clip codes as dd2d9's Direct3D 7 (d3d7*.cpp) and Direct3D 3-6
// (d3d6*.cpp) both need them: the translation to Direct3D 9 of what D3D9 has under other
// names or values (sampler states, ZBIAS, the colour key's alpha test), the bump map formats
// a hardware device lists, and the front end's clip codes and clip status
// (re/spec/d3d7-draw-vb.md §7). Includes d3d.h (never with d3d9.h).
#pragma once
#include "common.h"

#include <d3d.h>

#include <algorithm>
#include <vector>

namespace dd2d9 {

class Surface;

// A texture stage state that is a sampler state in D3D9 (filters, LOD bias, mip level,
// anisotropy, border colour): its D3D9 sampler state and value; false for the others. The
// address modes aren't translated here, as their callers decide which of ADDRESS, ADDRESSU
// and ADDRESSV is in force.
bool TssToSampler(DWORD type, DWORD value, DWORD* sampler, DWORD* value9);

// The bump map formats a hardware device lists where the GPU has them with the bump-mapping
// operations (DirectX 6 and 7: environment-mapped bump mapping), appended to list.
void AddBumpFormats(std::vector<DDPIXELFORMAT>* list);
// The luminance and alpha-only formats a hardware device lists where the GPU has them,
// appended to list in the order a card of the time had them (a Voodoo3 on XP SP3): L8, A8,
// A4L4, A8L8 for Direct3D 7. dx6: an IDirect3DDevice3's, which d3dim.dll filters through XP's
// DX6TextureEnumInclusionList (re/spec/d3d6-device.md §7.4): L8 and A8L8 alone.
void AddLuminanceFormats(std::vector<DDPIXELFORMAT>* list, bool dx6);
// The texture formats XP's software rasterizers list, in their order (XP SP3):
//   kSoftFull   Direct3D 7's RGB device, Direct3D 3's RGB and MMX devices: X8R8G8B8, A8R8G8B8,
//               R5G6B5, X1R5G5B5, 4-bit palettized, 8-bit palettized, A1R5G5B5, A4R4G4B4, L8, A8L8;
//   kSoftDx5    Direct3D 1 and 2's RGB device: the first six of those;
//   kSoftPal8   Direct3D 1 and 2's MMX and Ramp devices: 8-bit palettized alone.
// palettized: false leaves the palettized formats out of the first two (palettizedtextures=off).
enum SoftList { kSoftFull, kSoftDx5, kSoftPal8 };
void AddSoftwareFormats(std::vector<DDPIXELFORMAT>* list, SoftList which, bool palettized);

// ZBIAS (0-16) as D3D9's DEPTHBIAS, a fraction of the depth range: the factor Wine's ddraw
// used until 2011 (its zbias_factor). XP leaves the scale to the driver (S, ZBIAS: not
// determined); one unit is about a third of a 16-bit depth step and 84 steps of a 24-bit one.
// (Wine has since made one unit one depth step of the bound format.)
float ZBiasToDepthBias(DWORD zbias);

// COLORKEYENABLE as D3D9 gets it: the keyed texels were uploaded with alpha 0, and an alpha
// test drops them. That test runs on the stage output's alpha, while XP's key works on the
// texel alone, so stage 0's alpha op is changed where the game's ops would let a keyed texel
// through or drop the rest (Wine's test_colorkey_precision). rs: the render states by number;
// tss0: stage 0's texture stage states by type; tex0: stage 0's texture; alphaUsed:
// Stage0AlphaUsed's answer.
struct KeyedAlpha {
    DWORD alphaOp, alphaArg1, alphaArg2;  // stage 0's
    DWORD test[3];                        // ALPHATESTENABLE, ALPHAREF, ALPHAFUNC
};
KeyedAlpha KeyedAlphaState(const DWORD* rs, const DWORD* tss0, const Surface* tex0, bool alphaUsed);

// Whether stage 0's alpha shows other than through blending and the alpha test: a later stage
// reads it into its colour (BLENDCURRENTALPHA, CURRENT with ALPHAREPLICATE, the
// MODULATEALPHA_ADDCOLOR family), or it reaches a render target with alpha (targetAlpha).
// later: stages 1-7's texture stage states by type, null from the first stage that doesn't
// run; 0xFFFFFFFF (never set) is Direct3D's default.
bool Stage0AlphaUsed(const DWORD* const later[7], bool targetAlpha);

// The clip code of a point in the front end's 0..w clip volume (§7.3), given as x and y in
// that volume ((c + w) / 2 of D3D's), z and w: D3DCLIP_LEFT to D3DCLIP_BACK.
inline DWORD ClipCode01(float x, float y, float z, float w) {
    DWORD code = 0;
    if (x < 0) code |= D3DCLIP_LEFT;
    if (x > w) code |= D3DCLIP_RIGHT;
    if (y > w) code |= D3DCLIP_TOP;
    if (y < 0) code |= D3DCLIP_BOTTOM;
    if (z < 0) code |= D3DCLIP_FRONT;
    if (z > w) code |= D3DCLIP_BACK;
    return code;
}

// Strided data gathered into interleaved vertices of `stride` bytes, in FVF order (V §3), the
// position's `posSize`; false without the memory for them.
bool GatherStrided(DWORD fvf, const D3DDRAWPRIMITIVESTRIDEDDATA& d, DWORD n, UINT posSize, UINT stride,
                   std::vector<uint8_t>* out);

// ValidateDevice (S §ValidateDevice, §For dd2d9 17): XP asks the driver, and answers
// E_NOTIMPL without one, which games take for a setup that can't be drawn. dd2d9 has no
// driver to ask and can draw what Direct3D 7 can express, so its answer is its own: one pass,
// unless the stages in use go past what the device reports (GetCaps) or hold values that
// name nothing. tss: the 8 stages' states by Direct3D 7 number; textures: those with a
// texture set. *passes is 0 where it fails, as XP leaves it.
inline HRESULT ValidateStages(const DWORD (&tss)[8][64], DWORD textures, DWORD opCaps, DWORD maxStages, DWORD maxTextures,
                              DWORD* passes) {
    *passes = 0;
    // An operation the device has: 1 (DISABLE) to 24 (DOTPRODUCT3), each a bit of its caps.
    const auto has = [opCaps](DWORD op) { return op >= 1 && op <= 24 && (opCaps & (1u << (op - 1))); };
    // An argument: DIFFUSE to SPECULAR, with COMPLEMENT and ALPHAREPLICATE at most.
    const auto arg = [](DWORD a) { return (a & D3DTA_SELECTMASK) <= D3DTA_SPECULAR && !(a & ~DWORD(0x3F)); };
    // The arguments an operation reads: the first, the second, or both.
    const auto args = [&arg](DWORD op, DWORD a1, DWORD a2) {
        return (op == D3DTOP_SELECTARG2 || arg(a1)) && (op == D3DTOP_SELECTARG1 || arg(a2));
    };
    DWORD used = 0;
    for (DWORD s = 0; s < 8; s++) {
        const DWORD* t = tss[s];
        const DWORD colorOp = t[D3DTSS_COLOROP], alphaOp = t[D3DTSS_ALPHAOP];
        if (colorOp == D3DTOP_DISABLE) break;  // this stage and those after it aren't used
        if (s >= maxStages) return D3DERR_TOOMANYOPERATIONS;
        if (!has(colorOp)) return D3DERR_UNSUPPORTEDCOLOROPERATION;
        if (!args(colorOp, t[D3DTSS_COLORARG1], t[D3DTSS_COLORARG2])) return D3DERR_UNSUPPORTEDCOLORARG;
        if (!has(alphaOp)) return D3DERR_UNSUPPORTEDALPHAOPERATION;
        if (alphaOp != D3DTOP_DISABLE && !args(alphaOp, t[D3DTSS_ALPHAARG1], t[D3DTSS_ALPHAARG2])) return D3DERR_UNSUPPORTEDALPHAARG;
        if (textures & (1u << s)) used++;
    }
    if (used > maxTextures) return D3DERR_TOOMANYOPERATIONS;
    *passes = 1;
    return D3D_OK;
}

// D3DFE_UpdateClipStatus (§7.4): the codes' union ORed into the status, their intersection
// ANDed into its bits 12 up; the guard band's bits dropped.
inline DWORD MergeClipStatus(DWORD status, DWORD orCodes, DWORD andCodes) {
    return (status | (orCodes & 0xFFF)) & ((andCodes << 12) | 0xFF000FFF);
}

// ---- extents (minx, miny, maxx, maxy), as XP SP3 and Windows 98 give them (fmtprobe's section 44)

// The viewport's rectangle.
struct ViewRect {
    float x, y, w, h;
};

inline void GrowExtents(float (&ext)[4], float x, float y) {
    ext[0] = std::min(ext[0], x);
    ext[1] = std::min(ext[1], y);
    ext[2] = std::max(ext[2], x);
    ext[3] = std::max(ext[3], y);
}

// What each transform of vertices does after it has grown them: a pixel more on each side
// (`adjust`, the driver's dvExtentsAdjust: ExtentsAdjust), within the viewport. Each time: the same
// vertices drawn twice leave them two pixels wider than the vertices.
inline void WidenExtents(float (&ext)[4], const ViewRect& v, float adjust) {
    ext[0] = std::min(ext[0], std::max(ext[0] - adjust, v.x));
    ext[1] = std::min(ext[1], std::max(ext[1] - adjust, v.y));
    ext[2] = std::max(ext[2], std::min(ext[2] + adjust, v.x + v.w));
    ext[3] = std::max(ext[3], std::min(ext[3] + adjust, v.y + v.h));
}
inline float ExtentsAdjust(bool hardware, float dvExtentsAdjust) { return hardware && dvExtentsAdjust > 0 ? dvExtentsAdjust : 1.0f; }

// A vertex in the front end's 0..w clip volume.
struct ClipPoint {
    float x, y, z, w;
};

// The extents grown by the drawn part of the primitives the clip volume cuts, as XP's clipper
// grows them by the vertices it makes. code(i): vertex i's clip code; at(i): its ClipPoint. The user
// clip planes cut too, where they are given.
class CutExtents {
public:
    // planes: the user clip planes the codes from D3DCLIP_GEN0 on name, in Direct3D's clip space
    // (null: none).
    CutExtents(const ViewRect& v, float (&ext)[4], const float (*planes)[4] = nullptr) : v_(v), ext_(ext), planes_(planes) {}
    template <class Code, class At>
    void Primitives(D3DPRIMITIVETYPE type, const WORD* idx, DWORD count, DWORD vertices, const Code& code, const At& at) {
        // (The whole viewport already: nothing drawn in it makes them larger.)
        if (ext_[0] <= v_.x && ext_[1] <= v_.y && ext_[2] >= v_.x + v_.w && ext_[3] >= v_.y + v_.h) return;
        const auto vertex = [&](DWORD i) { return idx ? DWORD(idx[i]) : i; };
        const auto one = [&](DWORD a, DWORD b, DWORD c, int n) {
            a = vertex(a), b = vertex(b), c = vertex(c);
            if (a >= vertices || b >= vertices || c >= vertices) return;
            const DWORD ca = code(a), cb = code(b), cc = code(c), any = ca | cb | cc;
            if (!any || (ca & cb & cc)) return;  // (inside: counted already; wholly outside: nothing)
            const ClipPoint p[3] = {at(a), at(b), at(c)};
            Cut(p, n, any & (planes_ ? 0xFFF : 0x3F));
        };
        switch (type) {
        case D3DPT_LINELIST: for (DWORD i = 0; i + 1 < count; i += 2) one(i, i + 1, i + 1, 2); break;
        case D3DPT_LINESTRIP: for (DWORD i = 0; i + 1 < count; i++) one(i, i + 1, i + 1, 2); break;
        case D3DPT_TRIANGLELIST: for (DWORD i = 0; i + 2 < count; i += 3) one(i, i + 1, i + 2, 3); break;
        case D3DPT_TRIANGLESTRIP: for (DWORD i = 0; i + 2 < count; i++) one(i, i + 1, i + 2, 3); break;
        case D3DPT_TRIANGLEFAN: for (DWORD i = 1; i + 1 < count; i++) one(0, i, i + 1, 3); break;
        default: break;  // (points aren't cut)
        }
    }

private:
    void Cut(const ClipPoint* p, int n, DWORD planes);
    const ViewRect v_;
    float (&ext_)[4];
    const float (*const planes_)[4];
};

// The clip codes of transformed vertices (re/spec/d3d7-draw-vb.md §7.1): each against the
// viewport's rectangle, and its z against 0..1 with `depth` (a Z buffer on); its x, y and z are
// negated first where rhw is negative. ext: grown by those inside (negated so), or, with a guard
// band and nothing outside but the viewport's sides, by all of them; null: left alone. Each one's
// code into codes[] when given. Returns the codes' union, *andCodes their intersection.
DWORD TlClipCodes(const uint8_t* v, UINT stride, DWORD n, const ViewRect& view, bool depth, float (*ext)[4], bool guardBand,
                  WORD* codes, DWORD* andCodes);
// The extents a draw of transformed vertices leaves with clipping (`codes`: TlClipCodes'): the
// cut primitives' part, where there is no guard band.
void TlCutExtents(D3DPRIMITIVETYPE type, const uint8_t* v, UINT stride, DWORD n, const WORD* idx, DWORD ni, const ViewRect& view,
                  const WORD* codes, float (&ext)[4]);

}  // namespace dd2d9
