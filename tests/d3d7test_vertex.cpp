// d3d7test: lights, vertex buffers and the clip status.
#include "d3d7test.h"

#include <cmath>
#include <utility>

// An untransformed vertex with a colour (D3DFVF_XYZ | D3DFVF_DIFFUSE).
struct V3 {
    float x, y, z;
    DWORD c;
};

// An untransformed vertex with a normal (D3DFVF_XYZ | D3DFVF_NORMAL).
struct LitVertex {
    float x, y, z, nx, ny, nz;
};

// More lights enabled than the GPU lights at once (8 as a rule; a HAL device
// reports no limit, as XP lit its vertices itself): the ones that light the object
// most are used. Eight dim green lights enabled first, then a bright red one: the
// red one must show (D3D9 refused the ninth, whichever it was).
void D3d7Test::NineLights() {
    const LitVertex quad[4] = {{-0.5f, 0.5f, 0.5f, 0, 0, -1}, {0.5f, 0.5f, 0.5f, 0, 0, -1},
                               {-0.5f, -0.5f, 0.5f, 0, 0, -1}, {0.5f, -0.5f, 0.5f, 0, 0, -1}};
    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1;
    D3DMATRIX oldW, oldV, oldP;
    dev->GetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
    dev->GetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
    dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_CULLMODE,
                                         D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_SPECULARENABLE,
                                         D3DRENDERSTATE_ALPHABLENDENABLE};
    const DWORD values[] = {TRUE, 0, D3DCULL_NONE, D3DZB_FALSE, FALSE, FALSE};
    DWORD old[6] = {}, oldOp = 0;
    for (int k = 0; k < 6; k++) {
        dev->GetRenderState(states[k], &old[k]);
        dev->SetRenderState(states[k], values[k]);
    }
    dev->GetTextureStageState(0, D3DTSS_COLOROP, &oldOp);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    D3DMATERIAL7 white = {}, oldMat = {};
    white.diffuse.r = white.diffuse.g = white.diffuse.b = white.diffuse.a = 1.0f;
    dev->GetMaterial(&oldMat);
    dev->SetMaterial(&white);
    for (DWORD i = 0; i < 9; i++) {
        D3DLIGHT7 lt = {};
        lt.dltType = D3DLIGHT_DIRECTIONAL;
        lt.dvDirection.z = 1.0f;
        if (i < 8) lt.dcvDiffuse.g = 0.02f;
        else lt.dcvDiffuse.r = 0.9f;
        dev->SetLight(i, &lt);
        dev->LightEnable(i, TRUE);
    }
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, const_cast<LitVertex*>(quad), 4, 0);
    dev->EndScene();
    const DWORD lit = Pixel(w / 2, h / 2);
    for (DWORD i = 0; i < 9; i++) dev->LightEnable(i, FALSE);
    dev->SetMaterial(&oldMat);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, oldOp);
    for (int k = 0; k < 6; k++) dev->SetRenderState(states[k], old[k]);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
    CHECK(abs(int((lit >> 16) & 0xFF) - 230) <= 6 && abs(int((lit >> 8) & 0xFF) - 41) <= 4,
          "nine lights enabled: the quad is 0x%06lx (0xe62900: red 0.9 from the ninth, green 8 x 0.02 from the others)",
          lit & 0xFFFFFF);
}

