// ddtest: Direct3D on DirectDraw surfaces (execute buffers, targets, drawn primaries).
#include "ddtest.h"

// Lifetimes of complex surfaces, as in ddraw: each member counts its own
// references, and releasing the root destroys the structure. A member the game
// still references stays usable on its own until released.
// Direct3D 1 execute buffers: Pick (the triangle under a point, its offset and depth) and
// D3DOP_SPAN (drawn on XP's driver path).
int RunExecute() {
    IDirectDraw* dd = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    sd.ddpfPixelFormat.dwSize = sizeof(sd.ddpfPixelFormat);
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
    sd.ddpfPixelFormat.dwRGBBitCount = 32;
    sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
    sd.ddpfPixelFormat.dwBBitMask = 0xFF;
    IDirectDrawSurface* rt = nullptr;
    IDirect3D* d3d = nullptr;
    IDirect3DDevice* dev = nullptr;
    IDirect3DViewport* vp = nullptr;
    IDirect3DExecuteBuffer* eb = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = rt->QueryInterface(IID_IDirect3DHALDevice, reinterpret_cast<void**>(&dev));
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    D3DVIEWPORT vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvScaleX = vd.dvScaleY = 32.0f;
    vd.dvMaxX = vd.dvMaxY = 1.0f;
    vd.dvMaxZ = 1.0f;
    if (SUCCEEDED(hr)) hr = vp->SetViewport(&vd);
    D3DEXECUTEBUFFERDESC ed = {};
    ed.dwSize = sizeof(ed);
    ed.dwFlags = D3DDEB_BUFSIZE;
    ed.dwBufferSize = 1024;
    if (SUCCEEDED(hr)) hr = dev->CreateExecuteBuffer(&ed, &eb, nullptr);
    CHECK(SUCCEEDED(hr), "Direct3D 1 device, viewport and execute buffer (0x%08lx)", hr);
    if (FAILED(hr)) {
        if (eb) eb->Release();
        if (vp) vp->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (rt) rt->Release();
        dd->Release();
        DestroyWindow(hwnd);
        return 1;
    }
    // Three pretransformed vertices (a triangle in the top-left half, z 0.5) and two for a span.
    ed.dwSize = sizeof(ed);
    eb->Lock(&ed);
    auto* base = static_cast<BYTE*>(ed.lpData);
    auto* v = reinterpret_cast<D3DTLVERTEX*>(base);
    const D3DTLVERTEX tv[5] = {{{10}, {10}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}},
                               {{50}, {10}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}},
                               {{10}, {50}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}},
                               {{60}, {60}, {0.5f}, {1}, {0xFF00FF00}, {0}, {0}, {0}},
                               {{61}, {60}, {0.5f}, {1}, {0xFF00FF00}, {0}, {0}, {0}}};
    memcpy(v, tv, sizeof(tv));
    BYTE* p = base + sizeof(tv);
    const DWORD instrStart = DWORD(p - base);
    auto ins = [&](BYTE op, BYTE size, WORD count) {
        D3DINSTRUCTION i = {op, size, count};
        memcpy(p, &i, sizeof(i));
        p += sizeof(i);
    };
    ins(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
    D3DPROCESSVERTICES pv = {D3DPROCESSVERTICES_COPY, 0, 0, 5};
    memcpy(p, &pv, sizeof(pv));
    p += sizeof(pv);
    ins(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 1);
    const DWORD triOffset = DWORD(p - base) - instrStart;
    D3DTRIANGLE t = {};
    t.v1 = 0, t.v2 = 1, t.v3 = 2;
    t.wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
    memcpy(p, &t, sizeof(t));
    p += sizeof(t);
    ins(D3DOP_SPAN, sizeof(D3DSPAN), 1);
    D3DSPAN sp = {2, 3};
    memcpy(p, &sp, sizeof(sp));
    p += sizeof(sp);
    ins(D3DOP_EXIT, 0, 0);
    eb->Unlock();
    D3DEXECUTEDATA xd = {};
    xd.dwSize = sizeof(xd);
    xd.dwVertexCount = 5;
    xd.dwInstructionOffset = instrStart;
    xd.dwInstructionLength = DWORD(p - base) - instrStart;
    eb->SetExecuteData(&xd);

    D3DRECT in = {20, 20, 21, 21}, out = {55, 55, 56, 56};
    hr = dev->Pick(eb, vp, 0, &in);
    DWORD n = 0;
    dev->GetPickRecords(&n, nullptr);
    D3DPICKRECORD rec[4] = {};
    DWORD room = 4;
    if (n) dev->GetPickRecords(&room, rec);
    CHECK(SUCCEEDED(hr) && n == 1 && rec[0].bOpcode == D3DOP_TRIANGLE && rec[0].dwOffset == triOffset &&
              rec[0].dvZ > 0.49f && rec[0].dvZ < 0.51f,
          "Pick inside a triangle: %lu record(s), opcode %u, offset %lu (expected %lu), z %.3f", n, rec[0].bOpcode,
          rec[0].dwOffset, triOffset, rec[0].dvZ);
    dev->Pick(eb, vp, 0, &out);
    n = 9;
    dev->GetPickRecords(&n, nullptr);
    CHECK(n == 0, "Pick outside it: %lu records", n);

    // A triangle the clip volume cuts (a vertex far left): picked in its visible part. Lit
    // vertices transformed by the default (identity) matrices; the viewport maps -1..1 to 0..64.
    {
        IDirect3DExecuteBuffer* eb2 = nullptr;
        D3DEXECUTEBUFFERDESC ed2 = {};
        ed2.dwSize = sizeof(ed2);
        ed2.dwFlags = D3DDEB_BUFSIZE;
        ed2.dwBufferSize = 512;
        if (SUCCEEDED(dev->CreateExecuteBuffer(&ed2, &eb2, nullptr)) && SUCCEEDED(eb2->Lock(&ed2))) {
            BYTE* b2 = static_cast<BYTE*>(ed2.lpData);
            const D3DLVERTEX lv[3] = {{{-3.0f}, {1.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}},
                                      {{1.0f}, {1.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}},
                                      {{1.0f}, {-1.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}}};
            memcpy(b2, lv, sizeof(lv));
            p = b2 + sizeof(lv);
            const DWORD start2 = DWORD(p - b2);
            ins(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            D3DPROCESSVERTICES pv2 = {D3DPROCESSVERTICES_TRANSFORM, 0, 0, 3};
            memcpy(p, &pv2, sizeof(pv2));
            p += sizeof(pv2);
            ins(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 1);
            D3DTRIANGLE t2 = {};
            t2.v1 = 0, t2.v2 = 1, t2.v3 = 2;
            t2.wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
            memcpy(p, &t2, sizeof(t2));
            p += sizeof(t2);
            ins(D3DOP_EXIT, 0, 0);
            eb2->Unlock();
            D3DEXECUTEDATA xd2 = {};
            xd2.dwSize = sizeof(xd2);
            xd2.dwVertexCount = 3;
            xd2.dwInstructionOffset = start2;
            xd2.dwInstructionLength = DWORD(p - b2) - start2;
            eb2->SetExecuteData(&xd2);
            D3DRECT visible = {48, 16, 49, 17}, beyond = {8, 40, 9, 41};
            dev->Pick(eb2, vp, 0, &visible);
            n = 0;
            dev->GetPickRecords(&n, nullptr);
            room = 4;
            if (n) dev->GetPickRecords(&room, rec);
            const DWORD n2 = n;
            dev->Pick(eb2, vp, 0, &beyond);
            n = 9;
            dev->GetPickRecords(&n, nullptr);
            CHECK(n2 == 1 && rec[0].dvZ > 0.4f && rec[0].dvZ < 0.6f && n == 0,
                  "Pick a triangle the clipper cuts: %lu record(s) in its visible part (z %.3f), %lu outside it", n2,
                  rec[0].dvZ, n);
        }
        if (eb2) eb2->Release();
    }

    // The span is drawn on XP's driver path: executed unclipped, or (as here) clipped after a
    // PROCESSVERTICES COPY. (Clipped otherwise it's skipped.)
    auto pixel = [&](int x, int y) {
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        DWORD c = 0;
        if (SUCCEEDED(rt->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
            c = reinterpret_cast<const DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        return c;
    };
    DDBLTFX fx = {};
    fx.dwSize = sizeof(fx);
    rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    dev->BeginScene();
    dev->Execute(eb, vp, D3DEXECUTE_CLIPPED);
    dev->EndScene();
    const DWORD clippedSpan = pixel(60, 60), tri = pixel(20, 20);
    rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
    dev->BeginScene();
    dev->Execute(eb, vp, D3DEXECUTE_UNCLIPPED);
    dev->EndScene();
    const DWORD unclippedSpan = pixel(60, 60);
    CHECK(tri == 0xFFFFFF && clippedSpan == 0x00FF00 && unclippedSpan == 0x00FF00,
          "D3DOP_SPAN after a COPY: clipped 0x%06lx, unclipped 0x%06lx (both drawn), triangle 0x%06lx", clippedSpan,
          unclippedSpan, tri);

    // The extents of a clipped execute grow by the part of a triangle that is drawn, where
    // the clip volume cuts it: a quad over the whole viewport whose corners are all off it
    // reports the whole viewport. Retained Mode clears and redraws the squares the extents
    // touch (Biko's black squares). A quad wholly off to the left still reports nothing.
    {
        IDirect3DExecuteBuffer* eb3 = nullptr;
        D3DEXECUTEBUFFERDESC ed3 = {};
        ed3.dwSize = sizeof(ed3);
        ed3.dwFlags = D3DDEB_BUFSIZE;
        ed3.dwBufferSize = 512;
        D3DRECT whole = {}, left = {};
        bool ran = false;
        for (int pass = 0; pass < 2; pass++) {
            if (eb3) eb3->Release();
            eb3 = nullptr;
            if (FAILED(dev->CreateExecuteBuffer(&ed3, &eb3, nullptr)) || FAILED(eb3->Lock(&ed3))) break;
            BYTE* b3 = static_cast<BYTE*>(ed3.lpData);
            // Pass 0: corners at -3..3 (the viewport is -1..1). Pass 1: x from -9 to -3.
            const float x0 = pass ? -9.0f : -3.0f, x1 = pass ? -3.0f : 3.0f;
            const D3DLVERTEX qv[4] = {{{x0}, {3.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}},
                                      {{x1}, {3.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}},
                                      {{x0}, {-3.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}},
                                      {{x1}, {-3.0f}, {0.5f}, 0, {0xFFFFFFFF}, {0}, {0}, {0}}};
            memcpy(b3, qv, sizeof(qv));
            p = b3 + sizeof(qv);
            const DWORD start3 = DWORD(p - b3);
            ins(D3DOP_SETSTATUS, sizeof(D3DSTATUS), 1);
            D3DSTATUS st = {};
            st.dwFlags = D3DSETSTATUS_ALL;
            st.dwStatus = 0x01FFF000;
            st.drExtent = {2048, 2048, 0, 0};  // (empty, as Retained Mode resets it)
            memcpy(p, &st, sizeof(st));
            p += sizeof(st);
            ins(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            D3DPROCESSVERTICES pv3 = {D3DPROCESSVERTICES_TRANSFORM | D3DPROCESSVERTICES_UPDATEEXTENTS, 0, 0, 4};
            memcpy(p, &pv3, sizeof(pv3));
            p += sizeof(pv3);
            ins(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 2);
            D3DTRIANGLE q[2] = {};
            q[0].v1 = 0, q[0].v2 = 1, q[0].v3 = 2, q[0].wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
            q[1].v1 = 2, q[1].v2 = 1, q[1].v3 = 3, q[1].wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
            memcpy(p, q, sizeof(q));
            p += sizeof(q);
            ins(D3DOP_EXIT, 0, 0);
            eb3->Unlock();
            D3DEXECUTEDATA xd3 = {};
            xd3.dwSize = sizeof(xd3);
            xd3.dwVertexCount = 4;
            xd3.dwInstructionOffset = start3;
            xd3.dwInstructionLength = DWORD(p - b3) - start3;
            eb3->SetExecuteData(&xd3);
            dev->BeginScene();
            const HRESULT xr = dev->Execute(eb3, vp, D3DEXECUTE_CLIPPED);
            dev->EndScene();
            D3DEXECUTEDATA got = {};
            got.dwSize = sizeof(got);
            eb3->GetExecuteData(&got);
            (pass ? left : whole) = got.dsStatus.drExtent;
            ran = SUCCEEDED(xr);
        }
        if (eb3) eb3->Release();
        CHECK(ran && whole.x1 == 0 && whole.y1 == 0 && whole.x2 == 64 && whole.y2 == 64 && left.x2 - left.x1 <= 1,
              "a clipped execute's extents count the drawn part of a triangle the viewport cuts: the quad over the "
              "viewport %ld,%ld-%ld,%ld (0,0-64,64), the one off it %ld,%ld-%ld,%ld (none)",
              whole.x1, whole.y1, whole.x2, whole.y2, left.x1, left.y1, left.x2, left.y2);
    }

    // A frame as Direct3D Retained Mode builds one: matrices by handle, a material and a light,
    // and one execute buffer that sets the transforms, the light state and render states, lights
    // a quad (TRANSFORMLIGHT), changes the world matrix behind its handle (MATRIXMULTIPLY), then
    // transforms lit vertices with it, branching over a quad on the status it has just set.
    {
        D3DMATRIX ident = {};
        ident._11 = ident._22 = ident._33 = ident._44 = 1.0f;
        D3DMATRIX move = ident;
        move._41 = 1.0f;  // one unit to the right
        D3DMATRIXHANDLE hWorld = 0, hView = 0, hProj = 0, hMove = 0;
        dev->CreateMatrix(&hWorld);
        dev->CreateMatrix(&hView);
        dev->CreateMatrix(&hProj);
        dev->CreateMatrix(&hMove);
        dev->SetMatrix(hWorld, &ident);
        dev->SetMatrix(hView, &ident);
        dev->SetMatrix(hProj, &ident);
        dev->SetMatrix(hMove, &move);
        IDirect3DMaterial* mat = nullptr;
        IDirect3DLight* light = nullptr;
        D3DMATERIALHANDLE hMat = 0;
        d3d->CreateMaterial(&mat, nullptr);
        d3d->CreateLight(&light, nullptr);
        D3DMATERIAL md = {};
        md.dwSize = sizeof(md);
        md.diffuse.g = md.diffuse.a = 1.0f;
        md.dwRampSize = 1;
        D3DLIGHT ld = {};
        ld.dwSize = sizeof(ld);
        ld.dltType = D3DLIGHT_DIRECTIONAL;
        ld.dcvColor.r = ld.dcvColor.g = ld.dcvColor.b = ld.dcvColor.a = 1.0f;
        ld.dvDirection.z = 1.0f;
        IDirect3DExecuteBuffer* eb4 = nullptr;
        D3DEXECUTEBUFFERDESC ed4 = {};
        ed4.dwSize = sizeof(ed4);
        ed4.dwFlags = D3DDEB_BUFSIZE;
        ed4.dwBufferSize = 2048;
        DWORD seen[4] = {0xBAD, 0xBAD, 0xBAD, 0xBAD};
        HRESULT xr = E_FAIL;
        if (mat && light && SUCCEEDED(mat->SetMaterial(&md)) && SUCCEEDED(mat->GetHandle(dev, &hMat)) &&
            SUCCEEDED(light->SetLight(&ld)) && SUCCEEDED(vp->AddLight(light)) &&
            SUCCEEDED(dev->CreateExecuteBuffer(&ed4, &eb4, nullptr)) && SUCCEEDED(eb4->Lock(&ed4))) {
            BYTE* b4 = static_cast<BYTE*>(ed4.lpData);
            // 0-3: unlit vertices facing the light, the left of the view. 4-15: lit ones, placed one
            // unit to the left of where the moved world matrix shows them: a blue quad (top
            // right), a white one over the whole view (branched over), a yellow one (bottom right).
            const D3DVERTEX uv[4] = {{{-1.0f}, {1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                                     {{-0.25f}, {1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                                     {{-1.0f}, {-1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}},
                                     {{-0.25f}, {-1.0f}, {0.5f}, {0}, {0}, {-1.0f}, {0}, {0}}};
            auto lit = [](float x, float y, DWORD c) { return D3DLVERTEX{{x}, {y}, {0.5f}, 0, {c}, {0}, {0}, {0}}; };
            const D3DLVERTEX lv[12] = {lit(-0.75f, 1, 0xFF0000FF), lit(-0.25f, 1, 0xFF0000FF), lit(-0.75f, 0, 0xFF0000FF),
                                       lit(-0.25f, 0, 0xFF0000FF), lit(-2, 1, 0xFFFFFFFF), lit(0, 1, 0xFFFFFFFF),
                                       lit(-2, -1, 0xFFFFFFFF), lit(0, -1, 0xFFFFFFFF), lit(-0.75f, -0.5f, 0xFFFFFF00),
                                       lit(-0.25f, -0.5f, 0xFFFFFF00), lit(-0.75f, -1, 0xFFFFFF00), lit(-0.25f, -1, 0xFFFFFF00)};
            memcpy(b4, uv, sizeof(uv));
            memcpy(b4 + sizeof(uv), lv, sizeof(lv));
            p = b4 + sizeof(uv) + sizeof(lv);
            const DWORD start4 = DWORD(p - b4);
            auto put = [&](const void* rec, size_t n) {
                memcpy(p, rec, n);
                p += n;
            };
            auto state = [&](DWORD type, DWORD arg) {
                D3DSTATE st = {};
                st.drstRenderStateType = D3DRENDERSTATETYPE(type);
                st.dwArg[0] = arg;
                put(&st, sizeof(st));
            };
            auto quadAt = [&](WORD first) {
                ins(D3DOP_TRIANGLE, sizeof(D3DTRIANGLE), 2);
                D3DTRIANGLE q[2] = {};
                q[0].v1 = first, q[0].v2 = WORD(first + 1), q[0].v3 = WORD(first + 2), q[0].wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
                q[1].v1 = WORD(first + 2), q[1].v2 = WORD(first + 1), q[1].v3 = WORD(first + 3), q[1].wFlags = D3DTRIFLAG_EDGEENABLETRIANGLE;
                put(q, sizeof(q));
            };
            ins(D3DOP_STATETRANSFORM, sizeof(D3DSTATE), 3);
            state(D3DTRANSFORMSTATE_WORLD, hWorld);
            state(D3DTRANSFORMSTATE_VIEW, hView);
            state(D3DTRANSFORMSTATE_PROJECTION, hProj);
            ins(D3DOP_STATELIGHT, sizeof(D3DSTATE), 2);
            state(D3DLIGHTSTATE_MATERIAL, hMat);
            state(D3DLIGHTSTATE_AMBIENT, 0);
            ins(D3DOP_STATERENDER, sizeof(D3DSTATE), 3);
            state(D3DRENDERSTATE_ZENABLE, FALSE);
            state(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            state(D3DRENDERSTATE_SHADEMODE, D3DSHADE_GOURAUD);
            ins(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            const D3DPROCESSVERTICES pvLight = {D3DPROCESSVERTICES_TRANSFORMLIGHT, 0, 0, 4, 0};
            put(&pvLight, sizeof(pvLight));
            quadAt(0);
            ins(D3DOP_MATRIXMULTIPLY, sizeof(D3DMATRIXMULTIPLY), 1);
            const D3DMATRIXMULTIPLY mm = {hWorld, hWorld, hMove};
            put(&mm, sizeof(mm));
            ins(D3DOP_PROCESSVERTICES, sizeof(D3DPROCESSVERTICES), 1);
            const D3DPROCESSVERTICES pvMoved = {D3DPROCESSVERTICES_TRANSFORM, 4, 4, 12, 0};
            put(&pvMoved, sizeof(pvMoved));
            quadAt(4);
            ins(D3DOP_SETSTATUS, sizeof(D3DSTATUS), 1);
            D3DSTATUS st = {};
            st.dwFlags = D3DSETSTATUS_STATUS;
            st.dwStatus = D3DSTATUS_CLIPUNIONLEFT;
            put(&st, sizeof(st));
            // The status isn't 0: a branch on its being 0 isn't taken; the same one negated is,
            // over the white quad.
            const DWORD quadBytes = sizeof(D3DINSTRUCTION) + 2 * sizeof(D3DTRIANGLE);
            ins(D3DOP_BRANCHFORWARD, sizeof(D3DBRANCH), 1);
            const D3DBRANCH stay = {0xFFFFFFFF, 0, FALSE, 2 * (sizeof(D3DINSTRUCTION) + sizeof(D3DBRANCH)) + 2 * quadBytes};
            put(&stay, sizeof(stay));
            ins(D3DOP_BRANCHFORWARD, sizeof(D3DBRANCH), 1);
            const D3DBRANCH skip = {0xFFFFFFFF, 0, TRUE, sizeof(D3DINSTRUCTION) + sizeof(D3DBRANCH) + quadBytes};
            put(&skip, sizeof(skip));
            quadAt(8);
            quadAt(12);
            ins(D3DOP_EXIT, 0, 0);
            eb4->Unlock();
            D3DEXECUTEDATA xd4 = {};
            xd4.dwSize = sizeof(xd4);
            xd4.dwVertexCount = 16;
            xd4.dwInstructionOffset = start4;
            xd4.dwInstructionLength = DWORD(p - b4) - start4;
            eb4->SetExecuteData(&xd4);
            DDBLTFX black = {};
            black.dwSize = sizeof(black);
            rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &black);
            dev->BeginScene();
            xr = dev->Execute(eb4, vp, D3DEXECUTE_CLIPPED);
            dev->EndScene();
            DDSURFACEDESC ld4 = {};
            ld4.dwSize = sizeof(ld4);
            if (SUCCEEDED(rt->Lock(nullptr, &ld4, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                static const int kAt[4][2] = {{10, 32}, {48, 16}, {48, 56}, {32, 40}};
                for (int k = 0; k < 4; k++)
                    seen[k] = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(ld4.lpSurface) + kAt[k][1] * ld4.lPitch)[kAt[k][0]] & 0xFFFFFF;
                rt->Unlock(nullptr);
            }
        }
        CHECK(SUCCEEDED(xr) && seen[0] == 0x00FF00 && seen[1] == 0x0000FF && seen[2] == 0xFFFF00 && seen[3] == 0,
              "a Retained Mode frame's execute buffer (0x%08lx): the lit quad 0x%06lx (green), the one after the world "
              "matrix moved 0x%06lx (blue), the one after the branches 0x%06lx (yellow), the one branched over 0x%06lx (none)",
              xr, seen[0], seen[1], seen[2], seen[3]);
        if (eb4) eb4->Release();
        if (light) {
            vp->DeleteLight(light);
            light->Release();
        }
        if (mat) mat->Release();
        for (D3DMATRIXHANDLE h : {hWorld, hView, hProj, hMove})
            if (h) dev->DeleteMatrix(h);
    }

    eb->Release();
    vp->Release();
    dev->Release();
    d3d->Release();
    rt->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// A Direct3D 2 device whose render target was set to a Z buffer (refused, but the device has
// switched to it, without a reference) and the Z buffer released: state changes after that,
// and drawing again once it has a target.
int RunTargetGone() {
    IDirectDraw* dd = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    sd.dwWidth = sd.dwHeight = 64;
    sd.ddpfPixelFormat.dwSize = sizeof(sd.ddpfPixelFormat);
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
    sd.ddpfPixelFormat.dwRGBBitCount = 32;
    sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
    sd.ddpfPixelFormat.dwBBitMask = 0xFF;
    DDSURFACEDESC zd = {};
    zd.dwSize = sizeof(zd);
    zd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_ZBUFFERBITDEPTH;
    zd.ddsCaps.dwCaps = DDSCAPS_ZBUFFER | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
    zd.dwWidth = zd.dwHeight = 64;
    zd.dwZBufferBitDepth = 16;
    IDirectDrawSurface *rt = nullptr, *zs = nullptr;
    IDirect3D2* d3d = nullptr;
    IDirect3DDevice2* dev = nullptr;
    IDirect3DViewport2* vp = nullptr;
    HRESULT hr = dd->CreateSurface(&sd, &rt, nullptr);
    if (SUCCEEDED(hr)) hr = dd->CreateSurface(&zd, &zs, nullptr);
    if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
    if (SUCCEEDED(hr)) hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
    if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
    if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
    D3DVIEWPORT2 vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwWidth = vd.dwHeight = 64;
    vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
    vd.dvMaxZ = 1.0f;
    if (SUCCEEDED(hr)) hr = vp->SetViewport2(&vd);
    if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
    CHECK(SUCCEEDED(hr), "Direct3D 2 device, viewport and a Z buffer surface (0x%08lx)", hr);
    if (SUCCEEDED(hr)) {
        const HRESULT toZ = dev->SetRenderTarget(zs, 0);
        IDirectDrawSurface* now = nullptr;
        dev->GetRenderTarget(&now);
        const bool switched = now == zs;
        if (now) now->Release();
        const ULONG left = zs->Release();
        zs = nullptr;
        // (The texture stages are worked out again from these: with no target to look at.)
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATEALPHA);
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREHANDLE, 0);
        dev->SetRenderState(D3DRENDERSTATE_ALPHABLENDENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_TEXTUREMAPBLEND, D3DTBLEND_MODULATE);
        const HRESULT back = dev->SetRenderTarget(rt, 0);
        D3DTLVERTEX tri[3] = {{{4}, {4}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}},
                              {{60}, {4}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}},
                              {{4}, {60}, {0.5f}, {1}, {0xFFFFFFFF}, {0}, {0}, {0}}};
        dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
        dev->BeginScene();
        dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, tri, 3, 0);
        dev->EndScene();
        DWORD px = 0xBAD;
        DDSURFACEDESC l = {};
        l.dwSize = sizeof(l);
        if (SUCCEEDED(rt->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            px = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + 16 * l.lPitch)[16] & 0xFFFFFF;
            rt->Unlock(nullptr);
        }
        CHECK(toZ == DDERR_INVALIDPIXELFORMAT && switched && left == 0 && SUCCEEDED(back) && px == 0xFFFFFF,
              "SetRenderTarget to a Z buffer (0x%08lx, the device's target now: %d), the Z buffer released (%lu left), "
              "state changes, then the first target again (0x%08lx): a triangle drawn 0x%06lx (white)",
              toZ, switched, left, back, px);
    }
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (d3d) d3d->Release();
    if (zs) zs->Release();
    if (rt) rt->Release();
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}

// An 8-bit palettized texture Direct3D drew into (a Direct3D 3 RGB device's target: a
// gradient, and the colour of two entries, 10 and 200), then drawn texel for pixel onto a
// 32-bit target: each texel its palette entry's colour, the entry a lock of the texture then
// shows, every time it is drawn (dd2d9 makes the first copy on the GPU, the next from what the
// lock read back). Then colour-keyed, entry 10 the key: the background where that entry is.
// Render targets larger than 2048 either way. XP's Direct3D refuses a device on one (DDERR_INVALIDOBJECT) and a
// device's change to one; dd2d9 takes them, deliberately (Need for Speed III at 2560x1440 stopped at the refusal):
// devices of Direct3D 2 and 7 on a 2560x1440 target, drawn at its far corner, and a small device's target changed
// to it. Their extents start empty at the target's size where that is above XP's 2048.
int RunLargeTarget() {
    const DWORD kW = 2560, kH = 1440;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    auto pixel = [](void* bits, LONG pitch, DWORD x, DWORD y) {
        return reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(bits) + y * pitch)[x] & 0xFFFFFF;
    };
    D3DTLVERTEX tri[3] = {};
    const float at[3][2] = {{2400.0f, 1300.0f}, {2556.0f, 1300.0f}, {2556.0f, 1436.0f}};
    for (int i = 0; i < 3; i++) {
        tri[i].sx = at[i][0], tri[i].sy = at[i][1], tri[i].sz = 0.5f, tri[i].rhw = 1.0f;
        tri[i].color = 0xFF00FF00;
    }
    {  // Direct3D 2
        IDirectDraw* dd = nullptr;
        if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return 1;
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        sd.dwWidth = kW, sd.dwHeight = kH;
        sd.ddpfPixelFormat.dwSize = sizeof(sd.ddpfPixelFormat);
        sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
        sd.ddpfPixelFormat.dwRGBBitCount = 32;
        sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
        sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
        sd.ddpfPixelFormat.dwBBitMask = 0xFF;
        IDirectDrawSurface *rt = nullptr, *small = nullptr;
        IDirect3D2* d3d = nullptr;
        IDirect3DDevice2 *dev = nullptr, *dev2 = nullptr;
        IDirect3DViewport2* vp = nullptr;
        HRESULT made = dd->CreateSurface(&sd, &rt, nullptr);
        sd.dwWidth = sd.dwHeight = 64;
        if (SUCCEEDED(made)) made = dd->CreateSurface(&sd, &small, nullptr);
        if (SUCCEEDED(made)) made = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
        CHECK(SUCCEEDED(made), "a %lux%lu and a 64x64 render target, and Direct3D 2 (0x%08lx)", kW, kH, made);
        if (SUCCEEDED(made)) {
            const HRESULT hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
            D3DCLIPSTATUS cs = {};
            cs.dwFlags = D3DCLIPSTATUS_EXTENTS2;
            if (dev) dev->GetClipStatus(&cs);
            CHECK(hr == D3D_OK && cs.minx == float(kW) && cs.miny == 2048.0f && cs.maxx == 0.0f && cs.maxy == 0.0f,
                  "a Direct3D 2 device on a %lux%lu target: 0x%08lx (dd2d9's own: XP DDERR_INVALIDOBJECT), its extents "
                  "%g,%g-%g,%g (empty: from %lu,2048 to 0,0)",
                  kW, kH, hr, cs.minx, cs.miny, cs.maxx, cs.maxy, kW);
        }
        if (dev) {
            HRESULT hr = d3d->CreateViewport(&vp, nullptr);
            if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
            D3DVIEWPORT2 vd = {};
            vd.dwSize = sizeof(vd);
            vd.dwWidth = kW, vd.dwHeight = kH;
            vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
            vd.dvMaxZ = 1.0f;
            if (SUCCEEDED(hr)) hr = vp->SetViewport2(&vd);
            if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
            D3DRECT all = {};
            all.x2 = LONG(kW), all.y2 = LONG(kH);
            D3DMATERIAL m = {};
            m.dwSize = sizeof(m);
            IDirect3DMaterial2* mat = nullptr;
            D3DMATERIALHANDLE hm = 0;
            if (SUCCEEDED(hr)) hr = d3d->CreateMaterial(&mat, nullptr);
            if (SUCCEEDED(hr)) hr = mat->SetMaterial(&m);
            if (SUCCEEDED(hr)) hr = mat->GetHandle(dev, &hm);
            if (SUCCEEDED(hr)) hr = vp->SetBackground(hm);
            if (SUCCEEDED(hr)) hr = vp->Clear(1, &all, D3DCLEAR_TARGET);
            dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            if (SUCCEEDED(hr)) hr = dev->BeginScene();
            if (SUCCEEDED(hr)) hr = dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, tri, 3, 0);
            if (SUCCEEDED(hr)) hr = dev->EndScene();
            DWORD in = 1, out = 1;
            DDSURFACEDESC ld = {};
            ld.dwSize = sizeof(ld);
            if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                in = pixel(ld.lpSurface, ld.lPitch, 2540, 1320);
                out = pixel(ld.lpSurface, ld.lPitch, 2420, 1420);
                rt->Unlock(nullptr);
            }
            CHECK(SUCCEEDED(hr) && in == 0x00FF00 && out == 0,
                  "a triangle at the far corner of the %lux%lu target (0x%08lx): 0x%06lx inside it (green), 0x%06lx "
                  "beside it (the black cleared to)",
                  kW, kH, hr, in, out);
            if (mat) mat->Release();
            // A small device's target changed to the large one.
            HRESULT toLarge = E_FAIL;
            IDirectDrawSurface* now = nullptr;
            if (SUCCEEDED(d3d->CreateDevice(IID_IDirect3DHALDevice, small, &dev2))) {
                toLarge = dev2->SetRenderTarget(rt, 0);
                dev2->GetRenderTarget(&now);
            }
            CHECK(toLarge == D3D_OK && now == rt,
                  "a 64x64 device's SetRenderTarget to the %lux%lu target: 0x%08lx (dd2d9's own: XP "
                  "DDERR_INVALIDPARAMS), its target now the large one: %d",
                  kW, kH, toLarge, now == rt);
            if (now) now->Release();
        }
        if (dev2) dev2->Release();
        if (vp) vp->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (small) small->Release();
        if (rt) rt->Release();
        dd->Release();
    }
    {  // As the game: the mode set, a device on the back buffer of the primary's flip chain, a frame drawn and shown
        IDirectDraw* dd = nullptr;
        if (FAILED(DirectDrawCreate(nullptr, &dd, nullptr))) return 1;
        dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
        const HRESULT mode = dd->SetDisplayMode(kW, kH, 16);
        DDSURFACEDESC sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
        sd.ddsCaps.dwCaps =
            DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        sd.dwBackBufferCount = 1;
        IDirectDrawSurface *primary = nullptr, *back = nullptr;
        IDirect3D2* d3d = nullptr;
        IDirect3DDevice2* dev = nullptr;
        IDirect3DViewport2* vp = nullptr;
        HRESULT hr = mode;
        if (SUCCEEDED(hr)) hr = dd->CreateSurface(&sd, &primary, nullptr);
        DDSCAPS bc = {DDSCAPS_BACKBUFFER};
        if (SUCCEEDED(hr)) hr = primary->GetAttachedSurface(&bc, &back);
        if (SUCCEEDED(hr)) hr = dd->QueryInterface(IID_IDirect3D2, reinterpret_cast<void**>(&d3d));
        const HRESULT made = SUCCEEDED(hr) ? d3d->CreateDevice(IID_IDirect3DHALDevice, back, &dev) : hr;
        hr = made;
        if (SUCCEEDED(hr)) hr = d3d->CreateViewport(&vp, nullptr);
        if (SUCCEEDED(hr)) hr = dev->AddViewport(vp);
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = kW, vd.dwHeight = kH;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
        vd.dvMaxZ = 1.0f;
        if (SUCCEEDED(hr)) hr = vp->SetViewport2(&vd);
        if (SUCCEEDED(hr)) hr = dev->SetCurrentViewport(vp);
        if (dev) {
            dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
        }
        if (SUCCEEDED(hr)) hr = dev->BeginScene();
        if (SUCCEEDED(hr)) hr = dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DVT_TLVERTEX, tri, 3, 0);
        if (SUCCEEDED(hr)) hr = dev->EndScene();
        DWORD in = 1;
        DDSURFACEDESC ld = {};
        ld.dwSize = sizeof(ld);
        if (SUCCEEDED(hr) && SUCCEEDED(back->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
            in = reinterpret_cast<const WORD*>(static_cast<const BYTE*>(ld.lpSurface) + 1320 * ld.lPitch)[2540];
            back->Unlock(nullptr);
        }
        const HRESULT flip = SUCCEEDED(hr) ? primary->Flip(nullptr, DDFLIP_WAIT) : hr;
        CHECK(made == D3D_OK && SUCCEEDED(hr) && in == 0x07E0 && flip == DD_OK,
              "%lux%lu in 16 bits (0x%08lx), a Direct3D 2 device on the flip chain's back buffer: 0x%08lx (dd2d9's "
              "own: XP DDERR_INVALIDOBJECT); a triangle drawn (0x%08lx) reads 0x%04lx at its far corner (0x07e0), "
              "Flip 0x%08lx",
              kW, kH, mode, made, hr, in, flip);
        if (vp) vp->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (back) back->Release();
        if (primary) primary->Release();
        dd->RestoreDisplayMode();
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        dd->Release();
    }
    {  // Direct3D 7
        IDirectDraw7* dd = nullptr;
        if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
        dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
        DDSURFACEDESC2 sd = {};
        sd.dwSize = sizeof(sd);
        sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
        sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_VIDEOMEMORY;
        sd.dwWidth = kW, sd.dwHeight = kH;
        sd.ddpfPixelFormat.dwSize = sizeof(sd.ddpfPixelFormat);
        sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
        sd.ddpfPixelFormat.dwRGBBitCount = 32;
        sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
        sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
        sd.ddpfPixelFormat.dwBBitMask = 0xFF;
        IDirectDrawSurface7 *rt = nullptr, *small = nullptr;
        IDirect3D7* d3d = nullptr;
        IDirect3DDevice7 *dev = nullptr, *dev2 = nullptr;
        HRESULT made = dd->CreateSurface(&sd, &rt, nullptr);
        sd.dwWidth = sd.dwHeight = 64;
        if (SUCCEEDED(made)) made = dd->CreateSurface(&sd, &small, nullptr);
        if (SUCCEEDED(made)) made = dd->QueryInterface(IID_IDirect3D7, reinterpret_cast<void**>(&d3d));
        CHECK(SUCCEEDED(made), "a %lux%lu and a 64x64 render target, and Direct3D 7 (0x%08lx)", kW, kH, made);
        if (SUCCEEDED(made)) {
            const HRESULT hr = d3d->CreateDevice(IID_IDirect3DHALDevice, rt, &dev);
            D3DCLIPSTATUS cs = {};
            cs.dwFlags = D3DCLIPSTATUS_EXTENTS2;
            D3DVIEWPORT7 vp = {};
            if (dev) {
                dev->GetClipStatus(&cs);
                dev->GetViewport(&vp);
            }
            CHECK(hr == D3D_OK && cs.minx == float(kW) && cs.miny == 2048.0f && vp.dwWidth == kW && vp.dwHeight == kH,
                  "a Direct3D 7 device on a %lux%lu target: 0x%08lx (dd2d9's own: XP DDERR_INVALIDOBJECT), its extents "
                  "from %g,%g (empty: %lu,2048), its viewport %lux%lu (the target's)",
                  kW, kH, hr, cs.minx, cs.miny, kW, vp.dwWidth, vp.dwHeight);
        }
        if (dev) {
            HRESULT hr = dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0, 1.0f, 0);
            dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
            dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
            dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
            if (SUCCEEDED(hr)) hr = dev->BeginScene();
            if (SUCCEEDED(hr)) hr = dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_TLVERTEX, tri, 3, 0);
            if (SUCCEEDED(hr)) hr = dev->EndScene();
            DWORD in = 1, out = 1;
            DDSURFACEDESC2 ld = {};
            ld.dwSize = sizeof(ld);
            if (SUCCEEDED(rt->Lock(nullptr, &ld, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                in = pixel(ld.lpSurface, ld.lPitch, 2540, 1320);
                out = pixel(ld.lpSurface, ld.lPitch, 2420, 1420);
                rt->Unlock(nullptr);
            }
            CHECK(SUCCEEDED(hr) && in == 0x00FF00 && out == 0,
                  "a triangle at the far corner of the %lux%lu target, Direct3D 7 (0x%08lx): 0x%06lx inside it "
                  "(green), 0x%06lx beside it (the black cleared to)",
                  kW, kH, hr, in, out);
            HRESULT toLarge = E_FAIL;
            IDirectDrawSurface7* now = nullptr;
            if (SUCCEEDED(d3d->CreateDevice(IID_IDirect3DHALDevice, small, &dev2))) {
                toLarge = dev2->SetRenderTarget(rt, 0);
                dev2->GetRenderTarget(&now);
            }
            CHECK(toLarge == D3D_OK && now == rt,
                  "a 64x64 Direct3D 7 device's SetRenderTarget to the %lux%lu target: 0x%08lx (dd2d9's own: XP "
                  "DDERR_INVALIDCAPS), its target now the large one: %d",
                  kW, kH, toLarge, now == rt);
            if (now) now->Release();
        }
        if (dev2) dev2->Release();
        if (dev) dev->Release();
        if (d3d) d3d->Release();
        if (small) small->Release();
        if (rt) rt->Release();
        dd->Release();
    }
    DestroyWindow(hwnd);
    return 0;
}

int RunPalTarget() {
    IDirectDraw* dd1 = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd1, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_OVERLAPPEDWINDOW, 320, 240);
    dd1->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    IDirectDraw4* dd = nullptr;
    IDirect3D3* d3d = nullptr;
    dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd));
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d));
    PALETTEENTRY pe[256];
    for (int i = 0; i < 256; i++) pe[i] = {BYTE(i * 37), BYTE(i * 91), BYTE(i * 53), 0};
    pe[200] = pe[10];
    IDirectDrawPalette* pal = nullptr;
    if (dd) dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.dwWidth = sd.dwHeight = 64;
    sd.ddsCaps.dwCaps = DDSCAPS_TEXTURE | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
    sd.ddpfPixelFormat.dwRGBBitCount = 8;
    IDirectDrawSurface4 *tex = nullptr, *rt = nullptr;
    if (pal) dd->CreateSurface(&sd, &tex, nullptr);
    if (tex) tex->SetPalette(pal);
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
    sd.ddpfPixelFormat.dwRGBBitCount = 32;
    sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    sd.ddpfPixelFormat.dwGBitMask = 0xFF00;
    sd.ddpfPixelFormat.dwBBitMask = 0xFF;
    if (tex) dd->CreateSurface(&sd, &rt, nullptr);
    IDirect3DTexture2* tex2 = nullptr;
    if (tex) tex->QueryInterface(IID_IDirect3DTexture2, reinterpret_cast<void**>(&tex2));
    // A device on each, its viewport all of it.
    IDirect3DDevice3 *into = nullptr, *with = nullptr;
    IDirect3DViewport3 *vpInto = nullptr, *vpWith = nullptr;
    auto device = [&](IDirectDrawSurface4* s, IDirect3DDevice3** dev, IDirect3DViewport3** vp) {
        if (!d3d || !s || FAILED(d3d->CreateDevice(IID_IDirect3DRGBDevice, s, dev, nullptr))) return false;
        if (FAILED(d3d->CreateViewport(vp, nullptr)) || FAILED((*dev)->AddViewport(*vp))) return false;
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
        vd.dvMaxZ = 1.0f;
        return SUCCEEDED((*vp)->SetViewport2(&vd)) && SUCCEEDED((*dev)->SetCurrentViewport(*vp));
    };
    const bool made = tex2 && rt && device(tex, &into, &vpInto) && device(rt, &with, &vpWith);
    CHECK(made, "an 8-bit palettized texture as a Direct3D 3 RGB device's target, and a 32-bit target to draw it onto");
    if (made) {
        auto quad = [](IDirect3DDevice3* dev, float x0, float y0, float x1, float y1, const DWORD c[4]) {
            D3DTLVERTEX v[4] = {{{x0}, {y0}, {0.5f}, {1}, {c[0]}, {0}, {0}, {0}}, {{x1}, {y0}, {0.5f}, {1}, {c[1]}, {0}, {1}, {0}},
                                {{x0}, {y1}, {0.5f}, {1}, {c[2]}, {0}, {0}, {1}}, {{x1}, {y1}, {0.5f}, {1}, {c[3]}, {0}, {1}, {1}}};
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, v, 4, 0);
        };
        auto rgb = [&](int i) { return DWORD(pe[i].peRed) << 16 | DWORD(pe[i].peGreen) << 8 | pe[i].peBlue; };
        auto drawInto = [&] {
            const DWORD gradient[4] = {0xFF000000, 0xFFFF8000, 0xFF00FFFF, 0xFFFFFFFF};
            const DWORD c10[4] = {0xFF000000 | rgb(10), 0xFF000000 | rgb(10), 0xFF000000 | rgb(10), 0xFF000000 | rgb(10)};
            into->BeginScene();
            quad(into, 0, 0, 64, 64, gradient);
            quad(into, 0, 0, 16, 16, c10);
            into->EndScene();
        };
        // The texture texel for pixel (each pixel centre on a texel's), what it shows read.
        auto drawWith = [&](bool keyed, DWORD* shown) {
            DDBLTFX fx = {};
            fx.dwSize = sizeof(fx);
            fx.dwFillColor = 0x123456;
            rt->Blt(nullptr, nullptr, nullptr, DDBLT_COLORFILL | DDBLT_WAIT, &fx);
            const DWORD white[4] = {0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF};
            with->SetTexture(0, tex2);
            with->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, keyed);
            with->BeginScene();
            quad(with, -0.5f, -0.5f, 63.5f, 63.5f, white);
            with->EndScene();
            with->SetRenderState(D3DRENDERSTATE_COLORKEYENABLE, FALSE);
            with->SetTexture(0, nullptr);
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            if (FAILED(rt->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return false;
            for (int y = 0; y < 64; y++) {
                const DWORD* row = reinterpret_cast<const DWORD*>(static_cast<const BYTE*>(l.lpSurface) + y * l.lPitch);
                for (int x = 0; x < 64; x++) shown[y * 64 + x] = row[x] & 0xFFFFFF;
            }
            rt->Unlock(nullptr);
            return true;
        };
        auto entries = [&](BYTE* e) {
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            if (FAILED(tex->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) return false;
            for (int y = 0; y < 64; y++) memcpy(e + y * 64, static_cast<const BYTE*>(l.lpSurface) + y * l.lPitch, 64);
            tex->Unlock(nullptr);
            return true;
        };
        static DWORD first[4096], again[4096];
        static BYTE e[4096];
        for (int keyed = 0; keyed < 2; keyed++) {
            if (keyed) {
                DDCOLORKEY k = {10, 10};
                tex->SetColorKey(DDCKEY_SRCBLT, &k);
            }
            drawInto();
            const bool ok = drawWith(keyed, first) && entries(e) && drawWith(keyed, again);
            int wrong = 0, differ = 0, colours = 0, at = -1;
            bool seen[256] = {};
            for (int i = 0; ok && i < 4096; i++) {
                const DWORD want = keyed && e[i] == 10 ? 0x123456 : rgb(e[i]);
                if (first[i] != want && wrong++ == 0) at = i;
                if (again[i] != first[i]) differ++;
                if (!seen[e[i]]) seen[e[i]] = true, colours++;
            }
            CHECK(ok && !wrong && !differ && e[0] == 10 && colours > 20,
                  "a palettized texture Direct3D drew into, drawn%s: %d of 4096 texels not their entry's colour (the first at "
                  "%d: 0x%06lx, entry %u: 0x%06lx), %d differing when drawn again; the colour of entries 10 and 200 entry %u "
                  "(10), %d entries in all",
                  keyed ? " colour-keyed (entry 10 the key)" : "", wrong, at, at >= 0 ? first[at] : 0, at >= 0 ? e[at] : 0,
                  at >= 0 ? rgb(e[at]) : 0, differ, e[0], colours);
        }
    }
    if (vpWith) vpWith->Release();
    if (with) with->Release();
    if (vpInto) vpInto->Release();
    if (into) into->Release();
    if (tex2) tex2->Release();
    if (rt) rt->Release();
    if (tex) tex->Release();
    if (pal) pal->Release();
    if (d3d) d3d->Release();
    if (dd) dd->Release();
    dd1->Release();
    DestroyWindow(hwnd);
    return 0;
}

