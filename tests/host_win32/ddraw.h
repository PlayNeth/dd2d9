// Minimal DirectDraw struct/flag stub for native Linux ASan+UBSan testing of dd2d9's pixel/blit cores.
#pragma once
#include "windows.h"

#define DDPF_ALPHAPIXELS        0x00000001u
#define DDPF_ALPHA              0x00000002u
#define DDPF_FOURCC             0x00000004u
#define DDPF_PALETTEINDEXED4    0x00000008u
#define DDPF_PALETTEINDEXED8    0x00000020u
#define DDPF_RGB                0x00000040u
#define DDPF_ZBUFFER            0x00000400u
#define DDPF_PALETTEINDEXED1    0x00000800u
#define DDPF_PALETTEINDEXED2    0x00001000u
#define DDPF_STENCILBUFFER      0x00004000u
#define DDPF_LUMINANCE          0x00020000u
#define DDPF_BUMPLUMINANCE      0x00040000u
#define DDPF_BUMPDUDV           0x00080000u

#define DDSD_CAPS               0x00000001u
#define DDSD_HEIGHT             0x00000002u
#define DDSD_WIDTH              0x00000004u
#define DDSD_PITCH              0x00000008u
#define DDSD_BACKBUFFERCOUNT    0x00000020u
#define DDSD_ZBUFFERBITDEPTH    0x00000040u
#define DDSD_ALPHABITDEPTH      0x00000080u
#define DDSD_LPSURFACE          0x00000800u
#define DDSD_PIXELFORMAT        0x00001000u
#define DDSD_CKDESTOVERLAY      0x00002000u
#define DDSD_CKDESTBLT          0x00004000u
#define DDSD_CKSRCOVERLAY       0x00008000u
#define DDSD_CKSRCBLT           0x00010000u
#define DDSD_MIPMAPCOUNT        0x00020000u
#define DDSD_REFRESHRATE        0x00040000u
#define DDSD_LINEARSIZE         0x00080000u
#define DDSD_TEXTURESTAGE       0x00100000u
#define DDSD_FVF                0x00200000u
#define DDSD_SRCVBHANDLE        0x00400000u
#define DDSD_DEPTH              0x00800000u

#define DDSCAPS_ZBUFFER         0x00020000u

struct DDCOLORKEY { DWORD dwColorSpaceLowValue, dwColorSpaceHighValue; };
struct DDSCAPS { DWORD dwCaps; };
struct DDSCAPS2 { DWORD dwCaps, dwCaps2, dwCaps3, dwCaps4; };

struct DDPIXELFORMAT {
    DWORD dwSize, dwFlags, dwFourCC;
    union { DWORD dwRGBBitCount; DWORD dwYUVBitCount; DWORD dwZBufferBitDepth; DWORD dwAlphaBitDepth; DWORD dwLuminanceBitCount; DWORD dwBumpBitCount; };
    union { DWORD dwRBitMask; DWORD dwYBitMask; DWORD dwStencilBitDepth; DWORD dwLuminanceBitMask; DWORD dwBumpDuBitMask; };
    union { DWORD dwGBitMask; DWORD dwUBitMask; DWORD dwZBitMask; DWORD dwBumpDvBitMask; };
    union { DWORD dwBBitMask; DWORD dwVBitMask; DWORD dwStencilBitMask; DWORD dwBumpLuminanceBitMask; };
    union { DWORD dwRGBAlphaBitMask; DWORD dwYUVAlphaBitMask; DWORD dwLuminanceAlphaBitMask; DWORD dwRGBZBitMask; DWORD dwYUVZBitMask; };
};

struct DDSURFACEDESC {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    union { LONG lPitch; DWORD dwLinearSize; };
    DWORD dwBackBufferCount;
    union { DWORD dwMipMapCount; DWORD dwZBufferBitDepth; DWORD dwRefreshRate; };
    DWORD dwAlphaBitDepth, dwReserved;
    DWORD lpSurface;
    DDCOLORKEY ddckCKDestOverlay, ddckCKDestBlt, ddckCKSrcOverlay, ddckCKSrcBlt;
    DDPIXELFORMAT ddpfPixelFormat;
    DDSCAPS ddsCaps;
};

struct DDSURFACEDESC2 {
    DWORD dwSize, dwFlags, dwHeight, dwWidth;
    union { LONG lPitch; DWORD dwLinearSize; };
    union { DWORD dwBackBufferCount; DWORD dwDepth; };
    union { DWORD dwMipMapCount; DWORD dwRefreshRate; DWORD dwSrcVBHandle; };
    DWORD dwAlphaBitDepth, dwReserved;
    DWORD lpSurface;
    union { DDCOLORKEY ddckCKDestOverlay; DWORD dwEmptyFaceColor; };
    DDCOLORKEY ddckCKDestBlt, ddckCKSrcOverlay, ddckCKSrcBlt;
    union { DDPIXELFORMAT ddpfPixelFormat; DWORD dwFVF; };
    DDSCAPS2 ddsCaps;
    DWORD dwTextureStage;
};

struct DDBLTFX { DWORD dwSize; };
struct DDGAMMARAMP { WORD red[256], green[256], blue[256]; };
