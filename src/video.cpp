// Videos that Windows' own player (MCI: mciavi32, the "avivideo" and "digitalvideo" devices)
// draws into the game's window, in a display mode of dd2d9's own (shown scaled or in a
// window). The game places the picture with "put <alias> destination at x y w h" in its
// window's coordinates as it sees them (its mode's: GetClientRect answers so, input.cpp),
// and the player draws there in the window's real ones: the movie came out at its size in
// the corner of the screen (Street Fighter Zero: 320x240 at the top left of 1920x1080).
// dd2d9 points the game's imports of mciSendStringA/W at its own, which put the picture
// where the game's image is: the rectangle scaled and moved as the image is. A device the
// game shows in that window without a destination gets its natural size there, scaled too.
// The player's own window control (MCIWnd, msvfw32's MCIWndCreate) likewise: a child window
// of the game's, which the game moves and sizes in its mode's coordinates (MoveWindow,
// SetWindowPos) and in which it places the picture (MCIWNDM_PUT_DEST): both scaled too
// (Rockman X4's movies, at their size in the corner). Only the command strings and those
// calls are translated, and the command interface (mciSendCommand) likewise, only for the
// window dd2d9 shows the game in.
#include "hooks.h"

#include <mmsystem.h>
#include <digitalv.h>

#include <cctype>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>

namespace dd2d9 {

namespace {

using SendStringAFn = MCIERROR(WINAPI*)(LPCSTR, LPSTR, UINT, HWND);
using SendStringWFn = MCIERROR(WINAPI*)(LPCWSTR, LPWSTR, UINT, HWND);
SendStringAFn g_sendStringA;
SendStringWFn g_sendStringW;

// winmm's mciSendStringA, for dd2d9's own commands (the game may import only the W one).
SendStringAFn RealSendStringA() {
    if (g_sendStringA) return g_sendStringA;
    static const SendStringAFn f = [] {
        HMODULE m = GetModuleHandleW(L"winmm.dll");
        return m ? reinterpret_cast<SendStringAFn>(reinterpret_cast<void*>(GetProcAddress(m, "mciSendStringA"))) : nullptr;
    }();
    return f;
}

// The game's MCI devices drawing into a window: by alias (lower case), the window and
// whether the game placed the picture itself. Under g_videoLock, which is never held while
// the image's position is asked (ToReal, InWindowToReal: g_lock, taken by any thread that
// may also move a window and so come here).
struct Device {
    HWND window;
    bool placed;
};
CRITICAL_SECTION g_videoLock;
std::map<std::string, Device>* g_devices;
volatile LONG g_devicesShown;  // g_devices' size (read without the lock)

void InitOnce() {
    static const bool done = [] {
        InitializeCriticalSection(&g_videoLock);
        g_devices = new std::map<std::string, Device>;
        return true;
    }();
    (void)done;
}

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::vector<std::string> Split(const std::string& s) {
    // Words split at spaces; a quoted one ("K:\DRM-Free Games\...\Z3.AVI", MCI's own quoting
    // of a device name with spaces) is one, its quotes kept, so a command rebuilt from the
    // words is the same command. Street Fighter Zero names its movies by their paths: from a
    // folder with spaces in its name, each word of the path was taken for a word of the
    // command, the device wasn't known, and its picture wasn't moved.
    std::vector<std::string> t;
    size_t i = 0;
    while (i < s.size()) {
        while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i]))) i++;
        size_t j = i;
        bool quoted = false;
        while (j < s.size() && (quoted || !std::isspace(static_cast<unsigned char>(s[j])))) {
            if (s[j] == '"') quoted = !quoted;
            j++;
        }
        if (j > i) t.push_back(s.substr(i, j - i));
        i = j;
    }
    return t;
}

// A device's name as dd2d9 keeps it (its quotes taken off, lower case: MCI's names don't
// depend on case), and as it goes into a command of dd2d9's own (quoted when it has a space).
std::string Name(const std::string& word) {
    std::string n;
    for (char c : word)
        if (c != '"') n += char(std::tolower(static_cast<unsigned char>(c)));
    return n;
}

std::string Quoted(const std::string& name) {
    return name.find(' ') == std::string::npos ? name : "\"" + name + "\"";
}

// A decimal number (a window handle printed with %u or %d, a coordinate).
bool Number(const std::string& s, long* v) {
    if (s.empty()) return false;
    char* end = nullptr;
    *v = long(std::strtoll(s.c_str(), &end, 10));
    return end && *end == 0;
}

// The game's rectangle (x, y, width, height in its window's coordinates as it sees them) in
// the window's real client coordinates, where the image is. False when `window` isn't the
// one the game's mode is shown scaled in.
bool ToReal(HWND window, long r[4]) {
    RECT image;
    SIZE mode;
    HWND shown;
    if (!GameImage(&image, &mode, &shown) || shown != window || mode.cx <= 0 || mode.cy <= 0) return false;
    MapWindowPoints(nullptr, window, reinterpret_cast<POINT*>(&image), 2);  // into client coordinates
    const LONG iw = image.right - image.left, ih = image.bottom - image.top;
    auto x = [&](long v) { return long(image.left + LONG(int64_t(v) * iw / mode.cx)); };
    auto y = [&](long v) { return long(image.top + LONG(int64_t(v) * ih / mode.cy)); };
    const long left = x(r[0]), top = y(r[1]), right = x(r[0] + r[2]), bottom = y(r[1] + r[3]);
    r[0] = left;
    r[1] = top;
    r[2] = right - left;
    r[3] = bottom - top;
    return true;
}

