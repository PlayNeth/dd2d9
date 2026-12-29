// dd2d9's Direct3D 3-6: execute buffers (C §5), Execute and Pick (B §9) and the instruction
// stream's interpreter (C §6).
#include "d3d6int.h"

#include <new>
#include <string>

namespace dd2d9 {
namespace d6 {

// ---------------------------------------------------------------- execute buffer (C §5)

ExecBuf::ExecBuf(Device* dev, DWORD size) : dev(dev), mem(size, 0) {}

ExecBuf::~ExecBuf() {
    if (dev) Unlink(dev->execBufs, this);
}

HRESULT ExecBuf::QueryInterface(REFIID r, void** out) {
    if (!out) return DDERR_INVALIDPARAMS;
    *out = nullptr;
    if (IsEqualGUID(r, IID_IUnknown) || IsEqualGUID(r, IID_IDirect3DExecuteBuffer)) {
        AddRef();
        *out = this;
        return S_OK;
    }
    return E_NOINTERFACE;
}

ULONG ExecBuf::Release() {
    const LONG r = InterlockedDecrement(&ref_);
    if (r == 0) {
        Guard l;
        delete this;
    }
    return ULONG(std::max<LONG>(r, 0));
}

HRESULT ExecBuf::Lock(D3DEXECUTEBUFFERDESC* d) {
    if (!d || d->dwSize != sizeof(D3DEXECUTEBUFFERDESC)) return DDERR_INVALIDPARAMS;
    Guard l;
    if (locked) return D3DERR_EXECUTE_LOCKED;
    locked = true;
    d->dwSize = sizeof(D3DEXECUTEBUFFERDESC);
    d->dwFlags = D3DDEB_LPDATA;
    d->dwCaps = 0;
    d->dwBufferSize = DWORD(mem.size());
    d->lpData = mem.data();
    return D3D_OK;
}

HRESULT ExecBuf::Unlock() {
    Guard l;
    if (!locked) return D3DERR_EXECUTE_NOT_LOCKED;
    locked = false;
    return D3D_OK;
}

HRESULT ExecBuf::SetExecuteData(D3DEXECUTEDATA* d) {
    if (!d || d->dwSize != sizeof(D3DEXECUTEDATA)) return DDERR_INVALIDPARAMS;
    Guard l;
    data = *d;
    return D3D_OK;
}

HRESULT ExecBuf::GetExecuteData(D3DEXECUTEDATA* d) {
    if (!d) return DDERR_INVALIDPARAMS;
    Guard l;
    *d = data;
    return D3D_OK;
}

// ---------------------------------------------------------------- execute buffers (B §9)

HRESULT Device::CreateExecuteBufferI(D3DEXECUTEBUFFERDESC* d, IDirect3DExecuteBuffer** out, IUnknown* outer) {
    if (!d || d->dwSize != sizeof(D3DEXECUTEBUFFERDESC) || !out) return DDERR_INVALIDPARAMS;
    if (outer) return CLASS_E_NOAGGREGATION;
    Guard l;
    *out = nullptr;
    const DWORD max = (kind == kHAL ? hal : hel).dwMaxBufferSize;
    if (!d->dwFlags || !d->dwBufferSize || (max && d->dwBufferSize > max)) return DDERR_INVALIDPARAMS;
    if (d->dwBufferSize > 0x10000000) return E_OUTOFMEMORY;  // (a vector that size would throw)
    ExecBuf* b = nullptr;
    try {
        b = new ExecBuf(this, d->dwBufferSize);
        execBufs.push_back(b);
    } catch (const std::bad_alloc&) {  // (its memory, in a 32-bit address space)
        delete b;
        return E_OUTOFMEMORY;
    }
    *out = b;
    return D3D_OK;
}

// Execute (C §6.1): the viewport is current for the call.
// log=2: one line per Execute, what its instruction stream holds (walked in order, branches
// not followed): the opcodes with their record counts, triangles and vertices processed.
static void TraceExecute(const ExecBuf* eb, DWORD flags) {
    static const char* const kOps[] = {"?", "POINT", "LINE", "TRIANGLE", "MATRIXLOAD", "MATRIXMULTIPLY",
                                       "STATETRANSFORM", "STATELIGHT", "STATERENDER", "PROCESSVERTICES",
                                       "TEXTURELOAD", "EXIT", "BRANCHFORWARD", "SPAN", "SETSTATUS"};
    DWORD counts[15] = {};
    const D3DEXECUTEDATA& ed = eb->data;
    const uint8_t* base = eb->mem.data();
    const size_t size = eb->mem.size();
    size_t pos = ed.dwInstructionOffset;
    while (pos + sizeof(D3DINSTRUCTION) <= size) {
        const auto* ins = reinterpret_cast<const D3DINSTRUCTION*>(base + pos);
        const DWORD op = ins->bOpcode < 15 ? ins->bOpcode : 0;
        counts[op] += ins->wCount;
        if (ins->bOpcode == D3DOP_EXIT) break;
        pos += sizeof(D3DINSTRUCTION) + size_t(ins->bSize) * ins->wCount;
    }
    std::string ops;
    char part[48];
    for (DWORD i = 1; i < 15; i++) {
        if (!counts[i]) continue;
        snprintf(part, sizeof(part), "%s%s x%lu", ops.empty() ? " " : ", ", kOps[i], static_cast<unsigned long>(counts[i]));
        ops += part;
    }
    DD2D9_TRACE("Execute %p (%s): %lu vertices,%s", static_cast<const void*>(eb),
                flags == D3DEXECUTE_CLIPPED ? "clipped" : "unclipped", static_cast<unsigned long>(ed.dwVertexCount),
                ops.c_str());
}

HRESULT Device::ExecuteE(ExecBuf* eb, Viewport* vp, DWORD flags) {
    if (!eb) return DDERR_INVALIDOBJECT;
    Guard l;
    if (!vp) vp = cur;
    if (!vp) return DDERR_INVALIDPARAMS;  // XP faults inside its SEH frame
    if (vp->dev != this) return DDERR_INVALIDPARAMS;
    Viewport* prev = cur;
    cur = vp;  // no reference
    if (downloaded != vp->id) {
        const HRESULT hr = Download(vp);
        if (FAILED(hr)) {
            cur = prev;
            return hr;
        }
    }
    // XP leaves the viewport current, unreferenced, on the errors below; restored here (a
    // later SetCurrentViewport would release a reference never taken).
    if (LogLevel() >= 2) TraceExecute(eb, flags);
    HRESULT hr;
    try {
        hr = eb->dev != this ? DDERR_INVALIDPARAMS : eb->locked ? D3DERR_EXECUTE_LOCKED : ExecuteI(eb, flags);
    } catch (const std::bad_alloc&) {  // (the TL buffer and scratch: as DrawCommon)
        hr = E_OUTOFMEMORY;
    }
    cur = prev;
    return hr;
}

HRESULT Device::F1::Execute(IDirect3DExecuteBuffer* b, IDirect3DViewport* v, DWORD flags) {
    return o->ExecuteE(static_cast<ExecBuf*>(b), VpFrom(v), flags);
}

// The execute buffer walked as XP's D3DHAL_ExecutePick walks it (ExecuteI with `picking`:
// transforms and state, no drawing), the hits kept for GetPickRecords. Its result is ignored,
// as XP's: D3D_OK.
HRESULT Device::F1::Pick(IDirect3DExecuteBuffer* b, IDirect3DViewport* v, DWORD, D3DRECT* r) {
    if (!b || !v || !r) return DDERR_INVALIDOBJECT;
    Guard l;
    ExecBuf* eb = static_cast<ExecBuf*>(b);
    if (eb->dev != o || VpFrom(v)->dev != o) return DDERR_INVALIDPARAMS;
    if (eb->locked) return D3DERR_EXECUTE_LOCKED;
    o->pickRecs.clear();
    // What the walk's vertices would leave in the clip status, extents and statistics is
    // put back: a pick isn't a draw.
    const DWORD keptStatus = o->status;
    float keptExt[4];
    memcpy(keptExt, o->ext, sizeof(keptExt));
    const D3DSTATS keptStats = o->stats;
    o->picking = r;
    o->ExecuteE(eb, VpFrom(v), D3DEXECUTE_CLIPPED);
    o->picking = nullptr;
    o->status = keptStatus;
    memcpy(o->ext, keptExt, sizeof(keptExt));
    o->stats = keptStats;
    return D3D_OK;
}

// As XP: the records copied when there is room for all of them, the count written always.
HRESULT Device::F1::GetPickRecords(DWORD* n, D3DPICKRECORD* recs) {
    if (!n) return DDERR_INVALIDPARAMS;  // XP writes it unchecked
    Guard l;
    const DWORD count = DWORD(o->pickRecs.size());
    if (recs && *n >= count) std::copy(o->pickRecs.begin(), o->pickRecs.end(), recs);
    *n = count;
    return D3D_OK;
}

// The colours and texture coordinates of execGpu[id]'s vertices, made on the CPU as its
// PROCESSVERTICES would have: with the matrices, the material and the states of that moment,
// not of now. Their positions and clip codes are in the TL buffer already.
void Device::LightExec(int id) {
    ExecGpu& g = execGpu[size_t(id)];
    if (execLit.size() < g.n) execLit.resize(g.n);
    struct Then {  // (put back however this ends)
        Device* d;
        ExecGpu& g;
        Then(Device* d, ExecGpu& g) : d(d), g(g) { Swap(); }
        ~Then() { Swap(); }
        void Swap() {
            std::swap(d->world, g.world);
            std::swap(d->view, g.view);
            std::swap(d->curMat, g.mat);
            std::swap(d->ls, g.ls);
            std::swap(d->rs[28], g.fogOn);
            std::swap(d->rs[29], g.specOn);
            std::swap(d->rs[48], g.rangeFog);
        }
    } then(this, g);
    TransformVerts(this, g.src, 32, g.fvf, g.n, false, g.lit, false, execLit.data());
    for (DWORD k = 0; k < g.n; k++) {
        if (tlGpu[g.dest + k] != id) continue;  // (another PROCESSVERTICES' since)
        PVert& o = tl[g.dest + k];
        o.diffuse = execLit[k].diffuse;
        o.specular = execLit[k].specular;
        memcpy(o.tex[0], execLit[k].tex[0], sizeof(o.tex[0]));
    }
    g.done = true;
}

// ---------------------------------------------------------------- Execute (C §6.2)

// What one Execute's steps share.
struct Device::ExecWalk {
    ExecBuf* eb;
    DWORD flags;
    uint8_t* base;
    size_t size;
    // gpuexec=on: PROCESSVERTICES' transforms drawn by the lighting vertex
    // shader (GpuContext::DrawLit) where every vertex of the primitives waiting came from the
    // same one; else those transforms are lit on the CPU now (LightExec).
    bool gpuExec;
    bool copied = false;     // a PROCESSVERTICES COPY ran: the rest is drawn unclipped
    bool lightFlag = false;  // sticky for the Execute (C §6.4)
    D3DPRIMITIVETYPE batchType = D3DPT_TRIANGLELIST;  // what waits in execBatch
};

// Whether every index waiting names a vertex of one PROCESSVERTICES (its index in execGpu,
// or -1): their range first (SSE2), and where the TL buffer's marks over all of it are that
// one's (4 at a time), done; else index by index.
int Device::ExecOneTransform(const WORD* ix, size_t count) const {
    WORD lo, hi;
    IndexRange16(ix, count, &lo, &hi);
    if (lo > hi || hi >= tlGpu.size()) return -1;
    const int id = tlGpu[lo];
    if (id < 0) return -1;
    const int* m = tlGpu.data() + lo;
    const size_t n = size_t(hi - lo) + 1;
    const __m128i want = _mm_set1_epi32(id);
    __m128i diff = _mm_setzero_si128();
    size_t i = 0;
    for (; i + 4 <= n; i += 4)
        diff = _mm_or_si128(diff, _mm_xor_si128(_mm_loadu_si128(reinterpret_cast<const __m128i*>(m + i)), want));
    bool all = _mm_movemask_epi8(_mm_cmpeq_epi32(diff, _mm_setzero_si128())) == 0xFFFF;
    for (; i < n && all; i++) all = m[i] == id;
    if (all) return id;
    for (size_t k = 0; k < count; k++)  // (between them, vertices of another: the indices' own)
        if (tlGpu[ix[k]] != id) return -1;
    return id;
}

// The primitives waiting drawn by DrawLit; false: they have to be drawn from the TL buffer.
bool Device::ExecDrawGpu(const ExecWalk& w) {
    std::vector<WORD>& batch = execBatch;
    const int id = ExecOneTransform(batch.data(), batch.size());
    if (id < 0) return false;
    ExecGpu& g = execGpu[size_t(id)];
    static std::vector<WORD> own;  // (not execIdx: ExecDraw's caller may be reading it; g_lock held)
    own.resize(batch.size());
    {  // the indices from the transform's first vertex: 8 at a time
        const __m128i dest = _mm_set1_epi16(short(g.dest));
        size_t k = 0;
        for (; k + 8 <= batch.size(); k += 8)
            _mm_storeu_si128(reinterpret_cast<__m128i*>(own.data() + k),
                             _mm_sub_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i*>(batch.data() + k)), dest));
        for (; k < batch.size(); k++) own[k] = WORD(batch[k] - g.dest);
    }
    Use u(this);
    if (!u.ok) return true;
    BindTextures9();
    g.lp.lights = reinterpret_cast<const float(*)[4]>(execLights.data() + g.lightsAt);
    ctx.SetFogProjection(&proj._11);
    const D3DMATRIX pm = Mul(proj, map.mclip);
    ctx.SetWProj(&pm._11);
    const UINT ni = UINT(own.size());
    return ctx.DrawLit(g.lp, {DWORD(w.batchType), g.fvf, g.src, 32, g.n, own.data(), ni, PrimCount(w.batchType, ni),
                              rs[7] != D3DZB_FALSE});
}