// A primary Direct3D drew into (a Direct3D 3 RGB device on the back buffer of a flip chain, in
// the desktop's size, at 8 and at 32 bits), once flipped: each colour shown as drawn, or at 8
// bits as the palette entry a lock of the front buffer then reads (dd2d9 shows the render
// target through the palette on the GPU; the lock reads it back through the CPU's mapping):
// two of the palette's own colours (entry 10's, which entry 200 has too) and four it hasn't.
// Then the same through an inverting gamma ramp.
int RunDrawnPrimary(DWORD bpp) {
    const int sw = GetSystemMetrics(SM_CXSCREEN), sh = GetSystemMetrics(SM_CYSCREEN);
    IDirectDraw* dd1 = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd1, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_POPUP | WS_VISIBLE, sw, sh);
    IDirectDraw4* dd = nullptr;
    IDirect3D3* d3d = nullptr;
    dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd));
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d));
    if (!dd || !d3d) return 1;
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT hm = dd->SetDisplayMode(sw, sh, bpp, 0, 0);
    Pump();
    PALETTEENTRY pe[256];
    for (int i = 0; i < 256; i++) pe[i] = {BYTE(i * 37), BYTE(i * 91), BYTE(i * 53), 0};
    pe[200] = pe[10];
    IDirectDrawPalette* pal = nullptr;
    if (bpp == 8) dd->CreatePalette(DDPCAPS_8BIT | DDPCAPS_ALLOW256, pe, &pal, nullptr);
    DDSURFACEDESC2 fd = {};
    fd.dwSize = sizeof(fd);
    fd.dwFlags = DDSD_CAPS | DDSD_BACKBUFFERCOUNT;
    fd.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_FLIP | DDSCAPS_COMPLEX | DDSCAPS_3DDEVICE;
    fd.dwBackBufferCount = 1;
    IDirectDrawSurface4 *front = nullptr, *back = nullptr;
    dd->CreateSurface(&fd, &front, nullptr);
    DDSCAPS2 bc = {DDSCAPS_BACKBUFFER, 0, 0, {0}};
    if (front) front->GetAttachedSurface(&bc, &back);
    if (front && pal) front->SetPalette(pal);
    if (back && pal) back->SetPalette(pal);  // (an 8-bit target needs one of its own)
    IDirect3DDevice3* dev = nullptr;
    IDirect3DViewport3* vp = nullptr;
    bool made = SUCCEEDED(hm) && back && (pal || bpp != 8) &&
                SUCCEEDED(d3d->CreateDevice(IID_IDirect3DRGBDevice, back, &dev, nullptr)) &&
                SUCCEEDED(d3d->CreateViewport(&vp, nullptr)) && SUCCEEDED(dev->AddViewport(vp));
    if (made) {
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = DWORD(sw);
        vd.dwHeight = DWORD(sh);
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
        vd.dvMaxZ = 1.0f;
        made = SUCCEEDED(vp->SetViewport2(&vd)) && SUCCEEDED(dev->SetCurrentViewport(vp));
    }
    CHECK(made, "%lu bits: a flip chain with a Direct3D 3 RGB device on its back buffer (%dx%d: 0x%08lx)", bpp, sw, sh, hm);
    if (made) {
        auto rgb = [&](int i) { return DWORD(pe[i].peRed) << 16 | DWORD(pe[i].peGreen) << 8 | pe[i].peBlue; };
        COLORREF before = CLR_INVALID;  // what the last frame showed
        // `c` drawn over the back buffer and flipped: what the middle of the screen shows, and
        // what the front buffer holds there (at 8 bits its entry, then -1 if it can't be read).
        auto show = [&](DWORD c, int* entry) {
            const float x1 = float(sw), y1 = float(sh);
            const DWORD v = 0xFF000000 | c;
            D3DTLVERTEX q[4] = {{{0}, {0}, {0.5f}, {1}, {v}, {0}, {0}, {0}}, {{x1}, {0}, {0.5f}, {1}, {v}, {0}, {0}, {0}},
                                {{0}, {y1}, {0.5f}, {1}, {v}, {0}, {0}, {0}}, {{x1}, {y1}, {0.5f}, {1}, {v}, {0}, {0}, {0}}};
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_TLVERTEX, q, 4, 0);
            dev->EndScene();
            front->Flip(nullptr, DDFLIP_WAIT);
            // The new frame, once it has shown the same three times (or after two seconds:
            // the same colour as the last one, or the first frame waiting for its shaders).
            COLORREF shown = CLR_INVALID;
            for (int i = 0, same = 0; i < 80 && same < 3; i++) {
                Pump();
                Sleep(25);
                HDC sdc = GetDC(nullptr);
                const COLORREF now = GetPixel(sdc, sw / 2, sh / 2) & 0xFFFFFF;
                ReleaseDC(nullptr, sdc);
                same = now != before && now == shown ? same + 1 : 0;
                shown = now;
            }
            before = shown;
            *entry = -1;
            DDSURFACEDESC2 l = {};
            l.dwSize = sizeof(l);
            if (bpp == 8 && SUCCEEDED(front->Lock(nullptr, &l, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) {
                *entry = static_cast<const BYTE*>(l.lpSurface)[(sh / 2) * l.lPitch + sw / 2];
                front->Unlock(nullptr);
            }
            return DWORD(GetRValue(shown)) << 16 | DWORD(GetGValue(shown)) << 8 | GetBValue(shown);
        };
        const DWORD colours[] = {rgb(10), rgb(77), 0x808080, 0xFF0000, 0x00FF00, 0x123456};
        int warm;
        // (First frames, not checked: the device's first may come late, after what the screen
        // showed before has passed for it.)
        for (int k = 0; k < 4 && show(0x00FFFF, &warm) != 0x00FFFF && bpp != 8; k++) {}
        int wrong = 0;
        char seen[320] = "";
        for (DWORD c : colours) {
            int entry;
            const DWORD got = show(c, &entry);
            const DWORD want = bpp != 8 ? c : entry >= 0 ? rgb(entry) : 0xFFFFFFFF;
            if (got != want) wrong++;
            snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "%s%06lx: ", seen[0] ? "; " : "", c);
            if (bpp == 8) snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "entry %d, ", entry);
            snprintf(seen + strlen(seen), sizeof(seen) - strlen(seen), "shown %06lx", got);
        }
        CHECK(!wrong, "%lu bits: a primary Direct3D drew into, flipped: each colour shown %s (%s)", bpp,
              bpp == 8 ? "as the entry a lock reads" : "as drawn", seen);
        // Through an inverting gamma ramp (each channel 255 less itself).
        IDirectDrawGammaControl* gc = nullptr;
        front->QueryInterface(IID_IDirectDrawGammaControl, reinterpret_cast<void**>(&gc));
        DDGAMMARAMP ramp;
        for (int i = 0; i < 256; i++) ramp.red[i] = ramp.green[i] = ramp.blue[i] = WORD((255 - i) * 257);
        const HRESULT gh = gc ? gc->SetGammaRamp(0, &ramp) : E_FAIL;
        int entry;
        const DWORD got = show(rgb(77), &entry);
        const DWORD want = (bpp != 8 ? rgb(77) : entry >= 0 ? rgb(entry) : 0) ^ 0xFFFFFF;
        CHECK(gh == DD_OK && got == want && (bpp != 8 || entry >= 0),
              "%lu bits: the same through an inverting gamma ramp (0x%08lx): %06lx shown %06lx (%06lx)", bpp, gh, rgb(77), got, want);
        if (gc) {
            gc->SetGammaRamp(0, nullptr);
            gc->Release();
        }
    }
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (back) back->Release();
    if (front) front->Release();
    if (pal) pal->Release();
    d3d->Release();
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    dd1->Release();
    DestroyWindow(hwnd);
    return 0;
}

