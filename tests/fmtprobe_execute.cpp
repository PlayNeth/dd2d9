// fmtprobe: what an execute buffer's instructions do, beyond a quad's (fmtprobe_drawing.cpp): points,
// lines and spans, triangles' edge and strip flags, vertices copied and lit, matrices loaded and
// multiplied, textures loaded, branches and the status they test, states by instruction, picking.
#include "fmtprobe_scene.h"

namespace {

struct Executing {
    IDirectDraw* dd = nullptr;
    IDirect3D* d3d = nullptr;
    IDirectDrawSurface* rt = nullptr;
    IDirect3DDevice* dev = nullptr;
    IDirect3DViewport* vp = nullptr;
    IDirect3DExecuteBuffer* eb = nullptr;
    IDirect3DMaterial* mat = nullptr;
    D3DMATRIXHANDLE one = 0, half = 0, moved = 0, out = 0;
    D3DMATERIALHANDLE hmat = 0;
    D3DSTATUS status = {};
    DWORD bufferSize = 0;

    HRESULT Create(const DeviceKind& k) {
        HRESULT hr = E_FAIL;
        for (const Rgb* f : kTargets) {
            hr = OldTarget(dd, k.hardware, f, &rt);
            if (SUCCEEDED(hr)) hr = rt->QueryInterface(*k.guid, reinterpret_cast<void**>(&dev));
            if (dev) {
                P("\n  %s device, a target of %s:\n", k.name, FormatName(f));
                break;
            }
            if (rt) rt->Release();
            rt = nullptr;
        }
        if (!dev) {
            P("\n  %s device: none (0x%08lx)\n", k.name, hr);
            return hr;
        }
        D3DVIEWPORT vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvScaleX = vd.dvScaleY = 32.0f;
        vd.dvMaxX = vd.dvMaxY = vd.dvMaxZ = 1.0f;
        D3DMATERIAL m = {};
        m.dwSize = sizeof(m);
        m.diffuse.r = 0.5f, m.diffuse.g = 0.75f, m.diffuse.b = m.diffuse.a = 1.0f;
        m.ambient.r = 1.0f, m.ambient.g = 0.5f, m.ambient.b = 0.25f;
        m.dwRampSize = 16;
        D3DEXECUTEBUFFERDESC e = {};
        e.dwSize = sizeof(e);
        e.dwFlags = D3DDEB_BUFSIZE;
        e.dwBufferSize = bufferSize;
        D3DMATRIX id = Identity(), h = id, t = id;
        h._11 = h._22 = 0.5f, t._41 = 0.5f;
        hr = d3d->CreateViewport(&vp, nullptr);
        if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
        if (SUCCEEDED(hr)) hr = vp->SetViewport(&vd);
        if (SUCCEEDED(hr)) hr = dev->CreateMatrix(&one);
        if (SUCCEEDED(hr)) hr = dev->SetMatrix(one, &id);
        if (SUCCEEDED(hr)) hr = dev->CreateMatrix(&half);
        if (SUCCEEDED(hr)) hr = dev->SetMatrix(half, &h);
        if (SUCCEEDED(hr)) hr = dev->CreateMatrix(&moved);
        if (SUCCEEDED(hr)) hr = dev->SetMatrix(moved, &t);
        if (SUCCEEDED(hr)) hr = dev->CreateMatrix(&out);
        if (SUCCEEDED(hr)) hr = d3d->CreateMaterial(&mat, nullptr);
        if (SUCCEEDED(hr)) hr = mat->SetMaterial(&m);
        if (SUCCEEDED(hr)) hr = mat->GetHandle(dev, &hmat);
        if (SUCCEEDED(hr)) hr = dev->CreateExecuteBuffer(&e, &eb, nullptr);
        if (FAILED(hr)) P("    (no viewport, matrix or execute buffer: 0x%08lx)\n", hr);
        return hr;
    }
    ~Executing() {
        if (eb) eb->Release();
        if (mat) mat->Release();
        for (const D3DMATRIXHANDLE h : {one, half, moved, out})
            if (h) dev->DeleteMatrix(h);
        if (vp) vp->Release();
        if (dev) dev->Release();
        if (rt) rt->Release();
    }