// Draws what is waiting.
void Device::ExecFlush(const ExecWalk& w) {
    std::vector<WORD>& batch = execBatch;
    std::vector<std::pair<DWORD, DWORD>>& parts = execParts;
    if (parts.empty()) return;
    if (!w.gpuExec || execGpu.empty() || !ExecDrawGpu(w)) {
        for (WORD i : batch) {
            const int b = i < tlGpu.size() ? tlGpu[i] : -1;
            if (b < 0 || execGpu[size_t(b)].done) continue;
            LightExec(b);
        }
        DrawPVertsBatch(this, w.batchType, tl.data(), DWORD(tl.size()), batch.data(), parts,
                        w.flags == D3DEXECUTE_CLIPPED && !w.copied);
    }
    batch.clear();
    parts.clear();
}

// Draws an index list of TL-buffer vertices (with the ones waiting, when it can).
void Device::ExecDraw(ExecWalk& w, D3DPRIMITIVETYPE type, const WORD* idx, DWORD ni) {
    if (picking) return;  // points, lines and spans aren't picked
    CountPrims(this, type, PrimCount(type, ni), 0);
    if (rs[30]) {  // ZVISIBLE: nothing drawn, "visible"
        status &= ~DWORD(D3DSTATUS_ZNOTVISIBLE);
        return;
    }
    std::vector<WORD>& batch = execBatch;
    std::vector<std::pair<DWORD, DWORD>>& parts = execParts;
    if (!parts.empty() && type != w.batchType) ExecFlush(w);
    w.batchType = type;
    parts.emplace_back(DWORD(batch.size()), ni);
    batch.insert(batch.end(), idx, idx + ni);
}