// The same scene lit by three lights (the GPU's own lighting) and with seven black
// lights more (past the GPU's eight: dd2d9's lighting): a point light with
// attenuation, a spotlight and a directional one, with ambient and specular, look
// the same either way.
void D3d7Test::TenLights() {
    // (Indexed, the first two vertices reached by no index: only the others are lit.)
    const LitVertex quad[6] = {{9, 9, 9, 9, 9, 9}, {-9, -9, -9, -9, -9, -9},
                               {-0.5f, 0.5f, 0.5f, 0.3f, 0.1f, -0.948f}, {0.5f, 0.5f, 0.5f, -0.2f, 0.2f, -0.959f},
                               {-0.5f, -0.5f, 0.5f, 0.1f, -0.3f, -0.948f}, {0.5f, -0.5f, 0.5f, 0, 0, -1}};
    WORD corners[6] = {2, 3, 4, 4, 3, 5};
    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1;
    D3DMATRIX world = id, oldW, oldV, oldP;
    world._11 = 1.2f, world._41 = 0.05f, world._42 = -0.03f;  // (a scale: normals renormalized or not, as the state says)
    dev->GetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
    dev->GetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
    dev->GetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &world);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    const D3DRENDERSTATETYPE states[] = {D3DRENDERSTATE_LIGHTING, D3DRENDERSTATE_AMBIENT, D3DRENDERSTATE_CULLMODE,
                                         D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_SPECULARENABLE,
                                         D3DRENDERSTATE_ALPHABLENDENABLE, D3DRENDERSTATE_NORMALIZENORMALS};
    const DWORD values[] = {TRUE, 0x00101820, D3DCULL_NONE, D3DZB_FALSE, TRUE, FALSE, TRUE};
    DWORD old[7] = {}, oldOp = 0;
    for (int k = 0; k < 7; k++) {
        dev->GetRenderState(states[k], &old[k]);
        dev->SetRenderState(states[k], values[k]);
    }
    dev->GetTextureStageState(0, D3DTSS_COLOROP, &oldOp);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG2);
    D3DMATERIAL7 mat = {}, oldMat = {};
    mat.diffuse = {{0.9f}, {0.8f}, {1.0f}, {1.0f}};
    mat.ambient = {{1.0f}, {0.5f}, {0.25f}, {1.0f}};
    mat.specular = {{0.5f}, {0.6f}, {0.4f}, {1.0f}};
    mat.emissive = {{0.02f}, {0.0f}, {0.04f}, {0.0f}};
    mat.power = 6.0f;
    dev->GetMaterial(&oldMat);
    dev->SetMaterial(&mat);
    D3DLIGHT7 lt[3] = {};
    lt[0].dltType = D3DLIGHT_POINT;
    lt[0].dcvDiffuse = {{0.8f}, {0.3f}, {0.1f}, {1.0f}};
    lt[0].dcvSpecular = {{0.6f}, {0.6f}, {0.6f}, {1.0f}};
    lt[0].dvPosition = {{0.4f}, {0.3f}, {-0.6f}};
    lt[0].dvRange = 10.0f;
    lt[0].dvAttenuation0 = 0.4f, lt[0].dvAttenuation1 = 0.5f, lt[0].dvAttenuation2 = 0.2f;
    lt[1].dltType = D3DLIGHT_SPOT;
    lt[1].dcvDiffuse = {{0.1f}, {0.4f}, {0.9f}, {1.0f}};
    lt[1].dcvAmbient = {{0.1f}, {0.1f}, {0.0f}, {1.0f}};
    lt[1].dvPosition = {{-0.3f}, {0.0f}, {-1.0f}};
    lt[1].dvDirection = {{0.196f}, {0.0f}, {0.981f}};
    lt[1].dvRange = 10.0f;
    lt[1].dvAttenuation0 = 1.0f;
    lt[1].dvFalloff = 1.0f, lt[1].dvTheta = 0.3f, lt[1].dvPhi = 0.9f;
    lt[2].dltType = D3DLIGHT_DIRECTIONAL;
    lt[2].dcvDiffuse = {{0.15f}, {0.2f}, {0.1f}, {1.0f}};
    lt[2].dcvSpecular = {{0.3f}, {0.2f}, {0.5f}, {1.0f}};
    lt[2].dvDirection = {{0.3f}, {-0.2f}, {0.933f}};
    for (DWORD i = 0; i < 10; i++) {
        D3DLIGHT7 black = {};
        black.dltType = D3DLIGHT_DIRECTIONAL;
        black.dvDirection.z = 1.0f;
        dev->SetLight(i, i < 3 ? &lt[i] : &black);
        dev->LightEnable(i, i < 3);
    }
    // The same quad three ways: as it is; with its own colours as the material's
    // (COLORVERTEX: the diffuse and ambient from the vertex's diffuse, the specular from
    // its specular); and blended between two world matrices by a weight per vertex.
    struct ColourVertex {
        float x, y, z, nx, ny, nz;
        DWORD diffuse, specular;
    };
    struct BlendVertex {
        float x, y, z, weight, nx, ny, nz;
    };
    static const DWORD kDiffuse[4] = {0xFFFF8040, 0xFF40FF80, 0xFF8040FF, 0xFFFFFFFF};
    static const DWORD kSpecular[4] = {0xFF808080, 0xFFFF4040, 0xFF40FF40, 0xFF4040FF};
    static const float kWeight[4] = {1.0f, 0.7f, 0.4f, 0.0f};
    ColourVertex colour[6] = {};
    BlendVertex blend[6] = {};
    for (int k = 0; k < 6; k++) {
        const LitVertex& q = quad[k];
        colour[k] = {q.x, q.y, q.z, q.nx, q.ny, q.nz, k >= 2 ? kDiffuse[k - 2] : 0, k >= 2 ? kSpecular[k - 2] : 0};
        blend[k] = {q.x, q.y, q.z, k >= 2 ? kWeight[k - 2] : 0.0f, q.nx, q.ny, q.nz};
    }
    D3DMATRIX world1 = id, oldW1;
    world1._11 = 0.8f, world1._22 = 1.1f, world1._41 = -0.1f, world1._42 = 0.08f, world1._43 = 0.2f;
    dev->GetTransform(D3DTRANSFORMSTATE_WORLD1, &oldW1);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &world1);
    D3DDEVICEDESC7 lc = {};
    dev->GetCaps(&lc);
    struct Variant {
        const char* name;
        DWORD fvf;
        void* verts;
        bool usable;
    };
    const Variant variants[3] = {
        {"", D3DFVF_XYZ | D3DFVF_NORMAL, const_cast<LitVertex*>(quad), true},
        {", the vertices' colours as the material's", D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR, colour, true},
        {", blended between two world matrices", D3DFVF_XYZB1 | D3DFVF_NORMAL, blend, lc.wMaxVertexBlendMatrices >= 2},
    };
    static const D3DRENDERSTATETYPE kSources[5] = {D3DRENDERSTATE_COLORVERTEX, D3DRENDERSTATE_DIFFUSEMATERIALSOURCE,
                                                   D3DRENDERSTATE_AMBIENTMATERIALSOURCE, D3DRENDERSTATE_SPECULARMATERIALSOURCE,
                                                   D3DRENDERSTATE_VERTEXBLEND};
    DWORD oldSources[5] = {};
    for (int k = 0; k < 5; k++) dev->GetRenderState(kSources[k], &oldSources[k]);
    static const int kAt[4][2] = {{0, 0}, {-90, -70}, {100, 60}, {-60, 90}};
    DWORD seen[3][2][4] = {};
    for (int v = 0; v < 3; v++) {
        if (!variants[v].usable) continue;
        dev->SetRenderState(D3DRENDERSTATE_COLORVERTEX, v == 1);
        dev->SetRenderState(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, v == 1 ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, v == 1 ? D3DMCS_COLOR1 : D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRENDERSTATE_SPECULARMATERIALSOURCE, v == 1 ? D3DMCS_COLOR2 : D3DMCS_MATERIAL);
        dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, v == 2 ? D3DVBLEND_1WEIGHT : D3DVBLEND_DISABLE);
        for (int pass = 0; pass < 2; pass++) {
            for (DWORD i = 3; i < 10; i++) dev->LightEnable(i, pass == 1);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, variants[v].fvf, variants[v].verts, 6, corners, 6, 0);
            dev->EndScene();
            for (int k = 0; k < 4; k++) seen[v][pass][k] = Pixel(w / 2 + kAt[k][0], h / 2 + kAt[k][1]) & 0xFFFFFF;
        }
    }
    for (int k = 0; k < 5; k++) dev->SetRenderState(kSources[k], oldSources[k]);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &oldW1);
    for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, FALSE);
    dev->SetMaterial(&oldMat);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, oldOp);
    for (int k = 0; k < 7; k++) dev->SetRenderState(states[k], old[k]);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &oldW);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &oldV);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &oldP);
    for (int v = 0; v < 3; v++) {
        const DWORD (*sv)[4] = seen[v];
        int worst = 0;
        bool drawn = true;
        for (int k = 0; k < 4; k++) {
            drawn = drawn && sv[0][k] != 0;
            for (int sh = 0; sh < 24; sh += 8)
                worst = std::max(worst, abs(int((sv[0][k] >> sh) & 0xFF) - int((sv[1][k] >> sh) & 0xFF)));
        }
        // (Each variant draws something else than the plain one: it is what it says.)
        const bool own = v == 0 || memcmp(sv[0], seen[0][0], sizeof(seen[0][0])) != 0;
        // (Blended: a little more room. dd2d9 weighs each matrix's normal as Windows'
        // own lighting does, which Direct3D 9 implementations need not do to the bit.)
        const int room = (bpp == 16 ? 9 : 3) + (v == 2 ? 5 : 0);
        CHECK(!variants[v].usable || (drawn && own && worst <= room),
              "ten lights (seven of them black) light as the same three do alone%s%s: 0x%06lx 0x%06lx 0x%06lx 0x%06lx "
              "against 0x%06lx 0x%06lx 0x%06lx 0x%06lx (largest difference %d)",
              variants[v].name, variants[v].usable ? "" : " (not on this GPU)", sv[1][0], sv[1][1], sv[1][2], sv[1][3],
              sv[0][0], sv[0][1], sv[0][2], sv[0][3], worst);
    }
}