void Recount() {  // g_videoLock held: g_devicesShown updated
    InterlockedExchange(&g_devicesShown, LONG(g_devices->size()));
}

// The device's natural size placed where the image is (a device shown without a
// destination of the game's). Not under g_videoLock (MCI may call back into the window).
void PlaceNatural(const std::string& alias, HWND window) {
    const SendStringAFn send = RealSendStringA();
    if (!send) return;
    char out[128] = {};
    if (send(("where " + Quoted(alias) + " source").c_str(), out, sizeof(out), nullptr) != 0) return;
    const std::vector<std::string> t = Split(out);
    long r[4];
    if (t.size() != 4 || !Number(t[0], &r[0]) || !Number(t[1], &r[1]) || !Number(t[2], &r[2]) || !Number(t[3], &r[3]))
        return;
    r[0] = r[1] = 0;
    if (!ToReal(window, r)) return;
    const std::string cmd = "put " + Quoted(alias) + " destination at " + std::to_string(r[0]) + " " + std::to_string(r[1]) +
                            " " + std::to_string(r[2]) + " " + std::to_string(r[3]);
    const MCIERROR e = send(cmd.c_str(), nullptr, 0, nullptr);
    DD2D9_LOG("video \"%s\": shown at its natural size where the image is (%s): %lu", alias.c_str(), cmd.c_str(),
              static_cast<unsigned long>(e));
}

// The game's command, as dd2d9 sends it on (the same string unless translated), and what
// to do around it. `natural`: the alias to place at its natural size first (play).
std::string Translate(const std::string& cmd, std::string* natural, HWND* naturalWindow) {
    const std::vector<std::string> t = Split(cmd);
    if (t.size() < 2) return cmd;
    const std::string verb = Lower(t[0]), alias = Name(t[1]);
    InitOnce();
    EnterCriticalSection(&g_videoLock);
    std::string out = cmd;
    // "put ... destination at x y w h": the window it draws in and where the numbers are,
    // translated once the lock is let go.
    HWND putWindow = nullptr;
    size_t putAt = 0;
    long r[4] = {};
    if (verb == "window" && t.size() >= 4 && Lower(t[2]) == "handle") {
        long h;
        if (Lower(t[3]) == "default") g_devices->erase(alias);
        else if (Number(t[3], &h)) (*g_devices)[alias] = Device{reinterpret_cast<HWND>(intptr_t(h)), false};
        Recount();
    } else if (verb == "put" && g_devices->count(alias)) {
        Device& d = (*g_devices)[alias];
        // put <alias> destination [at x y w h] [wait|notify...]
        for (size_t i = 2; i < t.size(); i++) {
            if (Lower(t[i]) != "destination") continue;
            d.placed = true;
            if (i + 5 < t.size() && Lower(t[i + 1]) == "at" && Number(t[i + 2], &r[0]) && Number(t[i + 3], &r[1]) &&
                Number(t[i + 4], &r[2]) && Number(t[i + 5], &r[3])) {
                putWindow = d.window;
                putAt = i;
            } else if (i + 1 >= t.size() || Lower(t[i + 1]) != "at") {
                d.placed = false;  // back to the default: the natural size, placed at the next play
            }
            break;
        }
    } else if (verb == "play" && g_devices->count(alias)) {
        const Device& d = (*g_devices)[alias];
        if (!d.placed) {  // (placed only if that window shows the game's image: PlaceNatural)
            *natural = alias;
            *naturalWindow = d.window;
        }
        // "play ... window" (not full screen) for a device already drawing in the game's
        // window: the word is left out. The old player played there all the same; Windows 11's
        // opened a player window of its own at the movie's size in the corner of the screen,
        // with its controls (Richman 4's "play vfw window from 0 notify").
        std::string s = t[0] + " " + t[1];
        bool dropped = false;
        for (size_t k = 2; k < t.size(); k++) {
            if (Lower(t[k]) == "window") {
                dropped = true;
                continue;
            }
            s += " " + t[k];
        }
        if (dropped) {
            DD2D9_LOG("video \"%s\": played in the game's window (\"window\" left out of \"%s\")", alias.c_str(), cmd.c_str());
            out = s;
        }
    }
    LeaveCriticalSection(&g_videoLock);
    if (putWindow) {
        const long g[4] = {r[0], r[1], r[2], r[3]};
        if (ToReal(putWindow, r)) {
            std::string s = t[0] + " " + t[1];
            for (size_t k = 2; k < t.size(); k++) {
                s += " ";
                if (k >= putAt + 2 && k <= putAt + 5) s += std::to_string(r[k - putAt - 2]);
                else s += t[k];
            }
            DD2D9_LOG("video \"%s\": destination %ld,%ld %ldx%ld in the game's coordinates, %ld,%ld %ldx%ld on the screen",
                      alias.c_str(), g[0], g[1], g[2], g[3], r[0], r[1], r[2], r[3]);
            out = s;
        }
    }
    return out;
}

// A device opened with a command string in its own child window of the game's (see
// "mciSendCommand" below, where it joins the command interface's devices), and the devices
// a "close" makes dd2d9 forget (StringClose: known again if the close fails).
struct StringClose;
StringClose* BeforeStringCommand(const std::string& cmd);
void AfterStringCommand(const std::string& cmd, MCIERROR e, StringClose* closed);

