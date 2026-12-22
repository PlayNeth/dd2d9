// Direct3D's GPU copies: the Direct3D 9 formats of surfaces and textures, and pixels between
// the CPU copies and the GPU's (gpuformat.cpp). Private to the Direct3D 9 side.
#pragma once
#include "convert.h"
#include "objects.h"

#include <d3d9.h>

#include <algorithm>
#include <cstring>
#include <vector>

namespace dd2d9 {

D3DFORMAT NativeFormat(const Format& f);
bool IsRenderTargetFormat(D3DFORMAT f);
void RowToGpu(const Buffer* b, int y, uint8_t* dst, const RowConverter* conv);
// A palettized render target: Direct3D 9 draws in X8R8G8B8, and each pixel read back
// becomes the palette's entry for its colour: the exact one when the palette has it (the
// lowest), else the nearest (by RGB distance, cached per 15-bit colour). Every pixel of the
// frame is looked up (under g_lock, by the presenter, for an 8-bit primary Direct3D drew
// into): the exact colours are an open-addressed table, a few times faster than a
// std::unordered_map (640x480: 0.7 ms rather than 5.5).
struct PaletteMap {
    PALETTEENTRY pal[256] = {};
    bool valid = false;
    unsigned version = 0;  // counts the palettes it has had (a GPU copy made through it is current while equal)
    static constexpr uint32_t kSlots = 1024, kEmpty = 0xFFFFFFFF;  // (no colour is: 24 bits)
    uint32_t slotRgb[kSlots];
    uint8_t slotIndex[kSlots];
    int16_t rg[512], bz[512];      // each entry's red and green, and its blue and 0 (Nearest's pairs)
    std::vector<int16_t> nearest;  // 32768 entries, -1 until computed
    static uint32_t Slot(uint32_t rgb) { return (rgb * 0x9E3779B1u) >> 22; }
    // The 15-bit colour a 24-bit one is in (its channels' top five bits).
    static uint32_t Bucket(uint32_t rgb) { return ((rgb >> 9) & 0x7C00) | ((rgb >> 6) & 0x3E0) | ((rgb >> 3) & 0x1F); }
    void Set(const PALETTEENTRY* p) {
        if (valid && !memcmp(pal, p, sizeof(pal))) return;
        memcpy(pal, p, sizeof(pal));
        valid = true;
        version++;
        std::fill(slotRgb, slotRgb + kSlots, kEmpty);
        for (int i = 255; i >= 0; i--) {  // (from the top: the lowest entry of a colour stays)
            const uint32_t rgb = (uint32_t(p[i].peRed) << 16) | (uint32_t(p[i].peGreen) << 8) | p[i].peBlue;
            uint32_t k = Slot(rgb);
            while (slotRgb[k] != kEmpty && slotRgb[k] != rgb) k = (k + 1) % kSlots;
            slotRgb[k] = rgb;
            slotIndex[k] = uint8_t(i);
        }
        BuildPaletteSearch(p, rg, bz);
        nearest.assign(32768, -1);
    }
    uint8_t Index(uint32_t argb) {
        const uint32_t rgb = argb & 0xFFFFFF;
        for (uint32_t k = Slot(rgb); slotRgb[k] != kEmpty; k = (k + 1) % kSlots)
            if (slotRgb[k] == rgb) return slotIndex[k];
        const uint32_t key = Bucket(rgb);
        if (nearest[key] < 0) nearest[key] = Nearest(key);
        return uint8_t(nearest[key]);
    }
    // The entry nearest the centre of 15-bit colour `key` (squared RGB distance, the lowest
    // entry on a tie): the same answer whatever colour of it comes first (gpuformat.cpp).
    int16_t Nearest(uint32_t key) const;
    // Every 15-bit colour's, for a GPU copy of the mapping (gputex.cpp).
    void FillNearest() {
        for (uint32_t k = 0; k < 32768; k++)
            if (nearest[k] < 0) nearest[k] = Nearest(k);
    }
};

void RowFromGpu(Buffer* b, int y, const uint8_t* src, bool convert, PaletteMap* pal, const RowPacker* packer);
void ZBits(const Format& f, DWORD* mask, DWORD* shift, DWORD* maxv);
float ZToFloat(const Format& f, DWORD v);
D3DFORMAT DepthFormat(const Format& f);
void WriteLevel(const Buffer* b, const D3DLOCKED_RECT& lr, const PALETTEENTRY* entries, bool convert, bool keyed,
                DWORD key, bool palAlpha = false);

}  // namespace dd2d9