// ValidateDevice: one pass for what the device can draw; an operation or an
// argument that names nothing, or more stages than the device reports, is refused
// with the stage setup's error and no passes.
void D3d7Test::ValidateDevice() {
    D3DDEVICEDESC7 vc = {};
    dev->GetCaps(&vc);
    DWORD saved[8][7] = {};
    for (DWORD s = 0; s < 8; s++)
        for (DWORD t = 1; t <= 6; t++) dev->GetTextureStageState(s, D3DTEXTURESTAGESTATETYPE(t), &saved[s][t]);
    DWORD p0 = 77, p1 = 77, p2 = 77, p3 = 77, p4 = 77;
    const HRESULT ok = dev->ValidateDevice(&p0);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, 99);
    const HRESULT badOp = dev->ValidateDevice(&p1);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, 9);
    const HRESULT badArg = dev->ValidateDevice(&p2);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, 99);
    const HRESULT badAlpha = dev->ValidateDevice(&p3);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    HRESULT tooMany = D3DERR_TOOMANYOPERATIONS;  // (a device with all 8 stages: nothing to try)
    if (vc.wMaxTextureBlendStages < 8) {
        for (DWORD s = 0; s <= vc.wMaxTextureBlendStages; s++) dev->SetTextureStageState(s, D3DTSS_COLOROP, D3DTOP_MODULATE);
        tooMany = dev->ValidateDevice(&p4);
    } else {
        p4 = 0;
    }
    for (DWORD s = 0; s < 8; s++)
        for (DWORD t = 1; t <= 6; t++) dev->SetTextureStageState(s, D3DTEXTURESTAGESTATETYPE(t), saved[s][t]);
    CHECK(ok == D3D_OK && p0 == 1 && badOp == D3DERR_UNSUPPORTEDCOLOROPERATION && p1 == 0 &&
              badArg == D3DERR_UNSUPPORTEDCOLORARG && p2 == 0 && badAlpha == D3DERR_UNSUPPORTEDALPHAOPERATION && p3 == 0 &&
              tooMany == D3DERR_TOOMANYOPERATIONS && p4 == 0,
          "ValidateDevice: 0x%08lx/%lu, an unknown colour operation 0x%08lx/%lu, argument 0x%08lx/%lu, alpha "
          "operation 0x%08lx/%lu, a stage too many 0x%08lx/%lu (%u stages)",
          ok, p0, badOp, p1, badArg, p2, badAlpha, p3, tooMany, p4, vc.wMaxTextureBlendStages);
}

