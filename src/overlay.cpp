// Overlay surfaces (DDSCAPS_OVERLAY). Cards of the era showed them in hardware, over the
// primary surface, without touching its pixels: video players and some games' movies use
// them. Here they are emulated: UpdateOverlay and its siblings keep ddraw.dll's state and
// checks (spec: re/spec/surface-other.md, "Overlays"), and the presenter lays the visible
// overlays over the frame it converts from the primary (stretched, mirrored, colour keyed).
#include "overlayint.h"
#include "blitint.h"
#include "convert.h"
#include "devstate.h"
#include "fourcc.h"
#include "gpures.h"

#include <algorithm>
#include <vector>

namespace dd2d9 {

namespace {
// As many overlays shown at once as dwMaxVisibleOverlays says (ddcaps.cpp, GetCaps).
constexpr int kMaxVisibleOverlays = 16;
// The stretch factors reported (thousandths): from 1/1000 to 100 times.
constexpr DWORD kMinStretch = 1, kMaxStretch = 100000;
// UpdateOverlayZOrder's and EnumOverlayZOrders' flags (not in mingw-w64's ddraw.h).
enum : DWORD {
    kZSendToFront, kZSendToBack, kZMoveForward, kZMoveBackward, kZInsertInFrontOf, kZInsertInBackOf
};
constexpr DWORD kEnumBackToFront = 0;  // DDENUMOVERLAYZ_BACKTOFRONT (1: _FRONTTOBACK)

std::vector<Surface*>* g_overlayZ;  // g_lock

// The members of an overlay's flip chain, starting with `s` (a single overlay alone).
std::vector<Surface*> OverlayChain(Surface* s) {
    std::vector<Surface*> chain{s};
    for (Surface* m = s->chainNext; m && m != s && chain.size() < 4096; m = m->chainNext) chain.push_back(m);
    return chain;
}

void ReleaseLater(Surface* s) {
    // Not under g_lock: the last reference may take the DirectDraw object with it.
    RunWhenUnlocked([](void* p) { static_cast<Surface*>(p)->Release(Surface::kRefInternal); }, s);
}

int VisibleOverlays() {
    int n = 0;
    for (Surface* s : OverlayZOrder())
        if (s->desc.ddsCaps.dwCaps & DDSCAPS_VISIBLE) n++;
    return n;
}

bool InSurface(const RECT& r, int w, int h) {
    // (bounds first: the game's coordinates may be anything, and right - left could overflow)
    return r.left >= 0 && r.top >= 0 && r.right <= w && r.bottom <= h && r.right > r.left && r.bottom > r.top;
}

// The surface of `dd` that `iface` is an interface of, by identity (nothing is read through
// it: the field it comes from holds a constant too); null if none.
Surface* SurfaceNamed(DDraw* dd, const void* iface) {
    if (!iface) return nullptr;
    for (const std::vector<Surface*>* list : {&dd->surfaces, &dd->detached})
        for (Surface* s : *list)
            for (int v : {1, 2, 3, 4, 7})
                if (s->Iface(v) == iface) return s;
    return nullptr;
}
}  // namespace

bool OverlaysOffered(const DDraw*) { return g_config.overlays; }

std::vector<Surface*>& OverlayZOrder() {
    if (!g_overlayZ) g_overlayZ = new std::vector<Surface*>;
    return *g_overlayZ;
}

bool Surface::HasOverlayData() const {
    return (desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY) || ((desc.ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE) && OverlaysOffered(dd));
}

// ddraw.dll's checks in its order (IDirectDrawSurface7_UpdateOverlay.c and its helpers
// FUN_7373d771, FUN_7373d81a, FUN_7373d8a1), g_lock held.
HRESULT Surface::UpdateOverlay(RECT* srcRect, Surface* dest, RECT* dstRect, DWORD flags, DDOVERLAYFX* fx) try {
    if (IsLost()) return DDERR_SURFACELOST;
    if (!dest) return DDERR_INVALIDPARAMS;  // (ddraw.dll faults reading it)
    if (dest->IsLost(false)) return DDERR_SURFACELOST;
    if (flags & 0xF8000000) return DDERR_INVALIDPARAMS;
    if (fx ? fx->dwSize != sizeof(DDOVERLAYFX) : (flags & DDOVER_DDFX) != 0) return DDERR_INVALIDPARAMS;
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY)) return DDERR_NOTAOVERLAYSURFACE;
    // An overlay over an overlay: no hardware did that (and two holding each other would
    // never be freed).
    if (dest->desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY) return DDERR_INVALIDSURFACETYPE;
    // Either one in system memory: the emulation layer's overlays, which it has none of.
    if ((desc.ddsCaps.dwCaps | dest->desc.ddsCaps.dwCaps) & DDSCAPS_SYSTEMMEMORY) return DDERR_UNSUPPORTED;
    // No rectangle: the whole surface (the whole destination: an overlay over the whole screen).
    const RECT d = dstRect ? *dstRect : RECT{0, 0, dest->W(), dest->H()};
    const RECT sr = srcRect ? *srcRect : RECT{0, 0, W(), H()};
    if (!InSurface(d, dest->W(), dest->H()) || !InSurface(sr, W(), H())) return DDERR_INVALIDRECT;
    // The stretch factor (the width's) within what GetCaps reports; any stretch or shrink
    // between them (arbitrary stretching caps). A hidden overlay isn't checked.
    if (!(flags & DDOVER_HIDE)) {
        const uint64_t dw = uint64_t(d.right - d.left) * 1000, sw = uint64_t(sr.right - sr.left);
        if (dw < kMinStretch * sw || kMaxStretch * sw < dw) return DDERR_INVALIDPARAMS;
    }
    DWORD f = flags;
    DDOVERLAYFX keep = fx ? *fx : DDOVERLAYFX{};
    if (f & 0x00703C00) {  // keys, DDOVER_AUTOFLIP, DDOVER_BOB, DDOVER_OVERRIDEBOBWEAVE
        // No video port feeds it: nothing to flip it, and no bob of the hardware's (with any of
        // these, as ddraw.dll checks it: alone, DDOVER_BOBHARDWARE is taken). Bob itself (of
        // interleaved fields or of one field a surface, shown by the flips naming the field,
        // DDCAPS2_CANBOBINTERLEAVED | CANBOBNONINTERLEAVED | CANFLIPODDEVEN): see DrawOverlays.
        if (f & (DDOVER_AUTOFLIP | DDOVER_BOBHARDWARE)) return DDERR_INVALIDPARAMS;
        if ((f & (DDOVER_KEYDESTOVERRIDE | DDOVER_KEYSRCOVERRIDE)) && !fx) return DDERR_INVALIDPARAMS;  // (a fault)
        // DDOVER_KEYSRC and DDOVER_KEYDEST become overrides with the surfaces' keys as they
        // are now, as ddraw.dll hands them to the driver (later changes need another call).
        if (f & DDOVER_KEYSRC) {
            if ((f & DDOVER_KEYSRCOVERRIDE) || !hasCk[kCkSrcOverlay]) return DDERR_INVALIDPARAMS;
            keep.dckSrcColorkey = ck[kCkSrcOverlay];
            f = (f & ~DWORD(DDOVER_KEYSRC)) | DDOVER_KEYSRCOVERRIDE;
        }
        if (f & DDOVER_KEYDEST) {
            if ((f & DDOVER_KEYDESTOVERRIDE) || !dest->hasCk[kCkDestOverlay]) return DDERR_INVALIDPARAMS;
            keep.dckDestColorkey = dest->ck[kCkDestOverlay];
            f = (f & ~DWORD(DDOVER_KEYDEST)) | DDOVER_KEYDESTOVERRIDE;
        }
    }
    const bool wasVisible = (desc.ddsCaps.dwCaps & DDSCAPS_VISIBLE) != 0;
    if ((f & DDOVER_SHOW) && !wasVisible && VisibleOverlays() >= kMaxVisibleOverlays) return DDERR_OUTOFCAPS;
    const std::vector<Surface*> chain = OverlayChain(this);  // (before anything changes: it may not be made)
    if (f & DDOVER_SHOW) desc.ddsCaps.dwCaps |= DDSCAPS_VISIBLE;
    else if (f & DDOVER_HIDE) desc.ddsCaps.dwCaps &= ~DWORD(DDSCAPS_VISIBLE);
    // The alpha surfaces (the DirectX 7 SDK's, which ddraw.dll checks nothing of: see TakeAlpha).
    Surface* alphaSrc = (f & DDOVER_ALPHASRCSURFACEOVERRIDE) ? SurfaceNamed(dd, keep.lpDDSAlphaSrc) : nullptr;
    Surface* alphaDest = (f & DDOVER_ALPHADESTSURFACEOVERRIDE) ? SurfaceNamed(dd, keep.lpDDSAlphaDest) : nullptr;
    // Every member of the chain takes the position (only this one becomes visible).
    for (Surface* m : chain) {
        m->overlaySrc = sr;
        m->overlayDst = d;
        m->overlayFlags = f;
        m->overlayFx = keep;
        m->overlayAlphaSrc = alphaSrc;
        m->overlayAlphaDest = alphaDest;
    }
    if (overlayDest != dest) {
        if (overlayDest) {
            overlayDest->dd->MarkOverlayDirty();  // (whose image it left)
            ReleaseLater(overlayDest);
        }
        overlayDest = dest;
        dest->AddRef(kRefInternal);
    }
    static bool logged;
    if (!logged) {
        logged = true;
        DD2D9_LOG("the game uses overlays (laid over the primary as it is presented)");
    }
    DD2D9_TRACE("UpdateOverlay %p: on %p, %ld,%ld-%ld,%ld from %ld,%ld-%ld,%ld, flags 0x%lx%s", static_cast<void*>(this),
              static_cast<void*>(dest), d.left, d.top, d.right, d.bottom, sr.left, sr.top, sr.right, sr.bottom, f,
              (desc.ddsCaps.dwCaps & DDSCAPS_VISIBLE) ? " (shown)" : "");
    dest->dd->MarkOverlayDirty();
    return DD_OK;
} catch (const std::bad_alloc&) {
    return DDERR_OUTOFMEMORY;
}