MCIERROR WINAPI HookSendStringA(LPCSTR cmd, LPSTR ret, UINT len, HWND callback) {
    if (!cmd) return DD2D9_NEXT(g_sendStringA)(cmd, ret, len, callback);
    std::string natural;
    HWND naturalWindow = nullptr;
    const std::string sent = Translate(cmd, &natural, &naturalWindow);
    if (!natural.empty()) PlaceNatural(natural, naturalWindow);
    StringClose* const closed = BeforeStringCommand(cmd);
    const MCIERROR e = DD2D9_NEXT(g_sendStringA)(sent.c_str(), ret, len, callback);
    AfterStringCommand(cmd, e, closed);
    return e;
}

MCIERROR WINAPI HookSendStringW(LPCWSTR cmd, LPWSTR ret, UINT len, HWND callback) {
    if (!cmd) return DD2D9_NEXT(g_sendStringW)(cmd, ret, len, callback);
    // Commands are ASCII (aliases and file names aside, passed on as they were): translated
    // only when every character is.
    std::string a;
    for (const wchar_t* p = cmd; *p; p++) {
        if (*p > 0x7F) return DD2D9_NEXT(g_sendStringW)(cmd, ret, len, callback);
        a += char(*p);
    }
    std::string natural;
    HWND naturalWindow = nullptr;
    const std::string sent = Translate(a, &natural, &naturalWindow);
    if (!natural.empty()) PlaceNatural(natural, naturalWindow);
    StringClose* const closed = BeforeStringCommand(a);
    MCIERROR e;
    if (sent == a) {
        e = DD2D9_NEXT(g_sendStringW)(cmd, ret, len, callback);
    } else {
        const std::wstring w(sent.begin(), sent.end());
        e = DD2D9_NEXT(g_sendStringW)(w.c_str(), ret, len, callback);
    }
    AfterStringCommand(a, e, closed);
    return e;
}

// ---------------------------------------------------------------- mciSendCommand
// The same through the command interface (Road Rash: its movies at their size, doubled, in
// the corner of the screen). Devices by ID. A device opened with a child window style in a
// window of the game's (MCI_DGV_OPEN_PARENT, MCI_DGV_OPEN_WS: the player's own window inside
// the game's, or inside a popup the game made over its screen, see ScaledPopup) gets that
// window where the picture goes, scaled, and the picture filling it: the rest of the window
// it is in stays the game's (a window covering it all, the picture in part of it, left the
// rest unpainted: Road Rash's menu showed through around its race intros). Unless the game
// places the player's window itself: then that is scaled, and the picture in it. A device
// drawing in the game's window itself (MCI_WINDOW with its handle) gets the picture placed as
// with "put ... destination".
using SendCommandFn = MCIERROR(WINAPI*)(MCIDEVICEID, UINT, DWORD_PTR, DWORD_PTR);
SendCommandFn g_sendCommandA, g_sendCommandW;

struct CmdDevice {
    HWND window;      // the game's window (or popup) it draws in or inside
    bool child;       // in its own child window of `window` (else in `window` itself)
    HWND parent;      // opened in a child window of this one (MCI_WINDOW's default: back to it)
    bool placed;      // the game gave a destination
    bool gameWindow;  // the game placed the child window itself (MCI_PUT with MCI_DGV_PUT_WINDOW, or moving it)
    HWND own;         // that child window (MCI_STATUS's MCI_DGV_STATUS_HWND), for the game moving it
};
std::map<MCIDEVICEID, CmdDevice>* g_cmdDevices;  // under g_videoLock
volatile LONG g_cmdShown;                         // its size (read without the lock)

void RecountAll() {  // g_videoLock held
    InterlockedExchange(&g_cmdShown, LONG(g_cmdDevices->size()));
}

SendCommandFn RealSendCommandA() {
    if (g_sendCommandA) return g_sendCommandA;
    static const SendCommandFn f = [] {
        HMODULE m = GetModuleHandleW(L"winmm.dll");
        return m ? reinterpret_cast<SendCommandFn>(reinterpret_cast<void*>(GetProcAddress(m, "mciSendCommandA"))) : nullptr;
    }();
    return f;
}

// The device's own window (opened with a child window style), as the player reports it.
HWND DeviceWindow(MCIDEVICEID id) {
    const SendCommandFn send = RealSendCommandA();
    if (!send) return nullptr;
    MCI_DGV_STATUS_PARMSA p = {};
    p.dwItem = MCI_DGV_STATUS_HWND;
    if (send(id, MCI_STATUS, MCI_STATUS_ITEM, reinterpret_cast<DWORD_PTR>(&p)) != 0) return nullptr;
    return reinterpret_cast<HWND>(p.dwReturn);
}

// A rectangle of the game's (x, y, width, height) in `window`'s real client coordinates: in a
// popup of the game's (placed and sized already), scaled; in the game's window, scaled and
// moved as the image is.
bool InWindowToReal(HWND window, long r[4]) {
    double sx, sy;
    if (!ScaledPopup(window, &sx, &sy)) return ToReal(window, r);
    const long left = long(r[0] * sx), top = long(r[1] * sy), right = long((r[0] + r[2]) * sx),
               bottom = long((r[1] + r[3]) * sy);
    r[0] = left, r[1] = top, r[2] = right - left, r[3] = bottom - top;
    return true;
}