// The clip status a draw leaves: a triangle with one corner past the left edge, the others inside.
// The extents: those two a pixel wider, and to the left edge, where the part drawn ends (as XP has
// them: ddtest_drawn.cpp).
void D3d7Test::ClipStatus() {
    D3DMATRIX id = {};
    id._11 = id._22 = id._33 = id._44 = 1.0f;
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &id);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_EXTENTS, TRUE);
    D3DCLIPSTATUS cs = {};
    cs.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
    cs.dwStatus = D3DSTATUS_DEFAULT;  // (intersection bits all set, union none)
    cs.minx = cs.miny = 1e9f;
    cs.maxx = cs.maxy = -1e9f;
    dev->SetClipStatus(&cs);
    struct UV { float x, y, z; DWORD c; };
    UV tri[3] = {{-2.0f, 0.0f, 0.5f, 0xFFFFFFFF}, {0.5f, 0.5f, 0.5f, 0xFFFFFFFF}, {0.5f, -0.5f, 0.5f, 0xFFFFFFFF}};
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, tri, 3, 0);
    dev->EndScene();
    dev->SetRenderState(D3DRENDERSTATE_EXTENTS, FALSE);
    D3DCLIPSTATUS got = {};
    dev->GetClipStatus(&got);
    const float hw = w * 0.5f, hh = h * 0.5f;  // (0.5, ±0.5) on the screen
    const bool ext = std::fabs(got.minx) < 0.5f && std::fabs(got.maxx - (hw + 0.5f * hw + 1)) < 0.5f &&
                     std::fabs(got.miny - (hh - 0.5f * hh - 1)) < 0.5f && std::fabs(got.maxy - (hh + 0.5f * hh + 1)) < 0.5f;
    CHECK((got.dwStatus & 0xFFF) == D3DCLIP_LEFT && !((got.dwStatus >> 12) & 0xFFF) && ext,
          "clip status of a draw: 0x%08lx (union LEFT, no intersection), extents %.1f..%.1f x %.1f..%.1f (%.1f..%.1f x %.1f..%.1f)",
          got.dwStatus, got.minx, got.maxx, got.miny, got.maxy, 0.0f, hw * 1.5f + 1, hh * 0.5f - 1, hh * 1.5f + 1);
    // Vertex blending and a user clip plane: one weight of 0, so the second world matrix
    // (10 to the left) places every vertex, all past the left edge and behind the plane
    // x >= 0 (in world space): union and intersection both LEFT | GEN0.
    D3DMATRIX left = id;
    left._41 = -10.0f;
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &left);
    dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_1WEIGHT);
    D3DVALUE plane[4] = {1.0f, 0.0f, 0.0f, 0.0f};
    dev->SetClipPlane(0, plane);
    dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 1);
    cs.dwStatus = D3DSTATUS_DEFAULT;
    dev->SetClipStatus(&cs);
    struct BV { float x, y, z, b; DWORD c; };
    BV btri[3] = {{0.1f, 0.0f, 0.5f, 0.0f, 0xFFFFFFFF}, {0.5f, 0.5f, 0.5f, 0.0f, 0xFFFFFFFF},
                  {0.5f, -0.5f, 0.5f, 0.0f, 0xFFFFFFFF}};
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZB1 | D3DFVF_DIFFUSE, btri, 3, 0);
    dev->EndScene();
    dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 0);
    dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_DISABLE);
    got = {};
    dev->GetClipStatus(&got);
    const DWORD both = D3DCLIP_LEFT | D3DCLIP_GEN0;
    CHECK((got.dwStatus & 0xFFF) == both && ((got.dwStatus >> 12) & 0xFFF) == both,
          "clip status with vertex blending and a clip plane: 0x%08lx (LEFT | GEN0 in both)", got.dwStatus);
}

// Vertex buffers: vertices transformed with a perspective projection, then, untransformed ones
// drawn as they are (no projection, no lighting, no depth test), buffers written and drawn.
void D3d7Test::VertexBuffers() {
    D3DMATRIX id = {}, proj = {};
    id._11 = id._22 = id._33 = id._44 = 1;
    const float zn = 1, zf = 100;
    proj._11 = 1;
    proj._22 = 1;
    proj._33 = zf / (zf - zn);
    proj._34 = 1;
    proj._43 = -zn * zf / (zf - zn);
    dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &id);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
    ProcessedVertices();
    D3DMATRIX one = {};
    one._11 = one._22 = one._33 = one._44 = 1;
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &one);
    DWORD lighting = TRUE;
    dev->GetRenderState(D3DRENDERSTATE_LIGHTING, &lighting);
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, FALSE);
    DWORD zenable = FALSE;
    dev->GetRenderState(D3DRENDERSTATE_ZENABLE, &zenable);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, FALSE);
    RewrittenVertexBuffer();
    OptimizedVertexBuffer();
    dev->SetRenderState(D3DRENDERSTATE_LIGHTING, lighting);
    dev->SetRenderState(D3DRENDERSTATE_ZENABLE, zenable);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
}

// ProcessVertices(TRANSFORM | CLIP) into a transformed buffer, then DrawPrimitiveVB:
// the vertices outside the frustum are kept in clip space (XP's format), and the draw
// must clip them as XP's does. A floor triangle reaching off the screen's edges and
// behind the camera, drawn so and drawn directly: the same picture.
void D3d7Test::ProcessedVertices() {
    const V3 tri[3] = {{-50, -1, 0.5f, 0xFFFFFFFF}, {0, -1, 50, 0xFF00FF00}, {50, -1, 0.5f, 0xFFFF0000}};
    DWORD ref[24], got[24];
    auto sample = [&](DWORD* outPx) {
        for (int i = 0; i < 24; i++) outPx[i] = Pixel(40 + (i % 6) * 110, 250 + (i / 6) * 50);
    };
    dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
    dev->BeginScene();
    dev->DrawPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<V3*>(tri), 3, 0);
    dev->EndScene();
    sample(ref);
    D3DVERTEXBUFFERDESC vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwCaps = D3DVBCAPS_SYSTEMMEMORY;
    vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    vd.dwNumVertices = 3;
    IDirect3DVertexBuffer7 *src = nullptr, *dst = nullptr;
    d3d->CreateVertexBuffer(&vd, &src, 0);
    vd.dwFVF = D3DFVF_XYZRHW | D3DFVF_DIFFUSE;
    d3d->CreateVertexBuffer(&vd, &dst, 0);
    void* pv = nullptr;
    if (src && dst && SUCCEEDED(src->Lock(DDLOCK_WAIT, &pv, nullptr))) {
        memcpy(pv, tri, sizeof(tri));
        src->Unlock();
        HRESULT hr = dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, src, 0, dev, 0);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, dst, 0, 3, 0);
        dev->EndScene();
        sample(got);
        int differ = 0;
        for (int i = 0; i < 24; i++) differ += !NearRgb(ref[i], got[i], 24);
        CHECK(SUCCEEDED(hr) && differ == 0, "ProcessVertices(CLIP) then DrawPrimitiveVB: %d of 24 samples differ from the direct draw (hr 0x%08lx)",
              differ, hr);
        // With a user clip plane (world space, x >= 0): the left half cut off.
        D3DVALUE plane[4] = {1.0f, 0.0f, 0.0f, 0.0f};
        dev->SetClipPlane(0, plane);
        dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 1);
        hr = dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, src, 0, dev, 0);
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, dst, 0, 3, 0);
        dev->EndScene();
        dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, 0);
        const DWORD left = Pixel(w / 2 - 40, h - 80), right = Pixel(w / 2 + 40, h - 80);
        CHECK(SUCCEEDED(hr) && left == 0 && right != 0,
              "ProcessVertices(CLIP) with a clip plane, then DrawPrimitiveVB: left 0x%06lx (cut), right 0x%06lx", left, right);
    }
    if (src) src->Release();
    if (dst) dst->Release();
}