void Device::ExecPoints(ExecWalk& w, const uint8_t* rec, DWORD count) {
    std::vector<WORD>& idx = execIdx;  // (kept from Execute to Execute)
    for (DWORD i = 0; i < count; i++) {
        const D3DPOINT& p = reinterpret_cast<const D3DPOINT*>(rec)[i];
        idx.resize(p.wCount);
        for (WORD k = 0; k < p.wCount; k++) idx[k] = WORD(p.wFirst + k);
        if (p.wCount) ExecDraw(w, D3DPT_POINTLIST, idx.data(), p.wCount);
    }
}

void Device::ExecLines(ExecWalk& w, const uint8_t* rec, DWORD count) {
    std::vector<WORD>& idx = execIdx;  // (kept from Execute to Execute)
    idx.resize(2 * count);
    for (DWORD i = 0; i < count; i++) {
        const D3DLINE& l = reinterpret_cast<const D3DLINE*>(rec)[i];
        idx[2 * i] = l.v1;
        idx[2 * i + 1] = l.v2;
    }
    if (count) ExecDraw(w, D3DPT_LINELIST, idx.data(), 2 * count);
}

// XP's GenPickTriangle: the triangle (its part inside the clip volume, for one
// the volume cuts) covers the rectangle's top-left pixel; the record names the
// triangle's offset from the start of the instructions and its depth there.
void Device::ExecPickTriangles(const ExecWalk& w, const uint8_t* rec, DWORD count) {
    const float px = float(picking->x1), py = float(picking->y1);
    // Whether (px, py) is in the screen triangle a-b-c, and its depth there.
    auto hit = [px, py](const PVert& a0, const PVert& a1, const PVert& a2, float* z) {
        const float area = (a1.sx - a0.sx) * (a2.sy - a0.sy) - (a2.sx - a0.sx) * (a1.sy - a0.sy);
        if (area == 0.0f) return false;
        const float w0 = ((a1.sx - px) * (a2.sy - py) - (a2.sx - px) * (a1.sy - py)) / area;
        const float w1 = ((a2.sx - px) * (a0.sy - py) - (a0.sx - px) * (a2.sy - py)) / area;
        const float w2 = 1.0f - w0 - w1;
        if (w0 < 0 || w1 < 0 || w2 < 0) return false;
        *z = w0 * a0.sz + w1 * a1.sz + w2 * a2.sz;
        return true;
    };
    for (DWORD i = 0; i < count; i++) {
        const D3DTRIANGLE& t = reinterpret_cast<const D3DTRIANGLE*>(rec)[i];
        if (t.v1 >= tl.size() || t.v2 >= tl.size() || t.v3 >= tl.size()) continue;
        const PVert &a0 = tl[t.v1], &a1 = tl[t.v2], &a2 = tl[t.v3];
        const WORD ca = a0.code & 0x3F, cb = a1.code & 0x3F, cc = a2.code & 0x3F;
        if (ca & cb & cc) continue;  // wholly outside one plane
        float at = 0;
        bool found = false;
        if (!(ca | cb | cc)) {
            found = hit(a0, a1, a2, &at);
        } else {
            // Clipped in clip space, the pieces projected as drawing does.
            PVert poly[kMaxPoly] = {a0, a1, a2};
            const int pn = ClipPoly(poly, 3, ca | cb | cc, 0, true);
            for (int j = 0; j < pn; j++) Project(map, &poly[j]);
            for (int j = 1; j + 1 < pn && !found; j++) found = hit(poly[0], poly[j], poly[j + 1], &at);
        }
        if (!found) continue;
        D3DPICKRECORD r = {};
        r.bOpcode = D3DOP_TRIANGLE;
        r.dwOffset = DWORD(reinterpret_cast<const uint8_t*>(&t) - (w.base + w.eb->data.dwInstructionOffset));
        r.dvZ = at;
        pickRecs.push_back(r);
    }
}

