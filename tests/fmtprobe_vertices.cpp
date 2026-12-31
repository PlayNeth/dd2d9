// fmtprobe: what Direct3D 7 does with vertices before it draws them:
//   - vertex blending, user clip planes, the near and far planes, clipping off;
//   - lights: several, the specular's falloff with the angle, each material source, spotlights
//     across their cone; the colours of vertices that give none; vertex fog's distance;
//   - ProcessVertices, strided vertices, vertex buffers, state blocks, spheres, GetInfo.
#include "fmtprobe_scene.h"

namespace {

template <class Draw> void Boxed(const Scene& s, const char* name, const Draw& draw) {
    s.Viewport(0, 0, s.size);
    s.Clear();
    s.dev->BeginScene();
    const HRESULT hr = draw();
    s.dev->EndScene();
    if (s.Read()) PrintBox(name, hr);
}

D3DMATRIX Moved(float x, float y, float z) {
    D3DMATRIX m = Identity();
    m._41 = x, m._42 = y, m._43 = z;
    return m;
}

void Transforms(const Scene& s, const D3DMATRIX& world, const D3DMATRIX& view, const D3DMATRIX& projection) {
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, const_cast<D3DMATRIX*>(&world));
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, const_cast<D3DMATRIX*>(&view));
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(&projection));
}

// ---------------------------------------------------------------- blending and clipping

void Blends(const Scene& s, bool) {
    D3DDEVICEDESC7 caps = {};
    s.dev->GetCaps(&caps);
    P("    wMaxVertexBlendMatrices %u, wMaxUserClipPlanes %u, dwVertexProcessingCaps 0x%lx\n", caps.wMaxVertexBlendMatrices, caps.wMaxUserClipPlanes,
      caps.dwVertexProcessingCaps);
    const D3DMATRIX id = Identity();
    Transforms(s, id, id, id);
    D3DMATRIX m1 = Moved(1, 0, 0), m2 = Moved(0, -1, 0), m3 = Moved(-1, 0, 0);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &m1);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD2, &m2);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD3, &m3);
    P("   A square of 16 pixels around the middle of 64 (24,24-39,39 unblended); WORLD1 moves it 32 right, WORLD2 32 down, WORLD3 32 left:\n");
    static const DWORD kFvf[] = {0, D3DFVF_XYZB1, D3DFVF_XYZB2, D3DFVF_XYZB3};
    static const float kWeights[][3] = {{0.25f, 0.5f, 0.125f}, {0, 0, 0}, {1.5f, 0, 0}};
    char name[96];
    for (int given = 1; given <= 3; given++)
        for (DWORD mode = D3DVBLEND_DISABLE; mode <= D3DVBLEND_3WEIGHTS; mode++)
            for (const auto& w : kWeights) {
                if (&w != kWeights && mode != DWORD(given)) continue;
                s.Rs(D3DRENDERSTATE_VERTEXBLEND, mode);
                snprintf(name, sizeof(name), "%d weights (%g %g %g), VERTEXBLEND %lu", given, double(w[0]), double(w[1]), double(w[2]), mode);
                Boxed(s, name, [&] {
                    float v[4 * 8];
                    float* p = v;
                    for (int i = 0; i < 4; i++) {
                        *p++ = i & 1 ? 0.25f : -0.25f, *p++ = i & 2 ? -0.25f : 0.25f, *p++ = 0.5f;
                        for (int k = 0; k < given; k++) *p++ = w[k];
                        const DWORD c = 0xFFFFFFFF;
                        memcpy(p++, &c, 4);
                    }
                    return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, kFvf[given] | D3DFVF_DIFFUSE, v, 4, 0);
                });
            }
    for (const DWORD fvf : {DWORD(D3DFVF_XYZB4), DWORD(D3DFVF_XYZB5)}) {
        s.Rs(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_3WEIGHTS);
        snprintf(name, sizeof(name), "%d weights (0.25 0.5 0.125 and 0s), VERTEXBLEND 3", fvf == D3DFVF_XYZB4 ? 4 : 5);
        Boxed(s, name, [&] {
            const int weights = fvf == D3DFVF_XYZB4 ? 4 : 5;
            float v[4 * 9];
            float* p = v;
            for (int i = 0; i < 4; i++) {
                *p++ = i & 1 ? 0.25f : -0.25f, *p++ = i & 2 ? -0.25f : 0.25f, *p++ = 0.5f;
                for (int k = 0; k < weights; k++) *p++ = k < 3 ? kWeights[0][k] : 0.0f;
                const DWORD c = 0xFFFFFFFF;
                memcpy(p++, &c, 4);
            }
            return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf | D3DFVF_DIFFUSE, v, 4, 0);
        });
    }
    // Lit: the normal through the blended matrices too (WORLD1 turned a quarter about y).
    D3DMATRIX turned = {};
    turned._13 = 1, turned._22 = 1, turned._31 = -1, turned._44 = 1;
    D3DMATERIAL7 mat = {};
    mat.diffuse.r = mat.diffuse.g = mat.diffuse.b = 1;
    D3DLIGHT7 light = {};
    light.dltType = D3DLIGHT_DIRECTIONAL;
    light.dcvDiffuse.r = light.dcvDiffuse.g = light.dcvDiffuse.b = 1;
    light.dvDirection.z = 1;
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD1, &turned);
    s.dev->SetMaterial(&mat);
    s.dev->SetLight(0, &light);
    s.dev->LightEnable(0, TRUE);
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    for (const float w : {1.0f, 0.75f, 0.5f})
        for (const bool normalize : {false, true}) {
            s.Rs(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_1WEIGHT);
            s.Rs(D3DRENDERSTATE_NORMALIZENORMALS, normalize);
            snprintf(name, sizeof(name), "lit from the front, %g of the matrix, the rest turned a quarter%s", double(w), normalize ? ", NORMALIZE" : "");
            Boxed(s, name, [&] {
                float v[4][7];
                for (int i = 0; i < 4; i++) {
                    const float q[7] = {i & 1 ? 0.25f : -0.25f, i & 2 ? -0.25f : 0.25f, 0.5f, w, 0, 0, -1};
                    memcpy(v[i], q, sizeof(q));
                }
                return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZB1 | D3DFVF_NORMAL, v, 4, 0);
            });
        }
    s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);
    s.Rs(D3DRENDERSTATE_NORMALIZENORMALS, FALSE);
    s.Rs(D3DRENDERSTATE_VERTEXBLEND, D3DVBLEND_DISABLE);
    s.dev->LightEnable(0, FALSE);
}

struct Lit {
    float x, y, z;
    DWORD c;
};
HRESULT Square(const Scene& s, float half, float z = 0.5f, DWORD flags = 0) {
    Lit q[4];
    for (int i = 0; i < 4; i++) q[i] = {i & 1 ? half : -half, i & 2 ? -half : half, z, 0xFFFFFFFF};
    return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, q, 4, flags);
}

