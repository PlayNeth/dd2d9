// gpups: the fixed pixel pipeline (texture stages, the specular add, table fog) as a ps_2_0
// shader dd2d9 makes from the game's state, assembled here as tokens (no compiler: Wine's
// can't build everything for this profile, and Windows' d3dcompiler may be missing).
//
// What it does as Direct3D's fixed pipeline does (Wine's glsl_shader.c and utils.c follow the
// same rules, checked against Windows by its tests):
// - stages from 0 until the first whose colour op is DISABLE; CURRENT at stage 0 the diffuse;
//   each stage's result clamped to 0..1;
// - an op with an argument TEXTURE on a stage with no texture: SELECTARG1 CURRENT;
// - an alpha op DISABLE (its colour op not): the alpha left as it was;
// - DOTPRODUCT3 as the colour op: its result in the alpha too, the alpha op not done;
// - BUMPENVMAP(LUMINANCE): the stage itself changes nothing; the next stage's texture is read
//   at its coordinates plus the bump matrix times the bump texel (and, with LUMINANCE, its
//   colour scaled by the texel's luminance);
// - the specular colour added with SPECULARENABLE, after the stages, not clamped before fog;
// - table fog here, from the depth of each pixel (see below), where the vertex shader gives
//   it; else Direct3D 9's fixed fog after the shader, as before;
// - an alpha test that compares (not ALWAYS, NEVER or against 0) done here, on the alpha in the
//   256 steps of its reference, as XP's rasterizer and a Voodoo3 do it. Direct3D 9's own compares
//   what the interpolation left with wined3d: 0x60 a little above 0x60 / 255, so that EQUAL drew
//   nothing and GREATER drew it.
//
// Table fog's depth: the vertex shader (dd2d9's, lit.vsa or tl.vsa) writes the clip-space z
// and w into t7; texture coordinates are interpolated with perspective, so t7.x / t7.y is the
// screen's z interpolated linearly (as the rasterizer's depth) and t7.y is w: exact on every
// Direct3D 9, whatever it does with fog and projections.
//
// Written to Windows' ps_2_0 rules: replicate swizzles or none, one constant register an
// instruction, every temporary written whole before it is read, oC0 written once with mov,
// at most 64 arithmetic and 32 texture instructions (more: no shader, the fixed pipeline).
#include "gpups.h"

#include <cstring>