// IDirectDrawSurface7_GetOverlayPosition.c: the caller zeroed x and y.
HRESULT Surface::GetOverlayPosition(LONG* x, LONG* y) {
    if (IsLost()) return DDERR_SURFACELOST;
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY)) return DDERR_NOTAOVERLAYSURFACE;
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_VISIBLE)) return DDERR_OVERLAYNOTVISIBLE;
    if (!overlayDest) return DDERR_NOOVERLAYDEST;
    *x = overlayDst.left;
    *y = overlayDst.top;
    return DD_OK;
}

// IDirectDrawSurface7_SetOverlayPosition.c: the destination rectangle moves, its size stays.
HRESULT Surface::SetOverlayPosition(LONG x, LONG y) {
    if (IsLost()) return DDERR_SURFACELOST;
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY)) return DDERR_NOTAOVERLAYSURFACE;
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_VISIBLE)) return DDERR_OVERLAYNOTVISIBLE;
    if (!overlayDest) return DDERR_NOOVERLAYDEST;
    if (y > LONG(overlayDest->H()) - (overlayDst.bottom - overlayDst.top) ||
        x > LONG(overlayDest->W()) - (overlayDst.right - overlayDst.left) || y < 0 || x < 0)
        return DDERR_INVALIDPOSITION;
    if ((desc.ddsCaps.dwCaps | overlayDest->desc.ddsCaps.dwCaps) & DDSCAPS_SYSTEMMEMORY) return DDERR_UNSUPPORTED;
    OffsetRect(&overlayDst, x - overlayDst.left, y - overlayDst.top);
    overlayDest->dd->MarkOverlayDirty();
    return DD_OK;
}