// The real destination for the game's picture rectangle r (x, y, width, height) on device d;
// window: where to put its child window first (width 0: leave it). False: not translated.
bool PictureToReal(const CmdDevice& d, long r[4], long window[4]) {
    window[2] = 0;
    if (!d.child) return InWindowToReal(d.window, r);
    if (d.gameWindow) {
        // In the child window the game placed (scaled with it): the picture scaled, not moved.
        long s[4] = {0, 0, 1000, 1000};
        if (!InWindowToReal(d.window, s)) return false;
        const double sx = s[2] / 1000.0, sy = s[3] / 1000.0;
        const long left = long(r[0] * sx), top = long(r[1] * sy), right = long((r[0] + r[2]) * sx),
                   bottom = long((r[1] + r[3]) * sy);
        r[0] = left, r[1] = top, r[2] = right - left, r[3] = bottom - top;
        return true;
    }
    // The child window where the picture goes (as the game sees it, the window at its 0,0 the
    // size of the window it is in), the picture filling it.
    if (!InWindowToReal(d.window, r)) return false;
    for (int i = 0; i < 4; i++) window[i] = r[i];
    r[0] = r[1] = 0;
    return true;
}

void PutChildWindow(MCIDEVICEID id, const long w[4]) {  // g_videoLock not held
    const SendCommandFn send = RealSendCommandA();
    if (!send || w[2] <= 0) return;
    MCI_DGV_PUT_PARMS p = {};
    p.rc = RECT{w[0], w[1], w[2], w[3]};  // (left, top, width, height)
    const MCIERROR e = send(id, MCI_PUT, MCI_DGV_PUT_WINDOW | MCI_DGV_RECT, reinterpret_cast<DWORD_PTR>(&p));
    DD2D9_LOG("video device %u: its window where the picture goes, %ld,%ld %ldx%ld: %lu", id, w[0], w[1], w[2], w[3],
              static_cast<unsigned long>(e));
}

// The device's natural size, placed (a device played without a destination of the game's).
void PlaceNaturalCmd(MCIDEVICEID id, const CmdDevice& d) {  // g_videoLock not held
    const SendCommandFn send = RealSendCommandA();
    if (!send) return;
    MCI_DGV_RECT_PARMS where = {};
    if (send(id, MCI_WHERE, MCI_DGV_WHERE_SOURCE, reinterpret_cast<DWORD_PTR>(&where)) != 0) return;
    long r[4] = {0, 0, where.rc.right, where.rc.bottom}, w[4];  // (MCI's rectangles: width and height)
    if (!PictureToReal(d, r, w)) return;
    PutChildWindow(id, w);
    MCI_DGV_PUT_PARMS p = {};
    p.rc = RECT{r[0], r[1], r[2], r[3]};
    const MCIERROR e = send(id, MCI_PUT, MCI_DGV_PUT_DESTINATION | MCI_DGV_RECT, reinterpret_cast<DWORD_PTR>(&p));
    DD2D9_LOG("video device %u: shown at its natural size where the image is (%ld,%ld %ldx%ld): %lu", id, r[0], r[1],
              r[2], r[3], static_cast<unsigned long>(e));
}

// Devices forgotten for a close that failed (e): they are still open.
void KnowAgain(const std::map<MCIDEVICEID, CmdDevice>& closed, MCIERROR e) {
    EnterCriticalSection(&g_videoLock);
    for (const auto& d : closed) g_cmdDevices->insert(d);  // (not over one opened meanwhile)
    RecountAll();
    LeaveCriticalSection(&g_videoLock);
    DD2D9_LOG("video: a close that failed (%lu): %u device%s still shown", static_cast<unsigned long>(e),
              unsigned(closed.size()), closed.size() == 1 ? "" : "s");
}

// MCI_OPEN: a device opened in a child window of the game's is known from then on.
MCIERROR OpenDevice(SendCommandFn real, MCIDEVICEID id, DWORD_PTR flags, DWORD_PTR parms) {
    const MCIERROR e = real(id, MCI_OPEN, flags, parms);
    // (The A and W structures have the same layout: the strings aren't read.)
    const auto* o = reinterpret_cast<const MCI_DGV_OPEN_PARMSA*>(parms);
    if (e == 0 && o && (flags & MCI_DGV_OPEN_PARENT) && o->hWndParent && (flags & MCI_DGV_OPEN_WS) &&
        (o->dwStyle & WS_CHILD)) {
        const HWND own = DeviceWindow(o->wDeviceID);  // (not under g_videoLock: an MCI call)
        EnterCriticalSection(&g_videoLock);
        if (!g_cmdDevices) g_cmdDevices = new std::map<MCIDEVICEID, CmdDevice>;
        (*g_cmdDevices)[o->wDeviceID] = CmdDevice{o->hWndParent, true, o->hWndParent, false, false, own};
        RecountAll();
        LeaveCriticalSection(&g_videoLock);
        DD2D9_LOG("video device %u: opened in a child window of %p", o->wDeviceID, static_cast<void*>(o->hWndParent));
    }
    return e;
}

