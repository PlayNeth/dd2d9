// Textures the CPU writes and the GPU draws with (KeptTexture): a part or a level written again
// without the rest being lost, and without waiting for the draws that still use what it held.
// (No d3d9.h here: presenter.h, which has some, is included beside the older Direct3D's.)
#pragma once
#include "gpu.h"

struct IDirect3DTexture9;
struct IDirect3DCubeTexture9;

namespace dd2d9 {

// A Direct3D 9 device has managed textures for that. A 9Ex one (d3d9ex=on) has none: there the
// CPU writes a copy in system memory, and Send has Direct3D bring what was written of it to the
// texture drawn with, which is what a managed texture does itself. Let go by Release, with the
// rest of what its owner holds (copies share the references). Gpu lock held.
template <typename T> struct KeptTexture {
    T* tex = nullptr;      // what the GPU draws with
    T* written = nullptr;  // 9Ex: the copy the CPU writes

    T* Written() const { return written ? written : tex; }
    // After writing (UnlockRect): on its way to the GPU. false: not, and what was written is to be
    // written again.
    bool Send(IDirect3DDevice9* d) const;
    void Release();
};
using KeptTexture2D = KeptTexture<IDirect3DTexture9>;
using KeptCube = KeptTexture<IDirect3DCubeTexture9>;

// `t`, which holds nothing, made (nothing still when this fails), in D3DFORMAT `fmt`. `autogen`:
// one level written, the smaller ones made from it by the GPU.
HRESULT MakeKept(const Gpu& gpu, IDirect3DDevice9* d, UINT w, UINT h, UINT levels, bool autogen, DWORD fmt, KeptTexture2D* t);
HRESULT MakeKept(const Gpu& gpu, IDirect3DDevice9* d, UINT edge, UINT levels, DWORD fmt, KeptCube* t);

}  // namespace dd2d9