// IDirectDrawSurface7_UpdateOverlayZOrder.c. No lost check there.
HRESULT Surface::UpdateOverlayZOrder(DWORD flags, Surface* ref) {
    if (!(desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY)) return DDERR_NOTAOVERLAYSURFACE;
    std::vector<Surface*>& z = OverlayZOrder();
    auto at = [&z](const Surface* s) { return size_t(std::find(z.begin(), z.end(), s) - z.begin()); };
    size_t i = at(this);
    if (i == z.size()) return DDERR_NOTAOVERLAYSURFACE;  // can't happen: every overlay is listed
    switch (flags) {
    case kZSendToFront:
        z.erase(z.begin() + i);
        z.insert(z.begin(), this);
        break;
    case kZSendToBack:
        z.erase(z.begin() + i);
        z.push_back(this);
        break;
    case kZMoveForward:
        if (i > 0) std::swap(z[i], z[i - 1]);
        break;
    case kZMoveBackward:
        if (i + 1 < z.size()) std::swap(z[i], z[i + 1]);
        break;
    case kZInsertInFrontOf:
    case kZInsertInBackOf: {
        if (!ref) return DDERR_INVALIDPARAMS;  // (ddraw.dll faults reading it)
        if (!(ref->desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY)) return DDERR_NOTAOVERLAYSURFACE;
        if (at(ref) == z.size()) return DDERR_INVALIDPARAMS;
        if (ref == this) break;  // (ddraw.dll would unlink the node it inserts next to)
        z.erase(z.begin() + i);
        const size_t r = at(ref);
        z.insert(z.begin() + (flags == kZInsertInFrontOf ? r : r + 1), this);
        break;
    }
    default:
        return DDERR_INVALIDPARAMS;
    }
    if (overlayDest) overlayDest->dd->MarkOverlayDirty();
    return DD_OK;
}