void Clips(const Scene& s, bool) {
    const D3DMATRIX id = Identity();
    Transforms(s, id, id, id);
    P("   A square 8,8-55,55 of 64 and the user's clip planes:\n");
    float right[4] = {1, 0, 0, 0}, above[4] = {0, 2, 0, 0.5f}, slant[4] = {1, 1, 0, 0};
    const auto planes = [&](const char* name, DWORD enable, DWORD flags = 0) {
        s.Rs(D3DRENDERSTATE_CLIPPLANEENABLE, enable);
        D3DCLIPSTATUS cs = {};
        cs.dwFlags = D3DCLIPSTATUS_STATUS | D3DCLIPSTATUS_EXTENTS2;
        s.dev->SetClipStatus(&cs);
        s.Rs(D3DRENDERSTATE_EXTENTS, TRUE);
        Boxed(s, name, [&] { return Square(s, 0.75f, 0.5f, flags); });
        s.dev->GetClipStatus(&cs);
        s.Rs(D3DRENDERSTATE_EXTENTS, FALSE);
        P("        clip status 0x%lx, %g,%g-%g,%g\n", cs.dwStatus, double(cs.minx), double(cs.miny), double(cs.maxx), double(cs.maxy));
    };
    s.dev->SetClipPlane(0, right);
    s.dev->SetClipPlane(1, above);
    P("      SetClipPlane 5: 0x%08lx\n", s.dev->SetClipPlane(5, slant));
    planes("none on", 0);
    planes("x >= 0", 1);
    planes("2y + 0.5 >= 0", 2);
    planes("both", 3);
    planes("plane 5, x + y >= 0", 32);
    planes("plane 3, never set", 8);
    planes("x >= 0, D3DDP_DONOTCLIP", 1, D3DDP_DONOTCLIP);
    D3DMATRIX moved = Moved(-0.25f, 0, 0);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, &moved);
    planes("x >= 0, the world moved 8 left", 1);
    s.dev->SetTransform(D3DTRANSFORMSTATE_WORLD, const_cast<D3DMATRIX*>(&id));
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, &moved);
    planes("x >= 0, the view moved 8 left", 1);
    s.dev->SetTransform(D3DTRANSFORMSTATE_VIEW, const_cast<D3DMATRIX*>(&id));
    s.Rs(D3DRENDERSTATE_CLIPPLANEENABLE, 1);
    Boxed(s, "x >= 0, transformed vertices", [&] { return s.Quad(8, 8, 48, 48, 0xFFFFFFFF, 0); });
    s.Rs(D3DRENDERSTATE_CLIPPLANEENABLE, 0);

    P("   The near and far planes, and vertices past the viewport (0..64 is the target; -2..2 is asked for):\n");
    Boxed(s, "a square twice the viewport", [&] { return Square(s, 2); });
    Boxed(s, "the same, D3DDP_DONOTCLIP", [&] { return Square(s, 2, 0.5f, D3DDP_DONOTCLIP); });
    s.Rs(D3DRENDERSTATE_CLIPPING, FALSE);
    Boxed(s, "the same, CLIPPING off", [&] { return Square(s, 2); });
    Boxed(s, "at z -0.5, CLIPPING off", [&] { return Square(s, 0.5f, -0.5f); });
    Boxed(s, "at z 1.5, CLIPPING off", [&] { return Square(s, 0.5f, 1.5f); });
    s.Rs(D3DRENDERSTATE_CLIPPING, TRUE);
    Boxed(s, "at z -0.5", [&] { return Square(s, 0.5f, -0.5f); });
    Boxed(s, "at z 1.5", [&] { return Square(s, 0.5f, 1.5f); });
    Boxed(s, "at z -0.5, D3DDP_DONOTCLIP", [&] { return Square(s, 0.5f, -0.5f, D3DDP_DONOTCLIP); });
    Boxed(s, "transformed at z -0.5", [&] { return s.Quad(16, 16, 32, 32, 0xFFFFFFFF, 0, -0.5f); });
    Boxed(s, "transformed at z 1.5", [&] { return s.Quad(16, 16, 32, 32, 0xFFFFFFFF, 0, 1.5f); });
    // A floor through the near plane, its colours from red (behind) to green (far): down column 32.
    D3DMATRIX persp = id;  // (w = z; near 1, far 9)
    persp._34 = 1.0f, persp._44 = 0.0f, persp._33 = 9.0f / 8, persp._43 = -9.0f / 8;
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &persp);
    s.Viewport(0, 0, s.size);
    s.Clear();
    s.dev->BeginScene();
    const Lit floor[4] = {{-8, -0.75f, 8, 0xFF00FF00}, {8, -0.75f, 8, 0xFF00FF00}, {-8, -0.75f, -4, 0xFFFF0000}, {8, -0.75f, -4, 0xFFFF0000}};
    const HRESULT hr = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<Lit*>(floor), 4, 0);
    s.dev->EndScene();
    if (s.Read()) {
        P("    a floor from behind the eye to 8 away (0x%08lx), down column 32 from row 32:", hr);
        for (int y = 32; y < 64; y += 2) P(" %lx", g_picture.At(32, y));
        P("\n");
    }
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(&id));
}

// ---------------------------------------------------------------- lights and fog

struct NormalVertex {
    float x, y, z, nx, ny, nz;
    DWORD diffuse, specular;
};
const DWORD kNormalFvf = D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE | D3DFVF_SPECULAR;