// MCI_CLOSE. Forgotten before it closes, and known again if the close fails: the device goes on
// playing then. Harukaze closes its CD player, whose ID its intro movie then gets, and
// a second thread of its closes that ID once more as the movie starts: Windows
// refuses (a device answers only the thread that opened it), but dd2d9 had forgotten
// the movie, and the screen's refresh blanked it four times a second.
MCIERROR CloseDevice(SendCommandFn real, MCIDEVICEID id, DWORD_PTR flags, DWORD_PTR parms) {
    std::map<MCIDEVICEID, CmdDevice> closed;
    EnterCriticalSection(&g_videoLock);
    if (g_cmdDevices) {
        if (id == MCI_ALL_DEVICE_ID) closed.swap(*g_cmdDevices);
        else if (auto it = g_cmdDevices->find(id); it != g_cmdDevices->end()) {
            closed.insert(*it);
            g_cmdDevices->erase(it);
        }
        RecountAll();
    }
    LeaveCriticalSection(&g_videoLock);
    const MCIERROR e = real(id, MCI_CLOSE, flags, parms);
    if (e != 0 && !closed.empty()) KnowAgain(closed, e);
    return e;
}

// MCI_PUT on device d (a copy of what is known of it): `put` the call's rectangle in real
// coordinates, `window` where to put the child window first. False: not translated.
bool PutToReal(MCIDEVICEID id, DWORD_PTR flags, DWORD_PTR parms, CmdDevice& d, MCI_DGV_PUT_PARMS& put,
               long (&window)[4]) {
    bool translated = false;
    // (The rectangle is read only when the game says it gave one: MCI_DGV_RECT.)
    if (flags & MCI_DGV_RECT) put = *reinterpret_cast<const MCI_DGV_PUT_PARMS*>(parms);
    // (One call may place both the window and the picture, the same rectangle for both.)
    const RECT given = put.rc;
    bool setWindow = false, setPlaced = false;  // what this call decided, to write back alone
    if ((flags & MCI_DGV_PUT_WINDOW) && d.child && (flags & MCI_DGV_RECT)) {
        // The game placing the player's window inside its own: as an MCIWnd window is.
        long r[4] = {given.left, given.top, given.right, given.bottom};
        if (InWindowToReal(d.window, r)) {
            put.rc = RECT{r[0], r[1], r[2], r[3]};
            d.gameWindow = translated = setWindow = true;
        }
    }
    if ((flags & MCI_DGV_PUT_DESTINATION) && !((flags & MCI_DGV_PUT_WINDOW) && translated)) {
        d.placed = (flags & MCI_DGV_RECT) != 0;
        setPlaced = true;
        if (d.placed) {
            const long g[4] = {given.left, given.top, given.right, given.bottom};
            long r[4] = {g[0], g[1], g[2], g[3]};
            if (PictureToReal(d, r, window)) {
                put.rc = RECT{r[0], r[1], r[2], r[3]};
                translated = true;
                DD2D9_LOG("video device %u: destination %ld,%ld %ldx%ld in the game's coordinates, %ld,%ld %ldx%ld %s", id,
                          g[0], g[1], g[2], g[3], r[0], r[1], r[2], r[3],
                          d.child ? "in its window" : "on the screen");
            }
        }
    }
    // (Only those: the game may have moved the player's window on another thread meanwhile,
    // DeviceWindowToReal setting gameWindow.)
    EnterCriticalSection(&g_videoLock);
    if (auto it = g_cmdDevices->find(id); it != g_cmdDevices->end()) {
        if (setWindow) it->second.gameWindow = true;
        if (setPlaced) it->second.placed = d.placed;
    }
    LeaveCriticalSection(&g_videoLock);
    return translated;
}

MCIERROR SendCommand(SendCommandFn real, MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR parms) {
    InitOnce();
    if (msg == MCI_OPEN) return OpenDevice(real, id, flags, parms);
    if (msg == MCI_CLOSE) return CloseDevice(real, id, flags, parms);
    EnterCriticalSection(&g_videoLock);
    if (!g_cmdDevices) g_cmdDevices = new std::map<MCIDEVICEID, CmdDevice>;
    auto& devs = *g_cmdDevices;
    MCI_DGV_PUT_PARMS put = {};
    bool translated = false, natural = false, isPut = false;
    long window[4] = {0, 0, 0, 0};  // where to put the child window first (width 0: nowhere)
    CmdDevice dev = {};  // (a copy: translated without the lock)
    if (msg == MCI_WINDOW && parms && (flags & MCI_DGV_WINDOW_HWND)) {
        const HWND h = reinterpret_cast<const MCI_DGV_WINDOW_PARMSA*>(parms)->hWnd;
        auto it = devs.find(id);
        const HWND parent = it != devs.end() ? it->second.parent : nullptr;
        if (h != MCI_DGV_WINDOW_DEFAULT) devs[id] = CmdDevice{h, false, parent, false, false, nullptr};
        else if (parent) devs[id] = CmdDevice{parent, true, parent, false, false, it->second.own};  // (its own window again)
        else if (it != devs.end()) devs.erase(it);
        RecountAll();
    } else if (msg == MCI_PUT && parms && devs.count(id)) {
        dev = devs[id];
        isPut = true;
    } else if (msg == MCI_PLAY && devs.count(id)) {
        dev = devs[id];
        natural = !dev.placed;
    }
    LeaveCriticalSection(&g_videoLock);
    if (isPut) translated = PutToReal(id, flags, parms, dev, put, window);
    PutChildWindow(id, window);
    if (natural) PlaceNaturalCmd(id, dev);
    if (translated) return real(id, msg, flags, reinterpret_cast<DWORD_PTR>(&put));
    return real(id, msg, flags, parms);
}

MCIERROR WINAPI HookSendCommandA(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR parms) {
    return SendCommand(DD2D9_NEXT(g_sendCommandA), id, msg, flags, parms);
}