// The extents also grow by the part of a triangle the clip volume cuts that is
// drawn (its corners off the viewport don't count, the points where its edges
// cross the viewport's do), as XP's clipper grows them by the vertices it makes.
// Retained Mode clears and redraws the 32-pixel squares the extents touch: by the
// corners inside alone, an object crossing the screen's edge, or a wall with all
// its corners off it, came back too small or empty (Biko: black squares and stale
// pieces behind the characters).
void Device::ExecGrowExtents(const WORD* idx, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const WORD a = idx[3 * i], b = idx[3 * i + 1], c = idx[3 * i + 2];
        if (a >= tl.size() || b >= tl.size() || c >= tl.size()) continue;
        const WORD ca = tl[a].code & 0x3F, cb = tl[b].code & 0x3F, cc = tl[c].code & 0x3F;
        if ((ca & cb & cc) || !(ca | cb | cc)) continue;  // wholly outside, or inside (counted)
        PVert poly[kMaxPoly] = {tl[a], tl[b], tl[c]};
        const int pn = ClipPoly(poly, 3, ca | cb | cc, 0, true);
        for (int j = 0; j < pn; j++) {
            Project(map, &poly[j]);
            const float x = std::clamp(poly[j].sx, map.X, map.X + map.W);
            const float y = std::clamp(poly[j].sy, map.Y, map.Y + map.H);
            ext[0] = std::min(ext[0], x);
            ext[1] = std::min(ext[1], y);
            ext[2] = std::max(ext[2], x);
            ext[3] = std::max(ext[3], y);
        }
    }
}