void Lights(const Scene& s, bool) {
    const D3DMATRIX id = Identity();
    Transforms(s, id, id, id);
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    D3DMATERIAL7 mat = {};
    mat.diffuse.r = 0.5f, mat.diffuse.g = 0.5f, mat.diffuse.b = 0.5f, mat.diffuse.a = 0.5f;
    mat.ambient.r = mat.ambient.g = mat.ambient.b = 0.5f, mat.ambient.a = 0.25f;
    mat.specular.r = mat.specular.g = mat.specular.b = 1.0f, mat.specular.a = 0.75f;
    mat.emissive.r = 0.125f, mat.emissive.a = 1.0f;
    const auto light = [&](DWORD n, D3DLIGHTTYPE type, float r, float g, float b) {
        D3DLIGHT7 l = {};
        l.dltType = type;
        l.dcvDiffuse.r = r, l.dcvDiffuse.g = g, l.dcvDiffuse.b = b, l.dcvDiffuse.a = 1;
        l.dvDirection.z = 1;
        l.dvPosition.z = -1.5f;
        l.dvRange = 10, l.dvAttenuation0 = 1;
        s.dev->SetLight(n, &l);
        return l;
    };
    // A quad in the sheet's next cell, every corner's normal `n`, its colours 60a05030 and 90304050.
    Sheet sheet(s);
    const auto quad = [&](const char* name, float nx, float ny, float nz, DWORD fvf = kNormalFvf) {
        BYTE v[4 * sizeof(NormalVertex)];
        size_t size = 0;
        for (int i = 0; i < 4; i++) {
            BYTE* p = v + size;
            const float pos[3] = {i & 1 ? 1.0f : -1.0f, i & 2 ? -1.0f : 1.0f, 0.5f}, normal[3] = {nx, ny, nz};
            const DWORD diffuse = 0x60A05030, specular = 0x90304050;
            memcpy(p, pos, 12), p += 12;
            if (fvf & D3DFVF_NORMAL) memcpy(p, normal, 12), p += 12;
            if (fvf & D3DFVF_DIFFUSE) memcpy(p, &diffuse, 4), p += 4;
            if (fvf & D3DFVF_SPECULAR) memcpy(p, &specular, 4), p += 4;
            size = size_t(p - v);
        }
        sheet.CellViewport();
        const HRESULT hr = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, fvf, v, 4, 0);
        sheet.Done(hr, "%s", name);
    };
    const auto sources = [&](DWORD diffuse, DWORD specular, DWORD ambient, DWORD emissive) {
        s.Rs(D3DRENDERSTATE_DIFFUSEMATERIALSOURCE, diffuse);
        s.Rs(D3DRENDERSTATE_SPECULARMATERIALSOURCE, specular);
        s.Rs(D3DRENDERSTATE_AMBIENTMATERIALSOURCE, ambient);
        s.Rs(D3DRENDERSTATE_EMISSIVEMATERIALSOURCE, emissive);
    };
    const DWORD M = D3DMCS_MATERIAL, C1 = D3DMCS_COLOR1, C2 = D3DMCS_COLOR2;
    sources(M, M, M, M);
    s.dev->SetMaterial(&mat);
    char name[72];

    P("   A material of diffuse 0.5 (alpha 0.5), ambient 0.5, specular 1, emissive red 0.125:\n");
    sheet.Begin();
    s.Rs(D3DRENDERSTATE_AMBIENT, 0x00204060);
    quad("no light on, ambient 204060", 0, 0, -1);
    s.Rs(D3DRENDERSTATE_AMBIENT, 0);
    light(0, D3DLIGHT_DIRECTIONAL, 1, 0, 0);
    light(1, D3DLIGHT_DIRECTIONAL, 0, 0.5f, 0);
    light(2, D3DLIGHT_DIRECTIONAL, 0.5f, 0.5f, 0.5f);
    for (DWORD i = 0; i < 3; i++) {
        s.dev->LightEnable(i, TRUE);
        snprintf(name, sizeof(name), "lights 0 to %lu on", i);
        quad(name, 0, 0, -1);
    }
    quad("the same, the normal away", 0, 0, 1);
    quad("the same, the normal of length 2", 0, 0, -2);
    quad("the same, a normal of 0", 0, 0, 0);
    quad("the same, no normals", 0, 0, 0, D3DFVF_XYZ | D3DFVF_DIFFUSE | D3DFVF_SPECULAR);
    quad("the same, no colours", 0, 0, -1, D3DFVF_XYZ | D3DFVF_NORMAL);
    s.dev->LightEnable(1, FALSE);
    s.dev->LightEnable(2, FALSE);
    D3DLIGHT7 l = light(0, D3DLIGHT_DIRECTIONAL, 0.5f, 0.5f, 0.5f);
    l.dcvAmbient.r = 0.5f, l.dcvAmbient.g = 0.25f;
    s.dev->SetLight(0, &l);
    quad("the light's own ambient 0.5 0.25", 0, 0, -1);
    quad("the same, the normal away", 0, 0, 1);
    l = light(0, D3DLIGHT_DIRECTIONAL, -0.25f, 4, 0.5f);
    quad("a light of -0.25 4 0.5", 0, 0, -1);
    l = light(0, D3DLIGHT_DIRECTIONAL, 0.5f, 0.5f, 0.5f);
    s.Rs(D3DRENDERSTATE_AMBIENT, 0x00808080);
    static const struct {
        const char* name;
        DWORD d, sp, a, e;
    } kSources[] = {{"ambient from COLOR1", M, M, C1, M}, {"ambient from COLOR2", M, M, C2, M}, {"emissive from COLOR1", M, M, M, C1},
                    {"emissive from COLOR2", M, M, M, C2}, {"diffuse from COLOR1", C1, M, M, M}, {"diffuse from COLOR2", C2, M, M, M},
                    {"all from COLOR1", C1, C1, C1, C1}};
    for (const auto& k : kSources) {
        sources(k.d, k.sp, k.a, k.e);
        quad(k.name, 0, 0, -1);
        snprintf(name, sizeof(name), "%s, not in the vertex", k.name);
        quad(name, 0, 0, -1, D3DFVF_XYZ | D3DFVF_NORMAL);
    }
    sources(C1, C2, M, M);
    s.Rs(D3DRENDERSTATE_COLORVERTEX, FALSE);
    quad("COLORVERTEX off, diffuse from COLOR1", 0, 0, -1);
    s.Rs(D3DRENDERSTATE_COLORVERTEX, TRUE);
    s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);
    quad("LIGHTING off", 0, 0, -1);
    quad("LIGHTING off, no colours", 0, 0, -1, D3DFVF_XYZ | D3DFVF_NORMAL);
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    quad("LIGHTING off, SPECULARENABLE", 0, 0, -1);
    quad("LIGHTING off, SPECULARENABLE, no specular", 0, 0, -1, D3DFVF_XYZ | D3DFVF_NORMAL | D3DFVF_DIFFUSE);
    s.Viewport(0, 0, s.size);
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    sheet.Done(s.Quad(sheet.X(), sheet.Y(), 16, 16, 0x60A05030, 0x00102030), "LIGHTING on, transformed vertices 60a05030, 102030");
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_AMBIENT, 0);
    sheet.End();

    // The specular highlight as the normal turns away from the light and the eye.
    P("   The specular alone (material specular 1, a directional light of 1), the normal turned by 0, 5, 10, 15, 20, 30, 45, 60 degrees:\n");
    static const float kTurns[8][2] = {{0, 1}, {0.0871557f, 0.9961947f}, {0.1736482f, 0.9848078f}, {0.2588190f, 0.9659258f},
                                       {0.3420201f, 0.9396926f}, {0.5f, 0.8660254f}, {0.7071068f, 0.7071068f}, {0.8660254f, 0.5f}};
    sources(M, M, M, M);
    D3DMATERIAL7 shine = {};
    shine.specular.r = shine.specular.g = shine.specular.b = 1;
    l = light(0, D3DLIGHT_DIRECTIONAL, 1, 1, 1);
    l.dcvSpecular.r = l.dcvSpecular.g = l.dcvSpecular.b = 1;
    s.dev->SetLight(0, &l);
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    static const float kPowers[] = {0, 0.5f, 1, 4, 10, 50, 200};
    for (const bool local : {true, false}) {
        s.Rs(D3DRENDERSTATE_LOCALVIEWER, local);
        sheet.Begin();
        for (const float power : kPowers) {
            shine.power = power;
            s.dev->SetMaterial(&shine);
            for (const auto& t : kTurns) quad("", t[0], 0, -t[1]);
        }
        s.dev->EndScene();
        s.Viewport(0, 0, s.size);
        if (!s.Read()) break;
        for (int p = 0; p < 7; p++) {
            P("    power %g%s:", double(kPowers[p]), local ? "" : ", LOCALVIEWER off");
            for (int i = 0; i < 8; i++) P(" %lx", g_picture.At(i * 16 + 8, p * 16 + 8));
            P("\n");
        }
    }
    s.Rs(D3DRENDERSTATE_LOCALVIEWER, TRUE);
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    s.dev->SetMaterial(&mat);

    // A spotlight at a point as its axis turns away; a point light as it goes past its range.
    P("   A spotlight (material diffuse 0.5, light 1), 60 and 100 degrees, its axis turned by the same angles:\n");
    sheet.Begin();
    static const float kFalloffs[] = {0, 0.5f, 1, 2, 5};
    for (const float falloff : kFalloffs)
        for (const auto& t : kTurns) {
            l = light(0, D3DLIGHT_SPOT, 1, 1, 1);
            l.dvPosition.z = -1.5f;
            l.dvDirection.x = t[0], l.dvDirection.z = t[1];
            l.dvTheta = 1.04719755f, l.dvPhi = 1.74532925f, l.dvFalloff = falloff;
            s.dev->SetLight(0, &l);
            quad("", 0, 0, -1);
        }
    static const float kRanges[8] = {1, 1.9f, 2, 2.2f, 2.4f, 2.5f, 4, 100};
    for (const float range : kRanges) {
        l = light(0, D3DLIGHT_POINT, 1, 1, 1);
        l.dvRange = range;
        s.dev->SetLight(0, &l);
        quad("", 0, 0, -1);
    }
    for (const float range : kRanges) {  // (attenuations of 0: divided by nothing?)
        l = light(0, D3DLIGHT_POINT, 1, 1, 1);
        l.dvRange = range, l.dvAttenuation0 = 0;
        s.dev->SetLight(0, &l);
        quad("", 0, 0, -1);
    }
    s.dev->EndScene();
    s.Viewport(0, 0, s.size);
    if (s.Read()) {
        for (int f = 0; f < 7; f++) {
            if (f < 5) P("    falloff %g:", double(kFalloffs[f]));
            else P("    a point light 2 to 2.45 away (the middle 2), range 1 1.9 2 2.2 2.4 2.5 4 100%s:", f == 6 ? ", attenuations 0" : "");
            for (int i = 0; i < 8; i++) P(" %lx", g_picture.At(i * 16 + 8, f * 16 + 8) & 0xFFFFFF);
            P("\n");
        }
    }
    s.dev->LightEnable(0, FALSE);
    s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);

    // Vertex fog at the side of the view: by depth or by distance.
    P("   Vertex fog (ff0000 over ffffff, LINEAR from 1 to 5) of a square at z 2, 3 to 5 to the right:\n");
    D3DMATRIX persp = id;
    persp._11 = persp._22 = 0.4f, persp._34 = 1.0f, persp._44 = 0.0f, persp._33 = 100.0f / 99, persp._43 = -100.0f / 99;
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, &persp);
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGCOLOR, 0xFF0000);
    s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_LINEAR);
    s.Rs(D3DRENDERSTATE_FOGTABLESTART, Bits(1));
    s.Rs(D3DRENDERSTATE_FOGTABLEEND, Bits(5));
    for (const bool range : {false, true})
        for (const DWORD flags : {0ul, DWORD(D3DDP_DONOTCLIP)}) {
            s.Rs(D3DRENDERSTATE_RANGEFOGENABLE, range);
            s.Clear();
            s.dev->BeginScene();
            const Lit q[4] = {{3, 1, 2, 0xFFFFFFFF}, {5, 1, 2, 0xFFFFFFFF}, {3, -1, 2, 0xFFFFFFFF}, {5, -1, 2, 0xFFFFFFFF}};
            const HRESULT hr = s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_DIFFUSE, const_cast<Lit*>(q), 4, flags);
            s.dev->EndScene();
            if (!s.Read()) break;
            P("    RANGEFOGENABLE %d%s (0x%08lx), at pixels 103, 115, 127 of row 64: %lx %lx %lx\n", range, flags ? ", D3DDP_DONOTCLIP" : "", hr,
              g_picture.At(103, 64), g_picture.At(115, 64), g_picture.At(127, 64));
        }
    s.Rs(D3DRENDERSTATE_RANGEFOGENABLE, FALSE);
    // Both modes at once, and the factor of vertices that give their own while a mode is on.
    s.Rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_LINEAR);
    s.Rs(D3DRENDERSTATE_FOGTABLESTART, Bits(0));
    s.Clear();
    s.dev->BeginScene();
    Square(s, 2, 2);
    s.dev->EndScene();
    if (s.Read()) P("    FOGVERTEXMODE and FOGTABLEMODE both LINEAR, from 0 to 5: %lx\n", g_picture.At(64, 64));
    s.Rs(D3DRENDERSTATE_FOGTABLEMODE, D3DFOG_NONE);
    s.dev->SetTransform(D3DTRANSFORMSTATE_PROJECTION, const_cast<D3DMATRIX*>(&id));
    s.Clear();
    s.dev->BeginScene();
    s.Quad(0, 0, 32, 32, 0xFFFFFFFF, 0x80000000, 0.5f);
    s.dev->EndScene();
    if (s.Read()) P("    transformed vertices with a factor of 80, FOGVERTEXMODE LINEAR: %lx\n", g_picture.At(16, 16));
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
    s.Clear();
    s.dev->BeginScene();
    s.Quad(0, 0, 32, 32, 0xFF404040, 0x80004000, 0.5f);
    s.dev->EndScene();
    if (s.Read()) P("    404040 with a specular of 004000 and a factor of 80, no mode: %lx\n", g_picture.At(16, 16));
    s.Rs(D3DRENDERSTATE_SPECULARENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_FOGENABLE, FALSE);
}

