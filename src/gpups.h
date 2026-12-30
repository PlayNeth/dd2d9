// gpups: the fixed pixel pipeline as a ps_2_0 shader made from the game's state (gpups.cpp).
#pragma once

#include <d3d9.h>

#include <cstdint>
#include <vector>

namespace dd2d9 {

// The stages a shader can read a texture in (its temporaries' limit, see gpups.cpp).
constexpr unsigned kMaxTexStages = 5;

// What a shader is made from: zeroed, then filled (it is compared and hashed bytewise).
struct PsKey {
    struct Stage {
        uint8_t colorOp, colorArg1, colorArg2, alphaOp, alphaArg1, alphaArg2;
        uint8_t texType;    // the sampler's: 0 none read, 2 2D, 3 cube, 4 volume
        uint8_t coord;      // the texture coordinates' register it reads (t0..t7)
        uint8_t projected;  // 0, or the coordinate it is divided by: 1 y, 2 z, 3 w
        uint8_t pal;        // an 8-bit texture as indices and palette (sampler 8 + s): 1 point, 2 bilinear
        uint8_t pad[2];
        bool UsesTexture() const;  // an op reads its texture (and the stage has one or not)
    };
    Stage st[8];
    uint8_t stages;    // before the first colour op DISABLE
    uint8_t specular;  // SPECULARENABLE
    uint8_t fogTable;  // table fog done here (t7: z and w in clip space)
    uint8_t fogMode;   // D3DFOG_LINEAR, EXP, EXP2
    uint8_t fogW;      // from w (a perspective projection), else z
    uint8_t alphaFunc;  // the alpha test done here (D3DCMP_LESS to GREATEREQUAL), or 0
    uint8_t pad[2];
};

// The shader's tokens; false where it is past ps_2_0's limits.
bool BuildPs(const PsKey& key, std::vector<DWORD>* code);

// gpu2d's stretched blits: the source looked up through a column map and a row map (gpups.cpp).
void BuildStretchPs(std::vector<DWORD>* code);

// Overlays and YUV video blits (gpups.cpp).
void BuildOverlayPs(bool yuv, std::vector<DWORD>* code);
void BuildYuvBlitPs(bool stretched, bool keyed, std::vector<DWORD>* code);

}  // namespace dd2d9