void Device::ExecTriangles(ExecWalk& w, const uint8_t* rec, DWORD count) {
    std::vector<WORD>& idx = execIdx;  // (kept from Execute to Execute)
    // Each record's v1, v2, v3 (its first three WORDs): 8 bytes copied a triangle, the
    // fourth WORD (the flags) overwritten by the next one's v1 (one WORD to spare).
    idx.resize(3 * size_t(count) + 1);
    for (DWORD i = 0; i < count; i++) memcpy(idx.data() + 3 * size_t(i), rec + size_t(i) * sizeof(D3DTRIANGLE), 8);
    idx.resize(3 * size_t(count));
    // (Not where every corner named is of one of this Execute's transforms that left
    // no vertex outside: nothing is cut.)
    const auto mayCut = [&] {
        if (!w.gpuExec || execGpu.empty()) return true;
        const int id = ExecOneTransform(idx.data(), idx.size());
        return id < 0 || execGpu[size_t(id)].outside;
    };
    if (count && w.flags == D3DEXECUTE_CLIPPED && !w.copied && !rs[30] && mayCut())
        ExecGrowExtents(idx.data(), count);
    if (count) ExecDraw(w, D3DPT_TRIANGLELIST, idx.data(), 3 * count);
}

HRESULT Device::ExecMatrixLoad(const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DMATRIXLOAD& m = reinterpret_cast<const D3DMATRIXLOAD*>(rec)[i];
        if (!m.hDestMatrix || !m.hSrcMatrix) return DDERR_INVALIDPARAMS;
        auto s = matrices.find(m.hSrcMatrix), dst = matrices.find(m.hDestMatrix);
        if (s == matrices.end() || dst == matrices.end()) return E_FAIL;
        dst->second = s->second;
        MatrixChanged(m.hDestMatrix);
    }
    return D3D_OK;
}

HRESULT Device::ExecMatrixMultiply(const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DMATRIXMULTIPLY& m = reinterpret_cast<const D3DMATRIXMULTIPLY*>(rec)[i];
        auto a = matrices.find(m.hSrcMatrix1), b = matrices.find(m.hSrcMatrix2), dst = matrices.find(m.hDestMatrix);
        if (!m.hSrcMatrix1 || !m.hSrcMatrix2 || a == matrices.end() || b == matrices.end() || dst == matrices.end())
            return E_FAIL;
        dst->second = Mul(a->second, b->second);
        MatrixChanged(m.hDestMatrix);
    }
    return D3D_OK;
}

HRESULT Device::ExecStateTransform(const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DSTATE& s = reinterpret_cast<const D3DSTATE*>(rec)[i];
        const DWORD st = s.dtstTransformStateType, h = s.dwArg[0];
        if (st > 256) {
            if (st - 256 < overXS.size()) overXS[st - 256] = h != 0;
            continue;
        }
        if (st < overXS.size() && overXS[st]) continue;
        if (!h) {
            if (version >= 2) return DDERR_INVALIDPARAMS;
            break;  // version 1: the rest of the instruction is skipped
        }
        if (st < 1 || st > 3) return E_FAIL;
        auto m = matrices.find(h);
        if (m == matrices.end()) return E_FAIL;
        *Xform(st) = m->second;
        bound[st - 1] = h;
    }
    return D3D_OK;
}

HRESULT Device::ExecStateLight(const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DSTATE& s = reinterpret_cast<const D3DSTATE*>(rec)[i];
        const HRESULT hr = SetLS(s.dlstLightStateType, s.dwArg[0]);
        if (FAILED(hr)) return hr;
    }
    return D3D_OK;
}