namespace dd2d9 {

namespace {

// Register types (D3DSPR_*), split as the tokens hold them.
enum RegType : DWORD { kTemp = 0, kInput = 1, kConst = 2, kTexture = 3, kColorOut = 8, kSampler = 10 };
enum Op : DWORD {
    kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kRcp = 6, kDp3 = 8, kDp4 = 9, kMin = 10, kMax = 11, kExp = 14,
    kLrp = 18, kFrc = 19, kAbs = 35, kDcl = 31, kTexkill = 65, kTexld = 66, kDef = 81, kCmp = 88, kEnd = 0xFFFF
};
constexpr DWORD kXyzw = 0xE4, kXxxx = 0x00, kYyyy = 0x55, kZzzz = 0xAA, kWwww = 0xFF;
constexpr DWORD kMaskAll = 0xF, kMaskRgb = 0x7, kMaskA = 0x8, kMaskX = 0x1, kMaskY = 0x2, kMaskZ = 0x4, kMaskXy = 0x3;

DWORD RegBits(DWORD type, DWORD n) { return ((type & 7) << 28) | ((type & 0x18) << 8) | n; }

struct Src {
    DWORD type, n, swz;
    bool neg;
};
Src R(DWORD n, DWORD swz = kXyzw) { return {kTemp, n, swz, false}; }
Src C(DWORD n, DWORD swz = kXyzw) { return {kConst, n, swz, false}; }
Src V(DWORD n, DWORD swz = kXyzw) { return {kInput, n, swz, false}; }
Src T(DWORD n, DWORD swz = kXyzw) { return {kTexture, n, swz, false}; }
Src Neg(Src s) {
    s.neg = !s.neg;
    return s;
}
Src Swz(Src s, DWORD swz) {
    s.swz = swz;
    return s;
}

struct Emit {
    std::vector<DWORD> code;
    int arith = 0, tex = 0;
    DWORD Dst(DWORD type, DWORD n, DWORD mask, bool sat) const {
        return 0x80000000u | RegBits(type, n) | (mask << 16) | (sat ? 0x00100000u : 0);
    }
    DWORD SrcTok(const Src& s) const { return 0x80000000u | RegBits(s.type, s.n) | (s.swz << 16) | (s.neg ? 0x01000000u : 0); }
    void Ins(DWORD op, DWORD dst, std::initializer_list<Src> srcs, int slots = 1) {
        code.push_back(op | (DWORD(1 + srcs.size()) << 24));
        code.push_back(dst);
        for (const Src& s : srcs) code.push_back(SrcTok(s));
        arith += slots;
    }
    // dst = op(srcs) into temporary n (masked, saturated)
    void A(DWORD op, DWORD n, DWORD mask, std::initializer_list<Src> srcs, bool sat = false, int slots = 1) {
        Ins(op, Dst(kTemp, n, mask, sat), srcs, slots);
    }
    void Def(DWORD c, float x, float y, float z, float w) {
        code.push_back(kDef | (5u << 24));
        code.push_back(Dst(kConst, c, kMaskAll, false));
        const float f[4] = {x, y, z, w};
        for (float v : f) {
            DWORD d;
            memcpy(&d, &v, 4);
            code.push_back(d);
        }
    }
    void DclInput(DWORD type, DWORD n) {  // v# or t#, all four components
        code.push_back(kDcl | (2u << 24));
        code.push_back(0x80000000u);
        code.push_back(Dst(type, n, kMaskAll, false));
    }
    void DclSampler(DWORD n, DWORD texType) {  // 2 2D, 3 cube, 4 volume
        code.push_back(kDcl | (2u << 24));
        code.push_back(0x80000000u | (texType << 27));
        code.push_back(Dst(kSampler, n, kMaskAll, false));
    }
    void Texld(DWORD dstTemp, const Src& coord, DWORD sampler) {
        code.push_back(kTexld | (3u << 24));
        code.push_back(Dst(kTemp, dstTemp, kMaskAll, false));
        code.push_back(SrcTok(coord));
        code.push_back(SrcTok(Src{kSampler, sampler, kXyzw, false}));
        tex++;
    }
    void Texkill(DWORD temp) {
        code.push_back(kTexkill | (1u << 24));
        code.push_back(Dst(kTemp, temp, kMaskAll, false));
        arith++;
    }
};

// Temporaries (ps_2_0 has 12): r0 current, r1 a scratch, r2 and r3 the arguments, r4 the
// result, r5 the coordinates a texel is read at, r6 fog; r7 + s stage s's texel (so at most
// 5 stages with a texture, kMaxTexStages; more: the fixed pipeline).
constexpr DWORD kCur = 0, kTmp = 1, kArg1 = 2, kArg2 = 3, kRes = 4, kBump = 5, kFog = 6, kTexel0 = 7;
// Constants: c0 TFACTOR, c1 the fog colour, c2 fog (start, end, 1 / (end - start), density),
// c3 (0, 0.5, 1, 2), c4 (4, -0.5, -1, log2(e)), c5 (255 / 256, 1 / 512, 0.5, 0): an index's
// palette texel; c6 + s and c14 + s: stage s's bump matrix ((00, 01, 0, 0) and (10, 11,
// luminance scale, offset)), c6's z and w, free of it, the alpha test's 255 and -reference;
// c22 + s and c27 + s: an 8-bit texture's size ((w, h, 0, 0) and (1 / w, 1 / h, 0, 0)).
constexpr DWORD kCTf = 0, kCFogColor = 1, kCFog = 2, kC3 = 3, kC4 = 4, kC5 = 5, kCBump0 = 6, kCAlpha = 6,
                kCBump1 = 14, kCSize = 22, kCInvSize = 27;

}  // namespace

bool PsKey::Stage::UsesTexture() const {
    const auto tex = [](uint8_t a) { return (a & 0x0F) == D3DTA_TEXTURE; };
    const bool c = colorOp != D3DTOP_DISABLE &&
                   ((colorOp != D3DTOP_SELECTARG2 && tex(colorArg1)) || (colorOp != D3DTOP_SELECTARG1 && tex(colorArg2)));
    const bool a = alphaOp != D3DTOP_DISABLE &&
                   ((alphaOp != D3DTOP_SELECTARG2 && tex(alphaArg1)) || (alphaOp != D3DTOP_SELECTARG1 && tex(alphaArg2)));
    // (BLENDTEXTUREALPHA(PM) read the texture's alpha whatever their arguments)
    const auto blend = [](uint8_t op) { return op == D3DTOP_BLENDTEXTUREALPHA || op == D3DTOP_BLENDTEXTUREALPHAPM; };
    return c || a || blend(colorOp) || blend(alphaOp) || colorOp == D3DTOP_BUMPENVMAP ||
           colorOp == D3DTOP_BUMPENVMAPLUMINANCE;
}

namespace {

class Builder {
  public:
    explicit Builder(const PsKey& k) : k_(k) {}