// ---------------------------------------------------------------- vertex buffers

IDirect3DVertexBuffer7* Vertices(IDirect3D7* d3d, DWORD fvf, DWORD n, DWORD caps, HRESULT* hr) {
    D3DVERTEXBUFFERDESC d = {};
    d.dwSize = sizeof(d);
    d.dwCaps = D3DVBCAPS_SYSTEMMEMORY | caps;
    d.dwFVF = fvf;
    d.dwNumVertices = n;
    IDirect3DVertexBuffer7* vb = nullptr;
    *hr = d3d->CreateVertexBuffer(&d, &vb, 0);
    return vb;
}

void Dump(IDirect3DVertexBuffer7* vb, int n, int words) {
    void* p = nullptr;
    const HRESULT hr = vb->Lock(DDLOCK_READONLY | DDLOCK_WAIT, &p, nullptr);
    if (FAILED(hr)) {
        P(" (not locked: 0x%08lx)\n", hr);
        return;
    }
    for (int i = 0; i < n; i++) {
        P("\n       ");
        const auto* f = static_cast<const float*>(p) + i * words;
        const auto* w = static_cast<const DWORD*>(p) + i * words;
        for (int k = 0; k < words; k++) {
            if (k < 4) P(" %.5g", double(f[k]));
            else P(" %08lx", w[k]);
        }
    }
    P("\n");
    vb->Unlock();
}

