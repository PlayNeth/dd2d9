// Textures the CPU writes and the GPU draws with (see gpukept.h).
#include "gpukept.h"

#include <d3d9.h>

namespace dd2d9 {

template <typename T> bool KeptTexture<T>::Send(IDirect3DDevice9* d) const {
    return !written || SUCCEEDED(d->UpdateTexture(written, tex));
}

template <typename T> void KeptTexture<T>::Release() {
    if (tex) tex->Release();
    if (written) written->Release();
    tex = written = nullptr;
}

template struct KeptTexture<IDirect3DTexture9>;
template struct KeptTexture<IDirect3DCubeTexture9>;

// `create` makes a texture of these levels and usage in a pool.
template <typename T, typename Create>
static HRESULT Make(const Gpu& gpu, UINT levels, bool autogen, KeptTexture<T>* t, Create create) {
    const UINT all = autogen ? 0 : levels;
    const DWORD usage = autogen ? D3DUSAGE_AUTOGENMIPMAP : 0;
    HRESULT hr = create(all, usage, gpu.Ex() ? D3DPOOL_DEFAULT : D3DPOOL_MANAGED, &t->tex);
    if (FAILED(hr)) t->tex = nullptr;
    if (FAILED(hr) || !gpu.Ex()) return hr;
    hr = create(levels, 0, D3DPOOL_SYSTEMMEM, &t->written);
    if (FAILED(hr)) {
        t->written = nullptr;
        t->Release();
    }
    return hr;
}

HRESULT MakeKept(const Gpu& gpu, IDirect3DDevice9* d, UINT w, UINT h, UINT levels, bool autogen, DWORD fmt, KeptTexture2D* t) {
    return Make(gpu, levels, autogen, t, [&](UINT n, DWORD usage, D3DPOOL pool, IDirect3DTexture9** out) {
        return d->CreateTexture(w, h, n, usage, D3DFORMAT(fmt), pool, out, nullptr);
    });
}

HRESULT MakeKept(const Gpu& gpu, IDirect3DDevice9* d, UINT edge, UINT levels, DWORD fmt, KeptCube* t) {
    return Make(gpu, levels, false, t, [&](UINT n, DWORD usage, D3DPOOL pool, IDirect3DCubeTexture9** out) {
        return d->CreateCubeTexture(edge, n, usage, D3DFORMAT(fmt), pool, out, nullptr);
    });
}

}  // namespace dd2d9