MCIERROR WINAPI HookSendCommandW(MCIDEVICEID id, UINT msg, DWORD_PTR flags, DWORD_PTR parms) {
    return SendCommand(DD2D9_NEXT(g_sendCommandW), id, msg, flags, parms);
}

// The command strings' devices by ID (winmm's mciGetDeviceIDA).
MCIDEVICEID DeviceId(const std::string& alias) {
    using Fn = MCIDEVICEID(WINAPI*)(LPCSTR);
    static const Fn f = [] {
        HMODULE m = GetModuleHandleW(L"winmm.dll");
        return m ? reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(m, "mciGetDeviceIDA"))) : nullptr;
    }();
    return f ? f(alias.c_str()) : 0;
}

// "open <file> ... alias <a> parent <window> style child": the player's own child window in
// the game's, as with MCI_DGV_OPEN_PARENT. Rockman X Math opens its movies so, asks for
// the window ("status ... window handle") and centres it with MoveWindow in its 640x480:
// the movie played at its size in the corner of the screen. Played without a destination,
// it gets its natural size, scaled, as through the command interface; closed, forgotten
// (before it closes, and known again if the close fails: see CloseDevice).
struct StringClose {
    std::map<std::string, Device> byAlias;
    std::map<MCIDEVICEID, CmdDevice> byId;
};

StringClose* BeforeStringCommand(const std::string& cmd) {
    const std::vector<std::string> t = Split(cmd);
    if (t.size() < 2) return nullptr;
    const std::string verb = Lower(t[0]), alias = Name(t[1]);
    if (verb != "play" && verb != "close") return nullptr;
    const bool close = verb == "close", all = alias == "all";
    StringClose closed;
    InitOnce();
    EnterCriticalSection(&g_videoLock);
    if (close) {
        if (all) closed.byAlias.swap(*g_devices);
        else if (auto it = g_devices->find(alias); it != g_devices->end()) {
            closed.byAlias.insert(*it);
            g_devices->erase(it);
        }
        Recount();
    }
    const bool anyById = g_cmdDevices && !g_cmdDevices->empty();
    LeaveCriticalSection(&g_videoLock);
    const MCIDEVICEID id = !anyById ? 0 : all ? MCI_ALL_DEVICE_ID : DeviceId(alias);  // (not under the lock)
    bool natural = false;
    CmdDevice dev = {};
    if (id) {
        EnterCriticalSection(&g_videoLock);
        if (close) {
            if (id == MCI_ALL_DEVICE_ID) closed.byId.swap(*g_cmdDevices);
            else if (auto it = g_cmdDevices->find(id); it != g_cmdDevices->end()) {
                closed.byId.insert(*it);
                g_cmdDevices->erase(it);
            }
            RecountAll();
        } else if (g_cmdDevices->count(id)) {
            dev = (*g_cmdDevices)[id];
            natural = !dev.placed;
        }
        LeaveCriticalSection(&g_videoLock);
    }
    if (natural) PlaceNaturalCmd(id, dev);
    return closed.byAlias.empty() && closed.byId.empty() ? nullptr : new StringClose(std::move(closed));
}

void AfterStringCommand(const std::string& cmd, MCIERROR e, StringClose* closed) {
    if (closed) {
        if (e != 0) {
            EnterCriticalSection(&g_videoLock);
            for (const auto& d : closed->byAlias) g_devices->insert(d);  // (not over one opened meanwhile)
            Recount();
            LeaveCriticalSection(&g_videoLock);
            if (!closed->byId.empty()) KnowAgain(closed->byId, e);
            else DD2D9_LOG("video: a close that failed (%lu): its device still shown", static_cast<unsigned long>(e));
        }
        delete closed;
    }
    if (e != 0) return;
    const std::vector<std::string> t = Split(cmd);
    if (t.size() < 2 || Lower(t[0]) != "open") return;
    std::string alias;
    long parent = 0;
    bool child = false;
    for (size_t i = 2; i + 1 < t.size(); i++) {
        const std::string k = Lower(t[i]);
        if (k == "alias") alias = Name(t[i + 1]);
        else if (k == "parent") Number(t[i + 1], &parent);
        else if (k == "style") {
            long v;
            child = Lower(t[i + 1]) == "child" || (Number(t[i + 1], &v) && (DWORD(v) & WS_CHILD));
        }
    }
    if (alias.empty() || !parent || !child) return;
    const HWND window = reinterpret_cast<HWND>(intptr_t(parent));
    const MCIDEVICEID id = DeviceId(alias);
    if (!id) return;
    const HWND own = DeviceWindow(id);
    InitOnce();
    EnterCriticalSection(&g_videoLock);
    if (!g_cmdDevices) g_cmdDevices = new std::map<MCIDEVICEID, CmdDevice>;
    (*g_cmdDevices)[id] = CmdDevice{window, true, window, false, false, own};
    RecountAll();
    LeaveCriticalSection(&g_videoLock);
    DD2D9_LOG("video \"%s\" (device %u): opened in a child window %p of %p", alias.c_str(), id, static_cast<void*>(own),
              static_cast<void*>(window));
}

// Whether a handle of the game's names this window: the whole handle, or its low half alone,
// which Windows takes for the same window (Harukaze keeps the player's window handle in 16
// bits, as a Windows 95 handle fitted).
bool SameWindow(HWND window, HWND given) {
    const uintptr_t w = reinterpret_cast<uintptr_t>(window), g = reinterpret_cast<uintptr_t>(given);
    return w == g || (g && !HIWORD(g) && LOWORD(g) == LOWORD(w));
}