void Processing(const Scene& s, bool) {
    IDirect3D7* d3d = nullptr;
    s.dev->GetDirect3D(&d3d);
    if (!d3d) return;
    const D3DMATRIX id = Identity();
    D3DMATRIX persp = id;  // (w = z; near 1, far 9)
    persp._34 = 1.0f, persp._44 = 0.0f, persp._33 = 9.0f / 8, persp._43 = -9.0f / 8;
    Transforms(s, id, id, persp);
    D3DMATERIAL7 mat = {};
    mat.diffuse.r = 0.5f, mat.diffuse.g = 0.75f, mat.diffuse.b = 1, mat.diffuse.a = 0.5f;
    s.dev->SetMaterial(&mat);
    D3DLIGHT7 l = {};
    l.dltType = D3DLIGHT_DIRECTIONAL;
    l.dcvDiffuse.r = l.dcvDiffuse.g = l.dcvDiffuse.b = 1;
    l.dvDirection.z = 1;
    s.dev->SetLight(0, &l);
    s.dev->LightEnable(0, TRUE);
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    HRESULT hr = 0;
    struct Source {
        float x, y, z, nx, ny, nz;
        DWORD c, sp;
        float u, v;
    };
    const DWORD fvf = kNormalFvf | D3DFVF_TEX1;
    IDirect3DVertexBuffer7* src = Vertices(d3d, fvf, 4, 0, &hr);
    if (!src) {
        P("    (no vertex buffer: 0x%08lx)\n", hr);
        d3d->Release();
        return;
    }
    void* p = nullptr;
    src->Lock(DDLOCK_WAIT, &p, nullptr);
    static const Source kSource[4] = {{0, 0, 2, 0, 0, -1, 0x11223344, 0x55667788, 0.25f, 0.5f},
                                      {1, 1, 4, 0, 0, 1, 0x11223344, 0x55667788, 0.25f, 0.5f},
                                      {5, 0, 1.5f, 0, 0, -1, 0x11223344, 0x55667788, 0.25f, 0.5f},
                                      {0.5f, 0.25f, -1, 0, 0, -1, 0x11223344, 0x55667788, 0.25f, 0.5f}};
    memcpy(p, kSource, sizeof(kSource));
    src->Unlock();
    P("   ProcessVertices of (0,0,2) (1,1,4) (5,0,1.5) (0.5,0.25,-1), near 1, far 9, a viewport of 64 (x y z rhw diffuse specular u v):\n");
    static const struct {
        const char* name;
        DWORD op;
        bool lit;
    } kOps[] = {{"TRANSFORM", D3DVOP_TRANSFORM, true},
                {"TRANSFORM CLIP", D3DVOP_TRANSFORM | D3DVOP_CLIP, true},
                {"TRANSFORM LIGHT", D3DVOP_TRANSFORM | D3DVOP_LIGHT, true},
                {"TRANSFORM CLIP LIGHT EXTENTS", D3DVOP_TRANSFORM | D3DVOP_CLIP | D3DVOP_LIGHT | D3DVOP_EXTENTS, true},
                {"TRANSFORM LIGHT, LIGHTING off", D3DVOP_TRANSFORM | D3DVOP_LIGHT, false},
                {"LIGHT alone", D3DVOP_LIGHT, true}};
    for (const auto& o : kOps) {
        IDirect3DVertexBuffer7* const dst = Vertices(d3d, kTlFvf, 4, 0, &hr);
        if (!dst) break;
        s.Rs(D3DRENDERSTATE_LIGHTING, o.lit);
        hr = dst->ProcessVertices(o.op, 0, 4, src, 0, s.dev, 0);
        P("    %s: 0x%08lx", o.name, hr);
        Dump(dst, 4, 8);
        s.dev->BeginScene();
        hr = s.dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, dst, 0, 3, 0);
        s.dev->EndScene();
        P("      DrawPrimitiveVB of it: 0x%08lx\n", hr);
        dst->Release();
    }
    s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
    s.Rs(D3DRENDERSTATE_FOGENABLE, TRUE);
    s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_LINEAR);
    s.Rs(D3DRENDERSTATE_FOGTABLESTART, Bits(1));
    s.Rs(D3DRENDERSTATE_FOGTABLEEND, Bits(5));
    if (IDirect3DVertexBuffer7* const dst = Vertices(d3d, kTlFvf, 4, 0, &hr)) {
        hr = dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_LIGHT, 0, 4, src, 0, s.dev, 0);
        P("    TRANSFORM LIGHT with vertex fog from 1 to 5: 0x%08lx", hr);
        Dump(dst, 4, 8);
        hr = dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 4, src, 0, s.dev, D3DPV_DONOTCOPYDATA);
        P("    TRANSFORM with D3DPV_DONOTCOPYDATA over it: 0x%08lx", hr);
        Dump(dst, 4, 8);
        hr = src->Optimize(s.dev, 0);
        P("    Optimize of the source: 0x%08lx; ProcessVertices from it: 0x%08lx", hr, dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 4, src, 0, s.dev, 0));
        P("; its Lock: 0x%08lx\n", src->Lock(DDLOCK_WAIT, &p, nullptr));
        dst->Release();
    }
    s.Rs(D3DRENDERSTATE_FOGENABLE, FALSE);
    s.Rs(D3DRENDERSTATE_FOGVERTEXMODE, D3DFOG_NONE);
    // A destination without colours, and one of untransformed vertices.
    for (const DWORD to : {DWORD(D3DFVF_XYZRHW), DWORD(D3DFVF_XYZRHW | D3DFVF_TEX1), DWORD(D3DFVF_XYZ | D3DFVF_DIFFUSE)}) {
        IDirect3DVertexBuffer7* const dst = Vertices(d3d, to, 4, 0, &hr);
        P("    into FVF %lx (0x%08lx):", to, hr);
        if (!dst) {
            P("\n");
            continue;
        }
        P(" 0x%08lx", dst->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_LIGHT, 0, 4, src, 0, s.dev, 0));
        Dump(dst, 1, to == D3DFVF_XYZRHW ? 4 : to & D3DFVF_TEX1 ? 6 : 4);
        dst->Release();
    }
    src->Release();
    s.dev->LightEnable(0, FALSE);
    s.Rs(D3DRENDERSTATE_LIGHTING, FALSE);

    P("   The same square, drawn each way (24,24-39,39 of 64; a colour of its own):\n");
    Transforms(s, id, id, id);
    Lit corners[6];
    for (int i = 0; i < 6; i++)
        corners[i] = {(i & 1) ? 0.25f : -0.25f, (i & 2) ? -0.25f : 0.25f, 0.5f, i < 4 ? 0xFF4080C0 : 0xFFFF0000};
    static WORD order[4] = {2, 0, 3, 1};
    D3DDRAWPRIMITIVESTRIDEDDATA sd = {};
    sd.position.lpvData = &corners[0].x, sd.position.dwStride = sizeof(Lit);
    sd.diffuse.lpvData = &corners[0].c, sd.diffuse.dwStride = sizeof(Lit);
    const DWORD litFvf = D3DFVF_XYZ | D3DFVF_DIFFUSE;
    Boxed(s, "DrawPrimitive", [&] { return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, litFvf, corners, 4, 0); });
    Boxed(s, "DrawIndexedPrimitive", [&] { return s.dev->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, litFvf, corners, 4, order, 4, 0); });
    Boxed(s, "DrawPrimitiveStrided", [&] { return s.dev->DrawPrimitiveStrided(D3DPT_TRIANGLESTRIP, litFvf, &sd, 4, 0); });
    Boxed(s, "DrawIndexedPrimitiveStrided", [&] { return s.dev->DrawIndexedPrimitiveStrided(D3DPT_TRIANGLESTRIP, litFvf, &sd, 4, order, 4, 0); });
    Boxed(s, "DrawIndexedPrimitive, an index past the vertices given (4 of them, index 4)", [&] {
        static WORD past[4] = {2, 0, 4, 1};
        return s.dev->DrawIndexedPrimitive(D3DPT_TRIANGLESTRIP, litFvf, corners, 4, past, 4, 0);
    });
    Boxed(s, "DrawPrimitive of 5 vertices as a triangle list", [&] { return s.dev->DrawPrimitive(D3DPT_TRIANGLELIST, litFvf, corners, 5, 0); });
    Boxed(s, "DrawPrimitive of 2 vertices as a strip", [&] { return s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, litFvf, corners, 2, 0); });
    if (IDirect3DVertexBuffer7* const vb = Vertices(d3d, litFvf, 6, 0, &hr)) {
        vb->Lock(DDLOCK_WAIT, &p, nullptr);
        memcpy(p, corners, sizeof(corners));
        vb->Unlock();
        Boxed(s, "DrawPrimitiveVB", [&] { return s.dev->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 0, 4, 0); });
        Boxed(s, "DrawIndexedPrimitiveVB", [&] { return s.dev->DrawIndexedPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 0, 4, order, 4, 0); });
        Boxed(s, "DrawPrimitiveVB while it is locked", [&] {
            vb->Lock(DDLOCK_WAIT, &p, nullptr);
            const HRESULT drawn = s.dev->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 0, 4, 0);
            vb->Unlock();
            return drawn;
        });
        Boxed(s, "DrawPrimitiveVB past its end", [&] { return s.dev->DrawPrimitiveVB(D3DPT_TRIANGLESTRIP, vb, 4, 4, 0); });
        vb->Release();
    }
    s.dev->EndScene();
    const HRESULT r[4] = {Square(s, 0.25f), s.dev->EndScene(), s.dev->BeginScene(), s.dev->BeginScene()};
    s.dev->EndScene();
    P("    outside a scene: DrawPrimitive 0x%08lx, EndScene again 0x%08lx, BeginScene 0x%08lx, twice 0x%08lx\n", r[0], r[1], r[2], r[3]);
    d3d->Release();
}