    bool Build(std::vector<DWORD>* out) {
        e_.code.push_back(0xFFFF0200);
        e_.DclInput(kInput, 0);
        e_.DclInput(kInput, 1);
        bool coordDcl[8] = {};
        for (DWORD s = 0; s < k_.stages; s++)
            if (k_.st[s].texType) {
                if (s >= kMaxTexStages) return false;
                coordDcl[k_.st[s].coord] = true;
            }
        if (k_.fogTable) {
            if (coordDcl[7]) return false;  // (t7 is the depth's)
            coordDcl[7] = true;
        }
        for (DWORD t = 0; t < 8; t++)
            if (coordDcl[t]) e_.DclInput(kTexture, t);
        for (DWORD s = 0; s < k_.stages; s++)
            if (k_.st[s].texType) e_.DclSampler(s, k_.st[s].texType);
        for (DWORD s = 0; s < k_.stages; s++)
            if (k_.st[s].texType && k_.st[s].pal) {
                if (k_.st[s].texType != 2 || (s > 0 && IsBump(k_.st[s - 1].colorOp))) return false;
                e_.DclSampler(8 + s, 2);
            }
        e_.Def(kC3, 0.0f, 0.5f, 1.0f, 2.0f);
        e_.Def(kC4, 4.0f, -0.5f, -1.0f, 1.44269504f);
        e_.Def(kC5, 255.0f / 256.0f, 1.0f / 512.0f, 0.5f, 0.0f);
        // Every temporary whole before anything reads part of it.
        for (DWORD r = kTmp; r <= kFog; r++) e_.A(kMov, r, kMaskAll, {C(kC3, kXxxx)});
        e_.A(kMov, kCur, kMaskAll, {V(0)});
        // The texels: each stage's read at its own coordinates, or bumped by the stage before.
        for (DWORD s = 0; s < k_.stages; s++) {
            const PsKey::Stage& st = k_.st[s];
            if (!st.texType) continue;
            Src coord = T(st.coord);
            if (st.projected) {  // divided by the coordinate the count names (texldp: w only)
                const DWORD by = st.projected == 1 ? kYyyy : st.projected == 2 ? kZzzz : kWwww;
                e_.A(kRcp, kTmp, kMaskX, {T(st.coord, by)});
                e_.A(kMul, kBump, kMaskAll, {T(st.coord), R(kTmp, kXxxx)});
                coord = R(kBump);
            }
            if (s > 0 && IsBump(k_.st[s - 1].colorOp) && k_.st[s - 1].texType) {
                // coordinates + (00 du + 10 dv, 01 du + 11 dv)
                if (!st.projected) e_.A(kMov, kBump, kMaskAll, {T(st.coord)});
                e_.A(kMad, kBump, kMaskXy, {R(kTexel0 + s - 1, kXxxx), C(kCBump0 + s - 1), R(kBump)});
                e_.A(kMad, kBump, kMaskXy, {R(kTexel0 + s - 1, kYyyy), C(kCBump1 + s - 1), R(kBump)});
                coord = R(kBump);
            }
            if (st.pal == 1) PalPoint(s, coord);
            else if (st.pal == 2) PalBilinear(s, coord);
            else e_.Texld(kTexel0 + s, coord, s);
            if (s > 0 && k_.st[s - 1].colorOp == D3DTOP_BUMPENVMAPLUMINANCE && k_.st[s - 1].texType) {
                e_.A(kMad, kTmp, kMaskX, {R(kTexel0 + s - 1, kZzzz), C(kCBump1 + s - 1, kZzzz), C(kCBump1 + s - 1, kWwww)}, true);
                e_.A(kMul, kTexel0 + s, kMaskRgb, {R(kTexel0 + s), R(kTmp, kXxxx)});
            }
        }
        for (DWORD s = 0; s < k_.stages; s++) Stage(s);
        // The specular colour added unclamped, the fog applied to that sum, clamped only at the
        // end, as Wine's and DXVK's fixed pipelines do (what dd2d9 showed before gpups).
        if (k_.specular) e_.A(kAdd, kCur, kMaskRgb, {R(kCur), V(1)});
        if (k_.fogTable) Fog();
        if (k_.alphaFunc) AlphaTest();
        e_.Ins(kMov, e_.Dst(kColorOut, 0, kMaskAll, false), {R(kCur)});
        e_.code.push_back(kEnd);
        if (e_.arith > 64 || e_.tex > 32) return false;
        *out = std::move(e_.code);
        return true;
    }

  private:
    static bool IsBump(uint8_t op) { return op == D3DTOP_BUMPENVMAP || op == D3DTOP_BUMPENVMAPLUMINANCE; }