// IDirectDrawSurface7_EnumOverlayZOrders.c: every overlay of the device, whichever surface
// is asked, through the caller's interface version, referenced (the callback releases it).
HRESULT Surface::EnumOverlayZOrders(DWORD flags, int v, void* ctx, void* callback) try {
    using CB = HRESULT(WINAPI*)(void*, void*, void*);
    std::vector<Surface*> list;
    {
        Guard l;
        list = OverlayZOrder();
        if (flags == kEnumBackToFront) std::reverse(list.begin(), list.end());
        for (Surface* s : list) s->AddRef(SlotFor(HandedOut(v)));
    }
    size_t i = 0;
    for (; i < list.size(); i++) {
        DDSURFACEDESC2 d2;
        list[i]->GetSurfaceDesc(&d2);
        union {
            DDSURFACEDESC v1;
            DDSURFACEDESC2 v2;
        } out;
        if (v >= 4) {
            out.v1.dwSize = sizeof(DDSURFACEDESC2);
            DescOut(d2, &out);
        } else {
            DescOutEnum(d2, &out.v1);
        }
        const HRESULT r = reinterpret_cast<CB>(callback)(list[i]->Iface(HandedOut(v)), &out, ctx);
        if (r == DDENUMRET_CANCEL) {
            i++;
            break;
        }
    }
    for (; i < list.size(); i++) list[i]->Release(SlotFor(HandedOut(v)));  // never handed out
    return DD_OK;
} catch (const std::bad_alloc&) {
    return DDERR_OUTOFMEMORY;
}

// g_lock held.
void Surface::OverlayGone() {
    if (desc.ddsCaps.dwCaps & DDSCAPS_OVERLAY) {
        std::vector<Surface*>& z = OverlayZOrder();
        z.erase(std::remove(z.begin(), z.end(), this), z.end());
        if (OverlayShown()) overlayDest->dd->MarkOverlayDirty();
    }
    if (overlayDest) {
        ReleaseLater(overlayDest);
        overlayDest = nullptr;
    }
    // (Overlays on this surface hold references to it: none is left.) One that took its alpha
    // from it has none from it now.
    if (g_overlayZ)
        for (Surface* s : *g_overlayZ) {
            if (s->overlayDest == this) s->overlayDest = nullptr;
            if (s->overlayAlphaSrc != this && s->overlayAlphaDest != this) continue;
            if (s->overlayAlphaSrc == this) s->overlayAlphaSrc = nullptr;
            if (s->overlayAlphaDest == this) s->overlayAlphaDest = nullptr;
            if (s->OverlayShown()) s->overlayDest->dd->MarkOverlayDirty();
        }
}

void OverlayAlphaDrawn(const Surface* s) {
    if (g_overlayZ)
        for (const Surface* o : *g_overlayZ)
            if ((o->overlayAlphaSrc == s || o->overlayAlphaDest == s) && o->OverlayShown())
                o->overlayDest->dd->MarkOverlayDirty();
}

// ---------------------------------------------------------------- the presenter's part

// An alpha constant of `bits` bits as 0 to 1 (its largest value 1); -1: no bits given.
static float AlphaConstant(DWORD value, DWORD bits) {
    if (!bits || bits > 32) return -1.0f;
    const DWORD most = bits == 32 ? 0xFFFFFFFFu : (1u << bits) - 1;
    return float(double(std::min(value, most)) / most);
}

// An alpha surface's pixels, referenced, with their serial (as OverlayLayer's); null if it has no
// alpha in its format (none taken from it, as if not named) or is lost.
static Buffer* TakeAlphaSurface(Surface* a, unsigned* serial) {
    if (!a || a->IsLost(false)) return nullptr;
    const Format& f = a->buf->fmt;
    if (!f.a || f.fourcc || f.Palettized() || f.zbuf || f.bump) return nullptr;
    if (a->buf->gpu && a->buf->cpuStale) GpuCpuAccess(a, false);
    *serial = (a->lockCount || a->dcOut) ? NextCpuSerial() : a->buf->cpuSerial;  // (see TakeOverlays)
    a->buf->AddRef();
    return a->buf;
}

