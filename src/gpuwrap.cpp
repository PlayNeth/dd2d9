// WRAP0 to WRAP7 (Direct3D 3-6: WRAPU, WRAPV): a texture put round a cylinder or a sphere, a
// triangle's coordinates taken the shorter way across the texture's edge. A Direct3D 9 driver may
// do it; Wine's Direct3D and DXVK don't, so the coordinates are moved here.
#include "gpucontextimpl.h"

#include <algorithm>
#include <cstring>
#include <new>

namespace dd2d9 {

TexSets::TexSets(DWORD fvf) : count(std::min<DWORD>((fvf >> 8) & 0xF, 8)) {
    static const uint8_t kFloats[] = {2, 3, 4, 1};  // (D3DFVF_TEXCOORDSIZEn)
    const DWORD pos = fvf & 0x0E;
    UINT at = pos == 0x04 ? 16 : 12 + (pos >= 0x06 ? (pos - 0x04) / 2 : 0) * 4;
    if (fvf & 0x10) at += 12;
    for (const DWORD one : {0x20u, 0x40u, 0x80u}) at += fvf & one ? 4 : 0;
    for (DWORD i = 0; i < count; i++) {
        offset[i] = at;
        floats[i] = kFloats[(fvf >> (16 + 2 * i)) & 3];
        at += floats[i] * 4u;
    }
}

namespace {

// Where the call's primitives take vertices from, the first the one a flat primitive's colour is from.
struct Corners {
    const GpuContext::DrawCall& c;
    UINT count, each;  // the primitives, their corners
    explicit Corners(const GpuContext::DrawCall& call) : c(call) {
        const UINT n = c.indices ? c.indexCount : c.vertexCount;
        each = 3;
        switch (c.primType) {
        case D3DPT_LINELIST: each = 2, count = n / 2; break;
        case D3DPT_LINESTRIP: each = 2, count = n > 1 ? n - 1 : 0; break;
        case D3DPT_TRIANGLELIST: count = n / 3; break;
        case D3DPT_TRIANGLESTRIP: case D3DPT_TRIANGLEFAN: count = n > 2 ? n - 2 : 0; break;
        default: count = 0; break;
        }
        count = std::min(count, c.primCount);
    }
    void Of(UINT k, UINT (&v)[3]) const {
        switch (c.primType) {
        case D3DPT_LINELIST: v[0] = 2 * k, v[1] = 2 * k + 1; break;
        case D3DPT_LINESTRIP: v[0] = k, v[1] = k + 1; break;
        case D3DPT_TRIANGLELIST: v[0] = 3 * k, v[1] = 3 * k + 1, v[2] = 3 * k + 2; break;
        case D3DPT_TRIANGLESTRIP: v[0] = k, v[1] = k + 1 + (k & 1), v[2] = k + 2 - (k & 1); break;
        default: v[0] = k + 1, v[1] = k + 2, v[2] = 0; break;  // a fan
        }
        if (c.indices)
            for (UINT i = 0; i < each; i++) v[i] = c.indices[v[i]];
    }
};

float At(const uint8_t* vertex, UINT offset) {
    float f;
    memcpy(&f, vertex + offset, 4);
    return f;
}

}  // namespace

// Where in a vertex the coordinates wrapped are; how many.
UINT GpuContext::Impl::WrappedAt(const DrawCall& c, UINT (&at)[16]) const {
    const TexSets sets(c.fvf);
    UINT n = 0;
    for (DWORD i = 0; i < sets.count; i++) {
        const DWORD wrap = rsMirror[D3DRS_WRAP0 + i];
        for (DWORD a = 0; a < 2; a++)  // D3DWRAP_U, D3DWRAP_V
            if ((wrap & (1u << a)) && a < sets.floats[i] && sets.offset[i] + a * 4 + 4 <= c.stride) at[n++] = sets.offset[i] + a * 4;
    }
    return n;
}

// Whether any primitive goes the longer way: most meshes' don't, and are drawn as they are.
bool GpuContext::Impl::WrapCrosses(const DrawCall& c) const {
    UINT coords[16], v[3];
    const UINT n = WrappedAt(c, coords);
    if (!n) return false;
    const Corners prims(c);
    bool any = false;
    for (UINT k = 0; k < prims.count; k++) {
        prims.Of(k, v);
        for (UINT i = 0; i < prims.each; i++)
            if (v[i] >= c.vertexCount) return false;
        for (UINT j = 0; j < n && !any; j++) {
            const float first = At(c.Vertex(v[0]), coords[j]);
            for (UINT i = 1; i < prims.each; i++) any |= NearFirst(At(c.Vertex(v[i]), coords[j]), first) != At(c.Vertex(v[i]), coords[j]);
        }
    }
    return any;
}

bool GpuContext::Impl::WrapCrosses(const DrawCall& c, const DrawSeg* segs, UINT segCount) const {
    for (const DrawSeg* g = segs; g < segs + segCount; g++) {
        DrawCall one{c.primType, c.fvf, c.verts, c.stride, c.vertexCount, nullptr, 0, g->primCount};
        if (g->indexed) one.indices = c.indices + g->firstIndex, one.indexCount = g->indexCount;
        else one.verts = c.Vertex(g->firstVertex), one.vertexCount = g->vertexCount;
        if (WrapCrosses(one)) return true;
    }
    return false;
}

bool GpuContext::Impl::WrapCoords(DrawCall* c) try {
    if (!WrapCrosses(*c)) return false;
    // A list of them, each corner more than half the texture from the first moved by one.
    UINT coords[16], v[3];
    const UINT n = WrappedAt(*c, coords);
    const Corners prims(*c);
    wrapped.resize(size_t(prims.count) * prims.each * c->stride);
    uint8_t* to = wrapped.data();
    for (UINT k = 0; k < prims.count; k++) {
        prims.Of(k, v);
        for (UINT i = 0; i < prims.each; i++, to += c->stride) {
            memcpy(to, c->Vertex(v[i]), c->stride);
            for (UINT j = 0; j < n && i; j++) {
                const float at = NearFirst(At(to, coords[j]), At(c->Vertex(v[0]), coords[j]));
                memcpy(to + coords[j], &at, 4);
            }
        }
    }
    c->Replace(wrapped.data(), c->stride);
    c->primType = prims.each == 2 ? D3DPT_LINELIST : D3DPT_TRIANGLELIST;
    c->vertexCount = prims.count * prims.each;
    c->indices = nullptr, c->indexCount = 0, c->primCount = prims.count;
    return true;
} catch (const std::bad_alloc&) {
    return false;
}

}  // namespace dd2d9
