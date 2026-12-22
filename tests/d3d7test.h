// d3d7test: what its files share (d3d7test.cpp has WinMain, the setup and the order of the checks).
#pragma once
#include "testutil_dd.h"

#include <d3d.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

// A transformed vertex with a colour and texture coordinates (D3DFVF_XYZRHW | D3DFVF_DIFFUSE |
// D3DFVF_TEX1).
struct TV {
    float x, y, z, rhw;
    DWORD c;
    float u, v;
};

// A setting of dd2d9.ini that is on unless it says off.
bool SettingOn(const char* name);

// A plain 64x64 texture Direct3D can draw into, in the display's format.
DDSURFACEDESC2 TargetDesc();
// A plain texture of so many bits (SetFormat's formats).
DDSURFACEDESC2 TextureDesc(int w, int h, int bpp, bool alpha = false);

// The test: an exclusive mode of w x h x bpp with a flip chain, a Direct3D 7 device on its back
// buffer, and the checks. They run in Run's order, one after another on the same device: what
// one leaves (render states, the picture in the back buffer) the next one starts from.
struct D3d7Test {
    int w, h, bpp;
    HWND hwnd = nullptr;
    IDirectDraw7* dd = nullptr;
    IDirectDrawSurface7 *front = nullptr, *back = nullptr;
    IDirect3D7* d3d = nullptr;
    IDirect3DDevice7* dev = nullptr;
    D3DVIEWPORT7 vp = {};  // the whole back buffer

    int Run();

private:
    bool Open();  // (false: something needed couldn't be made)
    void Close();

    // Helpers: a surface's pixel and the back buffer's, as 0xRRGGBB.
    DWORD PixelOf(IDirectDrawSurface7* s, int x, int y);
    DWORD Pixel(int x, int y) { return PixelOf(back, x, y); }
    // A 64x64 target cleared red, its left half drawn green; the back buffer the target again after.
    void DrawInto(IDirectDrawSurface7* target);
    // The texture drawn at the top left of a black back buffer, 128x128.
    void DrawWith(IDirectDrawSurface7* texture);
    // A transformed square of one depth, rhw and colour (in a scene already begun).
    void Square(float x0, float y0, float x1, float y1, float z, float rhw, DWORD c);
    IDirectDrawSurface7* MakeTexture(const DDPIXELFORMAT& pf, DWORD caps, DWORD caps2);
    DWORD ShowTexture(IDirectDrawSurface7* tex, bool blend, DWORD colourOp);
    // Whether the Z buffer can be read and written through DirectDraw here.
    bool DepthReadable();

    // Textures (d3d7test_texture.cpp).
    void RenderToTexture();
    void ColourKeyedTarget(IDirectDrawSurface7* tex);
    void LargerViewport();
    void TargetBlitted();
    void MipmappedTarget();
    void CheckerTexture();
    void SquashedStripes();
    void AlphaPalette();
    void CutOutSprite();
    void PalettizedFormat();
    void BumpMaps();
    void TextureFormats();
    void LuminanceTexture();
    void LuminanceAlphaTexture();
    void LuminanceAlpha4Texture();
    void AlphaTexture();
    void ClearedTargets();
    void PalettizedTextures();
    void LoadPalettized();
    void CubeMap();

    // Vertices (d3d7test_vertex.cpp).
    void NineLights();
    void TenLights();
    void ValidateDevice();
    void ClipStatus();
    void VertexBuffers();
    void ProcessedVertices();
    void RewrittenVertexBuffer();
    void OptimizedVertexBuffer();
    void LitVariants();

    // Drawing and depth (d3d7test.cpp).
    void AdditivePasses();
    void SlantedEdge();
    void Drawn2dKept();
    void ZeroRhw();
    void UnusedVertex();
    void DepthPastOne();
    void Edge2d();
    void DepthBuffer();
    void FloorCutTwoWays(bool wcap);
    void HugeRhw();
    void DepthFill(IDirectDrawSurface7* zbuf);
    void TwoDepthBuffers(const DDSURFACEDESC2& zd);
    void WeaponAndHud();
    void WeaponAndHudProjected();
    void BothVertexKinds();
    void LightsOnFloor();
    void LockedDepth(IDirectDrawSurface7* zbuf);
    void PastDepthRange(IDirectDrawSurface7* zbuf);
    void LabelDepth();
    void LockedAfterFlip();
    void Frames();
};