void Device::ExecStateRender(const uint8_t* rec, DWORD count) {
    Use u(this);
    for (DWORD i = 0; i < count; i++) {
        const D3DSTATE& s = reinterpret_cast<const D3DSTATE*>(rec)[i];
        const DWORD st = s.drstRenderStateType;
        if (st > 256) {
            if (st - 256 < overRS.size()) overRS[st - 256] = s.dwArg[0] != 0;
            continue;
        }
        if (st < overRS.size() && overRS[st]) continue;
        SetRS(st, s.dwArg[0], true);
    }
}

// PROCESSVERTICES COPY: n transformed vertices as they are.
void Device::ExecCopyVertices(ExecWalk& w, const D3DPROCESSVERTICES& p, const uint8_t* src, DWORD n) {
    std::fill(tlGpu.begin() + p.wDest, tlGpu.begin() + p.wDest + n, -1);
    for (DWORD k = 0; k < n; k++) {
        const D3DTLVERTEX& s = reinterpret_cast<const D3DTLVERTEX*>(src)[k];
        PVert& o = tl[p.wDest + k];
        o.sx = s.sx;
        o.sy = s.sy;
        o.sz = s.sz;
        o.rhw = s.rhw;
        o.cx = s.sx, o.cy = s.sy, o.cz = s.sz, o.cw = 1.0f;
        o.diffuse = s.color;
        o.specular = s.specular;
        o.tex[0][0] = s.tu;
        o.tex[0][1] = s.tv;
        o.code = 0;
        ext[0] = std::min(ext[0], s.sx);
        ext[1] = std::min(ext[1], s.sy);
        ext[2] = std::max(ext[2], s.sx);
        ext[3] = std::max(ext[3], s.sy);
    }
    w.copied = true;
    status &= 0xFF000FFF;
}

// PROCESSVERTICES TRANSFORM and TRANSFORMLIGHT.
void Device::ExecTransformVertices(ExecWalk& w, const D3DPROCESSVERTICES& p, DWORD op, const uint8_t* src, DWORD n) {
    if (op == D3DPROCESSVERTICES_TRANSFORMLIGHT) w.lightFlag = true;
    const DWORD fvf = op == D3DPROCESSVERTICES_TRANSFORMLIGHT ? D3DFVF_VERTEX : D3DFVF_LVERTEX;
    const bool lit = w.lightFlag && fvf == D3DFVF_VERTEX && FindMatHandle(ls.material);
    std::fill(tlGpu.begin() + p.wDest, tlGpu.begin() + p.wDest + n, -1);
    static float L[kLitMaxLights * 8][4];  // (g_lock held)
    GpuContext::LitParams lp;
    if (w.gpuExec && n && GpuLitParams(this, fvf, lit, &lp, L)) {
        // Positions and clip codes only (the status, the extents, a pick, the
        // clipper's); the rest is the shader's.
        const DWORD codes =
            TransformVerts(this, src, 32, fvf, n, w.flags == D3DEXECUTE_CLIPPED, lit, true, &tl[p.wDest], 1, 0);
        execGpu.push_back({src, fvf, p.wDest, n, lit, false, codes != 0, lp, execLights.size(),
                           world, view, curMat, ls, rs[28], rs[29], rs[48]});
        const auto* l4 = reinterpret_cast<const std::array<float, 4>*>(&L[0][0]);
        execLights.insert(execLights.end(), l4, l4 + lp.nLights * 8);
        std::fill(tlGpu.begin() + p.wDest, tlGpu.begin() + p.wDest + n, int(execGpu.size() - 1));
    } else {
        TransformVerts(this, src, 32, fvf, n, w.flags == D3DEXECUTE_CLIPPED, lit, true, &tl[p.wDest]);
    }
    if (w.flags != D3DEXECUTE_CLIPPED) status &= 0xFF000FFF;  // unclipped: no intersection (C §6.2)
    stats.dwVerticesProcessed += n;
}

void Device::ExecProcessVertices(ExecWalk& w, const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DPROCESSVERTICES& p = reinterpret_cast<const D3DPROCESSVERTICES*>(rec)[i];
        // Source vertices at the buffer's start + wStart (dwVertexOffset isn't read).
        const size_t srcOff = size_t(p.wStart) * 32;
        DWORD n = p.dwCount;
        if (srcOff >= w.size) continue;
        n = std::min<DWORD>(n, DWORD((w.size - srcOff) / 32));
        if (p.wDest >= tl.size()) continue;
        n = std::min<DWORD>(n, DWORD(tl.size() - p.wDest));
        const uint8_t* src = w.base + srcOff;
        const DWORD op = p.dwFlags & D3DPROCESSVERTICES_OPMASK;
        if (op == D3DPROCESSVERTICES_COPY) {
            ExecCopyVertices(w, p, src, n);
            continue;
        }
        ExecTransformVertices(w, p, op, src, n);
    }
}