// A vertex buffer drawn from again and again (1.6.0 drew it from a Direct3D 9 copy,
// which was slower than sending the vertices and is gone; the checks stay). Every
// draw must show what the buffer holds then: unchanged, drawn from an
// offset with indices, after the game wrote it again (Lock), written through the
// pointer an earlier Lock gave (as XP allows), and rewritten before every draw (a
// dynamic buffer).
void D3d7Test::RewrittenVertexBuffer() {
    D3DVERTEXBUFFERDESC vd = {};
    vd.dwSize = sizeof(vd);
    vd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    vd.dwNumVertices = 6;
    IDirect3DVertexBuffer7* vb = nullptr;
    d3d->CreateVertexBuffer(&vd, &vb, 0);
    // Two triangles: the first over the left of the screen, the second over the right.
    void* kept = nullptr;  // the pointer the last Lock gave
    auto fill = [&](DWORD left, DWORD right, bool lock = true) {
        const V3 v[6] = {{-1, -1, 0.5f, left}, {-1, 1, 0.5f, left}, {-0.1f, 0, 0.5f, left},
                         {1, 1, 0.5f, right}, {1, -1, 0.5f, right}, {0.1f, 0, 0.5f, right}};
        if (lock && FAILED(vb->Lock(DDLOCK_WAIT, &kept, nullptr))) return false;
        memcpy(kept, v, sizeof(v));
        if (lock) vb->Unlock();
        return true;
    };
    auto frame = [&](bool indexed) {
        static WORD idx[3] = {0, 1, 2};
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, vb, 0, 3, 0);
        if (indexed) dev->DrawIndexedPrimitiveVB(D3DPT_TRIANGLELIST, vb, 3, 3, idx, 3, 0);
        dev->EndScene();
        return std::make_pair(Pixel(w / 8, h / 2), Pixel(w - w / 8, h / 2));
    };
    if (vb && fill(0xFF00FF00, 0xFF0000FF)) {
        int wrong = 0;
        char seen[256] = "";
        auto expect = [&](std::pair<DWORD, DWORD> got, DWORD l, DWORD r) {
            sprintf(seen + strlen(seen), "%06lx/%06lx ", got.first, got.second);
            if (got.first != l || got.second != r) wrong++;
        };
        for (int i = 0; i < 3; i++) expect(frame(i == 2), 0x00FF00, i == 2 ? 0x0000FF : 0);
        CHECK(wrong == 0, "video-memory vertex buffer drawn 3 times, then with indices from vertex 3: %d wrong (%s)",
              wrong, seen);
        wrong = 0;
        seen[0] = 0;
        fill(0xFFFF0000, 0xFFFFFF00);
        for (int i = 0; i < 2; i++) expect(frame(true), 0xFF0000, 0xFFFF00);
        CHECK(wrong == 0, "the vertex buffer written again (Lock), drawn twice: %d wrong (%s)", wrong, seen);
        wrong = 0;
        seen[0] = 0;
        fill(0xFF0000FF, 0xFF00FF00, false);
        for (int i = 0; i < 2; i++) expect(frame(true), 0x0000FF, 0x00FF00);
        CHECK(wrong == 0, "the vertex buffer written through an earlier Lock's pointer, drawn twice: %d wrong (%s)",
              wrong, seen);
        wrong = 0;
        seen[0] = 0;
        for (int i = 0; i < 8; i++) {
            const DWORD c = i & 1 ? 0xFF00FFFF : 0xFFFF00FF;
            fill(c, c);
            expect(frame(true), c & 0xFFFFFF, c & 0xFFFFFF);
            expect(frame(true), c & 0xFFFFFF, c & 0xFFFFFF);
        }
        CHECK(wrong == 0, "the vertex buffer rewritten before every other draw, 8 times: %d wrong", wrong);
    } else {
        CHECK(false, "video-memory vertex buffer");
    }
    if (vb) vb->Release();
}