    static void SetStatus(Buffer& b, DWORD flags, DWORD value, LONG x1, LONG y1, LONG x2, LONG y2) {
        D3DSTATUS s;
        memset(&s, 0, sizeof(s));
        s.dwFlags = flags, s.dwStatus = value;
        s.drExtent.x1 = x1, s.drExtent.y1 = y1, s.drExtent.x2 = x2, s.drExtent.y2 = y2;
        b.Op(D3DOP_SETSTATUS, sizeof(s), 1);
        b.Put(&s, sizeof(s));
    }

    // Vertices by `vertices`, instructions by `code`: executed on a cleared target, its status kept.
    template <class Vertices, class Code>
    HRESULT Run(DWORD count, const Vertices& vertices, const Code& code, DWORD flags = D3DEXECUTE_CLIPPED, bool clear = true) {
        D3DEXECUTEBUFFERDESC lock = {};
        lock.dwSize = sizeof(lock);
        HRESULT hr = eb->Lock(&lock);
        if (FAILED(hr)) return hr;
        memset(lock.lpData, 0, bufferSize);
        Buffer b = {static_cast<BYTE*>(lock.lpData), static_cast<BYTE*>(lock.lpData)};
        vertices(b);
        const DWORD start = DWORD(b.p - b.base);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, one);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_VIEW, one);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_PROJECTION, one);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_ZENABLE, FALSE);
        b.State(D3DOP_STATERENDER, D3DRENDERSTATE_DITHERENABLE, FALSE);
        // (The device keeps its status from one buffer to the next.)
        SetStatus(b, D3DSETSTATUS_ALL, D3DSTATUS_DEFAULT, 2048, 2048, 0, 0);
        code(b);
        b.Op(D3DOP_EXIT, 0, 0);
        const DWORD end = DWORD(b.p - b.base);
        eb->Unlock();
        D3DEXECUTEDATA x = {};
        x.dwSize = sizeof(x);
        x.dwVertexCount = count;
        x.dwInstructionOffset = start;
        x.dwInstructionLength = end - start;
        x.dsStatus.dwFlags = D3DSETSTATUS_ALL;
        x.dsStatus.drExtent.x1 = x.dsStatus.drExtent.y1 = 2048;
        eb->SetExecuteData(&x);
        D3DRECT all;
        all.x1 = all.y1 = 0, all.x2 = all.y2 = 64;
        if (clear) vp->Clear(1, &all, D3DCLEAR_TARGET);
        hr = dev->BeginScene();
        if (SUCCEEDED(hr)) hr = dev->Execute(eb, vp, flags);
        dev->EndScene();
        D3DEXECUTEDATA after = {};
        after.dwSize = sizeof(after);
        eb->GetExecuteData(&after);
        status = after.dsStatus;
        return hr;
    }
    bool Read() const { return SUCCEEDED((g_picture.Read<IDirectDrawSurface, DDSURFACEDESC>(rt, 64))); }
};

D3DTLVERTEX Corner(float x, float y, DWORD c = 0xFFFFFFFF) {
    D3DTLVERTEX v;
    memset(&v, 0, sizeof(v));
    v.sx = x, v.sy = y, v.sz = 0.5f, v.rhw = 1, v.color = c;
    return v;
}
void Copy(Buffer& b, DWORD count) {
    b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
    b.Vertices(D3DPROCESSVERTICES_COPY, 0, count);
}
void Triangle(Buffer& b, WORD v1, WORD v2, WORD v3, WORD flags) {
    D3DTRIANGLE t;
    memset(&t, 0, sizeof(t));
    t.v1 = v1, t.v2 = v2, t.v3 = v3, t.wFlags = flags;
    b.Put(&t, sizeof(t));
}