// The layer's alpha from overlay `s`'s flags, UpdateOverlay's DDOVERLAYFX and alpha surfaces
// (see OverlayLayer); the alpha surfaces before the constants, which share their fields.
static void TakeAlpha(OverlayLayer* l, const Surface* s, const Surface* primary) {
    const DDOVERLAYFX& fx = s->overlayFx;
    const Format& f = s->buf->fmt;
    const DWORD fl = l->flags;
    const bool neg = (fl & DDOVER_ALPHASRCNEG) != 0;
    if (fl & DDOVER_ALPHASRCSURFACEOVERRIDE) l->alphaSrcBuf = TakeAlphaSurface(s->overlayAlphaSrc, &l->alphaSrcSerial);
    const float c = !l->alphaSrcBuf && (fl & DDOVER_ALPHASRCCONSTOVERRIDE)
                        ? AlphaConstant(fx.dwAlphaSrcConst, fx.dwAlphaSrcConstBitDepth)
                        : -1.0f;
    if (c >= 0) {
        l->alphaBias = neg ? 1 - c : c;
    } else if (l->alphaSrcBuf || ((fl & DDOVER_ALPHASRC) && f.a && !f.fourcc && !f.Palettized())) {
        l->alphaScale = neg ? -1.0f : 1.0f;
        l->alphaBias = neg ? 1.0f : 0.0f;
    }
    if ((fl & DDOVER_ALPHAEDGEBLEND) && (fl & DDOVER_KEYSRCOVERRIDE))
        l->edgeAlpha = AlphaConstant(fx.dwAlphaEdgeBlend, fx.dwAlphaEdgeBlendBitDepth);
    l->alphaDestNeg = (fl & DDOVER_ALPHADESTNEG) != 0;
    if (fl & DDOVER_ALPHADESTSURFACEOVERRIDE) l->alphaDestBuf = TakeAlphaSurface(s->overlayAlphaDest, &l->alphaDestSerial);
    const float d = !l->alphaDestBuf && (fl & DDOVER_ALPHADESTCONSTOVERRIDE)
                        ? AlphaConstant(fx.dwAlphaDestConst, fx.dwAlphaDestConstBitDepth)
                        : -1.0f;
    if (d >= 0) l->alphaDest = l->alphaDestNeg ? d : 1 - d;
    l->destW = primary->buf->w;
    l->destH = primary->buf->h;
}

bool OverlaysShownOn(const Surface* primary) {
    if (!g_overlayZ) return false;
    for (Surface* s : *g_overlayZ)
        if (s->overlayDest == primary && s->OverlayShown()) return true;
    return false;
}