    // The index read at `idxCoord` (sampler s) into `dst`, looked up in the palette (sampler
    // 8 + s) at its texel's centre: (i 255 / 256 + 1 / 512, 0.5).
    void PalLookup(DWORD s, const Src& idxCoord, DWORD idx, DWORD dst) {
        e_.Texld(idx, idxCoord, s);
        e_.A(kMad, idx, kMaskX, {R(idx, kXxxx), C(kC5, kXxxx), C(kC5, kYyyy)});
        e_.A(kMov, idx, kMaskY, {C(kC5, kZzzz)});
        e_.Texld(dst, R(idx), 8 + s);
    }
    void PalPoint(DWORD s, const Src& coord) { PalLookup(s, coord, kTmp, kTexel0 + s); }
    // The game's linear filtering of an 8-bit texture made here: the four nearest texels'
    // indices each looked up, then blended (as the texture converted and filtered by the GPU).
    void PalBilinear(DWORD s, const Src& coord) {
        // r1 the top-left texel's centre, r2.xy the position between the four
        e_.A(kMul, kTmp, kMaskXy, {coord, C(kCSize + s)});
        e_.A(kAdd, kTmp, kMaskXy, {R(kTmp), C(kC4, kYyyy)});
        e_.A(kFrc, kArg1, kMaskXy, {R(kTmp)});
        e_.A(kAdd, kTmp, kMaskXy, {R(kTmp), Neg(R(kArg1))});
        e_.A(kAdd, kTmp, kMaskXy, {R(kTmp), C(kC3, kYyyy)});
        e_.A(kMul, kTmp, kMaskXy, {R(kTmp), C(kCInvSize + s)});
        // r3 the one right of it, r4 below, r6 both
        e_.A(kMov, kArg2, kMaskAll, {R(kTmp)});
        e_.A(kAdd, kArg2, kMaskX, {R(kTmp, kXxxx), C(kCInvSize + s, kXxxx)});
        e_.A(kMov, kRes, kMaskAll, {R(kTmp)});
        e_.A(kAdd, kRes, kMaskY, {R(kTmp, kYyyy), C(kCInvSize + s, kYyyy)});
        e_.A(kAdd, kFog, kMaskXy, {R(kTmp), C(kCInvSize + s)});
        PalLookup(s, R(kTmp), kBump, kTmp);     // r1: top left
        PalLookup(s, R(kArg2), kBump, kArg2);   // r3: top right
        PalLookup(s, R(kRes), kBump, kRes);     // r4: bottom left
        PalLookup(s, R(kFog), kBump, kFog);     // r6: bottom right
        e_.A(kLrp, kBump, kMaskAll, {R(kArg1, kXxxx), R(kArg2), R(kTmp)}, false, 2);
        e_.A(kLrp, kTmp, kMaskAll, {R(kArg1, kXxxx), R(kFog), R(kRes)}, false, 2);
        e_.A(kLrp, kTexel0 + s, kMaskAll, {R(kArg1, kYyyy), R(kTmp), R(kBump)}, false, 2);
    }

    // An argument's register: CURRENT, DIFFUSE, TEXTURE, SPECULAR as they are; TFACTOR moved
    // into `scratch` (so no instruction reads two constant registers); ALPHAREPLICATE its
    // alpha; COMPLEMENT 1 - it (made into `scratch`).
    Src Arg(uint8_t a, DWORD s, bool forAlpha, DWORD scratch, DWORD mask) {
        Src r;
        const DWORD swz = (a & D3DTA_ALPHAREPLICATE) || forAlpha ? kWwww : kXyzw;
        switch (a & 0x0F) {
        case D3DTA_DIFFUSE: r = V(0, swz); break;
        case D3DTA_TEXTURE: r = R(kTexel0 + s, swz); break;
        case D3DTA_SPECULAR: r = V(1, swz); break;
        case D3DTA_TFACTOR:
            e_.A(kMov, scratch, mask, {C(kCTf, swz)});
            r = R(scratch, forAlpha ? kWwww : kXyzw);
            break;
        default: r = R(kCur, swz); break;  // CURRENT (and TEMP, which Direct3D 7 has not)
        }
        if (a & D3DTA_COMPLEMENT) {
            e_.A(kAdd, scratch, mask, {C(kC3, kZzzz), Neg(r)});
            r = R(scratch, forAlpha ? kWwww : kXyzw);
        }
        return r;
    }