// The game moving or sizing a device's own child window (MoveWindow, SetWindowPos): in its
// mode's coordinates, scaled as an MCIWnd window is; the device then counts as placed by the
// game (its picture scaled with the window). False: not one.
bool DeviceWindowToReal(HWND h, long r[4]) {
    if (!h || !g_cmdShown) return false;
    InitOnce();
    HWND window = nullptr;
    EnterCriticalSection(&g_videoLock);
    if (g_cmdDevices)
        for (const auto& d : *g_cmdDevices)
            if (d.second.child && SameWindow(d.second.own, h)) {
                window = d.second.window;
                break;
            }
    LeaveCriticalSection(&g_videoLock);
    if (!window || !InWindowToReal(window, r)) return false;
    EnterCriticalSection(&g_videoLock);
    for (auto& d : *g_cmdDevices)
        if (d.second.child && SameWindow(d.second.own, h)) {
            d.second.gameWindow = true;
            break;
        }
    LeaveCriticalSection(&g_videoLock);
    return true;
}

// ---------------------------------------------------------------- MCIWnd
using MoveWindowFn = BOOL(WINAPI*)(HWND, int, int, int, int, BOOL);
using SetWindowPosFn = BOOL(WINAPI*)(HWND, HWND, int, int, int, int, UINT);
using SendMessageFn = LRESULT(WINAPI*)(HWND, UINT, WPARAM, LPARAM);
MoveWindowFn g_moveWindow;
SetWindowPosFn g_setWindowPos;
SendMessageFn g_sendMessageA, g_sendMessageW;
constexpr UINT kPutDest = WM_USER + 143;  // MCIWNDM_PUT_DEST

// An MCIWnd window inside the window the game's mode is shown in (its parent): that window.
HWND MciWndParent(HWND h) {
    if (!h || !(GetWindowLongW(h, GWL_STYLE) & WS_CHILD)) return nullptr;
    char cls[16] = {};
    if (!GetClassNameA(h, cls, sizeof(cls)) || lstrcmpiA(cls, "MCIWndClass") != 0) return nullptr;
    return GetParent(h);
}

// Where the image is in `parent`'s client area, and the scale from the game's coordinates.
bool Scale(HWND parent, double* sx, double* sy) {
    RECT image;
    SIZE mode;
    HWND shown;
    if (!GameImage(&image, &mode, &shown) || shown != parent || mode.cx <= 0 || mode.cy <= 0) return false;
    *sx = double(image.right - image.left) / mode.cx;
    *sy = double(image.bottom - image.top) / mode.cy;
    return true;
}

// The game moving, sizing or showing a window itself (these hooks, which only the game's
// modules call: dd2d9's own calls aren't patched): see GameSizingWindow. Counted across
// threads: a window's changes come in its own thread, which may not be the caller's.
volatile LONG g_gameSizing;
struct GameSizing {
    GameSizing() { InterlockedIncrement(&g_gameSizing); }
    ~GameSizing() { InterlockedDecrement(&g_gameSizing); }
};

using ShowWindowFn = BOOL(WINAPI*)(HWND, int);
using SetWindowPlacementFn = BOOL(WINAPI*)(HWND, const WINDOWPLACEMENT*);
using EndDeferWindowPosFn = BOOL(WINAPI*)(HDWP);
ShowWindowFn g_showWindow;
SetWindowPlacementFn g_setWindowPlacement;
EndDeferWindowPosFn g_endDeferWindowPos;

BOOL WINAPI HookShowWindow(HWND h, int cmd) {
    const GameSizing sizing;
    return DD2D9_NEXT(g_showWindow)(h, cmd);
}

BOOL WINAPI HookSetWindowPlacement(HWND h, const WINDOWPLACEMENT* wp) {
    const GameSizing sizing;
    return DD2D9_NEXT(g_setWindowPlacement)(h, wp);
}

BOOL WINAPI HookEndDeferWindowPos(HDWP d) {
    const GameSizing sizing;
    return DD2D9_NEXT(g_endDeferWindowPos)(d);
}

BOOL WINAPI HookMoveWindow(HWND h, int x, int y, int w, int ht, BOOL repaint) {
    const GameSizing sizing;
    {
        long r[4] = {x, y, w, ht};
        if (DeviceWindowToReal(h, r)) {
            DD2D9_LOG("video window %p: %d,%d %dx%d in the game's coordinates, %ld,%ld %ldx%ld on the screen",
                      static_cast<void*>(h), x, y, w, ht, r[0], r[1], r[2], r[3]);
            return DD2D9_NEXT(g_moveWindow)(h, int(r[0]), int(r[1]), int(r[2]), int(r[3]), repaint);
        }
    }
    if (const HWND parent = MciWndParent(h)) {
        long r[4] = {x, y, w, ht};
        if (ToReal(parent, r)) {
            DD2D9_LOG("video window %p: %d,%d %dx%d in the game's coordinates, %ld,%ld %ldx%ld on the screen",
                      static_cast<void*>(h), x, y, w, ht, r[0], r[1], r[2], r[3]);
            return DD2D9_NEXT(g_moveWindow)(h, int(r[0]), int(r[1]), int(r[2]), int(r[3]), repaint);
        }
    }
    return DD2D9_NEXT(g_moveWindow)(h, x, y, w, ht, repaint);
}