// Optimized vertex buffer drawn through LitOnGpu (linear table fog enabled): both
// non-indexed and indexed draws must produce half-fogged white (0xFF8080).
void D3d7Test::OptimizedVertexBuffer() {
    D3DVERTEXBUFFERDESC ovd = {};
    ovd.dwSize = sizeof(ovd);
    ovd.dwFVF = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    ovd.dwNumVertices = 6;
    IDirect3DVertexBuffer7* ovb = nullptr;
    if (SUCCEEDED(d3d->CreateVertexBuffer(&ovd, &ovb, 0)) && ovb) {
        void* ptr = nullptr;
        const V3 v[6] = {{-1, -1, 0.5f, 0xFFFFFFFF}, {-1, 1, 0.5f, 0xFFFFFFFF}, {-0.1f, 0, 0.5f, 0xFFFFFFFF},
                         {1, 1, 0.5f, 0xFFFFFFFF}, {1, -1, 0.5f, 0xFFFFFFFF}, {0.1f, 0, 0.5f, 0xFFFFFFFF}};
        if (SUCCEEDED(ovb->Lock(DDLOCK_WAIT, &ptr, nullptr))) {
            memcpy(ptr, v, sizeof(v));
            ovb->Unlock();
        }
        const HRESULT optHr = ovb->Optimize(dev, 0);
        float f0 = 0.0f, f1 = 1.0f;
        DWORD dw0, dw1;
        memcpy(&dw0, &f0, 4);
        memcpy(&dw1, &f1, 4);
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
        dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0x00FF0000);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
        dev->SetRenderState(D3DRENDERSTATE_FOGSTART, dw0);
        dev->SetRenderState(D3DRENDERSTATE_FOGEND, dw1);
        static WORD idx[3] = {0, 1, 2};
        dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
        dev->BeginScene();
        dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, ovb, 0, 3, 0);
        dev->DrawIndexedPrimitiveVB(D3DPT_TRIANGLELIST, ovb, 3, 3, idx, 3, 0);
        dev->EndScene();
        const DWORD pl = Pixel(w / 8, h / 2), pr = Pixel(w - w / 8, h / 2);
        CHECK(SUCCEEDED(optHr) && NearRgb(pl, 0xFF8080, 16) && NearRgb(pr, 0xFF8080, 16),
              "optimized VB with table fog (LitOnGpu + VbRef): left 0x%06lx, right 0x%06lx (expected ~ff8080)",
              pl, pr);
        // Multi-stage draw with stage 1 TEXCOORDINDEX = 0 under LitOnGpu (table fog on):
        // the texture's left half is red, its right one blue; u0 is 0.25, u1 0.75, so stage 1 must
        // sample red, not blue.
        DDSURFACEDESC2 td = TextureDesc(2, 1, 32);
        IDirectDrawSurface7* tsurf = nullptr;
        if (SUCCEEDED(dd->CreateSurface(&td, &tsurf, nullptr)) && tsurf) {
            DDSURFACEDESC2 tld = {};
            tld.dwSize = sizeof(tld);
            if (SUCCEEDED(tsurf->Lock(nullptr, &tld, DDLOCK_WAIT, nullptr))) {
                DWORD* px = static_cast<DWORD*>(tld.lpSurface);
                px[0] = 0x00FF0000;  // red at u = 0
                px[1] = 0x000000FF;  // blue at u = 1
                tsurf->Unlock(nullptr);
            }
            struct V3T2 {
                float x, y, z;
                DWORD c;
                float u0, v0, u1, v1;
            };
            const V3T2 q[4] = {{-1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                               {1, 1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                               {-1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f},
                               {1, -1, 0.5f, 0xFFFFFFFF, 0.25f, 0.5f, 0.75f, 0.5f}};
            dev->SetTexture(0, tsurf);
            dev->SetTexture(1, tsurf);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_DIFFUSE);
            dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, 0);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_SELECTARG1);
            dev->SetTextureStageState(1, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 0);
            dev->SetTextureStageState(2, D3DTSS_COLOROP, D3DTOP_DISABLE);
            dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_POINT);
            dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_POINT);
            dev->SetTextureStageState(1, D3DTSS_MAGFILTER, D3DTFG_POINT);
            dev->SetTextureStageState(1, D3DTSS_MINFILTER, D3DTFN_POINT);
            dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, TRUE);
            dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
            dev->SetRenderState(D3DRENDERSTATE_FOGCOLOR, 0x00000000);
            dev->SetRenderState(D3DRENDERSTATE_FOGSTART, dw0);
            dev->SetRenderState(D3DRENDERSTATE_FOGEND, dw1);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF000000, 1.0f, 0);
            dev->BeginScene();
            dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_TEX2,
                               const_cast<V3T2*>(q), 4, 0);
            dev->EndScene();
            const DWORD pc = Pixel(w / 2, h / 2);
            CHECK(NearRgb(pc, 0x800000, 16),
                  "LitOnGpu multi-stage TEXCOORDINDEX=0 on stage 1 (table fog on): 0x%06lx (expected ~800000)",
                  pc);
            dev->SetTexture(0, nullptr);
            dev->SetTexture(1, nullptr);
            dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
            dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
            dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
            dev->SetTextureStageState(1, D3DTSS_TEXCOORDINDEX, 1);
            tsurf->Release();
        }
        dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, FALSE);
        dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
        ovb->Release();
    } else {
        CHECK(false, "optimized VB for table fog");
    }
}