    // One op into r4 (`mask`: .rgb or .a), args 1 and 2.
    void OpInto(uint8_t op, uint8_t a1, uint8_t a2, DWORD s, bool alpha) {
        const DWORD m = alpha ? kMaskA : kMaskRgb;
        const DWORD rep = alpha ? kWwww : kXyzw;
        const auto x = [&]() { return Arg(a1, s, alpha, kArg1, m); };
        const auto y = [&]() { return Arg(a2, s, alpha, kArg2, m); };
        const auto xa = [&]() { return Arg(a1, s, alpha, kArg1, kMaskAll); };  // (its alpha read too)
        switch (op) {
        case D3DTOP_SELECTARG2: e_.A(kMov, kRes, m, {y()}); break;
        case D3DTOP_MODULATE: e_.A(kMul, kRes, m, {x(), y()}); break;
        case D3DTOP_MODULATE2X:
            e_.A(kMul, kRes, m, {x(), y()});
            e_.A(kAdd, kRes, m, {R(kRes, rep), R(kRes, rep)});
            break;
        case D3DTOP_MODULATE4X:
            e_.A(kMul, kRes, m, {x(), y()});
            e_.A(kMul, kRes, m, {R(kRes, rep), C(kC4, kXxxx)});
            break;
        case D3DTOP_ADD: e_.A(kAdd, kRes, m, {x(), y()}); break;
        case D3DTOP_ADDSIGNED:
            e_.A(kAdd, kRes, m, {x(), y()});
            e_.A(kAdd, kRes, m, {R(kRes, rep), C(kC4, kYyyy)});
            break;
        case D3DTOP_ADDSIGNED2X:
            e_.A(kAdd, kRes, m, {x(), y()});
            e_.A(kAdd, kRes, m, {R(kRes, rep), C(kC4, kYyyy)});
            e_.A(kAdd, kRes, m, {R(kRes, rep), R(kRes, rep)});
            break;
        case D3DTOP_SUBTRACT: e_.A(kAdd, kRes, m, {x(), Neg(y())}); break;
        case D3DTOP_ADDSMOOTH: {  // x + y - x y = x + y (1 - x)
            const Src xs = x(), ys = y();
            e_.A(kAdd, kTmp, m, {C(kC3, kZzzz), Neg(xs)});
            e_.A(kMad, kRes, m, {ys, R(kTmp, rep), xs});
            break;
        }
        case D3DTOP_BLENDDIFFUSEALPHA: e_.A(kLrp, kRes, m, {V(0, kWwww), x(), y()}, false, 2); break;
        case D3DTOP_BLENDTEXTUREALPHA: e_.A(kLrp, kRes, m, {R(kTexel0 + s, kWwww), x(), y()}, false, 2); break;
        case D3DTOP_BLENDFACTORALPHA: e_.A(kLrp, kRes, m, {C(kCTf, kWwww), x(), y()}, false, 2); break;
        case D3DTOP_BLENDCURRENTALPHA: e_.A(kLrp, kRes, m, {R(kCur, kWwww), x(), y()}, false, 2); break;
        case D3DTOP_BLENDTEXTUREALPHAPM: {  // x + y (1 - texture alpha)
            const Src xs = x(), ys = y();
            e_.A(kAdd, kTmp, m, {C(kC3, kZzzz), Neg(R(kTexel0 + s, kWwww))});
            e_.A(kMad, kRes, m, {ys, R(kTmp, rep), xs});
            break;
        }
        case D3DTOP_MODULATEALPHA_ADDCOLOR: {  // x.rgb + x.a y.rgb (colour only)
            const Src xs = xa(), ys = y();
            e_.A(kMad, kRes, m, {Swz(xs, kWwww), ys, xs});
            break;
        }
        case D3DTOP_MODULATECOLOR_ADDALPHA: {  // x.rgb y.rgb + x.a
            const Src xs = xa(), ys = y();
            e_.A(kMad, kRes, m, {xs, ys, Swz(xs, kWwww)});
            break;
        }
        case D3DTOP_MODULATEINVALPHA_ADDCOLOR: {  // (1 - x.a) y.rgb + x.rgb
            const Src xs = xa(), ys = y();
            e_.A(kAdd, kTmp, m, {C(kC3, kZzzz), Neg(Swz(xs, kWwww))});
            e_.A(kMad, kRes, m, {R(kTmp, rep), ys, xs});
            break;
        }
        case D3DTOP_MODULATEINVCOLOR_ADDALPHA: {  // (1 - x.rgb) y.rgb + x.a
            const Src xs = xa(), ys = y();
            e_.A(kAdd, kTmp, m, {C(kC3, kZzzz), Neg(xs)});
            e_.A(kMad, kRes, m, {R(kTmp, rep), ys, Swz(xs, kWwww)});
            break;
        }
        case D3DTOP_DOTPRODUCT3: {  // 4 ((x - 0.5) . (y - 0.5)), into every channel
            const Src xs = x(), ys = y();
            e_.A(kAdd, kArg1, kMaskRgb, {xs, C(kC4, kYyyy)});
            e_.A(kAdd, kArg2, kMaskRgb, {ys, C(kC4, kYyyy)});
            e_.A(kDp3, kRes, kMaskAll, {R(kArg1), R(kArg2)});
            e_.A(kMul, kRes, kMaskAll, {R(kRes), C(kC4, kXxxx)});
            break;
        }
        case D3DTOP_PREMODULATE:  // the first argument, times the next stage's texture (Windows 11's driver)
            if (!alpha && s + 1 < k_.stages && k_.st[s + 1].texType) {
                e_.A(kMul, kRes, m, {x(), R(kTexel0 + s + 1)});
                break;
            }
            [[fallthrough]];
        default: e_.A(kMov, kRes, m, {x()}); break;  // SELECTARG1
        }
    }