void TakeOverlays(const Surface* primary, std::vector<OverlayLayer*>* out) {
    if (!g_overlayZ) return;
    for (auto it = g_overlayZ->rbegin(); it != g_overlayZ->rend(); ++it) {
        Surface* s = *it;
        if (!s->OverlayShown() || s->overlayDest != primary || s->IsLost(false)) continue;
        // (Within the surface as UpdateOverlay saw it: SetSurfaceDesc may have changed its size.)
        const RECT& sr = s->overlaySrc;
        if (sr.left < 0 || sr.top < 0 || sr.right > s->buf->w || sr.bottom > s->buf->h || sr.right <= sr.left ||
            sr.bottom <= sr.top)
            continue;
        if (s->buf->gpu && s->buf->cpuStale) GpuCpuAccess(s, false);
        auto* l = new OverlayLayer;
        l->buf = s->buf;
        l->buf->AddRef();
        if (l->buf->fmt.pal8) {
            const Palette* p = s->palette ? s->palette : primary->ShownPalette();
            memcpy(l->pal, p ? p->entries : s->dd->defaultPalette, sizeof(l->pal));
        }
        l->src = s->overlaySrc;
        l->dst = s->overlayDst;
        l->flags = s->overlayFlags;
        l->field = (l->flags & DDOVER_BOB) ? s->overlayField : -1;
        l->interleaved = (l->flags & DDOVER_INTERLEAVED) != 0;
        if (l->interleaved && l->field >= 0) {
            // The source rectangle in rows of the field (those of its lines inside it).
            auto toField = [&](LONG y) { return (y - l->field + 1) / 2; };
            const LONG rows = toField(s->buf->h);
            l->src.top = std::min(toField(l->src.top), rows - 1);
            l->src.bottom = std::max(toField(l->src.bottom), l->src.top + 1);
        }
        l->colored = s->colorControls && ColorTransformOf(*s->colorControls, &l->color);
        TakeAlpha(l, s, primary);
        l->ddfx = (s->overlayFlags & DDOVER_DDFX) ? s->overlayFx.dwDDFX : 0;
        l->destKey = s->overlayFx.dckDestColorkey;
        l->srcKey = s->overlayFx.dckSrcColorkey;
        // Locked or with a DC out, the memory may be half written: taken now, but not cached
        // as that serial (the serial changes at Lock, not at Unlock, and the finished picture
        // would never be decoded again: a torn overlay until the game next touched it).
        l->serial = (s->lockCount || s->dcOut) ? NextCpuSerial() : s->buf->cpuSerial;
        const Format& pf = primary->buf->fmt;
        const Palette* pp = pf.pal8 ? primary->ShownPalette() : nullptr;
        const PALETTEENTRY* ppe = pp ? pp->entries : primary->dd->defaultPalette;
        l->destKeyArgb = PixelToARGB(pf, l->destKey.dwColorSpaceLowValue, ppe);
        l->destKeyHiArgb = pf.pal8 ? l->destKeyArgb : PixelToARGB(pf, l->destKey.dwColorSpaceHighValue, ppe);
        // (16-bit and smaller: the frame's colours come out of the GPU's own widening.)
        l->destEps = (pf.bpp <= 16 && !pf.pal8 ? 4.5f : 0.5f) / 255.0f;
        const Format& f = l->buf->fmt;
        l->srcKeyArgb = f.fourcc ? FourCCKeyToArgb(f.fourCC, l->srcKey.dwColorSpaceLowValue)
                                 : PixelToARGB(f, l->srcKey.dwColorSpaceLowValue, l->pal);
        l->srcKeyHiArgb = f.fourcc || f.Palettized() ? l->srcKeyArgb : PixelToARGB(f, l->srcKey.dwColorSpaceHighValue, l->pal);
        out->push_back(l);
    }
}

// A pixel of format `f` in an overlay key: a range compared colour by colour, as blits do.
static bool KeyMatch(uint32_t v, const Format& f, const DDCOLORKEY& k) {
    return KeyHits(Masked({true, k.dwColorSpaceLowValue, k.dwColorSpaceHighValue}, f), v);
}

bool OverlaysKeyedOnDest(const std::vector<OverlayLayer*>& layers) {
    for (const OverlayLayer* l : layers)
        if (l->flags & DDOVER_KEYDESTOVERRIDE) return true;
    return false;
}

// The destination key at x, y of the primary: its raw pixel, or (a windowed program) what GDI
// drew in its window there, as the screen the hardware compared held both.
static bool DestKeyAt(const OverlayLayer* l, const Buffer* primaryBits, const OverlayGdi* gdi, LONG x, LONG y) {
    const Format& pf = primaryBits->fmt;
    const DWORD destBytes = pf.Bytes();
    if (y >= 0 && y < primaryBits->h && x >= 0 && x < primaryBits->w &&
        KeyMatch(ReadPixel(primaryBits->Row(int(y)) + size_t(x) * destBytes, destBytes), pf, l->destKey))
        return true;
    if (gdi && gdi->px && !pf.pal8) {  // (no colour-to-index lookup for an 8-bit desktop)
        const LONG gx = x - gdi->left, gy = y - gdi->top;
        if (gx >= 0 && gy >= 0 && gx < gdi->w && gy < gdi->h &&
            KeyMatch(ARGBToPixel(pf, 0xFF000000u | gdi->px[size_t(gy) * gdi->w + gx]), pf, l->destKey))
            return true;
    }
    return false;
}

