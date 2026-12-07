// ddtest modes [classic | list]: the display sizes EnumDisplayModes lists under modes=.
//   (none)   modes=all, the default: the classic sizes that fit the screen among them, the
//            screen's own size too, each in 8, 16 and 32 bits, no size twice in a depth;
//   classic  modes=classic: the classic sizes that fit the screen alone;
//   list     modes=640x480,1024x768,800x600: those three, in the order given, in each depth.
// A size left out is still set by SetDisplayMode.
#include "ddtest.h"

#include <vector>

namespace {

struct Mode {
    DWORD w, h, bpp;
};

HRESULT WINAPI Collect(DDSURFACEDESC2* d, void* ctx) {
    static_cast<std::vector<Mode>*>(ctx)->push_back({d->dwWidth, d->dwHeight, d->ddpfPixelFormat.dwRGBBitCount});
    return DDENUMRET_OK;
}

}  // namespace

int RunModes(const char* cmd) {
    const bool classic = strstr(cmd, "classic") != nullptr, list = strstr(cmd, "list") != nullptr;
    IDirectDraw7* dd = nullptr;
    if (FAILED(DirectDrawCreateEx(nullptr, reinterpret_cast<void**>(&dd), IID_IDirectDraw7, nullptr))) return 1;
    std::vector<Mode> modes;
    const HRESULT hr = dd->EnumDisplayModes(0, nullptr, &modes, Collect);
    CHECK(SUCCEEDED(hr) && !modes.empty(), "modes: EnumDisplayModes lists %u modes (0x%08lx)", unsigned(modes.size()), hr);
    static const DWORD kClassic[][2] = {{320, 200}, {320, 240}, {400, 300}, {512, 384}, {640, 400}, {640, 480}, {800, 600},
                                        {1024, 768}, {1152, 864}, {1280, 720}, {1280, 960}, {1280, 1024}, {1600, 1200},
                                        {1920, 1080}};
    const DWORD sw = DWORD(GetSystemMetrics(SM_CXSCREEN)), sh = DWORD(GetSystemMetrics(SM_CYSCREEN));
    // Each depth's sizes, in the order listed.
    std::vector<Mode> by[3];
    bool depths = true, twice = false;
    for (const Mode& m : modes) {
        const int d = m.bpp == 8 ? 0 : m.bpp == 16 ? 1 : m.bpp == 32 ? 2 : -1;
        if (d < 0) {
            depths = false;
            continue;
        }
        for (const Mode& o : by[d]) twice |= o.w == m.w && o.h == m.h;
        by[d].push_back(m);
    }
    bool alike = by[0].size() == by[1].size() && by[1].size() == by[2].size();
    for (size_t i = 0; alike && i < by[0].size(); i++)
        alike = by[0][i].w == by[1][i].w && by[0][i].h == by[1][i].h && by[1][i].w == by[2][i].w && by[1][i].h == by[2][i].h;
    CHECK(depths && alike && !twice, "modes: 8, 16 and 32 bits alone, the same sizes in each, none twice (%u %u %u)",
          unsigned(by[0].size()), unsigned(by[1].size()), unsigned(by[2].size()));
    const std::vector<Mode>& s = by[2];
    const auto has = [&s](DWORD w, DWORD h) {
        for (const Mode& m : s)
            if (m.w == w && m.h == h) return true;
        return false;
    };
    if (list) {
        const bool ok = s.size() == 3 && s[0].w == 640 && s[0].h == 480 && s[1].w == 1024 && s[1].h == 768 && s[2].w == 800 &&
                        s[2].h == 600;
        CHECK(ok, "modes=640x480,1024x768,800x600: those three in that order (%u sizes, the first %lux%lu)", unsigned(s.size()),
              s.empty() ? 0 : s[0].w, s.empty() ? 0 : s[0].h);
    } else {
        size_t fit = 0;
        bool all = true;
        for (const auto& c : kClassic)
            if (c[0] <= sw && c[1] <= sh) fit++, all &= has(c[0], c[1]);
        if (classic) {
            CHECK(all && s.size() == fit, "modes=classic: the %u classic sizes that fit the screen alone (%u listed)", unsigned(fit),
                  unsigned(s.size()));
        } else {
            CHECK(all && has(sw, sh) && s.size() >= fit, "modes=all: the classic sizes that fit and the screen's own %lux%lu "
                  "(%u listed, %u classic)", sw, sh, unsigned(s.size()), unsigned(fit));
        }
    }
    // A size the list leaves out is still set.
    HWND hwnd = MakeWindow(WS_POPUP, 640, 480);
    dd->SetCooperativeLevel(hwnd, DDSCL_EXCLUSIVE | DDSCL_FULLSCREEN);
    const HRESULT set = dd->SetDisplayMode(512, 384, 16, 0, 0);
    DDSURFACEDESC2 cur = {};
    cur.dwSize = sizeof(cur);
    dd->GetDisplayMode(&cur);
    CHECK(SUCCEEDED(set) && cur.dwWidth == 512 && cur.dwHeight == 384, "modes: SetDisplayMode takes 512x384%s (0x%08lx, now %lux%lu)",
          has(512, 384) ? "" : ", a size not listed", set, cur.dwWidth, cur.dwHeight);
    dd->RestoreDisplayMode();
    dd->SetCooperativeLevel(hwnd, DDSCL_NORMAL);
    dd->Release();
    DestroyWindow(hwnd);
    return 0;
}