    void Stage(DWORD s) {
        const PsKey::Stage& st = k_.st[s];
        if (IsBump(st.colorOp)) return;  // (changes nothing itself: the next stage's texel)
        OpInto(st.colorOp, st.colorArg1, st.colorArg2, s, false);
        if (st.colorOp == D3DTOP_DOTPRODUCT3) {
            e_.A(kMov, kCur, kMaskAll, {R(kRes)}, true);
            return;
        }
        if (st.alphaOp != D3DTOP_DISABLE) OpInto(st.alphaOp, st.alphaArg1, st.alphaArg2, s, true);
        e_.A(kMov, kCur, st.alphaOp != D3DTOP_DISABLE ? kMaskAll : kMaskRgb, {R(kRes)}, true);
    }

    // Table fog from t7 (z, w in clip space), the factor f: 1 no fog, 0 all fog's colour.
    void Fog() {
        // depth: w, or z / w
        if (k_.fogW) {
            e_.A(kMov, kFog, kMaskX, {T(7, kYyyy)});
        } else {
            e_.A(kRcp, kFog, kMaskY, {T(7, kYyyy)});
            e_.A(kMul, kFog, kMaskX, {T(7, kXxxx), R(kFog, kYyyy)});
        }
        switch (k_.fogMode) {
        case D3DFOG_LINEAR:  // (end - d) / (end - start)
            e_.A(kAdd, kFog, kMaskX, {C(kCFog, kYyyy), Neg(R(kFog, kXxxx))});
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), C(kCFog, kZzzz)}, true);
            break;
        case D3DFOG_EXP:  // e^-(density d) = 2^(-(density d) log2 e)
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), C(kCFog, kWwww)});
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), C(kC4, kWwww)});
            e_.A(kExp, kFog, kMaskX, {Neg(R(kFog, kXxxx))}, true);
            break;
        default:  // EXP2: e^-(density d)^2
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), C(kCFog, kWwww)});
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), R(kFog, kXxxx)});
            e_.A(kMul, kFog, kMaskX, {R(kFog, kXxxx), C(kC4, kWwww)});
            e_.A(kExp, kFog, kMaskX, {Neg(R(kFog, kXxxx))}, true);
            break;
        }
        // colour = f colour + (1 - f) fog colour (lrp's destination none of its sources)
        e_.A(kLrp, kRes, kMaskRgb, {R(kFog, kXxxx), R(kCur), C(kCFogColor)}, false, 2);
        e_.A(kMov, kCur, kMaskRgb, {R(kRes)});
    }

    // The alpha test: d = 255 a - reference; what fails the comparison by half a step or more
    // is dropped (texkill: below 0), and what is less than half a step off counts as equal.
    void AlphaTest() {
        const bool either = k_.alphaFunc == D3DCMP_EQUAL || k_.alphaFunc == D3DCMP_NOTEQUAL;
        const bool above = k_.alphaFunc == D3DCMP_GREATER || k_.alphaFunc == D3DCMP_GREATEREQUAL || k_.alphaFunc == D3DCMP_NOTEQUAL;
        const bool withEqual = k_.alphaFunc == D3DCMP_EQUAL || k_.alphaFunc == D3DCMP_LESSEQUAL || k_.alphaFunc == D3DCMP_GREATEREQUAL;
        e_.A(kMul, kTmp, kMaskAll, {R(kCur, kWwww), C(kCAlpha, kZzzz)});
        e_.A(kAdd, kTmp, kMaskAll, {R(kTmp), C(kCAlpha, kWwww)});
        if (either) e_.A(kAbs, kTmp, kMaskAll, {R(kTmp)});
        e_.A(kAdd, kTmp, kMaskAll, {above ? R(kTmp) : Neg(R(kTmp)), withEqual ? C(kC3, kYyyy) : C(kC4, kYyyy)});
        e_.Texkill(kTmp);
    }

    const PsKey& k_;
    Emit e_;
};

}  // namespace

bool BuildPs(const PsKey& key, std::vector<DWORD>* code) { return Builder(key).Build(code); }

// gpu2d's stretched (or mirrored) blits: the source texel each pixel takes looked up in two
// maps, the columns' (sampler 1, at t0) and the rows' (sampler 2, at t1), each R32F texel the
// source texture's coordinate there; the source (sampler 0) read at the pair.
void BuildStretchPs(std::vector<DWORD>* code) {
    Emit e;
    e.code.push_back(0xFFFF0200);
    e.DclInput(kTexture, 0);
    e.DclInput(kTexture, 1);
    e.DclSampler(0, 2);
    e.DclSampler(1, 2);
    e.DclSampler(2, 2);
    e.Texld(0, T(0), 1);
    e.Texld(1, T(1), 2);
    e.A(kMov, 2, kMaskAll, {R(0)});
    e.A(kMov, 2, kMaskY, {R(1, kXxxx)});
    e.Texld(3, R(2), 0);
    e.Ins(kMov, e.Dst(kColorOut, 0, kMaskAll, false), {R(3)});
    e.code.push_back(kEnd);
    *code = std::move(e.code);
}