void Shapes(Executing& x) {
    const auto corners = [](Buffer& b) {
        static const float kAt[6][2] = {{2, 2}, {14, 2}, {2, 12}, {14, 12}, {18, 2}, {18, 12}};
        for (int i = 0; i < 6; i++) {
            const D3DTLVERTEX v = Corner(kAt[i][0], kAt[i][1], i == 1 ? 0xFF808080 : 0xFFFFFFFF);
            b.Put(&v, sizeof(v));
        }
    };
    const auto draw = [&](const char* name, const auto& code) {
        const HRESULT hr = x.Run(6, corners, [&](Buffer& b) {
            Copy(b, 6);
            code(b);
        });
        if (x.Read()) Greens(name, hr, 20, 14);
        P("      status 0x%lx, extents %ld,%ld-%ld,%ld\n", x.status.dwStatus, x.status.drExtent.x1, x.status.drExtent.y1, x.status.drExtent.x2,
          x.status.drExtent.y2);
    };
    draw("D3DOP_POINT, 3 from vertex 1", [](Buffer& b) {
        const D3DPOINT p = {3, 1};
        b.Op(D3DOP_POINT, sizeof(p), 1);
        b.Put(&p, sizeof(p));
    });
    draw("D3DOP_LINE, 0-3 and 2-1", [](Buffer& b) {
        D3DLINE l[2];
        memset(l, 0, sizeof(l));
        l[0].v1 = 0, l[0].v2 = 3, l[1].v1 = 2, l[1].v2 = 1;
        b.Op(D3DOP_LINE, sizeof(l[0]), 2);
        b.Put(l, sizeof(l));
    });
    draw("D3DOP_SPAN, 2 from vertex 0", [](Buffer& b) {
        const D3DSPAN p = {2, 0};
        b.Op(D3DOP_SPAN, sizeof(p), 1);
        b.Put(&p, sizeof(p));
    });
    draw("D3DOP_LINE in records of 8 bytes (bSize 8)", [](Buffer& b) {
        const WORD l[8] = {0, 3, 0, 0, 2, 1, 0, 0};
        b.Op(D3DOP_LINE, 8, 2);
        b.Put(l, sizeof(l));
    });
    // A wireframe triangle by its edges' flags; triangles that share two vertices with the last.
    static const struct {
        const char* name;
        WORD flags;
    } kEdges[] = {{"none", 0}, {"EDGEENABLE1", D3DTRIFLAG_EDGEENABLE1}, {"EDGEENABLE2", D3DTRIFLAG_EDGEENABLE2}, {"EDGEENABLE3", D3DTRIFLAG_EDGEENABLE3},
                  {"EDGEENABLETRIANGLE", D3DTRIFLAG_EDGEENABLETRIANGLE}};
    for (const auto& e : kEdges) {
        char name[64];
        snprintf(name, sizeof(name), "wireframe, a triangle 0 1 2 with %s", e.name);
        draw(name, [&](Buffer& b) {
            b.State(D3DOP_STATERENDER, D3DRENDERSTATE_FILLMODE, D3DFILL_WIREFRAME);
            b.Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 1);
            Triangle(b, 0, 1, 2, e.flags);
            b.State(D3DOP_STATERENDER, D3DRENDERSTATE_FILLMODE, D3DFILL_SOLID);
        });
    }
    static const struct {
        const char* name;
        WORD second;
    } kStrips[] = {{"START, then ODD with 9 9 3", D3DTRIFLAG_ODD}, {"START, then EVEN with 9 9 3", D3DTRIFLAG_EVEN}, {"START, then START with 1 2 3", D3DTRIFLAG_START}};
    for (const auto& e : kStrips)
        draw(e.name, [&](Buffer& b) {
            // (The first two of ODD's and EVEN's vertices are what the triangle before left: these name no vertex drawn.)
            b.Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 2);
            Triangle(b, 0, 1, 2, D3DTRIFLAG_START);
            if (e.second == D3DTRIFLAG_START) Triangle(b, 1, 2, 3, e.second);
            else Triangle(b, 5, 5, 3, e.second);
        });
    draw("STARTFLAT(2) and two more", [](Buffer& b) {
        b.Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 3);
        Triangle(b, 0, 1, 2, D3DTRIFLAG_STARTFLAT(2));
        Triangle(b, 1, 3, 2, D3DTRIFLAG_EVEN);
        Triangle(b, 4, 5, 3, 0);
    });
    draw("a triangle with a vertex past the buffer's count (0 1 60)", [](Buffer& b) {
        b.Op(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 1);
        Triangle(b, 0, 1, 60, 0);
    });
    draw("no instruction but EXIT", [](Buffer&) {});
}

