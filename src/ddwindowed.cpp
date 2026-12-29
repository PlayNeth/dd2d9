// A windowed program's primary, which is the screen: the windows what it draws there shows in.
// XP's ddraw.dll drew on the screen itself, so in whichever window was there: the clipper's, a
// child of the cooperative level's, several in turn, or any without a clipper (measured,
// fmtprobe's section 39). dd2d9 presents one window through Direct3D 9 (DDraw::PresentWindow),
// the cooperative level's or the first one drawn into where nothing is drawn into that; what
// goes to others is copied there with GDI, once, as it is drawn (Presenter::PaintOthers).
// Not where XP also drew: other programs' windows, and the desktop.
#include "ddint.h"
#include "overlay.h"
#include "presenter.h"

#include <algorithm>
#include <new>

namespace dd2d9 {

namespace {
// The window's client area on the screen, which is where it is in a windowed primary.
RECT ClientOnScreen(HWND h) {
    RECT r = {};
    GetClientRect(h, &r);
    MapWindowPoints(h, nullptr, reinterpret_cast<POINT*>(&r), 2);
    return r;
}

bool Within(const RECT& in, const RECT& of) {
    return in.left >= of.left && in.top >= of.top && in.right <= of.right && in.bottom <= of.bottom;
}

// `child` lies over all of `parent`'s client area, which Direct3D 9 draws over it too: shown
// with the parent, as before anything was known of it.
bool Fills(HWND child, HWND parent) {
    if (!IsChild(parent, child) || (GetWindowLongW(parent, GWL_STYLE) & WS_CLIPCHILDREN)) return false;
    const RECT c = ClientOnScreen(child), p = ClientOnScreen(parent);
    return EqualRect(&c, &p) != 0;
}
}  // namespace

void DDraw::TakeWindow(HWND hwnd) {
    if (hwnd != hwnd_) shownWnd_ = nullptr;
    hwnd_ = hwnd;
    gpu_->SetWindowHint(hwnd);
}

bool DDraw::WindowDrawn(HWND shown) const {
    // (A lock or a DC still out may have drawn; an overlay is shown over whatever is there.)
    return Exclusive() || !primary || drawnWnd_ == shown || primary->lockCount || primary->dcOut || primary->dcKept ||
           OverlaysShownOn(primary);
}

void DDraw::NoteOther(HWND h, const RECT& r) {
    RECT area;
    const RECT bounds = {0, 0, primary->buf->w, primary->buf->h};
    if (!IntersectRect(&area, &r, &bounds)) return;
    POINT at = {0, 0};
    if (h) ClientToScreen(h, &at);
    // (Drawn again before the presenter came round: once. Many: their bounds, no longer each.)
    OtherDrawn* last = nullptr;
    size_t same = 0;
    for (OtherDrawn& o : others_) {
        if (o.hwnd != h || o.at.x != at.x || o.at.y != at.y) continue;
        if (Within(area, o.area)) return;
        if (Within(o.area, area)) {
            o.area = area;
            return;
        }
        last = &o;
        same++;
    }
    if (last && same >= 32) {
        UnionRect(&last->area, &last->area, &area);
        return;
    }
    try {
        others_.push_back({h, at, area});
        othersWait_.store(true);
    } catch (const std::bad_alloc&) {  // (not shown there: nothing the program can be told)
    }
}

void DDraw::DrawnInto(HWND shown) {
    if (drawnWnd_ == shown) return;
    drawnWnd_ = followedWnd_ = shown;
    // (From here on, not from the presenter's first look: a window manager may move a new window
    // in between.)
    followed_ = ClientOnScreen(shown);
}

void DDraw::NoteBlt(const Clipper* c, const std::vector<RECT>& drawn, bool keyed) {
    if (Exclusive() || drawn.empty()) return;
    const HWND shown = PresentWindow(), h = c ? c->hwnd : nullptr;
    if (h) {
        if (h == shown || drawnWnd_ != shown) {
            // Nothing drawn into the window presented until now: this one is, from here on.
            // (With none given to SetCooperativeLevel, it stays so whichever the clipper goes to next.)
            if (!hwnd_ || (h != shown && !(shown && (OverlaysShownOn(primary) || Fills(h, shown))))) shownWnd_ = h;
            DrawnInto(PresentWindow());
        } else if (!IsWindowVisible(shown)) {
            shownWnd_ = h;
            DrawnInto(h);
        } else if (!Fills(h, shown)) {
            for (const RECT& r : drawn) NoteOther(h, r);
        }
        return;
    }
    const RECT at = shown ? ClientOnScreen(shown) : RECT{};
    for (const RECT& r : drawn) {
        RECT in;
        if (shown && IntersectRect(&in, &r, &at)) {
            DrawnInto(shown);
            if (EqualRect(&in, &r)) continue;
        }
        // (With a colour key, what shows through is the screen's, which dd2d9 doesn't have there.)
        if (!keyed) NoteOther(nullptr, r);
    }
}

void DDraw::NoteDrawn(const RECT* area) {
    if (Exclusive()) return;
    const HWND shown = PresentWindow();
    if (!shown || drawnWnd_ == shown) return;
    const RECT at = ClientOnScreen(shown);
    RECT in;
    if (!area || IntersectRect(&in, area, &at)) DrawnInto(shown);
}

bool DDraw::FollowWindow(const RECT* over) {
    if (Exclusive() || !primary || primary->lockCount || primary->dcOut || primary->IsLost(false)) return false;
    const HWND shown = PresentWindow();
    if (!shown || drawnWnd_ != shown || IsIconic(GetAncestor(shown, GA_ROOT))) return false;
    const RECT now = ClientOnScreen(shown), was = followed_;
    const LONG dx = now.left - was.left, dy = now.top - was.top;
    const bool moved = followedWnd_ == shown && (dx || dy);
    if (moved && over && Within(now, *over)) {
        covered_ = now;
        return true;
    }
    followedWnd_ = shown;
    followed_ = now;
    if (!moved) return false;
    // Moved: Windows took what the window showed along with it. As much as both places hold.
    const RECT bounds = {0, 0, primary->buf->w, primary->buf->h};
    const LONG w = std::min(now.right - now.left, was.right - was.left), h = std::min(now.bottom - now.top, was.bottom - was.top);
    RECT from = {was.left, was.top, was.left + w, was.top + h}, to;
    if (!IntersectRect(&from, &from, &bounds)) return false;
    to = from;
    OffsetRect(&to, dx, dy);
    if (!IntersectRect(&to, &to, &bounds)) return false;
    from = to;
    OffsetRect(&from, -dx, -dy);
    // (Through no clipper: the one set may be another window's.)
    primary->BltLocked(&to, primary, &from, DDBLT_WAIT, nullptr, false, false);
    return false;
}

namespace {
struct Windows {
    RECT area;
    HWND but;  // the one presented
    std::vector<HWND>* out;
};
BOOL CALLBACK OwnWindow(HWND h, LPARAM p) {
    const auto* w = reinterpret_cast<const Windows*>(p);
    DWORD process = 0;
    GetWindowThreadProcessId(h, &process);
    if (process != GetCurrentProcessId() || h == w->but || !IsWindowVisible(h) || IsIconic(h)) return TRUE;
    const RECT at = ClientOnScreen(h);
    RECT in;
    try {
        if (IntersectRect(&in, &at, &w->area)) w->out->push_back(h);
    } catch (const std::bad_alloc&) {
        return FALSE;
    }
    return TRUE;
}
}  // namespace

// Presenter thread, no lock held.
void Presenter::PaintOthers() {
    if (!dd_->OthersWait()) return;
    std::vector<DDraw::OtherDrawn> drawn;
    Snapshot snap;
    HWND shown;
    {
        Guard l{Guard::Presenter{}};
        dd_->TakeOthers(&drawn);
        Surface* const p = dd_->primary;
        if (!p || p->IsLost(false) || dd_->Exclusive()) return;
        shown = dd_->PresentWindow();
        if (p->buf->gpu && p->buf->cpuStale) p->CpuAccess(false);
        snap.buf = p->buf;
        snap.buf->AddRef();
        snap.fmt = p->buf->fmt;
        if (snap.fmt.pal8) {
            const Palette* const sp = p->ShownPalette();
            memcpy(snap.pal, sp ? sp->entries : dd_->defaultPalette, sizeof(snap.pal));
        }
    }
    try {
        std::vector<uint32_t> pixels;
        std::vector<HWND> windows;
        for (const DDraw::OtherDrawn& o : drawn) {
            const LONG w = o.area.right - o.area.left, h = o.area.bottom - o.area.top;
            windows.clear();
            if (o.hwnd) {
                windows.push_back(o.hwnd);
            } else {
                Windows find = {o.area, shown, &windows};
                EnumWindows(OwnWindow, reinterpret_cast<LPARAM>(&find));
                if (windows.empty()) continue;
            }
            pixels.resize(size_t(w) * h);
            Convert(snap, o.area, pixels.data(), int(w * 4));
            BITMAPINFO bi = {};
            bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
            for (const HWND to : windows) {
                POINT at = o.at;
                if (!o.hwnd) ClientToScreen(to, &at);
                // (Without a clipper over its children too, as on the screen.)
                const HDC dc = o.hwnd ? GetDC(to) : GetDCEx(to, nullptr, DCX_CACHE);
                if (!dc) continue;
                SetDIBitsToDevice(dc, o.area.left - at.x, o.area.top - at.y, DWORD(w), DWORD(h), 0, 0, 0, UINT(h), pixels.data(),
                                  &bi, DIB_RGB_COLORS);
                ReleaseDC(to, dc);
            }
        }
        GdiFlush();
    } catch (const std::bad_alloc&) {  // (not shown there)
    }
    snap.buf->Release();
}

}  // namespace dd2d9