namespace {

// Emits BT.601 video-level coefficients into constants baseC..baseC+2 (matches fourcc.cpp YuvToArgb).
void DefYuvCoeffs(Emit& e, DWORD baseC) {
    constexpr float yk = 298.0f / 256.0f;
    e.Def(baseC + 0, yk, 0.0f, 409.0f / 256.0f, (-298.0f * 16.0f - 409.0f * 128.0f) / (256.0f * 255.0f));
    e.Def(baseC + 1, yk, -100.0f / 256.0f, -208.0f / 256.0f, (-298.0f * 16.0f + 308.0f * 128.0f) / (256.0f * 255.0f));
    e.Def(baseC + 2, yk, 516.0f / 256.0f, 0.0f, (-298.0f * 16.0f - 516.0f * 128.0f) / (256.0f * 255.0f));
}

// Loads Y (s0), U (uSampler), V (vSampler) at `coord` into r0 = (Y, U, V, 1), uses r1 and r2 as scratch.
void EmitLoadYuv(Emit& e, const Src& coord, DWORD uSampler, DWORD vSampler, const Src& oneConst) {
    e.Texld(0, coord, 0);
    e.Texld(1, coord, uSampler);
    e.Texld(2, coord, vSampler);
    e.A(kMov, 0, kMaskY, {R(1, kXxxx)});
    e.A(kMov, 0, kMaskZ, {R(2, kXxxx)});
    e.A(kMov, 0, kMaskA, {oneConst});
}

// Converts r0 = (Y, U, V, 1) in-place to BT.601 RGB (saturated 0..1) using `r1` (initialized), `baseC..baseC+2`.
void EmitYuvToRgb(Emit& e, DWORD baseC, const Src& oneConst, bool writeOutAlpha) {
    e.A(kDp4, 1, kMaskX, {R(0), C(baseC + 0)}, true);
    e.A(kDp4, 1, kMaskY, {R(0), C(baseC + 1)}, true);
    e.A(kDp4, 1, kMaskZ, {R(0), C(baseC + 2)}, true);
    e.A(kMov, 0, kMaskRgb, {R(1)});
    if (writeOutAlpha) e.A(kMov, 0, kMaskA, {oneConst});
}

// Key range check matching |rgb + mid| + half + eps < 0 (sets `tmp` whole first; max channel residual stored in tmp.x).
void EmitKeyBoxResidual(Emit& e, DWORD tmp, DWORD sampleReg, DWORD midC, DWORD halfC, const Src& zeroConst) {
    e.A(kMov, tmp, kMaskAll, {zeroConst});
    e.A(kAdd, tmp, kMaskRgb, {R(sampleReg), C(midC)});
    e.A(kAbs, tmp, kMaskRgb, {R(tmp)});
    e.A(kAdd, tmp, kMaskRgb, {R(tmp), C(halfC)});
    e.A(kMax, tmp, kMaskX, {R(tmp, kXxxx), R(tmp, kYyyy)});
    e.A(kMax, tmp, kMaskX, {R(tmp, kXxxx), R(tmp, kZzzz)});
}

}  // namespace