// Whether a windowed overlay's destination key shows anywhere under it (in the primary or
// the GDI picture): if not, it is drawn whole (painted where dd2d9 doesn't see it, the
// overlay is shown rather than not at all).
bool OverlayKeyShows(const OverlayLayer* l, const Buffer* primaryBits, const RECT& area, const OverlayGdi* gdi) {
    RECT vis;
    if (!IntersectRect(&vis, &l->dst, &area)) return true;
    // A row at a time, as DestKeyAt tests a pixel.
    const Format& pf = primaryBits->fmt;
    const DWORD bytes = pf.Bytes();
    const BlitKey key = Masked({true, l->destKey.dwColorSpaceLowValue, l->destKey.dwColorSpaceHighValue}, pf);
    const size_t width = size_t(vis.right - vis.left);
    std::vector<uint8_t> hit(width), px(width * bytes);
    auto keyed = [&](const uint8_t* row, LONG n) {
        KeyRow(key, row, bytes, int(n), hit.data());
        return memchr(hit.data(), 0xFF, size_t(n)) != nullptr;
    };
    RECT game, desktop = {};
    const RECT bounds = {0, 0, primaryBits->w, primaryBits->h};
    IntersectRect(&game, &vis, &bounds);
    RowPacker pack;
    if (gdi && gdi->px && !pf.pal8) {
        const RECT g = {gdi->left, gdi->top, gdi->left + gdi->w, gdi->top + gdi->h};
        if (IntersectRect(&desktop, &vis, &g)) pack.Prepare(pf);
    }
    for (LONG y = vis.top; y < vis.bottom; y++) {
        if (y >= game.top && y < game.bottom && keyed(primaryBits->Row(int(y)) + size_t(game.left) * bytes, game.right - game.left))
            return true;
        if (y >= desktop.top && y < desktop.bottom) {
            const LONG n = desktop.right - desktop.left;
            pack.Run(gdi->px + size_t(y - gdi->top) * gdi->w + (desktop.left - gdi->left), px.data(), int(n), 0xFF000000u);
            if (keyed(px.data(), n)) return true;
        }
    }
    return false;
}

// The alpha (0 to 255) of alpha surface `a` at x, y of the w by h picture it covers, its whole
// area over the picture's.
static uint32_t AlphaAt(const Buffer* a, LONG x, LONG y, LONG w, LONG h) {
    const LONG ax = std::min(LONG(int64_t(2 * x + 1) * a->w / (2 * w)), LONG(a->w) - 1);
    const LONG ay = std::min(LONG(int64_t(2 * y + 1) * a->h / (2 * h)), LONG(a->h) - 1);
    const DWORD bytes = a->fmt.Bytes();
    return PixelToARGB(a->fmt, ReadPixel(a->Row(int(ay)) + size_t(ax) * bytes, bytes), nullptr) >> 24;
}

// Whether the overlay's pixel at x, y of its surface is its source key's (`decoded`: a FourCC
// overlay's pixels, compared as the colour they decode to).
static bool SrcKeyedAt(const OverlayLayer* l, const uint32_t* decoded, LONG x, LONG y) {
    const Buffer* b = l->buf;
    if (b->fmt.fourcc) return ((decoded[size_t(y) * b->w + x] ^ l->srcKeyArgb) & 0xFFFFFF) == 0;
    const DWORD bytes = b->fmt.Bytes();
    return KeyMatch(ReadPixel(b->Row(int(y)) + size_t(x) * bytes, bytes), b->fmt, l->srcKey);
}

// The overlay's own weight at its pixel x, y (`argb`, as decoded) where it's shown: edge
// blending's beside a pixel of the source key (left, right, above or below it; for a bobbed
// field of an interleaving surface, in the field's lines), else its alpha (the alpha surface's
// or the pixel's) by the layer's scale and bias. (A row at a time for the GPU path: WeighTexels.)
static float SourceWeight(const OverlayLayer* l, const uint32_t* decoded, LONG x, LONG y, uint32_t argb) {
    if (l->edgeAlpha >= 0) {
        const LONG step = l->interleaved && l->field >= 0 ? 2 : 1;
        if ((x > 0 && SrcKeyedAt(l, decoded, x - 1, y)) || (x + 1 < l->buf->w && SrcKeyedAt(l, decoded, x + 1, y)) ||
            (y >= step && SrcKeyedAt(l, decoded, x, y - step)) || (y + step < l->buf->h && SrcKeyedAt(l, decoded, x, y + step)))
            return l->edgeAlpha;
    }
    const uint32_t a = l->alphaSrcBuf ? AlphaAt(l->alphaSrcBuf, x, y, l->buf->w, l->buf->h) : argb >> 24;
    return float(a) / 255.0f * l->alphaScale + l->alphaBias;
}

// The frame's transparency over the overlay at x, y of the primary (alphaDest): from the
// destination alpha surface there, else the constant's.
static float DestWeight(const OverlayLayer* l, LONG x, LONG y) {
    if (!l->alphaDestBuf) return l->alphaDest;
    const float a = float(AlphaAt(l->alphaDestBuf, x, y, l->destW, l->destH)) / 255.0f;
    return l->alphaDestNeg ? a : 1 - a;
}