int RunComputeSphereVisibility() {
    IDirectDraw* dd1 = nullptr;
    if (FAILED(DirectDrawCreate(nullptr, &dd1, nullptr))) return 1;
    HWND hwnd = MakeWindow(WS_POPUP, 64, 64);
    IDirectDraw4* dd = nullptr;
    IDirect3D3* d3d = nullptr;
    dd1->QueryInterface(IID_IDirectDraw4, reinterpret_cast<void**>(&dd));
    dd1->QueryInterface(IID_IDirect3D3, reinterpret_cast<void**>(&d3d));
    if (!dd || !d3d) {
        if (d3d) d3d->Release();
        if (dd) dd->Release();
        dd1->Release();
        DestroyWindow(hwnd);
        return 1;
    }
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    DDSURFACEDESC2 sd = {};
    sd.dwSize = sizeof(sd);
    sd.dwFlags = DDSD_CAPS | DDSD_WIDTH | DDSD_HEIGHT | DDSD_PIXELFORMAT;
    sd.dwWidth = sd.dwHeight = 64;
    sd.ddsCaps.dwCaps = DDSCAPS_OFFSCREENPLAIN | DDSCAPS_3DDEVICE | DDSCAPS_SYSTEMMEMORY;
    sd.ddpfPixelFormat.dwSize = sizeof(DDPIXELFORMAT);
    sd.ddpfPixelFormat.dwFlags = DDPF_RGB;
    sd.ddpfPixelFormat.dwRGBBitCount = 32;
    sd.ddpfPixelFormat.dwRBitMask = 0xFF0000;
    sd.ddpfPixelFormat.dwGBitMask = 0x00FF00;
    sd.ddpfPixelFormat.dwBBitMask = 0x0000FF;
    IDirectDrawSurface4* rt = nullptr;
    IDirect3DDevice3* dev = nullptr;
    IDirect3DViewport3* vp = nullptr;
    const bool made = SUCCEEDED(dd->CreateSurface(&sd, &rt, nullptr)) &&
                      SUCCEEDED(d3d->CreateDevice(IID_IDirect3DRGBDevice, rt, &dev, nullptr)) &&
                      SUCCEEDED(d3d->CreateViewport(&vp, nullptr)) && SUCCEEDED(dev->AddViewport(vp));
    if (made) {
        D3DVIEWPORT2 vd = {};
        vd.dwSize = sizeof(vd);
        vd.dwWidth = vd.dwHeight = 64;
        vd.dvClipX = -1.0f, vd.dvClipY = 1.0f, vd.dvClipWidth = vd.dvClipHeight = 2.0f;
        vd.dvMaxZ = 1.0f;
        vp->SetViewport2(&vd);
        dev->SetCurrentViewport(vp);
        // DX6 ComputeSphereVisibility (d3dim.dll 0x6deb3534 / 0x6deb341f): ortho [-10,10]^2 x [0,10]
        D3DMATRIX id = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
        D3DMATRIX ortho = {0.1f, 0, 0, 0, 0, 0.1f, 0, 0, 0, 0, 0.1f, 0, 0, 0, 0, 1};
        dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
        dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &ortho);
        D3DVECTOR cs[4] = {{0, 0, 5}, {0, 0, 5}, {0, 0, 5}, {20, 0, 5}};
        D3DVALUE rs[4] = {1.0f, 4.75f, 4.25f, 1.0f};  // inside, 0.5f-boundary intersect (dist=5, 5-4.75=0.25<0.5), inside (0.75>=0.5), outside right
        DWORD vis[4] = {};
        const HRESULT vh = dev->ComputeSphereVisibility(cs, rs, 4, 0, vis);
        CHECK(vh == D3D_OK && vis[0] == 0 && (vis[1] & D3DVIS_INTERSECT_FRUSTUM) && vis[2] == 0 &&
                  (vis[3] & D3DVIS_OUTSIDE_FRUSTUM) && (vis[3] & D3DVIS_OUTSIDE_RIGHT),
              "DX6 ComputeSphereVisibility: ortho/0.5f boundary (0x%08lx: %lx %lx %lx %lx)", vh, vis[0], vis[1], vis[2], vis[3]);
        // Custom viewport clip window (shifted left by +20 in world X via dvClipX = 1.0).
        D3DVIEWPORT2 cv = vd;
        cv.dvClipX = 1.0f;
        vp->SetViewport2(&cv);
        dev->SetCurrentViewport(vp);
        D3DVECTOR vcs[2] = {{20, 0, 5}, {0, 0, 5}};  // world x=20 maps to clip x=2.0 (now center)
        D3DVALUE vrs[2] = {1.0f, 1.0f};
        DWORD vvis[2] = {};
        const HRESULT cvh = dev->ComputeSphereVisibility(vcs, vrs, 2, 0, vvis);
        CHECK(cvh == D3D_OK && vvis[0] == 0 && (vvis[1] & D3DVIS_OUTSIDE_LEFT),
              "DX6 ComputeSphereVisibility: custom dvClipX (0x%08lx: %lx %lx)", cvh, vvis[0], vvis[1]);
        // Singular matrix returns D3DERR_INVALIDMATRIX.
        D3DMATRIX zero = {};
        dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &zero);
        const HRESULT sh = dev->ComputeSphereVisibility(cs, rs, 1, 0, vis);
        CHECK(sh == D3DERR_INVALIDMATRIX, "DX6 ComputeSphereVisibility: singular matrix (0x%08lx)", sh);
    } else {
        CHECK(false, "DX6 ComputeSphereVisibility: setup failed");
    }
    if (vp) vp->Release();
    if (dev) dev->Release();
    if (rt) rt->Release();
    d3d->Release();
    dd->Release();
    dd1->Release();
    DestroyWindow(hwnd);
    return 0;
}