void BuildOverlayPs(bool yuv, std::vector<DWORD>* code) {
    Emit e;
    e.code.push_back(0xFFFF0200);
    e.DclInput(kTexture, 0);
    e.DclInput(kTexture, 1);
    e.DclInput(kTexture, 2);
    e.DclSampler(0, 2);
    e.DclSampler(1, 2);
    e.DclSampler(2, 2);
    e.DclSampler(3, 2);
    if (yuv) {
        e.DclSampler(4, 2);
        e.DclSampler(5, 2);
    }
    e.Def(4, 1.0f, 0.0f, 10.0f, -1.0f);  // c4 = (1, 0, 10, -1)
    if (yuv) DefYuvCoeffs(e, 14);         // c14..c16
    e.A(kMov, 4, kMaskAll, {C(4, kYyyy)});
    e.A(kMov, 8, kMaskAll, {C(4, kYyyy)});
    e.A(kMov, 9, kMaskAll, {C(4, kXxxx)});
    e.A(kMov, 11, kMaskAll, {C(4, kYyyy)});
    if (yuv) {
        EmitLoadYuv(e, T(0), 4, 5, C(4, kXxxx));
        EmitYuvToRgb(e, 14, C(4, kXxxx), true);
    } else {
        e.Texld(0, T(0), 0);
    }
    e.Texld(1, T(1), 1);
    e.Texld(2, T(1), 2);
    e.Texld(5, T(2), 3);
    // Source key: r3.x = max(|r0.rgb + c0| + c6) + c3.y; r4.x = (r3.x - 1) * c3.z + 1
    EmitKeyBoxResidual(e, 3, 0, 0, 6, C(4, kYyyy));
    e.A(kAdd, 3, kMaskX, {R(3, kXxxx), C(3, kYyyy)});
    e.A(kAdd, 4, kMaskX, {R(3, kXxxx), C(4, kWwww)});
    e.A(kMad, 4, kMaskX, {R(4, kXxxx), C(3, kZzzz), R(9, kXxxx)});
    // Dest key against frame (s1, c1/c7) and GDI (s2, c5/c8): r6.x = min(r6.x, r7.x) + c2.z; r8.x = (-r6.x - 1)*c2.y + 1
    EmitKeyBoxResidual(e, 6, 1, 1, 7, C(4, kYyyy));
    EmitKeyBoxResidual(e, 7, 2, 5, 8, C(4, kYyyy));
    e.A(kAdd, 7, kMaskX, {R(7, kXxxx), C(2, kXxxx)});
    e.A(kMin, 6, kMaskX, {R(6, kXxxx), R(7, kXxxx)});
    e.A(kAdd, 6, kMaskX, {R(6, kXxxx), C(2, kZzzz)});
    e.A(kAdd, 8, kMaskX, {Neg(R(6, kXxxx)), C(4, kWwww)});
    e.A(kMad, 8, kMaskX, {R(8, kXxxx), C(2, kYyyy), R(9, kXxxx)});
    e.A(kMin, 4, kMaskAll, {R(4, kXxxx), R(8, kXxxx)});
    e.Texkill(4);
    // Alpha & colour matrix: r11.x = (r0.w * c12.x + c12.y) * (r5.w * c13.x + c13.y); r0.w = 1
    e.A(kMad, 11, kMaskX, {R(0, kWwww), C(12, kXxxx), C(12, kYyyy)});
    e.A(kMad, 5, kMaskX, {R(5, kWwww), C(13, kXxxx), C(13, kYyyy)});
    e.A(kMul, 11, kMaskX, {R(11, kXxxx), R(5, kXxxx)});
    e.A(kMov, 0, kMaskA, {R(9, kXxxx)});
    e.A(kMov, 10, kMaskAll, {C(4, kYyyy)});
    e.A(kDp4, 10, kMaskX, {R(0), C(9)});
    e.A(kDp4, 10, kMaskY, {R(0), C(10)});
    e.A(kDp4, 10, kMaskZ, {R(0), C(11)});
    e.A(kMov, 10, kMaskA, {R(11, kXxxx)});
    e.Ins(kMov, e.Dst(kColorOut, 0, kMaskAll, false), {R(10)});
    e.code.push_back(kEnd);
    *code = std::move(e.code);
}

void BuildYuvBlitPs(bool stretched, bool keyed, std::vector<DWORD>* code) {
    Emit e;
    e.code.push_back(0xFFFF0200);
    e.DclInput(kTexture, 0);
    if (stretched) e.DclInput(kTexture, 1);
    e.DclSampler(0, 2);  // Y
    e.DclSampler(1, 2);  // U
    e.DclSampler(2, 2);  // V
    if (stretched) {
        e.DclSampler(3, 2);  // col map
        e.DclSampler(4, 2);  // row map
    }
    e.Def(3, 1.0f, 0.0f, -0.5f / 255.0f, 0.0f);  // c3 = (1, 0, -0.5/255, 0)
    DefYuvCoeffs(e, 4);                           // c4..c6
    if (stretched) {
        e.Texld(0, T(0), 3);
        e.Texld(1, T(1), 4);
        e.A(kMov, 4, kMaskAll, {R(0)});
        e.A(kMov, 4, kMaskY, {R(1, kXxxx)});
        EmitLoadYuv(e, R(4), 1, 2, C(3, kXxxx));
    } else {
        EmitLoadYuv(e, T(0), 1, 2, C(3, kXxxx));
    }
    if (keyed) {
        // c0 = -mid (Y,U,V,0), c1 = -half (Y,U,V,0): kill where |yuv - mid| - half - 0.5/255 < 0.
        EmitKeyBoxResidual(e, 3, 0, 0, 1, C(3, kYyyy));
        e.A(kAdd, 3, kMaskX, {R(3, kXxxx), C(3, kZzzz)});
        e.Texkill(3);
    }
    EmitYuvToRgb(e, 4, C(3, kXxxx), true);
    e.Ins(kMov, e.Dst(kColorOut, 0, kMaskAll, false), {R(0)});
    e.code.push_back(kEnd);
    *code = std::move(e.code);
}

}  // namespace dd2d9