void Codes(Executing& x) {
    // A white square 24,24-39,39 when untransformed by anything but what each case does.
    const auto square = [](Buffer& b) {
        for (int i = 0; i < 4; i++) {
            D3DLVERTEX v;
            memset(&v, 0, sizeof(v));
            v.x = i & 1 ? 0.25f : -0.25f, v.y = i & 2 ? -0.25f : 0.25f, v.z = 0.5f, v.color = 0xFF4080C0, v.specular = 0xFF102030;
            b.Put(&v, sizeof(v));
        }
        for (int i = 0; i < 4; i++) {
            D3DVERTEX v;
            memset(&v, 0, sizeof(v));
            v.x = i & 1 ? 0.25f : -0.25f, v.y = i & 2 ? -0.25f : 0.25f, v.z = 0.5f, v.nz = -1;
            b.Put(&v, sizeof(v));
        }
    };
    const auto draw = [&](const char* name, const auto& code, DWORD flags = D3DEXECUTE_CLIPPED) {
        const HRESULT hr = x.Run(8, square, code, flags);
        if (x.Read()) PrintBox(name, hr);
        P("        status 0x%lx, extents %ld,%ld-%ld,%ld\n", x.status.dwStatus, x.status.drExtent.x1, x.status.drExtent.y1, x.status.drExtent.x2,
          x.status.drExtent.y2);
    };
    const auto process = [](Buffer& b, DWORD flags, WORD start = 0, DWORD count = 4) {
        b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
        b.Vertices(flags, start, count);
    };
    draw("TRANSFORM", [&](Buffer& b) { process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0); });
    draw("TRANSFORM, D3DEXECUTE_UNCLIPPED", [&](Buffer& b) { process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0); }, D3DEXECUTE_UNCLIPPED);
    draw("TRANSFORM, UPDATEEXTENTS", [&](Buffer& b) { process(b, D3DPROCESSVERTICES_TRANSFORM | D3DPROCESSVERTICES_UPDATEEXTENTS), b.Quad(0); });
    draw("TRANSFORM, NOCOLOR", [&](Buffer& b) { process(b, D3DPROCESSVERTICES_TRANSFORM | D3DPROCESSVERTICES_NOCOLOR), b.Quad(0); });
    draw("COPY of untransformed vertices", [&](Buffer& b) { process(b, D3DPROCESSVERTICES_COPY), b.Quad(0); });
    draw("TRANSFORMLIGHT, no light, ambient 808080, a material", [&](Buffer& b) {
        b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_MATERIAL, x.hmat);
        b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_AMBIENT, 0x808080);
        process(b, D3DPROCESSVERTICES_TRANSFORMLIGHT, 4), b.Quad(4);
        b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_AMBIENT, 0);
    });
    draw("vertices processed to another place (wStart 0, wDest 4)", [&](Buffer& b) {
        b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
        D3DPROCESSVERTICES v;
        memset(&v, 0, sizeof(v));
        v.dwFlags = D3DPROCESSVERTICES_TRANSFORM, v.wStart = 0, v.wDest = 4, v.dwCount = 4;
        b.Put(&v, sizeof(v));
        b.Quad(4);
    });
    const auto matrices = [&](Buffer& b, BYTE op, D3DMATRIXHANDLE dest, D3DMATRIXHANDLE s1, D3DMATRIXHANDLE s2) {
        if (op == D3DOP_MATRIXLOAD) {
            const D3DMATRIXLOAD l = {dest, s1};
            b.Op(op, sizeof(l), 1);
            b.Put(&l, sizeof(l));
        } else {
            const D3DMATRIXMULTIPLY l = {dest, s1, s2};
            b.Op(op, sizeof(l), 1);
            b.Put(&l, sizeof(l));
        }
    };
    draw("MATRIXLOAD of a half into the world's", [&](Buffer& b) {
        matrices(b, D3DOP_MATRIXLOAD, x.out, x.half, 0);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.out);
        process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
    });
    draw("the same, loaded after it was set", [&](Buffer& b) {
        matrices(b, D3DOP_MATRIXLOAD, x.out, x.one, 0);
        b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.out);
        matrices(b, D3DOP_MATRIXLOAD, x.out, x.half, 0);
        process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
    });
    for (const bool order : {false, true})
        draw(order ? "MATRIXMULTIPLY of a move right by half and a half" : "MATRIXMULTIPLY of a half and a move right by half", [&](Buffer& b) {
            matrices(b, D3DOP_MATRIXMULTIPLY, x.out, order ? x.moved : x.half, order ? x.half : x.moved);
            b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.out);
            process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
        });
    // The status set, and branches on it.
    const auto set = [](Buffer& b, DWORD flags, DWORD value) { Executing::SetStatus(b, flags, value, 10, 11, 12, 13); };
    draw("SETSTATUS of all to 5, 10,11-12,13, nothing drawn", [&](Buffer& b) { set(b, D3DSETSTATUS_ALL, 5); });
    draw("SETSTATUS of the status alone", [&](Buffer& b) { set(b, D3DSETSTATUS_STATUS, 5); });
    draw("SETSTATUS of all, then the quad", [&](Buffer& b) { set(b, D3DSETSTATUS_ALL, 5), process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0); });
    static const struct {
        const char* name;
        DWORD mask, value;
        BOOL negate;
        bool out;  // vertices past the right edge before it
    } kBranches[] = {{"BRANCHFORWARD if status & 0 == 0", 0, 0, FALSE, false},
                     {"BRANCHFORWARD if not (status & 0 == 0)", 0, 0, TRUE, false},
                     {"BRANCHFORWARD if status & 2 == 2, nothing outside", 2, 2, FALSE, false},
                     {"BRANCHFORWARD if status & 2 == 2, past the right", 2, 2, FALSE, true},
                     {"BRANCHFORWARD if status & 0x2000 == 0x2000, past the right", 0x2000, 0x2000, FALSE, true}};
    for (const auto& k : kBranches)
        for (int to = 0; to < 3; to++) {
            // What is jumped over: a square at 24-39. What comes after it: one at 40-55.
            const DWORD over = 2 * sizeof(D3DINSTRUCTION) + sizeof(D3DPROCESSVERTICES) + 2 * sizeof(D3DTRIANGLE);
            const DWORD offset = to == 0 ? 0 : over + (to == 1 ? sizeof(D3DINSTRUCTION) + sizeof(D3DBRANCH) : 0);
            char name[96];
            snprintf(name, sizeof(name), "%s, %s", k.name, to == 0 ? "dwOffset 0" : to == 1 ? "over a square, from the branch" : "the same, from after it");
            draw(name, [&](Buffer& b) {
                if (k.out) {
                    matrices(b, D3DOP_MATRIXMULTIPLY, x.out, x.moved, x.moved);
                    b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.out);  // (1 to the right)
                    process(b, D3DPROCESSVERTICES_TRANSFORM);
                    b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.one);
                }
                D3DBRANCH j;
                memset(&j, 0, sizeof(j));
                j.dwMask = k.mask, j.dwValue = k.value, j.bNegate = k.negate, j.dwOffset = offset;
                b.Op(D3DOP_BRANCHFORWARD, sizeof(j), 1);
                b.Put(&j, sizeof(j));
                process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
                b.State(D3DOP_STATETRANSFORM, D3DTRANSFORMSTATE_WORLD, x.moved);
                process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
            });
        }
    // A texture loaded by an instruction, from one in system memory: what the one drawn with holds.
    {
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        x.rt->GetSurfaceDesc(&d);
        d.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        d.dwWidth = d.dwHeight = 8;
        d.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_SYSTEMMEMORY;
        IDirectDrawSurface* t[2] = {};
        IDirect3DTexture* tex[2] = {};
        D3DTEXTUREHANDLE h[2] = {};
        for (int i = 0; i < 2; i++) {
            const HRESULT made = x.dd->CreateSurface(&d, &t[i], nullptr);
            if (t[i]) t[i]->QueryInterface(IID_IDirect3DTexture, reinterpret_cast<void**>(&tex[i]));
            if (tex[i]) tex[i]->GetHandle(x.dev, &h[i]);
            else P("    (no texture: 0x%08lx)\n", made);
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = i ? 0x001F : 0x07E0;
            if (t[i]) t[i]->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
        }
        if (h[0] && h[1])
            draw("TEXTURELOAD of 001f into a texture of 07e0, drawn with COPY", [&](Buffer& b) {
                const D3DTEXTURELOAD l = {h[0], h[1]};
                b.Op(D3DOP_TEXTURELOAD, sizeof(l), 1);
                b.Put(&l, sizeof(l));
                b.State(D3DOP_STATERENDER, D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_COPY);
                b.State(D3DOP_STATERENDER, D3DRENDERSTATE_TEXTUREHANDLE, h[0]);
                process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0);
                b.State(D3DOP_STATERENDER, D3DRENDERSTATE_TEXTUREHANDLE, 0);
                b.State(D3DOP_STATERENDER, D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
            });
        for (int i = 0; i < 2; i++) {
            if (tex[i]) tex[i]->Release();
            if (t[i]) t[i]->Release();
        }
    }
    draw("an instruction there is none of (77), then the quad", [&](Buffer& b) {
        process(b, D3DPROCESSVERTICES_TRANSFORM);
        b.Op(77, 4, 1);
        const DWORD zero = 0;
        b.Put(&zero, 4);
        b.Quad(0);
    });
    // Picking: at a pixel inside, at one outside.
    for (const LONG at : {32, 4}) {
        x.Run(8, square, [&](Buffer& b) { process(b, D3DPROCESSVERTICES_TRANSFORM), b.Quad(0); });
        D3DRECT where;
        where.x1 = where.y1 = at, where.x2 = where.y2 = at + 1;
        x.dev->BeginScene();
        const HRESULT hr = x.dev->Pick(x.eb, x.vp, D3DEXECUTE_CLIPPED, &where);
        x.dev->EndScene();
        DWORD count = 0;
        const HRESULT asked = x.dev->GetPickRecords(&count, nullptr);
        P("    Pick at %ld: 0x%08lx, GetPickRecords 0x%08lx, %lu", at, hr, asked, count);
        D3DPICKRECORD records[8];
        memset(records, 0, sizeof(records));
        if (count && count <= 8 && SUCCEEDED(x.dev->GetPickRecords(&count, records)))
            P("; the first: opcode %u, offset %lu, z %g", records[0].bOpcode, records[0].dwOffset, double(records[0].dvZ));
        P("\n");
    }
    P("    Execute outside a scene: ");
    P("0x%08lx; Validate 0x%08lx; Optimize 0x%08lx\n", x.dev->Execute(x.eb, x.vp, D3DEXECUTE_CLIPPED), x.eb->Validate(nullptr, nullptr, nullptr, 0),
      x.eb->Optimize(0));
    D3DMATRIX got = {};
    P("    GetMatrix of a deleted handle: ");
    D3DMATRIXHANDLE gone = 0;
    x.dev->CreateMatrix(&gone);
    x.dev->DeleteMatrix(gone);
    P("0x%08lx; DeleteMatrix again 0x%08lx; CreateMatrix's first contents ", x.dev->GetMatrix(gone, &got), x.dev->DeleteMatrix(gone));
    x.dev->CreateMatrix(&gone);
    x.dev->GetMatrix(gone, &got);
    P("%g %g %g %g\n", double(got._11), double(got._12), double(got._22), double(got._44));
    x.dev->DeleteMatrix(gone);
}