// An overlay's pixel `argb` as shown over the frame's `under`: through its colour controls, then
// by its weight `w` (as the GPU path's shader and blending make it).
static uint32_t Shade(const OverlayLayer* l, uint32_t argb, uint32_t under, float w) {
    float c[3] = {float((argb >> 16) & 255) / 255.0f, float((argb >> 8) & 255) / 255.0f, float(argb & 255) / 255.0f};
    if (l->colored) {
        const float in[3] = {c[0], c[1], c[2]};
        for (int k = 0; k < 3; k++) {
            const float* m = l->color.m[k];
            c[k] = m[0] * in[0] + m[1] * in[1] + m[2] * in[2] + m[3];
        }
    }
    w = std::clamp(w, 0.0f, 1.0f);
    uint32_t out = 0xFF000000u;
    for (int k = 0; k < 3; k++) {
        const int shift = 16 - 8 * k;
        const float v = std::clamp(c[k], 0.0f, 1.0f) * w + float((under >> shift) & 255) / 255.0f * (1 - w);
        out |= uint32_t(v * 255.0f + 0.5f) << shift;
    }
    return out;
}

void DrawOverlays(const std::vector<OverlayLayer*>& layers, const Buffer* primaryBits, const RECT& area, uint32_t* frame,
                  size_t pitch, const OverlayGdi* gdi) {
    std::vector<uint32_t> decoded;
    for (const OverlayLayer* l : layers) {
        RECT vis;
        if (!IntersectRect(&vis, &l->dst, &area)) continue;
        const Buffer* b = l->buf;
        const Format& f = b->fmt;
        // FourCC overlays (YUY2, UYVY, YV12) decoded whole; their source key is compared as
        // the colour it decodes to.
        if (f.fourcc) {
            decoded.resize(size_t(b->w) * b->h);
            DecodeFourCC(b, reinterpret_cast<uint8_t*>(decoded.data()), LONG(b->w) * 4);
        }
        const bool srcKeyed = (l->flags & DDOVER_KEYSRCOVERRIDE) != 0;
        const bool destKeyed = (l->flags & DDOVER_KEYDESTOVERRIDE) && (!gdi || OverlayKeyShows(l, primaryBits, area, gdi));
        const uint32_t* const dec = f.fourcc ? decoded.data() : nullptr;
        const DWORD srcBytes = f.Bytes();
        const bool plain = !l->colored && l->Opaque();
        const LONG dw = l->dst.right - l->dst.left, dh = l->dst.bottom - l->dst.top;
        const LONG sw = l->src.right - l->src.left, sh = l->src.bottom - l->src.top;
        for (LONG y = vis.top; y < vis.bottom; y++) {
            // (Bob's odd field half a line lower: a row less down where it starts, clamped.)
            LONG sy = std::max<LONG>(LONG((int64_t(2 * (y - l->dst.top) + 1) * sh - (l->field > 0 ? dh : 0)) / (2 * dh)), 0);
            if (l->ddfx & DDOVERFX_MIRRORUPDOWN) sy = sh - 1 - sy;
            sy = l->FieldRow(sy + l->src.top);
            uint32_t* row = frame + size_t(y - area.top) * pitch - area.left;
            for (LONG x = vis.left; x < vis.right; x++) {
                // Shown only where the destination has its key colour.
                if (destKeyed && !DestKeyAt(l, primaryBits, gdi, x, y)) continue;
                LONG sx = LONG((int64_t(2 * (x - l->dst.left) + 1) * sw) / (2 * dw));
                if (l->ddfx & DDOVERFX_MIRRORLEFTRIGHT) sx = sw - 1 - sx;
                sx += l->src.left;
                if (srcKeyed && SrcKeyedAt(l, dec, sx, sy)) continue;
                const uint32_t argb =
                    f.fourcc ? dec[size_t(sy) * b->w + sx]
                             : PixelToARGB(f, ReadPixel(b->Row(int(sy)) + size_t(sx) * srcBytes, srcBytes), l->pal);
                row[x] = plain ? argb | 0xFF000000
                               : Shade(l, argb, row[x], SourceWeight(l, dec, sx, sy, argb) * DestWeight(l, x, y));
            }
        }
    }
}

void DropOverlays(std::vector<OverlayLayer*>* layers) {
    for (OverlayLayer* l : *layers) {
        for (Buffer* b : {l->buf, l->alphaSrcBuf, l->alphaDestBuf})
            if (b) b->Release();
        delete l;
    }
    layers->clear();
}

}  // namespace dd2d9