// ---------------------------------------------------------------- state blocks, spheres, GetInfo

void Blocks(const Scene& s, bool) {
    static const struct {
        const char* name;
        D3DSTATEBLOCKTYPE type;
    } kTypes[] = {{"ALL", D3DSBT_ALL}, {"PIXELSTATE", D3DSBT_PIXELSTATE}, {"VERTEXSTATE", D3DSBT_VERTEXSTATE}};
    for (const auto& t : kTypes) {
        // Everything set to one value, taken into the block, set to another, applied: what came back.
        const D3DMATRIX one = Moved(1, 0, 0), two = Moved(2, 0, 0);
        const auto set = [&](bool first) {
            for (DWORD i = 1; i < 153; i++) {
                DWORD v;
                if (SUCCEEDED(s.dev->GetRenderState(D3DRENDERSTATETYPE(i), &v))) s.dev->SetRenderState(D3DRENDERSTATETYPE(i), first ? 1 : 2);
            }
            for (DWORD i = 1; i < 25; i++) s.dev->SetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(i), first ? 1 : 2);
            D3DMATRIX m = first ? one : two;
            for (const DWORD k : {1ul, 2ul, 3ul, 4ul, 5ul, 6ul, 16ul}) s.dev->SetTransform(D3DTRANSFORMSTATETYPE(k), &m);
            D3DVIEWPORT7 vp = {0, 0, first ? 10ul : 20ul, 10, 0, 1};
            s.dev->SetViewport(&vp);
            D3DMATERIAL7 mat = {};
            mat.power = first ? 1.0f : 2.0f;
            s.dev->SetMaterial(&mat);
            D3DLIGHT7 l = {};
            l.dltType = D3DLIGHT_DIRECTIONAL, l.dvDirection.z = 1, l.dvRange = first ? 1.0f : 2.0f;
            s.dev->SetLight(0, &l);
            s.dev->LightEnable(0, first);
            float plane[4] = {first ? 1.0f : 2.0f, 0, 0, 0};
            s.dev->SetClipPlane(0, plane);
        };
        set(true);
        DWORD block = 0;
        const HRESULT made = s.dev->CreateStateBlock(t.type, &block);
        set(false);
        const HRESULT applied = s.dev->ApplyStateBlock(block);
        P("    D3DSBT_%s: CreateStateBlock 0x%08lx, ApplyStateBlock 0x%08lx; back:\n      render states", t.name, made, applied);
        for (DWORD i = 1; i < 153; i++) {
            DWORD v = 0;
            if (SUCCEEDED(s.dev->GetRenderState(D3DRENDERSTATETYPE(i), &v)) && v == 1) P(" %lu", i);
        }
        P("\n      stage states");
        for (DWORD i = 1; i < 25; i++) {
            DWORD v = 0;
            s.dev->GetTextureStageState(0, D3DTEXTURESTAGESTATETYPE(i), &v);
            if (v == 1) P(" %lu", i);
        }
        P("\n      transforms");
        for (const DWORD k : {1ul, 2ul, 3ul, 4ul, 5ul, 6ul, 16ul}) {
            D3DMATRIX m = {};
            s.dev->GetTransform(D3DTRANSFORMSTATETYPE(k), &m);
            if (m._41 == 1) P(" %lu", k);
        }
        D3DVIEWPORT7 vp = {};
        s.dev->GetViewport(&vp);
        D3DMATERIAL7 mat = {};
        s.dev->GetMaterial(&mat);
        D3DLIGHT7 l = {};
        s.dev->GetLight(0, &l);
        BOOL on = FALSE;
        s.dev->GetLightEnable(0, &on);
        float plane[4] = {};
        s.dev->GetClipPlane(0, plane);
        P("; viewport %s, material %s, light %s, light's enable %s, clip plane %s\n", vp.dwWidth == 10 ? "yes" : "no", mat.power == 1 ? "yes" : "no",
          l.dvRange == 1 ? "yes" : "no", on ? "yes" : "no", plane[0] == 1 ? "yes" : "no");
        if (SUCCEEDED(made)) {
            set(true);
            const HRESULT r[4] = {s.dev->CaptureStateBlock(block), s.dev->DeleteStateBlock(block), s.dev->DeleteStateBlock(block),
                                  s.dev->ApplyStateBlock(block)};  // (in this order, as a call's arguments needn't be)
            P("      CaptureStateBlock 0x%08lx, DeleteStateBlock 0x%08lx, again 0x%08lx, ApplyStateBlock then 0x%08lx\n", r[0], r[1], r[2], r[3]);
        }
    }
    // Recorded: do the calls reach the device meanwhile?
    s.Rs(D3DRENDERSTATE_ALPHAREF, 5);
    P("    BeginStateBlock 0x%08lx", s.dev->BeginStateBlock());
    s.Rs(D3DRENDERSTATE_ALPHAREF, 9);
    DWORD v = 0, block = 0;
    s.dev->GetRenderState(D3DRENDERSTATE_ALPHAREF, &v);
    P("; ALPHAREF 5 set to 9 meanwhile reads %lu", v);
    const HRESULT again = s.dev->BeginStateBlock(), ended = s.dev->EndStateBlock(&block);
    P("; BeginStateBlock again 0x%08lx, EndStateBlock 0x%08lx", again, ended);
    s.dev->GetRenderState(D3DRENDERSTATE_ALPHAREF, &v);
    P("; then %lu", v);
    P(", applied (0x%08lx)", s.dev->ApplyStateBlock(block));
    s.dev->GetRenderState(D3DRENDERSTATE_ALPHAREF, &v);
    const HRESULT none = s.dev->EndStateBlock(&block), zero = s.dev->ApplyStateBlock(0);
    P(" %lu; EndStateBlock without a begin 0x%08lx; ApplyStateBlock(0) 0x%08lx\n", v, none, zero);
}