template <class Draw> void EachExecuting(const char* title, const Draw& draw, DWORD bufferSize = 0x4000) {
    P("\n%s (Direct3D 1):\n", title);
    IDirectDraw* dd = nullptr;
    IDirect3D* d3d = nullptr;
    DirectDrawCreate(nullptr, &dd, nullptr);
    if (!dd) return;
    dd->SetCooperativeLevel(nullptr, DDSCL_NORMAL);
    dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    for (const DeviceKind& k : kOldDevices) {
        Executing x;
        x.dd = dd, x.d3d = d3d, x.bufferSize = bufferSize;
        if (d3d && SUCCEEDED(x.Create(k))) draw(x);
    }
    if (d3d) d3d->Release();
    dd->Release();
}

}  // namespace

void ExecuteCodes(IDirectDraw7*) {
    EachExecuting("Execute buffers: points, lines, triangles' flags", Shapes);
    EachExecuting("Execute buffers: vertices, matrices, status, branches, picking", Codes);
}
// More vertices than Direct3D 1's buffer of 4096: does what lies past it draw, or end the process?
void ExecuteMany(IDirectDraw7*) {
    const auto quads = [](Executing& x) {
        for (const DWORD count : {4096ul, 4100ul, 8000ul}) {
            P("    %lu vertices, the quad made of the last 4: ", count);
            const auto vertices = [&](Buffer& b) {
                for (DWORD i = 0; i < count; i++) {
                    const DWORD at = i - (count - 4);
                    const D3DTLVERTEX v = i + 4 >= count ? Corner(at & 1 ? 16.0f : 0.0f, at & 2 ? 16.0f : 0.0f) : Corner(0, 0);
                    b.Put(&v, sizeof(v));
                }
            };
            const HRESULT hr = x.Run(count, vertices, [&](Buffer& b) {
                Copy(b, count);
                b.Quad(WORD(count - 4));
            });
            if (x.Read()) P("0x%08lx, %lx\n", hr, g_picture.At(8, 8));
        }
    };
    EachExecuting("Execute buffers of many vertices", quads, 0x60000);
}
// The light states' fog on Direct3D 1's lit and unlit vertices, at z 0.5 from 0 to 1.
void ExecuteFog(IDirectDraw7*) {
    EachExecuting("Execute buffers: fog by the light states", [](Executing& x) {
        static const char* const kModes[] = {"NONE", "EXP", "EXP2", "LINEAR"};
        for (const bool lit : {false, true}) {
            P("    %s, FOGMODE", lit ? "a D3DVERTEX (material 0.5 0.75 1, ambient 808080)" : "a D3DLVERTEX of 4080c0");
            for (DWORD mode = D3DFOG_NONE; mode <= D3DFOG_LINEAR; mode++) {
                const HRESULT hr = x.Run(4, [&](Buffer& b) {
                    for (int i = 0; i < 4; i++) {
                        D3DVERTEX v;
                        D3DLVERTEX l;
                        memset(&v, 0, sizeof(v)), memset(&l, 0, sizeof(l));
                        v.x = l.x = i & 1 ? 0.5f : -0.5f, v.y = l.y = i & 2 ? -0.5f : 0.5f, v.z = l.z = 0.5f, v.nz = -1.0f, l.color = 0xFF4080C0;
                        if (lit) b.Put(&v, sizeof(v));
                        else b.Put(&l, sizeof(l));
                    }
                }, [&](Buffer& b) {
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_MATERIAL, x.hmat);
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_AMBIENT, 0x808080);
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_FOGMODE, mode);
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_FOGSTART, Bits(0));
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_FOGEND, Bits(1));
                    b.State(D3DOP_STATELIGHT, D3DLIGHTSTATE_FOGDENSITY, Bits(1));
                    b.State(D3DOP_STATERENDER, D3DRENDERSTATE_FOGENABLE, TRUE);
                    b.State(D3DOP_STATERENDER, D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
                    b.Op(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
                    b.Vertices(lit ? D3DPROCESSVERTICES_TRANSFORMLIGHT : D3DPROCESSVERTICES_TRANSFORM, 0, 4);
                    b.Quad(0);
                });
                P(" %s", kModes[mode]);
                if (hr) P(" (0x%08lx)", hr);
                if (x.Read()) P(" %06lx", g_picture.At(32, 32) & 0xFFFFFF);
            }
            P("\n");
        }
    });
}
