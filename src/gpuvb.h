// The GPU copies of optimized vertex buffers (GpuVb, gpudraw.cpp). Private to the Direct3D 9 side.
#pragma once
#include "gpures.h"

#include "gpu.h"

#include <d3d9.h>

namespace dd2d9 {

// Backing for optimized vertex buffers in D3DPOOL_DEFAULT (gpudraw.cpp).
struct GpuVb final : Gpu::Owner {
    Gpu* gpu;
    IDirect3DVertexBuffer9* buf = nullptr;
    UINT bytes = 0;
    bool failed = false;
    explicit GpuVb(Gpu* g) : gpu(g) {}
    void ReleaseGpuResources() override {
        if (buf) {
            if (gpu && gpu->lastVb == buf) gpu->lastVbEpoch = -1;
            buf->Release();
        }
        buf = nullptr;
        bytes = 0;
        failed = false;
    }
    void GpuReleased() override {
        ReleaseGpuResources();
        gpu = nullptr;
    }
};

}  // namespace dd2d9