void Spheres(const Scene& s, bool) {
    const D3DMATRIX id = Identity();
    D3DMATRIX persp = id;  // (w = z; near 1, far 9)
    persp._34 = 1.0f, persp._44 = 0.0f, persp._33 = 9.0f / 8, persp._43 = -9.0f / 8;
    s.Viewport(0, 0, s.size);
    float plane[4] = {0, 1, 0, 0};
    s.dev->SetClipPlane(0, plane);
    static D3DVECTOR centres[] = {{0, 0, 5}, {0, 0, 1}, {0, 0, 9}, {0, 0, 0}, {0, 0, 20}, {5, 0, 5}, {-5, 0, 5}, {0, 5, 5}, {0, -5, 5}, {8, 0, 5}, {0, -0.5f, 0.5f}, {0, 0, 5}};
    static D3DVALUE radii[] = {1, 0.5f, 0.5f, 0.5f, 1, 0.5f, 0.5f, 0.5f, 0.5f, 1, 0.25f, 30};
    for (int way = 0; way < 3; way++) {
        Transforms(s, id, id, way ? persp : id);
        s.Rs(D3DRENDERSTATE_CLIPPLANEENABLE, way == 2);
        DWORD out[12] = {};
        const HRESULT hr = s.dev->ComputeSphereVisibility(centres, radii, 12, 0, out);
        P("    ComputeSphereVisibility, %s (0x%08lx):", way == 0 ? "no projection" : way == 1 ? "near 1, far 9" : "and the plane y >= 0", hr);
        for (const DWORD o : out) P(" %lx", o);
        P("\n");
    }
    D3DMATRIX twice = id;
    twice._11 = 2, twice._22 = 3, twice._33 = 0.5f;
    Transforms(s, twice, id, persp);
    s.Rs(D3DRENDERSTATE_CLIPPLANEENABLE, 0);
    DWORD out[12] = {};
    const HRESULT hr = s.dev->ComputeSphereVisibility(centres, radii, 12, 0, out);
    P("    the same through a world scaled by 2, 3, 0.5 (0x%08lx):", hr);
    for (const DWORD o : out) P(" %lx", o);
    P("\n    GetInfo:");
    for (DWORD i = 0; i < 6; i++) {
        DWORD info[64] = {};
        P(" %lu 0x%08lx", i, s.dev->GetInfo(i, info, sizeof(info)));
    }
    DWORD info[64] = {};
    P("; D3DDEVINFOID_D3DTEXTUREMANAGER of 4 bytes 0x%08lx\n", s.dev->GetInfo(D3DDEVINFOID_D3DTEXTUREMANAGER, info, 4));
}

}  // namespace