BOOL WINAPI HookSetWindowPos(HWND h, HWND after, int x, int y, int w, int ht, UINT flags) {
    const GameSizing sizing;
    if ((flags & (SWP_NOMOVE | SWP_NOSIZE)) != (SWP_NOMOVE | SWP_NOSIZE)) {
        long r[4] = {x, y, w, ht};
        const HWND parent = MciWndParent(h);
        if ((parent && ToReal(parent, r)) || (!parent && DeviceWindowToReal(h, r))) {
            // A size alone scales; a position alone moves with the image (its own size kept).
            if (!(flags & SWP_NOMOVE)) x = int(r[0]), y = int(r[1]);
            if (!(flags & SWP_NOSIZE)) w = int(r[2]), ht = int(r[3]);
        }
    }
    return DD2D9_NEXT(g_setWindowPos)(h, after, x, y, w, ht, flags);
}

// MCIWNDM_PUT_DEST: the picture's rectangle in the MCIWnd window's client area, scaled as the
// window was (no offset: the window itself moved with the image).
LRESULT SendPutDest(SendMessageFn send, HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == kPutDest && lp) {
        double sx, sy;
        if (const HWND parent = MciWndParent(h); parent && Scale(parent, &sx, &sy)) {
            const RECT& g = *reinterpret_cast<const RECT*>(lp);
            RECT r = {LONG(g.left * sx), LONG(g.top * sy), LONG(g.right * sx), LONG(g.bottom * sy)};
            DD2D9_LOG("video window %p: picture %ld,%ld-%ld,%ld, %ld,%ld-%ld,%ld on the screen", static_cast<void*>(h), g.left,
                      g.top, g.right, g.bottom, r.left, r.top, r.right, r.bottom);
            return send(h, msg, wp, reinterpret_cast<LPARAM>(&r));
        }
    }
    return send(h, msg, wp, lp);
}

LRESULT WINAPI HookSendMessageA(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    return msg == kPutDest ? SendPutDest(DD2D9_NEXT(g_sendMessageA), h, msg, wp, lp) : DD2D9_NEXT(g_sendMessageA)(h, msg, wp, lp);
}

LRESULT WINAPI HookSendMessageW(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    return msg == kPutDest ? SendPutDest(DD2D9_NEXT(g_sendMessageW), h, msg, wp, lp) : DD2D9_NEXT(g_sendMessageW)(h, msg, wp, lp);
}

ImportHook kHooks[] = {
    {"user32", "MoveWindow", reinterpret_cast<void*>(HookMoveWindow), reinterpret_cast<void**>(&g_moveWindow)},
    {"user32", "SetWindowPos", reinterpret_cast<void*>(HookSetWindowPos), reinterpret_cast<void**>(&g_setWindowPos)},
    {"user32", "ShowWindow", reinterpret_cast<void*>(HookShowWindow), reinterpret_cast<void**>(&g_showWindow)},
    {"user32", "SetWindowPlacement", reinterpret_cast<void*>(HookSetWindowPlacement),
     reinterpret_cast<void**>(&g_setWindowPlacement)},
    {"user32", "EndDeferWindowPos", reinterpret_cast<void*>(HookEndDeferWindowPos),
     reinterpret_cast<void**>(&g_endDeferWindowPos)},
    {"user32", "SendMessageA", reinterpret_cast<void*>(HookSendMessageA), reinterpret_cast<void**>(&g_sendMessageA)},
    {"user32", "SendMessageW", reinterpret_cast<void*>(HookSendMessageW), reinterpret_cast<void**>(&g_sendMessageW)},
    {"winmm", "mciSendStringA", reinterpret_cast<void*>(HookSendStringA), reinterpret_cast<void**>(&g_sendStringA)},
    {"winmm", "mciSendStringW", reinterpret_cast<void*>(HookSendStringW), reinterpret_cast<void**>(&g_sendStringW)},
    {"winmm", "mciSendCommandA", reinterpret_cast<void*>(HookSendCommandA), reinterpret_cast<void**>(&g_sendCommandA)},
    {"winmm", "mciSendCommandW", reinterpret_cast<void*>(HookSendCommandW), reinterpret_cast<void**>(&g_sendCommandW)},
};

}  // namespace

bool VideoOnWindow(HWND hwnd) {
    if (!hwnd) return false;
    // An MCIWnd window showing in it.
    for (HWND c = FindWindowExA(hwnd, nullptr, "MCIWndClass", nullptr); c; c = FindWindowExA(hwnd, c, "MCIWndClass", nullptr))
        if (IsWindowVisible(c)) return true;
    if (!g_devicesShown && !g_cmdShown) return false;
    InitOnce();
    EnterCriticalSection(&g_videoLock);
    bool on = false;
    for (const auto& d : *g_devices)
        if (d.second.window == hwnd) on = true;
    if (g_cmdDevices)
        for (const auto& d : *g_cmdDevices)
            if (d.second.window == hwnd) on = true;
    LeaveCriticalSection(&g_videoLock);
    return on;
}

bool GameSizingWindow() {
    return g_gameSizing != 0;
}

ImportHook* VideoHooks(size_t* n) {
    InitOnce();  // (before any of them can be called)
    *n = sizeof(kHooks) / sizeof(kHooks[0]);
    return kHooks;
}

}  // namespace dd2d9