HRESULT Device::ExecTextureLoad(const uint8_t* rec, DWORD count) {
    for (DWORD i = 0; i < count; i++) {
        const D3DTEXTURELOAD& t = reinterpret_cast<const D3DTEXTURELOAD*>(rec)[i];
        auto known = [&](DWORD h) { return std::find(texHandles.begin(), texHandles.end(), h) != texHandles.end(); };
        Surface* dst = known(t.hDestTexture) ? SurfaceForHandle(t.hDestTexture) : nullptr;
        Surface* src = known(t.hSrcTexture) ? SurfaceForHandle(t.hSrcTexture) : nullptr;
        if (!dst || !src) return D3DERR_TEXTURE_CREATE_FAILED;
        if (FAILED(CopyTexture(dst, src))) return D3DERR_TEXTURE_LOAD_FAILED;
    }
    return D3D_OK;
}

void Device::ExecSpans(ExecWalk& w, const uint8_t* rec, DWORD count, size_t recSize) {
    std::vector<WORD>& idx = execIdx;  // (kept from Execute to Execute)
    for (DWORD i = 0; i < count; i++) {
        const D3DSPAN& sp = *reinterpret_cast<const D3DSPAN*>(rec + i * recSize);
        idx.resize(sp.wCount);
        for (WORD k = 0; k < sp.wCount; k++) idx[k] = WORD(sp.wFirst + k);
        if (sp.wCount) ExecDraw(w, D3DPT_POINTLIST, idx.data(), sp.wCount);
    }
}

void Device::ExecSetStatus(const uint8_t* rec) {
    const D3DSTATUS& s = *reinterpret_cast<const D3DSTATUS*>(rec);
    if (s.dwFlags & D3DSETSTATUS_STATUS) status = s.dwStatus;
    if (s.dwFlags & D3DSETSTATUS_EXTENTS) {
        ext[0] = float(s.drExtent.x1);
        ext[1] = float(s.drExtent.y1);
        ext[2] = float(s.drExtent.x2);
        ext[3] = float(s.drExtent.y2);
    }
}

// The instruction stream, from its first instruction to EXIT, an error or the buffer's end.
HRESULT Device::ExecInstructions(ExecWalk& w) {
    ExecBuf* const eb = w.eb;
    const uint8_t* const base = w.base;
    const size_t size = w.size;
    size_t pos = eb->data.dwInstructionOffset;
    // EXIT: the status and extents into the buffer (a pick leaves them alone).
    auto exit = [&] {
        if (!picking) {
            eb->data.dsStatus.dwFlags = 0;
            eb->data.dsStatus.dwStatus = status;
            ExtentRect(map, ext, &eb->data.dsStatus.drExtent);
        }
        return D3D_OK;
    };
    while (pos <= size && size - pos >= sizeof(D3DINSTRUCTION)) {
        const auto* ins = reinterpret_cast<const D3DINSTRUCTION*>(base + pos);
        if (ins->bOpcode != D3DOP_POINT && ins->bOpcode != D3DOP_LINE && ins->bOpcode != D3DOP_TRIANGLE &&
            ins->bOpcode != D3DOP_SPAN)
            ExecFlush(w);
        const uint8_t* rec = base + pos + sizeof(D3DINSTRUCTION);
        const DWORD count = ins->wCount;
        auto fits = [&](size_t recSize) { return size_t(rec - base) + recSize * count <= size; };
        size_t recSize;
        HRESULT hr;
        switch (ins->bOpcode) {
        case D3DOP_POINT:
            recSize = sizeof(D3DPOINT);
            if (!fits(recSize)) return D3D_OK;
            ExecPoints(w, rec, count);
            break;
        case D3DOP_LINE:
            recSize = sizeof(D3DLINE);
            if (!fits(recSize)) return D3D_OK;
            ExecLines(w, rec, count);
            break;
        case D3DOP_TRIANGLE:
            recSize = sizeof(D3DTRIANGLE);
            if (!fits(recSize)) return D3D_OK;
            if (picking) ExecPickTriangles(w, rec, count);
            else ExecTriangles(w, rec, count);
            break;
        case D3DOP_MATRIXLOAD:
            recSize = sizeof(D3DMATRIXLOAD);
            if (!fits(recSize)) return D3D_OK;
            hr = ExecMatrixLoad(rec, count);
            if (FAILED(hr)) return hr;
            break;
        case D3DOP_MATRIXMULTIPLY:
            recSize = sizeof(D3DMATRIXMULTIPLY);
            if (!fits(recSize)) return D3D_OK;
            hr = ExecMatrixMultiply(rec, count);
            if (FAILED(hr)) return hr;
            break;
        case D3DOP_STATETRANSFORM:
            recSize = sizeof(D3DSTATE);
            if (!fits(recSize)) return D3D_OK;
            hr = ExecStateTransform(rec, count);
            if (FAILED(hr)) return hr;
            break;
        case D3DOP_STATELIGHT:
            recSize = sizeof(D3DSTATE);
            if (picking) break;  // (XP's pick walk skips it)
            if (!fits(recSize)) return D3D_OK;
            hr = ExecStateLight(rec, count);
            if (FAILED(hr)) return hr;
            break;
        case D3DOP_STATERENDER:
            recSize = sizeof(D3DSTATE);
            if (!fits(recSize)) return D3D_OK;
            ExecStateRender(rec, count);
            break;
        case D3DOP_PROCESSVERTICES:
            recSize = sizeof(D3DPROCESSVERTICES);
            if (!fits(recSize)) return D3D_OK;
            ExecProcessVertices(w, rec, count);
            break;
        case D3DOP_TEXTURELOAD:
            recSize = sizeof(D3DTEXTURELOAD);
            if (picking) break;  // (XP's pick walk skips it)
            if (!fits(recSize)) return D3D_OK;
            hr = ExecTextureLoad(rec, count);
            if (FAILED(hr)) return hr;
            break;
        case D3DOP_EXIT:
            return exit();
        case D3DOP_BRANCHFORWARD: {
            if (!fits(sizeof(D3DBRANCH)) || !count) return D3D_OK;
            const D3DBRANCH& b = *reinterpret_cast<const D3DBRANCH*>(rec);
            const bool c = (status & b.dwMask) == b.dwValue;
            if (c != bool(b.bNegate)) {
                if (!b.dwOffset) return exit();  // as EXIT
                if (b.dwOffset >= size - pos) return D3D_OK;  // past the end (or wrapping round): stop
                pos += b.dwOffset;
                continue;
            }
            recSize = sizeof(D3DBRANCH);
            break;
        }
        case D3DOP_SPAN:
            // Drawn only on XP's driver path (unclipped execution, or after a PROCESSVERTICES
            // COPY), skipped when clipped (C §6). Each record (bSize bytes, a D3DSPAN first):
            // wCount TL vertices from wFirst, one pixel each, drawn here as points.
            recSize = ins->bSize;
            if (recSize < sizeof(D3DSPAN) || !fits(recSize) || (w.flags == D3DEXECUTE_CLIPPED && !w.copied)) break;
            ExecSpans(w, rec, count, recSize);
            break;
        case D3DOP_SETSTATUS:
            recSize = sizeof(D3DSTATUS);
            if (!fits(recSize)) return D3D_OK;
            if (count) ExecSetStatus(rec);
            break;
        default:  // 0 or unknown: a silent stop, the status not written
            if (!picking) memset(&eb->data.dsStatus, 0, sizeof(eb->data.dsStatus));
            return D3D_OK;
        }
        pos = size_t(rec - base) + recSize * count;
    }
    return D3D_OK;
}