// Draws dd2d9's lighting vertex shader takes in place of D3D9's own pipeline (more lights than
// the GPU lights at once, table fog) look as D3D9's: each scene drawn by D3D9 (three lights;
// or no fog), then with seven black lights more (or fog that starts beyond everything), with
// texture coordinates generated or transformed, vertex blending and a user clip plane.
void D3d7Test::LitVariants() {
    const int kSize = 160;
    struct BV {
        float x, y, z, b[3], nx, ny, nz, u, v;
    };
    struct PV {
        float x, y, z, nx, ny, nz, u, v;
    };
    static BV blended[17 * 17];
    static PV plain[17 * 17];
    static WORD idx[16 * 16 * 6];
    for (int j = 0, k = 0; j < 17; j++) {
        for (int i = 0; i < 17; i++, k++) {
            const float x = float(i) / 8 - 1, y = 1 - float(j) / 8, z = 0.4f * (x * x + y * y);
            const float len = sqrtf(0.64f * x * x + 0.64f * y * y + 1);
            plain[k] = {x, y, z, 0.8f * x / len, 0.8f * y / len, -1 / len, float(i) / 16, float(j) / 16};
            blended[k] = {x, y, z, {0.5f + x * 0.4f, 0.25f - x * 0.2f, 0.1f}, plain[k].nx, plain[k].ny, plain[k].nz,
                          plain[k].u, plain[k].v};
        }
    }
    int ni = 0;
    for (int j = 0; j < 16; j++)
        for (int i = 0; i < 16; i++) {
            const WORD a = WORD(j * 17 + i), q[6] = {a, WORD(a + 1), WORD(a + 17), WORD(a + 17), WORD(a + 1), WORD(a + 18)};
            for (WORD v : q) idx[ni++] = v;
        }
    DDSURFACEDESC2 td = TextureDesc(32, 32, 32);
    IDirectDrawSurface7* tex = nullptr;
    dd->CreateSurface(&td, &tex, nullptr);
    DWORD block = 0;
    if (!tex || FAILED(dev->CreateStateBlock(D3DSBT_ALL, &block))) {
        CHECK(false, "lighting shader's variants: a texture and a state block");
        return;
    }
    DDSURFACEDESC2 l = {};
    l.dwSize = sizeof(l);
    if (SUCCEEDED(tex->Lock(nullptr, &l, DDLOCK_WAIT, nullptr))) {
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++)  // (smooth, and wrapping without an edge)
                reinterpret_cast<DWORD*>(static_cast<BYTE*>(l.lpSurface) + y * l.lPitch)[x] =
                    DWORD(abs(16 - x) * 15 + 15) << 16 | DWORD(abs(16 - y) * 15 + 15) << 8 | 0x80;
        tex->Unlock(nullptr);
    }
    const auto turned = [](float a, float x, float y, float z, float scale) {
        D3DMATRIX m = {};
        m._11 = m._33 = cosf(a) * scale, m._13 = -sinf(a) * scale, m._31 = sinf(a) * scale, m._22 = scale, m._44 = 1;
        m._41 = x, m._42 = y, m._43 = z;
        return m;
    };
    D3DMATRIX world[4] = {turned(0.3f, 0, 0, 0, 1), turned(-0.5f, 0.3f, 0.1f, 0.2f, 1), turned(0.1f, -0.2f, 0.2f, 0, 0.9f),
                          turned(0.9f, 0, -0.3f, 0.1f, 1.1f)};
    D3DMATRIX view = turned(0.1f, 0.05f, -0.05f, 2.5f, 1), proj = {};
    proj._11 = proj._22 = 1.6f, proj._33 = 1.1f, proj._34 = 1, proj._43 = -1.1f;
    D3DMATRIX move = {}, project = {};
    move._11 = 0.8f, move._12 = 0.3f, move._21 = -0.3f, move._22 = 0.8f, move._31 = 0.25f, move._32 = 0.4f, move._33 = 1,
    move._41 = 0.1f, move._44 = 1;
    project._11 = 0.5f, project._22 = 0.5f, project._13 = 0.3f, project._31 = 0.5f, project._32 = 0.6f, project._33 = 1.2f, project._44 = 1;
    static const D3DTRANSFORMSTATETYPE kWorld[4] = {D3DTRANSFORMSTATE_WORLD, D3DTRANSFORMSTATE_WORLD1,
                                                    D3DTRANSFORMSTATE_WORLD2, D3DTRANSFORMSTATE_WORLD3};
    struct Case {
        const char* what;
        DWORD tci, transform;
        const D3DMATRIX* m;
        int blend;
        bool plane, normalize, unlit;
    };
    const Case cases[] = {
        {"the vertex's texture coordinates moved and turned", 0, D3DTTFF_COUNT2, &move},
        {"the vertex's texture coordinates projected", 0, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, &project},
        {"coordinates from the normal", D3DTSS_TCI_CAMERASPACENORMAL, D3DTTFF_COUNT2, &move, 0, false, true},
        {"coordinates from the normal as they are", D3DTSS_TCI_CAMERASPACENORMAL, D3DTTFF_DISABLE, &move},
        {"coordinates from the position", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT2, &move},
        {"coordinates from the position projected", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT3 | D3DTTFF_PROJECTED, &project},
        {"coordinates from the reflection", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, D3DTTFF_COUNT2, &move, 0, false, true},
        {"two matrices blended", 0, D3DTTFF_DISABLE, &move, 1, false, true},
        {"three matrices blended", 0, D3DTTFF_DISABLE, &move, 2, false, true},
        {"four matrices blended", 0, D3DTTFF_DISABLE, &move, 3},
        {"a user clip plane", 0, D3DTTFF_DISABLE, &move, 0, true},
        {"two matrices, a clip plane, the reflection", D3DTSS_TCI_CAMERASPACEREFLECTIONVECTOR, D3DTTFF_COUNT2, &move, 1, true, true},
        {"unlit in table fog: coordinates from the position", D3DTSS_TCI_CAMERASPACEPOSITION, D3DTTFF_COUNT2, &move, 0, false, false, true},
        {"unlit in table fog: two matrices, a clip plane, coordinates from the normal", D3DTSS_TCI_CAMERASPACENORMAL,
         D3DTTFF_COUNT2, &move, 1, true, true, true},
    };
    D3DVIEWPORT7 vp = {8, 8, DWORD(kSize), DWORD(kSize), 0.0f, 1.0f};
    dev->SetViewport(&vp);
    static const D3DRENDERSTATETYPE kOff[] = {D3DRENDERSTATE_ZENABLE, D3DRENDERSTATE_ALPHABLENDENABLE,
                                              D3DRENDERSTATE_ALPHATESTENABLE, D3DRENDERSTATE_FOGENABLE,
                                              D3DRENDERSTATE_COLORKEYENABLE, D3DRENDERSTATE_DITHERENABLE};
    for (D3DRENDERSTATETYPE s : kOff) dev->SetRenderState(s, FALSE);
    dev->SetRenderState(D3DRENDERSTATE_CULLMODE, D3DCULL_NONE);
    dev->SetRenderState(D3DRENDERSTATE_AMBIENT, 0x202020);
    dev->SetRenderState(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &view);
    dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &proj);
    D3DMATERIAL7 mat = {};
    mat.diffuse.r = mat.diffuse.g = mat.diffuse.b = mat.diffuse.a = 0.8f;
    mat.ambient = mat.diffuse;
    mat.specular.r = mat.specular.g = mat.specular.b = 0.3f;
    mat.power = 8;
    dev->SetMaterial(&mat);
    for (DWORD i = 0; i < 10; i++) {
        D3DLIGHT7 lt = {};
        lt.dltType = i ? D3DLIGHT_POINT : D3DLIGHT_DIRECTIONAL;
        lt.dvDirection.x = 0.4f, lt.dvDirection.z = 1.0f;
        lt.dvPosition.x = i == 1 ? 1.5f : -1.5f, lt.dvPosition.y = 1, lt.dvPosition.z = -1.5f;
        lt.dvRange = 100, lt.dvAttenuation1 = 0.5f;
        if (i < 3) lt.dcvDiffuse.r = 0.5f, lt.dcvDiffuse.g = i == 1 ? 0.2f : 0.5f, lt.dcvDiffuse.b = i == 2 ? 0.2f : 0.5f;
        lt.dcvSpecular = lt.dcvDiffuse;
        dev->SetLight(i, &lt);
        dev->LightEnable(i, FALSE);
    }
    dev->SetTexture(0, tex);
    dev->SetTexture(1, nullptr);
    dev->SetTextureStageState(0, D3DTSS_COLORARG1, D3DTA_TEXTURE);
    dev->SetTextureStageState(0, D3DTSS_COLORARG2, D3DTA_DIFFUSE);
    dev->SetTextureStageState(0, D3DTSS_COLOROP, D3DTOP_MODULATE);
    dev->SetTextureStageState(0, D3DTSS_ALPHAOP, D3DTOP_SELECTARG1);
    dev->SetTextureStageState(0, D3DTSS_MAGFILTER, D3DTFG_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MINFILTER, D3DTFN_LINEAR);
    dev->SetTextureStageState(0, D3DTSS_MIPFILTER, D3DTFP_NONE);
    dev->SetTextureStageState(0, D3DTSS_ADDRESS, D3DTADDRESS_WRAP);
    dev->SetTextureStageState(1, D3DTSS_COLOROP, D3DTOP_DISABLE);
    static DWORD shot[2][kSize * kSize];
    for (const Case& c : cases) {
        for (int k = 0; k < 4; k++) dev->SetTransform(kWorld[k], &world[k]);
        dev->SetRenderState(D3DRENDERSTATE_LIGHTING, !c.unlit);
        dev->SetRenderState(D3DRENDERSTATE_NORMALIZENORMALS, c.normalize);
        dev->SetRenderState(D3DRENDERSTATE_VERTEXBLEND, DWORD(c.blend));
        dev->SetTransform(D3DTRANSFORMSTATE_TEXTURE0, const_cast<D3DMATRIX*>(c.m));
        dev->SetTextureStageState(0, D3DTSS_TEXCOORDINDEX, c.tci);
        dev->SetTextureStageState(0, D3DTSS_TEXTURETRANSFORMFLAGS, c.transform);
        float plane[4] = {0.8f, 0.6f, 0.1f, 0.2f};
        dev->SetClipPlane(1, plane);
        dev->SetRenderState(D3DRENDERSTATE_CLIPPLANEENABLE, c.plane ? 2 : 0);
        for (int shader = 0; shader < 2; shader++) {
            for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, i < 3 || (shader && !c.unlit));
            const float start = 500, end = 900;
            DWORD st, en;
            memcpy(&st, &start, 4);
            memcpy(&en, &end, 4);
            dev->SetRenderState(D3DRENDERSTATE_FOGENABLE, c.unlit && shader);
            dev->SetRenderState(D3DRENDERSTATE_FOGTABLEMODE, c.unlit && shader ? D3DFOG_LINEAR : D3DFOG_NONE);
            dev->SetRenderState(D3DRENDERSTATE_FOGSTART, st);
            dev->SetRenderState(D3DRENDERSTATE_FOGEND, en);
            dev->Clear(0, nullptr, D3DCLEAR_TARGET, 0xFF203050, 1.0f, 0);
            dev->BeginScene();
            if (c.blend) {
                static const DWORD kPos[4] = {0, D3DFVF_XYZB1, D3DFVF_XYZB2, D3DFVF_XYZB3};
                // (The weights after the FVF's own: the vertices repacked.)
                static BYTE packed[17 * 17 * sizeof(BV)];
                const size_t head = 12 + 4 * size_t(c.blend), stride = head + 20;
                for (int k = 0; k < 17 * 17; k++) {
                    memcpy(packed + k * stride, &blended[k], head);
                    memcpy(packed + k * stride + head, &blended[k].nx, 20);
                }
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, kPos[c.blend] | D3DFVF_NORMAL | D3DFVF_TEX1, packed, 17 * 17,
                                          idx, DWORD(ni), 0);
            } else {
                dev->DrawIndexedPrimitive(D3DPT_TRIANGLELIST, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_TEX1, plain, 17 * 17, idx,
                                          DWORD(ni), 0);
            }
            dev->EndScene();
            DDSURFACEDESC2 b = {};
            b.dwSize = sizeof(b);
            if (FAILED(back->Lock(nullptr, &b, DDLOCK_WAIT | DDLOCK_READONLY, nullptr))) continue;
            for (int y = 0; y < kSize; y++) {
                const BYTE* row = static_cast<BYTE*>(b.lpSurface) + (y + 8) * b.lPitch;
                for (int x = 0; x < kSize; x++) {
                    if (b.ddpfPixelFormat.dwRGBBitCount == 16) {
                        const DWORD v = reinterpret_cast<const WORD*>(row)[x + 8];
                        shot[shader][y * kSize + x] = (v >> 11) << 19 | ((v >> 5) & 63) << 10 | (v & 31) << 3;
                    } else {
                        shot[shader][y * kSize + x] = reinterpret_cast<const DWORD*>(row)[x + 8] & 0xFFFFFF;
                    }
                }
            }
            back->Unlock(nullptr);
        }
        int off = 0, drawn = 0, worst = 0;
        const int close = bpp == 16 ? 16 : 10;  // (two steps of 16 bits' red or blue)
        for (int i = 0; i < kSize * kSize; i++) {
            int d = 0;
            for (int s = 0; s < 24; s += 8)
                d = std::max(d, abs(int((shot[0][i] >> s) & 0xFF) - int((shot[1][i] >> s) & 0xFF)));
            off += d > close;
            worst = std::max(worst, d);
            drawn += shot[0][i] != shot[0][0];
        }
        // (A clip plane's and the outline's edge: a pixel's rounding either way.)
        CHECK(drawn > 2000 && off <= (c.plane ? 24 : 12),
              "the lighting shader and D3D9 draw the same, %s: %d of %d pixels differ, by up to %d", c.what, off, drawn, worst);
    }
    for (DWORD i = 0; i < 10; i++) dev->LightEnable(i, FALSE);
    dev->ApplyStateBlock(block);
    dev->DeleteStateBlock(block);
    dev->SetTexture(0, nullptr);
    tex->Release();
}