void DrawnBlends(IDirectDraw7* dd) {
    EachDevice7(dd, "Vertex blending (Direct3D 7)", 64, false, Blends);
    EachDevice7(dd, "Clip planes and clipping (Direct3D 7)", 64, false, Clips);
}
// Asked after the first answers: what the lights do once a state they were prepared with changes, and the
// arguments past what Windows' code has room for, the ones it crashed on last.
void LightsAgain(IDirectDraw7* dd) {
    EachDevice7(dd, "The specular again (Direct3D 7)", 128, false, [](const Scene& s, bool) {
        const D3DMATRIX id = Identity();
        Transforms(s, id, id, id);
        s.Rs(D3DRENDERSTATE_LIGHTING, TRUE);
        s.Rs(D3DRENDERSTATE_SPECULARENABLE, TRUE);
        s.Rs(D3DRENDERSTATE_SPECULARMATERIALSOURCE, D3DMCS_MATERIAL);
        D3DLIGHT7 l = {};
        l.dltType = D3DLIGHT_DIRECTIONAL;
        l.dcvSpecular.r = l.dcvSpecular.g = l.dcvSpecular.b = 1;
        D3DMATERIAL7 shine = {};
        shine.specular.r = shine.specular.g = shine.specular.b = 1;
        static const float kTurns[6][2] = {{0, 1}, {0.1736482f, 0.9848078f}, {0.3420201f, 0.9396926f}, {0.5f, 0.8660254f}, {0.7071068f, 0.7071068f}, {0.8660254f, 0.5f}};
        // Each row: the light set after LOCALVIEWER or before it, its direction, the material's power.
        static const struct {
            const char* name;
            bool local, after;
            float x, z, power;
        } kRows[] = {{"power 0, none before it", true, true, 0, 1, 0},
                     {"LOCALVIEWER, power 10", true, true, 0, 1, 10},
                     {"the same, then power 0", true, false, 0, 1, 0},
                     {"LOCALVIEWER off, the light set after, power 10", false, true, 0, 1, 10},
                     {"the same, the light from the left", false, true, 0.7071068f, 0.7071068f, 10},
                     {"the same, LOCALVIEWER on, the light not set again", true, false, 0.7071068f, 0.7071068f, 10},
                     {"the same, set again", true, true, 0.7071068f, 0.7071068f, 10},
                     {"the same, LOCALVIEWER off, the light not set again", false, false, 0.7071068f, 0.7071068f, 10}};
        P("   The specular alone, the normal turned by 0, 10, 20, 30, 45, 60 degrees:\n");
        for (const auto& r : kRows) {
            s.Rs(D3DRENDERSTATE_LOCALVIEWER, r.local);
            if (r.after) {
                l.dvDirection.x = r.x, l.dvDirection.z = r.z;
                s.dev->SetLight(0, &l);
                s.dev->LightEnable(0, TRUE);
            }
            shine.power = r.power;
            s.dev->SetMaterial(&shine);
            Sheet sheet(s);
            sheet.Begin();
            for (const auto& t : kTurns) {
                float v[4][6];
                for (int i = 0; i < 4; i++) {
                    const float one[6] = {i & 1 ? 1.0f : -1.0f, i & 2 ? -1.0f : 1.0f, 0.5f, t[0], 0, -t[1]};
                    memcpy(v[i], one, sizeof(one));
                }
                sheet.CellViewport();
                sheet.Done(s.dev->DrawPrimitive(D3DPT_TRIANGLESTRIP, D3DFVF_XYZ | D3DFVF_NORMAL, v, 4, 0), " ");
            }
            s.dev->EndScene();
            s.Viewport(0, 0, s.size);
            if (!s.Read()) break;
            P("    %-52s", r.name);
            for (int i = 0; i < 6; i++) P(" %lx", g_picture.At(i * 16 + 8, 8) & 0xFFFFFF);
            P("\n");
        }
    });
}
void OddArguments(IDirectDraw7* dd) {
    EachDevice7(dd, "Arguments out of range (Direct3D 7)", 64, false, [](const Scene& s, bool) {
        const float slant[4] = {1, 1, 0, 0};
        Boxed(s, "transformed with rhw -1", [&] { return s.Quad(16, 16, 32, 32, 0xFFFFFFFF, 0, 0.5f, -1.0f); });
        Boxed(s, "transformed with rhw 0", [&] { return s.Quad(16, 16, 32, 32, 0xFFFFFFFF, 0, 0.5f, 0.0f); });
        for (const DWORD n : {6ul, 31ul, 32ul}) {
            P("    SetClipPlane %lu:", n);
            P(" 0x%08lx\n", s.dev->SetClipPlane(n, const_cast<float*>(slant)));
            Boxed(s, "a square after it", [&] { return s.Quad(16, 16, 32, 32, 0xFFFFFFFF, 0); });
        }
    });
}
void DrawnLights(IDirectDraw7* dd) { EachDevice7(dd, "More lights and vertex fog (Direct3D 7)", 128, true, Lights); }
void VertexProcessing(IDirectDraw7* dd) { EachDevice7(dd, "ProcessVertices, and each way to draw (Direct3D 7)", 64, false, Processing); }
void StateBlocks(IDirectDraw7* dd) {
    EachDevice7(dd, "State blocks (Direct3D 7)", 32, false, Blocks);
    EachDevice7(dd, "Spheres and GetInfo (Direct3D 7)", 32, false, Spheres);
}
// What may well end the process: vertices processed that are transformed already, and into a
// buffer made not to be clipped.
void VertexProcessingOdd(IDirectDraw7* dd) {
    EachDevice7(dd, "ProcessVertices where Windows' code checks nothing (Direct3D 7)", 64, false, [](const Scene& s, bool) {
        IDirect3D7* d3d = nullptr;
        s.dev->GetDirect3D(&d3d);
        HRESULT hr = 0;
        IDirect3DVertexBuffer7* const src = Vertices(d3d, kTlFvf, 3, 0, &hr);
        IDirect3DVertexBuffer7* const dst = Vertices(d3d, kTlFvf, 3, 0, &hr);
        IDirect3DVertexBuffer7* const loose = Vertices(d3d, kTlFvf, 3, D3DVBCAPS_DONOTCLIP, &hr);
        IDirect3DVertexBuffer7* const plain = Vertices(d3d, D3DFVF_XYZ | D3DFVF_DIFFUSE, 3, 0, &hr);
        void* p = nullptr;
        if (src && dst && loose && plain) {
            src->Lock(DDLOCK_WAIT, &p, nullptr);
            for (int i = 0; i < 3; i++) static_cast<Tl*>(p)[i] = {float(i) * 10 + 1, 2, 0.5f, 0.5f, 0x11223344, 0x55667788, 0.25f, 0.5f};
            src->Unlock();
            plain->Lock(DDLOCK_WAIT, &p, nullptr);
            for (int i = 0; i < 3; i++) static_cast<Lit*>(p)[i] = {float(i) - 0.5f, 0.25f, 0.5f, 0x11223344};
            plain->Unlock();
            P("    from transformed vertices (1,2,0.5,0.5)...: ");
            P("0x%08lx", dst->ProcessVertices(D3DVOP_TRANSFORM, 0, 3, src, 0, s.dev, 0));
            Dump(dst, 3, 8);
            P("    TRANSFORM CLIP into a buffer of D3DVBCAPS_DONOTCLIP: ");
            P("0x%08lx", loose->ProcessVertices(D3DVOP_TRANSFORM | D3DVOP_CLIP, 0, 3, plain, 0, s.dev, 0));
            Dump(loose, 3, 8);
            s.dev->BeginScene();
            P("    DrawPrimitiveVB of that: ");
            P("0x%08lx\n", s.dev->DrawPrimitiveVB(D3DPT_TRIANGLELIST, loose, 0, 3, 0));
            s.dev->EndScene();
        }
        for (IDirect3DVertexBuffer7* vb : {src, dst, loose, plain})
            if (vb) vb->Release();
        d3d->Release();
    });
}