HRESULT Device::ExecuteI(ExecBuf* eb, DWORD flags) {
    if (!rt || rt->CantDraw(false) || (z && z->CantDraw(false))) {
        if (inScene) lostInScene = true;
        return DDERR_SURFACELOST;
    }
    if (flags != D3DEXECUTE_CLIPPED && flags != D3DEXECUTE_UNCLIPPED) return DDERR_INVALIDPARAMS;
    const D3DEXECUTEDATA& ed = eb->data;
    uint8_t* base = eb->mem.data();
    const size_t size = eb->mem.size();
    // (At most 65536: nothing addresses more, wDest and the indices being WORDs.)
    const DWORD tlSize = std::min<DWORD>(std::max<DWORD>(ed.dwVertexCount, 4096), 65536);
    if (tl.size() < tlSize) tl.resize(tlSize);
    // Consecutive points, lines or triangles are drawn together, as one Direct3D 9 draw: a
    // game's execute buffer may hold a TRIANGLE instruction per triangle or per strip, each a
    // draw of its own otherwise (driver work every time). Any other instruction (a state, a
    // matrix, PROCESSVERTICES, a branch, the end) draws what is waiting first, so every
    // primitive is drawn in the same order and with the same states as one by one. Each
    // instruction keeps the vertices and clipping it had drawn alone, and the draw is split
    // again where one draw would decide anything otherwise for it (GpuContext::Draw).
    std::vector<WORD>& batch = execBatch;
    std::vector<std::pair<DWORD, DWORD>>& parts = execParts;  // each instruction's indices in `batch`
    batch.clear();
    parts.clear();
    const bool gpuExec = g_config.gpuMesh && g_config.gpuExec && kind != kRamp;
    execGpu.clear();
    execLights.clear();
    if (tlGpu.size() < tl.size()) tlGpu.resize(tl.size(), -1);
    struct GpuReset {  // (the TL buffer's marks undone at the end, whichever way it comes)
        Device* d;
        ~GpuReset() {
            for (const ExecGpu& g : d->execGpu)
                std::fill(d->tlGpu.begin() + g.dest, d->tlGpu.begin() + g.dest + g.n, -1);
            d->execGpu.clear();
        }
    } gpuReset{this};
    ExecWalk w{eb, flags, base, size, gpuExec};
    struct AtExit {  // (every way out draws what is waiting, as drawn one by one it would be)
        Device* d;
        const ExecWalk& w;
        ~AtExit() {
            try {
                d->ExecFlush(w);
            } catch (...) {  // (out of memory: a destructor can't throw)
            }
        }
    } atExit{this, w};
    return ExecInstructions(w);
}

}  // namespace d6
}  // namespace dd2d9
