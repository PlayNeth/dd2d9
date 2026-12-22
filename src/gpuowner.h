// Owners of GPU resources (Gpu::Owner): how the surfaces', textures' and vertex buffers' GPU
// copies are made. Private to the Direct3D 9 side.
#pragma once
#include "gpu.h"

namespace dd2d9 {

// A new owner of GPU resources, registered with its Gpu: both or (std::bad_alloc) neither.
template <class T, class... A> T* NewOwner(Gpu& gpu, A&&... a) {
    T* o = new T(&gpu, static_cast<A&&>(a)...);
    try {
        gpu.AddOwner(o);
    } catch (...) {
        delete o;
        throw;
    }
    return o;
}

}  // namespace dd2d9
