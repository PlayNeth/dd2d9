// The lighting vertex shader (tools/gpulit/lit.vsa) with what only some draws need: vertex
// blending, and texture coordinates generated or transformed. Made from its tokens for each
// combination: the position's and normal's instructions replaced, the texture coordinates' too
// (each stage's own from here on), and its switches settled (vs_2_0 has 256 instruction slots,
// lit.vsa with all of them on needs most). See gpulit.cpp.
#include "gpures.h"

#include <d3d9.h>

#include <initializer_list>
#include <vector>

namespace dd2d9 {

namespace {

// Register types and opcodes (D3DSPR_*, D3DSIO_*), as the tokens hold them.
enum : DWORD { kTemp = 0, kInput = 1, kConst = 2, kRastOut = 4, kTexOut = 6 };
enum : DWORD { kMov = 1, kAdd = 2, kMad = 4, kMul = 5, kRcp = 6, kRsq = 7, kDp3 = 8, kDp4 = 9, kMax = 11, kDcl = 31,
               kLoop = 27, kEndLoop = 29, kPow = 32, kIf = 40, kEndIf = 43, kDef = 81, kEnd = 0xFFFF };
constexpr DWORD kX = 0x00, kY = 0x55, kZ = 0xAA, kW = 0xFF, kXyzw = 0xE4, kXywz = 0xB4, kXwyy = 0x5C;
constexpr DWORD kAll = 0xF, kXyz = 0x7;
constexpr DWORD kReg = 0x70001FFF;  // a parameter's register type and number

DWORD Reg(DWORD type, DWORD n) { return 0x80000000u | ((type & 7) << 28) | ((type & 0x18) << 8) | n; }
DWORD Dst(DWORD type, DWORD n, DWORD mask) { return Reg(type, n) | (mask << 16); }
DWORD Src(DWORD type, DWORD n, DWORD swz = kXyzw, bool neg = false) {
    return Reg(type, n) | (swz << 16) | (neg ? 0x01000000u : 0);
}
DWORD R(DWORD n, DWORD swz = kXyzw, bool neg = false) { return Src(kTemp, n, swz, neg); }
DWORD V(DWORD n, DWORD swz = kXyzw) { return Src(kInput, n, swz); }
DWORD C(DWORD n, DWORD swz = kXyzw) { return Src(kConst, n, swz); }

struct Code : std::vector<DWORD> {
    void Op(DWORD op, DWORD dst, std::initializer_list<DWORD> srcs) {
        push_back(op | (DWORD(1 + srcs.size()) << 24));
        push_back(dst);
        insert(end(), srcs);
    }
    // r = v.x M0 + v.y M1 + v.z M2, the matrix's rows at c.
    void Rows3(DWORD r, DWORD mask, DWORD v, DWORD c) {
        const auto at = [v](DWORD swz) { return (v & ~0x00FF0000u) | (swz << 16); };
        Op(kMul, Dst(kTemp, r, mask), {at(kX), C(c)});
        Op(kMad, Dst(kTemp, r, mask), {at(kY), C(c + 1), R(r)});
        Op(kMad, Dst(kTemp, r, mask), {at(kZ), C(c + 2), R(r)});
    }
};

// lit.vsa's own: c23 (0, 1, 1e-10, 1000), v1 the normal, v4 + n texture coordinate set n, r0 the
// clip-space position, r1 the camera-space one, r2 the camera-space normal.
constexpr DWORD kC01 = 23, kWeights = 12;

// r11: the weight of each world matrix, the last one's what the others leave.
void Weights(Code& o, int blend) {
    static const DWORD kSwz[4] = {kX, kY, kZ, kW};
    const DWORD last = DWORD(blend);
    o.Op(kMov, Dst(kTemp, 11, kAll), {C(kC01, kY)});
    for (DWORD k = 0; k < last; k++) o.Op(kMov, Dst(kTemp, 11, 1u << k), {V(kWeights, kSwz[k])});
    for (DWORD k = 0; k < last; k++)
        o.Op(kAdd, Dst(kTemp, 11, 1u << last), {R(11, kSwz[last]), Src(kInput, kWeights, kSwz[k], true)});
}

// r = r / |r|, its w used.
void Normalize(Code& o, DWORD r) {
    o.Op(kDp3, Dst(kTemp, r, 8), {R(r), R(r)});
    o.Op(kMax, Dst(kTemp, r, 8), {R(r, kW), C(kC01, kZ)});
    o.Op(kRsq, Dst(kTemp, r, 8), {R(r, kW)});
    o.Op(kMul, Dst(kTemp, r, kXyz), {R(r), R(r, kW)});
}

// r2: the normal in camera space (blended: each matrix's, weighted by r11; r3 used).
void Normal(Code& o, int blend) {
    static const DWORD kSwz[4] = {kX, kY, kZ, kW};
    if (!blend) {
        o.Rows3(2, kXyz, V(1), 8);
        return;
    }
    for (int k = 0; k <= blend; k++) {
        o.Rows3(3, kXyz, V(1), kLitNormals + DWORD(3 * k));
        if (k) o.Op(kMad, Dst(kTemp, 2, kXyz), {R(3), R(11, kSwz[k]), R(2)});
        else o.Op(kMul, Dst(kTemp, 2, kXyz), {R(3), R(11, kX)});
    }
}

// Each instruction's place in the tokens (the version token first, the end token last).
std::vector<size_t> Instructions(const DWORD* code) {
    std::vector<size_t> at;
    size_t i = 1;
    for (; (code[i] & 0xFFFF) != kEnd; i += 1 + ((code[i] >> 24) & 0xF)) at.push_back(i);
    at.push_back(i);
    return at;
}

// The code with each "if b0" to "if b13" settled: what it encloses kept or left out.
std::vector<DWORD> Settled(const DWORD* code, DWORD on) {
    const std::vector<size_t> at = Instructions(code);
    std::vector<DWORD> out(code, code + at[0]);
    std::vector<bool> settled;  // the ifs open: whether each one's own instructions go
    size_t drop = 0;            // inside an if that is off: how many are open since, it included
    for (size_t i = 0; i + 1 < at.size(); i++) {
        const DWORD op = code[at[i]] & 0xFFFF;
        const DWORD b = code[at[i] + 1] & 0x7FF;
        if (drop) {
            drop += op == kIf ? 1 : op == kEndIf ? size_t(-1) : 0;
            continue;
        }
        if (op == kIf) {
            if (b < 14 && !(on & (1u << b))) {
                drop = 1;
                continue;
            }
            settled.push_back(b < 14);
            if (b < 14) continue;
        } else if (op == kEndIf) {
            const bool gone = settled.back();
            settled.pop_back();
            if (gone) continue;
        }
        out.insert(out.end(), code + at[i], code + at[i + 1]);
    }
    out.push_back(code[at.back()]);
    return out;
}

// The instruction slots of a vs_2_0 (256 at most).
UINT Slots(const DWORD* code) {
    UINT n = 0;
    const std::vector<size_t> at = Instructions(code);
    for (size_t i = 0; i + 1 < at.size(); i++) {
        switch (code[at[i]] & 0xFFFF) {
        case kDef: case kDcl: break;
        case kIf: case kLoop: case kPow: n += 3; break;
        case kEndLoop: n += 2; break;
        default: n++; break;
        }
    }
    return n;
}

}  // namespace

bool BuildLitVariant(const DWORD* lit, const LitKey& key, std::vector<DWORD>* out) {
    const std::vector<size_t> at = Instructions(lit);
    const auto op = [&](size_t n) { return lit[at[n]] & 0xFFFF; };
    const auto dst = [&](size_t n) { return lit[at[n] + 1] & (kReg | 0x80000000u); };
    const size_t count = at.size() - 1;
    Code o;
    const auto copy = [&](size_t from, size_t to) { o.insert(o.end(), lit + at[from], lit + at[to]); };
    // The definitions and declarations, then the position's nine instructions.
    size_t first = 0;
    while (first < count && (op(first) == kDef || op(first) == kDcl)) first++;
    size_t coords = first;
    while (coords < count && dst(coords) != Reg(kTexOut, 0)) coords++;
    size_t normal = first;
    while (normal < count && !(op(normal) == kMul && dst(normal) == Reg(kTemp, 2) && lit[at[normal] + 2] == V(1, kX))) normal++;
    if (first + 9 > normal || normal + 3 > coords || coords + 8 > count) return false;
    o.push_back(lit[0]);
    copy(0, first);
    if (key.blend) {
        o.insert(o.end(), {kDcl | (2u << 24), 0x80000000u | D3DDECLUSAGE_BLENDWEIGHT, Dst(kInput, kWeights, kAll)});
        Weights(o, key.blend);
        static const DWORD kSwz[4] = {kX, kY, kZ, kW};
        for (int k = 0; k <= key.blend; k++) {  // r3: the blended world-space point
            const DWORD c = kLitWorlds + DWORD(4 * k);
            o.Rows3(2, kAll, V(0), c);
            o.Op(kAdd, Dst(kTemp, 2, kAll), {R(2), C(c + 3)});
            if (k) o.Op(kMad, Dst(kTemp, 3, kAll), {R(2), R(11, kSwz[k]), R(3)});
            else o.Op(kMul, Dst(kTemp, 3, kAll), {R(2), R(11, kX)});
        }
        o.Rows3(0, kAll, R(3), 0);  // (c0-c3 from world space here)
        o.Op(kMad, Dst(kTemp, 0, kAll), {R(3, kW), C(3), R(0)});
        o.Op(kMov, Dst(kRastOut, 0, kAll), {R(0)});
        o.Op(kRcp, Dst(kTemp, 2, 1), {R(3, kW)});
        o.Op(kMul, Dst(kTemp, 3, kXyz), {R(3), R(2, kX)});
        o.Rows3(1, kXyz, R(3), 4);  // (c4-c7 too)
        o.Op(kAdd, Dst(kTemp, 1, kXyz), {R(1), C(7)});
    } else {
        copy(first, first + 9);
    }
    copy(first + 9, normal);
    Normal(o, key.blend);
    copy(normal + 3, coords);
    // The camera-space normal where coordinates come from it (the lighting leaves r2 so), and the
    // reflected eye vector (r4).
    bool needsNormal = false, needsReflection = false;
    for (int s = 0; s < key.stages; s++) {
        needsReflection |= key.source[s] == LitKey::kReflection;
        needsNormal |= key.source[s] == LitKey::kNormal || needsReflection;
    }
    if (needsNormal) {
        if (!(key.on & 1)) {
            if (key.blend) Weights(o, key.blend);  // (the fog used r11)
            Normal(o, key.blend);
            if (key.normalize) Normalize(o, 2);
        }
        o.Op(kMov, Dst(kTemp, 2, 8), {C(kC01, kY)});
    }
    if (needsReflection) {
        o.Op(kMov, Dst(kTemp, 4, kXyz), {R(1)});
        Normalize(o, 4);
        o.Op(kDp3, Dst(kTemp, 3, 1), {R(4), R(2)});
        o.Op(kAdd, Dst(kTemp, 3, 1), {R(3, kX), R(3, kX)});
        o.Op(kMad, Dst(kTemp, 4, kXyz), {R(2), R(3, kX, true), R(4)});
        o.Op(kMov, Dst(kTemp, 4, 8), {C(kC01, kY)});
    }
    o.Op(kMov, Dst(kTemp, 1, 8), {C(kC01, kY)});
    for (int s = 0; s < key.stages; s++) {
        DWORD from;
        switch (key.source[s]) {
        case LitKey::kNormal: from = R(2); break;
        case LitKey::kPosition: from = R(1); break;
        case LitKey::kReflection: from = R(4); break;
        default: from = V(4u + key.source[s]); break;
        }
        const DWORD to = DWORD(s);
        if (!key.transform[s]) {
            o.Op(kMov, Dst(kTexOut, to, kAll), {from});
            continue;
        }
        // (A set of one or two coordinates has 1 after them, which the third or second row
        // moves by: (u, v, 1, 0). The vertex has them as (u, v, 0, 1).)
        if (key.source[s] < 8 && key.size[s] <= 2) from = (from & ~0x00FF0000u) | ((key.size[s] == 2 ? kXywz : kXwyy) << 16);
        o.Op(kMov, Dst(kTemp, 5, kAll), {from});
        const DWORD c = kLitTexture + DWORD(4 * s);
        o.Rows3(6, kAll, R(5), c);
        o.Op(kMad, Dst(kTexOut, to, kAll), {R(5, kW), C(c + 3), R(6)});
    }
    copy(coords + 8, count);
    o.push_back(lit[at[count]]);
    *out = Settled(o.data(), key.on);
    return Slots(out->data()) <= 256;
}

}  // namespace dd2d9
